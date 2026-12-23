//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// What a resolved transaction leaves behind (TODO/2026-11-29-atomic-commit.md): the names of cleared records are
// forgotten in bounded batches, and what a dead owner or a failed batch left is found by a sweep.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <set>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

// More steps than anything here takes to end by itself, a batch's own deadline included.
constexpr uint64_t settle_steps = 200'000;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

TxnId id_at(uint64_t stamp) { return TxnId::of(stamp, node(7), node(7)); }

struct Swept {
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;

  explicit Swept(uint64_t seed, size_t nodes = 3) : world(seed), cluster(world, nodes, NetworkFaults{}) {}
  Swept(uint64_t seed, size_t batch, size_t most) : Swept(seed) {
    cluster.tuning_for = [batch, most](size_t) {
      Agreement::Tuning tuning;
      tuning.txn_cleared_batch = batch;
      tuning.txn_cleared_max = most;
      return tuning;
    };
    for (size_t i = 0; i < cluster.size(); ++i) cluster.restart(i);
  }

  void settle() {
    world.run_until([] { return false; }, settle_steps);
  }
  Outcome set(Slot slot, const Name& name, std::optional<Bytes> value) {
    std::optional<Outcome> out;
    cluster.agreement(0).change(
        Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  // Read by node `at` of `on`, the genesis set unless given.
  std::optional<Bytes> get(Slot slot, const Name& name, size_t at = 1, std::optional<ReplicaSet> on = std::nullopt) {
    const auto where = on.value_or(cluster.genesis());
    std::optional<Outcome> out;
    cluster.agreement(at).read(Cluster::space, slot, {name}, where.nodes, where.version, {}, 5000ms, world.io.get_executor(),
                               [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out && out->committed ? out->values.at(0) : std::nullopt;
  }
  // One name of `slot` written in a transaction of node 0's, whose record is in that slot too.
  TxnId transact(Slot slot) {
    std::optional<TxnOutcome> out;
    std::optional<std::string> resolved;
    cluster.agreement(0).transact(
        Cluster::space, {TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, {bytes("a")}}}, {[this] { return ++clock; }, 60'000},
        [](const auto&) { return TxnChanged{{{bytes("new")}}, {}, false}; }, 10000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); },
        [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    EXPECT_EQ(resolved, "");
    return out ? out->id : TxnId{};
  }
  // A record as its owner left it, in slot 2 unless given, and its name.
  Name leave(const TxnId& id, TxnState state, uint64_t expiry = 100, std::vector<Slot> slots = {0, 1}, Slot at = 2) {
    TxnRecord record;
    record.state = state;
    record.expiry_stamp = expiry;
    if (state == TxnState::committed) {
      record.commit_stamp = 50;
      record.slots = std::move(slots);
      for (const auto slot : record.slots) {
        // Slot 3's part is a hosted system's own, which names no register.
        record.names.push_back(slot == 3 ? std::vector<Name>{} : std::vector<Name>{bytes("a")});
        record.values.push_back(slot == 3 ? std::vector<std::optional<Bytes>>{} : std::vector<std::optional<Bytes>>{bytes("new")});
      }
    }
    set(at, record_name(id), encode_record(record));
    return record_name(id);
  }
  void lock(Slot slot, const TxnId& id) { set(slot, bytes("a"), encode_intent(Intent{id, 2, bytes("old")})); }

  // The names under the reserved prefix that node `at` keeps any state of, cleared ones included.
  size_t states(size_t at, std::optional<Slot> only = std::nullopt) {
    size_t held = 0;
    cluster.store(at).each_name(
        [&](Slot slot, const std::string& name, const AcceptorState&) { held += (!only || slot == *only) && is_reserved(Bytes(name.begin(), name.end())); });
    return held;
  }

  std::optional<Agreement::Swept> sweep(size_t at, uint64_t now, Agreement::Resolver resolver = {}, std::chrono::milliseconds deadline = 10000ms,
                                        Agreement::Serving serving = {}) {
    std::optional<Agreement::Swept> out;
    cluster.agreement(at).txn_sweep(
        Cluster::space, std::move(serving), now, deadline, world.io.get_executor(), [&](Agreement::Swept swept) { out = std::move(swept); },
        std::move(resolver));
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out) << "the sweep was never told";
    return out;
  }
};

// A node that lost its state needs the records to vote on them; its hosted system is handed its own names only.
TEST(RecordsLeft, AreCaughtUpByRecoveryAndNotHandedOver) {
  Swept t(135);
  t.set(2, bytes("mine"), bytes("1"));
  t.leave(id_at(10), TxnState::committed);
  t.set(2, t.leave(id_at(11), TxnState::pending), std::nullopt);
  ASSERT_EQ(t.states(2), 2u);
  t.cluster.crash(2);
  t.cluster.restart(2, true, false);
  ASSERT_EQ(t.states(2), 0u);
  std::vector<Name> handed;
  std::optional<Outcome> out;
  t.cluster.agreement(2).recover(
      Cluster::space, 60000ms, t.world.io.get_executor(), [&](Slot, const Name& name, const std::optional<Bytes>&, const Bytes&) { handed.push_back(name); },
      [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 20'000'000);
  ASSERT_TRUE(out && out->committed) << (out ? out->why : "no answer");
  EXPECT_EQ(handed, std::vector<Name>{bytes("mine")});
  EXPECT_EQ(t.states(2), 2u);
}

// Notices never tell of a record, so one that stands is no difference, and a repair made for another reason does
// not tell of it either.
TEST(RecordsLeft, AreNoDifferenceToAntiEntropyAndNotToldByARepair) {
  Swept t(136);
  t.set(2, bytes("mine"), bytes("1"));
  t.leave(id_at(10), TxnState::committed);
  std::vector<Notice> told;
  t.cluster.options_for = [&](size_t i) {
    ServeOptions options;
    if (i != 1) return options;
    options.on_committed = [&](Notice notice) { told.push_back(std::move(notice)); };
    options.executor = t.world.io.get_executor();
    options.anti_entropy = 1000ms;
    return options;
  };
  for (size_t i = 0; i < t.cluster.size(); ++i) {
    t.cluster.crash(i);
    t.cluster.restart(i);
  }
  const auto run_for = [&](uint64_t ms) {
    const auto until = t.world.now_ms() + ms;
    t.world.run_until([&] { return t.world.now_ms() >= until; }, 20'000'000);
  };
  // A start knows nothing of any slot, so each is repaired once.
  run_for(5000);
  ASSERT_EQ(told.size(), 1u);
  EXPECT_EQ(told[0].name, bytes("mine"));
  EXPECT_TRUE(told[0].repair);
  const auto before = *t.cluster.agreement(1).anti_entropy(Cluster::space);
  EXPECT_EQ(before.names_repaired, 1u);
  t.leave(id_at(11), TxnState::committed);
  run_for(10000);
  const auto after = *t.cluster.agreement(1).anti_entropy(Cluster::space);
  EXPECT_GT(after.rounds, before.rounds);
  EXPECT_EQ(after.mismatches, before.mismatches);
  EXPECT_EQ(after.repairs, before.repairs);
  EXPECT_EQ(told.size(), 1u);
}

// Every transaction clears its record, and a cleared record is a name without a value on every replica.
TEST(ClearedRecords, AreForgottenABatchAtATime) {
  Swept t(116, 4, 100);
  for (int i = 0; i < 3; ++i) t.transact(0);
  t.settle();
  for (size_t at = 0; at < 3; ++at) EXPECT_EQ(t.states(at), 3u);
  for (int i = 0; i < 6; ++i) t.transact(0);
  t.settle();
  for (size_t at = 0; at < 3; ++at) EXPECT_EQ(t.states(at), 1u);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new"));
}

// Few in each of many slots would still be many: past the space's bound the slot with the most is forgotten.
TEST(ClearedRecords, AreBoundedOverEverySlot) {
  Swept t(117, 100, 4);
  for (int i = 0; i < 3; ++i) t.transact(0);
  t.transact(1);
  t.settle();
  EXPECT_EQ(t.states(1), 4u);
  t.transact(1);
  t.settle();
  EXPECT_EQ(t.states(1, 0), 0u);
  EXPECT_EQ(t.states(1, 1), 2u);
}

// Deleting a record that holds a value would undo a commit not yet resolved everywhere.
TEST(ClearedRecords, ABatchWithOneThatHoldsAValueForgetsNone) {
  Swept t(118, 2, 100);
  const auto first = record_name(t.transact(0));
  t.set(0, first, bytes("a value"));
  t.transact(0);
  t.settle();
  EXPECT_EQ(t.get(0, first), bytes("a value"));
  EXPECT_EQ(t.states(1), 2u);
}

// A forget needs every replica. A batch made while one is away is left to the sweep.
TEST(ClearedRecords, WhatABatchCouldNotForgetTheSweepDoes) {
  Swept t(119, 2, 100);
  t.cluster.block(0, 2);
  t.transact(0);
  t.transact(0);
  t.settle();
  EXPECT_EQ(t.states(1), 2u);
  t.cluster.unblock_all();
  const auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole) << out->why;
  EXPECT_EQ(out->forgotten, 2u);
  EXPECT_EQ(out->left, 0u) << out->why;
  for (size_t at = 0; at < 3; ++at) EXPECT_EQ(t.states(at), 0u);
}

TEST(ClearedRecords, ABatchOfNoneLeavesAllToTheSweep) {
  Swept t(120, 0, 1);
  for (int i = 0; i < 3; ++i) t.transact(0);
  t.settle();
  EXPECT_EQ(t.states(1), 3u);
  const auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->forgotten, 3u) << out->why;
  EXPECT_EQ(t.states(1), 0u);
}

// A strict read of a record that is gone leaves its name too.
TEST(ClearedRecords, ARecordReadAsGoneIsForgottenToo) {
  Swept t(121, 1, 100);
  const Intent orphan{id_at(10), 2, std::nullopt};
  const auto replicas = t.cluster.genesis().nodes;
  size_t told = 0;
  const auto gone = [&](std::optional<TxnState> state, const TxnRecord&, const Outcome&) {
    EXPECT_EQ(state, TxnState::gone);
    ++told;
  };
  auto& agreement = t.cluster.agreement(1);
  const auto done = [&](size_t calls) {
    t.world.run_until([&] { return told == calls; }, 4'000'000);
    EXPECT_EQ(told, calls);
    t.settle();
    EXPECT_EQ(t.states(0), 0u);
  };
  agreement.txn_state(Cluster::space, orphan, replicas, 0, 5000ms, t.world.io.get_executor(), gone);
  done(1);
  agreement.txn_abort(Cluster::space, orphan, replicas, 0, ~0ull, 5000ms, t.world.io.get_executor(), gone);
  done(2);
  agreement.txn_revoke(Cluster::space, orphan, replicas, 0, 5000ms, t.world.io.get_executor(), gone);
  done(3);
  t.lock(0, orphan.id);
  agreement.txn_finish(Cluster::space, orphan, TxnPart{0, replicas, 0, {bytes("a")}}, {}, 0, 5000ms, t.world.io.get_executor(), gone);
  done(4);
}

// A record of each kind that an owner can leave behind.
TEST(Sweep, FinishesWhatIsDecidedOrExpiredAndLeavesWhatIsLive) {
  Swept t(122);
  const auto committed = t.leave(id_at(10), TxnState::committed);
  t.lock(0, id_at(10));
  // Its other part was resolved, and written since.
  t.set(1, bytes("a"), bytes("later"));
  const auto aborted = t.leave(id_at(11), TxnState::aborted);
  const auto expired = t.leave(id_at(12), TxnState::pending, 100);
  const auto live = t.leave(id_at(13), TxnState::pending, 1000);
  const auto out = t.sweep(1, 101);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole);
  EXPECT_EQ(out->finished, 3u);
  EXPECT_EQ(out->live, 1u);
  EXPECT_EQ(out->forgotten, 3u);
  EXPECT_EQ(out->left, 0u);
  EXPECT_EQ(out->why, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new"));
  EXPECT_EQ(t.get(1, bytes("a")), bytes("later"));
  for (size_t at = 0; at < 3; ++at) {
    EXPECT_EQ(t.states(at), 1u);
    for (const auto& name : {committed, aborted, expired}) EXPECT_FALSE(t.cluster.store(at).state(2, name));
  }
  EXPECT_TRUE(t.get(2, live));
}

// Without a stamp nothing is past its expiry.
TEST(Sweep, WithoutAStampAbortsNothing) {
  Swept t(123);
  const auto pending = t.leave(id_at(10), TxnState::pending, 100);
  const auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->live, 1u);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_TRUE(t.get(2, pending));
}

// The record cannot say where a hosted system's intents are: only its resolver can finish such a part.
TEST(Sweep, AHostedPartNeedsItsResolver) {
  Swept t(124);
  const auto name = t.leave(id_at(10), TxnState::committed, 100, {0, 3});
  t.lock(0, id_at(10));
  auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_EQ(out->left, 1u);
  EXPECT_NE(out->why.find("slot 3"), std::string::npos) << out->why;
  EXPECT_TRUE(t.get(2, name));
  size_t asked = 0;
  out = t.sweep(1, 0, [&](Slot slot, const TxnId& id, TxnState state, uint64_t stamp, const std::function<void(std::string)>& done) {
    ++asked;
    EXPECT_EQ(slot, 3u);
    EXPECT_EQ(id, id_at(10));
    EXPECT_EQ(state, TxnState::committed);
    EXPECT_EQ(stamp, 50u);
    done({});
  });
  ASSERT_TRUE(out);
  EXPECT_EQ(asked, 1u);
  EXPECT_EQ(out->finished, 1u) << out->why;
  EXPECT_FALSE(t.get(2, name));
}

// A later build's record, or a name under the prefix that is no record's: told, and never touched. The rest
// is still finished.
TEST(Sweep, WhatThisBuildCannotReadIsLeftAndTold) {
  Swept t(125);
  const auto unreadable = record_name(id_at(10));
  t.set(2, unreadable, bytes("a later build's"));
  Name other(reserved_prefix().begin(), reserved_prefix().end());
  other.push_back('x');
  t.set(2, other, bytes("not a record"));
  t.leave(id_at(11), TxnState::aborted);
  const auto out = t.sweep(1, ~0ull);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole);
  EXPECT_EQ(out->left, 2u);
  EXPECT_NE(out->why, "");
  EXPECT_EQ(out->finished, 1u);
  EXPECT_EQ(t.get(2, unreadable), bytes("a later build's"));
  EXPECT_EQ(t.get(2, other), bytes("not a record"));
}

// An owner may be laying a record at this moment: its promise is all there is of it yet.
TEST(Sweep, ANameOnlyPromisedIsLeftAlone) {
  Swept t(126);
  t.set(2, bytes("a"), bytes("1"));
  const auto name = record_name(id_at(10));
  for (size_t at = 0; at < 3; ++at) {
    auto& store = t.cluster.store(at);
    Held held;
    held.slot = store.slot(2).value_or(SlotState{});
    held.floor = store.floor();
    held.names = {name};
    held.states.resize(1);
    held.states[0].promised = Ballot{1'000, t.cluster.id(0)};
    bool kept = false;
    store.keep(2, held, [&](AcceptorStore::Kept k) { kept = k.kept; });
    ASSERT_TRUE(kept);
  }
  const auto out = t.sweep(1, ~0ull);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->forgotten, 0u);
  EXPECT_EQ(out->left, 0u) << out->why;
  for (size_t at = 0; at < 3; ++at) EXPECT_TRUE(t.cluster.store(at).state(2, name));
}

// A node the slot has left sweeps nothing of it. One that serves it needs no telling where it went.
TEST(Sweep, ASlotIsSweptByTheNodesThatServeIt) {
  Swept t(127, 5);
  const auto name = t.leave(id_at(10), TxnState::aborted);
  const auto to = ReplicaSet::of(t.cluster.ids({0, 2, 3}), Cluster::genesis_version + 1);
  std::optional<Outcome> moved;
  t.cluster.agreement(0).transfer(Cluster::space, 2, t.cluster.genesis().nodes, Cluster::genesis_version, to.nodes, to.version, 5000ms,
                                  t.world.io.get_executor(), [&](Outcome o) { moved = std::move(o); });
  t.world.run_until([&] { return moved.has_value(); }, 4'000'000);
  ASSERT_TRUE(moved && moved->committed);
  t.settle();
  auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_EQ(out->left, 0u) << out->why;
  EXPECT_TRUE(t.get(2, name, 2, to));
  out = t.sweep(2, 0);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->finished, 1u) << out->why;
  EXPECT_FALSE(t.get(2, name, 2, to));
}

// A move this node has not seen end leaves who serves the slot to the caller to say: where that is others, what
// this node still holds is theirs to sweep.
TEST(Sweep, ASlotTheCallerSaysIsServedElsewhereIsLeftAlone) {
  Swept t(134);
  const auto name = t.leave(id_at(10), TxnState::aborted);
  const auto others = ReplicaSet::of(t.cluster.ids({0, 2}), Cluster::genesis_version + 1);
  auto& store = t.cluster.store(1);
  Held held;
  held.slot.served = others;
  held.slot.pending_from = t.cluster.genesis();
  held.floor = store.floor();
  bool kept = false;
  store.keep(2, held, [&](AcceptorStore::Kept k) { kept = k.kept; });
  ASSERT_TRUE(kept);
  std::set<Slot> asked;
  const auto out = t.sweep(1, 0, {}, 10000ms, [&](Slot slot) {
    asked.insert(slot);
    return others;
  });
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole) << out->why;
  EXPECT_EQ(out->finished, 0u);
  EXPECT_EQ(out->forgotten, 0u);
  EXPECT_EQ(out->left, 0u) << out->why;
  EXPECT_TRUE(asked.contains(2));
  for (size_t at = 0; at < 3; ++at) EXPECT_TRUE(t.cluster.store(at).state(2, name));
}

// The caller is asked where a slot is served when the store cannot say.
TEST(Sweep, TheCallersSetsAreUsed) {
  Swept t(128);
  t.leave(id_at(10), TxnState::committed);
  std::set<Slot> asked;
  const auto out = t.sweep(1, 0, {}, 10000ms, [&](Slot slot) {
    asked.insert(slot);
    return slot == 1 ? t.cluster.genesis() : ReplicaSet{};
  });
  ASSERT_TRUE(out);
  EXPECT_EQ(out->finished, 1u) << out->why;
  EXPECT_TRUE(asked.contains(0));
  EXPECT_TRUE(asked.contains(1));
}

TEST(Sweep, PastItsDeadlineSaysWhereItStopped) {
  Swept t(129);
  const auto name = t.leave(id_at(10), TxnState::aborted);
  for (const size_t to : {0, 2}) t.cluster.block(1, to);
  const auto out = t.sweep(1, 0, {}, 500ms);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->whole);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_NE(out->why.find("slot 2"), std::string::npos) << out->why;
  t.cluster.unblock_all();
  EXPECT_TRUE(t.get(2, name, 2));
}

// A forget needs every replica of its slot and a finish a majority of it. With one replica away, every slot's
// records are still finished, and only the forgetting is left (found by a hosted system, 2026-12-23: the forget of
// the first slot took all the sweep's time, and the next slot's record was finished by no sweep).
TEST(Sweep, AReplicaAwayLeavesTheForgettingAndNoLaterSlotsRecord) {
  Swept t(137);
  const auto first = t.leave(id_at(10), TxnState::aborted, 100, {0, 1}, 1);
  const auto second = t.leave(id_at(11), TxnState::aborted);
  t.settle();
  for (const size_t from : {1, 2}) t.cluster.block(from, 0);
  const auto out = t.sweep(1, 0, {}, 5000ms);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->finished, 2u) << out->why;
  EXPECT_EQ(out->forgotten, 0u);
  EXPECT_EQ(out->left, 2u) << out->why;
  EXPECT_FALSE(out->whole);
  EXPECT_NE(out->why.find("forgetting cleared names at slot 1"), std::string::npos) << out->why;
  t.cluster.unblock_all();
  EXPECT_FALSE(t.get(1, first));
  EXPECT_FALSE(t.get(2, second));
  // Its replicas back, the next sweep forgets both names.
  const auto again = t.sweep(1, 0);
  ASSERT_TRUE(again);
  EXPECT_TRUE(again->whole) << again->why;
  EXPECT_EQ(again->finished, 0u);
  EXPECT_EQ(again->forgotten, 2u) << again->why;
  EXPECT_EQ(again->left, 0u) << again->why;
  for (size_t at = 0; at < 3; ++at) EXPECT_EQ(t.states(at), 0u);
}

// A forget has a step's time (AgreementTuning::resolve_wait), not all the sweep has left: a slot with a replica away
// costs the other slots that and no more, so a sweep given long enough still goes through every slot.
TEST(Sweep, AForgetHasAStepsTimeAndNotAllTheSweepHasLeft) {
  Swept t(138);
  t.cluster.tuning_for = [](size_t) {
    Agreement::Tuning tuning;
    tuning.resolve_wait = 1000ms;
    return tuning;
  };
  for (size_t i = 0; i < t.cluster.size(); ++i) t.cluster.restart(i);
  t.leave(id_at(10), TxnState::aborted, 100, {0, 1}, 1);
  t.leave(id_at(11), TxnState::aborted);
  t.settle();
  for (const size_t from : {1, 2}) t.cluster.block(from, 0);
  const auto began = t.world.now_ms();
  const auto out = t.sweep(1, 0, {}, 600'000ms);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->whole) << out->why;
  EXPECT_EQ(out->finished, 2u) << out->why;
  EXPECT_EQ(out->forgotten, 0u);
  EXPECT_EQ(out->left, 2u) << out->why;
  EXPECT_NE(out->why.find("slot 1: cleared records' names were not forgotten"), std::string::npos) << out->why;
  // Two forgets of a step each, and the rounds before them: nowhere near the sweep's own ten minutes.
  EXPECT_LT(t.world.now_ms() - began, 10'000u);
}

// What a sweep found and had not dealt with when it stopped is left too: the names waiting to be forgotten, and
// the record it was finishing.
TEST(Sweep, WhatItHadFoundWhenItStoppedIsCountedAsLeft) {
  Swept t(139, 0, 100);
  t.transact(1);
  t.leave(id_at(11), TxnState::aborted);
  t.settle();
  ASSERT_EQ(t.states(1, 1), 1u);
  for (const size_t to : {0, 2}) t.cluster.block(1, to);
  const auto out = t.sweep(1, 0, {}, 500ms);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->whole);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_EQ(out->forgotten, 0u);
  EXPECT_EQ(out->left, 2u) << out->why;
  EXPECT_NE(out->why.find("at slot 2"), std::string::npos) << out->why;
  EXPECT_EQ(out->why.find("forgetting"), std::string::npos) << out->why;
}

// A store that lost its state may not hold every record: a sweep of it would say it found none.
TEST(Sweep, AStoreStillCatchingUpIsNotSwept) {
  Swept t(133);
  const auto name = t.leave(id_at(10), TxnState::aborted);
  t.cluster.store(1).set_ready(false);
  const auto out = t.sweep(1, 0);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->whole);
  EXPECT_EQ(out->finished, 0u);
  EXPECT_NE(out->why.find("catching up"), std::string::npos) << out->why;
  t.cluster.store(1).set_ready(true);
  EXPECT_TRUE(t.get(2, name));
}

TEST(Sweep, EndsToldWhenItsAgreementGoes) {
  Swept t(130);
  t.leave(id_at(10), TxnState::committed);
  // Held by node 1 too, not by a majority without it: the sweep then has a record to finish as its node stops.
  t.settle();
  ASSERT_EQ(t.states(1), 1u);
  std::optional<Agreement::Swept> out;
  t.cluster.agreement(1).txn_sweep(Cluster::space, {}, 0, 10000ms, t.world.io.get_executor(), [&](Agreement::Swept swept) { out = std::move(swept); });
  t.world.run_until([] { return false; }, 5);
  ASSERT_FALSE(out);
  t.cluster.crash(1);
  t.world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->whole);
  EXPECT_NE(out->why, "");
}

TEST(Sweep, OnlyItsAnswerNeedsTheCallersExecutor) {
  Swept t(131);
  const auto name = t.leave(id_at(10), TxnState::aborted);
  boost::asio::io_context callers;
  std::optional<Agreement::Swept> out;
  t.cluster.agreement(1).txn_sweep(Cluster::space, {}, 0, 10000ms, callers.get_executor(), [&](Agreement::Swept swept) { out = std::move(swept); });
  t.settle();
  EXPECT_FALSE(t.get(2, name));
  EXPECT_FALSE(out);
  callers.run();
  ASSERT_TRUE(out);
  EXPECT_EQ(out->finished, 1u) << out->why;
}

TEST(Sweep, ASpaceNotServedHereIsRefused) {
  Swept t(132);
  EXPECT_THROW(t.cluster.agreement(1).txn_sweep("another", {}, 0, 1000ms, t.world.io.get_executor(), [](const Agreement::Swept&) {}), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::agree
