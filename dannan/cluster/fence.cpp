//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/fence.h"

#include <algorithm>
#include <utility>

#include "dannan/cluster/deciding.h"

namespace dannan::cluster {

using contract::TimePoint;

void Fence::end_own(Held& held, TimePoint at) {
  if (!held.counts) return;
  held.counts = false;
  held.last = at;
}

void Fence::superseded(TimePoint now) {
  // A deciding half of the next version's voters stopped acknowledging this one before it was learnt.
  std::erase_if(_held, [now](const auto& each) { return each.second.superseded_at && now - *each.second.superseded_at > each.second.seat.fence; });
  for (auto& [version, held] : _held) {
    if (held.superseded_at) continue;
    held.superseded_at = now;
    end_own(held, now);
  }
}

void Fence::seated(Seat seat, bool voted, TimePoint now) {
  if (_held.contains(seat.version)) return;
  std::erase_if(_held, [&seat](const auto& each) { return each.second.seat.incarnation != seat.incarnation; });
  superseded(now);
  const uint64_t version = seat.version;
  _held.emplace(version, Held{.seat = std::move(seat), .acknowledged = {}, .counts = !voted, .last = {}, .superseded_at = {}});
}

void Fence::voted_out(uint64_t version, TimePoint at) {
  const auto held = _held.find(version);
  if (held != _held.end()) end_own(held->second, at);
}

void Fence::acknowledged(const NodeId& by, uint64_t version, uint64_t incarnation, TimePoint sent) {
  const auto held = _held.find(version);
  if (held == _held.end() || held->second.seat.incarnation != incarnation) return;
  TimePoint& last = held->second.acknowledged.try_emplace(by, sent).first->second;
  last = std::max(last, sent);
}

std::optional<TimePoint> Fence::until(TimePoint now) const {
  std::optional<TimePoint> longest;
  for (const auto& [version, held] : _held) {
    std::map<NodeId, TimePoint> said = held.acknowledged;
    said.erase(_self);
    if (_may_vote && held.counts) said[_self] = now;
    if (_may_vote && held.last) said[_self] = *held.last;
    for (const auto& [node, since] : said) {
      const bool enough = may_decide(held.seat.voters, [&said, since](const NodeId& voter) {
        const auto last = said.find(voter);
        return last != said.end() && last->second >= since;
      });
      const TimePoint ends = since + held.seat.fence;
      if (enough && ends >= now && (!longest || ends > *longest)) longest = ends;
    }
  }
  return longest;
}

}  // namespace dannan::cluster
