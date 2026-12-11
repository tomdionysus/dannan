//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The HTTP client (0.13.0, item 24): URLs split and resolved; one exchange against Dannan's own
// server; a name looked up through the DNS client; redirects followed only when asked; the answer
// limit, the address filter, and each fault told apart.

#include <gtest/gtest.h>

#include <array>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>
#include <future>
#include <mutex>
#include <thread>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/http/client.h"
#include "dannan/http/server.h"
#include "dannan/storage/file_system.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
dannan::crypto::openssl::SystemEntropy real_entropy;
dannan::storage::PosixFileSystem real_files;
}  // namespace

namespace dannan::http {
namespace {

namespace asio = boost::asio;
using udp = asio::ip::udp;
using namespace std::chrono_literals;
using contract::Fault;

TEST(HttpUrl, AUrlIsSplit) {
  const auto plain = parse_url("http://example.org");
  EXPECT_EQ(plain.scheme, "http");
  EXPECT_EQ(plain.host, "example.org");
  EXPECT_EQ(plain.port, 80);
  EXPECT_EQ(plain.target, "/");
  const auto full = parse_url("HTTPS://[2001:db8::1]:8443/a/b?c=d#frag");
  EXPECT_EQ(full.scheme, "https");
  EXPECT_EQ(full.host, "2001:db8::1");
  EXPECT_EQ(full.port, 8443);
  EXPECT_EQ(full.target, "/a/b?c=d");
  EXPECT_EQ(parse_url("http://h?q=1").target, "/?q=1");
  for (const auto* bad : {"ftp://x/", "example.org", "http:///x", "http://h:0/", "http://h:70000/", "http://h:8a/", "http://user:pw@h/", "http://[::1/"})
    EXPECT_THROW(parse_url(bad), std::invalid_argument) << bad;
}

TEST(HttpUrl, ALocationIsResolvedAgainstItsBase) {
  const auto base = parse_url("https://example.org:8443/a/b?x=1");
  EXPECT_EQ(resolve_url(base, "/c"), "https://example.org:8443/c");
  EXPECT_EQ(resolve_url(base, "d"), "https://example.org:8443/a/d");
  EXPECT_EQ(resolve_url(base, "//other.org/e"), "https://other.org/e");
  EXPECT_EQ(resolve_url(base, "http://third.org/f"), "http://third.org/f");
  EXPECT_EQ(resolve_url(parse_url("http://[::1]/x"), "/y"), "http://[::1]/y");
  EXPECT_THROW(resolve_url(base, "gopher://x/"), std::invalid_argument);
}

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

// A DNS server answering every A question with 127.0.0.1 and every AAAA with no data.
struct LoopbackDns {
  asio::io_context io;
  udp::socket socket{io, udp::endpoint(asio::ip::make_address("127.0.0.1"), 0)};
  std::array<uint8_t, 512> buffer{};
  udp::endpoint from;
  std::thread thread;
  LoopbackDns() {
    receive();
    thread = std::thread([this] { io.run(); });
  }
  ~LoopbackDns() {
    io.stop();
    thread.join();
  }
  void receive() {
    socket.async_receive_from(asio::buffer(buffer), from, [this](const boost::system::error_code& error, size_t size) {
      if (error) return;
      std::vector<uint8_t> reply(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
      reply[2] = 0x81;
      reply[3] = 0x80;
      const bool a = reply[size - 3] == 1;
      if (a) {
        reply[7] = 1;
        reply.insert(reply.end(), {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1});
      }
      socket.send_to(asio::buffer(reply), from);
      receive();
    });
  }
};

// Dannan's own server, with a few routes, on loopback.
struct Site {
  Io io;
  listen::StreamListener listener{io.context,
                                  [] {
                                    listen::ListenerConfig config;
                                    config.name = "site";
                                    config.host = "127.0.0.1";
                                    return config;
                                  }(),
                                  &real_time};
  std::unique_ptr<Server> server;
  // Exchanges never answered, let go before the server stops.
  std::mutex mutex;
  std::vector<std::shared_ptr<Exchange>> held;
  Site() {
    Router router;
    router.add(Verb::get, "/hello", [](std::shared_ptr<Exchange> exchange) {
      Response response;
      response.headers.set("X-Seen-Host", exchange->head()[boost::beast::http::field::host]);
      response.body = "hello";
      exchange->respond(std::move(response));
    });
    router.add(Verb::post, "/echo", [](std::shared_ptr<Exchange> exchange) {
      exchange->read_whole(1 << 20, [exchange](std::optional<std::string> body, std::string) {
        Response response;
        response.body = std::string(exchange->head().method_string()) + ":" + body.value_or("");
        exchange->respond(std::move(response));
      });
    });
    router.add(Verb::get, "/echo", [](std::shared_ptr<Exchange> exchange) {
      Response response;
      response.body = "GET:";
      exchange->respond(std::move(response));
    });
    for (const auto& [path, status] :
         std::vector<std::pair<std::string, Status>>{{"/moved", Status::found}, {"/see", Status::see_other}, {"/keep", Status::temporary_redirect}}) {
      const auto verb = path == "/moved" ? Verb::get : Verb::post;
      router.add(verb, path, [status, target = path == "/moved" ? std::string("/hello") : std::string("/echo")](std::shared_ptr<Exchange> exchange) {
        exchange->read_whole(1 << 20, [exchange, status, target](std::optional<std::string>, std::string) {
          Response response;
          response.status = status;
          response.headers.set(boost::beast::http::field::location, target);
          exchange->respond(std::move(response));
        });
      });
    }
    router.add(Verb::get, "/big", [](std::shared_ptr<Exchange> exchange) {
      Response response;
      response.body = std::string(10000, 'x');
      exchange->respond(std::move(response));
    });
    router.add(Verb::get, "/never", [this](std::shared_ptr<Exchange> exchange) {
      std::lock_guard lock(mutex);
      held.push_back(exchange);
    });
    ServerOptions options;
    options.time = &real_time;
    server = std::make_unique<Server>(io.context.get_executor(), std::move(options), std::move(router), nullptr,
                                      status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
  }
  ~Site() {
    {
      std::lock_guard lock(mutex);
      held.clear();
    }
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(5s);
    listener.stop();
  }
  std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(listener.port()) + path; }
};

struct Calling {
  Io io;
  LoopbackDns dns;
  std::unique_ptr<dns::Resolver> resolver;
  explicit Calling() {
    dns::ResolverOptions options;
    options.time = &real_time;
    options.entropy = &real_entropy;
    options.files = &real_files;
    options.servers = {dns.socket.local_endpoint()};
    options.resolv_conf = "/nonexistent";
    options.try_timeout = 500ms;
    resolver = std::make_unique<dns::Resolver>(io.context.get_executor(), options);
  }
  contract::Outcome<ClientResponse> send(ClientOptions options, ClientRequest request, std::chrono::milliseconds deadline = 5s) {
    Client client(io.context.get_executor(), *resolver, &real_time, std::move(options));
    std::promise<contract::Outcome<ClientResponse>> promise;
    client.send(std::move(request), deadline, io.context.get_executor(), [&](contract::Outcome<ClientResponse> out) { promise.set_value(std::move(out)); });
    auto future = promise.get_future();
    EXPECT_EQ(future.wait_for(15s), std::future_status::ready);
    return future.get();
  }
};

TEST(HttpClient, AnExchangeAnswersWithTheStatusFieldsAndBody) {
  Site site;
  Calling calling;
  const auto got = calling.send({}, {Verb::get, site.url("/hello"), {}, {}});
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value.status, 200u);
  EXPECT_EQ(got.value.body, "hello");
  EXPECT_EQ(got.value.headers["X-Seen-Host"], "127.0.0.1:" + std::to_string(site.listener.port()));
  const auto posted = calling.send({}, {Verb::post, site.url("/echo"), {}, "payload"});
  ASSERT_TRUE(posted.ok()) << posted.message;
  EXPECT_EQ(posted.value.body, "POST:payload");
  const auto missing = calling.send({}, {Verb::get, site.url("/nowhere"), {}, {}});
  ASSERT_TRUE(missing.ok());
  EXPECT_EQ(missing.value.status, 404u);
}

TEST(HttpClient, ANameIsLookedUpThroughTheDnsClient) {
  Site site;
  Calling calling;
  const auto got = calling.send({}, {Verb::get, "http://service.test:" + std::to_string(site.listener.port()) + "/hello", {}, {}});
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value.body, "hello");
}

TEST(HttpClient, RedirectsAreFollowedOnlyWhenAsked) {
  Site site;
  Calling calling;
  const auto plain = calling.send({}, {Verb::get, site.url("/moved"), {}, {}});
  ASSERT_TRUE(plain.ok());
  EXPECT_EQ(plain.value.status, 302u);
  ClientOptions follow;
  follow.redirects = 3;
  const auto followed = calling.send(follow, {Verb::get, site.url("/moved"), {}, {}});
  ASSERT_TRUE(followed.ok()) << followed.message;
  EXPECT_EQ(followed.value.body, "hello");
  EXPECT_EQ(followed.value.url, site.url("/hello"));
  // 303 follows as GET without the body; 307 keeps the method and the body.
  EXPECT_EQ(calling.send(follow, {Verb::post, site.url("/see"), {}, "data"}).value.body, "GET:");
  EXPECT_EQ(calling.send(follow, {Verb::post, site.url("/keep"), {}, "data"}).value.body, "POST:data");
}

TEST(HttpClient, EachFaultIsToldApart) {
  Site site;
  Calling calling;
  ClientOptions small;
  small.answer_limit = 100;
  EXPECT_EQ(calling.send(small, {Verb::get, site.url("/big"), {}, {}}).fault, Fault::invalid);
  EXPECT_EQ(calling.send({}, {Verb::get, site.url("/big"), {}, {}}).value.body.size(), 10000u);
  ClientOptions filtered;
  filtered.refused = {listen::Prefix::parse("127.0.0.0/8")};
  const auto refused = calling.send(filtered, {Verb::get, site.url("/hello"), {}, {}});
  EXPECT_EQ(refused.fault, Fault::refused);
  EXPECT_NE(refused.message.find("address filter"), std::string::npos) << refused.message;
  EXPECT_EQ(calling.send({}, {Verb::get, "gopher://x/", {}, {}}).fault, Fault::invalid);
  EXPECT_EQ(calling.send({}, {Verb::get, "http://127.0.0.1:1/", {}, {}}).fault, Fault::unavailable);
  EXPECT_EQ(calling.send({}, {Verb::get, site.url("/never"), {}, {}}, 300ms).fault, Fault::timed_out);
}

// A server that answers one request with the bytes given, whatever was asked, and keeps the
// connection until it goes.
struct Scripted {
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor{io, {asio::ip::make_address("127.0.0.1"), 0}};
  std::string url = "http://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/";
  std::promise<void> over;
  std::thread thread;
  explicit Scripted(std::string answer) {
    thread = std::thread([this, answer = std::move(answer)] {
      asio::ip::tcp::socket socket(io);
      acceptor.accept(socket);
      std::string request;
      asio::read_until(socket, asio::dynamic_buffer(request), "\r\n\r\n");
      asio::write(socket, asio::buffer(answer));
      over.get_future().wait();
    });
  }
  ~Scripted() {
    over.set_value();
    thread.join();
  }
};

// RFC 9110 15.2: any number of interim answers may come before the answer, asked for or not, and a
// client passes them over.
TEST(HttpClient, InterimAnswersArePassedOver) {
  Calling calling;
  Scripted hints("HTTP/1.1 103 Early Hints\r\nLink: </a.css>\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
  const auto got = calling.send({}, {Verb::get, hints.url, {}, {}});
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value.status, 200u);
  EXPECT_EQ(got.value.body, "hello");
  EXPECT_EQ(got.value.headers.count("Link"), 0u);
  Scripted several("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 102 Processing\r\n\r\nHTTP/1.1 102 Processing\r\n\r\nHTTP/1.1 204 No Content\r\n\r\n");
  const auto last = calling.send({}, {Verb::get, several.url, {}, {}});
  ASSERT_TRUE(last.ok()) << last.message;
  EXPECT_EQ(last.value.status, 204u);
}

// An interim answer is not one: the deadline still runs.
TEST(HttpClient, AnInterimAnswerAloneIsNoAnswer) {
  Calling calling;
  Scripted never("HTTP/1.1 102 Processing\r\n\r\n");
  EXPECT_EQ(calling.send({}, {Verb::get, never.url, {}, {}}, 300ms).fault, Fault::timed_out);
}

}  // namespace
}  // namespace dannan::http
