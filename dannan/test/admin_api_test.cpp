//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The admin kit's core (0.16.0; TODO/2026-12-13-admin-kit-note.md, and Tir Admin's docs/admin-api.md, the
// contract): the error table, the two 401s and the 403, CORS on every answer and the preflight, no-store,
// step-up, If-Match, bodies, the deadline. Every far end is a plain socket writing HTTP/1.1 by hand.

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <future>
#include <latch>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/lists.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/listen/listener.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::admin {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

constexpr uint64_t now_ms = 1793700000000ull;

// Tokens by their text; "down" is a verifier that cannot answer.
struct FakeVerifier final : Verifier {
  std::map<std::string, Verdict> known;
  std::atomic<int> asked{0};
  void verify(std::string credential, asio::any_io_executor executor, std::function<void(Verdict)> done) override {
    ++asked;
    Verdict verdict;
    if (credential == "down") {
      verdict.kind = Verdict::Kind::failed;
      verdict.why = "the issuer is unreachable";
    } else if (const auto found = known.find(credential); found != known.end()) {
      verdict = found->second;
    } else {
      verdict.why = "no such token";
    }
    asio::post(executor, [done = std::move(done), verdict = std::move(verdict)] { done(verdict); });
  }
};

Verdict resolved(std::vector<std::string> scopes, std::optional<std::string> acr = {}, std::optional<uint64_t> auth_time = {}) {
  Verdict out;
  out.kind = Verdict::Kind::resolved;
  out.principal.subject = "person-1";
  out.principal.name = "Ada";
  out.principal.scopes = std::move(scopes);
  out.principal.acr = std::move(acr);
  out.principal.auth_time_unix_ms = auth_time;
  return out;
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

listen::ListenerConfig plain() {
  listen::ListenerConfig config;
  config.name = "admin";
  config.host = "127.0.0.1";
  return config;
}

// An Api on a server of its own; `routes` adds the routes before it is installed.
struct Served {
  Io io;
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  FakeVerifier verifier;
  std::unique_ptr<Api> api;
  listen::StreamListener listener{io.context, plain(), &time};
  std::unique_ptr<http::Server> server;
  explicit Served(std::function<void(Api&)> routes, ApiOptions options = {}) {
    if (options.service.empty()) options.service = "lir";
    if (options.cors_origins.empty()) options.cors_origins = {"https://console.example"};
    verifier.known["reader"] = resolved({"lir:read"});
    verifier.known["writer"] = resolved({"lir:read", "lir:things.write"});
    api = std::make_unique<Api>(options, verifier, time, wall, io.context.get_executor(), status::ScopedLogger(std::make_shared<status::NullSink>(), "admin"));
    routes(*api);
    http::Router router;
    api->install(router);
    http::ServerOptions server_options;
    server_options.time = &time;
    server_options.error_body = api->error_body();
    server = std::make_unique<http::Server>(io.context.get_executor(), std::move(server_options), std::move(router), nullptr,
                                            status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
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

struct Client {
  asio::io_context io;
  tcp::socket socket{io};
  boost::beast::flat_buffer buffer;
  std::string seen;  // the raw bytes await() has read; answer() parses them too
  explicit Client(uint16_t port) { socket.connect({asio::ip::make_address("127.0.0.1"), port}); }
  void send(const std::string& text) { asio::write(socket, asio::buffer(text)); }
  // The next answer; a failure, never a hang, when none has come in ten seconds of real time.
  bhttp::response<bhttp::string_body> answer() {
    bhttp::response_parser<bhttp::string_body> parser;
    parser.body_limit(boost::none);
    std::optional<boost::system::error_code> got;
    bhttp::async_read(socket, buffer, parser, [&](boost::system::error_code error, size_t) { got.emplace(error); });
    io.restart();
    io.run_until(std::chrono::steady_clock::now() + 10s);
    if (!got) {
      socket.cancel();
      io.restart();
      io.run();
      ADD_FAILURE() << "no answer within ten seconds";
      return {};
    }
    if (*got) ADD_FAILURE() << "the answer could not be read: " << got->message();
    return parser.release();
  }
  // Reads `bytes` raw bytes; false when the connection ends first, or after ten seconds, a bound on a hang.
  bool take(size_t bytes) {
    std::string into(bytes, '\0');
    std::optional<boost::system::error_code> got;
    asio::async_read(socket, asio::buffer(into), [&](boost::system::error_code error, size_t) { got.emplace(error); });
    io.restart();
    io.run_until(std::chrono::steady_clock::now() + 10s);
    if (!got) {
      socket.cancel();
      io.restart();
      io.run();
      return false;
    }
    return !*got;
  }
  // Reads raw bytes until `text` has come `count` times; false when the connection ends first, or after
  // ten seconds, a bound on a hang and never a proof.
  bool await(const std::string& text, size_t count = 1) {
    const auto times = [&] {
      size_t found = 0;
      for (auto at = seen.find(text); at != std::string::npos; at = seen.find(text, at + text.size())) ++found;
      return found;
    };
    const auto until = std::chrono::steady_clock::now() + 10s;
    while (times() < count) {
      std::array<char, 65536> chunk;
      std::optional<std::pair<boost::system::error_code, size_t>> got;
      socket.async_read_some(asio::buffer(chunk), [&](boost::system::error_code error, size_t size) { got.emplace(error, size); });
      io.restart();
      io.run_until(until);
      if (!got) {
        socket.cancel();
        io.restart();
        io.run();
        return false;
      }
      if (got->first) return false;
      seen.append(chunk.data(), got->second);
      buffer.commit(asio::buffer_copy(buffer.prepare(got->second), asio::buffer(chunk.data(), got->second)));
    }
    return true;
  }
};

std::string request(const std::string& method, const std::string& target, const std::string& fields = {}, const std::string& body = {}) {
  std::string out = method + " " + target + " HTTP/1.1\r\nHost: x\r\n" + fields;
  if (!body.empty() || method == "PUT" || method == "POST") out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  return out + "\r\n" + body;
}

std::string bearer(const std::string& token) { return "Authorization: Bearer " + token + "\r\n"; }
const std::string console_origin = "Origin: https://console.example\r\n";

bhttp::response<bhttp::string_body> ask(Served& served, const std::string& text) {
  Client client(served.port());
  client.send(text);
  return client.answer();
}

std::string code_of(const bhttp::response<bhttp::string_body>& answer) {
  const auto body = json::parse(answer.body());
  if (!body || !body->is_object() || !body->as_object().contains("error")) return "<no error body: " + answer.body() + ">";
  return std::string(body->as_object().at("error").as_object().at("code").as_string());
}

void things(Api& api) {
  api.add(http::Verb::get, "/api/v1/things", "lir:read",
          [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"subject", call->principal().subject}}); });
}

// --- The error table ----------------------------------------------------------

TEST(AdminCodes, AreTheContractsTable) {
  const std::vector<std::pair<Code, std::pair<std::string, http::Status>>> table = {
      {Code::invalid(), {"invalid", http::Status::bad_request}},
      {Code::unauthorized(), {"unauthorized", http::Status::unauthorized}},
      {Code::step_up_required(), {"step_up_required", http::Status::unauthorized}},
      {Code::forbidden(), {"forbidden", http::Status::forbidden}},
      {Code::not_found(), {"not_found", http::Status::not_found}},
      {Code::duplicate(), {"duplicate", http::Status::conflict}},
      {Code::changed(), {"changed", http::Status::precondition_failed}},
      {Code::too_large(), {"invalid", http::Status::payload_too_large}},
      {Code::if_match_required(), {"if_match_required", http::Status::precondition_required}},
      {Code::rate_limited(), {"rate_limited", http::Status::too_many_requests}},
      {Code::busy(), {"busy", http::Status::service_unavailable}},
      {Code::unavailable(), {"unavailable", http::Status::service_unavailable}},
      {Code::timed_out(), {"timed_out", http::Status::service_unavailable}},
  };
  for (const auto& [code, expected] : table) {
    EXPECT_EQ(code.name, expected.first);
    EXPECT_EQ(code.status, expected.second) << code.name;
  }
  EXPECT_EQ(json::to_bytes(error_json(Code::forbidden(), "no")), json::to_bytes(json::parse(R"({"error":{"code":"forbidden","message":"no"}})").value()));
}

TEST(AdminCodes, AServicesOwnCodeIsNamespacedAndUsesATableStatus) {
  const auto own = Code::own("lir.quota_spent", http::Status::conflict);
  EXPECT_EQ(own.name, "lir.quota_spent");
  EXPECT_EQ(own.status, http::Status::conflict);
  EXPECT_THROW(Code::own("quota_spent", http::Status::conflict), std::invalid_argument);
  EXPECT_THROW(Code::own("lir.", http::Status::conflict), std::invalid_argument);
  EXPECT_THROW(Code::own(".quota", http::Status::conflict), std::invalid_argument);
  EXPECT_THROW(Code::own("lir.quota", http::Status::i_am_a_teapot), std::invalid_argument);
  EXPECT_THROW(Code::own("lir.quota", http::Status::internal_server_error), std::invalid_argument);
}

TEST(AdminEtag, IsStrongQuotedAndFollowsTheBytes) {
  const crypto::openssl::EvpHash sha256(crypto::algorithm::sha256);
  const std::string a = "one", b = "two";
  const auto tag = etag_of(sha256, std::span(reinterpret_cast<const uint8_t*>(a.data()), a.size()));
  EXPECT_EQ(tag.size(), 34u);
  EXPECT_EQ(tag.front(), '"');
  EXPECT_EQ(tag.back(), '"');
  EXPECT_EQ(tag, etag_of(sha256, std::span(reinterpret_cast<const uint8_t*>(a.data()), a.size())));
  EXPECT_NE(tag, etag_of(sha256, std::span(reinterpret_cast<const uint8_t*>(b.data()), b.size())));
}

// --- Credentials and scopes ---------------------------------------------------

TEST(AdminApi, NoCredentialIs401WithTheRealmAndNoVerifierAsked) {
  Served served(things);
  const auto answer = ask(served, request("GET", "/api/v1/things", console_origin));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(answer), "unauthorized");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer realm=\"lir\"");
  EXPECT_EQ(answer[bhttp::field::content_type], "application/json");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(served.verifier.asked.load(), 0);
}

// (5e): the operator's base is before every route but those kept at the root, and in the OpenAPI document.
TEST(AdminApi, EveryRouteStandsUnderTheBaseButThoseKeptAtTheRoot) {
  ApiOptions options;
  options.base = "/ops/lir/";
  Served served(
      [](Api& api) {
        things(api);
        RouteOptions named;
        named.dot_names = true;
        api.add(
            http::Verb::get, "/api/v1/zones/{name}", "lir:read",
            [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"name", call->exchange()->parameters().at("name")}}); }, named);
        RouteOptions probe;
        probe.at_root = true;
        api.open(http::Verb::get, "/metrics", [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{}); }, probe);
      },
      options);
  EXPECT_EQ(served.api->base(), "/ops/lir/");
  const auto under = ask(served, request("GET", "/ops/lir/api/v1/things", bearer("reader")));
  EXPECT_EQ(under.result(), http::Status::ok);
  EXPECT_EQ(under[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer("reader"))).result(), http::Status::not_found);
  EXPECT_EQ(ask(served, request("GET", "/ops/lir/api/v1/zones/~.", bearer("reader"))).body(), R"({"name":"."})");
  EXPECT_EQ(ask(served, request("GET", "/metrics")).result(), http::Status::ok);
  EXPECT_EQ(ask(served, request("GET", "/ops/lir/metrics")).result(), http::Status::not_found);
  EXPECT_EQ(ask(served, request("OPTIONS", "/ops/lir/api/v1/things", console_origin)).result(), http::Status::no_content);
  const auto document = json::parse(ask(served, request("GET", "/ops/lir/api/v1/openapi.json", bearer("reader"))).body());
  ASSERT_TRUE(document);
  const auto& paths = document->as_object().at("paths").as_object();
  EXPECT_TRUE(paths.contains("/ops/lir/api/v1/things"));
  EXPECT_TRUE(paths.contains("/metrics"));
  EXPECT_FALSE(paths.contains("/api/v1/things"));
}

TEST(AdminApi, ABaseThatIsNotOneIsRefusedAtTheStart) {
  for (const auto* base : {"", "lir", "/lir", "lir/", "/a/../"}) {
    ApiOptions options;
    options.base = base;
    EXPECT_THROW(Served([](Api&) {}, options), std::invalid_argument) << base;
  }
}

TEST(AdminApi, ACredentialThatDoesNotResolveIs401) {
  Served served(things);
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer("nobody")));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(answer), "unauthorized");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer realm=\"lir\"");
}

TEST(AdminApi, ACredentialThatIsNotBearerIs401) {
  Served served(things);
  const auto answer = ask(served, request("GET", "/api/v1/things", "Authorization: Basic cmVhZGVyOng=\r\n"));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(served.verifier.asked.load(), 0);
}

TEST(AdminApi, AVerifierThatCannotAnswerIs503UnavailableNever401) {
  Served served(things);
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer("down")));
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "unavailable");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "");
}

TEST(AdminApi, ACredentialWithoutTheRoutesScopeIs403) {
  Served served([](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
  });
  const auto refused = ask(served, request("PUT", "/api/v1/things/a", bearer("reader")));
  EXPECT_EQ(refused.result(), http::Status::forbidden);
  EXPECT_EQ(code_of(refused), "forbidden");
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer"))).result(), http::Status::no_content);
}

// admin-api.md, "Scopes": `<service>:admin` includes every other scope of that service, and no other scope includes another.
TEST(AdminApi, TheServicesAdminScopeIncludesItsOtherScopes) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
  });
  served.verifier.known["admin"] = resolved({"lir:admin"});
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer("admin"))).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("admin"))).result(), http::Status::no_content);
}

TEST(AdminApi, NoScopeButAdminIncludesAnother) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
    api.add(http::Verb::post, "/api/v1/restart", "lir:admin", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
  });
  // A wider-looking scope is not a wider one, and holding every other scope is not holding admin.
  served.verifier.known["wide"] = resolved({"lir:things.write", "lir:write"});
  const auto refused = ask(served, request("GET", "/api/v1/things", bearer("wide")));
  EXPECT_EQ(refused.result(), http::Status::forbidden);
  EXPECT_EQ(code_of(refused), "forbidden");
  EXPECT_EQ(ask(served, request("POST", "/api/v1/restart", bearer("writer"))).result(), http::Status::forbidden);
}

TEST(AdminApi, AnotherServicesAdminScopeIncludesNothingHere) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
    // A route may name a scope that is not this service's: this service's admin does not include it.
    api.add(http::Verb::get, "/api/v1/theirs", "lugh:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
  });
  served.verifier.known["theirs"] = resolved({"lugh:admin", "li:admin", "lir:administer"});
  served.verifier.known["admin"] = resolved({"lir:admin"});
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer("theirs"))).result(), http::Status::forbidden);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/theirs", bearer("admin"))).result(), http::Status::forbidden);
}

TEST(AdminApi, AnAnswerCarriesTheKitsHeadersAndWhatTheHandlerAdds) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) {
      http::Headers headers;
      headers.set(bhttp::field::etag, "\"abc\"");
      call->respond(http::Status::ok, json::object{{"subject", call->principal().subject}}, std::move(headers));
    });
  });
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer("reader") + console_origin));
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer.body(), R"({"subject":"person-1"})");
  EXPECT_EQ(answer[bhttp::field::etag], "\"abc\"");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::access_control_expose_headers], "ETag, WWW-Authenticate, Tir-Spread");
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_credentials), 0u);
}

TEST(AdminApi, AnOriginNotListedGetsVaryAndNoCorsFields) {
  Served served(things);
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer("reader") + "Origin: https://elsewhere.example\r\n"));
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_expose_headers), 0u);
}

TEST(AdminApi, ThePreflightIsAnsweredWithoutACredential) {
  std::atomic<int> ran{0};
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/things/{id}", "lir:read", [&](std::shared_ptr<Call> call) {
      ++ran;
      call->respond_empty(http::Status::no_content);
    });
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      ++ran;
      call->respond_empty(http::Status::no_content);
    });
  });
  const auto answer =
      ask(served, request("OPTIONS", "/api/v1/things/a",
                          console_origin + "Access-Control-Request-Method: PUT\r\nAccess-Control-Request-Headers: authorization, if-match\r\n"));
  EXPECT_EQ(answer.result(), http::Status::no_content);
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_headers], "Authorization, Content-Type, If-Match, If-Held");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_methods], "GET, PUT");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_credentials), 0u);
  EXPECT_EQ(ran.load(), 0);
  EXPECT_EQ(served.verifier.asked.load(), 0);
}

TEST(AdminApi, NoSuchRouteIs404NotFoundWithTheKitsHeaders) {
  Served served(things);
  for (const auto& text :
       {request("GET", "/api/v1/other", bearer("reader") + console_origin), request("DELETE", "/api/v1/things", bearer("reader") + console_origin)}) {
    const auto answer = ask(served, text);
    EXPECT_EQ(answer.result(), http::Status::not_found);
    EXPECT_EQ(code_of(answer), "not_found");
    EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
    EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  }
}

TEST(AdminApi, TheCoresOwnAnswersAreInTheErrorShape) {
  Served served(things);
  const auto answer = ask(served, "GET /api/v1/things HTTP/1.1\r\nHost: x\r\nContent-Length: nope\r\n\r\n");
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
}

TEST(AdminApi, AnOpenRouteNeedsNoCredentialAndNoStoreIsOnlyWhereTheContractSaysSo) {
  Served served([](Api& api) {
    api.open(http::Verb::get, "/health", [](std::shared_ptr<Call> call) {
      EXPECT_TRUE(call->principal().subject.empty());
      call->respond(http::Status::ok, json::object{{"status", "ok"}});
    });
    api.open(http::Verb::get, "/elsewhere", [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{}); });
  });
  const auto health = ask(served, request("GET", "/health", console_origin));
  EXPECT_EQ(health.result(), http::Status::ok);
  EXPECT_EQ(health[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(health[bhttp::field::access_control_allow_origin], "https://console.example");
  const auto elsewhere = ask(served, request("GET", "/elsewhere", console_origin));
  EXPECT_EQ(elsewhere.result(), http::Status::ok);
  EXPECT_EQ(elsewhere.count(bhttp::field::cache_control), 0u);
  EXPECT_EQ(elsewhere[bhttp::field::vary], "Origin");
}

// --- Step-up ------------------------------------------------------------------

TEST(AdminApi, AnAcrNotListedIs401StepUpWithTheAcrValues) {
  Served served([](Api& api) {
    RouteOptions options;
    options.acr_values = {"urn:lugh:acr:phr"};
    api.add(http::Verb::get, "/api/v1/secret", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, options);
  });
  served.verifier.known["weak"] = resolved({"lir:read"}, "urn:lugh:acr:password", now_ms);
  served.verifier.known["none"] = resolved({"lir:read"});
  served.verifier.known["strong"] = resolved({"lir:read"}, "urn:lugh:acr:phr", now_ms);
  for (const auto* token : {"weak", "none"}) {
    const auto answer = ask(served, request("GET", "/api/v1/secret", bearer(token) + console_origin));
    EXPECT_EQ(answer.result(), http::Status::unauthorized) << token;
    EXPECT_EQ(code_of(answer), "step_up_required");
    EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", acr_values=\"urn:lugh:acr:phr\"");
    EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  }
  EXPECT_EQ(ask(served, request("GET", "/api/v1/secret", bearer("strong"))).result(), http::Status::no_content);
}

TEST(AdminApi, AListedAcrPassesWhateverItsName) {
  Served served([](Api& api) {
    RouteOptions options;
    options.acr_values = {"zz-low", "aa-high"};
    api.add(http::Verb::get, "/api/v1/secret", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, options);
  });
  served.verifier.known["low"] = resolved({"lir:read"}, "zz-low");
  served.verifier.known["high"] = resolved({"lir:read"}, "aa-high");
  served.verifier.known["mid"] = resolved({"lir:read"}, "mm-mid");
  EXPECT_EQ(ask(served, request("GET", "/api/v1/secret", bearer("low"))).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/secret", bearer("high"))).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/secret", bearer("mid"))).result(), http::Status::unauthorized);
}

TEST(AdminApi, AnAuthTimePastMaxAgeOrAbsentIs401WithTheMaxAge) {
  Served served([](Api& api) {
    RouteOptions options;
    options.max_age = 300s;
    api.add(http::Verb::get, "/api/v1/recent", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, options);
  });
  served.verifier.known["old"] = resolved({"lir:read"}, {}, now_ms - 301'000);
  served.verifier.known["unknown"] = resolved({"lir:read"});
  served.verifier.known["fresh"] = resolved({"lir:read"}, {}, now_ms - 300'000);
  for (const auto* token : {"old", "unknown"}) {
    const auto answer = ask(served, request("GET", "/api/v1/recent", bearer(token)));
    EXPECT_EQ(answer.result(), http::Status::unauthorized) << token;
    EXPECT_EQ(code_of(answer), "step_up_required");
    EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", max_age=\"300\"");
  }
  EXPECT_EQ(ask(served, request("GET", "/api/v1/recent", bearer("fresh"))).result(), http::Status::no_content);
}

TEST(AdminApi, AChallengeCarriesBothWhenTheRouteSetsBoth) {
  Served served([](Api& api) {
    RouteOptions options;
    options.acr_values = {"urn:lugh:acr:phr", "urn:other"};
    options.max_age = 60s;
    api.add(http::Verb::get, "/api/v1/both", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, options);
  });
  served.verifier.known["weak"] = resolved({"lir:read"}, "urn:lugh:acr:password", now_ms);
  const auto answer = ask(served, request("GET", "/api/v1/both", bearer("weak")));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(answer[bhttp::field::www_authenticate],
            "Bearer error=\"insufficient_user_authentication\", acr_values=\"urn:lugh:acr:phr urn:other\", max_age=\"60\"");
}

TEST(AdminApi, AMissingScopeIs403BeforeStepUp) {
  Served served([](Api& api) {
    RouteOptions options;
    options.acr_values = {"urn:lugh:acr:phr"};
    api.add(http::Verb::get, "/api/v1/secret", "lir:admin", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, options);
  });
  EXPECT_EQ(ask(served, request("GET", "/api/v1/secret", bearer("reader"))).result(), http::Status::forbidden);
}

// No scope stands in for step-up: an administrator's scope passes the scope check and nothing after it.
TEST(AdminApi, AnAdminScopeDoesNotStandInForStepUp) {
  Served served([](Api& api) {
    RouteOptions strong;
    strong.acr_values = {"urn:lugh:acr:phr"};
    api.add(http::Verb::get, "/api/v1/secret", "lir:admin", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, strong);
    RouteOptions recent;
    recent.max_age = 300s;
    api.add(http::Verb::get, "/api/v1/recent", "lir:admin", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, recent);
  });
  served.verifier.known["admin"] = resolved({"lir:admin"}, "urn:dannan:acr:password", now_ms - 301'000);

  const auto weak = ask(served, request("GET", "/api/v1/secret", bearer("admin")));
  EXPECT_EQ(weak.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(weak), "step_up_required");
  EXPECT_EQ(weak[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", acr_values=\"urn:lugh:acr:phr\"");

  const auto old = ask(served, request("GET", "/api/v1/recent", bearer("admin")));
  EXPECT_EQ(old.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(old), "step_up_required");
  EXPECT_EQ(old[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", max_age=\"300\"");
}

// --- Changes ------------------------------------------------------------------

TEST(AdminApi, AChangeWithoutIfMatchIs428AndWithAStaleOneIs412AndNothingChanges) {
  std::atomic<int> changes{0};
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_match("\"v2\"")) return;
      ++changes;
      call->respond_empty(http::Status::no_content);
    });
  });
  const auto none = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + console_origin));
  EXPECT_EQ(none.result(), http::Status::precondition_required);
  EXPECT_EQ(code_of(none), "if_match_required");
  EXPECT_EQ(none[bhttp::field::access_control_allow_origin], "https://console.example");
  const auto stale = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: \"v1\"\r\n"));
  EXPECT_EQ(stale.result(), http::Status::precondition_failed);
  EXPECT_EQ(code_of(stale), "changed");
  EXPECT_EQ(changes.load(), 0);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: \"v1\", \"v2\"\r\n")).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: *\r\n")).result(), http::Status::no_content);
  EXPECT_EQ(changes.load(), 2);
}

TEST(AdminApi, IfMatchAnyIsStaleWhenThereIsNothingToMatch) {
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_match("")) return;
      call->respond_empty(http::Status::no_content);
    });
  });
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: *\r\n")).result(), http::Status::precondition_failed);
}

// The stack's web standard, 1.5: a change of a merged object may carry If-Held, checked against what this node
// holds. Without it the change goes on; one that names another version is 412 `<service>.not_held`.
TEST(AdminApi, AChangeWithoutIfHeldGoesOnAndAStaleOneIs412NotHeldAndNothingChanges) {
  std::atomic<int> changes{0};
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_held("\"v2\"")) return;
      ++changes;
      call->respond_empty(http::Status::no_content);
    });
  });
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer"))).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Held: \"v2\"\r\n")).result(), http::Status::no_content);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "if-held:   \"v2\"  \r\n")).result(), http::Status::no_content);
  EXPECT_EQ(changes.load(), 3);
  const auto stale = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + console_origin + "If-Held: \"v1\"\r\n"));
  EXPECT_EQ(stale.result(), http::Status::precondition_failed);
  EXPECT_EQ(code_of(stale), "lir.not_held");
  EXPECT_EQ(stale[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(changes.load(), 3);
}

TEST(AdminApi, IfHeldNamesOneVersionExactly) {
  std::atomic<int> changes{0};
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_held("\"v2\"")) return;
      ++changes;
      call->respond_empty(http::Status::no_content);
    });
  });
  // A weak tag, any-version and a list are not the version held: the guard is one tag, compared whole.
  for (const auto* named : {"W/\"v2\"", "*", "\"v1\", \"v2\"", "v2", ""}) {
    const auto answer = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Held: " + named + "\r\n"));
    EXPECT_EQ(answer.result(), http::Status::precondition_failed) << named;
    EXPECT_EQ(code_of(answer), "lir.not_held") << named;
  }
  EXPECT_EQ(changes.load(), 0);
}

TEST(AdminApi, IfHeldIsNotHeldWhenTheNodeHoldsNothing) {
  std::atomic<int> changes{0};
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_held("")) return;
      ++changes;
      call->respond_empty(http::Status::no_content);
    });
  });
  const auto answer = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Held: \"v1\"\r\n"));
  EXPECT_EQ(answer.result(), http::Status::precondition_failed);
  EXPECT_EQ(code_of(answer), "lir.not_held");
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer"))).result(), http::Status::no_content);
  EXPECT_EQ(changes.load(), 1);
}

// A merged object cannot keep what If-Match asks, so a tag there is refused by name and nothing changes. `*` names
// no version.
TEST(AdminApi, ATagInIfMatchOnAMergedObjectIs400NamingIfHeldAndNothingChanges) {
  std::atomic<int> changes{0};
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_held("\"v2\"")) return;
      ++changes;
      call->respond_empty(http::Status::no_content);
    });
  });
  // The version held, another, a weak one, and the held one beside a good If-Held.
  for (const auto* fields : {"If-Match: \"v2\"\r\n", "If-Match: \"v1\"\r\n", "If-Match: W/\"v2\"\r\n", "If-Match: \"v2\"\r\nIf-Held: \"v2\"\r\n"}) {
    const auto answer = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + fields));
    EXPECT_EQ(answer.result(), http::Status::bad_request) << fields;
    EXPECT_EQ(code_of(answer), "invalid") << fields;
    EXPECT_NE(answer.body().find("If-Held"), std::string::npos) << fields;
  }
  EXPECT_EQ(changes.load(), 0);
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: *\r\n")).result(), http::Status::no_content);
  EXPECT_EQ(changes.load(), 1);
}

// A merged write short of its spread succeeded, and says so in a header and in the body, never as a 204.
TEST(AdminApi, AMergedWriteShortOfItsSpreadSaysHeldAndSoughtInTheHeaderAndTheBody) {
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      http::Headers headers;
      headers.set(bhttp::field::etag, "\"v3\"");
      call->respond_spread(http::Status::created, json::object{{"id", "a"}}, Spread{1, 3}, std::move(headers));
    });
    api.add(http::Verb::delete_, "/api/v1/things/{id}", "lir:things.write",
            [&](std::shared_ptr<Call> call) { call->respond_spread(http::Status::no_content, {}, Spread{2, 3}); });
  });
  const auto put = ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + console_origin));
  EXPECT_EQ(put.result(), http::Status::created);
  EXPECT_EQ(put["Tir-Spread"], "held=1, sought=3");
  EXPECT_EQ(put[bhttp::field::etag], "\"v3\"");
  EXPECT_EQ(put[bhttp::field::access_control_expose_headers], "ETag, WWW-Authenticate, Tir-Spread");
  EXPECT_EQ(put.body(), R"({"id":"a","spread":{"held":1,"sought":3}})");
  const auto removed = ask(served, request("DELETE", "/api/v1/things/a", bearer("writer")));
  EXPECT_EQ(removed.result(), http::Status::ok);
  EXPECT_EQ(removed["Tir-Spread"], "held=2, sought=3");
  EXPECT_EQ(removed.body(), R"({"spread":{"held":2,"sought":3}})");
}

TEST(AdminApi, AMergedWriteHeldByAllItSoughtCarriesNoSpread) {
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write",
            [&](std::shared_ptr<Call> call) { call->respond_spread(http::Status::ok, json::object{{"id", "a"}}, Spread{3, 3}); });
    api.add(http::Verb::delete_, "/api/v1/things/{id}", "lir:things.write",
            [&](std::shared_ptr<Call> call) { call->respond_spread(http::Status::no_content, {}, Spread{3, 3}); });
  });
  const auto put = ask(served, request("PUT", "/api/v1/things/a", bearer("writer")));
  EXPECT_EQ(put.result(), http::Status::ok);
  EXPECT_EQ(put.count("Tir-Spread"), 0u);
  EXPECT_EQ(put.body(), R"({"id":"a"})");
  const auto removed = ask(served, request("DELETE", "/api/v1/things/a", bearer("writer")));
  EXPECT_EQ(removed.result(), http::Status::no_content);
  EXPECT_EQ(removed.count("Tir-Spread"), 0u);
  EXPECT_TRUE(removed.body().empty());
}

// --- Bodies -------------------------------------------------------------------

void takes_a_thing(Api& api, std::optional<uint64_t> bound = {}) {
  RouteOptions options;
  options.body_bytes = bound;
  api.add(
      http::Verb::post, "/api/v1/things", "lir:things.write",
      [](std::shared_ptr<Call> call) {
        call->read_json({{"name", json::kind::string, true}, {"count", json::kind::int64}, {"tags", json::kind::array}, {"any", json::kind::null}},
                        [call](std::optional<json::object> body) {
                          if (!body) return;
                          call->respond(http::Status::created, *body);
                        });
      },
      options);
}

TEST(AdminApi, AGoodBodyIsReadAndChecked) {
  Served served([](Api& api) { takes_a_thing(api); });
  const auto answer = ask(served, request("POST", "/api/v1/things", bearer("writer") + "Content-Type: application/json; charset=utf-8\r\n",
                                          R"({"name":"a","count":3,"tags":[],"any":{"x":1}})"));
  EXPECT_EQ(answer.result(), http::Status::created);
  EXPECT_EQ(answer.body(), R"({"name":"a","count":3,"tags":[],"any":{"x":1}})");
}

TEST(AdminApi, ABodyNotUnderstoodIs400Invalid) {
  Served served([](Api& api) { takes_a_thing(api); });
  const std::string json_type = "Content-Type: application/json\r\n";
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"Content-Type: text/plain\r\n", R"({"name":"a"})"},
      {"", R"({"name":"a"})"},
      {json_type, R"({"name":)"},
      {json_type, R"(["name"])"},
      {json_type, R"({"name":"a","colour":"red"})"},
      {json_type, R"({"name":7})"},
      {json_type, R"({"name":"a","count":"3"})"},
      {json_type, R"({"count":3})"},
  };
  for (const auto& [type, body] : refused) {
    const auto answer = ask(served, request("POST", "/api/v1/things", bearer("writer") + type + console_origin, body));
    EXPECT_EQ(answer.result(), http::Status::bad_request) << type << body;
    EXPECT_EQ(code_of(answer), "invalid") << body;
    EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  }
}

TEST(AdminApi, ABodyPastTheRoutesBoundIs413InvalidWithTheKitsHeaders) {
  Served served([](Api& api) { takes_a_thing(api, 16); });
  const std::string json_type = "Content-Type: application/json\r\n";
  const auto sized = ask(served, request("POST", "/api/v1/things", bearer("writer") + json_type + console_origin, R"({"name":"abcdefghijklmnop"})"));
  EXPECT_EQ(sized.result(), http::Status::payload_too_large);
  EXPECT_EQ(code_of(sized), "invalid");
  EXPECT_EQ(sized[bhttp::field::access_control_allow_origin], "https://console.example");
  const auto chunked = ask(served, "POST /api/v1/things HTTP/1.1\r\nHost: x\r\n" + bearer("writer") + json_type +
                                       "Transfer-Encoding: chunked\r\n\r\n10\r\n{\"name\":\"abcdefg\r\n10\r\nhijklmnopqrstuv\"\r\n0\r\n\r\n");
  EXPECT_EQ(chunked.result(), http::Status::payload_too_large);
  EXPECT_EQ(code_of(chunked), "invalid");
  EXPECT_EQ(ask(served, request("POST", "/api/v1/things", bearer("writer") + json_type, R"({"name":"abcd"})")).result(), http::Status::created);
}

TEST(AdminApi, TheDefaultBodyBoundIsOneMebibyte) {
  Served served([](Api& api) { takes_a_thing(api); });
  const std::string name(1024 * 1024 - 11, 'a');
  const auto fits = ask(served, request("POST", "/api/v1/things", bearer("writer") + "Content-Type: application/json\r\n", R"({"name":")" + name + R"("})"));
  EXPECT_EQ(fits.result(), http::Status::created);
  // One byte more is refused from its declared length, before any of it is read: only the head is sent, as
  // a client writing on into a connection already answered and closed is told EPIPE as the kernel pleases.
  Client client(served.port());
  client.send("POST /api/v1/things HTTP/1.1\r\nHost: x\r\n" + bearer("writer") +
              "Content-Type: application/json\r\nContent-Length: " + std::to_string(1024 * 1024 + 1) + "\r\n\r\n");
  const auto past = client.answer();
  EXPECT_EQ(past.result(), http::Status::payload_too_large);
  EXPECT_EQ(code_of(past), "invalid");
}

// --- The deadline -------------------------------------------------------------

TEST(AdminApi, ARouteUnansweredByItsDeadlineIs503TimedOut) {
  std::promise<std::shared_ptr<Call>> held;
  Served served([&](Api& api) {
    RouteOptions options;
    options.deadline = 2000ms;
    api.add(http::Verb::get, "/api/v1/slow", "lir:read", [&](std::shared_ptr<Call> call) { held.set_value(call); }, options);
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/slow", bearer("reader") + console_origin));
  auto call = held.get_future().get();
  served.time.advance(1999ms);
  EXPECT_FALSE(call->answered());
  served.time.advance(1ms);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "timed_out");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_TRUE(call->answered());
  EXPECT_FALSE(call->respond_empty(http::Status::no_content));
}

TEST(AdminApi, TheDefaultDeadlineIsThirtySeconds) {
  std::promise<std::shared_ptr<Call>> held;
  Served served([&](Api& api) { api.add(http::Verb::get, "/api/v1/slow", "lir:read", [&](std::shared_ptr<Call> call) { held.set_value(call); }); });
  Client client(served.port());
  client.send(request("GET", "/api/v1/slow", bearer("reader")));
  auto call = held.get_future().get();
  served.time.advance(29999ms);
  EXPECT_FALSE(call->answered());
  served.time.advance(1ms);
  EXPECT_EQ(code_of(client.answer()), "timed_out");
}

// --- Streams, failures and the edges -------------------------------------------

// What `told` was told, as a failure and false, never a hang, when nothing came in ten seconds of real time.
bool told_within(std::promise<bool>& told) {
  auto future = told.get_future();
  if (future.wait_for(10s) != std::future_status::ready) {
    ADD_FAILURE() << "told nothing within ten seconds";
    return false;
  }
  return future.get();
}

TEST(AdminApi, AStreamHasNoDeadlineOnceBegunAndEndsAtTheCredentialsExpiry) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<bool> wrote;
  Served served([&](Api& api) {
    RouteOptions options;
    options.stream = true;
    options.deadline = 1000ms;
    api.add(
        http::Verb::get, "/api/v1/events", "lir:read",
        [&](std::shared_ptr<Call> call) {
          http::Headers headers;
          headers.set(bhttp::field::content_type, "text/event-stream");
          EXPECT_TRUE(call->begin(http::Status::ok, std::move(headers), [&, call](bool ok) {
            EXPECT_TRUE(ok);
            call->write("data: 1\n\n", [&](bool written) { wrote.set_value(written); });
          }));
          EXPECT_FALSE(call->respond_empty(http::Status::no_content));
          EXPECT_FALSE(call->begin(http::Status::ok, {}, [](bool) { ADD_FAILURE() << "a second begin is told nothing"; }));
          held.set_value(call);
        },
        options);
  });
  auto streamer = resolved({"lir:read"});
  streamer.expires_unix_ms = now_ms + 30'000;
  served.verifier.known["streamer"] = streamer;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("streamer") + console_origin));
  auto call = held.get_future().get();
  EXPECT_TRUE(told_within(wrote));
  served.time.advance(29'999ms);
  served.time.advance(1ms);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer.body(), "data: 1\n\n");
  EXPECT_EQ(answer[bhttp::field::content_type], "text/event-stream");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  std::promise<bool> late;
  call->write("data: 2\n\n", [&](bool ok) { late.set_value(ok); });
  EXPECT_FALSE(told_within(late));
  call->end();
}

// A stream route holding its call, begun with the event-stream type; `then` runs once the head went.
Handler streamer(std::promise<std::shared_ptr<Call>>& held, std::function<void(const std::shared_ptr<Call>&)> then = {}) {
  return [&held, then](std::shared_ptr<Call> call) {
    http::Headers headers;
    headers.set(bhttp::field::content_type, "text/event-stream");
    call->begin(http::Status::ok, std::move(headers), [call, then](bool ok) {
      EXPECT_TRUE(ok);
      if (then) then(call);
    });
    held.set_value(call);
  };
}

RouteOptions stream_route() {
  RouteOptions options;
  options.stream = true;
  return options;
}

// The idle bounds a write a client does not take, not a stream with nothing to say: with nothing pending
// it does not run, so a quiet stream lasts until its credential ends it.
TEST(AdminApi, AQuietStreamOutlivesItsIdle) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<void> headed;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/events", "lir:read", streamer(held, [&](const std::shared_ptr<Call>&) { headed.set_value(); }), stream_route());
  });
  auto streaming = resolved({"lir:read"});
  streaming.expires_unix_ms = now_ms + 300'000;
  served.verifier.known["streamer"] = streaming;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("streamer")));
  auto call = held.get_future().get();
  ASSERT_TRUE(client.await("\r\n\r\n"));
  // The head is pending until its write is told done, though the client has read it.
  ASSERT_EQ(headed.get_future().wait_for(10s), std::future_status::ready);
  // Four idles with nothing to say.
  served.time.advance(240s);
  std::promise<bool> late;
  call->write("data: late\n\n", [&](bool ok) { late.set_value(ok); });
  EXPECT_TRUE(told_within(late));
  ASSERT_TRUE(client.await("data: late\n\n"));
  served.time.advance(60s);
  EXPECT_TRUE(client.await("\r\n0\r\n\r\n"));
}

// A write issued as soon as the answer is begun waits for the head: the core takes one write at a time.
TEST(AdminApi, AWriteRightAfterBeginWaitsForTheHead) {
  Served served([&](Api& api) {
    api.add(
        http::Verb::get, "/api/v1/events", "lir:read",
        [](std::shared_ptr<Call> call) {
          http::Headers headers;
          headers.set(bhttp::field::content_type, "text/event-stream");
          call->begin(http::Status::ok, std::move(headers), {});
          call->write("data: 1\n\n", {});
          call->end();
        },
        stream_route());
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer.body(), "data: 1\n\n");
}

// More than a loopback connection's buffers hold, so the write cannot finish while the client reads nothing.
const size_t past_the_buffers = 64 * 1024 * 1024;

// Holds every thread of an Io until release() or its end: nothing of the server runs meanwhile. A handler queued
// before the hold has run once the hold begins.
class HeldThreads {
 public:
  explicit HeldThreads(Io& io) : _state(std::make_shared<State>(io.threads.size())) {
    for (size_t i = 0; i < io.threads.size(); ++i)
      asio::post(io.context, [state = _state] {
        state->parked.count_down();
        state->gone.wait();
      });
    _state->parked.wait();
  }
  ~HeldThreads() { release(); }
  void release() {
    if (!_released.exchange(true)) _state->go.set_value();
  }

 private:
  struct State {
    explicit State(size_t threads) : parked(static_cast<std::ptrdiff_t>(threads)) {}
    std::latch parked;
    std::promise<void> go;
    std::shared_future<void> gone = go.get_future().share();
  };
  const std::shared_ptr<State> _state;
  std::atomic<bool> _released{false};
};

// Holds the threads of a server whose write waits on its client: a hold is taken again until one passes with no
// reading of the clock, so no write's completion was queued behind the one before.
std::unique_ptr<HeldThreads> hold_when_waiting(Io& io, const test::SteppedTime& time) {
  auto hold = std::make_unique<HeldThreads>(io);
  for (;;) {
    const auto reads = time.reads();
    hold->release();
    hold = std::make_unique<HeldThreads>(io);
    if (time.reads() == reads) return hold;
  }
}

// A stream route whose largest event is such a write.
RouteOptions large_stream_route() {
  auto options = stream_route();
  options.event_bytes = past_the_buffers;
  return options;
}

// Moves the clock a stream route's idle bound at a time until the write is told. The bound runs from the
// write's last progress, which may come after a move while the buffers fill (hosted run 49396580039, TSan):
// the wait fired then finds it and watches again from it, and the next move ends it. The buffers hold a
// bounded amount, so the progress ends.
void move_until_told(test::SteppedTime& time, const std::atomic<int>& told) {
  while (told.load() < 0) {
    const auto rearmed = time.watched() + 1;
    time.advance(59'999ms);
    time.advance(1ms);
    ASSERT_TRUE(time.await_watched_or(
        rearmed, [&] { return told.load() >= 0; }, 10s))
        << "the write was neither told nor its bound armed again within ten seconds";
  }
}

TEST(AdminApi, AStreamWhoseClientTakesNothingEndsAtItsIdle) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<void> issued;
  // -1 until the write is told; declared before the server, which may tell a write as it goes.
  std::atomic<int> told{-1};
  std::promise<bool> after;
  size_t before = 0;
  const test::SteppedTime* served_time = nullptr;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held,
                     [&](const std::shared_ptr<Call>& call) {
                       // The clock's waiters before the write: it adds the core's wire bound once pending.
                       before = served_time->watchers();
                       call->write(std::string(past_the_buffers, 'x'), [&](bool ok) {
                         told = ok ? 1 : 0;
                         served_time->nudge();
                       });
                       issued.set_value();
                     }),
            large_stream_route());
  });
  served_time = &served.time;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  auto call = held.get_future().get();
  ASSERT_EQ(issued.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(served.time.await_watchers(before + 1, 10s));
  move_until_told(served.time, told);
  EXPECT_EQ(told.load(), 0);
  call->write("data: 2\n\n", [&](bool ok) { after.set_value(ok); });
  EXPECT_FALSE(told_within(after));
}

// The idle bound runs from the write's last progress, not its start: a client that takes some of it after
// the clock moved is not ended a bound after the write began, but a bound after that progress (hosted run
// 49396580039's hang, forced: one move of a bound after the write began tells nothing).
TEST(AdminApi, AStreamsIdleRunsFromItsWritesLastProgress) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<void> issued;
  std::atomic<int> told{-1};
  size_t before = 0;
  const test::SteppedTime* served_time = nullptr;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held,
                     [&](const std::shared_ptr<Call>& call) {
                       before = served_time->watchers();
                       call->write(std::string(past_the_buffers, 'x'), [&](bool ok) {
                         told = ok ? 1 : 0;
                         served_time->nudge();
                       });
                       issued.set_value();
                     }),
            large_stream_route());
  });
  served_time = &served.time;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  auto call = held.get_future().get();
  ASSERT_EQ(issued.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(served.time.await_watchers(before + 1, 10s));
  // No wait is due at the move, so none fires (a fired wait leaves the watchers), and nothing is posted that reads the
  // clock: the waits' own readings are taken on this thread, within the move, and every arming of a wait follows a
  // progress. The server's next reading is a write's progress.
  const auto waiting = served.time.watchers();
  served.time.advance(30s);
  ASSERT_EQ(served.time.watchers(), waiting);
  const auto moved = served.time.reads();
  // Half the write, more than the buffers held before the move: the server writes again at this time. The take
  // may end before that write's completion stamps its progress (AClientsTakeIsNotTheWritesProgress), so the test
  // waits for the stamp.
  ASSERT_TRUE(client.take(past_the_buffers / 2));
  ASSERT_TRUE(served.time.await_reads(moved + 1, 10s));
  const auto rearmed = served.time.watched() + 1;
  served.time.advance(30s);
  // A bound after the write began: the wait finds the progress and watches again, telling nothing.
  ASSERT_TRUE(served.time.await_watched_or(rearmed, [&] { return told.load() >= 0; }, 10s));
  EXPECT_EQ(told.load(), -1);
  move_until_told(served.time, told);
  EXPECT_EQ(told.load(), 0);
}

// What a client takes is not the write's progress; the server's write completion is. Bytes a client takes after the
// clock moved, handed to the kernel before it, leave the bound running from the last completion while no completion
// has run since (run 3220 of 3221: the idle test above read its take as progress, and the move outran the stamp).
TEST(AdminApi, AClientsTakeIsNotTheWritesProgress) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<void> issued;
  std::atomic<int> told{-1};
  size_t before = 0;
  const test::SteppedTime* served_time = nullptr;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held,
                     [&](const std::shared_ptr<Call>& call) {
                       before = served_time->watchers();
                       call->write(std::string(past_the_buffers, 'x'), [&](bool ok) {
                         told = ok ? 1 : 0;
                         served_time->nudge();
                       });
                       issued.set_value();
                     }),
            large_stream_route());
  });
  served_time = &served.time;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  auto call = held.get_future().get();
  ASSERT_EQ(issued.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(served.time.await_watchers(before + 1, 10s));
  {
    auto still = hold_when_waiting(served.io, served.time);
    served.time.advance(30s);
    // Sent before the hold: the write's first send was made on the thread that armed its bound.
    ASSERT_TRUE(client.take(4096));
    served.time.advance(30s);
    // The bound's wait is queued now, ahead of any completion the released threads find.
  }
  ASSERT_TRUE(served.time.await_watched_or(std::numeric_limits<uint64_t>::max(), [&] { return told.load() >= 0; }, 10s));
  EXPECT_EQ(told.load(), 0);
}

// The stream ends after the write in flight, never across it: one write at a time on the connection.
TEST(AdminApi, TheCredentialsExpiryEndsAStreamAfterItsWriteInFlight) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<void> issued;
  std::promise<bool> wrote;
  size_t before = 0;
  const test::SteppedTime* served_time = nullptr;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held,
                     [&](const std::shared_ptr<Call>& call) {
                       // The clock's waiters before the write: it adds the core's wire bound once pending.
                       before = served_time->watchers();
                       call->write(std::string(past_the_buffers, 'x'), [&](bool ok) { wrote.set_value(ok); });
                       issued.set_value();
                     }),
            large_stream_route());
  });
  auto streaming = resolved({"lir:read"});
  streaming.expires_unix_ms = now_ms + 30'000;
  served.verifier.known["streamer"] = streaming;
  served_time = &served.time;
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("streamer")));
  auto call = held.get_future().get();
  ASSERT_EQ(issued.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(served.time.await_watchers(before + 1, 10s));
  served.time.advance(30s);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer.body().size(), past_the_buffers);
  EXPECT_EQ(answer.body().find_first_not_of('x'), std::string::npos);
  EXPECT_TRUE(told_within(wrote));
}

TEST(AdminApi, AWriteBeforeBeginIsToldFalse) {
  std::promise<bool> told;
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [&](std::shared_ptr<Call> call) {
      call->end();
      call->write("early", [&, call](bool ok) {
        told.set_value(ok);
        call->respond_empty(http::Status::no_content);
      });
    });
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/things", bearer("reader")));
  EXPECT_FALSE(told.get_future().get());
  EXPECT_EQ(client.answer().result(), http::Status::no_content);
}

TEST(AdminApi, AHandlerThatThrowsLeavesTheCallTo500InTheErrorShape) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call>) { throw std::runtime_error("broken"); });
    api.add(http::Verb::get, "/api/v1/odd", "lir:read", [](std::shared_ptr<Call>) { throw 7; });
  });
  for (const auto* path : {"/api/v1/things", "/api/v1/odd"}) {
    const auto answer = ask(served, request("GET", path, bearer("reader")));
    EXPECT_EQ(answer.result(), http::Status::internal_server_error) << path;
    EXPECT_EQ(code_of(answer), "internal");
  }
}

TEST(AdminApi, ACredentialPastItsExpiryIs401) {
  Served served(things);
  auto expired = resolved({"lir:read"});
  expired.expires_unix_ms = now_ms;
  served.verifier.known["expired"] = expired;
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer("expired"))).result(), http::Status::unauthorized);
}

TEST(AdminApi, AMalformedBearerIs401) {
  Served served(things);
  for (const auto* field : {"Authorization: Bearer\r\n", "Authorization: Bearer a b\r\n", "Authorization: Bearer   \r\n", "Authorization: reader\r\n"}) {
    EXPECT_EQ(ask(served, request("GET", "/api/v1/things", field)).result(), http::Status::unauthorized) << field;
  }
  EXPECT_EQ(served.verifier.asked.load(), 0);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", "Authorization: bearer reader\r\n")).result(), http::Status::ok);
}

TEST(AdminApi, AWeakEtagNeverMatches) {
  Served served([&](Api& api) {
    api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [&](std::shared_ptr<Call> call) {
      if (!call->if_match("\"v2\"")) return;
      call->respond_empty(http::Status::no_content);
    });
  });
  EXPECT_EQ(ask(served, request("PUT", "/api/v1/things/a", bearer("writer") + "If-Match: W/\"v2\"\r\n")).result(), http::Status::precondition_failed);
}

TEST(AdminApi, APreflightFromAnOriginNotListedGrantsNothing) {
  Served served(things);
  const auto answer = ask(served, request("OPTIONS", "/api/v1/things", "Origin: https://elsewhere.example\r\nAccess-Control-Request-Method: GET\r\n"));
  EXPECT_EQ(answer.result(), http::Status::no_content);
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_methods), 0u);
}

TEST(AdminApi, AddedRoutesAreListedForTheOpenApiDocument) {
  Served served([](Api& api) {
    things(api);
    RouteOptions options;
    options.summary = "health";
    api.open(http::Verb::get, "/health", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::ok); }, options);
  });
  // The kit's own OpenAPI route first, at the service's read scope.
  const auto& added = served.api->added();
  ASSERT_EQ(added.size(), 3u);
  EXPECT_EQ(added[0].method, http::Verb::get);
  EXPECT_EQ(added[0].pattern, "/api/v1/openapi.json");
  EXPECT_EQ(added[0].scope, "lir:read");
  EXPECT_EQ(added[1].pattern, "/api/v1/things");
  EXPECT_EQ(added[1].scope, "lir:read");
  EXPECT_EQ(added[2].method, http::Verb::get);
  EXPECT_EQ(added[2].scope, "");
  EXPECT_EQ(added[2].options.summary, "health");
}

TEST(AdminApi, AnEmptyScopeIsRefused) {
  EXPECT_ANY_THROW(Served([](Api& api) { api.add(http::Verb::get, "/api/v1/x", "", [](std::shared_ptr<Call>) {}); }));
}

// --- A list through the server ------------------------------------------------

TEST(AdminApi, AListRouteAnswersItsPageWithTheApisPageSizesAndRefusesABadQuery) {
  ListSpec<std::string> spec(
      {{ListField("id"), [](const std::string& item) -> FieldValue { return item; }}}, [](const std::string& item) { return item; },
      [](const std::string& item) { return json::value(json::string(item)); });
  VectorSource<std::string> source(spec, [] { return std::vector<std::string>{"c", "a", "d", "b"}; });
  struct Down final : ListSource<std::string> {
    void read(const ListQuery&, size_t, asio::any_io_executor executor,
              std::function<void(std::optional<std::vector<std::string>>, std::string)> done) override {
      asio::post(executor, [done = std::move(done)] { done(std::nullopt, "the store is away"); });
    }
  } down;
  ApiOptions options;
  options.page_default = 2;
  options.page_ceiling = 3;
  Served served(
      [&](Api& api) {
        api.add(http::Verb::get, "/api/v1/peers", "lir:read", [&](std::shared_ptr<Call> call) { page(call, spec, source); });
        api.add(http::Verb::get, "/api/v1/down", "lir:read", [&](std::shared_ptr<Call> call) { page(call, spec, down); });
      },
      options);
  const auto items_of = [](const bhttp::response<bhttp::string_body>& answer) {
    std::vector<std::string> out;
    const auto body = json::parse(answer.body());
    if (!body || !body->is_object()) return out;
    for (const auto& item : body->as_object().at("items").as_array()) out.emplace_back(item.as_string());
    return out;
  };
  // No limit: the API's default page, in id order, with a next.
  auto answer = ask(served, request("GET", "/api/v1/peers", bearer("reader")));
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(items_of(answer), (std::vector<std::string>{"a", "b"}));
  const auto body = json::parse(answer.body());
  ASSERT_TRUE(body && body->as_object().at("next").is_string());
  const std::string next(body->as_object().at("next").as_string());
  // The cursor reads on; a limit past the ceiling is cut to it.
  answer = ask(served, request("GET", "/api/v1/peers?cursor=" + next, bearer("reader")));
  EXPECT_EQ(items_of(answer), (std::vector<std::string>{"c", "d"}));
  answer = ask(served, request("GET", "/api/v1/peers?limit=50", bearer("reader")));
  EXPECT_EQ(items_of(answer), (std::vector<std::string>{"a", "b", "c"}));
  // A bad query is 400 invalid; a source that cannot read is 503 unavailable.
  answer = ask(served, request("GET", "/api/v1/peers?sort=nope", bearer("reader")));
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  answer = ask(served, request("GET", "/api/v1/down", bearer("reader")));
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "unavailable");
}

// --- The OpenAPI document -----------------------------------------------------

struct Row {
  std::string id;
  std::string state;
  int64_t count = 0;
  int64_t seen_unix_ms = 0;
  bool on = false;
};

ListSpec<Row> rows_spec() {
  using F = ListSpec<Row>::Field;
  return ListSpec<Row>(
      {
          F{ListField("id", FieldKind::string, {}, true), [](const Row& r) -> FieldValue { return r.id; }},
          F{ListField("state", FieldKind::enumeration, {"up", "down"}), [](const Row& r) -> FieldValue { return r.state; }},
          F{ListField("count", FieldKind::number), [](const Row& r) -> FieldValue { return r.count; }},
          F{ListField("seen_unix_ms", FieldKind::time), [](const Row& r) -> FieldValue { return r.seen_unix_ms; }},
          F{ListField("on", FieldKind::boolean), [](const Row& r) -> FieldValue { return r.on; }},
      },
      [](const Row& r) { return r.id; }, [](const Row& r) { return json::value(json::object{{"id", r.id}}); }, "state,id");
}

json::object document_of(Served& served) {
  const auto answer = ask(served, request("GET", "/api/v1/openapi.json", bearer("reader")));
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(answer[bhttp::field::content_type], "application/json");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  const auto body = json::parse(answer.body());
  if (!body || !body->is_object()) {
    ADD_FAILURE() << "no document: " << answer.body();
    return {};
  }
  return body->as_object();
}

const json::value* at(const json::value& from, std::initializer_list<std::string_view> path) {
  const json::value* here = &from;
  for (const auto key : path) {
    if (!here->is_object()) return nullptr;
    here = here->as_object().if_contains(key);
    if (!here) return nullptr;
  }
  return here;
}

std::vector<std::string> keys_of(const json::value* object) {
  std::vector<std::string> out;
  if (object && object->is_object())
    for (const auto& [key, value] : object->as_object()) out.emplace_back(key);
  std::sort(out.begin(), out.end());
  return out;
}

// The parameters of an operation, by name, as `<in>:<name>`.
std::vector<std::string> parameters_of(const json::value* operation) {
  std::vector<std::string> out;
  const auto* list = operation ? at(*operation, {"parameters"}) : nullptr;
  if (list && list->is_array())
    for (const auto& one : list->as_array()) out.push_back(std::string(one.at("in").as_string()) + ":" + std::string(one.at("name").as_string()));
  std::sort(out.begin(), out.end());
  return out;
}

const json::value* parameter(const json::value* operation, std::string_view name) {
  const auto* list = operation ? at(*operation, {"parameters"}) : nullptr;
  if (!list || !list->is_array()) return nullptr;
  for (const auto& one : list->as_array())
    if (one.at("name").as_string() == name) return &one;
  return nullptr;
}

TEST(AdminApi, TheOpenApiDocumentDescribesEveryRouteAsAdded) {
  const auto spec = rows_spec();
  VectorSource<Row> source(spec, [] { return std::vector<Row>{}; });
  ApiOptions options;
  options.version = "1.2.3";
  Served served(
      [&](Api& api) {
        RouteOptions summarised;
        summarised.summary = "one thing";
        api.add(http::Verb::get, "/api/v1/things/{id}", "lir:read", [](std::shared_ptr<Call>) {}, summarised);
        RouteOptions stepped;
        stepped.acr_values = {"phr", "phrh"};
        stepped.max_age = 300s;
        stepped.deadline = 90s;
        stepped.body_bytes = 4096;
        api.add(http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [](std::shared_ptr<Call>) {}, stepped);
        RouteOptions streamed;
        streamed.stream = true;
        api.add(http::Verb::get, "/api/v1/events", "lir:read", [](std::shared_ptr<Call>) {}, streamed);
        api.open(http::Verb::get, "/files/{rest...}", [](std::shared_ptr<Call>) {});
        add_list(api, "/api/v1/rows", "lir:read", spec, source);
      },
      options);
  const json::value document = document_of(served);

  EXPECT_EQ(document.at("openapi"), "3.1.0");
  EXPECT_EQ(document.at("info").at("title"), "lir");
  EXPECT_EQ(document.at("info").at("version"), "1.2.3");
  const auto* scheme = at(document, {"components", "securitySchemes", "bearer"});
  ASSERT_NE(scheme, nullptr);
  EXPECT_EQ(scheme->at("type"), "http");
  EXPECT_EQ(scheme->at("scheme"), "bearer");

  // Every route, a rest capture named as OpenAPI names it, the document's own included.
  EXPECT_EQ(keys_of(at(document, {"paths"})),
            (std::vector<std::string>{"/api/v1/events", "/api/v1/openapi.json", "/api/v1/rows", "/api/v1/things/{id}", "/files/{rest}"}));
  EXPECT_EQ(keys_of(at(document, {"paths", "/api/v1/things/{id}"})), (std::vector<std::string>{"get", "put"}));

  // The scope as the bearer scheme's; an open route needs nothing.
  const auto* get_thing = at(document, {"paths", "/api/v1/things/{id}", "get"});
  ASSERT_NE(get_thing, nullptr);
  EXPECT_EQ(get_thing->at("summary"), "one thing");
  EXPECT_EQ(get_thing->at("security"), json::parse(R"([{"bearer":["lir:read"]}])").value());
  EXPECT_EQ(parameters_of(get_thing), (std::vector<std::string>{"path:id"}));
  EXPECT_EQ(parameter(get_thing, "id")->at("required"), true);
  EXPECT_EQ(at(document, {"paths", "/api/v1/openapi.json", "get", "security"})->as_array(), json::parse(R"([{"bearer":["lir:read"]}])").value().as_array());
  const auto* files = at(document, {"paths", "/files/{rest}", "get"});
  ASSERT_NE(files, nullptr);
  EXPECT_TRUE(files->at("security").as_array().empty());
  EXPECT_EQ(parameters_of(files), (std::vector<std::string>{"path:rest"}));

  // The kit's settings for each route: the defaults, or the route's own.
  EXPECT_EQ(get_thing->at("x-tir-deadline-ms"), 30000);
  EXPECT_EQ(get_thing->at("x-tir-body-bytes"), 1024 * 1024);
  EXPECT_EQ(get_thing->as_object().count("x-tir-step-up"), 0u);
  const auto* put_thing = at(document, {"paths", "/api/v1/things/{id}", "put"});
  ASSERT_NE(put_thing, nullptr);
  EXPECT_EQ(put_thing->at("security"), json::parse(R"([{"bearer":["lir:things.write"]}])").value());
  EXPECT_EQ(put_thing->at("x-tir-deadline-ms"), 90000);
  EXPECT_EQ(put_thing->at("x-tir-body-bytes"), 4096);
  EXPECT_EQ(put_thing->at("x-tir-step-up"), json::parse(R"({"acr_values":["phr","phrh"],"max_age_s":300})").value());

  // A stream says so, and answers text/event-stream.
  const auto* events = at(document, {"paths", "/api/v1/events", "get"});
  ASSERT_NE(events, nullptr);
  EXPECT_EQ(events->at("x-tir-stream"), true);
  EXPECT_NE(at(*events, {"responses", "200", "content", "text/event-stream"}), nullptr);
  EXPECT_EQ(get_thing->as_object().count("x-tir-stream"), 0u);

  // Every answer may be the contract's error.
  EXPECT_EQ(at(*get_thing, {"responses", "default", "content", "application/json", "schema", "$ref"})->as_string(), "#/components/schemas/Error");
}

TEST(AdminApi, TheOpenApiDocumentNamesEachListsFieldsAndPaging) {
  const auto spec = rows_spec();
  VectorSource<Row> source(spec, [] { return std::vector<Row>{}; });
  using F = ListSpec<Row>::Field;
  const ListSpec<Row> untexted(
      {F{ListField("id"), [](const Row& r) -> FieldValue { return r.id; }}}, [](const Row& r) { return r.id; },
      [](const Row& r) { return json::value(json::string(r.id)); });
  VectorSource<Row> untexted_source(untexted, [] { return std::vector<Row>{}; });
  ApiOptions options;
  options.page_ceiling = 500;
  options.page_default = 20;
  Served served(
      [&](Api& api) {
        add_list(api, "/api/v1/rows", "lir:read", spec, source);
        add_list(api, "/api/v1/plain", "lir:read", untexted, untexted_source);
      },
      options);
  const json::value document = document_of(served);

  // Paging, the sort, q for a list with a text field, a filter for each field and a range for each number
  // and time.
  const auto* rows = at(document, {"paths", "/api/v1/rows", "get"});
  ASSERT_NE(rows, nullptr);
  EXPECT_EQ(parameters_of(rows), (std::vector<std::string>{
                                     "query:cursor",
                                     "query:filter[count]",
                                     "query:filter[count][gt]",
                                     "query:filter[count][gte]",
                                     "query:filter[count][lt]",
                                     "query:filter[count][lte]",
                                     "query:filter[id]",
                                     "query:filter[on]",
                                     "query:filter[seen_unix_ms]",
                                     "query:filter[seen_unix_ms][gt]",
                                     "query:filter[seen_unix_ms][gte]",
                                     "query:filter[seen_unix_ms][lt]",
                                     "query:filter[seen_unix_ms][lte]",
                                     "query:filter[state]",
                                     "query:limit",
                                     "query:q",
                                     "query:sort",
                                 }));
  EXPECT_EQ(parameter(rows, "limit")->at("schema"), json::parse(R"({"type":"integer","minimum":1})").value());
  EXPECT_EQ(parameter(rows, "filter[count][gt]")->at("schema").at("type"), "number");
  EXPECT_EQ(parameter(rows, "filter[seen_unix_ms][lte]")->at("schema").at("type"), "integer");

  // The list itself, as the console builds its screen from: each field's kind, an enumeration's order,
  // which q searches, the default order and the page sizes.
  EXPECT_EQ(rows->at("x-tir-list"), json::parse(R"({
    "fields": [
      {"name":"id","kind":"string","text":true},
      {"name":"state","kind":"enumeration","values":["up","down"],"text":false},
      {"name":"count","kind":"number","text":false},
      {"name":"seen_unix_ms","kind":"time","text":false},
      {"name":"on","kind":"boolean","text":false}
    ],
    "default_sort": "state,id",
    "page_default": 20,
    "page_ceiling": 500
  })")
                                        .value());
  EXPECT_EQ(at(*rows, {"responses", "200", "content", "application/json", "schema", "$ref"})->as_string(), "#/components/schemas/Page");
  ASSERT_NE(at(document, {"components", "schemas", "Page"}), nullptr);
  ASSERT_NE(at(document, {"components", "schemas", "Error"}), nullptr);

  // No text field: no q.
  const auto* plain = at(document, {"paths", "/api/v1/plain", "get"});
  ASSERT_NE(plain, nullptr);
  EXPECT_EQ(parameters_of(plain), (std::vector<std::string>{"query:cursor", "query:filter[id]", "query:limit", "query:sort"}));
  EXPECT_EQ(plain->at("x-tir-list").at("default_sort"), "id");
}

TEST(AdminApi, TheOpenApiDocumentNeedsTheServicesReadScope) {
  Served served(things);
  served.verifier.known["writer-only"] = resolved({"lir:things.write"});
  EXPECT_EQ(code_of(ask(served, request("GET", "/api/v1/openapi.json"))), "unauthorized");
  EXPECT_EQ(code_of(ask(served, request("GET", "/api/v1/openapi.json", bearer("writer-only")))), "forbidden");
  EXPECT_EQ(ask(served, request("GET", "/api/v1/openapi.json", bearer("reader"))).result(), http::Status::ok);
}

TEST(AdminApi, AListAddedByAddListAnswersItsPagesAndCarriesItsSchema) {
  const auto spec = rows_spec();
  VectorSource<Row> source(spec, [] { return std::vector<Row>{{"b", "down"}, {"a", "up"}, {"c", "up"}}; });
  Served served([&](Api& api) { add_list(api, "/api/v1/rows", "lir:read", spec, source); });
  const auto answer = ask(served, request("GET", "/api/v1/rows", bearer("reader")));
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(json::parse(answer.body()).value(), json::parse(R"({"items":[{"id":"a"},{"id":"c"},{"id":"b"}],"next":null})").value());
  const auto& added = served.api->added().back();
  ASSERT_TRUE(added.options.list.has_value());
  EXPECT_EQ(added.options.list->default_sort, "state,id");
  EXPECT_EQ(added.options.list->fields.size(), 5u);
}

// --- The stream and route bounds (0.16.0) -------------------------------------
// The rulings of 2026-12-14 and the coordinating session's of 2026-12-15: an event has a bound of its own,
// a stream's queue another, and every other route a whole bound of its deadline and its transfer.

Api::Counts counted(const Served& served, http::Verb method, const std::string& pattern) {
  for (const auto& route : served.api->counts())
    if (route.method == method && route.pattern == pattern) return route;
  ADD_FAILURE() << "no route " << pattern;
  return Api::Counts{};
}

// Reads raw bytes until the last of them are `tail`; false when the connection ends first, or after ten
// seconds, a bound on a hang and never a proof.
bool drained_to(Client& client, const std::string& tail) {
  std::string last;
  const auto until = std::chrono::steady_clock::now() + 10s;
  while (last != tail) {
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
    last.append(chunk.data(), got->second);
    if (last.size() > tail.size()) last.erase(0, last.size() - tail.size());
  }
  return true;
}

// Whether the connection ends, taking whatever comes; false when it has not in ten seconds.
bool cut(Client& client) {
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

// Sends `bytes` one at a time, moving the clock `step` after the server has read each: the core's idle never
// passes while a byte comes every step.
void trickle(Served& served, Client& client, const std::string& bytes, std::chrono::milliseconds step) {
  for (const char byte : bytes) {
    const auto read = served.time.reads();
    client.send(std::string(1, byte));
    ASSERT_TRUE(served.time.await_reads(read + 1, 10s)) << "the server read nothing in ten seconds";
    served.time.advance(step);
  }
}

std::string posted(const std::string& target, size_t length) {
  return "POST " + target + " HTTP/1.1\r\nHost: x\r\n" + bearer("writer") + console_origin +
         "Content-Type: application/json\r\nContent-Length: " + std::to_string(length) + "\r\n\r\n";
}

// A route reading a body of one string field, `n`, that holds its call once the body is in.
Handler holds_after_its_body(std::promise<void>& reading, std::promise<std::shared_ptr<Call>>& read) {
  return [&reading, &read](std::shared_ptr<Call> call) {
    call->read_json({{"n", json::kind::string, true}}, [&read, call](std::optional<json::object> body) {
      if (body) read.set_value(call);
    });
    reading.set_value();
  };
}

TEST(AdminApi, AnEventLargerThanItsRoutesBoundIsRefusedAndCountedAndTheStreamGoesOn) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<bool> large;
  std::promise<bool> small;
  Served served([&](Api& api) {
    auto options = stream_route();
    options.event_bytes = 16;
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held,
                     [&](const std::shared_ptr<Call>& call) {
                       call->write(std::string(17, 'x'), [&](bool ok) { large.set_value(ok); });
                       call->write("data: 1\n\n", [&](bool ok) { small.set_value(ok); });
                     }),
            options);
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  auto call = held.get_future().get();
  EXPECT_FALSE(told_within(large));
  EXPECT_TRUE(told_within(small));
  EXPECT_TRUE(client.await("data: 1\n\n"));
  const auto counts = counted(served, http::Verb::get, "/api/v1/events");
  EXPECT_EQ(counts.events_refused, 1u);
  EXPECT_EQ(counts.stream_overflows, 0u);
}

// A client that takes too little against a service that writes on: the write in flight waits on it, the
// queue behind it is bounded, and the write that would pass the bound ends the stream, it and the queued
// pieces told false at once, so what the stream holds stays at its bound. The piece in flight is past the
// kernel's buffers, so it stays in flight however the kernel tunes them.
TEST(AdminApi, AStreamWhoseClientFallsPastItsQueueBoundEndsAndIsCounted) {
  std::promise<std::shared_ptr<Call>> held;
  std::promise<bool> queued;
  std::promise<bool> overflowing;
  std::promise<bool> after;
  const size_t half = 40 * 1024 * 1024;
  Served served([&](Api& api) {
    auto options = stream_route();
    options.event_bytes = past_the_buffers;
    options.stream_queue_bytes = past_the_buffers;
    api.add(http::Verb::get, "/api/v1/events", "lir:read",
            streamer(held, [&](const std::shared_ptr<Call>& call) { call->write(std::string(past_the_buffers, 'x'), {}); }), options);
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/events", bearer("reader")));
  auto call = held.get_future().get();
  // Its first bytes have come, so the piece has left the queue.
  ASSERT_TRUE(client.await("xxxx"));
  call->write(std::string(half, 'q'), [&](bool ok) { queued.set_value(ok); });
  call->write(std::string(half, 'o'), [&](bool ok) { overflowing.set_value(ok); });
  EXPECT_FALSE(told_within(overflowing));
  EXPECT_FALSE(told_within(queued));
  call->write("data: late\n\n", [&](bool ok) { after.set_value(ok); });
  EXPECT_FALSE(told_within(after));
  const auto counts = counted(served, http::Verb::get, "/api/v1/events");
  EXPECT_EQ(counts.stream_overflows, 1u);
  EXPECT_EQ(counts.events_refused, 0u);
  // Taking the rest, the client reads the piece that was in flight, then the stream's end and nothing queued.
  EXPECT_TRUE(drained_to(client, "x\r\n0\r\n\r\n"));
}

// The whole bound is the deadline, the transfer and the core's margin: 2 + 1 + 1 s here. A body still coming
// then is the client's slowness, answered 408, not the handler's, which the deadline answers.
TEST(AdminApi, ABodyStillComingAtItsWholeBoundIs408AndCounted) {
  std::promise<void> reading;
  std::promise<std::shared_ptr<Call>> read;
  Served served([&](Api& api) {
    RouteOptions options;
    options.deadline = 2000ms;
    options.transfer = 1000ms;
    api.add(http::Verb::post, "/api/v1/things", "lir:things.write", holds_after_its_body(reading, read), options);
  });
  const std::string body = R"({"n":"abcdefgh"})";
  Client client(served.port());
  client.send(posted("/api/v1/things", body.size()));
  ASSERT_EQ(reading.get_future().wait_for(10s), std::future_status::ready);
  // Eight steps of half a second: the deadline passes at the fourth, the whole bound at the eighth.
  trickle(served, client, body.substr(0, 8), 500ms);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::request_timeout);
  EXPECT_EQ(code_of(answer), "invalid");
  const auto counts = counted(served, http::Verb::post, "/api/v1/things");
  EXPECT_EQ(counts.bodies_timed_out, 1u);
  EXPECT_EQ(counts.answers_cut, 0u);
}

// The body is read off the handler's clock: a client slower than the deadline, within the transfer, is
// served, and the deadline runs on from the body's end with what was left of it.
TEST(AdminApi, ABodySlowerThanItsDeadlineIsReadOffItsClock) {
  std::promise<void> reading;
  std::promise<std::shared_ptr<Call>> read;
  Served served([&](Api& api) {
    RouteOptions options;
    options.deadline = 2000ms;
    api.add(http::Verb::post, "/api/v1/things", "lir:things.write", holds_after_its_body(reading, read), options);
  });
  const std::string body = R"({"n":"abcdefgh"})";
  Client client(served.port());
  client.send(posted("/api/v1/things", body.size()));
  ASSERT_EQ(reading.get_future().wait_for(10s), std::future_status::ready);
  // Six and a half seconds of body, three deadlines.
  trickle(served, client, body.substr(0, body.size() - 3), 500ms);
  client.send(body.substr(body.size() - 3));
  auto future = read.get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready) << "the body was not read";
  auto call = future.get();
  served.time.advance(1999ms);
  EXPECT_FALSE(call->answered());
  served.time.advance(1ms);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "timed_out");
}

// What is left of the deadline after the body never runs past the deadline and the transfer from the call's
// start, so the kit's 503 comes before the core's whole bound: 2 s + 3 s here.
TEST(AdminApi, TheDeadlineAfterASlowBodyEndsWithinItsTransfer) {
  std::promise<void> reading;
  std::promise<std::shared_ptr<Call>> read;
  Served served([&](Api& api) {
    RouteOptions options;
    options.deadline = 2000ms;
    options.transfer = 3000ms;
    api.add(http::Verb::post, "/api/v1/things", "lir:things.write", holds_after_its_body(reading, read), options);
  });
  const std::string body = R"({"n":"ab"})";
  Client client(served.port());
  client.send(posted("/api/v1/things", body.size()));
  ASSERT_EQ(reading.get_future().wait_for(10s), std::future_status::ready);
  // Nine steps: the body ends at 4.5 s, with all 2 s of the deadline left.
  trickle(served, client, body.substr(0, 9), 500ms);
  client.send(body.substr(9));
  auto future = read.get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready) << "the body was not read";
  auto call = future.get();
  served.time.advance(499ms);
  EXPECT_FALSE(call->answered());
  served.time.advance(1ms);
  const auto answer = client.answer();
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "timed_out");
}

// An answer the client takes too slowly to finish by the whole bound is cut there: 2 + 1 + 1 s.
TEST(AdminApi, AnAnswerStillGoingAtItsWholeBoundIsCutAndCounted) {
  Served served([&](Api& api) {
    RouteOptions options;
    options.deadline = 2000ms;
    options.transfer = 1000ms;
    api.add(
        http::Verb::get, "/api/v1/large", "lir:read",
        [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::string(std::string(past_the_buffers, 'x'))); }, options);
  });
  Client client(served.port());
  client.send(request("GET", "/api/v1/large", bearer("reader")));
  // 4 MiB a second, so the core's idle never passes. The count is read before the client takes: the server's
  // write may already wait on it, and the bytes taken free room in the buffers, so the write goes on and its
  // progress reads the clock. Sixteen of the 64 MiB, with what the buffers hold, leave the answer going.
  for (int second = 0; second < 4; ++second) {
    const auto read = served.time.reads();
    ASSERT_TRUE(client.take(4 * 1024 * 1024));
    ASSERT_TRUE(served.time.await_reads(read + 1, 10s)) << "the server wrote nothing in ten seconds";
    served.time.advance(1000ms);
  }
  EXPECT_TRUE(cut(client));
  const auto counts = counted(served, http::Verb::get, "/api/v1/large");
  EXPECT_EQ(counts.answers_cut, 1u);
  EXPECT_EQ(counts.bodies_timed_out, 0u);
}

// The defaults, and each route's own: the OpenAPI document carries the bounds the routes run under.
TEST(AdminApi, TheBoundsDefaultsAndARoutesOwnAreInTheOpenApiDocument) {
  const auto routes = [](Api& api) {
    const auto none = [](std::shared_ptr<Call>) {};
    api.add(http::Verb::get, "/api/v1/plain", "lir:read", none);
    RouteOptions slow;
    slow.transfer = 90000ms;
    api.add(http::Verb::get, "/api/v1/slow", "lir:read", none, slow);
    api.add(http::Verb::get, "/api/v1/events", "lir:read", none, stream_route());
    auto small = stream_route();
    small.event_bytes = 1000;
    api.add(http::Verb::get, "/api/v1/small", "lir:read", none, small);
    auto queued = stream_route();
    queued.stream_queue_bytes = 5000;
    api.add(http::Verb::get, "/api/v1/queued", "lir:read", none, queued);
  };
  const auto field = [](const json::object& document, const std::string& path, const char* name) -> std::optional<int64_t> {
    const auto& operation = document.at("paths").at(path).at("get").as_object();
    const auto* found = operation.if_contains(name);
    if (!found) return std::nullopt;
    return found->to_number<int64_t>();
  };
  Served defaults(routes);
  const auto document = defaults.api->openapi();
  EXPECT_EQ(field(document, "/api/v1/plain", "x-tir-transfer-ms"), 30000);
  EXPECT_EQ(field(document, "/api/v1/slow", "x-tir-transfer-ms"), 90000);
  EXPECT_EQ(field(document, "/api/v1/events", "x-tir-transfer-ms"), std::nullopt);
  EXPECT_EQ(field(document, "/api/v1/events", "x-tir-event-bytes"), 1024 * 1024);
  EXPECT_EQ(field(document, "/api/v1/events", "x-tir-queue-bytes"), 4 * 1024 * 1024);
  EXPECT_EQ(field(document, "/api/v1/events", "x-tir-total-ms"), std::nullopt);
  EXPECT_EQ(field(document, "/api/v1/small", "x-tir-event-bytes"), 1000);
  EXPECT_EQ(field(document, "/api/v1/small", "x-tir-queue-bytes"), 4000);
  EXPECT_EQ(field(document, "/api/v1/queued", "x-tir-event-bytes"), 1024 * 1024);
  EXPECT_EQ(field(document, "/api/v1/queued", "x-tir-queue-bytes"), 5000);
  ApiOptions options;
  options.stream_total = 600000ms;
  options.stream_queue_bytes = 7000;
  options.transfer = 45000ms;
  Served set(routes, options);
  const auto changed = set.api->openapi();
  EXPECT_EQ(field(changed, "/api/v1/plain", "x-tir-transfer-ms"), 45000);
  EXPECT_EQ(field(changed, "/api/v1/slow", "x-tir-transfer-ms"), 90000);
  EXPECT_EQ(field(changed, "/api/v1/events", "x-tir-total-ms"), 600000);
  EXPECT_EQ(field(changed, "/api/v1/events", "x-tir-queue-bytes"), 7000);
  EXPECT_EQ(field(changed, "/api/v1/queued", "x-tir-queue-bytes"), 5000);
}

// --- Tir Admin's whole error table, and evidence (0.16.0; admin-api.md, the error table) ----------------------

TEST(AdminCodes, InternalAndTheMajorityCodesAreTheContractsToo) {
  EXPECT_EQ(Code::internal().name, "internal");
  EXPECT_EQ(Code::internal().status, http::Status::internal_server_error);
  EXPECT_EQ(Code::no_majority().name, "no_majority");
  EXPECT_EQ(Code::no_majority().status, http::Status::conflict);
  EXPECT_EQ(Code::short_of_majority().name, "short_of_majority");
  EXPECT_EQ(Code::short_of_majority().status, http::Status::service_unavailable);
}

TEST(AdminCodes, EvidenceRidesBesideTheCodeAndMessageOnlyWhenGiven) {
  EXPECT_EQ(
      json::to_bytes(error_json(Code::short_of_majority(), "kept by one", json::object{{"held", 1}, {"needed", 2}, {"members", 3}})),
      json::to_bytes(json::parse(R"({"error":{"code":"short_of_majority","message":"kept by one","evidence":{"held":1,"needed":2,"members":3}}})").value()));
  EXPECT_EQ(json::to_bytes(error_json(Code::no_majority(), "no", {})),
            json::to_bytes(json::parse(R"({"error":{"code":"no_majority","message":"no"}})").value()));
}

TEST(AdminApi, ARefusalCarriesItsEvidenceAndTheKitsHeaders) {
  Served served([](Api& api) {
    api.add(http::Verb::post, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) {
      call->refuse(Code::short_of_majority(), "the change is kept by one member of three", {}, json::object{{"held", 1}, {"needed", 2}, {"members", 3}});
    });
    api.add(http::Verb::get, "/api/v1/broken", "lir:read", [](std::shared_ptr<Call> call) { call->refuse(Code::internal(), "the store failed"); });
  });
  const auto kept = ask(served, request("POST", "/api/v1/things", bearer("reader") + console_origin));
  EXPECT_EQ(kept.result(), http::Status::service_unavailable);
  EXPECT_EQ(json::parse(kept.body()).value(), json::parse(R"({"error":{"code":"short_of_majority","message":"the change is kept by one member of three",
    "evidence":{"held":1,"needed":2,"members":3}}})")
                                                  .value());
  EXPECT_EQ(kept[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(kept[bhttp::field::cache_control], "no-store");
  const auto broken = ask(served, request("GET", "/api/v1/broken", bearer("reader")));
  EXPECT_EQ(broken.result(), http::Status::internal_server_error);
  EXPECT_EQ(json::parse(broken.body()).value(), json::parse(R"({"error":{"code":"internal","message":"the store failed"}})").value());
}

// --- Checks inside a handler, where they depend on the request (0.16.0) --------------------------------------

TEST(AdminApi, ACallHoldsAScopeByTheRoutesRule) {
  Served served([](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) {
      json::array held;
      for (const std::string scope : {"lir:read", "lir:things.write", "lir:admin", "lugh:read"}) held.push_back(call->has_scope(scope));
      call->respond(http::Status::ok, json::object{{"held", std::move(held)}});
    });
  });
  served.verifier.known["admin"] = resolved({"lir:admin"});
  served.verifier.known["theirs"] = resolved({"lir:read", "lugh:admin", "lir:administer"});
  const std::vector<std::pair<std::string, std::string>> expected = {{"reader", R"({"held":[true,false,false,false]})"},
                                                                     {"writer", R"({"held":[true,true,false,false]})"},
                                                                     {"admin", R"({"held":[true,true,true,false]})"},
                                                                     {"theirs", R"({"held":[true,false,false,false]})"}};
  for (const auto& [token, held] : expected)
    EXPECT_EQ(json::parse(ask(served, request("GET", "/api/v1/things", bearer(token))).body()).value(), json::parse(held).value()) << token;
}

TEST(AdminApi, DemandScopeAnswers403AsARouteWouldAndSaysFalse) {
  std::atomic<int> changed{0};
  Served served([&](Api& api) {
    api.add(http::Verb::patch, "/api/v1/things/{id}", "lir:read", [&](std::shared_ptr<Call> call) {
      if (!call->demand_scope("lir:things.write")) return;
      ++changed;
      call->respond_empty(http::Status::no_content);
    });
  });
  const auto refused = ask(served, request("PATCH", "/api/v1/things/a", bearer("reader") + console_origin));
  EXPECT_EQ(refused.result(), http::Status::forbidden);
  EXPECT_EQ(code_of(refused), "forbidden");
  EXPECT_EQ(refused[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(changed.load(), 0);
  EXPECT_EQ(ask(served, request("PATCH", "/api/v1/things/a", bearer("writer"))).result(), http::Status::no_content);
  EXPECT_EQ(changed.load(), 1);
}

TEST(AdminApi, DemandStepUpAnswersTheChallengeARouteSendsAndSaysFalse) {
  RouteOptions strong;
  strong.acr_values = {"mfa", "phr"};
  strong.max_age = 300s;
  Served served([&](Api& api) {
    api.add(http::Verb::post, "/api/v1/route", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, strong);
    api.add(http::Verb::post, "/api/v1/inside", "lir:read", [](std::shared_ptr<Call> call) {
      if (!call->demand_step_up({"mfa", "phr"}, 300s)) return;
      call->respond_empty(http::Status::no_content);
    });
    api.add(http::Verb::post, "/api/v1/any", "lir:read", [](std::shared_ptr<Call> call) {
      if (!call->demand_step_up({}, std::nullopt)) return;
      call->respond_empty(http::Status::no_content);
    });
  });
  served.verifier.known["weak"] = resolved({"lir:read"}, "pwd", now_ms - 1000);
  served.verifier.known["old"] = resolved({"lir:read"}, "mfa", now_ms - 301000);
  served.verifier.known["strong"] = resolved({"lir:read"}, "phr", now_ms - 1000);
  for (const std::string token : {"weak", "old", "reader"}) {
    const auto route = ask(served, request("POST", "/api/v1/route", bearer(token)));
    EXPECT_EQ(route[bhttp::field::www_authenticate], R"(Bearer error="insufficient_user_authentication", acr_values="mfa phr", max_age="300")") << token;
    const auto inside = ask(served, request("POST", "/api/v1/inside", bearer(token) + console_origin));
    EXPECT_EQ(inside.result(), http::Status::unauthorized) << token;
    EXPECT_EQ(code_of(inside), "step_up_required") << token;
    EXPECT_EQ(inside[bhttp::field::www_authenticate], route[bhttp::field::www_authenticate]) << token;
    EXPECT_EQ(inside[bhttp::field::access_control_allow_origin], "https://console.example") << token;
    EXPECT_EQ(ask(served, request("POST", "/api/v1/any", bearer(token))).result(), http::Status::no_content) << token;
  }
  EXPECT_EQ(ask(served, request("POST", "/api/v1/inside", bearer("strong"))).result(), http::Status::no_content);
}

// --- HEAD, where a route asks for it (0.16.0; RFC 9110 9.1) ---------------------------------------------------

bhttp::response<bhttp::string_body> ask_head(Served& served, const std::string& text) {
  Client client(served.port());
  client.send(text);
  bhttp::response_parser<bhttp::string_body> parser;
  parser.skip(true);
  bhttp::read(client.socket, client.buffer, parser);
  return parser.release();
}

TEST(AdminApi, AServicesGetRouteAnswersHeadOnlyWhenItAsksAndAsGetIsChecked) {
  RouteOptions with_head;
  with_head.head = true;
  Served served([&](Api& api) {
    things(api);
    api.add(
        http::Verb::get, "/api/v1/both", "lir:read", [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"a", 1}}); }, with_head);
  });
  EXPECT_EQ(ask_head(served, request("HEAD", "/api/v1/things", bearer("reader"))).result(), http::Status::not_found);
  const auto head = ask_head(served, request("HEAD", "/api/v1/both", bearer("reader") + console_origin));
  EXPECT_EQ(head.result(), http::Status::ok);
  EXPECT_EQ(head[bhttp::field::content_length], "7");
  EXPECT_EQ(head[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(ask_head(served, request("HEAD", "/api/v1/both")).result(), http::Status::unauthorized);
  // Not a route of its own: the document, the counts and the preflight's methods are as before.
  EXPECT_EQ(served.api->added().size(), 3u);
}

// --- A route's own OpenAPI (0.16.0) ------------------------------------------------------------------------

// A copy: a reference into `document` reads as dangling to GCC, whose check sees the string arguments.
json::object operation_of(const json::object& document, const std::string& path, const std::string& method) {
  return document.at("paths").as_object().at(path).as_object().at(method).as_object();
}

TEST(AdminApi, TheDocumentCarriesARoutesOwnParametersBodyAndResponsesAsGiven) {
  RouteOptions described;
  described.summary = "change a thing";
  described.parameters = json::array{json::object{{"name", "dry_run"}, {"in", "query"}, {"required", false}, {"schema", json::object{{"type", "boolean"}}}}};
  described.request_body = json::object{
      {"required", true}, {"content", json::object{{"application/json", json::object{{"schema", json::object{{"$ref", "#/components/schemas/Thing"}}}}}}}};
  described.responses = json::object{
      {"200", json::object{{"description", "the thing"}, {"headers", json::object{{"ETag", json::object{{"schema", json::object{{"type", "string"}}}}}}}}},
      {"404", json::object{{"description", "no such thing"}}}};
  Served served([&](Api& api) {
    things(api);
    api.add(
        http::Verb::put, "/api/v1/things/{id}", "lir:things.write", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); },
        described);
  });
  const auto document = served.api->openapi();
  const auto operation = operation_of(document, "/api/v1/things/{id}", "put");
  EXPECT_EQ(operation.at("parameters"), json::parse(R"([{"name":"id","in":"path","required":true,"schema":{"type":"string"}},
    {"name":"dry_run","in":"query","required":false,"schema":{"type":"boolean"}}])")
                                            .value());
  EXPECT_EQ(operation.at("requestBody"), json::value(*described.request_body));
  const auto& responses = operation.at("responses").as_object();
  EXPECT_EQ(responses.at("200"), described.responses.at("200"));
  EXPECT_EQ(responses.at("404"), described.responses.at("404"));
  EXPECT_TRUE(responses.contains("default"));
  EXPECT_TRUE(responses.contains("2XX"));
  // A route that names none has none.
  EXPECT_FALSE(operation_of(document, "/api/v1/things", "get").contains("requestBody"));
  EXPECT_FALSE(operation_of(document, "/api/v1/things", "get").contains("parameters"));
}

TEST(AdminApi, AListsItemSchemaDescribesTheItemsOfItsPage) {
  RouteOptions typed;
  typed.list = ListSchema{{ListField("id")}, ""};
  typed.item_schema = json::object{{"$ref", "#/components/schemas/Thing"}};
  RouteOptions untyped;
  untyped.list = ListSchema{{ListField("id")}, ""};
  Served served([&](Api& api) {
    api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, typed);
    api.add(http::Verb::get, "/api/v1/others", "lir:read", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); }, untyped);
  });
  const auto document = served.api->openapi();
  const auto page_schema = [&](const std::string& path) {
    return operation_of(document, path, "get")
        .at("responses")
        .as_object()
        .at("200")
        .as_object()
        .at("content")
        .as_object()
        .at("application/json")
        .as_object()
        .at("schema");
  };
  EXPECT_EQ(page_schema("/api/v1/things"), json::parse(R"({"allOf":[{"$ref":"#/components/schemas/Page"},
    {"type":"object","properties":{"items":{"type":"array","items":{"$ref":"#/components/schemas/Thing"}}}}]})")
                                               .value());
  EXPECT_EQ(page_schema("/api/v1/others"), json::parse(R"({"$ref":"#/components/schemas/Page"})").value());
}

TEST(AdminApi, TheServicesSchemasAreMergedBesideTheKitsWhichKeepTheirOwnNames) {
  ApiOptions options;
  options.schemas = json::object{{"Thing", json::object{{"type", "object"}}}, {"Error", json::object{{"type", "string"}}}};
  Served served(things, options);
  const auto document = served.api->openapi();
  const auto& schemas = document.at("components").as_object().at("schemas").as_object();
  EXPECT_EQ(schemas.at("Thing"), json::value(json::object{{"type", "object"}}));
  EXPECT_EQ(schemas.at("Error").as_object().at("type"), json::value("object"));
  EXPECT_TRUE(schemas.contains("Page"));
}

}  // namespace
}  // namespace dannan::admin
