//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Atomic commit through the register facade (TODO/2026-11-29-atomic-commit.md): transactions by name,
// and what change(), read() and forget() do with a name that another node's transaction holds.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <boost/asio/io_context.hpp>
#include <memory>
#include <stdexcept>

#include "dannan/agree/registers.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/contract/hlc.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

// Every member as one of 0.15 is: it knows no steps, so a node outside a set has nobody to make them.
std::optional<net::Message> makes_no_steps(size_t, net::MessageType type) {
  if (type == net::message::agree_step) return net::error_reply(501, "not_implemented", "no route for message type 36");
  return std::nullopt;
}

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

// The `nth` name whose slot is `slot`.
Name in(Slot slot, int nth = 0) {
  for (int i = 0;; ++i) {
    auto name = bytes("name " + std::to_string(i));
    if (slot_of(name, Cluster::slots) == slot && nth-- == 0) return name;
  }
}

// The slot every record a test leaves behind is in, and one name in each of two others.
constexpr Slot home = 3;
const Name a = in(0);
const Name b = in(1);

// Appends "+": what each change and each transaction here does, so a value counts them.
Bytes plus(const std::optional<Bytes>& value) {
  auto out = value.value_or(Bytes{});
  out.push_back('+');
  return out;
}
Changed appended(std::optional<Bytes> current) { return Changed{{plus(current)}, {}}; }
Changed all_appended(std::span<const std::optional<Bytes>> current) {
  Changed made;
  for (const auto& value : current) made.values.push_back(plus(value));
  return made;
}

struct Bench {
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;

  explicit Bench(uint64_t seed, size_t nodes = 3) : world(seed), cluster(world, nodes, NetworkFaults{}) {}

  boost::asio::any_io_executor executor() { return world.io.get_executor(); }
  // Node `at`'s facade, with a clock and without one.
  Registers on(size_t at) {
    return Registers(cluster.agreement(at), Cluster::space, cluster.time(), TxnClock{[this] { return ++clock; }, 60'000});
  }
  Registers plain(size_t at) { return Registers(cluster.agreement(at), Cluster::space, cluster.time()); }
  // Node `at`'s facade with a clock and a caller's slot function.
  Registers slotted(size_t at, Registers::SlotFn slot) {
    return Registers(cluster.agreement(at), Cluster::space, cluster.time(), TxnClock{[this] { return ++clock; }, 60'000}, std::move(slot));
  }
  // The same, names placed by the part before their first '/'.
  Registers grouped(size_t at, Registers::SlotFn slot = slot_of) {
    return Registers(cluster.agreement(at), Cluster::space, cluster.time(), TxnClock{[this] { return ++clock; }, 60'000}, std::move(slot), '/');
  }
  PlacementCheck misplaced(Registers& registers, std::chrono::milliseconds within = 60000ms) {
    std::optional<PlacementCheck> out;
    registers.misplaced(within, executor(), [&](PlacementCheck check) { out = std::move(check); });
    world.run_until([&] { return out.has_value(); }, 80'000'000);
    EXPECT_TRUE(out);
    return out ? *out : PlacementCheck{};
  }

  // grouped(), its space gone through and every name found in its place, so it may guard by a prefix.
  Registers guarding(size_t at, Registers::SlotFn slot = slot_of) {
    auto registers = grouped(at, std::move(slot));
    const auto found = misplaced(registers);
    EXPECT_TRUE(found.checked && found.misplaced.empty()) << found.why;
    return registers;
  }

  template <class Call>
  Outcome ran(Call call) {
    std::optional<Outcome> out;
    call([&](Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out);
    return out ? *out : Outcome{};
  }
  Outcome change(Registers& registers, const Name& name, Registers::Fn fn = appended, std::chrono::milliseconds within = 5000ms) {
    return ran([&](auto done) { registers.change(name, fn, within, executor(), done); });
  }
  Outcome read(Registers& registers, const Name& name) {
    return ran([&](auto done) { registers.read(name, 5000ms, executor(), done); });
  }
  Outcome forget(Registers& registers, const Name& name, std::chrono::milliseconds within = 5000ms) {
    return ran([&](auto done) { registers.forget(name, within, executor(), done); });
  }
  // A transaction's answer, and how its resolving ended.
  std::pair<Outcome, std::string> transact(Registers& registers, std::vector<Name> names, Change fn = all_appended) {
    std::optional<Outcome> out;
    std::optional<std::string> resolved;
    registers.transact(
        std::move(names), std::move(fn), 10000ms, executor(), [&](Outcome outcome) { out = std::move(outcome); },
        [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && resolved);
    return {out ? *out : Outcome{}, resolved.value_or("never")};
  }

  // What a slot's register holds, as it is: an intent is seen as one.
  std::optional<Bytes> raw(Slot slot, const Name& name) {
    const auto out = ran([&](auto done) {
      cluster.agreement(1).read(Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, executor(), done);
    });
    EXPECT_TRUE(out.committed) << out.why;
    return out.committed ? out.values.at(0) : std::nullopt;
  }
  void put(Slot slot, const Name& name, std::optional<Bytes> value, size_t at = 0) {
    const auto out = ran([&](auto done) {
      cluster.agreement(at).change(
          Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version,
          [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}}; }, {}, 5000ms, executor(), done);
    });
    ASSERT_TRUE(out.committed) << out.why;
  }
  ReplicaSet move(size_t at, Slot slot, const ReplicaSet& from, std::vector<identity::NodeId> nodes) {
    const auto to = ReplicaSet::of(std::move(nodes), from.version + 1);
    const auto out =
        ran([&](auto done) { cluster.agreement(at).transfer(Cluster::space, slot, from.nodes, from.version, to.nodes, to.version, 5000ms, executor(), done); });
    EXPECT_TRUE(out.committed) << out.why;
    return to;
  }
  // Until nothing is left to run but what waits on a time to come.
  void quiet() {
    world.run_until([] { return false; }, 20'000);
  }
};

// What a dead owner leaves: its record, unless it is gone, and an intent on `a` and on `b`.
struct LeftOver {
  Bench& t;
  TxnId id = TxnId::of(10, node(7), node(7));
  TxnRecord record;

  LeftOver(Bench& bench, TxnState state, uint64_t expiry = 100, std::vector<Slot> slots = {0, 1}) : t(bench) {
    record.state = state;
    record.expiry_stamp = expiry;
    if (state == TxnState::committed) {
      record.commit_stamp = 50;
      record.slots = std::move(slots);
      record.names = {{a}, {b}};
      record.values = {{bytes("new a")}, {bytes("new b")}};
    }
    if (state != TxnState::gone) t.put(home, record_name(id), encode_record(record));
    t.put(0, a, lock("old a"));
    t.put(1, b, lock("old b"));
  }
  Bytes lock(const std::string& kept) const { return encode_intent(Intent{id, home, bytes(kept)}); }
  std::optional<Bytes> held() { return t.raw(home, record_name(id)); }
};
constexpr uint64_t live = 2'000'000;

// A reader of a name a committed transaction still holds gets its new value, and leaves nothing of it.
TEST(RegistersTxn, AReadFinishesACommittedTransaction) {
  Bench t(301);
  LeftOver left(t, TxnState::committed);
  auto registers = t.plain(2);
  const auto out = t.read(registers, a);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("new a"));
  t.quiet();
  EXPECT_EQ(t.raw(1, b), bytes("new b"));
  EXPECT_FALSE(left.held());
}

// Undecided, the value it kept is the value: the reader does not wait, and the lock stays.
TEST(RegistersTxn, AReadOfALiveTransactionsNameIsItsKeptValue) {
  Bench t(302);
  LeftOver left(t, TxnState::pending, live);
  auto registers = t.on(2);
  const auto out = t.read(registers, a);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("old a"));
  EXPECT_EQ(out.changed_at.size(), 1u);
  EXPECT_EQ(t.raw(0, a), left.lock("old a"));
  EXPECT_EQ(left.held(), encode_record(left.record));
}

// Past its expiry it is aborted by whoever can judge that: not by a facade with no clock, nor with one
// that gives no stamp.
TEST(RegistersTxn, OnlyAClockJudgesAnExpiry) {
  Bench t(303);
  LeftOver left(t, TxnState::pending, 100);
  auto without = t.plain(2);
  Registers refusing(t.cluster.agreement(2), Cluster::space, t.cluster.time(),
                     TxnClock{[]() -> uint64_t { throw std::runtime_error("out of bounds"); }, 60'000});
  for (auto* registers : {&without, &refusing}) {
    const auto out = t.read(*registers, a);
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_EQ(out.values.at(0), bytes("old a"));
    EXPECT_EQ(t.raw(0, a), left.lock("old a"));
  }
  auto with = t.on(2);
  const auto out = t.read(with, a);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("old a"));
  EXPECT_EQ(t.raw(0, a), bytes("old a"));
  t.quiet();
  EXPECT_FALSE(left.held());
}

// An acceptor's votes never depend on its node's clocks (0.16.0, stated in agreement.h): an Agreement is given no
// wall clock, and its acceptor reads no hybrid stamp. In a set of two, where every commit needs both, node 1 issues no
// stamp (its facade's clock throws as HlcClock::now() does while out of bounds, or while issuing() is false). Its
// own transaction is refused at its beginning, and still node 0's change and node 0's transaction commit on its vote,
// and node 1 reads them.
TEST(RegistersTxn, AnAcceptorThatIssuesNoStampStillVotes) {
  Bench t(311, 2);
  Registers stopped(t.cluster.agreement(1), Cluster::space, t.cluster.time(),
                    TxnClock{[]() -> uint64_t { throw contract::ClockOutOfBounds("this node's clock is out of bounds against its peers"); }, 60'000});
  const auto own = t.transact(stopped, {a}).first;
  EXPECT_FALSE(own.committed);
  auto peer = t.on(0);
  const auto changed = t.change(peer, a);
  ASSERT_TRUE(changed.committed) << changed.why;
  const auto [txn, resolved] = t.transact(peer, {a, b});
  ASSERT_TRUE(txn.committed) << txn.why << "; " << resolved;
  const auto seen = t.read(stopped, a);
  ASSERT_TRUE(seen.committed) << seen.why;
  EXPECT_EQ(seen.values.at(0), bytes("++"));
  EXPECT_EQ(t.read(stopped, b).values.at(0), bytes("+"));
}

// Work under way keeps an Agreement's state past its end: a call made after that says the node's has ended,
// and starts nothing on what is left of it. The work under way itself ends with the end, its wait brought
// forward, as stopped and never as its deadline passing (0.16.0; it waited out its deadline before).
TEST(RegistersTxn, AFacadeSaysItsAgreementHasEndedWhileWorkIsUnderWay) {
  Bench t(319);
  auto registers = t.on(0);
  ASSERT_TRUE(t.change(registers, a).committed);
  for (const size_t to : {1, 2}) t.cluster.block(0, to);
  std::optional<Outcome> under_way;
  registers.change(b, appended, 60'000ms, t.executor(), [&](Outcome out) { under_way = std::move(out); });
  t.world.run_until([] { return false; }, 5);
  t.cluster.crash(0);
  const auto read = t.read(registers, a);
  const auto changed = t.change(registers, a);
  const auto forgot = t.forget(registers, a);
  const auto [together, resolved] = t.transact(registers, {a, b});
  ASSERT_TRUE(under_way) << "the work under way did not end with its agreement";
  EXPECT_FALSE(under_way->committed);
  EXPECT_NE(under_way->why.find("stopping"), std::string::npos) << under_way->why;
  EXPECT_EQ(under_way->why.find("deadline"), std::string::npos) << under_way->why;
  for (const auto* out : {&read, &changed, &forgot, &together}) {
    EXPECT_FALSE(out->committed);
    EXPECT_FALSE(out->unknown);
    EXPECT_EQ(out->why, "this node's agreement has ended");
  }
  EXPECT_EQ(resolved, "");
}

// An intent whose record is gone was never decided committed.
TEST(RegistersTxn, ALockWithNoRecordIsGivenBack) {
  Bench t(304);
  LeftOver left(t, TxnState::gone);
  auto registers = t.plain(2);
  EXPECT_EQ(t.read(registers, a).values.at(0), bytes("old a"));
  EXPECT_EQ(t.raw(0, a), bytes("old a"));
  const auto out = t.change(registers, b);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("old b+"));
}

// A change builds on what the transaction decided, and its function is never shown a lock.
TEST(RegistersTxn, AChangeFollowsACommittedTransaction) {
  Bench t(305);
  LeftOver left(t, TxnState::committed);
  auto registers = t.plain(2);
  bool shown = false;
  const auto out = t.change(registers, a, [&](std::optional<Bytes> current) {
    shown = shown || (current && is_intent(*current));
    return appended(current);
  });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("new a+"));
  EXPECT_FALSE(shown);
}

// A live one is waited for, and no longer than the caller allows. That is not its decline, nor in doubt.
TEST(RegistersTxn, AChangeWaitsForALiveTransactionWithinItsDeadline) {
  Bench t(306);
  LeftOver left(t, TxnState::pending, live);
  auto registers = t.on(2);
  bool asked = false;
  const auto out = t.change(
      registers, a,
      [&](std::optional<Bytes> current) {
        asked = true;
        return appended(current);
      },
      500ms);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.declined);
  EXPECT_FALSE(out.unknown);
  EXPECT_FALSE(asked);
  EXPECT_NE(out.why.find("a transaction has the name locked"), std::string::npos) << out.why;
  EXPECT_TRUE(out.values.empty());
  const auto kept = t.forget(registers, a, 500ms);
  EXPECT_FALSE(kept.committed);
  EXPECT_FALSE(kept.declined);
  EXPECT_NE(kept.why.find("a transaction has the name locked"), std::string::npos) << kept.why;
  EXPECT_EQ(t.raw(0, a), left.lock("old a"));
  EXPECT_EQ(left.held(), encode_record(left.record));
}

TEST(RegistersTxn, AChangeGoesOnOnceTheTransactionIsDecided) {
  Bench t(307);
  LeftOver left(t, TxnState::pending, live);
  auto registers = t.on(2);
  std::optional<Outcome> out;
  registers.change(a, appended, 5000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
  // By time: while it waits there is little else to step through, and a count of steps could reach its deadline.
  bool waited = false;
  t.world.after(500, [&] { waited = true; });
  t.world.run_until([&] { return waited || out.has_value(); }, 8'000'000);
  ASSERT_FALSE(out) << "it did not wait";
  auto aborted = left.record;
  aborted.state = TxnState::aborted;
  t.put(home, record_name(left.id), encode_record(aborted));
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  ASSERT_TRUE(out->committed) << out->why;
  EXPECT_EQ(out->values.at(0), bytes("old a+"));
}

// The caller's own decline is told as one, on the value the transaction left.
TEST(RegistersTxn, TheCallersDeclineIsStillItsOwn) {
  Bench t(308);
  LeftOver left(t, TxnState::committed);
  auto registers = t.plain(2);
  const auto out = t.change(registers, a, [](std::optional<Bytes>) {
    Changed made;
    made.decline = true;
    return made;
  });
  EXPECT_TRUE(out.declined);
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.values.at(0), bytes("new a"));
}

TEST(RegistersTxn, AForgetFollowsACommittedTransaction) {
  Bench t(309);
  LeftOver left(t, TxnState::committed);
  auto registers = t.plain(2);
  const auto out = t.forget(registers, a);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(out.forgotten) << out.why;
  t.quiet();
  // The transaction was finished before it, so nothing writes the name again.
  EXPECT_FALSE(t.raw(0, a));
  EXPECT_FALSE(left.held());
  EXPECT_EQ(t.raw(1, b), bytes("new b"));
}

// A lock, or a record, that this build cannot read is told at once, and nothing is written over it.
TEST(RegistersTxn, WhatCannotBeReadIsToldAtOnceAndLeft) {
  Bench t(310);
  LeftOver left(t, TxnState::gone);
  auto later = left.lock("old a");
  later.at(5) = 3;
  t.put(0, a, later);
  t.put(home, record_name(left.id), Bytes{99, 1, 2});
  auto registers = t.on(2);
  for (const auto& name : {a, b}) {
    const auto began = t.world.now_ms();
    for (const auto& out : {t.read(registers, name), t.change(registers, name), t.forget(registers, name)}) {
      EXPECT_FALSE(out.committed);
      EXPECT_FALSE(out.declined);
      EXPECT_FALSE(out.unknown);
      EXPECT_NE(out.why.find("format"), std::string::npos) << out.why;
    }
    EXPECT_LT(t.world.now_ms() - began, 3000u) << "waited for a deadline";
  }
  EXPECT_EQ(t.raw(0, a), later);
  EXPECT_EQ(t.raw(1, b), left.lock("old b"));
}

// Another slot of the transaction that cannot be resolved, here one past the table, fails neither the
// read nor the change of a name that can.
TEST(RegistersTxn, AnotherSlotsFailureIsNotThisNames) {
  Bench t(311);
  LeftOver left(t, TxnState::committed, 100, {0, 900});
  auto registers = t.plain(2);
  const auto read = t.read(registers, a);
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), bytes("new a"));
  t.put(0, a, left.lock("old a"));
  const auto out = t.change(registers, a);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.values.at(0), bytes("new a+"));
  // The record stays for the one it could not resolve.
  t.quiet();
  EXPECT_EQ(left.held(), encode_record(left.record));
}

// A value that looks like a lock would be taken for one, and a record's name is Dannan's own.
TEST(RegistersTxn, NeitherALockNorARecordIsTheCallersToWrite) {
  Bench t(312);
  t.put(0, a, bytes("1"));
  auto registers = t.on(0);
  const auto lock = encode_intent(Intent{TxnId::of(5, node(9), node(9)), home, std::nullopt});
  const auto wrote = t.change(registers, a, [&](std::optional<Bytes>) { return Changed{{lock}, {}}; });
  EXPECT_FALSE(wrote.committed);
  EXPECT_NE(wrote.why.find("itself an intent"), std::string::npos) << wrote.why;
  const auto both = t.transact(registers, {a, b}, [&](std::span<const std::optional<Bytes>>) { return Changed{{bytes("2"), lock}, {}}; });
  EXPECT_FALSE(both.first.committed);
  EXPECT_NE(both.first.why.find("itself an intent"), std::string::npos) << both.first.why;
  EXPECT_EQ(t.raw(0, a), bytes("1"));

  const auto reserved = record_name(TxnId::of(5, node(9), node(9)));
  const auto slot = slot_of(reserved, Cluster::slots);
  t.put(slot, reserved, bytes("kept"));
  for (const auto& out : {t.change(registers, reserved), t.forget(registers, reserved), t.transact(registers, {a, reserved}).first}) {
    EXPECT_FALSE(out.committed);
    EXPECT_NE(out.why.find("reserved"), std::string::npos) << out.why;
  }
  EXPECT_EQ(t.raw(slot, reserved), bytes("kept"));
}

// Names in any order and any slots: the function and the answer have them in the caller's.
TEST(RegistersTxn, ATransactionIsInTheOrderItsNamesWereGiven) {
  Bench t(313);
  const auto a2 = in(0, 1);
  const std::vector<Name> names{b, a2, in(2), a};
  for (size_t i = 0; i < names.size(); ++i)
    if (i != 2) t.put(slot_of(names[i], Cluster::slots), names[i], bytes(std::to_string(i)));
  auto registers = t.on(0);
  std::vector<std::optional<Bytes>> seen;
  const auto [out, resolved] = t.transact(registers, names, [&](std::span<const std::optional<Bytes>> current) {
    seen.assign(current.begin(), current.end());
    auto made = all_appended(current);
    made.values[3] = std::nullopt;
    made.result = bytes("done");
    return made;
  });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  using Values = std::vector<std::optional<Bytes>>;
  EXPECT_EQ(seen, (Values{bytes("0"), bytes("1"), std::nullopt, bytes("3")}));
  EXPECT_EQ(out.values, (Values{bytes("0+"), bytes("1+"), bytes("+"), std::nullopt}));
  EXPECT_EQ(out.result, bytes("done"));
  for (size_t i = 0; i < names.size(); ++i) EXPECT_EQ(t.raw(slot_of(names[i], Cluster::slots), names[i]), out.values[i]) << i;
}

TEST(RegistersTxn, ATransactionThatCannotBeginOrWriteSaysWhy) {
  Bench t(314);
  t.put(0, a, bytes("1"));
  auto registers = t.on(0);
  auto without = t.plain(0);
  const auto ignored = [](Outcome) {};
  EXPECT_THROW(without.transact({a}, all_appended, 1000ms, t.executor(), ignored), std::invalid_argument);
  EXPECT_THROW(registers.transact({a}, {}, 1000ms, t.executor(), ignored), std::invalid_argument);

  const auto refused = [&](std::vector<Name> names, Change fn = all_appended) {
    const auto [out, resolved] = t.transact(registers, std::move(names), std::move(fn));
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown);
    EXPECT_EQ(resolved, "");
    EXPECT_EQ(t.raw(0, a), bytes("1"));
    return out;
  };
  EXPECT_NE(refused({}).why.find("no name"), std::string::npos);
  EXPECT_NE(refused({a, b, a}).why.find("twice"), std::string::npos);
  EXPECT_NE(refused({a, b}, [](std::span<const std::optional<Bytes>>) { return Changed{{bytes("2")}, {}}; }).why.find("1 values for 2 names"),
            std::string::npos);
  EXPECT_NE(refused({a}, [](std::span<const std::optional<Bytes>>) -> Changed { throw std::runtime_error("no such field"); }).why.find("no such field"),
            std::string::npos);
  const auto declined = refused({a, b}, [](std::span<const std::optional<Bytes>>) {
    Changed made;
    made.decline = true;
    return made;
  });
  EXPECT_TRUE(declined.declined);
  EXPECT_EQ(declined.values, (std::vector<std::optional<Bytes>>{bytes("1"), std::nullopt}));

  Registers refusing(t.cluster.agreement(0), Cluster::space, t.cluster.time(),
                     TxnClock{[]() -> uint64_t { throw std::runtime_error("out of bounds"); }, 60'000});
  const auto [out, resolved] = t.transact(refusing, {a});
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(resolved, "");
  EXPECT_NE(out.why.find("out of bounds"), std::string::npos) << out.why;
}

// Only the answer needs the caller: a transaction without one for its resolving is resolved all the same.
TEST(RegistersTxn, ItsResolvingNeedNotBeAskedAfter) {
  Bench t(315);
  auto registers = t.on(0);
  const auto out = t.ran([&](auto done) { registers.transact({a, b}, all_appended, 5000ms, t.executor(), done); });
  ASSERT_TRUE(out.committed) << out.why;
  t.quiet();
  EXPECT_EQ(t.raw(0, a), bytes("+"));
  EXPECT_EQ(t.raw(1, b), bytes("+"));
}

// A slot that has moved is followed, and the facade begins there the next time. One moved to a set without
// this node, whose members make no steps, is refused, at once, until the facade hears that it has come back.
TEST(RegistersTxn, ATransactionLearnsWhereItsSlotsAre) {
  Bench t(316, 5);
  auto registers = t.on(0);
  const auto first = t.move(1, 0, t.cluster.genesis(), t.cluster.ids({0, 1, 2}));
  const auto [followed, resolved] = t.transact(registers, {a, b});
  ASSERT_TRUE(followed.committed) << followed.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(registers.serving(0), first);

  const auto away = t.move(1, 0, first, t.cluster.ids({1, 2, 3}));
  t.cluster.refused = makes_no_steps;
  for (int i = 0; i < 2; ++i) {
    const auto began = t.world.now_ms();
    const auto refused = t.transact(registers, {a, b}).first;
    EXPECT_FALSE(refused.committed);
    EXPECT_EQ(refused.serving, away) << i;
    EXPECT_NE(refused.why.find("not in the"), std::string::npos) << refused.why;
    EXPECT_LT(t.world.now_ms() - began, 2000u) << "waited for a deadline";
    EXPECT_EQ(registers.serving(0), away);
  }

  const auto back = t.move(1, 0, away, t.cluster.ids({0, 1, 2}));
  const auto again = t.transact(registers, {a, b}).first;
  ASSERT_TRUE(again.committed) << again.why;
  EXPECT_EQ(registers.serving(0), back);
  EXPECT_EQ(again.values.at(0), bytes("++"));
  EXPECT_EQ(again.values.at(1), bytes("++"));
}

// The same move, the set's members making steps: the transaction is made through one of them, and the facade begins
// at that set the next time, so nobody is passed over then.
TEST(RegistersTxn, ASlotMovedAwayFromThisNodeIsChangedByAMember) {
  Bench t(317, 5);
  auto registers = t.on(0);
  ASSERT_TRUE(t.transact(registers, {a, b}).first.committed);
  const auto away = t.move(1, 0, t.cluster.genesis(), t.cluster.ids({1, 2, 3}));
  for (int i = 0; i < 2; ++i) {
    const auto [out, resolved] = t.transact(registers, {a, b});
    ASSERT_TRUE(out.committed) << i << ": " << out.why;
    EXPECT_EQ(resolved, "") << i;
    EXPECT_EQ(registers.serving(0), away) << i;
    EXPECT_EQ(out.values.at(0), bytes(i == 0 ? "++" : "+++"));
    EXPECT_EQ(out.values.at(1), bytes(i == 0 ? "++" : "+++"));
    ASSERT_FALSE(out.forwarded.empty()) << i;
    for (const auto& step : out.forwarded) {
      EXPECT_EQ(step.slot, 0u) << i;
      ASSERT_TRUE(step.member) << i;
      EXPECT_TRUE(away.contains(*step.member)) << i;
      if (i > 0) {
        EXPECT_TRUE(step.passed.empty());
      }
    }
  }
}

// Changes and transactions of the same names from every node, crossing: each that commits is in every name
// it changed, once. Node 0's first lock, of a and its record (slot 0), is promised by its own acceptor and by
// node 1's, and taken by its own; the accepts to nodes 1 and 2 wait on the way. Node 1's crossing transaction
// fetches a from node 0's acceptor and builds on node 0's lock; from then on it reaches node 0 no more, and
// settles node 0's record with node 2 alone, not built on it. Node 2's change of a follows. Tried again, the
// first lock finds its accept under a and not under its record: it cannot tell whether its record was laid,
// and a record is laid once, so node 0's transaction ends aborted, not unknown, and nothing of it is written.
TEST(RegistersTxn, ChangesAndTransactionsOfTheSameNamesAllCount) {
  Bench t(400);
  auto transacting = t.on(0);
  auto crossing = t.on(1);
  auto changing = t.plain(2);
  std::array<std::optional<Outcome>, 3> out;
  const auto into = [&](size_t i) { return [&out, i](Outcome o) { out[i] = std::move(o); }; };
  const auto settle = [&] {
    bool there = false;
    t.world.after(100, [&] { there = true; });
    t.world.run_until([&] { return there; }, 4'000'000);
  };
  bool promised = false;
  bool fetched = false;
  size_t refused = 0;
  t.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes answer) {
    // Node 1's promise lets node 0 send its accept, which waits on the way to node 1.
    if (type == net::message::agree_prepare && to == 1 && !promised && !decode_prepare_answer(answer).refused) {
      promised = true;
      t.cluster.hold(0, 1);
    }
    // Node 0 gives node 1 the value under its lock; that answer arrives, and nothing between them after it.
    if (type == net::message::agree_fetch && to == 0 && promised && !fetched) {
      fetched = true;
      t.cluster.unblock_all();
      t.cluster.block(1, 0);
      t.cluster.block(2, 0);
    }
    if (type == net::message::agree_accept && to == 1 && decode_accept_answer(answer).refused) ++refused;
    return answer;
  };
  t.cluster.hold(0, 2);
  transacting.transact({a, b}, all_appended, 10000ms, t.executor(), into(0));
  ASSERT_TRUE(t.world.run_until([&] { return promised; }, 4'000'000));
  settle();

  t.cluster.block(1, 2);
  crossing.transact({b, a}, all_appended, 10000ms, t.executor(), into(1));
  ASSERT_TRUE(t.world.run_until([&] { return out[1].has_value(); }, 8'000'000));
  EXPECT_TRUE(fetched) << "node 1 fetched a from node 0";
  changing.change(a, appended, 10000ms, t.executor(), into(2));
  ASSERT_TRUE(t.world.run_until([&] { return out[2].has_value(); }, 8'000'000));
  EXPECT_FALSE(out[0]) << out[0]->why;

  t.cluster.unblock_all();
  refused = 0;
  t.cluster.release(0, 1);
  t.cluster.release(0, 2);
  ASSERT_TRUE(t.world.run_until([&] { return out[0].has_value(); }, 8'000'000));
  t.cluster.altered = nullptr;
  EXPECT_EQ(refused, 1u) << "node 1 refused the first try";
  EXPECT_TRUE(out[1]->committed) << out[1]->why;
  EXPECT_TRUE(out[2]->committed) << out[2]->why;
  EXPECT_FALSE(out[0]->committed);
  EXPECT_FALSE(out[0]->unknown) << out[0]->why;
  EXPECT_NE(out[0]->why.find("nothing of this transaction is written"), std::string::npos) << out[0]->why;
  const size_t both = size_t(out[0]->committed) + size_t(out[1]->committed);
  t.quiet();
  auto reading = t.plain(2);
  EXPECT_EQ(t.read(reading, a).values.at(0), Bytes(both + size_t(out[2]->committed), '+'));
  EXPECT_EQ(t.read(reading, b).values.at(0), Bytes(both, '+'));
}

// A change that was taken before the lock was laid over it, its answers lost: it is in the value the lock
// kept, so it is told as committed, and tried again it would be applied twice.
TEST(RegistersTxn, AChangeUnderALockLaidSinceIsNotAppliedAgain) {
  for (const bool readable : {true, false}) {
    Bench t(318);
    const auto id = TxnId::of(10, node(7), node(7));
    TxnRecord record;
    record.state = TxnState::pending;
    record.expiry_stamp = live;
    t.put(home, record_name(id), encode_record(record));
    const auto taken = [&](size_t at) {
      const auto state = t.cluster.store(at).state(0, a);
      return state && state->has_value;
    };
    auto registers = t.on(0);
    std::optional<Outcome> out;
    registers.change(a, appended, 20000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
    t.world.run_until([&] { return taken(0); }, 100'000);
    ASSERT_TRUE(taken(0));
    t.cluster.block(1, 0);
    t.cluster.block(2, 0);
    t.world.run_until([&] { return taken(1); }, 100'000);
    ASSERT_TRUE(taken(1));
    ASSERT_FALSE(out) << "its answers were not lost";
    auto lock = encode_intent(Intent{id, home, bytes("+")});
    if (!readable) lock.at(5) = 3;
    t.put(0, a, lock, 1);
    ASSERT_FALSE(out);
    t.cluster.unblock_all();
    t.world.run_until([&] { return out.has_value(); }, 8'000'000);
    ASSERT_TRUE(out);
    EXPECT_TRUE(out->committed) << out->why;
    if (readable) {
      ASSERT_EQ(out->values.size(), 1u);
      EXPECT_EQ(out->values.at(0), bytes("+"));
    } else {
      EXPECT_TRUE(out->values.empty());
      EXPECT_NE(out->why.find("format"), std::string::npos) << out->why;
    }
    EXPECT_EQ(t.raw(0, a), lock);
  }
}

// The node goes while a call waits for a lock: the call still ends, and says it did not commit.
TEST(RegistersTxn, ACallWaitingWhenTheNodeGoesStillEnds) {
  Bench t(317);
  LeftOver left(t, TxnState::pending, live);
  auto registers = t.on(0);
  std::optional<Outcome> out;
  registers.change(a, appended, 2000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
  // By time: while it waits there is little else to step through, and a count of steps could reach its deadline.
  bool waited = false;
  t.world.after(500, [&] { waited = true; });
  t.world.run_until([&] { return waited || out.has_value(); }, 8'000'000);
  ASSERT_FALSE(out);
  t.cluster.crash(0);
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  // It ends because the node went, never as its deadline passing (0.16.0).
  EXPECT_NE(out->why.find("stopping"), std::string::npos) << out->why;
  EXPECT_EQ(out->why.find("deadline"), std::string::npos) << out->why;
  // And the world goes idle: nothing books again and again on what is left (the cluster checks the count).
  uint64_t steps = 0;
  while (steps < 100'000 && t.world.step()) ++steps;
  EXPECT_LT(steps, 100'000u) << "the world never went idle";
}

// A caller's slot function (Mimir's hash slots): a name beginning with a digit lives in the slot that
// digit names, whatever slot_of says.
Slot leading(std::span<const uint8_t> name, uint32_t) { return name.empty() ? 0 : static_cast<Slot>(name[0] - '0'); }
// The `nth` name `leading` puts in `slot` that slot_of would put elsewhere.
Name led(Slot slot, int nth = 0) {
  for (int i = 0;; ++i) {
    auto name = bytes(std::to_string(slot) + " " + std::to_string(i));
    if (slot_of(name, Cluster::slots) != slot && nth-- == 0) return name;
  }
}

// Change, read and forget each find the name where the caller's function puts it; the default is slot_of.
TEST(RegistersTxn, ACallersSlotFunctionPlacesChangeReadAndForget) {
  Bench t(330);
  const auto one = led(1);
  const auto two = led(2);
  auto registers = t.slotted(0, leading);
  ASSERT_TRUE(t.change(registers, one).committed);
  EXPECT_EQ(t.raw(1, one), bytes("+"));
  EXPECT_EQ(t.raw(slot_of(one, Cluster::slots), one), std::nullopt);

  t.put(2, two, bytes("there"));
  const auto read = t.read(registers, two);
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), bytes("there"));

  ASSERT_TRUE(t.forget(registers, one).committed);
  EXPECT_EQ(t.raw(1, one), std::nullopt);

  // Unchanged without one: slot_of.
  auto plain = t.plain(1);
  ASSERT_TRUE(t.change(plain, one).committed);
  EXPECT_EQ(t.raw(slot_of(one, Cluster::slots), one), bytes("+"));
  EXPECT_EQ(t.raw(1, one), std::nullopt);
}

// A transaction over caller-slotted names commits in their slots, and one left by a dead owner is finished
// by a reader as it is with slot_of: its intents name their record's slot, and its record its names' slots.
TEST(RegistersTxn, ATransactionAcrossCallerSlotsResolvesAsWithSlotOf) {
  Bench t(331);
  auto registers = t.slotted(2, leading);
  const auto one = led(1);
  const auto two = led(2);
  const auto [out, resolved] = t.transact(registers, {one, two});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.raw(1, one), bytes("+"));
  EXPECT_EQ(t.raw(2, two), bytes("+"));

  // A dead owner's committed transaction over two more such names, its record in `home`.
  const auto one_a = led(1, 1);
  const auto two_b = led(2, 1);
  const auto id = TxnId::of(10, node(7), node(7));
  TxnRecord record;
  record.state = TxnState::committed;
  record.expiry_stamp = 100;
  record.commit_stamp = 50;
  record.slots = {1, 2};
  record.names = {{one_a}, {two_b}};
  record.values = {{bytes("new a")}, {bytes("new b")}};
  t.put(home, record_name(id), encode_record(record));
  t.put(1, one_a, encode_intent(Intent{id, home, bytes("old a")}));
  t.put(2, two_b, encode_intent(Intent{id, home, bytes("old b")}));
  const auto read = t.read(registers, one_a);
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), bytes("new a"));
  t.quiet();
  EXPECT_EQ(t.raw(2, two_b), bytes("new b"));
  EXPECT_FALSE(t.raw(home, record_name(id)));
}

// A slot past the table is the caller's function's error: every call is refused saying so, and nothing
// is written.
TEST(RegistersTxn, ACallersSlotPastTheTableIsRefused) {
  Bench t(332);
  auto registers = t.slotted(0, [](std::span<const uint8_t>, uint32_t count) { return count; });
  const auto name = bytes("k");
  for (const auto& out : {t.change(registers, name), t.read(registers, name), t.forget(registers, name)}) {
    EXPECT_FALSE(out.committed);
    EXPECT_NE(out.why.find("past the table"), std::string::npos) << out.why;
  }
  std::optional<Outcome> transacted;
  registers.transact({name}, all_appended, 5000ms, t.executor(), [&](Outcome out) { transacted = std::move(out); });
  t.world.run_until([&] { return transacted.has_value(); }, 8'000'000);
  ASSERT_TRUE(transacted);
  EXPECT_FALSE(transacted->committed);
  EXPECT_NE(transacted->why.find("past the table"), std::string::npos) << transacted->why;
  EXPECT_EQ(t.raw(slot_of(name, Cluster::slots), name), std::nullopt);
}

// A transaction whose facade is destroyed while it waits for a lock never runs its function, which may hold
// what the facade's owner owned: it ends not committed, saying why, and every name keeps its value.
TEST(RegistersTxn, AFunctionIsNotRunOnceItsFacadeIsDestroyed) {
  Bench t(333);
  LeftOver left(t, TxnState::pending, live);
  auto registers = std::make_unique<Registers>(t.on(0));
  bool ran = false;
  std::optional<Outcome> out;
  std::optional<std::string> resolved;
  registers->transact(
      {a, b},
      [&](std::span<const std::optional<Bytes>> current) {
        ran = true;
        return all_appended(current);
      },
      10000ms, t.executor(), [&](Outcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  // By time, as above: it waits for the older transaction's lock.
  bool waited = false;
  t.world.after(500, [&] { waited = true; });
  t.world.run_until([&] { return waited || out.has_value(); }, 8'000'000);
  ASSERT_FALSE(out) << "it did not wait";
  registers.reset();
  auto aborted = left.record;
  aborted.state = TxnState::aborted;
  t.put(home, record_name(left.id), encode_record(aborted));
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(ran);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->declined);
  EXPECT_FALSE(out->unknown);
  EXPECT_NE(out->why.find("the facade that began it was destroyed"), std::string::npos) << out->why;
  t.quiet();
  EXPECT_EQ(t.raw(0, a), bytes("old a"));
  EXPECT_EQ(t.raw(1, b), bytes("old b"));
}

// A copy is a facade of its own: its transaction goes on when the facade it was copied from is destroyed.
TEST(RegistersTxn, ACopysTransactionOutlivesTheFacadeItWasCopiedFrom) {
  Bench t(334);
  LeftOver left(t, TxnState::pending, live);
  auto original = std::make_unique<Registers>(t.on(0));
  Registers copy = *original;
  bool ran = false;
  std::optional<Outcome> out;
  copy.transact(
      {a, b},
      [&](std::span<const std::optional<Bytes>> current) {
        ran = true;
        return all_appended(current);
      },
      10000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
  bool waited = false;
  t.world.after(500, [&] { waited = true; });
  t.world.run_until([&] { return waited || out.has_value(); }, 8'000'000);
  ASSERT_FALSE(out) << "it did not wait";
  original.reset();
  auto aborted = left.record;
  aborted.state = TxnState::aborted;
  t.put(home, record_name(left.id), encode_record(aborted));
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_TRUE(ran);
  ASSERT_TRUE(out->committed) << out->why;
  EXPECT_EQ(out->values, (std::vector<std::optional<Bytes>>{bytes("old a+"), bytes("old b+")}));
}

// Once done is posted the function is never run: here the second part's lock is held past the deadline,
// and the holder then aborted, which would let it be taken.
TEST(RegistersTxn, AFunctionIsNeverRunAfterDone) {
  Bench t(335);
  LeftOver left(t, TxnState::pending, live);
  t.put(0, a, bytes("old a"));
  const auto genesis = t.cluster.genesis();
  std::vector<TxnPart> parts{TxnPart{0, genesis.nodes, Cluster::genesis_version, {a}, {}}, TxnPart{1, genesis.nodes, Cluster::genesis_version, {b}, {}}};
  Agreement::TxnOptions options;
  options.now = [&t] { return ++t.clock; };
  options.lifetime = 60'000;
  bool ran = false;
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(0).transact(
      Cluster::space, std::move(parts), std::move(options),
      [&](const std::vector<std::vector<std::optional<Bytes>>>& current) {
        ran = true;
        TxnChanged made;
        for (const auto& part : current) made.values.push_back({plus(part.at(0))});
        return made;
      },
      500ms, t.executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  auto aborted = left.record;
  aborted.state = TxnState::aborted;
  t.put(home, record_name(left.id), encode_record(aborted));
  t.world.run_until([&] { return resolved.has_value(); }, 8'000'000);
  t.quiet();
  EXPECT_FALSE(ran);
  EXPECT_EQ(t.raw(0, a), bytes("old a"));
}

// The prefix guard through the facade (TODO/2026-12-13-0.16.0-design.md section 5c). Every name of the caller's in one slot.
Slot together(std::span<const uint8_t>, uint32_t) { return 0; }

TEST(RegistersPrefixGuard, AChangeCommitsOnlyWhileNothingUnderThePrefixChanged) {
  Bench t{71};
  auto registers = t.guarding(0, together);
  ASSERT_TRUE(t.change(registers, bytes("p/a")).committed);
  const auto read = [&] { return t.ran([&](auto done) { registers.read_prefix(bytes("p/"), 5000ms, t.executor(), done); }); };
  const auto guarded = [&](const Bytes& revision, std::vector<Guard> guards = {}) {
    return t.ran([&](auto done) { registers.change(bytes("k"), guards, PrefixGuard{bytes("p/"), revision}, appended, 5000ms, t.executor(), done); });
  };
  const auto before = read();
  ASSERT_TRUE(before.committed) << before.why;
  EXPECT_EQ(before.names, (std::vector<Name>{bytes("p/a")}));
  EXPECT_TRUE(guarded(before.prefix_revision).committed);
  const Guard named{bytes("p/a"), before.changed_at.at(0)};
  EXPECT_TRUE(guarded(before.prefix_revision, {named}).committed);
  ASSERT_TRUE(t.change(registers, bytes("p/b")).committed);
  const auto refused = guarded(before.prefix_revision, {named});
  EXPECT_FALSE(refused.committed);
  EXPECT_TRUE(refused.prefix_failed) << refused.why;
  EXPECT_EQ(refused.prefix_revision, read().prefix_revision);
  EXPECT_EQ(t.read(registers, bytes("k")).values.at(0), bytes("++"));
  EXPECT_TRUE(guarded(refused.prefix_revision).committed);
}

// The key of a group whose names slot_of() puts in another slot than `than`.
std::string group_outside(Slot than) {
  for (int i = 0;; ++i) {
    const auto group = "g" + std::to_string(i);
    if (slot_of(bytes(group), Cluster::slots) != than) return group;
  }
}

// Names under one prefix that slot_of() puts apart: without a separator no prefix is guarded by, rather than by one slot's names alone.
TEST(RegistersPrefixGuard, AFacadeWithoutASeparatorGuardsByNoPrefix) {
  Bench t{76};
  auto registers = t.on(0);
  const auto never = [](Outcome) { ADD_FAILURE() << "told, though it threw"; };
  // Refused for having no separator, not for a prefix that lacks one: without one there is none to look for.
  const auto refused_for_no_separator = [](const auto& ask) {
    try {
      ask();
      ADD_FAILURE() << "not refused";
    } catch (const std::invalid_argument& e) {
      EXPECT_NE(std::string(e.what()).find("needs a facade with a separator"), std::string::npos) << e.what();
    }
  };
  refused_for_no_separator([&] { registers.read_prefix(bytes("p/"), 5000ms, t.executor(), never); });
  refused_for_no_separator([&] { registers.change(bytes("p/k"), {}, PrefixGuard{bytes("p/"), Bytes(33, 1)}, appended, 5000ms, t.executor(), never); });
  t.quiet();
  EXPECT_FALSE(t.read(registers, bytes("p/k")).values.at(0));
}

// With one, every name under the prefix is in the prefix's slot, though slot_of() of the whole names would spread them.
TEST(RegistersPrefixGuard, EveryNameUnderThePrefixIsSeen) {
  Bench t{77};
  auto registers = t.guarding(0);
  const auto at = slot_of(bytes("p"), Cluster::slots);
  const auto read = [&] { return t.ran([&](auto done) { registers.read_prefix(bytes("p/"), 5000ms, t.executor(), done); }); };
  const auto guarded = [&](const Bytes& revision) {
    return t.ran([&](auto done) { registers.change(bytes("p"), {}, PrefixGuard{bytes("p/"), revision}, appended, 5000ms, t.executor(), done); });
  };
  auto revision = read().prefix_revision;
  std::set<Slot> by_whole_name;
  for (int i = 0; i < 8; ++i) {
    const auto name = bytes("p/" + std::to_string(i));
    by_whole_name.insert(slot_of(name, Cluster::slots));
    ASSERT_TRUE(t.change(registers, name).committed);
    EXPECT_EQ(t.raw(at, name), bytes("+"));
    const auto refused = guarded(revision);
    EXPECT_FALSE(refused.committed);
    EXPECT_TRUE(refused.prefix_failed) << refused.why;
    revision = read().prefix_revision;
  }
  EXPECT_GT(by_whole_name.size(), 1u);
  EXPECT_TRUE(guarded(revision).committed);
}

// Prefixes within prefixes are of one slot, by the first separator alone: a write under the inner one fails a guard by either.
TEST(RegistersPrefixGuard, NestedPrefixesAreOfOneSlot) {
  Bench t{78};
  auto registers = t.guarding(0);
  const auto read = [&](const char* prefix) {
    const auto out = t.ran([&](auto done) { registers.read_prefix(bytes(prefix), 5000ms, t.executor(), done); });
    EXPECT_TRUE(out.committed) << out.why;
    return out;
  };
  const auto outer = read("a/").prefix_revision;
  const auto inner = read("a/b/").prefix_revision;
  ASSERT_TRUE(t.change(registers, bytes("a/b/c")).committed);
  EXPECT_EQ(read("a/").names, (std::vector<Name>{bytes("a/b/c")}));
  EXPECT_EQ(read("a/b/").names, (std::vector<Name>{bytes("a/b/c")}));
  for (const auto& [prefix, revision] : {std::pair{"a/", outer}, std::pair{"a/b/", inner}}) {
    const auto out = t.ran([&](auto done) { registers.change(bytes("a/k"), {}, PrefixGuard{bytes(prefix), revision}, appended, 5000ms, t.executor(), done); });
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.prefix_failed) << out.why;
  }
}

// An empty part before the separator is a part as any other.
TEST(RegistersPrefixGuard, TheSeparatorAloneIsAPrefix) {
  Bench t{79};
  auto registers = t.guarding(0);
  ASSERT_TRUE(t.change(registers, bytes("/x")).committed);
  const auto out = t.ran([&](auto done) { registers.read_prefix(bytes("/"), 5000ms, t.executor(), done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.names, (std::vector<Name>{bytes("/x")}));
  EXPECT_EQ(t.raw(slot_of({}, Cluster::slots), bytes("/x")), bytes("+"));
}

// Names kept where the space's placement does not put them are told, each with where it is and belongs, and no other.
TEST(RegistersMisplaced, NamesWrittenByAnotherPlacementAreTold) {
  Bench t{80};
  auto before = t.on(0);
  auto after = t.grouped(1);
  const auto belongs = slot_of(bytes("p"), Cluster::slots);
  std::set<Name, NameBefore> astray;
  for (int i = 0; i < 8; ++i) {
    const auto name = bytes("p/" + std::to_string(i));
    ASSERT_TRUE(t.change(before, name).committed);
    if (slot_of(name, Cluster::slots) != belongs) astray.insert(name);
  }
  ASSERT_TRUE(t.change(after, bytes("p/new")).committed);
  ASSERT_FALSE(astray.empty());
  const auto found = t.misplaced(after);
  EXPECT_TRUE(found.checked) << found.why;
  std::set<Name, NameBefore> told;
  for (const auto& each : found.misplaced) {
    told.insert(each.name);
    EXPECT_EQ(each.slot, slot_of(each.name, Cluster::slots));
    EXPECT_EQ(each.belongs, belongs);
  }
  EXPECT_EQ(told, astray);
  EXPECT_EQ(found.misplaced.size(), astray.size());
  for (const auto& name : astray) ASSERT_TRUE(t.forget(before, name).committed);
  const auto clean = t.misplaced(after);
  EXPECT_TRUE(clean.checked) << clean.why;
  EXPECT_TRUE(clean.misplaced.empty());
}

// No prefix is guarded by until a whole pass has found every name in its place: not before one, nor after one that found a name
// astray or was cut short, and no longer once a later one finds one.
TEST(RegistersMisplaced, APrefixIsGuardedByOnlyAfterACleanPass) {
  Bench t{85};
  auto registers = t.grouped(0);
  const auto belongs = slot_of(bytes("p"), Cluster::slots);
  const Slot elsewhere = (belongs + 1) % Cluster::slots;
  const auto stray = bytes("p/old");
  t.put(elsewhere, stray, bytes("v"));
  const auto read = [&](Registers& by) { return t.ran([&](auto done) { by.read_prefix(bytes("p/"), 5000ms, t.executor(), done); }); };
  const auto guarded = [&](const Bytes& revision) {
    return t.ran([&](auto done) { registers.change(bytes("p/k"), {}, PrefixGuard{bytes("p/"), revision}, appended, 5000ms, t.executor(), done); });
  };
  const auto refused = [&](const char* when) {
    for (const auto& out : {read(registers), guarded(Bytes(33, 1))}) {
      EXPECT_FALSE(out.committed) << when;
      EXPECT_FALSE(out.guard_failed) << when;
      EXPECT_NE(out.why.find("misplaced()"), std::string::npos) << when << ": " << out.why;
    }
  };
  refused("before a pass");
  const auto found = t.misplaced(registers);
  EXPECT_TRUE(found.checked) << found.why;
  ASSERT_EQ(found.misplaced.size(), 1u);
  EXPECT_EQ(found.misplaced[0].name, stray);
  EXPECT_EQ(found.misplaced[0].slot, elsewhere);
  EXPECT_EQ(found.misplaced[0].belongs, belongs);
  refused("a name astray");

  // Moved to where it belongs; a pass cut short still proves nothing.
  t.put(belongs, stray, bytes("v"));
  t.put(elsewhere, stray, std::nullopt);
  EXPECT_FALSE(t.misplaced(registers, 0ms).checked);
  refused("a pass cut short");

  EXPECT_TRUE(t.misplaced(registers).checked);
  auto copy = registers;
  const auto before = read(copy);
  ASSERT_TRUE(before.committed) << before.why;
  EXPECT_EQ(before.names, (std::vector<Name>{stray}));
  EXPECT_FALSE(t.misplaced(registers, 0ms).checked);
  const auto out = guarded(before.prefix_revision);
  EXPECT_TRUE(out.committed) << "a pass cut short takes nothing back: " << out.why;

  t.put(elsewhere, stray, bytes("v"));
  EXPECT_EQ(t.misplaced(registers).misplaced.size(), 1u);
  refused("a name astray again");
}

TEST(RegistersMisplaced, ANameTheSlotFunctionHasNoSlotForIsTold) {
  Bench t{81};
  auto writer = t.slotted(0, together);
  ASSERT_TRUE(t.change(writer, bytes("k")).committed);
  auto registers = t.slotted(0, [](std::span<const uint8_t>, uint32_t count) { return count; });
  const auto found = t.misplaced(registers);
  EXPECT_TRUE(found.checked) << found.why;
  ASSERT_EQ(found.misplaced.size(), 1u);
  EXPECT_EQ(found.misplaced[0].name, bytes("k"));
  EXPECT_FALSE(found.misplaced[0].belongs);
}

// More names in a slot than a page holds, the one astray the last of them.
TEST(RegistersMisplaced, EveryPageOfASlotIsLookedAt) {
  Bench t{82};
  auto registers = t.slotted(0, [](std::span<const uint8_t> name, uint32_t) -> Slot { return name[0] == 'z' ? 1 : 0; });
  for (size_t i = 0; i <= max_names_page; ++i) t.put(0, bytes("n" + std::to_string(i)), bytes("v"));
  t.put(0, bytes("z"), bytes("v"));
  const auto found = t.misplaced(registers);
  EXPECT_TRUE(found.checked) << found.why;
  ASSERT_EQ(found.misplaced.size(), 1u);
  EXPECT_EQ(found.misplaced[0].name, bytes("z"));
  EXPECT_EQ(found.misplaced[0].slot, 0u);
  EXPECT_EQ(found.misplaced[0].belongs, Slot{1});
}

// A pass cut short says so, and where; an empty list then proves nothing.
TEST(RegistersMisplaced, APassThatCannotBeMadeSaysSo) {
  Bench t{83};
  auto registers = t.grouped(0);
  t.cluster.block(0, 1);
  t.cluster.block(0, 2);
  const auto found = t.misplaced(registers, 1000ms);
  EXPECT_FALSE(found.checked);
  EXPECT_NE(found.why.find("slot 0"), std::string::npos) << found.why;
}

// An orphan past its lifetime is aborted by a facade with a clock, as it is on a name; without one it holds the read to its deadline.
TEST(RegistersPrefixGuard, AnExpiredHolderUnderThePrefixIsAborted) {
  Bench t{72};
  auto without = Registers(t.cluster.agreement(0), Cluster::space, t.cluster.time(), {}, together, '/');
  auto with = t.guarding(0, together);
  ASSERT_TRUE(t.misplaced(without).checked);
  const LeftOver left(t, TxnState::pending);
  const auto name = bytes("p/a");
  t.put(0, name, left.lock("old"));
  const auto read = [&](Registers& by) { return t.ran([&](auto done) { by.read_prefix(bytes("p/"), 1000ms, t.executor(), done); }); };
  EXPECT_FALSE(read(without).committed);
  EXPECT_TRUE(is_intent(*t.raw(0, name)));
  const auto out = read(with);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(t.raw(0, name), bytes("old"));
}

TEST(RegistersPrefixGuard, AGuardedChangeAbortsAnExpiredHolderUnderThePrefix) {
  Bench t{73};
  auto registers = t.guarding(0, together);
  const auto name = bytes("p/a");
  ASSERT_TRUE(t.change(registers, name).committed);
  const auto read = [&] { return t.ran([&](auto done) { registers.read_prefix(bytes("p/"), 5000ms, t.executor(), done); }); };
  const auto before = read();
  ASSERT_TRUE(before.committed) << before.why;
  const LeftOver left(t, TxnState::pending);
  t.put(0, name, left.lock("old"));
  const auto out =
      t.ran([&](auto done) { registers.change(bytes("k"), {}, PrefixGuard{bytes("p/"), before.prefix_revision}, appended, 5000ms, t.executor(), done); });
  EXPECT_FALSE(out.committed) << "the name was written since, by the lock and by its abort";
  EXPECT_FALSE(out.guard_held) << out.why;
  EXPECT_TRUE(out.prefix_failed) << out.why;
  EXPECT_EQ(t.raw(0, name), bytes("old"));
  EXPECT_EQ(out.prefix_revision, read().prefix_revision);
}

TEST(RegistersPrefixGuard, ASlotMovedIsFollowedByTheReadAndTheChange) {
  Bench t{74};
  auto writer = t.guarding(0, together);
  ASSERT_TRUE(t.change(writer, bytes("p/a")).committed);
  const auto& nodes = t.cluster.genesis().nodes;
  auto reader = t.guarding(0, together);
  auto changer = t.guarding(1, together);
  const auto to = t.move(0, 0, writer.serving(0), {nodes[0], nodes[1]});
  const auto read = t.ran([&](auto done) { reader.read_prefix(bytes("p/"), 5000ms, t.executor(), done); });
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(reader.serving(0), to);
  const auto out =
      t.ran([&](auto done) { changer.change(bytes("k"), {}, PrefixGuard{bytes("p/"), read.prefix_revision}, appended, 5000ms, t.executor(), done); });
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(changer.serving(0), to);
}

TEST(RegistersPrefixGuard, WhatCannotBeAskedIsRefused) {
  Bench t{75};
  auto registers = t.guarding(0);
  const auto never = [](Outcome) { ADD_FAILURE() << "told, though it threw"; };
  const Bytes revision(33, 1);
  const auto change = [&](const Name& name, std::vector<Guard> guards, PrefixGuard prefix) {
    registers.change(name, std::move(guards), std::move(prefix), appended, 5000ms, t.executor(), never);
  };
  const auto name = bytes("p/k");
  const auto other = group_outside(slot_of(bytes("p"), Cluster::slots));
  // One whose names may be in several slots, the empty one included.
  for (const auto& prefix : {bytes("p"), Bytes{}}) {
    EXPECT_THROW(registers.read_prefix(prefix, 5000ms, t.executor(), never), std::invalid_argument);
    EXPECT_THROW(change(name, {}, {prefix, revision}), std::invalid_argument);
  }
  auto longest = bytes("p/");
  longest.resize(max_name + 1, 'p');
  EXPECT_THROW(registers.read_prefix(longest, 5000ms, t.executor(), never), std::invalid_argument);
  EXPECT_THROW(change(name, {}, {longest, revision}), std::invalid_argument);
  EXPECT_THROW(change(name, {}, {bytes("p/"), {}}), std::invalid_argument);
  EXPECT_THROW(change(name, {}, {bytes(other + "/"), revision}), std::invalid_argument);
  EXPECT_THROW(change(name, {Guard{bytes(other), {}}}, {bytes("p/"), revision}), std::invalid_argument);
  EXPECT_THROW(change(name, {Guard{name, {}}}, {bytes("p/"), revision}), std::invalid_argument);
}

// The slot function's own error, told as on any other call of it.
TEST(RegistersPrefixGuard, APrefixPlacedPastTheTableIsRefused) {
  Bench t{84};
  auto registers = t.grouped(0, [](std::span<const uint8_t>, uint32_t count) { return count; });
  const auto read = t.ran([&](auto done) { registers.read_prefix(bytes("p/"), 5000ms, t.executor(), done); });
  EXPECT_FALSE(read.committed);
  EXPECT_NE(read.why.find("past the table"), std::string::npos) << read.why;
  const auto out = t.ran([&](auto done) { registers.change(bytes("p/k"), {}, PrefixGuard{bytes("p/"), Bytes(33, 1)}, appended, 5000ms, t.executor(), done); });
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("past the table"), std::string::npos) << out.why;
}

// Registers::transact() says how a transaction that did not commit ended, by type (Outcome::ended, 0.16.0): the
// transaction's own kind carried, and the facade's for what it refuses itself. Each ending is forced as the test above
// that it is taken from forces it.

// Committed or declined there is no kind to tell, and a change of one register has none.
TEST(RegistersTxnEnded, ACommittedOneAndADeclinedOneSayNoKind) {
  Bench t(315);
  auto registers = t.on(0);
  const auto out = t.ran([&](auto done) { registers.transact({a, b}, all_appended, 5000ms, t.executor(), done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::none);
  t.quiet();
  EXPECT_EQ(t.change(registers, a).ended, TxnEnded::none);

  Bench d(314);
  d.put(0, a, bytes("1"));
  auto declining = d.on(0);
  const auto [declined, resolved] = d.transact(declining, {a, b}, [](std::span<const std::optional<Bytes>>) {
    Changed made;
    made.decline = true;
    return made;
  });
  ASSERT_TRUE(declined.declined);
  EXPECT_FALSE(declined.committed);
  EXPECT_EQ(declined.ended, TxnEnded::none);
}

// As it was made it can never commit: no name, a name twice, a function that fails or answers what cannot be written,
// a name its slot function places past the table.
TEST(RegistersTxnEnded, OneThatCanNeverCommitAsMadeSaysRefused) {
  Bench t(314);
  t.put(0, a, bytes("1"));
  auto registers = t.on(0);
  const auto refused = [&](std::vector<Name> names, Change fn = all_appended) {
    const auto out = t.transact(registers, std::move(names), std::move(fn)).first;
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.declined);
    EXPECT_FALSE(out.unknown);
    EXPECT_EQ(out.ended, TxnEnded::refused) << out.why;
    return out.why;
  };
  EXPECT_NE(refused({}).find("no name"), std::string::npos);
  EXPECT_NE(refused({a, b, a}).find("twice"), std::string::npos);
  EXPECT_NE(refused({a, b}, [](std::span<const std::optional<Bytes>>) { return Changed{{bytes("2")}, {}}; }).find("1 values for 2 names"), std::string::npos);
  EXPECT_NE(refused({a}, [](std::span<const std::optional<Bytes>>) -> Changed { throw std::runtime_error("no such field"); }).find("no such field"),
            std::string::npos);

  Bench past(332);
  auto slotted = past.slotted(0, [](std::span<const uint8_t>, uint32_t count) { return count; });
  std::optional<Outcome> transacted;
  slotted.transact({bytes("k")}, all_appended, 5000ms, past.executor(), [&](Outcome out) { transacted = std::move(out); });
  past.world.run_until([&] { return transacted.has_value(); }, 8'000'000);
  ASSERT_TRUE(transacted);
  EXPECT_FALSE(transacted->committed);
  EXPECT_NE(transacted->why.find("past the table"), std::string::npos) << transacted->why;
  EXPECT_EQ(transacted->ended, TxnEnded::refused);
}

// Its first lock was lost to the changes that crossed it (ChangesAndTransactionsOfTheSameNamesAllCount, above): nothing
// of it is written, and begun again it may commit. The two that committed say no kind.
TEST(RegistersTxnEnded, OneWhoseFirstLockWasLostSaysAborted) {
  Bench t(400);
  auto transacting = t.on(0);
  auto crossing = t.on(1);
  auto changing = t.plain(2);
  std::array<std::optional<Outcome>, 3> out;
  const auto into = [&](size_t i) { return [&out, i](Outcome o) { out[i] = std::move(o); }; };
  const auto settle = [&] {
    bool there = false;
    t.world.after(100, [&] { there = true; });
    t.world.run_until([&] { return there; }, 4'000'000);
  };
  bool promised = false;
  bool fetched = false;
  t.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes answer) {
    if (type == net::message::agree_prepare && to == 1 && !promised && !decode_prepare_answer(answer).refused) {
      promised = true;
      t.cluster.hold(0, 1);
    }
    if (type == net::message::agree_fetch && to == 0 && promised && !fetched) {
      fetched = true;
      t.cluster.unblock_all();
      t.cluster.block(1, 0);
      t.cluster.block(2, 0);
    }
    return answer;
  };
  t.cluster.hold(0, 2);
  transacting.transact({a, b}, all_appended, 10000ms, t.executor(), into(0));
  ASSERT_TRUE(t.world.run_until([&] { return promised; }, 4'000'000));
  settle();

  t.cluster.block(1, 2);
  crossing.transact({b, a}, all_appended, 10000ms, t.executor(), into(1));
  ASSERT_TRUE(t.world.run_until([&] { return out[1].has_value(); }, 8'000'000));
  changing.change(a, appended, 10000ms, t.executor(), into(2));
  ASSERT_TRUE(t.world.run_until([&] { return out[2].has_value(); }, 8'000'000));
  ASSERT_FALSE(out[0]) << out[0]->why;

  t.cluster.unblock_all();
  t.cluster.release(0, 1);
  t.cluster.release(0, 2);
  ASSERT_TRUE(t.world.run_until([&] { return out[0].has_value(); }, 8'000'000));
  t.cluster.altered = nullptr;
  EXPECT_FALSE(out[0]->committed);
  EXPECT_FALSE(out[0]->unknown) << out[0]->why;
  EXPECT_NE(out[0]->why.find("nothing of this transaction is written"), std::string::npos) << out[0]->why;
  EXPECT_EQ(out[0]->ended, TxnEnded::aborted);
  ASSERT_TRUE(out[1]->committed) << out[1]->why;
  ASSERT_TRUE(out[2]->committed) << out[2]->why;
  EXPECT_EQ(out[1]->ended, TxnEnded::none);
  EXPECT_EQ(out[2]->ended, TxnEnded::none);
}

// Nothing is wrong with the transaction, and this node could not begin it: its agreement has ended, or its clock
// gives no stamp.
TEST(RegistersTxnEnded, OneThisNodeCouldNotBeginSaysUnreached) {
  Bench t(319);
  auto registers = t.on(0);
  ASSERT_TRUE(t.change(registers, a).committed);
  for (const size_t to : {1, 2}) t.cluster.block(0, to);
  std::optional<Outcome> under_way;
  registers.change(b, appended, 60'000ms, t.executor(), [&](Outcome out) { under_way = std::move(out); });
  t.world.run_until([] { return false; }, 5);
  t.cluster.crash(0);
  const auto together = t.transact(registers, {a, b}).first;
  EXPECT_FALSE(together.committed);
  EXPECT_FALSE(together.unknown);
  EXPECT_EQ(together.why, "this node's agreement has ended");
  EXPECT_EQ(together.ended, TxnEnded::unreached);

  Bench c(314);
  c.put(0, a, bytes("1"));
  Registers refusing(c.cluster.agreement(0), Cluster::space, c.cluster.time(),
                     TxnClock{[]() -> uint64_t { throw std::runtime_error("out of bounds"); }, 60'000});
  const auto out = c.transact(refusing, {a}).first;
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("out of bounds"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::unreached);
}

// Its facade was destroyed while it waited for a lock: its function is never run, and that is not the function's
// failing. Begun again on a facade that lives, it may commit.
TEST(RegistersTxnEnded, OneWhoseFacadeWasDestroyedSaysUnreached) {
  Bench t(333);
  LeftOver left(t, TxnState::pending, live);
  auto registers = std::make_unique<Registers>(t.on(0));
  std::optional<Outcome> out;
  std::optional<std::string> resolved;
  registers->transact({a, b}, all_appended, 10000ms, t.executor(), [&](Outcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  bool waited = false;
  t.world.after(500, [&] { waited = true; });
  t.world.run_until([&] { return waited || out.has_value(); }, 8'000'000);
  ASSERT_FALSE(out) << "it did not wait";
  registers.reset();
  auto aborted = left.record;
  aborted.state = TxnState::aborted;
  t.put(home, record_name(left.id), encode_record(aborted));
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_NE(out->why.find("the facade that began it was destroyed"), std::string::npos) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::unreached);
}

// An older live transaction holds its names for as long as it may wait.
TEST(RegistersTxnEnded, ANameAnotherHoldsUntilTheDeadlineSaysUnreached) {
  Bench t(333);
  LeftOver left(t, TxnState::pending, live);
  auto registers = t.on(0);
  const auto [out, resolved] = t.transact(registers, {a, b});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.declined);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("another transaction"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::unreached);
}

// Its function ran and every lock is laid, and from then on its node reaches no other acceptor: the commit may or may
// not have been taken. The kind says so, and never that nothing was written.
TEST(RegistersTxnEnded, ACommitThatReachesNoMajoritySaysUnknown) {
  Bench t(315);
  auto registers = t.on(0);
  std::optional<Outcome> out;
  registers.transact(
      {a, b},
      [&](std::span<const std::optional<Bytes>> current) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        return all_appended(current);
      },
      10000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_TRUE(out->unknown) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::unknown);
}

// Who said what (Outcome::accepted, refused and silent, 0.16.0): a transaction's are those of the round that decided
// its record, as a change's are its own round's. Before, a committed transaction answered all three empty.

// The three lists as one, in order: equal to a set's nodes in order, each node is in exactly one of them.
std::vector<identity::NodeId> all_said(const Outcome& out) {
  auto all = out.accepted;
  all.insert(all.end(), out.refused.begin(), out.refused.end());
  all.insert(all.end(), out.silent.begin(), out.silent.end());
  std::sort(all.begin(), all.end());
  return all;
}

std::vector<identity::NodeId> in_order(std::vector<identity::NodeId> nodes) {
  std::sort(nodes.begin(), nodes.end());
  return nodes;
}

bool among(const std::vector<identity::NodeId>& nodes, const identity::NodeId& node) { return std::find(nodes.begin(), nodes.end(), node) != nodes.end(); }

TEST(RegistersTxnEvidence, ACommittedOneNamesAMajorityThatTookItAndEveryReplicaOnce) {
  Bench t(315);
  auto registers = t.on(0);
  const auto out = t.ran([&](auto done) { registers.transact({a, b}, all_appended, 5000ms, t.executor(), done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_GE(out.accepted.size(), t.cluster.genesis().majority());
  EXPECT_EQ(all_said(out), in_order(t.cluster.genesis().nodes));
}

// The commit that may or may not have been taken names the acceptors its last round never heard from: what a caller
// that settles it has to go on.
TEST(RegistersTxnEvidence, AnUnknownCommitNamesThoseItNeverReached) {
  Bench t(315);
  auto registers = t.on(0);
  std::optional<Outcome> out;
  registers.transact(
      {a, b},
      [&](std::span<const std::optional<Bytes>> current) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        return all_appended(current);
      },
      10000ms, t.executor(), [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  ASSERT_TRUE(out->unknown) << out->why;
  for (const size_t unheard : {1, 2}) {
    EXPECT_TRUE(among(out->silent, t.cluster.id(unheard)));
    EXPECT_FALSE(among(out->accepted, t.cluster.id(unheard)));
  }
}

// One the facade refused itself, and one that declined, name nobody: no round decided a record.
TEST(RegistersTxnEvidence, OneThatWasRefusedOrDeclinedNamesNobody) {
  Bench t(314);
  t.put(0, a, bytes("1"));
  auto registers = t.on(0);
  const auto twice = t.transact(registers, {a, b, a}, all_appended).first;
  ASSERT_FALSE(twice.committed);
  EXPECT_TRUE(all_said(twice).empty());
  const auto declined = t.transact(registers, {a, b}, [](std::span<const std::optional<Bytes>>) {
                           Changed made;
                           made.decline = true;
                           return made;
                         }).first;
  ASSERT_TRUE(declined.declined);
  EXPECT_TRUE(all_said(declined).empty());
}

}  // namespace
}  // namespace dannan::agree
