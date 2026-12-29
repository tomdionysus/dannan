# Dannan's rules

These rules are the point of Dannan. Each is proved, at every landing and every release, by named
multi-node gate cases with exact assertions; the counts are recorded in `TODO/COMPLETED.md`. A rule
with no case is reported as a gap, never as a pass. A skipped case, or a filter that selects
nothing, fails the gate (the maintainer, 2026-12-29: "At each milestone, I need an automated, stated
check that makes sure that these rules are obeyed. They are the literal point of the system.").

## What Dannan is for

The Tir stack is soft-cluster distributed computing. A soft cluster is made in software, not by
hardware or by roles: any mix of machines (home boxes and rented cloud, behind NATs, unreliable
and unequal) becomes one cluster because its nodes agree that it is one, with no master, no
dedicated hardware and no permanent role. Nodes come and go, for a while or for good, and both are
normal operation, not faults: a machine sleeps, a link drops, a box reboots for an upgrade, a rented
node is turned off for ever. Each node that comes adds capacity and redundancy. The point is that
this shifting set of machines behaves as one computer the systems above run on.

Dannan is the core layer of that stack. Its job is to form the cluster and keep it formed, and all
that entails: founding it and letting nodes join; agreeing who is in it; knowing who is alive;
keeping members reachable across NATs, relays and punches, with control apart from data; telling a
member away for a while from one gone for good, without an operator; bringing a returning member
back and up to date; placing work as a function of the agreed roster; scheduling so the cluster's
own control and maintenance always happen; and giving each node an identity, custody and a clock it
can trust. It keeps only what it needs to be a node in that cluster. Dagda gives the cluster durable
state; Macha, AthenaSIP, Ilmarinen and the rest are the computing that runs on it, and Macha already
runs on Dannan and Dagda.

Churn is the steady state the rules are proved against: joins, absences, returns and departures
throughout a run while work goes on, not a fault injected now and then.

## The rules

1. **Formation.** Nodes become one cluster by a founding act. A second founding is refused, and two
   clusters founded apart refuse each other.
2. **Joining.** A node joins a founded cluster by itself, is seated once, and adds capacity and
   redundancy.
3. **One roster.** No two members ever hold different decided values for one slot, the roster's
   included. A decision needs its stated quorum, the even-set rule for a pair and four members
   included. A minority decides nothing, and its answer carries the evidence: which members it heard
   and the quorum it lacked.
4. **Liveness.** A member nobody hears is marked, and later retired, only by the deciding half; a
   member still heard is never marked. Pings and agreement's rounds are answered within their bound
   whatever the data lane is doing (law 1).
5. **Absence and return.** A member away for a while keeps its seat and identity, and the cluster
   carries on while quorum stands, showing the absence in Status without treating it as an alarm. A
   member gone for good is retired by the rest and what it carried is placed elsewhere. A member that
   was cut off, restarted or lost its disk comes back by itself, under its next incarnation where its
   disk was lost, and catches up before it votes. A member that left stays out. A return is routine,
   not a recovery event (law 4).
6. **Reachability.** Members reach one another directly, by relay or by punch, and a lost path is
   found again with no one's help (discipline 1).
7. **Convergence.** Members that can reach one another end with the same roster and records
   (anti-entropy). **A GAP until anti-entropy lands; 0.16.0 is not tagged while it is open.**
8. **Placement.** Work is placed as a function of the agreed roster: a member that joins takes its
   share, and what a departed member carried is placed elsewhere by the rest. No placement depends
   on a particular node.
9. **No node special.** Any member may go and the cluster carries on while quorum stands; nothing
   depends on which node founded it or came first. Where an even set needs a tie broken (a pair,
   four), the node that breaks it is picked by a hash of the agreed roster, so it changes with every
   roster and no node holds the role for good (the maintainer, 2026-12-29). Until that lands, the
   first member breaks ties, and this is a GAP.
10. **Durability.** The agreed roster, a node's identity and its custody survive the crash or
    restart of a minority (law 4).
11. **Maintenance.** Maintenance and repair progress under sustained foreground load, their share
    never zero, all of the node when it is idle (laws 2 and 4).
12. **Bounded calls.** Every call carries its caller's deadline, completes on the caller's executor,
    and on cancel or deadline ends and lets go of what it held (discipline 2).
    **12b.** A stopped node begins nothing and runs nothing more.
13. **Evidence.** No node's local answer passes as the cluster's: a call that spans nodes returns
    which members answered, which were silent, slow or failed.
14. **Versions.** A mismatched wire, contract or state format is refused, never guessed at.
15. **What a node keeps.** A node keeps only its identity, its roster and its clock's ceiling; a
    hosted system's data is the hosted system's.

## The cases

The map of existing cases to each rule, with their exact assertions, is written here as it is
checked (TODO/ACTIVE.md, "The order to 0.16.0", the rules gate). New cases are written red first.

### Gaps

A gap is a rule, or part of one, that no case proves. Each fails the gate until a case closes it.

- **GAP, rule 7 (convergence).** No case shows that replicas left apart converge without a later
  write. It waits for anti-entropy, and 0.16.0 is not tagged while it is open.
- **GAP, rule 11 (maintenance).** No case, on two or more nodes, shows background work progressing
  beside sustained foreground load. The share and pool cases are single component.
- **GAP, rule 14 (versions).** No case refuses a hosted system built against another contract
  version. Node and wire versions are refused, but the hosted contract is not.
- **GAP, rule 15 (what a node keeps).** No case lists a node's whole state directory after use and
  finds only identity, roster and clock ceiling. Single files are checked; strays are not.
- **GAP, rule 3 (one roster), under a split.** No case writes different values to one slot from both
  sides of a split, and checks through the heal that exactly one value was decided. Membership's
  reading gives both sides of some splits a majority. The maintainer ruled on 2026-12-29 that this is
  to be fixed, not kept as a limit: a majority is counted only against the last roster agreed across
  the whole cluster.

