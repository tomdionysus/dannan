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
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/export.h"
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
  /// Whether both are the same.
  constexpr bool operator==(const BackgroundShares&) const noexcept = default;
};

/// What background work is kept while foreground never stops, in thousandths (0.16.0).
struct ShareConfig {
  /// Loader work's share while nobody asks for more: a tenth.
  uint32_t loader = 100;
  /// Speculative work's share while nobody asks for more: a tenth.
  uint32_t speculative = 100;
  /// The most the two may be raised to together, by Shares::demand(): a half.
  uint32_t bound = 500;
};

/// A node's shares for background work, and who asks for more (0.16.0). One per node; every place that
/// divides something between the classes (the worker pool, the request scheduler, each session's link, the
/// gates and the memory ledger) goes by it.
///
/// A class has its configured share until a Demand asks for more, then the largest demand made for it: not
/// the sum, so that two systems each behind do not take the node between them. The two together never pass
/// the bound; where they would, loader is served first and speculative keeps at least its configured share.
/// Thread-safe.
class DANNAN_API Shares {
  /// @cond internal
  struct State;
  /// @endcond

 public:
  /// One caller's wish for a class. Move-only; it asks for nothing until set(), and withdraws what it asked
  /// when it goes. It may outlive its Shares, and then does nothing.
  class DANNAN_API Demand {
   public:
    /// Asks for nothing, of nobody.
    Demand() = default;
    /// Not copyable: one demand, one wish.
    Demand(const Demand&) = delete;
    /// Not copyable.
    Demand& operator=(const Demand&) = delete;
    /// Takes the other's wish over.
    Demand(Demand&& other) noexcept;
    /// Withdraws its own wish, then takes the other's over.
    Demand& operator=(Demand&& other) noexcept;
    /// Withdraws the wish.
    ~Demand();
    /// Asks for `thousandths`, in place of what it asked before. Less than the configured share asks for
    /// nothing more than that share, and more than the bound asks for the bound. 0 withdraws. Never waits but
    /// on a change in hand; when it returns, the new shares are in force.
    void set(uint32_t thousandths);

   private:
    friend class Shares;
    Demand(std::shared_ptr<State> state, uint64_t id) : _state(std::move(state)), _id(id) {}
    std::shared_ptr<State> _state;
    uint64_t _id = 0;
  };

  /// One demand as it stands, for figures.
  struct Asked {
    /// The class it is for.
    WorkClass work = WorkClass::loader;
    /// Who asks, as given to demand().
    std::string name;
    /// What it asks for; 0 while it asks for nothing.
    uint32_t thousandths = 0;
  };

  /// Told of each change, and once with the first shares, before the constructor returns; one call at a time,
  /// in order. It must not block, throw, or touch these shares or a Demand.
  using Changed = std::function<void(const BackgroundShares&)>;

  /// @throws std::invalid_argument for a share of 0 (background work is never stopped), a bound of 1000 or
  ///   more (nor is foreground), or shares that together pass the bound.
  explicit Shares(const ShareConfig& config = {}, Changed changed = {});
  /// Waits for a change in hand; `changed` is not called again.
  ~Shares();
  /// Not copyable.
  Shares(const Shares&) = delete;
  /// Not copyable.
  Shares& operator=(const Shares&) = delete;

  /// The shares in force. Never waits.
  BackgroundShares now() const noexcept;
  /// A wish for `work`, under a name its figures show ("dagda/repair"). It asks for nothing yet.
  /// @throws std::invalid_argument for control or foreground, which have no share to raise, or an empty name.
  [[nodiscard]] Demand demand(WorkClass work, std::string name);
  /// Every demand held, in the order made.
  std::vector<Asked> asked() const;

 private:
  const std::shared_ptr<State> _state;
};

/// The shares in force, or the defaults for a part given none.
inline BackgroundShares shares_now(const Shares* shares) noexcept { return shares ? shares->now() : BackgroundShares{}; }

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
