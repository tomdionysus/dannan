//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// HTTP/1.1 Upgrade (0.15.0, RFC 9110 7.8 and 15.2.2; Ilmarinen's request of 2026-12-07): the server's
// 101 and every refusal, the bytes after the head, the stream's reads, writes, deadlines and ends,
// what a server and a client do with an upgraded connection as they stop, and the client's side of
// each. Far ends are plain sockets or in-memory links written to by hand, except where the client and
// the server are tested against each other.

#include <gtest/gtest.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/http/client.h"
#include "dannan/http/server.h"
#include "dannan/http/upgrade.h"
#include "dannan/identity/certificate.h"
#include "dannan/identity/signing.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/listener.h"
#include "dannan/listen/memory.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "dannan/test/fixtures/tls_tuning.h"

namespace {
// Where a test does not step time, it waits on real time.
const dannan::contract::SteadyTimeSource real_time;
dannan::crypto::openssl::SystemEntropy real_entropy;
dannan::storage::PosixFileSystem real_files;
}  // namespace

namespace dannan::http {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;
using contract::Fault;

using Upgraded = contract::Outcome<std::shared_ptr<UpgradedStream>>;
using Bytes = contract::Outcome<std::string>;
using Done = contract::Outcome<>;

constexpr auto long_enough = 10s;

struct Io {
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  Io() {
    for (int i = 0; i < 2; ++i) threads.emplace_back([this] { context.run(); });
  }
  ~Io() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

listen::ListenerConfig plain() {
  listen::ListenerConfig config;
  config.name = "web";
  config.host = "127.0.0.1";
  return config;
}

// A server on the test's own context, declared before whatever may hold one of its streams: a stream
// is let go before its context.
struct Served {
  Io& io;
  listen::StreamListener listener;
  std::unique_ptr<Server> server;
  Served(Io& on, Router router, ServerOptions options = {}, listen::ListenerConfig config = plain())
      : io(on), listener(io.context, std::move(config), options.time ? options.time : &real_time) {
    if (!options.time) options.time = &real_time;
    server = std::make_unique<Server>(io.context.get_executor(), std::move(options), std::move(router), nullptr,
                                      status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
  }
  ~Served() {
    EXPECT_TRUE(stop());
    listener.stop();
  }
  // Whether every connection finished.
  bool stop() {
    auto stopped = std::make_shared<std::promise<void>>();
    server->stop([stopped] { stopped->set_value(); });
    return stopped->get_future().wait_for(long_enough) == std::future_status::ready;
  }
  uint16_t port() const { return listener.port(); }
};

// The answer of an asynchronous call, waited for here.
template <typename T>
struct Told {
  std::shared_ptr<std::promise<T>> promise = std::make_shared<std::promise<T>>();
  std::shared_future<T> future = promise->get_future().share();
  std::function<void(T)> done() const {
    return [promise = promise](T value) { promise->set_value(std::move(value)); };
  }
  bool ready() const { return future.wait_for(0s) == std::future_status::ready; }
  T get() const {
    if (future.wait_for(long_enough) != std::future_status::ready) {
      ADD_FAILURE() << "never told";
      return T::failure(Fault::failed, "never told");
    }
    return future.get();
  }
  // Told once `time` has been stepped far enough: a wait may be armed after the first step.
  T get(test::SteppedTime& time, std::chrono::milliseconds step) const {
    for (int i = 0; i < 2000 && future.wait_for(5ms) != std::future_status::ready; ++i) time.advance(step);
    return get();
  }
};

Told<Bytes> read(UpgradedStream& stream, size_t max = 100, std::chrono::milliseconds deadline = long_enough) {
  Told<Bytes> told;
  stream.read(max, deadline, told.done());
  return told;
}

Told<Done> write(UpgradedStream& stream, std::string bytes, std::chrono::milliseconds deadline = long_enough) {
  Told<Done> told;
  stream.write(std::move(bytes), deadline, told.done());
  return told;
}

// Reads until `size` bytes have come, or a read fails.
std::string read_exactly(UpgradedStream& stream, size_t size) {
  std::string out;
  while (out.size() < size) {
    const auto got = read(stream, size - out.size()).get();
    if (!got.ok() || got.value.empty()) {
      ADD_FAILURE() << "ended after " << out.size() << " bytes: " << got.message;
      break;
    }
    out += got.value;
  }
  return out;
}

// A route that changes protocol at once, as `protocol`, and says what came of it.
Handler changing(Told<Upgraded> told, asio::any_io_executor executor, std::string protocol = "echo", Headers headers = {}) {
  return [told, executor, protocol, headers](std::shared_ptr<Exchange> exchange) { exchange->upgrade(protocol, headers, executor, told.done()); };
}

// A client connection, written to by hand.
struct Peer {
  asio::io_context io;
  tcp::socket socket{io};
  std::string buffer;
  explicit Peer(uint16_t port) { socket.connect({asio::ip::make_address("127.0.0.1"), port}); }
  void send(std::string_view text) { asio::write(socket, asio::buffer(text)); }
  // The next head, its blank line included.
  std::string head() {
    const auto size = asio::read_until(socket, asio::dynamic_buffer(buffer), "\r\n\r\n");
    return take(size);
  }
  std::string exactly(size_t size) {
    if (buffer.size() < size) asio::read(socket, asio::dynamic_buffer(buffer), asio::transfer_exactly(size - buffer.size()));
    return take(size);
  }
  // Everything until the server ends the connection.
  std::string rest() {
    boost::system::error_code error;
    asio::read(socket, asio::dynamic_buffer(buffer), error);
    return take(buffer.size());
  }

 private:
  std::string take(size_t size) {
    auto out = buffer.substr(0, size);
    buffer.erase(0, size);
    return out;
  }
};

std::string asking(const std::string& more = "Connection: Upgrade\r\nUpgrade: echo\r\n", const std::string& first = "GET /up HTTP/1.1") {
  return first + "\r\nHost: x\r\n" + more + "\r\n";
}

bool has(const std::string& head, std::string_view line) { return head.find(std::string(line) + "\r\n") != std::string::npos; }

// A server whose /up changes protocol, a client that asked it to, and the stream.
struct Changed {
  Io io;
  Told<Upgraded> told;
  std::unique_ptr<Served> served;
  std::unique_ptr<Peer> peer;
  std::shared_ptr<UpgradedStream> stream;
  explicit Changed(ServerOptions options = {}, const std::string& after = {}, RouteOptions route = {}) {
    Router router;
    router.add(Verb::get, "/up", changing(told, io.context.get_executor()), route);
    served = std::make_unique<Served>(io, std::move(router), std::move(options));
    peer = std::make_unique<Peer>(served->port());
    peer->send(asking() + after);
    const auto out = told.get();
    EXPECT_TRUE(out.ok()) << out.message;
    stream = out.value;
    EXPECT_TRUE(peer->head().starts_with("HTTP/1.1 101 "));
  }
};

ServerOptions stepped(const test::SteppedTime& time) {
  ServerOptions options;
  options.time = &time;
  return options;
}

// The same over an in-memory link that holds `capacity` bytes each way, so a write waits for its
// reader every time.
struct Narrow {
  Io io;
  // Shared with the route, so that the test can let go of everything that holds the stream.
  std::shared_ptr<Told<Upgraded>> told = std::make_shared<Told<Upgraded>>();
  std::unique_ptr<Served> served;
  std::unique_ptr<listen::Carrier> peer;
  std::weak_ptr<listen::MemoryLink> link;
  std::shared_ptr<UpgradedStream> stream;
  explicit Narrow(ServerOptions options = {}, size_t capacity = 10) {
    Router router;
    router.add(Verb::get, "/up", [told = told, executor = io.context.get_executor()](std::shared_ptr<Exchange> exchange) {
      exchange->upgrade("echo", {}, executor, told->done());
    });
    served = std::make_unique<Served>(io, std::move(router), std::move(options));
    listen::MemoryOptions narrow;
    narrow.capacity = capacity;
    auto injected = served->listener.inject(served->io.context.get_executor(), narrow);
    link = injected.link;
    peer = std::move(injected.client);
    const auto request = asking();
    std::promise<void> sent;
    asio::async_write(*peer, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
    sent.get_future().wait();
    std::string head;
    std::promise<void> answered;
    asio::async_read_until(*peer, asio::dynamic_buffer(head), "\r\n\r\n", [&answered](boost::system::error_code, size_t) { answered.set_value(); });
    answered.get_future().wait();
    EXPECT_TRUE(head.starts_with("HTTP/1.1 101 ")) << head;
    const auto out = told->get();
    EXPECT_TRUE(out.ok()) << out.message;
    stream = out.value;
  }
  // Everything the server sends until it ends the connection.
  std::string rest() {
    auto text = std::make_shared<std::string>();
    auto all = std::make_shared<std::promise<void>>();
    auto ended = all->get_future();
    asio::async_read(*peer, asio::dynamic_buffer(*text), [text, all](boost::system::error_code, size_t) { all->set_value(); });
    if (ended.wait_for(long_enough) != std::future_status::ready) {
      ADD_FAILURE() << "the connection never ended";
      return {};
    }
    return *text;
  }
};

// --- The server's answer -----------------------------------------------------

TEST(HttpUpgrade, TheServerAnswers101NamingTheProtocolAndTheBytesGoBothWays) {
  Io io;
  Told<Upgraded> told;
  Headers more;
  more.set("X-Session", "7");
  more.set(bhttp::field::connection, "close");
  more.set(bhttp::field::content_length, "0");
  more.set(bhttp::field::transfer_encoding, "chunked");
  Router router;
  router.add(Verb::get, "/up", changing(told, io.context.get_executor(), "echo", more));
  ServerOptions options;
  options.default_headers.set(bhttp::field::server, "test");
  Served served(io, std::move(router), std::move(options));
  Peer peer(served.port());
  peer.send(asking());
  const auto head = peer.head();
  EXPECT_TRUE(head.starts_with("HTTP/1.1 101 Switching Protocols\r\n")) << head;
  EXPECT_TRUE(has(head, "Upgrade: echo")) << head;
  // The caller's own Connection does not stand: the 101 must say what it does.
  EXPECT_TRUE(has(head, "Connection: Upgrade")) << head;
  EXPECT_EQ(head.find("close"), std::string::npos) << head;
  EXPECT_TRUE(has(head, "X-Session: 7")) << head;
  EXPECT_TRUE(has(head, "Server: test")) << head;
  // RFC 9110 8.6: no Content-Length on a 1xx; nor is it chunked.
  EXPECT_EQ(head.find("Content-Length"), std::string::npos) << head;
  EXPECT_EQ(head.find("Transfer-Encoding"), std::string::npos) << head;
  const auto out = told.get();
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value->protocol(), "echo");
  peer.send("ping");
  EXPECT_EQ(read_exactly(*out.value, 4), "ping");
  EXPECT_TRUE(write(*out.value, "pong").get().ok());
  EXPECT_EQ(peer.exactly(4), "pong");
}

TEST(HttpUpgrade, AProtocolIsMatchedWhateverItsCaseAndWhereverItIsListed) {
  Io io;
  for (const auto* fields : {"Connection: keep-alive, upgrade\r\nUpgrade: h2c, ECHO\r\n", "Connection: UPGRADE\r\nUpgrade: h2c\r\nUpgrade: Echo\r\n",
                             "Connection: keep-alive\r\nConnection: Upgrade\r\nUpgrade: h2c ,\techo , x/1\r\n"}) {
    Told<Upgraded> told;
    Router router;
    router.add(Verb::get, "/up", changing(told, io.context.get_executor()));
    Served served(io, std::move(router));
    Peer peer(served.port());
    peer.send(asking(fields));
    EXPECT_TRUE(has(peer.head(), "Upgrade: echo")) << fields;
    EXPECT_TRUE(told.get().ok()) << fields;
  }
}

// What upgrade() told a handler that then answers 200, and the answer.
struct Refused {
  Upgraded told;
  bool changed = false;
  std::string head;
};
Refused refused(const std::string& request, const std::string& protocol = "echo") {
  Io io;
  Told<Upgraded> told;
  const auto handler = [told, protocol, executor = asio::any_io_executor(io.context.get_executor())](std::shared_ptr<Exchange> exchange) {
    exchange->upgrade(protocol, {}, executor, [told, exchange](Upgraded out) {
      const bool ok = out.ok();
      told.promise->set_value(std::move(out));
      if (ok) return;
      Response response;
      response.body = "as it was";
      exchange->respond(std::move(response));
    });
  };
  Router router;
  router.add(Verb::get, "/up", handler);
  router.add(Verb::post, "/up", handler);
  Served served(io, std::move(router));
  Peer peer(served.port());
  peer.send(request);
  Refused out;
  out.head = peer.head();
  out.told = told.get();
  if (!out.told.ok()) {
    EXPECT_EQ(peer.exactly(9), "as it was");
  }
  // A stream given after all does not leave here: its server ends with this call.
  out.changed = out.told.value != nullptr;
  out.told.value.reset();
  return out;
}

TEST(HttpUpgrade, ARefusalLeavesTheExchangeToBeAnswered) {
  struct Case {
    const char* what;
    std::string request;
    std::string protocol;
    Fault fault;
  };
  const std::vector<Case> cases{
      {"a protocol the client did not offer", asking(), "chat", Fault::invalid},
      {"a name that is part of one offered", asking("Connection: Upgrade\r\nUpgrade: echo/2\r\n"), "echo", Fault::invalid},
      {"no protocol named", asking(), "", Fault::invalid},
      {"no protocol named, and an empty one offered", asking("Connection: Upgrade\r\nUpgrade: echo,,\r\n"), "", Fault::invalid},
      {"no Upgrade field", asking("Connection: Upgrade\r\n"), "echo", Fault::invalid},
      {"no Connection field", asking("Upgrade: echo\r\n"), "echo", Fault::invalid},
      {"a Connection that does not say Upgrade", asking("Connection: keep-alive\r\nUpgrade: echo\r\n"), "echo", Fault::invalid},
      // RFC 9110 7.8: a server must ignore an Upgrade received in an HTTP/1.0 request.
      {"HTTP/1.0", asking("Connection: Upgrade\r\nUpgrade: echo\r\n", "GET /up HTTP/1.0"), "echo", Fault::invalid},
      {"a body not read yet", asking("Connection: Upgrade\r\nUpgrade: echo\r\nContent-Length: 4\r\n", "POST /up HTTP/1.1") + "body", "echo", Fault::refused},
  };
  for (const auto& each : cases) {
    SCOPED_TRACE(each.what);
    const auto got = refused(each.request, each.protocol);
    EXPECT_EQ(got.told.fault, each.fault) << got.told.message;
    EXPECT_FALSE(got.told.message.empty());
    EXPECT_FALSE(got.changed);
    EXPECT_NE(got.head.find(" 200 "), std::string::npos) << got.head;
  }
}

TEST(HttpUpgrade, AnExchangeAnsweredOrChangedAlreadyIsRefused) {
  Io io;
  Told<Upgraded> answered;
  Told<Upgraded> first;
  Told<Upgraded> second;
  Router router;
  router.add(Verb::get, "/answered", [&](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    exchange->upgrade("echo", {}, io.context.get_executor(), answered.done());
  });
  router.add(Verb::get, "/twice", [&](std::shared_ptr<Exchange> exchange) {
    exchange->upgrade("echo", {}, io.context.get_executor(), first.done());
    exchange->upgrade("echo", {}, io.context.get_executor(), second.done());
    // Nothing follows a 101 but the new protocol.
    exchange->respond({});
  });
  Served served(io, std::move(router));
  Peer peer(served.port());
  peer.send(asking("Connection: Upgrade\r\nUpgrade: echo\r\n", "GET /answered HTTP/1.1"));
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 200 "));
  EXPECT_EQ(answered.get().fault, Fault::refused);
  Peer twice(served.port());
  twice.send(asking("Connection: Upgrade\r\nUpgrade: echo\r\n", "GET /twice HTTP/1.1"));
  EXPECT_TRUE(twice.head().starts_with("HTTP/1.1 101 "));
  ASSERT_TRUE(first.get().ok());
  EXPECT_EQ(second.get().fault, Fault::refused);
  EXPECT_TRUE(write(*first.get().value, "new").get().ok());
  EXPECT_EQ(twice.exactly(3), "new");
}

TEST(HttpUpgrade, AChangeAfterTheBodyHandsOverWhatFollowsIt) {
  Io io;
  Told<Upgraded> told;
  Told<Bytes> body;
  Router router;
  router.add(Verb::post, "/up", [&](std::shared_ptr<Exchange> exchange) {
    exchange->read_whole(100, [&, exchange](std::optional<std::string> whole, std::string) {
      body.promise->set_value(Bytes::success(whole.value_or("none")));
      exchange->upgrade("echo", {}, io.context.get_executor(), told.done());
    });
  });
  Served served(io, std::move(router));
  Peer peer(served.port());
  // The client waits for neither the 100 nor the 101.
  peer.send(asking("Connection: Upgrade\r\nUpgrade: echo\r\nContent-Length: 4\r\nExpect: 100-continue\r\n", "POST /up HTTP/1.1") + "bodyearly");
  EXPECT_EQ(peer.head(), "HTTP/1.1 100 Continue\r\n\r\n");
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 101 "));
  EXPECT_EQ(body.get().value, "body");
  ASSERT_TRUE(told.get().ok());
  EXPECT_EQ(read_exactly(*told.get().value, 5), "early");
}

// RFC 9110 7.8: with both Upgrade and Expect: 100-continue, the 100 goes first.
TEST(HttpUpgrade, AnExpectedContinueGoesBeforeThe101) {
  Io io;
  Told<Upgraded> told;
  Router router;
  router.add(Verb::get, "/up", changing(told, io.context.get_executor()));
  Served served(io, std::move(router));
  Peer peer(served.port());
  peer.send(asking("Connection: Upgrade\r\nUpgrade: echo\r\nExpect: 100-continue\r\n"));
  EXPECT_EQ(peer.head(), "HTTP/1.1 100 Continue\r\n\r\n");
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 101 "));
  EXPECT_TRUE(told.get().ok());
}

TEST(HttpUpgrade, BytesSentWithTheRequestComeFirstAndInPiecesOfTheSizeAskedFor) {
  Changed changed({}, "early");
  const auto first = read(*changed.stream, 2).get();
  ASSERT_TRUE(first.ok()) << first.message;
  EXPECT_EQ(first.value, "ea");
  changed.peer->send("later");
  EXPECT_EQ(read_exactly(*changed.stream, 8), "rlylater");
}

TEST(HttpUpgrade, TheClientAProxyNamedIsStillTheExchangesAfterTheChange) {
  Io io;
  Told<Upgraded> told;
  std::shared_ptr<Exchange> kept;
  Router router;
  router.add(Verb::get, "/up", [&](std::shared_ptr<Exchange> exchange) {
    kept = exchange;
    exchange->upgrade("echo", {}, io.context.get_executor(), told.done());
  });
  auto config = plain();
  config.proxies = {listen::Prefix::parse("127.0.0.1")};
  Served served(io, std::move(router), {}, std::move(config));
  Peer peer(served.port());
  // PROXY version 2 over TCP4: 203.0.113.9:4711 to 10.0.0.1:443.
  static constexpr char proxied[] =
      "\x0D\x0A\x0D\x0A\x00\x0D\x0A\x51\x55\x49\x54\x0A"
      "\x21\x11\x00\x0C"
      "\xCB\x00\x71\x09\x0A\x00\x00\x01\x12\x67\x01\xBB";
  peer.send(std::string(proxied, sizeof(proxied) - 1) + asking());
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 101 "));
  ASSERT_TRUE(told.get().ok());
  EXPECT_EQ(kept->client().to_string(), "203.0.113.9");
  kept.reset();
}

TEST(HttpUpgrade, AnUpgradedConnectionHoldsNoPlaceAmongTheExchanges) {
  ServerOptions options;
  options.in_flight = 1;
  Changed changed(std::move(options));
  EXPECT_EQ(changed.served->server->in_flight(), 0u);
  Peer other(changed.served->port());
  other.send("GET /elsewhere HTTP/1.1\r\nHost: x\r\n\r\n");
  EXPECT_TRUE(other.head().starts_with("HTTP/1.1 404 "));
}

// The 101 cannot be written: the handler is told, and the place is given back.
TEST(HttpUpgrade, A101ThatCannotBeWrittenIsUnavailable) {
  Io io;
  Told<Upgraded> told;
  auto link = std::make_shared<std::weak_ptr<listen::MemoryLink>>();
  Router router;
  router.add(Verb::get, "/up", [&, link](std::shared_ptr<Exchange> exchange) {
    if (const auto held = link->lock()) held->sever();
    exchange->upgrade("echo", {}, io.context.get_executor(), told.done());
  });
  Served served(io, std::move(router));
  auto injected = served.listener.inject(served.io.context.get_executor());
  *link = injected.link;
  const auto request = asking();
  std::promise<void> sent;
  asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
  sent.get_future().wait();
  const auto out = told.get();
  EXPECT_EQ(out.fault, Fault::unavailable) << out.message;
  EXPECT_FALSE(out.value);
  EXPECT_EQ(served.server->in_flight(), 0u);
}

// --- The stream ----------------------------------------------------------------

// Every completion is posted to the executor given, and none is called inline.
TEST(HttpUpgrade, CompletionsArePostedToTheExecutorGiven) {
  Io io;
  asio::io_context mine;
  auto work = asio::make_work_guard(mine);
  std::optional<Upgraded> told;
  Router router;
  router.add(Verb::get, "/up", changing({}, mine.get_executor()));
  router.add(Verb::get, "/mine",
             [&](std::shared_ptr<Exchange> exchange) { exchange->upgrade("echo", {}, mine.get_executor(), [&told](Upgraded out) { told = std::move(out); }); });
  Served served(io, std::move(router));
  Peer peer(served.port());
  peer.send(asking("Connection: Upgrade\r\nUpgrade: echo\r\n", "GET /mine HTTP/1.1"));
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 101 "));
  // This thread alone runs `mine`, so what is told here was posted to it.
  while (!told && mine.run_one_for(long_enough)) {
  }
  ASSERT_TRUE(told && told->ok());
  const auto here = std::this_thread::get_id();
  std::vector<std::thread::id> ran;
  const auto note = [&](auto) { ran.push_back(std::this_thread::get_id()); };
  auto& stream = *told->value;
  // Known at once, waited for, and refused.
  stream.read(0, long_enough, note);
  stream.write("", long_enough, note);
  stream.write("x", long_enough, note);
  EXPECT_TRUE(ran.empty());
  while (ran.size() < 3 && mine.run_one_for(long_enough)) {
  }
  stream.read(10, long_enough, note);
  stream.read(10, long_enough, note);
  stream.close();
  while (ran.size() < 5 && mine.run_one_for(long_enough)) {
  }
  EXPECT_EQ(ran, std::vector<std::thread::id>(5, here));
}

TEST(HttpUpgrade, AReadAndAWriteAreUnderWayAtOnceAndASecondOfEitherIsRefused) {
  Narrow narrow;
  const auto reading = read(*narrow.stream);
  EXPECT_EQ(read(*narrow.stream).get().fault, Fault::refused);
  // Longer than the link holds: it waits for its reader.
  const std::string bytes = "0123456789abcdefghijklmnopqrstuvwxyz";
  const auto writing = write(*narrow.stream, bytes);
  EXPECT_EQ(write(*narrow.stream, "more").get().fault, Fault::refused);
  EXPECT_FALSE(reading.ready());
  EXPECT_FALSE(writing.ready());
  // The peer speaks while the server's write waits: the read is told.
  std::promise<void> sent;
  asio::async_write(*narrow.peer, asio::buffer("hello", 5), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
  sent.get_future().wait();
  const auto got = reading.get();
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value, "hello");
  EXPECT_FALSE(writing.ready());
  std::string taken(bytes.size(), '\0');
  std::promise<void> all;
  asio::async_read(*narrow.peer, asio::buffer(taken), [&all](boost::system::error_code, size_t) { all.set_value(); });
  EXPECT_TRUE(writing.get().ok());
  all.get_future().wait();
  EXPECT_EQ(taken, bytes);
}

TEST(HttpUpgrade, AReadOfNothingIsInvalidAndAWriteOfNothingSucceeds) {
  Changed changed;
  EXPECT_EQ(read(*changed.stream, 0).get().fault, Fault::invalid);
  EXPECT_TRUE(write(*changed.stream, "").get().ok());
  // Neither left anything behind.
  EXPECT_TRUE(write(*changed.stream, "x").get().ok());
  EXPECT_EQ(changed.peer->exactly(1), "x");
}

TEST(HttpUpgrade, ThePeersEndIsNoBytesEveryTimeAndWritesGoOn) {
  Changed changed;
  changed.peer->send("last");
  changed.peer->socket.shutdown(tcp::socket::shutdown_send);
  EXPECT_EQ(read_exactly(*changed.stream, 4), "last");
  for (int i = 0; i < 2; ++i) {
    const auto got = read(*changed.stream).get();
    EXPECT_TRUE(got.ok()) << got.message;
    EXPECT_TRUE(got.value.empty());
  }
  EXPECT_TRUE(write(*changed.stream, "goodbye").get().ok());
  EXPECT_EQ(changed.peer->exactly(7), "goodbye");
}

TEST(HttpUpgrade, AReadPastItsDeadlineLosesNothing) {
  test::SteppedTime time;
  Changed changed(stepped(time));
  const auto late = read(*changed.stream, 100, 1s).get(time, 1s);
  EXPECT_EQ(late.fault, Fault::timed_out) << late.message;
  // The connection stands, and what comes now is the next read's, in pieces of the size it asks for.
  changed.peer->send("after");
  const auto first = read(*changed.stream, 2, 1h).get();
  ASSERT_TRUE(first.ok()) << first.message;
  EXPECT_EQ(first.value, "af");
  EXPECT_EQ(read_exactly(*changed.stream, 3), "ter");
}

TEST(HttpUpgrade, AWritePastItsDeadlineEndsTheStream) {
  test::SteppedTime time;
  Narrow narrow(stepped(time));
  const auto reading = read(*narrow.stream, 100, 1000h);
  const auto late = write(*narrow.stream, std::string(100, 'x'), 1s).get(time, 1s);
  EXPECT_EQ(late.fault, Fault::timed_out) << late.message;
  EXPECT_EQ(reading.get().fault, Fault::unavailable);
  EXPECT_EQ(write(*narrow.stream, "more").get().fault, Fault::unavailable);
  EXPECT_LT(narrow.rest().size(), 100u);
}

TEST(HttpUpgrade, TheRoutesIdleAndTotalEndWithTheExchange) {
  test::SteppedTime time;
  RouteOptions route;
  route.idle = 1s;
  route.total = 2s;
  Changed changed(stepped(time), {}, route);
  time.advance(1h);
  changed.peer->send("still");
  EXPECT_EQ(read_exactly(*changed.stream, 5), "still");
  EXPECT_TRUE(write(*changed.stream, "here").get().ok());
  EXPECT_EQ(changed.peer->exactly(4), "here");
}

TEST(HttpUpgrade, AConnectionThatFailsIsUnavailable) {
  Narrow narrow;
  const auto reading = read(*narrow.stream);
  const auto writing = write(*narrow.stream, std::string(100, 'x'));
  if (const auto link = narrow.link.lock()) link->sever();
  EXPECT_EQ(reading.get().fault, Fault::unavailable);
  EXPECT_EQ(writing.get().fault, Fault::unavailable);
  EXPECT_EQ(read(*narrow.stream).get().fault, Fault::unavailable);
  EXPECT_EQ(write(*narrow.stream, "x").get().fault, Fault::unavailable);
}

TEST(HttpUpgrade, CloseLetsAWriteFinishAndCancelsARead) {
  Narrow narrow;
  const auto reading = read(*narrow.stream);
  const std::string bytes(100, 'x');
  const auto writing = write(*narrow.stream, bytes);
  narrow.stream->close();
  EXPECT_EQ(reading.get().fault, Fault::cancelled);
  EXPECT_EQ(read(*narrow.stream).get().fault, Fault::cancelled);
  EXPECT_EQ(write(*narrow.stream, "more").get().fault, Fault::cancelled);
  EXPECT_FALSE(writing.ready());
  EXPECT_EQ(narrow.rest(), bytes);
  EXPECT_TRUE(writing.get().ok());
}

TEST(HttpUpgrade, AbortCancelsBoth) {
  Narrow narrow;
  const auto reading = read(*narrow.stream);
  const auto writing = write(*narrow.stream, std::string(100, 'x'));
  narrow.stream->abort();
  EXPECT_EQ(reading.get().fault, Fault::cancelled);
  EXPECT_EQ(writing.get().fault, Fault::cancelled);
  EXPECT_EQ(read(*narrow.stream).get().fault, Fault::cancelled);
  EXPECT_EQ(write(*narrow.stream, "x").get().fault, Fault::cancelled);
  EXPECT_LT(narrow.rest().size(), 100u);
}

TEST(HttpUpgrade, AbortEndsACloseThatWaitsForAWrite) {
  Narrow narrow;
  const auto writing = write(*narrow.stream, std::string(100, 'x'));
  narrow.stream->close();
  narrow.stream->abort();
  EXPECT_EQ(writing.get().fault, Fault::cancelled);
  EXPECT_LT(narrow.rest().size(), 100u);
}

TEST(HttpUpgrade, LettingTheLastReferenceGoClosesIt) {
  Narrow narrow;
  const std::string bytes(100, 'x');
  const auto reading = read(*narrow.stream);
  const auto writing = write(*narrow.stream, bytes);
  *narrow.told = {};
  narrow.stream.reset();
  EXPECT_EQ(reading.get().fault, Fault::cancelled);
  EXPECT_EQ(narrow.rest(), bytes);
  EXPECT_TRUE(writing.get().ok());
}

// --- A server that stops ----------------------------------------------------

TEST(HttpUpgrade, AServerThatStopsEndsItsUpgradedStreamsThoughTheyAreHeld) {
  Changed changed;
  const auto reading = read(*changed.stream);
  EXPECT_TRUE(changed.served->stop());
  const auto got = reading.get();
  EXPECT_EQ(got.fault, Fault::unavailable) << got.message;
  EXPECT_NE(got.message.find("server"), std::string::npos) << got.message;
  EXPECT_EQ(changed.peer->rest(), "");
  // The handle outlives its server's connections, and says the same.
  EXPECT_EQ(read(*changed.stream).get().fault, Fault::unavailable);
  EXPECT_EQ(write(*changed.stream, "x").get().fault, Fault::unavailable);
  changed.stream->close();
  changed.stream->abort();
}

// The listener holds the route, the route what it keeps: a stream that held its listener after its end
// would keep all of them for good (found by LeakSanitizer, 2026-12-11).
TEST(HttpUpgrade, ARouteThatKeepsItsStreamsIsLetGoWithItsServer) {
  std::weak_ptr<Told<Upgraded>> route;
  {
    Io io;
    const auto kept = std::make_shared<Told<Upgraded>>();
    route = kept;
    Router router;
    router.add(Verb::get, "/up",
               [kept, executor = io.context.get_executor()](std::shared_ptr<Exchange> exchange) { exchange->upgrade("echo", {}, executor, kept->done()); });
    Served served(io, std::move(router));
    Peer peer(served.port());
    peer.send(asking());
    EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 101 "));
    ASSERT_TRUE(kept->get().ok());
  }
  EXPECT_TRUE(route.expired());
}

TEST(HttpUpgrade, AServerThatIsStoppingChangesNoProtocol) {
  Io io;
  Told<Upgraded> told;
  auto arrived = std::make_shared<std::promise<std::shared_ptr<Exchange>>>();
  Router router;
  router.add(Verb::get, "/up", [arrived](std::shared_ptr<Exchange> exchange) { arrived->set_value(std::move(exchange)); });
  Served served(io, std::move(router));
  Peer peer(served.port());
  peer.send(asking());
  auto exchange = arrived->get_future().get();
  served.server->stop();
  exchange->upgrade("echo", {}, io.context.get_executor(), told.done());
  EXPECT_EQ(told.get().fault, Fault::unavailable);
  Response response;
  response.status = Status::service_unavailable;
  exchange->respond(std::move(response));
  EXPECT_TRUE(peer.head().starts_with("HTTP/1.1 503 "));
  exchange.reset();
}

// A server asked to change over a link that holds ten bytes: its first byte has come, and the rest of
// what it writes waits for the peer.
struct Going {
  Io io;
  Told<Upgraded> told;
  std::unique_ptr<Served> served;
  listen::StreamListener::Injected injected;
  explicit Going(const std::string& request) {
    Router router;
    router.add(Verb::get, "/up", changing(told, io.context.get_executor()));
    served = std::make_unique<Served>(io, std::move(router));
    listen::MemoryOptions narrow;
    narrow.capacity = 10;
    injected = served->listener.inject(io.context.get_executor(), narrow);
    std::promise<void> sent;
    asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
    sent.get_future().wait();
    EXPECT_EQ(next(1), "H");
  }
  // The next `size` bytes, or fewer if the connection ends first.
  std::string next(size_t size) {
    std::string text(size, '\0');
    std::promise<size_t> read;
    asio::async_read(*injected.client, asio::buffer(text), [&read](boost::system::error_code, size_t got) { read.set_value(got); });
    text.resize(read.get_future().get());
    return text;
  }
};

TEST(HttpUpgrade, AServerThatStopsWhileThe101GoesKeepsNoStream) {
  Going going(asking());
  EXPECT_FALSE(going.told.ready());
  going.served->server->stop();
  const auto rest = going.next(1000);
  EXPECT_TRUE(rest.starts_with("TTP/1.1 101 ")) << rest;
  const auto out = going.told.get();
  EXPECT_EQ(out.fault, Fault::unavailable) << out.message;
  EXPECT_FALSE(out.value);
}

TEST(HttpUpgrade, AConnectionThatFailsWhileThe100GoesChangesNothing) {
  Going going(asking("Connection: Upgrade\r\nUpgrade: echo\r\nExpect: 100-continue\r\n"));
  EXPECT_FALSE(going.told.ready());
  going.injected.link->sever();
  const auto out = going.told.get();
  EXPECT_EQ(out.fault, Fault::unavailable) << out.message;
  EXPECT_FALSE(out.value);
  EXPECT_EQ(going.served->server->in_flight(), 0u);
}

// --- The client -----------------------------------------------------------------

struct Calling {
  Io io;
  std::unique_ptr<dns::Resolver> resolver;
  std::unique_ptr<Client> client;
  explicit Calling(ClientOptions options = {}) {
    // Every URL here holds an address: nothing is looked up.
    dns::ResolverOptions lookups;
    lookups.time = &real_time;
    lookups.entropy = &real_entropy;
    lookups.files = &real_files;
    lookups.servers = {{asio::ip::make_address("127.0.0.1"), 9}};
    lookups.resolv_conf = "/nonexistent";
    resolver = std::make_unique<dns::Resolver>(io.context.get_executor(), lookups);
    client = std::make_unique<Client>(io.context.get_executor(), *resolver, &real_time, std::move(options));
  }
  Told<contract::Outcome<ClientUpgrade>> upgrade(const std::string& url, const std::string& protocol = "echo", std::chrono::milliseconds deadline = long_enough,
                                                 Headers headers = {}) {
    Told<contract::Outcome<ClientUpgrade>> told;
    client->upgrade({Verb::get, url, std::move(headers), {}}, protocol, deadline, io.context.get_executor(), told.done());
    return told;
  }
};

std::string url_of(uint16_t port, const std::string& scheme = "http") { return scheme + "://127.0.0.1:" + std::to_string(port) + "/up"; }

// A server that takes one connection, reads its request's head and sends what it is told to.
struct Raw {
  asio::io_context io;
  tcp::acceptor acceptor{io, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)};
  std::promise<std::string> asked;
  std::promise<void> over;
  // What came after the head, until the client ended the connection.
  std::future<std::string> after;
  explicit Raw(std::string answer) {
    after = std::async(std::launch::async, [this, answer = std::move(answer)] {
      tcp::socket socket(io);
      acceptor.accept(socket);
      std::string text;
      const auto size = asio::read_until(socket, asio::dynamic_buffer(text), "\r\n\r\n");
      asked.set_value(text.substr(0, size));
      asio::write(socket, asio::buffer(answer));
      boost::system::error_code error;
      asio::read(socket, asio::dynamic_buffer(text), error);
      return text.substr(size);
    });
  }
  std::string url() const { return url_of(acceptor.local_endpoint().port()); }
};

constexpr const char* changed_to_echo = "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: echo\r\n\r\n";

TEST(HttpClientUpgrade, TheClientAndTheServerSpeakTheNewProtocolToEachOther) {
  Io io;
  Told<Upgraded> told;
  Router router;
  router.add(Verb::get, "/up", changing(told, io.context.get_executor()));
  Served served(io, std::move(router));
  Calling calling;
  const auto got = calling.upgrade(url_of(served.port())).get();
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value.response.status, 101u);
  EXPECT_EQ(got.value.response.headers[bhttp::field::upgrade], "echo");
  ASSERT_TRUE(got.value.stream);
  EXPECT_EQ(got.value.stream->protocol(), "echo");
  ASSERT_TRUE(told.get().ok());
  const auto far = told.get().value;
  // More than one read's worth, both ways at once.
  const std::string up(200 * 1024, 'u');
  const std::string down(200 * 1024, 'd');
  const auto sending = write(*got.value.stream, up);
  const auto answering = write(*far, down);
  EXPECT_EQ(read_exactly(*far, up.size()), up);
  EXPECT_EQ(read_exactly(*got.value.stream, down.size()), down);
  EXPECT_TRUE(sending.get().ok());
  EXPECT_TRUE(answering.get().ok());
  got.value.stream->close();
  EXPECT_TRUE(read(*far).get().value.empty());
}

TEST(HttpClientUpgrade, TheRequestAsksForItAndTheBytesAfterThe101AreTheStreams) {
  Raw raw(std::string(changed_to_echo) + "early");
  Calling calling;
  Headers headers;
  headers.set(bhttp::field::connection, "close");
  headers.set("X-Mine", "yes");
  const auto got = calling.upgrade(raw.url(), "echo", long_enough, headers).get();
  ASSERT_TRUE(got.ok()) << got.message;
  ASSERT_TRUE(got.value.stream);
  const auto asked = raw.asked.get_future().get();
  EXPECT_TRUE(asked.starts_with("GET /up HTTP/1.1\r\n")) << asked;
  EXPECT_TRUE(has(asked, "Upgrade: echo")) << asked;
  EXPECT_TRUE(has(asked, "Connection: Upgrade")) << asked;
  EXPECT_EQ(asked.find("close"), std::string::npos) << asked;
  EXPECT_TRUE(has(asked, "X-Mine: yes")) << asked;
  EXPECT_EQ(read_exactly(*got.value.stream, 5), "early");
  EXPECT_TRUE(write(*got.value.stream, "mine").get().ok());
  got.value.stream->close();
  EXPECT_EQ(raw.after.get(), "mine");
}

TEST(HttpClientUpgrade, SeveralProtocolsAreOfferedAndTheServerPicksOne) {
  Raw raw(changed_to_echo);
  Calling calling;
  const auto got = calling.upgrade(raw.url(), "chat/2, Echo").get();
  ASSERT_TRUE(got.ok()) << got.message;
  ASSERT_TRUE(got.value.stream);
  EXPECT_TRUE(has(raw.asked.get_future().get(), "Upgrade: chat/2, Echo"));
  EXPECT_EQ(got.value.stream->protocol(), "echo");
}

TEST(HttpClientUpgrade, AServerThatDoesNotChangeHasAnswered) {
  Raw raw("HTTP/1.1 403 Forbidden\r\nContent-Length: 2\r\nX-Why: closed\r\n\r\nno");
  Calling calling;
  const auto got = calling.upgrade(raw.url()).get();
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_FALSE(got.value.stream);
  EXPECT_EQ(got.value.response.status, 403u);
  EXPECT_EQ(got.value.response.headers["X-Why"], "closed");
  EXPECT_EQ(got.value.response.body, "no");
  // Its connection is closed, as any exchange's is.
  EXPECT_EQ(raw.after.get(), "");
}

TEST(HttpClientUpgrade, ARefusalsBodyIsHeldToTheAnswerLimit) {
  Raw raw("HTTP/1.1 403 Forbidden\r\nContent-Length: 2000\r\n\r\n" + std::string(2000, 'x'));
  ClientOptions options;
  options.answer_limit = 100;
  Calling calling(std::move(options));
  EXPECT_EQ(calling.upgrade(raw.url()).get().fault, Fault::invalid);
}

TEST(HttpClientUpgrade, A101ThatIsNotWhatWasAskedForIsInvalid) {
  for (const auto* answer :
       {"HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: chat\r\n\r\n", "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\n\r\n",
        "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: echo, chat\r\n\r\n"}) {
    SCOPED_TRACE(answer);
    Raw raw(answer);
    Calling calling;
    const auto got = calling.upgrade(raw.url()).get();
    EXPECT_EQ(got.fault, Fault::invalid) << got.message;
    EXPECT_FALSE(got.value.stream);
    EXPECT_EQ(raw.after.get(), "");
  }
}

TEST(HttpClientUpgrade, A101NobodyAskedForIsInvalid) {
  Raw raw(changed_to_echo);
  Calling calling;
  Told<contract::Outcome<ClientResponse>> told;
  calling.client->send({Verb::get, raw.url(), {}, {}}, long_enough, calling.io.context.get_executor(), told.done());
  const auto got = told.get();
  EXPECT_EQ(got.fault, Fault::invalid) << got.message;
  EXPECT_EQ(raw.after.get(), "");
}

TEST(HttpClientUpgrade, NoProtocolNamedIsInvalidAndNothingIsSent) {
  Calling calling;
  for (const auto* protocol : {"", " , ", "echo\r\nX-More: 1"}) {
    const auto got = calling.upgrade("http://127.0.0.1:9/up", protocol).get();
    EXPECT_EQ(got.fault, Fault::invalid) << got.message;
  }
}

TEST(HttpClientUpgrade, AServerThatNeverAnswersIsTimedOut) {
  Raw raw("");
  Calling calling;
  const auto got = calling.upgrade(raw.url(), "echo", 200ms).get();
  EXPECT_EQ(got.fault, Fault::timed_out) << got.message;
  EXPECT_EQ(raw.after.get(), "");
}

// The deadline is the answer's: the stream outlives it.
TEST(HttpClientUpgrade, TheDeadlineEndsWithTheAnswer) {
  Raw raw(changed_to_echo);
  Calling calling;
  const auto got = calling.upgrade(raw.url(), "echo", 1s).get();
  ASSERT_TRUE(got.ok()) << got.message;
  const auto quiet = read(*got.value.stream, 10, 1200ms).get();
  EXPECT_EQ(quiet.fault, Fault::timed_out);
  EXPECT_TRUE(write(*got.value.stream, "still").get().ok());
  got.value.stream->close();
  EXPECT_EQ(raw.after.get(), "still");
}

TEST(HttpClientUpgrade, AClientThatGoesEndsItsStreamsThoughTheyAreHeld) {
  Raw raw(changed_to_echo);
  Calling calling;
  const auto got = calling.upgrade(raw.url()).get();
  ASSERT_TRUE(got.ok()) << got.message;
  const auto reading = read(*got.value.stream);
  calling.client.reset();
  const auto ended = reading.get();
  EXPECT_EQ(ended.fault, Fault::unavailable) << ended.message;
  EXPECT_NE(ended.message.find("client"), std::string::npos) << ended.message;
  EXPECT_EQ(raw.after.get(), "");
  EXPECT_EQ(write(*got.value.stream, "x").get().fault, Fault::unavailable);
}

// --- Over TLS ------------------------------------------------------------------

std::string key_pem(const identity::SigningKey& key) {
  BIO* bio = BIO_new(BIO_s_mem());
  PEM_write_bio_PrivateKey(bio, key.native_handle(), nullptr, nullptr, 0, nullptr, nullptr);
  char* data = nullptr;
  const auto size = BIO_get_mem_data(bio, &data);
  std::string out(data, static_cast<size_t>(size));
  BIO_free(bio);
  return out;
}

void save(const std::filesystem::path& path, const std::string& text) { std::ofstream(path) << text; }

// A server's certificate for 127.0.0.1 under a CA of its own, as files in `dir`, the CA beside them as
// trust.pem.
listen::CertificatePaths server_files(const std::filesystem::path& dir) {
  const auto from =
      static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) - 60000;
  const auto ca = identity::CertificateAuthority::create("upgrade test ca", from);
  const auto key = identity::SigningKey::generate(identity::SigningAlgorithm::es256);
  const auto ca_der = ca.certificate().der();
  const unsigned char* cursor = ca_der.data();
  std::unique_ptr<X509, decltype(&X509_free)> issuer(d2i_X509(nullptr, &cursor, static_cast<long>(ca_der.size())), X509_free);
  std::unique_ptr<X509, decltype(&X509_free)> certificate(X509_new(), X509_free);
  X509_set_version(certificate.get(), 2);
  ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), 7);
  X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -60);
  X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 3600);
  X509_set_issuer_name(certificate.get(), X509_get_subject_name(issuer.get()));
  X509_set_pubkey(certificate.get(), key.native_handle());
  X509V3_CTX context;
  X509V3_set_ctx_nodb(&context);
  X509V3_set_ctx(&context, issuer.get(), certificate.get(), nullptr, nullptr, 0);
  X509_EXTENSION* names = X509V3_EXT_conf_nid(nullptr, &context, NID_subject_alt_name, "critical,IP:127.0.0.1");
  X509_add_ext(certificate.get(), names, -1);
  X509_EXTENSION_free(names);
  X509_sign(certificate.get(), ca.key().native_handle(), EVP_sha256());
  std::unique_ptr<BIO, decltype(&BIO_free)> out(BIO_new(BIO_s_mem()), BIO_free);
  PEM_write_bio_X509(out.get(), certificate.get());
  char* data = nullptr;
  const auto size = BIO_get_mem_data(out.get(), &data);
  save(dir / "server.crt", std::string(data, static_cast<size_t>(size)) + ca.certificate().pem());
  save(dir / "server.key", key_pem(key));
  save(dir / "trust.pem", ca.certificate().pem());
  return {dir / "server.crt", dir / "server.key", dir / "trust.pem"};
}

// The stream goes on over the session the request came by, at both ends, and its end is TLS's own.
TEST(HttpClientUpgrade, TheStreamKeepsTheTlsSession) {
  test::TempDir dir;
  auto config = plain();
  config.certificates = std::make_shared<listen::Certificates>(server_files(dir.path()));
  config.tls.tuning = test::classical_tuning();
  Io io;
  Told<Upgraded> told;
  Router router;
  router.add(Verb::get, "/up", changing(told, io.context.get_executor()));
  Served served(io, std::move(router), {}, std::move(config));
  ClientOptions options;
  options.tls.tuning = test::classical_tuning();
  options.tls.trust = std::make_shared<listen::ClientTrust>(dir.path() / "trust.pem");
  Calling calling(std::move(options));
  const auto got = calling.upgrade(url_of(served.port(), "https")).get();
  ASSERT_TRUE(got.ok()) << got.message;
  ASSERT_TRUE(got.value.stream);
  ASSERT_TRUE(told.get().ok());
  const auto far = told.get().value;
  // More than one TLS record, both ways at once.
  const std::string up(100 * 1024, 'u');
  const std::string down(100 * 1024, 'd');
  const auto sending = write(*got.value.stream, up);
  const auto answering = write(*far, down);
  EXPECT_EQ(read_exactly(*far, up.size()), up);
  EXPECT_EQ(read_exactly(*got.value.stream, down.size()), down);
  EXPECT_TRUE(sending.get().ok());
  EXPECT_TRUE(answering.get().ok());
  far->close();
  const auto ended = read(*got.value.stream).get();
  EXPECT_TRUE(ended.ok()) << ended.message;
  EXPECT_TRUE(ended.value.empty());
}

}  // namespace
}  // namespace dannan::http
