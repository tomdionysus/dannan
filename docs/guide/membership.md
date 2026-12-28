# Membership, the agreed roster, and partitions

## The roster

Every node keeps a **roster**: a record for each node it knows of, itself first. A record says where
the node is (host, port, its candidates for level 0 paths), its failure domain, its capabilities
(inbound, relay), its incarnation, and its **adverts**: small values a hosted system sets on its own
node (its capacity, the slots it serves, its health) and Dannan carries without reading.

Rosters spread by **gossip**. Every heartbeat (five seconds by default) a node exchanges its roster
with its seeds and the peers it knows; each merges what it is sent, the newer record winning. A
change to a node's own record (a new advert, say) can also be pushed straight to every peer
(dannan::Nodes::advertise with a deadline), for a hosted system that must know its peers hold it.

Which copy wins. A record carries the wall time its node last changed it (`seen_unix_ms`). Between
gossiped or direct copies the newer one wins. A record from the node itself, its handshake or a push on
its own connection, also replaces a held copy whose stamp is ahead of this node's wall: gossip carries no
signature, so a copy stamped far ahead, by a member forging it or by a node whose clock once ran fast,
could otherwise pin the node's address, adverts and failure domain until the node's own wall caught up.
For the same reason a gossiped stamp, and a stamp loaded from the roster file, is held to this node's
wall plus `RosterLimits::stamp_tolerance` (a minute by default, in `NodeConfig::roster_limits`). A held
stamp at or behind the wall is honest, so a handshake carrying an older copy (the record as it was when the
handshake began) never undoes newer gossip. The bounded exception: a node whose wall runs ahead of this
one's, by less than the tolerance, has its gossip held ahead of this wall, and a stale handshake of its can
replace that copy until the next exchange; it stops once this wall passes the held stamp. What the node said
on its own connection is never undone that way: a direct copy it stamped before its last direct word, off a
connection begun no later than that word was heard, proves the node alive and changes nothing else. A node that
is leaving has no next exchange, so its goodbye rests on this. A connection begun after the last word counts
whatever its stamp, so a node restarted with its clock behind is heard at once. A node whose
wall runs further ahead than the tolerance has its stamps held back, so two of its changes reaching a
peer within one millisecond of the peer's wall keep the first until the next. A member re-sending forged
stamps alternates with the owner's word; signed records end that. In
certificate mode a node's id is pinned at the handshake, so a wrong address isolates a node and never
impersonates it; in key mode every key holder is trusted with every record. Owner-signed records are on
the 0.17.0 list.

A node is **active** while it has been heard of within `dead_after` (thirty seconds), directly or by
gossip. One not heard of for that long leaves the active roster but is still known; one not heard of
for `forget_after` (thirty days) is forgotten. A roster watch (dannan::Nodes::watch) tells each silence longer
than `dead_after` as a `left`, and the return as a `joined`, even when both fell between two of the node's own
looks at its roster.

Why gossip and no master: there is nothing to elect, nothing to fail over, and a node behind a NAT
that can reach one peer reaches them all.

## The agreed roster

Absence is not leaving. A node that is down for an hour is still a member: the cluster must still
count it when it asks whether it has a majority. So beside the roster each node keeps the **agreed
roster**: every node seen to join, which only an operator's **retire** takes out
(dannan::Nodes::retire), never silence.

## Votes

Each member of the agreed roster has a **vote**. Only voting members are counted.

- A node gives up its vote when it **drains** (`Readiness::drain`) and when it **stops cleanly**
  (`Node::stop` says so before it closes, waiting up to `leave_notice`, one second by default). Its
  own reading counts it at once; its record carries `dannan.leaving` so peers hear it within a
  gossip round. A node that starts again votes again.
- An operator can **stand down** a silent member (dannan::Nodes::stand_down): it stays in the
  roster, on no side, until it is next seen to join. A member that is reachable is refused: it can
  drain itself. The answer is evidence: the outcome, how long the member was unheard, and the
  reading after.
- A **silence timeout** (`silent_vote_timeout`, `cluster.silent_vote_timeout_ms`) is off by default.
  Set, a member unheard for longer loses its vote in this node's reading until it is seen again.
  Its cost: a split that lasts longer than the timeout can give both sides a majority, and nodes set
  differently can read the same split differently.

So each member is **present** (voting, reachable), **draining** (reachable, not voting),
**departed** (neither) or **silent** (voting, not reachable). Only a silent member is evidence of a
split: from inside, a crash and a split look the same.

## Partitions

When the network splits, each side must know whether it is the majority. dannan::Nodes::partition
reads the agreed roster's voting members, and says one of four things:

- **whole**: every voting member is reachable. There is no split.
- **majority**: some are silent, and this node is with more than half of the voters, itself counted.
- **minority**: some are silent, and this node is with half or fewer. An even split is a minority on
  both sides, so neither acts as the whole cluster.
- **leaving**: this node has given up its vote and acts for nobody.

It names the silent, the departed and the draining. Every hosted system reads the same rule, so they
never disagree about which side they are on. A crash is read within `dead_after` and one telemetry
interval; dannan::Nodes::watch_partition hears each change of reading, of the voters, and of who is
silent or departed.

Why the agreed roster and not the active one: if absence shrank the count, two halves of a split
could each count only themselves and both call themselves a majority. Why a vote is given up before
it is said: a node that leaves while it still counts would turn the rest into an even split.

The limit: a join, or a member's return to voting, is seen at once on the side that sees it, so
nodes joined or returned during a split can give both sides a majority. Join and return nodes to a
whole cluster.

The hybrid clock is judged against the members not departed: a departed member's last clock offset
is no evidence, so a node left alone among departed members still issues stamps.

## Where to read on

- dannan::Nodes: the roster, adverts, the partition reading, retire, stand_down.
- dannan::RosterChange and dannan::AdvertChange: watching the roster and one advert.
