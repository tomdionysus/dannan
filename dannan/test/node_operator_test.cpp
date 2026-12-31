//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The operator's route on a running node (the cluster design, 3.12): served on the loopback address alone, its port in the
// state directory, for whoever can read the node's key; and dannan-operator (the binary DANNAN_OPERATOR_BINARY names), run
// against it as an operator runs it.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dannan/cluster/operator_acts.h"
#include "dannan/cluster/operator_caller.h"
#include "dannan/cluster/operator_files.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/dns/resolver.h"
#include "dannan/http/client.h"
#include "dannan/identity/key_custody.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/environment.h"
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

struct Ran {
  int status = -1;
  std::string out;
  std::string err;
};

Ran run(std::vector<std::string> argv, std::optional<std::vector<std::string>> environment = std::nullopt) {
  const test::TempDir dir;
  argv.insert(argv.begin(), DANNAN_OPERATOR_BINARY);
  const auto log = dir.path() / "operator.log";
  test::ChildOptions options;
  options.environment = std::move(environment);
  Ran ran;
  {
    test::ChildProcess child(argv, log, options);
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    ran.out = child.read_all(deadline);
    ran.status = child.wait(deadline).value_or(-1);
  }
  std::ifstream input(log);
  ran.err.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return ran;
}

class NodeOperator : public testing::Test {
 protected:
  NodeOperator() {
    dns::ResolverOptions names;
    names.time = &real_time;
    names.entropy = &real_entropy;
    names.files = &real_files;
    names.servers = {{boost::asio::ip::address_v4::loopback(), 53}};  // never asked: the address is a number
    resolver = std::make_unique<dns::Resolver>(io.get_executor(), names);
    client = std::make_unique<http::Client>(io.get_executor(), *resolver, &real_time, http::ClientOptions{});
    for (int i = 0; i < 4; ++i) threads.emplace_back([this] { io.run(); });
  }
  ~NodeOperator() override {
    if (node) node->stop();
    if (peer) peer->stop();
    node.reset();
    peer.reset();
    work.reset();
    io.stop();
    for (auto& thread : threads) thread.join();
  }
  void start() { node = started(state()); }
  // The desk is the list's, so these nodes keep one; a test may say otherwise before it starts them.
  bool keep_list = true;
  std::unique_ptr<Node> started(const std::filesystem::path& at) {
    NodeConfig config;
    config.state_path = at;
    config.key = key;
    config.keep_list = keep_list;
    if (peer) config.bootstrap = {{"127.0.0.1", peer->port()}};
    config.listen_host = "127.0.0.1";
    config.advertise_host = "127.0.0.1";
    config.port = 0;
    config.inbound = reach::Inbound::yes;
    config.heartbeat = 100ms;
    config.dead_after = 2s;
    config.version = "0.1.0-test";
    config.custody = custody;
    auto made = std::make_unique<Node>(io, root.ports(), config);
    made->start();
    return made;
  }
  // A second node, founded, that this one meets as it starts.
  void start_beside_a_founded_node() {
    key = test::write_cluster_key(dir.path() / "cluster.key", "node operator test");
    peer = started(dir.path() / "peer");
    std::promise<Outcome<cluster::Found>> came;
    peer->found_act().run(10s, io.get_executor(), [&](Outcome<cluster::Found> out) { came.set_value(std::move(out)); });
    const auto founded = came.get_future().get();
    ASSERT_TRUE(founded.ok()) << founded.message;
    start();
  }
  static bool eventually(const std::function<bool()>& condition) {
    const auto until = std::chrono::steady_clock::now() + 30s;
    while (!condition() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    return condition();
  }
  void restart() {
    node->stop();
    node.reset();
    start();
  }
  std::filesystem::path state() const { return dir.path() / "state"; }
  crypto::Secret kept_key() { return crypto::Secret(storage::read_whole(real_files, state() / "cluster" / "operator-key").or_throw()); }
  // Asks this node, proved by its own key, with `signing` signing the ask.
  Outcome<cluster::Found> found_here(const crypto::Secret& signing) {
    const crypto::Suite& suite = standard.suite();
    cluster::OperatorCaller caller({.http = client.get(),
                                    .time = &real_time,
                                    .verifier = &suite.verifier,
                                    .url = cluster::read_operator_url(real_files, state()),
                                    .public_key = suite.identity.public_key(kept_key()),
                                    .sign = [&](std::span<const uint8_t> message) { return suite.identity.sign(signing, message); }});
    std::promise<Outcome<cluster::Found>> came;
    caller.found_here(10s, io.get_executor(), [&](Outcome<cluster::Found> out) { came.set_value(std::move(out)); });
    return came.get_future().get();
  }

  const test::GivenEnvironment environment{{{"PHRASE", "correct horse"}}};
  std::optional<identity::KeySource> custody;
  std::optional<identity::ClusterKey> key;
  test::TempDir dir;
  crypto::openssl::StandardSuite standard;
  test::RootPorts root{standard.suite()};
  boost::asio::io_context io;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work{io.get_executor()};
  std::unique_ptr<dns::Resolver> resolver;
  std::unique_ptr<http::Client> client;
  std::vector<std::thread> threads;
  std::unique_ptr<Node> peer;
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

// Until something reads the list, a node keeps none unless told to: no chain, no key, no desk on any port.
// The node stops its desk (the stop order's row 7): once stopped, an ask its desk is handed, signed with the node's
// own key, is answered unsigned and enters neither the act nor the node's key. Were the desk left open, the stopped
// found act would answer and the desk would sign it.
TEST_F(NodeOperator, AStoppedNodesDeskSignsNothing) {
  start();
  cluster::OperatorDesk desk = node->operator_desk();
  const crypto::Suite& suite = standard.suite();
  node->stop();
  cluster::OperatorAsk ask{
      .challenge = desk.greet().challenge, .system = {}, .act = cluster::acts::found_here, .request = {}, .deadline = 10s, .signature = {}};
  ask.signature = suite.identity.sign(kept_key(), cluster::operator_ask_text(desk.greet().node, ask));
  std::promise<cluster::OperatorReply> came;
  desk.serve(std::move(ask), io.get_executor(), [&](cluster::OperatorReply reply) { came.set_value(std::move(reply)); });
  const cluster::OperatorReply reply = came.get_future().get();
  EXPECT_EQ(reply.fault, Fault::unavailable) << reply.message;
  EXPECT_TRUE(reply.signature.empty()) << "a stopped node's desk signed an answer: " << reply.message;
}

TEST_F(NodeOperator, ANodeNotToldToKeepTheListBuildsNoneOfIt) {
  keep_list = false;
  start();
  EXPECT_FALSE(std::filesystem::exists(state() / "cluster")) << "no chain, no operator key, no port file";
  EXPECT_THROW(node->found_act(), std::logic_error);
  EXPECT_THROW(node->leaving(), std::logic_error);
  EXPECT_THROW(node->chain_view(), std::logic_error);
  restart();
  EXPECT_FALSE(std::filesystem::exists(state() / "cluster"));
}

TEST_F(NodeOperator, AFounderAtEachStartKeepsTheList) {
  NodeConfig config;
  config.state_path = state();
  config.key = key;
  config.found_at_each_start = true;
  EXPECT_THROW(Node(io, root.ports(), config), std::invalid_argument);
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

TEST_F(NodeOperator, TheToolFoundsTheNodeAndSaysSoAgainWhereItIsFounded) {
  start();
  const auto first = run({"found-here", "--state", state().string()});
  ASSERT_EQ(first.status, 0) << first.err;
  const auto founded = boost::json::parse(first.out).as_object();
  EXPECT_EQ(founded.at("result").as_string(), "founded");
  EXPECT_FALSE(founded.at("founding").as_string().empty());
  const auto second = run({"found-here", "--state", state().string()});
  ASSERT_EQ(second.status, 0) << second.err;
  const auto again = boost::json::parse(second.out).as_object();
  EXPECT_EQ(again.at("result").as_string(), "already_founded");
  EXPECT_EQ(again.at("founding"), founded.at("founding"));
}

// A node that left comes back by nothing else, so what brings it back here is the act.
TEST_F(NodeOperator, TheToolBringsBackANodeThatLeft) {
  start_beside_a_founded_node();
  const auto members = [this] { return node->chain_view()->list.members.size(); };
  ASSERT_TRUE(eventually([&] { return members() == 2; }));
  std::promise<bool> marked;
  node->leaving().leave(10s, io.get_executor(), [&](const auto& came) { marked.set_value(came.ok()); });
  ASSERT_TRUE(marked.get_future().get());
  ASSERT_TRUE(eventually([&] { return members() == 1; }));

  const auto nobody = run({"join", "--state", state().string(), "--address", "127.0.0.1:1"});
  EXPECT_EQ(nobody.status, 1);
  EXPECT_TRUE(nobody.out.empty());
  EXPECT_NE(nobody.err.find("127.0.0.1:1"), std::string::npos) << nobody.err;
  EXPECT_EQ(members(), 1u);

  const auto ran = run({"join", "--state", state().string(), "--address", "127.0.0.1:" + std::to_string(peer->port())});
  ASSERT_EQ(ran.status, 0) << ran.err;
  const auto joined = boost::json::parse(ran.out).as_object();
  EXPECT_EQ(joined.at("result").as_string(), "already_founded");
  EXPECT_FALSE(joined.at("founding").as_string().empty());
  ASSERT_EQ(members(), 2u);
  EXPECT_EQ(node->chain_view()->incarnation, 2u);
}

TEST_F(NodeOperator, TheToolListsTheActsOneToALine) {
  start();
  const auto ran = run({"acts", "--state", state().string()});
  ASSERT_EQ(ran.status, 0) << ran.err;
  std::istringstream lines(ran.out);
  bool found_here = false;
  for (std::string line; std::getline(lines, line);) {
    const auto act = boost::json::parse(line).as_object();
    EXPECT_FALSE(act.at("about").as_string().empty()) << line;
    if (act.at("act").as_string() == "found-here") found_here = true;
  }
  EXPECT_TRUE(found_here) << ran.out;
}

TEST_F(NodeOperator, AnActNoHostHasIsRefusedToTheToolAndNothingIsPrinted) {
  start();
  const auto ran = run({"run", "--state", state().string(), "--system", "nobody", "--act", "none", "--request", "x"});
  EXPECT_EQ(ran.status, 1) << ran.err;
  EXPECT_TRUE(ran.out.empty());
  EXPECT_NE(ran.err.find("not_found"), std::string::npos) << ran.err;
}

// The key is in the custody file, which only the passphrase opens; the node makes no key file beside it.
TEST_F(NodeOperator, UnderKeyCustodyTheToolSignsWithTheKeyItsPassphraseOpens) {
  std::filesystem::create_directories(state());
  custody = identity::KeySource::passphrase_variable(environment, "PHRASE", {1024, 1, 1});
  identity::KeyCustody::create(real_files, state(), *custody, standard.suite());
  start();
  EXPECT_FALSE(std::filesystem::exists(state() / "cluster" / "operator-key"));
  const auto unnamed = run({"found-here", "--state", state().string()});
  EXPECT_EQ(unnamed.status, 1);
  EXPECT_NE(unnamed.err.find("custody"), std::string::npos) << unnamed.err;
  const std::vector<std::string> named{"found-here", "--state", state().string(), "--passphrase-env", "PHRASE"};
  EXPECT_EQ(run(named, std::vector<std::string>{"PHRASE=another"}).status, 1);
  const auto ran = run(named, std::vector<std::string>{"PHRASE=correct horse"});
  ASSERT_EQ(ran.status, 0) << ran.err;
  EXPECT_EQ(boost::json::parse(ran.out).as_object().at("result").as_string(), "founded") << "neither try before it founded anything";
}

TEST(OperatorTool, ACommandItCannotReadIsAUsageErrorAndSaysWhy) {
  const std::vector<std::pair<std::vector<std::string>, std::string>> wrong{
      {{}, "usage:"},
      {{"found"}, "unknown command found"},
      {{"found-here"}, "--state is required"},
      {{"found-here", "--state"}, "expected --option value"},
      {{"found-here", "--state", "/x", "--state", "/y"}, "given twice"},
      {{"found-here", "--state", "/x", "--act", "a"}, "unknown option --act"},
      {{"found-here", "--state", "/x", "--wait", "0"}, "--wait is a whole number"},
      {{"found-here", "--state", "/x", "--wait", "2s"}, "--wait is a whole number"},
      {{"join", "--state", "/x"}, "--address is required"},
      {{"found-here", "--state", "/x", "--address", "h:1"}, "unknown option --address"},
      {{"acts", "--state", "/x", "--credentials-dir", "/c"}, "--credential is required"},
      {{"acts", "--state", "/x", "--credential", "c", "--passphrase-env", "P"}, "goes without --credential"},
      {{"run", "--state", "/x", "--system", "s"}, "--act is required"},
      {{"run", "--state", "/x", "--system", "s", "--act", "a", "--request", "r", "--request-file", "f"}, "goes without --request-file"}};
  for (const auto& [argv, why] : wrong) {
    const auto ran = run(argv);
    EXPECT_EQ(ran.status, 2) << why;
    EXPECT_TRUE(ran.out.empty()) << why;
    EXPECT_NE(ran.err.find(why), std::string::npos) << why << "\n" << ran.err;
  }
}

TEST(OperatorTool, WhereNoNodeHasStartedNothingIsDone) {
  const test::TempDir dir;
  const auto ran = run({"found-here", "--state", dir.path().string()});
  EXPECT_EQ(ran.status, 1);
  EXPECT_FALSE(ran.err.empty());
}

TEST(OperatorFiles, ThePortFileIsReadAsWrittenAndAnythingElseIsRefused) {
  const test::TempDir dir;
  EXPECT_THROW(cluster::read_operator_url(real_files, dir.path()), std::runtime_error);
  std::filesystem::create_directories(dir.path() / "cluster");
  cluster::write_operator_port(real_files, dir.path(), 4242);
  EXPECT_EQ(cluster::read_operator_url(real_files, dir.path()), "http://127.0.0.1:4242");
  for (const std::string held : {"", "\n", "0\n", "4242", "65536\n", "42 42\n", "4242\nmore", "host:1\n"}) {
    std::ofstream(dir.path() / "cluster" / "operator-port", std::ios::trunc) << held;
    EXPECT_THROW(cluster::read_operator_url(real_files, dir.path()), std::runtime_error) << held;
  }
}

}  // namespace
}  // namespace dannan
