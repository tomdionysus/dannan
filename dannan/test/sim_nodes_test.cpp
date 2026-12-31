//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Whole nodes in the world (the harness's step 3 part 4, piece 2b): real dannan::Node
// membership on the world's transport, time and schedule. Nodes join and gossip until every
// one knows every other; a seed replays exactly; a clean split is seen from both sides and
// healed (Mimir's ask); a node restarted keeps its identity, or with its state wiped comes
// back as a new one that the others learn.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/post.hpp>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/registers.h"
#include "dannan/agree/wire.h"
#include "dannan/contract/time_wait.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/history.h"
#include "dannan/test/fixtures/sim/linearizable.h"
#include "dannan/test/fixtures/sim/models.h"
#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;

bool knows(Node& node, const identity::NodeId& id) {
  const auto roster = node.context().nodes().active();
  return std::any_of(roster.begin(), roster.end(), [&](const membership::NodeRecord& record) { return record.id == id; });
}

bool everyone_knows_everyone(SimNodes& nodes) {
  for (size_t i = 0; i < nodes.size(); ++i)
    for (size_t j = 0; j < nodes.size(); ++j)
      if (!nodes.up(i) || !nodes.up(j) || !knows(nodes.node(i), nodes.id(j))) return false;
  return true;
}

// The world's clocks and the waits on them (Lir, 2026-12-10). A wait ends at its simulated point,
// not once that much real time has passed: an event far past the point is there in each test, for
// the world to step to if nothing woke it sooner.
TEST(SimClock, AWaitOnTheWorldsTimeEndsAtItsPoint) {
  World world(1);
  Time time(world);
  const auto began = world.now_ms();
  uint64_t fired = 0;
  const auto wait = contract::TimeWait::start(world.io.get_executor(), time, time.now() + 5s, [&] { fired = world.now_ms(); });
  world.after(60'000, [] {});
  ASSERT_TRUE(world.run_until([&] { return fired != 0; }, 100));
  EXPECT_EQ(fired, began + 5'000);
  EXPECT_TRUE(wait->over());
}

// A node's clock runs fast or slow by its drift: the wait ends in the first of the world's
// milliseconds at which that clock has reached the point.
TEST(SimClock, AWaitOnADriftingClockEndsWhenThatClockReachesIt) {
  for (const int64_t drift : {-200'000, -5'000, 0, 5'000, 200'000}) {
    SCOPED_TRACE("drift " + std::to_string(drift));
    World world(1);
    NodeClock clock(world, 137, drift);
    const auto at = clock.now() + 10s;
    std::optional<contract::TimePoint> fired;
    // The clock as each step begins: at the last one before the wait ended it was short of the point.
    contract::TimePoint before = clock.now();
    (void)contract::TimeWait::start(world.io.get_executor(), clock, at, [&] { fired = clock.now(); });
    for (uint64_t ms = 1; ms <= 20'000; ++ms)
      world.after(ms, [&] {
        if (!fired && clock.now() < at) before = clock.now();
      });
    ASSERT_TRUE(world.run_until([&] { return fired.has_value(); }, 100'000));
    EXPECT_GE(*fired, at);
    EXPECT_LT(before, at);
    EXPECT_LE(*fired - before, 2ms) << "a millisecond of the world's is at most two of this clock's";
  }
}

// A clock stepped on by an operator brings every wait on it nearer by as much.
TEST(SimClock, AClockSteppedOnBringsItsWaitsNearer) {
  World world(1);
  NodeClock clock(world, 0, 0);
  const auto began = world.now_ms();
  std::vector<std::pair<int, uint64_t>> fired;
  const auto wait_on = [&](int name, std::chrono::seconds in) {
    return contract::TimeWait::start(world.io.get_executor(), clock, clock.now() + in, [&, name] { fired.emplace_back(name, world.now_ms() - began); });
  };
  (void)wait_on(1, 5s);
  (void)wait_on(2, 60s);
  world.after(1'000, [&] { clock.step(10'000); });
  world.after(100'000, [] {});
  ASSERT_TRUE(world.run_until([&] { return fired.size() == 2; }, 100));
  EXPECT_EQ(fired, (std::vector<std::pair<int, uint64_t>>{{1, 1'000}, {2, 50'000}}));
}

// What is cancelled leaves nothing in the world, which then has nothing left to step to; one wait's
// end may cancel another due at the same moment.
TEST(SimClock, ACancelledWaitLeavesNothingInTheWorld) {
  World world(1);
  NodeClock clock(world, 0, 0);
  const auto began = world.now_ms();
  int fired = 0;
  const auto cancelled = contract::TimeWait::start(world.io.get_executor(), clock, clock.now() + 5s, [&] { ++fired; });
  cancelled->cancel();
  EXPECT_FALSE(world.run_until([] { return false; }, 100));
  EXPECT_EQ(world.now_ms(), began);
  EXPECT_EQ(fired, 0);
  std::shared_ptr<contract::TimeWait> second;
  const auto first = contract::TimeWait::start(world.io.get_executor(), clock, clock.now() + 1s, [&] {
    ++fired;
    second->cancel();
  });
  second = contract::TimeWait::start(world.io.get_executor(), clock, clock.now() + 2s, [&] { ++fired; });
  EXPECT_FALSE(world.run_until([] { return false; }, 100));
  EXPECT_EQ(world.now_ms(), began + 1'000);
  EXPECT_EQ(fired, 1);
}

// A world that ends with waits still on a clock it keeps frees them, in whatever order they go: one
// held by its clock alone, one by an event, one by a handler not yet run.
TEST(SimClock, AWorldEndsWithWaitsOutstanding) {
  const auto held = std::make_shared<int>(0);
  {
    World world(1);
    const auto clock = std::make_shared<NodeClock>(world, 0, 0);
    world.keep(clock);
    const auto wait = [&] { return contract::TimeWait::start(world.io.get_executor(), *clock, clock->now() + 5s, [held] { ++*held; }); };
    (void)wait();
    world.after(10'000, [wait = wait()] { wait->cancel(); });
    boost::asio::post(world.io, [wait = wait()] { wait->cancel(); });
  }
  EXPECT_EQ(held.use_count(), 1);
  EXPECT_EQ(*held, 0);
  // A clock that goes before its world leaves events that do nothing.
  World world(1);
  {
    Time time(world);
    (void)contract::TimeWait::start(world.io.get_executor(), time, time.now() + 5s, [held] { ++*held; });
  }
  EXPECT_EQ(held.use_count(), 1);
  EXPECT_FALSE(world.run_until([] { return false; }, 100));
  EXPECT_EQ(*held, 0);
}

TEST(SimNodes, FiveNodesJoinAndEveryOneKnowsEveryOther) {
  World world(1);
  NetworkFaults faults;
  faults.drop_one_in = 20;
  faults.max_delay_ms = 20;
  SimNodes nodes(world, 5, faults);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
}

// The owner's duty NodeConfig::schedule names (the stop order's row 4): a node's completions queued on the world's io when
// it stops run while it still exists, so none runs on a freed node. SimNodes::stop is that owner.
TEST(SimNodes, AStopRunsWhatIsQueuedOnTheIoWhileTheNodeStillExists) {
  World world(1);
  SimNodes nodes(world, 1);
  std::optional<bool> up_when_run;
  boost::asio::post(world.io, [&] { up_when_run = nodes.up(0); });
  nodes.stop(0);
  ASSERT_TRUE(up_when_run.has_value()) << "the stop left a handler queued on the io past the node's destruction";
  EXPECT_TRUE(*up_when_run) << "a handler queued before the stop ran after the node was destroyed";
}

// The partition design (2026-12-08), step 6: with NodeConfig::silent_vote_timeout set, a member
// unheard for longer than it, counted from when it was last heard, loses its vote in this node's
// reading until it is seen again; it stays in the roster. Off by default: silent is silent.
struct SilentPair {
  World world{11};
  SimNodes nodes;
  explicit SilentPair(std::optional<std::chrono::milliseconds> timeout) : nodes(world, 3, {}, 0, 0, false) {
    nodes.configure = [timeout](size_t, NodeConfig& c) { c.silent_vote_timeout = timeout; };
    nodes.start_all();
    EXPECT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes) && reading().voting == 3; }, 2'000'000));
  }
  membership::Partition reading() { return nodes.node(0).context().nodes().partition(); }
  void run_for(uint64_t ms) {
    const auto until = world.now_ms() + ms;
    world.run_until([&] { return world.now_ms() >= until; }, 20'000'000);
  }
};

TEST(SimNodes, AMemberSilentPastTheTimeoutLosesItsVoteUntilSeen) {
  // Step 8: a watcher hears each change of reading, of the voters, and of who is silent or departed.
  std::vector<membership::Partition> heard;
  SilentPair pair(10s);
  const auto watching =
      pair.nodes.node(0).context().nodes().watch_partition(pair.world.io.get_executor(), [&](membership::Partition side) { heard.push_back(std::move(side)); });
  const auto was_heard = [&](auto&& match) { return std::any_of(heard.begin(), heard.end(), match); };
  pair.nodes.stop(1);
  pair.nodes.stop(2);
  pair.run_for(9'000);
  EXPECT_TRUE(was_heard([](const auto& side) { return side.reading == membership::Reading::minority && side.unreachable.size() == 2; }));
  auto silent = pair.reading();
  EXPECT_EQ(silent.reading, membership::Reading::minority) << "within the timeout, one of three";
  EXPECT_EQ(silent.unreachable.size(), 2u);
  pair.run_for(1'500);
  auto gone = pair.reading();
  EXPECT_EQ(gone.reading, membership::Reading::whole) << "past it, the two are departed";
  EXPECT_EQ(gone.voting, 1u);
  EXPECT_EQ(gone.departed, (std::vector<identity::NodeId>{std::min(pair.nodes.id(1), pair.nodes.id(2)), std::max(pair.nodes.id(1), pair.nodes.id(2))}));
  EXPECT_EQ(gone.members, 3u) << "still members";
  EXPECT_TRUE(was_heard([](const auto& side) { return side.reading == membership::Reading::whole && side.departed.size() == 2 && side.voting == 1; }));
  pair.nodes.start(1);
  ASSERT_TRUE(pair.world.run_until([&] { return pair.reading().voting == 2; }, 2'000'000)) << "seen again, it votes";
  EXPECT_EQ(pair.reading().reading, membership::Reading::whole);
  EXPECT_EQ(pair.reading().departed, (std::vector<identity::NodeId>{pair.nodes.id(2)}));
  pair.run_for(100);  // the watcher's notice is posted after the reading changes
  EXPECT_TRUE(was_heard([](const auto& side) { return side.voting == 2 && side.departed.size() == 1; }));
  pair.nodes.node(0).context().nodes().unwatch_partition(watching);
}

TEST(SimNodes, TheSilenceTimeoutHoldsAcrossARestart) {
  SilentPair pair(10s);
  pair.nodes.stop(2);
  pair.run_for(11'000);
  ASSERT_EQ(pair.reading().voting, 2u);
  pair.nodes.restart(0);
  ASSERT_TRUE(pair.world.run_until([&] { return knows(pair.nodes.node(0), pair.nodes.id(1)); }, 2'000'000));
  EXPECT_EQ(pair.reading().departed, (std::vector<identity::NodeId>{pair.nodes.id(2)})) << "last heard is kept with the roster";
  EXPECT_EQ(pair.reading().reading, membership::Reading::whole);
}

TEST(SimNodes, WithNoSilenceTimeoutASilentMemberKeepsItsVote) {
  SilentPair pair(std::nullopt);
  pair.nodes.stop(1);
  pair.nodes.stop(2);
  pair.run_for(3'000);
  EXPECT_EQ(pair.reading().reading, membership::Reading::minority) << "heard within dead_after and a health step, not after the exchanges' budget";
  EXPECT_EQ(pair.reading().unreachable.size(), 2u);
  pair.run_for(60'000);
  EXPECT_EQ(pair.reading().reading, membership::Reading::minority);
  EXPECT_EQ(pair.reading().voting, 3u);
}

// An ordered channel across the world (0.11.1, Lir's MQTT 5.0 ordered QoS 0): what arrives from
// one origin is strictly in order whatever the network does, at most once. On links that keep
// their order, as one session does (NetworkFaults::in_order), all of it arrives; on links where
// messages overtake each other, a late one is dropped rather than delivered out of order.
std::vector<uint64_t> ordered_across(bool in_order) {
  World world(7);
  NetworkFaults faults;
  faults.max_delay_ms = 20;
  faults.in_order = in_order;
  std::vector<uint64_t> got;
  SimNodes nodes(world, 2, faults);
  EXPECT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  for (size_t i = 0; i < 2; ++i) nodes.node(i).context().channels().open("q0", net::Delivery::ordered, 0);
  nodes.node(1).context().channels().subscribe("q0", "", world.io.get_executor(), [&](net::ChannelMessage m) { got.push_back(m.payload.at(0)); });
  const auto listening = [&] {
    for (const auto& record : nodes.node(0).context().nodes().active())
      if (record.id == nodes.id(1) && record.advert(net::interest_advert("q0"))) return true;
    return false;
  };
  EXPECT_TRUE(world.run_until(listening, 2'000'000));
  for (uint8_t i = 1; i <= 20; ++i) nodes.node(0).context().channels().publish("q0", "t", net::Bytes{i});
  world.run_until([] { return false; }, 2'000);
  return got;
}

// Lir's acknowledgement (2026-12-10): a subscription's interest pushed to every peer, one of them
// not answering, is told at that peer's own bound, in the world's time, naming it slow.
TEST(SimNodes, APushIsToldAtASilentPeersBoundInTheWorldsTime) {
  World world(9);
  std::optional<membership::Pushed> pushed;
  uint64_t told = 0;
  SimNodes nodes(world, 5);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  nodes.node(0).context().channels().open("subs", net::Delivery::notify);
  nodes.network().block(0, 4);
  const auto began = world.now_ms();
  (void)nodes.node(0).context().channels().subscribe(
      "subs", "", world.io.get_executor(), [](net::ChannelMessage) {}, 5s, net::PeerBound{500ms, 0}, world.io.get_executor(),
      [&, began](membership::Pushed reached) {
        pushed = std::move(reached);
        told = world.now_ms() - began;
      });
  ASSERT_TRUE(world.run_until([&] { return pushed.has_value() || world.now_ms() > began + 20'000; }, 2'000'000));
  ASSERT_TRUE(pushed) << "never told";
  EXPECT_EQ(pushed->held.size(), 3u);
  EXPECT_EQ(pushed->slow, (std::vector<identity::NodeId>{nodes.id(4)}));
  EXPECT_TRUE(pushed->missed.empty());
  EXPECT_EQ(told, 500u);
}

TEST(SimNodes, AnOrderedChannelDeliversInOrderAtMostOnce) {
  const auto overtaking = ordered_across(false);
  EXPECT_FALSE(overtaking.empty());
  EXPECT_TRUE(std::is_sorted(overtaking.begin(), overtaking.end()));
  EXPECT_EQ(std::adjacent_find(overtaking.begin(), overtaking.end()), overtaking.end()) << "a message delivered twice";
  std::vector<uint64_t> all;
  for (uint64_t i = 1; i <= 20; ++i) all.push_back(i);
  EXPECT_EQ(ordered_across(true), all);
}

// A hosted system's message types, registered in prepare before each node starts, as on a real
// node (0.12.0; Mimir's ask): a call of one is answered, where after start the routes are frozen.
TEST(SimNodes, AHostedTypeRegisteredInPrepareIsServed) {
  World world(3);
  std::optional<net::CallOutcome> answer;
  SimNodes nodes(world, 2, {}, 0, 0, false);
  constexpr net::MessageType notice = net::message_type("test/notice");
  nodes.prepare = [&](size_t, Node& node) {
    node.context().routes().add({"test/notice", net::Lanes::control, net::Frames::any, false},
                                [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                                  return net::Handled::processed({net::message::ok, request.payload, {}});
                                });
  };
  bool frozen = false;
  nodes.host = [&](size_t, Node& node, bool) {
    try {
      node.context().routes().add({"test/late", net::Lanes::control, net::Frames::any, false});
    } catch (const std::logic_error&) {
      frozen = true;
    }
  };
  nodes.start_all();
  EXPECT_TRUE(frozen);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  membership::NodeRecord peer;
  for (const auto& record : nodes.node(1).context().nodes().active())
    if (record.id == nodes.id(0)) peer = record;
  (void)nodes.node(1).context().routes().call(peer, notice, net::Bytes{7}, sched::FrameType::control, 5s, world.io.get_executor(),
                                              [&](net::CallOutcome outcome) { answer = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return answer.has_value(); }, 2'000'000));
  ASSERT_TRUE(answer->reply) << answer->failure;
  EXPECT_EQ(answer->reply->payload, net::Bytes{7});
}

// A handler bound on a simulated node is told when its request arrived, on that node's own clock, as on a real one (0.16.0).
TEST(SimNodes, AHostedHandlerIsToldWhenItsRequestArrivedOnItsOwnNodesClock) {
  World world(3);
  std::optional<net::CallOutcome> outcome;
  std::optional<contract::TimePoint> arrived, own, callers;
  SimNodes nodes(world, 2, {}, 2'000, 0, false);
  constexpr net::MessageType notice = net::message_type("test/notice");
  nodes.prepare = [&](size_t, Node& node) {
    node.context().routes().add({"test/notice", net::Lanes::control, net::Frames::any, false});
    node.context().routes().bind_deferred(notice, [&](const membership::NodeRecord&, sched::FrameType, const net::Message&, net::Answer& answer) {
      arrived = answer.arrived();
      own = nodes.clock(0).now();
      callers = nodes.clock(1).now();
      return net::Handled::processed({net::message::ok, {}, {}});
    });
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  membership::NodeRecord peer;
  for (const auto& record : nodes.node(1).context().nodes().active())
    if (record.id == nodes.id(0)) peer = record;
  (void)nodes.node(1).context().routes().call(peer, notice, net::Bytes{7}, sched::FrameType::control, 5s, world.io.get_executor(),
                                              [&](net::CallOutcome done) { outcome = std::move(done); });
  ASSERT_TRUE(world.run_until([&] { return outcome.has_value(); }, 2'000'000));
  ASSERT_TRUE(outcome->reply) << outcome->failure;
  ASSERT_NE(own, callers) << "the two clocks must differ for this to tell them apart";
  EXPECT_EQ(arrived, own);
}

// How a call ended, and when after it was made: node 1 calling node 0, whose link is cut.
struct Ended {
  net::CallOutcome outcome;
  uint64_t after_ms = 0;
};

// A call of a type with `registered` as its own deadline, on a node whose CONTROL calls have 3 s
// and DATA calls 2 s; `by_address` uses the transport's other form.
Ended lost_call(net::Lanes lanes, std::optional<std::chrono::milliseconds> registered, net::CallWatch watch, bool by_address = false) {
  World world(3);
  std::optional<Ended> ended;
  SimNodes nodes(world, 2, {}, 0, 0, false);
  constexpr net::MessageType notice = net::message_type("test/notice");
  nodes.configure = [](size_t, NodeConfig& config) {
    config.control_no_progress = 3s;
    config.data_no_progress = 2s;
  };
  nodes.prepare = [&](size_t, Node& node) {
    net::Registration rules{"test/notice", lanes, net::Frames::any, false};
    rules.no_progress = registered;
    node.context().routes().add(rules, [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
      return net::Handled::processed({net::message::ok, request.payload, {}});
    });
  };
  nodes.start_all();
  if (!world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000)) return {{std::nullopt, "never joined", {}}, 0};
  membership::NodeRecord peer;
  for (const auto& record : nodes.node(1).context().nodes().active())
    if (record.id == nodes.id(0)) peer = record;
  nodes.network().block(1, 0);
  const auto began = world.now_ms();
  auto done = [&, began](net::CallOutcome outcome) { ended = Ended{std::move(outcome), world.now_ms() - began}; };
  auto& routes = nodes.node(1).context().routes();
  if (by_address)
    (void)routes.call(net::Endpoint{peer.host, peer.port}, notice, net::Bytes{7}, sched::FrameType::control, 5s, world.io.get_executor(), done, watch);
  else
    (void)routes.call(peer, notice, net::Bytes{7}, sched::FrameType::control, 5s, world.io.get_executor(), done, watch);
  if (!world.run_until([&] { return ended.has_value(); }, 2'000'000)) return {{std::nullopt, "never ended", {}}, 0};
  return *ended;
}

// A call the network loses ends as the real client ends it, at its no-progress deadline: its own,
// else its type's, else its lane's (Dagda, 2026-12-10: it ended only at the caller's deadline).
TEST(SimNodes, ALostCallEndsAtItsNoProgressDeadline) {
  const auto own = lost_call(net::Lanes::control, 1s, {.no_progress = 500ms});
  EXPECT_FALSE(own.outcome.reply);
  EXPECT_EQ(own.after_ms, 500u);
  EXPECT_TRUE(own.outcome.failure.starts_with("RPC made no progress for 500 ms (")) << own.outcome.failure;
  EXPECT_TRUE(own.outcome.failure.ends_with(" message=test/notice age_ms=500; cancelled for retry")) << own.outcome.failure;
  EXPECT_EQ(lost_call(net::Lanes::control, 1s, {.no_progress = 500ms}, true).after_ms, 500u);
  EXPECT_EQ(lost_call(net::Lanes::control, 1s, {}).after_ms, 1000u);
  EXPECT_EQ(lost_call(net::Lanes::control, std::nullopt, {}).after_ms, 3000u);
  EXPECT_EQ(lost_call(net::Lanes::data, std::nullopt, {}).after_ms, 2000u);
}

// Zero turns the watch off, as on the real client: the caller's deadline ends the call.
TEST(SimNodes, ALostCallWatchedForNothingEndsAtItsCallersDeadline) {
  const auto ended = lost_call(net::Lanes::control, 1s, {.no_progress = 0ms});
  EXPECT_FALSE(ended.outcome.reply);
  EXPECT_EQ(ended.after_ms, 5000u);
  EXPECT_EQ(ended.outcome.failure, "deadline of 5000 ms passed before an answer");
}

// The world's time at which everyone first knows everyone: the same for the same seed.
uint64_t joined_at(uint64_t seed) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 10;
  faults.duplicate_one_in = 10;
  faults.max_delay_ms = 30;
  SimNodes nodes(world, 5, faults, 200, 100);
  if (!world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000)) return 0;
  return world.now_ms();
}

TEST(SimNodes, ASeedReplaysExactly) {
  const auto first = joined_at(7);
  ASSERT_NE(first, 0u);
  EXPECT_EQ(joined_at(7), first);
}

// Mimir's third ask: a clean split, each side seeing the other leave within dead_after, and a
// heal at a chosen tick after which everyone knows everyone again.
TEST(SimNodes, ACleanSplitIsSeenFromBothSidesAndHealed) {
  for (uint64_t seed = 1; seed <= 10; ++seed) {
    SCOPED_TRACE("seed " + std::to_string(seed));

    World world(seed);
    SimNodes nodes(world, 5);
    ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
    // Settled first: a second of heartbeats, so every node has reached every other itself, not only
    // heard of it through a seed's gossip. A peer known only through gossip when a split comes may
    // be lost on its own side before it is reached: a pass reaches its peers in turn, and each one
    // across the split waits out the exchange budget.
    const auto settled = world.now_ms() + 1000;
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= settled; }, 2'000'000));
    nodes.network().partition({{0, 1, 2}, {3, 4}});
    const auto apart = [&] {
      for (const size_t a : {0, 1, 2})
        for (const size_t b : {3, 4})
          if (knows(nodes.node(a), nodes.id(b)) || knows(nodes.node(b), nodes.id(a))) return false;
      return true;
    };
    ASSERT_TRUE(world.run_until(apart, 2'000'000));
    // The sides still know their own.
    EXPECT_TRUE(knows(nodes.node(0), nodes.id(2)));
    EXPECT_TRUE(knows(nodes.node(3), nodes.id(4)));
    const auto heal_at = world.now_ms() + 1000;
    world.after(1000, [&] { nodes.network().heal(); });
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= heal_at && everyone_knows_everyone(nodes); }, 2'000'000));
  }
}

// (g6), Ilmarinen's report: a split longer than dead_after but far shorter than the exchange budget,
// then a heal. Exchanges sent into the split are lost, never failed; that must not hold the cluster
// apart for the budget. Once healed, every node knows every other within dead_after.
TEST(SimNodes, ASplitShorterThanTheExchangeBudgetHealsWithinDeadAfter) {
  for (uint64_t seed = 1; seed <= 10; ++seed) {
    SCOPED_TRACE("seed " + std::to_string(seed));

    World world(seed);
    SimNodes nodes(world, 3);
    ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
    const auto settled = world.now_ms() + 1000;
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= settled; }, 2'000'000));
    nodes.network().partition({{0}, {1, 2}});
    const auto heal_at = world.now_ms() + 2700;
    world.after(2700, [&] { nodes.network().heal(); });
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= heal_at; }, 2'000'000));
    ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
    const auto took = world.now_ms() - heal_at;
    std::printf("split-heal seed %llu: everyone knew everyone %llu ms after the heal\n", static_cast<unsigned long long>(seed),
                static_cast<unsigned long long>(took));
    EXPECT_LE(took, nodes.network().dead_after_ms);
  }
}

// Named order 114: the split comes while two peers on one side know each other only through gossip, and neither hears of
// the other until both have dropped it. Each comes back to the other once they can reach each other, the split still on.
TEST(SimNodes, APeerKnownOnlyThroughGossipComesBackOnItsOwnSideOfASplit) {
  World world(114);
  SimNodes nodes(world, 5);
  auto& network = nodes.network();
  network.block(1, 2);
  network.block(2, 1);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  network.partition({{0, 1, 2}, {3, 4}});
  for (const size_t cut : {1, 2}) {
    network.block(0, cut);
    network.block(cut, 0);
  }
  ASSERT_TRUE(world.run_until([&] { return !knows(nodes.node(1), nodes.id(2)) && !knows(nodes.node(2), nodes.id(1)); }, 2'000'000));
  // Any membership pass begun while each was still active ends first: a pass takes its list once and gives each peer it
  // cannot reach its exchange budget in turn, so one begun before the drop may still hold the other. Past it, nothing does.
  const auto budget = static_cast<uint64_t>(nodes.config(1).exchange_budget.count());
  const auto passes_over = world.now_ms() + (nodes.size() + 1) * budget;
  ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= passes_over; }, 2'000'000));
  ASSERT_FALSE(knows(nodes.node(1), nodes.id(2)) || knows(nodes.node(2), nodes.id(1)));
  // Only the two reopened to each other: nobody relays either's record, so each must reach the other itself.
  network.unblock(1, 2);
  network.unblock(2, 1);
  ASSERT_TRUE(world.run_until([&] { return knows(nodes.node(1), nodes.id(2)) && knows(nodes.node(2), nodes.id(1)); }, 2'000'000));
  for (const size_t a : {0, 1, 2})
    for (const size_t b : {3, 4}) EXPECT_FALSE(knows(nodes.node(a), nodes.id(b)));
}

// A dial that never connects fails at the connect timeout while its node stands. One still waiting when its node stops is
// never told: the node, and what the call completes into, may be gone.
TEST(SimNodes, ADialWaitingWhenItsNodeStopsIsNeverTold) {
  World world(16);
  SimNodes nodes(world, 2, {}, 0, 0, false);
  nodes.network().partition({{0}, {1}});
  nodes.start_all();
  std::vector<std::string> told;
  const auto dial = [&] {
    (void)nodes.node(0).context().routes().call(net::Endpoint{"127.0.0.1", SimNetwork::port_of(1)}, net::message::members, {}, sched::FrameType::control,
                                                10'000ms, world.io.get_executor(), [&](net::CallOutcome outcome) { told.push_back(outcome.failure); });
  };
  const auto past_the_timeout = [&] {
    const auto until = world.now_ms() + 2 * nodes.network().connect_timeout_ms;
    world.after(until - world.now_ms(), [] {});
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= until; }, 2'000'000));
  };
  dial();
  past_the_timeout();
  ASSERT_EQ(told, std::vector<std::string>{"connect timed out"});
  dial();
  nodes.stop(0);
  past_the_timeout();
  EXPECT_EQ(told.size(), 1u);
}

// Order 114's follow-up: a membership pass's exchanges run side by side, as many at once as
// `exchange_parallel` allows, so a peer that does not answer never holds back one that would. Every
// exchange node 0 starts is held unanswered: one at a time, a pass has started one; side by side,
// one to each peer, or as many as the bound allows.
TEST(SimNodes, APassExchangesWithItsPeersSideBySide) {
  for (const uint32_t bound : {0u, 1u, 2u}) {
    SCOPED_TRACE("bound " + std::to_string(bound));
    World world(114);
    SimNodes nodes(world, 5, {}, 0, 0, false);
    if (bound) nodes.configure = [bound](size_t, NodeConfig& config) { config.exchange_parallel = bound; };
    nodes.start_all();
    ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
    const auto held = nodes.network().hold({net::message::members, SimNetwork::Leg::request, 0});
    // Several heartbeats, far inside the exchange budget: a pass begun in them waits on what it started.
    const auto later = world.now_ms() + 1000;
    ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= later; }, 2'000'000));
    EXPECT_EQ(nodes.network().held(held), bound ? bound : nodes.size() - 1);
  }
}

// The size-blind round (hosted CI's tsan failure, 2026-12-14): an accept's round bounds an acceptor's silence, not a
// transfer still moving. A value that takes 6 s to cross each link commits within a 10 s deadline, every link moving the
// whole time; abandoned at each round shorter than its transfer and sent again whole, it would land only in the 8 s round,
// past 13 s.
TEST(SimNodes, AValueStillMovingIsNotAbandonedByItsRound) {
  World world(961);
  std::optional<agree::Outcome> out;
  SimNodes nodes(world, 3, {}, 0, 0, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = nodes.ids();
    config.agreement_slots = 1;
  };
  const std::string space = "moving";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < nodes.size(); ++i) {
          const auto roster = nodes.node(i).context().nodes().active();
          for (size_t j = 0; j < nodes.size(); ++j)
            if (std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j) && record.adverts.contains(space); }))
              return false;
        }
        return true;
      },
      2'000'000));
  constexpr size_t size = 6'000'000;
  nodes.network().bytes_per_ms = 1000;
  ASSERT_EQ(nodes.network().transfer_ms(size), 6000u);
  const agree::Bytes value(size, 'v');
  const auto begun = world.now_ms();
  nodes.node(0).context().agreement().change(
      space, 0, {agree::Name{'m'}}, nodes.ids(), 0, [value](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{value}, {}}; }, {}, 10000ms,
      world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_LT(world.now_ms() - begun, 10000u);
}

// The round's counter-case: an acceptor that moves nothing is still cut off at the round, not at the deadline. Both other
// acceptors take the accept and never answer; the attempt counts them silent once a round passes with nothing moving, and
// tries again, its second accept sent long before the 10 s deadline.
TEST(SimNodes, AnAcceptorThatMovesNothingIsCutOffAtTheRound) {
  World world(962);
  std::optional<agree::Outcome> out;
  SimNodes nodes(world, 3, {}, 0, 0, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = nodes.ids();
    config.agreement_slots = 1;
  };
  const std::string space = "silent";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < nodes.size(); ++i) {
          const auto roster = nodes.node(i).context().nodes().active();
          for (size_t j = 0; j < nodes.size(); ++j)
            if (std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j) && record.adverts.contains(space); }))
              return false;
        }
        return true;
      },
      2'000'000));
  const auto silent = nodes.network().hold({net::message::agree_accept, SimNetwork::Leg::answer, std::nullopt, 0});
  const auto begun = world.now_ms();
  nodes.node(0).context().agreement().change(
      space, 0, {agree::Name{'s'}}, nodes.ids(), 0, [&](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, {},
      10000ms, world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return nodes.network().held(silent) >= 4 || out.has_value(); }, 2'000'000));
  EXPECT_FALSE(out.has_value());
  // Each of the two answered both attempts: the second accept went out a round or so after the first, not at the deadline.
  EXPECT_LT(world.now_ms() - begun, 3 * static_cast<uint64_t>(agree::first_round.count()) + 500u);
}

// A store may let go what it was still keeping after its node has stopped, and with it the answer that waited on the keep. An
// answer let go untold answers as it goes; a stopped node's reaches nobody.
TEST(SimNodes, AnAnswerLetGoAfterItsNodeStoppedIsNeverSent) {
  World world(965);
  std::optional<agree::Outcome> out;
  std::vector<std::function<void()>> kept;
  SimNodes nodes(world, 3, {}, 0, 0, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  stores[1]->slow_keep = [&kept](std::function<void()> keep, net::Progress) { kept.push_back(std::move(keep)); };
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = nodes.ids();
    config.agreement_slots = 1;
  };
  const std::string space = "let-go";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < nodes.size(); ++i)
          if (!nodes.node(i).context().diagnostics().held_spaces.empty()) return false;
        return everyone_knows_everyone(nodes);
      },
      2'000'000));
  nodes.node(0).context().agreement().change(
      space, 0, {agree::Name{'k'}}, nodes.ids(), 0, [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, {},
      20000ms, world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return !kept.empty(); }, 2'000'000));
  nodes.stop(1);
  const auto prepares = nodes.network().hold({net::message::agree_prepare, SimNetwork::Leg::answer, 1});
  const auto accepts = nodes.network().hold({net::message::agree_accept, SimNetwork::Leg::answer, 1});
  kept.clear();
  EXPECT_EQ(nodes.network().held(prepares) + nodes.network().held(accepts), 0u) << "a node that is gone answered";
}

// How the stores of change_on_slow_stores keep.
enum class Keeps {
  noting,   // each takes 2 s, and notes a step every 100 ms
  silent,   // each takes 2 s, and notes nothing
  blocked,  // those of the two acceptors other than the proposer never finish (a deadlocked store); the proposer's are at once
};

void slow_keep_noting(World& world, std::function<void()> keep, net::Progress progress, int steps) {
  if (steps == 0) return keep();
  world.after(100, [&world, keep = std::move(keep), progress = std::move(progress), steps]() mutable {
    progress.note();
    slow_keep_noting(world, std::move(keep), std::move(progress), steps - 1);
  });
}

// A change of one small value on three nodes whose stores are slow; the answerers report what moved every
// `answer_progress`, zero for never, as a 0.15 node.
// Each session queues at most `outbound` bytes, if it is not zero.
agree::Outcome change_on_slow_stores(std::chrono::milliseconds answer_progress, Keeps keeps, const agree::Bytes& value = {'v'}, size_t outbound = 0) {
  World world(963);
  std::optional<agree::Outcome> out;
  SimNodes nodes(world, 3, {}, 0, 0, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (size_t i = 0; i < stores.size(); ++i) {
    stores[i] = std::make_shared<Store>(true);
    if (keeps == Keeps::noting)
      stores[i]->slow_keep = [&world](std::function<void()> keep, net::Progress progress) {
        slow_keep_noting(world, std::move(keep), std::move(progress), 20);
      };
    else if (keeps == Keeps::silent)
      stores[i]->slow_keep = [&world](std::function<void()> keep, net::Progress) { world.after(2000, std::move(keep)); };
    else if (i != 0)
      stores[i]->slow_keep = [](std::function<void()>, net::Progress) {};
  }
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = nodes.ids();
    config.agreement_slots = 1;
    config.session_limits.answer_progress = answer_progress;
    if (outbound > 0) config.session_limits.outbound.max_bytes = outbound;
    if (outbound > 0) config.session_limits.outbound.small_reserve_bytes = outbound / 16;
  };
  const std::string space = "slow";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  EXPECT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < nodes.size(); ++i) {
          // The change is made of a space whose gate has opened: one before is refused, and tried again.
          if (!nodes.node(i).context().diagnostics().held_spaces.empty()) return false;
          const auto roster = nodes.node(i).context().nodes().active();
          for (size_t j = 0; j < nodes.size(); ++j)
            if (std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j) && record.adverts.contains(space); }))
              return false;
        }
        return true;
      },
      2'000'000));
  nodes.node(0).context().agreement().change(
      space, 0, {agree::Name{'k'}}, nodes.ids(), 0, [&](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{value}, {}}; }, {}, 20000ms,
      world.io.get_executor(), [&](agree::Outcome outcome) { out = std::move(outcome); });
  EXPECT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
  return out.value_or(agree::Outcome{});
}

// Option A (the TSan finding, 2026-12-14): an acceptor still working on a request, its keep outlasting every early round
// but moving, says so, and the attempt waits on it rather than counting it silent: committed in one attempt.
TEST(SimNodes, AnAcceptorStillKeepingIsNotCountedSilent) {
  const auto out = change_on_slow_stores(100ms, Keeps::noting);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.attempts, 1u);
}

// A value larger than the node's sessions will ever queue ends its change at once, committed nowhere, saying why.
TEST(SimNodes, AChangeLargerThanItsSessionsWillEverQueueEndsAtOnce) {
  const auto out = change_on_slow_stores(100ms, Keeps::noting, agree::Bytes(2 << 20, 1), 1 << 20);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.attempts, 1u);
  EXPECT_NE(out.why.find("may take " + std::to_string((1 << 20) - (1 << 16))), std::string::npos) << out.why;
}

// Mixed versions: answerers that report nothing (a 0.15 node) are counted silent at each round, as before, and the change
// commits only once a round outlasts the keep.
TEST(SimNodes, AnAnswererThatReportsNoProgressIsCutAtTheRoundAsBefore) {
  const auto out = change_on_slow_stores(0ms, Keeps::noting);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_GT(out.attempts, 1u);
}

// A store that notes nothing, one written for 0.15 say, is silent for its whole keep, and is cut at the round as it was.
TEST(SimNodes, AKeepThatNotesNothingIsCutAtTheRoundAsBefore) {
  const auto out = change_on_slow_stores(100ms, Keeps::silent);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_GT(out.attempts, 1u);
}

// Option A's wedge (0.16.0): acceptors whose keeps never finish, on sessions that stay healthy, move nothing and are told
// nothing of, so each attempt counts them silent at its round and a 20 s deadline sees many attempts, none held to its
// prepare's promise_life (10 s).
TEST(SimNodes, AnAcceptorWedgedInItsKeepIsCutAtTheRound) {
  const auto out = change_on_slow_stores(100ms, Keeps::blocked);
  EXPECT_FALSE(out.committed);
  EXPECT_GE(out.attempts, 5u) << out.why;
}

// A forwarded compare-and-set whose member's round takes seconds, on stores that note their steps: what moves at the
// acceptors is told to the member, and what the member sees move is told to the node that forwarded, so the first member
// asked makes it. Counted silent at its round (250 ms), it would be asked of another while the first still worked.
TEST(SimNodes, AForwardedCompareAndSetOverSlowStoresIsMadeByTheFirstMemberAsked) {
  World world(964);
  std::optional<agree::Outcome> out;
  SimNodes nodes(world, 4, {}, 0, 0, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) {
    store = std::make_shared<Store>(true);
    store->slow_keep = [&world](std::function<void()> keep, net::Progress progress) { slow_keep_noting(world, std::move(keep), std::move(progress), 20); };
  }
  const std::vector<identity::NodeId> members(nodes.ids().begin(), nodes.ids().begin() + 3);
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = members;
    config.agreement_slots = 1;
    config.session_limits.answer_progress = 100ms;
  };
  const std::string space = "slow";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until(
      [&] {
        for (size_t i = 0; i < nodes.size(); ++i) {
          const auto roster = nodes.node(i).context().nodes().active();
          for (size_t j = 0; j < nodes.size(); ++j)
            if (std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j) && record.adverts.contains(space); }))
              return false;
        }
        return true;
      },
      2'000'000));
  agree::Registers outside(nodes.node(3).context().agreement(), space, &nodes.clock(3));
  // Every forward of the space is kept as it is sent and only the first let go, so one more asked is one kept. The
  // node's own roster calls, forwarded too, go by.
  const auto forwards = nodes.network().hold({net::message::agree_forward, SimNetwork::Leg::request, 3, {}, [&space](const net::Bytes& bytes) {
                                                return agree::decode_forward(bytes).space == space;
                                              }});
  const auto began = world.now_ms();
  outside.apply(agree::RegisterOp::compare_and_set(agree::Name{'k'}, std::nullopt, agree::Bytes{'v'}), 20000ms, world.io.get_executor(),
                [&](agree::Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return out || nodes.network().held(forwards) == 1; }, 2'000'000));
  ASSERT_FALSE(out) << out->why;
  ASSERT_EQ(nodes.network().release(forwards), 1u);
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 2'000'000));
  EXPECT_TRUE(out->committed) << out->why;
  EXPECT_EQ(nodes.network().held(forwards), 0u) << "another member was asked";
  EXPECT_GT(world.now_ms() - began, 2000u) << "the stores were not slow, so nothing was shown";
}

// Mimir's second ask: a node restarted with its state keeps its identity; restarted wiped it is a
// new node, which the others learn.
TEST(SimNodes, ANodeRestartedKeepsItsIdentityOrWipedComesBackAsANewOne) {
  World world(5);
  SimNodes nodes(world, 3);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  const auto before = nodes.id(2);
  nodes.restart(2);
  EXPECT_EQ(nodes.id(2), before);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
  nodes.restart(2, Wipe::identity);
  EXPECT_NE(nodes.id(2), before);
  ASSERT_TRUE(world.run_until([&] { return everyone_knows_everyone(nodes); }, 2'000'000));
}

// Agreement over real membership in the world: five nodes serve one space from their own stores
// and advertise its capability through real gossip; a counter is incremented from every side
// while messages are lost, duplicated and delayed and nodes restart, keeping their stores, or as
// the same node with its store lost (the restart rule: it votes only once caught up). The history
// is linearizable.
struct Counting {
  uint64_t invoked = 0;
  uint64_t answered = 0;
  bool committed = false;
  uint64_t result = 0;
};

uint64_t number(const std::optional<agree::Bytes>& bytes) {
  if (!bytes || bytes->size() != 8) return 0;
  uint64_t out = 0;
  for (const auto byte : *bytes) out = (out << 8) | byte;
  return out;
}

// `split`: the cluster is split 3 and 2 while the increments run, and each change names, by turns,
// the genesis set and the set its own node's roster gives (the nodes it still sees, at a
// version above genesis): two rosters naming different sets, from real membership. `trace`, if
// given, records what each operation was told and when, and the final read.
std::optional<std::string> agreement_over_nodes(uint64_t seed, bool split = false, std::string* trace = nullptr) {
  World world(seed);
  NetworkFaults faults;
  faults.drop_one_in = 12;
  faults.duplicate_one_in = 12;
  faults.max_delay_ms = 20;
  std::vector<Counting> ops(30);
  std::optional<agree::Outcome> read;
  SimNodes nodes(world, 5, faults, 50, 50, false);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_genesis = nodes.ids();
    config.agreement_slots = 4;
  };
  const std::string space = "sim";
  nodes.host = [&](size_t i, Node& node, bool lost) {
    if (lost) {
      stores[i] = std::make_shared<Store>(true);
      stores[i]->set_ready(false);
    }
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
    if (!lost) return;
    // Caught up by a strict read at a majority of the others, then voting.
    // Held weakly by itself and strongly by the attempt in flight, so it ends with the last one.
    auto again = std::make_shared<std::function<void()>>();
    *again = [&, i, store = stores[i], weak = std::weak_ptr(again)] {
      const auto self = weak.lock();
      if (!self || !nodes.up(i) || stores[i] != store) return;
      nodes.node(i).context().agreement().catch_up(space, 0, {agree::Name{'c'}}, nodes.ids(), 0, 1000ms, world.io.get_executor(),
                                                   [&world, store, self](agree::Outcome outcome) {
                                                     if (outcome.committed) return store->set_ready(true);
                                                     world.after(100, [self] { (*self)(); });
                                                   });
    };
    (*again)();
  };
  nodes.start_all();
  const auto ready = [&] {
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (!nodes.up(i)) return false;
      const auto roster = nodes.node(i).context().nodes().active();
      for (size_t j = 0; j < nodes.size(); ++j)
        if (std::none_of(roster.begin(), roster.end(),
                         [&](const membership::NodeRecord& record) { return record.id == nodes.id(j) && record.adverts.contains(space); }))
          return false;
    }
    return true;
  };
  if (!world.run_until(ready, 2'000'000)) return "the nodes never all advertised the space";
  // Settled first, as for a split of membership alone: every node has reached every other itself.
  const auto calm = world.now_ms() + 1000;
  world.run_until([&] { return world.now_ms() >= calm; }, 2'000'000);
  const auto start = world.now_ms();
  for (size_t n = 0; n < ops.size(); ++n)
    world.after(world.random.below(1500), [&, n] {
      size_t at = world.random.below(nodes.size());
      for (size_t tries = 0; tries < nodes.size() && !nodes.up(at); ++tries) at = (at + 1) % nodes.size();
      if (!nodes.up(at)) return;
      ops[n].invoked = world.now_ms();
      // By turns, under a split: the set this node's own roster gives.
      std::vector<identity::NodeId> replicas = nodes.ids();
      uint64_t version = 0;
      if (split && n % 2) {
        replicas.clear();
        for (const auto& record : nodes.node(at).context().nodes().active()) replicas.push_back(record.id);
        version = 1;
      }
      nodes.node(at).context().agreement().change(
          space, 0, {agree::Name{'c'}}, replicas, version,
          [](std::span<const std::optional<agree::Bytes>> current) {
            const auto next = number(current[0]) + 1;
            const auto bytes = CounterModel::number(next);
            return agree::Changed{{agree::Bytes(bytes.begin(), bytes.end())}, agree::Bytes(bytes.begin(), bytes.end())};
          },
          {}, 3000ms, world.io.get_executor(),
          [&, n](agree::Outcome outcome) {
            ops[n].answered = world.now_ms();
            ops[n].committed = outcome.committed;
            if (outcome.committed) ops[n].result = number(outcome.result);
          });
    });
  if (split) {
    nodes.network().partition({{0, 1, 2}, {3, 4}});
    world.after(1200, [&] { nodes.network().heal(); });
  } else {
    // Restarts: node 1 keeping its store, node 3 as itself with its store lost.
    world.after(400, [&] { nodes.restart(1); });
    world.after(900, [&] { nodes.restart(3, Wipe::store); });
  }
  world.after(1600, [&] { nodes.network().faults() = NetworkFaults{}; });
  const auto settled = [&] {
    if (world.now_ms() < start + 1600) return false;
    for (const auto& op : ops)
      if (op.invoked && !op.answered) return false;
    for (size_t i = 0; i < nodes.size(); ++i)
      if (!stores[i]->ready()) return false;
    return true;
  };
  if (!world.run_until(settled, 4'000'000)) return "the run did not settle";
  nodes.node(0).context().agreement().read(space, 0, {agree::Name{'c'}}, nodes.ids(), 0, {}, 5000ms, world.io.get_executor(),
                                           [&](agree::Outcome outcome) { read = std::move(outcome); });
  world.run_until([&] { return read.has_value(); }, 2'000'000);
  if (!read || !read->committed) return "the final read did not commit";
  if (trace) {
    for (const auto& op : ops)
      *trace += std::to_string(op.invoked) + ":" + std::to_string(op.answered) + ":" + std::to_string(op.committed) + ":" + std::to_string(op.result) + " ";
    *trace += "read " + std::to_string(number(read->values[0])) + " at " + std::to_string(world.now_ms());
  }
  History history;
  uint64_t last = 0;
  size_t committed = 0;
  for (size_t i = 0; i < ops.size(); ++i) {
    if (!ops[i].invoked) continue;
    const auto at = history.invoke(i, {"c"}, Bytes{'i'}, ops[i].invoked);
    if (ops[i].committed) {
      history.answer(at, CounterModel::number(ops[i].result), ops[i].answered);
      ++committed;
    }
    last = std::max({last, ops[i].invoked, ops[i].answered});
  }
  const auto final_read = history.invoke(ops.size(), {"c"}, Bytes{'r'}, last + 1);
  history.answer(final_read, CounterModel::number(number(read->values[0])), last + 2);
  const auto verdict = check_linearizable(history, CounterModel{});
  if (!verdict.linearizable) return "linearizability: " + verdict.why;
  if (committed == 0) return "nothing committed";
  return std::nullopt;
}

// An advert set as a node starts, before it has met any peer, reaches a peer it meets after: on
// a heartbeat of 30 s, not at the next exchange but at the first contact (Lir's finding on 0.9.1:
// the push found no peers, and the bootstrap peer kept the handshake's older record).
TEST(SimNodes, AnAdvertSetBeforeAPeerIsMetReachesItAtFirstContact) {
  for (uint64_t seed = 1; seed <= 4; ++seed) {
    SCOPED_TRACE("seed " + std::to_string(seed));
    World world(seed);
    SimNodes nodes(world, 2, {}, 0, 0, false);
    nodes.configure = [](size_t, NodeConfig& config) {
      config.heartbeat = std::chrono::seconds(30);
      config.dead_after = std::chrono::seconds(90);
    };
    nodes.host = [&](size_t i, Node& node, bool) {
      if (i != 1) return;
      node.context().nodes().advertise("lir", net::Bytes{1}, std::chrono::seconds(1), world.io.get_executor(), [](membership::Pushed) {});
    };
    nodes.start_all();
    const auto held = [&] {
      for (const auto& record : nodes.node(0).context().nodes().roster())
        if (record.id == nodes.id(1) && record.advert("lir")) return true;
      return false;
    };
    const auto until = world.now_ms() + 2000;
    world.run_until([&] { return held() || world.now_ms() >= until; }, 2'000'000);
    EXPECT_TRUE(held());
  }
}

// Who may act, end to end (the partition design's simulation tests): five nodes that serve one
// agreement space over all five, settled until each has reached every other.
struct Voters {
  World world;
  SimNodes nodes;
  std::vector<std::shared_ptr<Store>> stores;
  explicit Voters(uint64_t seed, size_t count = 5, std::optional<std::chrono::milliseconds> timeout = std::nullopt)
      : world(seed), nodes(world, count, {}, 0, 0, false) {
    for (size_t i = 0; i < count; ++i) stores.push_back(std::make_shared<Store>(true));
    nodes.configure = [this, timeout](size_t, NodeConfig& config) {
      config.agreement_genesis = nodes.ids();
      config.agreement_slots = 4;
      config.silent_vote_timeout = timeout;
    };
    nodes.host = [this](size_t i, Node& node, bool) {
      node.context().agreement().serve("sim", "sim", stores[i]);
      node.context().nodes().advertise("sim", {});
    };
    nodes.start_all();
    EXPECT_TRUE(until([&] { return everyone_knows_everyone(nodes) && all(0, count, membership::Reading::whole, count); }));
    run_for(1'000);
  }
  bool until(const std::function<bool()>& done) {
    const auto end = world.now_ms() + 60'000;
    world.run_until([&] { return done() || world.now_ms() >= end; }, 20'000'000);
    return done();
  }
  void run_for(uint64_t ms) {
    const auto end = world.now_ms() + ms;
    world.run_until([&] { return world.now_ms() >= end; }, 20'000'000);
  }
  membership::Partition side(size_t i) { return nodes.node(i).context().nodes().partition(); }
  // Whether each of the nodes [first, last) reads `reading`, with that many voters.
  bool all(size_t first, size_t last, membership::Reading reading, size_t voting) {
    for (size_t i = first; i < last; ++i)
      if (const auto mine = side(i); mine.reading != reading || mine.voting != voting) return false;
    return true;
  }
  bool majority(size_t first, size_t last) {
    for (size_t i = first; i < last; ++i)
      if (!side(i).majority) return false;
    return true;
  }
  void drain(size_t first, size_t last, bool on) {
    for (size_t i = first; i < last; ++i) nodes.node(i).context().readiness().drain(on);
  }
  // Whether a change that node `i` makes over every node of the space commits.
  bool commits(size_t i) {
    auto told = std::make_shared<std::optional<bool>>();
    nodes.node(i).context().agreement().change(
        "sim", 0, {agree::Name{'c'}}, nodes.ids(), 0, [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{1}}, {}}; }, {},
        3000ms, world.io.get_executor(), [told](const agree::Outcome& outcome) { *told = outcome.committed; });
    EXPECT_TRUE(until([&] { return told->has_value(); })) << "never told";
    return told->value_or(false);
  }
};

// Three of five give up their votes, then are split from the other two: one side only may act for the
// cluster. The vote given up is the reading's alone. Agreement counts its own replica sets, so the three
// still carry a change, and the two, though they read whole, cannot.
TEST(SimNodes, ADrainThenASplitGivesOneSideOnlyAndAgreementStillCountsItsReplicas) {
  Voters five(12);
  five.drain(0, 3, true);
  ASSERT_TRUE(five.until([&] { return five.all(3, 5, membership::Reading::whole, 2); })) << "the two hear it";
  EXPECT_TRUE(five.commits(0)) << "drained, and not split";
  five.nodes.network().partition({{0, 1, 2}, {3, 4}});
  ASSERT_TRUE(five.until([&] { return !knows(five.nodes.node(0), five.nodes.id(3)) && !knows(five.nodes.node(3), five.nodes.id(0)); }));
  five.run_for(5'000);
  for (const size_t i : {0, 1, 2}) {
    EXPECT_EQ(five.side(i).reading, membership::Reading::leaving) << i;
    EXPECT_FALSE(five.side(i).majority) << i;
  }
  EXPECT_TRUE(five.all(3, 5, membership::Reading::whole, 2));
  EXPECT_TRUE(five.majority(3, 5));
  EXPECT_TRUE(five.commits(0)) << "three of the five replicas";
  EXPECT_FALSE(five.commits(3)) << "two of the five replicas";
}

// The limit docs/guide/membership.md states, recorded and not mended (the maintainer, 2026-12-08): votes
// taken back during a split are seen on their own side alone, so both sides read a majority. It is over
// once the split heals; and agreement, which counts its own replica sets, never had two sides.
TEST(SimNodes, VotesTakenBackDuringASplitGiveBothSidesAMajorityUntilItHeals) {
  Voters five(13);
  five.drain(0, 3, true);
  ASSERT_TRUE(five.until([&] { return five.all(3, 5, membership::Reading::whole, 2); }));
  five.nodes.network().partition({{0, 1, 2}, {3, 4}});
  ASSERT_TRUE(five.until([&] { return !knows(five.nodes.node(0), five.nodes.id(3)) && !knows(five.nodes.node(3), five.nodes.id(0)); }));
  five.drain(0, 3, false);
  ASSERT_TRUE(five.until([&] { return five.all(0, 3, membership::Reading::majority, 5); })) << "three of five, as they see it";
  EXPECT_TRUE(five.all(3, 5, membership::Reading::whole, 2)) << "two of two, as they see it";
  EXPECT_TRUE(five.majority(0, 5)) << "both sides at once: the limit";
  EXPECT_TRUE(five.commits(0));
  EXPECT_FALSE(five.commits(3));
  five.nodes.network().heal();
  EXPECT_TRUE(five.until([&] { return five.all(0, 5, membership::Reading::whole, 5); }));
}

// The silence timeout's stated cost: a split that outlasts it gives both sides a majority.
TEST(SimNodes, ASplitLongerThanTheSilenceTimeoutGivesBothSidesAMajority) {
  Voters five(14, 5, 10s);
  five.nodes.network().partition({{0, 1, 2}, {3, 4}});
  ASSERT_TRUE(five.until([&] { return five.all(0, 3, membership::Reading::majority, 5) && five.all(3, 5, membership::Reading::minority, 5); }))
      << "within the timeout, one side only";
  EXPECT_FALSE(five.side(3).majority);
  five.run_for(12'000);
  EXPECT_TRUE(five.all(0, 3, membership::Reading::whole, 3));
  EXPECT_TRUE(five.all(3, 5, membership::Reading::whole, 2));
  EXPECT_TRUE(five.majority(0, 5)) << "the cost";
  EXPECT_FALSE(five.commits(3)) << "agreement's own sets do not shrink";
  five.nodes.network().heal();
  EXPECT_TRUE(five.until([&] { return five.all(0, 5, membership::Reading::whole, 5); }));
}

// The night the design began with: two of three say they go, then stop. The one left is the whole
// cluster, for as long as they are away, and counts them again once they are back.
TEST(SimNodes, ANodeLeftByTwoThatDrainedReadsWholeUntilTheyReturn) {
  Voters three(15, 3);
  three.drain(1, 3, true);
  ASSERT_TRUE(three.until([&] { return three.all(0, 1, membership::Reading::whole, 1); }));
  three.nodes.stop(1);
  three.nodes.stop(2);
  for (int i = 0; i < 60; ++i) {
    three.run_for(1'000);
    ASSERT_TRUE(three.all(0, 1, membership::Reading::whole, 1)) << "second " << i;
  }
  EXPECT_TRUE(three.side(0).majority);
  EXPECT_EQ(three.side(0).departed.size(), 2u);
  // A drain is not kept across a start: both vote again.
  three.nodes.start(1);
  three.nodes.start(2);
  EXPECT_TRUE(three.until([&] { return three.all(0, 3, membership::Reading::whole, 3); }));
}

// The fixed seeds, or DANNAN_SIM_SEEDS for a longer run by hand.
uint64_t seeds(uint64_t fallback) {
  const char* set = std::getenv("DANNAN_SIM_SEEDS");
  return set && *set ? std::strtoull(set, nullptr, 10) : fallback;
}

// A seed replays exactly with agreement running over the nodes too: every operation told the
// same at the same time. What a start draws fresh (the durability epoch, which seeds agreement's
// backoff) comes from the seed, not the operating system.
TEST(SimNodes, ASeedReplaysExactlyWithAgreementOverTheNodes) {
  for (uint64_t seed = 1; seed <= 4; ++seed) {
    std::string first, second;
    ASSERT_FALSE(agreement_over_nodes(seed, true, &first)) << "seed " << seed;
    ASSERT_FALSE(agreement_over_nodes(seed, true, &second)) << "seed " << seed;
    EXPECT_EQ(first, second) << "seed " << seed;
  }
}

// Two rosters naming different sets, from real membership (the agreement design's test): split 3 and
// 2, each side's changes name the set its own roster gives as well as the genesis set. Neither a
// roster's set (not the slot's) nor the minority commits; the history is linearizable.
TEST(SimNodes, TwoRostersNamingDifferentSetsNeverBothCommit) {
  for (uint64_t seed = 1; seed <= seeds(10); ++seed) {
    const auto failed = agreement_over_nodes(seed, true);
    ASSERT_FALSE(failed) << "seed " << seed << ": " << *failed;
  }
}

TEST(SimNodes, AgreementOverRealMembershipStaysLinearizableUnderFaults) {
  for (uint64_t seed = 1; seed <= seeds(10); ++seed) {
    const auto failed = agreement_over_nodes(seed);
    ASSERT_FALSE(failed) << "seed " << seed << ": " << *failed;
  }
}

}  // namespace
}  // namespace dannan::test::sim
