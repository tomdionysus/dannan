# Configuring a node binary

Every node binary in the stack (dannan-node, lir-node, lugh, louhi, mimir-node, kvasir-node, macha
and the rest) reads its settings with one reader, `dannan::config` (`dannan/config/config.h`), in
one pattern. The maintainer, 2026-11-20: YAML is the source of truth, and flags and environment
variables may override any key.

## The layers

Each layer overrides the one before:

1. the binary's defaults;
2. the YAML file: `--config <path>`, or `$<PREFIX>_CONFIG`;
3. `secrets.yaml` beside that file (`Reader::secrets_name`, empty for none), in the same shape, for
   what should not sit in the main file;
4. the environment: `<PREFIX>_<KEY>`;
5. the command line: `--<key>`.

The reader records which layer gave each value. A value that cannot be used is refused in the
same words whichever layer gave it, naming the key and the source: the file's path, the
variable or the flag. A key in a file that no setting reads is reported, since it is most likely
a misspelling.

## Blocks a binary reads itself

Some settings are structured: a plugin's block, a list of records. A binary declares such a key
as a node setting (`Setting::Kind::node`, from 0.13.0) and reads it whole as yaml-cpp's node with
`Settings::node("source.route53")`. The reader warns about nothing under a node setting, and gives
it no flag or variable: a block has no form for either, and declaring one is refused. The whole
file, with `secrets.yaml` merged over it (maps key by key, anything else replaced), is
`Settings::document()`. Flat settings are read as before; for those, a variable or flag still
overrides the file, so read them through the typed reads, not the document.

## Names

A setting is named once, by its YAML key. The flag and the variable are made from that key the
same way in every binary:

| | Rule | `log.level` | `listen.port` |
|---|---|---|---|
| YAML | dotted key; each dot is one level of nesting | `log: {level: info}` | `listen: {port: 7437}` |
| flag | `--`, then the key with `.` and `_` as `-` | `--log-level` | `--listen-port` |
| variable | the project's prefix, `_`, then the key in upper case with `.` and `-` as `_` | `KVASIR_LOG_LEVEL` | `DANNAN_LISTEN_PORT` |

The prefix is the project's name in upper case, not the binary's: lugh-node's variables are
`LUGH_...`, mimir-node's `MIMIR_...` and dannan-node's `DANNAN_...`, which is how every deployed
unit already works. A list is a YAML list, a repeated flag, or a variable split on commas and whitespace. A
toggle is `true` or `false`; the flag alone means `true`.

A binary may leave a setting off the command line or out of the environment, such as a secret
that should not appear in `ps` output. It never gives one under a name other than these.

A list whose items may hold a comma or whitespace is not offered as a variable: a variable is
split on both, and there is no escape. Kvasir's argon2id credentials are an example
(`m=..,t=..,p=..`). Such a list comes from YAML, and a secret one from `secrets.yaml`; a repeated
flag, where the binary offers one, carries each item whole.

## Shared settings

These keys mean the same in every binary:

| Key | Values | Parsed by |
|---|---|---|
| `log.level` | `debug`, `info`, `warn`, `error` (and `all`), any case | `dannan::status::parse_log_level` |
| `log.format` | `text` or `json`, any case | `dannan::status::parse_log_format` |

A setting that two binaries both need is added here, so it is named once for the stack.

## Node settings

Every binary that runs a Dannan node takes the same node settings, read by one piece of code
(`dannan/config/node_settings.h`, from 0.11.0): `add_node_settings(reader, "LIR")` adds them to
the binary's reader, and `node_config(settings, environment, read_key)` makes the `dannan::NodeConfig`, reading
`cluster.key` through the root's `ClusterKeyReader` (from 0.15.0: the root's
`identity::load_cluster_key` over its file system, Hash and Kdf, so the settings name no algorithm;
`cluster.key` given with no reader is refused). A root that keeps a store from 0.14 loads the same
file again as v1 (SHA-256 and `cluster_key_v1`) for the store's key. That load is a bridge (the
maintainer, 2026-12-06): it logs WARN once at startup naming the store; the store's migration
re-encrypts it under a key derived from v2 (`dagda/storage/2`, `louhi/storage/2`), after which the
root stops loading v1, and the release after that removes the v1 path. They live under
`cluster.*`, a section no hosted system uses for its own listener (the maintainer, 2026-11-22),
so a binary's own `listen.*` or `mqtt.*` never meets them:

| Key | Values |
|---|---|
| `cluster.key` | the cluster key file |
| `cluster.bootstrap` | a list of `HOST:PORT` seeds |
| `cluster.state` | the state directory |
| `cluster.name`, `cluster.domain` | the node's name and failure domain |
| `cluster.relay` | toggle: forward circuits for others (on by default from 0.13.0) |
| `cluster.list` | toggle: keep the cluster's list, its chain and the operator's desk (off; nothing reads the list yet, [the guide](guide/founding.md)) |
| `cluster.listen.address`, `.port`, `.advertise` | where it listens, and the host peers dial |
| `cluster.listen.inbound` | `yes`, `no` or `auto` |
| `cluster.heartbeat_ms` | the heartbeat; liveness is six of them |
| `cluster.path_class` | `public`, `punchable` or `relay_only`; none: classified |
| `cluster.punch_ms`, `cluster.reprobe_ms` | a punch's window; the reprobe while incapable |
| `cluster.agree.notice_inline` | bytes a commit notice carries inline (4096), up to the ceiling |
| `cluster.agree.recover_alone` | the operator's statement that no other node can have counted this node's promises (off): a cluster of one that lost its roster store, founded again by this act; refused where another node is known; logged at WARN and shown in Status ([the guide](guide/founding.md#losing-state-and-recovering-alone-0160)) |
| `cluster.agree.notice_ceiling` | the most a notice carries inline, sent or taken (16384); alike on every node |
| `cluster.agree.first_round_ms`, `.round_doublings` | an attempt's first wait for answers (250), doubled attempt by attempt up to this many times (16, at most 30). It decides when an attempt goes on without a replica that moves nothing; an accept already sent is not given up then, but lives to its change's deadline |
| `cluster.agree.retry_jitter_ms` | the ceiling on a retry's random pause (50); 0: 1 ms, unjittered |
| `cluster.agree.move_hold_ms` | how long a slot's writers give way after the last step of a move of it (500); 0: they do not |
| `cluster.agree.notice_wait_ms`, `.page_wait_ms` | how long a commit notice waits for its answer (2000); a recovery's or repair's page from one replica (1000) |
| `cluster.agree.found_window`, `.catch_up_batch` | slots founded at once (16); names read in one recovery or repair read (256) |
| `cluster.agree.fast_path_entries` | name lists the fast path remembers, the oldest forgotten first (65536); 0: no fast path |
| `cluster.agree.registers_moves` | how many moved sets one `Registers` call follows (8) |
| `cluster.tcp.no_delay`, `.keepalive` | no Nagle (yes); keepalive (yes), on every peer socket |
| `cluster.tcp.keepalive_idle_s`, `.keepalive_interval_s`, `.keepalive_count` | the first probe after this many idle seconds (60), then every this many (15), dropped after this many unanswered (4) |
| `cluster.ping.attempts`, `.floor_ms`, `.pause_ms` | a health ping waits the liveness window over this many attempts (3), at least the floor (100), and the pause between them (50) |
| `cluster.dead_after_ms`, `.forget_after_ms` | unheard this long, a peer leaves the active roster (six heartbeats unless given); is forgotten (30 days) |
| `cluster.leave_notice_ms` | how long a clean stop waits for its peers to hear it give up its vote (1000; 0 says nothing) |
| `cluster.silent_vote_timeout_ms` | unheard this long, a voting member loses its vote in this node's partition reading until seen again (0: never, the default); a split longer than it can give both sides a majority |
| `cluster.telemetry_ms`, `.observation_ms` | between telemetry samples (10000); between observation windows (60000, 0: none) |
| `cluster.connect_timeout_ms`, `.exchange_budget_ms` | a dial (2500), ended at that bound whatever stage it is in; a peer's answer to the node's own exchanges (30000) |
| `cluster.exchange_parallel` | how many of a membership pass's exchanges run at once (32; at least 1, and 1 is one peer at a time): a peer that does not answer holds back no other until that many wait on their budgets |
| `cluster.dial_back_ms`, `.reprobe_capable_ms` | between dial-back probes, at least (10000); between inbound probes while capable (one hour) |
| `cluster.health_hold_ms` | how long a worse health holds before it is advertised (10000) |
| `cluster.hlc_max_ahead_ms`, `.clock_offset_ms` | how far ahead a peer's stamp may be (5000); how far a peer's clock may differ before it counts against this node (2000) |
| `cluster.control_no_progress_ms`, `.data_no_progress_ms` | how long a call may make no progress, per lane (0: no bound) |
| `cluster.answer_progress_ms` | how often a node tells a caller which of its requests moved here since it was last told (default 100; 0: never, as a 0.15 node); keep it well under every caller's no-progress bound and `cluster.agree.first_round_ms`. A request whose handler notes no step, or that is still queued, is not told, so its caller's bound cuts it. At most one report per session in each interval, 8 bytes for each request that moved, and none when nothing did |
| `cluster.retire_linger_ms` | how long a retired session, once both ends have said so and nothing is left, waits for the peer to close after shutting its own sending side (default `cluster.dead_after_ms`; 0: closed outright, as a 0.15 node). Past it the session closes and the node counts it (`retire_lingers_cut` in `Node::traffic()`) |
| `cluster.max_frame` | bytes in one frame on the wire, 4096 to 4194304 (262144) |
| `cluster.memory_bytes`, `.memory_limit_bytes` | the retained-memory budget (768 MiB); a ceiling on all the node's memory (0: none) |
| `cluster.shares.loader`, `.speculative`, `.bound` | what background work keeps while foreground never stops, in thousandths of a worker's turns, a link's bytes, a gate's time and the memory budget: loader's (100) and speculative's (100), at least 1 each; the most the two may be raised to together by a system that is behind (500, at most 999). See [running](running.md) |
| `cluster.telemetry.floor_ms`, `.gossip_ms`, `.gossip_records`, `.min_ttl_ms` | the shortest sampling interval (250); the most often telemetry is gossiped (1000); records in one gossip (64); the least a gossiped record lives (60000, or twice dead_after) |
| `cluster.roster_flush_ms`, `.cpu_report_ms` | between roster and counter flushes (1000); between a thread's CPU reports (5000) |
| `cluster.thread_restart_ms`, `.thread_restart_max_ms` | a failed loop thread's first restart wait (1000), doubling to this (60000) |
| `cluster.clock_probe_ms` | the longest a clock probe waits (2000, or the heartbeat when shorter) |
| `cluster.clock_sample_ms` | how long a clock probe's answer is believed (60000): a peer with none newer counts as not yet probed, so a mended clock is back once a silent peer's old answers are |
| `cluster.certificate_warning_ms` | how long before its certificate expires the node says degraded (seven days) |
| `cluster.external_ip.enabled`, `.host`, `.family`, `.timeout_ms` | learn the address the internet sees (no): from the direct public peers first, the address a majority of them saw this node's probe dial come from; from this lookup service (icanhazip.com, held to the same no-RSA rule) only when no peer can say; over `any`, `v4` or `v6`, waiting at most this long (3000) |
| `cluster.external_ip.peer_wait_ms` | how long after start a node with no capable peer waits for one before it calls the lookup (10000; 0: at once) |
| `cluster.tls.relaxations.reach.external_ip.refuse` | refuse the lookup service's classical (WebPKI ECDSA) certificate (no): otherwise taken under the Relaxation `reach.external_ip` with a WARN at each lookup; the key exchange is the Suite's hybrid either way. A program's own Relaxations are `tls.relaxations.<name>.refuse`, through `supervise::add_relaxation_setting` |
| `cluster.upnp.enabled`, `.external_port`, `.discovery_timeout_ms`, `.lease_seconds` | map the listen port on the gateway by UPnP (no); the gateway's port (0: the listen port); how long discovery waits (2000); how long the gateway keeps the mapping (0: until it is removed) |
| `cluster.connectivity_check.enabled`, `.timeout_ms` | dial this node's own external address to check it is reachable (no), waiting at most this long (3000) |
| `cluster.punch.attempt_ms`, `.pause_ms`, `.attempts` | one punch connect's wait (700); the pause between connects (100); punches tried through one broker while they cross (3) |
| `cluster.paths.workers`, `.observers` | threads that make paths (2); peers asked how they see this node, to classify its path (2) |
| `cluster.channels.warm_on_miss` | whether a publish that finds no route to a subscriber pings it to warm one (yes) |
| `cluster.reroutes` | how many times a call refused by a session retiring under it is routed again (3) |
| `cluster.tcp.congestion_control` | a congestion control by name where the platform offers a choice (bbr); empty: the system's |

A span (`*_ms`) is any positive number of milliseconds a timer can hold (from 0.13.0; a day was the
ceiling before).
| `cluster.custody.passphrase_env`, `.credential`, `.credentials_dir` | the key custody's source; `credentials_dir` is `$CREDENTIALS_DIRECTORY` unless given |
| `cluster.identity.ca`, `.certificate`, `.revocations`, `.no_cluster_key` | certificates |

Flags and variables follow the rule above: `--cluster-listen-port` and `LIR_CLUSTER_LISTEN_PORT`.
Nothing is required by the reader itself: whether a state or a key must be given is the
binary's rule. dannan-node takes them under `DANNAN_`, with its own `status_ms`, `echo_ms`,
`seconds`, `init_custody` and `show_identity` beside them.
