//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Channels (the plan's "Level 1": notify, stream, bulk; subscription
// node-local by topic prefix, gossiped). Two Fanouts wired to each other in
// memory, so a test decides which frames arrive: the stream's gap is
// refilled from the sender's buffer, and what the buffer no longer holds is
// reported as lost. The cluster cases are in node_test.cpp.

#include <gtest/gtest.h>

#include <boost/asio/execution.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/require.hpp>
#include <condition_variable>
#include <future>
#include <thread>

#include "dannan/net/fanout.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
}  // namespace

namespace dannan::net {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using membership::NodeRecord;

struct Io {
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::thread thread{[this] { context.run(); }};
  ~Io() {
    work.reset();
    context.stop();
    thread.join();
  }
};

// Two nodes in one process: each Fanout's sends and calls land on the
// other's handlers, unless the test drops them.
struct Pair {
  Io io;
  std::mutex mutex;
  NodeRecord a, b;
  std::shared_ptr<Fanout> fa, fb;
  std::function<bool(const ChannelMessage&)> drop_to_b = [](const ChannelMessage&) { return false; };
  // Held on the way to b, for the test to deliver later: a reordering.
  std::function<bool(const ChannelMessage&)> hold_to_b = [](const ChannelMessage&) { return false; };
  std::vector<Message> held;
  // No route from a to b: a's sends fail, and its pings are counted.
  std::atomic<bool> no_route_to_b{false};
  std::atomic<int> pings_from_a{0};
  // a's bulk publishes to b held unanswered, and their completions kept.
  std::atomic<bool> stall_bulk{false};
  std::vector<Client::Done> stalled;
  // Called as b's call hook is entered, before it does anything: where a test holds one of b's steps.
  std::function<void()> b_calling;

  Fanout::Hooks hooks(NodeRecord& self, NodeRecord& other, std::shared_ptr<Fanout>& peer, bool sender, bool warm = true) {
    Fanout::Hooks out;
    out.time = &real_time;
    out.self = [&self] { return self; };
    out.roster = [this, &self, &other] {
      std::lock_guard lock(mutex);
      return std::vector<NodeRecord>{self, other};
    };
    out.incarnation = self.id;
    out.advertise = [this, &self](const std::string& key, std::optional<Bytes> value) {
      std::lock_guard lock(mutex);
      if (value)
        self.adverts[key] = *value;
      else
        self.adverts.erase(key);
    };
    out.call = [this, &self, &peer, sender](const NodeRecord&, MessageType type, Bytes payload, sched::FrameType, std::chrono::milliseconds,
                                            asio::any_io_executor executor, Client::Done done) {
      if (!sender && b_calling) b_calling();
      if (sender && type == message::ping) ++pings_from_a;
      // A destination that never answers a bulk publish: held, as a stalled link would.
      if (sender && type == message::channel_bulk && stall_bulk) {
        std::lock_guard lock(mutex);
        stalled.push_back(std::move(done));
        return;
      }
      Handled handled = Handled::unrecognised();
      const Message request{type, std::move(payload), {}};
      if (type == message::channel_replay) handled = peer->on_replay(self, request);
      if (type == message::channel_bulk) handled = peer->on_bulk(self, request);
      if (type == message::ping) handled = Handled::processed();
      asio::post(executor, [done, reply = handled.take_reply()] { done({reply, {}, {}}); });
    };
    out.send = [this, &self, &peer, sender](const identity::NodeId&, const Message& message, sched::FrameType, bool) {
      if (sender && no_route_to_b) return false;
      if (sender) {
        Reader reader(message.payload);
        ChannelMessage peek;
        peek.channel = reader.string();
        peek.topic = reader.string();
        (void)reader.u8();
        (void)reader.fixed<16>();
        peek.sequence = reader.u64();
        if (drop_to_b(peek)) return true;  // sent, and lost on the way
        if (hold_to_b(peek)) {
          held.push_back(message);
          return true;
        }
      }
      (void)peer->on_publish(self, message);
      return true;
    };
    out.executor = io.context.get_executor();
    out.warm_on_miss = warm;
    return out;
  }

  explicit Pair(bool warm = true) {
    a.id.bytes[0] = 1;
    b.id.bytes[0] = 2;
    fa = std::make_shared<Fanout>(hooks(a, b, fb, true, warm));
    fb = std::make_shared<Fanout>(hooks(b, a, fa, false));
  }
};

struct Inbox {
  std::mutex mutex;
  std::condition_variable arrived;
  std::vector<ChannelMessage> messages;
  ChannelHandler handler() {
    return [this](ChannelMessage message) {
      std::lock_guard lock(mutex);
      messages.push_back(std::move(message));
      arrived.notify_all();
    };
  }
  bool wait_for(size_t count) {
    std::unique_lock lock(mutex);
    return arrived.wait_for(lock, 5s, [&] { return messages.size() >= count; });
  }
};

TEST(ChannelInterest, RoundTripsAndCoarsensWhenLong) {
  EXPECT_EQ(decode_interest(encode_interest({"a/", "b/c"})), (std::vector<std::string>{"a/", "b/c"}));
  std::vector<std::string> many;
  for (int i = 0; i < 200; ++i) many.push_back("topic/" + std::to_string(i) + "/");
  EXPECT_EQ(decode_interest(encode_interest(many)), (std::vector<std::string>{""}));
  EXPECT_TRUE(decode_interest(Bytes{1, 2, 3}).empty());
  EXPECT_EQ(interest_advert("lir.seq"), "dannan.ch.lir.seq");
}

// A subscription is advertised as its prefixes, the covered ones folded
// away, and withdrawn with the last subscriber.
TEST(Channels, SubscriptionsAreAdvertised) {
  Pair pair;
  pair.fb->open("events", Delivery::notify, 0);
  Inbox inbox;
  const auto first = pair.fb->subscribe("events", "a/", pair.io.context.get_executor(), inbox.handler());
  const auto second = pair.fb->subscribe("events", "a/b/", pair.io.context.get_executor(), inbox.handler());
  EXPECT_EQ(decode_interest(*pair.b.advert("dannan.ch.events")), (std::vector<std::string>{"a/"}));
  pair.fb->unsubscribe(first);
  EXPECT_EQ(decode_interest(*pair.b.advert("dannan.ch.events")), (std::vector<std::string>{"a/b/"}));
  pair.fb->unsubscribe(second);
  EXPECT_FALSE(pair.b.advert("dannan.ch.events"));
  EXPECT_THROW(pair.fb->subscribe("absent", "", pair.io.context.get_executor(), inbox.handler()), std::invalid_argument);
  EXPECT_THROW(pair.fb->open("events", Delivery::notify, 0), std::invalid_argument);
  EXPECT_THROW(pair.fb->open("", Delivery::notify, 0), std::invalid_argument);
}

// A publish goes only to a node with a matching subscriber; nobody
// listening costs nothing.
TEST(Channels, APublishGoesOnlyWhereSomeoneListens) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("events", Delivery::notify, 0);
  Inbox inbox;
  pair.fb->subscribe("events", "a/", pair.io.context.get_executor(), inbox.handler());
  const auto sent = pair.fa->publish("events", "a/x", Bytes{7});
  EXPECT_EQ(sent.to, std::vector<identity::NodeId>{pair.b.id});
  EXPECT_TRUE(pair.fa->publish("events", "b/x", Bytes{8}).to.empty());
  ASSERT_TRUE(inbox.wait_for(1));
  EXPECT_EQ(inbox.messages[0].origin, pair.a.id);
  EXPECT_EQ(inbox.messages[0].topic, "a/x");
  EXPECT_EQ(inbox.messages[0].payload, Bytes{7});
  EXPECT_EQ(inbox.messages[0].sequence, 0u);
}

// A publish that finds no route pings the subscriber to warm one, unless the hooks say not to
// (0.13.0, the audit).
TEST(Channels, AMissWarmsARouteOnlyWhenAsked) {
  for (const bool warm : {true, false}) {
    Pair pair(warm);
    for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("events", Delivery::notify, 0);
    Inbox inbox;
    pair.fb->subscribe("events", "", pair.io.context.get_executor(), inbox.handler());
    pair.no_route_to_b = true;
    const auto sent = pair.fa->publish("events", "t", Bytes{1});
    EXPECT_TRUE(sent.to.empty());
    ASSERT_EQ(sent.missed.size(), 1u);
    EXPECT_EQ(pair.pings_from_a.load(), warm ? 1 : 0) << warm;
  }
}

// Slow peers (0.13.0, item 8): a bulk publish with a per-peer bound is not held by a destination
// that does not answer; it is named slow, apart from the missed.
TEST(Channels, ABulkPublishIsNotHeldByASlowDestinationPastItsBound) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("bulk", Delivery::bulk, 0);
  Inbox inbox;
  pair.fb->subscribe("bulk", "", pair.io.context.get_executor(), inbox.handler());
  pair.stall_bulk = true;
  PeerBound bound;
  bound.per_peer = 100ms;
  std::promise<Published> told;
  const auto started = std::chrono::steady_clock::now();
  pair.fa->publish_bulk("bulk", "t", Bytes{1}, 10s, bound, pair.io.context.get_executor(), [&](Published published) { told.set_value(std::move(published)); });
  auto future = told.get_future();
  ASSERT_EQ(future.wait_for(5s), std::future_status::ready);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
  const auto published = future.get();
  EXPECT_EQ(published.slow, std::vector<identity::NodeId>{pair.b.id});
  EXPECT_TRUE(published.missed.empty());
  EXPECT_TRUE(published.to.empty());
  // Its late answer is not counted again.
  std::vector<Client::Done> late;
  {
    std::lock_guard lock(pair.mutex);
    late.swap(pair.stalled);
  }
  for (auto& done : late) done({Message{message::ok, {}, {}}, {}, {}});
  // A measured round trip widens the bound: four of 50 ms is 200 ms, past a per_peer of 10 ms.
  PeerBound far;
  far.per_peer = std::chrono::milliseconds(10);
  EXPECT_EQ(far.for_peer(std::chrono::milliseconds(50), 10s), std::chrono::milliseconds(200));
  EXPECT_EQ(far.for_peer(std::nullopt, 10s), std::chrono::milliseconds(10));
  EXPECT_EQ(far.for_peer(std::chrono::milliseconds(50), std::chrono::milliseconds(100)), std::chrono::milliseconds(100));
}

// ordered (0.11.1, for Lir's MQTT 5.0 ordered QoS 0): at most once and in order per origin. A
// message older than the last one delivered from its origin is dropped, never held or refilled,
// and nothing is asked for.
TEST(Channels, AnOrderedChannelDropsAMessageOlderThanTheLastDelivered) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("q0", Delivery::ordered, 0);
  Inbox inbox;
  pair.fb->subscribe("q0", "", pair.io.context.get_executor(), inbox.handler());
  pair.hold_to_b = [](const ChannelMessage& m) { return m.sequence == 2; };
  for (uint8_t i = 1; i <= 4; ++i) pair.fa->publish("q0", "t", Bytes{i});
  ASSERT_EQ(pair.held.size(), 1u);
  // Seq 2 arrives after 3 and 4: too late, so dropped.
  (void)pair.fb->on_publish(pair.a, pair.held.front());
  pair.fa->publish("q0", "t", Bytes{5});
  ASSERT_TRUE(inbox.wait_for(4));
  std::vector<uint64_t> sequences;
  for (const auto& m : inbox.messages) {
    sequences.push_back(m.sequence);
    EXPECT_EQ(m.payload, Bytes{static_cast<uint8_t>(m.sequence)});
    EXPECT_EQ(m.lost, 0u);
  }
  EXPECT_EQ(sequences, (std::vector<uint64_t>{1, 3, 4, 5}));
  EXPECT_STREQ(delivery_name(Delivery::ordered), "ordered");
}

// A stream numbers each origin's messages to each destination; a gap is
// refilled from the sender's buffer, and delivery stays in order.
TEST(Channels, AStreamRefillsAGapFromTheSender) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("seq", Delivery::stream, 1 << 20);
  Inbox inbox;
  pair.fb->subscribe("seq", "", pair.io.context.get_executor(), inbox.handler());
  pair.drop_to_b = [](const ChannelMessage& m) { return m.sequence == 2 || m.sequence == 3; };
  for (uint8_t i = 1; i <= 5; ++i) pair.fa->publish("seq", "t", Bytes{i});
  ASSERT_TRUE(inbox.wait_for(5));
  for (uint8_t i = 1; i <= 5; ++i) {
    EXPECT_EQ(inbox.messages[i - 1].sequence, i);
    EXPECT_EQ(inbox.messages[i - 1].payload, Bytes{i});
    EXPECT_EQ(inbox.messages[i - 1].lost, 0u);
  }
}

// The stop order's row 5: a Fanout's hooks are its owner's (a node's own lambdas), so a step under way, a stream's
// replay ask, must not reach them once its owner is done with it. b's first replay call is held in its hook; the owner
// lets b go; then the hook goes on, as the node's own call lambda would, reading what its owner may have freed.
TEST(Channels, AStepUnderWayReachesNoHookOnceItsOwnerIsDone) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("seq", Delivery::stream, 1 << 20);
  Inbox inbox;
  pair.fb->subscribe("seq", "", pair.io.context.get_executor(), inbox.handler());
  std::mutex mutex;
  std::condition_variable changed;
  bool held = false, released = false, owner_done = false, reached_after = false;
  int inside = 0;
  pair.b_calling = [&] {
    std::unique_lock lock(mutex);
    ++inside;
    if (!held) {
      held = true;
      changed.notify_all();
      changed.wait_for(lock, 5s, [&] { return released; });
    }
    if (owner_done) reached_after = true;
    --inside;
    changed.notify_all();
  };
  pair.drop_to_b = [](const ChannelMessage& m) { return m.sequence == 2; };
  for (uint8_t i = 1; i <= 3; ++i) pair.fa->publish("seq", "t", Bytes{i});
  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(changed.wait_for(lock, 5s, [&] { return held; })) << "b never asked for its gap";
  }
  // The owner stops b from its own thread, as a node's stop does, and is done when stop() returns.
  bool waiting = false;
  std::thread owner([&] {
    pair.fb->stop([&] {
      std::lock_guard lock(mutex);
      waiting = true;
      changed.notify_all();
    });
    std::lock_guard lock(mutex);
    owner_done = true;
    changed.notify_all();
  });
  std::unique_lock lock(mutex);
  ASSERT_TRUE(changed.wait_for(lock, 5s, [&] { return waiting || owner_done; })) << "the stop neither waited nor returned";
  released = true;
  changed.notify_all();
  ASSERT_TRUE(changed.wait_for(lock, 5s, [&] { return inside == 0 && owner_done; })) << "the held hook or the stop never ended";
  lock.unlock();
  owner.join();
  pair.fb.reset();
  lock.lock();
  EXPECT_FALSE(reached_after) << "a step under way reached its owner's hook after the owner was done with it";
}

// A subscriber's executor that runs what it is given on the io context, as any would, but holds
// whoever makes its `hold_at`th post until released: the instant a delivery is posted, frozen.
struct Gate {
  std::mutex mutex;
  std::condition_variable changed;
  int posts = 0;
  int hold_at = 0;
  bool holding = false;
  bool released = false;
};

struct GatedExecutor {
  asio::io_context::executor_type inner;
  Gate* gate;

  asio::execution_context& query(asio::execution::context_t) const noexcept { return inner.context(); }
  GatedExecutor require(asio::execution::blocking_t::never_t) const { return *this; }
  template <typename Function>
  void execute(Function function) const {
    {
      std::unique_lock lock(gate->mutex);
      if (++gate->posts == gate->hold_at) {
        gate->holding = true;
        gate->changed.notify_all();
        gate->changed.wait(lock, [this] { return gate->released; });
      }
    }
    asio::require(inner, asio::execution::blocking.never).execute(std::move(function));
  }
  // C++20 writes != from this (clang refuses an unused one, -Wunneeded-internal-declaration).
  friend bool operator==(const GatedExecutor& a, const GatedExecutor& b) noexcept { return a.inner == b.inner && a.gate == b.gate; }
};

// 0.12.4: a stream's frames reach a subscriber in order even when a gap's replay and a new frame
// settle at the same moment (hosted CI, 0.12.3: 1, 2, 5, 3, 4). The replay's first post (frame
// 2) is held; frame 5 is published meanwhile from another thread; then the replay goes on.
// Posted after the lock, frame 5 overtook the replay every time; posted under it, frame 5
// waits for the lock the replay holds and comes last.
TEST(Channels, AStreamKeepsItsOrderWhenAReplayAndANewFrameSettleTogether) {
  Gate gate;
  gate.hold_at = 2;  // the first post is frame 1, the second the replay's frame 2
  Inbox inbox;
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("seq", Delivery::stream, 1 << 20);
  pair.fb->subscribe("seq", "", GatedExecutor{pair.io.context.get_executor(), &gate}, inbox.handler());
  pair.drop_to_b = [](const ChannelMessage& m) { return m.sequence == 2 || m.sequence == 3; };
  for (uint8_t i = 1; i <= 4; ++i) pair.fa->publish("seq", "t", Bytes{i});
  {
    std::unique_lock lock(gate.mutex);
    ASSERT_TRUE(gate.changed.wait_for(lock, 10s, [&] { return gate.holding; }));
  }
  auto fifth = std::async(std::launch::async, [&] { pair.fa->publish("seq", "t", Bytes{5}); });
  // Without the fix the fifth is posted at once; with it, it waits on the lock until the replay
  // is released. Either way it is released after this, so the bound decides nothing.
  (void)fifth.wait_for(500ms);
  {
    std::lock_guard lock(gate.mutex);
    gate.released = true;
  }
  gate.changed.notify_all();
  fifth.get();
  ASSERT_TRUE(inbox.wait_for(5));
  std::vector<uint64_t> sequences;
  for (const auto& m : inbox.messages) sequences.push_back(m.sequence);
  EXPECT_EQ(sequences, (std::vector<uint64_t>{1, 2, 3, 4, 5}));
}

// What the sender's buffer no longer holds is lost, and the first message
// after the gap says how many.
TEST(Channels, AStreamReportsWhatItCouldNotRefill) {
  Pair pair;
  pair.fa->open("seq", Delivery::stream, 3);  // bytes: holds about one message
  pair.fb->open("seq", Delivery::stream, 3);
  Inbox inbox;
  pair.fb->subscribe("seq", "", pair.io.context.get_executor(), inbox.handler());
  pair.drop_to_b = [](const ChannelMessage& m) { return m.sequence >= 2 && m.sequence <= 4; };
  for (uint8_t i = 1; i <= 5; ++i) pair.fa->publish("seq", "t", Bytes{i});
  ASSERT_TRUE(inbox.wait_for(2));
  EXPECT_EQ(inbox.messages[0].sequence, 1u);
  EXPECT_EQ(inbox.messages[1].sequence, 5u);
  EXPECT_EQ(inbox.messages[1].lost, 3u);
}

// A new incarnation of the origin restarts its sequence.
TEST(Channels, ANewIncarnationRestartsTheSequence) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("seq", Delivery::stream, 1 << 20);
  Inbox inbox;
  pair.fb->subscribe("seq", "", pair.io.context.get_executor(), inbox.handler());
  pair.fa->publish("seq", "t", Bytes{1});
  pair.fa->publish("seq", "t", Bytes{2});
  ASSERT_TRUE(inbox.wait_for(2));
  // The origin restarts: a fresh Fanout, a fresh incarnation.
  Fanout::Hooks hooks = pair.hooks(pair.a, pair.b, pair.fb, true);
  hooks.incarnation.bytes[1] = 9;
  auto restarted = std::make_shared<Fanout>(std::move(hooks));
  restarted->open("seq", Delivery::stream, 1 << 20);
  restarted->publish("seq", "t", Bytes{3});
  ASSERT_TRUE(inbox.wait_for(3));
  EXPECT_EQ(inbox.messages[2].sequence, 1u);
  EXPECT_EQ(inbox.messages[2].payload, Bytes{3});
  EXPECT_EQ(inbox.messages[2].lost, 0u);
}

// Bulk: each destination acknowledges; the publisher hears who did, and its
// own subscribers get it too.
TEST(Channels, ABulkPublishIsAcknowledged) {
  Pair pair;
  for (auto* f : {pair.fa.get(), pair.fb.get()}) f->open("bulk", Delivery::bulk, 0);
  Inbox remote, local;
  pair.fb->subscribe("bulk", "", pair.io.context.get_executor(), remote.handler());
  pair.fa->subscribe("bulk", "x", pair.io.context.get_executor(), local.handler());
  std::promise<Published> done;
  pair.fa->publish_bulk("bulk", "x/1", Bytes(1000, 3), 5s, pair.io.context.get_executor(), [&](Published p) { done.set_value(std::move(p)); });
  const auto published = done.get_future().get();
  EXPECT_EQ(published.to.size(), 2u);
  EXPECT_TRUE(published.missed.empty());
  ASSERT_TRUE(remote.wait_for(1));
  ASSERT_TRUE(local.wait_for(1));
  EXPECT_EQ(remote.messages[0].payload.size(), 1000u);
  EXPECT_THROW(pair.fa->publish("bulk", "x", {}), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::net
