//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Placement: the inventory's "Placement" table. Rendezvous for
// capacity-independent placement, capacity-aware placement over the 2^32
// shard space with failure domains preferred and fallbacks after, the R=1
// logical capacity, commit-replica order, and the advert filter. Capacity
// is read from the advert the hosted system names, under salts it names
// (wire v1, section 3).

#include "dannan/placement/placement.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <set>

#include "dannan/status/readiness.h"

namespace dannan::placement {
namespace {

using membership::NodeRecord;

const Scheme scheme{"test/fallback", "test/extra-domain", "capacity"};

NodeRecord node(uint8_t n, uint64_t capacity = 100, const std::string& domain = {}) {
  NodeRecord out;
  out.id.bytes[0] = n;
  out.adverts["capacity"] = membership::u64_advert(capacity);
  out.failure_domain = domain;
  return out;
}

std::vector<uint8_t> key_of(uint32_t n) {
  std::vector<uint8_t> key(32);
  std::mt19937 random(n);
  for (auto& byte : key) byte = static_cast<uint8_t>(random());
  return key;
}

std::set<identity::NodeId> ids(const std::vector<NodeRecord>& nodes, size_t count) {
  std::set<identity::NodeId> out;
  for (size_t i = 0; i < count && i < nodes.size(); ++i) out.insert(nodes[i].id);
  return out;
}

// Item 7 (agreed with Dagda, Louhi, Kvasir): a node advertising draining or not_ready is demoted,
// never removed. The preferred owners come from the ready and degraded nodes while there are
// enough of them; draining nodes then not_ready ones follow as fallbacks, so a placement always
// fills and a node that comes back takes its own shards back.
NodeRecord with_health(NodeRecord record, status::Health health) {
  status::set_health_advert(record, health);
  return record;
}

// Named slots (0.13.0, Manannan's ns1 to ns4): distinct nodes, the same from the same inputs, and a
// slot moves only when its own node leaves.
TEST(Placement, NamedSlotsMoveOnlyWhenTheirOwnNodeLeaves) {
  const std::vector<std::string> slots{"ns1", "ns2", "ns3", "ns4"};
  std::vector<identity::NodeId> candidates;
  for (uint8_t n = 1; n <= 6; ++n) candidates.push_back(node(n).id);
  const auto first = named_slots(slots, candidates, {}, "manannan");
  ASSERT_EQ(first.size(), 4u);
  std::set<identity::NodeId> distinct;
  for (const auto& [slot, holder] : first) distinct.insert(holder);
  EXPECT_EQ(distinct.size(), 4u);
  // The same inputs, in another order, the same slots.
  auto shuffled = candidates;
  std::reverse(shuffled.begin(), shuffled.end());
  EXPECT_EQ(named_slots(slots, shuffled, {}, "manannan"), first);
  // Another salt places apart (with six candidates and four slots, some slot differs).
  EXPECT_NE(named_slots(slots, candidates, {}, "another"), first);
  // ns2's node leaves: only ns2 moves, to a node no slot holds.
  const auto leaving = first.at("ns2");
  std::vector<identity::NodeId> fewer;
  for (const auto& id : candidates)
    if (id != leaving) fewer.push_back(id);
  const auto after = named_slots(slots, fewer, first, "manannan");
  ASSERT_EQ(after.size(), 4u);
  for (const auto* slot : {"ns1", "ns3", "ns4"}) EXPECT_EQ(after.at(slot), first.at(slot)) << slot;
  EXPECT_NE(after.at("ns2"), leaving);
  // A newcomer moves nothing.
  auto more = fewer;
  more.push_back(node(9).id);
  EXPECT_EQ(named_slots(slots, more, after, "manannan"), after);
  // Fewer candidates than slots: the slots with no free node stay empty.
  const auto two = named_slots(slots, {candidates[0], candidates[1]}, {}, "manannan");
  EXPECT_EQ(two.size(), 2u);
  EXPECT_TRUE(two.contains("ns1"));
  EXPECT_TRUE(two.contains("ns2"));
  // A previous that names one node twice keeps it for the first slot only.
  const auto twice = named_slots(slots, candidates, {{"ns1", candidates[0]}, {"ns2", candidates[0]}}, "manannan");
  EXPECT_EQ(twice.at("ns1"), candidates[0]);
  EXPECT_NE(twice.at("ns2"), candidates[0]);
}

TEST(Placement, ByCapacityDemotesDrainingThenNotReadyNodes) {
  std::vector<NodeRecord> nodes;
  for (uint8_t n = 1; n <= 6; ++n) nodes.push_back(node(n, 100, std::string(1, static_cast<char>('a' + n))));
  nodes[1] = with_health(nodes[1], status::Health::not_ready);
  nodes[3] = with_health(nodes[3], status::Health::draining);
  nodes[4] = with_health(nodes[4], status::Health::degraded);
  for (uint32_t k = 0; k < 300; ++k) {
    const auto out = by_capacity(key_of(k), nodes, 3, scheme);
    ASSERT_EQ(out.size(), 6u);
    for (size_t i = 0; i < 4; ++i) {
      EXPECT_NE(status::health_of(out[i]), status::Health::draining) << k << " " << i;
      EXPECT_NE(status::health_of(out[i]), status::Health::not_ready) << k << " " << i;
    }
    EXPECT_EQ(status::health_of(out[4]), status::Health::draining) << k;
    EXPECT_EQ(status::health_of(out[5]), status::Health::not_ready) << k;
  }
}

TEST(Placement, HealthIsIgnoredWhenAskedOrWhenTooFewNodesAreHealthy) {
  std::vector<NodeRecord> nodes{node(1), node(2), node(3)};
  const auto key = key_of(7);
  const auto plain = by_capacity(key, nodes, 3, scheme);
  for (auto& record : nodes) record = with_health(record, status::Health::not_ready);
  // None healthy: the placement is as it would be without health.
  EXPECT_EQ(ids(by_capacity(key, nodes, 3, scheme), 3), ids(plain, 3));
  nodes = {node(1), node(2), node(3)};
  const auto first = plain.front().id;
  for (auto& record : nodes)
    if (record.id == first) record = with_health(record, status::Health::draining);
  auto ignoring = scheme;
  ignoring.ignore_health = true;
  EXPECT_EQ(by_capacity(key, nodes, 3, ignoring).front().id, first);
  EXPECT_NE(by_capacity(key, nodes, 1, scheme).front().id, first);
}

TEST(Placement, ANodeBackToReadyTakesItsOwnShardsBack) {
  std::vector<NodeRecord> nodes{node(1, 100, "a"), node(2, 100, "b"), node(3, 100, "c"), node(4, 100, "d")};
  std::vector<std::set<identity::NodeId>> before;
  for (uint32_t k = 0; k < 100; ++k) before.push_back(ids(by_capacity(key_of(k), nodes, 2, scheme), 2));
  nodes[2] = with_health(nodes[2], status::Health::not_ready);
  for (uint32_t k = 0; k < 100; ++k) EXPECT_FALSE(ids(by_capacity(key_of(k), nodes, 2, scheme), 2).contains(nodes[2].id)) << k;
  nodes[2] = with_health(nodes[2], status::Health::ready);
  for (uint32_t k = 0; k < 100; ++k) EXPECT_EQ(ids(by_capacity(key_of(k), nodes, 2, scheme), 2), before[k]) << k;
}

TEST(Placement, RendezvousPassesOverUnhealthyNodesWhileEnoughAreHealthy) {
  std::vector<NodeRecord> nodes{node(1), node(2), node(3), node(4)};
  nodes[0] = with_health(nodes[0], status::Health::draining);
  nodes[1] = with_health(nodes[1], status::Health::not_ready);
  for (uint32_t k = 0; k < 100; ++k) {
    const auto out = rendezvous(key_of(k), nodes, 2);
    EXPECT_EQ(ids(out, 2), (std::set<identity::NodeId>{nodes[2].id, nodes[3].id})) << k;
    EXPECT_EQ(rendezvous(key_of(k), nodes, 3).size(), 3u);
    EXPECT_EQ(ids(rendezvous(key_of(k), nodes, 2, true), 2), ids(rendezvous(key_of(k), {node(1), node(2), node(3), node(4)}, 2), 2));
  }
}

TEST(Placement, RendezvousIsDeterministicAndPrefersDistinctDomains) {
  const std::vector<NodeRecord> nodes{node(1, 1, "a"), node(2, 1, "a"), node(3, 1, "b"), node(4, 1, "c")};
  for (uint32_t k = 0; k < 200; ++k) {
    const auto key = key_of(k);
    const auto first = rendezvous(key, nodes, 3);
    ASSERT_EQ(first.size(), 3u);
    EXPECT_EQ(ids(first, 3), ids(rendezvous(key, nodes, 3), 3));
    std::set<std::string> domains;
    for (const auto& n : first) domains.insert(n.failure_domain);
    EXPECT_EQ(domains.size(), 3u);
  }
  // More copies than domains: filled from the rest; never more than nodes.
  EXPECT_EQ(rendezvous(key_of(1), nodes, 4).size(), 4u);
  EXPECT_EQ(rendezvous(key_of(1), nodes, 9).size(), 4u);
}

// Every node appears once: the preferred owners, then the fallbacks.
TEST(Placement, CapacityPlacementListsEveryNodeOncePreferredFirst) {
  const std::vector<NodeRecord> nodes{node(1, 10, "a"), node(2, 20, "a"), node(3, 30, "b"), node(4, 40, "c"), node(5, 0, "d")};
  for (uint32_t k = 0; k < 300; ++k) {
    const auto placed = by_capacity(key_of(k), nodes, 3, scheme);
    ASSERT_EQ(placed.size(), nodes.size());
    EXPECT_EQ(ids(placed, placed.size()).size(), nodes.size());
    std::set<std::string> domains;
    for (size_t i = 0; i < 3; ++i) domains.insert(placed[i].failure_domain);
    EXPECT_EQ(domains.size(), 3u) << "key " << k;
  }
  EXPECT_TRUE(by_capacity(key_of(1), {}, 2, scheme).empty());
  EXPECT_TRUE(by_capacity(key_of(1), nodes, 0, scheme).empty());
}

// Capacity, not free space, sets the share: a node three times larger owns
// about three times the shards.
TEST(Placement, SharesFollowCapacity) {
  const std::vector<NodeRecord> nodes{node(1, 100), node(2, 300)};
  std::map<uint8_t, int> owned;
  for (uint32_t k = 0; k < 8000; ++k) ++owned[by_capacity(key_of(k), nodes, 1, scheme).front().id.bytes[0]];
  const double ratio = static_cast<double>(owned[2]) / owned[1];
  EXPECT_GT(ratio, 2.6);
  EXPECT_LT(ratio, 3.4);
}

// R=1: a newcomer takes only the shards it wins; no existing owner hands a
// shard to another existing owner.
TEST(Placement, ANewcomerOnlyTakesShardsItWins) {
  std::vector<NodeRecord> nodes{node(1, 100), node(2, 200), node(3, 150)};
  std::vector<identity::NodeId> before;
  for (uint32_t k = 0; k < 3000; ++k) before.push_back(by_capacity(key_of(k), nodes, 1, scheme).front().id);
  nodes.push_back(node(4, 120));
  for (uint32_t k = 0; k < 3000; ++k) {
    const auto after = by_capacity(key_of(k), nodes, 1, scheme).front().id;
    EXPECT_TRUE(after == before[k] || after == node(4).id) << "key " << k;
  }
}

// What a write can count on storing as R distinct copies: R=1 aggregates
// every node; R=2 is held back by the largest node, which can hold only one
// copy of anything.
TEST(Placement, LogicalCapacityHonoursTheCopies) {
  EXPECT_EQ(logical_capacity({node(1, 10), node(2, 20), node(3, 30)}, 1, "capacity"), 60u);
  EXPECT_EQ(logical_capacity({node(1, 1), node(2, 1), node(3, 10)}, 2, "capacity"), 2u);
  EXPECT_EQ(logical_capacity({node(1, 10), node(2, 10)}, 2, "capacity"), 10u);
  EXPECT_EQ(logical_capacity({}, 2, "capacity"), 0u);
  EXPECT_EQ(logical_capacity({node(1, 10)}, 0, "capacity"), 0u);
  // Two domains for three copies: counted by node.
  EXPECT_EQ(logical_capacity({node(1, 10, "a"), node(2, 10, "a"), node(3, 10, "b")}, 3, "capacity"), 10u);
}

TEST(Placement, CommitReplicasGoLocalFirstThenByRoundTrip) {
  const std::vector<NodeRecord> replicas{node(1), node(2), node(3), node(4)};
  const auto ordered = order_commit_replicas(replicas, node(3).id, [](const identity::NodeId& id) -> std::optional<std::chrono::milliseconds> {
    if (id.bytes[0] == 1) return std::chrono::milliseconds(40);
    if (id.bytes[0] == 4) return std::chrono::milliseconds(5);
    return std::nullopt;
  });
  std::vector<uint8_t> order;
  for (const auto& n : ordered) order.push_back(n.id.bytes[0]);
  EXPECT_EQ(order, (std::vector<uint8_t>{3, 4, 1, 2}));
}

// A hosted system narrows placement to the nodes that serve it by an
// advert they carry (a store's "hosts extents").
TEST(Placement, ANodeWithoutTheAdvertIsNeverACandidate) {
  auto edge = node(2);
  edge.adverts.erase("capacity");
  const auto candidates = with_advert({node(1), edge, node(3)}, "capacity");
  ASSERT_EQ(candidates.size(), 2u);
  for (const auto& n : candidates) EXPECT_NE(n.id, edge.id);
}

// Capacity is whatever advert the scheme names: none, or one of another
// width, weighs nothing.
TEST(Placement, CapacityComesFromTheNamedAdvert) {
  auto odd = node(1, 50);
  odd.adverts["capacity"] = net::Bytes{1, 2, 3};
  EXPECT_EQ(capacity_of(node(1, 50), "capacity"), 50u);
  EXPECT_EQ(capacity_of(odd, "capacity"), 0u);
  EXPECT_EQ(capacity_of(node(1, 50), "other"), 0u);
  EXPECT_EQ(capacity_of(node(1, 50), ""), 0u);
  EXPECT_EQ(logical_capacity({node(1, 10), node(2, 20)}, 1, "other"), 0u);
}

// Told of level 0, bulk placement keeps relay-only nodes out of the
// preferred owners while enough others can be, and spills to them first;
// with too few others they are owners as before.
TEST(Placement, ARelayOnlyNodeIsNotAPreferredOwnerWhenAsked) {
  std::vector<NodeRecord> nodes{node(1, 100, "a"), node(2, 100, "b"), node(3, 100, "c"), node(4, 1000, "d")};
  nodes[3].path_class = membership::PathClass::relay_only;
  auto told = scheme;
  told.demote_relay_only = true;
  bool owned_before = false;
  for (uint32_t k = 0; k < 300; ++k) {
    const auto plain = by_capacity(key_of(k), nodes, 2, scheme);
    owned_before = owned_before || plain[0].id == nodes[3].id || plain[1].id == nodes[3].id;
    const auto placed = by_capacity(key_of(k), nodes, 2, told);
    ASSERT_EQ(placed.size(), nodes.size());
    EXPECT_NE(placed[0].id, nodes[3].id);
    EXPECT_NE(placed[1].id, nodes[3].id);
    EXPECT_EQ(placed[2].id, nodes[3].id);
  }
  EXPECT_TRUE(owned_before);  // without being told, it is an owner for some keys
  // Four copies of four nodes: everyone is an owner regardless.
  EXPECT_EQ(by_capacity(key_of(1), nodes, 4, told).size(), 4u);
  const auto all = by_capacity(key_of(1), nodes, 4, told);
  EXPECT_TRUE(std::any_of(all.begin(), all.end(), [&](const NodeRecord& n) { return n.id == nodes[3].id; }));
}

// There are no default salts: a hosted system names its own.
TEST(Placement, ASchemeNamesItsSalts) {
  const std::vector<NodeRecord> nodes{node(1), node(2)};
  EXPECT_THROW(by_capacity(key_of(1), nodes, 1, Scheme{"", "x", "capacity"}), std::invalid_argument);
  EXPECT_THROW(by_capacity(key_of(1), nodes, 1, Scheme{"x", "", "capacity"}), std::invalid_argument);
  // Different salts, different fallback orders somewhere.
  const Scheme other{"other/fallback", "other/extra-domain", "capacity"};
  bool differs = false;
  for (uint32_t k = 0; k < 200 && !differs; ++k) differs = by_capacity(key_of(k), nodes, 1, scheme) != by_capacity(key_of(k), nodes, 1, other);
  EXPECT_TRUE(differs);
}

// Macha is the source of truth for where its bytes live: a different answer
// here re-homes every object. The reference is Macha's, generated on Linux
// aarch64 and owned by the Macha session.
TEST(Placement, MatchesMachasReferenceEverywhere) {
  std::ifstream in(DANNAN_TEST_FIXTURES "/placement-vectors.txt");
  ASSERT_TRUE(in.good());
  while (in.peek() == '#') in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
  const auto hex = [](const std::string& text) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoi(text.substr(i, 2), nullptr, 16)));
    return out;
  };
  const auto indices = [&](size_t count) {
    std::vector<size_t> out(count);
    for (auto& index : out) in >> index;
    return out;
  };
  const Scheme machas{"macha/data-fallback/v7", "macha/data-extra-domain/v7", "capacity"};
  size_t cases = 0;
  size_t orders = 0;
  size_t capacities = 0;
  in >> cases;
  EXPECT_EQ(cases, 10u);
  for (size_t c = 0; c < cases; ++c) {
    std::string name;
    size_t count = 0;
    in >> name >> count;
    std::vector<NodeRecord> nodes;
    std::map<identity::NodeId, size_t> position;
    for (size_t n = 0; n < count; ++n) {
      std::string id, domain;
      uint64_t capacity = 0;
      in >> id >> domain >> capacity;
      NodeRecord record;
      const auto bytes = hex(id);
      std::copy(bytes.begin(), bytes.end(), record.id.bytes.begin());
      record.failure_domain = domain == "-" ? "" : domain;
      record.adverts["capacity"] = membership::u64_advert(capacity);
      position[record.id] = n;
      nodes.push_back(std::move(record));
    }
    const auto order = [&](const std::vector<NodeRecord>& placed) {
      std::vector<size_t> out;
      for (const auto& node : placed) out.push_back(position.at(node.id));
      return out;
    };
    size_t logical = 0;
    in >> logical;
    for (size_t l = 0; l < logical; ++l, ++capacities) {
      size_t replicas = 0;
      uint64_t expected = 0;
      in >> replicas >> expected;
      EXPECT_EQ(logical_capacity(nodes, replicas, "capacity"), expected) << name << " R=" << replicas;
    }
    size_t keys = 0;
    in >> keys;
    for (size_t k = 0; k < keys; ++k) {
      std::string key_name, key_hex;
      size_t placements = 0;
      in >> key_name >> key_hex >> placements;
      const auto key = hex(key_hex);
      for (size_t p = 0; p < placements; ++p, orders += 2) {
        size_t replicas = 0, length = 0;
        in >> replicas >> length;
        const auto capacity_order = indices(length);
        in >> length;
        const auto rendezvous_order = indices(length);
        EXPECT_EQ(order(by_capacity(key, nodes, replicas, machas)), capacity_order) << name << " " << key_name << " R=" << replicas;
        EXPECT_EQ(order(rendezvous(key, nodes, replicas)), rendezvous_order) << name << " " << key_name << " R=" << replicas;
      }
    }
  }
  EXPECT_EQ(orders, 2704u);
  EXPECT_EQ(capacities, 26u);
}

// Macha's exact boundary: the 8 GiB node owns 3,354,133 of 2^32 shards, the tail of
// the shard space, with these ids.
TEST(Placement, TheQuotaBoundaryIsExact) {
  constexpr uint64_t GiB = 1024ull * 1024 * 1024;
  constexpr uint64_t TiB = 1024 * GiB;
  const auto at = [](uint8_t tag, uint64_t capacity) {
    NodeRecord record;
    record.id.bytes.back() = tag;
    record.adverts["capacity"] = membership::u64_advert(capacity);
    return record;
  };
  const std::vector<NodeRecord> nodes{at(1, 10 * TiB), at(2, 10 * TiB), at(3, 8 * GiB)};
  EXPECT_EQ(logical_capacity(nodes, 2, "capacity"), 10 * TiB + 4 * GiB);
  EXPECT_EQ(logical_capacity({nodes[0], nodes[2]}, 2, "capacity"), 8 * GiB);
  const Scheme machas{"macha/data-fallback/v7", "macha/data-extra-domain/v7", "capacity"};
  const auto shard = [](uint32_t value) {
    std::array<uint8_t, 32> key{};
    for (int i = 0; i < 4; ++i) key[static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (24 - 8 * i));
    return key;
  };
  const auto small_owns = [&](uint32_t value) {
    const auto placed = by_capacity(shard(value), nodes, 2, machas);
    EXPECT_EQ(placed.size(), 3u);
    EXPECT_NE(placed[0].id, placed[1].id);
    return placed[0].id == nodes[2].id || placed[1].id == nodes[2].id;
  };
  const auto first_small = static_cast<uint32_t>(shard_count - 3'354'133);
  EXPECT_FALSE(small_owns(first_small - 1));
  EXPECT_TRUE(small_owns(first_small));
  EXPECT_TRUE(small_owns(std::numeric_limits<uint32_t>::max()));
}

}  // namespace
}  // namespace dannan::placement
