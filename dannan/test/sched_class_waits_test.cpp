//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ClassWaits. The retained memory ledger's cases prove it under the ledger; these
// prove the rules the store's DATA credit needs from it can be written on it, from
// Macha's DataResourceArbiter (src/cluster/data_work.hpp): three asymmetric classes,
// an outside predicate for pressure, a count beside the bytes, and no-progress
// windows any release re-arms. The arbiter's own cases, in the store, are its gate.

#include <gtest/gtest.h>

#include <condition_variable>
#include <future>
#include <thread>
#include <vector>

#include "dannan/sched/class_waits.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::sched {
namespace {

using namespace std::chrono_literals;

// The arbiter's admission rules, as a test's policy over ClassWaits.
struct Arbiter {
  // None: the arbiter's own steady clock.
  explicit Arbiter(uint64_t total, uint64_t held_back, uint64_t cap = 0, const contract::TimeSource* time = nullptr)
      : capacity(total), reserve(held_back), ceiling(cap), classes(time ? time : &steady) {}
  const contract::SteadyTimeSource steady;
  const uint64_t capacity;
  const uint64_t reserve;
  const uint64_t ceiling;
  bool pressured = false;
  bool viewer_recent = false;
  uint64_t min_background = 1;
  contract::Mutex mutex;
  ClassWaits classes;
  uint64_t used = 0;
  uint64_t lower_used = 0;
  uint64_t lower_active = 0;
  uint64_t refusals = 0;
  bool stopping = false;
  // Each admission's bytes, in the order admitted.
  std::vector<uint64_t> admitted;

  // What every class shares is the capacity; the lower classes' budget and count are their own.
  ClassWaits::Fit available(WorkClass work, uint64_t bytes, bool* refused) {
    using Fit = ClassWaits::Fit;
    *refused = false;
    if (bytes > capacity) return Fit::never;
    if (used > capacity - bytes) return Fit::wait_shared;
    if (work == WorkClass::foreground) return Fit::fits;
    if (classes.waiting(WorkClass::foreground)) return Fit::wait_shared;
    if (pressured && lower_active >= min_background) {
      const bool present = used > lower_used || viewer_recent;
      if (work == WorkClass::speculative || present) {
        *refused = true;
        return Fit::wait_own;
      }
    }
    if (ceiling && lower_active >= ceiling) return Fit::wait_own;
    const auto lower = capacity - reserve;
    if (bytes > lower || lower_used > lower - bytes) return Fit::wait_own;
    return work == WorkClass::speculative && classes.waiting(WorkClass::loader) ? Fit::wait_shared : Fit::fits;
  }

  void admit(WorkClass work, uint64_t bytes) {
    used += bytes;
    admitted.push_back(bytes);
    if (work != WorkClass::foreground) {
      lower_used += bytes;
      ++lower_active;
    }
  }

  ClassWaits::Outcome acquire(WorkClass work, uint64_t bytes, ClassWaits::Bounds bounds = {}) {
    contract::Lock lock(mutex);
    bool refused = false;
    const auto outcome = classes.wait(
        lock, work, bounds, [&] { return stopping; }, [&] { return available(work, bytes, &refused); },
        [&] {
          if (refused) ++refusals;
        },
        [](contract::Lock&) { return false; });
    if (outcome == ClassWaits::Outcome::admitted) admit(work, bytes);
    return outcome;
  }

  // Never waits: admitted only if it fits and no waiter ahead holds it back.
  bool try_acquire(WorkClass work, uint64_t bytes) {
    contract::Lock lock(mutex);
    bool refused = false;
    const auto fit = available(work, bytes, &refused);
    if (fit != ClassWaits::Fit::reserved && (fit != ClassWaits::Fit::fits || classes.blocked(work))) return false;
    admit(work, bytes);
    return true;
  }

  void release(WorkClass work, uint64_t bytes) {
    {
      contract::Lock lock(mutex);
      used -= bytes;
      if (work != WorkClass::foreground) {
        lower_used -= bytes;
        --lower_active;
      }
      classes.released();
    }
  }

  uint64_t waiting(WorkClass work) {
    contract::Lock lock(mutex);
    return classes.waiting(work);
  }

  void set(const std::function<void()>& change) {
    {
      contract::Lock lock(mutex);
      change();
      classes.wake_all();
    }
  }
};

bool eventually(const std::function<bool()>& condition) {
  for (int spin = 0; spin < 2000; ++spin) {
    if (condition()) return true;
    std::this_thread::sleep_for(1ms);
  }
  return condition();
}

// Stops the arbiter at the end of a test, so a waiter a failed check left behind ends and its future can be
// destroyed. Declared after the futures, so it runs before them.
struct StopAtEnd {
  Arbiter& arbiter;
  ~StopAtEnd() {
    arbiter.set([&] { arbiter.stopping = true; });
  }
};

ClassWaits::Bounds at_most(std::chrono::milliseconds window) {
  ClassWaits::Bounds bounds;
  bounds.deadline = contract::Clock::now() + window;
  return bounds;
}

TEST(ClassWaits, ForegroundMayUseTheReserveAndLowerClassesMayNot) {
  Arbiter arbiter(100, 20);
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 80), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.acquire(WorkClass::speculative, 1, at_most(20ms)), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 20), ClassWaits::Outcome::admitted);
}

TEST(ClassWaits, AWaitingForegroundClosesBothLowerClassesAndAWaitingLoaderOnlySpeculative) {
  Arbiter arbiter(100, 20);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 100), ClassWaits::Outcome::admitted);
  auto viewer = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 90); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 1; }));
  arbiter.release(WorkClass::foreground, 80);
  // Room for a loader, but a foreground waits.
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 10, at_most(20ms)), ClassWaits::Outcome::deadline);
  arbiter.release(WorkClass::foreground, 20);
  EXPECT_EQ(viewer.get(), ClassWaits::Outcome::admitted);
  arbiter.release(WorkClass::foreground, 90);
  ASSERT_EQ(arbiter.acquire(WorkClass::loader, 80), ClassWaits::Outcome::admitted);
  auto loader = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::loader, 5); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::loader) == 1; }));
  // A waiting loader closes speculative, not foreground.
  EXPECT_EQ(arbiter.acquire(WorkClass::speculative, 1, at_most(20ms)), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 1), ClassWaits::Outcome::admitted);
  arbiter.release(WorkClass::loader, 80);
  EXPECT_EQ(loader.get(), ClassWaits::Outcome::admitted);
}

// The pressure gate asks something outside the mechanism: the loader yields only
// when a foreground user is present, speculative to pressure alone, and neither
// below the minimum, so background always drains.
TEST(ClassWaits, AnOutsidePredicateDecidesPressure) {
  Arbiter arbiter(1000, 100);
  arbiter.pressured = true;
  EXPECT_EQ(arbiter.acquire(WorkClass::speculative, 1), ClassWaits::Outcome::admitted);  // under the minimum
  EXPECT_EQ(arbiter.acquire(WorkClass::speculative, 1, at_most(20ms)), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.refusals, 1u);
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 1), ClassWaits::Outcome::admitted);  // nobody is watching
  arbiter.viewer_recent = true;
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 1, at_most(20ms)), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.refusals, 2u);
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 1), ClassWaits::Outcome::admitted);  // never refused for it
}

TEST(ClassWaits, ACountCeilingStandsBesideTheBytes) {
  Arbiter arbiter(1000, 100, 2);
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 1), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 1), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.acquire(WorkClass::loader, 1, at_most(20ms)), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 1), ClassWaits::Outcome::admitted);
}

// With no deadline a wait gives up only if nothing anywhere has been released for a
// whole window; any release re-arms it.
TEST(ClassWaits, AnyReleaseReArmsTheNoProgressWindow) {
  test::SteppedTime time;
  Arbiter arbiter(100, 20, 0, &time);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 100), ClassWaits::Outcome::admitted);
  ClassWaits::Bounds bounds;
  bounds.no_progress = 1h;
  auto waiter = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 100, bounds); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 1; }));
  for (int i = 0; i < 3; ++i) {
    time.advance(50min);
    // A release elsewhere: not enough for this waiter, but progress.
    arbiter.release(WorkClass::foreground, 1);
    arbiter.set([&] { arbiter.used += 1; });
    const auto reads = time.reads();
    ASSERT_TRUE(eventually([&] { return time.reads() > reads + 5; }));
    EXPECT_EQ(waiter.wait_for(0ms), std::future_status::timeout);
  }
  time.advance(61min);
  EXPECT_EQ(waiter.get(), ClassWaits::Outcome::no_progress);
  contract::Lock lock(arbiter.mutex);
  EXPECT_EQ(arbiter.classes.no_progress(), 1u);
  EXPECT_EQ(arbiter.classes.waiting(WorkClass::foreground), 0u);
}

TEST(ClassWaits, ACancelIsSeenAtThePollAndAStopAtOnce) {
  Arbiter arbiter(100, 20);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 100), ClassWaits::Outcome::admitted);
  std::atomic_bool cancelled{false};
  ClassWaits::Bounds bounds;
  bounds.cancelled = &cancelled;
  bounds.cancellation_poll = 5ms;
  auto waiter = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::loader, 1, bounds); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::loader) == 1; }));
  cancelled = true;
  EXPECT_EQ(waiter.get(), ClassWaits::Outcome::cancelled);
  auto stopped = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::loader, 1); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::loader) == 1; }));
  arbiter.set([&] { arbiter.stopping = true; });
  EXPECT_EQ(stopped.get(), ClassWaits::Outcome::stopped);
  // Each end is counted as itself.
  contract::Lock lock(arbiter.mutex);
  EXPECT_EQ(arbiter.classes.ended(ClassWaits::Outcome::cancelled), 1u);
  EXPECT_EQ(arbiter.classes.ended(ClassWaits::Outcome::stopped), 1u);
  EXPECT_EQ(arbiter.classes.ended(ClassWaits::Outcome::deadline), 0u);
}

// The order callers rely on: a deadline already passed gives up even with room.
TEST(ClassWaits, APassedDeadlineOutranksRoom) {
  Arbiter arbiter(100, 20);
  ClassWaits::Bounds bounds;
  bounds.deadline = contract::Clock::now() - 1ms;
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 1, bounds), ClassWaits::Outcome::deadline);
  EXPECT_EQ(arbiter.used, 0u);
}

// Looked at in this order: a stop, a cancel, a deadline, then what can never fit.
TEST(ClassWaits, AnEndIsTheFirstThatHolds) {
  Arbiter arbiter(100, 20);
  std::atomic_bool cancelled{true};
  ClassWaits::Bounds bounds;
  bounds.deadline = contract::Clock::now() - 1ms;
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 101, bounds), ClassWaits::Outcome::deadline);
  bounds.cancelled = &cancelled;
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 101, bounds), ClassWaits::Outcome::cancelled);
  arbiter.set([&] { arbiter.stopping = true; });
  EXPECT_EQ(arbiter.acquire(WorkClass::foreground, 101, bounds), ClassWaits::Outcome::stopped);
}

// What can never be admitted ends its wait at once, with no deadline to end it, and is never queued (0.16.0).
TEST(ClassWaits, WhatCanNeverFitEndsTheWaitAtOnce) {
  Arbiter arbiter(100, 20);
  auto waiter = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 101); });
  StopAtEnd stop{arbiter};
  ASSERT_EQ(waiter.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(waiter.get(), ClassWaits::Outcome::never_fits);
  EXPECT_EQ(arbiter.used, 0u);
  contract::Lock lock(arbiter.mutex);
  EXPECT_EQ(arbiter.classes.waits(WorkClass::foreground), 0u);
  EXPECT_EQ(arbiter.classes.ended(ClassWaits::Outcome::never_fits), 1u);
  EXPECT_FALSE(arbiter.classes.admits(ClassWaits::Fit::never, WorkClass::control));
}

// Served in arrival order (Dagda's finding, Decisions 2026-12-15): small work that comes and goes behind a large
// waiter no longer starves it. A beat that arrives with room for itself waits behind the large one, which is
// served at the next release; then the beat.
TEST(ClassWaits, ALargeWaiterIsServedBeforeASmallBeatThatArrivesBehindIt) {
  test::SteppedTime time;
  Arbiter arbiter(100, 20, 0, &time);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 10), ClassWaits::Outcome::admitted);
  ClassWaits::Bounds bounds;
  bounds.deadline = time.now() + 10s;
  auto large = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 100, bounds); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 1; }));
  auto beat = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 10, bounds); });
  StopAtEnd stop{arbiter};
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 2; })) << "the beat went ahead of the large waiter";
  arbiter.release(WorkClass::foreground, 10);
  ASSERT_EQ(large.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(large.get(), ClassWaits::Outcome::admitted);
  arbiter.release(WorkClass::foreground, 100);
  ASSERT_EQ(beat.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(beat.get(), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.admitted, (std::vector<uint64_t>{10, 100, 10}));
}

// A head that gives up passes to the next at once: a waiter it held back, with room, is admitted with no
// release.
TEST(ClassWaits, AnExpiredHeadPassesToTheNext) {
  test::SteppedTime time;
  Arbiter arbiter(100, 20, 0, &time);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 90), ClassWaits::Outcome::admitted);
  ClassWaits::Bounds soon;
  soon.deadline = time.now() + 1s;
  auto head = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 100, soon); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 1; }));
  ClassWaits::Bounds later;
  later.deadline = time.now() + 10s;
  auto next = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 10, later); });
  StopAtEnd stop{arbiter};
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 2; })) << "the next went ahead of the head";
  time.advance(1s);
  ASSERT_EQ(head.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(head.get(), ClassWaits::Outcome::deadline);
  ASSERT_EQ(next.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(next.get(), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.admitted, (std::vector<uint64_t>{90, 10}));
}

// Within a class, waiters are admitted in the order they arrived, whatever the room fits first: a small waiter
// that arrives with room for itself waits behind two larger ones, and each is admitted in turn.
TEST(ClassWaits, AClassKeepsArrivalOrder) {
  Arbiter arbiter(100, 20);
  ASSERT_EQ(arbiter.acquire(WorkClass::foreground, 100), ClassWaits::Outcome::admitted);
  auto first = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 100); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 1; }));
  auto second = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 60); });
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 2; }));
  // Room for neither.
  arbiter.release(WorkClass::foreground, 10);
  auto third = std::async(std::launch::async, [&] { return arbiter.acquire(WorkClass::foreground, 10); });
  StopAtEnd stop{arbiter};
  ASSERT_TRUE(eventually([&] { return arbiter.waiting(WorkClass::foreground) == 3; })) << "the third went ahead of the first two";
  arbiter.release(WorkClass::foreground, 90);
  ASSERT_EQ(first.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(first.get(), ClassWaits::Outcome::admitted);
  arbiter.release(WorkClass::foreground, 100);
  ASSERT_EQ(second.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(second.get(), ClassWaits::Outcome::admitted);
  ASSERT_EQ(third.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(third.get(), ClassWaits::Outcome::admitted);
  EXPECT_EQ(arbiter.admitted, (std::vector<uint64_t>{100, 100, 60, 10}));
}

}  // namespace
}  // namespace dannan::sched
