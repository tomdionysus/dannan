# The nanny-code audit, 2026-11-29

The maintainer's ruling (2026-11-29): no nanny code. A library refuses, restricts or decides policy
for its caller only where a protocol or safety invariant requires it; anything else that limits
what a caller can do is an option the caller sets, with a permissive default. "If it needs to be
secure, give options for it to be secure." Prompted by the HTTP client's default-deny of
loopback, link-local and private addresses, which came from Lugh's own outbound guard and was made
every caller's default in the HTTP core's draft without asking.

The whole tree was read (five reviewers over net/, listen/ identity/ encoding/, agree/ membership/
placement/ contract/, reach/ sched/ status/, and node/ supervise/ config/ storage/ json/ tools/),
plus the designs written on 2026-11-29. Each item: where, what it does, the option that replaces it
(default in brackets). The genuine invariants that stay are listed at the end.

## The maintainer's answers (2026-11-29)

- All of it is fixed now, in 0.13.0, before the HTTP core and the DNS client (they build on the
  listener and TLS code); the UPnP bound first. 0.13.0 changes the ABI already, so the stack
  repins once.
- Outbound TLS verifies chain and name by default, with an off switch (chain only, record the
  verdict and carry on, off, pinned fingerprints).
- Decoding is lenient by default (padding, whitespace, malformed escapes accepted); canonical is
  an option for token comparisons.

## Where it stands (2026-12-01)

Done: every item of section A (1 to 35), section B whole (feature/settable-values, 2026-12-01:
each value an option with its old value as the default, most also a `cluster.*` node setting in
docs/config.md), section C's zlib bound, and section D (the UPnP bound). Section C's HTTP, DNS
and SSH items land with those features.

Kept from section B, and why: the custody and counter files' names inside the state directory.
The directory is the caller's (`NodeConfig::state_path`); the names in it are Dannan's on-disk
layout, which a restart and every tool (dannan-custody, dannan-node) find by, not a restriction
on what a caller can do.

## A. Refusals a caller cannot get past (worst first)

1. listen/connector.h:70-74, connector.cpp:105: outbound TLS verification cannot be turned off,
   and no fingerprint pinning. -> `ClientTls::verify {chain_and_name, chain_only, record_only, none}`
   [chain_and_name], `pinned_sha256`.
2. listen/connector.cpp:96-105, :294: `trust` mandatory, a bundle with no certificates refused, no
   CA directory. -> optional trust, a directory as well as a file [the system's].
3. listen/certificates.h:43: the listener's TLS floor defaults to 1.3, turning away TLS 1.2
   clients. -> [tls12], as the connector.
4. listen/certificates.cpp:132-134, connector.cpp:100: TLS 1.0 and 1.1 cannot be enabled; no
   maximum. -> `TlsVersion` gains tls10 and tls11, `TlsPolicy::maximum`, `security_level`.
5. listen/certificates.cpp:128-166, connector.cpp:96-121: ciphers, TLS 1.3 suites, groups,
   signature algorithms and OpenSSL's security level not settable. -> optional fields [OpenSSL's].
6. listen/certificates.cpp:73-84: an encrypted private key refused. -> a passphrase callback
   [none: refused as now].
7. listen/stream.cpp:126-133: SNI always the verified name, none to an IP, partial wildcards always
   off. -> `ClientTls::sni`, `host_flags` [as now].
8. reach/paths.h:189, paths.cpp:1197: a node relays for nobody unless asked. -> `relay` [true],
   `max_data_circuits` stays the budget.
9. node.cpp:735 (reach/inbound.cpp:118-134): a node with inbound=no and no reachable seed refuses
   to start. -> a warning; `refuse_unreachable_cluster` [false].
10. net/client.cpp:427-429, 1487-1495: after a failed dial every call to that peer fails at once
    ("in retry backoff") for 250 ms doubling to 4 s. -> `dial_backoff` (zero: off), and a call in
    backoff waits and dials rather than failing [wait].
11. net/channel.h:173, session.cpp:507, 545: the wire-version choice is not passed through, so a
    node with a cluster key and a certificate cannot say "certificates only". ->
    `versions` on client and server options [whatever the credentials prove].
12. sched/class_gate.cpp:23: cpu_target capped at one core's share, refused above 1; with 0.5 by
    default, background work is paced on a 16-core host. -> any positive target, 0 no pacing [0].
13. sched/worker_pool.cpp:280-283: loader and speculative work rests even with nothing contending.
    -> pace only when contended [true].
14. sched/retained_memory.cpp:67: the foreground and loader reserves cannot be 0. -> allowed
    (control and reassembly stay nonzero: a deadlock invariant).
15. identity/key_custody.cpp:125, :174: an empty passphrase refused (Argon2id itself accepts one).
    -> allowed.
16. identity/key_custody.cpp:178: the node key always ES256. -> `node_key_algorithm` [es256].
17. identity/argon2.h:32-37: the cost ceiling applied to costs the caller chose, not only to stored
    ones. -> the ceiling on decoding only.
18. identity/signing.cpp:183: RSA moduli under 2048 bits always false. -> `min_modulus_bits`
    [1024]; the 8192 cap and exponent checks stay. Superseded 2026-11-30: the maintainer's
    no-RSA rule refuses RS256 outright in 0.12.3 and removes `verify_rs256` from 0.13.0.
19. supervise/command.cpp:39, 133-135, 100: commands get only PATH and LC_ALL, a fixed PATH, mode
    0600 output. -> `environment`, `search_path`, `output_mode` [as now].
20. supervise/command.cpp:210: a command's whole process group always killed. ->
    `kill_group_on_exit` [true].
21. supervise/command.cpp:265: negative nice refused (the kernel already refuses the unprivileged).
    -> -20 to 19.
22. supervise/node_program.cpp:329-360: signal policy forced (HUP always reload, a second signal a
    hard exit 1). -> `signals`, `second_signal_hard_stop`, `ignore_sigpipe` [as now].
23. supervise/node_program.cpp:291-294: io_threads capped at 256, drain at 24 h, node.seconds at a
    year. -> the type's own limits.
24. config/node_settings.cpp:92: every cluster.*_ms setting refused past 24 h. -> wider.
25. config/config.cpp:285-289: a secrets.yaml beside the config read always, fixed name. ->
    `secrets_name` ["secrets.yaml"], empty for none.
26. membership/membership.cpp:42: forget_after silently raised to 2 x dead_after. -> taken as given.
27. membership/membership.cpp:34-36: the local roster file capped at 65536 nodes and 16 MiB, so a
    larger cluster cannot persist its roster. -> constructor options.
28. membership/node_record.h:47-50: the node's own adverts capped (64, 256 B keys, 1 KiB values) as
    well as gossip's. -> a cluster-wide roster option read by setters and decoder alike [as now].
29. agree/agreement.h:180: set_notice_inline throws above 16 KiB, and receivers refuse past it. ->
    a node setting for the ceiling both sides read [16 KiB, the maintainer's].
30. status/telemetry.cpp:26-27, 320, 483: persisted telemetry capped at 1024 records and 16 MiB,
    and a file past it dropped whole at load. -> constructor options [generous, or none].
31. status/events.h:39: at most 32 event kinds, past it a throw. -> a parameter or a growing table.
32. status/log.h:98: a full AsyncSink always drops. -> `on_full {drop, block}` [drop].
33. reach/external_ip.cpp:30, 52, connectivity.cpp:203, 215: the external address IPv4 only. ->
    IPv6 too, `family` [any].
34. encoding/base.h:83-103: base64 and base32 decode canonical text only. -> a lenient mode
    [canonical for token APIs: the maintainer's call, below].
35. encoding/percent.cpp:41: a malformed escape throws. -> `{refuse, literal}` [refuse: the
    maintainer's call, below].

## B. Hard-coded values a caller cannot set (move to options, current values as defaults)

- agree/: `first_round` 250 ms and its 16 doublings; the retry jitter ceiling 50 ms; notices' 2 s;
  the pager's 1 s per replica; found()'s window of 16; recovery's and repair's batch of 256; the
  fast-path cache of 65536, cleared whole when full (should evict per entry); Registers' 8 moves.
- contract/hlc.h:184: the HLC's reserve fixed at 2 s while max_ahead is settable (derive it).
- net/: the per-session message and reassembly caps exist in SessionOptions but are never passed
  through; the outbound queue caps (512 replies, 256 messages, 128 MiB, the small reserve); the
  best-effort thresholds (64 KiB, 1 MiB); TCP options forced (nodelay, keepalive 60/15/4, BBR,
  SO_REUSEADDR); max_pre_auth defaulting to 8 (raise to 256); ping attempts, retry pause, 3
  reroutes, the ordered queue's control quarter; fanout's unasked warm-up ping on a miss.
- listen/: stop_accepting's 5 s; backlog, SO_REUSEPORT and IPV6_V6ONLY; harden_process all or
  nothing; durable files' mode; custody and counter paths.
- node and config: dead_after fixed at 6 heartbeats, and most NodeConfig timings not exposed as
  settings; telemetry gossip at 64 records and a 60 s minimum TTL; telemetry floors (250 ms, 1 s);
  the clock probe's deadline (min(heartbeat, 2 s)); the certificate expiry warning's 7 days; the
  node's loop timings (thread restart backoff, roster flush, CPU reports); the drain's exit code.
- status/ and sched/: thread CPU thresholds and levels; boot skew tolerance 60 s; memory_limit's
  1 MiB floor; BufferPool's reuse factor.
- reach/: the external IP lookup host (injectable, not settable); UPnP's TCP only, its description,
  never replacing a stale mapping of its own; the paths' punch attempts, observers, workers and
  timeouts.
- tools/: dannan-node's 4 io threads, telemetry interval tied to the heartbeat, 5 s echo deadline;
  tools/ci.sh's -j $(nproc) with no override; dannan-custody credential-only.

## C. The designs of 2026-11-29 (not yet coded): corrected

- HTTP core: no address refused by default (done, the maintainer's decision); redirects an option
  [not followed]; no answer limit unless set; certificate verification on, with an off switch;
  `default_headers` empty by default (done in the design, 2026-11-29).
- SSH (0.15.0): no refusal of ssh-rsa or any algorithm beyond what Dannan implements; which to
  offer is the caller's option.
- DNS client: the 8-CNAME chase a setting.
- zlib: `max_output` [none] rather than 64 MiB; a preset dictionary an option.
- Atomic commit: older-wins aborting oneself is the first slice's simplification, not a rule.

## D. A missing bound found on the way (the opposite of nanny code)

- reach/upnp.cpp:124-133: a LAN device's Content-Length is trusted and resized to, uncapped: a
  hostile SSDP responder makes the node allocate what it likes. A bug; capped, with a setting.

## Kept: genuine invariants

Wire formats and bounds on a peer's untrusted input (frames, handshakes, gossip and roster
decoding, names and values on the wire, the agreement wire, relay flow control); CASPaxos safety
(a store catching up refuses to vote, the table fingerprint, a set that no longer serves refuses,
a transfer's versions, the one-name rule until atomic commit, max_ancestry and max_summary, empty
sets); authentication (cluster keys, certificates, revocations, "dialled X, reached Y", a pushed
record the sender's own); the STARTTLS injection defence; AES-GCM's checks; create-never-replace for
custody; a rollback counter that never goes down; ignoring X-Forwarded-For from untrusted peers;
the scheduling laws (reserves under the thread count, the reassembly reserve); SHA-1DC's refusal
(plain sha1() remains); access by capability; SO_NOSIGPIPE.
