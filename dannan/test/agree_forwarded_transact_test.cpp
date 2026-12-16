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
  // The transactions that a commit step was sent for, each time one was.
  std::vector<TxnId> commits;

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
      if (type != net::message::agree_step) return;
      const auto step = decode_step(payload).step;
      steps.emplace_back(to, step.kind);
      if (step.kind == Kind::commit) commits.push_back(step.id);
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
    return swap_parts(std::move(parts), decline);
  }
  // The same over `parts`: `a` the first's one name, `b` the second's.
  std::pair<TxnOutcome, std::string> swap_parts(std::vector<TxnPart> parts, bool decline = false) {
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
  // As the first commit's member is given up, and before the next hears of it, `change` is made: it begins as the step to
  // node 2 is sent, which waits on the way until `change` says that it is done.
  void between_commits(std::function<void(std::function<void()> done)> change) {
    cluster.holding = [this, begun = false, change = std::move(change)](size_t from, size_t to, net::MessageType type) mutable {
      if (begun || from != 0 || to != 2 || type != net::message::agree_step) return false;
      begun = true;
      world.after(0, [this, change] { change([this] { cluster.release(0, 2); }); });
      return true;
    };
  }
  // Slot 0 is moved to `nodes` once its lock is laid, before the other part's is: the set it moves to.
  ReplicaSet moved_once_locked(std::initializer_list<size_t> nodes) {
    const auto to = ReplicaSet::of(cluster.ids(nodes), sets[0].version + 1);
    cluster.holding = [this, to, begun = false](size_t from, size_t at, net::MessageType type) mutable {
      if (begun || from != 0 || at != 4 || type != net::message::agree_step) return false;
      begun = true;
      world.after(0, [this, to] {
        cluster.agreement(1).transfer(Cluster::space, 0, sets[0].nodes, sets[0].version, to.nodes, to.version, 5000ms, world.io.get_executor(),
                                      [this](Outcome moved) {
                                        EXPECT_TRUE(moved.committed) << moved.why;
                                        cluster.release(0, 4);
                                      });
      });
      return true;
    };
    return to;
  }
  // `name` of slot 0 written by node 3, `done` once it is; none clears it.
  void write(const Name& name, std::optional<Bytes> value, std::function<void()> done) {
    cluster.agreement(3).change(
        Cluster::space, 0, {name}, sets[0].nodes, sets[0].version, [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, false}; },
        {}, 5000ms, world.io.get_executor(),
        [done = std::move(done)](Outcome out) {
          EXPECT_TRUE(out.committed) << out.why;
          done();
        });
  }
  // `step` sent by `from` to `to` for slot 0: whether it was answered, and the refusal's words.
  std::pair<bool, std::string> sent(size_t from, size_t to, const TxnStep& step) {
    std::optional<std::pair<bool, std::string>> heard;
    cluster.call(from, to, net::message::agree_step,
                 encode(StepMessage{Cluster::space, table_fingerprint(Cluster::slots, cluster.genesis()), sets[0], 0, step, 5000ms}), 5000ms,
                 [&](std::optional<net::Bytes> reply, std::string why) { heard = {reply.has_value(), std::move(why)}; });
    world.run_until([&] { return heard.has_value(); }, 4'000'000);
    return heard.value_or(std::pair(true, std::string("no answer")));
  }
  // The transaction whose intent is met in `slot` finished by node 0 or a member, its expiry judged at `now`.
  std::optional<TxnState> finish(size_t by, const Intent& met, Slot slot, const Name& name, uint64_t now) {
    std::optional<std::optional<TxnState>> state;
    cluster.agreement(by).txn_finish(
        Cluster::space, met, part(slot, {name}), [this](Slot of) { return sets[of]; }, now, 5000ms, world.io.get_executor(),
        [&](std::optional<TxnState> found, const TxnRecord&, const Outcome&) { state = found; });
    world.run_until([&] { return state.has_value(); }, 8'000'000);
    EXPECT_TRUE(state);
    return state.value_or(std::nullopt);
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
    EXPECT_NE(out.why.find(identity::to_string(o.cluster.id(at)) + " went silent"), std::string::npos) << out.why;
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
  for (const size_t at : {4, 5, 6}) EXPECT_NE(out.why.find(identity::to_string(o.cluster.id(at)) + " refused"), std::string::npos) << out.why;
  o.expect_unchanged();
}

// The same, but the slot has moved to a set with the coordinator in it. Those members cannot say so, yet their acceptors
// do: the step is made here, and the outcome names this node and the three passed over, none of which made it.
TEST(ForwardedTransact, ASlotComeBackIsFoundWhereNoMemberMakesSteps) {
  Outside o;
  const auto back = ReplicaSet::of(o.cluster.ids({0, 4, 5}), o.sets[1].version + 1);
  const auto moved = o.ran([&](auto done) {
    o.cluster.agreement(4).transfer(Cluster::space, 1, o.sets[1].nodes, o.sets[1].version, back.nodes, back.version, 5000ms, o.world.io.get_executor(), done);
  });
  ASSERT_TRUE(moved.committed) << moved.why;
  o.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_step && to >= 4) return net::error_reply(501, "not_implemented", "no route for message type 36");
    return std::nullopt;
  };
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  const auto lock = Outside::told(out, Kind::lock, 1);
  EXPECT_EQ(lock.member, o.cluster.id(0));
  ASSERT_EQ(lock.passed.size(), 3u);
  for (const auto& passed : lock.passed) EXPECT_FALSE(passed.unknown) << passed.why;
  o.sets[1] = back;
  o.reader[1] = 5;
  o.expect_swapped();
}

// With no move left to follow, the slot's set is not looked for: refused as it stands.
TEST(ForwardedTransact, ASlotComeBackIsNotLookedForPastTheMovesAllowed) {
  Outside o;
  const auto back = ReplicaSet::of(o.cluster.ids({0, 4, 5}), o.sets[1].version + 1);
  const auto moved = o.ran([&](auto done) {
    o.cluster.agreement(4).transfer(Cluster::space, 1, o.sets[1].nodes, o.sets[1].version, back.nodes, back.version, 5000ms, o.world.io.get_executor(), done);
  });
  ASSERT_TRUE(moved.committed) << moved.why;
  o.cluster.tuning_for = [](size_t) {
    Agreement::Tuning tuning;
    tuning.registers_moves = 0;
    return tuning;
  };
  o.cluster.restart(0);
  o.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_step && to >= 4) return net::error_reply(501, "not_implemented", "no route for message type 36");
    return std::nullopt;
  };
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown) << out.why;
  EXPECT_EQ(out.refused_part, 1u);
  EXPECT_NE(out.why.find("no member of it answered"), std::string::npos) << out.why;
}

// Nor do the acceptors say where the slot is: the transaction is refused within its deadline, and nothing was done.
TEST(ForwardedTransact, ASetThatRefusesEverythingEndsItNotCommitted) {
  Outside o;
  o.cluster.refused = [](size_t to, net::MessageType) -> std::optional<net::Message> {
    if (to >= 4) return net::error_reply(501, "not_implemented", "no route");
    return std::nullopt;
  };
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown) << out.why;
  EXPECT_EQ(out.refused_part, 1u);
  o.cluster.refused = nullptr;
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
  const auto other = o.sent(5, 1, step);
  EXPECT_FALSE(other.first);
  EXPECT_NE(other.second.find("only the node that began"), std::string::npos) << other.second;
  EXPECT_FALSE(o.get(0, record_name(step.id)));
}

// A step that names another's record, or any reserved name that is not its own, is refused by the member it is sent to.
TEST(ForwardedTransact, AStepThatNamesAReservedNameIsRefused) {
  Outside o;
  const auto other = TxnId::of(5, o.cluster.id(6), o.cluster.id(6));
  o.set(0, bytes("a"), bytes("1"));
  for (const auto kind : {Kind::read, Kind::lock, Kind::clear}) {
    SCOPED_TRACE(static_cast<int>(kind));
    TxnStep step;
    step.kind = kind;
    step.id = TxnId::of(7, o.cluster.id(0), o.cluster.id(0));
    step.names = {record_name(other)};
    const auto told = o.sent(0, 1, step);
    EXPECT_FALSE(told.first);
    EXPECT_FALSE(told.second.empty());
  }
  EXPECT_EQ(o.records(1) + o.records(2) + o.records(3), 0u);
}

// The member asked for a lock is given up, and lays it long after, over a value written since. The transaction never
// commits, so finishing that intent leaves the newer value: what a lock asked of a second member would lose.
TEST(ForwardedTransact, ALockLaidLateLeavesTheNewerValue) {
  Outside o;
  o.cluster.holding = [](size_t from, size_t to, net::MessageType type) { return from == 0 && to == 4 && type == net::message::agree_step; };
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown) << out.why;
  EXPECT_EQ(o.reached(4, Kind::lock), 0u);
  o.set(1, bytes("b"), bytes("newer"));
  o.cluster.holding = {};
  o.cluster.release(0, 4);
  bool settled = false;
  o.world.after(10'000, [&settled] { settled = true; });
  o.world.run_until([&] { return settled; }, 8'000'000);
  EXPECT_EQ(o.reached(4, Kind::lock), 1u);
  const auto raw = o.get(1, bytes("b"));
  ASSERT_TRUE(raw);
  if (is_intent(*raw)) {
    const auto late = decode_intent(*raw);
    ASSERT_TRUE(late);
    EXPECT_EQ(late->id, out.id);
    EXPECT_NE(o.finish(0, *late, 1, bytes("b"), 100), TxnState::committed);
  }
  EXPECT_EQ(o.get(1, bytes("b")), bytes("newer"));
  EXPECT_EQ(o.get(0, bytes("a")), bytes("1"));
}

// The member that committed went silent, and the record was finished and cleared before the next was asked: that it is gone
// says nothing of how it ended, so the caller is told unknown.
TEST(ForwardedTransact, ARecordClearedBeforeTheNextMemberIsAskedIsToldUnknown) {
  Outside o;
  o.silent_after(Kind::commit, 1);
  o.between_commits([&o](std::function<void()> done) {
    ASSERT_FALSE(o.commits.empty());
    o.write(record_name(o.commits.front()), std::nullopt, std::move(done));
  });
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.unknown) << out.why;
  EXPECT_EQ(o.reached(1, Kind::commit), 1u);
  EXPECT_GE(o.reached(2, Kind::commit), 1u);
}

// A guard in the record's slot is checked by the commit itself. The first member goes silent, having committed while the
// guard held or never having heard, and the guard is changed before the next is asked. The next refuses, but cannot say
// which of the two it was: told unknown, never a failed guard.
TEST(ForwardedTransact, AGuardedCommitRefusedAfterASilentMemberIsToldUnknown) {
  for (const bool heard : {true, false}) {
    SCOPED_TRACE(heard);
    Outside o;
    const auto written = o.set(0, bytes("g"), bytes("one"));
    if (heard)
      o.silent_after(Kind::commit, 1);
    else
      // The last lock is laid by node 4, so what node 1 is sent after it is the commit.
      o.cluster.arriving = [&o, before = o.cluster.arriving](size_t from, size_t to, net::MessageType type, const net::Bytes& payload) {
        before(from, to, type, payload);
        if (to == 4 && type == net::message::agree_step && decode_step(payload).step.kind == Kind::lock) o.cluster.block(0, 1);
      };
    o.between_commits([&o](std::function<void()> done) { o.write(bytes("g"), bytes("two"), std::move(done)); });
    std::vector<TxnPart> parts{o.part(0, {bytes("a")}), o.part(1, {bytes("b")})};
    parts[0].guards = {Guard{bytes("g"), written.changed_at.at(0)}};
    const auto [out, resolved] = o.swap_parts(std::move(parts));
    EXPECT_EQ(o.reached(1, Kind::commit), heard ? 1u : 0u);
    EXPECT_GE(o.reached(2, Kind::commit), 1u);
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.unknown) << out.why;
    EXPECT_FALSE(out.guard_failed);
    const auto commit = Outside::told(out, Kind::commit, 0);
    ASSERT_FALSE(commit.passed.empty());
    EXPECT_EQ(commit.passed[0].member, o.cluster.id(1));
    EXPECT_TRUE(commit.passed[0].unknown);
  }
}

// The record's slot moves once its lock is laid: the member asked to commit has left the set, says where the slot went,
// and the commit is made there.
TEST(ForwardedTransact, ASlotMovedBetweenTheLockAndTheCommitIsFollowed) {
  Outside o;
  const auto to = o.moved_once_locked({2, 3, 5});
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  o.sets[0] = to;
  o.expect_swapped();
  EXPECT_FALSE(o.get(0, record_name(out.id)));
}

// Moved to a set with none of the old members: the first one's word is enough, and the other two are not asked.
TEST(ForwardedTransact, ASlotMovedToOtherNodesIsFollowedAtTheFirstMembersWord) {
  Outside o;
  const auto to = o.moved_once_locked({4, 5, 6});
  const auto [out, resolved] = o.swap();
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(resolved, "");
  const auto commit = Outside::told(out, Kind::commit, 0);
  EXPECT_EQ(commit.passed.size(), 1u);
  ASSERT_TRUE(commit.member);
  EXPECT_TRUE(to.contains(*commit.member));
  o.sets[0] = to;
  o.reader[0] = 6;
  o.expect_swapped();
}

// The record laid and its reply lost, and nobody in its slot heard again: told not committed, with the abort unconfirmed.
// The next to meet the lock after its expiry finishes it as aborted, so what was told stays true.
TEST(ForwardedTransact, ARecordLaidUnheardIsAbortedByTheNextToMeetItsLock) {
  Outside o;
  o.cluster.arriving = [&o, before = o.cluster.arriving](size_t from, size_t to, net::MessageType type, const net::Bytes& payload) {
    before(from, to, type, payload);
    if (to != 1 || type != net::message::agree_step) return;
    for (const size_t at : {1, 2, 3}) {
      o.cluster.block(0, at);
      o.cluster.block(at, 0);
    }
  };
  const auto [out, resolved] = o.swap();
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown) << out.why;
  EXPECT_NE(resolved, "");
  EXPECT_TRUE(o.commits.empty());
  const auto raw = o.get(0, bytes("a"));
  ASSERT_TRUE(raw && is_intent(*raw));
  const auto met = decode_intent(*raw);
  ASSERT_TRUE(met);
  EXPECT_EQ(met->id, out.id);
  EXPECT_EQ(o.finish(3, *met, 0, bytes("a"), uint64_t{1} << 62), TxnState::aborted);
  o.expect_unchanged();
}

// A transaction told not committed is never sent a commit afterwards, by its owner's retry nor after its restart: each
// transaction's id is its own.
TEST(ForwardedTransact, ATransactionToldNotCommittedIsNeverCommittedLater) {
  Outside o;
  o.silent_after(Kind::lock, 1);
  const auto failed = o.swap().first;
  ASSERT_FALSE(failed.committed);
  ASSERT_FALSE(failed.unknown) << failed.why;
  o.cluster.arriving = [&o](size_t, size_t, net::MessageType type, const net::Bytes& payload) {
    if (type != net::message::agree_step) return;
    const auto step = decode_step(payload).step;
    if (step.kind == Kind::commit) o.commits.push_back(step.id);
  };
  o.cluster.unblock_all();
  const auto again = o.swap().first;
  ASSERT_TRUE(again.committed) << again.why;
  o.cluster.crash(0);
  o.cluster.restart(0);
  // The same stamps again, as a clock that went back would give.
  o.clock = 1'000'000;
  const auto restarted = o.swap().first;
  ASSERT_TRUE(restarted.committed) << restarted.why;
  EXPECT_NE(again.id, failed.id);
  EXPECT_NE(restarted.id, failed.id);
  EXPECT_NE(restarted.id, again.id);
  EXPECT_FALSE(o.commits.empty());
  EXPECT_EQ(std::count(o.commits.begin(), o.commits.end(), failed.id), 0);
}

}  // namespace
}  // namespace dannan::agree
