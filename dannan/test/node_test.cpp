//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Dannan's node and dannan::Context: step 5's gate. A Dannan-only cluster
// in one process (membership both ways, telemetry, identity resets, the
// inbound resolution by dial-back, readiness), and a hosted system that is
// nothing but a counter running on it through the Context.

#include "dannan/node.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/strand.hpp>
#include <cerrno>
#include <fstream>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "dannan/agree/registers.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/clock_ceiling.h"
#include "dannan/identity/durable_file.h"
#include "dannan/identity/node_identity.h"
#include "dannan/identity/served_spaces.h"
#include "dannan/membership/agreed_roster.h"
#include "dannan/placement/roster.h"
#include "dannan/placement/roster_keeper.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/environment.h"
#include "dannan/test/fixtures/forged_certificate.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/hand_schedule.h"
#include "dannan/test/fixtures/ports.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/root_ports.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using sched::FrameType;

// The io and the crypto a test's nodes share: the stack's Suite (ML-DSA-65).
struct Io {
  crypto::openssl::StandardSuite crypto;
  test::RootPorts root{crypto.suite()};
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

identity::ClusterKey cluster_key(const std::filesystem::path& dir) {
  std::ofstream(dir / "cluster.key") << "node test";
  return test::load_cluster_key(dir / "cluster.key");
}

NodeConfig config(const std::filesystem::path& state, const std::optional<identity::ClusterKey>& key, std::vector<net::Endpoint> bootstrap = {}) {
  NodeConfig out;
  out.state_path = state;
  out.key = key;
  out.listen_host = "127.0.0.1";
  out.advertise_host = "127.0.0.1";
  out.port = 0;
  out.bootstrap = std::move(bootstrap);
  out.inbound = reach::Inbound::yes;
  out.heartbeat = 100ms;
  out.dead_after = 2s;
  out.telemetry_interval = 100ms;
  out.connect_timeout = 1s;
  out.version = "0.1.0-test";
  return out;
}

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds bound = 10s) {
  const auto until = std::chrono::steady_clock::now() + bound;
  while (std::chrono::steady_clock::now() < until) {
    if (condition()) return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

bool knows(const Node& node, const identity::NodeId& id) {
  const auto roster = node.context().nodes().active();
  return std::any_of(roster.begin(), roster.end(), [&](const membership::NodeRecord& n) { return n.id == id; });
}

struct Pair {
  Io io;
  test::TempDir dir;
  identity::ClusterKey key = cluster_key(dir.path());
  std::unique_ptr<Node> a;
  std::unique_ptr<Node> b;
  // `setup_a` runs before A starts: a hosted system registers its routes then. With
  // `genesis_on_a`, A alone is the agreement genesis set of both, and A's id is the lower, so A is
  // the first member of a set of the two and decides for it alone. `b_ports` gives B its own sink,
  // time or wall. `tune_a` changes A's settings.
  explicit Pair(const std::function<void(NodeConfig&)>& tune_b = {}, const std::function<void(Node&)>& setup_a = {}, bool genesis_on_a = false,
                test::RootPorts::With b_ports = {}, const std::function<void(NodeConfig&)>& tune_a = {}) {
    auto a_config = config(dir.path() / "a", key);
    if (tune_a) tune_a(a_config);
    if (genesis_on_a) {
      // An id is made with its state; a node built and dropped unstarted leaves it there. Both are
      // made here, and the state with the lower id becomes A's.
      auto lower = Node(io.context, io.root.ports(), a_config).context().identity().id();
      const auto other = Node(io.context, io.root.ports(), config(dir.path() / "b", key)).context().identity().id();
      if (other < lower) {
        std::filesystem::rename(dir.path() / "a", dir.path() / "swap");
        std::filesystem::rename(dir.path() / "b", dir.path() / "a");
        std::filesystem::rename(dir.path() / "swap", dir.path() / "b");
        lower = other;
      }
      a_config.agreement_genesis = {lower};
    }
    a = std::make_unique<Node>(io.context, io.root.ports(), a_config);
    if (setup_a) setup_a(*a);
    a->start();
    auto b_config = config(dir.path() / "b", key, {{"127.0.0.1", a->port()}});
    b_config.agreement_genesis = a_config.agreement_genesis;
    if (tune_b) tune_b(b_config);
    b = std::make_unique<Node>(io.context, io.root.ports(b_ports), b_config);
  }
  ~Pair() {
    if (b) b->stop();
    if (a) a->stop();
  }
};

// A node nobody could reach (inbound off, founding) is warned of and starts; refused only when the
// operator asks (0.13.0, the audit: a lone node in a test or a lab is legitimate). Relaying is on
// by default.
TEST(Node, AnUnreachableNodeIsWarnedOfAndStartsUnlessToldToRefuse) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto lonely = config(dir.path() / "lonely", key);
  lonely.inbound = reach::Inbound::no;
  auto log = std::make_shared<test::RecordingSink>();
  EXPECT_TRUE(lonely.relay);
  EXPECT_FALSE(lonely.refuse_unreachable_cluster);
  {
    Node node(io.context, io.root.ports({.log = log.get()}), lonely);
    EXPECT_NO_THROW(node.start());
    EXPECT_GE(log->count(status::LogLevel::warn, "starting anyway"), 1u);
    node.stop();
  }
  lonely.refuse_unreachable_cluster = true;
  Node strict(io.context, io.root.ports({.log = log.get()}), lonely);
  EXPECT_THROW(strict.start(), std::runtime_error);
}

// The true-time interval (0.13.0, Manannan's RRSIG windows): the wall time widened by the offset
// bound, and nothing while this node's clock is out of bounds.
TEST(Node, TrueTimeIsTheWallWidenedByTheBoundAndNothingOutOfBounds) {
  Io io;
  test::TempDir dir;
  test::SteppedWall wall(1793700000000ull);
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.clock_offset_bound = 2s;
  Node node(io.context, io.root.ports({.wall = &wall}), settings);
  const auto interval = node.context().time().true_time();
  ASSERT_TRUE(interval);
  EXPECT_EQ(interval->earliest_unix_ms, 1793700000000ull - 2000);
  EXPECT_EQ(interval->latest_unix_ms, 1793700000000ull + 2000);
  node.context().hlc().set_out_of_bounds(true);
  EXPECT_FALSE(node.context().time().true_time());
  node.context().hlc().set_out_of_bounds(false);
  EXPECT_TRUE(node.context().time().true_time());
}

// Level 0's paths need a worker and an observer (0.13.0, the audit: their counts are the node's):
// none is refused before anything is built.
TEST(Node, PathsWithNoWorkerOrObserverAreRefused) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto idle = config(dir.path() / "idle", key);
  idle.path_workers = 0;
  EXPECT_THROW(Node(io.context, io.root.ports(), idle), std::invalid_argument);
  auto blind = config(dir.path() / "blind", key);
  blind.path_observers = 0;
  EXPECT_THROW(Node(io.context, io.root.ports(), blind), std::invalid_argument);
}

// A queue that cannot hold the largest message its class may carry would refuse that message
// as too large (413) on every call: the node refuses its settings at startup instead, naming the
// queue's setting and the bound it must hold (the capacity ruling, 2026-12-13). A queue set
// exactly to that bound is accepted.
TEST(Node, AQueueThatCannotHoldTheLargestMessageIsRefusedAtStartup) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const auto refused_naming = [&](const std::string& name, const std::function<void(NodeConfig&)>& set, const std::string& setting, const std::string& bound) {
    auto bad = config(dir.path() / name, key);
    set(bad);
    try {
      Node node(io.context, io.root.ports(), bad);
      ADD_FAILURE() << name << ": accepted";
    } catch (const std::invalid_argument& e) {
      const std::string what = e.what();
      EXPECT_NE(what.find(setting), std::string::npos) << what;
      EXPECT_NE(what.find(bound), std::string::npos) << what;
    }
  };
  refused_naming(
      "control", [](NodeConfig& c) { c.limits.control_pending_bytes = c.session_limits.max_message_bytes - 1; }, "control_pending_bytes", "max_message_bytes");
  refused_naming(
      "data", [](NodeConfig& c) { c.limits.data_pending_bytes = c.session_limits.max_message_bytes - 1; }, "data_pending_bytes", "max_message_bytes");
  refused_naming(
      "ordered", [](NodeConfig& c) { c.limits.ordered_pending_bytes = c.session_limits.max_message_bytes - 1; }, "ordered_pending_bytes", "max_message_bytes");
  // Background work queues only the part of the ordered queue not kept for control.
  refused_naming(
      "background",
      [](NodeConfig& c) {
        c.limits.ordered_pending_bytes = c.session_limits.max_message_bytes + c.session_limits.max_message_bytes / 2;
        c.limits.ordered_control_share = 50;
      },
      "ordered_control_share", "max_message_bytes");
  refused_naming("fast", [](NodeConfig& c) { c.limits.fast_control_pending_bytes = c.roster_limits.max_bytes - 1; }, "fast_control_pending_bytes", "max_bytes");
  refused_naming(
      "raised", [](NodeConfig& c) { c.session_limits.max_message_bytes = c.limits.control_pending_bytes + 1; }, "control_pending_bytes", "max_message_bytes");

  // Exactly the bound is enough, and a share of 100 queues no background ordered work at all, as
  // its setting says, rather than being refused.
  auto exact = config(dir.path() / "exact", key);
  exact.limits.control_pending_bytes = exact.session_limits.max_message_bytes;
  exact.limits.data_pending_bytes = exact.session_limits.max_message_bytes;
  exact.limits.ordered_pending_bytes = exact.session_limits.max_message_bytes;
  exact.limits.ordered_control_share = 100;
  exact.limits.fast_control_pending_bytes = exact.roster_limits.max_bytes;
  EXPECT_NO_THROW(Node(io.context, io.root.ports(), exact));
  auto defaults = config(dir.path() / "defaults", key);
  EXPECT_NO_THROW(Node(io.context, io.root.ports(), defaults));
}

// A founding node and one that bootstraps from it: each lists the other,
// directly, and each has the other's telemetry.
TEST(Node, TwoNodesFormOneCluster) {
  Pair pair;
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  EXPECT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  EXPECT_TRUE(pair.a->context().nodes().directly_reachable(b));
  EXPECT_TRUE(eventually([&] {
    const auto all = pair.a->context().telemetry().all();
    return std::any_of(all.begin(), all.end(), [&](const status::Telemetry& t) { return t.node_id() == b && t.text(status::field::version) == "0.1.0-test"; });
  }));
  EXPECT_TRUE(eventually([&] { return pair.b->context().nodes().latency(a).has_value(); }));
}

// Several nodes in one process, each with its own root (Ath: one daemon on several clusters): two
// clusters of two, each on its own suite, ports, state and io, and each node with its own log. One
// knocks at the other cluster's door and is refused there; no roster, log or stop crosses over.
TEST(Node, TwoClustersInOneProcessTouchNothingOfEachOther) {
  test::TempDir dir;
  struct Side {
    Io io;
    identity::ClusterKey key;
    test::RecordingSink first_log;
    test::RecordingSink second_log;
    std::unique_ptr<Node> first;
    std::unique_ptr<Node> second;
    Side(const std::filesystem::path& at, std::string_view secret, std::vector<net::Endpoint> also) : key(key_in(at, secret)) {
      first = std::make_unique<Node>(io.context, io.root.ports({.log = &first_log}), config(at / "first", key, std::move(also)));
      first->start();
      second = std::make_unique<Node>(io.context, io.root.ports({.log = &second_log}), config(at / "second", key, {{"127.0.0.1", first->port()}}));
      second->start();
    }
    ~Side() { stop(); }
    static identity::ClusterKey key_in(const std::filesystem::path& at, std::string_view secret) {
      std::filesystem::create_directories(at);
      return test::write_cluster_key(at / "cluster.key", secret);
    }
    void stop() {
      second->stop();
      first->stop();
    }
    std::set<identity::NodeId> ids() const { return {first->context().identity().id(), second->context().identity().id()}; }
    bool says(std::string_view text) const { return (first_log.text() + second_log.text()).find(text) != std::string::npos; }
  };
  const auto roster = [](const Node& node) {
    std::set<identity::NodeId> ids;
    for (const auto& member : node.context().nodes().active()) ids.insert(member.id);
    return ids;
  };
  Side one(dir.path() / "one", "the first cluster", {});
  Side two(dir.path() / "two", "the second cluster", {{"127.0.0.1", one.first->port()}});
  const auto whole = [&](const Side& side) { return roster(*side.first) == side.ids() && roster(*side.second) == side.ids(); };
  EXPECT_TRUE(eventually([&] { return whole(one) && whole(two); }));
  // They have met, and nobody was let in.
  ASSERT_TRUE(eventually([&] { return one.first_log.text().find("wrong cluster") != std::string::npos; })) << one.first_log.text();
  EXPECT_TRUE(whole(one));
  EXPECT_TRUE(whole(two));
  for (const auto& id : one.ids()) EXPECT_FALSE(two.says(identity::to_string(id))) << "the second cluster's log names a node of the first";
  for (const auto& id : two.ids()) EXPECT_FALSE(one.says(identity::to_string(id))) << "the first cluster's log names a node of the second";
  // One stops; the other's nodes still hold each other, and its telemetry goes on.
  one.stop();
  const auto said = one.first_log.lines().size() + one.second_log.lines().size();
  const auto other = two.second->context().identity().id();
  const auto heard = [&]() -> uint64_t {
    for (const auto& telemetry : two.first->context().telemetry().all())
      if (telemetry.node_id() == other) return telemetry.sequence();
    return 0;
  };
  const auto before = heard();
  EXPECT_TRUE(eventually([&] { return heard() > before; }));
  EXPECT_TRUE(whole(two));
  EXPECT_TRUE(two.first->context().nodes().directly_reachable(other));
  EXPECT_EQ(one.first_log.lines().size() + one.second_log.lines().size(), said) << "a stopped node's log was written to";
}

// Large transfers go round the node's pool (0.11.0): a request's fragments and joined payload
// come from it and go back once the handler returns, and a reply goes back once written, so a
// second transfer of the size reuses what the first took.
TEST(Node, LargeTransfersGoRoundTheNodesBufferPool) {
  constexpr net::MessageType echo = net::message_type("test/echo");
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/echo", net::Lanes::data, net::Frames::not_control, false},
                             [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                               return net::Handled::processed({net::message::ok, request.payload, {}});
                             });
  });
  // The caller knows the type's wire rules too: its lane is DATA.
  pair.b->context().routes().add({"test/echo", net::Lanes::data, net::Frames::not_control, false}, {});
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.b, a); }));
  const auto peer = [&] {
    for (const auto& node : pair.b->context().nodes().active())
      if (node.id == a) return node;
    return membership::NodeRecord{};
  }();
  const net::Bytes payload(4 * 1024 * 1024, 0x42);
  for (int i = 0; i < 2; ++i) {
    const auto outcome = pair.b->context().routes().call_and_wait(peer, echo, payload, sched::FrameType::foreground, 10s);
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, payload);
  }
  const auto served = pair.a->context().buffers()->stats();
  EXPECT_GT(served.kept, 0u);
  EXPECT_GT(served.reused, 0u);
  EXPECT_LE(served.held_bytes, NodeConfig{}.transfer_buffers_bound);
}

// A node with another agreement slot table (another count, or another genesis set) is refused
// when it joins (the maintainer, 2026-11-16): the node it dials refuses the handshake and says why in its
// journal, and neither node lists the other. A matching node joins (TwoNodesFormOneCluster).
TEST(Node, ANodeWithAnotherSlotTableIsRefusedAtJoin) {
  const std::vector<std::function<void(NodeConfig&)>> others = {
      [](NodeConfig& config) { config.agreement_slots = 512; },
      [](NodeConfig& config) { config.agreement_genesis = {identity::NodeId::random()}; },
  };
  for (const auto& other : others) {
    Io io;
    test::TempDir dir;
    const auto key = cluster_key(dir.path());
    auto log = std::make_shared<test::RecordingSink>();
    auto a_config = config(dir.path() / "a", key);
    Node a(io.context, io.root.ports({.log = log.get()}), a_config);
    a.start();
    auto b_config = config(dir.path() / "b", key, {{"127.0.0.1", a.port()}});
    other(b_config);
    Node b(io.context, io.root.ports(), b_config);
    b.start();
    // B's dial is refused by A, which says why; B sees only the session end.
    const auto refused = b.context().routes().call_and_wait(net::Endpoint{"127.0.0.1", a.port()}, net::message::telemetry, {}, sched::FrameType::control, 5s);
    EXPECT_FALSE(refused.reply);
    EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "slot table") > 0; }));
    EXPECT_FALSE(knows(a, b.context().identity().id()));
    EXPECT_FALSE(knows(b, a.context().identity().id()));
    b.stop();
    a.stop();
  }
}

// Authenticates as the real one does. At the first tag computed once armed, another thread makes `change`,
// and the tag waits for it. A cluster key's handshake computes its tag over the hello or the ack after
// the node's record is encoded into it, so the change comes too late for the handshake to carry. The two meet through relaxed atomics alone, which order
// nothing, so TSan sees whatever the change and the signer's own thread share without a lock.
class MeetingMac final : public crypto::Mac {
 public:
  explicit MeetingMac(const crypto::Mac& real) : _real(real) {}

  void arm(std::function<void()> change) {
    _changer = std::jthread([this, change = std::move(change)](std::stop_token stop) {
      while (_step.load(std::memory_order_relaxed) != Step::asked) {
        if (stop.stop_requested()) return;
        std::this_thread::yield();
      }
      change();
      _step.store(Step::changed, std::memory_order_relaxed);
    });
    _step.store(Step::armed, std::memory_order_relaxed);
  }
  bool met() const { return _step.load(std::memory_order_relaxed) == Step::changed; }

  crypto::AlgorithmId id() const noexcept override { return _real.id(); }
  size_t size() const noexcept override { return _real.size(); }
  crypto::Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const override {
    auto armed = Step::armed;
    if (_step.compare_exchange_strong(armed, Step::asked, std::memory_order_relaxed))
      while (!met()) std::this_thread::yield();
    return _real.compute(key, data);
  }
  bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept override {
    return _real.verify(key, data, tag);
  }

 private:
  enum class Step { idle, armed, asked, changed };
  const crypto::Mac& _real;
  mutable std::atomic<Step> _step{Step::idle};
  std::jthread _changer;
};

// The shape of Lir's TSan report against 0.8.3 (run 43773090610): a node joins while both nodes' adverts
// change. A dial's handshake carries a copy of its node's record and the server observes the peer's; neither
// shares anything with the other or with the roster. Each node's advert is made to change while it computes
// the tag on its half of the handshake, when its record is already in it: the join completes, under TSan nothing races, and
// the change, which the handshake was too early to carry, still reaches the other node.
TEST(Node, NodesJoinWhileAdvertsChangeAndNothingIsShared) {
  std::atomic<bool> b_started{false};
  const crypto::openssl::StandardSuite crypto;
  const auto& s = crypto.suite();
  const net::Bytes before{1}, during{2, 2};
  MeetingMac a_tags(s.mac), b_tags(s.mac);
  const auto meeting = [&](const crypto::Mac& mac) {
    return crypto::Suite{s.entropy, s.exchange, s.identity, s.verifier, s.frames, s.kdf, mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
  };
  const auto a_suite = meeting(a_tags);
  const auto b_suite = meeting(b_tags);
  // Before the io, as every node's ports are: a wait of a stopped node may still read its clock there.
  test::RootPorts a_root(a_suite), b_root(b_suite);
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());

  Node a(io.context, a_root.ports(), config(dir.path() / "a", key));
  a.start();
  Node b(io.context, b_root.ports(), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  a.context().nodes().advertise("interest", before);
  b.context().nodes().advertise("interest", before);
  a_tags.arm([&] { a.context().nodes().advertise("interest", during); });
  b_tags.arm([&] {
    b_started.wait(false);
    b.context().nodes().advertise("interest", during);
  });
  b.start();
  b_started = true;
  b_started.notify_all();

  const auto sees = [&](const Node& at, const Node& other) {
    for (const auto& node : at.context().nodes().active())
      if (node.id == other.context().identity().id())
        if (const auto value = node.advert("interest")) return net::Bytes(value->begin(), value->end()) == during;
    return false;
  };
  EXPECT_TRUE(eventually([&] { return sees(a, b) && sees(b, a); }));
  EXPECT_TRUE(a_tags.met());
  EXPECT_TRUE(b_tags.met());
  b.stop();
  a.stop();
}

// Two nodes whose gossip is slow (a 30 s heartbeat), so only a push carries an advert
// within a test: B bootstraps from A, and each learns the other in the handshake.
struct SlowGossip {
  Io io;
  test::TempDir dir;
  identity::ClusterKey key = cluster_key(dir.path());
  std::unique_ptr<Node> a;
  std::unique_ptr<Node> b;
  SlowGossip() {
    auto a_config = config(dir.path() / "a", key);
    a_config.heartbeat = 30s;
    a_config.dead_after = 90s;
    a = std::make_unique<Node>(io.context, io.root.ports(), a_config);
    a->start();
    auto b_config = config(dir.path() / "b", key, {{"127.0.0.1", a->port()}});
    b_config.heartbeat = 30s;
    b_config.dead_after = 90s;
    b = std::make_unique<Node>(io.context, io.root.ports(), b_config);
    b->start();
  }
  ~SlowGossip() {
    if (b) b->stop();
    if (a) a->stop();
  }
  // `of`'s advert `key` as `at` holds it.
  static std::optional<net::Bytes> advert_at(Node& at, const identity::NodeId& of, const std::string& key) {
    for (const auto& record : at.context().nodes().active())
      if (record.id == of)
        if (const auto value = record.advert(key)) return net::Bytes(value->begin(), value->end());
    return std::nullopt;
  }
};

membership::Pushed pushed_now(const std::function<void(std::function<void(membership::Pushed)>)>& start) {
  auto told = std::make_shared<std::promise<membership::Pushed>>();
  start([told](membership::Pushed pushed) { told->set_value(std::move(pushed)); });
  auto future = told->get_future();
  if (future.wait_for(30s) != std::future_status::ready) return {};
  return future.get();
}

// Nodes::advertise with a deadline (the maintainer, 2026-11-16, for Lir): the changed record goes to
// every active peer at once and each merges it before answering, so when `done` says a
// peer holds it, it does; a withdrawal the same; a peer that is gone is named as missed.
TEST(Node, APushedAdvertIsHeldByEveryPeerBeforeItIsDone) {
  SlowGossip cluster;
  const auto a = cluster.a->context().identity().id();
  const auto b = cluster.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*cluster.a, b) && knows(*cluster.b, a); }));
  const net::Bytes value{1, 2, 3};
  const auto set = pushed_now([&](auto done) { cluster.a->context().nodes().advertise("lir.interest", value, 5s, cluster.io.context.get_executor(), done); });
  EXPECT_EQ(set.held, std::vector<identity::NodeId>{b});
  EXPECT_TRUE(set.missed.empty());
  EXPECT_EQ(SlowGossip::advert_at(*cluster.b, a, "lir.interest"), value);

  const auto cleared =
      pushed_now([&](auto done) { cluster.a->context().nodes().advertise("lir.interest", std::nullopt, 5s, cluster.io.context.get_executor(), done); });
  EXPECT_EQ(cleared.held, std::vector<identity::NodeId>{b});
  EXPECT_FALSE(SlowGossip::advert_at(*cluster.b, a, "lir.interest"));

  cluster.b->stop();
  const auto gone = pushed_now([&](auto done) { cluster.a->context().nodes().advertise("lir.interest", value, 2s, cluster.io.context.get_executor(), done); });
  EXPECT_TRUE(gone.held.empty());
  ASSERT_EQ(gone.missed.size(), 1u);
  EXPECT_EQ(gone.missed[0].first, b);
  EXPECT_FALSE(gone.missed[0].second.empty());
}

// Lir's window (2026-11-16): a subscription's interest travelled at the heartbeat's pace, so
// a publish just after a SUBACK went nowhere. Subscribed with a deadline, the interest is
// held by the publisher before `done`, and the very next publish reaches the subscriber.
TEST(Node, ASubscriptionHeldBeforeItsDoneGetsTheNextPublish) {
  SlowGossip cluster;
  const auto a = cluster.a->context().identity().id();
  const auto b = cluster.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*cluster.a, b) && knows(*cluster.b, a); }));
  cluster.a->context().channels().open("events", net::Delivery::stream);
  cluster.b->context().channels().open("events", net::Delivery::stream);
  auto received = std::make_shared<std::promise<std::string>>();
  const auto subscribed = pushed_now([&](auto done) {
    (void)cluster.b->context().channels().subscribe(
        "events", "sensors/", cluster.io.context.get_executor(),
        [received](const net::ChannelMessage& message) { received->set_value(std::string(message.payload.begin(), message.payload.end())); }, 5s,
        cluster.io.context.get_executor(), done);
  });
  EXPECT_EQ(subscribed.held, std::vector<identity::NodeId>{a});
  const auto published = cluster.a->context().channels().publish("events", "sensors/1", net::Bytes{'h', 'i'});
  EXPECT_NE(std::find(published.to.begin(), published.to.end(), b), published.to.end());
  auto message = received->get_future();
  ASSERT_EQ(message.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(message.get(), "hi");
}

// A node stopped while its io ran may be destroyed after the io has stopped (Louhi,
// 2026-11-16): its client's second stop, from the destructor, has nothing left to wait for,
// and must not post to an io that will never run it.
TEST(Node, ANodeStoppedThenDestroyedAfterItsIoStopsDoesNotHang) {
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  asio::io_context context;
  auto work = asio::make_work_guard(context);
  std::vector<std::thread> threads;
  for (int i = 0; i < 2; ++i) threads.emplace_back([&] { context.run(); });
  const crypto::openssl::StandardSuite crypto;
  test::RootPorts root{crypto.suite()};
  auto node = std::make_unique<Node>(context, root.ports(), config(dir.path() / "a", key));
  node->start();
  node->stop();
  work.reset();
  context.stop();
  for (auto& thread : threads) thread.join();
  // On a thread of its own, so a hang fails this test rather than the suite.
  auto destroyed = std::make_shared<std::promise<void>>();
  std::thread([destroyed, held = node.release()] {
    delete held;
    destroyed->set_value();
  }).detach();
  EXPECT_EQ(destroyed->get_future().wait_for(10s), std::future_status::ready);
}

// The transport writes through the sink the node was given, so a hosted
// system's own sink keeps its line format.
TEST(Node, TheTransportWritesThroughTheNodesSink) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair({}, {}, false, {.log = log.get()});
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::info, "node connection outbound peer=") >= 1; }));
}

TEST(Node, ADialHookInTheConfigRefusesADial) {
  std::atomic<int> refused{0};
  Pair pair([&](NodeConfig& b) {
    b.dial_hook = [&](const net::Endpoint&, net::Lane) {
      ++refused;
      return std::string("link is down");
    };
  });
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return refused.load() >= 1; }));
  EXPECT_FALSE(knows(*pair.b, pair.a->context().identity().id()));
}

// The memory limit, as Macha's configuration has it: every part shrinks by the
// same fraction, the hosted system's included, and one warning is logged.
TEST(Node, TheMemoryLimitShrinksEveryPartAndWarnsOnce) {
  test::TempDir dir;
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.memory_limit_bytes = 400ull << 20;
  settings.memory_bytes = 600ull << 20;
  settings.control_reserve_bytes = 60ull << 20;
  settings.foreground_reserve_bytes = 60ull << 20;
  settings.loader_reserve_bytes = 60ull << 20;
  settings.reassembly_reserve_bytes = 60ull << 20;
  std::vector<sched::MemoryPart> hosted{{"cache", 200ull << 20}};
  fit_memory_limit(settings, hosted);
  EXPECT_EQ(hosted[0].bytes, 100ull << 20);
  EXPECT_EQ(settings.memory_bytes, 300ull << 20);
  EXPECT_EQ(settings.control_reserve_bytes, 30ull << 20);
  Node node(io.context, io.root.ports({.log = log.get()}), settings);
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY OVER LIMIT: the configured parts total 800M, over runtime.memory_bytes 400M"), 1u);
  EXPECT_EQ(log->count(status::LogLevel::warn, "cache 200M to 100M"), 1u);
}

TEST(Node, ANodeWithNoHostedPartsFitsItselfAndUnderTheLimitNothingShrinks) {
  test::TempDir dir;
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.memory_limit_bytes = 1ull << 40;
  {
    Node roomy(io.context, io.root.ports({.log = log.get()}), settings);
  }
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY OVER LIMIT"), 0u);
  settings.memory_limit_bytes = 100ull << 20;
  settings.state_path = dir.path() / "b";
  Node tight(io.context, io.root.ports({.log = log.get()}), settings);
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY OVER LIMIT"), 1u);
}

// The background floors give way to foreground's largest message, and never in silence: a warning names what was
// configured and what is in force, and the ledger's figures show it.
TEST(Node, FloorsLoweredForTheLargestMessageAreSaidAndShown) {
  constexpr uint64_t mib = 1ull << 20;
  test::TempDir dir;
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.memory_bytes = 240 * mib;
  settings.control_reserve_bytes = settings.foreground_reserve_bytes = settings.loader_reserve_bytes = settings.reassembly_reserve_bytes = 20 * mib;
  ASSERT_EQ(settings.session_limits.max_message_bytes, 128 * mib);
  Node node(io.context, io.root.ports({.log = log.get()}), settings);
  // A tenth each of the 180 MiB beside the reserves fits; the bound's half does not leave 128 of 200.
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY FLOORS LOWERED at the configured shares"), 0u);
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY FLOORS LOWERED at the shares' bound: loader 75497472 to "), 1u);
  EXPECT_EQ(node.context().budget().stats().loader_floor_bytes, 18 * mib);

  auto repair = node.context().shares().demand(sched::WorkClass::loader, "repair");
  repair.set(1000);
  const auto stats = node.context().budget().stats();
  EXPECT_LT(stats.loader_floor_bytes, 72 * mib);
  EXPECT_LE(stats.loader_floor_bytes + stats.speculative_floor_bytes, 72 * mib);
  EXPECT_GT(stats.loader_floor_bytes, 56 * mib);
  EXPECT_TRUE(node.memory().try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::bulk_frame, 128 * mib));
}

// A unit of work a class declares is one it can always hold: with every other share raised as far as it goes, the largest
// unit accepted is granted on an idle node, and foreground may declare its largest message.
TEST(Node, AUnitDeclaredFitsHoweverHighTheSharesAreRaised) {
  constexpr uint64_t mib = 1ull << 20;
  test::TempDir dir;
  Io io;
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.memory_bytes = 240 * mib;
  settings.control_reserve_bytes = settings.foreground_reserve_bytes = settings.loader_reserve_bytes = settings.reassembly_reserve_bytes = 20 * mib;
  Node node(io.context, io.root.ports(), settings);
  auto& budget = node.context().budget();
  const auto accepts = [&](sched::WorkClass work, uint64_t bytes) {
    try {
      budget.declare(work, bytes);
      return true;
    } catch (const std::invalid_argument&) {
      return false;
    }
  };
  EXPECT_TRUE(accepts(sched::WorkClass::foreground, settings.session_limits.max_message_bytes));
  using sched::WorkClass;
  for (const auto work : {WorkClass::control, WorkClass::foreground, WorkClass::loader, WorkClass::speculative})
    for (const auto raised : {WorkClass::loader, WorkClass::speculative}) {
      if (raised == work) continue;
      uint64_t largest = 0;
      while (accepts(work, largest + mib)) largest += mib;
      ASSERT_GT(largest, 0u) << sched::work_class_name(work);
      auto demand = node.context().shares().demand(raised, "test");
      demand.set(1000);
      EXPECT_TRUE(budget.reserve(work, largest)) << sched::work_class_name(work) << " with " << sched::work_class_name(raised) << " raised: " << largest / mib
                                                 << " MiB";
    }
}

TEST(Node, FloorsThatFitAreNotWarnedOf) {
  test::TempDir dir;
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  Node node(io.context, io.root.ports({.log = log.get()}), config(dir.path() / "a", cluster_key(dir.path())));
  EXPECT_EQ(log->count(status::LogLevel::warn, "MEMORY FLOORS LOWERED"), 0u);
}

// The node's one wait guard, reached through the Context, logs through its sink.
TEST(Node, TheWaitGuardIsTheNodesOwn) {
  auto log = std::make_shared<test::RecordingSink>();
  test::TempDir dir;
  Io io;
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  Node node(io.context, io.root.ports({.log = log.get()}), settings);
  const sched::WorkContext context(sched::FrameType::control, {}, nullptr, "a test", sched::Waits::none);
  EXPECT_FALSE(node.context().wait_guard().enter(context, sched::Waits::network, "a blocking thing"));
  EXPECT_EQ(node.context().wait_guard().violations(), 1u);
  EXPECT_EQ(log->count(status::LogLevel::warn, "a blocking thing"), 1u);
}

TEST(Node, ObservationsAreWrittenFromTheStart) {
  test::TempDir dir;
  Io io;
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.observation_interval = 10ms;
  settings.observation_gauges = [] { return std::map<std::string, uint64_t>{{"parked", 7}}; };
  Node node(io.context, io.root.ports(), settings);
  node.start();
  const auto path = dir.path() / "a" / "observation" / "observations.jsonl";
  const auto contents = [&] {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  EXPECT_TRUE(eventually([&] {
    const auto text = contents();
    return text.find("0.1.0-test") != std::string::npos && text.find("parked") != std::string::npos;
  })) << contents();
  node.stop();
}

TEST(Node, ObservationsCanBeTurnedOff) {
  test::TempDir dir;
  Io io;
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.observation_interval = 0ms;
  Node node(io.context, io.root.ports(), settings);
  node.start();
  node.stop();
  EXPECT_FALSE(std::filesystem::exists(dir.path() / "a" / "observation" / "observations.jsonl"));
}

// A forced refresh runs now, on the node's loop rather than the caller's thread,
// and answers on the caller's executor; a node not running answers empty.
TEST(Node, APublicConnectivityRefreshRunsWhenAskedAndAnswersOnTheExecutor) {
  test::TempDir dir;
  Io io;
  std::atomic<int> probes{0};
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.heartbeat = 1h;
  settings.connectivity.check.enabled = false;
  settings.self_probe = [&](const net::Endpoint&, std::chrono::milliseconds, std::string&) {
    ++probes;
    return true;
  };
  Node node(io.context, io.root.ports(), settings);
  const auto ask = [&] {
    std::promise<std::optional<reach::PublicConnectivityStatus>> answer;
    auto future = answer.get_future();
    node.context().nodes().refresh_public_connectivity(true, true, io.context.get_executor(), [&](auto status) { answer.set_value(std::move(status)); });
    EXPECT_EQ(future.wait_for(10s), std::future_status::ready);
    return future.get();
  };
  EXPECT_FALSE(ask().has_value());
  node.start();
  const auto asked = probes.load();
  EXPECT_TRUE(ask().has_value());
  EXPECT_GT(probes.load(), asked);
  node.stop();
  EXPECT_FALSE(ask().has_value());
}

// The peers' view by the node's own adapter (0.16.0, design section 4): B dials A afresh and takes
// the address A saw its dial come from, here loopback, and never calls the lookup.
TEST(Node, TheExternalAddressIsTheOneAPeerSawTheProbeComeFrom) {
  std::atomic<int> lookups{0};
  Pair pair([&](NodeConfig& b) {
    b.connectivity.external_ip.enabled = true;
    b.connectivity.external_ip.family = reach::AddressFamily::v4;
    b.external_ip = [&](std::chrono::milliseconds, reach::AddressFamily) {
      ++lookups;
      return std::string("192.0.2.200");
    };
  });
  pair.b->start();
  ASSERT_TRUE(eventually([&] {
    const auto status = pair.b->connectivity();
    return status && status->external_ip.source == "peers";
  })) << pair.b->connectivity()->external_ip.error;
  const auto status = *pair.b->connectivity();
  EXPECT_EQ(status.external_ip.address, "127.0.0.1");
  EXPECT_EQ(status.external_ip.peers_answered, 1u);
  EXPECT_EQ(lookups.load(), 0);
}

// Who a node is - its id, its durability epoch and its boot id - is drawn from its own Suite's
// entropy: two nodes whose roots gave one seed are one another's likeness.
TEST(Node, WhoItIsIsDrawnFromItsSuitesEntropy) {
  // Each node's root, kept past the io: a wait of a stopped node may still read its clock there.
  struct Root {
    Root(const crypto::Suite& s, uint64_t seed)
        : entropy(seed), suite{entropy, s.exchange, s.identity, s.verifier, s.frames, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1} {}
    test::SeededEntropy entropy;
    const crypto::Suite suite;
    test::RootPorts ports{suite};
  };
  const crypto::openssl::StandardSuite crypto;
  std::list<Root> roots;
  Io io;
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << "entropy";
  const auto key = test::load_cluster_key(dir.path() / "k");
  struct Who {
    identity::NodeId id, epoch, boot;
    bool operator==(const Who&) const = default;
  };
  const auto made = [&](const std::string& name, uint64_t seed) {
    Node node(io.context, roots.emplace_back(crypto.suite(), seed).ports.ports(), config(dir.path() / name, key));
    node.start();
    EXPECT_TRUE(eventually([&] {
      node.context().telemetry().refresh();
      return node.context().telemetry().local().has_value();
    }));
    const auto& identity = node.context().identity();
    const Who who{identity.id(), identity.durability_epoch(), node.context().telemetry().local()->boot_id()};
    node.stop();
    return who;
  };
  const auto one = made("a", 1);
  EXPECT_EQ(one, made("b", 1));
  EXPECT_NE(one, made("c", 2));
  EXPECT_NE(one.boot, one.epoch);
}

// Gossip waits out its cap however much demand there is: wakes sample the local
// record, and only the injected second lets one out.
TEST(Node, GossipWaitsOutItsCapHoweverMuchDemandThereIs) {
  test::SteppedTime time;
  Pair pair([&](NodeConfig& b) { b.telemetry_interval = 1h; }, {}, false, {.time = &time});
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return pair.b->context().nodes().directly_reachable(pair.a->context().identity().id()); }));
  const auto seen_at_a = [&]() -> uint64_t {
    for (const auto& record : pair.a->context().telemetry().all())
      if (record.node_id() == b) return record.sequence();
    return 0;
  };
  const auto local = [&] { return pair.b->context().telemetry().local()->sequence(); };
  ASSERT_TRUE(eventually([&] {
    time.advance(1s);
    pair.b->context().telemetry().refresh();
    return seen_at_a() > 0;
  }));
  // Time stands still from here. A tick or two lets out what the last step
  // allowed; after that the record moves on and the gossip does not.
  const auto settling = local();
  ASSERT_TRUE(eventually([&] {
    pair.b->context().telemetry().refresh();
    return local() > settling + 2;
  }));
  std::this_thread::sleep_for(50ms);
  const auto before = local();
  ASSERT_TRUE(eventually([&] {
    pair.b->context().telemetry().refresh();
    return local() > before + 5;
  }));
  std::this_thread::sleep_for(50ms);
  EXPECT_LE(seen_at_a(), before);
  // Read before the step: what it lets out may be sampled before a later wake
  // moves the record on, and then nothing more goes until time moves again.
  // Each try steps again: the round a step allows is best effort, and sends
  // nothing while the route table is busy, so one round may go nowhere.
  const auto after = local();
  EXPECT_TRUE(eventually([&] {
    time.advance(1s);
    pair.b->context().telemetry().refresh();
    return seen_at_a() >= after;
  }));
}

// A peer is told of this node on observing it, not at the next interval.
TEST(Node, APeerObservationGossipsSoonerThanTheInterval) {
  Pair pair([](NodeConfig& b) { b.telemetry_interval = 1h; });
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  EXPECT_TRUE(eventually([&] {
    const auto all = pair.a->context().telemetry().all();
    return std::any_of(all.begin(), all.end(), [&](const status::Telemetry& record) { return record.node_id() == b; });
  }));
}

// A node watches no call unless asked; a call asks for itself.
TEST(Node, ACallIsWatchedOnlyIfItAsks) {
  EXPECT_EQ(NodeConfig{}.control_no_progress, 0ms);
  EXPECT_EQ(NodeConfig{}.data_no_progress, 0ms);
  EXPECT_EQ(NodeConfig{}.control_stall_notice, 0ms);
  EXPECT_EQ(NodeConfig{}.data_stall_notice, 0ms);
  constexpr net::MessageType held = net::message_type("test/held");
  test::Gate gate;
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/held", net::Lanes::control, net::Frames::control_only, false},
                             [&](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                               gate.enter_and_wait();
                               return net::Handled::processed({net::message::ok, request.payload, {}});
                             });
  });
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.b, a); }));
  const net::Endpoint at{"127.0.0.1", pair.a->port()};
  const auto watched = pair.b->context().routes().call_and_wait(at, held, {}, sched::FrameType::control, 10s, net::CallWatch{100ms, std::nullopt});
  EXPECT_FALSE(watched.reply);
  EXPECT_NE(watched.failure.find("cancelled for retry"), std::string::npos) << watched.failure;
  std::thread opener([&] {
    std::this_thread::sleep_for(300ms);
    gate.open();
  });
  const auto unwatched = pair.b->context().routes().call_and_wait(at, held, {}, sched::FrameType::control, 10s);
  opener.join();
  EXPECT_TRUE(unwatched.reply) << unwatched.failure;
}

// The owners' test seam (P6): which of B's calls its fault takes, set once A is
// up: the calls to one peer of the types named. The node's own calls (its
// membership exchange) are never named, so they go on.
struct FaultPlan {
  std::mutex mutex;
  std::optional<identity::NodeId> peer;
  std::set<net::MessageType> types;
  net::CallFault fault;
  std::atomic<int> taken{0};

  void set(identity::NodeId to, std::set<net::MessageType> of, net::CallFault what) {
    std::lock_guard lock(mutex);
    peer = to;
    types = std::move(of);
    fault = std::move(what);
  }
  static std::function<net::CallFault(const std::optional<identity::NodeId>&, const net::Endpoint&, net::MessageType)> hook(std::shared_ptr<FaultPlan> plan) {
    return [plan](const std::optional<identity::NodeId>& to, const net::Endpoint&, net::MessageType of) {
      std::lock_guard lock(plan->mutex);
      if (plan->fault.kind == net::CallFault::Kind::none || to != plan->peer || !plan->types.contains(of)) return net::CallFault{};
      ++plan->taken;
      return plan->fault;
    };
  }
};

// The node's record of `id`, once it lists it as active.
std::optional<membership::NodeRecord> record_of(const Node& node, const identity::NodeId& id) {
  for (const auto& each : node.context().nodes().active())
    if (each.id == id) return each;
  return std::nullopt;
}

// Two types on A that count their calls, for the fault's tests.
constexpr net::MessageType faulted_type = net::message_type("test/faulted");
constexpr net::MessageType passed_type = net::message_type("test/passed");
std::function<void(Node&)> counted_types(std::atomic<int>& handled) {
  return [&handled](Node& a) {
    for (const auto type : {faulted_type, passed_type})
      a.context().routes().add({type == faulted_type ? "test/faulted" : "test/passed", net::Lanes::control, net::Frames::control_only, false},
                               [&handled](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                                 ++handled;
                                 return net::Handled::processed({net::message::ok, request.payload, {}});
                               });
  };
}

// A refused call fails at once with the fault's reason and never reaches the
// peer, by record and by an address the node has met; another type passes.
TEST(Node, ACallFaultRefusesACallByPeerAndTypeBeforeTheWire) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  plan->set(a, {faulted_type}, net::CallFault::refuse("link refused by the test"));
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  const auto record = *record_of(*pair.b, a);
  // The passed type first: its call connects B's client to A, so A's address is one B has met.
  // Made later, the address call raced the node's own first connection and could go out unknown
  // (TSan in 0.10.1's gate on the build cluster).
  const auto passed = pair.b->context().routes().call_and_wait(record, passed_type, {}, FrameType::control, 5s);
  EXPECT_TRUE(passed.reply) << passed.failure;
  const auto refused = pair.b->context().routes().call_and_wait(record, faulted_type, {}, FrameType::control, 5s);
  EXPECT_FALSE(refused.reply);
  EXPECT_EQ(refused.failure, "link refused by the test");
  const auto by_address = pair.b->context().routes().call_and_wait(net::Endpoint{"127.0.0.1", pair.a->port()}, faulted_type, {}, FrameType::control, 5s);
  EXPECT_EQ(by_address.failure, "link refused by the test");
  EXPECT_EQ(handled.load(), 1);
  EXPECT_EQ(plan->taken.load(), 2);
}

// An answered call ends at once with the fault's reply, as if the peer had sent
// it, and never reaches the peer; another type passes.
TEST(Node, ACallFaultAnswersACallWithItsReplyBeforeTheWire) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  plan->set(a, {faulted_type}, net::CallFault::answer(net::error_reply(413, "too_large", "larger than the test allows")));
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  const auto record = *record_of(*pair.b, a);
  const auto passed = pair.b->context().routes().call_and_wait(record, passed_type, {}, FrameType::control, 5s);
  EXPECT_TRUE(passed.reply) << passed.failure;
  const auto answered = pair.b->context().routes().call_and_wait(record, faulted_type, {}, FrameType::control, 5s);
  ASSERT_TRUE(answered.reply) << answered.failure;
  EXPECT_TRUE(answered.failure.empty());
  EXPECT_EQ(answered.reply->type, net::message::error);
  const auto refusal = net::refusal_of(*answered.reply);
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->status, 413);
  EXPECT_EQ(refusal->code, "too_large");
  EXPECT_EQ(handled.load(), 1);
  EXPECT_EQ(plan->taken.load(), 1);
}

// A stalled call is held unanswered, as one to a dead link: its idleness grows
// from when it was made, nothing reaches the peer, and its deadline ends it.
TEST(Node, AStalledCallIsHeldUnansweredUntilItsDeadline) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  plan->set(a, {faulted_type}, net::CallFault::stall());
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  auto outcome = std::make_shared<std::promise<net::CallOutcome>>();
  auto ended = outcome->get_future();
  const auto handle = pair.b->context().routes().call(*record_of(*pair.b, a), faulted_type, {}, FrameType::control, 600ms, pair.io.context.get_executor(),
                                                      [outcome](net::CallOutcome out) { outcome->set_value(std::move(out)); });
  EXPECT_EQ(pair.b->stalled_calls(), 1u);
  EXPECT_TRUE(eventually([&] { return handle->idle_for() >= 200ms; }));
  ASSERT_EQ(ended.wait_for(10s), std::future_status::ready);
  const auto out = ended.get();
  EXPECT_FALSE(out.reply);
  EXPECT_NE(out.failure.find("deadline of 600 ms"), std::string::npos) << out.failure;
  EXPECT_EQ(pair.b->stalled_calls(), 0u);
  EXPECT_EQ(handled.load(), 0);
}

// Slow peers (0.13.0, item 8, Lir's L2): a push with a per-peer bound is not held to the deadline by
// a peer that does not answer; that peer is named slow, apart from the missed. Without the bound
// the same push waits for it until the deadline and calls it missed.
TEST(Node, APushIsNotHeldByASlowPeerPastItsBound) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  plan->set(a, {net::message::members}, net::CallFault::stall());
  const auto push = [&](std::optional<net::PeerBound> bound) {
    auto told = std::make_shared<std::promise<membership::Pushed>>();
    auto future = told->get_future();
    const auto done = [told](membership::Pushed pushed) { told->set_value(std::move(pushed)); };
    if (bound)
      pair.b->context().nodes().advertise("test.slow", net::Bytes{1}, 5s, *bound, pair.io.context.get_executor(), done);
    else
      pair.b->context().nodes().advertise("test.slow", net::Bytes{2}, 600ms, pair.io.context.get_executor(), done);
    EXPECT_EQ(future.wait_for(10s), std::future_status::ready);
    return future.get();
  };
  net::PeerBound bound;
  bound.per_peer = 200ms;
  const auto started = std::chrono::steady_clock::now();
  const auto bounded = push(bound);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
  EXPECT_EQ(bounded.slow, std::vector<identity::NodeId>{a});
  EXPECT_TRUE(bounded.missed.empty());
  EXPECT_TRUE(bounded.held.empty());
  const auto unbounded = push(std::nullopt);
  EXPECT_TRUE(unbounded.slow.empty());
  ASSERT_EQ(unbounded.missed.size(), 1u);
  EXPECT_EQ(unbounded.missed[0].first, a);
}

// A stalled call is watched as a placed one is: its no-progress watch cancels
// it for retry, long before its deadline.
TEST(Node, AStalledCallIsCancelledByItsWatch) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  plan->set(a, {faulted_type}, net::CallFault::stall());
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  const auto began = std::chrono::steady_clock::now();
  const auto watched =
      pair.b->context().routes().call_and_wait(*record_of(*pair.b, a), faulted_type, {}, FrameType::control, 20s, net::CallWatch{150ms, std::nullopt});
  EXPECT_LT(std::chrono::steady_clock::now() - began, 10s);
  EXPECT_FALSE(watched.reply);
  EXPECT_NE(watched.failure.find("cancelled for retry"), std::string::npos) << watched.failure;
  EXPECT_EQ(pair.b->stalled_calls(), 0u);
  EXPECT_EQ(handled.load(), 0);
}

// Releasing a stall fails the calls it holds, as a link that timed out, and
// stopping the node's calls fails those held after.
TEST(Node, ReleasingAStallFailsItsHeldCallsAndCancellingFailsTheRest) {
  std::atomic<int> handled{0};
  auto plan = std::make_shared<FaultPlan>();
  Pair pair([&](NodeConfig& b) { b.call_fault = FaultPlan::hook(plan); }, counted_types(handled));
  const auto a = pair.a->context().identity().id();
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return record_of(*pair.b, a).has_value(); }));
  const auto record = *record_of(*pair.b, a);
  // Every call to A of both types from here.
  plan->set(a, {faulted_type, passed_type}, net::CallFault::stall());
  std::vector<std::shared_ptr<std::promise<net::CallOutcome>>> outcomes;
  std::vector<std::future<net::CallOutcome>> ends;
  const auto place = [&](net::MessageType type) {
    auto outcome = std::make_shared<std::promise<net::CallOutcome>>();
    ends.push_back(outcome->get_future());
    outcomes.push_back(outcome);
    pair.b->context().routes().call(record, type, {}, FrameType::control, 30s, pair.io.context.get_executor(),
                                    [outcome](net::CallOutcome out) { outcome->set_value(std::move(out)); });
  };
  place(faulted_type);
  place(passed_type);
  EXPECT_EQ(pair.b->stalled_calls(), 2u);
  EXPECT_EQ(pair.b->release_stalled_calls(identity::NodeId::random()), 0u);
  EXPECT_EQ(pair.b->release_stalled_calls(a), 2u);
  for (size_t i = 0; i < 2; ++i) {
    ASSERT_EQ(ends[i].wait_for(10s), std::future_status::ready);
    EXPECT_EQ(ends[i].get().failure, "stall released");
  }
  place(faulted_type);
  EXPECT_EQ(pair.b->stalled_calls(), 1u);
  pair.b->cancel_outbound_calls();
  ASSERT_EQ(ends[2].wait_for(10s), std::future_status::ready);
  EXPECT_EQ(ends[2].get().failure, "client stopped");
  EXPECT_EQ(pair.b->stalled_calls(), 0u);
  EXPECT_EQ(handled.load(), 0);
}

// A hosted system's handler may answer later (P8): bound with
// bind_deferred, it keeps the request's Answer and gives it from another
// thread; the caller on the other node gets that reply, and a request it
// drops is refused rather than left to the caller's deadline.
TEST(Node, AHostedHandlerAnswersLaterFromAnotherThread) {
  constexpr net::MessageType later = net::message_type("test/later");
  std::mutex mutex;
  std::vector<net::Answer> kept;
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/later", net::Lanes::data, net::Frames::not_control, false});
    a.context().routes().bind_deferred(later, [&](const membership::NodeRecord&, sched::FrameType, const net::Message& request, net::Answer& answer) {
      if (request.payload == net::Bytes{0}) return net::Handled::deferred();  // dropped: answer stays in the call
      std::lock_guard lock(mutex);
      kept.push_back(std::move(answer));
      return net::Handled::deferred();
    });
  });
  // Both ends know the type: its lane is the caller's to choose.
  pair.b->context().routes().add({"test/later", net::Lanes::data, net::Frames::not_control, false});
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.b, a); }));
  const net::Endpoint at{"127.0.0.1", pair.a->port()};
  std::thread committer([&] {
    for (int spin = 0; spin < 2000; ++spin) {
      {
        std::lock_guard lock(mutex);
        if (!kept.empty()) {
          kept.front()(net::Message{net::message::ok, net::Bytes{7}, {}});
          kept.clear();
          return;
        }
      }
      std::this_thread::sleep_for(5ms);
    }
  });
  const auto answered = pair.b->context().routes().call_and_wait(at, later, net::Bytes{1}, sched::FrameType::foreground, 10s);
  committer.join();
  {
    std::lock_guard lock(mutex);
    EXPECT_TRUE(kept.empty()) << kept.size() << " kept but never answered";
  }
  ASSERT_TRUE(answered.reply) << answered.failure;
  EXPECT_EQ(answered.reply->payload, net::Bytes{7});
  const auto dropped = pair.b->context().routes().call_and_wait(at, later, net::Bytes{0}, sched::FrameType::foreground, 10s);
  ASSERT_TRUE(dropped.reply) << dropped.failure;
  const auto refusal = net::refusal_of(*dropped.reply);
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->code, "abandoned");
}

// The node's inbound answer is read through a const node, as a host's Status
// page holds it.
TEST(Node, TheInboundAnswerReadsThroughAConstNode) {
  Pair pair;
  const Node& a = *pair.a;
  EXPECT_EQ(a.inbound().capable(), pair.a->inbound().capable());
  EXPECT_EQ(a.inbound().state().source, pair.a->inbound().state().source);
}

// Asking the loops to stop returns at once; stop() afterwards still finishes it.
TEST(Node, RequestStopAsksAndStopFinishes) {
  Pair pair;
  pair.b->start();
  pair.b->request_stop();
  pair.b->request_stop();
  pair.b->stop();
  EXPECT_TRUE(pair.b->context().readiness().control_plane_online() == false);
}

TEST(Node, ThreadsAreRecordedInDiagnostics) {
  Pair pair;
  std::set<std::string> names;
  EXPECT_TRUE(eventually([&] {
    names.clear();
    for (const auto& thread : pair.a->context().threads().statuses()) names.insert(thread.name);
    return names.contains("net-rpc-control-worker") && names.contains("net-rpc-metadata-worker") && names.contains("reach-path-worker");
  }));
}

// Each node names the other as its seed: they settle on one session a lane and stop
// dialling.
TEST(Node, MutualSeedsSettleOnOneSessionAndStopDialling) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const uint16_t first_port = test::free_port();
  const uint16_t second_port = test::free_port();
  auto a_config = config(dir.path() / "a", key, {{"127.0.0.1", second_port}});
  a_config.port = first_port;
  auto b_config = config(dir.path() / "b", key, {{"127.0.0.1", first_port}});
  b_config.port = second_port;
  Node a(io.context, io.root.ports(), a_config), b(io.context, io.root.ports(), b_config);
  a.start();
  b.start();
  const auto a_id = a.context().identity().id();
  const auto b_id = b.context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(a, b_id) && knows(b, a_id); }));
  ASSERT_TRUE(eventually([&] { return a.diagnostics().work.sessions == 1 || b.diagnostics().work.sessions == 1; }));
  // Quiet: several heartbeats pass, and neither dials again.
  std::this_thread::sleep_for(300ms);
  const auto a_dials = a.diagnostics().client.dials;
  const auto b_dials = b.diagnostics().client.dials;
  std::this_thread::sleep_for(1s);
  EXPECT_EQ(a.diagnostics().client.dials, a_dials);
  EXPECT_EQ(b.diagnostics().client.dials, b_dials);
  EXPECT_LE(a.diagnostics().work.sessions + b.diagnostics().work.sessions, 2u);
  b.stop();
  a.stop();
}

// What one node says it sent is what the other says it received, class by class.
TEST(Node, TrafficAgreesAcrossTwoNodesByClass) {
  constexpr net::MessageType echo = net::message_type("test/echo");
  Pair pair({}, [&](Node& a) {
    a.context().routes().add(
        {"test/echo", net::Lanes::both, net::Frames::any, false},
        [](const membership::NodeRecord&, sched::FrameType, const net::Message&) { return net::Handled::processed({net::message::ok, {}, {}}); });
  });
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return knows(*pair.b, pair.a->context().identity().id()); }));
  const net::Endpoint at{"127.0.0.1", pair.a->port()};
  const auto outcome = pair.b->context().routes().call_and_wait(at, echo, net::Bytes(10000, 1), sched::FrameType::foreground, 10s);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  const auto index = static_cast<size_t>(sched::FrameType::foreground);
  // One request of 10,000 bytes and its overhead, and an empty reply.
  EXPECT_TRUE(eventually([&] {
    const auto sent = pair.b->diagnostics().traffic;
    const auto got = pair.a->diagnostics().traffic;
    return sent.out_bytes[index] == got.in_bytes[index] && sent.in_bytes[index] == got.out_bytes[index];
  }));
  EXPECT_EQ(pair.b->diagnostics().traffic.out_bytes[index], 10060u);
}

// A name given up is not registered again by mistake.
TEST(Node, ARetiredMessageNameIsRefused) {
  test::TempDir dir;
  Io io;
  Node node(io.context, io.root.ports(), config(dir.path() / "a", cluster_key(dir.path())));
  node.context().routes().retire("test/taken");
  EXPECT_THROW(node.context().routes().add({"test/taken", net::Lanes::control, net::Frames::control_only, false}), std::invalid_argument);
  EXPECT_THROW(node.context().routes().retire("ping"), std::invalid_argument);
  node.start();
  EXPECT_THROW(node.context().routes().retire("test/other"), std::logic_error);
  node.stop();
}

// Over real dial-backs: a node nobody can reach goes incapable once confirmed, keeps
// that across a restart, and comes back once its address works.
TEST(Node, AnUnreachableAutomaticNodeGoesIncapableAndPeersStopDialling) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto hub_config = config(dir.path() / "hub", key);
  hub_config.dial_back_min_interval = 10ms;
  Node hub(io.context, io.root.ports(), hub_config);
  hub.start();
  const uint16_t site_port = test::free_port();
  const auto site_settings = [&](const std::string& advertised) {
    auto out = config(dir.path() / "site", key, {{"127.0.0.1", hub.port()}});
    out.inbound = reach::Inbound::automatic;
    out.port = site_port;
    out.advertise_host = advertised;
    out.reprobe_while_capable = 100ms;
    out.reprobe_while_incapable = 100ms;
    return out;
  };
  identity::NodeId site_id;
  {
    Node site(io.context, io.root.ports(), site_settings("192.0.2.1"));
    site_id = site.context().identity().id();
    site.start();
    EXPECT_TRUE(eventually([&] { return !site.context().nodes().inbound_capable(site_id); }, 30s));
    EXPECT_TRUE(eventually([&] { return !hub.context().nodes().inbound_capable(site_id); }, 30s));
    site.stop();
  }
  {
    Node site(io.context, io.root.ports(), site_settings("127.0.0.1"));
    EXPECT_FALSE(site.context().nodes().inbound_capable(site_id));
    site.start();
    EXPECT_TRUE(eventually([&] { return site.context().nodes().inbound_capable(site_id); }, 30s));
    EXPECT_TRUE(eventually([&] { return hub.context().nodes().inbound_capable(site_id); }, 30s));
    site.stop();
  }
  hub.stop();
}

TEST(Node, WhatTheNodeDoesIsJournalled) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair([&](NodeConfig& b) { b.bootstrap.push_back({"127.0.0.1", test::free_port()}); }, {}, false, {.log = log.get()});
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "bootstrap: ") >= 1; }));
  membership::IdentityReset reset;
  reset.host = "192.0.2.9";
  reset.port = 7;
  reset.epoch = 3;
  reset.reset_by = pair.b->context().identity().id();
  reset.reason = "testing";
  EXPECT_TRUE(pair.b->context().nodes().apply_identity_reset(reset));
  EXPECT_EQ(log->count(status::LogLevel::info, "node identity association reset scope=[192.0.2.9]:7 stale_node_id=<any> epoch=3"), 1u);
  EXPECT_EQ(log->count(status::LogLevel::info, "reason=testing"), 1u);
}

TEST(Node, ACorruptPersistedFileIsSaidAndSurvived) {
  test::TempDir dir;
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  std::filesystem::create_directories(dir.path() / "a" / "connectivity");
  std::filesystem::create_directories(dir.path() / "a" / "telemetry");
  std::ofstream(dir.path() / "a" / "connectivity" / "inbound.bin") << "not this";
  std::ofstream(dir.path() / "a" / "telemetry" / "last-known.bin") << "not this";
  auto settings = config(dir.path() / "a", cluster_key(dir.path()));
  settings.inbound = reach::Inbound::automatic;
  Node node(io.context, io.root.ports({.log = log.get()}), settings);
  EXPECT_EQ(log->count(status::LogLevel::warn, "inbound resolution ignored: "), 1u);
  EXPECT_EQ(log->count(status::LogLevel::warn, "persisted telemetry ignored: "), 1u);
}

// Status reads Macha's names for the three loops; ruling B, 2026-11-05.
// P4: the node's worker pool runs with the node, and a hosted system's own pool
// runs beside it on the node's gates, its threads under the node's supervision.
TEST(Node, TheNodesPoolRunsWithItAndAHostedPoolBesideIt) {
  std::atomic<int> ran{0};
  Pair pair;
  ASSERT_TRUE(pair.a->context().workers().submit(sched::WorkContext(FrameType::foreground), [&](sched::WorkerPool::Turn&) { ++ran; }).accepted);
  sched::WorkerPoolConfig own;
  own.threads = 1;
  own.name = "hash";
  own.reserve = {0, 0, 0, 0};
  // The node runs on real time here, so the hosted pool does too.
  const contract::SteadyTimeSource steady;
  sched::WorkerPool hashing(own, pair.a->context().gates(), &steady, &pair.a->context().threads());
  hashing.start();
  ASSERT_TRUE(hashing.submit(sched::WorkContext(FrameType::foreground), [&](sched::WorkerPool::Turn&) { ++ran; }).accepted);
  EXPECT_TRUE(eventually([&] { return ran.load() == 2; }));
  std::set<std::string> names;
  for (const auto& thread : pair.a->context().threads().statuses()) names.insert(thread.name);
  EXPECT_TRUE(names.contains("work-0"));
  EXPECT_TRUE(names.contains("hash-0"));
  EXPECT_EQ(&pair.a->context().gates().gate(sched::WorkClass::speculative), &pair.a->gates().gate(sched::WorkClass::speculative));
  hashing.stop();
  pair.a->stop();
  EXPECT_EQ(pair.a->context().workers().submit(sched::WorkContext(FrameType::foreground), [](sched::WorkerPool::Turn&) {}).why,
            sched::WorkerPool::Refused::stopped);
}

// The gates keep their own time, apart from the node's: a hosted system's pacing
// tests step it while the node runs on real time (Macha's review).
TEST(Node, TheGatesRunOnTheirOwnTime) {
  test::SteppedTime paced;
  Pair pair([&](NodeConfig& b) { b.gate_time = &paced; });
  pair.b->start();
  auto& gate = pair.b->context().gates().gate(sched::WorkClass::speculative);
  gate.set_contended([] { return true; });
  gate.started();
  paced.advance(10ms);
  // The node's tenth by default, more than the gate's own 95:5: 10 ms earns 90 ms, in the gates' time alone.
  EXPECT_EQ(gate.finished(), 90ms);
  EXPECT_EQ(gate.rest(), 90ms);
  paced.advance(90ms);
  EXPECT_EQ(gate.rest(), 0ms);
  gate.set_contended({});
}

TEST(Node, TheLoopsCarryTheirNames) {
  Pair pair;
  std::set<std::string> names;
  EXPECT_TRUE(eventually([&] {
    names.clear();
    for (const auto& thread : pair.a->context().threads().statuses()) names.insert(thread.name);
    return names.contains("cluster-telemetry") && names.contains("cluster-maintenance") && names.contains("cluster-connectivity");
  }));
  EXPECT_FALSE(names.contains("node-telemetry"));
}

// The record reports the transport's counts, not a guess from the peers it knows.
TEST(Node, TheTelemetryRecordCarriesTheTransportsCounts) {
  Pair pair;
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  EXPECT_TRUE(eventually([&] {
    const auto local = pair.b->context().telemetry().local();
    return local && local->u64(status::field::connections_created) >= 1 && local->u64(status::field::connections_canonical) >= 1;
  }));
  (void)b;
}

// A hosted system that is nothing but a counter: a user type registered
// through the Context, called across the cluster, its count in Status.
TEST(Node, ACounterRunsOnIt) {
  constexpr net::MessageType add = net::message_type("test/counter_add");
  Pair pair({}, [&](Node& a) {
    std::atomic<uint64_t>* total = &a.context().status().counter("counter.total");
    a.context().routes().add({"test/counter_add", net::Lanes::control, net::Frames::control_only, false},
                             [total](const membership::NodeRecord&, FrameType, const net::Message& request) {
                               net::Reader reader(request.payload);
                               const auto amount = reader.u64();
                               total->fetch_add(amount);
                               net::Writer writer;
                               writer.u64(total->load());
                               return net::Handled::processed({net::message::ok, writer.take(), {}});
                             });
    // A core type is not a hosted system's to take.
    EXPECT_THROW(a.context().routes().add({"ping", net::Lanes::control, net::Frames::any, false}, {}), std::invalid_argument);
  });
  pair.b->context().routes().add({"test/counter_add", net::Lanes::control, net::Frames::control_only, false},
                                 [](const membership::NodeRecord&, FrameType, const net::Message&) { return net::Handled::unrecognised(); });
  pair.b->start();
  const auto a = pair.a->context().nodes().self();
  for (uint64_t i = 1; i <= 5; ++i) {
    std::promise<net::CallOutcome> done;
    net::Writer amount;
    amount.u64(i);
    pair.b->context().routes().call(a, add, amount.take(), FrameType::control, 5s, pair.io.context.get_executor(),
                                    [&](net::CallOutcome outcome) { done.set_value(std::move(outcome)); });
    const auto outcome = done.get_future().get();
    ASSERT_TRUE(outcome.reply) << outcome.failure;
  }
  EXPECT_EQ(pair.a->context().status().snapshot().counters.at("counter.total"), 15u);
  // Routes are fixed once a node has started.
  EXPECT_THROW(pair.a->context().routes().add({"test/late", net::Lanes::control, net::Frames::any, false}, {}), std::logic_error);
}

// A call never waits past its deadline.
TEST(Node, ACallEndsAtItsDeadline) {
  constexpr net::MessageType slow = net::message_type("test/slow");
  std::promise<void> release;
  auto released = release.get_future().share();
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/slow", net::Lanes::control, net::Frames::control_only, false},
                             [released](const membership::NodeRecord&, FrameType, const net::Message&) {
                               released.wait();
                               return net::Handled::processed();
                             });
  });
  pair.b->start();
  std::promise<net::CallOutcome> done;
  const auto started = std::chrono::steady_clock::now();
  pair.b->context().routes().call(pair.a->context().nodes().self(), slow, {}, FrameType::control, 300ms, pair.io.context.get_executor(),
                                  [&](net::CallOutcome outcome) { done.set_value(std::move(outcome)); });
  const auto outcome = done.get_future().get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("deadline"), std::string::npos) << outcome.failure;
  EXPECT_LT(std::chrono::steady_clock::now() - started, 2s);
  release.set_value();
}

// A call whose deadline passes is cancelled, not left running: it holds no
// reply slot after it (Dagda asked, 2026-11-04).
TEST(Node, ACallFreesItsReplySlotAtItsDeadline) {
  constexpr net::MessageType slow = net::message_type("test/slow");
  std::promise<void> release;
  auto released = release.get_future().share();
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/slow", net::Lanes::control, net::Frames::control_only, false},
                             [released](const membership::NodeRecord&, FrameType, const net::Message&) {
                               released.wait();
                               return net::Handled::processed();
                             });
  });
  pair.b->start();
  // Placed first, so the deadline below finds the call pending on a session.
  std::promise<net::CallOutcome> done;
  auto handle = pair.b->context().routes().call(pair.a->context().nodes().self(), slow, {}, FrameType::control, 1500ms, pair.io.context.get_executor(),
                                                [&](net::CallOutcome outcome) { done.set_value(std::move(outcome)); });
  EXPECT_TRUE(eventually([&] { return handle->idle_for() != std::chrono::milliseconds::max(); }));
  const auto outcome = done.get_future().get();
  EXPECT_NE(outcome.failure.find("deadline"), std::string::npos) << outcome.failure;
  EXPECT_TRUE(eventually([&] { return handle->idle_for() == std::chrono::milliseconds::max(); }));
  release.set_value();
}

// The node's time source and executor reach the hosted system.
TEST(Node, TheContextGivesTheTimeSourceAndExecutor) {
  struct Fixed final : contract::TimeSource {
    contract::TimePoint now() const noexcept override { return contract::TimePoint(1h); }
  } fixed;
  std::promise<void> ran;
  Pair pair({}, {}, false, {.time = &fixed});
  auto& time = pair.b->context().time();
  EXPECT_EQ(&time.source(), &fixed);
  EXPECT_EQ(time.source().now(), contract::TimePoint(1h));
  boost::asio::post(time.executor(), [&] { ran.set_value(); });
  EXPECT_EQ(ran.get_future().wait_for(5s), std::future_status::ready);
}

// A stopped node has ended every wait it began on its clock: none reads it after stop() returns, so the clock need
// outlive the node, not the io's threads (audit fix 3, which takes back dc549b32's wider rule). Every wait here looks
// at the clock each millisecond, so one left running looks many times in the half second the io runs on after the stop.
// The clock is made before the io, the owner's order (dc549b32's fixture orders, which stay): the mend does not rest
// on it, as this test fails with that order as it is when stop() leaves after()'s waits running.
TEST(Node, AStoppedNodeReadsItsClockNoMore) {
  struct Counted final : contract::TimeSource {
    std::atomic<bool> stopped{false};
    mutable std::atomic<int> after{0};
    contract::TimePoint now() const noexcept override {
      if (stopped.load()) ++after;
      return contract::Clock::now();
    }
    std::chrono::milliseconds wake_within(std::chrono::milliseconds) const noexcept override { return 1ms; }
  } time;
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  Node a(io.context, io.root.ports({.time = &time}), config(dir.path() / "a", key));
  a.start();
  Node b(io.context, io.root.ports({.time = &time}), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  b.start();
  ASSERT_TRUE(eventually([&] { return b.context().nodes().directly_reachable(a.context().identity().id()); }));
  b.stop();
  a.stop();
  time.stopped = true;
  // The window a left wait would look in; the io's four threads run on through it.
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(time.after.load(), 0);
}

// A wait asked of a stopped node is refused: it begins nothing on the clock, not even the look that would set its end,
// its task never runs, and the cancel it is given may still be called.
TEST(Node, AStoppedNodeBeginsNoWaitOnItsClock) {
  struct Counted final : contract::TimeSource {
    std::atomic<bool> stopped{false};
    mutable std::atomic<int> after{0};
    contract::TimePoint now() const noexcept override {
      if (stopped.load()) ++after;
      return contract::Clock::now();
    }
    std::chrono::milliseconds wake_within(std::chrono::milliseconds) const noexcept override { return 1ms; }
  } time;
  Io io;
  test::TempDir dir;
  Node a(io.context, io.root.ports({.time = &time}), config(dir.path() / "a", cluster_key(dir.path())));
  a.start();
  a.stop();
  time.stopped = true;
  std::atomic<bool> ran{false};
  const auto cancel = a.context().time().after(1ms, [&] { ran = true; });
  EXPECT_EQ(time.after.load(), 0);
  // The window its task and its looks would run in, were it begun.
  std::this_thread::sleep_for(200ms);
  EXPECT_FALSE(ran.load());
  EXPECT_EQ(time.after.load(), 0);
  cancel();
}

// Telemetry's phase follows readiness: recovering until every declared
// plane is ready.
TEST(Node, ThePhaseFollowsTheDeclaredPlanes) {
  Pair pair([](NodeConfig& c) { c.planes = {"metadata"}; });
  pair.b->start();
  EXPECT_EQ(pair.b->readiness().phase(), status::Phase::recovering);
  EXPECT_TRUE(eventually([&] { return pair.b->context().telemetry().local() && pair.b->context().telemetry().local()->phase() == status::Phase::recovering; }));
  pair.b->readiness().ready("metadata");
  EXPECT_EQ(pair.b->readiness().phase(), status::Phase::ready);
  EXPECT_TRUE(eventually([&] { return pair.b->context().telemetry().local()->phase() == status::Phase::ready; }));
}

// Item 7: the node's record advertises its health. Draining at once; a worse health only once it
// has held for health_hold; back to ready at once, the advert gone. Its peer reads it.
TEST(Node, ItsRecordAdvertisesItsHealthAfterTheHold) {
  Pair pair([](NodeConfig& c) {
    c.health_hold = 300ms;
    c.telemetry_interval = 250ms;
  });
  pair.b->start();
  const auto advertised = [&](status::Health health) {
    return eventually([&] {
      const auto self = pair.b->context().nodes().self();
      return status::health_of(self) == health;
    });
  };
  auto& readiness = pair.b->context().readiness();
  ASSERT_TRUE(advertised(status::Health::ready));
  readiness.drain(true, "retiring");
  EXPECT_TRUE(advertised(status::Health::draining));
  readiness.drain(false);
  EXPECT_TRUE(advertised(status::Health::ready));
  readiness.set("test.store", status::Health::not_ready, "not caught up");
  EXPECT_EQ(readiness.health(), status::Health::not_ready);
  EXPECT_TRUE(advertised(status::Health::not_ready));
  const auto checks = readiness.checks();
  EXPECT_TRUE(
      std::any_of(checks.begin(), checks.end(), [](const auto& check) { return check.name == "dannan.clock" && check.health == status::Health::ready; }));
  readiness.clear("test.store");
  EXPECT_TRUE(advertised(status::Health::ready));
  EXPECT_FALSE(pair.b->context().nodes().self().adverts.contains(status::health_advert));
}

// The partition design (2026-12-08), step 3: a drain gives up this node's vote first, so its own
// reading is leaving the moment drain() returns, before any record is said; then its record carries
// dannan.leaving, a drain under a worse check included; drain(false) takes both back.
TEST(Node, ADrainGivesUpTheVoteBeforeTheRecordSaysSo) {
  Pair pair([](NodeConfig& c) { c.telemetry_interval = 250ms; });
  pair.b->start();
  auto& readiness = pair.b->context().readiness();
  auto& nodes = pair.b->context().nodes();
  const auto leaving_said = [&](bool said) { return eventually([&] { return membership::leaving_of(nodes.self()) == said; }); };
  ASSERT_TRUE(eventually([&] { return nodes.partition().reading == membership::Reading::whole; }));
  readiness.set("test.store", status::Health::not_ready, "not caught up");
  readiness.drain(true, "retiring");
  EXPECT_EQ(nodes.partition().reading, membership::Reading::leaving) << "at once";
  EXPECT_FALSE(nodes.partition().majority);
  EXPECT_TRUE(leaving_said(true)) << "said though health reads not_ready";
  readiness.drain(false);
  EXPECT_NE(nodes.partition().reading, membership::Reading::leaving);
  EXPECT_TRUE(leaving_said(false));
  EXPECT_FALSE(nodes.self().adverts.contains(membership::leaving_advert));
}

// The admin kit's members list (0.16.0, Tir Admin's docs/admin-api.md, "What Dannan answers"): each
// member's vote in the agreed roster. This node's drain is its vote given up at once, as partition()
// reads it; a peer's is its record's word, once heard; drain(false) gives both back.
TEST(Node, VotesNameEachMembersVoteAndThisNodesDrainAtOnce) {
  Pair pair;
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  using membership::Vote;
  const std::map<identity::NodeId, Vote> both_voting{{a, Vote::voting}, {b, Vote::voting}};
  ASSERT_TRUE(eventually([&] { return pair.b->votes() == both_voting && pair.a->votes() == both_voting; }));
  pair.b->context().readiness().drain(true, "retiring");
  EXPECT_EQ(pair.b->votes().at(b), Vote::leaving) << "at once";
  EXPECT_EQ(pair.b->votes().at(a), Vote::voting);
  EXPECT_TRUE(eventually([&] { return pair.a->votes().at(b) == Vote::leaving; })) << "heard from its record";
  pair.b->context().readiness().drain(false);
  EXPECT_EQ(pair.b->votes().at(b), Vote::voting);
  EXPECT_TRUE(eventually([&] { return pair.a->votes() == both_voting; }));
}

// A hosted system declares its own planes through the Context before the
// node starts, beside those NodeConfig lists; once started, the planes are
// fixed (Dagda asked, 2026-11-04).
TEST(Node, AHostedSystemDeclaresItsPlanesBeforeStart) {
  Pair pair([](NodeConfig& c) { c.planes = {"metadata"}; });
  auto& readiness = pair.b->context().readiness();
  readiness.declare("dagda.store");
  readiness.declare("metadata");
  EXPECT_THROW(readiness.declare(""), std::invalid_argument);
  pair.b->start();
  EXPECT_THROW(readiness.declare("late"), std::logic_error);
  readiness.ready("metadata");
  EXPECT_EQ(readiness.phase(), status::Phase::recovering);
  readiness.ready("dagda.store");
  EXPECT_EQ(readiness.phase(), status::Phase::ready);
}

// A reset made on one node reaches its peers.
TEST(Node, AnIdentityResetPropagates) {
  Pair pair;
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return knows(*pair.a, pair.b->context().identity().id()); }));
  membership::IdentityReset reset;
  reset.host = "10.9.9.9";
  reset.port = 7437;
  reset.epoch = 1;
  reset.reset_unix_ms = 1;
  reset.reason = "disk replaced";
  pair.a->propagate_identity_reset(reset, 5s);
  EXPECT_TRUE(eventually([&] { return !pair.b->membership().identity_resets().empty(); }));
}

// `automatic`: a peer dials back and the node learns it is capable.
TEST(Node, AnAutomaticNodeIsResolvedByDialBack) {
  Pair pair([](NodeConfig& c) { c.inbound = reach::Inbound::automatic; });
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return pair.b->inbound().state().source.starts_with("probe:"); }));
  EXPECT_TRUE(pair.b->inbound().capable());
}

// A declared unit of work the ledger cannot hold is refused at start.
TEST(Node, ABudgetBelowOneUnitIsRefused) {
  Pair pair;
  auto& budget = pair.a->context().budget();
  EXPECT_NO_THROW(budget.declare(sched::WorkClass::foreground, 1 << 20));
  EXPECT_THROW(budget.declare(sched::WorkClass::foreground, 1ull << 40), std::invalid_argument);
  auto lease = budget.reserve(sched::WorkClass::foreground, 4096);
  ASSERT_TRUE(lease);
  EXPECT_EQ(lease->bytes(), 4096u);
}

// A hosted system's charges show under its own owner; Dannan's owners are not
// its to name (Dagda's ask: its reads show as object payload).
TEST(Node, ABudgetChargesTheHostedOwnerNamed) {
  Pair pair;
  auto& budget = pair.a->context().budget();
  const auto payload = budget.add_owner("test/payload");
  EXPECT_EQ(payload, sched::memory_owner("test/payload"));
  auto lease = budget.reserve(sched::WorkClass::foreground, payload, 4096);
  ASSERT_TRUE(lease);
  EXPECT_EQ(budget.stats().owner_bytes.at(payload), 4096u);
  EXPECT_EQ(budget.stats().owner_names.at(payload), "test/payload");
  EXPECT_THROW((void)budget.add_owner("payload"), std::invalid_argument);
  lease.reset();
  const auto after = budget.stats().owner_bytes;
  EXPECT_TRUE(!after.contains(payload) || after.at(payload) == 0u);
  EXPECT_THROW((void)budget.reserve(sched::WorkClass::foreground, sched::MemoryOwner::rpc_frame, 1), std::invalid_argument);
  EXPECT_THROW((void)budget.acquire(sched::WorkClass::foreground, sched::MemoryOwner::rpc_frame, 1, contract::Clock::now() + 1s), std::invalid_argument);
  // No call waits without a deadline.
  EXPECT_THROW((void)budget.acquire(sched::WorkClass::foreground, payload, 1, contract::TimePoint{}), std::invalid_argument);
}

// A hosted system is told why the ledger gave it nothing, by each of its calls (0.16.0).
TEST(Node, ABudgetSaysWhyItGaveNoLease) {
  Pair pair;
  auto& budget = pair.a->context().budget();
  const auto owner = budget.add_owner("test/reads");
  const uint64_t too_much = budget.stats().capacity_bytes + 1;
  auto why = sched::MemoryRefusal::full;
  EXPECT_TRUE(budget.reserve(sched::WorkClass::loader, 1, &why));
  EXPECT_EQ(why, sched::MemoryRefusal::none);
  EXPECT_FALSE(budget.reserve(sched::WorkClass::loader, too_much, &why));
  EXPECT_EQ(why, sched::MemoryRefusal::never_fits);
  why = sched::MemoryRefusal::none;
  EXPECT_FALSE(budget.reserve(sched::WorkClass::loader, owner, too_much, &why));
  EXPECT_EQ(why, sched::MemoryRefusal::never_fits);
  EXPECT_FALSE(budget.acquire(sched::WorkClass::loader, owner, 1, contract::Clock::now() - 1s, nullptr, &why));
  EXPECT_EQ(why, sched::MemoryRefusal::deadline);
  EXPECT_EQ(budget.stats().never_fit_refusals, 2u);
}

// A read waits for room under its deadline and its cancel flag, as Macha's do
// on the ledger (distributed_store.cpp:1744): room let go admits the waiter,
// a deadline that passes or a cancel ends the wait empty.
TEST(Node, ABudgetWaitsForRoomUnderADeadlineAndACancel) {
  Pair pair([](NodeConfig& c) {
    c.memory_bytes = 64ull << 20;
    c.control_reserve_bytes = 8ull << 20;
    c.foreground_reserve_bytes = 8ull << 20;
    c.loader_reserve_bytes = 8ull << 20;
    c.reassembly_reserve_bytes = 8ull << 20;
  });
  auto& budget = pair.a->context().budget();
  const auto owner = budget.add_owner("test/reads");
  // Take all the loader class may hold, a MiB at a time.
  std::vector<sched::RetainedMemoryLedger::Lease> held;
  while (auto lease = budget.reserve(sched::WorkClass::loader, owner, 1ull << 20)) held.push_back(std::move(*lease));
  ASSERT_FALSE(held.empty());

  EXPECT_FALSE(budget.acquire(sched::WorkClass::loader, owner, 1ull << 20, contract::Clock::now() + 50ms));

  std::atomic_bool cancelled{false};
  auto cancelled_wait = std::async(
      std::launch::async, [&] { return budget.acquire(sched::WorkClass::loader, owner, 1ull << 20, contract::Clock::now() + 60s, &cancelled).has_value(); });
  EXPECT_EQ(cancelled_wait.wait_for(50ms), std::future_status::timeout);
  cancelled = true;
  budget.wake();
  ASSERT_EQ(cancelled_wait.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(cancelled_wait.get());

  auto admitted = std::async(std::launch::async, [&] { return budget.acquire(sched::WorkClass::loader, owner, 1ull << 20, contract::Clock::now() + 60s); });
  EXPECT_EQ(admitted.wait_for(50ms), std::future_status::timeout);
  held.pop_back();
  ASSERT_EQ(admitted.wait_for(10s), std::future_status::ready);
  auto lease = admitted.get();
  ASSERT_TRUE(lease);
  EXPECT_EQ(lease->bytes(), 1ull << 20);
}

TEST(Node, StoppingIsPromptAndCallsFailAfter) {
  Pair pair;
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return knows(*pair.b, pair.a->context().identity().id()); }));
  const auto started = std::chrono::steady_clock::now();
  pair.b->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
  std::promise<net::CallOutcome> done;
  pair.b->context().routes().call(pair.a->context().nodes().self(), net::message::members, {}, FrameType::control, 1s, pair.io.context.get_executor(),
                                  [&](net::CallOutcome outcome) { done.set_value(std::move(outcome)); });
  EXPECT_FALSE(done.get_future().get().reply);
}

// A hosted system logs through the node's one sink, under its own scope.
TEST(Node, AHostedSystemLogsThroughTheNodesSink) {
  struct Recording final : status::LogSink {
    std::mutex mutex;
    std::vector<std::string> lines;
    bool enabled(status::LogLevel level) const noexcept override { return level >= status::LogLevel::info; }
    void write(status::LogLevel, std::string_view scope, std::string_view message) override {
      std::lock_guard lock(mutex);
      lines.push_back(std::string(scope) + ": " + std::string(message));
    }
  };
  auto sink = std::make_shared<Recording>();
  Io io;
  test::TempDir dir;
  auto node_config = config(dir.path() / "a", cluster_key(dir.path()));
  Node node(io.context, io.root.ports({.log = sink.get()}), node_config);
  const auto logger = node.context().logger("lugh");
  logger.info("signed in");
  logger.child("oauth").warn("token refused");
  logger.debug("not written");
  EXPECT_EQ(sink->lines, (std::vector<std::string>{"lugh: signed in", "lugh.oauth: token refused"}));
}

// A node with key custody opens it at start: its public key, signatures
// by it, and node-local keys reach the hosted system through the Context;
// without custody those refuse. The cluster-wide derived key is in secure
// memory and the same on every node.
TEST(Node, OpensItsKeyCustody) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node passphrase";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), dir.path() / "a", source, io.crypto.suite());
  auto with = config(dir.path() / "a", key);
  with.custody = source;
  Node a(io.context, io.root.ports(), with);
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key));
  const auto& identity = a.context().identity();
  ASSERT_TRUE(identity.has_custody());
  const net::Bytes message{1, 2, 3};
  EXPECT_TRUE(io.crypto.suite().verifier.verify(identity.node_public_key(), message, identity.sign(message)));
  EXPECT_EQ(identity.derive_local("dagda/node-local/1").size(), 32u);
  // The version 1 derivation, from the same seal root, for a host re-sealing what it sealed under
  // 0.14: HKDF-SHA256 where derive_local() is HKDF-SHA384.
  const crypto::openssl::EvpHkdf sha256(crypto::algorithm::sha256);
  const auto opened = identity::KeyCustody::open(io.root.files(), dir.path() / "a", source, io.crypto.suite());
  EXPECT_TRUE(identity.derive_local_v1("dagda/node-local/1") == opened.derive(sha256, "dagda/node-local/1"));
  EXPECT_FALSE(identity.derive_local_v1("dagda/node-local/1") == identity.derive_local("dagda/node-local/1"));
  EXPECT_FALSE(b.context().identity().has_custody());
  EXPECT_TRUE(b.context().identity().node_public_key().empty());
  EXPECT_THROW(b.context().identity().sign(message), std::logic_error);
  EXPECT_THROW(b.context().identity().derive_local("x"), std::logic_error);
  EXPECT_THROW(b.context().identity().derive_local_v1("x"), std::logic_error);
  EXPECT_TRUE(a.context().identity().derive_key("lir/1") == b.context().identity().derive_key("lir/1"));
  // Custody named but never made: the node refuses to start, saying so.
  auto missing = config(dir.path() / "c", key);
  missing.custody = source;
  EXPECT_THROW(Node(io.context, io.root.ports(), missing), std::runtime_error);
}

// Node-local counters beside custody (the maintainer, 2026-11-14): through the Context, an
// advance durable at once and a note durable within the node's next flush; a node
// without custody has none.
TEST(Node, KeepsNodeLocalCountersBesideCustody) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node passphrase";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), dir.path() / "a", source, io.crypto.suite());
  auto with = config(dir.path() / "a", key);
  with.custody = source;
  // What is on disk, read as a restart would: from another handle on the file.
  identity::KeyCustody custody = identity::KeyCustody::open(io.root.files(), dir.path() / "a", source, io.crypto.suite());
  const auto on_disk = [&](std::string_view label) {
    return identity::SealedCounters(io.root.files(), dir.path() / "a", custody.derive(identity::counters_label), io.crypto.suite().entropy).read(label);
  };
  {
    Node a(io.context, io.root.ports(), with);
    a.start();
    auto& identity = a.context().identity();
    EXPECT_EQ(identity.counter("dagda/heads/01/1"), 0u);
    identity.advance_counter("dagda/heads/01/1", 4);
    identity.advance_counters({{"dagda/heads/02/1", 1}, {"lugh/grants/1", 9}});
    EXPECT_THROW(identity.advance_counter("dagda/heads/01/1", 3), std::invalid_argument);
    EXPECT_EQ(on_disk("dagda/heads/01/1"), 4u);
    identity.note_counter("dagda/heads/01/1", 6);
    EXPECT_EQ(identity.counter("dagda/heads/01/1"), 6u);
    // The roster loop's pass, within a second and with the node running, makes the
    // note durable: whether it came before this line or after, the file says so.
    EXPECT_TRUE(eventually([&] { return on_disk("dagda/heads/01/1") == 6u; }, 5s));
    a.stop();
  }
  // What a restart reads.
  EXPECT_EQ(on_disk("dagda/heads/01/1"), 6u);
  EXPECT_EQ(on_disk("lugh/grants/1"), 9u);

  Node b(io.context, io.root.ports(), config(dir.path() / "b", key));
  EXPECT_THROW((void)b.context().identity().counter("x"), std::logic_error);
  EXPECT_THROW(b.context().identity().note_counter("x", 1), std::logic_error);
}

// The cluster's CA as dannan-ca keeps it: a key from the Suite's Signer, certificates and
// revocations through the Suite's Certificates.
struct SuiteCa {
  const crypto::Suite& suite;
  crypto::Secret key;
  identity::Certificate cert;
  SuiteCa(const crypto::Suite& of, uint64_t not_before_unix_ms)
      : suite(of),
        key(of.identity.generate()),
        cert(of.certificates.make_ca(of.identity, key, "cluster", {not_before_unix_ms, identity::default_ca_validity})) {}
  const identity::Certificate& certificate() const { return cert; }
  identity::Certificate issue(const identity::NodeId& node, std::span<const uint8_t> public_key, uint64_t serial, uint64_t now_unix_ms) const {
    return suite.certificates.issue_node(suite.identity, key, cert, node, public_key, serial, {now_unix_ms, identity::default_node_validity});
  }
  identity::Revocation revoke(const identity::NodeId& node, uint64_t serial, uint64_t now_unix_ms, std::string reason) const {
    return suite.certificates.revoke(suite.identity, key, node, serial, now_unix_ms, std::move(reason));
  }
};

uint64_t a_minute_ago() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) - 60000;
}

// A node configured with a certificate: custody made, its id and key
// certified by the cluster's CA.
NodeConfig certified(test::RootPorts& root, const std::filesystem::path& state, const SuiteCa& ca, std::vector<net::Endpoint> bootstrap) {
  const auto& suite = root.suite();
  auto& files = root.files();
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  if (!identity::KeyCustody::exists(files, state)) (void)identity::KeyCustody::create(files, state, source, suite);
  const auto id = identity::load_or_create_node_id(state, files, suite.entropy);
  const auto key = identity::KeyCustody::open(files, state, source, suite).public_key();
  auto out = config(state, std::nullopt, std::move(bootstrap));
  out.custody = source;
  out.ca_certificate = ca.certificate();
  out.certificate = ca.issue(id, key, static_cast<uint64_t>(id.bytes[0]) + 1, contract::SystemWallClock().unix_ms() - 1000);
  return out;
}

// Condition (a) of the 0.16.0 design, section 3: node zero names a listener's revocation, so a node
// whose id is zero, holding a certificate its CA signed naming zero, refuses to start.
TEST(Node, ANodeCertifiedAsNodeZeroIsRefused) {
  Io io;
  test::TempDir dir;
  const SuiteCa ca(io.crypto.suite(), a_minute_ago());
  const auto state = dir.path() / "zero";
  identity::durable_create_directories(state, 0777, io.root.files());
  identity::durable_replace_file(state / "node-id", std::string(32, '0') + "\n", io.root.files());
  // certified() makes the custody and reads the id; its own issue is refused for zero, so its
  // certificate is replaced by one forged as a CA holding its key could.
  const auto& suite = io.root.suite();
  const identity::NodeId zero;
  ASSERT_EQ(identity::load_node_id(state, io.root.files()), zero);
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), state, source, suite);
  const auto key = identity::KeyCustody::open(io.root.files(), state, source, suite).public_key();
  auto zero_config = config(state, std::nullopt, {});
  zero_config.custody = source;
  zero_config.ca_certificate = ca.certificate();
  zero_config.certificate = test::forged_node_certificate(ca.key, ca.certificate(), zero, key, 3, a_minute_ago(), std::chrono::hours(24));
  try {
    Node refused(io.context, io.root.ports(), zero_config);
    ADD_FAILURE() << "a node certified as node zero was made";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("node zero"), std::string::npos) << error.what();
  }
}

// Certificates end to end: nodes holding only certificates form a
// cluster; a node of another CA is never let in; a revocation given to one
// node closes the revoked node out everywhere within a heartbeat, and it
// cannot come back.
TEST(Node, CertificatesFormAClusterAndARevocationClosesANodeOut) {
  std::mutex told_mutex;
  std::vector<identity::NodeId> told;
  Io io;
  test::TempDir dir;
  const SuiteCa ca(io.crypto.suite(), a_minute_ago());
  Node a(io.context, io.root.ports(), certified(io.root, dir.path() / "a", ca, {}));
  // No cluster key, so no key to derive hosted systems' keys from (until 0.15.0 it was all zeros).
  EXPECT_THROW((void)a.context().identity().derive_key("lir/1"), std::logic_error);
  a.start();
  const std::vector<net::Endpoint> seed{{"127.0.0.1", a.port()}};
  Node b(io.context, io.root.ports(), certified(io.root, dir.path() / "b", ca, seed));
  Node c(io.context, io.root.ports(), certified(io.root, dir.path() / "c", ca, seed));
  b.start();
  c.start();
  const auto b_id = b.context().identity().id();
  const auto c_id = c.context().identity().id();
  // C's hosted system is told of each revocation newly held, whichever node it was given to (0.13.0,
  // Dagda's lease-bound secrets).
  const auto watch = c.context().identity().watch_revocations(io.context.get_executor(), [&](identity::Revocation revoked) {
    std::lock_guard lock(told_mutex);
    told.push_back(revoked.node);
  });
  EXPECT_TRUE(eventually([&] { return knows(a, b_id) && knows(a, c_id) && knows(b, c_id) && knows(c, b_id); }));
  EXPECT_TRUE(b.context().identity().certificate());
  // Another CA's node never gets in.
  const SuiteCa stranger_ca(io.crypto.suite(), ca.certificate().not_before_unix_ms());
  Node stranger(io.context, io.root.ports(), certified(io.root, dir.path() / "s", stranger_ca, seed));
  stranger.start();
  std::this_thread::sleep_for(500ms);
  EXPECT_FALSE(knows(a, stranger.context().identity().id()));
  stranger.stop();
  // B is revoked, given to A alone; C learns it and both close B out.
  const auto revocation = ca.revoke(b_id, 0, a.context().time().unix_ms(), "decommissioned");
  a.context().identity().revoke(revocation);
  EXPECT_TRUE(eventually([&] { return c.context().identity().revocations().size() == 1; }));
  EXPECT_TRUE(eventually([&] {
    std::lock_guard lock(told_mutex);
    return told == std::vector<identity::NodeId>{b_id};
  }));
  // Held already, a revocation given again tells nobody.
  c.context().identity().revoke(revocation);
  c.context().identity().unwatch_revocations(watch);
  const auto c_record = c.context().nodes().self();
  EXPECT_TRUE(eventually([&] { return !b.context().routes().call_and_wait(c_record, net::message::ping, {}, FrameType::control, 1s).reply; }));
  const auto a_record = a.context().nodes().self();
  EXPECT_FALSE(b.context().routes().call_and_wait(a_record, net::message::ping, {}, FrameType::control, 1s).reply);
  // Another CA's revocation is refused, never kept or passed on.
  EXPECT_THROW(a.context().identity().revoke(stranger_ca.revoke(c_id, 0, 0, "not ours")), std::invalid_argument);
  EXPECT_EQ(a.context().identity().revocations().size(), 1u);
  {
    std::lock_guard lock(told_mutex);
    EXPECT_EQ(told.size(), 1u);
  }
  c.stop();
  b.stop();
  a.stop();
}

// A peer's certificate, as it proved it, and the cluster's CA reach the
// hosted system: what verifies a peer's signature (Dagda asked,
// 2026-11-04). None for a node never met by certificate, or one revoked.
TEST(Node, APeersCertificateAndTheCaAreGiven) {
  Io io;
  test::TempDir dir;
  const SuiteCa ca(io.crypto.suite(), a_minute_ago());
  Node a(io.context, io.root.ports(), certified(io.root, dir.path() / "a", ca, {}));
  a.start();
  Node b(io.context, io.root.ports(), certified(io.root, dir.path() / "b", ca, {{"127.0.0.1", a.port()}}));
  b.start();
  const auto b_id = b.context().identity().id();
  ASSERT_TRUE(eventually([&] { return a.context().nodes().certificate(b_id).has_value(); }));
  const auto& hash = io.crypto.suite().hash;
  EXPECT_EQ(a.context().nodes().certificate(b_id)->fingerprint(hash), b.context().identity().certificate()->fingerprint(hash));
  ASSERT_TRUE(a.context().identity().ca_certificate());
  EXPECT_EQ(a.context().identity().ca_certificate()->fingerprint(hash), ca.certificate().fingerprint(hash));
  // Its key verifies what B signed.
  const net::Bytes message{4, 5, 6};
  const auto key = a.context().nodes().certificate(b_id)->public_key();
  EXPECT_TRUE(io.crypto.suite().verifier.verify(key, message, b.context().identity().sign(message)));
  EXPECT_FALSE(a.context().nodes().certificate(identity::NodeId{}));
  a.context().identity().revoke(ca.revoke(b_id, 0, a.context().time().unix_ms(), "retired"));
  EXPECT_FALSE(a.context().nodes().certificate(b_id));
  b.stop();
  a.stop();
  // A cluster-key node holds neither.
  Pair pair;
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return knows(*pair.a, pair.b->context().identity().id()); }));
  EXPECT_FALSE(pair.a->context().nodes().certificate(pair.b->context().identity().id()));
  EXPECT_FALSE(pair.a->context().identity().ca_certificate());
}

// A node refuses to start on a certificate that is not its own: another
// node's id, another key, or none of the CA's.
TEST(Node, RefusesACertificateThatIsNotItsOwn) {
  Io io;
  test::TempDir dir;
  const auto now_ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  const SuiteCa ca(io.crypto.suite(), now_ms - 60000);
  auto mine = certified(io.root, dir.path() / "a", ca, {});
  auto theirs = certified(io.root, dir.path() / "b", ca, {});
  auto wrong_node = mine;
  wrong_node.certificate = theirs.certificate;
  EXPECT_THROW(Node(io.context, io.root.ports(), wrong_node), std::invalid_argument);
  auto wrong_key = mine;
  wrong_key.certificate = ca.issue(identity::load_or_create_node_id(dir.path() / "a", io.root.files(), io.crypto.suite().entropy),
                                   io.crypto.suite().identity.public_key(io.crypto.suite().identity.generate()), 99, now_ms - 1000);
  EXPECT_THROW(Node(io.context, io.root.ports(), wrong_key), std::invalid_argument);
  auto no_ca = mine;
  no_ca.ca_certificate.reset();
  EXPECT_THROW(Node(io.context, io.root.ports(), no_ca), std::invalid_argument);
  EXPECT_NO_THROW(Node(io.context, io.root.ports(), mine));
}

// Scope: without a source only the cluster's nodes may write; the source
// the directory installs then answers, with its evidence.
TEST(Node, ChecksScopeThroughTheInstalledSource) {
  Pair pair;
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b); }));
  auto& identity = pair.a->context().identity();
  using contract::Principal;
  EXPECT_TRUE(identity.verify({Principal::Kind::node, identity::to_string(identity.id())}, "lugh/scope").allowed);
  EXPECT_TRUE(identity.verify({Principal::Kind::node, identity::to_string(b)}, "lugh/scope").allowed);
  EXPECT_FALSE(identity.verify({Principal::Kind::node, identity::to_string(identity::NodeId::random())}, "x").allowed);
  const auto refused = identity.verify({Principal::Kind::directory, "alice"}, "lugh/scope");
  EXPECT_FALSE(refused.allowed);
  EXPECT_NE(refused.why.find("no scope source"), std::string::npos);

  struct Directory final : contract::ScopeSource {
    contract::ScopeDecision may_write(const contract::Principal& principal, std::string_view prefix) const override {
      const bool allowed = principal.id == "alice" && prefix.rfind("macha/alice/", 0) == 0;
      return {allowed, 42, allowed ? std::string() : "outside alice's scope"};
    }
  };
  identity.install_scope_source(std::make_shared<Directory>());
  const auto granted = identity.verify({Principal::Kind::directory, "alice"}, "macha/alice/photos");
  EXPECT_TRUE(granted.allowed);
  EXPECT_EQ(granted.generation, 42u);
  EXPECT_FALSE(identity.verify({Principal::Kind::directory, "alice"}, "macha/bob/").allowed);
  EXPECT_FALSE(identity.verify({Principal::Kind::directory, "mallory"}, "macha/alice/").allowed);
}

TEST(Node, ReportsItsContextVersion) {
  Pair pair;
  EXPECT_EQ(pair.a->context().version(), context_version);
}

constexpr net::MessageType echo_type = net::message_type("test/echo");
constexpr net::MessageType news_type = net::message_type("test/news");

// Routes are bound and unbound while the node runs, as a subsystem starts
// and stops; an unbound type answers 501; unbinding waits for calls in
// flight on it.
TEST(Node, RoutesBindAndUnbindWhileRunning) {
  test::Gate gate;
  Pair pair({}, [](Node& a) { a.context().routes().add({"test/echo", net::Lanes::control, net::Frames::control_only, false}); });
  pair.b->start();
  const auto a = pair.a->context().nodes().self();
  auto outcome = pair.b->context().routes().call_and_wait(a, echo_type, {1}, FrameType::control, 5s);
  ASSERT_TRUE(outcome.reply);
  EXPECT_EQ(net::refusal_of(*outcome.reply)->status, 501);
  test::GateOpener opener(gate);
  pair.a->context().routes().bind(echo_type, [&](const membership::NodeRecord&, FrameType, const net::Message& request) {
    gate.enter_and_wait();
    return net::Handled::processed({net::message::ok, request.payload, {}});
  });
  auto done = std::make_shared<std::promise<net::CallOutcome>>();
  pair.b->context().routes().call(a, echo_type, {2}, FrameType::control, 5s, pair.io.context.get_executor(),
                                  [done](net::CallOutcome o) { done->set_value(std::move(o)); });
  ASSERT_TRUE(gate.wait_for_entries(1));
  std::atomic<bool> unbound{false};
  std::thread unbinder([&] {
    pair.a->context().routes().unbind(echo_type);
    unbound = true;
  });
  std::this_thread::sleep_for(100ms);
  EXPECT_FALSE(unbound.load());
  gate.open();
  unbinder.join();
  EXPECT_EQ(done->get_future().get().reply->payload, net::Bytes{2});
  outcome = pair.b->context().routes().call_and_wait(a, echo_type, {3}, FrameType::control, 5s);
  EXPECT_EQ(net::refusal_of(*outcome.reply)->status, 501);
  ASSERT_TRUE(outcome.peer);
  EXPECT_EQ(outcome.peer->id, a.id);
}

// A hosted system's adverts ride in its record: set through the Context,
// they reach every peer's roster by gossip, a change raises a topology
// event there, and placement can be narrowed to the nodes carrying one and
// weighed by another.
TEST(Node, AdvertsReachPeersAndSteerPlacement) {
  Pair pair;
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  const auto topology = pair.b->context().events().count(status::NodeEvents::topology);
  // Membership moved when A joined, and an advert does not move it.
  // Known a moment before the event: wait for it.
  ASSERT_TRUE(eventually([&] { return pair.b->context().events().count(status::NodeEvents::membership) > 0; }));
  const auto members = pair.b->context().events().count(status::NodeEvents::membership);
  pair.a->context().nodes().advertise("capacity", membership::u64_advert(4096));
  const auto advertised = [&] {
    for (const auto& node : pair.b->context().nodes().active())
      if (node.id == a) return node.advert_u64("capacity") == 4096u;
    return false;
  };
  EXPECT_TRUE(eventually(advertised));
  EXPECT_TRUE(eventually([&] { return pair.b->context().events().count(status::NodeEvents::topology) > topology; }));
  EXPECT_EQ(pair.b->context().events().count(status::NodeEvents::membership), members);
  const placement::Scheme scheme{"test/fallback", "test/extra-domain", "capacity"};
  const std::vector<uint8_t> key(32, 7);
  const auto placed = pair.b->context().nodes().placement(key, 1, scheme, "capacity");
  ASSERT_EQ(placed.size(), 1u);
  EXPECT_EQ(placed.front().id, a);
  EXPECT_EQ(pair.b->context().nodes().placement(key, 2, scheme).size(), 2u);
  // The node's placement is the pure function's over its roster, narrowed as
  // with_advert narrows it, whatever the node copies or does not on the way
  // (Dagda's measurement: one call copied every record about five times). The
  // roster is read apart from each placement, which takes its own; placement
  // reads only ids, failure domains, path classes and the capacity advert, all
  // fixed by now, so a heartbeat between the two changes nothing (Dagda's review).
  const auto ids = [](const std::vector<membership::NodeRecord>& nodes) {
    std::vector<identity::NodeId> out;
    for (const auto& node : nodes) out.push_back(node.id);
    return out;
  };
  for (uint8_t seed = 0; seed < 16; ++seed) {
    const std::vector<uint8_t> each(32, seed);
    for (const size_t copies : {size_t{1}, size_t{2}, size_t{3}}) {
      const auto roster = pair.b->context().nodes().active();
      EXPECT_EQ(ids(pair.b->context().nodes().placement(each, copies, scheme)), ids(placement::by_capacity(each, roster, copies, scheme)));
      EXPECT_EQ(ids(pair.b->context().nodes().placement(each, copies, scheme, "capacity")),
                ids(placement::by_capacity(each, placement::with_advert(roster, "capacity"), copies, scheme)));
    }
  }
  EXPECT_THROW(pair.b->context().nodes().placement(key, 1, placement::Scheme{}), std::invalid_argument);
  pair.a->context().nodes().withdraw("capacity");
  EXPECT_TRUE(eventually([&] { return pair.b->context().nodes().placement(key, 1, scheme, "capacity").empty(); }));
  EXPECT_THROW(pair.a->context().nodes().advertise("", {}), std::invalid_argument);
}

// A watch on one advert (P6): the value now first, then each change of that
// key and no other, a peer's at most once a period, the changes inside it
// coalesced to the latest; a withdrawal is told as no value, and an unwatched
// watch hears nothing.
TEST(Node, AnAdvertWatchTellsOneKeysChangesAtItsRate) {
  struct Told {
    identity::NodeId node;
    std::optional<uint64_t> value;
    std::chrono::steady_clock::time_point at;
  };
  std::mutex mutex;
  std::vector<Told> told;
  const auto count = [&] {
    std::lock_guard lock(mutex);
    return told.size();
  };
  const auto last = [&] {
    std::lock_guard lock(mutex);
    return told.back();
  };
  Pair pair;
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  pair.a->context().nodes().advertise("used", membership::u64_advert(1));
  ASSERT_TRUE(eventually([&] {
    const auto record = record_of(*pair.b, a);
    return record && record->advert_u64("used") == 1u;
  }));
  const auto watch = pair.b->context().nodes().watch_advert("used", 1500ms, asio::make_strand(pair.io.context), [&](AdvertChange change) {
    std::optional<uint64_t> value;
    if (change.value) {
      membership::NodeRecord carrier;
      carrier.adverts["used"] = *change.value;
      value = carrier.advert_u64("used");
    }
    std::lock_guard lock(mutex);
    told.push_back({change.node, value, std::chrono::steady_clock::now()});
  });
  ASSERT_TRUE(eventually([&] { return count() == 1; }));
  EXPECT_EQ(last().node, a);
  EXPECT_EQ(last().value, 1u);

  // Another key is not this watch's.
  pair.a->context().nodes().advertise("capacity", membership::u64_advert(4096));
  pair.a->context().nodes().advertise("used", membership::u64_advert(2));
  ASSERT_TRUE(eventually([&] { return count() == 2; }));
  EXPECT_EQ(last().value, 2u);
  const auto second = last().at;
  // Inside the period: held back, then only the latest.
  pair.a->context().nodes().advertise("used", membership::u64_advert(3));
  pair.a->context().nodes().advertise("used", membership::u64_advert(4));
  ASSERT_TRUE(eventually([&] { return last().value == 4u; }));
  EXPECT_EQ(count(), 3u);
  EXPECT_GE(last().at - second, 1450ms);

  // A withdrawal inside the period is told at once, never held back. Gossip
  // reaches B within a heartbeat or two (100 ms); one held back would come
  // only at the period's end, some 1400 ms from here.
  const auto withdrawn = std::chrono::steady_clock::now();
  pair.a->context().nodes().withdraw("used");
  ASSERT_TRUE(eventually([&] { return count() == 4; }));
  EXPECT_FALSE(last().value);
  EXPECT_LT(last().at - withdrawn, 1200ms);

  pair.b->context().nodes().unwatch_advert(watch);
  pair.a->context().nodes().advertise("used", membership::u64_advert(5));
  EXPECT_TRUE(eventually([&] {
    const auto record = record_of(*pair.b, a);
    return record && record->advert_u64("used") == 5u;
  }));
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(count(), 4u);
}

// Channels across a real cluster: B subscribes, A learns of it by gossip
// and publishes only there; notify and stream arrive, a stream in order and
// numbered, and bulk is acknowledged.
TEST(Node, ChannelsReachSubscribersAcrossTheCluster) {
  std::mutex mutex;
  std::vector<net::ChannelMessage> got;
  Pair pair;
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, pair.a->context().identity().id()); }));
  for (auto* node : {pair.a.get(), pair.b.get()}) {
    node->context().channels().open("news", net::Delivery::notify);
    node->context().channels().open("seq", net::Delivery::stream);
    node->context().channels().open("bulk", net::Delivery::bulk);
  }
  const auto strand = asio::make_strand(pair.io.context);
  const auto record = [&](net::ChannelMessage m) {
    std::lock_guard lock(mutex);
    got.push_back(std::move(m));
  };
  for (const auto* channel : {"news", "seq", "bulk"}) pair.b->context().channels().subscribe(channel, "room/", strand, record);
  // A sees B's subscription by gossip.
  ASSERT_TRUE(eventually([&] {
    for (const auto& node : pair.a->context().nodes().active())
      if (node.id == b && node.advert("dannan.ch.seq")) return true;
    return false;
  }));
  auto& channels = pair.a->context().channels();
  EXPECT_EQ(channels.publish("news", "room/1", net::Bytes{1}).to, std::vector<identity::NodeId>{b});
  EXPECT_TRUE(channels.publish("news", "hall/1", net::Bytes{2}).to.empty());
  for (uint8_t i = 1; i <= 3; ++i) channels.publish("seq", "room/1", net::Bytes{i});
  std::promise<net::Published> bulk;
  channels.publish_bulk("bulk", "room/2", net::Bytes(4096, 9), 5s, pair.io.context.get_executor(), [&](net::Published p) { bulk.set_value(std::move(p)); });
  EXPECT_EQ(bulk.get_future().get().to, std::vector<identity::NodeId>{b});
  ASSERT_TRUE(eventually([&] {
    std::lock_guard lock(mutex);
    return got.size() == 5;
  }));
  std::lock_guard lock(mutex);
  std::vector<uint64_t> sequence;
  for (const auto& m : got) {
    EXPECT_EQ(m.origin, pair.a->context().identity().id());
    EXPECT_EQ(m.incarnation, pair.a->context().identity().durability_epoch());
    if (m.channel == "seq") sequence.push_back(m.sequence);
  }
  EXPECT_EQ(sequence, (std::vector<uint64_t>{1, 2, 3}));
}

// Which side of a split this node is on, against the roster as last agreed
// (P2): a node gone silent stays counted, so one node of two is a minority
// (an even split); only an operator's retire takes it out of the count. A
// watcher hears each change. B is told to say nothing as it stops (a crash, or
// a split, looks the same); a clean stop is the test after this one.
TEST(Node, APartitionIsReadAgainstTheAgreedRoster) {
  // Before the pair: a change posted while the nodes stop still finds them.
  std::mutex mutex;
  std::vector<membership::Partition> heard;
  Pair pair([](NodeConfig& c) { c.leave_notice = 0ms; });
  const auto strand = asio::make_strand(pair.io.context);
  const auto watching = pair.a->context().nodes().watch_partition(strand, [&](membership::Partition side) {
    std::lock_guard lock(mutex);
    heard.push_back(std::move(side));
  });
  const auto heard_minority = [&] {
    std::lock_guard lock(mutex);
    return std::any_of(heard.begin(), heard.end(), [](const auto& side) { return !side.majority && side.members == 2; });
  };
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  auto& nodes = pair.a->context().nodes();
  ASSERT_TRUE(eventually([&] {
    const auto side = nodes.partition();
    return side.members == 2 && side.reachable == 2 && side.majority;
  }));
  EXPECT_EQ(nodes.members(), (std::set<identity::NodeId>{a, b}));
  pair.b->stop();
  ASSERT_TRUE(eventually([&] { return nodes.partition().reachable == 1; }));
  const auto alone = nodes.partition();
  EXPECT_FALSE(alone.majority) << "one of two is an even split, a minority";
  EXPECT_EQ(alone.members, 2u);
  EXPECT_EQ(alone.unreachable, (std::vector<identity::NodeId>{b}));
  EXPECT_TRUE(eventually(heard_minority));
  EXPECT_THROW(nodes.retire(a), std::invalid_argument);
  EXPECT_TRUE(nodes.retire(b));
  EXPECT_FALSE(nodes.retire(b));
  const auto retired = nodes.partition();
  EXPECT_TRUE(retired.majority);
  EXPECT_EQ(retired.members, 1u);
  EXPECT_EQ(nodes.members(), (std::set<identity::NodeId>{a}));
  nodes.unwatch_partition(watching);
}

// The partition design (2026-12-08), step 7: an operator stands down a silent member. It stays in
// the roster, departed, so the node left reads whole; a reachable member is refused, and the member
// votes again when it is next seen to join. Each answer is evidence, not a bare yes or no.
TEST(Node, AnOperatorStandsDownASilentMember) {
  Pair pair([](NodeConfig& c) { c.leave_notice = 0ms; });
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  auto& nodes = pair.a->context().nodes();
  ASSERT_TRUE(eventually([&] { return nodes.partition().voting == 2 && nodes.partition().reachable == 2; }));
  const auto refused = nodes.stand_down(b);
  EXPECT_EQ(refused.outcome, membership::StandDown::Outcome::reachable);
  EXPECT_EQ(refused.silent_for, std::nullopt);
  EXPECT_EQ(refused.partition.voting, 2u) << "nothing changed";
  EXPECT_THROW((void)nodes.stand_down(a), std::invalid_argument);
  const auto stranger = nodes.stand_down(identity::NodeId::random());
  EXPECT_EQ(stranger.outcome, membership::StandDown::Outcome::not_a_member);
  pair.b->stop();
  ASSERT_TRUE(eventually([&] { return nodes.partition().reachable == 1; }));
  ASSERT_EQ(nodes.partition().reading, membership::Reading::minority) << "a crash, unheard: silent";
  const auto done = nodes.stand_down(b);
  EXPECT_EQ(done.outcome, membership::StandDown::Outcome::stood_down);
  ASSERT_TRUE(done.silent_for.has_value());
  EXPECT_GE(done.silent_for->count(), 0);
  EXPECT_EQ(done.partition.reading, membership::Reading::whole);
  EXPECT_EQ(done.partition.departed, (std::vector<identity::NodeId>{b}));
  EXPECT_EQ(done.partition.members, 2u) << "still a member";
  EXPECT_EQ(nodes.partition().reading, membership::Reading::whole);
  EXPECT_EQ(nodes.stand_down(b).outcome, membership::StandDown::Outcome::already_stood_down);
  // Restarted as a node restarts: a new process on the same state, so the same id.
  pair.b.reset();
  auto b_config = config(pair.dir.path() / "b", pair.key, {{"127.0.0.1", pair.a->port()}});
  b_config.leave_notice = 0ms;
  pair.b = std::make_unique<Node>(pair.io.context, pair.io.root.ports(), b_config);
  ASSERT_EQ(pair.b->context().identity().id(), b);
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return nodes.partition().voting == 2; })) << "seen to join, it votes again";
  EXPECT_EQ(nodes.partition().reading, membership::Reading::whole);
}

// The partition design (2026-12-08), step 5: a clean stop gives up the vote and says so before it
// closes, so the peer left behind reads whole, not an even split; once the stopped node is
// unheard it is departed, on no side. The restarted node votes again.
TEST(Node, ACleanStopGivesUpTheVoteBeforeItCloses) {
  Pair pair;
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  auto& nodes = pair.a->context().nodes();
  ASSERT_TRUE(eventually([&] { return nodes.partition().voting == 2; }));
  // The other way too: a node tells the peers it knows, and it is known to this one before it has the first exchange's answer.
  ASSERT_TRUE(eventually([&] { return pair.b->context().nodes().partition().reachable == 2; }));
  pair.b->stop();
  EXPECT_EQ(nodes.partition().voting, 1u) << "told before stop() returned";
  EXPECT_EQ(nodes.partition().reading, membership::Reading::whole);
  ASSERT_TRUE(eventually([&] { return nodes.partition().reachable == 1 && !nodes.partition().departed.empty(); }));
  const auto alone = nodes.partition();
  EXPECT_EQ(alone.reading, membership::Reading::whole);
  EXPECT_TRUE(alone.majority);
  EXPECT_EQ(alone.departed, (std::vector<identity::NodeId>{b}));
  EXPECT_TRUE(alone.unreachable.empty());
  EXPECT_EQ(alone.members, 2u) << "still a member";
}

// A peer that did not hear the goodbye counts this node until it is silent, so a stop names it.
TEST(Node, AStopSaysWhichPeerDidNotHearItLeave) {
  auto log = std::make_shared<test::RecordingSink>();
  auto deaf = std::make_shared<std::atomic<bool>>(false);
  Pair pair(
      [deaf](NodeConfig& config) {
        config.leave_notice = 30s;
        config.call_fault = [deaf](const std::optional<identity::NodeId>&, const net::Endpoint&, net::MessageType type) {
          return deaf->load() && type == net::message::members ? net::CallFault::refuse("deaf") : net::CallFault{};
        };
      },
      {}, false, {.log = log.get()});
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return pair.b->context().nodes().partition().reachable == 2; }));
  EXPECT_EQ(log->count(status::LogLevel::info, "did not hear this node leave"), 0u);
  deaf->store(true);
  pair.b->stop();
  const auto peer = to_string(pair.a->context().identity().id()).substr(0, 12);
  EXPECT_EQ(log->count(status::LogLevel::info, "stopping: peer=" + peer + " did not hear this node leave: deaf"), 1u) << log->text();
}

// Fills a node's record with the hosted system's own adverts until the next is refused.
std::vector<std::string> fill_adverts(Nodes& nodes) {
  std::vector<std::string> filled;
  for (size_t i = 0; i < 1000; ++i) {
    auto key = "test.fill." + std::to_string(i);
    try {
      nodes.advertise(key, net::Bytes{1});
    } catch (const std::invalid_argument&) {
      return filled;
    }
    filled.push_back(std::move(key));
  }
  ADD_FAILURE() << "no advert was ever refused";
  return filled;
}

// The advert cap (0.16.0, Dagda's finding): a node whose hosted system filled its record still says it is leaving when
// it stops. Before, the leaving advert was refused and the refusal unwound out of stop(), and out of ~Node.
TEST(Node, AStopAtTheAdvertCapStillSaysItIsLeaving) {
  Pair pair([](NodeConfig& config) { config.leave_notice = 30s; });
  pair.b->start();
  ASSERT_TRUE(eventually([&] { return pair.b->context().nodes().partition().reachable == 2; }));
  const auto b = pair.b->context().identity().id();
  (void)fill_adverts(pair.b->context().nodes());
  EXPECT_NO_THROW(pair.b->stop());
  bool heard = false;
  for (const auto& node : pair.a->context().nodes().roster())
    if (node.id == b) heard = node.adverts.contains(membership::leaving_advert);
  EXPECT_TRUE(heard) << "its peer was not told it left";
}

// The advert cap: a drain on a node whose record is full is still said, and its vote given up is heard. Before, the
// leaving advert was refused inside the telemetry step.
TEST(Node, ADrainAtTheAdvertCapIsStillHeardAsItsVoteGivenUp) {
  Pair pair([](NodeConfig& c) { c.telemetry_interval = 250ms; });
  pair.b->start();
  auto& nodes = pair.a->context().nodes();
  ASSERT_TRUE(eventually([&] { return nodes.partition().reading == membership::Reading::whole && nodes.partition().voting == 2; }));
  (void)fill_adverts(pair.b->context().nodes());
  pair.b->context().readiness().drain(true, "retiring");
  EXPECT_TRUE(eventually([&] { return nodes.partition().voting == 1; })) << "the drain was not said at the cap";
}

// The partition design (2026-12-08), step 4: a peer's record saying dannan.leaving takes its vote
// out of this node's reading, a drain under a worse health included, and a newer record without it
// gives the vote back. The member stays in the roster throughout.
TEST(Node, APeersDrainIsHeardAsItsVoteGivenUp) {
  Pair pair([](NodeConfig& c) { c.telemetry_interval = 250ms; });
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  auto& nodes = pair.a->context().nodes();
  auto& drained = pair.b->context().readiness();
  ASSERT_TRUE(eventually([&] { return nodes.partition().reading == membership::Reading::whole && nodes.partition().voting == 2; }));
  drained.set("test.store", status::Health::not_ready, "not caught up");
  drained.drain(true, "retiring");
  ASSERT_TRUE(eventually([&] { return nodes.partition().voting == 1; })) << "heard though its health reads not_ready";
  const auto heard = nodes.partition();
  EXPECT_EQ(heard.reading, membership::Reading::whole) << "the one voter left is reachable";
  EXPECT_TRUE(heard.majority);
  EXPECT_EQ(heard.members, 2u) << "still a member";
  EXPECT_EQ(heard.draining, (std::vector<identity::NodeId>{b}));
  EXPECT_TRUE(heard.unreachable.empty());
  drained.drain(false);
  EXPECT_TRUE(eventually([&] { return nodes.partition().voting == 2 && nodes.partition().draining.empty(); })) << "a newer record votes again";
}

// The roster's changes as a feed: a watcher hears a node join, change (an
// advert; a restart is a new incarnation), and leave once it has been
// silent for dead_after.
TEST(Node, AWatcherHearsTheRosterChange) {
  std::mutex mutex;
  std::vector<RosterChange> heard;
  Pair pair;
  const auto strand = asio::make_strand(pair.io.context);
  pair.a->context().nodes().watch(strand, [&](RosterChange change) {
    std::lock_guard lock(mutex);
    heard.push_back(std::move(change));
  });
  const auto has = [&](RosterChange::Kind kind, const std::function<bool(const membership::NodeRecord&)>& also = {}) {
    std::lock_guard lock(mutex);
    return std::any_of(heard.begin(), heard.end(), [&](const RosterChange& c) { return c.kind == kind && (!also || also(c.node)); });
  };
  pair.b->start();
  const auto b = pair.b->context().identity().id();
  const auto epoch = pair.b->context().identity().durability_epoch();
  ASSERT_TRUE(eventually([&] { return has(RosterChange::Kind::joined, [&](const auto& n) { return n.id == b; }); }));
  EXPECT_TRUE(has(RosterChange::Kind::joined, [&](const auto& n) { return n.id == b && n.incarnation == epoch; }));
  pair.b->context().nodes().advertise("role", net::Bytes{1});
  EXPECT_TRUE(eventually([&] { return has(RosterChange::Kind::changed, [&](const auto& n) { return n.id == b && n.advert("role"); }); }));
  pair.b->stop();
  EXPECT_TRUE(eventually([&] { return has(RosterChange::Kind::left, [&](const auto& n) { return n.id == b; }); }));
  // A watcher that comes later is told of the roster as it stands.
  pair.a->context().nodes().watch(strand, [&](RosterChange) {});
  EXPECT_STREQ(roster_change_name(RosterChange::Kind::left), "left");
}

// The three broadcasts reach every CONTROL route; none dials.
TEST(Node, TheThreeBroadcastsReachPeers) {
  std::atomic<int> heard{0};
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/news", net::Lanes::control, net::Frames::any, true}, [&](const membership::NodeRecord&, FrameType, const net::Message&) {
      ++heard;
      return net::Handled::processed();
    });
  });
  pair.b->start();
  const auto a_id = pair.a->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.b, a_id) && pair.b->client_stats()->reused > 0; }));
  auto& channels = pair.b->context().channels();
  EXPECT_EQ(channels.broadcast({news_type, {}, {}}), 1u);
  EXPECT_EQ(channels.notify({news_type, {}, {}}, FrameType::speculative), 1u);
  EXPECT_TRUE(eventually([&] { return channels.broadcast_best_effort({news_type, {}, {}}, FrameType::speculative) == 1; }));
  EXPECT_TRUE(eventually([&] { return heard.load() == 3; }));
}

// What Macha's Status page and its facade read, through the Context.
TEST(Node, ExposesTelemetryReadinessDiagnosticsActivityAndObservations) {
  Pair pair;
  pair.b->start();
  const auto a_id = pair.a->context().identity().id();
  const auto b_id = pair.b->context().identity().id();
  EXPECT_TRUE(eventually([&] { return knows(*pair.a, b_id) && knows(*pair.b, a_id); }));
  auto& telemetry = pair.a->context().telemetry();
  EXPECT_TRUE(eventually([&] {
    const auto views = telemetry.views(5s);
    return std::any_of(views.begin(), views.end(), [&](const status::TelemetryView& v) { return v.telemetry.node_id() == b_id && v.fresh; });
  }));
  telemetry.persist();
  EXPECT_FALSE(telemetry.persisted().empty());
  const auto snapshot = pair.a->context().nodes().snapshot();
  EXPECT_EQ(snapshot.all.size(), 2u);
  EXPECT_EQ(snapshot.active.size(), 2u);
  EXPECT_TRUE(pair.a->context().nodes().all_known_reachable());
  EXPECT_TRUE(eventually([&] { return !pair.a->context().nodes().latencies().empty(); }));
  EXPECT_TRUE(pair.a->context().nodes().identity_resets().empty());
  const auto diagnostics = pair.a->context().diagnostics();
  EXPECT_GT(diagnostics.started_unix_ms, 0u);
  EXPECT_EQ(diagnostics.inbound.source, "configured");
  EXPECT_GT(diagnostics.traffic.in_bytes[1] + diagnostics.traffic.out_bytes[1], 0u);
  EXPECT_GE(diagnostics.work.message_timings.size(), 1u);
  EXPECT_FALSE(diagnostics.threads.empty());
  EXPECT_TRUE(pair.a->context().readiness().control_plane_online());
  EXPECT_LT(pair.a->context().activity().idle_for(sched::WorkClass::control), 1h);
  pair.a->context().observations().add("fs.requests", 2);
  EXPECT_EQ(pair.a->context().observations().snapshot().counters.at("fs.requests"), 2u);
}

// A worker blocked in a call is released before it is joined: outbound
// calls are cancelled first, the rest of the node after.
TEST(Node, CancellingOutboundCallsReleasesAWaitingWorker) {
  constexpr net::MessageType slow = net::message_type("test/slow");
  std::promise<void> release;
  auto released = release.get_future().share();
  Pair pair({}, [&](Node& a) {
    a.context().routes().add({"test/slow", net::Lanes::control, net::Frames::control_only, false},
                             [released](const membership::NodeRecord&, FrameType, const net::Message&) {
                               released.wait();
                               return net::Handled::processed();
                             });
  });
  pair.b->start();
  std::thread worker([&] { (void)pair.b->context().routes().call_and_wait(pair.a->context().nodes().self(), slow, {}, FrameType::control, 30s); });
  std::this_thread::sleep_for(200ms);
  pair.b->cancel_outbound_calls();
  const auto started = std::chrono::steady_clock::now();
  worker.join();
  EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
  release.set_value();
}

// The node's own lines, level and words (first cutover, section 5).
TEST(Journal, AnInboundChangeAndItsProbesAreSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  auto hub_log = std::make_shared<test::RecordingSink>();
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto hub_config = config(dir.path() / "a", key);
  Node hub(io.context, io.root.ports({.log = hub_log.get()}), hub_config);
  hub.start();
  auto settings = config(dir.path() / "b", key, {{"127.0.0.1", hub.port()}});
  settings.inbound = reach::Inbound::automatic;
  settings.inbound_journal_fields = [](bool capable) { return std::string(" hosts_extents=") + (capable ? "true" : "false"); };
  Node site(io.context, io.root.ports({.log = log.get()}), settings);
  site.start();
  EXPECT_TRUE(eventually([&] {
    return log->count(status::LogLevel::info, "node inbound resolution changed inbound_capable=true hosts_extents=true previous_inbound_capable=") >= 1;
  }));
  const auto hub_id = identity::to_string(hub.context().identity().id()).substr(0, 12);
  EXPECT_GE(log->count(status::LogLevel::debug, "dial-back probe peer=" + hub_id + " endpoint="), 1u);
  EXPECT_GE(log->count(status::LogLevel::debug, " reachable=true consecutive_failures=0"), 1u);
  const auto site_id = identity::to_string(site.context().identity().id()).substr(0, 12);
  EXPECT_GE(hub_log->count(status::LogLevel::debug, "dial-back probe for peer=" + site_id + " endpoint="), 1u);
  site.stop();
  hub.stop();
}

TEST(Journal, AnInboundFileThatCannotBeWrittenIsWarnedOf) {
  auto log = std::make_shared<test::RecordingSink>();
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  Node hub(io.context, io.root.ports(), config(dir.path() / "a", key));
  hub.start();
  // A directory where the file belongs.
  std::filesystem::create_directories(dir.path() / "b" / "connectivity" / "inbound.bin" / "held");
  auto settings = config(dir.path() / "b", key, {{"127.0.0.1", hub.port()}});
  settings.inbound = reach::Inbound::automatic;
  Node site(io.context, io.root.ports({.log = log.get()}), settings);
  site.start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::warn, "inbound resolution not persisted: ") >= 1; }));
  site.stop();
  hub.stop();
}

// A peer that answers with anything but its verdict: here, past its rate limit.
TEST(Journal, ADialBackNobodyAnswersIsSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto hub_config = config(dir.path() / "a", key);
  hub_config.dial_back_min_interval = std::chrono::hours(1);
  Node hub(io.context, io.root.ports(), hub_config);
  hub.start();
  auto settings = config(dir.path() / "b", key, {{"127.0.0.1", hub.port()}});
  settings.inbound = reach::Inbound::automatic;
  // Asks again at once: the first is answered, the next is past the limit.
  settings.reprobe_while_capable = 100ms;
  settings.reprobe_while_incapable = 100ms;
  Node site(io.context, io.root.ports({.log = log.get()}), settings);
  site.start();
  const auto hub_id = identity::to_string(hub.context().identity().id()).substr(0, 12);
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "dial-back probe not answered peer=" + hub_id + " error=") >= 1; }));
  site.stop();
  hub.stop();
}

TEST(Journal, StoppingTheLoopsIsSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair({}, {}, false, {.log = log.get()});
  pair.b->start();
  pair.b->stop();
  EXPECT_EQ(log->count(status::LogLevel::debug, "shutdown: node maintenance request_stop"), 1u);
}

TEST(Journal, ATelemetrySampleThatFailsIsSaidAndTheLoopGoesOn) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair([&](NodeConfig& c) { c.telemetry_fields = [](status::Telemetry&) { throw std::runtime_error("sampling broke"); }; }, {}, false, {.log = log.get()});
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "telemetry refresh skipped: sampling broke") >= 2; }));
}

TEST(Journal, AnIdentityResetThatCannotReachAPeerIsSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto a_config = config(dir.path() / "a", key);
  Node a(io.context, io.root.ports({.log = log.get()}), a_config);
  a.start();
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  b.start();
  ASSERT_TRUE(eventually([&] { return knows(a, b.context().identity().id()); }));
  const auto host = a.membership().active().front().host;
  b.stop();
  membership::IdentityReset reset;
  reset.host = "10.9.9.9";
  reset.port = 7437;
  reset.epoch = 1;
  reset.reset_unix_ms = 1;
  reset.reason = "disk replaced";
  a.propagate_identity_reset(reset, 500ms);
  EXPECT_GE(log->count(status::LogLevel::debug, "identity reset propagation to " + host + ": "), 1u);
  a.stop();
}

// A peer that cannot say what address it saw: the external address then comes from the lookup.
std::string unanswered(const membership::NodeRecord&, std::chrono::milliseconds) { throw std::runtime_error("no answer"); }

TEST(Journal, AnEndpointThatChangesIsSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair(
      [&](NodeConfig& c) {
        c.connectivity.external_ip.enabled = true;
        c.external_ip = [](std::chrono::milliseconds, reach::AddressFamily) { return std::string("203.0.113.7"); };
        c.peer_sighting = unanswered;
      },
      {}, false, {.log = log.get()});
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::info, "node advertised endpoint changed from=127.0.0.1:") == 1; }));
  EXPECT_EQ(log->count(status::LogLevel::info, " to=203.0.113.7:"), 1u);
}

// The built-in lookup checks its service against the CAs the root's environment names, never ones
// OpenSSL finds for itself: a bundle that is not one ends the lookup before anything is dialled.
TEST(Node, TheExternalIpLookupTrustsWhatTheRootsEnvironmentNames) {
  test::TempDir dir;
  const auto bundle = dir.path() / "not-a-bundle.pem";
  std::ofstream(bundle) << "not PEM";
  const test::GivenEnvironment environment({{"SSL_CERT_FILE", bundle.string()}});
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair(
      [&](NodeConfig& c) {
        c.connectivity.external_ip.enabled = true;
        c.peer_sighting = unanswered;
      },
      {}, false, {.log = log.get(), .environment = &environment});
  pair.b->start();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::warn, bundle.string() + ": not a PEM certificate bundle") >= 1; }));
}

TEST(Journal, ANodeForgottenAtTheHorizonIsSaid) {
  auto log = std::make_shared<test::RecordingSink>();
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto a_config = config(dir.path() / "a", key);
  a_config.dead_after = 200ms;
  a_config.forget_after = 300ms;
  Node a(io.context, io.root.ports({.log = log.get()}), a_config);
  a.start();
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  b.start();
  ASSERT_TRUE(eventually([&] { return knows(a, b.context().identity().id()); }));
  b.stop();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::info, "membership: forgot 1 node(s) not heard of for the absence horizon") == 1; }));
  a.stop();
}

// Macha's defaults where Macha has them; the four no-progress settings are
// zero, by ruling A: every call states its own.
TEST(NodeConfig, TheDefaultsAreMachasOrRuled) {
  const NodeConfig defaults;
  EXPECT_EQ(defaults.control_no_progress.count(), 0);
  EXPECT_EQ(defaults.data_no_progress.count(), 0);
  EXPECT_EQ(defaults.control_stall_notice.count(), 0);
  EXPECT_EQ(defaults.data_stall_notice.count(), 0);
  EXPECT_EQ(defaults.exchange_budget, 30s);
  EXPECT_EQ(defaults.dial_back_min_interval, 10s);
  EXPECT_EQ(defaults.reprobe_while_incapable, 10min);
  EXPECT_EQ(defaults.reprobe_while_capable, 1h);
}

// cluster.cpp:38: a node with no failure domain of its own is its host's.
TEST(Node, AnEmptyFailureDomainIsTheHost) {
  Pair pair;
  EXPECT_EQ(pair.a->membership().self().failure_domain, "127.0.0.1");
  Pair named([](NodeConfig& c) { c.failure_domain = "rack-2"; });
  EXPECT_EQ(named.b->membership().self().failure_domain, "rack-2");
}

// A seed, not a master: it goes, and those who met through it carry on.
TEST(Node, TheOthersCarryOnWithoutTheSeed) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto seed = std::make_unique<Node>(io.context, io.root.ports(), config(dir.path() / "s", key));
  seed->start();
  const std::vector<net::Endpoint> bootstrap{{"127.0.0.1", seed->port()}};
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key, bootstrap));
  Node c(io.context, io.root.ports(), config(dir.path() / "c", key, bootstrap));
  b.start();
  c.start();
  const auto b_id = b.context().identity().id();
  const auto c_id = c.context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(b, c_id) && knows(c, b_id); }));
  seed->stop();
  seed.reset();
  std::this_thread::sleep_for(3s);  // past dead_after
  EXPECT_TRUE(knows(b, c_id));
  EXPECT_TRUE(knows(c, b_id));
  std::optional<membership::NodeRecord> peer;
  for (const auto& node : b.context().nodes().active())
    if (node.id == c_id) peer = node;
  ASSERT_TRUE(peer.has_value());
  EXPECT_TRUE(b.context().routes().call_and_wait(*peer, net::message::members, {}, sched::FrameType::control, 5s).reply);
  c.stop();
  b.stop();
}

// The node's hybrid clock (the HLC design): on the Context, its ceiling in a durable file when the
// node has no key custody, its counts on Diagnostics, and every stamp after a restart later than
// every stamp before, the wall set back between. Changed for 0.15.0's rule (the maintainer,
// 2026-12-11): set back past hlc_max_ahead, none is issued until the wall is near enough.
TEST(Node, ItsHybridClockIssuesLaterStampsAfterARestartWithTheWallSetBack) {
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  test::SteppedWall wall(1'790'000'000'000);
  contract::HlcStamp before;
  {
    Io io;
    auto settings = config(dir.path() / "a", key);
    Node node(io.context, io.root.ports({.wall = &wall}), settings);
    for (int i = 0; i < 100; ++i) before = node.context().hlc().now();
    const auto far = node.context().hlc().receive(contract::HlcStamp::of(wall.unix_ms() + 120'000, 0), "far peer");
    EXPECT_FALSE(far.merged);
    EXPECT_EQ(node.context().diagnostics().hlc.not_merged, 1u);
    EXPECT_EQ(node.context().diagnostics().hlc.peers.count("far peer"), 1u);
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "a" / "clock" / "hlc-ceiling"));
  }
  wall.advance(-60s);
  Io io;
  auto settings = config(dir.path() / "a", key);
  Node node(io.context, io.root.ports({.wall = &wall}), settings);
  EXPECT_THROW((void)node.context().hlc().now(), contract::ClockOutOfBounds);
  wall.advance(60s);
  EXPECT_GT(node.context().hlc().now(), before);
}

// With key custody the ceiling is a sealed counter, "dannan/hlc", and no plain file is written.
TEST(Node, ItsHybridClocksCeilingIsASealedCounterWithCustody) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node passphrase";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), dir.path() / "a", source, io.crypto.suite());
  auto with = config(dir.path() / "a", key);
  with.custody = source;
  Node node(io.context, io.root.ports(), with);
  const auto stamp = node.context().hlc().now();
  EXPECT_GT(node.context().identity().counter("dannan/hlc"), stamp.unix_ms());
  EXPECT_FALSE(std::filesystem::exists(dir.path() / "a" / "clock" / "hlc-ceiling"));
}

// A state that ran without custody keeps its ceiling in the plain file; given custody later, its
// sealed counters begin empty. The node starts from the larger of the two, so a wall behind the
// plain ceiling repeats no stamp, and the first raise seals it (Mimir's finding, 2026-12-23).
TEST(Node, ItsHybridClockGivenCustodyStartsAboveThePlainCeilingLeftBehind) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  test::SteppedWall wall(1'790'000'000'000);
  const auto state = dir.path() / "a";
  {
    Node node(io.context, io.root.ports({.wall = &wall}), config(state, key));
    (void)node.context().hlc().now();
  }
  const auto ceiling = wall.unix_ms() + 3'000;
  identity::write_clock_ceiling(io.root.files(), state, ceiling);
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node passphrase";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), state, source, io.crypto.suite());
  auto with = config(state, key);
  with.custody = source;
  Node node(io.context, io.root.ports({.wall = &wall}), with);
  const auto stamp = node.context().hlc().now();
  EXPECT_GT(stamp.unix_ms(), ceiling);
  EXPECT_GT(node.context().identity().counter("dannan/hlc"), ceiling);
}

// A state whose sealed counter already holds the plain ceiling, as Mimir's carry leaves it (equal,
// not above), starts cleanly and stamps past both.
TEST(Node, ItsHybridClockStartsWhenTheSealedAndPlainCeilingsAreEqual) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  test::SteppedWall wall(1'790'000'000'000);
  const auto state = dir.path() / "a";
  const auto source = identity::KeySource::typed_passphrase(
      [] {
        const std::string p = "node passphrase";
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
      },
      identity::Argon2Costs{1024, 1, 1});
  (void)identity::KeyCustody::create(io.root.files(), state, source, io.crypto.suite());
  auto with = config(state, key);
  with.custody = source;
  uint64_t sealed = 0;
  {
    Node node(io.context, io.root.ports({.wall = &wall}), with);
    (void)node.context().hlc().now();
    sealed = node.context().identity().counter("dannan/hlc");
  }
  ASSERT_GT(sealed, 0u);
  identity::write_clock_ceiling(io.root.files(), state, sealed);
  Node node(io.context, io.root.ports({.wall = &wall}), with);
  EXPECT_GT(node.context().hlc().now().unix_ms(), sealed);
}

// Without custody the ceiling is a durable file, and a disk that will not take it refuses the
// stamp: none is issued past a ceiling that is not held. Once the disk takes it, stamps go on,
// each under the ceiling written.
TEST(Node, AStampWhoseCeilingTheDiskRefusesIsNotIssued) {
  Io io;
  test::TempDir dir;
  storage::FaultingFileSystem files(io.root.files());
  Node node(io.context, io.root.ports({.files = &files}), config(dir.path() / "a", cluster_key(dir.path())));
  const auto clock = dir.path() / "a" / "clock";
  const auto fault = files.arm({clock, storage::every_operation, ENOSPC});
  EXPECT_THROW((void)node.context().hlc().now(), std::runtime_error);
  EXPECT_FALSE(std::filesystem::exists(clock / "hlc-ceiling"));
  files.clear(fault);
  const auto stamp = node.context().hlc().now();
  std::ifstream in(clock / "hlc-ceiling");
  uint64_t ceiling = 0;
  ASSERT_TRUE(in >> ceiling);
  EXPECT_GT(ceiling, stamp.unix_ms());
}

// The ceiling is what keeps a restarted node's stamps past its earlier ones, so one that is there
// and cannot be read, or is no number, refuses the start and names the file. Only an absent one is
// no ceiling yet.
TEST(Node, AClockCeilingThatCannotBeReadRefusesTheStart) {
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  const auto ceiling = dir.path() / "a" / "clock" / "hlc-ceiling";
  Io io;
  storage::FaultingFileSystem files(io.root.files());
  const auto started = [&]() -> std::string {
    try {
      Node node(io.context, io.root.ports({.files = &files}), config(dir.path() / "a", key));
      (void)node.context().hlc().now();
      return {};
    } catch (const std::exception& error) {
      return error.what();
    }
  };
  ASSERT_EQ(started(), "");
  ASSERT_TRUE(std::filesystem::exists(ceiling));
  const auto fault = files.arm({ceiling, storage::opening_to_read, EIO});
  const auto unread = started();
  EXPECT_NE(unread.find(ceiling.string() + " cannot be read"), std::string::npos) << unread;
  files.clear(fault);
  EXPECT_EQ(started(), "");
  for (const std::string held : {"", "soon\n", "12 13\n", "99999999999999999999999\n"}) {
    std::ofstream(ceiling, std::ios::trunc) << held;
    const auto garbled = started();
    EXPECT_NE(garbled.find(ceiling.string() + " is not a ceiling"), std::string::npos) << "held '" << held << "': " << garbled;
  }
  std::filesystem::remove(ceiling);
  EXPECT_EQ(started(), "");
}

// A node whose state directory the disk refuses is not built: nothing of it runs half made.
TEST(Node, ANodeWhoseStateTheDiskRefusesIsNotBuilt) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  storage::FaultingFileSystem files(io.root.files());
  const auto fault = files.arm({dir.path() / "a", storage::every_operation, EACCES});
  EXPECT_THROW(Node(io.context, io.root.ports({.files = &files}), config(dir.path() / "a", key)), std::runtime_error);
  files.clear(fault);
  EXPECT_NO_THROW(Node(io.context, io.root.ports({.files = &files}), config(dir.path() / "a", key)));
}

// The loop re-probes on its cadence, and a capability it resolves reaches a
// peer by gossip.
TEST(Node, AnAutomaticNodeReprobesAndItsCapabilityReachesAPeer) {
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair(
      [&](NodeConfig& c) {
        c.inbound = reach::Inbound::automatic;
        c.reprobe_while_capable = 150ms;
        c.reprobe_while_incapable = 150ms;
      },
      {}, false, {.log = log.get()});
  pair.b->start();
  const auto b_id = pair.b->context().identity().id();
  EXPECT_TRUE(eventually([&] { return log->count(status::LogLevel::debug, "dial-back probe peer=") >= 1; }));
  EXPECT_TRUE(eventually([&] {
    for (const auto& node : pair.a->context().nodes().active())
      if (node.id == b_id && node.inbound_capable()) return true;
    return false;
  }));
}

// One traffic instance: a node's accepted sessions and its dialled ones count
// in the same place.
TEST(Node, ItsDialledAndAcceptedSessionsCountInOneInstance) {
  constexpr net::MessageType echo_data = net::message_type("test/echo_data");
  const auto answer = [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
    return net::Handled::processed({net::message::ok, request.payload, {}});
  };
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  Node a(io.context, io.root.ports(), config(dir.path() / "a", key));
  a.context().routes().add({"test/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
  a.start();
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  b.context().routes().add({"test/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
  b.start();
  const auto b_id = b.context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(a, b_id); }));
  std::optional<membership::NodeRecord> peer;
  for (const auto& node : a.context().nodes().active())
    if (node.id == b_id) peer = node;
  ASSERT_TRUE(peer.has_value());
  const auto control_class = static_cast<size_t>(sched::FrameType::control);
  const auto foreground_class = static_cast<size_t>(sched::FrameType::foreground);
  // CONTROL arrived on the session B dialled; A dials DATA itself for this call.
  ASSERT_TRUE(eventually([&] { return a.traffic().in_bytes[control_class] > 0; }));
  EXPECT_EQ(a.traffic().in_bytes[foreground_class], 0u);
  ASSERT_TRUE(a.context().routes().call_and_wait(*peer, echo_data, net::Bytes(5000, 1), sched::FrameType::foreground, 10s).reply);
  EXPECT_TRUE(eventually([&] { return a.traffic().in_bytes[foreground_class] >= 5000; }));
  EXPECT_GT(a.traffic().in_bytes[control_class], 0u);
  b.stop();
  a.stop();
  // Both ends retired and closed on each other's close: no linger was cut.
  EXPECT_EQ(a.traffic().retire_lingers_cut, 0u);
  EXPECT_EQ(b.traffic().retire_lingers_cut, 0u);
}

TEST(StateLock, ASecondNodeOnOneStatePathIsRefused) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  Node first(io.context, io.root.ports(), config(dir.path() / "a", key));
  // A file a second node would read and complain of, had it got that far.
  std::filesystem::create_directories(dir.path() / "a" / "telemetry");
  std::ofstream(dir.path() / "a" / "telemetry" / "last-known.bin") << "not this";
  auto settings = config(dir.path() / "a", key);
  auto log = std::make_shared<test::RecordingSink>();
  EXPECT_THROW(Node second(io.context, io.root.ports({.log = log.get()}), settings), std::exception);
  EXPECT_EQ(log->count(status::LogLevel::warn, "persisted telemetry ignored"), 0u);
}

// The node's timer and a call's deadline follow its injected time, so a
// hosted system testing on stepped time can move them.
TEST(Time, AfterAndACallsDeadlineFollowTheInjectedTime) {
  constexpr net::MessageType held = net::message_type("test/held");
  test::Gate gate;
  test::SteppedTime time;
  std::atomic<bool> fired{false};
  std::promise<net::CallOutcome> answered;
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto a_config = config(dir.path() / "a", key);
  Node a(io.context, io.root.ports({.time = &time}), a_config);
  a.start();
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key));
  test::GateOpener opener(gate);  // After b: an early return opens the gate before b's stop waits for the held call.
  b.context().routes().add({"test/held", net::Lanes::control, net::Frames::control_only, false},
                           [&](const membership::NodeRecord&, sched::FrameType, const net::Message&) {
                             gate.enter_and_wait();
                             return net::Handled::processed({net::message::ok, {}, {}});
                           });
  b.start();
  a.context().time().after(1h, [&] { fired = true; });
  std::this_thread::sleep_for(50ms);
  EXPECT_FALSE(fired.load());
  auto future = answered.get_future();
  a.context().routes().call(b.context().nodes().self(), held, {}, sched::FrameType::control, 2h, io.context.get_executor(),
                            [&](net::CallOutcome outcome) { answered.set_value(std::move(outcome)); });
  ASSERT_TRUE(gate.wait_for_entries(1));
  EXPECT_EQ(future.wait_for(50ms), std::future_status::timeout);
  time.advance(1h);
  EXPECT_TRUE(eventually([&] { return fired.load(); }));
  EXPECT_EQ(future.wait_for(50ms), std::future_status::timeout);
  time.advance(1h);
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  const auto outcome = future.get();
  EXPECT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("deadline of 7200000 ms passed"), std::string::npos) << outcome.failure;
  gate.open();
  b.stop();
  a.stop();
}

// Law 1 and a clean stop: a peer learnt on an io thread reaches the disk by the
// roster thread, and a disk that refuses costs a recorded fault, not the transport.
TEST(Node, TheRosterIsWrittenOffTheIoThreadsAndAtStop) {
  Pair pair;
  pair.b->start();
  const auto b_id = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b_id); }));
  const auto path = pair.dir.path() / "a" / "membership" / "known-nodes.bin";
  EXPECT_TRUE(eventually([&] { return std::filesystem::exists(path); }));
  const auto names = [&] {
    std::set<std::string> out;
    for (const auto& status : pair.a->diagnostics().threads) out.insert(status.name);
    return out;
  };
  EXPECT_TRUE(eventually([&] { return names().contains("cluster-roster"); }));
  pair.b->stop();
  pair.a->stop();
  const contract::SteadyTimeSource steady;
  const contract::SystemWallClock wall;
  membership::Membership reloaded(membership::NodeRecord{}, 2s, &steady, &wall, storage::Location(pair.io.root.files(), path));
  const auto all = reloaded.all();
  EXPECT_TRUE(std::any_of(all.begin(), all.end(), [&](const membership::NodeRecord& node) { return node.id == b_id; }));
}

TEST(Node, ARosterThatCannotBeWrittenIsAFaultAndTheNodeGoesOn) {
  test::TempDir dir;
  Io io;
  const auto key = cluster_key(dir.path());
  Node a(io.context, io.root.ports(), config(dir.path() / "a", key));
  a.start();
  const auto path = dir.path() / "a" / "membership" / "known-nodes.bin";
  std::filesystem::remove_all(path);
  std::filesystem::create_directories(path / "in-the-way");
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key, {{"127.0.0.1", a.port()}}));
  b.start();
  const auto b_id = b.context().identity().id();
  EXPECT_TRUE(eventually([&] { return knows(a, b_id); }));
  EXPECT_TRUE(eventually([&] {
    for (const auto& status : a.diagnostics().threads)
      if (status.name == "cluster-roster" && status.faults > 0) return true;
    return false;
  }));
  std::filesystem::remove_all(path);
  b.stop();
  a.stop();
}

// An authenticated peer is on the roster before its first request can be read, on a
// session it dialled: there is no window for "not a node of this cluster".
TEST(Node, APeersFirstRequestFindsItOnTheRoster) {
  constexpr net::MessageType ask = net::message_type("test/ask");
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  std::atomic<int> refused{0};
  std::atomic<int> allowed{0};
  Node a(io.context, io.root.ports(), config(dir.path() / "a", key));
  a.context().routes().add({"test/ask", net::Lanes::control, net::Frames::any, false},
                           [&](const membership::NodeRecord& peer, sched::FrameType, const net::Message&) {
                             contract::Principal principal;
                             principal.kind = contract::Principal::Kind::node;
                             principal.id = identity::to_string(peer.id);
                             ++(a.context().identity().verify(principal, "anything").allowed ? allowed : refused);
                             return net::Handled::processed({net::message::ok, {}, {}});
                           });
  a.start();
  // Knows no seed, so nothing has told A of it but its own connection.
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key));
  b.start();
  const auto outcome = b.context().routes().call_and_wait(net::Endpoint{"127.0.0.1", a.port()}, ask, {}, sched::FrameType::control, 5s);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(allowed.load(), 1);
  EXPECT_EQ(refused.load(), 0);
  b.stop();
  a.stop();
}

// Opens frames as the real one does, and once, on opening one that carries `wanted`, runs `met` before
// the session has the frame.
class MeetingAead final : public crypto::Aead {
 public:
  MeetingAead(const crypto::Aead& real, net::Bytes wanted) : _real(real), _wanted(std::move(wanted)) {}
  std::function<void()> met;

  crypto::AlgorithmId id() const noexcept override { return _real.id(); }
  size_t key_size() const noexcept override { return _real.key_size(); }
  size_t nonce_size() const noexcept override { return _real.nonce_size(); }
  size_t tag_size() const noexcept override { return _real.tag_size(); }
  crypto::Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext,
                     std::span<const uint8_t> aad) const override {
    return _real.seal(key, nonce, plaintext, aad);
  }
  std::optional<crypto::Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const override {
    return _real.open(key, nonce, sealed, aad);
  }
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override {
    _real.seal_into(key, nonce, in, out, aad, tag);
  }
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override {
    const bool opened = _real.open_into(key, nonce, tag, in, out, aad);
    if (opened && out.size() >= _wanted.size() && std::equal(_wanted.begin(), _wanted.end(), out.end() - static_cast<std::ptrdiff_t>(_wanted.size())) &&
        !_was_met.exchange(true))
      met();
    return opened;
  }

 private:
  const crypto::Aead& _real;
  const net::Bytes _wanted;
  mutable std::atomic<bool> _was_met{false};
};

// A node stopped and destroyed while its io context runs on, with a peer still sending: a message read
// before the stop does not reach it afterwards. Dagda's in-process restart, under its delete stress. The
// stop is made to come between a message's opening and its delivery: it has closed the session once a
// call the node had waiting there has failed. What keeps it out here is the stop's order: the node
// stops serving, which stops its scheduler, dropping what is queued and joining the workers, before it
// stops calling, which closes the session the call waits on; so the message, opened as that call fails,
// finds no worker to run it. The looks behind that (Session::admit() looks whether its session closed,
// the stopping scheduler takes no job, and its run() looks whether the session closed) are not reached
// by this order; each is forced in its own test (Session.AFrameOpenedAsAnotherThreadClosesIsNotAdmitted,
// Scheduler.AJobWhoseSessionClosedIsNotStarted).
TEST(Node, ARestartOnASharedIoContextLeavesNothingBehind) {
  constexpr net::MessageType news = net::message_type("test/news");
  constexpr net::MessageType held = net::message_type("test/held");
  std::promise<net::CallOutcome> waiting;
  const net::Bytes told(4096, 1);
  const crypto::openssl::StandardSuite crypto;
  const auto& s = crypto.suite();
  MeetingAead meeting(s.frames, told);
  const crypto::Suite met_suite{s.entropy, s.exchange, s.identity, s.verifier, meeting, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
  // Before the io, as every node's ports are: a wait of a stopped node may still read its clock there.
  test::RootPorts a_root(met_suite);
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());

  std::promise<void> let_go;
  const auto released = let_go.get_future().share();
  std::promise<void> holding;
  Node b(io.context, io.root.ports(), config(dir.path() / "b", key));
  // After b: an early return lets the held call go before b's stop waits for it.
  struct LetGoAtEnd {
    std::promise<void>& let_go;
    ~LetGoAtEnd() {
      try {
        let_go.set_value();
      } catch (const std::future_error&) {
      }
    }
  } let_go_at_end{let_go};
  b.context().routes().add({"test/held", net::Lanes::control, net::Frames::any, false},
                           [&](const membership::NodeRecord&, sched::FrameType, const net::Message&) {
                             holding.set_value();
                             released.wait();
                             return net::Handled::processed({net::message::ok, {}, {}});
                           });
  b.context().routes().add({"test/news", net::Lanes::control, net::Frames::any, true},
                           [](const membership::NodeRecord&, sched::FrameType, const net::Message&) { return net::Handled::processed(); });
  b.start();

  auto a_config = config(dir.path() / "a", key, {{"127.0.0.1", b.port()}});
  a_config.leave_notice = 0ms;  // A stop that says goodbye first would wait for the session held here.
  std::atomic<int> heard{0};
  const auto started = [&](const Ports& ports) {
    auto a = std::make_unique<Node>(io.context, ports, a_config);
    a->context().routes().add({"test/news", net::Lanes::control, net::Frames::any, true},
                              [&](const membership::NodeRecord&, sched::FrameType, const net::Message&) {
                                ++heard;
                                return net::Handled::processed();
                              });
    a->start();
    return a;
  };
  const auto record_of = [](const Node& at, const identity::NodeId& id) {
    std::optional<membership::NodeRecord> out;
    for (const auto& node : at.context().nodes().active())
      if (node.id == id) out = node;
    return out;
  };

  auto a = started(a_root.ports());
  const auto a_id = a->context().identity().id();
  const auto b_id = b.context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(b, a_id) && knows(*a, b_id); }));

  auto failed = waiting.get_future();
  std::thread stopping;
  std::promise<void> met;
  bool closed_first = false;
  (void)a->context().routes().call(*record_of(*a, b_id), held, {}, sched::FrameType::control, 30s, io.context.get_executor(),
                                   [&](net::CallOutcome outcome) { waiting.set_value(std::move(outcome)); });
  ASSERT_EQ(holding.get_future().wait_for(10s), std::future_status::ready);
  // Armed after the last early return, so it never runs with stopping, met or closed_first gone; only the news
  // frame below meets it.
  meeting.met = [&] {
    stopping = std::thread([&] { a->stop(); });
    closed_first = failed.wait_for(10s) == std::future_status::ready;
    met.set_value();
  };
  (void)b.context().routes().call(*record_of(b, a_id), news, net::Bytes(told), sched::FrameType::control, 2s, io.context.get_executor(),
                                  [](net::CallOutcome) {});
  const bool was_met = met.get_future().wait_for(20s) == std::future_status::ready;
  EXPECT_TRUE(was_met);
  if (stopping.joinable()) stopping.join();
  let_go.set_value();
  EXPECT_TRUE(closed_first);
  if (was_met) {
    EXPECT_FALSE(failed.get().reply);
  }
  EXPECT_EQ(heard.load(), 0);
  a.reset();

  // Started again on the same io, it hears what is sent to it now, and that alone.
  a = started(io.root.ports());
  ASSERT_TRUE(eventually([&] { return a->context().nodes().directly_reachable(b_id) && b.context().nodes().directly_reachable(a_id); }));
  (void)b.context().routes().call(*record_of(b, a_id), news, net::Bytes(told), sched::FrameType::control, 5s, io.context.get_executor(),
                                  [](net::CallOutcome) {});
  EXPECT_TRUE(eventually([&] { return heard.load() > 0; }));
  EXPECT_EQ(heard.load(), 1);
  a->stop();
  b.stop();
}

// An acceptor store as a hosted system would keep one in memory.
class MemoryStore final : public agree::AcceptorStore {
 public:
  // The size of the value kept under a name; none when nothing is.
  std::optional<size_t> value_size(agree::Slot slot, const std::string& name) {
    std::lock_guard lock(_mutex);
    const auto found = _held.find({slot, name});
    if (found == _held.end() || !found->second.value) return std::nullopt;
    return found->second.value->size();
  }
  void load(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) override {
    agree::Held out;
    {
      std::lock_guard lock(_mutex);
      out.slot = _slots[slot];
      out.floor = _floor;
      for (const auto& name : names) {
        out.names.push_back(name);
        out.states.push_back(_held[{slot, std::string(name.begin(), name.end())}]);
      }
      if (every)
        for (const auto& [key, state] : _held) {
          const agree::Name name(key.second.begin(), key.second.end());
          if (key.first != slot || std::find(names.begin(), names.end(), name) != names.end()) continue;
          out.names.push_back(name);
          out.states.push_back(state);
        }
    }
    if (!values)
      for (auto& state : out.states) state.value.reset();
    done(std::move(out));
  }
  // Takes no deltas: every one is asked for whole, and nothing kept.
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) override {
    Kept out;
    for (size_t i = 0; i < held.states.size(); ++i)
      if (held.states[i].delta) out.need_whole.push_back(i);
    if (!out.need_whole.empty()) return done(std::move(out));
    {
      std::lock_guard lock(_mutex);
      _slots[slot] = held.slot;
      _floor = held.floor;
      for (size_t i = 0; i < held.names.size(); ++i) {
        auto& kept = _held[{slot, std::string(held.names[i].begin(), held.names[i].end())}];
        auto state = held.states[i];
        // Held, not carried: the value stays as it is.
        if (state.has_value && !state.value) state.value = kept.value;
        kept = std::move(state);
      }
    }
    out.kept = true;
    done(std::move(out));
  }
  bool ready() const override { return true; }

 private:
  std::mutex _mutex;
  // Keyed by the name's bytes as a string: GCC 14 at -O3 misreads a map of byte vectors.
  std::map<std::pair<agree::Slot, std::string>, agree::AcceptorState> _held;
  std::map<agree::Slot, agree::SlotState> _slots;
  agree::Ballot _floor;
};

const agree::Slot k_slot = agree::slot_of(agree::Name{'k'}, agree::default_slots);

agree::Outcome told_within(const std::function<void(std::function<void(agree::Outcome)>)>& start) {
  auto told = std::make_shared<std::promise<agree::Outcome>>();
  start([told](agree::Outcome outcome) { told->set_value(std::move(outcome)); });
  auto future = told->get_future();
  if (future.wait_for(30s) != std::future_status::ready) return {};
  return future.get();
}

agree::Outcome agree_now(Node& node, const std::vector<identity::NodeId>& replicas, uint64_t version, agree::Change change, std::chrono::milliseconds deadline,
                         Io& io) {
  return told_within([&](std::function<void(agree::Outcome)> done) {
    node.context().agreement().change("test", k_slot, {agree::Name{'k'}}, replicas, version, std::move(change), {}, deadline, io.context.get_executor(),
                                      std::move(done));
  });
}

// A store that keeps as MemoryStore does, but holds each keep's completion until the test lets
// it go: a store whose disk is slow as the node stops.
class HeldKeepStore final : public agree::AcceptorStore {
 public:
  void load(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) override {
    _store.load(slot, names, every, values, std::move(done));
  }
  // Holds only a keep that names the slot's served set, as founding's accept does: that keep's
  // completion publishes the slot advert, the path into the node. Every other keep completes.
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) override {
    Kept out;
    {
      std::lock_guard lock(_mutex);
      _store.keep(slot, held, [&out](Kept kept) { out = std::move(kept); });
      if (held.slot.served) {
        _kept = out;
        _held.push_back(std::move(done));
        return;
      }
    }
    done(std::move(out));
  }
  bool ready() const override { return true; }
  size_t waiting() {
    std::lock_guard lock(_mutex);
    return _held.size();
  }
  // Each held completion, posted as a store completes from its own thread; `ran` counts those
  // that have returned.
  size_t release(asio::io_context& io, std::atomic<size_t>& ran) {
    std::lock_guard lock(_mutex);
    const auto count = _held.size();
    for (auto& done : _held)
      asio::post(io, [done = std::move(done), kept = _kept, &ran] {
        done(kept);
        ++ran;
      });
    _held.clear();
    return count;
  }

 private:
  MemoryStore _store;
  Kept _kept;
  std::mutex _mutex;
  std::vector<std::function<void(Kept)>> _held;
};

// A store's completion that runs after its node is destroyed reaches nothing of the node (Mimir's
// ASan report on 0.9.2: a keep posted as the node stopped ran after it, and the slot advert it
// published wrote into the node's freed roster). Under ASan this is the use-after-free itself.
TEST(Node, AStoreCompletionAfterItsNodeIsDestroyedReachesNothingOfIt) {
  std::atomic<size_t> ran{0};
  Pair pair({}, {}, true);
  auto store = std::make_shared<HeldKeepStore>();
  pair.a->context().agreement().serve("test", "test", store);
  // Not waited for: with the node gone, each slot's run waits out its own deadline in turn.
  pair.a->context().agreement().found("test", 2s, pair.io.context.get_executor(), [](agree::Outcome) {});
  ASSERT_TRUE(eventually([&] { return store->waiting() > 0; }));
  pair.b.reset();
  pair.a->stop();
  pair.a.reset();
  const auto held = store->release(pair.io.context, ran);
  EXPECT_GT(held, 0u);
  // Each completion runs to its end, reaching nothing of the node it was for.
  EXPECT_TRUE(eventually([&] { return ran.load() == held; }));
}

// The advert cap: a space served where its adverts cannot all be placed is refused to the caller whole, so nothing of
// it is left: no space served, and none of its adverts on the record. Before, the space stayed served and the adverts
// placed before the refusal stayed on the record. Its slot advert counts too: a space served is never left unseen by
// its peers for want of room for it, so the room is held from the serve.
TEST(Node, ASpaceServedAtTheAdvertCapIsRefusedWhole) {
  Pair pair;
  auto& nodes = pair.a->context().nodes();
  auto& agreement = pair.a->context().agreement();
  auto filled = fill_adverts(nodes);
  ASSERT_GE(filled.size(), 8u);
  // Room is made one advert at a time: each serve without room for all of the space's adverts is refused whole.
  bool served = false;
  while (!served && !filled.empty()) {
    nodes.withdraw(filled.back());
    filled.pop_back();
    const auto before = nodes.self().adverts;
    try {
      agreement.serve("test", "test", std::make_shared<MemoryStore>());
      served = true;
    } catch (const std::invalid_argument& refused) {
      EXPECT_EQ(std::string(refused.what()).find("already served"), std::string::npos) << "a refused space stayed served: " << refused.what();
      EXPECT_EQ(nodes.self().adverts, before) << "a refused serve left its adverts on the record";
    }
  }
  ASSERT_TRUE(served);
  EXPECT_TRUE(nodes.self().adverts.contains(agree::Agreement::slot_advert("test"))) << "the space was served without room for its slot advert";
}

// The placement paper, sections 1 and 9 (0.16.0): every node serves the roster's space on a FileStore
// under its state directory, to proposers advertising dannan.roster, and advertises it itself. What
// is agreed there is on disk: a node restarted on the same state reads it back.
TEST(Node, ServesTheRosterSpaceOnDiskAndAdvertisesIt) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  const auto self = cfg.agreement_genesis.front();
  const auto slot = agree::slot_of(agree::Name{'r'}, cfg.agreement_slots);
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    EXPECT_TRUE(std::filesystem::is_directory(dir.path() / "n" / "agreement" / "roster"));
    EXPECT_TRUE(eventually([&] { return node.context().nodes().self().adverts.contains(placement::roster_space); }));
    EXPECT_THROW(node.context().agreement().serve(placement::roster_space, placement::roster_space, std::make_shared<MemoryStore>()), std::invalid_argument);
    const auto founded =
        told_within([&](auto done) { node.context().agreement().found(placement::roster_space, 10s, io.context.get_executor(), std::move(done)); });
    ASSERT_TRUE(founded.committed) << founded.why;
    const auto written = told_within([&](auto done) {
      node.context().agreement().change(
          placement::roster_space, slot, {agree::Name{'r'}}, {self}, 0,
          [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{'v', '1'}}, {}}; }, {}, 10s, io.context.get_executor(),
          std::move(done));
    });
    ASSERT_TRUE(written.committed) << written.why;
    node.stop();
  }
  Node again(io.context, io.root.ports(), cfg);
  again.start();
  const auto read = told_within([&](auto done) {
    again.context().agreement().read(placement::roster_space, slot, {agree::Name{'r'}}, {self}, 0, {}, 10s, io.context.get_executor(), std::move(done));
  });
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_TRUE(read.values[0]);
  EXPECT_EQ(*read.values[0], (agree::Bytes{'v', '1'}));
  again.stop();
}

// The served-spaces gate on a node (0.16.0, the placement paper, part 1): a space served for the first time is named in
// the node's record, durably, and its sequence acknowledged in the roster space before the store votes; the space is
// fresh only until then, and stays named across a restart. Diagnostics name a space held back.
TEST(Node, AServedSpaceIsNamedAndAcknowledgedBeforeItVotes) {
  Io io;
  test::TempDir dir;
  storage::PosixFileSystem fs;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  const auto self = cfg.agreement_genesis.front();
  const auto acknowledged = [&](Node& node) {
    const auto name = placement::served_name(self);
    const auto read = told_within([&](auto done) {
      node.context().agreement().read(placement::roster_space, 0, {name}, {self}, 0, {}, 10s, io.context.get_executor(), std::move(done));
    });
    return read.committed && read.values.size() == 1 && read.values[0].has_value();
  };
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    EXPECT_TRUE(node.context().fresh("test"));
    node.context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
    ASSERT_TRUE(eventually([&] {
      const auto record = identity::load_served_spaces(dir.path() / "n", fs);
      return record && record->names("test") && record->sequence == 1;
    }));
    EXPECT_FALSE(node.context().fresh("test"));
    EXPECT_TRUE(node.context().fresh("other"));
    EXPECT_TRUE(eventually([&] { return node.context().diagnostics().held_spaces.empty(); }));
    EXPECT_TRUE(acknowledged(node));
    const auto founded = told_within([&](auto done) { node.context().agreement().found("test", 10s, io.context.get_executor(), std::move(done)); });
    EXPECT_TRUE(founded.committed) << founded.why;
    node.stop();
  }
  Node again(io.context, io.root.ports(), cfg);
  EXPECT_FALSE(again.context().fresh("test"));
}

// Founded while it runs (0.16.0; Nightcap's report): a space served before the founding votes after it, and registers
// made before it find the set, with no restart. The node is new, so its served-spaces gate is a real one.
TEST(Node, ASpaceServedBeforeALiveFoundingVotesAfterIt) {
  Io io;
  test::TempDir dir;
  Node node(io.context, io.root.ports(), config(dir.path() / "n", cluster_key(dir.path())));
  node.start();
  node.context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  node.context().nodes().advertise("test", {});
  const contract::SteadyTimeSource steady;
  agree::Registers registers(node.context().agreement(), "test", &steady);
  const auto put = [&] {
    return told_within([&](auto done) {
      registers.change(
          agree::Name{'k'}, [](std::optional<agree::Bytes>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, 10s, io.context.get_executor(),
          std::move(done));
    });
  };
  const auto early = put();
  EXPECT_FALSE(early.committed);
  EXPECT_NE(early.why.find("not yet founded"), std::string::npos) << early.why;
  ASSERT_FALSE(node.context().diagnostics().held_spaces.empty());

  auto told = std::make_shared<std::promise<agree::Founded>>();
  auto answer = told->get_future();
  node.context().founding().found({}, 10s, io.context.get_executor(), [told](agree::Founded founded) { told->set_value(std::move(founded)); });
  ASSERT_EQ(answer.wait_for(20s), std::future_status::ready);
  const auto founded = answer.get();
  ASSERT_TRUE(founded.founded) << founded.why;
  EXPECT_TRUE(eventually([&] { return node.context().diagnostics().held_spaces.empty(); }))
      << (node.context().diagnostics().held_spaces.empty() ? std::string() : node.context().diagnostics().held_spaces.front().why);
  const auto after = put();
  EXPECT_TRUE(after.committed) << after.why;
  node.stop();
}

// The same of two nodes over real sessions, founded by one of them: a space served before the founding and one served
// after it both open on both nodes, and each node's registers commit, those made before the founding among them.
TEST(Node, TwoNodesFoundedLiveServeTheirSpacesWithNoRestart) {
  Pair pair;
  pair.b->start();
  const std::array<Node*, 2> nodes{pair.a.get(), pair.b.get()};
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  const contract::SteadyTimeSource steady;
  const auto serve = [&](const std::string& space) {
    std::vector<agree::Registers> out;
    for (auto* node : nodes) {
      node->context().agreement().serve(space, space, std::make_shared<MemoryStore>());
      node->context().nodes().advertise(space, {});
      out.emplace_back(node->context().agreement(), space, &steady);
    }
    return out;
  };
  const auto open = [&] { return std::all_of(nodes.begin(), nodes.end(), [](Node* node) { return node->context().diagnostics().held_spaces.empty(); }); };
  const auto advertised = [&](const std::string& space) {
    return std::all_of(nodes.begin(), nodes.end(), [&](Node* node) {
      const auto roster = node->context().nodes().active();
      return std::count_if(roster.begin(), roster.end(), [&](const membership::NodeRecord& record) { return record.adverts.contains(space); }) == 2;
    });
  };
  // Each node's registers change a name of their own.
  const auto put = [&](agree::Registers& registers, uint8_t name) {
    return told_within([&](auto done) {
      registers.change(
          agree::Name{name}, [](std::optional<agree::Bytes>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, 10s, pair.io.context.get_executor(),
          std::move(done));
    });
  };
  auto before = serve("before");
  ASSERT_FALSE(open());

  auto told = std::make_shared<std::promise<agree::Founded>>();
  auto answer = told->get_future();
  pair.a->context().founding().found({}, 10s, pair.io.context.get_executor(), [told](agree::Founded founded) { told->set_value(std::move(founded)); });
  ASSERT_EQ(answer.wait_for(20s), std::future_status::ready);
  const auto founded = answer.get();
  ASSERT_TRUE(founded.founded) << founded.why;
  ASSERT_TRUE(founded.record);
  EXPECT_EQ(founded.record->set.size(), 2u);

  auto after = serve("after");
  ASSERT_TRUE(eventually([&] { return open() && advertised("before") && advertised("after"); }, 30s))
      << "a: " << pair.a->context().diagnostics().roster_why << "; b: " << pair.b->context().diagnostics().roster_why;
  for (auto* registers : {&before, &after})
    for (size_t i = 0; i < nodes.size(); ++i) {
      const auto written = put((*registers)[i], static_cast<uint8_t>('a' + i));
      EXPECT_TRUE(written.committed) << (registers == &before ? "before" : "after") << ", through node " << i << ": " << written.why;
    }
}

// A state directory restored from before a space was named (0.16.0, part 1): its record's sequence is lower than the
// one agreed for the node, so the gate holds the space back until it has recovered, takes the agreed sequence back,
// and only then names the space again under a higher sequence. Nothing it says before then is a vote. The space is
// served before the start, so the gate always finds it there to recover; and the node is a cluster of one, which
// recovers only as its operator states (RecoverOptions::alone).
TEST(Node, ARestoredStateDirectoryRecoversBeforeItsSpacesVote) {
  Io io;
  test::TempDir dir;
  storage::PosixFileSystem fs;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  const auto before = identity::load_served_spaces(dir.path() / "n", fs);
  ASSERT_TRUE(before);
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    node.context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
    ASSERT_TRUE(eventually([&] {
      const auto record = identity::load_served_spaces(dir.path() / "n", fs);
      return record && record->names("test") && node.context().diagnostics().held_spaces.empty();
    }));
    node.stop();
  }
  // The record as it was before the space was named: what a restore from an older copy brings back.
  identity::store_served_spaces(dir.path() / "n", *before, fs);
  cfg.agreement_recover_alone = true;
  Node again(io.context, io.root.ports(), cfg);
  again.context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  again.start();
  // Recovered, the agreed sequence (1) taken back, then the space named again: 2.
  EXPECT_TRUE(eventually([&] {
    const auto record = identity::load_served_spaces(dir.path() / "n", fs);
    return record && record->names("test") && record->sequence == 2 && again.context().diagnostics().held_spaces.empty();
  })) << (again.context().diagnostics().held_spaces.empty() ? std::string("not held") : again.context().diagnostics().held_spaces.front().why);
  again.stop();
}

// Ids are random, and the first member of a set of two decides alone: this chooses which of two built nodes it is, by
// swapping their state directories where the ids fell the other way. Gives the set, A's id and then B's.
std::vector<identity::NodeId> choose_first(Io& io, const std::filesystem::path& dir, const NodeConfig& a_config, const NodeConfig& b_config, bool b_is_first) {
  auto a_id = Node(io.context, io.root.ports(), a_config).context().identity().id();
  auto b_id = Node(io.context, io.root.ports(), b_config).context().identity().id();
  if ((b_id < a_id) != b_is_first) {
    std::filesystem::rename(dir / "a", dir / "swap");
    std::filesystem::rename(dir / "b", dir / "a");
    std::filesystem::rename(dir / "swap", dir / "b");
    std::swap(a_id, b_id);
  }
  return {a_id, b_id};
}

// A cluster of two, A and B, both serving "test" and "other". B names "test" (sequence 1) and then "other" (2), is
// stopped, and its record is put back to the first, as a restore of an older copy leaves it.
struct SpacesRestored {
  Io io;
  test::TempDir dir;
  mutable storage::PosixFileSystem fs;
  NodeConfig b_config;
  std::unique_ptr<Node> a;
  std::optional<identity::ServedSpaces> naming_test;
  bool put_back = false;

  explicit SpacesRestored(bool b_is_first) {
    const auto key = cluster_key(dir.path());
    auto a_config = config(dir.path() / "a", key);
    b_config = config(dir.path() / "b", key);
    a_config.agreement_genesis = choose_first(io, dir.path(), a_config, b_config, b_is_first);
    b_config.agreement_genesis = a_config.agreement_genesis;
    a = std::make_unique<Node>(io.context, io.root.ports(), a_config);
    a->start();
    member(*a);
    serve(*a, "test");
    serve(*a, "other");
    b_config.bootstrap = {{"127.0.0.1", a->port()}};
    {
      Node b(io.context, io.root.ports(), b_config);
      b.start();
      member(b);
      serve(b, "test");
      const bool first = eventually(
          [&] {
            naming_test = record();
            return naming_test && naming_test->names("test") && b.context().diagnostics().held_spaces.empty();
          },
          30s);
      EXPECT_TRUE(first) << held(b);
      if (first) {
        serve(b, "other");
        put_back = eventually(
            [&] {
              const auto now = record();
              return now && now->names("other") && now->sequence > naming_test->sequence && b.context().diagnostics().held_spaces.empty();
            },
            30s);
        EXPECT_TRUE(put_back) << held(b);
      }
      b.stop();
    }
    if (put_back) identity::store_served_spaces(dir.path() / "b", *naming_test, fs);
  }
  ~SpacesRestored() { a->stop(); }

  std::optional<identity::ServedSpaces> record() const { return identity::load_served_spaces(dir.path() / "b", fs); }

  // What a member of both spaces says of itself: without the capability its peer refuses it the names it recovers.
  static void member(Node& node) {
    for (const auto* space : {"test", "other"}) node.context().nodes().advertise(space, {});
  }
  static void serve(Node& node, const std::string& space) { node.context().agreement().serve(space, space, std::make_shared<MemoryStore>()); }
  static std::string held(const Node& node) {
    std::string out;
    for (const auto& space : node.context().diagnostics().held_spaces) out += space.space + ": " + space.why + "; ";
    return out;
  }
};

// A restore that finds a space the restored record names (0.16.0, part 1): the gate recovers that space from its peer
// before it votes, and recover() reads nothing for recovery_wait, so the gate's deadline must run past that wait. A is
// the set's first member, so A's answer is enough for B to recover both spaces.
TEST(Node, ARestoreRecoversASpaceItsRecordNamesFromItsPeer) {
  SpacesRestored restored(false);
  ASSERT_TRUE(restored.put_back);
  Node b(restored.io.context, restored.io.root.ports(), restored.b_config);
  b.start();
  SpacesRestored::member(b);
  SpacesRestored::serve(b, "test");
  SpacesRestored::serve(b, "other");
  // Recovered, the agreed sequence taken back, then "other" named again above it.
  EXPECT_TRUE(eventually(
      [&] {
        const auto record = restored.record();
        return record && record->names("test") && record->names("other") && record->sequence > restored.naming_test->sequence + 1 &&
               b.context().diagnostics().held_spaces.empty();
      },
      60s))
      << "b holds " << SpacesRestored::held(b) << "\na holds " << SpacesRestored::held(*restored.a);
  b.stop();
}

// The first of two decides alone (0.16.0), so a restored first member may have decided what its peer never held: both
// spaces stay held back, each saying why, and its record takes nothing back.
TEST(Node, ARestoreOfTheFirstOfTwoHoldsItsSpacesBackAndSaysWhy) {
  SpacesRestored restored(true);
  ASSERT_TRUE(restored.put_back);
  Node b(restored.io.context, restored.io.root.ports(), restored.b_config);
  b.start();
  SpacesRestored::member(b);
  SpacesRestored::serve(b, "test");
  SpacesRestored::serve(b, "other");
  EXPECT_TRUE(eventually(
      [&] {
        const auto spaces = b.context().diagnostics().held_spaces;
        return spaces.size() == 2 && std::all_of(spaces.begin(), spaces.end(), [](const auto& space) {
                 return space.why.find("may have decided alone what no other replica holds") != std::string::npos;
               });
      },
      60s))
      << "b holds " << SpacesRestored::held(b);
  const auto record = restored.record();
  ASSERT_TRUE(record);
  EXPECT_EQ(record->sequence, restored.naming_test->sequence);
  EXPECT_FALSE(record->names("other"));
  b.stop();
}

// The roster as agreed, read through a keeper of the test's own over `node`'s agreement; nothing read past the bound.
placement::RosterOutcome roster_of(Node& node, Io& io) {
  const contract::SteadyTimeSource steady;
  agree::Registers registers(node.context().agreement(), placement::roster_space, &steady, agree::TxnClock{}, placement::roster_slot);
  placement::RosterKeeper keeper(node.context().agreement(), registers, placement::roster_space, node.context().identity().id(), placement::Proposal{},
                                 [] { return std::vector<placement::RosterKeeper::Candidate>{}; });
  auto told = std::make_shared<std::promise<placement::RosterOutcome>>();
  keeper.read(10s, io.context.get_executor(), [told](placement::RosterOutcome out) { told->set_value(std::move(out)); });
  auto future = told->get_future();
  if (future.wait_for(30s) != std::future_status::ready) return {};
  return future.get();
}

// The roster driver on a node (0.16.0, the placement paper, sections 1 and 9): with A the genesis and B started later,
// the roster is founded and B joins it, both nodes' drivers ending done; both read the one roster with both members,
// and once done it is left as it is.
TEST(Node, TheRosterIsFoundedAndJoinedByTheNodesThemselves) {
  Pair pair({}, {}, true);
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  const auto both = [&](const placement::RosterOutcome& out) { return out.done && out.roster && out.roster->find(a) && out.roster->find(b); };
  ASSERT_TRUE(eventually([&] { return pair.a->context().diagnostics().roster_step == "done" && pair.b->context().diagnostics().roster_step == "done"; }, 30s))
      << pair.a->context().diagnostics().roster_step << " " << pair.a->context().diagnostics().roster_why << "; " << pair.b->context().diagnostics().roster_step
      << " " << pair.b->context().diagnostics().roster_why;
  EXPECT_TRUE(pair.a->context().diagnostics().roster_why.empty());
  const auto on_a = roster_of(*pair.a, pair.io);
  ASSERT_TRUE(both(on_a)) << on_a.why;
  const auto on_b = roster_of(*pair.b, pair.io);
  ASSERT_TRUE(both(on_b)) << on_b.why;
  EXPECT_EQ(on_a.roster, on_b.roster);
  EXPECT_EQ(roster_of(*pair.a, pair.io).roster, on_a.roster);
}

// A node restarted on its state finds each step already done: the roster stands at the version it had, itself a member.
TEST(Node, ARestartedNodeKeepsTheRosterAsItWas) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  const auto self = cfg.agreement_genesis.front();
  std::optional<placement::Roster> first;
  {
    Node node(io.context, io.root.ports(), cfg);
    EXPECT_EQ(node.context().diagnostics().roster_step, "idle");
    node.start();
    ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
    const auto read = roster_of(node, io);
    ASSERT_TRUE(read.done && read.roster) << read.why;
    ASSERT_TRUE(read.roster->find(self));
    EXPECT_GE(read.roster->version, 1u);
    first = read.roster;
    node.stop();
  }
  Node again(io.context, io.root.ports(), cfg);
  again.start();
  ASSERT_TRUE(eventually([&] { return again.context().diagnostics().roster_step == "done"; }, 30s)) << again.context().diagnostics().roster_why;
  const auto read = roster_of(again, io);
  ASSERT_TRUE(read.done) << read.why;
  EXPECT_EQ(read.roster, first);
  again.stop();
}

// An unfounded node's wait names what it waits on (0.16.0, Louhi): the roster driver's reason says the space is not
// founded yet, and does not end in an empty reason after its last colon.
TEST(Node, AnUnfoundedNodeSaysWhyItsRosterWaits) {
  Io io;
  test::TempDir dir;
  Node node(io.context, io.root.ports(), config(dir.path() / "n", cluster_key(dir.path())));
  node.start();
  ASSERT_TRUE(eventually([&] { return !node.context().diagnostics().roster_why.empty(); }, 30s)) << node.context().diagnostics().roster_step;
  const auto why = node.context().diagnostics().roster_why;
  EXPECT_NE(node.context().diagnostics().roster_step, "done");
  EXPECT_NE(why.find("not yet founded"), std::string::npos) << why;
  EXPECT_FALSE(why.ends_with(": ")) << why;
  node.stop();
}

// The roster mark (0.16.0, the lone-genesis mend): a node built and never started, as an id made before the first
// start is (init-custody, a 0.15.0 node upgraded), answered nothing and leaves no mark; its first start votes at once
// and founds, and the mark is on disk once it has kept anything.
TEST(Node, ANodeNeverStartedLeavesNoRosterMarkAndItsFirstStartVotesAtOnce) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  EXPECT_FALSE(std::filesystem::exists(dir.path() / "n" / "roster-kept")) << "a node that answered nothing is marked";
  Node node(io.context, io.root.ports(), cfg);
  node.start();
  ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
  EXPECT_TRUE(std::filesystem::exists(dir.path() / "n" / "roster-kept"));
  EXPECT_TRUE(node.context().diagnostics().recovered_alone.empty());
  node.stop();
}

// A kept id whose roster directory was lost (0.16.0): the store under it answered before, so it must not vote from
// nothing. It is held back, saying why, and its record carries the recovering mark beside its roster proposal (the
// (p1) ruling, M2: the proposal stays so its peers serve it the space; the mark keeps it from being counted for the
// founding); alone in its genesis set it hears nobody, and without the operator's statement it waits.
TEST(Node, AKeptIdThatLostItsRosterDirectoryIsHeldBackAndNotCounted) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
    node.stop();
  }
  std::filesystem::remove_all(dir.path() / "n" / "agreement" / "roster");
  Node again(io.context, io.root.ports(), cfg);
  again.start();
  const auto held = [&] {
    for (const auto& space : again.context().diagnostics().held_spaces)
      if (space.space == placement::roster_space) return space.why;
    return std::string{};
  };
  ASSERT_TRUE(eventually([&] { return held().find("RecoverOptions::alone") != std::string::npos; }, 30s)) << held();
  EXPECT_TRUE(again.context().nodes().self().adverts.contains(placement::roster_recovering_advert)) << "a node recovering is counted for the founding";
  EXPECT_TRUE(again.context().nodes().self().adverts.contains(placement::roster_space)) << "a node recovering is refused the space by its peers";
  EXPECT_NE(again.context().diagnostics().roster_step, "done");
  EXPECT_TRUE(again.context().diagnostics().recovered_alone.empty());
  again.stop();
}

// The same, with the operator's statement (cluster.agree.recover_alone): the cluster of one is founded again by that
// act. It recovers, votes, advertises its proposal and founds the roster; Status shows the statement.
TEST(Node, AKeptIdThatLostItsRosterDirectoryRecoversAloneOnTheOperatorsStatement) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
    node.stop();
  }
  std::filesystem::remove_all(dir.path() / "n" / "agreement" / "roster");
  cfg.agreement_recover_alone = true;
  Node again(io.context, io.root.ports(), cfg);
  again.start();
  ASSERT_TRUE(eventually([&] { return again.context().diagnostics().roster_step == "done"; }, 30s)) << again.context().diagnostics().roster_why;
  EXPECT_TRUE(again.context().nodes().self().adverts.contains(placement::roster_space));
  EXPECT_FALSE(again.context().nodes().self().adverts.contains(placement::roster_recovering_advert));
  EXPECT_NE(again.context().diagnostics().recovered_alone.find("no other node can have counted its promises"), std::string::npos)
      << again.context().diagnostics().recovered_alone;
  for (const auto& space : again.context().diagnostics().held_spaces) EXPECT_NE(space.space, placement::roster_space) << space.why;
  again.stop();
}

// A crash after the mark and before the first vote: the mark is there and the store empty, so it recovers, and a lone
// node holds until its operator states it is alone.
TEST(Node, ACrashAfterTheRosterMarkAndBeforeTheFirstVoteRecovers) {
  Io io;
  test::TempDir dir;
  storage::PosixFileSystem fs;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  identity::mark_roster_kept(dir.path() / "n", fs);
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    const auto held = [&] {
      for (const auto& space : node.context().diagnostics().held_spaces)
        if (space.space == placement::roster_space) return true;
      return false;
    };
    ASSERT_TRUE(eventually(held, 30s));
    EXPECT_NE(node.context().diagnostics().roster_step, "done");
    node.stop();
  }
  cfg.agreement_recover_alone = true;
  Node again(io.context, io.root.ports(), cfg);
  again.start();
  ASSERT_TRUE(eventually([&] { return again.context().diagnostics().roster_step == "done"; }, 30s)) << again.context().diagnostics().roster_why;
  again.stop();
}

// A 0.15.0 cluster upgraded together (0.16.0, the lone-genesis mend): each node's id is there and its roster
// directory and mark are not, so neither may be held for recovery: both vote at once and found the roster together.
TEST(Node, AClusterUpgradedTogetherFromBeforeTheRosterMarkFoundsItsRoster) {
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  auto a_config = config(dir.path() / "a", key);
  auto b_config = config(dir.path() / "b", key);
  a_config.agreement_genesis = {Node(io.context, io.root.ports(), a_config).context().identity().id(),
                                Node(io.context, io.root.ports(), b_config).context().identity().id()};
  b_config.agreement_genesis = a_config.agreement_genesis;
  Node a(io.context, io.root.ports(), a_config);
  a.start();
  b_config.bootstrap = {{"127.0.0.1", a.port()}};
  Node b(io.context, io.root.ports(), b_config);
  b.start();
  ASSERT_TRUE(eventually([&] { return a.context().diagnostics().roster_step == "done" && b.context().diagnostics().roster_step == "done"; }, 30s))
      << a.context().diagnostics().roster_why << "; " << b.context().diagnostics().roster_why;
  const auto read = roster_of(a, io);
  ASSERT_TRUE(read.done && read.roster) << read.why;
  EXPECT_TRUE(read.roster->find(a_config.agreement_genesis[0]));
  EXPECT_TRUE(read.roster->find(a_config.agreement_genesis[1]));
  EXPECT_TRUE(std::filesystem::exists(dir.path() / "a" / "roster-kept"));
  EXPECT_TRUE(std::filesystem::exists(dir.path() / "b" / "roster-kept"));
  b.stop();
  a.stop();
}

// A cluster of two, A and B, that founded its roster together; B then stopped, and its roster directory was lost.
struct RosterLost {
  Io io;
  test::TempDir dir;
  NodeConfig b_config;
  std::unique_ptr<Node> a;
  std::optional<placement::Roster> first;

  // Ids are random, so which of the two is the set's first member is chosen here: B, or A.
  explicit RosterLost(bool b_is_first) {
    const auto key = cluster_key(dir.path());
    auto a_config = config(dir.path() / "a", key);
    b_config = config(dir.path() / "b", key);
    a_config.agreement_genesis = choose_first(io, dir.path(), a_config, b_config, b_is_first);
    b_config.agreement_genesis = a_config.agreement_genesis;
    a = std::make_unique<Node>(io.context, io.root.ports(), a_config);
    a->start();
    b_config.bootstrap = {{"127.0.0.1", a->port()}};
    {
      Node b(io.context, io.root.ports(), b_config);
      b.start();
      EXPECT_TRUE(eventually([&] { return a->context().diagnostics().roster_step == "done" && b.context().diagnostics().roster_step == "done"; }, 30s))
          << a->context().diagnostics().roster_why << "; " << b.context().diagnostics().roster_why;
      first = roster_of(*a, io).roster;
      EXPECT_TRUE(first);
      b.stop();
    }
    std::filesystem::remove_all(dir.path() / "b" / "agreement" / "roster");
  }
  ~RosterLost() { a->stop(); }

  // Why the roster's space is held back at `node`; none where it is not.
  static std::optional<std::string> held(const Node& node) {
    for (const auto& space : node.context().diagnostics().held_spaces)
      if (space.space == placement::roster_space) return space.why;
    return std::nullopt;
  }
  static bool votes(const Node& node) {
    const auto& adverts = node.context().nodes().self().adverts;
    return adverts.contains(placement::roster_space) && !adverts.contains(placement::roster_recovering_advert) && !held(node);
  }
};

// A kept id that lost its roster directory in a cluster of two (0.16.0), the other being the set's first member: held
// back while it recovers from its peer, with no statement needed, then votes again; the roster is as it was.
TEST(Node, AKeptIdThatLostItsRosterDirectoryRecoversFromItsPeer) {
  RosterLost lost(false);
  Node b(lost.io.context, lost.io.root.ports(), lost.b_config);
  b.start();
  ASSERT_TRUE(eventually([&] { return RosterLost::votes(b); }, 30s)) << RosterLost::held(b).value_or("not held");
  EXPECT_TRUE(b.context().diagnostics().recovered_alone.empty());
  const auto read = roster_of(b, lost.io);
  ASSERT_TRUE(read.done) << read.why;
  EXPECT_EQ(read.roster, lost.first);
  b.stop();
}

// The first of two decides alone (0.16.0), so what it lost its peer may never have held: it does not recover from the
// peer, and stays held back, saying why.
TEST(Node, TheFirstOfTwoThatLostItsRosterDirectoryIsHeldBackAndSaysWhy) {
  RosterLost lost(true);
  Node b(lost.io.context, lost.io.root.ports(), lost.b_config);
  b.start();
  const auto said = [&] { return RosterLost::held(b).value_or("").find("may have decided alone what no other replica holds") != std::string::npos; };
  ASSERT_TRUE(eventually(said, 30s)) << RosterLost::held(b).value_or("not held");
  EXPECT_FALSE(RosterLost::votes(b));
  EXPECT_TRUE(b.context().diagnostics().recovered_alone.empty());
  b.stop();
}

// Agreement across the cluster (0.9.0): founded on A alone, the genesis, and grown to A and
// B by a transfer; a change on both nodes' acceptors commits on both, and the other node's
// strict read sees it; a node that does not advertise the space's capability is refused by
// the others, so it cannot decide.
TEST(Node, AgreementCommitsAcrossTheClusterAndRefusesANodeWithoutTheCapability) {
  Pair pair({}, {}, true);
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  pair.a->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  auto kept = std::make_shared<MemoryStore>();
  pair.b->context().agreement().serve("test", "test", kept);
  pair.a->context().nodes().advertise("test", {});
  pair.b->context().nodes().advertise("test", {});
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));

  const auto put = [](std::string value) {
    return [value](std::span<const std::optional<agree::Bytes>> current) {
      return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes(value.begin(), value.end())), agree::Bytes{'o', 'k'}};
    };
  };
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  // Before the transfer, a set naming B is refused: the slot is A's.
  const auto early = agree_now(*pair.a, {a, b}, 1, put("early"), 2s, pair.io);
  EXPECT_FALSE(early.committed);
  ASSERT_EQ(agree_now(*pair.a, {a}, 0, put("founded"), 10s, pair.io).committed, true);
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;
  EXPECT_EQ(grown.names, std::vector<agree::Name>{agree::Name{'k'}});

  const auto written = agree_now(*pair.a, {a, b}, 1, put("agreed"), 10s, pair.io);
  ASSERT_TRUE(written.committed) << written.why;
  // A, the set's first member, decides for the two, so the evidence names A; B is sent the change all the same, and keeps it.
  EXPECT_EQ(std::ranges::count(written.accepted, a), 1);
  EXPECT_LE(written.accepted.size(), 2u);
  EXPECT_TRUE(eventually([&] { return kept->value_size(k_slot, "k") == std::optional<size_t>(6); }));
  EXPECT_EQ(written.result, (agree::Bytes{'o', 'k'}));

  const auto read = told_within([&](auto done) {
    pair.b->context().agreement().read("test", k_slot, {agree::Name{'k'}}, {a, b}, 1, {}, 10s, pair.io.context.get_executor(), std::move(done));
  });
  ASSERT_TRUE(read.committed) << read.why;
  ASSERT_TRUE(read.values[0]);
  EXPECT_EQ(std::string(read.values[0]->begin(), read.values[0]->end()), "agreed");
  EXPECT_EQ(read.changed_at[0], written.changed_at[0]);

  // B no longer advertises the capability: A refuses it, and B, half of the two without the first, does not decide.
  pair.b->context().nodes().withdraw("test");
  ASSERT_TRUE(eventually([&] { return !advertising(*pair.a, b); }));
  const auto refused = agree_now(*pair.b, {a, b}, 1, put("stranger"), 500ms, pair.io);
  EXPECT_FALSE(refused.committed);
  EXPECT_FALSE(refused.why.empty());
}

// (g5): a strict read and a catch-up a consumer names as loader work travel in the loader class, the request and its
// answer, so they wait behind control on both nodes. Unnamed, they are control, as every change is.
TEST(Node, AnAgreementReadAndACatchUpTravelInTheClassTheirCallerNames) {
  Pair pair({}, {}, true);
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  for (auto* node : {pair.a.get(), pair.b.get()}) {
    node->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
    node->context().nodes().advertise("test", {});
  }
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto put = [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes{'v'}), {}};
  };
  ASSERT_TRUE(agree_now(*pair.a, {a}, 0, put, 10s, pair.io).committed);
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;

  constexpr auto loader = static_cast<size_t>(sched::FrameType::loader);
  const auto read = [&](sched::WorkClass as) {
    return told_within([&](auto done) {
      pair.b->context().agreement().read("test", k_slot, {agree::Name{'k'}}, {a, b}, 1, {}, 10s, pair.io.context.get_executor(), std::move(done), as);
    });
  };
  ASSERT_TRUE(read(sched::WorkClass::control).committed);
  EXPECT_EQ(pair.b->traffic().out_bytes[loader], 0u);
  EXPECT_EQ(pair.a->traffic().out_bytes[loader], 0u);

  const auto named = read(sched::WorkClass::loader);
  ASSERT_TRUE(named.committed) << named.why;
  EXPECT_TRUE(eventually([&] { return pair.b->traffic().out_bytes[loader] > 0; })) << "the read's request went in another class";
  EXPECT_TRUE(eventually([&] { return pair.a->traffic().out_bytes[loader] > 0; })) << "the read was answered in another class";

  const auto asked = pair.b->traffic().out_bytes[loader];
  const auto answered = pair.a->traffic().out_bytes[loader];
  const auto caught = told_within([&](auto done) {
    pair.b->context().agreement().catch_up("test", k_slot, {agree::Name{'k'}}, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done),
                                           sched::WorkClass::loader);
  });
  ASSERT_TRUE(caught.committed) << caught.why;
  EXPECT_TRUE(eventually([&] { return pair.b->traffic().out_bytes[loader] > asked; })) << "the catch-up's request went in another class";
  EXPECT_TRUE(eventually([&] { return pair.a->traffic().out_bytes[loader] > answered; })) << "the catch-up was answered in another class";
}

// A peer that refuses an accept as larger than it will ever queue (413 too_large) refuses it for
// good: the change ends with the peer's reason once its answers are in, not by its deadline after
// retrying (the capacity ruling, 2026-12-13). Between nodes that pass the startup check no queue
// is below the largest message, so the peer's refusal is handed over by the call fault, as
// a peer set up otherwise would send it.
TEST(Node, AnAcceptAPeerRefusesAsTooLargeEndsTheChangeWithItsReason) {
  auto refusing = std::make_shared<std::optional<identity::NodeId>>();
  auto mutex = std::make_shared<std::mutex>();
  const std::string reason = "request of 9 bytes is larger than the whole queue (control_pending_bytes 8)";
  Pair pair(
      [refusing, mutex, reason](NodeConfig& c) {
        c.call_fault = [refusing, mutex, reason](const std::optional<identity::NodeId>& peer, const net::Endpoint&, net::MessageType type) {
          std::lock_guard lock(*mutex);
          if (type == net::message::agree_accept && peer && *refusing && *peer == **refusing)
            return net::CallFault::answer(net::error_reply(413, "too_large", reason));
          return net::CallFault{};
        };
      },
      {}, true);
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  for (auto* node : {pair.a.get(), pair.b.get()}) {
    node->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
    node->context().nodes().advertise("test", {});
  }
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));
  const auto put = [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes{'v'}), {}};
  };
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;
  // Until now B's accepts reach A: the change commits.
  ASSERT_TRUE(agree_now(*pair.b, {a, b}, 1, put, 10s, pair.io).committed);

  {
    std::lock_guard lock(*mutex);
    *refusing = a;
  }
  // Of two replicas, A, the first, refusing for good leaves nothing that decides. The reason is the peer's, which a
  // deadline's end would not carry. (B's own accept may be carried on by a later proposer, so
  // the outcome may say unknown.)
  const auto refused = agree_now(*pair.b, {a, b}, 1, put, 20s, pair.io);
  EXPECT_FALSE(refused.committed);
  EXPECT_NE(refused.why.find("refused for good"), std::string::npos) << refused.why;
  EXPECT_NE(refused.why.find(reason), std::string::npos) << refused.why;
}

// Mimir's measured failure (2026-12-10): with memory_bytes 384 MiB and a 96 MiB foreground
// reserve an 8 MiB SET committed and a 64 MiB one was "not committed within the deadline". An
// accept carries its values whole, on the control lane, and the control queue held 16 MiB, so the
// peer refused it "try later" until the deadline. Every queue now holds the largest message a
// session accepts (the capacity ruling, 2026-12-13): A proposes, and B, set as Mimir was,
// receives the 64 MiB accept and keeps it.
TEST(Node, ASixtyFourMebibyteValueCommitsOnMimirsBudget) {
  Pair pair(
      [](NodeConfig& c) {
        c.memory_bytes = 384ull << 20;
        c.foreground_reserve_bytes = 96ull << 20;
      },
      {}, true);
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  auto kept = std::make_shared<MemoryStore>();
  pair.a->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  pair.b->context().agreement().serve("test", "test", kept);
  for (auto* node : {pair.a.get(), pair.b.get()}) node->context().nodes().advertise("test", {});
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));
  // A decides for the two without B, and brings B later what it was not ready to take (WhatTheSecondOfTwoMissedIsBroughtToIt),
  // so B need not vote before the first write.
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;
  const auto put_of = [](size_t bytes) {
    return [bytes](std::span<const std::optional<agree::Bytes>> current) {
      return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes(bytes, 'v')), {}};
    };
  };
  // What each end says when a value has not arrived: which of them refuses, and why.
  const auto standing = [&](const agree::Outcome& written) {
    std::ostringstream out;
    const auto name = [&](const std::vector<identity::NodeId>& nodes) {
      std::string named;
      for (const auto& node : nodes) named += node == a ? " A" : node == b ? " B" : " another";
      return named.empty() ? std::string(" none") : named;
    };
    const auto ended = [&](const char* what, const agree::Outcome& outcome) {
      out << "\n"
          << what << ": committed=" << outcome.committed << " attempts=" << outcome.attempts << " fast=" << outcome.fast << " accepted"
          << name(outcome.accepted) << ", refused" << name(outcome.refused) << ", silent" << name(outcome.silent) << ", why: " << outcome.why;
    };
    ended("the write", written);
    out << "\nowed slots: A " << pair.a->context().agreement().owed_slots("test") << ", B " << pair.b->context().agreement().owed_slots("test");
    kept->records([&](std::vector<std::pair<agree::Slot, agree::SlotState>> records) {
      out << "\nB's records: " << records.size();
      for (const auto& [slot, record] : records)
        out << "\n  slot " << slot << " served " << (record.served ? std::to_string(record.served->version) : "none") << " of "
            << (record.served ? record.served->nodes.size() : 0) << ", a move under way: " << record.pending_from.has_value();
    });
    // What B refuses before it looks at its store: a sender it does not see advertise the space, and one whose slot table is not its own.
    out << "\nB sees A advertise the space: " << advertising(*pair.b, a) << ", A sees B: " << advertising(*pair.a, b)
        << ", one slot table: " << (pair.a->context().agreement().fingerprint() == pair.b->context().agreement().fingerprint());
    ended("a byte from A", agree_now(*pair.a, {a, b}, 1, put_of(1), 5s, pair.io));
    out << "\nit reached B: " << eventually([&] { return kept->value_size(k_slot, "k") == std::optional<size_t>(1); }, 5s);
    ended("a byte from B", agree_now(*pair.b, {a, b}, 1, put_of(2), 5s, pair.io));
    // Last, as neither is a set of the slot's. Neither can end without B's answer, where A alone decides for the two: B's reason for refusing itself, and
    // whether it answers A at all, which it refuses as no member of the set.
    ended("a byte from B to B alone", agree_now(*pair.b, {b}, 1, put_of(3), 5s, pair.io));
    ended("a byte from A to B alone", agree_now(*pair.a, {b}, 1, put_of(3), 5s, pair.io));
    for (auto* node : {pair.a.get(), pair.b.get()}) {
      const auto said = node->diagnostics();
      out << "\n" << (node == pair.a.get() ? "A" : "B") << ": held spaces " << said.held_spaces.size();
      for (const auto& held : said.held_spaces) out << " (" << held.space << ": " << held.why << ")";
      out << ", reaches " << node->context().nodes().partition().reachable;
    }
    return out.str();
  };
  // The size that committed for Mimir, then the size that did not.
  for (const size_t bytes : {size_t{8} << 20, size_t{64} << 20}) {
    const auto written = agree_now(*pair.a, {a, b}, 1, put_of(bytes), 20s, pair.io);
    ASSERT_TRUE(written.committed) << bytes << " bytes: " << written.why;
    EXPECT_EQ(std::ranges::count(written.accepted, a), 1) << bytes << " bytes" << standing(written);
    // A decides for the two; what is tested is that B takes the accept, whose answer is not waited for.
    const bool arrived = eventually([&] { return kept->value_size(k_slot, "k") == std::optional<size_t>(bytes); }, 20s);
    EXPECT_TRUE(arrived) << bytes << " bytes never reached B" << (arrived ? std::string() : standing(written));
  }
}

// What the first of two decided while the second refused it is brought to the second in the background, over real
// sessions, which carry each message only in the classes its type is registered for.
TEST(Node, WhatTheSecondOfTwoMissedIsBroughtToIt) {
  // Every accept A sends goes to B, its one peer.
  auto refusing = std::make_shared<std::atomic<bool>>(false);
  Pair pair({}, {}, true, {}, [refusing](NodeConfig& c) {
    c.call_fault = [refusing](const std::optional<identity::NodeId>&, const net::Endpoint&, net::MessageType type) {
      if (type == net::message::agree_accept && *refusing) return net::CallFault::refuse("the test's own refusal");
      return net::CallFault{};
    };
  });
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  auto kept = std::make_shared<MemoryStore>();
  pair.a->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  pair.b->context().agreement().serve("test", "test", kept);
  for (auto* node : {pair.a.get(), pair.b.get()}) node->context().nodes().advertise("test", {});
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));
  ASSERT_TRUE(eventually([&] { return pair.a->diagnostics().held_spaces.empty() && pair.b->diagnostics().held_spaces.empty(); }));
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;
  const auto put = [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes(3, 'v')), {}};
  };

  *refusing = true;
  const auto written = agree_now(*pair.a, {a, b}, 1, put, 10s, pair.io);
  ASSERT_TRUE(written.committed) << written.why;
  ASSERT_TRUE(eventually([&] { return pair.a->context().agreement().owed_slots("test") == 1; }));
  EXPECT_EQ(kept->value_size(k_slot, "k"), std::nullopt);

  *refusing = false;
  EXPECT_TRUE(eventually([&] { return kept->value_size(k_slot, "k") == std::optional<size_t>(3); }, 30s)) << "the write never reached the second";
  EXPECT_TRUE(eventually([&] { return pair.a->context().agreement().owed_slots("test") == 0; }, 30s)) << "the slot is still owed";
}

// An accept over real sessions lives to its change's deadline: neither its round nor the lane's own no-progress bound, the
// shorter here, gives it up, and nothing sends the value again while it may still arrive. Lost all the same, the value is
// brought in the background.
TEST(Node, AnAcceptOutlivesItsRoundAndIsBroughtOnceItIsLost) {
  const auto stalling = std::make_shared<std::atomic<bool>>(false);
  const auto placed = std::make_shared<std::atomic<int>>(0);
  Pair pair({}, {}, true, {}, [stalling, placed](NodeConfig& c) {
    c.control_no_progress = 200ms;
    c.call_fault = [stalling, placed](const std::optional<identity::NodeId>&, const net::Endpoint&, net::MessageType type) {
      if (type != net::message::agree_accept) return net::CallFault{};
      placed->fetch_add(1);
      return *stalling ? net::CallFault::stall() : net::CallFault{};
    };
  });
  pair.b->start();
  const auto a = pair.a->context().identity().id();
  const auto b = pair.b->context().identity().id();
  ASSERT_TRUE(eventually([&] { return knows(*pair.a, b) && knows(*pair.b, a); }));
  auto kept = std::make_shared<MemoryStore>();
  pair.a->context().agreement().serve("test", "test", std::make_shared<MemoryStore>());
  pair.b->context().agreement().serve("test", "test", kept);
  for (auto* node : {pair.a.get(), pair.b.get()}) node->context().nodes().advertise("test", {});
  const auto advertising = [](Node& node, const identity::NodeId& id) {
    for (const auto& record : node.context().nodes().active())
      if (record.id == id) return record.adverts.contains("test");
    return false;
  };
  ASSERT_TRUE(eventually([&] { return advertising(*pair.a, b) && advertising(*pair.b, a); }));
  ASSERT_TRUE(eventually([&] { return pair.a->diagnostics().held_spaces.empty() && pair.b->diagnostics().held_spaces.empty(); }));
  // The fault counts every accept A sends, whatever its space, so the roster's own are over first: what follows reaches B behind them.
  ASSERT_TRUE(eventually([&] {
    return pair.a->diagnostics().roster_step == "done" && pair.b->diagnostics().roster_step == "done" &&
           pair.a->context().agreement().owed_slots(placement::roster_space) == 0;
  }));
  const auto founded = told_within([&](auto done) { pair.a->context().agreement().found("test", 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto grown = told_within(
      [&](auto done) { pair.a->context().agreement().transfer("test", k_slot, {a}, 0, {a, b}, 1, 10s, pair.io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(grown.committed) << grown.why;
  // Nothing owed says it only once B has taken the move: before that nothing may have been reckoned yet.
  ASSERT_TRUE(eventually([&] {
    auto told = std::make_shared<std::promise<std::optional<agree::SlotState>>>();
    auto future = told->get_future();
    pair.b->context().agreement().recorded("test", k_slot, pair.io.context.get_executor(),
                                           [told](std::optional<agree::SlotState> state) { told->set_value(std::move(state)); });
    if (future.wait_for(10s) != std::future_status::ready) return false;
    const auto state = future.get();
    return state && state->served && state->served->version == 1;
  }));
  ASSERT_TRUE(eventually([&] { return pair.a->context().agreement().owed_slots("test") == 0; }));
  const auto put = [](std::span<const std::optional<agree::Bytes>> current) {
    return agree::Changed{std::vector<std::optional<agree::Bytes>>(current.size(), agree::Bytes(3, 'v')), {}};
  };

  *stalling = true;
  placed->store(0);
  const auto written = agree_now(*pair.a, {a, b}, 1, put, 60s, pair.io);
  ASSERT_TRUE(written.committed) << written.why;
  // Owed is what the change went on without, a round after it was sent.
  ASSERT_TRUE(eventually([&] { return pair.a->context().agreement().owed_slots("test") == 1; }));
  EXPECT_EQ(pair.a->stalled_calls(), 1u) << "the accept was given up with its round";
  EXPECT_EQ(placed->load(), 1) << "the value was sent again";
  EXPECT_EQ(kept->value_size(k_slot, "k"), std::nullopt);

  *stalling = false;
  // A stall released is a call that failed.
  EXPECT_EQ(pair.a->release_stalled_calls(), 1u);
  EXPECT_TRUE(eventually([&] { return kept->value_size(k_slot, "k") == std::optional<size_t>(3); }, 30s))
      << "the write never reached the second, its accept lost";
  EXPECT_TRUE(eventually([&] { return pair.a->context().agreement().owed_slots("test") == 0; }, 30s)) << "the slot is still owed";
}

// A schedule the test runs by hand (NodeConfig::schedule): each task with the delay it was
// booked for, run only when the test says.
using test::HandSchedule;

// The simulation's schedule (step 3 part 4, piece 2a): with one, the node starts no loop threads.
// Its loops' first steps run at start, and each books its next through the schedule, the
// membership pass a heartbeat after it ends; Time::after() books through it too, and fires
// only when the schedule runs it. After a stop, what was booked does nothing.
TEST(Node, WithAScheduleItsLoopsAndTimersRunWhenTheScheduleRunsThem) {
  std::atomic<bool> fired{false};
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  Node a(io.context, io.root.ports(), config(dir.path() / "a", key));
  a.start();
  HandSchedule schedule;
  auto b_config = config(dir.path() / "b", key, {{"127.0.0.1", a.port()}});
  b_config.schedule = schedule.schedule();
  Node b(io.context, io.root.ports(), b_config);
  b.start();
  // The first membership pass ran at start: B learned A from its seed.
  ASSERT_TRUE(eventually([&] { return knows(b, a.context().identity().id()); }));
  ASSERT_TRUE(eventually([&] { return schedule.booked(b_config.heartbeat); }));
  // A timer through the context is the schedule's.
  b.context().time().after(1234ms, [&] { fired = true; });
  ASSERT_TRUE(schedule.booked(1234ms));
  EXPECT_FALSE(fired.load());
  EXPECT_GT(schedule.run(), 0u);
  EXPECT_TRUE(eventually([&] { return fired.load(); }));
  // A pass run again by the schedule exchanges again, and books its next.
  ASSERT_TRUE(eventually([&] { return schedule.booked(b_config.heartbeat); }));
  b.stop();
  // Booked before the stop, run after it: nothing happens and nothing more is booked.
  (void)schedule.run();
  EXPECT_FALSE(schedule.booked(b_config.heartbeat));
  a.stop();
}

// A stop waits for a scheduled step already running (0.10.1: hosted CI's TSan found a roster
// step writing while its node was destroyed, the step having passed its check before the stop).
// A step held running on an io thread keeps stop() from returning until it ends.
TEST(Node, AStopWaitsForAScheduledStepAlreadyRunning) {
  std::promise<void> running;
  std::atomic<bool> ended{false};
  Io io;
  test::TempDir dir;
  const auto key = cluster_key(dir.path());
  HandSchedule schedule;
  auto b_config = config(dir.path() / "b", key);
  b_config.schedule = schedule.schedule();
  Node b(io.context, io.root.ports(), b_config);
  b.start();
  std::promise<void> release;
  auto released = release.get_future().share();
  b.context().time().after(4321ms, [&running, released, &ended] {
    running.set_value();
    released.wait();
    ended = true;
  });
  ASSERT_TRUE(schedule.booked(4321ms));
  (void)schedule.run();
  ASSERT_EQ(running.get_future().wait_for(10s), std::future_status::ready);
  auto stopped = std::async(std::launch::async, [&b] { b.stop(); });
  // While the step runs, the stop waits for it. The bound only gives a wrong stop the time to
  // return; a right one never does while the step is held.
  EXPECT_EQ(stopped.wait_for(200ms), std::future_status::timeout) << "stop returned while a scheduled step was still running";
  release.set_value();
  ASSERT_EQ(stopped.wait_for(10s), std::future_status::ready);
  EXPECT_TRUE(ended.load()) << "stop returned before the step it waited for had ended";
}

// Says once when a line containing `text` is written, for a test to wait on rather than poll.
class LineSignal final : public status::LogSink {
 public:
  explicit LineSignal(std::string text) : _text(std::move(text)), _seen(_said.get_future().share()) {}
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel, std::string_view, std::string_view message) override {
    if (message.find(_text) != std::string_view::npos && !_once.exchange(true)) _said.set_value();
  }
  bool seen_within(std::chrono::milliseconds bound) const { return _seen.wait_for(bound) == std::future_status::ready; }

 private:
  const std::string _text;
  std::atomic<bool> _once{false};
  std::promise<void> _said;
  std::shared_future<void> _seen;
};

// The same with no schedule given, on the node's own time (audit fix 3's open point (a), 2026-12-29): a task after()
// began runs in the steps' gate as one from a schedule does, so the stop waits for it. Hosted CI on 106bacc7 saw a
// roster retry run while its node was being freed. The task holds itself until the stop says it is waiting for it:
// run outside the gate (the break), the stop never waits, never says so, and the task's wait ends at its bound.
TEST(Node, AStopWaitsForATaskOnTheNodesOwnTimeAlreadyRunning) {
  LineSignal waiting("waiting for a step on the node's time already under way");
  std::promise<void> running;
  std::atomic<bool> said{false};
  std::atomic<bool> ended{false};
  Io io;
  test::TempDir dir;
  Node b(io.context, io.root.ports({.log = &waiting}), config(dir.path() / "b", cluster_key(dir.path())));
  b.start();
  b.context().time().after(1ms, [&running, &waiting, &said, &ended] {
    running.set_value();
    said = waiting.seen_within(10s);
    ended = true;
  });
  ASSERT_EQ(running.get_future().wait_for(10s), std::future_status::ready);
  b.stop();
  EXPECT_TRUE(said.load()) << "the stop did not wait for a task after() began that was still running";
  EXPECT_TRUE(ended.load()) << "stop returned before the task it waited for had ended";
}

// What a destroy-race test waits for, whichever comes first: the component's stop saying it waits, or the node gone.
struct StopSeen {
  std::mutex mutex;
  std::condition_variable changed;
  bool waits = false;
  bool gone = false;
  void tell(bool StopSeen::* what) {
    {
      std::lock_guard lock(mutex);
      this->*what = true;
    }
    changed.notify_all();
  }
};

// Holds the io thread that writes the first line containing `hold`, until released; tells `seen` when a line
// containing `waits` is written.
struct HoldingSink final : status::LogSink {
  StopSeen& seen;
  const std::string hold;
  const std::string waits;
  std::promise<void> entered;
  std::shared_future<void> released;
  std::atomic<bool> held{false};
  HoldingSink(StopSeen& told, std::string holding, std::string waiting) : seen(told), hold(std::move(holding)), waits(std::move(waiting)) {}
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel, std::string_view, std::string_view message) override {
    if (message.find(waits) != std::string_view::npos) seen.tell(&StopSeen::waits);
    if (message.find(hold) == std::string_view::npos || held.exchange(true)) return;
    entered.set_value();
    // Bounded, so a fault that never lets go cannot hang the suite.
    (void)released.wait_for(30s);
  }
};

// Destroys `node` on another thread while `sink` holds an io thread inside a step, and says which came first: the stop
// saying it waits (the mend) or the node gone (the fault). Both are events, so neither outcome waits out a bound.
void destroy_while_held(std::unique_ptr<Node> node, StopSeen& seen, HoldingSink& sink, std::promise<void>& release, const std::string& what) {
  std::thread destroyer([&seen, held = node.release()] {
    delete held;
    seen.tell(&StopSeen::gone);
  });
  bool waits = false, gone = false;
  {
    std::unique_lock lock(seen.mutex);
    seen.changed.wait_for(lock, 30s, [&] { return seen.waits || seen.gone; });
    waits = seen.waits;
    gone = seen.gone;
  }
  EXPECT_FALSE(gone) << "the node was destroyed while its " << what << "'s step was still running";
  EXPECT_TRUE(waits) << "the node's stop did not wait for its " << what << "'s step";
  (void)sink;
  release.set_value();
  destroyer.join();
}

// A node's stop ends the roster driver it built, waiting for a step under way, before anything the step uses is freed
// (the IoC lifecycle rule; hosted CI on 106bacc7 aborted on a freed heap after "the roster keeper ended before the call
// did"). The sink holds an io thread inside the driver's first "not done" line, where the step goes on to book its retry
// on the node; the node is destroyed on another thread meanwhile. Both outcomes are events: the node destroyed while the
// step is held is the fault, at once; the driver's stop saying it waits for the step is the mend. Break: Node::stop()
// leaves the driver running.
TEST(Node, ADestroyedNodeWaitsForItsRosterDriversStepUnderWay) {
  // The sink outlives the io threads, so a step it holds is out of it before it is freed: declared after Io, a red run
  // frees it under a held thread, and ASan stops at the test rather than the fault.
  StopSeen seen;
  auto sink = std::make_shared<HoldingSink>(seen, " not done, tried again", "roster: stopping, waiting for the step under way");
  std::promise<void> release;
  sink->released = release.get_future().share();
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
    node.stop();
  }
  // Recovering its lost roster store, the node's driver is not done at its first try.
  std::filesystem::remove_all(dir.path() / "n" / "agreement" / "roster");
  auto again = std::make_unique<Node>(io.context, io.root.ports({.log = sink.get()}), cfg);
  again->start();
  ASSERT_EQ(sink->entered.get_future().wait_for(30s), std::future_status::ready) << "the driver said no step not done";
  destroy_while_held(std::move(again), seen, *sink, release, "roster driver");
}

// The same for the served-spaces gate it built (node-stop-order.md, row 2): a gate step that could not read the sequence
// agreed for the node goes on to book its retry on the node. The sink holds the io thread inside that step's line; the
// node is destroyed on another thread meanwhile. Break: Node::stop() leaves the gate running.
TEST(Node, ADestroyedNodeWaitsForItsServedGatesStepUnderWay) {
  // The sink outlives the io threads, so a step it holds is out of it before it is freed: declared after Io, a red run
  // frees it under a held thread, and ASan stops at the test rather than the fault.
  StopSeen seen;
  auto sink = std::make_shared<HoldingSink>(seen, "the sequence agreed for this node could not be read", "served: stopping, waiting for the step under way");
  std::promise<void> release;
  sink->released = release.get_future().share();
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  {
    Node node(io.context, io.root.ports(), cfg);
    node.start();
    ASSERT_TRUE(eventually([&] { return node.context().diagnostics().roster_step == "done"; }, 30s)) << node.context().diagnostics().roster_why;
    node.stop();
  }
  // With its roster store lost, the node's gate cannot read the sequence agreed for it at its first try.
  std::filesystem::remove_all(dir.path() / "n" / "agreement" / "roster");
  auto again = std::make_unique<Node>(io.context, io.root.ports({.log = sink.get()}), cfg);
  again->start();
  ASSERT_EQ(sink->entered.get_future().wait_for(30s), std::future_status::ready) << "the gate said no read failed";
  destroy_while_held(std::move(again), seen, *sink, release, "served-spaces gate");
}

// The same for the founding (node-stop-order.md, row 8): a node with no genesis set founds alone, and the sink holds the
// io thread inside the founding's step that adopts the record, on its "this node holds" line, after which the step goes
// on to answer the act. The node is destroyed on another thread meanwhile. Break: the founding's stop does not wait for
// its step.
TEST(Node, ADestroyedNodeWaitsForItsFoundingsStepUnderWay) {
  // The sink outlives the io threads, as above.
  StopSeen seen;
  auto sink = std::make_shared<HoldingSink>(seen, "this node holds ", "founding: stopping, waiting for the step under way");
  std::promise<void> release;
  sink->released = release.get_future().share();
  Io io;
  test::TempDir dir;
  auto node = std::make_unique<Node>(io.context, io.root.ports({.log = sink.get()}), config(dir.path() / "n", cluster_key(dir.path())));
  node->start();
  node->context().founding().found({}, 10s, io.context.get_executor(), [](agree::Founded) {});
  ASSERT_EQ(sink->entered.get_future().wait_for(30s), std::future_status::ready) << "the founding adopted no record";
  destroy_while_held(std::move(node), seen, *sink, release, "founding");
}

// Node's stop order, row 1 (TODO/node-stop-order.md, step 4): when stop() returns, nothing of the node's agreement
// reaches the node again. A read of the slot adverts goes through the node's advert port, so before the stop it names
// the node and after it names nobody. Synchronous, on no clock. Break: the agreement not stopped in Node::stop().
TEST(Node, AStoppedNodesAgreementReachesTheNodeNoMore) {
  Io io;
  test::TempDir dir;
  auto cfg = config(dir.path() / "n", cluster_key(dir.path()));
  cfg.agreement_genesis = {Node(io.context, io.root.ports(), cfg).context().identity().id()};
  const auto self = cfg.agreement_genesis.front();
  const auto slot = agree::slot_of(agree::Name{'r'}, cfg.agreement_slots);
  Node node(io.context, io.root.ports(), cfg);
  node.start();
  const auto founded =
      told_within([&](auto done) { node.context().agreement().found(placement::roster_space, 10s, io.context.get_executor(), std::move(done)); });
  ASSERT_TRUE(founded.committed) << founded.why;
  const auto written = told_within([&](auto done) {
    node.context().agreement().change(
        placement::roster_space, slot, {agree::Name{'r'}}, {self}, 0,
        [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{'v', '1'}}, {}}; }, {}, 10s, io.context.get_executor(),
        std::move(done));
  });
  ASSERT_TRUE(written.committed) << written.why;
  auto& agreement = node.context().agreement();
  ASSERT_EQ(agreement.hint(placement::roster_space, slot), std::vector<identity::NodeId>{self}) << "the control: a running node's advert is read";
  node.stop();
  EXPECT_TRUE(agreement.hint(placement::roster_space, slot).empty()) << "the agreement read the node's adverts after its stop returned";
}

}  // namespace
}  // namespace dannan
