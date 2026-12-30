//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The server's request scheduler, without sockets: the inventory's
// transport row "server request classes with byte-bounded queues per class,
// a fast-control allow-list, an ordered pool with per-peer FIFO, rejection
// counters, per-type and per-frame timings", and "a queued request can be
// promoted or cancelled". Laws 1 to 4: each class has its own executor, so
// no class waits behind another's held workers.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "dannan/membership/membership.h"
#include "dannan/net/scheduler.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::net {
namespace {

using namespace std::chrono_literals;
using sched::FrameType;

constexpr MessageType have_object = message_type("test/have_object");
constexpr MessageType get_object = message_type("test/get_object");
constexpr MessageType put_object = message_type("test/put_object");
constexpr MessageType put_commit = message_type("test/put_metadata_commit");
constexpr MessageType accept_commit = message_type("test/accept_metadata_commit");

std::shared_ptr<const RouteTable> routes() {
  auto table = RouteTable::with_dannan_types();
  table.add({"test/have_object", Lanes::control, Frames::any, false});
  table.add({"test/get_object", Lanes::data, Frames::not_control, false});
  table.add({"test/put_object", Lanes::data, Frames::not_control, false});
  table.add({"test/put_metadata_commit", Lanes::control, Frames::any, false, false, true});
  table.add({"test/accept_metadata_commit", Lanes::control, Frames::any, false, false, true});
  return std::make_shared<const RouteTable>(std::move(table));
}

membership::NodeRecord peer(uint8_t n) {
  membership::NodeRecord node;
  node.id.bytes[0] = n;
  return node;
}

// Submits a request and returns a future for its answer.
std::future<Message> ask(RequestScheduler& scheduler, const membership::NodeRecord& from, uint64_t id, MessageType type, FrameType frame, Bytes payload = {}) {
  auto answer = std::make_shared<std::promise<Message>>();
  auto future = answer->get_future();
  scheduler.submit(from, Frame{id, frame, {type, std::move(payload), {}}}, Reply([answer](Message reply) { answer->set_value(std::move(reply)); }));
  return future;
}

bool answered_within(std::future<Message>& future, std::chrono::milliseconds bound) { return future.wait_for(bound) == std::future_status::ready; }

// Answers a handler kept to give later, from another thread.
struct Kept {
  std::mutex mutex;
  std::vector<Answer> answers;
  size_t size() {
    std::lock_guard lock(mutex);
    return answers.size();
  }
  std::vector<Answer> take() {
    std::lock_guard lock(mutex);
    return std::exchange(answers, {});
  }
};

bool waits_for(const std::function<bool()>& done, std::chrono::milliseconds bound) {
  const auto until = std::chrono::steady_clock::now() + bound;
  while (!done() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(2ms);
  return done();
}

// A scheduler given no log says so; one that wants none is given a NullSink.
TEST(Scheduler, NeedsALog) {
  const auto handled = [](const membership::NodeRecord&, FrameType, const Message&, Answer&) { return Handled::processed(); };
  EXPECT_THROW(RequestScheduler(routes(), ServerLimits{}, handled, &ledger_clock, nullptr), std::invalid_argument);
  EXPECT_NO_THROW(RequestScheduler(routes(), ServerLimits{}, handled, &ledger_clock, std::make_shared<status::NullSink>()));
}

// A job whose session closed while it waited is not started: its asker has gone and no reply can
// reach it. One worker takes the class's jobs in order, so once the job behind it is answered, the
// closed session's job has been passed over, or run.
TEST(Scheduler, AJobWhoseSessionClosedIsNotStarted) {
  ServerLimits limits;
  limits.control_workers = 1;
  std::atomic<int> started_closed{0};
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer&) {
        if (request.payload == Bytes{1}) ++started_closed;
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto closed = std::make_shared<std::atomic<bool>>(true);
  scheduler.submit(peer(1), Frame{1, FrameType::control, {have_object, Bytes{1}, {}}, closed}, Reply([](Message) {}));
  auto behind = ask(scheduler, peer(1), 3, have_object, FrameType::control, Bytes{2});
  ASSERT_TRUE(answered_within(behind, 5s));
  EXPECT_EQ(started_closed.load(), 0);
  scheduler.stop();
}

// Background work always happens (the maintainer's rule: a tenth, never nought): while foreground
// requests never run out, loader and speculative requests still have their tenth of the turns each,
// and foreground keeps at least half. One worker, held until all are queued, and jobs of one size,
// so the turns are counted in the order they were given.
TEST(Scheduler, BackgroundWorkHasItsTenthUnderASteadyForeground) {
  ServerLimits limits;
  limits.data_workers = 1;
  limits.foreground_data_reserve = 0;
  test::Gate gate;
  std::mutex mutex;
  std::vector<FrameType> turns;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType frame, const Message& request, Answer&) {
        if (request.type == put_object) {
          gate.enter_and_wait();
          return Handled::processed();
        }
        std::lock_guard lock(mutex);
        turns.push_back(frame);
        return Handled::processed();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  const test::GateOpener opener(gate);
  auto held = ask(scheduler, peer(1), 1, put_object, FrameType::foreground);
  ASSERT_TRUE(gate.wait_for_entries(1));
  std::vector<std::future<Message>> asked;
  uint64_t id = 3;
  for (int i = 0; i < 100; ++i) {
    for (const auto frame : {FrameType::foreground, FrameType::loader, FrameType::speculative}) {
      asked.push_back(ask(scheduler, peer(1), id, get_object, frame, Bytes(1000)));
      id += 2;
    }
  }
  gate.open();
  for (auto& answer : asked) ASSERT_TRUE(answered_within(answer, 5s));
  ASSERT_TRUE(answered_within(held, 5s));
  std::lock_guard lock(mutex);
  ASSERT_EQ(turns.size(), 300u);
  // Foreground was still queued through all of these: it had a hundred of its own.
  const auto of = [&](FrameType frame) { return std::count(turns.begin(), turns.begin() + 100, frame); };
  EXPECT_GE(of(FrameType::loader), 10);
  EXPECT_GE(of(FrameType::speculative), 10);
  EXPECT_GE(of(FrameType::foreground), 50);
}

// (g5): the rounds of an agreement read its caller named loader work are served within the loader's share on the node that
// answers them, though foreground requests never run out there: each is a turn of its own, asked for before the last is spent.
TEST(Scheduler, AnAgreementReadNamedLoaderIsAnsweredUnderASteadyForeground) {
  ServerLimits limits;
  limits.data_workers = 1;
  limits.foreground_data_reserve = 0;
  test::Gate gate;
  std::mutex mutex;
  std::vector<MessageType> turns;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer&) {
        if (request.type == put_object) {
          gate.enter_and_wait();
          return Handled::processed();
        }
        std::lock_guard lock(mutex);
        turns.push_back(request.type);
        return Handled::processed();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  const test::GateOpener opener(gate);
  auto held = ask(scheduler, peer(1), 1, put_object, FrameType::foreground);
  ASSERT_TRUE(gate.wait_for_entries(1));
  std::vector<std::future<Message>> asked;
  uint64_t id = 3;
  for (int i = 0; i < 100; ++i, id += 2) asked.push_back(ask(scheduler, peer(1), id, get_object, FrameType::foreground, Bytes(1000)));
  const std::vector<MessageType> rounds{message::agree_prepare, message::agree_fetch, message::agree_accept};
  for (const auto round : rounds) {
    asked.push_back(ask(scheduler, peer(1), id, round, FrameType::loader, Bytes(1000)));
    id += 2;
  }
  gate.open();
  for (auto& answer : asked) ASSERT_TRUE(answered_within(answer, 5s));
  ASSERT_TRUE(answered_within(held, 5s));
  std::lock_guard lock(mutex);
  ASSERT_EQ(turns.size(), 103u);
  // A tenth of the turns: the third of them comes within some thirty, with seventy of the foreground's still queued.
  for (const auto round : rounds) EXPECT_LT(std::find(turns.begin(), turns.end(), round) - turns.begin(), 35) << "round " << static_cast<uint64_t>(round);
}

// A stopped scheduler takes no job, not even one handled on its arrival: whatever reaches it from a
// session still closing is not run. The arrival-handled kind shows it, being run inline or not at all.
TEST(Scheduler, AStoppedSchedulerRunsNothingMore) {
  constexpr MessageType arrived = message_type("test/arrived");
  auto table = RouteTable::with_dannan_types();
  Registration on_arrival;
  on_arrival.name = "test/arrived";
  on_arrival.frames = Frames::any;
  on_arrival.notification = true;
  on_arrival.on_session = true;
  table.add(on_arrival);
  std::atomic<int> handled{0};
  RequestScheduler scheduler(
      std::make_shared<const RouteTable>(std::move(table)), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message&, Answer&) {
        ++handled;
        return Handled::processed();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  scheduler.submit(peer(1), Frame{0, FrameType::control, {arrived, {}, {}}}, Reply{});
  ASSERT_EQ(handled.load(), 1);
  scheduler.stop();
  scheduler.submit(peer(1), Frame{0, FrameType::control, {arrived, {}, {}}}, Reply{});
  EXPECT_EQ(handled.load(), 1);
}

// A handler may answer later from any thread: a deferred request holds no
// worker, so many more wait than there are workers, the class's other work
// still runs, and every answer arrives (P8: a group commit answers from its
// committer).
TEST(Scheduler, ADeferredRequestHoldsNoWorker) {
  ServerLimits limits;
  limits.data_workers = 2;
  limits.foreground_data_reserve = 1;
  Kept kept;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer& answer) {
        if (request.type != put_object) return Handled::processed({message::ok, {}, {}});
        std::lock_guard lock(kept.mutex);
        kept.answers.push_back(std::move(answer));
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> waiting;
  for (uint64_t i = 0; i < 50; ++i) waiting.push_back(ask(scheduler, peer(1), 2 * i + 1, put_object, FrameType::loader, Bytes{static_cast<uint8_t>(i)}));
  ASSERT_TRUE(waits_for([&] { return kept.size() == 50; }, 2s)) << kept.size() << " of 50 reached the handler";
  auto other = ask(scheduler, peer(2), 1001, get_object, FrameType::loader);
  EXPECT_TRUE(answered_within(other, 1s));
  for (auto& future : waiting) EXPECT_FALSE(answered_within(future, 0ms));
  std::thread committer([answers = kept.take()]() mutable {
    for (auto& answer : answers) answer(Message{message::ok, {}, {}});
  });
  committer.join();
  for (auto& future : waiting) {
    ASSERT_TRUE(answered_within(future, 2s));
    EXPECT_EQ(future.get().type, message::ok);
  }
  EXPECT_EQ(scheduler.stats().message_timings[put_object].deferred, 50u);
}

// Deferred work is bounded per class: past the bound a request of that class
// is refused at once, as a full queue's is, while another class goes on; an
// answer given makes room again.
TEST(Scheduler, DeferredWorkIsBoundedPerClass) {
  ServerLimits limits;
  limits.max_deferred = 4;
  // The class's bound is what is under test: one peer may take all of it here (0.12.0's per-peer
  // share would otherwise stop it at one; its own test is below).
  limits.max_deferred_per_peer = 4;
  // Each kept answer by its request's tag (the payload's one byte): workers
  // run side by side, so the order they are kept in is any order.
  std::mutex mutex;
  std::map<uint8_t, Answer> kept;
  const auto count = [&] {
    std::lock_guard lock(mutex);
    return kept.size();
  };
  const auto give = [&](uint8_t tag) {
    Answer answer;
    {
      std::lock_guard lock(mutex);
      answer = std::move(kept.at(tag));
      kept.erase(tag);
    }
    answer(Message{message::ok, {}, {}});
  };
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer& answer) {
        std::lock_guard lock(mutex);
        kept.emplace(request.payload.at(0), std::move(answer));
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> held;
  for (uint8_t i = 0; i < 4; ++i) held.push_back(ask(scheduler, peer(1), 2 * i + 1, put_object, FrameType::loader, Bytes{i}));
  ASSERT_TRUE(waits_for([&] { return count() == 4; }, 2s));
  auto refused = ask(scheduler, peer(1), 101, put_object, FrameType::loader, Bytes{50});
  ASSERT_TRUE(answered_within(refused, 1s));
  EXPECT_EQ(refused.get().type, message::error);
  EXPECT_EQ(scheduler.stats().rejected, 1u);
  auto foreground = ask(scheduler, peer(2), 201, get_object, FrameType::foreground, Bytes{60});
  ASSERT_TRUE(waits_for([&] { return count() == 5; }, 2s)) << "another class is not held by the loader's bound";
  give(0);
  ASSERT_TRUE(answered_within(held[0], 2s));
  auto next = ask(scheduler, peer(1), 103, put_object, FrameType::loader, Bytes{70});
  EXPECT_TRUE(waits_for([&] { return count() == 5; }, 2s)) << "an answer makes room";
  for (const uint8_t tag : std::initializer_list<uint8_t>{1, 2, 3, 60, 70}) give(tag);
  for (size_t i = 1; i < held.size(); ++i) EXPECT_TRUE(answered_within(held[i], 2s));
  EXPECT_TRUE(answered_within(foreground, 2s));
  EXPECT_TRUE(answered_within(next, 2s));
}

// 0.12.0 (Macha): one peer holds at most its share of a class's deferred work, a quarter of the
// class's bound by default, so it cannot take the whole allowance; another peer still gets in.
TEST(Scheduler, APeerHoldsAtMostItsShareOfAClass) {
  ServerLimits limits;
  limits.max_deferred = 8;
  Kept kept;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&, Answer& answer) {
        std::lock_guard lock(kept.mutex);
        kept.answers.push_back(std::move(answer));
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> held;
  for (uint8_t i = 0; i < 2; ++i) held.push_back(ask(scheduler, peer(1), 2 * i + 1, put_object, FrameType::loader, Bytes{i}));
  ASSERT_TRUE(waits_for([&] { return kept.size() == 2; }, 2s));
  auto refused = ask(scheduler, peer(1), 101, put_object, FrameType::loader, Bytes{50});
  ASSERT_TRUE(answered_within(refused, 1s));
  EXPECT_EQ(refused.get().type, message::error);
  auto other = ask(scheduler, peer(2), 201, put_object, FrameType::loader, Bytes{60});
  EXPECT_TRUE(waits_for([&] { return kept.size() == 3; }, 2s)) << "another peer is not held by the first's share";
  for (auto& answer : kept.take()) answer(Message{message::ok, {}, {}});
  for (auto& future : held) EXPECT_TRUE(answered_within(future, 2s));
  EXPECT_TRUE(answered_within(other, 2s));
  // Answered, the first peer has its share back.
  auto again = ask(scheduler, peer(1), 103, put_object, FrameType::loader, Bytes{70});
  EXPECT_TRUE(waits_for([&] { return kept.size() == 1; }, 2s));
  for (auto& answer : kept.take()) answer(Message{message::ok, {}, {}});
  EXPECT_TRUE(answered_within(again, 2s));
}

// 0.12.0 (Macha): what a deferring handler holds for its answer is charged to the ledger, under
// its own owner, until the answer goes; a hold the ledger refuses answers 503 at once.
TEST(Scheduler, WhatADeferredAnswerHoldsIsChargedUntilItIsGiven) {
  sched::RetainedMemoryLedger memory(1 << 20, 64 << 10, 256 << 10, 64 << 10, 64 << 10, &ledger_clock);
  Kept kept;
  std::atomic<int> refusals{0};
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer& answer) {
        if (!answer.hold(request.payload.at(0) == 1 ? (100u << 10) : (64u << 20))) {
          ++refusals;
          return Handled::deferred();
        }
        std::lock_guard lock(kept.mutex);
        kept.answers.push_back(std::move(answer));
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>(), &memory);
  const auto held = [&] {
    const auto stats = memory.stats();
    const auto found = stats.owner_bytes.find(sched::MemoryOwner::deferred_reply);
    return found == stats.owner_bytes.end() ? uint64_t{0} : found->second;
  };
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, Bytes{1});
  ASSERT_TRUE(waits_for([&] { return kept.size() == 1; }, 2s));
  EXPECT_EQ(held(), 100u << 10);
  for (auto& kept_answer : kept.take()) kept_answer(Message{message::ok, {}, {}});
  ASSERT_TRUE(answered_within(answer, 2s));
  EXPECT_EQ(answer.get().type, message::ok);
  EXPECT_EQ(held(), 0u);
  auto too_much = ask(scheduler, peer(1), 3, put_object, FrameType::loader, Bytes{2});
  ASSERT_TRUE(answered_within(too_much, 2s));
  const auto refusal = too_much.get();
  ASSERT_TRUE(refusal_of(refusal));
  EXPECT_EQ(refusal_of(refusal)->status, 503);
  // The 503 goes from inside hold(), so the caller can have it before the handler counts it
  // (hosted CI, 0.12.3 and develop on 2026-11-29): waited for, not read at once.
  EXPECT_TRUE(waits_for([&] { return refusals.load() == 1; }, 2s));
  EXPECT_EQ(held(), 0u);
}

// An answer dropped without being given refuses the call, so a caller never
// waits out its deadline on a handler that lost it, and it frees its place.
TEST(Scheduler, AnAnswerDroppedUnansweredRefusesTheCall) {
  ServerLimits limits;
  limits.max_deferred = 1;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&, Answer& answer) {
        std::thread([dropped = std::move(answer)]() mutable { (void)dropped; }).join();
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto first = ask(scheduler, peer(1), 1, put_object, FrameType::loader);
  ASSERT_TRUE(answered_within(first, 2s));
  const auto refusal = first.get();
  EXPECT_EQ(refusal.type, message::error);
  ASSERT_TRUE(refusal_of(refusal));
  EXPECT_EQ(refusal_of(refusal)->code, "abandoned");
  auto second = ask(scheduler, peer(1), 3, put_object, FrameType::loader);
  ASSERT_TRUE(answered_within(second, 2s));
  EXPECT_EQ(refusal_of(second.get()).value_or(Refusal{}).code, "abandoned") << "the dropped answer freed its place: the second ran rather than being refused";
}

// A request is charged under the scheduler's own lock: no other holder's shed callback is run there, which may wait for that very
// lock (0.16.0).
TEST(Scheduler, AFullLedgerAsksNoOtherHolderToGiveBack) {
  sched::RetainedMemoryLedger memory(1 << 20, 64 << 10, 256 << 10, 64 << 10, 64 << 10, &ledger_clock);
  std::atomic<int> asked{0};
  const auto cache = memory.try_acquire(sched::WorkClass::speculative, sched::MemoryOwner::hosted, 950 << 10, true, [&] { ++asked; });
  ASSERT_TRUE(cache);
  RequestScheduler scheduler(
      routes(), ServerLimits{}, [&](const membership::NodeRecord&, FrameType, const Message&, Answer&) { return Handled::processed({message::ok, {}, {}}); },
      &ledger_clock, std::make_shared<status::NullSink>(), &memory);
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, Bytes(64 << 10, 1));
  ASSERT_TRUE(answered_within(answer, 2s));
  EXPECT_TRUE(refusal_of(answer.get()));
  EXPECT_EQ(asked.load(), 0);
}

// The other side: what a handler holds for its answer of a loader request may first ask other holders to give back, and
// their shed callbacks run there, on the handler's thread (Answer::hold).
TEST(Scheduler, AHoldRunsOtherHoldersShedCallbacksOnTheHandlersThread) {
  sched::RetainedMemoryLedger memory(1 << 20, 64 << 10, 256 << 10, 64 << 10, 64 << 10, &ledger_clock);
  std::mutex seen;
  std::thread::id shed_on;
  std::thread::id handled_on;
  std::atomic<int> asked{0};
  const auto cache = memory.try_acquire(sched::WorkClass::speculative, sched::MemoryOwner::hosted, 800 << 10, true, [&] {
    std::lock_guard lock(seen);
    shed_on = std::this_thread::get_id();
    ++asked;
  });
  ASSERT_TRUE(cache);
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message&, Answer& answer) {
        {
          std::lock_guard lock(seen);
          handled_on = std::this_thread::get_id();
        }
        if (!answer.hold(300 << 10)) return Handled::deferred();
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>(), &memory);
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, Bytes{1});
  ASSERT_TRUE(answered_within(answer, 2s));
  std::lock_guard lock(seen);
  EXPECT_GE(asked.load(), 1);
  EXPECT_EQ(shed_on, handled_on);
}

// A deferred request's bytes stay charged until it is answered, not until its
// handler returns.
TEST(Scheduler, ADeferredRequestIsChargedUntilAnswered) {
  sched::RetainedMemoryLedger memory(1 << 20, 64 << 10, 256 << 10, 64 << 10, 64 << 10, &ledger_clock);
  Kept kept;
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message&, Answer& answer) {
        std::lock_guard lock(kept.mutex);
        kept.answers.push_back(std::move(answer));
        return Handled::deferred();
      },
      &ledger_clock, std::make_shared<status::NullSink>(), &memory);
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, Bytes(64 << 10, 1));
  ASSERT_TRUE(waits_for([&] { return kept.size() == 1; }, 2s));
  std::this_thread::sleep_for(20ms);
  EXPECT_GE(memory.stats().used_bytes, 64u << 10);
  for (auto& given : kept.take()) given(Message{message::ok, {}, {}});
  ASSERT_TRUE(answered_within(answer, 2s));
  EXPECT_EQ(memory.stats().used_bytes, 0u);
}

// A handler given the request by value owns it: it takes the payload the
// peer sent without copying it (Macha copied every request into its own
// type).
TEST(Scheduler, AHandlerTakesTheRequestWithoutACopy) {
  std::promise<const uint8_t*> taken;
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, Message request, Answer&) {
        const Bytes payload = std::move(request.payload);
        taken.set_value(payload.data());
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  Bytes payload(4096, 7);
  const auto* sent = payload.data();
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, std::move(payload));
  ASSERT_TRUE(answered_within(answer, 2s));
  EXPECT_EQ(taken.get_future().get(), sent);
}

// Every class keeps answering while another class's workers are all held.
TEST(Scheduler, HeldWorkersOfOneClassNeverDelayAnother) {
  struct Case {
    const char* name;
    MessageType held;
    FrameType frame;
    size_t count;
    size_t entries;
    std::vector<std::pair<MessageType, FrameType>> prompt;
  };
  const std::vector<Case> cases{
      {"every DATA worker on speculative puts",
       put_object,
       FrameType::speculative,
       8,
       6,
       {{message::ping, FrameType::control}, {message::members, FrameType::control}}},
      {"both control workers on slow handlers",
       have_object,
       FrameType::control,
       2,
       2,
       {{message::ping, FrameType::control}, {message::members, FrameType::control}}},
      {"loader puts on the DATA workers", put_object, FrameType::loader, 8, 6, {{get_object, FrameType::foreground}}},
  };
  for (const auto& c : cases) {
    test::Gate gate;
    test::GateOpener opener(gate);
    RequestScheduler scheduler(
        routes(), ServerLimits{},
        [&](const membership::NodeRecord&, FrameType frame, const Message& request) {
          if (request.type == c.held && frame == c.frame) gate.enter_and_wait();
          return Handled::processed({message::ok, {}, {}});
        },
        &ledger_clock, std::make_shared<status::NullSink>());
    std::vector<std::future<Message>> held;
    for (size_t i = 0; i < c.count; ++i) held.push_back(ask(scheduler, peer(1), 2 * i + 1, c.held, c.frame));
    ASSERT_TRUE(gate.wait_for_entries(c.entries)) << c.name;
    for (const auto& [type, frame] : c.prompt) {
      auto answer = ask(scheduler, peer(2), 1001, type, frame);
      EXPECT_TRUE(answered_within(answer, 1s)) << c.name << ": " << scheduler.routes().name(type);
    }
    gate.open();
    for (auto& future : held) EXPECT_TRUE(answered_within(future, 2s)) << c.name;
  }
}

// Ordered work: one job per peer at a time, in arrival order, while another
// peer's job may run beside it.
TEST(Scheduler, OrderedWorkKeepsEachPeersOrderAndRunsPeersSideBySide) {
  test::Gate first;
  test::GateOpener opener(first);
  std::mutex mutex;
  std::vector<uint8_t> first_peer;
  std::atomic_bool second_peer_ran{false};
  std::atomic_bool first_peer_second_ran{false};
  ServerLimits limits;
  limits.ordered_workers = 2;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord& from, FrameType, const Message& request) {
        if (from.id.bytes[0] == 1) {
          {
            std::lock_guard lock(mutex);
            first_peer.push_back(request.payload.front());
          }
          if (request.payload.front() == 1) first.enter_and_wait();
          if (request.payload.front() == 2) first_peer_second_ran = true;
        } else {
          second_peer_ran = true;
        }
        return Handled::processed({message::ok, Bytes{1}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto a1 = ask(scheduler, peer(1), 1, put_commit, FrameType::control, Bytes{1});
  ASSERT_TRUE(first.wait_for_entries(1));
  auto a2 = ask(scheduler, peer(1), 3, put_commit, FrameType::control, Bytes{2});
  auto b1 = ask(scheduler, peer(2), 1, put_commit, FrameType::control, Bytes{3});
  EXPECT_TRUE(answered_within(b1, 2s));
  EXPECT_TRUE(second_peer_ran.load());
  EXPECT_FALSE(first_peer_second_ran.load());
  first.open();
  EXPECT_TRUE(answered_within(a1, 2s));
  EXPECT_TRUE(answered_within(a2, 2s));
  std::lock_guard lock(mutex);
  EXPECT_EQ(first_peer, (std::vector<uint8_t>{1, 2}));
}

// A commit's control-class mutation is taken before queued background ones,
// and background work cannot fill the queue they share.
TEST(Scheduler, ControlClassOrderedWorkGoesFirstAndKeepsAQuarterOfTheQueue) {
  test::Gate first;
  test::GateOpener opener(first);
  std::mutex mutex;
  std::vector<uint8_t> order;
  ServerLimits limits;
  limits.ordered_workers = 1;
  limits.ordered_pending_jobs = 4;
  limits.ordered_pending_bytes = 64;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request) {
        const auto tag = request.payload.front();
        if (tag == 1) first.enter_and_wait();
        std::lock_guard lock(mutex);
        order.push_back(tag);
        return Handled::processed({message::ok, Bytes{1}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto running = ask(scheduler, peer(1), 1, put_commit, FrameType::speculative, Bytes{1});
  ASSERT_TRUE(first.wait_for_entries(1));
  auto b2 = ask(scheduler, peer(2), 1, put_commit, FrameType::speculative, Bytes{2});
  auto b3 = ask(scheduler, peer(3), 1, put_commit, FrameType::speculative, Bytes{3});
  auto b4 = ask(scheduler, peer(4), 1, put_commit, FrameType::speculative, Bytes{4});
  // Three of four slots are background's: a fourth queued is refused.
  auto refused = ask(scheduler, peer(5), 1, put_commit, FrameType::speculative, Bytes{6});
  ASSERT_TRUE(answered_within(refused, 2s));
  EXPECT_EQ(refused.get().type, message::error);
  auto commit = ask(scheduler, peer(6), 1, accept_commit, FrameType::control, Bytes{5});
  first.open();
  for (auto* future : {&running, &b2, &b3, &b4, &commit}) EXPECT_TRUE(answered_within(*future, 2s));
  std::lock_guard lock(mutex);
  EXPECT_EQ(order, (std::vector<uint8_t>{1, 5, 2, 3, 4}));
  EXPECT_EQ(scheduler.stats().ordered_rejected, 1u);
}

// The share kept for control-class work is the caller's (0.13.0, the audit): with half of four
// kept, background work queues two; with none kept, all four.
TEST(Scheduler, TheOrderedControlShareIsTheCallers) {
  for (const auto& [share, background] : std::vector<std::pair<size_t, size_t>>{{50, 2}, {0, 4}}) {
    test::Gate first;
    test::GateOpener opener(first);
    ServerLimits limits;
    limits.ordered_workers = 1;
    limits.ordered_pending_jobs = 4;
    limits.ordered_pending_bytes = 64;
    limits.ordered_control_share = share;
    RequestScheduler scheduler(
        routes(), limits,
        [&](const membership::NodeRecord&, FrameType, const Message& request) {
          if (request.payload.front() == 1) first.enter_and_wait();
          return Handled::processed({message::ok, Bytes{1}, {}});
        },
        &ledger_clock, std::make_shared<status::NullSink>());
    auto running = ask(scheduler, peer(1), 1, put_commit, FrameType::speculative, Bytes{1});
    ASSERT_TRUE(first.wait_for_entries(1));
    std::vector<std::future<Message>> queued;
    for (size_t i = 0; i < background; ++i)
      queued.push_back(ask(scheduler, peer(static_cast<uint8_t>(2 + i)), 1, put_commit, FrameType::speculative, Bytes{2}));
    auto refused = ask(scheduler, peer(9), 1, put_commit, FrameType::speculative, Bytes{3});
    ASSERT_TRUE(answered_within(refused, 2s)) << share;
    EXPECT_EQ(refused.get().type, message::error) << share;
    first.open();
    EXPECT_TRUE(answered_within(running, 2s));
    for (auto& future : queued) EXPECT_TRUE(answered_within(future, 2s)) << share;
    EXPECT_EQ(scheduler.stats().ordered_rejected, 1u) << share;
  }
}

// Every class's queue is bounded in bytes; a request larger than the whole bound can never be
// served, so it is answered at once with a refusal that stands, 413 too_large, never queued, and
// counted (the capacity ruling, 2026-12-13: it was "try later", and a sender retried until its
// deadline). A request that would fit an empty queue is refused to try later: see the next test.
TEST(Scheduler, AQueueOverItsByteBoundRefusesAndCounts) {
  test::Gate gate;
  test::GateOpener opener(gate);
  ServerLimits limits;
  limits.fast_control_pending_bytes = 1;
  limits.control_pending_bytes = 1;
  limits.data_pending_bytes = 1;
  limits.ordered_pending_bytes = 8;
  std::atomic<int> calls{0};
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        ++calls;
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto fast = ask(scheduler, peer(1), 1, message::ping, FrameType::control, Bytes(2, 0));
  auto control = ask(scheduler, peer(1), 3, have_object, FrameType::control, Bytes(2, 0));
  auto data = ask(scheduler, peer(1), 5, get_object, FrameType::foreground, Bytes(2, 0));
  auto ordered = ask(scheduler, peer(1), 7, accept_commit, FrameType::control, Bytes(9, 0));
  for (auto* future : {&fast, &control, &data, &ordered}) {
    ASSERT_TRUE(answered_within(*future, 2s));
    const auto refusal = refusal_of(future->get());
    ASSERT_TRUE(refusal);
    EXPECT_FALSE(try_later(*refusal));
    EXPECT_EQ(refusal->status, 413);
    EXPECT_EQ(refusal->code, "too_large");
  }
  EXPECT_EQ(calls.load(), 0);
  const auto stats = scheduler.stats();
  EXPECT_EQ(stats.rejected, 3u);
  EXPECT_EQ(stats.ordered_rejected, 1u);
  EXPECT_EQ(stats.too_large, 4u);
  // Within the bound, each is served.
  EXPECT_TRUE(answered_within(*std::make_unique<std::future<Message>>(ask(scheduler, peer(1), 9, message::ping, FrameType::control)), 2s));
}

// A request that fits an empty queue but not beside what it holds now is overload: refused to try
// later, counted as rejected and not as too large, and said at WARN by neither.
TEST(Scheduler, AQueueHoldingTooMuchForANewRequestRefusesItToTryLater) {
  test::Gate gate;
  test::GateOpener opener(gate);
  ServerLimits limits;
  limits.control_workers = 1;
  limits.control_pending_bytes = 10;
  auto log = std::make_shared<test::RecordingSink>();
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        gate.enter_and_wait();
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, log);
  // The one worker holds the first; the second waits in the queue, holding 6 of its 10 bytes.
  auto running = ask(scheduler, peer(1), 1, have_object, FrameType::control, Bytes(1, 0));
  ASSERT_TRUE(gate.wait_for_entries(1));
  ASSERT_EQ(scheduler.stats().control_pending_bytes, 0u);
  auto queued = ask(scheduler, peer(1), 3, have_object, FrameType::control, Bytes(6, 0));
  // Queued before submit returns.
  ASSERT_EQ(scheduler.stats().control_pending_bytes, 6u);
  auto refused = ask(scheduler, peer(1), 5, have_object, FrameType::control, Bytes(6, 0));
  ASSERT_TRUE(answered_within(refused, 2s));
  const auto refusal = refusal_of(refused.get());
  ASSERT_TRUE(refusal);
  EXPECT_TRUE(try_later(*refusal));
  EXPECT_EQ(refusal->code, "overloaded");
  const auto stats = scheduler.stats();
  EXPECT_EQ(stats.rejected, 1u);
  EXPECT_EQ(stats.too_large, 0u);
  EXPECT_TRUE(log->lines(status::LogLevel::warn).empty());
  gate.open();
  ASSERT_TRUE(answered_within(running, 2s));
  ASSERT_TRUE(answered_within(queued, 2s));
  EXPECT_FALSE(refusal_of(queued.get()));
}

// A request too large for its queue is said once at WARN, with its type and both sizes, so an
// operator sees which bound to raise.
TEST(Scheduler, ARequestTooLargeForItsQueueIsSaidAtWarn) {
  ServerLimits limits;
  limits.control_pending_bytes = 4;
  auto log = std::make_shared<test::RecordingSink>();
  RequestScheduler scheduler(
      routes(), limits, [&](const membership::NodeRecord&, FrameType, const Message&) { return Handled::processed({message::ok, {}, {}}); }, &ledger_clock,
      log);
  auto refused = ask(scheduler, peer(1), 1, have_object, FrameType::control, Bytes(5, 0));
  ASSERT_TRUE(answered_within(refused, 2s));
  const auto warned = log->lines(status::LogLevel::warn);
  ASSERT_EQ(warned.size(), 1u);
  EXPECT_NE(warned[0].find("test/have_object"), std::string::npos) << warned[0];
  EXPECT_NE(warned[0].find("5 bytes"), std::string::npos) << warned[0];
  EXPECT_NE(warned[0].find("control_pending_bytes 4"), std::string::npos) << warned[0];
}

// No default queue refuses what the default session accepts: a 16 MiB queue under a 128 MiB message bound
// refused every large commit for ever, as "try later" (the capacity finding, 2026-12-13). The fast queue
// carries `members`, so it holds a whole roster.
TEST(Scheduler, TheDefaultQueuesHoldAnyMessageTheDefaultSessionAccepts) {
  const ServerLimits limits;
  const SessionLimits session;
  const membership::RosterLimits roster;
  EXPECT_GE(limits.control_pending_bytes, session.max_message_bytes);
  EXPECT_GE(limits.data_pending_bytes, session.max_message_bytes);
  EXPECT_GE(limits.ordered_pending_bytes, session.max_message_bytes);
  EXPECT_GE(limits.fast_control_pending_bytes, roster.max_bytes);
  std::atomic<int> calls{0};
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        ++calls;
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto control = ask(scheduler, peer(1), 1, have_object, FrameType::control, Bytes(session.max_message_bytes, 0));
  ASSERT_TRUE(answered_within(control, 10s));
  EXPECT_FALSE(refusal_of(control.get()));
  auto data = ask(scheduler, peer(1), 3, get_object, FrameType::foreground, Bytes(session.max_message_bytes, 0));
  ASSERT_TRUE(answered_within(data, 10s));
  EXPECT_FALSE(refusal_of(data.get()));
  auto fast = ask(scheduler, peer(1), 5, message::members, FrameType::control, Bytes(roster.max_bytes, 0));
  ASSERT_TRUE(answered_within(fast, 10s));
  EXPECT_FALSE(refusal_of(fast.get()));
  EXPECT_EQ(calls.load(), 3);
}

TEST(Scheduler, RecordsTimingsPerTypeAndPerFrameClass) {
  RequestScheduler scheduler(
      routes(), ServerLimits{}, [](const membership::NodeRecord&, FrameType, const Message&) { return Handled::processed({message::ok, {}, {}}); },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto a = ask(scheduler, peer(1), 1, message::ping, FrameType::control);
  auto b = ask(scheduler, peer(1), 3, get_object, FrameType::foreground);
  ASSERT_TRUE(answered_within(a, 2s));
  ASSERT_TRUE(answered_within(b, 2s));
  for (int spin = 0; spin < 200 && scheduler.stats().message_timings.size() < 2; ++spin) std::this_thread::sleep_for(5ms);
  const auto stats = scheduler.stats();
  EXPECT_EQ(stats.message_timings.at(message::ping).requests, 1u);
  EXPECT_EQ(stats.message_timings.at(get_object).requests, 1u);
  EXPECT_EQ(stats.frame_timings.at(FrameType::control).requests, 1u);
  EXPECT_EQ(stats.frame_timings.at(FrameType::foreground).requests, 1u);
}

// A queued read-ahead waits behind held lower-class work until promoted to
// foreground, then runs on a worker kept for it, as foreground.
TEST(Scheduler, APromotedQueuedRequestRunsAtItsNewClass) {
  test::Gate loaders;
  test::GateOpener opener(loaders);
  std::promise<FrameType> ran_as;
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType frame, const Message& request) {
        if (request.type == put_object) loaders.enter_and_wait();
        if (request.type == get_object) ran_as.set_value(frame);
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> held;
  for (uint64_t i = 0; i < 8; ++i) held.push_back(ask(scheduler, peer(1), 2 * i + 1, put_object, FrameType::loader, Bytes{1}));
  ASSERT_TRUE(loaders.wait_for_entries(6));
  auto read_ahead = ask(scheduler, peer(1), 101, get_object, FrameType::read_ahead, Bytes{1});
  EXPECT_FALSE(answered_within(read_ahead, 50ms));
  scheduler.promote(peer(1).id, 101, FrameType::foreground);
  EXPECT_TRUE(answered_within(read_ahead, 2s));
  EXPECT_EQ(ran_as.get_future().get(), FrameType::foreground);
  loaders.open();
}

TEST(Scheduler, ACancelledQueuedRequestNeverRuns) {
  test::Gate gate;
  test::GateOpener opener(gate);
  std::atomic<int> ran{0};
  ServerLimits limits;
  limits.ordered_workers = 1;
  RequestScheduler scheduler(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message& request) {
        ++ran;
        if (request.payload.front() == 1) gate.enter_and_wait();
        return Handled::processed({message::ok, Bytes{1}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto running = ask(scheduler, peer(1), 1, put_commit, FrameType::control, Bytes{1});
  ASSERT_TRUE(gate.wait_for_entries(1));
  auto queued = ask(scheduler, peer(1), 3, put_commit, FrameType::control, Bytes{2});
  scheduler.cancel(peer(1).id, 3);
  EXPECT_EQ(scheduler.stats().ordered_pending_jobs, 0u);
  gate.open();
  EXPECT_TRUE(answered_within(running, 2s));
  EXPECT_EQ(ran.load(), 1);
}

// A handler that throws answers 500; the worker goes on.
TEST(Scheduler, AThrowingHandlerAnswersAndTheWorkerGoesOn) {
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [](const membership::NodeRecord&, FrameType, const Message& request) -> Handled {
        if (request.payload.empty()) throw std::runtime_error("broken");
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto broken = ask(scheduler, peer(1), 1, have_object, FrameType::control);
  ASSERT_TRUE(answered_within(broken, 2s));
  EXPECT_EQ(refusal_of(broken.get())->status, 500);
  auto fine = ask(scheduler, peer(1), 3, have_object, FrameType::control, Bytes{1});
  ASSERT_TRUE(answered_within(fine, 2s));
  EXPECT_EQ(fine.get().type, message::ok);
}

// A request's bytes stay charged until its handler is done with it.
TEST(Scheduler, ARequestIsChargedUntilItsHandlerReturns) {
  sched::RetainedMemoryLedger memory(1 << 20, 64 << 10, 256 << 10, 64 << 10, 64 << 10, &ledger_clock);
  test::Gate gate;
  test::GateOpener opener(gate);
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        gate.enter_and_wait();
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>(), &memory);
  auto answer = ask(scheduler, peer(1), 1, put_object, FrameType::loader, Bytes(64 << 10, 1));
  ASSERT_TRUE(gate.wait_for_entries(1));
  EXPECT_GE(memory.stats().used_bytes, 64u << 10);
  gate.open();
  ASSERT_TRUE(answered_within(answer, 2s));
  for (int spin = 0; spin < 200 && memory.stats().used_bytes; ++spin) std::this_thread::sleep_for(5ms);
  EXPECT_EQ(memory.stats().used_bytes, 0u);
}

// Stopping finishes the jobs that are running and drops the rest unanswered:
// their sessions are closing anyway.
TEST(Scheduler, StoppingFinishesRunningWorkAndDropsTheQueue) {
  test::Gate gate;
  test::GateOpener opener(gate);
  std::atomic<int> ran{0};
  ServerLimits limits;
  limits.ordered_workers = 1;
  auto scheduler = std::make_unique<RequestScheduler>(
      routes(), limits,
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        ++ran;
        gate.enter_and_wait();
        return Handled::processed({message::ok, Bytes{1}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto running = ask(*scheduler, peer(1), 1, put_commit, FrameType::control, Bytes{1});
  ASSERT_TRUE(gate.wait_for_entries(1));
  auto dropped = ask(*scheduler, peer(1), 3, put_commit, FrameType::control, Bytes{2});
  std::thread stopper([&] { scheduler->stop(); });
  // The queue is dropped before the running job is let go.
  while (!scheduler->stopping()) std::this_thread::yield();
  gate.open();
  stopper.join();
  EXPECT_TRUE(answered_within(running, 2s));
  EXPECT_EQ(ran.load(), 1);
  const auto stats = scheduler->stats();
  EXPECT_EQ(stats.ordered_pending_jobs, 0u);
  EXPECT_EQ(stats.ordered_active_jobs, 0u);
}

// A handler says what it did with a message: processed it (with its reply),
// failed (with its refusal), or does not recognise it, which Dannan answers
// itself with 501. Each is counted per type, so traffic a node does not host
// shows in its stats without every handler building the refusal.
TEST(Scheduler, AHandlerSaysWhetherItProcessedFailedOrDidNotRecognise) {
  constexpr MessageType foreign{1999};
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [](const membership::NodeRecord&, FrameType, const Message& request) {
        if (request.type == foreign) return Handled::unrecognised();
        if (request.payload == Bytes{2}) return Handled::failed(409, "conflict", "already there");
        return Handled::processed({message::ok, Bytes{1}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto done = ask(scheduler, peer(1), 1, have_object, FrameType::control, Bytes{1});
  auto failed = ask(scheduler, peer(1), 3, have_object, FrameType::control, Bytes{2});
  auto unknown = ask(scheduler, peer(1), 5, foreign, FrameType::control);
  for (auto* future : {&done, &failed, &unknown}) ASSERT_TRUE(answered_within(*future, 2s));
  EXPECT_EQ(done.get().type, message::ok);
  const auto refusal = refusal_of(failed.get());
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->status, 409);
  EXPECT_EQ(refusal->code, "conflict");
  EXPECT_EQ(refusal->message, "already there");
  const auto declined = refusal_of(unknown.get());
  ASSERT_TRUE(declined);
  EXPECT_EQ(declined->status, 501);
  EXPECT_EQ(declined->code, "not_implemented");
  for (int spin = 0; spin < 200 && scheduler.stats().message_timings.size() < 2; ++spin) std::this_thread::sleep_for(5ms);
  const auto stats = scheduler.stats();
  EXPECT_EQ(stats.message_timings.at(have_object).requests, 2u);
  EXPECT_EQ(stats.message_timings.at(have_object).failed, 1u);
  EXPECT_EQ(stats.message_timings.at(have_object).unrecognised, 0u);
  EXPECT_EQ(stats.message_timings.at(foreign).unrecognised, 1u);
}

// A notification has no one to answer; what the handler said is still
// counted.
TEST(Scheduler, AnUnrecognisedNotificationIsCountedAndAnswersNothing) {
  std::promise<void> ran;
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        ran.set_value();
        return Handled::unrecognised();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  scheduler.submit(peer(1), Frame{0, FrameType::speculative, {MessageType{1998}, {}, {}}}, Reply{});
  ASSERT_EQ(ran.get_future().wait_for(2s), std::future_status::ready);
  for (int spin = 0; spin < 200 && scheduler.stats().message_timings.empty(); ++spin) std::this_thread::sleep_for(5ms);
  EXPECT_EQ(scheduler.stats().message_timings.at(MessageType{1998}).unrecognised, 1u);
}

// A type is 64 bits a peer chose. Each one nobody handles is refused and counted, but only so many have
// timings of their own, so no peer's numbers grow the table without end; a registered type always has its own.
TEST(Scheduler, UnknownTypesAreAllCountedAndOnlySoManyKept) {
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [](const membership::NodeRecord&, FrameType, const Message& request) {
        return request.type == have_object ? Handled::processed() : Handled::unrecognised();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  const uint64_t sent = unregistered_types_kept + 10;
  for (uint64_t i = 0; i < sent; ++i) {
    auto answer = ask(scheduler, peer(1), 2 * i + 1, MessageType{(uint64_t{1} << 40) + i}, FrameType::control);
    ASSERT_TRUE(answered_within(answer, 5s));
    const auto refusal = refusal_of(answer.get());
    ASSERT_TRUE(refusal);
    EXPECT_EQ(refusal->status, 501);
    EXPECT_NE(refusal->message.find(contract::number_text((uint64_t{1} << 40) + i)), std::string::npos) << refusal->message;
  }
  auto known = ask(scheduler, peer(1), 2 * sent + 1, have_object, FrameType::control);
  ASSERT_TRUE(answered_within(known, 5s));
  const auto stats = scheduler.stats();
  EXPECT_EQ(stats.unrecognised, sent);
  EXPECT_EQ(stats.message_timings.size(), unregistered_types_kept + 1);
  EXPECT_EQ(stats.message_timings.at(have_object).requests, 1u);
}

// A throw is a failure: answered 500 and counted as one.
TEST(Scheduler, AThrowIsCountedAsAFailure) {
  RequestScheduler scheduler(
      routes(), ServerLimits{}, [](const membership::NodeRecord&, FrameType, const Message&) -> Handled { throw std::runtime_error("broken"); }, &ledger_clock,
      std::make_shared<status::NullSink>());
  auto broken = ask(scheduler, peer(1), 1, have_object, FrameType::control);
  ASSERT_TRUE(answered_within(broken, 2s));
  EXPECT_EQ(refusal_of(broken.get())->status, 500);
  for (int spin = 0; spin < 200 && scheduler.stats().message_timings.empty(); ++spin) std::this_thread::sleep_for(5ms);
  EXPECT_EQ(scheduler.stats().message_timings.at(have_object).failed, 1u);
}

// Held ordered work delays no other class.
TEST(Scheduler, HeldOrderedWorkDelaysNoOtherClass) {
  test::Gate gate;
  RequestScheduler scheduler(
      routes(), {},
      [&](const membership::NodeRecord&, FrameType, const Message& request) {
        if (request.type == put_commit) gate.enter_and_wait();
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  auto held = ask(scheduler, peer(1), 1, put_commit, FrameType::control);
  ASSERT_TRUE(gate.wait_for_entries(1));
  auto ping = ask(scheduler, peer(1), 2, message::ping, FrameType::control);
  auto have = ask(scheduler, peer(1), 3, have_object, FrameType::control);
  auto get = ask(scheduler, peer(1), 4, get_object, FrameType::foreground);
  EXPECT_TRUE(answered_within(ping, 5s));
  EXPECT_TRUE(answered_within(have, 5s));
  EXPECT_TRUE(answered_within(get, 5s));
  gate.open();
  EXPECT_TRUE(answered_within(held, 5s));
}

// One peer's control mutation is not queued behind that peer's own background
// mutations: Macha's order, 1, 5, 2, 3, 4.
TEST(Scheduler, AControlMutationOvertakesItsOwnPeersBackgroundWork) {
  test::Gate gate;
  std::mutex mutex;
  std::vector<uint8_t> order;
  RequestScheduler scheduler(
      routes(), {},
      [&](const membership::NodeRecord&, FrameType, const Message& request) {
        {
          std::lock_guard lock(mutex);
          order.push_back(request.payload.at(0));
        }
        if (request.payload.at(0) == 1) gate.enter_and_wait();
        return Handled::processed({message::ok, {}, {}});
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> answers;
  answers.push_back(ask(scheduler, peer(1), 1, put_commit, FrameType::loader, {1}));
  ASSERT_TRUE(gate.wait_for_entries(1));
  for (uint8_t n = 2; n <= 4; ++n) answers.push_back(ask(scheduler, peer(1), n, put_commit, FrameType::loader, {n}));
  answers.push_back(ask(scheduler, peer(1), 5, put_commit, FrameType::control, {5}));
  gate.open();
  for (auto& answer : answers) EXPECT_TRUE(answered_within(answer, 5s));
  std::lock_guard lock(mutex);
  EXPECT_EQ(order, (std::vector<uint8_t>{1, 5, 2, 3, 4}));
}

TEST(Scheduler, ATimingRecordsItsWaitAndHandlerTime) {
  test::SteppedTime time;
  test::Gate gate;
  RequestScheduler scheduler(
      routes(), {},
      [&](const membership::NodeRecord&, FrameType, const Message&) {
        time.advance(7ms);
        return Handled::processed({message::ok, {}, {}});
      },
      &time, std::make_shared<status::NullSink>());
  auto answer = ask(scheduler, peer(1), 1, have_object, FrameType::control);
  ASSERT_TRUE(answered_within(answer, 5s));
  ASSERT_TRUE([&] {
    for (int i = 0; i < 1000; ++i) {
      if (scheduler.stats().message_timings.contains(have_object)) return true;
      std::this_thread::sleep_for(5ms);
    }
    return false;
  }());
  const auto timing = scheduler.stats().message_timings.at(have_object);
  EXPECT_EQ(timing.handler_us_total, 7000u);
  EXPECT_EQ(timing.handler_us_max, 7000u);
}

// Macha's rule for asking again: 429, 500, 502, 503, 504, and a refusal that names
// no status. Any other refusal stands.
TEST(Refusal, ATextOnlyErrorReadsAtStatusZeroAndMayBeAskedAgain) {
  Writer writer;
  writer.string("only text");
  const auto refusal = refusal_of({message::error, writer.take(), {}});
  ASSERT_TRUE(refusal.has_value());
  EXPECT_EQ(refusal->status, 0u);
  EXPECT_EQ(refusal->message, "only text");
  EXPECT_TRUE(try_later(*refusal));
  for (const int status : {429, 500, 502, 503, 504}) EXPECT_TRUE(try_later(Refusal{static_cast<uint16_t>(status), {}, {}})) << status;
  for (const int status : {400, 401, 403, 404, 409, 410, 413, 501, 507}) EXPECT_FALSE(try_later(Refusal{static_cast<uint16_t>(status), {}, {}})) << status;
}

// A type marked on_session is handled by the arrival itself: in order, ahead
// of every queue, and never refused, though every queue is full and every
// worker held. A handler that throws costs the session nothing.
TEST(Scheduler, AnOnSessionNotificationIsNeverQueuedOrRefused) {
  constexpr MessageType immediate = message_type("test/immediate");
  auto table = RouteTable::with_dannan_types();
  table.add({"test/put_metadata_commit", Lanes::control, Frames::any, false, false, true});
  table.add({"test/immediate", Lanes::both, Frames::any, true, false, false, std::nullopt, std::nullopt, true});
  auto shared = std::make_shared<const RouteTable>(std::move(table));
  test::Gate gate;
  std::mutex mutex;
  std::vector<uint8_t> seen;
  std::vector<std::thread::id> threads;
  ServerLimits limits;
  limits.ordered_pending_jobs = 2;
  RequestScheduler scheduler(
      shared, limits,
      [&](const membership::NodeRecord&, FrameType, const Message& message) {
        if (message.type != immediate) {
          gate.enter_and_wait();
          return Handled::processed();
        }
        if (message.payload.at(0) == 99) throw std::runtime_error("this handler fails");
        std::lock_guard lock(mutex);
        seen.push_back(message.payload.at(0));
        threads.push_back(std::this_thread::get_id());
        return Handled::processed();
      },
      &ledger_clock, std::make_shared<status::NullSink>());
  std::vector<std::future<Message>> held;
  for (uint64_t i = 1; i <= 6; ++i) held.push_back(ask(scheduler, peer(1), i * 2, put_commit, FrameType::control));
  ASSERT_TRUE(gate.wait_for_entries(1));
  ASSERT_GT(scheduler.stats().ordered_rejected, 0u);
  for (const uint8_t i : std::vector<uint8_t>{1, 99, 2, 3}) scheduler.submit(peer(1), Frame{0, FrameType::loader, {immediate, Bytes{i}, {}}}, Reply{});
  {
    std::lock_guard lock(mutex);
    EXPECT_EQ(seen, (std::vector<uint8_t>{1, 2, 3}));
    for (const auto& thread : threads) EXPECT_EQ(thread, std::this_thread::get_id());
  }
  gate.open();
  for (auto& answer : held) EXPECT_TRUE(answered_within(answer, 10s));
  scheduler.stop();
}

// Only a notification may be marked: a request's reply would be written from
// the arrival, and a queue's rules do not apply to what never queues.
TEST(Routes, OnSessionIsOnlyForAPlainNotification) {
  auto table = RouteTable::with_dannan_types();
  EXPECT_THROW(table.add({"test/call", Lanes::control, Frames::any, false, false, false, std::nullopt, std::nullopt, true}), std::invalid_argument);
  EXPECT_THROW(table.add({"test/ordered", Lanes::control, Frames::any, true, false, true, std::nullopt, std::nullopt, true}), std::invalid_argument);
  EXPECT_THROW(table.add({"test/fast", Lanes::control, Frames::any, true, true, false, std::nullopt, std::nullopt, true}), std::invalid_argument);
  const auto plain = table.add({"test/plain", Lanes::control, Frames::any, true, false, false, std::nullopt, std::nullopt, true});
  EXPECT_TRUE(table.is_on_session(plain));
  EXPECT_FALSE(table.is_ordered(plain));
  EXPECT_TRUE(table.is_on_session(message::relay_data));
  EXPECT_TRUE(table.is_on_session(message::relay_credit));
  EXPECT_TRUE(table.is_on_session(message::relay_close));
}

// The arrival times a handler was told, by the first byte of each request.
struct Arrivals {
  std::mutex mutex;
  std::map<uint8_t, std::optional<contract::TimePoint>> by_request;
  void note(const Message& request, const Answer& answer) {
    std::lock_guard lock(mutex);
    by_request[request.payload.at(0)] = answer.arrived();
  }
  std::optional<contract::TimePoint> of(uint8_t request) {
    std::lock_guard lock(mutex);
    return by_request.at(request);
  }
};

// A handler is told when its request arrived, not when its turn came (0.16.0; Dagda's ask): one that counts a caller's
// deadline from its own start misses the time the request waited here. A frame that names no arrival counts from its
// submission.
TEST(Scheduler, AHandlerIsToldWhenItsRequestArrivedNotWhenItsTurnCame) {
  test::SteppedTime time;
  test::Gate gate;
  Arrivals arrivals;
  RequestScheduler scheduler(
      routes(), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer& answer) {
        arrivals.note(request, answer);
        if (request.payload.at(0) == 1) gate.enter_and_wait();
        return Handled::processed({message::ok, {}, {}});
      },
      &time, std::make_shared<status::NullSink>());
  const test::GateOpener opener(gate);
  // One peer's ordered requests run one at a time: the first holds the two behind it.
  auto first = ask(scheduler, peer(1), 1, put_commit, FrameType::control, Bytes{1});
  ASSERT_TRUE(gate.wait_for_entries(1));
  const auto read = time.now();
  time.advance(1s);
  const auto submitted = time.now();
  auto told = std::make_shared<std::promise<Message>>();
  auto second = told->get_future();
  scheduler.submit(peer(1), Frame{3, FrameType::control, {put_commit, Bytes{2}, {}}, nullptr, read},
                   Reply([told](Message reply) { told->set_value(std::move(reply)); }));
  auto third = ask(scheduler, peer(1), 5, put_commit, FrameType::control, Bytes{3});
  time.advance(3s);
  gate.open();
  for (auto* answer : {&first, &second, &third}) ASSERT_TRUE(answered_within(*answer, 10s));
  EXPECT_EQ(arrivals.of(2), read);
  EXPECT_EQ(arrivals.of(3), submitted);
  scheduler.stop();
}

// A type handled by the arrival itself is told the same.
TEST(Scheduler, AnOnSessionHandlerIsToldWhenItsMessageArrived) {
  constexpr MessageType immediate = message_type("test/immediate");
  auto table = RouteTable::with_dannan_types();
  table.add({"test/immediate", Lanes::both, Frames::any, true, false, false, std::nullopt, std::nullopt, true});
  test::SteppedTime time;
  Arrivals arrivals;
  RequestScheduler scheduler(
      std::make_shared<const RouteTable>(std::move(table)), ServerLimits{},
      [&](const membership::NodeRecord&, FrameType, const Message& request, Answer& answer) {
        arrivals.note(request, answer);
        return Handled::processed();
      },
      &time, std::make_shared<status::NullSink>());
  const auto read = time.now();
  time.advance(1s);
  scheduler.submit(peer(1), Frame{0, FrameType::loader, {immediate, Bytes{1}, {}}, nullptr, read}, Reply{});
  scheduler.submit(peer(1), Frame{0, FrameType::loader, {immediate, Bytes{2}, {}}}, Reply{});
  EXPECT_EQ(arrivals.of(1), read);
  EXPECT_EQ(arrivals.of(2), time.now());
  scheduler.stop();
}

// An answer tells its request's arrival while it is held, wherever it is moved, and nothing once it is given.
TEST(Answer, TellsWhenItsRequestArrivedUntilItIsGiven) {
  const test::SteppedTime time;
  const auto at = time.now();
  EXPECT_FALSE(Answer().arrived());
  EXPECT_FALSE(Answer::to(Reply([](Message) {})).arrived()) << "to() was told no time";
  auto answer = Answer::to(Reply([](Message) {}), at);
  EXPECT_EQ(answer.arrived(), at);
  // As a handler keeps it: out of the reference it was given.
  const auto keep = [](Answer& given) { return std::move(given); };
  auto kept = keep(answer);
  EXPECT_FALSE(answer.arrived());
  EXPECT_EQ(kept.arrived(), at);
  kept(Message{message::ok, {}, {}});
  EXPECT_FALSE(kept.arrived());
}

// An answer made outside a scheduler (Answer::to, for a transport that delivers requests
// itself): given once, later calls do nothing; dropped ungiven, it refuses as any does.
TEST(Answer, MadeOutsideASchedulerIsGivenOnceAndRefusesWhenDropped) {
  std::vector<Message> sent;
  {
    auto answer = Answer::to(Reply([&](Message reply) { sent.push_back(std::move(reply)); }));
    EXPECT_TRUE(static_cast<bool>(answer));
    answer(Message{message::ok, {1}, {}});
    answer(Message{message::ok, {2}, {}});
    EXPECT_FALSE(static_cast<bool>(answer));
  }
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload, Bytes{1});
  {
    auto dropped = Answer::to(Reply([&](Message reply) { sent.push_back(std::move(reply)); }));
  }
  ASSERT_EQ(sent.size(), 2u);
  const auto refusal = refusal_of(sent[1]);
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->status, 500);
}

// A request whose reply throws as it is sent leaves no mark behind (0.11.0; Dagda's hang): the
// throw ends that worker's run and its supervisor restarts it, and the peer's ordered flow, and
// the background classes' share of the workers, are free again for the next request. A mark
// left set held every later request of its kind with every worker idle.
Reply throwing() {
  return Reply([](Message) { throw std::runtime_error("the reply could not be sent"); });
}

TEST(Scheduler, AReplyThatThrowsLeavesThePeersOrderedFlowFree) {
  RequestScheduler scheduler(
      routes(), ServerLimits{}, [](const membership::NodeRecord&, FrameType, const Message&, Answer&) { return Handled::processed({message::ok, {}, {}}); },
      &ledger_clock, std::make_shared<status::NullSink>());
  scheduler.submit(peer(1), Frame{1, FrameType::control, {put_commit, {}, {}}}, throwing());
  auto next = ask(scheduler, peer(1), 3, put_commit, FrameType::control);
  ASSERT_TRUE(answered_within(next, 5s)) << "the peer's next ordered request was held";
  EXPECT_EQ(next.get().type, message::ok);
}

TEST(Scheduler, AReplyThatThrowsLeavesTheBackgroundShareFree) {
  ServerLimits limits;
  limits.data_workers = 2;
  // One worker for background classes: a leaked mark would hold all of them.
  limits.foreground_data_reserve = 1;
  RequestScheduler scheduler(
      routes(), limits, [](const membership::NodeRecord&, FrameType, const Message&, Answer&) { return Handled::processed({message::ok, {}, {}}); },
      &ledger_clock, std::make_shared<status::NullSink>());
  scheduler.submit(peer(1), Frame{1, FrameType::loader, {put_object, {}, {}}}, throwing());
  auto next = ask(scheduler, peer(2), 1, put_object, FrameType::loader);
  ASSERT_TRUE(answered_within(next, 5s)) << "a background request was held";
  EXPECT_EQ(next.get().type, message::ok);
}

}  // namespace
}  // namespace dannan::net
