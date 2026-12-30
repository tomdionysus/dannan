//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "dannan/cluster/step.h"
#include "dannan/net/codec.h"

// One step of the list's chain (the design's 4.1): the acceptor's rules, one attempt's rules, and both
// together under every order of delivery of two proposers.
namespace dannan::cluster {
namespace {

using Phase = StepAttempt::Phase;

NodeId step_node(uint8_t n) {
  NodeId id;
  id.bytes.back() = n;
  return id;
}

Bytes change_of(const std::string& text) { return {text.begin(), text.end()}; }

Chain founded_chain(const std::string& text = "founded") {
  Chain chain;
  EXPECT_TRUE(chain.append(link_record({.version = 1, .previous = {}}, change_of(text))));
  return chain;
}

Bytes next_record(const Chain& chain, const std::string& text) {
  return link_record({.version = chain.version() + 1, .previous = *chain.hash_at(chain.version())}, change_of(text));
}

StepBallot ballot_at(uint64_t counter, uint8_t node) { return {.counter = counter, .node = step_node(node), .epoch = step_node(100)}; }

StepAsk ask_out_of(const Chain& chain, const StepBallot& ballot, std::optional<Bytes> record = std::nullopt) {
  return {.founding = *chain.founding(), .out_of = chain.version(), .hash = *chain.hash_at(chain.version()), .ballot = ballot, .record = std::move(record)};
}

StepAnswer promise_of(std::optional<AcceptedStep> accepted = std::nullopt) {
  StepAnswer answer;
  answer.said = StepSaid::promised;
  answer.accepted = std::move(accepted);
  return answer;
}

StepAnswer said(StepSaid what) {
  StepAnswer answer;
  answer.said = what;
  return answer;
}

TEST(ClusterChain, TakesOnlyARecordThatFollowsItsNewest) {
  Chain chain;
  EXPECT_EQ(chain.version(), 0u);
  EXPECT_FALSE(chain.founding());
  EXPECT_FALSE(chain.append(change_of("short")));
  EXPECT_FALSE(chain.append(link_record({.version = 2, .previous = {}}, {})));
  chain = founded_chain();
  const Bytes second = next_record(chain, "two");
  EXPECT_FALSE(chain.append(link_record({.version = 2, .previous = {}}, {})));  // another record 1
  EXPECT_FALSE(chain.append(link_record({.version = 3, .previous = *chain.hash_at(1)}, {})));
  EXPECT_EQ(chain.version(), 1u);
  EXPECT_TRUE(chain.append(second));
  EXPECT_FALSE(chain.append(second));
  EXPECT_EQ(chain.version(), 2u);
  EXPECT_EQ(chain.hash_at(2), hash_record(second));
  EXPECT_FALSE(chain.hash_at(0));
  EXPECT_FALSE(chain.hash_at(3));
  EXPECT_EQ(chain.above(1), std::vector<Bytes>{second});
  EXPECT_EQ(chain.above(0).size(), 2u);
  EXPECT_TRUE(chain.above(2).empty());
}

TEST(ClusterStep, AMemberPromisesThenAcceptsAndEachIsToBeKept) {
  const Chain chain = founded_chain();
  const Bytes record = next_record(chain, "a");
  StepState state;
  StepAnswer answer = answer_step(chain, state, ask_out_of(chain, ballot_at(1, 1)), true);
  EXPECT_EQ(answer.said, StepSaid::promised);
  EXPECT_TRUE(answer.keep);
  EXPECT_FALSE(answer.accepted);
  EXPECT_EQ(state.promised, ballot_at(1, 1));
  EXPECT_FALSE(state.accepted) << "a promise is not a vote out of the version";

  answer = answer_step(chain, state, ask_out_of(chain, ballot_at(1, 1), record), true);
  EXPECT_EQ(answer.said, StepSaid::accepted);
  EXPECT_TRUE(answer.keep);
  EXPECT_EQ(state.accepted, (AcceptedStep{ballot_at(1, 1), record}));

  answer = answer_step(chain, state, ask_out_of(chain, ballot_at(1, 1), record), true);
  EXPECT_EQ(answer.said, StepSaid::accepted);
  EXPECT_FALSE(answer.keep) << "a repeat changes nothing";
}

TEST(ClusterStep, AHigherPromiseRefusesALowerBallotAndNamesItself) {
  const Chain chain = founded_chain();
  StepState state;
  answer_step(chain, state, ask_out_of(chain, ballot_at(5, 1)), true);
  const StepState before = state;
  for (const std::optional<Bytes>& record : {std::optional<Bytes>{}, std::optional<Bytes>{next_record(chain, "a")}}) {
    const StepAnswer answer = answer_step(chain, state, ask_out_of(chain, ballot_at(4, 2), record), true);
    EXPECT_EQ(answer.said, StepSaid::outrun);
    EXPECT_EQ(answer.ballot, ballot_at(5, 1));
    EXPECT_FALSE(answer.keep);
    EXPECT_EQ(state, before);
  }
}

TEST(ClusterStep, APromiseCarriesWhatWasAccepted) {
  const Chain chain = founded_chain();
  const Bytes record = next_record(chain, "a");
  StepState state;
  answer_step(chain, state, ask_out_of(chain, ballot_at(1, 1), record), true);
  const StepAnswer answer = answer_step(chain, state, ask_out_of(chain, ballot_at(2, 2)), true);
  EXPECT_EQ(answer.said, StepSaid::promised);
  EXPECT_EQ(answer.accepted, (AcceptedStep{ballot_at(1, 1), record}));
  EXPECT_EQ(state.accepted, answer.accepted);
}

TEST(ClusterStep, AMemberVotesOnlyOutOfItsNewestVersionOfItsOwnChain) {
  const Chain first = founded_chain();
  Chain longer = first;
  const Bytes second = next_record(first, "two");
  ASSERT_TRUE(longer.append(second));
  Chain other = first;
  ASSERT_TRUE(other.append(next_record(first, "another two")));
  const Chain elsewhere = founded_chain("elsewhere");
  StepState state;

  StepAnswer answer = answer_step(longer, state, ask_out_of(first, ballot_at(1, 1)), true);
  EXPECT_EQ(answer.said, StepSaid::newer);
  EXPECT_EQ(answer.holds, 2u);
  EXPECT_EQ(answer.records, std::vector<Bytes>{second});

  answer = answer_step(first, state, ask_out_of(longer, ballot_at(1, 1)), true);
  EXPECT_EQ(answer.said, StepSaid::lacks_records);
  EXPECT_EQ(answer.holds, 1u);

  EXPECT_EQ(answer_step(other, state, ask_out_of(longer, ballot_at(1, 1)), true).said, StepSaid::chains_differ);
  EXPECT_EQ(answer_step(elsewhere, state, ask_out_of(first, ballot_at(1, 1)), true).said, StepSaid::other_founding);
  EXPECT_EQ(answer_step(Chain{}, state, ask_out_of(first, ballot_at(1, 1)), true).said, StepSaid::other_founding);
  EXPECT_EQ(state, StepState{});
}

TEST(ClusterStep, ARestoredMemberGivesNoVoteAndStillHandsOverRecords) {
  const Chain first = founded_chain();
  Chain longer = first;
  ASSERT_TRUE(longer.append(next_record(first, "two")));
  StepState state;
  EXPECT_EQ(answer_step(first, state, ask_out_of(first, ballot_at(1, 1)), false).said, StepSaid::may_not_vote);
  EXPECT_EQ(answer_step(longer, state, ask_out_of(first, ballot_at(1, 1)), false).said, StepSaid::newer);
  EXPECT_EQ(state, StepState{});
}

TEST(ClusterStep, ARecordThatDoesNotFollowTheVersionIsNotTaken) {
  const Chain chain = founded_chain();
  StepState state;
  for (const Bytes& record :
       {change_of("short"), link_record({.version = 3, .previous = *chain.hash_at(1)}, {}), link_record({.version = 2, .previous = {}}, {})})
    EXPECT_EQ(answer_step(chain, state, ask_out_of(chain, ballot_at(1, 1), record), true).said, StepSaid::not_a_successor);
  EXPECT_EQ(state, StepState{});
}

TEST(ClusterStep, WhatWasKeptOfAnOlderStepBindsNothing) {
  Chain chain = founded_chain();
  const Bytes record = next_record(chain, "two");
  StepState state;
  answer_step(chain, state, ask_out_of(chain, ballot_at(9, 1), record), true);
  ASSERT_TRUE(chain.append(record));
  const StepAnswer answer = answer_step(chain, state, ask_out_of(chain, ballot_at(1, 2)), true);
  EXPECT_EQ(answer.said, StepSaid::promised);
  EXPECT_FALSE(answer.accepted);
  EXPECT_EQ(state, (StepState{2, ballot_at(1, 2), std::nullopt}));
}

TEST(ClusterStepAttempt, ProposesItsOwnWhereADecidingHalfHadAcceptedNothing) {
  const Chain chain = founded_chain();
  const Bytes own = next_record(chain, "own");
  StepAttempt attempt({step_node(1), step_node(2), step_node(3)}, ask_out_of(chain, ballot_at(1, 1)), own);
  EXPECT_FALSE(attempt.ask().record);
  EXPECT_EQ(attempt.take(step_node(1), Phase::promising, promise_of()), Phase::promising);
  EXPECT_EQ(attempt.take(step_node(1), Phase::promising, promise_of()), Phase::promising) << "a repeat is not a second vote";
  EXPECT_EQ(attempt.take(step_node(9), Phase::promising, promise_of()), Phase::promising) << "not a voter";
  EXPECT_EQ(attempt.take(step_node(3), Phase::promising, promise_of()), Phase::accepting);
  EXPECT_TRUE(attempt.own());
  EXPECT_EQ(attempt.ask().record, own);
  EXPECT_EQ(attempt.take(step_node(2), Phase::promising, promise_of()), Phase::accepting) << "an answer to the phase before";
  EXPECT_EQ(attempt.take(step_node(2), Phase::accepting, promise_of()), Phase::accepting) << "a promise accepts nothing";
  EXPECT_EQ(attempt.take(step_node(3), Phase::accepting, said(StepSaid::accepted)), Phase::accepting) << "neither promise of node 2 was counted";
  EXPECT_EQ(attempt.take(step_node(2), Phase::accepting, said(StepSaid::accepted)), Phase::chosen);
  EXPECT_EQ(attempt.take(step_node(1), Phase::chosen, said(StepSaid::outrun)), Phase::chosen);
  EXPECT_EQ(attempt.record(), own);
}

TEST(ClusterStepAttempt, ProposesTheRecordFoundAtTheHighestBallotNeverItsOwn) {
  const Chain chain = founded_chain();
  const Bytes older = next_record(chain, "older");
  const Bytes newer = next_record(chain, "newer");
  for (const bool newer_first : {true, false}) {
    StepAttempt attempt({step_node(1), step_node(2), step_node(3)}, ask_out_of(chain, ballot_at(9, 1)), next_record(chain, "own"));
    const AcceptedStep low{ballot_at(1, 1), older};
    const AcceptedStep high{ballot_at(2, 1), newer};
    attempt.take(step_node(2), Phase::promising, promise_of(newer_first ? high : low));
    EXPECT_EQ(attempt.take(step_node(3), Phase::promising, promise_of(newer_first ? low : high)), Phase::accepting);
    EXPECT_EQ(attempt.record(), newer);
    EXPECT_FALSE(attempt.own());
  }
}

TEST(ClusterStepAttempt, WithNoRecordOfItsOwnItOnlyCompletes) {
  const Chain chain = founded_chain();
  const Bytes found = next_record(chain, "found");
  StepAttempt attempt({step_node(1), step_node(2), step_node(3)}, ask_out_of(chain, ballot_at(9, 1)), std::nullopt);
  attempt.take(step_node(1), Phase::promising, promise_of());
  EXPECT_FALSE(attempt.nothing_to_complete());
  EXPECT_EQ(attempt.take(step_node(2), Phase::promising, promise_of()), Phase::promising);
  EXPECT_TRUE(attempt.nothing_to_complete());
  EXPECT_EQ(attempt.take(step_node(3), Phase::promising, promise_of(AcceptedStep{ballot_at(1, 3), found})), Phase::accepting);
  EXPECT_FALSE(attempt.nothing_to_complete());
  EXPECT_EQ(attempt.record(), found);
}

TEST(ClusterStepAttempt, HalfDecidesOnlyWithTheFirstMember) {
  const Chain chain = founded_chain();
  const std::vector<NodeId> pair{step_node(2), step_node(1)};  // the list's order, not the ids'
  StepAttempt first(pair, ask_out_of(chain, ballot_at(1, 2)), next_record(chain, "own"));
  EXPECT_EQ(first.take(step_node(2), Phase::promising, promise_of()), Phase::accepting);
  EXPECT_EQ(first.take(step_node(2), Phase::accepting, said(StepSaid::accepted)), Phase::chosen);
  StepAttempt second(pair, ask_out_of(chain, ballot_at(1, 1)), next_record(chain, "own"));
  EXPECT_EQ(second.take(step_node(1), Phase::promising, promise_of()), Phase::promising);
}

TEST(ClusterStepAttempt, EndsAtAHigherBallotAndAtNewerRecords) {
  const Chain chain = founded_chain();
  const std::vector<NodeId> three{step_node(1), step_node(2), step_node(3)};
  StepAnswer higher = said(StepSaid::outrun);
  higher.ballot = ballot_at(7, 3);
  StepAttempt outrun(three, ask_out_of(chain, ballot_at(1, 1)), next_record(chain, "own"));
  EXPECT_EQ(outrun.take(step_node(2), Phase::promising, higher), Phase::outrun);
  EXPECT_EQ(outrun.highest(), ballot_at(7, 3));
  EXPECT_EQ(outrun.take(step_node(1), Phase::promising, promise_of()), Phase::outrun);

  StepAnswer ahead = said(StepSaid::newer);
  StepAttempt behind(three, ask_out_of(chain, ballot_at(1, 1)), next_record(chain, "own"));
  EXPECT_EQ(behind.take(step_node(2), Phase::promising, ahead), Phase::promising) << "newer, and none given";
  ahead.records = {link_record({.version = 2, .previous = {}}, {})};
  EXPECT_EQ(behind.take(step_node(2), Phase::promising, ahead), Phase::promising) << "of another chain";
  ahead.records = {next_record(chain, "two")};
  EXPECT_EQ(behind.take(step_node(2), Phase::promising, ahead), Phase::behind);
  EXPECT_EQ(behind.newer(), ahead.records);
}

TEST(ClusterStepAttempt, AMemberWithAnotherChainIsNamedAndNeverStopsTheRest) {
  const Chain chain = founded_chain();
  StepAttempt attempt({step_node(1), step_node(2), step_node(3)}, ask_out_of(chain, ballot_at(1, 1)), next_record(chain, "own"));
  attempt.take(step_node(1), Phase::promising, said(StepSaid::chains_differ));
  EXPECT_EQ(attempt.take(step_node(1), Phase::promising, said(StepSaid::chains_differ)), Phase::promising);
  EXPECT_EQ(attempt.differing(), std::vector<NodeId>{step_node(1)});
  for (const StepSaid no : {StepSaid::lacks_records, StepSaid::other_founding, StepSaid::may_not_vote, StepSaid::not_a_successor, StepSaid::accepted})
    EXPECT_EQ(attempt.take(step_node(2), Phase::promising, said(no)), Phase::promising);
  EXPECT_EQ(attempt.take(step_node(2), Phase::promising, promise_of()), Phase::promising);
  EXPECT_EQ(attempt.take(step_node(3), Phase::promising, promise_of()), Phase::accepting);
}

// Every order in which the asks of two proposers can reach the members, each ask delivered or never
// answered: whatever is chosen, by either or both, is one record.
class EveryOrder {
 public:
  // `full_key` keeps every ask in a world's key, a left phase's included: the search before 281f2153.
  EveryOrder(size_t members, bool third, bool full_key = false) : _chain(founded_chain()), _full_key(full_key) {
    for (size_t n = 0; n < members; ++n) _voters.push_back(step_node(static_cast<uint8_t>(n + 1)));
    World world;
    world.states.resize(members);
    world.attempts.push_back(attempt(1, 1, "a"));
    world.attempts.push_back(attempt(2, 2, "b"));
    if (third) world.attempts.push_back(attempt(3, 3, "c"));
    world.asked.resize(world.attempts.size());
    explore(world);
  }
  size_t worlds() const { return _seen.size(); }
  size_t chosen_by_two() const { return _by_two; }
  bool one_record() const { return _one; }
  // Every (members' states, attempts' phases, records) reached, the asks left out, records by their bytes.
  const std::set<std::string>& reached() const { return _reached; }

 private:
  struct World {
    std::vector<StepState> states;
    std::vector<StepAttempt> attempts;
    // What came of each ask: nought when its answer was lost, else what the answer said and carried.
    std::vector<std::map<std::pair<Phase, size_t>, uint64_t>> asked;
  };

  StepAttempt attempt(uint64_t counter, uint8_t node, const std::string& text) const {
    return {_voters, ask_out_of(_chain, ballot_at(counter, node)), next_record(_chain, text)};
  }

  // Which of the few records it is, in one byte.
  uint8_t which(const std::optional<Bytes>& record) {
    if (!record) return 0;
    const auto at = std::ranges::find(_records, *record);
    if (at != _records.end()) return static_cast<uint8_t>(1 + (at - _records.begin()));
    _records.push_back(*record);
    return static_cast<uint8_t>(_records.size());
  }

  // Only what can change what follows: an attempt takes no answer to a phase it has left, so the asks of
  // that phase are left out, and worlds that differ in nothing else are one.
  std::string key(const World& world) {
    net::Writer out;
    for (const StepState& state : world.states) {
      out.u8(state.promised ? static_cast<uint8_t>(state.promised->counter) : 0);
      out.u8(state.accepted ? static_cast<uint8_t>(state.accepted->ballot.counter) : 0);
      out.u8(state.accepted ? which(state.accepted->record) : 0);
    }
    for (size_t n = 0; n < world.attempts.size(); ++n) {
      const Phase phase = world.attempts[n].phase();
      out.u8(static_cast<uint8_t>(phase));
      out.u8(which(world.attempts[n].record()));
      for (const auto& [asked, came] : world.asked[n]) {
        if (!_full_key && asked.first != phase) continue;
        out.u8(static_cast<uint8_t>(asked.second));
        out.u16(static_cast<uint16_t>(came));
      }
      out.u8(0xff);
    }
    const Bytes& bytes = out.data();
    return {bytes.begin(), bytes.end()};
  }

  static void put(net::Writer& out, const std::optional<Bytes>& record) {
    out.u8(record ? 1 : 0);
    if (record) out.bytes(*record);
  }

  std::string reached_as(const World& world) const {
    net::Writer out;
    for (const StepState& state : world.states) {
      out.u8(state.promised ? static_cast<uint8_t>(state.promised->counter) : 0);
      out.u8(state.accepted ? static_cast<uint8_t>(state.accepted->ballot.counter) : 0);
      put(out, state.accepted ? std::optional<Bytes>(state.accepted->record) : std::nullopt);
    }
    for (const StepAttempt& each : world.attempts) {
      out.u8(static_cast<uint8_t>(each.phase()));
      put(out, each.record());
    }
    const Bytes& bytes = out.data();
    return {bytes.begin(), bytes.end()};
  }

  void explore(const World& world) {
    if (!_one || !_seen.insert(key(world)).second) return;
    _reached.insert(reached_as(world));
    std::vector<Bytes> chosen;
    for (const StepAttempt& each : world.attempts)
      if (each.phase() == Phase::chosen) chosen.push_back(*each.record());
    if (chosen.size() > 1) ++_by_two;
    for (const Bytes& record : chosen) _one = _one && record == chosen.front();
    for (size_t n = 0; n < world.attempts.size(); ++n) {
      const Phase phase = world.attempts[n].phase();
      if (phase != Phase::promising && phase != Phase::accepting) continue;
      for (size_t member = 0; member < _voters.size(); ++member) {
        if (world.asked[n].contains({phase, member})) continue;
        World next = world;
        next.asked[n][{phase, member}] = 0;
        const StepAnswer answer = answer_step(_chain, next.states[member], next.attempts[n].ask(), true);
        World lost = next;  // the member kept it, and its answer never arrived
        next.asked[n][{phase, member}] = 1 + static_cast<uint64_t>(answer.said) + 256 * (answer.accepted ? answer.accepted->ballot.counter : 0);
        next.attempts[n].take(_voters[member], phase, answer);
        explore(next);
        explore(lost);
      }
    }
  }

  Chain _chain;
  std::vector<NodeId> _voters;
  std::vector<Bytes> _records;
  bool _full_key;
  std::set<std::string> _seen;
  std::set<std::string> _reached;
  size_t _by_two = 0;
  bool _one = true;
};

TEST(ClusterStepOrders, TwoProposersNeverHaveTwoRecordsChosen) {
  for (const size_t members : {1u, 2u, 3u, 4u}) {
    const EveryOrder every(members, false);
    EXPECT_TRUE(every.one_record()) << members << " members";
    EXPECT_GT(every.chosen_by_two(), 0u) << "both finishing is among the orders, " << members << " members";
  }
}

// The search's key leaves out the asks of a phase an attempt has left, and that loses no world: (1)
// `StepAttempt::take()` reads only an answer to its present phase; (2) an attempt's phase only moves
// forward, so a left phase's asks are never read again; (3) explore() asks only in the present phase. So
// worlds differing only in those asks have the same futures, and the full and the reduced key reach the
// same states, phases and records. A key that dropped a present-phase ask would merge worlds that differ.
TEST(ClusterStepOrders, LeavingOutALeftPhasesAsksReachesWhatTheFullKeyReaches) {
  for (const size_t members : {1u, 2u, 3u}) {
    const EveryOrder reduced(members, false);
    const EveryOrder full(members, false, true);
    EXPECT_TRUE(reduced.one_record() && full.one_record()) << members << " members";
    EXPECT_EQ(reduced.reached(), full.reached()) << members << " members";
    EXPECT_LE(reduced.worlds(), full.worlds()) << members << " members";
  }
  const EveryOrder reduced(2, true);
  const EveryOrder full(2, true, true);
  EXPECT_EQ(reduced.reached(), full.reached()) << "three proposers over a pair";
}

TEST(ClusterStepOrders, ThreeProposersOverAPairNeverHaveTwoRecordsChosen) {
  const EveryOrder every(2, true);
  EXPECT_TRUE(every.one_record());
  EXPECT_GT(every.chosen_by_two(), 0u);
}

}  // namespace
}  // namespace dannan::cluster
