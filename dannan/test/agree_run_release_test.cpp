//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A finished call keeps nothing of its caller's (0.16.0). Its deadline is waited on through the agreement's schedule, which
// cannot be cancelled: the default arms a timer that lives until the deadline, and the simulation keeps an event till then.
// A wait that owned the call kept every finished call, about 10 KB, and what its caller's functions hold, for the whole of its
// deadline: a node writing 1000 names a second under a 30-second deadline held some 300 MB for nothing.

#include <gtest/gtest.h>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/registers.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Bytes text(const std::string& of) { return Bytes(of.begin(), of.end()); }

// One node, its own genesis set unless told another, nobody to call: a peer's call is answered at once with nothing, or with
// `answering` false dropped unanswered. It is the second member of a set of two, so with its peer silent it does not decide. Every wait it schedules is kept
// and never run, as a deadline's timer is that has not yet come due.
struct OneNode {
  explicit OneNode(std::vector<identity::NodeId> set = {node(2)}) : genesis(std::move(set)) { agreement.serve("s", "s", store); }

  std::vector<identity::NodeId> genesis;
  bool answering = true;
  boost::asio::io_context io;
  test::SteppedTime time;
  std::vector<std::function<void()>> waits;
  std::shared_ptr<MemoryStore> store = std::make_shared<MemoryStore>(io.get_executor(), true);
  Agreement agreement{io.get_executor(),
                      node(2),
                      node(9),
                      Agreement::Table{default_slots, ReplicaSet::of(genesis, 0)},
                      [this](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                             sched::WorkClass, std::function<void(std::optional<net::Bytes>, Unanswered)> done) {
                        if (answering) done(std::nullopt, {});
                        return contract::Cancel([] {});
                      },
                      [](const identity::NodeId&, const std::string&) { return true; },
                      &time,
                      [this](std::chrono::milliseconds, std::function<void()> task) {
                        waits.push_back(std::move(task));
                        return contract::Cancel([] {});
                      }};
  Registers registers{agreement, "s", &time, TxnClock{}, slot_of, '/'};
};

TEST(RunRelease, ACommittedChangeKeepsNothingOfItsCallerPastItsAnswer) {
  OneNode one;
  const auto token = std::make_shared<int>(7);
  std::optional<Outcome> told;
  one.registers.change(
      text("g/1"),
      [token](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, one.io.get_executor(), [&](Outcome out) { told = std::move(out); });
  one.io.run();
  ASSERT_TRUE(told);
  ASSERT_TRUE(told->committed) << told->why;
  // The deadline's wait is still pending, as it is for ten minutes on a real clock.
  ASSERT_FALSE(one.waits.empty());
  EXPECT_EQ(token.use_count(), 1) << "a finished change is still held by a wait that has not come due";
}

TEST(RunRelease, AWaitThatComesDueAfterTheCallIsGoneDoesNothing) {
  OneNode one;
  std::optional<Outcome> told;
  size_t answers = 0;
  one.registers.change(
      text("g/2"),
      [](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, one.io.get_executor(),
      [&](Outcome out) {
        ++answers;
        told = std::move(out);
      });
  one.io.run();
  ASSERT_TRUE(told && told->committed);
  // Past the deadline, every wait comes due: the call is gone, and is answered no second time.
  one.time.advance(601s);
  auto waits = std::move(one.waits);
  for (auto& wait : waits) wait();
  one.io.restart();
  one.io.run();
  EXPECT_EQ(answers, 1u);
}

// The deadline is what answers a call nothing else will: a wait that let its call go before the call had finished would leave a
// caller whose peer's transport dropped its question unanswered for ever.
TEST(RunRelease, ACallNothingAnswersIsStillToldAtItsDeadline) {
  OneNode two({node(1), node(2)});
  two.answering = false;
  std::optional<Outcome> told;
  two.registers.change(
      text("g/4"),
      [](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, two.io.get_executor(), [&](Outcome out) { told = std::move(out); });
  two.io.run();
  ASSERT_FALSE(told) << "a set of two decided with its first member silent";
  two.time.advance(601s);
  auto waits = std::move(two.waits);
  for (auto& wait : waits) wait();
  two.io.restart();
  two.io.run();
  ASSERT_TRUE(told) << "the call was let go before its deadline answered it";
  EXPECT_FALSE(told->committed);
}

// A sweep is waited on the same way, and keeps nothing of its caller's, its resolver, past its answer either.
TEST(RunRelease, AFinishedSweepKeepsNothingOfItsCallerPastItsAnswer) {
  OneNode one;
  const auto token = std::make_shared<int>(7);
  std::optional<Agreement::Swept> swept;
  one.agreement.txn_sweep(
      "s", {}, 0, 600s, one.io.get_executor(), [&swept](Agreement::Swept out) { swept = std::move(out); },
      [token](Slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) { done({}); });
  one.io.run();
  ASSERT_TRUE(swept);
  ASSERT_FALSE(one.waits.empty());
  EXPECT_EQ(token.use_count(), 1) << "a finished sweep is still held by a wait that has not come due";
}

// A node that stops drops its waits unrun. A call still unanswered then is held by its wait alone, so it goes with it, and
// what its caller's functions hold with it: held by anything of its own, it would outlive the node.
TEST(RunRelease, AnUnansweredCallGoesWithTheWaitItsNodeDrops) {
  auto two = std::make_unique<OneNode>(std::vector<identity::NodeId>{node(1), node(2)});
  two->answering = false;
  const auto token = std::make_shared<int>(7);
  bool told = false;
  two->registers.change(
      text("g/5"),
      [token](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, two->io.get_executor(), [&told](Outcome) { told = true; });
  two->io.run();
  ASSERT_FALSE(told);
  ASSERT_FALSE(two->waits.empty());
  ASSERT_GT(token.use_count(), 1) << "nothing holds the call: the case is not forced";
  two.reset();
  EXPECT_EQ(token.use_count(), 1) << "an unanswered call outlived its node";
}

TEST(RunRelease, AnUnfinishedSweepGoesWithTheWaitItsNodeDrops) {
  auto one = std::make_unique<OneNode>();
  const auto token = std::make_shared<int>(7);
  bool told = false;
  one->agreement.txn_sweep(
      "s", {}, 0, 600s, one->io.get_executor(), [&told](Agreement::Swept) { told = true; },
      [token](Slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) { done({}); });
  while (one->waits.empty() && one->io.run_one() > 0) {
  }
  ASSERT_FALSE(told);
  ASSERT_FALSE(one->waits.empty());
  ASSERT_GT(token.use_count(), 1) << "nothing holds the sweep: the case is not forced";
  one.reset();
  EXPECT_EQ(token.use_count(), 1) << "an unfinished sweep outlived its node";
}

// A node that keeps running keeps none of the calls that never finished by themselves, whether the peer's questions were
// dropped or came back unanswered: each is let go once its deadline has answered it, with the node still up.
TEST(RunRelease, ARunningNodeKeepsNoCallPastItsDeadline) {
  for (const bool answering : {false, true}) {
    SCOPED_TRACE(answering ? "the peer's questions come back unanswered" : "the peer's questions are dropped");
    OneNode two({node(1), node(2)});
    two.answering = answering;
    constexpr size_t calls = 64;
    std::vector<std::shared_ptr<int>> tokens;
    size_t told = 0;
    for (size_t i = 0; i < calls; ++i) {
      const auto token = std::make_shared<int>(7);
      tokens.push_back(token);
      two.registers.change(
          text("g/" + std::to_string(i)),
          [token](std::optional<Bytes>) {
            Changed out;
            out.values = {text("v")};
            return out;
          },
          600s, two.io.get_executor(), [&told, token](Outcome out) { told += out.committed ? 0 : 1; });
    }
    two.io.run();
    const auto held = [&tokens] { return std::count_if(tokens.begin(), tokens.end(), [](const auto& token) { return token.use_count() > 1; }); };
    ASSERT_EQ(told, 0u);
    ASSERT_EQ(held(), static_cast<std::ptrdiff_t>(calls)) << "not every call is still held: the case is not forced";
    two.time.advance(601s);
    while (!two.waits.empty()) {
      auto waits = std::move(two.waits);
      two.waits.clear();
      for (auto& wait : waits) wait();
      waits.clear();
      two.io.restart();
      two.io.run();
    }
    EXPECT_EQ(told, calls);
    EXPECT_EQ(held(), 0) << "calls past their deadline are still held by a running node";
  }
}

// A store that never answers what it is asked, and keeps nothing of the asking.
class SilentStore final : public AcceptorStore {
 public:
  void load(Slot, std::span<const Name>, bool, bool, std::function<void(Held)>) override {}
  void keep(Slot, const Held&, std::function<void(Kept)>) override {}
  bool ready() const override { return true; }
};

// The same of a sweep, whose store never answers it.
TEST(RunRelease, ARunningNodeKeepsNoSweepPastItsDeadline) {
  OneNode one;
  one.agreement.serve("quiet", "s", std::make_shared<SilentStore>());
  constexpr size_t sweeps = 64;
  std::vector<std::shared_ptr<int>> tokens;
  size_t told = 0;
  for (size_t i = 0; i < sweeps; ++i) {
    const auto token = std::make_shared<int>(7);
    tokens.push_back(token);
    one.agreement.txn_sweep(
        "quiet", {}, 0, 600s, one.io.get_executor(), [&told](Agreement::Swept out) { told += out.whole ? 0 : 1; },
        [token](Slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) { done({}); });
  }
  one.io.run();
  const auto held = [&tokens] { return std::count_if(tokens.begin(), tokens.end(), [](const auto& token) { return token.use_count() > 1; }); };
  ASSERT_EQ(told, 0u);
  ASSERT_EQ(held(), static_cast<std::ptrdiff_t>(sweeps)) << "not every sweep is still held: the case is not forced";
  one.time.advance(601s);
  auto waits = std::move(one.waits);
  one.waits.clear();
  for (auto& wait : waits) wait();
  waits.clear();
  one.io.restart();
  one.io.run();
  EXPECT_EQ(told, sweeps);
  EXPECT_EQ(held(), 0) << "sweeps past their deadline are still held by a running node";
}

#if defined(__GLIBC__)
size_t heap_in_use() { return mallinfo2().uordblks; }
#endif

// The call's own storage goes too, not only what it owned: a call made with its count in one allocation would leave the whole of
// itself, some 3 KB, behind the weak reference its pending wait holds.
TEST(RunRelease, AFinishedCallLeavesLessThanAKilobyteBehindItsPendingWait) {
#if !defined(__GLIBC__)
  GTEST_SKIP() << "the heap in use is read through glibc's mallinfo2";
#else
  OneNode one;
  const auto write = [&one] {
    std::optional<Outcome> told;
    one.registers.change(
        text("g/3"),
        [](std::optional<Bytes>) {
          Changed out;
          out.values = {text("v")};
          return out;
        },
        600s, one.io.get_executor(), [&](Outcome out) { told = std::move(out); });
    one.io.restart();
    one.io.run();
    ASSERT_TRUE(told && told->committed);
  };
  // One name over and over, so the store and the fast path's cache hold one entry however many writes are made.
  for (int i = 0; i < 50; ++i) write();
  constexpr size_t writes = 1000;
  one.waits.reserve(one.waits.size() + 4 * writes);
  const auto before = heap_in_use();
  for (size_t i = 0; i < writes; ++i) write();
  const auto after = heap_in_use();
  ASSERT_GE(one.waits.size(), writes);
  EXPECT_LT(after > before ? (after - before) / writes : 0, 1024u) << "bytes left per finished write while its wait is pending";
#endif
}

}  // namespace
}  // namespace dannan::agree
