# Partition: who has a vote

2026-12-08, second version. Decided by the maintainer the same day (see "Decided"). Built in
a4ef1b9 for 0.15.0, steps 1 to 9.

The first version of this document said a draining node stops being present the moment it
announces the drain. That was wrong: it could give both sides of a split a majority (see "Why
the vote is given up first"). This version replaces it.

## What happened

a private project's trainer used `Nodes::partition()` to refuse a step on the minority side of a split.
build-3 ran alone for 5.5 hours and was refused the whole time. build-2 and build-4 had been
stopped on purpose, and both logged "health is draining" before they stopped. build-1 was
not running. There was no split, but build-3 read 1 of 4 reachable, a minority.

There is no minority without a split. The reading was wrong, not the user who acted on it.

## The model today

- `membership::read_partition` (dannan/membership/agreed_roster.cpp:23-35) gives a majority
  when the reachable count is more than half the agreed roster.
- The agreed roster (`AgreedRoster`, agreed_roster.h:51-58) gains a node when the node is seen
  to join. Only `retire()` or an identity reset removes it. Absence never removes it.
- Reachable means active: heard from within dead_after, directly or by gossip
  (`Node::partition_locked`, node.cpp:1310-1314).
- A drain reaches peers at once in the health advert (node.cpp:1826-1844), but the partition
  reading ignores it.

So the reading treats a node that left on purpose as if it were across a split.

## The model proposed

Two facts about each member, kept apart:

- **Reachable**: heard from within dead_after. A fact about the network.
- **Voting**: the member has not given up its vote. A fact about membership.

Together they give four states:

| State    | Reachable | Voting | Meaning                                              |
|----------|-----------|--------|------------------------------------------------------|
| Present  | yes       | yes    | an ordinary member                                   |
| Draining | yes       | no     | still running and answering, but it has said it goes |
| Departed | no        | no     | it said it was going, and it has gone                |
| Silent   | no        | yes    | gone without a word: a crash or a split              |

Only a silent member is evidence of a split. A crash and a split cannot be told apart from
inside, so a silent member keeps its vote and counts against the reading. That is the case P2
exists for. Draining and departed members are on no side.

The reading counts voting members only: a majority is more than half of the voting members
reachable, this node counted if it votes.

## Why the vote is given up first

Draining is not leaving. A draining node still runs and can return to ready without stopping.
If peers simply stopped counting it, this would follow:

- Five members. A, B and C announce a drain, and everyone hears it.
- A split then separates {A, B, C} from {D, E}, with A, B and C still running.
- D and E count 2 of 2. A, B and C count 3 of 5. Both sides read majority.

So a drain is a renunciation, and the order matters:

1. The draining node gives up its own vote first. From then on its own `partition()` never
   reads majority.
2. Only then does it announce the drain, and peers that hear it stop counting it.

A peer that missed the announcement still counts the node, which makes that peer more cautious,
never less. So the announcement needs no acknowledgement.

In the example, A, B and C read "leaving" and act for nobody, and D and E are the only voters.

## Getting the vote back is a join

A node regains its vote when it cancels its drain or starts again, and peers count it again when
they see that. During a split only one side sees it, so it can give both sides a majority:

- In the example above, A, B and C return to ready after the split. They count 3 of 5 again,
  while D and E still count 2 of 2.

This is the limit the maintainer accepted for joins on 2026-11-14, and the same rule covers it:
join nodes, and return nodes, to a whole cluster. The document does not try to close it.

## How a vote is said and heard (checked in the code, 2026-12-08)

- **The agreed roster is not gossiped.** Each node keeps its own, grown from the joins it sees
  (node.cpp:1256-1267) and seeded from the records it knows (node.cpp:669-676). `retire()` acts
  on the one node it is called on (node.cpp:273). So each node's view of the votes is its own.
- **The node record is gossiped**, and the newer record wins by the node's own `seen_unix_ms`
  (membership.h:102-106, node_record.h:66-79). That is the ordering: a vote is said in the
  node's own record, so a late "leaving" after a return is already dropped. No new counter.
- **The health advert cannot carry it.** Health is the worst of the drain and every check, so a
  node that is draining and not_ready advertises not_ready, and the drain is hidden
  (readiness.h:74-79). The vote gets its own advert, `dannan.leaving`: one byte, absent while
  the node votes, so a voting node's record is unchanged.
- **What gives up the vote** is the operator's drain, `Readiness::drain(true)`
  (readiness.h:157-161), whatever the node's other checks say. `drain(false)` takes it back.
- **A start is a return.** The drain is not persisted, so a node that starts always votes, and
  its first record is newer than its last and carries no advert.
- **A new node** seeds its roster from the records it is given, each with its advert, so it
  learns who is leaving the same way.
- **The helper already drains on a stop signal** (node_program.h:60-75). `Node::stop()` does
  not: a host that uses the library directly stops without a word.
- **Silence is already measured**: `Membership::absent_since` (membership.h:119-122), on the
  steady clock and rebuilt across a restart from the wall time persisted with the roster.
- **Dannan's own readers.** Nothing inside Dannan reads `partition()`; CASPaxos counts its own
  replica sets. `Node::judge_clock` reads the roster's members (node.cpp:1796-1799) and is the
  one internal reader to check: a node alone among departed members must still issue.

## What the reading says

A single `majority` flag cannot say what happened to build-3: alone, with every other member
gone on purpose, the cluster is whole. The reading becomes one of four:

- **whole**: every voting member is reachable. There is no split.
- **majority**: some voting members are silent, and this node is with more than half.
- **minority**: some voting members are silent, and this node is with half or fewer.
- **leaving**: this node has given up its vote.

`Partition` keeps its counts and its evidence, and names the departed as well as the silent.
`majority` stays as a field, true for whole and majority, so a consumer that reads only it sees
the corrected answer without a change.

## Plan

Tests first, each written from this document and seen to fail before the code.

1. **The pure reading.** `read_partition` takes the voting members as well as who is
   reachable, and returns the four-way reading. `Partition` gains `reading`, `voting` and
   `departed`; `unreachable` holds the silent. Tests: a private project's case (two departed, one silent,
   one alone, then all three departed); the five-member example, where no two sides may both
   read majority; an even split of voters, a minority on both sides; this node leaving.
2. **The roster's marks.** `AgreedRoster` holds, for each member, a `Vote`: voting, leaving by
   its own word, or stood down by an operator. "Silent too long" is not a mark: step 6 computes
   it in the reading from `absent_since`, so it needs no write and ends the moment the member is
   seen. Persisted in a new file version, DNNAGR02, which still reads DNNAGR01 as every member
   voting; this node's own vote is never kept (it is voting on load), and a stand-down is
   written at once. A stood-down member's old record, still known while it is silent, cannot
   give the vote back: only a join does. Tests: the marks survive a restart alone; `retire()`
   and an identity reset still remove for good; a member seen to join again votes again.
3. **Giving up the vote.** `Readiness::drain(true)` sets the drain check, and the node's reading
   asks `Readiness::draining()` each time, so it reads "leaving" the moment `drain()` returns.
   The node's health step then sets `dannan.leaving` in its record (newer, so gossip carries it)
   and tells the partition watchers. `drain(false)` reverses both. Test: the reading is leaving
   before any step runs, and the record says so even while the health reads not_ready.
4. **Hearing it.** A record with the advert marks its member as not voting; a newer record
   without it marks it voting. Tests: a peer told directly; a peer that learns only from
   gossip; a peer that hears nothing still counts the member; a late "leaving" after a return
   is dropped; a draining node that is also not_ready is still heard as leaving.
5. **A clean stop.** `Node::stop()` gives up the vote and pushes the record, bounded by a
   deadline, before it closes. A stop that cannot say so in time leaves the node silent, which
   is safe. Test: a bare peer stopped, and its peer reads whole.
6. **The silence timeout.** `NodeConfig::silent_vote_timeout`, none by default. A member silent
   for longer, by `absent_since`, loses its vote in this node's reading until it is seen again.
   Its doc states the cost: a split longer than the timeout can give both sides a majority, and
   nodes set differently can read differently. Tests: on a stepped clock, before and after the
   timeout; across a restart; the member's return; off by default.
   Built: the health step re-reads the roster on every pass, so a crash, and a timeout passed,
   are heard within `dead_after` and one telemetry interval, not when the membership pass ends
   after its waits on the dead.
7. **The stood-down command.** `Nodes::stand_down(node)` and the `dannan` command-line verb,
   beside `retire()` and local to the node like it: a silent member is marked departed, kept in
   the roster, and votes again when next seen to join. It returns evidence, and refuses a
   member that is reachable. Its doc states the cost: standing down a member that is really
   across a split is the operator's word, as `retire()` is. Tests: each of those.
   Built as API only, as `retire()` is: Dannan has no admin command line, so the verb is each
   hosted system's to give its operators.
8. **The watch and the clock judge.** `watch_partition` reports a change of reading, of the
   voters, or of who is silent or departed. `judge_clock` is checked against departed members.
   Built: the watch already compared the whole reading, and now has its test; `judge_clock`
   leaves departed members out, since their last offsets were never forgotten.
9. **Docs and consumers.** The contract's text in context.h, `docs/` where partition is
   described, upgrading.md, the CHANGELOG, the laws cited by number, and a note to every
   session whose project reads `partition()` (Lugh, Lir, Macha, a private project).
   Built: context.h, docs/guide/membership.md, docs/config.md and the CHANGELOG (which carries
   the upgrade notes; there is no upgrading.md). Lir and a private project told; Lugh and Macha owed.

Simulation tests cover the split cases end to end: drain then split, a drain cancelled during a
split (recorded as the known limit, not fixed), a long split with the timeout set (recorded as
its stated cost), and build-3's night.

## Decided (the maintainer, 2026-12-08, asked interactively)

- **The model is this one**, with the four-way reading. Build it.
- **It goes in 0.15.0**, which already restarts every cluster together.
- **A silent member has two more remedies**, beside `retire()`:
  - A caller option, off by default: a member silent for longer than a set time loses its vote.
    Its doc says the cost: a split longer than that time can give both sides a majority.
  - An operator's "stood down" command: it marks a silent member as departed without retiring
    it. The member gets its vote back when it returns.
- **The return limit is documented only.** No refusal, no option. A simulation test records it.

Settled from the code and the precedents, without a new question:

- The vote is ordered by the node record's own stamp; no new counter.
- The vote has its own advert, because health hides a drain under a worse check.
- Stood down is local to the node it is called on, as `retire()` is.
