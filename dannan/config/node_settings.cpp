//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/config/node_settings.h"

#include <cctype>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include "dannan/identity/certificate.h"
#include "dannan/identity/cluster_key.h"

namespace dannan::config {
namespace {

using Kind = Setting::Kind;

// docs/config.md: the flag is "--" and the key with '.' and '_' as '-'; the variable is the
// prefix, '_', and the key in capitals with '.' and '-' as '_'.
std::string flag_of(const std::string& key) {
  std::string out = "--";
  for (const char c : key) out += c == '.' || c == '_' ? '-' : c;
  return out;
}

std::string variable_of(std::string_view prefix, const std::string& key) {
  std::string out(prefix);
  out += '_';
  for (const char c : key) out += c == '.' || c == '-' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

std::string read_file(const Settings& settings, const std::string& key, const std::string& path, bool binary) {
  std::ifstream input(path, binary ? std::ios::binary : std::ios::in);
  if (!input) throw settings.refuse(key, "a file that can be read");
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

net::Endpoint endpoint_of(const Settings& settings, const std::string& key, const std::string& text) {
  const auto colon = text.rfind(':');
  if (colon == std::string::npos || colon == 0 || colon + 1 == text.size()) throw settings.refuse(key, "HOST:PORT");
  try {
    const auto port = std::stoul(text.substr(colon + 1));
    if (port > 65535) throw settings.refuse(key, "HOST:PORT");
    return {text.substr(0, colon), static_cast<uint16_t>(port)};
  } catch (const std::logic_error&) {
    throw settings.refuse(key, "HOST:PORT");
  }
}

}  // namespace

void add_node_settings(Reader& reader, std::string_view prefix) {
  const auto add = [&](std::string key, Kind kind, std::string what) {
    auto flag = flag_of(key);
    auto variable = variable_of(prefix, key);
    reader.settings.push_back({std::move(key), kind, std::move(flag), std::move(variable), std::move(what)});
  };
  add("cluster.key", Kind::value, "the cluster key file");
  add("cluster.bootstrap", Kind::list, "HOST:PORT");
  add("cluster.state", Kind::value, "the state directory");
  add("cluster.name", Kind::value, "a name");
  add("cluster.domain", Kind::value, "a failure domain");
  add("cluster.relay", Kind::toggle, "whether it relays for others");
  add("cluster.list", Kind::toggle, "keep the cluster's list and serve the operator's desk (no)");
  add("cluster.listen.address", Kind::value, "an address");
  add("cluster.listen.port", Kind::value, "a port, 0 to 65535");
  add("cluster.listen.advertise", Kind::value, "the host peers dial");
  add("cluster.listen.inbound", Kind::value, "yes, no or auto");
  add("cluster.heartbeat_ms", Kind::value, "milliseconds");
  add("cluster.path_class", Kind::value, "public, punchable or relay_only");
  add("cluster.punch_ms", Kind::value, "milliseconds");
  add("cluster.reprobe_ms", Kind::value, "milliseconds");
  add("cluster.custody.passphrase_env", Kind::value, "a variable holding the custody passphrase");
  add("cluster.custody.credential", Kind::value, "a systemd credential name");
  add("cluster.custody.credentials_dir", Kind::value, "a directory");
  add("cluster.identity.ca", Kind::value, "the CA certificate, PEM");
  add("cluster.identity.certificate", Kind::value, "the node certificate, PEM");
  add("cluster.identity.revocations", Kind::value, "a revocations file");
  add("cluster.identity.no_cluster_key", Kind::toggle, "certificate alone");
  add("cluster.agree.notice_inline", Kind::value, "bytes, 0 to the ceiling (4096)");
  add("cluster.agree.recover_alone", Kind::toggle, "the operator's statement that no other node can have counted this one's promises (off)");
  add("cluster.agree.notice_ceiling", Kind::value, "bytes, the same on every node (16384)");
  add("cluster.agree.first_round_ms", Kind::value, "milliseconds (250)");
  add("cluster.agree.round_doublings", Kind::value, "0 to 30 (16)");
  add("cluster.agree.retry_jitter_ms", Kind::value, "milliseconds, 0: none (50)");
  add("cluster.agree.move_hold_ms", Kind::value, "milliseconds, 0: none (500)");
  add("cluster.agree.notice_wait_ms", Kind::value, "milliseconds (2000)");
  add("cluster.agree.page_wait_ms", Kind::value, "milliseconds (1000)");
  add("cluster.agree.found_window", Kind::value, "slots at once (16)");
  add("cluster.agree.catch_up_batch", Kind::value, "names per read (256)");
  add("cluster.agree.fast_path_entries", Kind::value, "name lists remembered, 0: none (65536)");
  add("cluster.agree.registers_moves", Kind::value, "moves followed per call (8)");
  add("cluster.tcp.no_delay", Kind::toggle, "no Nagle on peer sockets (yes)");
  add("cluster.tcp.keepalive", Kind::toggle, "keepalive on peer sockets (yes)");
  add("cluster.tcp.keepalive_idle_s", Kind::value, "seconds idle before the first probe (60)");
  add("cluster.tcp.keepalive_interval_s", Kind::value, "seconds between probes (15)");
  add("cluster.tcp.keepalive_count", Kind::value, "probes before the connection is dropped (4)");
  add("cluster.tcp.congestion_control", Kind::value, "a congestion control by name, empty: the system's (bbr)");
  add("cluster.ping.attempts", Kind::value, "health ping attempts per liveness window (3)");
  add("cluster.ping.floor_ms", Kind::value, "milliseconds, the least one attempt waits (100)");
  add("cluster.ping.pause_ms", Kind::value, "milliseconds between attempts (50)");
  add("cluster.reroutes", Kind::value, "times a call is routed again off a retiring session (3)");
  add("cluster.channels.warm_on_miss", Kind::toggle, "a publish with no route pings to warm one (yes)");
  // NodeConfig's timings and sizes (0.13.0, the audit: most were not settings).
  add("cluster.dead_after_ms", Kind::value, "milliseconds unheard before a peer leaves the active roster (six heartbeats)");
  add("cluster.forget_after_ms", Kind::value, "milliseconds unheard before a node is forgotten (30 days)");
  add("cluster.telemetry_ms", Kind::value, "milliseconds between telemetry samples (10000)");
  add("cluster.connect_timeout_ms", Kind::value, "milliseconds a dial may take (2500)");
  add("cluster.exchange_budget_ms", Kind::value, "milliseconds a peer has to answer the node's own exchanges (30000)");
  add("cluster.exchange_parallel", Kind::value, "membership exchanges run at once in a pass, at least 1 (32)");
  add("cluster.dial_back_ms", Kind::value, "milliseconds between two dial-back probes, at least (10000)");
  add("cluster.reprobe_capable_ms", Kind::value, "milliseconds between inbound probes while capable (3600000)");
  add("cluster.health_hold_ms", Kind::value, "milliseconds a worse health holds before it is advertised (10000)");
  add("cluster.silent_vote_timeout_ms", Kind::value, "milliseconds a voting member may be unheard before it loses its vote, 0: never (0)");
  add("cluster.leave_notice_ms", Kind::value, "milliseconds a stop waits for peers to hear this node leave, 0: says nothing (1000)");
  add("cluster.hlc_max_ahead_ms", Kind::value, "milliseconds a peer's clock stamp may be ahead (5000)");
  add("cluster.clock_offset_ms", Kind::value, "milliseconds a peer's clock may differ before it counts against this node (2000)");
  add("cluster.observation_ms", Kind::value, "milliseconds between observation windows, 0: none (60000)");
  add("cluster.control_no_progress_ms", Kind::value, "milliseconds a CONTROL call may make no progress, 0: no bound (0)");
  add("cluster.data_no_progress_ms", Kind::value, "milliseconds a DATA call may make no progress, 0: no bound (0)");
  add("cluster.answer_progress_ms", Kind::value, "milliseconds between telling a caller which of its requests moved, 0: never (100)");
  add("cluster.retire_linger_ms", Kind::value, "milliseconds a finished retirement waits for the peer's close, 0: closed outright (dead_after)");
  add("cluster.max_frame", Kind::value, "bytes in one frame on the wire, 4096 to 4194304 (262144)");
  add("cluster.memory_bytes", Kind::value, "the retained-memory budget (805306368)");
  add("cluster.memory_limit_bytes", Kind::value, "a ceiling on all the node's memory, 0: none (0)");
  add("cluster.shares.loader", Kind::value, "thousandths kept for loader work while foreground never stops, 1 to 999 (100)");
  add("cluster.shares.speculative", Kind::value, "thousandths kept for speculative work, 1 to 999 (100)");
  add("cluster.shares.bound", Kind::value, "thousandths the two may be raised to together, 1 to 999 (500)");
  add("cluster.telemetry.floor_ms", Kind::value, "milliseconds, the shortest sampling interval (250)");
  add("cluster.telemetry.gossip_ms", Kind::value, "milliseconds, the most often telemetry is gossiped (1000)");
  add("cluster.telemetry.gossip_records", Kind::value, "records one gossip carries (64)");
  add("cluster.telemetry.min_ttl_ms", Kind::value, "milliseconds a gossiped record lives at least (60000)");
  add("cluster.roster_flush_ms", Kind::value, "milliseconds between roster and counter flushes (1000)");
  add("cluster.cpu_report_ms", Kind::value, "milliseconds between a thread's CPU reports (5000)");
  add("cluster.thread_restart_ms", Kind::value, "milliseconds, a failed thread's first restart wait (1000)");
  add("cluster.thread_restart_max_ms", Kind::value, "milliseconds, its longest (60000)");
  add("cluster.clock_probe_ms", Kind::value, "milliseconds a clock probe waits at most (2000)");
  add("cluster.clock_sample_ms", Kind::value, "milliseconds a clock probe's answer is believed (60000)");
  add("cluster.certificate_warning_ms", Kind::value, "milliseconds before expiry the node says degraded (604800000)");
  add("cluster.punch.attempt_ms", Kind::value, "milliseconds one punch connect waits (700)");
  add("cluster.punch.pause_ms", Kind::value, "milliseconds between punch connects (100)");
  add("cluster.punch.attempts", Kind::value, "punches tried through one broker while they cross (3)");
  add("cluster.paths.workers", Kind::value, "threads that make paths (2)");
  add("cluster.paths.observers", Kind::value, "peers asked how they see this node (2)");
  add("cluster.external_ip.enabled", Kind::toggle, "look up the address the internet sees (no)");
  add("cluster.external_ip.host", Kind::value, "the lookup service's host (icanhazip.com)");
  add("cluster.external_ip.family", Kind::value, "any, v4 or v6 (any)");
  add("cluster.tls.relaxations.reach.external_ip.refuse", Kind::toggle,
      "refuse the external IP service's classical certificate, otherwise taken with a WARN at each lookup (no)");
  // The rest of NodeConfig's connectivity (0.13.1, Macha's ask: every Macha node sets them).
  add("cluster.external_ip.timeout_ms", Kind::value, "milliseconds the lookup waits (3000)");
  add("cluster.external_ip.peer_wait_ms", Kind::value, "milliseconds after start before a node no capable peer answers runs the lookup (10000)");
  add("cluster.upnp.enabled", Kind::toggle, "map the listen port on the gateway by UPnP (no)");
  add("cluster.upnp.external_port", Kind::value, "the gateway's port, 0 to 65535, 0: the listen port (0)");
  add("cluster.upnp.discovery_timeout_ms", Kind::value, "milliseconds gateway discovery waits (2000)");
  add("cluster.upnp.lease_seconds", Kind::value, "seconds the gateway keeps the mapping, 0: until it is removed (0)");
  add("cluster.connectivity_check.enabled", Kind::toggle, "dial this node's own external address to check it is reachable (no)");
  add("cluster.connectivity_check.timeout_ms", Kind::value, "milliseconds the check waits (3000)");
}

NodeConfig node_config(const Settings& settings, const Environment& environment, const ClusterKeyReader& read_key) {
  NodeConfig out;
  // Any positive span a timer can hold (0.13.0, the audit: a day was the ceiling): the steady
  // clock's range, halved so a deadline from now cannot overflow.
  const auto longest_ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::duration::max()).count() / 2);
  const auto ms = [&](const std::string& key) -> std::optional<std::chrono::milliseconds> {
    if (const auto value = settings.number(key, 1, longest_ms)) return std::chrono::milliseconds(*value);
    return std::nullopt;
  };
  if (const auto state = settings.path_of("cluster.state")) out.state_path = *state;
  if (const auto key = settings.path_of("cluster.key")) {
    try {
      if (!read_key) throw std::invalid_argument("no cluster key reader");
      out.key = read_key(*key);
    } catch (const std::exception&) {
      throw settings.refuse("cluster.key", "a cluster key file that can be read");
    }
  }
  for (const auto& seed : settings.list("cluster.bootstrap")) out.bootstrap.push_back(endpoint_of(settings, "cluster.bootstrap", seed));
  if (const auto name = settings.text("cluster.name")) out.node_name = *name;
  if (const auto domain = settings.text("cluster.domain")) out.failure_domain = *domain;
  if (const auto relay = settings.toggle("cluster.relay")) out.relay = *relay;
  if (const auto list = settings.toggle("cluster.list")) out.keep_list = *list;
  if (const auto alone = settings.toggle("cluster.agree.recover_alone")) out.agreement_recover_alone = *alone;
  if (const auto address = settings.text("cluster.listen.address")) out.listen_host = *address;
  if (const auto port = settings.number("cluster.listen.port", 0, 65535)) out.port = static_cast<uint16_t>(*port);
  if (const auto advertise = settings.text("cluster.listen.advertise")) out.advertise_host = *advertise;
  if (const auto mode = settings.choice("cluster.listen.inbound", {"yes", "no", "auto"}))
    out.inbound = *mode == "yes" ? reach::Inbound::yes : *mode == "no" ? reach::Inbound::no : reach::Inbound::automatic;
  if (const auto heartbeat = ms("cluster.heartbeat_ms")) {
    // Liveness keeps NodeConfig's own ratio to the heartbeat, six beats, unless it is given.
    out.heartbeat = *heartbeat;
    out.dead_after = *heartbeat * 6;
  }
  if (const auto dead = ms("cluster.dead_after_ms")) out.dead_after = *dead;
  const auto ms_or_zero = [&](const std::string& key) -> std::optional<std::chrono::milliseconds> {
    if (const auto value = settings.number(key, 0, longest_ms)) return std::chrono::milliseconds(*value);
    return std::nullopt;
  };
  if (const auto value = ms("cluster.forget_after_ms")) out.forget_after = *value;
  if (const auto value = ms("cluster.telemetry_ms")) out.telemetry_interval = *value;
  if (const auto value = ms("cluster.connect_timeout_ms")) out.connect_timeout = *value;
  if (const auto value = ms("cluster.exchange_budget_ms")) out.exchange_budget = *value;
  if (const auto value = settings.number("cluster.exchange_parallel", 1, std::numeric_limits<uint32_t>::max()))
    out.exchange_parallel = static_cast<uint32_t>(*value);
  if (const auto value = ms("cluster.dial_back_ms")) out.dial_back_min_interval = *value;
  if (const auto value = ms("cluster.reprobe_capable_ms")) out.reprobe_while_capable = *value;
  if (const auto value = ms("cluster.health_hold_ms")) out.health_hold = *value;
  if (const auto value = ms_or_zero("cluster.leave_notice_ms")) out.leave_notice = *value;
  if (const auto value = ms_or_zero("cluster.silent_vote_timeout_ms"); value && value->count() > 0) out.silent_vote_timeout = *value;
  if (const auto value = ms("cluster.hlc_max_ahead_ms")) out.hlc_max_ahead = *value;
  if (const auto value = ms("cluster.clock_offset_ms")) out.clock_offset_bound = *value;
  if (const auto value = ms_or_zero("cluster.observation_ms")) out.observation_interval = *value;
  if (const auto value = ms_or_zero("cluster.control_no_progress_ms")) out.control_no_progress = *value;
  if (const auto value = ms_or_zero("cluster.data_no_progress_ms")) out.data_no_progress = *value;
  if (const auto value = ms_or_zero("cluster.answer_progress_ms")) out.session_limits.answer_progress = *value;
  if (const auto value = ms_or_zero("cluster.retire_linger_ms")) out.session_limits.retire_linger = *value;
  if (const auto value = ms("cluster.telemetry.floor_ms")) out.telemetry_floor = *value;
  if (const auto value = ms("cluster.telemetry.gossip_ms")) out.telemetry_gossip_every = *value;
  if (const auto value = settings.number("cluster.telemetry.gossip_records", 1, std::numeric_limits<uint32_t>::max()))
    out.telemetry_gossip_records = static_cast<size_t>(*value);
  if (const auto value = ms("cluster.telemetry.min_ttl_ms")) out.telemetry_min_ttl = *value;
  if (const auto value = ms("cluster.roster_flush_ms")) out.roster_flush_every = *value;
  if (const auto value = ms("cluster.cpu_report_ms")) out.cpu_report_every = *value;
  if (const auto value = ms("cluster.thread_restart_ms")) out.thread_restart_backoff = *value;
  if (const auto value = ms("cluster.thread_restart_max_ms")) out.thread_restart_backoff_max = *value;
  if (const auto value = ms("cluster.clock_probe_ms")) out.clock_probe_deadline = *value;
  if (const auto value = ms("cluster.clock_sample_ms")) out.clock_sample_lifetime = *value;
  if (const auto value = ms_or_zero("cluster.certificate_warning_ms")) out.certificate_warning = *value;
  if (const auto value = ms("cluster.punch.attempt_ms")) out.punch_attempt_timeout = *value;
  if (const auto value = ms("cluster.punch.pause_ms")) out.punch_retry_pause = *value;
  if (const auto value = settings.number("cluster.punch.attempts", 1, 1000)) out.punch_attempts = static_cast<int>(*value);
  if (const auto value = settings.number("cluster.paths.workers", 1, 256)) out.path_workers = static_cast<size_t>(*value);
  if (const auto value = settings.number("cluster.paths.observers", 1, 256)) out.path_observers = static_cast<size_t>(*value);
  if (const auto on = settings.toggle("cluster.external_ip.enabled")) out.connectivity.external_ip.enabled = *on;
  if (const auto host = settings.text("cluster.external_ip.host")) out.connectivity.external_ip.host = *host;
  if (const auto family = settings.choice("cluster.external_ip.family", {"any", "v4", "v6"}))
    out.connectivity.external_ip.family = *family == "v4" ? reach::AddressFamily::v4 : *family == "v6" ? reach::AddressFamily::v6 : reach::AddressFamily::any;
  if (const auto value = ms("cluster.external_ip.timeout_ms")) out.connectivity.external_ip.timeout = *value;
  if (const auto value = ms_or_zero("cluster.external_ip.peer_wait_ms")) out.connectivity.external_ip.peer_wait = *value;
  if (const auto refuse = settings.toggle("cluster.tls.relaxations.reach.external_ip.refuse")) out.connectivity.external_ip.refuse_classical = *refuse;
  auto& upnp = out.connectivity.upnp;
  if (const auto on = settings.toggle("cluster.upnp.enabled")) upnp.enabled = *on;
  if (const auto port = settings.number("cluster.upnp.external_port", 0, 65535)) upnp.external_port = static_cast<uint16_t>(*port);
  if (const auto value = ms("cluster.upnp.discovery_timeout_ms")) upnp.discovery_timeout = *value;
  if (const auto lease = settings.number("cluster.upnp.lease_seconds", 0, std::numeric_limits<uint32_t>::max()))
    upnp.lease_seconds = static_cast<uint32_t>(*lease);
  if (const auto on = settings.toggle("cluster.connectivity_check.enabled")) out.connectivity.check.enabled = *on;
  if (const auto value = ms("cluster.connectivity_check.timeout_ms")) out.connectivity.check.timeout = *value;
  if (const auto value = settings.number("cluster.max_frame", net::min_frame_size, net::max_frame_size)) out.max_frame = static_cast<size_t>(*value);
  if (const auto value = settings.number("cluster.memory_bytes", 1, std::numeric_limits<uint64_t>::max())) out.memory_bytes = *value;
  if (const auto value = settings.number("cluster.memory_limit_bytes", 0, std::numeric_limits<uint64_t>::max())) out.memory_limit_bytes = *value;
  if (const auto value = settings.number("cluster.shares.loader", 1, 999)) out.shares.loader = static_cast<uint32_t>(*value);
  if (const auto value = settings.number("cluster.shares.speculative", 1, 999)) out.shares.speculative = static_cast<uint32_t>(*value);
  if (const auto value = settings.number("cluster.shares.bound", 1, 999)) out.shares.bound = static_cast<uint32_t>(*value);
  if (out.shares.loader + out.shares.speculative > out.shares.bound)
    throw settings.refuse("cluster.shares.bound", "at least cluster.shares.loader and cluster.shares.speculative together");
  if (const auto name = settings.choice("cluster.path_class", {"public", "punchable", "relay_only"}))
    out.path_class = *name == "public"      ? membership::PathClass::public_path
                     : *name == "punchable" ? membership::PathClass::punchable
                                            : membership::PathClass::relay_only;
  if (const auto ceiling = settings.number("cluster.agree.notice_ceiling", 0, std::numeric_limits<uint32_t>::max()))
    out.agreement_notice_ceiling = static_cast<size_t>(*ceiling);
  if (const auto bound = settings.number("cluster.agree.notice_inline", 0, out.agreement_notice_ceiling))
    out.agreement_notice_inline = static_cast<size_t>(*bound);
  auto& tuning = out.agreement_tuning;
  if (const auto first = ms("cluster.agree.first_round_ms")) tuning.first_round = *first;
  if (const auto doublings = settings.number("cluster.agree.round_doublings", 0, 30)) tuning.round_doublings = static_cast<uint32_t>(*doublings);
  if (const auto jitter = settings.number("cluster.agree.retry_jitter_ms", 0, longest_ms)) tuning.retry_jitter = std::chrono::milliseconds(*jitter);
  if (const auto hold = settings.number("cluster.agree.move_hold_ms", 0, longest_ms)) tuning.move_hold = std::chrono::milliseconds(*hold);
  if (const auto wait = ms("cluster.agree.notice_wait_ms")) tuning.notice_wait = *wait;
  if (const auto wait = ms("cluster.agree.page_wait_ms")) tuning.page_wait = *wait;
  if (const auto window = settings.number("cluster.agree.found_window", 1, std::numeric_limits<uint32_t>::max()))
    tuning.found_window = static_cast<uint32_t>(*window);
  if (const auto batch = settings.number("cluster.agree.catch_up_batch", 1, std::numeric_limits<uint32_t>::max()))
    tuning.catch_up_batch = static_cast<size_t>(*batch);
  if (const auto entries = settings.number("cluster.agree.fast_path_entries", 0, std::numeric_limits<uint32_t>::max()))
    tuning.fast_path_entries = static_cast<size_t>(*entries);
  if (const auto moves = settings.number("cluster.agree.registers_moves", 0, std::numeric_limits<uint32_t>::max()))
    tuning.registers_moves = static_cast<uint32_t>(*moves);
  auto& socket = out.peer_socket;
  if (const auto on = settings.toggle("cluster.tcp.no_delay")) socket.no_delay = *on;
  if (const auto on = settings.toggle("cluster.tcp.keepalive")) socket.keepalive = *on;
  const auto int_most = static_cast<uint64_t>(std::numeric_limits<int>::max());
  if (const auto idle = settings.number("cluster.tcp.keepalive_idle_s", 1, int_most)) socket.keepalive_idle = std::chrono::seconds(*idle);
  if (const auto interval = settings.number("cluster.tcp.keepalive_interval_s", 1, int_most)) socket.keepalive_interval = std::chrono::seconds(*interval);
  if (const auto count = settings.number("cluster.tcp.keepalive_count", 1, int_most)) socket.keepalive_count = static_cast<int>(*count);
  if (const auto name = settings.text("cluster.tcp.congestion_control")) socket.congestion_control = *name;
  if (const auto attempts = settings.number("cluster.ping.attempts", 1, std::numeric_limits<uint32_t>::max()))
    out.ping_attempts = static_cast<uint32_t>(*attempts);
  if (const auto floor = ms("cluster.ping.floor_ms")) out.ping_attempt_floor = *floor;
  if (const auto pause = ms("cluster.ping.pause_ms")) out.ping_retry_pause = *pause;
  if (const auto reroutes = settings.number("cluster.reroutes", 0, std::numeric_limits<uint32_t>::max())) out.max_reroutes = static_cast<uint32_t>(*reroutes);
  if (const auto warm = settings.toggle("cluster.channels.warm_on_miss")) out.channel_warm_on_miss = *warm;
  if (const auto punch = ms("cluster.punch_ms")) out.punch_window = *punch;
  if (const auto reprobe = ms("cluster.reprobe_ms")) out.reprobe_while_incapable = *reprobe;
  if (const auto variable = settings.text("cluster.custody.passphrase_env")) {
    out.custody = identity::KeySource::passphrase_variable(environment, *variable);
  } else if (const auto credential = settings.text("cluster.custody.credential")) {
    const auto directory = settings.text("cluster.custody.credentials_dir").value_or("");
    out.custody =
        directory.empty() ? identity::KeySource::systemd_credential(*credential, environment) : identity::KeySource::systemd_credential(*credential, directory);
  }
  const auto ca = settings.path_of("cluster.identity.ca");
  const auto certificate = settings.path_of("cluster.identity.certificate");
  const auto alone = settings.toggle("cluster.identity.no_cluster_key").value_or(false);
  if (ca.has_value() != certificate.has_value())
    throw settings.refuse(ca ? "cluster.identity.ca" : "cluster.identity.certificate", "given with the other: the CA and the certificate go together");
  if (alone && !certificate) throw settings.refuse("cluster.identity.no_cluster_key", "set only with a CA and a certificate");
  if (certificate) {
    try {
      out.ca_certificate = identity::Certificate::from_pem(read_file(settings, "cluster.identity.ca", *ca, false));
    } catch (const ConfigError&) {
      throw;
    } catch (const std::exception&) {
      throw settings.refuse("cluster.identity.ca", "a PEM certificate");
    }
    try {
      out.certificate = identity::Certificate::from_pem(read_file(settings, "cluster.identity.certificate", *certificate, false));
    } catch (const ConfigError&) {
      throw;
    } catch (const std::exception&) {
      throw settings.refuse("cluster.identity.certificate", "a PEM certificate");
    }
    out.use_cluster_key = !alone;
  }
  return out;
}

std::vector<identity::Revocation> node_revocations(const Settings& settings) {
  const auto path = settings.path_of("cluster.identity.revocations");
  if (!path) return {};
  const auto bytes = read_file(settings, "cluster.identity.revocations", *path, true);
  try {
    return identity::decode_revocations(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  } catch (const std::exception&) {
    throw settings.refuse("cluster.identity.revocations", "a revocations file");
  }
}

}  // namespace dannan::config
