//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The server over loopback TCP: the inventory's transport rows "session
// reaping; a cap on sessions not yet authenticated", "a probe lane that
// authenticates and closes", and "BBR, keepalive and no Nagle on every peer
// socket".

#include <gtest/gtest.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <fstream>
#include <future>
#include <thread>
#include <vector>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/net/server.h"
#include "dannan/test/fixtures/cluster_key.h"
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

// An io context on its own threads, and the Suite its sessions use.
struct Io {
  crypto::openssl::StandardSuite crypto;
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  Io() {
    for (int i = 0; i < 3; ++i) threads.emplace_back([this] { context.run(); });
  }
  ~Io() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

Credentials key_from(const Io& io, const std::string& secret) {
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << secret;
  return Credentials(io.crypto.suite(), test::load_cluster_key(dir.path() / "k"));
}

membership::NodeRecord record(const std::string& host) {
  membership::NodeRecord node;
  node.id = identity::NodeId::random();
  node.host = host;
  return node;
}

std::shared_ptr<const RouteTable> routes() { return std::make_shared<const RouteTable>(RouteTable::with_dannan_types()); }

ServerOptions options(const Credentials& key) {
  ServerOptions out;
  out.time = &real_time;
  out.log = std::make_shared<status::NullSink>();
  out.credentials = key;
  const auto self = record("127.0.0.1");
  out.local = [self] { return self; };
  out.routes = routes();
  out.handshake_timeout = 2s;
  return out;
}

// Dials the server on `lane` and returns the established session, or the
// reason the handshake failed.
struct Dialled {
  std::shared_ptr<Session> session;
  std::string refused;
};

Dialled dial(Io& io, uint16_t port, const Credentials& key, Lane lane = Lane::control,
             std::shared_ptr<status::LogSink> log = std::make_shared<status::NullSink>()) {
  asio::ip::tcp::socket tcp(io.context);
  tcp.connect({asio::ip::address_v4::loopback(), port});
  auto socket = std::make_shared<Session::Socket>(io.context, Session::Socket::protocol_type(AF_INET, SOCK_STREAM), tcp.release());
  std::promise<std::pair<std::exception_ptr, Established>> done;
  async_dial_handshake(*socket, key, record("127.0.0.2"), 65536, lane,
                       [&](std::exception_ptr error, Established established) { done.set_value({error, std::move(established)}); });
  auto [error, established] = done.get_future().get();
  if (error) {
    try {
      std::rethrow_exception(error);
    } catch (const std::exception& e) {
      return {nullptr, e.what()};
    }
  }
  SessionHandlers handlers;
  SessionOptions options;
  options.time = &real_time;
  options.log = std::move(log);
  auto session = Session::create(std::move(*socket), std::move(established), Role::dialler, routes(), std::move(handlers), options);
  session->start();
  return {session, {}};
}

CallOutcome call(Io& io, Session& session, MessageType type) {
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto future = done->get_future();
  const auto admitted =
      session.call(type, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  if (!admitted.refused.empty()) return {std::nullopt, admitted.refused, {}};
  if (future.wait_for(5s) != std::future_status::ready) return {std::nullopt, "timed out", {}};
  return future.get();
}

RequestHandler members_reply() {
  return [](const membership::NodeRecord&, FrameType, const Message& request) {
    return Handled::processed({request.type == message::members ? message::members_reply : message::ok, {}, {}});
  };
}

bool eventually(const std::function<bool()>& condition) {
  for (int spin = 0; spin < 1000; ++spin) {
    if (condition()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

// A server or a session given no log names the option; one that wants none is given a NullSink.
TEST(Server, NeedsALog) {
  Io io;
  auto without = options(key_from(io, "cluster"));
  without.log = nullptr;
  try {
    Server server(io.context, "127.0.0.1", 0, without, members_reply());
    FAIL() << "taken";
  } catch (const std::invalid_argument& refused) {
    EXPECT_NE(std::string(refused.what()).find("ServerOptions::log"), std::string::npos) << refused.what();
  }
}

TEST(Session, NeedsALog) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  try {
    (void)dial(io, server.bound_port(), key, Lane::control, nullptr);
    FAIL() << "taken";
  } catch (const std::invalid_argument& refused) {
    EXPECT_NE(std::string(refused.what()).find("SessionOptions::log"), std::string::npos) << refused.what();
  }
  server.stop();
}

TEST(Server, AnswersADialledSessionsCalls) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session) << dialled.refused;
  const auto outcome = call(io, *dialled.session, message::members);
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->type, message::members_reply);
  EXPECT_TRUE(eventually([&] { return server.sessions() == 1; }));
  dialled.session->close("done");
  server.stop();
}

// Finished sessions are reaped: the count follows them down.
TEST(Server, ReapsSessionsThatEnd) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  std::vector<std::shared_ptr<Session>> sessions;
  for (int i = 0; i < 3; ++i) {
    auto dialled = dial(io, server.bound_port(), key);
    ASSERT_TRUE(dialled.session);
    ASSERT_TRUE(call(io, *dialled.session, message::ping).reply);
    sessions.push_back(dialled.session);
  }
  EXPECT_TRUE(eventually([&] { return server.sessions() == 3; }));
  EXPECT_EQ(server.work_stats().sessions, 3u);
  for (auto& session : sessions) session->close("done");
  EXPECT_TRUE(eventually([&] { return server.sessions() == 0; }));
  EXPECT_EQ(server.work_stats().sessions, 0u);
  server.stop();
}

// A probe authenticates and is closed: it never becomes a session.
TEST(Server, AProbeAuthenticatesAndIsNeverASession) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  auto probe = dial(io, server.bound_port(), key, Lane::probe);
  ASSERT_TRUE(probe.session) << probe.refused;
  EXPECT_TRUE(eventually([&] { return !probe.session->usable(); }));
  EXPECT_EQ(server.sessions(), 0u);
  server.stop();
}

TEST(Server, RefusesAnotherClustersKey) {
  Io io;
  Server server(io.context, "127.0.0.1", 0, options(key_from(io, "ours")), members_reply());
  server.start();
  const auto dialled = dial(io, server.bound_port(), key_from(io, "theirs"));
  EXPECT_FALSE(dialled.session);
  EXPECT_EQ(server.sessions(), 0u);
  server.stop();
}

// Connections that have not authenticated are bounded: beyond the bound an
// idle one is closed at once; the bound frees as they go.
TEST(Server, BoundsUnauthenticatedConnections) {
  Io io;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.max_pre_auth = 8;
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  std::vector<int> idle;
  for (int i = 0; i < 16; ++i) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(server.bound_port());
    ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    idle.push_back(fd);
  }
  EXPECT_TRUE(eventually([&] { return server.pre_auth() == 8; }));
  size_t closed = 0;
  for (const int fd : idle) {
    pollfd poll_fd{fd, POLLIN, 0};
    if (::poll(&poll_fd, 1, 200) > 0) {
      uint8_t byte;
      if (::recv(fd, &byte, 1, MSG_DONTWAIT) <= 0) ++closed;
    }
  }
  EXPECT_EQ(closed, 8u);
  for (const int fd : idle) ::close(fd);
  EXPECT_TRUE(eventually([&] { return server.pre_auth() == 0; }));
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session);
  EXPECT_TRUE(call(io, *dialled.session, message::ping).reply);
  dialled.session->close("done");
  server.stop();
}

// A connection that never completes its handshake is closed at the timeout.
TEST(Server, ClosesAHandshakeThatNeverCompletes) {
  Io io;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.handshake_timeout = 200ms;
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(server.bound_port());
  ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
  pollfd poll_fd{fd, POLLIN, 0};
  ASSERT_GT(::poll(&poll_fd, 1, 3000), 0);
  uint8_t byte;
  EXPECT_LE(::recv(fd, &byte, 1, 0), 0);
  ::close(fd);
  EXPECT_TRUE(eventually([&] { return server.pre_auth() == 0; }));
  server.stop();
}

// Keepalive probing at 60 s keeps a NAT mapping warm; no Nagle delay.
TEST(PeerSocket, KeepsAliveAtSixtySecondsWithoutNagle) {
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(io, {asio::ip::address_v4::loopback(), 0});
  asio::ip::tcp::socket dialled(io);
  dialled.connect(acceptor.local_endpoint());
  auto accepted = acceptor.accept();
  for (auto* socket : {&dialled, &accepted}) {
    const int fd = socket->native_handle();
    (void)peer_socket_options(fd);
    int value = 0;
    socklen_t length = sizeof(value);
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &value, &length), 0);
    EXPECT_NE(value, 0);
    ASSERT_EQ(::getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &value, &length), 0);
    EXPECT_NE(value, 0);
#ifdef TCP_KEEPIDLE
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &value, &length), 0);
#else
    ASSERT_EQ(::getsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &value, &length), 0);
#endif
    EXPECT_EQ(value, 60);
  }
}

// The options are the caller's (0.13.0, the audit): Nagle and keepalive may be left on or off, the
// keepalive's timings set, and no congestion control asked for.
TEST(PeerSocket, TheCallersOptionsAreApplied) {
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(io, {asio::ip::address_v4::loopback(), 0});
  asio::ip::tcp::socket dialled(io);
  dialled.connect(acceptor.local_endpoint());
  auto accepted = acceptor.accept();
  const auto read = [](int fd, int level, int name) {
    int value = -1;
    socklen_t length = sizeof(value);
    EXPECT_EQ(::getsockopt(fd, level, name, &value, &length), 0);
    return value;
  };
  PeerSocketOptions tuned;
  tuned.keepalive_idle = std::chrono::seconds(7);
  tuned.keepalive_interval = std::chrono::seconds(3);
  tuned.keepalive_count = 9;
  tuned.congestion_control.clear();
  const int fd = dialled.native_handle();
  const auto untuned = peer_socket_options(fd, tuned);
  EXPECT_FALSE(untuned.congestion_control);
  EXPECT_EQ(untuned.error, 0) << "none was asked for";
#ifdef TCP_KEEPIDLE
  EXPECT_EQ(read(fd, IPPROTO_TCP, TCP_KEEPIDLE), 7);
#else
  EXPECT_EQ(read(fd, IPPROTO_TCP, TCP_KEEPALIVE), 7);
#endif
  EXPECT_EQ(read(fd, IPPROTO_TCP, TCP_KEEPINTVL), 3);
  EXPECT_EQ(read(fd, IPPROTO_TCP, TCP_KEEPCNT), 9);
  PeerSocketOptions off;
  off.no_delay = false;
  off.keepalive = false;
  const int other = accepted.native_handle();
  (void)peer_socket_options(other, off);
  EXPECT_EQ(read(other, IPPROTO_TCP, TCP_NODELAY), 0);
  EXPECT_EQ(read(other, SOL_SOCKET, SO_KEEPALIVE), 0);
}

// A hello whose whole range lies above ours is closed without a word: nothing tells
// a stranger what we speak.
TEST(Server, ClosesAHelloOfAnotherVersionUnanswered) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), [](const membership::NodeRecord&, FrameType, const Message&) { return Handled::processed(); });
  server.start();
  ClientHandshake hello(key, record("127.0.0.1"), 65536, Lane::control);
  auto blob = hello.hello_blob();
  // The blob's length, the hello's length, then its version range.
  blob[8] = 0;
  blob[9] = 9;
  blob[10] = 0;
  blob[11] = 9;
  asio::ip::tcp::socket tcp(io.context);
  tcp.connect({asio::ip::address_v4::loopback(), server.bound_port()});
  asio::write(tcp, asio::buffer(blob));
  std::array<uint8_t, 16> answer{};
  boost::system::error_code error;
  const auto got = tcp.read_some(asio::buffer(answer), error);
  EXPECT_EQ(got, 0u);
  EXPECT_TRUE(error);
  EXPECT_EQ(server.sessions(), 0u);
  server.stop();
}

// Where this process may choose the congestion control, both ends carry bbr and the
// call says so. Only Linux has the choice: elsewhere there is nothing to assert.
TEST(PeerSocket, ChoosesBbrWhereOffered) {
#ifdef TCP_CONGESTION
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(io, {asio::ip::address_v4::loopback(), 0});
  asio::ip::tcp::socket dialled(io);
  dialled.connect(acceptor.local_endpoint());
  auto accepted = acceptor.accept();
  const int plain = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(plain, 0);
  static constexpr char bbr[] = "bbr";
  const bool offered = ::setsockopt(plain, IPPROTO_TCP, TCP_CONGESTION, bbr, sizeof(bbr) - 1) == 0;
  ::close(plain);
  for (auto* socket : {&dialled, &accepted}) {
    const auto applied = peer_socket_options(socket->native_handle());
    EXPECT_EQ(applied.congestion_control, offered);
    EXPECT_EQ(applied.error == 0, offered);
    if (!offered) continue;
    char chosen[16] = {};
    socklen_t length = sizeof(chosen);
    ASSERT_EQ(::getsockopt(socket->native_handle(), IPPROTO_TCP, TCP_CONGESTION, chosen, &length), 0);
    EXPECT_STREQ(chosen, "bbr");
  }
#else
  GTEST_SKIP() << "no choice of congestion control here";
#endif
}

// One that is not there is named to the caller with its reason, and logged by nobody here.
TEST(PeerSocket, ACongestionControlItCannotHaveIsToldToTheCaller) {
#ifdef TCP_CONGESTION
  asio::io_context io;
  asio::ip::tcp::socket socket(io, asio::ip::tcp::v4());
  PeerSocketOptions options;
  options.congestion_control = "no-such-one";
  const auto applied = peer_socket_options(socket.native_handle(), options);
  EXPECT_FALSE(applied.congestion_control);
  EXPECT_EQ(applied.error, ENOENT);
#else
  GTEST_SKIP() << "no choice of congestion control here";
#endif
}

// Each server in a process warns in its own log, once, however many peers come: the warning had
// been one for the process, so a second node never said it.
TEST(Server, EachWarnsOnceOfACongestionControlItCannotHave) {
#ifdef TCP_CONGESTION
  Io io;
  const auto key = key_from(io, "cluster");
  for (int node = 0; node < 2; ++node) {
    SCOPED_TRACE("server " + std::to_string(node));
    const auto log = std::make_shared<test::RecordingSink>();
    auto opts = options(key);
    opts.log = log;
    opts.socket.congestion_control = "no-such-one";
    Server server(io.context, "127.0.0.1", 0, opts, members_reply());
    server.start();
    for (int peer = 0; peer < 2; ++peer) {
      const auto dialled = dial(io, server.bound_port(), key);
      ASSERT_TRUE(dialled.session) << dialled.refused;
      dialled.session->close("done");
    }
    EXPECT_EQ(log->count(status::LogLevel::warn, congestion_control_unavailable(ENOENT, "no-such-one")), 1u);
    server.stop();
  }
#else
  GTEST_SKIP() << "no choice of congestion control here";
#endif
}

// A connection reset the moment it lands costs the listener nothing: Macha's
// loop catches around each connection's setup, and this must too.
TEST(Server, ConnectionsResetAsTheyLandDoNotStopTheListener) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  for (int i = 0; i < 200; ++i) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(server.bound_port());
    ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    const linger reset{1, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
    ::close(fd);
  }
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session) << dialled.refused;
  EXPECT_TRUE(call(io, *dialled.session, message::ping).reply);
  dialled.session->close("done");
  server.stop();
}

// Out of descriptors, the listener waits between attempts rather than spinning
// an io thread, and takes connections again once they free.
TEST(Server, OutOfDescriptorsItPausesAndRecovers) {
  Io io;
  const auto key = key_from(io, "cluster");
  Server server(io.context, "127.0.0.1", 0, options(key), members_reply());
  server.start();
  const int waiting = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(waiting, 0);
  // Every descriptor below the limit taken, so the next accept has none.
  rlimit before{};
  ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
  std::vector<int> held;
  rlimit tight = before;
  const int top = ::dup(waiting);
  held.push_back(top);
  tight.rlim_cur = static_cast<rlim_t>(top) + 1;
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &tight), 0);
  for (int fd = ::dup(waiting); fd >= 0; fd = ::dup(waiting)) held.push_back(fd);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(server.bound_port());
  ASSERT_EQ(::connect(waiting, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
  const auto cpu = [] {
    rusage used{};
    ::getrusage(RUSAGE_SELF, &used);
    return used.ru_utime.tv_sec * 1000000LL + used.ru_utime.tv_usec + used.ru_stime.tv_sec * 1000000LL + used.ru_stime.tv_usec;
  };
  const auto start = cpu();
  std::this_thread::sleep_for(500ms);
  const auto spent = cpu() - start;
  for (const int fd : held) ::close(fd);
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);
  EXPECT_LT(spent, 250000) << "microseconds of CPU in half a second";
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session) << dialled.refused;
  EXPECT_TRUE(call(io, *dialled.session, message::ping).reply);
  dialled.session->close("done");
  ::close(waiting);
  server.stop();
}

// A throw while admitting costs that connection and nothing else: the next is
// taken, and stop() does not wait on what the throw skipped.
TEST(Server, AThrowInAdmittingClosesThatConnectionAndTheListenerGoesOn) {
  Io io;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  std::atomic<int> throws{3};
  opts.admit_hook = [&] {
    if (throws.fetch_sub(1) > 0) throw std::runtime_error("admitting broke");
  };
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  for (int i = 0; i < 3; ++i) EXPECT_FALSE(dial(io, server.bound_port(), key).session);
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session) << dialled.refused;
  EXPECT_TRUE(call(io, *dialled.session, message::ping).reply);
  dialled.session->close("done");
  server.stop();
}

// The server's waits on its own time (0.16.0): a handshake's bound and the pause after a failed
// accept are waits on ServerOptions::time, ten minutes long, which only a step of that time
// ends, and stop() ends on a clock that never moves.

// A TCP connection to the server that says nothing.
int connect_silent(uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  if (fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

// An accept fault that fails the next accept only, as running out of descriptors would.
std::function<boost::system::error_code()> fail_next_accept(std::shared_ptr<std::atomic<bool>> armed) {
  return [armed] { return armed->exchange(false) ? boost::system::error_code(EMFILE, boost::system::system_category()) : boost::system::error_code(); };
}

// Whether `fd` is closed by its peer within `within` of real time.
bool closed_within(int fd, std::chrono::milliseconds within) {
  pollfd poll_fd{fd, POLLIN, 0};
  if (::poll(&poll_fd, 1, static_cast<int>(within.count())) <= 0) return false;
  uint8_t byte;
  return ::recv(fd, &byte, 1, 0) <= 0;
}

TEST(ServerWaits, AHandshakesBoundEndsOnTheStepOfItsTime) {
  Io io;
  test::SteppedTime time;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.time = &time;
  opts.handshake_timeout = 10min;
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  const auto watched = time.watched();
  const int fd = connect_silent(server.bound_port());
  ASSERT_GE(fd, 0);
  // The bound is taken and watched before the step, so the step is past it.
  ASSERT_TRUE(time.await_watched(watched + 1, 30s)) << "the handshake's bound is not a wait on the server's time";
  EXPECT_FALSE(closed_within(fd, 0ms)) << "closed before its bound";
  time.advance(10min);
  EXPECT_TRUE(closed_within(fd, 30s)) << "the step of the bound did not end the handshake";
  ::close(fd);
  server.stop();
}

TEST(ServerWaits, StopEndsAHandshakeOnAClockThatNeverMoves) {
  Io io;
  test::SteppedTime time;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.time = &time;
  opts.handshake_timeout = 10min;
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  const auto watched = time.watched();
  const int fd = connect_silent(server.bound_port());
  ASSERT_GE(fd, 0);
  ASSERT_TRUE(time.await_watched(watched + 1, 30s)) << "the handshake's bound is not a wait on the server's time";
  auto stopping = std::async(std::launch::async, [&] { server.stop(); });
  const auto stopped = stopping.wait_for(30s);
  EXPECT_EQ(stopped, std::future_status::ready) << "stop() waited on the handshake's bound";
  // The clock moves only when stop() could not end the wait alone, so the test still ends.
  if (stopped != std::future_status::ready) time.advance(1h);
  stopping.wait();
  EXPECT_TRUE(closed_within(fd, 30s));
  EXPECT_EQ(time.watchers(), 0u) << "a handshake's wait was left watching the clock";
  ::close(fd);
}

// The peer's record may have been made as early as its connection was taken, however long the
// handshake then was: the session says that time, not the one it was done at.
TEST(ServerWaits, ASessionSaysWhenItsConnectionWasTaken) {
  Io io;
  test::SteppedTime time;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.time = &time;
  opts.handshake_timeout = 10min;
  std::promise<std::optional<contract::TimePoint>> began;
  Server server(io.context, "127.0.0.1", 0, opts, members_reply(),
                [&](const std::shared_ptr<Session>& session) { began.set_value(session->established().began); });
  server.start();
  const auto taken = time.now();
  const auto watched = time.watched();
  asio::ip::tcp::socket tcp(io.context);
  tcp.connect({asio::ip::address_v4::loopback(), server.bound_port()});
  ASSERT_TRUE(time.await_watched(watched + 1, 30s)) << "the connection was not taken";
  time.advance(1min);
  auto socket = std::make_shared<Session::Socket>(io.context, Session::Socket::protocol_type(AF_INET, SOCK_STREAM), tcp.release());
  async_dial_handshake(*socket, key, record("127.0.0.2"), 65536, Lane::control, [socket](std::exception_ptr, const Established&) {});
  auto said = began.get_future();
  const auto done = said.wait_for(30s);
  EXPECT_EQ(done, std::future_status::ready);
  if (done == std::future_status::ready) {
    EXPECT_EQ(said.get(), taken);
  }
  server.stop();
}

TEST(ServerWaits, AnAcceptPauseEndsOnTheStepOfItsTime) {
  Io io;
  test::SteppedTime time;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.time = &time;
  opts.accept_pause = 10min;
  const auto armed = std::make_shared<std::atomic<bool>>(true);
  opts.accept_fault = fail_next_accept(armed);
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  const auto watched = time.watched();
  const int waiting = connect_silent(server.bound_port());
  ASSERT_GE(waiting, 0);
  // The accept failed, so nothing was admitted: the one wait is the pause's, not a handshake's bound.
  ASSERT_TRUE(time.await_watched(watched + 1, 30s)) << "the pause after a failed accept is not a wait on the server's time";
  EXPECT_EQ(server.pre_auth(), 0u) << "the wait seen is a handshake's, not the pause's";
  EXPECT_FALSE(armed->load()) << "the fault was never asked";
  EXPECT_TRUE(closed_within(waiting, 30s)) << "the connection whose accept failed was kept";
  time.advance(10min);
  // Accepting again after the step: a dial is taken (the connection the fault failed was closed).
  auto dialled = dial(io, server.bound_port(), key);
  ASSERT_TRUE(dialled.session) << dialled.refused;
  EXPECT_TRUE(call(io, *dialled.session, message::ping).reply);
  dialled.session->close("done");
  ::close(waiting);
  server.stop();
}

TEST(ServerWaits, StopEndsAnAcceptPauseOnAClockThatNeverMoves) {
  Io io;
  test::SteppedTime time;
  const auto key = key_from(io, "cluster");
  auto opts = options(key);
  opts.time = &time;
  opts.accept_pause = 10min;
  const auto armed = std::make_shared<std::atomic<bool>>(true);
  opts.accept_fault = fail_next_accept(armed);
  Server server(io.context, "127.0.0.1", 0, opts, members_reply());
  server.start();
  const auto watched = time.watched();
  const int waiting = connect_silent(server.bound_port());
  ASSERT_GE(waiting, 0);
  // The accept failed, so nothing was admitted: the one wait is the pause's, not a handshake's bound.
  ASSERT_TRUE(time.await_watched(watched + 1, 30s)) << "the pause after a failed accept is not a wait on the server's time";
  EXPECT_EQ(server.pre_auth(), 0u) << "the wait seen is a handshake's, not the pause's";
  EXPECT_FALSE(armed->load()) << "the fault was never asked";
  auto stopping = std::async(std::launch::async, [&] { server.stop(); });
  const auto stopped = stopping.wait_for(30s);
  EXPECT_EQ(stopped, std::future_status::ready) << "stop() waited on the accept's pause";
  // The clock moves only when stop() could not end the wait alone, so the test still ends.
  if (stopped != std::future_status::ready) time.advance(1h);
  stopping.wait();
  EXPECT_EQ(time.watchers(), 0u) << "the pause was left watching the clock";
  ::close(waiting);
}

}  // namespace
}  // namespace dannan::net
