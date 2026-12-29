# The cluster model: rules, rulings and open points

Status: a design in discussion, not final. Begun 2026-12-25 with the maintainer, after
development was stopped for a review of Dannan and Dagda. Nothing here is built. Code
stays stopped until the maintainer lifts the stop. This file is kept current round by
round until the design is stable; then the state table (the last section) is written
from it and tests are drawn from the table, one case a cell.

Each ruling is marked with who made it. "Proposed" means this session's proposal that
the maintainer has not ruled on.

## Why this exists

The review found that the design never defines the cluster as an agreed thing:

1. No agreed answer to who is in the cluster. Membership is each node's own view, and
   safety decisions (the partition reading, `members()`, placement, the clock judgement,
   Dagda's majorities and leases) count from that view. Two nodes can each count a
   majority. The agreed roster register built for 0.16.0 has one reader.
2. No defined beginning. "Found" names four acts; a configured genesis set and a founding
   record exist side by side; the unfounded state is not designed.
3. No defined life for a node. Identity lives in the state directory, so a wiped node is
   a stranger and its old id stays counted. Five mechanisms judge whether a node may vote.
4. Reachability is used for safety decisions.
5. No rule says which mechanism decides: merged data or an agreed register. Hosts are
   handed the engine as parts and each solves the base cases again.

With no model to draw tests from, tests came from findings and each finding added a rule.

## The rules (the maintainer, 2026-12-25)

1. A single node must never be unworkable just because it is alone.
2. A disconnected node must never refuse writes unless the operation explicitly calls
   for or must involve a majority and that majority is not available.
3. A disconnected node must accept writes in other circumstances that are acceptable to
   be merged later.
4. Writes must not involve round trips unnecessarily.
5. No operation may fail because of a partition unless the operation explicitly calls
   for or must involve a majority.
6. Nothing may require all members.

On the fifth: an operation that needs a particular node (an object whose only copies are
across a split) returns an ordinary, expected error at once. It never hangs and is never
a panic. Replication is designed to make this rare.

The aim behind them, in the maintainer's words: "What I'm trying to avoid is a cluster
of 10 machines that won't write because one is down - that should never happen."

## Rulings (the maintainer, 2026-12-25)

### Founding

- One node starts and is a cluster of one; others join. This is the common way a cluster
  begins. The founder is not special and may later be retired with no special case.
- A node founds alone only when it expects no peers. A node configured with peers waits
  for them.
- One setting, may found. Left unset it follows the configuration: yes when no peers are
  configured, no when peers are. A host or operator can set it either way. Set to yes
  with peers configured, the node founds alone if it reaches no peer at start and later
  merges with them by the rule for two clusters meeting.
- A node waiting at first start for its configured peers accepts and serves merged data
  at once; it merges in when the node joins. Only decided operations wait, and say they
  are waiting for a cluster. (Proposed: waiting is a state of the first start only; a
  founded node that restarts never waits.)
- The configured genesis set and the founding act that needs every node to answer go.
- Any cluster holding real data moves with no loss, by a path its host proposes and
  proves on a copy first: in upgrade order where old and new versions can talk (Macha,
  Anghammarad's mail cluster), by stop, export, found once, restore, compare where they
  cannot (Mimir, as ruled on 2026-12-13; Manannan's production cluster). Only clusters
  with nothing to keep are rebuilt, not converted; Lir's standing cluster is counted
  among those unless the maintainer says otherwise.
- Macha's live cluster moves by the ordinary path, in upgrade order: the first node
  upgraded founds, keeping its id and data, and the others join as each is upgraded.
  It must not lose data. So a node that holds identity and data from before and no
  founded record is unfounded, never wiped, and the move is proven on a copy of live
  state before any live node is touched.

### The member list

- (Proposed, the core of the remedy, not disputed.) One agreed member list with a
  version, the roster register. Every majority, the partition reading, placement and
  `members()` count from it. Join, retire and stand-down as a member are agreed changes
  to it, one at a time, enforced by Dannan. A node reads the version it holds; a write
  never fetches or waits on the list.
- (Proposed.) Reachability stays local and advisory and decides nothing about safety.
- A member silent past `dead_after` is retired automatically when a majority of the
  agreed list agrees, by an ordinary agreed change, one at a time. The option is on by
  default; hosts or operators can turn it off. A retired node that returns rejoins as a
  joiner and its merged data merges.

### What a majority is

- In a member list of even size, the half holding the first member in the agreed list's
  order counts as the majority. Otherwise a majority is more than half. This is one rule
  in the one place majorities are counted. A pair that loses its second node carries on
  and retires it automatically; one that loses its first still needs a force retire.
- (Proposed, from Mimir's and Dagda's checks.) The member list decides who is in the
  cluster and, as an agreed field, which members run which hosted system. A decided
  operation on a host's data counts its majority from that item's own agreed replica
  set, drawn from the members that run that system. Only cluster-wide decisions, the
  member list itself among them, count the whole list.

### Kinds of operation

- Two kinds: merged and decided. A merged write always succeeds locally; the caller may
  ask it to wait, up to a deadline, for a given spread, and it reports what it reached.
  Falling short is a report, never a failure. Only a decided operation may refuse.
- Reads match: a read answers from what the node holds and says it may be behind, unless
  the caller asks for a strict read, which is a decided operation.
- Dagda's check: both kinds exist today under other names (a plain commit or persisted
  put; the majority option and replicated or durable puts; leases and the durable store).

### Force retire and forks

- A force retire exists, as an explicit operator act, for a cluster that has lost its
  majority (a pair that lost one, a side cut off for good).
- A force retire marks a fork. When the sides meet again each sees the other as a
  different line of the cluster and does not count it.
- The losing side yields by itself and rejoins as joiners. A side that never forced
  always wins. Between two sides that both forced, the larger wins; ties go by a fixed
  rule (proposed: the earlier fork record).

### Two clusters meeting

- Two clusters that were never one and hold the same cluster key merge automatically
  when they meet, the smaller joining the larger, when no hosted system on either side
  objects and the yielding side holds no decided data. Otherwise the merge is held: the
  two stay apart and both keep working, the operator is told why, and an operator act
  completes or abandons it. Empty or merged-only nodes still join with no step at all.
  (Proposed tie rule: the earlier founding record stays.)

### Data on joining

- Merged data merges.
- Decided data cannot merge. On a join, each host is handed its old decided data and may
  put it to the new cluster by its own rules. The same holds for a side that yields
  after a fork.
- Decided data is kept to a minimum, because it cannot merge.

### A lost disk

- A node that lost everything is a stranger: it joins as new, and its old id is retired
  (ordinarily, automatically past `dead_after`, or by force).
- An id kept with its stores lost is a new incarnation, recorded in the member list,
  and does not vote until it has caught up.

### Deletes

- A delete the cluster saw always wins. The cluster remembers how far it had seen each
  writer's changes; a returning node's data that the cluster had already seen is not
  merged again, so nothing deleted comes back, and only writes the cluster never saw
  merge in. Deletes can then be dropped without waiting for every member. The design is
  Dagda's to finish.

### Earlier rulings that met the six rules

Ruled one at a time:

- Ath keeps a bounded wait, a named exception: a request that cannot be served waits up
  to a deadline, then returns EIO. The deadline is a mount option and may be zero; every
  wait has an end; blocking locks wait as POSIX requires.
- Lir: the refusal of SUBSCRIBE (2026-12-11) goes. A cut-off node accepts it and
  delivers the retained messages it holds; the rest arrive when it is back in touch.
- Mimir: "the agreed value wins at heal" goes. No acknowledged write is dropped without
  a sign. A key is one kind at a time, by its durability level: a merged key merges by
  its ordinary rule; a decided key takes no merged writes, so a cut-off node refuses
  those at the time. Mimir designs the detail.
- Dagda: "no write stands on a read cut short" (2026-12-13) goes. A first write into a
  space the node holds no head of is accepted locally and marked as made without the
  others' heads, so at merge it is concurrent with what they hold and never replaces
  it. Dagda confirms this is sound for every form of space; a form that cannot merge
  that way comes back to the maintainer as an exception.

### Leases

- The decision of 2026-11-23 (leases on head spaces) is reopened: a lease is a
  one-winner thing and moves onto an agreed register. A lease needs a majority; that
  fits the rules because a lease explicitly asks for one winner.

### Hosts

- Kvasir, like Mimir, has durability levels that can be set. The level decides whether a
  table is standard SQL (decided by a majority) or mergeable, and how. Kvasir brings a
  proposal for how mergeable data could work in SQL, with its costs, against "every
  transaction is ACID" and its rulings on levels by session, statement and transaction;
  until then it stays all decided.
- Each host picks its own default level.
- A host may answer its own client "not confirmed" when the level in force explicitly
  requires a spread and it is not reached (a mail server must not accept a message only
  one disk holds). The write is still kept and still spreads. Each host offers a
  one-node level so that nothing is forced to refuse.

### The boundary between Dannan and Dagda

- Not ruled. To be decided after the state table is written: one store behind Dagda with
  a mode per operation, or Dannan's engine used directly by hosts as now.

### The release

- Dannan 0.16.0 becomes the membership redesign, with the fixes already written that do
  not touch membership (the session test race, the outcome lifetime fix, the conditional
  forget).

### Round seven (2026-12-25), refining the rulings above

- The even-list tie-break answers only "may this half decide", for the member list and
  for each replica set by that set's own recorded order. It never counts towards
  durability: spread is always the real number of nodes holding a write, so
  `replicated` in a set of two still means two disks and reports one when one holds it.
- "A delete the cluster saw always wins" covers only what the cluster had seen. A write
  made afterwards on a separated node, which the cluster never saw, merges by the
  ordinary later-write rule and may bring the item back. Expiry is not a write. A
  restored backup takes a new writer id. Dagda's design states each case.
- The merge hold is for exceptional cases only. Each host is expected to design a real
  merge of its data, so that clusters with the same key usually merge unattended. (The
  hosts had reported that nearly every merge would be held; the maintainer chose "Hosts
  must make merges work".)
- A node waiting at first start accepts merged writes only where the host can apply its
  own access checks with what the node holds. A host with nothing to check against, or
  nothing to serve yet, answers "waiting for the cluster": a named state, not a fault.
  First start only; a node that has been a member keeps serving when cut off.

### Round eight (2026-12-25)

- Kvasir has mergeable tables, in both shapes: tables that are only added to, and tables
  whose rows change (the later write wins, the loser recorded). Put to him as Kvasir's
  proposal (`kvasir/build/2026-12-25-mergeable-tables.md`): declared per table at CREATE,
  never the default, the table and not the level picks the kind, a transaction over both
  kinds decided as a whole. Standard tables stay the default and fully ACID. (The
  recommendation was add-only first; he chose both shapes.)
- "Answered now, decided later" is Kvasir's own, built from the two kinds: a held queue
  on its own disk, then an ordinary decided operation. The model keeps two kinds, and
  Dannan and Dagda gain nothing for it.
- Every condition is decided. A write that carries a condition ("create only if
  absent", If-Match, "add this id if unused") needs a majority; a node cut off from it
  refuses the write at once. A merged write carries no condition. (The recommendation
  was that the caller says which it means; he chose one meaning.)
- The records: asked what to commit, he answered "Rethink given this new context before
  doing anything". Nothing is committed; this file and the plan stay as they are until
  it is put to him again.

### Round nine (2026-12-25)

- "Every condition is decided" covers the conditions a CALLER asks for (If-Match, SET
  NX, create-only, O_EXCL on a deciding mount). A node's own guard, judged only on what
  that node itself holds and read from nobody else, is part of a merged write: it may
  refuse on what the node holds (EEXIST, "you have not read the current value"), never
  for want of other nodes. Two sides can each pass it; the merge then keeps both or the
  later, by the space's rule. A caller who needs one winner asks for the decided form.
  Settling a keep-both key ("replaces these writes, which this node holds") is such a
  guard, so a merged space can always be settled; Dagda's notes B1 and B2 are reworded
  to say so.
- After a merge, both sides' administrators administer the whole. (The recommendation
  was that no one gains power by a merge; he chose this, told that a lone node founded
  with the cluster key then becomes a way to administer a cluster.) Who keeps a name
  held on both sides is not ruled by this.
- A decision made by the tie-break half is final the moment it is decided, and its
  answer carries the real number of nodes holding it. A host whose level needs more
  disks waits for that spread and may answer "not confirmed". If the one disk is lost,
  the decision is lost with it.
- The records: one short stop entry goes at the top of `TODO/ACTIVE.md` (development
  stopped by the maintainer since 2026-12-25 pending a cluster model design; only the
  three approved fixes land), with no rulings, no other projects and no faults,
  committed with the first fix's landing. This file and everything else stay local and
  uncommitted.

Draft 1 of the table has been checked by the hosts (the coordinating session's file,
"State table draft 1"). To fold into draft 2: an S19 row in Dagda's half (a stranger is
not caught up, whatever "a cluster of one" says); `caught_up` and `may_decide` per
replica set or space, told to hosts when gained and when lost, and on read answers;
merge-begun and merge-ended events on the staying side with one id, and an "arriving"
answer meanwhile; a "merging" state in which the old line still decides what has not
moved; what is handed at a yield (each name's value as the yielding side's majority
held it) and, after a fork, each name's value at the fork; the members given up by a
force retire; spread counted from the members that hold a space, recorded in the agreed
list; a set-moving state for replica sets; a set that lost more than half its stores
has no exit; a restored writer must be found and given a new writer id before heads
merge; a lease alone never holds a merge and a retired member's lease is free to take;
a hosted system's stored-format version in the agreed list; "carries its line id, or
has a merge rule for a clash"; columns for opening a space and for a commit asking a
spread; a merged "renew" (Lir).

From the later checks (Lugh, Kvasir, Ilmarinen), also for draft 2: "founded with nothing
yet" is a different state from "stores lost" (a lone node that lost its store is
`not_caught_up` until an operator says start again without the data, or a database
opens empty); column D splits into "asked here" (may, passed to a member that can
decide) and "votes here"; a column for a local read of decided data, possibly behind
and marked so (or a cut-off node serves nothing); the fresh meaning of caught up
("behind no holder now, more than half heard") keeps its own name beside the latched
one; a forced side needs its own line id; the merge kept as a fact in the agreed list
("line Y joined line S") for nodes returning months later; a member recorded without a
capability is kept out of the sets that need it, never stops them; `no_majority` names
the set that lacked it; a reason for a clock out of bounds; the pure function also
takes each table's replica count and spread; where yielded decided data is kept until
written into the staying side, across a restart, and who does the work; whether a host
may raise its own incarnation for a lost local store.

Needs the maintainer: a node away longer than the tombstone window brings back OLDER
writes the cluster deleted (a file public again, mail sent twice, an expired key back
for ever), seen by three hosts; a node with a wrong clock stamping merged writes; who
keeps a name held on both sides; Lugh's "If-Match: *" as no condition (so a cut-off
node can disable a stolen account) and unique-name create; Ilmarinen's push and issue
numbers; Aonbharr's tenants (his 2026-12-24 keep-both choice) and uploads on a retired
node; Kvasir Q6 to Q8.

Not yet put to the maintainer (2026-12-25): Dagda's delete design
(writer and number on every register, tombstones dropped by age, nothing waits for a
member) with three points for him; Dagda's first-write exceptions ("create if absent"
can make a thing twice; a no-merge space); an object nobody reachable holds; what
"strict" means; and Dagda's reading that old and new Macha nodes cannot talk, so
Macha's upgrade order is a split with both sides writing (Macha to confirm).

### Round ten (2026-12-25)

- A late return. A node away longer than a space's delete-marker window, or restored
  from an old copy, is never merged blind. The window is a stated, settable limit per
  space; the agreed list records when each member last merged, so the cluster knows.
  Such a node rejoins as not arrived; what it holds that the cluster does not is handed
  to each host's merge marked "late" (the host keeps, drops or asks). Nothing is thrown
  away by Dannan or Dagda and nothing deleted reappears unless a host says so. (Dagda,
  by reading: under keep-both the per-writer marks, never removed, already tell "seen
  and removed" from "never seen" for good, so only a write the cluster never saw can
  return, and its lateness is knowable; later-write-wins registers carry no writer and
  number today and do come back, which the delete design closes.)
- "If-Match: *" names no version, so it is the node's own guard, judged on what the
  node holds: a merged write a cut-off node accepts. A real version tag is the caller
  asking for one winner and is decided. A condition an API forces on every call, naming
  no version, is not a caller's choice.
- A name held on both sides at a merge: the staying side keeps it. The yielding side's
  is kept whole under a marked name, never dropped and never merged into the other, and
  any administrator may rename, join or remove it afterwards. One rule for every host.
- One commit over both kinds is decided as a whole: a commit that touches any decided
  item is a decided operation, all or nothing, and needs a majority. A host that wants
  the merged part to succeed when cut off writes it as its own commit and designs the
  steps and the recovery itself.

Raised by the hosts against round nine, for the next round: a real If-Match on a key
in a merged space (Louhi, Epona, Lir, Anghammarad; the web standard 1.5 requires
If-Match on admin objects, so every host following it meets this; proposed reading:
If-Match with a real tag on the wire means decided, and a merged write may carry a
held-version field, named as a guard, that promises "this node held what you saw" and
never "nobody else changed it"); a yielding node's user with every right and no
password must not cross a merge (Mimir); Dagda's Q1, a cut-off rename of a file with no
reachable copy (Dagda and Ath now lean to accept and report "named, and gone"); a wrong
clock, which lateness also rests on.

### Round eleven (2026-12-25)

- If-Match with a real version tag, on the wire, always means decided and needs a
  majority. An object kept in merged data does not take If-Match; it may carry a
  held-version field, named as a guard, that promises "this node held what you saw" and
  never "nobody else changed it". Each host says per object which kind it is. The web
  standard's section 1.5 (If-Match required on admin objects) is to be amended to say
  so.
- Nothing without a credential crosses a merge: a built-in or default account, and any
  identity with no credential, stays behind; the staying side's own stands. Named users
  and administrators with credentials cross with their rights.
- A commit that names stored data of which no copy is in reach is accepted. If the data
  was collected meanwhile, the thing comes back with its name and no data, and that is
  its own named answer and event ("named, and gone"), never silent. The bound on owed
  claims, itself a refusal, goes.
- A wrong clock never refuses a write. A node that can see peers and finds its clock
  beyond a bound stamps with the cluster's time and tells the operator. A write that
  arrives at a merge stamped further ahead than the bound may not win by its stamp: it
  is handed to the host marked "clock out of bounds", like a late return.

Raised against round ten, for the next round: the scope of "the staying side keeps the
name" (things two clusters founded apart each hold under one name; not keys of ordinary
merged data, not one thing of the same identity on both sides after a fork);
misdirection (the yielder's clients still address the old name and would silently reach
the staying side's thing: Kvasir, Ath, Aonbharr, Louhi) and an identity beneath every
name, made at founding; the marked copy of a user keeps its password and rights (Mimir:
it cannot sign in until an administrator acts); what a node's own administrator setting
is once administrators are cluster data (Fintan: seeds at founding, then a per-node
break-glass, logged, never crossing a merge); a confirmed mail address or provider
subject against an unconfirmed one (Epona, Anghammarad) and joining two people's
accounts only with proof from both; late data for hosts with their own merge must reach
them apart from the merge function, marked, durable, with a stated end (Ilmarinen,
Aonbharr, Mimir, Dagda). For the table review: do decided spaces live in Dagda on
Dannan's engine.

Raised against round eleven (the coordinating session's "Round eleven clashes"):

- "Nothing without a credential crosses", read literally, drops real identities: a person
  not yet enrolled or just recovered (who may own a POSIX id and files), a public app
  with no secret by design, organisations and token-less users that own repositories
  (Lugh, Ilmarinen, Epona, Mimir). Every host asks for: the rule covers identities
  usable WITHOUT a credential (built-in, default, `nopass`, open); the others cross and
  still cannot sign in. Lugh: credentials are node-local until its P8.5.
- A node with no authenticator grants everything on loopback (Fintan); in a mixed
  cluster that administers the whole cluster. With "administrators as cluster data".
- The out-of-bounds mark and the late mark must be carried in the heads or worked out
  from the heads alone (Ath, Dagda); two marked writes are ordered by stamp.
- Hosts' own stamps inside values win merges by the host's wall clock (Lugh, Epona,
  Ilmarinen): they need the corrected cluster time as a clock port with the bound, and
  both marks on each version of a keep-both key when read. Table work.
- Dannan's clock (Mimir, contract/hlc.cpp): a lone node restarted more than 5 s behind
  its ceiling issues no stamp, so refuses every merged write; a node that ran ahead
  cannot stamp below what it issued. Dannan's to design.
- A final "none" ("named, and gone") needs every member of the object's set to answer.
  It is an answer, not a refused operation: until then the read says "copies
  unreachable". A note for the maintainer, not a question.
- The web standard's section 1.5 is amended and in force (the maintainer, through the
  coordinating session): decided objects take If-Match; merged objects take the guard
  header `If-Held`; no route forces If-Match on merged data.

### Round twelve (2026-12-26)

- "Nothing without a credential crosses" covers only what works without one: identities
  usable WITHOUT a credential (built-in, default, no-password, open accounts) never
  cross, and the staying side's own stands. An identity that simply has no credential
  yet (not enrolled, just recovered, a public app with no secret, an organisation, a
  token-less owner) crosses with what it owns and still cannot sign in until it has one.
- The kept name applies to things founded apart only: a named thing each cluster created
  separately, with different identities (accounts, users, roles, volumes, tenants,
  databases, indexes, host names). Ordinary merged data (keys, rows, paths, topics)
  follows its own space's merge rule. One thing of the same identity on both sides,
  after a fork, merges by the host's rules.
- The old name: refused, with a named reason. Every named thing has an identity beneath
  its name, made when it is created. A client, mount, grant or token that last saw the
  yielder's identity is refused at the old name with a reason that gives the marked
  name; it is never silently served the other thing. Stored data is keyed by that
  identity, so two things of one name cannot merge by accident.
- The marked copy of a user is kept whole and cannot sign in: it keeps what it owns and
  its rights; its sessions and tokens end at the merge; an administrator renames, joins
  or removes it.

For round thirteen: administrators and the authenticator as cluster data, with the
loopback grant (Fintan); a name fixed by an outside protocol (Manannan's zone: record
sets merging one by one, both secrets signing); the late data's end; proof of person (a
confirmed address or provider subject against an unconfirmed one; joining two people's
accounts). From Macha (its first check): can the redesign found a cluster over existing
stores (four live nodes on old versions cannot roll forward); each node forgets an
absent peer by its own timer; a head whose content cannot be fetched is dropped after
a grace time, which throws data away in live code (the family of Dagda's T17); a
"holder gone" sign for its recording takeover; collection held while versions are mixed.

### Round thirteen (2026-12-26)

- A node's own administrator setting: seed, then a logged break-glass. Administrators
  and the sign-in method are cluster data from founding; a node's settings seed them
  once, and the staying side's stand at a merge. Afterwards a node's own setting is only
  an emergency way in, set by whoever controls that machine: every use is logged and
  reported to the whole cluster, and it never crosses a merge. A node with nothing
  configured grants nothing.
- A name fixed by an outside protocol: merge item by item. A named exception to the
  kept name: where an outside protocol fixes the name (a DNS zone), the two sides'
  things merge one item at a time (record set by record set) and both sides' secrets
  stay valid. Only an item both sides changed differently is kept both ways and reported
  for an administrator. Each host lists such kinds in the state table.
- Late data ends when the host answers each item; items unanswered past a stated time
  (settable per space) are handed to an operator to decide, and the node reports how
  much it holds and since when. Never dropped by age alone.
- People: proof beats side, and joining needs both. A confirmed address or provider
  identity keeps the name over an unconfirmed one, whichever side it is on; between two
  confirmed, the staying side keeps it. Joining two accounts into one needs proof from
  both people; an administrator alone may rename or remove, not join.

The identity beneath a name, as a mechanism (Dagda, after round twelve; not a ruling):
inside one cluster a first write is never refused, so two cut-off members may each be
first to write one name, and those must be one thing. So an identity cannot be made by
whichever node writes first: a space's identity is the identity of the cluster it was
created in (made when one node founds, kept in the agreed list), with its domain and
name. One cluster split and healed: one identity, merges. Two clusters founded apart:
two identities under one name, the kept-name ruling. After a merge the yielder's
identity stays on record so its things stay addressable; a new thing takes the staying
cluster's. A host adds a per-thing identity of its own only where its create is
decided. Not designed: a thing ended and made again under one name in one cluster.

### Round fourteen (2026-12-26)

- An existing cluster: found over the existing stores. All nodes stop once; the new
  version starts on the old state directories, and one operator act founds the cluster
  with the old members as its first agreed list, keeping every store as it is. Proved on
  a copy of the live data before it is run for real. A requirement on the redesign, for
  Macha and every later host. No rolling upgrade from the old wire; no copy-and-restore.
- A host's say before an automatic retire: the host may hold, an operator can end it. A
  host is told before a member is retired automatically and may hold the retire with a
  named reason while it moves what that member held. A held retire is reported to the
  whole cluster and ends at the host's answer or an operator's act, never by itself.
  The tie-break decides membership only; a host's own thresholds are the host's and are
  never lowered by it. (Answers this half's Q4.)
- Numbers unique across the cluster: accept now, number when decided. The thing is
  created at once under its identity and works without its number; the number is given
  when a majority can be reached, in one agreed order. Where an outside protocol needs
  a number in the reply itself, the host gives one from a block that belongs to that
  node or line alone, so two sides can never give the same one. A host states which of
  its numbers are which. (Bears on Q7.)
- A lone node whose stores are gone: it says so and waits for an operator. "Founded with
  nothing yet" and "stores lost" are two states. A node that knows it once held data
  and now finds none reports that and refuses the lost data's reads and writes with a
  named reason, until it meets a member that holds the data or an operator tells it to
  start again without it. Not an exception to rule 1: it refuses because data is
  missing, not because it is alone.

Dagda's answer for the maintainer (2026-12-26): no objection to rounds one to thirteen.
Open with it for the table review, as questions and not objections: collection in a
minority (its Q2), which set a lease counts (Q3), a no-merge space (Q4), the per-writer
marks' cost (Q5), that a final "none" needs every member of an object's set, and a
thing ended and made again under one name. Its fork addition: a first write made
holding no head has a provisional identity until the node meets its own line's holders;
a space from before a fork that no member of the forced side holds is, to that side,
never seen. The zone exception needs one new act: the host asks that the space of
identity X be joined into identity Y, recorded in Y's head.

### Round fifteen (2026-12-26)

- A majority of what: the members that hold it. A decided change is counted among the
  members that hold that data: its set, worked out from the agreed list, and only
  members that run that system. Changes to the member list itself are counted over the
  whole list. A change touching several sets needs a majority of each and is refused
  whole, with the set named, if any lacks one. (Answers Q10 and Dagda's Q3; the per-set
  states Mimir and Kvasir asked for are table work.)
- A set that lost more than half its holders is re-formed automatically. Once the lost
  holders are retired by the cluster's majority, the set is re-formed from the list and
  the survivors' data stands; it is reported that decisions only the lost holders held
  may be gone. A lost holder that returns brings late data for the host, never merged
  blind. To make this safe, a member cut off from the majority of the cluster stops
  voting in its sets before it can be retired (a fence by elapsed time, shorter than
  `dead_after`; a held retire keeps the member in its sets, so no fence is needed for
  the hold).
- "Gone for good" is answered when every holder has answered none or been retired.
  Until then the answer comes at once as "copies not in reach", naming the silent
  member; nothing waits or is refused. It is an answer, not an operation that needs all
  members; it can come later than the loss by the retire time (and by a hold).

Dagda on round fourteen (no objection): founding over released stores needs four stated
rules (the founding identity must not need a rewrite of twice the storage; released
registers carry no writer and number and must not be stamped by each node at founding;
the first list records each member's storing advert and capacity as they were, so
nothing moves, proved by counting what repair wants to move; leases lapse at the stop).
The mark of what a node has held lives in Dannan's state, recorded by store directory
and by space identity, so a node of several disks that loses one refuses only that.

### Round sixteen (2026-12-26)

- Cleanup of an object nothing refers to: when every member answered or was retired.
  A node removes such an object only when every member of the agreed list has answered
  that it refers to none, or has been retired. A cut-off group removes nothing; one
  member away holds cleanup back until it returns or is retired, so disk is freed later
  and no data is lost. A wait ended by retirement, not a refused operation. This
  replaces the choice of 2026-12-21 ("present nodes answer"), in the light of round
  eleven. (Answers Dagda's Q2.)
- The boundary: a host's decided data lives in Dagda, on Dannan's engine. Dagda holds
  decided spaces beside merged ones, built on Dannan's agreement engine. A host on
  Dagda sees one store with a kind per space and one commit over both kinds. Dannan
  stores nothing of a host's: it keeps the member list, founding, placement, the clock
  and the engine. A host with its own storage may still use the engine directly.
- A unique name inside one cluster: accept now, confirm the name when decided. The
  thing is created at once under its identity and works; its name is held as not yet
  confirmed and is confirmed when a majority can be reached, first decided first. The
  one that loses the name is kept whole under a marked name. For people, round
  thirteen's rule stands first: a confirmed address or provider identity beats an
  unconfirmed one.

Dagda: no objection to round fifteen; agrees with the boundary as ruled. From its lease
fence, owed by Dannan's half: a formation count for each set in the agreed list, raised
whenever a set is re-formed, so a lease's number never goes back.

### Round seventeen (2026-12-26), Dagda's questions in its wording

- One space opened with different settings on two cut-off members: one side's settings
  stand, chosen the same way on every node from the two sides' records alone (the
  earlier opening). The other side's writes go to the host marked "options differ",
  handled as late data is, and that node is told so when it next opens the space.
  (Dagda's Q4a.)
- A space with no merge rule: every space says its kind when opened, merged (naming its
  merge rule) or decided; one that names neither is refused at open. Such a space
  already in an existing store becomes decided when the cluster is founded over it.
  (Dagda's Q4b.)
- Writer marks: a finished writer's mark is dropped once every member of the set has
  merged past its last write or been retired. Anything arriving later from a dropped
  writer is late data and goes to the host. No limit that refuses. (Dagda's Q5.)

After this round every question raised to Dannan's session is either ruled or table
work. Left open by both halves, not designed: a thing ended and made again under one
name in one cluster.

### Round eighteen (2026-12-26)

- Ending a whole space is decided. It destroys and is rare, so it needs a majority; a
  cut-off node cannot end one and is told so by name. The agreed record of the end
  carries a count for that name, and a space's identity is the cluster's identity, its
  domain, its name and that count; so a space made again is a new one, and a write for
  the old one arriving later is late data for the host. Deleting items inside a space
  stays merged and is never refused. (Dagda's proposal; closes the last case neither
  half had designed.)

Dagda's answer for the maintainer against rounds one to seventeen (2026-12-26): no
objection. Beside it, not objections: the boundary ruling gives Dagda work that exists in
no form (decided spaces; one commit across a decided and a merged space); nothing is
built for any round; its recorded faults T13 to T17 stand, T17 in a released version.

### Round nineteen (2026-12-26)

- A git push is merged; the old value is the node's own guard. A condition that an
  outside protocol forces on every call is not the caller's choice: it is judged on
  what that node holds, and the write is merged, never refused for want of other nodes.
  A branch moved on both sides of a cut is kept both ways and reported as a conflict to
  settle. Cost accepted: two people using `--force-with-lease` on two cut-off sides both
  succeed. The same holds for any outside protocol that forces a version on every call.
  (Ilmarinen's one objection, removed.)

Readings confirmed to hosts by Dannan's session (not rulings; each follows from the text):
a host's hold on a retire has no time limit and its reason is the host's (Kvasir: "it
would cost a set its majority" is such a reason; that table refuses commits meanwhile);
"accept now, confirm the name" is for named things, not for unique values inside a
decided table or for a sale, swap or bid, which are decided; a host says which of its
numbers are decided (Mimir's INCR) and which come from a node's block; a node that keeps
data in memory only records no stores, so it is never "stores lost", and such data is
exported and restored at the founding; a host may give a thing a random identity when it
is made, each make being a separate act (Aonbharr's tenants, Louhi's projects by its own
choice merge instead); a run-once promise holds within one line (D9); Macha's own merged
history is not a Dagda space and round seventeen's "becomes decided" does not touch it;
Lir's merged-renew ask is withdrawn; seeded settings are the staying side's while named
administrators with credentials cross (Epona).

### Round twenty (2026-12-26)

- "Its own identity, made at creation." Cluster, domain and name identify storage spaces
  only. A thing a host creates by an explicit act (a person, group, application, tenant)
  gets a random identity when it is made, even on a cut-off node, and its name is only
  an attribute; a retry carries the same identity. Two "alice"s made apart are two
  accounts, and rounds thirteen and sixteen decide who keeps the name; an "alice"
  removed and made again is a new account. Each host states which of its kinds work
  this way; a kind whose name really is the thing (Louhi's projects) may still merge as
  one. This replaces the earlier note here that a host adds its own identity only where
  the create is decided. (Lugh's objection, removed; Aonbharr's tenants.)
- "The staying side's site." A web host name held on both sides of a merge: the refusal
  of the old name binds everything that carries an identity (upload keys, tokens,
  grants, an administrator's client). A plain visitor, whose browser sends only the host
  name, gets the staying side's site; the yielder's site is kept whole under a marked
  name and the operator is told at the merge. Cost accepted: the browser sends the
  staying side's site any cookies it still holds from the yielder's site at that host.
  (Aonbharr.)
- "All five." Mimir's holds on a merge are accepted as its named exceptions: the yielder
  has keys in a database number the staying side lacks; the yielder's data does not fit
  the staying side's memory limit; one side is a restored copy of the other with no fork
  recorded (this one goes once a restore always records a fork); one side's version
  cannot read the other's data; the operator's listed key patterns match keys on both
  sides. Each is reported with its named reason and ends when its cause is removed or an
  operator acts.

### Round twenty-one (2026-12-26)

- "Yes, a plain add is accepted." An exception to "a decided key takes no merged
  writes": a cut-off node may accept a plain add (Mimir's LPUSH, RPUSH, SADD) to a list
  or set that became decided only through pops. The add cannot disturb a pop, so nothing
  is delivered twice because of it; the element joins when the node is back in touch,
  after what the majority already holds. Keys last written under a condition or by a
  script stay strict. Generally: a host may name the adds to a decided thing that cannot
  disturb what was decided.
- "The exact name wins at once." Aonbharr's older wildcard host name against another
  tenant's newer exact name: as today, the more specific name wins as soon as it is
  claimed. The recommendation (the older wildcard holds it until released) was not
  taken. Aonbharr's own product rule; nothing in the model changes.

Dagda, with these: the repair record lives in a merged space of Dagda's own, one key per
storing member and incarnation; Dannan's list gives the placement version. Moving a key
from a merged space to a decided one is one decided commit over both kinds; a space whose
keys can move should be keep-both, because a cut-off write the cluster had not seen
arrives later and must stand as a sibling beside the "moved" remove. A host that gives
each of its things a space of its own names the space by the thing's random identity,
never by its human name.

### Round twenty-two (2026-12-26)

- "Decided, with its promise stated." A DNS UPDATE with a prerequisite, on a zone that
  takes merged changes, is decided by a majority against everything the majority has
  seen; a cut-off node refuses that one update with a named reason, and plain changes
  stay merged. The promise is "held as far as a majority had seen": a cut-off plain
  change arriving later still merges item by item, kept both ways and reported. Allowed
  only for a condition an outside protocol defines; a host's own web API keeps the
  `If-Held` guard on merged objects (round eleven stands for it). Cost accepted: DHCP
  name registration stops on a cut-off node. (Manannan's reading question.)

### The collection (2026-12-26)

Through the coordinating session: Dagda and all fourteen projects (Macha, AthenaSIP, Ath,
Lir, Lugh, Mimir, Kvasir, Fintan, Epona, Louhi, Anghammarad, Aonbharr, Ilmarinen,
Manannan) have "no objection" to rounds one to twenty-one. Lugh's and Ilmarinen's
objections were removed by rounds twenty and nineteen. The maintainer then (2026-12-26):
"you must iterate on the draft until you have a workable design. Use whaever resources
you need to."

### Round twenty-three (2026-12-26): the reach of round twenty-two

Asked because six hosts' "no objection" to round twenty-two rested on readings, and its
wording ("a condition an outside protocol defines") read literally caught more than DNS.

- "Round nine stands." On a mount not made a deciding mount, the file create flags
  (O_EXCL, RENAME_NOREPLACE, XATTR_CREATE, XATTR_REPLACE) are the node's own guard:
  EEXIST from what that node holds, the write merged, never refused for want of other
  nodes. Two cut-off sides can both create a name; the merge keeps both and reports it.
  On a deciding mount they stay decided. (Macha, Ath.)
- "It chooses rows; the node's own guard." A WHERE on an UPDATE or DELETE of a table its
  creator declared mergeable is judged on what that node holds and the write is merged.
  Cost accepted: two cut-off sides can both pass `AND version = 3` and both be told one
  row changed; the later write stays and the other is recorded. Standard tables stay
  decided for every WHERE. (Kvasir.)
- "Round twenty-two: decided." A file PUT or DELETE carrying If-Match, If-None-Match or
  If-Unmodified-Since (RFC 9110) on Aonbharr's file store is decided by a majority; a
  cut-off node refuses that one call with a named reason; plain uploads stay merged; the
  promise is "held as far as a majority had seen". Its admin API is unchanged.
- "Round twenty-two: decided" (the recommendation, round nineteen, was NOT taken). A SIP
  PUBLISH carrying SIP-If-Match (a refresh, change or removal of presence, RFC 3903)
  needs a majority; a cut-off node refuses it with a named reason and accepts only first
  publications. The option he chose names PUBLISH only. My reading, not a ruling: Call-ID
  and CSeq on REGISTER, which every request carries, stay under round nineteen (the
  node's own guard); to be confirmed with AthenaSIP, and back to him if it objects.

Readings confirmed with these (not rulings): `git push --atomic` adds no condition and
stays under round nineteen, each branch kept both ways on its own (Ilmarinen); Manannan's
admin API takes `If-Held` on record sets, never If-Match.

The rule as it now stands, for the consolidated text. A condition on a write to a merged
thing is one of three kinds, and each host lists which of its calls is which:
(1) forced by an outside protocol on every call: the node's own guard (round nineteen);
(2) a protocol's own choice of name or row on a thing its creator made merged (file create
flags on a mount not made deciding, a WHERE on a mergeable table): the node's own guard
(rounds nine and twenty-three); (3) an optional condition an outside protocol defines, by
which a caller asks that nobody else changed the thing: decided, "held as far as a
majority had seen" (rounds twenty-two and twenty-three: the DNS prerequisite, the HTTP
conditional headers, SIP-If-Match on PUBLISH, and the calls the hosts listed). A host's
own web API uses `If-Held` on merged objects (round eleven).

Calls under kind (3) as the hosts listed them: DNS UPDATE with a prerequisite (Manannan);
if_seq_no with if_primary_term, op_type=create, _create, the _bulk create action,
version_type=external (Fintan); the first conditional command on a still-merged key (SET
NX/XX/GET, SETNX, MSETNX, HSETNX, RENAMENX, ZADD and EXPIRE with NX/XX/GT/LT, LPUSHX,
RPUSHX, RESTORE and COPY without REPLACE, XADD with an explicit id), which also turns the
key decided, and WATCH on a merged key (Mimir); IMAP UNCHANGEDSINCE and JMAP ifInState
(Anghammarad); the LDAP Assertion control (Lugh); Git LFS locks (Ilmarinen, planned);
HTTP conditional headers on files (Aonbharr); SIP-If-Match on PUBLISH (AthenaSIP).

Round twenty-three, after the ruling (2026-12-26). AthenaSIP accepts the PUBLISH ruling and
agrees that Call-ID and CSeq on REGISTER stay under round nineteen. It will carry the
refusal as SIP 412 with the named reason in a header, so that a phone makes a fresh first
publication (RFC 3903); Dannan's reading, not a ruling: the outside protocol's code is the
host's own. Costs it states, from design, untested: withdrawing presence (Expires 0) fails
while cut off and the last state shows until it expires, up to an hour; each cut-off
refresh leaves the previous publication until it expires; after the cut heals the
leftovers clear by expiry. A correction to the first bullet above (Ath): on a deciding
mount only O_EXCL and RENAME_NOREPLACE are decided (the maintainer's earlier "Only O_EXCL
and NOREPLACE"); XATTR_CREATE and XATTR_REPLACE are the node's own guard on every mount.
All fourteen hosts: no objection, rounds one to twenty-three.

### Round twenty-four (2026-12-26): no merging of clusters; no "may found" flag

Asked by the maintainer himself ("Does it dramatically simplify the design if we say that
two clusters with the same key cannot merge, and that only new nodes or nodes previously
connected to a cluster can join?"), then put as two questions.

- "No merging." Two clusters with the same key do not merge. A node may join only if it is
  new (never founded) or was once of this cluster; a node founded in another cluster is
  refused with a named reason. This REVERSES the first day's ruling that such clusters
  merge automatically, and with it the parts of rounds seven, nine to thirteen and twenty
  that rest on a merge of clusters: the merge hold and each host's merge of its data,
  Mimir's five holds, the hand-over of a yielding cluster's decided data, administrators
  and credentials across a merge, the name kept by the staying side for things founded
  apart, the web host name held on both sides, the outside-fixed name merging item by
  item. Forks from a force retire still rejoin: those nodes were once one cluster. What
  those rounds ruled for a fork, for cut-off members of one cluster, for late returns and
  for names unique inside one cluster stands.
- "It never founds, and we eliminate the 'may found' flag." A node with peers configured
  never founds, whatever it reaches; the setting goes. Dannan's reading, to be confirmed
  in the design: a node with no peers configured founds a cluster of one; a node with
  peers configured waits and joins; founding over existing stores stays an operator's act
  (round fourteen). The first day's "set to yes with peers configured, it founds alone and
  later merges" is reversed.

Taken round the hosts and Dagda the same day (the maintainer: "I will want consensus from
all projects now that we've decided this"):

- All fourteen hosts answered through the coordinating session: no objection to either
  part, and none needs two separately founded clusters to become one. Anghammarad also
  answered directly (its second site comes in by found-over, new nodes join, the old mail
  is a one-time import).
- Costs the hosts stated and accept. No export or import exists for Lir, Macha, AthenaSIP,
  Epona, Aonbharr, Louhi or Lugh; the others move data between clusters by their own
  paths (Mimir's dump, restore and migrate; Fintan's reindex or snapshot, owed; Kvasir's
  dump and load, owed; Manannan's zone transfer, keys not carried; Ath by mounting both;
  Anghammarad by a mail copy; Ilmarinen by a mirror, which carries history and not users,
  keys, tokens, rights or large files).
- Points for the design. One shared configuration listing every peer makes every node
  wait for good: the guide and the `waiting` state must say one node starts without
  peers, or founding is an explicit operator's act (Lugh's preference; to the maintainer).
  A founding node never given peers that loses its disk founds a new empty cluster and
  serves it: the operator adds peers to the founding node once others join, and status
  says so. "No peers" matters only at a node's first start. The refusal of a node founded
  elsewhere names both clusters; the wipe is the operator's act. The force-retire section
  must stand on its own now that the merge section is gone, with the steps by which the
  losing side's nodes rejoin, an event naming both sides and the winner, whose
  administrators stand, and an end for members that never return.
- Dagda: no objection. One identity across a fork holds on two conditions: an end on the
  losing side is handed over, not applied (R24-1); on a forced side a member retired by
  force does not count as retired for cleanup until the fork is closed (R24-2, for the
  maintainer: a forced side keeps everything from the fork until an operator closes it).
  Changes it asks: the cluster's id need not be in each space's id on disk or wire, a
  store being bound to its founding once (R24-3, a reading of round eighteen for the
  maintainer); "new" means never founded and never a member, not empty (R24-4); numbers
  made on two sides of a fork are never equal and every later number is above both
  (R24-5). Its half of the table has a round twenty-four section.

### Round twenty-five (2026-12-26): one voting group, asked and refused

The maintainer asked what single change would most simplify the design again. Dannan's
answer: one voting group, the member list, deciding every decided thing, with sets saying
only where copies are kept; that removes formations, both hand-over cases and the fence
as a safety mechanism. Its cost: every member takes part in every decided operation, so
decided throughput does not grow with nodes and the fan-out grows with the cluster.

- "No, we need to keep per-set voting." Each set stays its own voting group. Formations,
  the two hand-over cases and the fence stay, with the safety review's fixes.

### Round twenty-six (2026-12-26): no forks; an explicit founding act; a hold's reach; a space's bytes

Four questions put by Dannan, each ruled as recommended.

- "Force is found-over." An operator's force on a minority is the same act as founding
  over: the forced nodes become a new founding made from their stores, and its first
  record carries the old member list. There are no forks and no lines. A node of the old
  cluster that returns and cannot decide on its own joins by itself as a former member:
  its merged data merges as late data and its decided values go to the host. If both
  sides are alive and can decide, nothing is automatic: each refuses the other by name
  and the operator rejoins nodes. This REVERSES round twenty-four's "forks from a force
  retire still rejoin" where both sides can decide, and makes "a side that never forced
  always wins" the operator's choice and not an automatic rule. Either way a forced side
  keeps its deletion marks until the missing members rejoin or an operator declares them
  gone for good (Dagda's R24-2, accepted with this ruling).
- "Explicit 'found here' act." A node founds only when an operator, or a host's
  installer, runs a one-time found command. A started node that is not founded waits,
  whatever its configuration. One configuration fits every node; a founder that loses its
  disk waits and does not serve a new empty cluster. This replaces Dannan's reading in
  round twenty-four that a node with no peers configured founds a cluster of one. Not an
  exception to rule 1: a node that was never founded is not a cluster yet, and a founded
  node of one works alone.
- "Only what the hold names." A host's hold on an automatic retire names the spaces it
  protects and keeps the silent member's seat only in those sets. Everywhere else the
  member counts as retired: other sets re-form and decide, cleanup goes on, and what the
  member brings back there is late data. Narrows round fourteen's hold, which read as
  keeping the member in every set. (Dagda's proposal.)
- "Bound once." The cluster's identity is not written into every space's id. A store is
  bound to its founding once and a session states it once; a space's id on disk and wire
  is its domain, its name and its count, the same bytes as before when the count is
  nought. Founding over renames nothing. Given up: one head file copied by hand between
  two clusters under one key would open; a whole store bound to another founding is
  still refused. A reading of round eighteen. (Dagda's R24-3.)

The hosts and Dagda on rounds twenty-five and twenty-six (2026-12-26, through the
coordinating session; all fourteen hosts answered explicitly):

- No host objects to round twenty-five or to any of 26.1 to 26.4.
- Manannan: no objection to 26.1 on one condition: a node named in the first record of a
  planned found-over comes back as a member and merges ordinarily, and data equal to
  what the cluster holds is never handed over as late. The design meets it (draft 4,
  4.9).
- Kvasir: no objection; reads 26.3 as allowing one hold over a whole system, placed in
  advance and standing until released, covering every re-form without consent whatever
  its cause, with a set that still has its majority dropping the retired seat hold or
  no hold. The design has each (draft 4, 4.5).
- Epona: no objection, and no objection to round twenty-four, which it had owed.
- Asked of the design and taken: Lugh (the cause "founded over" on `member`; the
  founding named in decided answers), Lir (events for members still missing and for one
  declared gone), Louhi (the old node id kept by a former member), Ilmarinen (handed
  values never grant a role), AthenaSIP (no lease until the longest term has passed, and
  a warning line), Ath (the founding id readable from a session and a store), Mimir (a
  version check at the join), Macha (sibling foundings refused by name).
- Each host's own found step in its installer or setup, and its export and import, are
  that host's work after the stop.
- Dagda: no objection. R26-1: a count above nought carries the founding it was raised
  under (a refinement of "bound once", taken). R26-2: whether objects that existed at
  the founding are kept, for the maintainer (ruled in round twenty-seven). R26-3: its
  own part of the former member's join (the rebind, the brought data, `read_handover`).
  R26-5: an answer names its founding (taken).

### Round twenty-seven (2026-12-26): four points from the hosts and Dagda

Four questions put by Dannan.

- Objects from before a founding-again (Dagda R26-2, Macha): "Collect after a time
  limit." Objects that existed at the founding are kept for a settable time after it,
  then collected as usual. A member returning later may bring references to objects
  that are gone; they are reported to the host as late data. (Dannan recommended
  keeping them until the missing members rejoin or are declared gone; not taken.)
- A waiting node (Manannan): "Stores it holds." A node holding stores from before
  (upgraded, waiting for the found-over) keeps serving merged reads and writes from
  them; decided operations are refused `not_founded`. A brand-new node with no store
  has nothing to serve and waits. Dannan reads this as tightening the first day's
  ruling: a new node takes no write of any kind until founded or joined.
- Memory-only kinds (Mimir): "Allow, memory-only." A kind that keeps nothing on disk,
  with no peers configured, may found by a flag on its start command. Every kind with
  a store keeps the one-time act of round twenty-six.
- The pair's return (AthenaSIP): "Joins if it decided nothing." A returning node that
  durably knows it has decided nothing since the version the new founding was made out
  of (it was down, not cut off and working) stops in the old founding and joins by
  itself as a former member. One that did decide something is refused by name and the
  operator acts, as round twenty-six ruled.

Taken round the hosts and Dagda on the same day. Dagda: no objection to 27.1 to 27.4;
its details for 27.1 (one setting for the founding, 30 days proposed, nought allowed,
ending early when every old member is back or gone; the marks `held`, `brought` and
`named_and_gone` in the hand-over) and for 27.2 (an unfounded node serves alone) are in
its half. It refused a "last merged" key in the list or in a merged space: the late
judgement is its own, inside each space, from what was dropped and what the returning
member has merged, with no time.

The hosts (through the coordinating session, the same day; full text in its replies
file under "Round 27" and "Round 27 addendum answers"): all fourteen, no objection to
27.1 to 27.4, in both rounds. None relies on a new node taking writes before it is
founded or joined, and none needs waiting nodes to exchange with each other. Their
points, each taken into the design:

- 27.4. The mark follows the list's lease and is durable before the vote or lease is
  answered. Nine hosts found a gap in clearing it when the lease next rests on more
  than half (the partner has then heard the list, not the decisions made alone): it
  now clears only when what was decided meanwhile is held by more than half of each
  set concerned, and is also set on a set's own tie-break (Ath, Aonbharr). At a start
  the node asks the members of its own list as well as configured peers (Ath,
  Ilmarinen). The test is only for a node that is a deciding half by itself (Kvasir).
  The whole hand-over runs on this path, mark clear or not; every host accepts the
  path on that condition, and Louhi withdrew its wish that the operator choose.
- 27.2. Accepted, serving alone. "Write" means cluster data; a node's own identity,
  keys, logs, status and a host's local files are outside it. The merge rule that
  counts on a waiting node is the one the new build names at open, since several
  released stores record none (Manannan, Lir, Fintan, Anghammarad; put to Dagda).
  Aonbharr needs local reads of decided values a waiting node holds, marked behind;
  Kvasir needs the same on a founded node that is cut off. Fintan drops its "cluster of
  one while waiting" design. Each host named what it stops while waiting.
- 27.1. Only unreferenced objects are collected; a returning member's own copies are
  kept until its host has answered the hand-over; hosts are told before the first
  removal and an operator may lengthen the time until then; it applies only to members
  given up by a founding again (Macha, Epona, Ath, Aonbharr, Kvasir).
- 27.3. Mimir: after a power loss of a whole memory-only cluster the flag is refused
  everywhere, so the explicit act also runs on a running, waiting memory-only node; a
  founding again there is made from a running node's memory.
- 26.2, Macha: its tool must ask for the founding by name, since its `init` also runs
  on clusters that exist.

### Round twenty-eight (2026-12-26): four choices inside the mechanisms

Four questions put by Dannan, each a place where draft 4 of the design had to choose.

- What a hold does: "Move if nothing is lost (Recommended)". The silent member is
  retired from the list; in the spaces the hold names a set is never re-formed without
  the member's own answer; a set whose other members are a majority moves off it by
  their consent. A hold never ends by itself.
- When a member last merged: "Dagda judges per space (Recommended)". The list records
  nothing about merging; whether a returning member is late is Dagda's judgement inside
  each space.
- The time objects are kept after a founding again: "30 days (Recommended)", settable,
  nought allowed.
- Decisions in a set of one member while cut off: "No exception (Recommended)". Any
  decision made while cut off, in a set of any size, means the returning node is
  refused by name and the operator moves it.

### Round twenty-nine (2026-12-26): a reading of rule 2; object classes

Two questions put by Dannan with draft 4d.

- Rule 2 and the two stops: "Accept both (Recommended)". `change_pending` (a register
  that carries an unfinished change over several sets takes no other decided change
  until its verdict is known) and `directory_recovering` (a directory set re-formed
  with a reported loss serves no name of its domain until its members in reach have
  told it their entries) refuse a decided operation for a reason other than no
  majority. Both stand, as the fence does.
- Kinds of object with different counts: "Classes in one domain (Recommended)". One
  domain has a small fixed set of object classes named at its birth, each with its
  settings; they are not two domains, since collection does not cross a domain. It
  changes Dagda's contract, and Dagda tells the hosts when it does.

### Round thirty (2026-12-26): a brought domain decided by its host

One question put by Dannan before draft 4e, from Ath's follow-up and Dagda's check.

- A domain a returning node brings that the catalogue does not know: "Host may decide
  it (Recommended)". The host's explicit act decides the entry under the same identity.
  It never happens by itself and is refused while the catalogue still holds the
  domain's end. Once the end has gone the catalogue cannot tell an ended domain from
  one it never knew, so the act may bring back an ended domain, with only what the
  bringer holds; nothing else returns unasked, and the host is told the domain may
  have been ended. Not chosen: never under the old identity; remembering every end
  for ever.

### Round thirty-one (2026-12-26): how the work starts

Four questions put by Dannan when draft 4e was with the hosts ("Well, we need to
finish up and get started").

- How building starts: "Build stable parts, model 4.7 (Recommended)". The parts that
  have stopped moving (the chain, the fence and its leases, the founding act,
  formations, founding again) are built; in parallel a small exhaustive model checks
  the rule for a change over several keys, and that rule is not built until the model
  passes.
- The maintainer's review of the state table before code: "Hosts' agreement is
  enough". No separate review; once no host and not Dagda objects, work starts.
- The three parked fixes (session-room drain, sim-outcome lifetime, conditional
  forget): "Land them first (Recommended)".
- Forest Quest's offline sleepers: "Keep 7 days (Recommended)".

Also the maintainer, the same day: "I'll do tirML and forest quest questions directly
from now on".

The answers on draft 4e: all fourteen hosts and Dagda, no objection. Six sentences
were added for draft 4f (Mimir's ballot floor; Dagda's E1 to E3; the brought domain's
write as a report, for Ath and Ilmarinen; Macha's wording in 4.8).

## Proposed, not yet ruled

- Merged data needs no founding.
- A node keeps its id for as long as it keeps its state directory: retired and
  returning, or yielding after a fork, it rejoins under the same id. Only a wipe makes a
  stranger. (Louhi and Kvasir depend on this.)
- A node's state (waiting, joining, yielding, merging, new incarnation) is told to hosts
  as an event, so a host never reads such a node as whole.
- Whether a member has a capability (checks guards, keeps the stamp floor) is recorded
  in the agreed list, not judged from who is heard now.
- One place decides whether a node may vote, replacing the five that decide today.
- `retire()` and `stand_down()` as membership changes are decided operations; stopping
  one's own work locally stays a local act.

## Open points

1. Kvasir's proposal for mergeable tables (above).
2. The hosts' second check (rounds three to five; the coordinating session's file,
   "Rounds three to five checks"), not yet put to the maintainer: whether the even-list
   rule applies inside a replica set and by whose order, shown beside Lir's 2026-11-20
   "no special node" premise and Manannan's key-holder rule; "a seen delete wins" must
   not beat a later write the cluster never saw, expiry is not a write, a restored
   backup needs a new writer id; the wording "never refused for want of other nodes" in
   place of "always succeeds", and whether a conditional write is decided; Kvasir's
   third kind (accepted locally, decided later, rolled back whole); Mimir's point that
   a key's kind by level meets Redis use, and that a waiting Mimir node has no cluster
   users (security); hosts with nothing to serve while waiting; a missing state,
   "founded on empty stores"; more live data (Ilmarinen's cluster, Manannan copies state
   directories, the mail cluster crosses a one-way custody step, Lugh 0.8.1 on public
   apt); the merge hold will hold nearly every merge, so automatic merges will be rare;
   atomic changes over names with different replica sets (Epona).
3. What "a host holds a merge" is in the contract, and what counts as decided data there.
4. Dagda finishes the design by which a delete the cluster saw always wins.
5. Louhi's first write to a space waits for every member; the sixth rule forbids it.
   Louhi's to change.
6. What Dagda counts on Macha's live nodes while versions are mixed during the move.
   To be asked of the Macha and Dagda sessions.
7. How a lost store under a kept id is detected (a marker tied to the incarnation).
8. The boundary (above), after the table.
9. What of Dagda 0.9.0 lands without its membership-bound work.

## What breaks the rules today (found in the review)

- Mimir commits every write by agreement: a plain SET pays a round trip and is refused
  in a minority.
- Louhi refuses a space's first write until every member has answered.
- Dagda's merged register spaces have a founding of their own; its leases rest on data
  that merges; its majorities count from a local list.
- Dannan's `retire()` and `stand_down()` act on a minority side because they are local.
- A register on an unfounded node always answers unavailable.

## The hosts' checks (2026-12-25, thirteen of fourteen; Macha owed)

Collected by the coordinating session. What bears on the model:

- A fault in Dannan itself (Kvasir found it; confirmed by reading): a guarded, stamped
  or prefix-guarded change needs every replica of the set to publish an advert
  (`agreement.cpp` `all_publish`), and adverts are read from the nodes heard now
  (`node.cpp`, `adverts_of`). One silent replica refuses every such change: the sixth
  rule broken, and reachability deciding safety. Kvasir also reports that multi-table
  transactions then commit without the floor, a wrong answer; traced, not tested.
- The automatic merge by key: Lugh (constant admin ids, so each side's admins
  administer both; POSIX numbers collide), Ilmarinen (admins and tokens cross over),
  Epona (a cluster is a public identity), Kvasir (three empty nodes could absorb the one
  holding the databases), Ath (each founder holds prefix 1; its merge refuses). Several
  ask that a host may hold or refuse a merge.
- Live data that cannot be rebuilt: Mimir (memory only; its old and new versions cannot
  talk; the 2026-12-13 ruling of stop, export, found once, restore, compare), Manannan's
  production cluster (versions cannot talk), Anghammarad's live mail cluster. Lir asks
  whether its standing cluster is rebuilt.
- A return after the tombstone horizon brings back removed credentials, memberships,
  keys and documents (Ilmarinen, Lugh, Fintan, Mimir, Ath, Epona). Dagda's sketch: each
  head records what each writer's commits were seen up to; until then a returning
  node's old registers must not merge blind.
- Dagda's own waits on every member: tombstone drops, founding a keep-both space, a read
  with no head here, the joiner's survey, the operator's retire on every node, and claim
  debts cleared only when every member has them.
- Earlier rulings that meet the six rules: Ath's wait then EIO; Lir's refusal of
  SUBSCRIBE (2026-12-11); Mimir's agreed value wins at heal; Dagda's "no write stands on
  a read cut short" (2026-12-13).
- Asked of Dannan: an incarnation event from the member list; the agreed field of which
  members run which system; a call to a down node fails promptly; a force retire that a
  host can run without its own sign-in; the force act says what the yielding side loses
  and keeps that data for the host.
- Each host has its own questions of the form "does this call for a majority"; they do
  not change the model and go to the maintainer from each host.
- Macha's move (Dagda): the mixed stage is a deliberate split and migrated nodes are not
  pristine joiners; keep collection off until the last node has joined, or run a
  collector pass at each stage.

## What happens next (the maintainer, 2026-12-25)

- Dagda's session and this one write the state table below, documents only, in this
  file. Each host checks its own cells through the coordinating session; clashes go back
  to the maintainer in rounds; he reviews the table before any code on membership,
  founding, the roster, placement or leases is allowed. The boundary is put to him with
  the table.
- The stop is lifted for three things only: the session test race fix, the test-harness
  lifetime fix and the conditional forget finish their gates and land.

## The state table (draft 1 of Dannan's half, 2026-12-25)

One table across both repositories, in two halves. Rows are the states of a node;
columns are every acting part and each kind of operation. A cell says `may`,
`may, reports` (carried out; the answer says what it reached, and falling short is not a
failure), or `no: <reason>` (refused at once with that named reason, never a wait).
Tests are drawn from it, one case a cell. Nothing here is built; cells state the model
as ruled to round eight, and a cell that rests on a proposal carries a Q-note.

Dagda's half (merged operations, decided operations carried through Dagda, background
work and roles; its T-notes and Q-notes) follows Dannan's, placed from its draft 2. The
two sessions agreed the words below on 2026-12-25.

### Words

- `caught_up` is about data: since it last joined, restarted from a copy or lost a
  store, the node has merged from more than half of the set that is counted, by real
  count, with no tie-break. It never means "heard every member". (Proposed, Q1.)
- `may_decide` is about a vote: the node is in touch with a deciding half of the set
  that is counted (more than half, or in an even set the half holding its first member)
  and is caught up on what that set has decided. The two are separate states: the
  first member of a pair may decide alone and still not be caught up.
- The set that is counted: the agreed list for a cluster-wide decision; for a decision
  on a host's data, that item's ordered replica set, which is the placement function of
  (the agreed list at a version, the item's key). A decision names the list version it
  counted from. Until the boundary is ruled, anything decided through Dagda counts "the
  members that run Dagda", in the agreed list's order. For the function to be pure,
  everything the ranking reads must be in the agreed list: today Dagda ranks by what
  each node gossips of itself (whether it hosts extents, and its capacity, through
  `placement::by_capacity`), so both become fields of the list, and a disk added is a
  decided change that moves sets at that version, not when the gossip arrives.
- A condition needs a decided space: one whose head moves only by agreement, each
  commit one agreed step from the one before. A merged space refuses a condition by
  name (Dagda's note B1). A key is of one kind by its space. This is hosts' decided data
  through Dagda standing on Dannan's engine, so it lands on the boundary question.
- Reasons, one set for both halves: `waiting_for_peers`, `not_founded`, `no_majority`,
  `joining`, `not_caught_up`, `stood_down`, `retired`, `copies_unreachable`,
  `no_merge_given`, `format_not_read`, `not_a_member`, `capability_missing`,
  `version_refused`.

### Rows

Dagda's numbering, kept: S1 fresh (no cells: at first start it is S2 or S3); S2 waiting
for configured peers; S3 founded alone; S4 one of two; S5 member in touch with a
deciding half; S6 joining; S7 restarted with state; S8 holding data from before with no
founded record; S9 wiped (is S1: a stranger); S10 restored from an older copy; S11 kept
id, lost a host's stores; S12 cut off in a minority; S13 on a forced side; S14 stood
down (yielding, before it rejoins); S15 silent past `dead_after` (as the members see
it; the node itself is in S12); S16 retired; S17 returning (as S6, with its old id);
S18 mixed versions. Added: S19, a stranger with leftovers (a wiped or newly founded
node on a machine that still holds a host's local state from an earlier life: running
containers, mounted volumes, caches).

### Table D: Dannan

Columns:

- F: founds a cluster.
- L: proposes or votes on a change to the agreed list (a join, a retire, a capability,
  the which-runs-what field). One change at a time.
- D: a decided operation asked on this node (any kind; counted from its own set). Every
  write that carries a condition is here (round eight).
- R: takes part in retiring a silent member.
- X: an operator's force retire is accepted here.
- M: meets another cluster with the same key.
- Q: `members()` and placement answered here. Always local and at once: the agreed list
  at the version this node holds, with reachability beside it as advice.
- E: what the hosted systems on this node are told.

| Row | F | L | D | R | X | M | Q | E |
|---|---|---|---|---|---|---|---|---|
| S2 | only if may-found is yes and no peer was reached at start (then S3) | `no: waiting_for_peers` | `no: waiting_for_peers` | no | `no: not_a_member` | joins the first cluster it reaches, as S6; its merged data merges (D4) | may: itself alone, marked waiting | `waiting` |
| S3 | has founded: one record, with the line's own random id (D1) | may (one of one) | may (one of one) | nothing to retire | nothing to retire | may: the smaller yields (D5) | may | `member` |
| S4 | no | both up: may. Second away: may on the first. First away: `no: no_majority` | as L; the answer carries the real holder count (D2) | the first may retire a silent second; the second may not retire the first | may; marks a fork | may, when both are up or on the first | may | `member`; `cut_off` on the second when alone |
| S5 | no | may | may, reports the real holder count | may; one member at a time | may; marks a fork | may (D5) | may | `member` |
| S6 | no | is the subject; no vote | `no: joining` | no | `no: not_a_member` | no | may: the list it was given, marked joining | `joining`, then `member` |
| S7 | no: it holds a founded record | as S3, S4, S5 or S12 by whom it reaches; never waits for peers to serve merged data | the same | the same | the same | the same | may, at once | the state it resumes |
| S8 | may, by the operator's word for that start, keeping its id and data; never wiped (D6) | `no: not_founded` | `no: not_founded` | no | `no: not_founded` | joins keeping its id and data, or founds | may: itself, marked unfounded | `unfounded` |
| S10 | no | `no: not_caught_up`, as a new incarnation (D7) | `no: not_caught_up` | no | no | no | may, marked behind | `restored`, then `member` |
| S11 | no | may (Dannan's own state is whole) | cluster-wide: may. Counted from a set of the system that lost its store: `no: not_caught_up` (D8) | may | may | may | may | `incarnation` to that system, on every member |
| S12 | no | `no: no_majority` | `no: no_majority`, at once | no | may, by the operator; then S13 | held: a yield is a decided act (D5) | may: the list it holds, marked cut off; placement still from the list, skipping and owing | `cut_off`, then `member` |
| S13 | no | may, within its side; the list carries the fork | may; every answer carries the fork (D9) | may | may | on meeting the other side: a side that never forced wins; the loser yields itself, as S14 | may, marked forked | `forked` |
| S14 | no | `no: stood_down` | `no: stood_down` | no | no | in hand: the hosts are told which side stays, then given their decided data, then the node joins as S6 with its id (D10) | may: its old list, marked stood down | `yielding`, then `joining` |
| S15 | - | still counted in the list until retired, as absent | counted as absent | is the subject: proposed by any member that may decide, on by default (D11) | - | - | listed, marked silent; placement skips it and owes | `member_silent`, then `member_retired`, on the others |
| S16 | no | `no: retired` | `no: retired` | no | no | no | may: marked retired | `retired`; it rejoins as S17, keeping its id while it keeps its state directory |
| S17 | as S6 | | | | | | | |
| S18 | no | may; a member whose contract or wire version cannot be served: `no: version_refused` at the join | may; a change needing a capability the agreed list records a counted member as lacking: `no: capability_missing` (D3) | may | may | may, between versions that can talk | may | `member` |
| S19 | as S2 or S3 | as S2 or S3 | as S2 or S3 | | | | may | `stranger`: nothing this machine holds from before is the cluster's, and a host must not read its records as whole (D12) |

Notes to Table D:

- D1. One founding record a line, made once, by the node that founds. Its id is the
  line id that hosts ask for: anything a host numbers by agreement carries it, so that
  two lines' numbers never meet as the same number at a merge (asked by three hosts
  that found the hazard separately; proposed as a model rule, Q7).
- D2. Deciding and spread are separate numbers in every decided answer: who voted, and
  how many nodes hold the result. With the tie-break a set of two can decide on one
  disk, and the caller must be able to tell (Q8). Deciding is not signing: a host whose
  threshold shares need more than half keeps that limit; the tie-break does not lower it.
- D3. Capabilities (guards, the stamp floor, formats) are recorded in the agreed list and
  read from it. Nothing waits for a member's advert.
- D4. A waiting node's merged writes merge when it joins, except writes to credentials
  and access settings, which must not replace the cluster's as "the later write"
  (proposed, Q3). The waiting state lasts until the node has once joined (proposed, Q2).
- D5. A merge is automatic and usual (round seven). Before any data moves Dannan gives
  each host: both line ids, which side stays, and the other side's short summary to
  compare; a host that must object does so then, and that is the only hold. Ties in
  size: the earlier founding record (proposed). A cluster cut off in a minority cannot
  yield, because yielding is decided.
- D6. Live data with no founded record is never wiped and never founds by itself.
- D7. A restore announced by the operator starts a new incarnation. One that is not
  announced is found by its peers: each member keeps how far it has seen every other
  member's votes and changes, and a member that returns behind its own record is told,
  and stands as restored from then (Q9). A voter that has forgotten its own promises is
  the fault this guards against.
- D8. Incarnations are kept per member and per hosted system in the agreed list. Dannan
  raises a member's when its state directory is new; a hosted system raises its own by
  one decided change, and until that is agreed the node holds itself not caught up.
- D9. A promise made on one side of a fork (a run-once fence, a lease, a sale) holds for
  that line only, and its answer says which.
- D10. Yielding keeps the node's data usable: merged data merges, decided data is handed
  to its host at a stated moment, and nothing is dropped without being named.
- D11. A host may need its say before a member is retired automatically (a key holder):
  asked, not ruled (Q4).
- D12. What a stranger does with a host's leftover local state is the host's, but the
  model rule proposed is: leave it running and tell the operator (Q6).

### Where today's Dannan differs

- T-D1. A guarded, stamped or prefix-guarded change needs every replica of its set to
  publish an advert, and adverts are read from the nodes this node hears
  (`agree/agreement.cpp` 1576-1582, 2107-2128; `node.cpp` 842-846). One silent replica
  refuses every such change. The table: D3.
- T-D2. Founding is a configured set and an act on every node. The table: column F.
- T-D3. No agreed list is counted from: majorities, placement and `members()` follow each
  node's own hearing. The table: "the set that is counted", column Q.
- T-D4. Nothing raises an incarnation, and nothing finds a restore.
- T-D5. There is no waiting, unfounded, stood-down or stranger state told to a host.

(Lines for T-D2 to T-D5 are owed from the review notes before the table is final.)

### For the maintainer, from this half

- Q1. `caught_up` by real count and `may_decide` by the tie-break, as two states. It
  means the first member of a pair that lost its stores, with the second gone for good,
  cannot vote until a force retire.
- Q2. The waiting state lasts until the node has once joined, not only its first start
  (a node that stopped before it ever joined is still waiting).
- Q3. A waiting node's writes to credentials and access settings stay local or are
  refused; they never replace the cluster's at the join.
- Q4. A host's say before an automatic retire, or a member named as never retired
  automatically.
- Q5. One rule for after a merge: who administers the whole (three hosts gave three
  answers), and who keeps a name held on both sides.
- Q6. A stranger's leftovers: left running, operator told.
- Q7. Anything numbered by agreement carries its line's founding id.
- Q8. Is a decision held on one disk final, or agreed and not yet safe?
- Q9. Finding a restore that nobody announced, as D7 has it.
- Q10. A change over several names with different replica sets: a majority of each set,
  refused whole if any set lacks one.
- With Dagda's half: its Q1 to Q5, its three points on the delete design, and what
  "strict" means for a read.
- Still owed by others: Macha's check, and whether old and new Macha nodes can talk.

### Dannan's half, draft 2 (2026-12-26): as ruled to round eighteen

Draft 1 above stands where this says nothing. Nothing here is built. Q1 to Q10 of draft
1 are answered: Q4 by round fourteen, Q5 by rounds nine, ten and twelve, Q7 by rounds
twelve and fourteen, Q8 by round nine, Q10 by round fifteen; Q1, Q2, Q3, Q6 and Q9
follow from the rulings as written below (Q3 from round thirteen, Q9 from "a restored
copy is a new incarnation") and stay proposals the maintainer has not been asked.

#### The agreed list (what it carries)

One list, versioned, changed one decided step at a time over the whole list.

- The line: its founding id (the cluster's identity, made when one node founds; a forced
  side takes its own at the force and the list carries the fork).
- Each member: id, incarnation, and for each hosted system it runs: that system's
  incarnation, stored-format version, whether it stores and its capacity, capabilities.
  Placement and capability checks read only these, never a node's gossip.
- Each set: its formation count, raised whenever the set is re-formed or moved.
- Merge facts: "line Y joined line S at version v", kept for good, so the yielder's
  identity stays addressable and a node returning months later can place what it holds.
- Held retires: the member, the host that holds, its named reason.
- Ended names: each ended space's name and count (round eighteen).
- Administrators and the sign-in method (round thirteen), seeded once at founding.

#### Words, revised

- `arrived` (latched): since it last joined, restarted from a copy or lost a store, the
  node has merged from more than half of the set that is counted, by real count.
  `caught_up` (fresh): behind no holder now, more than half heard. Both are per set or
  space, told to hosts when gained and when lost, and carried on read answers.
- `may_decide`, per set: in touch with a deciding half of that set (more than half, or
  in an even set the half holding its first member), arrived for it, and inside the
  fence. For the list: in touch with a deciding half of the list.
- The fence (round fifteen): a member that has not heard a deciding half of the agreed
  list for a stated time, shorter than `dead_after` and measured by elapsed time from
  before it last asked, stops voting in every set. So a member can never vote after the
  list's majority may have retired it. A held retire keeps the member in its sets.
- The set that is counted (round fifteen): the whole list for a change to the list; for
  data, placement(the list at a version, the space's identity and key, the space's
  replica count and spread), over members recorded as running and storing that system
  and holding the capabilities it needs. A decision names the list version and the
  formation it counted from. A change over several sets needs a deciding half of each
  and is refused whole, naming the set that lacked one.
- A set re-formed: when more than half of a set is retired, the list's next version
  gives a new set with a raised formation; the survivors' data stands and the event
  says decisions only the lost held may be gone. A set moved (a member added, a
  capacity changed): the old formation decides until the new set has arrived from a
  deciding half of the old; hosts see `set_moving`.
- An identity: the line's founding id, a domain, a name and the name's ended count.
  Never made at a first write. A host adds its own per-thing identity only where its
  create is decided or its name is confirmed (round sixteen).
- The held mark: Dannan's own state records each store directory and each space
  identity a hosted system on this node has come to hold, as the system tells it. At
  start, a recorded one that is missing is `stores_lost` for exactly that directory or
  space; the rest serve. An empty directory never recorded is "founded with nothing yet".
- Reasons, one set for both halves: the thirteen of draft 1, and `named_and_gone`,
  `stores_lost`, `options_differ`. `no_majority` names the set; when the fence is the
  cause it names the list. Not refusals but marks on an answer: `late`,
  `clock_out_of_bounds`, `name_unconfirmed`, `number_pending`, `retire_held`, `forked`.

#### Columns, revised

D splits (Kvasir): Da, a decided operation asked here (passed to a member that may
decide when this one may not vote; refused only when none is in reach); Dv, this node
votes in a set. R gains the host's hold. New: T, the clock; U, founding over existing
stores. A local read of decided data, possibly behind and marked, is Dagda's column now
that decided spaces are Dagda's (round sixteen).

| Row | Da | Dv | R | T | changed cells |
|---|---|---|---|---|---|
| S2 waiting | `no: waiting_for_peers` | no | no | stamps from its own clock; corrected at the join | writes to administrators and sign-in stay local and never cross the join (round thirteen) |
| S3 alone | may | may (one of one) | - | may | U: this is the state after founding over existing stores on one node |
| S4, S5 | may | may, reports holders | hosts asked first; a hold is reported and ended by the host or an operator | may; hands hosts the corrected time and its bound | E: `set_moving`, `set_reformed`, `retire_held`, merge begun and ended with one id |
| S6 joining | passed on | no, until arrived for that set | no | corrected before its first stamp | |
| S10 restored | passed on | no until arrived, as a new incarnation with new writer ids | no | may | found by its peers when not announced (D7) |
| S11 stores lost, peers in reach | passed on | no for the lost directory's sets until arrived; other sets may | may | may | E: `stores_lost` naming the directory and spaces |
| S11b stores lost, alone | `no: stores_lost` for the lost spaces; other spaces may | as Da | - | may | reads and writes of the lost spaces `no: stores_lost` until it meets a holder or the operator says start again without them (round fourteen) |
| S12 cut off | passed on if a decider is in reach, else `no: no_majority` naming the set | may for a set whose deciding half it reaches, until the fence; then `no: no_majority` naming the list | no | may: never refuses for want of peers (round eleven) | ending a space `no: no_majority`; cleanup removes nothing; a read with no copy in reach `copies_unreachable` |
| S13 forced | may | may within its side under its own line id | may | may | later creations carry the forced side's id |
| S14 yielding | `no: stood_down` | the old line still decides what has not moved (`merging`), then no | no | takes the staying side's time | things founded apart keep the yielder's identity under a marked name; identities usable without a credential do not cross |
| S15 silent | - | counted absent; kept in its sets while a retire is held | subject; hosts asked first | - | "gone for good" and cleanup wait for its return or retire |
| S16 retired | `no: retired` | no | - | - | what it brings back is late data for the host, never merged blind |
| S18 mixed | may | a member lacking a capability is kept out of sets that need it; it never stops them | may | may | |

#### Notes, new

- D13. The clock. `now()` never fails for want of peers. A lone node restarted behind
  its durable ceiling stamps just past the ceiling and tells the operator. A node that
  ran ahead takes a new incarnation at the cluster's time, and its old stamps are held
  as out of bounds. The bound at a merge is judged per register from the two heads and
  the agreed list (the cluster's time at each member's last merge), never from the
  merging node's clock or arrival time. Hosts are handed the corrected cluster time and
  its bound as a clock port, and both marks reach them on each version of a keep-both
  key at a read. (Round eleven; Mimir's two points.)
- D14. Placement is a pure function of the list at a version. Who is active is advice
  on whom to ask first, never who holds a copy (closes the false "not found", T17).
- D15. Numbers and unique names (rounds fourteen and sixteen): created at once, the
  number or the name given by a decided step when a deciding half is in reach, first
  decided first. A number an outside protocol needs in the reply comes from a block
  recorded for one node or line; where the format is fixed (a 32-bit serial), the next
  value is above both sides'.
- D16. Founding over existing stores (round fourteen): every node stopped; one operator
  act on the new version founds with the old members as the first list, recording each
  member's storing and capacity as they were so no set moves; spaces take the founding
  identity without a rewrite of twice the storage; released registers are not stamped
  again; leases lapse; a space with no merge rule becomes decided. Proved on a copy by
  counting what repair wants to move afterwards (nothing).
- D17. An outside-fixed name (round thirteen): the host asks that identity X be joined
  into Y; the join is recorded in Y's head so every node meeting X later does the same.
- D18. A retire held by a host is in the list and reported cluster-wide; it ends at the
  host's answer or an operator's act. The tie-break never touches a host's own
  thresholds.

#### Where today's Dannan differs, added

- T-D6. The clock refuses: a lone node behind its ceiling issues no stamp, and a node
  that ran ahead cannot stamp below what it issued (`contract/hlc.cpp`). The table: D13.
- T-D7. Placement and object reads follow `active()` (`node.cpp` 207-213). The table: D14.
- T-D8. No fence, no formation count, no held mark, no merge fact, no line id.

#### Draft 2, amended after Dagda's check and the hosts' answers (2026-12-26)

Dagda: "the joins hold", with these points, all taken.

- An identity (replaces the bullet above): for a space, the line's founding id, a
  domain, a name and the name's ended count, never made at a first write. For a thing a
  host makes by an explicit act, a random identity made at creation with the name as an
  attribute (round twenty).
- Ending a space is one decided change over two sets, a deciding half of each: the
  space's own set and the list, since the count lives in the list (so it never goes back
  when the space's set is re-formed). A space with no placement is counted over the
  members recorded as running and storing that system for that domain.
- The unit counted for Dagda's spaces is the space, held whole by each holder; the key
  matters only to a host using the engine directly. A space held everywhere has the
  replica count "all who store".
- Objects. The list carries a placement version: the last version that changed anything
  placement reads, so a held retire or an ended name does not restart repair. Dagda
  keeps, in a space of its own held by all who store, the placement version each storing
  member's repair is complete for (Dannan stores nothing of a host's). Until every
  storing member is complete for the current placement version, a final "none" for an
  object needs every storing member's answer or its retire; after that the object's set
  is enough. For objects, `set_moving` is "the current placement is not yet repaired by
  all".
- The fence's time is a figure in the agreed list that hosts can read. The fence's time
  plus the longest lease term a space allows is shorter than `dead_after`, so no lease
  outlives the point at which its set may be re-formed.
- An ended space's identity leaves the held mark at the end. `options_differ` is both a
  reason (the open with the losing options is refused) and a mark (on the writes handed
  to the host). `no_merge_given` means "no kind given".
- D16, exactly, from Dagda's read of its released layout: taking the founding identity
  is a rename of each space's directory and a move of each sealed head file's tag in
  place, a file at a time; objects are not touched. A host's own stored history that is
  not a Dagda space (Macha's merged namespace and catalogue history) stays merged and is
  in the proof on a copy.
- S14a `merging`, a row of its own before S14: the old line still decides each set or
  shard not yet moved, and its nodes may call the staying side. A host may answer
  "hold" at the start from the summary, or after comparing keys with the other side,
  up to the point its first set changes over (Mimir; round twenty's holds need this).
- S13 forced: after a forced split a host is handed each agreed value as it stood at
  the fork and both sides' values now (Epona). A host may add its own line to the force
  retire's warning (Louhi: run-once holds within one line).

### Dagda's half (its draft 5 with later sections to round twenty-seven's addendum, placed again 2026-12-26 from Dagda's master)

A scratch draft for Dannan's design file (`TODO/2026-12-25-cluster-model.md`, "The state
table"). Dagda does not edit Dannan's tree: Dannan places these rows. Documents only;
nothing here is built or decided. Cells state the model as ruled so far (not final). Where
today's code differs the cell carries a T-note, and where the maintainer must rule, a
Q-note. Code lines are in Dagda's 0.9.0 stack (feature/stack-090, 032d4e6ac).

#### Reading the cells

- `may`: the operation is carried out on this node and answered.
- `may, reports`: carried out; the answer says what it reached or whom it heard, and
  falling short is not a failure.
- `no: <reason>`: refused at once with that named reason. Never a wait.
- `as Sn`: the same cells as row Sn.

Reasons, one set for both halves (agreed with Dannan): `waiting_for_peers`, `not_founded`,
`no_majority`, `joining`, `not_caught_up`, `stood_down`, `retired`, `copies_unreachable`,
`no_merge_given`, `format_not_read`, `not_a_member`, and Dannan's `capability_missing` and
`version_refused`.

Two names, never one (agreed with Dannan):

- `caught_up` is about data. Since it last joined, restarted from a copy or lost a store,
  the node has merged the heads and claims of more than half of the set that is counted, by
  real count, with no tie-break. Never "heard every member". A cluster of one is caught up.
- `may_decide` is about a vote: in touch with a deciding half (tie-break allowed) and caught
  up on the decided register. Dannan's column.

The set that is counted for anything decided through Dagda, until the boundary is ruled:
the members the agreed list records as running Dagda, in the list's order.

#### Rows

| Id | State of the node |
|---|---|
| S1 | fresh: no state at all |
| S2 | waiting for configured peers (first start only) |
| S3 | founded alone |
| S4 | one of two |
| S5 | member, in touch with a majority |
| S6 | joining |
| S7 | restarted with state |
| S8 | holding data from before, with no founded record |
| S9 | wiped |
| S10 | restored from an older copy |
| S11 | kept id, lost stores |
| S12 | cut off in a minority |
| S13 | on a forced side |
| S14 | stood down (yielding, before it rejoins) |
| S15 | silent past `dead_after` (as the members see it) |
| S16 | retired |
| S17 | returning |
| S18 | mixed versions |

S1 has no cells: at its first start it is S3 (no peers configured, or the may-found flag
set and no peer reached) or S2. S9 is S1: a stranger. S15 describes how the members treat
a node; the node itself is in S12.

#### Table A: merged operations

Columns:

- W1: an object write at the one-node level.
- W2: an object write that asks for a spread (`replicated`, `durable`).
- R1: an object read.
- C1: a commit to a register space this node holds a head of.
- C2: the first write to a space this node holds no head of.
- R2: a register read, local.
- R3: a register read that asks for a spread.
- X1: an object delete.

| Row | W1 | W2 | R1 | C1 | C2 | R2 | R3 | X1 |
|---|---|---|---|---|---|---|---|---|
| S2 | may | may, reports one copy | may; an object not here: empty, says no peer was heard | may | may, marked (A3) | may, says it may be behind | may, reports none heard | may |
| S3 | may | may, complete at one copy | may | may | may | may | may | may |
| S4 | may | may, reports (A1) | may; other away and no copy here: `no: copies_unreachable` | may (A2) | may, marked when the other is away | may | may, reports | may, reports |
| S5 | may | may, reports | may | may (A2) | may (A3) | may | may, reports | may, reports |
| S6 | may | may, reports | may, from any holder it reaches | may | may, marked | may, says it may be behind | may, reports | may, reports |
| S7 | may, at once | may, reports | may | may, at once | may, marked if no peer is heard yet | may | may, reports | may, reports |
| S8 | may | may, reports one copy | may, local | may | may, marked | may | may, reports none heard | may |
| S10 | may | may, reports | may | may (A4) | may, marked | may, says it may be behind | may, reports | may, reports |
| S11 | may | may, reports | may, from holders; its own copies are gone | may, as a new writer (A5) | may, marked | may, says it may be behind | may, reports | may, reports |
| S12 | may | may, reports short | here: may; elsewhere and unreached: `no: copies_unreachable` | may (A2) | may, marked | may, says it may be behind | may, reports who was not heard | may; owed to the unreached |
| S13 | as S5, within its side | | | | | | | |
| S14 | may | may, reports one copy | as S12 | may | may, marked | may, says it may be behind | may, reports | may; owed |
| S16 | may; nothing spreads until it rejoins | may, reports one copy | as S12 | may | may, marked | may, says it may be behind | may, reports none heard | may; owed |
| S17 | as S6 | | | | | | | |
| S18 | may | may, counts copies only on members that read the format | may | may | may, marked (A6) | may | may, reports | may, reports |

Notes to Table A:

- A1. A spread is the real number of nodes holding the write, never a vote. The even-list
  rule (the half holding the first member decides) is for deciding only (round seven):
  `replicated` in a set of two still means two disks.
- A0. S2, every column: Dagda may, and has no access checks of its own. The host above it
  accepts a write on a waiting node only where it can apply its own checks with what the
  node holds; otherwise the host answers "waiting for the cluster" (round seven).
- A2. One refusal stands in C1: a commit that names an object of which no copy can be
  reached, `no: copies_unreachable`. It is the "unreachable copies give an ordinary,
  expected error at once" ruling, not a majority. See Q1.
- A3. Two kinds of space cannot take C2 as ruled. A space whose owner gave no merge:
  `no: no_merge_given` unless the peers' heads were read (or the space moves to the decided
  kind). A space opened with options other than those it was founded with elsewhere: the
  write is taken, and at the heal the odd head is kept aside, reported and handed to the
  host; nothing is dropped silently. See Q4.
- A4. Round seven: a restored backup takes a new writer id. A restore carried out as an
  operator act marks the store, and the node starts under a new writer (the marker exists:
  replica.cpp:504-506). A disk image put back with no act cannot know itself: it writes on
  under its old writer id until it meets a peer, so it reissues write numbers. That is a
  fork of one writer's chain, and the fallback. Proposal: at a fork the forked
  writer's registers are kept from both sides, and every other writer is judged by the clock
  as usual, so a delete the cluster saw still wins for everything the restored node did not
  itself write. T7.
- A5. A node with no record of what it wrote always takes a new random writer id, so no
  write number is issued twice (replica.cpp:467-474).
- A6. Founding a keep-both space no longer waits for every member to say it reads the form.
  A member on an older build refuses the heads it cannot read (`format_not_read`), and they
  stay with their sender. T2.

#### Table B: decided operations asked on this node

D1 is a lease taken or renewed, a write that carries a condition (round eight: every
condition is decided; `RegisterExpect::at` and `absent`), or any other decided operation
carried through Dagda. Who is counted in the vote is Dannan's column. Every decided answer
carries the real number of holders beside "majority", since with the tie-break a set of two
decides on one disk.

| Row | D1 |
|---|---|
| S2 | `no: waiting_for_peers` |
| S3 | may (one of one) |
| S4 | both up: may. Second away: may on the first. First away: `no: no_majority` until a force retire |
| S5 | may |
| S6 | `no: joining` |
| S7 | may once a majority answers; a lease held before the restart is read again before it is acted on |
| S8 | `no: not_founded`, until it founds (upgrade order) or joins |
| S10 | `no: not_caught_up`; a lease remembered from the copy is never acted on |
| S11 | `no: not_caught_up` |
| S12 | `no: no_majority` |
| S13 | may, on the forced side |
| S14 | `no: stood_down` |
| S16 | `no: retired` |
| S17 | as S6 |
| S18 | may, if a majority of the set that is counted can carry the operation (Q3) |

Notes to Table B:

- B1. Round nine: "every condition is decided" covers the conditions a caller asks for:
  `RegisterExpect::at` and `absent`. Such a condition cannot be decided inside a merged
  space: two nodes can each pass it and each reach a majority, and the merge then keeps
  one. It needs a space whose head moves only by agreement, each commit one agreed step
  from the head before it. Proposal: that is the decided kind of space, and it is also
  what a space with no merge given is (A3). A key is of one kind by its space; a merged
  space refuses a caller's condition with a named reason. T11, Q4.
- B2. A node's own guard is part of a merged write (round nine): it is judged on what this
  node holds, read from nobody else, and never refuses for want of other nodes. Dagda has
  three, all as built (register_map.cpp:1225-1247):
  - settling (`RegisterExpect::settling`): "this write replaces exactly these registers,
    which this node showed me". A merged space can always be settled, on any node, alone.
    The merge keeps beside the result any register the settler never saw (959-980), and
    two settles that never saw each other are two writes: the key is unsettled again,
    holding the two results and nothing they replaced.
  - unsettled: a key holding more than one register refuses any write but a settle, and
    shows what it holds.
  - tombstoned: a space where tombstones win refuses a put onto a tombstone.
  In a keep-both space a settle naming one register is the safe form of "if it still holds
  what I read": a lost race shows as an unsettled key, never as a silent overwrite.

#### Table C: background work and roles

Columns:

- B1: repair and owed copies.
- B2: collection, the destructive passes (data a space has released, and orphans).
- B3: dropping a tombstone past its window.
- P1: members choose this node to hold new copies.
- H1: heads are exchanged with this node.
- V1: a copy on this node counts toward a spread someone asked for.

| Row | B1 | B2 | B3 | P1 | H1 | V1 |
|---|---|---|---|---|---|---|
| S2 | nothing to do | may (C1) | may | no | none until a peer is reached | its own writes only |
| S3 | nothing to do | may | may | itself | none | yes |
| S4 | may | may | may | yes | yes | yes |
| S5 | may | may | may | yes | yes | yes |
| S6 | receives and sends | `no: not_caught_up` | may | not until joined | yes, both ways, merged by the clock | not until joined |
| S7 | may, at once | may | may | yes | yes | yes |
| S8 | `no: not_founded` | held by the host until it lifts the hold (C3) | may | no | none | its own writes only |
| S10 | receives and sends | `no: not_caught_up` (C2) | may | yes | yes; the fork rule for its writer (A4) | yes |
| S11 | receives | `no: not_caught_up` (C2) | may | yes, once its new incarnation is announced | yes | yes, from then |
| S12 | may, among those it reaches; the rest is owed | may, on its own ledger and the answers of those it reaches (Q2) | may | each side chooses among those it reaches; the rest is owed | within its side | within its side |
| S13 | as S12 | may | may | within its side | within its side | within its side |
| S14 | no | `no: stood_down` | may | no | toward the side it yields to, as a joiner | no |
| S15 | members keep what they owe it until it is retired (C4) | n/a | n/a | skipped; owed | n/a | no |
| S16 | none; what it was owed is dropped (C4) | `no: retired` | may | no | `no: not_a_member` until it rejoins | no |
| S17 | as S6 | | | | | |
| S18 | may, between nodes that read each other's format | may | may | only for formats it reads | per head; `format_not_read` | only for formats it reads |

Notes to Table C:

- C1. A waiting node is a cluster of one for merged data: everything it holds is its own.
- C2. The nodes that must not collect are the ones whose own ledger may be older than what
  they themselves told others: a restored copy, and a node that lost a store but kept other
  disks. A restored node that meets no peer cannot know it was restored; what it can lose
  is what a restore loses anyway, the one-node writes since the copy was taken.
- C3. For Macha's move: collection on a node that has founded or joined while old nodes
  still run the old store stays held until the last node has moved, unless the proof on a
  copy shows a pass at every mixed stage deletes nothing the old side names.
- C4. Automatic retirement is the removal that bounds what is owed to a silent member. A
  returning node catches up by merging, as any joiner, not from debts. Where the bound on
  debts is reached sooner, a member's debts fold into one mark, "compare everything with
  this member", and no commit is refused. T4.

#### Cells where today's code differs

- T1. Tombstones in a keep-both space are dropped only when every member has them
  (dagda/heads/register_map.cpp:1581). The table: B3 by age, on each node.
- T2. Founding a keep-both space waits for every member to read the form
  (register_map.cpp:1586-1589; dagda/context.cpp:835-839).
- T3. C2 is refused when the read of the peers was cut short (dagda/heads/space.cpp:535-538),
  and a joiner uses no space until every active peer has answered
  (dagda/heads/exchange.cpp:1466, 1496-1499). A read of a space with no head here finishes
  "nothing" only over every member (exchange.cpp:1514-1520).
- T4. Commits are refused when owed claims reach 262,144 (dagda/heads/spaces.cpp:57-62).
- T5. A later-write-wins space brings back a removed key once its tombstone has gone
  (register_map.cpp:882-886). The table assumes every register carries its writer and
  number, in every form.
- T6. D1: leases stand on heads and on each node's own count of members
  (exchange.cpp:944). The table assumes an agreed register.
- T7. At a fork every register of both heads is kept (register_map.cpp:969), so a restored
  copy brings back everything removed since it was taken.
- T8. Calls to a member that is down and not yet marked away wait 2.5 s to 5 min
  (dagda/heads/exchange.h:59-81). The table says at once.
- T9. An object's holders are worked out on each node from its own view
  (dagda/store/distributed_store.cpp:885-916). P1 and V1 assume the agreed list at a
  version, with the live view used only to skip and owe. Round seven lets the first member
  of a replica set decide "by that set's own recorded order": Dagda records no order for a
  set today. The ranking also reads what each node gossips about itself: whether it hosts
  extents and its capacity (distributed_store.cpp:904, 912-916, `by_capacity`). For
  placement to be a pure function of the agreed list at a version, both must be recorded in
  the list, as capabilities are.
- T10. Nothing tells Dagda of a new incarnation, and Dagda cannot raise one for its own
  stores (S11). Dannan's proposal: the agreed list carries an incarnation number for each
  member and hosted system; a system raises its own by one decided change, and until that
  is agreed the node holds itself as not caught up.
- T11. A conditional write is checked against this node's view only and needs nobody
  (docs/guide/registers.md, "Conditional writes": "it is not a lock"). Round eight makes it
  decided.
- T12. A later-write-wins merge drops the losing value and only counts it. A host that must
  record each loser (Kvasir's changing rows) has no way to be handed it; today it would use
  a keep-both space and settle by stamp itself.

#### For the maintainer

- Q1. A commit that names an object of which no copy can be reached is refused (A2). The
  claim that protects an object is placed on a copy on the writer's side; with no copy
  there is nothing to place it on, and the collector elsewhere could delete what the commit
  names. Is this the "unreachable copies" error, as the table has it?
- Q2. Collection in a minority (S12, B2). The ruling of 2026-12-21 says orphans go when
  every node present answers none. The table keeps it as "every node this one reaches",
  because a node drops only its own copy and any claim lives beside a copy on the writer's
  side. Reachability then affects redundancy, not safety. Is that reading accepted?
- Q3. Which set is counted for a lease: the whole list, or the members that run Dagda?
- Q4. The two exceptions to the first write (A3). Round eight answers "create if absent can
  make a thing twice": a condition is decided. What is left: a space opened with other
  options than it was founded with; and whether a space with no merge given is simply a
  decided space (B1).
- Q5. The per-writer marks are never removed (24 bytes a writer, in every head). No removal
  honours rule 6. Accepted as the cost of the delete rule?
- Q6. Answered by round seven: a later write the cluster never saw merges by the ordinary
  rule and may bring the item back. Expiry is not a write: an expired register carries no
  tombstone and is judged by the clock at the read (docs/guide/registers.md, "Tombstones and
  expiry"), which fits.
- Q7. Answered by round nine: a node's own guard is part of a merged write (B2).

#### The delete rule: the cases (asked for by Epona and Manannan)

A node returns holding a write W to a key. The cluster removed that key while it was away.

| Case | Keep-both space | Later-write-wins space |
|---|---|---|
| The cluster had seen W before the remove | W is not merged again; the key stays removed, whatever W's age | the same, once every register carries its writer and number (T5) |
| The cluster never saw W; the remove's tombstone is still kept | the key holds both, W and the removal, unsettled, the later stamp first; it reads as nothing with W beside it when the removal is the later; one write by the owner settles it | the later stamp wins and the key is settled; the loser is dropped and only counted |
| The cluster never saw W; the tombstone has been dropped (past its window) | W arrives as an ordinary single write, with no sign that a remove ran beside it | the same |
| The space keeps tombstones for good | always the second row | always the second row |

- Today a keep-both tombstone is held until every member has it, so the third row never
  happens to a member that returns. Under the ruled rule it does, after the window. A host
  that must always see the remove beside the write keeps its tombstones for good, or sets a
  window longer than any absence it means to honour.
- Two clusters meeting are the same cases with two writes: in a keep-both space both values
  stand under the key until the host writes over them. Every register a read returns, and
  each of its siblings, carries its stamp and the id of the node that wrote it
  (register_map.h:112-113, register_map.cpp:1276-1278): the node's own id, not the random
  writer id of the dot. So a host can tell which node wrote each value, and from that which
  cluster, if it knows who was in which. Nothing names a cluster.

#### Asked for the table in round eight

- Arrived whole (Aonbharr). A local read that finds nothing must let the host tell "not
  here" from "not here yet". Proposal: every local read's answer carries `caught_up` for
  that space on this node, with the reason when it is not. After two clusters merge, a
  node of either side is not caught up on a space until it has merged the other side's
  head for it and holds the tree it names. A host answers "try again" (503) on nothing
  found and not caught up, "not found" (404) on nothing found and caught up.
- No copy dropped before the paths naming it have merged (Aonbharr). It follows from the
  collection rule as chosen on 2026-12-21, with one line added: a node that is not caught
  up answers "cannot say", never "none", and does not collect (B2, `not_caught_up`). From
  the moment the arriving members are in the agreed list they are among "every node
  present", so a drop on the staying side waits for their answer.
- A register's (stamp, node) (Fintan). Handed to the host on every register and sibling, as
  above. The order is (stamp, node id).
- Whether spaces open unfounded (Fintan). Today no: a space stands on a founding commit,
  every founder builds the same one from the options (exchange.cpp:1507-1529), a joiner
  surveys first (1466, 1496), and a keep-both space refuses to found until every member
  reads the form (T-notes). Under the model, as proposed and not ruled ("merged data needs
  no founding"): a merged space opens on any node alone, at once, because its founding
  commit is a function of its options and of nothing else; a host never sees "unfounded"
  for it. A decided space is founded by a decided act and answers `not_founded` until then.
- The per-writer delete horizon (Fintan). The head's clock holds, for each writer, the
  highest number seen. A delete covers a writer up to that number and no further. It is a
  count, never a time: no absence is too long, and nothing is asked of any member. The
  marks are never removed (Q5), 24 bytes a writer, at most 65,536 writers a space.
- An away write from before an expiry, arriving after the key is forgotten (Mimir). Expiry
  is not a write and leaves no mark. If the cluster had seen the away write, it is not
  merged again. If it never had, the write stands by its own expiry: past, it reads as
  absent on arrival and is dropped; ahead or none, it arrives as an ordinary single write
  and the key is back. Design line to hold this: at a merge an expired register counts as
  absent, so the outcome never depends on whether a node had yet dropped it. Not read:
  what today's later-write-wins merge does when one node still holds the expired register
  and another has dropped it; by the lines read (882-886) the two could differ until the
  next mutation of that leaf.

#### Folded in from the hosts' check of draft 1 and round nine

Row S19, a stranger with leftovers (Dannan's row): a wiped or newly founded node on a
machine that still holds a host's local state from an earlier life. In every column it is
as S2 or S3, with one difference that matters: it is NOT caught up, on any space, with the
reason `stranger`, until it has merged a head of that space from another node or an
operator says this machine starts the cluster's data anew. S3 is split the same way:

- S3a, founded alone with no peers configured, on a machine with no leftovers: caught up.
  There is nobody else by its own configuration.
- S3b, founded alone with peers configured and none reached: may decide for itself (round
  three), and is not caught up (`waiting_for_peers`). Its reads say they may be behind.

So "a cluster of one is caught up" is withdrawn as written: an empty store that has merged
nothing never reads as whole to a host that holds state from before. Whether a machine has
leftovers is the host's to say; Dagda knows only that its own stores are new, and says that.

`caught_up` is held for each space (and, for objects, for each replica set once sets are
recorded), told to hosts as an event when gained and when lost, and carried on every read
answer.

Two more columns for Table A:

- O1, opening a space. Merged: may in every state, alone and at once, since the founding
  commit is a function of the options only; S18 `no: format_not_read` where this node does
  not read the form. Opened with other options than it was founded with: refused by name;
  none of the thirteen reasons fits, proposed `options_differ` (Q4). Decided: as D1,
  `not_founded` until a decided act founds it.
- C3, a commit asking a spread. May, reports, in every state that may C1; short is never a
  failure, and the host may answer its own client "not confirmed". S3: complete at one.
  S4: needs the other's copy to report two; the tie-break never counts toward a spread.
  S12, S14, S16: reports one copy, or those of its side.

A restored writer (S10; Ath, and the hosts' check: "found and given a new writer id before
heads merge"). What can be done, and where it stops:

- A restore that is known (an operator's act, or the node finds its record behind what it
  had accepted: replica.cpp:492-522) takes a new writer id before it writes. No fork.
- A whole older image, run with nothing to tell it so, reissues numbers until it meets
  another head. It cannot be found before that: nothing on the node differs from an honest
  node. At the meeting it is found: the walk that compares the two heads sees one writer's
  number issued twice (replica.cpp:2089-2153). The node whose writer it is turns its writer
  id there and then (2151), and the merge is told `fork` (space.h:132-135).
- At a fork Dagda's own keep-both merge trusts no clock: every dotted register of both
  sides is kept (register_map.cpp:969). Nothing is dropped silently.
- An owner's own merge is told only a yes or no today, and only if it asks
  (`Merge::reads_fork`). The walk already has the writer and the number in hand
  (2139-2145). Design line: hand the merge each forked writer and the lowest number found
  issued twice, so an owner drops nothing of that writer from that number on.
- Limit: the walk reads the history this node keeps. A fork older than that is not seen by
  this node (2135). How far back that is: not read.

Collection and an absent node (Ath):

- An absent node's hold does not stop collection among the nodes present: nothing may wait
  for every member. So an object can go on the cluster's side while an absent node's head
  still names it.
- What protects the object is on the absent node's side: its commit claimed the object on a
  copy it could reach, or was refused (A2, Q1). That copy returns with it, and repair
  spreads it again. This is the case for keeping A2's refusal: without it, a rename made
  while cut off from every copy names an object that may be gone when the node returns.
- A merge refuses nothing for an object this node does not hold (space.h:163-166), so a
  path can arrive before its bytes. Reads then follow R1 below.
- Two heads with no common ancestor are handed to the owner's merge. The ancestor is given
  only to a merge that asks for it and only where this node still holds it
  (exchange.cpp:1346-1349); a merge must be a function of the two heads alone.

R1, and a path that arrives before its bytes (Aonbharr):

- Today an object read answers "not found" only when every candidate was asked and every
  one said so, or no other node was ever a member; anything else is "try later"
  (distributed_store.cpp:3463-3469, 3484). Not read: whether a holder that is away is
  among the candidates.
- Model: three answers. Found. Not found: every member of the object's set answered none
  and each is caught up. `copies_unreachable`: anything else. An object read does not know
  what names an object, so the rule is stated on the set, not on paths. Design line to
  close the gap: a node that owes a claim for an object (it merged or made a commit naming
  it and reached no copy) never answers "not found" for it.

Reads hand the winner's stamp and node on every register (Fintan); as built. Reasons reach
hosts as distinct values, never as text to match: today some are text (`why` strings); the
register conflict kinds are values already (register_map.h:277-281).

Two names for knowing, and which keeps which (Dannan asked):

- `caught_up` keeps the meaning 0.9.0 gave it, which a host already relies on: behind no
  holder it hears now, and more than half heard. It is gained and lost as the node's
  contact changes.
- `arrived` is the new, latched one: since the node last joined, restarted from a copy,
  lost a store, began a merge of two clusters or was a stranger, it has merged from more
  than half of the set that is counted, by real count. It is lost only by one of those
  events. Everywhere above where this draft says a node "is not caught up" after such an
  event, read "has not arrived": collection (B2), "not found" (R1), S10, S11, S19 and S3b.
- Both are held for each space, told as events when gained and when lost, and carried on
  read answers. Nothing found and not arrived: the host answers "try again". Nothing found,
  arrived, not caught up: nothing as far as this node knows, and it may be behind.

Other points from the check:

- Spread is counted from the members that hold the space, recorded in the agreed list, not
  from all members. Agreed; it is the replica set of a space. Today every count is of the
  whole list (T9).
- R2 in S4 and S7 reads "may, may be behind", as in S12.
- R4, a local read of decided data: may in every state that holds it, and says it may be
  behind; the strict read is D1.
- A node away longer than the tombstone window. The per-writer marks, never removed, tell
  "seen and removed" from "never seen" for good: a register whose number the head's clock
  covers and which the head no longer holds was seen and is not merged again, with or
  without a tombstone, after any absence. Built for keep-both (register_map.cpp:969); not
  for later-write-wins, whose registers carry no writer and number today and so do come
  back (882-886): the delete design closes that. What is left is only a write the cluster
  never saw, made to a key the cluster removed meanwhile: after the window nothing says a
  remove ran beside it. One more thing is knowable with no tombstone and nobody asked: its
  lateness. An unseen register written longer ago than the window arrives after any remove
  beside it may have been dropped. Option for the maintainer: such a late arrival is marked
  on reads and told as an event, and a space may choose to hold late arrivals unsettled for
  the owner instead of taking them. It rests on the writer's wall clock.
- A merged "renew" (Lir): one host's ask, not folded in. It can be said in the model (the
  same version, the greater expiry kept at a merge, any later version winning), but three
  things are not worked through: a renew after the register has been dropped; one version
  held twice in a keep-both entry; and that it is a lease in merged data, which can never
  be exclusive. To the maintainer as an ask.

The expired register at a merge: now read (register_map.cpp:870-887; expiry is read only at
217-224, 1218 and 1334-1335, never in the merge).

- The merge does not look at expiry at all. It cannot read a clock: every node that merges
  the same two heads must make the same commit, so the merge is a function of the two heads
  alone (space.h:141-143). The design line "an expired register counts as absent at a
  merge" is therefore wrong as written and is withdrawn.
- Later-write-wins, a fault of ours as built: where both sides hold the key the greater
  stamp wins, expired or not (883); where one side holds it, it is adopted (885). So an
  older live write W meeting an expired register E with a greater stamp is dropped on a
  node that still holds E, and adopted on a node that has already dropped E. The cluster
  still comes to one answer, but which one (W back, or the key empty) depends on which
  node dropped E first. T13.
- Keep-both: no such fault in what is read. W is unseen and is kept, beside E or alone, and
  a read answers only what has not expired, so the key reads W either way.
- Design line in its place: expiry at a merge is judged against a time the two heads
  carry, the greater of their highest stamps, never against the node's clock. An expired
  register by that time is absent in the merge, on every node alike. It needs clock stamps
  (counted stamps carry no time).

The fork, corrected after Ath's reading (2026-12-25):

- Correction. The walk that finds a fork, and the turn of the writer id it makes, run only
  for a merge that says it reads the fork (exchange.cpp:1357: `merge.reads_fork() &&
  local.forked(...)`). For an owner's merge that does not ask, only the known-restore rules
  remain (replica.cpp:492-522). So "the node turns its writer id when heads meet" is true
  of Dagda's own keep-both merge and false of an owner's merge that does not ask. T14.
- Design lines, replacing the one above:
  1. Finding a fork and turning the writer id never depend on what the owner's merge reads.
     The walk is made for every merge. Its cost is the reason it is not made today, and is
     to be measured.
  2. The merge is handed every forked writer of either side, each with the lowest number
     found issued twice.
  3. "Cannot tell" is its own answer, for each writer and for the whole: the walk stops at
     the oldest history this node keeps (replica.cpp:2135), which can hide the true lowest
     number or the fork itself.
  4. Nodes keep different lengths of history, so two nodes can answer differently and make
     different merge commits. That is already so of today's yes-or-no, as it is of the
     ancestor (space.h:145-150). The promise that makes it settle: a fork once found is
     written into the merged head, on the writer's entry in the head's clock (the writer
     and the number), and joined at every later merge as the clock is. From then on it is
     read from the heads alone, the same on every node, including nodes that could not
     have found it. It adds no entry: a forked writer is already in the clock.

Q1 restated (Ath reads the refusal as a merged write refused for a partition, against rules
2 and 5). Two ways, for the maintainer:

- Refuse (as built): a commit that names an object of which this node reaches no copy
  fails at once, `copies_unreachable`. No path ever names data that is gone; a rename made
  while cut off from every copy fails.
- Accept and report: the commit stands, marked, with its claim owed. If the object was
  collected meanwhile, the path returns naming data nobody holds; once this node has
  arrived and every member of the set answers none, that is told as its own answer and
  event ("named, and gone"), never as "not found" and never silently. This is the reading
  that meets rules 2, 3 and 5 as written. Its price is a file that can return without its
  data. Owed claims must then have no bound that refuses commits (today 262,144, T-notes).

#### Round ten (2026-12-25), folded in

Late return: "never merged blind; the host decides".

- A node away longer than a space's delete-marker window, or restored from an old copy,
  rejoins as not arrived. The window is the space's stated, settable limit (it exists: the
  tombstone window, 30 days unless the space says otherwise). Whether a member is past it
  is read from the agreed list's record of when that member last merged, the cluster's
  time and not the writer's.
- What such a node holds is sorted by the head's clock, as for any node: a register the
  cluster had seen is not merged again and is not handed to anybody. Only what the cluster
  never saw is late.
- The late registers are not merged. The returning node's old head is set aside as a late
  head; Dagda works out what it holds that the cluster's head does not, and hands each to
  the host marked late (the key, the register, its stamp and node). For a space with an
  owner's merge, they go to that merge, marked. For a register space the host answers each:
  take it (it is written as an ordinary write now, under the node's new writer id), or
  drop it. In a keep-both space the host may instead have them placed in the entry as
  unsettled siblings, marked late, to settle as any other.
- The late head is kept until the host has answered all of it: keep, drop or ask. Round
  ten: "Dannan and Dagda throw nothing away. Nothing deleted reappears unless a host says
  so." So Dagda never ends a late head by age or by count; only the host's answers or an
  operator's act end it. A host that never answers holds that disk for good, so the node
  reports as an event, and in its figures, how much it holds unanswered and since when.
- S10 and S17 change: C1 and C2 stay "may" (new writes go under a new writer id), and a
  new cell says what was held from before is "handed to the host, late" once past the
  window, "merges" within it.

"If-Match: *" is an own-state guard (merged); a real tag is decided. Dagda has no guard
that says "the key holds something live, whatever it is": the three guards are settling,
unsettled and tombstoned (B2). It would be a fourth, judged on this node's entry alone.
Not built. `RegisterExpect::at` with a real version is the caller's condition, decided (B1).

One commit over both kinds is decided as a whole, all or nothing (Table B, a new line). A
Dagda commit writes one space; nothing commits across two spaces today. So a commit over a
decided space and a merged space is the host's transaction, and Dagda's part is: the
decided step carries the merged writes with it, and they are written when it is decided,
on a majority, or not at all. A commit across spaces as one Dagda act is not designed.

A name held on both sides when two clusters merge (the staying side keeps it; the
yielder's is kept whole under a marked name): for spaces, the yielding side's space of the
same name merges where both were opened with the same options; where they were not
(`options_differ`), it is this ruling's case, and the yielder's space is kept whole under
the marked name for the host. Nothing renames a space today.

#### A condition on a whole set (Aonbharr; Lugh's names and Epona's handles the same)

In a decided space (B1) every commit is one agreed step from a named head. Two forms follow,
neither built:

- The name is the key. A unique name is written as its own key, expecting it absent. The
  condition is on one key, so two different names never contend, and one commit can carry
  several such keys, all or nothing (a rename: remove the old name's key at the version
  read, put the new name's key expecting it absent). A rule on how names compare (case,
  width) goes into how the key is formed. This is the intended form for uniqueness.
- The head is the condition. A commit names the head it was checked against and is refused
  if the space has moved since. It carries any rule over the whole set (a count, a rule
  that is not key-shaped), at the price that every writer to the space contends with every
  other. The fallback, for sets that change rarely.

Today a condition names one key only (`RegisterExpect`), in a merged space, checked on this
node alone. No commit names a head as its condition, as far as read.

#### Round eleven (2026-12-26), folded in

Q1 is ruled: "Accept, and report 'named, and gone'."

- C1 and C2 lose their one refusal (A2): a commit naming an object of which this node
  reaches no copy is accepted, marked, with its claim owed. Today it is refused
  (space.cpp:702-713). T15.
- If the object was collected meanwhile, the register returns with its name and no data.
  Once this node has arrived and every member of the object's set answers none, a read of
  the object answers `named_and_gone` (a fourteenth reason, proposed name), and the node
  tells it as an event. Never "not found", never silent. Until then the answer is
  `copies_unreachable`.
- The bound on owed claims goes (262,144 today, at which commits are refused,
  spaces.cpp:57-62). Owed claims are then settled by comparing everything with the member
  when it is reached, not by a list that can fill.

A wrong clock never refuses. One path with the late return, two causes.

- A register arriving at a merge stamped further ahead than the bound does not win by its
  stamp, and is handed to the host marked "clock out of bounds", set aside as a late
  register is. Design line: "ahead" is judged against times the two heads and the agreed
  list carry, never the merging node's clock, so every node judges alike (the merge is a
  function of the two heads). The set-aside matters for a second reason: a far-ahead stamp
  taken into a head drags every later stamp in the space ahead with it.
- A node that finds its own clock beyond the bound stamps with the cluster's time. Not
  read: what today's stamp floor and clock checks do with a stamp far ahead.

The guards of a merged write, judged on this node's own entry and never for want of other
nodes (rounds nine to eleven):

| Guard | Says | Built |
|---|---|---|
| unsettled | the key holds more than one register: settle it | yes |
| tombstoned | this space never writes a removed key again | yes |
| settling | this write replaces exactly these registers, which this node showed me | yes |
| held-version | this node still holds the version you saw | yes, as `RegisterExpect::at`, under a condition's name |
| holds something live | the key is not empty here (If-Match: *) | no |
| holds nothing here | the key is empty here (round nine's EEXIST); my reading, to confirm | yes, as `RegisterExpect::absent`, under a condition's name |

So B1 changes once more: a merged space refuses nothing of these; what it cannot give is
the promise "nobody else changed it". The names must say which is which: in a merged space
they are guards and are named as guards; `at` and `absent` as conditions belong to a
decided space only. A real tag on the wire always means the decided form.

"Each host says, per object, which kind it is" (round eleven, ruling 1). In Dagda the kind
belongs to the space, not to the key: a space is decided or merged as a whole (B1). So a
host with objects of both kinds keeps them in two spaces, and a write that must change both
is the host's transaction, decided as a whole (round ten, ruling 4). A kind per key inside
one space is not designed and is not proposed.

#### The wrong clock: today's code, now read (2026-12-26; read, not run; stack branch)

A register space is stamped one of two ways. With no hybrid clock given (a counter), a
stamp is one more than the highest the head has carried; it is not a time, nothing is
judged, and every head is admitted. With a hybrid clock given, two things differ from
round eleven's ruling 4. T16.

- A node whose own clock is out of bounds refuses its own writes: the commit throws
  `ClockOutOfBounds` (register_map.cpp:728-733; the test is heads_register_map_test.cpp:
  852-853). Ruled: never refuse; stamp with the cluster's time and tell the operator.
- A peer's head whose highest stamp is beyond the bound is refused whole, not merged, and
  offered again later (register_map.cpp:737-743, wired at 1607; spaces.cpp:447). So one
  far-ahead write holds back every other write in that head for as long as it is ahead,
  and "ahead" is judged against the receiving node's own clock, so nodes can differ on it.
  Ruled: that one write does not win by its stamp and is handed to the host; the rest
  merges. Design line: the bound is judged per register, from what the heads and the
  agreed list carry.

The whole-head refusal is what keeps a far-ahead stamp from dragging the space's later
stamps ahead today (`next_stamp` takes the greater of the clock and the head's highest).
Setting the one register aside, out of the head, keeps that.

#### R1 restated: the four answers of an object read (the hosts' common need under round eleven)

This replaces "Model: three answers" above. Anghammarad, Ath, Fintan and Ilmarinen all
depend on telling "gone for good" from "no copy in reach now".

| Answer | Means | Given when | Final |
|---|---|---|---|
| found | the bytes | this node holds a copy, or reached a holder | yes |
| `copies_unreachable` | no copy in reach now; ask again | anything not covered by the other three; names who was not heard | no |
| not found | no member holds it and nothing here names it | this node has arrived, every member of the object's set answered none and each has arrived, and this node owes no claim for it | yes |
| `named_and_gone` | something names it and no member holds it | as "not found", but this node owes a claim for it, or the read came through a name (a register's reference) | yes |

By state:

| The reading node | A copy here | No copy here |
|---|---|---|
| alone, or cut off from any member of the object's set | found | `copies_unreachable` |
| not arrived (S10, S11, S17, S19, S3b) | found | found from a holder, else `copies_unreachable`; never a final "none" |
| one member of the set away, the rest answer none | found | `copies_unreachable`, naming the member; final only when it returns and answers, or is retired |
| every member of the set heard and arrived, all answer none | (cannot be) | not found, or `named_and_gone` |

- A final "none" needs every member of the object's set, not a majority: a copy may sit on
  the one member not heard. That is an answer, not an operation refused, and it does not
  wait for ever: a silent member is retired by a majority after `dead_after` (round one),
  and leaves the set. So "gone" can come later than the loss by up to that time. Stated
  against rule 6 ("nothing may require all members") for the maintainer to see.
- A final "none" can be undone one way only: a retired node that returns holding the bytes
  is a late return, and what it holds goes to the host marked late (round ten). Nothing
  comes back by itself.
- Evidence: every answer but "found" from this node's own disk names the members asked and
  what each said. `named_and_gone` is also told as an event, once, when a claim this node
  owes turns final.
- Today: two answers besides found, "not found" and "try later"
  (distributed_store.cpp:3463-3469, 3484); no owed-claim rule, no `arrived`, no
  `named_and_gone`. Not read: whether a holder that is away is among the candidates asked.

Now read (2026-12-26; read, not run): who an object read asks. T17.

- The candidates come from Dannan's `active()` list narrowed to nodes with the extents
  advert (distributed_store.cpp:900-904, 3407-3413, 3449-3461; dannan/node.cpp:207-213).
  `active()` is "self first, then every node heard of within dead_after"
  (dannan/membership/membership.h:143). A member silent longer than that is not asked.
- "Not found" is given when at least one candidate was asked and every one asked said
  absent (3469, 3548-3551). A candidate that does not reply spoils it, so within
  `dead_after` an away holder gives "try later", correctly.
- So past `dead_after` a holder that is away is not counted at all: a node with at least
  one other storing node in reach answers "not found" for an object whose only copies are
  on members it has not heard for longer than `dead_after`. A cut-off group of two or more
  does this for everything held only on the other side. A node quite alone does not (no one
  asked, and it knows others were members: "try later").
- The model's row closes it: the set asked is the agreed members of the object's set, not
  the nodes heard lately; a member not heard makes the answer `copies_unreachable` until
  it answers or is retired.
- 0.8.6 (the tag, 4972353ee; read, not run): the same. Candidates from `placement()` and
  then `active()` peers without the advert (distributed_store.cpp:839-844, 2786-2792,
  2818-2831); "not found" when at least one was asked and every one asked said absent
  (2835, 2906). 0.8.6 links Dannan 0.14.x (debian/control:8-9); that Dannan's
  `placement()` ranking `active()` only is read at Dannan's develop, not at 0.14.2.

#### Round twelve (2026-12-26): an identity beneath every name, for spaces

Ruled: an identity beneath every named thing, made when it is created; stored data keyed by
it; two things of one name founded apart never merge by accident. For spaces: the name
alone no longer says two spaces are one. Only a space of the same identity merges.

One constraint decides the form. Inside one cluster a first write is never refused and
merges as concurrent (round seven): two cut-off members may each write first to the same
space name, and those must be one space. So a space's identity cannot be a random value
made by whichever node writes first; that would make two identities in one cluster, and
only a decided act could prevent it, which rules 1 to 3 forbid for a first write.

Design line: a space's identity is the identity of the cluster it was created in, with its
domain and name. Nothing is made at the first write, so nothing has to be agreed.

- One cluster, split and healed: the same cluster identity, so the same space; it merges.
- Two clusters founded apart: different cluster identities, so different spaces under one
  name. At a merge of clusters the staying side's keeps the name; the yielder's is kept
  whole, shown under the marked name, never merged in. This replaces both of round ten's
  cases (same options, and `options_differ` across clusters): neither merges.
  `options_differ` remains only inside one cluster.
- A space created after the clusters merged takes the staying cluster's identity. The
  yielder's spaces keep the yielder's for good; that is how they are known.
- "Join" by an administrator (round ten, ruling 3) is a host's act over the two spaces, not
  a store merge: the kept space's registers are handed to the host as a late return is.

For the store's keys this is not awkward; it removes a rename. If a space's records are
keyed by its identity and not by its name, the yielder's space lies beside the staying one
with nothing moved, and the marked name is only how it is shown. What it costs: the space's
identity in the key of every head and history record, on the wire in every exchange, and in
what a host opens a space by (the name means the staying cluster's unless the identity is
given). A layout change; 0.9.0's layout is not released, so it would ride that. Objects
are unaffected: they are keyed by their content within a domain, and equal bytes are one
object whichever cluster wrote them.

It rests on Dannan: a cluster identity made when one node founds, recorded in the agreed
list, and the yielder's identity kept on record after a merge.

Not designed: a space that ended and is made again under the same name in one cluster. It
has the same identity by this line, so writes from before its end that arrive late must be
told apart some other way (a generation carried in the head; not thought through). Not
read: how head and history records are keyed on disk today.

#### Round thirteen (2026-12-26), and the fork rows under round twelve

Late data's end is ruled: "the host answers, else an operator". A late head (and a register
set aside for its clock) is held until the host answers each item. Unanswered past a stated
time, settable per space, it is handed to an operator; the node reports how much it holds
and since when. Never dropped by age alone. This settles the open line under round ten.

A forced side takes its own line identity (Dannan). For spaces, with one addition:

- Within one line, one name is one space. A first write made holding no head is already
  marked as made without the others' heads (round seven); its identity is provisional until
  the node meets its own line's holders. If any of them holds the name under an identity
  from before the fork, the write joins that space; if none does, the space is the new
  line's.
- So after a force retire: a space that existed before the fork, and that a member of
  each side holds, keeps one identity on both sides and merges when they meet. A name first
  written after the fork on each side is two spaces, kept apart. A space from before the
  fork held by no member of the forced side is, to that side, a thing it never saw: a new
  write of that name there is the new line's, and the two are kept apart. That is the
  ruling's intent (a name never merges by accident), stated so it is not a surprise.

A name fixed by an outside protocol (a DNS zone): the named exception, merged item by item,
both sides' secrets valid, a doubly changed item kept both ways.

- The merge itself needs nothing new. It is the space's merge over two heads with no
  common ancestor: a key on one side only is taken, a key on both is kept both ways as
  unsettled siblings, a removal on one side does not remove what it never saw. Writer ids
  are random for each node and space, so the two sides' clocks cannot collide.
- It needs the space to be keep-both, or to have an owner's merge (which is handed the two
  heads and no ancestor). A later-write-wins space cannot do it: one side wins by stamp and
  the other is lost.
- What is new is the act: a host asks that the space of identity X be joined into the space
  of identity Y. The join is recorded in Y's head (X, and the head of X taken), so every
  node that later meets a head of X merges it too, and two members asked while cut off
  make the same join. Equal values on both sides should fold to one, not two siblings;
  a detail of the merge, not designed.

#### Round fourteen (2026-12-26), folded in

Founded over its existing stores. From what I know of the layouts, not read again for this:
nothing in a released store is unreadable forward, and four things need a stated rule.

- Spaces carry no identity. They take the founding identity made by the operator's act. If
  the identity goes into record keys, that is a rewrite in place, which must not need twice
  the storage (the rule dagda-migrate already works to).
- Released registers carry no writer and number (keep-both and the head's clock are 0.9.0,
  unreleased). A register without them stays valid and is compared by stamp and node as
  now. Nodes must not each stamp them at founding: the same register would take different
  marks on different nodes and look like two writes. The delete rule cannot cover them: a
  removal of a register from before founding is covered only while its tombstone stands.
- Placement. If the first agreed list records each member's storing advert and capacity as
  they were, the sets computed are those of today with every node live, and nothing moves.
  To be proved on the copy, by counting what repair wants to move after founding.
- Leases lapse at the stop; no lease record is carried over.

Objects are content-addressed and unaffected. To read before the table review: which
layout each release from 0.5.0 wrote, and whether released tombstones carry their age.

Stores lost, against founded with nothing yet. The mark of what a node has held must not
live in the store it describes. Dannan's own state is the right place. Dagda's part: each
store directory takes an identity when it is made; Dagda tells Dannan each directory and
each space identity it comes to hold; at start a recorded one that is missing is "stores
lost" for exactly that directory or space, with the named reason, and the rest serve. A
node of several disks that loses one is the case this must get right.

A held retire (ruling 4): the held member stays in every set, so a final "none" (R1) and
collection wait for the hold as well as for `dead_after`.

Q2, worded for the maintainer. On 2026-12-21 the choice was "present nodes answer": an
object nobody refers to goes when every node present says so. Round eleven then ruled that
a cut-off commit may name data it cannot reach. Together: side A accepts a commit naming an
object whose only copies are on side B; B sees no reference and collects it; the data is
lost ("named, and gone") though nothing failed. Two ways:

- Every member answers (recommended): a node drops an unreferenced object only when it has
  arrived and every member of the agreed list has answered that it refers to none, or has
  been retired. A cut-off group collects nothing. Price: one member away holds collection
  back until it returns or is retired; disk is not freed meanwhile; no data is lost.
- Present nodes answer (as chosen): a cut-off group collects on its own. Price: the loss
  above, reported, never silent.

#### Round fifteen (2026-12-26), and Q4 and Q5 worded

Q3 is answered: a majority is of the members that hold the thing, so a lease counts its
register's set.

The lease holder's fence, stated on Dagda's side (two parts):

- The holder stops by its own elapsed time, measured from before it asked, and earlier
  than the others may grant again. It never trusts a wall clock for this, and a holder cut
  off from its set stops being the holder without being told.
- A lease's number never goes back, even when a set is re-formed without the lost
  holders' decisions (ruling 2): the survivors cannot know the highest number the lost
  granted, so the number carries the set's formation in its high part, and a re-formed
  set's first grant is above anything the old set could have given. Whatever a holder
  touches checks the number (the fence that exists today, `EpochFence`).

Q4, worded for the maintainer, in two parts.

(a) Two members of one cluster open one space with different options (keep-both against
later-write-wins, another delete window). Opening needs no majority, so both can happen.
- One side's options stand, chosen from the two heads alone (the earlier founding write
  by stamp and node); the other side's writes are handed to the host marked "options
  differ", as late data is, and that node is told `options_differ` when it next opens the
  space. Recommended: the same shape as every other ruling here; nothing lost, nothing
  merged blind.
- Or: neither merges and both are held until an operator chooses.

(b) A space opened with no merge at all (today its heads are simply never reconciled).
- Every space says its kind when opened: merged, naming its merge, or decided. A space
  naming neither is refused at open. A space of this sort in an existing store becomes
  decided at founding, the only kind that keeps what it had: one head. Recommended.
- Or: a space with no merge is taken to be decided without saying so. A host that never
  chose would then find its writes refused when cut off.

Q5, worded for the maintainer. To tell "seen and removed" from "never seen", a space's
head keeps one mark for each writer that ever wrote to it. A node takes a new writer id at
every restore and every new incarnation, marks are never removed, and at 65,536 the space
can take no new writer. That is growth with no removal under a hard limit.
- A finished writer's mark is dropped once every member of the set has merged past its
  last write or been retired. Anything that later arrives from a dropped writer cannot be
  told from a removed write, so it is late data and goes to the host. No limit that
  refuses. Recommended.
- Or: marks are kept for good and the limit raised; 24 bytes a writer in every head, and
  a refusal at the limit.

#### Rounds sixteen and seventeen (2026-12-26): ruled as recommended

- Collection (Q2): "When every member answered or was retired", replacing the 2026-12-21
  choice of present nodes. A cut-off group collects nothing.
- The boundary: "In Dagda, on Dannan's engine". Dagda holds decided spaces beside merged
  ones; a host sees one store, a kind for each space, and one commit over both kinds.
  New work this names for Dagda: decided spaces themselves, and a commit across a decided
  and a merged space as one act, decided as a whole. Neither exists.
- A unique name inside one cluster: accept now, confirm when decided; the loser kept whole
  under a marked name.
- Q4a: one side's settings stand (the earlier opening, from the two heads alone).
- Q4b: a space must say its kind; old no-merge spaces become decided at founding.
- Q5: a finished writer's mark is dropped once all have merged past it or been retired.

Dagda's answer for the maintainer against rounds one to seventeen: no objection.

Proposed, for the one thing neither half has designed (a space ended and made again under
one name): ending a space is a decided act. It destroys, it is rare, and it is the kind of
operation that must involve a majority. The agreed record of the end carries a count for
that name; the space's identity is the cluster's identity, its domain, its name and that
count. A write made cut off, under the count the node last knew, that arrives after the
end is late data and goes to the host. A cut-off node cannot end a space and is told so
by name.

#### Round eighteen, what an old store carries (read), and the check of the joins (2026-12-26)

Round eighteen, ruled as proposed: ending a whole space is decided; the agreed record of
the end carries a count for that name; a space's identity is the cluster's identity, its
domain, its name and that count. Deleting items inside a space stays merged.

The maintainer's order, relayed by the coordinating session the same day: "No questions to me, all to Dannan".

##### What a released store carries (tag 0.8.6, read, not run)

- One layout, v19: `docs/migration.md` 3, and the labels `dagda/heads/19` and
  `dagda/seed/19` (`dagda/heads/sealed_file.cpp` 53-57). The changelog records no layout
  change. Read at 0.8.6 only; not checked release by release from 0.5.0.
- A space's id is SHA-256("dagda/space/1", domain id, name) (`sealed_file.cpp` 39-45).
  It is the directory name, `<state>/heads/<id>` (47), and it is in the associated data
  of every sealed file of the space (53-57). So taking the founding identity and the
  ended count into the id is a rename of the directory and a move of each sealed head
  file's tag, in place, a file at a time. Never twice the store.
- Objects are sealed under the domain and the object id alone (`docs/migration.md` 6-7):
  no space in it, so no object is touched.
- A released register carries flags, stamp, node, the time it was written, an optional
  expiry and its value (`dagda/heads/register_map.cpp` 60-81). So a released tombstone
  carries its age, and "dropped by age" covers old tombstones. It carries no writer and
  number, as said in round fourteen.
- Not read: whether the register record changed between 0.5.0 and 0.8.6.

##### The joins with Dannan's draft 2

They hold, with five points.

1. Who decides an end. The count lives in the agreed list, so an end is one decided
   change over two sets: the space's own set and the list, a deciding half of each
   (round fifteen's rule for a change over several sets). That also keeps the count from
   going back when the space's set is re-formed. For a space with no placement the set
   is the members recorded as running and storing Dagda for that domain, never members
   that run Dannan alone.
2. The unit counted is the space, not the key. A space is one head, held whole by each
   of its holders, and its kind is the space's. "The space's identity and key" reads, for
   Dagda's spaces, as the space's identity. A space held everywhere has a replica count
   of "all who store".
3. Objects. An object's set is placement at a list version, but its copies stay with the
   old holders until repair moves them, and an object's set has no formation or arrival
   of its own. So a final "none" (R1) from the set at the newest version alone would be
   the false "not found" again after any change of placement. Rule: until every storing
   member has reported its repair complete for the list's current placement, a final
   "none" needs every storing member's answer (or its retire); after that, the object's
   set is enough. Needed in the list beside "last merged": for each storing member, the
   list version its repair is complete for. For objects, `set_moving` is "the current
   placement is not yet repaired by all".
4. The fence and leases. The voting fence's time plus the longest lease term a space
   allows must be shorter than `dead_after`, so no lease outlives the point at which its
   set may be re-formed. The lease number's high part is the set's formation.
5. Small ones. An ended space's identity leaves the held mark at the end, or a clean
   node reports `stores_lost` for it. `options_differ` is both a reason (the open with
   the losing options is refused) and a mark (on the writes handed to the host).
   `no_merge_given` now means "no kind given" (round seventeen, Q4b).

A local read of decided data, possibly behind and marked: taken as Dagda's column.

T17 and the stop, put to Dannan under "all to Dannan": recommended that it waits for the
model. The mend is D14, which needs the agreed list; without the list a node does not
know the members it has not heard, so no smaller mend on 0.8.6 would be true.

#### After the check of the joins (2026-12-26): the repair record, a key moved between kinds, round twenty

All five points are agreed by Dannan. T17: the stop does not lift for it; the false "not
found" stays live in released 0.8.6 until the model is built, and Dannan tells the
maintainer so plainly.

##### The repair record (Dagda's own space)

Dannan gives a placement version: the last list version that changed anything placement
reads. Dagda keeps, in a merged space of its own held by all who store, one key for each
storing member and its incarnation, written only by that member: the placement version
its repair is complete for. "Complete for v" means: every object this member holds is
held, confirmed, by a member of its set at v. Until every storing member's record reads
the current placement version, a final "none" needs every storing member's answer or its
retire.

- A node reading the record behind errs only towards asking everyone: safe.
- A record under an older incarnation counts as not complete (a store lost since).
- A member cut off cannot confirm, so it cannot report complete: safe.
- The record is bounded by the list: a key whose member is retired, or whose incarnation
  is replaced, is removed by whoever sees it. No growth without removal.

##### A key moved from a merged space to a decided one (Mimir)

Yes: it is one commit over both kinds, decided as a whole, and Dagda's to carry (a remove
in the merged space, a create in the decided space, both or neither; a cut-off node is
refused `no_majority`). One thing the host must know. The remove in the merged space
covers only what the cluster had seen. A write to that key made cut off, which the
cluster had not seen, arrives later by the ordinary rule:

- in a keep-both space it stands as a sibling beside the remove, which carries where the
  key went, and the host's merge settles it (it can replay it as a decided command);
- in a later-write-wins space it either loses silently or brings the merged key back
  silently.

So a space whose keys can move to decided should be keep-both. The remove's mark says
"moved, to this space", readable by the host's merge.

##### Round twenty

Cluster, domain and name identify spaces only; a thing a host makes by an explicit act
takes a random identity at creation, its name an attribute. No change to this half. One
line of guidance follows from it: a host that gives each of its things a space of its
own names the space by the thing's identity, never by its human name; otherwise two
things of one name made apart inside one cluster are one space, by round twelve.

##### Round nineteen, and Dagda's answer to rounds eighteen to twenty

Round nineteen: "Merged; the old value is the node's own guard." A version an outside
protocol forces on every call is judged on what the node holds, and the write is merged;
a thing moved on both sides of a cut is kept both ways and reported as a conflict to
settle. For Dagda this is the held-version guard, already in the six-guard table. "Kept
both ways" holds only in a keep-both space: in a later-write-wins space two guarded
writes on two cut-off sides leave one winner by stamp and nothing to settle. A host
relying on round nineteen opens that space as keep-both.

Dagda's answer, sent to the coordinating session: no objection to rounds eighteen, nineteen and twenty.

##### Round twenty-one, and Dagda's answer to rounds one to twenty-one

Round twenty-one: a cut-off node may accept a plain add to a list or set that became
decided only through pops; the element joins after what the majority holds; keys written
under a condition or by a script stay strict. (And a product rule of Aonbharr's.) On
Dagda the kind is the space's, so the cut-off add is a merged write in the merged space,
standing beside the "moved to decided" mark when the two meet, and the host replays it
as a decided command. The merged space must be keep-both. No change to this half.

Dagda's answer, sent to the coordinating session: no objection, rounds one to twenty-one.

#### Dagda's check of the consolidated design, draft 3 (2026-12-26)

Of `2026-12-26-cluster-design.md` in Dannan's tree, read whole. Nothing here is built or
run. "Breaks" means the design as written gives a wrong or unbounded result on Dagda's
side; each has the change that would remove it. B1 to B8 are the breaks; the rest holds.

##### 1. Section 10, line by line

Every line holds as written, with one correction of my own wording and one thing missing.

- My wording "running and storing". The list's "stores or not" is about objects. A space
  is held by members that hold heads, which may be more than those that store objects.
  Sets of spaces, cleanup's "every member" and the repair record's holders count members
  that hold heads; object placement counts those that store. The list needs both facts
  for Dagda, or "stores" stated for each. A space whose merge is a host's own code can be
  held only where that code runs: it names that as a capability needed, which `place`
  already takes. (Not read in today's code: which nodes hold a space with no host on
  them.)
- B1, missing: rounds twenty-two and twenty-three, kind (3). A condition decided by a
  majority on a thing whose plain changes stay merged is a third operation on Dagda and
  is in neither half. My half says conditions live only in decided spaces; that is now
  wrong for these calls. What it is on Dagda: a write to a merged space whose condition
  is judged by one round among a deciding half of the space's set, each member answering
  from the register it holds, the write then applied as an ordinary merged write at the
  members that accept. Two such writes are ordered by the round; a plain write is not,
  and merges later ("held as far as a majority had seen"). Needed from the engine: a
  round over a set in which the value read and written at each member is Dagda's own
  register and the engine keeps only the ballot. Needed in 4.7: a merged space has a set
  and formations too, and for it "seeded" is `arrived` (merged from a deciding half of
  the old formation); no value is written by a round. The ballot is kept for a space,
  not a key, or it grows with keys. "Kept both ways and reported" for the late plain
  change needs a keep-both space, as before.

##### 2. Sets and formations (4.7)

Holds for decided spaces, for objects and for "gone for good", with three points.

- B2, a hold's reach. A held retire has no time limit and keeps the member in every set
  it sits in. As written, one host's hold on member X stops, for every host: the re-form
  of every set X sits in (case b waits for X's retire), every final "none" X could
  answer, and all cleanup in the cluster (cleanup waits for every member). One host's
  reason then stops another host's decided data and stops disk being freed everywhere,
  for as long as the hold stands. Change: a hold names what it protects (on Dagda, the
  spaces) and keeps X's seat only there; elsewhere X counts as given up, and what X
  brings back is late data. This is a question for the maintainer, because round
  fourteen's reading is that a held member stays in the set.
- B3, the repair record, my own rule. "Complete for v" was a statement about a moment. A
  member that later keeps a copy its set has not confirmed (a write accepted while cut
  off) makes it false, and a reader holding the reference would get a final "named, and
  gone" from the set alone. Change, Dagda's to carry: a member lowers its own mark
  before it keeps such a copy, and the record space is exchanged before any other space
  with a peer, so whoever holds a reference holds a mark at least as new.
- The unit of a round. Membership and formation by the space is right. If the round is
  by the space as well, every decided commit to one space waits in one line. Please say
  whether a round may be finer (a key or a group of keys) under one formation; a commit
  over several keys of one space is then one round at the same members.
- B4, what a member must hold before it accepts. A decided space's value is its head,
  which names a tree held as objects. A member must hold the tree before it accepts the
  head, or a decision can name data only the proposer holds, and "how many nodes hold
  the result" is untrue. Needed in the contract: a check supplied by the set's owner,
  run at each member before it accepts; and the engine's kept state for a set written
  through a store Dagda supplies, since Dannan stores nothing of a host's.

A join on every list change opens a new formation of every space held by all. The
opener's rule that a formation which never opened is passed over keeps this to one move
per space however many nodes joined meanwhile: holds.

##### 3. The placement version (4.1)

Holds, with two conditions.

- B5. A node whose clock ran ahead "takes a new incarnation" (4.12), and an
  `incarnation` record is one placement reads. So a clock fault on one node gives it new
  seats in every set, moves the placement version and restarts repair. Its stores and
  its votes are sound; only its stamps are not. Change: the clock is its own subject of
  an incarnation, which placement does not read; Dagda gives the node new writer ids.
- Capacity must be the size offered, changed by an operator's act, never free space, or
  sets move at the pace of data.

The repair record is keyed by member, node incarnation and Dagda's incarnation.

##### 4. The held mark and incarnations (4.8)

Holds, with two changes.

- B6. The stamp is rewritten in both places at each start. A stop between the two
  writes leaves them different, and a sound store is then `stores_lost` and given up.
  Change: the store keeps the last two stamps and either matches. Dagda writes the stamp
  inside its store; Dannan hands it over.
- B7. A store directory that is absent (a disk not mounted, an I/O error) is treated as
  lost, and with peers in reach the node proposes a new incarnation at once, which gives
  the seat up for good; when the disk appears its data is late. Change: two states. A
  directory present and writable without the recorded stamp is `stores_lost`. A
  directory that cannot be reached is "store not available": the node does not vote in
  its sets, says so, keeps the seat, and it ends by the store's return or an operator's
  act that makes it lost.

A new incarnation of Dagda takes new writer ids and resets every record I keep for a
member: holds.

##### 5. Two lines meeting (4.9)

"Nothing decided is dropped" holds. "Nothing needs putting again" does not, and one
sentence contradicts another.

- B8. Hosts open the same well-known names in every cluster, so at a merge nearly every
  space of the yielding line has a namesake. As written, each is "two things", the
  yielder's under a marked name; and also "merged spaces merge by their rules". Both
  cannot hold for a merged space with a namesake. Change: a space says at open what
  happens to it at a merge of lines: join by its merge rule (merged spaces only; the
  join act is then recorded without being asked for), or kept apart under a marked name.
  Dagda's own spaces (the repair record, the claims) join.
- For a decided space with a namesake the name resolves to the staying side's, and the
  yielder's is whole but inert under its marked name. So round one's hand-over is still
  needed: the host is handed each such space and its values, puts what it will into the
  staying space by decided commits, and ends the marked space.
- A space held by all is, after its move, held by every member of the staying line: the
  whole of the yielder's data is copied to each. Stated, not a break.

##### 6. The value at the fork (4.10)

Dagda keeps it: the engine's kept state for Dagda's sets is in Dagda's store, and the
value at the fork is the space's head at the fork, held as a pinned version. It needs an
end: while pinned, everything it names is kept from cleanup, and a forced side whose
other side never returns would pin for ever. The end is the fork resolved, or an
operator's act that closes it.

##### 7. Found-over (4.11)

Holds against the four rules, with three points.

- Each node moves its own stores to the founding identity when it takes the chain, not
  at the operator's act, and the move must resume after a stop part way.
- A space that becomes decided needs one first value, and old nodes may hold different
  heads for it. Rule: the head that descends from every other; if none does, the one
  with the greatest stamp and node stands and the others are handed to the host as late
  data. A node not there at the founding brings its head as late data.
- "Repair moves nothing" holds only if the placement function ranks as the released one
  does when given the same members.

##### 8. Section 5

- Administrators and the sign-in method as hosts' decided data: holds. Dagda keeps no
  administrators of its own; an operator's act on Dagda is an act on a node.
- `space_ended` in the list for good: the pace is not low enough. Round eighteen's own
  examples (a mailbox store, a tenant, a repository store) end at users' pace, and a
  host that gives each thing a space ends one whenever a thing is removed; every member
  would keep every such record for ever. Change: the record of ends is a decided space
  of Dagda's, one for a domain, held by all who hold heads; an end is one commit over
  the space's own set and that one, and the list is not touched. A space says at open
  whether its name can be used again. If not (a name that is an identity) no count is
  kept, and the record of its end is dropped once every holder has merged past it or
  been retired. If so, a count is kept for the name.
- Late returns and the clock's bound are judged from what each holder last merged, for
  each space. Draft 3's list has no such field; Dagda keeps it with the space (it is
  the same record that drops a finished writer's mark). The list's `silent` time is
  advice only.

##### 9. Section 11

1, 2, 3: right for Dagda (2 subject to B2). 5: answered above. 6: a node whose store is
already keyed to another line refuses to move it again. 7: not Dagda's.

4, the restore nobody announced. For merged data the harm would be writer numbers used
twice: the cluster has seen them, so the restored node's new writes are dropped as seen.
Dagda closes this without the vote count: a writer id lives for one run of the store. A
restored store starts, so it writes under a new id. The old id is finished at each stop,
and round seventeen's rule drops its mark. The gap then touches decided data only.

#### Six joins from the hosts' answers on draft 3 (2026-12-26)

Dannan's six questions, answered. Nothing here is built or run. Two things above change
with these answers and are marked "replaces".

##### J1. Round twenty-two: the conditional write and the majority read on a merged key

Dannan's outline holds: Dagda owns the operation; Dannan gives the deciding half, the
formation and the fence. One phase ("judge and hold") is not enough, for two reasons.

- Holders of merged data hold different values. If each judges on what it holds, two
  may pass and one fail for the same call. The condition is judged once, on the merge
  of what a deciding half holds ("everything the majority has seen").
- A conditional that fails to reach a deciding half must leave nothing behind. If
  members held its write on judging it, a refused write would still be at some of them
  and would spread by ordinary exchange.

So it is a round of the engine for the key, two steps:

1. Ask. Each member of the space's set, in the open formation and inside the fence,
   promises the round's number for the key and answers with the entry it holds (every
   sibling or the tombstone) and any conditional write it accepted and has not seen
   finished.
2. With a deciding half's answers the caller's node finishes an unfinished write first,
   if one shows. Then it merges the entries and judges the condition. Failed: the call
   is refused with the merged value as evidence. Passed: the write is offered under the
   same number; a member accepts unless it has promised a higher one. Accepted by a
   deciding half, the write is decided and each member applies it as an ordinary merged
   write, which then spreads to the other holders by ordinary exchange.

- Two conflicting conditionals cannot both pass: the later number refuses the earlier
  at the member they share, and the later asker sees the earlier write.
- The majority read is step 1 and the finishing of what is unfinished, with no write.
  So yes: the write's own change shows to the next such read and to the next
  conditional. A plain local read elsewhere shows it when it has merged.
- A plain change is never held up by this and is not ordered against it. In a keep-both
  space it shows as a sibling beside the conditional write and is reported. In a
  later-write-wins space the conditional write's stamp is above every stamp the
  majority held, and a cut-off change with a later stamp still wins when it arrives:
  the promise is exactly "as far as a majority had seen".
- A cut-off node refuses this one call with `no_majority`, naming the set.
- Replaces "the ballot is kept for a space" in B1. The promised number and an
  unfinished write live in the key's own entry, only for keys that have taken such a
  call, and go when the entry goes. No growth without removal.
- Needed in 4.7 (as B1): a merged space that takes these calls has a set and formations;
  a new member or a new incarnation does not answer step 1 until it has `arrived`
  (merged from a deciding half of the formation before), or a decided conditional
  write could be forgotten.
- Mimir's key that "turns decided" is not this: it is the key moved from a merged space
  to a decided one, the commit over both kinds already agreed.

##### J2. The join act and what surrounds it

All four are Dagda's; Dannan supplies the merge event (merge id, both line ids, which
stays). What a host calls (names are proposals):

- At open, a space says `at_line_merge`: `join` (merged spaces only) or `keep_apart`
  (the only choice for a decided space). This is B8's change. `options_differ` covers
  two sides that said different things.
- `open(domain, name, ...)` answers with the space's identity. `open_identity(identity)`
  opens exactly that space whatever its name now means, and answers "ended" for one
  that has ended.
- `namesakes(merge id)` lists, for a domain: the name, the staying identity, the
  yielding identity, each one's kind, and the state (apart, joining, joined here,
  joined at every member).
- `join(from identity, into identity)` is a decided act of the staying line, for merged
  spaces: `from`'s entries merge into `into` by `into`'s rule, writers kept. A delete
  on one side covers only what that side had seen, so the other side's value stands.
  For spaces that said `join` Dagda asks it itself at the merge event.
- A decided space is never joined. It is handed over (J3).
- Events: `join_complete_here(from, into)`, and `joined_everywhere(from, into)` when
  every holder has it or was retired; only then is `from` ended.
- The rule that answers Louhi: on a node, a name changes meaning only at
  `join_complete_here`, when this node holds `into` with its own `from` merged in.
  Until then the name opens what it opened before on this node. For `keep_apart` there
  is no such moment that is safe to choose for the host: the name keeps opening the
  node's own (yielding) space until the host has handed over and ended it; a host that
  wants the staying side's sooner opens it by identity.

##### J3. The hand-over and "settled"

Agreed, with these points.

- Reading is Dagda's: `read_handover(identity)` walks a whole space and gives for each
  key, keys held on one side only included: after a merge of lines, the yielding
  side's value and the staying side's; after a fork, the value at the fork, this
  side's now and the other side's now. It is a read of pinned versions, so it does not
  move while the host works.
- Each fork value is marked `decided` or `not known to be decided`. With rounds by the
  key the entry holds the newest write known decided and at most one accepted write
  above it; the mark is read from that. Agreed that the kept state must say it.
- `settled(system, line)` in the list, one for a system and a line: agreed; it is
  bounded by systems and lines. Dagda's own `settled` means every set of the yielding
  line's spaces has moved and every namesake pair is joined everywhere, handed over
  and ended, or said by its host to be kept apart for good. A host on Dagda settles a
  space with Dagda; Dagda does not wait for a host's `settled` in the list to know it.
- The pinned values keep everything they name from cleanup, so the operator's act that
  ends the wait must also be able to end the pins (my point 6 above).

##### J4. One decided commit over two decided spaces, one from each line, during a merge

Holds, on three conditions the engine must meet. It is the same shape as ending a
space (one change over two sets, a deciding half of each).

- A round over two sets must not assume one list: each set is counted under its own
  line's list, formation and fence until the yielding one has moved.
- The node that asks need not be a member of both sets (there may be none that is). A
  node outside a set may ask it for a round.
- If either set moves formation during the round, the round fails whole and is asked
  again; nothing is half applied.

##### J5. Rounds by the key (Ath)

Holds, and replaces my "unit of a round" question and the wording of B4. Membership is
by the space, one formation; a round is by the key. What is decided is then the key's
entry, not the space's head. The head of a decided space is what it is in a merged
one: the digest holders compare to catch up. Unrelated keys do not wait for each other,
and each Ath lock stays its own register and its own round.

- B4 restated: before a member accepts a key's value it must hold what the value names
  (the value itself, or the objects it points to).
- One commit over several keys is one offer that a member accepts for all its keys or
  none, in one space or two. The engine has to state this round and how an unfinished
  one is finished by another node; it is the hardest piece and the one Epona's J4 and
  the ending of a space both rest on.
- A strict list of a range is a majority read of every key in the range and of the
  range's absence elsewhere: a deciding half's digests for the range, compared. It
  costs with the range, and says so.

##### J6. Found-over: the kind and rule of spaces that exist already

Agreed that the founding names them, and it is safe because the founding is one act
with every node stopped: the kind and rule of each existing space go into the
`founded` record, so every node, and any node that comes later, takes the same from
the chain. A space not named becomes decided (round seventeen). A node whose host
build does not know a named rule is refused with `capability_missing`. What a released
space can become depends on what it is:

- A released register space (later write wins) is merged already and stays so; its
  entries are not stamped again.
- The same space named keep-both: a released entry has a stamp and a node and no
  writer and number. Each is given a mark derived from its own stamp and node, the
  same at every holder, in a class of its own. Among marks of that class the greater
  stamp and node replaces the lesser, which is what the released rule did, so holders
  that differed at the founding settle as they would have and no false sibling
  appears. Writes after the founding carry real marks and cover what they saw.
  Released tombstones go the same way and keep their age. Safe: for released data the
  outcome is the released outcome.
- A released head with no merge (one head a holder, changed by version) holds no keys
  Dagda can read. It cannot be named keep-both. It becomes decided (first value by the
  rule in point 7 above), or merged by the host's own merge code, which Dagda cannot
  check is safe (same result in any order, any number of times): the host states it,
  and it needs that code at every holder. A host that wants registers instead moves
  the content itself after the founding, by a hand-over into a new space.

##### Dannan's two other changes

- Administrators and sign-in as "each host's own data, of the kind the host states":
  holds; nothing of Dagda's depends on which.
- No lease in a set re-formed without the old formation's consent until the guard and
  the longest lease term have passed: holds for Dagda's leases, if the longest term is
  an option of the lease's space fixed at open (so `options_differ` covers it); a term
  each caller chooses has no longest.

#### Round twenty-four (2026-12-26): clusters do not merge; read against this half

The maintainer's answers: "No merging" (a node may join only if it is new or was once of
this cluster; a node founded elsewhere is refused by name), and "It never founds, and we
eliminate the 'may found' flag." No objection. Nothing here is built or run.

##### What falls away in this half

- J2 whole (`at_line_merge`, `namesakes`, `join(from, into)`, `open_identity`,
  `join_complete_here`, `joined_everywhere`), J4 as a commit across two lines (one offer
  over two sets inside one cluster stays, under J5), B8, `settled` for a merge of lines,
  the copy of a yielder's spaces held by all to a staying line, and point 6 of my check
  of section 11.
- In the earlier sections: "two clusters meeting" under the delete rule and under
  `caught_up`; "began a merge of two clusters" among the events that lose `arrived`
  (it becomes "rejoined after a fork"); the name kept by the staying side and the
  yielder's space under a marked name; the yielder's identity kept on record; the
  provisional identity of a first write after a fork and "a name first written after
  the fork on each side is two spaces" (replaced below); the join act in what Dagda
  is to build.
- S14 (stood down, yielding) stays for the losing side of a fork only.

##### One identity across a fork (Dannan's proposal)

Holds for merged spaces and is simpler than what I had: a fork is a long cut-off, a
name is not a created thing (round twenty), and what a host creates carries its own
random identity. A merged space of one name is one space on both sides, made before or
after the fork, and merges when the sides meet, with the late rule. For a decided space
the winner's stands and the loser's is handed over (J3). Two conditions:

- R24-1, ended counts. An end is a decided act, so on the losing side it is handed
  over, not applied: the winner's side may hold writes the ender never saw. And a count
  raised on a side while the fork is open must not equal a count raised on the other,
  or two unrelated spaces share one identity (side A ends the name and makes it again;
  side B does the same later). So a count raised during an open fork carries the fork's
  mark of the side that raised it. An unchanged count is the one identity on both
  sides. An end on the winning side applies to the loser at the meeting, and the
  loser's writes to that space since the fork are late data, handed to the host.
- R24-2, what waits for "every member answered or was retired". A force retire is made
  without a majority. If it counts as a retire for cleanup, a forced side can collect
  an object whose only references lie in spaces held wholly on the other side, and
  drop tombstones, finished writers' marks and records of ends that the other side has
  not merged; if that side then stands, or the other side's references return, the
  data is gone or returns from the dead. Change: on a forced side, a member retired by
  force does not count as retired for any of these until the fork is closed, by the
  sides meeting or by the operator's act that says the others are gone for good (the
  same act that ends the pins). The side that kept a majority retires the others in
  the ordinary way and their return is a late return, as now.

##### What else changes

- R24-3, the cluster's id in a space's identity. With no merging, no two clusters ever
  exchange a space, so the cluster's id need not be in each space's id on disk or on
  the wire. Proposal: a space belongs to its cluster by its store being bound to the
  founding once (the held mark and its stamp), and a session between nodes states the
  founding once; the id of a space with count nought is then the released id, byte for
  byte. Two gains. Found-over renames nothing and moves no tags: released heads are
  not touched at all, and the proof on a copy is that nothing changed. And a node with
  peers configured that has reached none (it never founds, by this round) must still
  accept merged writes (rules 2 and 3); it does not know the founding yet, and with the
  founding in each space's id its store would have to be moved at its first join. What
  is given up: a head file copied by hand between two clusters' stores under one key
  would open. A store bound to another founding is refused whole, with the reason
  Dannan names for "founded elsewhere". Round eighteen's words ("the cluster's
  identity, its domain, its name and a count") hold in meaning; say if you read them
  as fixing the bytes.
- R24-4, "new". A node that waited with peers configured and took merged writes holds
  data and has never founded and never been a member. "New" must mean that, not
  "empty", or rule 3 fails at a first start. Its merged data merges at the join; it
  holds nothing decided, since decided calls there answer `waiting_for_peers`.
- R24-5, numbers across a fork. "Lines crossed" in the formation number has no merge
  to count now, but a fork still needs it: both sides re-form and advance the
  placement version alone, so (0, v+1) can be made on each side with different
  members, and two leases would carry one number. Needed: numbers made on the two
  sides of an open fork are never equal, and every number made after the sides meet is
  above both. The same for the placement version my repair record cites: it must name
  the list record, not a bare count, and at the meeting every member's record counts
  as not complete until written again.
- A kind or options stated differently on the two sides for a name first opened after
  the fork is round seventeen's case (`options_differ`); nothing new.
- Unchanged: J1, J3 for forks, J5, J6, B1 to B7, the ends of spaces in a decided space
  of Dagda's, late returns judged from what each holder last merged, keep-both for
  what must be kept both ways, a restored or returning node (it was once of this
  cluster).

#### Rounds twenty-five and twenty-six (2026-12-26), and "bound once" ruled

Relayed by Dannan. Nothing here is built or run.

- R24-3 ruled as proposed: "Bound once". A store is bound to its founding once, a session
  states the founding once, a space's id is its domain, name and count, and with the
  count nought it is the released id byte for byte. Given up: one head file copied by
  hand between stores under one key opens. So found-over (D16) renames nothing and moves
  no tags; that part of this half and of what Dagda is to build is deleted.
- R24-4 taken: "new" means never founded and never a member, not empty.
- Round twenty-five: "No, we need to keep per-set voting." J1, J5, J6 and B1 to B7 stand.
- Round twenty-six: (1) no forks, a force is founding over: the forced nodes become a
  new founding from their stores, record 1 carries the old member list; a returning old
  node that cannot decide joins by itself as a former member, its merged data late
  data, its decided values handed to the host; two sides that can both decide refuse
  each other by name and the operator rejoins nodes. (2) An explicit "found here" act;
  an unfounded node waits whatever its configuration. (3) A hold names what it protects
  (B2 as proposed). (4) Bound once.

Dagda: no objection to rounds twenty-five and twenty-six. R24-1 and R24-5 as written
lose their subject. What is left of them, and what the former-member join needs:

- R26-1, the one place one identity fails: a count raised after the force. Ids carry no
  founding, so if the old founding ends a name and makes it again (count 1) and the new
  founding does the same, the returning node brings a space with the new founding's
  bytes that is no relation of it, and it would merge. The store's binding says which
  founding the node was of, not when a count was raised. Change: a count above nought
  carries the founding it was raised under. Count nought stays the released bytes.
  Then: what the node brings under an id the new founding holds live is the same space
  (late rule for merged, hand-over for decided); under an id the new founding has ended,
  it is late data for an ended space; under a count raised in the old founding, it is a
  space the new founding never had, handed to the host whole. An end decided in the old
  founding after the force is handed over with it, not applied.
- R26-2, a question on the form R24-2 was accepted in. As relayed it names deletion
  marks, finished writers' marks and records of ends. My R24-2 had a fourth and it is
  the one that loses data: objects that existed at the founding are not collected on the
  new founding while an old member in record 1 has neither rejoined nor been declared
  gone. Without it the new founding collects an object whose only references lie in
  spaces held wholly by old nodes, and what a returning node brings names data that is
  gone. Objects written after the founding are collected as ordinary.
- R26-3, Dagda's to carry at a former-member join. The node's old spaces are not served
  as the new founding's. At the rebind they are set aside as brought data, kept by the
  old founding and the space's id (the one place the old founding's id is needed), and
  the node arrives in each space from the new founding's holders as a new seat: new
  writer ids, leases void, its repair record not complete, the engine's kept state for
  its old sets dropped once its decided values are in the hand-over. The rebind resumes
  after a stop part way. `read_handover` gives, for each key: the new founding's value
  as founded, its value now, and what the node brought, marked decided or not known to
  be decided. The pins and the brought data end when the host has answered each item,
  or by the operator's act.
- R26-4, a remark, not an objection. With the marks of R24-2 kept against it, a
  returning node's merged data could merge by rule with nothing coming back from the
  dead. Ruled as late data it is safe too, and hands hosts more to answer.
- R26-5, for Dannan to state. A second force makes a founding from a founding: a node
  of the first that returns to the third is a former member of an ancestor, so record 1
  must reach back, and the keeps of R24-2 are against every ancestor's members not yet
  rejoined or declared gone. A lease number is bound to its founding; a token a host
  hands to an outside resource needs an order across a force, so it leads with the
  founding's generation (the old one's plus one) and carries the founding's id. Two
  foundings forced from one are of one generation and are not ordered: that is said in
  the token, and no claim of one holder is made across a force.
- The "found here" act: before it, decided calls answer `not_founded`. "Merged data
  needs no founding" is still proposed; bound once makes it possible (the store binds
  at the act or at the join) and rules 2 and 3 ask for it.
- A hold names spaces on Dagda; the member keeps its seat in those sets only.

#### Round twenty-seven (2026-12-26), and "when a member last merged"

Relayed by Dannan. Nothing here is built or run. Dagda: no objection to 27.1 to 27.4.

##### 27.1, "Collect after a time limit" (my R26-2, ruled the other way)

Objects that existed at a founding-again are kept for a settable time after it, then
collected as usual; a former member returning later may bring references to objects
that are gone, and they go to its host as late data. Mine to state:

- Where the time is kept: in the act and as a setting in the list, one for the
  founding, as Dannan has it. Not by the space: objects belong to a domain, not a
  space, and one object may be named from several. It is counted from the founding
  record's time by the cluster's time. It ends early, at once, when every old member
  in record 1 has rejoined or been declared gone. Nought is allowed and means collect
  as usual from the start; no value is refused.
- Default: 30 days, proposed, the figure the maintainer's to change. The reason for a
  long one: only objects from before the founding are kept, so the cost can never pass
  what the stores held at the founding; and a force follows the loss of more than half,
  which may take an operator weeks to mend.
- What it needs of a node: to tell an object it held at the rebind from one written
  after. Not read: whether today's ledger keeps a time of arrival for each object.
- The mark in `read_handover`. Each brought item that names objects carries one of
  three: `held` (the new founding holds what it names); `brought` (only the returning
  node's own store holds it: objects are sealed by domain and object id with no
  founding in the seal, so its copies are good; putting the item puts the object back,
  at one copy until repair); `named_and_gone` (no member and not the brought store: the
  existing reason, final). So the brought store's objects are part of the hand-over and
  are kept on the returning node until the host has answered or the operator ends it.
  The loss is then only objects whose every copy lay on forced nodes and was collected.

##### 27.2, an unfounded node

A node with stores from before, awaiting found-over, serves merged reads and writes
from them and refuses decided operations with `not_founded`; a new node with no store
serves nothing and takes no write until founded or joined. No objection. R24-4 loses
most of its subject: a new node never has merged data to bring. What follows for Dagda,
to be stated in 4.11:

- On such a node, from its first start on the new build until the act: leases are
  refused, and so are writes to a released space with no merge (it becomes decided at
  the founding and its kind is not known before). Hosts that lean on either stop
  writing on that node for that gap. The upgrade order that makes the gap nothing is
  the one round fourteen gives: every node stops once, the new build goes on all, the
  act is run, they start.
- Does an unfounded node exchange with its peers, or serve from its stores alone?
  Recommended: alone. A write is kept here at one copy and the evidence says so. That
  keeps the released wire and membership by hearing out of the new build. The cost: a
  node of the old build beside it sees it as down.
- A store from before on a node that record 1 of the found-over names, absent at the
  act: it binds at its join and brings what it holds as late data (point 7 of my check
  of draft 3). On a node record 1 does not name it is refused whole.

##### 27.3 and 27.4

A memory-only kind founding by a flag on its start command with no peers configured;
and a returning node that could decide alone but durably knows it decided nothing
since: no objection, nothing new for Dagda.

##### "When a member last merged": no, as written; it is not a time and not in the list

Draft 4 has Dagda keep a key for each member, incarnation and space in the repair
record's space, written at each merge. Three faults: it is members times spaces keys
(hosts make a space for each thing); it changes at the pace of merges, which is the
pace of data; and merging that space is itself a merge to record. And the late
judgement does not need a time:

- Each space carries what has been dropped from it: for each writer, the highest
  number whose tombstone or mark was dropped. It changes only when something is
  dropped (by age), merges as the greater, and is bounded by writers.
- A returning member carries what it has merged, by writer: its own summary, from its
  own head.
- It is late for that space exactly when its summary does not cover what was dropped.
  Then what it holds that the others also hold stands, and everything else it holds
  for that space is late data. If its summary covers what was dropped, it merges by
  rule however long it was away.

So nothing is kept in the list or in the record space, the list's `silent`, `returned`
and `retired` records are not bounds for it, and it is no choice for the maintainer:
it is Dagda's to carry inside the space. It rests on a writer and number on every
register in every form, which the delete rule already asks. A member whose stores are
lost brings nothing to judge.

`arrived`, `caught_up`, `may_decide` and the "arriving" answer restored in the contract:
agreed. For a merged space that takes round twenty-two's calls, `arrived` is "merged
from a deciding half of the formation before" (J1).

##### Correction to 27.2's third point (2026-12-26, Dannan asked)

"Binds at its join and brings what it holds as late data" said too much. A node that
record 1 of the found-over names, absent at the act, comes back as a member; its store
binds at the join; and:

- A merged space with a merge rule merges ordinarily, by its rule.
- A space that had no merge rule and became decided at the founding: if the node's head
  is the first value or one the first value descends from, nothing is handed over; any
  other head goes to the host as late data.
- Whatever the late judgement finds late, and only that. For released data the summary
  is coarse: a released entry has a stamp and a node, and holding a node's stamp does
  not show that every earlier one was merged. So: while nothing of the released class
  has been dropped from a space since the founding, the node merges whole; once
  something has, what the node holds that no other holder holds is late data.
- In every case, what it holds that equals what the cluster holds stands and is never
  handed over.

#### Round twenty-seven's addendum from the hosts (2026-12-26): two joins

Nothing here is built or run.

##### The merge rule named at open on a waiting node

Dannan's 4.4: "The merge rule that counts is the one the new build names when it opens
the space on the waiting node; it is recorded in the store then, and the found-over
takes the same." Right for this half; a released store records no kind or rule, they
are in the host's code. (Read at 0.8.6 for the head files and the register record;
not read for every file of a store.) With these, which are Dagda's to carry:

- Recorded once on a node, at the first open that names a kind. A later open on that
  node naming another is refused `options_differ`. `no_merge_given` only where an open
  names no kind.
- Each waiting node records alone. The found-over reads the records and does not ask
  again: for a space, every node's record must agree, or the act refuses, naming the
  space and the nodes that differ, before it changes anything. A node absent at the
  act that recorded another rule meets `options_differ` at its join, and the
  founding's stands (round seventeen).
- J6 stays for what was never opened on the new build before the act: the host names
  it at the act, else it becomes decided. This catches a host that opens a space for
  each thing on demand: a space nobody touched in the gap would become decided
  unasked. So the act also takes, for a domain, one kind and rule for every existing
  space of that domain, with exceptions by name. A domain with nothing said stays
  round seventeen's case.
- A consequence to state in the upgrade: a write taken on the new build is written in
  the new record (a writer and number on every register), so after its first write on
  the new build a store is not read by the old build.

##### The 27.4 mark: "known durably held by more than half of its set"

One thing is needed beyond the engine's acknowledgements. A member that was away
receives decided entries by Dagda's exchange (it compares digests and fetches), not by
the engine's offer, so the engine sees no acknowledgement for them. Dagda gives it:
"this member durably holds everything decided in this set up to here", by the set, sent
when the member's store has written the entries and holds what their values name
(B4). The node that decided alone counts that. It is by the set, not by the decision:
the node keeps, with the set's state in Dagda's store, the point of its last decision
made while the mark was set, and the mark of the node is "any set so flagged". With a
space for each thing the flags are many and each goes when its set is acknowledged.
An accept's own acknowledgement is likewise sent only after the store has written the
entry and holds what it names.

## Draft 4b (2026-12-26): a space's settings change as a list record

Dannan's file `build/cluster-design-draft4b-2026-12-26.md`; read for this change (4.1's
record table, 4.7 "The first formation", 4.6's lease rule), not whole. Nothing here is
built or run.

The change: a space's settings after birth (replica count, spread, capabilities needed)
change by a list record, `space_settings`, carrying the space's identity, the settings
and their count; the formation number is (generation, the list version the set is
placed at), the newer of the placement version and the space's newest `space_settings`
record. Birth, count and end stay in the directory entry.

- Dagda can live with it. A settings change is an act of an operator or a host's own
  decision, not a data path; it needs a majority either way; and nothing in this half
  reads a settings version from a directory entry (none was defined here: options are
  compared at open, `options_differ`).
- S1, growth with no removal. A host with a space for each thing that changes a policy
  ("three copies, not two") makes one list record a space, and each stays in the chain
  after its space has ended. Two changes: a record may name a domain, and then sets the
  settings of every space of that domain that has no record of its own (one record for
  a policy); and a record for a space that has ended has no effect and goes whenever
  the chain is folded. If the chain is never folded, say so, and the first of the two
  is then needed, not only wanted.
- S2, the repair record. It cites the placement version, which a `space_settings`
  record does not move. That is right only if the placing of OBJECTS reads nothing
  from a space's settings. Objects belong to a domain. So: the settings objects are
  placed by are the domain's; a change of them is a list record that moves the version
  objects of that domain are placed at; and my record cites that version (the newer of
  the placement version and the domain's newest such record). Not read: whether
  today's code lets a single put or a space carry its own copy count for objects.
- A merged space that takes no decided calls has no directory entry; its count of
  settings is then read from the chain alone (nought at birth), which the record's
  rule already allows.

Also read, nothing wrong: the lease wait (F + term) x fast rate / slow rate at each
member of a formation opened without consent, where term is the longest the space
allows, an option fixed at open (as this half asked); a term counted on the holder's
clock from its request; `change_pending`; the held mark carrying the system
incarnation; a directory set re-formed with a reported loss; the late-arriving named
node; the engine clearing the 27.4 flag for sets a host keeps in it directly.

## The one check of section 10, draft 4c (2026-12-26)

Dannan's `build/cluster-design-draft4c-2026-12-26.md`: section 10 read whole; the six
new items judged from Dannan's statement of them, their sections not read. Nothing here
is built or run. Round twenty-eight (relayed): the late judgement is Dagda's by the
space; 30 days kept after a founding again; a hold moves a set only where nothing is
lost; no exception for a set of one member. No objection.

Section 10: every line holds against this half, with three conditions.

- C1. The repair record's space is "held by all who store". It is written by members
  that store, and read by any node that answers an object read, so it is held by every
  member that runs Dagda for the domain.
- C2. Two calls across the boundary are not listed as joins and should be: the owner's
  check run at a member before it accepts (B4), and Dagda's telling "this member
  durably holds everything decided in this set up to here" (the 27.4 flag).
- C3. S1 as taken: accepted. The chain is folded only by a founding again, so entries
  stay until then; with one record for many spaces or a domain, the growth is by acts,
  not by data.

The six new items:

1. A change over several keys of one set, accepted at all its keys in one durable
   write or none, with a "whole" mark and a reader settling an unmarked offer: yes.
   One durable write is one change of the space's head, which Dagda has. It holds
   within one space only; two spaces at one member have two heads and no one write,
   which `change_pending` covers.
2. The opening as one act: yes, on a condition. A member far behind differs in many
   registers, so the values travel by Dagda's exchange and the "opened" mark names the
   level (the digest) and the stamp floor; a member acknowledges only when it holds
   what the digest names. Values inside the mark only when they are few.
3. The loss mark in a name's count at birth: yes for decided spaces. A merged space's
   id must never depend on the directory, or a cut-off node cannot make a plain write
   to it; so for a merged space that takes decided calls the loss mark belongs to its
   directory entry and its set, not to its id.
4. The lease wait in the set's state, noted durably when waited out: yes. A lease call
   refused `lease_wait` says how long is left (no call waits without a deadline).
5. The hand-over: yes to original stamps, a removal handed over as a removal, merged
   writes taken between foundings and handed over as late data, and the same keep for
   a retired member's late data, out-of-clock writes and differing-options writes
   (already this half's). One condition: protection ending "only at the host's explicit
   answer" needs the operator's act as its other end, as ruled ("the host answers, else
   an operator"); a host that never answers would otherwise keep data for ever.
6. The durable bit, and a set's flag going when more than half of the set as it stood
   hold every register decided on exactly half: yes; Dagda's telling by the set gives
   exactly that.

## Before draft 4d (2026-12-26): domains at run time; several keys, rewritten

Dannan's working copy `build/cluster-design-draft4-wip.md`, 4.1 (the `domain` record)
and 4.7 ("A change over several keys of one set") read; the rest not. Dagda's code read
on the main checkout (feature/register-gc 30e744945): `dagda/context.h` 290-298,
`dagda/store/distributed_store.h` 177-205 and 284-295, `dagda/heads/space.h` 56-68,
`dagda/domain/domain.h`. Nothing built or run.

### 1. Domains made while the cluster runs: yes, with five conditions

What the code does today (read): a store is opened with ONE domain, with the node-local
one beside it (`DistributedStoreOptions::domain`; `Context::Domains::list()` "today the
one it was opened with"). The copy count for objects is one figure for the store
(`replication = 3`); a write names no count (`WriteOptions` has the acknowledgement
level only); a space's `replicas: N` policy is refused at open. A catalogue of domains
was always in the plan and is not built. So many domains a node is not something the
released store takes; it is Dagda's to build, and it is the design's direction, not a
reshaping.

Why domains and not volumes inside one domain: a domain is already the unit of key, of
scope and of collection. A volume that ends as a domain ends whole: the record says so,
each member drops its objects and its key when it reads the record, and no walk of
references is needed. The other way would put a second such boundary inside the first.

- D1. Growth. A host that makes and ends volumes as ordinary work adds two list
  records a volume, kept until a founding again. That is growth with no removal. A
  `domain` and its `domain_ended` must both go from what a node keeps and a joiner
  reads once every member has read the end or was retired. If the chain cannot drop
  them, a domain's birth belongs where a space's does: a decided, unchanging entry in a
  catalogue of the system's own (one root directory in the list), and a member with no
  entry opens nothing of the domain.
- D2. A `domain` record moves no placement version and restarts no repair.
- D3. Cut off. The domain's record-to-be (identity, table size, counts, object
  settings) is fixed by its maker and travels as merged data; peers in reach take the
  domain's objects and merged writes and place by it, so a cut-off side of four gives
  it copies on four, not one. The decided record is the maker's, unchanged; the
  identity is random, so there is nothing to judge. Ending is decided, as a space's is
  (R18); a domain told to no peer may be dropped by its maker.
- D4. Kinds of object with different counts are ONE domain with a small fixed set of
  object classes named at its birth, each with its count and spread; a write and a
  reference name the class; a class's settings change by `space_settings` naming the
  domain and class. Not two domains: a value in one that names objects in the other
  would make a holder in one domain keep objects alive in another, which collection
  does not do and should not. This changes Dagda's contract and is general (any host
  with bulk and metadata); it goes to the maintainer as a choice, through Dannan.
- D5. Cost. Built so that a domain costs a node a key, an entry and the roots of its
  ledgers: no file, thread, pool or timer of its own; repair and collection walk
  domains under the one background share. Sized for thousands a node; not measured.
  Asked of the engine: a set with no round in progress costs no message and no timer,
  and a domain's directory table may be of size one. The repair record becomes one key
  for each member and incarnation, carrying the version it is complete for and the
  domains that are exceptions, not one key for each member and domain.

### 2. Several keys, rewritten: yes to (a) to (d), with four conditions

Each of (a), (b), (c) is one change of the space's head, which Dagda has.

- K1 (a). A value kept beneath an offer is a holder: what it names is kept from
  collection until the offer is whole or let go.
- K2 (b). The exchange brings an offer whole: the receiver sets entries aside and
  applies them in one head change when it holds every key the offer's record names; it
  fetches by that list, not by the order the comparison finds them. The owner's check
  (B4) is given the whole offer, once.
- K3. A local read at a key that holds an offer not yet whole answers the value kept
  beneath, marked `behind`; a watch fires when the offer is whole, never at an accept
  that may be put back. The store has both values, so it need not show one that may
  never have been.
- K4 (d). "Levelled by a seed" is brought equal to a named digest by Dagda's exchange,
  only what differs travelling, applied as one head change; it never lowers a promise
  the member made in this formation; the member's refusal while behind has a reason
  (`not_caught_up`), and the set goes on deciding without it.

### Also

- Louhi's "an open that never makes": yes. For a decided space, and a merged space
  with a directory entry, the answer "never born" or "ended" is the directory's. For a
  merged space with no entry a node can say only "not held here", never "does not
  exist": a cut-off node cannot know.
- The opening: a member holds the "opened" mark only when equal to the level, merged
  data merged and never replaced: yes. A register removed there lets go what it named
  by the ordinary rule.

## Draft 4d (2026-12-26): the check of section 10 and of 4.7's several keys

Dannan's `build/cluster-design-draft4d-2026-12-26.md`: section 10 whole, 4.7 "A change
over several keys of one set" whole with its reason, and 4.1's text on domains, the
catalogue and object classes. The third safety review itself (N1 to N22) not read; its
items taken from Dannan's statement and from 4.7 as written. Nothing built or run.

No objection. Section 10 carries C1, C2, D5's repair record, the one head change and
the open that never makes as given; 4.1 carries D1 to D5; 4.7 carries K1 to K4. N16,
N17 and N18 need nothing of this half beyond what an entry already holds (one value
beneath a key at most).

Four readings, each a condition if it is not what the text means:

- R1 (N19). "A member behind the cap answers nothing in the set but a close" is said of
  the round's messages. A local read of a decided value it holds still answers, marked
  `behind`, as on any member that is behind.
- R2 (N20). A learning is not an accept, but (i) where it lands on a key holding
  another offer not yet whole, that offer is put back at its other keys in the same
  change of the head, as in the rule for an accept, or the member would hold it at
  some of its keys only; and (ii) at a learning the owner's check is told and not
  asked: a decided value cannot be refused by a member that learns it late, which
  takes it and fetches what it names afterwards. A check that could refuse there
  would leave a member never able to catch up.
- R3 (N21, N22). The summary covers each register as stored, the mark's ballot being
  applied when a register is read; over the ballot as read, every opening would
  rewrite the whole tree. It leaves out what is a member's own (its promises, the wait
  it has noted). So it is a second digest beside the space's head, which covers all
  that is stored; Dagda keeps both in the one tree.
- R4 (4.1). A retired or former member that returns with data of a domain whose entry
  has gone cannot tell "ended" from "made cut off and never decided"; either way the
  data is handed to the host as late data, said to have no entry, never dropped
  unasked.

## Before draft 4e (2026-12-26): six joins from the hosts' answers on 4d

Round twenty-nine (relayed): "Classes in one domain (Recommended)" and, on rule 2 and the
two stops, "Accept both (Recommended)". R1 to R4 taken as written. Read: the working
copy's 4.1 (domains, classes) and 4.7's new bullets; in Dagda's code
`dagda/store/distributed_store.h` 482-501 and 512-521. Nothing built or run.

1. Ending a domain: the judgement is right; two changes.
   - What the end carries. Lateness is judged as at a space's end: by writer, the
     highest number the ender had merged, for each space of the domain. That is too
     much for a catalogue entry where spaces are many, so the end entry carries the
     digest of an end summary (space, writer, number), and the summary is an object
     the entry names: by the owner's check (B4) a deciding half of the catalogue set
     holds it before the end is decided, and every member keeps it, numbers only,
     until the entry goes. An object is unseen when a late write names it, or when it
     was put on this member and nothing the summary covers names it.
   - "The rest it drops at once" is wrong, and the fault was in Dagda's own words. A
     late write may name objects the cluster had seen (a file changed while cut off
     still names its old extents); dropped at once elsewhere, the host is handed a
     write whose objects are gone. Round sixteen already rules it: cleanup when every
     member answered or was retired. So: from the end the domain takes nothing and
     answers nothing; each member answers once for the domain, "nothing late" or
     "late, and these objects are named"; the domain's objects and key go when every
     member has read the end or was retired, the moment the entry goes, save what
     late data names, kept until the host answers or an operator ends it. Still no
     walk of references on a member with nothing late. A retired member that returns
     later gets `named_and_gone`, as ruled.
2. Object classes. C1 (a class carries the capability its holders need): as written;
   today's placement already passes over nodes without the extents advert. C2: from
   the store first. A released store keeps two kinds apart, DATA objects in the DATA
   pool and CONTROL objects offered to every node, and an object's kind is read from
   where it lies; the founding names the class each of the two becomes for a domain.
   A finer split is the host's naming, and until named an object stays in the class
   the act gave it. "Unknown class" is then only an object neither rule reaches: kept
   as written. An id written under two classes is held for each; the proof counts by
   class. Read in the header's contract, not in the disk format.
3. A decided removal's record, and one count floor a set: no clash with the delete
   design (a merged tombstone carries writer and number and goes by its own rule; a
   removal's record carries ballot and count; a key may hold both). Nothing per key on
   the wire or on disk. Three conditions: (i) the telling is equality over a part of
   the tree that HOLDS the record; "nothing at the key and a floor at or above its
   count" is not a telling, since such a member may never have learnt the removal and
   can still learn the old value from one that is behind; (ii) a member that holds
   nothing at the key takes the record when offered, again if need be; (iii) the
   floor lies beside the root, never inside the tree's nodes, or raising it rewrites
   every digest. A member keeps in memory, for each record not yet dropped, which
   members it has been equal with over it; a restart loses that and only delays the
   drop.
4. An offer in a merged space held out until whole: yes. The offer not yet whole lies
   in the decided part of the entry, outside the digest the merged exchange compares
   (the tree carries three: all that is stored, the merged data, the engine's
   summary). One condition: the offer carries the mark its result will bear as merged
   data (writer and number, or stamp), fixed by its proposer, so the result is one
   merged write at every member however it arrives, and never a sibling of itself.
5. A system's fixed domains in the list record, and the catalogue's wanted count of
   three: as written, save that a founding over old stores carries the identities the
   stores already have (the released domain's is a constant of the format), a random
   identity being drawn only for a domain made new; else the released space id does
   not stay byte for byte.
6. Read your own change: as written. The mark is applied before the answer and is
   durable with the next change of the head; the member tells no other it holds the
   offer whole before the mark is durable; after a crash between, the offer is not yet
   whole there, which is safe. A passed-on answer carrying the new counts: as written.

Owed by Dagda when the contract changes for object classes: tell every host,
Ilmarinen by name.

## Before draft 4e (2026-12-26): a brought domain decided by its host (Ath)

Dannan's text (4.1): a domain a returning node brings that the catalogue does not
know may be answered by the host with "decide this entry" (same identity and
settings, objects and merged data standing where they are, placed and repaired from
then), refused `domain_ended` where the catalogue still holds the end; until the host
answers, local reads and merged writes of that domain go on at that node as for a
former member holding stores. Reasoned from Dagda's half; nothing read anew, nothing
built or run.

It can be so, and the same identity is needed (the domain is in every object's AAD;
a new identity rewrites every object). Four conditions and one reading.

B1. No new path: it is the former-member join with brought data, for a whole domain.
    The decided entry names the bringer. `read_handover` (held, brought,
    `named_and_gone`) answers that domain's object reads until the bringer has told
    that its objects stand at their owners; until then every member's repair record
    carries the domain as an exception. Without it the owners by placement hold
    nothing yet and a read answers a false "not found" (T17's shape). The bringer
    out of reach meanwhile is `copies_unreachable`, never "not found".
B2. The entry carries the digest of a brought summary (space, writer, highest number
    the bringer held), an object the entry names, as an end carries its end summary.
    What arrives later from a writer of before the deciding and lies above the
    summary is late: handed to the host, never merged. Without it, when the brought
    domain is one that was ended and whose end has gone, a second retired member
    returning merges back, unasked, what the end deleted: the reborn spaces know only
    the bringer's frontier. Writers of after the deciding are new incarnations and
    are untouched.
B3. The catalogue answers "no entry", never "never made". Once the end has gone it
    cannot tell an ended domain from one it never knew, and it keeps nothing to tell
    them by (kept for ever is growth with no removal). So "decide this entry" may
    bring back an ended domain, with only what the bringer holds: an object its data
    names and it does not hold answers `named_and_gone`. That is the host's explicit
    act, in line with "never merged blind; the host decides"; with B2 nothing else
    returns unasked. For the maintainer's review beside the delete rule (Dannan's
    to list).
B4. Decided spaces of the brought domain do not stand where they are: a count above
    nought carries its founding and its set is gone. They open anew in the present
    formation, as at a founding over (J6, by the space's kind), what the bringer
    holds being the opening level, from one member and marked as possibly behind
    (27.4). Only objects and merged data stand, as Ath's words say.
Reading. While the host has not answered, a write of that domain is held at that
    node only and its evidence says one copy, here; a write that asks for more copies
    is refused by name. From the node's reading of an end the catalogue still holds,
    the domain takes nothing (item 1 above), with no wait.

## Draft 4e (2026-12-26): the check of Dagda's joins

Read in the fourth draft of the design (frozen,
2440 lines): 4.1 lines 466-570 (fixed domains, ending a domain, a brought domain, a
domain made cut off, object classes); 4.7 lines 1124-1154 (the summary), 1270-1322
(learning, read your own change, the cap), 1347-1380 (a merged space's offer, a
removal's record, the count floor); section 10's last bullet (2219-2225); section 11
items 41 to 44. Round thirty (relayed): "Host may decide it (Recommended)" on B3.
Nothing built or run.

No objection. The six answers and B1 to B4 stand in the text as given. Two sentences
offered and one list to fill, none of which holds the draft:

E1. The end summary, a gap in Dagda's own words. "The highest number the ender had
    merged" covers only the spaces the ender holds, and a set may be fewer than all
    members. As written a space outside the summary is "not covered", so every holder
    hands the whole space as late and keeps its objects: safe, but an ended domain
    then frees nothing until the host answers. Words: for a space of the domain the
    ender does not hold, the numbers are those of a member that holds it, asked
    before the end is offered; a space none of whose holders the ender reached is
    named in the summary as not covered, and only that space is handed whole.
E2. A reading on the count floor. It lies beside the summary's root and is part of
    the level a summary names; two members that exchange take the higher floor, so
    members with equal trees come to equal summaries. The telling over a part of the
    tree does not see the floor.
E3. Section 10's last bullet names four joins; the others checked are not in it:
    deciding a brought domain's entry (4.1; Ath), a founding over old stores keeping
    its domains' identities (4.1; Mimir), and the whole mark's durability at read
    your own change (4.7; Epona, Mimir).
