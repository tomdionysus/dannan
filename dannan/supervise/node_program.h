//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/io_context.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "dannan/config/config.h"
#include "dannan/contract/completion.h"
#include "dannan/json/json.h"
#include "dannan/listen/certificates.h"
#include "dannan/node.h"

// A node binary's main, as a library call (TODO/2026-11-23-node-program.md, item 14; agreed with
// Lugh, Mimir, Kvasir and Louhi): one reader for the node settings and the program's own, io
// threads, the node, signals that drain and stop it, reload on SIGHUP, line output, and the exit
// codes the stack shares. A program's main is this and its hosted root.
namespace dannan::supervise {

class Program;

struct ProgramSpec {
  // "lugh-node": messages, --version, the log scope.
  std::string name;
  // "LUGH": LUGH_<KEY> variables, and LUGH_CONFIG naming the file.
  std::string prefix;
  // Its own version: what --version prints, and NodeConfig::version.
  std::string version;
  // Read when no file is named and it exists (/etc/louhi/config.yaml); empty: none.
  std::string default_config;
  // The program's own settings, added to the reader beside cluster.*, log.* and node.*.
  std::function<void(config::Reader&)> settings;
  // Its rules over what was read, after Dannan's: it may set the key and state itself (a throwaway
  // cluster of one). Throw std::runtime_error (or config::ConfigError) to refuse: exit 2.
  std::function<void(const config::Settings&, NodeConfig&)> configure;
  // One-shot work after the read and configure, before any node is built (--retire, --init-state):
  // an exit code ends the program there; nothing goes on to start the node.
  std::function<std::optional<int>(const config::Settings&, NodeConfig&)> before_start;
  // Command words (`lugh-node init`, `kvasir-node hash-password`), run with the settings read and
  // before any node starts; their result is the exit code. A positional word not named here
  // exits 2.
  std::map<std::string, std::function<int(const config::Settings&)>> commands;
  // Called on the built node before it starts: where a hosted system registers its message types,
  // before the routes freeze.
  std::function<void(Node&)> prepare;
};

// What the hosted root is given once its node has started. Every member is thread-safe.
class Program {
 public:
  virtual ~Program() = default;
  // The helper's io context: a second listener runs on it.
  virtual boost::asio::io_context& io() = 0;
  virtual Node& node() = 0;
  virtual Context& context() = 0;
  virtual const config::Settings& settings() const = 0;
  virtual status::ScopedLogger logger(std::string scope) const = 0;
  // One JSON object per line on stdout, whole lines from any thread.
  virtual void say(const json::object& event) = 0;
  // A step the drain waits for, given the drain's deadline: it calls `done` once its work has
  // ended (Kvasir's open transactions, Lugh's sessions). Posted to the io context, in the order
  // added; a step that has not called done by the deadline is left, and the stop goes on.
  virtual void on_drain(std::function<void(contract::Deadline, std::function<void()> done)> step) = 0;
  // After the drain, before the node stops (Kvasir's rollback, Lugh's pools), in the order added.
  virtual void on_stop(std::function<void()> step) = 0;
  // After the node has stopped, last (Mimir's temporary state removed).
  virtual void on_exit(std::function<void()> step) = 0;
  // On SIGHUP, posted to the io context (Lugh: a certificate renewal reloads every listener's
  // pairs without a restart). SIGHUP never stops the program.
  virtual void on_reload(std::function<void()> step) = 0;
  // Fields added to each `node.status` line, when node.status_ms is set.
  virtual void on_status(std::function<void(json::object&)> step) = 0;
  // Begins the drain a first signal begins (Mimir's SHUTDOWN, --seconds). Posted; waits on nothing.
  virtual void stop() = 0;
};

// Parses `argv` through one reader (defaults, the file, secrets.yaml beside it, the environment,
// the flags), then:
//   --help lists every setting, exit 0; --version prints "<name> <version> (dannan x.y.z)", exit 0;
//   a command word runs its command; --init-custody and --show-identity do what dannan-node's did;
//   otherwise configure, before_start, then io threads (node.io_threads), the node, prepare,
//   start, and `host`, running until SIGTERM, SIGINT, Program::stop() or node.seconds.
// The first stop drains: readiness.drain(true), every on_drain step within node.drain_ms, then
// on_stop, node.stop(), on_exit, exit 0. A second signal stops at once, exit 1. A setting that
// cannot be used exits 2, a failure to start 1, each with one line on stderr. The helper prints
// nothing on stdout but `{"event":"node.status",...}` lines when node.status_ms is set.
int run_node_program(int argc, char** argv, ProgramSpec spec, std::function<void(Program&)> host);

// A listener's settings, under `name`: name.listen.address, .port (default `default_port`),
// name.tls.certificate, .key and .ca (each optional), with flags and variables under `prefix`.
void add_listener_settings(config::Reader& reader, const std::string& prefix, const std::string& name, uint16_t default_port);
struct ListenerSettings {
  std::string address;
  uint16_t port = 0;
  // Set when a certificate and its key are both given; the ca alone is refused.
  std::optional<listen::CertificatePaths> tls;
};
// Throws config::ConfigError for a port out of range, or a key without its certificate.
ListenerSettings listener_settings(const config::Settings& settings, const std::string& name, uint16_t default_port);

}  // namespace dannan::supervise
