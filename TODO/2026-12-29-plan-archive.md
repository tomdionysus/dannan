# Dannan - the plan as it stood on 2026-12-29 (an archive: read TODO/ACTIVE.md for direction, never this)

Last updated: 2026-12-29. 0.15.0 is released (COMPLETED.md); what follows is after it.

**What Dannan is for (the maintainer, 2026-12-29).** The Tir stack is soft-cluster distributed computing; Dannan is its core layer,
whose job is to form the cluster and keep it formed. Nodes come and go, for a while or for good, as normal operation. Its rules are
[`docs/rules.md`](../docs/rules.md), each proved at every landing and release by named multi-node cases; a rule with no case is a gap.

**Forced tests and named orders (the first work after 0.15.0; the maintainer, relayed 2026-12-11: "bullshit brute force 1000 run
testing is poor engineering and will not be tolerated"; "No, do some actual engineering please").** A race is found by reading and shown
by a test that forces it; where it cannot be forced, the missing seam is the work. No seed loops, no repeats, no soak.
- **Forced races landed** (COMPLETED.md, 2026-12-14): ten forced tests, each seen red with its rule out; no fault found. The
  restart test's guard is the stop's order; its three looks each have their own test.
- **Named orders** ([`2026-12-11-named-orders.md`](2026-12-11-named-orders.md), 134 orders, accepted as the shape of the work): one order
  per protocol case, red with its rule taken out; a rule no order turns red is a finding. The seed sweeps stay untouched until the orders
  cover them; no test deleted, no count dropped, no seed count raised.
  - **Order 78 first** (a recovery meeting a slot's second move unsettled): may be red on the code as it is; by reading it fails at its
    deadline and loses nothing. Red before any mend, ending with the node voting again. A known limit in the changelog.
  - **Order 114:** the members answer counts a record heard for the first time as heard now, so a new or wiped node names a dead node
    active for `dead_after`. Written nowhere: the text, and a forced test.
  - **Order 120:** a fixture rule stricter than the contract (`fixtures/sim/durability.h`); first a forced order where correct code loses a
    `decided` value after a majority lost power with one synced, and one with less than a majority down that the checker must catch.
  - **Orders 132 to 134** added. Many orders wait on SimNetwork's hold by type (0.16.0, below).

**Open questions:**
- Whether Dagda, Mimir, Lugh and Manannan order stored values by a stamp (asked by the coordinating session). Nothing is built for a whole
  cluster whose ceilings are days ahead; the causes are in COMPLETED.md ("How a clock's ceiling gets far ahead"), the remedies in
  docs/guide/clocks.md.

- This file is the plan: the current state, the open items, and the decisions that still govern
  work.
- `COMPLETED.md` is the record. Finished items move there, with their gate counts.
- History and superseded text are in git.
- The masters are the repository's own copies:
  - the design: [`2026-11-02-dannan-plan.md`](2026-11-02-dannan-plan.md);
  - the stack's items: [`2026-11-20-stack-plan.md`](2026-11-20-stack-plan.md);
  - the crypto design: [`2026-12-06-crypto-ports.md`](2026-12-06-crypto-ports.md);
  - the IoC audit: `build/ioc-audit/report.md`.
- The Claude Docs the projects started from are never read for direction.

## Resume here

- **HANDOFF, 2026-12-29 20:45Z (a clear, the maintainer's order). Read this first.**
  - **The maintainer, 2026-12-29, once the work in hand is done: a full review of all code**, so that no sabotage, idiocy or bullshit
    from the Opus 5.6 window remains ("The bad model straight up lied about capabilities, and ignored instructions. We cannot afford
    that."). Every claim of capability is checked against code and a test that proves it; every instruction of that window is checked
    for being followed. Findings are reported before anything is fixed.
  - **Rules gate (the work in hand).** docs/rules.md (fifteen rules) and the purpose restated across the docs: feature/soft-cluster-rules,
    pushed, not yet on develop; accepted by the coordinating session. Next, in order:
    1. **Ahead of everything:** read SimNodes.VotesTakenBackDuringASplitGiveBothSidesAMajorityUntilItHeals and
       SimNodes.ASplitLongerThanTheSilenceTimeoutGivesBothSidesAMajority against rule 3 and report to the coordinating session. If either
       really lets both sides decide, it is a rule 3 finding. Read already: agreement commits on the three-node side only, but
       membership's reading gives both sides a majority. That is a limit the maintainer recorded on 2026-12-08, and it is now reported
       to the coordinating session for a ruling against rule 3.
    1a. **The coordinating session's orders, 20:55Z** (they go ahead whatever the maintainer rules on the membership limit, which
       it has put to him):
       - **The split case.** Write a different value to one slot from both sides of a 3/2 split, and from both sides of a 2/2 split
         under the even-set rule, through the heal. Assert that exactly one value is decided everywhere, and that the losing side's
         caller got a failure with evidence. Show it red under a break that lets the minority decide.
       - **Mend the three tests that claim more than they assert.** The SimHold deadline test must check the deadline's time. The
         silence-timeout split test must check the three-node side's commit. TwoRostersNamingDifferentSetsNeverBothCommit must check
         that the minority committed nothing. Show each red under a break; if the assertion a test lacks would ever have failed,
         that is a finding.
       - The gaps (rules 7, 11, 14, 15 and the split) are in docs/rules.md: DONE.
    2. Send the coordinating session the rule 9 options with a recommendation, which it puts to the maintainer. The even-set rule's
       first-member tie-break makes one node special. Options include a tie-break by a hash of the roster, or no tie-break, so that a
       pair decides nothing alone.
    3. Map the cases. The candidates are in build/rules-candidates.md (scratch). The extraction finished: build/rules-extraction.md (scratch)
       maps the cases by file:line and names the gaps: rules 11 (no multi-node background-under-load case), 14 (no refusal of a hosted
       system built against another contract version), 15 (no whole state-directory check) and 7, plus three tests whose names claim
       more than they assert. Then fill "The cases" in docs/rules.md, name the gaps (7, likely 11
       multi-node and 15), write the new cases red first, and wire the gate.
  - **Fix 3** (build/wt-fix3, feature/wait-cancel-cause, uncommitted on WIP 85304981): on the final tree, clang build 0 with no warnings,
    and TSan `TimeWait.*:Node.*` 144 passed with 0 reports. The breaks on the final tree (build/fix3-breaks.log) are as expected: green 16 of 16. Without the wait
    on a look, the two TimeWait tests fail at contract_time_wait_test.cpp:366 and :374. Without the stop ending after()'s waits, both
    AStoppedNode tests fail at node_test.cpp:1596, 1619, 1622 and 1623. With the gate booking a wait after a stop, AStoppedNodeBeginsNoWait
    fails alone at 1619 and 1623. The claim is released. Not yet run: the whole suite on the final tree (claim 2 cores, -j2).
    Then commit, push, and send the red, green and TSan results with checks 1 to 3 and the open points, as Fix 3's entry below says.
  - **Model lanes.** Lane c (new checker, mutations 17-31 and 33-36) is DONE, and its claim is released (build/model-lane-c.log):
    - every mutation is found broken, except part 26, read_key_none_is_removed ("is the rule, not run"), and part 30,
      seen_outlives_incarnation, which is NOT FOUND (4275968 states, 0 given up);
    - parts 33 and 34 gave up on 3 and 5 assignments, though both were still found broken.
    Lane a (mutation 16, build/model-lane-a.log, claim model-cases) is still running. When it ends, release the claim,
    send both lists of 36 side by side, and remove build/wt-model-old.
  - Background tasks die with the session: check each log's tail and the claim board, release a claim whose job is gone, and run the job
    again rather than assume it finished.
  - **The maintainer's rulings, 2026-12-29 (Decisions):** the split majority is fixed; the tie-break goes by a hash of the roster; the
    hosted-contract check is built for 0.16.0; and Dannan transmits but never stores. All four join the 0.16.0 work, test first, after
    the split case and the three mends. So item 2 above (the rule 9 options) is settled.
  - **Rule 15 check in progress:** a read-only agent reads the 64 MiB commit test, a8271d1f's fetch in pieces and the fragment joining.
    For each it answers which lane the bytes use and whose store keeps them. Its report goes to build/rules15-check.md. Report the
    findings to the maintainer before changing anything.

- **AUDIT OF THE OPUS 5.6 WINDOW (2026-12-26 17:30Z to 2026-12-29 12:56Z), the maintainer's order, relayed: DONE, reported in two parts on
  2026-12-29.** Reports (scratch, not tracked): build/audit-report-part1.md, -model.md, -g1..g5.md, -claims.md; my own checks in build/audit-notes.md.
  The history rewrite and its one force push are clean; no test was deleted, skipped or disabled and no gate narrowed. Findings that bind the work:
  the 4.7 model's mended rule breaks at three rounds (run38, part 13, `no_one_order` by xA+wB,rA+wB,xA), and 047ae7e7 weakened that very check
  on an unproven "checker's fault" reading; most three-round parts ended given up; the mutation gate excuses seen_outlives_incarnation by hand.
  **RESUMED, the maintainer: "Resume, fixes first"; on 77fcc7ba: "Undo, show the fault"** (the one-command convergence check comes back and
  fails openly, marked as waiting for the repair job; anti-entropy is planned into 0.16.0). **The order of fixes (the coordinating session's):**
  1. The 4.7 model: read run38's trace against the rule and against 047ae7e7's order search; unless a run proves the checker wrong, restore
     `no_one_order` as before 047ae7e7. No three-round claim counts while parts end given up. seen_outlives_incarnation counts as a failure until a
     run shows its clause redundant; the mutations moved to cases run in sweeps as well.
     **REVIEWED IN PART by the coordinating session (2026-12-29): claims match the output.** feature/several-keys-model 9fac8182, then
     30c73625. A run showed the checker wrong: in run38 v3 took v2 at A, a key v2 only read, and the order v1, v2, v3 fits when walked by hand
     (the protocol's own rule: an accept carries every name of the change, an unaltered value keeping the ballot that last changed it,
     caspaxos.cpp 1220-1223). Kept as a case of order: red at the tip (step 23 of 23), green with the fix (--cases 4 of 4; stage a 2 rounds
     18525 states, 3 rounds 4928572; run38's assignment to its end, 75375252 states, 0 broken). The quick test is gone; the order search runs
     in every state. A planted fault, `took_value_never_at_key` (30c73625), breaks no_one_order over wA,wB in 54 states. The gate sweeps the
     seven case mutations and counts seen_outlives_incarnation as not found.
     OWED before full acceptance: `--all-mutations` on the new checker, and on the same tree with the pre-047ae7e7 quick test alone (a
     scratch copy), the two found-lists side by side; every NOT FOUND sent at once, each a gap until a run closes it. Both ran out of time
     whole (old: parts 1 to 32 of 36 done; new: 1 to 15), so the rest run one mutation a part (`--part i/36`): new 16, 32, then 17 to 31
     and 33 to 36; old 33 to 36 (build/model-lane-*.log). So far both find the same (new 32: taken_below_floor_unbound broken, 3 given up, as
     the old), and both say NOT FOUND to rule_a_without_names (it has a case) and to seen_outlives_incarnation (new part 30, 4275968
     states, 0 given up). The old checker breaks no_one_order on its case (run44, the case of order), as meant.
     The coordinating session's rulings that rested on "the model holds" are void until then. The 4.7 rule stays unproved while three-round
     parts end given up.
  2. 6d06b61b: the even-set quorum change said plainly here and in the CHANGELOG; the loosened asserts in node_test and reach_paths_test exact again
     where the spec allows; `incarnation = 1` and `leaving.free` built or refused by name; the list-chain machinery off until the list is read.
     **DONE, f1d902ae on develop (COMPLETED.md); hosted run 52579721950 green, 16 of 16.**
  3. dc549b32: cancel() fixed at its cause (the widened port-lifetime contract is not the fix).
     **IN WORK, feature/wait-cancel-cause (worktree build/wt-fix3), rebased on a27ee4c8 as one WIP commit plus uncommitted node.cpp.**
     Two causes. (i) TimeWait::poll() saw the wait not over, then read the source unlocked, so cancel()/expire() could return mid-look
     (ASan time_wait.cpp:61): mended by a `_looking` mutex over the poll's check-and-look and the end's `_over` exchange; tests
     TimeWait.ACancelReturnsOnlyAfterALookAtTheSourceHasEnded and AnExpire... (break run still owed). (ii) Found 2026-12-29 by
     Node.AStoppedNodeReadsItsClockNoMore, red every run (2453, 2456, 2459 reads after stop): Node::after() starts a TimeWait and
     nothing ends it at stop(); five per node still poll (SilenceWatch, Leaving, Joiner, RosterDriver, ServedGate; creation stacks in
     build/diag2-sym.txt). Mend drafted: ScheduleGate keeps after()'s waits, stop() ends them beside `_scheduled->store(false)`, and an
     after() past that is refused. Open point for the coordinating session: a task already running at stop is not waited for on this
     path (the schedule path runs it under the gate). Re-entry and lock order are stated in time_wait.h and time_source.h (its checks 1
     and 2). The book of waits is held by pointer, so the gate stays standard layout (the first build failed its static_assert).
     **State 2026-12-29 20:00Z.** On the tree before the last change: green 16 of 16 (TimeWait.*, both AStoppedNode tests); reds from
     real breaks (build/fix3-breaks.log): without `_looking`, the cancel and expire tests (contract_time_wait_test.cpp:366, 374); without
     end_waits() at stop, both node tests (node_test.cpp:1596, 1619); with book_wait ignoring `ended`, AStoppedNodeBeginsNoWaitOnItsClock
     alone (1619). The clock is made before the io, as the owner's order has it, and the tests say the break fails with that order. Whole
     suite 3918 of 3918 (before the second node test). Clang then failed the gate's static_assert (node.cpp:201): a std::unique_ptr member
     is not standard layout there, so the book is now a plain pointer the gate owns and deletes, copying deleted. This invalidates the runs
     above for the final tree. CHANGELOG and upgrading.md say the Node::after mend. Uncovered: a stop between book_wait and keep_wait.
     NEXT, on the final tree: clang (queued, `bash clang-develop.sh <host> <ip> fix3-clang <until> wt-fix3`); TSan TimeWait.*:Node.*
     (running, build/fix3-tsan.log); fix3-break.sh (green and three breaks); the whole suite; then commit over the WIP, push the branch,
     send red, green and TSan with checks 1 to 3.
  4. The B list of part 1; the `Answer::hold()` contract in scheduler.h states on which threads shed callbacks run, with a test.
  5. Correct every overstated record (C1, C3, C6 to C9) here and in COMPLETED.md; report the unreported hosted reds.
     **DONE in the record, 2026-12-29:** each claim checked against its log first, then corrected in its own COMPLETED.md entry (C1, C3,
     C6 to C9, 281f2153's ASan count and the model CI exit claim); the six hosted runs read by `gh run view`, listed in the audit's entry
     and each landing's own. Nothing in this file repeated them. Accepted by the coordinating session (374548b9); C9 (step 4's clang tree, the
     588 of 589) added after. OWED: for each of the six reds, its cause and whether develop's tip still has it, an unexplained one getting a
     task. **Accepted 2026-12-29:** 52224375928 (tsan) an OOM kill in the order search, gone; 52297550593 (asan) the owed pass the route
     table refused, mended by 799ea38f; 52040980308 (docs) mended by 62b34be3; 52041773312 and 52118430585 cancelled, superseded by the next
     push. Two tasks come out of it:
     5a. 52431628439 (deb x86-64), LevelZero.ARelayedPairMovesUpToAPunch at reach_paths_test.cpp:1500, control path nullopt where relayed
         was expected: NOT EXPLAINED (0b9be8e1 waits for a CONTROL path; that a moment with none is harmless is only argued). Task: hold the
         pair with no CONTROL path, show what the node does, and show the test red without the mend.
     5b. 281f2153's order-search key: (a) encoding only; (b) worlds differing only in asks of a phase the attempt has left are merged.
         Argued sound (step.cpp:118-120 takes only the current phase; phases only move forward; explore branches on the current phase
         only); an E-list item until a run closes it. Proposed: a test that the full and the reduced key reach the same set of (states,
         phases, records) for 1 to 3 members, red with a key that drops a current-phase ask, the three-part argument in its comment.
         Accepted as proposed (2026-12-29): a small task after fix 3; on the E-list until it runs. (a) closed as encoding only.
  **The rules gate (docs/rules.md), before the final re-gate:** map the existing multi-node cases to each of the fifteen rules with
  their exact assertions (extraction under way; candidates from the test list, build/rules-names.txt); name the gaps; write new cases
  red first; wire the gate (a skip or an empty filter fails). Two named tests to read against rule 3 first:
  SimNodes.VotesTakenBackDuringASplitGiveBothSidesAMajorityUntilItHeals and ASplitLongerThanTheSilenceTimeoutGivesBothSidesAMajority.
  Ilmarinen's hold by message type may already exist (SimHold.AHoldTakesOnlyItsTypeLegAndLink): check before building. Held for the
  maintainer: whether Node.ASixtyFourMebibyteValueCommitsOnMimirsBudget, a8271d1f's fetch in pieces and the fragment joining fit rule 15.
  **The maintainer's order, relayed 19:14Z: "Direct the Dannan and Dagda work to complete. It's important that Ilmarinen becomes a
  useful system once again."** Ilmarinen builds on Dannan 0.16.0, so 0.16.0 is the goal, in this order: (1) fix 3; (2) fix 4, B3 to B13
  and the hold() thread contract with a test; (3) fix 6, undo 77fcc7ba so the divergence fails openly, then anti-entropy into 0.16.0, test
  first; (4) the small tasks: 5a, 5b, the two model lists of 36 side by side, rule_a_without_names and seen_outlives_incarnation closed by a
  run or named open; (5) what Ilmarinen waits on: SimNetwork::hold by message type (its repack test 4), the coordinating session's waits
  table, and ask Ilmarinen; (6) the rest of the plan, then the re-gate on the final tree (suite, ASan+UBSan and TSan whole, the model's CI
  step, mutations, hosted CI green), real numbers from logs; then report for the tag question. Each item sent for review as it lands,
  going on without waiting unless a ruling is needed. Dannan is second in the cluster queue after Forest Quest.
  Each fix: at its cause, tests from the specification, red shown before green from real output, sent to the coordinating session as it lands.
  **No 0.16.0 landing counts as proved until it is re-gated.** Tags, live installs and force pushes need the maintainer's yes.
  The rulings (a) to (d) on placement, spread, store floors and moving sets wait until these fixes are done.

- **The forge is decommissioned (2026-12-27, the maintainer's order, relayed). GitHub only, fast-forward, no deletions. The hold is LIFTED (2026-12-28).**
  "Finish their releases" (the maintainer's answer, relayed): 0.16.0 keeps steps 1 to 9 except a step that exists only for the forge; none does (all
  nine confirmed). The gate's upgrade item is replaced (Decisions, 2026-12-28). Steps 1 and 2 have landed.
  The registers' genesis set has landed. The quiet-command test mend, the empty-set mend, the simulator's served-spaces record and the relay tests' mend have landed. So have the silent second member, wire version 5, the fence, the memory ledger's piece the request's arrival time and step 4's first part. Next, in order: the model of 4.7, steps 4 to 9, the gate. "Both remotes" and "the forge waits" below are history.
  Saved first: every one of the forge's branches and tags is on GitHub at the same commit, the nine `-local-20261226` among them;
  two verified bundles (the nine; everything) in build/forge-dannan-20261227. The forge remote's push address is disabled in this repository.

- **This Mac's disk is nearly full** (mostly not this repository's; told to the coordinating session, which takes it to the maintainer).
  Look at `df` before a long run that logs here: a round whose log cannot be written does not run. Delete nothing outside this repository.
- **develop's code head is ef3a4732** (step 4's placement function and the declared systems); hosted run 52522383237 is under way. The last head with a green hosted
  run is a83ecb30 (a request's arrival time; 52487833453, 16 of 16 jobs), the id the coordinating session was told may be pinned.
  The coordinating session was told on 2026-12-29 that Dagda and Nightcap may pin 761c66b4, not 4337915c; it sends them the id. Dagda asked and was told that 761c66b4 carries the owed pass's mend (799ea38f).
- **RELAY LIST for the hosts at 0.16.0 (given to the coordinating session with the release):** `Ports::boot_time`, a new last member with no default, and
  `cluster::Reason::settings_unfit` (the fence); the list's heartbeat of 2.5 s at the defaults; wire version 5; `sched::MemoryRefusal`, the new counters, `cancelled_waits` counting
  cancelled waits only, `Outcome::gave_up` split, `try_acquire()` and `reserve()` shedding on the caller's thread, `try_acquire_under_lock()`, and `Budget`'s changed overrides (the ledger's
  piece); `Agreement::owed_slots()`; `Membership::observe()`'s third parameter and `Established::began`; how long the ports must live; `Agreement::Call` returning a `contract::Cancel`,
  `silence` zero meaning none; `NodeConfig::systems`, what a node runs, to be declared by the host (docs/guide/founding.md); `Agreement::serve()` refusing by name a store that does not keep the floors, with the four adverts and their name functions gone; a member's failure domain in the list and `SpaceSettings::spread`'s two values; `Answer::arrived()`, read through `bind_deferred`, which narrows an overrun and does not close it; with two nodes, a decided write may be on
  one disk (docs/upgrading.md); and, for a host pinned to a develop commit before the registers' genesis mend: restart every node once after founding a running cluster.
- **OPEN, not planned: a queue per slot (Nightcap's load run on `Registers`, 2026-12-28; answered from the code, nothing measured here).** A replica takes a served space's
  requests one at a time (`Space::queue`, agreement.cpp), so one space never gives its store two keeps at once; a first read or change of a name costs two round trips and two keeps on each
  replica, one of each again on the fast path. Nightcap was told that several spaces are sound and the only way today to get keeps side by side, and was asked for its figures
  at 1 and 8 spaces. A queue per slot is looked at only if those show the queue to be the limit on real hardware.
  FIRST FIGURES (Nightcap's own, 2026-12-28, at f84d4f5f; one space, three nodes on one 4-core arm64 machine sharing its disk; a change is a read, then a
  compare-and-set). Near, 32 at once: about 215 changes/s and 290 to 300 reads/s with every request to another node; 185 to 196 and 415 with each name kept at one
  node. 36 ms apart, one name's work kept at one node: a read 42 ms, a change 83 ms (about 115 ms each when moved); 64 at once about 210 changes/s, 397 reads/s.
  They do not show the queue to be the limit: one shared disk, keeps not counted, 8 spaces not run (it wants one transaction over two names, so one space). Unexplained:
  near, keeping a name at one node helps reads and not changes. Next figures: three separate machines.
- **A branch is compiled with clang and the warning gate before it lands** (build/clang-develop.sh): gcc makes neither check, and
  that is how 3e5fd5e6 got through. It gets the hosted `check` and `tidy` steps too (build/branch-ci-steps.sh).
- **History rewrite: DONE (COMPLETED.md).** Two closed pull requests still reach old commits on GitHub: the maintainer's to settle. Commit ids quoted in TODO are the new ones. Dagda's
  history was rewritten too: any of its commit ids quoted here is old.
**THE ORDER NOW (the maintainer, 2026-12-26, relayed by the coordinating session): "get everyone to push, then work on
exclusively with dannan, dagda, and ilmarinen until we have a stable, working, long term forge."** It goes before
everything below.
- **One release (the maintainer, relayed 2026-12-26: "Keep one release", "Keep the wait"):** the forge waits for one Dagda
  release with the whole line. The reserved shares it waited for have landed; it still waits for steps 1 to 9 and the gate.
- **The order, accepted by the coordinating session:**
  1. LANDED with item 6 (COMPLETED.md).
  2 to 5. LANDED, each in COMPLETED.md: (g6), the admin spread and page base, (g5), (p1), the administrators kept by the cluster, (c1)
     and (u1). Starting a seed by name is the operator's loopback route, with step 2.
  6. Steps 1 and 2 of the design: LANDED together, 6d06b61b.
  7. The model of 4.7, NOT passed, and BROKEN on the final rule at three rounds (run38, 13:42Z on 2026-12-29): fix 1 of the audit's order above.
     Then steps 4 to 9; step 4 does not wait on the model; step 5, the store port, only after the model passes.
     **Step 4 (placement over the list, capabilities in it): its first part has LANDED, ef3a4732 (COMPLETED.md). What is left of it waits for the coordinating
   session: the failure domains and the spread ((a) and (b) below), and (2) `all_publish` goes, on a branch of its own, `feature/acceptor-judges` (worktree
   build/wt-judges, nothing written yet), as it needs no placement. Read on 2026-12-29: where stores
   may differ in keeping the floors, every change, transfer and finished transfer must count who told a floor, and a finished transfer has no answer that is both
   sound and always ends. RULED as asked (Decisions, (c)), IN WORK on `feature/acceptor-judges` (build/wt-judges, level with develop 28e44bb1, nothing written yet).
   WORK MAP (read 2026-12-29): `serve()` (agreement.cpp 2957) refuses, before the wrap and by the space's name, a store whose `keeps_stamp_floor()` is false
   (std::invalid_argument; the default stays false so a host store that says nothing is refused: the coordinating session's backstop). Then go: `advertise_serving`
   (1642, and its calls at 2987, 3016), `summaries_served` (1653; the fetch's `summaries` flag at 2207 becomes always true), `guards_served`, `stamps_served`,
   `prefixes_served`, `all_publish` (1661-1675); `told_of_floor` (1819) and `mixed` in `begin` (2051, 2056); `raise_stamps` (1811) always raises; `send_accept`'s
   five refusals (2276-2292); `made_for` (2322-2324); `bases_told` (3096-3101) always tells; the guarded start (3414, 3416; 3415's own-hash check STAYS); the
   transaction's parts (5133-5140). `checks_prefixes` (1555) becomes `hash != nullptr`: an acceptor with no hash still refuses a prefix by its own answer, which is
   evidence, not an advert. agreement.h: the four static advert names (659-673) and their doc words; the notice, slot and table adverts STAY. Test stores that
   inherit "no" and are served must say yes (a fixture's truth, not a loosening): node_test MemoryStore 3338, HeldKeepStore 3420; sim_agreement_test HoldingStore
   2975, ShutStore 3039, SlowKeepStore 3096; agree_registers_test 3194, 3676, 3739; agree_run_release_test SilentStore 243; agree_memory_store_test
   DefaultPrefixStore 197; check http_upgrade_test 129, reach_paths_test 905, agree_file_store_test 82, placement_served_gate_test 169. Tests on the adverts are
   REWRITTEN to the new requirement, none deleted: agree_guarded_change_test 184-229 (refused-unless-advert becomes made-with-no-advert; the second-look one becomes
   a replica that stops serving after its promise refuses the accept, nothing written), and 427, 473, 906, 1207, 1232, 1444, 1462; agree_prefix_guard_test 638,
   653, 689; agree_registers_test 3753, 3757; agree_stepwise_test 471, 481. NEW tests, red first: `serve()` refuses a store that says no, by the space's name, and
   nothing is published or served; a gated store (served_gate.cpp 54) forwards the answer. Docs: guide/transactions.md 186, 229-242, 309; upgrading.md 173-192,
   241, 245; CHANGELOG 399-414, 489, 516, 527; LLMS.yaml 225; the relay list. Then breaks, clang, check, tidy, the whole suite, land.
   Earlier note, kept: `serve()` refuses by name a store whose `keeps_stamp_floor()` says
   no, so no such set exists; then `raise_stamps` always asks, `told_of_floor`, `stamps_served`, `guards_served`, `prefixes_served`, `summaries_served`,
   `all_publish` and their four adverts go, and the notice advert stays. Stores outside Dannan: Dagda's durable store (agreed to keep both) and Mimir's wrapper of
   another store (`mimir/cluster/space.cpp`), which names neither floor and so inherits "no" without a word. Tests to be rewritten to the new requirement, none
   deleted: agree_guarded_change_test, agree_prefix_guard_test, agree_registers_test (3753), agree_stepwise_test (471); docs: guide/transactions.md, upgrading.md,
   CHANGELOG; (3) moving sets by placement goes with step 5 (Decisions, 2026-12-29; put to the
   coordinating session, with the first part of step 8 to be built meanwhile).** Found (2026-12-29): Dannan itself places and moves only its own roster space
   (`RosterKeeper::place`, by `Agreement::transfer`); every other set is named and moved by the host. Read: design 4.7's opening and 4.11,
     placement.{h,cpp}, list.h, cluster.h, change.{h,cpp}, registers.h.
     **TWO GAPS FOUND IN THE DESIGN, RULED on 2026-12-29 as recommended (Decisions, (a) and (b)); next on `feature/list-domains`:**
     (a) no record of the list carries a member's failure domain (`founded`, `joined` and `system` have none; it is only in the gossiped node record,
     which `place` may not read), though placement by domains, on by default, is a ruling (Decisions, 2026-12-24). Recommended: a
     field of the member, given at its founding or join and changed by an operator's act, that placement reads, so a change of it moves the placement version.
     (b) `SpaceSettings::spread` is a name with no meaning given anywhere, and 4.7 makes it an input of `place`. Recommended: empty means over failure
     domains, the default; one other name means domains are not looked at; a name the node does not know is refused, never guessed.
     **Read for step 8's first part (2026-12-29; no code until the coordinating session answers):** what stops a stamp today is `HybridClock::now()` throwing
     `ClockOutOfBounds` in two cases (hlc.cpp 73-79): the out-of-bounds flag, set by `Node::judge_clock()` (node.cpp 2543), and a last stamp or durable ceiling
     more than `max_ahead` past the wall, which is the lone node restarted behind its ceiling. `admit()` judges nothing while the flag is set (164-170).
     `judge_clock()` counts the agreed roster less the departed, with an offset per peer from the wall-clock probe (`membership/clock_offsets`), and gives a
     yes or no, never a middle value. Wanted: the middle offset over the members reached, itself among them, with "known" only at a deciding half of the list;
     `now()` stamps from the corrected time, or just past the ceiling, and reports. To settle first: a stamp may then run ahead of the wall without
     bound where `max_ahead` bounded it (what a peer's `merge()` does with it), and samples aged by elapsed time and not by the wall that is being corrected.
  8. The gate: whole suite, sanitizers, fuzzing, the upgrade proven on data written by the released 0.15 line
     (Decisions, 2026-12-28), and the maintainer's fresh yes for the tag.
- **Dagda's map:** its steps 6 and 7 wait on nothing (today's roster; `Nodes::members()` kept on disk and shortened only
  by a retire, as now). Its 5's rest needs our 4; its 8 our 2 and 6; its 9 our 2 and 9; its 10 our 5 and 6; its 11 our 2
  and 5; its 12 the model, then 5 and 6; its administrators' adapter `UserStore`.
- **The memory ledger's piece has LANDED** (2f437225; COMPLETED.md; its reasons under Decisions, 2026-12-29). Dagda was told that this commit removes `gave_up`.
  A cancel already wakes the wait (`Budget::wake()`), which was no hole. The cause of Dagda's 300 s read is open until it sends that node's extent size, capacity and reserves.
- **Idle transfer buffers and the forge's 300 s reads (2026-12-27):** in 0.14.2 the pool's idle buffers are ordinary speculative bytes, bound 256 MiB,
  so on a node whose speculative share is 64 MiB they keep a 16 MiB read out until its deadline. By the code and Dagda's sizes; not reproduced, and
  the holder not read on the node. ALREADY MENDED on develop (d1c79a57): shed for a waiter of any class. Left, with the ledger's mend: a case with
  those figures; and `Budget::reserve()`, which never waits, sheds nothing and so is refused for as long as the pool is full (accepted by the
  coordinating session: mended for loader and speculative, red first, with a test whose holder gives back on another executor than the caller's).
  Refusing at start a pool bound above its class: withdrawn, as the default bound would refuse every small node and does no harm once shed.
  The real case for `reserve()`: Dagda's `DistributedStore::enqueue_local_copy`, speculative, which drops its copy when refused. Told Dagda (by
  the 0.14.2 code, no test): a reply's fragments pass outside the speculative share but count in it, and a full ledger pauses that connection's
  reading rather than refusing, without asking idle buffers back. Dagda checks whether repair asks for more memory while it holds the reply.
- **Dagda's review of the store port:** it can implement it. Three answers given (Decisions), now in the text of
  `dannan/cluster/store.h` and in the design's 4.7 (the opening's steps).
- **Hosted CI:** main (80c2d952) and its CodeQL green, every job; develop as said at the top.
- **Steps 1 and 2 have LANDED** (6d06b61b, one squash; COMPLETED.md). Hosted run 52224375928 is RED: see
  the top. Still OWED of them: THE GATE measures the notice time equal to `dead_after` on the build machines under load (a paused node,
  a loaded node) with no false retire, and the control circuit's bytes with five nodes at the 2.5 s heartbeat, both figures recorded;
  `found_at_each_start` has no settings key; record 1 lacks a system's catalogue, fixed domains and object classes (step 6), and
  carried holds and the kind and rule of each old space (step 9), all before any release; `systems` is empty until step 4.
  Any test that founds a set of two or four with random ids chooses their order (`choose_first` in node_test.cpp).
- **Step 3, the fence, has LANDED** (a91c331e; COMPLETED.md). contract 2's `cut_off` state is step 7's. For the hosts' relay (the coordinating
  session has them): `Ports::boot_time` and `cluster::Reason::settings_unfit`.
- **Dagda's `AgreeFounding.ALoneGenesisNodeThatLostItsDisk` (2026-12-27):** told that the node must not state `alone`: it has
  peers. Cut off, its recovery fails and says why; healed, it commits from the other two. A red there is ours to mend.

**NOW, 2026-12-26: development was stopped, the cluster design is agreed, and work starts again.**
- **The stop.** The maintainer stopped all development on 2026-12-25 ("I'm worried that dannan/dagda are becoming a
  collection of kludges", "So, STOP all development") and ruled on the cluster model in thirty-one rounds until every
  host and Dagda had no objection. The design is `TODO/2026-12-26-cluster-design.md`, the master from here on; the
  record of the rulings, `TODO/2026-12-25-cluster-model.md`, is in the develop worktree and not committed (one path
  to take out, and one more reading against the public-repository rules).
- **How work starts (the maintainer, 2026-12-26):** "Land them first" for the three fixes parked at the stop;
  "Build stable parts, model 4.7": the parts of the design that stopped moving (the list as a chain, the fence and
  its leases, the founding act, formations, founding again) are built, while the rule for one change over several
  keys (the design's 4.7) is checked as a small exhaustive model, and is not built until that model passes;
  "Hosts' agreement is enough" in place of his own review of the state table.
- **Superseded by the design, to be planned again from it, not built as written below:** (p1), (c1), (u1), (s1),
  the placement parts and the all_publish fix. NOT (g5) and (g6), which this line once named: they stand. Their branches stay as they are until the new plan
  says what of each is kept. This file is brought current with the design after the three fixes land.
- **The design stands at entries 1 to 135.** Every host that answered has no objection to 1 to 134. Entry 135 (a removal
  also writes a record that the setting of that name or token hash is stopped, under a key made from the name alone)
  closes the gap Mimir and Lir found in 133, and is sent. Owed: the mends of 4.7's floor, once the model passes.
- **Who builds:** the maintainer stood every host down on 2026-12-26 but Dannan, Dagda and Ilmarinen.
- **The model of 4.7 (feature/several-keys-model): 4.7 does NOT pass as worded, and nothing over several keys or
  several sets is built.** Seven breaks so far; the first six are mended (the rule and its mutations are listed in the model's README on the branch; the runs before
  the seventh are in COMPLETED.md, "The several-keys model before its seventh break", and count for nothing on the rule as it will be).
  **THE SEVENTH BREAK (2026-12-29, xA,wA,rA+wB, three rounds, part 29 of 100, model-run31.log, 14686257 states): an opening loses a decided removal.** Read by hand
  from the trace: xA is decided at ballot 1 and carried on, decided again, at ballot 3. A member that dropped the record of ballot 1 reads as nothing to the
  round at ballot 2 and takes its wA, never decided. The member that holds the record at ballot 3 counts that one as past the removal, because 2 is above the
  ballot of the FIRST decision, and drops its own; an opening over the two then finds wA@2 alone. **Cause: the count is made against the wrong ballot.**
  **Mend, written (eaafad4b); its case breaks with the old count and does no harm by the new one, and the other six cases hold (model-run37.log):** (a) a member is counted only against the ballot of the teller's OWN copy: it holds the record at that ballot or above, or stands above it;
  any other is offered the record and takes it; (b) what was seen is of one ballot: it is forgotten when the member's own copy rises, and passed on only between
  copies at the same ballot. Mutations `drop_counts_by_first_decision` (shown by the case),
  `seen_kept_as_ballot_rises` and `seen_passed_across_ballots` (both found broken over xA,wA,rA+wB, 16.0 and 16.7
  million states). By the rule xA,wA,rA+wB holds to its end: 21517302 states, 0 broken. So does xA+wB,wA,xA+wB: 72728343 states, 0 broken, 1.5 GB (model-run37.log).
  Running: three rounds in hundredths, to 60 million states each, two workers (claim model-parts, model-run38.log; `build/model-remote38.sh` goes on where it was cut
  off); every option over two rounds and wA,xA,wA (claim model-options, model-run39.log, `build/model-remote39.sh`, the same); the CI step with its exit code (model-ci4.log). The coordinating session and Dagda are told.
  The CI step's two rounds are through on the final rule: 23 assignments, 32623340 states, 0 broken, 0 given up; the whole step ended with exit 0 (model-ci4.log). The first six
  hundredths of three rounds each gave up one assignment at 60 million states: a sweep that gives up is no evidence, so those are run to their ends or the bound is stated.
  The first three of them run now to 250 million states (claim model-ends, model-run40.log, `build/model-remote40.sh`).
  Then: the assignments that broke put into CI if their size allows; the wording of 4.7; the README's figures; the branch landed (clang, check and tidy first); the
  result to Dagda and the coordinating session.
- **Contract 2's headers have LANDED on develop** (build step 0; 3282 of 3282, in COMPLETED.md). Dagda is told (its header
  revision 4 waited); `transaction.h` is with Kvasir to judge.
- **Landed 2026-12-26:** the log flood's mend (60208349) and `If-Held` (5f86e0c9), each one squash, with their gate in
  COMPLETED.md (3252 of 3253, the one wrong expectation corrected, 403 named tests PASSED after). Hosted CI passed.
- **Next, in order:** the model, contract 2 and step 1, as above; `UserStore`'s extension, whose docs say that a
  removal is final, that the space holds nothing else that is removed, expires or has its key used again, and that
  the seed is written once; the two design documents checked and committed; build step 1. Follow each
  develop CI run to its end (f5dcc9e1 passed; plan commits start none).
- **The hand-over call (design section 5) is in the contract-2 headers since 2026-12-26:** `handover.h`, for a host
  that keeps registers in the engine directly; items by name and revision, `compare_brought` gives entry 134's order.
  Dagda keeps the opening's mark with the spaces a rebind sets aside, so that a ballot is handed over as read.
- **What the hold on 4.7 covers:** only the engine's own decided change over several keys of one set or over several
  sets, and what is built on it (a rename as one change; `transact()`). Not covered: a transaction record laid by a
  host in one-register steps (Kvasir), merged commits of several keys (AthenaSIP), a conditional commit in one merged
  space (Louhi). Told to the coordinating session.
- **Open:** Ath's bound (a holder of the list's lease learns of a new formation within F) is reasoned from the design
  and has no test yet. Kvasir is to judge
  `TxnState::lost` (under Decisions). Manannan takes a new space for its administrators.
- A code search of a develop worktree: `BASEMIND_DATA_HOME=<repo>/build/basemind-data basemind -q code grep '<pattern>'
  --path-contains <part>` run inside the worktree (indexed once with `basemind -q scan` there; the session's own index
  covers only the main checkout's branch).
- **Relayed as the maintainer's on the web standard (the coordinating session, 2026-12-26; under Decisions):** the
  contract's codes win and the kit stays as it is; a real tag in `If-Match` on a merged object is `400 invalid`
  with a message that names `If-Held`; a merged write short of its spread succeeds and says held and sought both in
  a response header the kit sets and in a field of the answer's body, the kit fixing both names once.
- **The hosts' corrections to the second contract version (through the coordinating session, 2026-12-26), each to be
  answered and the headers changed where right:** Kvasir, five on `registers.h` (a stamped change where the engine
  picks the stamp afresh on each attempt and tells it; a result returned from the run that was decided; an
  optional raise of the floor on an unstamped change, the floor told back; a strict read with the same raise in
  place of a read at a stamp; what `not_known` promises afterwards), a hold's members already released, where a
  failure goes and what a passed deadline is called in `cluster.h`, which part of a place is advice, and whether one
  host-laid transaction may name slots of several spaces of one domain. Ath, three on a node's own numbers (never
  given again across which events, a bound, what a cut-off node gets). Ath and AthenaSIP: how an operator's
  command reaches a running node that waits (one route on the loopback listener, asked of this project).
  Ilmarinen: how this node became a member, and a set state "behind no holder reached". Manannan: how a host ends
  its own delay of a retirement, and delays shown in the list. Louhi: where a host says its own leftovers remain
  or are gone, and which life of a remade space a set's state names. Lir: `member_gone` only for a member gone for
  good. AthenaSIP: a missing include. Lugh: `no_entry` (already added). Aonbharr's finding: an unfounded cluster
  logs two lines a second on every member for ever; say once and on change, and a test that a waiting node is
  quiet. Also asked of this project: whether the engine at Macha's pin opens over a binding file (the found-over
  revert).
- **The release's number (this session to the coordinating session, 2026-12-26):** the one release is 0.16.0 (the
  last tag is 0.15.0). The items listed below for 0.17.0 fold into it: kit and web items are built beside the
  critical path, the admin routing and page base first since three hosts wait on it; items the design replaces
  (the roster change at a time, the batched round, placement with transfer) are planned again from the design;
  the part list over 256 comes after step 5. No tag or version step without the coordinating session's fresh yes.
- **Answers decided for the hosts' corrections, not yet in the headers or the design** (the detail is in the scratch
  handoff build/stop-state-2026-12-25.md, its last section): Kvasir's five on the stamp calls are taken (the engine
  picks a stamped change's stamp; a result from the decided run; a floor raise on a change and on a strict read in
  place of a read at a stamp and of a separate floor call; what `not_known` promises); a host-laid transaction may
  name registers of any spaces of a domain; a hold shows whom it was ended for and whether it is a delay; one
  rule for where a failure goes; a node's own numbers are a decided counter, dense, with a caller's bound and a
  new reason `numbers_spent`; how this node became a member in the found answer; a set state "not behind"; a
  call for a host's leftovers; the life of a space in a set's state; an operator's route on the loopback listener
  for this project's acts in step 2 (hosts' own acts on it is new function, to be put to the maintainer). Not yet
  answered: nothing (the binding question is under Decisions; the log flood has its own bullet above).
- **Taken from Dagda for the draft's third pass (2026-12-26, 16:08Z):** a merged removal's marker is dropped at the
  earlier of two, every member of the set merged past it or retired, and the space's window passed (Dagda's
  sentence, its half; the reason is a rate limiter's short-lived keys holding a marker each for the whole window);
  the refusal of a fixed domain declared while cut off is `no_entry`, naming the domain, so no new reason. In hand:
  the header changes in the contract-2 worktree are all written and formatted, uncommitted and not yet built
  (the register calls, the list, the cluster port, the reasons, and their test); a place in the build queue is held
  for their red and green runs. One rule for where a failure goes is written beside `fault_of` in the reasons
  header: the fault is the one word (a refusal is `refused`, a round whose end is not known is `timed_out`), the
  value says the rest; this replaces "a refusal comes with no fault" in the bullet above. Next: the third pass
  over the draft, the runs, the commit, one answer to the coordinating session.
- **The model's design** is the scratch file build/model-4.7-design.md (universe, state, actions, what must hold,
  the mutations that show it bites, what it leaves out). It is being coded on feature/several-keys-model
  (`tools/model/several_keys_model.cpp` under the option `DANNAN_BUILD_MODEL`, off by default): ordinary rounds,
  closes and a lost seat first; removals and floors after. Nothing of it is built, run or committed yet.
- **The stop is lifted for every project (the maintainer through the coordinating session, 2026-12-26):** the focus
  is building out the new structure and every host conforming to it; questions go to the coordinating session, which
  batches them to him; the spec is finished by negotiation in parallel. The critical path is this project's headers.
- **The build order** (the design's section 8): 0 the second contract version as headers only, on
  feature/contract-2 in `dannan/cluster/` (hosts write ports and fakes against it now); 1 the deciding-half function
  and the list's order; 2 the chain with its own acceptor, the found act, joining, silent and retired; 3 the fence;
  4 placement over the list, capabilities; 5 the store port change (formations, the close, the held mark,
  incarnations), after the model passes so the port changes once; 6 the directory, changes over several sets, ending
  a space; 7 the second contract version working, where hosts move; 8 the clock; 9 founding again and the former
  member's join. A change over several registers or sets waits on the model in steps 5 and 6; the rest does not.
- **The model of the several-keys rule:** a hand-written exhaustive explorer in C++ in this repository, the cases of
  the design's section 9, run on the build cluster and as a hosted CI step; hosts are told through the coordinating
  session when it passes.

- **The safety review of the design's newest text** (thirteen findings; build/review-safety-draft4e-2026-12-26.md,
  a scratch file) touches only the several-keys rule, removal floors, the directory and the catalogue: steps 5 and 6,
  none of the stable parts. Dagda has taken the nine that touch its joins. They are folded into the design as
  changed sentences (a draft 4g), sent to Dagda first and then to the hosts through the coordinating session; the
  model gains late and repeated learnings and late exchange copies as cases.
- **Ruled by the maintainer (through the coordinating session, 2026-12-26):** a member cut off when a system's
  fixed domain is first declared refuses a plain write to it by name until the decided identity record reaches it
  ("Refuse by name"): a named exception to "a cut-off member keeps taking merged writes", to go into draft 4g.
  And "4f line replaces them": there is no separate 0.16.0 of this project or 0.9.0 of Dagda; hosts ship once, on
  the second contract version. Live fixes still land on develop.
- **Who waits on what:** Dagda has confirmed the four readings of the store port and has been told the header as
  changed for its four points and the node id type (it checks the bound on starts against its half); Dagda and
  the hosts wait on draft 4g; this project on the two gates running for the first two fixes (the third,
  conditional forget, runs when a machine frees), on Kvasir's correction of the three stamp calls in
  `registers.h`, and on the coordinating session for what the web standard says of `If-Match` with a real tag on
  a merged object and for `If-Held` in its CORS list.
- **Next, in order:** land each fix as its gate ends (squash onto develop, the record with the gate counts, push,
  follow CI); run the header tests red then green on a build machine and commit them on `feature/contract-2`;
  draft 4g (the review's P1 to P13 with Dagda's words and the sentences owed from the decisions below), to Dagda
  first and then the hosts; the model of section 4.7; `dannan/cluster/transaction.h`, the transaction record's
  calls declared for contract version 2 from what the engine does today; the admin kit's `If-Held`
  (`feature/admin-if-held`, test-first); then steps 1 to 4 and 8 of the build order.
- **The admin kit's `If-Held`: landed on develop as 5f86e0c9 (the gate and the record are in COMPLETED.md).**
  What follows is its history on `feature/admin-if-held` (35bc6b2a): three tests and
  the changed preflight expectation, seen to fail against a body that always passed, then the real body (one tag,
  compared whole; none held means not held; 412 `<service>.not_held`), `If-Held` in the preflight's allowed
  headers, and the guide and changelog entries. Next: the whole suite once, then one squash onto develop. To ask the coordinating session: the kit answers `no_majority` 409 by Tir Admin's
  table, and the web standard's 1.5 says 503 for it; one of the two is to change.
- **Decided while writing the headers:** the second contract lives in `dannan/cluster/`, namespace
  `dannan::cluster`, so hosts switch on one type for a refusal; a read's "copies unreachable" and "named and gone"
  are an `Absence` beside the answer, not a reason, because they are answers and not refusals; a condition is on a
  whole place (generation, formation, count), because the review showed a count can come again after a formation
  opened with a loss; the deciding-half function is not in the headers, because it is step 1 and written test-first.
- **Decided since, with Dagda and the hosts' questions (2026-12-26 afternoon; in the headers, pushed on `feature/contract-2`):**
  a node's id is one type, `dannan::identity::NodeId`, in the contract and in Dagda (Mimir asked for one; it is
  sixteen bytes with one text form, so a store keys on it with no second parse rule); a set keeps one close, the
  highest, because a close binds every formation below its target (nothing grows without a remover); a removal's
  record is outside the summary and the store lists them (`removals`), so two members holding the same values
  answer the same root whichever has dropped (Dagda's preference; the review's P13 carried one step on); a store
  directory's vote count is read only to show a store put back from a copy, so a count too high is harmless and a
  store may keep it a set and answer the sum; `Loaded` and `sets()` name the store directory a set counts toward;
  keeps of two sets may finish in either order; a subscription to a whole space starts from the present, because a
  space has no place of its own (Mimir); a ballot given with "not known" is evidence only and no call takes one:
  a strict read settles the round, and the answer carries the place the change would have taken (Mimir; storing
  each value's first ballot was weighed and left out, as it costs every register for a case a host's own id in
  the value already answers; reopened if a host shows a case that cannot). Owed to draft 4g from these: the
  summary's cover, and that a peer remembers only a member's highest start while a member keeps its own starts
  from the lowest one it last heard a member of the list remember (Dagda's correction: a member knows what it
  has heard a peer say, not what the peer remembers, so there is no fixed bound; a start never shown to a peer
  need not be kept, and `Start` carries `shown`).
- **Asked by hosts, answered through the coordinating session (2026-12-26):** Kvasir on whether the present
  transaction record stays in the engine: it stays. It is a write-once verdict register, lays that are
  one-register changes, a resolver and a sweep, so it rests on nothing the model must first pass; a host's own
  intents inside its values are not the engine's, and the rule that a register carrying an intent takes no other
  decided change speaks only of the engine's change over several sets. Its calls work as they are until step 7
  and contract version 2 declares them in a header of their own. Epona on one large set or several: several (a
  space is many sets, each register decides by its own rounds, and a trade across two sets is a change over
  several sets); owed to draft 4g: what the design says of a name's set and whether a host can place two names
  in one. A condition on a key read and not changed: a case for the model and for the several-keys call. The
  admin kit's `If-Held` beside `if_match`, its `not_held` code and the CORS list: a real gap against section 1.5
  of the stack's web standard, taken as a feature branch after the three fixes.

**In progress, 2026-12-24 (the maintainer, 2026-12-14: "Continue autonomously, until you need me. Ask interactive
questions when you need to. Commit and push as required.").** Everything before is in COMPLETED.md. History was
rewritten on 2026-12-14 (ids before then are old; build/author-rewrite-commit-map.txt maps them).

- **Written before the stop and still parked, each red first and unbuilt:**
  - (s1), feature/served-recover-deadline: the served gate gave `recover()` a deadline always inside `recovery_wait`, so a
    space served before the gate's read never recovered. Fix 421dea34, red 1197076b and ca773e45. It lands with the
    served-gate mend above; (p1) is merged into it.
  - (c1) and (u1): landed 2026-12-27 (COMPLETED.md); feature/unfounded-quiet is superseded.
  (p0) ASKED 2026-12-25, Dagda's finding, confirmed in code: a slot no acceptor has recorded is served by
  Table::genesis as version 0, and transfer and admission move only recorded slots, so a space first served
  after a majority of the genesis set has retired can never found. Recommended: 0.16.0, in part 3, version-0 set
  placed from the agreed roster at a sequence named in the founding request (genesis only before a roster),
  behind a capability; else 0.17.0 with a documented limit. Dagda waits on neither. RULED 2026-12-25 by the
  coordinating session: 0.16.0, folded into part 3; not a documented limit (breaks the 2026-12-24 order).
  Conditions: (1) red first on current code, a cluster with a majority of its genesis set retired cannot found a
  new space, then green; (2) forced: acceptors at different roster sequences, one refuses naming its sequence, the
  founding retries and succeeds once they agree; (3) forced: a 0.15 peer without the capability advert gets the
  genesis path only while no roster is founded, and is refused, never misplaced, once one is; (4) the wire step
  behind the capability, in the NOTICE and changelog; (5) the paper amended for version 0 of an unrecorded slot. Answered 2026-12-25, no work asked:
  Dagda's L2 questions on using a slot's serving set as a head space's holder set (read yes but a hint; no
  set-change notice for a slot not served; catch_up does not gate the move and on_slots names no old set; one
  member at a time via the space's own Wanted; size and capability per space). Should Dagda ask for on_slots to
  carry the old set and versions (part 3, unbuilt), it goes to the coordinating session as an ask. Earlier, 2026-12-24 18:00Z: The maintainer's go on placement code ("Go, part 0 first", through the coordinating
  session): build in the paper's order 0, 1, 6, 3, 2, 4, 5, 7, each part its own feature branch, red first, gate on
  a claimed Pi, squash onto develop, counts to the coordinating session per part. No nested domain levels. Nothing
  tagged: 0.16.0 waits for all eight parts and his fresh yes.
  In hand:
  (1) custody_created: landed 4977d19b, gate 3135 of 3135, docs 0 (COMPLETED.md). Follow its hosted CI.
  (2) Part 0, agree::FileStore: landed e0d4aac8, gate 3150 of 3150, docs 0 (COMPLETED.md). Follow its hosted CI.
  (3) Part 1, the agreed roster: landed c5c479ee (record 2c0380b4), gate 3222 of 3222; docs failed on two undocumented
  HeldSpace fields, documented in 2b7ad2dc, docs step alone clean, no test rerun (COMPLETED.md). The admin stream
  race before it landed f5782c00, AdminApi.* 63 of 63. Follow part 1's hosted CI.
  (g2) the owner's record: landed 7d9b5322 (record 3a4ba725), gate 3226 of 3226, docs clean (COMPLETED.md). The
  narrower rule, ruled 2026-12-25 after "direct wins" failed the advert watch: newer stamp wins, or the owner's
  direct record when the held stamp is ahead of the wall; stamps clamped to wall plus stamp_tolerance. Follow CI.
  (g3) the cancellable schedule: LANDED d481f743 (record d8e31f0a), gate 3240 of 3240, docs clean, TSan and
  ASan plus UBSan 50 of 50 (COMPLETED.md). Hosted CI for d481f743 followed (build/ci-d481f743.log).
  (g4) Ath's conditional forget: LANDED 2026-12-26 as one squash, gate 3246 of 3246, docs clean (COMPLETED.md).
  (g5) IN 0.16.0, after (g4), before part 6 (the maintainer, 2026-12-25: "Dannan 0.16.0"; Decisions). Dagda's ask, background work under user load (the maintainer's ruling
  to Dagda: a reserved share for background work, never zero; all of an idle node; rising with the backlog to
  about half). Read on develop, all three holes are real: RequestScheduler::data_loop (scheduler.cpp:450) serves
  the foreground queue whenever it is not empty, so loader and speculative work starve under a steady
  foreground; class_gate.h's weights (95/5) are fixed at construction (only set_contended changes at run time);
  WorkerPoolConfig::reserve {1, 1, 0, 0} keeps nothing for loader or speculative. Not yet read: the retained-memory
  ledger, the buffer pool, a link's send order by class. Dagda 0.9.0 waits on the release that carries it. DutyShare::set_weights
  was asked and then withdrawn by Dagda (its repair runs on one time budget of its own); not built, as no caller
  needs it. Shape as proposed: never-zero floors for loader and speculative in the scheduler and the worker pool;
  all of an idle node; a live share setter, defaults 10% rising to 50%, both options; per-class figures. Memory and
  link floors too (his rule: "10% CPU/bandwidth/memory/time"). Red first, step-forced. Read 2026-12-25, both holes real: (memory) RetainedMemoryLedger
  (retained_memory.h:102) lets foreground use everything but control's reserve, so loader and speculative hold
  nothing under a full foreground; (link) OutboundQueue::next (outbound.cpp:138) sends the most urgent class
  first, so loader and speculative frames never leave while foreground frames queue. Control stays strict (law 1);
  the floor is between foreground and the two lower classes. The buffer pool (buffer_pool.cpp:62) charges its idle
  cached buffers as speculative and not reclaimable: under a floor they must not fill it (reclaimable, or kept
  out of the floor's count). Design SENT to the coordinating session 2026-12-25, with the consumer shape it asked for
  (Ath, Ilmarinen, Louhi, Hearth run their own background work through the shares): Context::shares() ->
  sched::Shares, demand(WorkClass, name) handles raising a node-wide share (largest demand wins, clamped to
  [floor, bound]); defaults loader 10%, speculative 10%, bound 50%; per-class turn and byte deficits, ledger floor,
  gate set_share, reclaimable buffer-pool lease, figures. Asked: largest not sum; floors per class or one 10%.
  ACCEPTED by the coordinating session 2026-12-25: largest demand, not sum; floors per class, loader 10% and
  speculative 10% each (the law gives the loader "a reserved share of its own"), bound 50% for the two together;
  each a documented ShareConfig option, zero refused. The docs' worked example is Dagda's rise driven through a
  Demand: to the bound at once while any object is on its last copy, else with the fraction below copy count.
  ADDED 2026-12-25 (Mimir, through the coordinating session, accepted): every agreement call goes as control
  (node.cpp, the Agreement::Call hook passes FrameType::control), so a consumer's catch-up or background read is
  never in a lower class. Agreement::Call gains a class; an agreement read and catch_up take an optional class,
  control by default; votes, commits and sweeps fixed at control. Every message carries its class
  byte, the answering scheduler queues by it and the session answers in it. CORRECTED 2026-12-26: a receiver refuses
  agreement's messages in any class but control (net/routes.cpp, `control_only`; channel.cpp:571), so prepare, accept,
  fetch and their replies must be opened to any class. That needs no wire step only because wire 4 has not shipped and
  0.15 is refused at the handshake; after 0.16.0 it would have needed one. API and ABI, in (g5)'s NOTICE. Two
  more reds: a read and a catch_up named loader queue behind control on both nodes; under a steady foreground
  load a read named loader is still served within its floor on the answering node (governed by the share).
  The first is written, not compiled (`Node.AnAgreementReadAndACatchUpTravelInTheClassTheirCallerNames` and
  `RouteTable.AgreementsRoundsTravelInAnyClassOnControlAlone`; the parameter is there and applied nowhere). The second
  waits for the class to be carried: until then the read goes as control and is served whatever the shares do.
  The five share reds are read (build/red-shares.log, 2026-12-26 22:30Z): exactly those five FAILED, 109 PASSED. The code for
  the turns, the link and the ledger is WRITTEN on feature/fair-shares, not compiled, with `FairTurns.*` (9) and five more
  `RetainedMemory.*`. NEXT: build and run `FairTurns.*:Scheduler.*:WorkerPool.*:Outbound*:RetainedMemory.*:ClassWaits.*`,
  see the new tests red by breaks, then the class reds, then the node-wide API below. (g6)'s cause was reported 22:25Z.
  Changed from the outline while writing: foreground waits on the floors as SHARED, not own, so that small foreground work
  cannot starve a large waiter; a floor's own work is `Fit::reserved_in_turn` (only its own class ahead holds it back);
  control's wait still comes before a floor (law 1); a release also wakes the first loader and first speculative waiter,
  since only the head was woken and it may be a foreground waiter that still does not fit; `set_floors` refuses floors that
  do not fit beside control's, foreground's and reassembly's reserves; reclaimable bytes do not count towards a floor; a
  data lane's reassembly leaves the reassembly reserve first, floor or not. THE SHARES' CODE, as outlined:
  - One pure class in dannan/sched/shares.h, used by `OutboundQueue::next`, `WorkerPool::pick` and
    `RequestScheduler::data_loop` (net/scheduler.cpp:450). Shares in thousandths and integers, 100 each by default. On
    every spend outside control, each background class with work waiting is credited its share of the cost; its own
    spend is taken off. It is due when owed at least half its next piece, so it stays within half a piece of its share.
    Half, not any: `Outbound.TheMostUrgentClassLeavesFirst` must stay green, and the tests' ten in a hundred must hold.
  - A class with nothing waiting is owed nothing. Debt stops at half a piece, so what loader took of an idle node is not
    repaid under foreground. Credit stops at one spend's share plus one piece, so a class resting on its gate banks no burst.
  - Order: control first, then a due class that may run, then the order of today. Read-ahead counts as foreground.
    A turn costs 1 in the pool and the scheduler, the fragment's bytes on the link.
  - Memory: bytes held per class; foreground stops short of the unmet floors (`wait_own`); loader and speculative each
    leave the other's unmet floor; within its own floor a class is admitted as `Fit::reserved`; `ceiling()` and
    `acquire`'s own bound (read before the lock today) take the floors off, so an impossible ask is refused at once.
  - One test to loosen before it can be green: `Outbound.BackgroundWorkHasItsTenthOfTheLinkUnderASteadyForeground`
    wants exactly a tenth, and a first fragment carries 8 bytes less: allow one fragment, as its neighbour does.
  - The node-wide API: `Shares(ShareConfig, changed)`, `now()` without a lock, `demand(WorkClass, name)`, `asked()` for the
    figures; written in dannan/sched/shares.h and shares.cpp. Loader's share is settled first, speculative keeps at least its
    configured one. The queues PULL (`const sched::Shares*`, null for the defaults): `OutboundQueue` through
    `SessionOptions`, the client and the server; `RequestScheduler`; `WorkerPool`. The gates and the ledger are PUSHED from
    `changed`. The floors give way so that foreground can always hold `max_message_bytes`
    (Decisions), and `BudgetNoun::declare` holds the floors back at the bound.
  - Then the node's wiring and config, `Context::shares()`, the buffer pool's lease, the figures, docs, the NOTICE.
  (g6) RED WRITTEN, feature/split-heal-time 28edb835 (build/wt-g6): SimNodes.ASplitShorterThanTheExchangeBudget
  HealsWithinDeadAfter, 3 nodes, {0} cut off 2.7 s, then everyone knows everyone within dead_after (2 s), seeds 1
  to 10, each seed's figure printed. The same test on 0.14.2 in build/wt-g6-0142 (uncommitted, the bar). To run
  both on a claimed Pi after (g3)'s gate.
  (g6) 0.16.0 CHECK, a consumer's report (Ilmarinen, 2026-12-25; log ../ilmarinen/build/scratch/diag-world.log):
  on develop's simulated nodes a 2.7 s split leaves the three nodes not all knowing one another for ~27 s after the
  heal; passes on 0.14.2. Reading: exchanges sent as the split began are lost, and the membership pass ends only
  when its last exchange is over (node.cpp:2058), so it holds the next pass for exchange_budget (30 s); nothing
  after the heal starts one sooner. Possibly a regression from the parallel pass (e68cc71, after 0.15.0). To do
  before 0.16.0: a red in Dannan's sim tests (split shorter than the budget, heal, time to full mutual knowledge,
  0.14.2's figure as the bar), find the cause by evidence, then report to the coordinating session before fixing.
  ACCEPTED by the coordinating session 2026-12-25, placed after (g4) and before (g5)'s code.
  Touches (5b): the simulator drops a call silently where a real session fails when it breaks.
  (5b) ON THE 0.17.0 LIST (the coordinating session, 2026-12-25), a consumer's report (Dagda, 2026-12-25, not blocking): the simulator drops a call to a
  node that is down and never fails it, where the real transport fails it; a caller with no deadline of its own
  waits for good. Dagda proved it in its own fixture (red a63522dd3, green 518a9ed45 on its branch) and wraps it.
  To do: a red in Dannan's own sim tests first, then the maintainer's yes before any change.
  (5d) 0.17.0, APPROVED by the maintainer 2026-12-25 ("Yes, in 0.17.0", relayed by the coordinating session) (Lir via the coordinating session, 2026-12-25, plan only, no
  code before 0.16.0 is done): the admin kit's password sessions (PasswordSignOn) are known only to the node that
  gave them, so behind a name any member answers, sign-on breaks. Proposed and sent: a sealed session token (subject,
  scopes, expiry, session id) under a key derived from the cluster secret through the crypto ports, verified by any
  member with no storage; sign-off through a small agreed register of revoked ids until expiry; failure counting
  stays per node, stated in the admin guide. A kit API change, so 0.17.0. Notes from the coordinating session:
  sealing and revocation behind the crypto and store ports; no token field on any page. Also in (5d): POST /session
  checks no Origin on the server today (only JSON-only plus the cors_origins preflight, api.cpp:795, sign_on.cpp:574);
  add a 403 for an Origin present that is neither the request's own scheme and Host nor in cors_origins.
  The rule, as corrected by the coordinating session from Lir's case (a TLS-ending front passes plain HTTP, so the
  browser's Origin is https://name while the kit sees http with Host name; no trusted-proxy header): accept an
  absent Origin (programs); "https://" + Host whatever the listener's scheme; "http://" + Host only where plain
  sign-on is already allowed; any origin in cors_origins; refuse the rest with 403. The TLS-ending front case is
  in the tests, red first.
  (5e) 0.17.0, admin routing (the maintainer's ruling 2026-12-25, relayed by the coordinating session: real paths,
  no hash or query routes, the base injected, refresh and hard links work, no exceptions). Tir Admin and the library
  bring ONE design for how the shell is given its base; the kit's side was sent to Tir Admin (a configured base; the
  shell page for every path under it that is not an asset or an API route, spa_fallback; the base written into one
  placeholder in index.html at serve time, no-cache with an ETag over the written bytes). Nothing built before the
  coordinating session accepts the design. The manifest-base rule was withdrawn, so the guide keeps "/session".
  Design (c) is Tir Admin's draft 4 (tir-admin build/designs/admin-base.md); the kit's answers went to Tir Admin:
  a base option on the kit's Api over every route; health and ready at the root; StaticSite decides on the segments
  as sent, with reserved prefixes, a dot never an extension, %2F never a separator (static_site.cpp:139,
  server.cpp:94). Reds written, NOT RUN, on feature/spa-dotted-path (build/wt-spa, 94cddc07, c97a836a, 76e832fa).
  ACCEPTED by the coordinating session: http_static_site_test.cpp:272's premise restated against a reserved assets
  prefix (the test stays), named in the commit and the 0.17.0 notes since it alters StaticSite for every site.
  The reds run once (c) is accepted, with no cores taken from 0.16.0.
  Draft 6 (with the coordinating session for acceptance) adds: on the kit's admin site a file is served only under a
  reserved name (assets/, the module's prefix), every other path under the base answers the page even if a file of
  that name exists (a StaticSite option; other sites keep looking files up); health, ready and session stay
  reserved under every base (404 there), health and ready served at the listener's root only.
  DESIGN (c) ACCEPTED by the coordinating session (draft 6 plus: 405 for other methods on a screen path, a named end
  for the slash-form manifest, %2F shown on the trial before relied on). The kit's part is 0.17.0, after the 0.16.0
  tag; the reds on feature/spa-dotted-path run first. Item 7: on admin pages nothing outside the reserved names
  answers a file; StaticSite keeps file lookup as an option for other sites.
  Rulings relayed by Tir Admin: only "." and ".." are special ("..." passes unchanged, page and API parameter); any
  method but GET or HEAD on a screen path is 405 (both now reds, eb0ea9bd); the manifest's "entry" and "password"
  without a leading slash (the console refuses the old form from its 0.2.0): docs/guide/admin.md's "/session"
  example changes with the kit's 0.17.0 change. The one reference: tir-admin build/designs/admin-base.md.
  Later rulings (the coordinating session): one base per listener (no list of mounts); a registered route always
  answers before the fallback, a catch-all included: NOT met today (the router takes the first fitting route in
  registration order, server.cpp:85-116; StaticSite is a tail route), so the fallback ranks last, with its own red;
  user apps follow the same rule (the maintainer), so base, filled page and reserved names are StaticSite options,
  the admin site one user. "metrics" reserved like health and ready (root only). The "~" escape (G), narrower form,
  awaiting the coordinating session's confirmation: on routes that mark it, in the admin kit's Api, a captured decoded
  parameter matching ^~+(|\.|\.\.)$ loses one leading "~"; red: "~","~.","~..","~~","~~." give "",".","..","~","~.",
  and "~bob","~foo.","~~x" unchanged; an unmarked route gets all unchanged.
  Route order refined (Tir Admin): the site is last of all, after other tails too (the router's last place); red: site
  added first, then /v1/{path...}, GET /v1/nope answers the catch-all's 404. J (Hearth, not yet ruled by the
  coordinating session): a GET route conditioned on named media types in Accept (q > 0, profile matched when named;
  */* and none do not fit), the rest falling to the page; the router sets Vary: Accept on both answers (and 304s).
  Answered: fits 0.17.0, in http::Router.
  ALL RULED (the coordinating session, relayed by Tir Admin): the narrower "~" form accepted on marked routes; J
  accepted with a red for each answer, Vary: Accept on every answer at such an address, 304s included; "metrics"
  reserved; the site last of all. The reference is now tir-admin docs/admin-base.md; items 7 and 2 are Dannan's.
  WAITING on Dannan 0.17.0 and the library (the maintainer, relayed): Anghammarad 0.2.0, Louhi's release on Dagda
  0.9.0, Aonbharr's first install. So (5e) leads 0.17.0, straight after the 0.16.0 tag.
  (5c) 0.17.0 list, for the batched round's design (Mimir, 2026-12-25, not blocking 0.16.0): a "background" mark on
  a batch, so the acceptor charges its promise and accept work to the speculative share (expiry removals). First
  view sent to Mimir, not a decision: the mark changes when the work is done, never whether (no refusal, no lost
  vote, the caller's deadline kept); one class per batch; a caller's change meeting a pending marked batch on one
  name promotes that batch to control (priority inheritance) rather than overtaking it. Mimir's point for the
  design: promotion moves the whole batch, so a caller can wait behind every other name in it; promoting only
  the touched names' work fits only if one vote per batch allows it. Mimir's side: its
  build/designs/write-path-rethink.md sections 4.4 and 6 (g), not yet approved by the maintainer.
  (5a) 0.17.0 list (the coordinating session, 2026-12-24): owner-signed NodeRecords in certificate mode, signed by the
  node's own key under the P0 order (never RSA), checked on observe, with a wire version step; key mode's docs say
  records are trusted to every key holder.
  (5) 0.17.0 candidate, a consumer's ask (AthenaSIP, 2026-12-24, not blocking): dannan::config reads toggles only in
  lower case; YAML 1.2's core schema also takes True/TRUE/False/FALSE. Put to the maintainer at 0.17.0 planning;
  AthenaSIP keeps a migration-note line meanwhile.
  (4) Anghammarad asked how to make an epoch fence over agree::Registers; answered (advice only, the coordinating
  session rules): a confirm before a batch is not a fence, the commit record must check the epoch in the same
  agreed operation (transact, or change with a guard); raise by compare_and_set through apply().
- **RULING, 2026-12-24 (the maintainer, relayed by the coordinating session; Decisions, "0.16.0 waits for
  placement"):** 0.16.0 waits until placement is in it, and the placement design comes first. One design, its paper to
  the coordinating session then the maintainer before any code: placement with transfer (from the 0.17.0 list), the
  paged slot move past agree::max_names, an agreed retire that moves a node's slots off before it leaves with a
  safe-to-remove answer, capacity-weighted placement for several copies (E), Registers reading the slot advert (C);
  the test: once every founder is retired, no node is special. C, D and the paged move "All three together", nothing
  of C early; C's red test stays on its own branch. Finish the gate items in hand (the TLS landing); tag nothing.
  Manannan's ask, **ruled "Into 0.16.0"** (the maintainer, via the coordinating session): ProgramSpec::custody_created,
  called once on --init-custody with the new id, never on a plain start (an exception refuses, exit 1), so a host
  opens its stores once with fresh=true (Dagda backs it over a marker or a register). Branch
  feature/custody-created: red test first, then code, header, guide, CHANGELOG; tell Manannan and the coordinating
  session when it lands.
- **NOW, 2026-12-24 16:30Z (read this first; the long items below are the history).** The accept-pause seam
  **landed** (505175bd, record 769808b5; gate 3132 of 3132 on a Pi; seen red at 1cde13d2, both tests, green 18 of
  18); hosted run 51613807568 followed (build/ci-seam.log, ends "done"; report to the coordinating session). The TLS
  groups fix: seen red at 6c0cb902 (the new test alone, 8 others green), green 58 of 58, gate 3133 of 3133 before
  the seam landed; develop merged in (2c7f1f02); the gate again running on a Pi (a full build; build/gate-tls.log);
  then land (`land.sh fix/tls-groups-list ../tls-msg.txt tls`; rec.py 'tls' and tls-red.txt ready), push, follow
  CI; tell Louhi and the coordinating session. Then items 4 and 5 below.
  - **The storage order (the maintainer, 2026-12-24, via the coordinating session):** any number of nodes, nodes come
    and go, add redundancy and capacity, no node or permanent role special; full replication stays valid for small
    data every node reads. Paper audits only, no code: the coordinating session sequences the gaps with the
    maintainer in one round. Answered from code: a plain node runs no Admission (node.cpp:842-864), so the genesis
    set stays special unless a hosted system wires it; Epona's and Hearth's bounds (max_names 4096 wire.h:27, a
    decode bound, a paged move unplanned; max_slots 8192 fixed for life; 256 parts structural, format 2 in 0.17.0;
    no near-bound warning); Mimir's C (Registers::serving answers the genesis set for an unlearned slot,
    registers.cpp:117-131, never reading the slot advert the page reader already uses, agreement.cpp:3501: a few
    lines, recommended 0.16.0 if the maintainer agrees; the coordinating session puts it to him as "into 0.16.0": until
    he answers, its red test may be written on its own branch, fix/registers-moved-slot, and seen red, never merged), D (retire is local, context.h:229-246; an agreed retire is
    undesigned, with placement), E (shard = first 32 bits, placement.h:34; by_capacity with several copies moves
    boundaries; a weighted-rendezvous scheme beside it recommended). Nothing is built until the maintainer places it.
  - **0.17.0 exists** (Decisions, "2026-12-15, 0.17.0 opens", superseding "no 0.17.0" the same day): the coordinating
    session agreed after checking; item 6's heading corrected (8cfee8d0).
  Before 12:05Z: Landed since the last
  update: the admin kit's asks (bec00dab, record 3a58181b, gate 3132 of 3132 at 3cf42fce; reds: the 12 new tests on
  frozen stubs, 332 others green). Run 51538837083 (fuzz) ended all green after its package (x86-64) re-run; the
  coordinating session, Epona and Kvasir told. Run 51566130618 (6a78992b): green but deb (arm64), the accept-pause
  ambiguity (item 2; no rerun, the tag judged on a run with the mend). Next, in order:
  1. **Develop e9bac66b pushed (origin, forge); hosted run 51579885439 followed in the background (log
     build/ci-kit.log, ends "done"); report its end to the coordinating session.** Anghammarad (signatures), Aonbharr,
     Tir Admin (the 404's Allow-Origin is tested, line 430) and Manannan told; Anghammarad told to ask Dagda for a
     pair past bec00dab, else a private prefix. Dagda's CHANGELOG note on Codec `chain` landed with the kit.
  1b. **Answered Tir Admin (no code asked):** the http server answers GET and HEAD /health itself, before the router,
     when it has a readiness (http/server.cpp:291, body {"health","checks"[,"starting"]}, 200 ready or degraded, else
     503); /ready is always the kit's. Closed.
  2. **The accept-pause tests onto a seam (agreed with the coordinating session, 2026-12-24; 0.16.0).** Hosted run
     51566130618 was red in deb (arm64) on ServerWaits.AnAcceptPauseEndsOnTheStepOfItsTime alone (3119 passed): the
     test's sign of the pause, one more watch on the stepped clock, is shared with the handshake's bound that admit()
     starts, and descriptor exhaustion is process-wide and cannot be forced, so an accept that succeeded passed the
     wait (pre_auth()==1). Not a server fault. Mend: a ServerOptions seam failing the next accept on demand; both
     accept-pause tests onto it, each asserting the pause's own watch with pre_auth()==0 before the step; red first,
     tests kept; one gate. **State (12:15Z):** branch fix/accept-pause-seam (build/seam/wt-seam): 1cde13d2 tests
     (ServerOptions::accept_fault declared, unused; Exhausted removed; each test asserts pre_auth()==0 at the pause's
     watch, the first also that the failed connection closed), 3711c454 code, then the CHANGELOG line; check clean.
     Red tree build/seam/wt-seamred at 1cde13d2. **Red seen and green seen on a Pi (12:30Z):** at 1cde13d2 both
     accept-pause tests red (30097 ms, the failed connection kept; 4 ms, pre_auth 1), 16 others green
     (build/seamred.log); at the fix 18 of 18 green (build/seamgreen.log); build/seam-red.txt written. Next: one gate,
     land.
  3. **The TLS groups list (Louhi's finding; red first, 0.16.0).** No non-test path joins a classical group with ":"
     (the Suite's default is X25519MLKEM768 alone, certificates.cpp:302). The fixture tls_tuning.h:36
     classical_tuning() is "X25519MLKEM768:X25519:P-256": mend it to "X25519MLKEM768/X25519:P-256" with a test that a
     hybrid-capable client gets the hybrid; a TLS guide line on "/"; and the comment on TlsAlgorithms::groups
     (dannan/crypto/suite.h) to name "/" and why (a ":" list is one tuple; Ilmarinen's reading).
     **State:** branch fix/tls-groups-list (build/tls/wt-tls): 6c0cb902, TlsPolicy.AHybridCapableCallerGetsTheHybridFromAMixedList
     (a caller listing "X25519:X25519MLKEM768", its share X25519's, against the fixture's list; expects the hybrid,
     no WARN). fd2a6876 the fix: the fixture "X25519MLKEM768/X25519:P-256", the TlsAlgorithms::groups comment
     (suite.h) and TlsTuning::groups (certificates.h) naming "/" and why, docs/guide/nodes.md and a CHANGELOG line;
     check clean. Next: the red run (never ran, the Pi went down first), green, one gate, land; tell Louhi and the
     coordinating session. If the test is green on the old fixture, report it rather than force it.
  4. **The clang gate step**: its own branch, a kept tree at build/ci/clang in tools/ci.sh's gate, compile only. In
     0.16.0 if ready before the tag; it never delays the tag.
  5. Contended-round fairness (a sim test seen red first; tell Mimir). Then the release (Boost 1.93.0, sanitized
     packages, full matrix once, README wire version line 272, the maintainer's fresh yes by question with the
     coordinating session copied, flag apt), the final handoff and the scratch cleared (worktrees under build/txn,
     prep, codec, pair, reds, kit; scratch/* branches; build/*.py; the remote clang and fuzz trees).
  - **Consumer asks answered by the maintainer (landed in bec00dab):**
    Aonbharr's shared error table in the kit (`internal` 500, `short_of_majority` 503 with held/needed/members,
    `no_majority` 409, evidence fields on refuse()); HEAD beside GET on the kit's own routes (RFC 9110 9.1); 404 for
    the manifest when no module; Anghammarad's per-request checks inside a handler (Call::has_scope,
    demand_step_up, demand_scope, answering as the route-level checks do). Manannan's groups ask was withdrawn.
  - **Aonbharr's lingering close** (stream.cpp:414 shut_down() closes at once after shutdown_send): placed in 0.17.0;
    the coordinating session told (2026-12-24). Aonbharr's capture (2026-12-24, plain HTTP/1.1 on loopback, 0.15.0):
    a close with the body unread sends FIN, then RST 39 microseconds later; with the body read, FIN alone. HAProxy
    still delivered the 401 in every order forced; the 502 (HTTP/2 from curl with Expect: 100-continue) was not
    made again, so it is seen once and unexplained, not evidence for the design. The reset itself is proved. Its
    log: aonbharr build/scratch/trial-out/force-reset.log. 0.16.0 behaves as 0.15.0 here.
  - **One gathered write per HTTP answer** (Aonbharr's observation, 2026-12-24, not a request): a 401 leaves as nine
    sends and nine packets, one per piece of the head and body. A gathered write would save eight. Seen on plain
    HTTP only. For 0.17.0, beside the lingering close; to be measured first.
  - **Shared access tokens and signing keys** (Hearth's ask; placed in 0.17.0 by the coordinating session, 2026-12-24;
    Lugh and Anghammarad each have their own, Hearth would be the third, so it lives once, here). Pure code, time passed
    in: (1) make and check an at+jwt (EdDSA, ES256; kid names the key's period; alg checked against the key; a bounded
    parser refusing what it does not understand, with a fuzz target); (2) the key ring's rule (which key signs, which
    are accepted, when the next is due; published before it signs, kept until its last token expires); (3) a
    versioned stored form of one key in secure memory, storage the host's. The algorithm behind a port (P0; ML-DSA
    when JOSE settles it; never RSA). The design paper starts from a comparison of Lugh's lugh/tokens/signing_keys.h
    and lugh/client/jose.h with Anghammarad's auth/access_token.cpp; paper to the coordinating session after placement.
  - **For the maintainer after the tag** (build/handoff-notes.txt): the list already there.
- **Only 0.16.0 is worked on (the maintainer, 2026-12-15: "Focus entirely on the next version. No other tasks. Get it
  built and tested.").** Set aside until it is out: the 0.15.x Pi figures owed to the coordinating session, and every
  0.17.0 item.
- **Current order (2026-12-23 21:30Z; Decisions, "0.16.0's remaining order"):** JSON **landed** (fef9044b, record
  17c677a3; gate 2775 of 2775; hosted run 51416002208 green, 15 jobs). (B) the snapshot raise **landed** (d144ae04,
  record 188359c2; gate 2779 of 2779 at 151c39fe; hosted run 51429279978 green, 15 jobs; Kvasir and the coordinating
  session told). Then, in order:
  1. (A) the stamped change **landed** (d57c6e30, record aa1d5be9; gate 2788 of 2788 at 79dd9a8c; Kvasir told the
     scope, the coordinating session the counts; hosted run 51438825633 green, 15 jobs, reported).
  2. The custody clock ceiling mend, `fix/custody-ceiling` (build/ceil/wt-ceil, develop merged, fe740bab, pushed,
     ci.sh check 0): node.cpp NodeCeiling::load() takes the larger of the sealed counter and the plain file;
     dannan-custody ceiling answers the larger; three new tests; clocks guide, man page and changelog. **Red seen**
     (runs19, the mend out: 2 of 17 on the filter failed, the two that need the mend; build/ceil-red.txt; accepted by
     the coordinating session). **Landed** (squash 773ee7d9, record 88d2722b; gate 2791 of 2791 at
     fe740bab, build 0, docs 0; develop pushed to origin and forge; accepted by the coordinating session; Mimir, Dagda
     told). Hosted run 51458190621 on 88d2722b is followed (build/ci-ceil.log): report red at once.
  3. **The gate of four landed, 2026-12-24** (the record is in COMPLETED.md): develop 2ec8359e, gate **2832 of
     2832** on a Pi. **ITS HOSTED RUN 51475544365 IS RED IN THREE JOBS (found 01:43Z to 01:46Z; reported to the
     coordinating session at once; nothing is "done").** FIRST IN THE ORDER OF WORK, before the typed kind and the
     sign-on. Each gets its mechanism sent to the coordinating session, a red seen every time, then its mend, on
     a branch; no reruns. Logs: build/ci-four-clang.log, build/ci-four-tsan.log, build/ci-four-release-arm64.log.
     - **(i) release (arm64): `ClientWaits.StopEndsEveryWaitOnAClockThatNeverMoves`**, net_client_test.cpp:2615:
       `hub.client->stop()` never returned. **MECHANISM FOUND (read, accepted by the coordinating session,
       about 01:58Z): the product.** stop() waits only for `_operations == 0`. A DIAL is the one wait it does
       not expire: it posts `abort()` to the dial's strand and waits for the dial's `complete`; abort() only
       cancels the resolver and closes sockets and leaves no mark, so one that lands where nothing is yet open
       is lost: (1) before the dial's first stage has run; (2) during the name resolution, once Asio's resolver
       thread is past its cancel check (the hosted hang: the test's gate waits for nothing, so stop() starts
       microseconds after the dial); (3) the dial's own TIMEOUT firing during a slow resolution: the bound is
       spent, nothing is closed, and the dial goes on unbounded; a peer that accepts and never handshakes then
       holds the call and a later stop() for ever. **(3) IS IN 0.15.0 and every release since the first client
       step** (the landing only swapped the timer for a TimeWait; read in the diff from the 0.15.0 tag); told.
       **The mend, ruled:** the abort is sticky AND ends the dial at once (the coordinating session's (i)): the
       dial's ending is reachable from abort; abort and the bound complete the call then; every handler of
       every stage checks the mark first and touches nothing of the Client after it, so stop() waits for the
       ending, not for the system resolver. One limit stated in the docs: Asio joins its resolver thread when
       the io context is destroyed. A new optional resolver function in ClientOptions (the name resolver as a
       port; accepted) is the seam the reds need. Reds, each bounded so none can hang a job: stop() before the
       first stage; stop() during the resolve; the bound passing during the resolve; the resolver never
       answering (timed out on time, stop() returns, a late answer touches nothing); the existing test's gate
       made to wait for waits that exist. **The hosted coverage job on b2ef1f51 was red on the existing test
       `ClientWaits.ADialTimesOutOnTheClientsTime` (2847 of 2848; :2527, "the step did not end the dial"),
       accepted by the coordinating session as this fault, no rerun.** Two causes: (a) its gate is dial_hook,
       before the bound is taken, so a step can land first (its comment is untrue); (b) fault (3). **The
       coordinating session's conditions (about 02:20Z):** (a) and (b) each get their own bounded forced red,
       seen red once on the old code and green on the mend, by name; the comment corrected in that commit; the
       witness on the run that lifts the hold is coverage AND release (arm64) green on
       ADialTimesOutOnTheClientsTime and StopEndsEveryWaitOnAClockThatNeverMoves, by name. Passed to the agent.
       **Written, 02:25Z, and the mend read:** `fix/dial-abort-sticky` (build/stopfix/wt-stop), local, not
       compiled: 99f15a95 (seven bounded tests plus a resolver seam in ClientOptions, the two flaky tests made to
       wait for the dial to be accepted), 260f08d0 (the mend: a dial ends at once at its bound or stop(); every
       stage's handler checks `finished` first), 139df604 (docs). (a) alone loses nothing (TimeWait::begin sees the step), so the coverage red was (b);
       test 4, renamed AStepBeforeTheBoundIsTakenStillEndsTheDialWhileItsNameIsResolved, is that order with (b)'s
       loss behind it and is not counted as a second cause (accepted by the coordinating session). Stated gap, in
       the mend's commit and the coverage note: the connect handler's late check (client.cpp:1046), no connect seam
       on loopback; none asked in 0.16.0. **Reds seen, 2026-12-24 (build/dial-red.log, 99f15a95): 56 ran, exactly
       the seven red by name, 49 green; sent to the coordinating session.** **Greens on 260f08d0 (build/dial-green.log):
       the seven green, 55 of 56; ONE RED, an existing test, `Client.ACallHandleCancelsPromotesAndAborts`
       (net_client_test.cpp:1740): the test raced its own cancel against a loopback dial; red by a scratch break making
       that order certain (build/cancel-break.log), mended in the test (d127ae1e), filter 56 of 56.** **THE THREE
       LANDED, 2026-12-24: squash bfc9e659, record 483c4d92, from fix/hosted-reds; gate 2858 of 2858 on a Pi, build 0,
       docs 0. HOSTED RUN 51509941577 on 7519d6ea ENDED GREEN, 15 jobs (build/ci-reds.log); the witnesses by name, all OK, 2858 passed
       in each: tsan on TheNextMoveUpWaitsForTheNodesTime; coverage and release (arm64) on ADialTimesOutOnTheClientsTime and
       StopEndsEveryWaitOnAClockThatNeverMoves; asan (both) on the failed-start test. Sent to the coordinating session; THE HOLD IS
       LIFTED, and the gate of four, the scope rule, the Codec and the failed-start mend are done.** **Mended on the sign-on branch (c8a9954d), lands with it (told to Lir, 2026-12-24):** docs/guide/admin.md named the timing
       keys without units; they are admin.deadline_ms, admin.transfer_ms, admin.stream_idle_ms (60000) and
       admin.stream_total_ms (unset or 0, none), as the kit note and docs/config.md name keys. Lir's ask for a shared
       admin settings reader goes to the maintainer after the tag (build/handoff-notes.txt).
     - **(ii) tsan (x86-64), exit 66: one report in `LevelZero.TheNextMoveUpWaitsForTheNodesTime`. MECHANISM
       (sent to the coordinating session about 01:58Z; its answer on the red is awaited):** a reporting
       artefact by reading, not a race. The only set_exception in production is reach::observe_from's
       State::fail (paths.cpp:343), on the io thread; the worker's get() rethrows and try_punch copies what()
       inside its catch (:1168); the io thread later destroys the aborted handshake handler, the last holder
       of State, and frees the text. The order (read, the worker's decrement in __cxa_end_catch, the io
       thread's decrement to zero, free) is kept by the exception's count inside libstdc++, uninstrumented in
       the hosted build; that part is from knowledge of libstdc++, NOT read here. The sharing is from
       November; only the test reaching it is new. **The mend (ruled, no suppression):** the promise carries
       Established or the failure's text as a value; the worker makes its own runtime_error; all inside
       observe_from; two test places alike (reach_paths_test.cpp:468-483, net_session_test.cpp:128-141).
       **Its red (the coordinating session, about 02:05Z): none is written; the mend goes by construction.**
       No forced tsan test and no ignore-sync annotation; the hosted report is its red, and the witness is
       the hosted tsan job green on that test, REPORTED BY NAME. **Being written by a subagent of this session** on
       `fix/observe-failure-as-value` (build/tsanfix/wt-tsan): **written and read** (d7e7c833, a7bc0972, and
       29325f2d dropping a catch the wait cannot reach), ci.sh check 0; message build/land-observe.txt. **Compiled on a
       Pi, 2026-12-24 (build/pair-red3.log): every ReachPaths* and Session.* test green, the new
       ReachPathsWaits.AnObservationSaysWhyItsHandshakeFailed among them.** It passes on the old paths.cpp too
       (build/pair-owed.log): it pins the reason carried, not its ownership, and its comment says so (cd983eda).
       Its red: a scratch break dropping the reason, 2 of 12 red by name, it and AnObservationEndsOnTheStep
       (build/pair-obs.log); accepted. The ownership's witness stays the hosted tsan job, by name. Built with the sign-on (below) in one claim: scratch tree build/pair/wt-pair (`scratch/tsan-signon`:
       develop, this branch, the sign-on, and a scratch commit putting back the sign-on's stub), on a Pi in the
       remote tree /root/dannan-wt-chain; result build/pair-red.log (filter Admin*:ReachPaths*:Session.*). Then
       revert the scratch commit there and run again for the sign-on's greens.
     - **(iii) clang (x86-64), certain: dannan/net/session.cpp:398**, "declaration shadows a structured binding
       [-Werror,-Wshadow]" (Session::tell_rooms: the lambda's capture is named as the binding it moves from).
       gcc takes it, so no Pi gate sees it; the build stopped at 54 of 321, so more may lie behind. The mend:
       rename the binding; proof: a clang compile on a Pi (`CXX=clang++`, Release, warnings as errors) of every
       .cpp changed since the last green hosted run (88d2722b), which covers every changed header through its
       includers. Branch `fix/clang-shadow` (build/clangfix/wt-clang), 291ff35e, local until it compiles.
       **PROVEN, 02:17Z:** a clang 19 compile on a Pi of the 21 sources changed since 88d2722b, 23 objects,
       build 0, no warning (build/clang-changed.log). Branch pushed (origin and forge); lands as one squash with
       the other two (message build/land-clangshadow.txt).
     - **The gate itself (the coordinating session, 01:51Z): the cause behind the clang red is the gate, not the
       line.** The Pi gate compiles with gcc only. **Owed to the coordinating session: a proposed mend to the
       gate** (a clang compile of the whole tree, no tests, as a step of the gate; the Pis have clang 19), with
       its cost in core-minutes measured once; it places it. The 21-source compile now running gives a first
       figure; the whole-tree figure is measured once in the same remote clang tree after it.
     - **The coordinating session's rulings on the three, 01:51Z:** the order is accepted (hang, tsan, clang); no
       reruns; each mechanism to it before its mend. **The hold is widened: no code to develop until all three
       are mended and a hosted run ends green**; 51484642262 runs on. The hang: "a wait begun after stop() swept
       the waits" is the leading reading until refuted; if it is the test, show the order that proves it. The
       tsan report: the ordering inside libstdc++ must be proven, not suppressed; even if proven, the mend is to
       stop two threads sharing one exception's text (copy what() on the thread that owns it), NOT a
       suppression. The four landings are recorded as landed and NOT done; no waiter is told anything.
  3a. **The admin kit's `<service>:admin` scope rule: landed 2026-12-24**, 0b629cc6 (record 2c93c22c), gate **2835
     of 2835**. Its hosted run 51477915492 was CANCELLED, not red: one pending run a branch, and the Codec's push
     replaced it. **Owed:** its hosted proof is now run 51484642262 (3b). **A test that step-up is still asked of
     a principal holding `<service>:admin` is owed with the sign-on's tests** (promised to Lugh).
  3b. **The Codec chain call: landed 2026-12-24**, one squash 3644f64e (record 054d8583), pushed. Gate once on a
     Pi at 41b4bec3, its first compile: build 0, **2846 of 2846**, docs 0 (build/gate-codec.log). Reds: 9 of 37 on
     the tests commit; the eleventh test by a scratch break, 1 of 38, that test alone (build/codec-eleventh.log).
     The coordinating session, Mimir and Dagda have the commit and counts. **Owed:** run 51482700869 on 054d8583 was cancelled in its turn (the failed-start mend's push replaced it);
     **hosted run 51484642262 on b2ef1f51 holds the scope rule, the Codec and the failed-start mend**: follow it
     to its end (background task, build/ci-unprepare.log, ends "ci rc=N" and a conclusion line), then report
     done for all three to the coordinating session, or red at once, naming the ASan jobs' result on
     `NodeProgram.AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes`. **Run 51484642262 inherits the three reds of item 3 (it is on the same code), so it ends red whatever
     else it shows; read its asan, ubsan, tsan and gcc jobs for the three landings all the same.**
     **HOLD (the coordinating session, 2026-12-24 01:42Z): push no more code to develop until 51484642262
     ends.** Branches, reds and gates on the Pi go on; a push touching only TODO/ or a root .md starts no run
     and cancels none (the workflow's paths-ignore; docs/*.md is NOT ignored). A typed kind or sign-on that
     is gated before the run ends is squashed locally and pushed after it. The hold and what the 0.17.0 round's design owes are under
     Decisions; the note is build/designs/codec-chain.md. Scratch to clear: build/codec/wt-codecred and
     `scratch/codec-eleventh`, `scratch/codec-red`.
  3c. **The kit's password sign-on** (Decisions): design agreed (build/designs/admin-password-sign-on.md, draft 2
     with Tir Admin's rulings and the coordinating session's CORS conditions; it moves into TODO/ on its branch).
     Code may start now: its own branch off develop, every test red first on stepped time, compiled on a Pi before
     any push, red counts to the coordinating session, its own gate. Docs: the admin guide, the changelog, the man
     page for `dannan-admin user`. **Begun, 2026-12-24:** branch `feature/admin-password-sign-on`
     (build/signon/wt-signon), the note at TODO/2026-12-23-admin-password-sign-on.md (f5d42740, pushed). **Written
     and read, 02:16Z:** 8d484188 (the tests on a stub), 853dc0e9 (the code), 635c5984 (the docs), 3e83e0be
     (develop merged; CHANGELOG and upgrading kept both), e056333f and 89b2334c (a test helper named Setup collided
     with GoogleTest's Test::Setup, renamed RouteBed). Local, not pushed. **Reds seen on a Pi (build/pair-red3.log):
     387 ran, 217 red across the twelve sign-on suites, 170 green; accepted by the coordinating session.** Greens: 386 of 387; the one red, AdminSignOn.NoLogLineHoldsAPassword, was the test (no step past the
     per-name back-off, which AUsernameIsCountedWhateverTheAddress and TrackedOfZeroStillCountsAConfiguredUser pin,
     both red on the stub); test-only mend 42c31c76. AdminApi.AnAdminScopeDoesNotStandInForStepUp (Lugh's) seen red
     once by a scratch break (an admin scope skipping step-up), THE ONLY TEST THAT CAUGHT IT: say so in the handoff
     (build/pair-owed.log). **Whole filter green once, no break: 387 of 387 (build/pair-green2.log); accepted.** Develop merged again (092a558a, keep both), the guide's key names (c8a9954d), ci.sh check 0. **LANDED AND DONE, 2026-12-24:** squash
     9aaf3e0a (record a60204ae), gate 3078 of 3078 on a Pi at c8a9954d; hosted run 51517747013 green, 15 jobs; the coordinating
     session, Lir, Louhi, Mimir and Kvasir told. Handoff points: build/handoff-notes.txt. The agent's least-sure compile points and its findings (a
     window of hashing plus waiting guesses before a back-off; buffers the kit cannot wipe; no no-store on the
     Api's own answers on /session; the preflight lists every verb) are in its report; the guide states them. rec.py needs
     a `signon` key. Read for it, so as not to read again: tokens.h and tokens.cpp are the model (TokenStore, tokens_from,
     make_token, the constant-time `same`, reload under a mutex, verify posting to the executor);
     crypto::PasswordHash::verify(Secret, stored) answers a PasswordCheck (matches, differs, unreadable,
     past_limits, failed; `stored` cost read); test/fixtures/crypto_fakes.h has SeededEntropy and
     CountingPasswordHash; Api::open() gives a route with no credential (its Call's principal empty; step-up
     ignored), and `Cache-Control: no-store` is added by the kit only under /api/v1/, /health and /ready, so the
     sign-on adds it itself; Call::read_json already answers 413 past RouteOptions::body_bytes and 400 for any
     Content-Type but application/json; http::Exchange has client(), scheme() and listener() (server.h, lines 94
     to 135) for the address and the plain-listener WARN. The body is read by read_json into strings the kit
     does not wipe: the note allows saying so in the guide as a finding. Still to read: admin_tokens_test.cpp and
     admin_api_test.cpp for the fixture (stepped time, fake exchange), identity/password.h for reading a stored
     form's cost, the dannan-admin tool for `token`, to copy for `user`.
  3d. **Open with other sessions:**
     - **Owed in the next report to the coordinating session (Epona's suggestion, relayed 2026-12-24):** offer
       `dannan::agree::NameBefore` (agree/wire.h) from dannan/contract/ beside names.h, 0.16.0 or 0.17.0. The
       answer: 0.17.0; it is already in an installed header, so a hosted system can use it today by including
       dannan/agree/wire.h; moving it is a convenience and an API change nobody waits on.
     - **Dagda's healed-node sim case: explained (Dagda's diagnostic, 2026-12-24).** Green on 0.15.0 and red on
       aa1d5be9: a node cut off for 5 s and healed had no active peer 10 s later. The reading: since cb4e38d the sim
       transport closes a route silent for dead_after_ms (2000), so a heal is crossed only by a membership pass's
       exchange call, and the exchange under way when the cut fell waits out `exchange_budget` (30000 ms) first.
       Dagda's run (its scratch prints, one sim case, 1 of 1 passed in 30996 ms of test clock, against aa1d5be9):
       node 0 first listed a peer 25143 ms after the heal, both at 25151 ms; the split was at least 5000 ms old at
       the heal, so about 30.1 s and one commit's time from the cut. Not measured: the cut's instant and the pass's
       start, so the 30 s is by arithmetic. Dagda is told no second run is asked; **owed: the figures in the next
       report to the coordinating session**, which may ask for the print. Nothing changes in Dannan for it in
       0.16.0. After the tag: whether a cut exchange should be retried before its whole budget, and whether the
       real client fails the calls in flight on a session its health pass closes (the sim's close_route only
       forgets the route). Dagda's repin branch builds against develop; its whole suite has not run.
     - **Epona's three on Registers::transact (relayed by the coordinating session, 2026-12-24; an answer of
       0.16.0 or 0.17.0 with a reason is owed in the next report; red first for whatever goes in).** Read against
       develop (registers.cpp `Together::told`, agreement.cpp the Txn's `refuse`, `part_done`, `compute`):
       (a) a transaction not committed says which kind only in `why`: refused as made (start(), an unusable
       answer, the record past one value's bound), aborted by another transaction or by a lost first lock (nothing
       written, begin again), or not reached (too few acceptors, the deadline). Registers' Outcome drops
       `refused_part` into the text too. A host mapping these to its own answers must parse text: **a real hole**.
       (b) the new values together past one value's bound is one of those kinds (as made, never). So (a) and (b)
       are one change: a typed mark on TxnOutcome carried into Outcome (an enum of the kinds, `why` kept for a
       person), set at each place the Txn ends. It adds a field to two installed structs, which after the tag
       would wait for 0.17.0. **Recommendation: 0.16.0**, after the Codec, on its own branch, its tests red first
       (one per kind). **Placed in 0.16.0 by the coordinating session (2026-12-24), which tells the
       maintainer.** His rule to this session is that a consumer's ask changes Dannan with his word, so the one
       question is still put to him, with Hearth's mend beside it, at a point where no Pi job waits behind it;
       the branch work goes on meanwhile and only the landing waits for the answer.
       **Written, 2026-12-24 (the subagent's report, about 01:55Z):** branch `feature/txn-ended-kind`
       (build/txn/wt-txnkind, off develop d8c40839), six LOCAL commits, never compiled, not pushed: a1cf45dc (the
       kind's tests, the field unset), adbf61c7 (the code), a1819e7e (the docs), 3024ae0b (the lists' tests, the
       lists empty), f43c71a1 (the code), c5a9fa2e (the docs). `enum class TxnEnded { none, refused, aborted,
       unreached, unknown }`, appended as `ended` to TxnOutcome and Outcome; `unknown` is its own kind, set
       exactly when TxnOutcome::unknown is, documented as never "nothing written". The wire is untouched.
       Its judgment calls, to check against agreement.cpp before the red compile: the two advert refusals at
       start and "no stamp" and a destroyed facade say unreached; a throwing function and the largest stamp floor
       say refused; the catch-all "was not locked: <why>" says unreached (finer would need a typed reason over
       the wire). Guards alone: a majority in `accepted` is certain only with one guarded slot (each check stops
       at its own majority), so the two-slot test asserts a partition of the set, and the docs say so. Seven of
       the new tests pass on the red commits by design (the default is their answer).
       **Next, behind the three reds for Pi time and under the hold for landing:** check the table; one scratch
       tree for both reds, develop plus a1cf45dc and 3024ae0b cherry-picked (no code), so the wide rebuild
       agreement.h forces is paid once: claim a Pi, `REMOTE=wt-ceilred LIMIT=6000 bash progress-run.sh <ip>
       txnkind-red '<filter>' <tree>` from build/; then merge develop, the gate once, push, `land.sh` (rec.py
       needs a `txnkind` key and build/txnkind-red.txt, build/land-txnkind.txt); tell Epona, Kvasir and the
       coordinating session.
       **With it, the acceptors of a committed transaction's decide (Epona's, relayed 2026-12-24 01:10Z; placed
       with the kind by the coordinating session as one struct change and one question to the maintainer):** a
       committed Registers::transact answers `accepted`, `refused` and `silent` empty, because TxnOutcome has no
       lists and the Txn's `decided()` (agreement.cpp 4696) drops the commit round's. Read, not run: the lists are
       at hand there for every transaction that writes, and on the unknown ending. A transaction of guards alone
       has no record and commits in `passed()` on its check rounds, so its lists are kept from `checked()` and
       merged (took every check asked: accepted; refused any: refused; the rest: silent), a rule this session
       chose and the coordinating session accepted (01:17Z), with one sentence more in the contract: the lists
       then span the guarded slots' replica sets and are not one round's. Lists on the other not-committed
       endings are 0.17.0, with a per-part shape (noted by the coordinating session). No sizes in days are given. The subagent was
       sent it as three more commits on the same branch (tests on empty lists, code, docs).
       (c) txn_sweep()'s pacing owned by Dannan as a node setting: **0.17.0** (this session's call, asked for by
       the coordinating session). Reason: a sweep needs the space's serving and, for stepwise transactions, the
       host's resolver, so the pacing belongs on the Registers facade with a time port, which is a new piece of
       contract nobody is blocked on: a host calls txn_sweep() on its own timer today. For 0.16.0 the guide says
       the duty in one place (each member, once after start and then at a period no longer than the
       transactions' lifetime), so Epona and Kvasir do the same; check the guide says it, add it if not.
     - **A host cannot drop what it made in `prepare` when the start then fails (Hearth's reading, 2026-12-24;
       confirmed by reading develop, supervise/node_program.cpp 441 to 498; not run).** The Node is a local of the
       try block: a throw from node.start(), the revocations read or Running's construction destroys it before
       any on_stop step exists, so what prepare built on node.context() and the host holds outlives the Context.
       Hearth saw a clean exit 1 on a taken port, so the fault is by reading. **Ruled 0.16.0 by the coordinating
       session** (it breaks the lifecycle rule in the kit every host uses) unless shown harmless. After the scope
       rule's and the Codec's gates: a forced test (start made to throw after prepare; a prepare-made object whose
       destructor touches the Context), red once under the address sanitizer, then the mend, on its own branch
       with its own gate. The shape leaned to: one step on ProgramSpec, called once when prepare has returned and
       `host` is never called, before the Node is destroyed. Hearth and the coordinating session get the result.
       **Begun:** branch `fix/program-unprepare` (build/prep/wt-unprepare, off develop 1983e338). **The red
       commit is written, 7d995af5 (local, not compiled, not pushed; ci.sh check 0):** steps (1) below as two
       tests, `NodeProgram.AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes` and
       `NodeProgram.UnprepareIsNotCalledOnceTheHostHasRun`. **The mend ea23f90d and its docs bd8c254d
       (settings.md, CHANGELOG, the helper's contract) are written too, local, not compiled; ci.sh check 0.**
       **Red seen 2026-12-24 01:30Z** (build/unprepare-red.log; `scratch/unprepare-red` cee0c164 in
       build/prep/wt-unpred, the tests commit on develop 054d8583; filter `NodeProgram*`, once): **1 of 17
       failed**, the first test: no `probe.unprepared`, and the probe ended by signal 7 (exit 135) on a plain
       release build, so the fault is real and not harmless. Told to the coordinating session and Hearth.
       develop is merged in (066c25f3, local; CHANGELOG both kept; ci.sh check 0). **LANDED 2026-12-24 01:42Z: one squash fb2dabeb (record 52b86521)**, on the maintainer's yes; gate once
       on a Pi at 066c25f3: build 0, **2848 of 2848**, docs 0 (build/gate-unprepare.log); the scratch break red
       1 of 17, the second test alone; upgrading.md's line added after, docs only. **Owed:** the hosted run on
       its tip followed to its end, and the report to the coordinating session and Hearth naming the hosted ASan
       job's green on the first test. Scratch to clear: build/prep/wt-unpred, `scratch/unprepare-red`,
       `scratch/unprepare-break`, build/prep/wt-unprepare. What follows is the working record. **Ran (one
       background task):** the scratch break `scratch/unprepare-break` fdfa5b34 (the guard never disarmed; the second test
       must fail; build/unprepare-break.log, ends "run rc=N"), then the branch's gate at 066c25f3
       (build/gate-unprepare.log, ends "gate rc=N"). Then: add the break's line to build/unprepare-red.txt; push
       the branch; the maintainer's yes; `bash ../land.sh fix/program-unprepare ../land-unprepare.txt unprepare`
       (rec.py has the key). **The address sanitizer run is skipped (the coordinating session, 01:33Z):** the
       failing assertion and the signal-7 death name the fault. Its two conditions: the test asserts on the
       unprepared line and on a clean exit (it does), and when the mend lands the report says, by name, that the
       hosted ASan job ran `NodeProgram.AStartThatFailsAfterPrepareRunsUnprepareBeforeTheNodeGoes` green. Check
       docs/upgrading.md's 0.16.0 list for a line on ProgramSpec's new field.
       The design of the test, read so as not to read again: the suite drives a probe binary
       (dannan/test/program_probe.cpp, built as dannan_program_probe; supervise_node_program_test.cpp's `Probe`
       and `line_with`), stderr to `probe.log` in the test's TempDir. (1) Red commit: `ProgramSpec::unprepare`
       (`std::function<void()>`, after `prepare`) declared with its contract and not called; the probe takes
       `--probe-holds route` (read from argv as probe.signals is, and declared as a setting): prepare adds a
       route "probe/held" with a handler through node.context().routes().add() and keeps a heap object whose
       destructor calls routes().unbind(type) (RoutesNoun::unbind takes the node's handler lock, valid before
       start); `unprepare` drops it and prints `probe.unprepared`; the host's on_stop drops it too. The test
       holds a listening TCP socket on 127.0.0.1 and gives its port as --cluster-listen-port, so start throws:
       it expects `probe.prepared`, then `probe.unprepared`, exit 1, and no "AddressSanitizer" in probe.log. A
       second test: a run that starts and is stopped never prints `probe.unprepared` (red by a scratch break
       that calls it always). (2) The red under the address sanitizer: the probe test alone, once, in an asan
       build on a Pi (`tools/ci.sh asan` configures -DDANNAN_SANITIZE=address into its out dir; run with
       ASAN_OPTIONS=detect_stack_use_after_return=1; the Node is a stack local of run_node_program, so the
       report may be stack-use-after-return or a heap one); keep the report's first lines. (3) The mend in
       node_program.cpp: a guard declared after `node` in the try block, armed when prepare returns, disarmed
       just before `host(running)`, calling spec.unprepare in its destructor with any exception caught and
       said. Docs: node_program.h's contract, the hosting guide where prepare is described, CHANGELOG,
       LLMS.yaml.
     - **Reported to the coordinating session 2026-12-24 00:56Z, and accepted:** Dagda's figures, the answers to Epona's three
       ((a) and (b) 0.16.0 with the maintainer's yes, (c) 0.17.0; the guide's transactions page already states
       the sweep duty, nothing added), NameBefore.
     - Kit candidates Mimir raised, **not placed** (ask before doing): a count of streams per subject and in
       all; a notice to a stream's handler that its client has gone while nothing is pending.
  4. **The fuzz build instruments only the fuzz binaries** (Epona's finding, relayed by the coordinating session
     2026-12-24; confirmed by reading): dannan/fuzz/CMakeLists.txt:33-34 gives -fsanitize=fuzzer,address,undefined
     to `dannan_fuzz_<target>` alone, so the parsers they call carry neither libFuzzer's coverage nor ASan/UBSan
     under DANNAN_BUILD_FUZZING. The Fuzz.* smoke test is unaffected. Mend: with the option on and libFuzzer found,
     every Dannan target gets -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined (the top
     CMakeLists, beside DANNAN_SANITIZE; refused beside thread), the fuzz binaries add -fsanitize=fuzzer at link;
     docs/building.md. Proof on a Pi: one target's cov: before and after over fixed runs, and a planted
     out-of-bounds read in a scratch copy of a parser caught only after. Placed by the coordinating session: 0.16.0,
     after the three mends and a green hosted run. **Written:** `fix/fuzz-instrument` (build/fuzz/wt-fuzz),
     836db78c, local, not compiled; the proof waits on the hold.
  5. Contended-round fairness (after Mimir's profile); Boost 1.93.0 and its matrix; sanitized packages and the full
     matrix once; then the maintainer's yes.
  Each landing goes to the coordinating session with its counts. Detail of each below.
- **catch_up on a store that votes (Mimir's reading, 2026-12-23; confirmed by reading develop):** catch_up_on
  (agreement.cpp) installs what the read committed by its own load and keep, outside the acceptor's queue, right for
  a store that abstains while catching up. On a store that votes, an accept taken between that load and keep is
  written over. The contract says "a store that restarted without its state" and not that it must not be voting.
  Owed: a line in catch_up()'s contract saying so (a docs change, with LLMS's branch); whether Agreement should refuse
  instead goes with the decided-mark answer. Mimir fills its view with Agreement::read instead, and asks two more for
  that answer: (1) what a read of 256 names does when their values pass what a round carries; (2) whether an identity
  change over a name absent at a majority leaves state for it at the acceptors.
- **A sweep stalls at a slot when a replica is away (Kvasir's finding on develop d57c6e30, 2026-12-23): confirmed,
  in 0.16.0 (the maintainer, 2026-12-23, "Yes, in 0.16.0"), written, its red owed.** The fault: `Agreement::Sweeping`
  (agreement.cpp) finished a slot's records, then forgot its cleared names with all that was left of the sweep's one
  deadline; a forget needs every replica, so with one silent it waited the deadline out at the first such slot and
  never loaded the later ones. No wrong answer. **The mend, on `fix/sweep-finishes-first` (1dd9946f, pushed; worktree
  build/sweep/wt-sweep; ci.sh check 0):** twice through: every slot's records finished first, the names forgotten
  afterwards, each forget given `min(left, AgreementTuning::resolve_wait)`; `Swept::left` also counts what a stopped
  sweep had found and not dealt with (the names waiting, the records in hand), and a sweep stopped while forgetting
  says so in `why`. Three tests in agree_transaction_sweep_test.cpp (`Sweep.AReplicaAwayLeavesTheForgettingAndNoLaterSlotsRecord`,
  `Sweep.AForgetHasAStepsTimeAndNotAllTheSweepHasLeft`, `Sweep.WhatItHadFoundWhenItStoppedIsCountedAsLeft`). Docs done:
  CHANGELOG, guide/transactions.md, agreement.h. Built on a Pi at 85ebe9dd after the shadowed name was mended (Resume
  here). **Landed with the gate of four** (5844e910); Kvasir and the coordinating session are told the commit.
  Seen and left alone: a record that cannot be finished (no majority for one of its slots) still takes all the sweep
  has left at its slot, as before; bounding a finish the same way is a question for after 0.16.0.
- **Mimir's Codec chain call: answered to the coordinating session (2026-12-23), the maintainer to be asked.** Read at
  88d2722b: the Codec is `agree::MemoryStore::Codec` and Dagda's DurableStore takes that same type. No wire change;
  existing codecs untouched; the layout grows by one std::function (an ABI change: a minor, never a patch). Small in
  code (the member, about ten lines in MemoryStore::prepared(), tests red first, docs), no change to Agreement seen.
  But AcceptorStore::keep()'s contract ("every delta is checked before any is applied") gains a sentence: a store may
  keep on chain alone, which puts "the delta applies" on the hosted system's codec; a faulty codec then costs a
  committed value nobody holds, bounded by DurableStore stopping its vote. Recommendation, agreed by the coordinating
  session: 0.16.0, the narrow shape. **Asked and answered** (the maintainer: "0.16.0, but design first"); the work is 3b above.
- **Admin kit, questions answered 2026-12-23 (askers and the coordinating session told):** Lir: hosted message types
  are names registered with RouteTable::add, never numbers; the kit had no password sign-on, bearer credentials
  through the Verifier port only (superseded the same day: Decisions, the kit's password sign-on). Mimir: a configured token stays refused on step-up routes. Lugh: it takes develop
  88d2722b for its Verifier adapter; **api.h's Verifier, Verdict and Principal are settled for 0.16.0, and a change to
  that port before the tag goes to the coordinating session first** (it would cost five services). Tir Admin and the
  coordinating session told where the kit stands (the maintainer: "Your Tir Admin plugin should be higher priority";
  Dannan has no plugin, its part is the kit, on develop). Mimir's admin API and plugin ship in Mimir 0.3.0 (the
  maintainer, 2026-12-23, relayed), so its kit questions are on 0.3.0's path. **Owed, once the gate of four runs:** review Mimir's
  build/designs/admin-api.md draft 2 as the kit's owner, and its three questions (stream ceilings per subject and in
  all in ApiOptions or each service's own; the two-certificate admin listener and its config names; what changed in
  the kit since its pin that a host must adopt).
- **Dagda asks `sched::ClassWaits` for one more count (2026-12-23; not for 0.16.0, not blocking; not yet checked
  here):** the waits that ended unadmitted at their own deadline or no-progress window while they were holding back
  the waiters behind them (queued with holding set, nothing ahead holding them back; not a stop or a cancel), with a
  reader beside gave_up() and no_progress(). Operators read it to tell a large waiter that starved and gave way from
  ordinary give-ups. With it Dagda deletes its second copy of the ordered wait (dagda/store/ordered_waits.h; one
  copy, the stack's rule). Dagda offers the simpler definition too (any holding waiter that expired). **Owed, after
  0.16.0's gate:** read ClassWaits::wait() and prove the count cannot be had from what it tells already; then the
  maintainer places it (0.17.0 by my leaning: a new reader is an API addition). Dagda told it is recorded.
  Dagda's report the same day: its feature/dannan-0160 compiles whole against develop aa1d5be9 with no warning, from
  upgrading.md alone; its suite was running.
- **Dagda builds its 0.16.0 repin against develop in a private prefix** (asked 2026-12-23): no installed prefix of
  develop exists on a Pi; told to build from aa1d5be9, and that the timers landing changes API and wire. **Owed:**
  tell Dagda each landing's commit.
- **Detail:**
  1. **The wire version tests, the condition forced:** `fix/wire-tests-forced` (build/wt-sockets, 872f80e0) asks for a congestion control no kernel has, so every
     Linux machine gives the warning, and counts every warning but that one. Its run (`WireVersions.*:Journal.*`) passed, 31 tests (build/carrier-runs2.log). Next: gate, land.
  2. **Timers on the port, with the relayed open (one landing):** `feature/timers-on-port` (build/timers/wt-timers, pushed),
     holding `feature/relayed-open-deadline`, `feature/relay-carrier` and `feature/handshake-on-port`. Its working record,
     every red and run to runs11, is in COMPLETED.md ("Timers on the port and the relayed open, working record").
     - **Done:** every client, path maker and server timer on `contract::TimeWait` over the caller's `TimeSource`; stop()
       ends every wait on a frozen clock (proven: `StopEndsAnAdoptWaitWithTheClientRunning`, red on its break, runs11); the
       room and route signals; the IoC timer rule with its 19-file exception list for 0.17.0.
     - **runs12 (build_d, build/runs12.log):** the race tests 5b271b81 failed alike with and without the cure 557e3422 —
       not the race: in Boost 1.92's epoll reactor a connect's result is read when the descriptor's operation runs, so a
       step taken before the io runs puts the wait's task first and the connect is aborted (the old, right path). The
       cure's green: 209 passed of the wide filter, failing only those two and
       `Health.ALivenessBudgetIsSpentInTheInjectedTime`, whose precondition waited for 20 clock reads only the old polling
       probe made (now waits for the probe's bound to watch the clock, 9441919f). sigred (scratch 8f3cbe67): red on the
       seven signal tests, the room-bound test passed.
     - **The punch's closed-socket race, proven by B (e4e7e8cf):** `PunchOptions::connect_answered`, a tests-only hook run
       on the open's strand as a connect answers, with the answer acted on after whatever the hook queued; the two race
       tests step the clock inside it. Its first run did not build (the hook's field missing from two aggregate inits under
       -Werror, mended b83ca14a). **runs13 (build_d, build/runs13.log): proven.** The break 8bb9c188 (scratch: the waits close
       the socket again) failed both race tests; the green b83ca14a passed 212 of 212 on the wide filter, the Health
       precondition mend included. build_d then went unreachable (memory, the coordinating session thinks): runs14 and
       runs15 there were lost with the node, not results. Their orphaned builds held build_d until killed at 15:39Z; the cause
       (plain ssh, no hangup reaches the remote job) is mended in build/progress-run.sh and build/gate-on.sh: ssh -tt and
       exec timeout over a copied remote script, proven on a Pi both ways. **Rerun on another Pi:** runs14 JSON red, 1 of 7
       failed (`Json.ARefusingParseSaysWhereAnIntegerPast64BitsBegan`), green 7 of 7; runs15 snapshot raise green bf978180,
       91 of 91 on the wide filter; its break a1b5d6e1 failed all 4 `SnapshotRaise.*` tests (build/runs15.log): proven.
     - **Then:** the counts here and in COMPLETED.md; fast-forward
       `feature/relayed-open-deadline`, merge develop, gate, land with build/land-relayed-open.txt and a rec.py key, follow
       the hosted run; report to the coordinating session.
     - **Then, also 0.16.0 (placed by the coordinating session, 2026-12-23), in order:** JSON integers past 64 bits
       (landed, fef9044b); (B) the snapshot raise
       and (A) the stamped change (below, "Asked of this session"), each on its own branch, red first; contended-round
       fairness (under "The list kept since the 0.15.0 tag").
- **Low priority, in the gaps (the maintainer, 2026-12-23, through the coordinating session):** "update common packages
  and dependencies to their latest versions. There are a lot of exploits in the wild right now." Our own stack stays at
  its pins; no build Pi's or live host's or the Mac's system packages. **Done for the actions:** checkout 4.4.0 to
  7.0.1, upload-artifact 4.6.2 to 7.0.2, codecov 5.5.5 to 7.1.1, CodeQL 4.39.6 to 4.39.7, landed on develop as d773d45d
  (the coordinating session approved it; hosted run 51359787737 to follow). GitHub's advisories list nothing against
  any of them, before or after. sha1dc and Unicode CaseFolding 17.0.0 are vendored and have no advisories. OpenSSL,
  yaml-cpp and GoogleTest are Debian trixie's, kept current by apt. **Boost 1.93.0 goes into dannan-boost with Dannan
  0.16.0** (Decisions); before that, a published 1.92.0 advisory in Asio, Beast or JSON goes to the coordinating
  session as a need of its own. The run for d773d45d passed, and the three superseded Dependabot pull requests (1 to 3)
  are closed.
- **Asked of this session, 2026-12-23 (the coordinating session):**
  - **The clock ceiling lost on gaining custody (Mimir, 2026-12-23; confirmed by reading):** node.cpp NodeCeiling::load()
    reads only the sealed counter when counters exist, never the plain file, so a state given custody after running
    without it begins at the wall, and a stamp can repeat. Mend: load() takes the larger of the two, the first raise
    seals it; red test first (custody given with the wall behind the file's ceiling). Recommended for 0.16.0, after (A);
    **Placed in 0.16.0** (the maintainer, 2026-12-23, "Yes, in 0.16.0"), behind (A), before the timers, branch
    `fix/custody-ceiling`. Mimir carries it until its pin has the mend.
    Mimir's case for the tests: a state Mimir already carried (counter equal to the file) starts cleanly.
  - **Epona's five (2026-12-23, relayed by the coordinating session; after the 0.16.0 gate; placement the
    maintainer's):** Epona is a new hosted system on Dannan and Dagda (its design, section 15, in its own repository's
    TODO). For each: does it exist, is it sound, which version. (1) transact() forwarded from a node outside every
    part's replica set, one trade's names across several slots; (2) more than 256 names in one atomic change, or a
    stated way to compose a larger one (see max_txn_parts, 0.17.0); (3) where a hosted system keeps Agreement's part
    durably on each node (its reading: Dagda's DurableStore, 0.9.0; confirm or correct); (4) a streamed HTTP response
    for server-sent events, plus check_openapi (0.17.0); (5) the IoC source check, now copied in four projects, once
    in Dannan's test fixtures: propose a version. Answer from the code.
  - **Mimir's durable-start question (2026-12-23, after the 0.16.0 gate):** can a store know a name's accepted value
    was decided? AcceptorState has no decided mark, so a restarted DurableStore cannot tell a minority's accept from a
    commit. Asked: (1) does anything already say it; (2) is catch_up without recovery_wait sound for a store that lost
    nothing; (3) a durable decided mark (set by the commit notice or a prepare seeing a higher changed_at, given by
    load()) in the batched round's design, and which version. Mimir takes the catch_up shape meanwhile.
  - **Hearth's WebSocket need (2026-12-23, the maintainer's ruling to Hearth; after 0.16.0, placement the maintainer's):**
    RFC 6455 on `http::Server`, the upgrade on an existing route after the router, Origin check and limits; text and
    binary frames, fragmentation, ping/pong, close; a connection port with a fake. Bounds as settings: frame, message,
    idle, upgrade to first message (the token comes first), connections per node. Second law: a bounded send queue,
    past it a close with a status the host sees. Close one or all of a subject's, told when and why each ends. No
    permessage-deflate; one subprotocol of the host's. The frame parser bounded and fuzzed. **Placed in 0.17.0** (the
    maintainer, 2026-12-23, "Both in 0.17.0"); the design after 0.16.0. Open:
    whether Lir has RFC 6455 framing (MQTT over WebSocket); if so it moves down into Dannan once and Lir links it (no
    duplication). Ask Lir after 0.16.0, then answer the coordinating session with the design.
  - **Hearth's question, after 0.16.0's open items (no work asked):** one agreement register's compare-and-set rounds
    a second, and how many registers can be live at once, as of 0.16.0, with what limits each (the per-name round's
    costs, acceptor queues per space, memory per live name), and whether 0.17.0's possible batched round changes it.
    Answer to the coordinating session, from the code and a measurement, not guessed.
  - Kvasir's stamps: answered directly. Commit stamps are Dannan's (txn_begin, lay with raise_stamp 0, commit with `after`),
    a raise below the floor is a silent no-op, a plain change has no stamp. Open: a snapshot read raising the slot's floor
    by an identity change with raise_stamp = S. **Placed in 0.16.0** (Decisions). **Begun:** `feature/snapshot-raise`
    (build/snap/wt-snap, off develop 442dfbfd, pushed), bf978180: four `SnapshotRaise.*` tests in agree_stepwise_test.cpp
    (a laid-intent transaction, register transactions from every node, a lock on the fast path, a raise below the floor),
    the guide, agreement.h's raise_stamp note and CHANGELOG. Read from the code: the acceptor raises the floor on a
    prepare as well as an accept (caspaxos.cpp raise_floors), so they may pass on current code; then the guarantee only
    lacked its words and tests, which the coordinating session is told. Break: a1b5d6e1 in build/snap/wt-snapred
    (scratch, the caller's raise never sent). **build/runs15.sh** runs the green on the floor's neighbours, then the
    break on `SnapshotRaise.*`. **Proven (runs15):** green 91 of 91, the break red on all four; the guarantee held on
    current code and is now documented and tested. Develop merged (d9ff7987, pushed); next its gate and landing.
  - **(A), Kvasir's stamped plain change:** reviewed and sized for the coordinating session (2026-12-23). The prepare-floor
    form is unsound: the fast path has no prepare, and the floor is per slot while promises are per name. Proposed:
    the accept carries the stamp, each acceptor refuses it at or below its slot floor (telling the floor) and raises the
    floor in the same accept, and the proposer retries above it; change_deltas and repeatable refused with a stamp. Reds:
    the fast path against a raise on another name, adoption of a stamped accept (the floor carried), a decider behind the
    floor, retry, both refusals, each seen red once. About a day and a half. Kvasir accepted the conditions. **Placed
    in 0.16.0** (Decisions), built right after (B) on its fixtures. **Begun:** `feature/stamped-change`
    (build/stamp/wt-stamp, off bf978180, local). Plan: `Accept::stamp` (checked; on_accept refuses at floor >= stamp
    and answers the floor with the refusal, else raises it); wire: the accept's trailing part after forget_floor gains a
    form byte (prefix, stamp), and an accept answer may carry the floor with a refusal; the proposer starts at
    max(now, floor told by the prepare + 1) and retries at max(now, floor refused + 1); a `change()` form whose Change is
    handed the stamp, Outcome::stamp; refused with change_deltas and Changed::repeatable. **Adoption, by reading:** an
    adopter of a stamped value accepted at a minority commits it at its own ballot, and the stamp is inside the value, so
    a raise on another name of the slot that reached a majority in between is passed: red whatever the code, unless
    Dannan keeps the stamp as metadata beside changed_at and an adopter restamps. A raise on the same name is ordered
    by that name's Paxos, and Kvasir routes every raise and change of a range through its own name. Write the test
    across names and on the same name, then take it to the coordinating session before mending (its condition).
    **Progress (2026-12-23 15:10Z):** 4eab677c (local), the stub `change_stamped()` (the stamp the clock's, unchecked)
    with six `StampedChange.*` tests, adoption across names and on the same name included; scratch tree
    build/stamp/wt-stampred at it; build/runs16.sh runs it red, queued for a Pi (the lost one still unreachable,
    noted on the board). **Adoption: option 1** (Decisions): a raise orders only changes of its own name.
    **Built (local, wt-stamp):** d4817cbc, `Accept::stamp` checked in on_accept (refused at or below the floor with the
    floor told, else raised to it), two acceptor tests, the wire (a form byte after forget_floor, bit 1 prefix, bit 2
    stamp; an accept answer may tell the floor with a refusal, the old refusal test amended since that rule changed;
    `AgreementWire.AStampedAcceptCarriesItsStampAfterTheFloors`); fa1b7847, the proposer replacing the stub (a stamped
    Attempt constructor and fast form, stamp = max(clock, floor told + 1), the Run stamping again above a refused floor,
    a found earlier accept committed with its own stamp, repeatable and deltas refused, every replica must serve the
    floor). Scope (Decisions, option 1): the header docs of change_stamped and the raise say it; the cross-name test,
    `AdoptedAfterARaiseOfAnotherNameIsNotOrderedByIt`, asserts the adopted change commits at 3,000,000 below another
    name's raise; the same-name test asserts the raise holds the change; CHANGELOG and the transactions guide written.
    **runs16 (stub 4eab677c):** red, 3 of 10 failed (clock behind, fast path, repeatable), as expected. **runs17:** the
    first build failed in one test only (a helper out of scope, a conversion); mended. **runs17b (627f0d71's parent):**
    115 of 116 on the wide filter, the stamped tests green; the one, the floor-refusal wire test, was my amendment's slip
    (a prepare's refusal copied after it was reset), mended in 627f0d71. **runs18 (build/runs18.log): proven.** Green 34 of 34 on
    `StampedChange.*:AgreementStampFloor.*:AgreementWire.*`; scratch breaks in wt-stampred: `scratch/stamp-break-adopt`
    (the base the lowest ballot) failed both adoption tests (condition 3); `-acceptor` (no stamp check) both acceptor
    tests and the fast path; `-wire` (the stamp left off) the wire test and the five stamped tests riding on it.
    Then merge develop, gate, land, tell Kvasir the scope.
  - **max_txn_parts (256):** sized and recommended for 0.17.0: record format 2 behind an advert (0.15 and 0.16 decoders
    refuse more than 256), up to max_slots parts, transact() carrying piece manifests (piece registers, 0.17.0), locks and
    resolves batched, proved at thousands of parts across a transfer and a restart; two to three sessions. Consumers:
    Kvasir across ranges, Mimir's flush and swap above 256 shards; both refuse past 256 meanwhile. **Placed in 0.17.0**
    (Decisions).
  3. **LLMS.yaml rationalised:** `feature/llms-0.16` (build/wt-guards, e0b57277), pushed; its Agreement entry also changed with the prefix mend, now landed. Versions
     only at the version step.
  4. **Develop's hosted CI was green** at 442dfbfd (run 50891208845, 2026-12-21, all 15 jobs). Develop is now d773d45d
     (the actions update); its run 51359787737 passed and was told.
     - **After every push to develop:** follow the hosted run to its end and tell the coordinating session the result. A landing is not finished until its run is green.
  5. The sanitized packages, as they are. The full matrix (ASan, UBSan, TSan) once. Then the maintainer's own yes, asked by dialog, before any version step.
  6. **Landed for 0.16.0** (COMPLETED.md): progress frames, the standing 400, a message too large to send, the whole-bounds hook, the stamp and forget floors, guards
     across several slots, a peer's return told (0928f4e9, gate 2741), Aonbharr's D1, D2, D3, D5 and D7, the forwarded transact, Lir's prefix guard (527fe9b7) and its mend (0b8853ef, gate 2734), the
     clock offset's age (34d8db87), a stopped node's unfinished calls let go (bc7a88c0), Host and the absolute form (ae13e446). **D11 will not land** (`feature/d11-owners`): item 1 replaces it.
  7. A gate runs with `J=1` when one core is claimed: build/gate-on.sh defaults to two jobs.
  8. **0.15.0 has the stamp fault** (run on the tag's own code, 2026-12-15): an overwrite by a node whose clock is behind commits
     below the transaction it overwrites; with `TxnChanged::after` at the first's stamp it commits above, but nothing tells a
     `txn` writer that stamp. Data is right either way. Told to the coordinating session, who takes it to the maintainer
     recommending no 0.15.x patch, a line in 0.15's docs, and the mend in 0.16.0. **The maintainer, 2026-12-15: no patch.** The
     docs line is written (docs/upgrading.md, the 0.15.0 section). No consumer's checked-out tree uses commit stamps or Dannan transactions (all consumers
     and their other worktrees, searched by name; branches not checked out were not). Kvasir's planned commits across ranges will, so they need 0.16.0;
     the coordinating session tells it.
  8. 0.16.0's scope, as the maintainer cut it on 2026-12-15 (Decisions, "0.17.0 opens"): guards across several
     slots with the guard bound and the forget floor; the forwarded data transact with forwarded names(); Lir's prefix
     guard; Aonbharr's D3, D2, D1, D5 and D7. Where a list below says
     otherwise, that decision wins.
- **Dagda needs 12478653 in 0.16.0** (it is in develop): tell it if that changes. Mimir's answer on replica sets is owed when it resumes.
- **Waiting on the maintainer:** nothing that blocks 0.16.0. Tir Admin is paused.
- **Mimir's part count** (over 256 parts in one transaction, for FLUSHALL, FLUSHDB and SWAPDB): the maintainer ruled, Mimir says
  (2026-12-16), that Mimir 0.3.0 refuses them above 256 shards and that Dannan is asked to raise the count in a later release. Nothing in
  0.16.0. After it, ask the maintainer which release, and whether it is worth the advert and the proof at thousands of parts.
  Kvasir is told of 0.16.0 by the coordinating session, not from here.
- **A hosted system's user API on dannan::admin::Api, Epona's question (2026-12-24), answered as a reading,
  nothing proposed:** the kit was meant for the admin API only. Most of it is neutral (the Verifier port, a
  scope a route, the error shape, CORS, deadlines, bounds, lists, streams); Common is a separate class a user
  API need not make; the one real tie is the OpenAPI document the Api always adds under `<service>:read`,
  with the /api/v1/ paths and the `<service>:<what>` scope form. A small form (one added ApiOptions field for
  the document) or a large one (the neutral part under another name) would each be a consumer's ask, put to
  the maintainer after the tag if the coordinating session or Epona wants it. The maintainer ruled the same
  day that the shared sign-in pieces Epona asked for go in a small new library, not in Dannan.
- **A mixed TLS groups list (Louhi's finding, 2026-12-24; 0.16.0, after the kit, by the coordinating session's word):** with "X25519MLKEM768:X25519:P-256"
  (one tuple) OpenSSL 3.5 takes a caller's X25519 share though it can do the hybrid; "X25519MLKEM768/X25519:P-256"
  asks for the hybrid. Dannan's own lists are the hybrid alone (standard.h:33), so no hole in the product; only
  the test fixture classical_tuning() (test/fixtures/tls_tuning.h:36) is mixed. The mend: '/' there, a test, seen
  red first, that a hybrid-capable caller gets the hybrid, a line in the TLS guide for relaxed lists, and the comment
  on TlsAlgorithms::groups (dannan/crypto/suite.h), which says "separated by colons", made to name '/' and why: a
  ':' list is one tuple (Ilmarinen's reading, relayed by the coordinating session). Louhi told.
- **Randomness inside Dannan's free functions (Anghammarad's reading, relayed 2026-12-24; to the maintainer
  after the tag, recommended 0.17.0):** all of Dannan's own draws go through crypto::Entropy; the free
  functions kept for other projects draw directly and the IoC check lists each (ioc_check_test.cpp:143-154):
  random_bytes, aes_gcm_seal's nonce, make_password's salt, NodeId::random(), random_id.h:36,
  secure_memory.cpp:128. aes_gcm_seal_into already takes the caller's nonce (Anghammarad can mend its seal
  now); make_password has no way in. Proposal: additive overloads taking crypto::Entropy& (make_password,
  aes_gcm_seal and its _secure twin, random_bytes), the old forms calling them with SystemEntropy, each
  tested with a fixed fake. New API, so a minor.
- **The unbounded dial gets no 0.15.x patch (the maintainer, by question through the coordinating session,
  2026-12-24: "0.16.0 only (Recommended)").**
- **Deep JSON values, Ilmarinen's ask (2026-12-24), not placed in a release; the coordinating session expects
  0.17.0:** copy, free and compare a `dannan::json::value` without recursing once a level. The value is
  Boost.JSON's own type, whose copy, destructor and operator== recurse, so a value nested deep enough ends the
  process on the stack (Ilmarinen's figures on a Pi, Release, 8 MiB stack: an array copy dies near 58,000
  levels, an object copy near 35,000; comparing two nested objects is the worst, dying near 13,700). Dannan's own parse is not exposed as far as is known (Boost's default
  nesting limit; NOT checked here). Ilmarinen does not wait: it refuses a value past a set depth. A
  consumer's ask (Decisions: checked, a real hole proven, the maintainer asked first): to check when 0.16.0 is
  out, whether anything of Dannan's can build such a value, and whether helpers beside the type or a type of
  Dannan's own is the mend; then the maintainer is asked. Nothing is done for it in 0.16.0.
- **A port that makes threads, Dagda's ask (2026-12-16), not placed in a release:** it starts a named thread with a body taking a
  `std::stop_token`, and its handle asks it to stop and joins it; the adapter is `std::jthread`. The gap is real here too:
  ioc_check_test.cpp carries eleven files as thread debt. Nothing in 0.16.0 and Dagda 0.9.0 does not wait on it. After 0.16.0, ask the
  maintainer which release. Its second part, waits a simulated world can step, is open: nothing is to be built for it without a design.
- **Large objects, not Dannan's work:** the maintainer ruled on Mimir's proposal on 2026-12-15
  (../mimir/build/designs/large-objects-proposal.md): one chosen node deletes, the upload's lifecycle lives in Dagda, a fresh
  period after a whole-cluster stop, extents in the first version. No go-ahead to build, and nothing new is asked of Dannan.
  It does lean on the forwarded transact (0.16.0, landed) where lease and key are in slots no one node serves. Mimir 0.3.0
  now waits for large objects (the maintainer, as Mimir says, 2026-12-16), so for the forwarded transact: tell Mimir if it leaves 0.16.0.
- **0.16.0 heads the maintainer's main focus (2026-12-20, relayed):** mail for athenasip.org on the cluster with Anghammarad. The path is
  0.16.0, then Dagda 0.9.0 (built on 0.16.0, the maintainer's ruling), then Anghammarad's store, which rests on `Registers::apply` forwarding a
  compare-and-set (on develop since d628fb34). Owed to the coordinating session: an early note once the surface is settled (the separator and
  `read_prefix()`, and any Store method the page mend adds), so dagda-ee can repin; and anything that differs from Anghammarad's asks, when they come.
- **Who waits on the 0.16.0 tag (asked 2026-12-15; the coordinating session, 2026-12-20: Mimir, Manannan 0.6.0, Ath, Aonbharr, Ilmarinen 0.2.0 and Dagda 0.9.0):** Mimir 0.3.0 (Mimir, 2026-12-20: it ships on Dagda 0.9.0, which builds on 0.16.0; large values move to
  Mimir 0.4.0 and need the forwarded transact, as does a multi-slot EXEC over differing replica sets); Anghammarad's store, through a Dagda built on 0.16; Aonbharr 0.2.0 (also on Dagda 0.9.0).
  Dagda, Ilmarinen, Manannan and a private project hold no release for it; Manannan 0.6.0 ships on 0.15.0 (confirmed by the
  coordinating session). Mimir will say whether its batching needs the count of drops.
- **Before the 0.16.0 tag** (the coordinating session, 2026-12-16): develop's hosted CI green; the full matrix (ASan, UBSan, TSan) once, as
  it is a minor; LLMS.yaml brought up to date and rationalised; dannan-boost moved to Boost 1.93.0 (Decisions) and
  the matrix run on it; then **the maintainer's own fresh yes**, asked by us with a copy to the
  coordinating session. No tag, version step, staging or announcement before it.
- **Build cluster:** claim per step; queue with `claim-board wait`. The FIFO gate's tree and the progress tree each keep an
  incremental build (build dir build/ci/release). The maintainer switches the machines off at times (2026-12-16): a gate cut off is run again, not a fault.
- **Parked: the adverts** (Decisions, 2026-12-14, the advert defaults), on `feature/advert-bytes`, code and tests
  written; red seen 2026-12-14 (the six new or changed tests fail on the old code). Next: green, suite, land. Found:
  `RecordLimits` (membership/node_record.h:56) holds `max_adverts` 64 and `max_advert_value` 1 KiB, checked by the decoder
  (node_record.cpp:91-98) and `Membership::set_advert` (membership.cpp:195-208); set only through `NodeConfig::roster_limits`,
  no config key and no doc names them. Plan: one `max_advert_bytes` (1 MiB, keys and values summed) replacing both, the
  count bounded by the u16 alone; `prepared()` (node.cpp:628) refuses it above `roster_limits.max_bytes`, beside the
  must_hold checks; Fanout's interest coarsening at 1 KiB (net/fanout.h:92, `encode_interest`) becomes a setting matching
  (iv). Tests first, from the ruling: a record of 65 adverts and one of a 1 KiB+1 value decode and set; the sum past the
  bound refused at both; the startup refusal names both settings.
- **With Anghammarad (the mail server on Dannan and Dagda) as the user:** SNI certificate choice on the
  listener (one node serving several mail domains on SMTP, IMAP, POP3 and HTTPS), and DNSSEC validation in the
  resolver, for DANE on outbound SMTP. Each gets a design note when reached; its design is
  `../anghammarad/TODO/2026-12-14-design.md`, sections 2, 3, 10. Its third ask, 0.16.0 released, is already planned;
  its store step also needs a Dagda on 0.16, after Dagda 0.9.0.
- **After 0.16.0, in order:** the adverts (`max_advert_bytes`, as the coordinating session settled under Decisions, 2026-12-14:
  1 MiB replacing `max_adverts` and `max_advert_value`, keys 256 B, Fanout's interest bound a matching setting); capacity's rest, (iii) digest
  names, then (ii), (iv); the 0.16.0 guide's TimeSource lesson; Mimir's "bring a ready store current" (planned for 0.16.0; nothing waits on
  it; today Mimir pages catch_up per slot after a restart); the forge's eight branches GitHub lacks (feature/audit-batch2,
  -config, -membership, -supervise, feature/buffer-pool, feature/zlib, pin-c536e4a, verify/0.11.0-batch), removed once their
  content is shown in develop; the forced tests and named orders; LLMS.yaml before any release.
- **Waiting:**
  - Tir Admin ruled both (2026-12-23, in its docs/admin-api.md working tree, uncommitted until its gate):
    (1) **`<service>:admin` includes every other scope of that service**: a route needing `<service>:read` or any
    `<service>:<area>.read` or `.write` takes a credential holding that scope or `<service>:admin`; no other scope
    includes another; whoami still answers the scopes as granted. **This changes the kit before 0.16.0** (the exact
    match at dannan/admin/api.cpp about line 756, the kit's own routes included): written on
    `fix/admin-scope-includes` (Resume here, item 3), reds to run; tell the coordinating session and Lugh before
    it lands (it is not the Verifier port, but it is dannan/admin). (2) `internal` (500) is in the error table; the kit keeps answering it. (3) A node's token stays
    refused at a step-up route; which routes ask for step-up, and what, must be settable by the service's operator.
    Read so far: step-up is per route in the service's own RouteOptions (acr_values, max_age), so a service feeds
    it from its settings; the kit's own routes (Common, DannanRoutes) name neither acr_values nor max_age
    (checked on 88d2722b). Tir Admin answered so (2026-12-23), with rulings 1 and 2 acknowledged. The console sends plain bearer tokens, no DPoP: the Verifier port needs no request passed to it.
  - The maintainer: D12.
  - Mimir: its per-try deadline grows with the value's size (Mimir's own change).
  - No 0.16.0 tag, bump or staging without the coordinating session's fresh yes; a version only for new function or a need.
- **Capacity's rest** is 0.17.0's, less (i), which is dropped (Decisions, 2026-12-15): (ii) bounds as settings, (iii) names over
  the name bound mapped to a digest name with the full name kept, (iv) Fanout's bounds as settings. Its full design is in git.

**Standing order, every release (the maintainer, 2026-12-10, relayed by the coordinating session):
"Before any release, LLMS.yaml MUST be updated and rationalised."** No tag, patch releases included,
until it is done: read whole against this release's code, documents and packages; corrected, added to,
cut; every path and link resolving; validated, committed, and said in the release report. No gate is
rerun for it. It names another project only when that project's repository is public. Detail: "Before
every release" in `../private-project/build/llms-yaml-order.md`.

**Standing order, branches (the maintainer, 2026-12-10, relayed by the coordinating session):** every
commit on GitHub is also on the forge, and a completely merged branch is removed from both servers; part
of every merge. A squash-merged one goes too, after a check that its work is in develop by content (the
maintainer's ruling, the same day). Both clean-outs are in COMPLETED.md.

**The cluster (the maintainer, 2026-12-07, relayed by the coordinating session):** priority is
Dannan, Ilmarinen, Dagda, Manannan; a private project keeps 1 core per node. Every step runs at -j2, or
waits in the queue. Sync to a Pi with `rsync -rlpc` (not `-a`), or ninja may rebuild nothing.

**Kept from 0.15.0's work:** `fix/recover-every-name` (from the 0.14.1 tag, `build/wt-0142`) is held, with no version, and becomes a
release only if Mimir needs a change here. Known limits, documented: a machine suspended clock and all can still count a stale promise;
two moves out of one set that each hold one acceptor block each other.

**The list kept since the 0.15.0 tag.** Most of it is 0.17.0's (Decisions, "0.17.0 opens"); D11 is withdrawn (64-bit types by name replace it) and the clock offset's age has landed.
- To decide: a clock that counts a suspend (CLOCK_BOOTTIME), given to the agreement alone, as Asio's timers read the steady clock; and
  Mimir's count of drops for `AppliedWindow`, on its condition that the count never starts over. **Mimir waits on it (2026-12-22):**
  until it comes, Mimir keeps its own record of applied operations (interim forget_finished) and does not adopt the window, which
  can answer unknown for a first try issued in a dropped span. Kept in 0.17.0; tell Mimir if it moves.
- **A finished register change lives to its deadline (Mimir, 2026-12-22, report only, not yet proved here):** under
  contention a `Registers::change` call that has answered keeps its fn and done until its deadline (Mimir's sim: 11,042
  answered proposals alive after 2 s of 64 closed-loop writes of one key; none after 30 s idle; a sequential writer frees
  each at once). Candidates Mimir names: `Run::arm_watch()`'s watchdog (captures `shared_from_this`, never cancelled) and
  the `pause_on` timers in `Registers::Call`. The cure is a cancellable watch, or releasing fn and done on finish; prove
  which holds it with a red first. Mimir no longer depends on it (it marks an id finished on a final outcome). Its second
  observation, also unproved: in contended rounds one node won about 11,000 writes to the others' 21 each in 2 s; is
  there any fairness? Both after 0.16.0 lands; Mimir was told. **Fairness, Mimir's follow-up (2026-12-22, read in
  agreement.cpp and caspaxos.cpp, not proved here):** with 64 closed-loop writers of one key over 3 nodes for 10 s, 20,000
  commit and exactly 42 are refused ("a higher ballot is promised"): every client of nodes 1 and 2, none of node 0's. The
  mechanism it reads: each plain accept of node 0 carries `reserve = next_ballot(0)`, so the acceptor promises it; node 1's
  refused prepare retries after 1 to 2^attempts ms at `counter+1`, by when node 0 has committed and reserved `counter+1`
  itself, and at one counter the larger node id wins. Remedies it offers: a refused proposer jumps further than one
  counter, or a reservation is not renewed (or yields) once the acceptor has refused another node's prepare since granting
  it. Mimir disables `DISABLED_OneKeyTakesThousandsOfWritesASecondSimulated` until a Dannan release carries a fix and asks
  which. **Placed in 0.16.0 (the coordinating session, 2026-12-23):** the maintainer's rule of 2026-12-13 puts planned
  work in the next minor; it breaks "every command works whichever node a client talks to", and Mimir carries a disabled
  test; it is not on the explicit 0.17.0 list. The held closures stay recorded, nobody waiting. Plan: its own branch
  after the timers land; a sim red first (3 nodes, closed-loop writers of one key, every node's clients must commit);
  remedy recommended: an acceptor that has refused another node's prepare since granting a reservation does not renew
  it, so the refused proposer's retry at counter+1 is not pre-empted; the alternative, a refused proposer jumping
  further, is kept if the red shows the first is not enough. Tell Mimir the release when it lands.
- **JSON integers past 64 bits (Ilmarinen, through the coordinating session, 2026-12-23):** dannan/json holds an
  integer as 64 bits, then as a double, so `ilm --jq` loses precision where gojq keeps it. Capability parity makes it
  Dannan's. Nobody waits (the forge's API emits nothing past 64 bits). Placed in 0.16.0 by the same rule, then
  **found material (2026-12-23):** the API is Boost.JSON's own `value`, which has no kind for an integer past 64 bits and
  nowhere to keep a number's text; parity with gojq (exact big integers through arithmetic) means a value type of
  Dannan's own. **Ruled (the maintainer, 2026-12-23, "Refuse now, exact in 0.17"):** in 0.16.0 `json::ParseOptions`
  with `refuse_wide_integers` (default off) refuses such an integer and says at which byte it began; exact big integers,
  with a value type of Dannan's own, in 0.17.0. Begun on `feature/json-refuse-wide`.
- `Agreement::Repair` pages one replica: a page that lacks a name costs a notice, never a commit.
- **`http::check_openapi(document, router, prefix)` and a documented read-only route table.** Two
  reports: each route under the prefix missing from `paths`, and each documented path and method
  with no route. `{name}` segments compare by position; a `{name...}` tail is one segment; no
  servers prefix; GET does not imply HEAD. Ilmarinen's item 10 test waits for it.
- **D11 constants**, if ready: Aonbharr's `MemoryOwner` range (beside Dagda's 257-271 and
  Ilmarinen's from 272) and its block of message types from 512, in the registry header.
- **A clock offset has an age** (Lugh, through the coordinating session, 2026-12-11; by reading, not reproduced). `judge_clock()` counts a
  silent member by its last offset, measured with this node's clock as it then was, so a mended clock stays out of bounds until enough peers
  return, and a host that writes alone cannot stamp. Nothing calls `ClockOffsets::forget`. Wanted: the red test first; samples that expire or
  go when a peer is no longer active; the age readable by a host, as Lugh must refuse to sign on a wrong clock.
- **`http::Client` takes `localhost` and literal addresses** (the coordinating session, 2026-12-11; Louhi needs it). The hosts file was to wait until a
  second project asked; Ilmarinen did on 2026-12-16, for its command line on people's own machines, where git finds a name the resolver does not.
  Proposed with this item, read through a port, and for the maintainer to confirm.
- **`sim::Disk`: a failed sync whose bytes stay readable** (Dagda, 2026-12-11; proposed, to confirm). Linux may mark the pages clean: reads
  return them, the next sync succeeds and writes nothing, a power cut loses them. The fixture only drops them or keeps them dirty. The rule: a
  later sync keeps only what was written again, by byte range. Dagda wraps its own until then.
  - By reading, Dannan's files are not exposed: `durable_file.cpp` renames a temporary only once its sync succeeded, and nothing durable is
    an appended log opened again. Not settled: a directory's sync that fails after the rename, as a restart in the same boot then reads a
    name that may not be durable. The clock is not exposed, as a restart issues no stamp before it has written a new ceiling; the sealed
    counters' `read()` is open. To be tested with the mode; proven to lose data
    before the tag, it is 0.15.0's.
- Lir: DTLS and UDP for `dannan::listen` stay unscheduled until a consumer needs them; the
  helper's retire command (`lir-node --retire` carries it until then).

- **Agreement: different slots of one space served at once** (Dagda, 2026-12-10; for Kvasir and Ath;
  proposed, the maintainer to confirm). Read, not measured: `Space::next` runs one request at a
  time, so a space has one keep in flight and a durable store cannot share a sync.
  - Shape: offered only to a store that says it allows it, off by default; order kept within a slot.
    A virtual on `AcceptorStore` changes the ABI, hence a minor.
  - Each request touches one slot, so none found needs the space quiet. A store must raise its floor,
    never assign it; `MemoryStore::keep` assigns, so it changes before it may opt in.
  - Today's way round: keys split over several served spaces whose stores share one log.
- **Fanout: dropping many subscriptions costs the square of their number** (Lir, 2026-12-10; proposed, the maintainer to confirm).
  Measured by Lir on 0.14.1: 10,000 subscriptions on one channel take more than 45 s to drop, with every io thread in
  `Fanout::unsubscribe`. Confirmed by reading: each subscribe and unsubscribe copies, sorts and encodes every prefix left on the channel,
  under `_advertising` (`Fanout::readvertise`). Proposed: one advert for a burst of changes, so no caller changes; what a returned
  `subscribe()` promises about the advert is to be kept. A test that counts the adverts first.

**Who waits on what**
- **Lugh**: pins the 0.15.0 tag; its step-3 need is the TLS group list.
- **Lir**: atomic commit (0.15.0), then the prefix guard and the fanout item (0.16.0; it builds nothing until they ship); the
  helper's retire command and DTLS/UDP after them.
- **Mimir**: atomic commit and node admission (0.15.0); the Registers slot function (0.16.0);
  repins at 0.15.0 as a whole-cluster restart.
- **Macha**: starts its PQC step 4 from the 0.15.0 tag.
- **Dagda**:
  - its 0.9.0 takes the clock removal (05d2a0f) and the Ports commit (6d8b2ca), after its 0.8.3;
    its gate waits on the 0.15.0 tag;
  - its v2 store-key pin comes with its v20 migration.
- **Ilmarinen**: U1 in 0.15.0; check_openapi in 0.17.0.
- **Manannan**: moves `dnssec.nsec3` onto `crypto::Relaxation` (on 54be95c).
- **Aonbharr**:
  - D11 in 0.16.0;
  - after 0.15.0, the D-list below. Its `rfc9110_cases.h` are the acceptance cases for D1 to D3.

**Owed to others**
- **Lir**: a review of slow peers.
- **Louhi and Kvasir**: they must be told that decoding has been lenient by default since 0.13.0.
  - A token must pass `encoding::Strictness::canonical`.
  - A caller that relied on a malformed percent escape throwing passes
    `MalformedEscape::refuse`.
  - The coordinating session relays this when they are next up.
- **Macha**: D1's design note, after 0.15.0.

**Waiting on the maintainer**
- **0.16.0's two agreement items** above, Aonbharr's Host and absolute-form work, and `sim::Disk`'s new mode: confirm.
- **The open defect:** a retiring session can close "peer closed" instead of "retired".
  - Once both ends have retired, our read can take the EOF before our write's completion settles
    us as retired.
  - The likely fix: an EOF after both ends have retired closes "retired".
  - It needs a deterministic test of two handlers ordered on one strand, and the maintainer's word.
- **Held until the maintainer says:**
  - anything on node-one or node-two, the cutover included;
  - the Pi baselines;
  - the real IGD run;
  - the AthenaSIP port (step 11);
  - cloud spend for a chaos cluster;
  - Dannan's RetainedMemoryLedger beside Dagda's arbiter and IoReserve.

**Seen once each, not since:**
- LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound (CI run 43900791401);
- ChildProcess.ChildrenStartOnManyThreadsAtOnce, a TSan hang (CI run 44116803795).

**Told by or owed to other sessions**
- The coordinating session: the readiness answer's design, then word of a green head.
- Mimir: **an answer on values of 512 MiB**, the maintainer's word being that Mimir takes what Redis takes. `max_value` is 256 MiB,
  compiled in (agree/wire.h); a session's `max_message_bytes` is 128 MiB and its outbound bound 120 MiB, the node's to set; an accept
  goes whole, a fetch in 1 MiB pieces; a space serves one request at a time. So settings alone cannot do it. On 0.14.1, 8 MiB commits
  in 0.6 s on loopback and 64 to 512 MiB fail at its deadline, cause unknown. Large values are to go into
  Dagda in pieces, so the run with a longer `agree.first_round` is not needed (Mimir, 2026-12-11).
- Dagda, Kvasir and Mimir were told on 2026-12-11 of `set_version` (given once, durably: corrected the same day), `replaces`, `txn_sweep()` and
  `out_of_bounds()`. Dagda writes each slot's `served` version down at its first open on 0.15.0, and reads a state without one as having it. Mimir was told
  to ask `Nodes::clock_in_bounds()` where it issues no stamp. Others with an `HlcClock` or a store of their own hear of these, and `move_hold`, at the tag.

## 0.16.0: founding without a founder

(Stack plan item 4, `2026-11-20-stack-plan.md:78`. The maintainer's ruling, relayed 2026-12-14: in 0.16.0, after order 114's follow-ups and
before the admin kit, because Manannan's three production nodes are one running cluster with no genesis set, two of them are never
restarted at once, and adoption from the roster is their only way to agreement without a split.)

**Requirements.** One explicit founding act, on any node, writes a genesis record. A cluster already running with no genesis set is founded
live: every other node adopts the record from the roster while it runs, with no restart and no window in which peers refuse each other. A
rolling upgrade from 0.15 nodes, which do not know the record, to 0.16 nodes does not split the roster. A differing second founding is
refused loudly, with a Status line naming the other record. Nothing chooses a node by its id, and nothing founds on its own: two nodes
starting together would found two clusters.

**Design.**
- The record: the slot count, the genesis set (the active roster at the act by default, or a set the caller names), the founding node and
  a random 16-byte founding id. It is kept in the node's state, so a restart holds it, and a configured `agreement_genesis` that differs
  from it is refused at startup.
- The act is itself a decision, since before founding there is no agreement to settle a race: a single-decree Paxos on one founding
  register that every node holds as an acceptor from its first start, its promise and accepted record kept durable. The ballot is a
  counter and the founder's founding id (random, so nothing chooses by node id).
  - The quorum is not a majority of the record's set: two founders with different roster views ({1,2,3,4,5} and {4,5,6}) could then be
    accepted by disjoint majorities ({1,2,3} and {5,6}) inside one connected cluster (the coordinating session's case), and a majority of
    the union learned in phase 1 fails too once views grow between two attempts ({1,2} of {1,2,3}, later {3,4,5} of {1,...,5}).
  - So the founder's view V is its active roster at the act, carried in the prepare, and both phases need every node of V. An acceptor
    refuses a prepare or accept whose V lacks a node it counts active, and answers phase 1 with any record it has accepted; the founder
    then proposes the record at the highest ballot it heard, not its own.
  - Why two records are never chosen in one cluster: say R was chosen at ballot b, accepted by every node of V. A later ballot b' > b by
    another founder needs a promise from every node of V'. If some x is in both, x promised b' after accepting R (had it promised first it
    would have refused b's accept), so it reported R, and by the usual induction over ballots every proposal from b' on is R. If V and V'
    share no node, then by the refusal rule each node of V counts no node of V' active and the reverse: two rosters with nothing in
    common, which is a partition, so two clusters. At the merge the handshake refuses them with Status lines, as for clusters founded
    apart.
  - Two foundings that both succeed mean a split in failure detection (flapping, say), not only a network partition. The Status line
    at the merge says plainly that two foundings happened, names both records, and says what the operator does; the 0.16.0 guide gets
    one sentence on recovery (keep one cluster's record, stop the other side's nodes, clear their adopted record, restart them to
    adopt). Clearing a record discards every value agreed under it (its slots' state goes with the table it was agreed in), so the
    Status line and the guide say so in those words and tell the operator to carry the values across first: read them out of the side
    to be cleared and write them into the kept cluster. Nothing agreed is lost without the operator being told.
  - The cost is liveness only: the act needs every node it counts active to answer. A node that is down leaves the active roster within
    the failure detector's time and the act is tried again; it adopts when it rejoins (test 7).
  - Two founders at the same moment therefore leave exactly one record. The loser learns it from its phase 1 answers or its accept's
    refusals, adopts it like any node, and its call ends with a Status line naming the record and its founder, never a second cluster.
- A cluster of one: the record holds the slot count, the set {the founder}, the founder and the founding id; the founder alone is the
  majority. Later nodes adopt it, and agreement moves the slots onto placement's sets as it does today.
- The advert, `dannan.genesis`, has a fixed size: the slot count, the founding id, the founder and a SHA-256 of the record, about 90 bytes.
  So it never meets a record bound, 0.15's 1 KiB `max_advert_value` (node_record.cpp:96) included. The whole record is fetched by an agree
  request from any node that holds it and checked against the digest.
- The table advert and the handshake check (node.cpp:756-762) stay as they are, over the configured slots and genesis, so founding never
  changes what admits a peer, and a founded node and one that has not adopted yet keep each other. The admission check refuses only two
  peers whose `dannan.genesis` adverts both exist and differ (two clusters founded apart).
- Adoption: a node with no configured genesis that sees a `dannan.genesis` advert on an active peer fetches the record from any node
  advertising it (the founder is never needed: a node down at the act, or one joining after the founder retired, fetches from any holder), checks it, stores
  it, and starts agreement over it; its agreement table is then the fingerprint over the adopted record. An agreement request whose table
  is a record this node has not adopted yet makes it fetch and adopt from the asker before answering, so the gap is one fetch, never a
  refusal of the peer.
- What a 0.15 peer does with the advert: it keeps it as an unknown key, relays it in the record unchanged, and never acts on it. Its
  handshake check reads only the table advert, which founding leaves alone, so it keeps every 0.16 peer and they keep it. It takes no
  part in agreement until it is upgraded, as today, and on its first start as 0.16 it adopts from the roster. A rolling upgrade, one node
  at a time, therefore never splits the roster.

**Forced tests (red first).**
1. Live founding, Manannan's exact case: three sim nodes running as one cluster with no genesis set, the roster as the set; the act on one; the other two adopt with no restart; across the whole run
   no handshake is refused and no peer leaves the active roster; a value then commits through each node.
2. Rolling upgrade: a peer that publishes no `dannan.genesis` and cannot answer the fetch (a 0.15 node's shape) stays active on both sides
   throughout; a record carrying the advert decodes under 0.15's RecordLimits defaults; the 0.15-shaped node, restarted as 0.16, adopts.
3. A second founding with another record is refused on the node, and two nodes founded apart refuse each other at the handshake, each
   with its Status line.
4. Restart keeps the adopted record; a configured genesis that differs from it is refused at startup.
5. A fetched record whose digest differs from the advert is refused, and the next holder asked.
6. Two founders at the same moment, forced by holding the sim's messages (both prepares delivered, then both accepts), not looped:
   exactly one record is chosen, every node adopts it, and the loser's call ends with the Status line naming the winner's record.
7. A node down during the act adopts when it rejoins; a node joining after the founder has retired adopts from another holder.
8. A cluster of one: the founder alone founds, and a second node joining later adopts.
9. Overlapping views, forced: founders with views {1,...,5} and {4,5,6} (6 just joined, its record not yet at 1 to 3), messages held so
   that {1,2,3} and {5,6} would each be a majority of their sets; exactly one record is chosen. Also the growing case: a founder's
   attempt accepted at 1 and 2 of {1,2,3}, then 4 and 5 joining and a second founder asking {1,...,5}: one record.
10. A node in the founder's view that stops answering blocks the act until the roster drops it, and the act reports what it waits
    for, naming the node and since when (in its Status line and its log), never hanging silently; the act then succeeds and the node
    adopts on rejoining.

**Build shape (2026-12-14, sent to the coordinating session; going ahead unless it objects).**
- `dannan/agree/founding.h`: `FoundingId = identity::RandomId<FoundingTag>`; `Genesis{slots, set (sorted), founder, id}` with
  `encode_genesis`/`decode_genesis`, `genesis_digest` (identity::Sha256Hasher, as agreement.cpp:50), `table_fingerprint(Genesis)` over
  the whole record (wire.cpp:626's FNV, the id included); `GenesisAdvert{slots, id, founder, digest}`, 69 bytes with a version byte,
  under key `dannan.genesis`; `FoundingBallot{counter, id}`; `FoundingState{promised, accepted (ballot, record), adopted}` kept by a
  `FoundingStore` port (file adapter: `<state>/agreement/genesis` by `durable_replace_file` and `read_whole`; a memory fake).
- `agree::Founding`, owned by the node, reached as `context().founding()` (a new Context virtual; Node is the only implementation).
  Ports: executor, self, slots, configured genesis (a configured node takes no part: found() and the acceptor refuse, saying so),
  `Agreement::Call`, the active roster, publish and adverts, a fresh FoundingId (the sim's
  `fresh_id`), `adopted(Genesis)` into the Agreement, the store, time, schedule, logger. Operations: `found(set, deadline,
  executor, done(Founded))`, empty set = the active roster; `record()`; `serve(from, request, answer)`; `heard()` on an advert
  change, which adopts; `fetch_from(from, then)`; `admit(peer advert)` for the handshake; `start()` and `stop()`.
  `Founded{founded, record, chosen_here, why, waiting}`.
- The protocol: ballot (counter, the proposed record's id). Prepare and accept carry V, the founder's active roster. An acceptor
  answers a prepare with its adopted record if it has one; refuses a V lacking itself or a node it counts active; refuses a lower
  ballot than its promise; else keeps the promise and answers with any accepted record. The founder needs every node of V in
  both phases, proposes the highest-ballot accepted record it heard or its own, and on success keeps it as adopted, publishes the
  advert and adopts into the Agreement. A refusal for a stale V refreshes V from the roster; a higher ballot retries above it,
  backed off; silence reports, in the log and in `why`, the nodes it waits on and for how long. An error answer (an older build)
  is named as such. The act ends at its deadline.
- Agreement: `adopt(Genesis)` is the one change from no genesis to the record. Genesis and the fingerprint become a snapshot
  under a mutex (slots stay constant: the handshake's table advert already refuses a peer with another slot count). `table()`
  returns by value, an ABI change. A trailing constructor hook `Unknown(from, table, then)`: a node with no genesis, served a
  request whose table is not its own, asks the node to fetch from the asker and adopt, then serves the request again.
- Node: message types `found_prepare` 31, `found_accept` 32, `found_fetch` 33, replies 118 to 120, control lane, served deferred
  beside the agree types (node.cpp:1295). The admit hook (node.cpp:759) also refuses a peer whose `dannan.genesis` advert and this
  node's both exist and differ, naming both records. At startup, a kept record and a configured `agreement_genesis` that differs
  are refused (std::invalid_argument naming the record).

**Taken while building (2026-12-14).** Admission moves into `Founding::admit(peer genesis advert, peer table advert)`,
because a founded node's `agree.table` differs from an unfounded one's and the old check refused every such pair. It refuses
two records that differ, or slot counts that differ; with a configured set on either side, a differing table fingerprint;
and it admits a peer with no record and no set, so that it can adopt. The `unheard` port is dropped: membership's
`absent_since` answers nothing for an active node, so the act measures each node's wait from its own first unanswered call.
A kept record is adopted in Founding's constructor, before anything is served. A founding id is drawn from
`NodeConfig::fresh_id` when it is set (the simulation's seed), else from the suite's entropy, as telemetry's boot id is:
otherwise a sim run would not replay. `context_version` stays 1: adding
`founding()` is an ABI change for the minor, as `agreement()` was in 0.9.0.

**Implementation shape (2026-12-14, for founding.cpp's act, acceptor and adoption).**
- Wire. Prepare: ballot (u64 counter, 16-byte id), V (u16 count, ids). Accept: the same, then the record. Fetch: empty; its
  reply is the encoded record, or empty when the node holds none (written so: the reply is then the record's own encoding,
  versioned, with nothing beside it). Prepare and accept replies start with a kind: 0 ok (prepare: u8 has, then ballot and
  record accepted; accept: nothing more), 1 stale view (u16 count, the nodes the acceptor counts active that V lacks), 2 behind (the promised ballot),
  3 held (the record the acceptor holds), 4 configured (a configured genesis set: takes no part).
- Acceptor (serve, and in-process for the founder itself): configured, then held, then the view check (V must hold itself
  and every node of its active()), then the ballot (lower than promised: behind); prepare keeps the promise and answers any
  accepted; accept keeps promise and accepted. Kept durably before answering, under the core mutex.
- Act: one at a time per node (a second found() while one runs answers at once). The ballot id is the act's fresh record id,
  drawn once. Each attempt: V = sorted active() with self; phase 1 to all of V (call deadline min(remaining, 4 rounds),
  silence one round); a held answer adopts that record (founded, not chosen_here, `why` = describe(record)); stale retries at
  once with V = the roster plus the nodes the stale answers named (for that attempt only, so a node that has truly gone
  drops out once the acceptors drop it); behind raises the counter and retries backed off (rounds times 1 to 4 from the id's first byte);
  unanswered nodes go into `unheard_since` (first time each) and the attempt retries after a round. All promised: propose the
  highest-ballot accepted record heard, else its own; phase 2 alike; all accepted: keep adopted, publish the advert, tell
  `adopted`, done (chosen_here when the record's id is the act's). Past the deadline: not founded, `waiting` = the nodes
  unanswered, `why` naming them. A warn line "founding waits on <short id> (unheard N ms)" when a node first goes unheard and
  every few rounds after; status() names them while the act runs.
- Adoption: `heard()` and `start()` look at the genesis adverts of others, take the first one with this node's slot count,
  and fetch from its holders in advert order, checking the digest; a mismatch is a warn naming the holder, and the next is
  asked; all failed retries after a round while unadopted. `fetch_from` checks against the peer's advert when it has one.
  `adopt` keeps, then tells `adopted`, then publishes, then logs; once only.

**Test plan** (a new `dannan/test/sim_founding_test.cpp` on SimNodes with no genesis configured, 4 slots, no faults; test 5 a
Founding unit test with a fake Call, since the sim cannot alter a payload):
1. Three nodes known to each other; found on node 0; all three hold the record; no `RosterChange::left` anywhere; then a space is
   served, `agreement().found()` and a change commits through each node.
2. Founding requests held to and from node 2 (the 0.15 shape); found on node 0 with node 2 active ends unfounded naming node 2;
   node 2 stopped and dropped from the roster, found succeeds over {0,1}; node 2 restarted still held stays active both sides with
   no record; holds dropped and node 2 restarted adopts. Also: node 0's record with the advert decodes under default RecordLimits.
3. found() naming another set on a founded node is refused naming the record; four nodes split {0,1} and {2,3}, each side
   founded once the other has left its roster, healed: neither side lists the other active, and the log names both records.
4. Restart keeps the record (read at once after start); a configured genesis that differs throws at start.
5. Unit: holder A answers the fetch with a record whose digest is not the advert's, holder B rightly; B's record adopted, A's
   refusal logged.
6. found() on two nodes at once, prepares and accepts held by sender and released together: one record everywhere, one call
   chosen_here, the other's `why` naming the winner's record and founder.
7. A node stopped during the act adopts on restart; a node started after the founder is stopped and retired (bootstrap at a
   holder) adopts.
8. A cluster of one founds alone; a second node started later adopts.
9. Overlap: views {1..5} and {4,5,6}, node 6's links to 1 to 3 blocked, both acts run: no two records ever; after unblock,
   one. Growing: an accept to 3 of {1,2,3} dropped and the act's deadline passed, then 4 and 5 join and another founds over
   {1..5}: the record is the first founder's.
10. Node 2's links blocked: the act names node 2 and how long unheard in the log and keeps trying until the roster drops it, then
    succeeds; unblocked, node 2 adopts.

Until it ships, Manannan, like Lugh and Mimir, configures `agreement_genesis` and calls `found()` where it can.

## After 0.15.0

- **Order 78's mend (0.16.0):** a recovery that meets a slot's second or later move unsettled; see Decisions.
- **`tools/ci.sh signed-char`:** the release step with `-DCMAKE_CXX_FLAGS=-fsigned-char`, for the gate on arm64; CONTRIBUTING.md then names it.
- **Small calls behind bulk on a relayed session (0.16.0).** In 0.14.2 and 0.15.0 alike, bytes already in the circuit, up to 2 MiB a direction,
  go ahead of a small call whatever its class; and a circuit that starts with no DATA lane to the relay carries its bulk on CONTROL for life.
  Prove first which, if either, the live nodes meet: a test with a relay under bulk, and `carrier_a`/`carrier_b` in the relay's path statistics.
  - Read in 0.14.2: the fall to CONTROL is the exception after a restart, not the rule. At a start CONTROL is dialled at once and DATA at the
    first pass, a heartbeat (5 s) later, or at once when a DATA call or circuit needs it; the opener, the relay and the target each wait up to `connect_timeout` (2.5 s) for DATA. It falls only when DATA takes
    longer, or its dial is in backoff (`ensure_lane` then returns at once), which a restart of the relay makes likelier than one of an end.
  - The four carriers (each end's, the relay's two) are chosen apart. Nothing looks again when DATA arrives; a new circuit comes only once the
    relayed session ends. `Node::diagnostics().paths.circuits` at the relay shows its two; the ends' own are shown nowhere, nor logged.
  - If it proves to be the live cause, the coordinating session wants the mend earlier than 0.16.0 and asks its size then. Nothing goes into
    0.15.0 or 0.14.3 without its word. Ilmarinen is asked to read the carriers.
  - **Written and pushed, not yet built (2026-12-20):** `feature/relay-carrier` (build/wt-body, off develop ae7845af): 902a156f the test
    `LevelZero.ACircuitBegunOnControlMovesItsBulkOntoDataOnceItIsUp` and `PathStats::end_circuits` (the red build); 84b53fe3 the mend, as below. CHANGELOG and
    upgrading.md written. To do: build 902a156f and see the test red on its last assert only; then 84b53fe3 green on `LevelZero*`; ci check; gate; land.
  - **Read again, 2026-12-20:** the relay fixes each leg's carrier in `relay_open()` (paths.cpp:1308 and 1343, by
    `carrier_to()`, after `await_data_lane()`), and each end's `Pump` fixes its `_carrier` in `open_end()` (paths.cpp:1101, a const member read by `carry()`,
    `far_end_moved()` and `close_end()` from other threads). Changing carrier mid-circuit is safe by the design: the far end restores chunk order by number,
    and the relay holds a close until its count of chunks has come (advance(), paths.cpp:1455 and 1498). The test, in reach_paths_test.cpp on the `Cluster`
    fixture: `tune` sets `dial_hook` refusing `Lane::data` while a flag is held; a small DATA echo a to b opens the DATA circuit with CONTROL carriers (asserted);
    the flag is let go and both ends' DATA routes to the hub are awaited; then a bulk echo, and the hub's `carrier_a`/`carrier_b` and each end's carrier must be
    DATA. The ends' carriers need showing: a `PathStats::end_circuits` (circuit, relay, far end, lane, carrier). The mend: `advance()` asks `carrier_to()`
    again (outside the lock) while a DATA leg's carrier is CONTROL, and moves it up; the pump's carrier becomes an atomic and moves up likewise in `carry()`.
    The first half (up to 2 MiB already in a circuit ahead of a small call) is a stream's nature, as a direct session's socket buffer is; not mended.
  - **The "did not answer within 2500 ms" lines are no evidence of it (Dagda, 2026-12-11, by reading, no test yet):** most are Dagda's own
    cancellations of offers still running once a commit has its majority, logged as a silent peer; 0.7.0 and 0.8.5 alike, mended in its
    0.8.6. Whether a small call waits behind a bulk copy through a middle node stays open; Dagda 0.8.6 brings a test of three nodes in a row.

0. **0.16.0 is the first minor after 0.15.0** (2026-12-07, the audit): the packaging below
   first, then the prefix guard (Lir's, ruled by the maintainer 2026-12-07: write or clear one
   register only if nothing under a name prefix was written or cleared since revision R, phantoms
   and clears included; refused with the current revision, checked where the write applies),
   then Aonbharr's D-list, then Kvasir's four asks behind it. `dannan::ssh`, on hold, takes
   no number until it is taken up.
   **CORS and Bearer tokens are asked for by more projects now** (the coordinating session, 2026-12-11): each admin UI becomes a Tir
   Admin plugin, and every HTTP API needs both. They stay in 0.16.0. Dannan has no admin UI of its own and plans none.
   **CORS in the HTTP core, proposed for 0.16.0** (the maintainer, relayed by the coordinating
   session, 2026-12-10: "Every API needs to do CORS"; the console is a static page on its own origin
   that calls each API with a Bearer token). `ServerOptions::cors`: allowed origins (empty by default,
   which changes nothing; `*` or anything that is not an origin is refused at construction), request
   headers allowed (Authorization, Content-Type, If-Match), methods allowed (PUT, PATCH and DELETE
   included), headers exposed (ETag, and WWW-Authenticate, which carries Lugh's step-up challenge, RFC 9470),
   the preflight's max age. The core puts the matching origin on every answer, a 401 and its own errors, /health and streams included, adds
   `Vary: Origin` to what the handler set, and answers a preflight before any route, so without
   authentication. No Allow-Credentials. Until then a service with one console origin can do it on
   0.14.x: both headers in `default_headers`, and a preflight answered in `Router::fallback`.
   The lists are Tir Admin's, from reading its client (2026-12-10); it is to try them in a browser
   and say if they change.
   **Bearer tokens, for 0.16.0's design** (the coordinating session, 2026-12-10). Each service accepts
   its cluster's Lugh access tokens beside the session cookie. It leans to the header's parsing and a
   verifier port in Dannan, the verifier in Lugh's client library, and the scopes in each service. It
   asks which part belongs where; to be answered with the design.
   **The check makes a service state its own scope**, beside the signature and the audience, with no way
   to leave it out by accident (the coordinating session, 2026-12-10, from Tir Admin, confirmed by Lugh):
   each token Lugh gives the console names the audiences of all the console's services, so only the scope
   keeps a token fetched for one service's plugin out of another. So the required scope is an argument
   without a default, and a route that needs none says so in words. The rule is in tir-admin's
   docs/plugins.md, "Serving it". Nothing seen against its living in the HTTP core.
   **An IoC check helper in the testing library, for 0.16.0** (the same). Lugh and Louhi each wrote the
   mechanism (comments blanked, forbidden names matched, the root and adapters exempt), and Dannan's
   `ioc_check_test.cpp` is a third. One copy here; each project keeps its rules and exemptions.
   Mimir will bring a design on `agree::AppliedWindow`'s bounds (1,024 operations in 120 s on one key)
   after its 0.2.1.
   **A bound on exchanges in flight per client** (Aonbharr's D14, 2026-12-11; placed in 0.16.0 by the coordinating session). Off unless
   set, refused before any handler, the place given back however the exchange ends. Behind a proxy every client has one address, so a
   forwarded one counts only from a proxy the service names; the server's own 503s, from either limit, can be counted by the
   service. Open: an IPv6 address or its /64, and 503 or 429.
   **A readiness answer beside `/health`** (from Ilmarinen, the same day). `/health` is answered before the limit is checked, so a
   full server stays up in a load balancer. Proposal owed: `/health` stays liveness, as one that failed under plain load would take
   every node out at once; a separate answer says whether the server has room.
   **A counter of requests refused at the in-flight limit** (Ilmarinen's figures, through the coordinating session, 2026-12-11),
   readable beside the in-flight count and the limit. Done with the bound per client and the readiness answer.
1. **`dannan::ssh`. On hold, with no consumer.**
   - What it would be:
     - RFC 4253 transport;
     - RFC 4252 publickey authentication, with the decision left to the host;
     - RFC 4254 session channels;
     - kex `mlkem768x25519-sha256` only, AEAD ciphers, no RSA.
   - The SSH crypto would come as adapters behind the ports: ML-KEM-768, SHA-512 and its HMAC,
     OpenSSH's chacha20-poly1305, and the key formats.
   - Already agreed with Ilmarinen:
     - Ed25519 and P-256 client keys are relaxations, with a WARN on each sign-in and a refuse
       setting;
     - the host key is passed in by the hosted system;
     - bounds on the auth deadline and attempts, rekeying, channels, packet and window sizes, and
       keepalive;
     - `authorize` takes a Deadline;
     - Channel adds `exit_signal` and the peer's address.
   - Why it is on hold: the maintainer chose sshd's AuthorizedKeysCommand plus a forced command,
     which U1 serves.
2. **Aonbharr's requests**, in order, each with a design note first. The full list is
   `../aonbharr/TODO/2026-12-06-requests.md`, section "Dannan". All in 0.16.0 (Aonbharr is a dependant under the
   capability principle). Costs sent to the coordinating session 2026-12-13: D3 5 days, D2 2, D1 3, D12 1, D13 2, D14 with
   readiness and counter 3, D5 3, D8 two to three weeks; about 6 to 7 weeks in all.
   Order ruled by the coordinating session (2026-12-13): after the admin kit, D3, D2, D1, D12, D13, D14, D5, D8 last (Aonbharr's
   large files also wait on Dagda's G1/G2; reopened only if Aonbharr reports a block). D5 uses Dannan's existing zlib wrapper
   (gzip and deflate; brotli and zstd only if Aonbharr asks).
   - **D3**: `http::BodySource` and `Exchange::serve(Representation)`. Design note
     [`2026-12-13-d3-body-source.md`](2026-12-13-d3-body-source.md), sent to the coordinating session 2026-12-13; a read
     answers `contract::Outcome<std::string>` (the piece type `write` takes), and empty means the end.
   - **D2**: RFC 9110 13.2.2 and `evaluate()`. Design note [`2026-12-15-d2-conditionals.md`](2026-12-15-d2-conditionals.md), accepted
     2026-12-15 with one change.
   - **D1**: ranges, multipart and If-Range. Design note [`2026-12-15-d1-ranges.md`](2026-12-15-d1-ranges.md), accepted
     2026-12-15. Landed, 49e8cae6.
     It follows Macha 0.97.2's rules, with the range bound
     a caller option (64 by default; Aonbharr passes 16 itself, 2026-12-07).
   - **Host and the absolute form** (found 2026-12-10, read in `http/server.cpp`, `headed()` and
     `parse_target()`; not yet proven by a test; proposed beside D1 to D3, the maintainer to
     confirm as it changes what is accepted). RFC 9112 3.2: an HTTP/1.1 request with no Host, or
     any request with several or an invalid one, is answered 400; today it is served. RFC 9112
     3.2.2: an absolute-form target is accepted and its authority replaces Host; today it is 400.
     `Exchange` gains the effective host.
   - **D5**: Accept-Encoding.
   - **D7**: `UrlSigner` on the Mac and Kdf ports.
   - **D4**: `listen::CertificateSet` by SNI.
   - **D6**: the pooled, streamed client behind `http::Requester`, with `BodySource` request
     bodies. It absorbs the old step "G1: `http::Client` streaming", which was mislabelled: G1 is
     Dagda's large objects, and Aonbharr's pull-through needs D6, not a separate client stream.
   - **D10**: strict reads from a non-voter.
   - **D9**: an observer role, with its proof first.
   - **D8**: HTTP/2 by nghttp2.
3. **Selective channel interest** (31, for Lir), and the stack plan's third minor (3, 4, 5, 22).
   Also for Lir: a retire command in the node-program helper (`<name> retire NODE_ID` over a
   stopped node's state, refused while it runs), asked 2026-11-25. It retires membership only.
   Dagda's node retirement (its plan, 2026-12-07) removes canonical hosting and leaves membership
   alone, so a node that hosted runs Dagda's retirement first, then this.
   **D13, a record of each exchange once it has ended** (Aonbharr, 2026-12-10, for its access log; the
   maintainer to confirm, as it is new API): checked, the server has no such hook, the core's own answers
   reach no handler, and a handler cannot learn what was sent after `respond()`. Asked of Aonbharr: a
   head that never parsed has no method or target, and "whole" means handed to the socket.
4. **Kvasir's four asks** (2026-12-07), behind the D-list:
   - named subcommands in `run_node_program` (`kvasir serve`, `kvasir check-config`);
   - a default listener port declared in a hosted system's spec, overridable by config;
   - what a drain past its deadline does, documented and tested: which connections are cut, which
     completions are called with what status, in what order;
   - PTR lookup with forward confirmation in `dns::Resolver`.
5. **Unless a waiting project says one of these blocks it:**
   - DTLS and UDP for `dannan::listen`;
   - the peer-witnessed high-water mark;
   - loader promotion at the peer, with its design going to Macha first;
   - Kvasir's sync-free current read, after its simulator run.
6. **Placement with transfer** (the membership ruling, 2026-12-08; not started; placed in 0.17.0 by Decisions,
   "2026-12-15, 0.17.0 opens", whose To 0.17.0 list names it; the "in 0.16.0" below predates that).
   Placement today is computed: rendezvous hashing over the roster, so a join changes the replica
   set it names for a slot at once, and nothing moves the slot's state first. Needed: a placement
   change that is staged, so the new replicas get the state, the old set is fenced, and only
   then is the new set named, with evidence and a deadline. Mimir's requirement (confirmed
   2026-12-08): the new replicas hold the slot's state before they are named, and no write commits
   on both sets. Mimir is auditing what Dannan and Dagda already do so that it can drop its own
   copies; any gap it finds comes through the coordinator. Design note first, and settle with
   Dagda which half is whose (likely Dannan the staged, fenced placement and its notice; Dagda
   the data movement for what it stores). Planned, so in 0.16.0 unless a descope is proposed and
   accepted.
7. Mimir's notice ceiling (2026-12-08): no change needed; `agree.notice_ceiling` is a node setting
   (16 KiB is only its default), so Mimir sets 64 KiB alike on every node.

**After the mission (0.15.0), first:** link, don't copy (Decisions). Package sha1dc as
`libsha1dc-dev` (its own stack repository) and link it. Rewrite test/package/boost-first to use an
installed prefix, and remove FetchContent from docs/building.md and docs/packaging.md. Ship
`libdannan-asan-dev` and `libdannan-tsan-dev`. Tell Dagda, Macha, Aonbharr and Ath the package names
once they are on apt.

## State

- **Releases:** 0.15.0 is the last release and the newest on apt, for both architectures (served 2026-12-13). 0.13.x stays on Debian's Boost
  1.83, and a patch to it would be cut from the `0.13.1` tag.
- **Worktrees,** under `build/`: `wt-land` (`feature/exports`, landed; its `build/` holds the scripts); `wt-http` (`fix/http-places`); `wt-crypto` (`feature/crypto-ports`); `wt-0142` (the held
  recovery patch); `wt-main` (main, merged for 0.15.0 and not pushed). The main checkout is on develop.
- **The Pis:** a 0.14 or later build on a Pi without `dannan-boost1.92-dev` installs it first. Claim one core, post a board note, and
  run `apt-get install ./<deb>` from `../dannan-boost/build-deb/`.
- **The forge** is a carbon copy: with each origin push, push the same named branches and tags to `forge`, whose credential helper reads the token file.

