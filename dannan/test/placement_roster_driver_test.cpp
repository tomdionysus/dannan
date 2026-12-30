//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The roster driver (the placement paper, sections 1 and 9): a node founds the roster, joins it and moves the roster
// space onto its set, each step until done, a step not done tried again after the retry. Every port is a fake the test
// answers by hand.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/placement/roster_driver.h"
#include "dannan/status/log.h"

namespace dannan::placement {
namespace {

using namespace std::chrono_literals;

RosterOutcome done() {
  RosterOutcome out;
  out.done = true;
  return out;
}

RosterOutcome not_done(std::string why) {
  RosterOutcome out;
  out.why = std::move(why);
  return out;
}

// Every line a component says, as written.
struct Lines final : status::LogSink {
  std::vector<std::string> lines;
  size_t errors = 0;
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel level, std::string_view, std::string_view message) override {
    lines.emplace_back(message);
    if (level == status::LogLevel::error) ++errors;
  }
  // How many of them hold `part`.
  size_t holding(const std::string& part) const {
    return static_cast<size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; }));
  }
};

struct Fakes {
  boost::asio::io_context io;
  std::shared_ptr<Lines> said = std::make_shared<Lines>();
  // Each call as made: its step's name and its completion.
  std::vector<std::pair<std::string, std::function<void(RosterOutcome)>>> calls;
  std::vector<std::chrono::milliseconds> deadlines;
  std::vector<std::pair<std::chrono::milliseconds, std::function<void()>>> waits;

  RosterDriverPorts::Call call(std::string step) {
    return [this, step](std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(RosterOutcome)> done) {
      deadlines.push_back(deadline);
      calls.emplace_back(step, std::move(done));
    };
  }
  RosterDriverPorts ports() {
    RosterDriverPorts out;
    out.executor = io.get_executor();
    out.found = call("found");
    out.join = call("join");
    out.place = call("place");
    // Its cancel is never called here: the tests run or drop the waits themselves.
    out.schedule = [this](std::chrono::milliseconds after, std::function<void()> task) {
      waits.emplace_back(after, std::move(task));
      return contract::Cancel([] {});
    };
    out.deadline = 5s;
    out.retry = 2s;
    out.log = status::ScopedLogger(said, "roster");
    return out;
  }
  void settle() {
    io.restart();
    io.poll();
  }
  std::vector<std::string> steps() const {
    std::vector<std::string> out;
    for (const auto& [step, _] : calls) out.push_back(step);
    return out;
  }
  // Answers the newest call, which must be `step`'s.
  void answer(const std::string& step, RosterOutcome outcome) {
    ASSERT_FALSE(calls.empty());
    ASSERT_EQ(calls.back().first, step);
    auto finish = std::move(calls.back().second);
    ASSERT_TRUE(finish);
    finish(std::move(outcome));
    settle();
  }
  // Runs the oldest wait, which must be `after` long.
  void wait_out(std::chrono::milliseconds after) {
    ASSERT_FALSE(waits.empty());
    EXPECT_EQ(waits.front().first, after);
    auto task = std::move(waits.front().second);
    waits.erase(waits.begin());
    task();
    settle();
  }
};

// Each step once, in order, each with the deadline given; then nothing more.
TEST(RosterDriver, FoundsJoinsAndPlacesInOrderThenStops) {
  Fakes fakes;
  RosterDriver driver(fakes.ports());
  EXPECT_EQ(driver.standing().step, "idle");
  driver.start();
  fakes.settle();
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found"}));
  EXPECT_EQ(driver.standing().step, "found");
  fakes.answer("found", done());
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "join"}));
  fakes.answer("join", done());
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "join", "place"}));
  fakes.answer("place", done());
  EXPECT_EQ(fakes.calls.size(), 3u);
  EXPECT_TRUE(fakes.waits.empty());
  EXPECT_EQ(driver.standing().step, "done");
  EXPECT_EQ(driver.standing().why, "");
  EXPECT_EQ(fakes.deadlines, (std::vector<std::chrono::milliseconds>{5s, 5s, 5s}));
  // A second start does nothing.
  driver.start();
  fakes.settle();
  EXPECT_EQ(fakes.calls.size(), 3u);
}

// A step that waits says why once, and again only when the reason changes: a node of a cluster not founded tries
// every retry for as long as it runs, and a line at each try filled its log (two lines a second for seventeen hours).
// The tries go on as before, and the standing keeps the newest reason.
TEST(RosterDriver, AStepNotDoneSaysWhyOnceAndAgainOnlyWhenTheReasonChanges) {
  Fakes fakes;
  RosterDriver driver(fakes.ports());
  driver.start();
  fakes.settle();
  for (int i = 0; i < 5; ++i) {
    fakes.answer("found", not_done("no member answered"));
    fakes.wait_out(2s);
  }
  EXPECT_EQ(fakes.calls.size(), 6u);
  EXPECT_EQ(fakes.said->lines.size(), 1u);
  EXPECT_EQ(fakes.said->holding("found not done"), 1u);
  EXPECT_EQ(fakes.said->holding("no member answered"), 1u);
  // Another reason is said, once.
  for (int i = 0; i < 3; ++i) {
    fakes.answer("found", not_done("the deadline passed"));
    fakes.wait_out(2s);
  }
  EXPECT_EQ(fakes.said->lines.size(), 2u);
  EXPECT_EQ(fakes.said->holding("the deadline passed"), 1u);
  EXPECT_EQ(driver.standing().why, "the deadline passed");
  // The first reason come back is a change, and is said.
  fakes.answer("found", not_done("no member answered"));
  fakes.wait_out(2s);
  EXPECT_EQ(fakes.said->lines.size(), 3u);
  EXPECT_EQ(fakes.said->holding("no member answered"), 2u);
  // Done is said, and the next step's reason is its own: said though the step before gave the same.
  fakes.answer("found", done());
  EXPECT_EQ(fakes.said->lines.size(), 4u);
  for (int i = 0; i < 3; ++i) {
    fakes.answer("join", not_done("no member answered"));
    fakes.wait_out(2s);
  }
  EXPECT_EQ(fakes.said->lines.size(), 5u);
  EXPECT_EQ(fakes.said->holding("join not done"), 1u);
  EXPECT_EQ(fakes.calls.size(), 14u);
}

// A step not done waits the retry and is tried again; the later steps wait for it, and the standing says why.
TEST(RosterDriver, AStepNotDoneIsTriedAgainAfterTheRetryAndTheNextWaits) {
  Fakes fakes;
  RosterDriver driver(fakes.ports());
  driver.start();
  fakes.settle();
  fakes.answer("found", not_done("a member proposes nothing yet"));
  EXPECT_EQ(fakes.calls.size(), 1u);
  ASSERT_EQ(fakes.waits.size(), 1u);
  EXPECT_EQ(driver.standing().step, "found");
  EXPECT_EQ(driver.standing().why, "a member proposes nothing yet");
  fakes.wait_out(2s);
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "found"}));
  fakes.answer("found", done());
  fakes.answer("join", not_done("a minority side"));
  EXPECT_EQ(driver.standing().step, "join");
  fakes.wait_out(2s);
  fakes.answer("join", done());
  fakes.answer("place", not_done("the deadline passed"));
  fakes.wait_out(2s);
  fakes.answer("place", done());
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "found", "join", "join", "place", "place"}));
  EXPECT_EQ(driver.standing().step, "done");
  EXPECT_EQ(driver.standing().why, "");
}

// A port that throws is a try not done: said, and tried again after the retry.
TEST(RosterDriver, AStepThatThrowsIsTriedAgain) {
  Fakes fakes;
  auto ports = fakes.ports();
  int thrown = 0;
  ports.found = [&](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> finish) {
    if (thrown++ == 0) throw std::runtime_error("the space is not served");
    fakes.call("found")(deadline, std::move(executor), std::move(finish));
  };
  RosterDriver driver(std::move(ports));
  driver.start();
  fakes.settle();
  EXPECT_TRUE(fakes.calls.empty());
  EXPECT_EQ(driver.standing().why, "the space is not served");
  fakes.wait_out(2s);
  fakes.answer("found", done());
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "join"}));
}

// A driver destroyed while a step is out calls nothing more: neither the answer nor a wait it left goes on.
TEST(RosterDriver, ADriverGoneCallsNothingMore) {
  Fakes fakes;
  {
    RosterDriver driver(fakes.ports());
    driver.start();
    fakes.settle();
  }
  fakes.answer("found", done());
  EXPECT_EQ(fakes.calls.size(), 1u);
  Fakes again;
  {
    RosterDriver driver(again.ports());
    driver.start();
    again.settle();
    again.answer("found", not_done("not yet"));
  }
  again.wait_out(2s);
  EXPECT_EQ(again.calls.size(), 1u);
}

// A stopped driver touches nothing of its own after the stop: an answer queued behind it, a retry wait it left, and a
// start all find it closed and end there (the coordinating session's point 2, 2026-12-30). The check is made under the
// driver's gate, so none of them can be half run when the stop returns. Break: gated() runs its step without looking
// whether the driver is still open.
TEST(RosterDriver, WhatArrivesAfterAStopFindsItClosed) {
  Fakes fakes;
  RosterDriver driver(fakes.ports());
  driver.start();
  fakes.settle();
  fakes.answer("found", not_done("not yet"));
  fakes.wait_out(2s);
  ASSERT_EQ(fakes.calls.size(), 2u);
  const auto said = fakes.said->lines.size();
  // The answer to the second try, and a wait like the first, both after the stop.
  auto answer = std::move(fakes.calls.back().second);
  driver.stop();
  answer(done());
  fakes.settle();
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found", "found"})) << "an answer after the stop moved the driver on";
  EXPECT_EQ(driver.standing().step, "found");
  EXPECT_EQ(fakes.said->lines.size(), said) << "an answer after the stop was said";
  Fakes again;
  RosterDriver waiting(again.ports());
  waiting.start();
  again.settle();
  again.answer("found", not_done("not yet"));
  waiting.stop();
  again.wait_out(2s);
  EXPECT_EQ(again.calls.size(), 1u) << "a retry wait left before the stop tried the step again";
  waiting.start();
  again.settle();
  EXPECT_EQ(again.calls.size(), 1u);
  // A second stop, and the destructor's, wait for nothing and say nothing.
  waiting.stop();
  EXPECT_EQ(again.said->holding("stopping"), 0u);
}

// A stop from inside one of the driver's own steps cannot wait for that step, so the step goes on after it: whatever
// the stop's caller frees next is used by it. Its owner (the node) never stops it so; one that did is a fault, said
// as an error rather than passed over (the coordinating session's point 1, 2026-12-30). The driver still closes.
// Break: the in-step stop returns without a word.
TEST(RosterDriver, AStopFromInsideItsOwnStepIsSaidAsAFault) {
  Fakes fakes;
  auto ports = fakes.ports();
  RosterDriver* self = nullptr;
  ports.found = [&](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> finish) {
    self->stop();
    fakes.call("found")(deadline, std::move(executor), std::move(finish));
  };
  RosterDriver driver(std::move(ports));
  self = &driver;
  driver.start();
  fakes.settle();
  EXPECT_EQ(fakes.said->holding("roster: stopped from inside its own step"), 1u);
  EXPECT_EQ(fakes.said->errors, 1u);
  fakes.answer("found", done());
  EXPECT_EQ(fakes.steps(), (std::vector<std::string>{"found"})) << "the driver stopped in its step went on";
}

// Every port is needed, and the deadline and retry must be positive.
TEST(RosterDriver, ADriverIsBuiltWhole) {
  Fakes fakes;
  EXPECT_NO_THROW(RosterDriver(fakes.ports()));
  const auto refused = [&](const std::function<void(RosterDriverPorts&)>& spoil) {
    auto ports = fakes.ports();
    spoil(ports);
    EXPECT_THROW(RosterDriver(std::move(ports)), std::invalid_argument);
  };
  refused([](RosterDriverPorts& p) { p.executor = {}; });
  refused([](RosterDriverPorts& p) { p.found = {}; });
  refused([](RosterDriverPorts& p) { p.join = {}; });
  refused([](RosterDriverPorts& p) { p.place = {}; });
  refused([](RosterDriverPorts& p) { p.schedule = {}; });
  refused([](RosterDriverPorts& p) { p.deadline = 0ms; });
  refused([](RosterDriverPorts& p) { p.retry = 0ms; });
}

}  // namespace
}  // namespace dannan::placement
