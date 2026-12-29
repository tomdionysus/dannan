//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The node settings every node binary in the stack shares (0.11.0; asked by Lir, Kvasir, Louhi
// and Mimir; the maintainer ruled their section cluster.*): one list of keys, flags and variables
// by docs/config.md's rule under each project's prefix, read into a NodeConfig in the reader's
// words, so no binary keeps a copy.

#include <gtest/gtest.h>

#include <fstream>

#include "dannan/config/node_settings.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/environment.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::config {
namespace {

class NoEnvironment final : public Environment {
 public:
  std::optional<std::string> get(const std::string&) const override { return std::nullopt; }
};

const Setting* setting(const Reader& reader, const std::string& key) {
  for (const auto& one : reader.settings)
    if (one.key == key) return &one;
  return nullptr;
}

TEST(NodeSettings, EachKeyIsUnderClusterWithItsFlagAndTheProjectsVariable) {
  Reader reader;
  add_node_settings(reader, "LIR");
  for (const auto* key : {"cluster.key",
                          "cluster.bootstrap",
                          "cluster.state",
                          "cluster.name",
                          "cluster.domain",
                          "cluster.relay",
                          "cluster.list",
                          "cluster.listen.address",
                          "cluster.listen.port",
                          "cluster.listen.advertise",
                          "cluster.listen.inbound",
                          "cluster.heartbeat_ms",
                          "cluster.path_class",
                          "cluster.punch_ms",
                          "cluster.reprobe_ms",
                          "cluster.custody.passphrase_env",
                          "cluster.custody.credential",
                          "cluster.custody.credentials_dir",
                          "cluster.identity.ca",
                          "cluster.identity.certificate",
                          "cluster.identity.revocations",
                          "cluster.identity.no_cluster_key",
                          "cluster.agree.notice_inline",
                          "cluster.agree.recover_alone",
                          "cluster.agree.notice_ceiling",
                          "cluster.agree.first_round_ms",
                          "cluster.agree.round_doublings",
                          "cluster.agree.retry_jitter_ms",
                          "cluster.agree.move_hold_ms",
                          "cluster.agree.notice_wait_ms",
                          "cluster.agree.page_wait_ms",
                          "cluster.agree.found_window",
                          "cluster.agree.catch_up_batch",
                          "cluster.agree.fast_path_entries",
                          "cluster.agree.registers_moves",
                          "cluster.tcp.no_delay",
                          "cluster.tcp.keepalive",
                          "cluster.tcp.keepalive_idle_s",
                          "cluster.tcp.keepalive_interval_s",
                          "cluster.tcp.keepalive_count",
                          "cluster.tcp.congestion_control",
                          "cluster.ping.attempts",
                          "cluster.ping.floor_ms",
                          "cluster.ping.pause_ms",
                          "cluster.reroutes",
                          "cluster.channels.warm_on_miss",
                          "cluster.dead_after_ms",
                          "cluster.forget_after_ms",
                          "cluster.telemetry_ms",
                          "cluster.connect_timeout_ms",
                          "cluster.exchange_budget_ms",
                          "cluster.exchange_parallel",
                          "cluster.dial_back_ms",
                          "cluster.reprobe_capable_ms",
                          "cluster.health_hold_ms",
                          "cluster.hlc_max_ahead_ms",
                          "cluster.clock_offset_ms",
                          "cluster.observation_ms",
                          "cluster.control_no_progress_ms",
                          "cluster.data_no_progress_ms",
                          "cluster.answer_progress_ms",
                          "cluster.retire_linger_ms",
                          "cluster.max_frame",
                          "cluster.memory_bytes",
                          "cluster.memory_limit_bytes",
                          "cluster.shares.loader",
                          "cluster.shares.speculative",
                          "cluster.shares.bound",
                          "cluster.telemetry.floor_ms",
                          "cluster.telemetry.gossip_ms",
                          "cluster.telemetry.gossip_records",
                          "cluster.telemetry.min_ttl_ms",
                          "cluster.roster_flush_ms",
                          "cluster.cpu_report_ms",
                          "cluster.thread_restart_ms",
                          "cluster.thread_restart_max_ms",
                          "cluster.clock_probe_ms",
                          "cluster.clock_sample_ms",
                          "cluster.certificate_warning_ms",
                          "cluster.external_ip.enabled",
                          "cluster.external_ip.host",
                          "cluster.external_ip.family",
                          "cluster.external_ip.timeout_ms",
                          "cluster.tls.relaxations.reach.external_ip.refuse",
                          "cluster.upnp.enabled",
                          "cluster.upnp.external_port",
                          "cluster.upnp.discovery_timeout_ms",
                          "cluster.upnp.lease_seconds",
                          "cluster.connectivity_check.enabled",
                          "cluster.connectivity_check.timeout_ms",
                          "cluster.punch.attempt_ms",
                          "cluster.punch.pause_ms",
                          "cluster.punch.attempts",
                          "cluster.paths.workers",
                          "cluster.paths.observers",
                          "cluster.leave_notice_ms",
                          "cluster.silent_vote_timeout_ms",
                          "cluster.external_ip.peer_wait_ms",
                          "cluster.clock_sample_ms",
                          "cluster.agree.recover_alone"})
    EXPECT_NE(setting(reader, key), nullptr) << key;
  EXPECT_EQ(reader.settings.size(), 98u);
  const auto* port = setting(reader, "cluster.listen.port");
  ASSERT_NE(port, nullptr);
  EXPECT_EQ(port->flag, "--cluster-listen-port");
  EXPECT_EQ(port->variable, "LIR_CLUSTER_LISTEN_PORT");
  const auto* env = setting(reader, "cluster.custody.passphrase_env");
  ASSERT_NE(env, nullptr);
  EXPECT_EQ(env->flag, "--cluster-custody-passphrase-env");
  EXPECT_EQ(env->variable, "LIR_CLUSTER_CUSTODY_PASSPHRASE_ENV");
  EXPECT_EQ(setting(reader, "cluster.relay")->kind, Setting::Kind::toggle);
  EXPECT_EQ(setting(reader, "cluster.bootstrap")->kind, Setting::Kind::list);
}

// The commit notice's inline bound (0.13.0): defaulted, set, and held to its ceiling.
TEST(NodeSettings, TheNoticeInlineBoundIsSetAndHeldToItsCeiling) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  EXPECT_EQ(node_config(reader.read({}), none).agreement_notice_inline, agree::default_notice_inline);
  EXPECT_FALSE(node_config(reader.read({}), none).agreement_recover_alone) << "the statement is never a default";
  EXPECT_TRUE(node_config(reader.read({"--cluster-agree-recover-alone"}), none).agreement_recover_alone);
  EXPECT_FALSE(node_config(reader.read({}), none).keep_list) << "nothing reads the list yet";
  EXPECT_TRUE(node_config(reader.read({"--cluster-list"}), none).keep_list);
  EXPECT_EQ(node_config(reader.read({"--cluster-agree-notice-inline", "16384"}), none).agreement_notice_inline, 16384u);
  EXPECT_EQ(node_config(reader.read({"--cluster-agree-notice-inline", "0"}), none).agreement_notice_inline, 0u);
  EXPECT_THROW(node_config(reader.read({"--cluster-agree-notice-inline", "16385"}), none), ConfigError);
  // The ceiling is the node's (0.13.0, the audit): raised, the bound may follow it.
  const auto raised = node_config(reader.read({"--cluster-agree-notice-ceiling", "65536", "--cluster-agree-notice-inline", "65536"}), none);
  EXPECT_EQ(raised.agreement_notice_ceiling, 65536u);
  EXPECT_EQ(raised.agreement_notice_inline, 65536u);
}

// Background work's shares (0.16.0): a tenth each and a half together unless set, never nothing, and never past the bound.
TEST(NodeSettings, BackgroundWorksSharesAreSetAndBounded) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto unset = node_config(reader.read({}), none).shares;
  EXPECT_EQ(unset.loader, 100u);
  EXPECT_EQ(unset.speculative, 100u);
  EXPECT_EQ(unset.bound, 500u);
  const auto set =
      node_config(reader.read({"--cluster-shares-loader", "300", "--cluster-shares-speculative", "50", "--cluster-shares-bound", "350"}), none).shares;
  EXPECT_EQ(set.loader, 300u);
  EXPECT_EQ(set.speculative, 50u);
  EXPECT_EQ(set.bound, 350u);
  EXPECT_THROW(node_config(reader.read({"--cluster-shares-loader", "0"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-shares-speculative", "0"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-shares-bound", "1000"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-shares-bound", "199"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-shares-loader", "401"}), none), ConfigError);
}

// Agreement's pacing and bounds are the node's (0.13.0, the audit): defaulted as before, each set,
// and each held to what the runtime can use.
TEST(NodeSettings, AgreementsTuningIsSetAndBounded) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto defaults = node_config(reader.read({}), none).agreement_tuning;
  EXPECT_EQ(defaults.first_round, agree::first_round);
  EXPECT_EQ(defaults.round_doublings, 16u);
  EXPECT_EQ(defaults.retry_jitter, std::chrono::milliseconds(50));
  EXPECT_EQ(defaults.move_hold, std::chrono::milliseconds(500));
  EXPECT_EQ(defaults.notice_wait, std::chrono::milliseconds(2000));
  EXPECT_EQ(defaults.page_wait, std::chrono::milliseconds(1000));
  EXPECT_EQ(defaults.found_window, 16u);
  EXPECT_EQ(defaults.catch_up_batch, 256u);
  EXPECT_EQ(defaults.fast_path_entries, 65536u);
  EXPECT_EQ(defaults.registers_moves, 8u);
  const auto set =
      node_config(reader.read({"--cluster-agree-first-round-ms",  "40", "--cluster-agree-round-doublings", "30",   "--cluster-agree-retry-jitter-ms",   "0",
                               "--cluster-agree-move-hold-ms",    "0",  "--cluster-agree-notice-wait-ms",  "9000", "--cluster-agree-page-wait-ms",      "300",
                               "--cluster-agree-found-window",    "1",  "--cluster-agree-catch-up-batch",  "4096", "--cluster-agree-fast-path-entries", "0",
                               "--cluster-agree-registers-moves", "0"}),
                  none)
          .agreement_tuning;
  EXPECT_EQ(set.first_round, std::chrono::milliseconds(40));
  EXPECT_EQ(set.round_doublings, 30u);
  EXPECT_EQ(set.retry_jitter, std::chrono::milliseconds(0));
  EXPECT_EQ(set.move_hold, std::chrono::milliseconds(0));
  EXPECT_EQ(set.notice_wait, std::chrono::milliseconds(9000));
  EXPECT_EQ(set.page_wait, std::chrono::milliseconds(300));
  EXPECT_EQ(set.found_window, 1u);
  EXPECT_EQ(set.catch_up_batch, 4096u);
  EXPECT_EQ(set.fast_path_entries, 0u);
  EXPECT_EQ(set.registers_moves, 0u);
  for (const auto& bad : std::vector<std::vector<std::string>>{{"--cluster-agree-first-round-ms", "0"},
                                                               {"--cluster-agree-round-doublings", "31"},
                                                               {"--cluster-agree-page-wait-ms", "0"},
                                                               {"--cluster-agree-found-window", "0"},
                                                               {"--cluster-agree-catch-up-batch", "0"}})
    EXPECT_THROW(node_config(reader.read(bad), none), ConfigError) << bad[0];
}

// The rest of the connectivity (0.13.1, Macha's ask): UPnP, the self check and the external
// address lookup's wait, defaulted as NodeConfig's, each set, and each held to what the field holds.
TEST(NodeSettings, ConnectivityIsSetAndBounded) {
  Reader reader;
  add_node_settings(reader, "MACHA");
  NoEnvironment none;
  reader.environment = &none;
  const auto defaults = node_config(reader.read({}), none).connectivity;
  EXPECT_FALSE(defaults.upnp.enabled);
  EXPECT_EQ(defaults.upnp.external_port, 0u);
  EXPECT_EQ(defaults.upnp.discovery_timeout, std::chrono::milliseconds(2000));
  EXPECT_EQ(defaults.upnp.lease_seconds, 0u);
  EXPECT_FALSE(defaults.check.enabled);
  EXPECT_EQ(defaults.check.timeout, std::chrono::milliseconds(3000));
  EXPECT_EQ(defaults.external_ip.timeout, std::chrono::milliseconds(3000));
  EXPECT_FALSE(defaults.external_ip.refuse_classical);
  EXPECT_EQ(defaults.external_ip.peer_wait, std::chrono::milliseconds(10000));
  const auto set = node_config(reader.read({"--cluster-upnp-enabled=yes", "--cluster-upnp-external-port", "65535", "--cluster-upnp-discovery-timeout-ms", "750",
                                            "--cluster-upnp-lease-seconds", "4294967295", "--cluster-connectivity-check-enabled=yes",
                                            "--cluster-connectivity-check-timeout-ms", "1500", "--cluster-external-ip-timeout-ms", "9000",
                                            "--cluster-tls-relaxations-reach-external-ip-refuse=yes", "--cluster-external-ip-peer-wait-ms", "0"}),
                               none)
                       .connectivity;
  EXPECT_TRUE(set.upnp.enabled);
  EXPECT_EQ(set.upnp.external_port, 65535u);
  EXPECT_EQ(set.upnp.discovery_timeout, std::chrono::milliseconds(750));
  EXPECT_EQ(set.upnp.lease_seconds, 4294967295u);
  EXPECT_TRUE(set.check.enabled);
  EXPECT_EQ(set.check.timeout, std::chrono::milliseconds(1500));
  EXPECT_EQ(set.external_ip.timeout, std::chrono::milliseconds(9000));
  EXPECT_TRUE(set.external_ip.refuse_classical);
  EXPECT_EQ(set.external_ip.peer_wait, std::chrono::milliseconds(0));
  for (const auto& bad : std::vector<std::vector<std::string>>{{"--cluster-upnp-external-port", "65536"},
                                                               {"--cluster-upnp-discovery-timeout-ms", "0"},
                                                               {"--cluster-upnp-lease-seconds", "4294967296"},
                                                               {"--cluster-connectivity-check-timeout-ms", "0"},
                                                               {"--cluster-external-ip-timeout-ms", "0"}})
    EXPECT_THROW(node_config(reader.read(bad), none), ConfigError) << bad[0];
}

// Peer sockets' options are the node's (0.13.0, the audit): defaulted as before, each set.
TEST(NodeSettings, PeerSocketOptionsAreSet) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto defaults = node_config(reader.read({}), none).peer_socket;
  EXPECT_TRUE(defaults.no_delay);
  EXPECT_TRUE(defaults.keepalive);
  EXPECT_EQ(defaults.keepalive_idle, std::chrono::seconds(60));
  EXPECT_EQ(defaults.keepalive_interval, std::chrono::seconds(15));
  EXPECT_EQ(defaults.keepalive_count, 4);
  EXPECT_EQ(defaults.congestion_control, "bbr");
  const auto set =
      node_config(reader.read({"--cluster-tcp-no-delay=no", "--cluster-tcp-keepalive=no", "--cluster-tcp-keepalive-idle-s", "7",
                               "--cluster-tcp-keepalive-interval-s", "3", "--cluster-tcp-keepalive-count", "9", "--cluster-tcp-congestion-control=cubic"}),
                  none)
          .peer_socket;
  EXPECT_FALSE(set.no_delay);
  EXPECT_FALSE(set.keepalive);
  EXPECT_EQ(set.keepalive_idle, std::chrono::seconds(7));
  EXPECT_EQ(set.keepalive_interval, std::chrono::seconds(3));
  EXPECT_EQ(set.keepalive_count, 9);
  EXPECT_EQ(set.congestion_control, "cubic");
  EXPECT_EQ(node_config(reader.read({"--cluster-tcp-congestion-control="}), none).peer_socket.congestion_control, "");
  EXPECT_THROW(node_config(reader.read({"--cluster-tcp-keepalive-idle-s", "0"}), none), ConfigError);
}

// The health ping's pacing and the reroutes are the node's (0.13.0, the audit).
TEST(NodeSettings, PingPacingAndReroutesAreSet) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto defaults = node_config(reader.read({}), none);
  EXPECT_EQ(defaults.ping_attempts, 3u);
  EXPECT_EQ(defaults.ping_attempt_floor, std::chrono::milliseconds(100));
  EXPECT_EQ(defaults.ping_retry_pause, std::chrono::milliseconds(50));
  EXPECT_EQ(defaults.max_reroutes, 3u);
  const auto set = node_config(
      reader.read({"--cluster-ping-attempts", "5", "--cluster-ping-floor-ms", "20", "--cluster-ping-pause-ms", "7", "--cluster-reroutes", "0"}), none);
  EXPECT_EQ(set.ping_attempts, 5u);
  EXPECT_EQ(set.ping_attempt_floor, std::chrono::milliseconds(20));
  EXPECT_EQ(set.ping_retry_pause, std::chrono::milliseconds(7));
  EXPECT_EQ(set.max_reroutes, 0u);
  EXPECT_THROW(node_config(reader.read({"--cluster-ping-attempts", "0"}), none), ConfigError);
  EXPECT_TRUE(defaults.channel_warm_on_miss);
  EXPECT_FALSE(node_config(reader.read({"--cluster-channels-warm-on-miss=no"}), none).channel_warm_on_miss);
}

// NodeConfig's timings and sizes are settings (0.13.0, the audit), and dead_after may be given
// apart from the heartbeat's six beats.
TEST(NodeSettings, TheNodesTimingsAndSizesAreSet) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  using std::chrono::milliseconds;
  EXPECT_EQ(node_config(reader.read({"--cluster-heartbeat-ms", "1000"}), none).dead_after, milliseconds(6000));
  EXPECT_EQ(node_config(reader.read({"--cluster-heartbeat-ms", "1000", "--cluster-dead-after-ms", "2500"}), none).dead_after, milliseconds(2500));
  const auto set = node_config(
      reader.read({"--cluster-forget-after-ms=11", "--cluster-telemetry-ms=12", "--cluster-connect-timeout-ms=13", "--cluster-exchange-budget-ms=14",
                   "--cluster-dial-back-ms=15", "--cluster-reprobe-capable-ms=16", "--cluster-health-hold-ms=17", "--cluster-hlc-max-ahead-ms=18",
                   "--cluster-clock-offset-ms=19", "--cluster-observation-ms=0", "--cluster-leave-notice-ms=0", "--cluster-control-no-progress-ms=21",
                   "--cluster-data-no-progress-ms=22", "--cluster-max-frame=65536", "--cluster-memory-bytes=1048576", "--cluster-memory-limit-bytes=2097152"}),
      none);
  EXPECT_EQ(set.forget_after, milliseconds(11));
  EXPECT_EQ(set.telemetry_interval, milliseconds(12));
  EXPECT_EQ(set.connect_timeout, milliseconds(13));
  EXPECT_EQ(set.exchange_budget, milliseconds(14));
  EXPECT_EQ(set.dial_back_min_interval, milliseconds(15));
  EXPECT_EQ(set.reprobe_while_capable, milliseconds(16));
  EXPECT_EQ(set.health_hold, milliseconds(17));
  EXPECT_EQ(set.hlc_max_ahead, milliseconds(18));
  EXPECT_EQ(set.clock_offset_bound, milliseconds(19));
  EXPECT_EQ(set.observation_interval, milliseconds(0));
  EXPECT_EQ(set.leave_notice, milliseconds(0)) << "0: a stop says nothing";
  EXPECT_EQ(node_config(reader.read({"--cluster-leave-notice-ms=23"}), none).leave_notice, milliseconds(23));
  EXPECT_EQ(set.silent_vote_timeout, std::nullopt) << "none unless set";
  EXPECT_EQ(node_config(reader.read({"--cluster-silent-vote-timeout-ms=24"}), none).silent_vote_timeout, milliseconds(24));
  EXPECT_EQ(node_config(reader.read({"--cluster-silent-vote-timeout-ms=0"}), none).silent_vote_timeout, std::nullopt) << "0: never";
  EXPECT_EQ(set.control_no_progress, milliseconds(21));
  EXPECT_EQ(set.data_no_progress, milliseconds(22));
  EXPECT_EQ(node_config(reader.read({}), none).session_limits.answer_progress, milliseconds(100)) << "reported every 100 ms unless set";
  EXPECT_EQ(node_config(reader.read({"--cluster-answer-progress-ms=37"}), none).session_limits.answer_progress, milliseconds(37));
  EXPECT_EQ(node_config(reader.read({"--cluster-answer-progress-ms=0"}), none).session_limits.answer_progress, milliseconds(0)) << "0: never";
  EXPECT_EQ(node_config(reader.read({}), none).session_limits.retire_linger, std::nullopt) << "the node's dead_after unless set";
  EXPECT_EQ(node_config(reader.read({"--cluster-retire-linger-ms=450"}), none).session_limits.retire_linger, milliseconds(450));
  EXPECT_EQ(node_config(reader.read({"--cluster-retire-linger-ms=0"}), none).session_limits.retire_linger, milliseconds(0)) << "0: closed outright";
  EXPECT_EQ(set.max_frame, 65536u);
  EXPECT_EQ(set.memory_bytes, 1048576u);
  EXPECT_EQ(set.memory_limit_bytes, 2097152u);
  EXPECT_THROW(node_config(reader.read({"--cluster-max-frame", "4095"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-max-frame", "4194305"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-connect-timeout-ms", "0"}), none), ConfigError);
  EXPECT_EQ(set.exchange_parallel, 32u) << "32 unless set";
  EXPECT_EQ(node_config(reader.read({"--cluster-exchange-parallel=3"}), none).exchange_parallel, 3u);
  EXPECT_EQ(node_config(reader.read({"--cluster-exchange-parallel=4294967295"}), none).exchange_parallel, 4294967295u);
  EXPECT_THROW(node_config(reader.read({"--cluster-exchange-parallel", "0"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-exchange-parallel", "4294967296"}), none), ConfigError);
  const auto paced = node_config(
      reader.read({"--cluster-telemetry-floor-ms=31", "--cluster-telemetry-gossip-ms=32", "--cluster-telemetry-gossip-records=33",
                   "--cluster-telemetry-min-ttl-ms=34", "--cluster-roster-flush-ms=35", "--cluster-cpu-report-ms=36", "--cluster-thread-restart-ms=37",
                   "--cluster-thread-restart-max-ms=38", "--cluster-clock-probe-ms=39", "--cluster-clock-sample-ms=40", "--cluster-certificate-warning-ms=0"}),
      none);
  EXPECT_EQ(paced.telemetry_floor, milliseconds(31));
  EXPECT_EQ(paced.telemetry_gossip_every, milliseconds(32));
  EXPECT_EQ(paced.telemetry_gossip_records, 33u);
  EXPECT_EQ(paced.telemetry_min_ttl, milliseconds(34));
  EXPECT_EQ(paced.roster_flush_every, milliseconds(35));
  EXPECT_EQ(paced.cpu_report_every, milliseconds(36));
  EXPECT_EQ(paced.thread_restart_backoff, milliseconds(37));
  EXPECT_EQ(paced.thread_restart_backoff_max, milliseconds(38));
  EXPECT_EQ(paced.clock_probe_deadline, milliseconds(39));
  EXPECT_EQ(paced.clock_sample_lifetime, milliseconds(40));
  EXPECT_EQ(paced.certificate_warning, milliseconds(0));
  const auto defaults = node_config(reader.read({}), none);
  EXPECT_EQ(defaults.telemetry_floor, milliseconds(250));
  EXPECT_EQ(defaults.telemetry_gossip_records, 64u);
  EXPECT_EQ(defaults.certificate_warning, std::chrono::hours(24 * 7));
  EXPECT_EQ(defaults.clock_sample_lifetime, milliseconds(60000));
  const auto lookup =
      node_config(reader.read({"--cluster-external-ip-enabled", "--cluster-external-ip-host", "ip.example.net", "--cluster-external-ip-family", "v6"}), none);
  EXPECT_TRUE(lookup.connectivity.external_ip.enabled);
  EXPECT_EQ(lookup.connectivity.external_ip.host, "ip.example.net");
  EXPECT_EQ(lookup.connectivity.external_ip.family, reach::AddressFamily::v6);
  EXPECT_THROW(node_config(reader.read({"--cluster-external-ip-family", "v5"}), none), ConfigError);
  const auto paths = node_config(reader.read({"--cluster-punch-attempt-ms=41", "--cluster-punch-pause-ms=42", "--cluster-punch-attempts=5",
                                              "--cluster-paths-workers=3", "--cluster-paths-observers=4"}),
                                 none);
  EXPECT_EQ(paths.punch_attempt_timeout, milliseconds(41));
  EXPECT_EQ(paths.punch_retry_pause, milliseconds(42));
  EXPECT_EQ(paths.punch_attempts, 5);
  EXPECT_EQ(paths.path_workers, 3u);
  EXPECT_EQ(paths.path_observers, 4u);
  EXPECT_THROW(node_config(reader.read({"--cluster-paths-workers", "0"}), none), ConfigError);
}

// A span past a day is taken (0.13.0, the audit): bounded by what a timer holds, and positive.
TEST(NodeSettings, ASpanMayBeLongerThanADay) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  EXPECT_EQ(node_config(reader.read({"--cluster-punch-ms", "864000000"}), none).punch_window, std::chrono::milliseconds(864000000));
  EXPECT_THROW(node_config(reader.read({"--cluster-punch-ms", "0"}), none), ConfigError);
  EXPECT_THROW(node_config(reader.read({"--cluster-punch-ms", "18446744073709551615"}), none), ConfigError);
}

// A host's own settings sit beside them, untouched.
TEST(NodeSettings, AHostsOwnSettingsStayBesideThem) {
  Reader reader;
  reader.settings.push_back({"mqtt.listen.port", Setting::Kind::value, "--mqtt-listen-port", "LIR_MQTT_LISTEN_PORT", "a port"});
  add_node_settings(reader, "LIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto settings = reader.read({"--mqtt-listen-port", "1883", "--cluster-listen-port", "7500"});
  EXPECT_EQ(settings.number("mqtt.listen.port", 0, 65535), 1883u);
  EXPECT_EQ(node_config(settings, none).port, 7500);
}

TEST(NodeSettings, TheyFillANodeConfig) {
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << "a long shared secret";
  Reader reader;
  add_node_settings(reader, "KVASIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto settings = reader.read({"--cluster-key",
                                     (dir.path() / "k").string(),
                                     "--cluster-state",
                                     (dir.path() / "state").string(),
                                     "--cluster-bootstrap",
                                     "192.0.2.10:7437",
                                     "--cluster-bootstrap",
                                     "192.0.2.11:7438",
                                     "--cluster-name",
                                     "n1",
                                     "--cluster-domain",
                                     "rack-2",
                                     "--cluster-relay",
                                     "--cluster-listen-address",
                                     "127.0.0.1",
                                     "--cluster-listen-port",
                                     "7600",
                                     "--cluster-listen-advertise",
                                     "192.0.2.20",
                                     "--cluster-listen-inbound",
                                     "no",
                                     "--cluster-heartbeat-ms",
                                     "500",
                                     "--cluster-path-class",
                                     "punchable",
                                     "--cluster-punch-ms",
                                     "4000",
                                     "--cluster-reprobe-ms",
                                     "9000"});
  const auto config = node_config(settings, none, test::cluster_key_reader());
  EXPECT_EQ(config.state_path, dir.path() / "state");
  ASSERT_TRUE(config.key);
  EXPECT_EQ(config.key->auth(), test::load_cluster_key(dir.path() / "k").auth());
  // The key is read only through the root's reader: none given, cluster.key is refused.
  EXPECT_THROW((void)node_config(settings, none), ConfigError);
  ASSERT_EQ(config.bootstrap.size(), 2u);
  EXPECT_EQ(config.bootstrap[1].host, "192.0.2.11");
  EXPECT_EQ(config.bootstrap[1].port, 7438);
  EXPECT_EQ(config.node_name, "n1");
  EXPECT_EQ(config.failure_domain, "rack-2");
  EXPECT_TRUE(config.relay);
  EXPECT_EQ(config.listen_host, "127.0.0.1");
  EXPECT_EQ(config.port, 7600);
  EXPECT_EQ(config.advertise_host, "192.0.2.20");
  EXPECT_EQ(config.inbound, reach::Inbound::no);
  EXPECT_EQ(config.heartbeat, std::chrono::milliseconds(500));
  // Liveness follows the heartbeat as NodeConfig's own defaults have it: six beats.
  EXPECT_EQ(config.dead_after, std::chrono::milliseconds(3000));
  EXPECT_EQ(config.path_class, membership::PathClass::punchable);
  EXPECT_EQ(config.punch_window, std::chrono::milliseconds(4000));
  EXPECT_EQ(config.reprobe_while_incapable, std::chrono::milliseconds(9000));
}

// Nothing is required: whether a state or a key must be given is the binary's rule (Mimir runs
// a cluster of one with neither). Nothing given leaves NodeConfig's defaults.
TEST(NodeSettings, NothingGivenLeavesTheDefaults) {
  Reader reader;
  add_node_settings(reader, "MIMIR");
  NoEnvironment none;
  reader.environment = &none;
  const auto config = node_config(reader.read({}), none);
  const NodeConfig defaults;
  EXPECT_TRUE(config.state_path.empty());
  EXPECT_EQ(config.port, defaults.port);
  EXPECT_EQ(config.listen_host, defaults.listen_host);
  EXPECT_EQ(config.heartbeat, defaults.heartbeat);
  EXPECT_EQ(config.dead_after, defaults.dead_after);
  EXPECT_FALSE(config.custody);
  EXPECT_FALSE(config.certificate);
  EXPECT_FALSE(config.key);
  EXPECT_TRUE(node_revocations(reader.read({})).empty());
}

// A value that cannot be used, and a pair given half, are refused in the reader's words.
TEST(NodeSettings, ABadValueOrAHalfPairIsRefused) {
  Reader reader;
  add_node_settings(reader, "LOUHI");
  NoEnvironment none;
  reader.environment = &none;
  try {
    (void)node_config(reader.read({"--cluster-listen-inbound", "maybe"}), none);
    FAIL() << "no refusal";
  } catch (const ConfigError& error) {
    EXPECT_NE(std::string(error.what()).find("--cluster-listen-inbound"), std::string::npos) << error.what();
  }
  EXPECT_THROW((void)node_config(reader.read({"--cluster-bootstrap", "no-port-here"}), none), ConfigError);
  EXPECT_THROW((void)node_config(reader.read({"--cluster-identity-ca", "/nowhere/ca.pem"}), none), ConfigError);
  EXPECT_THROW((void)node_config(reader.read({"--cluster-identity-no-cluster-key"}), none), ConfigError);
}

// The custody's passphrase comes from the environment given, when the custody is opened and not
// before; a variable unset or empty then is refused, named.
TEST(NodeSettings, TheCustodyPassphraseIsReadFromTheEnvironmentGivenWhenTheCustodyIsOpened) {
  Reader reader;
  add_node_settings(reader, "LIR");
  test::GivenEnvironment environment;
  reader.environment = &environment;
  const auto config = node_config(reader.read({"--cluster-custody-passphrase-env", "DANNAN_TEST_PASSPHRASE"}), environment);
  ASSERT_TRUE(config.custody);
  ASSERT_TRUE(config.custody->ask);
  const auto refused = [&] {
    try {
      (void)config.custody->ask();
    } catch (const std::runtime_error& error) {
      return std::string(error.what());
    }
    return std::string("no refusal");
  };
  EXPECT_NE(refused().find("DANNAN_TEST_PASSPHRASE is empty"), std::string::npos) << refused();
  environment.values["DANNAN_TEST_PASSPHRASE"] = "";
  EXPECT_NE(refused().find("DANNAN_TEST_PASSPHRASE is empty"), std::string::npos) << refused();
  environment.values["DANNAN_TEST_PASSPHRASE"] = "open sesame";
  const auto secret = config.custody->ask();
  const auto bytes = secret.reveal();
  EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "open sesame");
}

// The credential's directory is the setting's; else $CREDENTIALS_DIRECTORY in the environment
// given; else none, which opening the custody refuses.
TEST(NodeSettings, TheCredentialsDirectoryIsTheSettingsElseTheEnvironments) {
  Reader reader;
  add_node_settings(reader, "LIR");
  test::GivenEnvironment environment;
  reader.environment = &environment;
  const std::vector<std::string> named{"--cluster-custody-credential", "dannan-root"};
  const auto unset = node_config(reader.read(named), environment);
  ASSERT_TRUE(unset.custody);
  EXPECT_EQ(unset.custody->credential, "dannan-root");
  EXPECT_TRUE(unset.custody->credentials_directory.empty());
  environment.values["CREDENTIALS_DIRECTORY"] = "/run/credentials/lir.service";
  EXPECT_EQ(node_config(reader.read(named), environment).custody->credentials_directory, "/run/credentials/lir.service");
  auto both = named;
  both.insert(both.end(), {"--cluster-custody-credentials-dir", "/srv/credentials"});
  EXPECT_EQ(node_config(reader.read(both), environment).custody->credentials_directory, "/srv/credentials");
}

}  // namespace
}  // namespace dannan::config
