//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A peer silent past dead_after and heard again before this node has re-read its roster (Ilmarinen's
// finding, 2026-12-21). The roster watch promises a `left` for a node not heard of for dead_after and a
// `joined` for one heard of anew, whenever the node came to look.

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;
using Kind = RosterChange::Kind;

constexpr uint64_t steps = 2'000'000;

// Three nodes, node 0 watching. Its two re-reads of the roster on time alone are both held off: the
// health step by an hour's telemetry interval, the membership pass by its own exchanges, kept back
// by the network, as a pass books the next only once its exchanges are over.
struct Bed {
  World world;
  std::vector<RosterChange> roster;
  std::vector<RosterChange> neighbour;  // the same of node 1
  std::vector<std::optional<net::Bytes>> role;
  SimNodes nodes;
  size_t hold = 0;
  bool silent = false;

  explicit Bed(uint64_t seed) : world(seed), nodes(world, 3, {}, 0, 0, false) {
    nodes.configure = [](size_t i, NodeConfig& config) {
      config.exchange_budget = i == 0 ? std::chrono::milliseconds(1h) : 200ms;
      if (i == 0) config.telemetry_interval = 1h;
    };
    nodes.start_all();
  }

  bool lists(size_t at, size_t other) {
    const auto active = nodes.node(at).context().nodes().active();
    return std::any_of(active.begin(), active.end(), [&](const auto& node) { return node.id == nodes.id(other); });
  }

  // Node 2, and node 1 too where `both`, known, watched, then cut from node 0 until node 0 no longer
  // lists it, nothing re-read since.
  void fall_silent(bool both = false) {
    auto& network = nodes.network();
    nodes.node(2).context().nodes().advertise("role", net::Bytes{7});
    nodes.node(0).context().nodes().watch(world.io.get_executor(), [this](RosterChange change) {
      if (change.node.id == nodes.id(1)) neighbour.push_back(change);
      if (change.node.id == nodes.id(2)) roster.push_back(std::move(change));
    });
    nodes.node(0).context().nodes().watch_advert("role", 1h, world.io.get_executor(), [this](AdvertChange change) {
      if (change.node == nodes.id(2)) role.push_back(std::move(change.value));
    });
    ASSERT_TRUE(world.run_until([&] { return lists(0, 1) && lists(1, 2) && lists(2, 0) && !roster.empty() && !neighbour.empty() && role.size() == 1; }, steps));
    hold = network.hold({net::message::members, SimNetwork::Leg::request, 0, std::nullopt});
    ASSERT_TRUE(world.run_until([&] { return network.held(hold) >= 2; }, steps)) << "a pass waits on both peers";
    roster.clear();
    neighbour.clear();
    role.clear();
    if (both) {
      network.partition({{0}, {1, 2}});
    } else {
      network.partition({{0}, {2}});
    }
    ASSERT_TRUE(world.run_until([&] { return !lists(0, 2) && !(both && lists(0, 1)); }, steps));
    ASSERT_TRUE(roster.empty() && neighbour.empty()) << "node 0 re-read its roster in the gap: the case is not forced";
    ASSERT_TRUE(role.empty());
    silent = true;
  }

  // Heard again, and whatever that posts delivered.
  void comes_back() {
    ASSERT_TRUE(world.run_until([&] { return lists(0, 1) && lists(0, 2); }, steps));
    const auto then = world.now_ms() + 50;
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= then; }, steps));
  }

  static void expect_left_then_joined(const std::vector<RosterChange>& changes) {
    const auto told = [&](Kind kind) { return std::count_if(changes.begin(), changes.end(), [&](const auto& change) { return change.kind == kind; }); };
    ASSERT_GE(changes.size(), 2u);
    EXPECT_EQ(changes[0].kind, Kind::left);
    EXPECT_EQ(changes[1].kind, Kind::joined);
    EXPECT_EQ(told(Kind::left), 1);
    EXPECT_EQ(told(Kind::joined), 1);
  }
};

TEST(SimReturn, APeerHeardAgainDirectlyIsToldAsLeftThenJoined) {
  Bed bed(2101);
  bed.fall_silent();
  ASSERT_TRUE(bed.silent);
  bed.nodes.network().heal();
  bed.comes_back();
  Bed::expect_left_then_joined(bed.roster);
}

// The first of two to come back has the roster read again while the other is still away. The other is
// told either way; the first is the one that was missed.
TEST(SimReturn, TwoPeersLostTogetherAreEachToldAsLeftThenJoined) {
  Bed bed(2105);
  bed.fall_silent(true);
  ASSERT_TRUE(bed.silent);
  bed.nodes.network().heal();
  bed.comes_back();
  {
    SCOPED_TRACE("node 1");
    Bed::expect_left_then_joined(bed.neighbour);
  }
  {
    SCOPED_TRACE("node 2");
    Bed::expect_left_then_joined(bed.roster);
  }
}

// Node 0 and node 2 stay cut off: only node 1's roster, asked for before the silence and answered
// after it, says that node 2 is alive.
TEST(SimReturn, APeerHeardAgainByGossipIsToldAsLeftThenJoined) {
  Bed bed(2102);
  bed.fall_silent();
  ASSERT_TRUE(bed.silent);
  ASSERT_GE(bed.nodes.network().release(bed.hold), 2u);
  bed.comes_back();
  Bed::expect_left_then_joined(bed.roster);
}

// The two records tell a restart from a silence.
TEST(SimReturn, ARestartInTheGapLeavesWithTheOldIncarnationAndJoinsWithTheNew) {
  Bed bed(2103);
  bed.fall_silent();
  ASSERT_TRUE(bed.silent);
  const auto before = bed.nodes.node(2).context().identity().durability_epoch();
  bed.nodes.restart(2);
  const auto after = bed.nodes.node(2).context().identity().durability_epoch();
  ASSERT_NE(before, after);
  bed.nodes.network().heal();
  bed.comes_back();
  Bed::expect_left_then_joined(bed.roster);
  EXPECT_EQ(bed.roster[0].node.incarnation, before);
  EXPECT_EQ(bed.roster[1].node.incarnation, after);
}

// Nodes::watch_advert: "a peer that leaves and rejoins inside the period is told as both".
TEST(SimReturn, AnAdvertWatcherIsToldTheWithdrawalThenTheValueInsideItsPeriod) {
  Bed bed(2104);
  bed.fall_silent();
  ASSERT_TRUE(bed.silent);
  bed.nodes.network().heal();
  bed.comes_back();
  ASSERT_EQ(bed.role.size(), 2u);
  EXPECT_EQ(bed.role[0], std::nullopt);
  EXPECT_EQ(bed.role[1], net::Bytes{7});
}

}  // namespace
}  // namespace dannan::test::sim
