//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Atomic commit taken a step at a time (TODO/2026-11-29-atomic-commit.md): a hosted system begins a
// transaction, lays its intents itself, and ends it; its resolver is told what became of every slot.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <stdexcept>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;
using Transaction = Agreement::Transaction;

// What a resolver was asked.
struct Asked {
  Slot slot = 0;
  TxnId id;
  TxnState state = TxnState::pending;
  uint64_t stamp = 0;
};

struct Step {
  static constexpr uint64_t lifetime = 60'000;
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;
  std::vector<Asked> asked;
  explicit Step(uint64_t seed, size_t nodes = 3) : world(seed), cluster(world, nodes, NetworkFaults{}) {}

  // The hosted system's: notes what it is asked, and answers `why`.
  Agreement::Resolver resolver(std::string why = {}) {
    return [this, why = std::move(why)](Slot slot, const TxnId& id, TxnState state, uint64_t stamp, std::function<void(std::string)> done) {
      asked.push_back({slot, id, state, stamp});
      done(why);
    };
  }
  // One that never answers.
  Agreement::Resolver silent() {
    return [this](Slot slot, const TxnId& id, TxnState state, uint64_t stamp, const std::function<void(std::string)>&) {
      asked.push_back({slot, id, state, stamp});
    };
  }
  // The slots asked about, sorted; every one for `id`, in `state` and at `stamp`.
  std::vector<Slot> slots(const TxnId& id, TxnState state, uint64_t stamp) const {
    std::vector<Slot> out;
    for (const auto& one : asked) {
      EXPECT_EQ(one.id, id);
      EXPECT_EQ(one.state, state);
      EXPECT_EQ(one.stamp, stamp);
      out.push_back(one.slot);
    }
    std::sort(out.begin(), out.end());
    return out;
  }

  Agreement::TxnOptions options() {
    return {[this] { return ++clock; }, lifetime};
  }
  // Begun by node 0, its record in slot 2.
  std::pair<std::shared_ptr<Transaction>, Outcome> begin(Slot slot = 2, std::optional<std::vector<identity::NodeId>> replicas = {}) {
    std::optional<std::pair<std::shared_ptr<Transaction>, Outcome>> out;
    cluster.agreement(0).txn_begin(Cluster::space, slot, replicas ? *replicas : cluster.genesis().nodes, Cluster::genesis_version, options(), 5000ms,
                                   world.io.get_executor(), [&](std::shared_ptr<Transaction> txn, Outcome o) { out.emplace(std::move(txn), std::move(o)); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out);
    return out ? std::move(*out) : std::pair<std::shared_ptr<Transaction>, Outcome>{};
  }
  std::pair<TxnOutcome, std::string> commit(Transaction& txn, std::vector<Slot> slots, Agreement::Resolver with, uint64_t after = 0) {
    std::optional<TxnOutcome> out;
    std::optional<std::string> resolved;
    txn.commit(
        std::move(slots), after, std::move(with), 5000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); },
        [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && resolved);
    return {out ? *out : TxnOutcome{}, resolved ? *resolved : std::string("never")};
  }
  std::string abort(Transaction& txn, std::vector<Slot> slots, Agreement::Resolver with) {
    std::optional<std::string> resolved;
    txn.abort(std::move(slots), std::move(with), world.io.get_executor(), [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(resolved);
    return resolved ? *resolved : std::string("never");
  }

  // A transaction's record as node `at` reads it on `set`; none: cleared, or never there.
  std::optional<TxnRecord> record(const TxnId& id, Slot slot = 2, std::optional<ReplicaSet> set = {}, size_t at = 1) {
    if (!set) set = cluster.genesis();
    std::optional<Outcome> out;
    cluster.agreement(at).read(Cluster::space, slot, {record_name(id)}, set->nodes, set->version, {}, 5000ms, world.io.get_executor(),
                               [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    if (!out || !out->committed || !out->values.at(0)) return std::nullopt;
    return decode_record(*out->values[0]);
  }
  // Another aborts it, whatever its expiry.
  void revoke(const TxnId& id) {
    std::optional<TxnState> state;
    cluster.agreement(1).txn_revoke(Cluster::space, Intent{id, 2, std::nullopt}, cluster.genesis().nodes, Cluster::genesis_version, 5000ms,
                                    world.io.get_executor(), [&](std::optional<TxnState> s, TxnRecord, Outcome) { state = s; });
    world.run_until([&] { return state.has_value(); }, 4'000'000);
    EXPECT_EQ(state, TxnState::aborted);
  }
  ReplicaSet move(Slot slot, std::vector<identity::NodeId> nodes) {
    const auto to = ReplicaSet::of(std::move(nodes), Cluster::genesis_version + 1);
    std::optional<Outcome> out;
    cluster.agreement(1).transfer(Cluster::space, slot, cluster.genesis().nodes, Cluster::genesis_version, to.nodes, to.version, 5000ms,
                                  world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return to;
  }
  // The hosted system's own change of its row in `slot`, by node `at`, asking for the slot's stamp floor or raising it.
  Outcome row(size_t at, Slot slot, uint8_t value, std::optional<uint64_t> raise) {
    std::optional<Outcome> out;
    cluster.agreement(at).change(
        Cluster::space, slot, {Name{'r', 'o', 'w'}}, cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const std::optional<Bytes>>) { return Changed{{Bytes{value}}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); }, raise);
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  // A snapshot reader's raise (0.16.0): an identity change of `name` in `slot` by node `at`, raising the slot's floor to `stamp`.
  Outcome snapshot(size_t at, Slot slot, Name name, uint64_t stamp) {
    std::optional<Outcome> out;
    cluster.agreement(at).change(
        Cluster::space, slot, {std::move(name)}, cluster.genesis().nodes, Cluster::genesis_version,
        [](std::span<const std::optional<Bytes>> current) { return Changed{{current.begin(), current.end()}, {}, {}, false}; }, {}, 5000ms,
        world.io.get_executor(), [&](Outcome o) { out = std::move(o); }, stamp);
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  // A register transaction by node `at` writing `name` in `slot`.
  TxnOutcome transact(size_t at, Slot slot, Name name) {
    std::optional<TxnOutcome> out;
    std::optional<std::string> resolved;
    cluster.agreement(at).transact(
        Cluster::space, {TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, {std::move(name)}}}, options(),
        [](const std::vector<std::vector<std::optional<Bytes>>>&) {
          TxnChanged made;
          made.values = {{Bytes{9}}};
          return made;
        },
        5000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && resolved);
    return out ? *out : TxnOutcome{};
  }
  struct Finished {
    std::optional<TxnState> state;
    Outcome out;
  };
  // Finished by node 1, which met an intent of it in `slot` that is not a register's.
  Finished finish(const TxnId& id, Slot slot, Agreement::Resolver with, uint64_t now) {
    std::optional<Finished> out;
    cluster.agreement(1).txn_finish(
        Cluster::space, Intent{id, 2, std::nullopt}, TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, {}}, {}, now, 5000ms,
        world.io.get_executor(), [&](std::optional<TxnState> state, TxnRecord, Outcome o) { out = Finished{state, std::move(o)}; }, std::move(with));
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out);
    return out ? std::move(*out) : Finished{};
  }
  // Committed over slots 0 and 1 by node 0, which dies before either is resolved.
  std::pair<TxnId, uint64_t> orphan() {
    const auto txn = begin().first;
    if (!txn) return {};
    std::optional<TxnOutcome> out;
    txn->commit({0, 1}, 0, silent(), 5000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value() && asked.size() == 2; }, 8'000'000);
    EXPECT_TRUE(out && out->committed);
    cluster.crash(0);
    asked.clear();
    return {txn->id(), out ? out->commit_stamp : 0};
  }
};

using Moved = std::vector<std::pair<Slot, ReplicaSet>>;

// The record is there, pending, before the caller may lay an intent; then one decision, every slot given
// resolved by it once, one whose intents never arrived included, and nothing left.
TEST(Stepwise, ACommitResolvesEverySlotByItsStampAndClearsTheRecord) {
  Step t(501);
  const auto [txn, begun] = t.begin();
  ASSERT_TRUE(txn) << begun.why;
  EXPECT_TRUE(begun.committed);
  EXPECT_EQ(txn->record_slot(), 2u);
  EXPECT_EQ(txn->id().stamp(), t.clock);
  const auto pending = t.record(txn->id());
  ASSERT_TRUE(pending);
  EXPECT_EQ(pending->state, TxnState::pending);
  EXPECT_EQ(pending->expiry_stamp, txn->id().stamp() + Step::lifetime);

  const auto [out, resolved] = t.commit(*txn, {0, 1, 3}, t.resolver(), 5'000'000);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.id, txn->id());
  EXPECT_GT(out.commit_stamp, 5'000'000u);
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.slots(txn->id(), TxnState::committed, out.commit_stamp), (std::vector<Slot>{0, 1, 3}));
  EXPECT_FALSE(t.record(txn->id()));
}

// A system that lays its own intents: its lock's change is told the floor, and its resolving change raises it, so
// the second to write a row commits above the first, though its node's clock and `after` know nothing of it.
TEST(Stepwise, ALockIsToldTheStampOfTheTransactionThatResolvedTheRowBefore) {
  Step t(512);
  const auto first = t.begin().first;
  ASSERT_TRUE(first);
  const auto locked = t.row(0, 0, 1, 0);
  ASSERT_TRUE(locked.stamp_floor);
  EXPECT_EQ(*locked.stamp_floor, 0u);
  const auto committed = t.commit(*first, {0}, t.resolver(), 5'000'000).first;
  ASSERT_TRUE(committed.committed) << committed.why;
  t.row(0, 0, 2, committed.commit_stamp);

  t.asked.clear();
  const auto second = t.begin().first;
  ASSERT_TRUE(second);
  const auto told = t.row(1, 0, 3, 0);
  ASSERT_TRUE(told.stamp_floor);
  EXPECT_GE(*told.stamp_floor, committed.commit_stamp);
  const auto later = t.commit(*second, {0}, t.resolver(), *told.stamp_floor).first;
  ASSERT_TRUE(later.committed) << later.why;
  EXPECT_GT(later.commit_stamp, committed.commit_stamp);
}

// The same on one round, the fast path's, for both the raise and the question; and nothing told where nothing was asked.
TEST(Stepwise, TheFastPathRaisesAndTellsTheFloorToo) {
  Step t(513);
  EXPECT_FALSE(t.row(0, 0, 1, std::nullopt).stamp_floor);
  const auto raised = t.row(0, 0, 2, 7'000'000);
  EXPECT_TRUE(raised.fast);
  const auto told = t.row(0, 0, 3, 0);
  EXPECT_TRUE(told.fast);
  ASSERT_TRUE(told.stamp_floor);
  EXPECT_EQ(*told.stamp_floor, 7'000'000u);
  EXPECT_EQ(t.row(1, 0, 4, 0).stamp_floor, 7'000'000u);
}

// And of a row changed by a delta, with no value sent.
TEST(Stepwise, ADeltaChangeRaisesTheFloorAndIsToldIt) {
  Step t(515);
  t.row(0, 0, 1, std::nullopt);
  const auto delta = [&](uint8_t value, uint64_t raise) {
    std::optional<Outcome> out;
    t.cluster.agreement(1).change_deltas(
        Cluster::space, 0, {Name{'r', 'o', 'w'}}, t.cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const Base>) { return Deltas{{Bytes{value}}, {}, false}; }, 5000ms, t.world.io.get_executor(), [&](Outcome o) { out = std::move(o); },
        raise);
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? out->stamp_floor : std::nullopt;
  };
  EXPECT_EQ(delta(2, 7'000'000), 7'000'000u);
  EXPECT_EQ(delta(3, 0), 7'000'000u);
}

// A snapshot read at S raises its slot's floor to S by an identity change of a name of its own (0.16.0, a guarantee): every
// transaction that commits in the slot after it stamps above S, whatever the deciding node's clock says. Every clock here is
// far behind S, and nothing but the floor tells a transaction of S.
constexpr uint64_t snapshot_at = 7'000'000;
const Name snapshot_name{'s', 'n', 'a', 'p'};

TEST(SnapshotRaise, ALaterTransactionThatLaysItsOwnIntentsCommitsAbove) {
  Step t(517);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  ASSERT_LT(t.clock, snapshot_at);
  const auto locked = t.row(1, 0, 1, 0);
  ASSERT_TRUE(locked.stamp_floor);
  EXPECT_GE(*locked.stamp_floor, snapshot_at);
  const auto committed = t.commit(*txn, {0}, t.resolver(), locked.stamp_floor.value_or(0)).first;
  ASSERT_TRUE(committed.committed) << committed.why;
  EXPECT_GT(committed.commit_stamp, snapshot_at);
}

TEST(SnapshotRaise, ALaterRegisterTransactionCommitsAbove) {
  Step t(518);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  for (size_t at = 0; at < 3; ++at) {
    SCOPED_TRACE(at);
    const auto out = t.transact(at, 0, Name{'k', static_cast<uint8_t>('0' + at)});
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_LT(out.id.stamp(), snapshot_at);
    EXPECT_GT(out.commit_stamp, snapshot_at);
  }
}

// A lock taken on one round, by a node that reserved its name before the snapshot: the snapshot's prepare was of
// another name, so it took no reservation away, and the lock's accept is told the floor all the same.
TEST(SnapshotRaise, ALockOnTheFastPathIsToldIt) {
  Step t(519);
  t.row(1, 0, 1, 0);
  ASSERT_TRUE(t.row(1, 0, 2, 0).fast);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  const auto locked = t.row(1, 0, 3, 0);
  EXPECT_TRUE(locked.fast);
  ASSERT_TRUE(locked.stamp_floor);
  EXPECT_GE(*locked.stamp_floor, snapshot_at);
  const auto committed = t.commit(*txn, {0}, t.resolver(), locked.stamp_floor.value_or(0)).first;
  ASSERT_TRUE(committed.committed) << committed.why;
  EXPECT_GT(committed.commit_stamp, snapshot_at);
}

// The floor only rises: a raise below it changes nothing and is no error, and the floor is told as it stands.
TEST(SnapshotRaise, ARaiseBelowTheFloorIsASilentNoOp) {
  Step t(520);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  const auto lower = t.snapshot(1, 0, snapshot_name, snapshot_at - 1);
  ASSERT_TRUE(lower.committed) << lower.why;
  EXPECT_EQ(lower.stamp_floor, snapshot_at);
  EXPECT_EQ(t.row(0, 0, 1, 0).stamp_floor, snapshot_at);
}

// A stamped change (0.16.0, Kvasir's) writes the stamp it was handed, so a reader sees which change it holds.
const Name row_name{'r', 'o', 'w'};

Bytes stamp_bytes(uint64_t stamp) {
  Bytes out(8);
  for (size_t i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(stamp >> (8 * (7 - i)));
  return out;
}

uint64_t stamp_of(const std::optional<Bytes>& value) {
  EXPECT_TRUE(value && value->size() == 8);
  uint64_t out = 0;
  if (value && value->size() == 8)
    for (const auto byte : *value) out = out << 8 | byte;
  return out;
}

// Node `at`'s stamped change of the row in slot 0, its clock at `now`.
Outcome stamped(Step& t, size_t at, uint64_t now, bool repeatable = false, std::chrono::milliseconds deadline = 5000ms) {
  std::optional<Outcome> out;
  t.cluster.agreement(at).change_stamped(
      Cluster::space, 0, {row_name}, t.cluster.genesis().nodes, Cluster::genesis_version,
      [repeatable](std::span<const std::optional<Bytes>>, uint64_t stamp) { return Changed{{stamp_bytes(stamp)}, {}, {}, repeatable}; }, [now] { return now; },
      deadline, t.world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  EXPECT_TRUE(out);
  return out ? *out : Outcome{};
}

// The row as node `at` reads it, strictly.
std::optional<Bytes> read_row(Step& t, size_t at) {
  std::optional<Outcome> out;
  t.cluster.agreement(at).read(Cluster::space, 0, {row_name}, t.cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, t.world.io.get_executor(),
                               [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 4'000'000);
  EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
  return out && out->committed ? out->values.at(0) : std::nullopt;
}

// Node 0 alone, every link to and from it broken.
void isolate_first(Step& t) {
  for (size_t other = 1; other < 3; ++other) {
    t.cluster.block(0, other);
    t.cluster.block(other, 0);
  }
}

// A deciding node whose clock is behind a raise of another name of the slot stamps above it.
TEST(StampedChange, IsStampedAboveTheFloorWhereTheClockIsBehindIt) {
  Step t(521);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  const auto out = stamped(t, 1, 1'000'000);
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_TRUE(out.stamp);
  EXPECT_GT(*out.stamp, snapshot_at);
  ASSERT_EQ(out.values.size(), 1u);
  EXPECT_EQ(stamp_of(out.values[0]), *out.stamp);
}

// Where the clock is ahead of the floor, its stamp is the clock's, and the floor is raised to it.
TEST(StampedChange, TakesTheClocksStampAndRaisesTheFloorToIt) {
  Step t(522);
  const auto out = stamped(t, 1, 9'000'000);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.stamp, 9'000'000u);
  EXPECT_EQ(stamp_of(read_row(t, 2)), 9'000'000u);
  EXPECT_EQ(t.row(0, 0, 1, 0).stamp_floor, 9'000'000u);
}

// On one round: the node reserved the row before a raise of another name, whose prepare took no reservation away, so only
// the accept can find the floor. Each acceptor refuses it at the floor, and the change is made again above.
TEST(StampedChange, OnTheFastPathIsRefusedAtTheFloorAndMadeAgainAbove) {
  Step t(523);
  ASSERT_TRUE(stamped(t, 1, 1'000'000).committed);
  ASSERT_TRUE(stamped(t, 1, 2'000'000).fast);
  ASSERT_TRUE(t.snapshot(2, 0, snapshot_name, snapshot_at).committed);
  const auto out = stamped(t, 1, 3'000'000);
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_TRUE(out.stamp);
  EXPECT_GT(*out.stamp, snapshot_at);
  EXPECT_GE(out.attempts, 2u);
  EXPECT_EQ(stamp_of(read_row(t, 0)), *out.stamp);
}

// Made again, a change would be made under another stamp.
TEST(StampedChange, ARepeatableChangeIsRefused) {
  Step t(524);
  const auto out = stamped(t, 1, 1'000'000, true);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_FALSE(out.why.empty());
}

// The guarantee's scope (the coordinating session, 2026-12-23): a raise orders only changes of its own name. A stamped change
// taken only by its proposer's acceptor, then a raise of another name that reached a majority without it, then a proposer
// that adopts the change: it commits as it was taken, below the raise.
TEST(StampedChange, AdoptedAfterARaiseOfAnotherNameIsNotOrderedByIt) {
  Step t(525);
  ASSERT_TRUE(stamped(t, 0, 1'000'000).committed);
  ASSERT_TRUE(stamped(t, 0, 2'000'000).fast);
  t.cluster.block(0, 1);
  t.cluster.block(0, 2);
  ASSERT_FALSE(stamped(t, 0, 3'000'000, false, 1000ms).committed);
  isolate_first(t);
  const auto raised = t.snapshot(2, 0, snapshot_name, snapshot_at);
  ASSERT_TRUE(raised.committed) << raised.why;
  EXPECT_EQ(raised.stamp_floor, snapshot_at);
  t.cluster.unblock_all();
  t.cluster.crash(2);
  EXPECT_EQ(stamp_of(read_row(t, 1)), 3'000'000u) << "adopted as its proposer's acceptor took it";
  static_assert(3'000'000 < snapshot_at, "below the raise");
}

// The same, the raise made on the row itself: it adopts the change first, so its snapshot holds it.
TEST(StampedChange, AdoptedByARaiseOfItsOwnNameIsInTheSnapshot) {
  Step t(526);
  ASSERT_TRUE(stamped(t, 0, 1'000'000).committed);
  ASSERT_TRUE(stamped(t, 0, 2'000'000).fast);
  t.cluster.block(0, 1);
  t.cluster.block(0, 2);
  ASSERT_FALSE(stamped(t, 0, 3'000'000, false, 1000ms).committed);
  t.cluster.unblock_all();
  t.cluster.crash(2);
  const auto raised = t.snapshot(1, 0, row_name, snapshot_at);
  ASSERT_TRUE(raised.committed) << raised.why;
  ASSERT_EQ(raised.values.size(), 1u);
  EXPECT_EQ(stamp_of(raised.values[0]), 3'000'000u) << "the raise holds the change, ordered first";
  EXPECT_EQ(raised.values[0], read_row(t, 0));
  EXPECT_EQ(t.row(1, 0, 1, 0).stamp_floor, snapshot_at);
}

TEST(Stepwise, NoFloorIsToldWhileAReplicasStoreKeepsNone) {
  Step t(514);
  t.cluster.withdraw_advert(2, Agreement::stamps_advert(Cluster::space));
  EXPECT_FALSE(t.row(0, 0, 1, 7'000'000).stamp_floor);
}

// A floor goes with its slot. Four nodes, the first three the genesis set; slot 0's floor is `floor`, if not zero.
struct FloorMove {
  static constexpr uint64_t floor = 7'000'000;
  World world{516};
  Cluster cluster{world, 4, NetworkFaults{}, true, 3};
  ReplicaSet to = ReplicaSet::of(cluster.ids({0, 1, 3}), Cluster::genesis_version + 1);
  std::string advert = Agreement::stamps_advert(Cluster::space);

  std::optional<Outcome> out;
  size_t asked = 0;
  // The last call's answer alone: one of a call whose node died says nothing of it.
  std::function<void(Outcome)> done() {
    out.reset();
    return [this, mine = ++asked](Outcome o) {
      if (mine == asked) out = std::move(o);
    };
  }
  Outcome ended() {
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out);
    return out ? *out : Outcome{};
  }
  Outcome write(size_t at, std::optional<uint64_t> raise) { return write(at, raise, cluster.genesis()); }
  Outcome write(size_t at, std::optional<uint64_t> raise, const ReplicaSet& set) {
    cluster.agreement(at).change(
        Cluster::space, 0, {Name{'r', 'o', 'w'}}, set.nodes, set.version,
        [](std::span<const std::optional<Bytes>>) { return Changed{{Bytes{1}}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(), done(), raise);
    return ended();
  }
  void begin_move(size_t at) {
    cluster.agreement(at).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, to.nodes, to.version, 5000ms, world.io.get_executor(),
                                   done());
  }
  Outcome move(size_t at) {
    begin_move(at);
    return ended();
  }
  uint64_t floor_at(size_t i) { return cluster.store(i).slot(0).value_or(SlotState{}).stamp_floor; }
  bool answered(size_t by, net::MessageType type) const {
    return std::any_of(cluster.crossed.begin(), cluster.crossed.end(), [&](const auto& each) { return each.to == by && each.type == type; });
  }
  // Whether `by` has answered an accept that it took.
  bool accept_taken(size_t by) const {
    return std::any_of(cluster.crossed.begin(), cluster.crossed.end(), [&](const auto& each) {
      if (each.to != by || each.type != net::message::agree_accept) return false;
      const auto answer = decode_accept_answer(each.answer);
      return !answer.refused && answer.need_whole.empty();
    });
  }
};

TEST(StampFloorMove, RefusedToAJoiningNodeWhoseStoreKeepsNoneWhileTheFloorIsInUse) {
  FloorMove m;
  ASSERT_TRUE(m.write(0, FloorMove::floor).committed);
  m.cluster.withdraw_advert(3, m.advert);
  const auto refused = m.move(0);
  EXPECT_FALSE(refused.committed);
  EXPECT_NE(refused.why.find(to_string(m.cluster.id(3))), std::string::npos) << refused.why;
  // Nothing of it was sent on: the old set goes on, its floor with it.
  const auto after = m.write(1, 0);
  EXPECT_TRUE(after.committed) << after.why;
  EXPECT_EQ(after.stamp_floor, FloorMove::floor);
}

TEST(StampFloorMove, MadeToAnyNodeWhileNoTransactionHasUsedTheSlot) {
  FloorMove m;
  ASSERT_TRUE(m.write(0, std::nullopt).committed);
  m.cluster.withdraw_advert(3, m.advert);
  m.cluster.recording = true;
  const auto moved = m.move(0);
  EXPECT_TRUE(moved.committed) << moved.why;
  // And that node, which may be of a build that refuses the field, is not sent it: an acceptor asked tells its floor.
  // The move is committed without its answer, which is waited for: the one that took it, as no other tells a floor.
  m.world.run_until([&] { return m.accept_taken(3); }, 2'000'000);
  ASSERT_TRUE(m.accept_taken(3));
  size_t told = 0;
  for (const auto& crossed : m.cluster.crossed) {
    if (crossed.type != net::message::agree_accept) continue;
    const auto floor = decode_accept_answer(crossed.answer).stamp_floor;
    if (crossed.to == 3) {
      EXPECT_FALSE(floor);
    }
    if (floor) ++told;
  }
  EXPECT_GT(told, 0u);
}

// The node replaced is the one that cannot keep it: the floor still reaches the node that joins.
TEST(StampFloorMove, CarriedThoughANodeOfTheOldSetKeepsNone) {
  FloorMove m;
  ASSERT_TRUE(m.write(0, FloorMove::floor).committed);
  m.cluster.withdraw_advert(2, m.advert);
  m.cluster.recording = true;
  const auto moved = m.move(0);
  ASSERT_TRUE(moved.committed) << moved.why;
  // Nor is it sent the field in the prepare.
  m.world.run_until([&] { return m.answered(2, net::message::agree_prepare); }, 2'000'000);
  ASSERT_TRUE(m.answered(2, net::message::agree_prepare));
  for (const auto& crossed : m.cluster.crossed)
    if (crossed.to == 2 && crossed.type == net::message::agree_prepare) {
      EXPECT_FALSE(decode_prepare_answer(crossed.answer).stamp_floor);
    }
  m.world.run_until([&] { return m.floor_at(3) == FloorMove::floor; }, 2'000'000);
  EXPECT_EQ(m.floor_at(3), FloorMove::floor);
}

// Every forget raises a forget floor with nobody asking for one, so it refuses no move; it goes along where the node keeps it.
TEST(StampFloorMove, AForgetFloorIsCarriedAndRefusesNoMove) {
  for (const bool keeps : {true, false}) {
    SCOPED_TRACE(keeps ? "the joining node keeps floors" : "it keeps none");
    FloorMove m;
    const Name name{'r', 'o', 'w'};
    ASSERT_TRUE(m.write(0, std::nullopt).committed);
    m.cluster.agreement(0).change(
        Cluster::space, 0, {name}, m.cluster.genesis().nodes, Cluster::genesis_version,
        [](std::span<const std::optional<Bytes>>) { return Changed{{std::nullopt}, {}, {}, false}; }, {}, 5000ms, m.world.io.get_executor(), m.done());
    const auto cleared = m.ended();
    ASSERT_TRUE(cleared.committed) << cleared.why;
    m.cluster.agreement(0).forget(Cluster::space, 0, {name}, m.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, m.world.io.get_executor(), m.done());
    ASSERT_TRUE(m.ended().forgotten);
    if (!keeps) m.cluster.withdraw_advert(3, m.advert);
    m.cluster.recording = true;
    const auto moved = m.move(0);
    ASSERT_TRUE(moved.committed) << moved.why;
    // The move commits without the joining node, whose settle may come before its accept and carries no floor: the accept is waited for.
    m.world.run_until([&] { return m.accept_taken(3); }, 2'000'000);
    ASSERT_TRUE(m.accept_taken(3));
    const auto joined = [&] { return m.cluster.store(3).slot(0).value_or(SlotState{}); };
    ASSERT_EQ(joined().served, m.to);
    EXPECT_EQ(joined().forget_floor, keeps ? cleared.changed_at.at(0) : Ballot{});
  }
}

// Taken by one node of the old set before its mover died, and the joining node taken back to an older build since:
// finished all the same by the new set's first change, as nothing can use the slot until it is.
TEST(StampFloorMove, OneAlreadyBegunIsFinishedWhateverTheJoiningNodeKeeps) {
  FloorMove m;
  ASSERT_TRUE(m.write(0, FloorMove::floor).committed);
  m.cluster.holding = [](size_t from, size_t to, net::MessageType type) { return from == 1 && to != 1 && type == net::message::agree_accept; };
  m.begin_move(1);
  m.world.run_until([&] { return m.cluster.store(1).slot(0).value_or(SlotState{}).pending_from.has_value(); }, 4'000'000);
  ASSERT_TRUE(m.cluster.store(1).slot(0)->pending_from);
  m.cluster.crash(1);
  m.cluster.holding = {};
  m.cluster.restart(1);
  m.cluster.crash(2);
  m.cluster.withdraw_advert(3, m.advert);
  const auto after = m.write(0, std::nullopt, m.to);
  EXPECT_TRUE(after.committed) << after.why;
  EXPECT_GE(after.finished, 1u);
}

TEST(Stepwise, AnAbortGivesEverySlotBack) {
  Step t(502);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  EXPECT_EQ(t.abort(*txn, {0, 1}, t.resolver()), "");
  EXPECT_EQ(t.slots(txn->id(), TxnState::aborted, 0), (std::vector<Slot>{0, 1}));
  EXPECT_FALSE(t.record(txn->id()));
}

// Aborted by another while its intents were being laid: its own commit finds it so, and the slots are told.
TEST(Stepwise, ACommitOfOneAnotherAbortedGivesEverySlotBack) {
  Step t(503);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  t.revoke(txn->id());
  const auto [out, resolved] = t.commit(*txn, {0, 1}, t.resolver());
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("aborted by another"), std::string::npos) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.slots(txn->id(), TxnState::aborted, 0), (std::vector<Slot>{0, 1}));
  EXPECT_FALSE(t.record(txn->id()));
}

// A slot its system could not resolve: said, and the committed record stays to say what its intents
// became. An aborted one is needed by nobody.
TEST(Stepwise, WhatCannotBeResolvedIsSaidAndKeepsOnlyACommittedRecord) {
  struct Fails {
    std::string says;
    std::function<void(const std::function<void(std::string)>&)> how;
  };
  const std::vector<Fails> cases{
      {"disk full", [](const auto& done) { done("disk full"); }},
      // Only the first answer counts.
      {"first",
       [](const auto& done) {
         done("first");
         done({});
       }},
      {"threw this", [](const auto&) { throw std::runtime_error("threw this"); }},
      {"failed", [](const auto&) { throw 1; }},
      {"did not answer", [](const auto&) {}},
  };
  for (const auto& one : cases)
    for (const bool commits : {true, false}) {
      SCOPED_TRACE(one.says + (commits ? ", committed" : ", aborted"));
      Step t(504);
      const auto txn = t.begin().first;
      ASSERT_TRUE(txn);
      const auto resolver = [&](Slot slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) {
        if (slot == 1) return one.how(done);
        done({});
      };
      const auto resolved = commits ? t.commit(*txn, {0, 1}, resolver).second : t.abort(*txn, {0, 1}, resolver);
      EXPECT_NE(resolved.find("slot 1"), std::string::npos) << resolved;
      EXPECT_NE(resolved.find(one.says), std::string::npos) << resolved;
      const auto kept = t.record(txn->id());
      ASSERT_EQ(kept.has_value(), commits);
      if (!kept) continue;
      EXPECT_EQ(kept->state, TxnState::committed);
      EXPECT_EQ(kept->slots, (std::vector<Slot>{0, 1}));
      EXPECT_EQ(kept->names, (std::vector<std::vector<Name>>(2)));
    }
}

// A resolver may take its time, and is waited for no longer than resolve_wait; the answer to the caller
// waits for none of it.
TEST(Stepwise, ASlotIsWaitedForAsLongAsTheTuningSays) {
  Step t(505);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  std::optional<uint64_t> answered;
  std::optional<uint64_t> ended;
  const auto began = t.world.now_ms();
  txn->commit(
      {0, 1}, 0,
      [&](Slot slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) {
        if (slot == 0) t.world.after(20'000, [done] { done({}); });
      },
      5000ms, t.world.io.get_executor(), [&](TxnOutcome) { answered = t.world.now_ms(); },
      [&](std::string why) {
        EXPECT_NE(why.find("slot 1"), std::string::npos) << why;
        ended = t.world.now_ms();
      });
  t.world.run_until([&] { return ended.has_value(); }, 8'000'000);
  ASSERT_TRUE(answered && ended);
  const auto wait = static_cast<uint64_t>(t.cluster.agreement(0).tuning().resolve_wait.count());
  EXPECT_LT(*answered, began + 5000);
  EXPECT_GE(*ended, began + wait);
  EXPECT_LT(*ended, began + wait + 5000);
}

// Its record's slot moved, before it began or after: followed, and the caller told where it went.
TEST(Stepwise, AMovedRecordIsFollowed) {
  for (const bool before : {true, false}) {
    SCOPED_TRACE(before);
    Step t(506, 5);
    const auto to = t.cluster.ids({0, 1, 2});
    std::optional<ReplicaSet> set;
    if (before) set = t.move(2, to);
    const auto [txn, begun] = t.begin();
    ASSERT_TRUE(txn) << begun.why;
    if (!before) set = t.move(2, to);
    EXPECT_TRUE(t.record(txn->id(), 2, set));
    const auto [out, resolved] = t.commit(*txn, {0}, t.resolver());
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_EQ(resolved, "");
    EXPECT_EQ(out.moved, (Moved{{2, *set}}));
    EXPECT_FALSE(t.record(txn->id(), 2, set));
  }
}

// Nothing is written, and no transaction given.
TEST(Stepwise, ABeginThatCannotBeIsRefused) {
  Step t(507);
  const auto [past, first] = t.begin(Cluster::slots);
  EXPECT_FALSE(past);
  EXPECT_NE(first.why.find("table"), std::string::npos) << first.why;
  const auto [outside, second] = t.begin(2, t.cluster.ids({1, 2}));
  EXPECT_FALSE(outside);
  EXPECT_NE(second.why.find("this node"), std::string::npos) << second.why;

  const auto begin = [&](std::function<uint64_t()> now) {
    t.cluster.agreement(0).txn_begin(Cluster::space, 2, t.cluster.genesis().nodes, 0, {std::move(now), 1}, 5000ms, t.world.io.get_executor(),
                                     [](std::shared_ptr<Transaction>, Outcome) { ADD_FAILURE() << "told"; });
  };
  EXPECT_THROW(begin({}), std::invalid_argument);
  EXPECT_THROW(begin([]() -> uint64_t { throw std::runtime_error("out of bounds"); }), std::runtime_error);
  t.world.run_until([] { return false; }, 20'000);
  for (size_t i = 0; i < t.cluster.size(); ++i)
    t.cluster.store(i).each_name([](Slot, const std::string&, const AcceptorState& state) { EXPECT_FALSE(state.has_value); });
}

// The record taken by every acceptor and none of them heard: told as not begun, and what was written is
// cleared behind it, since nobody will ever end it.
TEST(Stepwise, ABeginThatIsNotHeardLeavesNoRecord) {
  Step t(508);
  const auto held = [&](size_t at) {
    size_t records = 0;
    t.cluster.store(at).each_name([&](Slot, const std::string&, const AcceptorState& state) { records += state.has_value; });
    return records;
  };
  std::optional<Outcome> out;
  bool given = false;
  t.cluster.agreement(0).txn_begin(Cluster::space, 2, t.cluster.genesis().nodes, 0, t.options(), 2000ms, t.world.io.get_executor(),
                                   [&](std::shared_ptr<Transaction> txn, Outcome o) {
                                     given = txn != nullptr;
                                     out = std::move(o);
                                     t.cluster.unblock_all();
                                   });
  t.world.run_until([&] { return held(0) == 1; }, 4'000'000);
  ASSERT_EQ(held(0), 1u);
  ASSERT_FALSE(out);
  for (const size_t from : {1, 2}) t.cluster.block(from, 0);
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(given);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->why.empty());
  EXPECT_EQ(held(1), 1u);
  t.world.run_until([&] { return held(0) + held(1) + held(2) == 0; }, 8'000'000);
  EXPECT_EQ(held(0) + held(1) + held(2), 0u);
}

TEST(Stepwise, OneIsEndedOnce) {
  Step t(509);
  const auto end = [&](Transaction& txn, bool commits) {
    if (commits)
      txn.commit({}, 0, {}, 5000ms, t.world.io.get_executor(), [](TxnOutcome) {});
    else
      txn.abort({}, {}, t.world.io.get_executor());
  };
  for (const bool first : {true, false}) {
    const auto txn = t.begin().first;
    ASSERT_TRUE(txn);
    end(*txn, first);
    EXPECT_THROW(end(*txn, true), std::logic_error);
    EXPECT_THROW(end(*txn, false), std::logic_error);
  }
}

// Asked for what cannot be, it is as it was.
TEST(Stepwise, SlotsThatCannotBeNamedThrowAndLeaveItAsItWas) {
  Step t(510);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  const auto commit = [&](std::vector<Slot> slots, Agreement::Resolver with, uint64_t after) {
    txn->commit(std::move(slots), after, std::move(with), 5000ms, t.world.io.get_executor(), [](TxnOutcome) { ADD_FAILURE() << "told"; });
  };
  EXPECT_THROW(commit({0, Cluster::slots}, t.resolver(), 0), std::invalid_argument);
  EXPECT_THROW(commit({0, 1, 0}, t.resolver(), 0), std::invalid_argument);
  EXPECT_THROW(commit(std::vector<Slot>(max_txn_parts + 1), t.resolver(), 0), std::invalid_argument);
  EXPECT_THROW(commit({0}, {}, 0), std::invalid_argument);
  EXPECT_THROW(commit({0}, t.resolver(), ~0ull), std::invalid_argument);
  EXPECT_THROW(txn->abort({1, 1}, t.resolver(), t.world.io.get_executor()), std::invalid_argument);
  EXPECT_TRUE(t.asked.empty());
  EXPECT_TRUE(t.commit(*txn, {0}, t.resolver()).first.committed);
}

// Nothing laid: there is nobody to ask, and the record goes.
TEST(Stepwise, OneWithNoSlotsEndsWithItsRecord) {
  Step t(511);
  const auto committed = t.begin().first;
  const auto aborted = t.begin().first;
  ASSERT_TRUE(committed && aborted);
  const auto [out, resolved] = t.commit(*committed, {}, {});
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.abort(*aborted, {}, {}), "");
  EXPECT_FALSE(t.record(committed->id()));
  EXPECT_FALSE(t.record(aborted->id()));
}

// Dropped: its record stands until it expires, and then whoever meets an intent of it gives that back.
TEST(Stepwise, OneDroppedIsFinishedByWhoeverMeetsIt) {
  Step t(512);
  auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  const auto id = txn->id();
  txn.reset();
  const auto live = t.finish(id, 3, t.resolver(), id.stamp() + 1);
  EXPECT_EQ(live.state, TxnState::pending);
  EXPECT_TRUE(t.asked.empty());
  EXPECT_TRUE(t.record(id));
  const auto expired = t.finish(id, 3, t.resolver(), id.stamp() + Step::lifetime + 1);
  EXPECT_EQ(expired.state, TxnState::aborted);
  EXPECT_TRUE(expired.out.committed) << expired.out.why;
  EXPECT_EQ(t.slots(id, TxnState::aborted, 0), (std::vector<Slot>{3}));
  EXPECT_FALSE(t.record(id));
  // Another intent of it, met later, finds no record.
  t.asked.clear();
  EXPECT_EQ(t.finish(id, 0, t.resolver(), 1).state, TxnState::gone);
  EXPECT_EQ(t.slots(id, TxnState::gone, 0), (std::vector<Slot>{0}));
}

// Decided, and its owner dead: every slot its record names is resolved by whoever meets an intent in one.
TEST(Stepwise, OneWhoseOwnerDiedIsFinishedInEverySlot) {
  Step t(513);
  const auto [id, stamp] = t.orphan();
  const auto found = t.finish(id, 0, t.resolver(), 1);
  EXPECT_EQ(found.state, TxnState::committed);
  EXPECT_TRUE(found.out.committed) << found.out.why;
  EXPECT_EQ(t.slots(id, TxnState::committed, stamp), (std::vector<Slot>{0, 1}));
  EXPECT_FALSE(t.record(id));
}

// A finisher waits for the resolver until its own deadline, and leaves the record for the next.
TEST(Stepwise, AFinisherWaitsNoLongerThanItsDeadline) {
  Step t(514);
  const auto id = t.orphan().first;
  const auto began = t.world.now_ms();
  const auto found = t.finish(id, 0, t.silent(), 1);
  EXPECT_EQ(found.state, TxnState::committed);
  EXPECT_FALSE(found.out.committed);
  EXPECT_NE(found.out.why.find("did not answer"), std::string::npos) << found.out.why;
  EXPECT_LE(t.world.now_ms(), began + 5100);
  EXPECT_TRUE(t.record(id));
  EXPECT_THROW(t.finish(id, 0, {}, 1), std::invalid_argument);
}

// The decision was not heard. What the record says then is what the slots are told: committed, if what its
// owner wrote stands, or aborted, if another's abort does; and while nobody can read it, they are told nothing.
struct Unheard : Step {
  using Step::Step;
  std::shared_ptr<Transaction> txn;
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  std::vector<std::function<void()>> held;

  // Committed by node 0, cut off from the others. Its slots' answers are held, and the record with them.
  void commit_unheard(bool heals) {
    txn = begin().first;
    ASSERT_TRUE(txn);
    for (const size_t to : {1, 2}) cluster.block(0, to);
    txn->commit(
        {0, 1}, 0,
        [this](Slot slot, const TxnId& id, TxnState state, uint64_t stamp, std::function<void(std::string)> done) {
          asked.push_back({slot, id, state, stamp});
          held.push_back([done = std::move(done)] { done({}); });
        },
        2000ms, world.io.get_executor(),
        [this, heals](TxnOutcome o) {
          out = std::move(o);
          if (heals) cluster.unblock_all();
        },
        [this](std::string why) { resolved = std::move(why); });
  }
  void expect_unknown() {
    ASSERT_TRUE(out);
    EXPECT_TRUE(out->unknown);
    EXPECT_FALSE(out->committed);
  }
  // Both slots asked, told what the record says; then resolved, and the record gone.
  void expect_told_as_recorded(std::optional<TxnState> state = {}) {
    ASSERT_TRUE(world.run_until([&] { return asked.size() == 2; }, 8'000'000));
    ASSERT_NO_FATAL_FAILURE(expect_unknown());
    EXPECT_FALSE(resolved);
    const auto says = record(txn->id());
    ASSERT_TRUE(says);
    EXPECT_NE(says->state, TxnState::pending);
    if (state) {
      EXPECT_EQ(says->state, *state);
    }
    EXPECT_EQ(slots(txn->id(), says->state, says->commit_stamp), (std::vector<Slot>{0, 1}));
    for (const auto& answer : held) answer();
    ASSERT_TRUE(world.run_until([&] { return resolved.has_value(); }, 8'000'000));
    EXPECT_EQ(*resolved, "");
    EXPECT_FALSE(record(txn->id()));
  }
};

TEST(Stepwise, AnUnknownOutcomeIsSettledByTheRecordOrNotAtAll) {
  for (const bool heals : {true, false}) {
    SCOPED_TRACE(heals);
    Unheard t(515);
    ASSERT_NO_FATAL_FAILURE(t.commit_unheard(heals));
    if (heals) {
      t.expect_told_as_recorded();
      continue;
    }
    ASSERT_TRUE(t.world.run_until([&] { return t.out.has_value() && t.resolved.has_value(); }, 8'000'000));
    t.expect_unknown();
    EXPECT_NE(t.resolved->find("could not be read"), std::string::npos) << *t.resolved;
    EXPECT_TRUE(t.asked.empty());
  }
}

// Its owner's own acceptor took the commit, and the others took another's abort.
TEST(Stepwise, AnUnknownOutcomeThatAnotherAbortedGivesEverySlotBack) {
  Unheard t(518);
  ASSERT_NO_FATAL_FAILURE(t.commit_unheard(true));
  ASSERT_TRUE(t.world.run_until(
      [&] {
        const auto own = t.cluster.store(0).state(2, record_name(t.txn->id()));
        return own && own->value && decode_record(*own->value).state == TxnState::committed;
      },
      8'000'000));
  t.revoke(t.txn->id());
  ASSERT_FALSE(t.out);
  t.expect_told_as_recorded(TxnState::aborted);
}

// Its node's agreement has ended: told at once, and nothing is asked of the hosted system.
TEST(Stepwise, OneThatOutlivesItsAgreementSaysSo) {
  Step t(516);
  const auto committed = t.begin().first;
  const auto aborted = t.begin().first;
  ASSERT_TRUE(committed && aborted);
  t.cluster.crash(0);
  const auto [out, resolved] = t.commit(*committed, {0}, t.resolver());
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.id, committed->id());
  EXPECT_NE(out.why.find("ended"), std::string::npos) << out.why;
  EXPECT_NE(resolved.find("ended"), std::string::npos) << resolved;
  EXPECT_NE(t.abort(*aborted, {0}, t.resolver()).find("ended"), std::string::npos);
  EXPECT_TRUE(t.asked.empty());
}

// What a hosted system still holds when its node has gone, the executor with it, is safe to use and to drop.
TEST(Stepwise, NothingItHandsOutNeedsTheNode) {
  std::shared_ptr<Transaction> kept;
  std::function<void(std::string)> late;
  {
    Step t(517);
    kept = t.begin().first;
    const auto other = t.begin().first;
    ASSERT_TRUE(kept && other);
    other->commit(
        {0}, 0, [&](Slot, const TxnId&, TxnState, uint64_t, std::function<void(std::string)> done) { late = std::move(done); }, 5000ms,
        t.world.io.get_executor(), [](TxnOutcome) {});
    t.world.run_until([&] { return static_cast<bool>(late); }, 8'000'000);
  }
  ASSERT_TRUE(late);
  late({});
  late = nullptr;
  EXPECT_EQ(kept->record_slot(), 2u);
  kept.reset();
}

// Transaction::commit() answers what transact() does, its kind with it (TxnOutcome::ended, 0.16.0).

TEST(Stepwise, ACommittedOneSaysNoKind) {
  Step t(501);
  const auto [txn, begun] = t.begin();
  ASSERT_TRUE(txn) << begun.why;
  // The calls that answer an Outcome are not a transaction's ending.
  EXPECT_EQ(begun.ended, TxnEnded::none);
  const auto [out, resolved] = t.commit(*txn, {0, 1, 3}, t.resolver(), 5'000'000);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::none);
}

// Nothing of it was decided, and the caller's right move is to begin again.
TEST(Stepwise, ACommitOfOneAnotherAbortedSaysAborted) {
  Step t(503);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  t.revoke(txn->id());
  const auto [out, resolved] = t.commit(*txn, {0, 1}, t.resolver());
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("aborted by another"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::aborted);
}

// The commit was sent and not heard: never "nothing written".
TEST(Stepwise, AnUnheardCommitSaysUnknownByType) {
  Unheard t(515);
  ASSERT_NO_FATAL_FAILURE(t.commit_unheard(false));
  ASSERT_TRUE(t.world.run_until([&] { return t.out.has_value(); }, 8'000'000));
  ASSERT_NO_FATAL_FAILURE(t.expect_unknown());
  EXPECT_EQ(t.out->ended, TxnEnded::unknown);
}

// Its node's agreement has ended: nothing is wrong with the transaction, and this node could not carry it.
TEST(Stepwise, ACommitAfterItsAgreementEndedSaysUnreached) {
  Step t(516);
  const auto committed = t.begin().first;
  const auto aborted = t.begin().first;
  ASSERT_TRUE(committed && aborted);
  t.cluster.crash(0);
  const auto [out, resolved] = t.commit(*committed, {0}, t.resolver());
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("ended"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::unreached);
}

// Transaction::commit() is the same decide: its answer names who said what in the round that decided the record
// (TxnOutcome::accepted, refused and silent, 0.16.0).

bool among(const std::vector<identity::NodeId>& nodes, const identity::NodeId& node) { return std::find(nodes.begin(), nodes.end(), node) != nodes.end(); }

TEST(Stepwise, ACommittedOneNamesAMajorityThatTookItAndEveryReplicaOnce) {
  Step t(501);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  const auto out = t.commit(*txn, {0, 1, 3}, t.resolver(), 5'000'000).first;
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_GE(out.accepted.size(), t.cluster.genesis().majority());
  auto all = out.accepted;
  all.insert(all.end(), out.refused.begin(), out.refused.end());
  all.insert(all.end(), out.silent.begin(), out.silent.end());
  std::sort(all.begin(), all.end());
  auto set = t.cluster.genesis().nodes;
  std::sort(set.begin(), set.end());
  EXPECT_EQ(all, set);
}

// Sent and not heard: the two it was cut off from are the ones told as silent, and neither as having taken it.
TEST(Stepwise, AnUnheardCommitNamesThoseItNeverReached) {
  Unheard t(515);
  ASSERT_NO_FATAL_FAILURE(t.commit_unheard(false));
  ASSERT_TRUE(t.world.run_until([&] { return t.out.has_value(); }, 8'000'000));
  ASSERT_NO_FATAL_FAILURE(t.expect_unknown());
  for (const size_t unheard : {1, 2}) {
    EXPECT_TRUE(among(t.out->silent, t.cluster.id(unheard)));
    EXPECT_FALSE(among(t.out->accepted, t.cluster.id(unheard)));
  }
}

// Aborted by another: its own round decided nothing of it, and nobody is named.
TEST(Stepwise, ACommitThatDecidedNothingNamesNobody) {
  Step t(503);
  const auto txn = t.begin().first;
  ASSERT_TRUE(txn);
  t.revoke(txn->id());
  const auto aborted = t.commit(*txn, {0, 1}, t.resolver()).first;
  ASSERT_EQ(aborted.ended, TxnEnded::aborted) << aborted.why;
  EXPECT_TRUE(aborted.accepted.empty() && aborted.refused.empty() && aborted.silent.empty());
}

}  // namespace
}  // namespace dannan::agree
