//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The list of the cluster (TODO/2026-12-26-cluster-design.md, 4.1 and 4.4), on whole nodes.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/agree/founding.h"
#include "dannan/cluster/cluster.h"
#include "dannan/identity/node_id.h"
#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;
using cluster::FoundResult;
using Answer = contract::Outcome<cluster::Found>;

constexpr uint64_t steps = 4'000'000;

bool lists(Node& node, const identity::NodeId& id) {
  const auto roster = node.context().nodes().active();
  return std::any_of(roster.begin(), roster.end(), [&](const membership::NodeRecord& record) { return record.id == id; });
}

Answer found_here(World& world, SimNodes& nodes, size_t i) {
  const auto came = std::make_shared<std::optional<Answer>>();
  nodes.node(i).found_act().run(10000ms, world.io.get_executor(), [came](Answer answer) { *came = std::move(answer); });
  EXPECT_TRUE(world.run_until([&] { return came->has_value(); }, steps));
  return came->value_or(Answer{});
}

TEST(SimClusterList, ANodeFoundsAloneAndKeepsItsListOverARestart) {
  World world(2701);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  EXPECT_EQ(nodes.node(0).chain_view()->version, 0u) << "it never founds by itself";
  const Answer answer = found_here(world, nodes, 0);
  ASSERT_TRUE(answer.ok()) << answer.message;
  EXPECT_EQ(answer.value.result, FoundResult::founded);
  const cluster::List list = nodes.node(0).chain_view()->list;
  ASSERT_EQ(list.members.size(), 1u);
  EXPECT_EQ(list.members[0].node, nodes.id(0));

  nodes.restart(0);
  EXPECT_EQ(nodes.node(0).chain_view()->version, 1u);
  EXPECT_EQ(nodes.node(0).chain_view()->list.founding, list.founding);
  const Answer again = found_here(world, nodes, 0);
  EXPECT_EQ(again.value.result, FoundResult::already_founded);
  EXPECT_EQ(again.value.founding, list.founding);
}

// 4.4, R27: for a kind that keeps nothing on disk.
TEST(SimClusterList, ANodeSetToFoundAtEachStartDoesSoUnasked) {
  World world(2707);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.configure = [](size_t, NodeConfig& config) { config.found_at_each_start = true; };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return nodes.node(0).chain_view()->version == 1; }, steps));
  const auto founding = nodes.node(0).chain_view()->founding;
  nodes.restart(0);
  world.run_until([] { return false; }, 100'000);
  EXPECT_EQ(nodes.node(0).chain_view()->founding, founding) << "what it still holds is not founded again";
  EXPECT_EQ(nodes.node(0).chain_view()->version, 1u);
}

TEST(SimClusterList, FoundingAtEachStartIsRefusedBesideAConfiguredPeer) {
  World world(2708);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.configure = [](size_t, NodeConfig& config) {
    config.found_at_each_start = true;
    config.bootstrap = {{.host = "203.0.113.7", .port = 4500}};
  };
  EXPECT_THROW(nodes.start_all(), std::invalid_argument);
}

// Every refusal of the act stands: this node holds an earlier version's id.
TEST(SimClusterList, FoundingAtEachStartFoundsOverNothing) {
  World world(2709);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.drawn_by_an_earlier_build = true;
  nodes.configure = [](size_t, NodeConfig& config) { config.found_at_each_start = true; };
  nodes.start_all();
  world.run_until([] { return false; }, 100'000);
  EXPECT_EQ(nodes.node(0).chain_view()->version, 0u);
}

TEST(SimClusterList, ANodeBesideAFoundedOneIsToldToJoinIt) {
  World world(2702);
  SimNodes nodes(world, 2, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(1), nodes.id(0)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const Answer other = found_here(world, nodes, 1);
  EXPECT_EQ(other.fault, contract::Fault::refused);
  EXPECT_EQ(other.value.refusal.reason, cluster::Reason::already_founded);
  EXPECT_EQ(other.value.refusal.names, identity::to_string(nodes.id(0)));
  EXPECT_EQ(nodes.node(1).chain_view()->version, 0u);
}

// 4.4: every other node of a new cluster joins by itself, and nobody is asked to say so.
TEST(SimClusterList, ANodeBesideAFoundedOneJoinsItAndStaysOverARestart) {
  World world(2705);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(0), nodes.id(2)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const auto shows_all = [&](size_t i) { return nodes.node(i).chain_view()->list.members.size() == 3; };
  ASSERT_TRUE(world.run_until([&] { return shows_all(0) && shows_all(1) && shows_all(2); }, steps));
  const auto founding = nodes.node(0).chain_view()->founding;
  EXPECT_EQ(nodes.node(1).chain_view()->founding, founding);
  EXPECT_EQ(nodes.node(2).chain_view()->founding, founding);
  EXPECT_EQ(nodes.node(0).chain_view()->version, 3u) << "one record for each that joined";

  nodes.restart(1);
  EXPECT_TRUE(shows_all(1));
  const Answer again = found_here(world, nodes, 1);
  EXPECT_EQ(again.value.result, FoundResult::already_founded);
  EXPECT_EQ(again.value.cause, cluster::MemberCause::joined);
}

// 4.1: what a host declares is in the record its node founds or joins by, and what it declares anew at a restart is recorded.
TEST(SimClusterList, WhatAHostDeclaresIsShownFromTheFirstRecordAndAfterAChange) {
  World world(2713);
  SimNodes nodes(world, 2, {}, 0, 0, false);
  nodes.keep_list = true;
  const auto runs = [](uint64_t capacity) {
    return cluster::SystemFields{
        .system = "macha", .holds_heads = true, .stores_objects = true, .capacity = capacity, .stored_format = 1, .capabilities = {"guards"}, .incarnation = 1};
  };
  const auto offered = std::make_shared<uint64_t>(10);
  nodes.configure = [runs, offered](size_t i, NodeConfig& config) { config.systems = {runs(i == 0 ? 5 : *offered)}; };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(1), nodes.id(0)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const auto shown = [&](size_t i) {
    const auto view = nodes.node(0).chain_view();
    const cluster::Member* const member = view->list.find(nodes.id(i));
    return member == nullptr ? std::vector<cluster::SystemFields>{} : member->systems;
  };
  EXPECT_EQ(shown(0), std::vector{runs(5)});
  const auto both = [&](size_t i) { return nodes.node(i).chain_view()->list.members.size() == 2; };
  ASSERT_TRUE(world.run_until([&] { return both(0) && both(1); }, steps));
  EXPECT_EQ(shown(1), std::vector{runs(10)});
  world.run_until([] { return false; }, 100'000);
  EXPECT_EQ(nodes.node(0).chain_view()->version, 2u) << "nothing is recorded twice";

  *offered = 20;
  nodes.restart(1);
  ASSERT_TRUE(world.run_until([&] { return shown(1) == std::vector{runs(20)}; }, steps));
  EXPECT_EQ(nodes.node(0).chain_view()->version, 3u);
}

TEST(SimClusterList, ASystemDeclaredTwiceIsRefusedBeforeTheNodeStarts) {
  World world(2714);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.configure = [](size_t, NodeConfig& config) { config.systems = {{.system = "macha"}, {.system = "macha"}}; };
  EXPECT_THROW(nodes.start_all(), std::invalid_argument);
}

// 4.5: whole nodes hear each other by the list's own questions, and one that is gone is marked, then retired.
TEST(SimClusterList, AMemberThatIsGoneIsMarkedSilentThenRetired) {
  World world(2706);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(0), nodes.id(2)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  ASSERT_TRUE(world.run_until([&] { return nodes.node(0).chain_view()->list.members.size() == 3 && nodes.node(1).chain_view()->version == 3; }, steps));
  nodes.stop(2);
  const auto seat = [&] { return nodes.node(0).chain_view()->list.find(nodes.id(2)); };
  ASSERT_TRUE(world.run_until([&] { return seat() != nullptr && seat()->silent_since; }, steps));
  EXPECT_TRUE(world.run_until([&] { return seat() == nullptr; }, steps));
  EXPECT_EQ(nodes.node(0).chain_view()->list.members.size(), 2u);
}

// 4.5: one that was cut off for longer than the notice did not choose to go, and joins again by itself.
TEST(SimClusterList, AMemberRetiredWhileItWasCutOffComesBackByItself) {
  World world(2710);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(0), nodes.id(2)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const auto all = [&](size_t i) { return nodes.node(i).chain_view()->list.members.size() == 3; };
  ASSERT_TRUE(world.run_until([&] { return all(0) && all(1) && all(2); }, steps));
  const auto seat = [&](size_t i) { return nodes.node(i).chain_view()->list.find(nodes.id(2)); };
  nodes.network().partition({{0, 1}, {2}});
  ASSERT_TRUE(world.run_until([&] { return seat(0) == nullptr; }, steps));
  ASSERT_NE(seat(2), nullptr) << "it cannot have heard of it";
  nodes.network().heal();
  ASSERT_TRUE(world.run_until([&] { return seat(0) != nullptr && seat(2) != nullptr && seat(2)->incarnation == 2; }, steps));
  EXPECT_EQ(seat(0)->incarnation, 2u);
}

// 4.8: a disk that lost the chain lost the votes given with it. The others decide the node's next incarnation.
TEST(SimClusterList, AMemberThatKeptNothingComesBackUnderItsNextIncarnation) {
  World world(2712);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.keep_list = true;
  const auto state = std::make_shared<std::filesystem::path>();
  nodes.configure = [state, starts = std::make_shared<int>(0)](size_t i, NodeConfig& config) {
    if (i == 2) *state = config.state_path;
    if (i == 2 && ++*starts == 2) std::filesystem::remove_all(config.state_path / "cluster");
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(0), nodes.id(2)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const auto all = [&](size_t i) { return nodes.node(i).chain_view()->list.members.size() == 3; };
  ASSERT_TRUE(world.run_until([&] { return all(0) && all(1) && all(2); }, steps));
  const cluster::NodeId before = nodes.node(0).chain_view()->list.find(nodes.id(2))->mark;
  EXPECT_NE(before, cluster::NodeId{}) << "each node draws a mark of its own";

  std::ifstream held(*state / "list-held");
  std::string named;
  std::getline(held, named);
  EXPECT_EQ(named, identity::hex(nodes.node(0).chain_view()->founding)) << "kept outside what is lost here";
  nodes.restart(2);
  EXPECT_FALSE(nodes.node(2).chain_view()->seated);
  ASSERT_TRUE(world.run_until([&] { return nodes.node(2).chain_view()->seated; }, steps));
  EXPECT_EQ(nodes.node(2).chain_view()->incarnation, 2u);
  const cluster::Member* const seat = nodes.node(0).chain_view()->list.find(nodes.id(2));
  ASSERT_NE(seat, nullptr);
  EXPECT_EQ(seat->incarnation, 2u);
  EXPECT_NE(seat->mark, before);
}

// 4.5: one that left was told that it may stop for good. It stays out, running or started again.
TEST(SimClusterList, AMemberThatLeftStaysOutOverARestart) {
  World world(2711);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return lists(nodes.node(0), nodes.id(1)) && lists(nodes.node(0), nodes.id(2)); }, steps));
  ASSERT_EQ(found_here(world, nodes, 0).value.result, FoundResult::founded);
  const auto shows = [&](size_t i, size_t members) { return nodes.node(i).chain_view()->list.members.size() == members; };
  ASSERT_TRUE(world.run_until([&] { return shows(0, 3) && shows(1, 3) && shows(2, 3); }, steps));
  nodes.node(2).leaving().leave(10000ms, world.io.get_executor(), [](const auto& marked) { EXPECT_TRUE(marked.ok()) << marked.message; });
  ASSERT_TRUE(world.run_until([&] { return shows(0, 2) && shows(2, 2); }, steps));
  world.run_until([] { return false; }, 100'000);
  EXPECT_TRUE(shows(0, 2));
  nodes.restart(2);
  world.run_until([] { return false; }, 100'000);
  EXPECT_TRUE(shows(0, 2));
  EXPECT_TRUE(shows(2, 2));
}

// 4.4: a node with stores from an older version is founded over, by another act that says so.
TEST(SimClusterList, ANodeOfAnEarlierVersionIsNotFoundedByThisAct) {
  World world(2703);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.drawn_by_an_earlier_build = true;
  nodes.start_all();
  const Answer answer = found_here(world, nodes, 0);
  EXPECT_EQ(answer.fault, contract::Fault::refused);
  EXPECT_EQ(answer.value.refusal.reason, cluster::Reason::holds_stores);
  EXPECT_EQ(answer.value.refusal.names, "a node id of an earlier version");
  EXPECT_EQ(nodes.node(0).chain_view()->version, 0u);
}

TEST(SimClusterList, ANodeFoundedTheOldWayNamesWhatItHolds) {
  World world(2704);
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.keep_list = true;
  nodes.start_all();
  const auto old = std::make_shared<std::optional<agree::Founded>>();
  nodes.node(0).context().founding().found({}, 10000ms, world.io.get_executor(), [old](agree::Founded founded) { *old = std::move(founded); });
  ASSERT_TRUE(world.run_until([&] { return old->has_value(); }, steps));
  ASSERT_TRUE((*old)->founded) << (*old)->why;
  const Answer answer = found_here(world, nodes, 0);
  EXPECT_EQ(answer.value.refusal.reason, cluster::Reason::holds_stores);
  EXPECT_NE(answer.value.refusal.names.find("the agreement founded as " + identity::to_string((*old)->record->id)), std::string::npos)
      << answer.value.refusal.names;
  EXPECT_EQ(nodes.node(0).chain_view()->version, 0u);
}

}  // namespace
}  // namespace dannan::test::sim
