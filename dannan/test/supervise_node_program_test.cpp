//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The node-program helper (item 14; TODO/2026-11-23-node-program.md, agreed with Lugh, Mimir,
// Kvasir and Louhi), through a probe binary made of it alone: --version and --help, command words,
// the exit codes, before_start, prepare before start, the status line, SIGHUP reloading and never
// stopping, a signal draining in order (drain, on_stop, the node's stop, on_exit), a drain step
// left at its deadline, its done called after the helper returned, a second signal stopping at
// once, and node.seconds.

#include <gtest/gtest.h>
#include <signal.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/supervise/node_program.h"
#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "dannan/version.h"

namespace dannan::supervise {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Probe {
  test::TempDir dir;
  std::vector<std::string> argv{DANNAN_PROGRAM_PROBE};

  // A node's settings: its own state and key, an ephemeral port on loopback.
  Probe& node() {
    std::ofstream(dir.path() / "cluster.key") << "probe cluster";
    const std::vector<std::string> settings{"--cluster-key",
                                            (dir.path() / "cluster.key").string(),
                                            "--cluster-state",
                                            (dir.path() / "state").string(),
                                            "--cluster-listen-address",
                                            "127.0.0.1",
                                            "--cluster-listen-port",
                                            "0",
                                            "--cluster-listen-advertise",
                                            "127.0.0.1",
                                            "--cluster-listen-inbound",
                                            "yes"};
    argv.insert(argv.end(), settings.begin(), settings.end());
    return *this;
  }
  Probe& with(std::initializer_list<std::string> more) {
    argv.insert(argv.end(), more);
    return *this;
  }
  std::unique_ptr<test::ChildProcess> start() { return std::make_unique<test::ChildProcess>(argv, dir.path() / "probe.log"); }
};

// The next line holding `text`, by the deadline; the lines before it are kept in `seen`.
bool line_with(test::ChildProcess& child, const std::string& text, std::vector<std::string>& seen, Clock::duration within = 20s) {
  const auto deadline = Clock::now() + within;
  while (const auto line = child.line(deadline)) {
    seen.push_back(*line);
    if (line->find(text) != std::string::npos) return true;
  }
  return false;
}

std::optional<int> exit_of(test::ChildProcess& child) { return child.wait(Clock::now() + 30s); }

TEST(NodeProgram, VersionAndHelpPrintAndExit) {
  Probe probe;
  auto version = probe.with({"--version"}).start();
  EXPECT_EQ(version->line(Clock::now() + 10s), std::string("probe-node 9.9.9 (dannan ") + kVersion + ")");
  EXPECT_EQ(exit_of(*version), 0);
  Probe help_probe;
  auto help = help_probe.with({"--help"}).start();
  const auto text = help->read_all(Clock::now() + 10s);
  EXPECT_EQ(exit_of(*help), 0);
  for (const char* flag : {"--cluster-listen-port", "--node-drain-ms", "--node-status-ms", "--node-seconds", "--log-level", "--probe-drain-ms"})
    EXPECT_NE(text.find(flag), std::string::npos) << flag;
}

TEST(NodeProgram, CommandWordsRunAndAnUnknownOneIsRefused) {
  Probe hello;
  auto run = hello.with({"hello"}).start();
  EXPECT_EQ(run->line(Clock::now() + 10s), std::string("hello"));
  EXPECT_EQ(exit_of(*run), 7);
  Probe unknown;
  auto refused = unknown.with({"nope"}).start();
  EXPECT_EQ(exit_of(*refused), 2);
}

TEST(NodeProgram, ASettingThatCannotBeUsedExitsTwo) {
  Probe probe;
  auto bad = probe.with({"--node-drain-ms", "soon"}).start();
  EXPECT_EQ(exit_of(*bad), 2);
  Probe flag;
  auto unknown = flag.with({"--no-such-flag"}).start();
  EXPECT_EQ(exit_of(*unknown), 2);
}

TEST(NodeProgram, BeforeStartMayEndTheProgramWithoutANode) {
  Probe probe;
  auto child = probe.node().with({"--probe-before", "exit3"}).start();
  std::vector<std::string> seen;
  EXPECT_FALSE(line_with(*child, "probe.prepared", seen, 2s));
  EXPECT_EQ(exit_of(*child), 3);
}

// A node that cannot start after prepare has run (its port is taken) never reaches the host, so no on_stop step
// exists: unprepare is the host's one chance to drop what prepare built on the node's Context, and it runs while
// the node is still there. The probe's held object unbinds its route when it goes: dropped after the node, that
// is a use of freed memory, which a sanitized build reports into the log.
TEST(NodeProgram, AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes) {
  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor taken(io, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
  Probe probe;
  probe.node();
  // The node's own port setting, replaced by the taken one.
  for (size_t i = 0; i + 1 < probe.argv.size(); ++i)
    if (probe.argv[i] == "--cluster-listen-port") probe.argv[i + 1] = std::to_string(taken.local_endpoint().port());
  auto child = probe.with({"--probe-holds", "route"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.prepared", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  EXPECT_TRUE(line_with(*child, "probe.unprepared", seen)) << "the start failed and nothing told the host";
  EXPECT_EQ(exit_of(*child), 1);
  for (const auto& line : seen) EXPECT_EQ(line.find("probe.started"), std::string::npos) << line;
  std::ifstream log(probe.dir.path() / "probe.log");
  const std::string said{std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>()};
  EXPECT_EQ(said.find("AddressSanitizer"), std::string::npos) << said.substr(0, 2000);
  EXPECT_NE(said.find("probe-node"), std::string::npos) << "the failure to start is said on stderr: " << said.substr(0, 500);
}

// A node that started is undone by its on_stop steps, never by unprepare as well.
TEST(NodeProgram, UnprepareIsNotCalledOnceTheHostHasRun) {
  Probe probe;
  auto child = probe.node().with({"--probe-holds", "route"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  child->signal(SIGTERM);
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
  while (const auto line = child->line(Clock::now() + 2s)) seen.push_back(*line);
  for (const auto& line : seen) EXPECT_EQ(line.find("probe.unprepared"), std::string::npos) << line;
}

// Prepared before start, then started; status lines carry the program's fields; SIGHUP reloads
// and the node runs on; SIGTERM drains in order and exits 0.
// Manannan's ask (0.16.0): the host hears once, with the id, when --init-custody makes the node's custody, so it can
// found its stores then; never on --show-identity or a start, when the id already exists.
TEST(NodeProgram, CustodyCreatedRunsOnceOnInitCustodyWithTheId) {
  Probe probe;
  test::ChildOptions options;
  options.environment = {"PROBE_PASS=a probe passphrase"};
  const auto state = (probe.dir.path() / "state").string();
  const auto run = [&](std::vector<std::string> argv, const std::string& log) {
    argv.insert(argv.begin(), DANNAN_PROGRAM_PROBE);
    test::ChildProcess child(argv, probe.dir.path() / log, options);
    auto out = child.read_all(Clock::now() + 30s);
    return std::make_pair(exit_of(child), out);
  };
  const auto count = [](const std::string& text, const std::string& what) {
    size_t n = 0;
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
  };
  const auto [made, init_out] = run({"--cluster-state", state, "--init-custody", "--cluster-custody-passphrase-env", "PROBE_PASS"}, "init.log");
  EXPECT_EQ(made, 0);
  EXPECT_EQ(count(init_out, "probe.custody"), 1u) << init_out;
  const auto [shown, identity_json] = run({"--cluster-state", state, "--show-identity", "--cluster-custody-passphrase-env", "PROBE_PASS"}, "show.log");
  EXPECT_EQ(shown, 0);
  EXPECT_EQ(count(identity_json, "probe.custody"), 0u) << identity_json;
  const auto id_at = identity_json.find("\"id\":\"");
  ASSERT_NE(id_at, std::string::npos) << identity_json;
  const auto id = identity_json.substr(id_at + 6, 32);
  EXPECT_NE(init_out.find("\"event\":\"probe.custody\",\"id\":\"" + id + "\""), std::string::npos) << init_out << " / " << id;
  // A plain start on the same state: the id exists, and the hook is not called.
  auto child = probe.node().with({"--node-seconds", "1"}).start();
  std::vector<std::string> seen;
  EXPECT_TRUE(line_with(*child, "probe.started", seen));
  EXPECT_EQ(exit_of(*child), 0);
  std::string rest;
  for (const auto& line : seen) rest += line + "\n";
  rest += child->read_all(Clock::now() + 10s);
  EXPECT_EQ(count(rest, "probe.custody"), 0u) << rest;
}

// A host that cannot found its stores refuses, exit 1; the custody it was told of is kept (a passphrase's custody
// prints no root; a credential's root was printed before the hook ran).
TEST(NodeProgram, CustodyCreatedThatThrowsExitsOneAndKeepsTheCustody) {
  Probe probe;
  test::ChildOptions options;
  options.environment = {"PROBE_PASS=a probe passphrase"};
  const auto state = (probe.dir.path() / "state").string();
  test::ChildProcess init(
      {DANNAN_PROGRAM_PROBE, "--cluster-state", state, "--init-custody", "--cluster-custody-passphrase-env", "PROBE_PASS", "--probe-custody", "throw"},
      probe.dir.path() / "init.log", options);
  const auto out = init.read_all(Clock::now() + 30s);
  EXPECT_EQ(exit_of(init), 1);
  EXPECT_NE(out.find("probe.custody"), std::string::npos) << out;
  test::ChildProcess show({DANNAN_PROGRAM_PROBE, "--cluster-state", state, "--show-identity", "--cluster-custody-passphrase-env", "PROBE_PASS"},
                          probe.dir.path() / "show.log", options);
  const auto shown = show.read_all(Clock::now() + 30s);
  EXPECT_EQ(exit_of(show), 0);
  EXPECT_NE(shown.find("\"public_key\""), std::string::npos) << shown;
}

TEST(NodeProgram, ASignalDrainsInOrderAndSighupOnlyReloads) {
  Probe probe;
  auto child = probe.node().with({"--node-status-ms", "200", "--probe-drain-ms", "100"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.prepared", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  ASSERT_TRUE(line_with(*child, "probe.started", seen));
  ASSERT_TRUE(line_with(*child, "\"event\":\"node.status\"", seen));
  EXPECT_NE(seen.back().find("\"probe\":1"), std::string::npos) << seen.back();
  EXPECT_NE(seen.back().find("\"health\":"), std::string::npos) << seen.back();
  child->signal(SIGHUP);
  ASSERT_TRUE(line_with(*child, "probe.reload", seen));
  // Still running: another status line comes.
  ASSERT_TRUE(line_with(*child, "\"event\":\"node.status\"", seen));
  child->signal(SIGTERM);
  ASSERT_TRUE(line_with(*child, "probe.drain", seen));
  ASSERT_TRUE(line_with(*child, "probe.stop", seen));
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
}

TEST(NodeProgram, ADrainStepNotDoneByTheDeadlineIsLeft) {
  Probe probe;
  auto child = probe.node().with({"--probe-drain-ms", "never", "--node-drain-ms", "300"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen));
  const auto signalled = Clock::now();
  child->signal(SIGTERM);
  ASSERT_TRUE(line_with(*child, "probe.drain", seen));
  ASSERT_TRUE(line_with(*child, "probe.stop", seen));
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
  EXPECT_LT(Clock::now() - signalled, 15s);
}

// A drain step's done may come from any thread at any time: after the deadline and after the helper
// has returned, it does nothing (it once posted to the io context the helper had destroyed).
TEST(NodeProgram, ADoneCalledAfterTheHelperReturnedDoesNothing) {
  Probe probe;
  auto child = probe.node().with({"--probe-drain-ms", "late", "--node-drain-ms", "200"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  child->signal(SIGTERM);
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  ASSERT_TRUE(line_with(*child, "probe.late", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  EXPECT_EQ(exit_of(*child), 0);
}

TEST(NodeProgram, ASecondSignalStopsAtOnce) {
  Probe probe;
  auto child = probe.node().with({"--probe-drain-ms", "never", "--node-drain-ms", "600000"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen));
  child->signal(SIGTERM);
  ASSERT_TRUE(line_with(*child, "probe.drain", seen));
  child->signal(SIGINT);
  EXPECT_EQ(exit_of(*child), 1);
}

// The signal policy is the program's (0.13.0, the audit): here SIGHUP stops, SIGUSR1 reloads, and
// a second stop during the drain is ignored, so the drain runs to its deadline and exits 0.
TEST(NodeProgram, TheSignalsAreTheProgramsToChoose) {
  Probe probe;
  auto child = probe.node().with({"--probe-signals", "swapped", "--probe-drain-ms", "never", "--node-drain-ms", "1500"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  child->signal(SIGUSR1);
  ASSERT_TRUE(line_with(*child, "probe.reload", seen));
  child->signal(SIGHUP);
  ASSERT_TRUE(line_with(*child, "probe.drain", seen));
  child->signal(SIGHUP);
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
}

// The exit codes are the program's (0.13.0, the audit): a finished drain, one left at its deadline,
// and a second signal's stop each exit as the spec says.
TEST(NodeProgram, TheExitCodesAreTheProgramsToChoose) {
  Probe drained;
  auto finished = drained.node().with({"--probe-exits", "own", "--probe-drain-ms", "50"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*finished, "probe.started", seen)) << "stderr in " << (drained.dir.path() / "probe.log");
  finished->signal(SIGTERM);
  EXPECT_EQ(exit_of(*finished), 5);
  Probe late;
  auto left = late.node().with({"--probe-exits", "own", "--probe-drain-ms", "never", "--node-drain-ms", "200"}).start();
  ASSERT_TRUE(line_with(*left, "probe.started", seen));
  left->signal(SIGTERM);
  EXPECT_EQ(exit_of(*left), 6);
  Probe twice;
  auto hard = twice.node().with({"--probe-exits", "own", "--probe-drain-ms", "never", "--node-drain-ms", "600000"}).start();
  ASSERT_TRUE(line_with(*hard, "probe.started", seen));
  hard->signal(SIGTERM);
  ASSERT_TRUE(line_with(*hard, "probe.drain", seen));
  hard->signal(SIGINT);
  EXPECT_EQ(exit_of(*hard), 7);
}

// The run settings are bounded by what a timer holds, not a day or a year (0.13.0, the audit).
TEST(NodeProgram, ItsRunSettingsTakeLongValues) {
  Probe probe;
  auto child = probe.node().with({"--node-drain-ms", "864000000", "--node-status-ms", "864000000", "--node-seconds", "1"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen)) << "stderr in " << (probe.dir.path() / "probe.log");
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
  Probe year;
  auto longer = year.node().with({"--node-seconds", "315360000"}).start();
  ASSERT_TRUE(line_with(*longer, "probe.started", seen)) << "stderr in " << (year.dir.path() / "probe.log");
  longer->signal(SIGTERM);
  EXPECT_EQ(exit_of(*longer), 0);
}

TEST(NodeProgram, NodeSecondsEndsTheRunAsASignalWould) {
  Probe probe;
  auto child = probe.node().with({"--node-seconds", "1"}).start();
  std::vector<std::string> seen;
  ASSERT_TRUE(line_with(*child, "probe.started", seen));
  ASSERT_TRUE(line_with(*child, "probe.drain", seen));
  ASSERT_TRUE(line_with(*child, "probe.exit", seen));
  EXPECT_EQ(exit_of(*child), 0);
}

// What the helper reads besides the program's own is declarable on its own (0.13.0, Lugh's ask), so
// a binary's config tests read exactly what the helper would: the node settings, log.*, node.*, and
// the command toggles, named by the stack's rule, the toggles never from the environment.
TEST(NodeProgram, ItsOwnSettingsAreDeclarableAlone) {
  config::Reader reader;
  add_program_settings(reader, "LUGH");
  const auto find = [&](const std::string& key) -> const config::Setting* {
    for (const auto& setting : reader.settings)
      if (setting.key == key) return &setting;
    return nullptr;
  };
  for (const auto* key : {"cluster.state", "cluster.key", "log.level", "log.format", "node.io_threads", "node.drain_ms", "node.status_ms", "node.seconds"})
    EXPECT_TRUE(find(key)) << key;
  ASSERT_TRUE(find("node.drain_ms"));
  EXPECT_EQ(find("node.drain_ms")->flag, "--node-drain-ms");
  EXPECT_EQ(find("node.drain_ms")->variable, "LUGH_NODE_DRAIN_MS");
  for (const auto* key : {"init_custody", "show_identity", "version", "help"}) {
    ASSERT_TRUE(find(key)) << key;
    EXPECT_EQ(find(key)->kind, config::Setting::Kind::toggle) << key;
    EXPECT_TRUE(find(key)->variable.empty()) << key;
  }
  EXPECT_EQ(find("init_custody")->flag, "--init-custody");
}

class NoEnvironment final : public config::Environment {
 public:
  std::optional<std::string> get(const std::string&) const override { return std::nullopt; }
};

// A program's Relaxation (0.15.0): one toggle under tls.relaxations, named by the stack's rule,
// accepted by default and refused when set.
TEST(NodeProgram, ARelaxationIsAcceptedUnlessItsSettingRefusesIt) {
  config::Reader reader;
  NoEnvironment none;
  reader.environment = &none;
  add_relaxation_setting(reader, "LUGH", "aws.route53", "an RSA chain");
  ASSERT_EQ(reader.settings.size(), 1u);
  EXPECT_EQ(reader.settings[0].key, "tls.relaxations.aws.route53.refuse");
  EXPECT_EQ(reader.settings[0].kind, config::Setting::Kind::toggle);
  EXPECT_EQ(reader.settings[0].flag, "--tls-relaxations-aws-route53-refuse");
  EXPECT_EQ(reader.settings[0].variable, "LUGH_TLS_RELAXATIONS_AWS_ROUTE53_REFUSE");
  const auto accepted = relaxation_setting(reader.read({}), "aws.route53", "an RSA chain");
  EXPECT_EQ(accepted.name, "aws.route53");
  EXPECT_EQ(accepted.allows, "an RSA chain");
  EXPECT_FALSE(accepted.refuse);
  EXPECT_TRUE(relaxation_setting(reader.read({"--tls-relaxations-aws-route53-refuse=yes"}), "aws.route53", "an RSA chain").refuse);
}

// A listener's settings, named alike in every program: the address and port, the certificate and
// key with the client bundle, and the 0.16.0 classical pair. Each pair is given whole, and the
// bundle and the classical pair only with the certificate.
TEST(NodeProgram, AListenersSettingsAreReadAsPairs) {
  config::Reader reader;
  NoEnvironment none;
  reader.environment = &none;
  add_listener_settings(reader, "LUGH", "https", 443);
  const auto read = [&](std::vector<std::string> args) { return listener_settings(reader.read(args), "https", 443); };
  const auto bare = read({});
  EXPECT_EQ(bare.address, "");
  EXPECT_EQ(bare.port, 443);
  EXPECT_FALSE(bare.tls);
  const auto full = read({"--https-listen-address=127.0.0.1", "--https-listen-port=8443", "--https-tls-certificate=a.crt", "--https-tls-key=a.key",
                          "--https-tls-ca=ca.pem", "--https-tls-classical-certificate=b.crt", "--https-tls-classical-key=b.key"});
  EXPECT_EQ(full.address, "127.0.0.1");
  EXPECT_EQ(full.port, 8443);
  ASSERT_TRUE(full.tls);
  EXPECT_EQ(full.tls->chain, "a.crt");
  EXPECT_EQ(full.tls->key, "a.key");
  EXPECT_EQ(full.tls->client_ca, "ca.pem");
  EXPECT_EQ(full.tls->classical_chain, "b.crt");
  EXPECT_EQ(full.tls->classical_key, "b.key");
  const auto single = read({"--https-tls-certificate=a.crt", "--https-tls-key=a.key"});
  ASSERT_TRUE(single.tls);
  EXPECT_TRUE(single.tls->client_ca.empty());
  EXPECT_TRUE(single.tls->classical_chain.empty());
  EXPECT_TRUE(single.tls->classical_key.empty());
  const auto refused = [&](std::vector<std::string> args, const std::string& key) {
    try {
      read(std::move(args));
      ADD_FAILURE() << "read, though " << key << " should have been refused";
    } catch (const config::ConfigError& error) {
      EXPECT_NE(std::string(error.what()).find(key), std::string::npos) << error.what();
    }
  };
  refused({"--https-tls-certificate=a.crt"}, "https.tls.certificate");
  refused({"--https-tls-key=a.key"}, "https.tls.key");
  refused({"--https-tls-ca=ca.pem"}, "https.tls.ca");
  refused({"--https-tls-certificate=a.crt", "--https-tls-key=a.key", "--https-tls-classical-certificate=b.crt"}, "https.tls.classical_certificate");
  refused({"--https-tls-certificate=a.crt", "--https-tls-key=a.key", "--https-tls-classical-key=b.key"}, "https.tls.classical_key");
  refused({"--https-tls-classical-certificate=b.crt", "--https-tls-classical-key=b.key"}, "https.tls.classical_certificate");
  refused({"--https-listen-port=65536"}, "https.listen.port");
}

}  // namespace
}  // namespace dannan::supervise
