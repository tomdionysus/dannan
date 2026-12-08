# Partition: who has a vote

2026-12-08, second version. Decided by the maintainer the same day (see "Decided"); not built yet.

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

## Ordering

A leave and a later return must not be confused by gossip that arrives late. Each change of a
member's vote carries a per-member version, and a roster keeps only the newest. A stale "left"
arriving after a return is dropped. Which existing counter can serve (the advert's version, the
node's boot stamp) is to be checked before building.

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

1. **The pure reading.** `read_partition` takes each member's vote as well as who is reachable,
   and returns the four-way reading. Tests: a private project's case (two departed, one silent, one
   alone, then all three departed); the five-member example, where no two sides may both read
   majority; an even split of voters, which is a minority on both sides.
2. **The roster.** `AgreedRoster` holds each member's vote and its version, persisted in a new
   file version that still reads DNNAGR01 (every member voting). Tests: the marks survive a
   restart alone; a stale "left" after a return is dropped; `retire()` still removes for good.
3. **Giving up the vote.** A node that starts draining gives up its vote, then announces it. Its
   own reading is "leaving". Cancelling the drain is a return. Test: the order, on a stepped
   clock, with the announcement held back.
4. **Hearing it.** A roster marks a member as not voting when it hears the drain, from the
   health advert or from another roster's gossip. Test: a peer that missed the advert learns
   it from gossip; a peer that hears nothing still counts the member.
5. **A clean stop.** `Node::stop()` drains first, within its deadline, so a planned stop always
   says it is going. A stop that cannot announce in time leaves the node silent, which is safe.
6. **The watch.** `watch_partition` reports a change of reading, of the voters, or of who is
   silent or departed.
7. **Docs and consumers.** The contract's text in context.h, upgrading.md, and a note to every
   session whose project reads `partition()` (Lugh, Lir, Macha, a private project).

Simulation tests cover the three split cases end to end: drain then split, a drain cancelled
during a split (recorded as the known limit, not fixed), and build-3's night.

## Decided (the maintainer, 2026-12-08, asked interactively)

- **The model is this one**, with the four-way reading. Build it.
- **It goes in 0.15.0**, which already restarts every cluster together.
- **A silent member has two more remedies**, beside `retire()`:
  - A caller option, off by default: a member silent for longer than a set time loses its vote.
    Its doc says the cost: a split longer than that time can give both sides a majority.
  - An operator's "stood down" command: it marks a silent member as departed without retiring
    it. The member gets its vote back when it returns.
- **The return limit is documented only.** No refusal, no option. A simulation test records it.

These add two steps to the plan, after step 5: the silence timeout, and the stood-down command
(the context call and the `dannan` command-line verb).
