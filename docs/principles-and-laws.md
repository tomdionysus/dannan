# Dannan principles and laws

Every project in the Cluster Stack states the stack's laws in its own words, for its own side, and
keeps their numbers and order, so a review in any repository cites them the same way (the
maintainer, 2026-11-29). This is Dannan's statement: the network layer's. Macha's
(`docs/principles-and-laws.md` in Macha) is where they were first written, for a media server;
the numbers here are the same.

They are constraints on design and implementation, not performance aspirations.

## What Dannan is

Dannan is the network layer a cluster's hosted systems run on: the virtual PHY and MAC. It carries
frames between nodes and knows who the nodes are, on any mix of home hardware and rented cloud and
behind any NAT. It stores nothing of a hosted system's: Dagda, Lugh, Mimir, Kvasir and the rest
own their state, and Dannan owns only what it needs to be a node (its identity, its roster, its
clock's ceiling).

**Dannan carries facts; the hosted system decides.** Dannan says who answered, who did not and
why, which replicas took a write and which were silent; it never decides for a hosted system what
that evidence means. Every call returns evidence, never a bare boolean, for anything that happened
on more than one node.

**Restrictions are the caller's.** A library refuses only for a protocol or safety invariant;
every other limit is an option with a permissive default (the maintainer, 2026-11-29).

## The classes of work

Work travels in a frame of one class, and every part of Dannan that admits, paces, schedules or
measures work reads that one class (`sched::WorkClass`). None keeps its own notion of which work is
which.

- **Control**: membership, health pings, the clock's probes, agreement's rounds, cancellation and
  shutdown. It must stay answerable whatever else is happening: it is how the cluster finds out
  anything at all.
- **Foreground**: someone is waiting for it now: a hosted system's call made for a user, its
  reply, and the bytes of that reply while they flow.
- **Loader**: durable work that must finish but need not finish first: a store's replication, a
  transfer someone asked for.
- **Speculative**: what nobody is waiting for: telemetry, repair, read-ahead, diagnostics.

A request's class is the class of answering it; the work it starts has its own. What work may wait
on is said beside its class: control may wait on its own state device and locks, never on the
network to a slow peer or on DATA; every other class on anything; work may allow itself less,
never more.

## Scheduling laws

1. **Thou Shalt Not Make Control Wait.** Membership, health, the clock, agreement and cancellation
   never queue behind or run inline with data. Control travels on its own lane, has its own
   workers and reserved memory (`RetainedMemoryLedger`'s control reserve), and a control frame is
   chosen before any other on every session's writer. A node that moves data perfectly while
   failing to answer a ping has broken this law, and its peers will record it as dead.
2. **Thou Shalt Not Make The Foreground Wait. And no caller may make another caller wait.**
   Foreground work goes before loader and speculative work at every queue it meets. Protecting the
   foreground as a class is only half of it: one peer must not take a class's whole allowance
   (`ServerLimits::max_deferred_per_peer`), and one slow peer must not hold every other caller to
   its pace.
3. **Thou Shalt Not Make The Loader Wait, Unless It Would Make The Foreground Wait.** With nothing
   in the foreground, loader work uses the capacity there is. It is paced for real limits (memory,
   a peer's credit, a gate's CPU target when one is set), never by an artificial quiet period.
4. **Thou Shalt Not Shoot Thyself In The Foot.** No operation may leave the node in a state it
   cannot recover from on its own: one that needs someone to travel to the machine, state surgery,
   an undocumented incantation, the loss of what was acknowledged, a node that cannot stop or
   start cleanly, or a degradation without bound (a queue that never drains, a budget that cannot
   admit one item). It is a veto over the other three and wins where they conflict. Its test: *if
   this goes wrong on the node furthest away, does it come back without anyone?*

These laws define priority, not polling: demand, completion, queue transitions and pressure wake
work through events. And they define priority, not exclusion:

```text
control > foreground >> loader > speculative
```

Capacity is work-conserving where safe, but a lower class holds only a bounded amount of
non-pre-emptible work when a higher class arrives.

## Self-healing disciplines

Law 4 comes with five disciplines, cited by number like the laws.

1. **Re-derive, don't assert.** A check that fails against recorded evidence probes the ground
   truth and re-stamps the evidence; it never retries the stale assertion. A roster entry is
   re-learned from the node itself, not trusted over what the node says now.
2. **One work-item policy.** Every retried unit of work has backoff, a failure budget, a visible
   parked state and an operator action. No loop retries at a fixed interval, and no wait lacks a
   deadline: "not yet" never silently becomes "forever".
3. **Recover by resolving.** A recovery path resolves an inconsistency that has a deterministic
   resolution, logs one line, records it and counts it; it does not throw. Only a genuinely fatal
   condition refuses to start (a key that does not match, a corrupt header). A node that stays up
   with a counter to read beats one that exits correctly.
4. **Compact history out of the hot path.** The size of live state is a function of what is live,
   not of its history: a roster's forgotten nodes, agreement's tombstones and a log's past are
   compacted apart from what every round reads.
5. **A bound smaller than one unit of its own work is not a bound.** A budget that cannot admit
   one message, a buffer pool smaller than one transfer, a window smaller than one frame: each
   fails superlinearly and without a log line. Prefer a bound derived from the unit, and make one
   that cannot admit one unit a visible error at start.

## The invariant that cannot be bypassed

Classification at a hosted system's boundary is necessary but not enough. A frame's class goes
with it through everything it can wait for or hold:

```text
hosted call -> client admission -> route -> session queue -> writer -> socket
            -> peer's reader -> scheduler queue -> worker -> handler -> reply
```

No function called from bounded work may hide an unbounded wait. A lower class may not hold a lock,
a worker, a memory reservation or a session's writer while it waits on slow work if that can block
control or the foreground. Priority inversion is a correctness failure, not a poor benchmark.

These are software invariants, not a promise that a dead peer answers at once. When what a higher
class needs is unavailable, it completes from what is already known where its contract allows, or
fails within its deadline; it never waits without one while lower work goes on against the same
thing.

## Review gates

Any material change is reviewed against these questions, beside CONTRIBUTING.md's own.

- Can control, cancellation, shutdown or a ping queue behind data, telemetry or repair? (Law 1.)
- Can a foreground call wait on unrelated bookkeeping, or on another caller's slow peer? (Law 2.)
- Is loader work held back by anything but the foreground or a real limit? (Law 3.)
- If this goes wrong where nobody can reach it, does it come back on its own? (Law 4.)
- Is any retry, queue, buffer, cache or wait unbounded, or bounded below one unit of its own work?
  (Disciplines 2 and 5.)
- Does a call that touched several nodes return evidence, or a bare yes or no?
- Is a restriction being added that is not a protocol or safety invariant? Make it an option.
- Is polling being introduced where an event or an owned state transition exists?

If any answer is uncertain, add a test that pins the behaviour before changing the mechanism.
