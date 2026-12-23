//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The clock rules on whole nodes (TODO/2026-11-20-stack-plan.md, item 6): each node measures its
// offset to every peer from clock probes on the heartbeat; a node whose clock is past the bound
// against more than half of the agreed roster stops issuing stamps until it is back. One, two and
// three nodes by the same rule, with no special case by size.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <future>
#include <thread>
#include <vector>

#include "dannan/contract/hlc.h"
#include "dannan/contract/time_wait.h"
#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;

bool joined(SimNodes& nodes) {
  for (size_t i = 0; i < nodes.size(); ++i)
    if (nodes.node(i).context().nodes().active().size() != nodes.size() || nodes.node(i).context().nodes().members().size() != nodes.size()) return false;
  return true;
}

// Whether node `i` has measured every peer.
bool measured(SimNodes& nodes, size_t i) {
  for (size_t j = 0; j < nodes.size(); ++j)
    if (j != i && !nodes.node(i).context().nodes().clock_offset(nodes.id(j))) return false;
  return true;
}

bool all_measured(SimNodes& nodes) {
  for (size_t i = 0; i < nodes.size(); ++i)
    if (!measured(nodes, i)) return false;
  return true;
}

bool in_bounds(SimNodes& nodes, size_t i) { return nodes.node(i).context().nodes().clock_in_bounds(); }

TEST(SimClock, EachNodeMeasuresEveryPeersOffset) {
  World world(11);
  SimNodes nodes(world, 3, {}, 300);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  // The skew drawn is within 300 ms each way, so any two clocks are within 600 ms; a probe on the
  // world's network reads them within its round trip.
  for (size_t i = 0; i < 3; ++i) {
    for (size_t j = 0; j < 3; ++j) {
      if (i != j) {
        EXPECT_LE(std::llabs(nodes.node(i).context().nodes().clock_offset(nodes.id(j))->count()), 700) << i << " to " << j;
      }
    }
  }
  for (size_t i = 0; i < 3; ++i) EXPECT_TRUE(in_bounds(nodes, i));
}

TEST(SimClock, ANodeFarAheadOfTheMajorityStopsIssuingStampsAndComesBack) {
  World world(12);
  SimNodes nodes(world, 3);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  nodes.step_clock(2, 60'000);
  ASSERT_TRUE(world.run_until([&] { return !in_bounds(nodes, 2); }, 2'000'000));
  EXPECT_THROW((void)nodes.node(2).context().hlc().now(), contract::ClockOutOfBounds);
  // Each of the others is off only node 2, one of three: within bounds.
  EXPECT_TRUE(in_bounds(nodes, 0));
  EXPECT_TRUE(in_bounds(nodes, 1));
  EXPECT_NO_THROW((void)nodes.node(0).context().hlc().now());
  // Node 2 judged itself from its own probes; node 0 sees the step at its own next probe of node
  // 2, which may come later (hosted TSan read the offset from before the step: 2 ms).
  ASSERT_TRUE(world.run_until([&] { return nodes.node(0).context().nodes().clock_offset(nodes.id(2))->count() >= 59'000; }, 2'000'000));
  EXPECT_TRUE(in_bounds(nodes, 0));
  // The others catch up: node 2 is back within bounds and issues again.
  nodes.step_clock(0, 60'000);
  nodes.step_clock(1, 60'000);
  ASSERT_TRUE(world.run_until([&] { return in_bounds(nodes, 2); }, 2'000'000));
  EXPECT_NO_THROW((void)nodes.node(2).context().hlc().now());
}

// A hook that issues a certificate for a node needs that node's time, and its configuration holds no clock.
TEST(SimClock, ConfigureReadsTheClockOfTheNodeItConfigures) {
  World world(19);
  SimNodes nodes(world, 2, {}, 0, 0, false);
  nodes.step_wall(1, 60'000);
  std::vector<uint64_t> wall;
  std::vector<contract::TimePoint> steady;
  nodes.configure = [&](size_t i, NodeConfig&) {
    wall.push_back(nodes.clock(i).unix_ms());
    steady.push_back(nodes.clock(i).now());
  };
  nodes.start_all();
  ASSERT_EQ(wall.size(), 2u);
  EXPECT_EQ(wall[1], wall[0] + 60'000);
  EXPECT_EQ(steady[1], steady[0]);
}

// What node `i`'s check on its clock says, with its reason.
status::CheckState clock_check(SimNodes& nodes, size_t i) {
  for (const auto& check : nodes.node(i).context().readiness().checks())
    if (check.name == "dannan.clock") return check;
  return {};
}

// A wall set a minute fast, stamped from, and put right before any probe saw it (Mimir's reading,
// 2026-12-10; the maintainer's ruling, 2026-12-11). Its peers would refuse every stamp it made until
// the minute had passed, so it makes none: now() throws, a restart does not cure it, and its health
// says why. Its clock is right, so it is in bounds, knows the true time and judges others' stamps.
// Then real time catches up, and its stamps go on past the fast one.
TEST(SimClock, ANodeOnceFarFastIssuesNoStampUntilRealTimeCatchesUp) {
  World world(18);
  SimNodes nodes(world, 3);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  const auto began = world.now_ms();
  nodes.step_wall(2, 60'000);
  const auto fast = nodes.node(2).context().hlc().now();
  nodes.step_wall(2, -60'000);
  EXPECT_EQ(nodes.node(0).context().hlc().admit(fast, "node 2").verdict, contract::AdmitVerdict::ahead);
  EXPECT_THROW((void)nodes.node(2).context().hlc().now(), contract::ClockOutOfBounds);
  const auto says_so = [&] { return clock_check(nodes, 2).health == status::Health::degraded; };
  ASSERT_TRUE(world.run_until(says_so, 2'000'000));
  EXPECT_LT(world.now_ms(), began + 10'000);
  EXPECT_NE(clock_check(nodes, 2).reason.find("ahead"), std::string::npos) << clock_check(nodes, 2).reason;
  EXPECT_TRUE(in_bounds(nodes, 2));
  EXPECT_TRUE(nodes.node(2).context().time().true_time());
  for (size_t i = 0; i < 2; ++i) {
    const auto stamp = nodes.node(i).context().hlc().now();
    EXPECT_TRUE(nodes.node(2).context().hlc().admit(stamp, "a peer").admitted()) << i;
    EXPECT_EQ(clock_check(nodes, i).health, status::Health::ready) << i;
  }

  nodes.restart(2);
  EXPECT_THROW((void)nodes.node(2).context().hlc().now(), contract::ClockOutOfBounds);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && says_so(); }, 20'000'000));
  EXPECT_LT(world.now_ms(), began + 50'000);
  ASSERT_TRUE(world.run_until([&] { return clock_check(nodes, 2).health == status::Health::ready; }, 20'000'000));
  // The restart began past the ceiling, the fast stamp and its reserve; the bound is 5 s.
  EXPECT_GE(world.now_ms(), began + 55'000);
  EXPECT_LT(world.now_ms(), began + 60'000);
  const auto after = nodes.node(2).context().hlc().now();
  EXPECT_GT(after, fast);
  EXPECT_TRUE(nodes.node(0).context().hlc().admit(after, "node 2").admitted());
}

TEST(SimClock, TwoNodesFarApartAreBothWithinByTheSameRule) {
  World world(13);
  SimNodes nodes(world, 2);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  nodes.step_clock(1, 60'000);
  ASSERT_TRUE(world.run_until([&] { return nodes.node(0).context().nodes().clock_offset(nodes.id(1))->count() > 59'000; }, 2'000'000));
  // A pair cannot reach a majority against either one: neither knows which clock is wrong.
  world.run_until([] { return false; }, 20'000);
  EXPECT_TRUE(in_bounds(nodes, 0));
  EXPECT_TRUE(in_bounds(nodes, 1));
}

// The partition design (2026-12-08), step 8: the clock is judged against the members not departed.
// Node 2 is far off the other two and stops issuing; once both are departed (crashed, then stood down
// by an operator) their last offsets are no evidence, and node 2, alone among departed members,
// issues again.
TEST(SimClock, ANodeAloneAmongDepartedMembersIssues) {
  World world(15);
  SimNodes nodes(world, 3);
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  nodes.step_clock(2, 60'000);
  ASSERT_TRUE(world.run_until([&] { return !in_bounds(nodes, 2); }, 2'000'000));
  nodes.stop(0);
  nodes.stop(1);
  auto& view = nodes.node(2).context().nodes();
  ASSERT_TRUE(world.run_until([&] { return view.partition().reachable == 1; }, 2'000'000));
  EXPECT_FALSE(in_bounds(nodes, 2)) << "silent members still count, with their last offsets";
  ASSERT_EQ(view.stand_down(nodes.id(0)).outcome, membership::StandDown::Outcome::stood_down);
  ASSERT_EQ(view.stand_down(nodes.id(1)).outcome, membership::StandDown::Outcome::stood_down);
  ASSERT_TRUE(world.run_until([&] { return in_bounds(nodes, 2); }, 20'000'000));
  EXPECT_NO_THROW((void)nodes.node(2).context().hlc().now());
}

// A clock offset has an age (Lugh, 2026-12-11). Node 2's wall is a minute fast, so it is out of bounds; the other two
// fall silent, not departed, and node 2's wall is put right. Their last offsets were measured against the wrong wall,
// so they are no evidence once older than NodeConfig::clock_sample_lifetime: node 2 is back, and writes alone.
// Meanwhile a host reads how old the evidence is.
TEST(SimClock, AMendedClockIsBackOnceSilentMembersOffsetsHaveExpired) {
  World world(16);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  // Longer than the members take to fall silent here, so their offsets are still fresh when the wall is put right.
  constexpr int64_t lifetime = 300'000;
  nodes.configure = [=](size_t, NodeConfig& config) { config.clock_sample_lifetime = std::chrono::milliseconds(lifetime); };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return joined(nodes) && all_measured(nodes); }, 2'000'000));
  nodes.step_wall(2, 60'000);
  ASSERT_TRUE(world.run_until([&] { return !in_bounds(nodes, 2); }, 2'000'000));
  nodes.stop(0);
  nodes.stop(1);
  auto& view = nodes.node(2).context().nodes();
  ASSERT_TRUE(world.run_until([&] { return view.partition().reachable == 1; }, 2'000'000));
  nodes.step_wall(2, -60'000);
  const auto mended = world.now_ms();
  const auto before = view.clock_sample(nodes.id(0));
  ASSERT_TRUE(before) << "expired before the wall was put right";
  world.run_until([] { return false; }, 5'000);
  EXPECT_FALSE(in_bounds(nodes, 2)) << "a silent member still counts while its offset is fresh";
  const auto after = view.clock_sample(nodes.id(0));
  ASSERT_TRUE(after);
  // Whole milliseconds each, so within one.
  EXPECT_NEAR(static_cast<double>(after->age.count()), static_cast<double>(before->age.count() + (world.now_ms() - mended)), 1.0);
  ASSERT_TRUE(world.run_until([&] { return in_bounds(nodes, 2); }, 2'000'000));
  EXPECT_LE(world.now_ms(), mended + lifetime);
  EXPECT_FALSE(view.clock_sample(nodes.id(0)));
  EXPECT_FALSE(view.clock_offset(nodes.id(1)));
}

// The port says every TimeSource is thread-safe, and a component ends its waits on threads of its own
// (Lir, 2026-12-10: Dagda's, while the world stepped; a crash). An unwatch begun while another wait
// is being added waits for it, rather than change the map under it.
TEST(SimClock, AnUnwatchOnAnotherThreadWaitsForTheWaitBeingAdded) {
  struct Hooked final : WorldClock {
    using WorldClock::WorldClock;
    contract::TimePoint now() const noexcept override { return contract::TimePoint(std::chrono::milliseconds(world().now_ms())); }
    uint64_t world_ms(uint64_t remaining) const noexcept override {
      if (adding) adding();
      return remaining;
    }
    std::function<void()> adding;
  };
  World world(16);
  Hooked time(world);
  const auto first = time.wake_at(time.now() + 10ms, [] {});
  std::thread other;
  std::promise<void> begun;
  std::promise<void> ended;
  auto after = ended.get_future();
  bool changed_under_it = false;
  time.adding = [&] {
    other = std::thread([&] {
      begun.set_value();
      time.unwatch(first);
      ended.set_value();
    });
    begun.get_future().wait();
    // Real time, as the other thread is real: with no lock it ends at once.
    changed_under_it = after.wait_for(300ms) == std::future_status::ready;
  };
  const auto second = time.wake_at(time.now() + 20ms, [] {});
  time.adding = {};
  other.join();
  EXPECT_FALSE(changed_under_it);
  time.unwatch(second);
  EXPECT_FALSE(world.step()) << "an event was left behind";
}

// Waits started and cancelled on threads of their own while the world steps and the clock is set on.
// The race is TSan's to see; here, that each one either ran or was cancelled, and nothing is left.
TEST(SimClock, WaitsMayBeStartedAndCancelledOnOtherThreadsWhileTheWorldSteps) {
  World world(17);
  NodeClock time(world, 0, 200);
  std::atomic<int> running{4};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&world, &time, &running, t] {
      for (int i = 0; i < 2000; ++i) {
        const auto wait = contract::TimeWait::start(world.io.get_executor(), time, time.now() + std::chrono::milliseconds(1 + (i * 7 + t) % 50), [] {});
        if (i % 3) wait->cancel();
      }
      --running;
    });
  while (running.load() > 0) {
    (void)world.step();
    time.step(1);
  }
  for (auto& thread : threads) thread.join();
  world.run_until([] { return false; }, 1'000'000);
  EXPECT_FALSE(world.step()) << "an event was left behind";
}

TEST(SimClock, OneNodeIsWithinBoundsAlone) {
  World world(14);
  SimNodes nodes(world, 1);
  world.run_until([] { return false; }, 20'000);
  EXPECT_TRUE(in_bounds(nodes, 0));
  EXPECT_NO_THROW((void)nodes.node(0).context().hlc().now());
}

}  // namespace
}  // namespace dannan::test::sim
