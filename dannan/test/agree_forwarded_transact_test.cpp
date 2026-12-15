//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A transaction coordinated by a node in none of its sets (TODO/2026-12-13-0.16.0-design.md section 5b): each step is
// made by a member of its slot's set, whatever member refuses or goes silent.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/txn_step.h"
#include "dannan/agree/wire.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;
using Kind = TxnStep::Kind;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

// Seven nodes. Slots 0 and 2 are served by nodes 1, 2 and 3, and slot 1 by 4, 5 and 6, so no node is in every set; node 0,
// which coordinates, is in none. `a` is in slot 0 (with the record), `b` in slot 1 and `g` in slot 2.
struct Outside {
  World world{71};
  Cluster cluster{world, 7, NetworkFaults{}};
  uint64_t clock = 1'000'000;
  std::map<Slot, ReplicaSet> sets;
  std::map<Slot, size_t> reader{{0, 3}, {1, 6}, {2, 3}};
  // The steps that reached each node, in order.
  std::vector<std::pair<size_t, Kind>> steps;

  // `batch`: how many cleared records a node notes before it forgets them.
  explicit Outside(std::optional<size_t> batch = std::nullopt) {
    if (batch) {
      cluster.tuning_for = [batch](size_t) {
        Agreement::Tuning tuning;
        tuning.txn_cleared_batch = *batch;
        return tuning;
      };
      for (size_t i = 0; i < cluster.size(); ++i) cluster.restart(i);
    }
    sets[0] = move(0, cluster.ids({1, 2, 3}));
    sets[1] = move(1, cluster.ids({4, 5, 6}));
    sets[2] = move(2, cluster.ids({1, 2, 3}));
    set(0, bytes("a"), bytes("1"));
    set(1, bytes("b"), bytes("2"));
    cluster.arriving = [this](size_t, size_t to, net::MessageType type, const net::Bytes& payload) {
      if (type == net::message::agree_step) steps.emplace_back(to, decode_step(payload).step.kind);
    };
  }
  ReplicaSet move(Slot slot, std::vector<identity::NodeId> nodes) {
    const auto to = ReplicaSet::of(std::move(nodes), Cluster::genesis_version + 1);
    const auto out = ran([&](auto done) {
      cluster.agreement(1).transfer(Cluster::space, slot, cluster.genesis().nodes, Cluster::genesis_version, to.nodes, to.version, 5000ms,
                                    world.io.get_executor(), done);
    });
    EXPECT_TRUE(out.committed) << out.why;
    return to;
  }
  Outcome ran(const std::function<void(std::function<void(Outcome)>)>& call) {
    std::optional<Outcome> out;
    call([&out](Outcome o) { out = std::move(o); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out.has_value());
    return out ? *out : Outcome{};
  }
  // Written by a member of the slot's set.
  Outcome set(Slot slot, const Name& name, std::optional<Bytes> value) {
    const auto out = ran([&](auto done) {
      cluster.agreement(reader.at(slot))
          .change(
              Cluster::space, slot, {name}, sets[slot].nodes, sets[slot].version,
              [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(), done);
    });
    EXPECT_TRUE(out.committed) << out.why;
    return out;
  }
  // What a member of the slot's set reads, intents and all.
  std::optional<Bytes> get(Slot slot, const Name& name) {
    const auto out = ran([&](auto done) {
      cluster.agreement(reader.at(slot)).read(Cluster::space, slot, {name}, sets[slot].nodes, sets[slot].version, {}, 5000ms, world.io.get_executor(), done);
    });
    EXPECT_TRUE(out.committed) << out.why;
    return out.committed ? out.values.at(0) : std::nullopt;
  }
  TxnPart part(Slot slot, std::vector<Name> names) { return TxnPart{slot, sets[slot].nodes, sets[slot].version, std::move(names)}; }
  // `a` and `b` swapped by node 0, guarded by `guards` of slot 2; and how its resolving ended ("" when it did).
  std::pair<TxnOutcome, std::string> swap(std::vector<Guard> guards = {}, bool decline = false) {
    std::vector<TxnPart> parts{part(0, {bytes("a")}), part(1, {bytes("b")})};
    if (!guards.empty()) {
      parts.push_back(part(2, {}));
      parts.back().guards = std::move(guards);
    }
    std::optional<TxnOutcome> out;
    std::optional<std::string> resolved;
    cluster.agreement(0).transact(
        Cluster::space, std::move(parts), {[this] { return ++clock; }, 60'000},
        [decline](const auto& current) {
          TxnChanged made;
          made.decline = decline;
          if (decline) return made;
          made.values = {{current[1][0]}, {current[0][0]}};
          if (current.size() == 3) made.values.emplace_back();
          made.result = bytes("swapped");
          return made;
        },
        20000ms, world.io.get_executor(), [&](TxnOutcome o) { out = std::move(o); }, [&](std::string why) { resolved = std::move(why); });
    world.run_until([&] { return out.has_value() && resolved.has_value(); }, 16'000'000);
    EXPECT_TRUE(out && resolved);
    return {out ? *out : TxnOutcome{}, resolved ? *resolved : std::string("never")};
  }
  // From the first step of `kind` that reaches node `at`, every answer of that node to node 0 is lost; it serves them.
  void silent_after(Kind kind, size_t at) {
    cluster.arriving = [this, kind, at, before = cluster.arriving](size_t from, size_t to, net::MessageType type, const net::Bytes& payload) {
      before(from, to, type, payload);
      if (to == at && type == net::message::agree_step && decode_step(payload).step.kind == kind) cluster.block(at, 0);
    };
  }
  // The names under the reserved prefix that node `at` keeps any state of, cleared ones included.
  size_t records(size_t at) {
    size_t held = 0;
    cluster.store(at).each_name([&](Slot, const std::string& name, const AcceptorState&) { held += is_reserved(Bytes(name.begin(), name.end())); });
    return held;
  }
  size_t reached(size_t at, Kind kind) const { return static_cast<size_t>(std::count(steps.begin(), steps.end(), std::pair(at, kind))); }
  // What the outcome tells of the one step of `kind` made in `slot`.
  static ForwardedStep told(const TxnOutcome& out, Kind kind, Slot slot) {
    std::vector<ForwardedStep> found;
    std::copy_if(out.forwarded.begin(), out.forwarded.end(), std::back_inserter(found),
                 [&](const ForwardedStep& one) { return one.kind == kind && one.slot == slot; });
    EXPECT_EQ(found.size(), 1u) << "kind " << static_cast<int>(kind) << " in slot " << slot;
    return found.empty() ? ForwardedStep{} : found.front();
  }
  void expect_swapped() {
    EXPECT_EQ(get(0, bytes("a")), bytes("2"));
    EXPECT_EQ(get(1, bytes("b")), bytes("1"));
  }
  void expect_unchanged() {
    EXPECT_EQ(get(0, bytes("a")), bytes("1"));
    EXPECT_EQ(get(1, bytes("b")), bytes("2"));
  }
};

// Both parts' new values are there, from a node that may change neither slot itself, and the record is cleared.
TEST(ForwardedTransact, CommitsAcrossDisjointSetsFromANodeInNeither) {
  Outside o;
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.result, bytes("swapped"));
  EXPECT_GT(out.commit_stamp, out.id.stamp());
  EXPECT_EQ(resolved, "");
  o.expect_swapped();
  EXPECT_FALSE(o.get(0, record_name(out.id)));
  EXPECT_EQ(o.reached(1, Kind::commit), 1u);
}

TEST(ForwardedTransact, ADeclineChangesNothing) {
  Outside o;
  const auto [out, resolved] = o.swap({}, true);
  EXPECT_TRUE(out.declined);
  EXPECT_FALSE(out.committed);
  EXPECT_EQ(resolved, "");
  o.expect_unchanged();
}

// A guard in a slot the transaction writes nothing in: held, it commits; changed since, it fails with the value that stands.
TEST(ForwardedTransact, AGuardInAThirdSlotIsJudgedByItsMembers) {
  Outside o;
  const auto written = o.set(2, bytes("g"), bytes("one"));
  {
    const auto [out, resolved] = o.swap({Guard{bytes("g"), written.changed_at.at(0)}});
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_EQ(resolved, "");
    o.expect_swapped();
  }
  EXPECT_EQ(o.swap().second, "");
  o.expect_unchanged();
  o.set(2, bytes("g"), bytes("two"));
  const auto [out, resolved] = o.swap({Guard{bytes("g"), written.changed_at.at(0)}});
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.guard_failed) << out.why;
  EXPECT_FALSE(out.unknown);
  ASSERT_EQ(out.guard_values.size(), 1u);
  EXPECT_EQ(out.guard_values[0], bytes("two"));
  EXPECT_EQ(resolved, "");
  o.expect_unchanged();
}

// The member that made a step goes silent before it answers: the next makes it again, to no effect, and the transaction
// is told committed and leaves nothing behind.
TEST(ForwardedTransact, AStepMadeByAMemberThatThenGoesSilentIsMadeAgainByTheNext) {
  for (const auto kind : {Kind::commit, Kind::give_back, Kind::clear}) {
    SCOPED_TRACE(static_cast<int>(kind));
    Outside o;
    o.silent_after(kind, 1);
    const auto [out, resolved] = o.swap();
    ASSERT_TRUE(out.committed) << out.why;
    EXPECT_EQ(resolved, "");
    EXPECT_GE(o.reached(1, kind), 1u);
    EXPECT_GE(o.reached(2, kind), 1u);
    o.expect_swapped();
    EXPECT_FALSE(o.get(0, record_name(out.id)));
  }
}

// A lock is not asked of a second member once one may have laid it: the transaction ends not committed, which is known,
// naming the silent member, and what that member laid is given back.
TEST(ForwardedTransact, ALockWhoseMemberGoesSilentEndsItNotCommittedNamingTheMember) {
  for (const size_t at : {size_t{1}, size_t{4}}) {
    SCOPED_TRACE(at);
    Outside o;
    o.silent_after(Kind::lock, at);
    const auto [out, resolved] = o.swap();
    EXPECT_FALSE(out.committed);
    EXPECT_FALSE(out.unknown) << out.why;
    EXPECT_NE(out.why.find(o.cluster.id(at).to_string() + " went silent"), std::string::npos) << out.why;
    EXPECT_EQ(o.reached(at, Kind::lock), 1u);
    EXPECT_EQ(o.reached(at + 1, Kind::lock), 0u);
    EXPECT_EQ(o.reached(1, Kind::commit) + o.reached(2, Kind::commit) + o.reached(3, Kind::commit), 0u);
    o.expect_unchanged();
  }
}

// A member that refuses did nothing, so the next is asked, whatever the step.
TEST(ForwardedTransact, AMemberThatRefusesIsPassedForTheNext) {
  Outside o;
  o.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_step && (to == 1 || to == 4)) return net::error_reply(501, "not_implemented", "no route for message type 36");
    return std::nullopt;
  };
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  EXPECT_EQ(o.reached(2, Kind::commit), 1u);
  o.expect_swapped();
}

// Every step the answer rests on names the member that made it; with none passed over, nobody is told as passed.
TEST(ForwardedTransact, TheOutcomeNamesTheMemberThatMadeEachStep) {
  Outside o;
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(Outside::told(out, Kind::lock, 0).member, o.sets[0].nodes[0]);
  EXPECT_EQ(Outside::told(out, Kind::lock, 1).member, o.sets[1].nodes[0]);
  EXPECT_EQ(Outside::told(out, Kind::commit, 0).member, o.sets[0].nodes[0]);
  for (const auto& one : out.forwarded) EXPECT_TRUE(one.passed.empty()) << static_cast<int>(one.kind);
}

// One that refused did not make the step, and one that went silent may have: the outcome tells them apart, and who made it.
TEST(ForwardedTransact, TheOutcomeNamesTheMembersPassedOver) {
  {
    Outside o;
    o.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
      if (type == net::message::agree_step && to == 4) return net::error_reply(501, "not_implemented", "no route for message type 36");
      return std::nullopt;
    };
    const auto [out, resolved] = o.swap();
    ASSERT_TRUE(out.committed) << out.why;
    const auto lock = Outside::told(out, Kind::lock, 1);
    EXPECT_EQ(lock.member, o.cluster.id(5));
    ASSERT_EQ(lock.passed.size(), 1u);
    EXPECT_EQ(lock.passed[0].member, o.cluster.id(4));
    EXPECT_FALSE(lock.passed[0].unknown);
    EXPECT_NE(lock.passed[0].why.find("no route for message type 36"), std::string::npos) << lock.passed[0].why;
  }
  Outside o;
  o.silent_after(Kind::commit, 1);
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  const auto commit = Outside::told(out, Kind::commit, 0);
  EXPECT_EQ(commit.member, o.cluster.id(2));
  ASSERT_EQ(commit.passed.size(), 1u);
  EXPECT_EQ(commit.passed[0].member, o.cluster.id(1));
  EXPECT_TRUE(commit.passed[0].unknown);
  EXPECT_FALSE(commit.passed[0].why.empty());
}

// A lock that no member answered names the silent one and nobody as its maker.
TEST(ForwardedTransact, AStepNoMemberAnsweredNamesNoMaker) {
  Outside o;
  o.silent_after(Kind::lock, 4);
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  const auto lock = Outside::told(out, Kind::lock, 1);
  EXPECT_FALSE(lock.member);
  ASSERT_EQ(lock.passed.size(), 1u);
  EXPECT_EQ(lock.passed[0].member, o.cluster.id(4));
  EXPECT_TRUE(lock.passed[0].unknown);
}

// A step this node makes itself, as a member, is not a forwarded one: only the other slot's are told.
TEST(ForwardedTransact, AStepMadeHereIsNotToldAsForwarded) {
  Outside o;
  std::optional<TxnOutcome> out;
  o.cluster.agreement(1).transact(
      Cluster::space, {o.part(0, {bytes("a")}), o.part(1, {bytes("b")})}, {[&o] { return ++o.clock; }, 60'000},
      [](const auto& current) {
        TxnChanged made;
        made.values = {{current[1][0]}, {current[0][0]}};
        return made;
      },
      20000ms, o.world.io.get_executor(), [&](TxnOutcome told) { out = std::move(told); }, [](std::string) {});
  o.world.run_until([&] { return out.has_value(); }, 16'000'000);
  ASSERT_TRUE(out && out->committed);
  ASSERT_FALSE(out->forwarded.empty());
  for (const auto& one : out->forwarded) EXPECT_EQ(one.slot, 1u);
}

// No member of one part's set makes steps (all are of 0.15): nothing is written, and the caller is told which part.
TEST(ForwardedTransact, WithNoMemberThatMakesStepsNothingIsWritten) {
  Outside o;
  o.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_step && to >= 4) return net::error_reply(501, "not_implemented", "no route for message type 36");
    return std::nullopt;
  };
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown) << out.why;
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("no member of it answered"), std::string::npos) << out.why;
  for (const size_t at : {4, 5, 6}) EXPECT_NE(out.why.find(o.cluster.id(at).to_string() + " refused"), std::string::npos) << out.why;
  o.expect_unchanged();
}

// Only a node of the set may forget a cleared record, so the member that cleared it does, and no name is left.
TEST(ForwardedTransact, ItsClearedRecordIsForgottenByTheMemberThatClearedIt) {
  Outside o(1);
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_EQ(resolved, "");
  o.world.run_until([&] { return o.records(1) + o.records(2) + o.records(3) == 0; }, 400'000);
  for (const size_t at : {1, 2, 3}) EXPECT_EQ(o.records(at), 0u) << at;
}

// An intent met in one slot whose record is in another, this node in neither's set: the record is read, the kept value
// given back, and the name that the read left there is forgotten.
TEST(ForwardedTransact, AnOrphanWhoseRecordIsInASlotOutsideThisNodeIsFinished) {
  Outside o(1);
  const Intent orphan{TxnId::of(10, o.cluster.id(6), o.cluster.id(6)), 0, bytes("2")};
  o.set(1, bytes("b"), encode_intent(orphan));
  std::optional<std::optional<TxnState>> state;
  Outcome told;
  o.cluster.agreement(0).txn_finish(
      Cluster::space, orphan, o.part(1, {bytes("b")}), [&o](Slot slot) { return o.sets[slot]; }, 100, 5000ms, o.world.io.get_executor(),
      [&](std::optional<TxnState> found, const TxnRecord&, const Outcome& out) {
        told = out;
        state = found;
      });
  o.world.run_until([&] { return state.has_value(); }, 8'000'000);
  ASSERT_TRUE(state);
  EXPECT_EQ(*state, TxnState::gone) << told.why;
  EXPECT_TRUE(told.committed) << told.why;
  o.expect_unchanged();
  o.world.run_until([&] { return o.records(1) + o.records(2) + o.records(3) == 0; }, 400'000);
  for (const size_t at : {1, 2, 3}) EXPECT_EQ(o.records(at), 0u) << at;
}

// Only the coordinator that a transaction's id names may commit it: the same step from another node is refused, and changes nothing.
TEST(ForwardedTransact, ACommitFromAnotherNodeIsRefused) {
  Outside o;
  TxnStep step;
  step.kind = Kind::commit;
  step.id = TxnId::of(7, o.cluster.id(0), o.cluster.id(0));
  step.names = {record_name(step.id)};
  step.decision.state = TxnState::committed;
  step.stamp = 9;
  ASSERT_EQ(unusable(step), "");
  const auto sent_by = [&](size_t from) {
    std::optional<std::pair<bool, std::string>> heard;
    o.cluster.call(from, 1, net::message::agree_step,
                   encode(StepMessage{Cluster::space, table_fingerprint(Cluster::slots, o.cluster.genesis()), o.sets[0], 0, step, 5000ms}), 5000ms,
                   [&](std::optional<net::Bytes> reply, std::string why) { heard = {reply.has_value(), std::move(why)}; });
    o.world.run_until([&] { return heard.has_value(); }, 4'000'000);
    return heard.value_or(std::pair(true, std::string("no answer")));
  };
  const auto other = sent_by(5);
  EXPECT_FALSE(other.first);
  EXPECT_NE(other.second.find("only the node that began"), std::string::npos) << other.second;
  EXPECT_FALSE(o.get(0, record_name(step.id)));
}

}  // namespace
}  // namespace dannan::agree
