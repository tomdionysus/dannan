//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node binary made of the node-program helper alone (item 14), for its tests: each hook says
// what it did as a line on stdout, so a test reads the order things happened in.
//
//   probe.drain_ms   how long its drain step takes before it calls done; "never": it does not;
//                    "late": it calls done after the helper has returned, then says probe.late
//   probe.before     "exit3": before_start ends the program with 3
//   command "hello"  prints hello and exits 7
//   probe.signals    "swapped": SIGHUP stops, SIGUSR1 reloads, a second stop is ignored, SIGPIPE
//                    is left at its default (read from argv before the helper runs: the spec's)
//   probe.exits      "own": a drain that finishes exits 5, one left at its deadline 6, a second
//                    signal 7 (read from argv as probe.signals is)
//   probe.holds      "route": prepare adds a route and keeps an object that unbinds it when it goes,
//                    as a host's store built on the node's Context does; unprepare and on_stop
//                    drop it, and unprepare says probe.unprepared (read from argv as probe.signals is)
//   --init-custody   custody_created says probe.custody with the node id it was given
//   probe.custody    "throw": custody_created then throws

#include <csignal>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/node_id.h"
#include "dannan/supervise/node_program.h"

namespace {
// The drain step's done, kept past the helper's return by --probe-drain-ms late.
std::function<void()> late_done;

// What a host makes in prepare on the node's Context: a route with its handler, unbound when this goes. It must
// go while the node exists.
struct Held {
  Held(dannan::Context& on, dannan::net::MessageType bound) : context(on), type(bound) {}
  ~Held() { context.routes().unbind(type); }
  Held(const Held&) = delete;
  Held& operator=(const Held&) = delete;
  dannan::Context& context;
  dannan::net::MessageType type;
};
}  // namespace

int main(int argc, char** argv) {
  using namespace dannan;
  supervise::ProgramSpec spec;
  spec.name = "probe-node";
  spec.prefix = "PROBE";
  spec.version = "9.9.9";
  // Main's, as a host's own root is: it outlives the helper's node unless a step drops it.
  std::unique_ptr<Held> held;
  bool holds = false;
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string(argv[i]) == "--probe-holds" && std::string(argv[i + 1]) == "route") holds = true;
    if (std::string(argv[i]) == "--probe-signals" && std::string(argv[i + 1]) == "swapped") {
      spec.stop_signals = {SIGHUP};
      spec.reload_signals = {SIGUSR1};
      spec.second_signal_hard_stop = false;
      spec.ignore_sigpipe = false;
    }
    if (std::string(argv[i]) == "--probe-exits" && std::string(argv[i + 1]) == "own") {
      spec.drained_exit = 5;
      spec.drain_timeout_exit = 6;
      spec.hard_stop_exit = 7;
    }
  }
  spec.settings = [](config::Reader& reader) {
    reader.settings.push_back({"probe.drain_ms", config::Setting::Kind::value, "--probe-drain-ms", "PROBE_PROBE_DRAIN_MS", "ms, or never"});
    reader.settings.push_back({"probe.before", config::Setting::Kind::value, "--probe-before", "", "exit3"});
    reader.settings.push_back({"probe.signals", config::Setting::Kind::value, "--probe-signals", "", "swapped"});
    reader.settings.push_back({"probe.exits", config::Setting::Kind::value, "--probe-exits", "", "own"});
    reader.settings.push_back({"probe.holds", config::Setting::Kind::value, "--probe-holds", "", "route"});
    reader.settings.push_back({"probe.custody", config::Setting::Kind::value, "--probe-custody", "", "throw"});
  };
  spec.before_start = [](const config::Settings& settings, NodeConfig&) -> std::optional<int> {
    if (settings.text("probe.before").value_or("") == "exit3") return 3;
    return std::nullopt;
  };
  spec.commands["hello"] = [](const config::Settings&) {
    std::printf("hello\n");
    return 7;
  };
  spec.prepare = [&held, holds](Node& node) {
    if (holds) {
      const auto type = node.context().routes().add({"probe/held", net::Lanes::control, net::Frames::control_only, false},
                                                    [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                                                      return net::Handled::processed({net::message::ok, request.payload, {}});
                                                    });
      held = std::make_unique<Held>(node.context(), type);
    }
    std::printf("{\"event\":\"probe.prepared\"}\n");
    std::fflush(stdout);
  };
  spec.unprepare = [&held] {
    held.reset();
    std::printf("{\"event\":\"probe.unprepared\"}\n");
    std::fflush(stdout);
  };
  spec.custody_created = [](const config::Settings& settings, const NodeConfig&, const identity::NodeId& id) {
    std::printf("{\"event\":\"probe.custody\",\"id\":\"%s\"}\n", identity::to_string(id).c_str());
    std::fflush(stdout);
    if (settings.text("probe.custody").value_or("") == "throw") throw std::runtime_error("the probe's stores could not be founded");
  };
  const dannan::crypto::openssl::StandardSuite crypto;
  const int code = supervise::run_node_program(argc, argv, crypto.suite(), spec, [&held](supervise::Program& program) {
    const auto drain = program.settings().text("probe.drain_ms").value_or("0");
    const auto said = [&program](const char* event) {
      json::object line;
      line["event"] = event;
      program.say(line);
    };
    program.on_drain([said, drain](contract::Deadline, std::function<void()> done) {
      said("probe.drain");
      if (drain == "never") return;
      if (drain == "late") {
        late_done = done;
        return;
      }
      std::thread([done, ms = std::stoi(drain)] {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        done();
      }).detach();
    });
    program.on_stop([said, &held] {
      held.reset();
      said("probe.stop");
    });
    program.on_exit([said] { said("probe.exit"); });
    program.on_reload([said] { said("probe.reload"); });
    program.on_status([](json::object& line) { line["probe"] = 1; });
    json::object started;
    started["event"] = "probe.started";
    started["port"] = program.node().port();
    program.say(started);
  });
  if (late_done) {
    late_done();
    std::printf("{\"event\":\"probe.late\"}\n");
    std::fflush(stdout);
  }
  return code;
}
