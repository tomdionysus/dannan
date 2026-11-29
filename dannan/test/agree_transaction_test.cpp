//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Atomic commit's encodings (TODO/2026-11-29-atomic-commit.md): a transaction's id orders by age
// across the cluster, an intent is told from any other value, and a record survives the wire.

#include <gtest/gtest.h>

#include <algorithm>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

// Older wins: an earlier stamp is a smaller id whichever node began it.
TEST(TxnIds, OrderByAgeAcrossNodes) {
  const auto older = TxnId::of(1000, node(9), node(9));
  const auto younger = TxnId::of(1001, node(1), node(1));
  EXPECT_LT(older, younger);
  EXPECT_EQ(older.stamp(), 1000u);
  EXPECT_EQ(TxnId::of(~0ull, node(1), node(2)).stamp(), ~0ull);
  // Same stamp: still distinct, by node and then epoch.
  EXPECT_NE(TxnId::of(5, node(1), node(2)), TxnId::of(5, node(2), node(2)));
  EXPECT_NE(TxnId::of(5, node(1), node(2)), TxnId::of(5, node(1), node(3)));
}

TEST(Intents, RoundTripAndAreToldFromAnyOtherValue) {
  const Intent with{TxnId::of(7, node(1), node(2)), 12, bytes("before")};
  const Intent absent{TxnId::of(8, node(1), node(2)), 0, std::nullopt};
  EXPECT_EQ(decode_intent(encode_intent(with)), with);
  EXPECT_EQ(decode_intent(encode_intent(absent)), absent);
  // Any value that is not one is not one, never an error.
  EXPECT_FALSE(decode_intent(bytes("an ordinary value")));
  EXPECT_FALSE(decode_intent(Bytes{}));
  auto truncated = encode_intent(with);
  truncated.pop_back();
  EXPECT_FALSE(decode_intent(truncated));
  auto longer = encode_intent(with);
  longer.push_back(0);
  EXPECT_FALSE(decode_intent(longer));
  auto past = encode_intent(Intent{TxnId{}, max_slots - 1, std::nullopt});
  EXPECT_TRUE(decode_intent(past));
  // A record slot past the largest table is no intent of Dannan's.
  past = encode_intent(Intent{TxnId{}, max_slots, std::nullopt});
  EXPECT_FALSE(decode_intent(past));
}

TEST(TxnRecords, RoundTripInEveryState) {
  TxnRecord pending;
  pending.expiry_stamp = 99;
  EXPECT_EQ(decode_record(encode_record(pending)), pending);
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.expiry_stamp = 100;
  committed.commit_stamp = 101;
  committed.names = {{bytes("a"), bytes("b")}, {bytes("c")}};
  committed.values = {{bytes("1"), std::nullopt}, {bytes("3")}};
  EXPECT_EQ(decode_record(encode_record(committed)), committed);
  TxnRecord aborted;
  aborted.state = TxnState::aborted;
  EXPECT_EQ(decode_record(encode_record(aborted)), aborted);
}

TEST(TxnRecords, MalformedBytesAreRefused) {
  TxnRecord record;
  record.state = TxnState::committed;
  record.names = {{bytes("a")}};
  record.values = {{bytes("1")}};
  auto encoded = encode_record(record);
  auto truncated = encoded;
  truncated.pop_back();
  EXPECT_THROW(decode_record(truncated), std::runtime_error);
  auto longer = encoded;
  longer.push_back(0);
  EXPECT_THROW(decode_record(longer), std::runtime_error);
  auto unknown = encoded;
  unknown[1] = 4;
  EXPECT_THROW(decode_record(unknown), std::runtime_error);
  unknown[0] = 2;
  EXPECT_THROW(decode_record(unknown), std::runtime_error);
  TxnRecord mismatched;
  mismatched.names = {{bytes("a")}};
  EXPECT_THROW(encode_record(mismatched), std::invalid_argument);
}

// A record's name is reserved, so no hosted name collides with one.
TEST(TxnRecords, NamesUnderTheReservedPrefix) {
  const auto id = TxnId::of(42, node(3), node(4));
  const auto name = record_name(id);
  EXPECT_TRUE(is_reserved(name));
  EXPECT_TRUE(std::equal(id.bytes.begin(), id.bytes.end(), name.end() - 40));
  EXPECT_FALSE(is_reserved(bytes("dannan.txn/")));
  EXPECT_FALSE(is_reserved(Bytes{0xFF, 0x00}));
  EXPECT_TRUE(is_reserved(Name(reserved_prefix().begin(), reserved_prefix().end())));
}

// transact(), the first slice: across slots on a simulated cluster.
struct Txn {
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;
  explicit Txn(uint64_t seed, size_t nodes = 3) : world(seed), cluster(world, nodes, NetworkFaults{}) {}

  Outcome set(size_t at, Slot slot, const Name& name, std::optional<Bytes> value) {
    std::optional<Outcome> out;
    cluster.agreement(at).change(
        Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}}; }, {}, 5000ms, world.io.get_executor(),
        [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    return out ? *out : Outcome{};
  }
  std::optional<Bytes> get(Slot slot, const Name& name) {
    std::optional<Outcome> out;
    cluster.agreement(1).read(Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                              [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed);
    return out && out->committed ? out->values.at(0) : std::nullopt;
  }
  // The transaction's answer, and how its resolving ended ("" when it did).
  std::pair<TxnOutcome, std::string> run(std::vector<TxnPart> parts, std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn,
                                         size_t at = 0) {
    std::optional<TxnOutcome> out;
    std::optional<std::string> resolved;
    cluster.agreement(at).transact(
        Cluster::space, std::move(parts), [this] { return ++clock; }, 60'000, std::move(fn), 10000ms, world.io.get_executor(),
        [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && resolved);
    return {out ? *out : TxnOutcome{}, resolved ? *resolved : std::string("never")};
  }
  TxnPart part(Slot slot, std::vector<Name> names) { return TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, std::move(names)}; }
};

// Two names in two slots swapped in one transaction: both or neither, and nothing of the
// transaction left once it is resolved.
TEST(Transact, CommitsAcrossSlotsAndResolves) {
  Txn t(61);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto& current) {
    TxnChanged made;
    made.values = {{current[1][0]}, {current[0][0]}};
    made.result = bytes("swapped");
    return made;
  });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.result, bytes("swapped"));
  EXPECT_GT(out.commit_stamp, out.id.stamp());
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("2"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("1"));
  EXPECT_FALSE(t.get(0, record_name(out.id)));
}

// A name another transaction holds: this one aborts, saying which part, and every intent it
// laid goes back to the value it kept.
TEST(Transact, ANameLockedByAnotherAbortsAndRestores) {
  Txn t(62);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto other = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("2")});
  ASSERT_TRUE(t.set(0, 1, bytes("b"), other).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto& current) {
    TxnChanged made;
    made.values = {{current[1][0]}, {current[0][0]}};
    return made;
  });
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("another transaction"), std::string::npos) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(t.get(1, bytes("b")), other);
}

TEST(Transact, ADeclineWritesNothing) {
  Txn t(63);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(2, {bytes("c")})}, [](const auto&) {
    TxnChanged made;
    made.decline = true;
    return made;
  });
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.declined);
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_FALSE(t.get(2, bytes("c")));
}

// Finishing another's: a met intent's record read, and aborted only when it may be.
TEST(Transact, AnIntentsRecordIsReadAndAbortedOnlyWhenItMayBe) {
  Txn t(65);
  auto& agreement = t.cluster.agreement(0);
  const auto replicas = t.cluster.genesis().nodes;
  auto state = [&](const Intent& intent) {
    std::optional<std::optional<TxnState>> out;
    agreement.txn_state(Cluster::space, intent, replicas, 0, 5000ms, t.world.io.get_executor(),
                        [&](std::optional<TxnState> s, TxnRecord, Outcome) { out = s; });
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    return out ? *out : std::nullopt;
  };
  auto abort = [&](const Intent& intent, uint64_t now) {
    std::optional<std::optional<TxnState>> out;
    agreement.txn_abort(Cluster::space, intent, replicas, 0, now, 5000ms, t.world.io.get_executor(), [&](std::optional<TxnState> s, Outcome) { out = s; });
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    return out ? *out : std::nullopt;
  };
  // Pending, expiring at 100: not abortable at 50, abortable at 200.
  const Intent pending{TxnId::of(10, node(7), node(7)), 2, bytes("kept")};
  TxnRecord record;
  record.expiry_stamp = 100;
  ASSERT_TRUE(t.set(0, 2, record_name(pending.id), encode_record(record)).committed);
  EXPECT_EQ(state(pending), TxnState::pending);
  EXPECT_EQ(abort(pending, 50), TxnState::pending);
  EXPECT_EQ(abort(pending, 200), TxnState::aborted);
  EXPECT_EQ(state(pending), TxnState::aborted);
  // No record: never decided, so aborted; and the abort is written, so a late lock cannot decide it.
  const Intent orphan{TxnId::of(11, node(7), node(7)), 1, std::nullopt};
  EXPECT_EQ(state(orphan), TxnState::aborted);
  EXPECT_FALSE(t.get(1, record_name(orphan.id)));
  EXPECT_EQ(abort(orphan, 0), TxnState::aborted);
  EXPECT_TRUE(t.get(1, record_name(orphan.id)));
  // Decided committed: an abort, however late, leaves it so.
  const Intent done{TxnId::of(12, node(7), node(7)), 3, std::nullopt};
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.names = {{bytes("x")}};
  committed.values = {{bytes("new")}};
  ASSERT_TRUE(t.set(0, 3, record_name(done.id), encode_record(committed)).committed);
  EXPECT_EQ(abort(done, ~0ull), TxnState::committed);
  EXPECT_EQ(state(done), TxnState::committed);
}

// Refused before anything is written: a reserved name, one slot twice, a set without this node.
TEST(Transact, RefusesWhatItCannotLock) {
  Txn t(64, 5);
  auto run_refused = [&](std::vector<TxnPart> parts) {
    const auto [out, resolved] = t.run(std::move(parts), [](const auto& current) {
      TxnChanged made;
      for (const auto& part : current) made.values.emplace_back(part.size());
      return made;
    });
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.refused_part);
    return out.why;
  };
  EXPECT_NE(run_refused({t.part(0, {record_name(TxnId::of(1, node(1), node(1)))})}).find("reserved"), std::string::npos);
  EXPECT_NE(run_refused({t.part(0, {bytes("a")}), t.part(0, {bytes("b")})}).find("one slot"), std::string::npos);
  EXPECT_NE(run_refused({TxnPart{0, t.cluster.ids({1, 2, 3}), 0, {bytes("a")}}}).find("does not include this node"), std::string::npos);
  EXPECT_THROW(
      t.cluster.agreement(0).transact(
          Cluster::space, {}, [] { return uint64_t{1}; }, 1, [](const auto&) { return TxnChanged{}; }, 1000ms, t.world.io.get_executor(), [](TxnOutcome) {}),
      std::invalid_argument);
}

}  // namespace
}  // namespace dannan::agree
