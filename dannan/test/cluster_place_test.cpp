//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "dannan/cluster/place.h"

// Who holds a set, from the cluster's list alone (the design's 4.1, 4.7 and 4.11).
namespace dannan::cluster {
namespace {

using Nodes = std::vector<NodeId>;

NodeId node(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

Nodes nodes(const std::vector<uint8_t>& lasts) {
  Nodes out;
  for (const uint8_t each : lasts) out.push_back(node(each));
  return out;
}

Member member(uint8_t last, uint64_t capacity = 100) {
  Member out;
  out.node = node(last);
  out.incarnation = 1;
  out.systems = {
      {.system = "dagda", .holds_heads = true, .stores_objects = true, .capacity = capacity, .stored_format = 1, .capabilities = {"guards"}, .incarnation = 1}};
  return out;
}

List list_of(std::vector<Member> members) {
  List list;
  list.founding.generation = 7;
  list.version = 20;
  list.placement_version = 12;
  list.members = std::move(members);
  return list;
}

PlaceQuery heads(uint32_t slot = 0) {
  PlaceQuery query;
  query.system = "dagda";
  query.space = {.domain = "vol", .name = "heads"};
  query.space_count = 1;
  query.slot = slot;
  return query;
}

SpaceSettings copies(uint32_t replicas) {
  SpaceSettings settings;
  settings.replicas = replicas;
  return settings;
}

TEST(ClusterPlacing, AllWhoHoldHeadsWhereNoCountIsAsked) {
  const Placed placed = place(list_of({member(3), member(1), member(2)}), heads(), copies(0), 0);
  EXPECT_EQ(placed.refusal.reason, Reason::none);
  EXPECT_EQ(placed.members, nodes({3, 1, 2}));
}

TEST(ClusterPlacing, FewerMembersThanCopiesAreAllOfThem) {
  EXPECT_EQ(place(list_of({member(3), member(1)}), heads(), copies(5), 0).members, nodes({3, 1}));
  EXPECT_TRUE(place(list_of({}), heads(), copies(5), 0).members.empty());
}

TEST(ClusterPlacing, AnswersInTheListsOrderNeverTheOrderChosenIn) {
  std::vector<Member> members;
  for (const uint8_t each : std::vector<uint8_t>{9, 2, 7, 4, 8, 1}) members.push_back(member(each));
  const List list = list_of(members);
  for (uint32_t slot = 0; slot < 64; ++slot) {
    const Nodes placed = place(list, heads(slot), copies(3), 0).members;
    ASSERT_EQ(placed.size(), 3U);
    std::vector<size_t> at;
    for (const NodeId& each : placed) at.push_back(static_cast<size_t>(std::ranges::find(list.members, each, &Member::node) - list.members.begin()));
    EXPECT_TRUE(std::ranges::is_sorted(at)) << "slot " << slot;
  }
}

TEST(ClusterPlacing, TheSameMembersWhateverOrderTheListHasThemIn) {
  const List one = list_of({member(1), member(2, 300), member(3), member(4, 50)});
  const List other = list_of({member(4, 50), member(3), member(2, 300), member(1)});
  for (uint32_t slot = 0; slot < 64; ++slot) {
    Nodes a = place(one, heads(slot), copies(2), 0).members;
    Nodes b = place(other, heads(slot), copies(2), 0).members;
    std::ranges::sort(a);
    std::ranges::sort(b);
    EXPECT_EQ(a, b) << "slot " << slot;
  }
}

TEST(ClusterPlacing, ALeavingMemberIsNotPlacedAndASilentOneIs) {
  Member leaving = member(1);
  leaving.leaving = true;
  Member silent = member(2);
  silent.silent_since = contract::HlcStamp::of(5, 0);
  EXPECT_EQ(place(list_of({leaving, silent, member(3)}), heads(), copies(0), 0).members, nodes({2, 3}));
}

TEST(ClusterPlacing, OnlyMembersThatRunTheSystem) {
  Member none = member(1);
  none.systems.clear();
  Member other = member(2);
  other.systems.front().system = "mimir";
  EXPECT_EQ(place(list_of({none, other, member(3)}), heads(), copies(0), 0).members, nodes({3}));
}

TEST(ClusterPlacing, ASpaceIsHeldByWhoHoldsHeadsAndADomainsObjectsByWhoStoresThem) {
  Member heads_only = member(1);
  heads_only.systems.front().stores_objects = false;
  Member objects_only = member(2);
  objects_only.systems.front().holds_heads = false;
  const List list = list_of({heads_only, objects_only, member(3)});
  EXPECT_EQ(place(list, heads(), copies(0), 0).members, nodes({1, 3}));
  PlaceQuery objects = heads();
  objects.space.name.clear();
  EXPECT_EQ(place(list, objects, copies(0), 0).members, nodes({2, 3}));
}

TEST(ClusterPlacing, AMemberWithoutANeededCapabilityIsLeftOutByName) {
  Member able = member(1);
  able.systems.front().capabilities = {"floor", "guards"};
  Member leaving = member(4);
  leaving.leaving = true;
  SpaceSettings settings = copies(0);
  settings.capabilities_needed = {"guards", "floor"};
  const Placed placed = place(list_of({member(2), able, member(3), leaving}), heads(), settings, 0);
  EXPECT_EQ(placed.members, nodes({1}));
  EXPECT_EQ(placed.lacking_capability, nodes({2, 3}));
}

TEST(ClusterPlacing, TheFormationIsTheNewerOfThePlacementAndTheSettingsVersion) {
  const List list = list_of({member(1)});
  const Placed by_list = place(list, heads(), copies(0), 11);
  EXPECT_EQ(by_list.generation, 7U);
  EXPECT_EQ(by_list.formation, 12U);
  EXPECT_EQ(place(list, heads(), copies(0), 13).formation, 13U);
}

TEST(ClusterPlacing, RefusesWithNoFounding) {
  const Placed placed = place(List{}, heads(), copies(0), 0);
  EXPECT_EQ(placed.refusal.reason, Reason::not_founded);
  EXPECT_TRUE(placed.members.empty());
}

TEST(ClusterPlacing, RefusesAFunctionThisBuildLacks) {
  List list = list_of({member(1)});
  list.settings.placement_function = newest_placement_function + 1;
  const Placed placed = place(list, heads(), copies(0), 0);
  EXPECT_EQ(placed.refusal.reason, Reason::version_refused);
  EXPECT_TRUE(placed.members.empty());
}

TEST(ClusterPlacing, AMemberThatJoinsOnlyEntersASetAndOneThatGoesOnlyLeavesIt) {
  std::vector<Member> members;
  for (uint8_t each = 1; each <= 7; ++each) members.push_back(member(each, uint64_t{100} * each));
  const List before = list_of(members);
  members.push_back(member(8, 350));
  const List after = list_of(members);
  size_t entered = 0;
  for (uint32_t slot = 0; slot < 512; ++slot) {
    const Nodes had = place(before, heads(slot), copies(3), 0).members;
    const Nodes has = place(after, heads(slot), copies(3), 0).members;
    if (std::ranges::find(has, node(8)) == has.end()) {
      EXPECT_EQ(had, has) << "slot " << slot;
      continue;
    }
    ++entered;
    const auto kept = std::ranges::count_if(has, [&had](const NodeId& each) { return std::ranges::find(had, each) != had.end(); });
    EXPECT_EQ(kept, 2) << "slot " << slot;
  }
  EXPECT_GT(entered, 0U);
  EXPECT_LT(entered, 512U);
}

TEST(ClusterPlacing, SpacesOfOneSharedNameSitTogetherAndOthersApart) {
  std::vector<Member> members;
  for (uint8_t each = 1; each <= 9; ++each) members.push_back(member(each));
  const List list = list_of(members);
  size_t apart = 0;
  for (uint32_t slot = 0; slot < 64; ++slot) {
    PlaceQuery one = heads(slot);
    PlaceQuery other = heads(slot);
    other.space.name = "names";
    apart += place(list, one, copies(3), 0).members != place(list, other, copies(3), 0).members ? 1 : 0;
    one.shared_name = other.shared_name = "together";
    other.space_count = 5;
    EXPECT_EQ(place(list, one, copies(3), 0).members, place(list, other, copies(3), 0).members) << "slot " << slot;
  }
  EXPECT_GT(apart, 0U);
}

// Worked out apart from this code, in Python's whole numbers: a change of any answer here moves every set of a running
// cluster, and is a new placement function.
TEST(ClusterPlacing, TheAnswersOfFunctionNoughtNeverChange) {
  const List list = list_of({member(1, 100), member(2, 100), member(3, 200), member(4, 400), member(5, 0)});
  const std::vector<std::vector<uint8_t>> expected = {{1, 3, 4}, {2, 3, 4}, {2, 3, 4}, {2, 3, 4}, {1, 2, 4}, {1, 2, 4}, {2, 3, 4}, {2, 3, 4}};
  for (uint32_t slot = 0; slot < expected.size(); ++slot) EXPECT_EQ(place(list, heads(slot), copies(3), 0).members, nodes(expected[slot])) << "slot " << slot;
  std::map<NodeId, size_t> held;
  for (uint32_t slot = 0; slot < 4096; ++slot)
    for (const NodeId& each : place(list, heads(slot), copies(1), 0).members) ++held[each];
  const std::map<NodeId, size_t> shares = {{node(1), 529}, {node(2), 497}, {node(3), 1003}, {node(4), 2063}, {node(5), 4}};
  EXPECT_EQ(held, shares);
}

TEST(ClusterPlacing, TheGreatestCapacityDoesNotOverflow) {
  constexpr uint64_t most = std::numeric_limits<uint64_t>::max();
  const List list = list_of({member(1, most), member(2, 1), member(3, most)});
  for (uint32_t slot = 0; slot < 256; ++slot) EXPECT_EQ(place(list, heads(slot), copies(2), 0).members, nodes({1, 3})) << "slot " << slot;
}

}  // namespace
}  // namespace dannan::cluster
