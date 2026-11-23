# Dannan

Dannan is the network layer of the Cluster Stack: the virtual PHY and MAC a set of nodes run on,
on any mix of home hardware and rented cloud and behind any NAT. It carries frames between nodes
and knows who the nodes are; it stores nothing. A hosted system (Dagda, the store; Lugh, Mimir,
Kvasir, Louhi, Lir, Macha) runs on a node through its Context.

This reference documents every public declaration of the headers held to the documentation gate:
from 0.12.0 a release is tagged only once everything it adds or changes is documented here, and
the rest of the public API joins as the backfill reaches it (TODO/ACTIVE.md, "Documentation").

## Where to start

- A node binary's main: dannan::supervise::run_node_program, in supervise/node_program.h.
- A node's readiness and health: dannan::status::Readiness.
- The clocks every component is given: dannan::contract::TimeSource and dannan::contract::WallClock.
- Running programs: dannan::supervise::ProcessCommands.
- Limits on callers: dannan::listen::RateLimiter and dannan::listen::Backoff.
- Stored passwords: dannan::identity::make_password.
- Large transfer buffers: dannan::sched::BufferPool.

The concept guides (the model: nodes, membership, founding, the clocks, delivery, settings, faults
and evidence) and the worked examples under examples/ join this reference as they are written.
