//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Agreement under the simulation harness (TODO/2026-11-15-simulation-harness.md): five
// nodes running Dannan's real Agreement increment one counter from every side while the
// world loses, delays, duplicates and one-way-blocks messages and crashes and restarts
// nodes. Agreement's own invariants are checked on every step and the history for
// linearizability; and the checkers must refuse each protocol broken on purpose, naming the
// seed, or they have never been shown to refuse anything (a private project).

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/memory_store.h"
#include "dannan/agree/wire.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/agreement.h"
#include "dannan/test/fixtures/sim/convergence.h"
#include "dannan/test/fixtures/sim/durability.h"
#include "dannan/test/fixtures/sim/history.h"
#include "dannan/test/fixtures/sim/invariants.h"
#include "dannan/test/fixtures/sim/linearizable.h"
#include "dannan/test/fixtures/sim/models.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;

constexpr agree::Slot counter_slot = 0;

agree::Bytes encode(uint64_t value) {
  agree::Bytes out(8);
  for (int i = 0; i < 8; ++i) out[static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (56 - 8 * i));
  return out;
}

uint64_t decode(const std::optional<agree::Bytes>& bytes) {
  if (!bytes || bytes->size() != 8) return 0;
  uint64_t out = 0;
  for (const auto byte : *bytes) out = (out << 8) | byte;
  return out;
}

// An increment: the counter's next value, which is also the result.
agree::Change increment() {
  return [](std::span<const std::optional<agree::Bytes>> current) {
    const auto next = decode(current[0]) + 1;
    return agree::Changed{{encode(next)}, encode(next)};
  };
}

// The counter's order for invariant 2: increments and strict reads only ever leave it where it
// was or higher.
Invariants::Options counter_order() {
  return {[](const std::optional<agree::Bytes>& earlier, const std::optional<agree::Bytes>& later) { return decode(later) >= decode(earlier); }};
}

// The broken reduction: the oldest answer's value rather than the base's, rolling the base back
// (the Reduce contract forbids it).
agree::Reduce rolling_back() {
  return [](const agree::NameState& base, std::span<const agree::NameState> answers) {
    size_t oldest = 0;
    for (size_t i = 1; i < answers.size(); ++i)
      if (answers[i].accepted < answers[oldest].accepted) oldest = i;
    if (answers.empty() || answers[oldest].accepted == base.accepted) return agree::Reduced{base.value, {}};
    if (!answers[oldest].value && answers[oldest].has_value) return agree::Reduced{std::nullopt, {{oldest, std::nullopt}}};
    return agree::Reduced{answers[oldest].value, {}};
  };
}

// The checker of agreement's own invariants, unit by unit, on states put straight into the
// stores: it must refuse each breach it names and pass a restart it is told of.
void hold(Store& store, agree::Ballot promised, agree::Ballot accepted, std::optional<agree::Bytes> value, std::optional<agree::ReplicaSet> served = {}) {
  agree::Held held;
  held.slot.served = std::move(served);
  held.names = {agree::Name{'k'}};
  agree::AcceptorState state;
  state.promised = promised;
  state.accepted = accepted;
  state.value = std::move(value);
  state.changed_at = accepted;
  held.states = {state};
  store.keep(counter_slot, held, [](Store::Kept kept) { ASSERT_TRUE(kept.kept); });
}

agree::Ballot ballot(uint64_t counter) { return agree::Ballot{counter, {}, {}}; }

TEST(Invariants, RefuseAPromiseThatFalls) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, {});
  hold(cluster.store(0), ballot(5), {}, std::nullopt);
  invariants.check();
  ASSERT_FALSE(invariants.violation());
  hold(cluster.store(0), ballot(3), {}, std::nullopt);
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("below the promise 5"), std::string::npos) << *invariants.violation();
}

TEST(Invariants, RefuseAnAcceptBelowAPromiseHeld) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, {});
  hold(cluster.store(1), ballot(5), {}, std::nullopt);
  invariants.check();
  hold(cluster.store(1), ballot(5), ballot(4), encode(1));
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("accepted 4/0, below the promise 5"), std::string::npos) << *invariants.violation();
}

TEST(Invariants, RefuseTwoValuesAtOneBallot) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, {});
  hold(cluster.store(0), ballot(2), ballot(2), encode(1));
  hold(cluster.store(1), ballot(2), ballot(2), encode(2));
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("accepted differently at the same ballot"), std::string::npos) << *invariants.violation();
}

TEST(Invariants, RefuseAValueThatDoesNotAdvanceTheOneChosen) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, counter_order());
  const auto set = agree::ReplicaSet::of(cluster.ids(), 0);
  hold(cluster.store(0), ballot(2), ballot(2), encode(5), set);
  hold(cluster.store(1), ballot(2), ballot(2), encode(5), set);
  invariants.check();
  ASSERT_FALSE(invariants.violation());
  EXPECT_EQ(invariants.chosen(), 1u);
  // A higher ballot that advances it is fine; one that rolls it back is not.
  hold(cluster.store(2), ballot(3), ballot(3), encode(6), set);
  invariants.check();
  ASSERT_FALSE(invariants.violation());
  hold(cluster.store(2), ballot(4), ballot(4), encode(4), set);
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("does not advance the value chosen at 2/0"), std::string::npos) << *invariants.violation();
}

// The same breach found the other way round: the higher value was seen first, and the lower
// ballot is chosen after it.
TEST(Invariants, RefuseAChosenValueThatAnEarlierHigherAcceptDoesNotAdvance) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, counter_order());
  const auto set = agree::ReplicaSet::of(cluster.ids(), 0);
  hold(cluster.store(2), ballot(4), ballot(4), encode(1), set);
  hold(cluster.store(0), ballot(2), ballot(2), encode(5), set);
  invariants.check();
  ASSERT_FALSE(invariants.violation());
  hold(cluster.store(1), ballot(2), ballot(2), encode(5), set);
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("the value accepted at 4/0 does not advance"), std::string::npos) << *invariants.violation();
}

// A restart without state, told of, starts the acceptor afresh; the same loss untold is caught.
TEST(Invariants, PassARestartWithoutStateTheyAreToldOfAndCatchOneUntold) {
  World world(1);
  Cluster cluster(world, 3, NetworkFaults{});
  Invariants invariants(world, cluster, {});
  hold(cluster.store(0), ballot(5), {}, std::nullopt);
  invariants.check();
  cluster.crash(0);
  cluster.restart(0, true);
  hold(cluster.store(0), ballot(3), {}, std::nullopt);
  invariants.check();
  EXPECT_FALSE(invariants.violation());

  cluster.store(1).lying_sync = true;
  hold(cluster.store(1), ballot(5), {}, std::nullopt);
  invariants.check();
  cluster.crash(1);
  cluster.restart(1);
  invariants.check();
  ASSERT_TRUE(invariants.violation());
  EXPECT_NE(invariants.violation()->find("forgot the promise 5"), std::string::npos) << *invariants.violation();
}

// The store contract a value-less prepare relies on: a load without values leaves them
// empty and says what is held; keeping a state held but not carried leaves the value and its
// summary alone; a state carrying a value is given the store's summary.
TEST(SimStore, AValueLessLoadKeepsTheValueAndItsSummary) {
  Store store(true);
  const agree::Name k{'k'};
  const agree::Bytes value(1000, 5);
  agree::Held written;
  written.names = {k};
  written.states = {agree::AcceptorState{agree::Ballot{1, {}, {}}, agree::Ballot{1, {}, {}}, value, agree::Ballot{1, {}, {}}, {}, true}};
  store.keep(counter_slot, written, [](Store::Kept kept) { ASSERT_TRUE(kept.kept); });
  ASSERT_TRUE(store.state(counter_slot, k));
  EXPECT_EQ(store.state(counter_slot, k)->summary, Store::summary(value));

  std::optional<agree::Held> loaded;
  store.load(counter_slot, std::vector<agree::Name>{k}, false, false, [&](agree::Held held) { loaded = std::move(held); });
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->states.size(), 1u);
  EXPECT_FALSE(loaded->states[0].value);
  EXPECT_TRUE(loaded->states[0].has_value);
  EXPECT_EQ(loaded->states[0].summary, Store::summary(value));

  loaded->states[0].promised = agree::Ballot{2, {}, {}};
  store.keep(counter_slot, *loaded, [](Store::Kept kept) { ASSERT_TRUE(kept.kept); });
  const auto after = store.state(counter_slot, k);
  ASSERT_TRUE(after);
  EXPECT_EQ(after->promised, (agree::Ballot{2, {}, {}}));
  ASSERT_TRUE(after->value);
  EXPECT_EQ(*after->value, value);
  EXPECT_EQ(after->summary, Store::summary(value));
}

struct Op {
  uint64_t invoked = 0;
  uint64_t completed = 0;
  bool answered = false;
  bool committed = false;
  uint64_t result = 0;
};

// The counter's history, checked by the harness's linearizability checker against its counter
// model: each increment an operation (one not committed may or may not have taken effect),
// then a read of the final value after everything.
// The counter's own check, exact and linear after sorting: increments only, each committed one's
// result the counter's value just after it, so that result is its place in any order. Every
// result must be distinct and at most the final value; then, place by place from 1 to the
// final value, each increment takes the earliest instant it can (after the previous one and its
// invocation), a committed one by its result and not after its answer, a gap by the unanswered
// increment invoked earliest. Every increment is +1, so taking the earliest is never worse.
std::optional<std::string> check_counter(const std::vector<Op>& ops, uint64_t final_value) {
  std::map<uint64_t, const Op*> placed;
  std::vector<uint64_t> unanswered;
  for (const auto& op : ops) {
    if (!op.committed) {
      unanswered.push_back(op.invoked);
      continue;
    }
    if (op.result == 0 || op.result > final_value) return "a committed increment's result " + std::to_string(op.result) + " is outside 1 to the final value";
    if (!placed.emplace(op.result, &op).second) return "two committed increments both say " + std::to_string(op.result);
  }
  if (final_value - placed.size() > unanswered.size()) return "the final value counts more increments than were made";
  std::sort(unanswered.begin(), unanswered.end());
  size_t next_unanswered = 0;
  uint64_t at = 0;
  for (uint64_t place = 1; place <= final_value; ++place) {
    const auto committed = placed.find(place);
    if (committed != placed.end()) {
      at = std::max(at, committed->second->invoked);
      if (at > committed->second->completed) return "no order puts the increment that answered " + std::to_string(place) + " in its place in time";
      continue;
    }
    if (next_unanswered == unanswered.size()) return "nothing fills place " + std::to_string(place);
    at = std::max(at, unanswered[next_unanswered++]);
  }
  return std::nullopt;
}

std::optional<std::string> check(const std::vector<Op>& ops, uint64_t final_value) {
  // The counter's exact check decides; the general search (Wing-Gong) cross-checks it wherever
  // it decides within its usual budget, so a disagreement between them is found too.
  const auto counted = check_counter(ops, final_value);
  History history;
  uint64_t last = 0;
  for (size_t i = 0; i < ops.size(); ++i) {
    const auto at = history.invoke(i, {"c"}, Bytes{'i'}, ops[i].invoked);
    if (ops[i].committed) history.answer(at, CounterModel::number(ops[i].result), ops[i].completed);
    last = std::max({last, ops[i].invoked, ops[i].completed});
  }
  const auto read = history.invoke(ops.size(), {"c"}, Bytes{'r'}, last + 1);
  history.answer(read, CounterModel::number(final_value), last + 2);
  // Late commits overlap, so the general search can need tens of millions of steps (94 million
  // at one fixed seed, 2026-11-17): it runs within its usual budget, and where it runs out the
  // counter's check stands alone.
  const auto verdict = check_linearizable(history, CounterModel{}, 250'000);
  if (!verdict.exhausted && verdict.linearizable == counted.has_value())
    return "the two checkers disagree: the counter's says " + counted.value_or("linearizable") + ", the search " +
           (verdict.linearizable ? std::string("linearizable") : verdict.why);
  return counted;
}

// The counter's check, on histories small enough to see: it passes what is right and names
// each way of being wrong.
TEST(CounterCheck, PassesAndRefusesAsItShould) {
  const auto op = [](uint64_t invoked, uint64_t completed, std::optional<uint64_t> result) {
    return Op{invoked, completed, result.has_value(), result.has_value(), result.value_or(0)};
  };
  EXPECT_FALSE(check_counter({op(1, 5, 1), op(2, 6, 2)}, 2));
  // An unanswered one fills a gap, or never happened.
  EXPECT_FALSE(check_counter({op(1, 5, 2), op(0, 0, std::nullopt)}, 2));
  EXPECT_FALSE(check_counter({op(1, 5, 1), op(0, 0, std::nullopt)}, 1));
  EXPECT_TRUE(check_counter({op(1, 5, 1), op(2, 6, 1)}, 2));
  EXPECT_TRUE(check_counter({op(1, 5, 1)}, 2));
  // Answered 2 before the one that answered 1 began.
  EXPECT_TRUE(check_counter({op(10, 12, 1), op(1, 5, 2)}, 2));
  // The gap at 1 is filled only by an increment invoked after the one at 2 answered.
  EXPECT_TRUE(check_counter({op(1, 5, 2), Op{9, 0, false, false, 0}}, 2));
}

struct Run {
  std::optional<std::string> violation;
  // The run itself did not finish: the harness's failure, not a history the checker refused.
  bool unsettled = false;
  size_t committed = 0;
  // The merge class: the replicas differed before the quiet command, so its convergence was
  // the command's doing and the check was not idle.
  bool diverged = false;
};

// A run ends: a breach of agreement's invariants, if any, is the refusal, whether or not the
// run went on to settle.
Run finished(Run run, const Invariants& invariants) {
  if (!invariants.violation()) return run;
  run.violation = "invariant: " + *invariants.violation();
  run.unsettled = false;
  return run;
}

// One seeded run; `mode` says how a crashed node comes back, or which part of the protocol is
// broken on purpose.
enum class Mode {
  // A crashed node restarts with its durable state.
  keep,
  // It restarts with its state lost and votes at once: the design forbids it.
  broken,
  // It restarts with its state lost and refuses to vote until caught up (the design's rule).
  catch_up,
  // Broken, each with nodes restarting as in `keep`: every store's sync lies, and the node
  // trusts it; every acceptor loads its promises as no more than it accepted; every client's
  // reduction rolls the base back; a proposer skips prepare, sending an accept built on its own
  // acceptor's value; a proposer whose roster names nodes 2, 3 and 4 changes the counter on
  // them without the proof that they serve its slot.
  lying_sync,
  forget_promises,
  rollback,
  skip_prepare,
  other_roster,
};

Run simulate(uint64_t seed, Mode mode) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 8;
  faults.duplicate_one_in = 10;
  faults.max_delay_ms = 30;
  Cluster cluster(world, 5, faults);
  Invariants invariants(world, cluster, counter_order());
  for (size_t i = 0; i < cluster.size(); ++i) {
    cluster.store(i).lying_sync = mode == Mode::lying_sync;
    cluster.store(i).forget_promises = mode == Mode::forget_promises;
  }
  const auto table = agree::table_fingerprint(Cluster::slots, cluster.genesis());
  std::vector<Op> history(40);
  // How a crashed node comes back, by the mode.
  std::vector<uint64_t> incarnation(cluster.size(), 0);
  std::function<void(size_t, uint64_t)> catch_up = [&](size_t a, uint64_t at) {
    if (!cluster.up(a) || incarnation[a] != at) return;
    cluster.agreement(a).catch_up(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, 1000ms, world.io.get_executor(),
                                  [&, a, at](agree::Outcome outcome) {
                                    if (!cluster.up(a) || incarnation[a] != at) return;
                                    if (outcome.committed) return cluster.store(a).set_ready(true);
                                    world.after(100, [&, a, at] { catch_up(a, at); });
                                  });
  };
  const auto back = [&](size_t a) {
    ++incarnation[a];
    switch (mode) {
      case Mode::keep:
      case Mode::lying_sync:
      case Mode::forget_promises:
      case Mode::rollback:
      case Mode::skip_prepare:
      case Mode::other_roster:
        return cluster.restart(a);
      case Mode::broken:
        // Its state lost, it votes at once: what the design forbids.
        return cluster.restart(a, true, true);
      case Mode::catch_up: {
        // Its state lost, it refuses to vote until it has caught up. The rule assumes a
        // minority loses its state at once: a majority wiped has nothing left to catch up
        // from, and correctly never commits again. So a node is wiped only while those not
        // yet caught up stay a minority; otherwise it comes back with its state.
        size_t behind = 0;
        for (size_t i = 0; i < cluster.size(); ++i)
          if (!cluster.store(i).ready()) ++behind;
        if (behind + 1 > (cluster.size() - 1) / 2) return cluster.restart(a);
        cluster.restart(a, true, false);
        return catch_up(a, incarnation[a]);
      }
    }
  };
  // Clients on every node, at random times over two simulated seconds.
  for (size_t n = 0; n < history.size(); ++n) {
    world.after(world.random.below(2000), [&, n] {
      size_t at = world.random.below(cluster.size());
      for (size_t tries = 0; tries < cluster.size() && !cluster.up(at); ++tries) at = (at + 1) % cluster.size();
      if (!cluster.up(at)) return;
      history[n].invoked = world.now_ms();
      cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(),
                                   mode == Mode::rollback ? rolling_back() : agree::Reduce{}, 3000ms, world.io.get_executor(), [&, n](agree::Outcome outcome) {
                                     auto& op = history[n];
                                     op.completed = world.now_ms();
                                     op.answered = true;
                                     op.committed = outcome.committed;
                                     if (outcome.committed) op.result = decode(outcome.result);
                                   });
    });
  }
  // The broken proposers, built here on the real wire to the real acceptors, each at a ballot
  // above anything the clients reach.
  const auto skip_prepare = [&](uint64_t k) {
    const auto r = world.random.below(cluster.size());
    if (!cluster.up(r)) return;
    // What it takes as current: its own acceptor's value, however far behind.
    const auto held = cluster.store(r).state(counter_slot, agree::Name{'c'});
    agree::Accept accept;
    accept.set = cluster.genesis();
    accept.slot = counter_slot;
    accept.ballot = agree::Ballot{1'000'000 + k, cluster.id(r), {}};
    accept.names = {agree::Name{'c'}};
    accept.values = {encode(decode(held ? held->value : std::nullopt) + 1)};
    accept.changed_at = {accept.ballot};
    const auto payload = agree::encode(agree::AcceptMessage{Cluster::space, accept, table});
    for (size_t to = 0; to < cluster.size(); ++to) cluster.call(r, to, net::message::agree_accept, payload, 500ms, [](auto, auto) {});
  };
  const auto other_roster = [&](uint64_t k) {
    // Its roster puts the slot on nodes 2, 3 and 4, at a version above the genesis set's: the
    // acceptors there promise, as they do for a newer set (the laggard rule), and only the
    // proposer's proof rule would stop it. It has none.
    const auto set = agree::ReplicaSet::of(cluster.ids({2, 3, 4}), Cluster::genesis_version + 1);
    const size_t r = 2 + world.random.below(3);
    if (!cluster.up(r)) return;
    agree::Prepare prepare;
    prepare.set = set;
    prepare.slot = counter_slot;
    prepare.ballot = agree::Ballot{1'000'000 + k, cluster.id(r), {}};
    prepare.names = {agree::Name{'c'}};
    const auto payload = agree::encode(agree::PrepareMessage{Cluster::space, prepare, table});
    auto promised = std::make_shared<std::vector<agree::NameState>>();
    auto from = std::make_shared<std::vector<identity::NodeId>>();
    for (const size_t to : {2, 3, 4})
      cluster.call(r, to, net::message::agree_prepare, payload, 500ms, [&, promised, from, set, prepare, r, to](std::optional<net::Bytes> reply, std::string) {
        if (!reply || set.may_decide(*from)) return;
        const auto answer = agree::decode_prepare_answer(*reply);
        if (answer.refused || answer.states.size() != 1) return;
        promised->push_back(answer.states[0]);
        from->push_back(cluster.id(to));
        if (!set.may_decide(*from)) return;
        // The highest of its own majority's answers, changed.
        const auto base = std::max_element(promised->begin(), promised->end(), [](const auto& a, const auto& b) { return a.accepted < b.accepted; });
        agree::Accept accept;
        accept.set = set;
        accept.slot = counter_slot;
        accept.ballot = prepare.ballot;
        accept.names = prepare.names;
        accept.values = {encode(decode(base->value) + 1)};
        accept.changed_at = {prepare.ballot};
        const auto bytes = agree::encode(agree::AcceptMessage{Cluster::space, accept, table});
        for (const size_t at : {2, 3, 4}) cluster.call(r, at, net::message::agree_accept, bytes, 500ms, [](auto, auto) {});
      });
  };
  if (mode == Mode::skip_prepare || mode == Mode::other_roster)
    for (uint64_t k = 0; k < 4; ++k) world.after(world.random.below(2000), [&, k] { mode == Mode::skip_prepare ? skip_prepare(k) : other_roster(k); });
  // Faults over the same time: one-way partitions, crashes and restarts.
  for (int f = 0; f < 12; ++f) {
    world.after(world.random.below(2000), [&] {
      const auto a = world.random.below(cluster.size());
      const auto b = world.random.below(cluster.size());
      switch (world.random.below(4)) {
        case 0:
          if (a != b) cluster.block(a, b);
          break;
        case 1:
          cluster.unblock_all();
          break;
        case 2:
          if (cluster.up(a)) cluster.crash(a);
          break;
        default:
          if (!cluster.up(a)) back(a);
          break;
      }
    });
  }
  // Then heal: every node back, every link open, until every operation is answered.
  world.after(2500, [&] {
    cluster.unblock_all();
    cluster.faults().drop_one_in = 0;
    cluster.faults().duplicate_one_in = 0;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (!cluster.up(i)) back(i);
  });
  const auto all_answered = [&] { return std::all_of(history.begin(), history.end(), [](const Op& op) { return op.answered || op.invoked == 0; }); };
  Run run;
  // Past the heal, which is always in the queue, and every operation answered.
  if (!world.run_until([&] { return world.now_ms() >= 1'002'500 && all_answered(); }, 2'000'000)) {
    run.unsettled = true;
    run.violation = "the run did not settle";
    return finished(run, invariants);
  }
  // The final value, by a strict read once healed.
  std::optional<agree::Outcome> read;
  cluster.agreement(0).read(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                            [&](agree::Outcome outcome) { read = std::move(outcome); });
  world.run_until([&] { return read.has_value(); }, 2'000'000);
  if (!read || !read->committed) {
    run.unsettled = true;
    run.violation = "the final read did not commit";
    return finished(run, invariants);
  }
  std::vector<Op> invoked;
  for (const auto& op : history)
    if (op.invoked) invoked.push_back(op);
  run.committed = static_cast<size_t>(std::count_if(invoked.begin(), invoked.end(), [](const Op& op) { return op.committed; }));
  if (const auto refused = check(invoked, decode(read->values[0]))) run.violation = "linearizability: " + *refused;
  return finished(run, invariants);
}

// the maintainer's ruling (2026-11-15: "No root except at genesis. A root may start with only one
// node."), under the world's faults: founded on one node, every slot is grown to five by
// transfers, one node at a time, while clients increment a counter naming whichever set they
// last heard of. A client refused for a stale set is told the set and goes there, each try
// its own operation (a refused one may still have taken effect). Every slot ends on the five,
// and the history is linearizable.
Run grow(uint64_t seed) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 10;
  faults.duplicate_one_in = 10;
  faults.max_delay_ms = 30;
  Cluster cluster(world, 5, faults, true, 1);
  Invariants invariants(world, cluster, counter_order());
  const auto first = [&](size_t size) {
    std::vector<identity::NodeId> out;
    for (size_t i = 0; i < size; ++i) out.push_back(cluster.id(i));
    return out;
  };
  // What placement says the counter's slot is on, as clients last heard.
  std::vector<identity::NodeId> placed = first(1);
  uint64_t placed_version = 0;
  std::vector<size_t> grown(Cluster::slots, 1);
  bool founded = false;
  cluster.agreement(0).found(Cluster::space, 5000ms, world.io.get_executor(), [&](agree::Outcome outcome) { founded = outcome.committed; });
  // Each slot grows from the founder: one more node per committed transfer.
  std::function<void(agree::Slot)> grow_slot = [&](agree::Slot slot) {
    const auto size = grown[slot];
    if (size == cluster.size()) return;
    cluster.agreement(0).transfer(Cluster::space, slot, first(size), size - 1, first(size + 1), size, 3000ms, world.io.get_executor(),
                                  [&, slot, size](agree::Outcome outcome) {
                                    if (outcome.committed) {
                                      grown[slot] = size + 1;
                                      if (slot == counter_slot) {
                                        placed = first(size + 1);
                                        placed_version = size;
                                      }
                                    }
                                    world.after(50, [&, slot] { grow_slot(slot); });
                                  });
  };
  world.after(10, [&] {
    for (agree::Slot slot = 0; slot < Cluster::slots; ++slot) grow_slot(slot);
  });
  std::deque<Op> history;
  std::function<void(std::vector<identity::NodeId>, uint64_t, int)> increment_on = [&](std::vector<identity::NodeId> nodes, uint64_t version, int tries) {
    // A client at a node of the set it names.
    const auto at = nodes[world.random.below(nodes.size())];
    size_t index = 0;
    while (cluster.id(index) != at) ++index;
    if (!cluster.up(index)) return;
    history.emplace_back();
    const size_t n = history.size() - 1;
    history[n].invoked = world.now_ms();
    cluster.agreement(index).change(Cluster::space, counter_slot, {agree::Name{'c'}}, nodes, version, increment(), {}, 3000ms, world.io.get_executor(),
                                    [&, n, tries](agree::Outcome outcome) {
                                      auto& op = history[n];
                                      op.completed = world.now_ms();
                                      op.answered = true;
                                      op.committed = outcome.committed;
                                      if (outcome.committed) op.result = decode(outcome.result);
                                      if (!outcome.committed && outcome.serving && tries < 5)
                                        increment_on(outcome.serving->nodes, outcome.serving->version, tries + 1);
                                    });
  };
  for (int n = 0; n < 30; ++n)
    world.after(20 + world.random.below(2000), [&] {
      if (founded) increment_on(placed, placed_version, 0);
    });
  // Faults: one-way partitions, and crashes and restarts of any node but the founder.
  for (int f = 0; f < 8; ++f)
    world.after(world.random.below(2000), [&] {
      const auto a = 1 + world.random.below(cluster.size() - 1);
      const auto b = world.random.below(cluster.size());
      switch (world.random.below(4)) {
        case 0:
          if (a != b) cluster.block(a, b);
          break;
        case 1:
          cluster.unblock_all();
          break;
        case 2:
          if (cluster.up(a)) cluster.crash(a);
          break;
        default:
          if (!cluster.up(a)) cluster.restart(a);
          break;
      }
    });
  const auto start = world.now_ms();
  world.after(2500, [&] {
    cluster.unblock_all();
    cluster.faults().drop_one_in = 0;
    cluster.faults().duplicate_one_in = 0;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (!cluster.up(i)) cluster.restart(i);
  });
  const auto settled = [&] {
    return world.now_ms() >= start + 2500 && std::all_of(grown.begin(), grown.end(), [&](size_t size) { return size == cluster.size(); }) &&
           std::all_of(history.begin(), history.end(), [](const Op& op) { return op.answered; });
  };
  Run run;
  if (!world.run_until(settled, 2'000'000)) {
    run.unsettled = true;
    run.violation = "the run did not settle";
    return finished(run, invariants);
  }
  // Every slot is on the five at a majority of them.
  const auto five = agree::ReplicaSet::of(cluster.ids(), cluster.size() - 1);
  for (agree::Slot slot = 0; slot < Cluster::slots; ++slot) {
    std::vector<identity::NodeId> holding;
    for (size_t i = 0; i < cluster.size(); ++i) {
      const auto record = cluster.store(i).slot(slot);
      if (record && record->served == five) holding.push_back(cluster.id(i));
    }
    if (!five.may_decide(holding)) {
      run.violation = "slot " + std::to_string(slot) + " is on the five at only " + std::to_string(holding.size()) + " nodes";
      return finished(run, invariants);
    }
  }
  std::optional<agree::Outcome> read;
  cluster.agreement(4).read(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), five.version, {}, 5000ms, world.io.get_executor(),
                            [&](agree::Outcome outcome) { read = std::move(outcome); });
  world.run_until([&] { return read.has_value(); }, 2'000'000);
  if (!read || !read->committed) {
    run.unsettled = true;
    run.violation = "the final read did not commit" + (read ? ": " + read->why : std::string());
    return finished(run, invariants);
  }
  const std::vector<Op> invoked(history.begin(), history.end());
  run.committed = static_cast<size_t>(std::count_if(invoked.begin(), invoked.end(), [](const Op& op) { return op.committed; }));
  if (const auto refused = check(invoked, decode(read->values[0]))) run.violation = "linearizability: " + *refused;
  return finished(run, invariants);
}

// The merge class's correct reduction (Mimir's ruling 16): every promiser's merged state, each
// value it lacks asked for, the union of them all.
agree::Reduce uniting() {
  return [](const agree::NameState& base, std::span<const agree::NameState> answers) {
    agree::Reduced out;
    auto merged = base.value.value_or(agree::Bytes{});
    for (size_t i = 0; i < answers.size(); ++i) {
      if (answers[i].value)
        merged = Store::united(std::move(merged), *answers[i].value);
      else if (answers[i].has_value)
        out.need.push_back({i, std::nullopt});
    }
    if (out.need.empty()) out.value = std::move(merged);
    return out;
  };
}

// Mimir's merge class under faults. The register is a set of bytes: merge writes add to it
// outside agreement, each synced on a majority of the nodes up and only then acknowledged at
// `replicated`, while agreement commands add their own and return the set they saw. Ruling 16:
// every command sees every merge write acknowledged before it began. `dropping`: commands use
// the default reduction, the base's value alone, the broken protocol that drops them.
Run merge_class(uint64_t seed, bool dropping) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 10;
  faults.duplicate_one_in = 10;
  faults.max_delay_ms = 30;
  // The register is made on a clean network; the faults start with the workload.
  Cluster cluster(world, 5, NetworkFaults{});
  for (size_t i = 0; i < cluster.size(); ++i) cluster.store(i).merging = true;
  Invariants invariants(world, cluster,
                        {[](const std::optional<agree::Bytes>& earlier, const std::optional<agree::Bytes>& later) {
                           if (!earlier) return true;
                           return later && std::includes(later->begin(), later->end(), earlier->begin(), earlier->end());
                         },
                         true});
  const agree::Name name{'m'};
  Run run;
  // The register made by agreement first: the empty set.
  std::optional<agree::Outcome> made;
  cluster.agreement(0).change(
      Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version,
      [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{}}, {}}; }, {}, 5000ms, world.io.get_executor(),
      [&](agree::Outcome outcome) { made = std::move(outcome); });
  world.run_until([&] { return made.has_value(); }, 2'000'000);
  if (!made || !made->committed) {
    run.unsettled = true;
    run.violation = "the register was not made" + (made ? ": " + made->why : std::string());
    return finished(run, invariants);
  }
  cluster.faults() = faults;
  const auto start = world.now_ms();
  struct Command {
    uint64_t invoked = 0;
    bool answered = false;
    bool committed = false;
    agree::Bytes seen;
  };
  std::vector<Command> commands(20);
  for (size_t n = 0; n < commands.size(); ++n)
    world.after(world.random.below(2000), [&, n] {
      size_t at = world.random.below(cluster.size());
      for (size_t tries = 0; tries < cluster.size() && !cluster.up(at); ++tries) at = (at + 1) % cluster.size();
      if (!cluster.up(at)) return;
      commands[n].invoked = world.now_ms();
      const auto element = static_cast<uint8_t>('a' + n);
      cluster.agreement(at).change(
          Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version,
          [element](std::span<const std::optional<agree::Bytes>> current) {
            auto seen = current[0].value_or(agree::Bytes{});
            return agree::Changed{{Store::united(seen, agree::Bytes{element})}, seen};
          },
          dropping ? agree::Reduce{} : uniting(), 3000ms, world.io.get_executor(),
          [&, n](agree::Outcome outcome) {
            commands[n].answered = true;
            commands[n].committed = outcome.committed;
            if (outcome.committed) commands[n].seen = outcome.result;
          });
    });
  std::vector<std::pair<uint8_t, uint64_t>> acknowledged;
  for (uint8_t k = 0; k < 16; ++k)
    world.after(world.random.below(2000), [&, k] {
      std::vector<size_t> up;
      for (size_t i = 0; i < cluster.size(); ++i)
        if (cluster.up(i)) up.push_back(i);
      for (size_t i = up.size(); i > 1; --i) std::swap(up[i - 1], up[world.random.below(i)]);
      const auto majority = cluster.size() / 2 + 1;
      const auto element = static_cast<uint8_t>('A' + k);
      for (size_t i = 0; i < up.size() && i < majority; ++i) cluster.store(up[i]).merge(counter_slot, name, element);
      if (up.size() >= majority) acknowledged.emplace_back(element, world.now_ms());
    });
  for (int f = 0; f < 8; ++f)
    world.after(world.random.below(2000), [&] {
      const auto a = world.random.below(cluster.size());
      const auto b = world.random.below(cluster.size());
      switch (world.random.below(4)) {
        case 0:
          if (a != b) cluster.block(a, b);
          break;
        case 1:
          cluster.unblock_all();
          break;
        case 2:
          if (cluster.up(a)) cluster.crash(a);
          break;
        default:
          if (!cluster.up(a)) cluster.restart(a);
          break;
      }
    });
  world.after(2500, [&] {
    cluster.unblock_all();
    cluster.faults().drop_one_in = 0;
    cluster.faults().duplicate_one_in = 0;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (!cluster.up(i)) cluster.restart(i);
  });
  const auto settled = [&] {
    return world.now_ms() >= start + 2500 &&
           std::all_of(commands.begin(), commands.end(), [](const Command& command) { return command.answered || command.invoked == 0; });
  };
  if (!world.run_until(settled, 2'000'000)) {
    run.unsettled = true;
    run.violation = "the run did not settle";
    return finished(run, invariants);
  }
  for (size_t n = 0; n < commands.size(); ++n) {
    const auto& command = commands[n];
    if (!command.committed) continue;
    ++run.committed;
    for (const auto& [element, at] : acknowledged)
      if (at < command.invoked && !std::binary_search(command.seen.begin(), command.seen.end(), element)) {
        run.violation = "merge: command " + std::to_string(n) + ", begun at " + std::to_string(command.invoked) + " ms, did not see the merge write '" +
                        static_cast<char>(element) + "' acknowledged at " + std::to_string(at) + " ms";
        return finished(run, invariants);
      }
  }
  // Ruling 4: healed and quiet, one more command from each node in turn, whose accepts reach every replica, and then
  // every replica holds the same set, with every merge write and every committed command's element in it. One command
  // alone is not enough: a command that failed may have left its element on a node the quiet one's majority does not
  // hold, and a merging store keeps it; a node's own command always reads its own store. No disk was wiped, so no loss
  // is excused.
  const auto values = [&] {
    std::vector<Replica> out;
    for (size_t i = 0; i < cluster.size(); ++i) {
      const auto state = cluster.store(i).state(counter_slot, name);
      out.push_back(Replica{i, state ? state->value : std::nullopt});
    }
    return out;
  };
  const auto before = values();
  for (const auto& replica : before)
    if (replica.value != before.front().value) run.diverged = true;
  for (size_t node = 0; node < cluster.size(); ++node) {
    std::optional<agree::Outcome> quiet;
    cluster.agreement(node).change(
        Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version,
        [](std::span<const std::optional<agree::Bytes>> current) {
          const auto seen = current[0].value_or(agree::Bytes{});
          return agree::Changed{{seen}, seen};
        },
        dropping ? agree::Reduce{} : uniting(), 3000ms, world.io.get_executor(), [&](agree::Outcome outcome) { quiet = std::move(outcome); });
    if (!world.run_until([&] { return quiet.has_value(); }, 2'000'000) || !quiet->committed) {
      run.unsettled = true;
      run.violation = "converge: node " + std::to_string(node) + "'s quiet command did not commit" + (quiet ? ": " + quiet->why : std::string());
      return finished(run, invariants);
    }
  }
  // Let every accept arrive.
  const auto drained = world.now_ms() + 200;
  world.run_until([&] { return world.now_ms() >= drained; }, 2'000'000);
  const auto replicas = values();
  std::vector<MergeWrite> writes;
  for (const auto& [element, at] : acknowledged) writes.push_back(MergeWrite{Bytes{element}, AckLevel::replicated, 0, at, at});
  for (size_t n = 0; n < commands.size(); ++n)
    if (commands[n].committed)
      writes.push_back(MergeWrite{Bytes{static_cast<uint8_t>('a' + n)}, AckLevel::replicated, 0, commands[n].invoked, commands[n].invoked});
  const auto converged = check_convergence(replicas, writes, {}, cluster.size(), [](const Bytes& value, const Bytes& write) {
    return std::includes(value.begin(), value.end(), write.begin(), write.end());
  });
  if (!converged.ok) run.violation = "converge: " + converged.why;
  return finished(run, invariants);
}

// Durability per acknowledgement level (the harness's step 3, part 3), judged against the
// faults in the history. Five nodes increment a counter under lost and duplicated messages and
// partitions, while nodes crash alone and a majority is killed together. `persist`: each keep
// is durable before it answers (`replicated`); otherwise each store answers from memory and
// syncs on its own every 200 to 600 ms (`decided`). A crashed node that lost what it had not
// synced votes only once caught up; a majority killed together comes back with what each had
// synced and votes at once, there being no majority left to catch up from. The history is then
// judged at `judged`: every committed increment whose loss the faults excuse may or may not have
// taken effect; any other must be there. `strict`, if given, says whether the history also
// held with nothing excused.
Run lasting(uint64_t seed, bool persist, AckLevel judged, bool* strict = nullptr) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 10;
  faults.duplicate_one_in = 10;
  faults.max_delay_ms = 30;
  Cluster cluster(world, 5, faults, persist);
  Invariants invariants(world, cluster, counter_order());
  const size_t majority = cluster.size() / 2 + 1;
  std::vector<Fault> log;
  const auto note = [&](std::string kind, std::vector<uint64_t> nodes) { log.push_back(Fault{world.now_ms(), std::move(kind), std::move(nodes), {}}); };
  std::function<void(size_t)> sync_later = [&](size_t i) {
    world.after(200 + world.random.below(400), [&, i] {
      if (cluster.up(i)) {
        cluster.store(i).sync();
        note("sync", {i});
      }
      if (world.now_ms() < 1'004'000) sync_later(i);
    });
  };
  if (!persist)
    for (size_t i = 0; i < cluster.size(); ++i) sync_later(i);
  std::vector<uint64_t> incarnation(cluster.size(), 0);
  std::function<void(size_t, uint64_t)> catch_up = [&](size_t a, uint64_t at) {
    if (!cluster.up(a) || incarnation[a] != at) return;
    cluster.agreement(a).catch_up(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, 1000ms, world.io.get_executor(),
                                  [&, a, at](agree::Outcome outcome) {
                                    if (!cluster.up(a) || incarnation[a] != at) return;
                                    if (outcome.committed) return cluster.store(a).set_ready(true);
                                    world.after(100, [&, a, at] { catch_up(a, at); });
                                  });
  };
  // One node back: as it was, if each keep was durable; otherwise behind, catching up while a
  // majority of the others is up and voting, or later.
  std::function<void(size_t)> back = [&](size_t a) {
    if (cluster.up(a)) return;
    ++incarnation[a];
    if (persist) return cluster.restart(a);
    size_t voting = 0;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (i != a && cluster.up(i) && cluster.store(i).ready()) ++voting;
    if (voting < majority) return world.after(100, [&, a] { back(a); });
    cluster.restart(a, false, false);
    catch_up(a, incarnation[a]);
  };
  const auto voting = [&] {
    size_t out = 0;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (cluster.up(i) && cluster.store(i).ready()) ++out;
    return out;
  };
  // A node alone: with stores that sync later, only while a majority of the rest still votes,
  // so it can catch up. Separate crashes that leave a majority behind are a loss no rule
  // excuses, and nothing to catch up from: not this simulation's.
  const auto crash = [&](size_t a) {
    if (!cluster.up(a)) return;
    if (!persist && (!cluster.store(a).ready() || voting() - 1 < majority)) return;
    cluster.crash(a);
    note("kill", {a});
    // What it had not synced is gone, as declared: the invariants start it afresh.
    if (!persist) invariants.lost(a);
    world.after(100 + world.random.below(300), [&, a] { back(a); });
  };
  // A majority together, from a cluster that is whole.
  const auto kill_together = [&] {
    if (voting() < cluster.size()) return;
    std::vector<size_t> order;
    for (size_t i = 0; i < cluster.size(); ++i) order.push_back(i);
    for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[world.random.below(i)]);
    std::vector<uint64_t> killed;
    for (size_t i = 0; i < majority; ++i)
      if (cluster.up(order[i])) {
        cluster.crash(order[i]);
        killed.push_back(order[i]);
      }
    if (killed.empty()) return;
    note("kill", killed);
    const bool most = killed.size() >= majority;
    if (!persist) {
      if (most)
        invariants.excused_loss();
      else
        for (const auto k : killed) invariants.lost(k);
    }
    world.after(200, [&, killed, most] {
      for (const auto k : killed) {
        if (cluster.up(k)) continue;
        if (persist || !most) {
          back(k);
          continue;
        }
        ++incarnation[k];
        cluster.restart(k);
      }
    });
  };
  std::vector<Op> history(40);
  for (size_t n = 0; n < history.size(); ++n)
    world.after(world.random.below(2000), [&, n] {
      size_t at = world.random.below(cluster.size());
      for (size_t tries = 0; tries < cluster.size() && !cluster.up(at); ++tries) at = (at + 1) % cluster.size();
      if (!cluster.up(at)) return;
      history[n].invoked = world.now_ms();
      cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 3000ms,
                                   world.io.get_executor(), [&, n](agree::Outcome outcome) {
                                     auto& op = history[n];
                                     op.completed = world.now_ms();
                                     op.answered = true;
                                     op.committed = outcome.committed;
                                     if (outcome.committed) op.result = decode(outcome.result);
                                   });
    });
  for (int f = 0; f < 10; ++f)
    world.after(world.random.below(2000), [&] {
      const auto a = world.random.below(cluster.size());
      const auto b = world.random.below(cluster.size());
      switch (world.random.below(6)) {
        case 0:
          if (a != b) cluster.block(a, b);
          break;
        case 1:
          cluster.unblock_all();
          break;
        case 2:
        case 3:
          kill_together();
          break;
        default:
          crash(a);
          break;
      }
    });
  world.after(2500, [&] {
    cluster.unblock_all();
    cluster.faults().drop_one_in = 0;
    cluster.faults().duplicate_one_in = 0;
    for (size_t i = 0; i < cluster.size(); ++i) back(i);
  });
  const auto all_answered = [&] { return std::all_of(history.begin(), history.end(), [](const Op& op) { return op.answered || op.invoked == 0; }); };
  const auto all_voting = [&] {
    for (size_t i = 0; i < cluster.size(); ++i)
      if (!cluster.up(i) || !cluster.store(i).ready()) return false;
    return true;
  };
  Run run;
  if (!world.run_until([&] { return world.now_ms() >= 1'002'500 && all_answered() && all_voting(); }, 4'000'000)) {
    run.unsettled = true;
    run.violation = "the run did not settle";
    return finished(run, invariants);
  }
  std::optional<agree::Outcome> read;
  cluster.agreement(0).read(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                            [&](agree::Outcome outcome) { read = std::move(outcome); });
  world.run_until([&] { return read.has_value(); }, 2'000'000);
  if (!read || !read->committed) {
    run.unsettled = true;
    run.violation = "the final read did not commit";
    return finished(run, invariants);
  }
  std::vector<Op> invoked;
  for (const auto& op : history)
    if (op.invoked) invoked.push_back(op);
  run.committed = static_cast<size_t>(std::count_if(invoked.begin(), invoked.end(), [](const Op& op) { return op.committed; }));
  if (strict) *strict = !check(invoked, decode(read->values[0]));
  // Judged at its level: a committed increment whose loss the faults excuse may not be there.
  for (auto& op : invoked)
    if (op.committed && loss_excused(log, judged, op.invoked, op.completed, 0, cluster.size())) op.committed = false;
  if (const auto refused = check(invoked, decode(read->values[0]))) run.violation = "durability: " + *refused;
  return finished(run, invariants);
}

uint64_t seeds(uint64_t fallback) {
  const char* set = std::getenv("DANNAN_SIM_SEEDS");
  return set && *set ? std::strtoull(set, nullptr, 10) : fallback;
}

// The first of `limit` seeds whose run a checker refuses: a refusal, never a run that merely
// failed to finish. Printed, so the record names the seed and what was found.
template <class Simulate>
std::optional<std::pair<uint64_t, std::string>> first_refused(Simulate simulate, uint64_t limit) {
  for (uint64_t seed = 1; seed <= limit; ++seed) {
    const auto run = simulate(seed);
    if (!run.violation || run.unsettled) continue;
    std::printf("[ refused  ] seed %llu: %s\n", static_cast<unsigned long long>(seed), run.violation->c_str());
    return std::pair{seed, *run.violation};
  }
  return std::nullopt;
}

// The protocol as designed: whatever the network and crashes do, every seed's history is
// linearizable, and work gets done.
TEST(Simulation, AgreementStaysLinearizableUnderFaults) {
  size_t committed = 0;
  for (uint64_t seed = 1; seed <= seeds(150); ++seed) {
    const auto run = simulate(seed, Mode::keep);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
    committed += run.committed;
  }
  EXPECT_GT(committed, 0u);
}

// The checkers refuse each protocol broken on purpose (a private project's point: a verifier that has never
// refused anything is unverified), each with the seed that shows it.

// An acceptor that votes after losing its state can let a value already chosen be forgotten.
TEST(Simulation, TheCheckerCatchesAnAcceptorThatVotesAfterLosingItsState) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::broken); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
}

// A proposer that skips prepare writes over a value chosen without having seen it.
TEST(Simulation, TheCheckersCatchAProposerThatSkipsPrepare) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::skip_prepare); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
}

// An acceptor that loses track of its promises accepts, and promises, below one it gave: caught
// on the step it happens.
TEST(Simulation, TheCheckersCatchAnAcceptorThatAcceptsBelowItsPromise) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::forget_promises); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
  EXPECT_NE(caught->second.find("invariant:"), std::string::npos) << caught->second;
  EXPECT_NE(caught->second.find("below the promise"), std::string::npos) << caught->second;
}

// A reduction that rolls the base back to an older answer's value loses what was chosen.
TEST(Simulation, TheCheckersCatchAReducerThatRollsTheBaseBack) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::rollback); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
}

// A store whose sync reports success and keeps nothing, trusted by a node that restarts on it,
// comes back having forgotten what it promised.
TEST(Simulation, TheCheckersCatchALyingSyncThatIsTrusted) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::lying_sync); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
}

// Two proposers whose rosters put the slot on different sets, one of them without the proof
// that its set serves the slot (the reconfiguration rule), choose on two majorities that need not
// meet.
TEST(Simulation, TheCheckersCatchProposersWhoseRostersNameDifferentSets) {
  const auto caught = first_refused([](uint64_t seed) { return simulate(seed, Mode::other_roster); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
}

// Each level's rule, on faults written out by hand.
TEST(Durability, EachLevelIsExcusedOnlyByWhatLosesIt) {
  const std::vector<Fault> kill_one{{20, "kill", {1}, {}}};
  EXPECT_TRUE(loss_excused(kill_one, AckLevel::ephemeral, 10, 15, 1, 5));
  EXPECT_FALSE(loss_excused(kill_one, AckLevel::ephemeral, 10, 15, 2, 5));
  EXPECT_FALSE(loss_excused(kill_one, AckLevel::persisted, 10, 15, 1, 5));
  EXPECT_TRUE(loss_excused({{20, "wipe", {1}, {}}}, AckLevel::persisted, 10, 15, 1, 5));
  // Decided: a majority killed together, none of them synced since the answer.
  const std::vector<Fault> three{{30, "kill", {0, 1, 2}, {}}};
  EXPECT_TRUE(loss_excused(three, AckLevel::decided, 10, 15, 0, 5));
  EXPECT_FALSE(loss_excused(three, AckLevel::replicated, 10, 15, 0, 5));
  // One of them synced after the answer: the two unsynced may be two of the three that held it, so a
  // majority (order 120: this line read "a majority no longer lost it", misreading the contract).
  std::vector<Fault> synced = three;
  synced.insert(synced.begin(), Fault{20, "sync", {1}, {}});
  EXPECT_TRUE(loss_excused(synced, AckLevel::decided, 10, 15, 0, 5));
  // A sync before the answer may not hold the write: it does not count.
  std::vector<Fault> early = three;
  early.insert(early.begin(), Fault{12, "sync", {1}, {}});
  EXPECT_TRUE(loss_excused(early, AckLevel::decided, 10, 15, 0, 5));
  // A kill before the write was invoked excuses nothing; two killed alone neither.
  EXPECT_FALSE(loss_excused({{5, "kill", {0, 1, 2}, {}}}, AckLevel::decided, 10, 15, 0, 5));
  EXPECT_FALSE(loss_excused({{20, "kill", {0}, {}}, {21, "kill", {1}, {}}, {22, "kill", {2}, {}}}, AckLevel::decided, 10, 15, 0, 5));
  // Replicated: a majority's disks.
  EXPECT_FALSE(loss_excused({{20, "wipe", {0, 1}, {}}}, AckLevel::replicated, 10, 15, 0, 5));
  EXPECT_TRUE(loss_excused({{20, "wipe", {0, 1}, {}}, {25, "wipe", {2}, {}}}, AckLevel::replicated, 10, 15, 0, 5));
}

// Order 120. The contract loses a decided write when a majority loses power together, not only when
// every one of them was unsynced: with the write on nodes 0, 2 and 4 of five, and 1, 2 and 3 losing
// power with only 2 unsynced, 1, 2 and 3 are a majority that holds nothing of it.
TEST(Durability, ADecidedWriteIsLostWhenAMajorityLosesPowerTogether) {
  const std::vector<Fault> one_unsynced{{20, "sync", {1, 3}, {}}, {30, "kill", {1, 2, 3}, {}}};
  EXPECT_TRUE(loss_excused(one_unsynced, AckLevel::decided, 10, 15, 0, 5));
  // Every one of them synced since the answer: whatever they held survives.
  const std::vector<Fault> all_synced{{20, "sync", {1, 2, 3}, {}}, {30, "kill", {1, 2, 3}, {}}};
  EXPECT_FALSE(loss_excused(all_synced, AckLevel::decided, 10, 15, 0, 5));
  // Fewer than a majority losing power excuses nothing, however unsynced.
  EXPECT_FALSE(loss_excused({{30, "kill", {1, 2}, {}}}, AckLevel::decided, 10, 15, 0, 5));
  // Of four, a majority is three, so a write on three survives one of them unsynced (the two left
  // holding it meet every majority) and not two.
  const std::vector<Fault> four_one{{20, "sync", {1, 2}, {}}, {30, "kill", {0, 1, 2}, {}}};
  EXPECT_FALSE(loss_excused(four_one, AckLevel::decided, 10, 15, 0, 4));
  const std::vector<Fault> four_two{{20, "sync", {2}, {}}, {30, "kill", {0, 1, 2}, {}}};
  EXPECT_TRUE(loss_excused(four_two, AckLevel::decided, 10, 15, 0, 4));
}

// Replicated: every keep durable before it answers, so a majority killed together loses
// nothing, and the history holds with nothing excused.
TEST(Simulation, AReplicatedCommitSurvivesAMajorityKilledTogether) {
  size_t committed = 0;
  for (uint64_t seed = 1; seed <= seeds(60); ++seed) {
    const auto run = lasting(seed, true, AckLevel::replicated);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
    committed += run.committed;
  }
  EXPECT_GT(committed, 0u);
}

// Decided: stores answer from memory and sync later. A majority killed together before syncing
// may lose commits, and some seed does (the history fails with nothing excused); every loss is
// one the faults excuse, and nothing else is lost.
TEST(Simulation, ADecidedCommitIsLostOnlyWhenAMajorityStopsBeforeSyncing) {
  size_t lost = 0;
  for (uint64_t seed = 1; seed <= seeds(60); ++seed) {
    bool strict = true;
    const auto run = lasting(seed, false, AckLevel::decided, &strict);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
    if (!strict) ++lost;
  }
  EXPECT_GT(lost, 0u) << "no seed lost a decided commit: the rule was never exercised";
}

// The broken protocol: stores that answer from memory, taken for replicated (a durable answer
// that was not). A majority killed together loses commits the faults do not excuse at that level.
TEST(Simulation, TheCheckersCatchADecidedStoreTakenForReplicated) {
  const auto caught = first_refused([](uint64_t seed) { return lasting(seed, false, AckLevel::replicated); }, 200);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
  EXPECT_NE(caught->second.find("durability:"), std::string::npos) << caught->second;
}

// Ruling 16 kept: with the union of every promiser's merged state, every command sees every merge
// write acknowledged at `replicated` before it began, and the invariants hold for the merge class.
TEST(Simulation, EveryCommandSeesTheMergeWritesAcknowledgedBeforeIt) {
  size_t committed = 0, diverged = 0;
  for (uint64_t seed = 1; seed <= seeds(40); ++seed) {
    const auto run = merge_class(seed, false);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
    committed += run.committed;
    diverged += run.diverged;
  }
  EXPECT_GT(committed, 0u);
  // Ruling 4 was tested, not idle: some runs' replicas differed until the quiet commands.
  EXPECT_GT(diverged, 0u);
}

// The default reduction, the base's value alone, drops a merge write a majority holds but the
// base's holder does not.
TEST(Simulation, TheCheckersCatchAReducerThatDropsAReplicatedMergeWrite) {
  const auto caught = first_refused([](uint64_t seed) { return merge_class(seed, true); }, 400);
  ASSERT_TRUE(caught) << "no seed showed the broken protocol: the checkers are unproven";
  EXPECT_NE(caught->second.find("merge:"), std::string::npos) << caught->second;
}

// The design's restart rule: a node that lost its state refuses to vote, catches up by a
// strict read at a majority of the others, and only then votes. Linearizable throughout.
TEST(Simulation, ANodeThatLostItsStateCatchesUpBeforeItVotes) {
  for (uint64_t seed = 1; seed <= seeds(100); ++seed) {
    const auto run = simulate(seed, Mode::catch_up);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
  }
}

TEST(Simulation, AOneNodeGenesisGrowsToFiveUnderFaults) {
  size_t committed = 0;
  for (uint64_t seed = 1; seed <= seeds(60); ++seed) {
    const auto run = grow(seed);
    ASSERT_FALSE(run.violation) << "seed " << seed << ": " << *run.violation;
    committed += run.committed;
  }
  EXPECT_GT(committed, 0u);
}

// The slot table is the cluster's, the same on every node: a node configured with another
// count is refused by every acceptor, so it neither commits nor counts towards a majority,
// while the rest carry on.
TEST(Simulation, ANodeWithAnotherSlotTableIsRefused) {
  World world(7);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.restart_with_slots(2, Cluster::slots * 2);
  std::optional<agree::Outcome> odd;
  cluster.agreement(2).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 500ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { odd = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return odd.has_value(); }, 2'000'000));
  EXPECT_FALSE(odd->committed);
  // The two that agree on the table still commit, without the odd one.
  std::optional<agree::Outcome> even;
  cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 2000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { even = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return even.has_value(); }, 2'000'000));
  ASSERT_TRUE(even->committed) << even->why;
  EXPECT_EQ(std::count(even->accepted.begin(), even->accepted.end(), cluster.id(2)), 0);
}

// A founding has one deadline (the maintainer, 2026-11-23): with its genesis majority out of
// reach, it is answered by that deadline, not by one per window of 16 slots (64 slots, four
// windows, once took four).
TEST(Simulation, AFoundingIsAnsweredByItsOneDeadline) {
  World world(19);
  Cluster cluster(world, 3, NetworkFaults{}, true, 3);
  for (size_t i = 0; i < 3; ++i) cluster.restart_with_slots(i, 64);
  cluster.block(0, 1);
  cluster.block(0, 2);
  const auto started = world.now_ms();
  std::optional<agree::Outcome> out;
  uint64_t answered = 0;
  cluster.agreement(0).found(Cluster::space, 1000ms, world.io.get_executor(), [&](agree::Outcome outcome) {
    out = std::move(outcome);
    answered = world.now_ms();
  });
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 60'000));
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->why.empty());
  EXPECT_LE(answered - started, 1100u) << "answered after " << answered - started << " ms";
}

// Finding a moved slot (Kvasir's review): each node's advert says which slots its records
// serve, so a node never told where a slot went finds it there. The advert carries no
// version, so a change on the hint with a guessed one is refused, told the set and its
// version, and commits there.
TEST(Simulation, AMovedSlotIsFoundFromTheAdvertsAndTheRefusal) {
  World world(11);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  const auto told = [&](auto start) {
    std::optional<agree::Outcome> out;
    start([&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    return out.value_or(agree::Outcome{});
  };
  const auto founded = told([&](auto done) { cluster.agreement(0).found(Cluster::space, 2000ms, world.io.get_executor(), done); });
  ASSERT_TRUE(founded.committed) << founded.why;
  EXPECT_EQ(cluster.agreement(4).hint(Cluster::space, 1), cluster.ids({0, 1, 2}));
  const auto moved = told([&](auto done) {
    cluster.agreement(2).transfer(Cluster::space, 1, cluster.ids({0, 1, 2}), 0, cluster.ids({2, 3, 4}), 1, 2000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(moved.committed) << moved.why;
  // A move is committed by the old set before a joining node is sent it, so the nodes that advertise the
  // slot have it a little after the mover's answer.
  world.run_until([] { return false; }, 200'000);
  EXPECT_EQ(cluster.agreement(0).hint(Cluster::space, 1), cluster.ids({2, 3, 4}));
  EXPECT_EQ(cluster.agreement(0).hint(Cluster::space, 0), cluster.ids({0, 1, 2}));
  const auto guessed = told([&](auto done) {
    cluster.agreement(3).change(Cluster::space, 1, {agree::Name{'m'}}, cluster.agreement(3).hint(Cluster::space, 1), 0, increment(), {}, 2000ms,
                                world.io.get_executor(), done);
  });
  EXPECT_FALSE(guessed.committed);
  ASSERT_TRUE(guessed.serving);
  EXPECT_EQ(*guessed.serving, agree::ReplicaSet::of(cluster.ids({2, 3, 4}), 1));
  const auto redirected = told([&](auto done) {
    cluster.agreement(3).change(Cluster::space, 1, {agree::Name{'m'}}, guessed.serving->nodes, guessed.serving->version, increment(), {}, 2000ms,
                                world.io.get_executor(), done);
  });
  EXPECT_TRUE(redirected.committed) << redirected.why;
}

// A change that appends one byte, its result the new length.
agree::Change append(uint8_t byte) {
  return [byte](std::span<const std::optional<agree::Bytes>> current) {
    auto next = current[0].value_or(agree::Bytes{});
    next.push_back(byte);
    return agree::Changed{{next}, encode(next.size())};
  };
}

agree::Change put(agree::Bytes value) {
  return [value](std::span<const std::optional<agree::Bytes>> current) { return agree::Changed{{value}, encode(current.size())}; };
}

// Whether any prepare answer that crossed the network carried a value.
bool a_prepare_answer_carried_a_value(const Cluster& cluster) {
  for (const auto& crossed : cluster.crossed) {
    if (crossed.type != net::message::agree_prepare) continue;
    const auto answer = agree::decode_prepare_answer(crossed.answer);
    for (const auto& state : answer.states)
      if (state.value) return true;
  }
  return false;
}

size_t crossed_of(const Cluster& cluster, net::MessageType type) {
  return static_cast<size_t>(std::count_if(cluster.crossed.begin(), cluster.crossed.end(), [type](const Cluster::Crossed& each) { return each.type == type; }));
}

// Value-less prepare through the runtime (the design's "Value-less prepare and deltas"): a
// megabyte register is changed by another node with no prepare answer carrying its value,
// and the change works from the value as it was.
TEST(Simulation, AMegabyteRegisterChangesWithNoPrepareAnswerCarryingItsValue) {
  World world(17);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.recording = true;
  const auto change_at = [&](size_t at, agree::Change change) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    return out.value_or(agree::Outcome{});
  };
  const agree::Bytes megabyte(1024 * 1024, 'a');
  const auto written = change_at(0, put(megabyte));
  ASSERT_TRUE(written.committed) << written.why;
  const auto appended = change_at(1, append('b'));
  ASSERT_TRUE(appended.committed) << appended.why;
  EXPECT_EQ(decode(appended.result), megabyte.size() + 1);
  ASSERT_TRUE(appended.values[0]);
  EXPECT_EQ(appended.values[0]->size(), megabyte.size() + 1);
  EXPECT_EQ(appended.values[0]->back(), 'b');
  EXPECT_FALSE(a_prepare_answer_carried_a_value(cluster));
}

// This node's acceptor missed the last write: the base is fetched from another holder, over
// the network and in pieces when larger than one, and the change works from it.
TEST(Simulation, ABaseIsFetchedFromAnotherHolderInPiecesWhenThisNodesAcceptorIsBehind) {
  World world(19);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto change_at = [&](size_t at, agree::Change change) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    return out.value_or(agree::Outcome{});
  };
  // Three and a half pieces, written by node 0 while node 2 hears nothing from it.
  const agree::Bytes large(3 * agree::max_piece + agree::max_piece / 2, 'x');
  cluster.block(0, 2);
  ASSERT_TRUE(change_at(0, put(large)).committed);
  ASSERT_FALSE(cluster.store(2).state(counter_slot, agree::Name{'m'}));
  cluster.unblock_all();
  cluster.recording = true;
  const auto appended = change_at(2, append('y'));
  ASSERT_TRUE(appended.committed) << appended.why;
  EXPECT_EQ(decode(appended.result), large.size() + 1);
  EXPECT_FALSE(a_prepare_answer_carried_a_value(cluster));
  // Four pieces from one holder, or more if a holder gave way to another.
  EXPECT_GE(crossed_of(cluster, net::message::agree_fetch), 4u);
}

TEST(Simulation, ACutLargeAcceptCommitsBeforeItsDeadlineLoadingItsValueOncePerFetch) {
  // Defect 2 (2026-12-15): a large accept's round is cut; its accepts arrive late, so its retry's value-less prepare
  // finds the value newest and fetches it in pieces, from the proposer's own acceptor first (no message). Each piece
  // loaded the whole value again: n pieces, n loads. The same cut with a value of one piece and of eight must load
  // the same number of times; what else loads (the acceptors' answers) is the same in both.
  const auto values_loaded = [](size_t pieces) {
    World world(23);
    Cluster cluster(world, 3, NetworkFaults{});
    size_t accepts_held = 0;
    bool cut = false;
    cluster.holding = [&](size_t from, size_t, net::MessageType type) {
      if (from != 0) return false;
      if (type == net::message::agree_accept && accepts_held < 2) {
        ++accepts_held;
        return true;
      }
      if (type == net::message::agree_prepare && accepts_held == 2 && !cut) {
        // The round was cut and is retried: its accepts arrive now, ahead of the retry's prepare.
        cut = true;
        cluster.release(0, 1);
        cluster.release(0, 2);
        for (size_t i = 0; i < cluster.size(); ++i) cluster.store(i).value_loads = 0;
      }
      return false;
    };
    std::optional<agree::Outcome> out;
    cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version,
                                put(agree::Bytes(pieces * agree::max_piece, 'x')), {}, 20000ms, world.io.get_executor(),
                                [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 50'000'000);
    EXPECT_TRUE(cut) << "the round was not cut, at " << pieces << " pieces";
    EXPECT_TRUE(out && out->committed) << (out ? out->why : "no outcome") << ", at " << pieces << " pieces";
    size_t loads = 0;
    for (size_t i = 0; i < cluster.size(); ++i) loads += cluster.store(i).value_loads;
    return loads;
  };
  const auto one = values_loaded(1);
  const auto eight = values_loaded(8);
  EXPECT_GT(one, 0u) << "the retry loaded no value";
  EXPECT_EQ(eight, one) << "a fetch of eight pieces loaded its value " << eight - one << " more times than one of one piece";
}

// The owner's reduction through the runtime: it asks for an answer behind the base, which is
// fetched by that answer's own ballot (here from this node's own acceptor), and it sees that
// older value.
TEST(Simulation, AnAnswerTheReductionAsksForIsFetchedByItsOwnBallot) {
  World world(23);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto change_at = [&](size_t at, agree::Change change, agree::Reduce reduce) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change),
                                 std::move(reduce), 5000ms, world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    return out.value_or(agree::Outcome{});
  };
  ASSERT_TRUE(change_at(0, put(agree::Bytes{'o', 'l', 'd'}), {}).committed);
  // Node 2 misses the next write.
  cluster.block(0, 2);
  ASSERT_TRUE(change_at(0, put(agree::Bytes{'n', 'e', 'w'}), {}).committed);
  cluster.unblock_all();
  std::vector<std::string> seen;
  const agree::Reduce older = [&seen](const agree::NameState& base, std::span<const agree::NameState> answers) {
    agree::Reduced out{base.value, {}};
    for (size_t i = 0; i < answers.size(); ++i) {
      if (answers[i].accepted == base.accepted) continue;
      if (!answers[i].value) {
        out.need.push_back({i, std::nullopt});
        continue;
      }
      seen.emplace_back(answers[i].value->begin(), answers[i].value->end());
    }
    return out;
  };
  const auto read = change_at(2, append('!'), older);
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_TRUE(read.values[0]);
  EXPECT_EQ(std::string(read.values[0]->begin(), read.values[0]->end()), "new!");
  EXPECT_EQ(seen, std::vector<std::string>{"old"});
}

// An append that also returns its delta: the byte appended (the simulator's store applies a
// delta by appending it).
agree::Change append_with_delta(uint8_t byte) {
  return [byte](std::span<const std::optional<agree::Bytes>> current) {
    auto next = current[0].value_or(agree::Bytes{});
    next.push_back(byte);
    return agree::Changed{{next}, encode(next.size()), {agree::Bytes{byte}}};
  };
}

// Deltas through the runtime: to an acceptor holding the base only the delta crosses the
// network, applied in place by its store; one that missed the base is sent the whole value.
// When a store's own check refuses every delta, the names go whole and the change still
// commits. Every acceptor ends with the same value.
TEST(Simulation, ADeltaIsAppliedInPlaceAndAnAcceptorBehindIsSentTheWholeValue) {
  World world(29);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto change_at = [&](size_t at, agree::Change change) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    // Let every accept still in flight land.
    world.run_until([] { return false; }, 200'000);
    return out.value_or(agree::Outcome{});
  };
  const agree::Bytes megabyte(1024 * 1024, 'a');
  ASSERT_TRUE(change_at(0, put(megabyte)).committed);
  // Every acceptor holds the base: the other promiser is sent only the delta.
  cluster.recording = true;
  ASSERT_TRUE(change_at(1, append_with_delta('b')).committed);
  const auto small_accept = std::any_of(cluster.crossed.begin(), cluster.crossed.end(),
                                        [](const Cluster::Crossed& each) { return each.type == net::message::agree_accept && each.request_bytes < 4096; });
  EXPECT_TRUE(small_accept);
  // Node 2 misses the next change, then changes the register itself: its own acceptor is
  // behind the base, so it is sent the whole value. The next change is node 1's, which took
  // the last: a fast-path miss with node 2 silent would end unknown, rightly (node 2 might have
  // taken it and been built on), which is not what this test is about.
  cluster.block(1, 2);
  ASSERT_TRUE(change_at(1, append_with_delta('c')).committed);
  cluster.unblock_all();
  const auto changed = change_at(2, append_with_delta('d'));
  ASSERT_TRUE(changed.committed) << changed.why;
  EXPECT_EQ(decode(changed.result), megabyte.size() + 3);
  for (size_t at = 0; at < 3; ++at) {
    const auto held = cluster.store(at).state(counter_slot, agree::Name{'m'});
    if (!held || held->accepted != changed.ballot) continue;
    ASSERT_TRUE(held->value);
    EXPECT_EQ(held->value->size(), megabyte.size() + 3) << "at " << at;
    EXPECT_EQ(held->value->back(), 'd');
  }

  // Every store now refuses deltas: they go whole, and the change commits.
  for (size_t at = 0; at < 3; ++at) cluster.store(at).refuse_deltas = true;
  const auto whole = change_at(1, append_with_delta('e'));
  ASSERT_TRUE(whole.committed) << whole.why;
  EXPECT_EQ(decode(whole.result), megabyte.size() + 4);
}

// The value-less change through the runtime (part 6): a delta on a megabyte is committed with
// no value fetched or sent; the next takes the fast path, its summary checked; a read with no
// delta commits with no accept; an acceptor lacking the base is named, caught up by an
// identity change(), and counted again after; a declined change ends at once.
TEST(Simulation, AValueLessChangeCarriesOnlyDeltas) {
  World world(37);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto settle = [&] { world.run_until([] { return false; }, 200'000); };
  const auto deltas_at = [&](size_t at, agree::DeltaChange change, std::chrono::milliseconds deadline = 5000ms) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change_deltas(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), deadline,
                                        world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    settle();
    return out.value_or(agree::Outcome{});
  };
  const auto whole_at = [&](size_t at, agree::Change change) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    settle();
    return out.value_or(agree::Outcome{});
  };
  // The simulator's store summarises a value by its length and applies a delta by appending,
  // so a change knows exactly the summary its commit leaves.
  const auto append = [](uint8_t byte) {
    return agree::DeltaChange([byte](std::span<const agree::Base> bases) {
      const auto length = bases[0].has_value ? decode(std::optional<agree::Bytes>(bases[0].summary)) : 0;
      return agree::Deltas{{agree::Bytes{byte}}, encode(length + 1), false, {encode(length + 1)}};
    });
  };
  const agree::Bytes megabyte(1024 * 1024, 'v');
  ASSERT_TRUE(whole_at(0, put(megabyte)).committed);

  cluster.recording = true;
  bool local = false;
  const auto first = deltas_at(1, [&](std::span<const agree::Base> bases) {
    local = bases[0].local;
    return agree::Deltas{{agree::Bytes{'a'}}, encode(megabyte.size() + 1), false, {encode(megabyte.size() + 1)}};
  });
  ASSERT_TRUE(first.committed) << first.why;
  EXPECT_TRUE(local);
  EXPECT_TRUE(first.values.empty());
  EXPECT_FALSE(a_prepare_answer_carried_a_value(cluster));
  EXPECT_EQ(crossed_of(cluster, net::message::agree_fetch), 0u);
  for (const auto& each : cluster.crossed) {
    if (each.type == net::message::agree_accept) {
      EXPECT_LT(each.request_bytes, 4096u);
    }
  }
  const auto fast = deltas_at(1, append('b'));
  ASSERT_TRUE(fast.committed) << fast.why;
  EXPECT_TRUE(fast.fast);
  EXPECT_EQ(decode(fast.result), megabyte.size() + 2);

  // A read with no delta: one round, no accept.
  cluster.crossed.clear();
  const agree::DeltaChange none = [](std::span<const agree::Base> bases) {
    return agree::Deltas{std::vector<std::optional<agree::Bytes>>(bases.size()), agree::Bytes(bases[0].summary)};
  };
  const auto read = deltas_at(2, none);
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(decode(read.result), megabyte.size() + 2);
  EXPECT_EQ(crossed_of(cluster, net::message::agree_accept), 0u);

  // Node 2 misses a change, and node 1 goes down: a majority now needs node 2, which lacks
  // the base. It is named, and the change cannot commit. (Node 0 has no fast path cached, so
  // it goes the full way at once.)
  cluster.block(1, 2);
  ASSERT_TRUE(deltas_at(1, append('c')).committed);
  cluster.unblock_all();
  cluster.crash(1);
  const auto stuck = deltas_at(0, append('d'), 800ms);
  EXPECT_FALSE(stuck.committed);
  EXPECT_EQ(stuck.need_whole, cluster.ids({2}));
  // An identity change() sends node 2 the whole value; then the value-less change commits.
  const auto caught = whole_at(0, [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.begin(), current.end()), {}, {}, true};
  });
  ASSERT_TRUE(caught.committed) << caught.why;
  const auto after = deltas_at(0, append('e'));
  ASSERT_TRUE(after.committed) << after.why;
  EXPECT_TRUE(after.need_whole.empty());
  // 'd', accepted by node 0 alone, may have been carried on by the catch-up, as Paxos allows.
  const auto held = cluster.store(2).state(counter_slot, agree::Name{'m'});
  ASSERT_TRUE(held && held->value);
  EXPECT_EQ(decode(after.result), held->value->size());
  EXPECT_GE(held->value->size(), megabyte.size() + 4);
  EXPECT_EQ(held->value->back(), 'e');

  // Declined: at once, nothing sent.
  const auto declined = deltas_at(0, [](std::span<const agree::Base>) { return agree::Deltas{{}, {}, true}; });
  EXPECT_FALSE(declined.committed);
  EXPECT_EQ(declined.why, "declined");
  EXPECT_EQ(declined.attempts, 1u);
}

// Kvasir's ranges: a transfer whose new acceptors were caught up beforehand by the store's own
// means sends no value at all. Every prepare answer is value-less, every accept carries the
// ballot only, and the new acceptors hold the value at the transfer's ballot.
TEST(Simulation, ATransferWhoseNewAcceptorsHoldTheValuesSendsNoValue) {
  World world(31);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  const auto told = [&](auto start) {
    std::optional<agree::Outcome> out;
    start([&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    world.run_until([] { return false; }, 200'000);
    return out.value_or(agree::Outcome{});
  };
  constexpr agree::Slot moved_slot = 1;
  const agree::Bytes megabyte(1024 * 1024, 'r');
  const auto written = told([&](auto done) {
    cluster.agreement(0).change(Cluster::space, moved_slot, {agree::Name{'m'}}, cluster.ids({0, 1, 2}), 0, put(megabyte), {}, 5000ms, world.io.get_executor(),
                                done);
  });
  ASSERT_TRUE(written.committed) << written.why;
  // Nodes 3 and 4 copy the range from node 0, as a store's own catch-up would.
  const auto state = cluster.store(0).state(moved_slot, agree::Name{'m'});
  ASSERT_TRUE(state);
  for (const size_t at : {3, 4}) {
    agree::Held copy;
    copy.names = {agree::Name{'m'}};
    copy.states = {*state};
    cluster.store(at).keep(moved_slot, copy, [](Store::Kept kept) { ASSERT_TRUE(kept.kept); });
  }
  cluster.recording = true;
  const auto moved = told([&](auto done) {
    cluster.agreement(2).transfer(Cluster::space, moved_slot, cluster.ids({0, 1, 2}), 0, cluster.ids({2, 3, 4}), 1, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(moved.committed) << moved.why;
  EXPECT_FALSE(a_prepare_answer_carried_a_value(cluster));
  for (const auto& each : cluster.crossed)
    if (each.type == net::message::agree_accept) {
      EXPECT_LT(each.request_bytes, 64u * 1024) << "an accept to node " << each.to;
    }
  for (const size_t at : {3, 4}) {
    const auto held = cluster.store(at).state(moved_slot, agree::Name{'m'});
    ASSERT_TRUE(held);
    EXPECT_EQ(held->accepted, moved.ballot);
    ASSERT_TRUE(held->value);
    EXPECT_EQ(*held->value, megabyte);
  }
}

// The same, the new acceptor caught up by `agree.seed` from a member: asked with headers, then sent the
// value it lacks, over the world, through its own store. The move's accept then carries no value.
TEST(Simulation, AMoveSendsASeededNodeNoValue) {
  World world(32);
  Cluster cluster(world, 4, NetworkFaults{}, true, 3);
  const agree::Name name{'m'};
  constexpr agree::Slot moved_slot = 1;
  const agree::Bytes megabyte(1024 * 1024, 'r');
  const auto told = [&](auto start) {
    std::optional<agree::Outcome> out;
    start([&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 5'000'000);
    world.run_until([] { return false; }, 200'000);
    return out.value_or(agree::Outcome{});
  };
  const auto written = told([&](auto done) {
    cluster.agreement(0).change(Cluster::space, moved_slot, {name}, cluster.ids({0, 1, 2}), 0, put(megabyte), {}, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(written.committed) << written.why;
  const auto held = cluster.store(0).state(moved_slot, name);
  ASSERT_TRUE(held);
  const auto seed = [&](size_t from, bool with_value, uint64_t table) {
    const agree::Seed sent{
        cluster.genesis(), moved_slot, {name}, {{held->accepted, with_value ? held->value : std::nullopt, held->changed_at, held->summary, true}}};
    std::optional<agree::SeedAnswer> answer;
    cluster.call(from, 3, net::message::agree_seed, agree::encode(agree::SeedMessage{Cluster::space, sent, table}), 2000ms,
                 [&](std::optional<net::Bytes> reply, std::string) {
                   if (reply) answer = agree::decode_seed_answer(*reply);
                 });
    world.run_until([&] { return answer.has_value(); }, 5'000'000);
    return answer;
  };
  const auto table = agree::table_fingerprint(Cluster::slots, cluster.genesis());
  const auto stranger = seed(0, true, table + 1);
  ASSERT_TRUE(stranger);
  EXPECT_TRUE(stranger->refused) << "another cluster's table";
  EXPECT_FALSE(cluster.store(3).state(moved_slot, name));

  const auto asked = seed(0, false, table);
  ASSERT_TRUE(asked);
  ASSERT_FALSE(asked->refused) << asked->refused->why;
  EXPECT_EQ(asked->lacks, std::vector<size_t>{0});
  const auto sent = seed(0, true, table);
  ASSERT_TRUE(sent);
  ASSERT_FALSE(sent->refused) << sent->refused->why;
  EXPECT_TRUE(sent->lacks.empty());
  const auto kept = cluster.store(3).state(moved_slot, name);
  ASSERT_TRUE(kept);
  EXPECT_EQ(kept->accepted, held->accepted);
  EXPECT_EQ(kept->summary, held->summary);
  // The store loads it without its value, and knows it by its ballot and summary.
  const auto again = seed(1, false, table);
  ASSERT_TRUE(again);
  ASSERT_FALSE(again->refused) << again->refused->why;
  EXPECT_TRUE(again->lacks.empty());

  cluster.recording = true;
  const auto moved = told([&](auto done) {
    cluster.agreement(1).transfer(Cluster::space, moved_slot, cluster.ids({0, 1, 2}), 0, cluster.ids({1, 2, 3}), 1, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(moved.committed) << moved.why;
  size_t accepts = 0;
  for (const auto& each : cluster.crossed) {
    if (each.type != net::message::agree_accept || each.to != 3) continue;
    ++accepts;
    EXPECT_LT(each.request_bytes, 64u * 1024);
  }
  EXPECT_GT(accepts, 0u);
  const auto joined = cluster.store(3).state(moved_slot, name);
  ASSERT_TRUE(joined);
  EXPECT_EQ(joined->accepted, moved.ballot);
  ASSERT_TRUE(joined->value);
  EXPECT_EQ(*joined->value, megabyte);
}

// Agreement::seed(): node 0 of a founded space of three sends node 3 what it holds of a slot.
struct SeedSending : ::testing::Test {
  template <typename Outcome, typename Start>
  Outcome told(Start start) {
    auto out = std::make_shared<std::optional<Outcome>>();
    start([out](Outcome outcome) { *out = std::move(outcome); });
    world.run_until([&] { return out->has_value(); }, 5'000'000);
    EXPECT_TRUE(out->has_value()) << "never told";
    return out->value_or(Outcome{});
  }

  void SetUp() override {
    const auto founded = told<agree::Outcome>([&](auto done) { cluster.agreement(0).found(Cluster::space, 5000ms, world.io.get_executor(), done); });
    ASSERT_TRUE(founded.committed) << founded.why;
    settle();
    cluster.recording = true;
  }
  void settle() {
    world.run_until([] { return false; }, 200'000);
  }
  // Told, and by default everything on its way landed: every deadline waiting passes with it.
  void write(const agree::Name& name, agree::Change change, bool landed = true) {
    const auto written = told<agree::Outcome>([&](auto done) {
      cluster.agreement(0).change(Cluster::space, slot, {name}, members, 0, std::move(change), {}, 5000ms, world.io.get_executor(), done);
    });
    ASSERT_TRUE(written.committed) << written.why;
    if (landed) settle();
  }
  agree::Seeded seed(size_t from = 0, size_t to = 3, uint64_t version = 0, std::chrono::milliseconds deadline = 5000ms) {
    cluster.crossed.clear();
    return told<agree::Seeded>(
        [&](auto done) { cluster.agreement(from).seed(Cluster::space, slot, members, version, cluster.id(to), deadline, world.io.get_executor(), done); });
  }
  // Node 0's store holds this for the name, whatever an acceptor would have done; an empty state: nothing.
  void hold_state(const agree::Name& name, const agree::AcceptorState& state) {
    agree::Held held;
    held.slot = *cluster.store(0).slot(slot);
    held.floor = cluster.store(0).floor();
    held.names = {name};
    held.states = {state};
    bool kept = false;
    cluster.store(0).keep(slot, held, [&](Store::Kept outcome) { kept = outcome.kept; });
    ASSERT_TRUE(kept);
  }
  // The sizes of the seeds that were answered, in order.
  std::vector<size_t> seeds() const {
    std::vector<size_t> out;
    for (const auto& each : cluster.crossed)
      if (each.type == net::message::agree_seed) out.push_back(each.request_bytes);
    return out;
  }
  static agree::Change remove() {
    return [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{std::vector<std::optional<agree::Bytes>>(1), {}}; };
  }

  static constexpr agree::Slot slot = 1;
  World world{610};
  Cluster cluster{world, 4, NetworkFaults{}, true, 3};
  const std::vector<identity::NodeId> members = cluster.ids({0, 1, 2});
};

TEST_F(SeedSending, TheJoiningNodeIsSentWhatItLacksInBatches) {
  const agree::Bytes large(600 * 1024, 'v'), larger(2 * 1024 * 1024, 'w');
  for (const auto name : agree::Name{'a', 'b', 'c'}) ASSERT_NO_FATAL_FAILURE(write({name}, put(large)));
  ASSERT_NO_FATAL_FAILURE(write({'d'}, put(larger)));
  ASSERT_NO_FATAL_FAILURE(write({'e'}, put({1})));
  ASSERT_NO_FATAL_FAILURE(write({'f'}, put({1})));
  ASSERT_NO_FATAL_FAILURE(write({'f'}, remove()));

  const auto seeded = seed();
  ASSERT_TRUE(seeded.complete) << seeded.why;
  EXPECT_EQ(seeded.names, 6u);
  // The tombstone was kept from its header.
  EXPECT_EQ(seeded.sent, 5u);
  EXPECT_EQ(seeded.bytes, 3 * large.size() + larger.size() + 1);
  // The headers; then a, b, c, d and e, each value alone, as no two neighbours fit in a batch.
  const auto sizes = seeds();
  ASSERT_EQ(sizes.size(), 6u);
  EXPECT_LT(sizes[0], 4096u);
  for (size_t i = 1; i < 4; ++i) EXPECT_LT(sizes[i], 1024u * 1024);
  for (const auto name : agree::Name{'a', 'b', 'c', 'd', 'e', 'f'}) {
    const auto mine = cluster.store(0).state(slot, {name});
    const auto theirs = cluster.store(3).state(slot, {name});
    ASSERT_TRUE(mine && theirs) << name;
    EXPECT_EQ(theirs->accepted, mine->accepted);
    EXPECT_EQ(theirs->value, mine->value);
  }

  // Again, after one name was written: its value alone goes.
  ASSERT_NO_FATAL_FAILURE(write({'e'}, put({2, 2})));
  const auto again = seed();
  ASSERT_TRUE(again.complete) << again.why;
  EXPECT_EQ(again.sent, 1u);
  EXPECT_EQ(again.bytes, 2u);
  EXPECT_EQ(seeds().size(), 2u);
}

TEST_F(SeedSending, SmallValuesShareABatch) {
  for (const auto name : agree::Name{'a', 'b', 'c'}) ASSERT_NO_FATAL_FAILURE(write({name}, put({name})));
  const auto seeded = seed();
  ASSERT_TRUE(seeded.complete) << seeded.why;
  EXPECT_EQ(seeded.sent, 3u);
  EXPECT_EQ(seeds().size(), 2u);
}

TEST_F(SeedSending, LongNamesAreAskedAboutAPageAtATime) {
  constexpr uint8_t count = 20;
  for (uint8_t i = 0; i < count; ++i) ASSERT_NO_FATAL_FAILURE(write(agree::Name(60 * 1024, i), put({i})));
  const auto seeded = seed();
  ASSERT_TRUE(seeded.complete) << seeded.why;
  EXPECT_EQ(seeded.names, count);
  EXPECT_EQ(seeded.sent, count);
  for (const auto size : seeds()) EXPECT_LT(size, 1024u * 1024 + 16 * 1024);
  for (uint8_t i = 0; i < count; ++i) EXPECT_TRUE(cluster.store(3).state(slot, agree::Name(60 * 1024, i)));
}

TEST_F(SeedSending, ASlotThatHoldsNothingIsSeededAtOnce) {
  const auto seeded = seed();
  EXPECT_TRUE(seeded.complete) << seeded.why;
  EXPECT_EQ(seeded.names, 0u);
  EXPECT_TRUE(seeds().empty());
}

// The header waits on the way while its name is written again: the value that goes is the newer one.
TEST_F(SeedSending, AValueWrittenSinceItsHeaderGoesAsItNowIs) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  cluster.hold(0, 3);
  std::optional<agree::Seeded> seeded;
  cluster.agreement(0).seed(Cluster::space, slot, members, 0, cluster.id(3), 60'000ms, world.io.get_executor(),
                            [&](agree::Seeded outcome) { seeded = std::move(outcome); });
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({2, 2}), false));
  ASSERT_FALSE(seeded) << "told before its header arrived";
  cluster.release(0, 3);
  ASSERT_TRUE(world.run_until([&] { return seeded.has_value(); }, 5'000'000));
  ASSERT_TRUE(seeded->complete) << seeded->why;
  const auto held = cluster.store(3).state(slot, {'a'});
  ASSERT_TRUE(held);
  EXPECT_EQ(held->value, (agree::Bytes{2, 2}));
  EXPECT_EQ(held->accepted, cluster.store(0).state(slot, {'a'})->accepted);
}

// A move to the set not known to be committed: the set before it may serve yet, and the joining node's
// states under that one count.
TEST_F(SeedSending, NothingIsSentFromARecordThatIsNotSettled) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  const auto settled = cluster.store(0).slot(slot);
  ASSERT_TRUE(settled && settled->served);
  const auto recorded = [&](std::optional<agree::ReplicaSet> served, std::optional<agree::ReplicaSet> pending) {
    agree::Held held;
    held.slot = *settled;
    held.slot.served = std::move(served);
    held.slot.pending_from = std::move(pending);
    cluster.store(0).keep(slot, held, [](Store::Kept kept) { ASSERT_TRUE(kept.kept); });
  };
  const auto newer = agree::ReplicaSet::of(members, 1);
  recorded(newer, settled->served);
  const auto pending = seed(0, 3, 1);
  EXPECT_FALSE(pending.complete);
  EXPECT_FALSE(pending.why.empty());
  // Another set than the one named, and none at all.
  const auto older = seed(0, 3, 0);
  EXPECT_FALSE(older.complete);
  EXPECT_FALSE(older.serving) << "a set whose move is not known to be committed may not serve yet";
  // Settled, it is the one that serves.
  recorded(newer, std::nullopt);
  const auto told_newer = seed(0, 3, 0);
  EXPECT_FALSE(told_newer.complete);
  EXPECT_EQ(told_newer.serving, newer);
  recorded(std::nullopt, std::nullopt);
  EXPECT_FALSE(seed(0, 3, 0).complete);
  EXPECT_FALSE(cluster.store(3).state(slot, {'a'}));
  EXPECT_TRUE(seeds().empty());
}

TEST_F(SeedSending, OnlyAMemberSeedsAndOnlyANodeThatIsNone) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  EXPECT_FALSE(seed(3, 3).complete);
  EXPECT_FALSE(seed(0, 1).complete);
  EXPECT_TRUE(seeds().empty());
}

TEST_F(SeedSending, ANodeWithANewerRecordSaysWhichSetServes) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  // Node 0 misses the move that took it out.
  cluster.block(1, 0);
  const auto moved = told<agree::Outcome>(
      [&](auto done) { cluster.agreement(1).transfer(Cluster::space, slot, members, 0, cluster.ids({1, 2, 3}), 1, 5000ms, world.io.get_executor(), done); });
  ASSERT_TRUE(moved.committed) << moved.why;
  settle();
  cluster.unblock_all();
  const auto seeded = seed();
  EXPECT_FALSE(seeded.complete);
  EXPECT_EQ(seeded.serving, agree::ReplicaSet::of(cluster.ids({1, 2, 3}), 1));
  EXPECT_EQ(seeded.sent, 0u);
}

TEST_F(SeedSending, ANodeThatCannotBeReachedCostsTheDeadline) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  cluster.block(0, 3);
  const auto began = cluster.time()->now();
  const auto seeded = seed(0, 3, 0, 700ms);
  EXPECT_FALSE(seeded.complete);
  EXPECT_FALSE(seeded.why.empty());
  EXPECT_LE(cluster.time()->now() - began, 800ms);
  // No time at all: nothing is tried.
  cluster.unblock_all();
  EXPECT_FALSE(seed(0, 3, 0, 0ms).complete);
  EXPECT_TRUE(seeds().empty());
}

// The seeding node stops with its header on the way: the caller is told all the same, and no value goes.
TEST_F(SeedSending, ANodeThatStopsTellsItsCaller) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  std::optional<agree::Seeded> seeded;
  cluster.agreement(0).seed(Cluster::space, slot, members, 0, cluster.id(3), 5000ms, world.io.get_executor(),
                            [&](agree::Seeded outcome) { seeded = std::move(outcome); });
  cluster.crash(0);
  ASSERT_TRUE(world.run_until([&] { return seeded.has_value(); }, 5'000'000));
  EXPECT_FALSE(seeded->complete);
  EXPECT_FALSE(cluster.store(3).state(slot, {'a'}));
}

// Its header has gone when the name is forgotten: its value does not go, and the rest do.
TEST_F(SeedSending, ANameForgottenSinceItsHeaderIsNotSent) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  ASSERT_NO_FATAL_FAILURE(write({'b'}, put({2})));
  cluster.hold(0, 3);
  std::optional<agree::Seeded> seeded;
  cluster.agreement(0).seed(Cluster::space, slot, members, 0, cluster.id(3), 60'000ms, world.io.get_executor(),
                            [&](agree::Seeded outcome) { seeded = std::move(outcome); });
  // By time, as the next event but for this one is the seeding's own deadline.
  bool sent = false;
  world.after(100, [&] { sent = true; });
  ASSERT_TRUE(world.run_until([&] { return sent; }, 5'000'000));
  ASSERT_FALSE(seeded) << "told before its header arrived";
  ASSERT_NO_FATAL_FAILURE(hold_state({'a'}, agree::AcceptorState{}));
  cluster.release(0, 3);
  ASSERT_TRUE(world.run_until([&] { return seeded.has_value(); }, 5'000'000));
  EXPECT_TRUE(seeded->complete) << seeded->why;
  EXPECT_EQ(seeded->names, 2u);
  EXPECT_EQ(seeded->sent, 1u);
  EXPECT_FALSE(cluster.store(3).state(slot, {'a'}));
  EXPECT_TRUE(cluster.store(3).state(slot, {'b'}));
}

// A store that says it holds a value and gives none, and one whose summary no message may carry.
TEST_F(SeedSending, AStoreThatGivesWhatCannotGoEndsIt) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  auto state = *cluster.store(0).state(slot, {'a'});
  state.value.reset();
  ASSERT_TRUE(state.has_value);
  ASSERT_NO_FATAL_FAILURE(hold_state({'b'}, state));
  const auto valueless = seed();
  EXPECT_FALSE(valueless.complete);
  EXPECT_NE(valueless.why.find("gave no value"), std::string::npos) << valueless.why;
  EXPECT_FALSE(cluster.store(3).state(slot, {'b'}));

  state.summary.assign(agree::max_summary + 1, 0);
  ASSERT_NO_FATAL_FAILURE(hold_state({'c'}, state));
  const auto summarised = seed();
  EXPECT_FALSE(summarised.complete);
  EXPECT_NE(summarised.why.find("summary"), std::string::npos) << summarised.why;
  EXPECT_TRUE(seeds().empty());
}

TEST_F(SeedSending, AnAnswerThatMakesNoSenseEndsIt) {
  ASSERT_NO_FATAL_FAILURE(write({'a'}, put({1})));
  const auto answering = [&](net::Bytes answer) {
    cluster.altered = [answer = std::move(answer)](size_t, net::MessageType type, net::Bytes sent) {
      return type == net::message::agree_seed ? answer : std::move(sent);
    };
  };
  answering({0xFF});
  const auto unreadable = seed();
  EXPECT_FALSE(unreadable.complete);
  EXPECT_NE(unreadable.why.find("could not be read"), std::string::npos) << unreadable.why;
  // One name was asked about, so there is no second to lack.
  answering(agree::encode(agree::SeedAnswer{std::nullopt, {1}}));
  const auto past = seed();
  EXPECT_FALSE(past.complete);
  EXPECT_NE(past.why.find("more than it was asked about"), std::string::npos) << past.why;
  EXPECT_EQ(past.sent, 0u);
}

TEST_F(SeedSending, ASpaceNotServedIsToldAndASlotPastTheTableIsThrown) {
  const auto unserved =
      told<agree::Seeded>([&](auto done) { cluster.agreement(0).seed("another", slot, members, 0, cluster.id(3), 5000ms, world.io.get_executor(), done); });
  EXPECT_FALSE(unserved.complete);
  EXPECT_FALSE(unserved.why.empty());
  EXPECT_THROW(cluster.agreement(0).seed(Cluster::space, Cluster::slots, members, 0, cluster.id(3), 5000ms, world.io.get_executor(), [](agree::Seeded) {}),
               std::invalid_argument);
}

// A slot moved off node 0 and, once a name has been forgotten, back again. Node 0 kept what it held
// when it left, the forgotten name's value among it, which no replica it left behind holds.
struct Returning {
  explicit Returning(uint64_t seed) : world(seed), cluster(world, 4, NetworkFaults{}, true, 3) {}

  template <typename Start>
  agree::Outcome told(Start start) {
    std::optional<agree::Outcome> out;
    start([&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    // The settles and the last answers land.
    world.run_until([] { return false; }, 200'000);
    return out.value_or(agree::Outcome{});
  }

  agree::Outcome write(size_t by, const agree::Name& name, agree::Change change, const std::vector<identity::NodeId>& set, uint64_t version) {
    return told([&](auto done) {
      cluster.agreement(by).change(Cluster::space, slot, {name}, set, version, std::move(change), {}, 2000ms, world.io.get_executor(), done);
    });
  }

  agree::Outcome move(const std::vector<identity::NodeId>& from, uint64_t version, const std::vector<identity::NodeId>& to) {
    return told([&](auto done) { cluster.agreement(1).transfer(Cluster::space, slot, from, version, to, version + 1, 2000ms, world.io.get_executor(), done); });
  }

  // Node 0 gone from the set, then the name forgotten by every replica that serves it.
  void leave_and_forget() {
    const auto written = write(0, gone, put({7}), home, 0);
    ASSERT_TRUE(written.committed) << written.why;
    const auto left = move(home, 0, away);
    ASSERT_TRUE(left.committed) << left.why;
    const auto forgotten = told([&](auto done) { cluster.agreement(1).forget(Cluster::space, slot, {gone}, away, 1, 2000ms, world.io.get_executor(), done); });
    ASSERT_TRUE(forgotten.forgotten) << forgotten.why;
  }

  // Read by node 0 with node 1 alone, so what node 0 holds is always among the answers.
  void expect_still_forgotten() {
    cluster.block(0, 2);
    const auto read = told([&](auto done) { cluster.agreement(0).read(Cluster::space, slot, {gone}, home, 2, {}, 2000ms, world.io.get_executor(), done); });
    ASSERT_TRUE(read.committed) << read.why;
    ASSERT_EQ(read.values.size(), 1u);
    EXPECT_FALSE(read.values[0]) << "a forgotten name came back with the node that had left";
  }

  static constexpr agree::Slot slot = 1;
  const agree::Name gone{'g'};
  World world;
  Cluster cluster;
  const std::vector<identity::NodeId> home = cluster.ids({0, 1, 2});
  const std::vector<identity::NodeId> away = cluster.ids({1, 2, 3});
};

TEST(FormerMember, BringsNoForgottenNameBackByTheMoveItTakes) {
  Returning slot(601);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  EXPECT_TRUE(back.names.empty()) << "the move carried a name no replica of the old set holds";
  slot.expect_still_forgotten();
}

TEST(FormerMember, BringsNoForgottenNameBackByAMoveItMissed) {
  Returning slot(602);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  slot.cluster.block(1, 0);
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  slot.cluster.unblock_all();
  slot.expect_still_forgotten();
}

// A write of another name leaves its record of the slot as new as anyone's.
TEST(FormerMember, BringsNoForgottenNameBackOnceItsRecordIsCurrent) {
  Returning slot(603);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  slot.cluster.block(1, 0);
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  slot.cluster.unblock_all();
  const auto other = slot.write(0, agree::Name{'o'}, put({1}), slot.home, 2);
  ASSERT_TRUE(other.committed) << other.why;
  slot.expect_still_forgotten();
}

// A move given up once its mover alone had taken its accept (the old set is asked first, so no joining node has).
// The old set serves on and deletes a name; the move made again must not bring it back from the mover's copy.
TEST(FormerMember, AMoveGivenUpLeavesNoForgottenNameOnTheJoiningNode) {
  constexpr size_t mover = 1, joining = 3;
  Returning slot(604);
  const auto written = slot.write(0, slot.gone, put({7}), slot.home, 0);
  ASSERT_TRUE(written.committed) << written.why;

  // The mover's promises are on their way, a majority of each set with its own, and the name's value is in
  // its own store; its accepts to the old set are lost.
  slot.cluster.recording = true;
  std::optional<agree::Outcome> given_up;
  slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(),
                                         [&](agree::Outcome outcome) { given_up = std::move(outcome); });
  const auto promised = [&](size_t by) {
    return std::any_of(slot.cluster.crossed.begin(), slot.cluster.crossed.end(),
                       [&](const auto& each) { return each.type == net::message::agree_prepare && each.from == mover && each.to == by; });
  };
  ASSERT_TRUE(slot.world.run_until([&] { return promised(2) || (promised(0) && promised(joining)); }, 2'000'000));
  for (const size_t old : {0, 1, 2}) slot.cluster.block(mover, old);
  ASSERT_TRUE(slot.world.run_until([&] { return given_up.has_value(); }, 2'000'000));
  ASSERT_FALSE(given_up->committed);
  slot.world.run_until([] { return false; }, 200'000);
  slot.cluster.unblock_all();

  const auto forgotten = slot.told(
      [&](auto done) { slot.cluster.agreement(0).forget(Cluster::space, slot.slot, {slot.gone}, slot.home, 0, 2000ms, slot.world.io.get_executor(), done); });
  // The mover's record names the new set, so it takes no tombstone for the old one, and none may be purged yet.
  ASSERT_TRUE(forgotten.committed) << forgotten.why;
  EXPECT_FALSE(forgotten.forgotten);
  const auto moved = slot.move(slot.home, 0, slot.away);
  ASSERT_TRUE(moved.committed) << moved.why;
  const auto purged = slot.told([&](auto done) {
    slot.cluster.agreement(mover).forget(Cluster::space, slot.slot, {slot.gone}, slot.away, 1, 2000ms, slot.world.io.get_executor(), done);
  });
  EXPECT_TRUE(purged.forgotten) << purged.why;
  // Read by the joining node with node 1 alone, so what it holds is among the answers.
  slot.cluster.block(joining, 2);
  const auto read = slot.told([&](auto done) {
    slot.cluster.agreement(joining).read(Cluster::space, slot.slot, {slot.gone}, slot.away, 1, {}, 2000ms, slot.world.io.get_executor(), done);
  });
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_EQ(read.values.size(), 1u);
  EXPECT_FALSE(read.values[0]) << "a forgotten name came back from a move that was given up";
}

// Node 0 missed the move that took it out of the set, and the name's forgetting. Its record still names
// the old set, so it makes the same move again, as a driver would.
TEST(FormerMember, AStragglerMakingAFinishedMoveAgainBringsNoForgottenNameBack) {
  constexpr size_t straggler = 0, mover = 1;
  Returning slot(605);
  const auto written = slot.write(straggler, slot.gone, put({7}), slot.home, 0);
  ASSERT_TRUE(written.committed) << written.why;
  slot.cluster.block(mover, straggler);
  const auto left = slot.move(slot.home, 0, slot.away);
  ASSERT_TRUE(left.committed) << left.why;
  const auto forgotten = slot.told([&](auto done) {
    slot.cluster.agreement(mover).forget(Cluster::space, slot.slot, {slot.gone}, slot.away, 1, 2000ms, slot.world.io.get_executor(), done);
  });
  ASSERT_TRUE(forgotten.forgotten) << forgotten.why;
  slot.cluster.unblock_all();
  const auto kept = slot.cluster.store(straggler).slot(slot.slot);
  ASSERT_TRUE(kept && kept->served);
  ASSERT_EQ(kept->served->nodes, slot.home) << "node 0 heard of the move";

  // Without node 2, the old set's majority needs node 0's own answer.
  slot.cluster.block(straggler, 2);
  const auto again = slot.told([&](auto done) {
    slot.cluster.agreement(straggler).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(), done);
  });
  slot.cluster.unblock_all();
  EXPECT_TRUE(again.names.empty()) << "the move carried a name the new set has forgotten";
  const auto read = slot.told([&](auto done) {
    slot.cluster.agreement(mover).read(Cluster::space, slot.slot, {slot.gone}, slot.away, 1, {}, 2000ms, slot.world.io.get_executor(), done);
  });
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_EQ(read.values.size(), 1u);
  EXPECT_FALSE(read.values[0]) << "a forgotten name came back by a finished move made again";
}

// A store that merges what it is given into what it holds (Mimir's), on a node that comes back with the
// value of a forgotten name. The name made anew must not take the old value in, whichever way the new one
// reaches the node.
struct ReturningMerged : Returning {
  explicit ReturningMerged(uint64_t seed) : Returning(seed) {
    for (size_t i = 0; i < cluster.size(); ++i) cluster.store(i).merging = true;
  }
  void expect_the_new_life_alone() {
    const auto kept = cluster.store(0).state(slot, gone);
    ASSERT_TRUE(kept);
    EXPECT_EQ(kept->value, (agree::Bytes{1})) << "the value of the forgotten name was merged into the new one";
  }
};

TEST(FormerMember, AMergingStoreTakesNothingOldIntoAChange) {
  ReturningMerged slot(606);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  const auto anew = slot.write(1, slot.gone, put({1}), slot.home, 2);
  ASSERT_TRUE(anew.committed) << anew.why;
  slot.expect_the_new_life_alone();
}

TEST(FormerMember, AMergingStoreTakesNothingOldIntoAMove) {
  ReturningMerged slot(607);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  const auto anew = slot.write(1, slot.gone, put({1}), slot.away, 1);
  ASSERT_TRUE(anew.committed) << anew.why;
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  slot.expect_the_new_life_alone();
}

TEST(FormerMember, AMergingStoreTakesNothingOldIntoASeed) {
  ReturningMerged slot(608);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  const auto anew = slot.write(1, slot.gone, put({1}), slot.away, 1);
  ASSERT_TRUE(anew.committed) << anew.why;
  std::optional<agree::Seeded> seeded;
  slot.cluster.agreement(1).seed(Cluster::space, slot.slot, slot.away, 1, slot.cluster.id(0), 2000ms, slot.world.io.get_executor(),
                                 [&](agree::Seeded told) { seeded = std::move(told); });
  ASSERT_TRUE(slot.world.run_until([&] { return seeded.has_value(); }, 2'000'000));
  ASSERT_TRUE(seeded->complete) << seeded->why;
  slot.expect_the_new_life_alone();
}

// It missed the move back and the write, and is caught up before it votes again.
TEST(FormerMember, AMergingStoreTakesNothingOldIntoACatchUp) {
  ReturningMerged slot(609);
  ASSERT_NO_FATAL_FAILURE(slot.leave_and_forget());
  slot.cluster.block(1, 0);
  const auto back = slot.move(slot.away, 1, slot.home);
  ASSERT_TRUE(back.committed) << back.why;
  const auto anew = slot.write(1, slot.gone, put({1}), slot.home, 2);
  ASSERT_TRUE(anew.committed) << anew.why;
  slot.cluster.unblock_all();
  slot.cluster.store(0).set_ready(false);
  const auto caught_up = slot.told(
      [&](auto done) { slot.cluster.agreement(0).catch_up(Cluster::space, slot.slot, {slot.gone}, slot.home, 2, 2000ms, slot.world.io.get_executor(), done); });
  ASSERT_TRUE(caught_up.committed) << caught_up.why;
  slot.expect_the_new_life_alone();
}

// A change that meets a dead driver's move finishes it before it makes its own. The joining node's promise came
// too late to count, so it was sent the value's ballot alone; by the time it asks for the value it has promised the
// change's higher ballot, and lacks the value as any minority may. What it lacks hides nothing from a read it
// answers, and the read leaves the value there.
TEST(FormerMember, AFinishedMovesJoiningNodeHidesNoValueItWasNotGiven) {
  constexpr size_t driver = 0, finisher = 1, joining = 3;
  Returning slot(611);
  const auto written = slot.write(finisher, slot.gone, put({7}), slot.home, 0);
  ASSERT_TRUE(written.committed) << written.why;
  const auto pending = [&](size_t i) {
    const auto record = slot.cluster.store(i).slot(slot.slot);
    return record && record->pending_from;
  };
  slot.cluster.agreement(driver).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(), [](agree::Outcome) {});
  ASSERT_TRUE(slot.world.run_until([&] { return pending(finisher) || pending(2); }, 2'000'000));
  slot.cluster.crash(driver);
  ASSERT_TRUE(slot.world.run_until([&] { return pending(finisher) && pending(2); }, 2'000'000));

  slot.cluster.hold(finisher, joining);
  std::optional<agree::Outcome> own;
  slot.cluster.agreement(finisher).change(Cluster::space, slot.slot, {agree::Name{'o'}}, slot.away, 1, put({1}), {}, 5000ms, slot.world.io.get_executor(),
                                          [&](agree::Outcome outcome) { own = std::move(outcome); });
  // Committed by the two that stay, and settled here at once.
  ASSERT_TRUE(slot.world.run_until([&] { return !pending(finisher); }, 2'000'000));
  ASSERT_FALSE(own);
  ASSERT_FALSE(slot.cluster.store(joining).state(slot.slot, slot.gone));
  slot.cluster.release(finisher, joining);
  ASSERT_TRUE(slot.world.run_until([&] { return own.has_value(); }, 2'000'000));
  EXPECT_TRUE(own->committed) << own->why;
  slot.world.run_until([] { return false; }, 200'000);
  ASSERT_FALSE(slot.cluster.store(joining).state(slot.slot, slot.gone)) << "the case is not the one meant";
  // The joining node's is the one other answer the read can have.
  slot.cluster.block(finisher, 2);
  const auto read =
      slot.write(finisher, slot.gone, [](std::span<const std::optional<agree::Bytes>> current) { return agree::Changed{{current[0]}, {}}; }, slot.away, 1);
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_EQ(read.values.size(), 1u);
  EXPECT_EQ(read.values[0], (agree::Bytes{7}));
  slot.world.run_until([] { return false; }, 200'000);
  const auto kept = slot.cluster.store(joining).state(slot.slot, slot.gone);
  ASSERT_TRUE(kept);
  EXPECT_EQ(kept->value, (agree::Bytes{7}));
}

// A move whose driver died once its promises were given: writers give way to it for the tuning's hold and no
// longer, and then go on.
TEST(GivingWay, AMoveWhoseDriverDiedIsPassedOnceItsHoldIsOver) {
  constexpr size_t mover = 1, writer = 0;
  constexpr uint64_t hold = 500;
  Returning slot(612);
  slot.cluster.recording = true;
  slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(), [](agree::Outcome) {});
  // Both that stay have promised it, it hears neither, and then it dies.
  for (const size_t other : {0, 2, 3}) slot.cluster.block(other, mover);
  const auto promised = [&](size_t by) {
    const auto record = slot.cluster.store(by).slot(slot.slot);
    return record && record->promised != agree::Ballot{};
  };
  ASSERT_TRUE(slot.world.run_until([&] { return promised(writer) && promised(2); }, 100'000));
  slot.cluster.crash(mover);
  const auto noted_by = slot.world.now_ms();

  std::optional<agree::Outcome> out;
  slot.cluster.agreement(writer).change(Cluster::space, slot.slot, {slot.gone}, slot.home, 0, put({7}), {}, 5000ms, slot.world.io.get_executor(),
                                        [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(slot.world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_GE(slot.world.now_ms() - noted_by + 40, hold) << "the writer did not give way";
  EXPECT_LT(slot.world.now_ms() - noted_by, hold + 200) << "the writer waited on a dead driver";
}

// A move that cannot reach its joining nodes is tried again and again: it takes no step, so it does not keep
// the writers out.
TEST(GivingWay, AMoveThatGetsNowhereDoesNotKeepWritersOut) {
  constexpr size_t mover = 1, writer = 0;
  World world(613);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  const auto home = cluster.ids({0, 1, 2}), away = cluster.ids({2, 3, 4});
  for (const size_t joining : {3, 4}) cluster.block(mover, joining);
  std::optional<agree::Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, 1, home, 0, away, 1, 8000ms, world.io.get_executor(), [&](agree::Outcome outcome) { moved = outcome; });
  size_t written = 0;
  uint64_t longest = 0;
  const auto end = world.now_ms() + 7000;
  while (world.now_ms() < end) {
    const auto begun = world.now_ms();
    std::optional<agree::Outcome> out;
    cluster.agreement(writer).change(Cluster::space, 1, {agree::Name{'n'}}, home, 0, put({1}), {}, 2000ms, world.io.get_executor(),
                                     [&](agree::Outcome outcome) { out = std::move(outcome); });
    ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
    ASSERT_TRUE(out->committed) << out->why;
    ++written;
    longest = std::max(longest, world.now_ms() - begun);
  }
  EXPECT_FALSE(moved);
  EXPECT_LT(longest, 800u) << "one hold and a few rounds";
  EXPECT_GT(written, 30u);
}

TEST(GivingWay, AHoldOfNothingHoldsNothingBack) {
  constexpr size_t mover = 1, writer = 0;
  Returning slot(615);
  slot.cluster.tuning_for = [](size_t) {
    agree::Agreement::Tuning tuning;
    tuning.move_hold = 0ms;
    return tuning;
  };
  for (size_t i = 0; i < slot.cluster.size(); ++i) {
    slot.cluster.crash(i);
    slot.cluster.restart(i);
  }
  slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(), [](agree::Outcome) {});
  for (const size_t other : {0, 2, 3}) slot.cluster.block(other, mover);
  slot.cluster.crash(mover);
  slot.world.run_until([&] { return slot.cluster.store(writer).slot(slot.slot) && slot.cluster.store(2).slot(slot.slot); }, 100'000);
  const auto begun = slot.world.now_ms();
  std::optional<agree::Outcome> out;
  slot.cluster.agreement(writer).change(Cluster::space, slot.slot, {slot.gone}, slot.home, 0, put({7}), {}, 5000ms, slot.world.io.get_executor(),
                                        [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(slot.world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_LT(slot.world.now_ms() - begun, 300u);
}

// A move that is over holds nobody, at a node that its settle never reached included: the first change made on
// the new set says so there.
TEST(GivingWay, AMoveThatIsOverHoldsNobody) {
  constexpr size_t mover = 1;
  for (const bool settle_lost : {false, true}) {
    SCOPED_TRACE(settle_lost ? "its settle lost to one node" : "settled everywhere");
    Returning slot(616);
    std::optional<agree::Outcome> moved;
    slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(),
                                           [&](agree::Outcome outcome) { moved = std::move(outcome); });
    const auto pending = [&](size_t i) {
      const auto record = slot.cluster.store(i).slot(slot.slot);
      return record && record->pending_from;
    };
    ASSERT_TRUE(slot.world.run_until([&] { return pending(2) && pending(3); }, 2'000'000));
    if (settle_lost) slot.cluster.block(mover, 2);
    ASSERT_TRUE(slot.world.run_until([&] { return moved && !pending(mover) && !pending(3); }, 2'000'000));
    ASSERT_TRUE(moved->committed) << moved->why;
    if (!settle_lost) {
      ASSERT_TRUE(slot.world.run_until([&] { return !pending(2); }, 2'000'000));
    }
    ASSERT_EQ(pending(2), settle_lost);
    slot.cluster.unblock_all();
    const auto quickly = [&](size_t by) {
      const auto begun = slot.world.now_ms();
      std::optional<agree::Outcome> out;
      slot.cluster.agreement(by).change(Cluster::space, slot.slot, {slot.gone}, slot.away, 1, put({7}), {}, 5000ms, slot.world.io.get_executor(),
                                        [&](agree::Outcome outcome) { out = std::move(outcome); });
      slot.world.run_until([&] { return out.has_value(); }, 2'000'000);
      EXPECT_TRUE(out && out->committed) << (out ? out->why : "not answered");
      EXPECT_LT(slot.world.now_ms() - begun, 200u);
    };
    quickly(mover);
    if (!settle_lost) continue;
    // The change's accept has come there too. Node 3 is out of reach, so node 2 must promise.
    ASSERT_TRUE(slot.world.run_until([&] { return !pending(2); }, 2'000'000));
    slot.cluster.block(mover, 3);
    quickly(mover);
    slot.cluster.unblock_all();
    slot.cluster.block(2, 3);
    quickly(2);
  }
}

// A name written in one round over and over gives way too.
TEST(GivingWay, AOneRoundChangeGivesWayToAMove) {
  constexpr size_t mover = 1, writer = 0;
  Returning slot(614);
  size_t written = 0;
  bool stop = false;
  std::function<void()> again = [&] {
    if (stop) return;
    slot.cluster.agreement(writer).change(Cluster::space, slot.slot, {slot.gone}, slot.home, 0, put({7}), {}, 2000ms, slot.world.io.get_executor(),
                                          [&](agree::Outcome outcome) {
                                            written += outcome.committed ? 1 : 0;
                                            if (outcome.serving) return;
                                            again();
                                          });
  };
  again();
  ASSERT_TRUE(slot.world.run_until([&] { return written > 5; }, 2'000'000));
  std::optional<agree::Outcome> moved;
  slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 5000ms, slot.world.io.get_executor(),
                                         [&](agree::Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(slot.world.run_until([&] { return moved.has_value(); }, 2'000'000));
  stop = true;
  EXPECT_TRUE(moved->committed) << moved->why;
  // Refused once for the writer's ballots, or twice with its accept in flight.
  EXPECT_LE(moved->attempts, 3u);
  slot.world.run_until([] { return false; }, 200'000);
}

// A move refused for its ballot has no promise that would stop a change made in one round: the acceptors that
// refused it hold such a change back themselves, for the tuning's hold and no longer.
TEST(GivingWay, AOneRoundChangeWaitsForAMoveThatWasOnlyRefused) {
  constexpr size_t mover = 1, writer = 0;
  constexpr uint64_t hold = 500;
  Returning slot(617);
  // The mover hears nothing of the writes, so its first ballot is below theirs.
  slot.cluster.block(writer, mover);
  for (uint8_t i = 1; i <= 3; ++i) {
    const auto written = slot.write(writer, slot.gone, put({i}), slot.home, 0);
    ASSERT_TRUE(written.committed) << written.why;
  }
  const auto promised = [&](size_t by) {
    const auto record = slot.cluster.store(by).slot(slot.slot);
    return record ? record->promised : agree::Ballot{};
  };
  const auto before = std::pair(promised(writer), promised(2));
  // Its prepare reaches both, it hears neither, and then it dies.
  slot.cluster.block(2, mover);
  const auto begun = slot.world.now_ms();
  slot.cluster.agreement(mover).transfer(Cluster::space, slot.slot, slot.home, 0, slot.away, 1, 2000ms, slot.world.io.get_executor(), [](agree::Outcome) {});
  const uint64_t longest_delay = NetworkFaults{}.max_delay_ms;
  slot.world.after(longest_delay + 5, [] {});
  ASSERT_TRUE(slot.world.run_until([&] { return slot.world.now_ms() >= begun + longest_delay + 5; }, 100'000));
  slot.cluster.crash(mover);
  ASSERT_EQ(std::pair(promised(writer), promised(2)), before) << "the case is not the one meant";

  std::optional<agree::Outcome> out;
  slot.cluster.agreement(writer).change(Cluster::space, slot.slot, {slot.gone}, slot.home, 0, put({7}), {}, 5000ms, slot.world.io.get_executor(),
                                        [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(slot.world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_GE(slot.world.now_ms() - begun, hold) << "the writer did not give way";
  EXPECT_LT(slot.world.now_ms() - begun, hold + 250) << "the writer waited on a dead driver";
}

// Large values and deltas under faults: lost, duplicated and delayed messages, and a crash
// and restart. Every append is a delta on a megabyte; a duplicated or replayed accept must
// never apply one twice, and every committed append is where its result says.
TEST(Simulation, LargeValuesAndDeltasStayConsistentUnderFaults) {
  for (uint64_t seed = 1; seed <= seeds(8); ++seed) {
    SCOPED_TRACE("seed " + std::to_string(seed));
    World world(seed);
    Cluster cluster(world, 3, NetworkFaults{20, 20, 20});
    const auto change_at = [&](size_t at, agree::Change change) {
      std::optional<agree::Outcome> out;
      cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                   world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
      world.run_until([&] { return out.has_value(); }, 5'000'000);
      return out.value_or(agree::Outcome{});
    };
    const agree::Bytes megabyte(1024 * 1024, '.');
    bool based = false;
    for (int tries = 0; tries < 5 && !based; ++tries) based = change_at(0, put(megabyte)).committed;
    ASSERT_TRUE(based);
    std::vector<std::pair<uint64_t, uint8_t>> committed;
    for (uint8_t i = 0; i < 24; ++i) {
      if (i == 12) {
        cluster.crash(1);
        cluster.restart(1);
      }
      const uint8_t byte = static_cast<uint8_t>('A' + i);
      const auto outcome = change_at(i % 3, append_with_delta(byte));
      if (outcome.committed) committed.emplace_back(decode(outcome.result), byte);
    }
    cluster.faults() = NetworkFaults{};
    const auto read = change_at(0, [](std::span<const std::optional<agree::Bytes>> current) { return agree::Changed{{current[0]}, {}, {}, true}; });
    ASSERT_TRUE(read.committed) << read.why;
    ASSERT_TRUE(read.values[0]);
    const auto& value = *read.values[0];
    ASSERT_GE(value.size(), megabyte.size());
    EXPECT_TRUE(std::equal(megabyte.begin(), megabyte.end(), value.begin()));
    // Each append once at most, in the place its result names.
    std::set<uint8_t> seen;
    for (size_t at = megabyte.size(); at < value.size(); ++at) EXPECT_TRUE(seen.insert(value[at]).second) << "applied twice: " << value[at];
    for (const auto& [length, byte] : committed) {
      ASSERT_LE(length, value.size());
      EXPECT_EQ(value[length - 1], byte);
    }
    EXPECT_FALSE(committed.empty());
  }
}

// The fast path through the runtime: a node's second change of the same names commits in
// one round; another node's change in between sends its next one the full way, still
// committed, and the counter counts every increment once.
TEST(Simulation, TheFastPathIsTakenUncontendedAndLeftWhenContended) {
  World world(5);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto increment_at = [&](size_t at) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 2000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    return out.value_or(agree::Outcome{});
  };
  const auto first = increment_at(0);
  ASSERT_TRUE(first.committed) << first.why;
  EXPECT_FALSE(first.fast);
  const auto second = increment_at(0);
  ASSERT_TRUE(second.committed) << second.why;
  EXPECT_TRUE(second.fast);
  EXPECT_EQ(decode(second.result), 2u);
  ASSERT_TRUE(increment_at(1).committed);
  const auto contended = increment_at(0);
  ASSERT_TRUE(contended.committed) << contended.why;
  EXPECT_FALSE(contended.fast);
  EXPECT_EQ(decode(contended.result), 4u);
  const auto after = increment_at(0);
  EXPECT_TRUE(after.fast);
  EXPECT_EQ(decode(after.result), 5u);
}

// A replica that could not take one commit is not left behind by the fast path: the others decide without it, and once it
// votes again, refusing a base it never had, the change after that reaches it, whether its refusal comes before the
// commit or after. While it takes no votes it costs the others nothing: they stay on the fast path. Of two,
// the first decides alone; of three, any two do.
TEST(Simulation, AReplicaThatMissedACommitIsReachedAgainByLaterChanges) {
  for (uint64_t seed = 1; seed <= 40; ++seed) {
    SCOPED_TRACE(seed);
    World world(seed);
    const size_t size = 2 + seed % 2;
    const size_t last = size - 1;
    Cluster cluster(world, size, NetworkFaults{});
    const auto increment_once = [&] {
      std::optional<agree::Outcome> out;
      cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 2000ms,
                                  world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
      world.run_until([&] { return out.has_value(); }, 2'000'000);
      // Every answer still crossing is in before the next change. Bounded in the world's time: while a member of a pair takes
      // no votes, what it is owed is tried again for ever.
      world.run_until([&, until = world.now_ms() + 60'000] { return world.now_ms() >= until; }, 1'000'000);
      return out.value_or(agree::Outcome{});
    };
    const auto held = [&](size_t at) -> std::optional<uint64_t> {
      const auto state = cluster.store(at).state(counter_slot, agree::Name{'c'});
      return state && state->value ? std::optional(decode(*state->value)) : std::nullopt;
    };
    ASSERT_TRUE(increment_once().committed);
    ASSERT_EQ(held(last), std::optional<uint64_t>(1));

    cluster.store(last).set_ready(false);
    for (int i = 0; i < 3; ++i) {
      const auto without = increment_once();
      ASSERT_TRUE(without.committed) << without.why;
      EXPECT_TRUE(without.fast) << "a replica that takes no votes cost a round";
    }
    ASSERT_EQ(held(0), std::optional<uint64_t>(4));
    ASSERT_EQ(held(last), std::optional<uint64_t>(1)) << "it took a change while it could not vote";

    cluster.store(last).set_ready(true);
    // The first finds it behind; the second goes the full way and reaches it; the third is one round again, and there too.
    const auto found = increment_once();
    ASSERT_TRUE(found.committed) << found.why;
    const auto reached = increment_once();
    ASSERT_TRUE(reached.committed) << reached.why;
    EXPECT_FALSE(reached.fast);
    EXPECT_EQ(held(0), std::optional<uint64_t>(6));
    EXPECT_EQ(held(last), std::optional<uint64_t>(6)) << "left behind while it votes and answers";
    const auto after = increment_once();
    ASSERT_TRUE(after.committed) << after.why;
    EXPECT_TRUE(after.fast);
    EXPECT_EQ(held(last), std::optional<uint64_t>(7));
  }
}

// The fast path's memory is bounded by the tuning (0.13.0, the audit) and forgets its oldest entry
// first: past the bound, one name list goes the full way, not every one (it was cleared whole).
TEST(Simulation, TheFastPathForgetsItsOldestEntryFirst) {
  World world(5);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.tuning_for = [](size_t) {
    agree::Agreement::Tuning tuning;
    tuning.fast_path_entries = 2;
    return tuning;
  };
  cluster.crash(0);
  cluster.restart(0);
  const auto increment_of = [&](uint8_t name) {
    std::optional<agree::Outcome> out;
    cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{name}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 2000ms,
                                world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    return out.value_or(agree::Outcome{});
  };
  for (const uint8_t name : {'a', 'b', 'c'}) ASSERT_TRUE(increment_of(name).committed);
  // 'a' was the oldest, forgotten for 'c'; 'b' and 'c' are remembered.
  const auto b = increment_of('b');
  ASSERT_TRUE(b.committed) << b.why;
  EXPECT_TRUE(b.fast);
  const auto a = increment_of('a');
  ASSERT_TRUE(a.committed) << a.why;
  EXPECT_FALSE(a.fast);
}

// No fast path at all when the tuning remembers nothing.
TEST(Simulation, NoFastPathWithNoEntries) {
  World world(5);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.tuning_for = [](size_t) {
    agree::Agreement::Tuning tuning;
    tuning.fast_path_entries = 0;
    return tuning;
  };
  cluster.crash(0);
  cluster.restart(0);
  for (int i = 0; i < 3; ++i) {
    std::optional<agree::Outcome> out;
    cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, increment(), {}, 2000ms,
                                world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    ASSERT_TRUE(out && out->committed);
    EXPECT_FALSE(out->fast);
  }
}

// A tuning the runtime cannot use is refused when the Agreement is built.
TEST(Simulation, AnUnusableTuningIsRefused) {
  World world(5);
  const auto self = identity::NodeId{};
  const contract::SteadyTimeSource time;
  const auto build = [&](agree::Agreement::Tuning tuning) {
    agree::Agreement(
        world.io.get_executor(), self, identity::NodeId{}, agree::Agreement::Table{4, agree::ReplicaSet::of({self}, 0)},
        [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
           std::function<void(std::optional<net::Bytes>, std::string)>) { return contract::Cancel([] {}); },
        [](const identity::NodeId&, const std::string&) { return true; }, &time, {}, {}, {}, tuning);
  };
  EXPECT_NO_THROW(build({}));
  const std::vector<std::function<void(agree::Agreement::Tuning&)>> bad{[](auto& t) { t.first_round = std::chrono::milliseconds(0); },
                                                                        [](auto& t) { t.round_doublings = 31; },
                                                                        [](auto& t) { t.retry_jitter = std::chrono::milliseconds(-1); },
                                                                        [](auto& t) { t.notice_wait = std::chrono::milliseconds(-1); },
                                                                        [](auto& t) { t.page_wait = std::chrono::milliseconds(0); },
                                                                        [](auto& t) { t.found_window = 0; },
                                                                        [](auto& t) { t.catch_up_batch = 0; }};
  for (size_t i = 0; i < bad.size(); ++i) {
    agree::Agreement::Tuning tuning;
    bad[i](tuning);
    EXPECT_THROW(build(tuning), std::invalid_argument) << i;
  }
}

// Liveness with one acceptor silent (the maintainer, 2026-11-17: "watch that commit fail"). Node 0
// commits while node 2 hears nothing from it, reserving its next ballot at acceptors 0 and 1
// (the fast path), and falls silent. Node 2's first prepare is promised by its own acceptor,
// which missed the reservation, refused by acceptor 1 for it, and never answered by 0: neither
// a majority promising nor a majority refusing. Nodes 1 and 2 are a live majority, and a retry
// above the reservation commits. The change must not wait for the silent node until its own
// deadline.
TEST(Simulation, AChangeRefusedByOneAcceptorAndUnansweredByAnotherRetriesWithinItsDeadline) {
  World world(3);
  NetworkFaults quiet;
  quiet.max_delay_ms = 1;
  Cluster cluster(world, 3, quiet);
  const auto change_at = [&](size_t at, agree::Change change) {
    std::optional<agree::Outcome> out;
    cluster.agreement(at).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    return out.value_or(agree::Outcome{});
  };
  cluster.block(0, 2);
  const auto written = change_at(0, put(agree::Bytes{'b', 'a', 's', 'e'}));
  ASSERT_TRUE(written.committed) << written.why;
  world.run_until([] { return false; }, 200'000);
  ASSERT_FALSE(cluster.store(2).state(counter_slot, agree::Name{'m'}));
  cluster.unblock_all();
  cluster.crash(0);
  const auto begun = world.now_ms();
  const auto changed = change_at(2, append('!'));
  EXPECT_TRUE(changed.committed) << changed.why;
  // Well inside the deadline: a few rounds, not the five seconds.
  EXPECT_LT(world.now_ms() - begun, 1000u) << changed.attempts << " attempts: " << changed.why;
}

// The same for a fetch: the base is on nodes 0, 1 and 2, node 4 cannot reach 0, and node 1, the
// first holder node 4 fetches the base from, dies the moment it promises. Node 2 holds the same
// base: the fetch moves to it after a round rather than waiting on 1 until the deadline.
TEST(Simulation, AFetchWhoseHolderFallsSilentMovesToTheNextHolderWithinItsDeadline) {
  World world(3);
  NetworkFaults quiet;
  quiet.max_delay_ms = 1;
  Cluster cluster(world, 5, quiet);
  std::optional<agree::Outcome> written;
  cluster.block(0, 3);
  cluster.block(0, 4);
  cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'b', 'a', 's', 'e'}),
                              {}, 5000ms, world.io.get_executor(), [&](agree::Outcome outcome) { written = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return written.has_value(); }, 2'000'000));
  ASSERT_TRUE(written->committed) << written->why;
  world.run_until([] { return false; }, 200'000);
  cluster.unblock_all();
  ASSERT_FALSE(cluster.store(4).state(counter_slot, agree::Name{'m'}));

  cluster.block(4, 0);
  std::optional<agree::Outcome> changed;
  const auto begun = world.now_ms();
  const auto before = cluster.store(1).changes();
  cluster.agreement(4).change(Cluster::space, counter_slot, {agree::Name{'m'}}, cluster.ids(), Cluster::genesis_version, append('!'), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { changed = std::move(outcome); });
  // Node 1 keeps its promise, and dies with the answer on its way.
  ASSERT_TRUE(world.run_until([&] { return changed.has_value() || cluster.store(1).changes() != before; }, 2'000'000));
  ASSERT_FALSE(changed.has_value()) << changed->why;
  cluster.crash(1);
  ASSERT_TRUE(world.run_until([&] { return changed.has_value(); }, 2'000'000));
  EXPECT_TRUE(changed->committed) << changed->why;
  EXPECT_LT(world.now_ms() - begun, 2000u) << changed->attempts << " attempts: " << changed->why;
  const auto held = cluster.store(2).state(counter_slot, agree::Name{'m'});
  ASSERT_TRUE(held && held->value);
  EXPECT_EQ(std::string(held->value->begin(), held->value->end()), "base!");
}

// A change is applied once (the review of 2026-11-17, finding 1). The counter cannot show a
// change applied twice while changes that did not commit may account for it, so here every
// change appends a byte of its own: under the same faults as the counter's runs, no byte is in
// the register twice.
TEST(Simulation, NoChangeIsAppliedTwiceUnderFaults) {
  size_t twice = 0;
  // How the changes ended, over every seed: what a hosted system meets under these faults.
  size_t committed = 0, unknown = 0, ambiguous = 0, failed = 0;
  uint64_t first_seed = 0;
  for (uint64_t seed = 1; seed <= seeds(150); ++seed) {
    World world(seed);
    NetworkFaults faults;
    faults.drop_one_in = 8;
    faults.duplicate_one_in = 10;
    faults.max_delay_ms = 30;
    Cluster cluster(world, 5, faults);
    const agree::Name name{'l'};
    size_t answered = 0, invoked = 0;
    for (uint8_t n = 0; n < 40; ++n)
      world.after(world.random.below(2000), [&, n] {
        size_t at = world.random.below(cluster.size());
        for (size_t tries = 0; tries < cluster.size() && !cluster.up(at); ++tries) at = (at + 1) % cluster.size();
        if (!cluster.up(at)) return;
        ++invoked;
        cluster.agreement(at).change(Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version, append(static_cast<uint8_t>('0' + n)), {},
                                     3000ms, world.io.get_executor(), [&](agree::Outcome outcome) {
                                       ++answered;
                                       ++(outcome.committed ? committed : outcome.unknown ? unknown : failed);
                                       if (outcome.unknown && outcome.why.find("earlier accept") != std::string::npos) ++ambiguous;
                                     });
      });
    for (int f = 0; f < 12; ++f)
      world.after(world.random.below(2000), [&] {
        const auto a = world.random.below(cluster.size());
        const auto b = world.random.below(cluster.size());
        switch (world.random.below(4)) {
          case 0:
            if (a != b) cluster.block(a, b);
            break;
          case 1:
            cluster.unblock_all();
            break;
          case 2:
            if (cluster.up(a)) cluster.crash(a);
            break;
          default:
            if (!cluster.up(a)) cluster.restart(a);
            break;
        }
      });
    world.after(2500, [&] {
      cluster.unblock_all();
      cluster.faults() = NetworkFaults{};
      for (size_t i = 0; i < cluster.size(); ++i)
        if (!cluster.up(i)) cluster.restart(i);
    });
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= 1'002'500 && answered == invoked; }, 2'000'000)) << "seed " << seed;
    std::optional<agree::Outcome> read;
    cluster.agreement(0).read(Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                              [&](agree::Outcome outcome) { read = std::move(outcome); });
    world.run_until([&] { return read.has_value(); }, 2'000'000);
    ASSERT_TRUE(read && read->committed) << "seed " << seed;
    const auto value = read->values[0].value_or(agree::Bytes{});
    std::set<uint8_t> seen;
    bool again = false;
    for (const auto byte : value) again = !seen.insert(byte).second || again;
    if (again) {
      if (++twice == 1) {
        first_seed = seed;
        std::printf("[ twice    ] seed %llu: %s\n", static_cast<unsigned long long>(seed), std::string(value.begin(), value.end()).c_str());
      }
    }
  }
  std::printf("[ outcomes ] committed %zu, unknown %zu (%zu of them a retry that could not tell), failed and not taken %zu\n", committed, unknown, ambiguous,
              failed);
  EXPECT_EQ(twice, 0u) << "seeds with a change applied twice, the first seed " << first_seed;
  EXPECT_GT(committed, 0u);
}

// Deleting a name through the runtime (the review of 2026-11-17, finding 3): with every replica
// up and the network clean, forget() commits the tombstone, sees every replica hold it, and
// purges it everywhere.
TEST(Simulation, AForgottenNameIsPurgedAtEveryReplica) {
  World world(41);
  Cluster cluster(world, 3, NetworkFaults{});
  const agree::Name name{'d'};
  std::optional<agree::Outcome> written;
  cluster.agreement(0).change(Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { written = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return written.has_value(); }, 2'000'000));
  ASSERT_TRUE(written->committed) << written->why;
  world.run_until([] { return false; }, 200'000);
  std::optional<agree::Outcome> forgotten;
  cluster.agreement(1).forget(Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version, 5000ms, world.io.get_executor(),
                              [&](agree::Outcome outcome) { forgotten = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return forgotten.has_value(); }, 2'000'000));
  ASSERT_TRUE(forgotten->committed) << forgotten->why;
  EXPECT_TRUE(forgotten->forgotten) << forgotten->why;
  for (size_t at = 0; at < cluster.size(); ++at) EXPECT_FALSE(cluster.store(at).state(counter_slot, name)) << "node " << at << " still holds the name";
}

// Finding 6: a node that lost its state and caught up keeps a forgotten name forgotten. The name
// is purged everywhere, node 2 is wiped and catches up on another name, and a stale accept for
// the forgotten one, below the floor every replica held, reaches it. It is refused, and a read
// that node 2's own acceptor answers first still finds nothing.
TEST(Simulation, ANodeCaughtUpAfterLosingItsStateRefusesAStaleAcceptForAForgottenName) {
  World world(43);
  Cluster cluster(world, 3, NetworkFaults{});
  const agree::Name gone{'d'};
  const auto told = [&](auto start) {
    std::optional<agree::Outcome> out;
    start([&](agree::Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 2'000'000);
    world.run_until([] { return false; }, 200'000);
    return out.value_or(agree::Outcome{});
  };
  ASSERT_TRUE(told([&](auto done) {
                cluster.agreement(0).change(Cluster::space, counter_slot, {gone}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                                            world.io.get_executor(), done);
              }).committed);
  const auto forgotten = told([&](auto done) {
    cluster.agreement(0).forget(Cluster::space, counter_slot, {gone}, cluster.ids(), Cluster::genesis_version, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(forgotten.forgotten) << forgotten.why;
  cluster.crash(2);
  cluster.restart(2, true, false);
  const auto caught = told([&](auto done) {
    cluster.agreement(2).catch_up(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, 5000ms, world.io.get_executor(),
                                  done);
  });
  ASSERT_TRUE(caught.committed) << caught.why;
  cluster.store(2).set_ready(true);
  // The stale accept: the value before the tombstone, at the lowest ballot, from node 0.
  agree::Accept stale;
  stale.set = cluster.genesis();
  stale.slot = counter_slot;
  stale.ballot = agree::Ballot{1, cluster.id(0), {}};
  stale.names = {gone};
  stale.values = {agree::Bytes{'x'}};
  stale.changed_at = {stale.ballot};
  std::optional<net::Bytes> answer;
  cluster.call(0, 2, net::message::agree_accept,
               agree::encode(agree::AcceptMessage{Cluster::space, stale, agree::table_fingerprint(Cluster::slots, cluster.genesis())}), 500ms,
               [&](std::optional<net::Bytes> reply, std::string) { answer = reply.value_or(net::Bytes{}); });
  ASSERT_TRUE(world.run_until([&] { return answer.has_value(); }, 2'000'000));
  ASSERT_FALSE(answer->empty());
  EXPECT_TRUE(agree::decode_accept_answer(*answer).refused) << "the stale accept was taken";
  const auto read = told([&](auto done) {
    cluster.agreement(2).read(Cluster::space, counter_slot, {gone}, cluster.ids(), Cluster::genesis_version, {}, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_FALSE(read.values[0]) << "the forgotten value came back";
}

// The stop order's row 9: a catch-up whose install was under way at the agreement's stop writes nothing to the store
// after it, so no store, nor a roster store's first-keep hook into the node, is reached once stop() has returned.
TEST(Simulation, ACatchUpStoppedInsideItsInstallKeepsNothingAfterTheStop) {
  World world(44);
  Cluster cluster(world, 3, NetworkFaults{});
  std::optional<agree::Outcome> wrote;
  cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { wrote = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return wrote.has_value(); }, 2'000'000));
  ASSERT_TRUE(wrote->committed) << wrote->why;
  world.run_until([] { return false; }, 200'000);
  cluster.crash(2);
  cluster.restart(2, true, false);
  // Node 2 is catching up, so it is asked nothing: the install's load is the only load its store sees.
  std::vector<std::function<void()>> held;
  cluster.store(2).slow_load = [&](std::function<void()> give) { held.push_back(std::move(give)); };
  const auto keeps = cluster.store(2).keeps();
  std::optional<agree::Outcome> caught;
  cluster.agreement(2).catch_up(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, 5000ms, world.io.get_executor(),
                                [&](agree::Outcome outcome) { caught = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return !held.empty(); }, 2'000'000)) << "the install never loaded";
  ASSERT_EQ(held.size(), 1u);
  ASSERT_FALSE(caught) << "told before its install";
  cluster.agreement(2).stop();
  auto give = std::move(held.front());
  held.clear();
  give();
  world.run_until([&] { return caught.has_value(); }, 2'000'000);
  world.run_until([] { return false; }, 200'000);
  EXPECT_EQ(cluster.store(2).keeps(), keeps) << "the store was written after the agreement's stop";
  ASSERT_TRUE(caught) << "the catch-up was never told";
  EXPECT_FALSE(caught->committed) << "an install after the stop was told as made";
}

// The stop order's row 10: node `at` stopped from inside its own send port, where a stop only marks the agreement ending.
// It stays up, asked by the others, its store ready, so whatever it is asked next meets nothing but `ending`.
void end_inside_a_send(World& world, Cluster& cluster, size_t at, const std::vector<identity::NodeId>& members, uint64_t version) {
  bool stopped = false;
  cluster.sending = [&](size_t i) {
    if (i != at || stopped) return;
    stopped = true;
    cluster.agreement(at).stop();
  };
  std::optional<agree::Outcome> read;
  cluster.agreement(at).read(Cluster::space, counter_slot, {agree::Name{'c'}}, members, version, {}, 5000ms, world.io.get_executor(),
                             [&](agree::Outcome outcome) { read = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000)) << "the read was never told";
  cluster.sending = nullptr;
  ASSERT_TRUE(stopped) << "the node sent nothing";
  world.run_until([] { return false; }, 200'000);
  ASSERT_TRUE(cluster.store(at).ready());
}

// Why node `to` refused node `from`'s request, through the world: the refusal's reason, empty if it answered.
std::string refused_why(World& world, Cluster& cluster, size_t from, size_t to, net::MessageType type, net::Bytes payload) {
  bool told = false;
  std::optional<net::Bytes> reply;
  std::string why;
  cluster.call(from, to, type, std::move(payload), 5000ms, [&](std::optional<net::Bytes> got, std::string said) {
    told = true;
    reply = std::move(got);
    why = std::move(said);
  });
  world.run_until([&] { return told; }, 2'000'000);
  EXPECT_TRUE(told) << "never answered";
  return reply ? std::string() : why;
}

// Row 10, a round served: a node ending refuses a round for its own stop, ahead of the sender's capability, and asks
// its store nothing, whether it is ready included.
TEST(Simulation, ANodeEndingAsksItsStoreNothingForARound) {
  World world(45);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  const auto asked = cluster.store(2).ready_asks;
  cluster.recording = true;
  std::optional<agree::Outcome> wrote;
  cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { wrote = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return wrote.has_value(); }, 2'000'000));
  world.run_until([] { return false; }, 200'000);
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "the store was asked whether it is ready after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
  size_t refused = 0;
  for (const auto& each : cluster.crossed) {
    if (each.to != 2 || each.type != net::message::agree_prepare) continue;
    ++refused;
    EXPECT_EQ(each.refused, "this node is stopping") << "node 2 answered a round, or refused it for another reason";
  }
  EXPECT_GT(refused, 0u) << "node 2 was never asked";
}

// Row 10, a node's own round (send_held's guard): node 2, stopped inside its first send to a peer, asks its own acceptor
// nothing after, though its own prepare comes last (the set is in id order) and its own acceptor is served without the
// world, and so without the capability check.
TEST(Simulation, ANodeEndingInItsOwnRoundAsksItsOwnAcceptorNothing) {
  World world(56);
  Cluster cluster(world, 3, NetworkFaults{});
  bool stopped = false;
  size_t loads = 0, asked = 0;
  cluster.sending = [&](size_t i) {
    if (i != 2 || stopped) return;
    stopped = true;
    loads = cluster.store(2).loads;
    asked = cluster.store(2).ready_asks;
    cluster.agreement(2).stop();
  };
  std::optional<agree::Outcome> wrote;
  cluster.agreement(2).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { wrote = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return wrote.has_value(); }, 2'000'000)) << "the change was never told";
  cluster.sending = nullptr;
  world.run_until([] { return false; }, 200'000);
  ASSERT_TRUE(stopped) << "node 2 sent nothing";
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "node 2's own acceptor was asked after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "node 2's store loaded after the stop";
}

// Row 10, a round served (its keep guard): a node stopped while its store loads for a round writes nothing after the
// stop, though the load then answers: a stray read loses nothing, a stray write does.
TEST(Simulation, ARoundStoppedInsideItsLoadKeepsNothingAfterTheStop) {
  World world(46);
  Cluster cluster(world, 3, NetworkFaults{});
  bool stopped = false;
  size_t loads = 0, keeps = 0;
  cluster.store(2).slow_load = [&](std::function<void()> give) {
    if (!stopped) {
      stopped = true;
      loads = cluster.store(2).loads;
      keeps = cluster.store(2).keeps();
      cluster.agreement(2).stop();
    }
    give();
  };
  std::optional<agree::Outcome> wrote;
  cluster.agreement(0).change(Cluster::space, counter_slot, {agree::Name{'c'}}, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'x'}), {}, 5000ms,
                              world.io.get_executor(), [&](agree::Outcome outcome) { wrote = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return wrote.has_value(); }, 2'000'000));
  world.run_until([] { return false; }, 200'000);
  ASSERT_TRUE(stopped) << "node 2's store never loaded";
  EXPECT_EQ(cluster.store(2).keeps(), keeps) << "the store was written after the agreement's stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded again after the stop";
}

// Row 10, a page of names served: refused for the node's own stop, ahead of the sender's capability, the store asked nothing.
TEST(Simulation, ANodeEndingAsksItsStoreNothingForANamesPage) {
  World world(47);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  const auto asked = cluster.store(2).ready_asks;
  EXPECT_EQ(refused_why(world, cluster, 0, 2, net::message::agree_names,
                        agree::encode(agree::NamesMessage{Cluster::space, counter_slot, cluster.agreement(0).fingerprint(), std::nullopt, 10})),
            "this node is stopping")
      << "node 2 gave a page, or refused it for another reason";
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "the store was asked whether it is ready after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
}

// Row 10, a page under a prefix served: refused for the node's own stop, ahead of the sender's capability, the store asked
// nothing.
TEST(Simulation, ANodeEndingAsksItsStoreNothingForAPrefixPage) {
  World world(48);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  const auto asked = cluster.store(2).ready_asks;
  agree::PrefixMessage request;
  request.space = Cluster::space;
  request.table = cluster.agreement(0).fingerprint();
  request.set = cluster.genesis();
  request.slot = counter_slot;
  request.prefix = agree::Bytes{'c'};
  request.limit = 10;
  EXPECT_EQ(refused_why(world, cluster, 0, 2, net::message::agree_prefix, agree::encode(request)), "this node is stopping")
      << "node 2 gave a page, or refused it for another reason";
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "the store was asked whether it is ready after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
}

// Row 10, a fetch served: refused for the node's own stop, ahead of the sender's capability, the store asked nothing.
TEST(Simulation, ANodeEndingAsksItsStoreNothingForAFetch) {
  World world(49);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  const auto asked = cluster.store(2).ready_asks;
  agree::FetchMessage request;
  request.space = Cluster::space;
  request.set = cluster.genesis();
  request.slot = counter_slot;
  request.name = agree::Name{'c'};
  request.ballot = agree::Ballot{1, cluster.id(0), cluster.id(0)};
  request.table = cluster.agreement(0).fingerprint();
  EXPECT_EQ(refused_why(world, cluster, 0, 2, net::message::agree_fetch, agree::encode(request)), "this node is stopping")
      << "node 2 answered a fetch, or refused it for another reason";
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "the store was asked whether it is ready after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
}

// Row 10, recorded(): a node ending answers none, its store asked nothing.
TEST(Simulation, ANodeEndingRecordsNothingAndAsksItsStoreNothing) {
  World world(50);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  bool told = false;
  std::optional<agree::SlotState> record;
  cluster.agreement(2).recorded(Cluster::space, counter_slot, world.io.get_executor(), [&](std::optional<agree::SlotState> got) {
    told = true;
    record = std::move(got);
  });
  world.run_until([&] { return told; }, 2'000'000);
  ASSERT_TRUE(told);
  EXPECT_FALSE(record) << "a node ending answered its record";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
}

// Row 10, txn_sweep() (its ready guard): a node ending sweeps nothing, says it is stopping, and asks its store nothing.
TEST(Simulation, ANodeEndingSweepsNothingAndAsksItsStoreNothing) {
  World world(51);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 2, cluster.ids(), Cluster::genesis_version));
  const auto loads = cluster.store(2).loads;
  const auto asked = cluster.store(2).ready_asks;
  std::optional<agree::Agreement::Swept> swept;
  cluster.agreement(2).txn_sweep(Cluster::space, {}, 0, 5000ms, world.io.get_executor(), [&](agree::Agreement::Swept out) { swept = std::move(out); });
  world.run_until([&] { return swept.has_value(); }, 2'000'000);
  ASSERT_TRUE(swept);
  EXPECT_FALSE(swept->whole);
  EXPECT_NE(swept->why.find("stopping"), std::string::npos) << swept->why;
  EXPECT_EQ(cluster.store(2).ready_asks, asked) << "the store was asked whether it is ready after the stop";
  EXPECT_EQ(cluster.store(2).loads, loads) << "the store loaded after the stop";
}

// Row 10, seed(): a node ending loads nothing to send, and says it is stopping.
TEST_F(SeedSending, ANodeEndingLoadsNothingToSeed) {
  ASSERT_NO_FATAL_FAILURE(end_inside_a_send(world, cluster, 0, members, 0));
  const auto loads = cluster.store(0).loads;
  const auto seeded = seed(0, 3, 0);
  EXPECT_FALSE(seeded.complete);
  EXPECT_NE(seeded.why.find("stopping"), std::string::npos) << seeded.why;
  EXPECT_EQ(cluster.store(0).loads, loads) << "the store loaded after the stop";
}

// Finding 7 (2026-11-17): a change of several names can be half taken, since each name's base
// is chosen on its own (proven at the core: one name adopted half of an accept that another
// passed over). Until plan item 7's atomic commit, the runtime takes one name per change, so no
// accept of several names is ever made to be half taken (Mimir's ask: refused, not documented).
// A read may name several: its accept changes nothing, half taken or whole.
TEST(Agreement, AChangeOfSeveralNamesIsNeverHalfTaken) {
  World world(47);
  Cluster cluster(world, 3, NetworkFaults{});
  const std::vector<agree::Name> both{agree::Name{'x'}, agree::Name{'y'}};
  const auto ignore = [](agree::Outcome) {};
  EXPECT_THROW(cluster.agreement(0).change(Cluster::space, counter_slot, both, cluster.ids(), Cluster::genesis_version, put(agree::Bytes{'v'}), {}, 1000ms,
                                           world.io.get_executor(), ignore),
               std::invalid_argument);
  EXPECT_THROW(cluster.agreement(0).change_deltas(
                   Cluster::space, counter_slot, both, cluster.ids(), Cluster::genesis_version,
                   [](std::span<const agree::Base> bases) { return agree::Deltas{std::vector<std::optional<agree::Bytes>>(bases.size()), {}}; }, 1000ms,
                   world.io.get_executor(), ignore),
               std::invalid_argument);
  EXPECT_THROW(
      cluster.agreement(0).forget(Cluster::space, counter_slot, both, cluster.ids(), Cluster::genesis_version, 1000ms, world.io.get_executor(), ignore),
      std::invalid_argument);
  std::optional<agree::Outcome> read;
  cluster.agreement(0).read(Cluster::space, counter_slot, both, cluster.ids(), Cluster::genesis_version, {}, 1000ms, world.io.get_executor(),
                            [&](agree::Outcome outcome) { read = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000));
  EXPECT_TRUE(read->committed) << read->why;
  EXPECT_EQ(read->values.size(), 2u);
}

// A store that holds its load's completion and never answers: a store still busy as its owner
// goes (Mimir's, at a SIGTERM).
class HoldingStore final : public agree::AcceptorStore {
 public:
  void load(agree::Slot, std::span<const agree::Name>, bool, bool, std::function<void(agree::Held)> done) override { held.push_back(std::move(done)); }
  void keep(agree::Slot, const agree::Held&, std::function<void(Kept)> done) override { done(Kept{true, {}}); }
  bool ready() const override { return true; }
  std::vector<std::function<void(agree::Held)>> held;
};

// An Agreement that goes while one request waits on its store and another is queued behind it
// lets go of everything: the space, its store, and each change, which still ends, at once and as
// stopped, its deadline's wait brought forward by the end (0.16.0), never as its deadline passing
// (Mimir's LeakSanitizer report on 0.9.2: the core, a space's queue and the store's completion
// held one another).
TEST(Agreement, OneThatGoesWithRequestsWaitingOnItsStoreLetsGoOfThem) {
  World world(1);
  Time time(world);
  identity::NodeId self;
  self.bytes[15] = 1;
  auto store = std::make_shared<HoldingStore>();
  const std::weak_ptr<HoldingStore> store_alive = store;
  const auto genesis = agree::ReplicaSet::of({self}, 0);
  auto agreement = std::make_unique<agree::Agreement>(
      world.io.get_executor(), self, identity::NodeId{}, agree::Agreement::Table{4, genesis},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, std::string)> done) {
        done(std::nullopt, "no network");
        return contract::Cancel([] {});
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time,
      [&world](std::chrono::milliseconds after, std::function<void()> task) { return world.schedule_cancel(after, std::move(task)); });
  agreement->serve("held", "held", store);

  std::vector<std::optional<agree::Outcome>> outcomes(2);
  std::vector<std::weak_ptr<int>> changes;
  for (size_t i = 0; i < outcomes.size(); ++i) {
    auto token = std::make_shared<int>(0);
    changes.push_back(token);
    agreement->change("held", counter_slot, {agree::Name{static_cast<uint8_t>('a' + i)}}, {self}, 0, increment(), {}, 1000ms, world.io.get_executor(),
                      [&outcomes, i, token](agree::Outcome outcome) { outcomes[i] = std::move(outcome); });
  }
  ASSERT_TRUE(world.run_until([&] { return store->held.size() == 1; }, 10'000));

  const auto ended = agreement->brought_forward();
  agreement.reset();
  ASSERT_TRUE(world.run_until([&] { return outcomes[0] && outcomes[1]; }, 2'000'000));
  EXPECT_FALSE(outcomes[0]->committed);
  EXPECT_FALSE(outcomes[1]->committed);
  for (const auto& outcome : outcomes) {
    EXPECT_NE(outcome->why.find("stopping"), std::string::npos) << outcome->why;
    EXPECT_EQ(outcome->why.find("deadline"), std::string::npos) << outcome->why;
  }
  // The world goes idle, and the end brought forward only the few waits its calls had booked (0.16.0):
  // nothing books again and again on what is left.
  uint64_t steps = 0;
  while (steps < 100'000 && world.step()) ++steps;
  EXPECT_LT(steps, 100'000u) << "the world never went idle";
  EXPECT_LE(ended().after_end, test::sim::Cluster::max_after_end);
  // The store still holds its completion; only the test's own reference keeps it.
  store.reset();
  EXPECT_TRUE(store_alive.expired()) << "the store is held past its Agreement";
  for (size_t i = 0; i < changes.size(); ++i) EXPECT_TRUE(changes[i].expired()) << "change " << i << " is held past its Agreement";
}

// A store that votes only while `open` says so, the rest its inner store's.
class ShutStore final : public agree::AcceptorStore {
 public:
  ShutStore(std::shared_ptr<agree::AcceptorStore> inner, std::shared_ptr<std::atomic<bool>> open) : _inner(std::move(inner)), _open(std::move(open)) {}
  void load(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) override {
    _inner->load(slot, names, every, values, std::move(done));
  }
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) override { _inner->keep(slot, held, std::move(done)); }
  bool ready() const override { return _open->load() && _inner->ready(); }

 private:
  std::shared_ptr<agree::AcceptorStore> _inner;
  std::shared_ptr<std::atomic<bool>> _open;
};

// The placement paper, part 1 (0.16.0): every store a space is served from goes through the agreement's wrap, once,
// before it votes, so the node's served-spaces gate holds it back; a serve refused as a duplicate wraps nothing, as
// the gate would otherwise hold a second store for a space whose first still votes.
TEST(Agreement, ServesEachStoreThroughItsWrap) {
  World world(1);
  Time time(world);
  identity::NodeId self;
  self.bytes[15] = 1;
  std::vector<std::string> wrapped;
  auto open = std::make_shared<std::atomic<bool>>(false);
  auto agreement = std::make_unique<agree::Agreement>(
      world.io.get_executor(), self, identity::NodeId{}, agree::Agreement::Table{4, agree::ReplicaSet::of({self}, 0)},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, std::string)> done) {
        done(std::nullopt, "no network");
        return contract::Cancel([] {});
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time,
      [&world](std::chrono::milliseconds after, std::function<void()> task) { return world.schedule_cancel(after, std::move(task)); },
      agree::Agreement::Publish{}, agree::Agreement::Adverts{}, agree::Agreement::Tuning{}, agree::Agreement::Unknown{}, nullptr, nullptr,
      [&wrapped, open](const std::string& space, std::shared_ptr<agree::AcceptorStore> store) -> std::shared_ptr<agree::AcceptorStore> {
        wrapped.push_back(space);
        return std::make_shared<ShutStore>(std::move(store), open);
      });
  agreement->serve("held", "held", std::make_shared<agree::MemoryStore>(world.io.get_executor(), true));
  EXPECT_EQ(wrapped, (std::vector<std::string>{"held"}));
  EXPECT_THROW(agreement->serve("held", "held", std::make_shared<agree::MemoryStore>(world.io.get_executor(), true)), std::invalid_argument);
  EXPECT_EQ(wrapped.size(), 1u);

  const auto change = [&] {
    std::optional<agree::Outcome> out;
    agreement->change("held", counter_slot, {agree::Name{'c'}}, {self}, 0, increment(), {}, 1000ms, world.io.get_executor(),
                      [&out](agree::Outcome outcome) { out = std::move(outcome); });
    EXPECT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
    return out.value_or(agree::Outcome{});
  };
  EXPECT_FALSE(change().committed) << "a store its wrap holds shut voted";
  open->store(true);
  const auto opened = change();
  EXPECT_TRUE(opened.committed) << opened.why;
}

// A store that loads at once, a slot this node serves, and holds its keep's completion.
class SlowKeepStore final : public agree::AcceptorStore {
 public:
  explicit SlowKeepStore(agree::ReplicaSet served) : _served(std::move(served)) {}
  void load(agree::Slot, std::span<const agree::Name> names, bool, bool, std::function<void(agree::Held)> done) override {
    agree::Held out;
    out.slot.served = _served;
    for (const auto& name : names) {
      out.names.push_back(name);
      out.states.emplace_back();
    }
    done(std::move(out));
  }
  void keep(agree::Slot, const agree::Held&, std::function<void(Kept)> done) override { held.push_back(std::move(done)); }
  bool ready() const override { return true; }
  std::vector<std::function<void(Kept)>> held;

 private:
  agree::ReplicaSet _served;
};

// A keep a store completes after its Agreement has gone reaches nothing of the owner's: not the
// slot advert it would publish, nor the answer to the request (Mimir's ASan report on 0.9.2: a
// keep's completion ran on an io thread after the node was destroyed and set an advert on its
// freed roster).
TEST(Agreement, AKeepCompletedAfterItsAgreementHasGoneReachesNothingOfTheOwners) {
  World world(1);
  Time time(world);
  identity::NodeId self;
  self.bytes[15] = 1;
  identity::NodeId peer;
  peer.bytes[15] = 2;
  const auto genesis = agree::ReplicaSet::of({self, peer}, 0);
  auto store = std::make_shared<SlowKeepStore>(genesis);
  size_t published = 0;
  size_t answered = 0;
  auto agreement = std::make_unique<agree::Agreement>(
      world.io.get_executor(), self, identity::NodeId{}, agree::Agreement::Table{4, genesis},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, std::string)> done) {
        done(std::nullopt, "no network");
        return contract::Cancel([] {});
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time,
      [&world](std::chrono::milliseconds after, std::function<void()> task) { return world.schedule_cancel(after, std::move(task)); },
      [&published](const std::string&, std::optional<net::Bytes>) { ++published; },
      [](const std::string&) { return std::vector<std::pair<identity::NodeId, net::Bytes>>{}; });
  agreement->serve("slow", "slow", store);

  // A peer's prepare, answered once the store keeps the promise.
  agree::Prepare prepare;
  prepare.slot = counter_slot;
  prepare.names = {agree::Name{'k'}};
  prepare.ballot = agree::Ballot{7, peer, {}};
  prepare.set = genesis;
  const auto request =
      net::Message{net::message::agree_prepare, agree::encode(agree::PrepareMessage{"slow", prepare, agree::table_fingerprint(4, genesis)}), {}};
  EXPECT_FALSE(agreement->serve_request(peer, request, [&answered](net::Message) { ++answered; }));
  ASSERT_TRUE(world.run_until([&] { return store->held.size() == 1; }, 10'000));

  agreement.reset();
  const auto published_before = published;
  store->held.front()(agree::AcceptorStore::Kept{true, {}});
  while (world.step()) {
  }
  EXPECT_EQ(published, published_before) << "a keep after the Agreement went published its advert";
  EXPECT_EQ(answered, 0u) << "a keep after the Agreement went answered the peer";
}

// A change tried again after its Agreement has gone reads nothing of the owner's: not the adverts, which are read from the
// node's roster, and that went with the node.
TEST(Agreement, ATransferTriedAgainAfterItsAgreementHasGoneReadsNoAdverts) {
  World world(1);
  Time time(world);
  // The peer is first in the new set, so without it this node, half of the two, does not decide.
  identity::NodeId self;
  self.bytes[15] = 2;
  identity::NodeId peer;
  peer.bytes[15] = 1;
  size_t read = 0;
  const auto deadline = 10'000ms;
  // The tries waiting to be made: all that is scheduled for sooner than the transfer's own deadline.
  size_t waiting = 0;
  auto agreement = std::make_unique<agree::Agreement>(
      world.io.get_executor(), self, identity::NodeId{}, agree::Agreement::Table{4, agree::ReplicaSet::of({self}, 0)},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, std::string)> done) {
        done(std::nullopt, "no network");
        return contract::Cancel([] {});
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time,
      [&world, &waiting, deadline](std::chrono::milliseconds after, std::function<void()> task) {
        if (after >= deadline) return world.schedule_cancel(after, std::move(task));
        ++waiting;
        return world.schedule_cancel(after, [&waiting, task = std::move(task)] {
          --waiting;
          task();
        });
      },
      [](const std::string&, std::optional<net::Bytes>) {},
      [&read](const std::string&) {
        ++read;
        return std::vector<std::pair<identity::NodeId, net::Bytes>>{};
      });
  agreement->serve("moved", "moved", std::make_shared<agree::MemoryStore>(world.io.get_executor(), true));
  // The new set's other node never answers, so the transfer is tried again until its deadline. The Agreement goes while
  // the next try waits.
  std::optional<agree::Outcome> out;
  agreement->transfer("moved", counter_slot, {self}, 0, {self, peer}, 1, deadline, world.io.get_executor(),
                      [&out](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return waiting > 0 || out; }, 2'000'000));
  ASSERT_FALSE(out) << out->why;
  ASSERT_GT(read, 0u) << "a try reads the adverts";

  agreement.reset();
  const auto read_before = read;
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_FALSE(out->committed);
  EXPECT_EQ(read, read_before) << "a try after the Agreement went read the owner's adverts";
}

// A seed replays exactly.
TEST(Simulation, ASeedReplaysExactly) {
  const auto first = simulate(42, Mode::keep);
  const auto again = simulate(42, Mode::keep);
  EXPECT_EQ(first.committed, again.committed);
  EXPECT_EQ(first.violation, again.violation);
}

// An acceptor that asks for a change's names whole, is sent them, takes them and whose answer is
// lost, while every other acceptor refuses: the change may be in that acceptor's value, so a retry
// does not lay it again on top. It finds the change in the value it reads, and commits.
// How the append is made: once only; repeated, though a bare append cannot tell that it is in the value
// already; or marked, repeatable as the contract asks, appending only where its byte is not there yet.
enum class Append { once, repeated, marked };

void asked_whole_then_taken(Append kind) {
  World world(618);
  Cluster cluster(world, 3, NetworkFaults{});
  const agree::Name name{'w'};
  // An append, sent as a delta to every acceptor that holds its base; a marked one that finds its byte
  // changes nothing and sends no delta.
  const auto append = [kind](uint8_t byte) {
    return agree::Change([byte, kind](std::span<const std::optional<agree::Bytes>> current) {
      agree::Bytes value = current[0].value_or(agree::Bytes{});
      const bool there = kind == Append::marked && std::find(value.begin(), value.end(), byte) != value.end();
      if (there) return agree::Changed{{value}, {}, {}, true};
      value.push_back(byte);
      return agree::Changed{{value}, {}, {agree::Bytes{byte}}, kind != Append::once};
    });
  };
  const agree::Change read = [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{{current.begin(), current.end()}, current[0].value_or(agree::Bytes{}), {}, true};
  };
  const auto start = [&](size_t at, agree::Change change, std::optional<agree::Outcome>& out) {
    cluster.agreement(at).change(Cluster::space, counter_slot, {name}, cluster.ids(), Cluster::genesis_version, std::move(change), {}, 5000ms,
                                 world.io.get_executor(), [&out](agree::Outcome outcome) { out = std::move(outcome); });
  };
  std::optional<agree::Outcome> first;
  start(0, append('v'), first);
  ASSERT_TRUE(world.run_until([&] { return first.has_value(); }, 5'000'000));
  ASSERT_TRUE(first->committed) << first->why;
  world.run_until([] { return false; }, 200'000);

  // Node 2's store cannot apply a delta: it asks for the name whole. Node 1 proposes; at the first other
  // promise, before its accept goes, another proposer promises above it at nodes 0 and 1, and goes: both
  // refuse that accept, node 1's own at once. Node 2 takes it whole, and its answer is lost; then node 1 is
  // cut off from node 0, so a retry's majority holds node 2.
  cluster.store(2).refuse_deltas = true;
  agree::Prepare above;
  above.set = cluster.genesis();
  above.slot = counter_slot;
  above.ballot = agree::Ballot{1'000'000, cluster.id(0), {}};
  above.names = {name};
  const net::Message higher{net::message::agree_prepare,
                            agree::encode(agree::PrepareMessage{Cluster::space, above, agree::table_fingerprint(Cluster::slots, cluster.genesis())}),
                            {}};
  size_t higher_promised = 0;
  bool asked_whole = false;
  size_t refused = 0;
  cluster.altered = [&](size_t to, net::MessageType type, net::Bytes answer) {
    if (type == net::message::agree_prepare && higher_promised == 0 && !agree::decode_prepare_answer(answer).refused)
      for (const size_t at : {0, 1}) {
        const auto count = [&higher_promised](net::Message m) {
          if (!net::refusal_of(m) && !agree::decode_prepare_answer(m.payload).refused) ++higher_promised;
        };
        if (auto now = cluster.agreement(at).serve_request(cluster.id(0), higher, count)) count(std::move(*now));
      }
    if (type == net::message::agree_accept) {
      const auto decoded = agree::decode_accept_answer(answer);
      if (to == 2 && !asked_whole && !decoded.need_whole.empty()) {
        asked_whole = true;
        cluster.block(2, 1);
      }
      if (to == 0 && decoded.refused) ++refused;
    }
    return answer;
  };
  std::optional<agree::Outcome> appended;
  start(1, append('x'), appended);
  ASSERT_TRUE(world.run_until(
      [&] {
        const auto held = cluster.store(2).state(counter_slot, name);
        return refused == 1 && held && held->value == agree::Bytes{'v', 'x'};
      },
      5'000'000))
      << "node 2 took the whole accept, and node 0 refused it";
  EXPECT_EQ(higher_promised, 2u);
  ASSERT_TRUE(asked_whole);
  ASSERT_FALSE(appended) << appended->why;
  cluster.unblock_all();
  cluster.block(1, 0);
  cluster.block(0, 1);
  ASSERT_TRUE(world.run_until([&] { return appended.has_value(); }, 10'000'000));
  EXPECT_EQ(refused, 1u);
  EXPECT_TRUE(appended->committed) << appended->why;
  EXPECT_FALSE(appended->unknown) << appended->why;
  cluster.altered = nullptr;
  cluster.unblock_all();
  cluster.store(2).refuse_deltas = false;
  world.run_until([] { return false; }, 200'000);

  std::optional<agree::Outcome> after;
  start(0, read, after);
  ASSERT_TRUE(world.run_until([&] { return after.has_value(); }, 5'000'000));
  ASSERT_TRUE(after->committed) << after->why;
  EXPECT_EQ(after->result, (agree::Bytes{'v', 'x'})) << "the append was applied " << (after->result.size() - 1) << " times";
}

// A change that is not repeatable is applied at most once.
TEST(Simulation, AnAcceptTakenAfterItWasAskedWholeIsNotAppliedTwice) { asked_whole_then_taken(Append::once); }

// A repeatable one too, and it still commits: being asked whole does not make an outcome unknown.
TEST(Simulation, ARepeatableAcceptTakenAfterItWasAskedWholeStillCommits) { asked_whole_then_taken(Append::repeated); }

// A repeatable change that recognises its own mark, as the contract asks, is in the value once, whether
// or not the retry knows that its earlier accept was taken.
TEST(Simulation, AMarkedRepeatableAcceptTakenAfterItWasAskedWholeIsInTheValueOnce) { asked_whole_then_taken(Append::marked); }

}  // namespace
}  // namespace dannan::test::sim
