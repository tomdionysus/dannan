//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The operator's route on a running node (the cluster design, 3.12): served on the loopback address alone, its port in the
// state directory, for whoever can read the node's key.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "dannan/cluster/operator_caller.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/dns/resolver.h"
#include "dannan/http/client.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/root_ports.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan {
namespace {

using namespace std::chrono_literals;
using cluster::Bytes;
using contract::Fault;
using contract::Outcome;

const contract::SteadyTimeSource real_time;
crypto::openssl::SystemEntropy real_entropy;
storage::PosixFileSystem real_files;

class NodeOperator : public testing::Test {
 protected:
  NodeOperator() {
    dns::ResolverOptions names;
    names.time = &real_time;
    names.entropy = &real_entropy;
    names.files = &real_files;
    names.resolv_conf = "/nonexistent";
    resolver = std::make_unique<dns::Resolver>(io.get_executor(), names);
    client = std::make_unique<http::Client>(io.get_executor(), *resolver, &real_time, http::ClientOptions{});
    for (int i = 0; i < 4; ++i) threads.emplace_back([this] { io.run(); });
  }
  ~NodeOperator() override {
    if (node) node->stop();
    node.reset();
    work.reset();
    io.stop();
    for (auto& thread : threads) thread.join();
  }
  // Drawn by this build: with its served-spaces record, made before the id.
  void start() {
    NodeConfig config;
    config.state_path = state();
    config.listen_host = "127.0.0.1";
    config.advertise_host = "127.0.0.1";
    config.port = 0;
    config.inbound = reach::Inbound::yes;
    config.heartbeat = 100ms;
    config.dead_after = 2s;
    config.version = "0.1.0-test";
    node = std::make_unique<Node>(io, root.ports(), config);
    node->start();
  }
  void restart() {
    node->stop();
    node.reset();
    start();
  }
  std::filesystem::path state() const { return dir.path() / "state"; }
  crypto::Secret kept_key() { return crypto::Secret(storage::read_whole(real_files, state() / "cluster" / "operator-key").or_throw()); }
  std::string url() const {
    std::ifstream file(state() / "cluster" / "operator-port");
    uint32_t port = 0;
    file >> port;
    return "http://127.0.0.1:" + std::to_string(port);
  }
  // Asks this node, proved by its own key, with `key` signing the ask.
  Outcome<cluster::Found> found_here(const crypto::Secret& key) {
    const crypto::Suite& suite = standard.suite();
    cluster::OperatorCaller caller({.http = client.get(),
                                    .time = &real_time,
                                    .verifier = &suite.verifier,
                                    .url = url(),
                                    .public_key = suite.identity.public_key(kept_key()),
                                    .sign = [&](std::span<const uint8_t> message) { return suite.identity.sign(key, message); }});
    std::promise<Outcome<cluster::Found>> came;
    caller.found_here(10s, io.get_executor(), [&](Outcome<cluster::Found> out) { came.set_value(std::move(out)); });
    return came.get_future().get();
  }

  test::TempDir dir;
  crypto::openssl::StandardSuite standard;
  test::RootPorts root{standard.suite()};
  boost::asio::io_context io;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work{io.get_executor()};
  std::unique_ptr<dns::Resolver> resolver;
  std::unique_ptr<http::Client> client;
  std::vector<std::thread> threads;
  std::unique_ptr<Node> node;
};

TEST_F(NodeOperator, WhoeverReadsTheNodesKeyFoundsItOverItsLoopbackPort) {
  start();
  const auto came = found_here(kept_key());
  ASSERT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value.result, cluster::FoundResult::founded);
  const auto again = found_here(kept_key());
  EXPECT_EQ(again.value.result, cluster::FoundResult::already_founded);
  EXPECT_EQ(again.value.founding, came.value.founding);
}

TEST_F(NodeOperator, AnotherKeyFoundsNothing) {
  start();
  EXPECT_FALSE(found_here(standard.suite().identity.generate()).ok());
  // Nothing was founded by it: the node's own key still may.
  const auto came = found_here(kept_key());
  EXPECT_TRUE(came.ok()) << came.message;
}

TEST_F(NodeOperator, TheKeyIsTheOwnersAloneAndKeptOverARestart) {
  start();
  const crypto::Secret first = kept_key();
  const auto mode = std::filesystem::status(state() / "cluster" / "operator-key").permissions();
  EXPECT_EQ(mode, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  restart();
  const auto came = found_here(first);
  EXPECT_TRUE(came.ok()) << came.message;
}

}  // namespace
}  // namespace dannan
