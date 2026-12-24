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
#include <array>
#include <boost/asio/io_context.hpp>
#include <map>
#include <set>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/net/routes.h"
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

// Every member as one of 0.15 is: it knows no steps, so a node outside a set has nobody to make them.
std::optional<net::Message> makes_no_steps(size_t, net::MessageType type) {
  if (type == net::message::agree_step) return net::error_reply(501, "not_implemented", "no route for message type 36");
  return std::nullopt;
}

// An intent in a format a later build writes: the byte after the five of the mark.
Bytes later_intent() {
  auto out = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("2")});
  out.at(5) = 3;
  return out;
}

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
  // The mark alone makes it one: a value that has it and cannot be read is a lock this build does
  // not understand, and taking it for a plain value would write over it.
  auto truncated = encode_intent(with);
  truncated.pop_back();
  EXPECT_THROW(decode_intent(truncated), std::runtime_error);
  auto longer = encode_intent(with);
  longer.push_back(0);
  EXPECT_THROW(decode_intent(longer), std::runtime_error);
  const auto later = later_intent();
  EXPECT_TRUE(is_intent(later));
  EXPECT_FALSE(is_intent(std::span(later).first(4)));
  EXPECT_THROW(decode_intent(later), std::runtime_error);
  EXPECT_THROW(decode_intent(std::span(later).first(5)), std::runtime_error);
  EXPECT_FALSE(decode_intent(std::span(later).first(4)));
  auto past = encode_intent(Intent{TxnId{}, max_slots - 1, std::nullopt});
  EXPECT_TRUE(decode_intent(past));
  past = encode_intent(Intent{TxnId{}, max_slots, std::nullopt});
  EXPECT_THROW(decode_intent(past), std::runtime_error);
}

// What the name's changed_at was when the lock was laid, for a guard on it: format 2. Without it the intent is
// format 1 to the byte, which a 0.15 node reads.
TEST(Intents, CarryWhatTheyWereLaidOverInAFormatOfItsOwn) {
  Intent plain{TxnId::of(7, node(1), node(2)), 12, bytes("before")};
  EXPECT_EQ(encode_intent(plain).at(5), 1);
  EXPECT_FALSE(decode_intent(encode_intent(plain))->base);
  auto based = plain;
  based.base = Ballot{9, node(3), node(4)};
  const auto written = encode_intent(based);
  EXPECT_EQ(written.at(5), 2);
  EXPECT_EQ(decode_intent(written), based);
  EXPECT_NE(decode_intent(written), plain);
  // Laid over a name never written: known, and zero.
  based.base = Ballot{};
  based.kept.reset();
  EXPECT_EQ(encode_intent(based).at(5), 2);
  EXPECT_EQ(decode_intent(encode_intent(based)), based);
  auto truncated = written;
  truncated.pop_back();
  EXPECT_THROW(decode_intent(truncated), std::runtime_error);
  auto longer = written;
  longer.push_back(0);
  EXPECT_THROW(decode_intent(longer), std::runtime_error);
}

TEST(TxnRecords, RoundTripInEveryState) {
  TxnRecord pending;
  pending.expiry_stamp = 99;
  EXPECT_EQ(decode_record(encode_record(pending)), pending);
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.expiry_stamp = 100;
  committed.commit_stamp = 101;
  committed.floor = 98;
  committed.slots = {3, 1};
  committed.names = {{bytes("a"), bytes("b")}, {bytes("c")}};
  committed.values = {{bytes("1"), std::nullopt}, {bytes("3")}};
  EXPECT_EQ(decode_record(encode_record(committed)), committed);
  EXPECT_EQ(record_size(committed), encode_record(committed).size());
  EXPECT_EQ(record_size(pending), encode_record(pending).size());
  TxnRecord aborted;
  aborted.state = TxnState::aborted;
  EXPECT_EQ(decode_record(encode_record(aborted)), aborted);
}

TEST(TxnRecords, MalformedBytesAreRefused) {
  TxnRecord record;
  record.state = TxnState::committed;
  record.slots = {0};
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
  mismatched.slots = {0};
  mismatched.names = {{bytes("a")}};
  EXPECT_THROW(encode_record(mismatched), std::invalid_argument);
  mismatched.slots = {};
  mismatched.values = {{bytes("1")}};
  EXPECT_THROW(encode_record(mismatched), std::invalid_argument);
  // A part in a slot past the largest table.
  record.slots = {max_slots};
  EXPECT_THROW(decode_record(encode_record(record)), std::runtime_error);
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

  // `repeatable` as a transaction's own steps are, for a write that may meet another's on the name.
  Outcome set(size_t at, Slot slot, const Name& name, std::optional<Bytes> value, bool repeatable = false) {
    std::optional<Outcome> out;
    cluster.agreement(at).change(
        Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version,
        [value, repeatable](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, repeatable}; }, {}, 5000ms, world.io.get_executor(),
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
        Cluster::space, std::move(parts), {[this] { return ++clock; }, 60'000}, std::move(fn), 10000ms, world.io.get_executor(),
        [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    EXPECT_TRUE(out && resolved);
    return {out ? *out : TxnOutcome{}, resolved ? *resolved : std::string("never")};
  }
  TxnPart part(Slot slot, std::vector<Name> names) { return TxnPart{slot, cluster.genesis().nodes, Cluster::genesis_version, std::move(names)}; }

  // `slot` moved off the genesis set onto `nodes`, by node `at`.
  ReplicaSet move(size_t at, Slot slot, std::vector<identity::NodeId> nodes) {
    const auto to = ReplicaSet::of(std::move(nodes), Cluster::genesis_version + 1);
    std::optional<Outcome> out;
    cluster.agreement(at).transfer(Cluster::space, slot, cluster.genesis().nodes, Cluster::genesis_version, to.nodes, to.version, 5000ms,
                                   world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return to;
  }
  // What `name` holds in a slot that has moved to `set`, as node `at` of it reads it.
  std::optional<Bytes> get_on(size_t at, const ReplicaSet& set, Slot slot, const Name& name) {
    std::optional<Outcome> out;
    cluster.agreement(at).read(Cluster::space, slot, {name}, set.nodes, set.version, {}, 5000ms, world.io.get_executor(),
                               [&](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no answer");
    return out && out->committed ? out->values.at(0) : std::nullopt;
  }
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

// A name that an older live transaction holds for as long as this one may wait: this one aborts, saying
// which part, and every intent it laid goes back to the value it kept.
TEST(Transact, ANameLockedByAnotherAbortsAndRestores) {
  Txn t(62);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto other = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("2")});
  TxnRecord live;
  live.expiry_stamp = 2'000'000;
  ASSERT_TRUE(t.set(0, 3, record_name(TxnId::of(5, node(9), node(9))), encode_record(live)).committed);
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
    agreement.txn_abort(Cluster::space, intent, replicas, 0, now, 5000ms, t.world.io.get_executor(),
                        [&](std::optional<TxnState> s, TxnRecord, Outcome) { out = s; });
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
  // No record: gone, never aborted, since it may have committed and been cleared. An abort writes
  // nothing: a commit that finds no record is aborted already.
  const Intent orphan{TxnId::of(11, node(7), node(7)), 1, std::nullopt};
  EXPECT_EQ(state(orphan), TxnState::gone);
  EXPECT_EQ(abort(orphan, ~0ull), TxnState::gone);
  EXPECT_FALSE(t.get(1, record_name(orphan.id)));
  // Decided committed: an abort, however late, leaves it so.
  const Intent done{TxnId::of(12, node(7), node(7)), 3, std::nullopt};
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.slots = {1};
  committed.names = {{bytes("x")}};
  committed.values = {{bytes("new")}};
  ASSERT_TRUE(t.set(0, 3, record_name(done.id), encode_record(committed)).committed);
  EXPECT_EQ(abort(done, ~0ull), TxnState::committed);
  EXPECT_EQ(state(done), TxnState::committed);
}

// A transaction left half done, as a dead owner leaves it: its record, and an intent on each name.
struct LeftOver {
  Txn& t;
  TxnId id;
  TxnRecord record;
  std::optional<TxnState> state;
  Outcome outcome;
  bool told = false;

  LeftOver(Txn& txn, TxnState at, uint64_t stamp = 10, uint64_t expiry = 100) : t(txn), id(TxnId::of(stamp, node(7), node(7))) {
    record.state = at;
    record.expiry_stamp = expiry;
    if (at == TxnState::committed) {
      record.commit_stamp = 50;
      record.slots = {0, 1};
      record.names = {{bytes("a")}, {bytes("b")}};
      record.values = {{bytes("new a")}, {std::nullopt}};
    }
    if (at != TxnState::gone) {
      EXPECT_TRUE(t.set(0, 2, record_name(id), encode_record(record)).committed);
    }
    EXPECT_TRUE(t.set(0, 0, bytes("a"), encode_intent(intent("old a"))).committed);
    EXPECT_TRUE(t.set(0, 1, bytes("b"), encode_intent(intent("old b"))).committed);
  }
  Intent intent(const std::string& kept) const { return Intent{id, 2, bytes(kept)}; }
  std::optional<Bytes> held() { return t.get(2, record_name(id)); }
  // Finished by node `by`, which met its intent on "a".
  void finish(uint64_t now, size_t by = 1) {
    told = false;
    t.cluster.agreement(by).txn_finish(Cluster::space, intent("old a"), t.part(0, {bytes("a")}), {}, now, 5000ms, t.world.io.get_executor(),
                                       [this](std::optional<TxnState> s, TxnRecord, Outcome o) {
                                         state = s;
                                         outcome = std::move(o);
                                         told = true;
                                       });
    t.world.run_until([this] { return told; }, 4'000'000);
    EXPECT_TRUE(told);
  }
};

// Whoever meets one intent of a committed transaction finishes all of it, and may clear the record.
TEST(Finishing, ACommittedTransactionIsFinishedWhole) {
  Txn t(81);
  LeftOver left(t, TxnState::committed);
  left.finish(20);
  EXPECT_EQ(left.state, TxnState::committed);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_FALSE(t.get(1, bytes("b")));
  EXPECT_FALSE(left.held());
  // Again, by one that had read the intent before: nothing is left, and nothing is changed.
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("later")).committed);
  left.finish(20, 2);
  EXPECT_EQ(left.state, TxnState::gone);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("later"));
}

// A name written since it was resolved is not resolved again.
TEST(Finishing, ANameAlreadyResolvedIsLeft) {
  Txn t(82);
  LeftOver left(t, TxnState::committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("later")).committed);
  left.finish(20);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("later"));
}

// A live one is left as it is; past its expiry it is aborted, and where it was met given back.
TEST(Finishing, APendingTransactionIsAbortedOnlyPastItsExpiry) {
  Txn t(83);
  LeftOver left(t, TxnState::pending);
  left.finish(100);
  EXPECT_EQ(left.state, TxnState::pending);
  EXPECT_EQ(t.get(0, bytes("a")), encode_intent(left.intent("old a")));
  EXPECT_EQ(left.held(), encode_record(left.record));
  left.finish(101);
  EXPECT_EQ(left.state, TxnState::aborted);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("old a"));
  EXPECT_FALSE(left.held());
  // The other part, which no record names now: whoever meets it finds none, and gives it back.
  EXPECT_EQ(t.get(1, bytes("b")), encode_intent(left.intent("old b")));
}

TEST(Finishing, AnIntentWithNoRecordGoesBack) {
  Txn t(84);
  LeftOver left(t, TxnState::gone);
  left.finish(0);
  EXPECT_EQ(left.state, TxnState::gone);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("old a"));
  EXPECT_FALSE(left.held());
}

// A part that cannot be resolved keeps the record, or its new value would be lost with it.
TEST(Finishing, ARecordStaysUntilEveryPartIsResolved) {
  Txn t(85, 5);
  LeftOver left(t, TxnState::committed);
  // Slot 1 is now served by a set the finisher is not in, and no member of it makes steps.
  std::optional<Outcome> moved;
  t.cluster.agreement(0).transfer(Cluster::space, 1, t.cluster.genesis().nodes, Cluster::genesis_version, t.cluster.ids({0, 2, 3}),
                                  Cluster::genesis_version + 1, 5000ms, t.world.io.get_executor(), [&](Outcome o) { moved = std::move(o); });
  t.world.run_until([&] { return moved.has_value(); }, 4'000'000);
  ASSERT_TRUE(moved && moved->committed);
  t.cluster.refused = makes_no_steps;
  left.finish(20);
  EXPECT_EQ(left.state, TxnState::committed);
  EXPECT_FALSE(left.outcome.committed);
  EXPECT_NE(left.outcome.why.find("slot 1"), std::string::npos) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_EQ(left.held(), encode_record(left.record));
  // One in the set, told only of the genesis set, follows the move.
  left.finish(20, 2);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_FALSE(left.held());
}

// The same part, its set's members making steps: the finisher has one of them write it, and the record is cleared.
TEST(Finishing, APartServedWithoutTheFinisherIsFinishedByAMember) {
  Txn t(94, 5);
  LeftOver left(t, TxnState::committed);
  const auto away = t.move(0, 1, t.cluster.ids({0, 2, 3}));
  ASSERT_EQ(t.get_on(0, away, 1, bytes("b")), encode_intent(left.intent("old b")));
  left.finish(20);
  EXPECT_EQ(left.state, TxnState::committed);
  EXPECT_TRUE(left.outcome.committed) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_FALSE(t.get_on(0, away, 1, bytes("b")));
  EXPECT_FALSE(left.held());
}

// A caller that knows where slots are served is asked, for every slot but the one it met the intent in.
TEST(Finishing, TheCallersSetsAreUsed) {
  Txn t(93);
  LeftOver left(t, TxnState::committed);
  std::set<Slot> asked;
  std::optional<Outcome> out;
  auto serving = [&](Slot slot) {
    asked.insert(slot);
    return slot == 1 ? t.cluster.genesis() : ReplicaSet{};
  };
  t.cluster.agreement(1).txn_finish(Cluster::space, left.intent("old a"), t.part(0, {bytes("a")}), serving, 20, 5000ms, t.world.io.get_executor(),
                                    [&](std::optional<TxnState>, TxnRecord, Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(asked, (std::set<Slot>{1, 2}));
  EXPECT_FALSE(t.get(1, bytes("b")));
  EXPECT_THROW(t.cluster.agreement(1).txn_finish(Cluster::space, left.intent("old a"), t.part(0, {}), {}, 20, 5000ms, t.world.io.get_executor(),
                                                 [](std::optional<TxnState>, TxnRecord, Outcome) {}),
               std::invalid_argument);
}

// Aborting a live transaction is a call of its own, and never undoes a commit.
TEST(Finishing, ARevokeAbortsALiveTransactionAndNoOther) {
  for (const auto& [at, after] :
       {std::pair{TxnState::pending, TxnState::aborted}, std::pair{TxnState::committed, TxnState::committed}, std::pair{TxnState::gone, TxnState::gone}}) {
    Txn t(86);
    LeftOver left(t, at);
    std::optional<std::optional<TxnState>> out;
    t.cluster.agreement(1).txn_revoke(Cluster::space, left.intent("old a"), t.cluster.genesis().nodes, Cluster::genesis_version, 5000ms,
                                      t.world.io.get_executor(), [&](std::optional<TxnState> s, TxnRecord, Outcome) { out = s; });
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    ASSERT_TRUE(out);
    EXPECT_EQ(*out, after);
  }
}

// A tombstone over a lock would end before the commit it is then ordered after.
TEST(Finishing, AForgetLeavesANameThatIsLocked) {
  Txn t(87);
  LeftOver left(t, TxnState::pending);
  std::optional<Outcome> out;
  t.cluster.agreement(1).forget(Cluster::space, 0, {bytes("a")}, t.cluster.genesis().nodes, Cluster::genesis_version, 5000ms, t.world.io.get_executor(),
                                [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_TRUE(out->declined);
  EXPECT_NE(out->why.find("transaction"), std::string::npos) << out->why;
  EXPECT_EQ(t.get(0, bytes("a")), encode_intent(left.intent("old a")));
}

// The hybrid clock issues no stamp while the node's clock is out of bounds. Found so at the decide, the
// transaction aborts and its locks go back.
TEST(Transact, AClockThatRefusesAtTheDecideAborts) {
  Txn t(88);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  size_t asked = 0;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")})},
      {[&]() -> uint64_t {
         if (++asked > 1) throw std::runtime_error("the clock is out of bounds");
         return ++t.clock;
       },
       60'000},
      [](const auto&) { return TxnChanged{{{bytes("2")}}, {}, false}; }, 10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); },
      [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_NE(out->why.find("out of bounds"), std::string::npos) << out->why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
}

// Both names with "+" after what they held, so that each transaction's hand is seen in them.
TxnChanged appended(const std::vector<std::vector<std::optional<Bytes>>>& current) {
  TxnChanged made;
  for (const auto& part : current) {
    made.values.emplace_back();
    for (const auto& value : part) {
      auto next = value.value_or(Bytes{});
      next.push_back('+');
      made.values.back().push_back(std::move(next));
    }
  }
  return made;
}

// A dead owner's transaction that was decided is finished by the next to want one of its names, which
// then goes on from its values.
TEST(OlderWins, ACommittedTransactionInTheWayIsFinished) {
  Txn t(101);
  LeftOver left(t, TxnState::committed);
  const auto [out, resolved] = t.run({t.part(3, {bytes("c")}), t.part(0, {bytes("a")})}, appended, 1);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a+"));
  EXPECT_FALSE(t.get(1, bytes("b")));
  EXPECT_FALSE(left.held());
}

TEST(OlderWins, AnExpiredOrForgottenTransactionInTheWayIsUndone) {
  for (const auto at : {TxnState::pending, TxnState::aborted, TxnState::gone}) {
    Txn t(102);
    LeftOver left(t, at);
    const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended, 1);
    EXPECT_TRUE(out.committed) << out.why;
    EXPECT_EQ(resolved, "");
    EXPECT_EQ(t.get(0, bytes("a")), bytes("old a+"));
    EXPECT_EQ(t.get(1, bytes("b")), bytes("old b+"));
    EXPECT_FALSE(left.held());
  }
}

// A younger one is aborted though it has not expired, so the older never waits for it.
TEST(OlderWins, AYoungerTransactionInTheWayIsAborted) {
  Txn t(103);
  LeftOver left(t, TxnState::pending, 2'000'000, 9'000'000);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended, 1);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("old a+"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("old b+"));
  EXPECT_FALSE(left.held());
}

// An older live one is waited for, and what it decides is what this one then changes.
TEST(OlderWins, AnOlderTransactionInTheWayIsWaitedFor) {
  Txn t(104);
  LeftOver left(t, TxnState::pending, 10, 9'000'000);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(1).transact(
      Cluster::space, {t.part(0, {bytes("a")})}, {[&] { return ++t.clock; }, 60'000}, appended, 10000ms, t.world.io.get_executor(),
      [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  // Well within its deadline, however few steps that takes.
  const auto looked = t.world.now_ms() + 2'000;
  t.world.run_until([&] { return out.has_value() || t.world.now_ms() >= looked; }, 8'000'000);
  ASSERT_FALSE(out) << out->why;
  EXPECT_EQ(left.held(), encode_record(left.record));
  // Its owner decides at last, while the one that waits looks at the record again and again.
  left.record.state = TxnState::committed;
  left.record.commit_stamp = 50;
  left.record.slots = {0, 1};
  left.record.names = {{bytes("a")}, {bytes("b")}};
  left.record.values = {{bytes("new a")}, {bytes("new b")}};
  ASSERT_TRUE(t.set(0, 2, record_name(left.id), encode_record(left.record), true).committed);
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a+"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("new b"));
}

// With no stamp to judge an expiry by, nobody's is judged: an older one that has expired is left.
TEST(OlderWins, AClockThatRefusesJudgesNoExpiry) {
  Txn t(105);
  LeftOver left(t, TxnState::pending);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  size_t asked = 0;
  t.cluster.agreement(1).transact(
      Cluster::space, {t.part(0, {bytes("a")})},
      {[&]() -> uint64_t {
         if (++asked > 1) throw std::runtime_error("the clock is out of bounds");
         return ++t.clock;
       },
       60'000},
      appended, 2000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(out->committed);
  EXPECT_NE(out->why.find("another transaction"), std::string::npos) << out->why;
  EXPECT_GT(asked, 1u);
  EXPECT_EQ(left.held(), encode_record(left.record));
  EXPECT_EQ(t.get(0, bytes("a")), encode_intent(left.intent("old a")));
}

// Its record in a format this build does not know: told at once, and nothing of it touched.
TEST(OlderWins, AnUnreadableRecordInTheWayAbortsAtOnce) {
  Txn t(106);
  LeftOver left(t, TxnState::gone);
  ASSERT_TRUE(t.set(0, 2, record_name(left.id), Bytes{99, 1, 2}).committed);
  const auto before = t.clock;
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")})}, appended, 1);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("format"), std::string::npos) << out.why;
  EXPECT_LE(t.clock, before + 2);
  EXPECT_EQ(left.held(), (Bytes{99, 1, 2}));
  EXPECT_EQ(t.get(0, bytes("a")), encode_intent(left.intent("old a")));
}

// The other's slots are looked for where the caller says.
TEST(OlderWins, TheCallersSetsAreUsed) {
  Txn t(107);
  LeftOver left(t, TxnState::committed);
  std::set<Slot> asked;
  std::optional<TxnOutcome> out;
  auto serving = [&](Slot slot) {
    asked.insert(slot);
    return t.cluster.genesis();
  };
  t.cluster.agreement(1).transact(Cluster::space, {t.part(0, {bytes("a")})}, {[&] { return ++t.clock; }, 60'000, serving}, appended, 10000ms,
                                  t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(asked, (std::set<Slot>{1, 2}));
}

// Two that lock each other's names in opposite orders: the older commits, the younger is aborted or
// follows it, and neither is left waiting for the other. Whatever the order of their steps, each
// name shows exactly the transactions that committed.
TEST(OlderWins, TwoThatCrossNeverWaitForEachOther) {
  for (uint64_t seed = 200; seed < 240; ++seed) {
    Txn t(seed);
    std::array<std::optional<TxnOutcome>, 2> out;
    std::array<std::optional<std::string>, 2> resolved;
    for (size_t i = 0; i < 2; ++i) {
      std::vector<TxnPart> parts{t.part(0, {bytes("a")}), t.part(1, {bytes("b")})};
      if (i == 1) std::swap(parts[0], parts[1]);
      t.cluster.agreement(i).transact(
          Cluster::space, parts, {[&] { return ++t.clock; }, 1'000'000}, appended, 10000ms, t.world.io.get_executor(),
          [&, i](TxnOutcome o) { out[i] = std::move(o); }, [&, i](std::string why) { resolved[i] = std::move(why); });
    }
    t.world.run_until([&] { return out[0] && out[1] && resolved[0] && resolved[1]; }, 8'000'000);
    ASSERT_TRUE(out[0] && out[1] && resolved[0] && resolved[1]) << seed;
    EXPECT_TRUE(out[0]->committed) << seed << ": " << out[0]->why;
    const Bytes seen(size_t(out[0]->committed) + size_t(out[1]->committed), '+');
    EXPECT_EQ(t.get(0, bytes("a")), seen) << seed;
    EXPECT_EQ(t.get(1, bytes("b")), seen) << seed;
  }
}

// What another left in the way is out of it once the name met is resolved. Its other slot, which nobody
// can reach, holds up neither this transaction nor anyone else's of the slots that can be.
TEST(OlderWins, ASlotThatCannotBeReachedHoldsUpNoOther) {
  Txn t(108, 5);
  LeftOver left(t, TxnState::committed);
  t.move(1, 1, t.cluster.ids({1, 3, 4}));
  for (const size_t to : {3, 4}) t.cluster.block(1, to);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")})}, appended, 1);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a+"));
  // The record stays for the name that still needs it.
  EXPECT_EQ(left.held(), encode_record(left.record));
}

// A slot served by a newer set than the caller knew: the transaction follows it, the record's slot as
// any other, and says where it went.
TEST(Moves, APartMovedBeforeItsLockIsFollowed) {
  Txn t(111, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto first = t.move(1, 0, t.cluster.ids({0, 1, 2}));
  const auto second = t.move(1, 1, t.cluster.ids({0, 3, 4}));
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  using Moved = std::vector<std::pair<Slot, ReplicaSet>>;
  EXPECT_EQ(out.moved, (Moved{{0, first}, {1, second}}));
  EXPECT_EQ(t.get_on(0, first, 0, bytes("a")), bytes("1+"));
  EXPECT_EQ(t.get_on(0, second, 1, bytes("b")), bytes("2+"));
  EXPECT_FALSE(t.get_on(0, first, 0, record_name(out.id)));
}

// Its lock went out in one round to a set with a member that cannot be heard, so nobody can say the lock
// was not taken there. It is followed all the same: a lock laid twice is laid once.
TEST(Moves, ALockThatMayHaveBeenTakenIsFollowed) {
  Txn t(115, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto second = t.move(1, 1, t.cluster.ids({0, 3, 4}));
  t.cluster.block(0, 2);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1+"));
  EXPECT_EQ(t.get_on(0, second, 1, bytes("b")), bytes("2+"));
}

// Moved with the locks laid: the record and the intents go with their slots, and the decide finds them.
TEST(Moves, ASlotMovedBetweenTheLockAndTheDecideIsFollowed) {
  Txn t(112, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto& current) {
        // The decision reaches nobody until both slots have moved.
        for (const size_t to : {1, 2, 3, 4}) t.cluster.block(0, to);
        computed = true;
        return appended(current);
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return computed; }, 4'000'000);
  ASSERT_TRUE(computed);
  const auto first = t.move(1, 0, t.cluster.ids({0, 1, 2}));
  const auto second = t.move(1, 1, t.cluster.ids({0, 3, 4}));
  ASSERT_FALSE(out) << "decided before its slots moved";
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  ASSERT_TRUE(out->committed) << out->why;
  EXPECT_EQ(*resolved, "");
  EXPECT_EQ(t.get_on(0, first, 0, bytes("a")), bytes("1+"));
  EXPECT_EQ(t.get_on(0, second, 1, bytes("b")), bytes("2+"));
  EXPECT_FALSE(t.get_on(0, first, 0, record_name(out->id)));
}

// Moved once it was answered: what is left to resolve is resolved where it now is.
TEST(Moves, ASlotMovedBeforeTheResolveIsFollowed) {
  Txn t(113, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000}, appended, 10000ms, t.world.io.get_executor(),
      [&](TxnOutcome o) {
        out = std::move(o);
        for (const size_t to : {1, 2, 3, 4}) t.cluster.block(0, to);
      },
      [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  ASSERT_TRUE(out->committed) << out->why;
  const auto first = t.move(1, 0, t.cluster.ids({0, 1, 2}));
  const auto second = t.move(1, 1, t.cluster.ids({0, 3, 4}));
  ASSERT_FALSE(resolved) << "resolved before its slots moved";
  t.cluster.unblock_all();
  t.world.run_until([&] { return resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(resolved);
  EXPECT_EQ(*resolved, "");
  EXPECT_EQ(t.get_on(0, first, 0, bytes("a")), bytes("1+"));
  EXPECT_EQ(t.get_on(0, second, 1, bytes("b")), bytes("2+"));
  EXPECT_FALSE(t.get_on(0, first, 0, record_name(out->id)));
}

// A dead owner's record whose slot has moved since: whoever meets an intent begins at the set it knows,
// and is sent on to where the record now is.
TEST(Moves, ADeadOwnersRecordIsFoundWhereItsSlotWent) {
  Txn t(520, 5);
  LeftOver left(t, TxnState::committed);
  const auto set = t.move(1, 2, t.cluster.ids({1, 2, 3}));
  t.cluster.crash(0);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")})}, appended, 1);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  t.world.run_until([] { return false; }, 20'000);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a+"));
  EXPECT_FALSE(t.get(1, bytes("b")));
  EXPECT_FALSE(t.get_on(1, set, 2, record_name(left.id)));
}

// Moved to a set this node is not in, whose members make no steps: it may lock nothing there, so it gives up at
// once and says where the slot went.
TEST(Moves, APartMovedAwayFromThisNodeAbortsAndSaysWhere) {
  Txn t(114, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto away = t.move(1, 1, t.cluster.ids({1, 2, 3}));
  t.cluster.refused = makes_no_steps;
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("not in the set"), std::string::npos) << out.why;
  using Moved = std::vector<std::pair<Slot, ReplicaSet>>;
  EXPECT_EQ(out.moved, (Moved{{1, away}}));
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
}

// The same move, its set's members making steps: the transaction follows the slot there and commits, and says where
// it went.
TEST(Moves, APartMovedAwayFromThisNodeIsChangedByAMember) {
  Txn t(115, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto away = t.move(1, 1, t.cluster.ids({1, 2, 3}));
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, appended);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  using Moved = std::vector<std::pair<Slot, ReplicaSet>>;
  EXPECT_EQ(out.moved, (Moved{{1, away}}));
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1+"));
  EXPECT_EQ(t.get_on(1, away, 1, bytes("b")), bytes("2+"));
}

// The caller's executor is only where it is answered. One that is busy, or that runs on many threads,
// neither holds the locks nor runs two of a transaction's steps at once.
TEST(Transact, OnlyItsAnswersNeedTheCallersExecutor) {
  Txn t(89);
  boost::asio::io_context callers;
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [](const auto&) { return TxnChanged{{{bytes("1")}, {bytes("2")}}, {}, false}; }, 10000ms, callers.get_executor(),
      [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([] { return false; }, 20'000);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("2"));
  EXPECT_FALSE(out || resolved);
  callers.run();
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(*resolved, "");
}

TEST(Finishing, OnlyItsAnswerNeedsTheCallersExecutor) {
  Txn t(90);
  LeftOver left(t, TxnState::committed);
  boost::asio::io_context callers;
  std::optional<Outcome> out;
  t.cluster.agreement(1).txn_finish(Cluster::space, left.intent("old a"), t.part(0, {bytes("a")}), {}, 20, 5000ms, callers.get_executor(),
                                    [&](std::optional<TxnState>, TxnRecord, Outcome o) { out = std::move(o); });
  t.world.run_until([] { return false; }, 20'000);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_FALSE(left.held());
  EXPECT_FALSE(out);
  callers.run();
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->committed) << out->why;
}

// A part whose intents a hosted system laid itself: the record cannot say where they are.
TEST(Finishing, APartWithoutNamesIsLeftToTheSystemThatLaidIt) {
  Txn t(91);
  LeftOver left(t, TxnState::gone);
  left.record.state = TxnState::committed;
  left.record.slots = {0, 3};
  left.record.names = {{bytes("a")}, {}};
  left.record.values = {{bytes("new a")}, {}};
  ASSERT_TRUE(t.set(0, 2, record_name(left.id), encode_record(left.record)).committed);
  left.finish(20);
  EXPECT_EQ(left.state, TxnState::committed);
  EXPECT_FALSE(left.outcome.committed);
  EXPECT_NE(left.outcome.why.find("slot 3"), std::string::npos) << left.outcome.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("new a"));
  EXPECT_TRUE(left.held());
}

// A record is another node's bytes: a slot past this cluster's table is told, not thrown.
TEST(Finishing, ASlotPastTheTableIsToldAndNotThrown) {
  Txn t(92);
  LeftOver left(t, TxnState::gone);
  left.record.state = TxnState::committed;
  left.record.slots = {900};
  left.record.names = {{bytes("a")}};
  left.record.values = {{bytes("new a")}};
  ASSERT_TRUE(t.set(0, 2, record_name(left.id), encode_record(left.record)).committed);
  left.finish(20);
  EXPECT_FALSE(left.outcome.committed);
  EXPECT_NE(left.outcome.why.find("slot 900"), std::string::npos) << left.outcome.why;
  EXPECT_TRUE(left.held());
}

// The name of the one record a store holds in `slot`; empty when it holds none.
Name record_in(Cluster& cluster, size_t at, Slot slot) {
  Name out;
  cluster.store(at).each_name([&](Slot in, const std::string& name, const AcceptorState& state) {
    const Name held(name.begin(), name.end());
    if (in == slot && state.has_value && is_reserved(held)) out = held;
  });
  return out;
}

// A commit that finds its record gone: another aborted the transaction and cleared it, and may have
// given its names back since. It must not write the record afresh, committed.
TEST(Transact, ACommitWhoseRecordIsGoneIsAborted) {
  Txn t(66);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        // Every lock is laid. The decision now reaches nobody until the record has been cleared.
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return computed; }, 4'000'000);
  ASSERT_TRUE(computed);
  auto record = record_in(t.cluster, 1, 0);
  if (record.empty()) record = record_in(t.cluster, 2, 0);
  ASSERT_FALSE(record.empty());
  ASSERT_TRUE(t.set(1, 0, record, std::nullopt).committed);
  ASSERT_FALSE(out) << "decided before its record was cleared";
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown) << out->why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("2"));
  EXPECT_FALSE(t.get(0, record));
}

// The record is laid before any other part's intent, so whoever meets an intent can read where its
// transaction stands. The two parts are on sets that share only the proposer, and the record's is slow.
TEST(Transact, NoIntentIsLaidBeforeTheRecord) {
  Txn t(67, 5);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto record_set = t.cluster.ids({0, 1, 2});
  const auto other_set = t.cluster.ids({0, 3, 4});
  for (const auto& [slot, set] : {std::pair{Slot{0}, record_set}, std::pair{Slot{1}, other_set}}) {
    std::optional<Outcome> moved;
    t.cluster.agreement(0).transfer(Cluster::space, slot, t.cluster.genesis().nodes, Cluster::genesis_version, set, Cluster::genesis_version + 1, 5000ms,
                                    t.world.io.get_executor(), [&](Outcome o) { moved = std::move(o); });
    t.world.run_until([&] { return moved.has_value(); }, 4'000'000);
    ASSERT_TRUE(moved && moved->committed);
  }
  for (const size_t to : {1, 2}) t.cluster.hold(0, to);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(0).transact(
      Cluster::space, {TxnPart{0, record_set, Cluster::genesis_version + 1, {bytes("a")}}, TxnPart{1, other_set, Cluster::genesis_version + 1, {bytes("b")}}},
      {[&] { return ++t.clock; }, 60'000}, [](const auto& current) { return TxnChanged{{{current[1][0]}, {current[0][0]}}, {}, false}; }, 10000ms,
      t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  // Long enough for the second part's lock to commit many times over, were it sent.
  bool later = false;
  t.world.after(2000, [&] { later = true; });
  t.world.run_until([&] { return later; }, 4'000'000);
  ASSERT_TRUE(later);
  for (const size_t at : {0, 3, 4}) {
    const auto held = t.cluster.store(at).state(1, bytes("b"));
    ASSERT_TRUE(held);
    EXPECT_TRUE(!held->value || !decode_intent(*held->value)) << "node " << at << " holds an intent whose record is not laid";
  }
  for (const size_t to : {1, 2}) t.cluster.release(0, to);
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(*resolved, "");
}

// A lock that was taken, its answers lost, and that another has since taken back and written over:
// the retry finds its own accept below the value there, which is no lock of this transaction's. The
// function is never shown it.
TEST(Transact, ALockTakenBackBeforeItIsHeardAborts) {
  Txn t(80);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  const auto locked = [&](size_t at) {
    const auto held = t.cluster.store(at).state(1, bytes("b"));
    return held && held->value && decode_intent(*held->value).has_value();
  };
  // This node's own acceptor has it first; from here the others' answers are lost, not what they took.
  t.world.run_until([&] { return locked(0); }, 4'000'000);
  for (const size_t from : {1, 2}) t.cluster.block(from, 0);
  t.world.run_until([&] { return locked(1) && locked(2); }, 4'000'000);
  ASSERT_TRUE(locked(1) && locked(2));
  ASSERT_FALSE(computed) << "the lock was heard before its answers were lost";
  ASSERT_TRUE(t.set(1, 1, bytes("b"), bytes("9")).committed);
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(computed);
  EXPECT_FALSE(out->committed);
  EXPECT_EQ(out->refused_part, 1u);
  EXPECT_NE(out->why.find("taken back"), std::string::npos) << out->why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("9"));
}

// The answer comes at the decision; what is left of the caller's deadline says nothing of how long
// the intents may take to resolve.
TEST(Transact, ResolvesPastTheCallersDeadline) {
  Txn t(68);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; }, 2000ms, t.world.io.get_executor(),
      [&](TxnOutcome o) {
        out = std::move(o);
        // Answered: from here nobody hears the owner, nor it them, until well past its deadline.
        for (const size_t to : {1, 2}) {
          t.cluster.block(0, to);
          t.cluster.block(to, 0);
        }
        t.world.after(4000, [&] { t.cluster.unblock_all(); });
      },
      [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(*resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("3"));
  EXPECT_EQ(t.get(1, bytes("b")), bytes("4"));
}

// A function that cannot be used aborts the transaction, saying why, and every name is given back.
TEST(Transact, AFunctionThatFailsAborts) {
  const auto forged = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("forged")});
  const std::vector<std::pair<std::function<TxnChanged()>, std::string>> cases{
      {[]() -> TxnChanged { throw std::runtime_error("no such row"); }, "no such row"},
      {[] { return TxnChanged{{{bytes("3")}}, {}, false}; }, "parts"},
      {[] { return TxnChanged{{{bytes("3")}, {}}, {}, false}; }, "names"},
      // A value that is itself an intent would be taken for a transaction's.
      {[&] { return TxnChanged{{{bytes("3")}, {forged}}, {}, false}; }, "intent"},
  };
  for (const auto& [fn, says] : cases) {
    SCOPED_TRACE(says);
    Txn t(69);
    ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
    const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [&fn](const auto&) { return fn(); });
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown);
    EXPECT_NE(out.why.find(says), std::string::npos) << out.why;
    EXPECT_EQ(resolved, "");
    EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
    EXPECT_FALSE(t.get(1, bytes("b")));
    EXPECT_FALSE(t.get(0, record_name(out.id)));
  }
}

// An intent written by a later build is a lock all the same: not written over, and said.
TEST(Transact, AnIntentItCannotReadAbortsAndIsLeft) {
  Txn t(70);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), later_intent()).committed);
  const auto [out, resolved] =
      t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; });
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("intent"), std::string::npos) << out.why;
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(t.get(1, bytes("b")), later_intent());
}

// A record this build cannot read has no state to tell: said as a failure, and left as it is.
TEST(Transact, ARecordItCannotReadIsSaidAndLeft) {
  Txn t(71);
  const Intent intent{TxnId::of(10, node(7), node(7)), 2, bytes("kept")};
  const auto unreadable = bytes("\x09 a later build's record");
  ASSERT_TRUE(t.set(0, 2, record_name(intent.id), unreadable).committed);
  bool read = false;
  bool aborted = false;
  t.cluster.agreement(0).txn_state(Cluster::space, intent, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(),
                                   [&](std::optional<TxnState> state, TxnRecord, Outcome out) {
                                     read = true;
                                     EXPECT_FALSE(state);
                                     EXPECT_NE(out.why.find("record"), std::string::npos) << out.why;
                                   });
  t.cluster.agreement(0).txn_abort(Cluster::space, intent, t.cluster.genesis().nodes, 0, ~0ull, 5000ms, t.world.io.get_executor(),
                                   [&](std::optional<TxnState> state, TxnRecord, Outcome out) {
                                     aborted = true;
                                     EXPECT_FALSE(state);
                                     EXPECT_NE(out.why.find("record"), std::string::npos) << out.why;
                                   });
  t.world.run_until([&] { return read && aborted; }, 4'000'000);
  EXPECT_TRUE(read && aborted);
  EXPECT_EQ(t.get(2, record_name(intent.id)), unreadable);
}

// What one record cannot carry is refused before anything is laid.
TEST(Transact, MorePartsOrNamesThanARecordCarriesAreRefused) {
  Txn t(72);
  const auto never = [](const auto&) -> TxnChanged { throw std::logic_error("run"); };
  std::vector<TxnPart> parts(257, t.part(0, {bytes("a")}));
  const auto [many, first] = t.run(std::move(parts), never);
  EXPECT_FALSE(many.committed);
  EXPECT_NE(many.why.find("256"), std::string::npos) << many.why;
  EXPECT_EQ(first, "");
  // The first part's change carries the record beside its names.
  for (const auto& [part, count] : {std::pair{size_t{0}, max_names}, std::pair{size_t{1}, max_names + 1}}) {
    std::vector<Name> names;
    for (uint32_t i = 0; i < count; ++i) names.push_back(bytes("n" + std::to_string(i)));
    std::vector<TxnPart> two{t.part(0, {bytes("a")}), t.part(1, {bytes("b")})};
    two[part].names = std::move(names);
    const auto [out, resolved] = t.run(std::move(two), never);
    EXPECT_FALSE(out.committed);
    EXPECT_EQ(out.refused_part, part);
    EXPECT_NE(out.why.find(std::to_string(max_names)), std::string::npos) << out.why;
    EXPECT_EQ(resolved, "");
  }
  EXPECT_TRUE(record_in(t.cluster, 0, 0).empty());
}

// The decided record is one value, so all the new values together are bounded by one value's size.
TEST(Transact, NewValuesPastOneValuesSizeAbort) {
  Txn t(73);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) {
    TxnChanged made;
    for (int part = 0; part < 2; ++part) {
      made.values.emplace_back();
      made.values.back().emplace_back(Bytes(max_value / 2, 0));
    }
    return made;
  });
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find(std::to_string(max_value)), std::string::npos) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
}

// A hosted system is told of its own names and never of a transaction's record.
TEST(Transact, NoNoticeIsSentForTheRecord) {
  Txn t(74);
  std::vector<Notice> told;
  t.cluster.options_for = [&](size_t i) {
    ServeOptions options;
    if (i == 1) {
      options.on_committed = [&](Notice notice) { told.push_back(std::move(notice)); };
      options.executor = t.world.io.get_executor();
    }
    return options;
  };
  for (size_t i = 0; i < t.cluster.size(); ++i) {
    t.cluster.crash(i);
    t.cluster.restart(i);
  }
  const auto [out, resolved] =
      t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; });
  ASSERT_TRUE(out.committed) << out.why;
  const auto until = t.world.now_ms() + 5000;
  t.world.run_until([&] { return t.world.now_ms() >= until; }, 2'000'000);
  size_t values = 0;
  for (const auto& notice : told) {
    EXPECT_FALSE(is_reserved(notice.name));
    if (notice.value == bytes("3") || notice.value == bytes("4")) ++values;
  }
  EXPECT_EQ(values, 2u);
}

// Every node asks for notices, and each one told is kept with the node it reached.
std::vector<std::pair<size_t, Notice>>& subscribe_all(Txn& t, std::vector<std::pair<size_t, Notice>>& told) {
  t.cluster.options_for = [&t, &told](size_t i) {
    ServeOptions options;
    options.on_committed = [&told, i](Notice notice) { told.emplace_back(i, std::move(notice)); };
    options.executor = t.world.io.get_executor();
    return options;
  };
  for (size_t i = 0; i < t.cluster.size(); ++i) {
    t.cluster.crash(i);
    t.cluster.restart(i);
  }
  return told;
}

void settle(Txn& t, uint64_t ms = 5000) {
  const auto until = t.world.now_ms() + ms;
  t.world.run_until([&] { return t.world.now_ms() >= until; }, 2'000'000);
}

// 0.16.0: the notice of a commit that resolves a transaction's intents names the transaction and how
// many of the commit's names it resolves (one part's), so a receiver holding them all knows it has the
// part; the notices that lay the intents, and a plain change's, name none.
TEST(Transact, AResolutionNoticeNamesItsTransactionAndHowManyNamesItResolves) {
  Txn t(381);
  std::vector<std::pair<size_t, Notice>> told;
  subscribe_all(t, told);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a"), bytes("c")}), t.part(1, {bytes("b")})},
                                     [](const auto&) { return TxnChanged{{{bytes("3"), bytes("5")}, {bytes("4")}}, {}, false}; });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  settle(t);
  std::map<std::string, size_t> resolving;
  size_t plain = 0;
  for (const auto& [at, notice] : told) {
    SCOPED_TRACE(std::string(notice.name.begin(), notice.name.end()));
    const bool lock = notice.value && is_intent(*notice.value);
    if (lock || notice.value == bytes("1")) {
      EXPECT_FALSE(notice.resolved_txn);
      EXPECT_EQ(notice.resolved_count, 0u);
      if (!lock) ++plain;
      continue;
    }
    ASSERT_TRUE(notice.resolved_txn);
    EXPECT_EQ(*notice.resolved_txn, out.id);
    EXPECT_EQ(notice.resolved_count, notice.slot == 0 ? 2u : 1u);
    ++resolving[std::string(notice.name.begin(), notice.name.end())];
  }
  EXPECT_EQ(plain, 3u);
  EXPECT_EQ(resolving, (std::map<std::string, size_t>{{"a", 3}, {"b", 3}, {"c", 3}}));
}

// An abort's resolution, giving each name back what it kept, says so too.
TEST(Transact, AnAbortsResolutionNoticeNamesItsTransaction) {
  Txn t(382);
  std::vector<std::pair<size_t, Notice>> told;
  subscribe_all(t, told);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto other = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("2")});
  TxnRecord live;
  live.expiry_stamp = 2'000'000;
  ASSERT_TRUE(t.set(0, 3, record_name(TxnId::of(5, node(9), node(9))), encode_record(live)).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), other).committed);
  const auto [out, resolved] =
      t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; });
  ASSERT_FALSE(out.committed);
  settle(t);
  size_t restored = 0;
  bool locked = false;
  for (const auto& [at, notice] : told) {
    if (notice.name != bytes("a")) continue;
    if (notice.value && is_intent(*notice.value)) {
      locked = true;
      continue;
    }
    if (!locked) continue;
    ASSERT_EQ(notice.value, bytes("1"));
    ASSERT_TRUE(notice.resolved_txn);
    EXPECT_EQ(*notice.resolved_txn, out.id);
    EXPECT_EQ(notice.resolved_count, 1u);
    ++restored;
  }
  EXPECT_TRUE(locked);
  EXPECT_EQ(restored, 3u);
}

// A node whose notice advert is 0.15's is never sent the fields, which its build cannot read: it is
// told of the resolution as before.
TEST(Transact, ANodeThatAdvertisesNoticesAsBeforeIsToldResolutionsWithoutTheFields) {
  Txn t(383);
  std::vector<std::pair<size_t, Notice>> told;
  subscribe_all(t, told);
  t.cluster.set_advert(2, Agreement::notice_advert(Cluster::space), net::Bytes{1});
  const auto [out, resolved] =
      t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; });
  ASSERT_TRUE(out.committed) << out.why;
  settle(t);
  std::map<size_t, size_t> resolutions;
  for (const auto& [at, notice] : told) {
    if (notice.value != bytes("3") && notice.value != bytes("4")) continue;
    ++resolutions[at];
    EXPECT_EQ(notice.resolved_txn.has_value(), at != 2) << at;
  }
  EXPECT_EQ(resolutions, (std::map<size_t, size_t>{{0, 2}, {1, 2}, {2, 2}}));
}

// An accept that reached one acceptor and never committed, adopted by another node's strict read, is
// chosen by that read: every node that asks for notices is told of it, with no previous version, as
// it may be held already: a repair (0.16.0; before, a read sent no notice and the value was never told).
TEST(Transact, ALateAcceptAdoptedByAStrictReadIsToldToEverySubscriber) {
  Txn t(384);
  std::vector<std::pair<size_t, Notice>> told;
  subscribe_all(t, told);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("old")).committed);
  settle(t);
  told.clear();
  // Node 0's accepts reach its own acceptor only.
  t.cluster.holding = [](size_t from, size_t to, net::MessageType type) { return from == 0 && to != 0 && type == net::message::agree_accept; };
  std::optional<Outcome> lost;
  t.cluster.agreement(0).change(
      Cluster::space, 0, {bytes("a")}, t.cluster.genesis().nodes, Cluster::genesis_version,
      [](std::span<const std::optional<Bytes>>) { return Changed{{bytes("late")}, {}, {}, true}; }, {}, 400ms, t.world.io.get_executor(),
      [&](Outcome o) { lost = std::move(o); });
  t.world.run_until([&] { return lost.has_value(); }, 4'000'000);
  ASSERT_TRUE(lost);
  ASSERT_FALSE(lost->committed);
  t.cluster.holding = nullptr;
  told.clear();
  // Node 1's read is answered by itself and node 0, which holds the accept.
  t.cluster.hold(1, 2);
  EXPECT_EQ(t.get(0, bytes("a")), bytes("late"));
  t.cluster.release(1, 2);
  settle(t);
  std::set<size_t> reached;
  for (const auto& [at, notice] : told) {
    if (notice.name != bytes("a") || notice.value != bytes("late")) continue;
    EXPECT_TRUE(notice.previous.empty());
    EXPECT_TRUE(notice.repair);
    reached.insert(at);
  }
  EXPECT_EQ(reached, (std::set<size_t>{0, 1, 2}));
}

// A reader at a snapshot that meets a pending transaction's intent takes the value it kept, so the
// transaction may not then commit at or below that snapshot: the read leaves its stamp on the record.
// Never lowered, and a decided record, or none, is left as it is.
TEST(Snapshots, AReadAtOneRaisesAPendingRecordsFloor) {
  Txn t(76);
  const auto read = [&](const Intent& intent, std::optional<uint64_t> at) {
    std::optional<std::pair<std::optional<TxnState>, TxnRecord>> out;
    t.cluster.agreement(1).txn_state(
        Cluster::space, intent, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(),
        [&](std::optional<TxnState> state, TxnRecord record, Outcome) { out = {state, std::move(record)}; }, at);
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    EXPECT_TRUE(out);
    return out ? *out : std::pair<std::optional<TxnState>, TxnRecord>{};
  };
  const Intent intent{TxnId::of(10, node(7), node(7)), 2, bytes("kept")};
  TxnRecord pending;
  pending.expiry_stamp = 100;
  ASSERT_TRUE(t.set(0, 2, record_name(intent.id), encode_record(pending)).committed);
  for (const auto& [at, floor] :
       std::vector<std::pair<std::optional<uint64_t>, uint64_t>>{{std::nullopt, 0}, {50, 50}, {20, 50}, {std::nullopt, 50}, {70, 70}}) {
    SCOPED_TRACE(floor);
    const auto [state, record] = read(intent, at);
    EXPECT_EQ(state, TxnState::pending);
    EXPECT_EQ(record.floor, floor);
    EXPECT_EQ(record.expiry_stamp, 100u);
  }
  const auto held = t.get(2, record_name(intent.id));
  ASSERT_TRUE(held);
  EXPECT_EQ(decode_record(*held).floor, 70u);

  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.commit_stamp = 60;
  committed.floor = 50;
  ASSERT_TRUE(t.set(0, 2, record_name(intent.id), encode_record(committed)).committed);
  const auto [state, record] = read(intent, 90);
  EXPECT_EQ(state, TxnState::committed);
  EXPECT_EQ(record.commit_stamp, 60u);
  EXPECT_EQ(t.get(2, record_name(intent.id)), encode_record(committed));

  const Intent orphan{TxnId::of(11, node(7), node(7)), 1, std::nullopt};
  EXPECT_EQ(read(orphan, 90).first, TxnState::gone);
  EXPECT_FALSE(t.get(1, record_name(orphan.id)));
  EXPECT_THROW(read(intent, ~0ull), std::invalid_argument);
}

// The floor raised after the function ran and before the decide is taken: the commit is above it all
// the same, since its stamp is worked out from the record it replaces.
TEST(Snapshots, ACommitIsAboveEveryFloorItsRecordCarries) {
  Txn t(77);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return computed; }, 4'000'000);
  ASSERT_TRUE(computed);
  auto name = record_in(t.cluster, 1, 0);
  if (name.empty()) name = record_in(t.cluster, 2, 0);
  ASSERT_FALSE(name.empty());
  Intent met;
  std::copy(name.end() - 40, name.end(), met.id.bytes.begin());
  constexpr uint64_t snapshot = 5'000'000;
  std::optional<TxnState> state;
  t.cluster.agreement(1).txn_state(
      Cluster::space, met, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(), [&](std::optional<TxnState> s, TxnRecord, Outcome) { state = s; },
      snapshot);
  t.world.run_until([&] { return state.has_value(); }, 4'000'000);
  ASSERT_EQ(state, TxnState::pending);
  ASSERT_FALSE(out) << "decided before the reader came";
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_GT(out->commit_stamp, snapshot);
}

// A transaction of node 0's on "a" in slot 0 and "b" in slot 1, whose first lock is taken by every acceptor
// and heard by none: the owner waits out a first round of 4 s and tries again. Meanwhile node 1 reads at a
// snapshot, takes the kept value, and aborts it. Cleared records are forgotten one at a time.
struct FirstLockUnheard {
  static constexpr uint64_t snapshot = 5'000'000;
  static constexpr uint64_t first_round_ms = 4000;
  Txn t;
  Intent ours;
  uint64_t began = 0;
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;

  explicit FirstLockUnheard(uint64_t seed) : t(seed) {
    t.cluster.tuning_for = [](size_t) {
      Agreement::Tuning tuning;
      tuning.txn_cleared_batch = 1;
      tuning.first_round = std::chrono::milliseconds(first_round_ms);
      return tuning;
    };
    for (size_t i = 0; i < t.cluster.size(); ++i) t.cluster.restart(i);
    EXPECT_TRUE(t.set(1, 0, bytes("a"), bytes("1")).committed);
    EXPECT_TRUE(t.set(1, 1, bytes("b"), bytes("2")).committed);
    // The answers those writes did not wait for, gone by.
    pass(100);
    // The first promise from another node is the majority: from then on the owner hears nobody.
    t.cluster.altered = [this](size_t to, net::MessageType type, net::Bytes answer) {
      if (to != 0 && type == net::message::agree_prepare && !decode_prepare_answer(answer).refused)
        for (const size_t from : {1, 2}) t.cluster.block(from, 0);
      return answer;
    };
    began = t.world.now_ms();
    t.cluster.agreement(0).transact(
        Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[this] { return ++t.clock; }, 60'000},
        [](const auto&) { return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false}; }, 20000ms, t.world.io.get_executor(),
        [this](TxnOutcome o) { out = std::move(o); }, [this](std::string why) { resolved = std::move(why); });
    t.world.run_until([&] { return !record_in(t.cluster, 1, 0).empty() && !record_in(t.cluster, 2, 0).empty(); }, 4'000'000);
    pass(100);
    t.cluster.altered = {};
    t.cluster.unblock_all();
    const auto name = record_in(t.cluster, 1, 0);
    EXPECT_FALSE(name.empty()) << "the first lock was not taken";
    if (!name.empty()) std::copy(name.end() - 40, name.end(), ours.id.bytes.begin());
    EXPECT_EQ(told([&](auto done) {
                t.cluster.agreement(1).txn_state(Cluster::space, ours, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(), done, snapshot);
              }),
              TxnState::pending);
    EXPECT_EQ(told([&](auto done) {
                t.cluster.agreement(1).txn_revoke(Cluster::space, ours, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(), done);
              }),
              TxnState::aborted);
  }

  void pass(uint64_t ms) {
    bool there = false;
    t.world.after(ms, [&] { there = true; });
    t.world.run_until([&] { return there; }, 4'000'000);
    EXPECT_TRUE(there);
  }
  template <class Ask>
  std::optional<TxnState> told(Ask&& ask) {
    std::optional<std::optional<TxnState>> state;
    ask([&](std::optional<TxnState> found, TxnRecord, Outcome) { state = found; });
    t.world.run_until([&] { return state.has_value(); }, 4'000'000);
    EXPECT_TRUE(state);
    return state.value_or(std::nullopt);
  }
  // How many replicas keep anything of its record's name, a cleared one included.
  size_t keep_its_name() {
    size_t held = 0;
    for (size_t i = 0; i < t.cluster.size(); ++i)
      t.cluster.store(i).each_name(
          [&](Slot slot, const std::string& name, const AcceptorState&) { held += slot == 0 && Name(name.begin(), name.end()) == record_name(ours.id); });
    return held;
  }
  // Its intents given back, its record cleared, and the name forgotten by every replica.
  void finish_and_forget() {
    EXPECT_EQ(told([&](auto done) {
                t.cluster.agreement(1).txn_finish(Cluster::space, ours, t.part(0, {bytes("a")}), {}, 0, 5000ms, t.world.io.get_executor(), done);
              }),
              TxnState::aborted);
    t.world.run_until([&] { return keep_its_name() == 0; }, 4'000'000);
    EXPECT_EQ(keep_its_name(), 0u);
  }
  bool tried_again() const { return t.world.now_ms() >= began + first_round_ms; }

  // The reader took the kept values at `snapshot`, so it may not commit at or below it. It was aborted, and its
  // owner is told so: nothing of it is unknown.
  void ends_aborted() {
    t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
    ASSERT_TRUE(out && resolved);
    EXPECT_TRUE(!out->committed || out->commit_stamp > snapshot) << "committed at " << out->commit_stamp << ", below a snapshot read at " << snapshot;
    EXPECT_FALSE(out->committed);
    EXPECT_FALSE(out->unknown) << out->why;
    EXPECT_EQ(*resolved, "");
  }
};

// The lock tried again, its record forgotten: it must not lay a new one, whose floor would be zero.
TEST(Snapshots, AFloorOutlivesItsForgottenRecord) {
  FirstLockUnheard order(137);
  order.finish_and_forget();
  ASSERT_FALSE(order.tried_again());
  order.ends_aborted();
  EXPECT_EQ(order.t.get(0, bytes("a")), bytes("1"));
  EXPECT_EQ(order.t.get(1, bytes("b")), bytes("2"));
}

// The same, and another transaction has the name when it is tried again.
TEST(Snapshots, AFloorOutlivesItsForgottenRecordWhenAnotherHoldsTheName) {
  FirstLockUnheard order(138);
  order.finish_and_forget();
  const Intent theirs{TxnId::of(10, node(7), node(7)), 2, bytes("1")};
  ASSERT_TRUE(order.t.set(1, 0, bytes("a"), encode_intent(theirs)).committed);
  ASSERT_FALSE(order.tried_again());
  order.ends_aborted();
}

// Its record is still there, aborted, when it is tried again and meets an older live transaction's intent; and is
// forgotten before that one ends.
TEST(Snapshots, AFloorOutlivesARecordForgottenWhileItsOwnerWaits) {
  FirstLockUnheard order(139);
  auto& t = order.t;
  const Intent theirs{TxnId::of(10, node(7), node(7)), 2, bytes("1")};
  TxnRecord live;
  live.expiry_stamp = 900'000'000;
  ASSERT_TRUE(t.set(1, 2, record_name(theirs.id), encode_record(live)).committed);
  ASSERT_TRUE(t.set(1, 0, bytes("a"), encode_intent(theirs)).committed);
  ASSERT_FALSE(order.tried_again());
  order.pass(order.began + FirstLockUnheard::first_round_ms + 500 - t.world.now_ms());
  order.finish_and_forget();
  live.state = TxnState::aborted;
  ASSERT_TRUE(t.set(1, 2, record_name(theirs.id), encode_record(live)).committed);
  order.ends_aborted();
}

// The slot has moved when it is tried again: followed to the new set, where nothing is known of the first try.
TEST(Snapshots, AFloorOutlivesItsForgottenRecordInASlotThatMoved) {
  FirstLockUnheard order(140);
  order.finish_and_forget();
  order.t.move(1, 0, order.t.cluster.genesis().nodes);
  ASSERT_FALSE(order.tried_again());
  order.ends_aborted();
}

// A first lock that every acceptor refused laid no record, so it is made again and commits; above the floor
// that a reader raises in the record it then lays.
TEST(Snapshots, AFirstLockRefusedEverywhereIsMadeAgain) {
  Txn t(141);
  ASSERT_TRUE(t.set(1, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(1, 1, bytes("b"), bytes("2")).committed);
  bool there = false;
  t.world.after(100, [&] { there = true; });
  t.world.run_until([&] { return there; }, 4'000'000);
  // Once one other acceptor has promised, and before its promise arrives, a proposer that then goes promises
  // above it at all three. The owner's own acceptor, served without the network, refuses its accept at once;
  // the others when it arrives.
  Prepare above;
  above.set = t.cluster.genesis();
  above.slot = 0;
  above.ballot = Ballot{1'000'000, t.cluster.id(1), {}};
  above.names = {bytes("a")};
  const net::Message higher{
      net::message::agree_prepare, encode(PrepareMessage{Cluster::space, above, table_fingerprint(Cluster::slots, t.cluster.genesis())}), {}};
  size_t promised = 0;
  size_t higher_promised = 0;
  size_t refused = 0;
  t.cluster.altered = [&](size_t, net::MessageType type, net::Bytes answer) {
    if (type == net::message::agree_prepare && !decode_prepare_answer(answer).refused && ++promised == 1)
      for (const size_t at : {0, 1, 2}) {
        const auto count = [&higher_promised](net::Message m) {
          if (!net::refusal_of(m) && !decode_prepare_answer(m.payload).refused) ++higher_promised;
        };
        if (auto now = t.cluster.agreement(at).serve_request(t.cluster.id(1), higher, count)) count(std::move(*now));
      }
    if (type == net::message::agree_accept && decode_accept_answer(answer).refused) ++refused;
    return answer;
  };
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return computed || out.has_value(); }, 4'000'000);
  EXPECT_EQ(higher_promised, 3u);
  EXPECT_EQ(refused, 2u) << "both others refused the first try";
  ASSERT_TRUE(computed) << (out ? out->why : "no answer");
  auto name = record_in(t.cluster, 1, 0);
  if (name.empty()) name = record_in(t.cluster, 2, 0);
  ASSERT_FALSE(name.empty());
  Intent met;
  std::copy(name.end() - 40, name.end(), met.id.bytes.begin());
  constexpr uint64_t snapshot = 5'000'000;
  std::optional<TxnState> state;
  t.cluster.agreement(1).txn_state(
      Cluster::space, met, t.cluster.genesis().nodes, 0, 5000ms, t.world.io.get_executor(), [&](std::optional<TxnState> s, TxnRecord, Outcome) { state = s; },
      snapshot);
  t.world.run_until([&] { return state.has_value(); }, 4'000'000);
  ASSERT_EQ(state, TxnState::pending);
  ASSERT_FALSE(out) << "decided before the reader came";
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_GT(out->commit_stamp, snapshot);
  EXPECT_EQ(*resolved, "");
  EXPECT_EQ(t.get(0, bytes("a")), bytes("3"));
}

// And above what its function says it must follow, a stamp nothing can follow being refused.
TEST(Snapshots, ACommitIsAboveWhatItsFunctionReadAfter) {
  Txn t(78);
  const auto written = [](uint64_t after) {
    return [after](const auto&) {
      TxnChanged made;
      made.values = {{bytes("3")}, {bytes("4")}};
      made.after = after;
      return made;
    };
  };
  // One already behind its clock costs nothing.
  const auto [now, first] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, written(5));
  EXPECT_TRUE(now.committed) << now.why;
  EXPECT_LE(now.commit_stamp, t.clock);
  const auto [above, second] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, written(5'000'000));
  EXPECT_TRUE(above.committed) << above.why;
  EXPECT_GT(above.commit_stamp, 5'000'000u);
  // And the next on the same names is above that one, though its own clock is behind it and it names no such stamp.
  const auto [later, next] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, written(5));
  EXPECT_TRUE(later.committed) << later.why;
  EXPECT_LT(t.clock, above.commit_stamp);
  EXPECT_GT(later.commit_stamp, above.commit_stamp);
  const auto [never, third] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, written(~0ull));
  EXPECT_FALSE(never.committed);
  EXPECT_FALSE(never.unknown);
  EXPECT_NE(never.why.find("stamp"), std::string::npos) << never.why;
  EXPECT_EQ(third, "");
  EXPECT_FALSE(t.get(0, record_name(never.id)));
}

// Whoever asks for an abort and finds the transaction committed is told the stamp it committed at.
TEST(Snapshots, AnAbortThatFindsACommitTellsItsStamp) {
  Txn t(79);
  const Intent done{TxnId::of(12, node(7), node(7)), 3, std::nullopt};
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.commit_stamp = 60;
  ASSERT_TRUE(t.set(0, 3, record_name(done.id), encode_record(committed)).committed);
  std::optional<TxnRecord> told;
  t.cluster.agreement(0).txn_abort(Cluster::space, done, t.cluster.genesis().nodes, 0, ~0ull, 5000ms, t.world.io.get_executor(),
                                   [&](std::optional<TxnState> state, TxnRecord record, Outcome) {
                                     EXPECT_EQ(state, TxnState::committed);
                                     told = std::move(record);
                                   });
  t.world.run_until([&] { return told.has_value(); }, 4'000'000);
  ASSERT_TRUE(told);
  EXPECT_EQ(told->commit_stamp, 60u);
}

// The owner's function may throw, its own decoding's error included: the change fails, saying so,
// and the node goes on. On each way it is run: on a prepare's answers, on a fetched value, at once on
// the last commit's values, and as a reduction.
TEST(Changes, AFunctionThatThrowsFailsTheChangeAndNotTheNode) {
  Txn t(75);
  const auto failed = [&](size_t at, const Name& name, Change change, Reduce reduce = {}) {
    std::optional<Outcome> out;
    t.cluster.agreement(at).change(Cluster::space, 0, {name}, t.cluster.genesis().nodes, Cluster::genesis_version, std::move(change), std::move(reduce), 5000ms,
                                   t.world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
    const auto began = t.world.now_ms();
    t.world.run_until([&] { return out.has_value(); }, 4'000'000);
    ASSERT_TRUE(out);
    EXPECT_FALSE(out->committed);
    EXPECT_FALSE(out->unknown);
    EXPECT_NE(out->why.find("no such field"), std::string::npos) << out->why;
    EXPECT_LT(t.world.now_ms() - began, 1000u) << "retried to its deadline";
  };
  const Change throws = [](std::span<const std::optional<Bytes>>) -> Changed { throw std::runtime_error("no such field"); };
  const Change misread = [](std::span<const std::optional<Bytes>>) -> Changed { throw net::DecodeError("no such field"); };
  failed(0, bytes("absent"), throws);
  failed(0, bytes("absent"), misread);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  failed(0, bytes("a"), throws);
  failed(1, bytes("a"), throws);
  failed(1, bytes("a"), misread);
  const Change keeps = [](std::span<const std::optional<Bytes>> current) { return Changed{{current.begin(), current.end()}, {}, {}, true}; };
  const Change short_of = [](std::span<const std::optional<Bytes>>) { return Changed{}; };
  std::optional<Outcome> out;
  t.cluster.agreement(1).change(Cluster::space, 0, {bytes("a")}, t.cluster.genesis().nodes, Cluster::genesis_version, short_of, {}, 5000ms,
                                t.world.io.get_executor(), [&](Outcome o) { out = std::move(o); });
  t.world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_NE(out->why.find("count"), std::string::npos) << out->why;
  failed(0, bytes("a"), keeps, [](auto&&...) -> Reduced { throw std::runtime_error("no such field"); });
  EXPECT_EQ(t.get(0, bytes("a")), bytes("1"));
}

// Refused before anything is written: a reserved name, one slot twice, a set with no node in it.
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
  EXPECT_NE(run_refused({TxnPart{0, {}, 0, {bytes("a")}}}).find("has no node in it"), std::string::npos);
  EXPECT_THROW(
      t.cluster.agreement(0).transact(
          Cluster::space, {}, {[] { return uint64_t{1}; }, 1}, [](const auto&) { return TxnChanged{}; }, 1000ms, t.world.io.get_executor(), [](TxnOutcome) {}),
      std::invalid_argument);
}

// How a transaction that did not commit ended, by type (TxnOutcome::ended, 0.16.0): what a hosted system maps to its
// own answers without reading `why`. Each ending is forced as the test above that it is taken from forces it.

// Committed or declined, there is no kind to tell.
TEST(TransactEnded, ACommittedOneAndADeclinedOneSayNoKind) {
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
  EXPECT_EQ(out.ended, TxnEnded::none);

  Txn d(63);
  ASSERT_TRUE(d.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [declined, settled] = d.run({d.part(0, {bytes("a")}), d.part(2, {bytes("c")})}, [](const auto&) {
    TxnChanged made;
    made.decline = true;
    return made;
  });
  ASSERT_TRUE(declined.declined);
  EXPECT_FALSE(declined.committed);
  EXPECT_EQ(declined.ended, TxnEnded::none);
}

// Refused at start for how it was formed: begun again unchanged it is refused again.
TEST(TransactEnded, OneRefusedForHowItWasFormedSaysRefused) {
  Txn t(64, 5);
  auto run_refused = [&](std::vector<TxnPart> parts) {
    const auto [out, resolved] = t.run(std::move(parts), [](const auto& current) {
      TxnChanged made;
      for (const auto& part : current) made.values.emplace_back(part.size());
      return made;
    });
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown);
    EXPECT_TRUE(out.refused_part);
    EXPECT_EQ(out.ended, TxnEnded::refused) << out.why;
    return out.why;
  };
  EXPECT_NE(run_refused({t.part(0, {record_name(TxnId::of(1, node(1), node(1)))})}).find("reserved"), std::string::npos);
  EXPECT_NE(run_refused({t.part(0, {bytes("a")}), t.part(0, {bytes("b")})}).find("one slot"), std::string::npos);
  EXPECT_NE(run_refused({TxnPart{0, {}, 0, {bytes("a")}}}).find("has no node in it"), std::string::npos);
}

// Its function threw, or answered what cannot be written: the same function over the same values does so again.
TEST(TransactEnded, AFunctionThatCannotBeUsedSaysRefused) {
  const auto forged = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("forged")});
  const std::vector<std::pair<std::function<TxnChanged()>, std::string>> cases{
      {[]() -> TxnChanged { throw std::runtime_error("no such row"); }, "no such row"},
      {[] { return TxnChanged{{{bytes("3")}}, {}, false}; }, "parts"},
      {[] { return TxnChanged{{{bytes("3")}, {}}, {}, false}; }, "names"},
      {[&] { return TxnChanged{{{bytes("3")}, {forged}}, {}, false}; }, "intent"},
  };
  for (const auto& [fn, says] : cases) {
    SCOPED_TRACE(says);
    Txn t(69);
    ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
    const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [&fn](const auto&) { return fn(); });
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown);
    EXPECT_NE(out.why.find(says), std::string::npos) << out.why;
    EXPECT_EQ(out.ended, TxnEnded::refused);
  }
}

// The record of its new values together is past one value's bound.
TEST(TransactEnded, NewValuesPastOneValuesBoundSayRefused) {
  Txn t(73);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto&) {
    TxnChanged made;
    for (int part = 0; part < 2; ++part) {
      made.values.emplace_back();
      made.values.back().emplace_back(Bytes(max_value / 2, 0));
    }
    return made;
  });
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find(std::to_string(max_value)), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::refused);
}

// Another aborted it and cleared its record before its decision reached anybody: nothing of it is written, and
// begun again it may commit.
TEST(TransactEnded, OneAbortedByAnotherSaysAborted) {
  Txn t(66);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  t.world.run_until([&] { return computed; }, 4'000'000);
  ASSERT_TRUE(computed);
  auto record = record_in(t.cluster, 1, 0);
  if (record.empty()) record = record_in(t.cluster, 2, 0);
  ASSERT_FALSE(record.empty());
  ASSERT_TRUE(t.set(1, 0, record, std::nullopt).committed);
  ASSERT_FALSE(out) << "decided before its record was cleared";
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown) << out->why;
  EXPECT_NE(out->why.find("aborted by another"), std::string::npos) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::aborted);
}

// A lock of its own that another took back and wrote over.
TEST(TransactEnded, ALockTakenBackByAnotherSaysAborted) {
  Txn t(80);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  std::optional<std::string> resolved;
  bool computed = false;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        computed = true;
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
  const auto locked = [&](size_t at) {
    const auto held = t.cluster.store(at).state(1, bytes("b"));
    return held && held->value && decode_intent(*held->value).has_value();
  };
  t.world.run_until([&] { return locked(0); }, 4'000'000);
  for (const size_t from : {1, 2}) t.cluster.block(from, 0);
  t.world.run_until([&] { return locked(1) && locked(2); }, 4'000'000);
  ASSERT_TRUE(locked(1) && locked(2));
  ASSERT_FALSE(computed) << "the lock was heard before its answers were lost";
  ASSERT_TRUE(t.set(1, 1, bytes("b"), bytes("9")).committed);
  t.cluster.unblock_all();
  t.world.run_until([&] { return out.has_value() && resolved.has_value(); }, 8'000'000);
  ASSERT_TRUE(out && resolved);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown);
  EXPECT_NE(out->why.find("taken back"), std::string::npos) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::aborted);
}

// Its first lock was lost, and its record is laid once: nothing of it is written, and the caller begins again.
TEST(TransactEnded, AFirstLockThatWasLostSaysAborted) {
  FirstLockUnheard order(137);
  order.finish_and_forget();
  ASSERT_FALSE(order.tried_again());
  ASSERT_NO_FATAL_FAILURE(order.ends_aborted());
  EXPECT_EQ(order.out->refused_part, 0u) << order.out->why;
  EXPECT_EQ(order.out->ended, TxnEnded::aborted) << order.out->why;
}

// An older live transaction holds a name for as long as this one may wait: nothing is wrong with this one, and it was
// not carried through in the time given.
TEST(TransactEnded, ANameAnotherHoldsUntilTheDeadlineSaysUnreached) {
  Txn t(62);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto other = encode_intent(Intent{TxnId::of(5, node(9), node(9)), 3, bytes("2")});
  TxnRecord live;
  live.expiry_stamp = 2'000'000;
  ASSERT_TRUE(t.set(0, 3, record_name(TxnId::of(5, node(9), node(9))), encode_record(live)).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), other).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto& current) {
    TxnChanged made;
    made.values = {{current[1][0]}, {current[0][0]}};
    return made;
  });
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("another transaction"), std::string::npos) << out.why;
  EXPECT_EQ(out.ended, TxnEnded::unreached);
}

// Every lock is laid, and from then on the owner reaches no other acceptor: its commit is not known to have been
// taken or not. That is never "nothing written, begin again": the kind says the outcome is unknown.
TEST(TransactEnded, ACommitThatReachesNoMajoritySaysUnknown) {
  Txn t(66);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [](std::string) {});
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_TRUE(out->unknown) << out->why;
  EXPECT_EQ(out->ended, TxnEnded::unknown);
}

// Who said what in the round that decided a transaction's record (TxnOutcome::accepted, refused and silent, 0.16.0):
// evidence, as a change's outcome carries, and never a bare "committed".

// The three lists as one, in order: equal to a set's nodes in order, each node is in exactly one of them.
std::vector<identity::NodeId> all_said(const TxnOutcome& out) {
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

TEST(TransactEvidence, ACommittedOneNamesAMajorityThatTookItAndEveryReplicaOnce) {
  Txn t(61);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  const auto [out, resolved] = t.run({t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, [](const auto& current) {
    TxnChanged made;
    made.values = {{current[1][0]}, {current[0][0]}};
    return made;
  });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_GE(out.accepted.size(), t.cluster.genesis().majority());
  EXPECT_EQ(all_said(out), in_order(t.cluster.genesis().nodes));
}

// Cut off once every lock is laid: the commit is taken by the other two, and the one that never heard of it is told
// as silent, not left out.
TEST(TransactEvidence, AnAcceptorCutOffBeforeTheCommitIsToldAsSilent) {
  Txn t(61);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        t.cluster.block(0, 2);
        t.cluster.block(2, 0);
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [](std::string) {});
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  ASSERT_TRUE(out->committed) << out->why;
  EXPECT_TRUE(among(out->silent, t.cluster.id(2)));
  EXPECT_EQ(in_order(out->accepted), in_order(t.cluster.ids({0, 1})));
  EXPECT_TRUE(out->refused.empty());
  EXPECT_EQ(all_said(*out), in_order(t.cluster.genesis().nodes));
}

// A commit that reached no other acceptor: whom it was asked of is told with the unknown, and neither of those it
// never reached is told as having taken it.
TEST(TransactEvidence, AnUnknownCommitNamesThoseItNeverReached) {
  Txn t(66);
  ASSERT_TRUE(t.set(0, 0, bytes("a"), bytes("1")).committed);
  ASSERT_TRUE(t.set(0, 1, bytes("b"), bytes("2")).committed);
  std::optional<TxnOutcome> out;
  t.cluster.agreement(0).transact(
      Cluster::space, {t.part(0, {bytes("a")}), t.part(1, {bytes("b")})}, {[&] { return ++t.clock; }, 60'000},
      [&](const auto&) {
        for (const size_t to : {1, 2}) t.cluster.block(0, to);
        return TxnChanged{{{bytes("3")}, {bytes("4")}}, {}, false};
      },
      10000ms, t.world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [](std::string) {});
  t.world.run_until([&] { return out.has_value(); }, 8'000'000);
  ASSERT_TRUE(out);
  ASSERT_TRUE(out->unknown) << out->why;
  for (const size_t unreached : {1, 2}) {
    EXPECT_TRUE(among(out->silent, t.cluster.id(unreached))) << unreached;
    EXPECT_FALSE(among(out->accepted, t.cluster.id(unreached))) << unreached;
  }
}

// One that did not commit and is not unknown names nobody: there was no round of its commit.
TEST(TransactEvidence, OneThatWasDeclinedOrAbortedNamesNobody) {
  Txn d(63);
  ASSERT_TRUE(d.set(0, 0, bytes("a"), bytes("1")).committed);
  const auto [declined, settled] = d.run({d.part(0, {bytes("a")}), d.part(2, {bytes("c")})}, [](const auto&) {
    TxnChanged made;
    made.decline = true;
    return made;
  });
  ASSERT_TRUE(declined.declined);
  EXPECT_TRUE(all_said(declined).empty());
}

}  // namespace
}  // namespace dannan::agree
