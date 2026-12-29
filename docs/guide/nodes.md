# Nodes and identity

A Dannan cluster is a set of **nodes**: processes, one per machine as a rule, each with a state
directory of its own. A node is a dannan::Node; the system it hosts (Dagda, Lugh, Mimir and the
rest) sees it only through its dannan::Context.

## What a node is

A node has an **id**, sixteen random bytes made the first time it starts and kept in its state
directory (`node-id`), so it is the same node across restarts. It also has a **durability epoch**,
made fresh by every process. Peers compare the two: the same id with a new epoch is a restart, not
a reconnect, and a peer that held state for the old process knows to treat it as gone.

The state directory holds everything the node must keep: the lock that stops two processes using
it at once, the id, the roster, telemetry, the inbound answer, and, with key custody, the sealed
keys and counters. Two nodes never share one.

A process may run several nodes, of one cluster or of several (one daemon on two clusters, say). Give
each its own state directory, port, cluster key and root dannan::Ports; they may share an io context.
What the Ports name (the clock, the files, the log, the cryptography) must outlive the io context's
threads, not the node alone: a stopped node's last waits may still read its clock there. So declare
them before the io context, or stop it and join its threads before they go; a node ended and made again on an io
context that runs on keeps its first Ports, or leaves them alive.
Nodes hold nothing in common beyond what their roots hand them: no roster, log line or stop of one
reaches another.

## How nodes prove who they are

By a **cluster key**, a secret every node of the cluster holds (`cluster.key`): a node that knows it is
a member.

Or by **certificates**: the cluster's CA (`dannan-ca`) issues each node a certificate over
its own key, naming its id. The node's private key never leaves its **key custody**
(`cluster.custody.*`), sealed under a systemd credential or a passphrase. A revoked certificate is
refused everywhere once the revocation has spread. Node zero (the all-zero id) is no node's:
a certificate naming it is never issued, loaded or accepted. A cluster can move from the key to
certificates while running, with both accepted meanwhile (`use_cluster_key`).

The same CA can certify a service's TLS port (`dannan-ca issue-listener`): a certificate that
names no node, so it never joins a cluster, and lets the cluster's own clients trust the port
through the CA alone. It is revoked by its serial (`dannan-ca revoke --serial N`, no `--node`); a
client wires its revocations into `listen::ClientTls::revoked` and refuses a revoked server.

A port with clients that take only classical TLS (browsers, for now) serves two certificates: the
post-quantum one (`<name>.tls.certificate` and `.key`) and, beside it, an ECDSA one
(`<name>.tls.classical_certificate` and `.classical_key`, given together; `listen::CertificatePaths`
`classical_chain` and `classical_key`). Each handshake gets the one the client's signature algorithms
allow. A client served the ECDSA certificate is let in under the Relaxation `certificate`, with a WARN
per handshake, counted in `ListenerCounters::classical_certificates`; refusing it turns away only
those clients. A reload swaps both pairs or neither, and an RSA key in either is refused.

A groups list relaxed to a classical group (under the Relaxation `groups`) keeps the hybrid in a tuple of
its own: `X25519MLKEM768/X25519:P-256`, not `X25519MLKEM768:X25519:P-256`. Within one tuple (`:`) OpenSSL 3.5
takes whichever group the caller sent a key share for, so a caller able to do the hybrid whose share is
X25519 would get X25519; after a `/` the classical groups are used only by a caller that cannot do the hybrid.

Both are proofs within wire version 5, the only one 0.16.0 speaks. A node of 0.15 or earlier cannot talk
to one of 0.16.0, so every node of a cluster stops and restarts together (docs/upgrading.md).

## Crypto is the root's choice

A node does no cryptography of its own choosing. Its composition root makes a dannan::crypto::Suite
(dannan::crypto::openssl::StandardSuite is the stack's: ML-DSA-65 node keys, X25519MLKEM768, AES-256-GCM,
HKDF, HMAC and SHA-384) and hands it to the node, `Node(io, suite, config)`, or to
run_node_program. Key custody makes, seals and signs with the Suite's algorithms; a node key of
another algorithm is refused at open.

Custody written before 0.15.0 (version 1: an ES256 or Ed25519 key, HKDF-SHA256) is not opened. Stop
the node and run `dannan-custody upgrade` once with the same credential or passphrase: it keeps the
node's id and seal root, makes a new ML-DSA-65 node key, and re-seals the node-local counters. A
0.14 revocation set (`identity/revocations`, DNNREV01) was signed under the CA the restart replaces
and is no longer read: the upgrade moves it to `identity/revocations.v1` and says so, and the node
starts with none. A certified node then needs a certificate over its new key, from the new CA.

`dannan-ca` signs through the Suite too: the CA's key is the Suite's identity algorithm, and
certificates and revocations are made by its Certificates. A node checks its own certificate and
every revocation through the same port, and a cluster is one algorithm: a CA or node key of another
is refused. Revocations are signed under a new label from 0.15.0, so one made by an earlier
`dannan-ca` is refused; revoke again with the new one. A hosted system that sealed data under a
node-local key re-seals it once: `derive_local_v1(label)` gives the key 0.14 derived (HKDF-SHA256),
`derive_local(label)` the new one. `derive_local_v1`, `crypto::Suite::kdf_v1` and `identity::cluster_key_v1`
stay through 0.16.x, for reading existing state until it is re-sealed.

Why both: the cluster key is one file to copy and nothing to run, right for a small cluster of
machines one person owns. Certificates let one node be removed without changing every other node's
secret.

## Reachable before ready

A node starts in an order that matters. Its control plane comes up first, so peers can reach it and
tell it apart from a node that is down. Then whatever it recovers (its planes, declared by the hosted
system) is marked ready, one by one. Only then is it ready. dannan::status::Readiness holds this, and
after startup it holds the node's **health** too: ready, degraded, draining or not ready, the worst
of its checks. A node's record advertises its health, and placement passes over nodes that are
draining or not ready.

## Where to read on

- dannan::NodeConfig: every setting a node is built with.
- dannan::Context: what a hosted system sees.
- dannan::status::Readiness: startup and health.
- dannan::supervise::run_node_program: a node binary's main, the usual way to run one.
