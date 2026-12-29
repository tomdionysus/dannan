//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Agreement's pure core (TODO/2026-11-15-agreement-design.md): the acceptor's rules and
// one proposer's attempt, driven by hand and by a seeded simulator that delivers, drops
// and reorders every message, with no network, clock or sleep.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/agree/prefix.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/crypto/openssl/adapters.h"

namespace dannan::agree {
namespace {

identity::NodeId node(uint8_t n) {
  identity::NodeId id;
  id.bytes[15] = n;
  return id;
}

Bytes bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }
std::string text(const Bytes& b) { return std::string(b.begin(), b.end()); }

Ballot ballot(uint64_t counter, uint8_t by) { return Ballot{counter, node(by), node(static_cast<uint8_t>(100 + by))}; }

const ReplicaSet three = ReplicaSet::of({node(1), node(2), node(3)}, 1);
// The genesis set of these tests, which serves a slot no acceptor has recorded.
const ReplicaSet& genesis = three;
constexpr Slot slot = 3;

// The revision of what is held under a prefix, as a node of these tests makes it.
Bytes revised(const Bytes& prefix, const PrefixHeld& held) {
  const crypto::openssl::EvpHash hash{crypto::algorithm::sha3_256};
  return revision(hash, prefix, slot, held);
}

// The acceptors' state, kept as a hosted system would, and the rules applied to it. Keyed
// by the name's bytes as a string: GCC 14 at -O3 misreads a map of byte vectors' compare.
struct Acceptors {
  std::map<identity::NodeId, std::map<std::string, AcceptorState>> held;
  std::map<identity::NodeId, SlotState> slots;
  std::map<identity::NodeId, Ballot> floor;
  ReplicaSet founders = genesis;

  static std::string key(const Name& name) { return std::string(name.begin(), name.end()); }
  // A plain request's names, then its guards'.
  static std::vector<Name> with_guards(std::vector<Name> names, const std::vector<Name>& guards) {
    names.insert(names.end(), guards.begin(), guards.end());
    return names;
  }
  // The request's names, then, for a transfer, every other name held.
  Held load(const identity::NodeId& at, const std::vector<Name>& names, bool every) {
    Held out{slots[at], floor[at], {}, {}};
    for (const auto& name : names) {
      out.names.push_back(name);
      out.states.push_back(held[at][key(name)]);
    }
    if (every)
      for (const auto& [name, state] : held[at])
        if (std::find(names.begin(), names.end(), bytes(name)) == names.end()) {
          out.names.push_back(bytes(name));
          out.states.push_back(state);
        }
    return out;
  }
  // What is held under a request's prefix, as a store's load of it gives.
  Held load_under(const identity::NodeId& at, const Bytes& prefix) {
    Held out{slots[at], floor[at], {}, {}};
    for (const auto& [name, state] : held[at])
      if (under(bytes(name), prefix)) {
        out.names.push_back(bytes(name));
        out.states.push_back(state);
      }
    return out;
  }
  // What an acceptor answers for a prefix.
  PrefixHeld page(const identity::NodeId& at, const Bytes& prefix) { return held_under(load_under(at, prefix), founders.version); }
  // A plain request's load: its names, its guards, and the highest under its prefix.
  template <typename Request>
  Held load_for(const identity::NodeId& at, const Request& request) {
    auto out = load(at, with_guards(request.names, request.guards), request.to.has_value());
    if (request.prefix) out.under = highest_under(load_under(at, *request.prefix));
    return out;
  }
  // A delta here is bytes appended to the value held (the rule has checked its base).
  void keep(const identity::NodeId& at, const Held& kept) {
    slots[at] = kept.slot;
    floor[at] = kept.floor;
    for (size_t i = 0; i < kept.names.size(); ++i) {
      auto state = kept.states[i];
      auto& stored = held[at][key(kept.names[i])];
      if (state.delta) {
        auto value = stored.value.value_or(Bytes{});
        value.insert(value.end(), state.delta->begin(), state.delta->end());
        state.value = std::move(value);
        state.delta.reset();
        state.base = {};
      } else if (state.has_value && !state.value) {
        state.value = stored.value;
      }
      stored = std::move(state);
    }
  }
  PrepareAnswer prepare(const identity::NodeId& at, const identity::NodeId& from, const Prepare& request) {
    auto step = on_prepare(at, from, request, load_for(at, request), founders);
    if (step.keep) keep(at, *step.keep);
    if (request.prefix && !step.answer.refused) step.answer.revision = revised(*request.prefix, page(at, *request.prefix));
    return step.answer;
  }
  AcceptAnswer accept(const identity::NodeId& at, const identity::NodeId& from, const Accept& request) {
    auto step = on_accept(at, from, request, load_for(at, request), founders);
    if (step.keep) keep(at, *step.keep);
    return step.answer;
  }
  AcceptAnswer settle(const identity::NodeId& at, const identity::NodeId& from, const Settle& request) {
    auto step = on_settle(at, from, request, load(at, {}, false));
    if (step.keep) keep(at, *step.keep);
    return step.answer;
  }
  PurgeStep purge(const identity::NodeId& at, const identity::NodeId& from, const Purge& request) {
    auto step = on_purge(at, from, request, load(at, request.names, false));
    if (!step.refused) keep(at, step.keep);
    return step;
  }
  SeedStep seed(const identity::NodeId& at, const identity::NodeId& from, const Seed& request) {
    auto step = on_seed(at, from, request, load(at, request.names, false));
    if (step.keep) keep(at, *step.keep);
    return step;
  }
};

// Drives an attempt to its end: prepares reach `prepared` (every recipient, if empty) in
// order, accepts reach `accepting` (every recipient, if empty) as they fall due.
Attempt& drive(Acceptors& acceptors, Attempt& attempt, const identity::NodeId& from, std::vector<identity::NodeId> prepared = {},
               std::vector<identity::NodeId> accepting = {}) {
  if (prepared.empty()) prepared = attempt.recipients();
  if (accepting.empty()) accepting = attempt.recipients();
  std::optional<Accept> accept;
  for (const auto& at : prepared)
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, from, attempt.prepare()))) accept = next;
  while (attempt.phase() == Attempt::Phase::comparing) {
    const auto at = attempt.comparing().front();
    if (auto next = attempt.told_prefix(at, acceptors.page(at, *attempt.prepare().prefix))) accept = next;
  }
  if (accept)
    for (auto due = attempt.due(); !due.empty(); due = attempt.due())
      for (const auto& at : accepting)
        if (std::find(due.begin(), due.end(), at) != due.end()) attempt.on_accept(at, acceptors.accept(at, from, *accept));
  return attempt;
}

// Runs one plain attempt to its end with every replica answering in order.
Attempt run(Acceptors& acceptors, const ReplicaSet& set, const identity::NodeId& from, Ballot b, std::vector<Name> names, Change change, Reduce reduce = {}) {
  Attempt attempt(set, slot, b, std::move(names), std::move(change), std::move(reduce), genesis);
  drive(acceptors, attempt, from);
  return attempt;
}

// A transfer to its end, settled at both sets when it commits.
Attempt move(Acceptors& acceptors, const ReplicaSet& from_set, const ReplicaSet& to_set, const identity::NodeId& from, Ballot b) {
  auto attempt = Attempt::transfer(from_set, to_set, slot, b);
  drive(acceptors, attempt, from);
  if (attempt.phase() == Attempt::Phase::committed)
    for (const auto& at : attempt.recipients()) acceptors.settle(at, from, Settle{from_set, to_set, slot, b});
  return attempt;
}

Change put(const std::string& value) {
  return [value](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size(), bytes(value)), {}}; };
}

Change identity_change() {
  return [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.begin(), current.end()), {}}; };
}

// SET NX: written only if absent; the result says whether this change won. A retry after
// a commit whose answers were lost reads its own write: it recognises it as its win, as a
// real client tags its writes (the simulator found the ambiguity).
Change set_nx(const std::string& value) {
  return [value](std::span<const std::optional<Bytes>> current) {
    if (current[0] && *current[0] == bytes(value)) return Changed{{current[0]}, bytes("won")};
    if (current[0]) return Changed{{current[0]}, bytes("lost")};
    return Changed{{bytes(value)}, bytes("won")};
  };
}

TEST(Agreement, AChangeCommitsOnAMajorityAndAReadSeesIt) {
  Acceptors acceptors;
  const auto written = run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"));
  ASSERT_EQ(written.phase(), Attempt::Phase::committed);
  EXPECT_EQ(written.accepted().size(), 3u);
  const auto read = run(acceptors, three, node(2), ballot(2, 2), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(read.values()[0]);
  EXPECT_EQ(text(*read.values()[0]), "v");
}

// The deciding half (the cluster design, 4.2): a set of even size also decides with exactly half of it, where
// that half has the set's first member. So of a pair the first decides alone, and the second never does.
const ReplicaSet set_of_two = ReplicaSet::of({node(1), node(2)}, 1);
const ReplicaSet set_of_four = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 1);

Attempt putting(const ReplicaSet& set, Ballot b) { return Attempt(set, slot, b, {bytes("k")}, put("v"), {}, set); }

TEST(DecidingHalf, TheFirstOfAPairDecidesAloneAndTheSecondDoesNot) {
  Acceptors first;
  first.founders = set_of_two;
  auto alone = putting(set_of_two, ballot(1, 1));
  drive(first, alone, node(1), {node(1)}, {node(1)});
  EXPECT_EQ(alone.phase(), Attempt::Phase::committed);
  EXPECT_EQ(alone.accepted(), std::vector<identity::NodeId>{node(1)});

  Acceptors second;
  second.founders = set_of_two;
  auto other = putting(set_of_two, ballot(1, 2));
  drive(second, other, node(2), {node(2)}, {node(2)});
  EXPECT_EQ(other.phase(), Attempt::Phase::preparing) << "it waits for the first";
}

// Promised by both, then accepted by the second alone: not decided until the first takes it.
TEST(DecidingHalf, ThePairsSecondAcceptingAloneDecidesNothing) {
  Acceptors acceptors;
  acceptors.founders = set_of_two;
  auto attempt = putting(set_of_two, ballot(1, 2));
  std::optional<Accept> accept;
  for (const auto& at : set_of_two.nodes)
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, node(2), attempt.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  attempt.on_accept(node(2), acceptors.accept(node(2), node(2), *accept));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::accepting);
  attempt.on_accept(node(1), acceptors.accept(node(1), node(2), *accept));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
}

// A refusal ends an attempt once those left can no longer decide: the first's alone does in a pair, and the
// second's alone does not.
TEST(DecidingHalf, APairsFirstRefusingEndsTheAttemptAndItsSecondRefusingDoesNot) {
  Acceptors acceptors;
  acceptors.founders = set_of_two;
  const Refusal passed{"promised a higher ballot", ballot(9, 2), std::nullopt, std::nullopt};
  PrepareAnswer refusal;
  refusal.refused = passed;
  auto by_first = putting(set_of_two, ballot(1, 1));
  by_first.on_prepare(node(1), refusal);
  EXPECT_EQ(by_first.phase(), Attempt::Phase::refused);

  auto by_second = putting(set_of_two, ballot(1, 1));
  by_second.on_prepare(node(2), refusal);
  EXPECT_EQ(by_second.phase(), Attempt::Phase::preparing);
  drive(acceptors, by_second, node(1), {node(1)}, {node(1)});
  EXPECT_EQ(by_second.phase(), Attempt::Phase::committed);
}

TEST(DecidingHalf, HalfOfFourDecidesOnlyWithTheFirst) {
  Acceptors with;
  with.founders = set_of_four;
  auto deciding = putting(set_of_four, ballot(1, 1));
  drive(with, deciding, node(1), {node(1), node(4)}, {node(1), node(4)});
  EXPECT_EQ(deciding.phase(), Attempt::Phase::committed);

  Acceptors without;
  without.founders = set_of_four;
  auto waiting = putting(set_of_four, ballot(1, 2));
  drive(without, waiting, node(2), {node(2), node(3)}, {node(2), node(3)});
  EXPECT_EQ(waiting.phase(), Attempt::Phase::preparing);
  // The third makes it more than half.
  drive(without, waiting, node(2), {node(4)}, {node(2), node(3), node(4)});
  EXPECT_EQ(waiting.phase(), Attempt::Phase::committed);
}

// What one half decided the next deciding part finds, since the two share the first member.
TEST(DecidingHalf, WhatOneHalfOfFourDecidedTheOtherHalfWithTheFirstFinds) {
  Acceptors acceptors;
  acceptors.founders = set_of_four;
  auto written = putting(set_of_four, ballot(1, 1));
  drive(acceptors, written, node(1), {node(1), node(2)}, {node(1), node(2)});
  ASSERT_EQ(written.phase(), Attempt::Phase::committed);
  Attempt read(set_of_four, slot, ballot(2, 3), {bytes("k")}, identity_change(), {}, set_of_four);
  drive(acceptors, read, node(3), {node(1), node(3)}, {node(1), node(3)});
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(read.values()[0]);
  EXPECT_EQ(text(*read.values()[0]), "v");
}

// A fencing token (Louhi's review): the ballot that last altered a value, the same on
// every read until the value changes.
TEST(Agreement, ChangedAtStaysThroughReadsAndMovesWithAChange) {
  Acceptors acceptors;
  const auto written = run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"));
  ASSERT_EQ(written.phase(), Attempt::Phase::committed);
  EXPECT_EQ(written.changed_at()[0], ballot(1, 1));
  const auto read = run(acceptors, three, node(2), ballot(2, 2), {bytes("k")}, identity_change());
  EXPECT_EQ(read.changed_at()[0], ballot(1, 1));
  const auto again = run(acceptors, three, node(3), ballot(3, 3), {bytes("k")}, identity_change());
  EXPECT_EQ(again.changed_at()[0], ballot(1, 1));
  const auto moved = run(acceptors, three, node(1), ballot(4, 1), {bytes("k")}, put("w"));
  EXPECT_EQ(moved.changed_at()[0], ballot(4, 1));
}

// A ballot below a promise is refused, naming the promise, so the next attempt passes it.
TEST(Agreement, ALowerBallotIsRefusedNamingTheHigher) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(5, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto late = run(acceptors, three, node(2), ballot(3, 2), {bytes("k")}, put("w"));
  EXPECT_EQ(late.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(late.higher());
  EXPECT_EQ(*late.higher(), ballot(5, 1));
  const auto passed = run(acceptors, three, node(2), Ballot{late.higher()->counter + 1, node(2), node(102)}, {bytes("k")}, put("w"));
  EXPECT_EQ(passed.phase(), Attempt::Phase::committed);
}

// Several names of one set commit together, or not at all.
TEST(Agreement, SeveralNamesCommitTogether) {
  Acceptors acceptors;
  const auto both = run(acceptors, three, node(1), ballot(1, 1), {bytes("a"), bytes("b")}, put("x"));
  ASSERT_EQ(both.phase(), Attempt::Phase::committed);
  // A promise held on one name refuses the pair.
  ASSERT_EQ(run(acceptors, three, node(2), ballot(9, 2), {bytes("b")}, put("y")).phase(), Attempt::Phase::committed);
  const auto pair = run(acceptors, three, node(3), ballot(5, 3), {bytes("a"), bytes("b")}, put("z"));
  EXPECT_EQ(pair.phase(), Attempt::Phase::refused);
  const auto read = run(acceptors, three, node(1), ballot(10, 1), {bytes("a"), bytes("b")}, identity_change());
  EXPECT_EQ(text(*read.values()[0]), "x");
  EXPECT_EQ(text(*read.values()[1]), "y");
}

// Who may take part (Lugh's review): a sender outside the set, or a set this acceptor is
// not in, is refused.
TEST(Agreement, OnlyTheSetsMembersTakePart) {
  const Prepare request{three, std::nullopt, slot, ballot(1, 9), {bytes("k")}};
  const Held none{{}, {}, {bytes("k")}, {AcceptorState{}}};
  const auto stranger = on_prepare(node(1), node(9), request, none, genesis);
  ASSERT_TRUE(stranger.answer.refused);
  EXPECT_FALSE(stranger.keep);
  const auto outside = on_prepare(node(7), node(1), Prepare{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}}, none, genesis);
  ASSERT_TRUE(outside.answer.refused);
}

// A proposer outside the set it names hears which set serves the slot, where the acceptor's record is as new as
// that set and settled: it may have learnt of a move that took its node out, and not of the one back.
TEST(Agreement, ASenderOutsideTheSetHearsWhichSetServesTheSlot) {
  const auto moved = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  const auto asked = [](const ReplicaSet& set, SlotState state, std::optional<ReplicaSet> to = {}) {
    const Held held{std::move(state), {}, {bytes("k")}, {AcceptorState{}}};
    const auto step = on_prepare(node(1), node(9), Prepare{set, std::move(to), slot, ballot(1, 9), {bytes("k")}}, held, genesis);
    EXPECT_FALSE(step.keep);
    EXPECT_TRUE(step.answer.refused);
    return step.answer.refused.value_or(Refusal{});
  };
  SlotState state;
  EXPECT_FALSE(asked(three, state).serving) << "no record";
  state.served = three;
  EXPECT_EQ(asked(three, state).serving, three);
  EXPECT_FALSE(asked(moved, state).serving) << "a record older than the set named";
  EXPECT_FALSE(asked(three, state, moved).serving) << "a transfer";
  state.served = moved;
  EXPECT_EQ(asked(three, state).serving, moved);
  state.pending_from = three;
  EXPECT_EQ(asked(three, state).serving, moved);
  EXPECT_FALSE(asked(moved, state).serving) << "its move is not settled";
  EXPECT_NE(asked(three, state).why.find("not in the replica set"), std::string::npos);
}

// One set at a time (Dagda's review): once a slot is served by a set, a proposer naming
// another is refused at every overlapping acceptor, told which set serves it.
TEST(Agreement, ANameServedByOneSetRefusesAnother) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto other = ReplicaSet::of({node(2), node(3), node(4)}, 1);
  const auto refused = run(acceptors, other, node(2), ballot(2, 2), {bytes("k")}, put("w"));
  EXPECT_EQ(refused.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(refused.serving());
  EXPECT_EQ(*refused.serving(), three);
}

// Deleting a name (Dagda's review, safety 2): a tombstone every replica holds is purged,
// and the floor it leaves refuses a stale proposer that would bring the old value back. A
// replica that missed the tombstone keeps its state, so nothing is purged from under it.
TEST(Agreement, AForgottenNameStaysForgotten) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto tombstone = run(acceptors, three, node(2), ballot(2, 2), {bytes("k")},
                             [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; });
  ASSERT_EQ(tombstone.phase(), Attempt::Phase::committed);
  for (const auto& at : three.nodes) {
    const auto step = acceptors.purge(at, node(2), Purge{three, slot, ballot(2, 2), {bytes("k")}});
    ASSERT_FALSE(step.refused);
    EXPECT_EQ(step.forgotten, 1u);
    EXPECT_FALSE(acceptors.held[at]["k"].value);
    EXPECT_TRUE(acceptors.held[at]["k"].accepted.zero());
    EXPECT_GE(acceptors.floor[at], ballot(2, 2));
  }
  // A proposer that had prepared before the delete, at a ballot below the floor, is refused.
  const auto stale = run(acceptors, three, node(3), ballot(2, 1), {bytes("k")}, put("resurrected"));
  EXPECT_EQ(stale.phase(), Attempt::Phase::refused);
  const auto read = run(acceptors, three, node(1), ballot(9, 1), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_FALSE(read.values()[0]);

  // Only the exact tombstone is purged: a replica holding something else keeps it.
  ASSERT_EQ(run(acceptors, three, node(1), ballot(10, 1), {bytes("j")}, put("w")).phase(), Attempt::Phase::committed);
  const auto kept = acceptors.purge(node(1), node(1), Purge{three, slot, ballot(2, 2), {bytes("j")}});
  EXPECT_EQ(kept.forgotten, 0u);
  EXPECT_EQ(text(*acceptors.held[node(1)]["j"].value), "w");
}

// Value-less prepare (the design's "Value-less prepare and deltas"): an answer says whether
// a value is held and carries the store's summary, and carries the value only when wanted.
// A store that loaded value-less answers the same.
TEST(ValueLess, APrepareWithoutValuesAnswersWhatIsHeldAndItsSummary) {
  const AcceptorState stored{ballot(1, 1), ballot(1, 1), bytes("a megabyte"), ballot(1, 1), bytes("v3"), true, std::nullopt, Ballot{}, {}, three.version};
  const SlotState served{three, std::nullopt, Ballot{}};
  Held held{served, {}, {bytes("k"), bytes("j")}, {stored, AcceptorState{}}};
  Prepare request{three, std::nullopt, slot, ballot(2, 1), {bytes("k"), bytes("j")}, false};
  const auto check = [&](const PrepareStep& step, bool carried) {
    ASSERT_FALSE(step.answer.refused);
    ASSERT_EQ(step.answer.states.size(), 2u);
    const auto& k = step.answer.states[0];
    EXPECT_EQ(k.accepted, ballot(1, 1));
    EXPECT_EQ(k.changed_at, ballot(1, 1));
    EXPECT_TRUE(k.has_value);
    EXPECT_EQ(text(k.summary), "v3");
    EXPECT_EQ(k.value.has_value(), carried);
    if (carried) {
      EXPECT_EQ(text(*k.value), "a megabyte");
    }
    EXPECT_FALSE(step.answer.states[1].has_value);
    EXPECT_FALSE(step.answer.states[1].value);
  };
  check(on_prepare(node(1), node(1), request, held, genesis), false);
  held.states[0].value.reset();
  const auto loaded_without = on_prepare(node(1), node(1), request, held, genesis);
  check(loaded_without, false);
  // What it keeps is still held without its value, for the store to leave as it is.
  ASSERT_TRUE(loaded_without.keep);
  EXPECT_TRUE(loaded_without.keep->states[0].has_value);
  EXPECT_EQ(loaded_without.keep->states[0].promised, ballot(2, 1));
  held.states[0].value = bytes("a megabyte");
  request.values = true;
  check(on_prepare(node(1), node(1), request, held, genesis), true);
}

// An accept carries a whole value: the state holds it, or holds none for a tombstone, and its
// summary is left empty for the store to give it.
TEST(ValueLess, AnAcceptMarksTheValueHeldAndLeavesItsSummaryToTheStore) {
  const AcceptorState stored{ballot(1, 1), ballot(1, 1), std::nullopt, ballot(1, 1), bytes("old"), true};
  const Held held{{three, std::nullopt, Ballot{}}, {}, {bytes("k")}, {stored}};
  const auto written =
      on_accept(node(1), node(1), Accept{three, std::nullopt, slot, ballot(2, 1), {bytes("k")}, {bytes("new")}, {ballot(2, 1)}, {}, {}}, held, genesis);
  ASSERT_TRUE(written.keep);
  EXPECT_TRUE(written.keep->states[0].has_value);
  EXPECT_EQ(text(*written.keep->states[0].value), "new");
  EXPECT_TRUE(written.keep->states[0].summary.empty());
  const auto deleted =
      on_accept(node(1), node(1), Accept{three, std::nullopt, slot, ballot(2, 1), {bytes("k")}, {std::nullopt}, {ballot(2, 1)}, {}, {}}, held, genesis);
  ASSERT_TRUE(deleted.keep);
  EXPECT_FALSE(deleted.keep->states[0].has_value);
  EXPECT_FALSE(deleted.keep->states[0].value);
}

// A purge forgets only a tombstone: a value loaded value-less is still a value.
TEST(ValueLess, APurgeTellsATombstoneFromAValueLoadedWithoutIt) {
  const Purge request{three, slot, ballot(2, 2), {bytes("k")}};
  const SlotState served{three, std::nullopt, Ballot{}};
  const Held value{served, {}, {bytes("k")}, {AcceptorState{ballot(2, 2), ballot(2, 2), std::nullopt, ballot(2, 2), {}, true}}};
  EXPECT_EQ(on_purge(node(1), node(2), request, value).forgotten, 0u);
  const Held tombstone{served, {}, {bytes("k")}, {AcceptorState{ballot(2, 2), ballot(2, 2), std::nullopt, ballot(2, 2), {}, false}}};
  EXPECT_EQ(on_purge(node(1), node(2), request, tombstone).forgotten, 1u);
}

// The summary is the store's, but bounded: one over 64 bytes refuses the prepare, and nothing
// is kept.
TEST(ValueLess, ASummaryOverSixtyFourBytesIsRefused) {
  const AcceptorState stored{ballot(1, 1), ballot(1, 1), std::nullopt, ballot(1, 1), Bytes(max_summary + 1, 7), true};
  const Held held{{three, std::nullopt, Ballot{}}, {}, {bytes("k")}, {stored}};
  const auto step = on_prepare(node(1), node(1), Prepare{three, std::nullopt, slot, ballot(2, 1), {bytes("k")}, false}, held, genesis);
  EXPECT_TRUE(step.answer.refused);
  EXPECT_FALSE(step.keep);
}

// The base's value is fetched, not carried: once a majority has promised without values, the
// attempt names the base's ballot and the promisers holding exactly it, and goes on to its
// accept, built from the fetched value, once that is in.
TEST(ValueLess, ABaseIsFetchedByItsBallotFromThePromisersHoldingIt) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const Change append = [](std::span<const std::optional<Bytes>> current) { return Changed{{bytes(text(current[0].value_or(Bytes{})) + "+")}, {}}; };
  Attempt attempt(three, slot, ballot(2, 2), {bytes("k")}, append, {}, genesis);
  ASSERT_TRUE(attempt.value_less());
  EXPECT_FALSE(attempt.prepare().values);
  for (const auto& at : three.nodes) {
    const auto answer = acceptors.prepare(at, node(2), attempt.prepare());
    for (const auto& state : answer.states) EXPECT_FALSE(state.value);
    EXPECT_FALSE(attempt.on_prepare(at, answer));
  }
  ASSERT_EQ(attempt.phase(), Attempt::Phase::fetching);
  ASSERT_EQ(attempt.wanted().size(), 1u);
  EXPECT_EQ(attempt.wanted()[0].name, 0u);
  EXPECT_FALSE(attempt.wanted()[0].answer);
  EXPECT_FALSE(attempt.wanted()[0].since);
  EXPECT_EQ(attempt.wanted()[0].ballot, ballot(1, 1));
  // The majority that promised first, both holding the base.
  EXPECT_EQ(attempt.wanted()[0].holders, (std::vector<identity::NodeId>{node(1), node(2)}));
  // A fetch not wanted is ignored.
  EXPECT_FALSE(attempt.fetched(attempt.wanted()[0].id + 1, bytes("x")));
  const auto accept = attempt.fetched(attempt.wanted()[0].id, bytes("v"));
  ASSERT_TRUE(accept);
  EXPECT_EQ(attempt.phase(), Attempt::Phase::accepting);
  EXPECT_EQ(text(*accept->values[0]), "v+");
  EXPECT_EQ(accept->changed_at[0], ballot(2, 2));
  for (const auto& at : three.nodes) attempt.on_accept(at, acceptors.accept(at, node(2), *accept));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*acceptors.held[node(3)]["k"].value), "v+");
}

// A promiser behind the base is no holder: only one whose accepted ballot is the base's.
TEST(ValueLess, OnlyAPromiserHoldingTheBasesBallotIsAHolder) {
  Acceptors acceptors;
  Attempt write(three, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, genesis);
  drive(acceptors, write, node(1), {}, {node(1), node(2)});
  ASSERT_EQ(write.phase(), Attempt::Phase::committed);
  Attempt attempt(three, slot, ballot(2, 3), {bytes("k")}, identity_change(), {}, genesis);
  ASSERT_TRUE(attempt.value_less());
  EXPECT_FALSE(attempt.on_prepare(node(3), acceptors.prepare(node(3), node(3), attempt.prepare())));
  EXPECT_FALSE(attempt.on_prepare(node(2), acceptors.prepare(node(2), node(3), attempt.prepare())));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::fetching);
  ASSERT_EQ(attempt.wanted().size(), 1u);
  EXPECT_EQ(attempt.wanted()[0].holders, std::vector<identity::NodeId>{node(2)});
}

// A base holding no value, never written or a tombstone, needs no fetch: the accept comes at
// once.
TEST(ValueLess, ABaseHoldingNoValueNeedsNoFetch) {
  Acceptors acceptors;
  const auto erase = [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; };
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("gone")}, put("v")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {bytes("gone")}, erase).phase(), Attempt::Phase::committed);
  Attempt attempt(three, slot, ballot(3, 2), {bytes("gone"), bytes("never")}, put("w"), {}, genesis);
  ASSERT_TRUE(attempt.value_less());
  EXPECT_FALSE(attempt.on_prepare(node(1), acceptors.prepare(node(1), node(2), attempt.prepare())));
  const auto accept = attempt.on_prepare(node(2), acceptors.prepare(node(2), node(2), attempt.prepare()));
  ASSERT_TRUE(accept);
  EXPECT_TRUE(attempt.wanted().empty());
  EXPECT_EQ(text(*accept->values[0]), "w");
  EXPECT_EQ(text(*accept->values[1]), "w");
}

// No holder gave the base: the attempt is refused, for another ballot, and a value fetched
// after is ignored.
TEST(ValueLess, NoHolderGivingTheBaseRefusesTheAttempt) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  Attempt attempt(three, slot, ballot(2, 2), {bytes("k")}, put("w"), {}, genesis);
  ASSERT_TRUE(attempt.value_less());
  for (const auto& at : three.nodes) attempt.on_prepare(at, acceptors.prepare(at, node(2), attempt.prepare()));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::fetching);
  const auto id = attempt.wanted()[0].id;
  attempt.unfetched("no holder answered");
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_EQ(attempt.why(), "no holder answered");
  EXPECT_FALSE(attempt.fetched(id, bytes("v")));
}

// Value-less is asked before the prepare goes: by a change, with a reduction or without, and
// (part 5) by a transfer. An attempt already answered keeps asking for values.
TEST(ValueLess, APreparedAttemptStillAsksForValues) {
  const Reduce reduce = [](const NameState& base, std::span<const NameState>) { return Reduced{base.value, {}}; };
  Attempt reducing(three, slot, ballot(1, 1), {bytes("k")}, put("v"), reduce, genesis);
  EXPECT_TRUE(reducing.value_less());
  EXPECT_FALSE(reducing.prepare().values);
  auto moving = Attempt::transfer(three, ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2), slot, ballot(1, 1));
  EXPECT_TRUE(moving.value_less());
  EXPECT_FALSE(moving.prepare().values);
  Acceptors acceptors;
  Attempt prepared(three, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, genesis);
  prepared.on_prepare(node(1), acceptors.prepare(node(1), node(1), prepared.prepare()));
  EXPECT_FALSE(prepared.value_less());
}

// Mimir's option (a): the reduction decides on summaries. Matching summaries mean nothing to
// fetch beyond the base. One that differs is asked for, past the base's summary (Mimir: the
// merge operations past a frontier), fetched by that answer's ballot, and the reduction,
// called again, folds it in.
TEST(ValueLess, AReductionDecidesOnSummariesAndFetchesOnlyWhatItAsksFor) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  for (const auto& at : three.nodes) acceptors.held[at]["k"].summary = bytes("f1");
  size_t calls = 0;
  const Reduce merge = [&calls](const NameState& base, std::span<const NameState> answers) {
    ++calls;
    Reduced out{base.value, {}};
    for (size_t i = 0; i < answers.size(); ++i) {
      if (answers[i].summary == base.summary) continue;
      if (!answers[i].value) {
        out.need.push_back({i, base.summary});
        continue;
      }
      // Past the frontier: folded in. Whole: taken as it is.
      out.value = answers[i].past ? bytes(text(*out.value) + text(*answers[i].value)) : answers[i].value;
    }
    return out;
  };
  const auto prepared = [&](Attempt& attempt) {
    EXPECT_TRUE(attempt.value_less());
    for (const auto& at : three.nodes) attempt.on_prepare(at, acceptors.prepare(at, node(2), attempt.prepare()));
    EXPECT_EQ(attempt.phase(), Attempt::Phase::fetching);
    EXPECT_EQ(attempt.wanted().size(), 1u);
  };

  // Every summary matches: the base alone, and one call.
  Attempt same(three, slot, ballot(2, 2), {bytes("k")}, identity_change(), merge, genesis);
  prepared(same);
  const auto plain = same.fetched(same.wanted()[0].id, bytes("a"));
  ASSERT_TRUE(plain);
  EXPECT_EQ(text(*plain->values[0]), "a");
  EXPECT_EQ(calls, 1u);

  // A merge write reached node 2 outside agreement: its summary moved, its ballot did not.
  calls = 0;
  acceptors.held[node(2)]["k"].summary = bytes("f2");
  Attempt merged(three, slot, ballot(3, 2), {bytes("k")}, identity_change(), merge, genesis);
  prepared(merged);
  // A base is fetched whole: an answer past a summary it never asked with is ignored.
  EXPECT_FALSE(merged.fetched(merged.wanted()[0].id, bytes("a"), true));
  ASSERT_EQ(merged.wanted().size(), 1u);
  EXPECT_FALSE(merged.wanted()[0].answer);
  EXPECT_FALSE(merged.fetched(merged.wanted()[0].id, bytes("a")));
  ASSERT_EQ(merged.phase(), Attempt::Phase::fetching);
  ASSERT_EQ(merged.wanted().size(), 1u);
  const auto asked = merged.wanted()[0];
  ASSERT_TRUE(asked.answer);
  EXPECT_EQ(asked.ballot, ballot(1, 1));
  ASSERT_TRUE(asked.since);
  EXPECT_EQ(text(*asked.since), "f1");
  // Only the acceptor holding that state: the same ballot is not the same value here.
  EXPECT_EQ(asked.holders, std::vector<identity::NodeId>{node(2)});
  const auto folded = merged.fetched(asked.id, bytes("+b"), true);
  ASSERT_TRUE(folded);
  EXPECT_EQ(text(*folded->values[0]), "a+b");
  EXPECT_EQ(calls, 2u);

  // The holder could not serve past the frontier and answered whole: the reduction is told so.
  Attempt whole(three, slot, ballot(4, 2), {bytes("k")}, identity_change(), merge, genesis);
  prepared(whole);
  EXPECT_FALSE(whole.fetched(whole.wanted()[0].id, bytes("a")));
  ASSERT_EQ(whole.wanted().size(), 1u);
  const auto taken = whole.fetched(whole.wanted()[0].id, bytes("a+b"), false);
  ASSERT_TRUE(taken);
  EXPECT_EQ(text(*taken->values[0]), "a+b");
}

// A reduction that asks again for an answer it was given refuses the attempt, rather than
// fetching for ever.
TEST(ValueLess, AReductionAskingTwiceForOneAnswerRefuses) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  const Reduce greedy = [](const NameState&, std::span<const NameState>) { return Reduced{std::nullopt, {{0, bytes("s")}}}; };
  Attempt attempt(three, slot, ballot(2, 2), {bytes("k")}, identity_change(), greedy, genesis);
  ASSERT_TRUE(attempt.value_less());
  for (const auto& at : three.nodes) attempt.on_prepare(at, acceptors.prepare(at, node(2), attempt.prepare()));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::fetching);
  EXPECT_FALSE(attempt.fetched(attempt.wanted()[0].id, bytes("a")));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::fetching);
  EXPECT_FALSE(attempt.fetched(attempt.wanted()[0].id, bytes("past s")));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_FALSE(attempt.why().empty());
}

// A change appending '+', returning the delta as well as the whole value.
Change append_with_delta() {
  return [](std::span<const std::optional<Bytes>> current) {
    auto value = current[0].value_or(Bytes{});
    value.push_back('+');
    return Changed{{value}, {}, {Bytes{'+'}}};
  };
}

// Deltas (the design's "Value-less prepare and deltas", part 4): a delta goes to an acceptor
// that answered holding its base, and (part 5) to one not heard from, which asks whole if it
// lacks the base; one that answered behind is sent the whole value. Every acceptor ends with
// the same value.
TEST(Deltas, ADeltaGoesOnlyWhereItsBaseIsHeld) {
  Acceptors acceptors;
  Attempt write(three, slot, ballot(1, 1), {bytes("k")}, put("a"), {}, genesis);
  drive(acceptors, write, node(1), {}, {node(1), node(2)});
  ASSERT_EQ(write.phase(), Attempt::Phase::committed);
  Attempt attempt(three, slot, ballot(2, 1), {bytes("k")}, append_with_delta(), {}, genesis);
  EXPECT_FALSE(attempt.on_prepare(node(1), acceptors.prepare(node(1), node(1), attempt.prepare())));
  const auto accept = attempt.on_prepare(node(3), acceptors.prepare(node(3), node(1), attempt.prepare()));
  ASSERT_TRUE(accept);
  EXPECT_EQ(text(*accept->values[0]), "a+");
  ASSERT_EQ(accept->deltas.size(), 1u);
  EXPECT_EQ(accept->bases[0], ballot(1, 1));
  const auto to_holder = attempt.accept_for(node(1), *accept);
  ASSERT_EQ(to_holder.deltas.size(), 1u);
  EXPECT_TRUE(to_holder.deltas[0]);
  EXPECT_FALSE(to_holder.values[0]);
  // Answered behind the base: whole.
  const auto whole = attempt.accept_for(node(3), *accept);
  EXPECT_TRUE(whole.deltas.empty());
  EXPECT_EQ(text(*whole.values[0]), "a+");
  // Not heard from: the delta, with the base's ballot and summary.
  const auto unheard = attempt.accept_for(node(2), *accept);
  ASSERT_EQ(unheard.deltas.size(), 1u);
  EXPECT_TRUE(unheard.deltas[0]);
  EXPECT_EQ(unheard.summaries.size(), 1u);
  for (const auto& at : three.nodes) EXPECT_FALSE(attempt.on_accept(at, acceptors.accept(at, node(1), attempt.accept_for(at, *accept))));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
  for (const auto& at : three.nodes) EXPECT_EQ(text(*acceptors.held[at]["k"].value), "a+");
}

// The rule: a delta whose base is not held here asks for the name whole and keeps nothing; a
// delta on the base is given to the store; an accept already kept at its ballot (resent, or
// replayed after recovery) is answered as taken before the store is asked (the design's
// contract point 2), so its delta is never applied twice.
TEST(Deltas, TheRuleAsksWholeOffTheBaseAndNeverAppliesADeltaTwice) {
  const SlotState served{three, std::nullopt, Ballot{}};
  const Held at_base{served, {}, {bytes("k")}, {AcceptorState{ballot(1, 1), ballot(1, 1), bytes("a"), ballot(1, 1), {}, true}}};
  Accept accept{three, std::nullopt, slot, ballot(2, 1), {bytes("k")}, {std::nullopt}, {ballot(2, 1)}, {}, {}, {Bytes{'+'}}, {ballot(1, 1)}};
  const auto applied = on_accept(node(1), node(1), accept, at_base, genesis);
  EXPECT_TRUE(applied.answer.need_whole.empty());
  ASSERT_TRUE(applied.keep);
  ASSERT_TRUE(applied.keep->states[0].delta);
  EXPECT_EQ(applied.keep->states[0].base, ballot(1, 1));
  EXPECT_EQ(applied.keep->states[0].accepted, ballot(2, 1));
  EXPECT_FALSE(applied.keep->states[0].value);
  EXPECT_TRUE(applied.keep->states[0].has_value);

  accept.bases[0] = ballot(1, 2);
  const auto off_base = on_accept(node(1), node(1), accept, at_base, genesis);
  EXPECT_EQ(off_base.answer.need_whole, std::vector<size_t>{0});
  EXPECT_FALSE(off_base.answer.refused);
  EXPECT_FALSE(off_base.keep);

  accept.bases[0] = ballot(1, 1);
  const Held kept_already{served, {}, {bytes("k")}, {AcceptorState{ballot(2, 1), ballot(2, 1), bytes("a+"), ballot(2, 1), {}, true}}};
  const auto replayed = on_accept(node(1), node(1), accept, kept_already, genesis);
  EXPECT_TRUE(replayed.answer.need_whole.empty());
  EXPECT_FALSE(replayed.answer.refused);
  EXPECT_FALSE(replayed.keep);

  // The base's ballot with another summary (a merge write outside agreement) is another
  // value: asked for whole.
  Accept merged = accept;
  merged.summaries = {bytes("another state")};
  EXPECT_EQ(on_accept(node(1), node(1), merged, at_base, genesis).answer.need_whole, std::vector<size_t>{0});

  // Both whole and a delta for one name is not an accept Dannan makes.
  accept.values[0] = bytes("a+");
  EXPECT_TRUE(on_accept(node(1), node(1), accept, at_base, genesis).answer.refused);
}

// An acceptor that needs a name whole is sent the accept again with it whole, and then
// counts; one that asks whole again for what it was sent whole counts as refusing.
TEST(Deltas, NeedWholeIsAnsweredWithTheNameWhole) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  Attempt attempt(three, slot, ballot(2, 1), {bytes("k")}, append_with_delta(), {}, genesis);
  std::optional<Accept> accept;
  for (const auto& at : three.nodes)
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, node(1), attempt.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  const auto again = attempt.on_accept(node(1), AcceptAnswer{std::nullopt, {0}});
  ASSERT_TRUE(again);
  EXPECT_TRUE(again->deltas.empty());
  EXPECT_EQ(text(*again->values[0]), "a+");
  EXPECT_TRUE(attempt.accepted().empty());
  // Whole now, and asked whole again: refused.
  EXPECT_FALSE(attempt.on_accept(node(1), AcceptAnswer{std::nullopt, {0}}));
  EXPECT_EQ(attempt.refused(), std::vector<identity::NodeId>{node(1)});
  // The others take the delta, and commit it.
  for (const auto& at : {node(2), node(3)}) EXPECT_FALSE(attempt.on_accept(at, acceptors.accept(at, node(1), attempt.accept_for(at, *accept))));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
}

// The ballot only (Kvasir's "already held"): a value the change leaves as it is goes to an
// acceptor holding it as the ballot alone, and that acceptor keeps its value at the new ballot.
TEST(Held, AnUnchangedValueGoesAsTheBallotOnlyToItsHolders) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  Attempt read(three, slot, ballot(2, 2), {bytes("k")}, identity_change(), {}, genesis);
  std::optional<Accept> accept;
  for (const auto& at : three.nodes)
    if (auto next = read.on_prepare(at, acceptors.prepare(at, node(2), read.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  const auto to_holder = read.accept_for(node(1), *accept);
  ASSERT_EQ(to_holder.held.size(), 1u);
  EXPECT_EQ(to_holder.held[0], 1);
  EXPECT_EQ(to_holder.bases[0], ballot(1, 1));
  EXPECT_FALSE(to_holder.values[0]);
  for (const auto& at : three.nodes) read.on_accept(at, acceptors.accept(at, node(2), read.accept_for(at, *accept)));
  EXPECT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "v");
  for (const auto& at : three.nodes) {
    EXPECT_EQ(acceptors.held[at]["k"].accepted, ballot(2, 2));
    EXPECT_EQ(text(*acceptors.held[at]["k"].value), "v");
  }
  // An acceptor that no longer holds the base asks for the name whole.
  const SlotState served{three, std::nullopt, Ballot{}};
  const Held moved_on{served, {}, {bytes("k")}, {AcceptorState{ballot(3, 3), ballot(3, 3), bytes("x"), ballot(3, 3), {}, true}}};
  Accept stale = to_holder;
  stale.ballot = ballot(4, 2);
  EXPECT_EQ(on_accept(node(1), node(2), stale, moved_on, genesis).answer.need_whole, std::vector<size_t>{0});
}

// A transfer goes value-less too: the bases are fetched, an acceptor already holding a name
// (a new one caught up by the store's own means, Kvasir's ranges) is sent its ballot only,
// and one lacking it the whole value.
TEST(Held, ATransferFetchesItsBasesAndSendsTheBallotOnlyToAcceptorsHoldingThem) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("a")}, put("va")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {bytes("b")}, put("vb")).phase(), Attempt::Phase::committed);
  // Node 4 caught up with "a" beforehand.
  acceptors.held[node(4)]["a"] = acceptors.held[node(1)]["a"];
  const auto four = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2);
  auto moving = Attempt::transfer(three, four, slot, ballot(3, 1));
  ASSERT_TRUE(moving.value_less());
  // Node 4 promises among the first, so its answer counts; node 3's is past enough.
  for (const auto& at : {node(4), node(1), node(2), node(3)}) {
    const auto answer = acceptors.prepare(at, node(1), moving.prepare());
    for (const auto& state : answer.states) EXPECT_FALSE(state.value);
    moving.on_prepare(at, answer);
  }
  ASSERT_EQ(moving.phase(), Attempt::Phase::fetching);
  ASSERT_EQ(moving.wanted().size(), 2u);
  std::optional<Accept> accept;
  // A copy: each fetch takes its entry out of wanted().
  const auto wanted_now = moving.wanted();
  for (const auto& wanted : wanted_now)
    if (auto next = moving.fetched(wanted.id, bytes(text(wanted.key) == "a" ? "va" : "vb"))) accept = next;
  ASSERT_TRUE(accept);
  ASSERT_EQ(accept->names.size(), 2u);
  const auto to_new = moving.accept_for(node(4), *accept);
  ASSERT_EQ(to_new.held.size(), 2u);
  EXPECT_EQ(to_new.held[0], 1);  // "a": held already
  EXPECT_EQ(to_new.held[1], 0);  // "b": whole
  EXPECT_EQ(text(*to_new.values[1]), "vb");
  const auto to_old = moving.accept_for(node(1), *accept);
  EXPECT_EQ(to_old.held, (std::vector<uint8_t>{1, 1}));
  for (const auto& at : moving.recipients()) moving.on_accept(at, acceptors.accept(at, node(1), moving.accept_for(at, *accept)));
  EXPECT_EQ(moving.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*acceptors.held[node(4)]["a"].value), "va");
  EXPECT_EQ(text(*acceptors.held[node(4)]["b"].value), "vb");
  EXPECT_EQ(acceptors.held[node(4)]["a"].accepted, ballot(3, 1));
}

// The value-less change (part 6): the change sees each name's base, never its value, and
// returns a delta; no value is fetched or sent, and the acceptors apply the delta in place.
TEST(ValueLessChange, CommitsADeltaWithNoValueAnywhere) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  std::vector<Base> seen;
  const DeltaChange plus = [&seen](std::span<const Base> bases) {
    seen.assign(bases.begin(), bases.end());
    return Deltas{{Bytes{'+'}}, bytes("ok")};
  };
  auto attempt = Attempt::deltas(three, slot, ballot(2, 1), {bytes("k")}, plus, genesis, node(1));
  EXPECT_FALSE(attempt.prepare().values);
  std::optional<Accept> accept;
  for (const auto& at : three.nodes)
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, node(1), attempt.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  EXPECT_TRUE(attempt.wanted().empty());
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].ballot, ballot(1, 1));
  EXPECT_TRUE(seen[0].has_value);
  EXPECT_TRUE(seen[0].local);
  EXPECT_FALSE(accept->values[0]);
  ASSERT_TRUE(accept->deltas[0]);
  EXPECT_EQ(attempt.accept_for(node(3), *accept).deltas, accept->deltas);
  for (const auto& at : three.nodes) attempt.on_accept(at, acceptors.accept(at, node(1), *accept));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(attempt.result()), "ok");
  for (const auto& at : three.nodes) EXPECT_EQ(text(*acceptors.held[at]["k"].value), "a+");
}

// A value-less read: no delta, and every promiser at the base, so that state is chosen
// already. It commits with no accept, and nothing changes at any acceptor.
TEST(ValueLessChange, AReadWhosePromisersAgreeCommitsWithNoAccept) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  const DeltaChange none = [](std::span<const Base> bases) { return Deltas{std::vector<std::optional<Bytes>>(bases.size()), bytes("read")}; };
  auto read = Attempt::deltas(three, slot, ballot(2, 2), {bytes("k")}, none, genesis, node(2));
  for (const auto& at : three.nodes) EXPECT_FALSE(read.on_prepare(at, acceptors.prepare(at, node(2), read.prepare())));
  EXPECT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_TRUE(read.read_only());
  EXPECT_EQ(read.changed_at()[0], ballot(1, 1));
  for (const auto& at : three.nodes) EXPECT_EQ(acceptors.held[at]["k"].accepted, ballot(1, 1));

  // One promiser behind: not chosen by this majority, so the ballot only goes out.
  Attempt write(three, slot, ballot(3, 1), {bytes("k")}, put("b"), {}, genesis);
  drive(acceptors, write, node(1), {}, {node(1), node(2)});
  auto behind = Attempt::deltas(three, slot, ballot(4, 2), {bytes("k")}, none, genesis, node(2));
  EXPECT_FALSE(behind.on_prepare(node(2), acceptors.prepare(node(2), node(2), behind.prepare())));
  const auto accept = behind.on_prepare(node(3), acceptors.prepare(node(3), node(2), behind.prepare()));
  ASSERT_TRUE(accept);
  EXPECT_FALSE(behind.read_only());
  ASSERT_EQ(accept->held.size(), 1u);
  EXPECT_EQ(accept->held[0], 1);
  EXPECT_EQ(accept->bases[0], ballot(3, 1));
}

// The owner declines (its base not local, or moved under its lock): nothing is sent, and the
// attempt ends, "declined".
TEST(ValueLessChange, ADeclinedChangeEndsAtOnce) {
  Acceptors acceptors;
  const DeltaChange decline = [](std::span<const Base>) { return Deltas{{}, {}, true}; };
  auto attempt = Attempt::deltas(three, slot, ballot(1, 1), {bytes("k")}, decline, genesis, node(1));
  for (const auto& at : three.nodes) EXPECT_FALSE(attempt.on_prepare(at, acceptors.prepare(at, node(1), attempt.prepare())));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(attempt.declined());
  EXPECT_EQ(attempt.why(), "declined");
  EXPECT_FALSE(attempt.accept());
}

// An acceptor lacking the base needs the name whole, which a value-less change does not carry:
// it is named and not counted, and is sent nothing more.
TEST(ValueLessChange, AnAcceptorNeedingANameWholeIsNamedNotResent) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  const DeltaChange plus = [](std::span<const Base>) { return Deltas{{Bytes{'+'}}, {}}; };
  auto attempt = Attempt::deltas(three, slot, ballot(2, 1), {bytes("k")}, plus, genesis, node(1));
  for (const auto& at : three.nodes) attempt.on_prepare(at, acceptors.prepare(at, node(1), attempt.prepare()));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::accepting);
  EXPECT_FALSE(attempt.on_accept(node(3), AcceptAnswer{std::nullopt, {0}}));
  EXPECT_EQ(attempt.need_whole(), std::vector<identity::NodeId>{node(3)});
  EXPECT_EQ(attempt.refused(), std::vector<identity::NodeId>{node(3)});
  attempt.on_accept(node(1), AcceptAnswer{});
  attempt.on_accept(node(2), AcceptAnswer{});
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed);
}

// A retry that finds this proposer's own earlier accept newest commits it as it stands, the
// ballot only: the delta is never applied twice.
TEST(ValueLessChange, ARetryAfterAPartialAcceptNeverAppliesItsDeltaTwice) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  size_t calls = 0;
  const DeltaChange plus = [&calls](std::span<const Base>) {
    ++calls;
    return Deltas{{Bytes{'+'}}, bytes("first")};
  };
  auto first = Attempt::deltas(three, slot, ballot(2, 1), {bytes("k")}, plus, genesis, node(1));
  drive(acceptors, first, node(1), {}, {node(1)});
  EXPECT_NE(first.phase(), Attempt::Phase::committed);
  auto retry = Attempt::deltas(three, slot, ballot(3, 1), {bytes("k")}, plus, genesis, node(1));
  retry.own({{ballot(2, 1), bytes("first")}});
  std::optional<Accept> accept;
  for (const auto& at : {node(1), node(2)})
    if (auto next = retry.on_prepare(at, acceptors.prepare(at, node(1), retry.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  EXPECT_EQ(calls, 1u);
  EXPECT_FALSE(accept->deltas[0]);
  EXPECT_EQ(accept->held[0], 1);
  EXPECT_EQ(text(retry.result()), "first");
}

// A minority answers: nothing commits.
TEST(Agreement, AMinorityCommitsNothing) {
  Acceptors acceptors;
  Attempt attempt(three, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, genesis);
  EXPECT_FALSE(attempt.on_prepare(node(1), acceptors.prepare(node(1), node(1), attempt.prepare())));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::preparing);
  // A repeat from the same replica does not make a majority.
  EXPECT_FALSE(attempt.on_prepare(node(1), acceptors.prepare(node(1), node(1), attempt.prepare())));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::preparing);
}

// The gap found in building reconfiguration (the design's "Reconfiguration: the gap ... and
// the fix"). A transfer recorded at one node of each set did not commit. A proposer
// that takes the new set from that node's hint must not commit on nodes that never heard of
// the slot, nor go on past the unfinished transfer; the old set meanwhile commits, and the
// transfer, once finished, carries what it committed.
TEST(Reconfiguration, AnUnfinishedTransferIsNeitherTakenFromItsHintNorLost) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(4), node(5), node(6)}, 2);
  auto partial = Attempt::transfer(three, next, slot, ballot(2, 4));
  drive(acceptors, partial, node(4), {node(1), node(2), node(4), node(5)}, {node(1), node(4)});
  EXPECT_EQ(partial.phase(), Attempt::Phase::accepting);
  // A joining node is sent it only once the old set has taken it; a proposer of an older build sent it at once.
  EXPECT_FALSE(acceptors.slots[node(4)].served);
  acceptors.slots[node(4)] = SlotState{next, three, ballot(2, 4)};

  // On the hint, a majority of the new set that never heard of the slot: refused.
  Attempt hinted(next, slot, ballot(3, 5), {bytes("k")}, put("lost"), {}, genesis);
  drive(acceptors, hinted, node(5), {node(5), node(6)});
  EXPECT_EQ(hinted.phase(), Attempt::Phase::refused);
  EXPECT_FALSE(hinted.unfinished());
  // A majority that includes the pending node: refused, naming the transfer to finish.
  Attempt pending(next, slot, ballot(4, 5), {bytes("k")}, put("lost"), {}, genesis);
  drive(acceptors, pending, node(5), {node(4), node(5)});
  EXPECT_EQ(pending.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(pending.unfinished());
  EXPECT_EQ(*pending.unfinished(), three);

  // The old set still commits on the majority the transfer did not move.
  Attempt old_side(three, slot, ballot(5, 3), {bytes("k")}, put("w"), {}, genesis);
  drive(acceptors, old_side, node(3), {node(2), node(3)}, {node(2), node(3)});
  ASSERT_EQ(old_side.phase(), Attempt::Phase::committed);

  // Finished, the transfer carries the old set's last commit, and the old set is refused.
  const auto finished = move(acceptors, three, next, node(5), ballot(6, 5));
  ASSERT_EQ(finished.phase(), Attempt::Phase::committed);
  const auto read = run(acceptors, next, node(6), ballot(7, 6), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "w");
  const auto stale = run(acceptors, three, node(2), ballot(8, 2), {bytes("k")}, put("stale"));
  EXPECT_EQ(stale.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(stale.serving());
  EXPECT_EQ(*stale.serving(), next);
}

// What an attempt learns of a move out of its own set that is not known to be committed: the newest
// target told, whatever ended the attempt, until a settled record or its own majority says otherwise.
TEST(Reconfiguration, AnAttemptSaysWhereItsOwnSetIsMoving) {
  const auto next = ReplicaSet::of({node(4), node(5), node(6)}, 2);
  const auto newer = ReplicaSet::of({node(5), node(6), node(7)}, 3);
  const auto refusing = [](const ReplicaSet& to, std::optional<ReplicaSet> from) {
    PrepareAnswer out;
    out.refused = Refusal{"moving", std::nullopt, to, std::move(from)};
    return out;
  };
  const auto attempt = [] { return Attempt(three, slot, ballot(5, 1), {bytes("k")}, put("v"), {}, genesis); };

  auto one = attempt();
  EXPECT_FALSE(one.moving());
  EXPECT_FALSE(one.on_prepare(node(1), refusing(next, three)));
  EXPECT_EQ(one.phase(), Attempt::Phase::preparing);
  EXPECT_EQ(one.moving(), next);
  // The newest of two, and an older one told later changes nothing.
  EXPECT_FALSE(one.on_prepare(node(2), refusing(newer, three)));
  EXPECT_EQ(one.phase(), Attempt::Phase::refused);
  EXPECT_EQ(one.moving(), newer);
  auto reversed = attempt();
  EXPECT_FALSE(reversed.on_prepare(node(1), refusing(newer, three)));
  EXPECT_FALSE(reversed.on_prepare(node(2), refusing(next, three)));
  EXPECT_EQ(reversed.moving(), newer);

  // A move between two other sets is not this set's.
  auto others = attempt();
  EXPECT_FALSE(others.on_prepare(node(1), refusing(newer, next)));
  EXPECT_FALSE(others.moving());

  // A settled record of it: the slot is served elsewhere, and there is nothing to finish.
  auto settled = attempt();
  EXPECT_FALSE(settled.on_prepare(node(1), refusing(next, three)));
  EXPECT_FALSE(settled.on_prepare(node(2), refusing(next, std::nullopt)));
  EXPECT_EQ(settled.phase(), Attempt::Phase::refused);
  EXPECT_EQ(settled.serving(), next);
  EXPECT_FALSE(settled.moving());

  // A majority of its own set promised all the same: it goes on.
  Acceptors acceptors;
  auto enough = attempt();
  EXPECT_FALSE(enough.on_prepare(node(1), refusing(next, three)));
  EXPECT_FALSE(enough.on_prepare(node(2), acceptors.prepare(node(2), node(1), enough.prepare())));
  EXPECT_TRUE(enough.on_prepare(node(3), acceptors.prepare(node(3), node(1), enough.prepare())));
  EXPECT_FALSE(enough.moving());
}

// After a committed transfer, a proposer naming the old set is refused and told the new
// one; a name never written in the slot is found on the new set, not the old; and every
// name the old set held is carried.
TEST(Reconfiguration, ATransferMovesEveryNameAndRefusesTheOldSet) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("a"), bytes("b")}, put("x")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  const auto moved = move(acceptors, three, next, node(2), ballot(2, 2));
  ASSERT_EQ(moved.phase(), Attempt::Phase::committed);
  EXPECT_EQ(moved.names(), (std::vector<Name>{bytes("a"), bytes("b")}));
  for (const auto& at : next.nodes) {
    EXPECT_EQ(acceptors.slots[at].served, next);
    EXPECT_FALSE(acceptors.slots[at].pending_from);
  }
  const auto fresh_old = run(acceptors, three, node(1), ballot(3, 1), {bytes("fresh")}, put("old"));
  EXPECT_EQ(fresh_old.phase(), Attempt::Phase::refused);
  EXPECT_EQ(fresh_old.serving(), next);
  ASSERT_EQ(run(acceptors, next, node(4), ballot(4, 4), {bytes("fresh")}, put("new")).phase(), Attempt::Phase::committed);
  const auto read = run(acceptors, next, node(4), ballot(5, 4), {bytes("a"), bytes("b"), bytes("fresh")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "x");
  EXPECT_EQ(text(*read.values()[1]), "x");
  EXPECT_EQ(text(*read.values()[2]), "new");
}

// A name is bytes, whatever they are: a move carries one of 0x80 or more where char is signed (x86-64 Linux,
// any Mac) as where it is not (arm64 Linux). The gate runs the suite with -fsigned-char to see the first.
TEST(Reconfiguration, ATransferCarriesANameOfAnyBytes) {
  Acceptors acceptors;
  std::vector<Name> names;
  for (int byte = 0; byte < 256; ++byte) names.push_back(Name{static_cast<uint8_t>(byte)});
  names.push_back(Name{'a', 0x80, 'b'});
  names.push_back(Name{0xC3, 0xA9});
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), names, put("x")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  ASSERT_EQ(move(acceptors, three, next, node(2), ballot(2, 2)).phase(), Attempt::Phase::committed);
  const auto read = run(acceptors, next, node(4), ballot(3, 4), names, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  for (size_t i = 0; i < names.size(); ++i) {
    ASSERT_TRUE(read.values()[i]) << "lost by the move: name " << i;
    EXPECT_EQ(text(*read.values()[i]), "x") << i;
  }
}

// A committed move made again, by a proposer that did not hear it was: what was written since is on
// the new set alone, here on its two joining nodes, and the move made again keeps it.
TEST(Reconfiguration, AMoveMadeAgainKeepsAWriteOnlyTheJoiningNodesHold) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("old")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(3), node(4), node(5)}, 2);
  ASSERT_EQ(move(acceptors, three, next, node(3), ballot(2, 3)).phase(), Attempt::Phase::committed);
  Attempt write(next, slot, ballot(3, 4), {bytes("k")}, put("new"), {}, genesis);
  ASSERT_EQ(drive(acceptors, write, node(4), {node(4), node(5)}, {node(4), node(5)}).phase(), Attempt::Phase::committed);
  auto again = Attempt::transfer(three, next, slot, ballot(4, 3));
  drive(acceptors, again, node(3), {node(1), node(2), node(4), node(5)});
  ASSERT_EQ(again.phase(), Attempt::Phase::committed) << again.why();
  ASSERT_EQ(again.values().size(), 1u);
  EXPECT_EQ(text(*again.values()[0]), "new");
}

// A member of the old set that missed a finished move makes it again. The new set has forgotten a name
// since, and the straggler's own answer must not bring it back. While no promiser knows the move to be
// settled, nothing can have been forgotten, and the old set's answers count.
TEST(Reconfiguration, AFinishedMoveMadeAgainTakesNothingFromAStraggler) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("gone"), bytes("k")}, put("old")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  const std::vector<identity::NodeId> reached{node(2), node(3), node(4)};
  auto moving = Attempt::transfer(three, next, slot, ballot(2, 2));
  ASSERT_EQ(drive(acceptors, moving, node(2), reached, reached).phase(), Attempt::Phase::committed) << moving.why();

  auto unsettled = Attempt::transfer(three, next, slot, ballot(3, 1));
  Acceptors copy = acceptors;
  ASSERT_EQ(drive(copy, unsettled, node(1)).phase(), Attempt::Phase::committed) << unsettled.why();
  EXPECT_EQ(unsettled.names(), (std::vector<Name>{bytes("gone"), bytes("k")}));

  for (const auto& at : reached) {
    ASSERT_FALSE(acceptors.settle(at, node(2), Settle{three, next, slot, ballot(2, 2)}).refused);
    acceptors.held[at].erase("gone");
  }
  ASSERT_EQ(run(acceptors, next, node(2), ballot(4, 2), {bytes("k")}, put("new")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(acceptors.slots[node(1)].served, three);

  auto again = Attempt::transfer(three, next, slot, ballot(5, 1));
  ASSERT_EQ(drive(acceptors, again, node(1)).phase(), Attempt::Phase::committed) << again.why();
  EXPECT_EQ(again.names(), (std::vector<Name>{bytes("k")})) << "the move carried a name the new set has forgotten";
  ASSERT_FALSE(again.values().empty());
  EXPECT_EQ(text(*again.values().back()), "new");
}

// The same of a member the move left out that took the move's accept and missed its settle: it has the new
// set recorded, but is not in it, and never hears what that set forgets.
TEST(Reconfiguration, AFinishedMoveMadeAgainTakesNothingFromANodeItLeftOut) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("gone"), bytes("k")}, put("old")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  auto moving = Attempt::transfer(three, next, slot, ballot(2, 2));
  ASSERT_EQ(drive(acceptors, moving, node(2)).phase(), Attempt::Phase::committed) << moving.why();
  ASSERT_EQ(acceptors.slots[node(1)].served, next);
  for (const auto& at : next.nodes) {
    ASSERT_FALSE(acceptors.settle(at, node(2), Settle{three, next, slot, ballot(2, 2)}).refused);
    acceptors.held[at].erase("gone");
  }
  ASSERT_EQ(run(acceptors, next, node(2), ballot(4, 2), {bytes("k")}, put("new")).phase(), Attempt::Phase::committed);

  auto again = Attempt::transfer(three, next, slot, ballot(5, 1));
  ASSERT_EQ(drive(acceptors, again, node(1)).phase(), Attempt::Phase::committed) << again.why();
  EXPECT_EQ(again.names(), (std::vector<Name>{bytes("k")})) << "the move carried a name the new set has forgotten";
  ASSERT_FALSE(again.values().empty());
  EXPECT_EQ(text(*again.values().back()), "new");
}

// A node that a move leaves out keeps its values as the old set's: they answer that move made again, and
// count for nothing once the node is back in a later set.
TEST(Reconfiguration, ANodeAMoveLeavesOutKeepsItsStatesAsTheOldSets) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  auto moving = Attempt::transfer(three, next, slot, ballot(2, 2));
  ASSERT_EQ(drive(acceptors, moving, node(2)).phase(), Attempt::Phase::committed) << moving.why();
  EXPECT_EQ(acceptors.held[node(1)]["k"].set_version, 1u);
  for (const auto& at : next.nodes) EXPECT_EQ(acceptors.held[at]["k"].set_version, 2u);

  const auto again = acceptors.prepare(node(1), node(3), Prepare{three, next, slot, ballot(3, 3), {}, true});
  ASSERT_FALSE(again.refused) << again.refused->why;
  ASSERT_EQ(again.names, (std::vector<Name>{bytes("k")}));
  EXPECT_EQ(again.states.at(0).accepted, ballot(2, 2));

  ASSERT_FALSE(acceptors.settle(node(1), node(2), Settle{three, next, slot, ballot(2, 2)}).refused);
  const auto back = ReplicaSet::of({node(1), node(2), node(3)}, 3);
  const auto joining = acceptors.prepare(node(1), node(2), Prepare{next, back, slot, ballot(4, 2), {}, true});
  ASSERT_FALSE(joining.refused) << joining.refused->why;
  EXPECT_TRUE(joining.names.empty()) << "what it held when it left may have been forgotten since";
}

// A joining node whose promise came late is sent the ballot only, as if it held the value. It asks for the
// value whole, perhaps after the move has committed without it, and is sent it then too: nothing else would.
TEST(Reconfiguration, AJoiningNodeThatAsksWholeAfterTheCommitIsSentTheValue) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  auto moving = Attempt::transfer(three, ReplicaSet::of({node(3), node(4), node(5)}, 2), slot, ballot(2, 1));
  std::optional<Accept> accept;
  for (const auto& at : {node(1), node(2), node(3), node(4)})
    if (auto next = moving.on_prepare(at, acceptors.prepare(at, node(1), moving.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  const auto taken = [&](const identity::NodeId& at) { return acceptors.accept(at, node(1), moving.accept_for(at, *accept)); };
  for (const auto& at : moving.due()) EXPECT_FALSE(moving.on_accept(at, taken(at)));
  for (const auto& at : moving.due()) {
    if (at == node(5)) continue;
    EXPECT_FALSE(moving.on_accept(at, taken(at)));
  }
  ASSERT_EQ(moving.phase(), Attempt::Phase::committed) << moving.why();

  const auto late = taken(node(5));
  ASSERT_EQ(late.need_whole, (std::vector<size_t>{0}));
  const auto whole = moving.on_accept(node(5), late);
  ASSERT_TRUE(whole) << "the node is left without the value";
  EXPECT_FALSE(moving.on_accept(node(5), late)) << "sent whole once";
  EXPECT_EQ(moving.phase(), Attempt::Phase::committed);
  EXPECT_TRUE(moving.refused().empty());
  const auto kept = acceptors.accept(node(5), node(1), *whole);
  EXPECT_FALSE(kept.refused);
  EXPECT_TRUE(kept.need_whole.empty());
  EXPECT_FALSE(moving.on_accept(node(5), kept));
  EXPECT_EQ(moving.accepted().size(), 5u);
  ASSERT_TRUE(acceptors.held[node(5)]["k"].value);
  EXPECT_EQ(text(*acceptors.held[node(5)]["k"].value), "v");
}

// The old set's members are sent a move's accept first, and its joining nodes once a majority of the
// old set has taken it, each once; a plain change's goes to all at once.
TEST(Reconfiguration, AMovesAcceptReachesTheJoiningNodesOnceTheOldSetHasTakenIt) {
  using Nodes = std::vector<identity::NodeId>;
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  auto moving = Attempt::transfer(three, ReplicaSet::of({node(3), node(4), node(5)}, 2), slot, ballot(2, 1));
  EXPECT_TRUE(moving.due().empty()) << "no accept yet";
  std::optional<Accept> accept;
  for (const auto& at : moving.recipients())
    if (auto next = moving.on_prepare(at, acceptors.prepare(at, node(1), moving.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  EXPECT_EQ(moving.due(), (Nodes{node(1), node(2), node(3)}));
  moving.on_accept(node(1), acceptors.accept(node(1), node(1), *accept));
  EXPECT_TRUE(moving.due().empty()) << "one of the old set's three is no majority";
  moving.on_accept(node(3), acceptors.accept(node(3), node(1), *accept));
  EXPECT_EQ(moving.due(), (Nodes{node(4), node(5)}));
  EXPECT_TRUE(moving.due().empty()) << "each is named once";
  moving.on_accept(node(4), acceptors.accept(node(4), node(1), *accept));
  EXPECT_EQ(moving.phase(), Attempt::Phase::committed);

  // Refused by the old set: no joining node is ever sent it.
  auto refused = Attempt::transfer(three, ReplicaSet::of({node(4), node(5), node(6)}, 2), slot, ballot(1, 3));
  for (const auto& at : {node(4), node(5)}) refused.on_prepare(at, PrepareAnswer{});
  for (const auto& at : {node(1), node(2)}) refused.on_prepare(at, PrepareAnswer{});
  ASSERT_EQ(refused.phase(), Attempt::Phase::accepting) << refused.why();
  EXPECT_EQ(refused.due(), (Nodes{node(1), node(2), node(3)}));
  AcceptAnswer no;
  no.refused = Refusal{"a higher ballot is promised", ballot(9, 2), std::nullopt, std::nullopt};
  refused.on_accept(node(1), no);
  refused.on_accept(node(2), no);
  EXPECT_EQ(refused.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(refused.due().empty());
}

// What an acceptor accepted under an older set than it is asked about, it answers as never accepted;
// its promise counts, and what it holds is kept as it was. Under the set asked about, or a newer one,
// it is answered.
TEST(Reconfiguration, AStateOfAnOlderSetIsAnsweredAsNeverAccepted) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  EXPECT_EQ(acceptors.held[node(1)]["k"].set_version, 1u);
  const auto later = ReplicaSet::of({node(1), node(4), node(5)}, 3);
  const auto plain = acceptors.prepare(node(1), node(4), Prepare{later, std::nullopt, slot, ballot(2, 4), {bytes("k")}, true});
  ASSERT_FALSE(plain.refused) << plain.refused->why;
  ASSERT_EQ(plain.states.size(), 1u);
  EXPECT_EQ(plain.states[0], NameState{});
  EXPECT_EQ(acceptors.held[node(1)]["k"].promised, ballot(2, 4));
  EXPECT_EQ(acceptors.held[node(1)]["k"].accepted, ballot(1, 1));
  // Joining again: a move names nothing of it.
  const auto left = ReplicaSet::of({node(4), node(5), node(6)}, 3);
  const auto back = ReplicaSet::of({node(1), node(4), node(5)}, 4);
  const auto joining = acceptors.prepare(node(1), node(4), Prepare{left, back, slot, ballot(3, 4), {}, true});
  ASSERT_FALSE(joining.refused) << joining.refused->why;
  EXPECT_TRUE(joining.names.empty());
  EXPECT_TRUE(joining.states.empty());
  // Node 2 is asked under the set it accepted in.
  const auto same = acceptors.prepare(node(2), node(1), Prepare{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, true});
  ASSERT_FALSE(same.refused) << same.refused->why;
  EXPECT_EQ(same.states.at(0).accepted, ballot(1, 1));
}

// A store that merges is told when the value held no longer counts, and so must be replaced: the name may
// have been forgotten since. One that counts for the set the accept comes from may hold merge writes the
// accept does not carry, and is merged.
TEST(Reconfiguration, AnAcceptSaysWhenWhatIsHeldIsReplaced) {
  const auto later = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  const auto replaces = [](const ReplicaSet& set, std::optional<ReplicaSet> to, const ReplicaSet& recorded, bool tombstone = false) {
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = ballot(1, 1);
    if (!tombstone) state.value = bytes("held");
    state.has_value = !tombstone;
    state.set_version = three.version;
    Accept accept;
    accept.set = set;
    accept.to = std::move(to);
    accept.slot = slot;
    accept.ballot = ballot(2, 2);
    accept.names = {bytes("k")};
    accept.values = {bytes("new")};
    accept.changed_at = {ballot(2, 2)};
    const auto step = on_accept(node(1), node(2), accept, Held{SlotState{recorded, std::nullopt, {}}, {}, {bytes("k")}, {state}}, three);
    EXPECT_FALSE(step.answer.refused) << step.answer.refused->why;
    return step.keep && step.keep->states.at(0).replaces;
  };
  EXPECT_FALSE(replaces(three, std::nullopt, three)) << "a plain change in the set it was accepted under";
  EXPECT_FALSE(replaces(three, later, three)) << "the move itself, at a member of both sets";
  EXPECT_TRUE(replaces(later, std::nullopt, three)) << "a change in the newer set, at a member that missed the move";
  EXPECT_TRUE(replaces(later, std::nullopt, later)) << "a change in the newer set, of a name the move did not carry";
  EXPECT_TRUE(replaces(three, later, later)) << "a finished move made again, of a name it had not carried";
  EXPECT_FALSE(replaces(later, std::nullopt, three, true)) << "a tombstone is nothing to merge with";
}

// What `from` holds for `names`, as a driver sends it: with each value, or as headers.
Seed seed_from(Acceptors& acceptors, const identity::NodeId& from, const ReplicaSet& set, std::vector<Name> names, bool values) {
  Seed out{set, slot, std::move(names), {}};
  for (const auto& name : out.names) {
    const auto& held = acceptors.held[from][Acceptors::key(name)];
    out.states.push_back({held.accepted, values ? held.value : std::nullopt, held.changed_at, held.summary, held.value.has_value()});
  }
  return out;
}

// A node that is to join is sent headers and says which values it lacks; those sent with their values
// are kept as accepted under the set named, its record of the slot left alone; then it lacks none, and
// the move names what it holds.
TEST(Seeding, AJoiningNodeSaysWhatItLacksAndKeepsWhatItIsSent) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("a"), bytes("b")}, put("v")).phase(), Attempt::Phase::committed);
  const std::vector<Name> names{bytes("a"), bytes("b"), bytes("never")};
  const auto headers = seed_from(acceptors, node(1), three, names, false);
  const auto asked = acceptors.seed(node(4), node(1), headers);
  ASSERT_FALSE(asked.answer.refused) << asked.answer.refused->why;
  EXPECT_EQ(asked.answer.lacks, (std::vector<size_t>{0, 1})) << "a name never accepted is ignored";
  EXPECT_FALSE(asked.keep);

  const auto sent = acceptors.seed(node(4), node(1), seed_from(acceptors, node(1), three, {bytes("a"), bytes("b")}, true));
  ASSERT_FALSE(sent.answer.refused) << sent.answer.refused->why;
  EXPECT_TRUE(sent.answer.lacks.empty());
  const auto& kept = acceptors.held[node(4)]["a"];
  EXPECT_EQ(kept.accepted, ballot(1, 1));
  EXPECT_EQ(kept.promised, ballot(1, 1));
  EXPECT_EQ(kept.changed_at, ballot(1, 1));
  EXPECT_EQ(kept.set_version, three.version);
  EXPECT_EQ(text(kept.value.value()), "v");
  EXPECT_EQ(acceptors.slots[node(4)], SlotState{}) << "a seed records no set";

  const auto again = acceptors.seed(node(4), node(1), headers);
  EXPECT_TRUE(again.answer.lacks.empty());
  EXPECT_FALSE(again.keep);
  const auto joining = acceptors.prepare(node(4), node(1), Prepare{three, ReplicaSet::of({node(2), node(3), node(4)}, 2), slot, ballot(2, 1), {}, true});
  ASSERT_FALSE(joining.refused) << joining.refused->why;
  EXPECT_EQ(joining.names, (std::vector<Name>{bytes("a"), bytes("b")}));
}

// What counts here for the set named, at a higher ballot or the same one with the same summary, stays.
// The same ballot with another summary (a store that merged since) and a lower one are sent for, and a
// promise already given is never lowered.
TEST(Seeding, OnlyWhatIsOlderOrDiffersIsTaken) {
  Acceptors acceptors;
  const auto holding = [](Ballot accepted, const std::string& summary) {
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = accepted;
    state.value = bytes("mine");
    state.has_value = true;
    state.summary = bytes(summary);
    state.set_version = three.version;
    return state;
  };
  auto& held = acceptors.held[node(4)];
  held["higher"] = holding(ballot(5, 1), "s");
  held["lower"] = holding(ballot(2, 1), "s");
  held["lower"].promised = ballot(8, 2);
  held["merged"] = holding(ballot(3, 1), "other");
  held["same"] = holding(ballot(3, 1), "s");
  Seed seed{three, slot, {bytes("higher"), bytes("lower"), bytes("merged"), bytes("same")}, {}};
  for (size_t i = 0; i < seed.names.size(); ++i) seed.states.push_back({ballot(3, 1), std::nullopt, ballot(3, 1), bytes("s"), true});
  EXPECT_EQ(acceptors.seed(node(4), node(1), seed).answer.lacks, (std::vector<size_t>{1, 2}));
  for (auto& state : seed.states) state.value = bytes("theirs");
  const auto sent = acceptors.seed(node(4), node(1), seed);
  ASSERT_TRUE(sent.keep);
  EXPECT_EQ(sent.keep->names, (std::vector<Name>{bytes("lower"), bytes("merged")}));
  for (const auto& state : sent.keep->states) EXPECT_FALSE(state.replaces) << "what counts may hold merge writes";
  EXPECT_EQ(held["lower"].accepted, ballot(3, 1));
  EXPECT_EQ(held["lower"].promised, ballot(8, 2));
  EXPECT_EQ(text(held["lower"].value.value()), "theirs");
  EXPECT_EQ(text(held["higher"].value.value()), "mine");
  EXPECT_EQ(text(held["same"].value.value()), "mine");
}

// A tombstone needs no value, so its header is enough, and it replaces a value held at a lower ballot.
TEST(Seeding, ATombstoneIsKeptFromItsHeader) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  acceptors.seed(node(4), node(1), seed_from(acceptors, node(1), three, {bytes("k")}, true));
  ASSERT_TRUE(acceptors.held[node(4)]["k"].value);
  const Change absent = [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; };
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {bytes("k")}, absent).phase(), Attempt::Phase::committed);
  const auto sent = acceptors.seed(node(4), node(1), seed_from(acceptors, node(1), three, {bytes("k")}, false));
  EXPECT_TRUE(sent.answer.lacks.empty());
  EXPECT_EQ(acceptors.held[node(4)]["k"].accepted, ballot(2, 1));
  EXPECT_FALSE(acceptors.held[node(4)]["k"].value);
  EXPECT_FALSE(acceptors.seed(node(4), node(1), seed_from(acceptors, node(1), three, {bytes("k")}, false)).keep);
}

// A former member's own states count for nothing under a later set, however high their ballots, and its
// older record of the slot does not refuse the seed.
TEST(Seeding, AFormerMembersOlderStateIsReplaced) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(7, 1), {bytes("k")}, put("old")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(acceptors.slots[node(1)].served, three);
  const auto later = ReplicaSet::of({node(4), node(5), node(6)}, 3);
  const Seed seed{later, slot, {bytes("k")}, {{ballot(4, 4), bytes("new"), ballot(4, 4), {}, true}}};
  const auto sent = acceptors.seed(node(1), node(4), seed);
  ASSERT_FALSE(sent.answer.refused) << sent.answer.refused->why;
  ASSERT_TRUE(sent.keep);
  EXPECT_TRUE(sent.keep->states.at(0).replaces);
  const auto& kept = acceptors.held[node(1)]["k"];
  EXPECT_EQ(kept.accepted, ballot(4, 4));
  EXPECT_EQ(kept.promised, ballot(7, 1));
  EXPECT_EQ(kept.set_version, 3u);
  EXPECT_EQ(text(kept.value.value()), "new");
  EXPECT_EQ(acceptors.slots[node(1)].served, three);
}

// Refused, with nothing kept: a sender outside the set, a member of it, another set at the same version
// or a newer one, and counts that do not agree. A newer record says which set serves the slot.
TEST(Seeding, IsRefusedWhereItCouldReplaceWhatCounts) {
  Acceptors acceptors;
  const std::vector<NameState> states{{ballot(1, 1), bytes("v"), ballot(1, 1), {}, true}};
  const Seed seed{three, slot, {bytes("k")}, states};
  const auto refused = [&](const identity::NodeId& at, const identity::NodeId& from, const Seed& request) {
    const auto step = acceptors.seed(at, from, request);
    EXPECT_TRUE(step.answer.refused);
    EXPECT_TRUE(step.answer.lacks.empty());
    EXPECT_FALSE(step.keep);
    return step.answer.refused.value_or(Refusal{});
  };
  refused(node(4), node(5), seed);
  refused(node(2), node(1), seed);
  refused(node(4), node(1), Seed{three, slot, {bytes("k"), bytes("l")}, states});
  for (const uint64_t version : {uint64_t{1}, uint64_t{2}}) {
    const auto other = ReplicaSet::of({node(4), node(5), node(6)}, version);
    acceptors.slots[node(4)].served = other;
    EXPECT_EQ(refused(node(4), node(1), seed).serving, other);
  }
  // Recorded as served by the very set named: the node left it knowing where the slot went.
  acceptors.slots[node(4)].served = three;
  EXPECT_FALSE(acceptors.seed(node(4), node(1), seed).answer.refused);
  EXPECT_EQ(text(acceptors.held[node(4)]["k"].value.value()), "v");
}

// A name forgotten between the seeding and the move stays forgotten: the joining node's copy is not
// the old set's to vouch for, and counts for nothing once the node is a member.
TEST(Seeding, ANameForgottenBeforeTheMoveStaysForgotten) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("gone")}, put("v")).phase(), Attempt::Phase::committed);
  acceptors.seed(node(4), node(1), seed_from(acceptors, node(1), three, {bytes("gone")}, true));
  for (const auto& at : three.nodes) acceptors.held[at].erase("gone");
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  const auto moved = move(acceptors, three, next, node(1), ballot(2, 1));
  ASSERT_EQ(moved.phase(), Attempt::Phase::committed) << moved.why();
  EXPECT_TRUE(moved.names().empty());
  const auto read = run(acceptors, next, node(4), ballot(3, 4), {bytes("gone")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_FALSE(read.values()[0]);
}

// A plain change that commits between a transfer's prepare and its accept refuses the
// accept, so the transfer cannot carry an older value past it; a retry carries the new one.
TEST(Reconfiguration, AChangeRacingATransferIsCarriedOrRefusesIt) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(3), node(4), node(5)}, 2);
  auto racing = Attempt::transfer(three, next, slot, ballot(2, 4));
  std::optional<Accept> accept;
  for (const auto& at : racing.recipients())
    if (auto made = racing.on_prepare(at, acceptors.prepare(at, node(4), racing.prepare()))) accept = made;
  ASSERT_TRUE(accept);
  // A plain change above the transfer's ballot commits on the old set.
  ASSERT_EQ(run(acceptors, three, node(2), ballot(3, 2), {bytes("k")}, put("w")).phase(), Attempt::Phase::committed);
  for (const auto& at : racing.recipients()) racing.on_accept(at, acceptors.accept(at, node(4), *accept));
  EXPECT_EQ(racing.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(racing.higher());
  const auto again = move(acceptors, three, next, node(4), Ballot{racing.higher()->counter + 1, node(4), node(104)});
  ASSERT_EQ(again.phase(), Attempt::Phase::committed);
  const auto read = run(acceptors, next, node(5), ballot(9, 5), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "w");
}

// A slot no acceptor has recorded is served by the genesis set alone: a plain change on any
// other set is refused, and only the genesis set moves it.
TEST(Reconfiguration, AnUnrecordedSlotBelongsToTheGenesisSet) {
  Acceptors acceptors;
  const auto other = ReplicaSet::of({node(4), node(5), node(6)}, 1);
  EXPECT_EQ(run(acceptors, other, node(4), ballot(1, 4), {bytes("k")}, put("v")).phase(), Attempt::Phase::refused);
  const auto stolen = move(acceptors, other, ReplicaSet::of({node(4), node(5), node(6)}, 2), node(4), ballot(2, 4));
  EXPECT_EQ(stolen.phase(), Attempt::Phase::refused);
  // Founding: a change with no names, on the genesis set, records the slot as settled.
  const auto founded = run(acceptors, genesis, node(1), ballot(3, 1), {}, identity_change());
  ASSERT_EQ(founded.phase(), Attempt::Phase::committed);
  for (const auto& at : genesis.nodes) {
    EXPECT_EQ(acceptors.slots[at].served, genesis);
    EXPECT_FALSE(acceptors.slots[at].pending_from);
  }
}

// One-node genesis grown to five (the maintainer's ruling): each step a transfer, the value intact.
TEST(Reconfiguration, AOneNodeGenesisGrowsToFive) {
  Acceptors acceptors;
  // This test's own genesis: one node.
  const auto one = ReplicaSet::of({node(1)}, 0);
  acceptors.founders = one;
  Attempt write(one, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, one);
  ASSERT_EQ(drive(acceptors, write, node(1)).phase(), Attempt::Phase::committed);
  ReplicaSet current = one;
  for (uint8_t size = 2; size <= 5; ++size) {
    std::vector<identity::NodeId> grown;
    for (uint8_t n = 1; n <= size; ++n) grown.push_back(node(n));
    const auto next = ReplicaSet::of(grown, size - 1);
    ASSERT_EQ(move(acceptors, current, next, node(size), ballot(10 * size, size)).phase(), Attempt::Phase::committed) << size;
    current = next;
  }
  const auto read = run(acceptors, current, node(5), ballot(100, 5), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "v");
}

// An acceptor of the old set that missed the transfer's accept learns the move by settle,
// and refuses the old set from then on.
TEST(Reconfiguration, SettleReachesAnAcceptorThatMissedTheAccept) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  auto moving = Attempt::transfer(three, next, slot, ballot(2, 4));
  drive(acceptors, moving, node(4), {}, {node(1), node(2), node(4)});
  ASSERT_EQ(moving.phase(), Attempt::Phase::committed);
  EXPECT_EQ(acceptors.slots[node(3)].served, three);
  const Settle settle{three, next, slot, ballot(2, 4)};
  for (const auto& at : moving.recipients()) EXPECT_FALSE(acceptors.settle(at, node(4), settle).refused);
  EXPECT_EQ(acceptors.slots[node(3)].served, next);
  for (const auto& at : next.nodes) EXPECT_FALSE(acceptors.slots[at].pending_from);
  // Settled twice: nothing changes.
  const auto before = acceptors.slots;
  for (const auto& at : moving.recipients()) acceptors.settle(at, node(4), settle);
  EXPECT_EQ(acceptors.slots, before);
}

// A member of both sets that missed a transfer's accept and its settle still holds the old
// set: it does not stop a change on the new set (the simulator's seed 13 found it did), and
// that change's accept brings it up to date.
TEST(Reconfiguration, ALaggardOfTheOldSetNeitherBlocksTheNewSetNorStaysBehind) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(1), node(2), node(3), node(4), node(5)}, 2);
  auto moving = Attempt::transfer(three, next, slot, ballot(2, 4));
  drive(acceptors, moving, node(4), {}, {node(1), node(2), node(4), node(5)});
  ASSERT_EQ(moving.phase(), Attempt::Phase::committed);
  for (const auto& at : {node(1), node(2), node(4)}) acceptors.settle(at, node(4), Settle{three, next, slot, ballot(2, 4)});
  ASSERT_EQ(acceptors.slots[node(3)].served, three);
  // Node 3 answers first, holding the old set: counted as a refusal at most, never as proof
  // the new set is wrong.
  Attempt write(next, slot, ballot(3, 3), {bytes("k")}, put("w"), {}, genesis);
  drive(acceptors, write, node(3), {node(3), node(1), node(2), node(4), node(5)});
  ASSERT_EQ(write.phase(), Attempt::Phase::committed) << write.why();
  EXPECT_EQ(acceptors.slots[node(3)].served, next);
  // A proposer still naming the old set is refused all the same.
  const auto stale = run(acceptors, three, node(1), ballot(4, 1), {bytes("k")}, put("stale"));
  EXPECT_EQ(stale.phase(), Attempt::Phase::refused);
  EXPECT_EQ(stale.serving(), next);
}

// A retry after a partial accept (the simulator's seed 30, with the fast path): the retry's
// majority finds the proposer's own earlier accept newest, so the change is already in it;
// it commits it unchanged, with that attempt's result, rather than applying the change twice.
TEST(Agreement, ARetryAfterAPartialAcceptAppliesTheChangeOnce) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const Change append = [](std::span<const std::optional<Bytes>> current) {
    auto next = *current[0];
    next.push_back('+');
    return Changed{{next}, next};
  };
  Attempt partial(three, slot, ballot(2, 1), {bytes("k")}, append, {}, genesis);
  drive(acceptors, partial, node(1), {}, {node(1)});
  ASSERT_EQ(partial.phase(), Attempt::Phase::accepting);
  Attempt retry(three, slot, ballot(3, 1), {bytes("k")}, append, {}, genesis);
  retry.own({{ballot(2, 1), partial.result()}});
  drive(acceptors, retry, node(1), {node(1), node(2)});
  ASSERT_EQ(retry.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*retry.values()[0]), "v+");
  EXPECT_EQ(text(retry.result()), "v+");
}

// The review of 2026-11-17, finding 1: a partial accept that another proposer adopted. Node 1's
// append reaches acceptor 1 only. Node 3 then changes the register: its majority (1 and 2)
// shows node 1's accept newest, so node 3 builds on it, and that is chosen. Node 1's retry
// finds node 3's value newest, not its own accept, though its append is already inside it.
// Whatever the retry is told, the register holds node 1's append once.
TEST(Agreement, ARetryDoesNotApplyItsChangeAgainOnAValueThatAdoptedItsPartialAccept) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto append = [](char mark) {
    return Change([mark](std::span<const std::optional<Bytes>> current) {
      auto next = *current[0];
      next.push_back(static_cast<uint8_t>(mark));
      return Changed{{next}, next};
    });
  };
  Attempt partial(three, slot, ballot(2, 1), {bytes("k")}, append('a'), {}, genesis);
  drive(acceptors, partial, node(1), {}, {node(1)});
  ASSERT_EQ(partial.phase(), Attempt::Phase::accepting);
  Attempt other(three, slot, ballot(3, 3), {bytes("k")}, append('c'), {}, genesis);
  drive(acceptors, other, node(3), {node(1), node(2)});
  ASSERT_EQ(other.phase(), Attempt::Phase::committed);
  ASSERT_EQ(text(*other.values()[0]), "vac");
  Attempt retry(three, slot, ballot(4, 1), {bytes("k")}, append('a'), {}, genesis);
  retry.own({{ballot(2, 1), partial.result()}});
  drive(acceptors, retry, node(1));
  const auto read = run(acceptors, three, node(2), ballot(9, 2), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "vac") << "the retry ended " << (retry.phase() == Attempt::Phase::committed ? "committed" : "refused");
  // "vac"'s ancestry runs through the partial accept: the append is in, once. The retry commits
  // the value as it is, with the partial attempt's result.
  EXPECT_EQ(retry.phase(), Attempt::Phase::committed);
  EXPECT_FALSE(retry.unknown());
  EXPECT_EQ(text(retry.result()), "va");
}

// Where the ancestry cannot say (none at all here, as for a state kept before ancestry
// existed), a change that is not repeatable ends unknown; a repeatable one goes on.
TEST(Agreement, ARetryThatCannotTellEndsUnknownUnlessRepeatable) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const Change append = [](std::span<const std::optional<Bytes>> current) {
    auto next = *current[0];
    next.push_back('a');
    return Changed{{next}, next};
  };
  Attempt partial(three, slot, ballot(2, 1), {bytes("k")}, append, {}, genesis);
  drive(acceptors, partial, node(1), {}, {node(1)});
  ASSERT_EQ(partial.phase(), Attempt::Phase::accepting);
  // Another proposer's value above it, with no ancestry: nothing says what it came from.
  for (const auto& at : {node(1), node(2), node(3)}) {
    auto& state = acceptors.held[at]["k"];
    state.promised = ballot(3, 3);
    state.accepted = ballot(3, 3);
    state.value = bytes("v?");
    state.has_value = true;
    state.ancestry.clear();
  }
  Attempt retry(three, slot, ballot(4, 1), {bytes("k")}, append, {}, genesis);
  retry.own({{ballot(2, 1), partial.result()}});
  drive(acceptors, retry, node(1));
  EXPECT_EQ(retry.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(retry.unknown());
  Attempt again(
      three, slot, ballot(5, 1), {bytes("k")}, [](std::span<const std::optional<Bytes>> current) { return Changed{{current[0]}, bytes("seen"), {}, true}; }, {},
      genesis);
  again.own({{ballot(2, 1), partial.result()}});
  drive(acceptors, again, node(1));
  EXPECT_EQ(again.phase(), Attempt::Phase::committed);
  EXPECT_FALSE(again.unknown());
}

// An accept already taken, sent again (a duplicate, a resend, forget()'s check), is answered as
// taken, though the acceptor has promised its reservation since.
TEST(Agreement, AnAcceptAlreadyTakenIsAnsweredAsTakenAgain) {
  Acceptors acceptors;
  Attempt attempt(three, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, genesis);
  std::optional<Accept> accept;
  for (const auto& at : attempt.recipients())
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, node(1), attempt.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  accept->reserve = ballot(2, 1);
  ASSERT_FALSE(acceptors.accept(node(2), node(1), *accept).refused);
  ASSERT_EQ(acceptors.held[node(2)]["k"].promised, ballot(2, 1));
  const auto again = acceptors.accept(node(2), node(1), *accept);
  EXPECT_FALSE(again.refused) << again.refused->why;
  EXPECT_EQ(acceptors.held[node(2)]["k"].promised, ballot(2, 1));
}

// Finding 2: with an owner's reduction the retry does not look for its own accept at all, so
// it applies the change again even with no other proposer.
TEST(Agreement, ARetryWithAReductionAppliesTheChangeOnceToo) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const Change append = [](std::span<const std::optional<Bytes>> current) {
    auto next = *current[0];
    next.push_back('+');
    return Changed{{next}, next};
  };
  const Reduce base_only = [](const NameState& base, std::span<const NameState>) { return Reduced{base.value, {}}; };
  Attempt partial(three, slot, ballot(2, 1), {bytes("k")}, append, base_only, genesis);
  drive(acceptors, partial, node(1), {}, {node(1)});
  ASSERT_EQ(partial.phase(), Attempt::Phase::accepting);
  Attempt retry(three, slot, ballot(3, 1), {bytes("k")}, append, base_only, genesis);
  retry.own({{ballot(2, 1), partial.result()}});
  drive(acceptors, retry, node(1), {node(1), node(2)});
  ASSERT_EQ(retry.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*retry.values()[0]), "v+");
}

// Finding 4: a transfer that lost. Two transfers leave the same set for different ones (two
// rosters). The first's accept reaches acceptor 1 only; the second commits on 2, 3 and 5 and is
// settled. Acceptor 1 is left holding the first's set, pending, for good: settling the second
// does not move it, and its refusal, naming a set that never served the slot, ends at once any
// change on the true set that hears it first, as a change made at node 1 itself always does.
TEST(Reconfiguration, ATransferThatLostDoesNotLeaveAnAcceptorRefusingTheSetThatWon) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  const auto lost_set = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2);
  const auto won_set = ReplicaSet::of({node(1), node(2), node(3), node(5)}, 2);
  auto lost = Attempt::transfer(three, lost_set, slot, ballot(2, 1));
  drive(acceptors, lost, node(1), {node(1), node(2), node(4)}, {node(1)});
  ASSERT_NE(lost.phase(), Attempt::Phase::committed);
  auto won = Attempt::transfer(three, won_set, slot, ballot(3, 2));
  drive(acceptors, won, node(2), {node(2), node(3), node(5)}, {node(2), node(3), node(5)});
  ASSERT_EQ(won.phase(), Attempt::Phase::committed);
  for (const auto& at : won.recipients()) acceptors.settle(at, node(2), Settle{three, won_set, slot, ballot(3, 2)});
  // Told of the committed move, acceptor 1 serves the set that won.
  EXPECT_EQ(acceptors.slots[node(1)].served, won_set);
  // A change on that set, made at node 1 (its own acceptor answers first), commits.
  Attempt change(won_set, slot, ballot(4, 1), {bytes("k")}, put("w"), {}, genesis);
  drive(acceptors, change, node(1));
  EXPECT_EQ(change.phase(), Attempt::Phase::committed) << change.why();
  if (change.serving()) {
    EXPECT_NE(*change.serving(), lost_set) << "the change was sent to a set that never served the slot";
  }
}

// The fast path (the design's "Fast path"): the proposer that committed last changes the
// same names again in one round, its accept carrying its prepare.
// The accept an attempt makes, sent to `to` with a reservation of the proposer's next ballot.
void accept_reserving(Acceptors& acceptors, Attempt& attempt, const identity::NodeId& from, Ballot reserve, std::vector<identity::NodeId> to = {}) {
  auto accept = *attempt.accept();
  accept.reserve = reserve;
  if (to.empty()) to = attempt.recipients();
  for (const auto& at : to) attempt.on_accept(at, acceptors.accept(at, from, accept));
}

// A plain change to its end, its accept reserving `reserve`.
Attempt run_reserving(Acceptors& acceptors, const ReplicaSet& set, const identity::NodeId& from, Ballot b, std::vector<Name> names, Change change,
                      Ballot reserve) {
  Attempt attempt(set, slot, b, std::move(names), std::move(change), {}, genesis);
  for (const auto& at : set.nodes) (void)attempt.on_prepare(at, acceptors.prepare(at, from, attempt.prepare()));
  accept_reserving(acceptors, attempt, from, reserve);
  return attempt;
}

TEST(FastPath, TheLastCommitterChangesInOneRound) {
  Acceptors acceptors;
  const auto first = run_reserving(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"), ballot(2, 1));
  ASSERT_EQ(first.phase(), Attempt::Phase::committed);
  auto fast = Attempt::fast(three, slot, ballot(2, 1), {bytes("k")}, put("w"), ballot(1, 1), first.values(), first.changed_at());
  ASSERT_TRUE(fast.is_fast());
  EXPECT_EQ(fast.phase(), Attempt::Phase::accepting);
  accept_reserving(acceptors, fast, node(1), ballot(3, 1));
  ASSERT_EQ(fast.phase(), Attempt::Phase::committed);
  // Unaltered, a fast identity change keeps the fencing token.
  auto again = Attempt::fast(three, slot, ballot(3, 1), {bytes("k")}, identity_change(), ballot(2, 1), fast.values(), fast.changed_at());
  accept_reserving(acceptors, again, node(1), ballot(4, 1));
  ASSERT_EQ(again.phase(), Attempt::Phase::committed);
  EXPECT_EQ(again.changed_at()[0], ballot(2, 1));
  const auto read = run(acceptors, three, node(2), ballot(5, 2), {bytes("k")}, identity_change());
  EXPECT_EQ(text(*read.values()[0]), "w");
}

// Anything prepared in between, by another proposer, refuses the fast path at a majority,
// so it can never commit over a value it has not seen.
TEST(FastPath, AnythingPreparedInBetweenRefusesIt) {
  Acceptors acceptors;
  const auto first = run_reserving(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"), ballot(2, 1));
  ASSERT_EQ(first.phase(), Attempt::Phase::committed);
  // Another proposer must pass the reservation, and does.
  EXPECT_EQ(run(acceptors, three, node(2), ballot(1, 2), {bytes("k")}, put("early")).phase(), Attempt::Phase::refused);
  ASSERT_EQ(run(acceptors, three, node(2), ballot(3, 2), {bytes("k")}, put("theirs")).phase(), Attempt::Phase::committed);
  auto fast = Attempt::fast(three, slot, ballot(2, 1), {bytes("k")}, put("mine"), ballot(1, 1), first.values(), first.changed_at());
  accept_reserving(acceptors, fast, node(1), ballot(4, 1));
  EXPECT_EQ(fast.phase(), Attempt::Phase::refused);
  ASSERT_TRUE(fast.higher());
  EXPECT_EQ(*fast.higher(), ballot(3, 2));
  // Even a prepare that committed nothing is enough to send it the full way.
  const auto read = run_reserving(acceptors, three, node(1), ballot(5, 1), {bytes("k")}, identity_change(), ballot(6, 1));
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  auto stale = Attempt::fast(three, slot, ballot(6, 1), {bytes("k")}, put("late"), ballot(5, 1), read.values(), read.changed_at());
  (void)acceptors.prepare(node(2), node(3), Prepare{three, std::nullopt, slot, ballot(7, 3), {bytes("k")}});
  (void)acceptors.prepare(node(3), node(3), Prepare{three, std::nullopt, slot, ballot(7, 3), {bytes("k")}});
  accept_reserving(acceptors, stale, node(1), ballot(8, 1));
  EXPECT_EQ(stale.phase(), Attempt::Phase::refused);
}

// What the simulator found (seed 30) before reservations: a fast accept taken by a minority
// while another proposer committed elsewhere must never outrank that commit. Reserved at the
// last commit, the fast ballot sits below anything that won since.
TEST(FastPath, AFastValueAtAMinorityNeverOutranksACommitInBetween) {
  Acceptors acceptors;
  const auto first = run_reserving(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"), ballot(2, 1));
  ASSERT_EQ(first.phase(), Attempt::Phase::committed);
  Attempt theirs(three, slot, ballot(3, 2), {bytes("k")}, put("theirs"), {}, genesis);
  drive(acceptors, theirs, node(2), {node(2), node(3)}, {node(2), node(3)});
  ASSERT_EQ(theirs.phase(), Attempt::Phase::committed);
  auto fast = Attempt::fast(three, slot, ballot(2, 1), {bytes("k")}, put("mine"), ballot(1, 1), first.values(), first.changed_at());
  accept_reserving(acceptors, fast, node(1), ballot(4, 1), {node(1)});
  ASSERT_EQ(acceptors.held[node(1)]["k"].accepted, ballot(2, 1));
  const auto read = run(acceptors, three, node(3), ballot(9, 3), {bytes("k")}, identity_change());
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "theirs");
}

// The fast path across a transfer (the design's contract): the last committer's cached
// ballot is for the old set, so its next accept is refused, told the new set, and it never
// commits on the old set again.
TEST(FastPath, IsLostAcrossATransfer) {
  Acceptors acceptors;
  const auto first = run_reserving(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"), ballot(2, 1));
  ASSERT_EQ(first.phase(), Attempt::Phase::committed);
  const auto next = ReplicaSet::of({node(2), node(3), node(4)}, 2);
  ASSERT_EQ(move(acceptors, three, next, node(2), ballot(3, 2)).phase(), Attempt::Phase::committed);
  auto fast = Attempt::fast(three, slot, ballot(2, 1), {bytes("k")}, put("old set"), ballot(1, 1), first.values(), first.changed_at());
  accept_reserving(acceptors, fast, node(1), ballot(4, 1));
  EXPECT_EQ(fast.phase(), Attempt::Phase::refused);
  EXPECT_EQ(fast.serving(), next);
  const auto read = run(acceptors, next, node(4), ballot(9, 4), {bytes("k")}, identity_change());
  EXPECT_EQ(text(*read.values()[0]), "v");
}

// A fast accept is taken only where the promise is exactly its reservation (section 6, ruling 7c). An acceptor that
// took the last commit unreserved, and promised another proposer since, above that commit and below the
// reservation, holds the state the fast accept names but not its promise. Elsewhere the accepted state or the
// promise's ballot refuses it as well. Break: an acceptor taking a fast accept whose reservation is not its promise.
// Only this acceptor-level test reaches that check alone: in a whole run the other guards refuse first. Both stay;
// none is redundant for being covered there.
TEST(FastPath, IsRefusedWhereItsReservationIsNotThePromise) {
  Acceptors acceptors;
  const auto first = run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v"));
  ASSERT_EQ(first.phase(), Attempt::Phase::committed);
  ASSERT_EQ(acceptors.held[node(3)]["k"].accepted, ballot(1, 1));
  ASSERT_FALSE(acceptors.prepare(node(3), node(2), Prepare{three, std::nullopt, slot, ballot(2, 2), {bytes("k")}}).refused);
  auto fast = Attempt::fast(three, slot, ballot(3, 1), {bytes("k")}, put("mine"), ballot(1, 1), first.values(), first.changed_at());
  ASSERT_TRUE(fast.accept());
  EXPECT_TRUE(acceptors.accept(node(3), node(1), *fast.accept()).refused) << "taken at a promise it does not hold";
  EXPECT_EQ(acceptors.held[node(3)]["k"].accepted, ballot(1, 1));
}

// The default slot function: fixed, in range, and refusing a table it cannot have.
TEST(Reconfiguration, SlotOfIsFixedAndInRange) {
  EXPECT_EQ(slot_of(bytes("user:1"), 256), slot_of(bytes("user:1"), 256));
  for (uint32_t count : {1u, 7u, 256u, 8192u}) EXPECT_LT(slot_of(bytes("anything"), count), count);
  // FNV-1a 64 of nothing is its offset basis.
  EXPECT_EQ(slot_of({}, 8192), static_cast<Slot>(0xcbf29ce484222325ull % 8192));
  EXPECT_THROW((void)slot_of(bytes("k"), 0), std::invalid_argument);
  EXPECT_THROW((void)slot_of(bytes("k"), max_slots + 1), std::invalid_argument);
}

// The owner's reduction (Mimir's review): given the highest-ballot base and every answer,
// it may advance the base by what other answers carry.
TEST(Agreement, TheOwnersReductionAdvancesTheBase) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("a")).phase(), Attempt::Phase::committed);
  // A merge write that reached one replica of the majority outside agreement.
  acceptors.held[node(2)]["k"].value = bytes("a+b");
  const Reduce join = [](const NameState& base, std::span<const NameState> answers) {
    auto out = base.value;
    for (const auto& each : answers)
      if (each.value && out && each.value->size() > out->size()) out = each.value;
    return Reduced{out, {}};
  };
  const auto read = run(acceptors, three, node(2), ballot(2, 2), {bytes("k")}, identity_change(), join);
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*read.values()[0]), "a+b");
}

// Two proposers race SET NX on one name over three acceptors. Every message is delivered
// in a seeded order, some dropped; a refused or stalled attempt retries above the highest
// ballot it heard of. Whatever the order, exactly one proposer wins, the other sees the
// winner's value, and the register holds it.
TEST(Agreement, RacingProposersNeverBothWin) {
  for (uint32_t seed = 1; seed <= 3000; ++seed) {
    std::mt19937 random(seed);
    Acceptors acceptors;
    struct Proposer {
      identity::NodeId id;
      std::string value;
      uint64_t counter = 0;
      uint64_t generation = 0;
      std::unique_ptr<Attempt> attempt;
      std::optional<std::string> result;
      std::optional<std::string> saw;
    };
    std::vector<Proposer> proposers(2);
    proposers[0].id = node(1);
    proposers[0].value = "one";
    proposers[1].id = node(2);
    proposers[1].value = "two";
    struct Event {
      size_t proposer;
      uint64_t generation;
      identity::NodeId acceptor;
      int kind;  // 0 prepare, 1 prepare answer, 2 accept, 3 accept answer
      // A late prepare is its own attempt's, not the proposer's latest.
      std::optional<Prepare> request;
      std::optional<PrepareAnswer> promised;
      std::optional<Accept> accept;
      std::optional<AcceptAnswer> accepted;
    };
    std::vector<Event> queue;
    const auto start = [&](size_t i, uint64_t past) {
      auto& p = proposers[i];
      p.counter = std::max(p.counter, past) + 1;
      ++p.generation;
      p.attempt = std::make_unique<Attempt>(three, slot, Ballot{p.counter, p.id, node(static_cast<uint8_t>(100 + i))}, std::vector<Name>{bytes("lock")},
                                            set_nx(p.value), Reduce{}, genesis);
      for (const auto& at : three.nodes) queue.push_back({i, p.generation, at, 0, p.attempt->prepare(), {}, {}, {}});
    };
    start(0, 0);
    start(1, 0);
    for (int steps = 0; steps < 20000 && (!proposers[0].result || !proposers[1].result); ++steps) {
      // A proposer with nothing in flight and no answer retries.
      for (size_t i = 0; i < proposers.size(); ++i) {
        auto& p = proposers[i];
        if (p.result) continue;
        const bool waiting = std::any_of(queue.begin(), queue.end(), [&](const Event& e) { return e.proposer == i && e.generation == p.generation; });
        if (!waiting) start(i, p.attempt->higher() ? p.attempt->higher()->counter : 0);
      }
      if (queue.empty()) continue;
      const size_t pick = std::uniform_int_distribution<size_t>(0, queue.size() - 1)(random);
      Event event = std::move(queue[pick]);
      queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(pick));
      if (std::uniform_int_distribution<int>(0, 9)(random) == 0) continue;  // dropped
      auto& p = proposers[event.proposer];
      const bool current = event.generation == p.generation && !p.result;
      switch (event.kind) {
        case 0:
          queue.push_back({event.proposer, event.generation, event.acceptor, 1, {}, acceptors.prepare(event.acceptor, p.id, *event.request), {}, {}});
          break;
        case 1:
          if (!current) break;
          if (auto accept = p.attempt->on_prepare(event.acceptor, *event.promised))
            for (const auto& at : three.nodes) queue.push_back({event.proposer, event.generation, at, 2, {}, {}, accept, {}});
          if (p.attempt->phase() == Attempt::Phase::refused) start(event.proposer, p.attempt->higher() ? p.attempt->higher()->counter : 0);
          break;
        case 2:
          queue.push_back({event.proposer, event.generation, event.acceptor, 3, {}, {}, {}, acceptors.accept(event.acceptor, p.id, *event.accept)});
          break;
        case 3:
          if (!current) break;
          p.attempt->on_accept(event.acceptor, *event.accepted);
          if (p.attempt->phase() == Attempt::Phase::committed) {
            p.result = text(p.attempt->result());
            p.saw = text(*p.attempt->values()[0]);
          } else if (p.attempt->phase() == Attempt::Phase::refused) {
            start(event.proposer, p.attempt->higher() ? p.attempt->higher()->counter : 0);
          }
          break;
      }
    }
    ASSERT_TRUE(proposers[0].result && proposers[1].result) << "seed " << seed << ": a proposer never finished";
    const int wins = (*proposers[0].result == "won") + (*proposers[1].result == "won");
    ASSERT_EQ(wins, 1) << "seed " << seed;
    const auto& winner = *proposers[0].result == "won" ? proposers[0] : proposers[1];
    const auto& loser = *proposers[0].result == "won" ? proposers[1] : proposers[0];
    EXPECT_EQ(*loser.saw, winner.value) << "seed " << seed;
    Acceptors& final_state = acceptors;
    const auto read = run(final_state, three, node(3), ballot(1000000, 3), {bytes("lock")}, identity_change());
    ASSERT_EQ(read.phase(), Attempt::Phase::committed) << "seed " << seed;
    EXPECT_EQ(text(*read.values()[0]), winner.value) << "seed " << seed;
  }
}

// The wire: every message round-trips, a name may hold any byte, and a decoder refuses
// what is out of bounds or out of order rather than guessing.
TEST(AgreementWire, EveryMessageRoundTrips) {
  const Name binary{'k', 0, 0xff};
  const PrepareMessage prepare{"mimir", {three, std::nullopt, slot, ballot(4, 1), {binary, bytes("b")}}};
  const auto prepared = decode_prepare(encode(prepare));
  EXPECT_EQ(prepared.space, "mimir");
  EXPECT_EQ(prepared.prepare.set, three);
  EXPECT_FALSE(prepared.prepare.to);
  EXPECT_EQ(prepared.prepare.slot, slot);
  EXPECT_EQ(prepared.prepare.ballot, ballot(4, 1));
  EXPECT_EQ(prepared.prepare.names, prepare.prepare.names);
  EXPECT_TRUE(prepared.prepare.values);
  EXPECT_FALSE(decode_prepare(encode(PrepareMessage{"mimir", {three, std::nullopt, slot, ballot(4, 1), {binary}, false}})).prepare.values);

  const auto four = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2);
  const auto moving = decode_prepare(encode(PrepareMessage{"mimir", {three, four, slot, ballot(5, 1), {}}}));
  ASSERT_TRUE(moving.prepare.to);
  EXPECT_EQ(*moving.prepare.to, four);

  const AcceptMessage accept{"lugh/totp", {three, four, slot, ballot(4, 1), {binary}, {std::nullopt}, {ballot(2, 2)}, std::nullopt, std::nullopt}};
  const auto accepted = decode_accept(encode(accept));
  EXPECT_EQ(accepted.accept.names, accept.accept.names);
  EXPECT_EQ(accepted.accept.to, four);
  EXPECT_FALSE(accepted.accept.fast_from);
  const auto fast = decode_accept(
      encode(AcceptMessage{"mimir", {three, std::nullopt, slot, ballot(5, 1), {binary}, {bytes("w")}, {ballot(5, 1)}, ballot(4, 1), ballot(6, 1)}}));
  EXPECT_EQ(fast.accept.fast_from, ballot(4, 1));
  EXPECT_EQ(fast.accept.reserve, ballot(6, 1));
  EXPECT_FALSE(accepted.accept.values[0]);
  EXPECT_EQ(accepted.accept.changed_at[0], ballot(2, 2));

  const PrepareAnswer promise{std::nullopt,
                              four,
                              three,
                              {binary, bytes("b"), bytes("c")},
                              {{ballot(1, 1), bytes("v"), ballot(1, 1), bytes("sum"), true},
                               {Ballot{}, std::nullopt, Ballot{}, {}, false},
                               {ballot(2, 1), std::nullopt, ballot(2, 1), Bytes(max_summary, 9), true}}};
  const auto promised = decode_prepare_answer(encode(promise));
  ASSERT_EQ(promised.states.size(), 3u);
  EXPECT_EQ(promised.served, four);
  EXPECT_EQ(promised.pending_from, three);
  EXPECT_EQ(promised.names, promise.names);
  EXPECT_EQ(text(*promised.states[0].value), "v");
  EXPECT_EQ(text(promised.states[0].summary), "sum");
  EXPECT_TRUE(promised.states[0].has_value);
  EXPECT_FALSE(promised.states[1].value);
  EXPECT_FALSE(promised.states[1].has_value);
  // Held, not carried: a value-less prepare's answer.
  EXPECT_FALSE(promised.states[2].value);
  EXPECT_TRUE(promised.states[2].has_value);
  EXPECT_EQ(promised.states[2].summary, Bytes(max_summary, 9));

  const auto delta = decode_accept(encode(AcceptMessage{"mimir",
                                                        {three,
                                                         std::nullopt,
                                                         slot,
                                                         ballot(5, 1),
                                                         {binary, bytes("b")},
                                                         {std::nullopt, bytes("w")},
                                                         {ballot(5, 1), ballot(5, 1)},
                                                         {},
                                                         {},
                                                         {Bytes{'+'}, std::nullopt},
                                                         {ballot(4, 1), Ballot{}}}}));
  ASSERT_EQ(delta.accept.deltas.size(), 2u);
  EXPECT_EQ(*delta.accept.deltas[0], Bytes{'+'});
  EXPECT_EQ(delta.accept.bases[0], ballot(4, 1));
  EXPECT_FALSE(delta.accept.deltas[1]);
  EXPECT_EQ(text(*delta.accept.values[1]), "w");
  EXPECT_TRUE(accepted.accept.deltas.empty());
  Accept held_only{three, std::nullopt, slot, ballot(5, 1), {binary}, {std::nullopt}, {ballot(5, 1)}, {}, {}, {}, {ballot(4, 1)}, {1}};
  const auto ballot_only = decode_accept(encode(AcceptMessage{"mimir", held_only}));
  ASSERT_EQ(ballot_only.accept.held.size(), 1u);
  EXPECT_EQ(ballot_only.accept.held[0], 1);
  EXPECT_EQ(ballot_only.accept.bases[0], ballot(4, 1));
  EXPECT_FALSE(ballot_only.accept.deltas[0]);
  EXPECT_FALSE(ballot_only.accept.values[0]);
  const auto four_fetch = decode_fetch(encode(FetchMessage{"mimir", three, slot, binary, ballot(3, 2), 0, 0, std::nullopt, four}));
  EXPECT_EQ(four_fetch.to, four);
  EXPECT_EQ(decode_accept_answer(encode(AcceptAnswer{std::nullopt, {0, 3}})).need_whole, (std::vector<size_t>{0, 3}));

  const AcceptAnswer refusal{Refusal{"the slot is served by another replica set", ballot(9, 3), four, three}};
  const auto refused = decode_accept_answer(encode(refusal));
  ASSERT_TRUE(refused.refused);
  EXPECT_EQ(*refused.refused->higher, ballot(9, 3));
  EXPECT_EQ(*refused.refused->serving, four);
  EXPECT_EQ(*refused.refused->pending_from, three);

  // The sender's slot table, fixed by the count and the genesis set.
  const auto table = table_fingerprint(256, three);
  EXPECT_NE(table, table_fingerprint(512, three));
  EXPECT_NE(table, table_fingerprint(256, four));
  EXPECT_EQ(decode_prepare(encode(PrepareMessage{"mimir", {three, std::nullopt, slot, ballot(4, 1), {binary}}, table})).table, table);

  const auto settled = decode_settle(encode(SettleMessage{"mimir", {three, four, slot, ballot(6, 2)}}));
  EXPECT_EQ(settled.settle.from, three);
  EXPECT_EQ(settled.settle.to, four);
  EXPECT_EQ(settled.settle.slot, slot);
  EXPECT_EQ(settled.settle.ballot, ballot(6, 2));
  const auto purged = decode_purge(encode(PurgeMessage{"mimir", {three, slot, ballot(6, 2), {binary}}}));
  EXPECT_EQ(purged.purge.names, std::vector<Name>{binary});

  const auto since = decode_fetch(encode(FetchMessage{"mimir", three, slot, binary, ballot(3, 2), 0, table, bytes("frontier")}));
  ASSERT_TRUE(since.since);
  EXPECT_EQ(text(*since.since), "frontier");
  const auto fetch = decode_fetch(encode(FetchMessage{"mimir", three, slot, binary, ballot(3, 2), 1024, table}));
  EXPECT_FALSE(fetch.since);
  EXPECT_EQ(fetch.space, "mimir");
  EXPECT_EQ(fetch.set, three);
  EXPECT_EQ(fetch.slot, slot);
  EXPECT_EQ(fetch.name, binary);
  EXPECT_EQ(fetch.ballot, ballot(3, 2));
  EXPECT_EQ(fetch.offset, 1024u);
  EXPECT_EQ(fetch.table, table);
  const auto piece = decode_fetch_answer(encode(FetchAnswer{std::nullopt, true, 3000, 1000, Bytes(1000, 7)}));
  EXPECT_FALSE(piece.past);
  EXPECT_TRUE(decode_fetch_answer(encode(FetchAnswer{std::nullopt, true, 10, 0, Bytes(10, 1), true})).past);
  EXPECT_TRUE(piece.held);
  EXPECT_EQ(piece.total, 3000u);
  EXPECT_EQ(piece.offset, 1000u);
  EXPECT_EQ(piece.piece, Bytes(1000, 7));
  const auto moved_on = decode_fetch_answer(encode(FetchAnswer{}));
  EXPECT_FALSE(moved_on.held);
  EXPECT_FALSE(moved_on.refused);

  // A page of names, its record settled, pending, or none.
  for (const bool pending : {false, true}) {
    const auto page =
        decode_names_answer(encode(NamesAnswer{std::nullopt, four, pending, std::nullopt, {bytes("a"), binary}, {ballot(1, 1), Ballot{}}, {1, 0}, true}));
    EXPECT_FALSE(page.refused);
    EXPECT_EQ(page.served, four);
    EXPECT_EQ(page.pending, pending);
    EXPECT_EQ(page.names, (std::vector<Name>{bytes("a"), binary}));
    EXPECT_EQ(page.changed_at, (std::vector<Ballot>{ballot(1, 1), Ballot{}}));
    EXPECT_EQ(page.has_value, (std::vector<uint8_t>{1, 0}));
    EXPECT_TRUE(page.more);
  }
  const SeedMessage seeding{
      "mimir",
      {three,
       slot,
       {bytes("a"), bytes("b")},
       {{ballot(2, 1), bytes("v"), ballot(1, 1), bytes("sum"), true, false, {ballot(1, 1)}}, {ballot(2, 2), std::nullopt, ballot(2, 2), bytes("s"), true}}},
      table};
  const auto seeded = decode_seed(encode(seeding));
  EXPECT_EQ(seeded.space, "mimir");
  EXPECT_EQ(seeded.table, table);
  EXPECT_EQ(seeded.seed.set, three);
  EXPECT_EQ(seeded.seed.slot, slot);
  EXPECT_EQ(seeded.seed.names, seeding.seed.names);
  EXPECT_EQ(seeded.seed.states, seeding.seed.states);
  const auto lacking = decode_seed_answer(encode(SeedAnswer{std::nullopt, {0, 3}}));
  EXPECT_FALSE(lacking.refused);
  EXPECT_EQ(lacking.lacks, (std::vector<size_t>{0, 3}));
  const auto unseeded = decode_seed_answer(encode(SeedAnswer{Refusal{"no", std::nullopt, four, std::nullopt}}));
  ASSERT_TRUE(unseeded.refused);
  EXPECT_EQ(unseeded.refused->serving, four);

  const auto unrecorded = decode_names_answer(encode(NamesAnswer{}));
  EXPECT_FALSE(unrecorded.served);
  EXPECT_FALSE(unrecorded.pending);
  EXPECT_FALSE(unrecorded.more);
}

// A name whose accept is still on its way says so beside its value's presence; a page with none is the bytes it was.
TEST(AgreementWire, ANamesPageTellsWhichNamesAreOnTheirWay) {
  NamesAnswer page{std::nullopt, three, false, std::nullopt, {bytes("a"), bytes("b"), bytes("c")}, {ballot(1, 1), ballot(2, 1), ballot(3, 1)},
                   {1, 0, 1},    false};
  const auto plain = encode(page);
  EXPECT_TRUE(decode_names_answer(plain).on_its_way.empty());
  page.on_its_way = {0, 0, 0};
  EXPECT_EQ(encode(page), plain);
  page.on_its_way = {0, 1, 1};
  const auto told = encode(page);
  ASSERT_EQ(told.size(), plain.size());
  const auto back = decode_names_answer(told);
  EXPECT_EQ(back.has_value, page.has_value);
  EXPECT_EQ(back.on_its_way, page.on_its_way);
  // The last name's flag stands before `more`.
  auto unknown = told;
  ASSERT_EQ(unknown[unknown.size() - 2], 3);
  unknown[unknown.size() - 2] = 4;
  EXPECT_THROW(decode_names_answer(unknown), net::DecodeError);
  page.on_its_way = {1};
  EXPECT_THROW(encode(page), std::invalid_argument);
}

// Named order 78: a names page with a pending move carries the set it leaves, after `more`, so an
// answer with none is byte for byte what a 0.15.0 node writes and reads.
TEST(AgreementWire, ANamesPageCarriesTheSetAPendingMoveLeaves) {
  const auto four = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2);
  NamesAnswer moving;
  moving.served = four;
  moving.pending = true;
  const auto plain = encode(moving);
  moving.pending_from = three;
  const auto carried = encode(moving);
  const auto back = decode_names_answer(carried);
  EXPECT_TRUE(back.pending);
  EXPECT_EQ(back.served, four);
  EXPECT_EQ(back.pending_from, three);
  // Without the set, the bytes end at `more`, and read back with none.
  ASSERT_LT(plain.size(), carried.size());
  EXPECT_TRUE(std::equal(plain.begin(), plain.end(), carried.begin()));
  EXPECT_FALSE(decode_names_answer(plain).pending_from);
  // A set left with no pending move is refused both ways.
  NamesAnswer settled;
  settled.served = four;
  settled.pending_from = three;
  EXPECT_THROW(encode(settled), std::invalid_argument);
  auto unflagged = carried;
  unflagged[plain.size() - 6] = 0;
  EXPECT_THROW(decode_names_answer(unflagged), net::DecodeError);
  // A set cut short is refused.
  auto short_set = carried;
  short_set.pop_back();
  EXPECT_THROW(decode_names_answer(short_set), net::DecodeError);
}

// A fetch begun again says so after its summaries flag, which it needs, with the size it was last told and the
// time it has left (option A, 2026-12-15); one that does not is the bytes it was.
TEST(AgreementWire, AFetchBegunAgainTellsItsTotalAndWaitAfterItsSummariesFlag) {
  FetchMessage asking{"mimir", three, slot, bytes("n"), ballot(3, 2), 0, table_fingerprint(256, three)};
  asking.summaries = true;
  auto again = asking;
  again.restart = FetchMessage::Restart{3u << 20, 5000};
  const auto asking_bytes = encode(asking);
  const auto again_bytes = encode(again);
  ASSERT_EQ(again_bytes.size(), asking_bytes.size() + 16);
  EXPECT_TRUE(std::equal(asking_bytes.begin(), asking_bytes.end(), again_bytes.begin())) << "the restart is trailing";
  EXPECT_FALSE(decode_fetch(asking_bytes).restart);
  const auto read = decode_fetch(again_bytes).restart;
  ASSERT_TRUE(read);
  EXPECT_EQ(read->total, 3u << 20);
  EXPECT_EQ(read->wait_ms, 5000u);
  auto unasked = again;
  unasked.summaries = false;
  EXPECT_THROW(encode(unasked), std::invalid_argument) << "only a change of summary starts a fetch again";
  auto over = again;
  over.restart->total = max_value + 1;
  EXPECT_THROW(decode_fetch(encode(over)), net::DecodeError) << "a total past the largest value";
  auto cut = again_bytes;
  cut.pop_back();
  EXPECT_THROW(decode_fetch(cut), net::DecodeError);
}

// A fetch asks for each piece's summary only when it says so, and the answer carries it only then: a fetch or
// an answer that does not is the bytes a 0.15 node reads (snapshot, 2026-12-15).
TEST(AgreementWire, AFetchsSummariesAreTrailingAndWrittenOnlyWhenAsked) {
  const auto table = table_fingerprint(256, three);
  const FetchMessage plain{"mimir", three, slot, bytes("n"), ballot(3, 2), 1024, table};
  auto asking = plain;
  asking.summaries = true;
  const auto plain_bytes = encode(plain);
  const auto asking_bytes = encode(asking);
  ASSERT_EQ(asking_bytes.size(), plain_bytes.size() + 1);
  EXPECT_TRUE(std::equal(plain_bytes.begin(), plain_bytes.end(), asking_bytes.begin())) << "the flag is trailing";
  EXPECT_FALSE(decode_fetch(plain_bytes).summaries);
  EXPECT_TRUE(decode_fetch(asking_bytes).summaries);
  auto zero = asking_bytes;
  zero.back() = 0;
  EXPECT_THROW(decode_fetch(zero), net::DecodeError) << "the flag is written only when set";

  const FetchAnswer untagged{std::nullopt, true, 3000, 1000, Bytes(1000, 7)};
  auto tagged = untagged;
  tagged.summary = bytes("v2");
  const auto untagged_bytes = encode(untagged);
  const auto tagged_bytes = encode(tagged);
  ASSERT_GT(tagged_bytes.size(), untagged_bytes.size());
  EXPECT_TRUE(std::equal(untagged_bytes.begin(), untagged_bytes.end(), tagged_bytes.begin())) << "the summary is trailing";
  EXPECT_FALSE(decode_fetch_answer(untagged_bytes).summary);
  EXPECT_EQ(decode_fetch_answer(tagged_bytes).summary, bytes("v2"));
  auto empty = untagged;
  empty.summary = Bytes{};
  EXPECT_EQ(decode_fetch_answer(encode(empty)).summary, Bytes{}) << "an empty summary is told apart from none";
  auto long_summary = untagged;
  long_summary.summary = Bytes(max_summary + 1, 1);
  EXPECT_THROW(encode(long_summary), std::invalid_argument);
  FetchAnswer not_held;
  not_held.held = false;
  not_held.summary = bytes("v2");
  EXPECT_THROW(decode_fetch_answer(encode(not_held)), net::DecodeError) << "a fetch not held carries no summary";
}

TEST(AgreementWire, RefusesWhatItCannotTrust) {
  auto bytes_of = encode(PrepareMessage{"mimir", {three, std::nullopt, slot, ballot(4, 1), {bytes("k")}}});
  bytes_of[0] = 2;  // a version it does not speak
  EXPECT_THROW(decode_prepare(bytes_of), net::DecodeError);
  auto truncated = encode(PrepareMessage{"mimir", {three, std::nullopt, slot, ballot(4, 1), {bytes("k")}}});
  truncated.pop_back();
  EXPECT_THROW(decode_prepare(truncated), net::DecodeError);
  // A set whose nodes are out of order is not a set Dannan makes.
  ReplicaSet unsorted{{node(3), node(1)}, 1};
  EXPECT_THROW(decode_prepare(encode(PrepareMessage{"mimir", {unsorted, std::nullopt, slot, ballot(4, 1), {bytes("k")}}})), net::DecodeError);
  // A transfer's prepare naming registers, a slot past the largest table, or trailing bytes.
  EXPECT_THROW(decode_prepare(encode(PrepareMessage{"mimir", {three, three, slot, ballot(4, 1), {bytes("k")}}})), net::DecodeError);
  EXPECT_THROW(decode_prepare(encode(PrepareMessage{"mimir", {three, std::nullopt, max_slots, ballot(4, 1), {bytes("k")}}})), net::DecodeError);
  auto trailing = encode(AcceptAnswer{});
  trailing.push_back(0);
  EXPECT_THROW(decode_accept_answer(trailing), net::DecodeError);
  // A prepare's values flag other than 0 or 1.
  auto flag = encode(PrepareMessage{"mimir", {three, std::nullopt, slot, ballot(4, 1), {bytes("k")}}});
  flag.back() = 2;
  EXPECT_THROW(decode_prepare(flag), net::DecodeError);
  // An answer's has-value bit (the byte before its empty ancestry's count) other than 0 or 1,
  // or a value carried for a name that holds none; an ancestry over 16 ballots.
  const PrepareAnswer carried{std::nullopt, {}, {}, {}, {{ballot(1, 1), bytes("v"), ballot(1, 1), {}, true}}};
  auto held = encode(carried);
  ASSERT_EQ(held.back(), 0);
  held[held.size() - 2] = 2;
  EXPECT_THROW(decode_prepare_answer(held), net::DecodeError);
  held[held.size() - 2] = 0;
  EXPECT_THROW(decode_prepare_answer(held), net::DecodeError);
  held[held.size() - 2] = 1;
  held.back() = static_cast<uint8_t>(max_ancestry + 1);
  EXPECT_THROW(decode_prepare_answer(held), net::DecodeError);
  // A summary over 64 bytes is neither sent nor taken.
  const PrepareAnswer long_summary{std::nullopt, {}, {}, {}, {{ballot(1, 1), std::nullopt, ballot(1, 1), Bytes(max_summary + 1, 1), true}}};
  EXPECT_THROW(encode(long_summary), std::invalid_argument);
  // A fetched piece outside its value, a piece with "not held", or a piece over 1 MiB.
  EXPECT_THROW(decode_fetch_answer(encode(FetchAnswer{std::nullopt, true, 100, 50, Bytes(51, 1)})), net::DecodeError);
  EXPECT_THROW(decode_fetch_answer(encode(FetchAnswer{std::nullopt, true, 100, 101, {}})), net::DecodeError);
  EXPECT_THROW(decode_fetch_answer(encode(FetchAnswer{std::nullopt, false, 100, 0, Bytes(1, 1)})), net::DecodeError);
  EXPECT_THROW(decode_fetch_answer(encode(FetchAnswer{std::nullopt, false, 0, 0, {}, true})), net::DecodeError);
  EXPECT_THROW(encode(FetchAnswer{std::nullopt, true, max_piece + 1, 0, Bytes(max_piece + 1, 1)}), std::invalid_argument);
  // A refusal that also asks for names whole, or a name both whole and a delta.
  EXPECT_THROW(decode_accept_answer(encode(AcceptAnswer{Refusal{"no", std::nullopt, std::nullopt, std::nullopt}, {0}})), net::DecodeError);
  EXPECT_THROW(decode_accept(encode(AcceptMessage{
                   "mimir", {three, std::nullopt, slot, ballot(5, 1), {bytes("k")}, {bytes("w")}, {ballot(5, 1)}, {}, {}, {Bytes{'+'}}, {ballot(4, 1)}}})),
               net::DecodeError);
  // A since over 64 bytes is not a summary.
  EXPECT_THROW(encode(FetchMessage{"mimir", three, slot, bytes("k"), ballot(1, 1), 0, 0, Bytes(max_summary + 1, 1)}), std::invalid_argument);
  // A names page whose move is pending with no record of it, or whose flag is neither 0 nor 1. The
  // flag is before the count (4 bytes) and `more` (1), in a page of no names.
  NamesAnswer nowhere;
  nowhere.pending = true;
  EXPECT_THROW(encode(nowhere), std::invalid_argument);
  auto page = encode(NamesAnswer{});
  ASSERT_EQ(page[page.size() - 6], 0);
  page[page.size() - 6] = 1;
  EXPECT_THROW(decode_names_answer(page), net::DecodeError);
  NamesAnswer recorded;
  recorded.served = three;
  auto flagged = encode(recorded);
  flagged[flagged.size() - 6] = 1;
  EXPECT_TRUE(decode_names_answer(flagged).pending);
  flagged[flagged.size() - 6] = 2;
  EXPECT_THROW(decode_names_answer(flagged), net::DecodeError);
  // A seed's names out of order or twice, or its states of another count; an answer's indices out of
  // order, twice or past the largest seed, or beside a refusal.
  const NameState tombstone{ballot(1, 1), std::nullopt, ballot(1, 1), {}, false};
  EXPECT_THROW(decode_seed(encode(SeedMessage{"mimir", {three, slot, {bytes("b"), bytes("a")}, {tombstone, tombstone}}})), net::DecodeError);
  EXPECT_THROW(decode_seed(encode(SeedMessage{"mimir", {three, slot, {bytes("a"), bytes("a")}, {tombstone, tombstone}}})), net::DecodeError);
  EXPECT_THROW(encode(SeedMessage{"mimir", {three, slot, {bytes("a"), bytes("b")}, {tombstone}}}), std::invalid_argument);
  // A state for no name: a seed of nothing ends with its count of states, and one of one name with the state.
  const auto one = encode(SeedMessage{"mimir", {three, slot, {bytes("a")}, {tombstone}}});
  const auto state_size = encode(PrepareAnswer{std::nullopt, {}, {}, {}, {tombstone}}).size() - encode(PrepareAnswer{}).size();
  auto uneven = encode(SeedMessage{"mimir", {three, slot, {}, {}}});
  uneven.back() = 1;
  uneven.insert(uneven.end(), one.end() - static_cast<std::ptrdiff_t>(state_size), one.end());
  EXPECT_THROW(decode_seed(uneven), net::DecodeError);
  EXPECT_THROW(decode_seed_answer(encode(SeedAnswer{std::nullopt, {3, 1}})), net::DecodeError);
  EXPECT_THROW(decode_seed_answer(encode(SeedAnswer{std::nullopt, {1, 1}})), net::DecodeError);
  EXPECT_THROW(decode_seed_answer(encode(SeedAnswer{std::nullopt, {max_names}})), net::DecodeError);
  EXPECT_THROW(decode_seed_answer(encode(SeedAnswer{Refusal{"no", std::nullopt, std::nullopt, std::nullopt}, {0}})), net::DecodeError);
  auto many = encode(SeedAnswer{});
  many[many.size() - 2] = 0xff;
  EXPECT_THROW(decode_seed_answer(many), net::DecodeError) << "more names lacked than a seed carries";
  // A fetch offset past the largest value.
  EXPECT_THROW(decode_fetch(encode(FetchMessage{"mimir", three, slot, bytes("k"), ballot(1, 1), max_value + 1, 0})), net::DecodeError);
}

// The guarded change (0.16.0, Mimir's ask A; TODO/2026-12-13-0.16.0-design.md section 5): a change that commits only
// while each guard name is still last altered where the caller read it. The guards are promised at the prepare,
// checked by the proposer at its majority and by each acceptor at the accept, and never kept.

// An attempt of `names` at `b`, guarded, not yet driven.
Attempt guarded(const ReplicaSet& set, Ballot b, std::vector<Name> names, Change change, std::vector<Guard> guards) {
  Attempt attempt(set, slot, b, std::move(names), std::move(change), {}, genesis);
  attempt.guard(std::move(guards));
  return attempt;
}

const AcceptorState& state_of(Acceptors& acceptors, uint8_t at, const std::string& name) { return acceptors.held[node(at)][name]; }

TEST(AgreementGuard, AnUnchangedGuardLetsTheChangeCommitAndIsNeverKept) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(2, 2), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  ASSERT_EQ(attempt.prepare().guards, std::vector<Name>{bytes("g")});
  drive(acceptors, attempt, node(2));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::committed) << attempt.why();
  EXPECT_FALSE(attempt.guard_failed());
  ASSERT_EQ(attempt.guard_states().size(), 1u);
  EXPECT_EQ(attempt.guard_states()[0], (GuardState{ballot(1, 1), ballot(1, 1), true, false}));
  ASSERT_TRUE(attempt.accept());
  EXPECT_EQ(attempt.accept()->guards, std::vector<Name>{bytes("g")});
  // The guard name is promised at the guarded ballot and otherwise untouched: its value and ballots stay.
  for (uint8_t at = 1; at <= 3; ++at) {
    const auto g = state_of(acceptors, at, "g");
    EXPECT_EQ(g.promised, ballot(2, 2));
    EXPECT_EQ(g.accepted, ballot(1, 1));
    EXPECT_EQ(g.changed_at, ballot(1, 1));
    EXPECT_EQ(text(*g.value), "v");
    EXPECT_EQ(text(*state_of(acceptors, at, "k").value), "x");
  }
}

TEST(AgreementGuard, AStaleGuardIsRefusedWithItsStateAndNothingIsAccepted) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(3), ballot(3, 3), {bytes("g")}, put("w")).phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(4, 2), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  drive(acceptors, attempt, node(2));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(attempt.guard_failed());
  EXPECT_FALSE(attempt.guard_intent());
  EXPECT_FALSE(attempt.accept());
  ASSERT_EQ(attempt.guard_states().size(), 1u);
  EXPECT_EQ(attempt.guard_states()[0].changed_at, ballot(3, 3));
  for (uint8_t at = 1; at <= 3; ++at) EXPECT_EQ(state_of(acceptors, at, "k").accepted, Ballot{});
}

// Zero: never written. A phantom fails it, as does a clear.
TEST(AgreementGuard, AGuardOfNothingFailsOnceTheNameIsWrittenAndAgainOnceCleared) {
  Acceptors acceptors;
  auto absent = guarded(three, ballot(1, 1), {bytes("k")}, put("x"), {Guard{bytes("g"), Ballot{}}});
  drive(acceptors, absent, node(1));
  ASSERT_EQ(absent.phase(), Attempt::Phase::committed) << absent.why();
  EXPECT_EQ(absent.guard_states()[0], GuardState{});
  ASSERT_EQ(run(acceptors, three, node(2), ballot(2, 2), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  auto phantom = guarded(three, ballot(3, 1), {bytes("k")}, put("y"), {Guard{bytes("g"), Ballot{}}});
  drive(acceptors, phantom, node(1));
  EXPECT_TRUE(phantom.guard_failed());
  const Change clear = [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; };
  ASSERT_EQ(run(acceptors, three, node(2), ballot(4, 2), {bytes("g")}, clear).phase(), Attempt::Phase::committed);
  auto cleared = guarded(three, ballot(5, 1), {bytes("k")}, put("y"), {Guard{bytes("g"), ballot(2, 2)}});
  drive(acceptors, cleared, node(1));
  EXPECT_TRUE(cleared.guard_failed());
  EXPECT_EQ(cleared.guard_states()[0].changed_at, ballot(4, 2));
  EXPECT_FALSE(cleared.guard_states()[0].has_value);
}

// An accepted change of the guard name not yet known committed fails the guard: it may yet take effect.
TEST(AgreementGuard, AHigherAcceptOfTheGuardNameFailsItThoughUncommitted) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  Attempt change(three, slot, ballot(2, 2), {bytes("g")}, put("w"), {}, genesis);
  drive(acceptors, change, node(2), {}, {node(1)});
  ASSERT_NE(change.phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(3, 3), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  drive(acceptors, attempt, node(3));
  EXPECT_TRUE(attempt.guard_failed());
  EXPECT_EQ(attempt.guard_states()[0].changed_at, ballot(2, 2));
}

// An intent on the guard name never counts as unchanged: the attempt is refused as held, for its caller to finish
// the holder and look again.
TEST(AgreementGuard, AnIntentOnTheGuardNameRefusesAsHeldNotAsFailed) {
  Acceptors acceptors;
  const auto intent = encode_intent(Intent{TxnId::of(7, node(1), node(101)), slot, bytes("v")});
  const Change lock = [intent](std::span<const std::optional<Bytes>> current) {
    return Changed{std::vector<std::optional<Bytes>>(current.size(), intent), {}};
  };
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, lock).phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(2, 2), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  drive(acceptors, attempt, node(2));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(attempt.guard_intent());
  EXPECT_FALSE(attempt.guard_failed());
  EXPECT_TRUE(attempt.guard_states()[0].intent);
  EXPECT_FALSE(attempt.accept());
}

// The caller has read whose intent it is and what it was laid over: that one write is taken as held, and no other.
TEST(AgreementGuard, AnIntentTakenAsHeldPassesOnlyAsTheVeryWriteNamed) {
  const auto laid = [](uint64_t stamp) -> Change {
    const auto intent = encode_intent(Intent{TxnId::of(stamp, node(1), node(101)), slot, bytes("v")});
    return [intent](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size(), intent), {}}; };
  };
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {bytes("g")}, laid(7)).phase(), Attempt::Phase::committed);
  const std::vector<Guard> guards{Guard{bytes("g"), ballot(1, 1)}};
  const std::vector<Guard> held{Guard{bytes("g"), ballot(2, 1)}};

  auto passes = guarded(three, ballot(3, 2), {bytes("k")}, put("x"), guards);
  passes.take_held(held);
  drive(acceptors, passes, node(2));
  ASSERT_EQ(passes.phase(), Attempt::Phase::committed) << passes.why();

  // Another's intent in its place: held, not failed, for the caller to read again.
  ASSERT_EQ(run(acceptors, three, node(1), ballot(4, 1), {bytes("g")}, laid(8)).phase(), Attempt::Phase::committed);
  auto another = guarded(three, ballot(5, 2), {bytes("k")}, put("y"), guards);
  another.take_held(held);
  drive(acceptors, another, node(2));
  EXPECT_EQ(another.phase(), Attempt::Phase::refused);
  EXPECT_TRUE(another.guard_intent());

  // Given back or resolved: no intent, and a changed_at that is not the guard's.
  ASSERT_EQ(run(acceptors, three, node(1), ballot(6, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  auto resolved = guarded(three, ballot(7, 2), {bytes("k")}, put("z"), guards);
  resolved.take_held(held);
  drive(acceptors, resolved, node(2));
  EXPECT_TRUE(resolved.guard_failed());
  EXPECT_FALSE(resolved.guard_intent());
}

TEST(AgreementGuard, OnlyAGuardsNameIsTakenAsHeldAndOnlyBeforeAnAnswer) {
  Acceptors acceptors;
  auto attempt = guarded(three, ballot(1, 1), {bytes("k")}, put("x"), {Guard{bytes("g"), Ballot{}}});
  EXPECT_THROW(attempt.take_held({Guard{bytes("k"), ballot(1, 1)}}), std::invalid_argument);
  drive(acceptors, attempt, node(1));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::committed);
  EXPECT_THROW(attempt.take_held({Guard{bytes("g"), ballot(1, 1)}}), std::invalid_argument);
}

// The guard name's change prepared after this prepare and before its accept: every acceptor that promised it refuses
// the accept, naming that promise, so the guarded change never commits after it.
TEST(AgreementGuard, AGuardNamesChangePreparedBeforeTheAcceptRefusesIt) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(2, 2), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  std::optional<Accept> accept;
  for (const auto& at : attempt.recipients())
    if (auto next = attempt.on_prepare(at, acceptors.prepare(at, node(2), attempt.prepare()))) accept = next;
  ASSERT_TRUE(accept);
  ASSERT_EQ(run(acceptors, three, node(3), ballot(3, 3), {bytes("g")}, put("w")).phase(), Attempt::Phase::committed);
  for (const auto& at : attempt.recipients()) {
    const auto answer = acceptors.accept(at, node(2), *accept);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refused->why, "a guard's name is promised above the ballot");
    EXPECT_EQ(answer.refused->higher, ballot(3, 3));
    attempt.on_accept(at, answer);
  }
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  const auto read = run(acceptors, three, node(1), ballot(4, 1), {bytes("k")}, identity_change());
  EXPECT_FALSE(read.values()[0]);
}

// This accept first, then the guard name's change: both commit, the guarded change ordered first.
TEST(AgreementGuard, AnAcceptBeforeTheGuardNamesChangeCommitsFirst) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("v")).phase(), Attempt::Phase::committed);
  auto attempt = guarded(three, ballot(2, 2), {bytes("k")}, put("x"), {Guard{bytes("g"), ballot(1, 1)}});
  drive(acceptors, attempt, node(2));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(3), ballot(3, 3), {bytes("g")}, put("w")).phase(), Attempt::Phase::committed);
  const auto read = run(acceptors, three, node(1), ballot(4, 1), {bytes("k"), bytes("g")}, identity_change());
  EXPECT_EQ(text(*read.values()[0]), "x");
  EXPECT_EQ(text(*read.values()[1]), "w");
}

// The coordinating session's interleaving, forced on held messages: T guarded on G, prepared at {x, y}, accepted at
// x; G changed and committed at {x, y}; then T's accept reaches z, which never promised for G. Each variant was
// shown red once against its named break (TODO/COMPLETED.md).
struct Interleaving {
  Acceptors acceptors;
  Attempt t = guarded(three, ballot(5, 1), {bytes("t")}, put("new"), {Guard{bytes("g"), ballot(1, 1)}});
  Accept accept;

  Interleaving() {
    EXPECT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g")}, put("old")).phase(), Attempt::Phase::committed);
    std::optional<Accept> made;
    for (const uint8_t at : {uint8_t{1}, uint8_t{2}})
      if (auto next = t.on_prepare(node(at), acceptors.prepare(node(at), node(1), t.prepare()))) made = next;
    EXPECT_TRUE(made);
    accept = *made;
    t.on_accept(node(1), acceptors.accept(node(1), node(1), accept));
    Attempt g(three, slot, ballot(6, 2), {bytes("g")}, put("new"), {}, genesis);
    drive(acceptors, g, node(2), {node(1), node(2)}, {node(1), node(2)});
    EXPECT_EQ(g.phase(), Attempt::Phase::committed);
  }
};

// No reader: z takes T's accept, y refuses it for G's promise; both commit, T first. Break: an accept that ignores
// the guard's promise.
TEST(AgreementGuard, InterleavingWithNoReaderCommitsBothTFirst) {
  Interleaving run_of;
  const auto at_y = run_of.acceptors.accept(node(2), node(1), run_of.accept);
  ASSERT_TRUE(at_y.refused);
  EXPECT_EQ(at_y.refused->why, "a guard's name is promised above the ballot");
  run_of.t.on_accept(node(2), at_y);
  run_of.t.on_accept(node(3), run_of.acceptors.accept(node(3), node(1), run_of.accept));
  EXPECT_EQ(run_of.t.phase(), Attempt::Phase::committed);
  const auto read = run(run_of.acceptors, three, node(3), ballot(9, 3), {bytes("t"), bytes("g")}, identity_change());
  EXPECT_EQ(text(*read.values()[0]), "new");
  EXPECT_EQ(text(*read.values()[1]), "new");
}

// A reader of T at {x, y}, after G's change and before T's accept reaches z, adopts T@b: it sees T-new. Break: the
// reader not adopting T@b.
TEST(AgreementGuard, InterleavingReadAtXAndYSeesTNew) {
  Interleaving run_of;
  Attempt reader(three, slot, ballot(7, 3), {bytes("t")}, identity_change(), {}, genesis);
  drive(run_of.acceptors, reader, node(3), {node(1), node(2)}, {node(1), node(2)});
  ASSERT_EQ(reader.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(reader.values()[0]);
  EXPECT_EQ(text(*reader.values()[0]), "new");
}

// A reader of T at {y, z} promises z above b before T's accept reaches it: it sees T-old, z refuses T@b, and T@b
// never commits, not through a later proposer either. Break: the reader's prepare not raising z's promise.
TEST(AgreementGuard, InterleavingReadAtYAndZSeesTOldAndTNeverCommits) {
  Interleaving run_of;
  Attempt reader(three, slot, ballot(7, 3), {bytes("t")}, identity_change(), {}, genesis);
  std::optional<Accept> read_accept;
  for (const uint8_t at : {uint8_t{2}, uint8_t{3}})
    if (auto next = reader.on_prepare(node(at), run_of.acceptors.prepare(node(at), node(3), reader.prepare()))) read_accept = next;
  ASSERT_TRUE(read_accept);
  const auto at_z = run_of.acceptors.accept(node(3), node(1), run_of.accept);
  EXPECT_TRUE(at_z.refused) << "z took T@b after promising the reader";
  run_of.t.on_accept(node(3), at_z);
  run_of.t.on_accept(node(2), run_of.acceptors.accept(node(2), node(1), run_of.accept));
  EXPECT_NE(run_of.t.phase(), Attempt::Phase::committed);
  for (const uint8_t at : {uint8_t{2}, uint8_t{3}}) reader.on_accept(node(at), run_of.acceptors.accept(node(at), node(3), *read_accept));
  ASSERT_EQ(reader.phase(), Attempt::Phase::committed);
  EXPECT_FALSE(reader.values()[0]);
  for (const auto& majority : {std::vector<identity::NodeId>{node(1), node(2)}, {node(1), node(3)}, {node(2), node(3)}}) {
    Attempt later(three, slot, ballot(20 + majority[0].bytes[15] + majority[1].bytes[15], 1), {bytes("t")}, identity_change(), {}, genesis);
    drive(run_of.acceptors, later, node(1), majority, majority);
    ASSERT_EQ(later.phase(), Attempt::Phase::committed);
    EXPECT_FALSE(later.values()[0]);
  }
}

// The prefix guard's rules at the acceptor (0.16.0; TODO/2026-12-13-0.16.0-design.md section 5c): the prepare holds every
// name of the slot by the slot's promise, written yet or not, and the accept checks only names under the prefix.

Prepare plain(Ballot b, const std::string& name, std::optional<std::string> prefix = std::nullopt) {
  Prepare out{three, std::nullopt, slot, b, {bytes(name)}};
  if (prefix) out.prefix = bytes(*prefix);
  return out;
}
Accept write(Ballot b, const std::string& name, std::optional<std::string> prefix = std::nullopt) {
  Accept out{three, std::nullopt, slot, b, {bytes(name)}, {bytes("v")}, {b}};
  if (prefix) out.prefix = bytes(*prefix);
  return out;
}

TEST(AgreementPrefixGuard, ItsPrepareHoldsBackAnOlderWriteOfANameNotYetWritten) {
  Acceptors acceptors;
  // Prepared first, so only its accept is still to come when the guarded change prepares.
  ASSERT_FALSE(acceptors.prepare(node(1), node(3), plain(ballot(4, 3), "a/new")).refused);
  const auto refused = acceptors.prepare(node(1), node(2), plain(ballot(3, 2), "k", "a/"));
  ASSERT_TRUE(refused.refused) << "a name promised above, though never written";
  EXPECT_EQ(refused.refused->higher, ballot(4, 3));
  EXPECT_EQ(acceptors.slots[node(1)].promised, Ballot{}) << "a refusal keeps nothing";
  ASSERT_FALSE(acceptors.prepare(node(1), node(2), plain(ballot(5, 2), "k", "a/")).refused);
  EXPECT_EQ(acceptors.slots[node(1)].promised, ballot(5, 2));
  for (const auto* name : {"a/new", "a/other", "b/beside"}) {
    const auto late = acceptors.accept(node(1), node(3), write(ballot(4, 3), name));
    ASSERT_TRUE(late.refused) << name;
    EXPECT_EQ(late.refused->higher, ballot(5, 2)) << name;
  }
  // Above it every one goes on at once.
  EXPECT_FALSE(acceptors.prepare(node(1), node(3), plain(ballot(6, 3), "a/new")).refused);
  EXPECT_FALSE(acceptors.accept(node(1), node(3), write(ballot(6, 3), "a/new")).refused);
}

TEST(AgreementPrefixGuard, ItsPreparePassesPromisesUnderThePrefixAndNotBesideIt) {
  Acceptors acceptors;
  ASSERT_FALSE(acceptors.prepare(node(1), node(3), plain(ballot(9, 3), "b/beside")).refused);
  ASSERT_FALSE(acceptors.prepare(node(1), node(2), plain(ballot(5, 2), "k", "a/")).refused);
  // The change beside it, prepared above, is not held up.
  EXPECT_FALSE(acceptors.accept(node(1), node(3), write(ballot(9, 3), "b/beside")).refused);
  EXPECT_FALSE(acceptors.accept(node(1), node(2), write(ballot(5, 2), "k", "a/")).refused);
}

TEST(AgreementPrefixGuard, ItsAcceptIsTakenAtTheSlotsPromiseAndAPlainOneIsNot) {
  Acceptors acceptors;
  ASSERT_FALSE(acceptors.prepare(node(1), node(2), plain(ballot(5, 2), "k", "a/")).refused);
  const auto unguarded = acceptors.accept(node(1), node(2), write(ballot(5, 2), "k"));
  ASSERT_TRUE(unguarded.refused) << "a plain accept at the slot's promise is a transfer's ballot";
  EXPECT_FALSE(acceptors.accept(node(1), node(2), write(ballot(5, 2), "k", "a/")).refused);
  EXPECT_EQ(acceptors.slots[node(1)].promised, ballot(5, 2));
  // A transfer, or another guarded change, prepared above refuses it.
  ASSERT_FALSE(acceptors.prepare(node(2), node(2), plain(ballot(5, 2), "k", "a/")).refused);
  ASSERT_FALSE(acceptors.prepare(node(2), node(3), plain(ballot(6, 3), "j", "c/")).refused);
  const auto passed = acceptors.accept(node(2), node(2), write(ballot(5, 2), "k", "a/"));
  ASSERT_TRUE(passed.refused);
  EXPECT_EQ(passed.refused->higher, ballot(6, 3));
}

TEST(AgreementPrefixGuard, ItsAcceptIsRefusedOnceANameUnderThePrefixIsPromisedAbove) {
  Acceptors acceptors;
  ASSERT_FALSE(acceptors.prepare(node(1), node(2), plain(ballot(5, 2), "k", "a/")).refused);
  ASSERT_FALSE(acceptors.prepare(node(1), node(3), plain(ballot(6, 3), "b/beside")).refused);
  ASSERT_FALSE(acceptors.prepare(node(1), node(3), plain(ballot(7, 3), "a/new")).refused);
  const auto answer = acceptors.accept(node(1), node(2), write(ballot(5, 2), "k", "a/"));
  ASSERT_TRUE(answer.refused);
  EXPECT_EQ(answer.refused->why, "a name under the guard's prefix is promised above the ballot");
  EXPECT_EQ(answer.refused->higher, ballot(7, 3)) << "the one beside it is not counted";
  EXPECT_TRUE(state_of(acceptors, 1, "k").accepted.zero());
}

TEST(AgreementPrefixGuard, AnAcceptorThatMissedThePrepareTakesTheAcceptAndPromisesNothingForTheSlot) {
  Acceptors acceptors;
  EXPECT_FALSE(acceptors.accept(node(3), node(2), write(ballot(5, 2), "a/k", "a/")).refused);
  EXPECT_EQ(acceptors.slots[node(3)].promised, Ballot{});
  EXPECT_EQ(state_of(acceptors, 3, "a/k").accepted, ballot(5, 2));
  // Sent again after a promise since: taken already, and said so.
  ASSERT_FALSE(acceptors.prepare(node(3), node(1), plain(ballot(8, 1), "a/new")).refused);
  EXPECT_FALSE(acceptors.accept(node(3), node(2), write(ballot(5, 2), "a/k", "a/")).refused);
}

TEST(AgreementPrefixGuard, OnlyAPlainChangesPreparedAcceptHasOne) {
  Acceptors acceptors;
  const auto wider = ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2);
  Prepare moving{three, wider, slot, ballot(5, 2), {}};
  moving.prefix = bytes("a/");
  const auto prepared = acceptors.prepare(node(1), node(2), moving);
  ASSERT_TRUE(prepared.refused);
  EXPECT_EQ(prepared.refused->why, "a transfer is never guarded");
  for (const bool fast : {false, true}) {
    auto accept = write(ballot(5, 2), "k", "a/");
    if (fast)
      accept.fast_from = ballot(4, 2);
    else
      accept.to = wider;
    const auto answer = acceptors.accept(node(1), node(2), accept);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refused->why, "only a plain change's prepared accept is guarded");
  }
}

// The done guarantee (0.16.0, Mimir's ask B; TODO/2026-12-13-0.16.0-design.md section 6): once a change c1 of n is
// told done, unknown, no accept of it reaches a majority after a later change of n by the same node has committed,
// or a strict read of n by it has. c1's accept counts only where its promise is still held: b1, promised by a majority
// before c1's accept was sent, or on the fast path the reservation the last commit made. Any later act that wins a
// majority meets that majority, so it raises a majority's promise past c1's.

// Node 1's change c1 of n, its accept taken at z alone before its deadline: on the full path at (5, 1) after a prepare
// at x and y, or on the fast path at the reservation (2, 1) the commit of "old" made.
struct UnknownChange {
  Acceptors acceptors;
  Accept accept;

  explicit UnknownChange(bool fast) {
    if (fast) {
      const auto first = run_reserving(acceptors, three, node(1), ballot(1, 1), {bytes("n")}, put("old"), ballot(2, 1));
      EXPECT_EQ(first.phase(), Attempt::Phase::committed);
      auto c1 = Attempt::fast(three, slot, ballot(2, 1), {bytes("n")}, put("c1"), ballot(1, 1), first.values(), first.changed_at());
      accept = *c1.accept();
      accept.reserve = ballot(3, 1);
    } else {
      EXPECT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("n")}, put("old")).phase(), Attempt::Phase::committed);
      Attempt c1(three, slot, ballot(5, 1), {bytes("n")}, put("c1"), {}, genesis);
      std::optional<Accept> made;
      for (const uint8_t at : {uint8_t{1}, uint8_t{2}})
        if (auto next = c1.on_prepare(node(at), acceptors.prepare(node(at), node(1), c1.prepare()))) made = next;
      EXPECT_TRUE(made);
      accept = *made;
    }
    EXPECT_FALSE(acceptors.accept(node(3), node(1), accept).refused);
  }

  // Node 1's later act on n, committed at x and y: from `b`, again above any ballot it is refused for, as a
  // proposer does.
  Attempt later(Ballot b, Change change) {
    for (int tries = 0;; ++tries) {
      Attempt attempt(three, slot, b, {bytes("n")}, change, {}, genesis);
      drive(acceptors, attempt, node(1), {node(1), node(2)}, {node(1), node(2)});
      if (attempt.phase() == Attempt::Phase::committed || tries == 3 || !attempt.higher()) return attempt;
      b = Ballot{attempt.higher()->counter + 1, b.node, b.epoch};
    }
  }

  // c1's held accepts arrive at x and y and are refused, and every majority reads `value`.
  void expect_settled(const std::string& value) {
    for (const uint8_t at : {uint8_t{1}, uint8_t{2}}) EXPECT_TRUE(acceptors.accept(node(at), node(1), accept).refused) << "acceptor " << int{at};
    uint64_t counter = 40;
    for (const auto& majority : {std::vector<identity::NodeId>{node(1), node(2)}, {node(1), node(3)}, {node(2), node(3)}}) {
      Attempt read(three, slot, ballot(counter++, 2), {bytes("n")}, identity_change(), {}, genesis);
      drive(acceptors, read, node(2), majority, majority);
      ASSERT_EQ(read.phase(), Attempt::Phase::committed) << read.why();
      ASSERT_TRUE(read.values()[0]);
      EXPECT_EQ(text(*read.values()[0]), value);
    }
  }
};

// Break: an acceptor taking an accept below its promise.
TEST(DoneGuarantee, AnUnknownChangeNeverCommitsAfterTheSameNodesLaterChange) {
  for (const bool fast : {false, true}) {
    SCOPED_TRACE(fast ? "fast" : "full");
    UnknownChange c1(fast);
    ASSERT_EQ(c1.later(ballot(6, 1), put("c2")).phase(), Attempt::Phase::committed);
    c1.expect_settled("c2");
  }
}

// A strict read is a whole-value identity change: it sends its accept, so it settles c1 as a change does.
TEST(DoneGuarantee, AStrictReadSettlesItAsAChangeDoes) {
  for (const bool fast : {false, true}) {
    SCOPED_TRACE(fast ? "fast" : "full");
    UnknownChange c1(fast);
    const auto read = c1.later(ballot(6, 1), identity_change());
    ASSERT_EQ(read.phase(), Attempt::Phase::committed);
    EXPECT_TRUE(read.accept());
    EXPECT_FALSE(read.read_only());
    EXPECT_EQ(text(*read.values()[0]), "old");
    c1.expect_settled("old");
  }
}

// A restart starts its counter again, so its first ballot may carry c1's counter; the epoch is in the ballot, so it is
// never b1. Below it, the acceptors holding c1's promise refuse it and it goes above; above it, it wins.
TEST(DoneGuarantee, ARestartBetweenSettlesItWhicheverWayItsEpochFalls) {
  for (const bool fast : {false, true})
    for (const uint8_t epoch : {uint8_t{100}, uint8_t{102}})
      for (const bool reading : {false, true}) {
        SCOPED_TRACE(std::string(fast ? "fast" : "full") + " epoch " + std::to_string(epoch) + (reading ? " read" : " change"));
        UnknownChange c1(fast);
        const Ballot restarted{c1.accept.ballot.counter, node(1), node(epoch)};
        ASSERT_NE(restarted, c1.accept.ballot);
        const auto later = c1.later(restarted, reading ? identity_change() : put("c2"));
        ASSERT_EQ(later.phase(), Attempt::Phase::committed) << later.why();
        c1.expect_settled(reading ? "old" : "c2");
      }
}

// A retry whose function finds its own operation in the base and returns the base unchanged (Mimir's reply "applied")
// is a whole-value change: it sends that value to a majority, so c1's value is chosen when it commits. Only a
// value-less change (change_deltas) commits with no accept. A majority without c1 has the function apply it anew.
TEST(DoneGuarantee, ARetryReturningItsBaseCarriesItToAMajority) {
  for (const bool fast : {false, true})
    for (const auto& majority : {std::vector<identity::NodeId>{node(2), node(3)}, {node(1), node(3)}, {node(1), node(2)}}) {
      const bool holds = majority[1] == node(3);
      SCOPED_TRACE(std::string(fast ? "fast" : "full") + (holds ? " with c1's acceptor" : " without it"));
      UnknownChange c1(fast);
      bool found = false;
      const Change retry = [&found](std::span<const std::optional<Bytes>> current) {
        found = current[0] && text(*current[0]) == "c1";
        if (found) return Changed{std::vector<std::optional<Bytes>>(current.begin(), current.end()), bytes("applied")};
        return Changed{{bytes("c1")}, bytes("applied now")};
      };
      Attempt attempt(three, slot, ballot(6, 1), {bytes("n")}, retry, {}, genesis);
      drive(c1.acceptors, attempt, node(1), majority, majority);
      ASSERT_EQ(attempt.phase(), Attempt::Phase::committed) << attempt.why();
      EXPECT_EQ(found, holds);
      EXPECT_FALSE(attempt.read_only());
      ASSERT_TRUE(attempt.accept());
      EXPECT_EQ(attempt.accepted().size(), 2u);
      size_t holding = 0;
      for (const auto& at : three.nodes)
        if (c1.acceptors.held[at]["n"].value && text(*c1.acceptors.held[at]["n"].value) == "c1" && c1.acceptors.held[at]["n"].accepted == ballot(6, 1))
          ++holding;
      EXPECT_GE(holding, 2u);
      // The majority c1's acceptor is not in reads it too.
      Attempt read(three, slot, ballot(9, 2), {bytes("n")}, identity_change(), {}, genesis);
      drive(c1.acceptors, read, node(2), {node(1), node(2)}, {node(1), node(2)});
      ASSERT_EQ(read.phase(), Attempt::Phase::committed);
      EXPECT_EQ(text(*read.values()[0]), "c1");
    }
}

// The limit, named in agreement.h: a value-less change (change_deltas) that makes no delta, and whose majority all
// answer the same base, commits with no accept. It stops c1's accept at its ballot, but accepts nothing, so a later
// proposer whose majority holds c1 adopts it. Linearizable, c1 being pending still; it settles nothing.
TEST(DoneGuarantee, AValueLessChangeCommittedWithNoAcceptSettlesNothing) {
  UnknownChange c1(false);
  const DeltaChange none = [](std::span<const Base> bases) { return Deltas{std::vector<std::optional<Bytes>>(bases.size()), bytes("read")}; };
  auto read = Attempt::deltas(three, slot, ballot(6, 1), {bytes("n")}, none, genesis, node(1));
  for (const uint8_t at : {uint8_t{1}, uint8_t{2}}) (void)read.on_prepare(node(at), c1.acceptors.prepare(node(at), node(1), read.prepare()));
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(read.read_only());
  for (const uint8_t at : {uint8_t{1}, uint8_t{2}}) EXPECT_TRUE(c1.acceptors.accept(node(at), node(1), c1.accept).refused);
  Attempt adopter(three, slot, ballot(9, 2), {bytes("n")}, identity_change(), {}, genesis);
  drive(c1.acceptors, adopter, node(2), {node(2), node(3)}, {node(2), node(3)});
  ASSERT_EQ(adopter.phase(), Attempt::Phase::committed);
  EXPECT_EQ(text(*adopter.values()[0]), "c1");
}

TEST(AgreementGuard, GuardsAreAPlainChangesNamedOnceAndSetBeforeAnyAnswer) {
  auto overlapping = Attempt(three, slot, ballot(1, 1), {bytes("k")}, put("x"), {}, genesis);
  EXPECT_THROW(overlapping.guard({Guard{bytes("k"), Ballot{}}}), std::invalid_argument);
  EXPECT_THROW(overlapping.guard({Guard{bytes("g"), Ballot{}}, Guard{bytes("g"), ballot(1, 1)}}), std::invalid_argument);
  auto transfer = Attempt::transfer(three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(1, 1));
  EXPECT_THROW(transfer.guard({Guard{bytes("g"), Ballot{}}}), std::invalid_argument);
  Acceptors acceptors;
  auto answered = Attempt(three, slot, ballot(1, 1), {bytes("k")}, put("x"), {}, genesis);
  answered.on_prepare(node(1), acceptors.prepare(node(1), node(1), answered.prepare()));
  EXPECT_THROW(answered.guard({Guard{bytes("g"), Ballot{}}}), std::invalid_argument);
  // An answer without one state per guard is not counted.
  auto shaped = guarded(three, ballot(2, 1), {bytes("k")}, put("x"), {Guard{bytes("g"), Ballot{}}});
  auto short_answer = acceptors.prepare(node(2), node(1), shaped.prepare());
  short_answer.guards.clear();
  shaped.on_prepare(node(2), short_answer);
  shaped.on_prepare(node(3), acceptors.prepare(node(3), node(1), shaped.prepare()));
  EXPECT_FALSE(shaped.accept());
}

TEST(AgreementGuard, AnAcceptorRefusesAGuardedTransferOrFastAccept) {
  const Held none{{}, {}, {bytes("g")}, {AcceptorState{}}};
  Prepare transfer{three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(1, 1), {}, true, {bytes("g")}};
  EXPECT_TRUE(on_prepare(node(1), node(1), transfer, Held{{}, {}, {}, {}}, genesis).answer.refused);
  Accept fast{three, std::nullopt, slot, ballot(2, 1), {}, {}, {}, ballot(1, 1), std::nullopt};
  fast.guards = {bytes("g")};
  const auto refused = on_accept(node(1), node(1), fast, none, genesis);
  ASSERT_TRUE(refused.answer.refused);
  EXPECT_EQ(refused.answer.refused->why, "only a plain change's prepared accept is guarded");
}

// An unguarded prepare, accept and answer are the bytes 0.15.0 wrote; the guards trail them, and a 0.15.0 node,
// which reads to the end (net/codec.h's finish()), refuses a guarded one rather than take it unguarded.
TEST(AgreementWire, GuardsTrailAndAnUnguardedMessageIsUnchanged) {
  Prepare prepare{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}};
  const auto plain = encode(PrepareMessage{"mimir", prepare});
  prepare.guards = {bytes("g"), bytes("h")};
  const auto carried = encode(PrepareMessage{"mimir", prepare});
  ASSERT_LT(plain.size(), carried.size());
  EXPECT_TRUE(std::equal(plain.begin(), plain.end(), carried.begin()));
  EXPECT_TRUE(decode_prepare(plain).prepare.guards.empty());
  EXPECT_EQ(decode_prepare(carried).prepare.guards, prepare.guards);

  Accept accept{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
  const auto plain_accept = encode(AcceptMessage{"mimir", accept});
  accept.guards = {bytes("g")};
  const auto carried_accept = encode(AcceptMessage{"mimir", accept});
  EXPECT_TRUE(std::equal(plain_accept.begin(), plain_accept.end(), carried_accept.begin()));
  EXPECT_TRUE(decode_accept(plain_accept).accept.guards.empty());
  EXPECT_EQ(decode_accept(carried_accept).accept.guards, accept.guards);

  PrepareAnswer answer{std::nullopt, three, std::nullopt, {}, {NameState{}}};
  const auto plain_answer = encode(answer);
  answer.guards = {GuardState{ballot(2, 2), ballot(1, 1), true, true}, GuardState{}};
  const auto carried_answer = encode(answer);
  EXPECT_TRUE(std::equal(plain_answer.begin(), plain_answer.end(), carried_answer.begin()));
  EXPECT_TRUE(decode_prepare_answer(plain_answer).guards.empty());
  EXPECT_EQ(decode_prepare_answer(carried_answer).guards, answer.guards);
}

TEST(AgreementWire, RefusesGuardsItCannotTrust) {
  const auto trailed = [](const std::vector<Name>& guards) {
    Prepare with{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}};
    with.guards = guards;
    auto out = encode(PrepareMessage{"mimir", with});
    if (guards.empty()) {
      // A list of none, written as one would be.
      out.insert(out.end(), {0, 0, 0, 0});
    }
    return out;
  };
  EXPECT_THROW(decode_prepare(trailed({})), net::DecodeError);
  EXPECT_THROW(decode_prepare(trailed({bytes("g"), bytes("g")})), net::DecodeError);
  // A transfer's prepare with guards.
  Prepare transfer{three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(4, 1), {}, true, {bytes("g")}};
  EXPECT_THROW(decode_prepare(encode(PrepareMessage{"mimir", transfer})), net::DecodeError);
  // A fast accept with guards.
  Accept fast{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, ballot(3, 1), std::nullopt};
  fast.guards = {bytes("g")};
  EXPECT_THROW(decode_accept(encode(AcceptMessage{"mimir", fast})), net::DecodeError);
  // An answer's guard flags past has-value and intent, or an intent on no value.
  PrepareAnswer answer{std::nullopt, three, std::nullopt, {}, {}};
  answer.guards = {GuardState{ballot(2, 2), ballot(1, 1), true, true}};
  auto flags = encode(answer);
  flags.back() = 4;
  EXPECT_THROW(decode_prepare_answer(flags), net::DecodeError);
  flags.back() = 2;
  EXPECT_THROW(decode_prepare_answer(flags), net::DecodeError);
}

// The stamp floor (TODO/2026-12-13-0.16.0-design.md, 5a): one durable stamp per slot that only rises, so a transaction
// that locks a name after another read or wrote it there is told a stamp to commit above.
TEST(AgreementStampFloor, APrepareAndAnAcceptRaiseItAndItNeverFalls) {
  Acceptors acceptors;
  Prepare check{three, std::nullopt, slot, ballot(1, 1), {bytes("g")}, false};
  check.raise_stamp = 20;
  const auto checked = acceptors.prepare(node(1), node(1), check);
  ASSERT_FALSE(checked.refused);
  EXPECT_EQ(checked.stamp_floor, 20u);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
  Accept lower{three, std::nullopt, slot, ballot(2, 1), {bytes("k")}, {bytes("v")}, {ballot(2, 1)}, std::nullopt, std::nullopt};
  lower.raise_stamp = 10;
  EXPECT_EQ(acceptors.accept(node(1), node(1), lower).stamp_floor, 20u);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
  Accept higher{three, std::nullopt, slot, ballot(3, 1), {bytes("k")}, {bytes("w")}, {ballot(3, 1)}, std::nullopt, std::nullopt};
  higher.raise_stamp = 30;
  EXPECT_EQ(acceptors.accept(node(1), node(1), higher).stamp_floor, 30u);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 30u);
}

// A 0.15.0 proposer reads an answer to its end, so it is told of no floor; the floor stays through its change.
TEST(AgreementStampFloor, ARequestThatDoesNotAskIsNotToldAndLosesNothing) {
  Acceptors acceptors;
  acceptors.slots[node(1)].stamp_floor = 20;
  const Prepare prepare{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}};
  EXPECT_EQ(acceptors.prepare(node(1), node(1), prepare).stamp_floor, std::nullopt);
  const Accept accept{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}, {bytes("v")}, {ballot(1, 1)}, std::nullopt, std::nullopt};
  EXPECT_EQ(acceptors.accept(node(1), node(1), accept).stamp_floor, std::nullopt);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
}

TEST(AgreementStampFloor, ARefusalNeitherRaisesNorTellsIt) {
  Acceptors acceptors;
  ASSERT_FALSE(acceptors.prepare(node(1), node(1), Prepare{three, std::nullopt, slot, ballot(9, 1), {bytes("k")}}).refused);
  Prepare check{three, std::nullopt, slot, ballot(1, 2), {bytes("k")}, false};
  check.raise_stamp = 20;
  const auto refused = acceptors.prepare(node(1), node(2), check);
  ASSERT_TRUE(refused.refused);
  EXPECT_EQ(refused.stamp_floor, std::nullopt);
  Accept late{three, std::nullopt, slot, ballot(1, 2), {bytes("k")}, {bytes("v")}, {ballot(1, 2)}, std::nullopt, std::nullopt};
  late.raise_stamp = 20;
  const auto turned = acceptors.accept(node(1), node(2), late);
  ASSERT_TRUE(turned.refused);
  EXPECT_EQ(turned.stamp_floor, std::nullopt);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 0u);
}

// An accept sent again is answered as taken with nothing kept, and still says the floor, risen since or not.
TEST(AgreementStampFloor, AnAcceptSentAgainIsToldTheFloorAsItIsNow) {
  Acceptors acceptors;
  Accept lock{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}, {bytes("v")}, {ballot(1, 1)}, std::nullopt, std::nullopt};
  lock.raise_stamp = 0;
  EXPECT_EQ(acceptors.accept(node(1), node(1), lock).stamp_floor, 0u);
  Prepare check{three, std::nullopt, slot, ballot(2, 2), {bytes("g")}, false};
  check.raise_stamp = 20;
  ASSERT_FALSE(acceptors.prepare(node(1), node(2), check).refused);
  EXPECT_EQ(acceptors.accept(node(1), node(1), lock).stamp_floor, 20u);
}

// A stamped change's accept (0.16.0): refused at or below the floor, the floor told and nothing kept; above it, taken and
// the floor raised to the stamp.
TEST(AgreementStampFloor, AStampedAcceptIsRefusedAtTheFloorAndRaisesItAbove) {
  Acceptors acceptors;
  acceptors.slots[node(1)].stamp_floor = 20;
  for (const uint64_t at : {10u, 20u}) {
    SCOPED_TRACE(at);
    Accept low{three, std::nullopt, slot, ballot(at, 1), {bytes("k")}, {bytes("v")}, {ballot(at, 1)}, std::nullopt, std::nullopt};
    low.raise_stamp = 0;
    low.stamp = at;
    const auto refused = acceptors.accept(node(1), node(1), low);
    ASSERT_TRUE(refused.refused);
    EXPECT_EQ(refused.stamp_floor, 20u);
    EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
    EXPECT_FALSE(acceptors.prepare(node(1), node(1), Prepare{three, std::nullopt, slot, ballot(at + 1, 1), {bytes("k")}}).states.at(0).value);
  }
  Accept high{three, std::nullopt, slot, ballot(30, 1), {bytes("k")}, {bytes("w")}, {ballot(30, 1)}, std::nullopt, std::nullopt};
  high.raise_stamp = 0;
  high.stamp = 21;
  const auto taken = acceptors.accept(node(1), node(1), high);
  ASSERT_FALSE(taken.refused);
  EXPECT_EQ(taken.stamp_floor, 21u);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 21u);
}

// A stamp is a plain accept's and comes with the floor: a transfer's, or one that does not ask for the floor, is refused.
TEST(AgreementStampFloor, AStampWithoutTheFloorOrOnATransferIsRefused) {
  Acceptors acceptors;
  Accept bare{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}, {bytes("v")}, {ballot(1, 1)}, std::nullopt, std::nullopt};
  bare.stamp = 5;
  EXPECT_TRUE(acceptors.accept(node(1), node(1), bare).refused);
  Accept moving{three, ReplicaSet::of({node(1), node(2), node(4)}, 2), slot, ballot(2, 1), {}, {}, {}, std::nullopt, std::nullopt};
  moving.raise_stamp = 0;
  moving.stamp = 5;
  EXPECT_TRUE(acceptors.accept(node(1), node(1), moving).refused);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 0u);
}

// A check at one majority and a later lock at another share an acceptor, and the lock's proposer hears the highest.
TEST(AgreementStampFloor, ALockAtAnotherMajorityHearsTheChecksStamp) {
  Acceptors acceptors;
  Attempt check(three, slot, ballot(1, 1), {bytes("g")}, identity_change(), {}, genesis);
  check.raise_stamp(20);
  drive(acceptors, check, node(1), {node(1), node(2)}, {node(1), node(2)});
  ASSERT_EQ(check.phase(), Attempt::Phase::committed);
  EXPECT_EQ(check.stamp_floor(), 20u);
  for (const auto& order : {std::vector{node(2), node(3)}, std::vector{node(3), node(2)}}) {
    auto held = acceptors;
    Attempt lock(three, slot, ballot(2, 2), {bytes("g")}, put("x"), {}, genesis);
    lock.raise_stamp(0);
    drive(held, lock, node(2), order, order);
    ASSERT_EQ(lock.phase(), Attempt::Phase::committed);
    EXPECT_EQ(lock.stamp_floor(), 20u);
  }
}

// The check's promise reached an acceptor between a lock's prepare and its accept: the accept's answer says so.
TEST(AgreementStampFloor, ALockPreparedBeforeTheFloorRoseIsToldAtItsAccept) {
  Acceptors acceptors;
  Attempt lock(three, slot, ballot(1, 2), {bytes("k")}, put("x"), {}, genesis);
  lock.raise_stamp(0);
  std::optional<Accept> accept;
  for (const auto& at : {node(1), node(2)}) accept = lock.on_prepare(at, acceptors.prepare(at, node(2), lock.prepare()));
  ASSERT_TRUE(accept);
  Prepare check{three, std::nullopt, slot, ballot(2, 1), {bytes("g")}, false};
  check.raise_stamp = 20;
  ASSERT_FALSE(acceptors.prepare(node(2), node(1), check).refused);
  lock.due();
  for (const auto& at : {node(1), node(2)}) lock.on_accept(at, acceptors.accept(at, node(2), *accept));
  ASSERT_EQ(lock.phase(), Attempt::Phase::committed);
  EXPECT_EQ(lock.stamp_floor(), 20u);
}

// The floor goes with a moved slot, from whichever promiser holds the highest, to every node of the new set.
TEST(AgreementStampFloor, ATransferCarriesTheHighest) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  acceptors.slots[node(2)].stamp_floor = 20;
  acceptors.slots[node(1)].stamp_floor = 10;
  const auto to = ReplicaSet::of({node(4), node(5), node(6)}, 2);
  auto transfer = Attempt::transfer(three, to, slot, ballot(2, 1));
  transfer.raise_stamp(0);
  drive(acceptors, transfer, node(1));
  ASSERT_EQ(transfer.phase(), Attempt::Phase::committed);
  for (uint8_t n = 4; n <= 6; ++n) EXPECT_EQ(acceptors.slots[node(n)].stamp_floor, 20u) << static_cast<int>(n);
}

// Settling a move and forgetting a name leave it as it is.
TEST(AgreementStampFloor, ASettleAndAPurgeKeepIt) {
  Acceptors acceptors;
  const auto to = ReplicaSet::of({node(1), node(2), node(3)}, 2);
  ASSERT_EQ(
      run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, [](auto current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; })
          .phase(),
      Attempt::Phase::committed);
  acceptors.slots[node(1)].stamp_floor = 20;
  ASSERT_EQ(acceptors.purge(node(1), node(1), Purge{three, slot, ballot(1, 1), {bytes("k")}}).forgotten, 1u);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
  ASSERT_FALSE(acceptors.settle(node(1), node(1), Settle{three, to, slot, ballot(2, 1)}).refused);
  EXPECT_EQ(acceptors.slots[node(1)].served, to);
  EXPECT_EQ(acceptors.slots[node(1)].stamp_floor, 20u);
}

TEST(AgreementStampFloor, RaisingItIsSetBeforeThePrepareIsAnswered) {
  Acceptors acceptors;
  Attempt attempt(three, slot, ballot(1, 1), {bytes("k")}, put("x"), {}, genesis);
  attempt.on_prepare(node(1), acceptors.prepare(node(1), node(1), attempt.prepare()));
  EXPECT_THROW(attempt.raise_stamp(1), std::invalid_argument);
}

// The forget floor (the same design): the highest changed_at of any name of the slot forgotten. An absent name reads as it,
// so a guard on one sees that a name was written and forgotten since.
Change clear() {
  return [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}}; };
}

void forget_floors(Acceptors& acceptors, Ballot floor) {
  for (uint8_t n = 1; n <= 3; ++n) acceptors.slots[node(n)].forget_floor = floor;
}

// What it forgot last altered the name at: neither the tombstone's accepted ballot, which a read moves, nor its promise.
TEST(AgreementForgetFloor, APurgeRaisesItToTheChangeItForgetsAndNeverLowersIt) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("g"), bytes("h")}, put("v")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {bytes("g")}, clear()).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(3, 1), {bytes("h")}, clear()).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(2), ballot(5, 2), {bytes("h")}, identity_change()).phase(), Attempt::Phase::committed);
  ASSERT_EQ(acceptors.purge(node(1), node(1), Purge{three, slot, ballot(5, 2), {bytes("h")}}).forgotten, 1u);
  EXPECT_EQ(acceptors.slots[node(1)].forget_floor, ballot(3, 1));
  EXPECT_EQ(state_of(acceptors, 1, "h").changed_at, Ballot{});
  ASSERT_EQ(acceptors.purge(node(1), node(1), Purge{three, slot, ballot(2, 1), {bytes("g")}}).forgotten, 1u);
  EXPECT_EQ(acceptors.slots[node(1)].forget_floor, ballot(3, 1));
  // One that forgets nothing raises nothing.
  ASSERT_EQ(acceptors.purge(node(2), node(1), Purge{three, slot, ballot(3, 1), {bytes("h")}}).forgotten, 0u);
  EXPECT_EQ(acceptors.slots[node(2)].forget_floor, Ballot{});
}

// A transaction's record is no caller's name: clearing one would fail every guard on an absent name of its slot.
TEST(AgreementForgetFloor, ForgettingATransactionsRecordLeavesIt) {
  Acceptors acceptors;
  const auto record = record_name(TxnId::of(100, node(7), node(7)));
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {record}, put("v")).phase(), Attempt::Phase::committed);
  ASSERT_EQ(run(acceptors, three, node(1), ballot(2, 1), {record}, clear()).phase(), Attempt::Phase::committed);
  ASSERT_EQ(acceptors.purge(node(1), node(1), Purge{three, slot, ballot(2, 1), {record}}).forgotten, 1u);
  EXPECT_EQ(acceptors.slots[node(1)].forget_floor, Ballot{});
  EXPECT_EQ(acceptors.floor[node(1)], ballot(2, 1));
}

// Or a reader told a floor above its own ballot could miss a write, below that floor, forgotten since.
TEST(AgreementForgetFloor, NothingAtOrBelowItIsTakenAndTheRefusalNamesIt) {
  const auto to = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  for (const bool moving : {false, true})
    for (const auto& [at, taken] : {std::pair{ballot(4, 1), false}, {ballot(5, 1), false}, {ballot(5, 2), true}}) {
      SCOPED_TRACE(std::string(moving ? "transfer " : "plain ") + std::to_string(at.counter) + (taken ? " above" : " not above"));
      Acceptors acceptors;
      forget_floors(acceptors, ballot(5, 1));
      const auto by = at.counter == 5 && taken ? node(2) : node(1);
      Prepare prepare{three, moving ? std::optional(to) : std::nullopt, slot, at, moving ? std::vector<Name>{} : std::vector<Name>{bytes("k")}};
      prepare.raise_stamp = 0;
      const auto promised = acceptors.prepare(node(1), by, prepare);
      EXPECT_EQ(!promised.refused, taken);
      EXPECT_EQ(promised.forget_floor, taken ? ballot(5, 1) : Ballot{});
      if (!taken) {
        EXPECT_EQ(promised.refused.value_or(Refusal{}).higher, ballot(5, 1));
      }
      Acceptors unprepared;
      forget_floors(unprepared, ballot(5, 1));
      Accept accept{three, prepare.to, slot, at, {bytes("k")}, {bytes("v")}, {at}, std::nullopt, std::nullopt};
      accept.raise_stamp = 0;
      const auto accepted = unprepared.accept(node(1), by, accept);
      EXPECT_EQ(!accepted.refused, taken);
      EXPECT_EQ(accepted.forget_floor, taken ? ballot(5, 1) : Ballot{});
      if (!taken) {
        EXPECT_EQ(accepted.refused.value_or(Refusal{}).higher, ballot(5, 1));
      }
    }
}

// A forget of another name of the slot leaves a reservation as it was, so the floor is checked for a fast accept as for any other.
TEST(AgreementForgetFloor, AFastAcceptAtOrBelowItIsRefused) {
  for (const auto& [floor, taken] : {std::pair{ballot(3, 2), true}, {ballot(4, 1), false}, {ballot(6, 2), false}}) {
    SCOPED_TRACE(floor.counter);
    Acceptors acceptors;
    const Accept first{three, std::nullopt, slot, ballot(3, 1), {bytes("k")}, {bytes("v")}, {ballot(3, 1)}, std::nullopt, ballot(4, 1)};
    ASSERT_FALSE(acceptors.accept(node(1), node(1), first).refused);
    acceptors.slots[node(1)].forget_floor = floor;
    const Accept fast{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("w")}, {ballot(4, 1)}, ballot(3, 1), std::nullopt};
    const auto answer = acceptors.accept(node(1), node(1), fast);
    EXPECT_EQ(!answer.refused, taken);
    if (!taken) {
      EXPECT_EQ(answer.refused.value_or(Refusal{}).higher, floor);
    }
    EXPECT_EQ(text(*state_of(acceptors, 1, "k").value), taken ? "w" : "v");
  }
}

TEST(AgreementForgetFloor, AnAcceptRaisesItNeverLowersItAndNeverToItsOwnBallot) {
  Acceptors acceptors;
  const auto accept = [&](Ballot at, Ballot floor, bool asks = true) {
    Accept out{three, std::nullopt, slot, at, {bytes("k")}, {bytes("v")}, {at}, std::nullopt, std::nullopt};
    if (asks) out.raise_stamp = 0;
    out.forget_floor = floor;
    const auto answer = acceptors.accept(node(1), node(1), out);
    EXPECT_FALSE(answer.refused);
    return answer;
  };
  EXPECT_EQ(accept(ballot(4, 1), ballot(3, 1)).forget_floor, ballot(3, 1));
  EXPECT_EQ(acceptors.slots[node(1)].forget_floor, ballot(3, 1));
  EXPECT_EQ(accept(ballot(5, 1), ballot(2, 1)).forget_floor, ballot(3, 1));
  EXPECT_EQ(accept(ballot(6, 1), ballot(6, 1)).forget_floor, ballot(3, 1));
  EXPECT_EQ(accept(ballot(7, 1), ballot(9, 1)).forget_floor, ballot(3, 1));
  // One that does not ask neither raises it nor is told it.
  EXPECT_EQ(accept(ballot(8, 1), ballot(7, 1), false).forget_floor, Ballot{});
  EXPECT_EQ(acceptors.slots[node(1)].forget_floor, ballot(3, 1));
}

TEST(AgreementForgetFloor, AnAcceptSentAgainIsToldItAsItIsNow) {
  Acceptors acceptors;
  Accept accept{three, std::nullopt, slot, ballot(1, 1), {bytes("k")}, {bytes("v")}, {ballot(1, 1)}, std::nullopt, std::nullopt};
  accept.raise_stamp = 0;
  ASSERT_FALSE(acceptors.accept(node(1), node(1), accept).refused);
  acceptors.slots[node(1)].forget_floor = ballot(5, 1);
  const auto again = acceptors.accept(node(1), node(1), accept);
  EXPECT_FALSE(again.refused);
  EXPECT_EQ(again.forget_floor, ballot(5, 1));
}

// A purge reaches its replicas one by one. Whoever is told the floor leaves it at a majority, so no later read is told less.
TEST(AgreementForgetFloor, AReadToldItByOnePromiserLeavesItAtAMajority) {
  for (const auto& order : {std::vector{node(1), node(2)}, std::vector{node(2), node(1)}}) {
    Acceptors acceptors;
    acceptors.slots[node(2)].forget_floor = ballot(3, 1);
    Attempt read(three, slot, ballot(4, 1), {bytes("h")}, identity_change(), {}, genesis);
    read.raise_stamp(0);
    drive(acceptors, read, node(1), order, order);
    ASSERT_EQ(read.phase(), Attempt::Phase::committed);
    EXPECT_EQ(read.forget_floor(), ballot(3, 1));
    EXPECT_EQ(acceptors.slots[node(1)].forget_floor, ballot(3, 1));
    EXPECT_EQ(acceptors.slots[node(3)].forget_floor, Ballot{});
    // What is stored for the absent name itself stays without one.
    EXPECT_EQ(state_of(acceptors, 1, "h").changed_at, Ballot{});
  }
}

TEST(AgreementForgetFloor, ATransferCarriesTheHighest) {
  Acceptors acceptors;
  ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("k")}, put("v")).phase(), Attempt::Phase::committed);
  acceptors.slots[node(1)].forget_floor = ballot(1, 1);
  acceptors.slots[node(2)].forget_floor = ballot(1, 2);
  auto transfer = Attempt::transfer(three, ReplicaSet::of({node(4), node(5), node(6)}, 2), slot, ballot(2, 1));
  transfer.raise_stamp(0);
  drive(acceptors, transfer, node(1));
  ASSERT_EQ(transfer.phase(), Attempt::Phase::committed);
  for (uint8_t n = 4; n <= 6; ++n) EXPECT_EQ(acceptors.slots[node(n)].forget_floor, ballot(1, 2)) << static_cast<int>(n);
}

// A value-less read with no accept is chosen only where its promisers agree on all it tells, the floor included.
TEST(AgreementForgetFloor, AValueLessReadOfAnAbsentNameSendsItsAcceptWhereThePromisersDisagreeOnIt) {
  const DeltaChange none = [](std::span<const Base> bases) { return Deltas{std::vector<std::optional<Bytes>>(bases.size()), {}}; };
  for (const bool present : {false, true})
    for (const bool agree : {false, true}) {
      SCOPED_TRACE(std::string(present ? "present" : "absent") + (agree ? " agreed" : " disagreed"));
      Acceptors acceptors;
      if (present) {
        ASSERT_EQ(run(acceptors, three, node(1), ballot(1, 1), {bytes("n")}, put("v")).phase(), Attempt::Phase::committed);
      }
      acceptors.slots[node(2)].forget_floor = ballot(2, 1);
      if (agree) acceptors.slots[node(1)].forget_floor = ballot(2, 1);
      auto read = Attempt::deltas(three, slot, ballot(3, 1), {bytes("n")}, none, genesis, node(1));
      read.raise_stamp(0);
      drive(acceptors, read, node(1), {node(1), node(2)}, {node(1), node(2)});
      ASSERT_EQ(read.phase(), Attempt::Phase::committed) << read.why();
      EXPECT_EQ(read.read_only(), present || agree);
      EXPECT_EQ(read.forget_floor(), ballot(2, 1));
      EXPECT_EQ(acceptors.slots[node(1)].forget_floor, present && !agree ? Ballot{} : ballot(2, 1));
    }
}

TEST(AgreementForgetFloor, AGuardOnAnAbsentNameHoldsAtExactlyIt) {
  for (const auto& [read, holds] : {std::pair{ballot(2, 1), true}, {Ballot{}, false}, {ballot(1, 1), false}, {ballot(2, 2), false}}) {
    SCOPED_TRACE(std::to_string(read.counter) + (holds ? " holds" : " fails"));
    Acceptors acceptors;
    // Told by one promiser of the majority.
    acceptors.slots[node(2)].forget_floor = ballot(2, 1);
    auto attempt = guarded(three, ballot(5, 2), {bytes("k")}, put("x"), {Guard{bytes("h"), read}});
    attempt.raise_stamp(0);
    drive(acceptors, attempt, node(2), {node(1), node(2)}, {node(1), node(2)});
    EXPECT_EQ(attempt.phase(), holds ? Attempt::Phase::committed : Attempt::Phase::refused) << attempt.why();
    EXPECT_EQ(attempt.guard_failed(), !holds);
  }
}

// A set with a replica that keeps none is not asked for it: an absent name reads, and is guarded, as it was in 0.15.0.
TEST(AgreementForgetFloor, AGuardWhereItWasNotAskedForIsJudgedByTheNameAlone) {
  Acceptors acceptors;
  forget_floors(acceptors, ballot(2, 1));
  auto attempt = guarded(three, ballot(5, 2), {bytes("k")}, put("x"), {Guard{bytes("h"), Ballot{}}});
  drive(acceptors, attempt, node(2));
  EXPECT_EQ(attempt.phase(), Attempt::Phase::committed) << attempt.why();
  EXPECT_EQ(attempt.forget_floor(), Ballot{});
}

// The floor trails the guards, and a message without it is the bytes it was.
TEST(AgreementWire, TheStampFloorTrailsAndAMessageWithoutItIsUnchanged) {
  const auto extends = [](const Bytes& plain, const Bytes& carried) {
    return plain.size() < carried.size() && std::equal(plain.begin(), plain.end(), carried.begin());
  };
  for (const auto& guards : {std::vector<Name>{}, std::vector<Name>{bytes("g")}}) {
    Prepare prepare{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, true, guards};
    const auto plain = encode(PrepareMessage{"mimir", prepare});
    EXPECT_EQ(decode_prepare(plain).prepare.raise_stamp, std::nullopt);
    prepare.raise_stamp = 0;
    const auto carried = encode(PrepareMessage{"mimir", prepare});
    EXPECT_TRUE(extends(plain, carried));
    EXPECT_EQ(decode_prepare(carried).prepare.raise_stamp, 0u);
    EXPECT_EQ(decode_prepare(carried).prepare.guards, guards);

    Accept accept{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
    accept.guards = guards;
    const auto plain_accept = encode(AcceptMessage{"mimir", accept});
    accept.raise_stamp = 1'000'000'000'000;
    const auto carried_accept = encode(AcceptMessage{"mimir", accept});
    EXPECT_TRUE(extends(plain_accept, carried_accept));
    EXPECT_EQ(decode_accept(carried_accept).accept.raise_stamp, 1'000'000'000'000u);
    EXPECT_EQ(decode_accept(carried_accept).accept.guards, guards);
  }
  for (const bool guarded : {false, true}) {
    PrepareAnswer answer{std::nullopt, three, std::nullopt, {}, {NameState{}}};
    if (guarded) answer.guards = {GuardState{ballot(2, 2), ballot(1, 1), true, false}};
    const auto plain = encode(answer);
    EXPECT_EQ(decode_prepare_answer(plain).stamp_floor, std::nullopt);
    answer.stamp_floor = 7;
    const auto carried = encode(answer);
    EXPECT_TRUE(extends(plain, carried));
    EXPECT_EQ(decode_prepare_answer(carried).stamp_floor, 7u);
    EXPECT_EQ(decode_prepare_answer(carried).guards, answer.guards);
  }
  AcceptAnswer taken;
  const auto plain = encode(taken);
  EXPECT_EQ(decode_accept_answer(plain).stamp_floor, std::nullopt);
  taken.stamp_floor = 7;
  EXPECT_TRUE(extends(plain, encode(taken)));
  EXPECT_EQ(decode_accept_answer(encode(taken)).stamp_floor, 7u);
  // A transfer asks too, and a fast accept.
  Prepare transfer{three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(4, 1), {}};
  transfer.raise_stamp = 3;
  EXPECT_EQ(decode_prepare(encode(PrepareMessage{"mimir", transfer})).prepare.raise_stamp, 3u);
  Accept fast{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, ballot(3, 1), std::nullopt};
  fast.raise_stamp = 3;
  EXPECT_EQ(decode_accept(encode(AcceptMessage{"mimir", fast})).accept.raise_stamp, 3u);
}

TEST(AgreementWire, RefusesAStampFloorCutShortOrOnARefusal) {
  AcceptAnswer taken;
  taken.stamp_floor = 7;
  auto cut = encode(taken);
  cut.pop_back();
  EXPECT_THROW(decode_accept_answer(cut), net::DecodeError);
  // An accept's refusal tells it where a stamp at or below it was refused (0.16.0); a prepare's never does.
  taken.refused = Refusal{"no", std::nullopt, std::nullopt, std::nullopt};
  const auto refused = decode_accept_answer(encode(taken));
  EXPECT_TRUE(refused.refused);
  EXPECT_EQ(refused.stamp_floor, 7u);
  taken.refused.reset();
  taken.need_whole = {0};
  EXPECT_THROW(decode_accept_answer(encode(taken)), net::DecodeError);
  PrepareAnswer promised;
  promised.stamp_floor = 7;
  promised.refused = Refusal{"no", std::nullopt, std::nullopt, std::nullopt};
  EXPECT_THROW(decode_prepare_answer(encode(promised)), net::DecodeError);
}

// One advert answers for both floors, so the forget floor is written with the stamp's and never alone.
TEST(AgreementWire, TheForgetFloorFollowsTheStampAndIsNeverAlone) {
  PrepareAnswer promised{std::nullopt, three, std::nullopt, {}, {NameState{}}};
  AcceptAnswer taken;
  Accept accept{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
  const auto plain_promised = encode(promised);
  const auto plain_taken = encode(taken);
  const auto plain_accept = encode(AcceptMessage{"mimir", accept});
  promised.forget_floor = taken.forget_floor = accept.forget_floor = ballot(3, 2);
  EXPECT_EQ(encode(promised), plain_promised);
  EXPECT_EQ(encode(taken), plain_taken);
  EXPECT_EQ(encode(AcceptMessage{"mimir", accept}), plain_accept);
  promised.stamp_floor = taken.stamp_floor = accept.raise_stamp = 7;
  const auto carried_promised = encode(promised);
  const auto carried_taken = encode(taken);
  const auto carried_accept = encode(AcceptMessage{"mimir", accept});
  EXPECT_EQ(decode_prepare_answer(carried_promised).forget_floor, ballot(3, 2));
  EXPECT_EQ(decode_accept_answer(carried_taken).forget_floor, ballot(3, 2));
  EXPECT_EQ(decode_accept(carried_accept).accept.forget_floor, ballot(3, 2));
  // Cut anywhere after the plain message, the stamp alone included, it is refused.
  const auto cut = [](const Bytes& whole, size_t size) { return Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)); };
  for (size_t size = plain_promised.size() + 1; size < carried_promised.size(); ++size)
    EXPECT_THROW(decode_prepare_answer(cut(carried_promised, size)), net::DecodeError) << size;
  for (size_t size = plain_taken.size() + 1; size < carried_taken.size(); ++size)
    EXPECT_THROW(decode_accept_answer(cut(carried_taken, size)), net::DecodeError) << size;
  for (size_t size = plain_accept.size() + 1; size < carried_accept.size(); ++size)
    EXPECT_THROW(decode_accept(cut(carried_accept, size)), net::DecodeError) << size;
}

// A stamped change's accept (0.16.0) carries its stamp after the floors, with or without a prefix, on the fast path too; cut short,
// with a form past both, without the floors, or on a transfer, it is refused.
TEST(AgreementWire, AStampedAcceptCarriesItsStampAfterTheFloors) {
  Accept accept{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
  accept.raise_stamp = 0;
  const auto unstamped = encode(AcceptMessage{"mimir", accept});
  accept.stamp = 9;
  const auto stamped = encode(AcceptMessage{"mimir", accept});
  ASSERT_LT(unstamped.size(), stamped.size());
  EXPECT_TRUE(std::equal(unstamped.begin(), unstamped.end(), stamped.begin()));
  EXPECT_EQ(decode_accept(stamped).accept.stamp, 9u);
  EXPECT_FALSE(decode_accept(stamped).accept.prefix);
  for (size_t size = unstamped.size() + 1; size < stamped.size(); ++size)
    EXPECT_THROW(decode_accept(Bytes(stamped.begin(), stamped.begin() + static_cast<std::ptrdiff_t>(size))), net::DecodeError) << size;
  accept.prefix = bytes("p/");
  const auto both = decode_accept(encode(AcceptMessage{"mimir", accept})).accept;
  EXPECT_EQ(both.stamp, 9u);
  EXPECT_EQ(both.prefix, bytes("p/"));
  accept.stamp.reset();
  const auto prefixed = decode_accept(encode(AcceptMessage{"mimir", accept})).accept;
  EXPECT_FALSE(prefixed.stamp);
  EXPECT_EQ(prefixed.prefix, bytes("p/"));
  for (const uint8_t form : {uint8_t{0}, uint8_t{4}}) {
    auto bad = stamped;
    bad[unstamped.size()] = form;
    EXPECT_THROW(decode_accept(bad), net::DecodeError) << int{form};
  }
  Accept fast{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, ballot(3, 1), std::nullopt};
  fast.raise_stamp = 0;
  fast.stamp = 9;
  EXPECT_EQ(decode_accept(encode(AcceptMessage{"mimir", fast})).accept.stamp, 9u);
  Accept bare{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
  bare.stamp = 9;
  EXPECT_THROW(encode(AcceptMessage{"mimir", bare}), std::invalid_argument);
  Accept moving{three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(4, 1), {}, {}, {}, std::nullopt, std::nullopt};
  moving.raise_stamp = 0;
  moving.stamp = 9;
  EXPECT_THROW(decode_accept(encode(AcceptMessage{"mimir", moving})), net::DecodeError);
}

// No acceptor promises a ballot at or below its floor, so no honest proposer is told one that high.
TEST(AgreementWire, RefusesAnAcceptWhoseForgetFloorIsNotBelowItsBallot) {
  Accept accept{three, std::nullopt, slot, ballot(4, 1), {bytes("k")}, {bytes("v")}, {ballot(4, 1)}, std::nullopt, std::nullopt};
  accept.raise_stamp = 0;
  for (const auto& floor : {ballot(4, 1), ballot(4, 2), ballot(9, 1)}) {
    accept.forget_floor = floor;
    EXPECT_THROW(decode_accept(encode(AcceptMessage{"mimir", accept})), net::DecodeError);
  }
  accept.forget_floor = ballot(3, 9);
  EXPECT_EQ(decode_accept(encode(AcceptMessage{"mimir", accept})).accept.forget_floor, ballot(3, 9));
}

// The fencing token's bytes order as the ballots do.
// The prefix guard at the proposer.

// What a majority holds under `prefix`, read as a caller reads it when nothing is uncertain.
Bytes read_at(Acceptors& acceptors, const std::string& prefix) {
  auto merged =
      merge(three.nodes, {acceptors.page(node(1), bytes(prefix)), acceptors.page(node(2), bytes(prefix)), acceptors.page(node(3), bytes(prefix))}, three);
  return revised(bytes(prefix), {merged.forget_floor, merged.entries});
}

Attempt prefixed(Ballot b, const std::string& name, Change change, const std::string& prefix, const Bytes& at, std::vector<std::pair<Ballot, Bytes>> own = {},
                 std::optional<std::vector<PrefixEntry>> before = std::nullopt) {
  Attempt attempt(three, slot, b, {bytes(name)}, std::move(change), {}, genesis);
  attempt.own(std::move(own));
  attempt.guard_prefix({bytes(prefix), at}, [prefix](const PrefixHeld& held) { return revised(bytes(prefix), held); }, std::move(before));
  return attempt;
}

TEST(AgreementPrefixGuard, AnUnchangedPrefixLetsTheChangeCommitWithNothingMoreAsked) {
  for (const auto* name : {"k", "a/1", "a/new"}) {
    SCOPED_TRACE(name);
    Acceptors acceptors;
    run(acceptors, three, node(1), ballot(1, 1), {bytes("a/1")}, put("v"));
    run(acceptors, three, node(1), ballot(2, 1), {bytes("b/1")}, put("v"));
    const auto at = read_at(acceptors, "a/");
    auto attempt = prefixed(ballot(3, 2), name, put("x"), "a/", at);
    EXPECT_EQ(attempt.prepare().prefix, bytes("a/"));
    EXPECT_TRUE(attempt.prepare().raise_stamp) << "the floors are asked for";
    attempt.on_prepare(node(1), acceptors.prepare(node(1), node(2), attempt.prepare()));
    const auto accept = attempt.on_prepare(node(2), acceptors.prepare(node(2), node(2), attempt.prepare()));
    ASSERT_TRUE(accept);
    EXPECT_EQ(accept->prefix, bytes("a/"));
    for (const uint8_t each : std::initializer_list<uint8_t>{1, 2}) attempt.on_accept(node(each), acceptors.accept(node(each), node(2), *accept));
    EXPECT_EQ(attempt.phase(), Attempt::Phase::committed) << attempt.why();
    EXPECT_FALSE(attempt.prefix_failed());
  }
}

TEST(AgreementPrefixGuard, AnythingAlteredUnderThePrefixRefusesItAndNothingBesideItDoes) {
  struct Case {
    const char* name;
    bool clear;
    bool refused;
  };
  for (const auto& each : {Case{"a/1", false, true}, Case{"a/1", true, true}, Case{"a/new", false, true}, Case{"b/new", false, false}}) {
    SCOPED_TRACE(std::string(each.name) + (each.clear ? " cleared" : " written"));
    Acceptors acceptors;
    run(acceptors, three, node(1), ballot(1, 1), {bytes("a/1")}, put("v"));
    const auto at = read_at(acceptors, "a/");
    const Change clear = [](std::span<const std::optional<Bytes>>) { return Changed{{std::nullopt}, {}}; };
    run(acceptors, three, node(1), ballot(2, 1), {bytes(each.name)}, each.clear ? clear : put("w"));
    auto attempt = prefixed(ballot(3, 2), "k", put("x"), "a/", at);
    drive(acceptors, attempt, node(2));
    ASSERT_EQ(attempt.phase(), each.refused ? Attempt::Phase::refused : Attempt::Phase::committed) << attempt.why();
    EXPECT_EQ(attempt.prefix_failed(), each.refused);
    EXPECT_EQ(attempt.guard_failed(), each.refused);
    EXPECT_EQ(state_of(acceptors, 1, "k").accepted.zero(), each.refused);
    if (each.refused) {
      EXPECT_EQ(attempt.why(), "a name under the guard's prefix was altered since its revision");
      EXPECT_EQ(attempt.prefix_found(), read_at(acceptors, "a/"));
    }
  }
}

// One promiser missed a committed write under the prefix: the revisions differ, and what they hold together is judged.
TEST(AgreementPrefixGuard, PromisersThatDifferAreCompared) {
  for (const bool since : {false, true}) {
    SCOPED_TRACE(since ? "read before it" : "read after it");
    Acceptors acceptors;
    run(acceptors, three, node(1), ballot(1, 1), {bytes("a/1")}, put("v"));
    const auto before = read_at(acceptors, "a/");
    Attempt write(three, slot, ballot(2, 1), {bytes("a/2")}, put("w"), {}, genesis);
    drive(acceptors, write, node(1), {node(1), node(2)}, {node(1), node(2)});
    ASSERT_EQ(write.phase(), Attempt::Phase::committed);
    const auto after = read_at(acceptors, "a/");
    auto attempt = prefixed(ballot(3, 2), "k", put("x"), "a/", since ? before : after);
    attempt.on_prepare(node(3), acceptors.prepare(node(3), node(2), attempt.prepare()));
    EXPECT_FALSE(attempt.on_prepare(node(1), acceptors.prepare(node(1), node(2), attempt.prepare())));
    ASSERT_EQ(attempt.phase(), Attempt::Phase::comparing);
    EXPECT_EQ(attempt.comparing(), (std::vector<identity::NodeId>{node(3), node(1)}));
    // A node not asked, and one that has told, are passed over.
    EXPECT_FALSE(attempt.told_prefix(node(2), acceptors.page(node(2), bytes("a/"))));
    EXPECT_FALSE(attempt.told_prefix(node(3), acceptors.page(node(3), bytes("a/"))));
    EXPECT_FALSE(attempt.told_prefix(node(3), acceptors.page(node(3), bytes("a/"))));
    ASSERT_EQ(attempt.phase(), Attempt::Phase::comparing);
    const auto accept = attempt.told_prefix(node(1), acceptors.page(node(1), bytes("a/")));
    EXPECT_EQ(accept.has_value(), !since);
    EXPECT_EQ(attempt.phase(), since ? Attempt::Phase::refused : Attempt::Phase::accepting);
    EXPECT_EQ(attempt.prefix_failed(), since);
    if (since) {
      EXPECT_EQ(attempt.prefix_found(), after);
    }
    EXPECT_FALSE(attempt.told_prefix(node(1), acceptors.page(node(1), bytes("a/")))) << "no longer comparing";
  }
}

TEST(AgreementPrefixGuard, APromiserThatDoesNotTellEndsTheAttemptForAnother) {
  Acceptors acceptors;
  Attempt write(three, slot, ballot(2, 1), {bytes("a/2")}, put("w"), {}, genesis);
  drive(acceptors, write, node(1), {node(1), node(2)}, {node(1), node(2)});
  auto attempt = prefixed(ballot(3, 2), "k", put("x"), "a/", read_at(acceptors, "a/"));
  attempt.untold_prefix("too soon");
  EXPECT_EQ(attempt.phase(), Attempt::Phase::preparing);
  attempt.on_prepare(node(3), acceptors.prepare(node(3), node(2), attempt.prepare()));
  attempt.on_prepare(node(1), acceptors.prepare(node(1), node(2), attempt.prepare()));
  ASSERT_EQ(attempt.phase(), Attempt::Phase::comparing);
  attempt.untold_prefix("no answer");
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_EQ(attempt.why(), "no answer");
  EXPECT_FALSE(attempt.prefix_failed());
  EXPECT_FALSE(attempt.guard_failed());
  EXPECT_TRUE(attempt.comparing().empty());
}

// The change writes under its own prefix, its accept is taken and the answers are lost: the retry passes its own guard, whether the
// name was there before or not, and wherever the accept was taken. Another's write since fails it.
TEST(AgreementPrefixGuard, ARetryJudgesItsOwnEarlierWriteAsItFoundTheName) {
  for (const auto* name : {"a/1", "a/new"})
    for (const std::vector<identity::NodeId>& took : {std::vector{node(1)}, std::vector{node(1), node(2)}, std::vector{node(1), node(2), node(3)}})
      for (const bool another : {false, true}) {
        SCOPED_TRACE(std::string(name) + " taken by " + std::to_string(took.size()) + (another ? ", another since" : ""));
        Acceptors acceptors;
        run(acceptors, three, node(1), ballot(1, 1), {bytes("a/1")}, put("v"));
        const auto at = read_at(acceptors, "a/");
        auto first = prefixed(ballot(3, 2), name, put("x"), "a/", at);
        std::optional<Accept> accept;
        for (const uint8_t each : std::initializer_list<uint8_t>{1, 2, 3})
          if (auto next = first.on_prepare(node(each), acceptors.prepare(node(each), node(2), first.prepare()))) accept = next;
        ASSERT_TRUE(accept);
        for (const auto& each : took) ASSERT_FALSE(acceptors.accept(each, node(2), *accept).refused);
        ASSERT_TRUE(first.prefix_before());
        EXPECT_EQ(first.prefix_before()->size(), name == std::string("a/1") ? 1u : 0u);
        if (another) {
          ASSERT_EQ(run(acceptors, three, node(1), ballot(4, 1), {bytes("a/other")}, put("w")).phase(), Attempt::Phase::committed);
        }
        auto second = prefixed(ballot(5, 2), name, put("x"), "a/", at, {{ballot(3, 2), {}}}, first.prefix_before());
        drive(acceptors, second, node(2));
        EXPECT_EQ(second.phase(), another ? Attempt::Phase::refused : Attempt::Phase::committed) << second.why();
        EXPECT_EQ(second.prefix_failed(), another);
        EXPECT_EQ(second.prefix_before(), first.prefix_before()) << "one state for every retry";
      }
}

TEST(AgreementPrefixGuard, IsSetOnAPlainChangeBeforeItIsAnswered) {
  const auto revise = [](const PrefixHeld& held) { return revised(bytes("a/"), held); };
  const PrefixGuard guard{bytes("a/"), {1, 2}};
  auto transfer = Attempt::transfer(three, ReplicaSet::of({node(1), node(2), node(3)}, 2), slot, ballot(1, 1));
  EXPECT_THROW(transfer.guard_prefix(guard, revise), std::invalid_argument);
  Attempt plain_change(three, slot, ballot(1, 1), {bytes("k")}, put("x"), {}, genesis);
  EXPECT_THROW(plain_change.guard_prefix({bytes("a/"), {}}, revise), std::invalid_argument);
  EXPECT_THROW(plain_change.guard_prefix(guard, {}), std::invalid_argument);
  Acceptors acceptors;
  plain_change.on_prepare(node(1), acceptors.prepare(node(1), node(1), plain_change.prepare()));
  EXPECT_THROW(plain_change.guard_prefix(guard, revise), std::invalid_argument);
}

// An answer with no revision where one was asked for is no promise of it.
TEST(AgreementPrefixGuard, AnAnswerThatTellsNoRevisionIsARefusal) {
  Acceptors acceptors;
  auto attempt = prefixed(ballot(3, 2), "k", put("x"), "a/", read_at(acceptors, "a/"));
  for (const uint8_t each : std::initializer_list<uint8_t>{1, 2}) {
    auto answer = acceptors.prepare(node(each), node(2), attempt.prepare());
    answer.revision.clear();
    EXPECT_FALSE(attempt.on_prepare(node(each), answer));
  }
  EXPECT_EQ(attempt.phase(), Attempt::Phase::refused);
  EXPECT_FALSE(attempt.prefix_failed());
}

TEST(AgreementWire, APrefixTrailsTheFloorsAndIsNeverWithoutThem) {
  for (const auto* prefix : {"", "a/"}) {
    SCOPED_TRACE(prefix);
    PrepareMessage prepare{"mimir", plain(ballot(5, 2), "k"), 7};
    prepare.prepare.raise_stamp = 0;
    const auto without = encode(prepare);
    EXPECT_FALSE(decode_prepare(without).prepare.prefix);
    prepare.prepare.prefix = bytes(prefix);
    const auto with = encode(prepare);
    ASSERT_GT(with.size(), without.size());
    EXPECT_TRUE(std::equal(without.begin(), without.end(), with.begin())) << "the same message, and the prefix after it";
    EXPECT_EQ(decode_prepare(with).prepare.prefix, bytes(prefix));
    prepare.prepare.guards = {bytes("g")};
    EXPECT_EQ(decode_prepare(encode(prepare)).prepare.prefix, bytes(prefix));
    EXPECT_EQ(decode_prepare(encode(prepare)).prepare.guards, prepare.prepare.guards);
    prepare.prepare.raise_stamp.reset();
    EXPECT_THROW(encode(prepare), std::invalid_argument);

    AcceptMessage accept{"mimir", write(ballot(5, 2), "k"), 7};
    accept.accept.raise_stamp = 9;
    accept.accept.forget_floor = ballot(1, 1);
    EXPECT_FALSE(decode_accept(encode(accept)).accept.prefix);
    accept.accept.prefix = bytes(prefix);
    const auto taken = decode_accept(encode(accept)).accept;
    EXPECT_EQ(taken.prefix, bytes(prefix));
    EXPECT_EQ(taken.forget_floor, ballot(1, 1));
    accept.accept.fast_from = ballot(4, 2);
    EXPECT_THROW(decode_accept(encode(accept)), net::DecodeError);
    accept.accept.raise_stamp.reset();
    EXPECT_THROW(encode(accept), std::invalid_argument);
  }
  PrepareMessage moving{"mimir", Prepare{three, ReplicaSet::of({node(1), node(2), node(3), node(4)}, 2), slot, ballot(5, 2), {}}, 7};
  moving.prepare.raise_stamp = 0;
  moving.prepare.prefix = bytes("a/");
  EXPECT_THROW(decode_prepare(encode(moving)), net::DecodeError);
  moving.prepare.prefix = Bytes(max_name + 1, 'a');
  EXPECT_THROW(encode(moving), std::invalid_argument);
}

TEST(AgreementWire, ARevisionFollowsTheFloorsAndIsNeverEmpty) {
  PrepareAnswer answer;
  answer.stamp_floor = 3;
  const auto without = encode(answer);
  EXPECT_TRUE(decode_prepare_answer(without).revision.empty());
  answer.revision = Bytes(max_revision, 0x5a);
  EXPECT_EQ(decode_prepare_answer(encode(answer)).revision, answer.revision);
  answer.revision.push_back(0);
  EXPECT_THROW(encode(answer), std::invalid_argument);
  answer.revision = {1};
  answer.stamp_floor.reset();
  EXPECT_THROW(encode(answer), std::invalid_argument);
  auto empty = without;
  empty.insert(empty.end(), 4, 0);
  EXPECT_THROW(decode_prepare_answer(empty), net::DecodeError);
}

TEST(AgreementWire, APrefixPageAndItsAnswerAreReadAsWritten) {
  for (const auto& after : {std::optional<Name>{}, std::optional<Name>{bytes("a/b")}}) {
    const PrefixMessage message{"mimir", 7, three, slot, bytes("a/"), after, 10};
    const auto out = decode_prefix(encode(message));
    EXPECT_EQ(out.space, "mimir");
    EXPECT_EQ(out.table, 7u);
    EXPECT_EQ(out.set, three);
    EXPECT_EQ(out.slot, slot);
    EXPECT_EQ(out.prefix, bytes("a/"));
    EXPECT_EQ(out.after, after);
    EXPECT_EQ(out.limit, 10u);
  }
  PrefixAnswer answer;
  answer.served = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  answer.pending_from = three;
  answer.held.forget_floor = ballot(2, 1);
  answer.held.entries = {{bytes("a/b"), ballot(5, 1), ballot(4, 1), true, true},
                         {bytes("a/c"), ballot(6, 2), ballot(6, 2), true, false},
                         {bytes("a/d"), ballot(3, 3), ballot(3, 3), false, false}};
  answer.more = true;
  const auto out = decode_prefix_answer(encode(answer));
  EXPECT_FALSE(out.refused);
  EXPECT_EQ(out.served, answer.served);
  EXPECT_EQ(out.pending_from, three);
  EXPECT_EQ(out.held.forget_floor, ballot(2, 1));
  EXPECT_EQ(out.held.entries, answer.held.entries);
  EXPECT_TRUE(out.more);
  PrefixAnswer refused;
  refused.refused = Refusal{"no", ballot(9, 1), three, std::nullopt};
  const auto why = decode_prefix_answer(encode(refused));
  ASSERT_TRUE(why.refused);
  EXPECT_EQ(why.refused->why, "no");
  EXPECT_EQ(why.refused->serving, three);
}

TEST(AgreementWire, RefusesAPrefixPageThatCannotBe) {
  PrefixMessage message{"mimir", 7, three, slot, bytes("a/"), std::nullopt, 0};
  EXPECT_THROW(decode_prefix(encode(message)), net::DecodeError);
  message.limit = max_names_page + 1;
  EXPECT_THROW(decode_prefix(encode(message)), net::DecodeError);
  message.limit = max_names_page;
  EXPECT_EQ(decode_prefix(encode(message)).limit, max_names_page);
  // The start's presence is the byte before the limit.
  auto present = encode(message);
  present[present.size() - 5] = 2;
  EXPECT_THROW(decode_prefix(present), net::DecodeError);
  message.after = bytes("b");
  EXPECT_THROW(decode_prefix(encode(message)), net::DecodeError);

  const PrefixEntry good{bytes("a/b"), ballot(5, 1), ballot(4, 1), true, false};
  const auto page = [](std::vector<PrefixEntry> entries, bool more = false) {
    PrefixAnswer out;
    out.held.entries = std::move(entries);
    out.more = more;
    return encode(out);
  };
  EXPECT_EQ(decode_prefix_answer(page({good}, true)).held.entries.size(), 1u);
  EXPECT_THROW(decode_prefix_answer(page({}, true)), net::DecodeError) << "more to come after no name";
  EXPECT_THROW(decode_prefix_answer(page({good, good})), net::DecodeError) << "a name twice";
  EXPECT_THROW(decode_prefix_answer(page({{bytes("a/b"), Ballot{}, Ballot{}, false, false}})), net::DecodeError) << "never accepted";
  EXPECT_THROW(decode_prefix_answer(page({{bytes("a/b"), ballot(5, 1), ballot(6, 1), true, false}})), net::DecodeError) << "altered above its ballot";
  EXPECT_THROW(decode_prefix_answer(page({{bytes("a/b"), ballot(5, 1), ballot(5, 1), false, true}})), net::DecodeError) << "an intent on nothing";
  EXPECT_THROW(decode_prefix_answer(page({}, true)), net::DecodeError) << "more past no name";
  auto flags = page({good});
  flags[flags.size() - 2] = 4;
  EXPECT_THROW(decode_prefix_answer(flags), net::DecodeError);
  auto more = page({good});
  more.back() = 2;
  EXPECT_THROW(decode_prefix_answer(more), net::DecodeError);
  std::vector<PrefixEntry> many;
  for (uint32_t i = 0; i <= max_names_page; ++i)
    many.push_back({{'a', static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i)}, ballot(1, 1), ballot(1, 1), true, false});
  EXPECT_THROW(decode_prefix_answer(page(many)), net::DecodeError);
  many.pop_back();
  EXPECT_EQ(decode_prefix_answer(page(many)).held.entries.size(), max_names_page);
  PrefixAnswer unrecorded;
  unrecorded.pending_from = three;
  EXPECT_THROW(decode_prefix_answer(encode(unrecorded)), net::DecodeError);
  PrefixAnswer refused;
  refused.refused = Refusal{"no", std::nullopt, std::nullopt, std::nullopt};
  auto tells = encode(refused);
  tells.push_back(0);
  EXPECT_THROW(decode_prefix_answer(tells), net::DecodeError) << "a refusal that tells anything else";
}

// A catching-up node's read (0.16.0): its store refuses to vote, so it is asked nothing, and the read commits once
// the others that answered may decide without it, so that they meet every deciding half of the set. This node's state, wiped or kept, is never counted.

// Nodes 1 to `size`, the catch-up tests' genesis set.
ReplicaSet first(uint8_t size) {
  std::vector<identity::NodeId> nodes;
  for (uint8_t n = 1; n <= size; ++n) nodes.push_back(node(n));
  return ReplicaSet::of(nodes, 0);
}

Attempt catching(const ReplicaSet& set, Ballot b, const identity::NodeId& self) {
  Attempt out(set, slot, b, {bytes("k")}, identity_change(), {}, set);
  out.catching_up(self);
  return out;
}

Attempt written(Acceptors& acceptors, const ReplicaSet& set, const identity::NodeId& from, Ballot b, Change change) {
  Attempt out(set, slot, b, {bytes("k")}, std::move(change), {}, set);
  drive(acceptors, out, from);
  return out;
}

// What the catching-up node keeps of a committed read, as Agreement::catch_up_on() installs it: at the read's ballot,
// any higher promise it kept left as it is.
void install(Acceptors& acceptors, const identity::NodeId& at, const Attempt& read) {
  auto held = acceptors.load(at, read.names(), false);
  const auto& b = read.prepare().ballot;
  for (size_t i = 0; i < held.states.size(); ++i)
    held.states[i] = AcceptorState{
        std::max(held.states[i].promised, b), b,    read.values()[i], read.changed_at()[i], {}, read.values()[i].has_value(), std::nullopt, {}, {},
        read.prepare().set.version,           false};
  held.slot.served = read.prepare().set;
  held.floor = std::max(held.floor, b);
  acceptors.keep(at, held);
}

void wipe(Acceptors& acceptors, const identity::NodeId& at) {
  acceptors.held.erase(at);
  acceptors.slots.erase(at);
  acceptors.floor.erase(at);
}

std::vector<identity::NodeId> some(const std::vector<identity::NodeId>& nodes, size_t count) { return {nodes.begin(), nodes.begin() + count}; }

TEST(CatchUp, ItCommitsOnceTheOthersDecideWithoutItAndOddSetsAreUnchanged) {
  const std::map<uint8_t, size_t> needed{{2, 1}, {3, 2}, {4, 2}, {5, 3}};
  for (const auto& [size, need] : needed) {
    const auto set = first(size);
    // Its last member catches up. A set of odd size needs a majority of the set from the others, as before 0.16.0.
    const auto self = node(size);
    if (size % 2) {
      EXPECT_EQ(need, size / 2 + 1u) << size;
    }
    Acceptors acceptors;
    acceptors.founders = set;
    ASSERT_EQ(written(acceptors, set, node(2), ballot(1, 2), put("v")).phase(), Attempt::Phase::committed) << size;
    wipe(acceptors, self);
    auto short_of = catching(set, ballot(5, size), self);
    const auto others = short_of.recipients();
    ASSERT_EQ(others.size(), size - 1u) << size;
    EXPECT_EQ(std::find(others.begin(), others.end(), self), others.end()) << "the catching-up node is asked nothing";
    if (need > 1) drive(acceptors, short_of, self, some(others, need - 1), some(others, need - 1));
    EXPECT_NE(short_of.phase(), Attempt::Phase::committed) << size;
    auto enough = catching(set, ballot(6, size), self);
    drive(acceptors, enough, self, some(others, need), some(others, need));
    ASSERT_EQ(enough.phase(), Attempt::Phase::committed) << size;
    ASSERT_TRUE(enough.values()[0]);
    EXPECT_EQ(text(*enough.values()[0]), "v");
  }
}

// The first of an even set decides with half of it, so the half without it does not tell what was decided: of four it
// needs every other, where the last needs the first and one more.
TEST(CatchUp, TheFirstOfFourNeedsEveryOther) {
  const auto set = first(4);
  Acceptors acceptors;
  acceptors.founders = set;
  // Decided by the first and node 2 alone.
  Attempt half(set, slot, ballot(1, 1), {bytes("k")}, put("v"), {}, set);
  drive(acceptors, half, node(1), {node(1), node(2)}, {node(1), node(2)});
  ASSERT_EQ(half.phase(), Attempt::Phase::committed);
  wipe(acceptors, node(1));
  auto two = catching(set, ballot(5, 1), node(1));
  drive(acceptors, two, node(1), {node(3), node(4)}, {node(3), node(4)});
  EXPECT_NE(two.phase(), Attempt::Phase::committed) << "it would have missed what was decided";
  auto all = catching(set, ballot(6, 1), node(1));
  drive(acceptors, all, node(1));
  ASSERT_EQ(all.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(all.values()[0]);
  EXPECT_EQ(text(*all.values()[0]), "v");
}

TEST(CatchUp, MoreOthersRefusingThanItCanSpareEndsIt) {
  // Of four, whose last catches up: the first and one more suffice, so one that is not the first may refuse, and the first
  // may not. Of two, the first is all there is.
  const std::map<uint8_t, std::vector<std::vector<uint8_t>>> ends{{2, {{1}}}, {4, {{2, 3}, {1}}}};
  for (const auto& [size, orders] : ends)
    for (const auto& refusing : orders) {
      const auto set = first(size);
      const auto self = node(size);
      Acceptors acceptors;
      acceptors.founders = set;
      for (uint8_t n = 1; n < size; ++n) acceptors.held[node(n)][Acceptors::key(bytes("k"))].promised = ballot(9, 2);
      auto read = catching(set, ballot(5, size), self);
      for (const auto n : refusing) {
        EXPECT_EQ(read.phase(), Attempt::Phase::preparing) << int{size} << " before " << int{n};
        read.on_prepare(node(n), acceptors.prepare(node(n), self, read.prepare()));
      }
      EXPECT_EQ(read.phase(), Attempt::Phase::refused) << int{size};
      ASSERT_TRUE(read.higher());
      EXPECT_EQ(*read.higher(), ballot(9, 2));
    }
}

TEST(CatchUp, ACompetitorBelowIsRefusedAboveSeesTheReadAndAboveDuringItWins) {
  for (const auto size : std::initializer_list<uint8_t>{2, 3, 4}) {
    const auto set = first(size);
    const auto need = size / 2 + size % 2;
    const auto self = node(size);
    Acceptors acceptors;
    acceptors.founders = set;
    ASSERT_EQ(written(acceptors, set, node(2), ballot(1, 2), put("v")).phase(), Attempt::Phase::committed) << size;
    wipe(acceptors, self);
    auto read = catching(set, ballot(5, size), self);
    const auto others = read.recipients();
    drive(acceptors, read, self, some(others, need), some(others, need));
    ASSERT_EQ(read.phase(), Attempt::Phase::committed) << size;
    install(acceptors, self, read);
    // Below the read's ballot: refused by every node it reached, and by this one, which installed at it.
    EXPECT_EQ(written(acceptors, set, node(2), ballot(3, 2), put("w")).phase(), Attempt::Phase::refused) << size;
    // Above it: every deciding half of the set, this node's included, sees what it read.
    uint64_t counter = 10;
    for (uint32_t mask = 0; mask < (1u << size); ++mask) {
      std::vector<identity::NodeId> half;
      for (uint8_t n = 0; n < size; ++n)
        if (mask & (1u << n)) half.push_back(node(n + 1));
      if (!set.may_decide(half)) continue;
      Attempt above(set, slot, ballot(++counter, 2), {bytes("k")}, identity_change(), {}, set);
      drive(acceptors, above, node(2), half, half);
      ASSERT_EQ(above.phase(), Attempt::Phase::committed) << size << " mask " << mask;
      ASSERT_TRUE(above.values()[0]);
      EXPECT_EQ(text(*above.values()[0]), "v") << size << " mask " << mask;
    }
  }
  for (const auto size : std::initializer_list<uint8_t>{2, 3, 4}) {
    const auto set = first(size);
    const auto need = size / 2 + size % 2;
    const auto self = node(size);
    Acceptors acceptors;
    acceptors.founders = set;
    ASSERT_EQ(written(acceptors, set, node(2), ballot(1, 2), put("v")).phase(), Attempt::Phase::committed) << size;
    wipe(acceptors, self);
    auto read = catching(set, ballot(5, size), self);
    const auto others = read.recipients();
    std::optional<Accept> accept;
    for (const auto& at : some(others, need))
      if (auto next = read.on_prepare(at, acceptors.prepare(at, self, read.prepare()))) accept = next;
    ASSERT_TRUE(accept) << size;
    // A competitor above the read promised between its prepare and its accept, by every other (the catching-up node
    // refuses to vote): the read's accept is refused, and the competitor commits, as the others decide.
    Attempt competitor(set, slot, ballot(7, 2), {bytes("k")}, put("w"), {}, set);
    drive(acceptors, competitor, node(2), others, others);
    for (auto due = read.due(); !due.empty(); due = read.due())
      for (const auto& at : due) read.on_accept(at, acceptors.accept(at, self, *accept));
    EXPECT_EQ(read.phase(), Attempt::Phase::refused) << size;
    EXPECT_EQ(competitor.phase(), Attempt::Phase::committed) << size;
    auto again = catching(set, ballot(9, size), self);
    drive(acceptors, again, self, some(others, need), some(others, need));
    ASSERT_EQ(again.phase(), Attempt::Phase::committed) << size;
    ASSERT_TRUE(again.values()[0]);
    EXPECT_EQ(text(*again.values()[0]), "w") << size;
  }
}

// A store that kept its promises across the restart (one that syncs later) catches up too. It is still asked nothing:
// the others it reads from meet every majority whether or not this node is in it, so what it kept counts for nothing,
// and the install keeps its higher promise rather than lowering it.
TEST(CatchUp, ANodeThatKeptItsPromisesIsNotCountedAndKeepsThem) {
  const auto set = first(3);
  Acceptors acceptors;
  acceptors.founders = set;
  ASSERT_EQ(written(acceptors, set, node(2), ballot(1, 2), put("v")).phase(), Attempt::Phase::committed);
  // Before the restart: an attempt accepted at this node alone, never chosen; then a later one's prepare reached it.
  Attempt lost(set, slot, ballot(6, 3), {bytes("k")}, put("x"), {}, set);
  drive(acceptors, lost, node(3), {node(1), node(2), node(3)}, {node(1)});
  ASSERT_NE(lost.phase(), Attempt::Phase::committed);
  Attempt later(set, slot, ballot(8, 3), {bytes("k")}, identity_change(), {}, set);
  ASSERT_FALSE(later.on_prepare(node(1), acceptors.prepare(node(1), node(3), later.prepare())));
  // The read below that promise commits on the two others, and the promise stays.
  auto read = catching(set, ballot(7, 1), node(1));
  drive(acceptors, read, node(1));
  ASSERT_EQ(read.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(read.values()[0]);
  EXPECT_EQ(text(*read.values()[0]), "v");
  EXPECT_EQ(read.accepted().size(), 2u);
  install(acceptors, node(1), read);
  EXPECT_EQ(acceptors.held[node(1)][Acceptors::key(bytes("k"))].promised, ballot(8, 3));
  // The later attempt goes on: its accept is taken here, and it carries what was read, never what was lost.
  auto accept = later.on_prepare(node(2), acceptors.prepare(node(2), node(3), later.prepare()));
  ASSERT_TRUE(accept);
  for (auto due = later.due(); !due.empty(); due = later.due())
    for (const auto& at : due)
      if (at != node(3)) later.on_accept(at, acceptors.accept(at, node(3), *accept));
  ASSERT_EQ(later.phase(), Attempt::Phase::committed);
  ASSERT_TRUE(later.values()[0]);
  EXPECT_EQ(text(*later.values()[0]), "v");
}

TEST(CatchUp, OnlyAPlainAttemptOfAMemberWithOthersCatchesUp) {
  EXPECT_THROW(catching(ReplicaSet::of({node(1)}, 0), ballot(1, 1), node(1)), std::invalid_argument) << "no other to read from";
  EXPECT_THROW(catching(first(2), ballot(1, 1), node(1)), std::invalid_argument) << "the first of two decides by itself";
  Attempt outside(first(3), slot, ballot(1, 1), {bytes("k")}, identity_change(), {}, first(3));
  EXPECT_THROW(outside.catching_up(node(9)), std::invalid_argument);
  auto transfer = Attempt::transfer(first(2), ReplicaSet::of({node(1), node(2), node(3)}, 1), slot, ballot(1, 1));
  EXPECT_THROW(transfer.catching_up(node(1)), std::invalid_argument);
  Acceptors acceptors;
  auto answered = catching(three, ballot(2, 1), node(1));
  answered.on_prepare(node(2), acceptors.prepare(node(2), node(1), answered.prepare()));
  EXPECT_THROW(answered.catching_up(node(1)), std::invalid_argument) << "set before the first answer";
}

TEST(AgreementWire, ABallotsBytesOrderAsItDoes) {
  EXPECT_LT(encode_ballot(ballot(1, 9)), encode_ballot(ballot(2, 1)));
  EXPECT_LT(encode_ballot(ballot(2, 1)), encode_ballot(ballot(2, 2)));
  EXPECT_EQ(encode_ballot(ballot(5, 5)), encode_ballot(ballot(5, 5)));
}

}  // namespace
}  // namespace dannan::agree
