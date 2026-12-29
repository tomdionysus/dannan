# Founding a cluster, and agreement

## Founding

A cluster begins as nodes that share a key (or a CA) and know one seed. They find each other by
gossip; there is no leader to elect and no step that makes one node special.

What does need a beginning is **agreement**. Agreement (dannan::agree::Agreement, Context::agreement())
is leaderless consensus per key: each **space** a hosted system serves is divided into a fixed number
of **slots**, and each slot is served by a **replica set** of nodes whose acceptors vote on every
change to the names in it.

The cluster's slot table is fixed for its life and the same on every node: the slot count
(NodeConfig::agreement_slots) and the **genesis set** (NodeConfig::agreement_genesis), the nodes that
serve every slot before anything has been recorded. **Founding** a space records every slot as served
by the genesis set, once, so the genesis constant is used once and every later change has a
recorded set to start from. One node calls `found(space, deadline, ...)`:

- it is committed when every slot is;
- with too few of the genesis set in reach to decide ([what decides](transactions.md)), it is answered by its one deadline (0.12.0; it once
  took a deadline per window of sixteen slots);
- it is repeatable: founding a founded space changes nothing.

A slot's replica set then moves by `transfer`, from one set to another, on majorities of both, so a
cluster founded on one node grows to many slot by slot. The old set takes the move first, then the
joining nodes. A node that left and comes back may still hold what it held then: none of it counts. [Admission](admission.md) makes these
moves as nodes join and are retired, so a hosted system need not.

Why a genesis set and not a founder: any node of the set may found, and a founding that half
happened is finished by founding again.

## Founding without a founder (0.16.0)

A cluster need not configure its genesis set. Nodes started with no `agreement_genesis` run, gossip and
serve unfounded, and any one of them founds the cluster while it is running, through
Context::founding() (dannan::agree::Founding):

- `found(set, deadline, executor, done)` runs the founding act. It asks every node the founding node lists
  active, itself included, and is answered once all of them have, or by its deadline. The record it
  chooses names the slot count, the genesis set (`set`, or the active roster when `set` is empty), the
  founder and a fresh id. `Founded` says whether the cluster is founded, whether this act chose the
  record (`chosen_here`), the record, and why.
- Two acts at once, from any nodes, leave one record: an act that meets a record already accepted
  chooses that one.
- A node that does not answer holds the act back, and the act names it: in a warn the first time and
  every eight rounds after, and in `status()` ("waiting on ..."). Once the roster drops that node, the
  act goes on without it. A node the others list but this node's roster lacks is added to the act's
  next try.
- Every node keeps the record under its state path (`agreement/genesis`) and advertises it. A node that
  was down, or that joins later, fetches the record from a node advertising it and adopts it. A restart
  keeps the record. A kept record beside a configured `agreement_genesis` that differs refuses to start.
- Founding a founded cluster again answers founded with the record it holds. Asking for another set is
  refused.

- Until it is founded, a node logs at INFO why its roster and its served spaces wait: once, and again only when the
  reason changes. The reason says that the space is not yet founded, and
  `diagnostics().roster_why` and `held_spaces` say the same. Once it is founded the served spaces open by themselves,
  with no restart, and an `agree::Registers` made before the founding works as it is. Nothing founds on its own: the hosted program, or an
  operator through it, calls `found()` on any one node.
- The act does not ask whether a majority of the nodes you meant is there. Two sides of a cut network, each of which has
  dropped the other as dead (`NodeConfig::dead_after`), can each be founded, and are then two clusters that refuse
  each other (below).
  Found once, on one node, when every node you mean to have is up and in its roster.

A node with `agreement_genesis` set takes no part: it founds as before, and a founded node never admits
it, nor it a founded node.

**Two foundings never meet.** If the two sides of a split each found, their nodes refuse each other at
the handshake from then on. Each side warns once, naming both records, and its `status()` lists the
other record and when a peer holding it was last refused. To join them, keep one cluster's record: stop
the other cluster's nodes, clear their adopted record (`agreement/genesis` under the state path) and
restart them, and they adopt the kept one. Every value agreed under the cleared record is discarded with
it.

The act travels as message types 31 to 33 (`found_prepare`, `found_accept`, `found_fetch`) with replies
118 to 120, on the control lane.

## The cluster's list, and its operator (0.16.0)

Beside agreement's founding, a node may keep the cluster's list: the founding, the settings and the members, as a
chain of records under `cluster/chain` in its state path. Each record is decided by the members the record before
it shows, with more than half of them, or exactly half where that half has the first member. In this version
nothing else reads the list: agreement still founds and places as the sections above say. So a node keeps it only
when told to, by `cluster.list: yes` (`NodeConfig::keep_list`, off by default). Off, nothing of this section is
built: no chain, no operator key or desk, no port file; a peer's list messages are refused by name (`no_list`).

**Founding.** A node never founds the list by itself. An operator runs the act once, on one node, and that node
is then a cluster of one:

    dannan-operator found-here --state /var/lib/my-service

Run on a founded node it answers `already_founded`, with the founding, and changes nothing. It is refused, by
name, on a node that holds stores of an earlier version, on one that is joining a founding, and where a peer in
reach is founded already. A kind of node that keeps nothing on disk sets `NodeConfig::found_at_each_start` and
founds as it starts; that is refused where a peer is configured (`NodeConfig::bootstrap`), and without `keep_list`.

**What a node runs.** The program that hosts the systems declares each in `NodeConfig::systems`: its name, whether
it holds heads and stores objects, the capacity it offers, its stored format and its capabilities. The record a node
founds or joins by says it, and where the declaration has changed at a start, a record of the change follows. The
capacity is an operator's setting, never the space that is free. A system the list shows and the declaration leaves
out stays as it is, so that a line lost from a configuration moves no data; to take a system off a node, declare it
holding no heads and storing no objects.

**The settings a founding fixes.** The founding node's own configuration (`docs/config.md`) gives the list its
times, and they are the whole cluster's from then on: changing `cluster.dead_after_ms` or `cluster.heartbeat_ms` on a
node later does not change the list.

| The list's setting | Taken from | By default |
|---|---|---|
| dead_after | `cluster.dead_after_ms` | 30 s |
| fence time, how long a member's lease on the list lasts unrenewed | a third of dead_after | 10 s |
| guard time, how long others wait before they go on without a member | twice the fence time | 20 s |
| heartbeat, how often the members ask one another | `cluster.heartbeat_ms`, or a quarter of the fence time where that is shorter | 2.5 s |

The list's heartbeat is therefore often **shorter than the one configured**: with both settings at their defaults it
is 2.5 s, not 5 s. One lost answer then does not cost a member its lease. Nothing else in the node beats faster for it,
and the founding node logs the figure it uses.

A founding whose times cannot carry the fence is refused as `settings_unfit`, before any peer is asked. The answer
names the setting and gives the figures, and nothing is founded or changed. With the figures above that is a
`cluster.dead_after_ms` under 12.

**Joining.** Every other node joins by itself. It asks its peers which founding they hold, writes the one it will
ask on its disk, and asks a member of it. Where its peers hold two foundings it asks neither, and names both in a
warning, until an operator says which, by the address of any member of it that the node can reach:

    dannan-operator join --state /var/lib/my-service --address 192.0.2.1:7000

The answer comes when the node is in that list: `already_founded`, with the founding. Exit 3 says that the time passed
first; the node goes on asking, and its log says what holds it up. A node that holds stores of an earlier version asks
nobody, and refuses the act. A node that has a founding does not leave it for another in this version.

**Silence.** A member that nobody has heard for `dead_after` is marked silent, once enough members to decide agree
that they have not heard it. It is retired when the notice time, equal to `dead_after`, has run too. A marked
member that is heard again brings itself back. Of two members, the second does neither without the first. A node
retired as silent that can reach a member again joins again by itself, under its id and its next incarnation, at once or
when it is next started, even where it had been marked as leaving.

**A disk that was lost.** The chain and the votes this node gave are one file, `cluster/chain` under its state path. A
member that comes back without it gives no vote and decides nothing until the others have decided its next incarnation,
which it asks for by itself; nobody has to act. It needs enough of the others to decide without it: the first of two
members, or a cluster's only one, is not taken back this way, and its log says `no_majority`. A node that lost
`cluster/` alone and still names the spaces it served asks nobody and stays out, and its log says what to do. The file
`list-held`, beside that directory, says that it held a list and of which founding. With it, the log names the founding:
where other members of it run, stop the node, remove its whole state path and start it, and it joins them as a new node.
Without it, the node cannot be told from one of an earlier version, and the log says to remove nothing and to follow
the upgrade notes (`docs/upgrading.md`). Remove a node's state only where its log says so. Two machines that run under one
id are told apart by the same means: the one that asked last has the seat, and the other takes no part and says so in
its log.

**Leaving.** A member goes for good by `dannan::cluster::Leaving::leave`, from `Node::leaving()`. The answer comes when
the mark is decided. The member is retired after that, by itself, once those that stay can decide without it, and its
log says when it may stop. A system's delay on it keeps it until the delay is ended. A cluster's only member is
refused. `Node::stop` is not this: a node that only stops is silent, and is retired as such. A node that left does not
come back by itself, whether it runs on or is started again: `dannan-operator join`, with the address of a member, has it
join again. That word is not kept over a restart: run it again if the node stops before it is a member.

**The operator is whoever can read the node's key.** The acts are asked over HTTP on a port of the loopback
address alone, and each is signed. A node with key custody signs with the custody's key, so the tool needs the
credential or the passphrase that opens it. A node without custody makes a key for this alone,
`cluster/operator-key` under its state path, that only the file's owner can read (mode 0600): any process that
runs as that user, or as root, is the operator, and so is anyone with a copy of the file. Keep it out of backups
that others can read. The port is in `cluster/operator-port`. The man page dannan-operator(1) has the commands and
what each exit status means; exit 3 says that the act was sent and that how it ended is not known.

## Where agreement's state is kept (0.16.0)

An acceptor keeps what it promised and accepted in an `agree::AcceptorStore`. Two come with Dannan:

- `MemoryStore` holds it in memory. A process that restarts holds nothing it voted before, so it is not ready
  (it may not vote) until it has caught up, unless it is told it holds everything there is (a cluster's first
  start).
- `FileStore` holds it in memory and on disk, through the file system port: a directory for each space, holding
  `log`, `snapshot` and `lock`. Every keep is written to the log and synced before it is answered, with each
  name's state whole, so reading it back needs no codec. Once the log passes `FileStoreOptions::snapshot_after`
  (4 MiB) a snapshot of the space is written beside it, synced and renamed into place, and the log is emptied.
  It is for registers, never bulk: it holds every value in memory too.

`FileStore` reads its directory back when it is made. A restarted node votes at once if what it reads is whole,
so it needs no catching up. A last record cut short by a crash was never answered: it is dropped, with a WARN. A
bad record with more after it, or a bad snapshot, is state lost: it is said at ERROR, and the store answers from
what it read but is not ready until `caught_up()`. An empty directory votes only when `ready_if_empty` says so. A
failed write or sync answers the keep as not kept and stops the store voting until it is opened again, since what
the disk holds is then unknown. A second `FileStore` on one directory, in any process, is refused by the lock.
`FileStoreOptions::before_first_keep`, when given, is called once before the store's first record is written, so a
caller can mark durably that the store has answered before any answer leaves it.

## Losing state, and recovering alone (0.16.0)

A node's state directory holds its id (`node-id`), the mark `roster-kept` beside it, and agreement's stores under
`agreement/`, the roster's in `agreement/roster`. The mark is written durably before the roster store's first keep,
so a node whose id has answered in the roster space always has it. It is a file of its own, not a field of
`node-id`, because a 0.15.0 node reads `node-id` as the id alone and would refuse to start after a rollback.

What each loss does:

- **The whole state directory.** The node starts with a new id, which has answered nothing anywhere: it votes at
  once, and the others see a new member. Its old id is retired as any departed node's is.
- **The roster directory alone, the id and its mark kept.** The roster store is empty under an id that has
  answered: it must not vote from nothing. The node holds the roster space back (Status lists it among the held
  spaces, with why), recovers it from its peers with `Agreement::recover`, and only then votes. Its roster proposal
  stays advertised throughout, since its peers serve the space only to a node that advertises it; beside it the
  record carries `dannan.roster.recovering` until the recovery commits, and a founding passes a node with that mark
  over, so a node still recovering is never counted for the roster's founding, and founds nothing itself. In a set
  of two the second member recovers from the first: the read that catches a node up commits once the others that
  answered may decide without it (`Agreement::catch_up`). The first of two may have decided alone, so its recovery
  ends saying that, and no other node can tell it what it lost.
- **One served space's directory.** The served-spaces gate holds that space back and recovers it, as for a restore.
- **An older copy of the state directory put back.** The node's record of the spaces it has served shows a lower
  sequence than the one agreed for it, so every space is held back until each has recovered. The record says from then
  on that the node was restored, since it cannot know what it served after the copy was made: a space the record does
  not name recovers from its peers before it votes, the first time the node serves it, for as long as it keeps its id.
  A space that cannot recover stays held, and Status names it with why: so it is for the first of two, which may have
  decided alone what its peer never held. A cluster of one has no peer to recover
  from, so a lone node put back from a copy needs its operator's statement, `cluster.agree.recover_alone`, below.
- **The mark and the roster directory together, `node-id` kept.** This looks like an id's first start, and the
  roster store votes at once. It takes deleting two named things by hand; delete the whole state directory instead.

A node built and never started opens its stores but answers nothing, so it leaves no mark, and its first start
votes at once. A node that crashed after the mark and before its first vote recovers on its next start.

A recovery that can ask no other node fails, naming why: a node that lost its state cannot know by itself that it
is alone, since another node may hold what it promised. A cluster of one that lost its roster store is founded
again only by an explicit act: `Agreement::recover(..., RecoverOptions{.alone = true})`, which a node makes when its
operator sets `cluster.agree.recover_alone` (docs/config.md). It is the operator's statement that no
other node can have counted this node's promises. It is refused where the genesis set or a slot advert heard names
another node, and the refusal names that node. Used, it is logged at WARN naming the node and the statement, and
Status shows it (`Diagnostics::recovered_alone`). It is never a default: before 0.16.0 a recovery that heard from
nobody was taken for a cluster of one, and a wiped node alone in its genesis set inside a larger cluster voted from
nothing.

## Where to read on

- dannan::agree::Agreement: found, change, read, transfer.
- dannan::agree::FileStore and dannan::agree::MemoryStore: the acceptor stores.
- dannan::agree::Founding: found, record, status (Context::founding()).
- dannan::NodeConfig::agreement_slots and dannan::NodeConfig::agreement_genesis.
- TODO/2026-11-15-agreement-design.md: the design.

## The example

examples/founding_three.cpp, built and run with the tests:

\include founding_three.cpp
