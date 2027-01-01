# Dannan - Completed Work

What has landed, newest first, with what shipped and the gate counts it
left green. `ACTIVE.md` is the plan and this is the record.


## Exchange::set_idle (2027-01-01, 8ea5ecc4)

The maintainer's ruling, asked by Ilmarinen for https.idle_ms: a handler sets one exchange's wire bound from then on, in
place of its route's; the handler bound follows it where the route left handler_idle unset, one the route set stays; the
next exchange on the connection has its route's bounds; a call on an ended exchange does nothing. Gate on neptune, once
each: at the test commit c11a1703 (an empty body), AnExchangesOwnIdleBoundsItInPlaceOfItsRoutes red at
http_server_test.cpp:1645 and AnExchangesOwnIdleIsItsWireBound red at 1681; the rule's other half and the
current-exchange check passed there, regression tests and not reds. Whole suite 3984 at 4764bb69, clang 19 and clang-tidy
clean; the landed tree equals 4764bb69 outside TODO/. Ilmarinen had the signature before landing and the commit after.
Hosted: 53167256079 on 8ea5ecc4, all 18 jobs green (3984 whole, 1992 per shard).

## Stop order row 10: a node's store asked nothing once its agreement is ending (2027-01-01, 6bd92059)

Every store load and keep runs inside the lifetime hold through Core::into_store (nesting-aware: a thread-local chain of
held cores, so a store answering inline is not held twice); Core::send became send_held; serve() after stop() throws
"the agreement has stopped". An ending node answers 503 "this node is stopping" through Core::going() ahead of capable()
in the eight capability-checked serve paths (the coordinating session's ruling, DECISIONS.md). Reds, once each on
neptune: A, C, D, E red at the red tree on the reason text; B, F, G, H, J red at 633eb0d3; I red at 828ff0af at
held_on itself (paged from node 0). K is a regression test of send()'s pre-existing guard, not a red. The ready guards,
the loads behind them and Repair::round's check are defence in depth, not claimed as tested. Rebased onto develop (one
conflict, Agreement::serve: the store is asked under into_store, then 9b's refuse-whole try). Whole suite 3980 at
51c94d99, clang 19 and clang-tidy clean; the landed tree equals 51c94d99 outside TODO/ (checked by the coordinating
session too). Hosted: 53155499536 green, 18 of 18, 3980 on both arches.

## Stop order row 9b: room for a node's own late adverts, and a serve at the cap refused whole (2027-01-01, b8a42093)

Found by Dagda on 0.16.0: a hosted system that filled its record to max_adverts made the node's own late adverts throw
(leaving from stop() and ~Node, the drain and health from the telemetry step, a serve's adverts after its space was
emplaced). Membership keeps three keys (dannan.leaving, dannan.health, dannan.roster.recovering), so a hosted system gets
61 of 64; serve refuses whole and holds its slot advert empty; Recovery::another passes over an empty slot advert. The
mixed-cluster reasoning is in the commit. Gate on neptune, once each: reds 1 to 4 red, red 5 (another(), the mend without
its change) red, whole suite 3969 at 7dfc9cd2, clang 19 and clang-tidy clean; the landed tree equals 7dfc9cd2 outside
TODO/. Dagda told of its fill loop (sim_store_test.cpp:2193) and its test (d). Hosted: 53128974930 green, 18 of 18, 3969 on both arches.

## Stop order row 9: the agreement's store calls close when it stops (2027-01-01, 412c57c4 and 85797dbd)

Landed in one push with the tidy mend (412c57c4, the founding act built whole before the lock: hosted run 53051802415's
tidy red at founding.cpp 852). A catch-up's install, a recovery's keeps of a moved slot's record and its last
`caught_up()` run inside the agreement's lifetime hold (`Core::into_store`); a recovery whose store cannot be told it is
caught up is not committed, "the node is stopping" or "its space is gone" by what the code saw (the coordinating
session's ruling, DECISIONS.md). The tree landed equals the tested head 3c27353c outside TODO/.

- Reds, once each, on neptune and mars: reds 1 and 2 at c2c20a3e both red; red 3 at 2651e8a9 red at
  agree_registers_test.cpp 4681 (4679, the store's state, passed there and is kept); reds 4 and 5 at 2d6d4648 both red
  (4718-4720, 4756-4757); at e2591d12 red 4 green (the caught_up mend is what passes it), 3 and 5 red (raw
  `build/raw/wt-row9red*-*-named-*`). A first red 3 did not build under gcc (-Werror=dangling-else), mended in its commit.
- Whole suite at 3c27353c on mars: 3963 of 3963 (3958 plus the five reds), docs 0 (raw `build/raw/wt-row9-3c27353c-025645Z-*`).
- clang 19.1.7 and clang-tidy (bugprone-use-after-move) on the changed sources: clean (raw `build/raw/*-3c27353c-03*`).
- Hosted 53081717802 on 85797dbd: green, 18 of 18; release 3963 of 3963 on x86-64 and arm64. Closes rows 8 and 9.


## Stop order row 8: the founding's steps close when it stops (2026-12-31, cef7472d)

Founding's Core holds a `contract::StepGate`, and every strand step runs through `Core::step(body, refused)`: the act's
steps and replies, the retries, the deadline, the looks, and both steps of `fetch_from`. `stop(waiting)` takes the act,
closes the gate, waits for a step in hand (calling `waiting` first) and answers the act inline, "the node is stopping";
it returns `Stopped`, and Node::stop logs the wait and logs `inside` as an error. A fetch refused by the stop still tells
its `then` once. found() builds the act whole before publishing it, because the stop answers it inline: a guard, not a
red (the coordinating session's ruling, DECISIONS.md). serve() runs on its caller's thread, bounded by the transport's stop.

- Red 2a1085a9 on saturn (raw `build/raw/wt-row8red-*-named-named-red-tests.log`): 2 of 20 failed, as expected.
  `Founding.AStepQueuedBeforeTheStopReachesNoPortAfterIt` (sim_founding_test.cpp 630-631: a second prepare held, the
  register kept twice) and `Node.ADestroyedNodeWaitsForItsFoundingsStepUnderWay` (node_test.cpp 4698-4699: destroyed while
  the step ran, the stop did not wait). The guard `Founding.AFetchAnsweredAfterTheStopAdoptsNothingAndIsTold` passed.
- Whole suite at c2a16367 on saturn: 3958 of 3958 (3955 plus the three cases), build 0, docs 0
  (raw `build/raw/wt-row8-*-gate-tests.log`).
- clang 19.1.7 on the four changed sources: 0 warnings, 0 errors (raw `build/raw/row8-clang-c2a16367-*`).
- No break runs (the maintainer, 2026-12-31).

## Stop order row 7: the operator desk closes when the node stops (2026-12-31, 69f553c9)

OperatorDesk::Core holds a `contract::StepGate`, and every act's posted step and every answer's signature run through
it. `OperatorDesk::stop()` is called by Node::stop straight after `_operator_acts()`, and no handle's destructor closes
the gate, since a copy is the same desk. A refused step or answer replies `unavailable`, unsigned. The caller reads an
unsigned answer as not_known ("the node answered unsigned (a stopping node does; not verified); it said: ..."),
quoting at most 200 bytes with "..." after, bytes outside 0x20-0x7e and the backslash as \\xNN; a wrongly signed
answer keeps "not signed with the node's key". `Node::operator_desk()` exists for the node-level proof.
- Reds: desk 49d95b82, AStepQueuedReachesNothingOnceItsOwnerIsDone failed at desk_test 371-374, 41 passing; caller
  856f1166, AnUnsignedAnswerIsReadAsUnverifiedNotAsForged failed at route_test 455-459, 45 passing.
- Green 4566acf8: 46 of 46 in the three operator suites.
- Breaks: posted step ungated failed only the queued-step case; answer ungated failed the three signature cases; Node's
  call deleted failed only NodeOperator.AStoppedNodesDeskSignsNothing; no unsigned reading failed only the unsigned
  case; every answer read as unsigned failed the wrongly signed case among 17.
- Whole suite 3953 of 3953 at 4566acf8; rebased onto 6b, 3955 of 3955 at 93a98e01 (neptune), docs 0; clang 0
  warnings, 0 errors at both heads.
- The first green failed to compile: a helper named `quoted` met std::quoted by argument-dependent lookup; renamed
  bounded_escaped. The first desk red's build failed and an old tests log was fetched in its place; named-remote.sh now
  deletes the log before each build.

## Stop order row 6b: an act's destructor closes its gate (2026-12-31, 6276c3ad)

FoundAct and JoinAct each stop their shared step gate in their destructor, so an act destroyed without stop() lets no
queued step reach a port; copies are deleted, since a copy would share and close the gate. The shared_ptr variance is
written beside `_steps` in both headers (DECISIONS.md, row 6). Red 2a818b88: the two new cases
(`ClusterFoundAct`/`ClusterJoin.AStepQueuedReachesNoPortOnceItsOwnerDestroysItUnstopped`) failed (found_act_test
393-396, join_test 987-989), 18 others passing. Green 773dec29, 20 of 20. Breaks (each destructor emptied) failed only
their own case, 19 passing. Whole release suite at 773dec29 on jupiter: 3950 of 3950, build 0, docs 0. clang with the
warning gate: 0 warnings, 0 errors. Accepted by the coordinating session on 2027-01-01, with hosted 53006951841 on
6276c3ad and 53167256079 on 8ea5ecc4, both 18 of 18 jobs; it found no raw red log by name on the build machine, so the red
rests on this entry.

## 2026-12-31: stop order row 6, the found and join acts (98dbe766)

FoundAct and JoinAct each hold a `std::shared_ptr<contract::StepGate>` shared with their Runs (a Run outlives the
act), and every step runs through `Run::step`: the posted begin, the driver's and the joiner's answers, the join act's
look again. A step the gate refuses answers the caller (unavailable, or not known once the founding or the join was
handed over) and reaches no port. Node::stop stops both after the keep-list five; `_join_desk`'s row closed by reading
(its stamp runs only in the driver's change step, join.cpp 129-131). Gates, all on jupiter: red e6a69660 at
cluster_found_act_test.cpp:381 (5 port entries) and cluster_join_test.cpp:954 (2), 17 neighbours passing (raw
wt-row6red-e6a69660-160652Z-named-red-tests.log); green e6fe639f 19 of 19 (162226Z-named-green); breaks, each act's
stop returning idle, red at :382-385 (162248Z-named-break-found) and :955-957 (162312Z-named-break-join); whole
release suite 3948 of 3948, build 0, docs 0 (wt-row6-e6fe639f-163912Z-gate-tests.log); clang with the warning gate on
the five changed sources, 5 objects, 0 warnings, 0 errors (row6-clang-e6fe639f-e6fe639f-164313Z.log). Row 5's hosted
52993448785 on d2891098: 18 of 18, release 3946 on both arches.

## 2026-12-31: stop order row 5, the fanout's steps (d2891098)

`Fanout::stop(waiting)` closes a `contract::StepGate` over ask_replay's post and the replay completion, the only
fanout posts that reach its hooks, and waits for a step under way; Node::stop calls it after the roster keeper and
logs a wait, and a stop from inside a step as an error (`inside`, kept by ruling). The new
Channels.AStepUnderWayReachesNoHookOnceItsOwnerIsDone holds it. Gates, all on jupiter: red fa8e1492 on today's tree
at net_fanout_test.cpp:323, 1 passed 1 failed (raw wt-row5red-fa8e1492-150245Z-named-red-today-tests.log); the mend
cd3742b8 2 of 2 (wt-row5-cd3742b8-151829Z-named-green-mend-tests.log); the break, stop returning idle without
stopping, red at :339 (151853Z-named-red-stop-not-stopping); whole release suite on cd3742b8 3945 of 3945, build 0,
docs 0 (wt-row5-cd3742b8-153413Z-gate-tests.log); clang with the warning gate on fanout.cpp, node.cpp and
net_fanout_test.cpp, 3 objects, 0 warnings, 0 errors (row5-clang-cd3742b8-cd3742b8-153913Z.log). The squash adds only
row 4's code to what was tested; the hosted run on d2891098 covers the two together.

## 2026-12-31: stop order row 4, the owner's drain (2b25b14e)

Ruled a record, no code mend (DECISIONS.md): only exchange and probe_clocks hand place_call a done that captures the
node; threaded mode is safe through the loops' join; a scheduled node's owner drains the io before destroying it.
node.h's schedule comment states that duty, the `_client` row drops "row 4", and the new
SimNodes.AStopRunsWhatIsQueuedOnTheIoWhileTheNodeStillExists holds it. Gates on af94bdb7 (code identical): red under
a stop without the drain loop at sim_nodes_test.cpp:174 (raw wt-row4-af94bdb7-135021Z-named-red-no-drain-tests.log),
green 2 of 2 (134555Z), whole release suite 3945 of 3945, build 0, docs 0 (140325Z), clang with the warning gate 2
objects 0 warnings (row4-clang-af94bdb7-af94bdb7-143731Z.log). Hosted 52984332172 on 2b25b14e: 18 of 18, release
3945 on arm64 and x86-64.

## Node's stop order, row 2: the served-spaces gate ends in Node's stop, through a shared step gate (2026-12-31, 2ee83376)

`placement::ServedGate` posted its steps with a weak self, and a step in hand kept its Shared alive and called its ports
(the roster keeper, the Agreement, the node's `after()`), while `~ServedGate` only shut the flags and no stop existed: a
step under way could run on a node being freed. The coordinating session ruled (DECISIONS, 2026-12-31) the roster
driver's gate becomes `contract::StepGate` first, on this branch, in three commits:

- A, d2bcb3fa, the move (`contract/step_gate.h`, `.cpp`; the ioc check's exemption moves with `t_current`): clang +
  warning gate 0 (raw `build/raw/stepgate-clang-d2bcb3fa-014204Z`); whole release suite 3936 of 3936, build 0, docs 0
  (raw `wt-row2-d2bcb3fa-024434Z-gate-*`); ASan+UBSan `RosterDriver*` 8 of 8 and row 1's case 1 of 1, no sanitizer line
  (raw `stepgate-asan-d2bcb3fa-024503Z-*`).
- B, d71f1941, the gate's 7 tests, each red against its own break (`build/stepgate-reds.sh`, raw
  `wt-row2-d71f1941-*-named-red-*`), then 7 of 7 green.
- C, e5b95497, the mend: ServedGate's steps run through a StepGate, `stop()` (its destructor calls it), Node::stop
  calls it after the roster driver and before the keeper, the table's `_gate` row owes nothing. Red on today's tree at
  node_test.cpp 4698-4699 then a segfault (raw `wt-row2-d71f1941-025049Z-named-red-row2-today-*`); green filtered 36 of
  36; clang + warning gate 3 objects, 0 warnings (raw `row2-clang-e5b95497-032859Z`); whole release suite 3944 of 3944,
  build 0, docs 0 (raw `wt-row2-e5b95497-033539Z-gate-*`); ASan+UBSan `RosterDriver*` 8, `ServedGate*` 24, `StepGate*`
  7 and both destroy-race cases, each in its own process, all green, no sanitizer line (raw
  `row2-asan-e5b95497-034718Z-*`).
- On the way: the fixture fault the forced base run found (the held sink declared after `Io`, so a red run freed the
  sink under an io thread) is mended in both destroy-race tests.

Landed as one squash commit, its code identical to e5b95497. Hosted run 52899718681 on 2ee83376 green in all 18 jobs, release 3944 of 3944 on both arches.

## Node's stop order, row 1: the roster driver, keeper and agreement end in Node's stop (2026-12-31, b1b7ccb8)

The two hosted reds of 106bacc7 (run 52741974615). (1) The heap corruption in Node.ServesTheRosterSpaceOnDiskAndAdvertisesIt:
`placement::RosterDriver` posted its own work straight to the io executor, outside the node's ScheduleGate, and its ports
captured the node's `this`, while `Node::stop()` ended neither the driver nor the keeper; a driver step still under way ran
on a node being freed. (2) Journal.AStallIsNoticedAgainEachPeriodAndACancelSaysSo: `arm()` booked its wait at
`time->now() + remaining`, so time moved between the measure and the booking was added to the period. Fix 3's gap (a) went
with them: the hosted path of `Node::after()` ran its task bare, not through the gate, so `close()` could not wait for it.

- The mend, one squash: the hosted TimeWait runs its task through `gate_of(open).run`; `ScheduleGate::close(waiting)` logs
  "stopping: waiting for a step on the node's time already under way"; `Node::stop()` ends the roster driver, then the
  keeper, then the agreement before the gate closes, in the order of `dannan/node_stop_order.h` (123 rows, checked by
  NodeStopOrder.*); `agree::Agreement::stop()` with its in-port branch (agree_stop_test.cpp); the driver's in-step fault
  line; Watchdog `arm(quiet, measured)`; the IoC allowance; the CHANGELOG and `TODO/node-stop-order.md`.
- Reds, each on mars, then green: (a) Node.AStopWaitsForATaskOnTheNodesOwnTimeAlreadyRunning, red at node_test.cpp
  4645-4646 in 10009 ms with node.cpp's `task()` put back; (2) Journal.TimeMovedWhileAStallIsSaidIsNotAddedToTheNextPeriod,
  red at net_client_test.cpp 1464 in 5084 ms with `time->now() + remaining` put back; the lifecycle red 0ac894c5
  (node_test.cpp 4731) stands. Named set 23 of 23.
- On d42b7590 (the work before the squash): the whole release suite 3935 of 3935, docs 0; clang 19.1.7, the whole tree,
  warnings as errors, 0 warnings; release under MALLOC_CHECK_=3 MALLOC_PERTURB_=165, the pair in order, the lifecycle test
  and RosterDriver*, 11 of 11; ASan+UBSan with detect_stack_use_after_return on mars (saturn went down at 20:08Z mid-build,
  rerun cold), each its own process: the pair in order 2 of 2, the lifecycle test 1 of 1, RosterDriver* 8 of 8, no
  sanitizer line (raw `build/raw/row1-asan-d42b7590-210658Z-*.log`).
- The landing tree (96e618f8, = b1b7ccb8 outside TODO/), release on mars: the whole suite 3936 of 3936, docs 0 (raw
  `build/raw/wt-land-row1-96e618f8-1921*Z-gate-*.log`). Hosted run 52870031910 on b1b7ccb8: green, 18 of 18; release 3936 on both arches, asan 1968 + 1968 on each, tsan
  3936 (raw `build/raw/hosted-52870031910-*.log`).
- Blame: the driver's posts outside the gate, c5c479ee (2026-12-25 00:21Z, before the Opus 5.6 window); the hosted TimeWait
  running its task bare, e93cfbde (2026-12-29 23:54Z, after it); `arm()` booking at now() + remaining, b18d1f00
  (2026-11-23). The tests: AStall... from f78c7206 (2026-11-05), net_client_test.cpp last touched 761c66b4 (2026-12-29
  05:09Z, inside the window; its lines to be read before the review); ServesTheRosterSpace... c5c479ee, AStoreCompletion...
  668627e2 (2026-11-20).
- Why hosted ASan missed (1): the base d311af5e under ASan+UBSan (detect_stack_use_after_return), mars 2026-12-31,
  passed the pair in order in one process 2 of 2, `Node.*` 130 of 130 and `RosterDriver*:RosterKeeper*` 20 of 20 with no
  sanitizer line (raw `build/raw/base-asan-d311af5e-011649Z-*`). The shard split is not the cause: the fault is a race
  that an unforced run does not hit, and ASan sees only accesses that happen. Forced (row 1's red on d311af5e, the sink declared before
  `Io`), ASan names it: heap-use-after-free, READ in `Node::after` (node.cpp 2313) through the schedule port (node.cpp
  1091) from `RosterDriver::Shared::finished` (roster_driver.cpp 93), inside the freed Node (raw
  `build/raw/base-forced-sinkfirst-d311af5e-023444Z-*`).

## SimStreams' teardown: the listeners stopped where their closes can run (2026-12-30)

Finding (1) of the SimStreams timing (the coordinating session, 2026-12-30). `~Cluster` stopped three listeners from the
test's thread between steps, while the world's io context was neither run nor stopped, so each `stop_accepting()` waited
its `stop_wait` (5 s) of real time for a close nothing ran (listener.cpp 320-328), and returned with the acceptor open.
The fixture now stops each listener in a handler the world runs (`stop_listener(i)`, sim_streams_test.cpp), and one test
body that stopped listener 2 directly goes through it. Finding (2), the library's silent return past its bound, is the
listener's stop evidence in 0.16.0 and is not this item.

- Test SimStreams.StoppingTheListenersClosesThemAndTakesNoRealTime: a 1 s real-time bound on the stop, and every port
  refused after it. Its precondition is asserted: each listener's acceptor takes a real TCP connection
  (`counters().accepted` rises), since a listener whose accept loop never began closes inline (listener.cpp 297-300)
  and would pass whatever the teardown did. The first version (6e870374) lacked it and passed with the old stop: a
  finding on this session's own red, told to the coordinating session.
- Red, the mend reverted: fails in 15035 ms at the bound (15.0 s against 1 s) and at connection_refused on all three
  ports, past the precondition. The test body's direct stop put back (sed on the remote copy): AStoppedNodeRefuses
  fails at its 1 s bound, 5.0 s.
- Times, mars, release -Werror, before / after: StoppingTheListeners 15035 / 34 ms; AClientDialsAnotherNodesListener
  15013 / 12; AStoppedNodeRefusesAndItsStreamsAreSevered 15014 / 11; ANodeCutOffTimesOutOnTheWorldsClock 15513 / 512;
  AStallHoldsBytesUntilResumed 15052 / 46; ANodeWithNothingListeningRefuses 15013 / 11. SimStreams 6 of 6.
- clang 19.1.7 with the warning gate, clean. The whole suite is the hosted run on the squash.

## JSON depth: `ParseOptions::max_depth` (2026-12-30, a96152e6)

- Ilmarinen's ask, ruled "Option, keep 32" by the maintainer: `json::ParseOptions::max_depth`, 32 by default; a refusal's why
  says "nesting deeper than N".
- Gates on corvus-jupiter and corvus-mars: Json 9 of 9; the bound not passed to Boost, red only at json_test.cpp 131
  (`build/jsondepth-proof.log`); the default moved to 64, red only at 121 and 122 (`build/jsondefault-proof.log`); clang 19
  with the warning gate, build 0.

## Small task 5b: the order search's reduced key shown sound (2026-12-30, 14f7c50a)

- `ClusterStepOrders.LeavingOutALeftPhasesAsksReachesWhatTheFullKeyReaches`: EveryOrder with the full key and the reduced
  one reach the same states, phases and records (1 to 3 members, two proposers; a pair, three proposers).
- Gates: ClusterStepOrders 3 of 3 on corvus-jupiter; red with the present phase's asks dropped too, at cluster_step_test.cpp
  414 and 419 (`build/orderkey-proof.log`); clang 19 with the warning gate, build 0. The first build failed on a `?:` of
  `Bytes` and `nullopt` (bf35cf70 mended it).

## Audit fix 4: B4, B5, B6 and B8 mended, and the held answer's contract (2026-12-30, 18e3d19e)

- B8: `ChangeCame::breaks_the_fence` (chain_driver.cpp) also refuses a setting that takes a held fence to nought. A fence
  of nought still holds (DECISIONS.md 345), so a first fence that cannot hold is refused by the no-longer-hold clause, and
  a list that does not hold may be mended. B4: dannan-node, dannan-bench and run_node_program stop the node and end its
  io on every way out (no red possible; the maintainer's ruling). B5 in CHANGELOG; B6 in administrators.h; the held
  answer's shed callbacks' thread in scheduler.h, with a test.
- Tests: ClusterChainDriver.ASettingThatWouldTakeTheFenceAwayIsRefused, and one in net_scheduler_test.cpp.
- Gates: the first batch failed 2 of 3915 from the first B8 mend, which counted a fence of nought as not holding;
  03fb9aba corrected it. Three breaks, each red only in its own test (30 of 31 ClusterChainDriver passing): (a)
  fence-to-nought made false, 489 and 491; (b) no-longer-hold dropped, 456, 457 and 471; (c) `held` made true, 505 to 507
  (`build/fix4-proof.log`, `build/fix4-breaks2.log`). A first form of (a) and (c) failed to compile (an unused
  variable) and proved nothing. Whole suite 3917 of 3917 on corvus-mars (release, warnings as errors, on the branch
  before fix 3; the two touch no file in common); clang 19 whole tree, 369 objects, build 0. Hosted run 52732655255 on
  51f1c175, fix 3 and fix 4 together: every job green, release 3921 of 3921 on x86-64 and on arm64.

## Audit fix 3: a wait's cancel mended at its cause, and a node's clock waits ended at stop (2026-12-29, e93cfbde)

- `TimeWait::poll()` read its source unlocked while `cancel()` or `expire()` returned (the ASan finding dc549b32 had only
  widened the contract over); a `_looking` mutex makes both wait out a look in progress. `Node::stop()` left the waits
  `Node::after()` had begun (five per node) running on the clock; the gate now keeps them, stop() ends them, and an after()
  past the stop is refused.
- Tests: TimeWait.ACancelReturnsOnlyAfterALookAtTheSourceHasEnded, TimeWait.AnExpireReturnsOnlyAfterALookAtTheSourceHasEnded,
  Node.AStoppedNodeReadsItsClockNoMore, Node.AStoppedNodeBeginsNoWaitOnItsClock.
- Gates: three breaks red where meant (contract_time_wait_test.cpp 366, 374; node_test.cpp 1596, 1619, 1622, 1623;
  `build/fix3-breaks.log`); named green 16 of 16; whole suite 3919 of 3919 on corvus-jupiter (release, -j2); TSan
  `TimeWait.*:Node.*` 144, no reports; clang with the warning gate clean. Two open points went to the pool.

## Audit fix 2: the list kept only when told to, and the pair writes checked exactly (2026-12-29, f1d902ae)

One squash of feature/audit-chain-fixes, on 6d06b61b's findings. `cluster.list` (`NodeConfig::keep_list`, off): without it no chain, operator key,
desk or port file is built, the list's messages are refused `no_list`, found_act()/leaving()/chain_view() throw, found_at_each_start is refused.
node_test's pair writes check the evidence names the first member exactly once; the 64 MiB write's "B votes first" precondition is gone;
reach_paths_test counts the relay's circuits against the ends' asks (2 or 3 by which end asks for CONTROL first, said in the test). The incarnation
floor and `leaving.free` are named for what they are; the even-set quorum change is in Decisions (92f55bb7), accepted by the coordinating session.
New: NodeOperator.ANodeNotToldToKeepTheListBuildsNoneOfIt, NodeOperator.AFounderAtEachStartKeepsTheList, the cluster.list toggle in NodeSettings,
ClusterChainMember.ANodeSeatedAgainAboveItsRetirementHoldsItsSeat (new function and a guard, so no red first; the guard's red is its break: with
chain_member.cpp:31 dropped it alone failed, at its two checks, 24 others passed). Gates on a Pi: gcc release -Werror, whole dannan_tests 3915 of
3915 on the final tree (an earlier run, 3914 of 3915, failed only the settings count the new key raised); clang whole tree with the warning gate,
build 0, and the relay test's later change compiled with clang, build 0. Hosted: the develop push of f1d902ae (followed below in ACTIVE.md).

## Audit of the Opus 5.6 window (2026-12-29; a record, not a landing)

The maintainer stopped all work at about 13:40Z and ordered an audit of what was done on that model (2026-12-26 17:30Z to 2026-12-29 12:56Z,
confirmed from the session's transcript). It was read only, from git, the hosted logs and the run logs; reported to the coordinating session in two
parts. Clean: the history rewrite (every tag's tree equal; develop's trees differ only under TODO/), the one granted force push, no branch
deleted on GitHub, no test removed, skipped or disabled, no gate narrowed. Findings, each to be fixed in "Resume here"'s order: the 4.7 model breaks
at three rounds and its order check was weakened in 047ae7e7; 6d06b61b's quorum change unsaid and its tests loosened; 77fcc7ba's run-up hiding a
divergence; dc549b32's mend by fixture order; several gate records overstated (C1, C3, C6 to C9) and six hosted reds or cancels not reported
(52040980308, 52041773312, 52118430585, 52224375928, 52431628439, 52297550593). Gate counts recorded in the window are not trusted until re-gated.
Corrected (fix 5): C1 (dc549b32's mended runs, three failed), C3 (the fence's ASan, 32 of 233 seen), C6 (quiet from each's seed counts, no
log), C7 (split heal's times, no log), C8 (use-after-move, 317 sources, not 319), C9 (goodbye's wiring, four of eleven red), and 281f2153's
ASan count (no log), each in its own entry. The hosted runs, read by `gh run view`: 52040980308 (5c3ff092, the lone-genesis and split-heal
landing) docs (x86-64) red; 52041773312 (922f97b7) cancelled; 52118430585 (c05ac55c) cancelled, no jobs; 52224375928 (6d06b61b, steps 1 and 2)
tsan (x86-64) red, both asan cancelled; 52431628439 (381a4c6a, the sim-served branch) deb (x86-64) red; 52297550593 (dc549b32) asan (x86-64) red.

## Step 4's first part: placement over the list, and what a node runs in the list (2026-12-29, ef3a4732)

`cluster::place` (`dannan/cluster/place.{h,cpp}`) gives a set's members from one version of the list, by weighted rendezvous in whole numbers; it moves
nothing yet. `NodeConfig::systems` declares what a node runs; the founding's and the join's record carry it, and `cluster/declaring.h` proposes a `system`
record where the declaration has changed at a start. Not in it, each waiting for a ruling: failure domains, the spread, the end of `all_publish`. Moving sets
by placement goes with step 5 (Decisions, 2026-12-29).

Gates, on 59573ac3, whose tree outside TODO is the landed one: the whole suite on arm64 3912 of 3912, build 0, docs 0; ASan over the simulated nodes, the
declaring, placing and leaving tests 188 of 188; clang with the warning gate, whole build 0; hosted CI's `check` and `tidy` run on a Pi, both exit 0. Breaks:
17 of 17 red for placing; for declaring 12 of 13, the 13th (the seat not looked at) found to repeat its member's rule, so the second look was removed, and
breaking the member's rule turns that test red. TSan and x86-64 are the hosted run's, 52522383237.
Two points the audit found (2026-12-29, C9): the clang run's claim was taken at 10:45Z, before 59573ac3 existed (10:46Z), so which tree
it compiled cannot be told from its log; and `check` reported 588 of 589 files formatted with exit 0, which nothing explains. Neither is proven.

## The several-keys model before its seventh break (2026-12-29; a record, not a landing)

Moved from the plan as it stood. The branch has not landed, and these figures are of rules since changed: they show nothing of the final one.

  **THE FIFTH BREAK OF THE RULE (2026-12-29, three rounds, xA+wB,wA,xA+wB, model-run27.log): a decided value is lost.**
  A member drops a removal's record (its ballot floor rises to 3); the same removal reaches it late at its first ballot, 1, and is
  taken, as 4.7 says; it then holds something, so the floor no longer binds it, and it takes a held-up accept at ballot 2, deciding a value beneath
  the one decided at 3. **The mend, under proof:** what a member takes at a key where it held nothing leaves it promised there at no less than
  its floor (mutation `taken_below_floor_unbound`, with the trace as its case: broken with the old wording, refused by the mended rule).
  **THE SIXTH (the same assignment by that mend, at 40471511 states, model-run28.log):** after the late record at ballot 1 the member LEARNS the old wA at
  ballot 2, below its floor, and shows a removed value beside the other key of the offer that removed it. **Mend, under proof:** a removal's record held below
  the member's floor came late and is nothing: the floor binds there as at a key where nothing is held (mutation `late_record_lifts_floor`; its case is broken with the old wording and refused by the mended rule, model-run30.log). The four cases of the three-member build hold on the twice-mended rule (4 run, 0 not as worked out). **EVERY FIGURE BELOW IS OF THE RULE BEFORE THESE TWO MENDS and is
  run again before it counts:** that assignment, xA+wB,wA,xA+wB, given up at 60 million states with 0 broken (model-run30.log): past where the fifth and
  sixth breaks showed, but a sweep that gives up is no evidence, so it is run again
  to its end by a build that keeps each state as the numbers of two shared halves (exact, in the same order; COMMITTED on feature/several-keys-model on 2026-12-29: run 32 gave the same four counts by the
  old store and the new, 4270831, 20000001 given up by both, 13490 and 432814; the largest two-round assignment, xA+wB,xB, to its end: 25333289 states, 0 broken, 0.76 GB); run 32 goes on with that
  assignment, to at most 400 million states (`build/model-remote32.sh`, model-run32.log); three rounds in hundredths (model-run31.log), the CI step,
  which holds every two rounds and the mutations (DONE on the twice-mended rule, model-ci3.log: ran to its last mutation, no sweep broken or given up, 25 mutations found, 6 shown by their cases, one not broken as a second rule guards its fault; the exit code itself was not logged); then the carried store, the late start and the wide runs again.
  Four breaks before it, each trace read by hand:
  (1) an accept already taken is taken again at exactly the floor after its record's drop: the exception is to stand
  only while that accept has not been taken; (2) a REMOVED VALUE COMES BACK: a member answers a round with the old
  value, takes the removal, and another that saw it hold the removal drops the record and answers the same round
  with nothing: being seen to hold a removal is to carry that member's highest promise, its floor included, and the
  drop raises the floor to the highest of them; (3) a learning at exactly the open floor is refused where its accept
  is taken: it is to be taken as the accept is, whole or not at all; (4) a member told an offer is decided is to take
  a later copy of it as whole. One more was the model's own fault, not the rule's: a told removal brought the offer's other keys
  whatever the floor; it is to bring them only as the giver holds them now. Each case that broke now passes, but
  that one ran out of its minute before its end; each old wording is a mutation. The two-round sweep then
  stopped at `no_one_order` by xA+wB,rA+wB: read by hand, the checker's fault and not the rule's (a read of nothing
  made after a removal's record was dropped was placed only before the removal). The checker now searches for a full
  order before it calls a skew (047ae7e7), and a run shows both sides: that case has 408257 states and 0 broken, and
  the true skew (`read_key_not_accepted`) is still caught. The two-round sweep on the mended checker (run 9):
  23 assignments, 26498631 states, 0 broken, 1 given up (xA+wB,xB, past 20000002 states).
  **The restored member of entry 110 is in (`--restored`; run 10, 2026-12-26):** two rounds wA,xA 13490 states and three
  rounds wA,xA,wA 5297981 states, 0 broken; its mutation `restored_seat_from_copy` is found broken in 1550 states.
  **The seven changed rules a sweep did not find (2026-12-29):** three are shown by hand-worked cases (`--cases`, model-run15.log):
  `drop_counts_offer_not_whole`, `rule_a_without_names` (5 rounds), `drop_counts_lower_ballot_copy` (5 members). Three are found in seconds over one named
  assignment (model-run16.log): `learning_refused_at_floor` by xA,rA+wB; `tell_ignores_floor` by xA+wB,xB; `accept_at_floor_again` by wA,xA+wB, ONLY
  together with `known_offer_taken_unmarked`, which holds alone there (alone, the first held over wA,xA,wA and wA,xA,xA, 4.8 and 6.5 million states).
  The seventh, `seen_outlives_incarnation`, is not found broken. With the restored seat starting in a step of its own (`--late-start`, model-run18.log) it held to
  the end over wA,xA,wA (5361342 states) and wA,xA,xA (7707362). By hand, not by a run: a new seat that starts from its opening guards the same fault
  (that clause's own mutation breaks). It stays in the rule; `--all-mutations` names it as guarded and does not fail (model-run20.log).
  **The unchanged rule over those assignments (model-run15.log):** 0 broken by xA,rA+wB (452323), xA+wB,xA (764198), wA,xA,wA (3545595) and wA,xA,xA
  (5044930). **xA+wB,xB, given up until now, is explored to its end: 33093073 states, 0 broken, 4 GB (model-run19.log, a build for two rounds).** With the 22 other
  assignments (model-run9.log) that is every two rounds of removals.
  **Every mutation, one at a time (model-run17.log, before `--late-start` was added):** each of the other 29 is found broken, shown by its case, or is the rule itself.
  **The step in hosted CI is written** (`tools/ci.sh model`, the build for two rounds, ci.yml's job), and runs on a claimed Pi (claim model-ci, build/model-ci.log): not
  proven until that ends with exit 0 (this said it did, on the twice-mended rule, by build/model-ci3.log; that log has no exit line, so the exit is unproven, audit 2026-12-29). Dannan's warnings are on and clean; `-Wsign-conversion` is off for the whole project, so its warnings are no task.
  **The carried store is written** (feature/several-keys-model, model-run22.log): over wA,xA the rule holds to the end (126585 states, 0 broken) and
  `drop_while_opening` is found broken in 14602 states; over every two rounds of removals 0 broken in 21 of 23 assignments
  (89571329 states), xA,xB and xA+wB,xB given up at 20 million (the longer run was stopped: it was of the rule before the mend); the changed rule is found broken over wA,xA,wA too; the rule over it was given up at 45 million (0 broken, NOT shown). **How:** `--carried` (with it `--restored --opening-in-steps`). The seat that ends keeps its store as it was at that moment. The opening
  is over the two others (the store not counted), or, one of them being gone (the design's case (b)), over the store and the one left: checked in every state, and the
  reseat takes that set too, both other seats starting fresh from the level. A member that has not yet learnt that the seat ended may still drop a record by the ordinary rule (every member
  seen, the ended one included); `drop_while_opening`, which counts the ended one as seen, is found broken by Dagda's schedule. **Entry 117 runs:**
  `--opening-in-steps` makes the decision that ends a seat, the opener's reading of each member and the opening steps
  of their own; two rounds wA,xA 126578 states, 0 broken; three rounds wA,xA,wA 20000002 states, 0 broken, given up at the limit; its mutation
  `drop_while_opening` is found broken in 2562214 states. **The opener's digest of records
  is shown** by a case over five members (`opening_misses_records`, model-run24b.log): broken with the change, held by the rule; over three members the change does no harm.
  **`--late-start`, every two rounds of removals (model-run18.log):** 0 broken in all 23 assignments, the largest, xA+wB,xB, 42342480 states, 5.2 GB (build/model-run25.log).
  **On the twice-mended rule (2026-12-29): the assignment that broke, xA+wB,wA,xA+wB, is explored to its end: 92486257 states, 0 broken, 1.8 GB, 2421 s
  (model-run32.log).** The carried store runs again with room for 200 million states (model-run36.log, claim model-carried); after it the late start.
  Then: three rounds in parts; restarts with more time; `--explicit-close`; the wording of
  4.7; and the result to Dagda and the coordinating session.

## A handler is told when its request arrived (2026-12-29)

a83ecb30, one squash of feature/request-arrival; asked by Dagda. `Answer::arrived()` is the time the header of the request's first fragment was read, on the node's own clock, so before the waits for memory, for the
other fragments and for a worker. `WireFragment::arrived` and `Frame::arrived`, both optional and last; a frame submitted without one counts from its submission; `Answer::to(reply, arrived)` for a transport
that delivers requests itself. A handler that takes only `const Message&` is told nothing: `bind_deferred` is needed. Nothing changes on the wire. It narrows an overrun and does not close it.
Seen red, then green 8 of 8; five break rounds each red by its own tests. Gates on the code that landed: whole suite 3885 of 3885, build 0, docs 0, clang 0, check 0, tidy 0; the simulator's, session's,
scheduler's and assembler's tests under ASan 342 of 342. Hosted run 52487833453: 16 of 16 jobs.

## The retained-memory ledger refuses what can never fit, and says why (2026-12-29)

2f437225, one squash of feature/ledger-refusal. A loader or speculative request above its class's budget ends at once with `never_fits`, where it waited to its deadline or for ever; so does a waiter that a raised
floor leaves no room for. `MemoryRefusal` through a last optional parameter; `never_fit_refusals`, `deadline_waits`, `stopped_waits`, `cancelled_waits` counted apart; `ClassWaits::Outcome::gave_up` is gone.
`try_acquire()` and `Budget::reserve()` have idle memory shed first for loader and speculative work; callers that hold a lock use `try_acquire_under_lock()`, so that no callback of a program's runs there.
Seen red on the old code: 7 of 74; every break round red as meant. Gates on 4e534942, the same outside TODO: whole suite 3878 of 3878, build 0, docs 0, clang 0, check 0, tidy 0. Hosted run 52472950183: 16 of 16 jobs.

## Step 3: the fence on the cluster's list (2026-12-29)

a91c331e, one squash of feature/fence. Each member keeps a lease on the list (`cluster::Fence`, held by `ChainMember`), renewed by the members' answers and over within the fence time of any record that ends its
seat. Fence time a third of `dead_after`, guard twice that, the list's heartbeat at most a quarter of the fence time; a founding that cannot carry it is refused as `settings_unfit`, with figures.
`Ports::boot_time`, with no default, tells the lease by a clock that counts suspension. Nothing is decided under the lease yet; contract 2's `cut_off` state is step 7's.
Named proof 520 of 520, every break round red as meant. Gates on 52b77409, the same outside TODO: whole suite 3861 of 3861, build 0, docs 0, clang 0, check 0, tidy 0; the simulator's, the founding's,
the fence's and `AcceptLives.*` under ASan: 32 of 233 seen passing here (16 and 16, build/fence-asan-rest.log). The other 201 are a script's count, on the Pi, of a run its own time
limit killed; no gtest line of them was kept (corrected by the audit, 2026-12-29: this said 233 of 233). Hosted run 52472901777: green.

## Wire version 5 alone (2026-12-29)

761c66b4, one squash of feature/wire-5. Since step 2 a node counts an even set by another rule than builds of develop that also spoke version 4, and two nodes that count one set by different rules could each
decide a different value: they are refused at the handshake, by name. A version over a rule bit (Decisions, 2026-12-28). The names page's flag for an accept on its way, new in 4337915c, cannot be read by
version 4 either. No release spoke 4. The operator's loopback route has its own version, untouched. Seen red on the old code: 7 of 35, each on the version. Gates on the commit that landed: whole suite
3824 of 3824, build 0, docs 0, clang 0, check 0, tidy 0. Hosted run 52454256747: 16 of 16 jobs.

## An accept lives to its change's deadline: the silent second member (2026-12-29)

4337915c, one squash of feature/accept-lives. A call that had moved nothing in its first round (250 ms) was cancelled, so a slow dial lost the accept, and each pass that brought the debt began again at the
same first round. An accept now lives to its change's deadline; the round only decides when others are tried, and prepares and fetches keep it. With it: a names page tells which names have an accept on
its way, so a pass does not send them again; a change that first finishes a move holds its own accept back; a finished move's accept that is asked for whole is answered, by its kept attempt
(`Run::sent_whole`), and is not sent whole to a node that has promised above it; a committed change's quiet wait is taken back once more than half hold the value. `taken_since`, which guarded nothing, is
gone. `Agreement::Call` returns a `contract::Cancel`. LEFT: a write begun at the other member after its page was read, on a name already behind, may still be doubled.
Seen red: 8 of 129 with the old rule back; every break round as meant, round 11 only together with 10, the case being guarded twice. Gates: with the relay mend merged in, whole suite 3824 of 3824,
build 0, docs 0; clang 0, check 0, tidy 0; the simulator's, the founding's and `AcceptLives.*` under ASan 192 of 192 (before that merge, which changed tests only). Hosted run 52454198381: 16 of 16 jobs.

## The relay tests wait for a CONTROL path (2026-12-29)

0b9be8e1, one squash of feature/relayed-path-waits; tests only. Hosted run 52431628439 was red in deb (x86-64) on `LevelZero.ARelayedPairMovesUpToAPunch`: no path from A to B just after a relayed call was
answered. Two nodes may each open a CONTROL path to the other at once; they keep the lower id's, and the higher id's own is retired before it has admitted the other, so for a moment it has none. Calls
wait through that. Forced by making the admission 300 ms late: 4 of 30 runs red at the same line, the call answered in all. A new test,
`LevelZeroWaits.ACallBetweenTwoRelayedPathsWaitsForTheOneBothKeep`, holds the gap open and is red when an admission serves no waiting call. The four tests that read the path once now wait for the same
path, no bound raised; 30 of 30 each with the gap widened. Hosted run 52446784590 green, 16 of 16. Gates: whole suite 3800 of 3800, build 0, docs 0; clang 0, check 0, tidy 0.

## Simulated nodes write the served-spaces record (2026-12-29)

751c9b07, one squash of feature/sim-served-record. Left by the founding mend. `SimNodes` starts each node as a new node of this build starts, its record of served spaces written, so its spaces are held until
the record is named and acknowledged. Five tests went red, none a product fault: two want a node of an earlier version and now ask for one (`drawn_by_an_earlier_build`), two began a change before the
space's gate had opened, one read an advert before it had come. ASan then found a fault of the simulator's own, older than this branch: an `Answer` dropped untold at the world's end replied through a
network already destroyed. That reply now goes nowhere once its node has stopped (TODO/2026-11-15-simulation-harness.md).
`SimNodes.AnAnswerLetGoAfterItsNodeStoppedIsNeverSent` is red without the mend, alone of 33. Gates: whole suite 3799 of 3799, build 0, docs 0; clang 0, check 0, tidy 0; the simulator's and the
founding's tests under ASan 170 of 170. Unreported until the audit (2026-12-29): the branch's push, 381a4c6a, ran hosted run 52431628439, deb (x86-64) red.

## A step on a set with no member ends unanswered (2026-12-29)

5cf124ab, one squash of feature/empty-set-step. Found by reading for every place an empty or unserved set reaches a function that throws on the host's thread, as the coordinating session asked;
this was the one hole. `Agreement::txn_finish()`, where no node serves the slot of the transaction's record, gave the empty set to `ReplicaSet::of`, which threw on the transaction's strand and
out of the io context. The step now ends unanswered, by name, on the caller's executor; an earlier silence is still told as unknown. Read and clean: the sweep, `transact()`, `txn_begin()`,
`Admission`, `Registers`, the wire's decoder, `RosterKeeper::place()`, a founding record, `seed()`, a recovery between unfounded nodes. `change()`, `read()`, `transfer()`, `forget()` and their kind
refuse an empty set on the caller's own thread, by contract.
`Registers.FinishingATransactionWhereNoNodeServesItsRecordSaysSo` is red with either half of the mend out. Gates: whole suite 3798 of 3798, build 0, docs 0; clang 0, check 0, tidy 0.

## The merge class's convergence is judged after a quiet command from each node (2026-12-29)

77fcc7ba, one commit of feature/quiet-from-each. A test's fault, older than the branch that showed it. In a merging store a command that FAILED may leave its own element on a minority of nodes;
one quiet command from another node need not learn of it, and the store rightly keeps it. No acknowledged write was concerned. This said that of 3000 seeds 48
differed on develop, 38 on the silent member's branch, and 0 of 3000 after; no log of any such sweep was kept, so those counts are unproven (audit, 2026-12-29). The simulation now
runs a quiet command from each node before it compares them, the expectation unchanged, and the broken reducer still refused. Tom's ruling since: undone, the one-command check restored to fail openly (ACTIVE.md). Gates: whole suite 3797 of 3797, build 0, docs 0; clang 0, check 0, tidy 0.

## The simulator tells no dial after its node has stopped (2026-12-28)

676a8bd2, one commit of feature/sim-dial-end. Hosted run 52370727055 (5bac3f8a) was red in tsan (x86-64) and both asan jobs, all at one freed read in
`SimFounding.ANodeDownAtTheActOrJoiningAfterTheFounderLeftAdopts`. The simulator's fault, not the product's: `SimTransport::place()` alone told a dial "connect timed out" without asking whether the
calling node still stood. Older than the founding mend, whose changed schedule reached it. `SimNodes.ADialWaitingWhenItsNodeStopsIsNeverTold` is red without the check, green with it.
Gates: whole suite 3797 of 3797, build 0, docs 0; ASan 270 of 270 and TSan 270 of 270 of the Sim, founding and node tests; clang 0, check 0, tidy 0.

## A cluster founded live serves at once: the registers' genesis set (2026-12-28)

5bac3f8a, one squash of feature/registers-genesis. Found by Nightcap at f84d4f5f. `agree::Registers` copied the genesis set as it was made, so a node running when
the cluster was founded kept an empty one and served no space until restarted. The registers ask the agreement at each use (Decisions).
Found on the way: (1) a call on a space nobody serves yet handed an empty set to one that throws at the host; it answers "not served" on the caller's executor, in a transaction and
the founding step alike. (2) A scheduled node, the simulations' kind, never started its served-spaces gate, founding or roster driver, so no simulation had run a real gate; it does now.
(3) `SimNodes.AForwardedCompareAndSetOverSlowStores...` held every forward, the node's own roster calls among them; it holds its own space's by their bytes, expectation unchanged.
The same pattern was looked for in agree, placement, cluster, membership and node.cpp: none found. `Node.TwoNodesFoundedLiveServeTheirSpacesWithNoRestart` is two real nodes.
Red on the old registers: 3 of 13, the three new tests; three break rounds each red. Gates: whole suite 3796 of 3796, build 0, docs 0; clang whole build 0; check 0, tidy 0.
Hosted run 52370727055: red in tsan (x86-64) and both asan jobs, one and the same fault of the simulator's own (a dial waiting when its node stops); mended on `feature/sim-dial-end`, see the plan.


## The lost goodbye: the owner's last word (2026-12-28)

1e28a896, one squash of feature/stamp-once. An owner's direct copy could replace a held one stamped ahead of this node's clock, so a node that had said
goodbye was put back by its own older copy, offered as a session opens and at each ping answered. A direct copy is outdated now when its session began no
later than the owner's last direct word was heard and its stamp is older (Decisions; `Membership::observe()`'s third parameter, `net::Established::began`).
Six `LastWord.*` tests, the old rule failing 5 of them; each part's break red; 11 wiring tests of the server, the client and the log, green; with each part out,
four of them red, not each (server 1 of 4, client 2 of 4, log 1 of 4: build/goodbye-breaks.log; corrected by the audit, 2026-12-29). Gates over the merged tree: whole suite 3791 of 3791, build 0, docs 0; clang whole build 0; check 0, tidy 0. Hosted run 52340530214: green, 16 of 16. Known bound: a hello made before the goodbye whose connection is taken after it was heard counts as later.


## The owed pass between real nodes: a page of names in any class (2026-12-28)

799ea38f, one squash of feature/owed-travels. An owed pass begins with `agree_names` in the speculative class, and the route table let that type and its reply
travel as control alone, so the session refused it before a byte left. Between real nodes no owed pass ever worked: one accept the second of two missed was
missing for good, and each later write was refused there as behind. That is what the 64 MiB test showed on hosted ASan (run 52297550593). Both types are `any`
now (Decisions). The simulated network had dropped the class and asked no route table; it keeps to the real one now and fails a test for a type it refuses.
Red on the unmended library: 15 tests, 400 passed; then `Node.WhatTheSecondOfTwoMissedIsBroughtToIt`, corrected, for the right reason. One reply broken:
`RouteTable.EveryReplyMayTravelWhereverItsRequestMay` and two more. Gates: whole suite 3781 of 3781, build 0, docs 0 (NO other type refused in it); clang whole
build 0; check 0, tidy 0; ASan 36 of 36, the 64 MiB test among them (4.6 s).
Hosted run 52323815502: 16 of 16, develop's first green since step 2.
A test's cost went with it: `Simulation.AReplicaThatMissedACommitIsReachedAgainByLaterChanges` ran a million events per drain, since an owed pass keeps a timer
going (561 s in hosted ASan); bounded in the world's time, 32 ms, 74 of 74 named tests after it.


## The reds after step 2: the search's cost, the owed rule, and clocks that ended too soon (2026-12-28)

281f2153: `ClusterStepOrders`' search has an exact, smaller key (1,431 s under hosted ASan before; 27 s under ASan on a Pi after), and a write held by
exactly half of an even set is owed to the set until more than half hold it (Decisions). Gates: whole suite 3778 of 3778, build 0, docs 0; clang whole
build 0; check 0, tidy 0; ASan over both causes' tests (no log of it was kept: unproven, audit 2026-12-29); TSan `ClusterStep*` 15 of 15; seven breaks red as meant. Its hosted run 52262970419: 14 of
16; asan (arm64) red for a test clock that ended after its io context, asan (x86-64) for the 64 MiB test, which this did not cure (ACTIVE.md).

dc549b32: a moved test clock ends before the io context its waits post to, and what `Ports` names outlives the io context's threads (Decisions; the header,
the guide and the upgrade notes say it). Four tests, each red under ASan and UBSan with the look or the post held in place. Not each green with the mend, as this said: mended runs
hold-new-12 and hold-new-13 (run 1 each) failed `Node.NodesJoinWhileAdvertsChangeAndNothingIsShared`, and poll-new run 1 failed it and
`Node.ARestartOnASharedIoContextLeavesNothingBehind` (build/hold-proof2.log, build/poll-proof.log); unreported until the audit, 2026-12-29.
The mend itself was ruled not the fix: fix 3 of the audit (ACTIVE.md) mends `TimeWait` at its cause. Its hosted run 52297550593: asan (x86-64) red.
Of the third's six held runs, two caught a look (one each order, as meant) and four say nothing. The 64 MiB test says what each end answered when it
fails. Gates: whole suite 3779 of 3779, build 0, docs 0, check 0, tidy 0, all before one last failure-only line of a test; with it, clang whole build 0 and that
test passing.


## Steps 1 and 2 of the cluster design: the deciding half and the list's chain (2026-12-28)

6d06b61b, one squash commit of feature/list-chain, which held feature/deciding-half and feature/lost-list. Step 1: a set of even size also
decides with exactly half of it where that half has its first member (`cluster/deciding.h`); `ReplicaSet::majority()` is gone. Step 2: the
cluster's list as a chain of records each decided by the members before it, the found act, joining, silent and retired members, standing down,
a lost disk's new seat, `list-held`, the operator's loopback route and `dannan-operator`. Step 1 waited for what keeps older nodes out:
wire version 4 alone is spoken, so a 0.15 node is refused at the handshake. A develop pin from before this commit speaks 4 too and counts
the old way: the two are not to share a cluster (told to the coordinating session).
Gates, on the Pis, at 25c3eb69: whole suite 3769 of 3769 (build 0); docs target 0; clang compile with the warning gate, whole build 0;
`check` 0; `tidy` 0 over 361 sources. Break rounds: every test meant to go red red, in the chain's, the owed, the lost list's and the core's
22 rounds; weak tests and wrong breaks were mended, none explained away.
Found on the way: `Node.ARestoreRecoversASpaceItsRecordNamesFromItsPeer` failed by chance. Ids are random, and the first of two that lost its
state may have decided alone, so its recovery is refused, rightly. The test predated the rule; the order is now chosen and both are tested.
Its hosted run 52224375928: tsan (x86-64) red, both asan jobs cancelled; said only in ACTIVE.md at the time (audit, 2026-12-29).

## The use-after-move gate (2026-12-27)

f3f1c866, one squash commit of feature/use-after-move. `tools/ci.sh tidy` runs clang-tidy's `bugprone-use-after-move` over the whole
tree as a hosted job and any hit fails it; no suppressions. Fourteen places beyond the roster keeper rewritten so the move and the use
are on separate paths (admin/api, cluster_administrators, sign_on; agree/agreement, file_store; contract/completion.h; net/client (two),
scheduler; reach/paths; supervise/command). Gates, on the Pis: the step itself RED on roster_keeper.cpp alone with the old by-value
signature (exit 1, its five uses named), green on that file as mended, and the whole tree at ZERO, clang-tidy over 317 sources, in 36 minutes (corrected by the audit, 2026-12-29: this said 319 of 319; the step names 328)
on two cores; clang compile with the warning gate, whole build 0; docs target 0; whole suite 3499 of 3499 (build 0, tests 0).
Hosted run 52171261270: 16 of 16 jobs green; the `tidy` job took 8 minutes of its 60.

## The roster keeper's lost reasons (2026-12-27)

7075ae8b (code in 3a1b90f9). Hosted run 52140788617 of 357414ac: 10 of 15 jobs green, the five x86-64 test jobs red on
`Node.AnUnfoundedNodeSaysWhyItsRosterWaits`, green on arm64. Cause, in the product: `roster_keeper.cpp` built a failure's words from
`outcome.why` in the same call that moved `outcome`; gcc makes the last argument first on x86-64. Five messages ended at the colon;
only words were lost. Mend: `failed` takes the outcome by rvalue reference. Red on arm64 too: clang-tidy names exactly the five calls
in the old file and none in the mended. Gate: 195 of 195 (`Node.*:Roster*:Served*`), clang compile 0, docs green. The hosted run of the
mend, 52153804385: 15 of 15 jobs green.

## The acceptor's clock and the unfounded node's words, (c1) and (u1) (2026-12-27)

Two squashes onto develop from feature/acceptor-clock. 14f3e5f0: agreement.h states that an acceptor's votes never depend on its
node's clocks, pinned by `RegistersTxn.AnAcceptorThatIssuesNoStampStillVotes`, and what destroying an Agreement asks of its owner (Kvasir's
case; no debug check, as ruled). 357414ac: a refusal where no node serves the slot begins "the space is not yet founded", and the
founding guide says what an unfounded node logs and that two cut sides can each be founded (Louhi's asking);
`Node.AnUnfoundedNodeSaysWhyItsRosterWaits` asks a real node, as a simulated one starts no roster driver. Gate: 376 of 376 named tests
joined with (g5); with the words removed exactly the three intended red; docs target green; the whole tree clean with clang.
feature/unfounded-quiet is superseded and not merged.

## Develop's clang job mended (2026-12-27)

Red on hosted CI at 3e5fd5e6 and d1c79a57, clang (x86-64) alone. daccafa0 reads the guarded members by name under the lock and renames a
lambda's capture; nothing is suppressed. Gate: all 328 objects with clang and the warning gate, 450 of 450 named tests; hosted run of
468704f8 green, 15 of 15 jobs.

## The rewritten history on the forge (2026-12-27)

The maintainer's own yes, asked for the forge by itself, as the first covered GitHub only. One atomic push, every ref leased against the
forge's own value, exit 0 in 7 seconds: 135 refs forced (131 branches, 4 tags), one new, 61 already equal. Read back: 197 of 197
branches and tags equal GitHub. Nine older branches that only the
forge had were left alone then, and deleted at 16:47Z on the maintainer's own yes: each was in the backup bundle at the same
commit and each deletion was leased to it. The forge and GitHub hold the same 197 branches and tags.

## Reserved shares for background work, (g5) (2026-12-27)

One squash onto develop, d1c79a57, from feature/fair-shares (88fd3762, the same code). The reasons are under Decisions, 2026-12-26;
docs/running.md and docs/upgrading.md say what a host sees. Gate: all 18 rounds of breaks red, 42 names, all owed among them; whole
suite 3497 of 3497, joined with the served gate and the administrators, so the two together have now run here; docs target green. The
coordinating session's conditions are pinned by `DutyShare.ShortBurstsHaveTheirShareOfTheTime`,
`DutyShare.AFloodOfBurstsTooShortToMeasureKeepsToItsShare` and `Node.FloorsLoweredForTheLargestMessageAreSaidAndShown`.

## Administrators kept by the cluster, `UserStore` and the kit's routes (2026-12-27)

One squash onto develop, 0b4bde6e, from feature/user-store (c47931c1). Decisions of 2026-12-26 hold the reasons; docs/guide/admin.md says how a
host takes it. Gate: every test seen red, whole suite 3441 of 3441, docs target green after the comment on `max_user_value`. The served
gate's mend, in files this does not touch, was merged in after that suite: hosted CI is the first run of the two together. By reading alone:
the wiping of a request's body (`append_wiped`, `wipe` in api.cpp) and the IPv4-mapped loopback in `plain()`.

## The history rewritten, on GitHub (2026-12-27)

The maintainer's order: machine names, private addresses and user paths taken out of `TODO/ACTIVE.md` in every commit and
out of one commit message; the commit addresses were right already. 131 branches and 4 tags moved (0.14.0, 0.14.1, 0.14.2, 0.15.0), 26 branches and 35 tags did not; 3192
commits before and after; nothing deleted. GitHub matches the rewritten copy ref for ref. Gate, from the rewritten tree before the push:
whole suite 3338 of 3338, docs target green. NOT reached: GitHub's own refs of two closed pull requests. The forge followed the same
day, above.

## A space served after the gate adopted the agreed sequence recovers (2026-12-27)

One squash onto develop, dec2e328, from feature/served-recover-deadline (d044b458). Its message holds the invariant; (s1), recovery's own
deadline, is in it. Gate: every break red where meant, whole suite 3347 of 3347, docs target green, on the same code.

## `no_space_named`, a new refusal reason (2026-12-27)

Asked by Dagda, 130851d2 on develop: an object put that names neither its heads space nor grace only is refused by this name, the
last of `cluster::Reason`. Gate: the contract tests red without it (2 as meant), 56 of 56 with it (build/nospace-red.log,
build/nospace-green.log); no whole suite here, hosted CI run 52042602034 is its first.

## A restored node recovers by those that answer, a lone one on its operator's word (2026-12-27)

One squash onto develop, f84d4f5f, from feature/lone-genesis-recover (587016e7). Its message holds the invariant.
- What: a node whose agreement store was lost never counts itself in its catching-up read, so a set of two recovers from its
  one peer; a node with nobody to ask recovers only on `RecoverOptions{.alone}` or `cluster.agree.recover_alone`; the mark
  `state/roster-kept`, durable before the roster store's first keep, tells a lost store from a new one; a recovering node's
  proposal is marked, founding passes over it, and it founds nothing.
- Gate: whole suite 3336 of 3336 with develop merged in (build/lone-merged.log), 3335 of 3335 before; reds seen, and three
  breaks red where meant.

## The simulated network ends the calls of a route closed on silence (2026-12-27)

One squash onto develop, d812f818, from feature/split-heal-time (b9412650). Tests only.
- What: the slow heal after a short split, (g6), was the simulator's: it left the calls waiting on a closed route to hang for
  the 30 s exchange budget. The real client ends them at once, and has a test for it now.
- Gate: whole suite 3315 of 3315 (build/g6-suite.log) before develop was merged in, then the simulator tests 197 of 197
  (build/g6-merged.log). This said heals took 27.3 to 27.5 s without the mend and 567 to 594 ms with it, at ten seeds; no log of those times was kept, so they
  are unproven (audit, 2026-12-29). Hosted run 52040980308 on this landing: docs (x86-64) red, mended by the next commit; unreported until the audit.
- Not done: no whole suite was run here on this and the recovery together; hosted CI on d812f818 is the first.

## A replica the fast path left behind is brought up (2026-12-27)

One squash onto develop, 34bf882b, from feature/fast-path-behind (2a01a0b2).
- What: a replica that refuses a fast accept because it is behind sends the next change of those names the full way.
- How old: the test is red on develop without the mend at every seed with three replicas, so the fault is not of the
  deciding half. It is a known fault of the 0.15 line, and has no 0.15 patch: the next release carries the mend.
- Gate: whole suite 3314 of 3314 (build/behindall-suite.log); 102 of 102 named; three breaks, each red on that test.


## The admin kit's short spread, and a page under a base (2026-12-26)

Two squashes onto develop, 52085748 from feature/admin-spread (88c5b710) and 0650a806 from feature/page-base (7dbc96ab).
- What, the spread: `admin::Call::respond_spread(status, body, Spread{held, sought}, headers)`, the header `Tir-Spread` (among
  the CORS exposed ones) and the body's `spread`; a tag in `If-Match` on a merged object is `400 invalid`, naming `If-Held`
  (`*` names no version and goes on).
- What, the base: `http::Router::add_last`; `http::RouteOptions::accept` (named types only) and `dot_names`;
  `http::StaticSiteOptions::page`, a `SitePage{base, placeholder, reserved, missing}`; `admin::ApiOptions::base` and
  `admin::RouteOptions::at_root`, health and ready staying at the root. A site without `page` looks files up as before.
- Gate (release build, one build machine, at 7dbc96ab, which holds both): 443 of 443 named tests, then the whole suite once,
  3271 of 3271 PASSED. Three rounds of deliberate breaks over the named tests: 7, 11 and 19 FAILED, among them the tests of
  what each round broke; every break changed its file, and the files were put back (build/kit-breaks.log).
- Not done: the branch was made before the cluster contract's headers landed, which touch none of its code files; hosted CI
  is the first build of the two together.

## Every local branch on both remotes (2026-12-26)

- **Pushes done (2026-12-26, 21:12Z):** every local branch is on both remotes, unforced. The 195 commits never public before
  (merges included, 545 file versions, each searched whole) held no machine name, cluster address, key or attribution line,
  so nothing was rewritten. Nine names held another version on the forge and went up as `<name>-local-20261226` on both:
  dependabot's checkout-7, audit-batch2, audit-config, audit-membership, audit-supervise, buffer-pool, zlib, pin-c536e4a
  and verify/0.11.0-batch. The older forge copies are untouched and only there; deleting them is the maintainer's call.

## The second contract's first headers: build step 0 (2026-12-26)

One squash onto develop from feature/contract-2 at d480f30e. Headers only, nothing that built before changes.
- What: `dannan/cluster/`: `founding.h`, `list.h`, `cluster.h` (the Cluster, Clock and Operator ports), `reason.h`,
  `standing.h`, `registers.h`, `transaction.h`, `handover.h`, `store.h`; `dannan/test/cluster_contract_test.cpp` holds
  the headers' own logic and a fake of every port.
- Gate (release build, one build machine): no compile error; the first run of `Cluster*` had 55 PASSED and 1 FAILED,
  `ClusterEvents.TheNewestKindIsLast`, whose numbers were miscounted in the test (the header has 23 and 24); corrected, then the
  whole suite once: 3282 of 3282 PASSED. The branch was made before the last fixes on develop, which touch none of its
  files; hosted CI runs the two together.
- Not done: the tests were written after the headers' logic, and the run that breaks each covered line once is owed;
  the documentation build was not run on the branch (hosted CI's); the store port gets its part for an offer
  over several keys after the model of 4.7 passes; Kvasir is to judge `TxnState::lost`.

## A waiting node says why once (2026-12-26)

One squash onto develop (60208349) from feature/quiet-waiting at 226a30e2: Aonbharr's report, Dannan's defect, a
live fix.
- What: a node of a cluster not yet founded wrote two lines a second for as long as it ran (about 32 MB a node in
  seventeen hours), each ending in an empty reason. `placement::RosterDriver` now says a step's reason once and
  again only when it changes (the reason last said is kept for the step under way and cleared when it is done);
  `placement::ServedGate` does the same for the read of the agreed sequence; the tries go on as before and
  `standing()` and `refused()` keep the newest reason. `agree::Registers::apply()` and `names()` answer "no node
  serves slot N yet" for a set with no member, where they appended the last member's refusal and there was none.
- Tests first, seen to fail on a build machine before the mend (4 FAILED, 22 PASSED of the named run; the tries
  were counted and went on, the line counts failed): `RosterDriver.AStepNotDoneSaysWhyOnceAndAgainOnlyWhenTheReasonChanges`,
  `ServedGate.AReadThatKeepsFailingSaysWhyOnceAndAgainOnlyWhenTheReasonChanges`,
  `Registers.AForwardedChangeWhereNoNodeServesTheSlotSaysSo`, `Registers.APageOfNamesWhereNoNodeServesTheSlotSaysSo`.
- Gate (release build, whole suite, one build machine, run once over this branch merged with
  feature/admin-if-held at 35bc6b2a): build 0, docs 0, 3252 PASSED and 1 FAILED of 3253. The one,
  `AdminSignOnCors.ThePreflightOfTheRouteAllowsItsPostAndItsDelete`, pinned the kit's list of allowed headers without
  `If-Held`; the expected list was corrected (ea985726, that line alone) and the tests of the kit and of this mend
  run again by name: 403 PASSED, 0 FAILED. The whole suite was not run again here; hosted CI runs it on the push.
- Not done: the driver's found step itself goes at build step 2 (a node never founds by itself); sanitizers are
  hosted CI's.

## The admin kit's `If-Held` (2026-12-26)

One squash onto develop (5f86e0c9) from feature/admin-if-held at ea985726: the guard a cut-off node can check,
for merged objects, beside `If-Match`.
- Tests first: red against the stub 4 FAILED; green `AdminApi.*` 66 PASSED; docs/guide/admin.md and the changelog
  say what it does.
- Gate: the same runs as the entry above.
- Not done: the kit's other folded items (admin routing and page base, `Tir-Spread` and `spread` for a short
  spread, `400 invalid` naming `If-Held` for a real tag in `If-Match` on a merged object, every error body with
  `message` and the facts).

## A forget that leaves a value alone: `forget_if_absent` (2026-12-26)

One squash onto develop from feature/conditional-forget at 41e8b416: (g4), Ath's ask, the third of the three fixes
parked at the stop (the maintainer, 2026-12-25: into 0.16.0; 2026-12-26: "Land them first").
- What: `agree::Registers::forget_if_absent(name, ...)` and `agree::RegisterOp::forget_if_absent(name)` (kind 5 on
  the forward's wire): a forget that deletes the name only when it holds no value, and otherwise declines with the
  value that stands in `Outcome::values`, never a bare false. A lock released by a clear and then a plain forget
  could bury a lock another node took between the two; the conditional forget leaves it. Made twice it deletes no
  value, so a forwarded one moves on from a silent member as a compare-and-set does. A transaction's lock declines
  it as it does `forget`. Files: `dannan/agree/registers.{h,cpp}`, `dannan/agree/wire.cpp` (the forward codec takes
  kind 5, with no value and no expected), `docs/guide/transactions.md`, `docs/upgrading.md`, the changelog (the wire
  NOTICE: forwarding is new in 0.16.0, so no released node meets kind 5).
- Tests, written first (`dannan/test/agree_registers_test.cpp`, six): seen red on 2026-12-25 against a stub made as
  the plain forget (five fail for their reasons, the guard passes), and the coordinating session's extra case,
  a repeated conditional forget over a value written after the first, seen red against a second stub (the pass
  made unconditional: the repeat commits over the value). Forced by step, not by timing.
- Gate at 41e8b416 (develop at 21815820 merged in; develop has since gained plan text only): release build 0;
  dannan_tests 3246 of 3246 (3240 and these six); docs clean. Sanitizers: hosted CI on the landing.


## Test callbacks that outlive what they touch: the rest (2026-12-26)

One squash onto develop from fix/sim-outcome-lifetime at 158e9037: the second of the three fixes parked at the
stop. Test files only, `dannan/test/node_test.cpp` and `dannan/test/sim_nodes_test.cpp`; no library change.
- What: since the cancellable schedule, an agreement call in flight when its Agreement goes is answered "the node
  is stopping" at once, on the caller's executor, so a completion can run during a fixture's teardown; a local
  declared after the fixture is gone by then (hosted asan, run 51799279190, LeakSanitizer in
  SimNodes.AnAcceptorThatMovesNothingIsCutOffAtTheRound). The first part, moving each such target above its
  fixture, landed earlier. This is the rest: the holders that had to stay below their node are made safe another
  way (captures by value in APushIsTold, lost_call and AValueStillMoving's map; b_started above the Io in
  NodesJoinWhileAdvertsChange; ARestartOnASharedIoContext arms its meeting after its last early return), and two
  node tests' failure paths end cleanly: an early return in Time.AfterAndACallsDeadlineFollowTheInjectedTime or
  Node.ARestartOnASharedIoContextLeavesNothingBehind left a handler held that the node's stop then waited on for
  ever, so a failing test hung; the opener and a guard that lets the held call go are now declared after the node.
- Sanitizers on a build machine, whole suite: ASan plus UBSan 3240 of 3240, no report. The whole-suite TSan run
  there never finished (the machine went down twice in it); hosted CI runs TSan on the landing.
- Gate at 158e9037 (develop at b9e80d6a merged in; develop has since gained only the session-room test's change,
  in another test file, and plan text): release build 0; dannan_tests 3240 of 3240; docs clean.


## The session-room test drains the write it took (2026-12-26)

One squash onto develop from fix/session-room-drain at 070c642a: the first of the three fixes parked at the stop
(the maintainer, 2026-12-26: "Land them first"). Test file only, `dannan/test/net_session_test.cpp`; no library
change.
- What: hosted TSan had gone red on develop (run 51845769834, x86-64) with a race in the SessionRoom test: a write
  the test had taken was still on its way to the test's hold when the test ended. The test now lets the taken
  write in, waits on the hold's condition until it has arrived, then releases it, so nothing the test took
  outlives what it touches. The other two SessionRoom tests take no write they do not wait for (by reading).
- Red seen on a build machine, under TSan: with the write made late off the session's strand (bc3b04b8; the
  earlier device held the completion on the strand, so the pair's close queued behind it and the test could not
  fail), the test's end FAILED 1 of 3 with the late-news message; with the drain (f3ed7bc4) PASSED 3 of 3, no
  sanitizer report in either run.
- Gate at 070c642a, develop's tip merged in: release build 0; dannan_tests 3240 of 3240; docs clean.


## (g3) The cancellable schedule, in 0.16.0 (2026-12-25)

One squash onto develop, d481f743, from feature/cancel-schedule at 8ad2e5af (Kvasir's finding, ruled by the coordinating
session 2026-12-24, widened 2026-12-25).
- What: one type, `contract::Cancel`, returned by every schedule (`contract::Schedule`, `Agreement::Schedule`,
  `NodeConfig::schedule`, `WorkerPoolConfig::schedule`, `dannan::Time::after`). A Cancel is never empty, safe
  from any thread, after the task ran and twice; once called the task never runs and what it held is let go.
  Completion takes back its deadline when answered; a pool on a schedule takes back its turn at stop() and waits
  for one already running unless called from inside it; an Agreement takes back a change's or a sweep's
  deadline when it ends, and when destroyed brings every wait it holds forward, never drops it (ruled
  2026-12-25), counted by `brought_forward()`. TimeWait::cancel() holds even after the fire, before the
  executor runs. A call in flight when its Agreement goes ends at once with "the node is stopping". No wire change.
- Reds seen on a build machine: CancelledWaits.AChangeEndedEarlyTakesBackItsDeadline,
  CancelledWaits.AnAgreementDestroyedTakesBackEveryWait, Completion.AFinishCancelsItsBookedDeadline,
  WorkerPool.OnAScheduleAStopTakesBackItsBookedTurn, TimeWait.ACancelAfterTheFireBeforeTheExecutorRuns...,
  TimeWait.ACancelDropsWhatTheTaskHeldAtOnce; condition 2 on build/g3-red2 (agree_registers_test.cpp:3184, "the
  call never ended"); under TSan on build/g3-red, WorkerPool.OnAScheduleAStopWaitsForATurnAlreadyRunning
  (heap-use-after-free, worker_pool.cpp:285).
- Guards, green on the old code and named so: WorkerPool.OnAScheduleATaskMayStopItsOwnPool and
  TimeWait.AWaitOutlivingItsIoContextIsLetGoCleanly.
- Sanitizers on the 50-test set (CancelledWaits, TimeWait, Completion, ContractCompletion, WorkerPool, the three
  destroy cases): ASan plus UBSan 50 of 50, TSan 50 of 50, no report. After-end counts over 2087 crashes in 698
  clusters: 0 in all but two, at most 2; max_after_end 16.
  CORRECTED 2026-12-25: both were FILTERED runs on that 50-test set, not the whole suite, so (g3) had no
  whole-suite sanitizer run before landing. Hosted asan then went red on the landing, d8e31f0a (run 51799279190,
  LeakSanitizer at exit in SimNodes.AnAcceptorThatMovesNothingIsCutOffAtTheRound, a test outside the set); mended
  on fix/sim-outcome-lifetime. Whole-suite ASan+UBSan and TSan on develop follow, before (g4) lands.
- Gate at 8ad2e5af, develop's tip merged in: dannan_tests 3240 of 3240; docs clean.

## The owner's record and the stamp clamp, in 0.16.0 (2026-12-25)

One squash onto develop, 7d9b5322, from feature/owner-record (Dagda's finding, ruled by the coordinating session
2026-12-24, narrowed 2026-12-25).
- What: a gossiped or persisted record stamp is held to this node's wall plus `RosterLimits::stamp_tolerance`
  (one minute); the owner's own record, from its handshake or a push on its own connection, replaces a held copy
  stamped ahead of the wall; the newer stamp otherwise wins, so a stale handshake never undoes newer gossip. A
  roster file holding a far-future stamp loads clamped. No wire change.
- Why narrowed: the first rule, "direct wins whatever the stamps", failed Node.AnAdvertWatchTellsOneKeysChangesAtItsRate
  (count 4 for 3): a handshake carries self() as of its start, so a late one put an older advert back.
- Reds seen on a build machine: the far-future stamp held unclamped and the forged host kept (three tests); then
  against the first rule, the stale handshake restoring the old advert (:456), an older handshake taking over an
  honest stamp (:415), and the skew bound's last step (:484, after a fix to the test's own arithmetic).
- The skew exception, bounded and forced: an owner whose clock runs ahead within the tolerance can have a stale
  handshake replace its newer gossip until this node's wall passes the held stamp. A member re-sending forged
  stamps is not stopped: owner-signed records, 0.17.0.
- Gate at 356d5c4b: 3226 of 3226; docs clean.

## Placement part 1, the agreed roster, in 0.16.0 (2026-12-25)

One squash onto develop, c5c479ee, from feature/agreed-roster at 2b7ad2dc.

- The agreed roster is the value of a roster space every node serves on disk and advertises (founding, joins,
  state, weight, failure domain, the encoding); the served-spaces record beside the node id; the served-spaces
  gate holding each served space's vote until the sequence agreed for this node allows it, wired into the node
  with Diagnostics::held_spaces; placement::RosterDriver founding, joining and placing until each holds.
- Gate, once, on a build machine at develop's tip merged in (ccfe63fc): build clean, dannan_tests 3222 of 3222. The docs
  step failed on two undocumented HeldSpace fields; documented in 2b7ad2dc and the docs step alone run again,
  clean. No test rerun.

## The admin stream idle test waits for the write's progress stamp, in 0.16.0 (2026-12-24)

One squash onto develop, f5782c00, from fix/admin-stream-progress (the coordinating session's ruling: fixed before part 1's gate).

- AdminApi.AStreamsIdleRunsFromItsWritesLastProgress failed once in 3221: one send can hand the client all it takes before that
  write's completion stamps progress (http/server.cpp:404), and the second move queued the idle wait first. The product is right:
  progress is the server's write completion, so a stalled server never looks live; the test read the client's take as progress.
- AClientsTakeIsNotTheWritesProgress forces it: both server threads held once the write waits, two moves around a 4 KiB take, the
  stream ends every time. The idle test checks the first move fires no wait, then awaits the server's next clock reading, the stamp.
- AdminApi.* once on a build machine at e79044f7: 63 of 63. Test-only; part 1's gate covers the whole suite.

## agree::FileStore, a durable acceptor store (placement, part 0), in 0.16.0 (2026-12-24)

One squash onto develop, e0d4aac8, from feature/file-store (TODO/2026-12-24-placement.md, part 0; the maintainer's "Go, part 0 first").

- `agree::FileStore`: an acceptor store over the file system port. A log synced before every keep is answered, a snapshot past `snapshot_after`,
  read back at start so a restarted node votes at once. A cut last record is dropped; a corrupt one with more after it, or a corrupt snapshot,
  leaves it not ready until caught up; a failed write or sync stops it voting. `MemoryStore` gains `keep_now`, `held_now`, `restore` and `image`.
- Red on a build machine, on a stub: 7 tests failed, then a segfault where two tests indexed an empty log; those were guarded (3f6b8ce3) so a stub
  fails them cleanly. Green 53 of 53 on FileStoreTest.* and MemoryStore*.
- Gate on a build machine, at 1ba3a5c3, an incremental build in the kept tree: build 0, dannan_tests 3150 passed, none failed, docs 0. 1ba3a5c3 is what landed, outside TODO.

Docs: CHANGELOG, guide/founding.md, the header's contract.

## custody_created, a host told when a node's key custody is made (Manannan's ask, Dagda's backing), in 0.16.0 (2026-12-24)

One squash onto develop, 4977d19b, from feature/custody-created (the maintainer, via the coordinating session: "Into 0.16.0").

- `supervise::ProgramSpec::custody_created`: called once with the node id when `--init-custody` has made the node's key custody, never on
  `--show-identity` or a start, so a host founds its stores fresh when the node is new. If it throws, the program exits 1 and keeps the custody.
- Red: both new tests red on a stub (declared, not called); the refusal and the passphrase case followed. Green with 1d514224.
- Gate on a build machine, at cd5033b3, an incremental build in the kept tree: build 0, dannan_tests 3135 passed, none failed, docs 0. ci.sh check 0. cd5033b3 is what landed,
  outside TODO.

Docs: CHANGELOG, guide/settings.md, upgrading.md, the header's contract.

## A relaxed groups list keeps the hybrid in a tuple of its own, in 0.16.0 (2026-12-24)

One squash onto develop, 6bc13dbb, from fix/tls-groups-list (Louhi's finding, Ilmarinen's reading). In an OpenSSL 3.5 groups
list a ':' joins one tuple, within which a server takes whichever group the caller sent a key share for; so
"X25519MLKEM768:X25519:P-256" gave a hybrid-capable caller whose share was X25519 the classical group. No non-test path
had such a list (the Suite's groups are the hybrid alone); the test fixture `classical_tuning()` did.

- The fixture's list is "X25519MLKEM768/X25519:P-256"; TlsPolicy.AHybridCapableCallerGetsTheHybridFromAMixedList.
- `crypto::TlsAlgorithms::groups` and `listen::TlsTuning::groups` say what '/' does and why.
- Red: on the test's commit 6c0cb902, the fixture's list still "X25519MLKEM768:X25519:P-256": TlsPolicy.AHybridCapableCallerGetsTheHybridFromAMixedList red (a caller whose share is X25519 got X25519), 8 others of TlsPolicy.* green (build/tlsred.log); at fd2a6876 green, 58 of 58 of TlsPolicy, StreamConnector, StreamListener and *Tls* (build/tlsgreen.log).
- Gate on a build machine, at 2c7f1f02: build 0, dannan_tests 3133 passed, none failed, docs 0. ci.sh check 0. 2c7f1f02 is what landed, outside TODO.

Docs: CHANGELOG, guide/nodes.md, suite.h, certificates.h.

## The accept-pause tests onto a seam, in 0.16.0 (2026-12-24)

One squash onto develop, 505175bd, from fix/accept-pause-seam (agreed with the coordinating session after hosted run
51566130618 was red in deb (arm64) on ServerWaits.AnAcceptPauseEndsOnTheStepOfItsTime alone: its sign of the pause,
one more watch on the stepped clock, was shared with the handshake bound admit() starts, and descriptor exhaustion is
process-wide, so an accept that succeeded could pass the wait. Not a server fault).

- `ServerOptions::accept_fault`, for tests: asked after each accept that succeeded, its error taken as the accept's own.
- Both accept-pause tests fail the next accept through it and assert the pause's own watch, `pre_auth()==0`, before
  the step; the first also that the failed connection was closed. The `Exhausted` helper is gone.
- Red: on the tests' commit 1cde13d2, the option declared and unused: both accept-pause tests red (AnAcceptPauseEndsOnTheStepOfItsTime 30097 ms, the failed connection kept; StopEndsAnAcceptPauseOnAClockThatNeverMoves 4 ms, pre_auth 1 at the watch), 16 others of ServerWaits.*:Server.* green (build/seamred.log); green 18 of 18 at 3711c454 (build/seamgreen.log).
- Gate on a build machine, at b65eaafd: build 0, dannan_tests 3132 passed, none failed, docs 0. ci.sh check 0. b65eaafd is what landed, outside TODO.

Docs: CHANGELOG, server.h.

## The admin kit's asks: the error table, the handler checks, OpenAPI, HEAD and the manifest 404, in 0.16.0 (2026-12-24)

One squash onto develop, bec00dab, from feature/admin-kit-asks (the maintainer, asked by question: each "in 0.16.0").

- Aonbharr's error table: the codes `internal`, `no_majority` and `short_of_majority`, and evidence on `error_json`, `Call::refuse` and `Api::refuse`.
- Anghammarad's per-request checks: `Call(service)`, `has_scope`, `demand_scope`, `demand_step_up`.
- OpenAPI: `RouteOptions` `parameters`, `request_body`, `responses`, `item_schema` (a list's page typed by its item), `ApiOptions::schemas`.
- HEAD beside GET: `RouteOptions::head`, registered in `install()`; on /health, /ready, the manifest, whoami, node, cluster and openapi.json.
- A service with no admin plugin answers its manifest 404 (`not_found`, "this service has no admin plugin"), Cache-Control no-cache.
- Red: on the frozen stubs (6097bc79), filter Admin*: 12 failed, every one a new test, 332 passed (build/kitred.log); green on the code, 344 of 344 (build/kitgreen.log). The green run found a broken initialiser in the list's page schema, rewritten before the gate (3cf42fce).
- Gate on a build machine, at 3cf42fce, an incremental build in the kept tree: build 0, dannan_tests 3132 passed, none failed, docs 0. ci.sh check 0. 3cf42fce is what landed,
  outside TODO.

Docs: CHANGELOG, guide/admin.md, upgrading.md.

## How a transaction that did not commit ended, and who took a committed one's decide (Epona's and Kvasir's asks), in 0.16.0 (2026-12-24)

One squash onto develop, e0945b82, from feature/txn-ended-kind (the maintainer, asked by question: "0.16.0, both").

- `agree::TxnEnded` (`none`, `refused`, `aborted`, `unreached`, `unknown`) in the new field `TxnOutcome::ended`, carried into `agree::Outcome::ended`
  by `Registers::transact`; `why` unchanged. Local to the node that began the transaction: nothing sent, no wire change.
- `TxnOutcome::accepted`, `refused`, `silent`: the acceptors of the round that decided the record, told on a commit and on an unknown commit, empty
  otherwise; `Transaction::commit` answers them; `Registers::transact` fills `Outcome`'s lists, empty for a committed transaction before. Guards alone:
  the lists are the checks' taken together. Both structs grow at their end.
- Red, on a Pi: at a1cf45dc (tests, field declared and unset) 24 failed across GuardedEnded, TransactEnded, RegistersTxnEnded and Stepwise, 96 passed
  (build/txn-red-ended.log); at 3024ae0b (tests, lists declared and empty) 11 of 12 failed across GuardedEvidence, Stepwise, TransactEvidence and
  RegistersTxnEvidence (build/txn-red2.log). The five new tests green on those commits are the cases an unset kind or empty lists already answer: the two
  `ACommittedOneAndADeclinedOneSayNoKind` and the three `...NamesNobody` (build/txn-all-new.txt against build/txn-failed.txt).
- Gate on a build machine, at 40a4ffd4, an incremental build in the kept tree: build 0, dannan_tests 3120 passed, none failed, docs 0. ci.sh check 0. 40a4ffd4 is what landed,
  outside TODO. The gate was the branch's green.

Docs: CHANGELOG, guide/transactions.md, upgrading.md, agreement.h's contracts.

## A libFuzzer build instruments every Dannan target (Epona's finding), in 0.16.0 (2026-12-24)

One squash onto develop, 3c594100, from fix/fuzz-instrument.

- Under a compiler with libFuzzer, every Dannan target builds with `-fsanitize=fuzzer-no-link,address,undefined`; each
  fuzz binary links libFuzzer's main. `DANNAN_SANITIZE=thread` is refused beside it. C targets take the flags only
  when the C compiler accepts them (the vendored SHA-1 under GCC as C builds uninstrumented, with a status line).
- Proof on a build machine (build/fuzz-proof.log, build/fuzz-proof-after.log): dannan_fuzz_records under clang 19,
  seed 1, 50000 runs from an empty corpus: cov 87 before (d4c6ec5e), 382 after. A read planted one byte past the
  input in `net::decode_interest`, in scratch copies only: unreported before; after, ASan heap-buffer-overflow at
  fanout.cpp:78. The proof found a fault in the mend's first version (GCC as C refused `fuzzer-no-link`), mended in
  ee6ea20e and shown building in the same run.
- Gate on a build machine, at feb1b315, an incremental build in the kept tree: build 0, dannan_tests 3078 passed, none failed, docs 0. ci.sh
  check 0. feb1b315 is what landed, outside TODO.

Docs: CHANGELOG, building.md.

## The admin kit's password sign-on (Dannan kit, the maintainer's ruling), in 0.16.0 (2026-12-24)

One squash onto develop, 9aaf3e0a, from feature/admin-password-sign-on (TODO/2026-12-23-admin-password-sign-on.md, the design note, read by the coordinating session).

- `admin::PasswordSignOn` (`dannan/admin/sign_on.h`): `POST /session`, `DELETE /session`; a `dss_` session token resolved as the Api's `Verifier`, acr
  `urn:dannan:acr:password`. `admin::UserStore`, `users_from`, `make_user`, `admin::FirstOf`, and `dannan-admin user`.
- Back-off by address (an IPv6 /64) and by username whatever the address, 429 before any hash; hashing bounded and queued, 503 past it; a plain
  listener is a WARN per connection, or refused with `refuse_plain`.
- Reds: on a stub, filter Admin*:ReachPaths*:Session.*, 387 ran, 217 red across the twelve sign-on suites (build/pair-red3.log); the stub-passes by
  design accepted by the coordinating session. Greens 386 of 387; the one red was the test's own (no step past the per-name back-off), mended in the
  test (15cf93b4), then 387 of 387 (build/pair-green2.log).
- **One test alone guards step-up:** under a scratch break letting a held `<service>:admin` skip step-up, only
  `AdminApi.AnAdminScopeDoesNotStandInForStepUp` was red (build/pair-owed.log).
- The admin guide's timing keys named with their unit (`admin.deadline_ms`, `admin.transfer_ms`, `admin.stream_idle_ms`, `admin.stream_total_ms`),
  as told to Lir.
- Gate on a build machine, at c8a9954d, an incremental build in the kept tree: build 0, dannan_tests 3078 passed, none failed, docs 0. ci.sh check 0. c8a9954d is what landed,
  outside TODO.

Docs: CHANGELOG, guide/admin.md, upgrading.md, the dannan-admin man page.

## The three hosted reds of the gate of four mended, in 0.16.0 (2026-12-24)

One squash onto develop, bfc9e659, from fix/hosted-reds (fix/dial-abort-sticky, fix/observe-failure-as-value and fix/clang-shadow merged; each mechanism
and its red accepted by the coordinating session before its mend).

- release (arm64) and coverage: a dial's abort, from `stop()` or its own bound, was lost before the first stage or during the name's resolution. A dial
  now ends at once at its last stage, its bound or `stop()`; `ClientOptions::resolve` is the new seam. The bound's loss is in every release since the
  first client step. Reds: the seven new ClientWaits tests red by name on 99f15a95, 49 green (build/dial-red.log); green on the mend.
- `Client.ACallHandleCancelsPromotesAndAborts` raced its own cancel against a loopback dial (red once on the mend's run): it now holds the name until the
  cancel has completed the call. Red by a scratch break making that order certain (build/cancel-break.log); then 56 of 56 on the filter.
- tsan: `reach::observe_from` carries a failure's text as a value. Its witness is the hosted tsan job on `LevelZero.TheNextMoveUpWaitsForTheNodesTime`;
  `ReachPathsWaits.AnObservationSaysWhyItsHandshakeFailed` pins the reason carried (red under a scratch break dropping it), not its ownership.
- clang: `Session::tell_rooms`'s capture renamed; a clang 19 compile on a Pi of the 21 changed sources, no warning.
- **Coverage gap, stated:** the connect handler's check for an ended dial (client.cpp, the async_connect handler) has no test; no connect seam in 0.16.0.
- Gate on a build machine, at ff2828be, an incremental build in the kept tree: build 0, dannan_tests 2858 passed, none failed, docs 0. ci.sh check 0. ff2828be is what landed,
  outside TODO.
- The witnesses for the hold: tsan green on LevelZero.TheNextMoveUpWaitsForTheNodesTime; coverage and release (arm64) green on
  ADialTimesOutOnTheClientsTime and StopEndsEveryWaitOnAClockThatNeverMoves; ASan green on
  NodeProgram.AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes.

Docs: CHANGELOG, config.md, guide/delivery.md, upgrading.md.

## A failed start after prepare runs unprepare before the node goes (Hearth's reading), in 0.16.0 (2026-12-24)

One squash onto develop, fb2dabeb, from fix/program-unprepare (placed in 0.16.0 by the coordinating session; the maintainer asked before it landed).

- The fault: `run_node_program` destroyed its Node with no step run when the start failed after `ProgramSpec::prepare` had returned, so what a binary
  built in prepare on the node's Context outlived it. An on_stop step exists only once the hosted root has been called.
- The mend: `ProgramSpec::unprepare`, called once, on the helper's thread, before the Node is destroyed, whenever prepare has returned and the hosted
  root is never called; what it throws is said on stderr and goes no further. `ProgramSpec` grows by the field.
- Tests: `NodeProgram.AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes` (the probe's port held by the test, a route bound in prepare and
  unbound by its holder's destructor) and `NodeProgram.UnprepareIsNotCalledOnceTheHostHasRun`.
- Red: the tests commit (7d995af5, unprepare declared and not called) on the kept tree, filter `NodeProgram*`, once on a build machine: 1 of 17 failed,
  `AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes`: no `probe.unprepared`, and the probe ended by signal 7 (exit 135) on a plain release
  build, its route's holder destroyed after the node.
  `UnprepareIsNotCalledOnceTheHostHasRun` passes on that commit, as it must, so it was seen red by a scratch break in which the guard is never
  disarmed (never merged): filter `NodeProgram*`, once on a build machine, 1 of 17 failed, that test alone.
- Gate on a build machine, at 066c25f3, an incremental build in the kept tree: build 0, dannan_tests 2848 passed, none failed, docs 0. ci.sh check 0. 066c25f3 is what landed,
  outside TODO.

Docs: CHANGELOG, guide/settings.md, the header's contract.

## The store codec's chain call (Mimir's ask, with Dagda's), in 0.16.0 (2026-12-24)

One squash onto develop, 3644f64e, from feature/codec-chain (the maintainer, asked by question: "0.16.0, but design first"; the note, draft 2, accepted
by the coordinating session; Dagda's and Mimir's answers in it).

- `agree::MemoryStore::Codec::chain(summary, length, delta)`: the summary and length a delta leaves, worked out without the value; nothing means it
  cannot tell. `AcceptorStore::keep()`'s contract now lets a store keep a delta beside its base on chain's answer and make the value when it is first
  wanted, owing the same value across a restart.
- `MemoryStore` asks chain beside apply and still applies. A chain that answers another summary or length than apply's result, or answers for a delta
  apply refuses, is counted (`chain_faults()`) and said once at WARN naming the space; the keep goes by apply. Its constructor takes an optional logger
  and the space's name. A codec with chain and the default summary is refused at construction, by every store that takes the Codec.
- The hold (the coordinating session's wording): no durable store keeps on chain alone. It lifts only when the fourth cause is closed (a delta the
  owner's maker got wrong, which today only an acceptor's apply at the keep stops), by a rule in 0.17.0's design or the owner's two-part argument.
- Red: the tests commit (03e8b26e, the member declared and unused) on the gated tree, filter `MemoryStore*`, once on a build machine: 9 of 37 failed, the nine
  that need the code (eight of the chain fixture's and the refusal at construction); `ChainIsNotAskedWhereTheBaseIsNotHeld` passed, as it must.
  An eleventh test, `AChainWithNoApplyIsNeverAsked` (asked for by the coordinating session), passes on that commit too, so it was seen red by a
  scratch break that asks a chain with no apply (never merged): filter `MemoryStore*`, once on a build machine, 1 of 38 failed, that test alone.
- Gate on a build machine, at 41b4bec3, an incremental build in the kept tree: build 0, dannan_tests 2846 passed, none failed, docs 0. ci.sh check 0. 41b4bec3 is what landed,
  outside TODO. The gate was the branch's first compile and its green.

Docs: CHANGELOG, upgrading.md, guide/transactions.md ("A delta kept without the value"), the headers' contracts.

## A service's admin scope passes its every route (the admin kit), in 0.16.0 (2026-12-24)

One squash onto develop, 0b629cc6, from fix/admin-scope-includes (Tir Admin's contract, admin-api.md, "Scopes"; landed on its own after the gate of four,
the coordinating session's ruling).

- A credential holding `<service>:admin` passes every route of that service's Api, whatever scope the route names. Before, a route's scope was matched
  exactly, so a person holding only admin was refused the read routes. No other scope includes another; another service's admin scope includes nothing
  here; `whoami` answers the scopes as granted. The rule is about a route's scope only: step-up (acr_values, max_age) is still asked of every principal.
- The Verifier port, Verdict and Principal do not change. Lugh was told before it landed and its adapter is not crossed.
- Red: each stage once on a build machine, filter `Admin*` (112 tests): the tests alone (a3facbf9) 1 of 112 failed,
  `AdminApi.TheServicesAdminScopeIncludesItsOtherScopes`; the rule broken to take the service's admin for any service's scope (8a414cc8) 1 of 112
  failed, `AdminApi.AnotherServicesAdminScopeIncludesNothingHere`; the branch (fd6add4b) 112 of 112.
- Gate on a build machine, at 812c9671, an incremental build in the kept tree: build 0, dannan_tests 2835 passed, none failed, docs 0. ci.sh check 0. 812c9671 is what landed,
  outside TODO.

Docs: CHANGELOG, guide/admin.md, the header's contract.

## The gate of four, working record to 2026-12-24 (landed, the four entries below)

Moved from ACTIVE.md's "Resume here" when the gate of four landed. Gate: scratch/gate-three 71dee3be, once, incremental in the kept tree, build 0, 2832 of 2832, docs 0.

  3. The timers with the relayed open, the wire version tests, the sweep's mend (below) and LLMS: **one gate**
     (Decisions), of
     `scratch/gate-three` (build/three/wt-three, local; at 713242bb it holds the timers, the wire tests and LLMS
     from before the ceiling landed; now rebuilt, see Next). State, 2026-12-23 23:45Z:
     - Reds: the timers' seen (runs11 to runs13). The wire tests' **seen** (runs20, the forced control's own warning
       counted: 4 of 6 `WireVersions.*` failed, the four that count warnings; build/forced-red.txt written). The
       sweep's **part seen** (runs21, build/runs21.log): r1 (the mend out) built and failed exactly the three new
       Sweep tests, 21 passed. **A finding:** r2 and r3 did not compile, and nor had the branch: the mend's new
       member `waiting` (a count) was shadowed by two older locals in `Sweeping::start()` and `tell()`, refused by
       -Werror=shadow; r1 compiled only because it has the member out. Mended by renaming the two locals
       (85ebe9dd on fix/sweep-finishes-first, pushed; no behaviour in it). The coordinating session accepts it as a
       build that failed, not a rerun: r1's red stands, and r2, r3 and green run once on 85ebe9dd. runs21's last
       stage was the green on the mended tip (it compiled, which 1dd9946f cannot): **24 of 24 passed**, filter
       `Sweep.*:ClearedRecords.*:RecordsLeft.*`. runs23 (build/runs23.log), on 85ebe9dd, each once: r2
       (`scratch/sweep-r2b` 1b8bf2e0, a forget given all the sweep has left) **1 of 24 failed**,
       `Sweep.AForgetHasAStepsTimeAndNotAllTheSweepHasLeft`; r3 (`scratch/sweep-r3b` 619bf245, what a stopped
       sweep had found not counted) **2 of 24 failed**, `AReplicaAwayLeavesTheForgettingAndNoLaterSlotsRecord` and
       `WhatItHadFoundWhenItStoppedIsCountedAsLeft`. As expected; build/sweep-red.txt written. So every red of
       the four is seen. LLMS has no tests. Hosted CI on develop 88d2722b (run 51458190621): **success**. runs23
       goes on into runs22 (the admin scope rule's reds, below; the Pi claim runs to 01:07Z).
     - **Owed in the report to the coordinating session** (its ask, 2026-12-23): how a branch that never compiled
       is kept off the forge next time without Mac builds. The means chosen: a mend is committed locally and not
       pushed until its first compile on a Pi has passed; `tools/ci.sh check` alone never earns a push of code.
     - develop 88d2722b (with the ceiling) is merged into feature/timers-on-port (9f2edeb2 and after),
       fix/wire-tests-forced (19acb697) and feature/llms-0.16 (de30fdd7); ci.sh check 0 on each; pushed. Into
       fix/sweep-finishes-first as 3a643cdb (after the reds; ci.sh check 0), **local, not pushed**: its first
       compile on a Pi is the gate tree's (Decisions).
     - **The gate tree is built**: `scratch/gate-three` at 71dee3be (local) holds all four branches and
       88d2722b; one conflict, CHANGELOG.md, both sides kept (the sweep's entry after the timers'); ci.sh check 0.
       **The gate of four is running since 2026-12-24 00:01Z** (background task b3jj4noi1, log
       build/gate-three.log, the claim "main" on a Pi until 01:40Z): from build/three/wt-three,
       `TREE=wt-ceilred LIMIT=6000 bash ../../gate-on.sh <ip>`, so an incremental build in the tree the red runs
       kept (accepted by the coordinating session: "Do not stop the gate"; the clean build of the final tip is
       hosted CI's, followed to its end before done is reported). On green: land3.sh from build/wt-develop, EQUAL,
       push develop and the sweep branch, restore this file onto develop, follow hosted CI, report per branch.
     - **The admin scope rule's reds are seen and accepted** (runs22, build/admin-red.txt, each once, Admin*, 112
       tests): r1 the tests alone a3facbf9 1 of 112 failed (TheServicesAdminScopeIncludesItsOtherScopes); r2 the
       rule broken 8a414cc8 1 of 112 failed (AnotherServicesAdminScopeIncludesNothingHere); green fd6add4b 112 of
       112. It lands on its own after the gate of four: merge develop, its own gate once, one squash.
       Ready for the scope rule's own landing afterwards: build/land-scope.txt (its squash message; land with
       build/land.sh, and rec.py needs a new key for it). The sign-on note now holds the coordinating session's
       CORS conditions. The harness wakes this session when the background run (runs23 into runs22) exits.
     - Next: gate
       it (from build/three/wt-three, `LIMIT=6000 bash ../../gate-on.sh <IP> > ../../gate-three.log`); from
       build/wt-develop `bash ../land3.sh` (four squashes and records: timers, wire tests, the sweep's mend, LLMS;
       then EQUAL or DIFFERS against the gate tree; push only on EQUAL; build/land3.txt says how; messages
       land-relayed-open.txt, land-forced.txt, land-sweep.txt, land-llms.txt; rec.py keys `timers`, `forced`,
       `sweep`, `llms`). Then restore this ACTIVE.md onto develop as its own commit, follow hosted CI on the final
       tip, report to the coordinating session per branch, tell Kvasir, Dagda and Mimir the commits.
     - **More landings before the tag** (below), none holding the gate of four unless the coordinating session
       says so: (a) the kit's `<service>:admin` rule, **written** on `fix/admin-scope-includes` (build/admin/wt-admin,
       off 88d2722b: tests a3facbf9, the rule fd6add4b, ci.sh check 0, pushed), reds not yet run
       (build/runs22.sh: r1 the tests alone at a3facbf9, r2 `scratch/admin-r2` 8a414cc8 in build/admin/wt-adminred,
       the service's admin taken for any service's scope, then green, filter `Admin*`; expected r1 fails
       TheServicesAdminScopeIncludesItsOtherScopes only, r2 fails AnotherServicesAdminScopeIncludesNothingHere
       only); owed: run it after runs21, tell the coordinating session and Lugh before it lands, ask whether it
       joins the one gate; (b) the kit's password sign-on (Decisions, 2026-12-23): **design agreed, code may start
       after the gate of four** (build/designs/admin-password-sign-on.md, draft 2 plus Tir Admin's rulings,
       untracked until its branch starts: it goes into TODO/ there). Own branch off develop, own reds, own
       gate; send the coordinating session the red counts; (c) the Codec chain call ("0.16.0, but design first",
       Decisions): the note is written and read, draft 2 and then code (below).
     - Messages sent 2026-12-23: the Codec ruling to the coordinating session, Dagda and Mimir; to Mimir also
       that `admin.users` forms are secrets for its redaction walk, and the facts for its three kit questions
       (no stream count ceilings in ApiOptions today, so its own option names for now; the two-certificate
       listener is listen::CertificatePaths chain/key plus classical_chain/classical_key under
       ClassicalTls::certificate; the scope rule is the kit's). The review of its build/designs/admin-api.md
       draft 3 **sent and taken whole** (2026-12-23): the Relaxation is built and named in its root; the packaged
       self-signed pair goes in chain and key under ClassicalTls::certificate and WARNs every handshake;
       `admin.step_up` becomes an accepted acr list plus max_age (its default goes to the coordinating session);
       the audit line logs the acr; the stream sets event_bytes and writes an SSE comment when quiet; it adopts
       4c14a6e2's ApiOptions fields. Kit candidates it raised, **not placed**: a count of streams per subject and
       in all, and a notice to a stream's handler that its client has gone while nothing is pending.
     - **Epona's fixtures question: answered** (2026-12-23, with the one line for the coordinating session): the
       installed `dannan::testing` at the shared prefix's aa1d5be9 is current (nothing under dannan/test/fixtures
       changed up to 88d2722b); test::SteppedTime, test::SteppedWall and the sim world are what it uses; no fake
       of Agreement is installed or planned, so its port fakes are its own, checked against the real Agreement
       in the sim world.
     - **Dagda answered the Codec note (2026-12-24), no change of shape asked:** DurableStore already stops
       being ready when a kept delta does not apply at a read; "then caught up" it does not do for that case (a
       restart makes it ready again until the next read), which is Dagda's own change to make before it ever
       keeps on chain alone, riding with the hold's lifting. It needs nothing more of the call, makes the
       default-summary refusal in its own constructor (the Codec's contract now says every store does, local
       commit 741992ae), and keeps the hold: it applies at every keep. Recorded at the note's end.
     - **Owed in the next report to the coordinating session (Epona's suggestion, relayed 2026-12-24):** offer
       `dannan::agree::NameBefore` (agree/wire.h; it works round GCC 14's release-build -Wstringop-overread on
       comparing two byte vectors) from dannan/contract/ beside names.h, and say 0.16.0 or 0.17.0. My answer,
       to send with the gate's report: 0.17.0. It is already in an installed header, so a hosted system can use
       it today by including dannan/agree/wire.h; moving it is a convenience and an API change nobody waits on.
     - **Dagda's report (2026-12-23), answered from reading, not a run:** one sim case of its own, green on
       0.15.0 and red on aa1d5be9: a node cut off for 5 s and healed has no active peer 10 s later, and is whole
       at 60 s. The reading: since cb4e38d the sim transport closes a route silent for dead_after_ms (2000), so a
       heal is crossed only by a membership pass's exchange call, and the pass begun in the split waits out
       `exchange_budget` (30000 ms) first; Dannan's own sim tests wait on everyone_knows_everyone after a heal
       (sim_nodes_test.cpp:457 says why). Dagda was given a diagnostic to confirm (the time node 0 regains a
       peer against its config's exchange_budget); **if it does not confirm, trace it**. Not checked, so a
       candidate for after the gate: whether the real client fails the calls in flight on a session its health
       pass closes; the sim's close_route only forgets the route, so the sim may be slower than the real thing.
     - **Draft 2 accepted by the coordinating session (2026-12-23), cause 4 included**: nothing changes for
       0.16.0. Its one mend is made, the hold's wording: until the hold lifts every durable store applies at every
       keep; the 0.17.0 check alone does not lift it; it lifts only when cause 4 is also closed, by a 0.17.0 rule
       that a delta has been applied by someone before a quorum can commit it, or by the owner's two-part written
       argument read by the coordinating session and put to the maintainer. **Code may start when the gate of
       four is running**, tests 1, 2, 4, 5, 6 red first. **Written, local, not pushed** (build/codec/wt-codec,
       `feature/codec-chain` off 88d2722b): 03e8b26e the tests with the member declared and unused (ten new
       tests; with it unused nine must fail, all but ChainIsNotAskedWhereTheBaseIsNotHeld), then the code
       (MemoryStore asks chain beside apply only where apply is set; `chain_faults()`; one WARN naming the space;
       construction throws on chain with the default summary). ci.sh check 0 on the tests commit. **Still to do
       on the branch:** a test that a codec with chain and no apply is never asked (every delta whole, as
       today), the contract text (agreement.h keep(), memory_store.h), docs/upgrading.md, the guide section
       (docs/guide/transactions.md, "A delta kept without the value") and the changelog are **done, local**:
       9725ebc2 the code, ae1bd563 the contract and docs; ci.sh check 0. Eleven new tests in all, nine red at
       03e8b26e. **Left:** when the gate's cores are free, the red at 03e8b26e and the green on a Pi (filter
       `MemoryStore*`), the push, a merge of develop, its own gate, one squash with a rec.py key. Read for it: MemoryStore has no logger and is not told
       its space, so its constructor gains `std::optional<status::ScopedLogger> log` and `std::string space`
       (trailing, defaulted); the tests go in dannan/test/agree_memory_store_test.cpp beside `appending()`, with
       fixtures/recording_sink.h for the WARN. The order-of-work rule on pushes is accepted as the prevention;
       a pre-push hook is after 0.16.0 and not owed for the tag. The earlier state of the note, kept for the
       reasons:
     - **The Codec note: draft 2 written and sent to the coordinating session**
       (draft 1 was read whole; build/designs/codec-chain.md,
       untracked; sent also to Dagda and Mimir with their questions). Mimir answered (2026-12-23): its shipped
       code sets no codec; its design's summary becomes a fixed field the record carries, so summary(value)
       reads it out; chain answers for every agreement delta and nothing only for one its decoder refuses; the
       part of the summary that merge writes change must be order-free and is not designed yet; it recommends
       its 0.3.0 apply at every keep on a durable store. Dagda has not answered. The rulings are under
       Decisions. **Draft 2 is owed before code**, with four mends: (a) name exactly which faults can make "a
       delta that does not apply when the value is made" (as it reads: a summary that does not name one value,
       by a merge write outside agreement or a weak owner's summary; an apply that is not deterministic; a
       damaged record), say if there is a fourth (then it reads the note again), and say what a store does when
       the chain answer alone was wrong (the made value's summary differs from the chained one it has been
       answering to prepares) and whether that too is state lost after a vote; (b) keep()'s contract sentence
       says the store owes the value across a restart: the same value after a crash at any point between the
       keep and the making; (c) the summary finding goes in the contract: chain with the default summary is
       refused at construction, tested; (d) test 1 adds that chain is never asked for a whole value. All four
       are in draft 2. **(a) found a fourth cause**, so the coordinating session reads it again: no proposer
       applies its delta (`Changed::deltas` is never read by Dannan; `change_deltas` holds no value), so today
       an acceptor's apply at the keep is what stops a delta the owner's maker got wrong, and a store keeping on
       chain alone does not meet it; the 0.17.0 check does not close it for a value-less change. My reading:
       nothing changes for 0.16.0 (MemoryStore applies at every keep); the hold's owner's argument gains a
       second part. Draft 2 also settles: a wrong chain answer alone is not state lost (the store answers
       summary(value) from the making and counts the fault). Code starts once the gate of four is running and
       the coordinating session has answered on cause 4; its own landing, red and gate. Tests and order are in
       the note (seven tests; 1, 2, 4, 5 and 6 red first on a Pi).

## LLMS for 0.16.0, and catch_up()'s contract, in 0.16.0 (2026-12-23)

One squash onto develop, 5e07b1e5, from feature/llms-0.16. Docs only: LLMS.yaml brought to 0.16.0, and a paragraph in `Agreement::catch_up()`'s contract
saying the store must not be voting on the names while the call runs (Mimir's reading, confirmed against the code: the install is the store's own
load and keep, outside the acceptor's order). No tests: nothing that runs changed.

- Gate: the one gate of the four landings, at 71dee3be: build 0, dannan_tests 2832 passed, none failed, docs 0. ci.sh check 0. This is the gated tree: `git diff` of this
  commit against 71dee3be is empty outside TODO.

## A sweep finishes every slot's records before it forgets any name (Kvasir's finding), in 0.16.0 (2026-12-23)

One squash onto develop, 5844e910, from fix/sweep-finishes-first (placed in 0.16.0 by the maintainer, asked by question: "Yes, in 0.16.0").

- The fault: `Agreement::Sweeping` went slot by slot, finishing a slot's records and then forgetting its cleared names with all that was left of the
  sweep's one deadline. A forget needs every replica, so with one away it waited the deadline out at the first slot that had a cleared name, and
  the slots after it were never loaded: a dead owner's records there were finished by no sweep while the replica was away. No answer was wrong.
- The mend: twice through. Every slot's records are finished first (a majority's work); the names found cleared are forgotten afterwards, each
  forget waiting `AgreementTuning::resolve_wait` at most and never past the deadline. `Swept::left` also counts what a stopped sweep had found
  and not dealt with, and a sweep stopped while forgetting says so in `why`.
- Tests: `Sweep.AReplicaAwayLeavesTheForgettingAndNoLaterSlotsRecord`, `Sweep.AForgetHasAStepsTimeAndNotAllTheSweepHasLeft`,
  `Sweep.WhatItHadFoundWhenItStoppedIsCountedAsLeft`, in the simulator on stepped time.
- Red: on the filter `Sweep.*:ClearedRecords.*:RecordsLeft.*` (24 tests; runs21 and runs23, on a build machine), three scratch breaks: with the mend out,
  3 of 24 failed, the three new tests; with a forget given all the sweep has left, 1 of 24, `Sweep.AForgetHasAStepsTimeAndNotAllTheSweepHasLeft`;
  with what a stopped sweep had found not counted, 2 of 24, `Sweep.AReplicaAwayLeavesTheForgettingAndNoLaterSlotsRecord` and
  `Sweep.WhatItHadFoundWhenItStoppedIsCountedAsLeft`. The branch itself, 24 of 24. A finding on the way: the mend as first pushed did not compile
  (its new count `waiting` was shadowed by two older locals, refused by -Werror=shadow; the first break compiled only because it has the count out);
  the two locals were renamed, no behaviour in it, and the second and third breaks and the green ran once on the mended tip. The first break's red
  stands from before the rename.
- Gate: the one gate of the four landings, at 71dee3be: build 0, dannan_tests 2832 passed, none failed, docs 0. ci.sh check 0. Not separately gated.

Docs: CHANGELOG, guide/transactions.md, the header's contract.

## The wire version tests' condition forced on every machine, in 0.16.0 (2026-12-23)

One squash onto develop, 58e5cf41, from fix/wire-tests-forced. Tests only.

- The four `WireVersions.*` tests that count warnings asked for the system's own congestion control, so a machine with BBR never met the warning a
  hosted runner without it gives. They now ask for a control no kernel has, so every machine gives that warning, and count every warning but it.
- Red: with the forced control's own warning counted (scratch; runs20, on a build machine), 4 of 6 on the filter `WireVersions.*` failed, the four that count
  warnings (`ADiallerClosedOnWithoutAWordSaysItsOwnVersions`, `ADiallerToldTheVersionsWarnsOnce`, `AnAcceptorTellsAProvenPeerAndWarnsOnce`,
  `AnAcceptorTellsAStrangerNothing`); the two that count none passed. So every machine now meets the warning. Green is the gate.
- Gate: the one gate of the four landings, at 71dee3be: build 0, dannan_tests 2832 passed, none failed, docs 0. Not separately gated (the entry above).

Docs: none; nothing outside the tests changed.

## Timers on the port, with the relayed open, in 0.16.0 (2026-12-23)

One squash onto develop, 57e8b08b, from feature/timers-on-port, which held feature/relayed-open-deadline, feature/relay-carrier and
feature/handshake-on-port. Its working record, every red and run, is the next entry.

- The relayed open: a DATA circuit begun on CONTROL moves its bulk onto DATA at each hop once the lane is up, never back; the open has one deadline, the
  caller's, carried in `relay_open` and `relay_offer` as what is left (wire 4); the relay waits for neither end's lane.
- Every client, path maker and server timer waits on `contract::TimeWait` over the caller's `TimeSource`; `stop()` ends every wait at once
  (`TimeWait::expire()`), on a frozen clock as well (`StopEndsAnAdoptWaitWithTheClientRunning`, red on its break, runs11).
- A session's room and a client's route are told (`Session::notify` and `Client::send_paced`'s `room`, `Client::when_route`) rather than retried every
  5 ms of real time. Red: with the signals out, the seven signal tests failed (runs12).
- The punch's closed-socket race: a timeout or window that ended as a connect answered closed the socket under the answer, which threw and ended the
  process. They now cancel, and a connect that met the far end is taken. Proven through `PunchOptions::connect_answered` (tests only): the break failed
  both race tests; green 212 of 212 on the wide filter (runs13).
- The IoC check refuses a timer named outside the adapters; 19 files are excepted by name, to move in 0.17.0.
- Gate on a build machine, at 71dee3be, the one tree of four landings: build 0, dannan_tests 2832 passed, none failed, docs 0. ci.sh check 0.

Docs: CHANGELOG, upgrading.md, the headers' contracts.

One gate for four landings (the coordinating session's ruling, 2026-12-23): this, the wire version tests forced, the sweep's mend and LLMS were
gated once, as one tree, and landed back to back; this commit and the next two were not separately gated. The last of the four equals the gated
tree outside TODO.

## Timers on the port and the relayed open, working record to 2026-12-23 (landed, the entry above)

Moved from ACTIVE.md's "Resume here" when it was cut to the current state; the landing's own entry follows it.

  2. **A relayed circuit's opening, two mends that land together:** `feature/relayed-open-deadline` (build/dl/wt-body), which holds `feature/relay-carrier`.
     - The relay carrier: a circuit begun on CONTROL moves its bulk onto DATA once the lane is up. Red seen 2026-12-21, for that reason.
     - One deadline for the whole open, the caller's: the client tells the path maker its `path_timeout`; `relay_open` and `relay_offer` carry what is left
       (wire 4, `within_ms`); an end's wait for its own lane takes at most half of what is left; punches leave half for the relays.
     - The relay waits for neither end's lane: with only the far end's lane down, the far end's handshake timed out while the relay waited (seen 2026-12-21).
     - The deadline's test steps its clock by hand, past each wait as `lane_wait_hook` tells of it, for the far end's lane down and for both down.
     - **The handshake and the path wait on the client's time** (asked for by the coordinating session, accepted 2026-12-21): branch
       `feature/handshake-on-port` (build/timer/wt-timer, a56a640e, pushed), on top of this one. `Client::adopt`'s handshake bound and
       `ask_for_path`'s `path_timeout` were bare `asio::steady_timer`s; both are now `contract::TimeWait`s on `ClientOptions::time`, taken
       when the call is made. Tests `LevelZeroWaits.*` (net_client_test.cpp, end of file), ten-minute bounds ended only by the step. The
       relay carrier's test now steps its clock too (`SteppedLaneWaits`). The handshake timeout the carrier's test met in real time cannot be
       forced by stepping on today's code: with one deadline the relay's old wait was at most the handshake's bound, a tie at best, so the
       client tests are the timer's red.
     - **Runs** (a cluster machine, one chain, build/runs3.sh into build/runs3.log): the carrier's red (build/red/wt-body), the
       handshake timer's red (build/timerred/wt-timerred), the client timers' red (build/timersred/wt-timersred: the tests with
       `expire()` only) and one green on `feature/timers-on-port`, which holds all three branches. The relayed open's deadline red is
       seen: both `LevelZero` circuit tests failed without it (build/deadline-runs2.log). The first chain hung eight hours on a
       silent ssh and was stopped 2026-12-22. Expected: carred red on the carriers, timerred red on both `LevelZeroWaits`, timersred
       red on the three `ClientWaits` bounds, the green all pass.
     - **Every other real timer goes behind the port in 0.16.0** (the maintainer, 2026-12-21, relayed: "Move in 0.16.0"), on
       `feature/timers-on-port` (build/timers/wt-timers). Each red first with a long bound only a step ends; stop() ends every wait
       on any clock, a test with a clock that never moves. Accepted: the carrier's old timeout is not reproduced by stepping.
       - **Done (37610e7c, pushed):** `TimeWait::expire()` ends a wait now, its task posted once, the polling timer let go. The
         client's waits for a reverse dial, the peer's session and a path are a `Client::Pending` (its `at` taken when the wait is
         made, its bound a TimeWait armed on the health strand by `arm_wait`); every settle site and stop() call `expire()`, so
         `reverse_expired` runs once. The dial's bound is `Dialling::bound` on the client's time, `at` taken before `dial_hook`.
         Tests `TimeWait.AnExpiredWait*`, `ClientWaits.*`.
       - Also done: the CHANGELOG (Unreleased), and hlc.h's receiver list corrected (05ea47db): the agreement carries no hybrid
         stamp and admits none (Mimir asked, 2026-12-22; answered).
       - **The path maker, written (2026-12-22, pushed):** commit A f2d5de98 (`observe_from` and `simultaneous_open` take the
         caller's `TimeSource` and a last `BoundTold`; tests `ReachPathsWaits.*`: an observation of a silent acceptor and an
         open to a closed port, each ended by a 10-minute step and by `expire()` on a clock that never moves, and
         `StopEndsAnObservationOnAClockThatNeverMoves` through `Paths::observe()`), commit B 37a233cb plus 40093c55 (the
         observation's bound a TimeWait, its real `future.wait_for` guard gone; the open's window, attempt bound and pauses
         TimeWaits, the window's end closing a connect under way or cutting a pause short; `Paths::keep_bound()` holds every
         bound told, `stop()` expires them). Not compiled yet. The attempt timeout has no deterministic loopback test (a SYN
         is refused, never dropped). A punch's stop() is the same `keep_bound()`, tested through the observation only.
       - **Next:** the red on A (a worktree at f2d5de98, filter `ReachPathsWaits.*`; expected: all five fail), once runs3 is
         done; runs3's green rsyncs this worktree when it reaches it, so it builds B and runs `ReachPaths*` too. Then the IoC
         check over net/, and tell the coordinating session what else waits on a real clock: `asio::steady_timer` in the
         heartbeat, ping, retry, server.cpp:61, the pump's `later` and `shortly`, `await_data_lane`'s 5 ms poll, and
         `Paths::adopt_and_wait`'s real `future.wait_for` guard (kept: it lets a worker go at stop() while the client's
         handshake bound is on a clock that may not move).
       - **Also in 0.16.0 (the coordinating session, 2026-12-22, relaying the maintainer's "Move in 0.16.0" as covering
         every client timer; not reopened):** each red first on a still clock, stop() proven: the client's `_heartbeat`
         (client.h:499) and `Probe::timer` (client.cpp:1626); the pump's `later` (paths.cpp:856); `Paths::shortly`
         (paths.cpp:1247); `await_data_lane`'s 5 ms poll (paths.cpp:1280) replaced by a TimeWait for the bound woken by the
         lane's own signal, not a shorter sleep; `adopt_and_wait`'s `future.wait_for` guard (paths.cpp:1042) removed, with a
         frozen-clock test that stop() releases the worker (any case only the guard ends goes to the coordinating session
         before it is kept). The server's `_accept_pause` and `Handshaking::timer`, and a timer rule in ioc_check_test.cpp,
         wait on the maintainer's answer, relayed.
         **Answered 2026-12-22, "Both in 0.16.0":** the server's `_accept_pause` and `Handshaking::timer` move onto the port, each
         red first on a still clock with stop() proven; ioc_check_test.cpp gains a timer rule (steady_timer, system_timer,
         deadline_timer, sleep_for/sleep_until, a future's or condition's wait_for/wait_until outside the adapters and the
         root), seen red against today's tree, then green. Order: the client, then these. Outside net/ and reach/ the rule
         also meets node.cpp, listen/, supervise/, agree/, status/ and sched/ (about 30 files): what they get is asked of the
         coordinating session.
         **Answered 2026-12-22, "Rule + exceptions":** sites outside the client, the path maker and the server go on a named
         exception list (file, reason, real wait or not); what is not a real wait is fixed in the rule's matching, not
         listed; a test fails on an entry that no longer matches, so the list only shrinks; the real waits listed move in
         0.17.0 (design and CHANGELOG).
         **Done, pushed, not yet built (2026-12-22):** the server's red 21263e65 (`ServerWaits.*`, net_server_test.cpp end:
         a handshake's bound and the accept pause, ten minutes on a SteppedTime, each ended by its step, and stop() ending
         each on a clock that never moves; `ServerOptions::accept_pause`, 100 ms, added so a test can set it) and green
         fb27c4c6 (`Handshaking::bound` and `_accept_pause` are TimeWaits on `ServerOptions::time`; stop() `expire()`s the
         pause, whose task ends the operation it holds). The rule's red d3b8cfe0 ("real timer": adapters and root only)
         and green a41fa089 (19 files listed `later`, "moves onto its owner's TimeSource in 0.17.0"; the include lines,
         `Node::sleep_until` and `wait_for_change` are not matched).
       - **Health loop moved (87f137ab; reds 02d19532, `HealthWaits.*`, on a SteppedTime polled hourly):** the heartbeat,
         each ping's bound and each retry's pause are TimeWaits on `liveness_time()`; stop() expires them. Not yet built.
       - **The path maker's polls, approved 2026-12-22 (the coordinating session's ruling):** the pump's `later` (paths.cpp
         ~855) and `Paths::shortly` (~1246) retry, every 5 ms of real time, a send the session refused as full
         (`Client::Paced::full`); `await_data_lane` (~1270) polls `has_route` every 5 ms. Mend, new API in 0.16.0: a session
         "room" signal (posted to the caller's executor when the outbound queue takes again, surfaced through `send_paced`)
         and a client route-arrived signal. Conditions: no lost wake-up (the waiter registers before it re-checks; that
         interleaving forced once with a seam, red first, no reruns); each wait keeps a bound, a TimeWait at the caller's
         deadline (await_data_lane: its bound, woken early by the route); stop() ends every room and route waiter on a
         clock that never moves; reds: a full queue that drains wakes the sender with no step, a route that arrives wakes
         await_data_lane with no step, the bound ends each on a step. Then `adopt_and_wait`'s guard goes, its frozen-clock
         stop test proving nothing else needed it. Both signals documented in the API docs and the CHANGELOG.
         **State (2026-12-22):** the red is 2a1ca1ea (pushed: the API stubbed, `SessionRoom.*` and `RouteSignal.*`).
         The session's and the client's green are written, uncommitted in build/timers/wt-timers (`Session::tell_rooms`;
         `Client::take_route_waits_locked` at the three installs, `tell_route_waits` posting them in order, stop() telling
         false): keep them out of the next commit. The path maker's side is committed as work in progress over the stubs
         (paths.cpp/.h, not compiled yet): `Paths::Waiter` and `make_waiter()`, ended by stop() inline; `await_data_lane`
         on when_route plus a TimeWait at `enough` (hook before registration); `adopt_and_wait` without `until` or guard;
         the pump's `room()`/`await_room()` with a `RoomWait` per direction and a bound at `finish_wait` ending the circuit
         (`later` gone); `send_until_taken(..., until)` with room and a bound; the relay's `advance` on room, a leg that
         takes nothing within `finish_wait` `lost()` (`shortly` gone). **Committed and pushed:** the path maker's tests,
         red over the stubs, 78ab04c7 (`ReachPathsWaits.ALaneWaitEndsOnTheStepOfItsBound`,
         `StopEndsALaneWaitOnAClockThatNeverMoves` on `LaneWaitRig`; `LevelZero.ALaneThatComesUpWakesItsWaitWithNoStep`,
         `StopEndsAnOpenersHandshakeWaitOnAClockThatNeverMoves`, `AnEndWhoseSessionNeverDrainsEndsItsCircuitOnTheFinishBound`,
         the last through a new tests-only `PathsConfig::full_hook` / `NodeConfig::relay_full_hook`); the client and session
         green 835e9ab9 (with the health green's `-Wshadow` mend). The two stop/bound tests pass on any code with a stop or
         bound, so their red is a deliberate break, local scratch commits never pushed (build/mut/wt-mut): 0b4f9074 (stop()
         ends no waiter), e7a01e50 (no bound on a wait for room). CHANGELOG entry written (Unreleased, "New, API: a
         session's room and a client's route are told"); the header docs were written with the stubs. **Next:** read
         build/runs6.log (below), then
         report to the coordinating session (section "Tell" below). **The design:**
         - `Session::notify(..., sent, room)`: a refusal for a full queue (not `too_large`) registers `room` in
           `_rooms` (session.h, guarded by `_mutex`) under the lock that refused, so there is no window to miss;
           the write completion's `rest` (after `_queue.written()`) posts every room `true`; `mark_closed` posts
           them `false`. Red stub: `(void)room;` (in place now).
         - `Client::send_paced(..., sent, room = {})` passes it through. `Client::when_route(peer, lane, executor,
           told) -> uint64_t` (0 when told at once): looked at and registered under `_mutex`; told `true` at
           the three route installs (connect ~1089, `admit` ~1156, `install_dialled` ~1395, after
           `reconcile_locked`, posted outside the lock), `false` at stop(). `drop_route_wait(id)` lets a
           caller whose bound passed go, so waits do not pile up.
         - Paths: one `Waiter` (mutex, `condition_variable_any`, done, why), held in a list stop() ends. No
           `wait_for` and no sleep. `await_data_lane`: hook (the seam, before the registration), `when_route`,
           a TimeWait at `enough` via `keep_bound()`, then the waiter's plain wait; drop the route wait after.
           `adopt_and_wait`: the adopt verdict or stop() ends the waiter; the guard goes. The pump's `carry`
           and `pay` and `send_until_taken` pass a `room` posted to their strand or `_io`, with a bound by
           `once_at(now + finish_wait)` and a generation, so a session that never drains ends the circuit
           (today's code has no bound there: that test is the real red).
         - Tests: `SessionRoom.*` (net_session_test.cpp: `max_messages = 1`, `dialler_written` holding
           `news_for_test` writes; drained tells true with no clock; close tells false), `RouteSignal.*`
           (net_client_test.cpp, end: arrives, already there, stop tells false, dropped never told), and the
           path maker's in reach_paths_test.cpp. Polling today passes the "wakes with no step" tests; their
           red is the stubs, and the IoC timer rule refuses the sleep_for. Tell the coordinating session that.
       - **Runs, 2026-12-22:** runs3 hung on a silent ssh and was stopped at 17:42Z; only carred ran (red, as expected:
         `ACircuitBegunOnControlMovesItsBulkOntoDataOnceItIsUp`). Now build/runs5.sh into build/runs5.log, one detached
         worktree (build/chain/wt-chain) checked out per step, ssh keepalives added: the green at 14b25836 (wide filter plus
         `HealthWaits.*:ReachPaths*`), then the reds healthred 02d19532 (`HealthWaits.*`), pmred f2d5de98
         (`ReachPathsWaits.*`), timersred d3841341, timerred 7fe714a8. B and 87f137ab are compiled first there. **The green
         did not build:** 87f137ab's `await_retry` shadows `stopped` in its TimeWait's task (-Werror=shadow, client.cpp); mended
         in wt-timers (`stopping`), so the green is rerun at the branch tip after the signals land. **runs5 ended 2026-12-22:**
         timersred red on the three `ClientWaits` bounds, timerred red on both `LevelZeroWaits`, as expected; healthred and
         pmred did not build (a dangling else in reach_paths_test.cpp, mended at the tip in f7aabc46).
       - **runs6 (started 2026-12-22, build/runs6.sh into build/runs6.log):** the green at f7aabc46 (wide filter, with
         `IocCheck.*:ServerWaits.*:Server.*`), then each red as a local scratch commit (never pushed) carrying the later build
         mends, mapped in runs6.sh's head: sigred, srvred, iocred, healthred, pmred, mutstop, mutroom. Expected: green all pass;
         sigred fails `SessionRoom`/`RouteSignal` and `ALaneThatComesUp...`; srvred the four `ServerWaits`; iocred
         `NothingOutsideTheRootAndTheAdapters`; healthred the four `HealthWaits`; pmred the five `ReachPathsWaits`; each break red.
         **runs6 ended 2026-12-22:** healthred red on all four `HealthWaits`, pmred red on all five `ReachPathsWaits`, as
         expected; every tree with the pump's room wait failed to build on g++ (`RoomWait` named in a declaration before the
         struct), mended in b6707e8c.
       - **runs7 (b6707e8c):** srvred red on all four `ServerWaits`, iocred red on `NothingOutsideTheRootAndTheAdapters`, as
         expected. The room-bound test failed in the green ("no chunk of the circuit was sent"): its full hook went to
         `!config.relay` nodes, and every node has `relay` on by default, so no node had it; mended in 99af72b5 (every node).
         **mutstop passed:** with Paths::stop's waiter end removed, the opener's test still ends, in 86 ms.
       - **runs8 (99af72b5):** mutroom now red at the bound (lines 1273, 1274), as it should be; mutstop passed again; the green
         **segfaults** after the LevelZero suite passes, in `ReachPathsWaits.AnObservationEndsOnTheStep` (runs7 crashed in
         `ManyTransfersAtOnce...` instead: order-dependent, unexplained); sigred timed out (124) after its expected red.
       - **runs9 (running, build/runs9.sh into runs9.log):** a probe scratch 7de9b2e9 (stop break plus stderr lines in
         adopt_and_wait and Paths::stop) to see what ends the opener's wait without the waiter end; `ReachPathsWaits.*` alone
         at 99af72b5; the green under gdb for a backtrace (runs9-gdb.log). **Found (runs9):** (a) the segfault is the
         four `ReachPathsWaits` tests' `told` promise, declared before `Io io`: the TimeWait it keeps outlived the io and its
         strand died after the strand service (also alone, `ReachPathsWaits.*` crashed); mended in 6cdfdc1a. (b) The probe:
         the opener's adopt is told "handshake read: Operation canceled" before Paths::stop runs, because Node::stop's
         `cancel_outbound_calls` stops the client first (traced: `NetTransport::stop_calling` is `Client::stop`,
         which takes `_dialling`, the adopts' handshakes included, and cancels them). So the node test proves the ruling at the node, but never reaches
         Paths::stop's own waiter end. **Next:** a Paths-level red, `ReachPathsWaits.StopEndsAnAdoptWaitWithTheClientRunning`
         (own client with a control route to a hub Node of the cluster key, the relay's `Caller` faked to answer
         relay_open with a circuit, the full hook on so the opener's hello never leaves, the client left running, then
         `paths.stop()`), then the green rerun (6cdfdc1a plus that test) and sigred. **Written (56c43b76):** a
         `BarePeer` hub with a real route, the Caller faked, `full_hook` refusing the hello (the room bound is a
         `once_at`, cancelled at stop, so nothing but the waiter end lets the worker go; a red stops the client to end).
         Its break is scratch c39fd269 (`(void)waiter;` at stop). **runs10:** the break aborted in the new test
         ("FrameOpener: a route table is required"; the client now has `with_dannan_types()`). The green 56c43b76
         passed 39, then aborted in `LevelZero.TheNextMoveUpWaitsForTheNodesTime`: `simultaneous_open`'s
         `connected()` called `local_endpoint()` on a socket closed under it (EBADF, uncaught). **Found:** an
         attempt's bound, or the window's end, closes `tcp` on the strand when the connect has succeeded but its
         handler has not yet run; a step posts that close from the stepping thread, so a stepped clock makes the
         order likely. **Recommended fix, reported to the coordinating session first:** the bound and the
         window `cancel()` the connect instead of closing it, so only the handler closes the socket, and the
         handler takes a success at its bound as a connection. The deterministic red needs a single-threaded io driven
         by the test; the coordinating session is asked whether a seam is wanted instead.
         **runs11 (build/runs11.log):** the break (scratch 232f66d7 on 1cbd8d5e) red on exactly
         `StopEndsAnAdoptWaitWithTheClientRunning` ("stop() did not let the worker in the handshake's wait go",
         30 s, then the client's stop ended it), 7 others passed; the green 1cbd8d5e `ReachPathsWaits.*` 8 of 8.
         The stop condition is proven. **Waiting on the coordinating session:** the punch race's proof (A, a
         test-driven io, recommended; B, a seam). Then: the fix and its red, the wide green, sigred, mutroom.


## The hybrid clock starts from the larger ceiling when custody was given later (Mimir's), in 0.16.0 (2026-12-23)

One squash onto develop, 773ee7d9, from fix/custody-ceiling (placed in 0.16.0 by the maintainer, "Yes, in 0.16.0").

- The fault: a node given key custody after running without it read only its new, empty sealed counter and never the plain `clock/hlc-ceiling`, so
  its clock began at the wall, and with the wall behind that ceiling a stamp could repeat. Every node given custody late was on this path.
- The mend: `NodeCeiling::load()` (node.cpp) takes the larger of the sealed counter and the plain file, and the first raise seals it. A plain file that
  is there and cannot be read refuses the start, as before. `dannan-custody ceiling` answers the larger and names the file it is in.
- Tests: a node given custody with its wall behind the plain ceiling stamps above it and seals it; a state whose counter equals the file (as a host's
  own carry leaves it) starts cleanly; the tool answers a plain ceiling above the sealed one.
- Red: on the code before (scratch, the mend out; runs19, on a build machine), 2 of 17 on the filter failed, the two that need the mend
  (`Node.ItsHybridClockGivenCustodyStartsAboveThePlainCeilingLeftBehind`, `CustodyTool.CeilingUnderCustodyAnswersAPlainOneAboveTheSealed`); the equal
  ceilings case passed there, as it should: it guards a start that already worked. Green is the gate.
- Gate on a build machine, at fe740bab: build 0, dannan_tests 2791 passed, none failed, docs 0. ci.sh check 0. fe740bab is what landed, outside TODO.

Docs: CHANGELOG, guide/clocks.md, the dannan-custody man page.

## A plain change stamped above the slot's floor (Kvasir's), in 0.16.0 (2026-12-23)

One squash onto develop, d57c6e30, from feature/stamped-change (placed in 0.16.0 by the coordinating session; option 1, the scope).

- `Agreement::change_stamped()`: a plain change whose Change is handed its commit stamp, above the slot's stamp floor, the stamp in its Outcome.
  `Accept::stamp`: an acceptor refuses it at or below its slot's floor and tells the floor, otherwise takes it and raises the floor to it; the proposer
  stamps again above a refused floor, on the fast path as well. Wire 1: an accept's form byte after forget_floor (prefix, stamp), and an accept's refusal
  may tell the floor. Refused with deltas and with a repeatable change; every replica must serve the floor.
- Scope (option 1): a raise orders a stamped change of its own name only. An adopter commits a found change with its own stamp, so a raise of another
  name in between does not order it (`StampedChange.AdoptedAfterARaiseOfAnotherNameIsNotOrderedByIt` asserts this); stated in agreement.h.
- Red: the stub, 3 of 10 failed (clock behind, fast path, repeatable; runs16). Three breaks (runs18): adoption of the lowest ballot failed both adoption
  tests; no acceptor check failed both acceptor tests and the fast path; the stamp left off the wire failed the wire test and five riding on it. Green
  34 of 34 on its filter.
- Gate on a build machine, at 79dd9a8c: build 0, dannan_tests 2788 passed, none failed, docs 0. ci.sh check 0. 79dd9a8c is what landed, outside TODO.

Docs: CHANGELOG, agreement.h, caspaxos.h, guide/transactions.md.

## A snapshot read's raise orders later commits above it (Kvasir's), in 0.16.0 (2026-12-23)

One squash onto develop, d144ae04, from feature/snapshot-raise (placed in 0.16.0 by the coordinating session).

- The guarantee already held: an acceptor raises its slot's stamp floor on a prepare as well as an accept, so a raise to S by an identity change orders
  every later commit in the slot above S. Now documented (agreement.h, the transactions guide) and tested: four `SnapshotRaise.*` tests (a transaction
  laying its own intents, register transactions from every node, a lock on the fast path told the floor, a raise below the floor a silent no-op).
- Red: a break that never sends the caller's raise (a1b5d6e1) failed all four; green 91 of 91 on the floor's neighbours (runs15, on a build machine).
- Gate on a build machine, at 151c39fe: build 0, dannan_tests 2779 passed, none failed, docs 0. ci.sh check 0. 151c39fe is what landed, outside TODO.

Docs: CHANGELOG, agreement.h, guide/transactions.md.

## JSON integers past 64 bits refused on request (Ilmarinen's), in 0.16.0 (2026-12-23)

One squash onto develop, fef9044b, from feature/json-refuse-wide (the coordinating session's ruling: refuse now, exact in 0.17.0).

- `json::ParseOptions` and a `json::parse` overload taking it. With `refuse_wide_integers` (off by default) a parse refuses an integer outside int64
  and uint64, which Boost.JSON otherwise makes a double, and `why` says at which byte it began.
- Red: on the code before, 1 of 7 tests failed (`Json.ARefusingParseSaysWhereAnIntegerPast64BitsBegan`); green 7 of 7 (runs14, on a build machine).
- Gate on a build machine, at b4d6c86f: build 0, dannan_tests 2775 passed, none failed, docs 0. ci.sh check 0. b4d6c86f is what landed, outside TODO.

Docs: CHANGELOG, the header's contract.

## The wire version tests on a kernel without BBR, in 0.16.0 (2026-12-21)

One squash onto develop, 06ee4661, from fix/wire-test-sockets. Tests only: hosted run 50879466389, the first of the named types, was red on four WireVersions tests.

- They count every warning a node logs, and a node whose kernel has no BBR warns of that as well. The build machines have BBR, so the gate was green. The tests'
  node now gives its socket options to its server too, and the four ask for the system's own congestion control.
- Red, on a copy whose BBR is made unavailable: the same four tests, as on the hosted runners. Green with the mend on that same copy.
- Gate on a build machine, at 182d6e25: build 0, dannan_tests 2772 passed, none failed, docs 0. ci.sh check 0. 182d6e25 is what landed, outside TODO.

Docs: none; nothing outside the tests changed.

## 64-bit types and owners registered by name, wire 4 alone, in 0.16.0 (2026-12-21)

One squash onto develop, e49ee05b, from feature/named-types (the maintainer's decisions of 2026-12-20 in the plan; the design's "Wire 4"; the wire spec, section 4).

- A message type and a memory owner are 64-bit numbers worked out from a name (the first 8 bytes of its SHA-256), so Dannan keeps no registry of ranges.
  Two names on one number are refused where the second is registered. `contract/names.h`, `net::message_type()`, `sched::memory_owner()`.
- The frame header is 32 bytes; a message of several fragments always tells its total. Wire 4 is the only one spoken: a whole cluster stops to move.
- A proven peer of another wire is sent a proven refusal naming the versions, and each end warns once per peer and counts. A stranger is told nothing. A dialler
  closed on without a word (0.15.0's way) logs its own versions and what the other may be.
- Five tests went with wire 3's behaviour, two in net_session_test.cpp and three in net_assembler_test.cpp; the last three have a wire-4 test each instead.
- Red: ten mutations of the built tree, each failing the test meant for it (build/types-mutate.py).
- Gate on a build machine, at a73307df: build 0, dannan_tests 2772 passed, none failed, docs 0. ci.sh check 0. a73307df is what landed, outside TODO.

Docs: CHANGELOG, LLMS.yaml, upgrading.md, overview.md, guide/delivery.md, guide/nodes.md, README, the wire spec.

## An unfinished call goes with its node, in 0.16.0 (2026-12-21)

One squash onto develop, bc7a88c0, from fix/run-cycle. A leak the prefix mend (0b8853ef) brought in, found by hosted ASan; no release has it.

- `Run` owned the `Watch` its deadline's wait holds, and the `Watch` the run; the sweep the same. One unfinished when its node stopped was never freed. The wait
  alone owns the `Watch` now.
- Red on 0b8853ef's code: `RunRelease.AnUnansweredCallGoesWithTheWaitItsNodeDrops` and `AnUnfinishedSweepGoesWithTheWaitItsNodeDrops`.
- `ARunningNodeKeepsNoCallPastItsDeadline` and `ARunningNodeKeepsNoSweepPastItsDeadline` (asked for by the coordinating session) are green on that code: a
  running node did not grow. With both let-gos removed from that code they are red, all 64 calls and all 64 sweeps held.
- Gate on a build machine, at 62705254: build 0, dannan_tests 2745 passed, none failed, docs 0. ci.sh check 0. 62705254 is what landed.

Docs: none; no release has the fault, so the CHANGELOG does not name it.

## A peer's return told, in 0.16.0 (2026-12-21)

One squash onto develop, 0928f4e9, from fix/missed-return (Ilmarinen's finding; the shape accepted by the coordinating session, 2026-12-21).

- A peer silent past `dead_after` and heard again before the next roster reading was told to no watcher. It is now told as `left`, with the record last
  held, then `joined` with the new one; an advert watcher is told the withdrawal, then the value. No new kind. A behaviour change: consumers now see the pair
  after a short silence where they saw nothing before.
- `Membership` numbers each arrival, roster-wide and never reused (`arrived()`); `Node::topology_changed()` compares it with the one last told.
- Red: four `SimReturn` tests on the old code (heard directly, by gossip, across a restart, and an advert watcher). A fifth, two peers lost together
  (Ilmarinen's case, seen by it on 0.14.2 too), is red with the comparison taken out. Two `Membership` tests of the arrival number came with the mend.
- Gate on a build machine, at bfa918be: build 0, dannan_tests 2741 passed, none failed, docs 0. ci.sh check 0. bfa918be is what landed.

Docs: CHANGELOG, upgrading.md, guide/membership.md.

## A prefix in one slot, names paged, runs released, in 0.16.0 (2026-12-20)

One squash onto develop, 0b8853ef, from feature/prefix-slot (the coordinating session's mend before the tag, 2026-12-16; design 5c, "As built").

- `Registers` takes a separator byte last and places a name by the part before the first one, so a prefix holding it is in one slot; any other prefix,
  or a change outside the prefix's slot, is refused. `read_prefix()` takes no slot. No prefix is guarded until `Registers::misplaced()` has made one whole
  pass and found every name where the facade places it. Red: the guard held with a name under the prefix in another slot; 16 of 16 broken copies (build/breaks-slot.py).
- `AcceptorStore::load_page(slot, prefix, after, limit, done)`, with a default over `load_prefix()`; `MemoryStore` walks its map. names(), misplaced(),
  recovery, repair and read_prefix() page through it. Red: both `StorePage` cost tests without it.
- A finished call, sweep or waiting fetch no longer holds its run, its caller's functions or its answer till the deadline (a small `Watch`); the fault dates
  from 0.9.0 (CHANGELOG). Red: four `RunRelease`/`FetchRestart` tests on the old code. About 667 B a call stays till its deadline, a known bound.
- `read_prefix()` moves its pages on instead of copying them a page. Red: `PrefixReadCost` 18.6 against 42.6 allocations a name at 16 and 64 pages.
- One node, one group: 100k names, the pass 0.69 s, read_prefix() 0.51 s, peak 251 MB (were 20.8 s, 21.5 s, 1.17 GB); 1M, 4.3 s, 4.2 s, peak 1.9 GB.
- Gate on a build machine, at 55f0127b: build 0, dannan_tests 2734 passed, none failed, docs 1 (three members of the new structs undocumented). At cb111c60, those
  three comments added and nothing else outside TODO: docs 0. ci.sh check 0. cb111c60 is what landed.

Docs: CHANGELOG, LLMS.yaml, upgrading.md, guide/transactions.md, design 5c.

## Host checked, and the absolute form taken, in 0.16.0 (2026-12-20)

One squash onto develop, ae13e446, from feature/host-target (the maintainer's 2026-12-16 answer: in 0.16.0).

- The HTTP server answers 400 to an HTTP/1.1 request with no Host, and to any with several Host lines or an invalid one, before any route or
  /health (RFC 9112 3.2). An absolute-form target (http or https, no userinfo) is served, its authority taken as the host (3.2.2).
- `http::Exchange::host()`: the target's authority, else Host, else empty. `Exchange`'s constructor, which only the server calls, takes it after the scheme.
- Red check: with the Host check and the absolute branch taken out, 3 tests fail (the two new ones and the strict-target test turned round).
- Gate on a build machine, at 5e342514: build 0, dannan_tests 2711 passed, none failed, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG, upgrading.md.

## A clock offset has an age, in 0.16.0 (2026-12-20)

One squash onto develop, 34d8db87, from feature/clock-age (Lugh's ask of 2026-12-11; the decision of 2026-12-20 in the plan).

- A sample expires after `NodeConfig::clock_sample_lifetime` (`cluster.clock_sample_ms`, 60 s by default); the shortest round trip of those
  not expired is believed, and a peer with none counts as not yet probed. Samples are kept for agreed members and active peers only.
- `Nodes::clock_sample()` gives the believed offset with its age; the admin route shows it. `membership::ClockOffsets` takes a time source and the lifetime.
- Red check: a copy with the lifetime ignored, in what is dropped and in what is believed, fails 4 tests (3 ClockOffsets, 1 SimClock).
- Gate on a build machine, at dd984b7f: build 0, dannan_tests 2709 passed, none failed, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG, LLMS.yaml, config.md, guide/clocks.md, upgrading.md.

## The prefix guard (Lir's), in 0.16.0 (2026-12-16)

One squash onto develop, 527fe9b7, from feature/prefix-guard (TODO/2026-12-13-0.16.0-design.md, section 5c, reviewed by Lir).

- `Agreement::change()` and `Registers::change()` take a `PrefixGuard`: committed only if no name under the prefix in its slot was written, cleared or
  created since the revision `read_prefix()` gave. Refused unless every replica of the set publishes that it checks one.
- `AcceptorStore::load_prefix()` has a default, so a store need not change. A failed guard may come with `unknown`; a strict read settles it.
- Red checks: step 1 9 of 11 tests red on its stub; steps 2 and 3 6 tests red on theirs (the acceptor's rules and the load by prefix; two more state what a stub does not break); 24 of 24 broken copies red (build/breaks-prefix.py). Four passed at first and
  were met by new tests (a change that never was; an old advert; a page repeated; an empty prefix without a majority).
- Gate on a build machine, at 7ae0ca9c: build 0, dannan_tests 2703 passed, none failed, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG, LLMS.yaml, guide/transactions.md, upgrading.md.

## Signed URLs (Aonbharr's D7), in 0.16.0 (2026-12-16)

One squash onto develop, 694a7961, from feature/signed-urls (TODO/2026-12-15-d7-signed-urls.md, with the coordinating session's rulings).

- `http::UrlSigner`, `UrlGrant` and `UrlKeys` (`http/signed_url.h`): HMAC over SHA3-256, keys of 32 bytes or more, older keys beside the current one.
  `check()` gives an Outcome with what was granted or the reason, against a `now` passed in. The query is covered unless `open_query`, itself signed.
- A fuzz target, `http_signed_url`.
- Red checks: 16 of 16 tests red on a stub; 47 of 47 broken copies red (build/breaks-d7.py), one of them only after a renamed parameter was added to the
  tests.
- Gate on a build machine, at 10a7ba2b: build 0, dannan_tests 2637/2637, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG, LLMS.yaml, guide/index.md.

## Answers compressed for who accepts them (Aonbharr's D5), in 0.16.0 (2026-12-16)

One squash onto develop, d699b78e, from feature/compression (TODO/2026-12-15-d5-compression.md, with the coordinating session's rulings).

- `http::Compression` in `ServeOptions` and `StaticSiteOptions`: off until a media type is named, 1 KiB least, 1 MiB most held whole.
  `http::choose_encoding()` is the negotiation by itself.
- The gzip form has its own tag; preconditions, ranges and If-Range are of the form sent. Only on a method other than GET and HEAD does
  `evaluate()` take the gzip form's tag for the plain one's.
- Red checks: 20 tests red on the old code; 40 of 40 broken copies red (build/breaks-d5.py).
- Gate on a build machine, at 217306a2: build 0, dannan_tests 2621 passed, none failed, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG, LLMS.yaml, guide/index.md, upgrading.md.

## The two sanitizer faults, and the fuzz smoke's order, in 0.16.0 (2026-12-16)

One squash onto develop, dcedae89, from feature/http-sanitizer-faults. Hosted CI's asan jobs had found the first two at 67baf52f.

- `http_date()` overflowed (undefined) for a time in the clock's first day, 21 September 1677, as a request's date can be.
- Three tests left a held read's callback where it held its own source: 30,405 bytes leaked. `BodySource::read`'s contract says it now.
- A fuzz mutation's two draws were arguments of one call, so x86-64 and arm64 tried different inputs. They are drawn in a stated order, and
  `FuzzHarness.MutationIsTheSameOnEveryCompiler` pins the result.
- Each was seen on the old code. With the mends, under ASan and UBSan on arm64: `Http*` 182 and `Fuzz*` 11 pass, with no report.
- Gate on a build machine, at eb4682cc: build 0, dannan_tests 2588/2588, docs 0. ci.sh check 0. The gated tip is what landed.

Docs: CHANGELOG.

## The forwarded data transact and names() from outside, in 0.16.0 (2026-12-16)

One squash onto develop, d628fb34, from feature/forwarded-transact (section 5b of the 0.16.0 design, with the coordinating session's three
conditions, each with a test). A node outside a slot's serving set sends each step of a transaction to a member of it.

- The steps as data (`agree/txn_step.h`), one `step_on()` for every change, the wire (`StepMessage`, `StepAnswer`, `agree_list` 37 with its reply
  123), `Agreement::Stepping`, `TxnOutcome::forwarded` and `Outcome::forwarded`; `Registers::names()` asks one member after another.
- Mended on the way: a slot that came back to a node whose own view was the old set of 0.15 members was refused; where every member refuses, the slot's acceptors
  are asked where it is, once.
- A lock is not repeated after a silent member; a names page is, since a page changes nothing. The page's silence is bounded by `page_wait` and
  `first_round` together.
- Red checks: 36 of 36 broken copies (build/breaks-5b.py). Gate on a build machine, at 3c598545: build 0, dannan_tests 2586/2586, docs 0.
  ci.sh check 0. Nothing else landed on develop outside TODO after develop was merged in, so the gated tip is what landed.

Docs: CHANGELOG, LLMS.yaml, guide/transactions.md, upgrading.md.

## A body source, preconditions and ranges (Aonbharr's D3, D2 and D1), in 0.16.0 (2026-12-15)

Three squashes onto develop, stacked: 0ad5e447 from feature/body-source, 6c56e152 from feature/conditionals, 49e8cae6 from
feature/ranges. Nothing else landed on develop outside TODO after they were merged with it, so each gated tip is what landed.

- D3: `http::Exchange::serve(Representation, ServeOptions)` answers from an `http::BodySource` a piece at a time; `http::FileSource`;
  `ServeOptions::always`, with the fields that frame or describe a body refused; `http::StaticSite` answers through it. Red checks: 35 of 35
  broken copies. Gate on a build machine, at eafbd89f: build 0, dannan_tests 2481/2481, docs 0.
- D2: `http::evaluate()`, the three date forms, `ServerOptions::wall`, `http::CacheControl`, `add_vary()`, `set_age()`. Mended: a 204 or a 304
  carried a Content-Length. Red checks: 41 of 41. Gate at 454ddea9: build 0, dannan_tests 2507/2507, docs 1 (ten members without
  comments); at d73b4f7a, which adds comments alone, docs 0.
- D1: 206, `multipart/byteranges`, 416 and If-Range; `http::parse_ranges()`; `ServeOptions::most_ranges`; `ServerOptions::entropy`, without which
  several ranges are answered whole. Red checks: 43 of 43. Gate at 9773f794: build 0, dannan_tests 2530/2530, docs 1 (members without
  comments); at 4030f36d, which adds comments alone, docs 0.

Docs: CHANGELOG, LLMS.yaml, guide/index.md, upgrading.md. ci.sh check 0 on each.

## Guards across several slots, the stamp floor and the forget floor, in 0.16.0 (2026-12-15)

One squash onto develop, e62c1c46, from feature/multi-slot-guards. A transaction may guard names in any slots. With every guard in the
first part, the commit keeps its one round; otherwise every guard is checked in a round before it. Each acceptor keeps two floors
in a slot's record, which only rise: `SlotState::stamp_floor`, above which a later commit in the slot is stamped, and
`SlotState::forget_floor`, the highest `changed_at` of a name forgotten there, so a name written and forgotten is told from one never written.
A store says it keeps both by `AcceptorStore::keeps_stamp_floor()` (default: no), and `Agreement::stamps_advert()` is published only then.
An intent records the version it was laid over (format 2), so of two transactions that guard each other's writes one commits. The
adverts are read through `Core::published` and `Core::capable` alone, which read nothing once the Agreement has gone. Docs:
CHANGELOG, LLMS.yaml, guide/transactions.md, upgrading.md.

Red checks: the stamp floor's ten broken copies and the 24 of the guards and the forget floor, each failing a test. Tests rewritten for the new
rules, none deleted: AGuardOnAnotherPartOrOnTheFirstPartsNamesIsRefused, now AGuardNamingOneOfItsPartsNamesOrAnotherGuardsIsRefused;
AGuardInAnotherSlotOrOnTheNameIsRefused, now AChangesGuardInAnotherSlotOrAnyOnItsNameIsRefused; and Snapshots.ACommitIsAboveWhatItsFunctionReadAfter,
which keeps every assertion and gains one. The first gate failed (dannan_tests 139), at a retry that read its node's roster after the node
had gone: Agreement.ATransferTriedAgainAfterItsAgreementHasGoneReadsNoAdverts fails without the mend. Gate on a build machine, at 2e0dbd60:
build 0, dannan_tests 2448/2448, docs 0; ci.sh check 0. What landed differs from that only by d4848b04, one node test and a comment.

## The whole-bounds hook told before the client sees the end, in 0.16.0 (2026-12-15)

One squash onto develop, fe6f562d, from feature/cut-counted. `RouteOptions::total_passed` was told after the connection was cut, so a
client could see the end before the count moved; it is told first. Found by hosted run 49626176895, whose coverage job failed
AdminApi.AnAnswerStillGoingAtItsWholeBoundIsCutAndCounted.

Red check: without the mend HttpServer.TheWholeBoundsHookIsToldBeforeTheClientSeesTheEnd fails (1 of 110), with it 110 pass. Gate on a
build machine, at 66a4eea3, whose code is what landed: build 0, dannan_tests 2364/2364, docs 0; ci.sh check 0.

## A message too large to send, told at once, in 0.16.0 (2026-12-15)

One squash onto develop, 8523b426, from feature/too-large. A change whose accept is larger than a replica's session may queue ended
as silence, at its deadline. Its size is now looked at before any replica is sent it, this node's own included, and a transfer's
joining nodes are looked at too; the session's own refusal is told as standing. Docs: CHANGELOG, running.md, upgrading.md,
LLMS.yaml.

Red checks: on develop's code AChangeLargerThanItsSessionsWillEverQueueEndsAtOnce fails; without the check in `send_accept`,
AnAcceptLargerThanAPeerMayBeSentEndsTheChangeBeforeAnyIsSent and AMoveItsJoiningNodesCannotBeSentIsBegunNowhere fail.
AMoveOneJoiningNodeCannotBeSentIsMadeByTheOthers passes either way: it states what must not be refused. Gate on a build
machine, at d107ce1a, whose code is what landed: build 0, dannan_tests 2363/2363, docs 0; ci.sh check 0.

## A request a majority cannot read ends the change, in 0.16.0 (2026-12-15)

One squash onto develop, 744dfa20, from feature/standing-400. A change whose prepare or accept a majority of its replicas refuse
with 400 `invalid_request` ends once the attempt's answers are in, with their words, as a 413 already did; it was asked again
until its deadline. The one rule is `agree::refused_by`. Docs: CHANGELOG, upgrading.md.

Gate on a build machine, at c3a116e2, whose code is what landed: build 0, dannan_tests 2356/2356, docs 0; ci.sh check 0.

## Progress frames that tell only of work that moved, in 0.16.0 (2026-12-15)

One squash onto develop, ba2f29dd, from feature/progress-frames. A node reports a request to its caller (`call_progress`) only
when its handler noted a step (`net::Progress`) or, once answered, while the session writes. A timer never reports, so a wedged
handler or store is cut at its caller's round. The setting `cluster.answer_work_ms` and `SessionLimits::answer_work`, which
bounded the older timed reports, are gone: they had not been released. An acceptor notes decode and load, a store the parts of
a keep, and a member running a forwarded operation tells its forwarder. Docs: CHANGELOG, config.md, upgrading.md.

Tests: three broken copies were red as meant. node_test.cpp's AnAnswerWorkBoundShorterThanTheRoundIsRefused went with the setting it
tested; AStepNotedAfterTheAnswerOrTheSessionIsHarmless stands in its place. Gate on a build machine, at 55ec8993: build 0,
dannan_tests 2348/2348, docs 0. What landed differs from that only by an unused test constant. ci.sh check 0.
Hosted run 49620957423 (develop at 5dbbefe5) passed all 15 jobs, TSan 2348 of 2348,
Node.ASixtyFourMebibyteValueCommitsOnMimirsBudget among them in 12.8 s.

## ClassWaits by class then arrival, and the relay's credit in whole batches, in 0.16.0 (2026-12-15)

Two squashes onto develop, gated together: 828372a6 from fix/relay-credit-batch, d6a98e5c from feature/class-waits-fifo.

The relay's credit (reach/paths.cpp `pay()`): chunks that landed while a credit was being written made an odd
amount owing, paid whole, so an end that had taken 64 could have paid for 59 and its peer stopped short of the
window. Found by the first gate of ClassWaits, where LevelZero.AnEndHeldByItsWindowWithWindowsStillToReadEndsWithinTheBound
failed once. Forced schedule (pay 8, then 11 each time): the three LevelZero.AnEndHeldByItsWindow* fail every time
without the change and pass with it, as does LevelZero.CreditIsPaidInWholeBatches.

ClassWaits (sched/class_waits.h): waiters are served by class, highest first, then in the order they arrived.
One that does not fit what it shares holds back those behind it; one waiting on its owner's share or its class's
ceiling holds back nothing. `available()` answers a `ClassWaits::Fit`. Filter run 39/39, and two broken trees red as meant. Docs: CHANGELOG, upgrading.md.

Gate on a build machine: build 0, dannan_tests 2347/2347, docs 0; ci.sh check 0.

## The admin stream and route bounds, and the core's 408, in 0.16.0 (2026-12-15, squashed from feature/admin-stream-bounds)

The ruling of 2026-12-14 with the coordinating session's amendments of 2026-12-15 (Decisions). A stream route
declares its largest event (`RouteOptions::event_bytes`, default the body bound): a larger write is refused at
once and counted (`events_refused`), and the stream goes on. Its queue (`stream_queue_bytes`, default four events)
ends the stream behind the write in flight when a write would pass it: it and the queued pieces told false, the
end sent, `stream_overflows` counted. `admin.stream_total` (none by default) bounds a stream's whole life. Any
other route: `admin.transfer` (30 s, per route) and a whole bound of deadline + transfer + 1 s; read_json reads
the body off the deadline and runs what was left of it after, never past deadline + transfer. The core
(dannan/http/server.cpp `total_passed`): at a route's `total`, a body still coming with nothing answered is 408,
anything else closes, and `RouteOptions::total_passed(bool)` is told which (`bodies_timed_out`, `answers_cut`).
`Api::counts()`, served at `GET /api/v1/dannan/bounds` under `dannan:read`; the OpenAPI document carries
x-tir-transfer-ms, x-tir-event-bytes, x-tir-queue-bytes and x-tir-total-ms. Nothing is logged: the counts are
the record. Docs: docs/guide/admin.md (Event streams, Bounds), CHANGELOG, upgrading.md.

Tests, red first: 8 new in admin_api_test.cpp and http_server_test.cpp failed on a red tree with the behaviour
lines out, each for its reason, and pass green (filter run 29/29); the core's close test pins the old close and
the new hook. Three older stream tests that write 64 MiB now declare that event bound. Gate on a build machine:
build 0, dannan_tests 2339/2339, docs 0; ci.sh check 0. Two test defects found on the way and fixed: the core
408 test moved the clock before the exchange's total was armed (and blocked on an unbounded read); the cut test
read the clock count after taking, when the server's write could already be waiting.

## A session test's linger count raced the dialler's close (2026-12-15, squashed from feature/session-linger-race)

`Session.ACancelCrossingTheLastReplyMeetsNoClosedReader` timed out once in the notice fields' first gate run. A test
defect, not a liveness fault: it waited for the clock to hold both ends' lingers as live watchers, but the acceptor's
send-side shutdown lets the dialler close, and close() cancels the dialler's linger, unwatching at once
(session.cpp:533-538, time_wait.cpp:80-89). Where the dialler closed before the test thread looked, the count went
1, 2, 1 and the wait never saw 2. The test now waits for the dialler's close, then checks the acceptor has not closed
outright before its held reader is let go. Red, forced: the old count placed after the dialler's close fails every
time (2 s wait); green 45/45 Session tests. Gate on develop aef20f82 plus the branch: release build clean,
dannan_tests 2329/2329, `tools/ci.sh check` clean. No docs touched.

## The notice fields and the orphan notice, in 0.16.0 (2026-12-15, squashed from feature/notice-fields)

Mimir's notice asks. A `Notice` of a commit that resolves a transaction's intents, committed or aborted, carries
`resolved_txn` and `resolved_count` (the commit's names resolving it, all of that transaction's in the slot). The
Attempt notes each base's intent id (ids only) in `change_bases()` and `fast()`; `Core::notify` counts the names whose
base held X's intent and whose new value is not X's. Wire: notice flag 8, the 40-byte id and a u32 count after the
value; the notice advert is now 2, and the fields go only to nodes advertising 2, so a 0.15 node reads its notices as
before. The orphan: `Attempt::adopted()`, per name, where fewer than a majority of the set among the promisers hold
the base's last change; `notify` no longer skips a read or a decline that adopted one, and tells an adopted name as a
repair (`previous` empty, `repair` set), applied only if newer, so a 0.15 receiver handles it too. A quorum that meets
one copy of a value a majority holds cannot tell it from an orphan, so such a value may be told once more as a
repair that a receiver holding it ignores; `AntiEntropy.ALostNoticeOnANameNeverChangedAgainIsRepaired` showed it,
and is why the orphan is a repair. Docs: agreement.h, the guide, CHANGELOG, upgrading.md. The sim gains
`set_advert`.

Tests: Transact.AResolutionNoticeNamesItsTransactionAndHowManyNamesItResolves,
AnAbortsResolutionNoticeNamesItsTransaction, ANodeThatAdvertisesNoticesAsBeforeIsToldResolutionsWithoutTheFields,
ALateAcceptAdoptedByAStrictReadIsToldToEverySubscriber. Red: the tests and Notice's fields on develop's agreement and
caspaxos: all four fail; green 5/5 with NoNoticeIsSentForTheRecord.

Gate, develop 8447bcc0 (unmoved), on the second build machine: release build clean, dannan_tests 2329/2329, the docs
build clean, `tools/ci.sh check` clean. The first full run failed the AntiEntropy test above (fixed: the orphan as a
repair) and once `Session.ACancelCrossingTheLastReplyMeetsNoClosedReader`, untouched by this change; it is a finding
in ACTIVE.md.


## C: a transaction's function is never run after done or its facade's end, in 0.16.0 (2026-12-15, squashed from feature/fn-lifetime)

Mimir's ask C. The "after done" half already held by construction (agreement.cpp `compute()` runs once, only once
every part has answered, and a failure tells done without it); now stated on `Agreement::transact()`. The gap was
the facade: a transaction holds the facade's shared state, so its `fn` ran after ~Registers. Each Registers object
now has its own lifetime (`Registers::Life`, a shared mutex and `ended`): the transaction's `make()` runs `fn` under
it held shared, and where it has ended aborts the transaction, which says "the facade that began it was destroyed
before its function ran", every name keeping its value. The destructor and both assignments end it, taking it whole,
so a running `fn` is waited for; a copy gets a fresh one. Registers declares its copy and move. Docs: registers.h,
agreement.h, the guide, CHANGELOG.

Reds: develop's facade with the new tests failed AFunctionIsNotRunOnceItsFacadeIsDestroyed; `if (failing) return
give_up();` losing its return (agreement.cpp, part_done) failed AFunctionIsNeverRunAfterDone; a copy sharing its
original's lifetime failed ACopysTransactionOutlivesTheFacadeItWasCopiedFrom; green RegistersTxn 26/26.

Gate, develop 20a3a563, on the second build machine: release build clean, dannan_tests 2325/2325, the docs build
clean, `tools/ci.sh check` clean. A stale object from the red tree (rsync -a times) failed the copy test twice
before it was forced to rebuild; the gate scripts now sync by checksum (Decisions).


## B: the applied window's release, batch and grouped format, and the done guarantee, in 0.16.0 (2026-12-15, squashed from feature/applied-window)

Mimir's ask B, design TODO/2026-12-13-0.16.0-design.md section 6 with rulings 1-9. `AppliedWindow::release(issuer,
open)` forgets an issuer's ids below its lowest open counter, a retry told `Noted::released`; `note_all` notes a batch
all or none, telling `{noted, index}`; format 3 (`AppliedWindowBounds::encoding = WindowEncoding::v3`) groups ids by
issuer at 16 bytes and the reply each, format 2 stays the default and refuses `release`; `decode_count` bounds what a
peer's value may claim; `retire`, `retire_departed(roster)` and `issuers()` drop old issuers. The done guarantee on
`change()` and `transact()`: once done is posted, no accept of the change reaches a majority after a later change of
the same name by the same node has committed (the proposer sends nothing after done, take_last drops the
reservation, a restart's ballot carries its epoch, the fast accept checks its promise). Docs: the guide's "Told
unknown, and applying once", CHANGELOG, upgrading.md, the headers.

Reds, each a tree copy with one break: the acceptor taking an accept below its promise failed the four DoneGuarantee
tests; take_last keeping the reservation failed AReservationUsedByAChangeToldUnknownIsNotUsedAgain; the fast accept's
promise check failed FastPath.IsRefusedWhereItsReservationIsNotThePromise alone (no whole run reaches it past the
other guards); the after-done stop, removed with the deadline stop that also covers it, failed
NothingOfAChangeIsSentAfterItsDone and AnAcceptAskedForWholePastItIsNotSentAgain. Mimir's pinning test
AValueLessChangeCommittedWithNoAcceptSettlesNothing is red against the acceptor break and green on B.

Gate, develop 8dcfca8c merged, on the second build machine: release build clean, dannan_tests 2322/2322, the docs
build with warnings as errors clean (two fixes: the batch structs' members documented, a guide link). `tools/ci.sh
check` clean.


## A write's idle bound tested over a memory link the test drives (2026-12-15, develop 8dcfca8c, squashed from feature/write-idle-test)

Finding (c), hosted run 49452680935's asan x86-64: HttpServer.AWriteItsClientDoesNotTakeEndsAtItsIdle waited only
until the write's bound was armed, but every write completion is progress (http/server.cpp:378), so the kernel taking
bytes after the clock moved pushed the bound on. A test defect; the server misses no end. The test now runs over
`StreamListener::inject`'s 64 KiB memory link: eight 400 ms steps each take a link's worth, then the write must end
no sooner than an idle after the last take. Red: with that progress() removed it is cut at step 4, every time.
Green 3/3 beside its neighbours; gate on a build machine: release build, dannan_tests 2297/2297.

## Wire 4: a message's first fragment tells its total; an old-wire join yields the strand, in 0.16.0 (2026-12-15, develop b43b46e3, squashed from feature/fragment-total)

The 64 MiB tsan stall (Node.ASixtyFourMebibyteValueCommitsOnMimirsBudget): the peer joined a whole large message in
one step on the session's read strand, with no progress noted, so the caller's round went silent and cancelled. At
wire 4 (the handshake now offers 3..4) the first fragment of a message of more than one seals its u64 total ahead of
its payload; the assembler takes one buffer of the total at once, copies each piece in and gives it back as it
arrives, holds what arrives to the total, and charges the total to the incomplete budget from the first fragment. At
wire 3 (a 0.15.x peer) a message whole on the wire waits in MessageAssembler::_joining and Session::join_step joins one
fragment per strand turn, noting progress for its own call; a waiting message can be promoted, discarded or cleared.
Decision: yield the strand rather than a join thread (no new port, no hand-off of the pieces). Tests: channel,
outbound, assembler (joined a fragment a call, discard and clear mid-join, promoted while waiting), session
(ALargeMessageCrossesInFragmentsAtWireThree; AWireThreeJoinLeavesTheStrandBetweenItsFragments on a one-thread io
context). Red, deterministic: the old code served the large message before the small request queued behind it
({65536, 10}); promote() not reaching the waiting messages failed the promotion test. The green run first caught two
test pieces under the pool's floor and that promote() gap. Gate on a build machine: release build, dannan_tests
2297/2297. Docs: channel.h, upgrading.md (wire version 4), CHANGELOG.

## A value fetched in pieces from one store load, one version at a time, in 0.16.0 (2026-12-15, develop a8271d1f, squashed from feature/accept-cut-retry)

- Defect 2: a fetch reloaded the whole value per piece (64 MiB: 4 GiB copied), so a cut large accept could not
  finish its retry's fetch. AcceptorStore::value takes (offset, length) and may answer a range, a part or the whole;
  what lies past the piece is kept for the fetch (Space::Kept) within fetch_keep_bytes and fetch_keep. Each piece
  carries its version's summary (asked only of a node advertising summaries_advert), and a summary change restarts
  the fetch from the first piece. MemoryStore answers the range; max_value moved to caspaxos.h.
- Option A (the coordinating session's decision): a restarted fetch sends FetchMessage::Restart {total, wait_ms}
  after the summaries flag; the holder charges what is past fetch_keep_bytes to the retained-memory ledger
  (MemoryOwner::fetch_kept, foreground) before loading whole, waits no longer than wait_ms, refuses at once what the
  ledger can never hold, keeps the copy with its leases and tops up if the value grew; leases go back with the copy.
  The fetcher names the last refusal in its reason. Agreement's constructor takes the ledger (node passes its own).
- Proof: red first on a build machine with the tests and not the code: the seven FetchRestart tests failed (16
  beginnings against a bound of 2, no refusal, nothing charged), the wire test passed. Green: the fetch filter 64/64.
  Gate: develop c28ea92f merged, release build with warnings as errors, dannan_tests 2285/2285. Hosted CI on develop
  runs the sanitizers. Docs: upgrading.md (the value's range, the restart's kept copy), CHANGELOG.

## The guarded change: a change that commits only while its guards are unchanged, in 0.16.0 (2026-12-15, squashed from feature/guarded-change)

- Mimir's ask A, as accepted (design TODO/2026-12-13-0.16.0-design.md section 5). The core (caspaxos.h/.cpp,
  wire.cpp): Guard, trailing `guards` on Prepare, Accept and PrepareAnswer, the acceptor's rules, guards_broken() at
  the majority. Agreement: the guarded change() and guarded_on(), Outcome's four guard fields, guards_advert(space)
  published in serve(), the gate before any prepare and again before the accept; struct Guarded, where a live intent
  on a guard fails the call at once as guard_held, a decided one is finished first, and an expired one aborted
  (guarded_on's `judge`; Registers passes its clock's judged_at()). transact with guards (TxnPart::guards, first part
  only, decided in the commit round, TxnOutcome's guard fields). Registers change and transact with guards.
- Also in the squash: 7f61a473 (the retire linger count through Node::traffic; upgrade notes).
- Tests: AgreementGuard.* (12) and 2 AgreementWire; GuardedChange.* (10), GuardedTransaction.* (5),
  GuardedRegisters.* (3). Docs: guide transactions.md ("Unchanged since it was read: guards"), CHANGELOG,
  upgrading.md, the API reference in the headers.
- Reds, each seen failing against its named break then green: ALiveIntentHoldsTheGuardToTheDeadline (Guarded passing
  finish_on no stamp aborted a live holder), then renamed ALiveIntentFailsTheGuardAtOnceToldAsHeld against the old
  wait (more than one attempt); AnExpiredIntentOnAGuardIsAbortedAsALockIs with the judge returning 0, now also
  covering the orphan retry committing with the returned changed_at; InterleavingWithNoReaderCommitsBothTFirst
  against an accept ignoring the guard's promise; InterleavingReadAtXAndYSeesTNew against the reader taking the
  lowest ballot (that break fails all three); InterleavingReadAtYAndZSeesTOldAndTNeverCommits against the prepare not
  raising the name's promise. Stepwise.OneIsEndedOnce segfaulted every time in the first full run (the commit round
  read `parts[0]` of a stepwise Transaction, which has none): fixed by Transacting::guarded().
- Gate on the cluster (Release, arm64): `Agreement*:Guarded*:AdminApi.*:Registers*:Txn*:Transaction*` 164 of 164;
  full suite 2260 of 2260; docs gate clean; exports 1586, nothing outside the interface; check (header block 431
  files, format 430). Accepted by the coordinating session before the full gate.

## A stream's idle bound tested from its write's last progress (2026-12-15, develop fb16d0de)

- Hosted run 49396580039 (TSan) hung in AdminApi.AStreamWhoseClientTakesNothingEndsAtItsIdle: the loopback buffers
  took part of the write after the clock moved, so the idle bound ran from that progress (http/server.cpp:348, 378)
  and one move of a bound told nothing. The code was right; the test assumed the bound ran from the write's start.
- `move_until_told` moves a bound at a time and waits for the write to be told or its bound armed again
  (SteppedTime::await_watched_or and nudge(), test fixture); `after` declared before the server.
- Forced test AdminApi.AStreamsIdleRunsFromItsWritesLastProgress: red on the cluster under the old assumption (line 843,
  told still -1 after one bound), green in `Agreement*:Guarded*:AdminApi.*:Registers*:Txn*:Transaction*` 164 of 164.
- docs/guide/admin.md: what bounds a stream (the idle bound from the last progress, the credential's expiry, nothing
  else; a writer bounds what a slow client holds by waiting for each write's ready).
- Accepted by the coordinating session. Hosted run 49432650682, tsan included.

## Nothing is written after this end's retire notice; a retirement half-closes, in 0.16.0 (2026-12-14, squashed from feature/notify-after-retire)

- Why: the audit after the retiring race (every writer once this end has retired). Real: notify after the notice;
  cancel_transfer and promote_foreground for a call already answered; and the crossing, a cancel or promote written
  while its reply is in flight, which met a closed reader ("Broken pipe"). The coordinating session's rulings: one
  rule, nothing written after this end's notice; and option 1, the graceful half-close with a bounded linger.
- What: `Session::notify` refuses once the notice is queued (sent(false), debug line naming why); `cancel` writes
  cancel_transfer and `promote` writes anything only for a call still pending. A finished retirement shuts the send
  side and arms `_linger` (`SessionOptions::retire_linger`, default `net::default_dead_after`, which
  `ClientOptions::dead_after` now takes) on the session's clock; the peer's EOF closes "retired" as before; past the
  linger `linger_ended` closes "retired" and counts `TransportTraffic::retire_lingers_cut`. 0 closes outright as
  before. `SessionLimits::retire_linger` (client: else dead_after; node: else `cluster.dead_after_ms`), setting
  `cluster.retire_linger_ms` (docs/config.md). `SessionOptions::on_eof`, a test hook on the EOF read. No TLS on peer
  sessions (Dannan's sealed frames on a raw stream socket), so no close_notify. The wire is unchanged: a 0.15 end
  closes outright, which the lingering end reads as EOF, and reads our shut side as EOF, retired by the 0.13.0 rule.
  CHANGELOG.
- Tests: Session.NothingIsWrittenAfterThisEndsRetirementNotice, NoTransferControlIsWrittenForACallAlreadyAnswered,
  ACancelCrossingTheLastReplyMeetsNoClosedReader (the notice write and the EOF read held, forced),
  APeerThatNeverClosesIsCutAtTheLinger (stepped clock, linger - 1 ms open, then closed and counted),
  ACancelStillFreesAWedgedHandlerFromRetirement and AnOutrightEndAndALingeringEndRetireTogether (guards, green on
  the old code); NodeSettings reads cluster.retire_linger_ms.
- Gates: red on the unfixed session.cpp (build/mutant/notice/session.red.cpp): the four fixed tests fail, the
  crossing with the acceptor's "Broken pipe", the guards pass. Green: release suite 2226/2226, docs gate passed,
  check-exports 1580 symbols, ci.sh check passed.

## A progress report is told as of its writing; the names deadline test forced, in 0.16.0 (2026-12-14, squashed from feature/retiring-race)

- Why: hosted arm64 run on 9860a03c: Session.RetiringAdmitsNothingNewAndClosesOnceDrained closed the acceptor
  "Broken pipe". The coordinating session's ruling: cause found and forced, no tolerance of "Broken pipe".
- Cause: a progress tick falling while the reply to the far end's last call was being written found its request
  still owed, and queued a report behind the reply. The far end, holding both notices, closed on the reply; the
  report's write met the closed AF_UNIX socket (EPIPE) before the EOF read that maps to "retired".
- What: `OutboundQueue::push_report(message, names)` marks the session's own report; `next()` drops one whose every
  request is answered or cancelled by its turn, payload back to the pool, counted by `reports_dropped()`.
  `Session::write_next` settles when next() dropped something and found nothing else. A caller's own call_progress
  (notify) is sent as given. SteppedTime gained `watched()` and `await_watched()`. CHANGELOG.
- Tests: Session.NoProgressReportFollowsTheReplyToTheLastCall (stepped clock; the reply's write held while the tick
  falls, the dialler's notice held so it cannot close first); Outbound: a report dropped or written as its requests
  stand, a caller's notification never judged, a report refused for room. RegistersNames.TheDeadlineIsHonoured
  now bounds the page's time both ways on the world's stepped clock (it had passed on the stub, which answered at once).
- Gates: red, the session test without the fix (a report written after the last reply), every time; the deadline
  test against registers.cpp without its round's deadline check (no page in 8,000,000 steps). Green: release suite
  2220/2220 (2216 + 4), the docs gate, check-exports 1579 symbols, `ci.sh check`.

## Registers::names, a strict page of a slot's names, in 0.16.0 (2026-12-14, squashed from feature/registers-names)

- Why: Mimir's SCAN and KEYS over a slot, after the slot function (the coordinating session's order of 2026-12-14).
- What: `Registers::names(slot, after, limit, deadline, executor, done)` answering `NamesPage` (agree/registers.h);
  `Registers::Names` (registers.cpp) pages every member of the set at once, this node through call_on to self,
  merges the pages, drops answers on an older record and pages again on a newer one, waits out a pending move, and
  decides by a strict read each name the pages do not agree on. `Agreement::held_on` reads this node's own values
  to tell a transaction's lock from a value. Every member, not n-q+1: with n-q+1 an even set never shows a
  majority and every name would be read. Guide (docs/guide/transactions.md) and CHANGELOG.
- Tests (agree_registers_names_test.cpp, 11): an empty slot, paging with a cursor, byte order, a name held by a
  minority decided by a read, a locked name, a cleared name, a transaction record never listed, a node outside the
  set refused with serving, a slot past the table, limit zero, the deadline.
- Gates: red, 10 of 11 failed on a stub (the deadline test passed on the stub, which answered at once, and guards
  regressions only); green, release suite 2216/2216 (2205 + 11), the docs gate, check-exports 1577 symbols,
  `ci.sh check`.

## Registers takes a caller's slot function, in 0.16.0 (2026-12-14, squashed from feature/registers-slot)

- Why: the coordinating session's priority order of 2026-12-14; Mimir 0.3.0's transactions (EXEC, multi-key EVAL)
  go through Registers with its Valkey-slot shard_of.
- What: `Registers(..., TxnClock clock = {}, SlotFn slot = slot_of)` (agree/registers.h); `Shared::place` answers a
  name's slot or why not, used by `Call::of` (change, read, forget, apply), `Together::start` (transact) and
  `served`. A slot past the table refuses the call, saying so; an empty function throws. `ForwardMessage` carries
  `slot` after `set` (u32); `serve_forward` refuses one past the table with a 400, and the member's facade for the
  forward places the name in that slot. Guide (docs/guide/transactions.md) and CHANGELOG.
- Tests: a caller's function places change, read and forget, the plain facade unchanged; a transaction across two
  caller-slotted names commits and a dead owner's committed record is finished by a read; a slot past the table
  refuses change, read, forget and transact and writes nothing; a forward is made in the chosen slot; the forward
  round-trips its slot.
- Gates: red, all five failed on a stub; green, release suite 2205/2205 (2201 + 4), the docs gate, check-exports
  1575 symbols, `ci.sh check`.

## Hosted CI mends for the admin kit (2026-12-14, develop 9860a03c, squashed from feature/ci-mends)

- Why: hosted run 49352428566 on 4ce381e0 failed: release (x86-64), clang (x86-64), deb (both).
- What: GCC 14.2 at -O3 on x86-64 warned falsely (`-Wstringop-overread`) on `std::set<Bytes>::insert` in
  `TokenVerifier::reload`; the digests now sit in an `unordered_set<std::string>`. clang's `-Wunused-lambda-capture` on
  `large` (http_server_test.cpp, the option A wedge test): now constexpr and not captured. lintian's
  extended-description-line-too-long in dannan-tools (debian/control): rewrapped.
- How proven: the GCC warning reproduced on a Pi with Debian's `x86_64-linux-gnu-g++` 14.2.0 (installed on the build
  Pi for this) and gone after; every .cpp changed since b5ea978a (20) compiles clean with it and with clang, the
  release tree's flags (build/ci-repro/cross.py). Suite 2201/2201, `ci.sh check`.
- Also: the folding tests run red as the coordinating session asked: 7 of 9 fail on the old ASCII-only fold; the two
  that pass (the ASCII q test, a code point with no folding) hold under either.

## The admin kit's two mends, in 0.16.0 (2026-12-14, develop bc3baea8, squashed from feature/token-sha3)

- Why: the coordinating session's rulings at the kit's landing. The kit hashed tokens with SHA-256, drift from the
  design's Q2 (SHA3-256) that the kit note recommended without naming Q2; and q's ASCII-only folding was refused in
  favour of Unicode simple folding, by a table our own code makes from Unicode's data file, no library.
- What: `admin/tokens.cpp` refuses a Hash whose `id()` is not SHA3-256 (`check_hash`, in the TokenVerifier and
  `make_token`, before any entropy is drawn); the config key is `sha3_256`; the root `tools/dannan_admin.cpp` wires
  `EvpHash(sha3_256)`. `encoding::fold_case` (`dannan/encoding/case_fold.h`): Unicode 17.0.0's C and S foldings,
  binary search over `case_fold_table.inc`, which `tools/case_fold_table.cpp` writes at build time from
  `third_party/unicode/CaseFolding.txt` (Unicode License V3, in debian/copyright); a strict UTF-8 decode passes
  ill-formed bytes through. `admin/lists.cpp`'s `fold()` calls it for q and the text fields.
- Tests: a SHA-256 digest does not resolve; a verifier on SHA-256 or SHA3-512 is refused; a `sha256` entry is refused;
  make_token refuses SHA-256 and SHA-512 and draws nothing. Folding: É, the three sigmas, the Kelvin sign, ẞ to ß and
  not ß to ss, the astral planes, ill-formed bytes, every C and S line of the data file read by the test itself, and
  every other code point unchanged; `AdminLists.QIgnoresCaseBeyondAscii`.
- Gates: red, 5 token tests failed on the old code; green, release suite 2201/2201 (2191 + 10), the docs gate
  (case_fold.h added to it), check-exports 1575 symbols, `ci.sh check`. The Decision for SHA-256 is kept in ACTIVE.md
  marked withdrawn.

## The admin kit, in 0.16.0 (2026-12-14, squashed from feature/admin-kit)

- Why: the Tir stack's admin API (`../tir-admin/docs/admin-api.md`, the contract; `2026-12-13-admin-kit-note.md`, the
  shape), so every service on Dannan serves the same admin surface to the console.
- What: `dannan::admin`. `Api` over the http router: the Verifier port, scopes per route, the error table and
  `Code::own`, CORS and no-store, the preflight, step-up, `read_json` with its own 413, `etag_of` and If-Match, a
  deadline per route, event streams (a write queue, ended at the credential's expiry), and `GET /api/v1/openapi.json`
  made from the routes as added (OpenAPI 3.1 with `x-tir-*`). Lists (`lists.h`, `list_schema.h`): sort, filter, `q`
  and a cursor carrying its query's shape, over any `ListSource`, `VectorSource` for items held. `Common`: /health,
  /ready, the manifest and module, whoami, cluster and node. `DannanRoutes`: members, peers, partition and clock.
  `TokenVerifier` over a `TokenStore` port (`admin.tokens`, SHA3-256 digests compared in constant time; it landed with SHA-256, a drift from the design's Q2
  mended in the next entry, `reload()`
  keeping the tokens in force on a refusal) and `dannan-admin token`. On the way: `StaticSite::answer(exchange, path,
  extra)`, `Node::votes()`, and the http core's two idle bounds (`RouteOptions::idle` the wire, `handler_idle` an
  exchange held with nothing pending), by the coordinating session's ruling against an SSE keepalive.
- Tests: AdminApi, AdminLists, AdminCommon, AdminDannanRoutes, AdminTokens, AdminMakeToken (97 Admin tests), the four
  idle-bound tests in http_server_test.cpp, StaticSite's extra-fields test; each step seen red on a stub or the old
  code first (counts in the branch's plan notes: 26/36, 20/22, 6/6, 11/11, 6/6, 6/7, 9/12).
- Gate: release build and suite on build-2, 2191 of 2191 (2088 at register forwarding). The docs gate passes with the
  six admin headers added (it found four undocumented members and a `<code>` read as HTML); `tools/ci.sh check` 425
  headers and 424 files formatted; check-exports 1573 symbols, nothing outside the interface. Hosted CI runs the
  sanitizers on the push.

## 2026-12-14: the history's author rewrite

The maintainer's ruling, through the coordinating session ("Everything - all commits, tags, branches"). git filter-repo with a
mailmap, the gmail address to Tom Cully <mail@tomcully.com>: 2643 commits (author and committer) and all 39 annotated tags
(tagger); names and messages kept; dependabot's 4 commits keep their author and GitHub committer and take new ids through
their parents. 2647 commits in all, every one with a new id and its old tree (2647 of 2647 compared through the map; 156 of
156 refs). Pushed with the maintainer's approval in this session, atomic and leased on the fetched ids: origin 33 branches
and 39 tags, the forge 41 branches and 39 tags (its forge-only branches stay so). Local branches, tags and this
repository's ten worktrees moved (84 refs, none left; reset --keep kept uncommitted work).

Ids cited in these notes before this entry are the pre-rewrite ones: the history was rewritten on 2026-12-14, and
build/before-author-fix.bundle keeps the old ids; build/author-rewrite-commit-map.txt maps them. Hosted CI ran no run for
the push (no path changed, so ci.yml's paths-ignore skipped it); run 49298177288 on b5ea978a, whose tree the rewritten
develop 7cde51bf has, passed every job, asan on both architectures and tsan included.

## Register forwarding, in 0.16.0 (2026-12-14, squashed from feature/register-forwarding)

- Why: the coordinating session, for Manannan: a node outside a slot's set had its register changes refused, so a node
  that joined after founding could not write.
- What: `Registers::apply(RegisterOp)` (set, clear, compare-and-set, forget) runs here inside the set, and from outside it
  is forwarded by `agree_forward{35}` / `agree_forward_reply{121}` (control lane, control only) to the set's members in
  turn. A refusal moves on; silence moves on only for compare-and-set and otherwise answers `unknown`; with every member
  refused the caller is told `serving`. A member answering with a newer set reroutes, up to `registers_moves`. The member
  serves it as its own call (`Core::serve_forward`, `Registers::served`). `agree::Unanswered` gains `refused` (an ABI
  change, in the CHANGELOG and upgrading.md). The forward's codecs pass over fields added later. No op-id memo: nothing
  resends to a member. A transaction from outside a part's set is refused at once naming 0.17.0, where the forwarded
  transaction is planned.
- Tests: the five forwarding tests, `AForwardAndItsAnswerReadPastAFieldAddedLater` and
  `ATransactionFromOutsideTheSetIsRefusedNamingTheVersionThatForwardsIt`, all seven seen failing on the snapshot
  without the forwarder (2081 of 2088 there).
- Gate: release build and suite on build-2, 2088 of 2088 (2078 before 6feb4a74's tests and these). Develop's tip
  0b69d765 had passed hosted CI in full (run 49285888619, tsan and asan included). Hosted CI runs the sanitizers on the push.

## Option A's wedge: a request is told for at most answer_work (2026-12-14, squashed from feature/answer-work)

- Why: the coordinating session found that option A as landed reported every request a session held, so a wedged handler
  (a deadlocked store, a lost continuation) was reported for ever and held its call past every round: B's flaw by
  another route. A report must mean the work may still be moving.
- What: `SessionLimits::answer_work` (`cluster.answer_work_ms`, default 60 s; 0: no bound) in SessionLimits,
  SessionOptions and TransportHooks. A session keeps each held request's arrival (`_held_since`) and reports only those
  younger than the bound; once none is, no tick is armed until another arrives. The sim's `serve` does the same. A node
  refuses a bound under `agreement_tuning.first_round` (node.cpp `prepared`). The progress callback was not taken: the
  slow case is one step (an SD-card fsync, a 64 MiB keep) that can report nothing until it ends.
- A single step, as the docs now say (the coordinating session's condition): one keep of a whole accepted value, up to
  `session_limits.max_message_bytes` (128 MiB), which an operator may raise; once capacity (i) carries values in pieces,
  one piece's keep.
- Red first at 6de4aca1, six failing as designed (the config key twice, the node's check, the Session test, the SimNodes
  bounded wedge at 3 attempts). The counter-case `WithNoWorkBound...` was written expecting 1 attempt and measured 3: a
  prepare is bounded by promise_life (10 s) whatever the reports, so it now says at most 3; the bounded case was sharpened
  to at least 5. Green: the bounded wedge, the counter-case, and the 2 s slow keep still in one attempt.
- Gate counts: dannan_tests 2078 of 2078 (release, build-3). Hosted tsan on develop follows.

## The TSan finding's remedy, option A: a held request is reported to its caller (2026-12-14, squashed from feature/answer-progress)

- What: a session tells the far end, every `cluster.answer_progress_ms` (`SessionLimits::answer_progress`, default 100 ms;
  0: never, as a 0.15 node), which of its inbound requests are not yet fully answered, in the core control message
  `call_progress` (type 34, request id 0, the ids as u64s); the caller sets each named pending call's `last_progress`
  (session.cpp `arm_progress`, `progress_tick`, `progress_reported`; `OutboundQueue::inbound()`). A prepare's round now
  bounds silence, as an accept's and a fetch's do (agreement.cpp `begin`): the deadline is `min(left(), promise_life)`.
  The sim carries reports (`SimTransport::serve`'s `progress`, `place`'s watch re-armed from the last report) and its
  Store gains `slow_keep`. Wire version stays 3: a 0.15 node takes the type as unrecognised.
- Red first at e0be5e0a: `Session.ARequestHeldUnansweredIsReportedToItsCaller`, `Session.AProgressReportMovesOnlyThePendingCallItNames`,
  `SimNodes.AnAcceptorStillKeepingIsNotCountedSilent` (5 attempts); green after. Counter-cases kept and passing:
  `Session.AnAnswerProgressOfZeroReportsNothing`, `SimNodes.AnAnswererThatReportsNoProgressIsCutAtTheRoundAsBefore`,
  `SimNodes.AnAcceptorThatMovesNothingIsCutOffAtTheRound`. New `Client.ACallHeldByAPeerThatReportsItIsNotCut` (not run
  against the old code; it would be cut at 300 ms of a 1 s hold). `Client.ACallWithNoProgressFails...` and
  `TheControlLanesDeadlineBindsOnlyControlCalls` now give their silent peer `answer_progress = 0`: their assertions are
  unchanged, and a silent peer is now one that reports nothing. The config key count 90 to 91.
- Gate counts: dannan_tests 2074 of 2074 (release, build-3; develop was 2068). The gate proper, hosted tsan green on
  develop (`Node.ASixtyFourMebibyteValueCommitsOnMimirsBudget`), follows the push.
- Behaviour to know: a handler held for ever is now ended by the caller's deadline, not the no-progress watch.
  Founding's prepares (founding.cpp:569) keep a plain round: their keeps are tiny.

## Founding without a founder, and order 78's blocked recovery (2026-12-14, squashed from feature/founding)

- `agree::Founding` (`dannan/agree/founding.h`, `.cpp`), `Context::founding()`: the founding act (`found`), the acceptor, adoption
  (fetch from a node advertising the record), `FileFoundingStore` under `agreement/genesis`, admission (`Founding::admit`: two
  foundings never meet), `status()`. The Agreement's `adopt(set, fingerprint)`, `fingerprint()`, `table()` by value and the trailing
  `Unknown` hook; message types 31 to 33 and replies 118 to 120. Design: ACTIVE.md's "0.16.0: founding without a founder" section.
- `net::TransportHooks::admit`; the sim's transport asks it on both sides at each delivery and takes a session's record when its
  first message arrives (Decisions). Before, `admit` never ran in a sim test, and test 3's "never meet" passed only because it
  waited 10 s, under the 28 s this split takes to rejoin with or without founding. A refusal is warned once per foreign record
  with its remedy and listed in `status()`.
- `dannan/test/sim_founding_test.cpp`: 11 tests, all seen red on build-3 against the stubs (c4a88a53).
- Item 2a: `Recovery.ASecondMoveLeftUnfinishedWithItsMoverLostWaitsAndSaysSo` (agree_registers_test.cpp), order 78's shape (now
  the shared `leave_a_second_move_pending`) with the second mover never back: not committed, "1 of the 2 replicas needed answered
  for its names", not ready, no record. Red on build-3 with the pager's `enough()` rule taken out (`have >= 1`), but only on its
  told reason (line 1957); its not-committed and installs-nothing checks hold either way, as the rest of the recovery blocks too.
- Docs: guide/founding.md (the feature, replacing "Coming"), upgrading.md's 0.16.0 items, CHANGELOG (the ABI changes).
- Gate on build-3, release, on develop's tip 6f4ad13b (develop had not moved): dannan_tests 2068 of 2068 (2056 plus 12),
  examples/simulated_test 2 of 2.

## Order 114's follow-up: a membership pass runs its exchanges side by side (2026-12-14, squashed from feature/parallel-exchanges)

- `cluster.exchange_parallel` (`NodeConfig::exchange_parallel`, default 32; 1 is one peer at a time, 0 refused; docs/config.md) and
  `Node::membership_next` keeping up to that many exchanges in flight under the pass's mutex, `exchange()` called outside it; a stop
  waits for what is in flight. CHANGELOG entry (an ABI change: the NodeConfig field).
- Red on build-3 on develop's tip with the fix reverted: `SimNodes.APassExchangesWithItsPeersSideBySide` sim_nodes_test.cpp:485, 1
  held where 4 (default) and 2 (bound 2) were expected.
- The first full run found the red commit's settings count left at 89 with the new key listed (fixed to 90).
- Gate on build-3, release, on develop's tip 17ce7588 with the order: dannan_tests 2056 of 2056 (2055 plus one), examples/simulated_test
  2 of 2.

## Order 114's follow-up: gossip counts a node from when it last spoke (2026-12-14, squashed from feature/gossip-seen)

- `Membership::observe` counts a node heard only through gossip as heard at its record's `seen_unix_ms`, never later than now,
  as `load()` already did, and persists that stamp as its last-heard time (membership.cpp, membership.h). CHANGELOG entry.
- Red on build-3 with the two files from before the fix, on develop's tip: `Membership.GossipCountsANodeFromWhenItLastSpokeForItself`
  membership_test.cpp:125 (a node dead two hours listed active) and :126 (no absence recorded).
- Gate on build-3, release, on develop's tip 132e37cd with the order: dannan_tests 2055 of 2055 (2054 plus one), examples/simulated_test
  2 of 2.

## The round bounds silence, not a transfer (2026-12-14, squashed from feature/round-progress)

- `agree::Agreement::Call` takes `std::chrono::milliseconds silence` after `deadline` (an ABI change for 0.16.0; repin note in
  docs/upgrading.md, CHANGELOG). Accept and fetch send `left()` as the deadline and `round()` as the silence; prepares are
  unchanged. The node maps silence to `net::CallWatch::no_progress` (node.cpp); the whole-message Cluster fixture uses
  `min(deadline, silence)`, the old round.
- Reds on build-3: `SimNodes.AValueStillMovingIsNotAbandonedByItsRound` (a 6 MB value crossing SimNetwork at 1000 B/ms) with accept's
  deadline back at `round()`: "not committed within the deadline", 10000 vs 10000 (red also at 7afb6706);
  `SimNodes.AnAcceptorThatMovesNothingIsCutOffAtTheRound` (every accept answer held) with the node ignoring silence: 10000 vs 1250 ms.
- Gate on build-3, release: dannan_tests 2054 of 2054 (develop's 2052 plus the two), examples/simulated_test 2 of 2. Accepted by the
  coordinating session.

## Order 120: the decided-loss rule brought to the contract (2026-12-14, squashed from feature/order-120)

- `Durability.ADecidedWriteIsLostWhenAMajorityLosesPowerTogether` (sim_agreement_test.cpp) shown red on build-3 first (lines 1139 and
  1150: a majority losing power with one synced, and fewer than a majority down, which the checker must still catch).
- `test/fixtures/sim/durability.h`: a `decided` loss is excused only by one kill of at least a majority after the write with at least
  2m - n of them unsynced since the answer (`contract/ack_level.h:32`). `Durability.EachLevelIsExcusedOnlyByWhatLosesIt` line 1121 now
  expects the loss excused; the line had misread the contract, and the comment there says so.
- Gate on build-3, release: `Sim*:Durability*:Recovery*:Simulation*` 122 of 122; full `dannan_tests` 2050 of 2050 (was 2049);
  `examples/simulated_test` 2 of 2.

## Order 78: a recovery outside a pending move catches up under the set the move leaves (2026-12-14), squashed from feature/order-78

- `Recovery.ASecondMoveLeftUnfinishedIsFinished` (agree_registers_test.cpp): a second move accepted by the old set and never finished,
  the genesis member left out of the first move never told of it; a wiped member recovers. Before, every replica holding a record
  held the move pending to a set without the recovering node, the page found no record to catch up under, and the recovery never
  finished ("this acceptor is catching up").
- The agree_names answer carries `pending_from`, the set a pending move leaves (agree/wire.h `NamesAnswer`), written after `more`
  only with a pending move, so every other answer is 0.15.0's bytes and message_version stays (Decisions). Encode and decode refuse
  it without `pending`. The pager compares it across pages; `gather()` (agreement.cpp) holds a pending record that leaves this node
  out as the set it leaves, not pending, and asks that set's members too. New `AgreementWire.ANamesPageCarriesTheSetAPendingMoveLeaves`.
- Test finding, mended in the test: as first written, the second mover stayed crashed, so of the set the move leaves only one node was
  up beside the wiped one, and no catch-up can be safe then (a value committed on the wiped node and the mover alone is known to
  nobody else); the fix answered "1 of the 2 replicas needed". The mover now comes back with its state before the recovery. Shown red
  on the red commit with the mended test (the failure above) and green on the branch.
- Gates, build-3 release: dannan_tests 2051 of 2051 (one new), examples/simulated_test 2 of 2; Recovery.* 21 of 21.
  Correction (2026-12-14): the branch was cut before order 120 landed, so its 2051 was 2049 plus order 78's two tests
  (`AgreementWire.ANamesPageCarriesTheSetAPendingMoveLeaves`, `Recovery.ASecondMoveLeftUnfinishedIsFinished`); develop with both
  orders holds 2052, first run whole in the round's gate below.

## Hosted CI's check and docs failures mended (2026-12-14, develop 93f7ec45)

- Run 49177692727 on develop 2c365616 failed check, docs and tsan. check: `dannan/storage/faulting_file_system.cpp:54` was not
  clang-formatted; docs: Doxygen found `agree::Unanswered`'s `why`, `standing` and two constructors undocumented
  (agree/agreement.h:47-58). Both mended; `tools/ci.sh check` (405 files with the header block, 404 formatted) and `tools/ci.sh docs`
  passed on build-3 with trixie's clang-format 19.1.7 and Doxygen 1.9.8. The tsan failure is read and waits (ACTIVE.md).

## Order 114: a peer known only through gossip comes back on its side of a split (2026-12-14)

- `SimNodes.APeerKnownOnlyThroughGossipComesBackOnItsOwnSideOfASplit` (sim_nodes_test.cpp) and `SimNetwork::unblock()`. 1 and 2 are
  blocked from each other from the start, so each knows the other only through 0's gossip; a split {0,1,2}/{3,4} with 0 also cut from
  1 and 2 until they drop each other; one exchange budget per node, plus one, of world time; then only 1-2 reopened. They know each
  other again with the split still on. Green (186 ms on build-3); red with `membership_step`'s `pass->known = _members.all()`
  (node.cpp:1823) as `active()`: that rule, a pass dialling every known peer and not only the active, is what brings it back.
- Fixture finding, mended: `SimTransport` pinged its routes for ever and never closed a silent one, where the real client's health pass
  closes a route whose probe misses `dead_after` (client.cpp:1647). It now closes a route silent for a whole ping window
  (fixtures/sim/nodes.h `ping_later`, `heard`, `_heard_at`); a message the world drops at random closes nothing.
- Read on the way: a membership pass takes its list once and gives each peer it cannot reach its exchange budget (30 s) in turn, so in a
  split a pass may take minutes to reach a peer it can; and `Membership::observe()` (membership.cpp:245) gives a node first heard of by
  gossip `seen = now`, whatever its record's `seen_unix_ms`. Both reported to the coordinating session.
- Gates, build-3 release: dannan_tests 2049 of 2049 (one new), examples/simulated_test 2 of 2; `Sim*:Durability*:Recovery*` 121 of 121.

## Forced races, 2026-12-14 (the first work after 0.15.0), squashed from feature/forced-races

Seven seed-loop tests rewritten in place as forced tests, and three new ones; each was seen red with its rule taken out,
deterministically, and green with it in. No product code changed; no fault found.
- `Completion.AFinishRacingTheDeadline...`: the one `exchange` in `Completion::answer()`. Red in release.
- `Hlc.ManyThreads...`: the compare and exchange in `issue()`. Red in release and under TSan.
- `Session.ClosingFromAnotherThreadMidTransferIsSafe`: the queue dropped in `shut()`, on the strand, not under the closer in
  `mark_closed()`. It seals through a ReadingAead that reads every byte in instrumented code: the real AEAD reads inside the
  crypto library, which ASan does not see. Red under ASan: heap-use-after-free in `Session::write_next()`'s seal.
- `Client.SimultaneousDials...`: `reconcile_locked()` keeps the lower id's session at both ends. Red in release.
- `Client.ACallInASimultaneousConnect...`: the reconcile in `dialled()`, and the second routing in `place()`; the higher id's
  own retirement counted. Each red in release.
- `Node.NodesJoinWhileAdvertsChange...`: the handshake's copy of this node's record taken under the roster's lock (its meeting
  is a MeetingMac: a cluster key's handshake never signs). Red under TSan with the lock in `Membership::self()` removed: the
  copy races `set_candidates()`'s write.
- `Node.ARestartOnASharedIoContextLeavesNothingBehind`: found guarded by the stop's order, the node stopping serving (its
  scheduler stopped, queue dropped, workers joined) before it stops calling, which closes the session; with all three
  looks behind that taken out it stays green. Named in its comment; each look forced in its own new test:
  - `Session.AFrameOpenedAsAnotherThreadClosesIsNotAdmitted`: `admit()`'s closed look (close() promises nothing is
    admitted once it returns). Red in release.
  - `Scheduler.AJobWhoseSessionClosedIsNotStarted`: `run()`'s `session_closed` look. Red in release.
  - `Scheduler.AStoppedSchedulerRunsNothingMore`: `submit()` takes no job once stopping. Red in release.
- Gates, build-3: the reds above; green over all ten (release, ASan, TSan); the branch's suite 2047 of 2047 (develop's
  64 MiB test joins it on the squash, 2048). Scripts and patches: `build/races-*.sh`, `build/races-patch.py`.

## Mimir's 64 MiB failure, proven and tested, 2026-12-13 (capacity, its rest), squashed from feature/capacity-rest

- `Node.ASixtyFourMebibyteValueCommitsOnMimirsBudget`: a pair with B at Mimir's figures (memory_bytes 384 MiB, foreground
  reserve 96 MiB) commits an 8 MiB then a 64 MiB value through agree_now within 20 s, accepted by both, and B keeps the
  whole value (`MemoryStore::value_size` added to the test's store).
- The mechanism: an accept carries its value whole on the control lane, so the 64 MiB accept met the old 16 MiB
  control queue bound and was refused "try later" until the deadline. Capacity's first part (256 MiB defaults) had
  already removed it; this test pins it.
- Gates, build-3: red (develop's pre-capacity scheduler and queue figures put back) fails, "67108864 bytes: not
  committed within the deadline"; green passes; whole suite 2045 of 2045.

## The escape helper and the HTTP handler guard, 2026-12-13 (0.16.0 item 2), squashed from feature/escaped-exception-log

- `supervise::run_io(io, Escape{log, flush, last_resort, terminate}) noexcept`: an exception escaping a completion
  handler is logged ERROR with its type and what, flushed, and the process ends as it would anyway; a logger or flush
  that throws leaves the line to the last resort, which ends the process even when it throws itself. The node-program
  helper, dannan-node and dannan-bench run their threads through it; the helper's last resort writes through std::cerr.
- The HTTP server runs every handler and fallback call in a try (Ilmarinen's finding: server.cpp posted `call(exchange)`
  bare). A throw is logged ERROR "<METHOD> <path>: the handler threw <type: what>" and counted in
  `Server::handler_throws()`: before an answer, "; answered 500" and the connection closed after it; with an answer
  begun and not ended, "after its answer began; the connection is closed", aborted; after a whole answer, "after its
  answer", left as it was. The throw is posted and judged after what the handler asked before it (its respond, begin
  and release are all posted), and the exchange held until then. `contract::describe_current_exception()` serves both.
  A throw from a later callback (a body read, a write's ready) is run_io's.
- Gates, build-2, release: red (the branch's tests against develop's server.cpp and a swallowing run_io) failed the
  four guard tests and the five RunIo tests that need the escape. The first green failed three, both defects real: the
  two after-the-answer tests (the throw judged inline, ahead of the handler's posted answer) and IocCheck (the last
  resort's `::write` outside the root's allowance); fixed in a18f8f1e. Green again: the 18 filtered tests (HttpServer
  handler throws and drops, RunIo, IocCheck) pass, the whole suite 2013 of 2013. Develop after the squash, with
  capacity's 25 and the listener's: hosted CI runs the combined tree.
- Ilmarinen, Mimir, Manannan and Aonbharr were waiting on this; the coordinating session is told.

## Capacity, first part, 2026-12-13 (0.16.0 item 3), squashed from feature/capacity

- HTTP: a request head may be 64 KiB with 256 fields by default (`ServerOptions::header_bytes`, `header_count`), the
  bounds nginx, Cloudflare and AWS's load balancers pass.
- `http::StaticSite(options, files)` reads through the root's `storage::FileSystem` per request: no bound of its own,
  files of at most `cache_file_bytes` (1 MiB) cached in an LRU of `cache_bytes` (64 MiB), larger ones streamed
  `piece_bytes` (256 KiB) at a time; ETag from path, size and modification time; `reload()` keeps the old listing on
  failure. `storage::Entry::modified_ns`; FaultingFileSystem `reading_files` and `Fault::from_offset`.
- The scheduler refuses a request larger than its queue's byte bound for good, 413 too_large (WARN,
  `WorkStats::too_large`), where it was "try later" for ever; the defaults are fast 32 MiB, control and data 256 MiB.
- Agreement: `agree::Unanswered` (only a 413 stands as a refusal for good); a change every replica, or a majority,
  refuses for good ends at once with the reason, or as unknown beside a lost answer. node.cpp passes a peer's 413 on.
- The startup check in `Node::prepared()`: each queue must hold the largest message the session accepts, and the fast
  control queue the largest roster; refused naming `limits.<setting>`. docs/running.md "Queues are shares of the budget".
- Test seam `net::CallFault::answer(reply)`: a call ended at once with a given reply, nothing on the wire.
- Gates, build-3, release, at fb132e2f (before the rebase over aa420c14; the rebase touched CHANGELOG.md only, and
  capacity's files are identical after it): green build clean, the 74 new and touched tests pass, the whole suite 2028
  of 2028. Red (build/capacity-red.sh, develop's behaviour patched back in the same tree): 8 of the filter's 39 fail,
  as expected: Node.ACallFaultAnswersACallWithItsReplyBeforeTheWire, Node.AnAcceptAPeerRefusesAsTooLargeEndsTheChange-
  WithItsReason, Node.AQueueThatCannotHoldTheLargestMessageIsRefusedAtStartup, Scheduler.AQueueOverItsByteBoundRefuses-
  AndCounts, Scheduler.ARequestTooLargeForItsQueueIsSaidAtWarn, Scheduler.TheDefaultQueuesHoldAnyMessageTheDefault-
  SessionAccepts, TooLarge.AMajorityRefusingForGoodBesideALostAnswerEndsAsUnknown, TooLarge.AnAcceptEveryReplica-
  RefusesForGoodEndsTheChangeAtOnceTakenNowhere. Develop now holds 2034 tests (2009 + 25); hosted CI runs them on push.
- Left for capacity's rest: items (i) to (iv) in ACTIVE.md, and the crash-point tests.

## Two certificates on one listener, 2026-12-13 (0.16.0 item 4), aa420c14

- `listen::CertificatePaths` gains `classical_chain` and `classical_key` (both default empty, so a positional
  `{chain, key, ca}` still builds under -Wextra -Werror), given together beside an ML-DSA or SLH-DSA pair; the classical
  key must be ECDSA, each key its own leaf's, the path named on a mismatch; an RSA key in either is refused.
- server_tls puts the second pair in OpenSSL's second slot, so each handshake gets the certificate the client's
  signature algorithms allow. A handshake that served the ECDSA one comes in under the Relaxation
  `ClassicalTls::certificate`, with a WARN per handshake, counted in `ListenerCounters::classical_certificates`;
  refusing the relaxation turns away those clients only. A reload reads, decrypts and checks both pairs, then swaps
  both or neither. A classical certificate alone is refused at build.
- Node programs: `<name>.tls.classical_certificate` and `<name>.tls.classical_key`, refused one without the other or
  without `<name>.tls.certificate`.
- Docs: CHANGELOG, LLMS.yaml, docs/guide/nodes.md.
- Gates: red on build-4 against develop's certificates.cpp, stream.cpp, detail.h and node_program.cpp, 5 of the 6 new
  tests fail (AnMlDsaClientIsServedTheMlDsaLeaf passes: the unchanged post-quantum path). Green on build-4, release,
  full suite: 2009 tests pass (2003 + 6), BUILD-EXIT 0, SUITE-EXIT 0.
- Aonbharr was waiting on this; the coordinating session is told.

## Listener certificates from dannan-ca, 2026-12-13 (0.16.0 item 3), 14a1d0ed

- `crypto::Certificates::issue_listener(signer, ca_key, ca, public_key, subject, names, serial, validity)`: an ML-DSA-65
  service certificate with no node named, serverAuth, the names as its subjectAltName; refused for no names or serial 0.
- Node zero is no node (the coordinating session's ruling, condition (a)): issue, load, the channel handshake and the kept
  classical `CertificateAuthority` each refuse a node certificate naming it ("the certificate names node zero, which is no node").
- A listener revocation is a `Revocation` with the zero node and a non-zero serial; `covers(cert, issuing_ca)` checks the issuer,
  so it covers its own CA's leaf only (condition (c)). `RevocationStore::Absent::refused` reads a tool's file strictly
  (condition (d)). `listen::ClientTls::revoked`, empty by default, may refuse a server certificate (detail.h `ServerTls::revoked`,
  stream.cpp `revoked_server`); a throw refuses the connection with its message.
- `dannan-ca issue-listener` (OUTDIR/cert.pem 0644, a new OUTDIR/key.pem 0600 PKCS#8, or `--key FILE` kept for a renewal;
  `--dns`/`--ip` repeat; CN from `--name` or the first name; serial on stderr), `revoke` without `--node`, and `show` marking a
  listener revocation. Docs: CHANGELOG Unreleased, README, docs/man/dannan-ca.1, docs/guide/nodes.md, LLMS.yaml.
- Tests: twelve new (five crypto, `CertificateAuthority.NodeZeroIsNoNodesId`, two `RevocationStore`,
  `TlsPolicy.AClientRefusesARevokedServerCertificate`, `Node.ANodeCertifiedAsNodeZeroIsRefused`,
  `Channel.ACertificateNamingNodeZeroIsRefused`, `TwoProcess.AnOperatorIssuesAndRevokesAListenerCertificate`), with the
  forger fixture (dannan/test/fixtures/forged_certificate.h).
- Red: 11 of 11 unit tests failed against the stub, 96 others in the filter passed; the two-process test failed against
  0.15.0's tool. Full dannan_tests once on build-3 (Release, -fsigned-char): 2003 of 2003.
- Branch feature/listener-certificates rebased onto develop as one commit.

## The peer-learned external address, 2026-12-13 (0.16.0 item 2), ba2dd402

- `PublicConnectivity` takes an injected `PeerView` (connectivity.h): the address a strict majority of the answering peers saw
  is taken (`source=peers`); disagreement gives none (`peers_disagree`); a view not known yet takes nothing (`peers_pending`);
  the lookup runs only with no answer, counted in `ExternalIpStatus::lookups`. The stale `source=aws` log now says `source=lookup`.
- The node's adapter (node.cpp `peer_view`, `capable_peers`): fresh probe dials by `reach::observe_from` to at most
  `path_observers` active, inbound-capable `public_path` peers, within the lookup timeout; `NodeConfig::peer_sighting`
  replaces the dial (the sim's fake). A node with no capable peer waits `cluster.external_ip.peer_wait_ms` (10000) from start
  before it counts as lone; `connectivity_step` refreshes when the capable set changes or the wait ends.
- Tests: ten `PublicConnectivity` tests (reach_test.cpp), three `SimPeerAddress` (two public nodes: no lookup; a lone node: one
  lookup after the wait; two disagreeing peers: none), `Node.TheExternalAddressIsTheOneAPeerSawTheProbeComeFrom` (the real dial
  on loopback), the setting's default and count (89). Two existing lookup tests (`Journal.AnEndpointThatChangesIsSaid`,
  `Node.TheExternalIpLookupTrustsWhatTheRootsEnvironmentNames`) now give their peer a sighting that cannot answer, so the
  lookup they test still runs; their assertions are unchanged.
- Red: 11 of 11 new or changed `PublicConnectivity` tests failed against the stub. Full dannan_tests once on build-3 (Release,
  -fsigned-char): 1991 of 1991. Docs: CHANGELOG Unreleased, LLMS.yaml (Reachability), docs/config.md.

## SteppedTime waits for watchers and reads, 2026-12-13 (0.16.0 item 1, third part)

- `SteppedTime::await_watchers(n, within)` and `await_reads(n, within)` (dannan/test/fixtures/stepped_time.h), with tests
  `SteppedTime.AWaitForWatchersEndsWhenTheCountIsReached` and `...ReadsEnds...` in contract_test.cpp; CHANGELOG Unreleased line.
- Red: 2 of 2 new tests failed against the stub (build/stepped-stub.h), 3 existing passed. Green: SteppedTime.* 5 of 5.
- Full dannan_tests once on build-3 (Release, -fsigned-char): 1977 of 1977 passed, 236 suites, no failure.
- Branch feature/stepped-time-waits (8eba6b3e) squashed onto develop. Mimir can retire its TellingTime wrapper.

## 0.15.0 served check, 2026-12-13: clean

- **InRelease** served dated 13:53:25Z, byte-identical to the local signed copy; gpgv: good signature, EDDSA key
  283739C01C1B0AD8CBA82925A298076054F586E4 ("tomcully.com archive key", Ed25519), taken from the served `tomcully.sources`.
  Both served Packages files (arm64, amd64) are identical to the local ones and their sha256 is listed in InRelease.
- **All ten debs**, fetched from the served pool: sha256 = the index = `tomcully-apt/incoming/dannan/0.15.0/`; the five amd64 ones
  also = the builder's `build/amd64-0.15.0/staged-sums.txt`. 10 of 10.
- **libdannan-dev installs** from the served repository in a clean debian:trixie container: arm64 on build-1 (candidate 0.15.0;
  libdannan0.15, libdannan-dev 0.15.0 and dannan-boost1.92-dev 1.92.0-1 installed; library, headers, CMake config present) and amd64
  on the hosted runner (the maintainer chose it: no build Pi runs amd64), run 49121578842: the same three packages at those versions,
  version tests passed, library and headers present. The run's last line, a sum of apt's cache, found the cache emptied by the
  image's apt settings and failed after the checks; nothing else failed. The one-off branch is deleted from both servers.

## 0.16.0 work, items 1 and 2, on develop 2026-12-13 (no version: versions wait for the coordinating session's yes)

- **SimNetwork holds and releases by message type** (74eb39ad, squashed from `feature/sim-hold-by-type` 10e9b444 and fdeb8c26):
  `hold(HoldRule{type, Leg::request|answer, from, to})`, `held`, `release(id, count)`, `drop(id, count)`, `end(id)` in
  `dannan/test/fixtures/sim/nodes.h`; the check sits in `SimTransport::place()` (both legs) and `send()` before `lost()`, so
  no draw is added when no hold is set. Nine tests in `dannan/test/sim_hold_test.cpp`, seen red 9 of 9 against stubs, then
  green. Every simulated suite once on build-3 (Release, `-fsigned-char` tree): 95 of 95 passed (`Sim*:SimClock*`), the
  seed-replay tests among them. CHANGELOG "Unreleased" and LLMS.yaml name it. Mimir's six network orders can now be built.
- **ci.yml: a gate run on develop is never cancelled by a later push** (466bb452, from `feature/ci-develop-concurrency`
  0dc9d9ae): `cancel-in-progress: ${{ github.ref != 'refs/heads/develop' }}`; other refs still cancel.

## 0.15.0 released, 2026-12-13: crypto behind ports, post-quantum by default

**Tagged and staged.** Main remade as 71bc650f, a `--no-ff` merge of develop cd50a636 with an identical tree; annotated tag `0.15.0`
(object 30a1fc3d) on it; develop, main and the tag on GitHub and the forge, by explicit refspecs, checked by ls-remote. On main: CI
49114039790, CodeQL 49114039736 and Packages (amd64) 49114052233 all succeeded. Ten debs staged unsigned in
`tomcully-apt/incoming/dannan/0.15.0/`; the coordinating session matched all ten sums and raised the signing alert. arm64 built on
build-3 from a bundle of 71bc650f with packages.yml's commands in debian:trixie, lintian clean; amd64 from the run's artifact, its staged
sums equal to those printed in the run's log. The shipped arm64 library's sha256 (libdannan0.15 deb) begins 79271a55.
- **Trials on the tagged arm64 packages, build-3, once each.** docs/upgrading.md on two nodes made by 0.14.2 (certificates, custody under
  a systemd credential, one revocation): a node not upgraded is refused, saying to run `dannan-custody upgrade`; after it ids are kept,
  the old revocations moved to `revocations.v1`, and both nodes answer echoes (14 and 13 status lines); `dannan-node` built against the
  unpacked libdannan-dev 0.15.0 (`build/upg-0.15.0`). The sealed ceiling: a 0.14.2 node's ceiling read by 0.15.0's `dannan-custody`, the
  state unchanged; 1.9 s ahead exits 0, an hour ahead exits 3, without the credential exits 1.
- **LLMS.yaml** read against the four mends below: nothing it names changed; its checker passes; no edit.
- **The gate, on df87ae45 (code equal to the tag's):** hosted run 49107614876, 15 of 15 jobs; 1966 of 1966 in asan (x86-64, arm64),
  tsan (x86-64), clang, coverage, release (x86-64, arm64); check, docs, abi, package and deb on both architectures green. The
  `-fsigned-char` whole suite once on build-3: 1966 of 1966, 235 suites. Accepted by the coordinating session ("tag 0.15.0").
  An earlier run, 49099695886 on 0a773af9, was cancelled by notes pushes and does not count; 49101082069 on 2ee8010d found the level-0
  fault below (tsan x86-64 1961/2/0).
- **The maintainer chose no 0.14.3** (2026-12-13, "0.15.0 only"): nobody we run is exposed to the faults below.

**Four mends after fb71a36c, each red then green, once each:**
- **Moved names with a high byte** (2651e1a7; 0.9.0 to 0.14.2): `Attempt::transfer_accept()` compared a `uint8_t` name with a `char` key,
  so where `char` is signed (x86-64, Macs) a name holding a byte of 0x80 or more moved with no value. Each answer's state is now filed
  under its own name. Red with `-fsigned-char`: 1949 of 1955 (the two new tests, 130 of 258 names lost, and four x86-64 CI failures);
  green 1955 of 1955. Both-ways compile of all 123 library files: no other mixed compare (`build/wt-move/build/char-sign-final.txt`,
  `char-sign-read.md`). A `-fsigned-char` whole-suite run is now a step of every gate.
- **Order 87** (277a6dfc; new in 0.15.0): a retried first lock could commit below a reader's floor after the record was forgotten. The
  contended first lock now aborts, nothing written; `RegistersTxn.ChangesAndTransactionsOfTheSameNamesAllCount` is a forced order.
- **need_whole applied twice** (0a773af9, 2ee8010d; data corruption, 0.10.0 to 0.14.2): a non-repeatable delta change applied twice
  ("vxx" without the mend, "vx" with it); the marked repeatable case too.
- **A relayed circuit kept open** (aceb0859, from `fix/window-close`; 0.11.0 to 0.14.2): an end held by its relay window (32 unanswered
  chunks) never learnt its session closed. It now waits for credit up to `finish_wait` on the node's time, restarted by any credit, then
  closes with an exact count. Red: the three `LevelZero.AnEndHeldByItsWindow*` on 2ee8010d (hub circuits=1, A's end kept); green: 31 of
  31 `LevelZero.*`. Reach narrower than first said: health pings go over the relayed DATA lane, so at the defaults the next ping after a
  probe gives up frees the circuit.

**Answered on the way (2026-12-13):** the fuzz question (handshake bodies reach `server_handshake` raw; only the 4-byte length and the
16 KiB cap are outside the fuzzer); Mimir's star question (the dial-back probe is due at start and retried each heartbeat). The forge: the
rewritten history force-pushed under the maintainer's "Push to both"; its old refs in `build/forge-before-rewrite-2026-12-13.bundle`. A
push with the origin/* refspec once made a branch named HEAD there, deleted at once and told.

## The relayed path read in 0.14.2 and 0.15.0 (2026-12-11, 13:50Z)

- Why: Dagda's calls between two live nodes that meet only through a third timed out in bursts, near maintenance runs. They proved mostly
  Dagda's own cancelled calls, and were there on the old library too (the coordinating session).
- By reading, nothing measured: 0.15.0 is no worse than 0.14.2. Chunk, window, credit, carrier choice and its fallback, frame class, sweep,
  unknown circuits, pings, choice of session, frame size and outbound limits are the same. Sealing a frame copies once less; a handshake may be
  64 KiB, was 16; `agree_seed` is new on CONTROL, sent by `Admission` alone, in pieces as large as `agree_fetch`'s.
- 0.14.1 to 0.14.2 changed `http/server.cpp`, `http/server.h` and the version alone.
- What can make a small call wait is in both releases, and is under "After 0.15.0" in the plan.

## 0.15.0's gate closed, and the rewritten history on GitHub (2026-12-11, 13:06Z)

- The container's deb step: 1953 of 1953 passed, none left out, packages built, lintian clean (12:55Z). Check (397 headers, 396 files formatted)
  and docs passed on the rewritten head (13:05Z). With that every step of the gate has passed on the final code.
- The maintainer approved the force push to both servers. The rewrite of the frozen head: 1440 commits, every proof clean. Both servers' refs
  were bundled again under `../backups` just before.
- GitHub: 23 branches and 38 tags in one atomic push, a lease on each. The three pull requests moved with their branches, so their refs
  hold new commits alone. A fresh clone, those refs included: 5922 files, messages and tag texts, no name, no old commit, no old id cited. CI and
  CodeQL were off for the push and are on again; no run was started. No releases before or after.
- Every local branch, tag and worktree is at its new commit. Manannan, Lir and the coordinating session have the map
  (`build/rewrite/commit-map-2026-12-11-final.tsv`). 0.14.0 is 32a58dd775, 0.14.1 2e06d073b4, 0.14.2 e29872a373.

## The history rewrite rehearsed (2026-12-11, 12:31Z)

In a clone without remotes; nothing is pushed. 1436 commits, 38 tags, every branch of both servers: each commit's author, dates, parents, paths
and modes as before; every ref at its rewritten commit. Over 76 distinct tips the trees differ in 3693 lines of notes and 203 of comments, and in
no other line. No name with a rule is left in 6072 files, messages and tag texts, nor in any other spelling; no old id is still cited, none
was ambiguous. Two earlier runs found what the rules lacked: cited commits on other branches, and two spellings.

New ids, if nothing in the rules changes: 0.14.0 32a58dd775, 0.14.1 2e06d073b4, 0.14.2 e29872a373.

On GitHub: 23 branches, 38 tags, no release, no fork, no protected branch, no ruleset; three open pull requests, all Dependabot's. The forge: 31 branches, 38 tags. Both as of 12:04Z are bundled under `../backups`.

## 0.15.0's gate on the final code (2026-12-11)

c8eda8e, build-2.
- **TSan, the whole suite:** 1953 tests of 235 suites ran, 1953 passed, no warning; `SimClock.WaitsMayBe*` ran (11:24Z).
- **ASan with UBSan, the whole suite (build-3):** 1953 tests ran, 1953 passed, no finding and no leak (11:30Z).
- **The release step in a fresh build (build-3):** 1447 symbols, none that is not interface; 1953 tests, 1953 passed (11:34Z).
- **A ceiling that a 0.14.2 node sealed under custody,** from both releases' packages (build-4, `build/kept-ceiling/sealed/`): a 0.14.2 node
  under a systemd credential issued one stamp, and the new `dannan-custody ceiling` read it from `identity/counters`: exit 0 and 1.9 s ahead
  with the clock right, exit 3 and 3 601 926 ms ahead with it an hour fast, exit 1 without the credential, saying to give it. Before any
  stamp it says that none is held. The state was unchanged by it.
- **The read after a finished move through the new set** is `FormerMember.AFinishedMovesJoiningNodeHidesNoValueItWasNotGiven`: the move is
  settled, the new set is nodes 1 to 3, node 2 is cut off from the reader and node 0 is dead, so the majority is the reader and the joining
  node, and the value comes back. No test was added.
- **The rewrite rehearsed again** with all three live hosts' names in its rules: 1421 commits, 71 refs, none wrong; none of the three is left
  in any blob or message.
- **clang 19, warnings as errors:** everything built. The step then stopped at the export check, before its tests, on three weak symbols of
  Asio's: two with C names, and one whose mangled name c++filt leaves as it is. The check was at fault, not the library. Mended (7e95dbb): red
  and green on clang's library, and on small libraries with one planted symbol each, where the three pass and five others (a strong one of
  each kind, another C name, an unread name of Dannan's) are refused (`build/exports-proof.sh`). The suite was then run by itself: 1953 tests,
  1953 passed (11:07Z).
- clang exports 1519 strong symbols of Dannan's and g++ 1447. The names are the same: clang marks the type information, its name and the
  vtable of 24 classes strong, g++ weak.
- **The container (build-1):** check (397 headers, 396 files formatted), docs (591 pages, warnings as errors), package and abi passed; abi had no
  earlier 0.15 release to compare.

## 0.15.0's gate: ASan, clang's build and the hosted CI's steps, before the final code (2026-12-11)

- **ASan with UBSan, the whole suite,** on 0d74ad3 with four test lines in braces: 1953 tests of 235 suites ran, 1953 passed, no leak (build-3,
  10:37Z to 10:53Z).
- **Clang's whole build, past its errors (build-2, 10:59Z):** seven lines did not compile, all in tests, and nothing of the library's:
  four in crypto_openssl_test.cpp, two in crypto_openssl_pq_test.cpp, one in listen_test.cpp. `EXPECT_THROW(T(ns::name), ...)` is a declaration
  to clang and an expression to g++. Written `T{ns::name}`, the same tests (f978971). The suite had not run under clang yet.
- **The hosted CI's steps in a debian:trixie container (build-1, 154227a):** check, docs, package and abi passed. clang failed on the lines
  above. deb failed on one test of its suite, 1951 passed: `Command.ItRunsAtItsNiceValue` read 19 where it had asked for 7. The container ran at
  nice 19 without SYS_NICE, and the kernel lets no process without it lower its niceness; command.h says that a refused value is passed over.
  Again on c8eda8e with the capability (12:00Z): check, docs, abi and package passed, deb 1952 of 1953, the same test. Docker remaps the
  container's root on the build machines, and there the capability does nothing: `renice -n 7` from nice 19 is refused with it, and done with
  `--userns=host` beside it (seen in three containers). The test and the library are right; the deb step runs again so.

## 0.15.0: an upgraded stream that kept its listener (2026-12-11)

0d74ad3. Found by LeakSanitizer at the end of the gate's ASan run on 3be8e1f's code (1949 of 1949 passed; 466265 bytes in 1160 allocations
left, all from http_upgrade_test.cpp); 0.15.0's own fault, as the upgrade is new in it. An ended `UpgradedStream` still held its
`listen::Stream`, so its listener, the server's handler, the router and what each route captured: a route that keeps its streams kept itself,
its listener and its server for good. `CarriedStream::finished()` lets the stream go. Red without it, under ASan on build-3:
`HttpUpgrade.ARouteThatKeepsItsStreamsIsLetGoWithItsServer`, the other 26 upgrade tests passing and 95321 bytes leaked. Green with it: `Http*`,
91 tests ran, 91 passed, and no leak (10:36Z).

## 0.15.0's gate: the release step on the final code (2026-12-11)

0da54da, arm64, g++, warnings as errors, `tools/ci.sh release` in a fresh tree: 1952 tests of 235 suites ran, 1952 passed, none skipped, no
warning (build-4, 09:32Z to 09:56Z). The export check: 1447 of Dannan's symbols exported, and nothing that is not its interface. Among the
tests: both `RecordsLeft.*`, `SimClock.ConfigureReads*`, both `Recovery.MembersThat*`, and Lir's four split tests of `SimNodes`.
`Supervisor.ADirectoryThatCannotBeListedIsWarnedOf`, which root's rights may pass over, passed again as nobody (`build/as-nobody.sh <tree>
<filter>` in `build/wt-crypto`).

## How a clock's ceiling gets far ahead (2026-12-11)

The coordinating session's question, answered by reading and, for restarts, reproduced on 0.14.2's clock.
- One node's stamps move a peer at most `max_ahead` past the peer's own wall (60 s in 0.9.x, 5 s from 0.10.0), and the reserve.
- A whole cluster can still have far ceilings: one wrong time source for all; in 0.9.0 to 0.11.x the ceiling followed the wall each second,
  stamps or none; in 0.9.0 to 0.14.2 restarts alone, as each one past a ceiling ahead of the wall raises it 2 s more. 0.15.0 bounds the last
  at the limit and the reserve.
- Reading it on 0.14: `<state>/clock/hlc-ceiling` without key custody; with it the value is sealed in `identity/counters`, which no tool of
  0.14 reads. 0.15.0's `dannan-custody ceiling` reads both.
- The remedies are in docs/guide/clocks.md. For one node: retire it, and join a new id on an empty state directory, never with the old one's
  files. Raising `cluster.hlc_max_ahead_ms` is poor for days, as the reserve is two fifths of it.

## 0.15.0: `SimNodes::clock(i)` (2026-12-11)

0da54da, Dagda's ask. `NodeConfig` lost its clocks in 0.15.0, so a `SimNodes::configure` hook that issues a certificate had no time to read.
`SimClock.ConfigureReadsTheClockOfTheNodeItConfigures`; with `SimClock.*` and `SimNodes.*`, 34 tests ran, 34 passed (build-4). No red: without the
accessor the test does not build.

## 0.15.0: a transaction's record is told to no host (2026-12-11)

feb38f9. Found by reading; 0.15.0's own fault. `recover()` handed transactions' records to `on_register`, and anti-entropy counted them in a
slot's digest and told them as repair notices, where a commit notice never does. Both pass over reserved names now; the acceptor is still caught
up on them. Red on build-4 without the mend: `RecordsLeft.AreCaughtUpByRecoveryAndNotHandedOver` (two records beside the host's one name) and
`RecordsLeft.AreNoDifferenceToAntiEntropyAndNotToldByARepair` (two told for one). Green with it, with the agree, recovery, transaction, register,
admission and simulation suites: 382 tests ran, 382 passed (release, GCC).

## 0.15.0: Dagda's link check (2026-12-11)

Against the installed export build of 3be8e1f. Symbols: of 187 needed 178 exported, none hidden, 9 gone by a change of the API. The link, GCC
release on build-1: every library, test, example and tool, 206 of 206 steps, no undefined reference; its install and its packaged consumer too; the fuzzers' configuration, 224 of 224 (09:52Z).
It shows that the symbols are there, no more: a scratch branch with a shim for the defaults 0.15.0 removed, its suite not run.

## 0.15.0: the gate's TSan run (2026-12-11)

build-2, the code of 3be8e1f: 1949 tests of 234 suites ran, 1949 passed, no warning of ThreadSanitizer's. `SimClock.WaitsMayBe*`, which only TSan
can judge, Lir's four split tests and the two `Recovery.MembersThat*` ran. The records' mend came after it: the suites it concerns run again.
Again on 0da54da: 1952 tests ran, 1952 passed, no warning (10:03Z). The upgraded stream's mend came after that, so it runs once more.

## 0.15.0: the gate's fuzzing (2026-12-11)

clang 19's libFuzzer with AddressSanitizer and UBSan, the library instrumented too, 5 minutes a target, two at a time, on the code of
3be8e1f: all six ended with exit 0 and no finding. Runs: dns 2,386,032, agree 710,265, handshake 232,784, level0 530,999, records 562,407,
zlib 1,430,924.

## 0.15.0: the changelog, the docs target and the format check (2026-12-11)

- **The changelog against the code.** The 0.15.0 section was compared with what 0.14.2 exports and declares and this tree does not:
  functions by name and signature, types, constants and fields. Five breaking changes were not named and now are: `ClusterKey` a class,
  `RetainedMemoryLedger`'s clock, `read_partition`'s arguments, `net::Credentials` with its Suite and the certificate's key, and
  `KeySource::node_key_algorithm`. Four comments in node.h and context.h that spoke of wire versions 1 and 2 are corrected (8ccce8b, 545e6d5).
- **The docs target** passed with no warning at 2c906ff.
- **The format check** passed on 396 files, by clang-format 19 (Debian 13's, which CI runs) and 22 (the Mac's), once `.clang-format` named
  `DANNAN_API` an attribute (49f78a3): 19 had refused `agree/wire.h` and `contract/thread_safety.h`, and CI would have failed on them.

## The landed local branches removed (2026-12-11)

`feature/admission` (f4c1e09) and `feature/transact` (6e34e3b), never pushed, with `build/wt-atomic`. Checked against
`feature/crypto-ports`: no file of theirs is missing, and where a file is shorter here a later commit moved or rewrote it (444d4c3 in
`node.cpp`, 0ff59f6 in the HTTP server). Kept in `build/squashed-branches-2026-12-11.bundle`.

## 0.15.0: hidden symbols, and the packages' and the upgrade's trials, 2026-12-11

0ff59f6 to 3be8e1f on `feature/crypto-ports`: every symbol hidden but what a header marks `DANNAN_API` and Boost.JSON, and
`tools/check-exports.sh`, which CI's `release` and `clang` steps run.
- Gate (arm64, release, warnings as errors): every target linked; 1447 of Dannan's symbols exported and nothing that is not interface;
  388 of 388 of the concerned suites passed, no skip; the six fuzz targets linked; CI's package step passed, its consumer
  built from the installed library. The full suite runs once, at 0.15.0's gate.
- The check seen to fail: on the first builds' own internals, and on five small libraries, each with one fault (an inner name, a strong foreign
  one, a weak foreign one alone, a foreign variable, nothing of Dannan's).
- Two whole builds failed to link before it: 24 functions, then `identity::Secret`'s `operator==`, had not been marked.
- **The packages' trial** (the packages workflow's commands in a clean trixie container, arm64): five packages, lintian without an
  error or a warning. `debian/control` had still named `libdannan0.14`; mended.
- **The upgrade's trial** (docs/upgrading.md's commands in order, on two nodes that 0.14.2 made and ran, from those packages unpacked side by
  side): the node not upgraded is refused and told what to run; both upgraded keep their ids, come up together and
  answer each other. The credential's sealed file was named by path rather than put in /etc/credstore.encrypted.
- **The ceiling command from unpacked packages:** beside running 0.14.2 nodes, which had issued no stamp, exit 0; on plain files written by
  hand, level 0, 60 s ahead 3, unreadable 1. Not tried so: a ceiling that a 0.14.2 node sealed.

## 0.15.0: atomic commit, admission, the counters and the clock's ceiling land, 2026-12-11

On `feature/crypto-ports`, 8dc8398 on both remotes: atomic commit (38d7faf), `Admission` (26a509c), the sealed counters' mend (a48fee3), the
ceiling read and the 2 s reserve (444d4c3), the new headers' documentation (0949bb1), the older headers' (6ae9111), and two shadowed names CI
would have stopped on (8dc8398).
- Gate: the first four built whole on arm64, release, 900 of 900 of the concerned suites passed, no skip. The two after them change comments
  and the docs list alone, and the docs target passes over them; 8dc8398 renames two locals and compiles with warnings as errors.
- Each rule's red is in the entries below. `Admission.NoSetWanted*` and `TransactionProof.AStepwise*` were made stricter;
  `Hlc.TheReserveFollowsMaxAhead` changed as the specification did, 20 s to 2 s. The full suite runs once, at 0.15.0's gate.
- Members restarting together: `Recovery.MembersThatKeptTheirState*` and `Recovery.MembersThatAllLostTheirState*` ran and passed.

Found and mended on the way to admission:
   - **Three ways a forgotten name came back, defects since 0.9.0, fixed first** since admission makes leaving and returning
     ordinary: a former member's copy counted on its return (9693d7f); a move's accept went to both sets at once (5d53cb5);
     a straggler made a finished move again (ab4157b). The CHANGELOG, the AcceptorStore contract, the founding guide and
     the agreement design say so.
   - Step 1, `agree.seed`: ab300c9. Step 2, `Agreement::seed()`, one slot to one joining node: fe2d95e, ten tests
     (`SeedSending.*`). Step 3, `Agreement::recorded()` and `Admission`: f96949d and 27716ba, 19 tests (`Admission.*`), the
     note's 12 among them; built in d5deebd, see step 4. What building it settled is in the note, "How `Admission` is built".
     Step 4, the guide's page (docs/guide/admission.md) and the CHANGELOG: cdf52b2. Its reds: judged (COMPLETED.md).
   - Found while writing the page: the first live node drove and the rest left it to that node for good, so one that wants
     itself kept (a node cannot retire itself) or runs no `Admission` held its slots for ever. Now each node after it takes its
     turn a `deadline` later (cdf52b2, seed 741).
   - fbe91d3: `seed()` no longer tells a set whose move is pending as the one that serves: until it is settled the older set may.
   - **A merging store (Mimir's)** merged the value it was given into a forgotten name's, left from before the slot moved. 0608051:
     the acceptor says `AcceptorState::replaces` with a value where what is held no longer counts (an accept, a seed, a catch-up);
     what still counts is merged as before. In the same queue, g1red (four `FormerMember.AMergingStore*`,
     `Reconfiguration.AnAcceptSays*`, `Seeding.AFormerMembersOlderState*` red, no other).

## 0.15.0: the older headers documented, 2026-12-11

6ae9111: every declaration 0.15.0 adds or changes in the older headers, 42 headers, comments alone. The docs target exits 0,
and the count over the changed headers finds none of those declarations undocumented. The backfill left is 1489 declarations.

## 0.15.0: the last reds of atomic commit, 2026-12-11

Queue `nine` on build-3, the tests committed as f4c1e09. The head: 17 of 17. sw4 (the sweep's membership rule out): red only in
`Sweep.ASlotTheCallerSaysIsServedElsewhereIsLeftAlone`. p5broken: red only in `TransactionProof.AnOwnerThatDies*`, `AStepwise*` and
`ACommitOnItsWay*`. `Admission.NoSetWanted*` and `TransactionProof.AStepwise*` were made stricter; no specification changed.

## 0.15.0: the new headers documented, 2026-12-11

64c047d, both remotes: the crypto ports and adapters, `ports.h`, `http/requester.h` and the two file system headers, on the docs gate; the
docs target exits 0. Comments alone changed.

## 0.15.0: HTTP/1.1 Upgrade lands, 2026-12-11

Step 7 (U1, Ilmarinen's ask), on `feature/crypto-ports`: 074762c (`Exchange::upgrade()`, `Client::upgrade()`, `UpgradedStream`), f267cb8 (the client
passes over interim answers, wrong since 0.13.0) and 0e73b05 (a stop or a failure around the answer). 105 of 105 on build-3, its reds below;
the docs target passes on its tree. The same code and tests were built there from a tree without this branch's latest comments and two
tests; the landed tree itself is first built when atomic commit lands.

## 0.15.0: each rule taken out, its tests seen to fail, 2026-12-11

On build-3; each tree is the code with the named rules removed, and nothing else.

**The HTTP upgrade and the certificates** (105 tests, each in its own process): r1, the certificate rules and the checks before and of a 101: 11
failed, the 11 expected (the run before two tests were added: 92 passed). r2, the stream's rules: 6 failed (completions posted, one read and one
write at once, a read of nothing, a write's deadline, close, the last reference). r3: `AServerThatStopsWhileThe101Goes*` and
`CryptoOpensslCertificates.RefusesWhatCannotBeIssued`, for a key no signature is made with. The code as it is: 105 of 105. The interim
answers' two tests were red in steps `upgrade1` and `upgrade2`; with the split's simulation tests, `upgrade3` passed 123 of 123.

**Atomic commit and admission** (425 tests concerned; landing is in ACTIVE.md). Alone in failing: d1red `Admission.AFirstNodeThatLeavesTheSlotBe*`;
s3red `SeedSending.NothingIsSentFromARecordThatIsNotSettled`; m2red `Registers.AChangeInOneRoundFollowsAMove`. s1broken: four `Seeding.*`, one
`SeedSending`, one `Admission`. a3red: the straggler's three. a2red: three `Reconfiguration.*` of whom an accept is due, one `FormerMember`.
a2broken: 19, of former members, stragglers and older states. g1red: the four `FormerMember.AMergingStore*`, `AnAcceptSays*`,
`Seeding.AFormerMembersOlderState*`. p5broken: 17, transactions all. gw1, gw2, gw3 (the give-way rule), sw1, sw2, sw3 (the sweep) and fac1 (an
ended agreement): theirs. seed1, ad1, ad4: theirs; ad2: three `Admission.*`; ad3: five. Earlier: 03e30da, 70eade5, a9388b7, 7705b6a, 6a27e1a,
7cdf3a2, p3red, p4red.

Three tests had stayed green without their rule, and each now has a sharper one: a one-round change held back by an acceptor (aa7a6bd: 47 ms
against a hold of 500 without the rule, 22 of 22 with it); no set wanted, which took any reason; the sweep's membership rule.

## 0.15.0: the docs target builds again, 2026-12-11

440cddb, both remotes. It had failed on `feature/crypto-ports`: `dagda_owners_last` (sched/retained_memory.h) had no comment of its own,
and `<name>` in supervise/node_program.h was read as an HTML tag. Comments alone changed.

## 0.15.0: the docs say what the wire and the algorithms are, 2026-12-11

On `feature/crypto-ports`, both remotes (ffdbc91, 692e07c, aec3e81, 3442b94); docs alone, nothing built. The CHANGELOG now opens with the
break it had left out: wire version 3 alone, every node restarting together. LLMS.yaml (its checker passes), docs/overview.md, the nodes
guide and README name version 3, X25519MLKEM768 and ML-DSA-65 in place of versions 1 and 2, X25519 and ES256. CONTRIBUTING.md and ci.yml no
longer name a macOS job or Boost 1.88. New: docs/upgrading.md. Its restart claims are the tests `Recovery.MembersThatKeptTheirState*` and
`MembersThatAllLostTheirState*`, both passed in `headgreen`. Its commands have not been tried yet (ACTIVE.md, step 8).

## 0.15.0: the atomic commit head is green, 2026-12-11 (not landed yet)

`build/wt-atomic`, a7ce0ba, on build-3, release build. The tests concerned: 458 of 458 (step `headgreen`). The full suite once (step
`headfull`): 1870 ran, 1869 passed. The one failure, `Scheduler.ATimingRecordsItsWaitAndHandlerTime`, was not atomic commit's: the test gave
its scheduler no log sink, which every component has needed since ae49d4e, and no full suite had run since. Mended (34b1c8d on
`feature/crypto-ports`, e0651e5 on `feature/admission`); the 28 `Scheduler.*` pass. No sanitizer has run on this tree.

The head before it, 070897f, passed 433 of 439. The six, and their mends:
1. `ValueLess.APrepareWithoutValuesAnswersWhatIsHeldAndItsSummary`: the specification changed (a stored state counts only for its set,
   `set_version`), and the state built by hand had none. The test gives it the set's version.
2. `Sweep.EndsToldWhenItsAgreementGoes`: the test's timing. `leave()` returns on a majority, so node 1 need not hold the record yet. It
   settles first.
3. `Admission.ASlotMovesOntoANodeThatJoins`: `status()` is as new as the node's last look, every `look_every` (2 s), and the test looked
   sooner. It waits for a look, and `status()`'s doc says so.
4. `GivingWay.AMoveWhoseDriverDiedIsPassedOnceItsHoldIsOver`: the test's timing; the mover crashed before it had sent a prepare. It runs
   until both other stores hold the promise, then crashes the mover.
5. `FormerMember.AMoveGivenUpLeavesNoForgottenNameOnTheJoiningNode`: the specification changed with 5d53cb5 (a move's accept goes to the
   old set first), so the joining node alone can no longer hold it. What must still hold is tested: the tombstone outlives the move made
   again, and a forget on the new set is complete.
6. `FormerMember.AFinishedMovesJoiningNodeIsGivenTheValueItAsksForLate`, now `...HidesNoValueItWasNotGiven`: the finishing run's own change
   goes out at once, above the move's ballot, so the joining node rightly refuses the late value (Decisions). `Run::moves` gave nothing
   and is taken out; the test says what must hold.

## 0.15.0: a refused certificate says what it was refused for, 2026-12-11

a16d425, pushed to both remotes (Aonbharr, through the coordinating session). `identity::refused_algorithm` names the key's or the
signature's algorithm, and RSA only where it is RSA; at loading, from the connector under every verify mode and in the external IP lookup.
Red on build-3 with the old code: `Certificate.ARefusedAlgorithmIsNamedForWhatItIs`, `Certificates.RefuseAnyRsa*` and
`StreamConnector.RefusesAServerWithRsa*` alone, 22 others passing. Green: step `refgreen`, 95 pass, the 4 that fail being the counters' new
tests, whose mend was not applied. A server with nothing but RSA ends the handshake before a certificate comes, so there the reason stays the
alert. A TLS handshake with ML-DSA-65 certificates and X25519MLKEM768 was covered already (`listen_tls_policy_test.cpp:242`).

## 0.14.2, 2026-12-11: an HTTP server no longer loses its places

**On apt, seen 2026-12-11:** all ten packages are in the live index with the staged sums.

**Staged and reported, 2026-12-11.** Ten debs, arm64 and amd64, in `tomcully-apt/incoming/dannan/0.14.2/`; the sums checked by the
coordinating session. CI 48706809203 and CodeQL 48706809177 green on e29872a. The packaged arm64 libraries of 0.14.1 (apt) and 0.14.2
compared as the gate does, headers given: abidiff exit 0, nothing removed, changed or added. Without the headers it exits 4 for the private
`http::detail::Connection`, which grew. The shipped arm64 library's sha256 begins 7f7f59b3. main merged into `develop` at 789abbf.

A patch over 0.14.1, from main at 1127f40: 9a802aa, 99d28d2, and the release commit e29872a. Tagged `0.14.2` on e29872a (tag object
8fb5fe5); tag and main pushed together to both remotes at 03:35Z, nothing of it before its gate had passed.
- **An exchange that ended badly kept its place** in `http::Server` until a restart (0.13.0 to 0.14.1, all on apt). One object now
  holds the place and gives it back once. **An answer given while the 100 Continue was being written** crossed it (Aonbharr, the same
  releases); it now follows. A read whose 100 Continue could not be written is now answered.
- Red on 0.14.1's code: 13 of 40 `HttpServer.*`, as expected. Green: 40 of 40.
- Gate, arm64, build-2: the release suite 1447 passed, and its one root skip
  (`Supervisor.ADirectoryThatCannotBeListedIsWarnedOf`) passed run as nobody; `Http*` once under ASan and once under TSan (49), both
  libraries instrumented.
- The ABI against 0.14.1, both built there: soname `libdannan.so.0.14` in both, abidiff exit 0 with the suppressions (0 removed, 0
  changed, 0 added). 8227 exported symbols became 8318; every one that went is a template instance made from the private
  `Connection`'s lambdas, or `std::string`'s destructor.
- `LLMS.yaml` was brought up to date before the tag.

## 0.15.0: the agreement's deadline, and the hybrid clock's refusal, 2026-12-11

6bc90cb and a4cbf08, on `feature/crypto-ports`.
- **The deadline** (found by Mimir by reading): a change could send its accepts after its call's deadline, and commit after its caller
  was told it had not. It is read again before each accept is sent.
- **The clock** (every release from 0.9.0): a node once far fast went on from its fast stamps after its wall clock was put right, and
  every peer refused them while its health read ready. `HlcClock::now()` now throws `ClockOutOfBounds` until real time catches up (the
  maintainer's ruling), and `dannan.clock` reads degraded.
- Red without the two, arm64 (03:11Z): 43 ran, the ten expected failed and no other: four `CallDeadline.*`, three new clock tests, and
  three whose rule changed (`Hlc.ARestartAfterTheWallWasSetBackStillIssuesLaterStamps`,
  `Hlc.ARestartThatIssuesNothingLeavesTheCeilingAndStaysAfter`,
  `Node.ItsHybridClockIssuesLaterStampsAfterARestartWithTheWallSetBack`).
- Green (03:25Z): 306 of 306 in the agreement's, clock's, nodes', readiness and `Http*` tests. Not the release gate. The two HTTP
  fixes (a122250, 8a13734) were built and run on this branch here for the first time.

## 0.15.0: `AppliedWindow` could take one operation twice, 2026-12-11

b07a20b, on `feature/crypto-ports`. Found by Mimir by reading; in 0.13.0 to 0.14.1. A retry of an id the window had dropped was taken as
new. Now an id it does not hold, issued within a span of times it has dropped, is refused (`Noted::too_old`, told unknown), and one
issued too far past the proposing node's wall is refused too (`Noted::ahead`). Both times are wall times, not hybrid stamps. At most
eight spans; a ninth joins the two lowest, so the cost of clocks far apart is a false "unknown", never a second apply.
- Tests: `AppliedWindow.*`, 20, arm64, green; each rule taken out in turn (w1 to w7, 01:03Z) turned its own tests red. Not the
  release gate.
- Mimir and Kvasir are told. The window is kept in the value, so `forget()` loses it: documented on the class.

## `LLMS.yaml` on main, 2026-12-11

1127f40, one commit: `LLMS.yaml` (578 lines, describing 0.14.1 and nothing unreleased) and its link in README.md. On main on both
remotes by the maintainer's word for that commit alone ("Push it now (Recommended)"); the format's checker passes. Brought into
`feature/crypto-ports` as 714ef4b. The coordinating session and the LLMS.yaml session are told. Its CodeQL run
(48678896651) and its CI run (48678896870) on main both passed.

## 0.15.0: `forget()` left a newer write alone, 2026-12-10

A defect found by reading, in 0.14.x too. A forget's tombstone was accepted and its answers lost; another node
read the name as absent and wrote it again; the forget's retry found its own accept under that value
(`Attempt::change_bases()`, `Earlier::in`) and was committed with the new value standing. `forget()` then sent a
tombstone at that ballot to every replica and purged the name. Now, when a committed tombstone's values hold one,
nothing is sent again or purged, and the answer is committed, not forgotten, with that value and why.
- Test: `Registers.AForgetTakenBeforeANewerWriteLeavesIt`, deterministic, on the simulated cluster.
- Seen red without the fix (21:03Z, arm64): `forgot->forgotten` was true where false was expected; the other 63 of the
  filter passed. Green with it (21:11Z): 64 of 64. Not the release gate.
- No hosted system was found to call `Agreement::forget()` or `Registers::forget()`: a search of the stack's main
  checkouts on their present branches, not of what running nodes were built from.

## 0.15.0: recovery, 2026-12-10

Commits 01a2bff (A) and 4372dbd (B, the empty slot, the moved slot), each defect seen red first (19:01Z, 19:26Z,
20:08Z). Gate so far, arm64, not the release gate: 60 of 60 in `Recovery.*`, `PromiseLife.*`, `AgreementWire.*`,
`Reconfiguration.*`, `Registers*`, `Agreement*` and `CasPaxos*` (20:42Z). The analysis as it stood:

The coordinating session (2026-12-10) holds
0.14.2: no gate and no tag, as no product calls `recover()` today (Mimir, live, has its own recovery
over `catch_up()`, with the same weakness; fixed there as Mimir 0.2.1 on 0.14.1). The branch
`fix/recover-every-name` (from the 0.14.1 tag, `build/wt-0142`) is kept; it becomes a release only if
Mimir's fix turns out to need a change here.
Mimir's live nodes keep their keys in memory, so Mimir 0.3.0 (the durable store) stays on 0.14.x: its
move to 0.15.0 restarts the whole cluster. It calls `transfer()` nowhere, so the moved slot does not
touch it. On 0.14.1 a process paused past a call's deadline can still count a queued promise; Mimir's
README says so, and asks for no 0.14.x fix.
- **A. `recover()` takes a slot's names from the first replica that answers** (`SlotPager`,
  agreement.cpp). A register, or a promise, held by the lost node and one other can be missed, and the
  node then votes as if it was never there; a slot with no record at the paged replica is skipped.
  - Red on 0.14.1 (2026-12-10, 19:01Z, build-3 `/root/dannan-0142/build`): the three tests below fail
    for the reasons they give, the other five `Recovery.*` pass.
  - Tests there: `Recovery.ARegisterOnlyOneSurvivorHoldsIsRecovered`,
    `.APromiseForANameNeverWrittenIsRecovered`, `.OneReplicaOfThreeIsNotEnoughToKnowTheNames`.
  - **Fixed and committed here: 01a2bff**, green at 19:26Z with every other `Recovery.*` but B's.
- **B. A promise given before a restart can be counted after it** (found by reading, 2026-12-10, from
  the coordinating session's and Mimir's question; not proven). A proposer Q is still collecting
  promises at b1; R promises, restarts, recovers at b2 < b1 from a majority that has not heard of b1,
  and votes; S commits at b' between them on R and others; then a late prepare gives Q its majority,
  counting R's forgotten promise, with no sight of b', and Q's accept overwrites S's commit. Five
  nodes need one restart; three need a second in the same moment, as a ready proposer has always
  promised to itself first. The window is one attempt's round (250 ms, doubling, to the deadline).
  - Not exposed, by the same reading: an accept whose prepare had its majority before the recovery
    read (the read meets that majority, so it is above the ballot and the late accept is refused); the
    fast path (its reservation is at a majority); any name `catch_up()` is given.
  - The 2026-11-17 review's "a majority of the others always meets every quorum the wiped node was
    part of" is right for a quorum already complete, not for one still being collected.
  - **Proven red (2026-12-10, 19:26Z, build-3, this branch with fix A in)**:
    `Recovery.APromiseForgottenInARestartIsNotCounted` in agree_registers_test.cpp, five nodes on the
    simulator with a real proposer, its requests held back with the fixture's `hold()` and `release()`.
    It asserts the order of the ballots, then reads "old+slow" where "old+writer+slow" was committed.
    Its first form had passed on 0.14.1, as it raised the slow proposer's ballots where the recovery
    learnt them (one ballot counter serves every slot); the old form with the order asserted fails
    at that line (19:27Z). The shape below was sent to the coordinating session and Mimir at 19:30Z
    ("I start on it now; say so if you object"); Mimir was asked whether it would move to `recover()`
    itself, and told the constant would be public for a caller recovering over `catch_up()`.
  - **The fix's shape**, agreed by the coordinating session (2026-12-10, "you can start") and by Mimir
    (2026-12-10: "the recovery wait fits"). No wire change, chosen over carrying each acceptor's incarnation.
    - One public constant, `promise_life`, 10 s, not a tuning: the proposer's expiry and the recovering
      node's wait both come from it, on the injected clock.
    - In `Run::prepared`, a prepare majority not complete within it of the attempt's begin is dropped and
      the attempt begun again under a new ballot, judged by the clock as the answer is handled; `round()`
      while preparing is at most it.
    - `recover()` waits it and a tenth more (clocks that run at different rates), from its call, before
      the first page; a cluster of one does not wait.
    - `prepared()` also drops an answer handled past the call's deadline. `accepted()` and
      `fetched_piece()` are left as they are: their prepare majority is complete, so they are safe, and an
      accept majority seen late is still a commit, told as one.
    - A `recover()` whose deadline is within the wait fails at once and says so. Tests to change with it:
      `OneReplicaOfThree...` (its 10 s deadline), `AReplicaSilentForAWhile...` and
      `AnAgreementDestroyedBetweenRounds...` (their 5 s fall inside the wait). Add: destroyed in the wait,
      a deadline within it, a cluster of one not waiting. "Alone" is the genesis set and adverts naming no other.
    - Only the collecting of promises is bounded, not accepts or fetches: once a prepare majority is
      complete the recovery read meets it, so a forgotten accept or fast-path reservation is safe.
    - Its limit, which the documentation must state: it trusts a steady clock that does not stop. A
      proposer whose whole machine is suspended, clock and all, could still count a stale promise.
    - `catch_up()` alone does not wait: its doc must say what a caller recovering by hand owes.
    - Mimir drops its own recovery for `recover()` at 0.15.0, so a slot none of whose replicas answers is
      to be asked for again until the deadline too, not fail the recovery at once (decided 2026-12-10,
      changing A's "with none paged it fails at once": peers restarting together are not ready for a
      while, and the deadline is the caller's). Anti-entropy's one-replica page still gives up at once.
    - Open, after B: Mimir asks whether the node's clock should be CLOCK_BOOTTIME, which counts a
      suspend where the steady clock does not. A paused virtual machine would remain.
  - **State (2026-12-10, 20:38Z): the code, tests and CHANGELOG parts are written, uncommitted, and their first
    build is running** on the Pi that holds `/root/dannan-crypto` (synced with them): `queue.sh` in `/root/dannan-txn/build`, result in `/root/dannan-crypto/build/recovery.log`,
    which ends in DONE. The whole filter must be green. The reds were seen first (19:26Z and 20:08Z).
    Then commit B alone (agree's agreement, caspaxos and wire, their two tests, the simulated cluster
    fixture, its CHANGELOG parts), push, and tell those waiting on it.
  - **The late accept** (the coordinating session's case: P completes its prepare under b counting N's
    forgotten promise, and an older Q's accept at b' < b then reaches N). By reading, safe already in a
    slot that holds a name: `catch_up_on` commits on a majority of the others, which meets P's; its
    ballot is above b there and is installed at N as each name's promise and the slot's floor, so Q's
    accept is refused; the pages list promise-only names. It is to be a test beside B's.
  - **The empty slot (a gap, proven red 2026-12-10, 20:08Z; part of B).** `catch_batch` skips a
    slot with no names, so a transfer's promise there is not relearnt and no floor is set. Three nodes:
    P prepares a transfer under b at N and A and sees nothing; N forgets and recovers; Q at b' < b
    commits a new name at N and B; P's accepts then commit the transfer without it: a lost write. Likely
    fix: catch such a slot up once with no names, as `on_prepare` still checks the slot's promise and the
    floor. The wire accepts a read of no names. Should it need a wire change after all, the coordinating
    session is told before it is written.
  - **The moved slot (a gap, proven red 2026-12-10, 20:08Z; part of B).** `recover()` skips a slot
    when the highest record paged leaves this node out, though this node may have lost what that record
    rests on, and a names answer does not say whether the move is pending.
    - Committed on the lost node's vote: old set {W, N, P}, the move taken by P and N, its settle lost to
      W; N forgets and is made ready with no record; W and N then commit under the old set beside the new.
    - Unfinished: P has taken its own accept, N forgot the promise; the empty slot's loss by another way.
    - **The fix, designed 2026-12-10. It replaces the "no wire change" shape**: without
      knowing whether a paged record is settled, a node whose old set has been retired could never
      recover. The coordinating session was told before it was written.
      1. `NamesAnswer` gains `pending` (a u8 after `served`; 1 only with a record), set by `serve_names`
         from `held.slot.pending_from`; a wire test for it and for a value over 1.
      2. `SlotPager::gather()` keeps a frontier: the highest version among the settled records and the
         records holding this node (the genesis set to begin with; at one version settled wins). A
         pending record without this node is not the frontier, but its nodes join `peers`. `enough()` counts
         against the frontier; the page says whether the frontier came from a record.
      3. `Recovery`: a frontier with this node in it is caught up under, once with no names when it has
         none. A frontier without it, from a record: that record is installed here (served, pending
         cleared, never over a higher version), so the old set is refused; nothing else to catch up.
      4. `Attempt::refuse` remembers a refusal's set when its `pending_from` is the attempt's own set; a
         `Run` made by `catch_up_on` (a flag, off for every other call) finishes that move (own set to
         it) as it finishes one to its set, then tries again. Every other change stays as it is.
      5. After a catch-up that finished a move (`Outcome::finished`), or failed naming another set
         (`Outcome::serving`), the slot is paged again, after `page_wait` for the second, until the deadline.
    - Cost: one prepare and accept round for each empty slot.
    - Known limit: two moves out of one set that each hold one acceptor already block each other today.
  - Tests for the three: `Recovery.ATransferPreparedBeforeARestartLosesNoWrite` (a proposer in the old set,
    and one only in the new), `.ASlotMovedOnTheLostNodesVoteStaysMoved`, `.ALateAcceptIsRefusedAfterARecovery`.
  - Mimir's own proposal, the same wait without A, is not enough: a late accept at b can arrive after its
    proposer gave up, so the promise-only names must be listed as well (told).

## 0.15.0: the audit's fixes, 2026-12-10

On `feature/crypto-ports`, each its own commit with its CHANGELOG entry. Gate so far (not the release gate): the
restored tree built and its 17 named tests passed on arm64; before that, with every fix undone and a breach of each
IoC rule planted, each named test failed, run alone. Not shown to fail that way, as planned:
`Node.TwoClustersInOneProcess*` (nothing was wrong), `SimClock.WaitsMayBe*` (its race shows under TSan only, to be run
before the gate) and `Argon2idSaysWhy*` (its call is new).

- 6762b9e: the simulated clock is thread-safe, as `contract::TimeSource` promises (Lir: `WorldClock::unwatch` from a
  thread of Dagda's while the world stepped). Lir's crashing test failed 3 of 3 before and passed 10 of 10 with it.
- 7be4c0f: the log sinks on the root's wall clock. f5282c2: the level 0 paths on the node's clock. 29c77c1:
  `ThreadCpuReporter`'s clock and reader, and the IoC check (`dannan/test/ioc_check_test.cpp`).
- 9b831db: a clock ceiling without key custody that is there and cannot be read refuses the start.
- 706a7ab: several nodes in one process, tested and documented (Ath).
- cbc872e: an observation log's refused rotation is warned of once per run of refusals.
- 1e37599: the simulated transport keeps a call's no-progress watch by the client's own rule (Dagda). The stall
  notice is not simulated: it is a journal line and changes no call's outcome.
- 5ed0e12: a stored password past the cost ceiling is told from a wrong one; `StandardSuite` takes the ceiling.

## The squash-merged branches deleted after a check, 2026-12-10

The maintainer's ruling, relayed by the coordinating session: "Delete after a check", the check being that a
branch's work is in develop by content. Each of these 39 was shown so at its tip on every server and locally: its
whole diff from develop is, by patch id, one commit of develop (squash), or each of its commits is (each). None is
in a worktree, has an open pull request, or is named in a sibling project's plan. All 39 tips are kept with their
history in `build/squashed-branches-2026-12-10.bundle` of the main checkout, on this machine, out of git.

Kept: `feature/http-client` and `feature/tls-forward-secrecy` (worktrees); `feature/limits-credential`,
`feature/register-layer` and `feature/relay-tests-deterministic`, each with a tip on one side whose work is not
shown to be in develop (32bfb6d, d739ea5, 65eb108); and every branch found only in part. Dependabot's checkout-7
(0cba906) is compared again after the history rewrite.

- `feature/0.10.1` d45a494: squash 43de34d
- `feature/0.10.2` a4cdf33: squash 1d427a3
- `feature/audit-identity` 9731db2: squash 2338d82
- `feature/audit-net` 0457094: squash d67b98f
- `feature/audit-reach` 41b135f: squash 69a4fd1
- `feature/audit-sched` 54271aa: squash 66c877c
- `feature/boost-1.92` 66b375d: squash 750e017
- `feature/contract-api` 9aa264c: each: 6004158 a3ec43b 292cdc8 ec3e492
- `feature/contract-vocabulary` 15f50d9: squash a39fab5
- `feature/encodings` 1e554db: squash 55dd4ca
- `feature/gcm-in-place` 7861e10: squash 3e5917a
- `feature/http-server` 2784307: squash 8a37982
- `feature/install-debs` 1043188: squash 1647664
- `feature/json` 93341b6: each: c70ce8d a30ce82
- `feature/log-injection` b6a0989: squash d0bd249
- `feature/manannan-asks` 104c5aa: squash 978b301
- `feature/memory-store` 8cbaa19: squash ffc0566
- `feature/node-settings` d4e7ee5: squash 577b15c
- `feature/one-dial` 0d3bdef: squash ac8c647
- `feature/pool-evict` 97fc012: squash 874ef7e
- `feature/process-runner` 00c8c59: squash d71c637
- `feature/punch-flakes` 58df743: squash 4b4a3c0
- `feature/random-id` 2d468b4: each: a43c333 b897a8a 3700d22
- `feature/reassembly-backpressure` e74c55c: squash 623c11a
- `feature/relay-close-by-control` 829d145: squash 4091ba5
- `feature/retry-unbounded` 4eee772: each: b897a8a 3700d22
- `feature/revocation-watch` 18bf8a8: squash bf62c72
- `feature/sha1` 032061f: each: 5bc3742 a43c333 b897a8a 3700d22
- `feature/sha1dc-aligned` 74ae94f: squash a5aa523
- `feature/slow-peers` 4e083dd: squash 36f19da
- `feature/testing-export` 57552dd: squash 3700d22
- `feature/timewait-on-develop` f127ac1: squash 64ee063
- `feature/tls-options` 3e15ea6: squash ec52a06
- `feature/upnp-bound` 33af099: squash 713868c
- `feature/watchdog-clock` aabcd9f: squash f8a193c
- `feature/watchdog-seam` ca00f94: squash 34152b6
- `feature/zlib-gzip` 6833261: squash 26e4a25
- `fix/agreement-lifetime` eb3630f: squash a222f2a
- `release/0.13.0` 55bad01: squash 3e5700d

## The merged branches cleaned out, 2026-12-10

The maintainer, relayed by the coordinating session: "ALL commits that exist on github.com must be backed up
on git.tomcully.com (forge)", and branches "completely merged" are to be removed "from both git servers". Steps:
`../private-project/build/branches-order.md`.

- Compared before: 102 branches on GitHub and 127 on the forge, 74 tags on each, every tag equal. Five
  branches are further on at the forge than on GitHub. One commit on GitHub is not on the forge: 0cba906, on
  Dependabot's checkout-7 branch, which it rewrote and which has diverged there; reported, not forced.
- Deleted from both servers and here, 57, each tip an ancestor of develop or main on both servers. Name and tip:
  `feature/accept-faults` 4c881443e9; `feature/advert-push` f650b0a150; `feature/agreement`
  04ddc6484c; `feature/agreement-lifecycle` f01f6c82ab; `feature/agreement-reconfiguration`
  d34a0c6d68; `feature/arm64-tests` 7099802530; `feature/attempt-timeout` 6ba15bd9c7;
  `feature/bench-small` ef983a7589; `feature/budget-acquire` aac8d09272; `feature/ci` 95226381a9;
  `feature/ci-fixes` ee68cf4dbd; `feature/ci-flakes` 5a1f60b55b; `feature/connector-review`
  e0dc797e4f; `feature/custody-init-safe` b805f90c16; `feature/custody-tool` 61e78c02e5; `feature/deb`
  a6ac05dd69; `feature/file-system` 1f77006e28; `feature/gcc-werror` a1a736d028; `feature/hlc`
  34d69e81f9; `feature/macha-parity` a4c666681c; `feature/no-delay` 9a0defbe1c;
  `feature/node-events-stop` da9f3da46e; `feature/ordered-delivery` e933050427;
  `feature/outbound-recycle` 59d313c68e; `feature/owner-test-seam` 6afe93ecc7;
  `feature/package-boost-floor` 362ab6fdb1; `feature/placement-copies` 1a165aa16d;
  `feature/pool-frames` abbe08a963; `feature/public-listener` be9c0918fd; `feature/release-badge`
  d177b1f7d6; `feature/review-0.5.4` e8dc789ef3; `feature/rs256` fecc4a42b7; `feature/sealed-counter`
  1a48227146; `feature/sim-agreement-nodes` e0e4c2ca33; `feature/sim-durability` f6b87a9a61;
  `feature/sim-harness` 601e92e153; `feature/sim-history` 5ed2ccdb0c; `feature/sim-invariants`
  3e4c33cc86; `feature/sim-schedule` 599b4cad10; `feature/sim-transport` 7bbbdee596;
  `feature/sim-workers` 5ae7934d9b; `feature/stream-connector` 2d18c61740; `feature/table-at-join`
  5ab78cb56f; `feature/telemetry-empty-bytes` 5591293232; `feature/tools-option` 75ad622ca1;
  `feature/valueless-prepare` e37e9ddf8c; `feature/version-0.5.4` 43e158811a; `feature/version-0.5.5`
  84f58e8c76; `feature/worker-pool` d29358788f; `fix/ca-algorithm-0.12` e9b7b0e2e6;
  `fix/connectivity-settings-0.13` 21835ebb1d; `fix/exchange-serial-0.14` f77e511320;
  `fix/pool-evict-0.12` dde489f619; `fix/stream-order-0.12` 0e6630d2d0; `fix/unrecorded-threads`
  6910338e61; `release/0.8.4` 88e2a296ee; `release/0.8.5` db509ab291.
- Kept: main, develop, every tag, the branches in use, the three Dependabot branches with open pull requests,
  and 65 that are not ancestors (most landed by squash), whose list went to the coordinating session.

## 0.15.0 step 4, the congestion control's warning, 2026-12-10 (`feature/crypto-ports`)

- The warning went through a process-wide flag, so a punch that ran first used it up on a null sink
  and a second node never warned. `net::peer_socket_options(fd, options)` logs nothing and returns a
  `PeerSocketOutcome`; each Server and Client warns once for itself.
- Gate: build-4, release, 1602 tests ran, 1602 passed. `Server.EachWarnsOnceOfACongestionControlItCannotHave`
  and `Journal.EachClientWarnsOnceOfACongestionControlItCannotHave` fail with the flag made
  process-wide again (0 warnings where 1 is due).

## 0.15.0 step 4, the simulation's clocks, 2026-12-10 (`feature/crypto-ports`)

- Lir's finding: `sim::Time` and `NodeClock` returned 0 from `watch()`, so a `TimeWait` on them
  armed a real timer and the simulated world stepped past its point.
- `TimeSource::wake_at(at, moved)`, which defaults to `watch(moved)`; the simulation's clocks put
  an event in the world at that point. `World` gains `schedule`, which names its event, and
  `cancel`; `after` is unchanged.
- A simulated test that had passed over such a wait may change its timing: to be said in the
  release's repin notes.
- Gate: build-4, release, 1599 tests ran, 1599 passed. Five of the six new tests fail without the
  fix; the sixth, `SimClock.AWorldEndsWithWaitsOutstanding`, covers what the fix added.

## 0.15.0 step 4, the process environment, 2026-12-10 (`feature/crypto-ports`)

- Nothing but a root's `config::ProcessEnvironment` (`dannan/config/environment.h`) reads the
  process environment: the settings' reader, the node settings, a custody's credential directory
  and passphrase variable, `inherited_socket`, and the CAs of a TLS client and of the external IP
  lookup. `process_environment()` and its static are gone.
- `KeySource::passphrase_variable(environment, variable)` is the one reading of a passphrase
  variable, for the node settings, dannan-ca and dannan-custody.
- A connection that checks a chain and names no trust is refused; `ClientTrust()` is gone.
- Fixed: a `ClientTrust` naming a directory that is not there was made, though its contract
  refuses it.
- Test fix, its own commit: `Session.AFullLedgerPausesADataLaneRatherThanEndingIt` failed once in
  a full run. Both ends share one ledger, and it was too small for the request's queued copy
  beside the reply. With that copy held throughout, the old sizes fail every time; the new ones
  pass with it held.
- Gate: build-4, release, 1593 tests ran, 1593 passed. The change's eleven filters pass, and
  each fails with the old readings put back.

## 0.15.0 step 4, the root's Entropy, 2026-12-10 (`feature/crypto-ports`, 85fd271)

- Every random value a component draws comes from the `crypto::Entropy` its root gave it: the
  node's id and epoch, `TelemetryStore`'s boot id, `SealedCounters`' nonces, the paths' circuits,
  tokens and jitter, `RandomId` and the resolver's query ids.
- Fixed: `dns::Resolver` drew its query ids from a guessable generator (RFC 5452).
- `dns::Resolver` reads `/etc/resolv.conf` through the FileSystem given, and is not made without
  its ports. Loading a node id makes no directory.
- `use_nonces_for_test` is removed: a fake Entropy in the Suite does its work.
- Gate: build-4, release, 1583 tests ran, 1583 passed; the circuit's test was added after that run
  and passes on its own. Ten tests of the change pass with it and fail, each on its own
  assertion, with the draws put back on SystemEntropy.

## 0.15.0, the partition reading counts votes, 2026-12-08 (`feature/crypto-ports`, a4ef1b9)

From a private project's report (build-3 read minority for 5.5 hours with no split); the design and its
steps are `2026-12-08-partition-presence.md`.

- `membership::Partition` gains `reading` (whole, majority, minority, leaving), `voting`,
  `departed` and `draining`; `majority` stays, true for whole and majority.
- The agreed roster keeps each member's `Vote` (voting, leaving, stood_down) in DNNAGR02, which
  reads DNNAGR01 as every member voting. `drain(true)` gives up this node's vote first, then the
  `dannan.leaving` advert says so; a newer record without it, or a join, gives it back.
- `Node::stop()` gives up the vote and pushes the record, bounded by `NodeConfig::leave_notice`
  (1 s).
- `NodeConfig::silent_vote_timeout` (`cluster.silent_vote_timeout_ms`, 0 never), off by default.
- `Nodes::stand_down(node)`, API only beside `retire()`, refuses a reachable member and answers
  with evidence; the member votes again when seen to join.
- Fixed: the health step re-reads the roster on every pass, so a crash is read within dead_after
  and one telemetry interval (the membership pass had waited 30 s per dead peer).
- Fixed: `judge_clock` leaves departed members out, so a node alone among departed members
  issues (`SimClock.ANodeAloneAmongDepartedMembersIssues`, seen to fail without it).
- Docs: docs/guide/membership.md ("Votes", "Partitions"), docs/config.md, the CHANGELOG.
- Gate: build-4, release, 1574 tests ran, 1574 passed (225 s).
- Told: Lir and a private project, and on 2026-12-11 Lugh and Macha: the reading's new
  fields with `majority` kept, a member that left on purpose on no side, `stand_down`, the
  timeout and its cost, the clean stop's notice, the crash fix, DNNAGR02, and that a test of
  "minority after a peer stops" now reads whole.

## 0.15.0 step 4, the Ports commit, 2026-12-08 (`feature/crypto-ports`)

- `Ports` is `{time, wall, environment, files, log, crypto}`, built by the root;
  `Node(io, const Ports&, NodeConfig)`, and `NodeConfig` lost `time`, `wall` and `log`
  (`liveness_time` and `gate_time` stay as overrides). `http` is not in Ports (Decisions).
- `storage::PosixFileSystem` is a public class the root constructs; `posix_file_system()` and
  every `FileSystem&` default are gone. `storage::FaultingFileSystem` fails chosen operations under
  a path prefix with a chosen errno; `storage::Location` and `read_whole` carry the disk to
  durable_file, StateLock, NodeIdentity, SealedCounters, RevocationStore, KeyCustody, Membership,
  the agreed roster, Inbound, Telemetry, the HLC ceiling, the observation log, and the
  Supervisor's plugin listing (links count as what they name).
- `http::Requester` is the port, `http::Client` its adapter.
- `import_macha_state(files, state, options)`: a state file present but unreadable refuses the
  import, nothing changed (it was taken as absent).
- The tools, examples and README build their ports; tests build theirs with `test::RootPorts`.
- Supervisor.ADirectoryThatCannotBeListedIsWarnedOf runs as root on the decorator; 26 new tests
  (FaultingFileSystem's nine and the disk's error paths).
- A regression caught by the suite on the way: the observation log rotated whatever held its path
  (a directory, by its size); only a regular file rotates.
- Gate on build-1, -j2: 1550 ran, 1550 passed, none skipped (step 3's 1524 plus 26).

## 0.15.0 step 3, 2026-12-07: the TLS policy at both ends (`feature/crypto-ports`)

- `listen::TlsTuning` carries the Suite's `groups` and `signature_algorithms`, required; anything
  classical is under a named `crypto::Relaxation` in `ClassicalTls` (`groups`, `certificate`,
  `peer`, and the logger), checked when the context is built (`detail::apply_tuning`; a
  `StreamListener` throws at `start()`) and at every handshake at both ends (`admit_classical`,
  WARN per connection with the peer's address; `Stream::group()`). `allow_rsa` needs `peer` and the
  RSA signatures named in the tuning. ML-DSA comes first in `refuse_rsa`'s sigalgs.
- Found and closed: Dannan's own external IP lookup (`reach/external_ip.cpp`) took icanhazip's
  ECDSA chain unannounced. It now offers the Suite's groups alone, refuses a non-ML-KEM group, and
  takes a classical leaf under `reach.external_ip` (WARN per lookup;
  `cluster.tls.relaxations.reach.external_ip.refuse`). Its row is in the design's table.
- `supervise::add_relaxation_setting` and `relaxation_setting`: a program's
  `tls.relaxations.<name>.refuse`.
- Tests: `listen_tls_policy_test.cpp` (the post-quantum path, the ML-DSA PKI made with OpenSSL);
  `test/fixtures/tls_tuning.h`; listen_test keeps the kept ES256 PKI under test Relaxations; the
  settings cases in config_node_settings_test and supervise_node_program_test. Two expectations
  were corrected on the first run: OpenSSL names the classical group `x25519`, and the RSA-allowed
  connection needs RSA signatures in its tuning.
- Gate, build-4 (arm64, Release, -j2): 1524 ran, 1523 passed, 1 skipped (root). Dagda's suite is
  its own repository's. The new tests were written to the design and run once green; no separate
  red build was made of this feature step.

## 0.15.0 step 2, 2026-12-07: the two HTTP fixes owed from 0.14.1 (`feature/crypto-ports`)

- `http::Exchange` keeps its own head, client and scheme, taken in `headed()` on the strand, so
  they stay right after its answer while the connection serves the next request. `client()` and
  `scheme()` return references.
- A read whose `Expect: 100-continue` answer cannot be written calls `done(nullopt, why)` once; it
  was left waiting.
- New tests: `HttpServer.AFailedOneHundredContinueFailsTheReadOnce` and
  `HttpServer.AnExchangeKeepsItsOwnHeadAfterItsAnswer`.
- Gates, on build-4 at -j2:
  - red (the new tests on the last commit's code): the 100 Continue read timed out waiting
    (http_server_test.cpp:381), as it should;
  - the first green segfaulted in that test's teardown. The test held the MemoryLink past the
    server's io context, so the Pipe's strand outlived it (gdb). This was the test's defect, not
    the server's: it now holds the link weakly;
  - green: 1516 ran, 1515 passed, 1 skipped (root), no warnings.
- The same day: the coordinator's dependency audit. Every consumer's 0.15.0 ask is in the plan,
  and the external libraries match on Debian 13 (OpenSSL 3.5.10, Boost 1.92.0, yaml-cpp 0.8.0;
  sha1dc is vendored). Six corrections were made:
  - Ilmarinen, Manannan and Macha were told the es256 interim is over;
  - Ilmarinen was told the `steady_time_source()` overloads go in 0.15.0;
  - ClusterKey v2 was added to the CHANGELOG;
  - D11 now lists both of its parts;
  - the mislabelled step "G1: http::Client streaming" was folded into D6;
  - 0.16.0 is now the first minor after 0.15.0, and ssh is unnumbered.
  Macha was answered on its deploy: the restart-together steps, and both cluster ids changing.
  Lir's guarded publish was added to transact's customers, and its retire command was placed.
  Kvasir's four asks were placed in 0.16.0.

## 0.15.0 step (c5), 2026-12-07: the cluster id through the Suite's hash (`feature/crypto-ports`)

- `identity::cluster_id_of(ca, hash)` takes the first 16 bytes of the Suite's hash (SHA-384) of the
  CA's key, and refuses a digest shorter than 16 bytes. The handshake's `certificate_cluster` now
  calls it. `dannan-ca` printed a SHA-256 id that no handshake proved; it now prints the id the
  handshake proves. The maintainer chose this ("Suite's hash"); it is under Decisions.
- New test: `Certificate.TheClusterIdIsTheSuitesHashOfTheCasKey` (the short-digest case included).
  The two SHA-256 checks in `TheCaIsSelfSignedAndNamesTheCluster` went with the old API.
- Gates, on build-1 at -j2:
  - red (the new test on the old API): failed at the equality, as it should;
  - green: 1514 ran, 1513 passed, 1 skipped (root), no warnings.
- The same day: Lir relayed the maintainer's link-don't-copy order and rulings, and Dannan's audit
  was sent back to Lir (only sha1dc is copied in). The answers are under Decisions; the work comes
  after the mission. a private project, Aonbharr, Dagda and Macha were told what to install and when the
  sanitized packages come.

## 0.15.0 steps (c3) and (c4), and the interim's end, 2026-12-07 (`feature/crypto-ports`)

- **The interim's end** (01385f4): `dannan-ca`, `dannan-node`, `dannan-custody` and `dannan-bench`
  build the default `StandardSuite` (ML-DSA-65); node_test's `Io` takes no algorithm, its wrong-key
  case uses a key of the cluster's algorithm, and a peer's key is verified through the Suite's
  Verifier; custody_tool_test opens custody with the default suite. Gate on build-1 (-j2): 1510
  ran, 1508 passed, 1 skipped (root), 1 failed (that verify line, still on `identity::verify`);
  fixed in the same unpushed commit, then Node.* and CustodyTool.*: 94 of 94; no warnings.
- **(c3)**: `identity::free_of_rsa` accepts the pure ML-DSA and SLH-DSA keys and signatures
  (Certificate.PostQuantumCertificatesAreFreeOfRsa); `Certificate::fingerprint(hash)` is a
  `Digest48`, the Suite's SHA-384 over the DER, and a hash of another size is refused
  (Certificate.TheFingerprintIsTheSuitesDigestOfTheDer); `dannan-ca show` prints it so.
- **(c4)**: `dannan-custody upgrade` moves a DNNREV01 `identity/revocations` to
  `revocations.v1` before the custody changes, and says so on stderr; a DNNREV02 set stays
  (CustodyTool.UpgradeMovesAVersion1RevocationSetAside).
- Red on build-1, the new tests against the old code: both failed (free_of_rsa false on every
  post-quantum certificate; the set left in place). The fingerprint test does not compile on the
  old API. Green: 1513 ran, 1512 passed, 1 skipped (root), no warnings.
- Docs: CHANGELOG (DNNREV02, the fingerprint, free_of_rsa, the tools), docs/guide/nodes.md (the
  upgrade's revocation set).

## 0.15.0 step (c2), 2026-12-07: revocations in DNNREV02 (`feature/crypto-ports`)

- The revocation set is DNNREV02: its signatures run to `identity::max_revocation_signature`,
  32 KiB, room for every signer the ports offer (SLH-DSA-SHA2-256s signs in 29792 bytes; ML-DSA-65
  in 3309). DNNREV01 is not read (dannan/identity/certificate.{h,cpp}).
- Tests: new Revocation.TheSetIsVersionTwoAndHoldsEverySignerTheSuiteOffers;
  RevocationStore.KeepsTheCasOnlyAndPersists back on ML-DSA-65.
- Red on build-4 against the DNNREV01 codec: both failed (the magic, then "blob too large"; the
  store's "cannot be read: blob too large").
- Green on build-4, Release: dannan_tests 1510, 1509 passed and 1 skipped (root). No warnings.
- The code went into eb9616a, under the plan note "Record the resume": a `git commit -a` took the
  uncommitted (c2) files with the note. It was pushed before it was seen, and is not rewritten (no
  force push); the branch lands on develop as one squash commit. Commits name their files from now on.
- On the first green attempt ninja rebuilt nothing: `rsync -a` kept the sources' older times, so
  the red build's objects looked current. Sync to a Pi without keeping times.

## 0.15.0 step (c1), 2026-12-07: handshake v3 through the Suite (`feature/crypto-ports`)

- The wire is version 3 only (`min_wire_version` = `max_wire_version` = 3); a range without 3 is
  refused as it is built. `net::Credentials` carries the Suite (constructors from a ClusterKey or
  a CertificateCredential); `Established` keeps it for the frames. The handshake uses only the
  Suite: its Kem (X25519MLKEM768), Signer and Verifier (ML-DSA-65), Mac, Kdf ("dannan/keys/3"),
  Hash, Entropy and the frames' Aead. A hello offering another key exchange is refused; a Suite
  missing, or one whose Aead the frames cannot carry, is a logic_error. The node key is a shared
  PKCS#8 `Secret`; the handshake blob limit is 64 KiB. Certificates-only means no cluster key.
- Callers: node.cpp sets the Suite on its credentials; the handshake fuzzer holds a root-scope
  StandardSuite beside its registrations; the session, client, server and reach-paths tests build
  Credentials from their Io's Suite.
- Tests (net_channel_test.cpp, now a fixture owning a StandardSuite and a `Cluster` issuing
  ML-DSA-65 certificates): the v1/v2 version tests restated for version 3, not deleted; new:
  TheHandshakeAndFramesUseOnlyTheSuite, AnotherKeyExchangeIsRefused,
  ASuiteIsRequiredAndMustFitTheFrames, AnAckProvingByWhatTheClientCannotCheckIsRefused.
- Gate on build-4, Release, `-DDANNAN_BUILD_TESTING=ON`: dannan_tests 1509, 1508 passed and 1
  skipped (root). No warnings, after a separate commit renamed a shadowing parameter in
  node_test.cpp left by (d2).
- Not done: a red run of the new tests against the v2 channel (they were written with the code).
  Still on es256 until (c2): node_test's certificates, the four tools and custody_tool_test.

## 2026-12-07: the laws pointer and the forge's stray HEAD

- The local CLAUDE.md cites Dannan's own `docs/principles-and-laws.md`, not Macha's, on the
  maintainer's direct word. It is not committed: the global gitignore ignores CLAUDE.md.
- The coordinating session deletes the forge's stray `refs/heads/HEAD` itself.

## 2026-12-07: the consumers told of (d1)

Dagda and Manannan were told directly; Ilmarinen and Macha through the coordinating session; Lugh
when the maintainer starts it; Lir, Kvasir, Louhi and Mimir are queued with the coordinating
session. They were told the new Node and run_node_program signatures, custody v2 and its upgrade,
and the re-seal of node-local keys (`derive_local_v1`).

## 0.15.0 step (2) (d2), 2026-12-07: dannan-ca and revocations through the ports

- `dannan-ca` makes, issues and revokes through `suite.certificates` with `suite.identity`; its
  serials come from `suite.entropy` (tools/dannan_ca.cpp).
- `identity::RevocationStore(certificates, verifier, ca, path)` checks through the ports
  (dannan/identity/revocations.h). The node checks its own certificate and each revocation through
  `suite.certificates` and `suite.verifier` (dannan/node.cpp, IdentityNoun::revoke and the
  constructor).
- `Context::identity().derive_local_v1(label)` (dannan/context.h), through `crypto::Suite::kdf_v1`,
  which is HKDF-SHA256 in StandardSuite.
- Tests:
  - RevocationStore.KeepsTheCasOnlyAndPersists, now on the ports;
  - RevocationStore.RefusesARevocationSignedUnderTheVersion1Label, new;
  - the node certificate tests on a Suite-built CA;
  - TwoProcess: a node takes dannan-ca's revocation;
  - Node.OpensItsKeyCustody checks derive_local_v1.
- Gate on build-3, Release: 1505 ran, 1504 passed and 1 was skipped (root), up from 1504. The
  store test failed on ML-DSA-65 ("blob too large", DNNREV01's 512-byte cap). It runs on es256
  until DNNREV02 at (c). After that change, the 33 touched tests passed.

## 2026-12-07: the forge mirror

The maintainer's order (2026-12-06): every push also goes to git.tomcully.com. In dannan and
dannan-boost, the remote `forge` and a repo-local credential helper (scoped to
https://git.tomcully.com) read the token file, so the token is never stored in `.git/config`.
The first push sent every branch and tag, and develop, main and feature/crypto-ports match
origin. Pushing `refs/remotes/origin/*:refs/heads/*` with `^refs/remotes/origin/HEAD` still made
a branch named HEAD on the forge (git 2.56.1). It is left for the maintainer to delete, and
pushes from here now name their branches. Seven non-fast-forwards were left as they are, and
Ilmarinen was told:
- five feature branches, where the forge holds the local tip, which is ahead of origin;
- dependabot checkout-7, where three copies differ.

## 0.15.0 step (1), 2026-12-06: the crypto port interfaces and their OpenSSL adapters

- The ports, in 9b0e0bf.
- `identity::Digest48`, in 750924f.
- The OpenSSL adapters, in e8ae015 and ebd0223, checked against the NIST ACVP vectors in
  `dannan/test/fixtures/nist_acvp.h`.
- SHA-1 and HMAC-SHA1 for external formats, in 54be95c.
- `crypto::Relaxation`, `RelaxedVerifier` and the fakes, in 8007e84.
- Beside them: the `MemoryOwner` ranges for Dagda and Ilmarinen (94716fd), and Lir's Boost pin
  guard (07ff1f1).

The gate: the crypto tests passed 57/57. The suite on build-3 passed 1470, with one skipped
(the root-only test).


## 0.15.0 step (2) (d1), 2026-12-07: key custody v2 through the Suite

`crypto::openssl::StandardSuite` (`dannan/crypto/openssl/standard.h`): the stack's algorithms
written once (ML-DSA-65, X25519MLKEM768, AES-256-GCM, HKDF/HMAC/SHA-384, Argon2id), made by each
root and lent as a `crypto::Suite`. `Node(io, suite, config)` and `run_node_program(argc, argv,
suite, spec, host)` take it (breaking). `KeyCustody` v2 ("DNNKEY02"): every primitive the Suite's,
the node key a PKCS#8 of the Suite's identity algorithm checked at open, `public_key()`, `sign()`,
`derive(label)` and `derive(kdf, label)`. A v1 file is refused, saying to run `dannan-custody
upgrade`; `KeyCustody::upgrade` keeps the seal root, re-seals the counters (`SealedCounters::rekey`),
makes a new node key, and runs again after a crash. `identity::counters_label`. The v1 writer is a
fixture (`dannan/test/fixtures/custody_v1.h`). Docs: README, guide nodes and settings, overview,
CHANGELOG.
- Green on build-3, Release: 1504 ran, 1502 passed, 1 skipped (the root-only Supervisor test). The
  one failure of the first run, TwoProcess.AnOperatorCertifiesTwoNodesThatMeetOnCertificatesAlone,
  was dannan-node making ML-DSA keys the ES256 CA cannot certify yet: the tools stay on ES256 until
  (c) (ACTIVE.md); that test and the custody, counters and certificate groups then 48/48.

## 2026-12-07: identity::Certificate::alt_names (0.15.0, step 2b')

On Manannan's ask (its P0 step C.5, admin_certificate.cpp off OpenSSL), ruled by the maintainer:
`identity::Certificate::alt_names()` lists the DNS, IP and URI subjectAltNames in the certificate's
order, an address as text (dotted IPv4, RFC 5952 IPv6); other kinds and an address of neither 4
nor 16 octets are left out; matching stays the caller's. `AltName` moved into `identity`
(`crypto::AltName` is an alias) and gained `==`. Tests first: ACertificateListsItsAltNames and
AltNamesLeaveOutWhatIsNoNameToCover failed against the stub, then passed. Suite on build-1:
1494 ran, 1493 passed, 1 skipped (the root-only Supervisor test), no warnings.
## 0.15.0 step (2b), 2026-12-06: X.509 through the ports

`crypto::openssl::X509Certificates` (`dannan/crypto/openssl/adapters.h`, `adapters.cpp`): the
cluster CA, node certificates, self-signed server certificates and revocations, each signed by
the Signer the root passes, for all nine signatures the adapter makes (ML-DSA-44/65/87,
SLH-DSA-SHA2-128s/256s, Ed25519, Ed448, ES256, ES384). OpenSSL encodes the TBSCertificate with the
signer's algorithm set, the signer signs those bytes, and the certificate is written around them;
`X509_sign` is never called (design doc, `class Certificates`). Key identifiers by RFC 7093 method 1
(SHA-256, 160 bits), never OpenSSL's SHA-1; revocations signed under "dannan/revocation/2" in v1's
layout; `check_node` holds a cluster to one algorithm, the verifier's, for the CA's key and the
node's. Also pinned the v2 store keys the migrations move to (ClusterKeyTest.StoreKeysMoveToTheseV2Keys).
- Red on build-3 against stubs: 9 of the 10 CryptoOpensslCertificates tests failed (the tenth asserts
  a refusal); ClusterKeyTest 14/14.
- Green on build-3, Release: CryptoOpensslCertificates and ClusterKeyTest 24/24; the suite 1492
  tests, 1491 passed and 1 skipped (the root-only Supervisor test). No warnings.
- Independent witness: OpenSSL's own `X509_verify` accepts every certificate the adapter signs.
- Owed to the gate (5): coverage of the malformed-DER branches (`der_header`, `tbs_of`, an outer
  algorithm that differs from the TBS one), which no well-formed certificate reaches.

## 0.15.0 step (2a), 2026-12-06: the cluster key v2 (`feature/crypto-ports`)

`ClusterKey(Secret, shared_ptr<const Kdf>, ClusterKeyLabels)` with `master()`, `auth()`,
`cluster_id()` and `derive(label, size)`; `load_cluster_key(FileSystem&, path, Hash&, kdf, labels)`;
labels `cluster_key_v2` ("dannan/auth/2", "dannan/cluster-id/2") and Macha's `cluster_key_v1`. No
default constructor: `NodeConfig::key` is `std::optional<ClusterKey>`, read by the root's
`config::ClusterKeyReader`; `Identity::derive_key` throws `logic_error` on a node with no key.
Callers ported: node_settings, Node, NodeIdentity, the channel, both node roots, dannan-bench, the
handshake fuzzer (no function-static), the examples (settings included), README and
`docs/config.md`; tests through `dannan/test/fixtures/cluster_key.h`. Known answers computed apart
in Python (RFC 5869 by hand), including the stores' v1 keys (Dagda "macha/storage/v1" 5763...cb21,
Louhi "louhi/storage/v1" e8a7...7277), which carry over the restart only through v1.
Gate on build-2 (Release): dannan_tests 1478, 1477 passed and 1 skipped (root); the first
run's one failure, the settings example without a key reader, fixed and rerun.

Lir's zero-key questions answered and accepted (Decisions): no 0.14.x patch, no re-key step; a
hosted system takes the key by type in its constructor and only the root unwraps it. Dagda takes it
up when (2a) is pushed; Louhi's known-answer pin is owed (Lir records it).

## 0.14.1, 2026-12-06: an exchange released or called after its answer leaves the next request alone

Ilmarinen's report: `Exchange::~Exchange` posted `Connection::unanswered()`, which checked only the
connection's current state, so a late release of an answered exchange answered the next
keep-alive request 500, and a late call acted on the next request. The maintainer chose a patch
from main. Branch `fix/exchange-serial-0.14` off main (32a58dd): ef455c7 the tests, b5ecd00 the
fix, 16c9458 the release text. The ABI is 0.14.0's: the serial lives in the private Connection; one
constructor is added, `Server(..., status::ScopedLogger)`, for a WARN when an exchange is dropped
unanswered (Lir's ask).
- Red at ef455c7 on build-1, three runs out of three: 500 where 202 was expected, and the
  stale body "stale" answering the next request.
- Release build and suite of 16c9458 (build-1): HttpServer 25/25 three times; 1433 tests,
  1432 passed as root, and the one root skips (`Supervisor.ADirectoryThatCannotBeListedIsWarnedOf`)
  passed as nobody in a private mount namespace: 0 skipped. No warnings.
- Consumers checked for reads of a stale exchange's head, client or scheme: none (Ilmarinen,
  Manannan; Macha and Dagda don't use dannan::http).
- Tagged `0.14.1` (tag object 5c0e59f) on 2e06d07; main's run 47694038769 all green, the abi jobs
  included. The deb jobs, rerun after the tag (attempt 3), built 0.14.1 on both architectures;
  ten packages, signed and published by the maintainer; the live Packages files for amd64 and
  arm64 list all ten at 0.14.1 with the staged SHA-256s.
- Ilmarinen repinned at f0d34a2: 542 passed on build-4, the reproduction included; deployed.
- Waiting on the tag, then main's merge and its hosted CI.

## 0.14.0, 2026-12-03: the stack's Boost 1.92.0, and bulk transfers can no longer starve the control lane

A new minor, cut early for one fix (the maintainer's order, relayed by the coordinating session:
on a node of Ilmarinen's, a large fetch filling reassembly and dropping the control channel). The
maintainer chose the fix's shape ("backpressure + reserve") and a minor over a 0.13.x patch, since
the patch ABI gate fails on `MemoryOwner`'s new value. 0.14.0 is develop as it stood (the Boost
1.92.0 move, below) plus the fix, squashed onto develop as 623c11a. Atomic commit, check_openapi
and the SSH crypto move to the next minor. What shipped is in CHANGELOG.md, with "Adopting 0.14.0".

The fix: a data lane's frames are charged as `MemoryOwner::bulk_frame`, which never takes the
reassembly reserve; a fragment the ledger cannot hold pauses the session's reads
(`RetainedMemoryLedger::try_acquire_or_notify`, `MessageAssembler::reserve`, `Session::admit`)
instead of ending the session. Eight tests (four ledger, three assembler, one session). The proof:
with the reader's pause removed, `Session.AFullLedgerPausesADataLaneRatherThanEndingIt` failed 5 of
5 runs on build-3, and passed on the fix.

The gate, on the build cluster:
- Release build and suite of the fix (build-1): 1430 tests, 1429 passed, one skipped as root.
- Hosted CI on develop 623c11a, every job green: release, ASan and abi on both architectures, TSan,
  clang, check, package (both), coverage, docs, deb (both).
- A fresh clone of 623c11a on build-1: ASan and UBSan, 1430 tests, 1429 passed, one skipped
  as root, no reports (37 `__asan_` symbols in the library); TSan, the same counts, no reports (36
  `__tsan_` symbols).
- Fuzz (clang 19, libFuzzer): agree, dns, handshake, level0, records and zlib, 62 s each, all clean.
- Hosted CI on main 32a58dd (run 47194476357): every job green but release (arm64), which failed
  `SwappableSink.SwapsWhileOtherThreadsLogFreeNoSinkInUse`, the test's fault: it summed only the
  sinks it still held (the first and the last four), so writers that finished inside dropped
  sinks left a count of 0. The library and both deb jobs are unaffected; the tag stands, as at
  0.12.4. Develop carries the fix (ea0e0fb): every sink adds to one total, asserted exact (4 x
  2000). The packages for both architectures are from main's run, staged in `debs-0.14.0/ci/` and
  `../tomcully-apt/incoming/dannan/0.14.0/`; the coordinating session has their location.

## 0.13.1, 2026-12-02: settings for the rest of a node's connectivity (Macha's ask)

A patch, ABI 0.13.0's: seven `cluster.*` keys for NodeConfig's connectivity fields that had none,
each defaulting to the field's own (`cluster.upnp.enabled`, `.external_port`,
`.discovery_timeout_ms`, `.lease_seconds`; `cluster.connectivity_check.enabled`, `.timeout_ms`;
`cluster.external_ip.timeout_ms`). Macha asked (0.98.0 moves to `config::Reader`); the maintainer
said yes to a 0.13.1 patch in the session. Branch `fix/connectivity-settings-0.13` off main
(afd6aed, release 21835eb), merged to main as 69d6fdc and tagged `0.13.1`; main, the tag and the
branch pushed; squashed onto develop (a88645a). Gate: release build and suite on build-3, 1422
tests, 1421 passed, 1 skipped as root (one test added: `NodeSettings.ConnectivityIsSetAndBounded`,
and the registration count 77 to 84). Hosted CI on main (sanitizers, abidiff against 0.13.0) is
read when it ends; its packages are the ones to stage. Macha told the final names and defaults.

## The stack's Boost 1.92.0, 2026-12-02 (`feature/boost-1.92`, for 0.14.0)

- **dannan-boost**, a repository of its own (`../dannan-boost`, `tomdionysus/dannan-boost`,
  public): `dannan-boost1.92-dev` 1.92.0-1, all Boost headers and its CMake config under
  `/opt/dannan/boost-1.92.0`, from the tarball checked against Boost's SHA-256. Green on the
  cluster and in hosted CI on both architectures; tagged `1.92.0` on its main, all on the
  maintainer's word. The apt upload of its `build-deb/` package is his.
- **Dannan on it** (`feature/boost-1.92`, 66b375d, pushed): Boost pinned at 1.92.0 EXACT with
  `/opt/dannan/boost-1.92.0` as a hint, here and in the installed config;
  `libdannan-dev` depends on `dannan-boost1.92-dev`; `tools/ci.sh boost` installs it from the
  tag, and every CI job, CodeQL and `install-debs` run it first. No code change was needed: release
  build with warnings as errors and the suite on build-3 against 1.92.0, 1421 tests, 1420 passed,
  1 skipped as root (before 0.13.1's test was added). build-3 has the package installed (a board
  note said so). Not yet run: hosted CI on the branch (develop and main only), which runs when it
  lands.

## Moved here from ACTIVE at the 2026-12-02 rationalisation

The plan's narrative from 2026-11-24 to 2026-12-01, kept as it stood: the 0.12 and 0.13 order (all
shipped), the consumers' DNS answers, the documentation order (steps 1 to 5 done), and earlier
outcomes. The live parts (what is still open, the order from 0.14.0, the standing rulings) are
in ACTIVE.md.

### Earlier (2026-12-01, before the release gate)

**0.12.3 and 0.12.4 are released**; their debs are staged in incoming, and the apt upload is the
maintainer's. The no-RSA port, TimeWait's own strand and the config rework are on develop.

**The config rework landed** (the maintainer, 2026-12-01, on Manannan's plugin blocks):
`Settings::document()`, `Settings::node(key)`, `Setting::Kind::node`, yaml-cpp public, and
`supervise::add_program_settings` (Lugh's ask). Its gate found a real fault in the node-program
helper: a drain step's `done` posted to the io context, so a late or foreign-thread `done` touched
it as or after it was destroyed. `done` now counts under the drain's own lock (red under ASan 3 of 3
without the fix, green 3 of 3). Gate: release, ASan and TSan 1330.

**0.13.0 keeps its full plan** (the maintainer, 2026-12-01: section B, the HTTP core and the DNS
client all ship in it). **Section B of the audit landed** (feature/settable-values): every value
an option with its old default, most also a `cluster.*` setting (docs/config.md); the custody and
counter file names kept, with the reason in the audit. Release build and suite on the cluster:
1359. Next: the HTTP core, then the DNS client.

**Gates from 2026-12-01** (the maintainer's rules, CLAUDE-STYLE-2026.md under Tests): a branch or a
patch gets a release build and the suite on the cluster, its sanitizers on hosted CI; the full
local matrix runs once, for 0.13.0; no patch release until a downstream project needs one.

**Fixed on this branch, 2026-12-01:** a session closed as "peer closed" instead of "retired" when
the peer's close was read before this end's own retire write had completed
(`SessionOptions::on_written` holds the write in the test; red without the fix 3 of 3).

**Was open, found 2026-11-30:** `Session.RetiringAdmitsNothingNewAndClosesOnceDrained`
failed once on this branch (the acceptor closed "peer closed", not "retired"). Read of
net/session.cpp: the acceptor sends its retire notice while a request it holds is still
unanswered (settle() counts only its own calls, `_pending`, and its queue); the dialler, answered,
closes; the acceptor's read can see the EOF before the write completion that would close it as
retired, and `read_header` fails "peer closed". A second suspicion, that a retiring end closes
before answering a request its handler holds, is disproved (probe/session-retire, 9841b6a: 3 of 3
pass). What remains: once both ends have retired, the peer closes as our notice lands, and our read
can take the EOF before our write's completion settles us as retired. Likely fix: an EOF after both
retired closes "retired". Wants a deterministic test (the order of two handlers on one strand) and
the maintainer's word; present in 0.12.x as well.

### Earlier (2026-11-29, evening)

**The no-nanny audit** (`2026-11-29-nanny-audit.md`): section A, section C's zlib bound and
section D are on develop (b7bf556 and before). Next, the maintainer's answer: **all of section B
in 0.13.0**, in batches by directory, each value a setting with its current default, before the
HTTP core and the DNS client. Decoding stays lenient, percent-decoding included (the maintainer,
2026-11-29).

**Owed to consumers before they repin to 0.13.0** (the maintainer: tell them now): decoding is
lenient by default, so a token must pass `encoding::Strictness::canonical`, and a caller relying
on a malformed percent escape throwing passes `MalformedEscape::refuse`. Lugh told 2026-11-29.
**Louhi** (its tokens, padded base64url) and **Kvasir** (its credentials) have no live session:
the coordinating session relays when they are next up.

### Earlier (2026-11-24)

**0.12.1 is the last release** (2026-11-24, tag on main's merge 69f5b25): a patch on 0.12.0's ABI,
the call watchdog's fix. **0.12.0** (2026-11-24, tag on 5cce868) shipped item 1 below, four days
ahead of its target; its arm64 package build failed on the watchdog race, so 0.12.0 has x86-64
packages only and 0.12.1 has both. Both are staged for the apt repository (0.11.1 and earlier are
on it, checked against the live Packages files). Consumers move their pins from 0.11.1 or 0.12.0
to 0.12.1, which changes nothing else; Mimir pins 0.10.1 until its 0.2.0. AthenaSIP is a direct
consumer (the maintainer, 2026-11-23: a dagda:// datastore and a dannan:// event system, one
Dannan per node).

**Next:** the register layer (2) is on develop (2026-11-29; the CHANGELOG's Unreleased entry and
`2026-11-29-register-layer.md`), so atomic commit's code starts now (the maintainer's
reprioritisation, 2026-11-24, below), its design (`2026-11-29-atomic-commit.md`) going to Mimir and
Kvasir first; Lugh has read the facade, Mimir, Kvasir and Louhi have the interface through the
coordinator. Then Ilmarinen's zlib and SHA-1, the HTTP core, the DNS client and slow peers.

Shipped since the stack plan, so no longer to do: items 1, 6, 9, 12, 13, 15, 16, 17 (the fuzz
export, the stream carrier), 19, 28, 24's JSON half, the shared node settings under cluster.*, the
transfer-buffer pool, in-place AES-GCM, liveness_time, SteppedTime(poll) (0.10.2), the TSan
suppressions, Delivery::ordered (0.11.1).

**The order** (the coordinator's survey, 2026-11-23, of who waits on what; most-waited first,
then what the next one builds on). Each minor changes the ABI; within one, only additions.

1. **0.12.0, shipped 2026-11-24** (target was 2026-11-28; COMPLETED.md), with 0.12.1 after it:
   - Readiness and health (7): Lugh, Louhi, Macha, Kvasir, Dagda's store health; HTTP's health
     route and the node-program helper's drain build on it, so it goes first.
   - Keyed limits (10) and the Argon2id credential (11): Lugh, Mimir, Kvasir, Macha, Louhi's
     password sign-in. Small and independent.
   - The node-program helper (14): Lugh P8.1, Mimir, Kvasir, Louhi; over the node settings and 7.
   - The process runner (23): Louhi, Macha; from Louhi's command.h.
   - Small, riding with it: the notifying TimeSource (Dagda's TSan stalls); deferred requests
     bounded in bytes per peer (Macha); `WallClock::unix_us()` with a default of unix_ms() * 1000
     and a stepped wall clock in microseconds (Kvasir's NOW(6)); a `prepare(i, node)` hook in
     SimNodes::start before each node starts, so a hosted system registers its routes (Mimir,
     2026-11-23); the hybrid clock's ceiling written only for stamps issued (the approved 0.9.3
     fix, never shipped: `keep_ahead()` still follows the wall, hlc.cpp:159).
2. **0.13.0, target 2026-12-05** (with Manannan's four small asks, 2026-11-23, relayed by the
   coordinating session; Manannan's 0.5.0 waits on 0.13.0's HTTP server anyway, and depends on
   nothing it does not ask for here). **Next, before the HTTP core and the DNS client: the
   nanny-code audit's fixes** (the maintainer, 2026-11-29; `2026-11-29-nanny-audit.md`): every
   refusal and hard-coded policy that is not a protocol or safety invariant becomes a caller
   option with a permissive default; the UPnP response bound first. Also here: TimeWait's race
   (Dagda's TSan, 2026-11-29): cancel() posts a handler reading `_timer` while poll() writes it,
   both on the wait's executor, unguarded on a multi-threaded io context; TimeWait makes its own
   strand, and its header says cancel() is safe from any thread. Then the principles and laws
   in Dannan's own words (the maintainer, 2026-11-29, relayed by Ilmarinen: each project states
   them for itself, keeping the stack's numbering, rather than carrying Macha's verbatim):
   docs/principles-and-laws.md rewritten for a network layer, and CLAUDE.md pointing at it.
   **The register layer went first** (the maintainer's
   reprioritisation, 2026-11-24, from the coordinator's critical-path pass): it heads the longest
   chain in the group (the register layer, atomic commit in 0.14.0, Mimir's multi-key writes,
   AthenaSIP's Mimir scripts; Kvasir's cluster, its step 4, needs atomic commit too). Its shape
   fixed, atomic commit's design goes to Mimir and Kvasir at once, and atomic commit's code starts
   on its own branch the day the register layer is on develop, before 0.13.0 is tagged. The HTTP
   core follows within 0.13.0: it unblocks four dashboards and Manannan's API, none of which chain
   further. Then the DNS client, slow peers, Manannan's asks and the watchdog seam.
   - The register layer (2), first: Lugh P8.6, Mimir, Louhi, Kvasir. Its open points settled
     (the maintainer, 2026-11-29): a missed "something moved" notice is both reported and
     repaired, both in 0.13.0. Gaps by chaining per name (each notice carries the version it
     replaced; a per-slot sequence would serialise a slot's writes); per-slot anti-entropy, opt-in,
     for a lost notice on a name never changed again. The interface, for the consumers to read
     first: [`2026-11-29-register-layer.md`](2026-11-29-register-layer.md). The notice's inline payload is a node setting, default 4 KiB, ceiling 16 KiB;
     a larger value goes as its version only.
   - For Ilmarinen's git objects and packs (the maintainer, 2026-11-29), landed on develop early
     so its smart HTTP can serve packs on 0.13.0:
     - zlib (RFC 1950 and 1951), a thin wrapper over Debian's zlib1g (a new dependency, the
       maintainer's decision: one zlib for every project; zlib's types stay out of Dannan's
       headers, so only Build-Depends gains zlib1g-dev). Streaming inflate as a state machine
       into the caller's buffer only, never growing, reporting the input consumed when a stream
       ends (a pack concatenates streams with no length prefix); a maximum output per stream,
       refused past it (inflation bombs); streaming deflate with a level; a one-shot form for
       small objects; a fuzz target over inflate. Errors throw std::runtime_error naming the
       reason, never the data.
     - Sha1Hasher, incremental, as Sha256Hasher is, with SHA-1 collision detection: Stevens and
       Shumow's sha1collisiondetection (MIT, the code git ships), vendored unmodified under
       third_party/ and compiled into libdannan (the maintainer, 2026-11-29: vendored, not
       hand-written), refusing a digest whose input shows a collision attack; tested with the
       SHAttered pair. Plain SHA-1 over OpenSSL first, the detector after it.
   - Done on develop (2026-11-29): `KeyCustody::adopt`, custody under a root the source already
     holds (a loaded systemd credential's own bytes), so an install keeps its one credential and
     has nothing new to seal (Lugh's P8.1, whose keyring re-seals once under derive("lugh/keyring/1")).
   - Named-slot placement: a pure function filling N named slots (ns1 to ns4) from a candidate
     set, distinct nodes, each slot moving only when its own node leaves the set; recomputed on
     Nodes::watch.
   - A true-time interval for signing (RRSIG windows): the wall time with the bound the node's
     clock is held to, empty while the node is out of bounds.
   - Revocations watched: Identity gains a watch that tells each revocation applied here.
   - The external address per family: IPv4 and IPv6 each with when it was observed, beside the
     one external address PublicConnectivityStatus has now.
   - The HTTP core (24): Lir, Louhi, Kvasir and Mimir's dashboards, and Lugh; the health route
     behind 7. Ilmarinen's needs behind HAProxy (2026-11-29), to be designed in:
     - PROXY protocol v2 at the listener, so it serves every protocol on it (HTTP now, Lir's
       MQTT, 0.15.0's SSH): a listener setting naming the proxies' Prefixes; the header is read
       before the TLS handshake, accepted only from those peers and required from them, and
       anything else refused and counted. The connection's peer is then the real client, so the
       per-address bucket and forwarded_for() see it.
     - Trusted forwarded headers: forwarded_for() gains RFC 7239 Forwarded beside
       X-Forwarded-For, and X-Forwarded-Proto for the scheme, believed only when the TCP peer
       is a trusted proxy (a setting such as https.trusted_proxies, a list of Prefixes).
     - The health route reflects status::Readiness: 200 when ready, 503 otherwise, so a hosted
       system that marks itself not ready (a check set unhealthy, a plane not ready, a drain)
       leaves a load balancer's rotation.
     - Bodies streamed both ways, never buffered whole: a chunked request body read in pieces
       with backpressure, a response written as it is produced; per-route body limits, and
       per-route deadlines: a no-progress (idle) deadline, and a total deadline that may be off,
       so a slow but progressing clone or push is never cut off.
     - The HTTP and HTTPS client (in item 24 already) serves Ilmarinen's webhooks too, through
       the DNS client; its address filter is opt-in, refused prefixes the caller names, none by
       default (the maintainer, 2026-11-29: the stack runs on private networks).
   - A ClientOptions seam called after a call is handed to its session and before its watchdog
     arms, and the test 0.12.1's fix waited for: the clock moved exactly in that gap, the first
     notice still on time (a test that fails every run on 0.12.0's watchdog).
   - A DNS client (the maintainer, 2026-11-23), beside the HTTP client, which needs it: asynchronous
     on the caller's executor with a deadline (getaddrinfo blocks a thread), A, AAAA, SRV and TXT,
     its answers cached by TTL, servers from the system's resolv.conf or named, over UDP with TCP
     on truncation. It works with any DNS servers and never relies on Manannan. Every project on
     Dannan gets it, and Dannan's own name lookups move onto it: seeds named by host, the stream
     connector's dials, and the HTTP client. The shape goes to the consumers first. Their answers
     (2026-11-23):
     - Lir: none of its own; the connector's dials must look up within the dial's own deadline,
       and try a name's several A and AAAA answers within it, interleaved as RFC 8305 does, so a
       dead first address does not fail the attempt. resolv.conf's servers are enough.
     - Kvasir: a reverse lookup (PTR) and its forward confirmation, for MySQL's host-named
       accounts; a lookup that failed or timed out told apart from "no such name" (not_found
       against unavailable or timed_out), since MySQL then falls back to the address.
     - Louhi: A and AAAA with a deadline now (its CLI's HTTPS client); later, SRV and A against
       servers named per call (one VPC's), TTL honoured, waiting on the maintainer's design.
     - Macha: nothing; its libcurl does its own lookups.
     - Mimir: nothing direct; the connector (MIGRATE's target, a name a client typed) and the
       node's seeds and advertised address on the client, the lookup inside the connect's one
       timeout, A and AAAA tried as the connect tries addresses, and a name that does not resolve
       ending the connect at once with its reason.
     - AthenaSIP: moves its own resolver onto Dannan's once it covers NAPTR, so NAPTR joins the
       types (order, preference, flags, service, regexp, replacement), with SRV's priority, weight,
       port and target; empty told apart from failed; negative answers cached (RFC 2308); RFC
       5452's checks (a fresh port per query, a reply only from the server asked with the id
       sent). It keeps a query-by-name-and-type call, so its RFC 3263 locator moves over unchanged.
       Its resolver (athenasip/src/dns/: each server in turn twice round as resolv.conf(5) does,
       TCP on truncation, the wire format with a fuzz target) is read for what it does, not copied.
     - Lugh: nothing direct once Dannan's HTTPS client takes its issuer lookups (A and AAAA, each
       address tried in turn within the caller's deadline). For outbound posts to an app's host
       (back-channel logout), a filter that sees the addresses after resolution and before the
       dial. Superseded (the maintainer, 2026-11-29): no default-deny, since the stack runs on
       private networks; the filter is opt-in, refused prefixes a caller names, empty by default.
       Negative answers cached briefly (the SOA minimum, capped).
   - Slow peers (8): Lir, Dagda's joiner survey. It covers Lir's SUBACK hold, its L2 (asked
     again 2026-11-24; Answer::hold in 0.12.0 is not it): Channels::subscribe and the other
     advertise-with-deadline and bulk-publish calls take a per-peer bound beside the one deadline,
     a peer past it never waited for, and Pushed (and each call's evidence) names the slow peers
     apart from the failed ones. The bound used is the larger of the caller's per_peer and a
     multiple of that peer's measured latency, so a caller's floor holds and a far peer is not
     called slow for its distance. A slow peer is only not waited for: its push still goes
     out, and when it lands that peer holds the interest as any other does, so publishes reach
     the subscriber from then on (Lir, 2026-11-24, whose evidence rests on it; the signature goes
     to Lir before it is coded).
3. **The stack's Boost** (the maintainer's yes, 2026-11-24, on AthenaSIP's proposal; settled
   with Dagda): the stack moves past Debian 13's 1.83 to **1.92.0**, current and stable (released
   August 2026), pinned exactly. Dannan builds and packages it, as the base: Boost's headers only
   (Asio, Beast, MQTT5, and Boost.JSON's source, which libdannan compiles once), as a Debian
   package of the stack's own, installed beside Debian's libboost-dev under a prefix of its own
   with Boost's CMake config, in the tomcully.com apt repository; built from the release tarball
   checked against Boost's published SHA-256. libdannan-dev then depends on it rather than
   libboost-dev, DANNAN_BOOST_MINIMUM becomes 1.92.0, and CI and the Pis install it. Boost types
   are in Dannan's ABI, so it rides a minor: **0.14.0**, with atomic commit, so the stack repins
   once. Dagda follows on that Dannan (about a day and a gate), then AthenaSIP drops its vendored
   MQTT5. The package is built and staged before 0.14.0's work begins, so each project can try it.
4. **0.14.0, target mid-December:** the Boost move above, and atomic commit across replica sets (26): Kvasir step 3 and
   every multi-key write in Mimir. Its intents live in register values, so it needs 2. Its design
   (Mimir's proposal with Kvasir's corrections) goes to both as soon as the register layer's shape
   is fixed, and its code starts the day 2 is on develop, before 0.13.0 is tagged (the maintainer,
   2026-11-24); earlier than the plan's "after 3".
   Also in 0.14.0, as additions: the crypto an SSH server needs, as wrappers over OpenSSL
   (Ilmarinen, the maintainer's yes, 2026-11-29): ML-KEM-768 for the mlkem768x25519-sha256 hybrid
   key exchange, SHA-512 and HMAC-SHA-512, OpenSSH's chacha20-poly1305 (its two-key construction,
   not RFC 8439), and SSH key-format helpers (Ed25519, P-256 and RSA public keys and signatures
   to and from SSH's wire forms).
5. **0.15.0, about January: the SSH server listener** (Ilmarinen, the maintainer's yes,
   2026-11-29), generic, beside listen/ and the HTTP core: the transport (RFC 4253) and key
   exchange with rekeying, user authentication by public key decided by a callback into the
   hosted system (Dannan keeps no key list), and the connection protocol (channels, windows, exec
   requests, exit status); the carrier's limits and RateLimiter and Backoff for failed sign-ins.
   Ilmarinen keeps what is git's: keys to users, per-repository access, and upload-pack and
   receive-pack behind exec. No libssh (its own event loop breaks the executor rule). The
   interface goes to Ilmarinen to read against its design before any of it is written.
6. **Then:** selective channel interest (31: Lir), and the
   stack plan's third minor (3, 4, 5, 22). After those, the earlier list, unless a waiting
   project says one blocks it: DTLS and UDP for `dannan::listen`; the peer-witnessed high-water
   mark (it also covers the hybrid clock's restore without custody); loader promotion at the peer
   (its design to Macha first); and Kvasir's sync-free current read (needs its simulator run of
   crashes between the read's promise and a lower-ballot accept).

The split of the plan's second minor into 0.12.0 and 0.13.0 is the maintainer's ruling
(2026-11-23, through the coordinating session): sooner pins for the most-waited items, at one more
repin for each consumer.

**Documentation: a gate and a backfill** (the maintainer's ruling, 2026-11-23, through the
coordinating session). From 0.12.0 no release is tagged without documentation for everything it
adds or changes; in parallel the existing public API is backfilled, most used first. 0.12.0 may
slip about a day for it. The form: Doxygen comments on every public declaration (what it does,
parameters, return, errors and Outcome cases, threading, ownership and lifetime, deadlines),
rendered by a `docs` target (Doxygen a build tool only, never a library dependency), built in
hosted CI with warnings as errors so an undocumented public symbol fails it; Markdown concept
guides in docs/ with the why as well as the what; real programs under examples/, built in CI
and run as tests, quoted by the guides. No identifying data in any example. The order:
1. The machinery: docs/Doxyfile.in, `-DDANNAN_BUILD_DOCS=ON` and a `docs` target, `tools/ci.sh
   docs` and its CI job, examples/ with `-DDANNAN_BUILD_EXAMPLES=ON`, each example run by a test.
   The Doxygen input is the list of headers held to the gate, growing with the backfill, so the
   gate is whole for what it covers from the first day. Done, in 0.12.0.
2. 0.12.0's own additions, under the gate: readiness and health, RateLimiter and Backoff, the
   stored password, ProcessCommands, the node-program helper, TimeWait and TimeSource::watch,
   unix_us, Answer::hold and the per-peer share, placement's health, BufferPool's bound, and
   Delivery::ordered. Done, in 0.12.0.
3. The backfill, first part (target 2026-11-26, on track): node.h and NodeConfig, context.h
   (Outcome, Fault, Routes and Delivery are declared there), config, the node settings and
   docs/config.md, contract/completion.h, net/fanout.h, the clocks and TimeSource, BufferPool and
   the HLC are on the gate (docs/CMakeLists.txt), shipped in 0.12.0; net/routes.h joined it on 2026-11-24. Done.
4. The concept guides, with the first part: the model (nodes and identity, membership and the
   agreed roster, founding, the clocks, the delivery kinds, settings, faults and evidence). Done,
   in 0.12.0 (docs/guide/).
5. The examples, with the guides: founding a cluster of three, routes and message types, each
   delivery kind, a hosted system on Context, settings, deadlines and Outcome, the simulated
   nodes in a test. Done, in 0.12.0 (examples/, run by dannan_tests).
6. The rest of the public API, header by header, each joining the gate's input as it is done.

**Outcomes of earlier open items:**
- LevelZero.AChunkLostOnTheWayToTheFarEndEndsItWithinTheBound (hosted ASan, 0.10.2): found and
  fixed in 0.11.0. A circuit end's close sent while its session to the relay was gone was dropped;
  it now goes by CONTROL (CHANGELOG 0.11.0, "Fixed").
- `found()`'s deadline per slot (with its node gone, a founding's outcome took one deadline per
  window of 16 slots): the maintainer ruled one deadline for the whole founding (2026-11-23). It
  rides with 0.12.0: a test that a founding whose node is gone ends by its one deadline, then the
  change.
- Still open, unseen since: LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound
  (once, CI run 43900791401) and ChildProcess.ChildrenStartOnManyThreadsAtOnce's TSan hang (once,
  CI run 44116803795). Each is pinned before anything is changed; the process runner (23) replaces
  the fixture the second runs on.
- Two Dependabot pull requests (actions/checkout 4 to 7, codecov-action 5 to 7), held.

**Boost:** Dannan builds against Debian 13's Boost 1.83 (the floor, `DANNAN_BOOST_MINIMUM`), and its
packages are built with it. `dannan/json/json.h` is public and is Boost.JSON's own types: a consumer
uses the Boost headers Dannan was built with and links Boost.JSON's compiled part only from
libdannan, never its own copy (told to AthenaSIP, 2026-11-23).

**Dependencies:** read Boost's, OpenSSL's and yaml-cpp's newer releases against Dannan's code (the
maintainer, 2026-11-20); AthenaSIP's Boost 1.89 is the first case.

**Release mechanics learned 2026-11-16:**
- The `.deb`s CI builds before the tag exists come out versioned `<last>+gitN`. After pushing the tag, re-run
  `main`'s whole run (`gh run rerun <id>`; re-running a single deb job did not replace the arm64 artifact), then
  download that attempt's artifacts by id.
- A release's local gate is release, ASan and TSan on a Pi; the macOS gate only if the maintainer allows it.

**Standing, from the maintainer's rulings (2026-11-15):**
- Anything that can use agreement waits for it: no stack project builds its own consensus meanwhile.
- Lugh's TOTP, recovery codes and key rotation use agreement registers on 0.9.0 (relayed by Lugh).
- The `ack_level` names are standard: ephemeral, persisted, decided, replicated (relayed by Kvasir).
- The sim harness is built once, in Dannan (relayed by Kvasir).

**Where things are built and tested** (the maintainer, 2026-11-14: "STOP all builds on the Mac now. Use the RPi cluster only."):
- No builds or tests on the Mac without asking the maintainer first (2026-11-17, the macOS gate included). Editing, git, gh,
  reading CI logs and clang-format are fine. Before that ruling the macOS gate ran at each merge, and TSan on the
  Mac "IF AND ONLY IF bughunting" (2026-11-16).
- Every Pi boots a 4K-page 48-bit kernel, so ASan, UBSan and TSan run on all four (no clang on node-d). Node-d has
  4 GB: a sanitizer build there is -j1, after `free -m`.
- Hosted CI (`.github/workflows/ci.yml`) is the gate on Debian x86-64 and arm64 (release, clang, ASan, TSan,
  coverage, abi, deb, package), with `abi` against the minor's last tag. To run it on a feature branch, add a temporary commit putting the branch in
  `on.push.branches`, and drop it before the merge with `git rebase --onto X^ X`. Its logs come down with
  `curl` and `gh auth token` into `build/ci/` (`gh run view --log` waits for the whole run). CodeQL is a separate run
  on the same commit: don't take it for the tests.
- The Pi 5 cluster: node-a, -node-b, -node-c and -node-d, reached as `ssh root@<ip>`. Claim cores on the
  claim board first and release them when the job ends. Use nice 19 and a modest `-j`.
- node-one and node-two, which run Macha: anything on them, the cutover included, needs the maintainer's word.

**Release rules:**
- Tags need the maintainer's direct word.
- The version commit changes CMake, README, CHANGELOG, COMPLETED and ACTIVE, and `debian/control`'s library package
  when a minor starts.
- Within a minor the ABI is kept, and `tools/ci.sh abi` enforces it. An interface change waits for the next minor.

## 0.13.0, 2026-12-02: the register layer, an HTTP server and client, a DNS client, slow peers, and restrictions made the caller's

A new minor; the ABI changes (libdannan0.13). What shipped is in CHANGELOG.md, with "Adopting
0.13.0" for the consumers (decoding lenient by default). Landed on develop as squashes: section B,
the register layer (item 2), the HTTP server with PROXY v2 at the listener (item 24), the DNS
client, the revocation watch (Dagda's), Manannan's four asks, the principles in Dannan's words, the
HTTP client (dc2d5d8) and slow peers (36f19da, item 8, coded to `2026-12-01-slow-peers.md` with
the maintainer's word; Lir reviews it). Each change was run red then green on the build cluster.
The release branch adds comments only, answering Lir (PeerBound's slow send, d202523; the HTTP
server's stop and a client's close, f51303a), and one test fixture fix (c4a4a84, below).

The gate, fresh clones of d1e7788 on the build cluster:
- Hosted CI on d1e7788, every job green: release and ASan on both architectures, TSan, clang,
  package, coverage, abi, deb (both), docs.
- Fuzz: agree, dns, handshake, level0, records and zlib, 61 s each, all clean.
- ASan and UBSan: 1420 tests, 1419 passed, one skipped as root, no reports.
- TSan: the first run had one failure, `DnsResolver.AddressesComeInRfc8305OrderAndALiteralAnswersItself`,
  "bind: Address already in use". The fixture's fault: its fake DNS server bound UDP to an
  ephemeral port and then TCP to the same number, which another process on the shared Pi held for
  TCP. `bind_pair` now gives up a pair that does not bind whole (c4a4a84), proven by
  `DnsFakeServer.APortHeldForTcpIsPassedOver`, red with the retry cut to one attempt and green on
  the fix. The rerun with it: 1421 tests, 1420 passed, one skipped as root, no reports.
- Hosted CI on main (11bb405) and develop after the tag: every job green. The packages for both
  architectures are from main's run, staged in `debs-0.13.0/ci/`.
- install-debs in a clean debian:trixie container on the build cluster (arm64), built from the tag:
  libdannan0.13, libdannan-dev and libdannan0.13-dbgsym 0.13.0 installed.

## 0.12.4, 2026-12-01: a stream channel keeps its order when a replay and a new frame settle together

Hosted CI on 0.12.3 failed two tests the RSA work never touched. One was a real bug, older than
0.12.3: a stream channel settled its ready frames under the lock and posted them after it, so a
gap's replay (on the io thread) and a new frame (on the publisher's) settled together interleaved
their posts, and the subscriber saw 1, 2, 5, 3, 4. Fixed as the ordered channel already was: posted
under the lock. Proven by a test whose subscriber executor holds the replay's first post while
frame 5 is published from another thread: 1, 5, 2, 3, 4 on the 0.12.3 code three runs of three,
in order on the fix three of three. The other was the scheduler test's race (the 503 goes from
inside `Answer::hold`, before the handler counts it; seen on develop 2026-11-29 too): it waits
now. The maintainer chose a patch, 2026-11-30. Branch fix/stream-order-0.12 off 0.12.3, merged to
main as 290bab3, tagged 0.12.4.

The gate, fresh clones of 0e6630d on the build cluster:
- release: 1235 passed.
- ASan and UBSan: 1235 passed, no reports.
- TSan: 1235 passed, no reports.
- abidiff against 0.12.3: no change.
- Hosted CI on main: all green but the clang job, which could not compile the new test (an unused
  `operator!=` in its executor, -Wunneeded-internal-declaration under -Werror; C++20 writes it).
  The library and the packages are unaffected (GCC, both deb jobs green); the tag stands and develop
  carries the fix (cbea589 on the port). The packages are from its artifacts.

## 0.12.3, 2026-11-30: no RSA anywhere

The maintainer's RSA-2048 audit and ruling: RSA may have been broken, so the stack takes none,
cut tonight as a patch. The audit found the cluster wire, signatures, custody and key exchange
free of RSA, and one real hole: a node took a cluster CA of any key, though revocations verify
only as ES256 or Ed25519. Fixed with the rest: RS256 refuses everything; TLS at both ends takes
no RSA suite, handshake signature or certificate anywhere in the chain as built, its anchor
included; listener material is checked at load; the external IP comes from ipv4.icanhazip.com
(ECDSA to an ECDSA root; checkip.amazonaws.com is RSA end to end). Each fix's test fails on the
0.12.2 code and passes on the fix (the CA test separately; the four TLS and RS256 tests together).
Branch fix/ca-algorithm-0.12 off 0.12.2, merged to main as 07ca69f, tagged 0.12.3. Later the same
night the maintainer's rule allowed RSA only on a connection to an external system that forces it:
`ClientTls::allow_rsa` in 0.13.0, off by default (asked of the maintainer directly over a relayed
reading that would have made the refusal opt-in).

The gate, fresh clones on the build cluster:
- release (e9b7b0e): 1234 passed, one skipped as root.
- ASan and UBSan, TSan (e78810d; e9b7b0e changes only the external IP lookup, which no test
  reaches, run live instead and answered over an all-ECDSA chain): 1234 passed, one skipped, no
  reports each.
- abidiff against 0.12.2 (e9b7b0e): nothing changed or removed, three functions added. A first
  version wrapping Boost's host-name callback dropped its template instance from the library;
  the lookup keeps that callback and checks the verified chain after the handshake instead.
- Hosted CI on main, and the packages from its artifacts.

## 0.12.2, 2026-11-29: the transfer-buffer pool keeps a large block over small idle ones

A patch on 0.12.1's ABI, for Dagda 0.5.0's memory gate (the maintainer's word, 2026-11-29). At its
bound, BufferPool freed the buffer given back; with the joiner's pool full of idle 256 KiB frame
buffers, each 16 MiB extent was the one freed and glibc kept it. A buffer given back now displaces
smaller idle ones when they make room for it. Dagda's gate: 16 of 16 (4 to 8 of 16 before, on
0.11.1 as on 0.12.x: not a 0.12 regression, as Dagda first thought). Branch fix/pool-evict-0.12 off
0.12.1, merged to main as 00ac02a, tagged 0.12.2; develop carries it as 874ef7e.

The gate, fresh clones of dde489f on the build cluster:
- release: 1230 passed, one skipped as root.
- ASan and UBSan: 1230 passed, one skipped, no reports, the library instrumented.
- TSan: 1230 passed, one skipped, no reports, the library instrumented.
- abidiff against 0.12.1: no function or variable changed, removed or added (abigail-tools
  installed on one build machine for it; no build machine had it).
- Hosted CI on main, and the arm64 packages built from the tag on the build cluster.

## 0.12.1, 2026-11-24: a call's watchdog counts from the call, not from its arming

A patch; the ABI is 0.12.0's. 0.12.0's arm64 package build failed
Journal.ATypesOwnNoticeReplacesItsLanes: the watchdog armed after its call was handed to the
session and counted its first wait from the arm, so a stepped clock moved in that gap put the
first notice an interval late. It counts from the call's own last progress now, and a check
already due runs at once. A second suspected bug (the watchdog waiting on another clock than
idleness is measured on) was not one: the session measures on the liveness clock too. Proven by
construction (the maintainer's ruling); the deterministic test needs a ClientOptions seam and is
queued for 0.13.0. 0.12.0 has x86-64 packages only; 0.12.1 has both.

The gate, on f8a193c (the branch's f342a0f for the build cluster's runs):
- Hosted CI, every job green, abi against 0.12.0 and the arm64 deb included.
- ASan on the build cluster, a fresh clone: 1229 passed, one skipped as root.
- TSan on arm64, a fresh clone: 1229 passed, one skipped as root, no reports.

## 0.12.0, 2026-11-24: readiness and health, the node-program helper, limits, passwords, a process runner, and documentation

A new minor; the ABI changes (libdannan0.12). The first release under the documentation gate. What
shipped is in CHANGELOG.md. Each change was run red then green on the build cluster:
- Readiness and health (item 7), confirmed by Dagda, Louhi, Kvasir, Lugh and Macha; the gates
  check dropped (the class gates pace, never refuse).
- Keyed limits and the hard Backoff bound (item 10): red with the old Backoff, a flood evicting.
- The stored password (item 11); its tests found argon2id throwing on an empty password, fixed,
  red with the old argon2id.
- The process runner (item 23): red without the group kill at the leader's exit (a straggler held
  the run 30 s) and without closefrom (a held descriptor reached the child).
- The node-program helper (item 14), confirmed by the four; its drain-deadline test found the
  deadline's timer dropped by a step that never called done, fixed.
- found()'s one deadline: red, the old one answered after 4000 ms against its 1000.
- The idle hybrid clock: red, the old one wrote its ceiling 61 times in an idle minute.
- The notifying TimeSource and TimeWait; unix_us; SimNodes::prepare; Answer::hold and the
  per-peer share.
- The documentation gate: Doxygen with warnings as errors, shown to fail on an undocumented
  function; twenty headers under it (0.12.0's and the backfill's first part), seven concept
  guides, seven examples built and run with the tests.

The gate, on 417e167:
- Hosted CI, every job green: check, release (both), clang, ASan (both), TSan (x86-64), package
  (both), coverage, abi (the first 0.12 release), deb (both), docs.
- The ASan suite on the build cluster: 1229 passed, one skipped as root.
- TSan on arm64, a fresh clone on the build cluster: 1229 passed, one skipped as root, 36 __tsan_
  symbols, no reports.
- fuzz: four targets, 60 s each, two at a time, all clean.
- install-debs in a clean debian:trixie container: libdannan0.12 and libdannan-dev 0.12.0.

## 0.11.1, 2026-11-23: an ordered channel delivery; dropped payloads back to the pool

A patch; the ABI is 0.11.0's (abidiff: 0 removed, 0 changed, 0 added). What shipped is in
CHANGELOG.md. Each change was run red then green on the build cluster.
- Lir: `Delivery::ordered`, at most once and in order per origin, a late message dropped (MQTT
  5.0 ordered QoS 0). Red with the receiver treating it as notify: the late message delivered
  (1, 3, 4, 2, 5) and the simulation's deliveries out of order. `NetworkFaults::in_order` for a
  simulated session's order; off, every seed replays as before.
- Dagda's memory: every payload the outbound queue or a closed session drops goes back to the
  pool (Dagda's trace of 0.11.0: 16 MiB replies freed from OutboundQueue::push). Red with the old
  queue and session: none of six dropped payloads kept. Dagda's repair case, 20 rounds: glibc's
  holding beyond the pools from 232 MiB and rising to 57 MiB, level; with Dagda's repair window
  under the pool's bound, 24 MiB, flat. `BufferPool::bound()` and `floor()`, inline, for that.

The gate:
- Hosted CI on c8e3545, every job green, abi against 0.11.0 included.
- TSan on arm64 on the build cluster, on 59d313c (c8e3545 adds two inline getters and their
  test, run under TSan in hosted CI): 1151 tests, one skipped as root, no reports.
- fuzz: four targets, 60 s each, two at a time, all clean.
- install-debs in a clean debian:trixie container: libdannan0.11 and libdannan-dev 0.11.1.

## 0.11.0, 2026-11-23: transfer buffers, node settings, streams, JSON and the clock rules

A new minor; the ABI changes (libdannan0.11). What shipped is in CHANGELOG.md. Each fix and
addition was proven by a test that failed without it and passes with it, run red then green
on the build cluster; where a test cannot fail without its change it is named a guard.
- Relay and level 0: an end's close goes by CONTROL without its carrier (the far-end chunk-loss
  failure on main); a crossed punch is tried again (proven by punch_target_hook; its cause, a
  punch port given to another in the gap, caught by strace in hosted CI); one dial to a peer by
  id or address; the session-loss tests keep a cut session cut.
- Dagda's memory: exact-size reassembly; in-place AES-GCM; the transfer-buffer pool, with frames
  of 16 KiB and up opened into buffers of the largest frame. Dagda's repair case, 20 rounds:
  glibc's holding beyond the pools went from 402-621 MiB to 116-132 MiB, levelled, with
  MALLOC_ARENA_MAX=4 (Macha's live setting); what is left is free space inside the per-thread
  heaps, bounded by their number. Whether that is acceptable is with the maintainer.
- Lir: the stream carrier, JSON, the shared node settings under cluster.*.
- The agreed API, the TSan suppressions installed, liveness_time.

The gate ran once, on 25e5c46:
- Hosted CI on 25e5c46, every job green: check, release (x86-64, arm64), clang, ASan (both),
  TSan (x86-64), package (both), coverage, abi (no earlier 0.11 release), deb (both).
- TSan on arm64 on the build cluster: 1148 tests, one skipped as root, 36 __tsan_ symbols, no
  reports.
- fuzz: four targets, 60 s each, two at a time, all clean.
- install-debs in a clean debian:trixie container: libdannan0.11 and libdannan-dev 0.11.0.

Run on the build cluster; the logs are kept locally, outside the repository.

## 0.10.2, 2026-11-21: a request whose reply throws leaves nothing held; SteppedTime takes a poll

A patch; the ABI is 0.10.1's (abidiff against 0.10.1 reports nothing). What shipped is in
CHANGELOG.md.
- The scheduler's marks are cleared however a run ends. The case was found while chasing Dagda's
  stalls, which were not this.
- `test::SteppedTime(poll)`. Dagda's test (3) showed it: at 250 ms its stress case passed 20 of 20;
  at 5 ms every pinned run stalled.

The gate ran once, on 911901d, the tree of the tag but for this record:
- The proof: Scheduler.AReplyThatThrowsLeavesThePeersOrderedFlowFree and ...BackgroundShareFree
  failed at 7ea3bf6, before the fix ("the peer's next ordered request was held"; "a background
  request was held"), and pass after. SteppedTime's test cannot compile without its constructor.
- check.
- release, clang, ASan, TSan and the deb build: 1056 tests each. ASan: 35 __asan_ symbols. TSan:
  36 __tsan_ symbols, no reports.
- package.
- abi against 0.10.1, in a clean container.
- fuzz: four targets, 60 s each, at once.
- install-debs in a clean container.

Run on the build cluster; the logs are kept locally, outside the repository.

## 0.10.1, 2026-11-20: a node's stop waits for a scheduled step; MemoryStore::each_held

A patch, with the ABI kept. What shipped is in CHANGELOG.md:
- the scheduled-step race hosted CI's TSan found in 0.10.0;
- Mimir's `each_held`;
- `install-debs` keeping the caller's `DEB_BUILD_OPTIONS`.

Main had been red since 0.10.0's TSan finding, which made this tier 1.

The gate ran once, on the final tree (f32ccf3) or a predecessor that differs only in docs, a comment
and the call-fault test's order.
- The proof: Node.AStopWaitsForAScheduledStepAlreadyRunning failed at f8f6061, before the fix,
  ("stop returned while a scheduled step was still running") and passes after.
- check.
- release, clang, ASan and the deb build: 1053 tests each. ASan: 35 __asan_ symbols in libdannan.
- TSan:
  - the first run passed 1052; Node.ACallFaultRefusesACallByPeerAndTypeBeforeTheWire failed;
  - the cause was the test's order: its address call raced the node's first connection;
  - fixed in f32ccf3;
  - the rerun passed 1053, with 36 __tsan_ symbols; that test passed 20 of 20 under TSan.
- package.
- abi against 0.10.0, in a clean container: 0 removed, 0 changed, each_held the one addition.
- fuzz: four targets, 60 s each, run at once.
- install-debs in a clean container with DEB_BUILD_OPTIONS=parallel=1: built at -j1.

Run on the build cluster; the logs are kept locally, outside the repository.

Found on the way, kept for later:
- fix/scheduler-marks: a request whose reply throws leaves its marks. Tests and fix are written,
  not yet gated.
- Dagda's PromptReplication stalls: most likely a frozen stepped clock's 5 ms polling starving a
  shared io_context, not a lost request (ACTIVE.md, 0.11.0).
- The stream carrier: its failing test and bus error were the test's own stopped io_context. Fixed
  on feature/stream-carrier (9e2a5b1); it ships in 0.11.0.

## 0.10.0, 2026-11-20: the Cluster Stack's first minor

What shipped is in CHANGELOG.md, with what a dependant can now delete or replace. The release
fixed these on the way:
- the history scrub collapsed two test addresses into one (26a512d);
- clang's -Wthread-safety refused the in-memory store's prepared() (ae209b0);
- test children inherited an ignored SIGINT (1a7e000);
- Mimir's two agreement lifetime faults: the leak, and the use-after-free into the freed node.

The gate, once each, on the final tree or its predecessor in test code only:
- check;
- release and clang, 1048 tests each on e3e2553;
- TSan, 1048, with libdannan carrying 36 __tsan_ symbols;
- ASan: 1047 of 1048 at d3141db. The one failure was the node test's own wrong expectation, since
  corrected; libdannan carries 35 __asan_ symbols;
- package; abi (the first of its minor, no base);
- fuzz: agree, handshake, level0 and records, 60 s each, all clean;
- the deb build with its tests, 1048;
- install-debs in a clean debian:trixie container, which installed libdannan0.10, libdannan-dev
  and the dbgsym package.

Proofs, each test failing first:
- Agreement.OneThatGoesWithRequestsWaitingOnItsStoreLetsGoOfThem: "the store is held past its
  Agreement".
- Agreement.AKeepCompletedAfterItsAgreementHasGoneReachesNothingOfTheOwners: 1 advert and 1 answer
  after the Agreement had gone, where 0 of each were expected.
- Node.AStoreCompletionAfterItsNodeIsDestroyedReachesNothingOfIt: ASan's heap-use-after-free in
  Membership::set_advert through Core::note, Mimir's stack, against the agreement as at 1bc1d63.

Run on the build cluster's four nodes. The logs are kept locally, outside the repository.
Moved to 0.11.0: the stream carrier and item 6.

## The Macha move to Dagda: Dannan's part, 2026-11-18 evening to 2026-11-19

No code changed; `develop` is at `3bb372c` and CI's last run, on `9e4bdce`, is green (44202755089).
- **The cluster wipe** (the coordinating session, 16:05Z 2026-11-18: all four Pis cleaned to bare OS). Nothing of
  Dannan's on them was unique: `/root/dannan-vlp` was a copied tree, not a checkout. Its build and test logs (99
  files, about 7 MB) were copied to `build/pi-logs-2026-11-18/<host>/` first. The Pis were rebuilt; Macha's tag
  builds of Dannan 0.5.3 and 0.9.2 are on node-a in `/home/dev/deps/`.
- **a private project asked** (for the maintainer) whether its deterministic parallel work could run distributed over Dannan. The answer:
  yes, through a separate adapter process that links Dannan, a private project's core keeping only GoogleTest and yaml-cpp.
  - Work units are route calls in the loader or speculative class, with large payloads on the DATA lane. A message
    may be up to 128 MiB, sent in frames of up to 4 MiB.
  - Long units (10 to 40 s) use `bind_deferred`, with a deadline and a `CallWatch` sized to the work.
  - Small units, such as the SAT obligations, are batched.
  - Adverts say what each node holds and offers (64 per node, values up to 1 KiB). `placement()` by input hash keeps
    each node's cache warm.
  - Dagda objects, content-addressed, hold the result cache. The 187 MB device database is chunked or staged once
    per node.
  - The job model, the barriers and the merge order are the adapter's; Dannan has no scheduler.
  - The adapter claims cores on the board before advertising them.
- **Macha asked whether a 0.5.3 node and a 0.9.2 node mix** for the cutover window: node-two on Macha 0.95.0 and
  Dannan 0.9.2, node-one on Macha 0.94.2 and Dannan 0.5.3.
  - **From code: yes, if node-two keeps the cluster key.**
    - The wire range (1..2), the frame, the codec, the message numbers and the record encoding are unchanged.
    - 0.9.2's new `admit` check refuses only a peer with a different agreement slot table; 0.5.3 publishes none.
    - Custody alone does not change the proof. A certificate with `--no-cluster-key` offers only version 2, which
      0.5.3 cannot speak.
    - 0.5.3 ignores a pushed record's payload on `members`, so a push from 0.9.2 reports node-one as missed until
      gossip carries the change.
    - 0.9.2 sends the `agree_*` types only to nodes advertising agreement.
  - **Replies are checked too.**
    - `FrameOpener::header` (`net/channel.cpp:428-441`) checks every inbound frame, replies included, against the
      receiver's table. `FrameSealer::seal` (`:399-403`) checks every outbound frame against the sender's.
    - Either refusal ends the session and fails every call on it. A reply rides its request's lane and class.
    - Of the five store types whose rules differ between Macha 0.94.2 and Dagda, the risk is 0.95.0 calling 0.94.2
      in a class that 0.94.2's narrower reply rules refuse. Macha took that into its runbook.
  - **Checked on node-a** (`build/mixed-version.sh`; logs in `build/mixed-version-2026-11-19/`). The tag builds of
    dannan-node ran on loopback with one cluster key, 60 s per case, echo every 2 s on both lanes.
    - 0.9.2 with custody and the key, 0.5.3 dialling it: one cluster, echo ok on both lanes both ways, 12 of 12
      status lines clean on each side.
    - The same with 0.9.2 dialling: the same.
    - 0.9.2 by certificate alone: never peers.
    - Not covered: telemetry contents, advert pushes, and Macha's and Dagda's own types. Macha's two-version smoke
      test, a gate in its runbook, covers those.
- **Moved here from ACTIVE at the 2026-11-19 rationalisation:**
  - The sources as of 2026-11-04. Macha 0.92.2 (`5776392`), protocol 23, layout v18, 785 cases. AthenaSIP
    `8d65593`, tag `0.12.0`, plugin `API_VERSION` 24. Macha's evaluation is
    `../macha/TODO/2026-11-04-dannan-dagda-port-evaluation.md`.
  - The first cutover's rulings (the maintainer, 2026-11-05), all settled:
    - A, deadlines: every call names one, with no default.
    - B, thread rows: the three loop threads are renamed `cluster-telemetry`, `cluster-maintenance` and
      `cluster-connectivity`.
    - C, DIAG lines: a thread CPU reporter per pool.
    - D, bounds: limits above Dannan's layer stay the hosted system's, and those in its layer are expressible in
      Dannan.
    - Disk limits are Dagda's, on Dannan's work-class generics.
    - The node-one read-only copy was allowed.
    - The Pi baselines are the Macha session's, at the maintainer's word.
  - Macha's own findings: the flaky `availability/test_a_disk_coming_back_...` on macOS and
    `maintenance_trace/test_trace_backend_offline_and_back`. Also the live-node suite counts at 0.91.2. All are
    Macha's.
  - "How to prove it" in its protocol-23 form. `dannan_interop_tests` against the pinned 0.91.2 export and the
    two-process test against the Macha binary went with wire v1 (2026-11-03 night); the laptop commands it gave are
    void since the maintainer's Pi-only ruling (2026-11-14, 2026-11-17).

## The Macha move to Dagda: Dannan's part, 2026-11-18

the maintainer: Macha, Dannan and Dagda work only on Macha's move to Dagda until ready for the cutover on node-one and
node-two. What Dannan settled with Macha Server and Dagda:
- **Version.** The cutover deploys Dannan 0.9.2, not 0.8.5 (Macha's decision). 0.8.5 has two defects: the ledger
  use-after-free (`sched::Lease`, fixed at `79dfa2e`) and a durable write's unsynced new directory (fixed at
  `ef3b212`). Dagda's `feature/macha-store-gaps` (`fbdd50a`) builds and gates on 0.9.2: on node-a 1148 ran, 1144
  passed, 3 skipped, and 1 failed, its version pin, since fixed.
- **Custody steps per dannan-custody(1).** One message said to `tee` the root to an offline copy, against the man
  page; it was corrected the same day. Macha's runbook is `../macha/TODO/2026-11-18-cutover-runbook.md`
  (`a9556c2`).
- **`dannan-import-macha` is a dry-run check on the live nodes.** Its formats are unchanged since 0.5.3. Its man page
  now says what each outcome means and that it may be run again.
- **Dagda's own directory-sync gap** (directories it makes before `durable_replace_file`) is Dagda's to fix.
- `docs/packaging.md`'s examples now name 0.9.
- **The macOS gate's setup, kept for when the maintainer allows one.**
  - Configure `build/macos` (the main checkout's `build/`, against `build/wt-feature`) with
    `-DBoost_ROOT=/opt/local/libexec/boost/1.88 -DOPENSSL_ROOT_DIR=/opt/local/libexec/openssl3
    "-DCMAKE_CXX_FLAGS=-I/Users/dev/devroot/dannan/build/ssl3-include --system-header-prefix=openssl/"`, Release,
    testing on, warnings as errors.
  - Build with `cmake --build build/macos -j 4 --target dannan_tests`, logging to `build/macos-build.log`; run
    `build/macos/dannan_tests`, logging to `build/macos-tests.log`.
  - Two tests skip there as Linux-only: `CustodyTool.InitTakesCustodyBackWhenTheRootCannotBeWritten` and
    `PeerSocket.ChoosesBbrWhereOffered`.

## Settled questions moved from ACTIVE, 2026-11-18

- The first commit is `2a923f5` on `main`; `develop` branched. `CLAUDE.md` stays uncommitted (the maintainer's global gitignore
  excludes it). the maintainer (2026-11-03): commit at each completed milestone without asking; no attribution lines, ever.
- the maintainer had the Macha session delete the morning's leftovers in `../macha`: the goldens branch, the two-process
  script, the 0.91.2 worktree and its runs.
- GoogleTest 1.18.0 from MacPorts (`gtest`).
- The repository copies are the masters (2026-11-04).
- Core message types are Dannan's; the rest are the user's (the maintainer, 2026-11-03).
- Step 10, 2026-11-04: a node is revoked at once by a CA-signed revocation, gossiped and enforced at every v2
  handshake. The Context stays callback style (Lugh decided).
- the maintainer, 2026-11-04: the Macha port "not yet" until Dagda's heads and leases were tagged. That is superseded by the
  2026-11-18 order above. `origin` holds main, develop and the tags; each push needs his ask.
- Step 3's parts 1 to 5, the file system, the hybrid clock and the per-call record copies all landed for 0.9.0 (the
  entries below). Part 6, `SimDisk`, is the simulated disk, and waits only on Dagda's paths moving onto it.

**0.9.1 is released** (`main` and tag at `7206e53`, at the maintainer's word; main's CI run 44184976022 green). The `.deb`s
are staged in `../tomcully-apt/incoming/dannan/0.9.1/` and checked on node-a (shlibs `libdannan0.9 (>= 0.9.1)`).
Lir's SUBACK probe on 0.9.1: 20/20 at every delay, no misses.

**0.9.2 is released** (`main` and tag at `36d6ded`, at the maintainer's word, 2026-11-17, with a macOS gate as his exception:
941 tests, 939 passed, 2 skipped; main's CI run 44198359185 green). The `.deb`s are staged in
`../tomcully-apt/incoming/dannan/0.9.2/` and checked on node-b (shlibs `libdannan0.9 (>= 0.9.2)`). Lir on 0.9.2:
361 of 361, SlowGossipClusterTest 20 of 20 (6 of 30 failed on 0.9.1).

**For 0.9.2: an advert set before a peer was met** (Lir's finding on 0.9.1). A push reaches only the peers known
when made; the bootstrap peer kept the handshake's older record until its own next exchange. A node now pushes its
current record to each peer met directly for the first time. The simulated transport sent the current record with
every call and could not show it; each route now keeps its first record, as a session does.
`SimNodes.AnAdvertSetBeforeAPeerIsMetReachesItAtFirstContact` failed on all four seeds before the fix. Node-a:
942 tests, 941 passed, 1 skipped.

**For 0.9.1: an advert change tied a snapshot's stamp** (Lir's finding on 0.9.0, 2026-11-17). Gossip replies and
handshakes stamp the record with the wall's millisecond, unrecorded; `set_advert`/`clear_advert` took
max(wall, last + 1), so a change in the millisecond of an earlier snapshot tied its stamp with new content and
peers holding the snapshot refused it: pushes missed as "the peer holds an older record", messages after SUBACK
lost. Now max(wall + 1, last + 1) (`membership.cpp`, no ABI change). Proved by
`Membership.AnAdvertChangedInTheMillisecondOfASnapshotIsNewerThanIt` (failed at …005 against …005 before). Node-b:
941 tests, 940 passed, 1 skipped.

**0.9.0 is released** (`main` and tag at `59b7abc`, pushed at the maintainer's word, 2026-11-17; main's CI run 44158672535
green on every job). The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.9.0/` and checked: SONAME
`libdannan.so.0.9`, shlibs `libdannan0.9 (>= 0.9.0)`, `libdannan-dev` with the clock, storage and sim headers and
`libdannan_sim_checkers.a`, for the maintainer to publish.

## 0.9.0's release preparation, 2026-11-17 evening

- Scope from the sessions (the maintainer: "Find out what the other sessions actually need and that's your
  scope"): Dagda, Mimir, Kvasir, Lir, Lugh and Macha Server need none of DTLS/UDP, the
  peer-witnessed high-water mark, atomic commit, loader promotion or the fuzz export in 0.9.0;
  all move to 0.10.0.
- Mimir's gap closed: `dannan::sim_checkers` built and installed with the library, the package
  consumer linking it; shipped in `libdannan-dev` (develop's CI at `df4b2d8` failed both deb
  jobs on the uninstalled `.a`; fixed, branch CI run 44155212928 green).
- `CHANGELOG.md`'s 0.9.0 entry.
- Gates: node-b 940 tests, 939 passed, 1 skipped; the package step; macOS 939 tests, 937
  passed, 2 skipped (Linux-only).

## Step 5: the hybrid logical clock, 2026-11-17 (`feature/hlc`)

- `contract::HybridClock` (`fc0627d`): the stamp (48 bits of milliseconds, 16 of counter), its
  big-endian encoding, `now()` and `receive()` lock-free by one compare-and-swap, a stamp too far
  ahead not merged with its offset given, overflow moving the physical part, and the persisted
  ceiling: raised synchronously only past it, kept two seconds ahead by `keep_ahead()`, begun
  past at a restart.
- On the node: `Context::hlc()`, `NodeConfig::hlc_max_ahead`, the counts and per-peer offsets on
  `Diagnostics`, `keep_ahead()` on the roster step. The ceiling is the sealed counter
  `dannan/hlc` with custody, a durable file without (a gap in the design, filled; for the maintainer).
- The design's ten tests, on a stepped wall and a ceiling in memory, and two on the node (a
  restart with the wall set back; the counter with custody).
- Gate: node-b, 940 tests, 939 passed, 1 skipped (as root). The branch's CI run 44142585838
  green on every job.
- With it, step 6's first item: a peer's record shared per session (`CallOutcome::peer`, the
  inbound request callback and `RequestScheduler::Job` carry a `shared_ptr<const NodeRecord>`),
  Dagda's profile. Node-b: 940 tests, 939 passed, 1 skipped.

## Step 4: the file-system interface, 2026-11-17 (`feature/file-system`)

- `dannan::storage` (`5d414a9`): `FileSystem` and `File` as Dagda reviewed them, a `Result` whose
  error carries the errno's class, `or_throw()`, `list()` with type and size, `stat`,
  `sync_all`, `space`, `lock`; the POSIX implementation. Added: `link()` (for
  `durable_create_file`) and the class `busy` (a held lock).
- `durable_replace_file`, `durable_create_file` and `StateLock` go through it, POSIX by default,
  with their messages and exceptions as before.
- `test::sim::Disk`: per file a current and a durable image, per directory current and durable
  entries; a crash keeps what was synced and drops a name whose directory's entry was lost;
  syncs that fail (dropping dirty pages half the time), lie, or tear a file's growth to a
  prefix; a full disk; a power cut after any number of operations.
- One contract suite of 11 tests runs on POSIX and the simulated disk alike; 8 tests of the
  disk's crash behaviour; 4 of the durable writes on it, cut at every step.
- **Found and fixed** (`ef3b212`): a durable write that made its directories synced only the
  file's own, so a crash after it returned could lose a new directory and the file in it, as
  on a node's first start. Each directory made is now synced into its parent. Macha's own
  durable write may share the gap: for the Macha session to check.
- Gates: node-b, 928 tests, 927 passed, 1 skipped (as root). The branch's CI run 44136146315
  green on every job, ASan and TSan included. macOS: 927 tests, 925 passed, 2 skipped
  (Linux-only).

## The harness, step 3 part 5: the worker pool in the world, clients as actors, the transaction and convergence checkers, 2026-11-17 (`feature/sim-workers`)

- **The worker pool on the schedule** (`d49a105`, `d3d16cd`): `WorkerPoolConfig::schedule` runs
  each pick and each task as one event of an injected schedule, by class as the threads take
  them, the next turn booked while work waits or when a background class's rest ends; the run
  is shared with the threads, whose behaviour is unchanged. A node with
  `NodeConfig::schedule` puts its pool on it with no CPU charged (a real reading would make
  each run its own), and `SimNodes` fixes the gates' CPU likewise: a simulated node runs no
  worker threads.
- **Clients as actors** (`fixtures/sim/clients.h`): `Actors` steps each client in the world,
  a statement a step, so the world interleaves at statement granularity (Kvasir's review);
  `random_transaction` draws a workload from the seed.
- **The transaction checker** (`fixtures/sim/serializable.h`, in `dannan_sim_checkers`):
  Adya's dependency graph over list-append transactions, as Elle's are, so every edge is read
  off the history (each element names its writer; the longest read gives a key's version
  order). Read committed refuses G0 and G1 (a, b, c); snapshot also G-single; serializable any
  cycle; session or real-time order may join the graph (real time through barrier nodes, so the
  edges stay linear). Also refused: reads that disagree on a key's order, a transaction missing
  its own append, an element appended twice, an element no one appended. An unanswered
  transaction counts as committed only if something it appended was read.
  - 14 tests on hand-made histories, one per anomaly.
  - A store of each known level (serial, snapshot with first committer wins, read committed,
    dirty) run by four client actors: each keeps its own level on 40 seeds and breaks the one
    above on some. Every one of 356 histories (of 400) holding an observed write-skew pair is
    refused as G2.
  - Found on the way, in the test's own store: a read inserted its key into the transaction's
    write set, so first committer wins covered reads and the "snapshot" store was serializable;
    no write skew could occur. Caught because the level above never broke.
- **The convergence checker** (`fixtures/sim/convergence.h`, in `dannan_sim_checkers`):
  Mimir's ruling 4. Once quiet, every replica of a key holds the same value, holding every
  write whose loss the faults do not excuse (`durability.h`'s rules); the owner says what a
  value holds. 5 tests. The merge class run now ends with one quiet command: on 40 seeds every
  replica then agrees and holds every merge write and committed command, and on some they
  differed before it, so the check is not idle. Agreement converges replicas only through a
  command's accept; repair without one is the store's anti-entropy (`trie_diff`, the plan's),
  which this checker will judge when Dagda's store is in the world.
- **Found by CI, fixed before this merged** (`e5478b4`, `9b8860f`): the two-rosters run
  committed nothing on seed 5 in the release x86-64 job, and two runs in fifteen of one binary
  on node-b differed. A whole node drew its durability epoch, which seeds agreement's backoff,
  and telemetry's boot id from the operating system at each start. `NodeConfig::fresh_id` now
  gives them (empty: random, as before); `SimNodes` draws them from the seed. The replay test
  compared only the join time; `ASeedReplaysExactlyWithAgreementOverTheNodes` compares every
  operation's answer and time, and failed on all four seeds before the fix. Every seed's run
  changed with it, so the whole-node runs were rescanned: 40 seeds of each pass.
- Found in my own process: a file copied to a Pi with tar keeps its Mac edit time, and one
  shipped after a build can be older than objects built from it, so ninja kept a stale test
  object with the old `NodeConfig` beside a library with the new one (a segfault, and fifteen
  "clean" repeats that had each crashed). The copy now uses `tar -m`.
- Gates: node-b, 894 tests, 893 passed, 1 skipped (as root). Not a gate: TSan on node-c (CI's
  flags), a bug hunt for the TSan job's hang in CI run 44116803795: 894 tests, 893 passed, no
  reports. Sanitizers run locally only for a release or a named bug (the maintainer). The branch's CI run 44116803795: every job green; tsan x86-64
  hung once in `ChildProcess.ChildrenStartOnManyThreadsAtOnce` (open in `ACTIVE.md`) and passed
  on re-run. macOS at `eb2342c`: 893 tests, 891 passed, 2 skipped (Linux-only).

## The harness, step 3 part 4 completed: agreement over real membership, 2026-11-17 (`feature/sim-agreement-nodes`)

- `SimNodes::restart(i, Wipe)`: nothing lost, the store lost (the same node, a new epoch: the
  restart rule's case, Mimir's review), or a new identity; a `host` hook serves the hosted
  system after every start.
- Agreement over real membership: five nodes serve one space from their own stores, advertise its
  capability through real gossip, and increment a counter under faults with a restart keeping its
  store and one losing it (caught up before voting). Linearizable on 10 seeds.
- Two rosters naming different sets, from real membership: a 3 and 2 split, each side naming
  the genesis set and its own roster's set by turns. Linearizable on 10 seeds; neither a
  roster's set nor the minority commits.
- **Found and fixed** (`d8ec229`): a node's call deadline, booked on the schedule, ran after the
  node was stopped and destroyed, completing into its membership pass (use after free in a
  world that goes on). A stopped node now runs nothing it booked; `SimNodes` destroys a stopped
  node only once the world's ready handlers have run.
- **Found by develop's CI and the Mac, fixed before this merged:**
  - ASan: after a restart, a reply to the old node's call reached it through the new node's
    transport at the same index (`9f9aa84`: a reply goes to the transport that made the call).
  - TSan: a node's worker pool threads read its clock while the world moved it (the world's
    time is atomic until the worker pool is in the world, part 5).
  - LeakSanitizer's case: the catch-up retry held itself (`0af59a7`).
  - The split test failed on half of 60 seeds (one seed had hidden it; the Mac's libc++ ran
    another): it split the cluster before nodes had reached each other, and a peer known only
    through gossip was lost on its own side. The tests now settle first and run 10 seeds;
    `SimTransport` pings its routes each heartbeat as the real client does (`09d1f6d`).
- Gates: node-b, 871 tests, 870 passed, 1 skipped (as root); 40 seeds of each agreement run.
  The branch's CI run 44102424795 green on every job, ASan and TSan included. macOS at
  `45b46c7`: 870 tests, 868 passed, 2 skipped (Linux-only).
- Part 4 is complete. Next: part 5 (the transaction checker, the convergence checker, client
  actors, the worker pool in the world).

## The harness, step 3 part 4, piece 2b: whole nodes in the world, 2026-11-17 (`feature/sim-transport`)

- `net::Answer::to` (`81b5d6f`): an answer made outside the scheduler, for a transport that
  delivers requests itself.
- `net::Transport` (`817158e`): what the node asks of the network, from its own call sites (the
  seam note's table); `RealTransport` forwards to the client and server, no change in
  behaviour. The reach layer, probes, dial requests and the scheduler's wiring stay with the
  real client.
- `NodeConfig::transport` (`61e8e2c`): a node on the harness's transport builds no client,
  server or level 0 paths; a call's deadline goes through the schedule.
- `fixtures/sim/nodes.h` (`084c6d6`): `SimTransport`, `SimNetwork` (the faults, one-way blocks,
  partitions and a heal), `NodeClock` (offset and drift per node), `SimNodes` (restart keeping or
  wiping a node's state). Mimir's three asks are in it.
- **Found on the way:** a run of whole nodes did not replay. A node draws its id from the
  operating system, and ids order the rosters and every map keyed by them: the split test
  failed 4 runs in 6. The harness now writes each node's id from the seed (8 runs in 8 clean).
  The durability epoch is still the operating system's (it only breaks ties between ballots).
- Tests: `SimNodes.*` (four) and `Answer.MadeOutsideASchedulerIsGivenOnceAndRefusesWhenDropped`.
  Gate: node-c, 869 tests, 868 passed, 1 skipped (as root). Node-d rebooted twice and node-b
  went unreachable during the session (noted on the board).
- Next in part 4: agreement over real membership in the world, and the broken protocol "two
  rosters naming different sets" from real rosters.

## The harness, step 3 part 4, piece 2a: the node's loops on a schedule, 2026-11-17 (`feature/sim-schedule`)

The transport seam (`2026-11-17-sim-transport-seam.md`, reviewed by Mimir and Kvasir), its first
piece:
- Each of the node's four loops is now one step. A step that calls a peer (the members exchange
  and the revocations after it, the dial-back probe) goes on when the answer comes; on a thread,
  its continuations run on the loop's own context (`_membership_io`, `_connectivity_io`), so the
  order and the thread, Law 1's disk included, are as they were.
- `NodeConfig::schedule`: set, the node starts no loop threads; the schedule runs each step on
  the io context and books the next (membership a heartbeat after a pass ends, telemetry at its
  interval, the roster each second, connectivity when due, at least each heartbeat).
  `Time::after()` and the node's agreement waits go through it too (Kvasir's timers).
- Test: `Node.WithAScheduleItsLoopsAndTimersRunWhenTheScheduleRunsThem`. The 73 other Node tests
  pass unchanged on threads.
- Gate: node-d, 864 tests, 863 passed, 1 skipped (as root). Node-b stopped answering ssh at
  about 11:40Z (noted on the board).
- Next, piece 2b: `net::Transport` and the world's `SimTransport`, a `SimNode`, and Mimir's three
  asks (clock skew per node, restart keeping or wiping the store, partitions with a heal).

## The harness, step 3 part 3: durability per acknowledgement level, and a majority killed together, 2026-11-17 (`feature/sim-durability`)

- `fixtures/sim/durability.h`: `AckLevel` and `loss_excused`, each level's rule against the
  faults in the history. A decided write may be lost only if a majority stopped together, the
  killed nodes that had not synced since it numbering a majority. The window is conservative both
  ways: a kill counts from the write's invocation, a sync only from its answer.
- `Store::sync()`; `Invariants::excused_loss()`, which starts the invariants afresh after a loss
  the faults excuse.
- The simulation (`lasting`): five nodes under lost and duplicated messages and partitions, nodes
  crashing alone (catching up before they vote) and a majority killed together (voting at once
  on what each synced). The replicated run loses nothing; the decided run loses commits on some
  seeds, every one excused; in-memory stores taken for replicated are refused (seed 8).
- **Two faults found in `catch_up()`**, fixed (`1e33bc6`): it lowered a promise the restarted
  store had kept (a store that syncs later keeps its promises, and the read's ballot is above a
  majority of the others' only); and a catch-up whose read committed after its node had stopped
  installed over the restarted state.
- 4 new tests. Gate: node-b, 863 tests, 862 passed, 1 skipped (as root).

## Agreement reviewed against the CASPaxos paper, and its faults fixed, 2026-11-17 (`feature/attempt-timeout`)

the maintainer, after the stall: "watch that commit fail, it sounds more serious than you're giving it credit
for", then "read it and have a good think about it ... check the rest of the quorum design". The
review is `2026-11-17-agreement-review.md`; the paper is in `research/` (not committed).
- **A change was applied twice** (develop's runtime, 96 of 600 seeds), and with a reduction the
  guard was off. Each accepted state now carries its value's **ancestry** (at most 16 ballots,
  wire and store), so a retry tells whether its change is in: committed unchanged with the
  first result, applied, or `Outcome::unknown` unless the change is `repeatable`. Over 6000
  contended changes "could not tell" fell from 3141 to 347; none applied twice. A store may
  decline ancestry (Mimir).
- **A change of several names could be half taken.** `change()`, `change_deltas()` and
  `forget()` take one name until plan item 7's atomic commit (Mimir's ask); a read may name
  several.
- **One silent acceptor held a change to its deadline**: `agree::first_round`, 250 ms doubling.
- **`forget()` never purged**: an accept already taken is answered as taken.
- **A lost transfer left an acceptor refusing the set that won**: settle moves it; a pending
  refusal counts as one.
- **`catch_up` lost the floor**: it raises it to the read's ballot.
- The counter simulations' check is now exact (`check_counter`), cross-checked by the search.
- Reviewed by Kvasir and Mimir (both fit; both mark changes repeatable by their own marks);
  Lugh treats `unknown` as a refused code.
- Gate: node-b, 859 tests, 858 passed, 1 skipped (as root).

## The harness, step 3 part 2: agreement's invariants and the broken protocols, 2026-11-17 (merged at `e26f0cb`)

macOS gate at `e3230f9`: 846 tests, 844 passed, 2 skipped (Linux-only). Not pushed: hosted CI waits on the maintainer's word.


- `fixtures/sim/invariants.h` (header-only) checks every acceptor's state after every world step (`World::observer`):
  - one value per ballot for a name;
  - a chosen value (a majority of the set the acceptors record) advanced into every value accepted above it, by the
    owner's order;
  - `changed_at` ordered as the chosen ballots are;
  - no promise or accept below a promise held.
  A wipe is reported through `Cluster::on_wipe` and starts that acceptor afresh; a loss nobody reports is caught.
  `changed_at` is checked only between chosen ballots: one acceptor's token legitimately goes back when a strict read
  overwrites an unchosen accept.
- The counter simulations (faults, catch-up, one-node genesis grown to five) now run under the invariants, with no
  breach on any fixed seed.
- Every broken protocol in the design is refused, each with its seed printed (`[ refused  ]`):
  - an acceptor voting after losing its state;
  - a proposer skipping prepare;
  - an acceptor accepting below its promise (invariant 4, on the step);
  - a reducer rolling the base back;
  - a trusted lying sync;
  - two rosters naming different sets (no proof rule; the laggard rule lets the acceptors promise);
  - a merge-class reducer dropping a `replicated` merge write.
  The rogue proposers are built in the test on the real wire to the real acceptors. Agreement itself is unchanged.
- Mimir's merge class, positive case: with the union of every promiser's state, every command sees every merge write
  acknowledged before it began (Mimir's ruling 16), 300 seeds clean. The sim store needed a content digest as its
  merge-class summary: with only the length as the summary, a fetch by ballot and summary took one merged state for
  another of the same size. The fault was the fixture's, not agreement's.
- Seen, not pinned: one `change()` under 1-in-10 loss can fail to commit within 5 s of simulated time (the merge
  run's first write, seed 1, "not committed within the deadline"). `LargeValuesAndDeltasStayConsistentUnderFaults`
  already retries its first write for the same reason. Suspected: an attempt waits out a lost answer to the end of
  the call's deadline instead of retrying sooner. It is not a safety question; it is worth a look in step 3's later
  parts.
- 13 new tests (6 `Invariants.*`, 7 `Simulation.*`). Gate: node-b, 847 tests, 846 passed, 1 skipped (as root).

## Agreement completed, and the harness's history and checker, 2026-11-16 (develop)

The step-by-step notes, with every review and finding, are in `ACTIVE.md` as it stood at `2ed2653`; this is the
record.

**Value-less prepare and deltas** (`2026-11-15-agreement-design.md`), merged at `6686731`:
- Part 1, `c71eb20`: the store's summary (at most 64 bytes, the owner's) and the has-value bit; prepare's values
  flag; `load(..., values, ...)`; `keep()` leaves a state held but not carried as it is.
- Part 2, `acaab48`: `agree_fetch` (type 26, reply 114), 1 MiB pieces resumed by offset, from this node's acceptor
  first; the store's `value()`.
- Part 3, `5a09792`, and `0275e67`: Mimir's reduction on summaries. `Reduced{value, need}`, needs fetched by
  ballot and summary, past a `since` with the `past` flag.
- Part 4, `3d771a1`: deltas inside `keep()`, all or nothing (`Kept{kept, need_whole}`). The separate `apply()` the
  design first had could not be atomic; Mimir and Kvasir reviewed the change, and their contract points are in the
  design document.
- Part 5, `1c624d3`: a transfer value-less; the ballot-only form; every compact form carries its base's ballot and
  summary.
- Part 6, `c23086a`: `change_deltas()`, the value-less change (Mimir's and Kvasir's ask; the maintainer: "Include in 0.9.0").
  It never sees a whole value, has a decline, names need_whole acceptors, and makes a read with no accept. Its fast
  path keeps ballots and summaries.
- The store interface is final, accepted by Mimir and Kvasir. Kvasir needs no whole resend in pieces.
- Gate: node-d, 823 tests, 822 passed, 1 skipped (as root). Develop's CI run 43938400849 was green on every Linux
  job, ASan and TSan included.

**A node with another slot table is refused at join** (the maintainer: "Also refuse at join"), merged at `a521260`: the
`agree.table` advert on each record, and `Credentials::admit` at the handshake both ways. Gate: node-c, 825 tests,
824 passed, 1 skipped.

**CI and the macOS gate.** There is no hosted macOS runner (the maintainer). The hosted job was removed (`9f1bce2`); macOS is
built and tested on the maintainer's Mac at each merge to develop and before a release, against MacPorts `boost188`. First run at
`9f1bce2`: 824 tests, 822 passed, 2 skipped (Linux-only). Develop's CI run 43965857206 at `6dbec1d` was green on every
job.

**The harness's history and linearizability checker** (step 3, part 1), merged at `f917920`:
- `history.h`; and `dannan_sim_checkers`, a Wing-Gong search with Lowe's memo over groups of keys and owner models.
- Unanswered operations alike in keys and input are taken in invocation order, which keeps the search linear in
  them.
- `models.h`: a register and a counter.
- The agreement simulations' counter check runs on it, and still refuses the acceptor that votes after losing its
  state.
- Gate: node-b, 834 tests, 833 passed, 1 skipped.

**Lir's NodeRecord TSan reports** (0.8.3, 0.8.5): attributed by mechanism to the 0.8 ledger double free Lir
suppresses. `RetainedMemoryLedger::release` on a destroyed ledger is fixed on develop at `79dfa2e`. Lir's ASan run
confirmed the defect fires (1 in 30); the NodeRecord report itself was not reproduced. Lir waits for 0.9.0 (the maintainer).

## Releases and merges, 2026-11-16 (the maintainer: "cut 0.8.4 and tell everyone"; push word for all)

**0.8.5 is released** (`main` and tag at `de631cc`; main's CI run 43800265662 green on all 15 jobs, ABI kept).
- What it carries:
  - `listen::Backoff`, Lugh's sign-in back-off on injected time with its five tests (Kvasir's ask, stack rule 3; the maintainer
    chose a patch);
  - the fix for Louhi's finding: a node stopped while its io ran, destroyed after the io had stopped, hung in its
    client's and its server's second stop, each of which posted to the stopped io (`44109dd`, `36cd4a3`). Test:
    `Node.ANodeStoppedThenDestroyedAfterItsIoStopsDoesNotHang`. Node's contract now says to stop it while its io runs.
- Gate on node-c: release 755 ran, 754 passed, 1 skipped; TSan the same. The first run found the test still hanging
  in `Server::stop`; gdb named it.
- Kvasir, Lugh and Louhi move their pins to it.
- The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.5/` and checked (shlibs `libdannan0.8 (>= 0.8.5)`),
  from main's run 43800265662 re-run after the tag.

**0.8.4 is released** (`main` and tag at `52fd53c`; main's CI run 43793449409 green on all 15 jobs, ABI kept).
- What it carries:
  - the scheduler fix `0ce0b82`;
  - `NodeEvents::wait_for_change(..., std::stop_token)` (`fbcbb90`), for Macha;
  - `Stream::start_tls_unanswered(done)` (`383b6f5`), for Kvasir's MySQL. Test:
    `StreamListener.StartTlsUnansweredTakesAClientHelloRightBehindTheRequest`.
- Gate on node-c: release 749 ran, 748 passed, 1 skipped; TSan the same. ASan cannot start on the 39-bit kernels;
  hosted CI's ASan passed.
- The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.4/` and checked (shlibs `libdannan0.8 (>= 0.8.4)`),
  after re-running main's run once the tag existed.
- Everyone was told. Macha pins 0.8.4.

**Merged to develop:**
- `feature/agreement-reconfiguration` at `208c581` (its CI run 43786450604 green; the temporary CI-trigger commit was
  dropped first, and the remote branch deleted);
- `feature/advert-push` at `e78b66c`;
- `main` at 0.8.5 at `ed5111d`.

## Handoff, 2026-11-16: reconfiguration built, with a safety gap found and closed

- **A gap in the reviewed design, found in building it.**
  - What it was: an acceptor with no record admitted a request naming any set. So a transfer whose accept reached
    one node of the new set (and so did not commit) let a proposer that took the bitmap hint commit on unrecorded
    nodes, while the old set went on committing. That is two histories, with no stale proposer needed. Records were
    also per name, so a name never written in a moved slot had no record anywhere.
  - the maintainer chose the recommended fix: per-slot records; a transfer as a change to the whole slot; pending until a
    settle follows its commit; a plain change commits only with a settled record in its majority, or on the genesis
    set for a slot recorded nowhere; a proposer that meets an unfinished move finishes it.
  - Written into `2026-11-15-agreement-design.md` (`81dc063`). Mimir and Kvasir were told.
- **Built** on `feature/agreement-reconfiguration` (`2329b9f`):
  - The core: `on_settle`, `Attempt::transfer`, `Held` with the slot record and floor.
  - `agree_settle` (25, reply 113).
  - `Agreement::transfer()` and `found()`; the caller names the slot (Mimir's hash tags), and `slot_of` is the
    default.
  - The interface changes: `AcceptorStore::load(slot, names, every)` and `keep(slot, held)`; the table in
    `NodeConfig`. The empty-name reserve for the floor is gone, so a prepare may now name no register; the wire
    test's "no names is refused" check was changed to match, the only check changed.
- **Found by the simulator** (`Simulation.AOneNodeGenesisGrowsToFiveUnderFaults`, seed 13): a member of both sets
  that missed a transfer's accept and its settle refused the new set, and the attempt took that as proof its set was
  stale, so the slot stalled. Now a record of an older configuration is a laggard's: the acceptor promises and shows
  it, the proof rule decides, and the next accept brings it up to date
  (`Reconfiguration.ALaggardOfTheOldSetNeitherBlocksTheNewSetNorStaysBehind`).
- **New tests (9):**
  - `Reconfiguration.*` (8), among them the gap's own case, a change racing a transfer, a one-node genesis grown to
    five, settle reaching a node that missed the accept, and `slot_of`;
  - the simulator growing a one-node genesis to five under faults while stale clients follow the refusal's set (60
    seeds).
  - The node test now founds on A alone and grows to A and B by `transfer()`.
- **Gates:** suite on node-d 776 ran, 775 passed, 1 skipped (as root). Hosted CI not run: it was not running.
- `NodeEvents::wait_for_change(seen, timeout, stop_token)` for Macha Server: `fbcbb90`, merged to develop at
  `a5d12df` (767 ran, 766 passed, 1 skipped). For 0.8.4 if the maintainer wants one.
- Asks recorded in the plan: Kvasir's (and Mimir's) fuzz-harness export (item 8); Mimir's need for multi-slot commit
  (item 7).
- **Later the same session** (branch `feature/agreement-reconfiguration`, still unmerged):
  - `c524a28`: every agreement request carries the slot table's fingerprint, and an acceptor with another table
    refuses it (`Simulation.ANodeWithAnotherSlotTableIsRefused`); the slot advert `agree.slots/<space>` and
    `Agreement::hint()` (`Simulation.AMovedSlotIsFoundFromTheAdvertsAndTheRefusal`). 778 ran, 777 passed, 1 skipped.
  - `6c90f50`: the fast path, with reservations, and a retry adopting its own newest accept. Simulator seeds 30 and
    99 found the two flaws the design had. New tests: `FastPath.*` (4), `Agreement.ARetryAfterAPartialAccept...`,
    `Simulation.TheFastPathIsTakenUncontendedAndLeftWhenContended`. 784 ran, 783 passed, 1 skipped.
  - Lir's TSan report against 0.8.3 is recorded at the top of `ACTIVE.md`, read but not yet reproduced.
  - Develop's hosted CI came back green (43769767060, 15 of 15; the scheduler fix passed ASan in 43765614152).

## Handoff, 2026-11-15: agreement's lifecycle merged; reconfiguration ruled

- `forget()` and `catch_up()` for agreement, on `feature/agreement-lifecycle`, merged at `6f17bea`. CI first failed
  `ANodeThatLostItsStateCatchesUpBeforeItVotes` at seed 2 on every job: the fault schedule wiped three of five, and a
  majority wiped has nothing to catch up from, so the run rightly never committed again. That is a limit on
  availability, not on safety. The simulation now wipes only while those not yet caught up stay a minority
  (`5a92172`). Branch CI run 43763528634 was green except ASan x86-64, which found the next item.
- A scheduler race that shipped in 0.8: a deferred `Answer` sent its reply before giving back its `max_deferred`
  place and bytes, so a caller retrying at once could be refused "overloaded" (`Scheduler.AnAnswerDroppedUnanswered
  RefusesTheCall`, under ASan). Fixed on develop at `0ce0b82`, internal to `net/scheduler.cpp`. Develop's CI run
  43765614152 was pending at the clear. Whether it ships as 0.8.4 waits on the maintainer.
- Reconfiguration designed and ruled (`2026-11-15-agreement-design.md`):
  - The first draft's operator-declared root was withdrawn after Mimir's and Kvasir's reviews and the maintainer's question,
    "What went wrong?". The answer: Macha's writes merge, so differing rosters were harmless, while majority
    agreement needs an agreed set, and the draft reached for a conventional metadata root.
  - the maintainer ruled: "No root except at genesis. A root may start with only one node."
  - The design is a fixed slot table, each slot touched at founding, `transfer()` as a joint change, and a bitmap
    advert sized by the configured slot count (Mimir), the refusal's `serving` being the authority.
  - Kvasir's needs are stated as contract: map first, then touch; large values caught up beforehand; the fast path
    lost across a transfer; no forced transfer.
- Lir asked whether 0.7.0 and 0.8.3 nodes interoperate: they do. Nothing changed on the wire in membership, channels,
  the session, routes or the handshake, and the only net/ change is a test-only seam.

## ACTIVE.md's "Resume here", as it stood before the 2026-11-15 rationalisation

The release record for 0.7.0 to 0.8.3, the 0.8.0 batch (P3 to P7, node-local rollback) and the maintainer's rulings of
2026-11-14 and 2026-11-15, moved here verbatim:


**0.9 is open on `develop`** (CMake 0.9.0, `libdannan0.9`). In progress, first (the maintainer: half the stack waits on it):
agreement, merged at `dc9ede1`: the pure core (`agree/caspaxos.h`), the wire with a fuzz target, the runtime
(`agree/agreement.h`, an injectable Schedule), the node's wiring and `Context::agreement()`; Lir's lease
use-after-free fix. The simulation harness's first phase (the maintainer: within 0.9.0), merged at `2785ab6`:
`test/fixtures/sim/world.h` and `agreement.h`; five real nodes linearizable under lost, delayed, duplicated and one-way
messages and crash-restarts over 150 seeds; the broken protocol (voting after losing state) refused.
Next, in order: agreement's stores' catch-up and `forget()`; reconfiguration through a configuration register (until
then a name's replica set must be fixed for its life: two proposers naming disjoint majorities for a name nobody has
touched could both commit); the fast path, value-less prepare and deltas; the harness's membership, Routes, placement,
correlated kills and the history with faults and resolutions, then the checkers (`2026-11-15-simulation-harness.md`);
the file-system interface (`2026-11-15-file-system-interface.md`, with Dagda for review); the hybrid clock
(`2026-11-15-hlc-design.md`, reviewed); the datagram listener; the per-call record copies.

**0.8.3 is released** (`main` and tag at `00a3a12`, pushed at the maintainer's word, 2026-11-15; main's CI run 43757309649 green).
The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.3/` and checked (shlibs `libdannan0.8 (>= 0.8.3)`). Lir
runs on it with lir::client on the connector (351 passed on node-b); Mimir pins it.

**0.8.2 is released** (`main` and tag at `20771a6`, pushed at the maintainer's word, 2026-11-15; main's CI run 43737550419
green). The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.2/` and checked. Lir and Lugh run on it.

**0.8.1 is released** (`main` and tag at `53cc933`, pushed at the maintainer's word, 2026-11-15; main's CI run 43734647887 green).
The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.1/` and checked (shlibs `libdannan0.8 (>= 0.8.1)`).
Lir runs on it (337 passed on node-c, no code change); Lugh is moving.

**0.8.0 is released** (`main` at `6c240cc`, tag `0.8.0`, pushed at the maintainer's word, 2026-11-15). Main's CI run 43721335614
green on every job. The `.deb`s are staged in `../tomcully-apt/incoming/dannan/0.8.0/` and checked (SONAME
`libdannan.so.0.8`, shlibs `libdannan0.8 (>= 0.8.0)`, `dannan-custody` and its page in `dannan-tools`), for the maintainer to
publish. Dagda, Lir, Lugh and Macha were told; Dagda gated on the tag (1106 ran, 1103 passed), Lir runs on it.

the maintainer's rulings, 2026-11-15, directly:
- **0.8.3 (a patch): the stream connector**, `dannan::listen`'s outbound side, for Lir's client library, Lugh's
  publisher and `https.cpp`, and Mimir. Designed in `2026-11-15-p3-stream-connector.md`, reviewed by Lir and Lugh
  (both reviews taken in it); keeps 0.8's layout.
- **Anything that can use agreement waits for it** (the maintainer, 2026-11-15, directly: "consensus/agreement is a huge part
  of higher order behaviour"): no stack project builds its own consensus, lease-for-consensus or workaround in the
  meantime. So agreement leads 0.9.0's work. Told to Dagda, Lugh, Lir, Macha Server, Mimir, Kvasir and Louhi.
- **0.9.0: leaderless per-key agreement in Dannan** (Mimir's ruling 6, confirmed to Dannan directly): CASPaxos-shaped,
  a linearizable change to a named register over a caller-supplied replica set, majority commit, no leader, several
  registers of one set in one round; acceptor state behind a hosted system's interface, so Dannan stores nothing; new
  wire messages. Design first, reviewed by Mimir, Lugh and Dagda.
- **0.9.0: a hybrid logical clock in Dannan**, since Dagda will adopt it (the maintainer: in Dannan if another project would).
  Dagda's conditions are requirements: one clock per node shared by every hosted system; never backwards across a
  restart (a persisted high-water mark); a stated bound on a received stamp ahead of local wall time, refused or
  clamped and counted. Lir would adopt it too, if the maintainer reopens the 2026-11-04 retained-ordering decision (Lir's to ask).

For 0.9.0, an ABI change so not a patch (Dagda's after-profile of 0.8.2): every call still copies its peer's whole
record, adverts and all, in `Client::handlers_for`'s capture, `CallOutcome::peer` and `RequestScheduler::Job`;
carry a `shared_ptr<const NodeRecord>` or the id instead. Then 0.9.0: DTLS and plain UDP for `dannan::listen`; the peer-witnessed
high-water mark; and loader promotion at the peer (Dagda's ask, the maintainer: with the wire batch), a new message beside
promote_read_ahead and promote_foreground. The wire additions are designed and reviewed first.

**0.7.0 is released** (`main` at `6ce0349`, tag `0.7.0`, both pushed at the maintainer's word). Main's CI was green on every job. The
`.deb`s are in `../tomcully-apt/incoming/dannan/0.7.0/`; both library packages were checked: SONAME `libdannan.so.0.7`
and shlibs `libdannan0.7 (>= 0.7.0)`. the maintainer published them to the apt repository (2026-11-14). Dagda, Lir, Lugh and Macha Server were told. Lugh has 0.7.0 (P2 shows in its
Status with its P8.1). Lir is repinned with P2 wired in (`--minority degrade|refuse`), waiting on a Pi for its gate.

**0.8.0 is open**: the tree and the library's package say 0.8 (`e839322`). The approved batch, in order, each on its own
`feature/` branch, tests first, hosted CI, reviewed by the session that asked. the maintainer, 2026-11-14, to every session: no
test run is repeated without a flake or odd behaviour to justify it, and ASan and TSan are for releases (hosted CI's
jobs on push are the gate, not extra runs).
1. P6's remaining three, for Macha: **done** on `feature/owner-test-seam` and merged into `develop`. Macha reviewed
   it and every follow-up; all passed. CI run 43548808618 was green on every job. See `COMPLETED.md`.
2. P4, the class-aware worker pool with CPU pacing: **done**, merged into `develop` (see `COMPLETED.md`). Still to
   come, Macha's: its maintenance moves onto the node's gate, proved by its pacing cases
   (`test_repair_is_paced_not_stopped_while_higher_classes_stay_busy`, `maintenance_trace`), then the baseline run
   on the nodes. Also merged: Lugh's `DANNAN_BUILD_TOOLS` (`feature/tools-option`, CI green on every job).
3. P3, the shared public listener (`2026-11-14-p3-public-listener.md`): the stream side, `dannan::listen`, is
   **done**, merged into `develop` (see `COMPLETED.md`). DTLS and plain UDP associations are 0.9.0.
4. P5: small-message figures in `dannan-bench`, on the Pi cluster between two real machines. It covers notify fan-out,
   batched calls of 1 to 64 envelopes at 64 B to 1 KiB, msgs/s and p50/p99/p99.9, and the io thread count. Its stress
   case is the call path's ceiling, about 6,000 calls/s per peer pair, where calls are refused at
   `max_pending_replies` = 512 (`net/outbound.h:27`). Measure, then raise the cap, make it per class, or cheapen the
   per-call path. Dagda's bench reproduces it (`2026-11-13-stack-needs.md`, P5, has the build and the commands).
   Lir's target: PUBACK p99 under 50 ms at QoS 1 with k = 2.
   the maintainer, 2026-11-14: run it on the build cluster (node-a, node-b, node-c, node-d), claimed on the board; and
   0.8.0 waits for P5. **Done**, merged (see `COMPLETED.md`, `2026-11-14-p5-figures.md`): measured, the ceiling is
   CPU near 14,800 calls/s on one Pi, not the cap, which stays at 512. the maintainer: enough, cut 0.8.0.
5. Node-local rollback (the maintainer, 2026-11-14, ruled in Dagda's session on Dannan's proposal), for Dagda's and Lugh's
   node-local state:
   - 0.8.0, **done** and merged (see `COMPLETED.md`): the sealed per-label counter beside custody, on the Context's
     `Identity` (`counter`, `advance_counter`, `advance_counters`, `note_counter`), sealed under HKDF(seal root,
     "dannan/counter/1"). It refuses one directory restored alone, not a whole state restored together.
   - 0.9.0: the peer-witnessed high-water mark, the rollback defence. Each label's mark is gossiped, peers keep the
     highest they have seen of each node, and at open a node refuses a label below its peers' witness. A lone node
     has only its local counter, and the limit is stated. A wire addition, so its own design and review first.
the maintainer, 2026-11-14, answering directly: P4 and P3 as built on the notes' recommendations stand (all four P4 pieces in
0.8.0, the CPU rest by task CPU time; `dannan::listen`, TCP and TLS in 0.8.0, DTLS in 0.9.0); push the reviewed
branches for hosted CI.
P7, Alpine in CI: not now (the maintainer). The 0.6 and 0.7 work's detailed notes (each fix, each finding, each review) are in
`COMPLETED.md`, under "ACTIVE.md's history to 2026-11-14".

**Where things are built and tested** (the maintainer, 2026-11-14: "STOP all builds on the Mac now. Use the RPi cluster only."):
- Never build or run tests on the Mac. Editing, git, gh and reading CI logs are fine, and so is clang-format.
- Hosted CI (`.github/workflows/ci.yml`) is the gate: 15 jobs on Debian x86-64 and arm64 and macOS, with `abi`
  against the minor's last tag.
- To run CI on a feature branch, add a temporary commit putting the branch in `on.push.branches`. Drop it before the
  merge, with `git rebase --onto X^ X`.
- The shared Pi 5 cluster: node-a 192.0.2.11, node-b 192.0.2.12, node-c 192.0.2.13. Debian
  13 arm64, 16 GB, NVMe, `ssh root@<ip>`.
  - Nobody schedules them (the maintainer): claim a free one first, first come, first served, then release it the moment the
    job ends.
  - From the next session start, the maintainer's claim-board plugin gives `claims_list`, `claim_take` and `claim_release`, and
    blocks heavy ssh commands without a claim. Before it: post `stack/pis/<host>/claims/Dannan` on
    http://192.0.2.11:8183 (`../lir/deploy/pi-cluster/README.md`).
  - One heavy job per Pi, a modest `-j`, nice 19: the Pis brown out under two.
  - Lir's standing cluster uses ports 7537, 1983 and 8183 there.
  - node-one and node-two, which run Macha, still need the maintainer's word.

**Release rules unchanged:**
- Tags need the maintainer's direct word.
- The version commit changes CMake, README, CHANGELOG, COMPLETED and ACTIVE, and `debian/control`'s library package
  when a minor starts.
- Within a minor the ABI is kept, and `tools/ci.sh abi` enforces it. An interface change waits for the next minor.

## Handoff, 2026-11-15: 0.8.3 prepared

- The stream connector (the maintainer: a 0.8 patch), designed in `2026-11-15-p3-stream-connector.md` with Lir's and Lugh's
  reviews, merged at `1fd3ba6`; both reviews of the code taken on `feature/connector-review`, merged at `4eac5f7`:
  attempts counted once (connected when told), the time source by pointer, the system trust read at once (no lookup
  directory), a trailing dot checked and left out of the SNI. CI found on the way: an attempt freed untold when its
  resolver dropped the callback (the deadline now holds it); the trailing dot not stripped by OpenSSL's check (macOS);
  a sealed counters test that overwrote a random tag byte with a fixed one and so altered nothing one time in 256.
  CI run 43747026240 green on every job.
- RS256 verification, verify only (Lugh's P11, the maintainer's ruling; in 0.8.3 at the maintainer's word): `verify_rs256(n, e, message,
  signature)`, merged at `22bf306`, tested with generated keys (no Wycheproof file here, none written from memory).
  CI run 43747779212 green on every job. Lugh approved.
- Not in it, 0.9.0's (Lease's layout changes): Lir's TSan finding, a Lease released after its node's ledger was
  destroyed; fixed on `feature/agreement`. Lir suppresses that one race under TSan until 0.9.0.

## Handoff, 2026-11-15: 0.8.2 prepared; 0.8.1 released

0.8.1: tagged at the maintainer's word (`53cc933`), main's CI run 43734647887 green, `.deb`s staged and checked. Lir moved with
no code change (337 passed on node-c).

0.8.2 (the maintainer approved), on `feature/placement-copies`, merged at `bb69e51`:
- Dagda's measurement: one `Nodes::placement` call copied every record, its advert map with it, about five times. The
  node now narrows its one roster copy in place, and `by_capacity` ranks pointers (domains, the relay-only split, the
  fallbacks) and copies each record once, into the answer; the fallback sort hashes each node once. Same answers: a
  new check compares the node's placement with `by_capacity` over `with_advert(active())` for 16 keys and 1 to 3
  copies. Dagda reviewed (pointer lifetimes, salt check, order, erase_if) and measured on node-a, 200 files of
  64 KiB, three alternating rounds: the copies are gone from the profile, CPU per run unchanged within spread (median
  0.772 s before, 0.797 s after). No speed-up is claimed.
- Lugh's finding: with the chain loaded, OpenSSL's `use_private_key` refused a mismatched pair itself, so it read as
  "not a PEM private key". The key is now read apart and matched to the leaf, each failure told for what it is; and
  (Lugh's review) no passphrase is ever asked for, an encrypted key refused as one. The reload test asserts all three.
CI run 43735785471 green on every job, `abi` against 0.8.0 included. Lugh approved both key commits.

## Handoff, 2026-11-15: 0.8.1 prepared

Two findings from moving Lir's and Lugh's listeners onto `dannan::listen` 0.8.0; the maintainer approved a 0.8.1 patch. On
`feature/no-delay`, merged at `949d119`:
- Lir: no accepted socket had TCP_NODELAY, and Nagle behind the peer's delayed ACK cost an MQTT PUBACK about 40 ms
  against the 50 ms p99 target. Lir asked for a `ListenerConfig` field, which would change a struct's layout within the
  minor. Instead every accepted socket gets it in `served()`, and `Stream::set_no_delay`/`no_delay` (new members,
  additions) let a stream opt out.
- Lugh: `stop_accepting()` (so `stop()` and `~StreamListener`) waited without a bound on the acceptor's strand, and hung
  from a handler on a one-thread io context, after the io context stopped, and (Lugh's second review) on one that never
  ran. The hand-up is behind a gate kept in the `std::function` (found by `target<Gate>()`, so `ListenerShared`'s
  layout in an installed header is unchanged), and the accept loop's first step and `stop_accepting()` claim one state.
  Never ran or stopped: closed inline. On one of its threads: the close queued, not waited for. Otherwise: closed
  before returning, at most five seconds. Lir's review: the io context is found by the strand's type, not cast to; the
  stopped-then-restarted race is stated; `no_delay()` is on the stream's executor only.
- Lir's notes stated: where `stop_accepting()` may be called; under optional client certificates, check `verified`.
- The ABI check failed on one removed `std::promise<void>::~promise()`, a weak instance 0.8.0 emitted only because the
  old code destroyed a promise in line. the maintainer: leave the standard library's instances out
  (`tools/abi-suppressions.ini`); Dannan's own are judged as before.
Four tests: no-delay on and off; stop from a handler on a one-thread context; destroyed after the context stopped;
stopped at once on a context that never ran. Lir and Lugh approved. CI run 43732182583 green on every job, `abi`
against 0.8.0 included.

## Handoff, 2026-11-15: 0.8.0 prepared again, with the custody tool and the budget's wait

The approved batch is in: P6's three, P4, P3's stream side, `DANNAN_BUILD_TOOLS`, the sealed counters, and P5's
figures. the maintainer, 2026-11-14, directly: P5 is enough, cut 0.8.0. The first version commit (`99b2b61`) then waited: the maintainer held
the tag for Macha's custody tool, and put Dagda's waiting budget in 0.8.0 too; loader promotion is 0.9.0, with the wire
batch (the maintainer, 2026-11-15). The version commit changes CHANGELOG, README, ACTIVE and this file; CMake and `debian/control`
(`libdannan0.8`) said 0.8 from the minor's opening (`e839322`). The tag and the push of `main` wait on the maintainer's word.
Built and tested on hosted CI only. **Gate, develop's run 43677182126, green on every job: `dannan_tests` 735 on
Debian (deb x86-64), 734 passed and the one long-standing skip (`Supervisor.ADirectoryThatCannotBeListedIsWarnedOf`);
on macOS 734, 732 passed, the BBR skip and `CustodyTool.InitTakesCustodyBackWhenTheRootCannotBeWritten` (no
`/dev/full` there).**

On the way, two flakes in tests, neither in the library:
- `Session.ClosingFromAnotherThreadMidTransferIsSafe` failed on macOS: a fast echo answered the whole 2 MiB call before
  the close from another thread landed. The peer now holds each request unanswered (`1d7f867`); the test proves the
  close is safe mid-transfer, not the answer.
- `LevelZero.TwoNodesBehindNatMeetByAPunch` failed once under TSan (custody run 43674960447): the data lane's punched
  handshake ran past the client's real-clock `connect_timeout`. Passed on its one rerun. A finding, not fixed: the
  bound is tight for TSan's slowdown; if it recurs, give the level-zero cluster a longer connect timeout under
  sanitizers rather than rerun.

## Handoff, 2026-11-15: dannan-custody, for Macha's cutover

Macha's ask (the maintainer's ruling there: its nodes get key custody from a systemd credential, provisioned between a stop and
a start; dannan-node, which could do it, is the test bed's and not installed). On `feature/custody-tool`, merged at
`843fd9d`: `tools/dannan_custody.cpp`, installed with `docs/man/dannan-custody.1`.
- `init --state DIR --credential NAME`: `KeyCustody::create`, the new root printed once in hex and nothing else on
  stdout, the node id made with it (one there already kept).
- `show --state DIR --credential NAME [--credentials-dir DIR]`: opens custody as the unit will and prints
  `{"id","public_key"}`. Macha's review: it writes nothing, and refuses a directory with no node id before taking the
  lock, so a mistyped path gains nothing.
- Both refuse under `.dannan.lock` ("already in use"; an flock records no holder, so none is named, as dannan-node).
- The manual page says a root sealed without a TPM opens only on its host, and what an off-node backup must keep.
Six process tests (`dannan/test/custody_tool_test.cpp`). CI run 43674960447 green on every job after one TSan rerun
(the flake above).

Macha's review of the merge found that init could lose its root after `create()`, leaving custody nothing opens and
an init that will not run again. Fixed on `feature/custody-init-safe`, merged at `470869e`:
- the node id is made before the custody;
- the root's line is built in `SecureBytes` and written with write(2), retried on EINTR, SIGPIPE ignored;
- a failed write removes the custody just made, so init runs again.
Found on the way: with stdout closed, the next file opened takes fd 1, and the root would have been written into it in
clear with exit 0. A closed stdout is now refused before anything is opened. The manual page says to pipe the root
into `systemd-creds encrypt`, never to a file, and what to do if the encrypt fails after the root was written. Two
more tests: a closed stdout, and stdout on `/dev/full` (Linux only). CI run 43676476946 green on every job. Macha
approved.

## Handoff, 2026-11-15: the budget's wait, for Dagda's reads

Dagda's ask: its reads hold the reader's class of retained memory, as Macha's do on the ledger
(`distributed_store.cpp:1744`). On `feature/budget-acquire`, merged at `8794aae`: `Budget` gains `acquire(work, owner,
bytes, deadline, cancelled)`, `reserve(work, owner, bytes)`, `wake()` (the ledger re-checks a cancel flag only when
woken) and `stats()`. An owner below `hosted_first`, or a default deadline, is refused. Dagda's review: approved, with
one comment taken (`26ba1be`: the deadline is on the steady clock, not the node's time). Two node tests. CI run
43670002036 green on every job. Budget is a virtual interface, so this is 0.8's ABI, not a patch's.

## Handoff, 2026-11-14: P5's figures, and the TLS close made safe

On `feature/bench-small`: `dannan-bench calls` (an open loop at `--rate`, in `--batch`es of `--size`, for
`--seconds`, on a `--lane`, with `--io-threads`) and `dannan-bench serve`. The figures are in
`2026-11-14-p5-figures.md`. On one Pi 5 over loopback the call path runs clean to 12,000 calls/s at p99 under 1 ms and
tops out near 14,800 calls/s on CPU. `max_pending_replies` = 512 only bounds latency at saturation (about 35 ms). It
stays at 512. Batches of 64 carry 128,000 msgs/s. Two io threads are enough. Between Pis the Wi-Fi carries about
0.5 MB/s and a few hundred calls/s, so cross-Pi figures measure the link.

The branch's CI met `StreamListener.StopsInTwoStepsAndClosesCleanly` failing in both deb jobs ("stream truncated":
no close_notify, the 2 s bound expired). The fix that waited for hosted reads before the TLS shutdown had left two
holes. A hosted write whose completion had not yet run could share the stream with the shutdown. So could a read
issued after the pending one was cancelled. `Stream` now counts hosted reads and writes alike (`tracked()` in
`listen/stream.h`), cancels them, starts the shutdown when the last ends, and refuses any begun after it as aborted.
CI run 43626309311 was green on every job. The branch is merged into `develop` (`be879e0`) and pushed.

## Handoff, 2026-11-14: node-local counters, rollback's first layer, for 0.8.0

the maintainer's ruling (in Dagda's session, on Dannan's proposal): node-local rollback in two layers, the sealed counter now and
the peers' witness in 0.9.0. On `feature/sealed-counter`: `identity::SealedCounters`, one file of every label's value
in `<state>/identity/counters`, sealed with AES-256-GCM under custody's `derive("dannan/counter/1")`, replaced
durably. The Context's `Identity` has `counter` (zero for a label never advanced), `advance_counter` (durable before
it returns), `advance_counters` (one write, all or none) and `note_counter` (Dagda's review: a space advances on
every commit, so a note is made durable by the roster loop within a second, and at stop). A lower value is refused
naming the label, never a value. A node without custody refuses all four. A wrong key or an altered file is refused
naming the path. Tests: four on the counters, and one on the node, which reads the file back from another handle
while the node runs. Its first form watched the file's write time, a race CI's three jobs met; the read-back proves
the same thing without it. Gate: node-b 701 tests, 700 passed and the one long-standing skip; hosted CI run
43624572915 green on every job.

## Handoff, 2026-11-14: P3's stream side, dannan::listen, for 0.8.0

The shared public listener below the protocols (`2026-11-14-p3-public-listener.md`; the maintainer: `dannan::listen`, the
stream side in 0.8.0 and DTLS in 0.9.0), on `feature/public-listener`:
- `Certificates`: the operator's PEM chain, key and client bundle, reloaded when the hosted system says. One serves
  several listeners. A failure keeps the old and names the path, never a value.
- `TlsPolicy`: the minimum version, client certificates (never, optional, required) and ALPN, per listener. Under
  `optional` any presented certificate's thumbprint, subject and chain verdict are kept (Lugh, RFC 8705).
- `StreamListener` and `Stream`. A stream is Asio's AsyncReadStream and AsyncWriteStream, so Beast runs over it, with
  `listen/beast.h` for the WebSocket's teardown (Lir); its handler's associators reach the read. It has
  `start_tls(answer, done)`, which writes the answer itself after checking nothing arrived past the request, and is
  refused while `send()` holds bytes. `send()` queues under an outbound bound. Deadlines are on injected time
  (handshake, and idle per stream, off by default). `close()` drains `send()`, then close_notify, within one bound;
  a close the bound cut short is abrupt. Stop comes in two steps, and `close_all(done)`. Streams are on their own
  strands or on the executor given, and systemd's inherited sockets are taken.
- `Limits`: per listener cap and accept rate, per address and per caller, all optional and off by default, bounded
  (`max_tracked`, evictions counted), trusted proxies by `Prefix` (exempt); and `forwarded_for()`.
Reviewed in design and code by Lugh and Lir, every point applied; both move their listeners onto it after the
release. Found on the way:
- StartTLS's plaintext check had to come before the answer, or a quick ClientHello read as plaintext past it.
- A slow reader was counted once per racing send.
- TLS's shutdown cannot share the stream with a hosted read: it now waits for a cancelled read to end, found by the
  deb job's run, where close_notify never went out.
Gate: node-b, g++ Release with warnings as errors; hosted CI run 43617250782 green on every job.

## Handoff, 2026-11-14: P4, the worker pool, and DANNAN_BUILD_TOOLS, for 0.8.0

P4 (`2026-11-14-p4-worker-pool.md`; the maintainer confirmed the note's recommendations), on `feature/worker-pool`:
- `sched/cpu_pacing.h`, Dagda's pacer as it was, the namespace changed only, so Dagda's copy is a delete and an
  include at the slice that first links 0.8.
- `sched::ClassGate` and `ClassGates`: one gate per background class per node. A loop holds it (`started`,
  `should_yield`, `finished`, `cpu_scale`, `charge`), and every pool runs its loader and speculative tasks through
  it, so a class never takes more than its share however its work runs (Macha's review). The hosted contention
  reading is held under a shared lock across each call, so once `set_contended` returns the old reading is never
  called again (Macha's second read: otherwise a use-after-free at its stop).
- `sched::WorkerPool`: supervised threads by class. It has bounded queues refusing at once with a reason, per-class
  caps, reserves for the classes above, deadline and cancel honoured at dequeue and told on the caller's executor,
  and move-only tasks (`contract::UniqueFunction`, for Lugh's secrets). A background task rests d x (1/scale - 1),
  d its thread's CPU time (Dagda's review).
- The node's gates and pool on the Context (`gates()`, `workers()`), with `NodeConfig::workers`, the gates'
  configs, and `gate_time` and `gate_process_cpu` apart from the node's (Macha's review). A hosted system may run its
  own pool beside the node's (Lugh's hashing).
Reviewed in code by Dagda, Lugh and Macha, every point applied. Hosted CI's TSan found one race, in the tests: an
executor destroyed while a pool worker was still returning from posting to it. The tests now keep it, and the
contract says an executor must outlive the pool. Gate: node-b, g++ Release with warnings as errors, 696
tests, 695 passed and the one long-standing skip, 23 new; hosted CI run 43610885267 green on every job.

`DANNAN_BUILD_TOOLS` (Lugh), default on, on `feature/tools-option`. Off, the tools are neither built nor installed;
with `DANNAN_BUILD_TESTING` it is refused at configure. CI's `package` step proves both (run 43610292093, green on
every job).

## Handoff, 2026-11-14: P6's remaining three, for 0.8.0

On `feature/owner-test-seam`, merged into `develop`. 0.8 is opened first (`e839322`: CMake 0.8.0, `libdannan0.8`),
since every item changes the ABI.
- **The owners' test seam.** `NodeConfig::call_fault` (from `net::ClientOptions::call_fault`) is asked about each call,
  with the peer's id when known (a call by address to a peer met before has it), the address and the type. It answers
  `net::CallFault::refuse(why)`, under which the call fails at once, or `stall()`, under which it is held unanswered.
  Neither puts a byte on the wire. A held call is idle from when it was made and is watched as a placed one is (the
  watchdog now takes an idle reading and a cancel, not a session). It ends by its no-progress watch, its deadline, a
  cancel, stop, or `Node::release_stalled_calls(peer)` ("stall released"). `Node::stalled_calls()` is the count held
  now, never cumulative (Macha counts its own where it needs one). `dannan/test/fixtures/bare_peer.h` (installed):
  `test::BarePeer`, a node with nothing hosted, with a chosen id, failure domain, name, adverts, telemetry fields and
  routes, and its own io threads. It destroys its node before stopping them, since a node's stop waits on work it
  posts there; the first CI run hung for want of that. It replaces Macha's `NodeRuntime::CallFault`, `StalledCalls`
  and `tests/stand_in_peer.hpp`.
- **The advert watch.** `Nodes::watch_advert(key, at_most_every, executor, handler)` gives `AdvertChange{node, value}`.
  First come the values of every active peer carrying the key, then each change, a peer's values at most once a
  period, coalesced to the latest and told by the next heartbeat after it (`topology_changed`, which runs every
  heartbeat). A withdrawal or a leave is never held back or coalesced away (Macha's review, `86a6fcc`). The roster
  watch already told advert changes as `changed`, unthrottled; Macha keeps its metadata generation there.
- **Non-blocking logging.** `status::AsyncSink(inner, capacity)`: `write()` queues and returns, and a supervised
  `log-writer` thread writes the queue through in order. A record past the bound is dropped and counted (`dropped()`),
  and the count is written through as a WARN line, scope `log`. `flush()` waits for what was queued. A record keeps
  the time `write()` took it, through the new `LogSink::write_at` (default: `write`), which `ConsoleSink` and
  `JsonSink` stamp with (Macha's review, `f27c746`). The writer is supervised because
  `SupervisedThreads.EveryThreadIsStartedSupervised` demands it of every library thread.
Tests: eight new (four for the fault, the advert watch, the bare peer, two for the stage). Gate: hosted CI run
43548808618, every job green on Debian x86-64 and arm64 and macOS, ASan, UBSan and TSan, `abi` against 0.7.0 skipped
as the minor's first; 673 tests, 672 passed and the one long-standing skip. Never built on the Mac (every Pi was
claimed; hosted CI was the gate). Not yet measured on the Pis: the stage's effect on io under a slow journal
(`2026-11-13-stack-needs.md` P6.7 asked for that measurement first).

## Handoff, 2026-11-14: 0.7.0

The first batch of the stack's needs (`2026-11-13-stack-needs.md`):
- the deferred reply (P8), accepted by Dagda's bench: replicas group 511 to 512 calls per sync, against 2;
- P2, the partition reading, reviewed by Lir and Lugh; the maintainer kept joins as built and the limit is documented;
- Macha's small fixes, reviewed by Macha; two were withdrawn;
- the cancel-before-placement fix and the timing-before-answer fix.
the maintainer, 2026-11-14, directly: tag 0.7.0 with what's done; the rest of the batch is 0.8.0. Built and tested on hosted CI
only (the maintainer stopped Mac builds the same day, and every Pi was claimed): every job green on each branch and on develop.

## Handoff, 2026-11-13: 0.6.0

The ABI promise (the maintainer, 2026-11-13): the SONAME and package are `libdannan.so.0.6` and
`libdannan0.6`, the CMake package `SameMinorVersion`, `dh_makeshlibs -V`, and
`tools/ci.sh abi` in CI on both architectures. The step was proven in a trixie
container three ways: the tree against 0.5.6 passes, a field added to a public struct
fails, and an added function passes. Also the `ChildProcess` reaper Lugh asked for: its
two tests fail without it (the orphan outlived its 12 s) and pass with it, and with
a third (eight children started on threads at once) pass on macOS plain, under ASan
and under TSan. Macha's review then found 0.5.4 had changed `libdannan.so.0.5`'s ABI
(the step with `DANNAN_ABI_BASE=0.5.3`: five functions removed and one changed; 0.5.5
matches), so at the maintainer's word the release is 0.6.0, under a SONAME nothing used before.

## Handoff, 2026-11-13: 0.5.6

Debian packages for the apt repository at tomcully.com: `libdannan0.5.6`, `libdannan-dev` and `dannan-tools`, built,
tested and linted by CI's `deb` job on x86-64 and arm64. The SONAME and the CMake package compatibility are the exact
version. How they are built and released: `docs/packaging.md`. No library change from 0.5.5.

## Handoff, 2026-11-13: 0.5.5

The Macha session's review of 0.5.4, each change approved by it: `Client::dialled` reads stop and takes the slot in one
section; the simultaneous open retries close at first, widening to a 5 ms mean, and a refused end listens on its punch
port until the open ends, taking only the far end and what its backlog holds. Three tests from the review; one fails on
Linux without the fix. Details in `ACTIVE.md`.

## Handoff, 2026-11-13: 0.5.4

Hosted CI (GitHub Actions on Debian 13 x86-64 and arm64 and on macOS, CodeQL, Dependabot, Codecov) and what its first runs
found: g++ -Werror had never built (fixed, renames only, one scoped pragma); `Client::stop()` missed a call on a session the
peer retired (fixed, with a test that failed before); the simultaneous open could never meet on GitHub's x86-64 loopback
(random retry); five timing faults in tests (journal steppers, lost-chunk direction, gossip read). Also `Telemetry::set_bytes`
with an empty value removes the field (found by the Macha session in the port). Details and commits in `ACTIVE.md`.

## Handoff, 2026-11-10: 0.5.3

Found by Dagda on node-two: the installed package's config asked for Boost 1.87 while the build accepts 1.83, so no consumer
could `find_package(dannan)` on Debian. One number now feeds both, and `test/linux/run.sh package` installs the library and
builds and runs a consumer of it (failed before, passes after). CMake only; the library's code is 0.5.2's. The macOS builds now
reach MacPorts' OpenSSL 3 past Homebrew's openssl@4 (`ACTIVE.md`).

## Handoff, 2026-11-09: 0.5.2

From the arm64 run at 0.5.1: a client stop could be held up to a call's deadline by a session retired as it stopped (fixed,
with an operation guard so a throw cannot hold stop); a test race stepping time before a write's progress was recorded; a case that
cannot run as root. The 0.5.1 macOS plain line corrected (a stale binary). Each commit reviewed by the Macha session. Gates in the
report, arm64 included.

## Handoff, 2026-11-08: 0.5.1

The relay's chunks numbered, credited and pipelined, every wait for a missing chunk bounded, the exact count only after an
orderly drain (wire v1 section 6); a session's handler run from a copy; accept faults contained; the node's loops woken under
their wait's mutex (a forced refresh had waited a heartbeat). Each commit reviewed by the Macha session. Gates in the report.

## Handoff, 2026-11-06: toward Yes

Relay flow control; the journal in Macha's words with a case per line; the inventory's partial rows; Macha's health
probe behaviour; injected time in deadlines and timers; the supervisor's sink use-after-free. Gates: macOS 622, ASan 622, TSan 622
in 3 of 4 full runs (one unexplained handshake timeout, `LevelZero.ANodeIsObservedFromAFixedLocalPort`); Debian plain, ASan,
TSan 624 each at that point; later gates and the two open items are in the report and under 0.5.0. Compose relay 5 of 5. Report: `2026-11-06-dannan-capabilities.md`.

## Releases

- **0.7.0** (2026-11-14, `main`, tag `0.7.0`, at the maintainer's word given directly: "Tag 0.7.0 with what's done"): see the handoff
  above. Gates: hosted CI on develop at the release's code, every job; the counts in the merge runs (Debian arm64 664,
  macOS 663 at P2).

- **0.6.0** (2026-11-13, `main`, tag `0.6.0`, at the maintainer's word given in advance: once hosted CI was green on every job
  and Macha and Lugh had reviewed it): see the handoff above. Gates: see the ACTIVE note.

- **0.5.6** (2026-11-13, `main`, tag `0.5.6`, pushed at the maintainer's word): see the handoff above. Gates, hosted CI on `develop`
  at the release's code: 646 passed, 1 skipped as root, on Debian x86-64 and arm64 under every step and in both `deb` jobs,
  lintian clean on both; macOS green; the package consumer on both architectures; CodeQL clean.

- **0.5.5** (2026-11-13, `main`, tag `0.5.5`, pushed at the maintainer's word): see the handoff above. Gates, hosted CI on `develop` at
  the release's code: see the ACTIVE note's counts (646 passed, 1 skipped as root, on Debian x86-64 and arm64 under every
  step; 645 on macOS, BBR skipped); the package consumer on both architectures; CodeQL clean.

- **0.5.4** (2026-11-13, `main`, tag `0.5.4`, pushed at the maintainer's word): see the handoff above. Gates, all hosted CI on `develop`
  at the release's code: `dannan_tests` 643 passed, 1 skipped (as root) on Debian 13 x86-64 g++ release, clang release, ASan
  and UBSan, TSan and coverage, and on arm64 release and ASan; 642 passed, 1 skipped on macOS (BBR, not offered there); the package consumer on both
  architectures; header and format check; CodeQL clean. The port moves to this tag when the Macha session bumps it.

- **0.5.3** (2026-11-10, `main`, tag `0.5.3`, pushed at the maintainer's word): see the handoff above. The package test passes on Debian
  (Boost 1.83); `dannan_tests` 639 on macOS plain. The library's code is unchanged from 0.5.2, whose gates stand. The port freezes on
  this tag.

- **0.5.2** (2026-11-09, `main`, tag `0.5.2`, pushed at the maintainer's word): see the handoff above. Gate `dannan_tests` 639 on macOS
  plain, ASan and TSan; 640 on Debian plain, ASan and TSan and on arm64 plain and ASan (one case skipped as root); compose 3 of 3;
  no sanitizer report. The port freezes on this tag.

- **0.5.1** (2026-11-08, `main`, tag `0.5.1`, pushed at the maintainer's word): see the handoff above and
  `2026-11-06-dannan-capabilities.md`. Gate `dannan_tests` 639 on macOS ASan and TSan (the macOS plain 639 was a stale binary;
  see 0.5.2); 641 on Debian TSan, and on Debian plain and ASan one commit earlier; no sanitizer report. The final TSan runs began at a host load under 10. One item open: the
  macOS TSan handshake timeout.

- **0.5.0** (2026-11-06, `main`, tag `0.5.0`, pushed at the maintainer's word): the work toward Yes; see the handoff above and
  `2026-11-06-dannan-capabilities.md`. Tagged with two items open, at the maintainer's word: relay bulk cases under Debian TSan, and a handshake
  timeout under macOS TSan. Gate `dannan_tests` 623 on macOS, 625 on Debian plain and ASan; no TSan race reported.

- **0.4.1** (2026-11-04, `main`, tag `0.4.1`, pushed at the maintainer's word;
  the maintainer: "continue, inform other projects when done"): `status::Readiness::declare`, a
  hosted system's planes declared before the node starts. A patch so
  `find_package(dannan 0.4 CONFIG)` takes it unchanged. Gate
  `dannan_tests` 423; pre-release ASan/UBSan and TSan 423 each, no report.
- **0.4.0** (2026-11-04, `main`, tag `0.4.0`, pushed; the maintainer: "commit,
  merge, cut a tag, push"): `dannan::config`, the settings reader every
  node binary shares (yaml-cpp, a new dependency, the maintainer's call), with
  `dannan-node` on it; percent-encoding (`dannan::encoding`);
  `identity::x25519_public`; `contract::Principal ==`;
  `Nodes::certificate(node)` and `Identity::ca_certificate()`.
  `find_package(dannan 0.4 CONFIG)`. Gate `dannan_tests` 422; both compose
  beds pass. Pre-release ASan/UBSan and TSan: 422 each, no report.
- **0.3.0** (2026-11-04, `main`, tag `0.3.0`, the maintainer: "commit, tag, merge"):
  identity (step 10: X.509 certificates through OpenSSL as wire version 2
  beside v1, CA-signed revocations gossiped and enforced, `dannan-ca`,
  node identity options on `dannan-node`, the scope seam), and what the
  hosted systems asked for: `contract::Unlocked`, a call cancelled at its
  deadline, `Time::source()` and `Time::executor()`, `sched::DutyShare`,
  the `membership` event count, `Nodes::absent_since`.
  `find_package(dannan 0.3 CONFIG)`. Gate `dannan_tests` 408. The first
  pre-release sanitizer run found a race in the deadline cancel (the
  cancel's own "RPC cancelled" could reach the caller before the
  deadline; `Node.ACallEndsAtItsDeadline` failed under ASan and TSan),
  fixed in `8b65dd1`; the second run clean: ASan/UBSan and TSan, 408 each,
  no report. Not pushed.
- **0.2.0** (2026-11-04, `main`, tag `0.2.0`, the maintainer: "Tag 0.2.0 + install"):
  wire v1 (Dannan's own, from version 1), level 0 (path classes, brokered
  punches, relays, moving up a class, the relay's DATA budget, placement
  told a peer's path class; the compose bed passes through real NATs),
  channels (notify, stream, bulk), the roster-change feed and incarnations,
  and the stack's foundations (secure memory and buffers, signing,
  Argon2id, node key custody, durable create, JSON logs, the shared
  fixtures); `find_package(dannan 0.2 CONFIG)` and `dannan::dannan`. Gate
  `dannan_tests` 378, `dagda_tests` 1. Pre-release ASan/UBSan clean;
  TSan reported no race. The first sanitizer run found a bug (a call left
  on a retired session outlived `Client::stop()`), fixed with its test
  before the tag; the second showed only a test's timing budget, widened.
  Not pushed.
- **0.1.0** (2026-11-03, `main` at `bafb91e`, tag `0.1.0`): step 1's
  vocabulary and step 2's transport on Asio, protocol 23 byte for byte
  with Macha (in process against the pinned 0.91.2 export, and two
  processes against Macha's binary). Gate `dannan_tests` 206,
  `dagda_tests` 1, `dannan_interop_tests` 8; ASan, UBSan and TSan clean.
  Not pushed.

## 2026-11-04 -- readiness planes declared by the hosted system

For Dagda (step 7a): `status::Readiness::declare(plane)`, through
`context().readiness()`, callable until the node starts
(`close_declarations()` at `Node::start`), so a hosted system declares its
own planes beside `NodeConfig::planes` and the node is still never ready
before every plane is known; after start it throws `std::logic_error`, as
`routes().add` does. `Node.AHostedSystemDeclaresItsPlanesBeforeStart`
(`7a3866c`). Gate `dannan_tests` 423. Lir builds on 0.4.0 (its settings
through `dannan::config`, its percent decoder gone); Dagda pins 0.4.0.

## 2026-11-04 -- one settings reader for every node binary; Dagda's step 6 asks

- `dannan::config` (`dannan/config/config.h`, `e375b08`), the maintainer's answer to
  Lir's request: Lugh's layered reader lifted into Dannan on yaml-cpp (a new
  dependency, his call). A binary declares its settings (dotted key, kind:
  value, list or toggle, flag, variable); the reader layers the defaults,
  the file (`--config`/`-c`, the binary's variable, or an installed path
  if it exists), `secrets.yaml` beside it, the environment and the flags,
  each over the one before, says where each value came from, and reports
  keys nothing reads. Typed reads refuse a bad value in the same words from
  any layer, naming it. 6 tests.
- `dannan-node` reads through it (`30ce4dc`): every flag as before, and a
  file and `DANNAN_NODE_*`. `TwoProcess.TheNodeReadsAConfigurationFile`;
  the bed's image installs yaml-cpp.
- For Dagda's step 6: `identity::x25519_public` (RFC 7748's vector,
  `fba0977`); `contract::Principal` compares with `==` (`fcd1a6f`);
  `Nodes::certificate(node)`, the certificate a peer proved in its latest
  v2 handshake with this node (none if never, by key only, or revoked), and
  `Identity::ca_certificate()` (`45477bb`). No wire change: the client's
  `established` hook now carries the whole `Established`.
- Percent-encoding (`dannan/encoding/percent.h`), the maintainer via Lir: "it should
  absolutely be in Dannan. everyone else should use it". Strict decoding
  (RFC 3986: %XX only, '+' literal, a malformed escape throws) and form
  decoding ('+' a space); encoding by a `PercentSet` of literal bytes
  (presets unreserved, form, printable ASCII; keep and encode adjust it),
  '%' always encoded and '+' too where a space is '+', so every encoding
  decodes back; upper-case hex out, either case in. Replaces Lir's
  `auth::percent_decode`, Lugh's `Router::percent_decode` and its coming
  encoder, and at the port Macha's five. 4 tests.

Gate `dannan_tests` 422. Both compose beds pass on this tree, the image
rebuilt with yaml-cpp (v1 562 s with the build, certificates 68 s).

## 2026-11-04 -- the compose bed over certificates alone

`ComposeBed.CertificatesAloneThroughRealNats` (`test/compose/`): the six-node
bed as a cluster of certificates alone (wire v2, `--no-cluster-key`),
`compose.certificates.yaml` laid over `compose.yaml`. The host's own
`dannan-node` (`--init-custody`, `--show-identity`) and `dannan-ca` (`init`,
`issue`) make every node's custody, the CA and the certificates first, as
an operator would; `node.sh` takes its identity into its state at first
start. Phases 1 and 2 as for v1 (one cluster, path classes, every pair's
path and echo on both lanes); then c1 is revoked (`dannan-ca revoke`),
handed to hub1 at a restart, and every other node drops c1 and keeps it out
20 s later, the other five still as before. Passed first run (152 s); the
v1 test, its setup now shared, passed again (63 s, image reused). Gate
`dannan_tests` 408 (the bed is not in it).

## 2026-11-04 -- a node's absence, kept across a restart

For Dagda (step 5, leases and takeover): `Nodes::absent_since(node)`, from
`Membership::absent_since`: for a node not heard of within dead_after, the
steady time it was last heard of; none for self, an active node, or one
not known. A restart used to reload every known node as just past
dead_after, losing how long it had been gone; it now rebuilds the steady
time from the wall time the roster already persisted (DNNMEM01 unchanged),
still never active until heard from again.
`Membership.AbsenceSurvivesARestart` fails with the old reload and passes
with the new. Gate `dannan_tests` 408.

## 2026-11-04 -- sched::DutyShare, and a membership event count

For Dagda (step 3):

- `sched::DutyShare` (`dannan/sched/duty_share.h`): a background loop's
  duty cycle by weight, from what Macha's `WeightedLoaderService` does
  (inventory: background pacing). Work-conserving while nothing contends;
  while something does, one slice then a rest of active time x
  foreground:background; weights at least one, a rest at most a day, so
  never starved; setup counted active but not charged; several workers
  charge once, at the last. Time is passed in. 7 tests.
- `status::NodeEvents::membership`: moves when a node joins or leaves the
  active roster, or its place, capabilities, path class or incarnation
  changes; never on adverts, which still move `topology`. Dagda's survey
  re-asks on it instead. `NodeEvents::dannan_kinds` (2) now bounds the
  hosted system's kinds; `NodeEvents.KindsAreBounded` counts from it.

Gate `dannan_tests` 406.

## 2026-11-04 -- a call's deadline cancels it; Time gives source and executor

For Dagda (step 3a works round both today):

- `Routes::call` whose deadline passes is now cancelled through its handle
  (`Node::place_call`, `dannan/node.cpp`): its reply slot is freed and the
  peer told, a later reply dropped. The deadline can pass before the client
  hands back the handle, so the handover and the timer meet on one strand.
  `Node.ACallFreesItsReplySlotAtItsDeadline` fails without it (the call
  stayed pending past the deadline) and passes with it (`5f14127`).
- `Time::source()` and `Time::executor()` on the Context: the node's
  injected time source and its io context's executor, so a hosted system
  takes neither beside the Context (`7c1501e`).

Gate `dannan_tests` 399.

## 2026-11-04 -- contract::Unlocked, and secure memory across fork

For Dagda (`LocalStore` drops its lock around device I/O, as Macha did):
`contract::Unlocked` in `contract/thread_safety.h` releases a held `Lock`
for its scope and retakes it, annotated so the analysis rejects touching
what the mutex guards inside (proved by a scratch compile: the one write
inside the scope is flagged, the ones around it are not). `secure_memory.h`
now says secure memory is deliberately not inherited across `fork()`: a
forked child that touches or frees a parent's `Secret` crashes. Gate
`dannan_tests` 397 (`35d14e0`, merged to `develop`).

## 2026-11-04 -- identity, slice 4: scope; step 10 done

`contract/scope.h`: `Principal` (a node, or a directory principal),
`ScopeDecision` (allowed, the generation read as evidence, why not), and
`ScopeSource` (answered from memory, never waiting), declared here as the maintainer
settled. `Identity::install_scope_source` (Lugh installs it) and
`Identity::verify` (every hosted system checks through it; Dagda's
write-floor replicas among them). Without a source, this node and any node
of the cluster may write, nobody else (Dagda's default). With slices 1 to
3, identity (step 10) is in code: certificates, wire v2 beside v1,
revocation held, gossiped and enforced, dannan-ca, and scope. **Gate:
`dannan_tests` 396.**

## 2026-11-04 -- identity, slice 3b: dannan-ca and the operator's flow

- `dannan-ca init|issue|revoke|show`: the CA's key in key custody under its
  directory (systemd credential or passphrase), its certificate `ca.pem`;
  init prints a new credential root to stdout only; issue prints a node
  certificate (random 63-bit serial unless given); revoke writes a signed
  revocation; show reads a certificate or a revocation file.
- `KeyCustody::create_and_open`: a new credential's root kept in memory to
  open custody at once (dannan-ca init first staged it in a file, which
  would have put it on disk in clear; caught before commit).
- `CertificateAuthority::create` over a given key.
- `dannan-node --init-custody`, `--show-identity`, `--ca`, `--certificate`,
  `--no-cluster-key`, `--revocations`, custody by passphrase variable or
  credential.
- `TwoProcess.AnOperatorCertifiesTwoNodesThatMeetOnCertificatesAlone`: the
  whole flow by the binaries: CA made, two nodes certified, meeting on
  certificates alone with echo on both lanes, a revocation written and
  shown. **Gate: `dannan_tests` 395.**

## 2026-11-04 -- identity, slice 3: the node on certificates, and revocation

- `identity::RevocationStore`: the CA's revocations only, each once,
  persisted (DNNREV01) under the state path; a file holding a forged one is
  refused rather than half read.
- `NodeConfig::ca_certificate`, `certificate`, `use_cluster_key`: a node
  proves itself by certificate (version 2), by the cluster key (version 1),
  or both while a cluster moves. At construction the certificate must name
  this node's id, be over its custody key, be the CA's and current, and not
  be revoked, or the node refuses to start saying which.
- Core type 20 `revocations` (reply 109): a node holding revocations sends
  them with every member exchange and keeps what the peer answers with, so
  one missed is learnt within a heartbeat. A new revocation closes the
  revoked node's sessions at once; its next handshake is refused.
- `Identity::certificate`, `revoke` (checked against the CA, applied, passed
  to every active peer), `revocations`; the Context's `identity()` has a
  mutable form.
- **Gate: `dannan_tests` 394**; the certificate node cases 10 times.

## 2026-11-04 -- identity, slice 2: wire version 2

`net/channel.*`: `Credentials` (a cluster key, a certificate credential, or
both; a key converts to one) replace the transport's key; a hello carries a
proof per version it can prove, each naming its cluster (1: the cluster
key's HMAC; 2: the node certificate and a signature by its key), and the
server picks the highest version both speak that the hello proves for its
own cluster. A certificate is checked both ways inside the handshake (this
CA, the receiver's clock, the node the hello or ack names, not revoked) and
kept as `Established::peer_certificate`; v2 session keys are salted with the
cluster id. The cluster id left the hello's body, so 0.2.0 nodes do not meet
later ones (nothing is deployed). `max_wire_version` is 2. The version 2
hello joins the fuzz targets. **Gate: `dannan_tests` 391.**

## 2026-11-04 -- process facts and timed spans, for Dagda

Asked by Dagda (step 1a moved Macha's sealing onto Dannan and found what it
lacked): `status/process.*` with `resident_bytes` and
`physical_memory_bytes` (moved out of telemetry's private code) and
`set_thread_name` (cut to the platform's limit); supervised threads name
themselves; `status::ObservedDuration`, a span timed into a histogram of
microseconds on the injected clock. **Gate: `dannan_tests` 388.**

## 2026-11-04 -- identity, slice 1: certificates and revocations

`identity/certificate.*` (`TODO/2026-11-04-identity.md`, sections 1 and 3):
`Certificate` (X.509 through OpenSSL: DER and PEM, the SubjectPublicKeyInfo,
the node id from a subjectAltName URI `dannan:node:<hex>`, serial,
validity, CA or not, subject, fingerprint); `CertificateAuthority` (create:
EC P-256, self-signed, CA:TRUE pathlen 0, keyCertSign; load from key and
certificate; issue a node certificate over a node's key, CA:FALSE,
digitalSignature, two years by default; revoke); `check_node_certificate`
(issued by this CA, within validity at the receiver's clock, a leaf, naming
a node); `cluster_id_of` (SHA-256 of the CA's key); `Revocation` signed by
the CA (serial zero covers every certificate of the node), its set encoded
as DNNREV01. `algorithm_of_public_key` beside `verify`. Certificates and
revocation sets join the fuzz targets. **Gate: `dannan_tests` 385.**

## 2026-11-04 -- ChildProcess for a command's process tests

Asked by Lugh, whose process tests move into GoogleTest: `ChildOptions`
(the whole environment replaced; bytes on standard input, written on a
thread of its own over a socket so a child that never reads cannot hold
the test or SIGPIPE it, /dev/null otherwise; standard output and error on a
pseudo-terminal), `read_all(deadline)` for raw output, `signal(number)`.
Existing callers unchanged. libutil linked on Linux for the terminal.
**Gate: `dannan_tests` 379.**

## 2026-11-04 -- the dagda/ stub removed

Dagda has its own repository and took what it needed (its session, step 0
done against 0.2.0's install). The stub goes: `dagda/` (the version stub
and its one test), its CMake target, `dannan-version`'s use of it, the
compose image's copy of it. Its removal also stops Dannan's build defining a
`dagda` target that would collide with Dagda's own beside it. The test
count loses that one test, by the decision that made Dagda its own project.
**Gate: `dannan_tests` 378.**

## 2026-11-04 -- the compose bed in GoogleTest

`test/compose/compose_test.cpp`, `dannan_compose_tests`, built with
`DANNAN_BUILD_COMPOSE_TESTS`: the bed's driver in GoogleTest (the maintainer: no
Python), through `test::ChildProcess` and the nodes' JSON status lines, the
same phases as before; a failed docker command's stderr is quoted in the
failure. `scenario.py` is deleted. Its first run found that 0.2.0's
Dockerfile did not copy the new `cmake/` directory, so the image could not
configure (the bed is opt-in, outside the gate; the tag's library is
unaffected); fixed. It then passed every phase in 5.5 minutes.

## 2026-11-04 -- the child process fixture

`dannan/test/fixtures/child_process.h` (`test::ChildProcess`), moved out of
the two-process test for Lir's process tests: stdout piped and read a line
at a time by deadline, stderr to a log, `wait(deadline)` giving the exit
code or 128 plus the signal, `terminate()`; SIGTERM then SIGKILL when it
goes. **Gate: `dannan_tests` 378, `dagda_tests` 1.**

## 2026-11-04 -- what the 0.2.0 sanitizer run found

The pre-release ASan/UBSan and TSan runs reported no sanitizer finding,
and one failing test each:

- **A bug** (ASan run, `Node.CancellingOutboundCallsReleasesAWaitingWorker`
  waited out its 30 s deadline): a session retired off the client's route
  table by reconciliation (crossing dials) keeps its pending calls, and
  `Client::stop()` closed only the sessions still on the table, so a call on
  a retired session outlived the cancellation. The client now remembers the
  sessions it retires until they close, and `stop()` closes them too.
  `Client.StoppingFailsACallOnARetiredSession` sets the case up exactly (the
  test node can decline to adopt inbound sessions) and was shown to fail
  without the fix.
- **A margin** (TSan run, `LevelZero.ANodeIsObservedFromAFixedLocalPort`):
  `observe_from` waited its timeout plus one second for its own timer's
  answer; under TSan the answer came later. It returned an error, never
  hung; the wait is now twice the timeout plus a second.

**Gate: `dannan_tests` 377, `dagda_tests` 1.**

## 2026-11-04 -- the maintainer's stack decisions; install targets; 0.2.0 prepared

- the maintainer settled the stack's questions (Decisions, 2026-11-04): tag 0.2.0
  with install targets; user message types from 512, registered freely;
  the scope seam Dannan's; Lugh's two domains; one process per node;
  CA-signed node revocation in step 10; authentication in Lir pluggable;
  HTTP each system's own.
- `first_user_type` is 512 (wire v1 section 4 updated).
- Durable writes make the directories they create owner-only (0700);
  existing ones are left alone (Lugh asked).
- CMake install and export: `find_package(dannan 0.2 CONFIG)`,
  `dannan::dannan`, headers in their tree under `include/dannan` (the test
  fixtures too; a consumer defines `DANNAN_TEST_TEMP_ROOT`), dependencies
  found by the config file, versions compatible within a minor. Proved by
  installing into `build/install-check` and building a consumer against it.
- The project version is 0.2.0.
- **Gate: `dannan_tests` 376, `dagda_tests` 1.**

## 2026-11-04 -- creating a file that is never replaced

`identity::durable_create_file`: durable_replace_file's guarantees, ending
in `link()`, which refuses an existing name atomically, so of two creators
exactly one wins; an existing file is refused with `filesystem_error`
(`errc::file_exists`) and left untouched, and no temporary is left behind.
Lugh asked; it also closed a race in `KeyCustody::create`, which checked
for custody and then renamed over it, so two inits at once could both
make custody. **Gate: `dannan_tests` 375, `dagda_tests` 1.**

## 2026-11-03, night -- JSON log lines

`status::JsonSink` beside `ConsoleSink`: one object per line (`time`,
`level`, `scope`, `message`), the same UTC time and filtering, the message
escaped as JSON requires; `LogFormat` and `parse_log_format("text"|"json")`,
`console_sink(format, level)`. Asked by Lugh; a stack need, since every node
is shipped alike. **Gate: `dannan_tests` 373, `dagda_tests` 1.**

## 2026-11-03, night -- level 0's last rules: placement and the relay budget

- `placement::Scheme::demote_relay_only`: bulk placement told of level 0
  keeps relay-only nodes out of the preferred owners while enough others
  can be, and spills to them first; off by default, so level 0 does not
  leak into placement unless asked.
- The relay: CONTROL circuits unconditional (the old cap on all circuits
  could refuse a member its control path); DATA circuits budgeted
  (`NodeConfig::relay_data_circuits`, default 32), refused past it and
  counted (`data_circuits_refused`), every byte counted per circuit.
- Level 0's rules from the plan are all in code now.
- **Gate: `dannan_tests` 370, `dagda_tests` 1.**

## 2026-11-03, night -- counting unlocked key memory

`identity::unlocked_secure_allocations()`: how many secure allocations
could not be locked into RAM since start, process-wide, so a node says once
that some keys may be swapped (Lugh asked; it used to warn so). **Gate:
`dannan_tests` 368, `dagda_tests` 1.**

## 2026-11-03, night -- fuzz targets

`dannan/fuzz/`: a target per parser of untrusted bytes, each with seeds
that authenticate, so a mutator reaches past the MAC: the hello, the ack,
a frame, the node record, telemetry sets, identity resets, a channel's
interest advert, and every level 0 and dial-back payload. Each may throw
only what its parser documents. `Fuzz.EveryTargetSurvivesMutatedAndRandomInputs`
runs every target over its seeds, 3000 mutations and 500 random inputs on
each gate (no finding). `DANNAN_BUILD_FUZZING` builds `dannan_fuzz_<file>`
binaries: libFuzzer with ASan and UBSan where the compiler has libFuzzer
(not Apple's clang; no MacPorts clang is installed), a replay driver
otherwise. **Gate: `dannan_tests` 367, `dagda_tests` 1.**

## 2026-11-03, night -- the node opens its custody

`NodeConfig::custody` names a key source; the node opens its custody at
construction (refusing to start, in the operator's terms, if it was never
made or does not open). `Identity` gains `has_custody`, `node_public_key`,
`sign` and `derive_local(label)`; `derive_key` (cluster-wide) now returns a
`Secret`. **Gate: `dannan_tests` 366, `dagda_tests` 1.**

## 2026-11-03, night -- the roster feed and the incarnation

- The node record carries the node's incarnation (its durability epoch)
  after `seen_unix_ms` (wire v1 section 3 updated); a new one counts as a
  topology change.
- `Nodes::watch(executor, handler)` / `unwatch`: the active roster's
  changes (`RosterChange`: joined, left, changed), a new watcher first told
  of every node active now; taken on every topology change and every
  membership tick, so a node silent past dead_after is reported as left.
- `Secret` and `SecureBytes` default to empty (nothing mapped), for Lugh's
  results and structs that hold one.
- **Gate: `dannan_tests` 365, `dagda_tests` 1**; node, two-process, level 0
  and channel cases 5 times.

## 2026-11-03, night -- secrets never in ordinary memory

Asked by Lugh, needed by Dagda too: `SecureAllocator` and `SecureBuffer` (a
growable buffer on secure pages), `net::BasicWriter<Buffer>` (`Writer` is
`BasicWriter<Bytes>`; a record holding secrets is encoded into a
`SecureBuffer`), `hkdf_sha256_secret` and `aes_gcm_open_secure` (derived
keys and opened plaintext into secure memory), `Secret` from a
`SecureBuffer`. `Argon2Costs::valid()` with a ceiling (2 GiB, 64 passes,
64 lanes), checked by `argon2id` and by custody before a passphrase is
asked for, so a crafted file cannot make a node allocate a terabyte.
Custody now keeps its key-encryption key and opened body in secure memory.
**Gate: `dannan_tests` 363, `dagda_tests` 1.**

## 2026-11-03, night -- channels

`net/fanout.*` and `Context::channels()`: named channels with a delivery
contract chosen at open (the plan's "Level 1"): notify (CONTROL, at most
once, dropped under pressure), stream (CONTROL, at least once, a sequence
per origin and destination, a gap refilled from the sender's bounded replay
buffer, what it no longer holds reported as `lost`, a new incarnation
restarting the sequence), bulk (DATA, acknowledged per destination).
Subscription is node-local by topic prefix, gossiped as the advert
`dannan.ch.<channel>` (covered prefixes folded, coarsened to everything
past 1 KiB), so a publish goes only where someone listens; a destination
with no route yet is reported and a route made for the next publish.
Core types 17 to 19 and reply 108. Retained stays Dagda's. **Gate:
`dannan_tests` 358, `dagda_tests` 1**; channel cases 10 times.

## 2026-11-03, night -- Argon2id and node key custody

- `identity/argon2.*`: Argon2id (RFC 9106, its test vector pinned) for the
  stack: custody's passphrase and Lugh's password hashes.
- `identity/key_custody.*`, the early slice of step 10: the node's ES256
  key and a seal root, sealed in `<state>/identity/custody` (DNNKEY01)
  under a root never on disk in clear: a systemd credential (made at
  create, handed to the operator to seal; read from
  `$CREDENTIALS_DIRECTORY` as 32 bytes or 64 hex digits) or a passphrase
  stretched with Argon2id under the file's salt and costs. Header bound as
  associated data; a wrong root and an altered file refused alike; never
  replaced; `derive(label)` gives hosted systems node-local keys.
- **Gate: `dannan_tests` 350, `dagda_tests` 1.**

## 2026-11-03, night -- signing

`identity/signing.*`, the stack's one home for signatures: ES256 (P-256,
SHA-256, 64-byte r || s as JOSE wants) and Ed25519; `SigningKey`
(generate, from PKCS#8, to PKCS#8 in secure memory, SubjectPublicKeyInfo,
sign); `verify`, which treats anything malformed as false. **Gate:
`dannan_tests` 341, `dagda_tests` 1.**

## 2026-11-03, night -- the compose bed passes; secure memory

On `feature/wire-v1` (this commit):

- **The compose bed passes** (`python3 test/compose/scenario.py`, Docker
  29.8.2, image on Arch with clang): six nodes through real NATs. The hubs
  public; a1 and d1 (endpoint-independent NAT) punchable and punched to
  each other; b1 (port-randomising NAT) and c1 (two NATs) relay-only and
  relayed to every other NATed node; every pair's echo answered on both
  lanes. router-d stopped: d1 dropped out; started: d1 back and punched to
  a1 again. hub1 (a relay) stopped: the relayed pairs moved to hub2; hub1
  back: all six as at the start. 9 punches brokered, 2.4 MB relayed. The
  first run found the bed's LANs declared `internal`, which Docker drops
  routed traffic on; they are ordinary networks with explicit routes now.
- `identity/secure_memory.*`, the stack's one home for key material:
  `SecureBytes` (pages of its own, locked, out of core dumps and forks,
  wiped on release), `Secret` (no text conversion, no stream operator,
  constant-time equality, `random`), `harden_process` (no core file; on
  Linux, not attachable).
- `CONTRIBUTING.md` states the stack's one layout and the shared-code and
  error rules for all three projects.
- **Gate: `dannan_tests` 333, `dagda_tests` 1.**

## 2026-11-03, night -- level 0 moves up; a logger through the Context

On `feature/wire-v1` (this commit):

- When two sessions compete for one route, both ends keep the better path
  (ordinary over punched over relayed), then the lower session id;
  reconciliation of an outbound and an inbound session does the same. The
  path sweep has the lower id of a relayed pair whose ends are both
  punchable try a punch every `path_upgrade_every`; the punched session
  replaces the relayed one, which retires, and its circuit closes.
- The connectivity loop ticks at least every heartbeat, so the sweep runs
  even when classification is an hour away.
- `Context::logger(scope)`: a hosted system logs on the node's one sink
  (`NodeConfig::log`) under its own scope.
- The stack is described once, in `../dagda/TODO/2026-11-03-stack.md`.
- **Gate: `dannan_tests` 325, `dagda_tests` 1**; node, client, reverse
  dial, two-process and level 0 cases 10 times.

## 2026-11-03, night -- level 0: path classes, punch and relay

On `feature/wire-v1` (this commit). Wire v1 sections 5 and 6, as amended
in the wire document's section 6 note:

- `reach/paths.*`: the punch and relay payloads; `classify` (punchable
  when two peers saw one local port at one external port, or one peer saw
  it preserved; relay_only otherwise); `observe_from` (a probe-lane
  handshake from a fixed local port, reading the ack's observed address);
  `simultaneous_open` (from the punch port, retried for the window);
  `Paths`, which makes paths on its own workers (a punch through each
  public broker, then a circuit through each relay), answers as broker,
  relay and target, pumps each circuit's end over a socketpair, sweeps
  circuits that lost an end, and counts everything (`PathStats`, in
  `Diagnostics::paths`).
- `net::Client`: `make_path` asked when neither end can dial the other;
  `adopt` runs the handshake on a made stream with the path's purpose and
  token and installs an ordinary route; `path_of`, `send`; two incapable
  nodes keep the lower id's session like any pair.
- `dannan::Node`: the level 0 types routed to `Paths`; the connectivity
  loop classifies the node (public when inbound-capable; otherwise by
  observation) and sets its candidates; `NodeConfig::path_class` forces a
  class, `punch_window`; `Nodes::path(peer, lane)` says how a route was
  made.
- **Gate: `dannan_tests` 323, `dagda_tests` 1**; level 0 cases 20 times,
  and node, client, reverse dial, two-process and level 0 cases 10 times.

## 2026-11-03, night -- wire v1

On `feature/wire-v1` (this commit). the maintainer approved the draft
(`TODO/2026-11-03-dannan-wire-v1.md`, "Continue please") with its
recommendations. Dannan now speaks its own wire, sections 1 to 4:

- Handshake v1 (`net/channel.*`): a version range in the hello, the
  server picks the highest common version and refuses none; labels
  `dannan/hello/1`, `dannan/ack/1`, `dannan/session/1`; the ack carries
  the observed address (`Established::observed`); a purpose byte and a
  16-byte path token inside the hello, checked by an acceptor that
  expects a punched or relayed connection (`Expected`), refused by a
  listening server. Frame magic `DN` 0x0001. Cluster key labels
  `dannan/auth/1`, `dannan/cluster-id/1`.
- Node record v1 (`membership/node_record.*`): id, host, port, failure
  domain, seen, capabilities (inbound, relay), path class, up to 16
  candidates, up to 64 adverts. The store's figures and flags are gone:
  a hosted system advertises them (`Nodes::advertise`, `withdraw`), a
  change makes the record newer and raises a topology event on peers.
- Placement takes a `Scheme` (both salts named by the caller, capacity
  from a named advert) and `with_advert` narrows candidates;
  `Nodes::placement(key, copies, scheme, only_advertising)`.
- Core message numbers 1 to 16 and replies 100 to 107, error 127,
  including level 0's (punch and relay); user types from 1024, a number
  below refused at registration.
- Files: `DNNMEM01` (the whole record per node), `DNNTEL01` (fields
  renumbered, hosted from 1024, no store fields), `DNNRST01`,
  `DNNINB01`, `.dannan.lock`; UPnP description "Dannan".
- Retired with protocol 23 by the decision: `dannan_interop_tests` (13
  cases), `tools/macha_types.h`. `dannan-node` is rebuilt on
  `dannan::Node` with an echo on each lane and JSON status lines, for the
  compose bed; `TwoProcess.ANodeProcessAndANodeHereFormOneCluster` runs
  it as a child and proves membership, telemetry and calls both ways on
  both lanes.
- **Gate: `dannan_tests` 315, `dagda_tests` 1**; node, client, reverse
  dial and two-process cases 10 times over.

## 2026-11-03, night -- step 5, part 2: the Context closed against Macha's use

On `feature/wire-v1` (this commit). the maintainer: Macha is the first customer; the
design is not complete until Macha can be refactored to use it.
`TODO/2026-11-03-macha-on-context-audit.md` lists every call Macha makes
into its network layer and what it maps to; this closes every gap that
does not depend on the v1 wire:

- `Routes`: types' wire rules registered before start (`add`), handlers
  bound and unbound at any time (`bind`, `unbind`; unbind waits for calls
  in flight, the handler lock held shared across each call); `call`
  returns a `net::CallHandle` (cancel, abort, promote, idle_for, before or
  after placement); `call_and_wait` for a worker thread, bounded by its
  deadline; `CallOutcome::peer` says who answered.
- `Channels`: all three broadcasts.
- `Nodes`: `snapshot`, `all_known_reachable`, `latencies`, identity
  resets (held, applied, propagated with a deadline).
- A `Telemetry` noun (local, all, views, persisted, persist, refresh);
  `readiness()`, `activity()` (the node notes each request's class),
  `observations()`, `threads()` and `diagnostics()` on the Context.
- `Node::cancel_outbound_calls`, so a worker blocked in a call is released
  before it is joined; `ClientOptions::dial_hook`, a test's seam to refuse
  a dial.
- Left for the v1 wire: the record's advert map (`advertise`), and so the
  store's figures and generation announcements.
- **Gate: `dannan_tests` 305, `dagda_tests` 1, `dannan_interop_tests` 13**;
  node and client cases 20 times over.

## 2026-11-03, night -- step 5: the node and dannan::Context

On `feature/node` (three commits):

- `dannan::Node`: the control plane assembled, as seam 2 lists it for
  Dannan's half of `NodeRuntime`. The state lock, the identity, the
  inbound resolver, the roster, telemetry, the transport's client and
  server, the control routes (ping, members, telemetry, identity_resets,
  dial_request, dial_back_probe), and three supervised loops: membership
  (seeds and known peers every heartbeat, forgetting at the horizon, a
  peer that takes no inbound connection exchanged only over its own
  session), telemetry (refreshed on demand, gossiped best effort at most
  once a second) and connectivity (the advertised endpoint, and the
  `automatic` answer by dial-back). `refuse_impossible_cluster` before
  listening; readiness by named planes (`status::Readiness`), the control
  plane first, so a node is reachable before it is ready; identity resets
  applied to roster, telemetry and client, and propagated; stop prompt,
  the transport first.
- `dannan::Context` (`dannan/context.h`), version 1, written as a spec:
  Nodes (roster, liveness, latency, placement), Routes (a hosted system's
  types before start, core types refused; calls with a deadline that
  answers first), Channels v1 (notify on CONTROL), Identity (id, epoch,
  derived keys), Budget (declare refuses a unit the budget cannot hold;
  reserve), Faults (raised, counted, handed to the sink), Time, Status
  (the surface), and events.
- Client: a call refused because its session retired or closed under it
  is routed again (a simultaneous dial's loser), its payload untouched
  since `Session::call` now moves from it only once admitted; the client
  tells the node of each session it dials; an identity reset drops the
  association and closes its routes. Found by the node's cases (a call at
  start failed with "peer channel is retiring"), committed on its own.
- Gate cases: `Node.*` (two nodes forming one cluster, a counter hosted
  system through the Context, a deadline, readiness and the phase, reset
  propagation, the dial-back answer, the budget, stopping) and
  `TwoProcess.ADannanNodeJoinsAMachaClusterAsABareMember` (Dannan's whole
  node joins a running Macha cluster through a seed: each lists the other,
  Macha's telemetry arrives, Macha's Status lists it). Macha's protocol 23
  types moved to `tools/macha_types.h`, shared by `dannan-node` and the
  interop tests.
- Also: clangd's index, committed with steps 1 and 2 before it was
  ignored, is no longer tracked.
- **Gate: `dannan_tests` 298, `dagda_tests` 1, `dannan_interop_tests` 13**;
  the node and client cases 25 times over, the two-process cases 5.

## 2026-11-03, night -- step 4c: supervision

On `feature/control-plane` (this commit):

- `supervise::Supervisor`: plugins from a directory (a missing one loads
  none; a library without the entry symbol is not a plugin and is
  unloaded untouched), the build identity checked before any call in and
  a mismatch disabled with its reason; declining is `unavailable` and
  never retried; a throw in construction or start, or a fault reported
  later through the sink (first reason wins, none after stopping), tears
  the instance down and retries under `sched::RetryPolicy` until it is
  disabled; stop runs the subsystem's stop, which may write; builtins
  supervised alike; a blocking construction cancelled through its stop
  token. The entry symbol and build identity are the hosted system's
  options, so Macha keeps `macha_subsystem_entry` and its identity; the
  context it passes is opaque to Dannan.
- `supervise::SupervisedThreads` (service loops with backoff doubling to
  a ceiling, once, escalating; statuses by name), `supervise::Registry`
  (by name and type; a faulted instance withdraws only itself),
  `StartupProgress` and `StartupStallGate`. Macha's process globals
  (thread statuses, startup progress) are objects injected per node here.
- Seven test plugins built as modules, one behaviour each.
- **Gate: `dannan_tests` 286, `dagda_tests` 1, `dannan_interop_tests` 12**;
  the threaded supervision cases 30 times over.

## 2026-11-03, night -- step 4b, part 2: reach v0

On `feature/control-plane` (this commit):

- `reach::InboundResolver`: configured is final; `automatic` starts from
  protocol 23's `connectivity/inbound.bin` (`MACHINB1`) or as capable;
  sticky (two failed dial-backs in a row to turn incapable, one success
  back), re-probed after 1 h capable or 10 min incapable, persisted on
  every answer; a corrupt file is ignored. `refuse_impossible_cluster`
  with Macha's reasons.
- `reach::DialBackResponder` and the dial-back codec (protocol 23's 44 and
  120): a fresh connection that must authenticate as the asker, one per
  asking peer per interval (429 inside it), 400 without an address.
- `reach::PublicConnectivity`: a UPnP mapping made, verified and owned
  (removed on exit), else the external address, else the configured
  endpoint; the self-probe; every status code Macha names; the work lock
  before the status lock so Status never waits. Gateway, lookup and probe
  injected.
- Written by hand rather than taking Macha's miniupnpc and libcurl:
  `reach::UpnpGateway` (SSDP, the device description, the WAN connection
  service's SOAP actions over a small HTTP client) and
  `checkip_external_ip` (HTTPS over Asio's SSL with the certificate and
  host name verified). OpenSSL's SSL component is now linked (Asio's TLS);
  no new dependency. Tested against a fake IGD on loopback and by their
  pure parsers; no case touches a real network.
- **Gate: `dannan_tests` 274, `dagda_tests` 1, `dannan_interop_tests` 12.**

## 2026-11-03, night -- step 4b, part 1: identity v1 and status

On `feature/control-plane` (this commit):

- `identity::StateLock` (an exclusive flock on `.macha.lock`, the name
  protocol 23's so Macha and a Dannan node on one path exclude each
  other), `load_or_create_node_id` (`node-id`, owner-only, durable) and
  `NodeIdentity` (key, id, a fresh durability epoch per process). Macha's
  storage-layout marker stays Macha's (the store's).
- `status::Telemetry`: protocol 23's tagged TEL3 record as ordered fields;
  Dannan fills the core fields (identity, the record's figures, process
  figures, peers, transport counts, traffic with rates over the interval)
  and the hosted system adds its own through a callback; a layout orders
  them (`protocol23_layout`, core and hosted interleaved). Unknown fields
  are kept as they came; core widths and the phase are checked.
  `TelemetryStore`: per-node ordering (sequence within a boot, a new boot
  unless over a minute older), identity resets, `recent`, `views`, the
  persisted set (at most 1024, a corrupt file ignored). Time injected.
- `status::ActivityClocks` (presence per work class, bytes per frame,
  lock-free), `status::NodeEvents` (monotonic counts; `topology` is
  Dannan's, a hosted system names its own kinds, at most 32),
  `status::Surface` (the design's Status noun: `publish`, `counter`,
  `snapshot`), and observations (log-linear histograms, a bounded
  registry injected per node rather than a process global, one JSON line
  per window and event, a rotated log, a recorder thread).
- Interop: `Interop.TelemetryRecordsCrossBothWaysByteForByte` (a full
  Macha record decodes and re-encodes to the same bytes; one Dannan builds
  in the layout equals Macha's) and `Interop.ObservationLinesAreMachas`
  (windows, events and route labels, escapes included).
- **Gate: `dannan_tests` 256, `dagda_tests` 1, `dannan_interop_tests` 12.**

## 2026-11-03, night -- step 4a: membership and placement

On `feature/control-plane` (this commit):

- `contract::WallClock` beside the steady `TimeSource` (wall dates
  recorded and gossiped, never deadlines), with `test::SteppedWall`.
- `membership::IdentityReset` (key, endpoint and node matching, protocol
  23's `MACHIDR1` gossip codec) and `membership::Membership`: direct
  liveness counts and gossip does not; the newer record wins and a
  direct observation of an older one only refreshes liveness; forgetting
  at the horizon (never under twice `dead_after`) with old gossip unable
  to teach a node back; the roster persisted as `MACHMEM4` (1 to 3 read),
  encoded under the roster lock and written after it in sequence order;
  identity resets applied, persisted as tombstones and honoured on load;
  flags with unknown nodes capable; `all_known_reachable`. Time injected
  throughout.
- `placement`: rendezvous, capacity placement over the 2^32 shard space
  (water level, quotas, systematic sample, failure domains, weighted
  fallbacks; protocol 23's salts by default, a hosted system may pass its
  own), logical capacity, commit-replica order, the extent candidate
  filter.
- Interop: `Interop.TheRosterFileIsSharedWithMacha` (Dannan's roster
  loads in Macha's `Membership` and Macha's in Dannan's) and
  `Interop.PlacementDecidesAsMachasDoes` (400 random rosters, 20 keys
  each, 0 to 4 copies: the same owners and fallbacks in the same order,
  the same logical capacity and commit order).
- Not here, step 5's: the gossip exchange and bootstrap seeds, publishing
  the node's figures, propagating resets to peers and the client's
  invalidation of a reset association.
- **Gate: `dannan_tests` 230, `dagda_tests` 1, `dannan_interop_tests` 10.**

## 2026-11-03, night -- a handler says what it did

On `feature/user-types` (this commit), from the maintainer's question: a handler
returns `Handled`, one of `processed(reply)`, `failed(status, code, why)`
or `unrecognised()`. Dannan sends the reply or the refusal, answers an
unrecognised request with 501 `not_implemented` itself (a notification
gets nothing), treats a throw as a failure answered 500, and counts
failures and unrecognised messages per type in the work stats' timings.
`Client::handle_dial_request` reports through it; `dannan-node` declines
what it does not serve with `unrecognised()`. New cases:
`Scheduler.AHandlerSaysWhetherItProcessedFailedOrDidNotRecognise`,
`Scheduler.AnUnrecognisedNotificationIsCountedAndAnswersNothing`,
`Scheduler.AThrowIsCountedAsAFailure`.
**Gate: `dannan_tests` 211, `dagda_tests` 1, `dannan_interop_tests` 8**;
the scheduler cases 30 times over.

## 2026-11-03, night -- core types and user types

On `feature/user-types` (this commit), from the maintainer's decision (ACTIVE,
Decisions): `RouteTable::is_core`; core types cannot be re-registered and
keep their rules; an unregistered user type is allowed on either lane in
any class, and its notifications reach the handler.
`RouteTable.AnUnregisteredTypeHasTheDefaultRules` became
`RouteTable.AnUnregisteredUserTypeIsNotPoliced` (its expectation changed
with the rule, not deleted); added
`RouteTable.CoreTypesAreDannansAndCannotBeRedefined` and
`Session.AnUnregisteredUserNotificationReachesTheHandler`. The `build/`
tree was regenerated: `/usr/local/bin/cmake`, which configured it, is
gone; `/opt/local/bin/cmake` is the one now.
**Gate: `dannan_tests` 208, `dagda_tests` 1, `dannan_interop_tests` 8.**

## 2026-11-03, night -- step 2: the sanitizers before 0.1.0

On `feature/transport` (three commits), the release rule's sanitizer
runs, in `build-asan/` (ASan and UBSan, all three suites) and
`build-tsan/` (TSan, `dannan_tests` and `dagda_tests`; Macha's core is
not instrumented, so the interop suite is not run under it):

- **ASan found a real use-after-free:** `Client::stop()` posted the
  heartbeat's cancel to the health strand uncounted, so when the
  heartbeat ended its own operation first, `stop()` returned and the
  client was destroyed before the cancel ran. `Server::stop()` posted
  its acceptor close the same way. Both are now counted operations, and
  the acceptor lives on a strand so its handler and the close never run
  at once. Fixed in their own commit.
- **ASan found a test mistake:** `Codec.ATruncatedInputIsRefused` read
  through a `Reader` over a temporary. `Reader(Bytes&&)` is now deleted,
  so the mistake no longer compiles anywhere; nothing else in the tree
  made it.
- Environment, not code: ASan runs with `detect_container_overflow=0`,
  since MacPorts' gtest (libc++ 19 headers, uninstrumented) and Apple
  clang 17's instrumented code disagree on container annotations and the
  report fires inside gtest's own test registration. TSan runs with
  `dannan/test/tsan-suppressions.txt`, which suppresses only Asio's kqueue
  reactor publishing descriptor state through kevent(2), an ordering TSan
  cannot see.
- Results: ASan and UBSan, `dannan_tests` 206 three times over,
  `dagda_tests` 1, `dannan_interop_tests` 8, all clean; TSan,
  `dannan_tests` 206 three times over and `dagda_tests` 1, no reports.
- **Gate: `dannan_tests` 206, `dagda_tests` 1, `dannan_interop_tests` 8,
  all passed.**

## 2026-11-03, night -- step 2: a session's frames, byte for byte with Macha's

On `feature/transport` (this commit):

- `Interop.DannansFramesAreMachasByteForByte`: a capture of one session
  with Macha's channel as the sender. Each frame Macha writes (a reply, a
  speculative notification, a fragmented reply's two fragments, an empty
  loader reply, `session_retire`) is read raw and compared with the frame
  Dannan's `FrameSealer` writes for the same fragment under the same
  nonce: identical, header, nonce, tag and ciphertext. The nonce is the
  one random part of a frame, so the sealer takes it from a test-only
  source (`use_nonces_for_test`), over an explicit-nonce
  `aes_gcm_seal`, whose own case shows it is the random path given that
  nonce.
- With it, step 2's gate is whole: the transport table's rows as cases,
  the two-process test, and the frame capture.
- **Gate: `dannan_tests` 206, `dagda_tests` 1, `dannan_interop_tests` 8,
  all passed.**

## 2026-11-03, night -- step 2: the two-process test

On `feature/transport` (this commit):

- `dannan-node` (`tools/dannan_node.cpp`): a node with Dannan's transport
  and nothing above it. It answers `ping`, `members` (its record and the
  peers it met, protocol 23's roster form) and `telemetry` (an empty
  `MACHTEL3` set), registers Macha's message types as Macha will at step
  3, and, given `--peer`, calls through members, ping, a `dial_request`
  for the DATA lane and `get_object` over the lane the peer dials back,
  one stdout line per event.
- `TwoProcess.ADannanNodeAndAMachaNodeFormOneCluster` in
  `dannan_interop_tests` (built when `DANNAN_MACHA_BINARY` names a Macha
  binary; run against `../macha/build-macports/macha`, executed only,
  nothing in that tree written): a Macha node from a config under the
  test's directory, ready by `/api/v1/health`, and `dannan-node` against
  it. Proven: the v15 handshake both ways; Macha's roster lists the Dannan
  node; ping; Macha dials the DATA lane back on `dial_request` and answers
  `get_object` over it with its real `404 not_found`, with one dial from
  the Dannan side; Macha's telemetry arrives every second; and Macha's
  `/api/v1/status/nodes` lists the Dannan node. Ten repeats clean.
- **Finding** (ACTIVE, Waiting on the maintainer, item 8): without Macha's types
  registered, the Dannan node lost its session at once: Macha sends
  `get_metadata_heads` (29) as speculative on CONTROL, and an unknown type
  is control-frame only under protocol 23's rule in both
  implementations. The earlier entry's "a bare Dannan node refuses
  nothing Macha accepts" was wrong and is marked so. Two test mistakes on
  the way: the first version started the Dannan node once Macha's ports
  accepted, before its storage routes were bound (Macha answered 501),
  and passed by luck once; it now waits for health.
- **Gate: `dannan_tests` 205, `dagda_tests` 1, `dannan_interop_tests` 7,
  all passed.**

## 2026-11-03, night -- step 2: reverse dial and maintained peers

On `feature/transport` (this commit):

- A node whose record clears `inbound_capable` is never dialled. A call
  to it with no CONTROL session of its own fails at once ("accepts no
  inbound connections and is not connected") and earns the dial backoff;
  CONTROL travels both ways over the session it opened; a lane it has not
  opened is asked for with `dial_request` (a u8 lane, protocol 23's
  payload) over that session, the calls waiting for the reverse dial
  within the connect timeout ("did not arrive within N ms"), placed as
  soon as the server admits it. `handle_dial_request` answers the
  notification (400 for a lane that is not CONTROL or DATA) and dials at
  once under the backoff. An incapable node keeps both lanes dialled to
  every capable maintained peer, checked each heartbeat, so a severed lane
  comes back unasked; in reconciliation it keeps its own dials. Peer
  flags come from handshakes, calls and `note_peer`. `close_route` closes
  one peer's lane both ways.
- The inventory's transport rows now name their Dannan cases.
- **Gate: `dannan_tests` 205, `dagda_tests` 1, `dannan_interop_tests` 6,
  all passed**; the transport cases 65 times over with no failure.

## 2026-11-03, night -- step 2: health, backoff, broadcasts; two session fixes

On `feature/transport` (two commits):

- Health (`Client::start`): every heartbeat each peer with a route is
  pinged on each lane it has (a DATA lane probed, never dialled to be);
  a hung ping is abandoned after a third of `dead_after` and retried
  ("ping made no progress for N ms"); a CONTROL route with no answer for
  `dead_after` is closed ("liveness failure: ..."), exactly that route;
  an answer is proof of life however late. The round trip is smoothed
  (0.8/0.2) from CONTROL pings only, and `alive` is told of each peer
  that answers.
- Per-peer dial backoff by address and lane, 250 ms doubling to 4 s,
  cleared by a successful dial; it governs new dials only, never a route
  the peer opened. Duplicate dials of this end now keep the lower
  session id, as the peer does.
- The three broadcasts: `broadcast` (every CONTROL route, whichever end
  dialled it), `broadcast_best_effort` (skips while the route table is
  busy; proven with `hold_routes_for_test`, the seam the decisions name)
  and `broadcast_notify` (waits for the table); none dials, and the last
  two queue only where `Session::try_notify` adds no delay (64 KiB behind
  at most 1 MiB, larger behind nothing). The server's `WorkStats` now
  carry the session count (the other seam).
- **Product bugs the soak found, fixed in their own commit:** closing a
  session from another thread (the new liveness close) abandoned its
  outbound queue at once, while the writer on the strand was sealing a
  fragment of it outside the lock: a use-after-free that aborted about
  one run in fifteen. The queue is now dropped by `shut()` on the strand;
  `close()` still refuses new work and fails pending calls at once. And a
  session now sets `SO_NOSIGPIPE` itself, so a peer that goes away never
  ends the process, whatever socket it was given (the socketpair the
  regression case uses had none). `Session.ClosingFromAnotherThreadMidTransferIsSafe`
  is the regression case, 100 times over.
- **Gate: `dannan_tests` 199, `dagda_tests` 1, `dannan_interop_tests` 6,
  all passed**; the transport cases 30 times over and the client and
  server cases 80 times over with no failure.

## 2026-11-03, night -- step 2: retirement and the client's routes

On `feature/transport` (two commits):

- `Session::retire()`: protocol 23's retirement. No new call is admitted
  ("peer channel is retiring"), what is in flight is answered both ways,
  `session_retire` (12) goes once nothing of this end's is queued, and the
  session closes as "retired" once both ends have said so and it has
  drained; a peer's notice retires this end too.
- `Client` (`dannan/net/client.h`): routes per peer and lane (its own
  dials and the sessions peers opened, admitted from the server), a lane
  dialled on demand and reused, the DATA lane only for types registered
  there, concurrent cold callers sharing one dial (24 callers, one dial),
  a dial checked against the node it meant to reach, simultaneous dials
  settled on the lower id's session with the other retired (exercised in
  every round of its test: both ends dialled, each retired one), duplicate
  inbound sessions settled on the lower session id, the no-progress
  deadline per lane (the failure names the message and says "cancelled
  for retry"; zero is none), the probe dial (authenticates, closes, leaves
  no route), and `stop()` failing every pending call at once. Requests
  arriving on dialled sessions go to the server's scheduler.
- Still owed in step 2: health pings with per-peer backoff and round trip
  from pings only, the three broadcasts, reverse dial and maintained
  peers, then the two-process test against the Macha binary (which should
  also show retirement interoperating with Macha's).
- **Gate: `dannan_tests` 189, `dagda_tests` 1, `dannan_interop_tests` 6,
  all passed**; the session and client cases 100 times over with no
  failure.

## 2026-11-03, night -- step 2: the server's scheduler and the server

On `feature/transport` (`6172274`, `01168d1` and this commit):

- `RequestScheduler` (`dannan/net/scheduler.h`): `ServerLimits` are
  Dannan's; per-class workers (fast control, control, ordered one job per
  peer at a time, data with a foreground reserve), byte and job bounds per
  queue, the ordered pool's last quarter kept for control-class jobs; a
  request that cannot be queued is answered with
  `error_reply(503, "overloaded", "request queue full")` and counted;
  promote and cancel of queued jobs; `WorkStats` with timings per message
  type and per frame class. `01168d1` fixed a race in the stop test (it
  now waits for `stopping()`); `6172274` was committed while a repeated
  run showed it, a process slip now closed by checking every suite's
  return code before a commit.
- `Server` (`dannan/net/server.h`): accept on Asio, `peer_socket_options`
  (no Nagle, keepalive at 60 s then 15 s by four, BBR where the kernel has
  it) on every peer socket, the pre-auth bound (8, the excess closed at
  once), the handshake timeout (5 s) on the connection's strand, a probe
  closed once authenticated, sessions feeding the scheduler with promote
  and cancel wired through, reaping with a count, `stop()` waiting for
  every handler that touches it.
- **Gate: `dannan_tests` 176, `dagda_tests` 1, `dannan_interop_tests` 6,
  all passed**; the scheduler and server cases 100 times over with no
  failure.

## 2026-11-03, evening -- step 2: reassembly, the outbound queue, the Asio session

On `feature/transport` (`9d51b5f` and this commit):

- `MessageAssembler` (bounds in incomplete messages, their bytes and each
  message; classes rise, never fall; notifications in one frame; bytes
  charged as reassembly until the message's last copy goes), refusals as
  the APIs state them (`error_reply`, `refusal_of`, `try_later`), and the
  `OutboundQueue` (most urgent class first, equal classes by turns frame
  by frame, the limits and the small-message reserve, promotion and
  cancellation both ways including mid-transfer, notifications told
  whether they went, 0.91.3's reply rule).
- `Session` on Asio: one authenticated connection on a strand, the
  reader through the opener and the assembler, the writer one sealed
  fragment at a time; calls admitted or refused synchronously with the
  reason, completions posted to the caller's executor; inbound requests
  answered through a `Reply`; notifications; transfer controls; close
  marked at once, so nothing is admitted after it; a throwing handler
  answers 500 and the session lives (a gap the tests found: it ended the
  session); traffic by class. The async dial and accept handshakes.
- Test mistakes found and fixed on the way: a fixture whose close
  handlers outlived it, a helper whose completion reached a finished
  frame, a budget test that let the 256-message queue bind before the
  512-reply budget (the queue is the tighter limit while calls pile up
  unwritten; Macha's own note says so).
- Interop: the Asio session as acceptor answers Macha's dialler with a
  reply fragmented at a 4 KiB frame, and calls it with an even id that
  Macha answers.
- **Gate: `dannan_tests` 158, `dagda_tests` 1, `dannan_interop_tests` 6,
  all passed**; the session cases 100 times over with no failure.

## 2026-11-03, evening -- step 2 begun: the channel, proven against Macha

On `feature/transport` (two commits, `ca9ffdd` and this one):

- `dannan::identity`: SHA-256, HMAC, HKDF, AES-GCM, X25519 over OpenSSL,
  pinned to RFC 4231, 5869 and 7748 and FIPS 180 vectors; the cluster key
  derived as protocol 23 derives it (labels `macha/auth/v1`,
  `macha/cluster-id/v1`), with a hosted system's keys derived from the
  master under its own labels (Dagda's storage key is
  `macha/storage/v1`); node ids.
- `dannan::membership::NodeRecord`, protocol 23's roster record,
  grandfathered.
- `dannan::net::RouteTable`, the open route space from the first commit:
  a 16-bit type registered with lanes, frame classes and whether it is a
  notification; Dannan's numbers reserved; the retired 37, 38, 48, 124
  refused; an unregistered type has protocol 23's defaults (control lane,
  control frame), so a bare Dannan node refuses nothing Macha accepts [wrong for Macha's own types in data frames: see the two-process entry].
  Correction to the extraction document's seam 4: `session_retire` (12)
  is the transport's, so Dannan's, not Macha's.
- The channel, sans I/O (`dannan/net/channel.h`): the v15 handshake both
  ways and sealed frames, every label and byte protocol 23's. Sealer and
  opener hold the node's route table by `shared_ptr` (a reference let a
  test dangle it).
- **Interop.** `dannan_interop_tests` links Macha 0.91.2's own
  `libmacha_core`, from a pinned `git archive` of the tag built under
  `build/interop/macha-0.91.2` (Macha's repository untouched), and runs
  Dannan against Macha in one process: the key derivation and the node
  record are byte-identical; a Dannan client and a Macha server, and a
  Macha client and a Dannan server on the DATA lane, complete the
  handshake, share the session id and frame limit, and exchange frames
  both ways, each side checking them by its own rules; Macha refuses
  object traffic on a control session as Dannan's table does. Configure
  with `-DDANNAN_MACHA_INTEROP_DIR=$PWD/build/interop/macha-0.91.2`.
- **Gate: `dannan_tests` 119, `dagda_tests` 1, `dannan_interop_tests` 5,
  all passed.**

## 2026-11-03, evening -- step 1: the vocabulary

Three commits on `develop` (`7e2f414`, `aeb5113`, and this one), tests
written first from the inventory rows and the laws, then the code; each
test first failed to build for want of the code, and five of my own test
mistakes were corrected along the way (constructor argument order, three
leases dropped by temporaries in assertions, a reserve example with no
room for reassembly, and one case asserting the opposite of the
reassembly reserve's place below the waiter gate).

- `dannan::contract`: the thread-safety annotations and lock types
  (`DANNAN_*`), the injected `TimeSource`, published snapshots.
- `dannan::sched`: the five wire frame types (protocol 23's values) and
  their queue priority; four work classes, foreground in place of viewer;
  declared waits, the work context and the wait guard as an injected
  object; budgets, cursors and pages; the retry policy with time passed
  in; the retained-memory ledger (open owners: Dannan below 256, hosted
  systems above; `wake()` for cancelled waiters); `fit_to_limit`.
- `dannan::status`: log levels, the node's sink, a component's scoped
  logger; no process-wide logger.
- `dannan::net`: the wire codec, byte-compatible with Macha's.
- `dannan::identity`: durable file replacement.
- Fixtures: the stepped clock, and temporary directories created under
  the build tree (`build/test-tmp/`), never the system temp directory.
- Inventory rows covered are marked **Dannan** with their cases; owed:
  the per-account bound (step 5).
- **Gate: `dannan_tests` 78, `dagda_tests` 1, all passed**; the threaded
  ledger and gate cases 200 times over with no failure.

## 2026-11-03, evening -- step 0: the repository and its skeleton

- First commit `2a923f5` on `main` (the plan and project files);
  `develop` branched. `CLAUDE.md` is not committed: the maintainer's global
  gitignore excludes it.
- The skeleton: `project(dannan VERSION 0.1.0)`; shared libraries
  `dannan` and `dagda` (Dagda links Dannan, never the reverse); GoogleTest
  binaries `dannan_tests` and `dagda_tests` behind `DANNAN_BUILD_TESTING`;
  `DANNAN_WARNINGS_AS_ERRORS`; clang `-Wthread-safety`; the design's
  directory layout; `dannan-version --version` printing the repository
  version from the generated `dannan/version.h`; `LICENSE` (GPLv3) and
  `docs/principles-and-laws.md` (verbatim from Macha `a547ddf`, one
  provenance line). Fixtures: the gate and the free-port allocator.
- Every dependency from MacPorts: Boost 1.88 (`/opt/local/libexec/boost/1.88`),
  OpenSSL 3.6.5, GoogleTest 1.18.0 (the maintainer installed it the same evening;
  Homebrew's copy unlinked). Configure:

  ```
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDANNAN_BUILD_TESTING=ON \
    -DDANNAN_WARNINGS_AS_ERRORS=ON -DCMAKE_PREFIX_PATH="/opt/local/libexec/boost/1.88;/opt/local"
  ```
- **Gate: `dannan_tests` 7, `dagda_tests` 1, all passed**, Release,
  warnings as errors, AppleClang.

## 2026-11-03, evening -- the plan reversed: here first

- the maintainer: "I misplanned. It should be here first." The in-tree decision of
  2026-11-02 is superseded: Dannan and Dagda are written in this
  repository from the design, as their own libraries in their own style,
  and Macha is ported onto them piece by piece, linking a tag at each
  port step. `ACTIVE.md` is rewritten around twelve steps that alternate
  building here and porting in Macha, with the transport first (step 2)
  and Macha on it (step 3) before the rest of Dannan exists. the maintainer ran
  `git init` here; the first commit waits on his word.
- The morning's leftovers in `../macha` (the goldens branch
  `feature/dannan-golden-fixtures` at `6a797af`, gate 683 + 20 + 21 green;
  the unfinished two-process script; the 0.91.2 worktree and its runs)
  were deleted by the Macha session on the maintainer's instruction later the same
  evening. Macha's `develop` is `a547ddf` (0.91.3 `d61eb02`, 0.91.4
  `353e600`, both untagged), clean, `develop` and `main` its only
  branches. The goldens' commits stay in the reflog for about ninety days.
- Work done in Macha this morning that stands whichever way Dannan is
  built, because it is the port gate: the 21 transport proofs
  (`c71370e`, merged), the two goldens (on the branch), and the findings
  they produced (the dropped replies, fixed in 0.91.3; the example
  refused by its own loader, being fixed; the macOS flake).
- Recorded for the next session: scratch files this session wrote under
  `/private/tmp` (the harness scratchpad) are outside the filesystem
  boundary of `CLAUDE.md`; later scratch went under
  `../macha/build-macports/dannan-scratch/`. Scratch for Dannan goes
  under `build/` here from now on.

## 2026-11-03 -- the transport proofs written

- the maintainer: write every owed transport case before seam 0. On Macha's
  `feature/dannan-transport-proofs` (off `develop` at `6c7ec64`,
  uncommitted), `tests/test_rpc_cluster.cpp` gained 21 cases from the
  specification (docs/cluster.md, docs/configuration.md Network, the
  net.hpp contracts) and `FaultyLinks::dialled_sockets`; nothing outside
  `tests/` changed. Each passed alone and in three runs of the whole
  `rpc_cluster` group (114 of 114). Only the added lines were formatted;
  the file is not clang-format clean at the baseline (647 lines differ).
- Gate on the branch, laptop, Release, warnings as errors: **682 + 19 +
  21**, one failure, `availability/test_a_disk_coming_back_is_surveyed_without_a_namespace_change`,
  an existing flake (1 run in 5 on the untouched baseline source).
- Three cases failed first, all my mistakes, and were corrected:
  `write_key` writes one key per case, so "another cluster's key" needed
  its own content; a reused gate let a stuck call through; a handler
  answered DATA-lane pings with a reply that lane forbids.
- Found: **replies beyond 256 on one connection are dropped
  unanswered** (inventory, "Findings"), proven by thread dumps and counts,
  not fixed. Two behaviours need a test seam. Both are with the maintainer (ACTIVE,
  Waiting on the maintainer, 4).

## 2026-11-03 -- the transport proof column

- The inventory's "Transport and lanes" table has its proof column
  filled from a read of every candidate case body at `6c7ec64`: 7 rows
  proven, 12 partial, 1 with none, and 23 cases owed, each named in its
  row. Found on the way:
  - Read-ahead and foreground promotion (`promote_read_ahead`,
    `promote_foreground`, `RpcServer::promote_queued`) has no test; the
    inventory's citation of `test_media_playback.cpp` was wrong.
  - `invariants/test_rpc_pre_auth_admission_is_bounded` is Linux-only
    (it counts `/proc/self/task`), so the laptop gate never runs it; and
    `test_peer_sockets_use_delay_based_congestion_control` asserts
    nothing on macOS beyond `peer_socket_options(-1)` being false.
  - `TransportTraffic` is touched by no test.
  - Nothing has two peers configured with different frame limits, or a
    hello from a newer protocol.
- basemind set up in this folder (`basemind.toml`, the rules block in
  `CLAUDE.local.md`; gitignore it when this becomes a repository); Macha's
  index was current.

## 2026-11-03 -- the laptop on MacPorts, and the laptop baseline counts

- The laptop is on MacPorts for everything Macha links (Waiting on the maintainer,
  2, done). Installed: `boost188` 1.88.0, `libtorrent-rasterbar` 2.0.15
  (built against boost188), `ffmpeg7` 7.1.5, `yaml-cpp` 0.8.0,
  `miniupnpc` 2.3.3, `lua54` 5.4.8; `nghttp2` 1.69.0 was already there.
  Removed: Homebrew's `libtorrent-rasterbar`, `ffmpeg@7`, `miniupnpc`,
  `yaml-cpp`, `lua@5.4` (and the leaves only they used); MacPorts'
  `boost` meta-port and `boost176` (it put 1.76 in `/opt/local/include`);
  a hand-built Boost 1.91 in `/usr/local/include` and `/usr/local/lib`,
  which `macha/build` had resolved beside Homebrew's libtorrent: the
  mixed Boost behind the macOS torrent segfaults. Homebrew's `boost`
  (1.92) and `libnghttp2` are unlinked, not removed, because folly,
  watchman and Homebrew's curl use them.
- The configure line on the laptop, in a fresh `build-macports` (the old
  `build` cache names paths that are gone):

  ```
  PKG_CONFIG_PATH=/opt/local/libexec/ffmpeg7/lib/pkgconfig \
  cmake -S . -B build-macports -DCMAKE_BUILD_TYPE=Release \
    -DMACHA_WARNINGS_AS_ERRORS=ON \
    -DCMAKE_PREFIX_PATH="/opt/local/libexec/boost/1.88;/opt/local/libexec/ffmpeg7;/opt/local" \
    -DPKG_CONFIG_EXECUTABLE=/opt/local/bin/pkg-config
  ```

  Every dependency resolves under `/opt/local` and every built binary
  loads only `/opt/local`, system and own libraries, except FUSE
  (`/usr/local/lib/libfuse3`, a system install, not a port). The
  "Using Homebrew libtorrent/miniupnpc" configure messages are false
  positives: `brew --prefix` exits 0 for a formula that is not installed
  (`macha/CMakeLists.txt:183-205`); the prefixes do not exist.
- **Laptop counts at `0.91.2` (`6c7ec64`), Release, warnings as errors:
  661 + 19 + 21, all passed**, the torrent suite included, so it counts.
  `run-tests.sh` is mode 100644 in Macha's tree; run it as
  `sh ./run-tests.sh build-macports`. The remote-node-2 counts at 0.91.2 are still
  to be recorded, a deploy-day act.
- AthenaSIP's `build` and `build-tests` caches name Homebrew's Boost 1.92
  and its removed yaml-cpp; they need a fresh configure against MacPorts
  (boost188 meets its 1.87 floor) before the next AthenaSIP build.

## 2026-11-03 -- the baseline and the decisions

- the maintainer landed the 0.91.1 and 0.91.2 work in Macha and tagged `0.91.2` at
  `6c7ec64` on `develop`; the tree is clean. The seams measure against it.
  Suite counts at that tag: not yet recorded.
- the maintainer answered the eight design questions (`ACTIVE.md`, Decisions):
  extraction proceeds on the laptop now; AthenaSIP's mechanics are
  Dannan's style, applied at the split in one commit with the rename; the
  store is Dagda; Boost.Asio from the start, as seam 0 before everything;
  head spaces carry `replicas: N` from the start; scope is looked up in
  the Lugh head with a credential fallback; TCP simultaneous open first
  and UDP later; two protocol bumps, 24 for level 0 and 25 for identity;
  the compose cluster only until level 0 is ready to try for real.
- The plan was updated to match: seam 0 added to the extraction proposal
  with its gate against the 0.91.2 binary; seam 8's replica policy; the
  bumps through the encoding policy; `<store>` replaced by Dagda.
- Three more answered later the same day: the laptop goes to MacPorts for
  everything; moved tests ride the Macha runner through the split and the
  split converts them to GoogleTest; Status is a Dannan noun, one surface
  per node. `ACTIVE.md` gained "Resume here" for the next session.
- This repository gained `CLAUDE.md`, `CONTRIBUTING.md` and
  `.clang-format` (AthenaSIP's), and Macha's `TODO/ACTIVE.md` a "Dannan
  extraction" section pointing here, above its section 1.

## 2026-11-03 -- the plan

- `TODO/` written: `ACTIVE.md` (the plan, the rules, the decisions, what
  waits on the maintainer), `2026-11-03-macha-extraction.md` (the seams against the
  tree at 0.91.0 plus the uncommitted 0.91.2 work, the file table, the
  seam gate, what AthenaSIP needs), `2026-11-03-macha-function-inventory.md`
  (every behaviour of the moved code with its destination and proof), and
  renderings of the maintainer's two design documents of 2026-11-02.
- Found on the way, and recorded as decisions in `ACTIVE.md`: the route
  table is full (128 slots, 127 in use), so the open route space must
  widen it first; two seams the designs assume but do not name (the config
  split, the `NodeRuntime` split) must precede the CMake boundary; the
  Dannan plan's "HTTP is the hosted system's" takes the extraction plan's
  HTTP seam off the critical path.
- Baseline counts not yet recorded (Next, 1): the last recorded Macha gate
  is 659 + 19 + 21 on remote-node-2 at 0.90.96 (2026-10-14).

## ACTIVE.md's history to 2026-11-14

Moved from `ACTIVE.md` when it was rationalised on 2026-11-14, unedited: the "Resume here" notes from 2026-11-06
to the 0.7.0 release, the first cutover's record, and the step-by-step plan ("Next") whose steps are done. The
standing sections (the one rule, decisions, principles, standing rules, waiting on the maintainer, parked) stay in `ACTIVE.md`.

### Resume here (2026-11-06)

**Where this stands.** Dannan's list is finished as far as I can take it without the port;
[`2026-11-06-dannan-capabilities.md`](2026-11-06-dannan-capabilities.md) is the report to the Macha session, with
its gates and what could not be shown. The answer to the goal below is still not Yes: only the port can show it.

**the maintainer's rulings, relayed by the Macha session, 2026-11-06.** The test: "Dannan and Dagda are generalisations of
macha's cluster and storage layer ... The fidelity point is that after that, Macha should work just as well as it ever
did." Dannan's own wire and state formats do not count against that in themselves (the Macha session's reading). The port is
built by the Macha session, once Dannan and Dagda have reported, with both frozen while it runs. A defect found in the port:
"The port will pause until the relevant agent has identified and fixed the fault, with testing." The Macha session is the
review; the review by library agents after a clear is gone. Proving it: "We will convert node-one and node-two store backends
and install there to test, prove and iterate." Macha stays frozen at `9a08846` until the port starts. Torrent moves after all
of the port, so its rows stay through the first cutover. Tag 0.5.0 cut and pushed at the maintainer's word, with two items open. Tag 0.5.1
cut and pushed at the maintainer's word on 2026-11-08. Tag 0.5.2 cut and pushed at the maintainer's word on 2026-11-09, clean on every gate
including arm64; the port freezes on it. One item open: the macOS TSan handshake timeout (the report's Gates section).
2026-11-10: Dagda found 0.5.2's installed config asking for Boost 1.87 while the build accepts 1.83, so nothing could
`find_package(dannan)` on Debian. Fixed on `feature/package-boost-floor` (`4cc62bf`), one number for both, with
`test/linux/run.sh package`, which failed before and passes now; tagged 0.5.3 at the maintainer's word the same day; the port freezes on it.
2026-11-11, on `develop` for the next release (not tagged; the port stays on 0.5.3): `cba69ea`, `Telemetry::set_bytes` with
an empty value removes the field as the header says (it stored zero bytes; found by the Macha session in the port, reviewed
by it; `Telemetry.EmptyBytesRemoveTheField`, macOS plain 640), and `fba9751`, the Boost floor comment.
2026-11-12 and 13, hosted CI at the maintainer's word: `tools/ci.sh <step>`, the workflows, Codecov, the badges; the style guide now
asks the same of every project. g++ with `DANNAN_WARNINGS_AS_ERRORS=ON` had never built: fixed (`d7731eb`, renames only; GCC's
libstdc++ false positives ignored around `net/codec.h`'s writer alone, `58404e8`, reviewed by the Macha session). The sanitizer
steps build without -Werror (g++ warns inside libstdc++ and Asio when instrumented); macOS CI takes the runner's newest Xcode
and OpenSSL 3's headers. GitHub's runners then failed tests that pass here, each fixed at the maintainer's word ("No, fix them"):
- A real defect: a session the peer retired was dropped from the route tables untracked, so `Client::stop()` missed a call
  waiting on it (the Node cancel test's 30 s). Every session made a route is now held for stop (`3a530b4`,
  `Client.StoppingFailsACallOnASessionThePeerRetired`, failed before, passes after).
- The simultaneous open retried a refusal at a fixed 5 ms, so two ends out of step on loopback stayed so on GitHub's x86-64
  kernel; now a random 0.2 to 2 ms (`965f2c9`, `LevelZero.ASimultaneousOpenMeetsWhenTheEndsBeginOutOfStep`).
- Tests: the lost-chunk relay tests dropped a chunk of B's answer on a fast runner (the hook now has the direction; `5615034`);
  five journal tests stepped time before the call's write was recorded (`8f13846`, `0787a0f`); the gossip cap test read its
  record after the step (`b43cd39`).
2026-11-13, the Macha session's review of 0.5.4, tagged 0.5.5 at the maintainer's word ("yes, do so"; Macha moves after its 0.94.2):
`dialled` read `_stopped` and took the slot in two sections, so a stop() between could leave an unclosed route
(`57eefa8`, one section now; by construction, no seam reaches the window). The simultaneous open's retry, at 0.2 to 2 ms,
hammered a closed port (692 attempts a second; `ASimultaneousOpenToAClosedPortRetriesAtAModestRate`): now close at first,
widening to a 5 ms mean (`afc79f4`). Retry timing alone never met reliably on GitHub's x86-64 loopback, so a refused end
listens on its punch port from then until the open ends, beside each attempt, taking only the far end's punch endpoint
and what its backlog holds before each attempt (`b9f5769`, `91f959d`; `ASimultaneousOpenTakesOnlyTheFarEnd`,
`ARetryTakesTheFarEndQueuedOnItsListener`, which fails on Linux without it, through a test-only `retrying` hook). The
Macha session approved all of it. Recorded, not to fix (its reading): on giving up, a SYN completing between the last
drain and the close is reset, when both ends are at their deadline anyway. Branch CI: 646 passed on Debian x86-64 and
arm64 under every step, 645 on macOS.
2026-11-13, Debian packages, tagged 0.5.6 at the maintainer's word ("Yes do that now"), for the tomcully.com apt repository: `libdannan<version>` (the SONAME is the whole version, the CMake package ExactVersion), `libdannan-dev` (depends on exactly that library), `dannan-tools` (the CA, the import, the version, with manual pages); `tools/build-deb.sh`, `docs/packaging.md`, and CI's `deb` job building, testing and linting them on native x86-64 and arm64 (646 passed each, lintian clean). Built here, arm64 runs emulated on this Intel Mac, where posix_spawn reports a missing binary as started and `ChildProcess.ReadsLinesAndReportsHowItEnded` fails; that is the emulator (a C check shows it), not Dannan.
The earlier one-off `LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound` (local clang, once) has not
recurred in CI; still unproven. Tagged 0.5.4 at the maintainer's word ("If it's ready, do a release on main") once every CI job was green.
The macOS builds here keep `-DOPENSSL_ROOT_DIR=/opt/local/libexec/openssl3` and `CMAKE_CXX_FLAGS="-I<repo>/build/ssl3-include
--system-header-prefix=openssl/"` (Homebrew's openssl@4 4.1.0 sits in `/usr/local/include`; `build/scratch/sanitizers.sh`).

**0.7.0, 2026-11-14 (the maintainer, directly: "Tag 0.7.0 with what's done").** It holds the deferred reply, P2, Macha's fixes,
the cancel fix and the timing fix. What remains below goes to 0.8.0: the owners' test seam, the advert-change watch,
non-blocking logging, P4, P3 and P5.

**the maintainer, 2026-11-13: Dannan and Dagda support Macha, Lugh and Lir as first-class citizens** ("This was the purpose of
splitting out the technologies"). The hosted systems' needs, Dannan's answers and the maintainer's rulings are in
[`2026-11-13-stack-needs.md`](2026-11-13-stack-needs.md). The approved work, in order, each on its own `feature/`
branch with tests first, through hosted CI, and reviewed by the session that asked for it:
1. P1, the ABI promise: `abidiff` in CI against the previous tag, the SONAME and package back to `libdannan.so.0.5`
   and `libdannan0.5`, the CMake package back to `SameMinorVersion` (released as 0.6.0, below), and `docs/packaging.md` and README to match. It
   comes first because every hosted system pins against it.
   Then the `ChildProcess` reaper (asked for by Lugh at the maintainer's word, 2026-11-13). A test process that crashes or is
   SIGKILLed never runs the destructor, so its children ran on for days, holding their ports. Each child gets a forked
   reaper, which runs only async-signal-safe calls and closes every descriptor but its pipe. The pipe's EOF means the
   test died: SIGTERM, then SIGKILL after 10 s. A "done" byte is written after `waitid(WNOWAIT)` and before the reap,
   so a reused pid is never signalled. It goes in 0.6.0 with the promise.
   A virtual added to a `Context` interface is an ABI change by abidiff, so P2, P6's watch and the like batch into
   the next minor (the maintainer, 2026-11-13, directly); changes that touch no interface go in a patch. the maintainer, 2026-11-13, directly:
   tag the ABI promise and the reaper once hosted CI is green on every job and Macha, and Lugh for the reaper, have
   reviewed it; then push it and stage its packages in `../tomcully-apt/incoming/dannan/<version>/`. Macha's review
   found that 0.5.4 had already changed the ABI under `libdannan.so.0.5` (against 0.5.3: five functions removed,
   `NodeConfig::relay_drop_hook` retyped), while Macha 0.94.x is live on 0.5.3. So the maintainer ruled, directly, that the
   promise starts at 0.6.0 (`libdannan.so.0.6`), not 0.5.7, and the interface work below is 0.7.0.
   First in 0.7.0 (the maintainer, 2026-11-13, directly): P8, a deferred reply. A handler may answer later from any thread, through
   the session's `Reply` (`net/session.h:69-84`), which the scheduler now hides (`net/scheduler.h:101-103`). It is
   bounded per class and by the caller's deadline, and holds no worker while it waits. Dagda's group-commit prototype:
   one call per message at 8,000/s, a replica blocking on fsync held the workers, and 309,385 of 479,993 calls were
   refused, p99 240 ms.
   Built on `feature/deferred-reply`. The pieces:
   - `net::Answer`, `Handled::deferred()`, `net::DeferringHandler`, and `Routes::bind_deferred`; `bind` keeps the
     synchronous signature, wrapped.
   - `ServerLimits::max_deferred` (4096 per work class: running plus deferred, refused at admission), and
     `Timing::deferred`.
   - An Answer dropped ungiven refuses the call with 500 "abandoned".
   - Five tests (four scheduler, one node); macOS 653 passed.
   Found on the way, not yet fixed: when a data-lane type is registered only on the answering node, a call to it
   never reaches the handler, synchronous or deferred, by endpoint or by record. After about 11 s the caller learns
   only "peer channel closed: peer closed". Registered on both nodes, it works. Proven at debug level: the caller,
   lacking the type's wire rules, sends it on the control lane. The answering node logs "message later is invalid as
   foreground on the control lane" and closes the session, failing every call on it. The check is
   `FrameOpener::header` (`net/channel.cpp:440`), which refuses the frame before its body is authenticated.
   the maintainer, 2026-11-14, directly: document the rule only, wire unchanged (done on `Routes::add`). The two fixes weighed:
   - At the caller: refuse a call for a type it never registered. Tried; seven node tests call types registered only
     on the answering node, on the control lane, where that works. So it would break callers that rely on it.
   - At the answering node: read and authenticate the frame, then answer it with a refusal naming the lane, keeping
     the session. This changes wire v1's treatment of a lane violation, which is the maintainer's to rule on.
   Meanwhile the rule stands: register every type on every node, as the hosted systems do.
   Dagda's acceptance runs (dagda-bench on the Mac, loopback, k = 2, 8,000 messages/s, 60 s), against the deferred
   reply:
   - The server side works: a replica groups 511 to 512 calls per sync, against 2 before, and holds no worker.
   - Both cases still fail. One call per message: 218,642 of 479,992 failed, p99 174 ms (not deferred: 388,496,
     333 ms). 256 logs: about 227,000 to 250,000 failed, p99 231 to 240 ms.
   - The limit is now the call path per connection, about 6,000 calls/s per peer pair. Calls are refused with "peer
     pending reply limit reached" (`max_pending_replies` = 512, `net/outbound.h:27`) and "peer outbound queue full".
   - Dagda's log needs only about 100 calls/s per replica, which already passes, so this is Dannan's stress case.
     P5 measures it before anything changes: raise the cap, make it per class, or cheapen the per-call path.
   Also found, a contract defect: `CallHandle::cancel()` says it "completes the call at once as cancelled", but before
   placement it only sets a flag, and the call completes when its dial ends (up to the connect timeout; 5 s in
   `Client.ACallIsIdleFromWhenItWasMadeNotWhenItWasPlaced`). The fix is a once-only completion shared by the handle
   and the call. Fixed on `feature/macha-fixes`: `Client::once` makes the call's completion once-only, shared by the
   call and its handle, and a cancel or abort before placement posts "RPC cancelled" through it at once. The idle test
   failed at 500 ms before the change and completes in about 60 ms after it.
   `Node.GossipWaitsOutItsCapHoweverMuchDemandThereIs` failed once on arm64 ASan in CI (run 43534279154): the gossip
   round after its one-second step never reached A. The likely cause, unproven, is that the round is
   `broadcast_best_effort`, which sends nothing while the route table is busy, yet counts as the round, and the test
   froze time after the one step. The final wait now steps time on each try, as its first wait does; the frozen
   section still shows no gossip without a step. In production that costs one interval of gossip, by design.
2. P6's seven small fixes (Macha), then the owners' test seam, the advert-change watch and non-blocking logging. Five
   fixes are on `feature/macha-fixes`:
   - `idle_for` counts from when the call was made;
   - a const `Node::inbound()`;
   - `free_port` comes from 10000 to 32767;
   - `ClusterKey::from_master` and the two labels named once;
   - `DeferringHandler` takes the request by value, so a handler moves the payload out uncopied.
   Macha withdrew two on review: #13, `connections_canonical`, which Dannan has written since 3418733 (Macha's own hook
   wrote it again), and #11, first telemetry at join, inferred and never observed. macOS: 658 passed.
3. P2, the partition reading on `Nodes`. Even is a minority; a join adds to the agreed roster and only a retire
   removes. Built on `feature/partition`:
   - `membership::AgreedRoster`, persisted (`state/membership/agreed-nodes.bin`, DNNAGR01) and seeded from the known
     roster on first use.
   - `Nodes::partition()`, `watch_partition` and `unwatch_partition`, `members()` and `retire()`; an identity reset
     retires the stale id.
   - Hosted CI green on all 15 jobs (Debian arm64 664 passed, macOS 663). Built and tested on hosted CI only: the maintainer
     stopped Mac builds on 2026-11-14 and every Pi was claimed.
   - Lir and Lugh approved. Both found that joins during a split can give both sides a majority. the maintainer, 2026-11-14,
     directly: keep it as built, and document the hazard (done in `agreed_roster.h` and on `Nodes::partition`).
     Holding joins until the roster is whole, and counting a joiner only once a majority has seen it, were weighed and
     not taken.
4. P4, the class-aware worker pool with CPU pacing, from Dagda's `store/cpu_pacing.h`. Macha's pacing cases and a
   baseline run on the nodes are its proof.
5. P3, the shared public listener below the protocols, to Lugh's and Lir's combined requirements.
6. P5, small-message figures in `dannan-bench`, here first. Two real machines: the shared Pi 5 build servers
   node-a (192.0.2.11) and node-b (192.0.2.12), which the maintainer gave on 2026-11-13 for native arm64 builds
   and cluster tests. They are shared, so run at nice 19 under a directory of our own, and clean up. node-one and
   node-two, which run Macha, still wait for his word.
P7, Alpine in CI, is not now (the maintainer). Otherwise, fix what the Macha session or the port finds. arm64 runs on node-two at
nice 19 with GoogleTest in `~/dannan-arm64-deps/prefix`; the tests run there as root.


**The goal (the maintainer, relayed by the Macha session, 2026-11-06, in his words: "development will continue
on them with macha code frozen until they can answer Yes unconditionally, the entire reason for their
existence is this.").** Does Macha move onto Dannan with no change in data, functionality, reliability
and performance? Yes, with nothing attached. A restated, bounded or tolerance answer is a No. Today's
answer is No. Dannan's reason for existing is this; Lugh, Lir and AthenaSIP do not change that. Macha
stays frozen at the live nodes' baseline, `9a08846`. What only the maintainer or Macha can give goes to the Macha
session as a request, once. Sent (R1 to R6): which ruled changes count as change; a port branch in a
clone at `../macha-port`; the Pi baselines; two machines for a timed run; a tag and push; the real IGD
run.

**Dannan's list toward Yes.** Done (`dannan_tests` 568 on macOS, not yet rerun on Debian or arm64): the
storage key against Macha's own output; a 65,536-node roster with every kind of reset; files restored
byte for byte; G44's cases, G45's non-std throw (custody without certificates already had
`Node.OpensItsKeyCustody`); the importer writing `dagda/extents` as `Bytes{1}`; the supervisor clearing at
stop as Macha's does; the relaxed atomics read (parity file). Left, each needing R1 to R6 or the Macha
session: Macha opening a rolled-back state; widened goldens; arm64 repeats and a clang TSan attempt; a
two-machine measurement against Macha's baselines; a timed run; every seam owned; the facade itself. Facade writes the three `dagda/*` adverts until stage one.

**Last gate before the pause:** at this commit's code, Debian 13 plain, ASan with UBSan, and TSan, 562 each; macOS ASan with UBSan and TSan, 560 each with the BBR case skipped; no sanitizer reports. Compose bed: the two original cases pass; the relay measurement does not.

**Resumed 2026-11-06.** The pause (the maintainer: "Pause until it lands.") ended when Macha's old-code
removal landed: 0.93.4, tag on merge `9a08846`, live on both nodes. That is the baseline now. The
diff of `808fa0f..9a08846` over the moving files was read here: nothing in the transport, membership,
telemetry or config moves. The facade gains `startup.data_storage_degraded` and `NodeEvent::storage`
on a disk coming back. The torrent is leaving Macha, so no more torrent parity than the mapping
requires. Dagda's arbiter and `IoReserve` are on `sched::ClassWaits`, on its `feature/class-waits`,
local and unmerged until a tag has it: 449 of 449 on the Mac against `415c6c4`, no case changed, not
yet run on Linux. The goldens are re-cut at 0.93.4, in
`../macha/build/macha-fixtures/goldens-0.93.4/`, compared with its `mask-list-with-cac5998.txt`.
The arm64 run, node-two from `415c6c4` at the maintainer's word, read here from its outputs: plain 562 of 562,
ASan with UBSan 562 of 562 with no reports. No TSan on arm64: g++ 14's TSan refuses this kernel's
47-bit address space at start, so that coverage is x86_64 only. Loopback, under live replication and
load about 2.5, so not a baseline: 282 to 347 MB/s at the default frame, 103 to 128 at 4 KiB, idle
ping p50 under 0.2 ms, loaded p99 6 to 9 ms, peak RSS 177 to 207 MB. Macha's own baselines wait for its
import to finish. Open: the relay defect below, the real IGD run (at the maintainer's word), step 11's release (at the maintainer's
word).

Written for a session starting from nothing. **The plan is "The first cutover"
below, and it replaces the order in "Next".** the maintainer, 2026-11-05, relayed by the Macha
session and confirmed in his own words ("Do what the macha server agent says"):
replan on Macha's code. The source of truth is Macha's code at the baseline above, as it is, not the 2026-11-02 design and not the older baselines. Where they differ, Macha's behaviour is the plan and Dannan is reshaped to
it. A Macha defect found on the way goes to the Macha session and is fixed in Macha
first. `../macha` is read only from here.

Dannan **0.4.1** is the last release (`main`, tag `0.4.1`, pushed at the maintainer's word). It
has wire v1 and v2, level 0, channels, the roster feed, the stack's foundations,
identity, `dannan::config`, percent-encoding and `Readiness::declare`. Work is on
`feature/macha-parity`, off `develop`, not pushed. Gate: `dannan_tests` 560 on macOS, 562 on Debian 13;
no sanitizer run since 0.4.1. A read-only copy of Macha is under
`build/scratch/macha-cac5998` (`git -C ../macha archive`, untracked; recreate it if
gone).

The four documents this plan rests on:

- [`2026-11-05-first-cutover.md`](2026-11-05-first-cutover.md): the file table, every
  Status key, config key, state-file byte, journal line, hosted field and message
  number, and findings F1 to F22.
- [`2026-11-05-macha-test-mapping.md`](2026-11-05-macha-test-mapping.md): 152 in-scope
  Macha cases by fate, gaps G1 to G48, seams, fixture nouns, gates by step. Proposed;
  the Macha session confirms it.
- [`2026-11-03-macha-function-inventory.md`](2026-11-03-macha-function-inventory.md) and
  [`2026-11-03-macha-on-context-audit.md`](2026-11-03-macha-on-context-audit.md):
  re-based on `00861dd`, with a note on what `cac5998` moved. Of 71 assessed rows, 44 proven, 23 partial, 1 none, 3 Macha's.
- [`2026-11-04-macha-parity.md`](2026-11-04-macha-parity.md): the nine-item list, what is
  built, what was disputed.

Dannan is one of a stack: Dagda (`../dagda`, the store), Lugh (`../lugh`,
the directory) and Lir (`../lir`, MQTT events) are hosted systems on it,
each with its own session; what each owns is
`../dagda/TODO/2026-11-03-stack.md`, and the rules for all are
`CONTRIBUTING.md`. Ogma (`../libogma`) is just a library, not part of the stack
(the maintainer, 2026-11-04). Lugh pins 0.4.1 (Lugh `65cf596`; it reads its settings through
`dannan::config` and decodes with `dannan::encoding`, its own copies gone); Dagda is on 0.4.1 (389 tests; it
declares its own readiness planes, every stand-in for Dannan gone,
nothing more wanted for now);
Lir builds on 0.4.0 (`lir-node` reads its settings through
`dannan::config`, and its own percent decoder is gone for
`dannan::encoding`). the maintainer decided (via Dagda, 2026-11-04) that
Dagda's domain keys are wrapped to an X25519 key each node derives from
custody (`derive_local("dagda/wrap/1")`), its public half advertised and
signed with `Identity::sign`, not to the certificate's P-256 key: Dannan
gives no ECDH. A peer's certificate through the Context and the X25519
public-from-private helper shipped in 0.4.0. They send what they need from Dannan as messages;
nothing shared is written twice (Decisions).

The compose bed (`-DDANNAN_BUILD_COMPOSE_TESTS=ON`, `./build/dannan_compose_tests`,
Docker running) proves level 0 through real NATs; it is run by hand.

Read in this order: this file to the end of Standing rules;
`2026-11-02-dannan-plan.md` whole; the inventory; the head of
`2026-11-03-macha-extraction.md` and its file table;
`../macha/docs/principles-and-laws.md`; then, for the step in hand, the
Macha files the inventory names for its rows.


### The first cutover

One flag day: Macha on Dannan's transport and node with Macha's own store; it moves on when its tests pass.
The Dagda disk migration is a second cutover, later. Macha's message numbers
re-register from 512 with their payloads unchanged. The port's release is whatever
Macha's `develop` is at then.

**Test for what is on this path:** does the first cutover need it? Identity's
certificates, channels, punches and relays stay as they are, tested and shipped, and
get no more work for this; Macha runs on the cluster key. The AthenaSIP port and "the
six" stay off it too.

Each step is a `feature/macha-parity` milestone, gate green, committed and merged to
`develop`. The Macha cases named are its gates: `2026-11-05-macha-test-mapping.md`,
"Gates by step", lists them all.

| Step | What | Closes | Macha gates, for example |
|---|---|---|---|
| 1. Call semantics, **done** (460) | No-progress deadline and stall notice per call, off unless asked, as Macha applies them only to synchronous `call`. `net::CallWatch` on `Routes::call` and `call_and_wait`; `NodeConfig`'s four settings now default to off, which also ends the old 30 s; the node's own exchanges get `exchange_budget`, 30 s. Ruling A keeps the required deadline, so nothing more here. | F1, F2, F16, G11-G13, G18, G19 | `test_rpc_cluster`'s no-progress and liveness cases |
| 2. Lifecycle and readiness, **done** (472) | `Readiness::hold_until_marked` and `mark_complete`; first failure kept. A job on a closed session skips its handler. A failed inbound persist no longer restarts the loop. Escalation names the thread. Every thread supervised, with a guard test. `request_stop`; the layout check before the lock. | F5, F9, F12, G16, G41-G43, G45 | `test_every_subsystem_thread_is_run_supervised`, startup cases in `test_service_root` |
| 3. Transport proofs, **done** | The end-to-end cases Dannan lacks, including the 32 MiB overtake, and forged handshakes. They found no behaviour to change except G23, now matched at the maintainer's word: a call on a retired dial waits for the peer's session (`place_hook` forces it in the test). `ChoosesBbrWhereOffered` runs only on Linux (step 10). | G1-G10, G14, G15, G17, G20-G23, G25-G27 | `test_rpc_cluster`'s transport cases |
| 4. Membership proofs, **done but for G33** (503) | Resets, fences, forgetting, real dial-backs, retired numbers (`Routes::retire`), one-reading snapshot. No membership behaviour changed. G33 needs an fsync hold, Linux only as in Macha, so it moves to step 10. The empty-domain fallback is the facade's (F3). | F19, F20, G24, G28-G33 | `test_absent_nodes`, `test_rpc_cluster`'s membership cases |
| 4a. The goldens, **taken** | The Macha session's config, Status, route and journal captures at `cac5998`, in `build/macha-fixtures/`, local only. Reached: at most 381 of 494 Status keys, 31 of 83 journal lines; the rest stay unproven. | the goldens the port gates on | none; the port compares against these |
| 5. The journal, **written; golden check open** (517) | The 44 missing lines: subsystems, connectivity, thread faults, inbound, endpoint, reset, forgot, exchange failures, in Macha's words and levels, reworded only where Dannan lacks the field (no `hosts_extents` in the inbound line; `UPnP removal failed` names the error, not a code). `status::ThreadCpuReporter` per pool (ruling C), reaching io threads by readings posted to the pool, so an idle one reports late. Not every line has a case; the 31 lines the golden reached are compared at the port. | F13, G44, G48 | the journal golden, step 4a |
| 6. Telemetry and Status, **Dannan's part done** (524) | The hosted-field case; the table is in the spec, adopted by Macha. Real connection counts: `ClientStats` gains created (after the identity check) and canonical; `reused` counts calls placed on a route, close to but not exactly Macha's sites. Loops renamed (ruling B); truncated records; refusal rows. Byte identity against the Status golden needs Macha's facade, so it is the port's gate, not proven here. | F14, F15, G46, G47 | the Status golden, step 4a |
| 7. The importer, **done** (532) | `dannan-import-macha`: `MACHMEM1` to `4`, `MACHINB1`, `MACHTEL3`, both lock files, `--dry-run`, safe to rerun, keeps `*.macha` for rollback; Dannan's loader checks a roster before anything changes. Ran clean on copies of node-one's three files and a scratch node's. The hosted table and advert name are written in the tool, from the adopted table, not read from a place Macha owns. | F6, F17 | the state directory, step 4a |
| 8. Foundations proofs and the budget table, **done** | Ruling D: the table is in `2026-11-04-macha-parity.md`, every budget in Dannan's layer expressible. `sched::ClassWaits` is the shared mechanism, smaller than first proposed: waiters by class and the wait itself; rules, figures and leases stay the caller's. The ledger is on it. Dagda's rebuild is its own step, on a tag. Quota boundary, reassembly reserve, retry backstop, durable contents, every-mask tables, `Published`, Observation rows. | G34-G40 | `test_foundations`, `test_contract`, `test_observation` |
| 9. Measured gate, **tool done; no comparison yet** | `dannan-bench`: 32 MiB on DATA, CONTROL round trips under load, MB/s, RSS, over the per-call strand and timer the required deadline costs; compose-bed run. Recorded, never asserted. The laptop's numbers are not comparable to the Pis'. | parity 6 | Macha's baselines at whichever release is then deployed, when the maintainer says |
| 10. Linux, **done** | `test/linux`: Debian 13, g++ 14, Boost 1.83, which is now the minimum. x86_64 here, and arm64 on node-two without TSan (see above). It found and fixed two bugs macOS never showed: every inbound connection crashed under g++ (argument evaluation order, `net/server.cpp`), and stopping could destroy a condition variable in use (`end_operation`). It also fixed a punch failing 1 in 6 on Linux loopback, by retrying sooner after a refusal. One TSan report remains, 1 in 100 runs of level 0: Boost's `ref_count_down`, an acquire fence TSan cannot model. | parity 8, G1 | the Pis' OS and architecture; no Macha case |
| 11. Release | A tag at the maintainer's word, with its sanitizer runs. The port pins it. | | Macha's mapped cases green on it |

**For the hosted systems at the next tag:** `NodeConfig`'s `control_no_progress` no longer defaults to 30 s, so a call is watched only if it asks (`net::CallWatch`); `Routes::call` and `call_and_wait` gain that argument; the Context gains `wait_guard` and `refresh_public_connectivity`; `Readiness::fail` keeps the first failure; an escalated fault's text names the thread.

**The facade, not Dannan's, per the cutover spec:** the advertise-host and failure-domain
fallback (F3), building the gateway (F4), deriving Macha's events from `Nodes::watch` (F7),
keeping Macha's activity clocks (F8), `metadata_notice`'s registration (F10), `version` as
`kServerVersion` (F11), `memory_bytes`' meaning (F18), the replicas advert's reader (F21),
plugins rebuilt (F22), and the call filter that replaces send and admit seams.

**Seams:** none to build. Of the 10 cases using `FaultyLinks`, 7 test transport internals
and retire; the 3 Macha-visible ones only stall a message type leaving Macha's own node.

**Fixed 2026-11-06: relayed DATA had no flow control.** Circuits are now paced end to end by credit, carried on the DATA
lane at each hop, and handled on the session; `ComposeBed.MeasuresThroughNatsAndARelay` passes 5 of 5 (was 2 of 8). Wire v1, section 6.

**The rollback** is not "nothing on disk changed": 0.92.x refuses `DNNMEM01`, so the
runbook restores the `*.macha` files, losing only what was learned since (F6).

**Agreed with the Macha session, 2026-11-05.** The test mapping is confirmed, on
conditions: a retire takes effect only in the port commit that removes its Macha subject,
and the mapping file goes into Macha's tree with that commit; G43, G44, G45 and G48 close
before the port (G48 after ruling C); G41 covers both readiness differences. The hosted
ids (1024 to 1045), message numbers (512 plus the current number, with 549, 550, 560 and
636 unregistered), advert names and memory owners (`rpc_frame` 1, Macha's ten from 256)
are adopted as proposed. `frame_timings` keeps Macha's `read-ahead` spelling at the
cutover. The three metadata mutation types register `ordered`. Macha's 0.92.4 fixes the defects sent to it, and is the baseline. The
facade raises the remote metadata generation by compare-and-swap, as 0.92.4 does.

**Macha's code is frozen at `cac5998` until the libraries are ready (the maintainer, relayed by the
Macha session, 2026-11-05: "Macha has a working, tested codebase, this shouldn't be
modified until they're ready."). Macha can still produce artefacts for this plan.**

- **Step 4a: the goldens are the Macha session's to cut**, under
  `../macha/build/macha-fixtures/`, because it has the working build, the two-node
  fixture and the masking knowledge. Dannan keeps a local copy in
  `build/macha-fixtures/`, out of the repository at the maintainer's word (they hold node-one's host
  paths), and checks them
  against the cutover spec's 83 lines and 494 keys. A line or key the capture does not
  reach is marked unproven, not dropped.
- **Step 7's state directory** is there too, young and small; `membership-tombstone/`
  adds a real identity-reset tombstone and an absent node. Macha writes only `MACHMEM4`; `MACHMEM1` to `3` have a reader
  (`membership.cpp:12-16`) and no encoder, so Dannan builds those samples by hand from the
  reader's layout. A copy from node-one is better evidence and waits on the maintainer's word.

**Settled with the Macha session, 2026-11-05.** The baseline at `cac5998` stands: the Merkle
namespace is in it and on both nodes (tree-backed heads, SM19, re-rooted 2026-11-03), which
is what the maintainer means by the merge being done. The branch `feature/tree-native-namespace`
(`b080c38`) is a clean-up, unmerged, held by the freeze, and touches nothing moving here.

The node-one copy is at `../macha/build/macha-fixtures/state-node-one/`, three files, with
md5s, mtimes and the release in its README. It stays there, out of this repository, since it
names real hosts.

**The class admission generic** (`dannan::sched`, then Dagda's `DataResourceArbiter` and
`IoReserve` on it; agreed with the Macha session, not prototyped). It fits only if it can
express, from `cluster/data_work.hpp`:

- Three levels, asymmetric: foreground may use the whole capacity and is never refused for
  pressure; a waiting foreground closes both lower classes, a waiting loader closes only
  speculative; lower classes are bounded by the whole capacity and by capacity less reserve.
- An outside predicate for pressure: a loader is refused only when a foreground user is
  present (waiting, holding bytes or recently active), speculative by pressure alone, neither
  below `min_background` active lower leases. With no device, exactly the ungated admission.
- A count ceiling beside the byte budget.
- Waits: too large for its class fails at once; a context deadline wins; otherwise no-progress
  windows that any release re-arms, with the one `DATA credit wait abandoned` warning;
  refusals and waits counted once per waiter; cancel, expiry and stop count as cancelled.
- Control cannot enter the arbiter: it throws. A per-request `charge()` applies first.

The gate is Macha's `test_io_pressure.cpp` as moved to Dagda, with the cases the Macha session
named (`foundations`, `rpc_cluster`, `root_parts`, `torrent_disk_io`, `filesystem_fuse`).
`DataResourceStats`' fields keep their meanings: `/status/diagnostics` `data_resources` reads
them by name (`status_api.cpp:1010-1037`). Not folded in: pacing (`WeightedLoaderService`,
Dannan's `DutyShare`, where "paced, never stopped" lives), maintenance's byte credits, the
per-walk `Budget`, `DiskServiceMonitor`. If it cannot express these, it does not ship, and
that is reported rather than bent.

**From the maintainer, relayed by the Macha session, 2026-11-05.** The gate for the port is an independent
review by the Dannan and Dagda sessions themselves after their context is cleared (the maintainer: "by fresh
agents I meant the library agents, after a clear"), from the code and the nodes only, concluding no
loss of function, performance, reliability or data. Macha's order: old-code removal, then 0.92.6, then the Pi
baselines on that, then Dannan finishes on that baseline; Macha's freeze has those exceptions,
it says at each commit whether anything in Dannan's layer moves, and the goldens are re-cut
once at the end. The class admission generic is required before stage one, ledger first,
then Dagda, gated by every existing case on both sides. No soak between cutovers: a stage
moves on when its tests pass, node-two first. node-two is inbound capable, dialled at
node-two.example.net:7437.

**Pace, the maintainer, 2026-11-05:** run through steps 5 to 10 without asking, stopping before step 11's release. The real IGD run happens before the cutover, at his word when these steps are done. Dagda hears about the class admission generic now and rebuilds its two once it exists at step 8.

### Next

**Superseded in order by "The first cutover" (2026-11-05).** The steps below keep
their gates and their account of what was done.

In order. A build step and the port step that follows it alternate, so
the boundary is pulled on from Macha's side as early as possible. Nothing
here waits on a device, a carrier or another repository, except the items
under Waiting on the maintainer.

#### 0. This repository (2026-11-03)

- [x] `TODO/`: the plan, the record, the port proposal, the function
      inventory, the two design documents (the masters since 2026-11-04).
- [x] The design questions put to the maintainer and answered (Decisions).
- [x] `CLAUDE.md`, `CONTRIBUTING.md`, `.clang-format`, `basemind.toml`,
      `.gitignore`; a "Dannan extraction" section in Macha's
      `TODO/ACTIVE.md`.
- [x] The first commit on `main` (`2a923f5`); `develop` branched.
- [x] The build skeleton (2026-11-03): `CMakeLists.txt` with `project(dannan VERSION
      0.1.0)`, two shared libraries `dannan` and `dagda`, GoogleTest
      binaries `dannan_tests` and `dagda_tests` behind
      `-DDANNAN_BUILD_TESTING=ON`, `-DDANNAN_WARNINGS_AS_ERRORS=ON`, Boost
      (1.87 or later, Asio) and OpenSSL found from `/opt/local`, clang
      `-Wthread-safety`; the directory layout of the design (`dannan/` with
      `include/dannan/`, `reach/`, `net/`, `membership/`, `placement/`,
      `sched/`, `supervise/`, `identity/`, `status/`, `contract/`, `test/`;
      `dagda/` with `domain/`, `store/`, `ledger/`, `heads/`, `lease/`,
      `contract/`, `test/`); `--version` from a tiny `dannan-version`
      executable or a test, agreeing with the tag.
- [x] `docs/principles-and-laws.md`: a verbatim copy of Macha's, with one
      provenance line; cited by number from here on.
- [x] The first test fixtures under `dannan/test/fixtures/`: the gate and
      the free-port allocator (2026-11-03). Arriving with the steps that
      give them something to stand on: the stepped time source (step 1,
      with `TimeSource`), the in-process cluster of Dannan nodes (step 2,
      with the transport), forked-process isolation where a case needs it.

#### 1. The vocabulary (step 1) - done 2026-11-03

What the transport stands on, each small and specified: `sched/` (the
work classes `control`, `foreground`, `read_ahead`, `loader`,
`speculative` and `frame_for`; declared waits and the wait guard; the
retained-memory ledger with its three reserves and the reassembly reserve
inside one total, shrunk pro rata under a memory limit with one warning;
budgets, cursors and pages; the retry policy), `contract/` (thread safety,
`TimeSource` with a stepped source for tests, published snapshots), the
codec (Writer and Reader, byte-compatible with Macha's wire encoding of
integers, bytes, strings and the node record), the scoped logger, and
`durable_file`. Tests: the inventory's "Work classes, waits and budgets"
table whole and the time and durable-file rows of "Identity, time, state
files". Gate: `dannan_tests` green, every row named.

#### 2. The transport on Asio (step 2)

`dannan::net`, the first substantial piece, from the design's Level 1 and
the inventory's transport table, speaking protocol 23 byte for byte:
`SecureChannel` (the v15 handshake with the cluster key, X25519 and HKDF,
AEAD per fragment with counters, the session id, frame size negotiated
and bounded, the lane byte, shutdown and close under one mutex); the two
lanes and the probe lane; the open route table (16-bit type, registered
with lane, class, notification flag and handler; Dannan's reserved
numbers from the extraction document's seam 4; collisions refused); the
client (dial on demand and reuse, shared cold dials, simultaneous-dial
reconciliation, the outbound limits with the small-message reserve, the
pending-reply budget with the refusal's reason, stall notice and
no-progress deadline per lane, cancel, abort and promotion on both sides,
the health loop with per-peer backoff and the smoothed round trip from
pings only, the three broadcasts, reverse dial and maintained peers for
inbound-incapable nodes, the probe dial, traffic totals in one shared
instance); the server (accept, the pre-auth bound, session reaping with a
session count in its work stats, request classes with byte-bounded queues,
the fast-control allow-list, the per-peer-ordered bounded executor that
Macha's metadata mutations need, rejection counters, per-type and
per-frame timings, 0.91.3's reply rule); the executor rule native (every
completion posts to a caller-supplied `any_io_executor`; the blocking
call is a wait on it with its declared waits); `RpcLinks` as the seam
between the client and its sockets so tests inject faults. Open design
points to settle at the start of the step, with the maintainer if they change the
design: how the per-peer-ordered executor is expressed (a property of the
registration, recommended) and which of the server's queue limits are
Dannan's per-class budgets.

Gate: the transport table, every row, as `dannan_tests` cases (the 21
Macha cases of `c71370e` and the earlier ones are the model); the
two-process test against the Macha binary (`build-macports/macha` at
Macha's `develop`), both ways round: handshake, the Dannan node listed in
Macha's Status, `ping` and `members`, telemetry received, a DATA-lane
call; a frame capture of one session compared byte for byte with Macha's
own. Then tag `0.1.0`.

#### 3. Macha on Dannan's transport (port step)

In `../macha`, on `feature/dannan-port-transport`: first the port gate's
two goldens, written afresh (the config dump, field by field with
compile-time member counts, and the Status surface from two nodes in
process, as the deleted `2dfbb02` and `6a797af` did; their text is in
Macha's reflog if wanted), committed before the port so they measure it.
Then Macha links `dannan` at `0.1.0`; `cluster/net.{hpp,cpp}`, `message_routes.hpp`,
`frame_type.hpp` and `rpc_refusal.hpp` are replaced by Dannan's, with a
thin adapter where `NodeRuntime` expects Macha's names; Macha registers
its message numbers (the extraction document's seam 4 lists Dannan's,
Dagda's and Macha's); `Config` and `NodeRuntime` are untouched beyond
what the adapter needs. `CONTRIBUTING.md`'s line that Boost is not
required there goes. Gate: the port gate whole; `test_rpc_cluster.cpp`
every case; the two-process mixed-build test (0.91.2 or 0.91.3 binary
against the ported binary); the Status golden (RPC and work stats are
fields of it); a deploy to the live nodes. A Macha release, numbered by the Macha session.

#### 4. The control plane (step 4, in sessions per table)

- 4a `membership/` and `placement/`: the gossiped roster with the
  grandfathered `NodeInfo` record, direct liveness and `dead_after`,
  forgetting at the horizon, persistence under the state path, identity
  association resets, flags as a capability set reading the same byte,
  `all_known_reachable`, the write-floor advertisement; rendezvous and
  capacity-aware placement, failure domains, commit-replica ordering.
  Tests: the inventory's "Membership" and "Placement" tables.
- 4b `identity/` v1 (the cluster key file, the durable node id, the
  durability epoch, the state-path lock), `reach/` v0 (`inbound_capable`
  resolution by dial-back, persisted, re-probed by cadence; UPnP, external
  IP and the self-probe as `PublicConnectivity`), `status/` (telemetry
  gossip with the grandfathered record, activity clocks, node events, the
  Status surface with `publish` and `counter`, observation windows).
  Tests: "Public connectivity", "Telemetry and status", the rest of
  "Identity, time, state files".
- 4c `supervise/`: the supervisor, plugins discovered from a directory,
  the build-identity check, decline, fault and rebuild, the registry by
  name, startup progress and its no-progress exit, the lifecycle stop
  token. Tests: the "Supervision" table.

#### 5. The node and `dannan::Context` (step 5)

Dannan's node: the control plane assembled (what the extraction document's
seam 2 lists for the first class), the control routes it binds, the
membership, connectivity and telemetry loops, `refuse_impossible_cluster`,
readiness, stop and cancellation; `dannan::Context` with the design's
nouns (Nodes, Routes, Channels v1 as notify on CONTROL and bulk on DATA,
Identity v1, Budget, Faults, Time, Status), written as a spec a second
implementation could satisfy. Gate: a Dannan-only two-node in-process
cluster; a Dannan node joining a running Macha cluster as a bare member
(the two-process test grows); a hosted system that is nothing but a
counter runs on it.

#### 6. Macha on Dannan's node (port step)

In `../macha`: the config split (seam 1 of the extraction document, now
`dannan::Config` read by Dannan and the rest Macha's) and the
`NodeRuntime` split (seam 2: Dannan's node under Macha's facade, which
keeps the advertisements, the generation announcements, `hosts_extents`
resolution and the playback budgets); `subsystem/*`, `contract/work`,
`retained_memory`, `time_source`, `membership`, `placement`,
`node_identity`, `public_connectivity`, `telemetry`, `activity_clocks`,
`node_events` replaced by Dannan's; `SubsystemRegistry` publishes by
name; the FUSE and torrent plugins load through Dannan's supervisor. Gate:
the port gate whole, the config golden and Status golden byte-identical,
the plugin cases, the live nodes. A Macha release, numbered by the Macha session.

#### 7. Dagda (step 7, in sessions per table)

From the design's store sections and the inventory's store table, byte
compatible with layout v18 and protocol 23: `domain/` v1 (one domain,
every node a member; the blind role specified, not yet exercised);
`store/` (local stores, packs, pool, durability domains and tickets,
I/O pressure, the persistent cache, retention); `ledger/` (the trie, the
diff, the union, the held and retention ledgers, reference counts, the
horizon builder taking a `ReferencedSets` provider, the three destructive
gates, GC's two sweeps); `heads/` (the opaque commit DAG: commits,
acceptance at the write floor with certificates, head sets, per-origin
dots, compaction, the Merkle tree over keys, the reconciler calling the
owner's merge, conflicts as durable records, `replicas: N` per space
with CONTROL placement and forwarded reads; the grandfathered FS codec as
a codec the FS supplies); `lease/` (the lease and the claimed collection
templates, `TorrentRequest`'s rules as the first instantiation with
identical bytes); `dagda::Context` (Domains, Objects, Claims, Heads,
Leases, Tickets, Retained). Gate: `dagda_tests` from the inventory and
`VALIDATION.md`'s gates; the three gates the extraction plan names
(divergent heads reconcile with no lost commit; repair by diff converges
after a partition heals; a torn volume rejoins without hand repair) in
process; the two-process test with objects on both lanes, commits both
ways and a divergence merged against the Macha binary.

#### 8. Macha on Dagda (port step, the snapshot last)

In `../macha`, in the extraction document's order for seams 6 to 9: the
reachability provider (the catalogue supplies its sets; the ledger stops
including it), the lease template (`TorrentRequest` through it, bytes
identical), opaque heads (`MetadataSnapshot` divided into Dagda's head
record and the FS state blob under the grandfathered codec;
`metadata_merge.cpp` to `filesystem/` as the FS merge; `MetadataView` as
Macha's facade), then the FS through the two contexts alone
(`SubsystemContext` stops handing out `filesystem`, `hydration`, `ingest`
and `local_state`). Gate: the port gate with the mixed-build test
(baseline binary against the ported one: a cluster, commits both ways, a
divergence merged, the result identical from either side);
`macha-metadata-dump` identical on a fixture state directory; the live nodes for
the period the extraction plan names. A Macha release, numbered by the Macha session. After this
the door exists, and the second hosted system comes through it and
nothing else.

#### 9. Level 0: reachability (step 9) - done, compose bed only; the chaos cluster waits on the maintainer

First the compose cluster (the maintainer: compose only): one machine, docker
networks for NAT, a scenario runner for terminate, partition and clock
skew, the port gate's checks runnable on it. Then `reach/` in full:
observed-address learning from every inbound frame, confirmed only when
another node has reached them; path classes tried in order per pair; the
punch broker over CONTROL with TCP simultaneous open; relay by a node
with the `relay` capability, CONTROL relay unconditional, DATA relay
charged to the relaying node's loader class and published in Status; a
path change as a reconnect under the same identity. Protocol 24, the
first bump, rolling. Proven by making half the compose cluster relay-only
and asserting the same gates; then on the chaos cluster when there is one
(Waiting on the maintainer, 2).

#### Foundations for the stack (2026-11-03 night, under "no duplicated code")

Dannan is the one home of what Dannan, Dagda and Lugh all need. Written
here from Dannan's design (Lugh's code read for what it does, never pasted),
each announced to the Lugh and Dagda sessions as it lands, so they delete
their copies:

1. Secure memory: key material locked in RAM, kept out of core dumps and
   forks, wiped on release; a `Secret` that cannot be logged.
2. Signing: EC P-256 (ES256) and Ed25519, sign and verify, PKCS#8 keys.
   Step 10's CA uses them too.
3. Node key custody, an early slice of step 10: the node's private key
   and the root Dagda seals node-local keys under, loaded from a sealed
   systemd credential or a typed passphrase, held in secure memory.
4. Fuzz targets for every parser of untrusted bytes (`dannan/fuzz/`):
   handshake, frame header, assembler, node record, telemetry, the level 0
   payloads.

5. Channels with named delivery contracts (plan, "Level 1"): notify
   (CONTROL, at most once, dropped under pressure), stream (CONTROL, at
   least once, a per-origin sequence, bounded replay from the sender),
   bulk (DATA, backpressured, acknowledged); subscription node-local by
   topic prefix, gossiped as an advert, so a publish goes only to nodes
   with a subscriber. Retained is Dagda's (a notify whose last value lands
   in a head). Lir's lir.notify, lir.seq and lir.bulk sit on these.
6. A membership-change feed (joined, left, changed) with each node's
   incarnation, the durability epoch carried in the node record.
7. The node opening its custody (`NodeConfig`), its node key and derived
   keys reachable through the Context's Identity.

Lugh keeps what only Lugh needs: HMAC-SHA1, base32, base64url, JOSE.
Argon2id moved here: custody stretches a passphrase with it too.

#### 10. Identity (step 10) - done 2026-11-04, released in 0.3.0

Requirements from Lugh (2026-11-03 night), part of the step: a single
node revoked and refused at once (proposed: a CA-signed, grow-only
revocation record, gossiped and persisted like an identity reset, refused
at every handshake and its sessions closed); and a node's private key held
as Lugh holds its master key (a TPM-sealed systemd credential where there
is one, locked memory, never on disk in clear), since Dagda wraps domain
keys, Lugh's among them, to node certificates. And the scope seam:
`contract::ScopeSource` declared here, `Identity::verify` over it, Lugh
installing the source (the stack document).

AthenaSIP's `cluster_ca.cpp` written into `identity/` in Dannan's style;
Macha's shared cluster key becomes a one-class CA; `SecureChannel` keys
from the certificate; the node id is the certificate's. Protocol 25, the
second bump, rolling, and the moment the grandfathered wire records
(`NodeInfo`, telemetry) gain their generic advertisement maps and the
capability set leaves the flags byte. Scope looked up in the Lugh head at
write time with a short-lived credential as the fallback.

#### 11. The AthenaSIP port (step 11)

`Datastore` and `EventSystem` implemented as Dannan-backed drivers behind
the existing plugin interfaces, the SIP stack untouched; heads for its
records, notify channels for its signals, leases for trunk registration,
presence takeover and the orphan-call sweep, per-origin counters for
`counter_add`, retained status from gossip, `AddressDiscovery` retired
into level 0. Redis and Mosquitto become optional, then go. Gate:
`test/e2e/cluster.sh` with the second node behind CGNAT and no public
address. The extraction document's "What AthenaSIP needs" has the
mapping.

#### 12. The six (step 12)

Event system, KV store, git forge, compute, mail, general filesystem, in
that order. Any core change one of them needs is a step proven on Macha
and AthenaSIP first. Not planned here.

---

