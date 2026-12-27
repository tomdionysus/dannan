//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The lease on the list, from the design's 4.6 and 4.2.

#include <gtest/gtest.h>

#include <chrono>
#include <vector>

#include "dannan/cluster/fence.h"

namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds fence{1000};

NodeId id_of(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

contract::TimePoint at(int ms) { return contract::TimePoint(milliseconds(1'000'000 + ms)); }

Fence::Seat seat_of(uint64_t version, std::vector<uint8_t> nodes, uint64_t incarnation = 1, milliseconds f = fence) {
  Fence::Seat seat{.version = version, .incarnation = incarnation, .voters = {}, .fence = f};
  for (const uint8_t node : nodes) seat.voters.push_back(id_of(node));
  return seat;
}

TEST(ClusterFence, ANodeWithNoSeatHoldsNoLease) {
  Fence lease(id_of(1));
  EXPECT_FALSE(lease.until(at(0)));
  lease.seated(seat_of(1, {1}), false, at(0));
  EXPECT_TRUE(lease.until(at(0)));
  lease.unseated();
  EXPECT_FALSE(lease.until(at(0)));
}

TEST(ClusterFence, ALoneMemberHoldsItByItself) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1}), false, at(0));
  EXPECT_EQ(lease.until(at(5000)), at(5000) + fence);
}

TEST(ClusterFence, OfAPairTheFirstHoldsItAloneAndTheSecondNeedsTheFirst) {
  Fence first(id_of(1));
  first.seated(seat_of(1, {1, 2}), false, at(0));
  EXPECT_TRUE(first.until(at(5000)));
  Fence second(id_of(2));
  second.seated(seat_of(1, {1, 2}), false, at(0));
  EXPECT_FALSE(second.until(at(0)));
  second.acknowledged(id_of(1), 1, 1, at(100));
  EXPECT_EQ(second.until(at(200)), at(1100));
}

TEST(ClusterFence, ItRunsFromWhenTheQuestionWasSentAndEndsAFenceTimeLater) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(0));
  EXPECT_EQ(lease.until(at(900)), at(1000));
  EXPECT_TRUE(lease.until(at(1000)));
  EXPECT_FALSE(lease.until(at(1001)));
}

TEST(ClusterFence, AnAnswerToAnEarlierQuestionDoesNotShortenIt) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(500));
  lease.acknowledged(id_of(2), 1, 1, at(100));
  EXPECT_EQ(lease.until(at(600)), at(1500));
}

TEST(ClusterFence, ADecidingHalfMustHaveAcknowledgedAndTheOldestOfItSetsTheEnd) {
  Fence lease(id_of(5));
  lease.seated(seat_of(1, {1, 2, 3, 4, 5}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(100));
  EXPECT_FALSE(lease.until(at(200)));
  lease.acknowledged(id_of(3), 1, 1, at(300));
  EXPECT_EQ(lease.until(at(400)), at(1100));
  lease.acknowledged(id_of(4), 1, 1, at(350));
  EXPECT_EQ(lease.until(at(400)), at(1300)) << "the two newest and itself are enough";
}

TEST(ClusterFence, AcknowledgementsOfTwoVersionsAreNotCountedTogether) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3, 4, 5}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(100));
  lease.seated(seat_of(2, {1, 2, 3, 4, 5}), false, at(200));
  lease.acknowledged(id_of(3), 2, 1, at(210));
  EXPECT_FALSE(lease.until(at(220)));
  lease.acknowledged(id_of(4), 2, 1, at(215));
  EXPECT_EQ(lease.until(at(220)), at(1210));
}

TEST(ClusterFence, TheLeaseOnAVersionRunsOnForAFenceTimeAfterTheNextIsLearnt) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(400));
  lease.seated(seat_of(2, {1, 2, 3}), false, at(500));
  EXPECT_EQ(lease.until(at(600)), at(1400));
  EXPECT_FALSE(lease.until(at(1401)));
}

TEST(ClusterFence, AVoteEndsThisNodesOwnAcknowledgementAsOfTheVote) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2}), false, at(0));
  lease.voted_out(1, at(300));
  EXPECT_EQ(lease.until(at(400)), at(1300)) << "asked for before the vote, so good for a fence time";
  lease.voted_out(1, at(900));
  EXPECT_FALSE(lease.until(at(1301))) << "a second vote out of one version gives nothing back";
  lease.voted_out(7, at(900));
}

TEST(ClusterFence, AVoteFromBeforeTheStartCountsForNothing) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1}), true, at(0));
  EXPECT_FALSE(lease.until(at(0)));
}

TEST(ClusterFence, LearningTheNextVersionEndsThisNodesOwnAcknowledgementOfTheLast) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2}), false, at(0));
  lease.seated(seat_of(2, {2, 1}), false, at(100));
  EXPECT_EQ(lease.until(at(200)), at(1100));
  EXPECT_FALSE(lease.until(at(1101)));
}

TEST(ClusterFence, WhatWasAcknowledgedToAnotherIncarnationIsNotThisOnes) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(100));
  lease.seated(seat_of(2, {1, 2, 3}, 2), false, at(200));
  EXPECT_FALSE(lease.until(at(200)));
  lease.acknowledged(id_of(2), 2, 1, at(200));
  EXPECT_FALSE(lease.until(at(200)));
  lease.acknowledged(id_of(2), 2, 2, at(200));
  EXPECT_TRUE(lease.until(at(200)));
}

TEST(ClusterFence, ANodeThatMayNotVoteAcknowledgesNothingToItself) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1}), false, at(0));
  lease.set_may_vote(false);
  EXPECT_FALSE(lease.until(at(0)));
  lease.voted_out(1, at(0));
  EXPECT_FALSE(lease.until(at(0)));
}

TEST(ClusterFence, UnderARecordItCannotReadTheLeaseRunsOut) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1}), false, at(0));
  lease.superseded(at(100));
  lease.superseded(at(600));
  EXPECT_EQ(lease.until(at(700)), at(1100));
  lease.acknowledged(id_of(1), 2, 1, at(700));
  EXPECT_FALSE(lease.until(at(1101)));
}

TEST(ClusterFence, EachVersionsLeaseRunsUnderItsOwnFenceTime) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}, 1, milliseconds(3000)), false, at(0));
  lease.acknowledged(id_of(2), 1, 1, at(0));
  lease.seated(seat_of(2, {1, 2, 3}), false, at(100));
  lease.acknowledged(id_of(2), 2, 1, at(100));
  EXPECT_EQ(lease.until(at(200)), at(3000));
  lease.seated(seat_of(2, {1}), false, at(300));
  EXPECT_EQ(lease.until(at(3001)), std::nullopt) << "one version is taken once";
}

TEST(ClusterFence, AVersionLongSupersededIsForgotten) {
  Fence lease(id_of(1));
  lease.seated(seat_of(1, {1, 2, 3}), false, at(0));
  lease.seated(seat_of(2, {1, 2, 3}), false, at(100));
  lease.seated(seat_of(3, {1, 2, 3}), false, at(1101));
  lease.acknowledged(id_of(2), 1, 1, at(1101));
  lease.acknowledged(id_of(3), 1, 1, at(1101));
  EXPECT_FALSE(lease.until(at(1101)));
}

}  // namespace
}  // namespace dannan::cluster
