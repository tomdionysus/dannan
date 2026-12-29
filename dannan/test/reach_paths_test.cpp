//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Level 0 (wire v1, sections 5 and 6): the payloads, the classification of
// a node's own reachability from where peers saw it, the observation from a
// fixed local port, the TCP simultaneous open, and two nodes that take no
// inbound connection meeting through a broker (punched) or a relay
// (relayed), each pair then calling on both lanes. Over loopback, where
// every mapping is preserved; the compose bed proves the same through real
// NATs.

#include <arpa/inet.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/node.h"
#include "dannan/reach/paths.h"
#include "dannan/test/fixtures/bare_peer.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/ports.h"
#include "dannan/test/fixtures/root_ports.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::reach {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using membership::PathClass;

// The system's entropy, each draw kept with the thread that asked for it.
class RecordingEntropy final : public crypto::Entropy {
 public:
  struct Draw {
    std::thread::id thread;
    net::Bytes bytes;
  };
  explicit RecordingEntropy(crypto::Entropy& inner) : _inner(inner) {}
  void fill(std::span<uint8_t> out) override {
    _inner.fill(out);
    contract::Lock lock(_mutex);
    _draws.push_back({std::this_thread::get_id(), {out.begin(), out.end()}});
  }
  std::vector<Draw> draws() const {
    contract::Lock lock(_mutex);
    return _draws;
  }

 private:
  crypto::Entropy& _inner;
  mutable contract::Mutex _mutex;
  std::vector<Draw> _draws DANNAN_GUARDED_BY(_mutex);
};

struct Io {
  crypto::openssl::StandardSuite crypto;
  RecordingEntropy entropy{crypto.suite().entropy};
  const crypto::Suite suite{entropy,
                            crypto.suite().exchange,
                            crypto.suite().identity,
                            crypto.suite().verifier,
                            crypto.suite().frames,
                            crypto.suite().kdf,
                            crypto.suite().mac,
                            crypto.suite().hash,
                            crypto.suite().certificates,
                            crypto.suite().passwords,
                            crypto.suite().tls,
                            crypto.suite().kdf_v1};
  test::RootPorts root{suite};
  const contract::SteadyTimeSource time;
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

identity::NodeId id(uint8_t n) {
  identity::NodeId out;
  out.bytes[0] = n;
  return out;
}

TEST(LevelZero, ThePayloadsRoundTrip) {
  const net::PathToken token{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  const auto request = decode_punch_request(encode(PunchRequest{id(2), net::Lane::data, {"198.51.100.1", 4000}}));
  EXPECT_EQ(request.target, id(2));
  EXPECT_EQ(request.lane, net::Lane::data);
  EXPECT_EQ(request.from, (net::Endpoint{"198.51.100.1", 4000}));
  const auto go = decode_punch_go(encode(PunchGo{id(3), net::Lane::control, token, {"h", 5}}));
  EXPECT_EQ(go.peer, id(3));
  EXPECT_EQ(go.token, token);
  EXPECT_EQ(go.at, (net::Endpoint{"h", 5}));
  const auto punch = decode_punch_reply(encode(PunchReply{true, "why", {"h", 6}, token}));
  EXPECT_TRUE(punch.accepted);
  EXPECT_EQ(punch.why, "why");
  EXPECT_EQ(punch.at.port, 6);
  EXPECT_EQ(punch.token, token);
  EXPECT_EQ(decode_relay_open(encode(RelayOpen{id(4), net::Lane::data})).target, id(4));
  EXPECT_EQ(decode_relay_open(encode(RelayOpen{id(4), net::Lane::data, 1234ms})).within, 1234ms);
  EXPECT_EQ(decode_relay_offer(encode(RelayOffer{9, id(4), net::Lane::data, token, 987ms})).within, 987ms);
  const auto opened = decode_relay_open_reply(encode(RelayOpenReply{77, "", token}));
  EXPECT_EQ(opened.circuit, 77u);
  EXPECT_EQ(opened.token, token);
  const auto offer = decode_relay_offer(encode(RelayOffer{78, id(5), net::Lane::control, token}));
  EXPECT_EQ(offer.circuit, 78u);
  EXPECT_EQ(offer.from, id(5));
  EXPECT_FALSE(decode_relay_offer_reply(encode(RelayOfferReply{false, "full"})).accepted);
  EXPECT_EQ(decode_relay_data(encode(RelayData{79, 5, {9, 8, 7}})).bytes, (net::Bytes{9, 8, 7}));
  EXPECT_EQ(decode_relay_data(encode(RelayData{79, 5, {9, 8, 7}})).sequence, 5u);
  EXPECT_EQ(decode_relay_close(encode(RelayClose{80, "done", 12})).why, "done");
  EXPECT_EQ(decode_relay_close(encode(RelayClose{80, "done", 12})).chunks, 12u);
  EXPECT_EQ(decode_relay_close(encode(RelayClose{80, "lost"})).chunks, unknown_chunks);
  // A path is for CONTROL or DATA; trailing bytes are refused.
  net::Writer probe_lane;
  probe_lane.fixed(id(2).bytes);
  probe_lane.u8(static_cast<uint8_t>(net::Lane::probe));
  EXPECT_THROW(decode_relay_open(probe_lane.data()), net::DecodeError);
  auto trailing = encode(RelayClose{1, "x"});
  trailing.push_back(0);
  EXPECT_THROW(decode_relay_close(trailing), net::DecodeError);
}

// Two peers that saw one local port at one external port: an endpoint-
// independent mapping, punchable. Two ports: relay only. One peer: the
// port must have been preserved.
TEST(LevelZero, ANodeIsClassifiedByWhatPeersSaw) {
  EXPECT_EQ(classify({4000, {{"203.0.113.1", 51000}, {"203.0.113.1", 51000}}}), PathClass::punchable);
  EXPECT_EQ(classify({4000, {{"203.0.113.1", 51000}, {"203.0.113.1", 51001}}}), PathClass::relay_only);
  EXPECT_EQ(classify({4000, {{"203.0.113.1", 4000}}}), PathClass::punchable);
  EXPECT_EQ(classify({4000, {{"203.0.113.1", 4001}}}), PathClass::relay_only);
  EXPECT_EQ(classify({4000, {}}), PathClass::relay_only);
}

NodeConfig config(const std::filesystem::path& state, const identity::ClusterKey& key, std::vector<net::Endpoint> bootstrap, Inbound inbound) {
  NodeConfig out;
  out.state_path = state;
  out.key = key;
  out.listen_host = "127.0.0.1";
  out.advertise_host = "127.0.0.1";
  out.port = 0;
  out.bootstrap = std::move(bootstrap);
  out.inbound = inbound;
  out.heartbeat = 100ms;
  out.dead_after = 3s;
  out.telemetry_interval = 200ms;
  out.connect_timeout = 2s;
  out.reprobe_while_incapable = 1h;
  out.version = "level-0-test";
  return out;
}

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds bound = 15s) {
  const auto until = std::chrono::steady_clock::now() + bound;
  while (std::chrono::steady_clock::now() < until) {
    if (condition()) return true;
    std::this_thread::sleep_for(20ms);
  }
  return condition();
}

// Seen from a fixed local port, through the probe lane: the address the
// peer's socket saw, and the port it left from.
TEST(LevelZero, ANodeIsObservedFromAFixedLocalPort) {
  Io io;
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << "observe";
  const auto key = test::load_cluster_key(dir.path() / "k");
  Node peer(io.context, io.root.ports(), config(dir.path() / "peer", key, {}, Inbound::yes));
  Node other(io.context, io.root.ports(), config(dir.path() / "other", key, {}, Inbound::yes));
  peer.start();
  other.start();
  membership::NodeRecord self;
  self.id = identity::NodeId::random();
  self.host = "127.0.0.1";
  // What is observed, not how fast: a loaded, instrumented process (the
  // full TSan suite) can take seconds over a loopback handshake.
  const auto port = test::free_port();
  const auto [bound, seen] =
      observe_from(io.context, io.time, net::Credentials(io.crypto.suite(), key), self, port, {"127.0.0.1", peer.port()}, peer.context().identity().id(), 10s);
  EXPECT_EQ(bound, port);
  EXPECT_EQ(seen, (net::Endpoint{"127.0.0.1", port}));
  // From the same port to another peer: several connections leave from one
  // port, which is what tells an endpoint-independent mapping.
  EXPECT_EQ(
      observe_from(io.context, io.time, net::Credentials(io.crypto.suite(), key), self, port, {"127.0.0.1", other.port()}, other.context().identity().id(), 10s)
          .second.port,
      port);
  EXPECT_THROW(observe_from(io.context, io.time, net::Credentials(io.crypto.suite(), key), self, 0, {"127.0.0.1", peer.port()}, id(9), 10s),
               std::runtime_error);
  other.stop();
  peer.stop();
}

// Both ends connect to each other from their punch ports at once: one
// connection, each end holding a connected descriptor.
TEST(LevelZero, ASimultaneousOpenConnectsBothEnds) {
  Io io;
  const auto a = test::free_port();
  const auto b = test::free_port();
  std::promise<std::pair<int, std::string>> at_a, at_b;
  simultaneous_open(io.context, io.time, a, {"127.0.0.1", b}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_a.set_value({fd, why}); });
  simultaneous_open(io.context, io.time, b, {"127.0.0.1", a}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_b.set_value({fd, why}); });
  const auto [fa, why_a] = at_a.get_future().get();
  const auto [fb, why_b] = at_b.get_future().get();
  ASSERT_GE(fa, 0) << why_a;
  ASSERT_GE(fb, 0) << why_b;
  for (const int fd : {fa, fb}) ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);
  const char hello[] = "hi";
  ASSERT_EQ(::send(fa, hello, 2, 0), 2);
  char got[2] = {};
  ASSERT_EQ(::recv(fb, got, 2, MSG_WAITALL), 2);
  EXPECT_EQ(std::string(got, 2), "hi");
  ::close(fa);
  ::close(fb);
}

// The jitter's seed is drawn once, at the call, from the entropy given.
TEST(LevelZero, ASimultaneousOpenDrawsItsJitterFromTheEntropyGiven) {
  Io io;
  test::SeededEntropy seeded(1);
  test::CountingEntropy entropy(seeded);
  std::promise<int> done;
  simultaneous_open(io.context, io.time, test::free_port(), {"127.0.0.1", test::free_port()}, 100ms, entropy,
                    [&](int fd, int, std::string) { done.set_value(fd); });
  EXPECT_EQ(entropy.calls(), 1u);
  EXPECT_LT(done.get_future().get(), 0);
  EXPECT_EQ(entropy.calls(), 1u);
}

// The ends' clocks and schedulers never agree exactly. Where nothing drops a SYN
// (loopback, a LAN) the first to connect is refused at once, and if both then retry
// in step they stay out of step: the open must still meet within the window.
TEST(LevelZero, ASimultaneousOpenMeetsWhenTheEndsBeginOutOfStep) {
  Io io;
  const auto a = test::free_port();
  const auto b = test::free_port();
  std::promise<std::pair<int, std::string>> at_a, at_b;
  simultaneous_open(io.context, io.time, a, {"127.0.0.1", b}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_a.set_value({fd, why}); });
  asio::steady_timer late(io.context, std::chrono::microseconds(2500));
  late.async_wait([&](const boost::system::error_code&) {
    simultaneous_open(io.context, io.time, b, {"127.0.0.1", a}, 3s, io.crypto.suite().entropy,
                      [&](int fd, int, std::string why) { at_b.set_value({fd, why}); });
  });
  const auto [fa, why_a] = at_a.get_future().get();
  const auto [fb, why_b] = at_b.get_future().get();
  EXPECT_GE(fa, 0) << why_a;
  EXPECT_GE(fb, 0) << why_b;
  for (const int fd : {fa, fb})
    if (fd >= 0) ::close(fd);
}

// A refusal also comes from a port nobody holds: a node down or stopped. Its retries
// come close at first and widen to one each 5 ms on average, so an outage costs the
// io threads little (the Macha session's review of 0.5.4).
TEST(LevelZero, ASimultaneousOpenToAClosedPortRetriesAtAModestRate) {
  Io io;
  std::promise<std::pair<int, std::string>> done;
  simultaneous_open(io.context, io.time, test::free_port(), {"127.0.0.1", test::free_port()}, 1s, io.crypto.suite().entropy,
                    [&](int fd, int, std::string why) { done.set_value({fd, why}); });
  const auto [fd, why] = done.get_future().get();
  ASSERT_LT(fd, 0);
  const auto at = why.find(" after ");
  ASSERT_NE(at, std::string::npos) << why;
  const auto attempts = std::stoull(why.substr(at + 7));
  // About 220: 64 close ones, then the 5 ms mean; nothing near the thousands a
  // sub-millisecond retry makes.
  EXPECT_GE(attempts, 50u) << why;
  EXPECT_LE(attempts, 300u) << why;
}

// Refused, an end listens on its punch port until its next attempt, and takes only
// the far end's punch endpoint: a stranger reaching that port is closed, not handed on.
TEST(LevelZero, ASimultaneousOpenTakesOnlyTheFarEnd) {
  Io io;
  const auto a = test::free_port();
  const auto b = test::free_port();
  std::promise<std::pair<int, std::string>> at_a, at_b;
  simultaneous_open(io.context, io.time, a, {"127.0.0.1", b}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_a.set_value({fd, why}); });
  // A stranger, from a port of its own, until a's listener has taken it and let it go.
  bool shut_out = false;
  for (int tries = 0; tries < 2000 && !shut_out; ++tries) {
    const int stranger = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(a);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(stranger, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0) {
      char byte;
      shut_out = ::recv(stranger, &byte, 1, 0) <= 0;
    }
    ::close(stranger);
  }
  ASSERT_TRUE(shut_out);
  simultaneous_open(io.context, io.time, b, {"127.0.0.1", a}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_b.set_value({fd, why}); });
  const auto [fa, why_a] = at_a.get_future().get();
  const auto [fb, why_b] = at_b.get_future().get();
  ASSERT_GE(fa, 0) << why_a;
  ASSERT_GE(fb, 0) << why_b;
  sockaddr_in peer{};
  socklen_t size = sizeof(peer);
  ASSERT_EQ(::getpeername(fa, reinterpret_cast<sockaddr*>(&peer), &size), 0);
  EXPECT_EQ(ntohs(peer.sin_port), b);
  ::close(fa);
  ::close(fb);
}

// One byte, without SIGPIPE if the far end reset the connection.
ssize_t send_byte(int fd, char byte) {
#ifdef MSG_NOSIGNAL
  return ::send(fd, &byte, 1, MSG_NOSIGNAL);
#else
  const int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
  return ::send(fd, &byte, 1, 0);
#endif
}

// The far end's connect completes in this end's backlog before this end's accept
// runs. A retry that comes between must take it, not close the listener on it: the
// far end already holds that connection as met (the Macha session's review).
TEST(LevelZero, ARetryTakesTheFarEndQueuedOnItsListener) {
  Io io;
  const auto a = test::free_port();
  const auto b = test::free_port();
  // The far end, by hand, from its punch port once a's listens. Until then nothing
  // holds that port, so a's connects are refused and it listens between them.
  const int far = ::socket(AF_INET, SOCK_STREAM, 0);
  std::atomic<bool> queued{false};
  std::promise<std::pair<int, std::string>> at_a;
  simultaneous_open(
      io.context, io.time, a, {"127.0.0.1", b}, 3s, io.crypto.suite().entropy, [&](int fd, int, std::string why) { at_a.set_value({fd, why}); },
      [&] {
        // On a's strand, so its accept cannot run first: the connect completes in
        // the kernel, into the listener's backlog.
        if (queued.exchange(true)) return;
        const int one = 1;
        ::setsockopt(far, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in from{};
        from.sin_family = AF_INET;
        from.sin_port = htons(b);
        from.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        EXPECT_EQ(::bind(far, reinterpret_cast<sockaddr*>(&from), sizeof(from)), 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(a);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        EXPECT_EQ(::connect(far, reinterpret_cast<sockaddr*>(&to), sizeof(to)), 0);
      });
  const auto [fa, why_a] = at_a.get_future().get();
  ASSERT_TRUE(queued.load()) << why_a;
  ASSERT_GE(fa, 0) << why_a;
  ::fcntl(fa, F_SETFL, ::fcntl(fa, F_GETFL) & ~O_NONBLOCK);
  char got = 0;
  ASSERT_EQ(send_byte(far, 'x'), 1);
  ASSERT_EQ(::recv(fa, &got, 1, MSG_WAITALL), 1);
  EXPECT_EQ(got, 'x');
  ASSERT_EQ(send_byte(fa, 'y'), 1);
  ASSERT_EQ(::recv(far, &got, 1, MSG_WAITALL), 1);
  EXPECT_EQ(got, 'y');
  ::close(fa);
  ::close(far);
}

TEST(LevelZero, ASimultaneousOpenToNobodyGivesUp) {
  Io io;
  std::promise<std::pair<int, std::string>> done;
  simultaneous_open(io.context, io.time, test::free_port(), {"127.0.0.1", test::free_port()}, 500ms, io.crypto.suite().entropy,
                    [&](int fd, int, std::string why) { done.set_value({fd, why}); });
  const auto [fd, why] = done.get_future().get();
  EXPECT_LT(fd, 0);
  EXPECT_NE(why.find("did not complete"), std::string::npos) << why;
}

// A peer that takes a connection into its backlog and never answers: an observation of it waits
// for its bound. Closed, it resets what it holds, which ends a wait that no bound ends, so a red
// fails rather than hangs.
class Silent {
 public:
  Silent() : _listening(::socket(AF_INET, SOCK_STREAM, 0)) {
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    EXPECT_EQ(::bind(_listening, reinterpret_cast<sockaddr*>(&at), sizeof(at)), 0);
    EXPECT_EQ(::listen(_listening, 8), 0);
    socklen_t size = sizeof(at);
    EXPECT_EQ(::getsockname(_listening, reinterpret_cast<sockaddr*>(&at), &size), 0);
    _port = ntohs(at.sin_port);
    ::fcntl(_listening, F_SETFL, ::fcntl(_listening, F_GETFL) | O_NONBLOCK);
  }
  ~Silent() { close(); }
  Silent(const Silent&) = delete;
  Silent& operator=(const Silent&) = delete;
  uint16_t port() const { return _port; }
  // How many connections have reached it, each kept open and unanswered.
  size_t taken() {
    for (int fd; _listening >= 0 && (fd = ::accept(_listening, nullptr, nullptr)) >= 0;) _held.push_back(fd);
    return _held.size();
  }
  void close() {
    for (const int fd : _held) ::close(fd);
    _held.clear();
    if (_listening >= 0) ::close(_listening);
    _listening = -1;
  }

 private:
  int _listening;
  uint16_t _port = 0;
  std::vector<int> _held;
};

net::Credentials observing(Io& io, const test::TempDir& dir) {
  std::ofstream(dir.path() / "k") << "observe";
  return net::Credentials(io.crypto.suite(), test::load_cluster_key(dir.path() / "k"));
}

membership::NodeRecord observer() {
  membership::NodeRecord self;
  self.id = identity::NodeId::random();
  self.host = "127.0.0.1";
  return self;
}

// An observation's bound is on the time it is given (0.16.0): ten minutes that only the step ends.
TEST(ReachPathsWaits, AnObservationEndsOnTheStep) {
  Io io;
  test::SteppedTime time;
  // After the io and the time: the bound it keeps holds a strand of the io's.
  std::promise<std::shared_ptr<contract::TimeWait>> told;
  test::TempDir dir;
  Silent silent;
  const auto key = observing(io, dir);
  auto observed = std::async(std::launch::async, [&] {
    return observe_from(io.context, time, key, observer(), 0, {"127.0.0.1", silent.port()}, id(9), 10min,
                        [&](const std::shared_ptr<contract::TimeWait>& bound) { told.set_value(bound); });
  });
  const bool was_told = told.get_future().wait_for(10s) == std::future_status::ready;
  if (was_told) time.advance(10min);
  const bool ended = observed.wait_for(10s) == std::future_status::ready;
  silent.close();
  EXPECT_TRUE(was_told) << "the bound was not told";
  EXPECT_TRUE(ended) << "the step did not end the observation";
  try {
    observed.get();
    ADD_FAILURE() << "observed a peer that never answered";
  } catch (const std::runtime_error& failed) {
    if (ended) {
      EXPECT_NE(std::string(failed.what()).find("timed out"), std::string::npos) << failed.what();
    }
  }
}

// The bound told is the one to end: its expire() ends the observation on a clock that never moves.
TEST(ReachPathsWaits, AnObservationEndsWhenItsBoundExpires) {
  Io io;
  test::SteppedTime time;
  std::promise<std::shared_ptr<contract::TimeWait>> told;
  test::TempDir dir;
  Silent silent;
  const auto key = observing(io, dir);
  auto observed = std::async(std::launch::async, [&] {
    return observe_from(io.context, time, key, observer(), 0, {"127.0.0.1", silent.port()}, id(9), 10min,
                        [&](const std::shared_ptr<contract::TimeWait>& bound) { told.set_value(bound); });
  });
  auto bound = told.get_future();
  const bool was_told = bound.wait_for(10s) == std::future_status::ready;
  if (was_told) bound.get()->expire();
  const bool ended = observed.wait_for(10s) == std::future_status::ready;
  silent.close();
  EXPECT_TRUE(was_told) << "the bound was not told";
  EXPECT_TRUE(ended) << "expire() did not end the observation";
  EXPECT_THROW(observed.get(), std::runtime_error);
}

// A peer that closes on the observer's handshake: the observation fails as a std::runtime_error
// that says the handshake and why, long before its bound. The why is the io thread's, carried to
// the caller as text (0.16.0). This pins the reason carried, not which thread owns its text: the
// old code passed it too, and only a thread sanitizer sees the ownership.
TEST(ReachPathsWaits, AnObservationSaysWhyItsHandshakeFailed) {
  Io io;
  test::SteppedTime time;
  std::promise<std::shared_ptr<contract::TimeWait>> told;
  test::TempDir dir;
  Silent silent;
  const auto key = observing(io, dir);
  auto observed = std::async(std::launch::async, [&] {
    return observe_from(io.context, time, key, observer(), 0, {"127.0.0.1", silent.port()}, id(9), 10min,
                        [&](const std::shared_ptr<contract::TimeWait>& bound) { told.set_value(bound); });
  });
  auto bound = told.get_future();
  const bool was_told = bound.wait_for(10s) == std::future_status::ready;
  // Taken, the connection is made: what the close ends is the handshake, never the connect.
  const bool taken = eventually([&] { return silent.taken() >= 1; });
  silent.close();
  const bool ended = observed.wait_for(10s) == std::future_status::ready;
  // A red fails rather than hangs: the bound ends what the close did not.
  if (!ended && was_told) bound.get()->expire();
  EXPECT_TRUE(was_told) << "the bound was not told";
  EXPECT_TRUE(taken) << "the observer's connection never reached the peer";
  EXPECT_TRUE(ended) << "the peer's close did not end the observation";
  try {
    observed.get();
    ADD_FAILURE() << "observed a peer that closed";
  } catch (const std::runtime_error& failed) {
    EXPECT_EQ(std::string(failed.what()).rfind("handshake: ", 0), 0u) << failed.what();
  }
}

// A simultaneous open's window, its pauses and its attempts' timeouts are on the time it is given:
// a window of ten minutes to a port nobody holds, which only the step ends.
TEST(ReachPathsWaits, AnOpenEndsOnTheStep) {
  Io io;
  test::SteppedTime time;
  std::promise<std::pair<int, std::string>> done;
  std::promise<std::shared_ptr<contract::TimeWait>> told;
  simultaneous_open(
      io.context, time, test::free_port(), {"127.0.0.1", test::free_port()}, 10min, io.crypto.suite().entropy,
      [&](int fd, int, std::string why) { done.set_value({fd, why}); }, {}, {},
      [&](const std::shared_ptr<contract::TimeWait>& bound) { told.set_value(bound); });
  const bool was_told = told.get_future().wait_for(10s) == std::future_status::ready;
  if (was_told) time.advance(10min);
  auto opened = done.get_future();
  ASSERT_TRUE(was_told) << "the window was not told";
  ASSERT_EQ(opened.wait_for(10s), std::future_status::ready) << "the step did not end the open";
  const auto [fd, why] = opened.get();
  EXPECT_LT(fd, 0);
  EXPECT_NE(why.find("did not complete"), std::string::npos) << why;
}

// The window's expire() ends the open on a clock that never moves, a pause under way included.
TEST(ReachPathsWaits, AnOpenEndsWhenItsWindowExpires) {
  Io io;
  test::SteppedTime time;
  std::promise<std::pair<int, std::string>> done;
  std::promise<std::shared_ptr<contract::TimeWait>> told;
  simultaneous_open(
      io.context, time, test::free_port(), {"127.0.0.1", test::free_port()}, 10min, io.crypto.suite().entropy,
      [&](int fd, int, std::string why) { done.set_value({fd, why}); }, {}, {},
      [&](const std::shared_ptr<contract::TimeWait>& bound) { told.set_value(bound); });
  auto bound = told.get_future();
  const bool was_told = bound.wait_for(10s) == std::future_status::ready;
  if (was_told) bound.get()->expire();
  auto opened = done.get_future();
  ASSERT_TRUE(was_told) << "the window was not told";
  ASSERT_EQ(opened.wait_for(10s), std::future_status::ready) << "expire() did not end the open";
  const auto [fd, why] = opened.get();
  EXPECT_LT(fd, 0);
  EXPECT_NE(why.find("did not complete"), std::string::npos) << why;
}

// A connect that met the far end as a wait ended it is a connection, never a socket closed under its
// handler (0.16.0, runs10: the throw ended the process). As the connect answers, the hook steps the
// clock on the open's strand, so the wait's task is queued there ahead of the answer, as another io
// thread's answer finds it when the wait ended first. The io is the test's own, so a throw is seen.
std::pair<int, std::string> race_a_met_connect(std::chrono::milliseconds attempt_timeout, std::chrono::milliseconds within) {
  crypto::openssl::StandardSuite crypto;
  asio::io_context own;
  test::SteppedTime time;
  asio::ip::tcp::acceptor far_end(own, {asio::ip::make_address("127.0.0.1"), 0});
  std::pair<int, std::string> result{-2, "the open did not end"};
  int answers = 0;
  PunchOptions options;
  options.attempt_timeout = attempt_timeout;
  options.connect_answered = [&] {
    if (++answers == 1) time.advance(std::min(attempt_timeout, within));
  };
  simultaneous_open(
      own, time, test::free_port(), {"127.0.0.1", far_end.local_endpoint().port()}, within, crypto.suite().entropy,
      [&](int fd, int, std::string why) { result = {fd, std::move(why)}; }, {}, options);
  try {
    own.run();
  } catch (const std::exception& error) {
    return {-2, std::string("the open threw: ") + error.what()};
  }
  return result;
}

TEST(ReachPathsWaits, AConnectMetAsItsBoundEndsIsAConnection) {
  const auto [fd, why] = race_a_met_connect(10min, 20min);
  EXPECT_GE(fd, 0) << why;
  EXPECT_EQ(why, "");
  if (fd >= 0) ::close(fd);
}

TEST(ReachPathsWaits, AConnectMetAsTheWindowEndsIsAConnection) {
  const auto [fd, why] = race_a_met_connect(20min, 10min);
  EXPECT_GE(fd, 0) << why;
  EXPECT_EQ(why, "");
  if (fd >= 0) ::close(fd);
}

// stop() ends what the path maker waits on whichever clock it runs on: here one that never moves,
// with an observation of a peer that never answers under way.
TEST(ReachPathsWaits, StopEndsAnObservationOnAClockThatNeverMoves) {
  Io io;
  test::SteppedTime time;
  test::TempDir dir;
  Silent silent;
  net::ClientOptions options;
  options.time = &time;
  options.log = std::make_shared<status::NullSink>();
  options.local = [] { return membership::NodeRecord{}; };
  net::Client client(io.context, options);
  PathsConfig config;
  config.time = &time;
  config.credentials = observing(io, dir);
  config.connect_timeout = 10min;
  config.observers = 1;
  const auto self = observer();
  membership::NodeRecord peer;
  peer.id = id(9);
  peer.host = "127.0.0.1";
  peer.port = silent.port();
  peer.capabilities = membership::capability_inbound;
  Paths paths(io.context, config, client, [&] { return self; }, [&] { return std::vector<membership::NodeRecord>{peer}; }, {});
  auto observed = std::async(std::launch::async, [&] { return paths.observe(); });
  const bool reached = eventually([&] { return silent.taken() == 1; });
  paths.stop();
  const bool ended = observed.wait_for(10s) == std::future_status::ready;
  silent.close();
  EXPECT_TRUE(reached) << "the observation never reached the peer";
  EXPECT_TRUE(ended) << "stop() did not end the observation";
  EXPECT_FALSE(observed.get());
}

// A far end offered a DATA circuit waits for its own DATA lane to the relay (0.16.0): a wait on no
// clock, woken by the route, ended by a TimeWait at its bound or by stop(). The relay here is silent,
// so the lane never comes, and the clock is still unless the test steps it.
class LaneWaitRig {
 public:
  LaneWaitRig() {
    net::ClientOptions options;
    options.time = &time;
    options.log = std::make_shared<status::NullSink>();
    options.local = [] { return membership::NodeRecord{}; };
    _client = std::make_unique<net::Client>(io.context, options);
    PathsConfig config;
    config.time = &time;
    config.credentials = observing(io, dir);
    config.connect_timeout = 10min;
    config.lane_wait_hook = [this](const identity::NodeId&, std::chrono::milliseconds bound) {
      std::lock_guard lock(_mutex);
      _bounds.push_back(bound);
      _changed.notify_all();
    };
    relay.id = id(9);
    relay.host = "127.0.0.1";
    relay.port = silent.port();
    relay.capabilities = membership::capability_inbound;
    const auto self = observer();
    paths = std::make_unique<Paths>(
        io.context, config, *_client, [self] { return self; }, [this] { return std::vector<membership::NodeRecord>{relay}; }, Paths::Caller{});
  }
  ~LaneWaitRig() {
    paths->stop();
    _client->stop();
  }
  // An offer of a DATA circuit from the relay, answered on a thread of its own.
  std::future<net::Handled> offer() {
    RelayOffer offer;
    offer.circuit = 7;
    offer.from = id(3);
    offer.lane = net::Lane::data;
    offer.within = 20min;
    return std::async(std::launch::async, [this, offer] { return paths->relay_offer(relay, {net::message_type("test/offer"), encode(offer), {}}); });
  }
  // The bound of the wait for the lane, once it has begun; real time only bounds a fault.
  std::optional<std::chrono::milliseconds> begun() {
    std::unique_lock lock(_mutex);
    if (!_changed.wait_for(lock, 30s, [&] { return !_bounds.empty(); })) return std::nullopt;
    return _bounds.front();
  }

  Io io;
  test::SteppedTime time;
  test::TempDir dir;
  Silent silent;
  membership::NodeRecord relay;

 private:
  // Before the Paths, which holds it, so it is let go after.
  std::unique_ptr<net::Client> _client;

 public:
  std::unique_ptr<Paths> paths;

 private:
  std::mutex _mutex;
  std::condition_variable _changed;
  std::vector<std::chrono::milliseconds> _bounds;
};

TEST(ReachPathsWaits, ALaneWaitEndsOnTheStepOfItsBound) {
  LaneWaitRig rig;
  auto offered = rig.offer();
  const auto bound = rig.begun();
  ASSERT_TRUE(bound.has_value()) << "the wait for the lane never began";
  EXPECT_EQ(*bound, 10min);
  EXPECT_NE(offered.wait_for(0s), std::future_status::ready) << "the wait ended before its bound";
  rig.time.advance(*bound);
  ASSERT_EQ(offered.wait_for(10s), std::future_status::ready) << "the step of its bound did not end the wait";
}

TEST(ReachPathsWaits, StopEndsALaneWaitOnAClockThatNeverMoves) {
  LaneWaitRig rig;
  auto offered = rig.offer();
  ASSERT_TRUE(rig.begun().has_value()) << "the wait for the lane never began";
  rig.paths->stop();
  ASSERT_EQ(offered.wait_for(10s), std::future_status::ready) << "stop() did not end the wait for the lane";
  EXPECT_FALSE(decode_relay_offer_reply(offered.get().reply().payload).accepted);
}

// stop() ends a worker's wait for its adopted session's handshake with the client still running
// (0.16.0): the path maker is handed its client and never stops it, so only its own stop() lets the
// worker go. The relay is a node of the cluster with a route from the client; its answer to
// relay_open is the test's, and the end's chunks are refused as full, so the opener's hello never
// leaves and the handshake waits on a clock that never moves.
TEST(ReachPathsWaits, StopEndsAnAdoptWaitWithTheClientRunning) {
  Io io;
  test::SteppedTime time;
  test::TempDir dir;
  const auto credentials = observing(io, dir);
  test::BarePeer hub(dir.path() / "hub", test::load_cluster_key(dir.path() / "k"));
  hub.start();
  auto self = observer();
  self.path_class = PathClass::relay_only;
  net::ClientOptions options;
  options.time = &time;
  options.credentials = credentials;
  options.routes = std::make_shared<const net::RouteTable>(net::RouteTable::with_dannan_types());
  options.log = std::make_shared<status::NullSink>();
  options.local = [self] { return self; };
  options.connect_timeout = 10min;
  net::Client client(io.context, options);
  membership::NodeRecord relay;
  relay.id = hub.id();
  relay.host = "127.0.0.1";
  relay.port = hub.endpoint().port;
  relay.capabilities = membership::capability_inbound | membership::capability_relay;
  membership::NodeRecord far_end;
  far_end.id = id(3);
  far_end.host = "127.0.0.1";
  far_end.path_class = PathClass::relay_only;
  client.open_lane(relay, net::Lane::control);
  ASSERT_TRUE(eventually([&] { return client.has_route(relay.id, net::Lane::control); }, 30s)) << "no route to the relay";
  auto refused = std::make_shared<std::atomic<int>>(0);
  PathsConfig config;
  config.time = &time;
  config.credentials = credentials;
  config.connect_timeout = 10min;
  config.finish_wait = 10min;
  config.full_hook = [refused](uint64_t) {
    ++*refused;
    return true;
  };
  std::promise<std::string> failed;
  Paths paths(
      io.context, config, client, [self] { return self; }, [&] { return std::vector<membership::NodeRecord>{relay, far_end}; },
      [](const membership::NodeRecord&, net::MessageType type, net::Bytes, std::chrono::milliseconds) {
        if (type != net::message::relay_open) return net::CallOutcome{std::nullopt, "not asked for", {}};
        return net::CallOutcome{net::Message{net::message::relay_open_reply, encode(RelayOpenReply{7, {}, {}}), {}}, {}, {}};
      });
  paths.make_path(far_end.id, net::Lane::control, 20min, [&](std::string why) { failed.set_value(std::move(why)); });
  // The hello is refused as the handshake sends it: the worker is in its wait for the handshake.
  ASSERT_TRUE(eventually([&] { return refused->load() > 0; }, 30s)) << "the opener's hello was never sent";
  auto stopping = std::async(std::launch::async, [&] { paths.stop(); });
  // Real time only bounds a fault; stopping the client ends a red that would otherwise hang.
  if (stopping.wait_for(30s) != std::future_status::ready) {
    ADD_FAILURE() << "stop() did not let the worker in the handshake's wait go";
    client.stop();
  }
  stopping.get();
  auto why = failed.get_future();
  ASSERT_EQ(why.wait_for(10s), std::future_status::ready) << "the path was never told it failed";
  EXPECT_NE(why.get().find("the node is stopping"), std::string::npos);
  client.stop();
}

constexpr net::MessageType echo_control = net::message_type("test/echo_control");
constexpr net::MessageType echo_data = net::message_type("test/echo_data");
// Answered by the test's own handler, set before the first is sent.
constexpr net::MessageType held_data = net::message_type("test/held_data");

net::Handled answer(const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
  return net::Handled::processed({net::message::ok, request.payload, {}});
}

// A time that runs as the real one does until the test moves it on: what waits on it waits for the
// test, whatever the machine's speed, and what only needs time to pass goes on.
class MovedTime {
 public:
  ~MovedTime() {
    _runner.request_stop();
    _runner.join();
  }
  const contract::TimeSource* source() const { return &_time; }
  void move(std::chrono::milliseconds by) { _time.advance(by); }

 private:
  test::SteppedTime _time;
  std::jthread _runner{[this](std::stop_token stop) {
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(5ms);
      _time.advance(5ms);
    }
  }};
};

// A hub that takes inbound connections (and relays, if asked), and two
// nodes that take none, both bootstrapped from it.
struct Cluster {
  Io io;
  // Where asked for, the nodes' time. After `io`: a move posts what was waiting to its context, so the
  // moving thread must have ended before that goes. Before the nodes, which read it to their end.
  std::optional<MovedTime> time;
  test::TempDir dir;
  identity::ClusterKey key;
  std::unique_ptr<Node> hub, a, b;
  bool forced_a, forced_b;
  bool hub_relays;
  std::function<net::Handled(const net::Message&)> held;

  Cluster(bool relay, std::optional<PathClass> a_class, std::optional<PathClass> b_class, std::chrono::milliseconds upgrade_every = std::chrono::minutes(1),
          size_t relay_data_circuits = 32, std::chrono::milliseconds dead_after = 3s, const std::function<void(NodeConfig&)>& tune = {},
          const contract::TimeSource* source = nullptr, bool moved_time = false)
      : key(test::write_cluster_key(dir.path() / "k", "level zero")), forced_a(a_class.has_value()), forced_b(b_class.has_value()), hub_relays(relay) {
    if (moved_time) source = time.emplace().source();
    auto hub_config = config(dir.path() / "hub", key, {}, Inbound::yes);
    hub_config.relay = relay;
    hub_config.relay_data_circuits = relay_data_circuits;
    hub_config.dead_after = dead_after;
    if (tune) tune(hub_config);
    hub = std::make_unique<Node>(io.context, io.root.ports({.time = source}), hub_config);
    hub->start();
    const std::vector<net::Endpoint> seed{{"127.0.0.1", hub->port()}};
    auto a_config = config(dir.path() / "a", key, seed, Inbound::no);
    a_config.path_class = a_class;
    a_config.path_upgrade_every = upgrade_every;
    a_config.dead_after = dead_after;
    auto b_config = config(dir.path() / "b", key, seed, Inbound::no);
    b_config.path_class = b_class;
    b_config.path_upgrade_every = upgrade_every;
    b_config.dead_after = dead_after;
    if (tune) {
      tune(a_config);
      tune(b_config);
    }
    a = std::make_unique<Node>(io.context, io.root.ports({.time = source}), a_config);
    b = std::make_unique<Node>(io.context, io.root.ports({.time = source}), b_config);
    for (auto* node : {a.get(), b.get()}) {
      node->context().routes().add({"test/echo_control", net::Lanes::control, net::Frames::any, false}, answer);
      node->context().routes().add({"test/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
      node->context().routes().add({"test/held_data", net::Lanes::data, net::Frames::not_control, false},
                                   [this](const membership::NodeRecord&, sched::FrameType, const net::Message& request) { return held(request); });
      node->start();
    }
  }
  ~Cluster() {
    for (auto* node : {b.get(), a.get(), hub.get()})
      if (node) node->stop();
  }

  std::optional<membership::NodeRecord> record(Node& of, Node& in) {
    for (const auto& node : in.context().nodes().active())
      if (node.id == of.context().identity().id()) return node;
    return std::nullopt;
  }
  // Each knows the other, and both have learnt their path class (a forced
  // one is known from the start).
  bool ready() {
    const auto ab = record(*b, *a);
    const auto ba = record(*a, *b);
    const auto learnt = [](Node& node, bool forced) { return forced || !node.context().nodes().self().candidates.empty(); };
    // A relaying hub is known as one by both, or a first call finds "no relay" (the move-up
    // test, hosted x86-64 ASan).
    const auto relay_known = [&](Node& node) {
      const auto seen = record(*hub, node);
      return !hub_relays || (seen && seen->relays());
    };
    return ab && ba && learnt(*a, forced_a) && learnt(*b, forced_b) && relay_known(*a) && relay_known(*b);
  }
  net::CallOutcome echo(Node& from, Node& to, bool data) {
    const auto peer = record(to, from);
    if (!peer) return {std::nullopt, "not known", {}};
    return from.context().routes().call_and_wait(*peer, data ? echo_data : echo_control, net::Bytes{4, 2},
                                                 data ? sched::FrameType::foreground : sched::FrameType::control, 10s);
  }
};

// The circuits a relay carries, and those a node is an end of, by lane. The nodes ask each other's
// chains by CONTROL calls of their own, at any time, so a test of DATA counts DATA alone.
size_t circuits_of(Node& relay, net::Lane lane) {
  const auto circuits = relay.diagnostics().paths.circuits;
  return static_cast<size_t>(std::ranges::count(circuits, lane, &CircuitStats::lane));
}
size_t data_circuits(Node& relay) { return circuits_of(relay, net::Lane::data); }
size_t data_ends(Node& node) {
  const auto ends = node.diagnostics().paths.end_circuits;
  return static_cast<size_t>(std::ranges::count(ends, net::Lane::data, &CircuitEndStats::lane));
}

// A CONTROL path is waited for, not read once: each end calls the other on its own account too, so both
// may open a path at once, and until the end whose own is retired has admitted the other's it has none.
// Calls wait through that (LevelZeroWaits.ACallBetweenTwoRelayedPathsWaitsForTheOneBothKeep).
bool control_path_becomes(Node& from, Node& to, net::Purpose purpose) {
  return eventually([&] { return from.context().nodes().path(to.context().identity().id(), net::Lane::control) == purpose; });
}

// Neither takes inbound connections; both are punchable: the hub brokers a
// simultaneous open, the handshake proves the token, and the pair calls
// each other on both lanes over punched sessions.
TEST(LevelZero, TwoNodesBehindNatMeetByAPunch) {
  Cluster cluster(false, std::nullopt, std::nullopt);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  EXPECT_EQ(cluster.a->context().nodes().self().path_class, PathClass::punchable);
  for (const bool data : {false, true}) {
    const auto outcome = cluster.echo(*cluster.a, *cluster.b, data);
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, (net::Bytes{4, 2}));
  }
  const auto b = cluster.b->context().identity().id();
  EXPECT_TRUE(control_path_becomes(*cluster.a, *cluster.b, net::Purpose::punched));
  EXPECT_EQ(cluster.a->context().nodes().path(b, net::Lane::data), net::Purpose::punched);
  // The other way rides the same sessions.
  const auto back = cluster.echo(*cluster.b, *cluster.a, false);
  ASSERT_TRUE(back.reply) << back.failure;
  // Counted when the adopting side's verdict is posted, after the session is installed and
  // may already have carried the echo: waited for, not read at once (once seen in hosted
  // x86-64 ASan at 1 of 2).
  EXPECT_TRUE(eventually([&] { return cluster.hub->diagnostics().paths.punches_brokered >= 2u; })) << cluster.hub->diagnostics().paths.punches_brokered;
  EXPECT_TRUE(eventually([&] { return cluster.a->diagnostics().paths.punches_made >= 2u; })) << cluster.a->diagnostics().paths.punches_made;
}

// One end's NAT cannot be punched: the pair meets through the relay, which
// carries only ciphertext and counts the bytes per circuit.
TEST(LevelZero, TwoNodesMeetThroughARelayWhenAPunchCannotWork) {
  Cluster cluster(true, PathClass::relay_only, std::nullopt);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  EXPECT_EQ(cluster.a->context().nodes().self().path_class, PathClass::relay_only);
  for (const bool data : {false, true}) {
    const auto outcome = cluster.echo(*cluster.a, *cluster.b, data);
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, (net::Bytes{4, 2}));
  }
  const auto b = cluster.b->context().identity().id();
  EXPECT_TRUE(control_path_becomes(*cluster.a, *cluster.b, net::Purpose::relayed));
  EXPECT_EQ(cluster.a->context().nodes().path(b, net::Lane::data), net::Purpose::relayed);
  const auto back = cluster.echo(*cluster.b, *cluster.a, true);
  ASSERT_TRUE(back.reply) << back.failure;
  // Both may have opened a CONTROL circuit at once, and one of the two is then retired.
  EXPECT_TRUE(eventually([&] { return circuits_of(*cluster.hub, net::Lane::control) == 1 && data_circuits(*cluster.hub) == 1; }));
  // The relay relays exactly the circuits the ends asked it for, one ask each. A asks for the DATA circuit of its first
  // DATA echo. One CONTROL circuit is asked for by whichever end calls first: A for its echo, or B for a call of its own
  // (B's calls are its own, at any time); two when B asks before A's has reached it, and one of them is then retired.
  // So two or three, by that order, which the test cannot fix: it counts the asks, and waits for an open still crossing.
  const auto asked = [&] { return cluster.a->diagnostics().paths.relays_tried + cluster.b->diagnostics().paths.relays_tried; };
  EXPECT_TRUE(eventually([&] { return cluster.hub->diagnostics().paths.circuits_relayed == asked(); }))
      << cluster.hub->diagnostics().paths.circuits_relayed << " relayed, " << asked() << " asked";
  EXPECT_GE(cluster.a->diagnostics().paths.relays_tried, 1u);
  EXPECT_GE(asked(), 2u);
  const auto relay = cluster.hub->diagnostics().paths;
  EXPECT_GT(relay.relayed_bytes, 0u);
  for (const auto& circuit : relay.circuits) EXPECT_GT(circuit.bytes, 0u);
}

// A circuit's number and its token are the relay's Suite's entropy: whoever guesses them could
// join a circuit not theirs.
TEST(LevelZero, ACircuitAndItsTokenAreDrawnFromTheSuitesEntropy) {
  Cluster cluster(true, PathClass::relay_only, std::nullopt);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto outcome = cluster.echo(*cluster.a, *cluster.b, false);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  const auto circuits = cluster.hub->diagnostics().paths.circuits;
  ASSERT_FALSE(circuits.empty());
  const auto draws = cluster.io.entropy.draws();
  for (const auto& circuit : circuits) {
    net::Bytes number;
    for (int shift = 56; shift >= 0; shift -= 8) number.push_back(static_cast<uint8_t>(circuit.circuit >> shift));
    const auto drawn = std::find_if(draws.begin(), draws.end(), [&](const auto& draw) { return draw.bytes == number; });
    ASSERT_NE(drawn, draws.end()) << "the circuit's number was not drawn from the Suite's entropy";
    // The relay draws the token next, on the same thread.
    const auto token = std::find_if(drawn + 1, draws.end(), [&](const auto& draw) { return draw.thread == drawn->thread; });
    ASSERT_NE(token, draws.end()) << "the circuit's token was not drawn from the Suite's entropy";
    EXPECT_EQ(token->bytes.size(), net::PathToken{}.size());
  }
}

// A transfer much larger than anything queued on the way: bytes through a relay are paced
// end to end, so nothing is dropped and the circuit lives. Macha's size.
TEST(LevelZero, ALargeTransferCrossesARelayIntact) {
  // A bulk case, on an instrumented build as well: a budget that tests the bytes, not the speed.
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 30s);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  net::Bytes payload(32 * 1024 * 1024);
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i * 31 >> 3);
  const auto outcome = cluster.a->context().routes().call_and_wait(*peer, echo_data, payload, sched::FrameType::foreground, 120s);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->payload, payload);
  EXPECT_EQ(cluster.a->context().nodes().path(peer->id, net::Lane::data), net::Purpose::relayed);
  // Bulk on DATA at each hop, as wire v1 section 6 has it: never in front of
  // the pings on the CONTROL session to the relay.
  bool data_circuit = false;
  for (const auto& circuit : cluster.hub->diagnostics().paths.circuits) {
    if (circuit.lane != net::Lane::data) continue;
    data_circuit = true;
    EXPECT_EQ(circuit.carrier_a, net::Lane::data);
    EXPECT_EQ(circuit.carrier_b, net::Lane::data);
  }
  EXPECT_TRUE(data_circuit);
  // Twice: the circuit is still good.
  EXPECT_TRUE(cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(1024, 3), sched::FrameType::foreground, 60s).reply);
}

// Both ways at once, on one circuit, with the control circuit answering all
// through it: credit for one direction never waits on the other's bytes, and
// control never queues behind data (law 1).
TEST(LevelZero, TransfersBothWaysShareARelayAndControlStillAnswers) {
  // A bulk case, on an instrumented build as well: a budget that tests the bytes, not the speed.
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 30s);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto to_b = cluster.record(*cluster.b, *cluster.a);
  const auto to_a = cluster.record(*cluster.a, *cluster.b);
  ASSERT_TRUE(to_b && to_a);
  net::Bytes payload(16 * 1024 * 1024);
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i * 17 >> 2);
  const auto send = [&](Node& from, const membership::NodeRecord& peer) {
    return std::async(std::launch::async,
                      [&from, peer, &payload] { return from.context().routes().call_and_wait(peer, echo_data, payload, sched::FrameType::foreground, 120s); });
  };
  auto forward = send(*cluster.a, *to_b);
  auto backward = send(*cluster.b, *to_a);
  for (int i = 0; i < 20; ++i) {
    const auto control = cluster.echo(*cluster.a, *cluster.b, false);
    ASSERT_TRUE(control.reply) << control.failure;
  }
  const auto there = forward.get();
  const auto back = backward.get();
  ASSERT_TRUE(there.reply) << there.failure;
  ASSERT_TRUE(back.reply) << back.failure;
  EXPECT_EQ(there.reply->payload, payload);
  EXPECT_EQ(back.reply->payload, payload);
}

// Runs a call while a stepped clock stands still, stepping it past each wait for a lane as the
// wait tells of itself (`lane_wait_hook`), so no wait in it is left to real time.
class SteppedLaneWaits {
 public:
  explicit SteppedLaneWaits(test::SteppedTime& time) : _time(time) {}
  std::function<void(const identity::NodeId&, std::chrono::milliseconds)> hook() {
    return [this](const identity::NodeId&, std::chrono::milliseconds bound) {
      std::lock_guard lock(_mutex);
      _begun.push_back(bound);
      _changed.notify_all();
    };
  }
  template <typename Call>
  auto run(Call call) {
    {
      std::lock_guard lock(_mutex);
      _ended = false;
    }
    auto running = std::async(std::launch::async, [&] {
      auto outcome = call();
      std::lock_guard lock(_mutex);
      _ended = true;
      _changed.notify_all();
      return outcome;
    });
    for (;;) {
      std::unique_lock lock(_mutex);
      // Real time only bounds a fault: nothing here is waited for by it.
      if (!_changed.wait_for(lock, 60s, [&] { return _ended || !_begun.empty(); })) {
        lock.unlock();
        ADD_FAILURE() << "neither a wait nor an end";
        _time.advance(5min);
        break;
      }
      if (_begun.empty()) break;
      const auto bound = _begun.front();
      _begun.pop_front();
      lock.unlock();
      _time.advance(bound);
    }
    return running.get();
  }

 private:
  test::SteppedTime& _time;
  std::mutex _mutex;
  std::condition_variable _changed;
  std::deque<std::chrono::milliseconds> _begun;
  bool _ended = false;
};

// A DATA circuit opened before one end's DATA lane to the relay was up rides CONTROL between that
// end and the relay at first; once the lane is up, its bulk moves onto it, at the relay and at the
// end, so it never stays in front of the pings on the CONTROL session (law 1, wire v1 section 6).
// Moving is safe: the far end restores the chunks' order by number, and the relay holds a close
// until its count has come. The opener's lane is held in the first round, the other end's in the second.
// The clock stands still but for the test: every bound on the way, the handshakes' included, is on it.
TEST(LevelZero, ACircuitBegunOnControlMovesItsBulkOntoDataOnceItIsUp) {
  using Carriers = std::vector<net::Lane>;
  constexpr auto control = net::Lane::control;
  constexpr auto data = net::Lane::data;
  for (const bool opener : {true, false}) {
    SCOPED_TRACE(opener ? "the opener's lane held" : "the other end's lane held");
    test::SteppedTime time;
    SteppedLaneWaits waits(time);
    auto held = std::make_shared<std::atomic<bool>>(true);
    // The cluster tunes its hub, then the opener, then the other end.
    int tuned = 0;
    const auto tune = [&tuned, &waits, held, opener](NodeConfig& config) {
      config.lane_wait_hook = waits.hook();
      if (tuned++ != (opener ? 1 : 2)) return;
      config.dial_hook = [held](const net::Endpoint&, net::Lane lane) { return lane == net::Lane::data && held->load() ? std::string("held") : std::string(); };
    };
    Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 10min, tune, &time);
    const auto hub = cluster.hub->context().identity().id();
    // Ready, and the lane that is not held up at both its ends; a heartbeat's time is stepped at
    // each look, for what the cluster does by time as it meets.
    const auto up = (opener ? cluster.b : cluster.a)->context().identity().id();
    ASSERT_TRUE(eventually([&] {
      if (cluster.ready() && (opener ? cluster.b : cluster.a)->context().nodes().path(hub, net::Lane::data).has_value() &&
          cluster.hub->context().nodes().path(up, net::Lane::data).has_value())
        return true;
      time.advance(100ms);
      return false;
    }));
    const auto first = waits.run([&] { return cluster.echo(*cluster.a, *cluster.b, true); });
    ASSERT_TRUE(first.reply) << first.failure;
    const auto data_ids = [&] {
      std::vector<uint64_t> out;
      for (const auto& circuit : cluster.hub->diagnostics().paths.circuits)
        if (circuit.lane == net::Lane::data) out.push_back(circuit.circuit);
      return out;
    };
    const auto opened = data_ids();
    ASSERT_EQ(opened.size(), 1u);
    // The relay's toward the opener and toward the other end, then the opener's own and the other end's.
    const auto carriers = [&] {
      Carriers out;
      for (const auto& circuit : cluster.hub->diagnostics().paths.circuits)
        if (circuit.lane == net::Lane::data) {
          out.push_back(circuit.carrier_a);
          out.push_back(circuit.carrier_b);
        }
      for (auto* end : {cluster.a.get(), cluster.b.get()})
        for (const auto& circuit : end->diagnostics().paths.end_circuits)
          if (circuit.lane == net::Lane::data) out.push_back(circuit.carrier);
      return out;
    };
    ASSERT_EQ(carriers(), opener ? (Carriers{control, data, control, data}) : (Carriers{data, control, data, control}));
    held->store(false);
    ASSERT_TRUE(eventually(
        [&] {
          if ((opener ? cluster.a : cluster.b)->context().nodes().path(hub, net::Lane::data).has_value()) return true;
          time.advance(100ms);
          return false;
        },
        30s));
    const auto peer = cluster.record(*cluster.b, *cluster.a);
    ASSERT_TRUE(peer.has_value());
    net::Bytes payload(4 * 1024 * 1024);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i * 13 >> 3);
    const auto bulk = waits.run([&] { return cluster.a->context().routes().call_and_wait(*peer, echo_data, payload, sched::FrameType::foreground, 60s); });
    ASSERT_TRUE(bulk.reply) << bulk.failure;
    EXPECT_EQ(bulk.reply->payload, payload);
    // Still the one circuit, now on DATA at every hop.
    EXPECT_EQ(data_ids(), opened);
    EXPECT_EQ(carriers(), Carriers(4, data));
  }
}

// The far end's DATA lane to the relay does not come up, or neither end's does: only an end waits
// for its own lane, never the relay, and each wait is within the one deadline the open has, its
// caller's, so time is left to go on and the circuit is made, on CONTROL where a lane is down.
// The clock stands still but for the test, which steps it past each wait as the wait begins.
TEST(LevelZero, ADataCircuitOpensOnControlWithNeitherEndsDataLaneUp) {
  struct LaneWait {
    std::string by;
    std::chrono::milliseconds bound;
  };
  for (const bool both : {false, true}) {
    SCOPED_TRACE(both ? "neither end's lane up" : "the far end's lane down");
    test::SteppedTime time;
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<LaneWait> begun;
    bool ended = false;
    // The cluster tunes its hub, then the opener, then the far end.
    int tuned = 0;
    const auto tune = [&](NodeConfig& config) {
      const int which = tuned++;
      // Longer than half the open, so a wait not held to the deadline outlasts it.
      config.connect_timeout = 10s;
      config.lane_wait_hook = [&, which](const identity::NodeId&, std::chrono::milliseconds bound) {
        std::lock_guard lock(mutex);
        begun.push_back({which == 0 ? "relay" : which == 1 ? "opener" : "far end", bound});
        changed.notify_all();
      };
      if (which == 2 || (which == 1 && both))
        config.dial_hook = [](const net::Endpoint&, net::Lane lane) { return lane == net::Lane::data ? std::string("held") : std::string(); };
    };
    Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 10min, tune, &time);
    const auto hub = cluster.hub->context().identity().id();
    const auto opener = cluster.a->context().identity().id();
    // A heartbeat's time is stepped at each look, for what the cluster does by time as it meets.
    ASSERT_TRUE(eventually([&] {
      if (cluster.ready() && (both || (cluster.a->context().nodes().path(hub, net::Lane::data).has_value() &&
                                       cluster.hub->context().nodes().path(opener, net::Lane::data).has_value())))
        return true;
      time.advance(100ms);
      return false;
    }));
    const auto peer = cluster.record(*cluster.b, *cluster.a);
    ASSERT_TRUE(peer.has_value());
    auto call = std::async(std::launch::async, [&] {
      auto outcome = cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes{4, 2}, sched::FrameType::foreground, 5min);
      std::lock_guard lock(mutex);
      ended = true;
      changed.notify_all();
      return outcome;
    });
    std::vector<std::string> waited;
    std::chrono::milliseconds spent{0};
    for (;;) {
      std::unique_lock lock(mutex);
      // Real time only bounds a fault: nothing here is waited for by it.
      const bool told = changed.wait_for(lock, 60s, [&] { return ended || !begun.empty(); });
      if (!told) {
        lock.unlock();
        ADD_FAILURE() << "neither a wait nor an end";
        time.advance(5min);
        break;
      }
      if (begun.empty()) break;
      const auto wait = begun.front();
      begun.pop_front();
      lock.unlock();
      waited.push_back(wait.by);
      spent += wait.bound;
      time.advance(wait.bound);
    }
    const auto answered = call.get();
    ASSERT_TRUE(answered.reply) << answered.failure;
    EXPECT_EQ(answered.reply->payload, (net::Bytes{4, 2}));
    EXPECT_EQ(waited, both ? (std::vector<std::string>{"opener", "far end"}) : std::vector<std::string>{"far end"});
    EXPECT_LT(spent, net::ClientOptions{}.path_timeout);
    std::vector<net::Lane> carriers;
    for (const auto& circuit : cluster.hub->diagnostics().paths.circuits)
      if (circuit.lane == net::Lane::data) carriers.insert(carriers.end(), {circuit.carrier_a, circuit.carrier_b});
    EXPECT_EQ(carriers, (std::vector<net::Lane>{both ? net::Lane::control : net::Lane::data, net::Lane::control}));
  }
}

// An end's wait for its DATA lane to the relay is woken by the lane's route, not by time (0.16.0):
// the clock never moves once the call is made, and the bound is ten minutes. In the first round the
// lane comes up inside `lane_wait_hook`, before the wait registers: a look at the route and a
// registration that were two steps would miss it and wait out the bound. In the second the test
// brings the lane up while the opener waits.
TEST(LevelZero, ALaneThatComesUpWakesItsWaitWithNoStep) {
  for (const bool before : {true, false}) {
    SCOPED_TRACE(before ? "up before the wait registers" : "up while it waits");
    test::SteppedTime time;
    auto held = std::make_shared<std::atomic<bool>>(true);
    std::mutex mutex;
    std::condition_variable changed;
    int waits = 0;
    std::function<void()> bring_up;
    // The cluster tunes its hub, then the opener, then the far end.
    int tuned = 0;
    const auto tune = [&](NodeConfig& config) {
      const int which = tuned++;
      config.connect_timeout = 10min;
      if (which != 1) return;
      config.dial_hook = [held](const net::Endpoint&, net::Lane lane) { return lane == net::Lane::data && held->load() ? std::string("held") : std::string(); };
      config.lane_wait_hook = [&](const identity::NodeId&, std::chrono::milliseconds) {
        if (before) bring_up();
        std::lock_guard lock(mutex);
        ++waits;
        changed.notify_all();
      };
    };
    Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 10min, tune, &time);
    const auto hub = cluster.hub->context().identity().id();
    const auto far = cluster.b->context().identity().id();
    // A heartbeat's time is stepped at each look, for what the cluster does by time as it meets.
    ASSERT_TRUE(eventually([&] {
      if (cluster.ready() && cluster.b->context().nodes().path(hub, net::Lane::data).has_value() &&
          cluster.hub->context().nodes().path(far, net::Lane::data).has_value())
        return true;
      time.advance(100ms);
      return false;
    }));
    const auto relay = cluster.record(*cluster.hub, *cluster.a);
    const auto peer = cluster.record(*cluster.b, *cluster.a);
    ASSERT_TRUE(relay.has_value() && peer.has_value());
    ASSERT_FALSE(cluster.a->context().nodes().path(hub, net::Lane::data).has_value());
    std::atomic<bool> came{false};
    bring_up = [&] {
      held->store(false);
      // Any call on DATA dials the lane; the hub has no such route, so it answers with a refusal.
      (void)cluster.a->context().routes().call_and_wait(*relay, echo_data, net::Bytes{1}, sched::FrameType::foreground, 10s);
      came = eventually([&] { return cluster.a->context().nodes().path(hub, net::Lane::data).has_value(); });
    };
    auto call = std::async(std::launch::async,
                           [&] { return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes{4, 2}, sched::FrameType::foreground, 5min); });
    {
      std::unique_lock lock(mutex);
      // Real time only bounds a fault: nothing here is waited for by it.
      EXPECT_TRUE(changed.wait_for(lock, 60s, [&] { return waits > 0; })) << "the opener never waited for its lane";
    }
    if (!before) bring_up();
    EXPECT_TRUE(came.load()) << "the lane did not come up";
    if (call.wait_for(30s) != std::future_status::ready) {
      ADD_FAILURE() << "the lane came up and its wait was not woken";
      time.advance(1h);
    }
    const auto answered = call.get();
    ASSERT_TRUE(answered.reply) << answered.failure;
    EXPECT_EQ(answered.reply->payload, (net::Bytes{4, 2}));
    std::lock_guard lock(mutex);
    EXPECT_EQ(waits, 1);
  }
}

// An opener whose relayed session never finishes its handshake waits in `adopt_and_wait` (0.16.0):
// the relay drops every chunk, and the handshake's bound is ten minutes on a clock that never
// moves once the call is made. stop() alone lets its worker go; nothing on a real clock does.
TEST(LevelZero, StopEndsAnOpenersHandshakeWaitOnAClockThatNeverMoves) {
  test::SteppedTime time;
  auto mute = std::make_shared<std::atomic<bool>>(false);
  auto dropped = std::make_shared<std::atomic<int>>(0);
  Cluster cluster(
      true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 10min,
      [mute, dropped](NodeConfig& config) {
        config.connect_timeout = 10min;
        if (config.relay)
          config.relay_drop_hook = [mute, dropped](uint64_t, bool, bool) {
            if (!mute->load()) return false;
            ++*dropped;
            return true;
          };
      },
      &time);
  ASSERT_TRUE(eventually([&] {
    if (cluster.ready()) return true;
    time.advance(100ms);
    return false;
  }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends = data_ends(*cluster.a);
  mute->store(true);
  auto call = std::async(std::launch::async,
                         [&] { return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes{1}, sched::FrameType::foreground, 5min); });
  // The opener's end is made and its hello is lost: the worker is in the handshake's wait.
  ASSERT_TRUE(eventually([&] { return data_ends(*cluster.a) > ends && dropped->load() > 0; }, 30s));
  EXPECT_NE(call.wait_for(0s), std::future_status::ready) << "the call ended with nothing to end it";
  auto stopping = std::async(std::launch::async, [&] { cluster.a->stop(); });
  // Real time only bounds a fault; the step after it ends a red that would otherwise hang.
  if (stopping.wait_for(30s) != std::future_status::ready) {
    ADD_FAILURE() << "stop() did not let the opener's worker go";
    time.advance(1h);
  }
  stopping.get();
  EXPECT_FALSE(call.get().reply);
}

// An end whose relay's session refuses its chunks as full waits for room at most the finish
// bound (0.16.0): a session that never drains ends the circuit on the step of that bound, and
// on no other clock. Every other bound here is two hours, the finish bound ten minutes.
TEST(LevelZero, AnEndWhoseSessionNeverDrainsEndsItsCircuitOnTheFinishBound) {
  test::SteppedTime time;
  auto full = std::make_shared<std::atomic<bool>>(false);
  auto refused = std::make_shared<std::atomic<int>>(0);
  Cluster cluster(
      true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 2h,
      [full, refused](NodeConfig& config) {
        config.connect_timeout = 2h;
        config.relay_finish_wait = 10min;
        // On every node, as every node may relay: only an end's pump asks it.
        config.relay_full_hook = [full, refused](uint64_t) {
          if (!full->load()) return false;
          ++*refused;
          return true;
        };
      },
      &time);
  ASSERT_TRUE(eventually([&] {
    if (cluster.ready()) return true;
    time.advance(100ms);
    return false;
  }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto unknown = cluster.a->diagnostics().paths.closes_unknown;
  full->store(true);
  auto call = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(64 * 1024, 7), sched::FrameType::foreground, 2h);
  });
  ASSERT_TRUE(eventually([&] { return refused->load() > 0; }, 30s)) << "no chunk of the circuit was sent";
  EXPECT_EQ(cluster.a->diagnostics().paths.closes_unknown, unknown) << "the circuit ended before its bound";
  // The bound is armed as the refusal is made: a step that met it half made is taken again.
  int steps = 0;
  bool ended = false;
  while (!ended && steps < 3) {
    time.advance(10min);
    ++steps;
    ended = eventually([&] { return cluster.a->diagnostics().paths.closes_unknown > unknown; }, 10s);
  }
  EXPECT_TRUE(ended) << "a session that never drained did not end the circuit; ends left: " << data_ends(*cluster.a);
  EXPECT_LE(steps, 2);
  full->store(false);
  cluster.a->stop();
  (void)call.get();
}

// Many transfers at once, far past what any one queue on the way would hold
// if a circuit were not paced: nothing is refused and every byte arrives.
TEST(LevelZero, ManyTransfersAtOnceCrossARelayIntact) {
  // A bulk case, on an instrumented build as well: a budget that tests the bytes, not the speed.
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 30s);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  std::vector<std::future<std::pair<net::Bytes, net::CallOutcome>>> running;
  for (int t = 0; t < 8; ++t) {
    running.push_back(std::async(std::launch::async, [&cluster, peer, t] {
      net::Bytes payload(4 * 1024 * 1024, static_cast<uint8_t>(t + 1));
      auto outcome = cluster.a->context().routes().call_and_wait(*peer, echo_data, payload, sched::FrameType::foreground, 120s);
      return std::make_pair(std::move(payload), std::move(outcome));
    }));
  }
  for (auto& one : running) {
    const auto [payload, outcome] = one.get();
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, payload);
  }
  EXPECT_EQ(cluster.a->context().nodes().path(peer->id, net::Lane::data), net::Purpose::relayed);
}

// A punch that crosses is not the end of the punch: one whose open meets its own port (the
// fault hosted x86-64 ASan met: its local port as its target, a self-connect whose handshake
// times out or reads its own lane back) tries again with fresh ports through the broker, and
// the call goes by punch.
TEST(LevelZero, ACrossedPunchTriesAgainWithFreshPorts) {
  std::atomic<int> opens{0};
  const auto tune = [&](NodeConfig& config) {
    config.punch_target_hook = [&](uint16_t local_port, const net::Endpoint& target) { return opens++ == 0 ? net::Endpoint{"127.0.0.1", local_port} : target; };
  };
  Cluster cluster(false, std::nullopt, std::nullopt, std::chrono::minutes(1), 32, 3s, tune);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto outcome = cluster.echo(*cluster.a, *cluster.b, false);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_GE(opens.load(), 2) << "the first punch crossed, so a second was opened";
  EXPECT_TRUE(control_path_becomes(*cluster.a, *cluster.b, net::Purpose::punched));
}

// A relayed pair whose relay-only end becomes punchable moves up: the lower
// id punches, both ends keep the punched session over the relayed one, and
// the relayed one retires. Calls keep working throughout.
TEST(LevelZero, ARelayedPairMovesUpToAPunch) {
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, 200ms);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  // Waited for, not taken at once: while the nodes are still meeting, a call can find "no relay" or
  // "the relay has no session with the target" (hosted x86-64 ASan). What this test is for starts
  // once the pair is relayed.
  std::string failure;
  ASSERT_TRUE(eventually([&] {
    const auto first = cluster.echo(*cluster.a, *cluster.b, false);
    failure = first.failure;
    return first.reply.has_value();
  })) << failure;
  const auto a = cluster.a->context().identity().id();
  const auto b = cluster.b->context().identity().id();
  ASSERT_TRUE(control_path_becomes(*cluster.a, *cluster.b, net::Purpose::relayed));
  // Both ends' NATs turn out punchable.
  cluster.a->membership().set_path_class(PathClass::punchable);
  cluster.b->membership().set_path_class(PathClass::punchable);
  EXPECT_TRUE(eventually([&] {
    return cluster.a->context().nodes().path(b, net::Lane::control) == net::Purpose::punched &&
           cluster.b->context().nodes().path(a, net::Lane::control) == net::Purpose::punched;
  }));
  const auto lower = a < b ? cluster.a.get() : cluster.b.get();
  // Counted once the upgrade's call returns, which may be after the path shows.
  EXPECT_TRUE(eventually([&] { return lower->diagnostics().paths.upgrades_made >= 1u; }));
  const auto outcome = cluster.echo(*cluster.a, *cluster.b, false);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  // The relay's circuit goes with the relayed session.
  EXPECT_TRUE(eventually([&] { return cluster.hub->diagnostics().paths.circuits.empty(); }));
}

// The relay's DATA budget: past it a DATA circuit is refused, while CONTROL
// circuits are unconditional.
TEST(LevelZero, ARelayRefusesDataPastItsBudgetButNeverControl) {
  Cluster cluster(true, PathClass::relay_only, std::nullopt, std::chrono::minutes(1), 0);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto control = cluster.echo(*cluster.a, *cluster.b, false);
  ASSERT_TRUE(control.reply) << control.failure;
  const auto data = cluster.echo(*cluster.a, *cluster.b, true);
  ASSERT_FALSE(data.reply);
  EXPECT_NE(data.failure.find("DATA budget"), std::string::npos) << data.failure;
  EXPECT_GE(cluster.hub->diagnostics().paths.data_circuits_refused, 1u);
}

// No punch (one end relay only) and no relay: the call fails, saying why.
TEST(LevelZero, WithoutABrokerOrARelayThereIsNoPath) {
  Cluster cluster(false, PathClass::relay_only, std::nullopt);
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto outcome = cluster.echo(*cluster.a, *cluster.b, false);
  ASSERT_FALSE(outcome.reply);
  EXPECT_NE(outcome.failure.find("no path"), std::string::npos) << outcome.failure;
  EXPECT_NE(outcome.failure.find("relay"), std::string::npos) << outcome.failure;
}

namespace {
// A node's level 0 counters and the circuits it relays, for a failure's message: a bound's test
// that fails says which way out was not taken.
std::string paths_of(const char* name, Node& node) {
  const auto p = node.diagnostics().paths;
  std::string out = std::string(name) + ": ends=" + std::to_string(p.ends) + " closes_unknown=" + std::to_string(p.closes_unknown) +
                    " relay_ends_lost=" + std::to_string(p.relay_ends_lost) + " relay_closes_expired=" + std::to_string(p.relay_closes_expired) +
                    " finishes_expired=" + std::to_string(p.finishes_expired) + " relayed_bytes=" + std::to_string(p.relayed_bytes) + " circuits=[";
  for (const auto& circuit : p.circuits)
    out += " {lane=" + std::string(net::lane_name(circuit.lane)) + " bytes=" + std::to_string(circuit.bytes) +
           " carriers=" + net::lane_name(circuit.carrier_a) + "/" + net::lane_name(circuit.carrier_b) + "}";
  return out + " ]\n";
}

// After a DATA session under a circuit is cut and not dialled again: the loss is accounted
// for by one of the ways out. Which comes first is the scheduler's (hosted x86-64 ASan under
// load took each): a send that found no carrier closing its end with the count unknown, the
// relay's send toward an end failing, or a count that waited out its bound at the relay or
// the far end.
bool loss_accounted(Cluster& cluster) {
  const auto a = cluster.a->diagnostics().paths;
  const auto hub = cluster.hub->diagnostics().paths;
  const auto b = cluster.b->diagnostics().paths;
  return a.closes_unknown + b.closes_unknown + hub.relay_ends_lost + hub.relay_closes_expired + a.finishes_expired + b.finishes_expired > 0;
}

// DATA dials refused once `refused` is set: a cut DATA session stays cut. Let one come back
// and the cut may lose nothing (the upload already through, or nothing on the wire), and the
// circuit rightly stays with its sessions.
std::function<void(NodeConfig&)> refusing_data(std::atomic<bool>& refused) {
  return [&refused](NodeConfig& config) {
    config.dial_hook = [&refused](const net::Endpoint&, net::Lane lane) {
      return refused && lane == net::Lane::data ? std::string("refused by the test") : std::string();
    };
  };
}
}  // namespace

// A chunk the sender's session took and never wrote dies with that session: the count
// on the close cannot be honoured, and nothing waits for it. The relay lets the circuit
// go and the far end closes, within the bound (Macha's review of 7e35338).
TEST(LevelZero, AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound) {
  std::atomic<bool> refused{false};
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 3s, refusing_data(refused));
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(32 * 1024 * 1024, 7), sched::FrameType::foreground, 60s);
  });
  ASSERT_TRUE(eventually([&] { return data_circuits(*cluster.hub) > 0 && cluster.hub->diagnostics().paths.relayed_bytes > 4 * 1024 * 1024; }));
  refused = true;
  cluster.a->close_route(cluster.hub->context().identity().id(), net::Lane::data, "severed by the test");
  const auto outcome = transfer.get();
  const auto state = [&] {
    return "transfer: " + (outcome.reply ? std::string("answered") : "failed: " + outcome.failure) + "\n" + paths_of("a", *cluster.a) +
           paths_of("hub", *cluster.hub) + paths_of("b", *cluster.b);
  };
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0; }, 20s)) << state();
  EXPECT_TRUE(eventually([&] { return data_ends(*cluster.b) <= ends_before; }, 20s)) << state();
  EXPECT_TRUE(loss_accounted(cluster)) << state();
}

// The relay's chunks to the far end and its close go by different sessions, and the one
// with chunks dies: the far end stops waiting for them within the bound and leaves.
TEST(LevelZero, AChunkLostOnTheWayToTheFarEndEndsItWithinTheBound) {
  std::atomic<bool> refused{false};
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, 3s, refusing_data(refused));
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(32 * 1024 * 1024, 7), sched::FrameType::foreground, 60s);
  });
  ASSERT_TRUE(eventually([&] { return data_circuits(*cluster.hub) > 0 && cluster.hub->diagnostics().paths.relayed_bytes > 4 * 1024 * 1024; }));
  refused = true;
  cluster.hub->close_route(cluster.b->context().identity().id(), net::Lane::data, "severed by the test");
  const auto outcome = transfer.get();
  // A failure prints each way out, so it says which one was not taken.
  const auto state = [&] {
    return "transfer: " + (outcome.reply ? std::string("answered") : "failed: " + outcome.failure) + "\n" + paths_of("a", *cluster.a) +
           paths_of("hub", *cluster.hub) + paths_of("b", *cluster.b);
  };
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0; }, 20s)) << state();
  EXPECT_TRUE(eventually([&] { return data_ends(*cluster.b) <= ends_before; }, 20s)) << state();
  EXPECT_TRUE(loss_accounted(cluster)) << state();
}

// An end that closes while its session to the relay on the circuit's lane is gone still
// tells the relay, by CONTROL: the relay has nothing of its own to send that end, so
// it would never find the session gone, and the circuit and the other end would stay.
// The way the far-end chunk-loss test above once failed in hosted CI: between the hub
// cutting B's DATA session and B dialling it again, B's heartbeat to A found no carrier,
// B's end closed, and its close went the same way; A's pings then went to the new session.
TEST(LevelZero, AnEndThatClosesWithoutItsCarrierStillTellsTheRelay) {
  std::atomic<bool> refuse_data{false};
  std::atomic<bool> quiet{false};
  std::atomic<bool> entered{false};
  // Released before the cluster stops, however the test ends: the cluster is declared after it.
  struct Gate {
    std::promise<void> promise;
    std::shared_future<void> opened = promise.get_future().share();
    bool open = false;
    void release() {
      if (!std::exchange(open, true)) promise.set_value();
    }
    ~Gate() { release(); }
  };
  const auto tune = [&](NodeConfig& config) {
    config.dial_hook = [&](const net::Endpoint&, net::Lane lane) {
      return refuse_data && lane == net::Lane::data ? std::string("refused by the test") : std::string();
    };
    // Nothing of A's reaches the relay's queue toward B once the test starts: the relay's
    // own send toward B would find B's session gone, and end the circuit that way instead.
    config.relay_drop_hook = [&](uint64_t, bool, bool toward_b) { return quiet && toward_b; };
  };
  // A minute: no node gives up on an idle session or call before the relay's word arrives.
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, std::chrono::minutes(1), tune);
  Gate gate;
  // B holds the request, so the relay has nothing to send B once it has it. The handler
  // keeps its own share of the gate's state: it may still be leaving wait_for when the
  // gate is gone.
  cluster.held = [&entered, opened = gate.opened](const net::Message& request) {
    entered = true;
    (void)opened.wait_for(30s);
    return net::Handled::processed({net::message::ok, request.payload, {}});
  };
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto a_ends = data_ends(*cluster.a);
  const auto b_ends = data_ends(*cluster.b);
  auto call = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, held_data, net::Bytes(64 * 1024, 7), sched::FrameType::foreground, 60s);
  });
  ASSERT_TRUE(eventually([&] { return entered.load(); }));
  ASSERT_EQ(data_circuits(*cluster.hub), 1u);
  // B loses its DATA session to the hub and cannot dial another, then its end closes.
  quiet = true;
  refuse_data = true;
  const auto hub = cluster.hub->context().identity().id();
  cluster.b->close_route(hub, net::Lane::data, "severed by the test");
  cluster.b->close_route(cluster.a->context().identity().id(), net::Lane::data, "closed by the test");
  ASSERT_TRUE(eventually([&] { return data_ends(*cluster.b) <= b_ends; }));
  const auto state = [&] { return paths_of("a", *cluster.a) + paths_of("hub", *cluster.hub) + paths_of("b", *cluster.b); };
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0; }, 10s)) << state();
  EXPECT_TRUE(eventually([&] { return data_ends(*cluster.a) <= a_ends; }, 10s)) << state();
  EXPECT_EQ(cluster.hub->diagnostics().paths.relay_ends_lost, 0u) << "the relay found it by its own failed send, not by the end's close\n" << state();
  gate.release();
  const auto outcome = call.get();
  EXPECT_FALSE(outcome.reply);
}

namespace {
// A circuit A to B over the relay with one chunk of A's upload lost there, `forwarding`
// or on receipt: the first toward B from the 64th on (of 128), past the session's
// handshake and before the upload ends, however fast it runs. A chunk of B's answer is
// never the one: A's count would be exact without it. A's end then closes in order,
// its count exact, and the bounds are what end it.
std::string counters(Cluster& cluster) {
  std::string out;
  for (auto* node : {cluster.a.get(), cluster.hub.get(), cluster.b.get()}) {
    const auto paths = node->diagnostics().paths;
    out += "unknown=" + std::to_string(paths.closes_unknown) + " expired=" + std::to_string(paths.relay_closes_expired) +
           " finishes=" + std::to_string(paths.finishes_expired) + " ends=" + std::to_string(paths.ends) +
           " ends_lost=" + std::to_string(paths.relay_ends_lost) + " relays_made=" + std::to_string(paths.relays_made) +
           " punches_made=" + std::to_string(paths.punches_made) + " upgrades=" + std::to_string(paths.upgrades_made) +
           " relayed=" + std::to_string(paths.relayed_bytes) + " circuits=" + std::to_string(paths.circuits.size()) + "; ";
  }
  return out;
}

struct LostChunk {
  std::shared_ptr<std::atomic<bool>> armed = std::make_shared<std::atomic<bool>>(false);
  // The highest of A's chunks that has reached the relay.
  std::shared_ptr<std::atomic<int64_t>> highest = std::make_shared<std::atomic<int64_t>>(-1);
  // If set, every chunk toward A is lost at the relay from the lost chunk on, the session's
  // handshake long done: nothing B's node sends, a ping or an answer, reaches A's session, so
  // no failed write there can tell A's end that it closed.
  std::shared_ptr<std::atomic<bool>> mute_a = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<std::atomic<bool>> muted = std::make_shared<std::atomic<bool>>(false);
  // Last: its nodes' hooks hold the flags above, which must exist when it is made.
  Cluster cluster;
  explicit LostChunk(bool forwarding, std::chrono::milliseconds finish_wait = 300ms, std::chrono::milliseconds dead_after = 3s, bool moved_time = false)
      : cluster(
            true, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, dead_after,
            [this, forwarding, finish_wait](NodeConfig& c) {
              c.relay_finish_wait = finish_wait;
              if (c.relay)
                c.relay_drop_hook = [armed = armed, highest = highest, mute_a = mute_a, muted = muted, forwarding](uint64_t sequence, bool at, bool toward_b) {
                  if (!at && !toward_b && muted->load()) return true;
                  if (!at && toward_b) {
                    for (auto seen = highest->load(); static_cast<int64_t>(sequence) > seen && !highest->compare_exchange_weak(seen, sequence);) {
                    }
                  }
                  const bool lost = at == forwarding && toward_b && sequence >= 64 && armed->exchange(false);
                  if (lost && mute_a->load()) muted->store(true);
                  return lost;
                };
            },
            nullptr, moved_time) {}
};
}  // namespace

// The relay holds a counted close whose chunk never came, and after the bound lets it go
// as unknown: the far end closes and the circuit is gone.
TEST(LevelZero, ARelayLetsACountedCloseGoWhenItsChunksNeverCome) {
  LostChunk lost(false);
  auto& cluster = lost.cluster;
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  *lost.armed = true;
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(8 * 1024 * 1024, 7), sched::FrameType::foreground, 30s);
  });
  ASSERT_TRUE(eventually([&] { return !lost.armed->load(); }));
  // A closes its relayed session: its end drains in order and sends an exact count.
  cluster.a->close_route(cluster.b->context().identity().id(), net::Lane::data, "closed by the test");
  const auto ended = transfer.get();
  EXPECT_TRUE(eventually([&] { return cluster.hub->diagnostics().paths.relay_closes_expired == 1; }, 10s)) << counters(cluster) << ended.failure;
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0; }, 10s));
  EXPECT_TRUE(eventually([&] { return data_ends(*cluster.b) <= ends_before; }, 10s));
}

// The relay forwards a counted close but a chunk toward the far end is lost: the far end
// stops waiting for it after the bound, and leaves.
TEST(LevelZero, AFarEndStopsWaitingForAChunkThatNeverComes) {
  LostChunk lost(true);
  auto& cluster = lost.cluster;
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  *lost.armed = true;
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(8 * 1024 * 1024, 7), sched::FrameType::foreground, 30s);
  });
  ASSERT_TRUE(eventually([&] { return !lost.armed->load(); }));
  cluster.a->close_route(cluster.b->context().identity().id(), net::Lane::data, "closed by the test");
  const auto ended = transfer.get();
  EXPECT_TRUE(eventually([&] { return cluster.b->diagnostics().paths.finishes_expired == 1; }, 10s)) << counters(cluster) << ended.failure;
  EXPECT_TRUE(eventually([&] { return data_ends(*cluster.b) <= ends_before; }, 10s));
}

// Chunks that arrive while a credit is being written make an odd amount owing. Only its whole
// batches are paid and the rest stays owing, so an end that took 64 chunks has paid for 64.
TEST(LevelZero, CreditIsPaidInWholeBatches) {
  EXPECT_EQ(reach::relay_credit_due(0), 0u);
  EXPECT_EQ(reach::relay_credit_due(reach::relay_credit_batch - 1), 0u);
  EXPECT_EQ(reach::relay_credit_due(reach::relay_credit_batch), reach::relay_credit_batch);
  EXPECT_EQ(reach::relay_credit_due(reach::relay_credit_batch + 3), reach::relay_credit_batch);
  EXPECT_EQ(reach::relay_credit_due(3 * reach::relay_credit_batch - 1), 2 * reach::relay_credit_batch);
  EXPECT_EQ(reach::relay_window_chunks % reach::relay_credit_batch, 0u) << "a full window is whole batches";
}

// A's session closes only once A's end is held by its window: chunk 64 never reached B, so B
// paid for 64 and no more, and A has sent the 32 it may beyond them. An end that reads its
// session only while the window is open would never see the close; it must still close,
// with its count exact, and the bound on the node's time ends the circuit. Nothing comes
// back over the circuit to tell A's end, and the node's time moves only once the window
// holds and the session has closed, so no bound can pass before.
void closes_when_held_by_its_window(bool forwarding, size_t bytes = 8 * 1024 * 1024) {
  LostChunk lost(forwarding, 10min, std::chrono::hours(24 * 30), true);
  auto& cluster = lost.cluster;
  auto& time = *cluster.time;
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  *lost.mute_a = true;
  *lost.armed = true;
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(bytes, 7), sched::FrameType::foreground, 30s);
  });
  const int64_t last_in_window = 64 + static_cast<int64_t>(reach::relay_window_chunks) - 1;
  ASSERT_TRUE(eventually([&] { return lost.highest->load() == last_in_window; }, 20s)) << lost.highest->load() << " " << counters(cluster);
  cluster.a->close_route(cluster.b->context().identity().id(), net::Lane::data, "closed by the test");
  const auto ended = transfer.get();
  const auto expired = [&] { return cluster.hub->diagnostics().paths.relay_closes_expired + cluster.b->diagnostics().paths.finishes_expired; };
  EXPECT_EQ(expired(), 0u) << counters(cluster);
  EXPECT_TRUE(eventually([&] {
    time.move(10min);
    return expired() == 1;
  })) << counters(cluster)
      << ended.failure;
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0 && data_ends(*cluster.b) <= ends_before; })) << counters(cluster);
  EXPECT_EQ(lost.highest->load(), last_in_window) << "nothing past the window was sent";
}

TEST(LevelZero, AnEndHeldByItsWindowClosesWhenItsSessionDoesAtTheRelay) { closes_when_held_by_its_window(false); }

TEST(LevelZero, AnEndHeldByItsWindowClosesWhenItsSessionDoesAtTheFarEnd) { closes_when_held_by_its_window(true); }

// The session still has more than two windows of chunks to write when it closes: the end never
// reads as far as the close, and the bound on credit is what ends it.
TEST(LevelZero, AnEndHeldByItsWindowWithWindowsStillToReadEndsWithinTheBound) {
  const size_t windows_left = 3;
  closes_when_held_by_its_window(false, (64 + (1 + windows_left) * reach::relay_window_chunks) * reach::relay_chunk_bytes);
}

// Both bounds are the node's time, not the machine's: ten minutes of it pass as the test moves it.
// The nodes are never thought dead, or the circuit would end for that instead.
void expires_as_the_nodes_time_moves(bool forwarding) {
  LostChunk lost(forwarding, 10min, std::chrono::hours(24 * 30), true);
  auto& cluster = lost.cluster;
  auto& time = *cluster.time;
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  const auto peer = cluster.record(*cluster.b, *cluster.a);
  ASSERT_TRUE(peer.has_value());
  const auto ends_before = data_ends(*cluster.b);
  *lost.armed = true;
  auto transfer = std::async(std::launch::async, [&] {
    return cluster.a->context().routes().call_and_wait(*peer, echo_data, net::Bytes(8 * 1024 * 1024, 7), sched::FrameType::foreground, 30s);
  });
  ASSERT_TRUE(eventually([&] { return !lost.armed->load(); }));
  cluster.a->close_route(cluster.b->context().identity().id(), net::Lane::data, "closed by the test");
  const auto ended = transfer.get();
  const auto expired = [&] { return cluster.hub->diagnostics().paths.relay_closes_expired + cluster.b->diagnostics().paths.finishes_expired; };
  EXPECT_EQ(expired(), 0u) << counters(cluster);
  // Moved again and again: the close may still be on its way when time first moves.
  EXPECT_TRUE(eventually([&] {
    time.move(10min);
    return expired() == 1;
  })) << counters(cluster)
      << ended.failure;
  EXPECT_TRUE(eventually([&] { return data_circuits(*cluster.hub) == 0 && data_ends(*cluster.b) <= ends_before; })) << counters(cluster);
}

TEST(LevelZero, ARelaysBoundOnACountedCloseIsTheNodesTime) { expires_as_the_nodes_time_moves(false); }

TEST(LevelZero, AFarEndsBoundOnItsLastChunksIsTheNodesTime) { expires_as_the_nodes_time_moves(true); }

// A pair whose move up failed tries again when the interval has passed on the node's time, and
// not before.
TEST(LevelZero, TheNextMoveUpWaitsForTheNodesTime) {
  std::atomic<bool> blocked{true};
  const auto tune = [&](NodeConfig& config) {
    config.punch_window = 300ms;
    // Its own port: no punch there can be completed.
    config.punch_target_hook = [&](uint16_t local_port, const net::Endpoint& target) { return blocked ? net::Endpoint{"127.0.0.1", local_port} : target; };
  };
  Cluster cluster(true, PathClass::relay_only, PathClass::relay_only, 1h, 32, std::chrono::hours(24 * 30), tune, nullptr, true);
  auto& time = *cluster.time;
  ASSERT_TRUE(eventually([&] { return cluster.ready(); }));
  // Both lanes relayed first, so each sweep that tries, tries two.
  for (const bool data : {false, true}) ASSERT_TRUE(eventually([&] { return cluster.echo(*cluster.a, *cluster.b, data).reply.has_value(); }));
  const auto a = cluster.a->context().identity().id();
  const auto b = cluster.b->context().identity().id();
  auto& lower = a < b ? *cluster.a : *cluster.b;
  const auto& higher_id = a < b ? b : a;
  for (const auto lane : {net::Lane::control, net::Lane::data}) ASSERT_EQ(lower.context().nodes().path(higher_id, lane), net::Purpose::relayed);
  cluster.a->membership().set_path_class(PathClass::punchable);
  cluster.b->membership().set_path_class(PathClass::punchable);
  const auto tried = [&] { return lower.diagnostics().paths.upgrades_tried; };
  ASSERT_TRUE(eventually([&] { return tried() == 2; })) << tried();
  // Many sweeps, half the interval: none tries.
  for (int i = 0; i < 30; ++i) {
    time.move(1min);
    std::this_thread::sleep_for(20ms);
  }
  EXPECT_EQ(tried(), 2u);
  blocked = false;
  time.move(31min);
  EXPECT_TRUE(eventually([&] { return tried() == 4; })) << tried();
}

// A wait on the moved time posts to the cluster's context from the moving thread, so that thread must have
// ended before the context goes (hosted arm64 ASan: a wait fired into a freed context). What a pending
// timer's handler holds goes with the context; what a watcher holds goes with the clock.
TEST(LevelZero, TheMovedTimeEndsBeforeTheContextItsWaitsPostTo) {
  struct AtTheContextsEnd {
    std::weak_ptr<int> clocks;
    std::optional<bool>& clock_ended;
    ~AtTheContextsEnd() { clock_ended = clocks.expired(); }
  };
  std::optional<bool> clock_ended;
  {
    Cluster cluster(false, PathClass::relay_only, PathClass::relay_only, std::chrono::minutes(1), 32, std::chrono::hours(24 * 30), {}, nullptr, true);
    auto held = std::make_shared<int>(0);
    auto at_end = std::shared_ptr<AtTheContextsEnd>(new AtTheContextsEnd{held, clock_ended});
    ASSERT_NE(cluster.time->source()->watch([held = std::move(held)] {}), 0u);
    auto timer = std::make_shared<asio::steady_timer>(cluster.io.context, 1h);
    timer->async_wait([timer, at_end = std::move(at_end)](const boost::system::error_code&) {});
  }
  EXPECT_EQ(clock_ended, true) << "the clock was still moving when the context went";
}

TEST(Paths, NeedTheNodesTime) {
  Io io;
  const contract::SteadyTimeSource time;
  net::ClientOptions options;
  options.time = &time;
  options.log = std::make_shared<status::NullSink>();
  options.local = [] { return membership::NodeRecord{}; };
  net::Client client(io.context, options);
  try {
    Paths paths(io.context, {}, client, {}, {}, {});
    FAIL() << "taken";
  } catch (const std::invalid_argument& refused) {
    EXPECT_NE(std::string(refused.what()).find("PathsConfig::time"), std::string::npos) << refused.what();
  }
}

}  // namespace
}  // namespace dannan::reach
