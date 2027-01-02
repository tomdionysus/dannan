# Dannan - Active Work

Last updated: 2026-12-29. 0.15.0 is released (main 80c2d952); the one next release is 0.16.0.

**What Dannan is for (the maintainer, 2026-12-29).** The Tir stack is soft-cluster distributed computing; Dannan is its core layer,
whose job is to form the cluster and keep it formed. Nodes come and go, for a while or for good, as normal operation. Its rules are
[`docs/rules.md`](../docs/rules.md), each proved at every landing and release by named multi-node cases; a rule with no case is a gap.

## How these files work

- **This file is the plan:** the state now, the work in order, each open item with its owner and what it waits on. It is kept short
  enough to read whole at the start of a session. Nothing finished stays here.
- **[`DECISIONS.md`](DECISIONS.md)** holds the decisions that govern work, newest first, with its own guide at the top. They are not
  reopened without asking. A new decision goes at its top with its date, who ruled and the reason.
- **[`COMPLETED.md`](COMPLETED.md)** is the record. A finished item moves there with its gate counts, from real output.
- **[`README.md`](README.md)** lists the dated notes in this directory and says which still govern work.
- **[`2026-12-29-plan-archive.md`](2026-12-29-plan-archive.md)** is this file as it stood before it was cut down on 2026-12-29, word
  for word, without its decisions. It is read to trace an item, never for direction: where it and this file differ, this file is right.
- **The masters,** the repository's own copies (the Claude Docs the projects started from are never read for direction):
  - the rules Dannan is gated on: [`docs/rules.md`](../docs/rules.md);
  - the cluster design, the master since 2026-12-26: [`2026-12-26-cluster-design.md`](2026-12-26-cluster-design.md) (build steps 0 to
    9), with the record of the rulings behind it in [`2026-12-25-cluster-model.md`](2026-12-25-cluster-model.md);
  - the first design: [`2026-11-02-dannan-plan.md`](2026-11-02-dannan-plan.md); the stack's items:
    [`2026-11-20-stack-plan.md`](2026-11-20-stack-plan.md); the crypto design: [`2026-12-06-crypto-ports.md`](2026-12-06-crypto-ports.md);
  - the named orders: [`2026-12-11-named-orders.md`](2026-12-11-named-orders.md).
- **Scratch** is under `build/` of the main checkout (`/Users/tom/devroot/dannan/build/`), untracked. A path below that starts
  `build/` is there.

## Standing orders

- **0.16.0 is the goal (the maintainer, relayed 2026-12-29 19:14Z):** "Direct the Dannan and Dagda work to complete. It's important
  that Ilmarinen becomes a useful system once again." Ilmarinen builds on Dannan 0.16.0. One release, with the whole line (the
  maintainer, relayed 2026-12-26: "Keep one release").
- **Fixes first (the maintainer, 2026-12-29: "Resume, fixes first").** Each fix is made at its cause, its tests come from the
  specification, red is shown before green from real output, and it is sent to the coordinating session as it lands. Work goes on
  without waiting unless a ruling is needed.
- **Forced tests and named orders (the maintainer, relayed 2026-12-11: "bullshit brute force 1000 run testing is poor engineering and
  will not be tolerated").** A race is found by reading and shown by a test that forces it; where it cannot be forced, the missing
  seam is the work. No seed loops, no repeats, no soak. The seed sweeps stay untouched until the orders cover them; no test deleted,
  no count dropped, no seed count raised.
- **The rules gate (the maintainer, 2026-12-29):** "At each milestone, I need an automated, stated check that makes sure that these
  rules are obeyed. They are the literal point of the system." A skipped case or a filter that selects nothing fails the gate.
- **Dannan transmits and never stores (the maintainer, 2026-12-29; rule 15).** It is orchestration and a library, not a data store.
- **No 0.16.0 landing counts as proved until it is re-gated** on the final tree. Tags, live installs and force pushes need the
  maintainer's yes; a tag, a version step, packages or an announcement also need the coordinating session's fresh yes.
- **A full review of all code (the maintainer, 2026-12-29), once the work in hand is done,** so that no sabotage, idiocy or bullshit
  from the Opus 5.6 window (2026-12-26 17:30Z to 2026-12-29 12:56Z) remains: "The bad model straight up lied about capabilities, and
  ignored instructions. We cannot afford that." Every claim of capability is checked against code and a test that proves it; every
  instruction of that window is checked for being followed. Findings are reported before anything is fixed. Owner: this session.
- **GitHub only.** The forge is decommissioned (2026-12-27): fast-forward pushes, no deletions. Its branches and tags are all on
  GitHub; two verified bundles are in `build/forge-dannan-20261227`.
- **Heavy work runs on the Pi build cluster** under the claim board (this session is "Dannan"; `-j2`, nice 19; second in the queue
  after Forest Quest). A branch is compiled with clang and the warning gate before it lands (`build/clang-develop.sh`), and gets the
  hosted `check` and `tidy` steps too (`build/branch-ci-steps.sh`): gcc makes neither check.
- **Background jobs die with the session.** After a clear, check each log's tail and the claim board, release a claim whose job is
  gone, and run the job again rather than assume it finished.
- **This Mac's disk is nearly full** (10 GiB free on 2026-12-29, mostly not this repository's). Look at `df` before a long run that
  logs here. Delete nothing outside this repository.
- **Syncing a tree to a build host (the coordinating session, 2026-12-29):** `rsync -a --checksum --no-times`. Kept file times let
  ninja skip a changed file and count a stale object. The scripts in `build/` sync with `-rlp --checksum` and no `-t`, which is the
  same in effect; a break is taken back with a plain `cp`. Remote jobs run by `ssh -tt` and `exec timeout` over a copied script: a
  plain ssh leaves an orphaned build holding a Pi. A gate runs with `J=1` when one core is claimed.
- **After every push to develop,** follow the hosted run to its end and tell the coordinating session the result. A landing is not
  finished until its run is green. Each landing goes to the coordinating session with its counts, from real output.
- **A consumer's ask is not a reason to change Dannan:** it is checked, a real hole proven, and the maintainer asked first.
  Questions from TirML and Forest Quest are the maintainer's to answer.
- **Before any release, LLMS.yaml is read whole against the release's code, documents and packages** and brought up to date; no
  release is tagged without Doxygen comments, guides and examples for what it adds.

## Resume here

**Resume here, 2027-01-02 12:50Z.** feature/clock-at-join (build/wt-clock, local only), head cd6b2788 (the stamp reds, committed on 48429382). Every commit on it is ACCEPTED by the coordinating session (9dae3978 reds: 10 ran, 2 passed, 8 failed, each on its own fault; 48429382 named: 50 of 50; 48429382 accepted by reading).
- **The whole suite at 48429382 is RED** (saturn, raw build/raw/wt-clock-48429382-123416Z-named-clocksuite-tests.log): 3650 passed, 10 failed, then the binary aborted in SimClusterList.WhatAHostDeclaresIsShownFromTheFirstRecordAndAfterAChange ("terminate called after throwing ClockOutOfBounds"). Reported to the coordinating session; no mend until its word.
  - **The abort, a fault in the code:** every chain writer stamps through `_hlc->now()` (node.cpp 1520, 1570, 1613, 1625, 1642: found act, desk, silence, leaving, declaring), inside a ChainDriver Wanted (chain_driver.cpp 294, Core::turn) or, for SilenceWatch::Core::conclude (silence.cpp 239), outside one; nothing catches ClockOutOfBounds, so a node out of bounds throws on the driver's strand and the process ends. Before the branch this needed a node judged out of bounds at run time or stamps past max_ahead; now every node is out of bounds until its verdict, so a restarted member's Declaring round throws. Proposed mend: the driver treats a Wanted that throws ClockOutOfBounds as not judged (asked again at the next turn, ending at its deadline as now), and conclude() rests when no stamp can be had; the red is that case (deterministic, World 2713).
  - **The 10 failures, tests written before the verdict:** AdminDannanRoutes.BoundsSayWhatEachAdminRoutesBoundsEnded (expected list lacks PUT /api/v1/dannan/clock); Node.TrueTimeIsTheWallWidenedByTheBoundAndNothingOutOfBounds (a node never judged has no interval); Node.ThePhaseFollowsTheDeclaredPlanes and AHostedSystemDeclaresItsPlanesBeforeStart (the clock plane is declared too); the six HLC ceiling cases node_test.cpp 2929-3080 (stamps on a node never judged). Proposed: adjust, never delete: the route added to the list; the clock cases stand in for the verdict with set_out_of_bounds(false) first, which keeps the max-ahead throw at 2949 on its own rule; the phase cases wait for the clock plane before their asserts.
- **The coordinating session's rulings on the red suite (2027-01-02, ACCEPTED with additions):** (1) Core::turn chooses only among jobs judged at this version with a change, returning if none; the narrow red has a second, stampable job queued behind one that cannot stamp, and it goes ahead; (2) catch inside the erase_if predicate, per job; `sent` untouched so may_yet_be stays true; (3) the ceiling's std::runtime_error (a full disk) too, handled at the stamp, not by catching every runtime_error of a Wanted: one small "no stamp now" type the chain's stamp ports throw, with its reason, made where node.cpp binds them; one red for the ceiling; (4) a job ending at its deadline for want of a stamp says so with the clock's or disk's words, logged once per job; (5) conclude (silence.cpp:239) rests, its own red; (6) found_act.cpp:87 FoundAct::Run::asked stamps outside a Wanted: catch before the stage moves to founding, answer unavailable "nothing was begun" with the reason, its own red; and answer: can a node with no founding and no peers reach its verdict, how soon after start; if an operator's first found would normally meet this, it waits within its deadline instead of refusing; confirm join.cpp:129 is inside a Wanted; (7) the ten adjusted, none deleted: AStampWhoseCeilingTheDiskRefusesIsNotIssued also asserts the throw is NOT ClockOutOfBounds; judged_within() only on nodes never started; (8) 4039 were to run and 3660 ended: reds at their own commit, mend, named cases once, the whole suite once more (the gate), clang and tidy, squash; counts and the mend's diff to the coordinating session before the merge. Docs: the three adapters rename their base to ConfiguredUsers, nothing more (the coordinating session tells them).
- **In hand:** the red commit is cd6b2788; its reds run on saturn under the claim "stampreds" (run 1: the driver, silence and found act cases; run 2: the node case alone, as it can abort; logs build/stampreds1.log and stampreds2.log, raw under build/raw). Each must fail on its own fault; then the mend commit. The lone node's verdict timing, for the coordinating session: a node with no founding, no configured set and no serving nodes reads as unfounded at its first membership pass, about one heartbeat after start, and is judged at once with the set {self}; clock_join_wait (30 s) applies only with no roster read. So an operator's first found can meet "no stamp", hence FoundAct waits within its deadline. join.cpp:129 is inside a Wanted (confirmed). The red commit: interface only in chain_driver.h: `cluster::NoStamp` (a runtime_error the chain's stamp ports throw), `ChangeCame::How::no_stamp` and `ChangeCame::why`, `Ports::unstamped` (told once, at the job's end for want of a stamp). Reds: cluster_chain_driver_test (a NoStamp job ahead of a stampable one: the second goes ahead, then the first is made; always NoStamp: no_stamp with why, told once), cluster_silence_test (stampless conclude rests, marks later), cluster_found_act_test (stampless waits and founds once the stamp comes; never: unavailable, "for want of a stamp", "nothing was begun"), node_test (lone keep_list node judged, the clock dir ENOSPC, the wall moved on: found_act answers unavailable with the disk's words; cleared, it founds). Mend: node.cpp binds one stamp port turning now()'s runtime_error into NoStamp; the driver catches NoStamp per job in the erase_if, picks only judged jobs with a change; conclude rests; FoundAct retries begin() each heartbeat, its late answer names the reason; Leaving maps no_stamp to unavailable with why. Each abort-prone red runs in its own named run. Then the ten adjustments (node_test 191, 1637, 1727, 2929-3080 via judged_within() on nodes never started, 3048 also asserts NOT ClockOutOfBounds; admin_dannan_routes_test 440 gains "PUT /api/v1/dannan/clock" after the GET).
- **Next, in order:** the rulings above; the whole suite once; clang with the warning gate; clang-tidy on neptune or mars; the counts to the coordinating session; the squash onto develop with the count; the hosted run followed; the consumers told; COMPLETED.md (the stop finding's record is in TODO/clock-at-join.md); the rules gate.
- **After the clock merge, two small branches, red first, into 0.16.0 before the rules gate** (the coordinating session, 2027-01-02):
  1. **run_node_program** runs every stop step after one throws.
  2. **No "0 of 0"** (accepted design): UserStore gains pure virtual `spread_of(keys, deadline, executor, done)`, writing nothing, counting the members that hold each key's current entry or a later one; `held` is a lower bound; ClusterAdministrators::remove (cluster_administrators.cpp:463) and seed (:486) ask the store instead of answering {0, 0}; change() with nothing to write counts the same way. Points to keep: (a) first red: remove with the others out of reach answers 1 of n, the same remove again answers 204 with no Tir-Spread; assert at the route and at ClusterAdministrators; keep a timed_out case beside it; (b) several keys: held = members holding ALL of them; (c) remove's repeat counts the removal alone, valid only because a change is whole: say so in the comment; (d) seed: read seed_judged() and count what is really needed (is it one change?); (e) a count that cannot be had is success with what was counted, never failure; answer as soon as held reaches sought; "hold" means what change() counts (durable); (f) every key in not_here, or spread_of on a key not held here: 0 of sought; (g) sought stays the adapter's choice (a majority say). The changelog and upgrading.md name the new pure virtual, and tell a host built against develop that the old `UserStore` with `users()` (9aaf3e0a) is now `ConfiguredUsers` (0b4bde6e; neither is in 0.15.0). Ruled 2027-01-02: a count not had is success with the lower bound (Aonbharr keeps `unknown`, on purpose); several keys count the members holding ALL. Adapters on unmerged branches, written to the old interface: Louhi AdminUsers, Manannan LocalAdministrator, Lir ConfiguredUsers (the coordinating session tells them). Aonbharr asked how it counts (no Dannan adapter known outside the test fake; Macha, Mimir, Lugh and Aonbharr hold none). The diff to the coordinating session when green.
- **Claims:** saturn, 1 core, "stampreds".


- **Fix 4 landed** as 18e3d19e and **5b** as 14f7c50a (COMPLETED.md has their gates). Hosted run 52732655255 on 51f1c175
  (fix 3 and fix 4 together) was green in every job, release 3921 of 3921 on both arches; the coordinating session takes it as
  the whole-suite run of develop's head.
- **Fix 6** (`feature/convergence-repair`, `build/wt-fix6`, not pushed; 622438cc mends the -Wshadow), on saturn
  (`build/fix6-proof.log`, the remote `/root/dannan-wt-fix6-named-tests.log`): the red is seen (with repair never started,
  Simulation.ReplicasLeftApartConvergeWithNoLaterCommand fails at sim_agreement_test.cpp 1222). The suite is RED and HUNG:
  553 passed, then five failed: AcceptLives (three), DecidingHalf.TheSecondOfTwoLongAwayIsBroughtAllItMissed
  (agree_registers_test.cpp 2243, "8 answers crossed with nothing owed") and PrefixGuardedChange.AChangeBetweenTwoPagesOfTheReadFailsTheGuard
  (agree_prefix_guard_test.cpp 580-582); then CallDeadline.NothingOfAChangeIsSentAfterItsDone hung until the 2 h bound. Reading:
  the repair, now on by default, sends traffic that step-driven tests counting exact messages or pages do not expect (2314:
  "the slot was looked through while its accept was on its way"). To find, before any change: whether each wants repair off in
  its fixture or the repair is wrong there, and why CallDeadline hangs. Not landed. The coordinating session's limits
  (2026-12-30): a fixture may turn the repair off only where the line is purely an exact traffic count, and then the
  property behind it gets a case with repair on; a safety line (AcceptLives 2314, PrefixGuardedChange 580-582) must pass with
  repair on as shipped, and is a fault in the repair until shown otherwise. The hang first, and a per-test bound for the suite
  so a hang fails in minutes naming the test. Report per test (count or property, and cause) before any mend. CallDeadline's
  loop drains `while (!proposing.waiting.empty()) proposing.wake();` (agree_registers_test.cpp 4244): a repair that always
  re-arms would never let it end. Read in the code: `Replicas::schedule()` (wt-fix6 agreement.cpp 4675-4679) arms the next
  tick after every visit while the space is served, so such a loop never ends. Owed next, in order: the per-test reading
  (AcceptLives 2314 and PrefixGuardedChange 580-582 as properties: does the repair's page read, or its merge write, race an
  accept in flight or slip a change past the guard; DecidingHalf 2243 perhaps a count); a per-test bound for the suite
  (gtest has none: a watchdog in named-remote.sh or the test main); then report, then mend.
- **JSON depth landed** as a96152e6 (COMPLETED.md has its gates); Ilmarinen told.
- **SimStreams teardown landed** as 9f3e8163 (COMPLETED.md has its times and reds); the whole suite is the hosted run on it,
  still to follow. The coordinating session's two follow-ups (2026-12-30): (1) say where ANodeCutOff's 512 ms goes, and if
  it is a real-clock wait in the test it moves to injected time as an item; (2) list every test that calls `stop()` or
  `stop_accepting()` from a test thread over a stepped world (SimStreams, node and cluster tests); they are mended with the
  async form (ii) when it lands in 0.16.0.
- **Stop-order design, the unchecked rows read** (`build/stop-order-checks.md`): `_leaving`, `_declaring` wait on their lock
  but read `ports.member->view()` before it; `http::Server::stop` and the 1658 clear do not wait; the listener's stop is the
  SimStreams one; `_shares` is safe.
- **The coordinating session's sim-clock finding (2026-12-30), read at the 0.14.2 pin:** already fixed since 0.15.0 (Lir's,
  COMPLETED "0.15.0 step 4"): `Time` and `NodeClock` are `WorldClock`s, which override `wake_at`. The default's 0 stays polled,
  as the real clock's is (accepted). The doc line on the default is in (time_source.h 61-63).
- **Move a claim's "until" before chaining a job on it** (the jupiter claim lapsed at 09:41Z under the JSON depth job).
- **develop** is d2891098 on GitHub; main is 80c2d952 (0.15.0). The two hosted reds of 106bacc7 are mended by row 1
  (COMPLETED.md). Hosted 52820398185 on a1c691b1 (= d98302b2 outside TODO/) was green, 18 of 18.

**In progress now (state at 2026-12-31 23:55Z):**
- **Row 1 landed** on develop as b1b7ccb8, COMPLETED.md has its gates and blame; hosted 52870031910 green, 18 of 18,
  3936 in each whole run. Its worktrees and local branches are deleted.
- **Base ASan answered** (mars, 2026-12-31 01:16Z to 02:24Z, raw `build/raw/base-asan-d311af5e-011649Z-*`): on d311af5e,
  with ASan+UBSan and detect_stack_use_after_return, the pair in order in one process 2 of 2, `Node.*` 130 of 130,
  `RosterDriver*:RosterKeeper*` 20 of 20, no sanitizer line. So the shard split is not why hosted ASan missed it: the
  fault is a race, and ASan reports only an access that happens; an unforced run does not hit the window. The
  deterministic red (the held sink) is what shows it. Forced on the base (row 1's red applied to d311af5e,
  `build/base-forced-red.patch`, the coordinating session's yes), ASan names it: heap-use-after-free, READ in
  `Node::after` (node.cpp 2313) from the schedule port (node.cpp 1091) called by `RosterDriver::Shared::finished`
  (roster_driver.cpp 93), in the 15376-byte Node freed by the destroyer thread (raw
  `build/raw/base-forced-sinkfirst-d311af5e-023444Z-*`). No blind spot: forced-order reds are the gate's defence.
  - A fixture fault found on the way, in row 1's red on develop and row 2's: the HoldingSink is declared after `Io`, so
    on a red run the test frees the sink while an io thread is still in it, and ASan stops there first (raw
    `build/raw/base-forced-d311af5e-022716Z-*`). Harmless on a green run; it hides the fault on a red one. Mend on
    row 2's branch, test only: the sink declared before `Io`.
- **Row 2 landed** on develop as 2ee83376 (StepGate moved out, its 7 tests, the ServedGate mend); COMPLETED.md has
  its gates. Hosted 52899718681 green, 18 of 18, 3944 in each release
  run; its worktrees and branch are deleted. Next: rows 4-9 and the two do-not-wait rows of node-stop-order.md, rows 5,
  6 and 8 through StepGate where they have steps.
- **Row 4 landed** as 2b25b14e (COMPLETED.md); hosted 52984332172 green, 18 of 18, 3945 in each release run.
- **Row 5 closed**: hosted 52993448785 on d2891098 green, 18 of 18, 3946 in each release run (verified by the
  coordinating session). Its worktree and local branch are deleted.
- **Rows 6 and 6b landed** (98dbe766, 6276c3ad); hosted 53002602068 (3948) and 53006951841 (3950), 18 of 18 each.
- **Row 7 landed** as 69f553c9 (identical to 93a98e01); its hosted run is followed to its end.
- **Row 8 landed** as cef7472d (tree = the tested c2a16367; COMPLETED.md has its gates), verified by the coordinating
  session. Its local worktrees and branch are deleted. **Hosted run 53051802415 on it is RED at tidy (x86-64)**:
  bugprone-use-after-move at founding.cpp 852 (`executor`, `done`), raw `build/raw/tidy-53051802415.log`. The moves
  (844-845) and the post (852) are on exclusive paths, so nothing is used twice at run time, but the gate is red.
  Reported to the coordinating session at once; the rest of the run was still going.
  - The mend: `feature/founding-tidy`, `build/wt-tidy`, cc446fc3 (local). The act is built whole before the lock and
    a refusal is answered through it. Owed: clang-tidy on founding.cpp (only neptune and mars have it; saturn is down
    since 23:00Z), the whole suite, clang, then land ahead of row 9.
- **Row 9** (`feature/roster-stop`, `build/wt-row9`, local; `build/wt-row9red` detached at 21e77163):
  - The finding: `catch_up_on` and `Recovery::moved` checked `closed`, let go, then called the store across a load,
    so a keep and the roster store's first-keep hook (node.cpp 1017) could begin after Agreement::stop returned.
  - The reds are committed, not yet run. 1f195975 adds `slow_load` in the sim Store and
    Simulation.ACatchUpStoppedInsideItsInstallKeepsNothingAfterTheStop; 21e77163 adds
    Recovery.ARecoveryStoppedInsideAMovedSlotsRecordKeepsNothingAfterTheStop (a 5-node transfer of slot 0 off the
    lost node).
  - The mend is 8d1a2081. `Core::into_store` makes each store call under a shared hold of `lifetime`, refused once
    closed or ending, with InPort set, and every continuation is posted to the caller's executor.
    node_stop_order.h's row and node-stop-order.md step 4 say why it uses `lifetime` and not StepGate (the same parts),
    what the port promises (agreement.h 81-82, 142) and the lock order.
  - The coordinating session's three points are answered (message of 2026-12-31 ~23:50Z), awaiting its reply. Its
    ruling is asked on four plain loads still outside a hold (Seeding::load, recorded, Sweeping::next, held_on); the
    recommendation is a separate row.
  - Rebased onto the tidy mend: reds b2aa545e and c2c20a3e, mend 9c68d9e9, the stop contract's wording 4951e8d2 (the
    coordinating session's first condition). Its second condition, that each posted store continuation re-checks the
    stop, found one more fault: `Recovery::finish` told the store `caught_up()` unchecked, reached after the stop when
    the last slot's keep was in hand. Red 5758dfce (Recovery.ARecoveryStoppedInsideItsLastKeepTellsTheStoreNothingAfterTheStop,
    the sim's `keeping` slot field), mend 2dc36d68 (through `into_store`). Reported with file:line.
  - Owed (`build/row9-runs.sh`, queued for neptune or mars): tidy on founding.cpp and agreement.cpp, reds 1 and 2 once
    at c2c20a3e, red 3 once at 5758dfce, the whole suite at 2dc36d68, clang. Then both land in one push (the coordinating session): the tidy squash, then row 9's, with the final develop tree
    equal to 2dc36d68 outside TODO/; the hosted run on it closes rows 8 and 9 together.
- **Repair::round's ready guard: reachable only by a cross-thread stop in one window** (read 2027-01-01 at c5c02560;
  the coordinating session's wording). round() returns at agreement.cpp 4821 on `closed || ending`; between that check and
  the ready call under into_store at 4830 are only `core->find` and the slot step, neither calls a port, so only a stop
  from another thread reaches it, which the stepped sim cannot force. into_store's refusal there is the same refusal its
  own tests prove on an ending node: row 10's reds G (recorded) and I (held_on), each through into_store alone.
- **The clock at join** (the maintainer, 2027-01-01, DECISIONS.md): its own row after row 10, in 0.16.0. Today:
  `Node::judge_clock` (node.cpp 2672), `clock_offset_bound` (node.h 370, `cluster.clock_offset_ms`), docs/guide/clocks.md.
  To design: the measurement before join, the agreed drift value, the refusal's evidence; tell Dagda and the coordinating
  session (3.11 stands for running nodes, so Dagda's work is unchanged).
- **Every stop step runs (Anghammarad's finding by reading, the coordinating session's form, 2027-01-01; not seen to
  happen):** in run_node_program (node_program.cpp 525 to 527 on develop) an on_stop step that throws ends the loop, so
  the later on_stop steps, node.stop() and every on_exit step are skipped; the outer catch ends the threads and returns
  1, and the io context goes with the return, before a host's pool joined in a later step. The mend: every on_stop
  step, then node.stop(), then every on_exit step, whatever threw before; each failure said on stderr as the other
  refusals are; exit 1 if any threw; node_program.h says so. Red first: the first of two on_stop steps throws; the
  second, the node's stop and the on_exit step still run; the exit is 1. It goes in 0.16.0 if the branch is open once
  the clock's reds and the lock's mend are done, otherwise the next minor (the coordinating session's default, agreed).
- **Then the two do-not-wait rows.**
- **Scripts:** named-remote.sh now deletes the tests log before each build. A failed build had let an old log be
  fetched as the new run's.
- **Remote deletions need Tom's yes** (the coordinating session, 2026-12-31): no feature branch is deleted on origin
  without it; the remote branches to list for him are gathered at the release.
- **Claims:** see Resume here.
- Item 1c also takes red (a), red (2) and Node.ADestroyedNodeWaitsForItsRosterDriversStepUnderWay (10055 ms): each
  waits on a real clock.
- Rulings on the slowest cases (the coordinating session): sim cases keep every seed under ASan, a cheaper step only
  with a byte-for-byte replay check; the three Node cases' 11 s is `recovery_wait` on the clock the test handed in, a
  test fault (item 1c).
- Ilmarinen's TSan 64-lock finding is in the pool, for the review, behind the stop order.
- Before the review: read which lines of net_client_test.cpp 761c66b4 (2026-12-29 05:09Z, inside the Opus 5.6 window)
  changed.
- A Pi can go down in a job (saturn at 20:08Z): the claim clears, a wait is queued for any machine, nothing lands
  until the job is rerun green (the coordinating session, 2026-12-30).

**Next, in order** (the order to 0.16.0 is the next section):

0. **Node's stop order, the remaining rows** (`TODO/node-stop-order.md`; row 1 landed as b1b7ccb8, COMPLETED.md):
   rows 7, 8 and 9 (2, 4, 5 and 6 landed), then the two do-not-wait rows of steps 2 and 10, each an item with its red, in the
   design's order. Blocks the tag. The two hosted reds of 106bacc7 (the heap corruption and the Journal stall) are mended
   by row 1; a gap recorded with it: no test yet forces a destroy race in Node beyond the roster driver's.
0a. **A route's own 405** (the coordinating session, 2026-12-31, for Ilmarinen's admin API; after the stop-order rows):
   Router::fallback (server.h 234-236) already answers every unmatched request; ruled the first form: a fallback may
   decline, and the core then gives its own 404, or 405 with Allow. Reds: declined outside its prefix gives the
   core's 405 with Allow, inside it answers itself, a declined unmatched path gives the core's 404. The docs say how
   decline relates to add_last. The coordinating session is told when it is in.
1. Fix 6: the steps above, land, counts to the coordinating session. Then the listener's stop evidence (the coordinating
   session's ruling of 2026-12-30, in DECISIONS.md), red first for each: (i) the synchronous `stop_accepting()` returns
   evidence, closed or not closed with why, its bound real; (ii) a new `stop_accepting(executor, done)`, its bound a TimeWait
   on the injected time; the header says (i) from a stepped host spends the bound. Callers: http::Server::stop (server.cpp
   1247), the operator listener (node.cpp 1586), `~StreamListener`, the tests of the SimStreams follow-up (2), and the users
   listed in the CHANGELOG with the form each should take.
1b. The listen layer's waits on `wake_at` (DECISIONS.md, 2026-12-30): red first (ANodeCutOff under a real-time bound),
   one helper, and the list of every `wake_within` paired with a real timer emptied or each shown an adapter by design.
1c. No polling in tests (DECISIONS.md, 2026-12-30): 452 `eventually()` calls in 258 tests (the list, with each test's
   ms, in `build/eventually-times.txt`), each moved to the sim clock or to waiting on its event, a red where a check
   could fail. Node's 85 tests (98.0 s) are most of it. Journal's red (2) moves with it, and so do red (a)
   (Node.AStopWaitsFor..., red at its 10 s real-clock bound) and Node.ADestroyedNodeWaitsFor... (10 s), the coordinating
   session, 2026-12-30. Every "X did not happen" check
   becomes a check for presence (the coordinating session, 2026-12-30): the test waits, bounded, on an event that shows the
   other side is inside its wait (a sink line or a gate hook), so with the fault it fails at its bound by construction and
   mended it comes at once; red (a)'s `stopped.wait_for(200ms)` takes that shape first (stop inside `close()`, waiting on
   the running task, then the latch let go and the order checked). Real time spent in setup counts too, and is on the
   list though not mended now (the coordinating session, 2026-12-30): `Node.ADestroyedNodeWaitsForItsRosterDriversStepUnderWay`
   (10028 ms) and its AKeptId neighbours (`...IsHeldBackAndNotCounted` 11023 ms, `...RecoversFromItsPeer` 11719 ms)
   found a node, wait on its roster in real time, then restart it.
   The AKeptId cases' 11 s is `agree::recovery_wait` (agree/agreement.h 430) on the TimeSource the node was handed
   (node.cpp 776, agreement.cpp 2842): a test fault, not an IoC fault. The test's `Io` builds `test::RootPorts` without
   `with.time`, so the node gets the real SteadyTimeSource (accepted, the coordinating session, 2026-12-30). Before the
   mend, prove on one case that a TimeWait on a stepped source fires on a step alone. Two parts: the case finishes in well
   under a second of wall time, and it is red when the step is left out, not finishing before its bound. With the item,
   list every node_test case that builds RootPorts without `with.time`. Each is then moved to stepped time, or recorded
   with its reason for real time.
2. Fix 3's two faults, each red first: stop() waits for an after() task already running; a stop between book_wait and keep_wait.
3. The model's runs (i), (ii), (iii), one Pi job each, after the audit fixes land.
4. Then the rest of the order to 0.16.0: rulings (a) to (d), the rules gate, the pool, the re-gate, the release gate, the full
   code review (findings first).

**Open questions for the maintainer** (ruled items are in DECISIONS.md; the four of 2027-01-02 included):
- **Rule 15's Mimir store, found (2027-01-02, read only):** Mimir serves Dannan's in-memory `agree::MemoryStore`, which it builds itself (mimir/cluster/space.cpp:20-23 on develop 9a86a3b; :56-59 on feature/checkpoints), and persists it by checkpoints to Dagda (`DagdaCheckpointStore`). Dannan's `FileStore` is not used. So nothing of Mimir's is kept on disk by Dannan; the rule 15 fault left is bulk on CONTROL (`build/rules15-check.md` 1 and 2), already ruled onto DATA and refs.
- **The membership split limit (rule 3 under a split).** Agreement commits on the larger side only, but membership's reading gives
  both sides of some splits a majority (`SimNodes.VotesTakenBackDuringASplitGiveBothSidesAMajorityUntilItHeals`,
  `SimNodes.ASplitLongerThanTheSilenceTimeoutGivesBothSidesAMajority`). The maintainer ruled on 2026-12-29 that the split majority
  is fixed, counted against the last roster agreed across the whole cluster. He discusses it with this session directly; the
  coordinating session withdrew its orders on it (the split write case, the mends of three tests) and does not advise or direct
  on it. Nothing is done on the split except on the maintainer's word.
- **Forest Quest's WebSocket question** (2026-12-30): how a node serves a WebSocket on its http::Server's port (0.15.0's
  `Exchange::upgrade` and who owns framing and deflate, or a second listener with Beast), and which release to pin. His to answer
  (he said so, 2027-01-02); this session does not.

**Who waits on what:**
- **On the 0.16.0 tag:** Ilmarinen 0.2.0 (the maintainer's first concern), Dagda 0.9.0, Mimir 0.3.0 through Dagda, Anghammarad's
  store, Aonbharr 0.2.0. Manannan 0.6.0 ships on 0.15.0. Dagda and Nightcap may pin develop at 761c66b4 or later.
- **On the maintainer:** the word to start; the questions above; the yes for a tag, a live install or a force push.
- **On the coordinating session:** review of each fix as it lands; an answer on step 8's first part before any code; rulings (a)
  to (d) on placement, spread, store floors and moving sets, which wait until the fixes are done; its waits table for Ilmarinen;
  a fresh yes for any version step.
- **On this session, owed to the coordinating session:** each landing's counts.
- **On other sessions:** Dagda's figures for its 300 s read (that node's extent size, capacity and reserves); Nightcap's figures
  from three separate machines (a queue per slot is looked at only if they show the queue to be the limit); Kvasir to judge
  `TxnState::lost`; whether Dagda, Mimir, Lugh and Manannan order stored values by a stamp.

## The order to 0.16.0

The maintainer's order, relayed 2026-12-29 19:14Z; the list is the coordinating session's. Each item is sent for review as it lands.

1. **Fix 3:** landed, e93cfbde (COMPLETED.md).
2. **Fix 4:** the B list of the audit's part 1 (B3 to B13, `build/audit-report-part1.md`), and the `Answer::hold()` contract in
   scheduler.h saying on which threads shed callbacks run, with a test.
3. **Fix 6:** undo 77fcc7ba (the maintainer: "Undo, show the fault"), so the one-command convergence check fails openly, marked as
   waiting for the repair job; then anti-entropy into 0.16.0, test first. This is rule 7's gap; 0.16.0 is not tagged while it is open.
4. **The small tasks.**
   - 5a: closed by reading, 2026-12-30 (Resume here).
   - 5b: written, proof owed (Resume here).
   - **The model of 4.7** (fix 1; `feature/several-keys-model` 30c73625, worktree `build/wt-model`). Every mutation of the new
     checker has now run. Lane c (17 to 31, 33 to 36; `build/model-lane-c.log`): all found broken but part 26
     (read_key_none_is_removed, "is the rule, not run") and part 30 (seen_outlives_incarnation, NOT FOUND, 4275968 states, 0 given
     up); parts 33 and 34 gave up on 3 and 5 assignments. Lane a (mutation 16) ended on 2026-12-29: all 32 orders given up past
     20 million states, so it is neither found nor not found (`build/model-lane-a-n16.txt`). Both lists of 36 SENT to the coordinating
     session (2026-12-29 23:57Z; `build/model36/side-by-side.md`): 30 identical, 5 the same verdict on more states; part 16
     (drop_counts_offer_not_whole) found by the old checker and neither by the new; NOT FOUND by both, named open: 10
     (rule_a_without_names) and 30 (seen_outlives_incarnation). Three runs proposed, waiting for its word; `build/wt-model-old`
     kept until then. Until then the coordinating session's rulings that rested on "the model holds" are void, and the 4.7
     rule stays unproved while three-round parts end given up.
5. **What Ilmarinen waits on.** `SimNetwork` holds and releases by message type already (74eb39ad, COMPLETED.md;
   `SimHold.AHoldTakesOnlyItsTypeLegAndLink`): check what its repack test 4 still lacks before building anything, take the
   coordinating session's waits table, and ask Ilmarinen.
6. **The rest of the plan** (the cluster design's steps; steps 1 to 3 and step 4's first part have landed):
   - **The maintainer's rulings of 2026-12-29, test first:** the split majority fixed (above, on his word); the even-set
     tie-break by a hash of the agreed roster, so that no node is special (rule 9; it replaces the first-member tie-break of
     6d06b61b); a hosted system built against another contract version is refused (rule 14); Dannan transmits and never stores
     (rule 15, after his ruling on the findings).
   - **The rules gate:** map the existing multi-node cases to the fifteen rules with their exact assertions
     (`build/rules-candidates.md`, `build/rules-extraction.md`, `build/rules-names.txt`), fill "The cases" in docs/rules.md, write
     the new cases red first (the gaps: rules 7, 11, 14, 15, and rule 3 under a split), and wire the gate so that a skip or an
     empty filter fails. Three tests claim more than they assert (the SimHold deadline test, the silence-timeout split test,
     `TwoRostersNamingDifferentSetsNeverBothCommit`); the two that touch the split wait on the maintainer.
   - **Step 4's rest.** On `feature/list-domains`: a member's failure domain as a field of the list, given at founding or join and
     changed by an operator's act; `SpaceSettings::spread` with two values (empty: over failure domains; one other name: domains
     not looked at; an unknown name refused). On `feature/acceptor-judges` (worktree `build/wt-judges`, nothing written): `serve()`
     refuses by name a store that does not keep the floors, and `all_publish` with the four adverts goes. Its work map, by file and
     line, is in the archive, lines 220 to 249: check each line against the code before using it. Moving sets by placement goes
     with step 5.
   - **Step 5, the store port,** only after the model passes. Mimir's requirement goes with it: new replicas hold the state before
     they are named, and no write commits on both sets.
   - **Steps 6 to 9.** Step 8's first part is read (the archive, lines 256 to 262): no code until the coordinating session
     answers. Record 1 still lacks a system's catalogue, fixed domains and object classes (step 6), and carried holds and the kind
     and rule of each old space (step 9), all before any release. `found_at_each_start` has no settings key.
   - **Placed in 0.16.0 and not built:** contended-round fairness (Mimir, 2026-12-22; the archive, lines 1412 to 1427: a sim red
     first, three nodes with closed-loop writers of one key); the `tools/ci.sh signed-char` step for the arm64 gate; the "link,
     don't copy" packaging (sha1dc as `libsha1dc-dev`, the boost-first test on an installed prefix, FetchContent out of
     docs/building.md and docs/packaging.md, the sanitized `-dev` packages, consumers told; the archive, lines 1856 to 1860).
   - **Named orders** (`2026-12-11-named-orders.md`): orders 78, 114 and 120 and ten forced races have landed; the rest are to
     write, one order per protocol case, red with its rule taken out.
7. **The re-gate on the final tree:** the whole suite, ASan with UBSan and TSan whole, the model's CI step, the mutations, hosted
   CI green, real numbers from logs. Owed measurements of steps 1 and 2: the notice time equal to `dead_after` on the build
   machines under load (a paused node, a loaded node) with no false retire, and the control circuit's bytes with five nodes at
   the 2.5 s heartbeat.
8. **The gate and the release:** fuzzing; the upgrade proven on data written by the released 0.15 line; Boost 1.93.0 into
   `../dannan-boost` with its matrix; the sanitized packages; the full matrix once; LLMS.yaml; then the report for the tag
   question, which needs the coordinating session's fresh yes and the maintainer's own.
9. **After the work in hand: the full review of all code** (Standing orders). Findings first.

## For the hosts at 0.16.0

Given to the coordinating session with the release, word for word as kept:

- **RELAY LIST for the hosts at 0.16.0 (given to the coordinating session with the release):** `Ports::boot_time`, a new last member with no default, and
  `cluster::Reason::settings_unfit` (the fence); the list's heartbeat of 2.5 s at the defaults; wire version 5; `sched::MemoryRefusal`, the new counters, `cancelled_waits` counting
  cancelled waits only, `Outcome::gave_up` split, `try_acquire()` and `reserve()` shedding on the caller's thread, `try_acquire_under_lock()`, and `Budget`'s changed overrides (the ledger's
  piece); `Agreement::owed_slots()`; `Membership::observe()`'s third parameter and `Established::began`; how long the ports must live; `Agreement::Call` returning a `contract::Cancel`,
  `silence` zero meaning none; `NodeConfig::systems`, what a node runs, to be declared by the host (docs/guide/founding.md); `Agreement::serve()` refusing by name a store that does not keep the floors, with the four adverts and their name functions gone; a member's failure domain in the list and `SpaceSettings::spread`'s two values; `Answer::arrived()`, read through `bind_deferred`, which narrows an overrun and does not close it; with two nodes, a decided write may be on
  one disk (docs/upgrading.md); and, for a host pinned to a develop commit before the registers' genesis mend: restart every node once after founding a running cluster.

## Answers and notes owed to other sessions

None is started. "Archive" is `2026-12-29-plan-archive.md`, by line; each was read on 2026-12-29 and is to be read again against
the code before it is answered, since much has landed since it was asked.

- **Dagda:** each landing's commit, until 0.16.0 is tagged (it repins against develop); word if 12478653 ever leaves 0.16.0; the
  reading of its `sched::ClassWaits` ask for one more count, to be read again now that `gave_up` is split (archive 1114-1123);
  the three-node test of small calls behind bulk on a relayed session, which "stays open" (archive 1702-1726). Its map of what
  its steps wait on: its 6 and 7 on nothing; its 5's rest on our step 4; its 8 on our 2 and 6; its 9 on our 2 and 9; its 10 on
  our 5 and 6; its 11 on our 2 and 5; its 12 on the model, then 5 and 6.
- **Mimir:** the decided-mark answer (can a store know an accepted value was decided; whether `catch_up` refuses a voting store;
  a read of 256 names past what a round carries; an identity change over a name absent at a majority; archive 1077-1080,
  1187-1191), which the cluster design's decided mark may settle; word if the forwarded transact leaves 0.16.0; the release that
  carries contended-round fairness; an answer on values of 512 MiB; whether its batching needs the count of drops. Its kit
  candidates (a count of streams; a notice that a stream's client has gone) are not placed: ask before doing.
- **Epona:** its five questions, to be answered from the code after the 0.16.0 gate (archive 1179-1186).
- **Hearth:** the register-rate question, from the code and a measurement (archive 1201-1204); with the coordinating session,
  the report that the hosted ASan job ran the unprepare test green (archive 1023-1035); WebSocket's design after 0.16.0, once
  Lir has said whether it has RFC 6455 framing (archive 1192-1200).
- **Lir:** that the fanout item moved out of 0.16.0, if it was not told (archive 1477 has it waiting on 0.16.0); a review of
  slow peers.
- **Louhi and Kvasir:** that decoding has been lenient by default since 0.13.0 (the coordinating session relays it).
- **Ilmarinen:** its reading of the carriers for small calls behind bulk (archive 1711).
- **Until the tag:** `api.h`'s Verifier, Verdict and Principal are settled, and a change to that port goes to the coordinating
  session first (it would cost five services); a published advisory in Boost 1.92.0's Asio, Beast or JSON goes to it as a need
  of its own.

## The pool, in 0.16.0

These were placed after 0.16.0 on 2026-12-15; the maintainer ruled on 2026-12-29 (recorded 22:38Z) that they fold into 0.16.0 and the tag
waits for them (DECISIONS.md). They come after the order's items 1 to 6 and before its re-gate. Each keeps its detail in the
archive at the lines given. Items marked "to confirm" were proposed and never ruled.

- **TSan's 64-lock limit in the sim world** (from Ilmarinen, 2026-12-30, sent to Dagda too; not ahead of the stop order). Under
  `tools/ci.sh tsan`, Ilmarinen's `ServeTest.ARepositoryOfMoreThan4096PacksIsListedAndCloned` (repo_serve_test.cpp 250, branch
  `feature/skip-evidence` 8ae35c0, pins Dannan 0.14.2 and Dagda 0.8.6) stops on "CHECK failed: sanitizer_deadlock_detector.h:67
  n_all_locks_ < 64". One thread holds 64 or more mutexes at once. The test runs five nodes on one sim thread, four commits of
  1024 operations, then a load of 4097 packs and a fetch. Ilmarinen holds three at most, by reading. So the holder is Dagda's
  batch path or Dannan's sim. For the review: read whether the sim, or any Dannan path a batch reaches, nests a lock per node,
  route, slot or name. Ilmarinen's skip stays until the holder is named.
- **Fix 3's two open points** (2026-12-29): on the `Node::after()` path a task already running at stop() is not waited
  for; no test covers a stop between `book_wait` and `keep_wait` (dannan/node.cpp).
- **Owed from the old plan, found on 2026-12-29 (archive 293-1027):**
  - **(p0), a space first served after a majority of the genesis set has retired can never found** (485-499): ruled into
    0.16.0, "not a documented limit", with five conditions; the part it was folded into was superseded and no file names it
    since. Read it against the 2026-12-26 cluster design first: either the design answers it, or it is built test first.
  - **The model of 4.7, closing** (311-329, 410-412, 418, 472): broken assignments into CI, the wording of 4.7, the README's
    figures, the branch landed (clang, check, tidy first), the result to Dagda, the coordinating session and the hosts; the
    cases owed to the model (late and repeated learnings, a key read and not changed); then the mends of 4.7's floor (307-309).
  - **Contract 2's header tests:** the run that breaks each covered line once (from COMPLETED 399-402).
  - **The clang gate step in `tools/ci.sh`** and, owed to the coordinating session, a proposed gate mend with its cost in
    core-minutes measured once (744-745, 874-878).
  - **The 0.15.x Pi figures** owed to the coordinating session once 0.16.0 is out (773-775).
  - **The storage-order gaps:** no near-bound warning, and Mimir's C (694-705).
  - **The connect handler's late check** has no seam (826-828). **Ath's bound** has no test (345-346).
  - **The hosts' corrections to contract 2,** whether each is in the landed headers (355-395, not checked), and the hosts' own
    acts on the operator's route, to put to the maintainer (383-384).
  - **The maintainer's after-the-tag list** is in the untracked `build/handoff-notes.txt`; its items move here when read.
- **Admin and web:** cluster-wide admin-kit sessions by a sealed token with the Origin check (approved, "Yes, in 0.17.0"); the admin
  base and routing landed (0650a806); left of it: the dotted path (`feature/spa-dotted-path`, four red commits, worktree
  `build/wt-spa`), a 405 on a screen path, "metrics" reserved, the manifest example's form, and three hosts to be told;
  owner-signed NodeRecords in certificate mode; AthenaSIP's YAML toggle case; Lir's shared admin settings reader; shared access
  tokens and signing keys (Hearth; a design paper first); Aonbharr's lingering close and one gathered write per HTTP answer.
- **HTTP (Aonbharr's list and others):** D4 SNI certificate choice (archive 1814); D6 the pooled, streamed client (1815-1817);
  D8 HTTP/2 by nghttp2, a new dependency, last (1820); D12 (1792); D13 a record of each ended exchange, to confirm (1826-1829);
  D14 a bound on exchanges in flight per client, with the readiness answer beside `/health` and the refusal counter
  (1763-1771); `http::check_openapi` and a read-only route table (1437-1440); `http::Client` with `localhost` and literal
  addresses, to confirm (1447-1449); WebSocket (1192-1200); a streamed response for server-sent events (Epona's fourth).
- **Agreement:** `max_txn_parts` past 256 (1254-1258; after step 5); different slots of one space served at once, to confirm
  (1461-1468); a finished `Registers::change` call living to its deadline under contention (1406-1412; d481f743 may have cured
  it, not checked); `Agreement::Repair` paging one replica (1436; what it asks is unclear); bounding a sweep's finish (1093-1094);
  D9 an observer role and D10 strict reads from a non-voter, both written before the cluster design and to be read again against
  its member states (1818-1819); lists on not-committed transaction endings; a retried cut exchange and failing in-flight calls
  on a closed session; `txn_sweep()` pacing as a node setting; `NameBefore` from `dannan/contract/`; Mimir's "background" mark on
  a batch and "bring a ready store current".
- **Capacity and adverts:** the adverts, parked on `feature/advert-bytes` (code and tests written, red seen 2026-12-14;
  1343-1358); capacity's rest: (ii) the bounds as settings, (iii) names over the bound mapped to a digest name, (iv) Fanout's
  bounds (1378-1379); Fanout's cost of many unsubscribes, to confirm (1469-1473), and selective channel interest for Lir (1821).
- **Ports and testing:** a port that makes threads (Dagda; eleven files of thread debt; 1320-1323), its second part needing a
  design first; the nineteen timer files excepted from the timer port; `crypto::Entropy` overloads for the free functions that
  draw randomness (1301-1308); the IoC check helper in the testing library (1758-1760); `sim::Disk`'s mode for a failed sync, to
  confirm (1450-1457); the simulator dropping a call to a down node instead of failing it; a contended-round sim test of
  fairness (with the 0.16.0 item above).
- **Values and clocks:** deep JSON values copied, freed and compared without recursion (Ilmarinen; 1311-1319); exact big
  integers with a value type of Dannan's own ("Refuse now, exact in 0.17"; 1428-1435); a clock that counts a suspend
  (CLOCK_BOOTTIME) for the agreement, and Mimir's count of drops (1401-1405).
- **Others' asks:** Kvasir's four (1830-1835; the PTR ask looks met by `Resolver::reverse`, 4a1f08d2, and the default port in
  part: check first); Lir's retire command in the node-program helper, to be read again against the operator's acts of 6d06b61b
  (1822-1825); SNI and DNSSEC validation with Anghammarad as the user (1352-1356); the stack plan's item 22, a resizable slot
  count, never closed in words (the design fixes the count at birth).
- **Unscheduled until a consumer needs them:** DTLS and UDP for `dannan::listen`; the peer-witnessed high-water mark; loader
  promotion at the peer (its design to Macha first); Kvasir's sync-free current read; `dannan::ssh` (parked, no consumer;
  1772-1789).

## Held, parked, watching

- **Held until the maintainer says:** anything on node-one or node-two, the cutover included; the Pi baselines; the real IGD
  run; the AthenaSIP port; cloud spend for a chaos cluster.
- **Parked branches:** `fix/recover-every-name` (from the 0.14.1 tag, worktree `build/wt-0142`, uncommitted work; a release
  only if Mimir needs a change there); `feature/advert-bytes` (the adverts, which go by the ruling of 2026-12-29). The
  branches once listed here as parked (`served-recover-deadline`, `txn-ended-kind`, `fragment-total`) were found landed by
  content on 2026-12-29 (`build/rationalise/branches.md`); the first two are removed, `fragment-total` is kept for its history.
- **The open defect, not confirmed closed:** a retiring session can close "peer closed" where "retired" was meant (archive
  1503-1507). Later retire work may have closed it; it needs a deterministic test of two handlers ordered on one strand.
- **Seen once each, not since:** `LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound` (run 43900791401);
  `ChildProcess.ChildrenStartOnManyThreadsAtOnce`, a TSan hang (run 44116803795).
- **A queue per slot** (Nightcap, 2026-12-28): open, not planned; its first figures do not show the queue to be the limit
  (archive 196-205).
- **Nothing is built for a whole cluster whose ceilings are days ahead;** the causes are in COMPLETED.md ("How a clock's ceiling
  gets far ahead"), the remedies in docs/guide/clocks.md.

## Where things are

- **Branches with work not on develop:** `feature/audit-mends` (`build/wt-mends`; fix 4); `feature/several-keys-model` (`build/wt-model`; the model, and
  `build/wt-model-old`, removed once the lists are sent); `feature/acceptor-judges` (`build/wt-judges`; nothing written);
  `feature/spa-dotted-path` (`build/wt-spa`; four red commits).
- **Worktrees and branches, 2026-12-29:** 59 landed worktrees and 76 landed local branches removed (the maintainer's ruling);
  nothing deleted on GitHub. Kept: `build/wt-crypto`, `build/wt-http`, `build/wt-land` (landed, but holding ignored scratch);
  the scratch, red-run and detached trees with uncommitted changes (`build/rationalise/branches.md` lists them; none read).
- **Scripts,** in `build/`: `named-on.sh`, `gate-on.sh`, `san-run.sh`, `clang-run.sh`, `clang-develop.sh`,
  `branch-ci-steps.sh`, `fix3-break.sh`, `model-lane-on.sh`; landing by `land.sh` with the record's key in `rec.py`.
- **The audit of the Opus 5.6 window** (done, reported 2026-12-29): `build/audit-report-part1.md`, `-model.md`, `-g1` to
  `-g5.md`, `-claims.md`, and `build/audit-notes.md`. Its fix order is the order to 0.16.0 above; fixes 2 and 5 are done
  (COMPLETED.md).
- **The forge's content:** two verified bundles in `build/forge-dannan-20261227`.
- **A Pi without `dannan-boost1.92-dev`** installs it first: claim one core, post a board note, `apt-get install ./<deb>` from
  `../dannan-boost/build-deb/`.
