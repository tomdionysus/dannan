//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The step gate a component's steps run through (0.16.0, Node's stop order): a step in hand ends before stop()
// returns, no step starts after it, a second stop is harmless, and a stop from inside a step says so rather than
// waiting for itself. Every case is decided by events; the bounds only keep a fault from hanging the suite.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

#include "dannan/contract/step_gate.h"

namespace dannan::contract {
namespace {

using namespace std::chrono_literals;

// What the stopping thread says, as events.
struct Told {
  std::mutex mutex;
  std::condition_variable changed;
  bool waits = false;
  bool returned = false;
  void tell(bool Told::* what) {
    {
      std::lock_guard lock(mutex);
      this->*what = true;
    }
    changed.notify_all();
  }
};

// Break: stop() does not wait for the step under way (no lock taken, or run() not taking it). The stop then returns
// while the step is held, before the step has ended.
TEST(StepGate, AStopWaitsForTheStepUnderWayToEnd) {
  StepGate gate;
  std::promise<void> entered, release;
  auto released = release.get_future().share();
  std::atomic<bool> ended{false};
  std::thread stepper([&] {
    gate.run([&] {
      entered.set_value();
      (void)released.wait_for(30s);
      ended.store(true);
    });
  });
  ASSERT_EQ(entered.get_future().wait_for(30s), std::future_status::ready);
  Told told;
  std::atomic<bool> ended_at_return{false};
  StepGate::Stopped how = StepGate::Stopped::idle;
  std::thread stopper([&] {
    how = gate.stop([&] { told.tell(&Told::waits); });
    ended_at_return.store(ended.load());
    told.tell(&Told::returned);
  });
  // Whichever comes first: the stop saying it waits (the gate) or the stop returned (the fault).
  bool waits = false, returned = false;
  {
    std::unique_lock lock(told.mutex);
    told.changed.wait_for(lock, 30s, [&] { return told.waits || told.returned; });
    waits = told.waits;
    returned = told.returned;
  }
  EXPECT_FALSE(returned) << "the stop returned while a step was under way";
  EXPECT_TRUE(waits) << "the stop did not say it waits";
  release.set_value();
  stopper.join();
  stepper.join();
  EXPECT_TRUE(ended_at_return.load()) << "the stop returned before the step ended";
  EXPECT_EQ(how, StepGate::Stopped::waited);
}

// Break: run() does not look at the gate after taking it. A step asked for after the stop runs.
TEST(StepGate, NoStepStartsAfterTheStop) {
  StepGate gate;
  EXPECT_EQ(gate.stop(), StepGate::Stopped::idle);
  bool ran = false;
  gate.run([&] { ran = true; });
  EXPECT_FALSE(ran);
}

// A step before the stop runs on the caller's thread, at once.
TEST(StepGate, AStepBeforeTheStopRunsNow) {
  StepGate gate;
  const auto caller = std::this_thread::get_id();
  std::thread::id on;
  gate.run([&] { on = std::this_thread::get_id(); });
  EXPECT_EQ(on, caller);
}

// Break: a second stop asserts, throws, or waits for a lock the first left held. It is harmless and finds nothing
// under way; the destructor after it is harmless too.
TEST(StepGate, ASecondStopIsHarmless) {
  auto gate = std::make_unique<StepGate>();
  EXPECT_EQ(gate->stop(), StepGate::Stopped::idle);
  bool waited = false;
  EXPECT_EQ(gate->stop([&] { waited = true; }), StepGate::Stopped::idle);
  EXPECT_FALSE(waited);
  gate.reset();
}

// Break: a stop from inside one of the gate's own steps waits for that step, which is its caller: a deadlock. It
// closes the gate and says the step goes on after; the step itself is not cut short.
TEST(StepGate, AStopFromInsideItsOwnStepSaysSoAndDoesNotWait) {
  StepGate gate;
  std::promise<StepGate::Stopped> told;
  std::atomic<bool> after{false};
  std::thread stepper([&] {
    gate.run([&] {
      told.set_value(gate.stop());
      after.store(true);
    });
  });
  auto how = told.get_future();
  ASSERT_EQ(how.wait_for(30s), std::future_status::ready) << "the stop waited for its own step";
  EXPECT_EQ(how.get(), StepGate::Stopped::inside);
  stepper.join();
  EXPECT_TRUE(after.load());
  bool ran = false;
  gate.run([&] { ran = true; });
  EXPECT_FALSE(ran) << "the gate stayed open after a stop from inside a step";
}

// Break: a step run from inside another, on its thread, takes the gate again and deadlocks behind a stop waiting
// for the outer step. It runs as part of the outer step while the gate is open, and not after a stop from inside.
TEST(StepGate, AStepInsideAStepRunsAsPartOfIt) {
  StepGate gate;
  bool inner = false, after_stop = false;
  gate.run([&] {
    gate.run([&] { inner = true; });
    (void)gate.stop();
    gate.run([&] { after_stop = true; });
  });
  EXPECT_TRUE(inner);
  EXPECT_FALSE(after_stop);
}

// Two gates are apart: a stop of one from inside the other's step waits as from outside, and finds it idle.
TEST(StepGate, AStopInsideAnotherGatesStepIsFromOutside) {
  StepGate outer, inner;
  StepGate::Stopped how = StepGate::Stopped::inside;
  outer.run([&] { how = inner.stop(); });
  EXPECT_EQ(how, StepGate::Stopped::idle);
  bool ran = false;
  outer.run([&] { ran = true; });
  EXPECT_TRUE(ran);
}

}  // namespace
}  // namespace dannan::contract
