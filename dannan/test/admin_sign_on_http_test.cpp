//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The admin kit's password sign-on over HTTP (TODO/2026-12-23-admin-password-sign-on.md, "The route"): what
// POST /session and DELETE /session answer, the body's types, shapes and bound, CORS and the preflight,
// no-store, Retry-After, step-up, and a session beside configured tokens behind FirstOf. Every far end is a
// plain socket writing HTTP/1.1 by hand; the sign-on itself, without HTTP, is admin_sign_on_test.cpp's.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/sign_on.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/json/json.h"
#include "dannan/listen/limits.h"
#include "dannan/listen/listener.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/sign_on_fakes.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::admin {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;
using Answer = bhttp::response<bhttp::string_body>;

constexpr uint64_t now_ms = 1793700000000ull;
constexpr uint64_t hour_ms = 60ull * 60 * 1000;
// The password both users of these tests have.
const std::string password = "correct horse battery staple";
const size_t npos = std::string::npos;

// The configured tokens, by their text: what stands beside the sign-on behind FirstOf.
struct FakeVerifier final : Verifier {
  std::map<std::string, Verdict> known;
  std::atomic<int> asked{0};
  void verify(std::string credential, asio::any_io_executor executor, std::function<void(Verdict)> done) override {
    ++asked;
    Verdict verdict;
    if (const auto found = known.find(credential); found != known.end()) verdict = found->second;
    asio::post(executor, [done = std::move(done), verdict = std::move(verdict)] { done(verdict); });
  }
};

struct Io {
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  Io() {
    for (int i = 0; i < 2; ++i) threads.emplace_back([this] { context.run(); });
  }
  // Ends the threads; a second call does nothing.
  void stop() {
    work.reset();
    context.stop();
    for (auto& thread : threads)
      if (thread.joinable()) thread.join();
  }
  ~Io() { stop(); }
};

listen::ListenerConfig plain() {
  listen::ListenerConfig config;
  config.name = "admin";
  config.host = "127.0.0.1";
  return config;
}

// One closed route, which says who asked.
void things(Api& api) {
  api.add(http::Verb::get, "/api/v1/things", "lir:read",
          [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"subject", call->principal().subject}}); });
}

// What a test sets before the server is made.
struct RouteBed {
  SignOnOptions sign_on;
  std::vector<std::string> cors_origins{"https://console.example"};
  // The proxies whose forwarded fields the server believes: how a test's sign-on comes from another address.
  std::vector<listen::Prefix> trusted_proxies;
  // Called as each password check begins, on the server's thread.
  std::function<void()> entering;
  std::function<void(Api&)> routes = things;
};

// A PasswordSignOn, with the configured tokens behind it in a FirstOf, as the verifier of an Api on a server
// of its own. Passwords are hashed on the server's own threads.
struct Served {
  Io io;
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  crypto::openssl::SystemEntropy entropy;
  std::shared_ptr<test::RecordingSink> log = std::make_shared<test::RecordingSink>();
  test::HeldUsers store;
  test::FormHash hasher;
  FakeVerifier tokens;
  std::unique_ptr<PasswordSignOn> sign_on;
  std::unique_ptr<FirstOf> first;
  std::unique_ptr<Api> api;
  listen::StreamListener listener{io.context, plain(), &time};
  std::unique_ptr<http::Server> server;

  explicit Served(RouteBed setup = {}) {
    User ada;
    ada.username = "ada";
    ada.subject = "user-1";
    ada.name = "Ada";
    ada.stored = hasher.hash(test::secret_of(password), test::form_cost);
    ada.scopes = {"lir:admin", "lir:read"};
    store.held.push_back(std::move(ada));
    User bob;
    bob.username = "bob";
    bob.subject = "user-2";
    bob.stored = hasher.hash(test::secret_of(password), test::form_cost);
    bob.scopes = {"lir:read"};
    store.held.push_back(std::move(bob));
    hasher.entering = std::move(setup.entering);
    setup.sign_on.unknown_cost = test::form_cost;

    Verdict reader;
    reader.kind = Verdict::Kind::resolved;
    reader.principal.subject = "a-token";
    reader.principal.scopes = {"lir:read"};
    tokens.known["reader"] = std::move(reader);

    sign_on = std::make_unique<PasswordSignOn>(setup.sign_on, store, hasher, sha3, entropy, time, wall, io.context.get_executor(),
                                               status::ScopedLogger(log, "admin.sign-on"));
    first =
        std::make_unique<FirstOf>(std::vector<FirstOf::Entry>{FirstOf::Entry{*sign_on, std::string(session_prefix)}, FirstOf::Entry{tokens, std::string()}});
    ApiOptions options;
    options.service = "lir";
    options.cors_origins = setup.cors_origins;
    api = std::make_unique<Api>(options, *first, time, wall, io.context.get_executor(), status::ScopedLogger(std::make_shared<status::NullSink>(), "admin"));
    sign_on->add_routes(*api);
    if (setup.routes) setup.routes(*api);
    http::Router router;
    api->install(router);
    http::ServerOptions server_options;
    server_options.time = &time;
    server_options.error_body = api->error_body();
    server_options.trusted_proxies = setup.trusted_proxies;
    server = std::make_unique<http::Server>(io.context.get_executor(), std::move(server_options), std::move(router), nullptr,
                                            status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
  }
  ~Served() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener.stop();
    // No thread runs a hash while the sign-on is destroyed.
    io.stop();
  }
  uint16_t port() const { return listener.port(); }
};

struct Client {
  asio::io_context io;
  tcp::socket socket{io};
  boost::beast::flat_buffer buffer;
  explicit Client(uint16_t port) { socket.connect({asio::ip::make_address("127.0.0.1"), port}); }
  void send(const std::string& text) { asio::write(socket, asio::buffer(text)); }
  // The next answer; a failure, never a hang, when none has come in ten seconds of real time.
  Answer answer() {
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
};

std::string request(const std::string& method, const std::string& target, const std::string& fields = {}, const std::string& body = {}) {
  std::string out = method + " " + target + " HTTP/1.1\r\nHost: x\r\n" + fields;
  if (!body.empty() || method == "PUT" || method == "POST") out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  return out + "\r\n" + body;
}

std::string bearer(const std::string& token) { return "Authorization: Bearer " + token + "\r\n"; }
const std::string console_origin = "Origin: https://console.example\r\n";
const std::string json_type = "Content-Type: application/json\r\n";
// A sign-on a trusted proxy passes on from another address, over a listener without TLS.
const std::string from_afar = "X-Forwarded-For: 203.0.113.5\r\n";

Answer ask(Served& served, const std::string& text) {
  Client client(served.port());
  client.send(text);
  return client.answer();
}

std::string text_of(const json::value& value) {
  const auto bytes = json::to_bytes(value);
  return std::string(bytes.begin(), bytes.end());
}

// The body a page posts.
std::string pair_of(const std::string& username, const std::string& secret) { return text_of(json::object{{"username", username}, {"password", secret}}); }

// POST /session with a username and a password, as JSON.
std::string signing_on(const std::string& username, const std::string& secret, const std::string& fields = {}) {
  return request("POST", "/session", json_type + fields, pair_of(username, secret));
}

// POST /session with `body` as it stands, said to be JSON.
std::string posting(const std::string& body) { return request("POST", "/session", json_type, body); }

// The same with no length declared: `body` as one chunk.
std::string chunked(const std::string& body) {
  std::ostringstream size;
  size << std::hex << body.size();
  return "POST /session HTTP/1.1\r\nHost: x\r\n" + json_type + "Transfer-Encoding: chunked\r\n\r\n" + size.str() + "\r\n" + body + "\r\n0\r\n\r\n";
}

std::string code_of(const Answer& answer) {
  const auto body = json::parse(answer.body());
  if (!body || !body->is_object() || !body->as_object().contains("error")) return "<no error body: " + answer.body() + ">";
  return std::string(body->as_object().at("error").as_object().at("code").as_string());
}

// The token a 200 holds; empty, with a failure, when the answer is not one.
std::string token_of(const Answer& answer) {
  const auto body = json::parse(answer.body());
  if (answer.result() != http::Status::ok || !body || !body->is_object() || !body->as_object().contains("token")) {
    ADD_FAILURE() << "not signed on: " << answer.result_int() << " " << answer.body();
    return {};
  }
  return std::string(body->as_object().at("token").as_string());
}

std::string signed_on(Served& served, const std::string& username = "ada") { return token_of(ask(served, signing_on(username, password))); }

// An answer's fields, each as "name: value", in order of name.
std::vector<std::string> fields_of(const Answer& answer) {
  std::vector<std::string> out;
  for (const auto& field : answer.base()) out.push_back(std::string(field.name_string()) + ": " + std::string(field.value()));
  std::sort(out.begin(), out.end());
  return out;
}

// All an answer says: its reason, its fields and its body.
std::string whole(const Answer& answer) {
  std::string out(answer.reason());
  for (const auto& field : fields_of(answer)) out += "\n" + field;
  return out + "\n\n" + answer.body();
}

// --- POST /session ---------------------------------------------------------------

TEST(AdminSignOnRoute, ASignOnAnswers200WithTheTokenAndWhoItIs) {
  Served served;
  const auto answer = ask(served, signing_on("ada", password));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer[bhttp::field::content_type], "application/json");
  const auto body = json::parse(answer.body());
  ASSERT_TRUE(body && body->is_object()) << answer.body();
  const auto& said = body->as_object();
  ASSERT_EQ(said.size(), 6u) << answer.body();
  const auto token = std::string(said.at("token").as_string());
  EXPECT_EQ(token.size(), 47u);
  EXPECT_EQ(token.substr(0, 4), "dss_");
  EXPECT_EQ(said.at("token_type").as_string(), "Bearer");
  EXPECT_EQ(said.at("expires_unix_ms").to_number<uint64_t>(), now_ms + 12 * hour_ms);
  EXPECT_EQ(said.at("subject").as_string(), "user-1");
  EXPECT_EQ(said.at("name").as_string(), "Ada");
  ASSERT_EQ(said.at("scopes").as_array().size(), 2u);
  EXPECT_EQ(said.at("scopes").as_array()[0].as_string(), "lir:admin");
  EXPECT_EQ(said.at("scopes").as_array()[1].as_string(), "lir:read");
}

TEST(AdminSignOnRoute, AUserWithNoNameIsAnsweredWithANullName) {
  Served served;
  const auto answer = ask(served, signing_on("bob", password));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  const auto body = json::parse(answer.body());
  ASSERT_TRUE(body && body->is_object() && body->as_object().contains("name")) << answer.body();
  EXPECT_TRUE(body->as_object().at("name").is_null());
  EXPECT_EQ(body->as_object().at("subject").as_string(), "user-2");
}

TEST(AdminSignOnRoute, TheTokenOfASignOnPassesAClosedRoute) {
  Served served;
  const auto token = signed_on(served);
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer(token)));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer.body(), R"({"subject":"user-1"})");
}

TEST(AdminSignOnRoute, TheRouteItselfAsksForNoCredential) {
  Served served;
  // A bearer nobody knows comes with the sign-on, as a page that held a dead session sends it.
  const auto answer = ask(served, signing_on("ada", password, bearer("dss_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

TEST(AdminSignOnRoute, AWrongPasswordIs401WithTheBearerChallenge) {
  Served served;
  const auto answer = ask(served, signing_on("ada", "not the password"));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(answer), "unauthorized");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer realm=\"lir\"");
  EXPECT_EQ(served.sign_on->session_count(), 0u);
  EXPECT_EQ(served.hasher.spent(), 1u);
}

TEST(AdminSignOnRoute, AWrongPasswordAndAnUnknownUserAreAnsweredByteForByte) {
  Served served;
  const auto wrong = ask(served, signing_on("ada", "not the password"));
  // The address's back-off, which the first failure began, is over.
  served.time.advance(1s);
  const auto unknown = ask(served, signing_on("nobody", password));
  ASSERT_EQ(wrong.result(), http::Status::unauthorized);
  ASSERT_EQ(served.hasher.spent(), 2u);
  EXPECT_EQ(unknown.result(), wrong.result());
  EXPECT_EQ(unknown.reason(), wrong.reason());
  EXPECT_EQ(fields_of(unknown), fields_of(wrong));
  EXPECT_EQ(unknown.body(), wrong.body());
}

TEST(AdminSignOnRoute, ASignOnWhileABackOffRunsIs429WithRetryAfter) {
  Served served;
  ASSERT_EQ(ask(served, signing_on("ada", "not the password")).result(), http::Status::unauthorized);
  const auto answer = ask(served, signing_on("ada", password));
  EXPECT_EQ(answer.result(), http::Status::too_many_requests);
  EXPECT_EQ(code_of(answer), "rate_limited");
  EXPECT_EQ(answer[bhttp::field::retry_after], "1");
  EXPECT_EQ(served.hasher.checks(), 1u);
}

TEST(AdminSignOnRoute, RetryAfterIsTheSecondsTheBackOffHasLeft) {
  Served served;
  ASSERT_EQ(ask(served, signing_on("ada", "not the password")).result(), http::Status::unauthorized);
  served.time.advance(1s);
  ASSERT_EQ(ask(served, signing_on("ada", "not the password")).result(), http::Status::unauthorized);
  served.time.advance(2s);
  ASSERT_EQ(ask(served, signing_on("ada", "not the password")).result(), http::Status::unauthorized);
  served.time.advance(500ms);
  // Four seconds from the third failure, half a second gone: the seconds left, counted up.
  const auto answer = ask(served, signing_on("ada", password));
  EXPECT_EQ(answer.result(), http::Status::too_many_requests);
  EXPECT_EQ(answer[bhttp::field::retry_after], "4");
}

TEST(AdminSignOnRoute, ASignOnPastTheQueueIs503WithRetryAfter) {
  test::Gate gate;
  RouteBed setup;
  setup.sign_on.hashing = 1;
  setup.sign_on.waiting = 0;
  setup.sign_on.busy_retry = 7s;
  setup.entering = [&gate] { gate.enter_and_wait(); };
  Served served(setup);
  test::GateOpener opener(gate);

  Client held(served.port());
  held.send(signing_on("ada", password));
  ASSERT_TRUE(gate.wait_for_entries(1, 10s)) << "the first sign-on was never hashed";
  const auto answer = ask(served, signing_on("bob", password));
  EXPECT_EQ(answer.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(answer), "busy");
  EXPECT_EQ(answer[bhttp::field::retry_after], "7");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  gate.open();
  EXPECT_EQ(held.answer().result(), http::Status::ok);
}

TEST(AdminSignOnRoute, AnEmptyUsernameIs400AndNothingIsHashed) {
  Served served;
  const auto answer = ask(served, signing_on("", password));
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(served.hasher.checks(), 0u);
  EXPECT_EQ(signed_on(served).size(), 47u);
}

TEST(AdminSignOnRoute, APasswordPastItsBoundIs400AndNothingIsHashed) {
  RouteBed setup;
  setup.sign_on.password_bytes = password.size();
  Served served(setup);
  const auto answer = ask(served, signing_on("ada", password + "x"));
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(served.hasher.checks(), 0u);
  EXPECT_EQ(signed_on(served).size(), 47u);
}

TEST(AdminSignOnRoute, TheRoutesPathIsTheOptionGiven) {
  RouteBed setup;
  setup.sign_on.path = "/api/v1/session";
  Served served(setup);
  const auto there = ask(served, request("POST", "/api/v1/session", json_type, pair_of("ada", password)));
  EXPECT_EQ(there.result(), http::Status::ok) << there.body();
  EXPECT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::not_found);
}

// --- Every answer is no-store ----------------------------------------------------

TEST(AdminSignOnRoute, EveryAnswerOfTheRouteIsNoStore) {
  RouteBed setup;
  setup.sign_on.body_bytes = 128;
  Served served(setup);
  const auto taken = ask(served, signing_on("ada", password));
  ASSERT_EQ(taken.result(), http::Status::ok) << taken.body();
  EXPECT_EQ(taken[bhttp::field::cache_control], "no-store");

  const auto shapeless = ask(served, posting("[]"));
  ASSERT_EQ(shapeless.result(), http::Status::bad_request);
  EXPECT_EQ(shapeless[bhttp::field::cache_control], "no-store");

  const auto typeless = ask(served, request("POST", "/session", "Content-Type: text/plain\r\n", pair_of("ada", password)));
  ASSERT_EQ(typeless.result(), http::Status::bad_request);
  EXPECT_EQ(typeless[bhttp::field::cache_control], "no-store");

  const auto large = ask(served, posting(pair_of("ada", std::string(200, 'x'))));
  ASSERT_EQ(large.result(), http::Status::payload_too_large);
  EXPECT_EQ(large[bhttp::field::cache_control], "no-store");

  const auto wrong = ask(served, signing_on("ada", "not the password"));
  ASSERT_EQ(wrong.result(), http::Status::unauthorized);
  EXPECT_EQ(wrong[bhttp::field::cache_control], "no-store");

  const auto limited = ask(served, signing_on("ada", password));
  ASSERT_EQ(limited.result(), http::Status::too_many_requests);
  EXPECT_EQ(limited[bhttp::field::cache_control], "no-store");

  const auto out = ask(served, request("DELETE", "/session", bearer(token_of(taken))));
  ASSERT_EQ(out.result(), http::Status::no_content);
  EXPECT_EQ(out[bhttp::field::cache_control], "no-store");

  const auto nothing = ask(served, request("DELETE", "/session"));
  ASSERT_EQ(nothing.result(), http::Status::no_content);
  EXPECT_EQ(nothing[bhttp::field::cache_control], "no-store");
}

// --- The body --------------------------------------------------------------------

// A body that is not a username and a password is 400 `invalid`, and nothing is hashed for it.
void expect_refused(const std::string& body) {
  Served served;
  const auto answer = ask(served, posting(body));
  EXPECT_EQ(answer.result(), http::Status::bad_request) << body;
  EXPECT_EQ(code_of(answer), "invalid") << body;
  EXPECT_EQ(served.hasher.checks(), 0u);
  // Nothing was counted against the address: the right pair is taken at once.
  EXPECT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::ok);
}

TEST(AdminSignOnBody, ABodyThatIsNotJsonIs400) { expect_refused("username=ada&password=" + password); }

TEST(AdminSignOnBody, ABodyCutShortIs400) { expect_refused(R"({"username": "ada", "password": "correct horse)"); }

TEST(AdminSignOnBody, AnEmptyBodyIs400) { expect_refused(""); }

TEST(AdminSignOnBody, ABodyThatIsNotAnObjectIs400) { expect_refused(R"(["ada", "correct horse battery staple"])"); }

TEST(AdminSignOnBody, AUsernameThatIsNotAStringIs400) { expect_refused(R"({"username": 7, "password": "correct horse battery staple"})"); }

TEST(AdminSignOnBody, APasswordThatIsNotAStringIs400) { expect_refused(R"({"username": "ada", "password": ["correct horse battery staple"]})"); }

TEST(AdminSignOnBody, AFieldThatIsNotUsernameOrPasswordIs400) {
  expect_refused(R"({"username": "ada", "password": "correct horse battery staple", "remember": true})");
}

TEST(AdminSignOnBody, ABodyWithNoPasswordIs400) { expect_refused(R"({"username": "ada"})"); }

TEST(AdminSignOnBody, ABodyWithNoUsernameIs400) { expect_refused(R"({"password": "correct horse battery staple"})"); }

TEST(AdminSignOnBody, ARefusalSaysNothingOfWhatTheBodyHeld) {
  Served served;
  // A password in the wrong place: as a field's name, and as the whole of a body that is not JSON.
  const auto named = ask(served, posting(R"({"username": "ada", "correct horse battery staple": "ada"})"));
  const auto bare = ask(served, posting(password));
  ASSERT_EQ(named.result(), http::Status::bad_request);
  ASSERT_EQ(bare.result(), http::Status::bad_request);
  EXPECT_EQ(whole(named).find("horse"), npos) << whole(named);
  EXPECT_EQ(whole(bare).find("horse"), npos) << whole(bare);
  EXPECT_EQ(served.log->text().find("horse"), npos) << served.log->text();
}

TEST(AdminSignOnBody, ABodyPastItsBoundIs413AndNothingIsHashed) {
  RouteBed setup;
  setup.sign_on.body_bytes = 128;
  Served served(setup);
  const auto answer = ask(served, posting(pair_of("ada", std::string(200, 'x'))));
  EXPECT_EQ(answer.result(), http::Status::payload_too_large);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(served.hasher.checks(), 0u);
}

TEST(AdminSignOnBody, ABodyOfExactlyItsBoundIsTaken) {
  RouteBed setup;
  setup.sign_on.body_bytes = pair_of("ada", password).size();
  Served served(setup);
  EXPECT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::ok);
}

TEST(AdminSignOnBody, ABodyOneByteLongerThanItsBoundIs413) {
  RouteBed setup;
  setup.sign_on.body_bytes = pair_of("ada", password).size();
  Served served(setup);
  const auto answer = ask(served, posting(pair_of("ada", password) + " "));
  EXPECT_EQ(answer.result(), http::Status::payload_too_large);
  EXPECT_EQ(served.hasher.checks(), 0u);
}

TEST(AdminSignOnBody, AChunkedBodyPastItsBoundIs413) {
  RouteBed setup;
  setup.sign_on.body_bytes = 64;
  Served served(setup);
  // No length is declared, so the bound is met as the bytes are read.
  const auto answer = ask(served, chunked(pair_of("ada", std::string(170, 'x'))));
  EXPECT_EQ(answer.result(), http::Status::payload_too_large);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(served.hasher.checks(), 0u);
}

TEST(AdminSignOnBody, AChunkedBodyWithinItsBoundIsTaken) {
  Served served;
  const auto answer = ask(served, chunked(pair_of("ada", password)));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

// --- The body's type -------------------------------------------------------------

TEST(AdminSignOnBody, EveryBodyTypeButJsonIsRefusedAndNothingIsHashed) {
  Served served;
  // The first three are the types a page of another origin may post without a preflight.
  const std::vector<std::string> types = {
      "Content-Type: application/x-www-form-urlencoded\r\n",
      "Content-Type: text/plain\r\n",
      "Content-Type: multipart/form-data; boundary=x\r\n",
      "Content-Type: text/plain; charset=application/json\r\n",
      "Content-Type: application/jsonx\r\n",
      "Content-Type: text/json\r\n",
      "Content-Type: application/octet-stream\r\n",
      "",
  };
  for (const auto& type : types) {
    const auto answer = ask(served, request("POST", "/session", type, pair_of("ada", password)));
    EXPECT_EQ(answer.result(), http::Status::bad_request) << type;
    EXPECT_EQ(code_of(answer), "invalid") << type;
  }
  EXPECT_EQ(served.hasher.checks(), 0u);
  EXPECT_EQ(served.sign_on->session_count(), 0u);
}

TEST(AdminSignOnBody, AFormPostedAsAFormIsRefused) {
  Served served;
  const auto answer =
      ask(served, request("POST", "/session", "Content-Type: application/x-www-form-urlencoded\r\n", "username=ada&password=correct+horse+battery+staple"));
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(served.hasher.checks(), 0u);
}

TEST(AdminSignOnBody, JsonWithACharsetIsTaken) {
  Served served;
  const auto answer = ask(served, request("POST", "/session", "Content-Type: application/json; charset=utf-8\r\n", pair_of("ada", password)));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

TEST(AdminSignOnBody, TheBodysTypeIsReadWithoutRegardToCase) {
  Served served;
  const auto answer = ask(served, request("POST", "/session", "Content-Type: Application/JSON\r\n", pair_of("ada", password)));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

// --- What an answer and the log hold ----------------------------------------------

TEST(AdminSignOnRoute, NoAnswerHoldsThePassword) {
  Served served;
  const std::string mistyped = "correct horse battery stapel";
  const auto taken = ask(served, signing_on("ada", password));
  const auto wrong = ask(served, signing_on("ada", mistyped));
  const auto limited = ask(served, signing_on("ada", password));
  ASSERT_EQ(taken.result(), http::Status::ok);
  ASSERT_EQ(wrong.result(), http::Status::unauthorized);
  ASSERT_EQ(limited.result(), http::Status::too_many_requests);
  for (const auto* answer : {&taken, &wrong, &limited}) {
    EXPECT_EQ(whole(*answer).find(password), npos) << whole(*answer);
    EXPECT_EQ(whole(*answer).find("battery"), npos) << whole(*answer);
  }
}

TEST(AdminSignOnRoute, NoAnswerHoldsAUsernameThatIsNotConfigured) {
  Served served;
  const std::string typed = "hunter2-in-the-wrong-box";
  const auto unknown = ask(served, signing_on(typed, password));
  const auto limited = ask(served, signing_on(typed, password));
  ASSERT_EQ(unknown.result(), http::Status::unauthorized);
  ASSERT_EQ(limited.result(), http::Status::too_many_requests);
  EXPECT_EQ(whole(unknown).find("hunter2"), npos) << whole(unknown);
  EXPECT_EQ(whole(limited).find("hunter2"), npos) << whole(limited);
}

TEST(AdminSignOnRoute, NoLogLineHoldsThePasswordOrAUsernameThatIsNotConfigured) {
  Served served;
  ASSERT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::ok);
  ask(served, signing_on("hunter2-in-the-wrong-box", password));
  ask(served, signing_on("hunter2-in-the-wrong-box", password));
  ask(served, posting(R"({"username": "ada", "password": "correct horse battery staple", "remember": true})"));
  ASSERT_EQ(served.log->count(status::LogLevel::info, "signed on: user-1 from 127.0.0.1"), 1u) << served.log->text();
  ASSERT_EQ(served.log->count(status::LogLevel::warn, "a sign-on failed from 127.0.0.1"), 1u) << served.log->text();
  EXPECT_EQ(served.log->text().find("battery"), npos) << served.log->text();
  EXPECT_EQ(served.log->text().find("hunter2"), npos) << served.log->text();
}

// --- CORS ------------------------------------------------------------------------

TEST(AdminSignOnCors, AnAllowedOriginIsAnsweredWithItsCorsFields) {
  Served served;
  const auto answer = ask(served, signing_on("ada", password, console_origin));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::access_control_expose_headers], "ETag, WWW-Authenticate, Tir-Spread");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  // The token goes in a header the page sets, never a cookie: no credentials are allowed for.
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_credentials), 0u);
  EXPECT_EQ(answer.count(bhttp::field::set_cookie), 0u);
}

TEST(AdminSignOnCors, ARefusalToAnAllowedOriginCarriesItsCorsFieldsToo) {
  Served served;
  const auto answer = ask(served, signing_on("ada", "not the password", console_origin));
  ASSERT_EQ(answer.result(), http::Status::unauthorized);
  ASSERT_EQ(answer[bhttp::field::www_authenticate], "Bearer realm=\"lir\"");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::access_control_expose_headers], "ETag, WWW-Authenticate, Tir-Spread");
}

TEST(AdminSignOnCors, AnotherOriginIsGivenNoCorsField) {
  Served served;
  const auto answer = ask(served, signing_on("ada", password, "Origin: https://elsewhere.example\r\n"));
  // The answer is made, and a browser keeps it from the page: no field lets that origin read it.
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_expose_headers), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_credentials), 0u);
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
}

TEST(AdminSignOnCors, WithNoOriginConfiguredNoOriginIsAnswered) {
  RouteBed setup;
  setup.cors_origins.clear();
  Served served(setup);
  const auto answer = ask(served, signing_on("ada", password, console_origin));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_expose_headers), 0u);
}

TEST(AdminSignOnCors, ThePreflightOfTheRouteAllowsItsPostAndItsDelete) {
  Served served;
  const auto answer =
      ask(served, request("OPTIONS", "/session", console_origin + "Access-Control-Request-Method: POST\r\nAccess-Control-Request-Headers: content-type\r\n"));
  ASSERT_EQ(answer.result(), http::Status::no_content);
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_headers], "Authorization, Content-Type, If-Match, If-Held");
  const std::string methods(answer[bhttp::field::access_control_allow_methods]);
  EXPECT_NE(methods.find("POST"), npos) << methods;
  EXPECT_NE(methods.find("DELETE"), npos) << methods;
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_credentials), 0u);
}

TEST(AdminSignOnCors, ThePreflightFromAnotherOriginAllowsNothing) {
  Served served;
  const auto answer =
      ask(served, request("OPTIONS", "/session",
                          "Origin: https://elsewhere.example\r\nAccess-Control-Request-Method: POST\r\nAccess-Control-Request-Headers: content-type\r\n"));
  ASSERT_EQ(answer.result(), http::Status::no_content);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_methods), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_headers), 0u);
}

TEST(AdminSignOnCors, WithNoOriginConfiguredThePreflightAllowsNothing) {
  RouteBed setup;
  setup.cors_origins.clear();
  Served served(setup);
  const auto answer =
      ask(served, request("OPTIONS", "/session", console_origin + "Access-Control-Request-Method: POST\r\nAccess-Control-Request-Headers: content-type\r\n"));
  ASSERT_EQ(answer.result(), http::Status::no_content);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_origin), 0u);
  EXPECT_EQ(answer.count(bhttp::field::access_control_allow_methods), 0u);
}

// --- DELETE /session -------------------------------------------------------------

TEST(AdminSignOut, SigningOutIs204AndEndsTheSession) {
  Served served;
  const auto token = signed_on(served);
  ASSERT_EQ(ask(served, request("GET", "/api/v1/things", bearer(token))).result(), http::Status::ok);
  const auto out = ask(served, request("DELETE", "/session", bearer(token)));
  EXPECT_EQ(out.result(), http::Status::no_content);
  EXPECT_TRUE(out.body().empty());
  EXPECT_EQ(served.sign_on->session_count(), 0u);
  const auto after = ask(served, request("GET", "/api/v1/things", bearer(token)));
  EXPECT_EQ(after.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(after), "unauthorized");
}

TEST(AdminSignOut, SigningOutEndsThatSessionAlone) {
  Served served;
  const auto adas = signed_on(served, "ada");
  const auto bobs = signed_on(served, "bob");
  ASSERT_EQ(ask(served, request("DELETE", "/session", bearer(adas))).result(), http::Status::no_content);
  EXPECT_EQ(served.sign_on->session_count(), 1u);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer(bobs))).result(), http::Status::ok);
}

TEST(AdminSignOut, ATokenThatNamesNoSessionIs204AndEndsNothing) {
  Served served;
  const auto token = signed_on(served);
  const std::vector<std::string> others = {"dss_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "reader", "nobody-knows-this"};
  for (const auto& other : others) {
    const auto out = ask(served, request("DELETE", "/session", bearer(other)));
    EXPECT_EQ(out.result(), http::Status::no_content) << other;
    EXPECT_TRUE(out.body().empty()) << other;
  }
  EXPECT_EQ(served.sign_on->session_count(), 1u);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer(token))).result(), http::Status::ok);
}

TEST(AdminSignOut, NoAuthorizationIs204) {
  Served served;
  ASSERT_EQ(signed_on(served).size(), 47u);
  const auto out = ask(served, request("DELETE", "/session"));
  EXPECT_EQ(out.result(), http::Status::no_content);
  EXPECT_EQ(out.count(bhttp::field::www_authenticate), 0u);
  EXPECT_EQ(served.sign_on->session_count(), 1u);
}

TEST(AdminSignOut, ASchemeThatIsNotBearerIs204AndEndsNothing) {
  Served served;
  const auto token = signed_on(served);
  const auto out = ask(served, request("DELETE", "/session", "Authorization: Basic " + token + "\r\n"));
  EXPECT_EQ(out.result(), http::Status::no_content);
  EXPECT_EQ(served.sign_on->session_count(), 1u);
}

TEST(AdminSignOut, TheBearerSchemeIsReadWithoutRegardToCase) {
  Served served;
  const auto token = signed_on(served);
  const auto out = ask(served, request("DELETE", "/session", "Authorization: bearer " + token + "\r\n"));
  EXPECT_EQ(out.result(), http::Status::no_content);
  EXPECT_EQ(served.sign_on->session_count(), 0u);
}

TEST(AdminSignOut, AnAllowedOriginIsAnsweredWithItsCorsFields) {
  Served served;
  const auto token = signed_on(served);
  const auto out = ask(served, request("DELETE", "/session", console_origin + bearer(token)));
  ASSERT_EQ(out.result(), http::Status::no_content);
  EXPECT_EQ(out[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(out[bhttp::field::vary], "Origin");
}

// --- Step-up ---------------------------------------------------------------------

void step_up_routes(Api& api) {
  const auto who = [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"subject", call->principal().subject}}); };
  RouteOptions phished;
  phished.acr_values = {"urn:lugh:acr:phr"};
  api.add(http::Verb::get, "/api/v1/strong", "lir:read", who, phished);
  RouteOptions either;
  either.acr_values = {"urn:lugh:acr:phr", "urn:dannan:acr:password"};
  api.add(http::Verb::get, "/api/v1/either", "lir:read", who, either);
  RouteOptions recent;
  recent.max_age = 300s;
  api.add(http::Verb::get, "/api/v1/recent", "lir:read", who, recent);
}

TEST(AdminSignOnStepUp, ARouteThatListsOnlyAnotherAcrRefusesASession) {
  RouteBed setup;
  setup.routes = step_up_routes;
  Served served(setup);
  const auto token = signed_on(served);
  ASSERT_EQ(token.size(), 47u);
  const auto answer = ask(served, request("GET", "/api/v1/strong", bearer(token)));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(answer), "step_up_required");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", acr_values=\"urn:lugh:acr:phr\"");
}

TEST(AdminSignOnStepUp, ARouteThatListsThePasswordAcrTakesASession) {
  RouteBed setup;
  setup.routes = step_up_routes;
  Served served(setup);
  const auto token = signed_on(served);
  const auto answer = ask(served, request("GET", "/api/v1/either", bearer(token)));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

TEST(AdminSignOnStepUp, ARoutesMaxAgeIsMetByAFreshSignOn) {
  RouteBed setup;
  setup.routes = step_up_routes;
  Served served(setup);
  const auto token = signed_on(served);
  served.time.advance(299s);
  served.wall.advance(std::chrono::seconds(299));
  const auto answer = ask(served, request("GET", "/api/v1/recent", bearer(token)));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
}

TEST(AdminSignOnStepUp, ARoutesMaxAgeRefusesASessionSignedOnLongerAgo) {
  RouteBed setup;
  setup.routes = step_up_routes;
  Served served(setup);
  const auto token = signed_on(served);
  ASSERT_EQ(token.size(), 47u);
  served.time.advance(301s);
  served.wall.advance(std::chrono::seconds(301));
  const auto answer = ask(served, request("GET", "/api/v1/recent", bearer(token)));
  EXPECT_EQ(answer.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(answer), "step_up_required");
  EXPECT_EQ(answer[bhttp::field::www_authenticate], "Bearer error=\"insufficient_user_authentication\", max_age=\"300\"");
  // Signing on again is the step-up: the new session is fresh.
  const auto again = signed_on(served);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/recent", bearer(again))).result(), http::Status::ok);
}

// --- Beside configured tokens ----------------------------------------------------

TEST(AdminSignOnBeside, AConfiguredTokenStillPassesBesideTheSignOn) {
  Served served;
  const auto answer = ask(served, request("GET", "/api/v1/things", bearer("reader")));
  ASSERT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(answer.body(), R"({"subject":"a-token"})");
}

TEST(AdminSignOnBeside, ASessionTokenIsNotShownToTheConfiguredTokens) {
  Served served;
  ASSERT_EQ(ask(served, request("GET", "/api/v1/things", bearer("reader"))).result(), http::Status::ok);
  ASSERT_EQ(served.tokens.asked.load(), 1);
  const auto token = signed_on(served);
  EXPECT_EQ(ask(served, request("GET", "/api/v1/things", bearer(token))).result(), http::Status::ok);
  const auto dead = ask(served, request("GET", "/api/v1/things", bearer("dss_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")));
  EXPECT_EQ(dead.result(), http::Status::unauthorized);
  EXPECT_EQ(code_of(dead), "unauthorized");
  EXPECT_EQ(served.tokens.asked.load(), 1);
}

TEST(AdminSignOnBeside, ASessionOfAUserWithoutTheScopeIs403) {
  RouteBed setup;
  setup.routes = [](Api& api) {
    api.add(http::Verb::get, "/api/v1/admin", "lir:admin", [](std::shared_ptr<Call> call) { call->respond_empty(http::Status::no_content); });
  };
  Served served(setup);
  const auto bobs = signed_on(served, "bob");
  ASSERT_EQ(bobs.size(), 47u);
  const auto refused = ask(served, request("GET", "/api/v1/admin", bearer(bobs)));
  EXPECT_EQ(refused.result(), http::Status::forbidden);
  const auto adas = signed_on(served, "ada");
  EXPECT_EQ(ask(served, request("GET", "/api/v1/admin", bearer(adas))).result(), http::Status::no_content);
}

// --- A listener without TLS ------------------------------------------------------

RouteBed behind_a_proxy() {
  RouteBed setup;
  setup.trusted_proxies = {listen::Prefix::parse("127.0.0.0/8")};
  return setup;
}

TEST(AdminSignOnPlain, ASignOnFromAnotherAddressOverAPlainListenerIsWarnedOfAndStillAnswered) {
  Served served(behind_a_proxy());
  const auto answer = ask(served, signing_on("ada", password, from_afar));
  EXPECT_EQ(answer.result(), http::Status::ok) << answer.body();
  EXPECT_EQ(served.log->count(status::LogLevel::warn, "a sign-on from 203.0.113.5 came over a listener without TLS"), 1u) << served.log->text();
}

TEST(AdminSignOnPlain, ASignOnFromLoopbackOverAPlainListenerIsNotWarnedOf) {
  Served served;
  ASSERT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::ok);
  EXPECT_EQ(served.log->count(status::LogLevel::warn, "without TLS"), 0u) << served.log->text();
}

TEST(AdminSignOnPlain, ASignOnAProxyTookOverHttpsIsNotWarnedOf) {
  Served served(behind_a_proxy());
  ASSERT_EQ(ask(served, signing_on("ada", password, from_afar + "X-Forwarded-Proto: https\r\n")).result(), http::Status::ok);
  ASSERT_EQ(served.log->count(status::LogLevel::info, "signed on: user-1 from 203.0.113.5"), 1u) << served.log->text();
  EXPECT_EQ(served.log->count(status::LogLevel::warn, "without TLS"), 0u) << served.log->text();
}

TEST(AdminSignOnPlain, WithRefusePlainASignOnOverAPlainListenerIs400AndNothingIsHashed) {
  auto setup = behind_a_proxy();
  setup.sign_on.refuse_plain = true;
  Served served(setup);
  const auto answer = ask(served, signing_on("ada", password, from_afar));
  EXPECT_EQ(answer.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(answer), "invalid");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
  EXPECT_EQ(served.hasher.checks(), 0u);
  EXPECT_EQ(served.log->count(status::LogLevel::warn, "a sign-on from 203.0.113.5 over a listener without TLS was refused"), 1u) << served.log->text();
  // Loopback is still taken.
  EXPECT_EQ(ask(served, signing_on("ada", password)).result(), http::Status::ok);
}

TEST(AdminSignOnPlain, ABackOffCountsOnTheAddressATrustedProxyNames) {
  Served served(behind_a_proxy());
  ASSERT_EQ(ask(served, signing_on("nobody", password, from_afar)).result(), http::Status::unauthorized);
  EXPECT_EQ(ask(served, signing_on("ada", password, from_afar)).result(), http::Status::too_many_requests);
  EXPECT_EQ(ask(served, signing_on("ada", password, "X-Forwarded-For: 203.0.113.6\r\n")).result(), http::Status::ok);
}

}  // namespace
}  // namespace dannan::admin
