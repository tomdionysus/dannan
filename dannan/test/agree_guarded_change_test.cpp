//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The guarded change through Agreement (TODO/2026-12-13-0.16.0-design.md section 5): the gate on the
// guards advert, a failed guard's values read strictly, and an intent on a guard's name finished before
// the guards are judged. The protocol's own rules are agree_caspaxos_test.cpp's.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <map>
#include <set>

#include "dannan/agree/agreement.h"
#include "dannan/agree/registers.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

constexpr Slot slot = 0;
constexpr Slot record_slot = 2;

struct Guarding {
  World world{11};
  Cluster cluster{world, 3, NetworkFaults{}};

  Outcome set(Slot at, const Name& name, std::optional<Bytes> value) {
    std::optional<Outcome> out;
    cluster.agreement(0).change(
        Cluster::space, at, {name}, cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  Outcome get(const Name& name) {
    std::optional<Outcome> out;
    cluster.agreement(1).read(Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                              [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  // `name` of slot 0 written, cleared and forgotten by every replica: what the last left of it is gone.
  void written_and_forgotten(const Name& name) {
    set(slot, name, bytes("was"));
    set(slot, name, std::nullopt);
    std::optional<Outcome> out;
    cluster.agreement(0).forget(Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version, 5000ms, world.io.get_executor(),
                                [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    ASSERT_TRUE(out && out->forgotten) << (out ? out->why : "no answer");
  }
  // `k` set to `value` by node 0, guarded by `guards`.
  Outcome guarded(std::vector<Guard> guards, std::string_view value = "v", std::chrono::milliseconds deadline = 5000ms) {
    std::optional<Outcome> out;
    cluster.agreement(0).change(
        Cluster::space, slot, {bytes("k")}, std::move(guards), cluster.genesis().nodes, Cluster::genesis_version,
        [next = bytes(value)](std::span<const std::optional<Bytes>>) { return Changed{{next}, {}, {}, false}; }, {}, deadline, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : Outcome{};
  }
  // Node 0's transaction writing `k` in slot 0 and `m` in slot 1, the first part guarded by `guards`.
  uint64_t clock = 1000;
  std::optional<std::string> resolved;
  TxnOutcome transact(std::vector<Guard> guards, std::chrono::milliseconds deadline = 10000ms) {
    std::optional<TxnOutcome> out;
    resolved.reset();
    TxnPart first{slot, cluster.genesis().nodes, Cluster::genesis_version, {bytes("k")}};
    first.guards = std::move(guards);
    cluster.agreement(0).transact(
        Cluster::space, {first, TxnPart{1, cluster.genesis().nodes, Cluster::genesis_version, {bytes("m")}}}, {[this] { return ++clock; }, 60'000},
        [](const auto&) { return TxnChanged{{{bytes("tk")}, {bytes("tm")}}, bytes("r"), false}; }, deadline, world.io.get_executor(),
        [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : TxnOutcome{};
  }
  // A transaction of node `at` that writes `name` of slot 0 alone, knowing no stamp it must follow.
  TxnOutcome written_by(size_t at, const Name& name) {
    std::optional<TxnOutcome> out;
    resolved.reset();
    cluster.agreement(at).transact(
        Cluster::space, {TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, {name}}}, {[this] { return ++clock; }, 60'000},
        [](const auto&) { return TxnChanged{{{bytes("later")}}, {}, false}; }, 10000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); },
        [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : TxnOutcome{};
  }
  Outcome get_at(Slot at, const Name& name) {
    std::optional<Outcome> out;
    cluster.agreement(1).read(Cluster::space, at, {name}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                              [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  // An intent of a transaction whose record, in record_slot, is in `state`, laid on `name` over `kept`; a
  // pending one expires at `expiry`, and a committed one was committed at `commit_stamp`; gone: no record is
  // laid. `base`: the changed_at it says it was laid over.
  void intend(const Name& name, std::optional<Bytes> kept, TxnState state, std::optional<Bytes> committed_value = std::nullopt, uint64_t expiry = UINT64_MAX,
              uint64_t commit_stamp = 50, std::optional<Ballot> base = std::nullopt) {
    const auto id = TxnId::of(100, node(7), node(7));
    TxnRecord record;
    record.state = state;
    record.expiry_stamp = state == TxnState::pending ? expiry : 100;
    if (state == TxnState::committed) {
      record.commit_stamp = commit_stamp;
      record.slots = {slot};
      record.names = {{name}};
      record.values = {{committed_value}};
    }
    if (state != TxnState::gone) set(record_slot, record_name(id), encode_record(record));
    set(slot, name, encode_intent(Intent{id, record_slot, std::move(kept), base}));
  }
};

TEST(GuardedChange, CommitsWhileTheGuardIsUnchangedAndWritesNothingToIt) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  const auto out = g.guarded({Guard{bytes("g"), written.changed_at.at(0)}});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.guard_failed);
  EXPECT_FALSE(out.fast);
  const auto read = g.get(bytes("g"));
  EXPECT_EQ(read.values.at(0), bytes("one"));
  EXPECT_EQ(read.changed_at.at(0), written.changed_at.at(0));
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("v"));
}

TEST(GuardedChange, AStaleGuardFailsWithEveryGuardsValueReadStrictly) {
  Guarding g;
  const auto first = g.set(slot, bytes("g"), bytes("one"));
  const auto second = g.set(slot, bytes("g"), bytes("two"));
  const auto other = g.set(slot, bytes("h"), bytes("h1"));
  const auto out = g.guarded({Guard{bytes("h"), other.changed_at.at(0)}, Guard{bytes("g"), first.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed);
  EXPECT_FALSE(out.guard_held);
  EXPECT_FALSE(out.unknown);
  ASSERT_EQ(out.guard_values.size(), 2u);
  EXPECT_EQ(out.guard_values[0], bytes("h1"));
  EXPECT_EQ(out.guard_values[1], bytes("two"));
  ASSERT_EQ(out.guard_changed_at.size(), 2u);
  EXPECT_EQ(out.guard_changed_at[0], other.changed_at.at(0));
  EXPECT_EQ(out.guard_changed_at[1], second.changed_at.at(0));
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

TEST(GuardedChange, APhantomGuardFailsOnceTheNameIsWritten) {
  Guarding g;
  ASSERT_TRUE(g.guarded({Guard{bytes("g"), Ballot{}}}).committed);
  g.set(slot, bytes("g"), bytes("one"));
  const auto out = g.guarded({Guard{bytes("g"), Ballot{}}}, "w");
  EXPECT_TRUE(out.guard_failed);
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("v"));
}

TEST(GuardedChange, RefusedBeforeAnyPrepareUnlessEveryNodeOfTheSetChecksGuards) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.cluster.withdraw_advert(2, Agreement::guards_advert(Cluster::space));
  g.cluster.recording = true;
  const auto out = g.guarded({Guard{bytes("g"), written.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_failed);
  EXPECT_NE(out.why.find("checks guards"), std::string::npos) << out.why;
  EXPECT_EQ(out.attempts, 0u);
  EXPECT_TRUE(g.cluster.crossed.empty());
  g.cluster.recording = false;
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// The advert is looked at again before the accept: a replica that stopped publishing it after its promise is
// sent no guarded accept, and nothing is written.
TEST(GuardedChange, NoAcceptIsSentOnceAReplicaStopsPublishingAfterThePrepare) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.cluster.altered = [&](size_t, net::MessageType type, net::Bytes answer) {
    if (type == net::message::agree_prepare) g.cluster.withdraw_advert(2, Agreement::guards_advert(Cluster::space));
    return answer;
  };
  g.cluster.recording = true;
  const auto out = g.guarded({Guard{bytes("g"), written.changed_at.at(0)}});
  g.cluster.recording = false;
  g.cluster.altered = nullptr;
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("no longer publishes"), std::string::npos) << out.why;
  bool prepared = false;
  for (const auto& crossed : g.cluster.crossed) {
    EXPECT_NE(crossed.type, net::message::agree_accept);
    prepared = prepared || crossed.type == net::message::agree_prepare;
  }
  EXPECT_TRUE(prepared);
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

TEST(GuardedChange, NoGuardsIsAPlainChange) {
  Guarding g;
  EXPECT_TRUE(g.guarded({}).committed);
  g.cluster.withdraw_advert(2, Agreement::guards_advert(Cluster::space));
  EXPECT_TRUE(g.guarded({}, "w").committed);
}

TEST(GuardedChange, AGuardNamingTheChangesNameOrAnotherGuardsIsRefused) {
  Guarding g;
  EXPECT_THROW(g.guarded({Guard{bytes("k"), Ballot{}}}), std::invalid_argument);
  EXPECT_THROW(g.guarded({Guard{bytes("g"), Ballot{}}, Guard{bytes("g"), Ballot{}}}), std::invalid_argument);
}

// An intent on a guard's name was laid after the caller read it: once its transaction is finished, the
// guard has failed, and the outcome carries the finished value, never the intent.
TEST(GuardedChange, AnIntentOfACommittedTransactionIsFinishedAndTheGuardFailsOnItsNewValue) {
  Guarding g;
  const auto read = g.set(slot, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::committed, bytes("new"));
  const auto out = g.guarded({Guard{bytes("g"), read.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_held);
  EXPECT_TRUE(out.guard_failed) << out.why;
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("new"));
}

// An abort puts the kept value back under a new changed_at: the guard read before fails though the value
// is as it was (the design note's revisions, kept to avoid an ABA on a fencing token).
TEST(GuardedChange, AnAbortedIntentRestoresTheValueUnderANewChangedAtSoTheGuardFails) {
  Guarding g;
  const auto read = g.set(slot, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::aborted);
  const auto out = g.guarded({Guard{bytes("g"), read.changed_at.at(0)}});
  EXPECT_TRUE(out.guard_failed) << out.why;
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("one"));
  ASSERT_EQ(out.guard_changed_at.size(), 1u);
  EXPECT_NE(out.guard_changed_at[0], read.changed_at.at(0));
}

// A name a live transaction is writing is not unchanged: the guard fails at once, told as held, in the one
// attempt that found it, never waited out to the deadline (waiting could go round in a circle).
TEST(GuardedChange, ALiveIntentFailsTheGuardAtOnceToldAsHeld) {
  Guarding g;
  const auto read = g.set(slot, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::pending);
  const auto out = g.guarded({Guard{bytes("g"), read.changed_at.at(0)}}, "v", 2000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_held) << out.why;
  EXPECT_FALSE(out.guard_failed);
  EXPECT_EQ(out.attempts, 1u);
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// Laid over the guarded version by a transaction since aborted: the name was never altered, so the guard holds.
TEST(GuardedChange, AnAbortedIntentLaidOverTheGuardedVersionFailsNoGuard) {
  Guarding g;
  const auto read = g.set(slot, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::aborted, std::nullopt, UINT64_MAX, 50, read.changed_at.at(0));
  const auto out = g.guarded({Guard{bytes("g"), read.changed_at.at(0)}});
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("v"));
}

// Laid over the guarded version all the same: live, the guard is held; committed, or with no record, it has failed.
TEST(GuardedChange, AnyOtherIntentLaidOverTheGuardedVersionIsJudgedByItsRecord) {
  for (const auto state : {TxnState::pending, TxnState::committed, TxnState::gone}) {
    Guarding g;
    const auto read = g.set(slot, bytes("g"), bytes("one"));
    g.intend(bytes("g"), bytes("one"), state, bytes("theirs"), UINT64_MAX, 50, read.changed_at.at(0));
    const auto out = g.guarded({Guard{bytes("g"), read.changed_at.at(0)}});
    EXPECT_FALSE(out.committed);
    EXPECT_EQ(out.guard_held, state == TxnState::pending) << out.why;
    EXPECT_EQ(out.guard_failed, state != TxnState::pending) << out.why;
    if (state != TxnState::pending) {
      EXPECT_EQ(out.guard_values, (std::vector<std::optional<Bytes>>{bytes(state == TxnState::committed ? "theirs" : "one")}));
    }
    EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
  }
}

TEST(GuardedTransaction, CommitsWhileTheFirstPartsGuardIsUnchanged) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  const auto out = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.guard_failed);
  EXPECT_EQ(g.resolved, "");
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("tk"));
  EXPECT_EQ(g.get_at(1, bytes("m")).values.at(0), bytes("tm"));
  const auto guard = g.get(bytes("g"));
  EXPECT_EQ(guard.values.at(0), bytes("one"));
  EXPECT_EQ(guard.changed_at.at(0), written.changed_at.at(0));
}

// The first is serialized before the second, which changes what the first was guarded by: so no snapshot may
// hold the second without the first, and the second's stamp is the later, whatever its node's clock says.
TEST(GuardedTransaction, AChangeOfAGuardNameCommitsAboveTheTransactionItGuarded) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.clock = 2000;
  const auto guarded = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  ASSERT_TRUE(guarded.committed) << guarded.why;
  g.clock = 1000;
  const auto later = g.written_by(1, bytes("g"));
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, guarded.commit_stamp);
}

// The same when its owner dies once it has committed, before it resolves a name: only the commit's own accept can have
// raised the floor, as no intent stands on the guard's name for the second to finish.
TEST(GuardedTransaction, AChangeOfAGuardNameCommitsAboveATransactionWhoseOwnerDiedUnresolved) {
  std::optional<TxnOutcome> first;
  bool computed = false;
  std::set<size_t> committing;
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.clock = 2000;
  // From the commit round on, node 0's requests pass up to the commit's accept; what follows on each link is held.
  g.cluster.holding = [&](size_t from, size_t to, net::MessageType type) {
    if (from != 0 || !computed) return false;
    if (committing.contains(to)) return true;
    if (type == net::message::agree_accept) committing.insert(to);
    return false;
  };
  TxnPart guarded{slot, g.cluster.genesis().nodes, Cluster::genesis_version, {bytes("k")}};
  guarded.guards = {Guard{bytes("g"), written.changed_at.at(0)}};
  g.cluster.agreement(0).transact(
      Cluster::space, {guarded, TxnPart{1, g.cluster.genesis().nodes, Cluster::genesis_version, {bytes("m")}}}, {[&g] { return ++g.clock; }, 60'000},
      [&](const auto&) {
        computed = true;
        return TxnChanged{{{bytes("tk")}, {bytes("tm")}}, {}, false};
      },
      10000ms, g.world.io.get_executor(), [&](TxnOutcome o) { first = std::move(o); }, [](std::string) {});
  g.world.run_until([&] { return first.has_value(); }, 8'000'000);
  ASSERT_TRUE(first && first->committed) << (first ? first->why : "no answer");
  g.cluster.crash(0);
  g.clock = 1000;
  const auto later = g.written_by(1, bytes("g"));
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, first->commit_stamp);
}

// The same of a name both write.
TEST(GuardedTransaction, AnOverwriteCommitsAboveTheTransactionItOverwrites) {
  Guarding g;
  g.clock = 2000;
  const auto first = g.transact({});
  ASSERT_TRUE(first.committed) << first.why;
  g.clock = 1000;
  const auto later = g.written_by(1, bytes("k"));
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, first.commit_stamp);
}

// Its owner gone once it had decided, whoever meets its intent finishes it, and raises the floor as its owner would.
TEST(GuardedTransaction, AnOverwriteCommitsAboveATransactionItFinishedItself) {
  Guarding g;
  g.set(slot, bytes("k"), bytes("one"));
  // Committed, and its intent not resolved.
  g.intend(bytes("k"), bytes("one"), TxnState::committed, bytes("new"), UINT64_MAX, 9000);
  g.clock = 1000;
  const auto later = g.written_by(1, bytes("k"));
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, 9000u);
}

// A node that lost its disk has the floor back before it votes, so a majority it is in still tells of it.
TEST(GuardedTransaction, ANodeThatLostItsDiskRecoversTheStampFloor) {
  Guarding g;
  g.set(slot, bytes("k"), bytes("one"));
  g.clock = 2000;
  // Node 2 is cut off while the first commits, so nodes 0 and 1 alone raise their floors.
  for (size_t from = 0; from < 2; ++from) g.cluster.block(from, 2);
  const auto first = g.transact({});
  ASSERT_TRUE(first.committed) << first.why;
  g.cluster.unblock_all();
  ASSERT_LT(g.cluster.store(2).slot(slot).value_or(SlotState{}).stamp_floor, first.commit_stamp);

  g.cluster.crash(1);
  g.cluster.restart(1, true, false);
  ASSERT_FALSE(g.cluster.store(1).slot(slot));
  std::optional<Outcome> recovered;
  g.cluster.agreement(1).recover(
      Cluster::space, 60000ms, g.world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome o) { recovered = std::move(o); });
  g.world.run_until([&] { return recovered.has_value(); }, 60'000'000);
  ASSERT_TRUE(recovered && recovered->committed) << (recovered ? recovered->why : "no answer");
  ASSERT_TRUE(g.cluster.store(1).slot(slot));
  EXPECT_GE(g.cluster.store(1).slot(slot)->stamp_floor, first.commit_stamp);

  g.cluster.crash(0);
  g.clock = 1000;
  const auto later = g.written_by(1, bytes("k"));
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, first.commit_stamp);
}

// A store that keeps no floor is never sent one: what needs it is refused, and all else goes on without.
TEST(GuardedTransaction, RefusedBeforeAnythingIsWrittenUnlessEveryStoreKeepsTheStampFloor) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.cluster.withdraw_advert(1, Agreement::stamps_advert(Cluster::space));
  g.cluster.recording = true;
  const auto out = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.refused_part, 0u);
  EXPECT_NE(out.why.find("stamp floor"), std::string::npos) << out.why;
  EXPECT_TRUE(g.cluster.crossed.empty());
  g.cluster.recording = false;
  const auto plain = g.transact({});
  EXPECT_TRUE(plain.committed) << plain.why;
}

TEST(GuardedTransaction, AStaleGuardAbortsItAndEveryNameKeepsItsValue) {
  Guarding g;
  const auto first = g.set(slot, bytes("g"), bytes("one"));
  const auto second = g.set(slot, bytes("g"), bytes("two"));
  g.set(1, bytes("m"), bytes("m0"));
  const auto out = g.transact({Guard{bytes("g"), first.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_TRUE(out.values.empty());
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("two"));
  ASSERT_EQ(out.guard_changed_at.size(), 1u);
  EXPECT_EQ(out.guard_changed_at[0], second.changed_at.at(0));
  EXPECT_EQ(g.resolved, "");
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
  EXPECT_EQ(g.get_at(1, bytes("m")).values.at(0), bytes("m0"));
}

TEST(GuardedTransaction, AnIntentOnAGuardIsFinishedAndTheGuardJudgedOnTheResolvedValue) {
  Guarding g;
  const auto read = g.set(slot, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::committed, bytes("new"));
  const auto out = g.transact({Guard{bytes("g"), read.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("new"));
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

TEST(GuardedTransaction, RefusedBeforeAnythingIsWrittenUnlessTheFirstSetChecksGuards) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.cluster.withdraw_advert(1, Agreement::guards_advert(Cluster::space));
  g.cluster.recording = true;
  const auto out = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.refused_part, 0u);
  EXPECT_NE(out.why.find("checks guards"), std::string::npos) << out.why;
  EXPECT_TRUE(g.cluster.crossed.empty());
}

TEST(GuardedTransaction, AGuardNamingOneOfItsPartsNamesOrAnotherGuardsIsRefused) {
  Guarding g;
  const auto call = [&](std::vector<TxnPart> parts) {
    g.cluster.agreement(0).transact(
        Cluster::space, std::move(parts), {[&] { return ++g.clock; }, 60'000}, [](const auto&) { return TxnChanged{}; }, 1000ms, g.world.io.get_executor(),
        [](TxnOutcome) {}, {});
  };
  const TxnPart plain{slot, g.cluster.genesis().nodes, Cluster::genesis_version, {bytes("k")}};
  auto first = plain;
  first.guards = {Guard{bytes("k"), Ballot{}}};
  EXPECT_THROW(call({first}), std::invalid_argument);
  TxnPart second{1, g.cluster.genesis().nodes, Cluster::genesis_version, {bytes("m")}};
  second.guards = {Guard{bytes("m"), Ballot{}}};
  EXPECT_THROW(call({plain, second}), std::invalid_argument);
  second.guards = {Guard{bytes("h"), Ballot{}}, Guard{bytes("h"), Ballot{}}};
  EXPECT_THROW(call({plain, second}), std::invalid_argument);
}

// Guards in any slot (the 0.16.0 design, section 5a). `k` is in slot 0, `m` in slot 1 and the guards anywhere.
struct GuardedSlots : Guarding {
  TxnPart part(Slot at, std::vector<Name> names, std::vector<Guard> guards = {}) {
    TxnPart out{at, cluster.genesis().nodes, Cluster::genesis_version, std::move(names)};
    out.guards = std::move(guards);
    return out;
  }
  // Every name written becomes `value`.
  void begin(size_t at, std::vector<TxnPart> parts, std::string_view value, std::function<void(TxnOutcome)> done, std::function<void(std::string)> settled) {
    std::vector<size_t> counts;
    for (const auto& one : parts) counts.push_back(one.names.size());
    cluster.agreement(at).transact(
        Cluster::space, std::move(parts), {[this] { return ++clock; }, 60'000},
        [this, at, counts, next = bytes(value)](const auto&) {
          computed = true;
          locked.insert(at);
          TxnChanged made;
          for (const auto count : counts) made.values.emplace_back(count, next);
          return made;
        },
        10000ms, world.io.get_executor(), std::move(done), std::move(settled));
  }
  TxnOutcome run(std::vector<TxnPart> parts, std::string_view value = "new", size_t at = 0) {
    std::optional<TxnOutcome> out;
    resolved.reset();
    begin(at, std::move(parts), value, [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 20'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : TxnOutcome{};
  }
  // Node 0's transaction writing `k` in slot 0, guarded in slot 1 alone, run until its checks are out and its commit is
  // held on the way to both other nodes; let_go() sends it.
  bool computed = false;
  // The nodes whose transactions hold their locks and have yet to check a guard, until both_locked() lets them.
  std::set<size_t> locked;
  // Nodes 0 and 1's transactions, begun by `both`, each locked before either checks a guard: whichever order the messages
  // would have come in, each meets the other's intent.
  void both_locked(const std::function<void()>& both) {
    locked.clear();
    cluster.holding = [this](size_t from, size_t, net::MessageType) { return locked.contains(from); };
    both();
    world.run_until([this] { return locked.size() == 2; }, 200'000);
    ASSERT_EQ(locked.size(), 2u);
    cluster.holding = {};
    for (const size_t from : {0, 1})
      for (const size_t to : {0, 1, 2})
        if (from != to) cluster.release(from, to);
  }
  std::map<size_t, size_t> accepted;
  std::set<size_t> waiting;
  std::optional<TxnOutcome> held;
  std::optional<std::string> held_resolved;
  // The first accept to each is the check's, and what follows it is held.
  void hold_commit(Guard guard) {
    computed = false;
    cluster.holding = [this](size_t from, size_t to, net::MessageType type) {
      if (from == 1 && younger_waits) return true;
      if (from != 0 || !computed) return false;
      if (accepted[to] == 1) return waiting.insert(to), true;
      if (type == net::message::agree_accept) ++accepted[to];
      return false;
    };
    hold_there(std::move(guard));
  }
  // The same, held from when `reached` says so: what the stores have come to, where the rounds before it are not a fixed count.
  void hold_once(Guard guard, std::function<bool()> reached) {
    cluster.holding = [this, reached = std::move(reached)](size_t from, size_t to, net::MessageType) {
      if (from == 1 && younger_waits) return true;
      if (from != 0 || !reached()) return false;
      return waiting.insert(to), true;
    };
    hold_there(std::move(guard));
  }
  void hold_there(Guard guard) {
    begin(
        0, {part(0, {bytes("k")}), part(1, {}, {std::move(guard)})}, "new", [this](TxnOutcome o) { held = std::move(o); },
        [this](std::string why) { held_resolved = std::move(why); });
    world.run_until([this] { return waiting.size() == 2; }, 100'000);
    ASSERT_EQ(waiting.size(), 2u);
    ASSERT_FALSE(held);
  }
  TxnOutcome let_go() {
    cluster.holding = {};
    cluster.release(0, 1);
    cluster.release(0, 2);
    world.run_until([this] { return held && held_resolved; }, 20'000'000);
    EXPECT_TRUE(held && held_resolved);
    return held ? *held : TxnOutcome{};
  }
  // Node 1's transaction writing `h` in slot 1, younger than any at the clock it is begun with, run until it holds its
  // lock; what it sends next waits until let_younger_go().
  bool younger_waits = false;
  std::optional<TxnOutcome> younger;
  std::optional<std::string> younger_resolved;
  void younger_locks(const Name& name) {
    const auto now = std::exchange(clock, clock + 5000);
    locked.clear();
    younger_waits = true;
    cluster.holding = [this](size_t from, size_t, net::MessageType) { return from == 1 && younger_waits && locked.contains(1); };
    begin(1, {part(1, {name})}, "younger", [this](TxnOutcome o) { younger = std::move(o); }, [this](std::string why) { younger_resolved = std::move(why); });
    world.run_until([this] { return locked.contains(1); }, 200'000);
    ASSERT_TRUE(locked.contains(1));
    clock = now;
  }
  // The intent on `name`, from the stores: a read by node 1 would wait with the rest of what it sends.
  std::optional<Intent> lock_on(Slot at, const Name& name) {
    for (size_t i = 0; i < 3; ++i)
      if (const auto state = cluster.store(i).state(at, name); state && state->value)
        if (auto intent = decode_intent(*state->value)) return intent;
    return std::nullopt;
  }
  bool aborted(const Intent& intent) {
    const auto record = cluster.store(2).state(intent.record_slot, record_name(intent.id));
    return record && record->value && decode_record(*record->value).state == TxnState::aborted;
  }
  void let_younger_go() {
    younger_waits = false;
    cluster.release(1, 0);
    cluster.release(1, 2);
    world.run_until([this] { return younger && younger_resolved; }, 20'000'000);
    ASSERT_TRUE(younger && younger_resolved);
  }
  // Slot 1's floor raised to `stamp`, as a hosted system raises it.
  void raise(uint64_t stamp) {
    std::optional<Outcome> out;
    cluster.agreement(0).change(
        Cluster::space, 1, {bytes("other")}, cluster.genesis().nodes, Cluster::genesis_version,
        [](std::span<const std::optional<Bytes>>) { return Changed{{bytes("x")}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); }, stamp);
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    ASSERT_TRUE(out && out->committed) << (out ? out->why : "no answer");
  }
};

TEST(GuardedSlots, AGuardInASlotItDoesNotWriteHoldsAndIsNotWritten) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  const auto out = g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(g.resolved, "");
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
  const auto guard = g.get_at(1, bytes("h"));
  EXPECT_EQ(guard.values.at(0), bytes("one"));
  EXPECT_EQ(guard.changed_at.at(0), written.changed_at.at(0));
}

// Mimir's case c: a plain set of a watched key in a third slot goes through, and the transaction fails on it.
TEST(GuardedSlots, AStaleGuardInAThirdSlotAbortsItWithEveryGuardInOrder) {
  GuardedSlots g;
  const auto held = g.set(0, bytes("g"), bytes("g0"));
  const auto watched = g.set(2, bytes("w"), bytes("one"));
  const auto since = g.set(2, bytes("w"), bytes("two"));
  const auto out = g.run({g.part(0, {bytes("k")}, {Guard{bytes("g"), held.changed_at.at(0)}}), g.part(1, {bytes("m")}),
                          g.part(2, {}, {Guard{bytes("w"), watched.changed_at.at(0)}})});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_EQ(out.guard_values, (std::vector<std::optional<Bytes>>{bytes("g0"), bytes("two")}));
  EXPECT_EQ(out.guard_changed_at, (std::vector<Ballot>{held.changed_at.at(0), since.changed_at.at(0)}));
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
  EXPECT_FALSE(g.get_at(1, bytes("m")).values.at(0).has_value());
}

TEST(GuardedSlots, ANameNeverWrittenIsGuardedInAnotherSlot) {
  GuardedSlots g;
  ASSERT_TRUE(g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), Ballot{}}})}).committed);
  g.set(1, bytes("h"), bytes("one"));
  EXPECT_TRUE(g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), Ballot{}}})}, "later").guard_failed);
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
}

// Mimir's case e.
TEST(GuardedSlots, GuardsAloneInTwoSlotsCommitWithNothingWritten) {
  GuardedSlots g;
  const auto one = g.set(0, bytes("g"), bytes("one"));
  const auto two = g.set(1, bytes("h"), bytes("two"));
  const auto parts = [&] {
    return std::vector{g.part(0, {}, {Guard{bytes("g"), one.changed_at.at(0)}}), g.part(1, {}, {Guard{bytes("h"), two.changed_at.at(0)}})};
  };
  g.cluster.recording = true;
  const auto out = g.run(parts());
  g.cluster.recording = false;
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(g.resolved, "");
  // Nothing is put in either slot: no record, no intent.
  EXPECT_EQ(g.get(bytes("g")).changed_at.at(0), one.changed_at.at(0));
  g.set(1, bytes("h"), bytes("three"));
  EXPECT_TRUE(g.run(parts()).guard_failed);
}

TEST(GuardedSlots, AChangeOfAGuardInAnotherSlotCommitsAboveTheTransactionItGuarded) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.clock = 2000;
  const auto guarded = g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})});
  ASSERT_TRUE(guarded.committed) << guarded.why;
  g.clock = 1000;
  const auto later = g.run({g.part(1, {bytes("h")})}, "later", 1);
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, guarded.commit_stamp);
}

// The guard is changed once it has been checked and before the commit: the transaction stands, and whoever changed it
// comes after, though its clock is behind.
TEST(GuardedSlots, AGuardChangedBetweenItsCheckAndTheCommitIsChangedAboveTheTransaction) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.clock = 2000;
  g.hold_commit(Guard{bytes("h"), written.changed_at.at(0)});
  g.clock = 1000;
  const auto later = g.run({g.part(1, {bytes("h")})}, "later", 1);
  ASSERT_TRUE(later.committed) << later.why;
  const auto first = g.let_go();
  ASSERT_TRUE(first.committed) << first.why;
  EXPECT_GT(later.commit_stamp, first.commit_stamp);
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
}

// A reader at a snapshot meets the intent after the checks and before the commit, and is told that the transaction is
// pending: it then commits above that snapshot, and with the guard checked again at the stamp it does commit at.
TEST(GuardedSlots, ASnapshotReadBetweenTheChecksAndTheCommitHasTheChecksMadeAgainAboveIt) {
  constexpr uint64_t snapshot = 7000;
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.hold_commit(Guard{bytes("h"), written.changed_at.at(0)});
  const auto raw = g.get(bytes("k")).values.at(0);
  ASSERT_TRUE(raw);
  const auto intent = decode_intent(*raw);
  ASSERT_TRUE(intent);
  std::optional<TxnState> state;
  g.cluster.agreement(1).txn_state(
      Cluster::space, *intent, g.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, g.world.io.get_executor(),
      [&](std::optional<TxnState> told, TxnRecord, Outcome) { state = told; }, snapshot);
  g.world.run_until([&] { return state.has_value(); }, 4'000'000);
  ASSERT_EQ(state, TxnState::pending);
  const auto first = g.let_go();
  ASSERT_TRUE(first.committed) << first.why;
  EXPECT_GT(first.commit_stamp, snapshot);
  // Whoever changes the guard now has to come after it, so the guard's slot was told of the later stamp.
  g.clock = 1000;
  const auto later = g.run({g.part(1, {bytes("h")})}, "later", 1);
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, first.commit_stamp);
}

// The same, and the guard changed before the checks are made again: they fail, and nothing is written.
TEST(GuardedSlots, AGuardChangedBeforeItsChecksAreMadeAgainAbortsTheTransaction) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.hold_commit(Guard{bytes("h"), written.changed_at.at(0)});
  const auto intent = decode_intent(g.get(bytes("k")).values.at(0).value_or(Bytes{}));
  ASSERT_TRUE(intent);
  std::optional<TxnState> state;
  g.cluster.agreement(1).txn_state(
      Cluster::space, *intent, g.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, g.world.io.get_executor(),
      [&](std::optional<TxnState> told, TxnRecord, Outcome) { state = told; }, 7000);
  g.world.run_until([&] { return state.has_value(); }, 4'000'000);
  ASSERT_EQ(state, TxnState::pending);
  ASSERT_TRUE(g.run({g.part(1, {bytes("h")})}, "later", 1).committed);
  const auto first = g.let_go();
  EXPECT_FALSE(first.committed);
  EXPECT_FALSE(first.unknown);
  EXPECT_TRUE(first.guard_failed) << first.why;
  EXPECT_EQ(first.guard_values, (std::vector<std::optional<Bytes>>{bytes("later")}));
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// An earlier writer of the guard's slot committed above this node's clock: the transaction commits above it.
TEST(GuardedSlots, AStampFloorAboveTheClockInAGuardedSlotIsCommittedAbove) {
  for (const bool writes : {true, false}) {
    GuardedSlots g;
    const auto written = g.set(1, bytes("h"), bytes("one"));
    g.raise(9000);
    std::vector<TxnPart> parts;
    if (writes) parts.push_back(g.part(0, {bytes("k")}));
    parts.push_back(g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}}));
    // Without a name written, a second guarded slot: the checks are the whole transaction.
    if (!writes) parts.push_back(g.part(2, {}, {Guard{bytes("never"), Ballot{}}}));
    const auto out = g.run(std::move(parts));
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_GT(out.commit_stamp, 9000u);
  }
}

TEST(GuardedSlots, AGuardedSlotAtTheLargestStampIsRefusedSayingSo) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.raise(UINT64_MAX);
  const auto out = g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("largest stamp"), std::string::npos) << out.why;
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// The caller names the set that served a guard's slot before it moved: the check follows it to the one that does.
TEST(GuardedSlots, AGuardInASlotThatHasMovedIsCheckedWhereItIs) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  std::optional<Outcome> moved;
  g.cluster.agreement(0).transfer(Cluster::space, 1, g.cluster.genesis().nodes, Cluster::genesis_version, g.cluster.ids({0, 1}), Cluster::genesis_version + 1,
                                  10000ms, g.world.io.get_executor(), [&](Outcome o) { moved = std::move(o); });
  g.world.run_until([&] { return moved.has_value(); }, 4'000'000);
  ASSERT_TRUE(moved && moved->committed) << (moved ? moved->why : "no answer");
  const auto parts = [&] { return std::vector{g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})}; };
  const auto out = g.run(parts());
  EXPECT_TRUE(out.committed) << out.why;
}

// A guarded slot none of whose other replicas answers: the guards are not known to hold, and nothing is written.
TEST(GuardedSlots, AGuardThatCannotBeCheckedAbortsTheTransaction) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.cluster.holding = [&g](size_t from, size_t, net::MessageType) { return from == 0 && g.computed; };
  std::optional<TxnOutcome> out;
  g.begin(0, {g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})}, "new", [&](TxnOutcome o) { out = std::move(o); }, {});
  g.world.run_until([&] { return out.has_value(); }, 20'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_FALSE(out->guard_failed);
  EXPECT_NE(out->why.find("part 1"), std::string::npos) << out->why;
}

// No stamp to check at or commit at: nothing is committed, and a name that was locked is given back.
TEST(GuardedSlots, WithoutAStampNothingIsCheckedOrCommitted) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  std::optional<TxnOutcome> out;
  std::optional<std::string> settled;
  g.cluster.agreement(0).transact(
      Cluster::space, {g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})},
      {[&g]() -> uint64_t {
         if (g.computed) throw std::runtime_error("the clock is out of bounds");
         return ++g.clock;
       },
       60'000},
      [&g](const auto&) {
        g.computed = true;
        return TxnChanged{{{bytes("new")}, {}}, {}, false};
      },
      10000ms, g.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { settled = std::move(why); });
  g.world.run_until([&] { return out && settled; }, 8'000'000);
  ASSERT_TRUE(out && settled);
  EXPECT_FALSE(out->committed);
  EXPECT_NE(out->why.find("there is no stamp to commit at"), std::string::npos) << out->why;
  EXPECT_EQ(*settled, "");
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// Forgetting a name takes its changed_at with it, never what a guard needs to see: a name created, cleared and forgotten is not
// one never written.
TEST(GuardedForgotten, AGuardOnANeverWrittenNameFailsOnceItWasWrittenAndForgotten) {
  Guarding g;
  g.written_and_forgotten(bytes("h"));
  const auto out = g.guarded({Guard{bytes("h"), Ballot{}}});
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_FALSE(g.get(bytes("k")).values.at(0));
}

TEST(GuardedForgotten, ATransactionsGuardFailsTheSameWay) {
  Guarding g;
  g.written_and_forgotten(bytes("h"));
  const auto out = g.transact({Guard{bytes("h"), Ballot{}}});
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_FALSE(g.get(bytes("k")).values.at(0));
}

// A read of a forgotten name tells a changed_at that a guard passes at, until the name is written and forgotten again.
TEST(GuardedForgotten, AGuardReadAfterOneForgetFailsAfterTheNext) {
  Guarding g;
  g.written_and_forgotten(bytes("h"));
  const Guard read{bytes("h"), g.get(bytes("h")).changed_at.at(0)};
  const auto unchanged = g.guarded({read}, "first");
  ASSERT_TRUE(unchanged.committed) << unchanged.why;
  g.written_and_forgotten(bytes("h"));
  const auto out = g.guarded({read}, "second");
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("first"));
}

// What a read tells of an absent name: the last change of any name of its slot forgotten.
TEST(GuardedForgotten, AReadOfAnAbsentNameTellsTheLastChangeForgotten) {
  Guarding g;
  EXPECT_EQ(g.get(bytes("h")).changed_at.at(0), Ballot{});
  g.set(slot, bytes("h"), bytes("was"));
  const auto cleared = g.set(slot, bytes("h"), std::nullopt).changed_at.at(0);
  std::optional<Outcome> out;
  g.cluster.agreement(0).forget(Cluster::space, slot, {bytes("h")}, g.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, g.world.io.get_executor(),
                                [&](Outcome o) { out = std::move(o); });
  g.world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out && out->forgotten);
  for (const auto& name : {bytes("h"), bytes("never")}) {
    const auto read = g.get(name);
    EXPECT_FALSE(read.values.at(0));
    EXPECT_EQ(read.changed_at.at(0), cleared);
    EXPECT_FALSE(read.stamp_floor) << "told only where asked for";
  }
}

// One replica's store keeps no floors: the change is still served, and a forgotten name reads as one never written.
TEST(GuardedForgotten, WhileAReplicasStoreKeepsNoneAForgottenNameReadsAsNeverWritten) {
  Guarding g;
  g.cluster.withdraw_advert(2, Agreement::stamps_advert(Cluster::space));
  g.written_and_forgotten(bytes("h"));
  EXPECT_EQ(g.get(bytes("h")).changed_at.at(0), Ballot{});
  const auto out = g.guarded({Guard{bytes("h"), Ballot{}}});
  EXPECT_TRUE(out.committed) << out.why;
}

// A replica that lost its state is told the floor with what it catches up, and keeps the absent name without one of its own.
TEST(GuardedForgotten, AReplicaThatCatchesUpHoldsTheFloor) {
  Guarding g;
  g.written_and_forgotten(bytes("h"));
  const auto told = g.get(bytes("h")).changed_at.at(0);
  ASSERT_NE(told, Ballot{});
  g.cluster.restart(2, true, false);
  ASSERT_EQ(g.cluster.store(2).slot(slot).value_or(SlotState{}).forget_floor, Ballot{});
  std::optional<Outcome> out;
  g.cluster.agreement(2).catch_up(Cluster::space, slot, {bytes("h")}, g.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, g.world.io.get_executor(),
                                  [&](Outcome o) { out = std::move(o); });
  g.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && out->committed) << (out ? out->why : "no answer");
  EXPECT_EQ(g.cluster.store(2).slot(slot).value_or(SlotState{}).forget_floor, told);
  EXPECT_EQ(g.cluster.store(2).state(slot, bytes("h")).value_or(AcceptorState{}).changed_at, Ballot{});
}

// Mimir's case d: as many guards as a slot may have, in each of three slots. They are checked in one round, and neither the
// record nor the write's slot carries any of them.
TEST(GuardedSlots, ThousandsOfGuardsInManySlotsAreCheckedAndNeverInTheRecord) {
  GuardedSlots g;
  const auto name = [](Slot at, size_t i) { return bytes(std::string(100, 'g') + std::to_string(at) + "." + std::to_string(i)); };
  const auto one = g.set(2, name(2, 7), bytes("one"));
  const auto parts = [&] {
    std::vector out{g.part(0, {bytes("k")})};
    for (Slot at = 1; at < Cluster::slots; ++at) {
      std::vector<Guard> guards;
      for (size_t i = 0; i < max_names; ++i) guards.push_back(Guard{name(at, i), Ballot{}});
      if (at == 2) guards.at(7).changed_at = one.changed_at.at(0);
      out.push_back(g.part(at, {}, std::move(guards)));
    }
    return out;
  };
  g.cluster.recording = true;
  const auto out = g.run(parts());
  g.cluster.recording = false;
  ASSERT_TRUE(out.committed) << out.why;
  const auto with_guards = std::count_if(g.cluster.crossed.begin(), g.cluster.crossed.end(),
                                         [](const auto& each) { return each.type == net::message::agree_accept && each.request_bytes > 100 * max_names; });
  EXPECT_EQ(with_guards, 3 * 2);  // Each guarded slot's check, to both other nodes.
  for (const auto& each : g.cluster.crossed)
    if (each.type == net::message::agree_accept && each.request_bytes <= 100 * max_names) {
      EXPECT_LT(each.request_bytes, 4096u);
    }
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));

  // One of them changed, and every guard is told, in its place.
  const auto changed = g.set(3, name(3, 4095), bytes("now"));
  const auto failed = g.run(parts(), "later");
  EXPECT_FALSE(failed.committed);
  EXPECT_TRUE(failed.guard_failed);
  ASSERT_EQ(failed.guard_values.size(), 3 * max_names);
  EXPECT_EQ(failed.guard_values.back(), bytes("now"));
  EXPECT_EQ(failed.guard_changed_at.back(), changed.changed_at.at(0));
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
}

// One more than a slot may have would be dropped by every replica's decode: refused by the call, saying whose bound it is.
TEST(GuardedSlots, MoreGuardsThanASlotMayHaveAreRefusedByTheCall) {
  GuardedSlots g;
  g.cluster.recording = true;
  std::vector<Guard> guards;
  for (size_t i = 0; i <= max_names; ++i) guards.push_back(Guard{bytes("g" + std::to_string(i)), Ballot{}});
  const auto told = [](const std::function<void()>& call) -> std::string {
    try {
      call();
    } catch (const std::invalid_argument& refused) {
      return refused.what();
    }
    return "not refused";
  };
  const auto on_change = told([&] { g.guarded(guards); });
  const auto on_transact = told([&] { g.run({g.part(0, {bytes("k")}), g.part(1, {}, guards)}); });
  for (const auto& why : {on_change, on_transact}) {
    EXPECT_NE(why.find("Dannan"), std::string::npos) << why;
    EXPECT_NE(why.find("4096"), std::string::npos) << why;
    EXPECT_NE(why.find("4097"), std::string::npos) << why;
  }
  EXPECT_NE(on_transact.find("slot 1"), std::string::npos) << on_transact;
  EXPECT_TRUE(g.cluster.crossed.empty());
}

TEST(GuardedSlots, APartWithNeitherANameNorAGuardIsRefused) {
  GuardedSlots g;
  g.cluster.recording = true;
  const auto out = g.run({g.part(0, {bytes("k")}), g.part(1, {})});
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.refused_part, 1u) << out.why;
  EXPECT_TRUE(g.cluster.crossed.empty());
}

// Each guards what the other writes: never both, as each read the other's name as it was; and one of them does
// commit, or the two could fail each other for ever.
TEST(GuardedSlots, OfTwoThatGuardEachOthersWritesExactlyOneCommits) {
  GuardedSlots g;
  const auto a = g.set(0, bytes("a"), bytes("a0"));
  const auto b = g.set(1, bytes("b"), bytes("b0"));
  std::optional<TxnOutcome> first, second;
  size_t settled = 0;
  g.both_locked([&] {
    g.begin(
        0, {g.part(0, {bytes("a")}), g.part(1, {}, {Guard{bytes("b"), b.changed_at.at(0)}})}, "a1", [&](TxnOutcome o) { first = std::move(o); },
        [&](std::string) { ++settled; });
    g.begin(
        1, {g.part(1, {bytes("b")}), g.part(0, {}, {Guard{bytes("a"), a.changed_at.at(0)}})}, "b1", [&](TxnOutcome o) { second = std::move(o); },
        [&](std::string) { ++settled; });
  });
  g.world.run_until([&] { return first && second && settled == 2; }, 20'000'000);
  ASSERT_TRUE(first && second);
  EXPECT_NE(first->committed, second->committed) << first->why << " / " << second->why;
  EXPECT_EQ(g.get(bytes("a")).values.at(0), bytes(first->committed ? "a1" : "a0"));
  EXPECT_EQ(g.get_at(1, bytes("b")).values.at(0), bytes(second->committed ? "b1" : "b0"));
}

// The same with both names in one slot, where a guard is otherwise checked in the commit's own accept.
TEST(GuardedSlots, OfTwoInOneSlotThatGuardEachOthersWritesExactlyOneCommits) {
  GuardedSlots g;
  const auto a = g.set(0, bytes("a"), bytes("a0"));
  const auto b = g.set(0, bytes("b"), bytes("b0"));
  std::optional<TxnOutcome> first, second;
  size_t settled = 0;
  g.both_locked([&] {
    g.begin(
        0, {g.part(0, {bytes("a")}, {Guard{bytes("b"), b.changed_at.at(0)}})}, "a1", [&](TxnOutcome o) { first = std::move(o); },
        [&](std::string) { ++settled; });
    g.begin(
        1, {g.part(0, {bytes("b")}, {Guard{bytes("a"), a.changed_at.at(0)}})}, "b1", [&](TxnOutcome o) { second = std::move(o); },
        [&](std::string) { ++settled; });
  });
  g.world.run_until([&] { return first && second && settled == 2; }, 20'000'000);
  ASSERT_TRUE(first && second);
  EXPECT_NE(first->committed, second->committed) << first->why << " / " << second->why;
  EXPECT_EQ(g.get(bytes("a")).values.at(0), bytes(first->committed ? "a1" : "a0"));
  EXPECT_EQ(g.get(bytes("b")).values.at(0), bytes(second->committed ? "b1" : "b0"));
}

// A dead coordinator's intent fails no guard for ever: past its expiry it is aborted, and the guard judged on what is left.
// This one is in 0.15's form, which does not say what it was laid over, so it does fail the guard once.
TEST(GuardedSlots, AnOrphansIntentOnAGuardIsAbortedAndTheGuardJudgedAgain) {
  GuardedSlots g;
  const auto read = g.set(0, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::pending, std::nullopt, 500);
  const auto out = g.run({g.part(1, {bytes("m")}), g.part(0, {}, {Guard{bytes("g"), read.changed_at.at(0)}})});
  EXPECT_FALSE(out.guard_held) << out.why;
  EXPECT_TRUE(out.guard_failed) << out.why;
  const auto now = g.get(bytes("g"));
  EXPECT_EQ(now.values.at(0), bytes("one"));
  EXPECT_TRUE(g.run({g.part(1, {bytes("m")}), g.part(0, {}, {Guard{bytes("g"), now.changed_at.at(0)}})}).committed);
}

// The same orphan, saying that it was laid over the guarded version: it never commits, so the guard holds at once.
TEST(GuardedSlots, AnOrphansIntentLaidOverTheGuardedVersionFailsNoGuard) {
  GuardedSlots g;
  const auto read = g.set(0, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::pending, std::nullopt, 500, 50, read.changed_at.at(0));
  const auto out = g.run({g.part(1, {bytes("m")}), g.part(0, {}, {Guard{bytes("g"), read.changed_at.at(0)}})});
  EXPECT_TRUE(out.committed) << out.why;
  // Its name is given back behind the answer, by this transaction or by whoever reads it next.
  g.world.run_until([] { return false; }, 2'000);
  const auto left = g.get(bytes("g")).values.at(0);
  ASSERT_TRUE(left);
  EXPECT_FALSE(decode_intent(*left).has_value());
  EXPECT_EQ(*left, bytes("one"));
}

// With the guard in the record's own slot, where it is otherwise checked in the commit's accept.
TEST(GuardedSlots, AnOrphansIntentInTheRecordsSlotLaidOverTheGuardedVersionFailsNoGuard) {
  GuardedSlots g;
  const auto read = g.set(0, bytes("g"), bytes("one"));
  g.intend(bytes("g"), bytes("one"), TxnState::pending, std::nullopt, 500, 50, read.changed_at.at(0));
  const auto out = g.run({g.part(0, {bytes("k")}, {Guard{bytes("g"), read.changed_at.at(0)}})});
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
}

// An older one not past its expiry may still commit: the guard is held, and nothing is written.
TEST(GuardedSlots, AnOlderLiveHolderLaidOverTheGuardedVersionStillFailsTheGuard) {
  for (const bool one_slot : {false, true}) {
    GuardedSlots g;
    const auto read = g.set(0, bytes("g"), bytes("one"));
    g.intend(bytes("g"), bytes("one"), TxnState::pending, std::nullopt, UINT64_MAX, 50, read.changed_at.at(0));
    const std::vector guards{Guard{bytes("g"), read.changed_at.at(0)}};
    const auto out = g.run(one_slot ? std::vector{g.part(0, {bytes("k")}, guards)} : std::vector{g.part(1, {bytes("m")}), g.part(0, {}, guards)});
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.guard_held) << out.why;
    EXPECT_FALSE(out.unknown);
    EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
    EXPECT_FALSE(g.get_at(1, bytes("m")).values.at(0).has_value());
  }
}

// Laid over the guarded version and committed, or with no record to say: the guard is judged on what is left of it.
TEST(GuardedSlots, AHolderThatCommittedOrWhoseRecordIsGoneIsFinishedAndFailsTheGuard) {
  for (const bool one_slot : {false, true})
    for (const auto state : {TxnState::committed, TxnState::gone}) {
      GuardedSlots g;
      const auto read = g.set(0, bytes("g"), bytes("one"));
      g.intend(bytes("g"), bytes("one"), state, bytes("theirs"), UINT64_MAX, 50, read.changed_at.at(0));
      const std::vector guards{Guard{bytes("g"), read.changed_at.at(0)}};
      const auto out = g.run(one_slot ? std::vector{g.part(0, {bytes("k")}, guards)} : std::vector{g.part(1, {bytes("m")}), g.part(0, {}, guards)});
      EXPECT_FALSE(out.committed);
      EXPECT_TRUE(out.guard_failed) << out.why;
      EXPECT_EQ(out.guard_values, (std::vector<std::optional<Bytes>>{bytes(state == TxnState::committed ? "theirs" : "one")}));
    }
}

// An intent laid over a later version than the guarded one: the guard had failed before it was laid.
TEST(GuardedSlots, AnOrphansIntentLaidOverAnotherVersionFailsTheGuard) {
  for (const bool one_slot : {false, true}) {
    GuardedSlots g;
    const auto read = g.set(0, bytes("g"), bytes("one"));
    const auto since = g.set(0, bytes("g"), bytes("two"));
    g.intend(bytes("g"), bytes("two"), TxnState::pending, std::nullopt, 500, 50, since.changed_at.at(0));
    const std::vector guards{Guard{bytes("g"), read.changed_at.at(0)}};
    const auto out = g.run(one_slot ? std::vector{g.part(0, {bytes("k")}, guards)} : std::vector{g.part(1, {bytes("m")}), g.part(0, {}, guards)});
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.guard_failed) << out.why;
    EXPECT_EQ(out.guard_values, (std::vector<std::optional<Bytes>>{bytes("two")}));
  }
}

// The younger is aborted after the older's check, and gives its name back under a new changed_at before the older
// commits: the guard held at the check, and nobody has altered the name but to undo.
TEST(GuardedSlots, AYoungerHolderGivingItsNameBackBeforeTheCommitFailsNoGuard) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.younger_locks(bytes("h"));
  const auto intent = g.lock_on(1, bytes("h"));
  ASSERT_TRUE(intent);
  g.hold_once(Guard{bytes("h"), written.changed_at.at(0)}, [&] { return g.aborted(*intent); });
  g.let_younger_go();
  EXPECT_FALSE(g.younger->committed);
  const auto back = g.get_at(1, bytes("h"));
  EXPECT_EQ(back.values.at(0), bytes("one"));
  EXPECT_NE(back.changed_at.at(0), written.changed_at.at(0));
  const auto first = g.let_go();
  EXPECT_TRUE(first.committed) << first.why;
  EXPECT_EQ(g.get(bytes("k")).values.at(0), bytes("new"));
}

// The guard in the record's own slot: aborting the younger and then sending the commit would leave the guard to whether
// the younger gives its name back first. The older's messages wait from the moment the younger's record is aborted.
TEST(GuardedSlots, AYoungerHolderInTheRecordsSlotIsAbortedOnlyAfterTheCheck) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.younger_locks(bytes("h"));
  const auto intent = g.lock_on(1, bytes("h"));
  ASSERT_TRUE(intent);
  g.cluster.holding = [&](size_t from, size_t to, net::MessageType) {
    if (from == 1) return g.younger_waits;
    if (from != 0 || !g.aborted(*intent)) return false;
    return g.waiting.insert(to), true;
  };
  g.begin(
      0, {g.part(1, {bytes("k")}, {Guard{bytes("h"), written.changed_at.at(0)}})}, "new", [&](TxnOutcome o) { g.held = std::move(o); },
      [&](std::string why) { g.held_resolved = std::move(why); });
  g.world.run_until([&] { return g.waiting.size() == 2; }, 100'000);
  ASSERT_EQ(g.waiting.size(), 2u);
  ASSERT_FALSE(g.held);
  g.let_younger_go();
  EXPECT_FALSE(g.younger->committed);
  ASSERT_NE(g.get_at(1, bytes("h")).changed_at.at(0), written.changed_at.at(0));
  const auto first = g.let_go();
  EXPECT_TRUE(first.committed) << first.why;
  EXPECT_EQ(g.get_at(1, bytes("k")).values.at(0), bytes("new"));
}

// The younger commits after the older's check took its intent as held, and before the older could abort it.
TEST(GuardedSlots, AYoungerHolderThatCommitsBeforeItIsAbortedFailsTheGuard) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.younger_locks(bytes("h"));
  ASSERT_TRUE(g.cluster.store(2).slot(1));
  const auto floor = g.cluster.store(2).slot(1)->stamp_floor;
  g.hold_once(Guard{bytes("h"), written.changed_at.at(0)}, [&] { return g.cluster.store(2).slot(1)->stamp_floor > floor; });
  const auto intent = g.lock_on(1, bytes("h"));
  ASSERT_TRUE(intent);
  ASSERT_FALSE(g.aborted(*intent));
  g.let_younger_go();
  ASSERT_TRUE(g.younger->committed) << g.younger->why;
  const auto first = g.let_go();
  EXPECT_FALSE(first.committed);
  EXPECT_FALSE(first.unknown);
  EXPECT_TRUE(first.guard_failed) << first.why;
  EXPECT_EQ(first.guard_values, (std::vector<std::optional<Bytes>>{bytes("younger")}));
  EXPECT_FALSE(g.get(bytes("k")).values.at(0).has_value());
}

// What a lock says it was laid over is what a guard on the name would give: its changed_at, or the forget floor of a
// name forgotten. While a replica's store keeps no floors, it is written in the form every build reads.
TEST(GuardedSlots, ALockSaysWhatItWasLaidOverWhereEveryReplicaKeepsTheFloors) {
  for (const bool kept : {true, false}) {
    GuardedSlots g;
    const auto written = g.set(1, bytes("h"), bytes("one"));
    if (!kept) g.cluster.withdraw_advert(2, Agreement::stamps_advert(Cluster::space));
    g.younger_locks(bytes("h"));
    const auto intent = g.lock_on(1, bytes("h"));
    ASSERT_TRUE(intent);
    EXPECT_EQ(intent->base, kept ? std::optional(written.changed_at.at(0)) : std::nullopt);
    g.let_younger_go();
    EXPECT_TRUE(g.younger->committed) << g.younger->why;
  }
}

TEST(GuardedSlots, ALockOnAForgottenNameSaysTheForgetFloor) {
  GuardedSlots g;
  g.written_and_forgotten(bytes("h"));
  const auto floor = g.get(bytes("h")).changed_at.at(0);
  ASSERT_NE(floor, Ballot{});
  g.locked.clear();
  g.cluster.holding = [&](size_t from, size_t, net::MessageType) { return from == 1 && g.locked.contains(1); };
  g.begin(1, {g.part(0, {bytes("h")})}, "new", [](TxnOutcome) {}, [](std::string) {});
  g.world.run_until([&] { return g.locked.contains(1); }, 200'000);
  const auto intent = g.lock_on(0, bytes("h"));
  ASSERT_TRUE(intent);
  EXPECT_EQ(intent->base, std::optional(floor));
}

TEST(GuardedSlots, RefusedBeforeAnythingIsSentUnlessEveryGuardedSetChecksGuardsAndKeepsTheFloor) {
  for (const auto& advert : {Agreement::guards_advert(Cluster::space), Agreement::stamps_advert(Cluster::space)}) {
    GuardedSlots g;
    const auto written = g.set(1, bytes("h"), bytes("one"));
    g.cluster.withdraw_advert(2, advert);
    g.cluster.recording = true;
    const auto out = g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})});
    EXPECT_FALSE(out.committed);
    EXPECT_EQ(out.refused_part, 1u) << out.why;
    EXPECT_TRUE(g.cluster.crossed.empty());
  }
}

// Through the facade: names beginning 'a' in slot 0, any other in slot 1.
struct Facade : Guarding {
  uint64_t stamps = 1000;
  Registers registers{cluster.agreement(0), Cluster::space, cluster.time(), TxnClock{[this] { return ++stamps; }, 60'000},
                      [](std::span<const uint8_t> name, uint32_t) -> Slot { return name[0] == 'a' ? 0 : 1; }};
  Outcome change(const Name& name, std::vector<Guard> guards, std::string_view value) {
    std::optional<Outcome> out;
    registers.change(
        name, std::move(guards),
        [next = bytes(value)](std::optional<Bytes>) {
          Changed made;
          made.values = {next};
          return made;
        },
        5000ms, world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : Outcome{};
  }
  Outcome together(std::vector<Name> names, std::vector<Guard> guards) {
    std::optional<Outcome> out;
    std::optional<std::string> told;
    registers.transact(
        std::move(names), std::move(guards),
        [](std::span<const std::optional<Bytes>> current) {
          Changed made;
          for (size_t i = 0; i < current.size(); ++i) made.values.push_back(bytes("t" + std::to_string(i)));
          return made;
        },
        10000ms, world.io.get_executor(), [&](Outcome o) { out = std::move(o); }, [&](std::string why) { told = std::move(why); });
    world.run_until([&] { return out.has_value() && told.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : Outcome{};
  }
};

TEST(GuardedRegisters, ChangeHoldsOrFailsOnItsGuardWithTheValue) {
  Facade f;
  const auto first = f.change(bytes("ag"), {}, "one");
  ASSERT_TRUE(first.committed) << first.why;
  ASSERT_TRUE(f.change(bytes("ak"), {Guard{bytes("ag"), first.changed_at.at(0)}}, "v").committed);
  const auto second = f.change(bytes("ag"), {}, "two");
  const auto out = f.change(bytes("ak"), {Guard{bytes("ag"), first.changed_at.at(0)}}, "w");
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("two"));
  EXPECT_EQ(out.guard_changed_at.at(0), second.changed_at.at(0));
  EXPECT_EQ(f.get(bytes("ak")).values.at(0), bytes("v"));
}

TEST(GuardedRegisters, AChangesGuardInAnotherSlotOrAnyOnItsNameIsRefused) {
  Facade f;
  EXPECT_THROW(f.change(bytes("ak"), {Guard{bytes("bg"), Ballot{}}}, "v"), std::invalid_argument);
  EXPECT_THROW(f.change(bytes("ak"), {Guard{bytes("ak"), Ballot{}}}, "v"), std::invalid_argument);
  EXPECT_THROW(f.together({bytes("ak")}, {Guard{bytes("bg"), Ballot{}}, Guard{bytes("bg"), Ballot{}}}), std::invalid_argument);
  EXPECT_THROW(f.together({bytes("ak")}, {Guard{bytes("ak"), Ballot{}}}), std::invalid_argument);
}

// An abandoned intent on a guard's name, past its lifetime by the facade's clock, is aborted as a lock on the
// changed name is, so the guard fails on the abort's new changed_at rather than being held to the deadline.
TEST(GuardedRegisters, AnExpiredIntentOnAGuardIsAbortedAsALockIs) {
  Facade f;
  const auto read = f.set(slot, bytes("ag"), bytes("one"));
  f.intend(bytes("ag"), bytes("one"), TxnState::pending, std::nullopt, 100);
  const auto out = f.change(bytes("ak"), {Guard{bytes("ag"), read.changed_at.at(0)}}, "v");
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_held) << out.why;
  EXPECT_TRUE(out.guard_failed) << out.why;
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("one"));  // An orphan never holds a guard: told the abort's changed_at, the retry commits.
  ASSERT_EQ(out.guard_changed_at.size(), 1u);
  const auto again = f.change(bytes("ak"), {Guard{bytes("ag"), out.guard_changed_at[0]}}, "v");
  EXPECT_TRUE(again.committed) << again.why;
  EXPECT_EQ(f.get(bytes("ak")).values.at(0), bytes("v"));
}

// The same, saying it was laid over the guarded version: the change goes through the first time.
TEST(GuardedRegisters, AnExpiredIntentLaidOverTheGuardedVersionFailsNoGuard) {
  Facade f;
  const auto read = f.set(slot, bytes("ag"), bytes("one"));
  f.intend(bytes("ag"), bytes("one"), TxnState::pending, std::nullopt, 100, 50, read.changed_at.at(0));
  const auto out = f.change(bytes("ak"), {Guard{bytes("ag"), read.changed_at.at(0)}}, "v");
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(f.get(bytes("ak")).values.at(0), bytes("v"));
}

// The guards' slot is given second: its part goes first, and every value still lands on its own name.
TEST(GuardedRegisters, TransactPutsTheGuardsSlotFirstAndKeepsTheOrder) {
  Facade f;
  const auto written = f.change(bytes("ag"), {}, "one");
  const auto out = f.together({bytes("bk"), bytes("ak")}, {Guard{bytes("ag"), written.changed_at.at(0)}});
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_EQ(out.values.size(), 2u);
  EXPECT_EQ(out.values[0], bytes("t0"));
  EXPECT_EQ(out.values[1], bytes("t1"));
  EXPECT_EQ(f.get_at(1, bytes("bk")).values.at(0), bytes("t0"));
  EXPECT_EQ(f.get(bytes("ak")).values.at(0), bytes("t1"));
  f.change(bytes("ag"), {}, "two");
  const auto stale = f.together({bytes("bk"), bytes("ak")}, {Guard{bytes("ag"), written.changed_at.at(0)}});
  EXPECT_FALSE(stale.committed);
  EXPECT_TRUE(stale.guard_failed) << stale.why;
  EXPECT_EQ(stale.guard_values.at(0), bytes("two"));
  EXPECT_EQ(f.get_at(1, bytes("bk")).values.at(0), bytes("t0"));
}

TEST(GuardedRegisters, TransactTakesGuardsInAnySlotsAndTellsThemInTheOrderGiven) {
  Facade f;
  const auto a = f.change(bytes("ag"), {}, "a one");
  const auto b = f.change(bytes("bg"), {}, "b one");
  // Slot 0 and slot 1 in turn, so neither part's order is the caller's.
  const std::vector guards{Guard{bytes("bg"), b.changed_at.at(0)}, Guard{bytes("ag"), a.changed_at.at(0)}, Guard{bytes("bh"), Ballot{}}};
  ASSERT_TRUE(f.together({bytes("ak")}, guards).committed);
  EXPECT_EQ(f.get(bytes("ak")).values.at(0), bytes("t0"));
  const auto since = f.change(bytes("ag"), {}, "a two");
  const auto stale = f.together({bytes("bk")}, guards);
  EXPECT_FALSE(stale.committed);
  EXPECT_TRUE(stale.guard_failed) << stale.why;
  EXPECT_EQ(stale.guard_values, (std::vector<std::optional<Bytes>>{bytes("b one"), bytes("a two"), std::nullopt}));
  EXPECT_EQ(stale.guard_changed_at, (std::vector<Ballot>{b.changed_at.at(0), since.changed_at.at(0), Ballot{}}));
  EXPECT_FALSE(f.get_at(1, bytes("bk")).values.at(0).has_value());
}

TEST(GuardedRegisters, TransactOfGuardsAloneSaysWhetherAllHoldTogether) {
  Facade f;
  const auto a = f.change(bytes("ag"), {}, "one");
  const std::vector guards{Guard{bytes("ag"), a.changed_at.at(0)}, Guard{bytes("bg"), Ballot{}}};
  const auto held = f.together({}, guards);
  EXPECT_TRUE(held.committed) << held.why;
  EXPECT_TRUE(held.values.empty());
  f.change(bytes("bg"), {}, "two");
  EXPECT_TRUE(f.together({}, guards).guard_failed);
  EXPECT_FALSE(f.together({}, {}).committed);
}

// How a guarded transaction that did not commit ended, by type (TxnOutcome::ended, 0.16.0). Each ending is forced as
// the test above that it is taken from forces it.

// A guard that had changed, in the record's slot or in another: nothing is written, and begun again with what the
// guards now are it may commit.
TEST(GuardedEnded, AGuardThatFailedSaysAborted) {
  Guarding g;
  const auto first = g.set(slot, bytes("g"), bytes("one"));
  g.set(slot, bytes("g"), bytes("two"));
  g.set(1, bytes("m"), bytes("m0"));
  const auto out = g.transact({Guard{bytes("g"), first.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::aborted);

  GuardedSlots s;
  const auto held = s.set(0, bytes("g"), bytes("g0"));
  const auto watched = s.set(2, bytes("w"), bytes("one"));
  s.set(2, bytes("w"), bytes("two"));
  const auto elsewhere = s.run({s.part(0, {bytes("k")}, {Guard{bytes("g"), held.changed_at.at(0)}}), s.part(1, {bytes("m")}),
                                s.part(2, {}, {Guard{bytes("w"), watched.changed_at.at(0)}})});
  EXPECT_FALSE(elsewhere.committed);
  EXPECT_FALSE(elsewhere.unknown);
  EXPECT_TRUE(elsewhere.guard_failed) << elsewhere.why;
  EXPECT_EQ(elsewhere.ended, TxnEnded::aborted);
}

// A guard's name held by an older live transaction's intent, checked in the commit's round or in a round before it.
TEST(GuardedEnded, AGuardThatIsHeldSaysAborted) {
  for (const bool one_slot : {false, true}) {
    SCOPED_TRACE(one_slot);
    GuardedSlots g;
    const auto read = g.set(0, bytes("g"), bytes("one"));
    g.intend(bytes("g"), bytes("one"), TxnState::pending, std::nullopt, UINT64_MAX, 50, read.changed_at.at(0));
    const std::vector guards{Guard{bytes("g"), read.changed_at.at(0)}};
    const auto out = g.run(one_slot ? std::vector{g.part(0, {bytes("k")}, guards)} : std::vector{g.part(1, {bytes("m")}), g.part(0, {}, guards)});
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown);
    EXPECT_TRUE(out.guard_held) << out.why;
    EXPECT_EQ(out.ended, TxnEnded::aborted);
  }
}

// A guarded slot none of whose other replicas answers: the guards are not known to hold or to have failed.
TEST(GuardedEnded, AGuardThatCouldNotBeCheckedSaysUnreached) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.cluster.holding = [&g](size_t from, size_t, net::MessageType) { return from == 0 && g.computed; };
  std::optional<TxnOutcome> out;
  g.begin(0, {g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})}, "new", [&](TxnOutcome o) { out = std::move(o); }, {});
  g.world.run_until([&] { return out.has_value(); }, 20'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_FALSE(out->guard_failed);
  EXPECT_FALSE(out->guard_held);
  EXPECT_EQ(out->ended, TxnEnded::unreached) << out->why;
}

// A replica of a guarded set does not publish that it checks guards, at the start or by the time of the commit: the
// transaction is as good as it was, and it is the cluster that cannot yet take it.
TEST(GuardedEnded, AReplicaThatDoesNotCheckGuardsSaysUnreached) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  g.cluster.withdraw_advert(1, Agreement::guards_advert(Cluster::space));
  const auto out = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.refused_part, 0u);
  EXPECT_NE(out.why.find("checks guards"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::unreached);

  // Withdrawn once every lock is laid: the commit's own gate refuses it, and no accept of it is sent.
  Guarding late;
  const auto read = late.set(slot, bytes("g"), bytes("one"));
  TxnPart first{slot, late.cluster.genesis().nodes, Cluster::genesis_version, {bytes("k")}};
  first.guards = {Guard{bytes("g"), read.changed_at.at(0)}};
  std::optional<TxnOutcome> refused;
  std::optional<std::string> resolved;
  late.cluster.agreement(0).transact(
      Cluster::space, {first, TxnPart{1, late.cluster.genesis().nodes, Cluster::genesis_version, {bytes("m")}}}, {[&late] { return ++late.clock; }, 60'000},
      [&late](const auto&) {
        late.cluster.withdraw_advert(2, Agreement::guards_advert(Cluster::space));
        return TxnChanged{{{bytes("tk")}, {bytes("tm")}}, bytes("r"), false};
      },
      10000ms, late.world.io.get_executor(), [&](TxnOutcome o) { refused = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  late.world.run_until([&] { return refused.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(refused);
  EXPECT_FALSE(refused->committed);
  EXPECT_FALSE(refused->unknown) << refused->why;
  EXPECT_FALSE(refused->guard_failed);
  EXPECT_FALSE(refused->guard_held);
  EXPECT_NE(refused->why.find("the commit was refused"), std::string::npos) << refused->why;
  EXPECT_EQ(refused->ended, TxnEnded::unreached);
}

// Its node's clock gives no stamp to commit at.
TEST(GuardedEnded, OneWithNoStampToCommitAtSaysUnreached) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  std::optional<TxnOutcome> out;
  std::optional<std::string> settled;
  g.cluster.agreement(0).transact(
      Cluster::space, {g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})},
      {[&g]() -> uint64_t {
         if (g.computed) throw std::runtime_error("the clock is out of bounds");
         return ++g.clock;
       },
       60'000},
      [&g](const auto&) {
        g.computed = true;
        return TxnChanged{{{bytes("new")}, {}}, {}, false};
      },
      10000ms, g.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { settled = std::move(why); });
  g.world.run_until([&] { return out && settled; }, 8'000'000);
  ASSERT_TRUE(out && settled);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_NE(out->why.find("there is no stamp to commit at"), std::string::npos) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::unreached);
}

// A guarded slot whose stamp floor is the largest stamp: no stamp is above it, now or later.
TEST(GuardedEnded, AGuardedSlotAtTheLargestStampSaysRefused) {
  GuardedSlots g;
  const auto written = g.set(1, bytes("h"), bytes("one"));
  g.raise(UINT64_MAX);
  const auto out = g.run({g.part(0, {bytes("k")}), g.part(1, {}, {Guard{bytes("h"), written.changed_at.at(0)}})});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("largest stamp"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::refused);
}

// Through the facade: guards alone that hold commit and say no kind, and one that had changed says aborted.
TEST(GuardedEnded, TheFacadeCarriesAGuardedTransactionsKind) {
  Facade f;
  const auto a = f.change(bytes("ag"), {}, "one");
  const std::vector guards{Guard{bytes("ag"), a.changed_at.at(0)}, Guard{bytes("bg"), Ballot{}}};
  const auto held = f.together({}, guards);
  ASSERT_TRUE(held.committed) << held.why;
  EXPECT_EQ(held.ended, TxnEnded::none);
  f.change(bytes("bg"), {}, "two");
  const auto failed = f.together({}, guards);
  EXPECT_FALSE(failed.committed);
  EXPECT_TRUE(failed.guard_failed) << failed.why;
  EXPECT_EQ(failed.ended, TxnEnded::aborted);
  const auto empty = f.together({}, {});
  EXPECT_FALSE(empty.committed);
  EXPECT_EQ(empty.ended, TxnEnded::refused) << empty.why;
}

// Who said what for a guarded transaction (TxnOutcome::accepted, refused and silent, 0.16.0). One that writes has its
// record's round. One of guards alone writes no record, so its evidence is its checks', one round in each guarded
// slot, taken together.

// The three lists as one, in order: equal to a set's nodes in order, each node is in exactly one of them.
template <typename Told>
std::vector<identity::NodeId> all_said(const Told& out) {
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

// Whichever way a writing transaction's guards are checked, in its commit's own round or in a round before it, the
// lists are those of the round that decided its record.
TEST(GuardedEvidence, AGuardedOneThatWritesNamesItsRecordsRound) {
  Guarding g;
  const auto written = g.set(slot, bytes("g"), bytes("one"));
  const auto in_round = g.transact({Guard{bytes("g"), written.changed_at.at(0)}});
  ASSERT_TRUE(in_round.committed) << in_round.why;
  EXPECT_GE(in_round.accepted.size(), g.cluster.genesis().majority());
  EXPECT_EQ(all_said(in_round), in_order(g.cluster.genesis().nodes));

  GuardedSlots s;
  const auto elsewhere = s.set(1, bytes("h"), bytes("one"));
  const auto before = s.run({s.part(0, {bytes("k")}), s.part(1, {}, {Guard{bytes("h"), elsewhere.changed_at.at(0)}})});
  ASSERT_TRUE(before.committed) << before.why;
  EXPECT_GE(before.accepted.size(), s.cluster.genesis().majority());
  EXPECT_EQ(all_said(before), in_order(s.cluster.genesis().nodes));
}

// One guarded slot, one check: a majority of its set took it, and every replica of the set is told once.
TEST(GuardedEvidence, GuardsAloneInOneSlotNameAMajorityOfItsSet) {
  GuardedSlots g;
  const auto one = g.set(0, bytes("g"), bytes("one"));
  const auto out = g.run({g.part(0, {}, {Guard{bytes("g"), one.changed_at.at(0)}})});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_GE(out.accepted.size(), g.cluster.genesis().majority());
  EXPECT_EQ(all_said(out), in_order(g.cluster.genesis().nodes));
}

// Two guarded slots, two checks: the lists span both, each node told once and each list in order. A node is told as
// having accepted only if it took both checks, and two majorities of one set of three share a node at least.
TEST(GuardedEvidence, GuardsAloneInTwoSlotsNameEveryReplicaAskedOnce) {
  GuardedSlots g;
  const auto one = g.set(0, bytes("g"), bytes("one"));
  const auto two = g.set(1, bytes("h"), bytes("two"));
  const auto out = g.run({g.part(0, {}, {Guard{bytes("g"), one.changed_at.at(0)}}), g.part(1, {}, {Guard{bytes("h"), two.changed_at.at(0)}})});
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.accepted.empty());
  for (const auto* list : {&out.accepted, &out.refused, &out.silent}) EXPECT_TRUE(std::is_sorted(list->begin(), list->end()));
  EXPECT_EQ(all_said(out), in_order(g.cluster.genesis().nodes));
}

// A guard that had changed aborts it, in the commit's round or in a check before it: no round decided anything, and
// nobody is named.
TEST(GuardedEvidence, OneWhoseGuardFailedNamesNobody) {
  Guarding g;
  const auto first = g.set(slot, bytes("g"), bytes("one"));
  g.set(slot, bytes("g"), bytes("two"));
  const auto out = g.transact({Guard{bytes("g"), first.changed_at.at(0)}});
  ASSERT_TRUE(out.guard_failed) << out.why;
  EXPECT_TRUE(all_said(out).empty());

  GuardedSlots s;
  const auto one = s.set(0, bytes("g"), bytes("one"));
  s.set(0, bytes("g"), bytes("two"));
  const auto alone = s.run({s.part(0, {}, {Guard{bytes("g"), one.changed_at.at(0)}})});
  ASSERT_TRUE(alone.guard_failed) << alone.why;
  EXPECT_TRUE(all_said(alone).empty());
}

// Through the facade, guards alone: Outcome's own lists carry the checks'.
TEST(GuardedEvidence, TheFacadeCarriesTheChecksOfGuardsAlone) {
  Facade f;
  const auto a = f.change(bytes("ag"), {}, "one");
  const auto held = f.together({}, {Guard{bytes("ag"), a.changed_at.at(0)}, Guard{bytes("bg"), Ballot{}}});
  ASSERT_TRUE(held.committed) << held.why;
  EXPECT_FALSE(held.accepted.empty());
  EXPECT_EQ(all_said(held), in_order(f.cluster.genesis().nodes));
}

}  // namespace
}  // namespace dannan::agree
