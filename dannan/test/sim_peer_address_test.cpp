//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The external address learned from the peers, on whole nodes (0.16.0, design section 4): a node
// asks its direct public peers what address its dials come from, and runs the lookup, a classical
// relaxation that WARNs at each call, only when no peer can say. The world's network carries no
// sockets, so each node's sighting port answers what a peer would have seen.

#include <gtest/gtest.h>

#include <atomic>
#include <map>
#include <memory>
#include <string>

#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;

// Counts the lookups each node makes.
struct Lookups {
  std::shared_ptr<std::atomic<int>> calls = std::make_shared<std::atomic<int>>(0);
  reach::ExternalIpLookup lookup() const {
    return [calls = calls](std::chrono::milliseconds, reach::AddressFamily) {
      ++*calls;
      return std::string("192.0.2.200");
    };
  }
};

void run_for(World& world, uint64_t ms) {
  const auto until = world.now_ms() + ms;
  world.run_until([&] { return world.now_ms() >= until; }, 2'000'000);
}

std::optional<reach::PublicConnectivityStatus> status_of(SimNodes& nodes, size_t i) { return nodes.node(i).connectivity(); }

void ask_peers(NodeConfig& config, const Lookups& lookups) {
  config.connectivity.external_ip.enabled = true;
  config.connectivity.external_ip.family = reach::AddressFamily::v4;
  config.external_ip = lookups.lookup();
}

// Two public nodes see each other: neither ever calls the lookup.
TEST(SimPeerAddress, TwoPublicNodesNeverCallTheLookup) {
  World world(41);
  const Lookups lookups;
  SimNodes nodes(world, 2, {}, 0, 0, false);
  nodes.configure = [&](size_t i, NodeConfig& config) {
    ask_peers(config, lookups);
    config.peer_sighting = [i](const membership::NodeRecord&, std::chrono::milliseconds) { return "198.51.100." + std::to_string(10 + i); };
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < 2; ++i)
          if (status_of(nodes, i)->external_ip.source != "peers") return false;
        return true;
      },
      2'000'000));
  EXPECT_EQ(status_of(nodes, 0)->external_ip.address, "198.51.100.10");
  EXPECT_EQ(status_of(nodes, 1)->external_ip.address, "198.51.100.11");
  EXPECT_EQ(status_of(nodes, 1)->advertised_source, "peers");
  // Long past the wait a lone node keeps: still none.
  run_for(world, 60'000);
  EXPECT_EQ(lookups.calls->load(), 0);
  EXPECT_EQ(status_of(nodes, 0)->external_ip.lookups, 0u);
  EXPECT_EQ(status_of(nodes, 1)->external_ip.lookups, 0u);
}

// A lone node waits for peers that might be joining, then calls the lookup once: the one WARN the
// relaxation writes per lookup (LookupTls, reach_external_ip tests). It does not call it again.
TEST(SimPeerAddress, ALoneNodeCallsTheLookupOnceAfterTheWait) {
  World world(42);
  const Lookups lookups;
  SimNodes nodes(world, 1, {}, 0, 0, false);
  nodes.configure = [&](size_t, NodeConfig& config) { ask_peers(config, lookups); };
  nodes.start_all();
  EXPECT_EQ(status_of(nodes, 0)->external_ip.error_code, "peers_pending");
  EXPECT_EQ(lookups.calls->load(), 0);
  ASSERT_TRUE(world.run_until([&] { return lookups.calls->load() > 0; }, 2'000'000));
  EXPECT_EQ(status_of(nodes, 0)->external_ip.source, "lookup");
  EXPECT_EQ(status_of(nodes, 0)->external_ip.address, "192.0.2.200");
  run_for(world, 60'000);
  EXPECT_EQ(lookups.calls->load(), 1);
  EXPECT_EQ(status_of(nodes, 0)->external_ip.lookups, 1u);
}

// Two capable peers that saw different addresses: no address, no lookup, and the status says so.
TEST(SimPeerAddress, TwoPeersThatDisagreeYieldNone) {
  World world(43);
  const Lookups lookups;
  SimNodes nodes(world, 3, {}, 0, 0, false);
  nodes.configure = [&](size_t i, NodeConfig& config) {
    ask_peers(config, lookups);
    config.peer_sighting = [&nodes, i](const membership::NodeRecord& peer, std::chrono::milliseconds) {
      if (i != 0) return std::string("198.51.100.20");
      return std::string(peer.id == nodes.id(1) ? "198.51.100.1" : "198.51.100.2");
    };
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return status_of(nodes, 0)->external_ip.peers_answered == 2; }, 2'000'000));
  const auto status = *status_of(nodes, 0);
  EXPECT_EQ(status.external_ip.error_code, "peers_disagree");
  EXPECT_EQ(status.external_ip.address, "");
  EXPECT_EQ(status.advertised_source, "configured");
  EXPECT_EQ(nodes.log->count(status::LogLevel::warn, "no address held by a majority of the peers that answered: 198.51.100.1 (1), 198.51.100.2 (1)"), 1u);
  EXPECT_EQ(lookups.calls->load(), 0);
}

}  // namespace
}  // namespace dannan::test::sim
