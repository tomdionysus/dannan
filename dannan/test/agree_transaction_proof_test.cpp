//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Atomic commit's proof (TODO/2026-11-29-atomic-commit.md): the owner of a transaction crashes after
// each step of the simulated world in turn, so between every pair of its own, and whatever it left is
// committed everywhere or nowhere.

#include <gtest/gtest.h>

#include <array>
#include <map>
#include <memory>
#include <set>

#include "dannan/agree/registers.h"
#include "dannan/agree/transaction.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

constexpr uint64_t lifetime = 60'000;
// More steps than any of these takes: a sweep that gets here never finished.
constexpr uint64_t too_many = 20'000;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

Changed all_appended(std::span<const std::optional<Bytes>> current) {
  Changed made;
  for (const auto& value : current) {
    auto next = value.value_or(Bytes{});
    next.push_back('+');
    made.values.push_back(std::move(next));
  }
  return made;
}

struct Proof {
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;
  explicit Proof(uint64_t seed) : world(seed), cluster(world, 3, NetworkFaults{}) {}

  Registers on(size_t at) {
    return Registers(cluster.agreement(at), Cluster::space, cluster.time(), TxnClock{[this] { return ++clock; }, lifetime});
  }
  template <class Call>
  Outcome ran(Call call) {
    std::optional<Outcome> out;
    call([&](Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out ? *out : Outcome{};
  }
  std::optional<Bytes> read(size_t at, const Name& name) {
    auto registers = on(at);
    const auto out = ran([&](auto done) { registers.read(name, 5000ms, world.io.get_executor(), done); });
    return out.committed ? out.values.at(0) : std::nullopt;
  }
  void run(uint64_t steps) {
    world.run_until([] { return false; }, steps);
  }
  // The records of transactions a node still holds.
  size_t records(size_t at) {
    size_t held = 0;
    cluster.store(at).each_name(
        [&](Slot, const std::string& name, const AcceptorState& state) { held += holds_value(state) && is_reserved(Bytes(name.begin(), name.end())); });
    return held;
  }
};

// Two names in two slots.
std::array<Name, 2> two_names() {
  std::array<Name, 2> out;
  for (Slot slot = 0; slot < 2; ++slot)
    for (int i = 0; out[slot].empty(); ++i)
      if (auto name = bytes("name " + std::to_string(i)); slot_of(name, Cluster::slots) == slot) out[slot] = std::move(name);
  return out;
}

// Killed after any number of steps: a reader that sees one of its writes sees the other after it; the next
// transaction to want its names finds both written or neither, written if its caller was told so; and
// nothing of it is left.
TEST(TransactionProof, AnOwnerThatDiesAtAnyStepLeavesAllOrNothing) {
  const auto names = two_names();
  size_t committed = 0;
  size_t undone = 0;
  bool ended = false;
  for (uint64_t steps = 0; !ended; ++steps) {
    SCOPED_TRACE(steps);
    ASSERT_LT(steps, too_many);
    Proof t(521);
    auto owner = t.on(0);
    for (const auto& name : names)
      t.ran([&](auto done) { owner.change(name, [](std::optional<Bytes>) { return Changed{{bytes("v")}, {}}; }, 5000ms, t.world.io.get_executor(), done); });
    std::optional<Outcome> told;
    bool resolved = false;
    owner.transact(
        {names[0], names[1]}, all_appended, 10000ms, t.world.io.get_executor(), [&](Outcome o) { told = std::move(o); },
        [&](const std::string&) { resolved = true; });
    t.run(steps);
    ended = resolved;
    t.cluster.crash(0);

    // Read in one order and the other, by turns.
    const size_t first = steps % 2;
    const auto one = t.read(1, names[first]);
    const auto other = t.read(2, names[1 - first]);
    if (one == bytes("v+")) {
      EXPECT_EQ(other, bytes("v+"));
    }

    t.clock += 2 * lifetime;
    auto next = t.on(1);
    std::optional<std::string> finished;
    std::optional<Outcome> out;
    next.transact(
        {names[0], names[1]}, all_appended, 10000ms, t.world.io.get_executor(), [&](Outcome o) { out = std::move(o); },
        [&](std::string why) { finished = std::move(why); });
    t.world.run_until([&] { return out && finished; }, 8'000'000);
    ASSERT_TRUE(out && finished);
    ASSERT_TRUE(out->committed) << out->why;
    EXPECT_EQ(*finished, "");
    const auto value = t.read(2, names[0]);
    EXPECT_EQ(t.read(2, names[1]), value);
    EXPECT_TRUE(value == bytes("v+") || value == bytes("v++"));
    if (told && told->committed) {
      EXPECT_EQ(value, bytes("v++"));
    }
    if (one == bytes("v+")) {
      EXPECT_EQ(value, bytes("v++"));
    }
    ++(value == bytes("v++") ? committed : undone);
    t.run(20'000);
    // An owner that died after its last intent was resolved and before its clear left its record, which
    // nobody meets again. Each member sweeps what it holds.
    for (const size_t at : {1, 2}) {
      std::optional<Agreement::Swept> swept;
      t.cluster.agreement(at).txn_sweep(Cluster::space, {}, t.clock, 10000ms, t.world.io.get_executor(), [&](Agreement::Swept s) { swept = std::move(s); });
      t.world.run_until([&] { return swept.has_value(); }, 8'000'000);
      ASSERT_TRUE(swept);
    }
    EXPECT_EQ(t.records(1) + t.records(2), 0u);
    if (HasFailure()) return;
  }
  EXPECT_GT(committed, 0u);
  EXPECT_GT(undone, 0u);
}

// A hosted system that lays its own intents, in two slots of a store every node of it shares.
struct Hosted {
  struct Part {
    bool locked = false;
    // The stamp its new value was committed at; none: its old value.
    std::optional<uint64_t> written;
  };
  std::map<Slot, Part> parts{{0, {}}, {1, {}}};
  std::set<TxnState> told;

  Agreement::Resolver resolver() {
    return [this](Slot slot, const TxnId&, TxnState state, uint64_t stamp, const std::function<void(std::string)>& done) {
      auto& part = parts.at(slot);
      // Resolved already, by the owner or by another that met it: told again, it is as it was.
      if (part.locked) {
        told.insert(state == TxnState::committed ? TxnState::committed : TxnState::aborted);
        part.locked = false;
        if (state == TxnState::committed) part.written = stamp;
      }
      done({});
    };
  }
  // The owner's own: a slot takes it a while, one longer than the other, and it does nothing once dead.
  Agreement::Resolver resolver_of(World& world, std::shared_ptr<const bool> alive) {
    return [&world, alive = std::move(alive), resolve = resolver()](Slot slot, const TxnId& id, TxnState state, uint64_t stamp,
                                                                    const std::function<void(std::string)>& done) {
      world.after(1 + 5 * uint64_t{slot}, [alive, resolve, slot, id, state, stamp, done] {
        if (*alive) resolve(slot, id, state, stamp, done);
      });
    };
  }
};

struct Owner {
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);
  std::shared_ptr<Agreement::Transaction> txn;
  std::optional<TxnId> id;
  std::optional<TxnOutcome> told;
  bool resolved = false;
};

// Begun by node 0 with its record in slot 2, its intents laid, and committed once `laid` has run.
void start(Proof& t, Hosted& hosted, Owner& owner, const std::function<void()>& laid = [] {}) {
  t.cluster.agreement(0).txn_begin(Cluster::space, 2, t.cluster.genesis().nodes, Cluster::genesis_version, {[&] { return ++t.clock; }, lifetime}, 5000ms,
                                   t.world.io.get_executor(), [&, laid](std::shared_ptr<Agreement::Transaction> txn, const Outcome& begun) {
                                     ASSERT_TRUE(txn) << begun.why;
                                     owner.txn = std::move(txn);
                                     owner.id = owner.txn->id();
                                     for (auto& [slot, part] : hosted.parts) part.locked = true;
                                     laid();
                                     owner.txn->commit(
                                         {0, 1}, 0, hosted.resolver_of(t.world, owner.alive), 5000ms, t.world.io.get_executor(),
                                         [&](TxnOutcome o) { owner.told = std::move(o); }, [&](const std::string&) { owner.resolved = true; });
                                   });
}

TEST(TransactionProof, AStepwiseOwnerThatDiesAtAnyStepIsResolvedOneWay) {
  std::set<TxnState> seen;
  // Deaths between one slot's intents resolved and the other's.
  size_t between = 0;
  bool ended = false;
  for (uint64_t steps = 0; !ended; ++steps) {
    SCOPED_TRACE(steps);
    ASSERT_LT(steps, too_many);
    Proof t(522);
    Hosted hosted;
    Owner owner;
    start(t, hosted, owner);
    t.run(steps);
    ended = owner.resolved;
    *owner.alive = false;
    t.cluster.crash(0);
    between += hosted.parts.at(0).locked != hosted.parts.at(1).locked;
    t.clock += 2 * lifetime;
    // Whoever meets an intent finishes it.
    for (const Slot slot : {0, 1}) {
      if (!hosted.parts.at(slot).locked) continue;
      std::optional<Outcome> out;
      t.cluster.agreement(1).txn_finish(
          Cluster::space, Intent{*owner.id, 2, std::nullopt}, TxnPart{slot, t.cluster.genesis().nodes, Cluster::genesis_version, {}}, {}, t.clock, 5000ms,
          t.world.io.get_executor(), [&](std::optional<TxnState>, const TxnRecord&, Outcome o) { out = std::move(o); }, hosted.resolver());
      t.world.run_until([&] { return out.has_value(); }, 8'000'000);
      ASSERT_TRUE(out && out->committed) << (out ? out->why : "no answer");
      EXPECT_FALSE(hosted.parts.at(slot).locked);
    }
    EXPECT_LE(hosted.told.size(), 1u) << "resolved both ways";
    EXPECT_EQ(hosted.parts.at(0).written, hosted.parts.at(1).written);
    if (owner.told && owner.told->committed) {
      EXPECT_EQ(hosted.parts.at(0).written, owner.told->commit_stamp);
    }
    seen.insert(hosted.told.begin(), hosted.told.end());
    if (HasFailure()) return;
  }
  EXPECT_EQ(seen, (std::set<TxnState>{TxnState::committed, TxnState::aborted}));
  EXPECT_GT(between, 0u);
}

// What a snapshot at `at` sees in `slot`: whether the new value. An intent in the way is read by its
// record, whose floor keeps a commit still to come above the snapshot.
bool sees(Proof& t, Hosted& hosted, const std::optional<TxnId>& id, Slot slot, uint64_t at) {
  for (;;) {
    const auto& part = hosted.parts.at(slot);
    if (!part.locked) return part.written && *part.written <= at;
    std::optional<std::pair<std::optional<TxnState>, TxnRecord>> read;
    t.cluster.agreement(2).txn_state(
        Cluster::space, Intent{*id, 2, std::nullopt}, t.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, t.world.io.get_executor(),
        [&](std::optional<TxnState> state, TxnRecord record, const Outcome&) { read.emplace(state, std::move(record)); }, at);
    t.world.run_until([&] { return read.has_value(); }, 8'000'000);
    if (!read || !read->first) {
      ADD_FAILURE() << "the record was not read";
      return false;
    }
    if (read->first == TxnState::pending) return false;
    if (read->first == TxnState::committed) return read->second.commit_stamp <= at;
    // Cleared since the intent was met, so the intent has gone too: what it became is in the store.
    if (hosted.parts.at(slot).locked) {
      ADD_FAILURE() << "its record went before its intent";
      return false;
    }
  }
}

// A snapshot taken at any step of a commit sees both of its writes or neither, whichever it reads first.
TEST(TransactionProof, ASnapshotOfTwoPartsNeverSeesOneWithoutTheOther) {
  size_t both = 0;
  size_t neither = 0;
  bool ended = false;
  for (uint64_t steps = 0; !ended; ++steps) {
    ASSERT_LT(steps, too_many);
    for (const Slot first : {0, 1}) {
      SCOPED_TRACE(std::to_string(steps) + ", slot " + std::to_string(first) + " first");
      Proof t(523);
      Hosted hosted;
      Owner owner;
      start(t, hosted, owner);
      t.run(steps);
      ended = owner.resolved;
      const auto at = ++t.clock;
      const bool one = sees(t, hosted, owner.id, first, at);
      const bool other = sees(t, hosted, owner.id, 1 - first, at);
      EXPECT_EQ(one, other);
      // What its owner was told before the snapshot was taken is in it.
      if (ended) {
        EXPECT_TRUE(one);
      }
      ++(one ? both : neither);
      t.world.run_until([&] { return owner.resolved; }, 8'000'000);
      ASSERT_TRUE(owner.told);
      EXPECT_TRUE(owner.told->committed) << owner.told->why;
      // And the same snapshot read again, once all is done, is the same.
      EXPECT_EQ(sees(t, hosted, owner.id, 0, at), one);
      EXPECT_EQ(sees(t, hosted, owner.id, 1, at), one);
      if (HasFailure()) return;
    }
  }
  EXPECT_GT(both, 0u);
  EXPECT_GT(neither, 0u);
}

// The commit has its stamp and is on its way, behind a snapshot above that stamp which reads the record
// first: it is made above the snapshot, which goes on seeing neither write.
TEST(TransactionProof, ACommitOnItsWayGoesAboveASnapshotThatReadsItsRecordFirst) {
  for (const Slot first : {0, 1}) {
    SCOPED_TRACE("slot " + std::to_string(first) + " first");
    Proof t(524);
    Hosted hosted;
    Owner owner;
    uint64_t begun = 0;
    start(t, hosted, owner, [&] {
      for (const size_t to : {1, 2}) t.cluster.hold(0, to);
      begun = t.clock;
    });
    t.world.run_until([&] { return begun != 0 && t.clock > begun; }, 8'000'000);
    ASSERT_GT(t.clock, begun);
    // Not heard from the owner's own node, which may have taken the commit already.
    t.cluster.block(2, 0);
    const auto at = ++t.clock;
    EXPECT_FALSE(sees(t, hosted, owner.id, first, at));
    ASSERT_FALSE(owner.told);
    t.cluster.unblock_all();
    for (const size_t to : {1, 2}) t.cluster.release(0, to);
    t.world.run_until([&] { return owner.resolved; }, 8'000'000);
    ASSERT_TRUE(owner.told);
    ASSERT_TRUE(owner.told->committed) << owner.told->why;
    EXPECT_GT(owner.told->commit_stamp, at);
    for (const Slot slot : {0, 1}) EXPECT_FALSE(sees(t, hosted, owner.id, slot, at));
  }
}

}  // namespace
}  // namespace dannan::agree
