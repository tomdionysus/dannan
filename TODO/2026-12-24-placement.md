# Placement: no node special (design, 2026-12-24)

Status: draft for the coordinating session, then the maintainer. No code until he has read it.

The ruling (the maintainer, 2026-12-24, relayed by the coordinating session; ACTIVE.md Decisions, "0.16.0 waits
for placement"): 0.16.0 waits until placement is in it. The storage order of the same day: any number of nodes,
nodes come and go, nodes add redundancy and capacity, no node special and no permanent role special. Full
replication stays valid for small data every node reads. One design covers placement with transfer, the paged slot
move, an agreed retire with a safe-to-remove answer, capacity-weighted placement for several copies, and Registers
reading the slot advert. **The test: once every founder is retired, no node is special.**

Where things stand (0.15.0 and develop):

- A slot is served by the set its acceptors record. Only Agreement::transfer() moves it (agreement.h:627), and
  agree::Admission (admission.h:84-104) drives transfers towards a caller's Wanted set. A plain Node builds no
  Admission (node.cpp:842-864); only hosted programs do.
- Registers::serving(slot) answers the genesis set for a slot it has not learned (registers.cpp:117-121), and it
  learns only from refusals (126-131). It never reads the slot advert (agreement.h:623), which the page reader
  already uses before the genesis set (agreement.cpp:3501-3506).
- retire() and stand_down() are one operator's word on one node (context.h:229-246, agreed_roster.h:141-143).
- A transfer's accept names every name in the slot, bounded at agree::max_names 4096 (wire.h:27, refused at
  agreement.cpp:715). A set holds at most agree::max_replicas 64 nodes (wire.h:26).
- placement::by_capacity places by ownership boundaries in the 32-bit shard space (placement.h:34-83). With several
  copies, a join moves boundaries, not only what the newcomer wins.

So the genesis set stays special for life. A node that is new or restarted, once every founder has gone, cannot
find a moved slot. And no slot moves at all unless each hosted system wires Admission itself.

## 0. A durable acceptor store for Dannan's own spaces (open point i, answered)

Dannan has one acceptor store, agree::MemoryStore (memory_store.h:53), which holds everything in memory. Each
`serve()` caller chooses its acceptor store: hosts serve on Dagda's DurableStore, and a plain Node with no Dagda has
nothing durable. If the roster's acceptors were in memory, a whole-cluster restart (with or without a member dead)
would lose the roster, and every claim resting on it would fall. So this is new work, and first in the build
order: `agree::FileStore`, an AcceptorStore over the storage::FileSystem port, under the node's state directory.
It keeps each slot's record and each name's acceptor state in an append-only log with a snapshot, synced before an
answer is sent, as an acceptor's promise needs. It has a fake file system in its tests and a crash test at every
write. It is for Dannan's small spaces (the roster) and for a host that wants it. It holds registers, not bulk, so
it stays within "not a data store". Bulk stays the hosts' stores.

The parts come in the order they are to be built (0 first): 1, 2 and 6 make the founders not special; then 3 and 4; then 5.
Self-repair (7) builds on 1 and 2.

What 0, 1, 2 and 6 can do alone, before 3 and 5 land: the roster exists and is agreed; a new or restarted node
finds moved slots without the founders; retire_agreed marks a member retiring and removable reports on it. But
nothing moves a plain Node's slots off a retiring member until part 3. Until then a retire completes only in spaces
whose hosts wire Admission, and only for slots under 4,096 names until part 5. So the release order is 0, 1, 6, 3,
2, 4, 5, 7, built and tested in that order, all in 0.16.0. The founder-free test (section 8) runs only once all
are in.

## 1. The agreed roster

The roster space is served on the FileStore (part 0) on every node.

One register, in a space of Dannan's own (`dannan.roster`), holds the cluster's members:

| field | meaning |
|---|---|
| id | the node id |
| incarnation | from 1; raised when a retired node rejoins (section 7) |
| state | active, retiring, retired |
| weight | its capacity weight, a u64 (section 4) |
| domain | its failure domain, as membership already reads it |
| since | the roster version at which the state was set |

The value is versioned by the register. Every change is a compare-and-set on that version: join, retire,
weight, domain. So two writers never both win, and every node computes placement from the same input. Adverts,
liveness and the failure detector never feed placement. A node that is only away stays in, and a restart moves
nothing, as Admission already requires (admission.h:106-108). Self-repair (section 7) is the one path from absence
to the roster, and it goes through a committed write.

Size: a member's entry is about 60 bytes, so 1,000 members make about 60 KB. That is one value, fetched in pieces
past max_piece as any value is. It is small data that every node reads.

### Where the roster itself lives (open point a)

Two choices:

- **Full replication** (the coordinating session's lean): the roster's slot is served by every active member,
  up to max_replicas (64). Past 64, it is served by the 64 members highest by weighted rendezvous over the roster's
  key. Reads are local on every member. A write needs a majority of up to 64 nodes. Writes are rare: joins, retires
  and weight changes. A join is also a move of the roster's own slot onto the newcomer. The circularity remains
  only past 64, and there it does no harm: the roster's set is a function of the roster, and the set that holds
  the roster drives its own move.
- **Placed from itself**: the roster's slot is placed like any other (3 or 5 copies, from the roster's own value).
  Writes are cheap. But a member outside the set must fetch the roster before it can place anything, and it can
  find the set only through section 6. A founding has to be special-cased until the first write.

Recommendation: **full replication.** It is the maintainer's valid case for full copies: small, read by every node,
changed rarely. It makes every member able to place from local state, which no-node-special needs. And it needs no
special case: founding seeds the roster's set with the genesis set, and the first roster write adds every member.
The cost is a write quorum that grows with the cluster, to at most 33 of 64. That is acceptable for writes this
rare. A cluster that has lost a majority of its members cannot change its roster, which is correct.

### Founding and upgrade

A cluster founded on 0.16.0 writes the first roster (the genesis members, state active, weights proposed as in
section 4) as the founding's next step. A cluster upgraded from 0.15.0 founds its roster once every member
advertises the capability (section 9). The first node to see that writes the roster from the members it knows,
compare-and-set on the empty register, so only one founding wins.

## 2. The agreed retire and safe-to-remove

`Context::retire_agreed(node, deadline, done)` writes state retiring for `node`. It goes through any node on the
majority side, whether or not `node` is up. From that write on, placement wants `node` in no set, and Admission
moves each of its slots off (section 3).

`Context::removable(node, deadline, done)` answers evidence, never a boolean:

- per space: the slots whose recorded set still names `node`, with a count and the first few slots; the
  catch-ups still running; the moves refused, with why (a set without its majority stays, admission.h:92);
- per hosted holder (below): what it says it still holds on `node`;
- two facts, kept apart (Mimir, 2026-12-24):
  - `retirable`: no committed set in any space names the node and no catch-up for it is running. This is
    Dannan's own fact and needs nothing from the node, so a dead node becomes retirable once its slots have moved;
  - `safe_to_wipe`: retirable, and every holder answers empty. For a dead node a holder that must ask the node
    itself (Mimir's unsent ephemeral writes) answers could not tell, naming itself. It stays that way until the
    node returns and hands over, or an operator accepts the loss through `Context::accept_loss(node, holder)`.

Who writes retired: no one node. Every node's Placement component, on each roster change and at each look, finds
the retiring members and asks removable for each one. When removable first answers retirable, it writes retired,
compare-and-set on the roster version with the member still retiring. Several nodes may try, and one write wins;
if the node driving dies, the next look on any other node finishes the job. The test: the driving node is crashed
after removable answered retirable and before its write. Another node writes retired, once.

When `removable` first answers retirable, state retired is written as above. Self-repair's
normal case, a dead node, therefore ends retired, and its copies are rebuilt. A retired node's id never serves
again at that incarnation. What it still holds for a holder is dealt with when it returns (section 7) or by
accept_loss.

Retiring a node that is down works. The moves need a majority of each old set, not the retiring node. A slot whose
set has lost its majority for good cannot move. It stays in the evidence with the reason. That is a recovery for
an operator, outside this design.

The existing retire() and stand_down() (context.h:229-246) are kept unchanged, as an operator's local word. The
agreed retire is a new call beside them. Nothing that works today breaks.

### Hosted holders (the coordinating session's point 4)

Dannan's evidence covers Dannan's spaces only. A hosted store may pin bytes on old holders: Dagda's DATA claims,
until its claims-follow-placement fix. A hosted program registers a holder on the Context: in `prepare`, removed
in `unprepare`/`on_stop`, so whoever adds it removes it.

```
using Holder = std::function<void(const identity::NodeId& node, contract::Deadline, std::function<void(HeldEvidence)> done)>;
// HeldEvidence: the holder's name, empty when it holds nothing on `node`, else what (by its own units) and why.
Registration Placement::add_holder(std::string name, Holder holder);
// Told on the executor when the roster changes, so a holder moves its claims as a node becomes retiring.
Registration Placement::on_roster(std::function<void(const Roster&)> changed);
```

`removable` asks every holder within its deadline. HeldEvidence is three-valued: empty, holds (what, by space or
class), or could not tell (the deadline passed, the node is unreachable, the inventory is not current). A holder
that does not answer in time counts as could not tell. Only empty is safe, so safe-to-remove means safe for the
whole node. Dagda (2026-12-24) needs both the event and the gate. on_roster tells it the moment a node becomes
retiring, so repair moves claims and copies off first. Its holder reports bytes and objects pinned by DATA claims,
objects whose only copies are there, CONTROL held only there, and register spaces that count the node. A retiring
node takes no new claims or ownership, because placement gives retiring nodes none (section 3, and
Context::placement below).

A holder can also be per slot: `Placement::on_slots(space, gained, lost)` tells the hosted system when this node
gains a slot (so it fills its view before answering from it) or loses one. A node keeps a lost slot's records,
and its hosted data, until the space's holder says it has handed them over. Mimir needs this because its merging
ephemeral writes are not in Dannan's registers, so transfer() alone would lose them. The move uses the hosted
catch_up hook (admission.h:38-42) whenever the space gives one.

## 6. Finding a moved slot (C)

Registers' serving, and every Agreement::Serving a hosted system builds the usual way, answer in this order:

1. the set learned from a refusal or a commit, if newer than what follows;
2. the nodes whose slot advert (agreement.h:623) says they serve the slot. The highest set version among them
   is taken when the advert carries it; the advert is a hint, and a refusal corrects it;
3. the genesis set, last, only when nothing above names any node.

This is what the page reader already does (agreement.cpp:3501-3506). It is a local change with no wire change. It
works on a mixed cluster, because 0.15.0 nodes already publish the advert. A node that is new or restarted, with
every founder gone, reaches the slot through any member that serves it.

A joining node with no genesis set already adopts the founding record from the node that sent it a request
(founding.h, Agreement::Unknown). That node may be any member, so a joiner bootstrapped through a non-founder
needs nothing new. The test in section 8 proves it.

C's red test is on its own branch (fix/registers-moved-slot). Under the ruling it is not merged before this design.

## 3. Placement with transfer on every node

The Node's root builds one agree::Admission for each space it serves, Dannan's roster space included (0.15.0's
Admission, unchanged in kind). Its Wanted for a slot is the scheme's answer (section 4) over the roster's active
members. Retiring and retired members are never wanted, and its Live is the membership's reachability. A
space's owner can, through options given when the space is opened:

- opt the space out (no Admission for it: the hosted system places it, or nothing moves it, as on 0.15.0);
- give its own Wanted, reading the roster through `Placement::roster()`;
- choose the scheme and the set size, which is held in an agreed register per space (3 by default, 5 allowed, all
  candidates when there are fewer), so every node uses the same size;
- restrict the candidates to members advertising a capability (Mimir: only members advertising `mimir`), as
  Context::placement's only_advertising already does (context.h:187-193).

A slot stays put while any candidate's weight is unknown. Weights live in the roster, so after a join none is
unknown. Up or down never changes the wanted set.

**Two views of one roster version** (Dagda): *counted* is every member not retired, retiring included, which is
what majorities and sweeps count; *wanted* is the active members, from which new holders are placed. Every scheme
and Context::placement return the set together with the roster version it came from. on_roster carries the old
and new versions, so a hosted system hands a space over with majorities in both until the new holders are caught
up, as section 7's rule does for slots. `Placement::founded()` (and an on_founded notice) says the roster is
founded; L2's placed spaces wait for it, so mixed S2 nodes never compute different holder sets.

**Nodes::members() becomes the counted view once the roster is founded** (the coordinating session's lean,
chosen). The alternative, leaving members() on the membership roster and adding a counted call, would leave two
member lists for consumers to choose between, and Dagda's gap 2a open until each consumer switched. With
members() counted, retire_agreed and self-repair close that gap with no change on Dagda's side, and every
consumer counts one set. The cost: a node that joined the membership but is not yet in the roster is not a
member until its join write commits, so a consumer that counted on members() growing at once sees it grow a
little later. Before founding, members() is as today.

**Context::placement moves to the agreed roster** (Dagda, 2026-12-24). Once the roster is founded,
Context::placement and the schemes rank over its members with their agreed weights and domains. Retiring and
retired members get no ownership, so Dagda's DATA placement, claims-follow-placement and L2 build on the same
input as Dannan's. Before the roster is founded (section 9, S2), it ranks over the membership roster as today.

Default: on, with Dannan's scheme and the space's copies. **Open point d, the maintainer's:** on by default, which
the coordinating session supports. It changes behaviour for a 0.15.0 cluster that relied on fixed genesis sets,
so the upgrade notes say so and give the opt-out. Hosted systems that wire their own Admission today (Dagda,
Mimir) are asked which they want (point g, asked 2026-12-24) before this goes to the maintainer.

The root owns the Admissions and the Placement component. It starts them after the Agreement and stops them
before it, in reverse order, as the IoC rules require. Placement takes the Agreement, the membership, a
TimeSource, the executor and the capacity port (section 4) through its constructor.

## 4. Capacity-weighted placement for several copies (E)

A new scheme, `placement::weighted_rendezvous(key, members, copies)`, beside by_capacity, whose answers stay
unchanged:

- each member's score for a key is `-weight / ln(h)`, with h the SHA-256 of (salt, key, id) taken as a fraction
  in (0, 1). That is weighted highest-random-weight: a member wins a key in proportion to its weight;
- copies spread across failure domains as Macha spreads them (section 4a);
- a join moves only the keys the newcomer now wins, about its weight's share. A retire moves only the retiring
  node's keys. A weight change moves only what the change shifts. That is the least any scheme can move.

Mimir measured by_capacity moving about four times the minimum above four nodes. The new scheme's test measures
movement against the minimum on 3 to 64 nodes, and fails above 1.1 times it.

### 4a. Failure domains, as Macha models them (the maintainer, 2026-12-24: "there should also be failure domains as per macha")

What Macha does (macha src/cluster/placement.cpp:212-399, docs/cluster.md "Failure domains", docs/HA.md):

- **One level.** A node declares one free-text domain, `network.failure_domain` ("site-a"), meaning "what could
  fail together": a power supply, shelf, host or site. Macha has no nested levels (site, then rack), so Dannan has
  none either. Nested levels would be new function, for the maintainer to ask for (open point j).
- **The name is opaque,** compared for equality and never parsed. Unset, Macha's bridge uses the node's
  advertised host (macha src/cluster/dannan_bridge.cpp:26-28), so each host is its own domain. A record with an
  empty name counts as a domain of that node alone ("node:<id>", placement.cpp:215-217).
- **Spreading is a preference, never a refusal.** Copies are capped at the number of nodes.
- **A domain's weight is the sum of its nodes' capacities** (placement.cpp:223).
- **Copies go to distinct domains first.** For R copies, Macha picks min(R, domains) distinct domains, weighted by
  domain capacity, then one node within each, weighted by node capacity, keyed by key and domain
  (placement.cpp:344-355, 244-258).
- **With fewer domains than copies,** Macha keeps one node in every domain, then fills the rest from the unused
  nodes by capacity (placement.cpp:357-381).
- **The remaining nodes follow as fallbacks** in weighted-rendezvous order, so a full or offline owner spills over
  without changing the target (placement.cpp:383-397).
- R=1 ignores domains (placement.cpp:331-342).
- Logical capacity counts distinct domains (placement.cpp:401, docs/operations.md:13).

Dannan already reads that model. It has `cluster.domain` in node settings (node_settings.cpp:183), carried in
the node record, and `domains_of` (placement.cpp:163-179), which groups exactly as Macha does for by_capacity.

What weighted_rendezvous does, the same model with rendezvous at both steps, so movement stays least:

1. Group the wanted members into domains as `domains_of` does, each domain weighing the sum of its members'
   agreed weights.
2. Score each domain `-W_d / ln(h(salt, key, "domain:" name))` and take the min(copies, domains) highest.
3. In each chosen domain, take its highest-scoring member by the per-node score, with the domain name in the
   salt.
4. **With fewer domains than copies, the extra copies are evened across domains** (Macha's fault 2, fixed here
   because the scheme is new). Each round takes one more member from every domain that still has one, the
   domains in step 2's order and the members by per-node score, until the copies are placed. So 4 copies over 2
   domains fall 2 and 2, never 3 and 1.
5. **Fallbacks prefer an unused domain** (Macha's fault 1). The members left over are ordered: first the best of
   each domain holding no copy (domains in step 2's order), then the rest by per-node score. A copy that spills
   from a full or absent owner therefore lands in a domain that has none, when one exists.
6. **A shared domain is reported** (Macha's fault 3). The answer says when two copies share a domain, and status
   and removable show every such set, so an operator sees it.

by_capacity's answers stay unchanged; these three faults are fixed only in the new scheme, which costs no
migration.

copies = 1 also ranks domains first. For one copy the domain step changes nothing: the domain wins in proportion
to its weight and the member within it in proportion to its own, so each member's share is its weight's.

The domain is in the roster beside the weight. A joiner proposes its configured `cluster.domain`, or its
advertised host when that is unset, as Macha's bridge does, and after
that it changes only by a committed write (`Context::set_domain`), as the weight does. So every node groups from
the same input. Macha's `network.failure_domain` is passed as `cluster.domain` by its bridge, as today.

Movement stays near least. A newcomer in domain D adds its weight to D, so D wins just the keys that weight
shifts. Within D, the newcomer takes its share of D's keys, and keys stay in D in order. For a newcomer small
beside the cluster, the keys moved come to its share. The movement test runs with every node in its own domain
and again with 3 to 8 domains of unequal sizes, failing above 1.1 times the minimum in both.

Tests (from Macha's model, not from the code):

- one domain, R = 3: three distinct nodes, the answer reports the shared domain;
- two domains, R = 3: a copy in both, the third a distinct node, the shared domain reported; R = 4: 2 and 2;
- three domains, R = 3: every key of 10,000 in three distinct domains, none reported;
- more domains than copies (4 domains of 1, 2, 3 and 5 nodes, R = 3): every key in 3 distinct domains;
- a spill: an owner absent, with an unused domain present, sends the copy to the unused domain;
- a node naming no domain is a domain of its own;
- each domain's share of copies is within 2 percent of its weight's share, its weight capped at 1/R of the
  total, which is the most distinct-domain placement can give it;
- a committed set_domain moves only keys of the domains it changes;
- every node computes the same answer from the same roster version.

A scheme option `every` gives full replication: wanted = every member of the roster that is not retired,
**retiring included**, up to max_replicas. It is for small data every node reads: the roster, Macha's catalogue,
Dagda's heads. Dagda's condition: a register majority counts the agreed members, present or not, so a cut-off node
cannot finish alone; a set of active members only would bring that fault back. The set is returned with the
roster version it came from, so a majority and a sweep are counted over one set. A space past 64 holders is
placed, not fully replicated (Dagda's L2).

The key is hashed before the rendezvous (h hashes salt, key and id), so callers whose keys share prefixes need not
hash them first. That differs from by_capacity's first-32-bits shard (placement.h:34).

### Weights (the coordinating session's point 3, and open point c)

Weights are agreed, never measured live. Placement must be one function of agreed state, or two nodes want
different sets. A joiner proposes its own weight in its join write, so adding a node adds capacity with no
operator step:

- `placement.weight` if set (the operator's number);
- else the **total** size of the file system under `placement.capacity_path`, or `placement.capacity_bytes` (a
  byte budget for the stores) where set, read through a port (CapacityProbe: the real adapter asks the file
  system, the fake returns what a test sets). Never free space: a node that rejoins with old data, or shares a
  disk, would otherwise get a weight that shrinks with use, and a full node would ask for less just when it
  should be emptied (the coordinating session);
- else 1.

After the join a weight changes only by a committed write (`Context::set_weight`, or the dannan-admin command that
calls it). A hosted system whose configured capacity changes calls set_weight at start when its configured
number differs from the agreed one; that is the intended use (Mimir).

Weights are relative, so mixed sources mislead: a node weighted in bytes beside one that fell back to 1 gets
nearly everything. The roster records each weight's source (operator, measured, fallback). A mix shows in status
and is logged WARN at each roster change. A caller option, `placement.refuse_mixed_weights` (off by default, no
nanny code), refuses a join whose source differs from the members'.

## 5. The paged slot move (A)

Today a transfer's accept carries every name in the slot, so a slot of more than 4,096 names cannot move
(agreement.cpp:715). Instead:

1. **Catch-up in pages.** The driver sends the joining nodes the slot's names and values in pages bounded by
   max_names and max_piece, as seed does. Each page is idempotent: a page sent twice writes nothing new. The
   driver records how far it has got, so a driver that dies is followed by another from the last page it saw
   acknowledged, or from the start.
2. **The fenced commit.** The transfer commits the new set as today. It carries only the names changed since the
   catch-up began, each with its version, plus a digest of the slot (the summaries' tag, 0.16.0) for the new
   set to check against what it was sent. **The race is closed by the slot's change counter.** Each acceptor
   keeps a per-slot count of the changes it has accepted, which it already orders by ballot. The commit names the
   count its delta was computed at, and an acceptor of the old set refuses the commit when its own count is past
   that. The refusal carries the names changed since, and the driver goes again (or holds, step 3). A write that
   lands after the delta was computed is therefore either carried by a later commit or refused: never lost by the
   move. The test holds the commit's accept message in the simulated network, lets a client write a name to the
   old set's majority, then releases the accept. The move must be refused, then go again carrying the write, and
   the write must be read on the new set. If the names changed since the catch-up are themselves more than one
   message holds, the driver catches up again from those names, then tries the commit again.
3. **A bounded hold, when the slot changes faster than a pass copies** (Mimir). After `hold_after` passes (default
   3) that each failed to shrink the remainder to one message, the driver asks the old set's majority to hold the
   slot. Each acceptor promises, until `hold_for` (default 2 seconds, on the injected clock) or the commit,
   to refuse new writes to the slot with a retryable "moving" answer that names the coming set. The remainder then
   stops growing; the driver sends it and commits. A hold that expires without a commit lifts by itself, writes
   resume, and the move reports why and tries again at its next look. A busy slot therefore always moves, and a
   writer waits at most hold_for. Both bounds are options.
4. A joining node lost during the catch-up is named in the evidence (`unseeded`, admission.h:64-65), and the move
   goes on, as today. A member of the old set lost during it costs nothing while the old set keeps its majority.

Not a data store (ACTIVE.md, 2026-12-15): this moves agreement registers, which are small values. Large values still
go by the hosted store's own catch_up hook (admission.h:38-42). Paging bounds each message; it does not make Dannan
carry bulk data.

## 7. Self-repair (open point h, the maintainer's)

Under sections 1 to 6, a node that is only away stays in for ever. Its copies are never rebuilt unless an operator
retires it. Because members are counted, it also holds down every majority it is part of: a set of three with one
member away survives one more loss, not two. Mimir's joining paper (section 9) asks for repair by itself after 15
minutes.

The design: the cluster proposes the agreed retire itself, after a configured absence.

- Setting `placement.retire_after`, a duration; `off` turns it off. **The default is the maintainer's.**
- Each node counts, on its injected TimeSource, how long each active member has been continuously unreachable.
  The count starts when the counting node itself started or last saw the member. A node counts nobody absent
  until it can reach a majority of the active members. So a whole cluster restarting after a power cut retires no
  one until retire_after after a majority is back. Losing the counts when observers restart makes repair late,
  never early.
- A return resets the count only once the member has stayed reachable for `placement.back_for` (a duration,
  default one minute) and caught up. A node restarting in a loop therefore keeps counting as absent, and is
  retired, rather than resetting the count for ever and leaving its slots a copy short (Mimir). Status shows each
  member's "absent since" and its flap count.
- Each node publishes the members it counts as absent, and for how long by its own clock, as an advert
  (`dannan.absent`). Adverts are gossip: no writes, no quorum.
- A node proposes `retiring` for member X when a majority of the roster's active members (itself included)
  advertise X absent for at least retire_after. The proposal is a compare-and-set on the roster version with X
  still active. A node in a minority partition cannot gather a majority of adverts, so it can never retire the
  majority side. Two proposers make one retire.
- From there it is the agreed retire of section 2. The moves rebuild X's copies on the remaining members.
- The automatic retire never takes a space's candidates below that space's set size: at three nodes with one down,
  going to sets of two gains nothing (Mimir). An operator's retire is not limited (no nanny code).

Trade-offs, for the maintainer:

- **A flapping Pi** (Wi-Fi dropping every few minutes): the absence must be continuous, so a flap resets it. A Pi
  that flaps faster than retire_after is never retired automatically, but it keeps weakening its sets. Status
  shows each member's flap count, so an operator can retire it. A flap budget that retires after too many flaps
  is possible, but it is a policy, so it would be a setting, off by default.
- **Two of four down retires nothing.** The majority that must advertise an absence counts the active members,
  the absent one included, so with two of four down only two can advertise, which is not a majority of four.
  That is correct: a side without a majority must not change the roster. An operator retires them by hand
  once a majority is back, or brings one back.
- The flap budget stays off.
- **The cost of a wrong retire:** every slot the node held moves (paged), then moves back once it rejoins. With
  three copies on N nodes that is about 3 × 8192 / N slot copies each way. retire_after too short turns a reboot
  into two rounds of moves. Mimir's 15 minutes outlasts a Pi's reboot and an update. One hour is safer for a site
  whose links drop for minutes at a time. Off keeps today's behaviour.
- **A node that comes back after being retired rejoins as new.** On start it reads the roster from any member and
  finds itself retired (or retiring) at incarnation k. It proposes its join at incarnation k + 1, with its weight.
  It keeps its id, key and certificate, so there is no operator step. The other way, a new id, would need a new
  certificate for every return. Recommended: the new incarnation.
- **Its old records go slot by slot, never on the retire alone** (Mimir, 2026-12-24). A retire can be agreed while
  a slot has not yet moved, for example because a second member of that set is also gone. There the returning
  node is still a voter, and perhaps one of the last copies. Wiping its records would make an acceptor forget its
  promises, which can lose a decided write. So a node drops a slot's records only once that slot's committed set
  excludes it, and only once every hosted holder for the slot's space has said it has handed over (section 2).
  Until then it keeps voting in every slot whose set still names it. The same rule holds for a retiring node that
  never went away.

## 8. The tests

Each part is seen red first, in the simulated cluster on stepped time, and never on a real clock.

The test of the ruling, `NoNodeSpecial.EveryFounderRetired`:

1. found with three nodes and write values into every slot;
2. grow to six (joins with proposed weights) while clients write;
3. retire each founder in turn with retire_agreed, waiting for removable to answer safe each time;
4. restart all three remaining and the three new nodes;
5. a seventh node joins through a non-founder;
6. read and write every slot from every node, with clients checked as sim_admission_test's Clients are (no write
   lost, none made twice, none going back);
7. ask removable of each node in turn: each answers what it holds, and none is special.

Chaos, as the coordinating session asked:

- a node lost abruptly (not retired) during a move, then retired while it is down: the move finishes, its slots
  are rebuilt, and removable answers retirable without it;
- the node driving retired crashed between removable's answer and its write: another node writes it, once;
- a write held into the window between the delta and the commit (section 5): carried, never lost;
- a node down, with a holder registered that cannot answer for it: it still becomes retired, and safe_to_wipe
  stays could not tell, naming the holder, until accept_loss or its return and hand-over;
- a slot written faster than a pass copies it: it moves within the deadline under a hold no longer than hold_for,
  and every refused write is retried and lands (Clients checked);
- a member of the old set lost during the paged catch-up: the move goes on while its set keeps its majority, and
  a joining node lost is named in unseeded;
- the founder-free run repeated with one of the six down throughout;
- self-repair: a member away past retire_after is retired once; a flap within it resets the count; a minority
  side never retires the majority; a retired node that returns rejoins at incarnation k + 1 with its old records
  dropped;
- a whole cluster restarted after an outage: no one is retired before retire_after has passed after the restart.

Per part: a mix of weight sources shows in status, and is refused only with refuse_mixed_weights; the roster's compare-and-set under two writers; weighted rendezvous movement within 1.1 times the
minimum on 3 to 64 nodes; the paged move of a slot of 20,000 names; Registers finding a moved slot through the
advert with every genesis node gone (C, on its branch); a holder that does not answer keeps removable from saying
safe.

## 9. Rolling upgrade (open point e; the coordinating session's point 5)

The maintainer has ruled that a one-time announced stop is allowed, but this wire step should be rolling. Each new
behaviour runs only where every node it involves advertises it, as the guards and summaries adverts already work
(agreement.h:630-636). New adverts: `agree.paged/<space>` (the paged move) and `dannan.roster` (the roster and its
writes).

| state | what runs | test |
|---|---|---|
| S1: all on 0.15.0 | as today | the existing suite |
| S2: mixed, roster not founded | C (local, no wire) everywhere it is upgraded; moves between two sets that both advertise paged use the paged move, otherwise the 0.15 transfer with its 4,096-name bound; no roster, so placement on a plain node wants nothing (leave it where it is), and hosted Admissions go on as before | `Upgrade.MixedClusterMovesAsBefore`: clients write through a rolling restart of each node in turn; no write lost; a 0.15 node in a set keeps the move unpaged |
| S3: every member on 0.16.0, roster not founded | the first node to see every member advertise dannan.roster founds it, compare-and-set on the empty register | `Upgrade.TheLastNodeUpgradedFoundsTheRosterOnce`: two nodes race to found; one roster, the other refused and adopting it |
| S4: all on 0.16.0, roster founded | everything | the section 8 tests |
| S5: a 0.15 node rejoins after S4 (a rollback of one node) | roster writes that need it in the set wait and say why; placement holds; nothing splits | `Upgrade.AnOldNodeBackHoldsPlacementAndSaysWhy` |

The Dannan wire version and the agreement messages' place on it need checking against the 0.16.0 wire before the
paper is final (the README's wire version line is already a release item).

## 10. The slot count (point f)

The slot count stays fixed for the cluster's life at its founding value, at most agree::max_slots 8192
(caspaxos.h:68). A name's slot is a hash modulo the count, and the table's fingerprint is refused on a mismatch,
so changing it means founding a new cluster. That is enough, by the arithmetic, with three copies:

| nodes | slot copies per node | spread of a node's share (about 1/sqrt of the count) |
|---|---|---|
| 6 | 4,096 | 1.6% |
| 24 | 1,024 | 3% |
| 64 | 384 | 5% |
| 256 | 96 | 10% |
| 1,000 | about 25 | 20% |

A join moves about 3 × 8192 / N slot copies, so a join in a cluster of 24 moves about 1,000 slot copies of small
registers, paged. Every node holds at least one copy up to about 24,000 nodes. The count bounds how evenly load
spreads, not how much the cluster holds: section 5 removes the per-slot name bound, and large values belong to
hosted stores. The stack's clusters are tens of nodes. Up to about 250 nodes, no node's share is more than about
10% off its weight's share. So 8192 is enough, and this paper does not ask the maintainer about it.

## Open points, gathered

| | point | whose | recommendation |
|---|---|---|---|
| a | where the roster lives | design | full replication up to 64, then the 64 highest by weighted rendezvous |
| b | the local retire and stand_down | design | kept unchanged; retire_agreed beside them |
| c | weights | design (agreed with the coordinating session) | agreed only; the joiner proposes its own |
| d | placement on by default on a plain node | the maintainer, answered 2026-12-24 | on by default, with failure domains as Macha has them (section 4a); a per-space opt-out |
| e | the rolling upgrade | design | adverts gate each behaviour; the states and tests in section 9 |
| f | the slot count | design | fixed at 8192; section 10 |
| g | hosted Admissions and holders | Dagda, Mimir (answered 2026-12-24) | Dagda: the default for hosts' spaces, Context::placement on the roster, `every` including retiring with the version, on_roster plus a three-valued holder. Mimir: the default with capability candidates, an agreed set size, on_slots and holding until handed over |
| j | nested failure-domain levels (site, then rack) | the maintainer | Macha has one level, so Dannan matches it with one; nested levels would be new function |
| i | the roster's durability | design | answered: Dannan has only MemoryStore and a plain Node nothing durable, so part 0, agree::FileStore under the state directory, comes first |
| h | self-repair's default | the maintainer, answered 2026-12-24 | placement.retire_after defaults to 1 hour |
