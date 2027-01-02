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

## The stop finding on this branch, for the record at the landing

Moved from ACTIVE.md on 2027-01-02; the reds are 395fa0d9 and the mend 1a6ec438 (the pushes' 45d7c27b, df415cdc, 3ab5323c).

**State, 2027-01-01 20:56Z.** A run of the clock reds at efb0f5ee (clean tree, LABEL=clockreds, log build/clockreds.log, saturn claim clockdiag until 21:42Z) was started before the go; read it, it counts as their red. On develop: rows 1 to 10 of the stop order, 6b, 9b and Exchange::set_idle (8ea5ecc4); hosted 53167256079 green, 18 of 18 jobs (3984 whole). In progress: the clock at join (TODO/clock-at-join.md) on feature/clock-at-join (build/wt-clock, local only), head efb0f5ee. The five expected reds at 1305fb8a are counted as seen. efb0f5ee mends b572eab9's lone-founder red, which did not compile; accepted. The reds of 6300cfc9 and b572eab9, run on a clean tree at efb0f5ee, count as seen before their mends: report each red's name and failing assertion (the lone founder's on `stamped`). **The lock finding, holder named:** SimClockJoin.OneOfTwoRestartingPastTheOtherHasNoMajorityAndRefuses throws at its same-instant restart, "agreement/roster/lock ... busy". Diagnostics 2 to 4 (build/wt-clockdiag, uncommitted, never to be committed; logs build/clockdiag{2,3,4}.log and raw/*clockdiag*) show the store frees when a task booked on NodeConfig::schedule comes due, 865 ms after the stop (855 at heartbeat 700). Diagnostic 4's stack: Agreement::Owing::paged, ask, Core::send, send_held, Node::place_call, Node::after, the schedule. The mechanism (node.cpp at efb0f5ee): place_call's schedule branch (2331) books its deadline with after() and drops the Cancel, so finish never takes it back (the no-schedule branch cancels its TimeWait, 2363); and Node::after's schedule branch (2426) hands the task itself to the schedule, so after the stop its captures (the call's state, the agreement's send completion, the roster store) live until due. Product code for any host giving a schedule. The coordinating session rules it the product's, mended at the owner: after a node's stop returns, nothing it booked on the handed Schedule still holds anything of the node's (Agreement's shape: the booking holds the gate and an id, the task stays in the node's book, the stop takes them all back, captures dropped outside the lock after the gate closes). **Go given (about 20:55Z), with five points:** (1) the port's callback and what it posts carry only the gate (weak) and an id; the task is taken out of the node's book inside the posted handler, under the gate; (2) the task is run and then emptied inside gate.run, so its captures die while the gate is held (the TimeWait branch too: both branches keep the task in the book); (3) Founding is handed Node::after always (node.cpp:1014), not the raw port, since with no schedule its after_on (founding.cpp:195) is an uncancellable timer that holds the core and reads the time after the stop; Founding::stop answers its act, so no answer is lost; (4) join_act needs no move (node.cpp:1531 already gives it Node::after); the worker pool's stop calls its _turn's Cancel (worker_pool.cpp 121, 136), confirmed; (5) place_call's finish (not State) holds the deadline's Cancel and calls it outside the book's lock, even when already answered. The book: entries {task, cancel} keyed by id; end_waits (step 5) marks ended and cancels every booking, stashing the tasks; after the gate's close (node.cpp 1736) the stashed tasks are dropped. Reds, each seen failing once at its own commit before the mend: (1) a sim same-instant restart after a stop with a call in flight opens the store; (2) node_test, HandSchedule, a node stopped with a Time::after task, a call to a socket that never answers and a founding act (set: self and an id nobody has) in flight; after the stop and the drain, the tokens expired, the call and the act answered once each, schedule.live() == 0; (3) sim, the configure hook wraps the schedule and flags a 4321 ms booking firing; run_until the flag, then node.stop() directly (before the io poll): the token expired, and after the poll the task never ran; (4) node_test, no schedule, a SteppedTime, a founding act in flight; after the stop, advance past the deadline and no further read of the node's time within a bound (the act's own done is moved out at its answer, so no token shows founding; say so). Send the coordinating session the reds' commit and the mend's commit before the clock reds run on top. Never in the test. Then: apply build/aside (lone-mend.py, late-joiner-mend.py, node_program.cpp.mend, dannan_routes.cpp.mend); the whole suite once, adjusting (never deleting) node_test.cpp 2928 to 3064; clang and tidy; squash onto develop; tell the consumers. Then the stop steps (below), if the branch is still open; then the two do-not-wait rows. Development continues on the maintainer's word of 2026-12-29 22:35:52Z ("When the plan is
finished, continue development autonomously please. Ask me interactively if there is something you need my direction on.").
His rulings and the coordinating session's are in DECISIONS.md, the listener's stop evidence newest.
