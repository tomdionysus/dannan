//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The client over loopback TCP, between whole nodes (a server and a client
// sharing a scheduler and traffic): the inventory's transport rows "two
// lanes per peer plus a probe lane; a lane is dialled on demand and reused;
// concurrent cold callers share one dial", "stall notice and no-progress
// deadline per lane", and "executor cancellation on shutdown", with Macha's
// `test_rpc_cluster.cpp` cases as the model.

#include <gtest/gtest.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <future>
#include <mutex>
#include <thread>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/net/client.h"
#include "dannan/net/server.h"
#include "dannan/net/wire_notices.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/other_wire.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
}  // namespace

namespace dannan::net {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using sched::FrameType;

constexpr MessageType put_object = message_type("test/put_object");
constexpr MessageType slow = message_type("test/slow");
constexpr MessageType sluggish = message_type("test/sluggish");
constexpr MessageType news = message_type("test/news");
constexpr MessageType sluggish_throw = message_type("test/sluggish_throw");
constexpr MessageType hurried = message_type("test/hurried");
constexpr MessageType noticed = message_type("test/noticed");

// An io context on its own threads, and the Suite its nodes use.
struct Io {
  crypto::openssl::StandardSuite crypto;
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  Io() {
    for (int i = 0; i < 4; ++i) threads.emplace_back([this] { context.run(); });
  }
  ~Io() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

Credentials cluster_key(const crypto::Suite& suite, const std::string& secret = "client test") {
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << secret;
  return Credentials(suite, test::load_cluster_key(dir.path() / "k"));
}

std::shared_ptr<const RouteTable> table() {
  auto routes = RouteTable::with_dannan_types();
  routes.add({"test/put_object", Lanes::data, Frames::not_control, false});
  routes.add({"test/slow", Lanes::control, Frames::control_only, false});
  routes.add({"test/sluggish", Lanes::control, Frames::control_only, false});
  routes.add({"test/news", Lanes::control, Frames::any, true});
  routes.add({"test/sluggish_throw", Lanes::control, Frames::control_only, false});
  Registration quick{"test/hurried", Lanes::control, Frames::control_only, false};
  quick.no_progress = 100ms;
  routes.add(quick);
  Registration watched{"test/noticed", Lanes::control, Frames::control_only, false};
  watched.stall_notice = 1h;
  routes.add(watched);
  return std::make_shared<const RouteTable>(std::move(routes));
}

// A whole node on loopback: a server and a client wired as a node wires
// them. `slow` waits on the node's gate, then answers; `sluggish` takes
// 300 ms; the first `hang_pings` pings wait on the gate; `news` is counted.
struct Node {
  Io& io;
  test::Gate gate;
  std::atomic<int> hang_pings{0};
  // The first `refuse_pings` pings are answered with something other than ok.
  std::atomic<int> refuse_pings{0};
  std::atomic<int> heard{0};
  std::atomic<bool> ignore_dial_requests{false};
  // The dial requests that reached this node, ignored or not.
  std::atomic<int> dial_requests_heard{0};
  std::atomic<bool> throw_on_news{false};
  std::atomic<bool> hold_data{false};
  std::function<void(size_t)> on_put;
  std::mutex held_mutex;
  std::vector<std::shared_ptr<Session>> held_inbound;
  // Sessions that arrived while adopt_inbound was off become routes now, as they
  // would have a moment later.
  void release_inbound() {
    adopt_inbound = true;
    std::vector<std::shared_ptr<Session>> held;
    {
      std::lock_guard lock(held_mutex);
      held.swap(held_inbound);
    }
    for (const auto& session : held) client->admit(session);
  }
  bool holds_inbound() {
    std::lock_guard lock(held_mutex);
    return !held_inbound.empty();
  }
  // The last `slow` request's steps, for a test to note while the gate holds it.
  std::mutex steps_mutex;
  Progress steps;
  void step() {
    std::lock_guard lock(steps_mutex);
    steps.note();
  }
  std::atomic<int> slow_started{0};
  std::atomic<int> slow_finished{0};
  std::atomic<bool> slow_data{false};
  // Whether the sessions peers open become this client's routes too.
  std::atomic<bool> adopt_inbound{true};
  membership::NodeRecord self;
  // Both ends' sessions count here, the client's and the server's.
  std::shared_ptr<TransportTraffic> traffic = std::make_shared<TransportTraffic>();
  std::unique_ptr<Server> server;
  std::unique_ptr<Client> client;

  explicit Node(Io& on, ClientOptions tuning = {}, uint32_t capabilities = membership::capabilities_default) : io(on) {
    self.id = identity::NodeId::random();
    self.host = "127.0.0.1";
    self.capabilities = capabilities;
    // A test that reads the log sets it in the tuning; the rest want none.
    if (!tuning.log) tuning.log = std::make_shared<status::NullSink>();
    const auto key = cluster_key(io.crypto.suite());
    ServerOptions server_options;
    server_options.time = &real_time;
    server_options.credentials = key;
    server_options.local = [this] { return self; };
    server_options.routes = table();
    server_options.traffic = traffic;
    server_options.log = tuning.log;
    // A node's limits are its own, both ends: the tests set them through the client's options.
    server_options.session_limits = tuning.session_limits;
    server_options.socket = tuning.socket;
    server = std::make_unique<Server>(
        io.context, "127.0.0.1", 0, server_options,
        [this](const membership::NodeRecord& peer, FrameType, const Message& request, Answer& answer) {
          if (request.type == message::dial_request) {
            ++dial_requests_heard;
            return ignore_dial_requests ? Handled::processed() : client->handle_dial_request(peer, request);
          }
          if (request.type == slow) {
            std::lock_guard lock(steps_mutex);
            steps = answer.progress();
            ++slow_started;
          }
          if (request.type == slow || request.type == hurried || request.type == noticed || (request.type == put_object && hold_data)) gate.enter_and_wait();
          if (request.type == slow) ++slow_finished;
          if (request.type == put_object && slow_data) std::this_thread::sleep_for(300ms);
          if (request.type == put_object && on_put) on_put(request.payload.size());
          if (request.type == sluggish_throw && throw_on_news) throw std::runtime_error("the handler broke");
          if (request.type == sluggish) std::this_thread::sleep_for(300ms);
          if (request.type == news) ++heard;
          if (request.type == message::ping && hang_pings.fetch_sub(1) > 0) gate.enter_and_wait();
          if (request.type == message::ping && refuse_pings.fetch_sub(1) > 0) return Handled::processed({news, {}, {}});
          return Handled::processed({message::ok, request.payload, {}});
        },
        [this](const std::shared_ptr<Session>& session) {
          if (adopt_inbound) {
            client->admit(session);
          } else {
            std::lock_guard lock(held_mutex);
            held_inbound.push_back(session);
          }
        });
    ClientOptions options = std::move(tuning);
    // A test that steps time sets it in the tuning; the rest run on real time.
    if (!options.time) options.time = &real_time;
    options.credentials = key;
    options.local = [this] { return self; };
    options.routes = table();
    options.traffic = traffic;
    options.inbound.request = [this](std::shared_ptr<const membership::NodeRecord> peer, Frame frame, Reply reply) {
      server->scheduler().submit(peer, std::move(frame), std::move(reply));
    };
    client = std::make_unique<Client>(io.context, std::move(options));
    server->start();
    self.port = server->bound_port();
    client->start();
  }
  ~Node() {
    gate.open();
    client->stop();
    server->stop();
  }
  Endpoint endpoint() const { return {self.host, self.port}; }
};

CallOutcome call(Node& from, const membership::NodeRecord& to, MessageType type = message::members, FrameType frame = FrameType::control, Bytes payload = {}) {
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto future = done->get_future();
  from.client->call(to, type, std::move(payload), frame, from.io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  if (future.wait_for(10s) != std::future_status::ready) return {std::nullopt, "test timed out", {}};
  return future.get();
}

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds bound = 5s) {
  for (int spin = 0; spin < bound / 5ms; ++spin) {
    if (condition()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

TEST(Client, NeedsALog) {
  Io io;
  ClientOptions without;
  without.time = &real_time;
  try {
    Client client(io.context, without);
    FAIL() << "taken";
  } catch (const std::invalid_argument& refused) {
    EXPECT_NE(std::string(refused.what()).find("ClientOptions::log"), std::string::npos) << refused.what();
  }
}

// a's writes of a frame class, for a stepper. a records a write's progress when
// the write completes, which can be after b holds the request, and releases this
// count after the record: time steps for a held call only once the count has
// passed what it was before the call. Taken before the call; `earlier` when a call
// of the class came first, whose own write may be counted late.
struct Writes {
  const std::atomic<uint64_t>& out;
  uint64_t before = 0;
  Writes(Node& from, FrameType frame, bool earlier) : out(from.traffic->out_bytes[static_cast<size_t>(frame)]) {
    if (earlier) eventually([&] { return out.load(std::memory_order_acquire) > 0; });
    before = out.load(std::memory_order_acquire);
  }
  void recorded() const {
    eventually([&] { return out.load(std::memory_order_acquire) > before; });
  }
};

TEST(Client, DialsALaneOnDemandAndReusesIt) {
  Io io;
  Node a(io), b(io);
  for (int i = 0; i < 5; ++i) {
    const auto outcome = call(a, b.self);
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->type, message::ok);
  }
  EXPECT_EQ(a.client->stats().dials, 1u);
  EXPECT_EQ(a.client->stats().reused, 4u);
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_FALSE(a.client->has_route(b.self.id, Lane::data));
  EXPECT_EQ(b.server->sessions(), 1u);
}

// The DATA lane is its own session, opened only when DATA work needs it.
TEST(Client, OpensTheDataLaneOnlyWhenDataWorkNeedsIt) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_FALSE(a.client->has_route(b.self.id, Lane::data));
  const auto outcome = call(a, b.self, put_object, FrameType::foreground, Bytes(100000, 7));
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->payload, Bytes(100000, 7));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::data));
  EXPECT_EQ(a.client->stats().dials, 2u);
  EXPECT_TRUE(eventually([&] { return b.server->sessions() == 2; }));
}

// Dialling is expensive: concurrent cold callers for one lane share a dial.
TEST(Client, ConcurrentColdCallersShareOneDial) {
  Io io;
  Node a(io), b(io);
  std::vector<std::shared_ptr<std::promise<CallOutcome>>> done;
  for (int i = 0; i < 24; ++i) {
    done.push_back(std::make_shared<std::promise<CallOutcome>>());
    a.client->call(b.self, put_object, Bytes(1000, 1), FrameType::foreground, io.context.get_executor(),
                   [promise = done.back()](CallOutcome outcome) { promise->set_value(std::move(outcome)); });
  }
  for (auto& promise : done) {
    auto future = promise->get_future();
    ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
    const auto outcome = future.get();
    EXPECT_TRUE(outcome.reply) << outcome.failure;
  }
  EXPECT_EQ(a.client->stats().dials, 1u);
}

// A dial held open: the first CONTROL dial waits in the hook until released, on the
// caller's thread, so a second call is made while it is in flight, every time.
struct HeldDial {
  std::atomic<int> dials{0};
  std::atomic<bool> entered{false};
  std::promise<void> release;
  std::shared_future<void> released = release.get_future().share();
  bool open = false;
  ClientOptions tuning() {
    ClientOptions out;
    out.dial_hook = [this](const Endpoint&, Lane lane) {
      if (lane != Lane::control) return std::string();
      if (dials++ == 0) {
        entered = true;
        (void)released.wait_for(10s);
      }
      return std::string();
    };
    return out;
  }
  void let_go() {
    if (!std::exchange(open, true)) release.set_value();
  }
  ~HeldDial() { let_go(); }
};

// A bootstrap dials an address before it knows the node there; a call by that node's id
// meanwhile joins the dial rather than starting another (a starting node dialled its seed's
// CONTROL lane twice, and while the two ends retired the loser, a call found no route).
TEST(Client, ACallByIdJoinsADialToItsAddressInFlight) {
  Io io;
  HeldDial held;
  Node a(io, held.tuning()), b(io);
  auto by_address = std::async(std::launch::async, [&] {
    auto done = std::make_shared<std::promise<CallOutcome>>();
    auto future = done->get_future();
    a.client->call(b.endpoint(), message::members, {}, FrameType::control, io.context.get_executor(),
                   [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
    return future.wait_for(10s) == std::future_status::ready ? future.get() : CallOutcome{std::nullopt, "test timed out", {}};
  });
  ASSERT_TRUE(eventually([&] { return held.entered.load(); }));
  auto by_id = std::async(std::launch::async, [&] { return call(a, b.self); });
  // The second call has been made before the first goes on: a dial of its own, or joined.
  ASSERT_TRUE(eventually([&] { return held.dials.load() >= 2 || a.client->stats().dials_joined >= 1; }));
  held.let_go();
  const auto first = by_address.get();
  const auto second = by_id.get();
  ASSERT_TRUE(first.reply) << first.failure;
  ASSERT_TRUE(second.reply) << second.failure;
  EXPECT_EQ(held.dials.load(), 1);
  EXPECT_EQ(a.client->stats().dials, 1u);
  EXPECT_EQ(b.server->sessions(), 1u);
}

// A call by id that joined a dial to its address is not placed on another node's session:
// the node at that address is not the one the call named.
TEST(Client, AJoinedCallIsRefusedWhenTheAddressAnswersAsAnotherNode) {
  Io io;
  HeldDial held;
  Node a(io, held.tuning()), b(io);
  auto by_address = std::async(std::launch::async, [&] {
    auto done = std::make_shared<std::promise<CallOutcome>>();
    auto future = done->get_future();
    a.client->call(b.endpoint(), message::members, {}, FrameType::control, io.context.get_executor(),
                   [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
    return future.wait_for(10s) == std::future_status::ready ? future.get() : CallOutcome{std::nullopt, "test timed out", {}};
  });
  ASSERT_TRUE(eventually([&] { return held.entered.load(); }));
  auto impostor = b.self;
  impostor.id = identity::NodeId::random();
  auto by_id = std::async(std::launch::async, [&] { return call(a, impostor); });
  ASSERT_TRUE(eventually([&] { return held.dials.load() >= 2 || a.client->stats().dials_joined >= 1; }));
  held.let_go();
  EXPECT_TRUE(by_address.get().reply);
  const auto second = by_id.get();
  EXPECT_FALSE(second.reply);
  EXPECT_NE(second.failure.find("reached node"), std::string::npos) << second.failure;
  EXPECT_FALSE(a.client->has_route(impostor.id, Lane::control));
}

// A session works both ways: the node that was dialled answers back over it
// and dials nothing.
TEST(Client, CallsBackOverTheSessionThePeerOpened) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(eventually([&] { return b.client->has_route(a.self.id, Lane::control); }));
  const auto outcome = call(b, a.self);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(b.client->stats().dials, 0u);
  EXPECT_EQ(a.server->sessions(), 0u);
}

// Two nodes dialling each other at once settle on one session per lane, the
// lower id's own; the other is retired, so no call on it fails. Forced: neither
// end makes the other's session its route until both have dialled, and a call is
// waiting on each session when they do, first the lower id's end, then the
// higher's, and the other way round. The rule is that both ends keep the same
// one; were each to keep its own dial, each would retire the one the other kept.
TEST(Client, SimultaneousDialsSettleOnTheLowerIdsSession) {
  Io io;
  for (const bool lower_first : {true, false}) {
    SCOPED_TRACE(lower_first ? "the lower id's end first" : "the higher id's end first");
    Node a(io), b(io);
    auto& lower = a.self.id < b.self.id ? a : b;
    auto& higher = a.self.id < b.self.id ? b : a;
    lower.adopt_inbound = false;
    higher.adopt_inbound = false;
    auto from_lower = std::async(std::launch::async, [&] { return call(lower, higher.self, slow); });
    auto from_higher = std::async(std::launch::async, [&] { return call(higher, lower.self, slow); });
    ASSERT_TRUE(lower.gate.wait_for_entries(1));
    ASSERT_TRUE(higher.gate.wait_for_entries(1));
    ASSERT_TRUE(eventually([&] { return lower.holds_inbound() && higher.holds_inbound(); }));
    (lower_first ? lower : higher).release_inbound();
    (lower_first ? higher : lower).release_inbound();
    lower.gate.open();
    higher.gate.open();
    const auto lowers = from_lower.get();
    EXPECT_TRUE(lowers.reply) << lowers.failure;
    const auto highers = from_higher.get();
    EXPECT_TRUE(highers.reply) << highers.failure;
    // Both dialled: the higher id's dial is the one retired.
    EXPECT_TRUE(eventually([&] { return lower.server->sessions() == 0; }));
    EXPECT_EQ(higher.server->sessions(), 1u);
    EXPECT_TRUE(call(lower, higher.self).reply);
    EXPECT_TRUE(call(higher, lower.self).reply);
    EXPECT_EQ(lower.client->stats().dials, 1u);
    EXPECT_EQ(higher.client->stats().dials, 1u);
  }
}

// A session retired off the route table may still hold a call waiting for
// its answer; stopping the client fails that call at once too (found by
// the 0.2.0 sanitizer run: it waited out its deadline).
TEST(Client, StoppingFailsACallOnARetiredSession) {
  Io io;
  Node a(io), b(io);
  auto& higher = a.self.id < b.self.id ? b : a;
  auto& lower = a.self.id < b.self.id ? a : b;
  // The higher id dials and leaves a call blocked at the lower id, which
  // does not take that session as a route of its own.
  lower.adopt_inbound = false;
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto pending = done->get_future();
  higher.client->call(lower.self, slow, {}, FrameType::control, io.context.get_executor(),
                      [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(lower.gate.wait_for_entries(1));
  // So the lower id dials back, and both ends keep its session: the
  // higher's, holding the blocked call, is retired off the route table.
  ASSERT_TRUE(call(lower, higher.self).reply);
  ASSERT_TRUE(eventually([&] { return higher.client->stats().retired > 0; }));
  const auto started = std::chrono::steady_clock::now();
  higher.client->stop();
  ASSERT_EQ(pending.wait_for(3s), std::future_status::ready) << "the call on the retired session outlived stop()";
  EXPECT_FALSE(pending.get().reply);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
}

// The same when the peer retired the session: its notice makes this end's
// session unusable, and the next call that looks for a route drops it from
// the table. The call still waiting on it is stop()'s to fail.
TEST(Client, StoppingFailsACallOnASessionThePeerRetired) {
  Io io;
  std::atomic<bool> retire{false};
  ClientOptions tuning;
  tuning.place_hook = [&](Session& session) {
    if (retire.exchange(false)) session.retire();
  };
  Node a(io), b(io, tuning);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto pending = done->get_future();
  a.client->call(b.self, slow, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  // b retires the session it adopted, which holds a's blocked call, by placing a call on it.
  retire = true;
  auto back = std::async(std::launch::async, [&] { return call(b, a.self); });
  ASSERT_TRUE(eventually([&] { return !a.client->has_route(b.self.id, Lane::control); }));
  // a's next call drops the retired session from its table and dials again.
  EXPECT_TRUE(call(a, b.self).reply);
  const auto started = std::chrono::steady_clock::now();
  a.client->stop();
  ASSERT_EQ(pending.wait_for(3s), std::future_status::ready) << "the call on the peer-retired session outlived stop()";
  EXPECT_FALSE(pending.get().reply);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
  b.gate.open();
  (void)back.get();
}

// A part's steps are its own and the whole's; the whole's own are not the part's.
TEST(Progress, APartsStepsAreAlsoTheWholes) {
  const auto whole = net::Progress::counted();
  const auto one = net::Progress::counted_under(whole);
  const auto two = net::Progress::counted_under(whole);
  one.note();
  one.note();
  two.note();
  whole.note();
  EXPECT_EQ(one.count(), 2u);
  EXPECT_EQ(two.count(), 1u);
  EXPECT_EQ(whole.count(), 4u);
  // Under one that counts nothing, it still counts its own.
  const auto alone = net::Progress::counted_under(net::Progress());
  alone.note();
  EXPECT_EQ(alone.count(), 1u);
}

// A call that makes no progress for the lane's deadline fails, transiently,
// for the caller to retry; one that is slow but inside it is untouched; zero
// means no deadline.
TEST(Client, ACallWithNoProgressFailsAtTheLanesDeadline) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 300ms;
  // The peer's handler blocks and notes nothing, so its hold is silence though its session lives (0.16.0).
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto started = std::chrono::steady_clock::now();
  const auto stalled = call(a, b.self, slow);
  const auto took = std::chrono::steady_clock::now() - started;
  EXPECT_FALSE(stalled.reply);
  EXPECT_NE(stalled.failure.find("cancelled for retry"), std::string::npos) << stalled.failure;
  EXPECT_NE(stalled.failure.find("test/slow"), std::string::npos) << stalled.failure;
  EXPECT_GE(took, 300ms);
  EXPECT_LT(took, 3s);
  b.gate.open();
  ASSERT_TRUE(call(a, b.self).reply);
}

// Option A (0.16.0): a peer whose handler notes its steps reports them, so the call is not counted silent while the
// peer's work moves, however long past the lane's deadline that runs.
TEST(Client, ACallHeldByAPeerWhoseWorkMovesIsNotCut) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 300ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  auto opener = std::async(std::launch::async, [&] {
    if (!b.gate.wait_for_entries(1)) return;
    // Held for over three times the lane's deadline, a step done every 50 ms, then answered.
    for (int i = 0; i < 20; ++i) {
      std::this_thread::sleep_for(50ms);
      b.step();
    }
    b.gate.open();
  });
  const auto held = call(a, b.self, slow);
  opener.get();
  EXPECT_TRUE(held.reply) << held.failure;
}

TEST(Client, NoDeadlineWhenTheLanesIsZero) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  std::thread opener([&] {
    b.gate.wait_for_entries(1);
    std::this_thread::sleep_for(500ms);
    b.gate.open();
  });
  const auto outcome = call(a, b.self, slow);
  opener.join();
  EXPECT_TRUE(outcome.reply) << outcome.failure;
}

// A dial that reaches another node than the one meant is refused.
TEST(Client, ADialAnsweredByAnotherNodeIsRefused) {
  Io io;
  Node a(io), b(io);
  auto impostor = b.self;
  impostor.id = identity::NodeId::random();
  const auto outcome = call(a, impostor);
  EXPECT_FALSE(outcome.reply);
  EXPECT_FALSE(outcome.failure.empty());
  EXPECT_FALSE(a.client->has_route(impostor.id, Lane::control));
}

TEST(Client, ADialToNothingFailsWithTheReason) {
  Io io;
  Node a(io);
  membership::NodeRecord nobody;
  nobody.id = identity::NodeId::random();
  nobody.host = "127.0.0.1";
  {
    Node gone(io);
    nobody.port = gone.self.port;
  }
  const auto outcome = call(a, nobody);
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("dial"), std::string::npos) << outcome.failure;
}

// A probe proves a node can be dialled and is who it says; it leaves no
// route behind.
TEST(Client, AProbeDialAuthenticatesAndLeavesNoRoute) {
  Io io;
  Node a(io), b(io);
  auto probe = [&](const identity::NodeId& expected) {
    std::promise<std::string> done;
    a.client->probe(b.endpoint(), expected, io.context.get_executor(), [&](std::string error) { done.set_value(std::move(error)); });
    return done.get_future().get();
  };
  EXPECT_EQ(probe(b.self.id), "");
  EXPECT_NE(probe(identity::NodeId::random()), "");
  EXPECT_FALSE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_EQ(b.server->sessions(), 0u);
}

// Stopping fails every pending call at once, so nothing waits on a peer
// through shutdown, and admits no new one.
TEST(Client, StoppingFailsPendingCallsAtOnceAndRefusesNewOnes) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto future = done->get_future();
  a.client->call(b.self, slow, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  a.client->stop();
  ASSERT_EQ(future.wait_for(2s), std::future_status::ready);
  EXPECT_FALSE(future.get().reply);
  const auto refused = call(a, b.self);
  EXPECT_FALSE(refused.reply);
  EXPECT_NE(refused.failure.find("stopped"), std::string::npos) << refused.failure;
}

// The round trip is smoothed from pings alone, so slow handlers and large
// payloads never distort it.
TEST(Health, TheRoundTripComesFromPingsNotFromSlowReplies) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 50ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  for (int i = 0; i < 3; ++i) ASSERT_TRUE(call(a, b.self, sluggish).reply);
  ASSERT_TRUE(eventually([&] { return a.client->peer_latency(b.self.id).has_value(); }));
  EXPECT_LT(*a.client->peer_latency(b.self.id), 150ms);
}

// A ping that hangs is abandoned after a third of the liveness budget and
// retried; the peer keeps its route.
TEST(Health, AHungPingIsRetriedInsideTheLivenessBudget) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 900ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1;
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  ASSERT_TRUE(eventually([&] { return a.client->peer_latency(b.self.id).has_value(); }));
  std::this_thread::sleep_for(1200ms);
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_EQ(b.server->sessions(), 1u);
}

// A peer that answers no ping for the liveness budget loses its route.
TEST(Health, APeerThatStopsAnsweringLosesItsRoute) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 600ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  EXPECT_TRUE(eventually([&] { return !a.client->has_route(b.self.id, Lane::control); }));
  EXPECT_TRUE(eventually([&] { return b.server->sessions() == 0; }));
}

// The health loop's decisions read the injected time: with a real clock these
// budgets would take an hour.
TEST(Health, TheHeartbeatFollowsTheInjectedTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_FALSE(a.client->peer_latency(b.self.id).has_value());
  time.advance(1h);
  EXPECT_TRUE(eventually([&] { return a.client->peer_latency(b.self.id).has_value(); }));
}

// Liveness on a time of its own (Dagda's ask for 0.11.0): the client's time stepped an hour past
// every budget gives up no link, while the pings, on liveness_time, go on being answered.
TEST(Health, LivenessIsJudgedOnItsOwnTimeWhenGivenOne) {
  Io io;
  test::SteppedTime time;
  const contract::SteadyTimeSource liveness;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.liveness_time = &liveness;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 600ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(eventually([&] { return a.client->peer_latency(b.self.id).has_value(); }));
  time.advance(1h);
  // Several heartbeats and give-ups' worth of real time.
  std::this_thread::sleep_for(1500ms);
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_TRUE(call(a, b.self).reply);
}

TEST(Health, ALivenessBudgetIsSpentInTheInjectedTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  time.advance(1h);
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  // Time standing still spends none of the budget: the probe's bound watches the clock (0.16.0; it
  // read the clock in a loop before), and only a step moves it.
  ASSERT_TRUE(time.await_watchers(1, 10s));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_TRUE(eventually([&] {
    time.advance(5min);
    return !a.client->has_route(b.self.id, Lane::control);
  }));
}

// (g6): a call waiting on a peer that falls silent ends with its route, on the liveness budget, not on the caller's own far
// longer one. The call has no no-progress limit, so only the route's end can end it. The simulated network's transport does
// the same.
TEST(Health, ARouteClosedOnSilenceFailsTheCallsWaitingOnIt) {
  Io io;
  test::SteppedTime liveness;
  ClientOptions tuning;
  tuning.liveness_time = &liveness;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  tuning.control_no_progress = 0ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto waiting = done->get_future();
  a.client->call(b.self, slow, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  EXPECT_EQ(waiting.wait_for(0s), std::future_status::timeout);
  ASSERT_TRUE(eventually([&] {
    liveness.advance(5min);
    return !a.client->has_route(b.self.id, Lane::control);
  }));
  ASSERT_EQ(waiting.wait_for(5s), std::future_status::ready) << "the call outlived its route";
  const auto outcome = waiting.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("peer channel closed: liveness failure"), std::string::npos) << outcome.failure;
}

TEST(Health, StoppingEndsAProbeWaitingOnStoppedTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  time.advance(1h);
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  a.client->stop();
  EXPECT_FALSE(a.client->has_route(b.self.id, Lane::control));
}

// The watchdog decides by the injected time too, though a timer wakes it.
TEST(Client, TheNoProgressDeadlineFollowsTheInjectedTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 2h;
  tuning.dead_after = 6h;
  tuning.control_no_progress = 1h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  // The write's own progress is recorded when it completes, which can be after
  // b has the request: step only once a's count of it has risen. The first
  // call's write may itself be counted late, so that is waited for first. The
  // count is a's whole control class, and nothing else of a's writes on it
  // here: its probes follow the stepped time, which stands still until the
  // stepper moves it, and nothing retires.
  const auto& out = a.traffic->out_bytes[static_cast<size_t>(FrameType::control)];
  ASSERT_TRUE(eventually([&] { return out.load(std::memory_order_acquire) > 0; }));
  const auto sent = out.load(std::memory_order_acquire);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    eventually([&] { return out.load(std::memory_order_acquire) > sent; });
    time.advance(1h);
  });
  const auto stalled = call(a, b.self, slow);
  stepper.join();
  EXPECT_FALSE(stalled.reply);
  EXPECT_NE(stalled.failure.find("cancelled for retry"), std::string::npos) << stalled.failure;
}

// A slow call outlives the liveness budget while pings answer: health asks of
// the peer, not of the call, on either lane.
TEST(Health, ASlowCallOutlivesTheLivenessBudgetWhilePingsAnswer) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 50ms;
  tuning.dead_after = 300ms;
  Node a(io, tuning), b(io);
  b.hold_data = true;
  ASSERT_TRUE(call(a, b.self).reply);
  std::thread opener([&] {
    b.gate.wait_for_entries(2);
    std::this_thread::sleep_for(1s);
    b.gate.open();
  });
  auto data = std::async(std::launch::async, [&] { return call(a, b.self, put_object, FrameType::foreground, Bytes(100, 1)); });
  const auto control = call(a, b.self, slow);
  EXPECT_TRUE(control.reply) << control.failure;
  const auto bulk = data.get();
  EXPECT_TRUE(bulk.reply) << bulk.failure;
  opener.join();
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::data));
}

// Every hung ping is given up on at a third of the budget and sent again, so a
// peer gets three chances before its route goes.
TEST(Health, EveryHungPingIsRetriedAtAThirdOfTheBudget) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 200ms;
  tuning.dead_after = 900ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 100000;
  const auto before = a.client->stats().pings;
  ASSERT_TRUE(eventually([&] { return !a.client->has_route(b.self.id, Lane::control); }));
  EXPECT_GE(a.client->stats().pings, before + 3);
}

// However late, an answer is proof of life. The first ping is held past its
// give-up and released: the route stays and the peer goes on being measured.
TEST(Health, ALateAnswerKeepsTheRoute) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 900ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1;
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  std::this_thread::sleep_for(400ms);
  b.gate.open();
  ASSERT_TRUE(eventually([&] { return a.client->peer_latency(b.self.id).has_value(); }));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
}

TEST(Client, ASlowCallInsideItsDeadlineSucceeds) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 3s;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto outcome = call(a, b.self, sluggish);
  EXPECT_TRUE(outcome.reply) << outcome.failure;
}

TEST(Client, TheDataLanesDeadlineBindsOnlyDataCalls) {
  Io io;
  ClientOptions tuning;
  tuning.data_no_progress = 100ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_TRUE(call(a, b.self, sluggish).reply);
  b.hold_data = true;
  const auto held = call(a, b.self, put_object, FrameType::foreground, Bytes(100, 1));
  EXPECT_FALSE(held.reply);
  EXPECT_NE(held.failure.find("cancelled for retry"), std::string::npos) << held.failure;
}

TEST(Client, TheControlLanesDeadlineBindsOnlyControlCalls) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 100ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.slow_data = true;
  EXPECT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(100, 1)).reply);
  EXPECT_FALSE(call(a, b.self, sluggish).reply);
}

// One call's watch beats its type's and its lane's, both ways.
TEST(Client, ACallsOwnWatchReplacesItsTypesAndItsLanes) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 100ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto watched = [&](MessageType type, CallWatch watch) {
    std::promise<CallOutcome> done;
    auto future = done.get_future();
    a.client->call(b.self, type, {}, FrameType::control, io.context.get_executor(), [&](CallOutcome outcome) { done.set_value(std::move(outcome)); }, watch);
    return future.get();
  };
  // Off: the lane's 100 ms does not apply to a 300 ms call.
  EXPECT_TRUE(watched(sluggish, {0ms, std::nullopt}).reply);
  // Longer: a type with its own 100 ms, held 500 ms, given 5 s for this call.
  std::thread opener([&] {
    b.gate.wait_for_entries(1);
    std::this_thread::sleep_for(500ms);
    b.gate.open();
  });
  EXPECT_TRUE(watched(hurried, {5s, std::nullopt}).reply);
  opener.join();
}

// Work a closed session left in the queue is not started, as its asker has gone;
// work already running finishes, and its reply goes nowhere.
TEST(Server, AClosedSessionsQueuedWorkIsNotStartedAndItsRunningWorkFinishes) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto ask = [&] { a.client->call(b.self, slow, Bytes(10, 1), FrameType::control, io.context.get_executor(), [](CallOutcome) {}); };
  ask();
  ask();
  ASSERT_TRUE(b.gate.wait_for_entries(2));  // both control workers
  ask();
  ASSERT_TRUE(eventually([&] { return b.server->work_stats().control_pending_bytes >= 10; }));
  a.client->stop();
  ASSERT_TRUE(eventually([&] { return b.server->sessions() == 0; }));
  b.gate.open();
  ASSERT_TRUE(eventually([&] { return b.server->work_stats().control_pending_bytes == 0 && b.slow_finished == 2; }));
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(b.slow_started.load(), 2);
  EXPECT_EQ(b.slow_finished.load(), 2);
  // The server is none the worse.
  Node c(io);
  EXPECT_TRUE(call(c, b.self).reply);
}

// The transport under Macha's load: 32 MiB in 4 KiB frames, nothing else waiting
// for it. A later foreground call reaches the handler first, a promoted small call
// overtakes on both sides, and a cancel leaves the session up with no new dial.
TEST(Client, ALargeTransferIsOvertakenCancelledAndPromotedEndToEnd) {
  constexpr size_t big = 32 * 1024 * 1024;
  Io io;
  ClientOptions tuning;
  tuning.max_frame = 4096;
  Node a(io, tuning), b(io);
  std::mutex mutex;
  std::vector<size_t> arrivals;
  b.on_put = [&](size_t bytes) {
    std::lock_guard lock(mutex);
    arrivals.push_back(bytes);
  };
  const auto put = [&](size_t bytes, FrameType frame, std::promise<CallOutcome>& done) {
    return a.client->call(b.self, put_object, Bytes(bytes, 7), frame, io.context.get_executor(),
                          [&done](CallOutcome outcome) { done.set_value(std::move(outcome)); });
  };
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  arrivals.clear();
  const auto dials = a.client->stats().dials;
  {
    std::promise<CallOutcome> large, small;
    (void)put(big, FrameType::speculative, large);
    (void)put(100, FrameType::foreground, small);
    auto small_done = small.get_future();
    auto large_done = large.get_future();
    ASSERT_EQ(small_done.wait_for(60s), std::future_status::ready);
    EXPECT_TRUE(small_done.get().reply);
    ASSERT_EQ(large_done.wait_for(120s), std::future_status::ready);
    const auto outcome = large_done.get();
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload.size(), big);
    std::lock_guard lock(mutex);
    ASSERT_EQ(arrivals.size(), 2u);
    EXPECT_EQ(arrivals[0], 100u);
    EXPECT_EQ(arrivals[1], big);
    arrivals.clear();
  }
  {
    std::promise<CallOutcome> large, small;
    (void)put(big, FrameType::speculative, large);
    auto promoted = put(100, FrameType::speculative, small);
    promoted->promote(FrameType::foreground);
    auto small_done = small.get_future();
    auto large_done = large.get_future();
    ASSERT_EQ(small_done.wait_for(60s), std::future_status::ready);
    EXPECT_TRUE(small_done.get().reply);
    ASSERT_EQ(large_done.wait_for(120s), std::future_status::ready);
    EXPECT_TRUE(large_done.get().reply);
    std::lock_guard lock(mutex);
    ASSERT_EQ(arrivals.size(), 2u);
    EXPECT_EQ(arrivals[0], 100u);
  }
  {
    std::promise<CallOutcome> large;
    auto handle = put(big, FrameType::speculative, large);
    handle->cancel();
    auto large_done = large.get_future();
    ASSERT_EQ(large_done.wait_for(60s), std::future_status::ready);
    EXPECT_FALSE(large_done.get().reply);
  }
  EXPECT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  EXPECT_EQ(a.client->stats().dials, dials);
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::data));
}

TEST(Client, AFastCallPassesAHeldOneOnASession) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  auto held = std::async(std::launch::async, [&] { return call(a, b.self, slow); });
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  EXPECT_TRUE(call(a, b.self).reply);
  EXPECT_TRUE(call(a, b.self, message::ping).reply);
  b.gate.open();
  EXPECT_TRUE(held.get().reply);
}

TEST(Client, ALargeReplyLeavesTheSessionReusable) {
  constexpr size_t large = 4 * 1024 * 1024 + 36;
  Io io;
  Node a(io), b(io);
  for (int i = 0; i < 2; ++i) {
    const auto outcome = call(a, b.self, put_object, FrameType::foreground, Bytes(large, static_cast<uint8_t>(i + 1)));
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, Bytes(large, static_cast<uint8_t>(i + 1)));
  }
  EXPECT_EQ(a.client->stats().dials, 1u);
}

TEST(Client, TheDialledNodeReusesTheDataLane) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  ASSERT_TRUE(eventually([&] { return b.client->has_route(a.self.id, Lane::data); }));
  const auto outcome = call(b, a.self, put_object, FrameType::foreground, Bytes(10, 2));
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(b.client->stats().dials, 0u);
}

TEST(Client, ASecondNameForOnePeerEndsInOneRoute) {
  Io io;
  Node a(io), b(io);
  const auto by = [&](const std::string& host) {
    std::promise<CallOutcome> done;
    auto future = done.get_future();
    (void)a.client->call(Endpoint{host, b.self.port}, message::members, {}, FrameType::control, io.context.get_executor(),
                         [&](CallOutcome outcome) { done.set_value(std::move(outcome)); });
    return future.get();
  };
  const auto numeric = by("127.0.0.1");
  ASSERT_TRUE(numeric.reply) << numeric.failure;
  const auto alias = by("localhost");
  ASSERT_TRUE(alias.reply) << alias.failure;
  EXPECT_TRUE(eventually([&] { return b.server->sessions() == 1; }));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
}

// Accepted, then silence: a shared dial ends at the connect timeout, for every
// caller sharing it.
TEST(Client, ASharedDialToASilentListenerEndsWithinTheConnectTimeout) {
  Io io;
  ClientOptions tuning;
  tuning.connect_timeout = 200ms;
  Node a(io, tuning);
  asio::ip::tcp::acceptor silent(io.context, {asio::ip::address_v4::loopback(), 0});
  asio::ip::tcp::socket held(io.context);
  silent.async_accept(held, [](const boost::system::error_code&) {});
  membership::NodeRecord quiet;
  quiet.id = identity::NodeId::random();
  quiet.host = "127.0.0.1";
  quiet.port = silent.local_endpoint().port();
  const auto started = std::chrono::steady_clock::now();
  auto first = std::async(std::launch::async, [&] { return call(a, quiet); });
  auto second = std::async(std::launch::async, [&] { return call(a, quiet); });
  EXPECT_FALSE(first.get().reply);
  EXPECT_FALSE(second.get().reply);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 8s);
  EXPECT_EQ(a.client->stats().dials, 1u);
}

TEST(Broadcast, BestEffortAndNotifyTakeBothRouteDirections) {
  Io io;
  Node a(io), b(io), c(io);
  ASSERT_TRUE(call(b, a.self).reply);
  ASSERT_TRUE(call(a, c.self).reply);
  ASSERT_TRUE(eventually([&] { return a.client->has_route(b.self.id, Lane::control); }));
  for (const auto frame : {FrameType::speculative, FrameType::control}) {
    b.heard = 0;
    c.heard = 0;
    EXPECT_EQ(a.client->broadcast_best_effort({news, {}, {}}, frame), 2u);
    EXPECT_TRUE(eventually([&] { return b.heard == 1 && c.heard == 1; }));
    EXPECT_EQ(a.client->broadcast_notify({news, {}, {}}, frame), 2u);
    EXPECT_TRUE(eventually([&] { return b.heard == 2 && c.heard == 2; }));
  }
}

TEST(Broadcast, AKnownPeerWithNoRouteIsNotDialled) {
  Io io;
  Node a(io), b(io), c(io);
  ASSERT_TRUE(call(a, b.self).reply);
  a.client->note_peer(c.self);
  const auto dials = a.client->stats().dials;
  EXPECT_EQ(a.client->broadcast_best_effort({news, {}, {}}, FrameType::speculative), 1u);
  EXPECT_EQ(a.client->stats().dials, dials);
  EXPECT_FALSE(a.client->has_route(c.self.id, Lane::control));
}

TEST(ReverseDial, TheHubUsesARedialledLaneWithoutAsking) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 50ms;
  Node site(io, tuning, 0), hub(io);
  site.client->set_maintained_peers([&] { return std::vector<membership::NodeRecord>{hub.self}; });
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::data); }));
  const auto outcome = call(hub, site.self, put_object, FrameType::foreground, Bytes(10, 3));
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(hub.client->stats().dial_requests_sent, 0u);
}

// Finds this process's sockets connected to `port`, without a hook into the session.
std::vector<int> sockets_connected_to(uint16_t port) {
  std::vector<int> out;
  for (int fd = 3; fd < 4096; ++fd) {
    sockaddr_in peer{};
    socklen_t length = sizeof(peer);
    int type = 0;
    socklen_t type_length = sizeof(type);
    if (::getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_length) != 0 || type != SOCK_STREAM) continue;
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length) == 0 && peer.sin_family == AF_INET && ntohs(peer.sin_port) == port) out.push_back(fd);
  }
  return out;
}

TEST(Client, ItsOwnSocketsKeepAliveWithoutNagle) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  const auto sockets = sockets_connected_to(b.self.port);
  // Both lanes: a dial's own ends are the only sockets whose peer is that port.
  ASSERT_GE(sockets.size(), 2u);
  for (const int fd : sockets) {
    int value = 0;
    socklen_t length = sizeof(value);
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &value, &length), 0);
    EXPECT_NE(value, 0);
    ASSERT_EQ(::getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &value, &length), 0);
    EXPECT_NE(value, 0);
  }
}

// A refusal is an answer: the session it came on carries on.
TEST(Server, ASessionOutlivesARefusal) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto dials = a.client->stats().dials;
  b.throw_on_news = true;
  const auto refused = call(a, b.self, sluggish_throw);
  ASSERT_TRUE(refused.reply);
  EXPECT_EQ(refused.reply->type, message::error);
  EXPECT_TRUE(call(a, b.self).reply);
  EXPECT_EQ(a.client->stats().dials, dials);
  EXPECT_EQ(b.server->sessions(), 1u);
}

// A peer that authenticated and stopped reading backs up: broadcasts skip it and
// reach the others, without waiting.
TEST(Broadcast, ABackedUpPeerIsSkippedWithoutWaiting) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  asio::ip::tcp::acceptor listener(io.context, {asio::ip::address_v4::loopback(), 0});
  membership::NodeRecord silent;
  silent.id = identity::NodeId::random();
  silent.host = "127.0.0.1";
  silent.port = listener.local_endpoint().port();
  auto held = std::make_shared<Session::Socket>(io.context);
  std::promise<void> shaken;
  listener.async_accept([&, held](const boost::system::error_code&, asio::ip::tcp::socket tcp) {
    *held = Session::Socket(io.context, Session::Socket::protocol_type(AF_INET, SOCK_STREAM), tcp.release());
    async_accept_handshake(*held, cluster_key(io.crypto.suite()), silent, 256 * 1024, {"127.0.0.1", 1},
                           [&](std::exception_ptr, Established) { shaken.set_value(); });
  });
  // 32 MiB to a peer that reads nothing: more than the socket's buffers hold.
  (void)a.client->call(silent, slow, Bytes(32 * 1024 * 1024, 1), FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_EQ(shaken.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(eventually([&] { return a.client->has_route(silent.id, Lane::control); }));
  const auto started = std::chrono::steady_clock::now();
  EXPECT_EQ(a.client->broadcast_best_effort({news, {}, {}}, FrameType::speculative), 1u);
  EXPECT_EQ(a.client->broadcast_notify({news, {}, {}}, FrameType::speculative), 1u);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 2s);
  EXPECT_TRUE(eventually([&] { return b.heard == 2; }));
}

// A simultaneous connect: the lower id keeps its own dial and retires the other, so
// the higher id's call can find its dial retired before the peer's session is its
// route. Forced here, as Macha's case forces it: the call waits for that session,
// and does not dial again.
TEST(Client, ACallOnADialRetiredBeforePlacementWaitsForThePeer) {
  Io io;
  std::atomic<bool> retire{false};
  ClientOptions tuning;
  tuning.place_hook = [&](Session& session) {
    if (retire.exchange(false)) session.retire();
  };
  // Decide which of two is the higher id before tuning goes to it.
  Node a(io, tuning), b(io, tuning);
  auto& low = a.self.id < b.self.id ? a : b;
  auto& high = a.self.id < b.self.id ? b : a;
  high.adopt_inbound = false;
  ASSERT_TRUE(call(low, high.self).reply);
  ASSERT_FALSE(high.client->has_route(low.self.id, Lane::control));
  retire = true;
  auto outcome = std::async(std::launch::async, [&] { return call(high, low.self); });
  ASSERT_TRUE(eventually([&] { return !retire.load(); }));
  // It waits: nothing answers while the peer's session is held.
  EXPECT_EQ(outcome.wait_for(200ms), std::future_status::timeout);
  EXPECT_EQ(high.client->stats().dials, 1u);
  high.release_inbound();
  const auto answered = outcome.get();
  EXPECT_TRUE(answered.reply) << answered.failure;
  EXPECT_EQ(high.client->stats().dials, 1u);
}

// With no session ever coming, the wait ends at the connect timeout and says why.
TEST(Client, AWaitForThePeersSessionIsBounded) {
  Io io;
  std::atomic<bool> retire{false};
  ClientOptions tuning;
  tuning.connect_timeout = 200ms;
  tuning.place_hook = [&](Session& session) {
    if (retire.exchange(false)) session.retire();
  };
  Node a(io, tuning), b(io);
  a.adopt_inbound = false;
  b.adopt_inbound = false;
  retire = true;
  const auto outcome = call(a, b.self);
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("did not arrive"), std::string::npos) << outcome.failure;
  EXPECT_EQ(a.client->stats().dials, 1u);
}

// How many times a call is routed again is the caller's (0.13.0, the audit): with none, a call
// refused by a session retiring under it fails at once, saying so, and nothing waits or dials.
TEST(Client, ACallIsRoutedAgainNoMoreThanItsOptionsSay) {
  Io io;
  std::atomic<bool> retire{false};
  ClientOptions tuning;
  tuning.max_reroutes = 0;
  tuning.place_hook = [&](Session& session) {
    if (retire.exchange(false)) session.retire();
  };
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  retire = true;
  const auto outcome = call(a, b.self);
  EXPECT_FALSE(outcome.reply);
  // Both ends retired, the session may already have closed (0.13.0): either refusal is the one met.
  EXPECT_TRUE(outcome.failure == "peer channel is retiring" || outcome.failure == "peer channel is closed") << outcome.failure;
  EXPECT_EQ(a.client->stats().dials, 1u);
}

// The peer's session becomes the higher id's route while its own dial is under way: once when the
// dial is made and has not yet taken its place, and once when it has, with the call about to be
// written on it. The call comes through on the peer's session, with no second dial, and the pair
// settles, the higher id having retired its own dial itself. The rules are that a dial taking its
// place looks for the peer's session too (else only the peer's retiring it settles the pair, and the
// higher id counts no retirement), and that a call refused by a session retiring under it is routed
// again.
TEST(Client, ACallInASimultaneousConnectComesThrough) {
  for (const bool placed : {false, true}) {
    SCOPED_TRACE(placed ? "the call about to be written" : "the dial not yet in its place");
    Io io;
    std::atomic<bool> meet{false};
    std::function<void()> meeting;
    ClientOptions tuning;
    if (placed)
      tuning.place_hook = [&](Session&) {
        if (meet.exchange(false)) meeting();
      };
    else
      tuning.established = [&](const Established&) {
        if (meet.exchange(false)) meeting();
      };
    Node first(io, tuning), second(io, tuning);
    auto& low = first.self.id < second.self.id ? first : second;
    auto& high = first.self.id < second.self.id ? second : first;
    high.adopt_inbound = false;
    ASSERT_TRUE(call(low, high.self).reply);
    ASSERT_TRUE(eventually([&] { return high.holds_inbound(); }));
    ASSERT_FALSE(high.client->has_route(low.self.id, Lane::control));
    meeting = [&] { high.release_inbound(); };
    meet = true;
    const auto answered = call(high, low.self);
    EXPECT_FALSE(meet.load());
    EXPECT_TRUE(answered.reply) << answered.failure;
    EXPECT_TRUE(high.client->has_route(low.self.id, Lane::control));
    EXPECT_TRUE(call(high, low.self).reply);
    EXPECT_TRUE(call(low, high.self).reply);
    EXPECT_EQ(high.client->stats().dials, 1u);
    EXPECT_EQ(low.client->stats().dials, 1u);
    EXPECT_EQ(high.client->stats().retired, 1u);
    EXPECT_TRUE(eventually([&] { return low.server->sessions() == 0; }));
    EXPECT_EQ(high.server->sessions(), 1u);
  }
}

// The transport's own counts, as Status reports them: a dial counts once its peer's
// identity is checked, and a route is canonical whichever end dialled it.
TEST(Client, CountsTheConnectionsItMakesReusesAndHolds) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_EQ(a.client->stats().connections_created, 1u);
  EXPECT_GE(a.client->stats().reused, 1u);
  EXPECT_EQ(a.client->stats().canonical_connections, 1u);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  EXPECT_EQ(a.client->stats().connections_created, 2u);
  EXPECT_EQ(a.client->stats().canonical_connections, 2u);
  EXPECT_EQ(b.client->stats().connections_created, 0u);
  EXPECT_TRUE(eventually([&] { return b.client->stats().canonical_connections == 2; }));
  // Another node answers where this one was meant: no connection is kept or counted.
  Node c(io);
  auto wrong = c.self;
  wrong.id = identity::NodeId::random();
  EXPECT_FALSE(call(a, wrong).reply);
  EXPECT_EQ(a.client->stats().connections_created, 2u);
}

// The journal: Macha's lines at Macha's levels, through the node's sink.
TEST(Journal, EachEndLogsItsConnectionAtInfo) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  Node a(io, tuning), b(io, tuning);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_EQ(log->count(status::LogLevel::info, "node connection outbound peer=" + to_string(b.self.id).substr(0, 12) + " lane=control endpoint=127.0.0.1:"),
            1u);
  EXPECT_TRUE(eventually([&] {
    return log->count(status::LogLevel::info,
                      "node connection inbound peer=" + to_string(a.self.id).substr(0, 12) + " lane=control remote=127.0.0.1 advertised=127.0.0.1:") == 1;
  }));
}

// A call's dial failure goes to the caller, not the journal, as Macha's does.
// Only lane maintenance says so: net.cpp:2775.
TEST(Journal, ADialFailureIsADebugLine) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.dial_hook = [](const Endpoint&, Lane) { return std::string("link is down"); };
  Node a(io, tuning), b(io);
  const auto outcome = call(a, b.self);
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("link is down"), std::string::npos) << outcome.failure;
  EXPECT_EQ(log->count(status::LogLevel::debug, "link is down"), 0u);
}

TEST(Journal, ALivenessFailureIsADebugLine) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 600ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, " liveness failure: ") >= 1; }));
}

TEST(Journal, AStallIsNoticedAgainEachPeriodAndACancelSaysSo) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  tuning.control_stall_notice = 1h;
  tuning.control_no_progress = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const Writes writes(a, FrameType::control, true);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    EXPECT_EQ(log->count(status::LogLevel::debug, "RPC stalled"), 0u);
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC stalled") == 1; }));
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC stalled") == 2; }));
    time.advance(1h);
  });
  const auto stalled = call(a, b.self, slow);
  stepper.join();
  EXPECT_FALSE(stalled.reply);
  EXPECT_EQ(log->count(status::LogLevel::debug, "(control) peer=" + to_string(b.self.id).substr(0, 12) + " message=test/slow age_ms="), 3u);
  EXPECT_EQ(log->count(status::LogLevel::debug, "RPC made no progress for 10800000 ms"), 1u);
  EXPECT_EQ(log->count(status::LogLevel::debug, "cancelled for retry"), 1u);
}

// A notice's next period is counted from the quiet it measured, not from when it books the wait: time that moves
// while the notice is said is not added to the period. Hosted CI on 106bacc7 lost the second notice when the stepper's
// next hour came in that gap; here the sink moves the hour inside the first notice's own line, so the gap is always
// taken. Break: the re-arm read the time afresh (client.cpp, Watchdog::arm from check()).
TEST(Journal, TimeMovedWhileAStallIsSaidIsNotAddedToTheNextPeriod) {
  struct AdvancingSink final : status::LogSink {
    test::SteppedTime& time;
    test::RecordingSink records;
    std::atomic<bool> moved{false};
    explicit AdvancingSink(test::SteppedTime& stepped) : time(stepped) {}
    bool enabled(status::LogLevel) const noexcept override { return true; }
    void write(status::LogLevel level, std::string_view scope, std::string_view message) override {
      records.write(level, scope, message);
      if (message.find("RPC stalled") != std::string_view::npos && !moved.exchange(true)) time.advance(1h);
    }
  };
  Io io;
  test::SteppedTime time;
  auto sink = std::make_shared<AdvancingSink>(time);
  ClientOptions tuning;
  tuning.log = sink;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  tuning.control_stall_notice = 1h;
  tuning.control_no_progress = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const Writes writes(a, FrameType::control, true);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    time.advance(1h);
    // The second hour is moved by the first notice itself: its notice is due with nothing more moved.
    EXPECT_TRUE(eventually([&] { return sink->records.count(status::LogLevel::debug, "RPC stalled") == 2; }))
        << "the time moved while the first notice was said was added to the next period";
    time.advance(1h);
  });
  const auto stalled = call(a, b.self, slow);
  stepper.join();
  EXPECT_FALSE(stalled.reply);
  EXPECT_EQ(sink->records.count(status::LogLevel::debug, "RPC made no progress for 10800000 ms"), 1u);
}

// With no deadline a stall is only noticed: the call stays and may finish.
TEST(Journal, AStallWithNoDeadlineLeavesTheCallToFinish) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  tuning.control_stall_notice = 1h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const Writes writes(a, FrameType::control, true);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "request remains active while peer health is monitored") == 1; }));
    b.gate.open();
  });
  const auto outcome = call(a, b.self, slow);
  stepper.join();
  EXPECT_TRUE(outcome.reply) << outcome.failure;
}

TEST(Journal, StoppingSaysSoAtDebug) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  {
    Node a(io, tuning), b(io);
    ASSERT_TRUE(call(a, b.self).reply);
  }
  for (const auto* line :
       {"shutdown: RpcClient::stop begin", "shutdown: RpcClient::stop complete connections=1", "shutdown: RpcServer::stop begin",
        "shutdown: RPC accept thread joining", "shutdown: RPC accept thread joined", "shutdown: RPC sessions reaping count=", "shutdown: RPC sessions reaped",
        "shutdown: RPC queued requests dropped count=", "shutdown: RPC workers joining", "shutdown: RPC workers joined", "shutdown: RpcServer::stop complete"})
    EXPECT_EQ(log->count(status::LogLevel::debug, line), 1u) << line;
}

TEST(Journal, AFaultingHandlerIsADebugLine) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  Node a(io), b(io, tuning);
  b.throw_on_news = true;
  (void)call(a, b.self, sluggish_throw);
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC handler: the handler broke") == 1; }));
}

// As a server does, each client warns once in its own log, however many peers it dials.
TEST(Journal, EachClientWarnsOnceOfACongestionControlItCannotHave) {
#ifdef TCP_CONGESTION
  Io io;
  Node b(io), c(io);
  for (int node = 0; node < 2; ++node) {
    SCOPED_TRACE("client " + std::to_string(node));
    const auto log = std::make_shared<test::RecordingSink>();
    ClientOptions tuning;
    tuning.log = log;
    tuning.socket.congestion_control = "no-such-one";
    Node a(io, tuning);
    for (const auto* peer : {&b, &c}) {
      const auto outcome = call(a, peer->self);
      ASSERT_TRUE(outcome.reply) << outcome.failure;
    }
    EXPECT_EQ(log->count(status::LogLevel::warn, congestion_control_unavailable(ENOENT, "no-such-one")), 1u);
  }
#else
  GTEST_SKIP() << "no choice of congestion control here";
#endif
}

// Macha's wording.
TEST(Journal, TheCongestionControlWarningNamesTheReason) {
  EXPECT_EQ(congestion_control_unavailable(ENOENT), "peer sockets keep the system congestion control: bbr unavailable (No such file or directory)");
  EXPECT_EQ(congestion_control_unavailable(ENOENT, "cubic"), "peer sockets keep the system congestion control: cubic unavailable (No such file or directory)");
}

// A type may have its own no-progress deadline and stall notice.
TEST(Client, ATypesOwnDeadlineReplacesItsLanes) {
  Io io;
  ClientOptions tuning;
  tuning.control_no_progress = 0ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto stalled = call(a, b.self, hurried);
  EXPECT_FALSE(stalled.reply);
  EXPECT_NE(stalled.failure.find("hurried"), std::string::npos) << stalled.failure;
  EXPECT_NE(stalled.failure.find("cancelled for retry"), std::string::npos) << stalled.failure;
}

membership::NodeRecord unreachable(Io& io) {
  membership::NodeRecord nobody;
  nobody.id = identity::NodeId::random();
  nobody.host = "127.0.0.1";
  Node gone(io);
  nobody.port = gone.self.port;
  return nobody;
}

// Asked to (fail_in_backoff, 0.13.0: off by default), a failed dial is not retried by a call
// until its backoff passes.
TEST(Backoff, AFailedDialWaitsOutItsBackoff) {
  Io io;
  ClientOptions waiting;
  waiting.fail_in_backoff = true;
  Node a(io, waiting);
  const auto nobody = unreachable(io);
  EXPECT_NE(call(a, nobody).failure.find("dial"), std::string::npos);
  const auto refused = call(a, nobody);
  EXPECT_NE(refused.failure.find("backoff"), std::string::npos) << refused.failure;
  EXPECT_EQ(a.client->stats().dials, 1u);
  std::this_thread::sleep_for(300ms);
  EXPECT_NE(call(a, nobody).failure.find("dial"), std::string::npos);
  EXPECT_EQ(a.client->stats().dials, 2u);
}

TEST(Backoff, IsPerPeer) {
  Io io;
  Node a(io), b(io);
  EXPECT_FALSE(call(a, unreachable(io)).reply);
  const auto outcome = call(a, b.self);
  EXPECT_TRUE(outcome.reply) << outcome.failure;
}

// Backoff governs new dials, never a route the peer opened meanwhile.
TEST(Backoff, NeverMasksARouteThePeerOpened) {
  Io io;
  Node a(io), c(io);
  auto stale = c.self;
  stale.port = unreachable(io).port;
  EXPECT_FALSE(call(a, stale).reply);
  ASSERT_TRUE(call(c, a.self).reply);
  ASSERT_TRUE(eventually([&] { return a.client->has_route(c.self.id, Lane::control); }));
  const auto outcome = call(a, stale);
  EXPECT_TRUE(outcome.reply) << outcome.failure;
}

// A broadcast reaches every CONTROL route, whichever end dialled it.
TEST(Broadcast, ReachesEveryControlRouteBothWays) {
  Io io;
  Node a(io), b(io), c(io);
  ASSERT_TRUE(call(b, a.self).reply);
  ASSERT_TRUE(call(a, c.self).reply);
  ASSERT_TRUE(eventually([&] { return a.client->has_route(b.self.id, Lane::control); }));
  EXPECT_EQ(a.client->broadcast({news, {1}, {}}), 2u);
  EXPECT_TRUE(eventually([&] { return b.heard == 1 && c.heard == 1; }));
}

// Best effort skips while the route table is busy rather than wait for it;
// broadcast_notify waits for the table but never for a peer.
TEST(Broadcast, BestEffortSkipsABusyRouteTableAndNotifyWaitsForIt) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  size_t skipped = 99;
  std::future<size_t> waited;
  a.client->hold_routes_for_test([&] {
    std::thread([&] { skipped = a.client->broadcast_best_effort({news, {}, {}}, FrameType::speculative); }).join();
    waited = std::async(std::launch::async, [&] { return a.client->broadcast_notify({news, {}, {}}, FrameType::speculative); });
    EXPECT_EQ(waited.wait_for(100ms), std::future_status::timeout);
  });
  EXPECT_EQ(skipped, 0u);
  EXPECT_EQ(waited.get(), 1u);
  EXPECT_EQ(a.client->broadcast_best_effort({news, {}, {}}, FrameType::speculative), 1u);
  EXPECT_TRUE(eventually([&] { return b.heard == 2; }));
}

// Broadcasts go over the routes there are; none dials.
TEST(Broadcast, NeverDials) {
  Io io;
  Node a(io), b(io);
  EXPECT_EQ(a.client->broadcast({news, {}, {}}), 0u);
  EXPECT_EQ(a.client->broadcast_notify({news, {}, {}}, FrameType::control), 0u);
  EXPECT_EQ(a.client->broadcast_best_effort({news, {}, {}}, FrameType::control), 0u);
  EXPECT_EQ(a.client->stats().dials, 0u);
}

constexpr uint32_t incapable = 0;

// A node that accepts no inbound connection is never dialled: with no
// session of its own to ask over, a call to it fails at once.
TEST(ReverseDial, AnIncapableNodeIsNeverDialled) {
  Io io;
  Node site(io, {}, incapable), hub(io);
  const auto outcome = call(hub, site.self);
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("accepts no inbound connections"), std::string::npos) << outcome.failure;
  EXPECT_EQ(hub.client->stats().dials, 0u);
  EXPECT_EQ(site.server->sessions(), 0u);
}

// CONTROL works both ways over the session the incapable node opened.
TEST(ReverseDial, ControlTravelsBothWaysOverTheIncapableNodesSession) {
  Io io;
  Node site(io, {}, incapable), hub(io);
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  const auto outcome = call(hub, site.self);
  EXPECT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(hub.client->stats().dials, 0u);
}

// A DATA lane to an incapable node is asked for over its CONTROL session
// (dial_request); it dials, and the call goes over the lane it opened.
TEST(ReverseDial, ADataLaneIsAskedForAndDialledBack) {
  Io io;
  Node site(io, {}, incapable), hub(io);
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  const auto outcome = call(hub, site.self, put_object, FrameType::foreground, Bytes(5000, 3));
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->payload, Bytes(5000, 3));
  EXPECT_EQ(hub.client->stats().dials, 0u);
  EXPECT_EQ(hub.client->stats().dial_requests_sent, 1u);
  EXPECT_EQ(site.client->stats().dial_requests_received, 1u);
  EXPECT_TRUE(site.client->has_route(hub.self.id, Lane::data));
}

// The wait for a reverse dial is bounded by the connect timeout.
TEST(ReverseDial, AReverseDialThatNeverComesFailsWithinItsBound) {
  Io io;
  ClientOptions tuning;
  tuning.connect_timeout = 300ms;
  Node site(io, {}, incapable), hub(io, tuning);
  site.ignore_dial_requests = true;
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  const auto started = std::chrono::steady_clock::now();
  const auto outcome = call(hub, site.self, put_object, FrameType::foreground, Bytes(10, 1));
  const auto took = std::chrono::steady_clock::now() - started;
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("did not arrive within 300 ms"), std::string::npos) << outcome.failure;
  EXPECT_GE(took, 300ms);
  EXPECT_LT(took, 2s);
}

// An incapable node keeps both lanes dialled to every maintained peer, and
// redials a lane that is lost without being asked.
TEST(ReverseDial, AnIncapableNodeKeepsBothLanesToItsMaintainedPeers) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 100ms;
  Node hub(io), site(io, tuning, incapable);
  site.client->set_maintained_peers([&] { return std::vector<membership::NodeRecord>{hub.self}; });
  EXPECT_TRUE(eventually([&] { return site.client->has_route(hub.self.id, Lane::control) && site.client->has_route(hub.self.id, Lane::data); }));
  EXPECT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::data); }));
  site.client->close_route(hub.self.id, Lane::data, "severed by the test");
  EXPECT_FALSE(site.client->has_route(hub.self.id, Lane::data));
  EXPECT_TRUE(eventually([&] { return site.client->has_route(hub.self.id, Lane::data); }));
  EXPECT_GE(site.client->stats().dials, 3u);
}

// A capable node needs no maintenance: peers reach it.
TEST(ReverseDial, ACapableNodeMaintainsNothing) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 50ms;
  Node hub(io), other(io, tuning);
  other.client->set_maintained_peers([&] { return std::vector<membership::NodeRecord>{hub.self}; });
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(other.client->stats().dials, 0u);
}

// The node is told of each session this client dials, with the peer's
// record, as of each session a peer opens: both are direct observations.
TEST(Client, TellsTheNodeOfEachSessionItDials) {
  Io io;
  std::mutex mutex;
  std::vector<identity::NodeId> seen;
  ClientOptions tuning;
  tuning.established = [&](const Established& session) {
    std::lock_guard lock(mutex);
    seen.push_back(session.peer.id);
  };
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  std::lock_guard lock(mutex);
  EXPECT_EQ(seen, (std::vector<identity::NodeId>{b.self.id, b.self.id}));
}

// An identity reset closes the routes it covers and forgets the address's
// node, so the next call dials afresh and checks who answers.
TEST(Client, AnIdentityResetClosesTheRoutesItCovers) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  membership::IdentityReset reset;
  reset.host = b.self.host;
  reset.port = b.self.port;
  reset.stale_node_id = b.self.id;
  reset.epoch = 1;
  a.client->invalidate_identity_association(reset);
  EXPECT_FALSE(a.client->has_route(b.self.id, Lane::control));
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_EQ(a.client->stats().dials, 2u);
}

// A call is idle from when it was made, not from when it was placed: while
// its route is still being dialled it has had nothing back, and an owner's
// stall budget counts the dial too.
TEST(Client, ACallIsIdleFromWhenItWasMadeNotWhenItWasPlaced) {
  Io io;
  Node a(io);
  // A peer that takes the connection and never answers the handshake.
  asio::ip::tcp::acceptor silent(io.context, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
  membership::NodeRecord peer;
  peer.id.bytes[0] = 0x7e;
  peer.host = "127.0.0.1";
  peer.port = silent.local_endpoint().port();
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto handle =
      a.client->call(peer, message::ping, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome o) { done->set_value(std::move(o)); });
  std::this_thread::sleep_for(60ms);
  const auto idle = handle->idle_for();
  EXPECT_GE(idle, 50ms);
  EXPECT_LT(idle, 10s);
  // Cancelled while still dialling, it completes at once as cancelled, as the
  // handle promises; it is not left to the dial's timeout.
  handle->cancel();
  auto outcome = done->get_future();
  ASSERT_EQ(outcome.wait_for(500ms), std::future_status::ready);
  EXPECT_NE(outcome.get().failure.find("cancelled"), std::string::npos);
  EXPECT_EQ(handle->idle_for(), std::chrono::milliseconds::max());
}

// ClientOptions::resolve's fake: keeps each name's answer until the test gives it.
struct HeldResolver {
  // What the options are given.
  auto seam() {
    return [this](const std::string& host, const std::string& service, asio::any_io_executor strand, ClientOptions::Resolved resolved) {
      std::lock_guard lock(mutex);
      asked_host = host;
      asked_service = service;
      on = std::move(strand);
      held = std::move(resolved);
      ++asked;
      changed.notify_all();
    };
  }
  // True once `count` names have been asked for.
  bool wait_asked(int count, std::chrono::milliseconds within = 10s) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, within, [&] { return asked >= count; });
  }
  // The last name asked for, as host:service.
  std::string asked_for() {
    std::lock_guard lock(mutex);
    return asked_host + ":" + asked_service;
  }
  // Gives the answer held, on the dial's strand, and returns once the dial has been told. False when no answer is
  // held, or the dial was not told within ten seconds.
  bool answer(const boost::system::error_code& error, std::vector<asio::ip::tcp::endpoint> endpoints = {}) {
    asio::any_io_executor strand;
    ClientOptions::Resolved resolved;
    {
      std::lock_guard lock(mutex);
      if (!held) return false;
      strand = std::move(on);
      resolved = std::move(held);
      held = nullptr;
    }
    auto told = std::make_shared<std::promise<void>>();
    auto ran = told->get_future();
    asio::post(strand, [resolved, error, endpoints, told] {
      resolved(error, endpoints);
      told->set_value();
    });
    return ran.wait_for(10s) == std::future_status::ready;
  }
  std::mutex mutex;
  std::condition_variable changed;
  asio::any_io_executor on;
  ClientOptions::Resolved held;
  int asked = 0;
  std::string asked_host;
  std::string asked_service;
};

// A call's handle: cancelled before or after admission it completes at
// once as cancelled; promoted it travels at the new class; idle_for says how
// long the reply has been coming; aborted, the route goes with it.
TEST(Client, ACallHandleCancelsPromotesAndAborts) {
  Io io;
  Node a(io), b(io);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto handle = a.client->call(b.self, slow, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome o) { done->set_value(std::move(o)); });
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  std::this_thread::sleep_for(50ms);
  EXPECT_GE(handle->idle_for(), 40ms);
  handle->promote(FrameType::foreground);
  handle->cancel();
  auto future = done->get_future();
  ASSERT_EQ(future.wait_for(2s), std::future_status::ready);
  EXPECT_NE(future.get().failure.find("cancelled"), std::string::npos);
  EXPECT_EQ(handle->idle_for(), std::chrono::milliseconds::max());
  b.gate.open();
  // Cancelled before the dial completes: never placed. The caller's node holds c's name until the cancel has completed
  // the call, so the dial cannot finish first; left to a loopback dial, a slow test thread lost that race.
  Node c(io);
  HeldResolver names;
  ClientOptions held_names;
  held_names.resolve = names.seam();
  Node d(io, held_names);
  auto early = std::make_shared<std::promise<CallOutcome>>();
  auto pending =
      d.client->call(c.self, message::ping, {}, FrameType::control, io.context.get_executor(), [early](CallOutcome o) { early->set_value(std::move(o)); });
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  pending->cancel();
  auto early_future = early->get_future();
  ASSERT_EQ(early_future.wait_for(5s), std::future_status::ready);
  const auto early_outcome = early_future.get();
  EXPECT_FALSE(early_outcome.reply);
  EXPECT_NE(early_outcome.failure.find("cancelled"), std::string::npos);
  ASSERT_TRUE(names.answer({}, {asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), c.self.port)}));
  // Aborted: the call fails and the session it was on is closed.
  ASSERT_TRUE(call(a, b.self).reply);
  auto aborted = std::make_shared<std::promise<CallOutcome>>();
  b.hang_pings = 0;
  auto to_abort =
      a.client->call(b.self, slow, {}, FrameType::control, io.context.get_executor(), [aborted](CallOutcome o) { aborted->set_value(std::move(o)); });
  ASSERT_TRUE(b.gate.wait_for_entries(2));
  to_abort->abort();
  ASSERT_EQ(aborted->get_future().wait_for(2s), std::future_status::ready);
  EXPECT_TRUE(eventually([&] { return !a.client->has_route(b.self.id, Lane::control); }));
}

// A test's seam: a dial refused before it is made, as if the network were
// down, earns the backoff a failed dial does (seen by a call asked to fail in it).
TEST(Client, ADialHookRefusesADial) {
  Io io;
  ClientOptions tuning;
  tuning.fail_in_backoff = true;
  tuning.dial_hook = [](const Endpoint& endpoint, Lane) { return endpoint.port % 2 ? std::string("link down") : std::string(); };
  Node a(io, tuning), b(io);
  const auto outcome = call(a, b.self);
  if (b.self.port % 2) {
    EXPECT_FALSE(outcome.reply);
    EXPECT_NE(outcome.failure.find("link down"), std::string::npos) << outcome.failure;
    EXPECT_EQ(a.client->stats().dials, 1u);
    EXPECT_NE(call(a, b.self).failure.find("backoff"), std::string::npos);
  } else {
    EXPECT_TRUE(outcome.reply) << outcome.failure;
  }
}

// A dialled session says when its dial began, not when its handshake was done.
TEST(Client, ADialledSessionSaysWhenItsDialBegan) {
  Io io;
  test::SteppedTime time;
  const auto start = time.now();
  std::mutex mutex;
  std::vector<std::optional<contract::TimePoint>> began;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.dial_hook = [&](const Endpoint&, Lane) {
    time.advance(1s);
    return std::string();
  };
  tuning.established = [&](const Established& session) {
    std::lock_guard lock(mutex);
    began.push_back(session.began);
  };
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  std::lock_guard lock(mutex);
  ASSERT_FALSE(began.empty());
  EXPECT_EQ(began.front(), start);
}

// The transport's remaining lines, level and words (first cutover, section 5).
TEST(Journal, LaneMaintenanceSaysWhyItCouldNotOpenALane) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.heartbeat = 100ms;
  tuning.dial_hook = [](const Endpoint&, Lane) { return std::string("link is down"); };
  Node hub(io), site(io, tuning, incapable);
  site.client->set_maintained_peers([&] { return std::vector<membership::NodeRecord>{hub.self}; });
  const auto prefix = to_string(hub.self.id).substr(0, 12);
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "lane maintenance peer=" + prefix + " lane=control: dial to ") >= 1; }));
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "lane maintenance peer=" + prefix + " lane=data: dial to ") >= 1; }));
}

TEST(Journal, AReverseDialIsSaidAtBothEnds) {
  Io io;
  auto site_log = std::make_shared<test::RecordingSink>();
  auto hub_log = std::make_shared<test::RecordingSink>();
  ClientOptions site_tuning, hub_tuning;
  site_tuning.log = site_log;
  hub_tuning.log = hub_log;
  Node site(io, site_tuning, incapable), hub(io, hub_tuning);
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  ASSERT_TRUE(call(hub, site.self, put_object, FrameType::foreground, Bytes(5000, 3)).reply);
  const auto site_id = to_string(site.self.id).substr(0, 12);
  const auto hub_id = to_string(hub.self.id).substr(0, 12);
  EXPECT_EQ(hub_log->count(status::LogLevel::debug, "dial request sent peer=" + site_id + " lane=data"), 1u);
  EXPECT_TRUE(eventually([&] { return hub_log->count(status::LogLevel::debug, "dial request answered peer=" + site_id + " lane=data") == 1; }));
  EXPECT_EQ(site_log->count(status::LogLevel::debug, "dial request received peer=" + hub_id), 1u);
}

TEST(Journal, AProbeAcceptedIsSaid) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  Node a(io), b(io, tuning);
  std::promise<std::string> done;
  a.client->probe(b.endpoint(), b.self.id, io.context.get_executor(), [&](std::string error) { done.set_value(std::move(error)); });
  ASSERT_EQ(done.get_future().get(), "");
  EXPECT_TRUE(eventually([&] {
    return log->count(status::LogLevel::debug, "node connection probe accepted peer=" + to_string(a.self.id).substr(0, 12) + " remote=127.0.0.1") == 1;
  }));
}

// Macha's own words for a lost ping, with the deadline past and one outstanding:
// net.cpp:2901.
TEST(Journal, ALivenessFailureNamesTheLaneAndTheBudget) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 600ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  const auto line =
      "peer 127.0.0.1:" + std::to_string(b.self.port) + " lane=control liveness failure: health unavailable until dead_after: ping made no progress for 200 ms";
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, line) >= 1; })) << line;
}

// An error on a DATA probe ends it without a word: only CONTROL speaks for the
// peer. net.cpp:2950.
TEST(Health, AStalledDataPingIsRetriedAndAnErrorOnOneIsSilent) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 600ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  ASSERT_TRUE(a.client->has_route(b.self.id, Lane::data));
  b.hang_pings = 1000;
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, " lane=data liveness failure: health unavailable until dead_after: ") >= 1; }));
  EXPECT_EQ(log->count(status::LogLevel::debug, " lane=data liveness failure: RPC cancelled"), 0u);
}

// The words a stalled call's caller and the journal both get: net.cpp:2527.
TEST(Journal, AStallsWordsAreMachasAndTheCallerGetsTheSame) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  tuning.control_stall_notice = 1h;
  tuning.control_no_progress = 2h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const Writes writes(a, FrameType::control, true);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC stalled") == 1; }));
    time.advance(1h);
  });
  const auto stalled = call(a, b.self, slow);
  stepper.join();
  b.gate.open();
  EXPECT_FALSE(stalled.reply);
  const auto named = "(control) peer=" + to_string(b.self.id).substr(0, 12) + " message=test/slow age_ms=";
  EXPECT_EQ(log->count(status::LogLevel::debug, "RPC stalled " + named), 1u);
  EXPECT_EQ(log->count(status::LogLevel::debug, " no_progress_ms=3600000; deadline_ms=7200000"), 1u);
  EXPECT_EQ(log->count(status::LogLevel::debug, "RPC made no progress for 7200000 ms " + named), 1u);
  EXPECT_NE(stalled.failure.find("RPC made no progress for 7200000 ms " + named), std::string::npos) << stalled.failure;
  EXPECT_NE(stalled.failure.find("; cancelled for retry"), std::string::npos) << stalled.failure;
}

// Macha's case, test_rpc_slow_control_does_not_abort_data: a slow CONTROL call and
// a slow DATA call are both held until more probe rounds have run than fit in the
// liveness window, so both outlive it by construction, however slowly the host
// runs. Pings go ahead of both, and neither is aborted.
TEST(Liveness, ASlowControlCallDoesNotAbortADataTransfer) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 20ms;
  tuning.dead_after = 300ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hold_data = true;
  auto control = std::async(std::launch::async, [&] { return call(a, b.self, slow); });
  auto data = std::async(std::launch::async, [&] { return call(a, b.self, put_object, FrameType::foreground, Bytes(64 * 1024, 5)); });
  ASSERT_TRUE(b.gate.wait_for_entries(2));
  const auto from = a.client->stats().pings;
  const uint64_t rounds = 300 / 20 + 2;
  const auto until = std::chrono::steady_clock::now() + 320ms;
  EXPECT_TRUE(eventually([&] { return a.client->stats().pings >= from + 2 * rounds && std::chrono::steady_clock::now() >= until; }));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::data));
  b.gate.open();
  const auto control_answer = control.get();
  const auto data_answer = data.get();
  EXPECT_TRUE(control_answer.reply) << control_answer.failure;
  EXPECT_TRUE(data_answer.reply) << data_answer.failure;
}

// After a failed dial a call dials again at once (0.13.0, the audit: the backoff paces the
// client's own lane upkeep, never a caller); failing in backoff is the caller's to ask for, and a
// backoff of zero waits not at all.
TEST(Client, ACallAfterAFailedDialDialsAgainUnlessToldToWait) {
  Io io;
  std::atomic<int> refusals{1};
  ClientOptions tuning;
  tuning.dial_hook = [&](const Endpoint&, Lane) { return refusals.fetch_sub(1) > 0 ? std::string("refused by the test") : std::string(); };
  Node a(io, tuning), b(io);
  EXPECT_FALSE(call(a, b.self).reply);
  const auto again = call(a, b.self);
  EXPECT_TRUE(again.reply) << again.failure;

  Io io2;
  std::atomic<int> refusals2{1};
  ClientOptions waiting;
  waiting.fail_in_backoff = true;
  waiting.dial_backoff = std::chrono::hours(1);
  waiting.dial_hook = [&](const Endpoint&, Lane) { return refusals2.fetch_sub(1) > 0 ? std::string("refused by the test") : std::string(); };
  Node c(io2, waiting), d(io2);
  EXPECT_FALSE(call(c, d.self).reply);
  const auto refused = call(c, d.self);
  EXPECT_FALSE(refused.reply);
  EXPECT_NE(refused.failure.find("in retry backoff"), std::string::npos) << refused.failure;

  Io io3;
  std::atomic<int> refusals3{1};
  ClientOptions none;
  none.fail_in_backoff = true;
  none.dial_backoff = std::chrono::milliseconds(0);
  none.dial_hook = [&](const Endpoint&, Lane) { return refusals3.fetch_sub(1) > 0 ? std::string("refused by the test") : std::string(); };
  Node e(io3, none), f(io3);
  EXPECT_FALSE(call(e, f.self).reply);
  const auto at_once = call(e, f.self);
  EXPECT_TRUE(at_once.reply) << at_once.failure;
}

// A far end that reads each hello, writes what `answer` makes of it (nothing, for an empty answer) and
// closes: a node of another version, as a dialler meets it.
class FarEnd : public std::enable_shared_from_this<FarEnd> {
 public:
  using Answer = std::function<Bytes(std::span<const uint8_t> hello)>;
  FarEnd(Io& io, Answer answer) : _acceptor(io.context, {asio::ip::make_address("127.0.0.1"), 0}), _answer(std::move(answer)) {
    record.id = identity::NodeId::random();
    record.host = "127.0.0.1";
    record.port = _acceptor.local_endpoint().port();
  }
  static std::shared_ptr<FarEnd> start(Io& io, Answer answer) {
    auto made = std::make_shared<FarEnd>(io, std::move(answer));
    made->accept();
    return made;
  }

  membership::NodeRecord record;

 private:
  struct Taken {
    explicit Taken(asio::ip::tcp::socket from) : socket(std::move(from)) {}
    asio::ip::tcp::socket socket;
    std::array<uint8_t, 4> length{};
    Bytes hello;
    Bytes reply;
  };

  void accept() {
    _acceptor.async_accept([self = shared_from_this()](const boost::system::error_code& error, asio::ip::tcp::socket socket) {
      if (error) return;
      self->answer(std::make_shared<Taken>(std::move(socket)));
      self->accept();
    });
  }
  void answer(const std::shared_ptr<Taken>& taken) {
    asio::async_read(taken->socket, asio::buffer(taken->length), [self = shared_from_this(), taken](const boost::system::error_code& error, size_t) {
      if (error) return;
      Reader length(taken->length);
      taken->hello.resize(length.u32());
      asio::async_read(taken->socket, asio::buffer(taken->hello), [self, taken](const boost::system::error_code& body_error, size_t) {
        if (body_error) return;
        taken->reply = self->_answer(taken->hello);
        // The socket closes as the last handler lets go of it.
        asio::async_write(taken->socket, asio::buffer(taken->reply), [taken](const boost::system::error_code&, size_t) {});
      });
    });
  }

  asio::ip::tcp::acceptor _acceptor;
  Answer _answer;
};

// What a node answers a raw dialler that sends `hello` (without its u32 length), up to its close.
Bytes answer_to(Io& io, const Node& node, const Bytes& hello) {
  asio::ip::tcp::socket socket(io.context);
  socket.connect({asio::ip::make_address("127.0.0.1"), node.self.port});
  asio::write(socket, asio::buffer(test::with_length(hello)));
  Bytes answer;
  boost::system::error_code ended;
  asio::read(socket, asio::dynamic_buffer(answer), ended);
  EXPECT_EQ(ended, asio::error::eof);
  return answer;
}

// A congestion control no kernel has, so every machine gives the warning one without BBR gives.
constexpr const char* absent_control = "no-such-one";
ClientOptions without_its_congestion_control(std::shared_ptr<test::RecordingSink> log) {
  ClientOptions tuning;
  tuning.log = std::move(log);
  tuning.socket.congestion_control = absent_control;
  return tuning;
}
// Every warning but that one: what the handshakes gave.
std::vector<std::string> handshake_warnings(const test::RecordingSink& log) {
  auto lines = log.lines(status::LogLevel::warn);
  std::erase_if(lines, [](const std::string& line) { return line.find(congestion_control_unavailable(ENOENT, absent_control)) != std::string::npos; });
  return lines;
}

TEST(WireVersions, ANoticeIsGivenOncePerPeerUntilItAgreesAndOfSoManyAtOnce) {
  WireNotices notices(2);
  EXPECT_TRUE(notices.first("a"));
  EXPECT_FALSE(notices.first("a"));
  EXPECT_TRUE(notices.first("b"));
  EXPECT_FALSE(notices.first("c")) << "past the bound";
  notices.agreed("a");
  EXPECT_TRUE(notices.first("c"));
  EXPECT_FALSE(notices.first("a")) << "past the bound again";
  notices.agreed("never told");
}

// A node left on an older wire dials this one (0.16.0): told both ranges by a proven refusal, warned of
// once with both, counted each time, and news again once it has agreed and gone back.
TEST(WireVersions, AnAcceptorTellsAProvenPeerAndWarnsOnce) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  const auto tuning = without_its_congestion_control(log);
  Node here(io, tuning);
  const auto key = cluster_key(io.crypto.suite());
  membership::NodeRecord old;
  old.id = identity::NodeId::random();
  old.host = "127.0.0.1";
  old.port = 1;
  const auto line = "node " + to_string(old.id).substr(0, 12) + " at 127.0.0.1 refused: it speaks wire version 4..4, this node 5..5";
  for (uint64_t dials = 1; dials <= 3; ++dials) {
    const auto hello = test::hello_speaking(key, old, {4, 4});
    EXPECT_EQ(answer_to(io, here, hello), test::with_length(test::refusal_naming(key, hello, {5, 5})));
    EXPECT_EQ(here.traffic->wire_mismatches.load(), dials);
    EXPECT_EQ(log->count(status::LogLevel::warn, line), 1u);
  }
  EXPECT_EQ(handshake_warnings(*log).size(), 1u) << log->text();

  // Upgraded, it is let in.
  {
    asio::ip::tcp::socket socket(io.context);
    socket.connect({asio::ip::make_address("127.0.0.1"), here.self.port});
    asio::write(socket, asio::buffer(test::with_length(test::hello_speaking(key, old, {5, 5}))));
    ASSERT_TRUE(eventually([&] { return here.client->has_route(old.id, Lane::control); }));
  }
  (void)answer_to(io, here, test::hello_speaking(key, old, {4, 4}));
  EXPECT_EQ(here.traffic->wire_mismatches.load(), 4u);
  EXPECT_EQ(log->count(status::LogLevel::warn, line), 2u);
}

// One that cannot prove it is of this cluster is sent nothing, warned of nowhere and not counted.
TEST(WireVersions, AnAcceptorTellsAStrangerNothing) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  const auto tuning = without_its_congestion_control(log);
  Node here(io, tuning);
  membership::NodeRecord stranger;
  stranger.id = identity::NodeId::random();
  stranger.host = "127.0.0.1";
  stranger.port = 1;
  EXPECT_TRUE(answer_to(io, here, test::hello_speaking(cluster_key(io.crypto.suite(), "another cluster"), stranger, {3, 3})).empty());
  EXPECT_EQ(here.traffic->wire_mismatches.load(), 0u);
  EXPECT_TRUE(handshake_warnings(*log).empty()) << log->text();
}

// This node dials one that answers with its versions: both ranges warned of once, each dial counted, and
// the call told why.
TEST(WireVersions, ADiallerToldTheVersionsWarnsOnce) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  const auto tuning = without_its_congestion_control(log);
  Node here(io, tuning);
  const auto key = cluster_key(io.crypto.suite());
  std::atomic<bool> upgraded{false};
  membership::NodeRecord record;
  record.id = identity::NodeId::random();
  record.host = "127.0.0.1";
  const auto far = FarEnd::start(io, [&upgraded, key, record](std::span<const uint8_t> hello) {
    if (upgraded) return server_handshake(key, record, 65536, hello, {"127.0.0.1", 1}).response_blob;
    return test::with_length(test::refusal_naming(key, hello, {4, 4}));
  });
  record.port = far->record.port;
  const auto line = "the node at 127.0.0.1:" + std::to_string(record.port) + " refused this one: it speaks wire version 4..4, this node 5..5";
  for (uint64_t dials = 1; dials <= 3; ++dials) {
    const auto outcome = call(here, record);
    EXPECT_FALSE(outcome.reply);
    EXPECT_NE(outcome.failure.find("no common wire version: ours 5..5, theirs 4..4"), std::string::npos) << outcome.failure;
    EXPECT_EQ(here.traffic->wire_mismatches.load(), dials);
    EXPECT_EQ(log->count(status::LogLevel::warn, line), 1u);
  }
  EXPECT_EQ(here.traffic->handshakes_closed.load(), 0u);
  EXPECT_EQ(handshake_warnings(*log).size(), 1u) << log->text();

  // It agrees once, then is put back: news again, once.
  upgraded = true;
  EXPECT_FALSE(call(here, record).reply) << "it closes after its handshake";
  upgraded = false;
  EXPECT_TRUE(eventually([&] {
    (void)call(here, record);
    return log->count(status::LogLevel::warn, line) == 2;
  }));
  (void)call(here, record);
  EXPECT_EQ(log->count(status::LogLevel::warn, line), 2u);
}

// One that closes without a word, as every node before 0.16.0 does: this node's own range, once, and
// what it may be, which cannot be known from here.
TEST(WireVersions, ADiallerClosedOnWithoutAWordSaysItsOwnVersions) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  const auto tuning = without_its_congestion_control(log);
  Node here(io, tuning);
  const auto far = FarEnd::start(io, [](std::span<const uint8_t>) { return Bytes{}; });
  for (uint64_t dials = 1; dials <= 3; ++dials) {
    const auto outcome = call(here, far->record);
    EXPECT_FALSE(outcome.reply);
    EXPECT_NE(outcome.failure.find("closed by the peer before it answered"), std::string::npos) << outcome.failure;
    EXPECT_EQ(here.traffic->handshakes_closed.load(), dials);
  }
  EXPECT_EQ(here.traffic->wire_mismatches.load(), 0u);
  const auto warnings = handshake_warnings(*log);
  ASSERT_EQ(warnings.size(), 1u) << log->text();
  EXPECT_NE(warnings[0].find("the node at 127.0.0.1:" + std::to_string(far->record.port) + " closed the handshake without saying why"), std::string::npos)
      << warnings[0];
  EXPECT_NE(warnings[0].find("this node speaks wire version 5..5: possibly a node before 0.16.0"), std::string::npos) << warnings[0];
}

// Neither refusal is a reason to dial sooner: lane upkeep waits the backoff out each time, 250 ms doubling
// to 4 s. A failed dial is counted under the lock its backoff is set in, so the count says it stands.
TEST(WireVersions, LaneUpkeepNeverRedialsARefusalInsideItsBackoff) {
  for (const bool told : {true, false}) {
    SCOPED_TRACE(told ? "told the versions" : "closed on");
    Io io;
    test::SteppedTime time;
    ClientOptions tuning;
    tuning.time = &time;
    tuning.heartbeat = 24h;
    tuning.dead_after = 72h;
    Node here(io, tuning);
    const auto far = FarEnd::start(io, [told, key = cluster_key(io.crypto.suite())](std::span<const uint8_t> hello) {
      return told ? test::with_length(test::refusal_naming(key, hello, {3, 3})) : Bytes{};
    });
    uint64_t dials = 0;
    here.client->open_lane(far->record, Lane::control);
    for (const auto wait : {250ms, 500ms, 1000ms, 2000ms, 4000ms, 4000ms}) {
      ++dials;
      ASSERT_EQ(here.client->stats().dials, dials) << wait.count();
      ASSERT_TRUE(eventually([&] { return here.client->stats().dial_failures == dials; }));
      here.client->open_lane(far->record, Lane::control);
      time.advance(wait - 1ms);
      here.client->open_lane(far->record, Lane::control);
      EXPECT_EQ(here.client->stats().dials, dials) << "redialled inside " << wait.count() << " ms";
      time.advance(1ms);
      here.client->open_lane(far->record, Lane::control);
    }
    ++dials;
    ASSERT_TRUE(eventually([&] { return here.client->stats().dial_failures == dials; }));
    EXPECT_EQ((told ? here.traffic->wire_mismatches : here.traffic->handshakes_closed).load(), dials);
  }
}

// A session's limits on a peer's messages reach it from the server's options (0.13.0, the audit:
// they were never passed before): a message past the receiver's bound is refused, and one within
// it carried.
TEST(Client, ASessionsMessageBoundIsTheNodesToSet) {
  Io io;
  ClientOptions tight;
  tight.session_limits.max_message_bytes = 16 * 1024;
  tight.session_limits.max_incomplete_bytes = 16 * 1024;
  Node a(io), b(io, tight);
  EXPECT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(8 * 1024, 1)).reply);
  EXPECT_FALSE(call(a, b.self, put_object, FrameType::foreground, Bytes(256 * 1024, 1)).reply);
}

// A call larger than its own node's sessions will ever queue is told as that, and one that fails otherwise is not.
TEST(Client, ACallLargerThanItsSessionsWillEverQueueIsToldAsTooLarge) {
  Io io;
  ClientOptions tight;
  tight.session_limits.outbound.max_bytes = 64 * 1024;
  tight.session_limits.outbound.small_message = 1024;
  tight.session_limits.outbound.small_reserve_bytes = 4 * 1024;
  Node a(io, tight), b(io);
  const auto larger = call(a, b.self, put_object, FrameType::foreground, Bytes(60 * 1024 + 1, 1));
  EXPECT_FALSE(larger.reply);
  EXPECT_TRUE(larger.too_large);
  EXPECT_NE(larger.failure.find(std::to_string(60 * 1024)), std::string::npos) << larger.failure;
  const auto carried = call(a, b.self, put_object, FrameType::foreground, Bytes(60 * 1024, 1));
  EXPECT_TRUE(carried.reply) << carried.failure;
  EXPECT_FALSE(carried.too_large);
  b.client->stop();
  b.server->stop();
  const auto lost = call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1));
  EXPECT_FALSE(lost.reply);
  EXPECT_FALSE(lost.too_large);
}

// The other lane's settings, and a type's own notice in place of its lane's.
TEST(Journal, TheDataLanesNoticeBindsOnlyDataCalls) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  tuning.data_stall_notice = 1h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hold_data = true;
  const Writes writes(a, FrameType::foreground, false);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC stalled (foreground) peer=") >= 1; }));
    b.gate.open();
  });
  EXPECT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(100, 1)).reply);
  stepper.join();
}

TEST(Journal, ATypesOwnNoticeReplacesItsLanes) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const Writes writes(a, FrameType::control, true);
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    writes.recorded();
    time.advance(1h);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "RPC stalled (control) peer=") >= 1; }));
    EXPECT_GE(log->count(status::LogLevel::debug, " message=test/noticed age_ms="), 1u);
    b.gate.open();
  });
  EXPECT_TRUE(call(a, b.self, noticed).reply);
  stepper.join();
}

// 0.12.1's fix, proven (the seam waited for 0.13.0): the clock moves after a call is handed to its
// session, its request already written, and before its watchdog arms. The first notice is counted
// from the call's own last progress, so it is due at once; counted from the arm, as 0.12.0's was,
// it would be an hour late, and no clock moves again here.
TEST(Journal, TheFirstNoticeCountsFromTheCallNotFromItsArming) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 24h;
  tuning.dead_after = 72h;
  std::atomic<bool> armed{false};
  std::optional<Writes> writes;
  tuning.before_watch = [&] {
    if (!armed.exchange(false)) return;
    writes->recorded();
    time.advance(1h);
  };
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  writes.emplace(a, FrameType::control, true);
  armed = true;
  std::thread stepper([&] {
    b.gate.wait_for_entries(1);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, " message=test/noticed age_ms=") >= 1; }));
    b.gate.open();
  });
  EXPECT_TRUE(call(a, b.self, noticed).reply);
  stepper.join();
  EXPECT_FALSE(armed.load());
}

// The options on the sockets the transport itself dialled and accepted, read
// back from the kernel. Every connected TCP socket of this process that has
// the server's port on either end.
TEST(PeerSocket, TheTransportsOwnSocketsCarryTheOptions) {
  Io io;
  Node a(io), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  int checked = 0;
  for (int fd = 3; fd < 4096; ++fd) {
    sockaddr_in local{}, remote{};
    socklen_t size = sizeof(local);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) != 0 || local.sin_family != AF_INET) continue;
    size = sizeof(remote);
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&remote), &size) != 0) continue;
    if (ntohs(local.sin_port) != b.self.port && ntohs(remote.sin_port) != b.self.port) continue;
    int on = 0;
    socklen_t length = sizeof(on);
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, &length), 0);
    EXPECT_NE(on, 0) << fd;
    on = 0;
    length = sizeof(on);
    ASSERT_EQ(::getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, &length), 0);
    EXPECT_NE(on, 0) << fd;
#ifdef TCP_CONGESTION
    char name[16]{};
    length = sizeof(name);
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_CONGESTION, name, &length), 0);
    // BBR where the kernel has it: a kernel without it has a warning instead.
    if (std::string(name) != "bbr") {
      EXPECT_NE(std::string(name), "");
    }
#endif
    ++checked;
  }
  // Both lanes, both ends.
  EXPECT_GE(checked, 4);
}

// CONTROL's route goes while a ping is out: the probe's next attempt dials it
// again, with no call asking for it. net.cpp:2975.
TEST(Health, AControlProbeWhoseRouteWentDialsItAgain) {
  Io io;
  ClientOptions tuning;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 5s;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto dials = a.client->stats().dials;
  b.hang_pings = 1;
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  a.client->close_route(b.self.id, Lane::control, "severed by the test");
  b.gate.open();
  EXPECT_TRUE(eventually([&] { return a.client->has_route(b.self.id, Lane::control); }));
  EXPECT_GT(a.client->stats().dials, dials);
}

// A relayed session's ping waits behind what is on its circuit, so a slow
// circuit under load delays it past its budget. While the far end's bytes keep
// moving the session is alive; once they stop, the budgets run as ever.
TEST(Health, APathThatKeepsMovingIsAliveThoughItsPingsAreLate) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.heartbeat = 100ms;
  tuning.dead_after = 300ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1000;
  std::atomic<bool> moving{true};
  std::thread path([&] {
    while (moving) {
      a.client->note_path_progress(b.self.id, Lane::control);
      std::this_thread::sleep_for(10ms);
    }
  });
  std::this_thread::sleep_for(1500ms);
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_EQ(log->count(status::LogLevel::debug, " liveness failure: "), 0u);
  moving = false;
  path.join();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, " liveness failure: ") >= 1; }));
}

// After a path has moved, the peer has the whole liveness budget again, not one
// attempt's: once its movement has carried it past the first deadline, one gap
// longer than an attempt and shorter than the budget is not death. Then, with
// nothing moving, the budget does run out.
TEST(Health, AGapAfterAPathMovedHasTheWholeBudget) {
  Io io;
  test::SteppedTime time;
  auto log = std::make_shared<test::RecordingSink>();
  ClientOptions tuning;
  tuning.log = log;
  tuning.time = &time;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  const auto settle = [] { std::this_thread::sleep_for(100ms); };
  b.hang_pings = 100000;
  time.advance(1h);  // the pass: its ping hangs
  ASSERT_TRUE(b.gate.wait_for_entries(1));
  settle();
  // Moving for longer than the first budget.
  for (int hour = 0; hour < 4; ++hour) {
    time.advance(30min);
    a.client->note_path_progress(b.self.id, Lane::control);
    settle();
    time.advance(30min);
    settle();
  }
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  // Nothing moves for an hour and a half: more than an attempt, less than the budget.
  time.advance(45min);
  settle();
  time.advance(45min);
  settle();
  EXPECT_TRUE(a.client->has_route(b.self.id, Lane::control));
  EXPECT_EQ(log->count(status::LogLevel::debug, " liveness failure: "), 0u);
  // Nothing moves past the budget.
  for (int i = 0; i < 12 && log->count(status::LogLevel::debug, " liveness failure: ") == 0; ++i) {
    time.advance(30min);
    settle();
  }
  EXPECT_GE(log->count(status::LogLevel::debug, " liveness failure: "), 1u);
}

// A level 0 path's two waits are on the client's time (0.16.0): the timer port's rule, and one
// deadline on one clock, since the path maker is told its share on that time. Each bound is ten
// minutes, which no real timer reaches while the test runs: only the step ends them.
TEST(LevelZeroWaits, AnAdoptedPathsHandshakeTimesOutOnTheClientsTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  Node a(io, tuning);
  // A stream whose other end never says a word.
  asio::ip::tcp::acceptor listener(io.context, {asio::ip::make_address("127.0.0.1"), 0});
  asio::ip::tcp::socket silent(io.context);
  silent.connect(listener.local_endpoint());
  asio::ip::tcp::socket adopted = listener.accept();
  const int family = adopted.local_endpoint().protocol().family();
  auto done = std::make_shared<std::promise<std::string>>();
  auto told = done->get_future();
  a.client->adopt(adopted.release(), family, identity::NodeId::random(), Lane::control, Role::acceptor, Purpose::relayed, PathToken{},
                  [done](std::string why) { done->set_value(std::move(why)); });
  time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the handshake";
  EXPECT_EQ(told.get(), "handshake timed out");
  EXPECT_EQ(a.client->stats().paths_adopted, 0u);
}

// As a dialled session does, one on an adopted stream says when it was begun: when it was given to the client.
TEST(LevelZeroWaits, AnAdoptedPathSaysWhenItWasGiven) {
  Io io;
  test::SteppedTime time;
  std::promise<std::optional<contract::TimePoint>> began;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  tuning.established = [&](const Established& session) { began.set_value(session.began); };
  Node a(io, tuning), b(io);
  asio::ip::tcp::acceptor listener(io.context, {asio::ip::make_address("127.0.0.1"), 0});
  asio::ip::tcp::socket far(io.context);
  far.connect(listener.local_endpoint());
  asio::ip::tcp::socket near = listener.accept();
  const int family = near.local_endpoint().protocol().family();
  const auto given = time.now();
  a.client->adopt(near.release(), family, b.self.id, Lane::control, Role::acceptor, Purpose::relayed, PathToken{}, [](const std::string&) {});
  time.advance(1min);
  b.client->adopt(far.release(), family, a.self.id, Lane::control, Role::dialler, Purpose::relayed, PathToken{}, [](const std::string&) {});
  auto said = began.get_future();
  ASSERT_EQ(said.wait_for(30s), std::future_status::ready) << "the stream was not adopted";
  EXPECT_EQ(said.get(), given);
}

TEST(LevelZeroWaits, ACallsWaitForAPathEndsOnTheClientsTime) {
  Io io;
  test::SteppedTime time;
  std::atomic<int> asked{0};
  std::atomic<int64_t> within{0};
  ClientOptions tuning;
  tuning.time = &time;
  tuning.path_timeout = 10min;
  // A maker that never answers.
  tuning.make_path = [&](const identity::NodeId&, Lane, std::chrono::milliseconds bound, std::function<void(std::string)>) {
    within = bound.count();
    ++asked;
  };
  Node a(io, tuning);
  membership::NodeRecord far;
  far.id = identity::NodeId::random();
  far.host = "127.0.0.1";
  far.port = 1;
  far.capabilities = membership::capabilities_default & ~membership::capability_inbound;
  a.client->note_peer(far);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto told = done->get_future();
  a.client->call(far, message::members, {}, FrameType::control, io.context.get_executor(),
                 [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(eventually([&] { return asked == 1; }));
  EXPECT_EQ(within, std::chrono::milliseconds(10min).count());
  time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the wait";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("no path to peer"), std::string::npos) << outcome.failure;
  EXPECT_NE(outcome.failure.find("within 600000 ms"), std::string::npos) << outcome.failure;
}

// Every other wait of the client is on its time too (the maintainer, 2026-12-21: "Move in 0.16.0"),
// each seen red on a bound of ten minutes that only the step ends.
std::future<CallOutcome> begin_call(Node& from, const membership::NodeRecord& to, MessageType type = message::members, FrameType frame = FrameType::control) {
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto told = done->get_future();
  from.client->call(to, type, Bytes(10, 1), frame, from.io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  return told;
}

// Two nodes that take no connections, each opening a relayed path to the other. Both keep the lower
// id's, so the higher id's own, which has carried calls, is retired as soon as the lower id has both;
// the higher id may not have admitted the lower's yet. Held there, the higher id has no path for that
// while (hosted x86-64 read one then, just after a call was answered). A call begun in it waits, and
// goes over the lower id's session, and the path is relayed again.
TEST(LevelZeroWaits, ACallBetweenTwoRelayedPathsWaitsForTheOneBothKeep) {
  Io io;
  test::Gate admission;
  std::atomic<bool> hold{false};
  std::atomic<int> asked{0};
  ClientOptions tuning;
  // Told of the peer after the handshake, before the session is admitted.
  tuning.established = [&](const Established&) {
    if (hold.exchange(false)) admission.enter_and_wait();
  };
  // No other path is ever made: the call has the lower id's session or nothing.
  tuning.make_path = [&](const identity::NodeId&, Lane, std::chrono::milliseconds, std::function<void(std::string)>) { ++asked; };
  ClientOptions plain;
  plain.make_path = tuning.make_path;
  const auto takes_none = membership::capabilities_default & ~membership::capability_inbound;
  Node first(io, plain, takes_none);
  std::unique_ptr<Node> second;
  // The held one must be the higher id: drawn again until it is.
  do second = std::make_unique<Node>(io, tuning, takes_none);
  while (second->self.id < first.self.id);
  Node& low = first;
  Node& high = *second;
  const test::GateOpener opener(admission);
  const auto relay = [&](Node& dialler, Node& acceptor) {
    asio::ip::tcp::acceptor listener(io.context, {asio::ip::make_address("127.0.0.1"), 0});
    asio::ip::tcp::socket near(io.context);
    near.connect(listener.local_endpoint());
    asio::ip::tcp::socket far = listener.accept();
    const int family = near.local_endpoint().protocol().family();
    acceptor.client->adopt(far.release(), family, dialler.self.id, Lane::control, Role::acceptor, Purpose::relayed, PathToken{}, [](const std::string&) {});
    dialler.client->adopt(near.release(), family, acceptor.self.id, Lane::control, Role::dialler, Purpose::relayed, PathToken{}, [](const std::string&) {});
  };
  const auto path = [&] { return high.client->path_of(low.self.id, Lane::control); };
  relay(high, low);
  ASSERT_TRUE(eventually([&] { return path() == Purpose::relayed && low.client->path_of(high.self.id, Lane::control) == Purpose::relayed; }));
  ASSERT_TRUE(call(high, low.self).reply);
  hold = true;
  relay(low, high);
  ASSERT_TRUE(admission.wait_for_entries(1, 10s));
  ASSERT_TRUE(eventually([&] { return !path(); })) << "the higher id's own path was not retired";
  auto waiting = begin_call(high, low.self);
  ASSERT_TRUE(eventually([&] { return asked == 1; }));
  EXPECT_EQ(waiting.wait_for(0s), std::future_status::timeout);
  admission.open();
  ASSERT_EQ(waiting.wait_for(10s), std::future_status::ready);
  const auto answered = waiting.get();
  EXPECT_TRUE(answered.reply) << answered.failure;
  EXPECT_EQ(path(), Purpose::relayed);
  EXPECT_EQ(low.client->path_of(high.self.id, Lane::control), Purpose::relayed);
}

// A listener nobody accepts from: a connect completes in its backlog and the handshake is never answered.
struct Silent {
  explicit Silent(Io& io) : listener(io.context, {asio::ip::make_address("127.0.0.1"), 0}) {}
  membership::NodeRecord record() const {
    membership::NodeRecord record;
    record.id = identity::NodeId::random();
    record.host = "127.0.0.1";
    record.port = listener.local_endpoint().port();
    return record;
  }
  asio::ip::tcp::endpoint endpoint() const { return listener.local_endpoint(); }
  // Takes the next connection and keeps it, still saying nothing: ready once a dial is past its connect.
  std::future<void> take() {
    auto taken = std::make_shared<std::promise<void>>();
    auto reached = taken->get_future();
    listener.async_accept([keeping = kept, taken](const boost::system::error_code& error, asio::ip::tcp::socket peer) {
      if (error) return;
      {
        std::lock_guard lock(keeping->mutex);
        keeping->sockets.push_back(std::move(peer));
      }
      taken->set_value();
    });
    return reached;
  }
  // Refuses what has not connected, resets what waits in the backlog and closes what was taken: a dial to it ends,
  // whatever stage it is in.
  void close() {
    boost::system::error_code ignored;
    listener.close(ignored);
    std::lock_guard lock(kept->mutex);
    kept->sockets.clear();
  }
  // The connections taken: the accept's handler may outlive this, so it shares them.
  struct Kept {
    std::mutex mutex;
    std::vector<asio::ip::tcp::socket> sockets;
  };
  std::shared_ptr<Kept> kept = std::make_shared<Kept>();
  asio::ip::tcp::acceptor listener;
};

// Runs what ends a test's waits as the test is left, by any path. Declared after the test's nodes and after the futures
// it waits on (made empty first), so it runs before their destructors: a red then costs its own bound of real time and
// never a job's, since nothing is left for a future's destructor or a node's stop() to wait on.
struct AtExit {
  std::function<void()> run;
  ~AtExit() { run(); }
};

// A stepped clock that holds one thread's next reading at a gate: where a test stands between adopt() counting an
// adoption and dispatching its first stage, since the bound's start is read there and no hook is. It bends
// TimeSource::now()'s "waits on nothing" for that one reading, which only a test may.
struct ParkingTime final : contract::TimeSource {
  test::SteppedTime stepped;
  mutable std::mutex mutex;
  // The thread whose next reading parks; none once it has.
  mutable std::thread::id parks;
  mutable test::Gate gate;
  // Called by the thread that is to park.
  void park_this_thread() {
    std::lock_guard lock(mutex);
    parks = std::this_thread::get_id();
  }
  contract::TimePoint now() const noexcept override {
    bool park = false;
    {
      std::lock_guard lock(mutex);
      park = parks == std::this_thread::get_id();
      if (park) parks = std::thread::id();
    }
    if (park) gate.enter_and_wait();
    return stepped.now();
  }
  std::chrono::milliseconds wake_within(std::chrono::milliseconds remaining) const noexcept override { return stepped.wake_within(remaining); }
  uint64_t watch(std::function<void()> moved) const override { return stepped.watch(std::move(moved)); }
  void unwatch(uint64_t id) const noexcept override { stepped.unwatch(id); }
};

TEST(ClientWaits, ADialTimesOutOnTheClientsTime) {
  Io io;
  test::SteppedTime time;
  std::atomic<int> dialling{0};
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  // Told as the dial begins: the bound's point is read by then, and the bound itself is taken later, in the dial's
  // first stage.
  tuning.dial_hook = [&](const Endpoint&, Lane) {
    ++dialling;
    return std::string();
  };
  Node a(io, tuning);
  Silent silent(io);
  auto connected = silent.take();
  std::future<CallOutcome> told;
  // A red ends here, and not in the node's stop().
  const AtExit unblock{[&] { silent.close(); }};
  told = begin_call(a, silent.record());
  ASSERT_TRUE(eventually([&] { return dialling == 1; }));
  // The bound is taken once the dial has connected: the first stage takes it before it asks for the name.
  ASSERT_EQ(connected.wait_for(10s), std::future_status::ready) << "the dial did not reach the listener";
  time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the dial";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("timed out"), std::string::npos) << outcome.failure;
}

TEST(ClientWaits, AReverseDialsWaitEndsOnTheClientsTime) {
  Io io;
  test::SteppedTime time;
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  Node site(io, {}, incapable), hub(io, tuning);
  site.ignore_dial_requests = true;
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  auto told = begin_call(hub, site.self, put_object, FrameType::foreground);
  // Counted where the wait's bound is taken.
  ASSERT_TRUE(eventually([&] { return hub.client->stats().dial_requests_sent == 1; }));
  time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the wait";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("did not arrive within 600000 ms"), std::string::npos) << outcome.failure;
}

TEST(ClientWaits, AWaitForThePeersSessionEndsOnTheClientsTime) {
  Io io;
  test::SteppedTime time;
  std::atomic<bool> retire{false};
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  tuning.place_hook = [&](Session& session) {
    if (retire.exchange(false)) session.retire();
  };
  Node a(io, tuning), b(io);
  a.adopt_inbound = false;
  b.adopt_inbound = false;
  retire = true;
  auto told = begin_call(a, b.self);
  // Nothing tells when the wait begins after the refusal: each step after it ends it, and none before.
  ASSERT_TRUE(eventually([&] { return !retire.load(); }));
  for (int i = 0; i < 50 && told.wait_for(200ms) != std::future_status::ready; ++i) time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the wait";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("did not arrive within 600000 ms"), std::string::npos) << outcome.failure;
}

// stop() ends every wait whichever clock it is on: here one that never moves, with a dial, a reverse
// dial's wait and a path's wait all under way.
TEST(ClientWaits, StopEndsEveryWaitOnAClockThatNeverMoves) {
  Io io;
  test::SteppedTime time;
  std::atomic<int> dialling{0};
  std::atomic<int> asked{0};
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  tuning.path_timeout = 10min;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  tuning.dial_hook = [&](const Endpoint&, Lane) {
    ++dialling;
    return std::string();
  };
  tuning.make_path = [&](const identity::NodeId&, Lane, std::chrono::milliseconds, std::function<void(std::string)>) { ++asked; };
  Node site(io, {}, incapable), hub(io, tuning);
  site.ignore_dial_requests = true;
  ASSERT_TRUE(call(site, hub.self).reply);
  ASSERT_TRUE(eventually([&] { return hub.client->has_route(site.self.id, Lane::control); }));
  Silent silent(io);
  auto connected = silent.take();
  std::future<CallOutcome> dial, reverse, path;
  std::future<void> stopped;
  // A red ends here, on the dial's bound, and not in a destructor.
  const AtExit unblock{[&] {
    time.advance(10min);
    silent.close();
  }};
  dial = begin_call(hub, silent.record());
  reverse = begin_call(hub, site.self, put_object, FrameType::foreground);
  membership::NodeRecord far;
  far.id = identity::NodeId::random();
  far.host = "127.0.0.1";
  far.port = 1;
  far.capabilities = membership::capabilities_default & ~membership::capability_inbound;
  hub.client->note_peer(far);
  path = begin_call(hub, far);
  ASSERT_TRUE(eventually([&] { return dialling == 1 && asked == 1 && hub.client->stats().dial_requests_sent == 1; }));
  // Those three are counted as each call is made. The waits themselves are under way once the dial has connected, so
  // its first stage has run and its name is resolved, and the site has heard the request to dial back; the path's
  // maker was asked by the count above.
  ASSERT_EQ(connected.wait_for(10s), std::future_status::ready) << "the dial did not reach the listener";
  ASSERT_TRUE(eventually([&] { return site.dial_requests_heard >= 1; })) << "the site did not hear the dial request";
  stopped = std::async(std::launch::async, [&] { hub.client->stop(); });
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on a clock that never moves";
  for (auto* told : {&dial, &reverse, &path}) {
    ASSERT_EQ(told->wait_for(10s), std::future_status::ready);
    const auto outcome = told->get();
    EXPECT_FALSE(outcome.reply);
    EXPECT_EQ(outcome.failure, "client stopped");
  }
}

// A dial ends at its abort (0.16.0). stop() gives each dial one abort and the dial's own bound is another; either
// can come where the dial has nothing open to close: before its first stage has run, or while its name is being
// resolved. The dial then went on, with nothing left to end it, and a peer that takes the connection and never
// answers held it, and stop(), for ever. The peer in each of these is one such, on a clock that only the test moves.
ClientOptions bounded_on(const contract::TimeSource& time) {
  ClientOptions tuning;
  tuning.time = &time;
  tuning.connect_timeout = 10min;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  return tuning;
}

TEST(ClientWaits, StopEndsADialWhoseFirstStageHasNotRun) {
  Io io;
  test::SteppedTime time;
  test::Gate parked;
  auto tuning = bounded_on(time);
  // Consulted once the dial is counted and before its first stage is dispatched: the caller is held there.
  tuning.dial_hook = [&](const Endpoint&, Lane) {
    parked.enter_and_wait();
    return std::string();
  };
  Silent silent(io);
  Node a(io, tuning);
  const auto peer = silent.record();
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto told = done->get_future();
  std::future<void> calling, stopped;
  const AtExit unblock{[&] {
    parked.open();
    time.advance(10min);
    silent.close();
  }};
  calling = std::async(std::launch::async, [&] {
    a.client->call(peer, message::members, Bytes(10, 1), FrameType::control, io.context.get_executor(),
                   [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  });
  ASSERT_TRUE(parked.wait_for_entries(1)) << "the dial did not reach its hook";
  stopped = std::async(std::launch::async, [&] { a.client->stop(); });
  // stop() fails the waiting call after it has given the dial its abort: the abort is ahead of the first stage.
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "stop() did not fail the call";
  EXPECT_EQ(told.get().failure, "client stopped");
  parked.open();
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on a dial whose abort came before its first stage";
}

TEST(ClientWaits, StopEndsADialWhoseNameIsStillBeingResolved) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  auto tuning = bounded_on(time);
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning);
  std::future<CallOutcome> told;
  std::future<void> stopped;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  told = begin_call(a, silent.record());
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  stopped = std::async(std::launch::async, [&] { a.client->stop(); });
  // stop() fails the waiting call after it has given the dial its abort: the abort is ahead of the name's answer.
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "stop() did not fail the call";
  EXPECT_EQ(told.get().failure, "client stopped");
  ASSERT_TRUE(names.answer({}, {silent.endpoint()}));
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on a dial whose abort came while its name was being resolved";
}

TEST(ClientWaits, ADialWhoseBoundPassesWhileItsNameIsResolvedFailsAsTimedOut) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  auto tuning = bounded_on(time);
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning);
  std::future<CallOutcome> told;
  std::future<void> stopped;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  told = begin_call(a, silent.record());
  // The bound is taken before the name is asked for.
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  // The step tells the bound on this thread, so its task is on the dial's strand before the name's answer is.
  time.advance(10min);
  ASSERT_TRUE(names.answer({}, {silent.endpoint()}));
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the dial went on past its bound, and nothing was left to end it";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("timed out"), std::string::npos) << outcome.failure;
  stopped = std::async(std::launch::async, [&] { a.client->stop(); });
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on a dial whose bound had passed";
}

// The step may come before the dial has taken its bound: the bound's point is read as the dial begins and the wait
// for it starts in the first stage, which sees a move made before it, so that order alone loses nothing. What it
// reaches is the loss above: the bound, due at once, ends the dial while its name is being resolved. This test is that
// order with that loss behind it, not a second cause.
TEST(ClientWaits, AStepBeforeTheBoundIsTakenStillEndsTheDialWhileItsNameIsResolved) {
  Io io;
  test::SteppedTime time;
  test::Gate parked;
  HeldResolver names;
  auto tuning = bounded_on(time);
  // Consulted once the bound's point is read and before the first stage, which takes the bound, is dispatched.
  tuning.dial_hook = [&](const Endpoint&, Lane) {
    parked.enter_and_wait();
    return std::string();
  };
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning);
  const auto peer = silent.record();
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto told = done->get_future();
  std::future<void> calling;
  const AtExit unblock{[&] {
    parked.open();
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  calling = std::async(std::launch::async, [&] {
    a.client->call(peer, message::members, Bytes(10, 1), FrameType::control, io.context.get_executor(),
                   [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  });
  ASSERT_TRUE(parked.wait_for_entries(1)) << "the dial did not reach its hook";
  time.advance(10min);
  parked.open();
  // The first stage takes the bound, which is already due, and then asks for the name: the bound's task is on the
  // dial's strand before the name's answer is.
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  ASSERT_TRUE(names.answer({}, {silent.endpoint()}));
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the step did not end the dial";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("timed out"), std::string::npos) << outcome.failure;
}

// The dial does not wait for its resolver to end (the coordinating session's ruling, 2026-12-24): a name that never
// arrives holds neither the bound nor stop(), and one that arrives late finds nothing of the dial to go on with.
TEST(ClientWaits, ADialsBoundEndsItThoughItsNameNeverArrives) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  auto tuning = bounded_on(time);
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning);
  auto reached = silent.take();
  std::future<CallOutcome> told;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  told = begin_call(a, silent.record());
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  time.advance(10min);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the dial's bound waited for its resolver";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("timed out"), std::string::npos) << outcome.failure;
  EXPECT_EQ(a.client->stats().dial_failures, 1u);
  // The name arrives late: the dial has ended, so it ends no second time and connects to nobody.
  ASSERT_TRUE(names.answer({}, {silent.endpoint()}));
  EXPECT_EQ(reached.wait_for(200ms), std::future_status::timeout) << "a dial that had ended went on to connect";
  EXPECT_EQ(a.client->stats().dial_failures, 1u);
}

// A client alone, so that it can be destroyed before the name arrives: what is left of the dial touches nothing of it.
TEST(ClientWaits, StopEndsADialThoughItsNameNeverArrives) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  membership::NodeRecord self;
  self.id = identity::NodeId::random();
  self.host = "127.0.0.1";
  auto options = bounded_on(time);
  options.resolve = names.seam();
  options.credentials = cluster_key(io.crypto.suite());
  options.routes = table();
  options.log = std::make_shared<status::NullSink>();
  options.local = [self] { return self; };
  Silent silent(io);
  auto client = std::make_unique<Client>(io.context, options);
  auto reached = silent.take();
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto told = done->get_future();
  std::future<void> stopped;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  client->call(silent.record(), message::members, Bytes(10, 1), FrameType::control, io.context.get_executor(),
               [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  stopped = std::async(std::launch::async, [&] { client->stop(); });
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "stop() did not fail the call";
  EXPECT_EQ(told.get().failure, "client stopped");
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited for the dial's resolver";
  client.reset();
  // The name arrives after the client has gone.
  ASSERT_TRUE(names.answer({}, {silent.endpoint()}));
  EXPECT_EQ(reached.wait_for(200ms), std::future_status::timeout) << "a dial that had ended went on to connect";
}

// The same abort, come before the first stage of a stream being adopted. No hook stands between adopt()'s counting
// the adoption and that stage, but the bound's start is read from the client's time there: the clock holds the reading.
TEST(ClientWaits, StopEndsAnAdoptionWhoseFirstStageHasNotRun) {
  Io io;
  ParkingTime time;
  auto tuning = bounded_on(time);
  // A call that stop() fails after it has given every dial and adoption its abort.
  tuning.call_fault = [](const std::optional<identity::NodeId>&, const Endpoint&, MessageType) { return CallFault::stall(); };
  Node a(io, tuning);
  // A stream whose other end never says a word.
  asio::ip::tcp::acceptor listener(io.context, {asio::ip::make_address("127.0.0.1"), 0});
  asio::ip::tcp::socket silent(io.context);
  silent.connect(listener.local_endpoint());
  asio::ip::tcp::socket adopted = listener.accept();
  const int family = adopted.local_endpoint().protocol().family();
  const int descriptor = adopted.release();
  membership::NodeRecord nobody;
  nobody.id = identity::NodeId::random();
  nobody.host = "127.0.0.1";
  nobody.port = 1;
  auto held = begin_call(a, nobody);
  auto done = std::make_shared<std::promise<std::string>>();
  auto told = done->get_future();
  std::future<void> adopting, stopped;
  const AtExit unblock{[&] {
    time.gate.open();
    time.stepped.advance(10min);
    boost::system::error_code ignored;
    silent.close(ignored);
  }};
  adopting = std::async(std::launch::async, [&] {
    time.park_this_thread();
    a.client->adopt(descriptor, family, identity::NodeId::random(), Lane::control, Role::acceptor, Purpose::relayed, PathToken{},
                    [done](std::string why) { done->set_value(std::move(why)); });
  });
  ASSERT_TRUE(time.gate.wait_for_entries(1)) << "adopt() no longer reads its time between counting the adoption and its first stage";
  stopped = std::async(std::launch::async, [&] { a.client->stop(); });
  ASSERT_EQ(held.wait_for(10s), std::future_status::ready) << "stop() did not fail the held call";
  EXPECT_EQ(held.get().failure, "client stopped");
  time.gate.open();
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on an adoption whose abort came before its first stage";
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(told.get(), "client stopped");
}

// The resolver the options name is the one a dial asks, and what it answers is what the dial connects to: the record
// here names a listener that never answers, and the name's answer the node that does.
TEST(Client, ADialAsksTheResolverItIsGivenAndConnectsToItsAnswer) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  auto tuning = bounded_on(time);
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning), b(io);
  auto named = b.self;
  named.port = silent.endpoint().port();
  std::future<CallOutcome> told;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  told = begin_call(a, named);
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  EXPECT_EQ(names.asked_for(), "127.0.0.1:" + std::to_string(named.port));
  ASSERT_TRUE(names.answer({}, {asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), b.self.port)}));
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the dial did not go on from its name's answer";
  EXPECT_TRUE(told.get().reply);
}

TEST(Client, AResolversFailureFailsTheDial) {
  Io io;
  test::SteppedTime time;
  HeldResolver names;
  auto tuning = bounded_on(time);
  tuning.resolve = names.seam();
  Silent silent(io);
  Node a(io, tuning);
  std::future<CallOutcome> told;
  const AtExit unblock{[&] {
    names.answer(asio::error::operation_aborted);
    time.advance(10min);
    silent.close();
  }};
  told = begin_call(a, silent.record());
  ASSERT_TRUE(names.wait_asked(1)) << "the dial did not ask for its name";
  ASSERT_TRUE(names.answer(asio::error::host_not_found));
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the dial did not end at its name's failure";
  const auto outcome = told.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("resolve: "), std::string::npos) << outcome.failure;
}

// The health loop's waits are on the client's time too (the maintainer, 2026-12-22, relayed: the
// heartbeat and the probe in 0.16.0). The clock here is looked at by a polling waiter once an hour of
// real time, so only a wait that the step itself wakes ends while the test runs.
constexpr auto never_polled = std::chrono::milliseconds(1h);

TEST(HealthWaits, TheHeartbeatComesOnTheStep) {
  Io io;
  test::SteppedTime time(never_polled);
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 10min;
  tuning.dead_after = 3h;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  EXPECT_EQ(a.client->stats().pings, 0u);
  time.advance(10min);
  EXPECT_TRUE(eventually([&] { return a.client->stats().pings >= 1; })) << "the step did not bring the heartbeat";
}

TEST(HealthWaits, APingsBoundEndsOnTheStep) {
  Io io;
  test::SteppedTime time(never_polled);
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 10min;
  tuning.dead_after = 30min;
  tuning.ping_attempts = 3;
  tuning.ping_retry_pause = 0ms;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1;
  time.advance(10min);
  ASSERT_TRUE(b.gate.wait_for_entries(1)) << "the step did not bring the heartbeat";
  // The attempt's ten minutes pass: it is abandoned and, with no pause, tried again.
  time.advance(10min);
  EXPECT_TRUE(eventually([&] { return a.client->stats().pings >= 2; })) << "the step did not end the ping's bound";
}

TEST(HealthWaits, ARetrysPauseEndsOnTheStep) {
  Io io;
  test::SteppedTime time(never_polled);
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 10min;
  tuning.dead_after = 3h;
  tuning.ping_retry_pause = 10min;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.refuse_pings = 1;
  time.advance(10min);
  ASSERT_TRUE(eventually([&] { return a.client->stats().pings >= 1; })) << "the step did not bring the heartbeat";
  // Nothing tells when the refusal's pause begins: each step after it ends it, none before.
  for (int i = 0; i < 10 && a.client->stats().pings < 2; ++i) {
    time.advance(10min);
    eventually([&] { return a.client->stats().pings >= 2; }, 200ms);
  }
  EXPECT_GE(a.client->stats().pings, 2u) << "no step ended the retry's pause";
}

// stop() ends the health loop's waits on a clock that never moves once the probe is out: the
// refused ping's retry waits out a pause no real timer reaches in the test.
TEST(HealthWaits, StopEndsAProbeOnAClockThatNeverMoves) {
  Io io;
  test::SteppedTime time(never_polled);
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 10min;
  tuning.dead_after = 3h;
  tuning.ping_retry_pause = 2min;
  Node a(io, tuning), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  b.hang_pings = 1;
  time.advance(10min);
  ASSERT_TRUE(b.gate.wait_for_entries(1)) << "the step did not bring the heartbeat";
  auto stopped = std::async(std::launch::async, [&] { a.client->stop(); });
  EXPECT_EQ(stopped.wait_for(10s), std::future_status::ready) << "stop() waited on a clock that never moves";
}

// A wait for a route (0.16.0, the route signal), told on the io's executor; shared, so a telling
// that comes after the test gave up reaches nothing of the test's frame.
struct RouteTold {
  std::shared_ptr<std::promise<bool>> promise = std::make_shared<std::promise<bool>>();
  std::future<bool> future = promise->get_future();
  std::function<void(bool)> told() {
    return [promise = promise](bool there) { promise->set_value(there); };
  }
};

ClientOptions on_still_time(test::SteppedTime& time) {
  ClientOptions tuning;
  tuning.time = &time;
  tuning.heartbeat = 1h;
  tuning.dead_after = 3h;
  return tuning;
}

// The route's coming tells its waiter, with no step of any clock: here the DATA lane a call dials.
TEST(RouteSignal, ARouteThatComesTellsItsWaiter) {
  Io io;
  test::SteppedTime time(never_polled);
  Node a(io, on_still_time(time)), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  ASSERT_FALSE(a.client->has_route(b.self.id, Lane::data));
  RouteTold wait;
  EXPECT_NE(a.client->when_route(b.self.id, Lane::data, io.context.get_executor(), wait.told()), 0u) << "told at once of a route not there";
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  ASSERT_EQ(wait.future.wait_for(10s), std::future_status::ready) << "the route came and its waiter was not told";
  EXPECT_TRUE(wait.future.get());
}

// A route already there is told at once, posted, and nothing is left waiting.
TEST(RouteSignal, ARouteAlreadyThereIsToldAtOnce) {
  Io io;
  test::SteppedTime time(never_polled);
  Node a(io, on_still_time(time)), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  RouteTold wait;
  EXPECT_EQ(a.client->when_route(b.self.id, Lane::control, io.context.get_executor(), wait.told()), 0u);
  ASSERT_EQ(wait.future.wait_for(10s), std::future_status::ready) << "a route already there was not told";
  EXPECT_TRUE(wait.future.get());
}

// stop() tells a wait no route came, on a clock that never moves.
TEST(RouteSignal, StopTellsAWaiterNoRouteCame) {
  Io io;
  test::SteppedTime time(never_polled);
  Node a(io, on_still_time(time)), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  RouteTold wait;
  (void)a.client->when_route(b.self.id, Lane::data, io.context.get_executor(), wait.told());
  a.client->stop();
  ASSERT_EQ(wait.future.wait_for(10s), std::future_status::ready) << "stop() did not tell the route's waiter";
  EXPECT_FALSE(wait.future.get());
}

// A wait let go is never told: neither the route's coming nor stop() reaches it.
TEST(RouteSignal, AWaitLetGoIsNeverTold) {
  Io io;
  test::SteppedTime time(never_polled);
  Node a(io, on_still_time(time)), b(io);
  ASSERT_TRUE(call(a, b.self).reply);
  RouteTold dropped, kept;
  a.client->drop_route_wait(a.client->when_route(b.self.id, Lane::data, io.context.get_executor(), dropped.told()));
  (void)a.client->when_route(b.self.id, Lane::data, io.context.get_executor(), kept.told());
  ASSERT_TRUE(call(a, b.self, put_object, FrameType::foreground, Bytes(10, 1)).reply);
  ASSERT_EQ(kept.future.wait_for(10s), std::future_status::ready) << "the route came and the kept waiter was not told";
  a.client->stop();
  // The waits of one route are told together, in the order registered, by one post: the kept one heard, so the
  // one let go would have been heard first.
  EXPECT_NE(dropped.future.wait_for(0s), std::future_status::ready) << "a wait let go was told";
}

}  // namespace
}  // namespace dannan::net
