//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The cluster contract's second version, as declared: the little its headers work out themselves.
// Reasons, marks and states are names on a wire and in a host's switch, so their names and numbers
// are pinned here; a place, a formation and a round are ordered, and the order is the design's.

#include <gtest/gtest.h>

#include <array>
#include <compare>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>

#include "dannan/cluster/cluster.h"
#include "dannan/cluster/founding.h"
#include "dannan/cluster/handover.h"
#include "dannan/cluster/list.h"
#include "dannan/cluster/reason.h"
#include "dannan/cluster/registers.h"
#include "dannan/cluster/standing.h"
#include "dannan/cluster/store.h"
#include "dannan/cluster/transaction.h"

namespace dannan::cluster {
namespace {

// The reasons in the order they were first given out. A new one is added last, never between.
constexpr std::array<std::string_view, 33> reasons_in_order{
    "none",        "not_founded",       "already_founded", "holds_stores",   "no_majority",    "majority_in_reach",  "joining",
    "arriving",    "not_caught_up",     "leaving",         "retired",        "not_a_member",   "capability_missing", "version_refused",
    "stores_lost", "store_unavailable", "options_differ",  "space_ending",   "domain_ended",   "change_pending",     "directory_recovering",
    "lease_wait",  "chains_differ",     "other_cluster",   "other_founding", "no_merge_given", "format_not_read",    "domain_not_decided",
    "no_entry",    "no_such_class",     "numbers_spent",   "no_space_named", "settings_unfit",
};

TEST(ClusterContract, IsVersionTwo) { EXPECT_EQ(contract_version, 2u); }

TEST(ClusterReason, EveryReasonKeepsItsNumberAndName) {
  ASSERT_EQ(static_cast<size_t>(last_reason) + 1, reasons_in_order.size());
  for (size_t at = 0; at < reasons_in_order.size(); ++at) EXPECT_EQ(reason_name(static_cast<Reason>(at)), reasons_in_order[at]) << at;
}

TEST(ClusterReason, ANameReadsBackAsItsReason) {
  for (size_t at = 0; at < reasons_in_order.size(); ++at) {
    const auto parsed = parse_reason(reasons_in_order[at]);
    ASSERT_TRUE(parsed.has_value()) << reasons_in_order[at];
    EXPECT_EQ(static_cast<size_t>(*parsed), at);
  }
}

TEST(ClusterReason, AnythingElseIsNotAReason) {
  for (std::string_view name : {"", "unknown", "Lease_wait", "lease_wait ", " lease_wait", "lease", "no_majority_in_reach"})
    EXPECT_FALSE(parse_reason(name).has_value()) << name;
}

TEST(ClusterReason, ANumberPastTheLastHasNoName) { EXPECT_EQ(reason_name(static_cast<Reason>(static_cast<uint8_t>(last_reason) + 1)), "unknown"); }

TEST(ClusterReason, OnlyNoneIsNotARefusal) {
  EXPECT_FALSE(Refusal{}.refused());
  EXPECT_EQ(fault_of(Reason::none), contract::Fault::none);
  for (size_t at = 1; at < reasons_in_order.size(); ++at) {
    const auto reason = static_cast<Reason>(at);
    EXPECT_TRUE((Refusal{reason, {}, {}}).refused()) << at;
    EXPECT_EQ(fault_of(reason), contract::Fault::refused) << at;
  }
}

TEST(ClusterReason, AnAbsenceIsNamedAndIsNoReason) {
  EXPECT_EQ(absence_name(Absence::none), "none");
  EXPECT_EQ(absence_name(Absence::copies_unreachable), "copies_unreachable");
  EXPECT_EQ(absence_name(Absence::named_and_gone), "named_and_gone");
  EXPECT_EQ(absence_name(static_cast<Absence>(3)), "unknown");
  EXPECT_FALSE(parse_reason("copies_unreachable").has_value());
  EXPECT_FALSE(parse_reason("named_and_gone").has_value());
}

TEST(ClusterMarks, EachMarkIsItsOwnBitInTheOrderGiven) {
  constexpr std::array<std::string_view, 11> marks_in_order{"late",           "clock_out_of_bounds", "name_unconfirmed", "number_pending", "set_moving",
                                                            "options_differ", "not_known_decided",   "behind",           "held",           "brought",
                                                            "named_and_gone"};
  for (size_t at = 0; at < marks_in_order.size(); ++at) EXPECT_EQ(mark_name(static_cast<Mark>(1u << at)), marks_in_order[at]) << at;
  EXPECT_EQ(mark_name(static_cast<Mark>(1u << marks_in_order.size())), "unknown");
  EXPECT_EQ(mark_name(static_cast<Mark>(3u)), "unknown");
}

TEST(ClusterMarks, ASetOfMarksHoldsWhatWasAddedAndNothingElse) {
  Marks marks;
  EXPECT_TRUE(marks.none());
  EXPECT_FALSE(marks.has(Mark::behind));
  marks.add(Mark::behind).add(Mark::set_moving);
  EXPECT_FALSE(marks.none());
  EXPECT_TRUE(marks.has(Mark::behind));
  EXPECT_TRUE(marks.has(Mark::set_moving));
  EXPECT_FALSE(marks.has(Mark::late));
  EXPECT_FALSE(marks.has(Mark::not_known_decided));
  const Marks more = marks.with(Mark::late);
  EXPECT_TRUE(more.has(Mark::late));
  EXPECT_TRUE(more.has(Mark::behind));
  EXPECT_FALSE(marks.has(Mark::late));
  EXPECT_EQ(marks.with(Mark::behind), marks);
}

// A place is (generation, formation, count), in that order: the generation leads so that places rise
// across a founding made over an old one, and a count never outranks the formation that decided it.
TEST(ClusterPlace, IsOrderedByGenerationThenFormationThenCount) {
  EXPECT_LT((At{1, 9, 9}), (At{2, 1, 0}));
  EXPECT_LT((At{1, 2, 9}), (At{1, 3, 0}));
  EXPECT_LT((At{1, 2, 3}), (At{1, 2, 4}));
  EXPECT_EQ((At{1, 2, 3}), (At{1, 2, 3}));
  EXPECT_NE((At{1, 2, 3}), (At{1, 3, 3}));
  EXPECT_LT(At{}, (At{0, 0, 1}));
}

// A count can come again after a formation opened with a loss; a condition names the whole place.
TEST(ClusterPlace, AConditionOnAPlaceCarriesTheWholePlace) {
  const Expect expect = Expect::at_is(At{2, 7, 4});
  EXPECT_EQ(expect.kind, Expect::Kind::at);
  EXPECT_EQ(expect.at, (At{2, 7, 4}));
  EXPECT_FALSE(expect.value.has_value());
}

TEST(ClusterChange, AConditionSaysWhatItRequires) {
  EXPECT_EQ(Expect::any().kind, Expect::Kind::any);
  const Expect holds = Expect::value_is(Bytes{1, 2});
  EXPECT_EQ(holds.kind, Expect::Kind::value);
  ASSERT_TRUE(holds.value.has_value());
  EXPECT_EQ(*holds.value, (Bytes{1, 2}));
  const Expect nothing = Expect::absent();
  EXPECT_EQ(nothing.kind, Expect::Kind::value);
  EXPECT_FALSE(nothing.value.has_value());
}

TEST(ClusterChange, ASetAndARemovalCarryTheirNameValueAndCondition) {
  const Change set = Change::set("lock", Bytes{7}, Expect::absent());
  EXPECT_EQ(set.kind, Change::Kind::set);
  EXPECT_EQ(set.name, "lock");
  EXPECT_EQ(set.value, Bytes{7});
  EXPECT_EQ(set.expect.kind, Expect::Kind::value);
  const Change plain = Change::set("lock", Bytes{8});
  EXPECT_EQ(plain.expect.kind, Expect::Kind::any);
  const Change remove = Change::remove("lock", Expect::at_is(At{1, 2, 3}));
  EXPECT_EQ(remove.kind, Change::Kind::remove);
  EXPECT_EQ(remove.name, "lock");
  EXPECT_TRUE(remove.value.empty());
  EXPECT_EQ(remove.expect.at, (At{1, 2, 3}));
}

TEST(ClusterChange, AFunctionAnswersKeepSetOrRemove) {
  EXPECT_EQ(Next::keep().kind, Next::Kind::keep);
  const Next set = Next::set(Bytes{5});
  EXPECT_EQ(set.kind, Next::Kind::set);
  EXPECT_EQ(set.value, Bytes{5});
  EXPECT_EQ(Next::remove().kind, Next::Kind::remove);
  EXPECT_TRUE(Next::remove().value.empty());
}

// What the function hands back to its caller rides beside the change, for a keep as well, and is no
// part of the value.
TEST(ClusterChange, AFunctionHandsBackAnAnswerWithAnyOfTheThree) {
  EXPECT_TRUE(Next::keep().answer.empty());
  EXPECT_TRUE(Next::set(Bytes{5}).answer.empty());
  EXPECT_TRUE(Next::remove().answer.empty());
  const Next keep = Next::keep(Bytes{9});
  EXPECT_EQ(keep.kind, Next::Kind::keep);
  EXPECT_EQ(keep.answer, Bytes{9});
  EXPECT_TRUE(keep.value.empty());
  const Next set = Next::set(Bytes{5}, Bytes{6, 7});
  EXPECT_EQ(set.kind, Next::Kind::set);
  EXPECT_EQ(set.value, Bytes{5});
  EXPECT_EQ(set.answer, (Bytes{6, 7}));
  const Next remove = Next::remove(Bytes{8});
  EXPECT_EQ(remove.kind, Next::Kind::remove);
  EXPECT_TRUE(remove.value.empty());
  EXPECT_EQ(remove.answer, Bytes{8});
}

// Where a failure goes: the fault is the one word, the value the rest. A round whose end is not
// known is the fault whose meaning is "a write may yet land", and never a refusal.
TEST(ClusterChange, AResultHasOneFault) {
  EXPECT_EQ(fault_of(Result::applied), contract::Fault::none);
  EXPECT_EQ(fault_of(Result::declined), contract::Fault::none);
  EXPECT_EQ(fault_of(Result::refused), contract::Fault::refused);
  EXPECT_EQ(fault_of(Result::not_known), contract::Fault::timed_out);
  EXPECT_EQ(fault_of(static_cast<Result>(4)), contract::Fault::failed);
}

// A hold as the list shows it starts as an ordinary hold that has been ended for nobody.
TEST(ClusterList, AHoldIsNoDelayAndEndedForNobodyUntilSaid) {
  const Hold hold;
  EXPECT_FALSE(hold.delay);
  EXPECT_TRUE(hold.ended_for.empty());
  EXPECT_FALSE(hold.member.has_value());
  Hold delay;
  delay.delay = true;
  EXPECT_NE(delay, hold);
  Hold ended;
  ended.ended_for = {NodeId{}};
  EXPECT_NE(ended, hold);
}

TEST(ClusterStates, EachStateIsItsOwnBitInTheOrderGiven) {
  constexpr std::array<std::string_view, 12> states_in_order{"not_founded",       "unfounded", "joining", "member",  "cut_off", "stores_lost",
                                                             "store_unavailable", "restored",  "leaving", "retired", "former",  "stranger"};
  for (size_t at = 0; at < states_in_order.size(); ++at) EXPECT_EQ(node_state_name(static_cast<NodeState>(1u << at)), states_in_order[at]) << at;
  EXPECT_EQ(node_state_name(static_cast<NodeState>(1u << states_in_order.size())), "unknown");
}

TEST(ClusterStates, SeveralStatesHoldAtOnce) {
  NodeStates states;
  EXPECT_FALSE(states.has(NodeState::member));
  states.bits = static_cast<uint16_t>(NodeState::member) | static_cast<uint16_t>(NodeState::cut_off);
  EXPECT_TRUE(states.has(NodeState::member));
  EXPECT_TRUE(states.has(NodeState::cut_off));
  EXPECT_FALSE(states.has(NodeState::leaving));
}

TEST(ClusterFounding, IsFoundedOnlyWithAnId) {
  Founding founding;
  EXPECT_FALSE(founding.founded());
  founding.id = "ab12";
  EXPECT_TRUE(founding.founded());
}

TEST(ClusterLoss, AMarkIsOneOnlyWithAFormation) {
  LossMark loss;
  EXPECT_FALSE(loss.any());
  loss.formation = 4;
  EXPECT_TRUE(loss.any());
  LossMark across;
  across.generation = 2;
  EXPECT_TRUE(across.any());
}

// A set made with no store says so in its mark, and nothing else does; every decided answer has one.
TEST(ClusterLoss, AMarkSaysItWasMadeWithNoStoreOnlyWhereItWas) {
  EXPECT_FALSE(LossMark{}.made_with_no_store);
  EXPECT_FALSE(Evidence{}.loss.any());
  EXPECT_FALSE(Evidence{}.loss.made_with_no_store);
  EXPECT_FALSE(SetRecord{}.loss.made_with_no_store);
}

TEST(ClusterTransaction, AnIdTellsTheStampItBeganAtAndOlderIsSmaller) {
  TxnId id;
  for (uint8_t at = 0; at < 8; ++at) id.bytes[at] = static_cast<uint8_t>(at + 1);
  id.bytes[8] = 0xFF;
  EXPECT_EQ(id.stamp().value, 0x0102030405060708u);
  EXPECT_EQ(TxnId{}.stamp().value, 0u);
  TxnId later = id;
  later.bytes[7] = 9;
  later.bytes[8] = 0;
  EXPECT_LT(id, later);
  EXPECT_LT(id.stamp(), later.stamp());
}

// A host keeps the numbers and hands the names to its operators.
TEST(ClusterTransaction, EachStateKeepsItsNumberAndName) {
  constexpr std::array<std::string_view, 5> states_in_order{"pending", "committed", "aborted", "gone", "lost"};
  for (size_t at = 0; at < states_in_order.size(); ++at) EXPECT_EQ(txn_state_name(static_cast<TxnState>(at + 1)), states_in_order[at]) << at;
  EXPECT_EQ(txn_state_name(static_cast<TxnState>(0)), "unknown");
  EXPECT_EQ(txn_state_name(static_cast<TxnState>(6)), "unknown");
}

TEST(ClusterTransaction, OnlyCommittedAndAbortedAreVerdicts) {
  EXPECT_TRUE(is_verdict(TxnState::committed));
  EXPECT_TRUE(is_verdict(TxnState::aborted));
  EXPECT_FALSE(is_verdict(TxnState::pending));
  EXPECT_FALSE(is_verdict(TxnState::gone));
  EXPECT_FALSE(is_verdict(TxnState::lost));
}

// A record that is not found was removed, unless its set has opened with a loss since it was made. One
// made in the very formation that reports the loss was made after it.
TEST(ClusterTransaction, ARecordNotFoundMayBeLostOnlyAfterANewerLoss) {
  TxnRef ref;
  ref.made = At{2, 7, 1};
  const auto loss = [](uint64_t generation, uint64_t formation) {
    LossMark mark;
    mark.generation = generation;
    mark.formation = formation;
    return mark;
  };
  EXPECT_FALSE(ref.may_be_lost(LossMark{}));
  EXPECT_FALSE(ref.may_be_lost(loss(2, 6)));
  EXPECT_FALSE(ref.may_be_lost(loss(2, 7)));
  EXPECT_FALSE(ref.may_be_lost(loss(1, 90)));
  EXPECT_TRUE(ref.may_be_lost(loss(2, 8)));
  EXPECT_TRUE(ref.may_be_lost(loss(3, 1)));
}

TEST(ClusterTransaction, AnAnswerClaimsNoVerdictUntilSaid) {
  const TxnAnswer answer;
  EXPECT_FALSE(is_verdict(answer.state));
  EXPECT_TRUE(answer.places.empty());
  EXPECT_FALSE(TxnResolved{}.whole);
  EXPECT_FALSE(TxnSwept{}.whole);
  EXPECT_EQ(max_txn_places, 256u);
}

// A node id whose last byte is `last`: ordered by it.
NodeId node(uint8_t last) {
  NodeId id;
  id.bytes[15] = last;
  return id;
}

TEST(ClusterNodeId, IsTheIdentitysOwnTypeOrderedByItsBytes) {
  static_assert(std::is_same_v<NodeId, identity::NodeId>);
  EXPECT_LT(node(1), node(2));
  NodeId high;
  high.bytes[0] = 1;
  EXPECT_LT(node(255), high);
  EXPECT_EQ(identity::to_string(node(10)), "0000000000000000000000000000000a");
}

List list_of_two() {
  List list;
  list.version = 9;
  Member first;
  first.node = node(1);
  first.incarnation = 1;
  first.since = 1;
  first.incarnation_since = 1;
  Member second;
  second.node = node(2);
  second.incarnation = 3;
  second.since = 2;
  second.incarnation_since = 6;
  list.members = {first, second};
  return list;
}

TEST(ClusterList, FindsAMemberByItsNodeAndNobodyElse) {
  const List list = list_of_two();
  ASSERT_NE(list.find(node(2)), nullptr);
  EXPECT_EQ(list.find(node(2))->incarnation, 3u);
  ASSERT_NE(list.find(node(1)), nullptr);
  EXPECT_EQ(list.find(node(1))->since, 1u);
  EXPECT_EQ(list.find(node(3)), nullptr);
  EXPECT_EQ(list.find(NodeId{}), nullptr);
  EXPECT_EQ(List{}.find(node(1)), nullptr);
}

// The question an entry-to-be asks of its maker: was this incarnation a member at every version from
// the one named to now.
TEST(ClusterList, AnIncarnationWasAMemberThroughoutOnlyFromWhereItBegan) {
  const List list = list_of_two();
  EXPECT_TRUE(list.member_throughout(node(1), 1, 1));
  EXPECT_TRUE(list.member_throughout(node(1), 1, 9));
  EXPECT_TRUE(list.member_throughout(node(2), 3, 6));
  EXPECT_TRUE(list.member_throughout(node(2), 3, 8));
  // The second took incarnation 3 at version 6: at version 5 it was another incarnation.
  EXPECT_FALSE(list.member_throughout(node(2), 3, 5));
  // The incarnation before is not the member now.
  EXPECT_FALSE(list.member_throughout(node(2), 2, 6));
  EXPECT_FALSE(list.member_throughout(node(1), 2, 1));
  // Not a member at all.
  EXPECT_FALSE(list.member_throughout(node(3), 1, 1));
  // A version this list has not reached says nothing.
  EXPECT_FALSE(list.member_throughout(node(1), 1, 10));
}

// A formation's number is (generation, list version), the generation leading.
TEST(ClusterFormation, IsOrderedByGenerationThenVersion) {
  EXPECT_LT((Formation{1, 900}), (Formation{2, 1}));
  EXPECT_LT((Formation{2, 1}), (Formation{2, 2}));
  EXPECT_EQ((Formation{2, 2}), (Formation{2, 2}));
  EXPECT_TRUE(Formation{}.none());
  EXPECT_FALSE((Formation{0, 1}).none());
  EXPECT_FALSE((Formation{1, 0}).none());
}

// Ballots order by formation first: nothing accepted in an older formation outranks a newer one's.
TEST(ClusterRound, IsOrderedByFormationThenNumberThenProposer) {
  EXPECT_LT((Round{{1, 9}, 1000, node(9)}), (Round{{2, 1}, 1, node(1)}));
  EXPECT_LT((Round{{1, 9}, 1000, node(9)}), (Round{{1, 10}, 1, node(1)}));
  EXPECT_LT((Round{{1, 9}, 4, node(9)}), (Round{{1, 9}, 5, node(1)}));
  EXPECT_LT((Round{{1, 9}, 5, node(1)}), (Round{{1, 9}, 5, node(2)}));
  EXPECT_EQ((Round{{1, 9}, 5, node(1)}), (Round{{1, 9}, 5, node(1)}));
  EXPECT_TRUE(Round{}.zero());
  EXPECT_FALSE((Round{{0, 0}, 1, {}}).zero());
  EXPECT_FALSE((Round{{1, 1}, 0, {}}).zero());
}

TEST(ClusterStore, ASetIsItsSystemSpaceAndSlot) {
  const SetKey key{"dagda", {"domain", "space"}, 0};
  EXPECT_EQ(key, (SetKey{"dagda", {"domain", "space"}, 0}));
  EXPECT_NE(key, (SetKey{"dagda", {"domain", "space"}, 1}));
  EXPECT_NE(key, (SetKey{"dagda", {"domain", "other"}, 0}));
  EXPECT_NE(key, (SetKey{"mimir", {"domain", "space"}, 0}));
}

TEST(ClusterStates, AStandingStartsWithNothingClaimedAndNoHolderReached) {
  const SetState standing;
  EXPECT_FALSE(standing.arrived);
  EXPECT_FALSE(standing.not_behind);
  EXPECT_EQ(standing.holders_reached, 0u);
  EXPECT_FALSE(standing.caught_up);
  EXPECT_FALSE(standing.may_decide);
  EXPECT_FALSE(standing.moving);
  EXPECT_FALSE(standing.loss.any());
  EXPECT_EQ(standing.space_count, 0u);
}

// A read answer tells the standing it was read at, and no answer claims a lease wait by itself.
TEST(ClusterStates, AnAnswerStartsWithNoStandingAndNoLeaseWait) {
  const ReadAnswer read;
  EXPECT_FALSE(read.standing.arrived);
  EXPECT_FALSE(read.standing.may_decide);
  EXPECT_EQ(read.lease_wait_left.count(), 0);
  EXPECT_EQ(Changed{}.lease_wait_left.count(), 0);
}

// Events are numbered from 1 and a new kind is added last.
TEST(ClusterEvents, TheNewestKindIsLast) {
  EXPECT_EQ(static_cast<int>(EventKind::node_state), 1);
  EXPECT_EQ(static_cast<int>(EventKind::leftovers_asked), 23);
  EXPECT_EQ(static_cast<int>(EventKind::domain_identity), 24);
}

TEST(ClusterStore, ARecordStartsHoldingNothingAndOpenNowhere) {
  const SetRecord record;
  EXPECT_EQ(record.held_as, Holding::nothing);
  EXPECT_TRUE(record.state_of.none());
  EXPECT_TRUE(record.closed_for.none());
  EXPECT_FALSE(record.opened.has_value());
  EXPECT_FALSE(record.ended.has_value());
  EXPECT_TRUE(record.floor.zero());
  EXPECT_TRUE(record.lease_wait.of.none());
  EXPECT_FALSE(record.loss.any());
  const Opened mark;
  EXPECT_FALSE(mark.decided);
  EXPECT_TRUE(mark.stamp_floor_proven);
  const Register reg;
  EXPECT_TRUE(reg.accepted.zero());
  EXPECT_TRUE(reg.promised.zero());
  EXPECT_FALSE(reg.has_value);
  EXPECT_FALSE(reg.replaces);
}

// What two former members of one founding bring for one register (design 4.9).
Brought brought_at(uint64_t generation, uint64_t formation, uint64_t count, uint64_t ballot) {
  Brought value;
  value.member_of = "f1";
  value.at = At{generation, formation, count};
  value.ballot.number = ballot;
  return value;
}

TEST(ClusterHandOver, OfOneFormationTheHigherBallotComesFirstWhateverItsBringerKnew) {
  const Brought proposed = brought_at(1, 5, 5, 7);
  Brought decided = brought_at(1, 5, 5, 9);
  EXPECT_TRUE(compare_brought(decided, proposed) > 0);
  EXPECT_TRUE(compare_brought(proposed, decided) < 0);
  EXPECT_FALSE(decided.known_decided);
}

TEST(ClusterHandOver, ALaterFormationComesBeforeAHigherBallotOfAnEarlierOne) {
  const Brought leftover = brought_at(1, 5, 9, 90);
  const Brought levelled = brought_at(1, 6, 8, 1);
  EXPECT_TRUE(compare_brought(levelled, leftover) > 0);
  EXPECT_TRUE(compare_brought(brought_at(2, 1, 1, 1), levelled) > 0);
}

TEST(ClusterHandOver, OneRoundBroughtTwiceIsOneValue) { EXPECT_TRUE(compare_brought(brought_at(1, 5, 5, 7), brought_at(1, 5, 5, 7)) == 0); }

TEST(ClusterHandOver, TwoProposersOfOneNumberAreToldApart) {
  Brought a = brought_at(1, 5, 5, 7);
  Brought b = a;
  b.ballot.proposer.bytes[0] = 1;
  EXPECT_TRUE(compare_brought(b, a) > 0);
}

TEST(ClusterHandOver, MembersOfDifferentFoundingsAreNotOrdered) {
  const Brought a = brought_at(2, 5, 5, 7);
  Brought b = brought_at(2, 6, 5, 9);
  b.member_of = "f2";
  EXPECT_TRUE(compare_brought(a, b) == std::partial_ordering::unordered);
}

}  // namespace
}  // namespace dannan::cluster
