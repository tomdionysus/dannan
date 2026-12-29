//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/sched/work.h"

namespace dannan::sched {

// The part every limit by work class shares: who is waiting, in what order, and how a wait
// ends. What may be admitted is the caller's: its own figures, its own rules, under its own
// lock. The node's retained memory is written on this, and so are the store's DATA credit
// and device slots.
//
// Waiters are served by class, highest first, then in the order they arrived (Decisions
// 2026-12-15): a waiter that does not fit the figures it shares with others holds back every
// waiter behind it until it fits or leaves, so small work that comes and goes cannot starve
// a large waiter. One that waits on its own owner's share or its class's ceiling holds back
// nothing and is passed over. A higher class still goes ahead of a lower one for as long as it
// waits: the lower waiter is bounded by its own deadline, as it always was.
//
// Not thread-safe by itself: every call but the two readers' counts is made holding
// the one lock the caller passes in, which also guards these figures.
class DANNAN_API ClassWaits {
 public:
  enum class Outcome {
    admitted,
    // Looked at in this order (0.16.0: one outcome, gave_up, before): stopping() said so,
    stopped,
    // its cancel flag was set,
    cancelled,
    // or its deadline had passed.
    deadline,
    // available() answered that it can never be admitted (0.16.0).
    never_fits,
    // No deadline, and nothing released anywhere for the whole window.
    no_progress,
  };

  // What available() answers.
  enum class Fit {
    // May be admitted now, unless a waiter ahead holds back those behind it.
    fits,
    // May be admitted now from what is its own alone, such as a reserve kept for its owner: no
    // waiter holds it back.
    reserved,
    // The same, from what is its class's alone (0.16.0): only a waiter of its own class ahead holds it back.
    reserved_in_turn,
    // Waits on figures it shares with others: while it waits it holds back every waiter behind it.
    wait_shared,
    // Waits on its own owner's share or its class's ceiling: it holds back nothing.
    wait_own,
    // Can never be admitted, as the limit's own figures stand: the wait ends at once (0.16.0).
    never,
  };

  struct Bounds {
    // Default (the epoch): none.
    contract::TimePoint deadline{};
    const std::atomic_bool* cancelled = nullptr;
    // With no deadline, how long a wait may go with no release anywhere: any
    // release re-arms it, so only a wholly stalled limit gives up. Zero: no window.
    std::chrono::milliseconds no_progress{0};
    // How often to look at what nothing notifies; zero when the caller calls wake_all()
    // after setting the flag.
    std::chrono::milliseconds cancellation_poll{0};
  };

  /// `time` is required and outlives it.
  explicit ClassWaits(const contract::TimeSource* time) : _time(time) {}
  /// Not copyable: its waiters point into it.
  ClassWaits(const ClassWaits&) = delete;
  /// Not copyable.
  ClassWaits& operator=(const ClassWaits&) = delete;

  // Waits until admitted. A stop, a cancel or a passed deadline is looked at first, so one
  // that has happened gives up even when there is room, as Macha's arbiter does: a caller that
  // wants a try-once checks blocked() and available() itself. Each is called holding the lock:
  //   available():  may this be admitted now, and if not, on what does it wait? Asked again
  //                 each time this waiter looks, ahead or behind.
  //   first_wait(): this waiter has just begun to wait, once per waiter.
  //   before_sleep(lock): true if it let go of the lock and did something, so look
  //                 again before sleeping; a limit's way to ask holders to give back.
  // `stopping()` ends the wait as stopped; the caller calls wake_all() when it sets it. The
  // waiter has left the queue by the time this returns. The analysis cannot follow a lock
  // through callables: the callers hold theirs by contract.
  template <typename Lock, typename Stopping, typename Available, typename FirstWait, typename BeforeSleep>
  Outcome wait(Lock& lock, WorkClass work, const Bounds& bounds, Stopping stopping, Available available, FirstWait first_wait,
               BeforeSleep before_sleep) DANNAN_NO_THREAD_SAFETY_ANALYSIS {
    Waiter self(work);
    bool queued = false;
    auto window_start = _time->now();
    auto seen = _releases;
    // Leaving wakes the waiter behind, which may now go ahead.
    const auto end = [&](Outcome outcome) {
      ++_ended[static_cast<size_t>(outcome)];
      if (!queued) return outcome;
      --_waiting[index(work)];
      if (Waiter* next = unlink(self)) next->wake.notify_one();
      return outcome;
    };
    for (;;) {
      const auto now = _time->now();
      if (stopping()) return end(Outcome::stopped);
      if (bounds.cancelled && bounds.cancelled->load(std::memory_order_relaxed)) return end(Outcome::cancelled);
      if (bounds.deadline != contract::TimePoint{} && now >= bounds.deadline) return end(Outcome::deadline);
      const Fit fit = available();
      if (fit == Fit::never) return end(Outcome::never_fits);
      if (admits(fit, queued ? &self : nullptr, work)) return end(Outcome::admitted);
      self.holding = fit != Fit::wait_own;
      if (!queued) {
        queued = true;
        link(self);
        ++_waiting[index(work)];
        ++_waits[index(work)];
        first_wait();
      }
      // A release wakes only the head: one that holds nothing back lets the next look.
      if (!self.holding && self.next) self.next->wake.notify_one();
      if (before_sleep(lock)) continue;
      auto until = bounds.deadline;
      if (until == contract::TimePoint{} && bounds.no_progress.count() > 0) {
        if (_releases != seen) {
          seen = _releases;
          window_start = now;
        } else if (now - window_start >= bounds.no_progress) {
          return end(Outcome::no_progress);
        }
        until = window_start + bounds.no_progress;
      }
      if (until == contract::TimePoint{} && bounds.cancellation_poll.count() == 0) {
        self.wake.wait(lock.native());
        continue;
      }
      std::chrono::nanoseconds slice = std::chrono::hours(24);
      if (until != contract::TimePoint{}) slice = std::max<std::chrono::nanoseconds>(until - now, std::chrono::milliseconds(1));
      if (bounds.cancellation_poll.count() > 0) slice = std::min<std::chrono::nanoseconds>(slice, bounds.cancellation_poll);
      // A source that is not the real clock moves without waking this: look often.
      slice = std::min<std::chrono::nanoseconds>(slice, _time->wake_within(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::hours(24))));
      self.wake.wait_for(lock.native(), slice);
    }
  }

  // True while a waiter of `work`'s class or higher waits on shared figures, holding back what
  // arrives after it: a try-once refuses, or keeps its retry, rather than go ahead of it.
  bool blocked(WorkClass work) const noexcept { return held_back(nullptr, work); }

  // Whether an arrival of `work`, answered `fit`, may be admitted at once.
  bool admits(Fit fit, WorkClass work) const noexcept { return admits(fit, nullptr, work); }

  // Something was given back: restarts every no-progress window and wakes the head, which
  // wakes the next when it leaves or holds nothing back. The first loader and the first speculative
  // waiter are woken too (0.16.0): what is their class's alone may fit now, whoever waits ahead.
  void released() {
    ++_releases;
    if (_head) _head->wake.notify_one();
    for (const auto work : {WorkClass::loader, WorkClass::speculative}) {
      if (!_waiting[index(work)]) continue;
      for (Waiter* waiter = _head; waiter; waiter = waiter->next) {
        if (waiter->work != work) continue;
        waiter->wake.notify_one();
        break;
      }
    }
  }

  // Something other than a release changed what may be admitted (a stop, a cancel, a rule):
  // every waiter looks again.
  void wake_all() {
    for (Waiter* waiter = _head; waiter; waiter = waiter->next) waiter->wake.notify_one();
  }

  uint64_t waiting(WorkClass work) const noexcept { return _waiting[index(work)]; }
  uint64_t waits(WorkClass work) const noexcept { return _waits[index(work)]; }
  // Calls to wait() that ended so, those that never had to queue among them (0.16.0; gave_up() before).
  uint64_t ended(Outcome outcome) const noexcept { return _ended[static_cast<size_t>(outcome)]; }
  uint64_t no_progress() const noexcept { return ended(Outcome::no_progress); }
  const std::array<uint64_t, 4>& all_waits() const noexcept { return _waits; }

 private:
  // One per waiter, on its own stack, linked in the queue while it waits.
  struct Waiter {
    explicit Waiter(WorkClass of) : work(of) {}
    const WorkClass work;
    // Its last answer was a shared wait: those behind it wait for it.
    bool holding = false;
    Waiter* previous = nullptr;
    Waiter* next = nullptr;
    std::condition_variable_any wake;
  };

  // Control is 0, speculative 3: a lower index is a higher class.
  static constexpr size_t index(WorkClass work) noexcept { return static_cast<size_t>(work); }

  // Behind every waiter of its class or higher, ahead of every lower one.
  void link(Waiter& waiter) noexcept {
    Waiter* after = _tail;
    while (after && index(after->work) > index(waiter.work)) after = after->previous;
    waiter.previous = after;
    waiter.next = after ? after->next : _head;
    (waiter.next ? waiter.next->previous : _tail) = &waiter;
    (after ? after->next : _head) = &waiter;
  }

  // Returns the waiter that was behind it.
  Waiter* unlink(Waiter& waiter) noexcept {
    (waiter.previous ? waiter.previous->next : _head) = waiter.next;
    (waiter.next ? waiter.next->previous : _tail) = waiter.previous;
    return waiter.next;
  }

  // Whether a waiter ahead of `self` (queued), or ahead of where one of `work` would be
  // queued (`self` null), holds back those behind it.
  bool held_back(const Waiter* self, WorkClass work) const noexcept {
    for (const Waiter* ahead = _head; ahead && ahead != self; ahead = ahead->next) {
      if (!self && index(ahead->work) > index(work)) return false;
      if (ahead->holding) return true;
    }
    return false;
  }

  bool admits(Fit fit, const Waiter* self, WorkClass work) const noexcept {
    switch (fit) {
      case Fit::reserved:
        return true;
      case Fit::reserved_in_turn:
        for (const Waiter* ahead = _head; ahead && ahead != self; ahead = ahead->next)
          if (ahead->work == work && ahead->holding) return false;
        return true;
      case Fit::fits:
        return !held_back(self, work);
      case Fit::wait_shared:
      case Fit::wait_own:
      case Fit::never:
        return false;
    }
    return false;
  }

  const contract::TimeSource* const _time;
  Waiter* _head = nullptr;
  Waiter* _tail = nullptr;
  std::array<uint64_t, 4> _waiting{};
  std::array<uint64_t, 4> _waits{};
  // By Outcome.
  std::array<uint64_t, 6> _ended{};
  uint64_t _releases = 0;
};

}  // namespace dannan::sched
