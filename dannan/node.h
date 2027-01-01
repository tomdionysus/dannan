//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "dannan/agree/file_store.h"
#include "dannan/agree/registers.h"
#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_log.h"
#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/declaring.h"
#include "dannan/cluster/found_act.h"
#include "dannan/cluster/join.h"
#include "dannan/cluster/join_act.h"
#include "dannan/cluster/leaving.h"
#include "dannan/cluster/operator_desk.h"
#include "dannan/cluster/silence.h"
#include "dannan/context.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/http/server.h"
#include "dannan/identity/node_identity.h"
#include "dannan/identity/sealed_counters.h"
#include "dannan/listen/listener.h"
#include "dannan/membership/agreed_roster.h"
#include "dannan/membership/clock_offsets.h"
#include "dannan/membership/membership.h"
#include "dannan/net/client.h"
#include "dannan/net/server.h"
#include "dannan/net/transport.h"
#include "dannan/placement/roster_driver.h"
#include "dannan/placement/roster_keeper.h"
#include "dannan/placement/served_gate.h"
#include "dannan/ports.h"
#include "dannan/reach/connectivity.h"
#include "dannan/reach/dial_back.h"
#include "dannan/reach/inbound.h"
#include "dannan/reach/paths.h"
#include "dannan/sched/memory_limit.h"
#include "dannan/sched/work.h"
#include "dannan/status/observation.h"
#include "dannan/status/readiness.h"
#include "dannan/status/telemetry.h"
#include "dannan/status/thread_cpu.h"
#include "dannan/supervise/supervised.h"

/// @file
/// Dannan's node and its configuration.

namespace dannan {

/// Everything a Node is built with. Every field has a working default but the state path and a key
/// (or a certificate); config::node_config() makes one from the shared cluster.* settings.
struct DANNAN_API NodeConfig {
  /// The node's state directory: the lock, the node id, the roster, telemetry, the inbound answer.
  std::filesystem::path state_path;
  /// The cluster key every node shares, loaded by the root
  /// (identity::load_cluster_key()). None: by certificate alone, and Identity::derive_key refuses.
  std::optional<identity::ClusterKey> key;
  /// The address to listen on.
  std::string listen_host = "0.0.0.0";
  /// What peers dial; the advertised endpoint may move with UPnP or the external address.
  std::string advertise_host;
  /// The port to listen on. Zero: any, and the bound port is advertised.
  uint16_t port = 7437;
  /// The node's failure domain: placement spreads copies across domains first. Empty: its host.
  std::string failure_domain;
  /// A name for people; ids are what nodes go by.
  std::string node_name;
  /// Seeds, not masters: exchanged with every heartbeat.
  std::vector<net::Endpoint> bootstrap;
  /// For a kind of node that keeps nothing on disk, and only for it: found a cluster of one at each start, by the
  /// found act and under its refusals (the cluster design, 4.4). Refused beside any `bootstrap` peer.
  bool found_at_each_start = false;
  /// Whether this node keeps the cluster's list (dannan/cluster/): its chain under `cluster/` in the state path, the
  /// joiner, the silence watch, leaving, declaring, and the operator's desk on the loopback address with its key.
  /// Off until something reads the list; off, none of it is built or started, the list's messages are refused by
  /// name, and found_act(), leaving() and chain_view() throw.
  bool keep_list = false;
  /// What this node runs of each hosted system, declared by the program that hosts them: the list shows it from the node's
  /// founding or join on, and a declaration changed since is recorded after the start. The capacity is the size offered, an
  /// operator's setting, never what is free. An `incarnation` is not read: Dannan gives it. A system the list shows and this
  /// lacks stays as it is; to take one off, declare it holding no heads and storing no objects. Throws as cluster::declared().
  std::vector<cluster::SystemFields> systems;
  /// Whether the node accepts inbound connections: yes, no, or found out by dial-back.
  reach::Inbound inbound = reach::Inbound::automatic;
  /// The node's key custody (identity/key_custody.h), opened at start; it must have been made
  /// (KeyCustody::create). Nothing: no node key.
  std::optional<identity::KeySource> custody;
  /// The cluster's CA certificate. With certificate, the node proves itself by
  /// certificate. Checked at construction.
  std::optional<identity::Certificate> ca_certificate;
  /// This node's certificate, issued over its custody key and naming its node id.
  std::optional<identity::Certificate> certificate;
  /// With certificates, whether the node also proves itself by `key`, while a cluster moves;
  /// false: by certificate alone.
  bool use_cluster_key = true;
  /// Whether this node forwards circuits for others (the relay capability). On by default (0.13.0,
  /// the audit): a relay sees only ciphertext and its data circuits are budgeted, and a node
  /// behind a relay-only NAT has no path if no member relays.
  bool relay = true;
  /// Whether start() refuses a node that takes no inbound connection and could be reached by
  /// nobody (reach::impossible_cluster); false, the default: it warns and starts (0.13.0, the audit).
  bool refuse_unreachable_cluster = false;
  /// Level 0: a forced path class (tests, the compose bed). Nothing: classified from what peers
  /// observe.
  std::optional<membership::PathClass> path_class;
  /// How long both ends of a punch keep trying.
  std::chrono::milliseconds punch_window{3000};
  /// How often a relayed pair tries to move up to a punched path.
  std::chrono::milliseconds path_upgrade_every{60000};
  /// As a relay: DATA circuits at once (CONTROL circuits are unconditional).
  size_t relay_data_circuits = 32;
  /// What recovers before the node is ready, by name (status::Readiness's planes).
  std::vector<std::string> planes;
  /// What a hosted system adds to the inbound change's journal line, after inbound_capable=, for the
  /// capability it is told: " hosts_extents=true".
  std::function<std::string(bool)> inbound_journal_fields;
  /// The hosted system's version, in telemetry and Status.
  std::string version;
  /// Agreement's slot count (agree/agreement.h), fixed for the cluster's life and the same on every
  /// node.
  uint32_t agreement_slots = agree::default_slots;
  /// Agreement's genesis members, which serve a slot no acceptor has recorded, as version 0. None:
  /// no slot can be founded, nor changed until a set recorded elsewhere serves it.
  std::vector<identity::NodeId> agreement_genesis;
  /// The operator's statement that no other node can have counted a promise of this one (cluster.agree.recover_alone,
  /// 0.16.0): a cluster of one that lost its roster store, founded again by this act. Used only when the roster store
  /// must recover, as Agreement::recover's RecoverOptions::alone, refused where the genesis set or a slot advert names
  /// another node; logged at WARN and shown in Status. False, the default: a node that must recover and hears nobody
  /// waits, saying why.
  bool agreement_recover_alone = false;
  /// The longest value a commit notice this node sends carries inline (cluster.agree.notice_inline,
  /// 0.13.0): at most agreement_notice_ceiling; a longer one goes as its version only.
  size_t agreement_notice_inline = agree::default_notice_inline;
  /// The most a notice carries inline, sent or taken (cluster.agree.notice_ceiling, 0.13.0): the
  /// same on every node of a cluster.
  size_t agreement_notice_ceiling = agree::max_notice_inline;
  /// Agreement's pacing and bounds (0.13.0, the audit; cluster.agree.*): a node's own, not
  /// carried on the wire.
  agree::Agreement::Tuning agreement_tuning;
  /// What every peer socket is given, dialled, accepted or punched (0.13.0, the audit; cluster.tcp.*):
  /// no Nagle, keepalive at 60 s then 15 s, four probes, and BBR where offered.
  net::PeerSocketOptions peer_socket;
  /// What each peer session holds of a peer's messages, queues to send, and awaits replies for
  /// (0.13.0, the audit).
  net::SessionLimits session_limits;
  /// A health ping waits dead_after / ping_attempts (at least ping_attempt_floor) before it is
  /// retried, after ping_retry_pause (0.13.0, the audit; cluster.ping.*).
  uint32_t ping_attempts = 3;
  /// The least one health ping waits.
  std::chrono::milliseconds ping_attempt_floor{100};
  /// The pause between health pings.
  std::chrono::milliseconds ping_retry_pause{50};
  /// How many times a call refused by a session retiring or closing under it is routed again
  /// (cluster.reroutes).
  uint32_t max_reroutes = 3;
  /// Whether a channel publish that finds no route to a subscriber pings it to warm one
  /// (cluster.channels.warm_on_miss; 0.13.0, the audit).
  bool channel_warm_on_miss = true;
  /// Level 0's paths (reach::PathsConfig; 0.13.0, the audit; cluster.punch.*, cluster.paths.*): one
  /// punch connect's wait, the pause between, punches per broker, the path workers and observers.
  std::chrono::milliseconds punch_attempt_timeout{700};
  /// The pause between punch connects.
  std::chrono::milliseconds punch_retry_pause{100};
  /// Punches tried through one broker while they cross.
  int punch_attempts = reach::punch_attempts;
  /// Threads that make paths; at least 1.
  size_t path_workers = 2;
  /// Peers asked how they see this node, to classify its path; at least 1.
  size_t path_observers = 2;

  /// How often the node exchanges rosters with its peers.
  std::chrono::milliseconds heartbeat{5000};
  /// A peer not heard of for this long leaves the active roster.
  std::chrono::milliseconds dead_after{30000};
  /// A node not heard of for this long is forgotten, taken as given (0.13.0: it was raised to twice
  /// dead_after).
  std::chrono::milliseconds forget_after = std::chrono::hours(24 * 30);
  /// How large a roster file the node writes and reads, and what a node record is held to, its own
  /// and every peer's, on the roster, in gossip and in the handshake (0.13.0): the same on every
  /// node of a cluster.
  membership::RosterLimits roster_limits;
  /// The wire versions the node speaks (0.13.0); none: every version its credentials prove.
  std::optional<net::WireVersions> wire_versions;
  /// How much telemetry the node persists (0.13.0).
  status::TelemetryPersistence telemetry_persistence;
  /// How many event kinds Context::events() has room for, Dannan's two among them (0.13.0).
  size_t event_kinds = status::NodeEvents::default_max_kinds;
  /// How often telemetry is sampled, at least telemetry_floor apart; gossiped at most every
  /// telemetry_gossip_every.
  std::chrono::milliseconds telemetry_interval{10000};
  /// The node's own pacing (0.13.0, the audit: each was fixed). Telemetry: the shortest sampling
  /// interval; the most often it is gossiped; how many records one gossip carries; the least a
  /// gossiped record lives (twice dead_after when that is longer).
  std::chrono::milliseconds telemetry_floor{250};
  /// The most often telemetry is gossiped.
  std::chrono::milliseconds telemetry_gossip_every{1000};
  /// How many records one gossip, or one telemetry reply, carries.
  size_t telemetry_gossip_records = 64;
  /// The least a gossiped record lives.
  std::chrono::milliseconds telemetry_min_ttl{60000};
  /// How often the roster, the agreed roster, the counters and the clock's ceiling are flushed.
  std::chrono::milliseconds roster_flush_every{1000};
  /// How often each of the node's threads reports its CPU.
  std::chrono::milliseconds cpu_report_every{5000};
  /// When those reports say a thread is hot, and recovered.
  status::ThreadCpuThresholds thread_cpu;
  /// A failed loop thread's restart backoff: the first wait, doubling to the most.
  std::chrono::milliseconds thread_restart_backoff{1000};
  /// The longest restart wait.
  std::chrono::milliseconds thread_restart_backoff_max{60000};
  /// The longest a clock probe waits for its answer (the heartbeat's when shorter).
  std::chrono::milliseconds clock_probe_deadline{2000};
  /// How long a clock probe's answer is believed (0.16.0): one older is no evidence, so a peer whose
  /// probes all are counts as not yet probed, and a clock mended while its peers are silent is back
  /// once their old answers are.
  std::chrono::milliseconds clock_sample_lifetime{60000};
  /// How long before its certificate expires the node says it is degraded.
  std::chrono::milliseconds certificate_warning = std::chrono::hours(24 * 7);
  /// How long a dial may take.
  std::chrono::milliseconds connect_timeout{2500};
  /// A no-progress deadline for every CONTROL call. A node watches no call unless asked: a hosted
  /// system names these per call (net::CallWatch) or per type (net::Registration), since a long call
  /// is often meant to be long. Zero: none.
  std::chrono::milliseconds control_no_progress{0};
  /// The same for DATA calls.
  std::chrono::milliseconds data_no_progress{0};
  /// A stall notice for every CONTROL call; zero: none.
  std::chrono::milliseconds control_stall_notice{0};
  /// The same for DATA calls.
  std::chrono::milliseconds data_stall_notice{0};
  /// The node's own exchanges with a peer (membership, dial-back): a loaded peer is given this long
  /// before it counts as not having answered.
  std::chrono::milliseconds exchange_budget{30000};
  /// How many of a membership pass's exchanges run at once, so a peer that does not answer holds back
  /// no other until that many are waiting (order 114). At least 1; 1 is one peer at a time.
  uint32_t exchange_parallel = 32;
  /// Tests only: refuses a dial by naming why (net::ClientOptions::dial_hook).
  std::function<std::string(const net::Endpoint&, net::Lane)> dial_hook;
  /// Tests only: refuses, stalls or answers one call by peer and type, the node's own calls included
  /// (net::CallFault).
  std::function<net::CallFault(const std::optional<identity::NodeId>& peer, const net::Endpoint& endpoint, net::MessageType type)> call_fault;
  /// How long a relayed circuit waits for chunks that may have died with a session; none:
  /// dead_after.
  std::optional<std::chrono::milliseconds> relay_finish_wait;
  /// Tests only: the chunks a relay drops (reach::PathsConfig).
  std::function<bool(uint64_t sequence, bool forwarding, bool toward_b)> relay_drop_hook;
  /// Tests only: an end's chunks refused as full, as by a session that never drains
  /// (reach::PathsConfig's full_hook).
  std::function<bool(uint64_t circuit)> relay_full_hook;
  /// Tests only: reach::PathsConfig's lane_wait_hook.
  std::function<void(const identity::NodeId& peer, std::chrono::milliseconds bound)> lane_wait_hook;
  /// Tests only: reach::PathsConfig's punch_target_hook.
  std::function<net::Endpoint(uint16_t local_port, const net::Endpoint& target)> punch_target_hook;
  /// The least time between two dial-back probes.
  std::chrono::milliseconds dial_back_min_interval{10000};
  /// How often inbound capability is probed again while the node is capable.
  std::chrono::milliseconds reprobe_while_capable = std::chrono::hours(1);
  /// The same while it is not.
  std::chrono::milliseconds reprobe_while_incapable = std::chrono::minutes(10);
  /// The largest frame on the wire; larger messages are fragmented.
  size_t max_frame = 256 * 1024;
  /// The server's workers and bounds.
  net::ServerLimits limits;
  /// Public connectivity: UPnP, the external address lookup, the self-probe.
  reach::ConnectivityConfig connectivity;
  /// The node's worker pool (P4); a hosted system sets its classes' caps and bounds here.
  sched::WorkerPoolConfig workers;
  /// The gate loader work runs through.
  sched::GateConfig loader_gate;
  /// The gate speculative work runs through.
  sched::GateConfig speculative_gate;
  /// What loader and speculative work are kept while foreground never stops, and the most hosted systems may
  /// raise the two to together (0.16.0). A gate gives its class the larger of this and its own weights.
  sched::ShareConfig shares;
  /// The gates' own time, apart from the node's, so a hosted system's pacing tests step them while
  /// the node runs on real time (Macha's review). Null: the Ports' time.
  const contract::TimeSource* gate_time = nullptr;
  /// The gates' own process CPU reading. Empty: the process's real CPU.
  sched::ProcessCpu gate_process_cpu;
  /// The node's retained-memory budget.
  uint64_t memory_bytes = 768ull << 20;
  /// The headroom only control may use (law 1).
  uint64_t control_reserve_bytes = 64ull << 20;
  /// The headroom kept for foreground (law 2).
  uint64_t foreground_reserve_bytes = 192ull << 20;
  /// The headroom kept for loader (law 3).
  uint64_t loader_reserve_bytes = 64ull << 20;
  /// Inbound reassembly's own reserve.
  uint64_t reassembly_reserve_bytes = 32ull << 20;
  /// A ceiling on all of the node's memory, hosted parts included; zero for none. Over it every part
  /// shrinks by the same fraction and the node starts, warning once (fit_memory_limit()).
  uint64_t memory_limit_bytes = 0;
  /// No part shrinks below this under memory_limit_bytes (0.13.0, the audit: 1 MiB was fixed).
  uint64_t memory_limit_floor_bytes = 1ull << 20;
  /// Set by fit_memory_limit(): what the node logs when it is built.
  std::optional<std::string> memory_warning;
  /// Set by fit_memory_limit(): it has run.
  bool memory_fitted = false;
  /// Windows of the observations, written to observation/observations.jsonl under the state path,
  /// from before anything else starts; zero for none.
  std::chrono::milliseconds observation_interval{60000};
  /// The most the observation log keeps.
  uint64_t observation_max_bytes = 64ull << 20;
  /// The hosted system's own gauges, read at each observation window.
  std::function<std::map<std::string, uint64_t>()> observation_gauges;
  /// The hosted system's own telemetry fields, added to each local record.
  std::function<void(status::Telemetry&)> telemetry_fields;
  /// The order telemetry's fields are written in, the named ones first.
  std::vector<uint16_t> telemetry_layout;
  /// The UPnP gateway; null: UPnP not built.
  std::shared_ptr<reach::Gateway> gateway;
  /// How the external address is looked up; default: the built-in lookup.
  reach::ExternalIpLookup external_ip;
  /// How the node probes itself from outside; default: the built-in probe.
  reach::SelfProbe self_probe;
  /// The address one peer sees this node at (0.16.0, the peers' view of the external address):
  /// returns the host or throws; waits at most `timeout`. Default: a fresh probe-lane dial to the
  /// peer, the address its authenticated ack names (reach::observe_from).
  std::function<std::string(const membership::NodeRecord& peer, std::chrono::milliseconds timeout)> peer_sighting;

  /// The transfer-buffer pool's bound (Context::buffers()): what it holds at most.
  size_t transfer_buffers_bound = 256ull * 1024 * 1024;
  /// A held buffer answers a take of at least 1 / this of its size (0.13.0, the audit).
  size_t transfer_buffers_reuse_factor = 2;
  /// The smallest buffer it keeps: a 256 KiB frame is kept, so fragments go round too.
  size_t transfer_buffers_floor = 128 * 1024;

  /// What the node's links judge liveness on (net::ClientOptions::liveness_time); none: the Ports'
  /// time. So a test stepping that time past dead_after/3 does not give up its links (Dagda's ask).
  const contract::TimeSource* liveness_time = nullptr;

  /// Runs `task` once `after` has passed on the Ports' time (the simulation harness's schedule). Set, the node
  /// starts no loop threads: each loop's step runs from it on the io context, the next booked when
  /// one ends, and Time::after() and agreement's waits go through it too, so a world run on one
  /// thread orders all of them. Empty: the loops are threads, as always.
  /// Returns the task's contract::Cancel (0.16.0), with the contract's guarantees. The owner's duty when it is set: run
  /// the io context's ready handlers after stop() and before destroying the node, since the node's own completions (a
  /// membership exchange's, a clock probe's) are posted there and reach it (test::sim::SimNodes::stop does so).
  contract::Schedule schedule;
  /// Draws the ids fresh on each start (the durability epoch, telemetry's boot id), which seed
  /// agreement's backoff among others: the simulation harness draws them from its seed so a run
  /// replays exactly. Empty: random.
  std::function<identity::NodeId()> fresh_id;
  /// How far ahead of this node's wall time a received hybrid-clock stamp may be and still be
  /// merged: five seconds, past the two-second offset bound a ready node keeps.
  std::chrono::milliseconds hlc_max_ahead = std::chrono::seconds(5);
  /// How far this node's clock may be from a peer's before that peer counts against it; past it
  /// against more than half of the agreed roster, the node issues no hybrid-clock stamp.
  std::chrono::milliseconds clock_offset_bound = std::chrono::seconds(2);
  /// How long a worse health must hold before this node's record advertises it (0.12.0): a check
  /// that flaps does not move placement. Draining, and any change back towards ready, is advertised
  /// at once.
  std::chrono::milliseconds health_hold = std::chrono::seconds(10);
  /// How long a stop waits for the active peers to answer that they heard this node give up its
  /// vote (the partition design, 2026-12-08). Told, they read it on no side, not as one side of a
  /// split; a peer not told in time counts it as silent until it hears otherwise, which is safe.
  /// Zero: a stop says nothing, as a crash does.
  std::chrono::milliseconds leave_notice = std::chrono::seconds(1);
  /// A voting member unheard for longer than this, counted from when it was last heard, loses its
  /// vote in this node's partition reading until it is seen again; it stays in the roster (the
  /// partition design, 2026-12-08). None by default: a silent member counts until it returns, is
  /// retired or is stood down. The cost: a split that lasts longer than this can give both sides a
  /// majority, and nodes set differently can read the same split differently.
  std::optional<std::chrono::milliseconds> silent_vote_timeout;
  /// The network as the simulation harness gives it: set, the node builds no client, server or
  /// level 0 paths, and calls, sends and serves through what this returns, given the node's hooks.
  /// Empty: sockets, as always.
  std::function<std::shared_ptr<net::Transport>(net::TransportHooks)> transport;
};

/// Fits a node's memory under config.memory_limit_bytes: Dannan's retained total and reserves, and
/// `hosted`, the parts only the hosted system knows of (its caches), which shrink with them. A hosted
/// system with such parts calls this first, before building anything sized from them; without any,
/// the node calls it for itself. The node logs the warning.
DANNAN_API void fit_memory_limit(NodeConfig& config, std::vector<sched::MemoryPart>& hosted);

/// Dannan's node: the control plane assembled, and the hosted system's Context.
///
/// The identity under a locked state path, the roster, public connectivity and the inbound answer,
/// telemetry, the transport's client and server, the control routes (ping, members, telemetry,
/// identity resets, dial request, dial-back, punch and relay), and three loops: membership (exchange
/// with seeds and known peers every heartbeat, forget at the horizon), telemetry (refresh, gossip
/// at most once a second, health), and connectivity (the advertised endpoint and the inbound answer
/// by dial-back). The node is reachable before it is ready.
///
/// The io context is the caller's, run on its threads; the loops have their own. Stop the node while
/// its io runs: stopping closes sessions on it. Once stopped, it may be destroyed after the io has
/// stopped. A stopped node reads its ports no more, its last waits included, so the ports need outlive only
/// the node. Thread-safe. Lock order: the client's route table before the roster's.
///
/// A node binary need not build one itself: supervise::run_node_program() does.
///
/// @code
/// boost::asio::io_context io;
/// dannan::NodeConfig config;
/// config.state_path = state_directory;
/// config.key = dannan::identity::load_cluster_key(files, key_file, hash, kdf, dannan::identity::cluster_key_v2);
/// config.bootstrap = {{"127.0.0.1", 7437}};
/// dannan::crypto::openssl::StandardSuite crypto;  // the root's, kept while the node lives
/// dannan::Ports ports{steady, wall, environment, files, log, crypto.suite(), boot};  // the root's adapters
/// dannan::Node node(io, ports, config);
/// node.context().routes().add(my_registration, my_handler);  // before start
/// node.start();
/// // ... run io on its threads; at the end:
/// node.stop();
/// io.stop();  // and join its threads
/// @endcode
class DANNAN_API Node final : public Context {
 public:
  /// Takes the state lock and reads the node's state.
  /// @throws std::runtime_error if the path is in use or a state file is corrupt.
  /// @throws std::invalid_argument for a configuration that cannot run (a certificate without its CA
  ///   or custody, one not over this node's key, or revoked).
  /// Decides by `ports.time`, records by `ports.wall`, keeps its state through `ports.files`, logs
  /// to `ports.log` (handed to every component and, through the Context, to the hosted system), and
  /// signs, seals and derives through `ports.crypto`. Everything `ports` names must outlive the node.
  Node(boost::asio::io_context& io, const Ports& ports, NodeConfig config);
  /// Stops, if not stopped.
  ~Node() override;
  /// Not copyable.
  Node(const Node&) = delete;
  /// Not copyable.
  Node& operator=(const Node&) = delete;

  /// Refuses a cluster nobody could reach, then listens and starts the loops. Hosted routes are
  /// frozen from here.
  void start();
  /// Asks the node's loops to stop and returns: what a signal handler or a stopping system calls
  /// before the work it depends on goes. stop() still joins them.
  void request_stop();
  /// Gives up this node's vote and tells the active peers, waiting at most
  /// NodeConfig::leave_notice for their answers (none when it is zero); then stops the loops, the
  /// server and the client; pending calls fail at once. A peer this node does not know yet, its first
  /// exchange still unanswered, is not told: if it has counted this node it goes on counting it, as
  /// after a crash. Waits: at most leave_notice, then for the loops and any scheduled step under way to end.
  void stop();
  /// Closes the route to `peer` on `lane`, as a failed link would; the next call makes another. Its
  /// sessions' calls fail at once.
  void close_route(const identity::NodeId& peer, net::Lane lane, const std::string& why);

  /// The port the node listens on (the one bound, when configured as zero).
  uint16_t port() const noexcept { return _bound_port.load(); }
  /// The node as its hosted system sees it.
  Context& context() noexcept { return *this; }
  /// The same, to read.
  const Context& context() const noexcept { return *this; }

  /// Fails every outbound call at once and admits no more, so a worker blocked in one can be joined;
  /// the rest of the node runs on until stop().
  void cancel_outbound_calls();

  /// Tests only, with NodeConfig::call_fault: fails the calls it stalled to `peer` (every peer when
  /// none) as "stall released".
  /// @return how many.
  size_t release_stalled_calls(const std::optional<identity::NodeId>& peer = std::nullopt);
  /// Tests only: how many calls are held stalled now.
  size_t stalled_calls() const;

  /// The roster beneath the Context, for a hosted system's facade.
  membership::Membership& membership() noexcept { return _members; }
  /// The act that founds a cluster with this node alone in it (the cluster design, 4.4). These three need
  /// NodeConfig::keep_list. @throws std::logic_error without it.
  const cluster::FoundAct& found_act() const { return *list_part(_found_act); }
  /// The operator's desk, as a copy: a copy is the same desk. A keep-list part, as found_act() is. It is here so
  /// that a caller can ask the desk directly, without going through the operator listener: the stop order's row 7
  /// is proved this way (a stopped node's desk signs nothing).
  cluster::OperatorDesk operator_desk() const { return *list_part(_operator_desk); }
  /// This member's own going from the list (the cluster design, 4.5). Not stop(), which changes no membership.
  const cluster::Leaving& leaving() const { return *list_part(_leaving); }
  /// The list as this node holds it, and the chain it is read from.
  std::shared_ptr<const cluster::ChainView> chain_view() const { return list_part(_chain_member)->view(); }
  /// Every member of the agreed roster with its vote (0.16.0, for the admin kit's members list): an
  /// operator's stand-down, a member's own word that it is leaving, and this node's drain or stop at
  /// once, as partition() reads it. A member silent past NodeConfig::silent_vote_timeout keeps its vote
  /// here; partition() alone counts it out. Waits on nothing; thread-safe.
  std::map<identity::NodeId, membership::Vote> votes() const;
  /// Telemetry's store beneath the Context.
  status::TelemetryStore& telemetry_store() noexcept { return _telemetry; }
  /// The inbound answer.
  reach::InboundResolver& inbound() noexcept { return _inbound; }
  /// The inbound answer, to read.
  const reach::InboundResolver& inbound() const noexcept { return _inbound; }
  /// The public connectivity status, when known.
  std::optional<reach::PublicConnectivityStatus> connectivity() const;
  /// The client's counts, when it runs.
  std::optional<net::ClientStats> client_stats() const;
  /// The server's queues and timings, when it runs.
  std::optional<net::WorkStats> work_stats() const;
  /// The node's retained-memory ledger.
  sched::RetainedMemoryLedger& memory() noexcept { return _memory; }
  /// The node's traffic by frame class, client and server together.
  status::TrafficTotals traffic() const;

  /// As Nodes::apply_identity_reset().
  bool apply_identity_reset(const membership::IdentityReset& reset);
  /// As Nodes::propagate_identity_reset().
  void propagate_identity_reset(const membership::IdentityReset& reset, std::chrono::milliseconds deadline);
  /// Asks for a telemetry refresh now (a readiness change, say).
  void signal_telemetry();

  /// As Context::version().
  uint32_t version() const noexcept override { return context_version; }
  /// As Context::nodes().
  Nodes& nodes() override;
  /// As Context::nodes().
  const Nodes& nodes() const override;
  /// As Context::routes().
  Routes& routes() override;
  /// As Context::channels().
  Channels& channels() override;
  /// As Context::identity().
  Identity& identity() override;
  /// As Context::identity().
  const Identity& identity() const override;
  /// As Context::budget().
  Budget& budget() override;
  /// As Context::faults().
  Faults& faults() override;
  /// As Context::time().
  Time& time() override;
  /// As Context::telemetry().
  Telemetry& telemetry() override;
  /// As Context::status().
  status::Surface& status() override { return _surface; }
  /// As Context::logger().
  status::ScopedLogger logger(std::string scope) const override { return {_log, std::move(scope)}; }
  /// As Context::events().
  status::NodeEvents& events() override { return _events; }
  /// As Context::readiness().
  status::Readiness& readiness() override { return _readiness; }
  /// As Context::readiness().
  const status::Readiness& readiness() const override { return _readiness; }
  /// As Context::activity().
  status::ActivityClocks& activity() override { return _activity; }
  /// As Context::observations().
  status::Observations& observations() override { return _observations; }
  /// As Context::wait_guard().
  sched::WaitGuard& wait_guard() override { return _wait_guard; }
  /// As Context::threads().
  supervise::SupervisedThreads& threads() override { return _threads; }
  /// As Context::threads().
  const supervise::SupervisedThreads& threads() const override { return _threads; }
  /// As Context::gates().
  sched::ClassGates& gates() override { return _gates; }
  sched::Shares& shares() override { return _shares; }
  /// As Context::workers().
  sched::WorkerPool& workers() override { return _workers; }
  /// As Context::buffers().
  std::shared_ptr<sched::BufferPool> buffers() override { return _buffers; }
  /// As Context::agreement().
  agree::Agreement& agreement() override { return *_agreement; }
  /// As Context::founding().
  agree::Founding& founding() override { return *_founding; }
  /// As Context::fresh().
  bool fresh(const std::string& space) const override { return _gate && _gate->fresh(space); }
  /// As Context::hlc().
  contract::HlcClock& hlc() override { return *_hlc; }
  /// As Context::diagnostics().
  Diagnostics diagnostics() const override;

  /// @cond internal
 private:
  class NodesNoun;
  class RoutesNoun;
  class ChannelsNoun;
  class IdentityNoun;
  class BudgetNoun;
  class FaultsNoun;
  class TimeNoun;
  class TelemetryNoun;
  friend class RoutesNoun;

  net::Handled handle(const membership::NodeRecord& peer, sched::FrameType frame, net::Message request, net::Answer& answer);
  // A peer's own record, off a connection of its own. `began`: when that connection was begun, for a
  // handshake's; none for what follows one already heard.
  void observe_direct(const membership::NodeRecord& peer, std::optional<contract::TimePoint> began = std::nullopt);
  // Sends this node's current record to `peer` in the members push; the answer is not awaited.
  void push_record_to(const membership::NodeRecord& peer);
  void merge(std::span<const uint8_t> payload);
  // Sets or clears an advert, then sends this node's record to every active peer over the
  // members exchange; `done` on `executor` with who holds it (Nodes::advertise).
  void push_advert(const std::string& key, std::optional<net::Bytes> value, std::chrono::milliseconds deadline, std::optional<net::PeerBound> bound,
                   boost::asio::any_io_executor executor, std::function<void(membership::Pushed)> done);
  std::shared_ptr<net::CallHandle> place_call(std::optional<membership::NodeRecord> peer, const net::Endpoint& endpoint, net::MessageType type,
                                              net::Bytes payload, sched::FrameType frame, std::chrono::milliseconds deadline,
                                              boost::asio::any_io_executor executor, net::Client::Done done, net::CallWatch watch = {});
  // A call from a loop thread, waited on within the deadline.
  net::CallOutcome call_wait(std::optional<membership::NodeRecord> peer, const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload,
                             std::chrono::milliseconds deadline, sched::FrameType frame = sched::FrameType::control, net::CallWatch watch = {});
  void membership_loop(std::stop_token stop);
  void telemetry_loop(std::stop_token stop);
  void connectivity_loop(std::stop_token stop);
  void roster_loop(std::stop_token stop);

  // The loops' steps: what one wake of each does, the same whether a thread or the schedule
  // (NodeConfig::schedule) runs it. A step that calls a peer goes on when the answer comes, its
  // continuations run on `on` (a loop's own context in a thread, so the disk stays the loop's,
  // Law 1), and `done` is called there once the step is over, or once `stopped` says so.
  using Step = std::function<void(boost::asio::any_io_executor on, std::function<void()> done)>;
  struct MembershipPass;
  struct ConnectivityState;
  // Forget the unseen, then exchange with each seed and known peer in turn.
  void membership_step(std::function<bool()> stopped, boost::asio::any_io_executor on, std::function<void()> done);
  void membership_next(const std::shared_ptr<MembershipPass>& pass);
  // The clock probes after a membership pass: one to each active peer at once, then judge_clock(),
  // then `done`.
  void probe_clocks(boost::asio::any_io_executor on, std::function<void()> done);
  // Out of bounds or back, from the offsets measured (item 6), told to the hybrid clock and the log.
  void judge_clock();
  // One exchange of rosters, then of revocations; `done` with why it failed, or empty.
  void exchange(std::optional<membership::NodeRecord> peer, const net::Endpoint& endpoint, boost::asio::any_io_executor on,
                std::function<void(std::string)> done);
  void exchange_revocations(std::optional<membership::NodeRecord> peer, const net::Endpoint& endpoint, std::chrono::milliseconds deadline,
                            boost::asio::any_io_executor on, std::function<void()> done);
  void telemetry_step(contract::TimePoint& last_gossip);
  // Dannan's own checks, then the advert of this node's health on its record after the hold (item
  // 7). Run by the telemetry step.
  void health_step();
  // Places one of the node's own adverts; a record with no room is logged and counted (adverts.refused), not thrown.
  bool own_advert(const std::string& key, net::Bytes value);
  void roster_step();
  // Refreshes asked for, the path class when due, the circuits' sweep, and the dial-back probe
  // when due.
  void connectivity_step(const std::shared_ptr<ConnectivityState>& state, boost::asio::any_io_executor on, std::function<void()> done);
  // A thread's way to run a step: on `context`, until it is done.
  static void run_step(boost::asio::io_context& context, const Step& step);
  // The schedule's way: each step, then the next after its interval, until the node stops.
  void schedule_loops();
  void scheduled_membership();
  // Recovers the roster space where its store was lost under a kept id, tried again until it holds; then advertises
  // the roster proposal, so a node recovering is never counted for the roster's founding.
  void recover_roster();
  void scheduled_telemetry(contract::TimePoint last_gossip);
  void scheduled_roster();
  void scheduled_connectivity(std::shared_ptr<ConnectivityState> state);
  // Runs `task` on the io context once `delay` has passed: through the schedule if there is one.
  // Returns what takes it back, never empty.
  contract::Cancel after(std::chrono::milliseconds delay, std::function<void()> task);
  // Writes the counters' noted advances; a failure is said and tried again.
  void flush_counters();
  void serve_refreshes();
  // Wakes the loops' wait. Takes _wait_mutex, so never call it holding a lock
  // the waiters' conditions take (_refresh_mutex).
  void wake_loops();
  // stop()'s first act: dannan.leaving set and pushed, waited for at most leave_notice.
  void say_leaving();
  /// Starts what moves the list, on a supplied schedule as on the node's own threads.
  void start_founded();
  void start_list();
  /// NodeConfig::found_at_each_start.
  void found_at_start();
  /// Opens the list's chain and builds what moves it (the constructor's, once, with NodeConfig::keep_list).
  void open_chain(const agree::Agreement::Call& call);
  template <typename Part>
  static const std::unique_ptr<Part>& list_part(const std::unique_ptr<Part>& part) {
    if (!part) throw std::logic_error("this node keeps no list: NodeConfig::keep_list is off");
    return part;
  }
  /// The operator's desk with the node's own acts, its key the custody's or its own (open_chain's, once).
  void open_operator_desk();
  /// Serves the desk on the loopback address and writes the port to the state directory; never in a simulated node.
  void serve_operator();
  void advertise(const reach::PublicConnectivityStatus& status);
  void refresh_public_connectivity(bool probe, bool force_probe, boost::asio::any_io_executor executor,
                                   std::function<void(std::optional<reach::PublicConnectivityStatus>)> done);
  void apply_inbound(bool capable);
  // Keeps the certificate a peer proved, from a session as established.
  void note_certificate(const net::Established& session);
  std::optional<identity::Certificate> peer_certificate(const identity::NodeId& node) const;
  // Keeps the CA's revocations not yet held and closes the revoked nodes'
  // sessions; what was new.
  std::vector<identity::Revocation> apply_revocations(const std::vector<identity::Revocation>& revocations);
  // Who is told of each revocation newly held (Identity::watch_revocations).
  struct RevocationWatcher {
    boost::asio::any_io_executor executor;
    std::function<void(identity::Revocation)> handler;
  };
  contract::Mutex _revocation_watch_mutex;
  std::map<uint64_t, RevocationWatcher> _revocation_watchers DANNAN_GUARDED_BY(_revocation_watch_mutex);
  uint64_t _next_revocation_watch DANNAN_GUARDED_BY(_revocation_watch_mutex) = 0;
  // Sends this node's revocations to a peer and keeps what it answers with.
  void exchange_revocations(std::optional<membership::NodeRecord> peer, const net::Endpoint& endpoint, std::chrono::milliseconds deadline);
  // The roster changed, or may have: tells the watchers what changed since
  // they were last told, and counts a topology event (with `quiet`, only
  // when something did change: a node that went silent past dead_after).
  void topology_changed(bool quiet = false);
  // Learns this node's path class and candidates; when to do it again.
  std::chrono::milliseconds classify();
  // The active direct public peers that can say what address this node's dials come from, at most
  // path_observers (0.16.0).
  std::vector<membership::NodeRecord> capable_peers() const;
  // The peers' view of this node's address (reach::PeerView): nothing while none can answer and
  // the wait after start is not over; waits on the network, at most `timeout`.
  std::optional<std::vector<reach::PeerSighting>> peer_view(std::chrono::milliseconds timeout);
  // Set before the loops start, then only read: when a node no capable peer answers counts as lone.
  contract::TimePoint _peer_wait_until{};
  // Waits on the loops' wake until `due` or stop.
  void sleep_until(std::stop_token stop, contract::TimePoint due);

  boost::asio::io_context& _io;
  const crypto::Suite& _suite;
  storage::FileSystem& _files;
  const contract::TimeSource* const _steady;
  const contract::TimeSource* const _boot_time;
  const contract::WallClock* const _wall;
  const config::Environment& _environment;
  // The Ports' sink, shared without ownership with the components that keep a shared one.
  const std::shared_ptr<status::LogSink> _log;
  NodeConfig _config;
  identity::StateLock _lock;
  identity::NodeIdentity _identity;
  std::optional<identity::KeyCustody> _custody;
  // Beside custody, under a key derived from its seal root; none without custody.
  std::optional<identity::SealedCounters> _counters;
  // The hybrid clock's ceiling: in the counters, or a durable file without custody; then the
  // clock, which the roster loop keeps ahead of it.
  std::unique_ptr<contract::HlcCeiling> _hlc_ceiling;
  std::unique_ptr<contract::HybridClock> _hlc;
  // What this node proves itself with, and the CA's revocations it holds.
  net::Credentials _credentials;
  // Scope: the source the directory installs; read under the lock.
  mutable contract::Mutex _scope_mutex;
  std::shared_ptr<const contract::ScopeSource> _scope DANNAN_GUARDED_BY(_scope_mutex);
  std::optional<identity::RevocationStore> _revocations;
  // The certificate each peer proved in its latest certificate handshake
  // with this node, by node id.
  mutable contract::Mutex _certificates_mutex;
  std::map<identity::NodeId, identity::Certificate> _peer_certificates DANNAN_GUARDED_BY(_certificates_mutex);
  reach::InboundResolver _inbound;
  membership::Membership _members;
  // The roster as last agreed, which the partition reading counts (P2).
  // Each peer's clock offset, from the probes (item 6).
  membership::ClockOffsets _clock_offsets;
  membership::AgreedRoster _agreed;
  status::TelemetryStore _telemetry;
  status::NodeEvents _events;
  status::Surface _surface;
  status::Readiness _readiness;
  // The health this node's record advertises, and since when a worse one has waited out
  // health_hold: the telemetry step's own, which runs one at a time.
  status::Health _advertised_health = status::Health::ready;
  // Whether this node's record says it is leaving (dannan.leaving): the same step's own.
  bool _advertised_leaving = false;
  // Whether its stamps were too far ahead of its clock to issue one: the same step's own.
  bool _stamps_ahead = false;
  std::optional<contract::TimePoint> _worse_since;
  status::ActivityClocks _activity;
  status::Observations _observations;
  supervise::SupervisedThreads _threads;
  // The ledger and the gates before the shares that are told to them, and those before the pool and the sessions
  // that read them; all after the threads.
  sched::RetainedMemoryLedger _memory;
  sched::ClassGates _gates;
  sched::Shares _shares;
  sched::WorkerPool _workers;
  sched::WaitGuard _wait_guard;
  // After the ledger it charges; detached as the node goes, so a holder's late give frees.
  const std::shared_ptr<sched::BufferPool> _buffers =
      std::make_shared<sched::BufferPool>(_config.transfer_buffers_bound, _config.transfer_buffers_floor, &_memory, _config.transfer_buffers_reuse_factor);
  const std::shared_ptr<net::TransportTraffic> _traffic = std::make_shared<net::TransportTraffic>();

  // Hosted types' wire rules, written before start and read only after;
  // their handlers bound and unbound at any time, the lock held shared
  // across each handler call, so unbind waits for calls in flight.
  net::RouteTable _table = net::RouteTable::with_dannan_types();
  std::shared_ptr<const net::RouteTable> _frozen;
  mutable contract::IoSharedMutex _handlers_mutex;
  std::map<net::MessageType, net::DeferringHandler> _handlers DANNAN_GUARDED_BY(_handlers_mutex);
  std::atomic<bool> _started{false};
  std::mutex _roster_mutex;
  std::condition_variable_any _roster_wake;
  std::atomic<bool> _roster_wanted{false};
  std::atomic<bool> _said_stopping{false};
  // stop() called (once), and stop() past saying this node leaves: the calls stop from there.
  std::atomic<bool> _stop_called{false};
  std::atomic<bool> _stopping{false};
  std::atomic<bool> _calls_cancelled{false};
  std::atomic<uint16_t> _bound_port{0};
  std::atomic<uint32_t> _peers_known{0};
  std::atomic<uint32_t> _peers_active{1};

  std::unique_ptr<net::Server> _server;
  std::unique_ptr<net::Client> _client;
  // What the node asks of the network (the harness's seam): the client and the server above,
  // or the harness's own. Declared after them, so it goes first.
  std::shared_ptr<net::Transport> _net;
  // Destroyed before the client it uses.
  std::unique_ptr<reach::Paths> _paths;
  // Channels; shared, since its completions hold it weakly.
  std::shared_ptr<net::Fanout> _fanout;
  // Agreement: its changes in flight hold its core, never the node.
  std::unique_ptr<agree::Agreement> _agreement;
  // Founding: declared after the agreement it adopts into, so it goes first.
  std::unique_ptr<agree::Founding> _founding;
  // The list's chain (the cluster design, 4.1): its file, this node's part in it, what moves it, and
  // the act that founds it, each after the one it uses.
  std::unique_ptr<cluster::ChainLog> _chain_log;
  std::unique_ptr<cluster::ChainMember> _chain_member;
  std::unique_ptr<cluster::ChainDriver> _chain_driver;
  std::unique_ptr<cluster::FoundAct> _found_act;
  std::unique_ptr<cluster::JoinDesk> _join_desk;
  std::unique_ptr<cluster::Joiner> _joiner;
  std::unique_ptr<cluster::JoinAct> _join_act;
  std::unique_ptr<cluster::SilenceWatch> _silence;
  std::unique_ptr<cluster::Leaving> _leaving;
  std::unique_ptr<cluster::Declaring> _declaring;
  // The operator's route (the cluster design, 3.12), after the acts it runs, so it goes first: the desk, what withdraws
  // Dannan's own acts from it, and the server on the loopback address, none in a simulated node.
  std::unique_ptr<cluster::OperatorDesk> _operator_desk;
  contract::Cancel _operator_acts;
  std::unique_ptr<listen::StreamListener> _operator_listener;
  std::unique_ptr<http::Server> _operator_server;
  // The roster space's store (0.16.0), held to tell whether it votes; this node's roster proposal, advertised once it does.
  std::shared_ptr<agree::FileStore> _roster_store;
  net::Bytes _roster_proposal;
  // Why the roster store is held back from voting, empty when it votes; and the operator's statement, once used.
  // Lock order: taken with no other lock held.
  mutable contract::Mutex _roster_store_mutex;
  std::string _roster_store_why DANNAN_GUARDED_BY(_roster_store_mutex);
  std::string _recovered_alone DANNAN_GUARDED_BY(_roster_store_mutex);
  // The roster space's facade and keeper (0.16.0, the placement paper, part 1), after the agreement they write through.
  std::unique_ptr<agree::Registers> _roster_registers;
  std::unique_ptr<placement::RosterKeeper> _roster_keeper;
  // The served-spaces gate, after the keeper it acknowledges through, so it goes first; every space the agreement serves
  // but the roster's goes through it.
  std::unique_ptr<placement::ServedGate> _gate;
  // Founds, joins and places the roster (part 1), after the keeper it calls, so it goes first.
  std::unique_ptr<placement::RosterDriver> _roster_driver;

  struct Watcher {
    boost::asio::any_io_executor executor;
    std::function<void(RosterChange)> handler;
  };
  // The roster watchers and the active roster they were last told of.
  // Lock order: taken with no other lock held; the roster is read under it.
  mutable contract::Mutex _watch_mutex;
  std::map<uint64_t, Watcher> _watchers DANNAN_GUARDED_BY(_watch_mutex);
  std::map<identity::NodeId, membership::NodeRecord> _told DANNAN_GUARDED_BY(_watch_mutex);
  // The arrival each of them was told by: another now means it left and came back unread between.
  std::map<identity::NodeId, uint64_t> _told_arrivals DANNAN_GUARDED_BY(_watch_mutex);
  uint64_t _next_watcher DANNAN_GUARDED_BY(_watch_mutex) = 1;
  // The partition watchers and the reading they were last told of; under the
  // same lock, the agreed roster's own taken inside it.
  struct PartitionWatcher {
    boost::asio::any_io_executor executor;
    std::function<void(membership::Partition)> handler;
  };
  std::map<uint64_t, PartitionWatcher> _partition_watchers DANNAN_GUARDED_BY(_watch_mutex);
  std::optional<membership::Partition> _told_partition DANNAN_GUARDED_BY(_watch_mutex);
  membership::Partition partition_locked() const DANNAN_REQUIRES(_watch_mutex);
  // The advert watchers, under the same lock: what each last told of each
  // peer's value under its key, and when, so a change inside the rate waits.
  struct AdvertWatcher {
    std::string key;
    std::chrono::milliseconds every{};
    boost::asio::any_io_executor executor;
    std::function<void(AdvertChange)> handler;
    std::map<identity::NodeId, net::Bytes> told;
    std::map<identity::NodeId, contract::TimePoint> last;
  };
  std::map<uint64_t, AdvertWatcher> _advert_watchers DANNAN_GUARDED_BY(_watch_mutex);
  // Tells each advert watcher what changed in the active roster as last told,
  // where its rate allows; topology_changed, so at least every heartbeat. A node in
  // `returned` left and came back since: its value is withdrawn first.
  void tell_adverts_locked(const std::vector<identity::NodeId>& returned) DANNAN_REQUIRES(_watch_mutex);
  std::unique_ptr<reach::PublicConnectivity> _connectivity;
  // Refreshes the hosted system asked for, served by the connectivity loop,
  // since a refresh waits on the network. Closed once nothing will serve them.
  struct ConnectivityRefresh {
    bool probe = false;
    bool force_probe = false;
    boost::asio::any_io_executor executor;
    std::function<void(std::optional<reach::PublicConnectivityStatus>)> done;
  };
  contract::Mutex _refresh_mutex;
  std::deque<ConnectivityRefresh> _refreshes DANNAN_GUARDED_BY(_refresh_mutex);
  bool _refreshes_open DANNAN_GUARDED_BY(_refresh_mutex) = false;
  std::unique_ptr<status::ObservationRecorder> _observation_recorder;
  // A reporter for each io thread that takes a reading, under the pool's name.
  // Shared with posted work, which may outlive this node.
  struct IoCpu {
    IoCpu(std::shared_ptr<status::LogSink> sink, const contract::TimeSource& clock, std::chrono::milliseconds report_every, status::ThreadCpuThresholds when)
        : log(std::move(sink)), time(clock), every(report_every), thresholds(when) {}
    void tick();
    std::shared_ptr<status::LogSink> log;
    const contract::TimeSource& time;
    std::chrono::milliseconds every;
    status::ThreadCpuThresholds thresholds;
    std::mutex mutex;
    std::map<std::thread::id, status::ThreadCpuReporter> reporters;
  };
  const std::shared_ptr<IoCpu> _io_cpu = std::make_shared<IoCpu>(_log, *_steady, _config.cpu_report_every, _config.thread_cpu);
  std::unique_ptr<reach::DialBackResponder> _dial_back;

  // Guards nothing: the loops' wait.
  std::mutex _wait_mutex;
  std::condition_variable_any _wake;
  std::atomic<uint64_t> _telemetry_demand{0};
  contract::Mutex _loops_mutex;
  std::vector<std::jthread> _loops DANNAN_GUARDED_BY(_loops_mutex);
  // The membership and connectivity threads' own contexts, where their steps' calls answer. They
  // live as long as the node: a late answer to a call that timed out may still be posted.
  boost::asio::io_context _membership_io;
  boost::asio::io_context _connectivity_io;
  // With a schedule: false once the node stops, so a step booked earlier does nothing after. It is
  // the first member of node.cpp's gate, which holds each running step and makes the stop wait for
  // one under way (0.10.1); the member keeps its type so the ABI does.
  void warn_of_lowered_floors() const;
  std::shared_ptr<std::atomic<bool>> _scheduled;

  std::unique_ptr<NodesNoun> _nodes;
  std::unique_ptr<RoutesNoun> _routes_noun;
  std::unique_ptr<ChannelsNoun> _channels;
  std::unique_ptr<IdentityNoun> _identity_noun;
  std::unique_ptr<BudgetNoun> _budget;
  std::unique_ptr<FaultsNoun> _faults;
  std::unique_ptr<TimeNoun> _time;
  std::unique_ptr<TelemetryNoun> _telemetry_noun;
  /// @endcond
};

}  // namespace dannan
