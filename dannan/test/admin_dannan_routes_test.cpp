//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// What Dannan answers for every service on it (0.16.0; TODO/2026-12-13-admin-kit-note.md; Tir Admin's
// docs/admin-api.md, "What Dannan answers"): members, peers, partition and clock under /api/v1/dannan/ at
// `<service>:read`, each the reading of the node that answered; agreement reserved and not served.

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
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/admin/dannan_routes.h"
#include "dannan/listen/listener.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::admin {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;
using membership::Vote;

constexpr uint64_t now_ms = 1793700000000ull;

identity::NodeId id(uint8_t n) {
  identity::NodeId out;
  out.bytes[15] = n;
  return out;
}

[[noreturn]] void unused() { throw std::logic_error("not used by the admin kit"); }

// The node's Nodes as a test sets it: every read the routes make, each guarded, the rest unused.
struct FakeNodes final : Nodes {
  mutable std::mutex mutex;
  identity::NodeId self_id = id(1);
  std::vector<membership::NodeRecord> all;  // self first
  std::set<identity::NodeId> active_ids{id(1)};
  std::map<identity::NodeId, Vote> votes;
  std::map<identity::NodeId, contract::TimePoint> absent;
  std::set<identity::NodeId> direct;
  std::map<std::pair<identity::NodeId, net::Lane>, net::Purpose> paths;
  std::map<identity::NodeId, std::chrono::milliseconds> rtts;
  std::map<identity::NodeId, std::chrono::milliseconds> offsets;
  std::map<identity::NodeId, std::chrono::milliseconds> ages;
  uint64_t read_unix_ms = now_ms;

  const membership::NodeRecord* record(const identity::NodeId& node) const {
    for (const auto& r : all)
      if (r.id == node) return &r;
    return nullptr;
  }

  void refresh_public_connectivity(bool, bool, asio::any_io_executor, std::function<void(std::optional<reach::PublicConnectivityStatus>)>) override {
    unused();
  }
  uint64_t watch(asio::any_io_executor, std::function<void(RosterChange)>) override { unused(); }
  void unwatch(uint64_t) override { unused(); }
  uint64_t watch_advert(const std::string&, std::chrono::milliseconds, asio::any_io_executor, std::function<void(AdvertChange)>) override { unused(); }
  void unwatch_advert(uint64_t) override { unused(); }
  membership::NodeRecord self() const override {
    std::lock_guard lock(mutex);
    return all.front();
  }
  std::vector<membership::NodeRecord> roster() const override {
    std::lock_guard lock(mutex);
    return all;
  }
  std::vector<membership::NodeRecord> active_records_locked() const {
    std::vector<membership::NodeRecord> out;
    for (const auto& r : all)
      if (active_ids.contains(r.id)) out.push_back(r);
    return out;
  }
  std::vector<membership::NodeRecord> active() const override {
    std::lock_guard lock(mutex);
    return active_records_locked();
  }
  RosterSnapshot snapshot() const override {
    std::lock_guard lock(mutex);
    return RosterSnapshot{all, active_records_locked()};
  }
  std::optional<contract::TimePoint> absent_since(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    if (active_ids.contains(node)) return std::nullopt;
    const auto found = absent.find(node);
    return found == absent.end() ? std::nullopt : std::optional(found->second);
  }
  std::optional<identity::Certificate> certificate(const identity::NodeId&) const override { unused(); }
  bool directly_reachable(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    return direct.contains(node);
  }
  bool all_known_reachable() const override { unused(); }
  bool inbound_capable(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    const auto* r = record(node);
    return r && r->inbound_capable();
  }
  std::optional<net::Purpose> path(const identity::NodeId& node, net::Lane lane) const override {
    std::lock_guard lock(mutex);
    const auto found = paths.find({node, lane});
    return found == paths.end() ? std::nullopt : std::optional(found->second);
  }
  std::optional<std::chrono::milliseconds> latency(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    const auto found = rtts.find(node);
    return found == rtts.end() ? std::nullopt : std::optional(found->second);
  }
  std::map<identity::NodeId, std::chrono::milliseconds> latencies() const override { unused(); }
  std::optional<std::chrono::milliseconds> clock_offset(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    const auto found = offsets.find(node);
    return found == offsets.end() ? std::nullopt : std::optional(found->second);
  }
  std::optional<membership::ClockOffsets::Measured> clock_sample(const identity::NodeId& node) const override {
    std::lock_guard lock(mutex);
    const auto found = offsets.find(node);
    if (found == offsets.end()) return std::nullopt;
    const auto age = ages.find(node);
    return membership::ClockOffsets::Measured{found->second, age == ages.end() ? 0ms : age->second};
  }
  bool clock_in_bounds() const override { unused(); }
  std::vector<membership::IdentityReset> identity_resets() const override { unused(); }
  bool apply_identity_reset(const membership::IdentityReset&) override { unused(); }
  void propagate_identity_reset(const membership::IdentityReset&, std::chrono::milliseconds) override { unused(); }
  std::vector<membership::NodeRecord> placement(std::span<const uint8_t>, size_t, const placement::Scheme&, const std::string&) const override { unused(); }
  void advertise(const std::string&, net::Bytes) override { unused(); }
  void withdraw(const std::string&) override { unused(); }
  void advertise(const std::string&, std::optional<net::Bytes>, std::chrono::milliseconds, asio::any_io_executor,
                 std::function<void(membership::Pushed)>) override {
    unused();
  }
  void advertise(const std::string&, std::optional<net::Bytes>, std::chrono::milliseconds, net::PeerBound, asio::any_io_executor,
                 std::function<void(membership::Pushed)>) override {
    unused();
  }
  // The reading Dannan makes, from the same votes and reachability the routes read.
  membership::Partition partition() const override {
    std::lock_guard lock(mutex);
    std::set<identity::NodeId> members, voting;
    for (const auto& [node, vote] : votes) {
      members.insert(node);
      if (vote == Vote::voting) voting.insert(node);
    }
    return membership::read_partition(self_id, members, voting, active_ids, read_unix_ms);
  }
  uint64_t watch_partition(asio::any_io_executor, std::function<void(membership::Partition)>) override { unused(); }
  void unwatch_partition(uint64_t) override { unused(); }
  std::set<identity::NodeId> members() const override { unused(); }
  bool retire(const identity::NodeId&) override { unused(); }
  membership::StandDown stand_down(const identity::NodeId&) override { unused(); }
};

// The node's clock as a test sets it.
struct FakeClock final : contract::HlcClock {
  std::atomic<bool> issues{true};
  std::atomic<bool> out{false};
  contract::HlcStats counters;
  contract::HlcStamp now() override { unused(); }
  contract::HlcReceipt receive(contract::HlcStamp) override { unused(); }
  contract::HlcReceipt receive(contract::HlcStamp, std::string_view) override { unused(); }
  std::chrono::milliseconds max_ahead() const override { return 5s; }
  contract::Admission admit(contract::HlcStamp, std::string_view) override { unused(); }
  bool issuing() const override { return issues; }
  bool out_of_bounds() const override { return out; }
  void set_out_of_bounds(bool) override { unused(); }
  contract::HlcStats stats() const override { return counters; }
};

struct FakeVerifier final : Verifier {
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

membership::NodeRecord record(uint8_t n, std::string failure_domain, uint32_t capabilities, membership::PathClass path_class, uint8_t incarnation) {
  membership::NodeRecord out;
  out.id = id(n);
  out.failure_domain = std::move(failure_domain);
  out.capabilities = capabilities;
  out.path_class = path_class;
  out.incarnation = id(incarnation);
  return out;
}

// A node of four members, this one (1) among them: 2 voting and silent for 42 s, 3 stood down and
// forgotten at the horizon, 4 leaving and still heard of.
struct Served {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work{io.get_executor()};
  std::vector<std::thread> threads;
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  FakeVerifier verifier;
  FakeNodes nodes;
  FakeClock hlc;
  sched::Shares shares;
  sched::RetainedMemoryStats memory;
  std::unique_ptr<Api> api;
  std::unique_ptr<DannanRoutes> routes;
  listen::StreamListener listener{io, plain(), &time};
  std::unique_ptr<http::Server> server;

  Served() {
    verifier.known["reader"] = resolved({"lir:read"});
    verifier.known["stranger"] = resolved({"mimir:read"});
    using membership::PathClass;
    nodes.all = {record(1, "rack-a", membership::capability_inbound | membership::capability_relay, PathClass::public_path, 0xa1),
                 record(2, "", membership::capability_inbound | (1U << 5), PathClass::punchable, 0xa2), record(4, "rack-b", 0, PathClass::relay_only, 0xa4)};
    nodes.active_ids = {id(1), id(4)};
    nodes.votes = {{id(1), Vote::voting}, {id(2), Vote::voting}, {id(3), Vote::stood_down}, {id(4), Vote::leaving}};
    nodes.absent[id(2)] = time.now();
    nodes.direct = {id(4)};
    nodes.paths[{id(2), net::Lane::control}] = net::Purpose::relayed;
    nodes.paths[{id(4), net::Lane::control}] = net::Purpose::ordinary;
    nodes.paths[{id(4), net::Lane::data}] = net::Purpose::punched;
    nodes.rtts[id(4)] = 18ms;
    nodes.offsets[id(2)] = -3ms;
    nodes.offsets[id(4)] = 7ms;
    nodes.ages[id(4)] = 2500ms;
    nodes.offsets[id(1)] = 0ms;  // never this node's own
    time.advance(42s);
    hlc.counters.not_merged = 1;
    hlc.counters.overflows = 2;
    hlc.counters.raises_off_loop = 3;

    ApiOptions options;
    options.service = "lir";
    api = std::make_unique<Api>(options, verifier, time, wall, io.get_executor(), status::ScopedLogger(std::make_shared<status::NullSink>(), "admin"));
    routes = std::make_unique<DannanRoutes>(
        *api, nodes, hlc, time, wall,
        [this] {
          std::lock_guard lock(nodes.mutex);
          return nodes.votes;
        },
        2000ms, shares, [this] { return memory; });
    http::Router router;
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

  bhttp::response<bhttp::string_body> get(const std::string& target, const std::string& token = {}) {
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener.port()});
    const std::string auth = token.empty() ? std::string() : "Authorization: Bearer " + token + "\r\n";
    asio::write(socket, asio::buffer("GET " + target + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n" + auth + "\r\n"));
    boost::beast::flat_buffer buffer;
    bhttp::response_parser<bhttp::string_body> parser;
    bhttp::read(socket, buffer, parser);
    return parser.release();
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

// JSON text with @N standing for node N's id (and @aN for incarnation 0xaN).
json::value expected(std::string text) {
  for (const auto& [mark, n] :
       std::vector<std::pair<std::string, uint8_t>>{{"@a1", 0xa1}, {"@a2", 0xa2}, {"@a4", 0xa4}, {"@1", 1}, {"@2", 2}, {"@3", 3}, {"@4", 4}})
    for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark)) text.replace(at, mark.size(), identity::to_string(id(n)));
  return json::parse(text).value();
}

std::vector<std::string> ids_of(const json::value& page) {
  std::vector<std::string> out;
  for (const auto& item : page.as_object().at("items").as_array()) out.emplace_back(item.as_object().at("id").as_string());
  return out;
}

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

const std::vector<std::string> routes = {"/api/v1/dannan/members", "/api/v1/dannan/peers",  "/api/v1/dannan/partition",
                                         "/api/v1/dannan/clock",   "/api/v1/dannan/shares", "/api/v1/dannan/bounds"};

TEST(AdminDannanRoutes, EachNeedsTheServicesReadScopeAndAgreementIsNotServed) {
  Served served;
  for (const auto& path : routes) {
    EXPECT_EQ(code_of(served.get(path)), "unauthorized") << path;
    EXPECT_EQ(code_of(served.get(path, "stranger")), "forbidden") << path;
    const auto answer = served.get(path, "reader");
    EXPECT_EQ(answer.result(), http::Status::ok) << path;
    EXPECT_EQ(answer[bhttp::field::cache_control], "no-store") << path;
  }
  EXPECT_EQ(code_of(served.get("/api/v1/dannan/agreement", "reader")), "not_found");
}

TEST(AdminDannanRoutes, EachIsInTheOpenApiDocumentEachListWithItsFields) {
  Served served;
  const auto document = body_of(served.get("/api/v1/openapi.json", "reader"));
  ASSERT_TRUE(document.is_object()) << document;
  for (const auto& path : routes) EXPECT_NE(document.at("paths").as_object().if_contains(path), nullptr) << path;
  EXPECT_EQ(listed(document, "/api/v1/dannan/members"), schema_of(members_spec().schema()));
  EXPECT_EQ(listed(document, "/api/v1/dannan/peers"), schema_of(peers_spec().schema()));
}

// Each admin route by method and pattern, with what its bounds ended (0.16.0; the coordinating session,
// 2026-12-15): nothing yet on a node just started. The counts themselves are the kit's tests'.
TEST(AdminDannanRoutes, BoundsSayWhatEachAdminRoutesBoundsEnded) {
  Served served;
  const auto answer = served.get("/api/v1/dannan/bounds", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  const auto body = body_of(answer);
  ASSERT_TRUE(body.is_object()) << body;
  std::vector<std::string> seen;
  for (const auto& route : body.at("routes").as_array()) {
    const auto& entry = route.as_object();
    seen.push_back(std::string(entry.at("method").as_string()) + " " + std::string(entry.at("pattern").as_string()));
    for (const auto* count : {"stream_overflows", "events_refused", "bodies_timed_out", "answers_cut"}) EXPECT_EQ(entry.at(count), json::value(0)) << count;
  }
  const std::vector<std::string> expected_routes = {"GET /api/v1/openapi.json",     "GET /api/v1/dannan/members", "GET /api/v1/dannan/peers",
                                                    "GET /api/v1/dannan/partition", "GET /api/v1/dannan/clock",   "GET /api/v1/dannan/shares",
                                                    "GET /api/v1/dannan/bounds"};
  EXPECT_EQ(seen, expected_routes);
}

// (g5): the shares and floors in force, a raised one as raised and a lowered floor as lowered, with who asked.
TEST(AdminDannanRoutes, SharesSayWhatIsInForceAndWhoAsksForMore) {
  Served served;
  served.memory.capacity_bytes = 1000;
  served.memory.used_bytes = 300;
  served.memory.peak_used_bytes = 400;
  served.memory.reclaimable_bytes = 50;
  served.memory.loader_floor_bytes = 70;
  served.memory.speculative_floor_bytes = 20;
  served.memory.admissions = {1, 2, 3, 4};
  served.memory.waits = {5, 6, 7, 8};
  auto repair = served.shares.demand(sched::WorkClass::loader, "dagda/repair");
  const auto idle = served.shares.demand(sched::WorkClass::speculative, "test/idle");
  repair.set(400);
  const auto answer = served.get("/api/v1/dannan/shares", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), expected(R"({
    "loader": {"thousandths": 400, "floor_bytes": 70, "admissions": 3, "waits": 7},
    "speculative": {"thousandths": 100, "floor_bytes": 20, "admissions": 4, "waits": 8},
    "demands": [{"name": "dagda/repair", "class": "loader", "thousandths": 400},
                {"name": "test/idle", "class": "speculative", "thousandths": 0}],
    "memory": {"capacity_bytes": 1000, "used_bytes": 300, "peak_used_bytes": 400, "reclaimable_bytes": 50}})"));
}

// Every member of the agreed roster, by state (silent, draining, departed, present) then id: its vote,
// whether it is heard of, the state the partition reading counts, its record's fields (null when the
// record is forgotten, an empty failure domain none), and how long it has been unheard.
TEST(AdminDannanRoutes, MembersAreTheAgreedRosterWithVoteStateAndRecord) {
  Served served;
  const auto answer = served.get("/api/v1/dannan/members", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), expected(R"({"items":[
    {"id":"@2","failure_domain":null,"capabilities":["inbound","bit:5"],"incarnation":"@a2","path_class":"punchable",
     "vote":"voting","reachable":false,"state":"silent","absent_for_ms":42000},
    {"id":"@4","failure_domain":"rack-b","capabilities":[],"incarnation":"@a4","path_class":"relay_only",
     "vote":"leaving","reachable":true,"state":"draining","absent_for_ms":null},
    {"id":"@3","failure_domain":null,"capabilities":null,"incarnation":null,"path_class":null,
     "vote":"stood_down","reachable":false,"state":"departed","absent_for_ms":null},
    {"id":"@1","failure_domain":"rack-a","capabilities":["inbound","relay"],"incarnation":"@a1","path_class":"public",
     "vote":"voting","reachable":true,"state":"present","absent_for_ms":null}],"next":null})"));

  // Sorted, filtered and paged as any list.
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/members?sort=id", "reader"))),
            (std::vector<std::string>{identity::to_string(id(1)), identity::to_string(id(2)), identity::to_string(id(3)), identity::to_string(id(4))}));
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/members?filter[vote]=voting", "reader"))),
            (std::vector<std::string>{identity::to_string(id(2)), identity::to_string(id(1))}));
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/members?filter[reachable]=true", "reader"))),
            (std::vector<std::string>{identity::to_string(id(4)), identity::to_string(id(1))}));
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/members?q=RACK-B", "reader"))), (std::vector<std::string>{identity::to_string(id(4))}));
  const auto first = body_of(served.get("/api/v1/dannan/members?limit=3", "reader"));
  ASSERT_EQ(first.as_object().at("items").as_array().size(), 3u);
  const std::string cursor(first.as_object().at("next").as_string());
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/members?limit=3&cursor=" + cursor, "reader"))), (std::vector<std::string>{identity::to_string(id(1))}));
  EXPECT_EQ(code_of(served.get("/api/v1/dannan/members?sort=nothing", "reader")), "invalid");

  // Absence is read on the node's steady time at each answer.
  served.time.advance(1s);
  const auto later = body_of(served.get("/api/v1/dannan/members", "reader"));
  EXPECT_EQ(later.as_object().at("items").as_array()[0].as_object().at("absent_for_ms"), json::value(int64_t{43000}));
}

// Each peer this node knows (itself not), how it reaches it, and this node's own path class.
TEST(AdminDannanRoutes, PeersSayHowThisNodeReachesEachPeerItKnows) {
  Served served;
  const auto answer = served.get("/api/v1/dannan/peers", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), expected(R"({"path_class":"public","items":[
    {"id":"@2","direct":false,"inbound_capable":true,"lanes":{"control":"relayed","data":null},"rtt_ms":null},
    {"id":"@4","direct":true,"inbound_capable":false,"lanes":{"control":"ordinary","data":"punched"},"rtt_ms":18}],"next":null})"));
  const auto first = body_of(served.get("/api/v1/dannan/peers?limit=1", "reader"));
  EXPECT_EQ(first.as_object().at("path_class").as_string(), "public");
  EXPECT_EQ(ids_of(body_of(served.get("/api/v1/dannan/peers?filter[direct]=true", "reader"))), (std::vector<std::string>{identity::to_string(id(4))}));
  EXPECT_EQ(code_of(served.get("/api/v1/dannan/peers?filter[nothing]=1", "reader")), "invalid");
}

TEST(AdminDannanRoutes, PartitionIsThisNodesReading) {
  Served served;
  const auto answer = served.get("/api/v1/dannan/partition", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  // Two voters, this node the only one heard of: half, so a minority.
  EXPECT_EQ(body_of(answer), expected(R"({"reading":"minority","majority":false,"members":4,"voting":2,"reachable":1,
    "unreachable":["@2"],"departed":["@3"],"draining":["@4"],"read_unix_ms":1793700000000})"));
  {
    std::lock_guard lock(served.nodes.mutex);
    served.nodes.active_ids.insert(id(2));
  }
  EXPECT_EQ(body_of(served.get("/api/v1/dannan/partition", "reader")), expected(R"({"reading":"whole","majority":true,"members":4,"voting":2,
    "reachable":2,"unreachable":[],"departed":["@3"],"draining":["@4"],"read_unix_ms":1793700000000})"));
}

// Whether this node issues stamps and why not, its settings, its peers' offsets (never its own) and the
// clock's counters; reading it issues none (the fake's now() throws).
TEST(AdminDannanRoutes, ClockSaysWhetherThisNodeIssuesAndWhyNot) {
  Served served;
  const auto answer = served.get("/api/v1/dannan/clock", "reader");
  ASSERT_EQ(answer.result(), http::Status::ok);
  EXPECT_EQ(body_of(answer), expected(R"({"issuing":true,"out_of_bounds":false,"why":null,"wall_unix_ms":1793700000000,
    "offset_bound_ms":2000,"max_ahead_ms":5000,"offsets":[{"id":"@2","offset_ms":-3,"age_ms":0},{"id":"@4","offset_ms":7,"age_ms":2500}],
    "not_merged":1,"overflows":2,"raises_off_loop":3})"));
  served.hlc.issues = false;
  served.hlc.out = true;
  served.wall.advance(1500ms);
  auto out = body_of(served.get("/api/v1/dannan/clock", "reader"));
  EXPECT_EQ(out.as_object().at("issuing"), json::value(false));
  EXPECT_EQ(out.as_object().at("out_of_bounds"), json::value(true));
  EXPECT_EQ(out.as_object().at("why"), json::value(json::string("out_of_bounds")));
  EXPECT_EQ(out.as_object().at("wall_unix_ms"), json::value(uint64_t{now_ms + 1500}));
  served.hlc.out = false;
  const auto ahead = body_of(served.get("/api/v1/dannan/clock", "reader"));
  EXPECT_EQ(ahead.as_object().at("out_of_bounds"), json::value(false));
  EXPECT_EQ(ahead.as_object().at("why"), json::value(json::string("ahead")));
}

}  // namespace
}  // namespace dannan::admin
