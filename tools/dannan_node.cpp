//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-node: a Dannan node with nothing above it but an echo, for the
// two-process test and the compose test bed. It hosts two user types,
// echo on the CONTROL lane (1024) and echo on the DATA lane (1025), each
// answering with its payload, and reports what it sees as one JSON object
// per line on stdout:
//
//   {"event":"listening","id":"...","port":N}
//   {"event":"status","self":{...},"peers":[{...}]}    every --status-ms
//   {"event":"stopped"}
//
// With --echo-ms, it calls echo on every active peer on both lanes each
// interval and reports each result in the next status line. It runs for
// --seconds (0: until SIGTERM or SIGINT).
//
//   dannan-node --cluster-key FILE --cluster-state DIR [--cluster-listen-port N]
//               [--cluster-listen-address ADDR] [--cluster-listen-advertise HOST]
//               [--cluster-bootstrap HOST:PORT]... [--cluster-listen-inbound yes|no|auto]
//               [--cluster-relay] [--cluster-name NAME] [--cluster-domain NAME]
//               [--cluster-heartbeat-ms N] [--cluster-reprobe-ms N] [--cluster-punch-ms N]
//               [--cluster-path-class public|punchable|relay_only] [--status-ms N]
//               [--echo-ms N] [--echo-deadline-ms N] [--io-threads N] [--seconds N] [CUSTODY]
//               [--cluster-identity-ca FILE --cluster-identity-certificate FILE
//                [--cluster-identity-no-cluster-key]] [--cluster-identity-revocations FILE]
//   dannan-node --cluster-state DIR --init-custody CUSTODY
//   dannan-node --cluster-state DIR --show-identity CUSTODY
//
// Certificates: --init-custody makes the node's key custody (under a
// credential, printing the new root, hex, for `systemd-creds encrypt`); --show-identity
// prints its node id and public key as JSON, for `dannan-ca issue`; the identity settings run
// it on the certificate dannan-ca issued, no_cluster_key by certificate alone. CUSTODY is
// --cluster-custody-passphrase-env VAR or --cluster-custody-credential NAME
// [--cluster-custody-credentials-dir DIR]. The revocations file is applied at start and
// passed on.
//
// The cluster.* settings are every node binary's (dannan/config/node_settings.h). Every one can
// also come from a YAML file (--config FILE, -c FILE, or $DANNAN_CONFIG), secrets.yaml beside
// it, or a DANNAN_ variable, the flags winning: `--cluster-listen-port 7437` is
// `cluster: {listen: {port: 7437}}` and DANNAN_CLUSTER_LISTEN_PORT (docs/config.md).

#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/config/node_settings.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/supervise/run_io.h"

namespace {

using namespace dannan;
using namespace std::chrono_literals;
namespace asio = boost::asio;

constexpr net::MessageType echo_control = net::message_type("tools/echo_control");
constexpr net::MessageType echo_data = net::message_type("tools/echo_data");

std::atomic<bool> stopping{false};
std::mutex output;

void say(const std::string& line) {
  std::lock_guard lock(output);
  std::cout << line << std::endl;
}

std::string quoted(const std::string& text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      char escaped[8];
      std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
      out += escaped;
    } else {
      out += c;
    }
  }
  return out + "\"";
}

// dannan-node's own settings, beside the node settings every node binary shares
// (dannan/config/node_settings.h, all under cluster.*).
struct Options {
  config::Settings settings;
  NodeConfig node;
  std::chrono::milliseconds status{1000};
  std::chrono::milliseconds echo{0};
  // How long one echo waits for its answer.
  std::chrono::milliseconds echo_deadline{5000};
  // The io threads.
  int io_threads = 4;
  int seconds = 0;
  bool init_custody = false;
  bool show_identity = false;
};

// Every setting, its flag and its variable by docs/config.md's rule (DANNAN_ and the key in
// capitals), read through the stack's one reader: defaults, the file (--config,
// $DANNAN_CONFIG), secrets.yaml beside it, the environment, then the flags.
config::Reader reader(const config::Environment& environment) {
  using Kind = config::Setting::Kind;
  config::Reader out;
  out.environment = &environment;
  config::add_node_settings(out, "DANNAN");
  const auto add = [&](std::string key, Kind kind, std::string what) {
    std::string flag = "--";
    std::string variable = "DANNAN_";
    for (const char c : key) {
      flag += c == '_' ? '-' : c;
      variable += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    out.settings.push_back({std::move(key), kind, std::move(flag), std::move(variable), std::move(what)});
  };
  add("status_ms", Kind::value, "milliseconds between status lines");
  add("echo_ms", Kind::value, "milliseconds between echoes to every peer");
  add("echo_deadline_ms", Kind::value, "milliseconds one echo waits for its answer (5000)");
  add("io_threads", Kind::value, "io threads (4)");
  add("seconds", Kind::value, "seconds to run");
  add("init_custody", Kind::toggle, "make the custody and exit");
  add("show_identity", Kind::toggle, "print the identity and exit");
  out.config_variable = "DANNAN_CONFIG";
  return out;
}

Options parse(int argc, char** argv, const config::Environment& environment, const config::ClusterKeyReader& read_key) {
  Options out;
  out.settings = reader(environment).read(std::vector<std::string>(argv + 1, argv + argc));
  const auto& settings = out.settings;
  if (!settings.positional.empty()) throw std::runtime_error("unexpected argument " + settings.positional.front());
  for (const auto& warning : settings.warnings) std::cerr << "dannan-node: " << warning << "\n";
  out.node = config::node_config(settings, environment, read_key);
  if (const auto status = settings.number("status_ms", 1, 86400000)) out.status = std::chrono::milliseconds(*status);
  if (const auto echo = settings.number("echo_ms", 0, 86400000)) out.echo = std::chrono::milliseconds(*echo);
  if (const auto deadline = settings.number("echo_deadline_ms", 1, 86400000)) out.echo_deadline = std::chrono::milliseconds(*deadline);
  if (const auto threads = settings.number("io_threads", 1, 1024)) out.io_threads = static_cast<int>(*threads);
  // A test bed's node: telemetry as often as it beats, unless it is given.
  if (!settings.find("cluster.telemetry_ms")) out.node.telemetry_interval = out.node.heartbeat;
  out.seconds = static_cast<int>(settings.number("seconds", 0, 31536000).value_or(0));
  out.init_custody = settings.toggle("init_custody").value_or(false);
  out.show_identity = settings.toggle("show_identity").value_or(false);
  // dannan-node's own rules: a state always; a key unless it runs by certificate alone.
  if (out.node.state_path.empty()) throw std::runtime_error("--cluster-state is required");
  if (out.init_custody || out.show_identity) {
    if (!out.node.custody) throw std::runtime_error("the custody's source: --cluster-custody-passphrase-env VAR or --cluster-custody-credential NAME");
    return out;
  }
  if (!settings.find("cluster.key") && !(out.node.certificate && !out.node.use_cluster_key))
    throw std::runtime_error("--cluster-key is required, unless the node runs by certificate alone (--cluster-identity-no-cluster-key)");
  return out;
}

// Each peer's last echo, by lane.
struct EchoResults {
  std::mutex mutex;
  std::map<identity::NodeId, std::map<std::string, std::string>> by_peer;
};

void echo_everyone(Node& node, EchoResults& results, std::chrono::milliseconds deadline) {
  for (const auto& peer : node.context().nodes().active()) {
    if (peer.id == node.context().identity().id()) continue;
    for (const auto data : {false, true}) {
      const std::string lane = data ? "data" : "control";
      auto payload = net::Bytes{'e', 'c', 'h', 'o'};
      const auto outcome = node.context().routes().call_and_wait(peer, data ? echo_data : echo_control, std::move(payload),
                                                                 data ? sched::FrameType::foreground : sched::FrameType::control, deadline);
      std::string verdict;
      if (!outcome.reply)
        verdict = "failed: " + outcome.failure;
      else if (const auto refusal = net::refusal_of(*outcome.reply))
        verdict = "refused: " + refusal->message;
      else
        verdict = outcome.reply->payload == net::Bytes{'e', 'c', 'h', 'o'} ? "ok" : "wrong payload";
      std::lock_guard lock(results.mutex);
      results.by_peer[peer.id][lane] = verdict;
    }
  }
}

std::string record_json(const membership::NodeRecord& record) {
  std::ostringstream out;
  out << "{\"id\":" << quoted(identity::to_string(record.id)) << ",\"host\":" << quoted(record.host) << ",\"port\":" << record.port
      << ",\"domain\":" << quoted(record.failure_domain) << ",\"inbound\":" << (record.inbound_capable() ? "true" : "false")
      << ",\"relay\":" << (record.relays() ? "true" : "false") << ",\"path_class\":" << quoted(membership::path_class_name(record.path_class))
      << ",\"candidates\":[";
  for (size_t i = 0; i < record.candidates.size(); ++i) {
    const auto& candidate = record.candidates[i];
    out << (i ? "," : "") << "{\"host\":" << quoted(candidate.host) << ",\"port\":" << candidate.port
        << ",\"confirmed\":" << (candidate.confirmed ? "true" : "false") << "}";
  }
  out << "]}";
  return out.str();
}

std::string status_json(Node& node, EchoResults& results) {
  const auto self = node.context().nodes().self();
  std::ostringstream out;
  out << "{\"event\":\"status\",\"self\":" << record_json(self) << ",\"peers\":[";
  bool first = true;
  std::lock_guard lock(results.mutex);
  for (const auto& peer : node.context().nodes().active()) {
    if (peer.id == self.id) continue;
    out << (first ? "" : ",") << "{\"record\":" << record_json(peer)
        << ",\"direct\":" << (node.context().nodes().directly_reachable(peer.id) ? "true" : "false");
    if (const auto latency = node.context().nodes().latency(peer.id)) out << ",\"latency_ms\":" << latency->count();
    out << ",\"path\":{";
    for (const auto lane : {net::Lane::control, net::Lane::data}) {
      const auto path = node.context().nodes().path(peer.id, lane);
      out << (lane == net::Lane::control ? "" : ",") << quoted(net::lane_name(lane)) << ":" << quoted(path ? net::purpose_name(*path) : "none");
    }
    out << "}";
    out << ",\"echo\":{";
    if (const auto found = results.by_peer.find(peer.id); found != results.by_peer.end()) {
      bool first_lane = true;
      for (const auto& [lane, verdict] : found->second) {
        out << (first_lane ? "" : ",") << quoted(lane) << ":" << quoted(verdict);
        first_lane = false;
      }
    }
    out << "}}";
    first = false;
  }
  out << "]";
  const auto paths = node.diagnostics().paths;
  out << ",\"level0\":{\"punches_tried\":" << paths.punches_tried << ",\"punches_made\":" << paths.punches_made << ",\"relays_tried\":" << paths.relays_tried
      << ",\"relays_made\":" << paths.relays_made << ",\"punches_brokered\":" << paths.punches_brokered << ",\"circuits_relayed\":" << paths.circuits_relayed
      << ",\"relayed_bytes\":" << paths.relayed_bytes << ",\"circuits\":" << paths.circuits.size() << "}}";
  return out.str();
}

}  // namespace

int main(int argc, char** argv) {
  // The root: the cluster key v2 under Dannan's suite (SHA-384, HKDF-SHA384).
  // Node keys are ML-DSA-65, as the CA's.
  const crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  const contract::SteadyTimeSource steady;
  const contract::BootTimeSource boot;
  const contract::SystemWallClock wall;
  storage::PosixFileSystem files;
  const config::ProcessEnvironment environment;
  status::ConsoleSink log(wall);
  Options options;
  try {
    const crypto::openssl::EvpHash hash(crypto::algorithm::sha384);
    const auto kdf = std::make_shared<const crypto::openssl::EvpHkdf>(crypto::algorithm::sha384);
    options = parse(argc, argv, environment,
                    [&](const std::filesystem::path& path) { return identity::load_cluster_key(files, path, hash, kdf, identity::cluster_key_v2); });
  } catch (const std::exception& error) {
    std::cerr << "dannan-node: " << error.what() << "\n";
    return 2;
  }
  if (options.init_custody || options.show_identity) {
    try {
      const auto& state = options.node.state_path;
      if (options.init_custody) {
        // The root of a new credential goes to stdout and nowhere else.
        auto [custody, root] = identity::KeyCustody::create_and_open(files, state, *options.node.custody, suite);
        (void)custody;
        if (root) std::printf("%s\n", identity::hex(root->reveal()).c_str());
        return 0;
      }
      const auto custody = identity::KeyCustody::open(files, state, *options.node.custody, suite);
      std::printf("{\"id\":\"%s\",\"public_key\":\"%s\"}\n", identity::to_string(identity::load_or_create_node_id(state, files, suite.entropy)).c_str(),
                  identity::hex(custody.public_key()).c_str());
      return 0;
    } catch (const std::exception& error) {
      std::cerr << "dannan-node: " << error.what() << "\n";
      return 1;
    }
  }
  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, [](int) { stopping = true; });
  signal(SIGINT, [](int) { stopping = true; });

  asio::io_context io;
  auto work = asio::make_work_guard(io);
  std::vector<std::thread> threads;
  // An exception escaping a handler ends the process, as it would anyway, but says why first.
  const supervise::Escape escape{status::ScopedLogger(std::shared_ptr<status::LogSink>(&log, [](status::LogSink*) {}), "dannan-node"),
                                 {},
                                 [](std::string_view line) {
                                   const std::string text = std::string(line) + "\n";
                                   (void)!::write(STDERR_FILENO, text.data(), text.size());
                                 },
                                 [] { std::terminate(); }};
  for (int i = 0; i < options.io_threads; ++i) threads.emplace_back([&] { supervise::run_io(io, escape); });

  // Ended before the node goes out of scope: a stopped node is destroyed only after its io has stopped (Node's contract).
  const std::function<void()> end_threads = [&] {
    work.reset();
    io.stop();
    for (auto& thread : threads)
      if (thread.joinable()) thread.join();
  };
  int status = 0;
  try {
    auto config = options.node;
    config.version = "dannan-node";
    const Ports ports{steady, wall, environment, files, log, suite, boot};
    Node node(io, ports, config);
    // Runs before the node is destroyed, on every way out: the node stops while its io runs, then the io ends.
    const struct Ending {
      Node& node;
      const std::function<void()>& end;
      ~Ending() {
        node.stop();
        end();
      }
    } ending{node, end_threads};
    const auto answer = [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
      return net::Handled::processed({net::message::ok, request.payload, {}});
    };
    node.context().routes().add({"tools/echo_control", net::Lanes::control, net::Frames::any, false}, answer);
    node.context().routes().add({"tools/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
    node.start();
    for (const auto& revocation : config::node_revocations(options.settings)) node.context().identity().revoke(revocation);
    say("{\"event\":\"listening\",\"id\":" + quoted(identity::to_string(node.context().identity().id())) + ",\"port\":" + std::to_string(node.port()) + "}");

    EchoResults results;
    std::jthread echoes;
    if (options.echo.count() > 0) {
      echoes = std::jthread([&](std::stop_token stop) {
        while (!stop.stop_requested() && !stopping) {
          echo_everyone(node, results, options.echo_deadline);
          for (auto waited = 0ms; waited < options.echo && !stop.stop_requested() && !stopping; waited += 50ms) std::this_thread::sleep_for(50ms);
        }
      });
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(options.seconds);
    auto next_status = std::chrono::steady_clock::now();
    while (!stopping && (options.seconds == 0 || std::chrono::steady_clock::now() < until)) {
      if (std::chrono::steady_clock::now() >= next_status) {
        say(status_json(node, results));
        next_status += options.status;
      }
      std::this_thread::sleep_for(50ms);
    }
    if (echoes.joinable()) {
      echoes.request_stop();
      echoes.join();
    }
  } catch (const std::exception& error) {
    std::cerr << "dannan-node: " << error.what() << "\n";
    status = 1;
  }
  end_threads();
  say("{\"event\":\"stopped\"}");
  return status;
}
