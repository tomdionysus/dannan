//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/shares.h"

#include <atomic>
#include <map>
#include <stdexcept>
#include <utility>

#include "dannan/contract/thread_safety.h"

namespace dannan::sched {

namespace {

constexpr uint32_t whole = 1000;

ShareConfig checked(const ShareConfig& config) {
  if (!config.loader || !config.speculative) throw std::invalid_argument("a background class's share is at least 1 in 1000: its work is paced, never stopped");
  if (config.bound >= whole) throw std::invalid_argument("the background shares' bound is under 1000 in 1000: foreground keeps the rest");
  if (config.loader > config.bound || config.speculative > config.bound - config.loader)
    throw std::invalid_argument("the background shares (" + std::to_string(config.loader) + " and " + std::to_string(config.speculative) +
                                " in 1000) are more together than their bound (" + std::to_string(config.bound) + ")");
  return config;
}

constexpr uint64_t packed(const BackgroundShares& shares) noexcept { return uint64_t{shares.loader} << 32 | shares.speculative; }

}  // namespace

// Held by the shares and by every demand, so that a demand may outlive them.
struct Shares::State {
  State(const ShareConfig& settings, Changed told)
      : config(checked(settings)), current(packed({config.loader, config.speculative})), changed(std::move(told)) {}

  void set(uint64_t id, uint32_t thousandths) {
    contract::Lock lock(mutex);
    const auto found = demands.find(id);
    if (found == demands.end() || found->second.thousandths == thousandths) return;
    found->second.thousandths = thousandths;
    apply_locked();
  }

  void withdraw(uint64_t id) {
    contract::Lock lock(mutex);
    if (demands.erase(id)) apply_locked();
  }

  // Told under the lock, so that two changes are never told out of order. Lock order: this, then whatever
  // `changed` takes.
  void apply_locked() DANNAN_REQUIRES(mutex) {
    uint32_t loader = config.loader;
    uint32_t speculative = config.speculative;
    for (const auto& [_, asked] : demands) {
      auto& most = asked.work == WorkClass::loader ? loader : speculative;
      most = std::max(most, asked.thousandths);
    }
    BackgroundShares shares;
    shares.loader = std::min(loader, config.bound - config.speculative);
    shares.speculative = std::min(speculative, config.bound - shares.loader);
    if (current.exchange(packed(shares)) != packed(shares) && changed) changed(shares);
  }

  const ShareConfig config;
  std::atomic<uint64_t> current;
  mutable contract::Mutex mutex;
  Changed changed DANNAN_GUARDED_BY(mutex);
  std::map<uint64_t, Asked> demands DANNAN_GUARDED_BY(mutex);
  uint64_t next_id DANNAN_GUARDED_BY(mutex) = 1;
};

Shares::Demand::Demand(Demand&& other) noexcept : _state(std::exchange(other._state, nullptr)), _id(std::exchange(other._id, 0)) {}

Shares::Demand& Shares::Demand::operator=(Demand&& other) noexcept {
  if (this != &other) {
    if (_state) _state->withdraw(_id);
    _state = std::exchange(other._state, nullptr);
    _id = std::exchange(other._id, 0);
  }
  return *this;
}

Shares::Demand::~Demand() {
  if (_state) _state->withdraw(_id);
}

void Shares::Demand::set(uint32_t thousandths) {
  if (_state) _state->set(_id, thousandths);
}

Shares::Shares(const ShareConfig& config, Changed changed) : _state(std::make_shared<State>(config, std::move(changed))) {
  contract::Lock lock(_state->mutex);
  if (_state->changed) _state->changed(now());
}

Shares::~Shares() {
  contract::Lock lock(_state->mutex);
  _state->changed = nullptr;
}

BackgroundShares Shares::now() const noexcept {
  const auto both = _state->current.load(std::memory_order_relaxed);
  BackgroundShares out;
  out.loader = static_cast<uint32_t>(both >> 32);
  out.speculative = static_cast<uint32_t>(both);
  return out;
}

Shares::Demand Shares::demand(WorkClass work, std::string name) {
  if (work != WorkClass::loader && work != WorkClass::speculative) throw std::invalid_argument("only loader and speculative work has a share to raise");
  if (name.empty()) throw std::invalid_argument("a demand for a larger share says whose it is");
  contract::Lock lock(_state->mutex);
  const auto id = _state->next_id++;
  _state->demands.emplace(id, Asked{work, std::move(name), 0});
  return Demand(_state, id);
}

std::vector<Shares::Asked> Shares::asked() const {
  contract::Lock lock(_state->mutex);
  std::vector<Asked> out;
  for (const auto& [_, asked] : _state->demands) out.push_back(asked);
  return out;
}

}  // namespace dannan::sched
