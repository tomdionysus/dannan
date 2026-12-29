//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A wait on injected time (0.12.0, the notifying TimeSource; Dagda's stalls under TSan): on a source
// that says when it moves no timer is armed, so a frozen clock with thousands of waits costs
// nothing; on any other source one timer polls by wake_within. Posted, never inline; cancelled,
// never run.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/execution.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/require.hpp>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#include "dannan/contract/time_wait.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::contract {
namespace {

using namespace std::chrono_literals;

// io.run() returns at once when nothing is armed: no handler, no timer.
TEST(TimeWait, OnAWatchingSourceNothingIsArmedUntilTimeReachesIt) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1s, [&] { ++fired; });
  EXPECT_EQ(io.run(), 0u);
  EXPECT_EQ(time.watchers(), 1u);
  time.advance(999ms);
  io.restart();
  EXPECT_EQ(io.run(), 0u);
  EXPECT_EQ(fired, 0);
  time.advance(1ms);
  // Told on this thread, run only on the executor.
  EXPECT_EQ(fired, 0);
  EXPECT_TRUE(wait->over());
  io.restart();
  io.run();
  EXPECT_EQ(fired, 1);
  EXPECT_EQ(time.watchers(), 0u);
  time.advance(1h);
  io.restart();
  io.run();
  EXPECT_EQ(fired, 1);
}

// A cancel after the wait fired, before the executor ran its task, still means the task never runs
// (0.16.0, the coordinating session's ruling on Kvasir's finding), and what the task held is let go
// at the cancel, not when the executor gets round to it.
TEST(TimeWait, ACancelAfterTheFireBeforeTheExecutorRunsMeansTheTaskNeverRuns) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  auto held = std::make_shared<int>(0);
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1s, [&fired, held] { ++fired; });
  held.reset();
  time.advance(1s);
  EXPECT_TRUE(wait->over());
  wait->cancel();
  io.run();
  EXPECT_EQ(fired, 0);
}

// What a cancelled task held is dropped at the cancel, even when the fire's post is still queued.
TEST(TimeWait, ACancelDropsWhatTheTaskHeldAtOnce) {
  boost::asio::io_context io;
  test::SteppedTime time;
  auto held = std::make_shared<int>(0);
  const std::weak_ptr<int> watch = held;
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1s, [held] { (void)held; });
  held.reset();
  time.advance(1s);
  wait->cancel();
  EXPECT_TRUE(watch.expired());
  io.run();
}

// A wait still pending when its io_context is destroyed, on a source destroyed after it, is let go
// with the io_context or with the source, and touches neither once it is gone (clean under ASan): a
// polling wait's strand and timer, a watching wait's executor and its watch.
TEST(TimeWait, AWaitOutlivingItsIoContextIsLetGoCleanly) {
  struct Polled final : TimeSource {
    std::atomic<Clock::rep> at{Clock::now().time_since_epoch().count()};
    TimePoint now() const noexcept override { return TimePoint(Clock::duration(at.load())); }
  };
  test::SteppedTime watching;
  Polled polling;
  {
    boost::asio::io_context io;
    (void)TimeWait::start(io.get_executor(), watching, watching.now() + 1s, [] {});
    (void)TimeWait::start(io.get_executor(), polling, polling.now() + 1s, [] {});
    io.poll();
  }
  // The sources go after the io context, the watching one still holding its wait.
}

TEST(TimeWait, AThousandWaitsOnAFrozenClockArmNothing) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  for (int i = 0; i < 1000; ++i) (void)TimeWait::start(io.get_executor(), time, time.now() + std::chrono::seconds(1 + i % 10), [&] { ++fired; });
  // Held by their watches, not by the caller.
  EXPECT_EQ(io.run(), 0u);
  EXPECT_EQ(time.watchers(), 1000u);
  time.advance(5s);
  io.restart();
  io.run();
  EXPECT_EQ(fired, 500);
  time.advance(5s);
  io.restart();
  io.run();
  EXPECT_EQ(fired, 1000);
  EXPECT_EQ(time.watchers(), 0u);
}

// A wait still watching when its executor's io_context is gone (a node stopped before a stepped clock it was given):
// on a source that says when it moves it holds nothing of the io_context, so the clock lets it go safely.
TEST(TimeWaitDeathTest, AWaitOnAWatchingSourceOutlivesItsIoContext) {
  EXPECT_EXIT(
      {
        {
          test::SteppedTime time;
          {
            boost::asio::io_context io;
            (void)TimeWait::start(io.get_executor(), time, time.now() + 1h, [] {});
          }
        }
        std::exit(0);
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(TimeWait, ATimeAlreadyReachedFiresPostedNotInline) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  (void)TimeWait::start(io.get_executor(), time, time.now(), [&] { ++fired; });
  EXPECT_EQ(fired, 0);
  io.run();
  EXPECT_EQ(fired, 1);
  EXPECT_EQ(time.watchers(), 0u);
}

TEST(TimeWait, ACancelledWaitNeverRuns) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1s, [&] { ++fired; });
  wait->cancel();
  EXPECT_TRUE(wait->over());
  EXPECT_EQ(time.watchers(), 0u);
  time.advance(2s);
  io.run();
  EXPECT_EQ(fired, 0);
  wait->cancel();
}

// expire() ends a wait now, whatever its clock does (0.16.0): its task runs once, posted, and
// neither a later move nor a second expire() or cancel() runs it again. What a client's stop() and
// an early answer end their waits with, on a clock that may never move.
TEST(TimeWait, AnExpiredWaitRunsOnceAtOnceOnAClockThatNeverMoves) {
  boost::asio::io_context io;
  test::SteppedTime time;
  int fired = 0;
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1h, [&] { ++fired; });
  wait->expire();
  EXPECT_EQ(fired, 0);
  EXPECT_TRUE(wait->over());
  EXPECT_EQ(time.watchers(), 0u);
  io.run();
  EXPECT_EQ(fired, 1);
  wait->expire();
  wait->cancel();
  time.advance(2h);
  io.restart();
  io.run();
  EXPECT_EQ(fired, 1);
  // A cancelled wait stays cancelled.
  const auto cancelled = TimeWait::start(io.get_executor(), time, time.now() + 1h, [&] { fired += 100; });
  cancelled->cancel();
  cancelled->expire();
  io.restart();
  io.run();
  EXPECT_EQ(fired, 1);
}

// On a source that does not watch, expire() also lets the polling timer go, so the io_context's
// run() returns at once rather than at the wait's time.
TEST(TimeWait, AnExpiredWaitOnTheRealClockLeavesNoTimer) {
  boost::asio::io_context io;
  const SteadyTimeSource time;
  int fired = 0;
  const auto wait = TimeWait::start(io.get_executor(), time, time.now() + 1h, [&] { ++fired; });
  io.run_one();  // the first poll arms the timer
  wait->expire();
  const auto began = std::chrono::steady_clock::now();
  io.run();
  EXPECT_EQ(fired, 1);
  EXPECT_LT(std::chrono::steady_clock::now() - began, 10s);
}

// The real clock says nothing: one timer, exact.
TEST(TimeWait, OnTheRealClockOneTimerWaits) {
  boost::asio::io_context io;
  const SteadyTimeSource time;
  int fired = 0;
  const auto due = time.now() + 30ms;
  (void)TimeWait::start(io.get_executor(), time, due, [&] { ++fired; });
  io.run();
  EXPECT_EQ(fired, 1);
  EXPECT_GE(time.now(), due);
}

// A source that neither watches nor follows the real clock: polled by wake_within, cancelled while
// its timer is armed.
TEST(TimeWait, ASourceThatDoesNotWatchIsPolledAndMayBeCancelled) {
  struct Polled final : TimeSource {
    std::atomic<Clock::rep> at{Clock::now().time_since_epoch().count()};
    TimePoint now() const noexcept override { return TimePoint(Clock::duration(at.load())); }
  } time;
  boost::asio::io_context io;
  int fired = 0;
  const auto due = time.now() + 1h;
  (void)TimeWait::start(io.get_executor(), time, due, [&] { ++fired; });
  const auto cancelled = TimeWait::start(io.get_executor(), time, due, [&] { fired += 100; });
  // A few polls with the time standing, then it moves past.
  for (int i = 0; i < 3; ++i) io.run_one();
  EXPECT_EQ(fired, 0);
  cancelled->cancel();
  time.at.fetch_add(std::chrono::duration_cast<Clock::duration>(2h).count());
  io.run();
  EXPECT_EQ(fired, 1);
}

// An executor over two io_contexts, each run by its own thread, taking turns: one post goes to the
// first, the next to the second. A wait's poll and its cancel's handler land on different threads.
struct TakingTurns {
  boost::asio::io_context* one;
  boost::asio::io_context* two;
  std::atomic<unsigned>* turn;

  boost::asio::execution_context& query(boost::asio::execution::context_t) const noexcept { return *one; }
  TakingTurns require(boost::asio::execution::blocking_t::never_t) const { return *this; }
  template <typename Function>
  void execute(Function function) const {
    auto& to = turn->fetch_add(1) % 2 == 0 ? *one : *two;
    boost::asio::require(to.get_executor(), boost::asio::execution::blocking.never).execute(std::move(function));
  }
  friend bool operator==(const TakingTurns& a, const TakingTurns& b) noexcept { return a.one == b.one && a.two == b.two && a.turn == b.turn; }
};

// The wait's timer is rearmed by each poll and cancelled by its cancel's handler; on a
// multi-threaded io_context those ran unsynchronised, a data race (Dagda's TSan, 2026-11-29 and
// 2026-12-01). Here the wait has rearmed at least twice before it is cancelled, and its polls and
// the cancel's handler run on different threads: under TSan, unsynchronised, the rearm after the
// count and the cancel are reported as a race on every run. On the wait's own strand they are
// ordered.
TEST(TimeWait, ACancelOnAnotherThreadIsOrderedAfterThePollThatArmedTheTimer) {
  struct Polled final : TimeSource {
    mutable std::atomic<int> polls{0};
    TimePoint now() const noexcept override { return TimePoint(Clock::duration(1)); }
    std::chrono::milliseconds wake_within(std::chrono::milliseconds) const noexcept override {
      ++polls;
      return std::chrono::milliseconds(1);
    }
  } time;
  boost::asio::io_context one;
  boost::asio::io_context two;
  auto keep_one = boost::asio::make_work_guard(one);
  auto keep_two = boost::asio::make_work_guard(two);
  std::thread first([&] { one.run(); });
  std::thread second([&] { two.run(); });
  std::atomic<unsigned> turn{0};
  std::atomic<int> fired{0};
  for (int i = 0; i < 20; ++i) {
    const auto before = time.polls.load();
    const auto wait = TimeWait::start(TakingTurns{&one, &two, &turn}, time, time.now() + 1h, [&] { ++fired; });
    const auto until = std::chrono::steady_clock::now() + 10s;
    while (time.polls.load() < before + 2 && std::chrono::steady_clock::now() < until) std::this_thread::yield();
    ASSERT_GE(time.polls.load(), before + 2);
    wait->cancel();
  }
  // Every post made so far has run once a marker posted after it to each context has.
  for (auto* io : {&one, &two}) {
    std::promise<void> marker;
    boost::asio::post(*io, [&] { marker.set_value(); });
    marker.get_future().wait();
  }
  keep_one.reset();
  keep_two.reset();
  one.stop();
  two.stop();
  first.join();
  second.join();
  EXPECT_EQ(fired.load(), 0);
}

// A source that does not watch, whose first look is held on the io thread until the ender says its end() has returned,
// or two seconds have passed. It counts the looks that were still going when end() returned, and those begun after.
struct HeldLook final : TimeSource {
  mutable std::mutex mutex;
  mutable std::condition_variable moved;
  mutable bool hold = true;
  mutable bool looking = false;
  mutable bool ended = false;
  mutable int torn = 0;
  mutable int after = 0;
  TimePoint now() const noexcept override {
    std::unique_lock lock(mutex);
    if (ended) ++after;
    if (hold) {
      hold = false;
      looking = true;
      moved.notify_all();
      moved.wait_for(lock, 2s, [&] { return ended; });
      if (ended) ++torn;
      looking = false;
    }
    return TimePoint(Clock::duration(1));
  }
};

// Ends a wait on a held source from this thread while its first look runs on the io thread, then lets the io run out.
void end_during_a_look(const std::function<void(TimeWait&)>& end, const HeldLook& time) {
  boost::asio::io_context io;
  auto keep = boost::asio::make_work_guard(io);
  std::thread runner([&] { io.run(); });
  // Not time.now(): the first look is the poll's.
  const auto wait = TimeWait::start(io.get_executor(), time, TimePoint(Clock::duration(1)) + 1h, [] {});
  {
    std::unique_lock lock(time.mutex);
    ASSERT_TRUE(time.moved.wait_for(lock, 10s, [&] { return time.looking; }));
  }
  end(*wait);
  {
    std::lock_guard lock(time.mutex);
    time.ended = true;
  }
  time.moved.notify_all();
  keep.reset();
  runner.join();
}

// The source need outlive a wait only until its cancel() returns (audit fix 3, dc549b32): a look begun on the io thread
// before then has ended by then, and none begins after. Unsynchronised, cancel() returned while the poll was reading
// the source, and a node's waits read a clock already destroyed (ASan, time_wait.cpp poll()).
TEST(TimeWait, ACancelReturnsOnlyAfterALookAtTheSourceHasEnded) {
  HeldLook time;
  end_during_a_look([](TimeWait& wait) { wait.cancel(); }, time);
  EXPECT_EQ(time.torn, 0);
  EXPECT_EQ(time.after, 0);
}

// The same for expire(), which a waiter's stop() ends its waits with.
TEST(TimeWait, AnExpireReturnsOnlyAfterALookAtTheSourceHasEnded) {
  HeldLook time;
  end_during_a_look([](TimeWait& wait) { wait.expire(); }, time);
  EXPECT_EQ(time.torn, 0);
  EXPECT_EQ(time.after, 0);
}

}  // namespace
}  // namespace dannan::contract
