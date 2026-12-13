//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Injected time and published snapshots: the inventory's rows "injected time
// for every interval decision" and "published immutable snapshots behind a
// swap".

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/contract/published.h"
#include "dannan/contract/scope.h"
#include "dannan/contract/time_source.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::contract {
namespace {

TEST(SteadyTimeSource, NeverGoesBackwards) {
  const SteadyTimeSource source;
  auto last = source.now();
  for (int i = 0; i < 1000; ++i) {
    const auto now = source.now();
    EXPECT_GE(now, last);
    last = now;
  }
}

TEST(SteppedTime, StandsStillUntilAdvanced) {
  test::SteppedTime time;
  const auto start = time.now();
  EXPECT_EQ(time.now(), start);
  time.advance(std::chrono::seconds(30));
  EXPECT_EQ(time.now(), start + std::chrono::seconds(30));
}

// A waiter on a stepped clock looks again every 5 ms by default; a fixture with many waiters
// gives a coarser poll, so a frozen clock does not starve a shared io_context (0.10.2; Dagda's
// stalls under TSan stopped at 250 ms).
TEST(SteppedTime, PollsEveryFiveMillisecondsUnlessToldOtherwise) {
  test::SteppedTime fine;
  EXPECT_EQ(fine.wake_within(std::chrono::seconds(10)), std::chrono::milliseconds(5));
  EXPECT_EQ(fine.wake_within(std::chrono::milliseconds(2)), std::chrono::milliseconds(2));
  test::SteppedTime coarse(std::chrono::milliseconds(250));
  EXPECT_EQ(coarse.wake_within(std::chrono::seconds(10)), std::chrono::milliseconds(250));
  EXPECT_EQ(coarse.wake_within(std::chrono::milliseconds(40)), std::chrono::milliseconds(40));
  EXPECT_EQ(coarse.wake_within(std::chrono::milliseconds(0)), std::chrono::milliseconds(0));
}

// A test waits for another thread to have read the clock before moving it.
TEST(SteppedTime, CountsReads) {
  test::SteppedTime time;
  const auto before = time.reads();
  std::thread reader([&] { (void)time.now(); });
  reader.join();
  EXPECT_EQ(time.reads(), before + 1);
}

// A test parks until another thread has watched the clock, or read it, as a condition and not a
// poll, with a deadline (0.16.0; Mimir's TellingTime wrapped it): a count already reached answers
// at once, one never reached answers no at the deadline, and the other thread's watch or read
// wakes it whichever comes first.
TEST(SteppedTime, AWaitForWatchersEndsWhenTheCountIsReached) {
  test::SteppedTime time;
  EXPECT_TRUE(time.await_watchers(0, std::chrono::milliseconds(0)));
  EXPECT_FALSE(time.await_watchers(1, std::chrono::milliseconds(10)));
  bool reached = false;
  std::thread waiter([&] { reached = time.await_watchers(2, std::chrono::hours(1)); });
  const auto first = time.watch([] {});
  const auto second = time.watch([] {});
  waiter.join();
  EXPECT_TRUE(reached);
  time.unwatch(first);
  time.unwatch(second);
  EXPECT_FALSE(time.await_watchers(1, std::chrono::milliseconds(0)));
}

TEST(SteppedTime, AWaitForReadsEndsWhenTheCountIsReached) {
  test::SteppedTime time;
  const auto before = time.reads();
  EXPECT_TRUE(time.await_reads(before, std::chrono::milliseconds(0)));
  EXPECT_FALSE(time.await_reads(before + 1, std::chrono::milliseconds(10)));
  bool reached = false;
  std::thread waiter([&] { reached = time.await_reads(before + 2, std::chrono::hours(1)); });
  (void)time.now();
  (void)time.now();
  waiter.join();
  EXPECT_TRUE(reached);
}

TEST(Published, IsEmptyBeforeTheFirstPublish) {
  Published<std::string> published;
  EXPECT_EQ(published.handle(), nullptr);
}

// A publish never changes what a held handle reads.
TEST(Published, AHeldHandleKeepsItsSnapshot) {
  Published<std::string> published(std::make_shared<const std::string>("first"));
  const auto held = published.handle();
  published.publish(std::string("second"));
  EXPECT_EQ(*held, "first");
  EXPECT_EQ(*published.handle(), "second");
}

TEST(Published, RefusesToWithdrawTheSnapshot) {
  Published<int> published(std::make_shared<const int>(1));
  EXPECT_THROW(published.publish(std::shared_ptr<const int>{}), std::invalid_argument);
  EXPECT_EQ(*published.handle(), 1);
}

// The previous snapshot dies with its last holder, not under the lock.
TEST(Published, TheOldSnapshotLivesUntilItsLastHolderLetsGo) {
  Published<int> published(std::make_shared<const int>(1));
  std::weak_ptr<const int> old = published.handle();
  {
    const auto held = published.handle();
    published.publish(2);
    EXPECT_FALSE(old.expired());
  }
  EXPECT_TRUE(old.expired());
}

// A held lock released for a scope (device I/O in the middle of a section)
// and retaken after: another thread can take the mutex meanwhile.
TEST(Unlocked, ReleasesForItsScopeAndRetakes) {
  struct Guarded {
    Mutex mutex;
    int value DANNAN_GUARDED_BY(mutex) = 0;
  } state;
  Lock lock(state.mutex);
  state.value = 1;
  {
    Unlocked unlocked(lock, state.mutex);
    std::thread other([&] {
      Lock theirs(state.mutex);
      state.value = 2;
    });
    other.join();
  }
  EXPECT_TRUE(lock.owns_lock());
  EXPECT_EQ(state.value, 2);
}

TEST(Principal, ComparesByKindAndId) {
  const Principal node{Principal::Kind::node, "0123"};
  EXPECT_EQ(node, (Principal{Principal::Kind::node, "0123"}));
  EXPECT_NE(node, (Principal{Principal::Kind::directory, "0123"}));
  EXPECT_NE(node, (Principal{Principal::Kind::node, "4567"}));
}

TEST(Published, RefusesNullAtConstructionAndWhenEmpty) {
  Published<int> published;
  EXPECT_THROW(published.publish(Published<int>::Handle{}), std::invalid_argument);
  EXPECT_EQ(published.handle(), nullptr);
  published.publish(1);
  EXPECT_THROW(published.publish(Published<int>::Handle{}), std::invalid_argument);
  EXPECT_EQ(*published.handle(), 1);
  EXPECT_THROW(Published<int>{nullptr}, std::invalid_argument);
}

// A reader gets a snapshot while the one it replaced is being destroyed.
TEST(Published, DestroysThePreviousOutsideItsLock) {
  struct Probe {
    std::function<void()> on_destroy;
    explicit Probe(std::function<void()> f) : on_destroy(std::move(f)) {}
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;
    ~Probe() {
      if (on_destroy) on_destroy();
    }
  };
  Published<Probe> published;
  std::thread reader;
  std::atomic<bool> read{false};
  bool read_during_destruction = false;
  published.publish(std::make_shared<const Probe>([&] {
    reader = std::thread([&] {
      (void)published.handle();
      read = true;
    });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!read && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    read_during_destruction = read;
  }));
  published.publish(std::make_shared<const Probe>(nullptr));
  reader.join();
  EXPECT_TRUE(read_during_destruction);
}

TEST(Published, ReadersSeeWholeSnapshotsInOrder) {
  struct Pair {
    uint64_t a;
    uint64_t b;
  };
  constexpr uint64_t publishes = 20000;
  Published<Pair> published(std::make_shared<const Pair>(Pair{0, 0}));
  std::atomic<bool> done{false};
  std::atomic<int> torn{0};
  std::atomic<int> backwards{0};
  std::vector<std::thread> readers;
  for (int r = 0; r < 4; ++r)
    readers.emplace_back([&] {
      uint64_t last = 0;
      while (!done) {
        const auto snapshot = published.handle();
        if (snapshot->a != snapshot->b) ++torn;
        if (snapshot->a < last) ++backwards;
        last = snapshot->a;
      }
    });
  for (uint64_t i = 1; i <= publishes; ++i) published.publish(Pair{i, i});
  done = true;
  for (auto& reader : readers) reader.join();
  EXPECT_EQ(torn.load(), 0);
  EXPECT_EQ(backwards.load(), 0);
  EXPECT_EQ(published.handle()->a, publishes);
}

}  // namespace
}  // namespace dannan::contract
