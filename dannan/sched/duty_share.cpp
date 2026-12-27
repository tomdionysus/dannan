//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/duty_share.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace dannan::sched {

namespace {
// A rest is never longer than a day, whatever the weights.
constexpr auto longest_rest = std::chrono::milliseconds(std::chrono::hours(24));
// What taking a turn costs whatever is done in it, about what the gate's own work takes: a burst too short for the
// clock is charged this, so that a flood of them cannot run for nothing.
constexpr int64_t least_charge_ns = 1000;
}  // namespace

DutyShare::DutyShare(uint32_t foreground_weight, uint32_t background_weight, std::chrono::milliseconds slice)
    : _slice(slice), _foreground_weight(foreground_weight), _background_weight(background_weight) {
  if (!foreground_weight || !background_weight) throw std::invalid_argument("a duty share's weights are at least 1");
  if (_slice.count() <= 0) throw std::invalid_argument("a duty share's slice is positive");
}

void DutyShare::set_weights(uint32_t foreground_weight, uint32_t background_weight) {
  if (!foreground_weight || !background_weight) throw std::invalid_argument("a duty share's weights are at least 1");
  contract::Lock lock(_mutex);
  _foreground_weight = foreground_weight;
  _background_weight = background_weight;
}

void DutyShare::clear() {
  _burst.reset();
  _slice_ends = {};
  _rest_until = {};
}

void DutyShare::begin(contract::TimePoint now) {
  if (_burst) return;
  _burst = now;
  _slice_ends = now + _slice;
}

bool DutyShare::may_start(contract::TimePoint now, bool contended) {
  contract::Lock lock(_mutex);
  if (!contended) {
    clear();
    return true;
  }
  if (now < _rest_until) return false;
  return !_burst || now < _slice_ends;
}

void DutyShare::started(contract::TimePoint now, bool contended, bool serving) {
  contract::Lock lock(_mutex);
  ++_workers;
  if (!contended) return clear();
  if (serving) begin(now);
}

void DutyShare::serving(contract::TimePoint now, bool contended) {
  contract::Lock lock(_mutex);
  if (!contended) return clear();
  begin(now);
}

bool DutyShare::should_yield(contract::TimePoint now, bool contended) {
  contract::Lock lock(_mutex);
  if (!contended) {
    clear();
    return false;
  }
  if (!_burst) {
    // Contention arrived mid-burst: the burst ends here, and what it takes
    // to stop counts as the contended burst.
    _burst = now;
    _slice_ends = now;
    return true;
  }
  return now >= _slice_ends;
}

std::chrono::milliseconds DutyShare::finished(contract::TimePoint now, bool contended) {
  contract::Lock lock(_mutex);
  if (_workers) --_workers;
  if (!contended) {
    clear();
    return {};
  }
  if (_workers || !_burst) return {};
  // To the clock's own fineness, but for the least a turn costs: rounded up to a millisecond, a class of short tasks would rest for time it
  // never used, and get far less than its share.
  const auto active = static_cast<uint64_t>(std::max<int64_t>(least_charge_ns, std::chrono::duration_cast<std::chrono::nanoseconds>(now - *_burst).count()));
  constexpr auto longest = static_cast<uint64_t>(std::chrono::nanoseconds(longest_rest).count());
  const uint64_t times = active / _background_weight;
  const uint64_t over = active % _background_weight;
  const auto rest = std::chrono::nanoseconds(
      times > longest / _foreground_weight ? longest : std::min(longest, times * _foreground_weight + over * _foreground_weight / _background_weight));
  _rest_until = now + rest;
  _burst.reset();
  _slice_ends = {};
  return std::chrono::ceil<std::chrono::milliseconds>(rest);
}

std::chrono::milliseconds DutyShare::wait(contract::TimePoint now, bool contended) {
  contract::Lock lock(_mutex);
  if (!contended) {
    clear();
    return {};
  }
  if (now >= _rest_until) return {};
  return std::chrono::ceil<std::chrono::milliseconds>(_rest_until - now);
}

}  // namespace dannan::sched
