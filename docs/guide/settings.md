# Settings and running a node

## One reader, five layers

Every node binary of the stack reads its settings the same way (dannan::config::Reader), each layer
overriding the one before:

1. the binary's defaults;
2. a YAML file, named by `--config` (or `-c`), by a variable (`LUGH_CONFIG`), or a default path;
3. `secrets.yaml` beside it (`Reader::secrets_name`: another name, or empty for none), so secrets
   live in a file of their own;
4. the environment;
5. the command line.

A setting's YAML key is the source of truth, and its flag and variable are made from it:
`cluster.listen.port` is `--cluster-listen-port` and `LUGH_CLUSTER_LISTEN_PORT`. A value that
cannot be used is refused in the same words whichever layer gave it, naming that layer.

## The node settings

Every node binary takes the same node settings, all under `cluster.*`
(dannan::config::add_node_settings): the key, the seeds, the state directory, where to listen, the
heartbeat, level 0's settings, custody and certificates. No hosted system uses `cluster.*` for a
listener of its own, so the two never meet.

## A node binary's main

dannan::supervise::run_node_program is a node binary's main: one reader for the node settings, the
binary's own and the shared `log.*` and `node.*`, then io threads, the node, the binary's hosted root,
and the signals. The binary's main makes the crypto (a dannan::crypto::openssl::StandardSuite) and
passes its Suite in; the node is built with it:

- the first SIGTERM or SIGINT **drains**: the node reads draining (placement stops choosing it), the
  program's drain steps run within `node.drain_ms`, then it stops and exits 0;
- a second stops at once, exit 1;
- SIGHUP reloads (certificates, say) and never stops.

Its exit codes are the stack's: 0, 1 for a failure to start, 2 for a setting that cannot be used.

What a binary builds on the node's Context it drops while the node exists. A hosted root registers an `on_stop`
step for that, which runs before the node stops. What `ProgramSpec::prepare` built is a special case: if the node
then cannot start (its port is taken, say), the hosted root is never called, so there is no `on_stop` step.
`ProgramSpec::unprepare` is the step for that: it is called once, before the node is destroyed, whenever `prepare`
has returned and the hosted root is never called. **A binary that makes its store in `prepare` drops it in both.**

A binary whose stores must know they are new (a store that founds once and refuses to found again) sets
`ProgramSpec::custody_created`. `--init-custody` calls it once, with the node id, when it has made the node's key
custody; it is never called on `--show-identity` or a start. By the first start the id exists already, so a start
cannot tell a new node from one restarted: the hook is where the binary opens its stores fresh. If it throws, the
program exits 1. The custody stays made: a credential's root has already been printed, and running `--init-custody`
again refuses, so the binary founds its stores some other way.

Why one helper: every binary in the stack had written the same main, each slightly differently.
Now a binary's main is the helper and its own root, and an operator runs every binary the same way.

## Where to read on

- dannan::config::Reader and dannan::config::Settings.
- dannan::config::add_node_settings and dannan::config::node_config.
- dannan::supervise::run_node_program and dannan::supervise::ProgramSpec.
- docs/config.md: the naming rule and the shared keys.

## The examples

examples/settings.cpp, and examples/hosted_node.cpp: a hosted system on its Context as a node binary.

\include settings.cpp

\include hosted_node.cpp
