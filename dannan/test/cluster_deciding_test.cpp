//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The deciding half (design 4.2), over every part of every group up to nine members.

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <vector>

#include "dannan/cluster/deciding.h"

namespace dannan::cluster {
namespace {

using Group = std::vector<identity::NodeId>;

constexpr uint32_t most = 9;

// A group in an order that is not the order of the ids: its first member has the highest.
Group group_of(uint32_t size) {
  Group group(size);
  for (uint32_t at = 0; at < size; ++at) group[at].bytes[0] = static_cast<uint8_t>(size - at);
  return group;
}

// The members of `group` whose bits are set in `part`.
auto in_part(const Group& group, uint32_t part) {
  return [&group, part](const identity::NodeId& node) {
    for (uint32_t at = 0; at < group.size(); ++at)
      if (group[at] == node) return ((part >> at) & 1u) != 0;
    return false;
  };
}

bool decides(const Group& group, uint32_t part) { return may_decide(group, in_part(group, part)); }

TEST(ClusterDeciding, MoreThanHalfDecidesAndExactlyHalfOnlyWithTheFirstMember) {
  for (uint32_t size = 1; size <= most; ++size) {
    const auto group = group_of(size);
    for (uint32_t part = 0; part < (1u << size); ++part) {
      const auto in = static_cast<uint32_t>(std::popcount(part));
      const auto out = size - in;
      EXPECT_EQ(decides(group, part), in > out || (in == out && (part & 1u) != 0)) << part << " of " << size;
    }
  }
}

TEST(ClusterDeciding, AnyTwoDecidingPartsShareAMember) {
  for (uint32_t size = 1; size <= most; ++size) {
    const auto group = group_of(size);
    std::vector<uint32_t> deciding;
    for (uint32_t part = 0; part < (1u << size); ++part)
      if (decides(group, part)) deciding.push_back(part);
    ASSERT_FALSE(deciding.empty());
    for (const auto a : deciding)
      for (const auto b : deciding) ASSERT_NE(a & b, 0u) << a << " and " << b << " of " << size;
  }
}

TEST(ClusterDeciding, OfAPartAndTheRestExactlyOneDecides) {
  for (uint32_t size = 1; size <= most; ++size) {
    const auto group = group_of(size);
    const uint32_t all = (1u << size) - 1;
    for (uint32_t part = 0; part <= all; ++part) EXPECT_NE(decides(group, part), decides(group, all & ~part)) << part << " of " << size;
  }
}

TEST(ClusterDeciding, APartBlocksWhereEveryDecidingPartHasOneOfIt) {
  for (uint32_t size = 1; size <= most; ++size) {
    const auto group = group_of(size);
    for (uint32_t part = 0; part < (1u << size); ++part) {
      bool met = true;
      for (uint32_t other = 0; other < (1u << size); ++other)
        if ((other & part) == 0 && decides(group, other)) met = false;
      EXPECT_EQ(may_block(group, in_part(group, part)), met) << part << " of " << size;
    }
  }
}

TEST(ClusterDeciding, OfTwoMembersTheFirstDecidesAloneAndTheSecondNever) {
  const auto pair = group_of(2);
  EXPECT_TRUE(decides(pair, 0b01));
  EXPECT_FALSE(decides(pair, 0b10));
}

TEST(ClusterDeciding, AStrangersAnswerIsNotCounted) {
  const auto group = group_of(3);
  identity::NodeId stranger;
  stranger.bytes[0] = 99;
  EXPECT_FALSE(may_decide(group, [&](const identity::NodeId& node) { return node == group[1] || node == stranger; }));
}

TEST(ClusterDeciding, AnEmptyGroupDecidesNothing) {
  EXPECT_FALSE(may_decide({}, [](const identity::NodeId&) { return true; }));
}

}  // namespace
}  // namespace dannan::cluster
