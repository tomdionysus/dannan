//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The two-process test: dannan-node (the binary DANNAN_NODE_BINARY names)
// and a node in this process form one cluster over loopback on wire v1.
// Each lists the other directly, each has the other's telemetry, and each
// calls the other's echo on both lanes, so each side has dialled the other
// and served a call over its own lanes.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/certificate.h"
#include "dannan/node.h"
#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/root_ports.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan {
namespace {

using namespace std::chrono_literals;

constexpr net::MessageType echo_control = net::message_type("tools/echo_control");
constexpr net::MessageType echo_data = net::message_type("tools/echo_data");

struct Io {
  crypto::openssl::StandardSuite crypto;
  test::RootPorts root{crypto.suite()};
  boost::asio::io_context context;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work{context.get_executor()};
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

net::Handled answer(const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
  return net::Handled::processed({net::message::ok, request.payload, {}});
}

TEST(TwoProcess, ANodeProcessAndANodeHereFormOneCluster) {
  test::TempDir dir;
  std::ofstream(dir.path() / "cluster.key") << "two process";
  test::ChildProcess child({DANNAN_NODE_BINARY,
                            "--cluster-key",
                            (dir.path() / "cluster.key").string(),
                            "--cluster-state",
                            (dir.path() / "child").string(),
                            "--cluster-listen-address",
                            "127.0.0.1",
                            "--cluster-listen-advertise",
                            "127.0.0.1",
                            "--cluster-listen-port",
                            "0",
                            "--cluster-listen-inbound",
                            "yes",
                            "--cluster-heartbeat-ms",
                            "200",
                            "--status-ms",
                            "200",
                            "--echo-ms",
                            "200",
                            "--seconds",
                            "60"},
                           dir.path() / "child.log");
  const auto deadline = std::chrono::steady_clock::now() + 30s;
  std::smatch match;
  std::string child_id;
  uint16_t child_port = 0;
  while (auto line = child.line(deadline)) {
    if (std::regex_search(*line, match, std::regex(R"re("event":"listening","id":"([0-9a-f]{32})","port":([0-9]+))re"))) {
      child_id = match[1];
      child_port = static_cast<uint16_t>(std::stoi(match[2]));
      break;
    }
  }
  ASSERT_EQ(child_id.size(), 32u) << "dannan-node did not start; its log is " << (dir.path() / "child.log");

  Io io;
  NodeConfig config;
  config.state_path = dir.path() / "here";
  config.key = test::load_cluster_key(dir.path() / "cluster.key");
  config.listen_host = "127.0.0.1";
  config.advertise_host = "127.0.0.1";
  config.port = 0;
  config.bootstrap = {{"127.0.0.1", child_port}};
  config.inbound = reach::Inbound::yes;
  config.heartbeat = 200ms;
  config.telemetry_interval = 200ms;
  config.version = "two-process";
  Node node(io.context, io.root.ports(), config);
  node.context().routes().add({"tools/echo_control", net::Lanes::control, net::Frames::any, false}, answer);
  node.context().routes().add({"tools/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
  node.start();
  const auto self = identity::to_string(node.context().identity().id());
  const auto them = identity::NodeId::parse(child_id);
  ASSERT_TRUE(them);

  // The child lists this node and its echoes to it succeed on both lanes.
  bool listed_with_echoes = false;
  std::string last;
  while (auto line = child.line(deadline)) {
    last = *line;
    if (line->find("\"event\":\"status\"") == std::string::npos || line->find(self) == std::string::npos) continue;
    if (line->find("\"control\":\"ok\"") != std::string::npos && line->find("\"data\":\"ok\"") != std::string::npos) {
      listed_with_echoes = true;
      break;
    }
  }
  EXPECT_TRUE(listed_with_echoes) << last;

  // This node lists the child directly, has its telemetry, and calls its
  // echo on both lanes.
  EXPECT_TRUE(node.context().nodes().directly_reachable(*them));
  const auto roster = node.context().nodes().active();
  const auto peer = std::find_if(roster.begin(), roster.end(), [&](const membership::NodeRecord& n) { return n.id == *them; });
  ASSERT_NE(peer, roster.end());
  EXPECT_EQ(peer->port, child_port);
  bool telemetry = false;
  for (int i = 0; i < 100 && !telemetry; ++i) {
    for (const auto& record : node.context().telemetry().all())
      if (record.node_id() == *them && record.text(status::field::version) == "dannan-node") telemetry = true;
    if (!telemetry) std::this_thread::sleep_for(100ms);
  }
  EXPECT_TRUE(telemetry);
  for (const auto& [type, frame] : {std::pair{echo_control, sched::FrameType::control}, std::pair{echo_data, sched::FrameType::foreground}}) {
    const auto outcome = node.context().routes().call_and_wait(*peer, type, net::Bytes{1, 2, 3}, frame, 5s);
    ASSERT_TRUE(outcome.reply) << outcome.failure;
    EXPECT_EQ(outcome.reply->payload, (net::Bytes{1, 2, 3}));
    ASSERT_TRUE(outcome.peer);
    EXPECT_EQ(outcome.peer->id, *them);
  }
  node.stop();
}

// The operator's flow for certificates (TODO/2026-11-04-identity.md,
// section 4), by the binaries alone: dannan-ca makes a CA; each node makes
// its custody and shows its identity; the CA certifies each; the two meet
// on certificates alone and answer each other on both lanes. A revocation
// is written, reads back, and a node takes it.
// dannan-node takes its settings from a file, secrets.yaml beside it and
// the environment as well as flags, through the stack's one reader: the
// file's port 1 (privileged, so binding it would fail) is overridden by
// DANNAN_CLUSTER_LISTEN_PORT=0, and the key's path comes from secrets.yaml.
// A value that cannot be used stops it, naming the file.
TEST(TwoProcess, TheNodeReadsAConfigurationFile) {
  test::TempDir dir;
  std::ofstream(dir.path() / "cluster.key") << "a two-process cluster key";
  const auto config = (dir.path() / "node.yaml").string();
  std::ofstream(config) << "cluster:\n  state: " << (dir.path() / "state").string()
                        << "\n  listen:\n    address: 127.0.0.1\n    advertise: 127.0.0.1\n    port: 1\n    inbound: \"yes\"\nseconds: 30\n";
  std::ofstream(dir.path() / "secrets.yaml") << "cluster:\n  key: " << (dir.path() / "cluster.key").string() << "\n";
  test::ChildOptions options;
  options.environment = std::vector<std::string>{"DANNAN_CLUSTER_LISTEN_PORT=0"};
  {
    test::ChildProcess node({DANNAN_NODE_BINARY, "--config", config}, dir.path() / "node.log", options);
    bool listening = false;
    const auto until = std::chrono::steady_clock::now() + 30s;
    while (auto line = node.line(until)) {
      std::smatch match;
      if (std::regex_search(*line, match, std::regex(R"re("event":"listening","id":"[0-9a-f]{32}","port":([0-9]+))re"))) {
        listening = std::stoi(match[1]) != 1;
        break;
      }
    }
    EXPECT_TRUE(listening) << "see " << (dir.path() / "node.log");
  }
  std::ofstream(config) << "cluster:\n  state: " << (dir.path() / "state").string() << "\n  listen:\n    port: seventy\n";
  // Without the variable, which would win over the file's bad port.
  test::ChildOptions plain;
  plain.environment = std::vector<std::string>{};
  test::ChildProcess refused({DANNAN_NODE_BINARY, "--config", config}, dir.path() / "refused.log", plain);
  EXPECT_EQ(refused.wait(std::chrono::steady_clock::now() + 30s), 2);
  std::ifstream log(dir.path() / "refused.log");
  const std::string said((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
  EXPECT_NE(said.find(config + ": cluster.listen.port is a number, 0 to 65535, not \"seventy\""), std::string::npos) << said;
}

// A service's TLS certificate from the cluster's CA (the 0.16.0 design, section 3), by the binary
// alone: issued over a new key kept 0600, renewed over the same key, refused without a name or with
// serial 0, and revoked by its serial with no node, a revocation that covers it and no other.
TEST(TwoProcess, AnOperatorIssuesAndRevokesAListenerCertificate) {
  test::TempDir dir;
  const auto deadline = [] { return std::chrono::steady_clock::now() + 30s; };
  const auto run = [&](std::vector<std::string> argv, const std::string& log) {
    test::ChildOptions options;
    options.environment = std::vector<std::string>{"CA_PASS=the ca passphrase"};
    test::ChildProcess child(argv, dir.path() / log, options);
    auto out = child.read_all(deadline());
    return std::make_pair(child.wait(deadline()), out);
  };
  const auto read = [](const std::filesystem::path& path) {
    std::ifstream input(path);
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  };
  const auto ca_dir = (dir.path() / "ca").string();
  const std::vector<std::string> ca{"--dir", ca_dir, "--passphrase-env", "CA_PASS"};
  const auto with_ca = [&](std::vector<std::string> head, std::vector<std::string> tail) {
    head.insert(head.begin() + 2, ca.begin(), ca.end());
    head.insert(head.end(), tail.begin(), tail.end());
    return head;
  };
  ASSERT_EQ(run({DANNAN_CA_BINARY, "init", "--dir", ca_dir, "--name", "listeners", "--passphrase-env", "CA_PASS"}, "init.log").first, 0);
  const auto authority = identity::Certificate::from_pem(read(dir.path() / "ca" / "ca.pem"));

  const auto first = dir.path() / "first";
  ASSERT_EQ(run(with_ca({DANNAN_CA_BINARY, "issue-listener"},
                        {"--dns", "admin.example.net", "--dns", "admin.internal", "--ip", "192.0.2.9", "--serial", "41", "--out", first.string()}),
                "issue.log")
                .first,
            0);
  const auto leaf = identity::Certificate::from_pem(read(first / "cert.pem"));
  EXPECT_FALSE(leaf.node_id());
  EXPECT_FALSE(leaf.is_ca());
  EXPECT_EQ(leaf.serial(), 41u);
  EXPECT_EQ(leaf.subject(), "CN=admin.example.net");
  EXPECT_EQ(std::filesystem::status(first / "key.pem").permissions() & std::filesystem::perms::all,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  EXPECT_EQ(read(first / "key.pem").rfind("-----BEGIN PRIVATE KEY-----\n", 0), 0u);
  const auto shown = run({DANNAN_CA_BINARY, "show", (first / "cert.pem").string()}, "show-leaf.log");
  EXPECT_NE(shown.second.find("node none"), std::string::npos) << shown.second;

  // A renewal over the key given keeps it, and writes no key of its own.
  const auto renewed = dir.path() / "renewed";
  ASSERT_EQ(run(with_ca({DANNAN_CA_BINARY, "issue-listener"},
                        {"--dns", "admin.example.net", "--key", (first / "key.pem").string(), "--name", "admin", "--out", renewed.string()}),
                "renew.log")
                .first,
            0);
  const auto again = identity::Certificate::from_pem(read(renewed / "cert.pem"));
  EXPECT_EQ(again.public_key(), leaf.public_key());
  EXPECT_EQ(again.subject(), "CN=admin");
  EXPECT_NE(again.serial(), leaf.serial());
  EXPECT_FALSE(std::filesystem::exists(renewed / "key.pem"));

  EXPECT_EQ(run(with_ca({DANNAN_CA_BINARY, "issue-listener"}, {"--out", (dir.path() / "nameless").string()}), "nameless.log").first, 1);
  EXPECT_EQ(
      run(with_ca({DANNAN_CA_BINARY, "issue-listener"}, {"--dns", "a.example", "--serial", "0", "--out", (dir.path() / "zero").string()}), "zero.log").first,
      1);
  EXPECT_EQ(run(with_ca({DANNAN_CA_BINARY, "issue-listener"}, {"--dns", "a.example", "--out", "x", "--out", "y"}), "twice.log").first, 1);
  EXPECT_EQ(run(with_ca({DANNAN_CA_BINARY, "issue-listener"},
                        {"--dns", "a.example", "--key", (first / "cert.pem").string(), "--out", (dir.path() / "nokey").string()}),
                "nokey.log")
                .first,
            1);

  // Revoked by its serial alone: node zero, covering this CA's leaf of serial 41 and not the renewal.
  const auto revocation = (dir.path() / "listener.revoked").string();
  ASSERT_EQ(run(with_ca({DANNAN_CA_BINARY, "revoke"}, {"--serial", "41", "--reason", "rotated", "--out", revocation}), "revoke.log").first, 0);
  const auto bytes = read(revocation);
  const auto revocations = identity::decode_revocations(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  ASSERT_EQ(revocations.size(), 1u);
  EXPECT_EQ(revocations[0].node, identity::NodeId{});
  EXPECT_TRUE(revocations[0].covers(leaf, authority));
  EXPECT_FALSE(revocations[0].covers(again, authority));
  const auto said = run({DANNAN_CA_BINARY, "show", revocation}, "show-revocation.log");
  EXPECT_NE(said.second.find("serial 41 (a listener's certificate)"), std::string::npos) << said.second;
  // Without --node a serial is needed: node zero with serial 0 would name every certificate of no node.
  EXPECT_EQ(run(with_ca({DANNAN_CA_BINARY, "revoke"}, {"--reason", "none", "--out", (dir.path() / "none.revoked").string()}), "revoke-none.log").first, 1);
}

TEST(TwoProcess, AnOperatorCertifiesTwoNodesThatMeetOnCertificatesAlone) {
  test::TempDir dir;
  const auto deadline = [] { return std::chrono::steady_clock::now() + 30s; };
  const std::vector<std::string> env{"CA_PASS=the ca passphrase", "NODE_PASS=a node passphrase"};
  const auto run = [&](std::vector<std::string> argv, const std::string& log) {
    test::ChildOptions options;
    options.environment = env;
    test::ChildProcess child(argv, dir.path() / log, options);
    auto out = child.read_all(deadline());
    return std::make_pair(child.wait(deadline()), out);
  };
  const auto ca_dir = (dir.path() / "ca").string();
  ASSERT_EQ(run({DANNAN_CA_BINARY, "init", "--dir", ca_dir, "--name", "two process", "--passphrase-env", "CA_PASS"}, "init.log").first, 0);
  const auto shown_ca = run({DANNAN_CA_BINARY, "show", ca_dir + "/ca.pem"}, "show-ca.log");
  EXPECT_NE(shown_ca.second.find("a CA"), std::string::npos) << shown_ca.second;

  std::vector<std::string> certificates;
  std::vector<std::string> ids;
  for (const auto* name : {"one", "two"}) {
    const auto state = (dir.path() / name).string();
    ASSERT_EQ(
        run({DANNAN_NODE_BINARY, "--cluster-state", state, "--init-custody", "--cluster-custody-passphrase-env", "NODE_PASS"}, std::string(name) + "-init.log")
            .first,
        0);
    const auto [shown, identity_json] = run({DANNAN_NODE_BINARY, "--cluster-state", state, "--show-identity", "--cluster-custody-passphrase-env", "NODE_PASS"},
                                            std::string(name) + "-show.log");
    ASSERT_EQ(shown, 0);
    std::smatch match;
    ASSERT_TRUE(std::regex_search(identity_json, match, std::regex(R"re("id":"([0-9a-f]{32})","public_key":"([0-9a-f]+)")re"))) << identity_json;
    ids.push_back(match[1]);
    const auto [issued, pem] = run({DANNAN_CA_BINARY, "issue", "--dir", ca_dir, "--passphrase-env", "CA_PASS", "--node", match[1], "--public-key", match[2]},
                                   std::string(name) + "-issue.log");
    ASSERT_EQ(issued, 0);
    const auto path = (dir.path() / (std::string(name) + ".pem")).string();
    std::ofstream(path) << pem;
    certificates.push_back(path);
  }

  test::ChildOptions running;
  running.environment = env;
  const auto node_args = [&](size_t which, const std::string& extra_port, std::vector<std::string> more) {
    std::vector<std::string> argv{DANNAN_NODE_BINARY,
                                  "--cluster-state",
                                  (dir.path() / (which == 0 ? "one" : "two")).string(),
                                  "--cluster-listen-address",
                                  "127.0.0.1",
                                  "--cluster-listen-advertise",
                                  "127.0.0.1",
                                  "--cluster-listen-port",
                                  extra_port,
                                  "--cluster-listen-inbound",
                                  "yes",
                                  "--cluster-heartbeat-ms",
                                  "200",
                                  "--status-ms",
                                  "200",
                                  "--echo-ms",
                                  "200",
                                  "--seconds",
                                  "60",
                                  "--cluster-custody-passphrase-env",
                                  "NODE_PASS",
                                  "--cluster-identity-ca",
                                  ca_dir + "/ca.pem",
                                  "--cluster-identity-certificate",
                                  certificates[which],
                                  "--cluster-identity-no-cluster-key"};
    argv.insert(argv.end(), more.begin(), more.end());
    return argv;
  };
  test::ChildProcess one(node_args(0, "0", {}), dir.path() / "one.log", running);
  uint16_t port = 0;
  const auto until = deadline();
  while (auto line = one.line(until)) {
    std::smatch match;
    if (std::regex_search(*line, match, std::regex(R"re("event":"listening","id":"[0-9a-f]{32}","port":([0-9]+))re"))) {
      port = static_cast<uint16_t>(std::stoi(match[1]));
      break;
    }
  }
  ASSERT_NE(port, 0) << "node one did not start; its log is " << (dir.path() / "one.log");
  test::ChildProcess two(node_args(1, "0", {"--cluster-bootstrap", "127.0.0.1:" + std::to_string(port)}), dir.path() / "two.log", running);
  bool met = false;
  std::string last;
  const auto meeting = deadline();
  while (auto line = two.line(meeting)) {
    last = *line;
    if (line->find(ids[0]) != std::string::npos && line->find("\"control\":\"ok\"") != std::string::npos &&
        line->find("\"data\":\"ok\"") != std::string::npos) {
      met = true;
      break;
    }
  }
  EXPECT_TRUE(met) << last;

  const auto revocation = (dir.path() / "two.revoked").string();
  ASSERT_EQ(run({DANNAN_CA_BINARY, "revoke", "--dir", ca_dir, "--passphrase-env", "CA_PASS", "--node", ids[1], "--reason", "retired", "--out", revocation},
                "revoke.log")
                .first,
            0);
  const auto shown = run({DANNAN_CA_BINARY, "show", revocation}, "show-revocation.log");
  EXPECT_NE(shown.second.find(ids[1]), std::string::npos) << shown.second;
  EXPECT_NE(shown.second.find("every certificate"), std::string::npos) << shown.second;
  // A node takes what dannan-ca signed: node one, restarted with the revocation, starts and
  // holds it (one the node refused would stop it before it listened).
  one.terminate();
  ASSERT_TRUE(one.wait(deadline()));
  test::ChildProcess again(node_args(0, "0", {"--cluster-identity-revocations", revocation}), dir.path() / "one-again.log", running);
  bool listening = false;
  const auto starting = deadline();
  while (auto line = again.line(starting)) {
    if (line->find("\"event\":\"listening\"") != std::string::npos) {
      listening = true;
      break;
    }
  }
  EXPECT_TRUE(listening) << "see " << (dir.path() / "one-again.log");
}

}  // namespace
}  // namespace dannan
