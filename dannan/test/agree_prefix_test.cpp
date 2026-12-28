//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The revision of a prefix (TODO/2026-12-13-0.16.0-design.md, 5c), as a pure function.

#include <gtest/gtest.h>

#include <string>

#include "dannan/agree/prefix.h"
#include "dannan/agree/transaction.h"
#include "dannan/crypto/openssl/adapters.h"

using namespace dannan;
using namespace dannan::agree;

namespace {

Name name(const std::string& text) { return Name(text.begin(), text.end()); }

Ballot ballot(uint64_t counter, uint8_t by = 1) {
  Ballot out;
  out.counter = counter;
  out.node.bytes[0] = by;
  return out;
}

PrefixEntry live(const std::string& at, uint64_t changed, uint64_t accepted = 0) {
  return {name(at), ballot(accepted ? accepted : changed), ballot(changed), true, false};
}
PrefixEntry cleared(const std::string& at, uint64_t changed) { return {name(at), ballot(changed), ballot(changed), false, false}; }

identity::NodeId node(uint8_t which) {
  identity::NodeId out;
  out.bytes[0] = which;
  return out;
}

// A set of three, which any two decide for.
ReplicaSet three() { return ReplicaSet::of({node(1), node(2), node(3)}, 1); }

struct PrefixRevision : ::testing::Test {
  crypto::openssl::EvpHash hash{crypto::algorithm::sha3_256};
  Bytes of(const PrefixHeld& held, const std::string& prefix = "a/", Slot slot = 3) const { return revision(hash, name(prefix), slot, held); }
};

}  // namespace

TEST_F(PrefixRevision, BeginsWithItsVersionAndIsTheSameForTheSameState) {
  const PrefixHeld held{ballot(1), {live("a/b", 4), live("a/c", 5)}};
  const auto r = of(held);
  ASSERT_EQ(r.size(), 33u);
  EXPECT_EQ(r[0], 1);
  EXPECT_EQ(of(held), r);
  // Nothing held is a state too, and has a revision.
  EXPECT_EQ(of({}).size(), 33u);
  EXPECT_NE(of({}), r);
}

TEST_F(PrefixRevision, ChangesWithEachThingItIsOf) {
  const PrefixHeld held{ballot(1), {live("a/b", 4), live("a/c", 5)}};
  const auto r = of(held);
  EXPECT_NE(of({ballot(1), {live("a/b", 4), live("a/c", 6)}}), r) << "a name written";
  EXPECT_NE(of({ballot(1), {live("a/b", 4), cleared("a/c", 6)}}), r) << "a name cleared";
  EXPECT_NE(of({ballot(1), {live("a/b", 4), live("a/c", 5), live("a/d", 2)}}), r) << "a name created, at a lower ballot than another's";
  EXPECT_NE(of({ballot(1), {live("a/b", 4)}}), r) << "a name gone";
  EXPECT_NE(of({ballot(2), {live("a/b", 4), live("a/c", 5)}}), r) << "a name of the slot forgotten";
  EXPECT_NE(of(held, "a/", 4), r) << "another slot";
  EXPECT_NE(of(held, "a"), r) << "another prefix";
}

TEST_F(PrefixRevision, TellsTwoNodesBallotsOfOneCounterApart) {
  PrefixHeld one{{}, {live("a/b", 4)}};
  auto other = one;
  other.entries[0].changed_at = ballot(4, 2);
  EXPECT_NE(of(one), of(other));
}

TEST_F(PrefixRevision, NoBoundaryBetweenPrefixAndNameOrNamesIsLost) {
  // The same bytes end to end, cut differently.
  EXPECT_NE(of({{}, {live("a/bc", 4)}}, "a/"), of({{}, {live("a/bc", 4)}}, "a/b"));
  EXPECT_NE(of({{}, {live("a/b", 4), live("a/c", 4)}}), of({{}, {live("a/ba/c", 4)}}));
}

TEST_F(PrefixRevision, AcceptedAloneDoesNotMoveIt) {
  // A strict read or a repair accepts the same change again at a higher ballot.
  EXPECT_EQ(of({ballot(1), {live("a/b", 4, 9)}}), of({ballot(1), {live("a/b", 4)}}));
}

TEST_F(PrefixRevision, LeavesOutReservedNeverAcceptedAndClearedAtOrBelowTheFloor) {
  const auto r = of({ballot(6), {live("a/b", 4)}});
  EXPECT_EQ(of({ballot(6), {live("a/b", 4), cleared("a/c", 6)}}), r) << "cleared at the floor";
  EXPECT_EQ(of({ballot(6), {live("a/b", 4), cleared("a/c", 5)}}), r) << "cleared below it";
  EXPECT_NE(of({ballot(6), {live("a/b", 4), cleared("a/c", 7)}}), r) << "cleared above it is a change";
  EXPECT_EQ(of({ballot(6), {live("a/b", 4), PrefixEntry{name("a/p"), {}, {}, false, false}}}), r) << "promised only";
  // Every name is under an empty prefix, Dannan's own records too.
  const auto record = record_name(TxnId{});
  ASSERT_TRUE(is_reserved(record));
  EXPECT_EQ(of({{}, {PrefixEntry{record, ballot(4), ballot(4), true, false}, live("a/b", 4)}}, ""), of({{}, {live("a/b", 4)}}, ""));
}

TEST(PrefixUnder, IsByBytes) {
  EXPECT_TRUE(under(name("a/b"), name("a/")));
  EXPECT_TRUE(under(name("a/"), name("a/")));
  EXPECT_TRUE(under(name("b"), name("")));
  EXPECT_FALSE(under(name("a"), name("a/")));
  EXPECT_FALSE(under(name("ab"), name("a/")));
}

TEST(PrefixHeldUnder, IsWhatWasAcceptedUnderTheSetInByteOrder) {
  const auto state = [](uint64_t promised, uint64_t accepted, uint64_t version) {
    AcceptorState out;
    out.promised = ballot(promised);
    out.accepted = out.changed_at = ballot(accepted);
    out.set_version = version;
    return out;
  };
  Held loaded;
  loaded.slot.forget_floor = ballot(2);
  const auto hold = [&loaded](const Name& at, AcceptorState held) {
    loaded.names.push_back(at);
    loaded.states.push_back(std::move(held));
  };
  auto intent = state(5, 5, 4);
  intent.value = encode_intent(Intent{});
  auto valued = state(4, 4, 5);
  valued.has_value = true;  // loaded without it
  hold(name("a/c"), intent);
  hold(name("a/b"), valued);
  hold(name("a/d"), state(3, 3, 4));  // cleared
  hold(name("a/e"), state(8, 0, 0));  // promised only
  hold(name("a/f"), state(7, 7, 3));  // left by an older set
  hold(record_name(TxnId{}), state(99, 99, 4));
  const auto held = held_under(loaded, 4);
  EXPECT_EQ(held.forget_floor, ballot(2));
  EXPECT_EQ(held.entries, (std::vector<PrefixEntry>{live("a/b", 4), {name("a/c"), ballot(5), ballot(5), true, true}, cleared("a/d", 3)}));
  // A promise only, and a state of an older set, are promises all the same; no change of a record alters a revision.
  EXPECT_EQ(highest_under(loaded), ballot(8));
  EXPECT_EQ(highest_under(Held{}), Ballot{});
}

TEST(PrefixMerge, TakesEachNamesHighestAcceptedInByteOrder) {
  const auto out =
      merge({node(1), node(2)}, {{ballot(1), {live("a/b", 4), live("a/d", 3)}}, {ballot(2), {live("a/b", 7), live("a/c", 3), live("a/d", 3)}}}, three());
  EXPECT_EQ(out.forget_floor, ballot(2));
  EXPECT_EQ(out.entries, (std::vector<PrefixEntry>{live("a/b", 7), live("a/c", 3), live("a/d", 3)}));
  EXPECT_EQ(out.uncertain, (std::vector<Name>{name("a/b"), name("a/c")}));
}

TEST(PrefixMerge, ANameReadAgainAtAHigherBallotIsUncertainUntilAMajorityHoldsIt) {
  const PrefixHeld old{{}, {live("a/b", 4)}};
  const PrefixHeld repaired{{}, {live("a/b", 4, 9)}};
  EXPECT_EQ(merge({node(1), node(2)}, {old, repaired}, three()).uncertain, std::vector<Name>{name("a/b")});
  EXPECT_TRUE(merge({node(1), node(2), node(3)}, {repaired, old, repaired}, three()).uncertain.empty());
}

TEST(PrefixMerge, APurgeHalfDoneLeavesNothingUncertain) {
  // One acceptor has erased the cleared name and raised its floor; the other has yet to.
  const auto out = merge({node(1), node(2)}, {{ballot(6), {}}, {{}, {cleared("a/b", 6)}}}, three());
  EXPECT_EQ(out.forget_floor, ballot(6));
  EXPECT_TRUE(out.entries.empty());
  EXPECT_TRUE(out.uncertain.empty());
}

TEST(PrefixMerge, OfNothingIsNothing) {
  EXPECT_TRUE(merge({}, {}, three()).entries.empty());
  EXPECT_TRUE(merge({node(1), node(2)}, {{}, {}}, three()).uncertain.empty());
}

TEST(PrefixMerge, OfAPairWhatTheFirstMemberHoldsIsDecidedAndWhatTheSecondAloneHoldsIsNot) {
  const auto pair = ReplicaSet::of({node(1), node(2)}, 1);
  const PrefixHeld behind;
  const PrefixHeld ahead{{}, {live("a/b", 4)}};
  EXPECT_TRUE(merge({node(1), node(2)}, {ahead, behind}, pair).uncertain.empty());
  EXPECT_EQ(merge({node(1), node(2)}, {behind, ahead}, pair).uncertain, std::vector<Name>{name("a/b")});
}

TEST(PrefixMerge, RefusesAnswersWithoutTheirNodes) { EXPECT_THROW(merge({node(1)}, {{}, {}}, three()), std::invalid_argument); }
