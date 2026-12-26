//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "dannan/sched/work.h"

namespace dannan::sched {

/// A share of a resource, in thousandths of what foreground and background work use of it together.
struct BackgroundShares {
  /// Loader work's.
  uint32_t loader = 100;
  /// Speculative work's.
  uint32_t speculative = 100;
  /// The share of `work`; 0 for control and foreground, which have no floor of this kind.
  constexpr uint32_t of(WorkClass work) const noexcept { return work == WorkClass::loader ? loader : work == WorkClass::speculative ? speculative : 0; }
};

/// Whose turn is owed: keeps loader and speculative work to no less than their shares of one resource (a
/// worker's turns, a link's bytes) while more urgent work never stops coming (0.16.0, law 2's reserved
/// share). Control is outside it: never counted, never waiting behind it (law 1).
///
/// Each time something is spent, a background class with work waiting is credited its share of it, and what
/// it spends itself is taken off. It is due once it is owed at least half of its next piece, so it stays
/// within half a piece of its share. A class with nothing waiting is owed nothing, and neither a rest nor an
/// idle node leaves a debt or a burst behind. Not thread-safe: its owner's lock guards it.
class FairTurns {
 public:
  /// What each class would spend next, by WorkClass; 0 where nothing of it waits.
  using Waiting = std::array<uint64_t, 4>;

  /// Whether `work`, whose next piece costs `cost`, is behind its share.
  bool due(WorkClass work, uint64_t cost) const noexcept { return background(work) && cost && 2 * _owed[index(work)] >= static_cast<int64_t>(cost) * whole; }

  /// The class owed a turn before foreground, among those in `may_run`: the more urgent first.
  std::optional<WorkClass> next(const Waiting& may_run) const noexcept {
    for (const auto work : {WorkClass::loader, WorkClass::speculative})
      if (due(work, may_run[index(work)])) return work;
    return std::nullopt;
  }

  /// `by` spends `cost`, with `waiting` as it stood when it was chosen, its own piece included.
  void spent(WorkClass by, uint64_t cost, const Waiting& waiting, const BackgroundShares& shares) noexcept {
    if (by == WorkClass::control) return;
    for (const auto work : {WorkClass::loader, WorkClass::speculative}) {
      auto& owed = _owed[index(work)];
      const auto piece = static_cast<int64_t>(waiting[index(work)]) * whole;
      if (!piece) {
        owed = 0;
        continue;
      }
      const auto credit = static_cast<int64_t>(cost) * shares.of(work);
      owed += credit;
      if (work == by) owed -= static_cast<int64_t>(cost) * whole;
      owed = std::clamp(owed, -piece / 2, credit + piece);
    }
  }

 private:
  static constexpr int64_t whole = 1000;
  static constexpr size_t index(WorkClass work) noexcept { return static_cast<size_t>(work); }
  static constexpr bool background(WorkClass work) noexcept { return work == WorkClass::loader || work == WorkClass::speculative; }

  // In thousandths of the cost's unit.
  std::array<int64_t, 4> _owed{};
};

}  // namespace dannan::sched
