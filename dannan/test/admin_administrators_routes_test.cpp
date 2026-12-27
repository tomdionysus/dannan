//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The administrators of the cluster over HTTP (TODO/2026-12-26-cluster-design.md, 3.8): each route at `<service>:admin`, no
// answer or log holding a password, its stored form or a token's hash, a change guarded by the version it was read at,
// and what came of it told.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "dannan/admin/administrators_routes.h"
#include "dannan/admin/break_glass.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/encoding/base.h"
#include "dannan/listen/listener.h"
#include "dannan/test/fixtures/hand_schedule.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/user_store_fake.h"

namespace dannan::test {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using admin::Administrator;
using admin::AdministratorKind;
using admin::UserWrite;
using admin::Verdict;
using contract::Fault;
using status::LogLevel;
using namespace std::chrono_literals;
using Answer = bhttp::response<bhttp::string_body>;

constexpr uint64_t now_ms = 1793700000000ull;
constexpr const char* all_of_them = "/api/v1/administrators";
const std::string first_id = "000102030405060708090a0b0c0d0e0f";
const std::string other_id = "ffffffffffffffffffffffffffffffff";
const std::string password = "correct horse battery";

struct Counting final : crypto::Entropy {
  uint8_t next = 0;
  void fill(std::span<uint8_t> out) override {
    for (auto& b : out) b = next++;
  }
};

struct Users final : admin::ConfiguredUsers {
  std::vector<admin::User> list;
  std::vector<admin::User> users() override { return list; }
};

struct Tokens final : admin::TokenStore {
  std::vector<admin::Token> list;
  std::vector<admin::Token> tokens() override { return list; }
};

// Argon2id as the routes see it: what it was given, kept, and a form that holds nothing of it.
struct Hasher final : crypto::PasswordHash {
  const crypto::openssl::Argon2id& real;
  mutable int hashed = 0;
  mutable crypto::PasswordCost cost;
  bool fails = false;
  explicit Hasher(const crypto::openssl::Argon2id& argon2id) : real(argon2id) {}
  std::string hash(const crypto::Secret& secret, const crypto::PasswordCost& wanted) const override {
    ++hashed;
    cost = wanted;
    if (fails) throw std::runtime_error("no memory for the hash");
    return real.hash(secret, wanted);
  }
  crypto::AlgorithmId id() const noexcept override { return real.id(); }
  crypto::PasswordCheck verify(const crypto::Secret& secret, std::string_view stored) const noexcept override { return real.verify(secret, stored); }
  crypto::Secret derive(const crypto::Secret& secret, std::span<const uint8_t> salt, const crypto::PasswordCost& wanted, size_t length) const override {
    return real.derive(secret, salt, wanted, length);
  }
};

struct FakeVerifier final : admin::Verifier {
  std::map<std::string, Verdict> known;
  void verify(std::string credential, asio::any_io_executor executor, std::function<void(Verdict)> done) override {
    Verdict verdict;
    if (const auto found = known.find(credential); found != known.end()) verdict = found->second;
    asio::post(executor, [done = std::move(done), verdict = std::move(verdict)] { done(verdict); });
  }
};

Verdict resolved(std::vector<std::string> scopes) {
  Verdict out;
  out.kind = Verdict::Kind::resolved;
  out.principal.subject = "person-1";
  out.principal.scopes = std::move(scopes);
  return out;
}

listen::ListenerConfig plain() {
  listen::ListenerConfig config;
  config.name = "admin";
  config.host = "127.0.0.1";
  return config;
}

json::object object_of(const Answer& answer) {
  auto parsed = json::parse(answer.body());
  if (!parsed || !parsed->is_object()) {
    ADD_FAILURE() << "not a JSON object: " << answer.body();
    return {};
  }
  return parsed->as_object();
}

std::string text_of(const json::object& from, std::string_view field) {
  const auto* value = from.if_contains(field);
  return value && value->is_string() ? std::string(std::string_view(value->as_string())) : std::string();
}

std::string code_of(const Answer& answer) {
  const auto body = object_of(answer);
  const auto* error = body.if_contains("error");
  return error && error->is_object() ? text_of(error->as_object(), "code") : std::string();
}

std::string etag_of(const Answer& answer) { return std::string(std::string_view(answer[bhttp::field::etag])); }

std::string added_user(const std::string& username, const std::string& secret = password) {
  return R"({"kind":"user","username":")" + username + R"(","password":")" + secret + R"(","subject":"s-)" + username + R"(","scopes":["lir:read"]})";
}

// One io thread: the store's fake is not thread-safe. The test reaches what that thread owns through on_io().
struct AdminAdministratorsRoutes : ::testing::Test {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work{io.get_executor()};
  std::thread thread;
  SteppedTime time;
  SteppedWall wall{now_ms};
  FakeVerifier verifier;
  HeldUserStore store;
  Users own_users;
  Tokens own_tokens;
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  Counting entropy;
  const crypto::openssl::Argon2id argon2id{entropy};
  Hasher hasher{argon2id};
  HandSchedule later;
  std::shared_ptr<RecordingSink> log = std::make_shared<RecordingSink>();
  std::vector<membership::NodeRecord> roster;
  admin::AdministratorsRoutesOptions options;
  std::unique_ptr<admin::ClusterAdministrators> node;
  std::unique_ptr<admin::Api> api;
  std::unique_ptr<admin::AdministratorsRoutes> routes;
  std::optional<listen::StreamListener> listener;
  std::unique_ptr<http::Server> server;

  AdminAdministratorsRoutes() {
    verifier.known["admin"] = resolved({"lir:admin"});
    verifier.known["writer"] = resolved({"lir:read", "lir:write"});
    options.cost = {64, 1, 1};
  }

  void serve(bool started = true) {
    node = std::make_unique<admin::ClusterAdministrators>(admin::ClusterAdministratorsOptions{}, store, own_users, own_tokens, sha3, entropy, wall,
                                                          later.schedule(), io.get_executor(), status::ScopedLogger(log, "admin.administrators"));
    admin::ApiOptions api_options;
    api_options.service = "lir";
    api = std::make_unique<admin::Api>(api_options, verifier, time, wall, io.get_executor(), status::ScopedLogger(log, "admin"));
    routes = std::make_unique<admin::AdministratorsRoutes>(
        options, *api, *node, [this] { return roster; }, hasher, sha3, entropy, io.get_executor(), status::ScopedLogger(log, "admin.administrators.routes"));
    http::Router router;
    api->install(router);
    http::ServerOptions server_options;
    server_options.time = &time;
    server_options.error_body = api->error_body();
    // So that a test can ask from another address than the loopback.
    server_options.trusted_proxies = {listen::Prefix::parse("127.0.0.1/32")};
    server = std::make_unique<http::Server>(io.get_executor(), std::move(server_options), std::move(router), nullptr, status::ScopedLogger(log, "http"));
    listener.emplace(io, plain(), &time);
    server->serve(*listener);
    thread = std::thread([this] { io.run(); });
    if (started) {
      on_io([this] { node->start([] {}); });
      settle();
    }
  }

  void TearDown() override {
    if (!server) return;
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    EXPECT_EQ(stopped.get_future().wait_for(10s), std::future_status::ready);
    listener->stop();
    on_io([this] { node->stop(); });
    work.reset();
    io.stop();
    thread.join();
  }

  void on_io(std::function<void()> what) {
    std::promise<void> ran;
    asio::post(io, [&] {
      what();
      ran.set_value();
    });
    ran.get_future().get();
  }
  // Every post made by what ran before, and by those posts, has run: the store tells, the node reads, and answers.
  void settle() {
    for (int i = 0; i < 8; ++i) on_io([] {});
  }

  void arrives(const std::string& id, const std::string& value) {
    on_io([&] { store.arrive({UserWrite::put("administrator/" + id, value)}); });
    settle();
  }
  void arrives(const std::string& id, const Administrator& who) { arrives(id, admin::records::value_of(who)); }

  static Administrator user(const std::string& username) {
    Administrator who;
    who.username = username;
    who.stored = "the-stored-form";
    who.subject = "s-" + username;
    who.name = "Name of " + username;
    who.scopes = {"lir:read"};
    return who;
  }
  static Administrator token() {
    Administrator who;
    who.kind = AdministratorKind::token;
    who.digest = crypto::Bytes(32, 0xab);
    who.subject = "robot";
    who.scopes = {"lir:read"};
    return who;
  }

  Answer ask(const std::string& method, const std::string& target, const std::string& body = {}, const std::string& held = {},
             const std::string& credential = "admin", const std::string& from = {}) {
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener->port()});
    std::string head = method + " " + target + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n";
    if (!credential.empty()) head += "Authorization: Bearer " + credential + "\r\n";
    if (!from.empty()) head += "X-Forwarded-For: " + from + "\r\n";
    if (!held.empty()) head += "If-Held: " + held + "\r\n";
    if (!body.empty()) head += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    asio::write(socket, asio::buffer(head + "\r\n" + body));
    boost::beast::flat_buffer buffer;
    bhttp::response_parser<bhttp::string_body> parser;
    bhttp::read(socket, buffer, parser);
    return parser.release();
  }
  static std::string at(const std::string& id) { return std::string(all_of_them) + "/" + id; }

  int hashed() {
    int out = 0;
    on_io([&] { out = hasher.hashed; });
    return out;
  }
  int changes() {
    int out = 0;
    on_io([&] { out = store.changes; });
    return out;
  }
  std::vector<admin::User> users() {
    std::vector<admin::User> out;
    on_io([&] { out = node->users(); });
    return out;
  }
};

TEST_F(AdminAdministratorsRoutes, EveryRouteNeedsTheAdminScope) {
  serve();
  arrives(first_id, user("alice"));
  const std::vector<std::pair<std::string, std::string>> every{
      {"GET", all_of_them}, {"POST", all_of_them}, {"GET", at(first_id)}, {"PATCH", at(first_id)}, {"DELETE", at(first_id)}};
  for (const auto& [method, target] : every) {
    const auto body = method == "POST" || method == "PATCH" ? added_user("mallory") : std::string();
    EXPECT_EQ(ask(method, target, body, {}, "writer").result(), bhttp::status::forbidden) << method << " " << target;
    EXPECT_EQ(ask(method, target, body, {}, "").result(), bhttp::status::unauthorized) << method << " " << target;
  }
  EXPECT_EQ(changes(), 0);
}

TEST_F(AdminAdministratorsRoutes, TheListSaysWhoMaySignInAndNeverWhatProvesIt) {
  own_users.list = {{"root", "root", std::nullopt, "this node's form", {"lir:admin"}}};
  serve();
  arrives(first_id, user("alice"));
  arrives(other_id, token());
  const auto answer = ask("GET", all_of_them);
  ASSERT_EQ(answer.result(), bhttp::status::ok) << answer.body();
  const auto body = object_of(answer);
  ASSERT_EQ(body.at("items").as_array().size(), 2u);
  const auto& alice = body.at("items").as_array()[0].as_object();
  EXPECT_EQ(text_of(alice, "id"), first_id);
  EXPECT_EQ(text_of(alice, "kind"), "user");
  EXPECT_EQ(text_of(alice, "username"), "alice");
  EXPECT_EQ(text_of(alice, "subject"), "s-alice");
  EXPECT_EQ(text_of(alice, "name"), "Name of alice");
  EXPECT_FALSE(text_of(alice, "etag").empty());
  const auto& robot = body.at("items").as_array()[1].as_object();
  EXPECT_EQ(text_of(robot, "kind"), "token");
  EXPECT_TRUE(robot.at("username").is_null());
  EXPECT_TRUE(robot.at("name").is_null());
  EXPECT_TRUE(body.at("next").is_null());
  EXPECT_TRUE(body.at("read").as_bool());
  EXPECT_FALSE(body.at("behind").as_bool());
  ASSERT_EQ(body.at("settings").as_array().size(), 1u);
  EXPECT_EQ(text_of(body.at("settings").as_array()[0].as_object(), "who"), "root");
  EXPECT_EQ(text_of(body.at("settings").as_array()[0].as_object(), "standing"), "granted");
  for (const auto* secret : {"the-stored-form", "this node's form", "abababab", "q6urq6ur"})
    EXPECT_EQ(answer.body().find(secret), std::string::npos) << secret << " in " << answer.body();
}

TEST_F(AdminAdministratorsRoutes, TheListSaysWhatItCannotReadAndHowFarItKnows) {
  serve();
  arrives(first_id, std::string("not a record"));
  on_io([this] { store.set_behind(true); });
  settle();
  const auto body = object_of(ask("GET", all_of_them));
  EXPECT_TRUE(body.at("items").as_array().empty());
  ASSERT_EQ(body.at("unreadable").as_array().size(), 1u);
  EXPECT_EQ(std::string_view(body.at("unreadable").as_array()[0].as_string()), first_id);
  EXPECT_TRUE(body.at("behind").as_bool());
  const auto one = ask("GET", at(first_id));
  EXPECT_EQ(one.result(), bhttp::status::conflict);
  EXPECT_EQ(code_of(one), "lir.unreadable");
  const auto edited = ask("PATCH", at(first_id), R"({"subject":"x"})");
  EXPECT_EQ(edited.result(), bhttp::status::conflict);
  EXPECT_EQ(code_of(edited), "lir.unreadable");
}

TEST_F(AdminAdministratorsRoutes, BeforeTheStoreIsReadOneIsUnavailableAndNotUnknown) {
  serve(false);
  EXPECT_FALSE(object_of(ask("GET", all_of_them)).at("read").as_bool());
  EXPECT_EQ(ask("GET", at(first_id)).result(), bhttp::status::service_unavailable);
}

TEST_F(AdminAdministratorsRoutes, TheListSaysOnWhichNodesASettingSignsSomebodyIn) {
  admin::InForce there;
  there.settings.push_back({AdministratorKind::user, "oncall", admin::JudgedSetting::Standing::granted});
  membership::NodeRecord node_there;
  node_there.id.bytes[15] = 7;
  node_there.adverts[admin::break_glass_advert("lir")] = admin::break_glass_told(there).value();
  roster = {node_there};
  serve();
  const auto body = object_of(ask("GET", all_of_them));
  ASSERT_EQ(body.at("break_glass").as_array().size(), 1u);
  const auto& told = body.at("break_glass").as_array()[0].as_object();
  EXPECT_EQ(text_of(told, "node"), identity::to_string(node_there.id));
  ASSERT_EQ(told.at("users").as_array().size(), 1u);
  EXPECT_EQ(std::string_view(told.at("users").as_array()[0].as_string()), "oncall");
}

TEST_F(AdminAdministratorsRoutes, OneIsReadWithTheTagAChangeOfItTakes) {
  serve();
  arrives(first_id, user("alice"));
  const auto answer = ask("GET", at(first_id));
  ASSERT_EQ(answer.result(), bhttp::status::ok);
  EXPECT_EQ(etag_of(answer), text_of(object_of(answer), "etag"));
  EXPECT_FALSE(etag_of(answer).empty());
  EXPECT_EQ(ask("GET", at(other_id)).result(), bhttp::status::not_found);
}

TEST_F(AdminAdministratorsRoutes, AUserIsAddedWithAPasswordThatSignsInAndIsKeptNowhere) {
  serve();
  const auto answer = ask("POST", all_of_them, added_user("alice"));
  ASSERT_EQ(answer.result(), bhttp::status::created) << answer.body();
  const auto body = object_of(answer);
  EXPECT_EQ(text_of(body, "username"), "alice");
  EXPECT_TRUE(body.at("in_force_here").as_bool());
  EXPECT_FALSE(body.contains("spread")) << "it is said when it is short, and here it is not";
  EXPECT_FALSE(body.contains("token"));
  EXPECT_EQ(etag_of(answer), text_of(body, "etag"));
  const auto held = users();
  ASSERT_EQ(held.size(), 1u);
  const auto& stored = held[0].stored;
  const std::span<const uint8_t> given(reinterpret_cast<const uint8_t*>(password.data()), password.size());
  EXPECT_TRUE(static_cast<bool>(argon2id.verify(crypto::Secret(given), stored))) << stored;
  EXPECT_EQ(hasher.cost, options.cost);
  EXPECT_EQ(answer.body().find(password), std::string::npos);
  EXPECT_EQ(answer.body().find(stored), std::string::npos);
  EXPECT_EQ(log->text().find(password), std::string::npos);
  EXPECT_EQ(ask("GET", at(text_of(body, "id"))).result(), bhttp::status::ok);
}

TEST_F(AdminAdministratorsRoutes, ATokenIsShownOnceAndOnlyItsHashIsKept) {
  serve();
  const auto answer = ask("POST", all_of_them, R"({"kind":"token","subject":"robot","scopes":["lir:read"]})");
  ASSERT_EQ(answer.result(), bhttp::status::created) << answer.body();
  const auto token = text_of(object_of(answer), "token");
  EXPECT_EQ(token.size(), 43u) << "32 bytes in base64url";
  std::vector<admin::Token> held;
  on_io([&] { held = node->tokens(); });
  ASSERT_EQ(held.size(), 1u);
  EXPECT_EQ(held[0].digest, sha3.digest({reinterpret_cast<const uint8_t*>(token.data()), token.size()}));
  EXPECT_EQ(ask("GET", all_of_them).body().find(token), std::string::npos);
  EXPECT_EQ(log->text().find(token), std::string::npos);
}

TEST_F(AdminAdministratorsRoutes, ABodyThatMakesNoAdministratorIsRefusedAndRepeatsNoPassword) {
  serve();
  const std::vector<std::string> wrong{
      R"({"kind":"robot","password":"hunter2-x","subject":"s","scopes":["lir:read"]})",
      R"({"kind":"user","username":"a","subject":"s","scopes":["lir:read"]})",
      R"({"kind":"user","password":"hunter2-x","subject":"s","scopes":["lir:read"]})",
      R"({"kind":"token","password":"hunter2-x","subject":"s","scopes":["lir:read"]})",
      R"({"kind":"token","username":"a","subject":"s","scopes":["lir:read"]})",
      R"({"kind":"user","username":"a","password":"hunter2-x","subject":"s","scopes":[1]})",
      R"({"kind":"user","username":"a","password":"hunter2-x","subject":"s","scopes":["lir:read"],"name":4})",
      R"({"kind":"user","username":"a","password":"","subject":"s","scopes":["lir:read"]})",
      added_user("a", "hunter2-x" + std::string(1024, 'x')),
  };
  for (const auto& body : wrong) {
    const auto answer = ask("POST", all_of_them, body);
    EXPECT_EQ(answer.result(), bhttp::status::bad_request) << body;
    EXPECT_EQ(code_of(answer), "invalid") << body;
    EXPECT_EQ(answer.body().find("hunter2"), std::string::npos) << answer.body();
  }
  EXPECT_EQ(hashed(), 0);
  EXPECT_EQ(changes(), 0);
  EXPECT_EQ(log->text().find("hunter2"), std::string::npos);
}

TEST_F(AdminAdministratorsRoutes, AUsernameTakenIsADuplicate) {
  serve();
  arrives(first_id, user("alice"));
  const auto answer = ask("POST", all_of_them, added_user("alice"));
  EXPECT_EQ(answer.result(), bhttp::status::conflict);
  EXPECT_EQ(code_of(answer), "duplicate");
}

TEST_F(AdminAdministratorsRoutes, APasswordThatCannotBeHashedChangesNothing) {
  hasher.fails = true;
  serve();
  EXPECT_EQ(ask("POST", all_of_them, added_user("alice")).result(), bhttp::status::internal_server_error);
  EXPECT_EQ(changes(), 0);
}

TEST_F(AdminAdministratorsRoutes, AnEditChangesWhatItNamesAndLeavesTheRest) {
  serve();
  arrives(first_id, user("alice"));
  const auto tag = etag_of(ask("GET", at(first_id)));
  const auto answer = ask("PATCH", at(first_id), R"({"scopes":["lir:admin"],"name":null})", tag);
  ASSERT_EQ(answer.result(), bhttp::status::ok) << answer.body();
  const auto body = object_of(answer);
  EXPECT_TRUE(body.at("name").is_null());
  EXPECT_EQ(text_of(body, "subject"), "s-alice");
  EXPECT_NE(etag_of(answer), tag);
  const auto held = users();
  ASSERT_EQ(held.size(), 1u);
  EXPECT_EQ(held[0].scopes, std::vector<std::string>{"lir:admin"});
  EXPECT_EQ(held[0].stored, "the-stored-form");
  EXPECT_EQ(hashed(), 0);
}

TEST_F(AdminAdministratorsRoutes, AnEditedPasswordSignsInAndTheOldOneDoesNot) {
  serve();
  const auto id = text_of(object_of(ask("POST", all_of_them, added_user("alice"))), "id");
  ASSERT_EQ(ask("PATCH", at(id), R"({"password":"another one"})").result(), bhttp::status::ok);
  const auto held = users();
  ASSERT_EQ(held.size(), 1u);
  const auto matches = [&](const std::string& text) {
    const std::span<const uint8_t> given(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return static_cast<bool>(argon2id.verify(crypto::Secret(given), held[0].stored));
  };
  EXPECT_TRUE(matches("another one"));
  EXPECT_FALSE(matches(password));
}

TEST_F(AdminAdministratorsRoutes, AChangeAtAVersionSinceReplacedIsNotMade) {
  serve();
  arrives(first_id, user("alice"));
  const auto old = etag_of(ask("GET", at(first_id)));
  auto newer = user("alice");
  newer.subject = "newer";
  arrives(first_id, newer);
  const auto edited = ask("PATCH", at(first_id), R"({"subject":"x"})", old);
  EXPECT_EQ(edited.result(), bhttp::status::precondition_failed);
  EXPECT_EQ(code_of(edited), "lir.not_held");
  EXPECT_EQ(ask("DELETE", at(first_id), {}, old).result(), bhttp::status::precondition_failed);
  EXPECT_EQ(changes(), 0);
  EXPECT_EQ(users().at(0).subject, "newer");
}

TEST_F(AdminAdministratorsRoutes, AnEditThatCannotBeMadeSaysWhy) {
  serve();
  arrives(first_id, token());
  EXPECT_EQ(ask("PATCH", at(first_id), "{}").result(), bhttp::status::bad_request);
  EXPECT_EQ(ask("PATCH", at(first_id), R"({"scopes":[1]})").result(), bhttp::status::bad_request);
  EXPECT_EQ(ask("PATCH", at(first_id), R"({"name":1})").result(), bhttp::status::bad_request);
  EXPECT_EQ(ask("PATCH", at(first_id), R"({"password":"p"})").result(), bhttp::status::bad_request) << "a token has no password";
  EXPECT_EQ(ask("PATCH", at(other_id), R"({"subject":"x"})").result(), bhttp::status::not_found);
  EXPECT_EQ(ask("PATCH", at(other_id), R"({"password":"p"})").result(), bhttp::status::not_found);
  EXPECT_EQ(hashed(), 0) << "nothing is hashed for an edit that cannot be made";
}

TEST_F(AdminAdministratorsRoutes, ARemovalIsForGoodAndAskingAgainIsNoError) {
  serve();
  arrives(first_id, user("alice"));
  EXPECT_EQ(ask("DELETE", at(first_id)).result(), bhttp::status::no_content);
  EXPECT_TRUE(users().empty());
  EXPECT_EQ(ask("DELETE", at(first_id)).result(), bhttp::status::no_content);
  arrives(first_id, user("alice"));
  EXPECT_TRUE(users().empty());
}

TEST_F(AdminAdministratorsRoutes, ARemovalOfOneNotKnownHereIsNotCalledRemoved) {
  serve();
  const auto answer = ask("DELETE", at(other_id));
  EXPECT_EQ(answer.result(), bhttp::status::not_found);
  EXPECT_EQ(code_of(answer), "not_found");
}

TEST_F(AdminAdministratorsRoutes, AStoreThatFailsIsToldApartFromOneThatDidNotAnswerInTime) {
  serve();
  on_io([this] { store.broken = Fault::unavailable; });
  EXPECT_EQ(code_of(ask("POST", all_of_them, added_user("alice"))), "unavailable");
  on_io([this] { store.broken = Fault::timed_out; });
  EXPECT_EQ(code_of(ask("POST", all_of_them, added_user("alice"))), "timed_out");
}

TEST_F(AdminAdministratorsRoutes, AChangeOnFewerNodesThanSoughtSaysSo) {
  serve();
  on_io([this] { store.spread = {1, 3}; });
  const auto short_of = [](const Answer& answer) {
    const auto body = object_of(answer);
    const auto* spread = body.if_contains("spread");
    return answer["Tir-Spread"] == "held=1, sought=3" && spread && boost::json::serialize(*spread) == R"({"held":1,"sought":3})";
  };
  const auto added = ask("POST", all_of_them, added_user("alice"));
  EXPECT_EQ(added.result(), bhttp::status::created);
  EXPECT_TRUE(short_of(added)) << added.body();
  const auto id = text_of(object_of(added), "id");
  const auto edited = ask("PATCH", at(id), R"({"subject":"x"})");
  EXPECT_EQ(edited.result(), bhttp::status::ok);
  EXPECT_TRUE(short_of(edited)) << edited.body();
  const auto removed = ask("DELETE", at(id));
  EXPECT_EQ(removed.result(), bhttp::status::ok);
  EXPECT_TRUE(short_of(removed)) << removed.body();
}

TEST_F(AdminAdministratorsRoutes, WhatIsNotReadBackHereIsMadeAndSaysSo) {
  serve();
  arrives(first_id, user("alice"));
  on_io([this] { store.unread = Fault::unavailable; });
  const auto edited = ask("PATCH", at(first_id), R"({"subject":"x"})");
  EXPECT_EQ(edited.result(), bhttp::status::ok);
  EXPECT_EQ(edited.body(), R"({"id":")" + first_id + R"(","in_force_here":false})") << "the administrator as it was is not shown";
  EXPECT_TRUE(etag_of(edited).empty());
  const auto added = ask("POST", all_of_them, R"({"kind":"token","subject":"robot","scopes":["lir:read"]})");
  EXPECT_EQ(added.result(), bhttp::status::created);
  const auto body = object_of(added);
  EXPECT_FALSE(body.at("in_force_here").as_bool());
  EXPECT_EQ(text_of(body, "token").size(), 43u) << "it is shown now or never";
  const auto removed = ask("DELETE", at(first_id));
  EXPECT_EQ(removed.result(), bhttp::status::ok) << "no 204: it signs in here still";
  EXPECT_EQ(removed.body(), R"({"id":")" + first_id + R"(","in_force_here":false})");
  EXPECT_EQ(changes(), 3);
}

TEST_F(AdminAdministratorsRoutes, ASecretInTheClearIsWarnedOfAndTakenUnlessRefused) {
  serve();
  arrives(first_id, user("alice"));
  EXPECT_EQ(ask("POST", all_of_them, added_user("bob")).result(), bhttp::status::created);
  EXPECT_EQ(log->count(LogLevel::warn, "in the clear"), 0u) << "the loopback crosses no network";
  const std::string afar = "203.0.113.5";
  EXPECT_EQ(ask("POST", all_of_them, added_user("carol"), {}, "admin", afar).result(), bhttp::status::created);
  EXPECT_EQ(log->count(LogLevel::warn, "password crossed the network in the clear: " + afar), 1u);
  EXPECT_EQ(ask("PATCH", at(first_id), R"({"password":"another one"})", {}, "admin", afar).result(), bhttp::status::ok);
  EXPECT_EQ(log->count(LogLevel::warn, "password crossed the network in the clear: " + afar), 2u);
  EXPECT_EQ(ask("POST", all_of_them, R"({"kind":"token","subject":"robot","scopes":["lir:read"]})", {}, "admin", afar).result(), bhttp::status::created);
  EXPECT_EQ(log->count(LogLevel::warn, "token crossed the network in the clear: " + afar), 1u);
}

TEST_F(AdminAdministratorsRoutes, AHostMayRefuseASecretInTheClear) {
  options.refuse_plain = true;
  serve();
  arrives(first_id, user("alice"));
  const std::string afar = "203.0.113.5";
  for (const auto& [method, target] : std::vector<std::pair<std::string, std::string>>{{"POST", all_of_them}, {"PATCH", at(first_id)}}) {
    const auto answer = ask(method, target, added_user("bob"), {}, "admin", afar);
    EXPECT_EQ(answer.result(), bhttp::status::bad_request) << method;
    EXPECT_EQ(code_of(answer), "invalid") << method;
  }
  EXPECT_EQ(log->count(LogLevel::warn, "from " + afar + " over a listener without TLS was refused"), 2u);
  EXPECT_EQ(hashed(), 0);
  EXPECT_EQ(changes(), 0);
  EXPECT_EQ(ask("GET", all_of_them, {}, {}, "admin", afar).result(), bhttp::status::ok);
  EXPECT_EQ(ask("POST", all_of_them, added_user("bob")).result(), bhttp::status::created) << "from the loopback it is taken";
}

TEST_F(AdminAdministratorsRoutes, AStepUpIsAskedForAChangeAndNotForAReading) {
  options.acr_values = {"urn:strong"};
  serve();
  EXPECT_EQ(ask("GET", all_of_them).result(), bhttp::status::ok);
  EXPECT_EQ(code_of(ask("POST", all_of_them, added_user("alice"))), "step_up_required");
  EXPECT_EQ(code_of(ask("DELETE", at(first_id))), "step_up_required");
  EXPECT_EQ(changes(), 0);
}

TEST_F(AdminAdministratorsRoutes, WhatCannotWorkIsRefusedAtTheStart) {
  serve();
  admin::ApiOptions api_options;
  api_options.service = "lir";
  admin::Api fresh(api_options, verifier, time, wall, io.get_executor(), status::ScopedLogger(log, "admin"));
  const auto make = [&](admin::AdministratorsRoutesOptions with, admin::AdministratorsRoutes::Roster nodes, const crypto::Hash& hash) {
    admin::AdministratorsRoutes made(std::move(with), fresh, *node, std::move(nodes), hasher, hash, entropy, io.get_executor(),
                                     status::ScopedLogger(log, "routes"));
  };
  const auto nobody = [] { return std::vector<membership::NodeRecord>(); };
  const crypto::openssl::EvpHash sha2{crypto::algorithm::sha256};
  EXPECT_THROW(make(options, nobody, sha2), std::invalid_argument);
  EXPECT_THROW(make(options, nullptr, sha3), std::invalid_argument);
  auto none = options;
  none.password_bytes = 0;
  EXPECT_THROW(make(none, nobody, sha3), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::test
