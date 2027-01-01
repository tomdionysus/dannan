//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The HTTP server (0.13.0, item 24; TODO/2026-11-29-http-core.md and its readers' answers): routes
// and captures, the core's own answers and their bounds, bodies read and written in pieces, 100
// continue, keep-alive, an unanswered exchange, the in-flight bound, deadlines, the health route,
// forwarded fields from trusted proxies, and stopping. Every far end is a plain socket writing
// HTTP/1.1 by hand, as any client would.

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <boost/asio/connect.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "dannan/http/head.h"
#include "dannan/http/server.h"
#include "dannan/listen/listener.h"
#include "dannan/listen/memory.h"
#include "dannan/status/readiness.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace {
// These wait on real time and read the real wall clock, as they always have.
const dannan::contract::SteadyTimeSource real_time;
const dannan::contract::SystemWallClock real_wall;
}  // namespace

namespace dannan::http {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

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

// A server on a plain listener of its own.
struct Served {
  Io io;
  listen::StreamListener listener{io.context, plain(), &real_time};
  std::unique_ptr<Server> server;
  Served(Router router, ServerOptions options = {}, status::Readiness* readiness = nullptr) {
    // A test that steps time sets it; the rest run on real time.
    if (!options.time) options.time = &real_time;
    server = std::make_unique<Server>(io.context.get_executor(), std::move(options), std::move(router), readiness,
                                      status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
  }
  Served(Router router, status::ScopedLogger logger) {
    ServerOptions options;
    options.time = &real_time;
    server = std::make_unique<Server>(io.context.get_executor(), std::move(options), std::move(router), nullptr, std::move(logger));
    server->serve(listener);
  }
  ~Served() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener.stop();
  }
  uint16_t port() const { return listener.port(); }
};

// A client connection, written to by hand.
struct Client {
  asio::io_context io;
  tcp::socket socket{io};
  boost::beast::flat_buffer buffer;
  explicit Client(uint16_t port) { socket.connect({asio::ip::make_address("127.0.0.1"), port}); }
  // With its receive buffer pinned at `receive_bytes` before connecting, which turns the kernel's tuning of
  // it off: what is in flight to it is then little more than the server's send buffer.
  Client(uint16_t port, int receive_bytes) {
    socket.open(tcp::v4());
    socket.set_option(asio::socket_base::receive_buffer_size(receive_bytes));
    socket.connect({asio::ip::make_address("127.0.0.1"), port});
  }
  void send(const std::string& text) { asio::write(socket, asio::buffer(text)); }
  bhttp::response<bhttp::string_body> answer() {
    bhttp::response<bhttp::string_body> out;
    bhttp::read(socket, buffer, out);
    return out;
  }
  // The answer to a HEAD: its head only.
  bhttp::response<bhttp::empty_body> head_answer() {
    bhttp::response_parser<bhttp::empty_body> parser;
    parser.skip(true);
    bhttp::read(socket, buffer, parser);
    return parser.release();
  }
  // Whether the server ended the connection with nothing more sent: false when a byte comes, or when
  // nothing has in ten seconds of real time, so a server that never ends it fails the test, not hangs it.
  bool ended() {
    if (buffer.size() > 0) return false;
    char byte;
    std::optional<boost::system::error_code> got;
    socket.async_read_some(asio::buffer(&byte, 1), [&](boost::system::error_code error, size_t) { got.emplace(error); });
    io.restart();
    io.run_until(std::chrono::steady_clock::now() + std::chrono::seconds(10));
    if (!got) {
      socket.cancel();
      io.restart();
      io.run();
      return false;
    }
    return static_cast<bool>(*got);
  }
};

std::string get(const std::string& target, const std::string& more = {}) { return "GET " + target + " HTTP/1.1\r\nHost: x\r\n" + more + "\r\n"; }

// --- Routes ------------------------------------------------------------------

TEST(HttpServer, RoutesCaptureSegmentsATailAndTheQuery) {
  Router router;
  router.add(Verb::get, "/repos/{name}/files/{rest...}", [](std::shared_ptr<Exchange> exchange) {
    json::object body{{"name", exchange->parameters().at("name")}, {"rest", exchange->parameters().at("rest")}, {"path", exchange->path()}};
    json::array query;
    for (const auto& [name, value] : exchange->query()) query.emplace_back(json::array{json::string(name), json::string(value)});
    body["query"] = std::move(query);
    exchange->respond_json(Status::ok, body);
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/repos/a%20b/files/src/main.c?x=1&y=two+words&z"));
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), Status::ok);
  EXPECT_EQ(answer[bhttp::field::content_type], "application/json");
  EXPECT_EQ(answer.body(), R"({"name":"a b","rest":"src/main.c","path":"/repos/a b/files/src/main.c","query":[["x","1"],["y","two words"],["z",""]]})");
}

TEST(HttpServer, NoRouteIs404AndAnotherMethodIs405WithAllow) {
  Router router;
  router.add(Verb::get, "/thing", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  router.add(Verb::put, "/thing", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  Served served(std::move(router));
  Client missing(served.port());
  missing.send(get("/other"));
  EXPECT_EQ(missing.answer().result(), Status::not_found);
  Client wrong(served.port());
  wrong.send("DELETE /thing HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto answer = wrong.answer();
  EXPECT_EQ(answer.result(), Status::method_not_allowed);
  EXPECT_EQ(answer[bhttp::field::allow], "GET, PUT");
}

// What a route's handler answers with, to tell which was asked.
Handler says(const std::string& text) {
  return [text](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.body = text;
    exchange->respond(std::move(response));
  };
}

// 0.16.0 (5e): a site takes the last place whatever the order of adding, so a host's catch-all answers its own 404.
TEST(HttpServer, ARouteInTheLastPlaceIsAskedOnlyForAPathNoOtherHas) {
  Router router;
  router.add_last("/{path...}", says("page"));
  router.add(Verb::get, "/v1/{path...}", [](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.status = Status::not_found;
    response.body = "no such resource";
    exchange->respond(std::move(response));
  });
  router.add(Verb::put, "/thing", says("put"));
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/v1/nope"));
  const auto nope = client.answer();
  EXPECT_EQ(nope.result(), Status::not_found);
  EXPECT_EQ(nope.body(), "no such resource");
  client.send(get("/screens/one"));
  EXPECT_EQ(client.answer().body(), "page");
  client.send("POST /screens/one HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n");
  EXPECT_EQ(client.answer().body(), "page");
  // A path another method has is that service's, never the page.
  client.send(get("/thing"));
  const auto differs = client.answer();
  EXPECT_EQ(differs.result(), Status::method_not_allowed);
  EXPECT_EQ(differs[bhttp::field::allow], "PUT");
  EXPECT_EQ(differs.count(bhttp::field::vary), 0u);
}

TEST(HttpServer, ARouteLimitedByAcceptLeavesTheRestToTheLastPlaceAndEveryAnswerVaries) {
  Router router;
  router.add_last("/{path...}", says("page"));
  RouteOptions limited;
  limited.accept = {"application/activity+json", "application/ld+json;profile=\"https://example.org/ns\""};
  router.add(Verb::get, "/users/{name}", says("actor"), limited);
  router.add(
      Verb::get, "/kept",
      [](std::shared_ptr<Exchange> exchange) {
        Response response;
        response.status = Status::not_modified;
        response.headers.set(bhttp::field::vary, "Origin");
        exchange->respond(std::move(response));
      },
      limited);
  Served served(std::move(router));
  const auto ask = [&](const std::string& accept) {
    Client client(served.port());
    client.send(get("/users/ann", accept.empty() ? "" : "Accept: " + accept + "\r\n"));
    const auto answer = client.answer();
    EXPECT_EQ(answer[bhttp::field::vary], "Accept") << accept;
    return answer.body();
  };
  for (const auto* accept :
       {"application/activity+json", "text/html, Application/Activity+JSON;q=0.1", "application/activity+json; charset=utf-8",
        "application/ld+json; profile=\"https://example.org/ns\"", "application/ld+json;profile=\"https://a.example/x https://example.org/ns\"",
        "text/plain;note=\"a, b; \\\"c\", application/activity+json"})
    EXPECT_EQ(ask(accept), "actor") << accept;
  for (const auto* accept : {"", "*/*", "application/*", "text/html,application/xhtml+xml,*/*;q=0.8", "application/activity+json;q=0",
                             "application/activity+json;q=0.000", "application/ld+json", "application/ld+json;profile=\"https://example.org/other\"",
                             "text/plain;note=\"application/activity+json, application/activity+json\""})
    EXPECT_EQ(ask(accept), "page") << accept;
  Client client(served.port());
  client.send(get("/kept", "Accept: application/activity+json\r\n"));
  const auto kept = client.answer();
  EXPECT_EQ(kept.result(), Status::not_modified);
  EXPECT_EQ(kept[bhttp::field::vary], "Origin, Accept");
  // A HEAD is answered from where its GET would be, and a path with no limited route says nothing of Accept.
  Client head(served.port());
  head.send("HEAD /users/ann HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto page = head.head_answer();
  EXPECT_EQ(page.result(), Status::ok);
  EXPECT_EQ(page[bhttp::field::content_length], "4");
  EXPECT_EQ(page[bhttp::field::vary], "Accept");
  Client other(served.port());
  other.send(get("/elsewhere"));
  EXPECT_EQ(other.answer().count(bhttp::field::vary), 0u);
}

// (5e): a name a URL cannot carry is sent with one "~" before it; only on a route that asks for it.
TEST(HttpServer, ANameSentWithTheTildeEscapeIsReadOnARouteThatAsks) {
  Router router;
  const auto names = [](std::shared_ptr<Exchange> exchange) {
    Response response;
    for (const auto& [name, value] : exchange->parameters()) response.body += "[" + value + "]";
    exchange->respond(std::move(response));
  };
  RouteOptions marked;
  marked.dot_names = true;
  router.add(Verb::get, "/zones/{name}", names, marked);
  router.add(Verb::get, "/tails/{rest...}", names, marked);
  router.add(Verb::get, "/plain/{name}", names);
  Served served(std::move(router));
  Client client(served.port());
  const std::vector<std::pair<std::string, std::string>> pairs{{"~", ""},        {"~.", "."},      {"~..", ".."},      {"~~", "~"},    {"~~.", "~."},
                                                               {"~~..", "~.."},  {"~bob", "~bob"}, {"~foo.", "~foo."}, {"~~x", "~~x"}, {"...", "..."},
                                                               {"~...", "~..."}, {"a~", "a~"},     {"%7E.", "."}};
  for (const auto& [sent, read] : pairs) {
    client.send(get("/zones/" + sent));
    EXPECT_EQ(client.answer().body(), "[" + read + "]") << sent;
  }
  client.send(get("/tails/a/~./~~/b"));
  EXPECT_EQ(client.answer().body(), "[a/./~/b]");
  client.send(get("/plain/~."));
  EXPECT_EQ(client.answer().body(), "[~.]");
}

TEST(HttpServer, ALimitedRouteWithNoPageBehindItIs404ForWhatItDoesNotServe) {
  Router router;
  RouteOptions limited;
  limited.accept = {"application/activity+json"};
  router.add(Verb::get, "/users/{name}", says("actor"), limited);
  router.add(Verb::post, "/users/{name}", says("posted"));
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/users/ann", "Accept: text/html\r\n"));
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), Status::not_found);
  EXPECT_EQ(answer[bhttp::field::vary], "Accept");
}

// RFC 9112 3.2: an HTTP/1.1 request with no Host, and any with several or an invalid one, is answered 400 before any route
// or /health; an empty Host is a valid one, and HTTP/1.0 may leave it out.
TEST(HttpServer, AMissingRepeatedOrInvalidHostIs400) {
  Router router;
  router.add(Verb::get, "/thing", [](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.body = exchange->host();
    exchange->respond(std::move(response));
  });
  Served served(std::move(router));
  const auto status = [&](const std::string& request) {
    Client client(served.port());
    client.send(request);
    return client.answer().result();
  };
  EXPECT_EQ(status("GET /thing HTTP/1.1\r\n\r\n"), Status::bad_request);
  EXPECT_EQ(status("GET /missing HTTP/1.1\r\n\r\n"), Status::bad_request) << "before the route is looked for";
  EXPECT_EQ(status("GET /thing HTTP/1.1\r\nHost: a\r\nHost: a\r\n\r\n"), Status::bad_request);
  EXPECT_EQ(status("GET /thing HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n"), Status::bad_request);
  for (const auto* invalid : {"a b", "a/b", "a@b", "a:x", "[::1", "a:1:2", "a?", "%zz"})
    EXPECT_EQ(status("GET /thing HTTP/1.1\r\nHost: " + std::string(invalid) + "\r\n\r\n"), Status::bad_request) << invalid;
  EXPECT_EQ(status("GET /thing HTTP/1.0\r\nHost: a b\r\n\r\n"), Status::bad_request);
  const auto host = [&](const std::string& request) {
    Client client(served.port());
    client.send(request);
    const auto answer = client.answer();
    EXPECT_EQ(answer.result(), Status::ok) << request;
    return answer.body();
  };
  for (const auto* valid : {"example.com", "Example.COM:8443", "10.0.0.1", "10.0.0.1:80", "[::1]", "[::1]:443", "a-b.c_d~e%41!$&'()*+,;=", "host:"})
    EXPECT_EQ(host("GET /thing HTTP/1.1\r\nHost: " + std::string(valid) + "\r\n\r\n"), valid);
  EXPECT_EQ(host("GET /thing HTTP/1.1\r\nHost:\r\n\r\n"), "");
  EXPECT_EQ(host("GET /thing HTTP/1.0\r\n\r\n"), "") << "HTTP/1.0 may leave it out";
}

// RFC 9112 3.2.2: a target in absolute form is taken, and its authority is the request's host whatever Host says. A
// userinfo in it, another scheme, or no authority is 400.
TEST(HttpServer, AnAbsoluteFormTargetIsTakenAndItsAuthorityIsTheHost) {
  Router router;
  router.add(Verb::get, "/a/{name}", [](std::shared_ptr<Exchange> exchange) {
    json::array query;
    for (const auto& [name, value] : exchange->query()) query.emplace_back(json::array{json::string(name), json::string(value)});
    exchange->respond_json(Status::ok, json::object{{"host", exchange->host()}, {"path", exchange->path()}, {"query", std::move(query)}});
  });
  router.add(Verb::get, "/", [](std::shared_ptr<Exchange> exchange) {
    exchange->respond_json(Status::ok, json::object{{"host", exchange->host()}, {"path", exchange->path()}});
  });
  Served served(std::move(router));
  const auto answer = [&](const std::string& request) {
    Client client(served.port());
    client.send(request);
    return client.answer();
  };
  const auto asked = answer("GET http://Origin.example:8080/a/b%20c?x=1 HTTP/1.1\r\nHost: other\r\n\r\n");
  EXPECT_EQ(asked.result(), Status::ok);
  EXPECT_EQ(asked.body(), R"({"host":"Origin.example:8080","path":"/a/b c","query":[["x","1"]]})");
  EXPECT_EQ(answer("GET HTTPS://origin.example HTTP/1.1\r\nHost: other\r\n\r\n").body(), R"({"host":"origin.example","path":"/"})")
      << "no path is '/', and the scheme is any case";
  EXPECT_EQ(answer("GET http://origin.example?x HTTP/1.1\r\nHost: o\r\n\r\n").body(), R"({"host":"origin.example","path":"/"})");
  EXPECT_EQ(answer("GET http://[::1]:9/ HTTP/1.1\r\nHost: o\r\n\r\n").body(), R"({"host":"[::1]:9","path":"/"})");
  EXPECT_EQ(answer("GET http://origin.example/ HTTP/1.1\r\n\r\n").result(), Status::bad_request) << "HTTP/1.1 still sends Host";
  EXPECT_EQ(answer("GET http://origin.example/ HTTP/1.0\r\n\r\n").body(), R"({"host":"origin.example","path":"/"})");
  for (const auto* refused : {"http://user@origin.example/", "ftp://origin.example/", "http:///a/b", "http://a b/", "http:/a/b", "*", "origin.example:80"})
    EXPECT_EQ(answer("GET " + std::string(refused) + " HTTP/1.1\r\nHost: o\r\n\r\n").result(), Status::bad_request) << refused;
}

// A fallback is told whether only the method differed, and which would have matched (Lugh).
TEST(HttpServer, AFallbackIsToldWhatWouldHaveMatched) {
  Router router;
  router.add(Verb::post, "/login", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  router.fallback([](std::shared_ptr<Exchange> exchange, bool differs, std::vector<Verb> allowed) {
    Response response;
    response.status = Status::accepted;
    response.body = std::string(differs ? "differs" : "none") + ":" + std::to_string(allowed.size());
    exchange->respond(std::move(response));
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/login"));
  EXPECT_EQ(client.answer().body(), "differs:1");
  client.send(get("/nowhere"));
  EXPECT_EQ(client.answer().body(), "none:0");
}

TEST(HttpServer, APatternThatCannotMatchIsRefused) {
  Router router;
  const Handler nothing = [](std::shared_ptr<Exchange>) {};
  EXPECT_THROW(router.add(Verb::get, "relative", nothing), std::invalid_argument);
  EXPECT_THROW(router.add(Verb::get, "/{rest...}/more", nothing), std::invalid_argument);
  EXPECT_THROW(router.add(Verb::get, "/{a}/{a}", nothing), std::invalid_argument);
  EXPECT_THROW(router.add(Verb::get, "/{}", nothing), std::invalid_argument);
  EXPECT_NO_THROW(router.add(Verb::get, "/{a}/{b...}", nothing));
}

// --- The core's own answers --------------------------------------------------

TEST(HttpServer, AMalformedTargetOrHeadIs400) {
  Router router;
  router.add(Verb::get, "/{x}", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  Served served(std::move(router));
  Client escape(served.port());
  escape.send(get("/a%zz"));
  EXPECT_EQ(escape.answer().result(), Status::bad_request);
  EXPECT_TRUE(escape.ended());
  Client garbage(served.port());
  garbage.send("NOT HTTP AT ALL\r\n\r\n");
  EXPECT_EQ(garbage.answer().result(), Status::bad_request);
}

TEST(HttpServer, AHeadPastItsBoundsIs431) {
  Router router;
  router.add(Verb::get, "/", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  ServerOptions options;
  options.header_bytes = 1024;
  options.header_count = 3;
  Served served(std::move(router), options);
  Client large(served.port());
  large.send(get("/", "X-Big: " + std::string(2000, 'a') + "\r\n"));
  EXPECT_EQ(large.answer().result(), Status::request_header_fields_too_large);
  Client many(served.port());
  many.send(get("/", "A: 1\r\nB: 2\r\nC: 3\r\n"));
  EXPECT_EQ(many.answer().result(), Status::request_header_fields_too_large);
  Client fine(served.port());
  fine.send(get("/", "A: 1\r\n"));
  EXPECT_EQ(fine.answer().result(), Status::ok);
}

// The defaults (0.16.0): a head of 64 KiB and 256 fields, as AWS's load balancers take, past
// nginx's and Cloudflare's 32 KiB; one past either is 431.
TEST(HttpServer, TheDefaultHeadBoundsAre64KiBAnd256Fields) {
  Router router;
  router.add(Verb::get, "/", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  const ServerOptions options;
  EXPECT_EQ(options.header_bytes, 64u * 1024);
  EXPECT_EQ(options.header_count, 256u);
  Served served(std::move(router), options);
  Client large(served.port());
  large.send(get("/", "X-Big: " + std::string(60 * 1024, 'a') + "\r\n"));
  EXPECT_EQ(large.answer().result(), Status::ok);
  Client larger(served.port());
  larger.send(get("/", "X-Big: " + std::string(70 * 1024, 'a') + "\r\n"));
  EXPECT_EQ(larger.answer().result(), Status::request_header_fields_too_large);
  const auto fields = [](size_t count) {
    std::string out;
    for (size_t i = 0; i < count; ++i) out += "F" + std::to_string(i) + ": v\r\n";
    return out;
  };
  // With Host, 256 fields, then 257.
  Client many(served.port());
  many.send(get("/", fields(255)));
  EXPECT_EQ(many.answer().result(), Status::ok);
  Client too_many(served.port());
  too_many.send(get("/", fields(256)));
  EXPECT_EQ(too_many.answer().result(), Status::request_header_fields_too_large);
}

TEST(HttpServer, AHeadNotInByItsDeadlineIs408) {
  ServerOptions options;
  options.head_deadline = 200ms;
  Served served(Router{}, options);
  Client client(served.port());
  client.send("GET / HTTP/1.1\r\n");
  EXPECT_EQ(client.answer().result(), Status::request_timeout);
  EXPECT_TRUE(client.ended());
}

// The core's answers carry default_headers, and error_body's body when it is set (Lugh's JSON).
TEST(HttpServer, CoreAnswersCarryDefaultHeadersAndTheCallersBody) {
  ServerOptions options;
  options.default_headers.set("Strict-Transport-Security", "max-age=63072000");
  options.error_body = [](Status status, const std::string& reason) {
    Response response;
    response.status = status;
    response.headers.set(bhttp::field::content_type, "application/json");
    response.body = "{\"error\":\"" + reason + "\"}";
    return response;
  };
  Router router;
  router.add(Verb::get, "/own", [](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.headers.set("Strict-Transport-Security", "max-age=1");
    exchange->respond(std::move(response));
  });
  Served served(std::move(router), options);
  Client client(served.port());
  client.send(get("/missing"));
  const auto missing = client.answer();
  EXPECT_EQ(missing.result(), Status::not_found);
  EXPECT_EQ(missing["Strict-Transport-Security"], "max-age=63072000");
  EXPECT_EQ(missing.body(), "{\"error\":\"nothing is here\"}");
  Client own(served.port());
  own.send(get("/own"));
  EXPECT_EQ(own.answer()["Strict-Transport-Security"], "max-age=1");
}

// --- Bodies ------------------------------------------------------------------

TEST(HttpServer, AChunkedBodyIsReadWholeAndAnswered) {
  Router router;
  RouteOptions big;
  big.body_limit = 1 << 20;
  router.add(
      Verb::post, "/echo",
      [](std::shared_ptr<Exchange> exchange) {
        exchange->read_whole(1 << 20, [exchange](std::optional<std::string> body, std::string why) {
          Response response;
          response.body = body ? *body : "failed: " + why;
          exchange->respond(std::move(response));
        });
      },
      big);
  Served served(std::move(router));
  Client client(served.port());
  client.send("POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n");
  EXPECT_EQ(client.answer().body(), "hello world");
  // The connection goes on: the body was read to its end.
  client.send("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\n\r\nabc");
  EXPECT_EQ(client.answer().body(), "abc");
}

TEST(HttpServer, ABodyIsReadInPiecesOfAtMostTheRoomAsked) {
  Router router;
  router.add(Verb::put, "/pieces", [](std::shared_ptr<Exchange> exchange) {
    auto sizes = std::make_shared<std::string>();
    auto next = std::make_shared<std::function<void()>>();
    *next = [exchange, sizes, next] {
      exchange->read_body(4, [exchange, sizes, next](std::optional<std::string> piece, std::string) {
        if (!piece || piece->empty()) {
          Response response;
          response.body = *sizes;
          exchange->respond(std::move(response));
          *next = nullptr;
          return;
        }
        *sizes += std::to_string(piece->size());
        (*next)();
      });
    };
    (*next)();
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send("PUT /pieces HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n0123456789");
  EXPECT_EQ(client.answer().body(), "442");
}

TEST(HttpServer, ABodyPastTheRoutesLimitIs413) {
  Router router;
  RouteOptions small;
  small.body_limit = 8;
  router.add(
      Verb::post, "/small",
      [](std::shared_ptr<Exchange> exchange) {
        exchange->read_whole(1 << 20, [exchange](std::optional<std::string> body, std::string) {
          if (body) exchange->respond({});
        });
      },
      small);
  Served served(std::move(router));
  Client client(served.port());
  client.send("POST /small HTTP/1.1\r\nHost: x\r\nContent-Length: 20\r\n\r\n01234567890123456789");
  EXPECT_EQ(client.answer().result(), Status::payload_too_large);
  EXPECT_TRUE(client.ended());
}

// Expect: 100-continue is answered by the first read, and never when the handler answers without
// reading (Ilmarinen's 401 before a push).
TEST(HttpServer, OneHundredContinueComesWithTheFirstReadOnly) {
  Router router;
  router.add(Verb::post, "/read", [](std::shared_ptr<Exchange> exchange) {
    exchange->read_whole(1024, [exchange](std::optional<std::string> body, std::string) {
      Response response;
      response.body = body.value_or("none");
      exchange->respond(std::move(response));
    });
  });
  router.add(Verb::post, "/refuse", [](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.status = Status::unauthorized;
    exchange->respond(std::move(response));
  });
  Served served(std::move(router));
  Client reading(served.port());
  reading.send("POST /read HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nExpect: 100-continue\r\n\r\n");
  // The interim answer alone, a byte at a time, so nothing of the final one is taken with it.
  std::string interim;
  while (!interim.ends_with("\r\n\r\n")) {
    char byte;
    asio::read(reading.socket, asio::buffer(&byte, 1));
    interim += byte;
  }
  EXPECT_EQ(interim, "HTTP/1.1 100 Continue\r\n\r\n");
  reading.send("data");
  EXPECT_EQ(reading.answer().body(), "data");
  Client refused(served.port());
  refused.send("POST /refuse HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nExpect: 100-continue\r\n\r\n");
  const auto answer = refused.answer();
  EXPECT_EQ(answer.result(), Status::unauthorized);
  // The body was never read: the connection closes after the answer.
  EXPECT_TRUE(refused.ended());
}

// A failed 100 Continue write fails the read that asked for it, once: the handler is told, not left
// waiting (0.14.1's review). The link is severed before the read, so the write fails every time.
TEST(HttpServer, AFailedOneHundredContinueFailsTheReadOnce) {
  // Held weakly: the link must go with the server's io context, not outlive it.
  auto link = std::make_shared<std::weak_ptr<listen::MemoryLink>>();
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto told = std::make_shared<std::promise<bool>>();
  Router router;
  router.add(Verb::post, "/push", [link, calls, told](std::shared_ptr<Exchange> exchange) {
    if (auto held = link->lock()) held->sever();
    exchange->read_body(16, [calls, told, exchange](std::optional<std::string> piece, std::string) {
      if (calls->fetch_add(1) == 0) told->set_value(piece.has_value());
    });
  });
  {
    Served served(std::move(router));
    auto injected = served.listener.inject(served.io.context.get_executor());
    *link = injected.link;
    static const std::string request = "POST /push HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nExpect: 100-continue\r\n\r\n";
    std::promise<void> sent;
    asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
    sent.get_future().wait();
    auto future = told->get_future();
    ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
    EXPECT_FALSE(future.get());
  }
  // The server has stopped: nothing more can call it.
  EXPECT_EQ(calls->load(), 1);
}

// An answer given while the 100 Continue is still being written (Aonbharr, 2026-12-11: a server that
// drains answers 503 to a push it has begun to read). The link holds ten bytes, so the interim answer
// is part written when `answer` runs, every time. What the client is sent in all, and what the read
// was told.
struct Overlapped {
  std::optional<std::string> sent;
  std::string told;
};
Overlapped overlapped(std::function<void(std::shared_ptr<Exchange>)> answer) {
  auto told = std::make_shared<std::promise<std::string>>();
  Router router;
  router.add(Verb::post, "/push", [told, answer = std::move(answer)](std::shared_ptr<Exchange> exchange) {
    exchange->read_body(16, [told](std::optional<std::string> piece, std::string why) { told->set_value(piece ? "a piece" : why); });
    answer(std::move(exchange));
  });
  Overlapped out;
  Served served(std::move(router));
  listen::MemoryOptions narrow;
  narrow.capacity = 10;
  auto injected = served.listener.inject(served.io.context.get_executor(), narrow);
  static const std::string request = "POST /push HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nExpect: 100-continue\r\n\r\n";
  std::promise<void> asked;
  asio::async_write(*injected.client, asio::buffer(request), [&asked](boost::system::error_code, size_t) { asked.set_value(); });
  asked.get_future().wait();
  auto why = told->get_future();
  auto text = std::make_shared<std::string>();
  auto all = std::make_shared<std::promise<void>>();
  auto ended = all->get_future();
  // Until the server closes: the body was never read, so it does after its answer.
  asio::async_read(*injected.client, asio::dynamic_buffer(*text), [text, all](boost::system::error_code, size_t) { all->set_value(); });
  if (ended.wait_for(10s) == std::future_status::ready) out.sent = *text;
  if (why.wait_for(10s) == std::future_status::ready) out.told = why.get();
  return out;
}

constexpr std::string_view one_hundred = "HTTP/1.1 100 Continue\r\n\r\n";

TEST(HttpServer, AnAnswerGivenWhileTheOneHundredIsWrittenFollowsIt) {
  const auto got = overlapped([](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.status = Status::service_unavailable;
    response.body = "draining";
    exchange->respond(std::move(response));
  });
  ASSERT_TRUE(got.sent);
  EXPECT_TRUE(got.sent->starts_with(std::string(one_hundred) + "HTTP/1.1 503 ")) << *got.sent;
  EXPECT_TRUE(got.sent->ends_with("\r\n\r\ndraining")) << *got.sent;
  EXPECT_EQ(got.told, "the exchange is over");
}

TEST(HttpServer, AnAnswerBegunWhileTheOneHundredIsWrittenFollowsIt) {
  const auto got = overlapped([](std::shared_ptr<Exchange> exchange) {
    exchange->begin(Status::service_unavailable, {}, 8, [exchange](bool ok) {
      if (ok) exchange->write("draining", [exchange](bool) { exchange->end(); });
    });
  });
  ASSERT_TRUE(got.sent);
  EXPECT_TRUE(got.sent->starts_with(std::string(one_hundred) + "HTTP/1.1 503 ")) << *got.sent;
  EXPECT_TRUE(got.sent->ends_with("\r\n\r\ndraining")) << *got.sent;
  EXPECT_EQ(got.told, "the exchange is over");
}

TEST(HttpServer, AnExchangeDroppedWhileTheOneHundredIsWrittenIsAnswered500AfterIt) {
  const auto got = overlapped([](std::shared_ptr<Exchange>) {});
  ASSERT_TRUE(got.sent);
  EXPECT_TRUE(got.sent->starts_with(std::string(one_hundred) + "HTTP/1.1 500 ")) << *got.sent;
  EXPECT_EQ(got.told, "the exchange is over");
}

// The 100 Continue cannot be written and an answer waits for it: the handler is told its answer did
// not go.
TEST(HttpServer, AnAnswerHeldForAOneHundredThatFailsIsToldSo) {
  auto link = std::make_shared<std::weak_ptr<listen::MemoryLink>>();
  auto went = std::make_shared<std::promise<bool>>();
  Router router;
  router.add(Verb::post, "/push", [link, went](std::shared_ptr<Exchange> exchange) {
    if (auto held = link->lock()) held->sever();
    exchange->read_body(16, [](std::optional<std::string>, std::string) {});
    exchange->begin(Status::ok, {}, std::nullopt, [went, exchange](bool ok) { went->set_value(ok); });
  });
  Served served(std::move(router));
  auto injected = served.listener.inject(served.io.context.get_executor());
  *link = injected.link;
  static const std::string request = "POST /push HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nExpect: 100-continue\r\n\r\n";
  std::promise<void> sent;
  asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
  sent.get_future().wait();
  auto future = went->get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(future.get());
}

TEST(HttpServer, AnAnswerIsStreamedInPieces) {
  Router router;
  router.add(Verb::get, "/stream", [](std::shared_ptr<Exchange> exchange) {
    Headers headers;
    headers.set(bhttp::field::content_type, "text/plain");
    exchange->begin(Status::ok, std::move(headers), std::nullopt, [exchange](bool ok) {
      if (!ok) return;
      exchange->write("one ", [exchange](bool) { exchange->write("two", [exchange](bool) { exchange->end(); }); });
    });
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/stream"));
  const auto answer = client.answer();
  EXPECT_TRUE(answer.chunked());
  EXPECT_EQ(answer.body(), "one two");
  // Keep-alive after a streamed answer.
  client.send(get("/stream"));
  EXPECT_EQ(client.answer().body(), "one two");
}

TEST(HttpServer, HeadAnswersTheLengthAndNoBody) {
  Router router;
  router.add(Verb::head, "/doc", [](std::shared_ptr<Exchange> exchange) {
    Response response;
    response.body = "twelve bytes";
    exchange->respond(std::move(response));
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send("HEAD /doc HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto answer = client.head_answer();
  EXPECT_EQ(answer.result(), Status::ok);
  EXPECT_EQ(answer[bhttp::field::content_length], "12");
}

// --- Exchanges ---------------------------------------------------------------

TEST(HttpServer, AnExchangeDroppedUnansweredIs500AndASecondAnswerDoesNothing) {
  Router router;
  router.add(Verb::get, "/drop", [](std::shared_ptr<Exchange>) {});
  router.add(Verb::get, "/twice", [](std::shared_ptr<Exchange> exchange) {
    Response first;
    first.body = "first";
    exchange->respond(std::move(first));
    Response second;
    second.body = "second";
    exchange->respond(std::move(second));
  });
  Served served(std::move(router));
  Client dropped(served.port());
  dropped.send(get("/drop"));
  EXPECT_EQ(dropped.answer().result(), Status::internal_server_error);
  Client twice(served.port());
  twice.send(get("/twice"));
  EXPECT_EQ(twice.answer().body(), "first");
  twice.send(get("/twice"));
  EXPECT_EQ(twice.answer().body(), "first");
}

// An exchange answered and held (a completion that captured it, released later) must not answer the
// next request on its connection when it is released (Ilmarinen, 2026-12-06: a git clone's ls-refs
// met the 500 its info/refs exchange's late release wrote; 0.14.1). Both releases are posted to the
// strand before the next answer, so the order is fixed, not raced.
TEST(HttpServer, AnExchangeReleasedAfterItsAnswerLeavesTheNextRequestToItsOwnHandler) {
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  Router router;
  router.add(Verb::get, "/held", [held](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    *held = std::move(exchange);
  });
  router.add(Verb::get, "/next", [held](std::shared_ptr<Exchange> exchange) {
    held->reset();
    Response accepted;
    accepted.status = Status::accepted;
    exchange->respond(std::move(accepted));
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/held"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  client.send(get("/next"));
  EXPECT_EQ(client.answer().result(), Status::accepted);
}

// An exchange keeps its own request's head, client and scheme: read after its answer, while the
// connection's next request is in flight, it still names its own (0.14.1's review). The read is made
// in the next request's handler, so the order is fixed.
TEST(HttpServer, AnExchangeKeepsItsOwnHeadAfterItsAnswer) {
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  Router router;
  router.add(Verb::get, "/held", [held](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    *held = std::move(exchange);
  });
  router.add(Verb::get, "/next", [held](std::shared_ptr<Exchange> exchange) {
    const auto& stale = **held;
    Response seen;
    seen.body = std::string(stale.head().target()) + " " + std::string(stale.head()["X-Mark"]) + " " + stale.scheme() + " " + stale.client().to_string();
    held->reset();
    exchange->respond(std::move(seen));
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/held", "X-Mark: one\r\n"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  client.send(get("/next", "X-Mark: two\r\n"));
  EXPECT_EQ(client.answer().body(), "/held one http 127.0.0.1");
}

TEST(HttpServer, AnExchangeCalledAfterItsAnswerTouchesNothingOfTheNextRequest) {
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto written = std::make_shared<std::promise<bool>>();
  auto read = std::make_shared<std::promise<std::string>>();
  Router router;
  router.add(Verb::get, "/held", [held](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    *held = std::move(exchange);
  });
  router.add(Verb::post, "/next", [held, written, read](std::shared_ptr<Exchange> exchange) {
    auto stale = *held;
    Response late;
    late.body = "stale";
    stale->respond(std::move(late));
    stale->begin(Status::ok, {}, std::nullopt, {});
    stale->write("stale", [written](bool ok) { written->set_value(ok); });
    stale->end();
    stale->read_body(16, [read](std::optional<std::string> piece, std::string why) { read->set_value(piece ? "read " + *piece : why); });
    stale->read_whole(16, [](std::optional<std::string>, std::string) {});
    exchange->read_whole(16, [exchange](std::optional<std::string> body, std::string) {
      Response own;
      own.body = "next " + body.value_or("nothing");
      exchange->respond(std::move(own));
    });
  });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/held"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  client.send("POST /next HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\nbody");
  EXPECT_EQ(client.answer().body(), "next body");
  auto told = written->get_future();
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(told.get());
  auto answered = read->get_future();
  ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(answered.get(), "the exchange is over");
  held->reset();
}

// Lir, 2026-12-06 (0.14.1): a dropped exchange is a handler's fault, so each is logged WARN, with
// the method and the path and never the query or a field; one dropped after its answer is not.
TEST(HttpServer, AnExchangeDroppedUnansweredIsLoggedWithItsMethodAndPathOnly) {
  auto sink = std::make_shared<test::RecordingSink>();
  Router router;
  router.add(Verb::get, "/drop/{name}", [](std::shared_ptr<Exchange>) {});
  router.add(Verb::get, "/half", [](std::shared_ptr<Exchange> exchange) { exchange->begin(Status::ok, {}, std::nullopt, {}); });
  router.add(Verb::get, "/answered", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  Served served(std::move(router), status::ScopedLogger(sink, "http"));
  Client dropped(served.port());
  dropped.send(get("/drop/a%20b?token=hidden", "Authorization: Bearer hidden\r\n"));
  EXPECT_EQ(dropped.answer().result(), Status::internal_server_error);
  EXPECT_EQ(sink->count(status::LogLevel::warn, "GET /drop/a b: the exchange was dropped unanswered; answered 500"), 1u);
  Client half(served.port());
  half.send(get("/half"));
  boost::system::error_code error;
  char byte;
  while (!error) half.socket.read_some(asio::buffer(&byte, 1), error);
  EXPECT_EQ(sink->count(status::LogLevel::warn, "GET /half: the exchange was dropped before its answer ended; the connection is closed"), 1u);
  Client answered(served.port());
  answered.send(get("/answered"));
  EXPECT_EQ(answered.answer().result(), Status::ok);
  answered.send(get("/answered"));
  EXPECT_EQ(answered.answer().result(), Status::ok);
  EXPECT_EQ(sink->lines(status::LogLevel::warn).size(), 2u);
  EXPECT_EQ(sink->text().find("hidden"), std::string::npos);
}

// An io whose threads run on past an exception that escapes a handler, counting each, so a throw
// the server does not catch is a failed expectation here rather than the end of the test binary.
struct CountingIo {
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::atomic<int> escaped{0};
  std::vector<std::thread> threads;
  CountingIo() {
    for (int i = 0; i < 2; ++i)
      threads.emplace_back([this] {
        for (;;) {
          try {
            context.run();
            return;
          } catch (...) {
            ++escaped;
          }
        }
      });
  }
  ~CountingIo() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

// A server on a CountingIo, logging to a recording sink.
struct GuardedServed {
  CountingIo io;
  listen::StreamListener listener{io.context, plain(), &real_time};
  std::shared_ptr<test::RecordingSink> sink = std::make_shared<test::RecordingSink>();
  std::unique_ptr<Server> server;
  explicit GuardedServed(Router router) {
    ServerOptions options;
    options.time = &real_time;
    server = std::make_unique<Server>(io.context.get_executor(), std::move(options), std::move(router), nullptr, status::ScopedLogger(sink, "http"));
    server->serve(listener);
  }
  ~GuardedServed() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener.stop();
  }
  uint16_t port() const { return listener.port(); }
};

// Ilmarinen, 2026-12-13 (0.16.0): a handler that throws as it starts is the handler's fault, not
// the node's. Before its answer has begun it is a 500, logged ERROR with the method, the path and
// what was thrown (never the query or a field), counted, and the server serves on.
TEST(HttpServer, AHandlerThatThrowsBeforeItsAnswerIs500AndTheServerServesOn) {
  Router router;
  router.add(Verb::get, "/throw/{name}", [](std::shared_ptr<Exchange>) -> void { throw std::runtime_error("boom"); });
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  GuardedServed served(std::move(router));
  Client thrown(served.port());
  thrown.send(get("/throw/a%20b?token=hidden", "Authorization: Bearer hidden\r\n"));
  EXPECT_EQ(thrown.answer().result(), Status::internal_server_error);
  EXPECT_TRUE(thrown.ended());
  Client next(served.port());
  next.send(get("/quick"));
  EXPECT_EQ(next.answer().result(), Status::ok);
  EXPECT_EQ(served.io.escaped.load(), 0);
  EXPECT_EQ(served.sink->count(status::LogLevel::error, "GET /throw/a b: the handler threw std::runtime_error: boom; answered 500"), 1u);
  EXPECT_EQ(served.sink->lines(status::LogLevel::error).size(), 1u);
  EXPECT_EQ(served.sink->lines(status::LogLevel::warn).size(), 0u);
  EXPECT_EQ(served.server->handler_throws(), 1u);
  EXPECT_EQ(served.sink->text().find("hidden"), std::string::npos);
}

// One whose answer had begun cannot be answered again: that connection is aborted, and the next
// connection is served.
TEST(HttpServer, AHandlerThatThrowsAfterItsAnswerBeganAbortsItsConnection) {
  Router router;
  router.add(Verb::get, "/late", [](std::shared_ptr<Exchange> exchange) {
    exchange->begin(Status::ok, {}, std::nullopt, {});
    throw std::logic_error("late");
  });
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  GuardedServed served(std::move(router));
  Client late(served.port());
  late.send(get("/late"));
  boost::system::error_code error;
  char byte;
  while (!error) late.socket.read_some(asio::buffer(&byte, 1), error);
  Client next(served.port());
  next.send(get("/quick"));
  EXPECT_EQ(next.answer().result(), Status::ok);
  EXPECT_EQ(served.io.escaped.load(), 0);
  EXPECT_EQ(served.sink->count(status::LogLevel::error, "GET /late: the handler threw std::logic_error: late after its answer began; the connection is closed"),
            1u);
  EXPECT_EQ(served.sink->lines(status::LogLevel::warn).size(), 0u);
  EXPECT_EQ(served.server->handler_throws(), 1u);
}

// One that had answered whole is logged and counted; its answer stands, and its connection serves on.
TEST(HttpServer, AHandlerThatThrowsAfterItsAnswerLeavesTheAnswerAndTheConnection) {
  Router router;
  router.add(Verb::get, "/done", [](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    throw std::runtime_error("after");
  });
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  GuardedServed served(std::move(router));
  Client client(served.port());
  client.send(get("/done"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  client.send(get("/quick"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  EXPECT_EQ(served.io.escaped.load(), 0);
  EXPECT_EQ(served.sink->count(status::LogLevel::error, "GET /done: the handler threw std::runtime_error: after after its answer"), 1u);
  EXPECT_EQ(served.server->handler_throws(), 1u);
}

// What is not a std::exception is named by its type; a fallback is guarded as a route is.
TEST(HttpServer, AThrowThatIsNoStandardExceptionIsNamedByItsType) {
  Router router;
  router.fallback([](std::shared_ptr<Exchange>, bool, std::vector<Verb>) -> void { throw 42; });
  GuardedServed served(std::move(router));
  for (int i = 0; i < 2; ++i) {
    Client client(served.port());
    client.send(get("/anything"));
    EXPECT_EQ(client.answer().result(), Status::internal_server_error);
  }
  EXPECT_EQ(served.io.escaped.load(), 0);
  EXPECT_EQ(served.sink->count(status::LogLevel::error, "GET /anything: the handler threw int; answered 500"), 2u);
  EXPECT_EQ(served.server->handler_throws(), 2u);
}

TEST(HttpServer, PastTheInFlightBoundIs503WithRetryAfter) {
  auto held = std::make_shared<std::promise<std::shared_ptr<Exchange>>>();
  Router router;
  router.add(Verb::get, "/hold", [held](std::shared_ptr<Exchange> exchange) { held->set_value(exchange); });
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  ServerOptions options;
  options.in_flight = 1;
  Served served(std::move(router), options);
  Client holder(served.port());
  holder.send(get("/hold"));
  auto exchange = held->get_future().get();
  EXPECT_EQ(served.server->in_flight(), 1u);
  Client turned(served.port());
  turned.send(get("/quick"));
  const auto answer = turned.answer();
  EXPECT_EQ(answer.result(), Status::service_unavailable);
  EXPECT_EQ(answer[bhttp::field::retry_after], "1");
  exchange->respond({});
  EXPECT_EQ(holder.answer().result(), Status::ok);
}

// However an exchange ends, its place in the in-flight bound is given back: else every client that
// goes away in the middle of an answer takes one for good, until the server answers nothing but 503.
TEST(HttpServer, AnExchangeEndedByItsDeadlineGivesItsPlaceBack) {
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  Router router;
  RouteOptions quick;
  quick.idle = 100ms;
  router.add(Verb::get, "/stall", [held](std::shared_ptr<Exchange> exchange) { *held = exchange; }, quick);
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  ServerOptions options;
  options.in_flight = 1;
  Served served(std::move(router), options);
  Client stalled(served.port());
  stalled.send(get("/stall"));
  EXPECT_TRUE(stalled.ended());
  EXPECT_EQ(served.server->in_flight(), 0u);
  Client next(served.port());
  next.send(get("/quick"));
  EXPECT_EQ(next.answer().result(), Status::ok);
  held->reset();
}

TEST(HttpServer, AnExchangeWhoseClientWentAwayGivesItsPlaceBack) {
  auto link = std::make_shared<std::weak_ptr<listen::MemoryLink>>();
  auto wrote = std::make_shared<std::promise<bool>>();
  Router router;
  router.add(Verb::get, "/stream", [link, wrote](std::shared_ptr<Exchange> exchange) {
    exchange->begin(Status::ok, {}, std::nullopt, [link, wrote, exchange](bool) {
      if (auto held = link->lock()) held->sever();
      exchange->write("gone", [wrote, exchange](bool ok) { wrote->set_value(ok); });
    });
  });
  Served served(std::move(router));
  auto injected = served.listener.inject(served.io.context.get_executor());
  *link = injected.link;
  static const std::string request = get("/stream");
  std::promise<void> sent;
  asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
  sent.get_future().wait();
  auto future = wrote->get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(future.get());
  EXPECT_EQ(served.server->in_flight(), 0u);
}

TEST(HttpServer, AnAnswerDroppedUnendedGivesItsPlaceBack) {
  Router router;
  router.add(Verb::get, "/begun", [](std::shared_ptr<Exchange> exchange) { exchange->begin(Status::ok, {}, std::nullopt, [exchange](bool) {}); });
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/begun"));
  bhttp::response<bhttp::string_body> answer;
  boost::system::error_code error;
  bhttp::read(client.socket, client.buffer, answer, error);
  EXPECT_TRUE(error);
  EXPECT_EQ(served.server->in_flight(), 0u);
}

// The same over more exchanges than may be in flight at once, for each way one can end without its
// whole answer written: the server still answers after. `end_one` ends one, and says whether it did.
void expect_still_answering(Served& served, const std::function<bool()>& end_one) {
  constexpr int many = 300;
  ASSERT_LT(ServerOptions{}.in_flight, static_cast<size_t>(many));
  for (int i = 0; i < many; ++i) ASSERT_TRUE(end_one()) << "exchange " << i + 1;
  EXPECT_EQ(served.server->in_flight(), 0u);
  Client next(served.port());
  next.send(get("/quick"));
  EXPECT_EQ(next.answer().result(), Status::ok);
  // Once every connection has gone, so has everything that could give a place back twice, which would
  // take the count below zero and lift the bound.
  std::promise<void> stopped;
  served.server->stop([&] { stopped.set_value(); });
  ASSERT_EQ(stopped.get_future().wait_for(10s), std::future_status::ready);
  EXPECT_EQ(served.server->in_flight(), 0u);
}

void add_quick(Router& router) {
  router.add(Verb::get, "/quick", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
}

// An exchange its handler keeps and never answers.
struct Kept {
  std::mutex mutex;
  std::shared_ptr<Exchange> exchange;
  void keep(std::shared_ptr<Exchange> next) {
    std::lock_guard lock(mutex);
    exchange.swap(next);
  }
};

void expect_still_answering_after_stalls(RouteOptions bounds) {
  auto kept = std::make_shared<Kept>();
  Router router;
  router.add(Verb::get, "/stall", [kept](std::shared_ptr<Exchange> exchange) { kept->keep(std::move(exchange)); }, bounds);
  add_quick(router);
  Served served(std::move(router));
  expect_still_answering(served, [&] {
    Client client(served.port());
    client.send(get("/stall"));
    const bool ended = client.ended();
    kept->keep(nullptr);
    return ended;
  });
}

TEST(HttpServer, ManyExchangesEndedByTheirIdleDeadlineLeaveTheServerAnswering) {
  RouteOptions bounds;
  bounds.idle = 1ms;
  expect_still_answering_after_stalls(bounds);
}

TEST(HttpServer, ManyExchangesEndedByTheirTotalDeadlineLeaveTheServerAnswering) {
  RouteOptions bounds;
  bounds.total = 1ms;
  expect_still_answering_after_stalls(bounds);
}

// Exchanges one at a time, each on an in-memory link of its own that its handler can sever; the
// handler calls over() when the exchange has ended.
struct Severing {
  std::shared_ptr<std::weak_ptr<listen::MemoryLink>> link = std::make_shared<std::weak_ptr<listen::MemoryLink>>();
  std::shared_ptr<std::function<void()>> tell = std::make_shared<std::function<void()>>();

  void sever() const {
    if (auto held = link->lock()) held->sever();
  }
  void over() const {
    const auto told = *tell;
    told();
  }
  // Sends `request` and waits for over(): the client's end, or none when it was never called.
  std::unique_ptr<listen::Carrier> one(Served& served, const std::string& request, size_t capacity = 256 * 1024) const {
    auto ended = std::make_shared<std::promise<void>>();
    auto future = ended->get_future();
    *tell = [ended] { ended->set_value(); };
    listen::MemoryOptions options;
    options.capacity = capacity;
    auto injected = served.listener.inject(served.io.context.get_executor(), options);
    *link = injected.link;
    std::promise<void> sent;
    asio::async_write(*injected.client, asio::buffer(request), [&sent](boost::system::error_code, size_t) { sent.set_value(); });
    sent.get_future().wait();
    if (future.wait_for(10s) != std::future_status::ready) return nullptr;
    return std::move(injected.client);
  }
};

TEST(HttpServer, ManyStreamedAnswersWhoseClientsWentAwayLeaveTheServerAnswering) {
  const Severing severing;
  Router router;
  router.add(Verb::get, "/stream", [severing](std::shared_ptr<Exchange> exchange) {
    exchange->begin(Status::ok, {}, std::nullopt, [severing, exchange](bool) {
      severing.sever();
      exchange->write("gone", [severing, exchange](bool ok) {
        if (!ok) severing.over();
      });
    });
  });
  add_quick(router);
  Served served(std::move(router));
  expect_still_answering(served, [&] { return severing.one(served, get("/stream")) != nullptr; });
}

// The client goes before its body has come, and before its 100 Continue could be written.
TEST(HttpServer, ManyBodiesWhoseClientsWentAwayLeaveTheServerAnswering) {
  for (const std::string expect : {"", "Expect: 100-continue\r\n"}) {
    SCOPED_TRACE(expect);
    const Severing severing;
    Router router;
    router.add(Verb::post, "/push", [severing](std::shared_ptr<Exchange> exchange) {
      severing.sever();
      exchange->read_body(16, [severing, exchange](std::optional<std::string> piece, std::string) {
        if (!piece) severing.over();
      });
    });
    add_quick(router);
    Served served(std::move(router));
    const auto request = "POST /push HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n" + expect + "\r\n";
    expect_still_answering(served, [&] { return severing.one(served, request) != nullptr; });
  }
}

TEST(HttpServer, ManyAnswersDroppedUnendedLeaveTheServerAnswering) {
  Router router;
  router.add(Verb::get, "/begun", [](std::shared_ptr<Exchange> exchange) { exchange->begin(Status::ok, {}, std::nullopt, [exchange](bool) {}); });
  add_quick(router);
  Served served(std::move(router));
  expect_still_answering(served, [&] {
    Client client(served.port());
    client.send(get("/begun"));
    bhttp::response<bhttp::string_body> answer;
    boost::system::error_code error;
    bhttp::read(client.socket, client.buffer, answer, error);
    return error && answer.result() == Status::ok;
  });
}

// The core's own answers in a handler's place.
TEST(HttpServer, ManyBodiesTheCoreRefusesLeaveTheServerAnswering) {
  Router router;
  RouteOptions small;
  small.body_limit = 2;
  const Handler reads = [](std::shared_ptr<Exchange> exchange) { exchange->read_body(16, [exchange](std::optional<std::string>, std::string) {}); };
  router.add(Verb::post, "/push", reads, small);
  add_quick(router);
  Served served(std::move(router));
  expect_still_answering(served, [&] {
    Client large(served.port());
    large.send("POST /push HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\nbody");
    Client malformed(served.port());
    malformed.send("POST /push HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\nnot a size\r\n");
    return large.answer().result() == Status::payload_too_large && large.ended() && malformed.answer().result() == Status::bad_request && malformed.ended();
  });
}

// An exchange with two reasons to end: its client takes ten bytes of the answer and no more, so the
// idle deadline ends it with a write in hand, and that write then fails. Its place goes back once.
TEST(HttpServer, AnExchangeThatEndsTwiceGivesItsPlaceBackOnce) {
  const Severing severing;
  Router router;
  RouteOptions quick;
  quick.idle = 1ms;
  const Handler whole = [severing](std::shared_ptr<Exchange> exchange) {
    exchange->respond({});
    severing.over();
  };
  const Handler streamed = [severing](std::shared_ptr<Exchange> exchange) {
    exchange->begin(Status::ok, {}, std::nullopt, [severing, exchange](bool ok) {
      if (!ok) severing.over();
    });
  };
  router.add(Verb::get, "/whole", whole, quick);
  router.add(Verb::get, "/streamed", streamed, quick);
  Served served(std::move(router));
  const auto first = severing.one(served, get("/streamed"), 10);
  EXPECT_TRUE(first);
  EXPECT_EQ(served.server->in_flight(), 0u);
  const auto second = severing.one(served, get("/whole"), 10);
  EXPECT_TRUE(second);
  std::promise<void> stopped;
  served.server->stop([&] { stopped.set_value(); });
  ASSERT_EQ(stopped.get_future().wait_for(10s), std::future_status::ready);
  EXPECT_EQ(served.server->in_flight(), 0u);
}

TEST(HttpServer, AnExchangeWithNoProgressForItsIdleDeadlineIsClosed) {
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  Router router;
  RouteOptions quick;
  quick.idle = 200ms;
  router.add(
      Verb::get, "/stall",
      [held, arrived](std::shared_ptr<Exchange> exchange) {
        *held = exchange;
        arrived->set_value();
      },
      quick);
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/stall"));
  arrived->get_future().wait();
  EXPECT_TRUE(client.ended());
  // The route's handler holds the exchange, which holds its connection, which holds the server's
  // routes: let it go, or the cycle outlives the test (hosted CI's ASan, 2026-12-01).
  held->reset();
}

TEST(HttpServer, AnExchangeIsClosedAtItsTotalDeadlineThoughItProgresses) {
  Router router;
  RouteOptions bounded;
  bounded.total = 300ms;
  router.add(
      Verb::get, "/drip",
      [](std::shared_ptr<Exchange> exchange) {
        exchange->begin(Status::ok, {}, std::nullopt, [exchange](bool) {
          auto drip = std::make_shared<std::function<void(bool)>>();
          *drip = [exchange, drip](bool ok) {
            if (!ok) {
              *drip = nullptr;
              return;
            }
            std::this_thread::sleep_for(20ms);
            exchange->write("x", *drip);
          };
          (*drip)(true);
        });
      },
      bounded);
  Served served(std::move(router));
  Client client(served.port());
  client.send(get("/drip"));
  bhttp::response<bhttp::string_body> answer;
  boost::system::error_code error;
  bhttp::read(client.socket, client.buffer, answer, error);
  EXPECT_TRUE(error);
}

// --- The two bounds, on stepped time (0.16.0) -----------------------------------

// Reads from `client` until `text` has come, or it ends; ten seconds of real time bound a hang and never
// prove anything.
bool read_until(Client& client, std::string& seen, const std::string& text) {
  const auto until = std::chrono::steady_clock::now() + 10s;
  while (seen.find(text) == std::string::npos) {
    std::array<char, 65536> chunk;
    std::optional<std::pair<boost::system::error_code, size_t>> got;
    client.socket.async_read_some(asio::buffer(chunk), [&](boost::system::error_code error, size_t size) { got.emplace(error, size); });
    client.io.restart();
    client.io.run_until(until);
    if (!got) {
      client.socket.cancel();
      client.io.restart();
      client.io.run();
      return false;
    }
    if (got->first) return false;
    seen.append(chunk.data(), got->second);
  }
  return true;
}

// Reads what has come, adding its size to `taken`: false on an error or when nothing came in ten seconds
// of real time.
bool read_some_within(Client& client, size_t& taken) {
  std::array<char, 65536> chunk;
  std::optional<std::pair<boost::system::error_code, size_t>> got;
  client.socket.async_read_some(asio::buffer(chunk), [&](boost::system::error_code error, size_t size) { got.emplace(error, size); });
  client.io.restart();
  client.io.run_until(std::chrono::steady_clock::now() + 10s);
  if (!got) {
    client.socket.cancel();
    client.io.restart();
    client.io.run();
    return false;
  }
  taken += got->second;
  return !got->first;
}

// Whether the server closes `client` within ten seconds of real time: only an end or an error says so,
// never the ten seconds passing.
bool closed_within(Client& client) {
  const auto until = std::chrono::steady_clock::now() + 10s;
  for (;;) {
    std::array<char, 65536> chunk;
    std::optional<boost::system::error_code> got;
    client.socket.async_read_some(asio::buffer(chunk), [&](boost::system::error_code error, size_t) { got.emplace(error); });
    client.io.restart();
    client.io.run_until(until);
    if (!got) {
      client.socket.cancel();
      client.io.restart();
      client.io.run();
      return false;
    }
    if (*got) return true;
  }
}

// A streamed answer held by the test: begun on arrival, `then` told once its head is written.
struct Holding {
  std::shared_ptr<std::shared_ptr<Exchange>> held = std::make_shared<std::shared_ptr<Exchange>>();
  std::shared_ptr<std::promise<bool>> begun = std::make_shared<std::promise<bool>>();
  Handler handler() const {
    return [held = held, begun = begun](std::shared_ptr<Exchange> exchange) {
      *held = exchange;
      exchange->begin(Status::ok, {}, std::nullopt, [begun](bool ok) { begun->set_value(ok); });
    };
  }
};

// Lets a held exchange go before the server is destroyed: declared after it, so it runs first, on every
// way out of the test. The exchange holds its connection, which the server must outlive.
struct Letting {
  std::shared_ptr<std::shared_ptr<Exchange>> held;
  ~Letting() { held->reset(); }
};

// The wire bound runs only while something is pending: a stream with nothing to say outlives it.
TEST(HttpServer, AQuietStreamWithNothingPendingOutlivesItsIdle) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  const Holding holding;
  Router router;
  RouteOptions quiet;
  quiet.idle = 1s;
  quiet.handler_idle = 0ms;
  router.add(Verb::get, "/events", holding.handler(), quiet);
  Served served(std::move(router), options);
  const Letting letting{holding.held};
  Client client(served.port());
  client.send(get("/events"));
  ASSERT_TRUE(holding.begun->get_future().get());
  std::string seen;
  ASSERT_TRUE(read_until(client, seen, "\r\n\r\n"));
  time.advance(10s);
  std::promise<bool> wrote;
  (*holding.held)->write("late", [&](bool ok) { wrote.set_value(ok); });
  EXPECT_TRUE(wrote.get_future().get());
  EXPECT_TRUE(read_until(client, seen, "late"));
}

// A write its client does not take ends at the wire bound, though the handler bound is off, and while the client
// takes bytes each counts as progress, the bound running from the last. Over a socket this could not be told: the
// kernel took bytes after the bound was armed and before the clock moved, which moved its start on (finding (c),
// 2026-12-15). Over a memory link of 64 KiB the server's write fills the link and waits, so bytes move only when
// the test takes them. Each step of 400 ms takes a link's worth, which the server can only have written at that
// step's time or later, so the bound never sees more than a step without progress; after the last take nothing
// moves, and the write ends no sooner than an idle after it.
TEST(HttpServer, AWriteItsClientDoesNotTakeEndsAtItsIdle) {
  constexpr size_t link = 64 * 1024;
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto wrote = std::make_shared<std::promise<bool>>();
  auto ended_at = std::make_shared<contract::TimePoint>();
  Router router;
  RouteOptions quiet;
  quiet.idle = 1s;
  quiet.handler_idle = 0ms;
  router.add(
      Verb::get, "/events",
      [wrote, ended_at, &time](std::shared_ptr<Exchange> exchange) {
        exchange->begin(Status::ok, {}, std::nullopt, [wrote, ended_at, exchange, &time](bool) {
          exchange->write(std::string(16 * link, 'x'), [wrote, ended_at, exchange, &time](bool ok) {
            *ended_at = time.now();
            wrote->set_value(ok);
          });
        });
      },
      quiet);
  Served served(std::move(router), options);
  listen::MemoryOptions narrow;
  narrow.capacity = link;
  auto injected = served.listener.inject(served.io.context.get_executor(), narrow);
  const auto request = get("/events");
  auto asked = std::make_shared<std::promise<void>>();
  asio::async_write(*injected.client, asio::buffer(request), [asked](boost::system::error_code, size_t) { asked->set_value(); });
  ASSERT_EQ(asked->get_future().wait_for(10s), std::future_status::ready);
  auto into = std::make_shared<std::vector<char>>(link);
  // A link's worth, which the server writes only as the client makes room.
  const auto take = [&] {
    auto got = std::make_shared<std::promise<boost::system::error_code>>();
    asio::async_read(*injected.client, asio::buffer(*into), asio::transfer_exactly(link),
                     [got, into](boost::system::error_code error, size_t) { got->set_value(error); });
    auto future = got->get_future();
    return future.wait_for(10s) == std::future_status::ready && !future.get();
  };
  auto told = wrote->get_future();
  ASSERT_TRUE(take()) << "the head and the start of the piece";
  for (int step = 0; step < 8; ++step) {
    time.advance(400ms);
    ASSERT_TRUE(take()) << "step " << step << ": the write ended while its client took bytes";
  }
  ASSERT_NE(told.wait_for(0s), std::future_status::ready) << "the piece is still pending";
  const auto last_taken = time.now();
  for (int step = 0; step < 50 && told.wait_for(20ms) != std::future_status::ready; ++step) time.advance(100ms);
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(told.get());
  EXPECT_GE(*ended_at - last_taken, contract::Clock::duration(1s)) << "ended sooner than an idle after the last progress";
}

// Progress is counted as bytes go, not only when a piece completes: a client that keeps taking one large
// piece is never cut off, however long the piece takes.
TEST(HttpServer, AClientThatKeepsTakingALargePieceIsNotCutOff) {
  // More than the eight steps take with what the kernel holds, so the piece is pending throughout them.
  constexpr size_t large = 96 * 1024 * 1024;
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto wrote = std::make_shared<std::promise<bool>>();
  Router router;
  RouteOptions quiet;
  quiet.idle = 1s;
  quiet.handler_idle = 0ms;
  router.add(
      Verb::get, "/events",
      [wrote](std::shared_ptr<Exchange> exchange) {
        exchange->begin(Status::ok, {}, std::nullopt, [wrote, exchange](bool) {
          exchange->write(std::string(large, 'x'), [wrote, exchange](bool ok) {
            wrote->set_value(ok);
            exchange->end();
          });
        });
      },
      quiet);
  Served served(std::move(router), options);
  Client client(served.port(), 64 * 1024);
  client.send(get("/events"));
  std::string seen;
  ASSERT_TRUE(read_until(client, seen, "\r\n\r\n"));
  size_t taken = seen.size();
  auto told = wrote->get_future();
  const auto written = [&] { return told.wait_for(0s) == std::future_status::ready; };
  // Eight steps of 400 ms, more than three idles, with the piece pending throughout. Each step the client
  // takes 8 MiB, twice the largest send buffer a kernel grows (tcp_wmem's 4 MiB), with its own receive
  // buffer pinned small, so the server's write is woken; then it stops, so the write returns and counts
  // its progress, which the step waits for. A client that never paused would keep one send copying the
  // whole piece, and one whose receive buffer grew (to tcp_rmem's 32 MiB) might never wake it.
  for (int step = 0; step < 8; ++step) {
    ASSERT_FALSE(written()) << "step " << step << ": the piece is no longer pending";
    time.advance(400ms);
    const auto counted = time.reads();
    const size_t to = taken + 8 * 1024 * 1024;
    while (taken < to) ASSERT_TRUE(read_some_within(client, taken)) << "step " << step;
    ASSERT_TRUE(time.await_reads(counted + 1, 10s)) << "step " << step << ": no progress counted";
  }
  while (!written()) ASSERT_TRUE(read_some_within(client, taken));
  EXPECT_TRUE(told.get());
  // Told once the last bytes are handed to the kernel: what is still in its buffers comes after.
  while (taken < large) ASSERT_TRUE(read_some_within(client, taken));
}

// The handler bound keeps the old protection: an exchange held with nothing pending ends at it, on a route
// that sets only its idle, and on one that sets the handler bound apart.
TEST(HttpServer, AnExchangeHeldWithNothingPendingEndsAtItsHandlerBound) {
  for (const bool apart : {false, true}) {
    SCOPED_TRACE(apart ? "handler_idle set" : "idle only");
    test::SteppedTime time;
    ServerOptions options;
    options.time = &time;
    auto held = std::make_shared<std::shared_ptr<Exchange>>();
    auto arrived = std::make_shared<std::promise<void>>();
    Router router;
    RouteOptions bounds;
    bounds.idle = apart ? 60s : 1s;
    if (apart) bounds.handler_idle = 1s;
    router.add(
        Verb::get, "/stall",
        [held, arrived](std::shared_ptr<Exchange> exchange) {
          *held = exchange;
          arrived->set_value();
        },
        bounds);
    Served served(std::move(router), options);
    const Letting letting{held};
    Client client(served.port());
    client.send(get("/stall"));
    arrived->get_future().get();
    time.advance(999ms);
    EXPECT_EQ(served.server->in_flight(), 1u);
    time.advance(1ms);
    EXPECT_TRUE(closed_within(client));
  }
}

// An exchange's own idle (0.16.0): a handler sets it, and from then on it bounds the exchange in place of its route's.
// Where the route left the handler bound unset, that follows it too: an exchange held with nothing pending ends at it.
TEST(HttpServer, AnExchangesOwnIdleBoundsItInPlaceOfItsRoutes) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  Router router;
  RouteOptions bounds;
  bounds.idle = 60s;
  router.add(
      Verb::get, "/own",
      [held, arrived](std::shared_ptr<Exchange> exchange) {
        exchange->set_idle(1s);
        *held = exchange;
        arrived->set_value();
      },
      bounds);
  Served served(std::move(router), options);
  const Letting letting{held};
  Client client(served.port());
  client.send(get("/own"));
  arrived->get_future().get();
  time.advance(999ms);
  EXPECT_EQ(served.server->in_flight(), 1u);
  time.advance(1ms);
  EXPECT_TRUE(closed_within(client)) << "held past its own idle";
}

// It is the wire bound it sets: a read pending with nothing coming ends at it, on a route whose handler bound is none.
TEST(HttpServer, AnExchangesOwnIdleIsItsWireBound) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  auto failed = std::make_shared<std::promise<void>>();
  Router router;
  RouteOptions bounds;
  bounds.idle = 60s;
  bounds.handler_idle = 0ms;
  router.add(
      Verb::put, "/own",
      [held, arrived, failed](std::shared_ptr<Exchange> exchange) {
        exchange->set_idle(1s);
        exchange->read_body(1, [failed](std::optional<std::string> piece, std::string) {
          if (!piece) failed->set_value();
        });
        *held = exchange;
        arrived->set_value();
      },
      bounds);
  Served served(std::move(router), options);
  const Letting letting{held};
  Client client(served.port());
  client.send("PUT /own HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n");
  ASSERT_EQ(arrived->get_future().wait_for(10s), std::future_status::ready);
  // The read begins after the head, so its bound runs from then: nothing can end it before the head's time plus 1 s.
  time.advance(900ms);
  EXPECT_EQ(served.server->in_flight(), 1u);
  auto ended = failed->get_future();
  for (int step = 0; step < 50 && ended.wait_for(20ms) != std::future_status::ready; ++step) time.advance(100ms);
  ASSERT_EQ(ended.wait_for(10s), std::future_status::ready) << "the read outlived the exchange's own idle by 4 s";
  EXPECT_TRUE(closed_within(client));
}

// A handler bound the route set apart stays: the exchange's own idle does not shorten it.
TEST(HttpServer, AHandlerBoundTheRouteSetStaysWhenTheExchangeSetsItsIdle) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  Router router;
  RouteOptions bounds;
  bounds.idle = 60s;
  bounds.handler_idle = 5s;
  router.add(
      Verb::get, "/own",
      [held, arrived](std::shared_ptr<Exchange> exchange) {
        exchange->set_idle(1s);
        *held = exchange;
        arrived->set_value();
      },
      bounds);
  Served served(std::move(router), options);
  const Letting letting{held};
  Client client(served.port());
  client.send(get("/own"));
  arrived->get_future().get();
  time.advance(4999ms);
  EXPECT_EQ(served.server->in_flight(), 1u) << "ended at the exchange's own idle, not the route's handler bound";
  time.advance(1ms);
  EXPECT_TRUE(closed_within(client));
}

// The next exchange on the connection has its route's bounds: an idle set by one before it, even one set once the
// next had begun, is not its.
TEST(HttpServer, AnExchangesOwnIdleIsNotTheNextOnes) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto first = std::make_shared<std::shared_ptr<Exchange>>();
  auto second = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  Router router;
  RouteOptions bounds;
  bounds.idle = 3s;
  router.add(
      Verb::get, "/first",
      [first](std::shared_ptr<Exchange> exchange) {
        exchange->set_idle(1s);
        *first = exchange;
        Response answer;
        answer.status = Status::ok;
        exchange->respond(std::move(answer));
      },
      bounds);
  router.add(
      Verb::get, "/second",
      [second, arrived](std::shared_ptr<Exchange> exchange) {
        *second = exchange;
        arrived->set_value();
      },
      bounds);
  Served served(std::move(router), options);
  const Letting letting_first{first};
  const Letting letting_second{second};
  Client client(served.port());
  client.send(get("/first"));
  std::string seen;
  ASSERT_TRUE(read_until(client, seen, "\r\n\r\n")) << "no answer: " << seen;
  ASSERT_EQ(seen.rfind("HTTP/1.1 200 ", 0), 0u) << seen;
  client.send(get("/second"));
  ASSERT_EQ(arrived->get_future().wait_for(10s), std::future_status::ready);
  // The first, ended, sets its idle again; then the second reads its (empty) body, which the strand runs after it.
  (*first)->set_idle(1ms);
  auto after = std::make_shared<std::promise<void>>();
  (*second)->read_body(64, [after](std::optional<std::string>, std::string) { after->set_value(); });
  ASSERT_EQ(after->get_future().wait_for(10s), std::future_status::ready);
  time.advance(2999ms);
  EXPECT_EQ(served.server->in_flight(), 1u) << "the second took the first's idle";
  time.advance(1ms);
  EXPECT_TRUE(closed_within(client));
}

// A route that reads its body a byte at a time and never answers, holding its exchange; `arrived` once its
// first read is asked.
Handler reads_a_byte_at_a_time(std::shared_ptr<std::shared_ptr<Exchange>> held, std::shared_ptr<std::promise<void>> arrived) {
  return [held, arrived](std::shared_ptr<Exchange> exchange) {
    *held = exchange;
    auto next = std::make_shared<std::function<void()>>();
    *next = [exchange, next] {
      exchange->read_body(1, [next](std::optional<std::string> piece, std::string) {
        if (!piece || piece->empty()) {
          *next = nullptr;
          return;
        }
        (*next)();
      });
    };
    (*next)();
    arrived->set_value();
  };
}

// The whole bound passing with nothing answered and the body still coming is the client's slowness: a 408,
// and the route's hook told so. Each byte comes within the idle, so only the whole bound ends it.
TEST(HttpServer, ABodyStillComingAtTheWholeBoundIs408AndTheHookIsToldSo) {
  test::SteppedTime time;
  ServerOptions options;
  options.time = &time;
  auto held = std::make_shared<std::shared_ptr<Exchange>>();
  auto arrived = std::make_shared<std::promise<void>>();
  auto told = std::make_shared<std::promise<bool>>();
  Router router;
  RouteOptions bounds;
  bounds.idle = 800ms;
  bounds.total = 1000ms;
  bounds.total_passed = [told](bool answered) { told->set_value(answered); };
  router.add(Verb::put, "/slow", reads_a_byte_at_a_time(held, arrived), bounds);
  Served served(std::move(router), options);
  const Letting letting{held};
  Client client(served.port());
  client.send("PUT /slow HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n");
  // The total runs from the exchange's start: the clock moves only once it has.
  ASSERT_EQ(arrived->get_future().wait_for(10s), std::future_status::ready);
  for (int step = 0; step < 4; ++step) {
    const auto read = time.reads();
    client.send("x");
    ASSERT_TRUE(time.await_reads(read + 1, 10s)) << "step " << step << ": the byte was not read";
    time.advance(step < 3 ? 300ms : 100ms);
  }
  std::string seen;
  ASSERT_TRUE(read_until(client, seen, "\r\n\r\n")) << "no answer: " << seen;
  EXPECT_EQ(seen.rfind("HTTP/1.1 408 ", 0), 0u) << seen;
  EXPECT_TRUE(closed_within(client));
  auto future = told->get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  EXPECT_TRUE(future.get());
}

// The hook is told before the client can see anything of the end, the 408 or the close, so that a count it keeps
// is there for whoever saw it. The hook looks at the client's own socket, on which nothing has come yet.
TEST(HttpServer, TheWholeBoundsHookIsToldBeforeTheClientSeesTheEnd) {
  for (const bool slow_body : {true, false}) {
    SCOPED_TRACE(slow_body ? "a body still coming" : "a body read and held");
    test::SteppedTime time;
    ServerOptions options;
    options.time = &time;
    auto held = std::make_shared<std::shared_ptr<Exchange>>();
    auto arrived = std::make_shared<std::promise<void>>();
    auto looked = std::make_shared<std::promise<boost::system::error_code>>();
    std::function<boost::system::error_code()> look;
    Router router;
    RouteOptions bounds;
    bounds.total = 1000ms;
    bounds.total_passed = [looked, &look](bool) { looked->set_value(look()); };
    router.add(
        Verb::put, "/held",
        [held, arrived, slow_body](std::shared_ptr<Exchange> exchange) {
          *held = exchange;
          // Read whole or not at all: one still coming has arrived once it is asked for, the bound running already.
          exchange->read_body(64, [arrived, slow_body](std::optional<std::string>, std::string) {
            if (!slow_body) arrived->set_value();
          });
          if (slow_body) arrived->set_value();
        },
        bounds);
    Served served(std::move(router), options);
    const Letting letting{held};
    Client client(served.port());
    look = [&client] {
      char byte = 0;
      boost::system::error_code error;
      client.socket.receive(asio::buffer(&byte, 1), tcp::socket::message_peek, error);
      return error;
    };
    client.send(std::string("PUT /held HTTP/1.1\r\nHost: x\r\nContent-Length: ") + (slow_body ? "10" : "2") + "\r\n\r\nab");
    ASSERT_EQ(arrived->get_future().wait_for(10s), std::future_status::ready);
    client.socket.non_blocking(true);
    time.advance(1000ms);
    auto seen = looked->get_future();
    ASSERT_EQ(seen.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(seen.get(), asio::error::would_block);
    std::string answer;
    if (slow_body) {
      EXPECT_TRUE(read_until(client, answer, "\r\n\r\n")) << answer;
    }
    EXPECT_TRUE(closed_within(client));
  }
}

// Anything else at the whole bound, an answer going or a handler holding a body it has read, closes the
// connection, and the hook is told it was not the body.
TEST(HttpServer, AnAnswerGoingOrAHeldBodyAtTheWholeBoundClosesAndTheHookIsToldSo) {
  for (const bool answering : {true, false}) {
    SCOPED_TRACE(answering ? "an answer going" : "a body read and held");
    test::SteppedTime time;
    ServerOptions options;
    options.time = &time;
    Holding holding;
    auto held = answering ? holding.held : std::make_shared<std::shared_ptr<Exchange>>();
    auto arrived = std::make_shared<std::promise<void>>();
    auto told = std::make_shared<std::promise<bool>>();
    Router router;
    RouteOptions bounds;
    bounds.total = 1000ms;
    bounds.total_passed = [told](bool answered) { told->set_value(answered); };
    if (answering) {
      router.add(Verb::put, "/held", holding.handler(), bounds);
    } else {
      router.add(
          Verb::put, "/held",
          [held, arrived](std::shared_ptr<Exchange> exchange) {
            *held = exchange;
            exchange->read_body(64, [arrived](std::optional<std::string>, std::string) { arrived->set_value(); });
          },
          bounds);
    }
    Served served(std::move(router), options);
    const Letting letting{held};
    Client client(served.port());
    client.send("PUT /held HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\n\r\nab");
    if (answering) {
      ASSERT_TRUE(holding.begun->get_future().get());
    } else {
      arrived->get_future().get();
    }
    time.advance(999ms);
    EXPECT_EQ(served.server->in_flight(), 1u);
    time.advance(1ms);
    EXPECT_TRUE(closed_within(client));
    auto future = told->get_future();
    ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
    EXPECT_FALSE(future.get());
  }
}

// --- Health ------------------------------------------------------------------

TEST(HttpServer, TheHealthRouteFollowsReadiness) {
  status::Readiness readiness(&real_wall);
  readiness.close_declarations();
  readiness.control_plane(true);
  Served served(Router{}, {}, &readiness);
  Client client(served.port());
  client.send(get("/health"));
  const auto ready = client.answer();
  EXPECT_EQ(ready.result(), Status::ok);
  EXPECT_EQ(ready.body(), R"({"health":"ready","checks":[]})");
  readiness.set("louhi.runtime", status::Health::not_ready, "docker did not answer");
  client.send(get("/health"));
  const auto unready = client.answer();
  EXPECT_EQ(unready.result(), Status::service_unavailable);
  EXPECT_EQ(unready.body(), R"({"health":"not_ready","checks":[{"name":"louhi.runtime","health":"not_ready"}]})");
  EXPECT_EQ(unready.body().find("docker"), std::string::npos);
}

// --- Forwarded ---------------------------------------------------------------

TEST(HttpServer, ForwardedFieldsAreBelievedOnlyFromATrustedProxy) {
  Request head;
  head.set("X-Forwarded-For", "203.0.113.9, 10.0.0.5");
  head.set("X-Forwarded-Proto", "https");
  const auto proxy = asio::ip::make_address("10.0.0.2");
  const std::vector<listen::Prefix> trusted{listen::Prefix::parse("10.0.0.0/8")};
  EXPECT_EQ(detail::forwarded_client(head, proxy, trusted), asio::ip::make_address("203.0.113.9"));
  EXPECT_EQ(detail::forwarded_scheme(head, proxy, trusted, "http"), "https");
  const auto stranger = asio::ip::make_address("198.51.100.7");
  EXPECT_EQ(detail::forwarded_client(head, stranger, trusted), stranger);
  EXPECT_EQ(detail::forwarded_scheme(head, stranger, trusted, "http"), "http");
  Request standard;
  standard.set(bhttp::field::forwarded, "for=\"[2001:db8::1]:4711\";proto=https, for=10.0.0.5");
  EXPECT_EQ(detail::forwarded_client(standard, proxy, trusted), asio::ip::make_address("2001:db8::1"));
  EXPECT_EQ(detail::forwarded_scheme(standard, proxy, trusted, "http"), "https");
}

TEST(HttpServer, TheTargetIsSplitAndDecodedStrictly) {
  const auto target = detail::parse_target("/a%2Fb/c?k=v%20w&k=2");
  EXPECT_EQ(target.segments, (std::vector<std::string>{"a/b", "c"}));
  EXPECT_EQ(target.query.count("k"), 2u);
  EXPECT_FALSE(target.authority);
  // Absolute form is taken since 0.16.0 (RFC 9112 3.2.2); a userinfo in it is not.
  EXPECT_EQ(detail::parse_target("http://absolute/").authority, "absolute");
  EXPECT_THROW(detail::parse_target("http://u@absolute/"), std::invalid_argument);
  EXPECT_THROW(detail::parse_target("/x?y=%g1"), std::invalid_argument);
}

// --- Stopping ----------------------------------------------------------------

TEST(HttpServer, StopClosesIdleConnectionsAndTellsWhenAllHaveGone) {
  Router router;
  router.add(Verb::get, "/", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  Io io;
  listen::StreamListener listener(io.context, plain(), &real_time);
  ServerOptions options;
  options.time = &real_time;
  Server server(io.context.get_executor(), std::move(options), std::move(router), nullptr, status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
  server.serve(listener);
  Client client(listener.port());
  client.send(get("/"));
  EXPECT_EQ(client.answer().result(), Status::ok);
  std::promise<void> stopped;
  server.stop([&] { stopped.set_value(); });
  EXPECT_EQ(stopped.get_future().wait_for(10s), std::future_status::ready);
  EXPECT_TRUE(client.ended());
}

}  // namespace
}  // namespace dannan::http
