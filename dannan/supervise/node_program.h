//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A node binary's main, as a library call: settings, io threads, the node, signals and the drain.

#include <boost/asio/io_context.hpp>
#include <csignal>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/contract/completion.h"
#include "dannan/crypto/relaxation.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/json/json.h"
#include "dannan/listen/certificates.h"
#include "dannan/node.h"

namespace dannan::supervise {

class Program;

/// What a node binary is (0.12.0; TODO/2026-11-23-node-program.md, agreed with Lugh, Mimir, Kvasir
/// and Louhi). Every hook is optional.
struct DANNAN_API ProgramSpec {
  /// "lugh-node": in messages, --version and the log scope.
  std::string name;
  /// "LUGH": the prefix of every variable (LUGH_CLUSTER_LISTEN_PORT), and LUGH_CONFIG names the file.
  std::string prefix;
  /// Its own version: what --version prints, and NodeConfig::version.
  std::string version;
  /// Read when no file is named and it exists (/etc/louhi/config.yaml); empty: none.
  std::string default_config;
  /// The program's own settings, added to the reader beside cluster.*, log.* and node.*.
  std::function<void(config::Reader&)> settings;
  /// Its rules over what was read, after Dannan's. The helper requires no key or state of its own,
  /// so this may set them itself (a throwaway cluster of one). Throw std::runtime_error (or
  /// config::ConfigError) to refuse: exit 2.
  std::function<void(const config::Settings&, NodeConfig&)> configure;
  /// One-shot work after the read and configure, before any node is built (--retire,
  /// --init-state): an exit code ends the program there, and no node starts.
  std::function<std::optional<int>(const config::Settings&, NodeConfig&)> before_start;
  /// Command words (`lugh-node init`, `kvasir-node hash-password`), run with the settings read and
  /// before any node starts; the result is the exit code. A positional word not named here exits 2.
  std::map<std::string, std::function<int(const config::Settings&)>> commands;
  /// Called on the built node before it starts: where a hosted system registers its message types,
  /// before the routes freeze.
  std::function<void(Node&)> prepare;
  /// Undoes `prepare` when the program then ends before `host` is called (0.16.0): the node could not start
  /// (its port taken, say) or its revocations could not be read. Called once, on run_node_program's thread,
  /// while the Node still exists and before it is destroyed, whenever `prepare` has returned and `host` is never
  /// called; never otherwise. What a host made in `prepare` on node.context() and holds itself is dropped here,
  /// as it is in an on_stop step when the node did start: nothing built on a Context may outlive it. An
  /// exception it throws is said on stderr and goes no further.
  std::function<void()> unprepare;
  /// The signals that drain the node and stop it, and those that reload (0.13.0: the program's to
  /// choose; a signal in neither is left as it was). Empty: none caught.
  std::vector<int> stop_signals{SIGINT, SIGTERM};
  /// The signals that reload.
  std::vector<int> reload_signals{SIGHUP};
  /// Whether a stop signal during the drain ends it at once, exit 1; false: it is ignored.
  bool second_signal_hard_stop = true;
  /// Whether SIGPIPE is ignored, so a write to a closed socket or pipe fails rather than kills.
  bool ignore_sigpipe = true;
  /// The exit codes (0.13.0, the audit: fixed before): a drain every step finished, a drain left at
  /// node.drain_ms, and a second signal's stop.
  int drained_exit = 0;
  /// A drain left at its deadline.
  int drain_timeout_exit = 0;
  /// A second signal's stop.
  int hard_stop_exit = 1;
  /// Called once when `--init-custody` has made the node's key custody (0.16.0, Manannan's ask), with the node id
  /// it now has, after a credential's root is printed and before the program exits: where a host founds its stores
  /// (fresh=true), since by the first start the id already exists. Never called otherwise (`--show-identity`,
  /// a start). An exception it throws refuses: exit 1, the custody and its printed root kept.
  std::function<void(const config::Settings&, const NodeConfig&, const identity::NodeId&)> custody_created;
};

/// What the hosted root is given once its node has started. Every member is thread-safe.
class DANNAN_API Program {
 public:
  virtual ~Program() = default;
  /// The helper's io context: a second listener (HTTPS, MySQL, RESP) runs on it.
  virtual boost::asio::io_context& io() = 0;
  /// The node, started.
  virtual Node& node() = 0;
  /// The node's Context.
  virtual Context& context() = 0;
  /// Every setting read, the program's own included.
  virtual const config::Settings& settings() const = 0;
  /// A logger on the program's sink (log.level, log.format) under `scope`.
  virtual status::ScopedLogger logger(std::string scope) const = 0;
  /// Writes one JSON object as one line on stdout: whole lines from any thread. Every line but the
  /// helper's node.status is the program's own (Mimir's listening, founded, stopped).
  virtual void say(const json::object& event) = 0;
  /// A step the drain waits for, given the drain's deadline: it calls `done` once its work has
  /// ended (Kvasir's open transactions, Lugh's sessions). Posted to the io context, in the order
  /// added. A step that has not called done by node.drain_ms is left, and the stop goes on. done
  /// may be called from any thread at any time; once the drain is over, it does nothing.
  virtual void on_drain(std::function<void(contract::Deadline, std::function<void()> done)> step) = 0;
  /// After the drain, before the node stops (Kvasir's rollback, Lugh's pools), in the order added.
  virtual void on_stop(std::function<void()> step) = 0;
  /// After the node has stopped, last (Mimir's temporary state removed), in the order added.
  virtual void on_exit(std::function<void()> step) = 0;
  /// On SIGHUP, posted to the io context (Lugh: a certificate renewal reloads every listener's
  /// pairs without a restart). SIGHUP never stops the program.
  virtual void on_reload(std::function<void()> step) = 0;
  /// Adds fields to each node.status line, when node.status_ms is set (Louhi's tasks and passes).
  virtual void on_status(std::function<void(json::object&)> step) = 0;
  /// Begins the drain a first signal begins (Mimir's SHUTDOWN). Posted; waits on nothing.
  virtual void stop() = 0;
};

/// Declares every setting run_node_program reads besides the program's own, under `prefix`: the
/// node settings (config::add_node_settings), log.level and log.format, node.io_threads,
/// node.drain_ms, node.status_ms and node.seconds, and the toggles init_custody, show_identity,
/// version and help. The helper calls it itself; a binary's tests call it to declare exactly what
/// the helper reads (Lugh's ask, 0.13.0).
DANNAN_API void add_program_settings(config::Reader& reader, const std::string& prefix);

/// Runs a node binary.
///
/// Parses `argv` through one reader: defaults, the file (--config, -c, PREFIX_CONFIG or the
/// default), secrets.yaml beside it, the environment, then the flags. Then:
///   - `--help` lists every setting, exit 0; `--version` prints "<name> <version> (dannan x.y.z)",
///     exit 0;
///   - a command word runs its command;
///   - `--init-custody` makes the node's key custody and prints its root; `--show-identity` prints
///     the node's id and public key; each exits;
///   - otherwise configure, before_start, then io threads (node.io_threads), the node, prepare,
///     start, the revocations file applied, and `host`, running until a stop signal (SIGTERM,
///     SIGINT by default), Program::stop() or node.seconds.
///
/// The first stop drains: readiness.drain(true), every on_drain step within node.drain_ms, then
/// on_stop, the node's stop, on_exit, exit 0. A second signal stops at once, exit 1, unless
/// ProgramSpec::second_signal_hard_stop is false. A reload signal (SIGHUP by default) runs the
/// on_reload steps. A setting that cannot be used exits 2, a failure to start 1, each with one
/// line on stderr; a failure to start after `prepare` has returned calls ProgramSpec::unprepare first, while
/// the node still exists. The helper prints nothing on stdout but `{"event":"node.status",...}` lines,
/// when node.status_ms is set.
///
/// Its settings beside the program's: cluster.* (config::add_node_settings), log.level,
/// log.format, node.io_threads, node.drain_ms, node.status_ms and node.seconds.
///
/// @code
/// int main(int argc, char** argv) {
///   dannan::supervise::ProgramSpec spec;
///   spec.name = "lugh-node";
///   spec.prefix = "LUGH";
///   spec.version = "0.7.0";
///   spec.settings = [](dannan::config::Reader& reader) {
///     dannan::supervise::add_listener_settings(reader, "LUGH", "https", 443);
///     dannan::supervise::add_relaxation_setting(reader, "LUGH", "browser.certificate", "an ECDSA certificate for browsers");
///   };
///   const dannan::crypto::openssl::StandardSuite crypto;
///   return dannan::supervise::run_node_program(argc, argv, crypto.suite(), spec, [&](dannan::supervise::Program& program) {
///     auto https = dannan::supervise::listener_settings(program.settings(), "https", 443);
///     dannan::listen::TlsTuning tuning;  // the Suite's lists are required (0.15.0)
///     tuning.groups = crypto.suite().tls.groups;
///     tuning.signature_algorithms = crypto.suite().tls.signature_algorithms;
///     tuning.classical.logger.emplace(program.logger("tls"));
///     tuning.classical.certificate = dannan::supervise::relaxation_setting(program.settings(), "browser.certificate",
///                                                                          "an ECDSA certificate for browsers");
///     // build the hosted root on program.context() and its listener on program.io()
///     program.on_drain([](auto deadline, auto done) { /* finish open sessions */ done(); });
///   });
/// }
/// @endcode
/// The node signs, seals and derives through `suite` (the binary's root makes it); the program
/// builds the node's other ports (the clocks, the disk, the log sink) and outlives the node.
/// @return the process's exit code.
DANNAN_API int run_node_program(int argc, char** argv, const crypto::Suite& suite, ProgramSpec spec, std::function<void(Program&)> host);

/// Adds a listener's settings under `name`, so each program names its listeners alike:
/// name.listen.address, name.listen.port, name.tls.certificate, name.tls.key, name.tls.ca, and
/// name.tls.classical_certificate and name.tls.classical_key (listen::CertificatePaths' ECDSA pair,
/// 0.16.0), with their flags and variables under `prefix`.
/// @param default_port the port when none is given, as listener_settings() is told too.
DANNAN_API void add_listener_settings(config::Reader& reader, const std::string& prefix, const std::string& name, uint16_t default_port);

/// A listener's settings, as read.
struct DANNAN_API ListenerSettings {
  /// The address to listen on; empty: the listener's own default.
  std::string address;
  /// The port.
  uint16_t port = 0;
  /// The certificate paths, set when a certificate and its key are both given; the ca is the
  /// client bundle, optional (MySQL client certificates are optional, Kvasir).
  std::optional<listen::CertificatePaths> tls;
};
/// Reads a listener's settings under `name`.
/// @throws config::ConfigError for a port out of range, a certificate without its key or a key
///   without its certificate (either pair), or a ca or classical pair without the certificate.
DANNAN_API ListenerSettings listener_settings(const config::Settings& settings, const std::string& name, uint16_t default_port);

/// Adds the toggle that refuses one of the program's Relaxations (0.15.0, the maintainer: "there
/// shall be config to reject it"): `refuse` in the section tls.relaxations, under `name`; default no,
/// with its flag and variable under `prefix`. `allows` is what the case lets through, for --help.
DANNAN_API void add_relaxation_setting(config::Reader& reader, const std::string& prefix, const std::string& name, const std::string& allows);
/// The Relaxation as read: `name` and `allows` as given, refused when its toggle says so.
DANNAN_API crypto::Relaxation relaxation_setting(const config::Settings& settings, const std::string& name, const std::string& allows);

}  // namespace dannan::supervise
