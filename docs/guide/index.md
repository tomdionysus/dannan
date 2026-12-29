# Dannan

Dannan is the core layer of the Tir stack, which is soft-cluster distributed computing: it forms a
cluster out of any mix of home hardware and rented cloud, behind any NAT, and keeps it formed while
nodes come and go, for a while or for good, as normal operation. It keeps only what a node needs to
be one. [The rules](../rules.md) it is gated on say what that means. A hosted system (Dagda, the store; Lugh, Mimir,
Kvasir, Louhi, Lir, Macha) runs on a node through its Context.

This reference documents every public declaration of the headers held to the documentation gate:
from 0.12.0 a release is tagged only once everything it adds or changes is documented here, and
the rest of the public API joins as the backfill reaches it (TODO/ACTIVE.md, "Documentation").

## The model

Read these first: each says what Dannan does and why.

- [Nodes and identity](nodes.md): what a node is, how it proves who it is, reachable before ready.
- [Membership](membership.md): the roster, gossip, the agreed roster, partitions.
- [Founding and agreement](founding.md): slots, the genesis set, founding a space.
- [Admission](admission.md): a slot's set follows the cluster's members.
- [Registers and transactions](transactions.md): one name changed, or several together, all or none.
- [The clocks](clocks.md): steady time, wall time, and the hybrid logical clock's rules.
- [Calls and channels](delivery.md): message types, and the four delivery kinds.
- [Deadlines, faults and evidence](faults.md): the shape of every asynchronous answer.
- [Settings and running a node](settings.md): the reader's layers, cluster.*, and the helper.
- [The admin kit](admin.md): a service's admin API, its credentials, lists and streams.

## Where to start in the reference

- A hosted system's view of its node: dannan::Context.
- A node and its configuration: dannan::Node and dannan::NodeConfig.
- A node binary's main: dannan::supervise::run_node_program, in supervise/node_program.h.
- A node's readiness and health: dannan::status::Readiness.
- The clocks every component is given: dannan::contract::TimeSource and dannan::contract::WallClock.
- Running programs: dannan::supervise::ProcessCommands.
- Limits on callers: dannan::listen::RateLimiter and dannan::listen::Backoff.
- Stored passwords: dannan::identity::make_password.
- Large transfer buffers: dannan::sched::BufferPool.
- A service's admin API: dannan::admin::Api, dannan::admin::Common and dannan::admin::TokenVerifier.
- An HTTP API or dashboard: dannan::http::Server, dannan::http::Router and dannan::http::Exchange.
- A file, or any source of bytes, answered over HTTP: dannan::http::Exchange::serve, dannan::http::Representation and
  dannan::http::FileSource; a directory of them: dannan::http::StaticSite.
- Conditional requests, and the fields a cache reads: dannan::http::evaluate, dannan::http::Validators,
  dannan::http::CacheControl and dannan::http::add_vary.
- Parts of a file or any source of bytes (Range): dannan::http::Exchange::serve, and dannan::http::parse_ranges by itself.
- An answer compressed for who accepts it: dannan::http::Compression, in dannan::http::ServeOptions and dannan::http::StaticSiteOptions; the
  negotiation by itself is dannan::http::choose_encoding. Off until a media type is named. Do not compress an answer that holds a secret beside what the
  client sent: its length tells the secret (the BREACH attack).
- URLs that let whoever holds them do one thing until a time (signed downloads): dannan::http::UrlSigner.
- A connection handed over to another protocol (HTTP/1.1 Upgrade): dannan::http::Exchange::upgrade, dannan::http::Upgrader
  and dannan::http::UpgradedStream.
- Name lookups: dannan::dns::Resolver.

The concept guides (the model: nodes, membership, founding, the clocks, delivery, settings, faults
and evidence) and the worked examples under examples/ join this reference as they are written.
