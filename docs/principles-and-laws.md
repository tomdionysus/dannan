# Dannan principles and laws

These principles and laws govern every part of Dannan: the library, the node it runs, its tools,
and the simulated world its tests run in. They define the conceptual boundary of the core layer
and the priority contract every component must preserve. They are constraints on design and
implementation, not performance aspirations.

The four scheduling laws and five self-healing disciplines keep the numbers and order every project
in the stack cites them by, so "law 2" or "discipline 5" means the same thing in Dannan as in Dagda,
Ilmarinen or Macha, where they were first written (the maintainer, 2026-11-29). Each change that
touches scheduling, admission, priority, retry or recovery says which law it serves and which
discipline it follows.

## The principle behind the laws

Dannan is built for the people who use and run what is hosted on it. A person waiting on a hosted
system, and an operator looking after the cluster, come before Dannan's own work, which is
nonetheless never left undone: telemetry, repair, gossip, re-probing and a slow peer's backlog give
way to them, down to their reserved share and no further. A node that
cannot be reached, a session that breaks and a peer that falls silent are told to the hosted system
as facts, never hidden as a guess.

It is built to an elite standard of engineering practice. It recovers by itself from a lost peer, a
dropped path, a changed address, a restart or a healed partition, without an operator's hand, on a
node nobody can travel to. It proves what it claims: each guarantee has a test written from the
design before the code, agreement's invariants are checked over the simulated world's histories,
and a mixed-version cluster is run, not assumed. It is bounded in every resource and every wait:
every parser of bytes from outside the process, every queue, cache and buffer, every retry, and
every call's deadline.

The laws and disciplines below are how that principle is kept.

## Conceptual principles

### Dannan is the core layer of a soft cluster

The Tir stack is soft-cluster distributed computing: a cluster made in software out of any mix of
machines, with no master, no dedicated hardware and no permanent role, whose nodes come and go, for a
while or for good, as normal operation. Dannan is its core layer. Its job is to form the cluster and
keep it formed (`docs/rules.md` states the rules that means), and it makes a set of nodes, on
any mix of home hardware and rented cloud and behind any NAT, behave as one cluster: reachability,
encrypted sessions, lanes and channels, membership and the agreed roster, node identity and key
custody, placement as a pure function, work classes and budgets, supervision, time, and status. It
also carries the shared foundations a stack project would otherwise write again (the crypto
primitives, secure memory, logging, the clocks, durable files, the byte codec, the HTTP and DNS
cores, the test fixtures), each once.

It stores nothing of a hosted system's. Dagda, Lugh, Lir, Mimir, Kvasir and the rest own their
state; Dannan keeps only what it needs to be a node (its identity, its roster, its clock's ceiling).
A thing belongs in Dannan only if every hosted system needs it identically and none needs it in its
own shape; what fails that test stays out.

### Dannan carries facts; the hosted system decides

Dannan says who answered, who did not and why, which replicas took a write and which were silent,
which peers were slow and which failed. It never decides for a hosted system what that evidence
means. Every call returns evidence, never a bare boolean, for anything that happened on more than
one node. A read that finds nothing succeeds with an empty value; failure means the operation could
not happen.

Hosted systems never address one another through Dannan, except as an identity provider reaches a
relying party; they share objects, heads and channels. The protocols a person speaks to a hosted
system (HTTP routes, MQTT, SQL, git) are the hosted system's; Dannan supplies the listener and the
parser, never the meaning.

### Restrictions are the caller's

A library refuses only for a protocol or safety invariant: a frame past the wire's limit, a
signature that does not verify, a key that does not match. Every other limit (a size, a rate, a
timeout, an address filter, a strictness) is an option with a permissive default, set by the
hosted system that knows its own case (the maintainer, 2026-11-29). Dannan does not guess on a
caller's behalf what the caller will allow.

### Control, data and cache are distinct

A peer connection carries one lane. The control lane carries membership, health, the clock's
probes, agreement's rounds, notices and small calls; the data lane carries payloads. A probe
session proves only that a handshake can complete. Every component keeps the distinction in its
own behaviour:

- control and status stay answerable whatever the data lane is doing;
- DATA admission refuses control traffic, and control never waits on DATA;
- a cache (a resolver's answers, a measured round trip, a peer's last telemetry) is an
  optimisation, never proof of what a peer is or what a caller may do. A stale entry is re-derived,
  not trusted.

### A call has one owner

A call is owned by the caller that made it, on the executor it passed. Its completion is posted to
that executor, never run inline, even when the answer is already known. Its deadline is the
caller's, carried with it through every hop; nothing waits without one. When the caller cancels or
the deadline passes, the call ends and releases what it held: its reservation, its credit, its
session's slot. A newer request supersedes obsolete work, and a call routed again off a retiring
session is the same call, not a second one.

### Work is bounded and event-driven

Demand, a session's readiness, completion, queue transitions and pressure thresholds wake work
through events. Polling, artificial quiet periods and unbounded hidden work are not substitutes for
explicit ownership and bounded state transitions; where Dannan must look again (a re-probe, a
dial-back), the interval is a setting and the look is counted.

Retries, buffering, recovery, queues and caches are bounded. A failure or a degraded state is
visible in Status and actionable, rather than becoming indefinite waiting.

### Compatibility is explicit

Dannan's wire is its own, versioned from 1; contracts and on-disk formats are versioned too, and a
mismatch is refused, never guessed at. A cluster upgraded node by node mixes versions, so a wire
change is run against the previous release's node. Within a minor release the ABI is kept and
checked; a change to it waits for the next minor. A hosted system reports the version it was built
against.

## The classes of work

Work has exactly one class, and every part of Dannan that admits, paces, schedules or measures work
reads that one class (`sched::WorkClass`). None keeps its own notion of which work is which.

- **Control** is membership, health pings, the clock's probes, agreement's rounds, notices,
  cancellation and shutdown, and the bounded control work needed to admit a hosted system's call.
  It must stay answerable whatever else is happening, because it is how the cluster finds out
  anything at all: a peer that cannot be pinged is recorded as dead.
- **Foreground** is work someone is waiting for now: a hosted system's call made for a person, its
  reply, and the bytes of that reply while they flow. Read-ahead for a reader present travels as
  foreground, after it on the wire.
- **Loader** is durable work that must finish but need not finish first: a store's replication, a
  transfer somebody asked for, a joiner catching up.
- **Speculative** is everything nobody is waiting for: telemetry, gossip, repair, anti-entropy,
  diagnostics. Nobody waits for it, but it must happen: none of it is switched off or starved
  because the node is busy (law 2). Repair, anti-entropy, placement's self-repair, re-probing a
  lost path and the roster's convergence are all owed progress (law 4).

A request's class is the class of answering it; the work it starts has its own. What work may wait
on is said beside its class: control may wait on its own state device and locks, never on the
network to a slow peer or on DATA; every other class on anything; work may allow itself less, never
more.

## Scheduling laws

1. **Thou Shalt Not Make Control Wait.** Membership, health, the clock, agreement, notices,
   cancellation and shutdown never queue behind or run inline with data. Control travels on its
   own lane, has its own workers and its own reserved memory (`RetainedMemoryLedger`'s control
   reserve), and a control frame is chosen before any other on every session's writer. Control's
   reservation is a floor, set aside first; the other classes share what remains. A node that moves
   data perfectly while failing to answer a ping has broken this law, and its peers will record it
   as dead.
2. **Thou Shalt Not Make The Foreground Wait. And no caller may make another caller wait.**
   Foreground work has priority over everything but control, at every queue it meets, on this
   node and on the peer, to a point. Maintenance and background work must happen: a share of the
   node's CPU, bandwidth, memory and time is always reserved for it, an idle node gives it all of
   them, and its share rises as its backlog grows, up to a bound, whatever the caller is doing. The
   loader has a reserved share of its own. Within what is left the foreground comes first, and
   loader and speculative work may cost a caller no more than their shares. The shares are options
   with documented defaults, not part of the law; none of them may be zero. The second clause is
   not a footnote: protecting the foreground as a class is
   only half of the law. One peer must not take a class's whole allowance
   (`ServerLimits::max_deferred_per_peer`), one caller must not exhaust a shared budget so another
   cannot start (keyed limits), and one slow peer must not hold every other caller to its pace: a
   call that fans out waits for each peer only as long as its bound (`PeerBound`), and names the
   slow peers apart from the failed ones.
3. **Thou Shalt Not Make The Loader Wait, Unless It Would Make The Foreground Wait.** With nothing
   in the foreground, loader work uses the capacity there is: the link, the peer's credit, the
   memory budget, the CPU. It is paced for real limits (memory, a peer's credit, a gate's CPU
   target when one is set), never by an artificial quiet period or the mere existence of other
   loader work. Its second clause makes it subordinate to law 2: loader work yields to the
   foreground rather than negotiating with it, down to its reserved share and no further.
4. **Thou Shalt Not Shoot Thyself In The Foot.** No operation, code path or subsystem may leave a
   node or the cluster in a state it cannot recover from on its own. It is different in kind from
   the three above: laws 1 to 3 decide who goes first, this one decides what may not be done **at
   any priority**. It is a veto over all three and wins where they conflict, because a node that
   has destroyed itself carries nothing for anyone.

   "Non-recoverable" is deliberately broad, and means any of these:

   - it needs physical access to fix, which on a node behind someone else's NAT means an outage
     lasting until somebody travels;
   - it needs manual state surgery, or an operator who knows an undocumented incantation;
   - it loses what was acknowledged: an agreed value, a node's identity or custody, a roster a
     majority holds;
   - it cannot be stopped or restarted cleanly, so the ordinary remedy is unavailable;
   - it degrades without bound and offers no path back: a session that never retires, a queue that
     will not drain, a budget that cannot admit one item, a node that has fallen out of the
     cluster and will not rejoin by itself.

   The last is the easiest to ship by accident and the hardest to see, because the node stays up
   and reports itself healthy the whole time.

   Its test: *if this goes wrong on the node furthest away, does it come back without anyone?* If
   the honest answer is no, it does not ship in that form.

These laws define priority, not polling: demand, completion, queue transitions and pressure wake or
pace work through events.

They also define priority, not exclusion. The strict order is:

```text
control > foreground >> loader > speculative
```

Capacity is work-conserving where safe, but a lower class may hold only a bounded amount of
non-pre-emptible work when a higher class arrives: a frame already on the wire finishes, and the
next one chosen is the higher class's. The loader's share and the speculative share must each prove
continued progress under sustained foreground load, for every kind of work in the class: replication,
transfers and catch-up; repair, anti-entropy, placement's self-repair, telemetry and gossip alike. A
gate that waits for the node to be quiet breaks this.

## Self-healing disciplines

Law 4 comes with five disciplines governing how a component behaves when something is wrong. They
exist because a system whose failures do not fail loudly produces outages that are only visible one
at a time, each hiding the next. They are cited by number like the laws.

1. **Re-derive, don't assert.** A check that fails against recorded evidence probes the ground
   truth and re-stamps the evidence; it never retries the stale assertion. A peer's address, its
   path class, its capability to accept inbound connections and its clock's offset are re-learned
   from the peer and from the network, not trusted over what they say now. Bookkeeping that could
   be cheaply re-derived is never trusted over the truth it records.
2. **One work-item policy.** Every retried unit of work has backoff, a failure budget, a visible
   parked state and an operator action. No loop retries at a fixed interval, and no wait on a peer
   or another component lacks a deadline: "not yet" never silently becomes "forever". A dial, a
   punch, a re-probe and a restarted loop thread each back off and say so in Status.
3. **Recover by resolving.** A recovery path does not throw on an inconsistency that has a
   deterministic resolution: it resolves it, logs one line, records the outcome so the next start
   does not see it again, and counts it. Only a genuinely fatal condition refuses to start: a
   custody key that does not match, a state file whose header is corrupt, another process holding
   the state directory. A configuration the node cannot work with is a separate matter, refused at
   start for the operator to correct. A node that stays up with a counter to read beats one that
   exits correctly.
4. **Compact history out of the hot path.** The size of live state is a function of what is live,
   not of its history. A roster's forgotten nodes, agreement's tombstones and a log's past live
   apart from what every round reads, so the cost of a
   heartbeat, a round or a join scales with the cluster, not with its past.
5. **A bound smaller than one unit of its own work is not a bound.** A memory budget that cannot
   admit one frame, a buffer pool smaller than one transfer block, a window smaller than one frame,
   a deadline shorter than one round trip: each fails superlinearly and without a log line. Prefer a
   bound derived from the unit (a peer's bound from its measured latency, not a fixed figure),
   make one that cannot admit one unit a visible error at start, and count pinned or exempt entries
   against the budget rather than reporting a capacity the caller cannot use.

## The invariant that cannot be bypassed

Classification at a hosted system's boundary is necessary but not enough. A frame's class goes
with it through everything it can wait for or hold:

```text
hosted call -> client admission -> route -> session queue -> writer -> socket
            -> peer's reader -> scheduler queue -> worker -> handler -> reply
```

No function called from bounded work may hide an unbounded wait. A lower class may not hold a lock,
a worker, a memory reservation, a peer's credit or a session's writer while it waits on slow work
if that can block control or the foreground. Priority inversion is a correctness failure, not a
poor benchmark: telemetry, gossip, repair and diagnostics must not delay a ping, an agreement
round, or a foreground call or its reply.

These are software invariants, not a promise that a dead peer answers at once. When what a higher
class needs is unavailable, it completes from what is already known where its contract allows, or
fails within its deadline with the evidence of why; it never waits without one while lower work
goes on against the same thing.

## Review gates

Any material change is reviewed against these questions, beside the gates in `CONTRIBUTING.md`.

- Can control, cancellation, shutdown or a ping queue behind data, telemetry, repair or a slow
  peer? (Law 1.)
- Can a foreground call wait on unrelated bookkeeping, on another caller's budget, or on another
  caller's slow peer? (Law 2.)
- Is loader work held back by anything but the foreground or a real limit? (Law 3.)
- Can any loader or speculative work be switched off, given a zero share or starved because the
  node is busy? Does an idle node give background work everything, and does its share rise with
  its backlog? (Laws 2 and 4.)
- If this goes wrong on a node nobody can reach, does it come back on its own? Can anything
  acknowledged be lost? Can a node fall out of the cluster and stay out? (Law 4.)
- Is any retry, queue, buffer, cache, recovery loop or wait unbounded, or bounded below one unit
  of its own work? (Disciplines 2 and 5.)
- Is recorded or cached state being trusted over what a peer or the network says now?
  (Discipline 1.)
- Does a call that touched several nodes return evidence, or a bare yes or no?
- Is a restriction being added that is not a protocol or safety invariant? Make it an option.
- Is a completion called inline, or a wait made without a deadline?
- Is polling being introduced where an event or an owned state transition exists?
- Does a wire, contract or on-disk change keep its version, and is it run against the previous
  release?

If any answer is uncertain, add a test that pins the behaviour before changing the mechanism.
