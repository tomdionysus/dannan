# The clock at join (0.16.0)

The design as it is to be built, from the maintainer's rulings of 2027-01-01 and the open points settled the same day
(DECISIONS.md, the top entries). Its first form was sent to Dagda, Ilmarinen, Macha, Lugh and the coordinating session
before the build; this is the form after their readings.

The rule: a joining or restarting node measures its clock against a majority of the agreed roster before it takes part,
and refuses if it is past the cluster's one agreed drift (2 s by default). A lone founder founds. A node that cannot
reach a majority within a stated wait judges those who answer. A running node whose clock drifts keeps today's behaviour
(design 3.11: not ready, no stamps, still a member).

1. **The drift is agreed, in the roster.** placement::Roster gains clock_drift (std::chrono::milliseconds, 2 s by
   default), so the roster's encoding goes to format 2, the drift a u32 of milliseconds; format 1 still reads, as 2 s.
   A drift of 0 or below, or past 2^32 - 1 ms, is refused. placement::founded(members, drift) takes it;
   placement::with_clock_drift(roster, drift) is new; RosterKeeper::set_clock_drift(drift, deadline, executor, done) is
   new, and its done gets a RosterOutcome. The roster is written as format 2 at its founding and at its first change
   under 0.16.0 (a join, a state, a weight, a domain or the drift); from then 0.15 cannot read it.
2. **The settings.** `cluster.clock_drift_ms` (NodeConfig::clock_offset_bound, 2 s) is the value a founding writes into
   the roster; `cluster.clock_offset_ms` is read where it is absent. Every node judges against the roster's drift once
   it has read the roster, the running judge included. `cluster.clock_join_wait_ms` (30 s) is how long a node waits for a
   majority before it judges those who answered.
3. **The verdict.** membership::ClockVerdict is new: kind (alone, pending, within, off, no_majority, unchecked), drift,
   whether it was judged against those who answered after the wait (partial), the members judged, each one's offset
   (none if not measured), and why. It is pure (membership/clock_offsets), with the offsets, the set, self and the time
   passed in.
   - The judged set: the roster's members not departed; where no roster is founded, the active candidates. A restarting
     member counts itself as within; a joiner is not in the set and is not counted.
   - Let n be the set's size, W the members measured within the drift (self included where a member), F those measured
     past it, U those not measured. **within** once W > n/2; **off** once F > n/2; **no_majority** once W + U <= n/2 and
     F + U <= n/2 (an even split); **pending** otherwise.
   - **alone:** the set is only this node (a lone founder, a roster of one restarting).
   - After `cluster.clock_join_wait_ms` with the verdict still pending, the node judges the members measured by the same
     rules (partial), with n the number measured, plus self where a member. With none measured, it is **unchecked**: it
     runs on its own clock, marked unchecked in health, status and the log.
   - A verdict once given is final for that start, with one exception (the coordinating session's finding,
     2027-01-01): a verdict given while the node held no founding record and had no configured set covers only a
     cluster not yet founded, and is provisional. When Founding's `adopted` tells the node it holds a record (from a
     holder, or chosen by an act it took part in), the verdict goes back to pending and the hybrid clock out of bounds
     at once; the roster is read and the node judged again at the probe round, before the join step runs. A refusal
     then fails readiness after the node was ready once, and the program exits with `startup_failed_exit` all the
     same: its failure watch runs for the node's life. Founding's founded answer (found()'s `done`) is told only once
     the verdict is in (Founding::Ports::settled), so a host that writes as soon as it is told needs no change.
     After the verdict, the running judge (design 3.11) governs.
4. **Before its verdict.** The node declares a startup plane, dannan.clock, so it reads not ready, and its hybrid clock
   starts out of bounds, so it issues no stamps. It still answers agreement and clock probes as a member does, and it
   serves hosted systems' messages as a node not ready does today: Dannan holds nothing back, and only what stamps is
   refused. Membership, adverts and gossip flow, so a fixture's convergence can pass while a node is pending. The roster
   driver's join step waits for the verdict. On within, alone or unchecked the plane is marked and stamps begin; on off
   or no_majority, readiness().fail(why) carries the evidence (each offset and the drift), and the node is not taken
   into the roster.
   - In process: Node::clock_verdict() returns the ClockVerdict. dannan::test gains a helper that steps a world until
     every node has a verdict, within a bound.
   - What must advance: the node's heartbeat timer, on its timer source (the stepped clock in tests); each heartbeat
     probes the peers, and the wait is read on the node's steady clock. A test that steps nothing stays pending.
5. **The node program.** run_node_program exits non-zero when readiness fails; ProgramSpec gains startup_failed_exit,
   1 by default. A host that runs Node directly watches readiness().failed(), or wait_complete()'s false, and exits.
6. **Admin.** GET /api/v1/dannan/clock keeps every field of 0.15 (offset_bound_ms is the bound judged now) and gains
   drift_ms (the roster's, null before it is read) and verdict {kind, partial, members, offsets: [{node, offset_ms or
   null}], why}. PUT /api/v1/dannan/clock with {"drift_ms": n} is new, needs scope `<service>:write`, is audited (who, the
   old value, the new), and answers the roster outcome. No ceiling but the encoding's.
7. **Docs.** docs/guide/clocks.md: the rule, the verdicts, and the service unit a host ships: Restart=on-failure, no
   start limit that ends it (StartLimitIntervalSec=0), After= and Wants=time-sync.target, since after a power cut a clock
   may be wrong for a few seconds before its time service corrects it. docs/upgrading.md: the key, format 2 and when it is
   first written. CHANGELOG.md.

The cases, red first (the three counting cases are the coordinating session's):
- A joiner against a roster of one: within when the member is within, off when it is past.
- One member of a roster of two restarting: within when the other is within; no_majority when it is past.
- A roster of four split in half, two within and two past: no_majority, never within.
- Pending with nobody answering; after the wait, partial against those who answered; unchecked with none.
- Format 2 round trip; format 1 reads as 2 s; a drift of 0 refused.
- A PUT that puts every node out of bounds, then a second PUT raising it, which commits.
- The node program exits with startup_failed_exit on off.

Where it is built, from the reading of develop at 00f5cd38:
- placement/roster.cpp encode and decode (format 1 to 2), founded(), and with_clock_drift().
- placement/roster_keeper: set_clock_drift.
- membership/clock_offsets: the verdict, beside out_of_bounds.
- config/node_settings.cpp: the two keys.
- node.cpp:
  - probe_clocks and judge_clock (about line 2636): the verdict while pending, the running judge reads the roster's drift.
  - The constructor: declares the dannan.clock plane, and the hybrid clock starts out of bounds.
  - The roster driver's join call waits for the verdict.
  - Node::clock_verdict().
- admin/dannan_routes.cpp: GET and PUT /api/v1/dannan/clock. DannanRoutes takes the drift as a function and the setter
  as a port.
- supervise/node_program.cpp: Running watches readiness and exits with startup_failed_exit.
- docs/guide/clocks.md, docs/config.md, CHANGELOG.md and docs/upgrading.md.

As built, the node's reading of the design (2027-01-01, the build session's, within the rulings):
- The verdict's set is the placement roster's members (the one holding the drift), not departed. A joiner is not in it
  until its join step, which waits for the verdict, so a joiner is never counted. Until the roster has been read the
  verdict is pending; after the join wait with no roster read, the set is the active candidates.
- The roster driver's join port answers "waits for the clock verdict" while pending, so the driver's own retry carries
  the wait; on a refusal it answers the refusal and the driver keeps refusing.
- While pending the node reads the roster once a heartbeat, with the probes. After the verdict it reads it again once a
  NodeConfig::clock_sample_lifetime, so an operator's change on another node is judged within it; a change made on this
  node, and every outcome the driver's steps bring, is taken at once. No new setting.
