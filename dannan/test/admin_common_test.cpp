//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The routes every Tir service answers alike (0.16.0; TODO/2026-12-13-admin-kit-note.md, the fixed routes;
// Tir Admin's docs/admin-api.md, "Paths" and "What every service answers"): /health, /ready, the manifest
// and the module with no credential, whoami, cluster and node at `<service>:read`.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/admin/common.h"
#include "dannan/listen/listener.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::admin {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

constexpr uint64_t now_ms = 1793700000000ull;

struct FakeVerifier final : Verifier {
  std::map<std::string, Verdict> known;
  void verify(std::string credential, asio::any_io_executor executor, std::function<void(Verdict)> done) override {
    Verdict verdict;
    if (const auto found = known.find(credential); found != known.end()) verdict = found->second;
    asio::post(executor, [done = std::move(done), verdict = std::move(verdict)] { done(verdict); });
  }
};

Verdict resolved(std::vector<std::string> scopes, std::optional<std::string> name = "Ada") {
  Verdict out;
  out.kind = Verdict::Kind::resolved;
  out.principal.subject = "person-1";
  out.principal.name = std::move(name);
  out.principal.scopes = std::move(scopes);
  return out;
}

// The roster, readable or not.
struct Roster final : ListSource<ClusterMember> {
  const ListSpec<ClusterMember> spec = cluster_spec();
  std::vector<ClusterMember> members;
  std::atomic<bool> down{false};
  void read(const ListQuery& query, size_t most, asio::any_io_executor executor,
            std::function<void(std::optional<std::vector<ClusterMember>>, std::string)> done) override {
    if (down) return asio::post(executor, [done = std::move(done)] { done(std::nullopt, "the roster cannot be read"); });
    VectorSource<ClusterMember>(spec, [this] { return members; }).read(query, most, executor, std::move(done));
  }
};

void write_file(const std::filesystem::path& path, const std::string& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

listen::ListenerConfig plain() {
  listen::ListenerConfig config;
  config.name = "admin";
  config.host = "127.0.0.1";
  return config;
}

// A service's Api with its fixed routes and module, on a server of its own.
struct Served {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work{io.get_executor()};
  std::vector<std::thread> threads;
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  FakeVerifier verifier;
  test::TempDir dir;
  storage::PosixFileSystem disk;
  std::optional<http::StaticSite> module;
  Roster roster;
  std::mutex mutex;
  Readiness readiness;
  std::vector<Check> checks{{"store", true, std::nullopt}, {"peers", false, "2 of 3 answer"}};
  std::unique_ptr<Api> api;
  std::unique_ptr<Common> common;
  listen::StreamListener listener{io, plain(), &time};
  std::unique_ptr<http::Server> server;

  explicit Served(std::string module_prefix = "/admin/", json::object manifest = json::object{{"id", "lir"}, {"module", "/admin/plugin.js"}},
                  std::string base = "/") {
    verifier.known["reader"] = resolved({"lir:read"});
    verifier.known["nameless"] = resolved({"lir:read", "lir:admin"}, std::nullopt);
    verifier.known["stranger"] = resolved({"mimir:read"});
    roster.members = {
        {"node-2", "10.0.0.2:7400", "down", "1.0.0"}, {"node-1", "10.0.0.1:7400", "up", "1.0.0"}, {"node-3", "10.0.0.3:7400", "leaving", "1.1.0"}};
    write_file(dir.path() / "index.html", "<html>plugin</html>");
    write_file(dir.path() / "plugin.js", "export default 1;");
    write_file(dir.path() / "assets" / "chunk.3f2a.js", "export const x = 1;");
    http::StaticSiteOptions site;
    site.root = dir.path();
    site.immutable_prefix = "/assets/";
    module.emplace(std::move(site), disk);
    ApiOptions options;
    options.service = "lir";
    options.base = std::move(base);
    options.cors_origins = {"https://console.example"};
    api = std::make_unique<Api>(options, verifier, time, wall, io.get_executor(), status::ScopedLogger(std::make_shared<status::NullSink>(), "admin"));
    CommonOptions common_options;
    common_options.cluster_id = "lir";
    common_options.node_id = "node-1";
    common_options.version = "1.0.0";
    common_options.manifest = std::move(manifest);
    common_options.module_prefix = module_prefix;
    common = std::make_unique<Common>(
        common_options, *api, time,
        [this] {
          std::lock_guard lock(mutex);
          return readiness;
        },
        [this] {
          std::lock_guard lock(mutex);
          return checks;
        },
        roster, module_prefix.empty() ? nullptr : &*module);
    http::Router router;
    common->install(router);
    api->install(router);
    http::ServerOptions server_options;
    server_options.time = &time;
    server_options.error_body = api->error_body();
    server = std::make_unique<http::Server>(io.get_executor(), std::move(server_options), std::move(router), nullptr,
                                            status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
    for (int i = 0; i < 2; ++i) threads.emplace_back([this] { io.run(); });
  }
  ~Served() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener.stop();
    work.reset();
    io.stop();
    for (auto& thread : threads) thread.join();
  }

  bhttp::response<bhttp::string_body> ask(const std::string& method, const std::string& target, const std::string& fields = {}) {
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener.port()});
    asio::write(socket, asio::buffer(method + " " + target + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n" + fields + "\r\n"));
    boost::beast::flat_buffer buffer;
    bhttp::response_parser<bhttp::string_body> parser;
    parser.skip(method == "HEAD");
    bhttp::read(socket, buffer, parser);
    return parser.release();
  }
  bhttp::response<bhttp::string_body> get(const std::string& target, const std::string& token = {}) {
    return ask("GET", target, token.empty() ? std::string() : "Authorization: Bearer " + token + "\r\n");
  }
};

json::value body_of(const bhttp::response<bhttp::string_body>& answer) {
  auto parsed = json::parse(answer.body());
  return parsed ? *parsed : json::value(json::string("<not JSON: " + answer.body() + ">"));
}

std::string code_of(const bhttp::response<bhttp::string_body>& answer) {
  const auto body = body_of(answer);
  if (!body.is_object() || !body.as_object().contains("error")) return "<no error body: " + answer.body() + ">";
  return std::string(body.as_object().at("error").as_object().at("code").as_string());
}

json::value parsed(const std::string& text) { return json::parse(text).value(); }

// The names of the fields a list route's OpenAPI operation names, and its default order.
std::pair<std::vector<std::string>, std::string> listed(const json::value& document, const std::string& path) {
  std::pair<std::vector<std::string>, std::string> out;
  const auto* paths = document.as_object().if_contains("paths");
  const auto* route = paths ? paths->as_object().if_contains(path) : nullptr;
  const auto* get = route ? route->as_object().if_contains("get") : nullptr;
  const auto* list = get ? get->as_object().if_contains("x-tir-list") : nullptr;
  if (!list) return out;
  for (const auto& field : list->at("fields").as_array()) out.first.emplace_back(field.at("name").as_string());
  out.second = std::string(list->at("default_sort").as_string());
  return out;
}

std::pair<std::vector<std::string>, std::string> schema_of(const ListSchema& schema) {
  std::pair<std::vector<std::string>, std::string> out;
  for (const auto& field : schema.fields) out.first.push_back(field.name);
  out.second = schema.default_sort.empty() ? "id" : schema.default_sort;
  return out;
}

// --- Open routes ----------------------------------------------------------------

TEST(AdminCommon, HealthAnswersOkWithNoCredential) {
  Served served;
  const auto answer = served.get("/health");
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), parsed(R"({"status":"ok"})"));
  EXPECT_EQ(answer[bhttp::field::content_type], "application/json");
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-store");
}

// (5e): the probes stay at the listener's root; the manifest, the kit's own routes and the module are under the base.
TEST(AdminCommon, UnderABaseOnlyTheProbesStayAtTheRoot) {
  Served served("/admin/", json::object{{"id", "lir"}, {"module", "admin/plugin.js"}}, "/lir/");
  for (const auto* path :
       {"/health", "/ready", "/lir/.well-known/tir-admin.json", "/lir/api/v1/whoami", "/lir/admin/plugin.js", "/lir/admin/assets/chunk.3f2a.js"})
    EXPECT_EQ(served.get(path, "reader").result(), http::Status::ok) << path;
  for (const auto* path : {"/lir/health", "/lir/ready", "/.well-known/tir-admin.json", "/api/v1/whoami", "/admin/plugin.js"})
    EXPECT_EQ(served.get(path, "reader").result(), http::Status::not_found) << path;
  EXPECT_EQ(served.get("/lir/api/v1/whoami", "reader")[bhttp::field::cache_control], "no-store");
}

TEST(AdminCommon, ReadyAsksTheHostEachTimeAnd503sWithItsWhy) {
  Served served;
  const auto ready = served.get("/ready");
  EXPECT_EQ(ready.result(), http::Status::ok);
  EXPECT_EQ(body_of(ready), parsed(R"({"ready":true,"why":null})"));
  EXPECT_EQ(ready[bhttp::field::cache_control], "no-store");
  {
    std::lock_guard lock(served.mutex);
    served.readiness = {false, "the store is still loading"};
  }
  const auto loading = served.get("/ready");
  EXPECT_EQ(loading.result(), http::Status::service_unavailable);
  EXPECT_EQ(body_of(loading), parsed(R"({"ready":false,"why":"the store is still loading"})"));
}

TEST(AdminCommon, TheManifestIsOpenAndRevalidatedEachTime) {
  Served served;
  const auto answer = served.ask("GET", "/.well-known/tir-admin.json", "Origin: https://console.example\r\n");
  EXPECT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), parsed(R"({"id":"lir","module":"/admin/plugin.js"})"));
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-cache");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
}

// The module is fetched by the console's page from another origin: every answer carries the kit's CORS
// and Vary, its hashed assets are immutable, and it needs no credential.
TEST(AdminCommon, TheModuleIsServedOpenWithTheKitsHeadersOnEveryAnswer) {
  Served served;
  const std::string origin = "Origin: https://console.example\r\n";
  const auto carries = [](const bhttp::response<bhttp::string_body>& answer) {
    return answer[bhttp::field::vary] == "Origin" && answer[bhttp::field::access_control_allow_origin] == "https://console.example";
  };
  const auto plugin = served.ask("GET", "/admin/plugin.js", origin);
  EXPECT_EQ(plugin.result(), http::Status::ok);
  EXPECT_EQ(plugin.body(), "export default 1;");
  EXPECT_EQ(plugin[bhttp::field::content_type], "text/javascript; charset=utf-8");
  EXPECT_EQ(plugin[bhttp::field::cache_control], "no-cache");
  EXPECT_TRUE(carries(plugin));
  const auto asset = served.ask("GET", "/admin/assets/chunk.3f2a.js", origin);
  EXPECT_EQ(asset.result(), http::Status::ok);
  EXPECT_EQ(asset[bhttp::field::cache_control], "public, max-age=31536000, immutable");
  EXPECT_TRUE(carries(asset));
  const auto head = served.ask("HEAD", "/admin/plugin.js", origin);
  EXPECT_EQ(head.result(), http::Status::ok);
  EXPECT_TRUE(carries(head));
  const auto index = served.ask("GET", "/admin/", origin);
  EXPECT_EQ(index.result(), http::Status::ok);
  EXPECT_EQ(index.body(), "<html>plugin</html>");
  const auto missing = served.ask("GET", "/admin/nothing.js", origin);
  EXPECT_EQ(missing.result(), http::Status::not_found);
  EXPECT_TRUE(carries(missing));
  // Elsewhere is the Api's: a path no route matches is its 404.
  EXPECT_EQ(code_of(served.get("/elsewhere.js")), "not_found");
}

TEST(AdminCommon, WithNoModuleNothingIsServedForOne) {
  Served served("");
  EXPECT_EQ(code_of(served.get("/admin/plugin.js")), "not_found");
  EXPECT_EQ(served.get("/health").result(), http::Status::ok);
}

// --- The service's read routes ----------------------------------------------------

TEST(AdminCommon, TheReadRoutesNeedTheServicesReadScope) {
  Served served;
  for (const std::string path : {"/api/v1/whoami", "/api/v1/cluster", "/api/v1/node"}) {
    EXPECT_EQ(code_of(served.get(path)), "unauthorized") << path;
    EXPECT_EQ(code_of(served.get(path, "stranger")), "forbidden") << path;
    EXPECT_EQ(served.get(path, "reader").result(), http::Status::ok) << path;
  }
}

TEST(AdminCommon, TheFixedRoutesAreInTheOpenApiDocumentTheClusterWithItsFields) {
  Served served;
  const auto document = body_of(served.get("/api/v1/openapi.json", "reader"));
  ASSERT_TRUE(document.is_object()) << document;
  std::vector<std::string> paths;
  for (const auto& [path, operations] : document.at("paths").as_object()) paths.emplace_back(path);
  std::sort(paths.begin(), paths.end());
  EXPECT_EQ(paths, (std::vector<std::string>{"/.well-known/tir-admin.json", "/api/v1/cluster", "/api/v1/node", "/api/v1/openapi.json", "/api/v1/whoami",
                                             "/health", "/ready"}));
  EXPECT_EQ(listed(document, "/api/v1/cluster"), schema_of(cluster_spec().schema()));
}

TEST(AdminCommon, WhoamiIsTheCallerAsTheServiceSeesThem) {
  Served served;
  EXPECT_EQ(body_of(served.get("/api/v1/whoami", "reader")), parsed(R"({"subject":"person-1","name":"Ada","scopes":["lir:read"]})"));
  EXPECT_EQ(body_of(served.get("/api/v1/whoami", "nameless")), parsed(R"({"subject":"person-1","name":null,"scopes":["lir:read","lir:admin"]})"));
}

TEST(AdminCommon, TheClusterIsAListOfTheRosterUnderItsId) {
  Served served;
  const auto all = served.get("/api/v1/cluster", "reader");
  EXPECT_EQ(all.result(), http::Status::ok);
  EXPECT_EQ(body_of(all), parsed(R"({"id":"lir","items":[
    {"id":"node-1","address":"10.0.0.1:7400","state":"up","version":"1.0.0"},
    {"id":"node-2","address":"10.0.0.2:7400","state":"down","version":"1.0.0"},
    {"id":"node-3","address":"10.0.0.3:7400","state":"leaving","version":"1.1.0"}],"next":null})"));
  EXPECT_EQ(all[bhttp::field::cache_control], "no-store");

  // State sorts in the contract's order, up before leaving before down.
  const auto by_state = body_of(served.get("/api/v1/cluster?sort=state", "reader"));
  const auto& items = by_state.as_object().at("items").as_array();
  ASSERT_EQ(items.size(), 3u);
  EXPECT_EQ(items[0].as_object().at("state").as_string(), "up");
  EXPECT_EQ(items[1].as_object().at("state").as_string(), "leaving");
  EXPECT_EQ(items[2].as_object().at("state").as_string(), "down");

  // A page and the next, and a filter, as any list.
  const auto first = body_of(served.get("/api/v1/cluster?limit=2", "reader"));
  ASSERT_EQ(first.as_object().at("items").as_array().size(), 2u);
  const std::string cursor(first.as_object().at("next").as_string());
  const auto rest = body_of(served.get("/api/v1/cluster?limit=2&cursor=" + cursor, "reader"));
  ASSERT_EQ(rest.as_object().at("items").as_array().size(), 1u);
  EXPECT_EQ(rest.as_object().at("items").as_array()[0].as_object().at("id").as_string(), "node-3");
  EXPECT_EQ(rest.as_object().at("id").as_string(), "lir");
  EXPECT_TRUE(rest.as_object().at("next").is_null());
  const auto newer = body_of(served.get("/api/v1/cluster?filter[version]=1.1.0", "reader"));
  ASSERT_EQ(newer.as_object().at("items").as_array().size(), 1u);
  EXPECT_EQ(newer.as_object().at("items").as_array()[0].as_object().at("id").as_string(), "node-3");
  const auto searched = body_of(served.get("/api/v1/cluster?q=NODE-2", "reader"));
  ASSERT_EQ(searched.as_object().at("items").as_array().size(), 1u);

  // The console's Overview asks for limit=50: a limit past the list is the whole list as a page.
  const auto overview = served.get("/api/v1/cluster?limit=50", "reader");
  EXPECT_EQ(overview.result(), http::Status::ok);
  EXPECT_EQ(body_of(overview), body_of(all));
}

TEST(AdminCommon, AClusterQueryTheListRefusesIsInvalidAndAnUnreadableRosterUnavailable) {
  Served served;
  const auto bad = served.get("/api/v1/cluster?sort=colour", "reader");
  EXPECT_EQ(bad.result(), http::Status::bad_request);
  EXPECT_EQ(code_of(bad), "invalid");
  served.roster.down = true;
  const auto down = served.get("/api/v1/cluster", "reader");
  EXPECT_EQ(down.result(), http::Status::service_unavailable);
  EXPECT_EQ(code_of(down), "unavailable");
}

TEST(AdminCommon, TheNodeSaysItsIdVersionUptimeAndTheHostsChecks) {
  Served served;
  EXPECT_EQ(body_of(served.get("/api/v1/node", "reader")), parsed(R"({"id":"node-1","version":"1.0.0","uptime_s":0,"checks":[
    {"name":"store","ok":true,"detail":null},{"name":"peers","ok":false,"detail":"2 of 3 answer"}]})"));
  // Uptime is whole seconds since the routes were made, on the injected time.
  served.time.advance(3600s + 999ms);
  {
    std::lock_guard lock(served.mutex);
    served.checks = {};
  }
  EXPECT_EQ(body_of(served.get("/api/v1/node", "reader")), parsed(R"({"id":"node-1","version":"1.0.0","uptime_s":3600,"checks":[]})"));
}

// --- The constructor ----------------------------------------------------------------

TEST(AdminCommon, AModulePrefixMustBeAPathWithAModuleToServe) {
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  FakeVerifier verifier;
  asio::io_context io;
  test::TempDir dir;
  storage::PosixFileSystem disk;
  http::StaticSiteOptions site_options;
  site_options.root = dir.path();
  const http::StaticSite site(site_options, disk);
  Roster roster;
  ApiOptions api_options;
  api_options.service = "lir";
  const auto make = [&](const std::string& prefix, const http::StaticSite* module) {
    Api api(api_options, verifier, time, wall, io.get_executor(), status::ScopedLogger(std::make_shared<status::NullSink>(), "admin"));
    CommonOptions options;
    options.module_prefix = prefix;
    Common(options, api, time, [] { return Readiness{}; }, [] { return std::vector<Check>{}; }, roster, module);
  };
  EXPECT_THROW(make("/admin/", nullptr), std::invalid_argument);
  EXPECT_THROW(make("", &site), std::invalid_argument);
  EXPECT_THROW(make("admin/", &site), std::invalid_argument);
  EXPECT_THROW(make("/admin", &site), std::invalid_argument);
  EXPECT_NO_THROW(make("/", &site));
  EXPECT_NO_THROW(make("", nullptr));
}

// --- HEAD on the kit's own routes (0.16.0; RFC 9110 9.1), and no plugin ----------------------------------------

TEST(AdminCommon, TheKitsOwnGetRoutesAnswerHeadAsGetWithNoBody) {
  Served served;
  const std::string reader = "Authorization: Bearer reader\r\n";
  for (const std::string path :
       {"/health", "/ready", "/.well-known/tir-admin.json", "/api/v1/whoami", "/api/v1/cluster", "/api/v1/node", "/api/v1/openapi.json"}) {
    const auto got = served.ask("GET", path, reader);
    const auto head = served.ask("HEAD", path, reader);
    EXPECT_EQ(head.result(), got.result()) << path;
    EXPECT_EQ(head[bhttp::field::content_length], std::to_string(got.body().size())) << path;
    EXPECT_EQ(head[bhttp::field::content_type], got[bhttp::field::content_type]) << path;
    EXPECT_TRUE(head.body().empty()) << path;
  }
  // HEAD is checked as GET is.
  EXPECT_EQ(served.ask("HEAD", "/api/v1/whoami").result(), http::Status::unauthorized);
}

TEST(AdminCommon, AnEmptyManifestIs404NoPluginHere) {
  Served served("", json::object{});
  const auto answer = served.ask("GET", "/.well-known/tir-admin.json", "Origin: https://console.example\r\n");
  EXPECT_EQ(answer.result(), http::Status::not_found);
  EXPECT_EQ(code_of(answer), "not_found");
  EXPECT_EQ(answer[bhttp::field::access_control_allow_origin], "https://console.example");
  EXPECT_EQ(answer[bhttp::field::vary], "Origin");
  // Revalidated each time, as the 200 is, so a service that gains a plugin is not hidden by a stored 404.
  EXPECT_EQ(answer[bhttp::field::cache_control], "no-cache");
  EXPECT_EQ(served.ask("HEAD", "/.well-known/tir-admin.json").result(), http::Status::not_found);
}

}  // namespace
}  // namespace dannan::admin
