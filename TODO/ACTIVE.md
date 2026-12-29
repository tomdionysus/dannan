# Dannan - Active Work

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

## Decisions

- **2026-12-29, the maintainer: three rulings on the rules gate's gaps.**
  - **The split majority is fixed, not kept as a limit.** A majority is counted only against the last roster agreed across the whole
    cluster. A minority side always reads minority, and votes taken back or a silence timeout never shrink what a majority means until
    a new roster is agreed. The split tests are shown red first. This supersedes the limit recorded on 2026-12-08.
  - **Rule 9's tie-break is by a hash of the agreed roster**, not the first member, so the node that breaks ties changes with every
    roster and none holds the role for good.
  - **Rule 14: the hosted-contract version check is built for 0.16.0.** A hosted system declares the contract version it was built
    against when it registers, and a mismatch is refused with evidence naming both versions. Its absence in the code is confirmed
    first, and it is built test first.
  - Reason, for all three: the rules are the literal point of the system. A false roster view, a node with a lasting special role, or
    an unchecked contract each break one.
  - **Rule 15: Dannan may transmit but not store.**
    - DATA may carry any amount for the hosted systems; CONTROL carries only the small work of keeping the cluster formed.
    - Dannan keeps only identity, roster and clock ceiling.
    - The maintainer accepted this reading. The three large-data items are being checked against it, with findings reported
      before any change:
      - the 64 MiB commit;
      - a8271d1f's fetch in pieces;
      - the fragment joining.
    - A hosted value kept by Dannan, or bulk carried on CONTROL, is a rule 15 finding and is fixed red first.

- **2026-12-29, the maintainer: Dannan's purpose restated.** The Tir stack is soft-cluster distributed computing: a cluster made in
  software from any mix of machines, no master, no permanent role, nodes coming and going for a while or for good as normal operation.
  Dannan is its core layer: it forms the cluster and keeps it formed, and all that entails. Macha already runs on Dannan and Dagda.
  Recorded in docs/rules.md, the README, overview, guide, principles, CONTRIBUTING, LLMS.yaml and CLAUDE.md. Reason: the earlier
  "network layer, virtual PHY and MAC" wording undersold the job and let work drift from it.
- **2026-12-29, the maintainer (relayed by the coordinating session, applied to Dannan from 0.16.0): an automated, stated check of
  the rules at each milestone.** docs/rules.md holds fifteen rules; each gets named multi-node cases with exact assertions, run at every
  landing and release, counts in COMPLETED.md; a gap shows as a gap, and a skip or an empty filter fails the gate. Rule 7
  (convergence) is a named gap until anti-entropy lands and blocks the 0.16.0 tag. Open: whether the even-set rule's first-member
  tie-break is an allowed exception to rule 9 (asked of the maintainer). Reason: "They are the literal point of the system."

- **2026-12-29 19:14Z, the maintainer, relayed: "Direct the Dannan and Dagda work to complete. It's important that Ilmarinen becomes a useful
  system once again."** 0.16.0 is finished in the coordinating session's six-item order ("Resume here"), each item sent for review as it lands.
  Reason: Ilmarinen builds on Dannan 0.16.0 and waits on it. No tag, version change or install without the maintainer's yes.
- **2026-12-29, the coordinating session, on 281f2153's order-search key:** the encoding change closes as encoding only; the merge of worlds
  differing only in asks of a left phase stays on the E-list until a test shows the full and the reduced key reach the same set (5b).
  Reason: evidence over argument.

- **2026-12-29, the maintainer, after the audit of the Opus 5.6 window: "Resume, fixes first".** The audit's own findings are fixed before any new
  work, in the coordinating session's order ("Resume here"). Reason: work done in that window is not trusted until each finding is fixed and re-gated.
- **2026-12-29, the maintainer, on 77fcc7ba (the quiet-command convergence test): "Undo, show the fault".** The check after one quiet command comes back,
  so the test fails openly, marked as waiting for the repair job; anti-entropy is planned into 0.16.0. Reason: a stronger run-up hid a real divergence
  (a failed command's element left on a minority node) that only repair can mend.
- **2026-12-29, the coordinating session's four rulings (its own, inside 0.16.0):** (a) a member's failure domain is a field of its record in the list, given at
  founding or join, changed only by an operator's act recorded in the chain; placement reads it; a test shows that changing it moves copies, and the guide says so.
  (b) `SpaceSettings::spread`: empty means over failure domains, the default; the one other value has a fixed name in the header; an unknown name is refused by name.
  (c) `Agreement::serve()` refuses by name a store that does not keep the floors; the four adverts (guards, summaries, stamps, prefix) and their name functions go; on
  the relay list and in docs/upgrading.md. Dagda is told to check its store, Mimir is to be told of its wrapper. (d) moving sets goes to step 5; step 8's first part
  (the clock, on steps 1 and 2) is built meanwhile; Dagda is told that any part of its needing sets to move waits for our step 5. Reason: each closes a gap found
  while building step 4, and none changes a released interface.
- **2026-12-29, 4.7: past a removal is judged by the ballot of the teller's own copy, and what was seen is of one ballot (design wording owed once the model passes; made in the audited window and resting on a model that now breaks, so UNPROVED until fix 1 is done):** a removal
  carried on is decided again under a higher ballot, and a value sent between the two may stand at one member, never decided, above the first ballot only. The first decision's ballot is
  not known to a member anyway, only its own copy's.
- **2026-12-29, a part does not repeat a check that its collaborator already makes where no test can reach the second one:** the declaring part no longer looks at whether the
  node's seat is its own disk's; `ChainMember::can_count()` answers `not_a_member` and nothing begins. Reason: the repeated look could be broken with every test green, and
  breaking the member's rule turns `ANodeWhoseSeatIsAnotherDisksDeclaresNothing` red.
- **2026-12-29, sets are moved by placement in step 5, not in step 4 (ACCEPTED by the coordinating session, (d) above):** step 4 ends with the
  function, what the list says of each member's systems, and the end of `all_publish`. Reasons: a set placed at a version of the list is a formation, which is step 5's; a host's
  space has no replica count or spread in the list until it has a birth entry, which is step 6's, and until step 7 the first contract's calls, which name a set, go on working;
  the one set Dannan picks itself is the old roster's, which the chain replaces, so moving it by `Agreement::transfer` would be written to be thrown away.
  While step 5 waits for the model, the part of step 8 that rests only on steps 1 and 2 can be built: `now()` that never fails, the middle value over the
  members reached and "not known" below a deciding half (4.10). The clock incarnation and the bound judged at a merge stay where they are.
- **2026-12-29, what takes the place of `all_publish` (step 4, 4.11; a direction; its second point gives way to the simpler rule under item 7 if the coordinating session accepts that):**
  - The guards, prefix and summaries adverts say nothing any more: every node a session can be made with speaks wire version 5, and every build that does checks
    them. A node that does not serve the space refuses the request itself.
  - The stamp floor depends on the node's store, so the node asked judges it: an acceptor whose store keeps no floor refuses what needs one, by the name
    `capability_missing` (design, S18), and is one vote fewer. That is enough: every deciding set meets the one that raised the floor, in a member that keeps it.
    Asking all replicas first added nothing to that and let one silent replica stop the others. An advert or a list's field can be older than the store; the store is not.
  - The list's capabilities are read by placement, which leaves a member without them out of the sets that need them (4.11).
- **2026-12-29, the placement function over the list (step 4; Dannan's own choices inside the design's 4.7):**
  - `place` is a new function in `dannan/cluster`, not `placement::by_capacity`: that one reads gossiped records, health and paths, and it cuts the shard space
    into ranges by capacity, so one member coming or going moves the boundaries of many sets. A set's move is a new formation, so sets are placed by
    weighted rendezvous: a member that joins changes a set only by entering it, and one that goes only by leaving it.
  - Its arithmetic is in whole numbers. Reason: every node must reach the same answer, and `long double` and `std::log` differ between x86-64 and arm64.
  - A space's sets are placed on members that hold heads; a query with no space name is for the domain's objects, placed on members that store objects (4.1's
    `joined` row). A capacity of nought is counted as the smallest, not as absent, since a member may hold heads with no size offered.
  - The functions are numbered from nought, the number a founding records today.
- **2026-12-29, how the list learns what a member runs (step 4):** the program that hosts the systems declares them in `NodeConfig`, since a founding or a join
  may be made before any host has opened a space, and its record must already say what the member runs.
  - A member whose declared fields differ from the list's at a start proposes a `system` record for each that differs, again until the list shows it.
  - A system the list has and the declaration lacks is left as it is: an omission in a configuration must not move data off a node. Taking one off is said
    outright, by declaring it with neither heads nor objects.
  - Once the list has shown a system as declared, that system is let be until the next start: otherwise the declaration would undo what a later change of the
    member's fields (contract 2's `system_fields`) recorded.
  - Capabilities are put in order and named once before they are compared or recorded: any field that differs moves the placement version, and the same
    set written in another order must not.
  - The capacity declared is an operator's setting, never measured free space (4.1). The system's incarnation is Dannan's: one new to a member begins at 1 and
    only an `incarnation` record raises it.
- **2026-12-29, a changed rule may be shown needed together with the clause that also guards its fault.** Changed alone, that second clause must
  hold over the same assignment; both changed must break (the coordinating session's rule for tests, applied to the model). A clause never
  found broken is reported as guarded by the other, does not fail `--all-mutations`, and stays in the rule: taking it out would rest the case on one clause.
- **A test waits for a CONTROL path, and never reads it once after a call (2026-12-29, accepted by the coordinating session).** Two nodes that each open a CONTROL path at once keep the lower id's, and the
  higher id's end has none until it has admitted that one. The product promises that a call waits through the gap, which `LevelZeroWaits.ACallBetweenTwoRelayedPathsWaitsForTheOneBothKeep` proves; a test
  of which path is used waits for that path within its usual bound. The same path is still demanded.
- **2026-12-29, what the memory ledger's piece fixed as rules.** A plain try sheds idle memory for loader and speculative work on the caller's thread, so it is called under no lock a shed callback takes.
  Dannan's sessions and scheduler ask under their own locks and use `try_acquire_under_lock()`, which sheds a buffer pool's idle memory only: a program's own callback there could stop both for good.
  A reclaimable request sheds nothing, since `BufferPool::give()` makes one under the lock the pool's callback takes; nor does foreground, whose reserve idle buffers already keep out of. No alias of `gave_up` is kept.
- **2026-12-29, 4.7: a promise never falls, a floor included.** A member that holds nothing at a key stands promised at its floor; taking something
  there, a told record or an answer to its ask, may not lower that. Reason: the fifth break, above. And a record held below the
  floor is nothing, so the floor binds beside it too (the sixth break): accepts were not the only way in, a learning was another. To go into 4.7's wording once the model passes.
- **2026-12-29, 4.7: a record may be dropped between a seat's end and the opening, by a member that still waits for the ended seat.** The model holds with
  the ordinary rule there (every member seen, the ended one included); the harm is in no longer waiting for it. The design's "no record is dropped"
  is wider than needed, and is to be reworded so.
- **2026-12-29, how the model reads two things.** A carried store counts in an opening only where one of the other two is gone (design case (b)). And
  "nothing" and a removal's record are one state to a reader where no value is among the answers, so `opening_misses_records` acts only where one is.
  A case may mark no step refused: the rule must then take every step and break nothing.
- **2026-12-29, a clause of 4.7 is shown needed by a case, not by a longer sweep.** Where a sweep does not find a changed rule, the schedule is worked
  out by hand and replayed: broken with the change, refused at a named step without it. A sweep that gives up is no evidence either way. A
  clause whose case cannot be made in the model stays in the rule, and the report says why.
- **2026-12-29, a request's arrival time is given to its handler in 0.16.0 (the coordinating session's).** Taken when the first fragment's header is read, from the injected clock, carried on the `Frame`; built
  after the ledger piece. Red first: the wait in the queue, the ledger's pause, a message in fragments. The API text says that the stamp narrows an overrun and does not close it: a write that must not run
  over needs its own check, a generation or a ballot. Reason: a handler counting from its own start does not see the time its request waited here.
- **2026-12-29, a committed change's wait for its silent members (Dannan's, told to the coordinating session).** Once more than half of the set hold the value, the wait is taken back as the change tells its
  outcome, as every other wait of it is. It stays booked in two cases only: an even set where no more than half hold the value (the wait's end is when the debt is reckoned), and a caller that asked to be
  told of the spread. Reason: the ruling that nothing a change held stays booked once it has told its outcome; in those two cases something is still to be done.
- **A finished move's accept is not sent whole to a node that has promised above it since (2026-12-29).** It was withheld only from one heard lacking the value, which a run knows only once enough
  have promised. Why: an acceptor refuses a move's accept, every name of it, under any higher promise, so what it lacks does not matter and the value would cross for nothing. A promise that comes
  after its own round was given up counts too; an answer to the move's own prepare does not.

- **A guard no test can reach is removed by its cause, not kept (2026-12-28).** `Leaving`'s look for an entry already gone (break round 13 green) covers a bare move's accept, which names nothing
  yet made an entry. Counting by name makes none for it. Why: a rule that cannot be seen red is not proven, and here the simpler code needs no rule.
- **Simulated nodes are nodes of this build (2026-12-28).** `SimNodes` writes the served-spaces record before the id, as a node's first start does; a test that wants an earlier version's node says
  so. Why: without the record the gate opened at once, and no simulation ran the real one (the founding fault Nightcap found was hidden so).

- **2026-12-28: an accept of a finished move, left on its way, still answers a member that asks for names whole (mine).** The move has committed and the run has gone on, but nothing else is sure to
  bring that member the names its own change did not give: a set of three that holds the move widely owes nothing. The same accept is sent again whole, within the change's deadline, and what is held back behind
  it still waits, so a value crosses once. Not to a member heard lacking the value since: it would refuse it, and the run's own accept goes whole.

- **2026-12-28: a promise that comes after the run has enough is noted, not thrown away (mine; completes the two entries below).** It says as much as an early one of what its node lacks and will refuse.
  It changes only the form of that node's accept and whether the finished move's is waited for, never who is counted: a value sent whole is always sound.

- **2026-12-28: a branch that touches the simulator or a node's lifetime runs its Sim tests under ASan before it lands (mine).** The founding mend passed a plain suite and turned the hosted run red
  on a freed node, which a plain build reads without complaint.

- **2026-12-28: a member heard lacking the value is sent the run's own accept at once, and the move's accept to it is ended (mine; narrows the entry below).** Its promise is above the move's ballot, so
  it would refuse the move's accept. Holding back for that one would send the value twice and bring nothing sooner. A member not heard from is still sent nothing beside the move's.

- **2026-12-28: a change that first finishes a move sends a member nothing beside the move's accept (mine, under the ruling on doubled sends).** Its own accept to that member is held back until
  the move's has ended, then made again for what the member holds by then: the ballot alone if it took the move, whole where it asks. Never sent once its attempt has given way or no
  time is left, and then counted as not taken there. Reason: the ballot alone sent at once could overtake the move's accept, be answered "send it whole", and double the value after all.
  It delays no commit: the round goes on without a held-back accept as without a silent one, and the members that took the move are enough.

- **2026-12-28: a names page tells which names have an accept on its way (mine, under the ruling on doubled sends).** Each accept to another member of an even set is counted at its
  sender until its call ends, and the names answer flags those names (2 beside the value's presence, 0 or 1). A pass leaves a flagged name to a later pass. Reason: the member an
  accept is going to cannot know of it otherwise. An older decoder refuses the flag; no host pins develop before wire version 5, which lands after it.

- **The registers read the genesis set, they do not keep it (2026-12-28).** `agree::Registers` asks the agreement's core at each use. Why not remake the
  roster's registers when a record is adopted: that mends the node's own and leaves every host's, and calls under way hold the old ones. The set changes
  once, from none to one, so a read under the core's lock is all it costs. The slot count is fixed at construction and is still copied. It lands before wire
  version 5, so the next pin has it: founding a running cluster is what 0.16.0 is for.

- **2026-12-28, the accept's mend, two points settled while writing it (mine, under the coordinating session's ruling):**
  (1) The owed pass needs no flag of its own. A debt carries a note for each accept still on its way, till that accept's
  deadline; no pass brings the slot meanwhile, since it would send the same large value twice, and the last such accept to
  end without more than half holding it makes the debt due. (2) An accept of a finished transfer that has committed is never
  taken back by the run's own next attempt, since nothing else would bring its value; every other older accept to the same
  node is, so a value waits at its sender once. Prepares and fetches keep the round: losing one costs only that round, as
  the next attempt asks the same again or another holder. The wait at a silent member grows: its accept is held at the
  sender up to the change's deadline.

- **2026-12-28, an accept's time is the message's own, not the first round's (the coordinating session's ruling; the shape of the mend this session's, to be proven).**
  A call that moves nothing for the first round (250 ms) is cancelled today, so a slow dial under load drops an accept by design: a fault, not tuning. The
  accept is to live to the change's own deadline; the round only tells the run when to stop waiting for it and retry or ask another member, since one dead
  member would else hold every retry to the deadline. RED FIRST, in the three places of the finding (Resume here). To settle in the tests: an accept that
  outlives its attempt or its committed change does no harm, and a large value is not sent twice side by side. Prepares and fetches use the same timer: check.
  THE SHAPE, from reading (2026-12-28, `feature/accept-lives`, build/wt-lives, tests written, the mend not; agreement.cpp unless said):
  - The cancel reaches the accept because `Run::send_accept_to()` passes `round()` as the call's `silence`, which node.cpp's `agreement_call` gives the
    client as `no_progress`. `silence` zero is documented as "only the deadline", but node.cpp then leaves the watch unset, so a configured
    control_no_progress still cancels: zero must be passed on as zero.
  - The run keeps its own quiet timer for each accept (time since its Progress last moved, no longer than `round()`): when it fires, the recipient counts as
    given up for this attempt (`outstanding`, settle_or_retry()), and the call lives on. Its answer is still counted by `tally()`.
  - Bytes moving restart that timer: each accept gets a Progress of its own that also notes the run's `moving` (net::Progress needs a parent).
  - After a commit: at the quiet timer the spread is told and the slot counted as owed, but due only at the change's deadline. When the accepts have
    truly ended: more than half hold it, and what this run noted is struck off with no pass; else it is due at once. owe() needs a due time and a
    note to strike off.
  - The owed pass's own runs (`Owing::bring()`) each begin at a first round again, so one moving nothing in 250 ms would be given up for ever: their
    spread waits for the accept's true end (bounded by `longest`), never the quiet timer, or the next pass would send the value beside it.
  - A retry's accept to a node cancels its older one still out (superseded, not timed out), so no large value waits there twice. A failing run cancels
    nothing: its accept may still arrive, and its outcome already says unknown. `Agreement::Call` and Core::send() return a contract::Cancel (relay
    list); every fixture's Call changes with it.
  - `silence` zero means no cancel but the deadline's, passed on as zero by node.cpp (today it falls back to the lane's own setting).
  - Prepares, fetches and compare() keep the round's cancel: a newer attempt ignores their late answers, and a fetch goes to another holder, so nothing
    is lost but the round (`AcceptLives.APrepareGivenUpForItsRoundCostsOnlyThatRound`).
  - Tests: `AcceptLives.*` in agree_registers_test.cpp, eight, over the simulated cluster's new `unsent`/`sent_on()` (a request still at its sender when its
    call ends never leaves; hold() stays one already on its way). To be seen red first, the later-change and prepare ones being guards that may be
    green. Then one over real nodes for node.cpp's zero: a stalled accept is still held once the slot is counted as owed.
- **2026-12-28, a page of names and its answer travel in any class (this session's; the finding accepted by the coordinating session).** An owed pass is background work
  and begins with one. Not chosen: asking it as control, which would put background work in the class everything else waits on. The rule beside it
  (the coordinating session): no type is sent in a class its route refuses; the simulated network now keeps to the real table, so its tests catch it.
- **2026-12-28, accepted by the coordinating session:** the owed rule, the check at each start and `Agreement::owed_slots()`; the owner's last word (once its tests
  are green and each break red, as they are); how long the ports live (to go on the 0.16.0 relay list).

- **How long the ports live (2026-12-28, this session's; open to the coordinating session's objection).** What `dannan::Ports` names, and the source
  of a `contract::TimeWait`, outlives the io context's threads, not the node or the wait alone. Reason: `cancel()` waits on nothing, so a wait
  may be reading the clock on an io thread as its owner goes, and some waits (a push's bound for each peer) are let run out. Not chosen: a stop that
  waits for every wait's last look, which would make `cancel()` block, or hang on an io that has stopped.
- **The owner's last word (2026-12-28, this session's; refines "The owner's record" of 2026-12-25; open to the coordinating session's objection).** A
  direct copy of a node's record is outdated when its session began no later than the owner's last direct word was heard AND the owner's own stamp on
  it, before any clamp, is older than that word's. An outdated copy proves the node alive and changes nothing else. Every other copy keeps the rule as
  it was. Why both halves: a session begun after the last word can only carry something newer, so a restarted owner whose clock was set back is still
  heard at once; one begun before it is ordered by the owner's own clock, which its changes never take backwards. A forged or fast stamp by gossip
  is still replaced by the owner's next word, which is not older than its last. A ping's answer and a push follow their session's handshake, so for
  them the stamp alone decides. Not chosen: ordering direct copies by stamp only, which would shut out a node whose fast clock was mended until its
  clock caught up.
- **Said plainly (2026-12-29, audit finding B1): 6d06b61b changed what decides in every even set.** A replica set of even size decides with exactly
  half of it where that half has the set's first member: a pair decides on its first member alone, a set of four on two that include the first.
  Odd sets are unchanged. Its commit message did not say so; the CHANGELOG's NOTICE did, and still does. Reason for the rule: the ruled
  deciding-half function (step 1). Consequences: a decided write in a pair may be on one disk until the second has it (the owed-slot entry
  below), and wire 5 keeps the two rules out of one cluster. Tests check that a pair's evidence names the first exactly once, not that
  both accepted. `Leaving::Ports::free` answers true by fact until step 5, since no set is formed over the list before it; step 5 owes the
  formations' own answer there.

- **2026-12-28, a write held by exactly half of an even set is owed (chosen here, sent to the coordinating session at 06:28Z and landed, no answer yet):** such a write is committed, and its slot is owed to the set until more than half hold it. Every member of an even set checks its slots
  once at its start, not the first alone, since any member may have proposed and its book goes with its process. Reason against sending again from
  the write's own run: that would hold the values for a dead member up to the deadline, and nothing would bring them over after it.

- **2026-12-28, the order search's key (`ClusterStepOrders`):** a state's key leaves out the asks of a phase its attempt has left, and names each
  record by one byte. Exact, not a sample: `StepAttempt::take()` ignores an earlier phase's answers, nothing reads what was found once the promises are
  counted, and the highest ballot heard decides nothing, so what follows depends only on the members' states, the phase, the record and the present
  phase's answers. No member count, order or expectation is dropped. Reason: the old key made the search too slow and too large for the sanitizers.

- **Two rules for even sets never share a cluster: the wire version is raised to 5 (2026-12-28; asked for by the coordinating session, the
  means chosen here).** A develop pin from before 6d06b61b speaks wire 4 and counts even sets the old way, and the handshake could not tell it
  from one that counts the new way. A version is chosen over a rule bit: 0.16.0 is not released, the handshake refuses another version by name
  already, and a bit would be a second mechanism for the same refusal. It lands before the fence, with a test that a node of version 4
  is refused by name.
- **The gate's upgrade proof runs on made data, not a live copy (2026-12-28, the coordinating session's).** Data written by the released 0.15 line
  under a long mixed workload (puts, removes, a node lost and rejoined) on a claimed build node, upgraded in place, then checked byte for byte.
  Reason: the forge was the only live 0.15 host known. A real host with 0.15 data is named to the coordinating session first, which asks its
  owner; no session copies another host's data without that. How, from the design's 3.1 (no rolling
  upgrade): all nodes stop, 0.16.0 starts on the old state directories, one operator act founds over them. Compared: every value read back equals the
  one last written, every removed name stays removed; not the store's files, whose form changes with step 5. Dannan's part covers registers and its own
  state; objects' puts and removes are Dagda's, so the joint run is one with Dagda. It cannot run before founding over old stores is built.
  Terms sent to Dagda (2026-12-28): its old sides are its 0.7.0 and 0.8.6, both on 0.14 (no Dagda was released on 0.15), and Dannan runs its own from
  0.15.0, registers only. Per node first `dannan-custody ceiling` and `upgrade` (new CA and certificates where used), then one act. OWED by Dannan: the act as a
  command; a checker of its own state (id, seal root, settings, registers, one first record of generation 1, counters and stamps never backwards, no loss
  mark); the guide's steps from 0.14. The act run from a stale node with all named and up gives the same data; with the others down it must not complete.
  QUESTION for step 9: a stale node named ALONE, the others down, is not caught, as an old-version cluster has no lease (`majority_in_reach`).
  Dagda agreed the terms (2026-12-28). Its view on that question: there a removed name can read as present again, so refuse by default, naming the old
  members not heard, and go on only when the operator says they are lost for good. To weigh against "found-over is the force" (R26) and no
  nanny code: a question for the maintainer, with a recommendation, before step 9 is built.
- **0.16.0 keeps its scope without the forge (2026-12-28, the maintainer: "Finish their releases", relayed by the coordinating session).** Steps 1 to 9
  stay; the coordinating session decides on any step that exists only for the forge. Reason for keeping all nine: each comes from the rules
  for every project, and Dagda's steps 5 and 8 to 11 wait on ours.
- **The forge is decommissioned; Dannan's code lives on GitHub alone (2026-12-27, the maintainer's order, relayed by the coordinating session).** It
  ends the mirror of every push (2026-12-06). No reason was relayed.
- **`Budget::reserve()` has idle transfer buffers given back too, for loader and speculative work (2026-12-27, the coordinating session's).** In 0.16.0
  with the ledger's mend. Reason: a host that never waits would be refused for as long as the pool is full. No refusal at start of a pool bound above
  its class: the default bound would refuse every small node, and it does no harm once idle buffers give way.
- **0.16.0 says why the memory ledger refused (2026-12-27, the coordinating session's).** A refusal at once for what a class could never hold has
  a reason of its own and a count; cancelled, deadline passed and stopped are counted apart. Reason: one counter mixes the three and none counts
  a refusal, so an operator cannot tell a full node from a wrong setting. No readable ceiling: `Budget::declare()` checks a host's unit at start.
- **A node keeps a mark, outside `cluster/`, that it has held a list (2026-12-27; asked for by the coordinating session).** Written once
  the first record of a list is durable, with the founding, and never before it: a crash between the two on a node being upgraded would else leave
  proof of a list it never held. A disk that refuses it is asked again at the next record and start; the record is kept all the same. A node with old stores and no list then says one thing: with the mark, that it lost its
  list and is to have its whole state removed to join as a new node; without it, that it is of an earlier version, that nothing is to be removed,
  and to follow upgrading.md. Reason: the only trace of a list was in what is lost, and the served-spaces record is written by 0.15 too; advice to
  delete beside advice to delete nothing is one wrong reading from a lost node. Where the mark is lost as well the node gives the harmless one.
- **A break round proves a test only by that test's own failure (2026-12-27).** A round whose program crashed or did not compile counts as not
  run, and `build/rounds-check.py` says so; every test a branch adds is held against the list of those seen red. Reason: fm4 crashed and looked like a
  break that changed nothing, and three of the fence's 36 new tests had been in no round's red list.
- **The boot clock's adapter is named in the IoC check (2026-12-27, feature/fence).** `contract/time_source.cpp` holds `BootTimeSource::now()`,
  which reads the system's clock that counts the time suspended; the check's clock_gettime rule caught it, as it should, and the file is now
  listed there as an adapter. Reason: it is the real adapter of a port, made only by a root; the std clocks' adapters in `time_source.h` are
  listed the same way. Nothing else may read that clock.
- **How the use-after-move step is shown to work (2026-12-27; the coordinating session's condition).** Before the gate lands, `tools/ci.sh tidy`
  itself, unchanged, is run on roster_keeper.cpp alone with the old by-value signature and must fail naming the uses, then on the whole tree and
  must be at zero. Reason: a gate never seen red proves nothing; the one file shows the wiring in minutes, where the whole tree takes 36.
- **The fence's settings (2026-12-27, feature/fence).** Every version of the list keeps G / r_fast > F / r_slow and F < `dead_after`
  (`Settings::fence_holds`), and the proposer refuses a `setting` that would break what held (`ChangeCame::breaks_the_fence`). That is
  4.6's "against both the old and the new value of the others": one setting changes a step, and an opener waits the largest G since the
  version the lost seat was last acknowledged at, so each version need only hold by itself. A list whose figures do not hold may be mended
  a setting at a time. A voter never judges a record (safety B11). A fence time of nought holds: nobody has a lease by another's word.
  A founding takes the design's figures from the configured `dead_after` D: F = D/3, G = 2F, five per cent. The LIST's heartbeat is the configured one or
  F/4, whichever is shorter: with the default D of six heartbeats F is two of them, and one lost answer would cost the lease.
  The node logs it where it is the shorter. A founding whose settings cannot carry the fence (no fence time, one that does not hold, or fewer than
  four heartbeats in it; with these defaults a D under 12 ms) is refused as `settings_unfit`, a new last `cluster::Reason`, naming the setting; the
  act changes nothing itself. Reason: the coordinating session's condition, refuse by name and never change silently (it accepted this form, 2026-12-27). A configured heartbeat longer
  than F/4 is not itself refused, as the default configuration is one; the list's heartbeat is a setting of its own.

- **How the fence is built (Dannan, 2026-12-27; design 4.6):**
  - The lease is kept in `ChainMember`, where every vote and record passes, under its view's lock, so reading it never waits for the disk.
  - For each version held at a view: its voters in order, its own F, this seat's incarnation, and the latest SENDING time of a question each
    member acknowledged it to. `heard` is given the time its question was sent. A version is dropped once its F has passed since a newer was learnt.
  - This node counts itself for a version as of now, until it votes out of it or learns the next, and from then on as of that moment.
    The design's words end it at the vote; as of the vote is as safe (the acknowledgement is older than the vote, which is all 4.6's proof uses)
    and does not drop the lease for a round trip at every step. 4.6's wording is owed.
  - Another incarnation of this seat, a seat the list no longer shows, or another disk's mark: no lease, and what was acknowledged is forgotten.
    A record this build cannot read adds no version, so the lease runs out by itself.
  - The clock counts time suspended: CLOCK_BOOTTIME on Linux, CLOCK_MONOTONIC_RAW on macOS, an adapter of `TimeSource` made at the root.
  - A question's deadline is the lesser of the round and the greater of the heartbeat and F/2, so one lost answer does not cost the lease.
  - The clock is a port of its own, `Ports::boot_time`, and not the steady one: every other wait is made on timers that stand still in a
    suspension, and points of the two clocks cannot be compared. Tests that step time give one source for both.
  - Step 3 holds the lease, shows it in the standing and tells its loss. The data sets' votes check it from steps 4 and 5, when sets are chosen
    from the list: before that a node not in the list would stop deciding.

- **clang-tidy's `bugprone-use-after-move` becomes a hosted gate, and starts at zero without suppressions (2026-12-27, the coordinating session).**
  Reason: it finds the fault below on either architecture (five of five in the old file on arm64, none in the mended), where no
  test on our build machines can.

- **A helper that is given words made from a value and the value itself takes the value by rvalue reference (2026-12-27).** Reason: the
  order of a call's arguments is the compiler's, and a by-value parameter empties the value before the words are read. Only
  the hosted x86-64 jobs show it: our build machines are arm64, so a develop push is followed to its end there.

- **A member that answers but may not vote is named among the silent (2026-12-27, on feature/list-chain; to be told with step 2).** Read from its
  standing: same founding, same version, neither acknowledging nor voted. Reason: no step is sent before a deciding half has
  acknowledged, so its refusal of a step would never be heard, and a change would end `timed_out` with nobody named. A member that
  acknowledges again is taken off.

- **Every branch is compiled whole with clang and the warning gate on a Pi before it lands (2026-12-27).** Reason: gcc has neither
  the thread-safety analysis nor clang's -Wshadow check of structured bindings and captures, so two faults reached develop with a green gcc
  suite and turned the hosted run red. A fault it finds is mended, never suppressed. Whether clang becomes a gate compiler of its own
  is open for the maintainer.

- **A member that lost its state takes a new seat before it votes (2026-12-27, written and tested on feature/list-chain; to be told to the coordinating session with
  step 2).** The hole: a node that kept nothing, or lost `state/cluster/`, asks to join under incarnation 1, is answered `member` where the
  list shows it so, fetches the chain and votes, having forgotten its votes. The design's 4.8 wants `incarnation(node, n+1)`, decided without
  its vote. The mend:
  - A random mark, drawn when the chain file holds none and kept IN that file. Reason: the chain and the votes are one file, so they and
    the mark are lost together; `durability_epoch` is new in every process, and a mark kept only in memory would let a node vote that
    crashed half-way through fetching its chain.
  - The founding's first members, `joined` and the node's own `incarnation` record carry the mark, and the list shows it on the seat.
  - Asked by a node it shows under the same mark, a member answers `member` (a repeat whose answer was lost). Under another mark it has
    the node's `incarnation` decided first, and only under a number above the one held: the asker reads it in the chain it fetches, and names
    it. Reason: an ask left over from an earlier life must not take the seat from the disk that has it now; it names a number already used.
  - The mark is `ChainLog::mark()`, given fresh by `open(fresh)` with no default (production draws it; a silent default would be a hazard).
    `ChainView::seated` says the seat shows it. Not seated, a node gives no vote or acknowledgement, begins and completes no step, marks
    nobody silent, and cannot leave; it still asks, learns and is heard.
  - A process that was seated and then sees another mark in its seat stops asking and says that another machine runs under its id. Reason:
    otherwise two machines of one id would take the seat from each other for ever. A restart asks again.
  - LIMIT: a node that lost only `state/cluster/` and still names agreed spaces is taken for one of an earlier version (`older`): it asks
    nobody and stays out. Safe; removing its whole state is the way back. For the guide.
  - A node votes and acknowledges on the list only where its seat shows its own mark. Reason: that needs no timing and holds over a crash.
  - A lone node, or the first of a pair, that lost its state has nobody who may decide it: that is founding again (4.9, step 9).

- **A retired node's coming back (2026-12-27, written and tested on feature/list-chain; to be told to the coordinating session with step 2).** A node the list
  retired as SILENT joins again by itself, at once and without a restart, under the incarnation after the one it was retired with. Reason:
  nodes come and go, and the one that was cut off did not choose to go. A node that STOOD DOWN does not: only an operator's `join` brings
  it back (asked of its own founding; not kept over a restart, so it is run again then). Reason: it was told it may stop for good. The
  new incarnation needs no file of its own: the chain on disk shows the one retired. No formation is to be closed first in step 2, since
  no set is formed over the list yet; step 4 adds that. How:
  - `ChainView::incarnation` (last field): what this node's seat has, or last had; `ChainMember::show()` raises it from the seat and from
    the list's `retired` entries, the constructor's number being the floor. `question()` reads it. `Node::open_chain` passes 1 and its own
    `ListReader` pass goes; `Leaving::Ports::incarnation` becomes a function reading the view (its test keeps its two numbers).
  - `Leaving`: `_told` becomes the incarnation it was told for, and the round goes on after it, so that a node come back can leave again.
  - `Joiner`: `ended()` is false for a node retired as silent, and for one stood down once an operator said so (`_told_back`, cleared when
    listed); the founding asked is the held chain's where there is one, else `asked()` (also in `answered()`); `ask()` sends the last
    retired incarnation plus one; new `Joiner::moved()`, posted from the driver's `moved` port, begins a round where idle and not ended;
    `start()` says by `held_up` that a stood-down node waits for an operator.
  - `JoinAct`: a node of that founding that is not listed is no longer refused `retired`: it goes on to the joiner and is looked at until
    listed; its stores and the earlier-founding warning are looked at only where it holds no chain.
  - Tests in `ClusterJoin.*`: retired as silent while running, and across a restart; stood down stays out, across a restart too, and comes
    back by `join`; a founder retired as silent (it never asked anyone); retired twice; the seats' driver gets `.moved`. Changed by this:
    `AJoinRunAgainChangesNothingAndARetiredNodeIsRefused`, whose second half must now expect the rejoin. `ClusterLeaving.*`: leaves,
    rejoins, leaves again. Guide (Silence, Leaving, Joining), man page `join`, CHANGELOG.
  - Added in the writing: a node that lost its disk asks under incarnation 1 and is refused `retired`; it then fetches the chain from the
    member that refused it, which shows it the number to ask under. Reason: it could otherwise never come back under its id.
  - Its break rounds are ba1 to ba8 in build/chain-breaks.sh; jo3, jo5, ja2, le1 and le4 there were renewed for the changed code.
  - On whole nodes: `SimClusterList.AMemberRetiredWhileItWasCutOffComesBackByItself`, `SimClusterList.AMemberThatLeftStaysOutOverARestart`,
    and `NodeOperator.TheToolBringsBackANodeThatLeft`, which is also the tool's and the route's test of `join` (rounds nd2 to nd4).
- **The operator's `join` (2026-12-27, to be told to the coordinating session with step 2).** It names a peer in reach by its address and
  makes the joiner ask that peer's founding, in place of any asked before, with a warning that names the one asked before. Reason: the
  joiner waits "until told which", and a second asker beside it could ask two foundings at once. A join that ends well answers
  `already_founded`, cause `joined`. Reason: a setup step goes on only where the answer is `founded`, and never where it joined. Where the
  time passes it is `not_known` and the node goes on asking. A node of another founding is refused `already_founded`, a retired one
  `retired`, and `leave_first` is refused: leaving one founding for another comes with step 9's former members.
- **The one 192.168.0.1 in reach_upnp_test.cpp stays (the coordinating session, 2026-12-27).** Reason: it is a generic
  router address that names nothing of ours, like the other test addresses left in place.

- **History rewritten once, tags included (the maintainer, 2026-12-27, asked in this console).** "Yes, branches and tags"
  and, for the commit email clean-up held since it moves every tag, "Yes, same pass". Reason: the public repository names
  machines, private addresses and user paths, and commit ids are to change once and not twice. This grants this one
  rewrite and its force push to GitHub; the rule against force pushes stands for everything else.

- **A catching-up read under the deciding half (2026-12-27, the maintainer's rule R1 to R6 applied; the recovery rule itself
  accepted by the coordinating session 2026-12-26).** The read commits once the OTHERS that answered may decide without the
  node that is catching up. Reason: any two parts that may decide share a member, so those others meet every part that
  decided, whether or not the node was in it. So the second of two recovers from the first, the first of four needs all three
  others, another of four the first and one more, and odd sets are unchanged. A node that may decide by itself, the first of
  two or one alone, is refused at once, as no other can tell what it decided; `Attempt::needed()` is gone.
- **The operator's command is a program of its own, `dannan-operator` (2026-12-27).** `dannan-admin` writes configuration and
  `dannan-custody` works on a stopped node; this one alone speaks to a running one. An act once sent whose answer is
  missing, unreadable or unproven is `timed_out`, never a refusal: a program that took the port must not be able to say that
  nothing happened. Exits: 0 done, 1 refused or could not be asked, 2 usage, 3 the end not known.

- **A restored node's record says so for good (2026-12-27, mine, accepted by the coordinating session):** `restored` in
  `identity::ServedSpaces`, set when the node takes back the agreed sequence, when the record keeps only the names that
  have recovered. While it is set, a space the record does not name recovers before it is named and votes, and is never
  `fresh()`. Reason: what was served between the copy and the restore cannot be known, so no unnamed space may be taken
  for new; the names then mean exactly "may vote". Cost: such a node recovers each space on its first serving for the
  identity's life, and a cluster of one needs the operator's statement.
- **The operator's loopback route (2026-12-27, this session's, accepted by the coordinating session; its serving half written).** The design's 3.12 as built: a desk
  that knows no transport, and a thin HTTP adapter over it on the node's own listener on the loopback address, any port, the
  port written in the state directory (`cluster/operator-port`).
  - The caller signs, under a label of its own, the node's id, the challenge, the act's system and name, the request's bytes
    and the deadline, whole: a signature is good for that one act alone.
  - A challenge is good once, for 30 seconds. The node keeps nothing for one it gives (it carries its time under a code only
    this run of the node can make), and remembers only those a proven caller has used: no other process can fill it.
  - The node signs its answer too, over the challenge, under another label: another process that has taken a stopped node's
    port cannot pass off a false answer.
  - The key is the custody's node key. A node may have no custody; it then keeps a key for this route alone in its state
    directory, mode 0600. Both are of the Suite's identity algorithm (ML-DSA-65 as shipped), not Ed25519 as the design's 3.12
    says: one path, and post-quantum is not weakened for brevity. The design's words are corrected with this. Either way the
    operator is whoever can read the node's key.
  - Written with its tests, all uncompiled (2026-12-27, `cluster_operator_route_test.cpp`): `cluster/operator_acts` (the acts' names and wire forms), `cluster/operator_route` (a
    GET gives the challenge, a POST runs an act; the bodies are the desk's wire forms, and every answer the desk gives goes out as
    200, since its fault is inside what is signed), `cluster/operator_caller` (`cluster::Operator` over `http::Requester`). The
    caller believes no answer whose signature does not verify: once an act was sent, that is `timed_out` (its end is not known),
    never a refusal. Reason: a process that took the port must not be able to say "nothing happened".
  - Next: in `node.cpp` the loopback server, `cluster/operator-port`, the fallback key
    file (0600), `found-here` registered (its act given a little less than the deadline, so its own word comes before the desk's),
    then `join`, the tool, docs and CHANGELOG.
  - The node's part (2026-12-27, written in `node.cpp`: `open_operator_desk`, `serve_operator`; not compiled): the desk is made in every node, but the
    server, its listener (127.0.0.1, port 0) and the port file only where `NodeConfig::schedule` is unset, since a simulated node
    opens no socket; the server starts at the end of `start()`, after the joiner and the silence watch, and stops first in
    `stop()`, before what its acts use. The key is the custody's where there is one, else `cluster/operator-key` (PKCS#8, 0600),
    made once with `durable_create_file` and kept. Reason: a node without custody has no key on disk that an operator could
    prove itself with, and the same check then serves both.
  - The tool is a command of its own, `dannan-operator`, in dannan-tools. Reason: `dannan-admin` makes lines for a node's
    configuration and `dannan-custody` works on a stopped node; this one alone speaks to a running node.
  - Dannan's own acts and the hosts' are registered alike; `acts` lists them, to the operator only. Those acts of
    `cluster::Operator` that later steps build answer `not_found` by name until then; no release falls between.
- **The founding at each start, for a kind that keeps nothing on disk (2026-12-27, this session's; written).** R27's
  flag is a setting of the node, `NodeConfig::found_at_each_start`, off unless asked for, which its host's start command sets.
  With any seed peer configured the start is refused, `std::invalid_argument`. At the end of `Node::start` it runs the same found
  act, so every refusal of that act stands (a founded peer in reach, stores held), logged with the peer or the stores named;
  "already founded" is no fault. No second founding path. Still owed for that kind: a node back under its old id gives no vote
  until a new incarnation of it is decided without it (the design, 4.4).
- **Marking silent, returning and retiring (2026-12-27, this session's, accepted by the coordinating session; written with 21 tests).**
  The design's 4.5, steps 1 to 3. Files `dannan/cluster/silence.{h,cpp}`, tests `cluster_silence_test.cpp`, class `SilenceWatch`,
  built in `Node::open_chain` beside the joiner, started after the driver and stopped before it.
  - Heard: the driver tells a new port `heard(node)` of each question or step answered by a member or asked by it. Nothing
    else counts, gossip least of all.
  - Messages `chain_silence` 42 and `chain_silence_reply` 129: founding, node and incarnation asked about; the answer is
    heard, not heard, or cannot say, with how long it has been silent there. Another founding, or a seat the answerer's list
    does not show, is "cannot say".
  - Each member's count begins when this node first saw that seat listed, so a node just started cannot say for `dead_after`.
    A node whose own rounds stopped for longer than a heartbeat and half of `dead_after` counts as just started. Reason: the
    first of two, paused and woken, would else mark the second silent alone, on its own absence.
  - Marked when none that answered has heard it and those that have not are a deciding half; `since` is taken from the
    shortest silence told. The subject itself is not asked. The rule is judged again for each version the driver offers.
  - Retired the same way, over a list that shows the same mark, with automatic retire on, once the notice time has run on
    this node's own clock since it saw the mark OR last heard the member, whichever is later. This refines 4.5's "a member
    that has heard X since does not propose it". Reason: taken to the letter, the first of two that heard X once more, X then
    dying before it returned, could never retire it. A restart begins the notice time again.
  - `returned` is proposed by the member itself, whenever its own list shows it silent, and by no other.
  - A cluster is founded with automatic retire on (R1-6) and a notice time equal to `dead_after`, kept only if the gate
    measures no false retire under load; both are settings of the list, changed there.
  - Not in it: `leaving` and standing down (with the operator's route), a retired node's joining again, holds.
- **Joining, a new node's half (2026-12-27, this session's, accepted by the coordinating session; WRITTEN,
  f09b585b on feature/list-chain, not yet built).** Files
  `dannan/cluster/join.{h,cpp}`, tests `dannan/test/cluster_join_test.cpp`. One message, `chain_join` 41, reply
  `chain_join_reply` 128 (100 to 127 are taken; core types run on below the hosted ones). The ask: the contract version,
  the founding asked, a `joined` change as change.h encodes it, and the time given. Two classes, no wider:
  - `JoinDesk`, on a member: refuses `not_founded`, `other_founding` (naming its own), `version_refused`, `not_a_member`
    where it is none itself, `retired` for an incarnation not above the retired one; else has the change decided through the
    driver. A node the list shows already under that incarnation is answered as taken: asking twice makes one record.
  - `Joiner`, on a node that holds nothing: asks its peers which founding they hold at each heartbeat, writes the one it
    will ask durably (`state/cluster/joining`) before it asks, asks a member that holds it, then fetches the chain from
    that member. A restart asks the same one. It ends when a chain is held.
  - Where its peers hold two foundings and it has asked none, it asks neither and names both for the operator: choosing by
    chance would put a node in the wrong cluster.
  - A node with stores of an earlier version rests, since no founding lists it before step 9 (founding over). So today's
    nodes and the simulator's send nothing new.
  - `FoundAct`'s `joining` port is the joiner's `asked()`. The operator's `join` by address comes with the route; a founding
    made over the one asked, and former members, come with step 9; a retired node's joining again with retiring.
- **What a node itself names as stores of an earlier version (2026-12-27, this session's, accepted by the coordinating
  session; written on feature/list-chain, not built).** `Node::open_chain`'s `stores` port names: the old founding record where one is held
  (`agree::Founding::record()`, kept under state/agreement/genesis); every space in the served-spaces record
  (`identity::load_served_spaces`), since a space is named there, durably, before this node's id first votes in it, hosts'
  spaces included; and an id with no served-spaces record at all, which comes from an older build and has an unknown past.
  A configured agreement set is named too, since the roster is founded in it as the node starts; the roster's own store is
  not looked at, as its journal file is made at each open and its being there says nothing. Hosts' other stores (Dagda's) name themselves once they are bound through the contract (steps 5
  and 7). Reason: the design refuses `holds_stores` for a store from an older version, bound or not, and these records
  are the only ones that outlive the store itself.
  The simulator writes an id and no record, so its nodes read as older ones: `SimClusterList.*` write the empty record first.
- **How the found act answers (2026-12-27, this session's, accepted by the coordinating session):**
  - A silent configured peer counts as not in reach and does not stop the act; a peer that holds any founding does, and is
    named. Reason: a first node is founded before its peers are up.
  - A deadline that passes while peers are asked answers `unavailable` and the act then never writes; once the record is
    handed over it answers `timed_out` with `not_known`. Reason: the operator must know whether the node may be founded.
  - A disk that fails to keep the record is `not_known` too: the record may be there after a restart.
  - The record goes in through the driver's strand, not the member alone. Reason: the driver's view would otherwise be stale,
    and two acts at once are put in order there.
  - A node its list does not show is told `joined`, not `founded`: a setup step goes on only where this node founded.

- **`no_space_named`, a new refusal reason, Dagda's half alone (2026-12-27, asked by Dagda):** last in `dannan/cluster/reason.h`; landed,
  130851d2. Reason: the coordinating session ruled that an object put which neither names the heads space it is for nor says that
  it is kept for the grace time only is refused by name.

- **2026-12-26, the administrators' routes (this session's, writing them).** All at `<service>:admin`: list, one, add, edit,
  remove. The version is the store's own bytes, so its tag is their hex; `If-Held` guards a change (412
  `<service>.not_held`), never `If-Match`, since the data is merged. The version is taken before the password is hashed, so
  a change meanwhile is a conflict and is not written over. A record this version cannot read is 409 `<service>.unreadable`.
  A removal this node has not read back answers 200 with `in_force_here` false, not 204, which would say it is over here.
  `refuse_plain` is checked before the body is read, so a password that will not be taken is never in memory. Hashes at once
  are bounded by the hashing executor's threads, with no second bound. Step-up is a host's option, off by default, and
  nothing refuses removing the last administrator or oneself: no nanny code.
- **2026-12-26, no new event for a member's reach (answered to the coordinating session, for Dagda and a host).**
  `Nodes::watch` already tells `joined` and `left`, heard of within `dead_after` directly or by gossip. Losing only the direct
  route is `directly_reachable()`, a read; an event for it waits for a host's real case. "Back and caught up" is Dagda's.
- **2026-12-26, the buffer pool's idle buffers are reclaimable, and shed for a waiter of any class (this session's, writing
  (g5)).** As durable speculative bytes they filled speculative's floor with nothing in use. They keep out of foreground's and
  loader's reserves as before, since a caller that never waits never has them shed. `try_acquire_or_notify()` now asks for
  shedding before it keeps a retry, so idle buffers cannot hold up a session's reassembly; the cost, in the NOTICE, is that
  shed callbacks run on its caller's thread, so it is called under no lock that one of them takes.
- **2026-12-26, a gate charges the time a burst used, to the nanosecond (this session's, writing (g5)).** It charged at least
  1 ms, so short background tasks had about 0.05% of the time under foreground, not their share. No test pinned the 1 ms.
  ACCEPTED by the coordinating session, on condition that a flood of bursts too short to measure still leaves foreground its
  share, tested both ways. So a burst is charged at least 1 microsecond, about what taking a turn costs. The flood test's red
  is owed, by a break that takes the least charge away.
- **2026-12-26, the memory floors give way to foreground's largest message (this session's, writing (g5)).** Foreground may
  never hold what the floors keep, so a rise to the bound could have a large message refused for good. Both floors are made
  smaller in proportion until `session_limits.max_message_bytes` fits; a ledger too small for that message anyway gives it no
  heed. Chosen over refusing the configuration, which would stop nodes that start today. `Budget::declare` judges a unit
  against the floors at the bound, so a unit accepted at the start fits whatever is asked for later. ACCEPTED by the
  coordinating session, on condition that it is never silent: a warning at the start names the configured and the effective
  floors, at the configured shares and at the bound, and the effective ones show wherever the configuration can be read.
- **2026-12-26, how the shares reach what divides by them (this session's, writing (g5)).** Shares are thousandths; neither
  may be 0, and the bound is under 1000, since at the whole foreground would stop. `changed` is called under the shares' own
  lock, so two changes are never told out of order. A gate keeps its configured weights while they give a class more than its
  share; the default 95 to 5 is under the tenth, so by default the gates' background time doubles: said in the NOTICE.
- **2026-12-26, the three projects carry on until nothing is left (the maintainer, relayed by the coordinating session: "No
  need for CLEAR. Dannan, Dagda and Ilmarinen are to continue until there is no work to do.").** Each step is committed,
  merged and pushed as it lands, and the next begins without asking. A tag still needs his fresh yes.
- **2026-12-26, agents may commit, merge and push (the maintainer, relayed by the coordinating session: "No. Agents may
  commit, merge and push.").** Work lands on develop and goes to both remotes as it is ready, after the review steps already
  agreed: the cause to the coordinating session before a mend, the gate before develop. A tag still needs his fresh yes.
- **2026-12-26, a replica that answers that it is behind gets the full round next time (the coordinating session's word).**
  The fast path left a replica that missed one commit behind for ever: it refuses each later base and nothing falls back
  (shown for two and three replicas). When a replica answers a fast-path accept with that refusal, a late answer included,
  the proposer forgets its kept entry, so its next change to those names goes the full way. A replica merely down costs
  nothing. No 0.15 fix: nothing committed is lost, and the one release carries it. A KNOWN FAULT of the 0.15 line until then.
- **2026-12-26, (g6) is mended in the simulated network alone** (the coordinating session's word): flip B and the real-client
  test, no library change. Ilmarinen is told the cause when it lands.
- **2026-12-26, agreement's prepare, accept, fetch and their replies may travel in any class, from wire 4.** (g5)'s accepted
  design lets a read or a catch-up be named background work, and said no wire step was needed as every message carries its
  class. A receiver refuses those messages in any class but control, so the rule is opened in wire 4, which has not shipped;
  after 0.16.0 it would need a wire of its own. Purges, settles, notices and foundings stay control's.
- **Levelling is cut into several keeps (2026-12-26, to Dagda, tested first at step 5).** One keep with the decided mark,
  then the registers under two settings (most registers, most value bytes; one register over it goes alone), then a last one that
  changes `held_as` and `state_of`. Between, the member neither votes in that formation nor counts as holding its state,
  and a crash starts the levelling again. Reason: one step over all of a set's keys has no bound in a store.
- **The store never clears on its own; rounds asked of it are as stored (2026-12-26, to Dagda).** The engine finds names
  by `branch()` and `removals()` and keeps an empty state for each, with `promised` left set where the promise is of
  the new formation. `value(round)` and `Register::base` name `Register::accepted` as loaded, never the mark's round.
- **A test's set of two has a known first member (2026-12-26).** Node ids are random, and by the deciding rule the lower
  of two decides, so a test that does not fix the order passes or fails by luck. A set of two may also answer a change
  as made while only its first member holds it; the second is still sent its copy, and a test waits for that copy.
- **Who finishes a step left half done (2026-12-26).** Any member that sees a vote out of its newest version gives the
  proposer between one and two heartbeats, at random, then completes the step itself. Reason: 4.6 asks this of a member
  whose lease cannot be renewed; doing it always needs no lease, is safe by the step's own count, and leaves nothing
  half done where no one happens to want a change.
- **The chain has two messages (2026-12-26).** A step's ask, and the fence's question of 4.6 asked at each heartbeat. The
  question also spreads records and acknowledges versions, so there is no message to fetch or to announce a record: a
  node that has learnt a record asks at once, and one asked by a node ahead of it asks back. Pacing counts the same
  acknowledgement as the fence. An answer carries at most 1 MiB of records, one at least. Reason: one way for a record
  to travel is one way to check, and a chain that grows for ever must not be sent whole.
- **A change that would not read back is refused before it is proposed (2026-12-26).** `encode_change` reads its own
  bytes and throws where they differ from the change (a text over 65536 bytes, say). Reason: a voter never refuses a
  record for what it says, so a chosen record that nobody can read would stop the list on every node for good.
- **Reading the chain is total (2026-12-26).** A record that does not fit the list before it (retired twice, joined
  under an incarnation already retired, a hold ended that is not there) keeps its place in the chain and has no effect,
  and does not move the placement version. Reason: a voter never refuses a record for what it says, so every node must
  read any record alike. A record of a kind this build does not know stops the list at the version before it, and the
  node says which (`ListReader::unread`): it must not place by a list it has only partly read.
- **Placement reads every per-system field but the stored format (2026-12-26).** Reason: the design says a `system`
  record moves placement "if it changes a field placement reads"; who can read a format is a matter of capabilities
  (4.11), and an upgrade of a format should not restart repair. To be held against 4.11 when step 4 is built.
- **A member whose chain differs is named, and does not end a step (2026-12-26).** It is not counted, the operator is
  told, and the rest go on where they are a deciding half. Reason: the step is safe by its own count, and otherwise one
  damaged member would stop every change of the list.
- **A damaged chain file is refused whole; only an entry cut short at its end is dropped (2026-12-26).** Reason: an
  entry cut short was never answered on, while any other damage may be a vote given, and a member that has forgotten a
  vote must not vote. Opening writes the file afresh, because a sync that succeeds after one that failed proves nothing.
- **A removal also stops the setting it came from (2026-12-26, entry 135; sent to the hosts).** Removing an administrator or a
  token writes, in the same change, an ordinary record that the setting of that name or token hash is stopped, under
  a key made from the kind and the name or hash alone. Reason: without it a cluster founded again, or a node that
  never saw the removal, would seed the removed name from its own setting. The cost: a removed name never works from a
  setting again, with a new password either.
- **A set's first member is not recorded in the set (2026-12-26).** `ReplicaSet::nodes` has one order on every node
  (by id, until the list gives it with formations at step 5), and its first breaks an even tie. A field of its own
  would change the store port now and again at step 5, which the design rules out. A node of an earlier version counts
  otherwise (its recovery and paging can miss an exact half), so build step 1 reaches `develop` only with the founding
  that keeps such nodes out: a cluster on contract 2 is founded anew, and another founding is refused at the
  handshake. No patch of 0.15 may carry it.

- **2026-12-26, break-glass (the maintainer's ruling, relayed by the coordinating session):** "Removal stops it". A
  node's own setting that names a removed administrator grants nothing there once the removal has reached the node; a
  cut-off node honours it until then. Reason: a removal that a file on one node undoes is not final.

- **2026-12-26, a hand-over's ballots (this session's, on Mimir's finding):** a value a former member brings carries the
  ballot it was accepted under, and the hand-over orders the values of one key by formation, then ballot. Reason: two
  members can bring one version, one proposed only and one decided, and without the ballot an acknowledged write can lose.

- **2026-12-26, a transaction's lost verdict (this session's, to be put to Kvasir):** a transaction's reference names
  the formation it was made in, and a record not found after its set opened again with a loss newer than that
  answers `lost`, not `aborted`. Reason: the lost record may have said committed, and undoing one half of a committed
  transaction is worse than leaving it; the engine resolves nothing there and the host decides.

- **2026-12-26, a node's setting beside the cluster's administrators (this session's).** Where the cluster holds an administrator
  of a setting's name or token, the record signs in and the setting does not, so an old password in a file never outlives a
  change made in the cluster; break-glass takes a name of its own. A setting that cannot be used, or repeats another, is
  passed over and named, never thrown on: both `reload()`s keep their last list when they throw, which would keep a removed
  administrator in force.

- **2026-12-26, what the kit writes in the administrators' space (this session's).** An administrator under
  `administrator/<128 random bits>`; a stopped setting under a key of the kind and the name or token's hash alone, which stops
  whatever its value, so a value from a newer version stops too; the seed's judgement and "seeded" under two fixed keys.
  Values are JSON with a version: an unknown field is passed over and kept by an edit, an unknown version grants nothing.
  Reason: nodes of two versions share the space, and a field that takes a right away must never be ignored.

- **2026-12-26, break-glass is told to the cluster by an advert (this session's).** Each node advertises, for each hosted
  system by name, whom its own settings sign in, and withdraws it when they sign in nobody. Reason: adverts already reach
  every node, last as long as the node's record, and need no store, which is what may be broken when break-glass is used. It
  holds names only, no secret, counts what does not fit in 1 KiB, and an advert this version cannot read is shown as such.
  The host sets it, from `ClusterAdministrators`' `changed`: the kit's object is not handed the node for one line.
- **2026-12-26, how `ClusterAdministrators::seed` works (this session's, from the design's 3.8).** Two changes: the judgement
  first, then the administrators and the "seeded" mark together, so a run cut short goes on by the judgement it wrote and
  never judges again. An old state whose administrators were all removed counts as one that held them, since a seed from
  settings would not know which names were stopped. The caller says what the old state held, and answers for running it only on
  the node that ran the founding act: the kit cannot tell a restored node, so it says so and does not refuse.
- **2026-12-26, what `ClusterAdministrators` refuses (this session's).** An edit cannot change a username or a token: once no
  record had the old name, a node's own setting of it would grant again, so a new name is one added and the old one removed.
  An administrator whose record this version cannot read is neither edited nor removed: an edit would lose what the record
  holds, and a removal could not say which setting to stop, against the maintainer's "Removal stops it". Nobody signs in before
  the store's first read, a node's own settings included, since one of them may have been stopped; a store that fails later
  leaves the last copy in force and is asked again each second.
- **2026-12-26, `UserStore` is a port over entries, and today's synchronous port becomes `ConfiguredUsers` (this session's).**
  `UserStore` (`dannan/admin/user_store.h`) reads this node's whole copy, makes one change of several writes whole, and
  says when the copy changed; entries are a key and bytes, which the kit makes and reads. A remove of a key this node
  never held succeeds and is named in the answer, since that entry may stand elsewhere (Dagda); how many members are sought is
  the adapter's, a majority being enough, and the change goes on to every member after the answer. Reasons: a removal and the
  record that stops a setting are one change; Dagda's condition is that the adapter holds no policy; and a user's form can
  change with no change to the adapter. A write short of its spread at the deadline is a success that says so. The old
  `UserStore` was in no release; it is a node's own settings, the break-glass, so it keeps its shape under a name that says so.

- **2026-12-26, the administrators' seed (entries 124 and 128, from the hosts' conditions; this session's wording, on
  its way to the hosts):** only the node that ran the founding act seeds, and never of itself once restored or its
  stores lost, since a second seeding's new stamps would beat later edits; an operator starts it then. A seeded id
  comes from the founding's id and the sign-in name, since a place in an edited file would give one id to two people.
  Administrators held before an upgrade in any form stop the seed and are carried over once, by that same node (Macha,
  Manannan; entry 132).

- **2026-12-26, administrators (the maintainer's ruling, relayed by the coordinating session).** Removing one is final:
  a record under a random id, whose removal beats any later edit; adding the person again makes a new id. The kit's
  administrators space holds nothing else that is removed, because the store's policy of keeping markers covers the
  whole space (Dagda). The seed is written once, at founding (Mimir), under ids derived from the founding's id.
  Reason: a seed read at every start brings a removed administrator back. Break-glass stays a node's own.
- **2026-12-26, the eighth pass over the cluster draft.** A name's claim is also given up when the thing asks for no
  name; versions compare with three answers and "cannot say" frees nothing; decided answers carry the lease wait
  still running (Ath), a field owed in the contract's headers.
- **2026-12-26, the found-over answer checked at 0.12.4 and 0.13.1, by reading.** Neither build sweeps the state
  directory, so the new build's files beside theirs are left alone.
- **2026-12-26, the seventh pass over the cluster draft.** Any node may give up a renamed thing's old claim, by a
  one-key compare: the claim's value carries the version of the field that asked, and the node's copy must cover a
  later version, ask for no such name, and have its new name decided (Aonbharr's proposal; the last two conditions
  are this session's). Reason: only the node that made the change knew the claim could go, so its loss held a name
  for ever; and "later" alone would free the old name before the new one is won. An absent thing frees nothing,
  only its removal's marker does. No removal's record is dropped between the decision that ends a seat and the end
  of the opening that replaces it, and a carried store counts as state only where the old formation could not
  consent (Dagda). A node adopting a newer founding may have its state chosen only for a set no formation has opened
  since that founding. Reason: it may hold the only copy; where a set has opened, a removal may have been dropped.
- **2026-12-26, Lir's administrators (relayed by the coordinating session as the maintainer's ruling).** They live in
  a merged space, the later write wins; a removal reaches a cut-off side when the sides meet, and that gap is
  documented. The port they are read through stays Dannan's, extended after the admin routing and page base.

- **2026-12-26, the sixth pass over the cluster draft (the hosts' conditions).** "Seen to hold a removal" is of one
  incarnation of a member and ends with it (Mimir), and a new incarnation's seat starts from what its opening gives
  it, its old store answering no ask and no promise. Reason: Mimir's condition alone leaves the case where the
  others dropped the record first, since a member may take a value at or below its floor in the answer to an ask of
  its own, and a restored member would give it the removed one. Any end of the wait after a change was sent is
  `timed_out` with `not_known`; `cancelled` is only before anything was sent. Reason: a caller branches on one word
  for "it may yet land" (Ath, Macha). What a returning node brings is late by its position against the dropped
  frontier, never by its time away (Manannan, Dagda). Reason: position is what says a removal can be undone.

- **2026-12-26, a host may register its own acts on the operator's loopback route (the maintainer's ruling, relayed
  by the coordinating session, 16:52Z).** The host names them at start and the node routes them behind the check
  of the node's key. Reason: a waiting node holds its state directory, so no second process can open it, and a
  host's command (Ath's `volume create`, `keep` and `end`) needs the same way in as the node's own acts.

- **2026-12-26, the fifth pass over the cluster draft (Dagda's read of the fourth; design 4.7, not built until the
  model passes).** Four rules of a removal's record change, each on a schedule Dagda worked by hand. One: "holds
  the removal" and "stands past it" are by ballot, never by count (the record at the decided ballot or above; a
  value or a whole offer accepted above it); a lower-ballot copy and an offer not yet whole are not counted, and a
  member drops only a record it knows decided. Reason: either copy can be replaced or put back, and the removed
  value then comes back. Two: a record is offered together with the members its holder has seen hold it. Reason:
  without it one restart sends the record round the members for ever. Three: the answer to a close carries the
  records, and the opener counts a record as "nothing" at its ballot. Reason: else an opening decides a removed
  value again. Four: a key read and not changed is named by its decided state, a value or "nothing held", and
  "nothing held" is one kind, held by a member with nothing at the key or with a record there. Reason: a member
  cannot tell a record it dropped from one it never held, and "dropped everywhere" cannot be known without every
  member; this replaces the three kinds decided earlier the same day. It is reasoned by hand only (the offer's
  read is its prepare, so a decided value is seen by the half that reads) and is the rule the model is told to
  break first. A host that must tell "removed" from "never written" writes a value of its own.

- **2026-12-26, the old build opens over what the new build writes (the found-over revert; answered to the
  coordinating session).** Two rules for the build. One: the binding and every other record of the new founding
  (the list's chain, the fence, formations) are files of their own under names no released build opens. Two: until
  the separate layout move the new build does not rewrite, rename or remove a file the old build owns (the node's
  key, the roster's state, the agreed sequence); it reads them at the act and writes beside them. Reason: the
  maintainer's "Acceptable, keep newer aside" needs a node put back to the old build to find its state as at the
  act; the released library opens its state files by name and never lists its state directory (read in the
  present tree, not at the 0.14.1 tag; the proof on a copy is the check). The found act's tests (step 2) hold it:
  the old readers open a directory the new build has written, as it stood at the act. The stores are Dagda's.

- **2026-12-26, the web standard's codes and the short spread (relayed by the coordinating session as the
  maintainer's words: "Contract wins, with explanations in standard form in the error body"; "Both").** The admin
  kit's statuses stay as they are (`409 no_majority`, not made; `503 busy` and `unavailable`, not made;
  `503 timed_out` and `short_of_majority`, may have been made), and every error body explains itself: a `message`
  for a person and the facts beside `code`. A real tag in `If-Match` on a merged object is `400 invalid`, the
  message naming `If-Held`. A merged write short of its spread still succeeds and reports held and sought twice, in
  a response header set by the kit and exposed through CORS, and in a field of the body; the kit fixes both names
  once for every service. The coordinating session's own reading, not the maintainer's word: such an answer is
  never 204. Reason: one contract for every service, and a client that reads only headers or only bodies is told.
- **2026-12-26, a key read and not changed (Dagda's third objection to draft 4g; the choice is this session's).** A
  member whose count at that key is not the offer's does not accept the offer until it holds the value at that
  count; and since two values offered for one count may both be held, the offer names the digest of the decided
  state its proposer read (its kind: nothing, a value or a removal; the count; the bytes), and a value only
  accepted is not held for this rule (Dagda agreed and added the kinds). The other mend, the offer carrying the value its proposer read, is not taken. Reason: it would put every
  value read on the wire in every offer, and Dannan does not move data it need not; this one costs only progress
  at a member that is behind, a decided value is held by a deciding half, and a member behind catches up by the
  passing on it already does. Unproven until the model, which gets a deliberate break for it.
- **2026-12-26, the removal record's drop does not read the floors (Dagda's first and second objections; Dagda
  withdrew its own sentence).** A member drops the record only when every member of the formation holds the
  removal or stands past it at that key; a member once seen to hold it counts from then on; a member that holds
  nothing at the key is not counted and takes the record when offered. The telling compares the records held
  beside the summaries, since a record is outside the summary. Reason: the floors are one for the set, so another
  key's dropped record raises them and they say nothing of this key; Dagda's schedule brings a removed value back.
  The model checks it over two keys of one set.

- **One release line, on the second contract version (the maintainer through the coordinating session,
  2026-12-26: "4f line replaces them").** No separate 0.16.0 of this project or 0.9.0 of Dagda is cut; hosts ship
  once, on the second contract version. Fixes to what runs today still land on develop. Reason: his, so that
  hosts move once.
- **A fixed domain declared while a member is cut off (the maintainer through the coordinating session,
  2026-12-26: "Refuse by name").** The cut-off member refuses a plain write to that domain by name until the
  decided identity record reaches it; a named exception to "a cut-off member keeps taking merged writes". It was
  the one point draft 4g left open (the design's 3.1, the safety review's P8) and goes into 4g.
- **How a name finds its set (this session, 2026-12-26, in draft 4g; it restates what 0.16.0 does).** A register
  table's slot count is fixed at birth; a name's slot is a fixed function of the name and the count, the engine's
  own or the host's scheme, whose label stands in the birth entry beside the count (an open with another meets
  `options_differ`); the set is the place of that slot; a host's transaction record is a register like any other
  in the slot its own name falls in. Reason: the design said each set votes for itself and never said which set a
  name is in; code cannot stand in an entry, so the label does.
- **Four sentences of the several-keys rule added to draft 4g as this session's wording, unproven until the model
  tests each by a deliberate break (2026-12-26).** A removal's record is dropped only at both floors; a key read
  and not changed is a key of the offer, taken under its ballot; an offer is also known decided by a value that
  names it; a learning raises the member's promise. Reason: the model's design could not state its invariants
  without them.
- **Two refusal names for Dagda's half (this session with Dagda, 2026-12-26).** `no_entry` (an operation names a
  domain the node holds no catalogue entry for; names the domain) and `no_such_class` (a write or a reference
  names a class its domain was not born with; names the class) join the contract's reasons, last, as Dagda's half
  alone. Reason: each names a refusal the design already makes, and Dagda's header was answering one that was not
  in the one list. They are in the working tree of feature/contract-2 with the header tests, not yet committed.
- **How the model of the several-keys rule is made (this session, 2026-12-26; the maintainer ruled only that a
  model must pass before the rule is built).** A hand-written exhaustive explorer in C++20, one tool under an
  option that is off by default, run on the build cluster and as a hosted CI step. It stores whole states, not
  hashes. Its universe is small on purpose: three members (a deciding half of two), two keys, three rounds (a few
  runs with four), every assignment of six kinds of change to the rounds, with accepts and learnings delivered
  late and repeatedly, closes and one lost seat. It checks, in every state, that decided values at a key rise by
  ancestry, that no offer is decided at some of its keys only, that a member holds an offer at all its keys or
  none, that the orders of decided offers agree across keys, that a whole copy is a decided one, and the opening
  as a predicate over every set that may close. Each named case of the design's section 9 is shown covered by a
  deliberate break of the rule that must give a counter-example. Reasons: no new dependency (a model checker
  would be one, and its language a second statement of the rule to keep true); whole states so a pass is exact;
  the breaks because a model that finds nothing proves nothing until it is seen to find. It leaves out the
  opening's own protocol, the cap on names and changes over several sets, and its report says so.
- **The admin kit's `If-Held` (this session, 2026-12-26, from web standard 1.5).** `Call::if_held(held)`: no
  header goes on; a header naming exactly the version held goes on; anything else (a weak tag, `*`, a list, an
  empty tag, or the node holding nothing) is 412 `<service>.not_held`. Additive; `If-Held` joins the preflight's
  allowed headers. Open with the coordinating session: `no_majority` is 409 in the kit and 503 in the standard.
- **Who founds, the split guard, and (u1)'s wait (the maintainer, 2026-12-25, by AskUserQuestion).** (1) "Hosts decide":
  Dannan never calls Founding::found() by itself and gets no admin route for it; a host founds by one explicit act.
  (2) "No, document it": no majority-of-members() guard on the act in 0.16.0; docs/guide/founding.md states plainly
  that two sides each past dead_after can found two clusters. (3) (u1) grows: while unfounded, the roster driver
  and the served gate wait on the founding record's adoption (an event), no timer; the timed retry only once
  founded. Reason: the host knows when its whole set is present; a guard was judged not worth it for 0.16.0; a
  timer that cannot succeed until an event is the real fault (Aonbharr, from the trial's 403 lines in 7 minutes).
  OPEN, sent to the maintainer through the coordinating session: (a) a configured node answering found_fetch with
  a record built from its set (a joiner with no genesis into a configured cluster adopts nothing today, founding.cpp:
  862-866, 403; the placement paper's line 180 claim is wrong for that case); (b) part 3's majority grants naming
  the roster version, a grant at an older version refused (Dagda's members() reading, confirmed: node.cpp:273 reads
  the local AgreedRoster, fed only by joins seen and local retire/stand_down).
  Mimir's test cases for (a), if ruled: the same set in another order or with a node repeated gives the same record
  and id on each configured node; two configured nodes that differ on the set or slot count give the joiner a clear
  refusal, not the first answer.
  Dagda's point for (b): a wiped node that has heard nobody holds no roster version at all, so (b) must also refuse
  to count a majority until the node holds a founded roster (the recover() rule); a host that never founds stays
  exposed, and Dagda's docs say so. Dagda's forced red: dagda e8f09f3e0, feature/member-count-red.

- **The acceptor-clock contract in 0.16.0 (the coordinating session, 2026-12-25 18:00Z, for Mimir).** agreement.h
  states that an acceptor's votes never depend on its wall clock, with a stepped test; its own branch after (s1).
  Why: true on develop already (the acceptor paths read no clock, HLC or readiness), Mimir's write path rests on it,
  and a stated contract with a test keeps it true; no behaviour change, so it cannot hold the tag.
- **(5d) cluster-wide admin-kit sessions go in 0.17.0 (the maintainer, 2026-12-25, "Yes, in 0.17.0", relayed by
  the coordinating session).** Sealed sessions any member verifies (a post-quantum key derived from the cluster
  secret, behind the crypto ports), a revocation register in a Dannan space, lockout per node and stated, and the
  POST /session 403 by the corrected Origin rule. Why: password sign-on breaks behind a name any member answers; it
  changes the kit's API, so not in a patch, and nothing is built before 0.16.0 is done.
- **One claim-board wait at a time (the coordinating session, 2026-12-25).** A second wait under another --name
  replaces the first (a board fault, for board 0.8.0). Why: until that is fixed, a second wait silently drops the
  first.

- 2026-12-25, the coordinating session on (p1)'s mend: a recovery's deadline is derived in one place,
  `agree::recovery_deadline(step)` = recovery_wait plus the step, never two constants that can drift apart; a
  deadline within the wait is refused at once by name (it already was, with its test). Why: recover_roster and
  the served gate each gave recover() a 10 s step deadline against an 11 s wait, so neither could ever commit.
  Every caller of Agreement::recover is listed and fixed in the served-gate branch, red first.
- 2026-12-25, the coordinating session: a guard meant to pass on the old code is shown green on the old code
  (develop without the change, the change's own assertions removed), not only red on the stubs.
- **2026-12-25, squash only after a green build and gate; a failing test never hangs (the coordinating
  session).** 87c8eb4b went onto develop before it had compiled anywhere; nothing lands before its build and gate
  are green, and a red develop is reverted at once and mended on the branch. A test's early return must end the
  test: whatever releases a held handler (a gate's opener, a promise's guard) is declared after the node, so it
  runs before the node's stop waits. A holder below its node is the same hazard as one declared after it.
- **2026-12-25, a local sanitizer run covers the whole suite (the coordinating session).** (g3)'s ASan+UBSan 50/50
  ran a chosen filter, so a leak in a SimNodes test it left out reached develop and hosted asan found it. A
  sanitizer gate run is the whole dannan_tests, configured and run as tools/ci.sh asan and tsan are
  (build/gate-remote.sh, SAN=); a filter is for hunting, never for a gate. Test callbacks' targets are declared
  before the fixture whose destruction can run them.
- **2026-12-25, the roster mark is a file beside node-id, written before the first keep (the coordinating session,
  and this session on the timing).** node-id cannot take a field without stopping a node rolled back to 0.15.0;
  "this start created the id" fails custody and the 0.15.0 upgrade. Marked at the first keep, not the open, since an
  unstarted node opens the store and answers nothing.

- **2026-12-25, the roster store's readiness follows the identity, not emptiness (the coordinating session).** A
  node that kept its id and lost its roster directory voted in the roster space from nothing (ready_if_empty,
  node.cpp:905-911), wider than the lone-genesis case. Ruled: ready-if-empty only when this start created the
  identity, decided from the identity write made durable before the store opens; otherwise recover() under the
  alone rule. Reason: a new id has answered nothing; a kept id may have, and an empty store cannot tell which.

- **The founders hole is fixed in 0.16.0, in placement part 3 (the coordinating session, 2026-12-25).** A slot no
  acceptor has recorded takes version 0 from the agreed roster at a sequence named in the founding request, the
  genesis set only before a roster is founded. Reason: founders special for ever break "No node special, no
  (permanent) role special" (2026-12-24), so it cannot ship as a documented limit.
- **The v1 key bridges stay through 0.16.x (the coordinating session for Dagda, 2026-12-25).** derive_local_v1,
  crypto::Suite::kdf_v1 and identity::cluster_key_v1 were to go in 0.16.0; they stay, for reading existing state
  only, until Dagda's v20 re-seal. They were still on develop, so nothing is restored. Reason: removing them would
  strand state sealed under them. It fits P0: the order keeps existing code, and these derive (HKDF-SHA256) for
  re-sealing only, never for anything new.
- **(g5)'s design accepted (the coordinating session, 2026-12-25).** Largest demand wins, not the sum, so one
  consumer cannot stack shares; floors per class, loader 10% and speculative 10%, with a 50% bound for the two
  together so callers keep at least half under backlog; zero refused. Reason: law 2 gives the loader a share of its
  own, and the maintainer's "up to about 50%".
- **(g6) is a 0.16.0 check, after (g4), before (g5)'s code; (5b) goes to 0.17.0 (the coordinating session,
  2026-12-25).** Reason: (g6) may be a regression since 0.14.2; (5b) blocks nobody.
- **Law 2 carries the maintainer's new wording (2026-12-25, "Carry it as written", through the coordinating
  session; d3dd1c1a).** Foreground goes first to a point: a share of CPU, bandwidth, memory and time is always kept
  for loader and speculative work, all of an idle node, rising with the backlog to a bound; the shares are options
  with documented defaults, never zero. Reason: background work must happen; (g5) is its code.
- **Fair shares for background work go into 0.16.0 as (g5), after (g4), before part 6 (the maintainer, 2026-12-25,
  through the coordinating session: "Dannan 0.16.0").** Reason: under a steady foreground the scheduler, the class
  gates and the worker pool give loader and speculative work nothing, and placement's own self-repair runs there;
  the rule is 10% of CPU, bandwidth, memory and time kept for background work, all of an idle node, up to about
  half with a backlog. API additions only.
- **A forwarded conditional forget passes a silent member, as a compare-and-set does (2026-12-25, the
  coordinating session; (g4)).** Made twice it declines over any value written between, so it can bury nothing;
  proven by a step-forced case, not argued.
- **Ath's conditional forget goes into 0.16.0 (2026-12-25, the maintainer by AskUserQuestion; Ath's ask).** The
  hole, by reading: Registers::forget passes forget_on's only_absent false, so it buries a live value unless it is
  a transaction's intent; a clear-then-forget can delete a lock another node took in between. only_absent's two
  callers collect transaction records only, so there was no other way in. Exposed through Registers and RegisterOp,
  after (g3), red first.

- **An agreement's end brings its waits forward (2026-12-25, the coordinating session; (g3)).** At ~Agreement
  every wait still booked is taken off the owner's schedule and its task posted to the core's executor at once,
  never dropped; a wait asked for after the end is posted as asked (accepted 2026-12-25, replacing "refused after
  the end": a brought-forward lock wait books again, and dropping that left calls unended); a run let go unanswered
  answers "the node is stopping" on the caller's executor; brought_forward() counts both kinds, and the sim cluster
  bounds the count after the end so a path that books on a closed core without looking fails a test. Why: calls waiting when a node goes end through their wait firing on the
  closed core (RegistersTxn.ACallWaitingWhenTheNodeGoesStillEnds, the simulations' crashes), so dropping them was a
  loss of function; bringing them forward ends those calls sooner and leaves nothing on the owner's schedule. The
  core's book arbitrates, so a task runs at most once.
- **The owner's record (2026-12-25, the coordinating session; Dagda's finding).** The newer stamp wins, or the
  owner's direct record where the held stamp is ahead of this wall; stamps are clamped to the wall plus
  RosterLimits::stamp_tolerance on observe and load. Why not "direct wins whatever the stamps": a handshake carries
  self() as of its start, so a late one undid newer gossip (the advert watch saw a value go back). Bounded
  exception: an owner whose clock runs ahead within the tolerance, until this wall passes the held stamp.
- **One schedule shape (2026-12-25, the coordinating session).** contract::Schedule returns contract::Cancel and is
  the only schedule type in the stack; Context::after returns it. Why: a schedule that keeps a closure past the
  thing it serves (the strand after its io_context, Kvasir's crash) is one class of hole; two shapes would leave one
  of them untested.

- **The served-spaces record (2026-12-24, with the coordinating session and Dagda; Hearth's question).** An
  agreement space first served on a running cluster finds no node with a freshly drawn id, so no replica could vote
  and recover() never ended. Reasons for the shape: it is a fact about the state directory, so it lives beside
  load_node_id, not in one store; a restored directory carries an older record that nothing local can tell, so the
  counter that catches it is agreed state (`served/<node id>` in the roster space), raised before the first serve so
  a later restore always meets it; adverts were not used because Membership::observe ignores copies of this node's
  own record, peers forget a node absent past forget_after, and gossip proves no majority holds anything.

- **Four more admin kit asks go in 0.16.0 (the maintainer, asked by question, 2026-12-24, each "Recommended"):**
  Anghammarad's per-request checks (Call::has_scope, demand_scope 403, demand_step_up 401 with the route's challenge);
  Aonbharr's shared error table (`internal` 500, `short_of_majority` 503 with held/needed/members, `no_majority` 409,
  evidence on refuse()); HEAD beside GET on the kit's own routes only; 404 for the manifest when there is no module.
  Reason: small, additive or contract-plain, and services porting onto the kit now need them. One branch with the
  OpenAPI change (feature/admin-kit-asks), one gate.
- **The admin kit's OpenAPI goes in 0.16.0 (the maintainer, asked by question, 2026-12-24: "0.16.0").** Reason: Aonbharr
  waits on it to move onto the kit, and the change is additive (optional JSON on RouteOptions, component schemas on
  ApiOptions, merged, not validated).
- **The hosted package job that failed on a 403 from GitHub is re-run once (the coordinating session, 2026-12-24).**
  Reason: it failed cloning dannan-boost before any build, so it is infrastructure, not a red test; a second failure is
  a finding on dannan-boost's reach from runners.
- **The clang compile step joins the gate (the coordinating session, 2026-12-24, as proposed).** Reason: a header's
  includers are compiled only by the whole tree; measured 99.2 core-minutes from empty, far less kept. Own branch and
  gate; in 0.16.0 only if ready before the tag, never delaying it.
- **The TLS groups list is checked and mended in 0.16.0, red first (the coordinating session, 2026-12-24).** Reason:
  every consumer copies Dannan's examples and fixtures; ":" in a mixed list lets a hybrid-capable peer settle for X25519.
- **The hold on develop is lifted (2026-12-24):** hosted run 51509941577 on the reds' squash ended green with every
  witness the coordinating session named. Reason: its condition, a whole green hosted run, was met.
- **A libFuzzer build leaves the C targets uninstrumented when the C compiler has no libFuzzer (2026-12-24),** with a
  status line, rather than refusing. Reason: GCC as C beside clang++ is the guide's own example and broke the build; the
  only C target is the vendored SHA-1, which links fine uninstrumented; no nanny code.
- **Aonbharr's lingering close is not taken into 0.16.0 (2026-12-24).** Reason: the maintainer's focus on 0.16.0 and
  the rule that a consumer's ask needs a proven fault and the maintainer's yes; Aonbharr says it is not urgent.

- **No code is pushed to develop while hosted run 51484642262 is pending (the coordinating session, 2026-12-24).**
  Reason: GitHub keeps one pending run a branch, so each push of code cancels the one before; three landings (the
  scope rule, the Codec, the failed-start mend) already stand on that one run, and a red would be bisected among
  three. A fourth is not added. When it ends green all three are reported done by name, with the ASan job's line
  for the failed-start test.
- **A dial ends at once at stop()'s abort and at its own timeout; the late handler only releases (the
  coordinating session's choice (i), 2026-12-24).** Reason: with a sticky mark alone, stop() and connect_timeout
  would both still wait on the system resolver; "a connect_timeout that a slow resolver can exceed is not a
  timeout". What stays the OS resolver's (Asio joining its thread at the io context's end) is stated as a limit.
- **The name resolver is an optional function in ClientOptions (this session's proposal, accepted by the
  coordinating session, 2026-12-24).** Reason: the resolve stage cannot be held from outside Asio, so no red
  for the lost abort can be forced without it; name resolution is outside the process, so it is a port by the
  IoC rule. Unset means the Asio resolver as before; an added field, nothing for a consumer to change.
- **The observation's failure crosses threads as a value, never as a shared exception, and no suppression is
  written (the coordinating session, 2026-12-24).** Reason: a suppression hides the next true report in the
  same frames; the copy is already made on the owning thread.
- **The sanitizer report's mend has no forced test of its own (the coordinating session, 2026-12-24).** Reason:
  no behaviour was wrong, so only a tsan build could show a red, and only with an annotation that defeats the
  test's own gate; after the mend nothing is shared, so such a test would guard nothing. The hosted tsan job,
  green on `LevelZero.TheNextMoveUpWaitsForTheNodesTime` and reported by name, is the witness.
- **The unbounded dial is mended in 0.16.0 only, with no 0.15.x patch (the maintainer, 2026-12-24, by question
  through the coordinating session: "0.16.0 only (Recommended)").** Reason: the exposure is narrow (a name
  resolved slower than connect_timeout, then a peer that accepts and stays silent).
- **The three hosted reds on the gate of four come before the typed kind and the sign-on (this session, 2026-12-24).**
  Reason: they stand against code already on develop that every later landing builds on, one of them a stop()
  that may hang a real host; a tag cannot be asked for over a red run, and each further landing on top makes the
  fault harder to place. Each is handled as a finding: mechanism to the coordinating session, a red seen every
  time, then the mend; no reruns of the hosted run to see whether it passes.
- **The maintainer's answers, by question, 2026-12-24 01:41Z:** the failed-start mend: "0.16.0 (Recommended)"; the
  typed kind with the committed transaction's evidence lists: "0.16.0, both (Recommended)". Reason: both grow
  installed structs, which after the tag would wait for 0.17.0; the first is a real crash, the second closes a
  contradiction with Outcome's own contract. The typed kind lands after its own gate.
- **The failed-start fault is proven without a sanitized build (the coordinating session, 2026-12-24).** Reason: the
  forced test fails on its assertion every time and the probe died by signal 7 on a release build; a cold sanitized
  build on a Pi with eight sessions queued would name nothing more. The hosted ASan job's green on the test, by
  name, is reported when the mend lands.
- **A committed transaction's evidence lists go in with the typed kind, as one change (2026-12-24).** Reason: it
  is the same growth of TxnOutcome, the commit round's lists are already at hand where the outcome is made, and a
  committed answer with empty lists contradicts Outcome's own contract. A guards-only transaction's lists are
  merged over its check rounds, flat, rather than per part: a host asks who took it, and per-part lists are a
  larger shape nobody has asked for.
- **The typed kind and the failed-start mend are built on their branches now and the maintainer is still asked
  before either lands (2026-12-24).** Reason: the coordinating session placed both in 0.16.0 and said no ask is
  needed, but the maintainer's rule to this session (2026-11-30) names him for a change a consumer asked for; a
  branch costs nothing to hold, a landing is the change.
- **The prepare-then-failed-start lifetime gap in run_node_program is mended in 0.16.0 (the coordinating
  session's ruling, 2026-12-24).** Reason: whoever makes a thing destroys it in reverse order, and the kit gives
  a host no step to do so when start fails after prepare; every host that makes its store in prepare has the
  order. Proof first: a forced test red under the address sanitizer, then the mend.
- **txn_sweep()'s pacing stays the host's in 0.16.0; owned pacing on the Registers facade is 0.17.0 (this
  session's call, asked for by the coordinating session, 2026-12-24).** Reason: a sweep needs the space's serving
  and a host's resolver, so pacing is a new piece of contract with a time port, and no host is blocked: each calls
  txn_sweep() on its own timer. The guide states the duty once for 0.16.0.
- **A typed mark of why a transaction did not commit (Epona's a and b) is recommended for 0.16.0 and waits on the
  maintainer's yes (2026-12-24).** Reason: a host can tell refused-as-made, aborted-begin-again and not-reached
  only by parsing `why`, which is a hole in the contract; the field changes two installed structs, so after the
  tag it would wait a minor; and a consumer's ask changes Dannan only with the maintainer's word.
- **The healed-node case is taken as explained by Dagda's figures, with no second run asked (2026-12-24).**
  Reason: 25143 ms after a heal at least 5000 ms into the split is the 30000 ms exchange budget to within one
  commit and 143 ms; what was not printed is said in the report, and the coordinating session may ask for it.
- **The step-up test for a principal holding `<service>:admin` goes with the sign-on's tests (2026-12-24).**
  Reason: the scope rule's gate was already running on its tree when Lugh asked what it leans on.
- **The plan is kept on develop again** (2026-12-24). While the timers branch was open the live ACTIVE.md rode on it
  and was restored onto develop at the landing. Reason: hosted CI ignores TODO/** (ci.yml, paths-ignore), so a plan
  edit pushed to develop starts no run, and one copy cannot drift from another. Edits are made in build/wt-develop.
- **The Codec's red ran on the gated tree, and its gate is its green** (2026-12-24). The tests commit was put on
  `scratch/gate-three` (equal to develop outside TODO) for the red, so the Pi's kept build is reused; the branch
  is then merged with develop and gated once, which is also its first compile and its green, and only then pushed.
  Reason: each item is gated once and nothing is run twice (the coordinating session's rule).
- **The Codec chain call's shape for 0.16.0** (the coordinating session, 2026-12-23, having read the note's draft
  1 whole): the narrow shape is accepted as Dannan's own change, since MemoryStore still applies at every keep and
  so gains no way to lose anything. On a chain fault MemoryStore counts and goes on by apply, with one WARN naming
  the space at the first fault (not per fault), so it is seen outside tests. A codec that sets chain and leaves
  the default summary is refused at construction: it cannot be right, so that is an invariant and not a nanny.
  The hardening (the accept carries the summary and length the delta leaves, checked by the acceptor at the keep)
  is written into the 0.17.0 batched round's design. **The hold** (the maintainer's ruling of that night on a
  store's loss, "accept the loss - no"): Dannan's contract may allow a store to keep without applying, but no
  durable store ships keep-on-chain-alone on trust. **Reworded by the coordinating session on reading draft 2
  (2026-12-23), which found a fourth cause** (no proposer applies its delta, so an acceptor's apply at the keep
  is all that stops a delta the owner's maker got wrong): until the hold lifts every durable store applies at
  every keep; the 0.17.0 check alone does not lift it; it lifts only when the fourth cause is also closed, by a
  rule in the 0.17.0 design that a delta has been applied by someone before a quorum can commit it, or by the
  owner's two-part written argument (its summary names one value; its delta maker cannot make a delta its apply
  refuses) read by the coordinating session and put to the maintainer. The coordinating session tells Dagda and
  Mimir; it does not hold 0.16.0.
  **For the 0.17.0 batched round's design, owed there** (build/designs/codec-chain.md, its last section): the
  accept carries, per name with a delta, the summary and length the delta leaves (`Deltas::summaries` already
  asks a value-less change for the summary; the length is new) and an acceptor checks its chain answer against
  them at the keep, need_whole on a difference; and the rule that closes the fourth cause, one of: the proposer
  applies where it holds the value, or a store option that applies at the keep unless told a peer of the quorum
  has. A wrong chain answer alone is not state lost (the value voted for is whole): the store answers
  summary(value) from the making and counts the fault.

- **The Codec chain call: "0.16.0, but design first"** (the maintainer, 2026-12-23, by interactive question, both
  costs put to him): it goes into 0.16.0 only after a written design note answering its two open questions (what a
  store that has not applied answers to prepare and adoption; need_whole when chain refuses) has been read by the
  coordinating session. Then its own landing with its own red and gate. The coordinating session, Dagda and Mimir
  are told.
- **The sign-on's settled points** (2026-12-23). The coordinating session: the shape accepted; WARN per sign-on on
  a plain listener and allow, `refuse_plain` to refuse, loopback excepted; sessions in one node's memory for
  0.16.0, its cost in the guide, a cluster-checkable session later when a service asks (it tells the maintainer);
  the per-user ceiling 30 s; lifetime, idle and max_age counted on the time source, the wall only for figures
  shown; the token's fixed prefix and FirstOf routing by prefix; a cost floor WARN; the stored forms as secrets;
  a configured user's back-off never evicted. Tir Admin, as the contract's owner: `POST` and `DELETE /session`
  outside `/api/v1/`; the manifest's optional `"password": "/session"`; `urn:dannan:acr:password`; CORS on the
  route as on the API, and the body only as `application/json`. Where the two differed (CORS on the route), the
  contract's owner rules, as the coordinating session said it would.
- **The scope rule lands on its own after the gate of four** (the coordinating session, 2026-12-23).
- **CORS on `/session`, as held by the coordinating session** (2026-12-23, no objection to the contract owner's
  ruling): only the configured allowed origins, never a wildcard and never Allow-Credentials; with no origins
  configured the route answers no cross-origin page at all (both tested); `application/json` only, else 400,
  tested with the form types a page can send without a preflight; the token stays in page memory in the console
  too. The guide says what it costs: a script on an allowed origin can put guesses to the route, bounded by the
  same back-off.
- **The gate of four builds in the tree the red runs kept** (2026-12-24, this session's, accepted by the
  coordinating session): an incremental build of the same configuration, not a clean one, because the cluster had
  fourteen sessions queued and a clean -j2 build costs about 40 minutes more; the clean build of the final tip is
  hosted CI's, and done is not reported before it ends.
- **MemoryStore is handed its logger and its space's name by its constructor** (2026-12-24, this session's, in the
  Codec note): it had neither, and the coordinating session's WARN names the space. Two trailing defaulted
  arguments; with no logger a chain fault is counted and not said. A codec with chain and no apply is not refused
  (nothing is wrong with it for this store: every delta is asked whole and chain is never asked); only chain with
  the default summary is, since that can never be right.
- **No push of code before its first compile on a Pi** (2026-12-23, this session's own means, answering the
  coordinating session): the sweep's mend reached the forge without ever compiling, because `tools/ci.sh check`
  does not compile and nothing is built on the Mac. A branch's code is committed locally, compiled on a Pi, and
  only then pushed.
- **The kit's password sign-on is 0.16.0's** (the maintainer, 2026-12-23, his choice in the coordinating session's
  interactive round, relayed: "Dannan kit, 0.16.0"): the one password sign-on for services' standalone admin pages is
  built in Dannan's admin kit, as an adapter of the Verifier port plus its sign-on route; Lir, Louhi, Mimir and
  Kvasir write none of their own (it answers his 2026-11-20 order to them for "both a username/password and Lugh").
  The design is Dannan's. The coordinating session's asks, its own words and not the maintainer's: no RSA, a password
  never logged or echoed, bounded readers, back-off per address and per user, what a signed-on session counts as for
  step-up said plainly, red first; the design note goes to it before any code, with its place in 0.16.0's order
  against the gate of four. Reason for the place: one implementation in the lowest project all four reach.
- **`<service>:admin` includes that service's other scopes, in the kit** (Tir Admin's ruling, 2026-12-23): the rule
  holds only for a route whose scope is this service's own (`<service>:` prefix); a route naming another service's
  scope is matched exactly. Reason: the contract says "of that service", and admin here must not open what another
  service's scope guards.
- **0.16.0's remaining order** (the coordinating session, 2026-12-23): JSON, (B), (A) on (B), then the timers with the
  relayed open, the wire version tests, LLMS and contended-round fairness, then Boost 1.93.0 with its matrix, the
  sanitized packages and the full matrix once; each gated once, no reruns; tell the coordinating session when all of it
  is on develop and green. Reason: planned work goes in the next minor, not a later one (the maintainer's rule). The
  fairness remedy is not designed until the coordinating session brings Mimir's write-path profile, which may land in
  the per-name round. Heads-up (2026-12-23): Mimir's gate is a standard Redis server's write rate; its trace of the
  per-name round counts about 10 thread hops and 12 to 14 whole-value copies a write, and it expects to ask, with a
  measurement and through the coordinating session, for a batched or log-shaped change in 0.17.0. The fairness remedy
  must not stand in that change's way.
  Mimir's profile (2026-12-23; mimir build/gate-results/2026-12-23-prof1/SUMMARY.md): a lone node, MemoryStore, no
  network or disk, 130 to 267 us of CPU a write against Valkey 8's 14 us; 25 to 43% of samples in malloc, free and
  memcpy; Dannan's agreement code 12% (MemoryStore load, keep and prepared; Attempt and Accept teardown; keep_last; Run
  construction): a strand, timer and Attempt per write, and whole-value copies. The batched or log-shaped round's
  design (after 0.16.0; its placement is the maintainer's, with the design in hand) carries a per-write CPU budget
  measured the same way.
  **Mimir's addition for the 0.17.0 design (2026-12-23, agreed with Dagda; nothing before 0.16.0's gate):** one more
  optional call in the store's Codec beside apply and summary: `chain(summary, length, delta) -> (summary, length)`,
  or nothing. Contract: when it answers, the delta applies to any value with that summary and length, and the answer
  is exactly summary() and the length of apply()'s result; nothing: the store reads the base and applies, as now. Why:
  DurableStore's keep of a delta reads the base whole, applies and hashes the whole result for every value over
  4 KiB, so an accept costs the value and not the delta. With it a store keeps the delta and the new summary and
  length with no read of the base; a delta that does not apply would then be found only at the next read, after the
  keep was answered durable, so the contract must be certain (Mimir holds it by a property test and a fuzz target on
  the delta's decoder). **Owed in the design:** whether prepare answers and adoption (accepted ballot, base ballot,
  delta, the summary the delta leaves) hold for a store that has not applied the delta; whether need_whole stays the
  store's answer when chain refuses and the base is not held. Dagda builds its half once the Codec has the call;
  Mimir passes the answer on.
  **Mimir's review request (2026-12-23, after 0.16.0):** sections 6 and 4.2 of mimir
  build/designs/write-path-rethink.md (at Mimir's 72b0826c): (a) a batched round, many names to one set in one message
  each way, one acceptor pass; (b) an accept carrying an operation against a base ballot, applied by the hosted system's
  function, the whole value only for catch-up; (c) no per-change strand, timer or heap Attempt, no encode, decode or
  hash for the local acceptor; (d) the batched call per peer per tick for merge runs, with the hybrid stamp; (e)
  AppliedWindow with its drop count. **Reviewed 2026-12-23** (the maintainer's "Dannan reviews now", through Mimir and
  the coordinating session), sent to both: the shape sound; (b) is mostly change_deltas() already (the operation is
  the delta, applied by the owner's AcceptorStore keep()); missing: catch-up within the same round, delta changes
  outside "done means done", no stamp, guards or transaction with deltas. The hole raised: an acceptor holds what it
  accepted, not what was chosen, so a keyspace that is both the AcceptorStore and read locally can show a write that
  never commits. (a) not atomic, a same-key chain on the fast path, per-set majorities; (c) Dannan's part of the CPU
  budget to be named, an optional summary kept to catch a divergent apply; (d) a largest value per merge run, Dannan
  moving no large data; (e) 0.17.0's. **(a) to (d) placed in 0.17.0** (the maintainer, 2026-12-23, "Both in 0.17.0"),
  the design after 0.16.0.
  **Mimir's revision 3** answers it (reads return committed state; the accepted delta kept unapplied beside the key; the
  delta is the command's effects; a chained summary; batches transport only; new (f), several names of one slot all or
  none; needed: done-means-done for deltas, guards with deltas). Answered provisionally: the adopter wants accepted
  ballot, base, delta and its summary from each prepare answer, the whole fetched from a holder; the chained summary is
  acceptable; intents as deltas through txn_begin is the path; (f) needs its own proof. Asked of the maintainer through
  the coordinating session: Mimir's 64 MiB inline value against Dannan moving no large data (recommended about 1 MiB,
  larger in Dagda by reference). Mimir's side, given to the coordinating session: a low limit ships with large values
  in Dagda in the same Mimir release; rounds and merge runs carry small effects, so only the whole-value fetch (catch-up,
  need_whole) needs the by-reference path. For the design: a low limit on a round's payload costs Mimir little.
- **(A)'s guarantee is scoped to the stamped change's own name** (the coordinating session, 2026-12-23, option 1): a
  raise orders only changes of its own name. Reason: Kvasir, the only consumer, routes every raise and change of a range
  through the range's name; a slot-wide raise reads the whole slot and needs its own design, recorded as a 0.17.0
  question for when a consumer needs cross-name ordering. Conditions: the cross-name test asserts the scope; the header
  docs say it in one sentence; the same-name red comes from a break. Dannan tells Kvasir when it lands.
- **Planned work goes in the next minor** (the coordinating session, 2026-12-23, applying the maintainer's rule of
  2026-12-13): contended-round fairness and JSON integers past 64 bits are 0.16.0's, not 0.17.0's. Reason: only the
  maintainer's explicit 0.17.0 list goes later; fairness breaks "every command works whichever node a client talks to".
  If either would hold 0.16.0 materially, say so with the reason first.
- **The punch's race is cured by cancelling, not closing** (the coordinating session, 2026-12-23, Option A): only the
  connect's handler closes the socket; a connect that won the race with its bound is a connection; `local_endpoint` with an
  error_code. Reason: a close on the strand ahead of a queued success leaves the handler a dead socket, and the throw ends
  the process.
- **A snapshot read raises its slot's stamp floor, a guarantee of 0.16.0** (the coordinating session, 2026-12-23): after an
  identity change with raise_stamp = S, every later commit in the slot stamps above S, fast path and a decider whose clock
  is behind S included; the guide says so, with the rule that a raise below the floor is a silent no-op. Red test first;
  a red beyond the missing guarantee goes to the coordinating session before any mend. Tell Kvasir when it lands. Reason:
  Kvasir's cross-range snapshots ship on 0.16.0, and without it a later commit decided on a slow clock lands at or below S.
- **A stamped plain change, checked in the accept, is 0.16.0's** (the coordinating session, 2026-12-23): the stamp travels
  in the accept; an acceptor refuses when its slot floor is at or above it, telling the floor; the same accept raises the
  floor; the retry goes to max(floor told + 1, HLC now). Stamped change_deltas and Changed::repeatable are refused. If
  the adoption test shows the floor raise is not carried when another proposer adopts the value, back to the
  coordinating session before mending. Tell Kvasir when it lands. Reason: Kvasir's cross-range commits ship on 0.16.0 at
  one round per commit, and a floor taken from the prepare alone misses the fast path and raises through other names.
- **Boost 1.93.0 goes into dannan-boost with Dannan 0.16.0** (the coordinating session, 2026-12-23): Reason: the
  next-minor rule, and 0.16.0 is already a one-way move every consumer rebuilds for, so it costs them nothing more. A
  published 1.92.0 advisory in what the stack uses (Asio, Beast, JSON) before then is a need of its own, told at once.
- **Hearth's WebSocket and Mimir's batched round ((a) to (d)) are 0.17.0's** (the maintainer, 2026-12-23, "Both in
  0.17.0", relayed by the coordinating session), beside check_openapi and AppliedWindow; their designs after 0.16.0.
  Reason: planned work goes in the next minor; neither is needed for 0.16.0. Still asked: the 1 MiB inline limit, and
  the custody clock ceiling mend in 0.16.0.
- **One gate for the timers, the wire version tests and LLMS** (the coordinating session's ruling, 2026-12-23, resting
  on the maintainer's "test once"; not the maintainer's own word). Reason: three cold gates for one large change, one
  test file and one docs change waste about four hours of cluster time. Conditions: (1) each branch's own new tests
  seen red already, said per branch in the report; (2) the three squashes land back to back and are pushed together,
  the last shown equal to the gated tree outside TODO; (3) if the combined gate fails, nothing is mended in the
  combined tree: one at a time, the smallest first, to find which; (4) done is reported only with the hosted run on
  the final tip. The record says the two intermediate commits were not separately gated.
- **The sweep's mend is in 0.16.0, and may join the one gate as a fourth landing** (the maintainer placed it,
  2026-12-23, asked by question: "Yes, in 0.16.0"; the gate is the coordinating session's ruling, its own). Why
  0.16.0: finishing a dead owner's records is what a sweep is for, and it fails at it for every later slot exactly
  while a replica is away. Why the one gate: the same conditions hold for four as for three (its red seen first,
  the squashes back to back, the last shown equal to the gated tree outside TODO, a failed combined gate falls back
  to one at a time, the hosted run with it), and a fourth cold build is saved.
- **Waiting sessions build against develop before the tag** (the coordinating session, on the maintainer's yes,
  2026-12-23): each builds against Dannan's develop in a private prefix, so integration reports come before the tag;
  a fault found that way comes here and to the coordinating session at once. Reason: faults found before the tag cost
  no patch release.
- **The custody clock ceiling mend is 0.16.0's** (the maintainer, 2026-12-23, "Yes, in 0.16.0", relayed by the
  coordinating session): behind (A) and before the timers, red test first. Reason: a stamp could repeat on every Mimir
  node given custody.
- **The inline value limit is about 1 MiB a round or merge run** (the maintainer, 2026-12-23), larger values in Dagda
  by reference, shipping in Mimir 0.3.0. **Multi-key** accepted as Mimir stated it (about three round trips across
  slots, two for a guarded EXEC); the one-slot multi-name accept ((f)) is added to 0.17.0, with its own proof.
- **max_txn_parts past 256 is 0.17.0's** (the coordinating session, 2026-12-23): with piece registers, record format 2
  behind an advert, batched locks and resolves, proved at thousands of parts across a transfer and a restart. Reason: it
  depends on piece registers and would hold 0.16.0; the maintainer had already ruled "a later release" (2026-12-16).
- **The punch race's proof is a tests-only hook (B)** (the coordinating session, 2026-12-23): `PunchOptions::connect_answered`
  runs on the open's strand as a connect answers, and the answer is acted on after what it queued. Reason: the seamless
  proof (A') hung on the reactor's order, which a later Boost could change and turn the test green on the old code; the
  hook forces the order every time and fits the ports rule. (A test-driven io alone failed: runs12.)
- **JSON integers past 64 bits are refused on request now, exact in 0.17.0** (the maintainer, 2026-12-23, "Refuse now,
  exact in 0.17"): an opt-in parse option, default off, says where; Dannan's own value type with big integers waits.
  Reason: Boost.JSON's `value` has no kind for them, and a value type of our own is not a patch-sized change.
- **Stop is proven at the path maker, not the node** (2026-12-22): Node::stop's `cancel_outbound_calls` stops the client,
  which cancels the adopt's handshake before `Paths::stop()`, so a node-level test passes with the path maker's stop broken.
  Paths is handed its client and never stops it, so its own stop must end its waits; the test keeps the client running.

- **A full queue and a missing route are waited on by signal, not polled** (the coordinating session's ruling,
  2026-12-22): a session room signal and a client route-arrived signal, new API in 0.16.0. Reason: the 5 ms retries have
  no bound in time, so a TimeWait would only make a slower poll; the signal is the root fix. Each wait still ends at its
  bound, with no lost wake-up and stop() proven on a still clock.

- **The IoC check's timer rule lands with a named exception list that can only shrink** (the maintainer, 2026-12-22,
  relayed: "Rule + exceptions"). Reason: moving about twenty more components would hold 0.16.0 for days; the rule still
  refuses any new real wait, and the listed ones move in 0.17.0.

- **Every client and path-maker timer moves in 0.16.0, the heartbeat and the ping probe included** (the coordinating
  session, 2026-12-22, relaying the maintainer's ruling: "Move in 0.16.0" covers every client timer). Reason: one clock for
  every wait, so a stepped clock drives all of them and stop() ends them on any clock. The server's timers and an IoC timer
  rule were put to the maintainer, who answered "Both in 0.16.0" (2026-12-22): every timer behind the port, and the
  IoC check enforces it.

- **A wait that something else can end is ended by `TimeWait::expire()`** (2026-12-22): where the client cancelled a timer so that
  its handler, `reverse_expired`, ran once for every end, it now expires the wait's TimeWait, which posts the same task once at once
  and lets the polling timer go. Reason: a cancel on a watched clock that never moves would leave the end unrun and stop() waiting;
  expire() keeps the strand order and the once-only end on any clock without a second path for "settled" and "timed out".

- **A level 0 path's wait and its adopted handshake are bounded on the client's time** (2026-12-21, asked for by the coordinating
  session under the maintainer's IoC rule, which puts every timer behind the port): the path maker counts the same deadline on
  `ClientOptions::time`, so one deadline runs on one clock, and a stepped clock ends them. This narrows the decision of 2026-12-10
  for these two waits only; a dial, the reverse waits, the observation and a punch stay on real timers until the maintainer answers.

- **2026-12-21, the relay waits for neither end's DATA lane as a circuit opens.** Each end waits for its own, inside the open's deadline; the far end's handshake is
  timed from the offer, so a wait at the relay after it spent the handshake's time. A lane that comes later is taken when it is up. Agreed by the coordinating session.
- **2026-12-21, a test of a wait on injected time steps the clock by hand, past each wait as the wait tells of itself (`lane_wait_hook`).** The coordinating session:
  time is injected and stepped, never slept or left to run, nor run at the real clock's rate.
- **2026-12-21, a relayed open has one deadline, the caller's, handed down to every wait inside it.** Waits with limits of their own add up past the opener's, so the
  fallback to CONTROL came too late to be used. In 0.16.0, because it is the relay carrier's own path (the coordinating session agreed).
- **2026-12-21, a peer that shares no wire version is proven from the hello's leading fields alone, and `admit` is not asked of it.** A later wire may lay the
  rest of the hello out otherwise, and decoding it first would hide the mismatch. Lost: nothing a member of the cluster may not know, the range itself.
- **2026-12-21, a message of more than one fragment that tells no total is refused.** Wire 4 always tells it, so the untold join, its strand turns and its
  copying had no peer left to serve; a peer that omits it is at fault, and its session ends as for any other bad fragment.
- **2026-12-21, `RetainedMemoryStats::owner_names` names only the owners holding bytes now, Dannan's own included.** Beside the figures it explains, it is bounded
  by them. An owner charged but never added has a figure and no name: it is shown by number, not refused.
- **2026-12-21, only so many unknown message types have timings of their own (256), and all are counted together.** A type is 64 bits a peer chose, so a
  table keyed by it would grow without end, where 16 bits bounded it. A type registered on the node always has its own.
- **2026-12-21, memory a hosted system holds without naming an owner is charged to one owner of Dannan's, `hosted`.** `Budget::reserve(work, bytes)` keeps working
  with `hosted_first` gone, and a system that wants its own figure names it with `add_owner`.
- **2026-12-20, message types are 64 bits, and Dannan keeps no registry of hosted numbers (the maintainer: "I think it's a nobrainer").**
  `MessageType` widens from 16 to 64 bits in wire 4, which has not shipped; a hosted type is named, its number fixed by the wire spec from the name, and a
  second registration of one number on a node is refused. Reason: the maintainer does not want a registry at Dannan, and D11's closed blocks were one (and
  against "registered freely", 2026-11-04); 16 bits is too small to hash names into, 64 bits makes collisions irrelevant for 6 bytes a frame (header 28 to 34,
  overhead 56 to 62) and no masking, where 48 would need a width check for 2 bytes less. D11's message-type blocks are not landed.
  The details (the maintainer, by dialog, the same day): the number is the first 8 bytes, big-endian, of SHA-256 of "system/message", fixed in the wire spec
  and not chosen through the crypto port; registration is by name only, no explicit numbers (every consumer moves at its repin to 0.16.0); the frame magic
  shrinks to 2 bytes so the header stays 32; retained-memory owners widen to 64 bits from the system's name by the same hash, and the owner ranges on develop
  (retained_memory.h) and D11's go.
  Across nodes (the maintainer, by dialog, the same day): a duplicate number on one node is refused at registration, the error naming both names; a frame
  whose number the receiver has no handler for is refused and counted; two nodes holding different names on one number are not detected (the names do not
  travel), and the wire spec says so with the odds. Reason: a cluster runs the same software on every node, so a collision shows at registration first, and
  at a thousand types the chance of any is about 3 in 100 trillion. The coordinating session's other asks are taken: exact name rules with test vectors in the
  spec and a test of them; a wire-3 frame and random bytes refused cleanly at the header, red first.
  No mixed roll (the maintainer, by dialog, the same day): `min_wire_version` becomes 4, so a 0.16 node does not talk to a 0.15 node; going to 0.16.0 is a
  whole-cluster restart, for Dannan and every hosted system. Reason: wire 3's 16-bit field cannot carry a hashed type, and the maintainer chose a clean
  break over a 16-bit alias for the roll or core-only mixed sessions. Every upgrading.md line saying "a rolling upgrade needs nothing" for 0.16.0 changes,
  and wire 3's code paths (no told total, the joined untold message) go. Names: any well-formed name the caller gives, message types and owners alike;
  no prefix is fixed or reserved by the library; the collision refusal is the only guard (no nanny code; Dagda's ask, 2026-12-20).
  Build asks taken from the coordinating session: a 0.15 peer (wire 3 only) is refused at the handshake in both directions, the 0.16 side logging both
  offered ranges and that a whole-cluster restart is needed, the refusals counted, the dialler backing off (pin the existing backoff with a test if there is
  one; add none twice); tested both ways against a peer simulated at wire 3. upgrading.md states 0.15.0's own behaviour as read; if 0.15 redials without
  backoff, that is a finding for the coordinating session (a 0.15.x patch candidate), and 0.16 is not widened to cover it.
  **In hand, on `feature/named-types` (build/wt-progress, from develop at e8f3b692).**
- **2026-12-20, the pending deadline waits stay in 0.16.0 (the coordinating session):** a finished call leaves about 667 B behind until its deadline,
  as `Schedule` has no cancel: a bound of calls a second times the deadline, recorded in design 5c. Reason: no caller grows it past that bound; if one is
  found, tell the coordinating session before mending. The run itself, its change and its caller's functions are released at once (d7aa0dfd).
- **2026-12-20, a prefix read's cost is proved by counting allocations (the coordinating session):** the red proof of the quadratic copy is a per-thread
  replaced `operator new` count, armed only inside its test on the simulation's one thread. Reason: deterministic, where a timing would not be.
- **2026-12-20, a clock offset expires; a silent member is not forgotten:** a probe's answer is believed for
  `NodeConfig::clock_sample_lifetime` (a minute by default, `cluster.clock_sample_ms`); the node keeps samples for agreed members and active peers
  and forgets the rest. Reason: forgetting a peer once it is no longer active (dead_after) would undo the partition design's rule (2026-12-08, step 8)
  that a silent member still counts; expiry alone ends Lugh's case, a clock mended while its peers are silent, within a minute.
- **2026-12-20, a store pages a slot's names (the coordinating session):** one new `AcceptorStore` call answers a page in order after a cursor, with a default over
  `load_prefix()`. Reason: it removes the quadratic cost within one slot at its cause, rather than hiding it, and an existing store compiles and stays correct.
- **2026-12-20, SNI certificates and DNSSEC validation stay in 0.17.0** (the coordinating session): mail for athenasip.org does not need them first.
- **2026-12-20, D11's owner ranges and message-type blocks: withdrawn** by the maintainer's ruling of the same day (64-bit types, no registry, above).
- **2026-12-16, the five items not asked about on 2026-12-15 (the maintainer, by dialog):** a clock offset's age, small calls behind bulk on a
  relayed session, Host and the absolute form, and D11's constants all stay in 0.16.0. The third changes what HTTP accepts, and that is confirmed. The sanitized packages were the maintainer's own
  choice before, so they were not asked again.
- **2026-12-16, a prefix guard must not hold silently wrong (the coordinating session).** "Make it impossible or make it visible, before the tag."
  Supersedes "the contract says that names under the prefix in other slots are not seen". Reason: evidence, never a bare yes. Met by placing a name by the
  part before a separator, and by a pass that tells names kept elsewhere (design, section 5c).
  **No prefix is guarded by until that pass has come back clean** (the coordinating session, the same day): a guard that may silently miss names would only move the hole to the caller's memory.

- **A request with a prefix always asks for the floors (2026-12-16):** on the wire the prefix trails the stamp and forget floors and is never without them, as a revision is of
  the forget floor too; so the guard's advert is published only where the store keeps both floors. `load_prefix` gives names in any order, cleared and promise-only ones included, and no value but an intent.
- **The prefix guard in the attempt (2026-12-16):** the attempt is given its revision as a function, so it holds no hash. Promisers all at R hold the guard; all alike at another
  revision, with no earlier accept outstanding, fail it without asking more; otherwise each promiser is asked for its page and the highest of each name is judged. A promiser that does not tell ends the
  attempt for another ballot. An answer with no revision where one was asked for counts as a refusal. With an earlier accept outstanding a failed guard ends as outcome unknown, by the rule every run already has.
- **The facade offers the prefix guard and its read; `transact()` does not (2026-12-16):** a facade follows a moved slot and aborts a holder past its lifetime, and without it a read under
  an orphan's lock waits out its deadline. `slot_of()` spreads names over every slot, so the facade takes a separator that keeps a prefix in one slot (2026-12-16, above). Lir asked for one
  register, so no transaction takes one.
- **A transaction that locked a name under the prefix fails the guard, even aborted (2026-12-16):** giving the name back writes it, so its `changed_at` moves and
  R with it. A named guard passes there, as it can be taken as held at the version the lock was laid over; a prefix is compared as a digest, and doing the same would mean
  working R out with the lock's base in place of the name's version at every acceptor. The refusal is safe, happens once, and gives the new R. The header says so.
- **The prefix guard's public calls (2026-12-16):** `change()` with guards gains an overload taking a `PrefixGuard` after them, and `read_prefix()` reads R. Both answer an `Outcome`, so there is one form of
  evidence: the read sets `names`, `changed_at` and `prefix_revision`; a refusal sets `guard_failed`, `prefix_failed` and the `prefix_revision` now held.
- **The prefix guard in the runtime (2026-12-16, by reading, not built):**
  - `Agreement` takes a `const crypto::Hash*` last in its constructor, from the node's suite. Without one, or with a store that does not keep the floors, `agree.prefix/<space>` is not published and
    a request with a prefix is refused. A guarded change is refused with nothing sent unless every node of the set publishes it, and looked at again at the accept.
  - A change with a prefix counts as guarded: no fast path, and its accept reserves no next ballot.
  - `agree_prefix` (38, reply 124) is answered from `load_prefix()` as `agree_names` is, outside the space's queue; refused unless the slot is served there by the set asked of (unrecorded: the genesis set).
  - Reading R asks every node of the set and takes a majority of whole answers. An uncertain name is read strictly, an intent finished, a pending move finished by a strict read; then the pages are read again, until
    the deadline.
  - After a prefix guard fails with nothing perhaps taken, R is read once. Equal to the guard's: an aborted intent or a change that never committed was seen, so the change is tried again. Otherwise it is
    refused with the R read. A live holder ends the guarded change at once, but not a plain read of R. So the attempt need not tell intents from writes.
- **`serve` and the prefix (2026-12-16):** a guarded prepare or accept calls `load_prefix()` after `load()` in the same queued task of the space, so nothing is kept between the two.
- **The prefix guard's seams (2026-12-16, while building):** the acceptor's pure rules are given one ballot, the highest promised or accepted under the prefix
  (`Held::under`), and never the names, so they stay free of the hash and the store. `serve` works the revision out beside them. The hash is injected through the crypto port. Where digests differ the Attempt
  waits in a phase of its own for the promisers' pages; a retry judges R with the written name as the earlier attempt found it, one state for all of them, since each earlier attempt
  that sent an accept had found R equal. Dannan's reserved names' promises are not passed, as no revision is of them.

- **Reading R makes no promise (2026-12-16, worked out by reading the code):** it pages a majority and completes what is uncertain, so reading never sends a writer round; R need
  not be a snapshot, as the guard compares every name's version. R leaves out a cleared name at or below the forget floor, so that a purge half done has one
  encoding. Both in section 5c.

- **The prefix guard's form (2026-12-16, after Lir's review):** a plain SHA3-256 over the names, no hash tree: about 0.1 ms at 100 names, and Lir's known use has 4.
  One slot only, as nobody needs several. The new R after a committed write is left for later. The reasons are in section 5c.

- **D5 and D7 accepted (2026-12-16, the coordinating session).** D5: `evaluate()` takes off only Dannan's own gzip suffix, only for a method other than GET
  and HEAD, and what is left must be the current plain tag; off unless types are named, 1 KiB to 1 MiB. Reason: both forms are one version, and a client
  that read the gzip form must be able to write. D7: an `Outcome` with the reason, several keys, the client as an address, the query covered unless
  `open_query`, which is signed; HMAC-SHA3-256 or KMAC256 with keys of 256 bits or more; `now` passed in. Reason: the post-quantum rule, and nothing unsigned granted.
- **5b's lock rule and D1's bound confirmed (2026-12-16, the coordinating session).** Silence at any lock ends the transaction not committed, naming the
  member: a late lock after it is a lost write, and no repeat is safe without reading the record. `most_ranges` stays in `ServeOptions` alone, 64 a call;
  `bytes=0-,0-` answered whole stands, and is documented.
- **Every read of a `BodySource` is answered in the end (2026-12-16).** The server keeps the source through a read's `done` on purpose, as the source must
  outlive its own read; so a source that keeps `done` for ever keeps itself and the connection. It is in the contract, not guarded against.

- **A slot whose members all refuse a step is looked for at its acceptors (2026-12-16, 5b).** Members of 0.15 refuse a step and say nothing of where the
  slot is, so a node whose slot had come back to it was refused for as long as it held the old set, where 0.15's facade read the slot first and learned.
  Where every member refused and none was silent, an identity round on the old set finds the newer one, and the step follows, within `registers_moves` and
  the deadline. Reason: it costs a round only in that case, where 0.15's read cost one on every transaction from outside. `names()` from outside keeps
  0.15's refusal there: 0.15 never looked either, and any other operation on the slot teaches the facade.
- **A set whose members make no steps is refused as in 0.15 (2026-12-16, 5b).** A member of 0.15 answers a step with 501. Where every member of a set
  without this node does, nothing was done, and the transaction is refused in 0.15's words with the set told (`serving`). Reason: it is the design's
  rule for a cluster part-way through an upgrade, and the old tests of that refusal stay true of it.

- **What a transaction's outcome tells of its forwarded steps (2026-12-15, 5b, condition 3).** `forwarded` lists each step a member was asked for, up to the
  answer: its kind, slot, maker, and those passed over, each with why and whether it may have made the step (`unknown`, which a silent one always is).
  A step this node makes itself is not listed, as `accepted` and `silent` tell of it. The steps that resolve the transaction end after the
  answer, so `resolved` alone tells of them.

- **A cleared record is forgotten by the member that cleared it (2026-12-15, 5b).** Only a node of the set may forget, so a coordinator outside it would have
  left every record's name to the sweep.

- **A guarded commit refused after a silent member is told unknown (2026-12-15, 5b).** The silent one may have committed while the guards still held, so a later
  member's "a guard failed" does not say that the transaction did not commit. With no member silent before it, the refusal stands as it did.

- **A forwarded lock is not repeated at another member after a silent one (2026-12-15, found while building 5b; narrows condition 1, told to the
  coordinating session).** The silent member may run it late, after the transaction committed and gave the name back and another wrote it: it would lay
  this transaction's intent over the newer value, and whoever met it would resolve it by the committed record, losing that write. So silence at any
  lock ends the transaction not committed, naming the member. One that refused or could not be reached did nothing and is passed for the next. Every other
  step bears a late run. Detail and tests: section 5b, on `feature/forwarded-transact`.

- **D1's three choices and its bound (2026-12-15, the coordinating session).** A multipart boundary is 128 bits from an injected Entropy, drawn afresh for each
  answer; with none, several ranges are answered whole and one still gets its 206. It is not searched for in the body, as that would read every byte before
  the head. Ranges that overlap or touch are joined in the place of the first asked; the rest keep their order. Several ranges of an encoded
  representation are answered whole. More than `ServeOptions::most_ranges` (64), or ranges that as asked come to more than the representation,
  are answered whole.

- **`ServerOptions::wall` is optional (2026-12-15, D2).** It is needed only to judge a date whose year has two digits, which no client has sent for
  decades, so a server that serves none is not made to name one. Without it such a date is ignored and the answer is whole, which is always right for a GET.
  `evaluate()` itself takes `now` always, as ruled. Two readings settled with it: a two-digit year is the latest that is not more than 50 years after now
  (so in December 1999, "00" is a month away and not a century ago); a date past what the clock's type holds is the nearest it does, not refused.

- **A transaction from outside the sets is forwarded step by step** (the coordinating session, 2026-12-15), not as a list of
  operations: it keeps one transaction model, works from any node and adds no list API. Its three conditions, with their tests, head
  section 5b of the 0.16.0 design. An unheard lay of the record is told not committed, as only the owner's own commit step commits a
  record and none was sent; if the tests cannot pin that, it goes back to unknown.
- **The stamp floor is a field of `agree::SlotState`** (2026-12-15; to be told to the coordinating session). A u64 beside
  `promised`: the slot's record is loaded with every request and kept whole in keep()'s one durable step, so the floor is
  as durable as a promise with no new store call, and no reserved name to hide from names() and transfers. A transfer's prepare
  answers carry it and its accept the highest, so it goes with a moved slot. A store that writes the record field by field
  would drop it silently, so `AcceptorStore` gains a call by which a store says it keeps it (default: no), and the advert
  that allows its use is published only when the store says so. Dagda's session agrees, 2026-12-15: its 0.9.0
  store reserves the u64 as 0, says no, and refuses to open on one that is not 0. It asked what a yes that becomes a no does:
  the advert is looked at on each use and again before the accept, never remembered, and what needs the floor is refused
  while any replica says no. A dropped floor is lost state, as a dropped promise is, so a wiped store is not ready() until
  `recover()` has brought the floor back with the slot's record (to write, with a test). The docs are to say that going back
  below 0.16.0 with floors in use needs the store wiped and recovered. Dagda has the names.
  Landed in e62c1c46.
  **Decided: a hosted system raises and asks in its own change** (2026-12-15). Its slots may be ones this node does not serve, so
  Dannan cannot raise them itself; a round of Dannan's own per slot would also cost every commit a trip. Its lock's change
  already goes to the slot's replicas, `Transaction::commit` already takes `after`, and the two meet at no extra cost.
  **Decided: a move that would lose a floor in use is refused** (2026-12-15). A transfer asks and tells each node whose store
  keeps the floor, the others being sent no such field; where the floor told is above 0 and a joining node's store keeps none,
  it fails, naming the node. Otherwise a majority of the new set could later answer without the floor, and a transaction
  commit below one it follows. It costs a cluster half upgraded a spare still on 0.15, for slots transactions have used:
  the alternative is wrong answers. A floor of 0 moves anywhere. A transfer already begun is finished all the same, as nothing
  else can use the slot until it is.
- **Relay credit is paid in whole batches** (2026-12-15). What an end has paid then depends on how many chunks it took, not on
  how their writes fell; paths.h already says credit goes back in batches. The wire is unchanged.
- **The relay mend lands as its own commit, before ClassWaits, after one gate of both** (2026-12-15). The fault was
  found by ClassWaits' gate but is not of it, and unrelated changes stay separate.
- **A value adopted unseen is told as a repair; the transaction fields go only to nodes advertising notices as 2**
  (2026-12-15, the notice fields; accepted by the coordinating session). A quorum cannot tell an
  orphan from a committed value it met once, so the notice must be harmless when the receiver holds it: a repair is
  applied only if newer, and a 0.15 receiver already handles one. `resolved_count` is per resolving commit, which is
  one slot's part. Gating by advert keeps a rolling upgrade safe, as the decoder refuses unknown flags.
- **A build machine's tree is synced by checksum, never with -a's times** (2026-12-15, C). `rsync -a` gives a changed
  file its source's older time, so after a red tree's newer copy ninja kept the red object and the gate ran a stale
  binary (C's copy test failed twice that way, green once forced to rebuild). The gate scripts now use `-rlpz
  --checksum`, as filter-run-n.sh did, so a changed file lands newer and is rebuilt.

- **A red against a named break that a second guard also covers removes both, or is shown at the level where it
  stands alone** (2026-12-15, B): a single-line break that leaves the property held by another check proves nothing.
  The fast accept's promise check is shown at the acceptor (FastPath.IsRefusedWhereItsReservationIsNotThePromise);
  the after-done stop with its deadline stop beside it. Both guards stay. Sent to the coordinating session.

- **2026-12-15: an old-wire join yields its strand a fragment at a time (Dannan, within the ruling below).** "Off the
  read strand" is met with no new thread or executor: the session joins one piece per strand turn, so other requests
  and reads run between pieces and each piece is progress. Why: a worker thread would need a new port and a hand-off
  of the pieces' ownership, for no gain over yielding; a piece is a fragment, the cost the ruling sets.

- **2026-12-15: option A's mechanics (Dannan, within the coordinating session's decision below).** The restart rides
  as a trailing field after the summaries flag: a restart implies summaries, which are unreleased 0.16.0, so no new
  advert is needed. The holder charges the ledger before it loads, from the told total, so a wait never holds bytes
  the ledger does not count; a value grown since tops up with try_acquire, and without room is not kept. The wait
  runs outside the space's serial queue, so other fetches go on; the charge is WorkClass::foreground; with no ledger
  (a program's own Agreement) nothing is charged and the copy is kept anyway. The holder's wait is covered against
  the fetcher's round by the session's progress reports (every 100 ms for up to 60 s), so no new frame is needed.

- **2026-12-15: a restarted fetch asks its holder for one version whole (option A, the coordinating session).** Under
  a merge write per piece, a ranged store, or a whole-value store over what is left of fetch_keep_bytes, tags every piece
  with its current version and the fetch restarts until its deadline. So a restart asks for the value from one load,
  kept for the fetch even past fetch_keep_bytes, the excess charged to the retained-memory ledger: completion within two
  attempts. Conditions: the ledger wait ends at the fetch's deadline with a reason naming it; a value the holder can never
  hold is refused at once with its reason; stepped tests, red first, for a ranged store and an over-budget whole store
  committing within two attempts, the over-capacity refusal, the wait's timeout, and the copy released with its bytes
  back to the ledger; upgrading.md or the hosting doc says a restarted fetch may hold one whole value past
  fetch_keep_bytes under the ledger. Rejected: a snapshot contract on the store (live only for stores that keep
  versions); one whole message (a cancel would cost the whole value, not one round).

- **2026-12-15: a told total counts against the incomplete-reassembly budget from its first fragment.** The buffer for
  the whole message is taken then, so that is when the memory is held; counting only what has arrived would let a
  peer's first fragments reserve far past the budget. The ledger is still charged per fragment as bytes arrive.

- **Defect 2: no own-accept skip; the fetch serves one version within a bound** (the coordinating session, 2026-12-15,
  on Dannan's finding). A retry that finds its own last accept newest still fetches it: a merge write outside
  agreement changes a value and keeps its ballot, so the run's copy may lack it, and skipping would lose data. The
  own-acceptor fetch is local and, with the kept copy, linear. Conditions on the kept copy: every piece of a fetch
  is from one version (the summary on each piece, the fetcher restarting on a change), and the kept bytes are
  bounded per space in Tuning. The 0.15.x candidate is the internal kept copy under the same conditions.

- **Defect 2's fix and the join (the coordinating session, 2026-12-15).** Both fetch fixes in 0.16.0: the ranged
  AcceptorStore::value with a default kept once per fetch (the root fix: a piece costs one piece), and no fetch
  back of the run's own last accept (a useless round trip); neither replaces the other. 0.15.x gets the internal
  half as a patch candidate, as it is a liveness fault with no data exposed. The join: the total size goes in the
  first fragment behind a negotiated wire version, appended into a reserved buffer; for a peer on the old wire the
  join moves off the read strand with progress per chunk, and upgrading.md states what a 0.16 node does with a 0.15
  peer. Both paths tested: no cut, and the strand serves another request during a large assembly. Why: the frame
  header has no room for a total (an unknown flag is refused), and without one a growing buffer repeats the step.

- **The 64 MiB stall's fixes (the coordinating session, 2026-12-15).** A cut round must cost one round, never the
  change: defect 2 is fixed first. The whole-message join is removed, not reported around: assembly appends each
  fragment as it arrives (or, failing that, runs off the read strand with progress per chunk), because a 266 ms join
  on the read strand blocks every request on the session.
- **GCC 14's false -Wstringop-overread on sets of names (the coordinating session, 2026-12-15).** Fixed by ordering
  the set with NameBefore (wire.h), not by a pragma, a dropped warning or a pairwise scan (max_names is 4096, so a
  scan is quadratic per call). The commit cites the meta-bug, GCC 97048, since no report matches the exact form. The
  squash lands after the whole suite passes on the branch merged with develop's tip, and the hosted run on the new
  develop id must show release x86-64 green.
- **B, the second format refuses what it cannot carry (this session, 2026-12-15; to tell the coordinating session).** Encoding a window under v2 while any issuer's watermark is nonzero is a logic_error, as release() under v2 is. Reason: v2 has no field for a watermark, so writing it would silently drop the released range and let a released id be taken as new, applied twice; a window reaches that state only by a v3 decode or release, both caller errors under v2.
- **B, AppliedWindow (the coordinating session and Mimir, 2026-12-15; design section 6).** `open` is the issuer's
  lowest open counter for the window's name; a released id's note is `Noted::released` (taking it as new applies it
  twice); release() under v2 is a logic_error, and v3 is per window, turned on only once no 0.15 node remains; both
  reds for the guarantee; the guarantee is per node and says so; an old epoch's empty group is reaped once a later
  group of the same node exists, and retire(issuer) drops a departed node's, its held ids into the spans. Reason:
  each keeps the window from applying an operation twice while keeping it bounded across restarts.

- **2026-12-15, the guard bound and forgotten names (the coordinating session, in the multi-slot guard item).**
  - A guard list over the bound is refused at the call with an invalid_argument naming Dannan, the bound and the
    count, before any prepare; red test first. Reason: today only a peer's decode refuses it, by dropping the
    message, so the caller waits out its deadline with no reason.
  - A forgotten name's guard is judged against the slot's floor, not 0, and forget raises the slot's floor to at
    least the erased name's last changed_at, shown by test. A read of an erased or never-written name returns that
    same floor as its changed_at. Red tests: create, clear, forget, then a 0-guard fails; and two cycles, a guard
    taken at the floor after the first forget fails after a second create, clear and forget. Docs: a guard's value
    comes from a read, never a constant. Reason: forget resets changed_at to 0, so a guard on "never written"
    passed across a create, clear and forget.
  - A peer's decode refusal already answers (400 invalid_request with the text, agreement.cpp:572); it was
    retried as try-later to the deadline. Ruled: a 400 invalid_request of the request's content counts as standing,
    as 413 does, when a majority refuses, and the call ends at once with the peer's text. Conditions: a transport
    fault (short read, bad frame, cut connection) stays a retryable miss, split from the content 400 first if the
    code answers 400 for both; a minority of 400s ends nothing. Red tests: a majority of content 400s ends the call
    at once with the text; a minority does not; a framing fault is retried and the call succeeds. upgrading.md
    states that a 0.16.0 node sends no field 0.15.0 peers cannot decode while any roster member is on 0.15.0, or
    names the calls unusable until the roll completes. Reason: retrying a deterministic refusal only hides the
    reason until the deadline; the roll itself must not trip the fail-fast.
  - Registers have no TTL; an intent's abort stamps a new changed_at (accepted as checked).

- **2026-12-15, guards across several slots: Mimir's requirements, in 0.16.0 (relayed by the coordinating session).**
  - Guards in any number of slots, checked atomically with the writes at the commit point.
  - A guard-only transaction, with no write.
  - Guarded names are never rewritten into the record.
  - A guard compares a version (changed_at), never bytes, and sees creation and expiry.
  - The count is bounded in the thousands, and the bound's error names Dannan.
  - Red tests from Mimir's cases:
    - c: a plain set of a watched key in a third slot goes through, and the transaction fails its guard;
    - d: thousands of guards across many shards commit within the record bound;
    - e: a guard-only transaction across two slots.
  - Ruled, one rule everywhere (the coordinating session, as recommended): a live intent on a guarded name fails the
    guard at once, reported as held (guard_held). A changes before it lands: ALiveIntentHoldsTheGuardToTheDeadline
    becomes the fail-at-once test, red against today's wait. Reason: waiting can go circular across slots, and
    WATCH's meaning is that a key being written is not unchanged.
    - Condition: an orphan never fails a guard indefinitely. An expired holder is aborted by the judge (kept for
      this), and the guard is checked again within the call's deadline. Red test: a guard on a name held by a dead
      coordinator's intent succeeds once the orphan is resolved.
    - To check and report: that an expiry reads as a change of changed_at, and the guard bound's error text.
  - Item 6 (acceptor-queue grouping): design against Mimir's MemoryStore baseline and the durable figure from Dagda
    0.9.0. If item 6 is reached before both exist, tell the coordinating session; no guessing.
- **2026-12-15, the TSan 64 MiB finding: option A (the coordinating session).** The answering side sends a progress
  frame while the handler works, in 0.16.0. Reason: it mends the cause (the watch cannot tell work from wedging)
  rather than loosening the bound; B and C are refused.
  - A frame must mean the handler advanced. Decode and keep report progress (bytes decoded, store writes done)
    through the handler's context, and a frame goes only when that count moved since the last one. Never from a bare
    timer: that would make a wedged acceptor look alive.
  - Tests, red first:
    1. a slow-keep acceptor commits in one attempt;
    2. an acceptor whose keep blocks with no progress still ends the round at the no-progress bound, although its
       connection and process are alive;
    3. the frame's size and rate are bounded, and stated in the docs.
  - Then the 64 MiB test on hosted TSan, once.
- **2026-12-15, no 0.17.0 (the maintainer, relayed by the coordinating session):** placing work in a 0.17.0 while 0.16.0
  is unreleased was against his rule on version churn. Every planned item goes in the open minor. Six items move into 0.16.0, after all already ordered: the
  forwarded data transact, widen in place, acceptor-queue grouping, SNI certificate choice, DNSSEC validation, and
  Message carrying the caller's remaining deadline. Earlier Decisions that name 0.17.0 are superseded by this one.
  Descopes go to the maintainer through the coordinating session, never decided here.
  - Item 5, the maintainer's ruling on DNSSEC scope: TLSA, MX, A and AAAA, with NSEC and NSEC3 denial, and algorithms
    8, 13 and 15. Anything else is insecure, never passed. Verifying algorithm 8 (RSA) is the RSA rule's
    external-system exception, forced by the root's signing: it is used for validation only, and the code says so
    where it is done. The design note is written when the item is reached.
  - Item 6 stays in 0.16.0 unconditionally. The coordinating session is asking Mimir for M4; if it is not in hand
    when 6 is reached, tell the coordinating session, who will chase it. It is not a reason to ship without 6.
  - Forwarded names() folds into item 1. Lir's prefix guard and guards across several slots are in 0.16.0; the
    coordinating session is asking Mimir for its WATCH answer.
- **2026-12-15, ClassWaits serves in arrival order (the coordinating session, for the maintainer, after Dagda's
  finding):** in 0.16.0, after A, B and C and alongside the admin stream bounds. Reason: notify_all with whichever
  waiter looks first winning starves a large waiter behind cycling small acquire-release work, and each release
  restarts its no-progress window.
  - The rule: FIFO by arrival. A head that does not fit holds back later, smaller waiters until it fits or its deadline
    or no-progress bound passes. An expired head passes to the next at once. Only the head is woken.
  - Tests, red first: a large waiter against small acquire-release beats is served before it times out; an expired
    head passes on; arrival order is kept.
  - The docs state the order. Dagda carries its own ordered DATA wait in 0.8.6 and moves to this one at its 0.16 repin.
  - Refined the same day (the coordinating session, as this session recommended):
    - Order: by class, highest first, then FIFO within a class.
    - available() answers one of: fits, wait (shared), or wait (own). Only a head waiting on shared figures holds
      back those behind it; one waiting on its own owner's share or class ceiling stays queued and is passed over.
    - blocked(work) is true while a waiter of that class or higher is queued and holding back. A try-once path refuses
      while blocked; try_acquire_or_notify queues its retry instead.
    - Each waiter gets a queue node with its own condition variable. released() wakes the head, and a head that leaves
      wakes the next. wait() loses its `changed` parameter. This is an API and ABI change, named in upgrading.md.
    - Tests, red first, beyond the three above:
      - a CONTROL waiter that arrives behind a bulk head is admitted first;
      - a head waiting on its own owner's share holds back no other owner;
      - try_acquire is refused while a larger waiter holds back.
    - The docs say that a sustained higher class can still hold a lower one, bounded only by the lower waiter's
      deadline: that is today's rule, and it stays.
- **2026-12-24, placement on by default, domains as Macha, self-repair after 1 hour** (the maintainer, through the
  coordinating session): d "On by default, there should also be failure domains as per macha"; h self-repair
  defaults to "1 hour". Why: placement is Dannan's job on every node, and Macha's one-level domains are the
  model the port must keep. No code until the maintainer's go on the paper, part 0 first.
- **2026-12-24, 0.16.0 waits for placement (the maintainer, relayed by the coordinating session: "Mail mission is
  over"; placement "before 0.16.0", confirmed in a second question; C, D and the paged move "All three together").**
  Reason: the storage order of the same day (any number of nodes, nodes come and go, no node special) is not met
  while a plain node moves no slots and a restarted node finds a moved slot only through the genesis set. Supersedes
  placement with transfer's place on the 0.17.0 list, and the release order in "Resume here".
- **2026-12-15, 0.17.0 opens (the maintainer, directly: "move things no-one is actively waiting on to 0.17.0 - be
  careful, be sure, ask"; each group then answered by the maintainer after the projects were asked).** Supersedes "no
  0.17.0" of the same day, and every older line that places one of these in 0.16.0. Reason: Mimir 0.3.0 and
  Anghammarad's store wait on the 0.16.0 tag, and no one reached is stopped on what moves, save where said.
  - **To 0.17.0:** SNI certificate choice (D4); DNSSEC validation; acceptor-queue grouping (its durable figure waits on
    Dagda 0.9.0); widen in place (TxnChanged::more); Message carrying the caller's remaining deadline; placement with
    transfer; Kvasir's four asks; check_openapi; the per-client bound (D14), the readiness answer and the refusal
    counter; http::Client with localhost and literal addresses; the IoC check helper; the adverts
    (`feature/advert-bytes` stays parked); Mimir's "bring a ready store current" and the count of drops; `sim::Disk`'s
    new mode; Fanout's cost of many unsubscribes and selective channel interest; capacity (ii) the bounds as settings
    and 512 MiB values, (iii) digest names, (iv) Fanout; the rest of Aonbharr's list (D6, D8, D9, D10, D12, D13).
  - **Stay in 0.16.0:** ClassWaits FIFO; the option A progress frames; the standing 400; guards across several slots
    (Mimir is stopped on it); the forwarded data transact and names() (Manannan needs it beside founding); Lir's
    prefix guard; D3, D2, D1, D5 and D7, for Aonbharr 0.2.0.
  - **Not asked, so unchanged in 0.16.0:** small calls behind bulk on a relayed session (Dagda 0.8.6 does not mend it
    and has measured nothing; prove it here first); the clock offset's age; D11's constants; Host and the absolute form
    (since confirmed, 2026-12-16); the sanitized packages (Dagda promised its own to its users).
- **2026-12-15, what Dannan is (the maintainer):** "Rationale: Dannan is primarily a clustering orchestration technology, with
  a useful library for systems built on it. It shouldn't be transferring large data, and it certainly shouldn't be storing it."
  Said of a message too large to send, which is to fail at once, naming the bound. It pulls against capacity (i) to (iv)
  and 512 MiB values, which the 2026-12-13 ruling on a dependant's limits led to.
- **2026-12-15, capacity (i), transactions of any size, is dropped (the maintainer, asked).** Dannan never stores a value in
  pieces. Large values go in Dagda, and a transaction commits small references to them. Nothing of it was built. Every line
  here and in the 0.16.0 design that plans piece registers is superseded. What is left of capacity in 0.17.0's list, (ii) 512 MiB
  values and (iv) Fanout payloads in pieces, goes back to the maintainer under the same rationale before any of it is started.
- **2026-12-15, `answer_work` is removed before it is released** (this session, following the moved-only ruling): it
  bounded how long a held request was told, because telling did not mean moving. Now only movement is told, so a wedged
  handler is cut at its round by itself, and the bound would only cut work that does move at 60 s.
- **2026-12-15, commit stamps and guards** (the coordinating session; the design's section 5a):
  - Each slot keeps one durable stamp floor that only rises, in 0.16.0, with an advert and the wire and store change. Reason:
    a history that no serial order allows is a fault to mend, not a limit to document; one floor per slot needs no dropping.
    The docs are to say that stamps may be a little higher than need be.
  - Of two transactions that guard each other's writes the older wins, and the younger is told guard_held. Reason: with
    both failing, retries could fail together for ever.
- **2026-12-15, guards across slots: a check needs no look at the floor before its accept** (this session, from the code):
  the check at stamp S raises the slot's floor to S and is told it; told more than S, a new S is taken and the checks are made
  again; told S, it stands, though an acceptor tells the floor after raising it, so an S there before cannot be told from its own.
  Reason: a guarded slot is only read here, so the one history to keep out is an earlier writer of the guard's name above S.
  One at S is seen with this transaction or not at all. Names that are written take their floor at the lock, as before.
- **2026-12-15, where the guard bound is checked** (this session): `max_names` (4096) guards to a slot, as a peer's decode has
  it, so a transaction may have that many in each of its parts. Checked beside the duplicate-guard check, in the one place
  `change()` and the one place `transact()` pass through, so it throws before anything is sent. Not written yet.
- **2026-12-15, guards across slots, as written** (this session): guards on the first part alone keep the commit's own round;
  with any elsewhere, every guard is checked in a round before it, the first part's too, so that there is one order of events
  to reason about. Guards alone write no record, as nothing would ever need to read it. A part of guards alone is left out of the
  record. The facade takes guards in any slots, and no names; two tests that stated the old one-slot rule were rewritten, not
  deleted: AGuardOnAnotherPartOrOnTheFirstPartsNamesIsRefused, now AGuardNamingOneOfItsPartsNamesOrAnotherGuardsIsRefused, and
  AGuardInAnotherSlotOrOnTheNameIsRefused, now AChangesGuardInAnotherSlotOrAnyOnItsNameIsRefused. A plain guarded change still
  takes guards of its own slot only.
- **2026-12-15, a message too large to send, as written** (this session, within the maintainer's ruling):
  - The accept's size is looked at before any replica is sent it, this node's own included, against `AgreementTuning::max_send_bytes`, which
    a node lowers to what its sessions queue. Reason: left to the session's refusal, the proposer's own acceptor has taken the
    value by then, so the outcome is unknown where it can be a plain no.
  - A transfer's joining nodes are looked at then too. Reason: a move the old set has taken and the new can never be sent would
    hold up every later change of the slot.
  - The session's refusal is still told as standing (`too_large` in `CallOutcome`). Reason: a forwarded operation, and an
    accept sent again whole to a replica that asked, are not seen by the first check.
- **2026-12-15, the standing 400, as written** (this session, within the ruling under "the guard bound and forgotten names"):
  - The rule is one function, `agree::refused_by`: 413, or 400 with the code `invalid_request`. Every other refusal is of the
    moment. Reason: the node, the simulator and a hosted system's own transport must say the same.
  - No split of transport faults was made. Reason: every 400 the agreement layer sends is of the request's content, and a
    frame that cannot be read ends its session with no reply, so the two never shared a code.
  - A prepare's refusal counts only while the attempt is preparing. Reason: told after the accepts are out, it would mark
    that node's accept refused too, and a change it may have taken would be told as not made, not `unknown`.
- **2026-12-15, CORS in 0.16.0 is the admin kit's, bearer tokens only** (asked by Manannan and confirmed by it): its
  console sends a bearer token and calls only `admin::Api` routes, so no Allow-Credentials, no CSRF header, and nothing in
  the bare HTTP core. It did not move to 0.17.0.
- **2026-12-15, a fetch and a names() report no progress** (this session): each is one store load and then its answer, so
  there is no step to note; a load past the round is cut, as on 0.15.
- **2026-12-15, a forwarded operation's progress is its member's calls' own** (this session, within the ruling that a
  frame goes only when work moved): `agree::Agreement::Call` carries a `net::Progress` noted as the call moves, so a
  member serving a forwarded operation tells its forwarder only of bytes and reports that did move. Reason: without it a
  large forwarded compare-and-set is cut at 250 ms and asked of another member; the alternatives were telling while held
  (a wedged member looks alive) or an allowance by size (already refused). 0.16.0 breaks that type already.
- **2026-12-15, ClassWaits: two refinements found in the code** (this session, within the ruling above):
  - available() has a fourth answer, `reserved`: it fits from what is its own alone, so no waiter holds it back.
    Reason: Macha's rule, pinned by ReassemblyUsesItsReserveBesideALowerWaiter, lets reassembly use its reserve
    beside a queued lower waiter.
  - A retry kept by try_acquire_or_notify is also called when a waiter that queued leaves (admitted, gave up or
    no progress), not only at the next release. Reason: a retry held back by a waiter that then gave up would
    otherwise wait for a release that may not come.
- **2026-12-14, admin stream bounds (the coordinating session's rulings):** both options go in 0.16.0, landing after A,
  B and C with the notice asks. The admin kit has not been released, so this completes it rather than changing a
  shipped API.
  - `stream_queue_bytes` has a finite default, which can be raised but not set to "none". Reason: an unbounded queue
    behind a slow reader is a memory fault, and everything that takes outside input is bounded. The default is derived
    from a stated quantity (the largest single event write, times a small stated factor) and named in the docs.
  - `stream_total` defaults to none, because long-lived streams are legitimate. It is plumbed to RouteOptions::total.
  - On overflow the stream ends, the write is told false, and the overflow is counted in the admin metrics with the
    route named. The test is seen red first: a reader that takes nothing, against a faster writer, ends at the bound
    with memory flat.
  - Non-stream routes: total = the route's deadline + ApiOptions::transfer (30 s by default, so 60 s in all), and
    either can be raised per route. The body read is kept off the handler's clock. Reason: the idle bound counts
    progress per byte, so a client sending or taking one byte per bound was never cut off.
  - When the total passes mid-body, the answer is 408; when it passes mid-answer, the connection closes. Each case is
    counted with the route named. Both are tested red first on the stepped clock: a body sent one byte per step, and a
    reader that takes one byte per step.
  - admin.md states the floor the default implies, 1 MiB in 30 s (about 35 KB/s), and names the knob an operator on a
    slow link raises.
- **2026-12-14, the guards advert is per space:** `Agreement::guards_advert(space)` is "agree.guards/<space>",
  published by serve() and withdrawn by unserve(). The design names it "as notice_advert", and that one is per space;
  a node checks guards for the spaces it serves, so the gate asks exactly the question it needs.
- **2026-12-14, notices for 0.16.0 (the coordinating session, after Mimir's Q1 and Q2):** an orphan adopted by a
  commit is notified (previous empty), because a gap in the previous chain on every adoption is a fault; resolution
  notices carry the transaction id and resolved-name count, with the at-most-once caveat and the txn_state()
  fallback documented. Both land after A, B and C, in one squash.
- **2026-12-14, the guarded change (A):** accepted by the coordinating session as designed: guards promised at the
  prepare, checked at the accept, never kept; no marks (built only if a consumer needs "no guarded write lands
  after the guard's change commits"). transact() guards only in the first part's slot, checked in the commit round;
  a failing guard aborts the whole transaction. An intent on a guard waits (finish it) under the deadline, since a
  refusal would hand back an unusable intent. An abort keeps stamping a new changed_at: restoring the old one is an
  ABA on a fencing token and breaks notice chaining; a guard taken before the lock is refused once.

- **The retire linger count is reported by `Node::traffic()` (2026-12-14, Dannan's own).** The coordinating session asked
  for it in the metrics list; `TransportTraffic` was reachable only by a program building its own sessions, so
  `status::TrafficTotals` gained `retire_lingers_cut`, filled where the byte counts are.
- **Nothing is written after this end's retire notice (2026-12-14, the coordinating session's ruling).** A far end
  holding both notices closes without waiting, so any write after this end's notice meets the close ("Broken pipe")
  and is lost anyway. notify refuses with sent(false) once the notice is queued, the reason named; cancel_transfer
  after the far end's last reply is settled locally as cancelled with no write, the caller told; every other writer
  is audited for the same path. One squash, before A; kept to this class, since Mimir waits on A-C.
- **A finished retirement half-closes, bounded by a linger (2026-12-14, the coordinating session's ruling, option 1
  of three).** A cancel or promote crossing the far end's last reply cannot be seen locally, so the cure is at the
  close: a retiring end that has finished shuts its send side and closes on the peer's EOF, so no write meets a closed
  reader, whichever writer it is. The wait is bounded: retire_linger, default the client's dead_after (a peer silent
  that long is dead by the heartbeat's rule), past which it closes outright and counts it. Zero closes outright, as a
  0.15 node. Rejected: no write after the notice with the canceller held for the reply (a wedged far handler would
  hold both sessions until stop(), which the cancel frees today), and leaving the race recorded.
- **Mimir's asks, rulings of the coordinating session (2026-12-14).** A guarded change is gated before proposing:
  refused at the proposer unless every acceptor of the set advertises the guard capability. Refusing on an answer
  lacking the guard verdict is unsafe, as a 0.15.0 acceptor may already have accepted it unchecked and the round
  commit first. Tests: a set with one 0.15.0-shaped acceptor refused before any prepare is sent; an unguarded change
  byte-identical. AppliedWindow's encoding is the caller's at construction, 0.15.0's the default in 0.16.0, both
  decoded for ever; the notes say a cluster turns the new one on only once every node is on 0.16.0. Test a 0.16.0
  node reading a 0.15.0 window, and a new encoding refused by name by an old decoder. C noted.
- **A progress report is told as of its writing, judged by the queue (2026-12-14).** The rule is "reported while
  not yet fully answered" (kept: a reply waiting behind a transfer is still reported). A report queued at a tick and
  written after the last reply says nothing true, and meets a retiring peer's close. The outbound queue, which knows
  what is owed, drops the session's own report when its turn comes and every request it names is answered or
  cancelled. Judged only for reports the session queued: a caller's call_progress through notify() is the caller's.
- **Session.RetiringAdmitsNothingNewAndClosesOnceDrained (the coordinating session, 2026-12-14):** after names(), a
  deterministic test then the fix; both that test and the next one in net_session_test.cpp get their cause found
  and forced, with no tolerance of "Broken pipe" in either. Fixed before 0.16.0 is tagged, and develop's hosted CI
  green again. 39613ed2 (the lintian wrap) accepted.

- **2026-12-14: a forwarded register operation carries its slot.** With a caller's slot function the member's own
  facade, made for the forward, is a default one and would place the name by slot_of, in the wrong slot. So the
  sender's chosen slot rides in `ForwardMessage` after `set`, checked against the table (400 past it), and the member
  makes the operation there. The forward is unreleased (0.16.0), so the wire takes it with no version step.
- **2026-12-14: `q` folds case by Unicode simple folding, not ASCII.** The coordinating session, under the
  maintainer's capability principle (we do not limit function because of our own internals), refused ASCII-only.
  Simple folding (CaseFolding.txt statuses C and S), so Straße does not match STRASSE; no normalisation. Unicode
  17.0.0's file is vendored in third_party/unicode with its licence, and the table is made from it at build time by
  a hand-written generator (tools/case_fold_table.cpp), no library. It goes out in 0.16.0, where q is new.

- **2026-12-14, withdrawn: configured tokens are hashed with SHA-256.** It was recorded here without asking, on the
  kit note's own recommendation, which never named the 0.16.0 design's Q2 (SHA3-256, approved by the coordinating
  session 2026-12-13); accepting the note's recommendations did not change Q2. The coordinating session found the
  drift at the kit's landing. In its place: **tokens are kept as SHA3-256, per Q2**, under the key `sha3_256`;
  the hash comes through the `crypto::Hash` port wired at the root (`Suite::hash` is SHA-384), and the verifier and
  `make_token` refuse a hash whose id() is not SHA3-256.

- **2026-12-14: the kit serves its own OpenAPI route.** The Api adds `GET /api/v1/openapi.json` at
  `<service>:read` in its constructor, so no host can leave it out or let it drift (the contract requires it of
  every service); a list route carries its ListSchema in RouteOptions, set by `add_list` or by hand where the
  route wraps its page. The kit's settings per route are `x-tir-` fields.

- **2026-12-14, the coordinating session: Anghammarad's SNI certificate choice and DNSSEC validation go in 0.17.0.**
  Reason: they are new features, 0.16.0's list is approved and others wait on it, and nothing Anghammarad does needs
  them before its later steps. A reason either must be in 0.16.0 goes to the coordinating session.

- 2026-12-14 (the coordinating session's ruling): the core has two named bounds. `idle` is the wire bound for every
  route: it runs only while a read or a write is pending, with progress counted per write_some, so a quiet stream
  is never closed and a slow but live client is never cut mid-piece. `handler_idle` bounds an exchange held with
  nothing pending; unset it equals `idle`, so existing routes keep their stall protection with no code change, and
  stream routes set it to 0. Reason: a keepalive comment hid the core's fault ("Remove the keepalive and fix the
  real problem"), and making `idle` wire-only alone would silently take stall protection away from Ilmarinen,
  Mimir, Manannan and Aonbharr. Supersedes the heartbeat decision of the same day.
- 2026-12-14: a member's vote reaches the kit through a new non-virtual `Node::votes()`, wired by the root as a
  function, not a new `Nodes` method: the vote is in Node's agreed roster alone, and a pure virtual on `Nodes`
  would break every hosted system's fake. `offset_bound_ms` comes in as a constructor argument, the host's own
  NodeConfig setting. A member silent past silent_vote_timeout keeps its vote in `votes()` (state departed): a
  question for the contract.
- 2026-12-14: `cluster_spec()` returns by value (a function-static would be static state). A module needs a prefix and
  the reverse; a prefix starts and ends with '/'.

- **The kit's module is served straight on the router with the kit's headers, not as an Api open route** (2026-12-14):
  a StaticSite answer bypasses Call, whose deadline would then answer a second time; a `StaticSite::answer` overload
  taking extra headers carries CORS and Vary, the existing overload kept for the ABI.

- 2026-12-14: **A list's cursor carries its sort, filters and q as canonical JSON text, not a digest of them.** Exact
  comparison has no collisions and needs no hash port in the list code; JSON quoting keeps a value holding `&` or `,`
  from passing for another query. The contract asks only that the cursor carry them. The note's "digest" is updated.

- **2026-12-14: the forwarded data transact moves to 0.17.0** (proposed by this session, accepted by the coordinating
  session). Cause: `Registers::Together` refuses a part whose set lacks its coordinating node, so forwarding a transact
  needs a member in every part's set, which may not exist. Doing it properly means coordinating from outside the sets in
  `transact_on`, which is much larger than the single operations, and no dependant needs it now. Under the capability
  principle it is a listed gap, not dropped. In 0.16.0 a transact from outside a set is refused at once with a reason
  naming 0.17.0, never silence and never a partial apply, tested; the guide and the CHANGELOG name the gap.

- **2026-12-14: no op-id memo; the forward's wire takes later fields.** Proposed by this session and accepted by the
  coordinating session. Nothing resends to a member: silence gives unknown, a refused member did nothing, and the
  transport never resends (net/peer_bound.h). A caller's own retry is what compare-and-set is for. Step 5 (the memo
  and its window-edge test) is dropped. Since 0.16.0 freezes the wire, `decode_forward` and `decode_forward_answer`
  pass over bytes after the fields they know, so a later version can append one (an op id, say) that a 0.16 peer
  ignores. The version byte changes only for what a 0.16 peer could not read. Test:
  `AForwardAndItsAnswerReadPastAFieldAddedLater`.

- **2026-12-14: forwards ride the control lane, and a refusal is told apart from silence.** `agree_forward` and its reply
  are control, control-only, as the rounds are: they carry one register's value, as a round's prepare does, and the
  peer-call port places every agreement call as control. `Unanswered` gains `refused`, set when the peer answered with a
  refusal (net::refusal_of), so the forwarder can move on at a refusal and answer unknown at silence, as the 2026-12-14
  forwarding decision below requires; before it, the two reached the caller alike.

- 2026-12-14: forwarded operations move on to the next member at a definite refusal (not in the set, 403, 404, 501, a
  connection that never sent); only compare-and-set also moves on at silence. Set, clear, forget and the data transact
  answer `unknown` at silence (at most once), and the member's op id memo answers a resend to it within the applied
  window. Reason: moving on at silence would let member B apply a set that silent member A committed, over a write
  between; a replicated op table is not warranted, since a local set already gives unknown when its round goes silent,
  and compare-and-set is the tool for a caller that needs to retry. The coordinating session accepted it on two
  conditions: the docs say which operations move on at silence and point callers who need a safe retry to
  compare-and-set; and a red-first forced test of a silent set answering unknown without asking member B.

- **(Superseded 2026-12-15: moved-only progress, `answer_work` removed) 2026-12-14: the wedge remedy is a work bound, `cluster.answer_work_ms`, 60 s (the coordinating session, on my
  recommendation).** Reason: the slow legitimate case is one step that cannot report, so a progress callback would stay
  silent through it, and it would change the store interface. Condition: the bound sits above the longest single step for
  the largest value a node accepts, which the docs state; a node refuses less than the round.
- **2026-12-14: forwarding's first case is a compare-and-set against "absent", its decline carrying the standing value
  (the coordinating session, from Manannan's answer).** The data-form transact stays in the item; split it out if large.
- **2026-12-14: a progress report means the work moved, not that the request exists (the coordinating session).** A handler
  that never finishes on a healthy session is cut at the round, not at the caller's deadline, with a forced test. Reason:
  reporting every held request lets a wedged acceptor hold each call to its deadline, the flaw that ruled out B. The shape
  (a work bound or a progress callback) is recommended above and awaits its answer. A prepare's round bounds silence, as an
  accept's does (accepted with option A): an acceptor slow to keep its promise is not abandoned.
- **2026-12-14: register forwarding goes into 0.16.0, after option A and before the admin kit (the coordinating session, for
  Manannan).** Reason: nodes come and go under the Tir laws, so a later member must be able to write, and Manannan's
  production journal is on 0.16. Transact is in it, as data (Manannan's journal turned out to need only compare-and-set; see below). Once-only must hold for as long as a caller may
  retry: the forwarded deadline is bounded by the applied window, or a late retry is refused, with a test of that edge.
  change() with a closure is not forwarded, by its nature, and that is documented.
- **2026-12-14: the TSan finding's remedy is A, before the admin kit (the coordinating session).** The answering side sends
  progress while it works, so silence means only "not answering". Reason: B breaks the accepted counter-case (a held answer
  is cut at the round), C is an arbitrary bound the capability principle rules out, and the fault is real on a slow durable
  store, not only under TSan. Kept: the counter-case; added: a mixed-version case (a 0.15 answerer sends none and behaves as today).
- **2026-12-14: founding (15f0cbb5) accepted by the coordinating session**, including the act waiting by name on an active 0.15
  node and the admission fix in the sim; item 2a accepted as it stands.
- **Admin kit, 2026-12-14: open routes are handed a Call too** (empty principal), not a bare exchange. Reason: an exchange answered directly would miss the kit's CORS, Vary and no-store headers, which the contract requires on every answer. The preflight's Allow-Methods names every method the API uses (the contract's words), not just the path's. The core's own 500 (a handler that threw or dropped its call) is coded `internal`: the contract's table has no 500 row, so this is put to the coordinating session at landing as a question for the contract.
- **Admin kit, 2026-12-14: an ordinary admin route's core idle is its deadline plus one second.** Reason: with both at 30 s the core closed the connection unanswered while a handler worked (`TheDefaultDeadlineIsThirtySeconds`, red every time on stepped time without it). The deadline already bounds a slow body. A stream keeps `stream_idle`.

- **The admin kit keeps its own deadline (2026-12-14, admin kit):** a route's deadline is a TimeWait per call that answers
  503 `timed_out` if nothing has been answered, not the exchange's `total` as the note had it. Reason: the server's total
  aborts the connection without an answer, and the contract asks for 503 `timed_out`. The note is revised to match.
- **The sim's transport models handshake admission (2026-12-14, founding):** `net::TransportHooks::admit`, which the node
  sets to its `Credentials::admit`, is asked on both sides at each delivery, where a real session's handshake would ask it.
  Reason: without it no sim test could show a refusal at the handshake, and founding's "two foundings never meet" passed
  without anything being refused. Founding tells a refusal once per foreign record, as a warn with the remedy, and lists
  it in `status()`, as the design's "Status line at the merge" requires. The record a session carries is taken when its
  first message arrives, not when it was sent: a handshake runs on connecting, and a message lost on the way makes no
  session. Taking it at send let a message sent before founding carry a stale, unfounded record across the split.

- **An order is gated on develop's tip (the coordinating session, 2026-12-14):** before its gate run each order branch takes develop's
  current tip, so the count reported is develop with the order. Reason: order 78 was gated on a branch without order 120, so the two
  together went untested until the round's run. Done by merging develop into the branch, since a pushed branch is never
  force-pushed; the branch still lands as one squash.
- **The round bounds silence, not a transfer (2026-12-14, accepted by the coordinating session):** `agree::Agreement::Call` takes a
  `silence` after `deadline`; accepts and fetches go with what is left of the deadline and the round as silence, mapped by the node to
  `CallWatch::no_progress`; prepares carry no value and are unchanged. An ABI change inside 0.16.0, listed in the repin notes for
  Agreement's callers (Mimir, Manannan). Conditions: the red test runs a value still crossing when the round runs out (the SimNodes
  test does, on SimNetwork's byte rate), plus the counter-case that an acceptor that stops moving is still cut off at the round; the
  red line goes to the coordinating session. Order kept: the round before 114's follow-ups, since neither is needed for it.
- **Order 78's test change (2026-12-14, accepted):** the lost mover comes back before the recovery; the shape it left (one of the set
  left up) gets its own test, the recovery blocked and reporting what it waits on (Resume here 2a).
- **Order 114's follow-ups, shapes taken 2026-12-14 (this session; the coordinating session may overrule):** `exchange_parallel`
  defaults to 32, a bound no ordinary cluster's pass meets, so it protects only against a huge roster's burst of roster replies (a
  real limit, no nanny), and 1 gives back one peer at a time; 0 is refused, as a pass needs one. A pass still ends with its slowest
  exchange, so the gain is a pass that costs its slowest exchange, not their sum. Gossip's back-dated `seen` trusts the record's
  stamp on this node's wall, as load() already does, and assumes the walls agree well within dead_after; a stamp ahead counts as
  now. Done while order 78 waited on its build; the round stays next after 78.
- **Order 78 keeps message_version** (2026-12-14): the new field is trailing and written only with a pending move, so a 0.15.0 asker
  reads every other answer unchanged; bumping the one version all agreement messages share would split a rolling upgrade.
- **Founding: clearing a record discards the values agreed under it** (the coordinating session, 2026-12-14): the Status line and
  the guide say so and tell the operator to carry the values across first. Nothing agreed is lost without telling the operator.

- **Founding without a founder moves into 0.16.0** (the maintainer, relayed 2026-12-14, overruling 0.17.0): Manannan's three production
  nodes run as one cluster with no genesis set and are never restarted two at once, so live adoption from the roster is their only way to
  agreement without a split. Order: 120, 78, the round, 114's follow-ups, founding, then the admin kit. Added: live founding with no
  restart and no refusal window, and a rolling upgrade from 0.15 that does not split the roster.
- **Founding, the coordinating session's reviews of 2026-12-14:** the founding is a single-decree Paxos whose quorums are every node
  of the founder's view, with acceptors refusing a view that lacks a node they count active (a majority of the record's set lets two
  connected founders choose disjoint majorities); liveness is the only cost of a one-time act; a double founding is reported at the
  merge in plain words with the operator's recovery, and a blocked act names what it waits for. Built after 114's follow-ups, before
  the kit.
- **D3, two last points** (the coordinating session, 2026-12-14): a read past read_deadline before the head answers 503 `unavailable`
  with Retry-After when set, not 500 (a slow store is a passing condition); the fields sit in ServeOptions.
- **The coordinating session's answers of 2026-12-14, all for 0.16.0 unless marked:**
  - Advert defaults: one `max_advert_bytes` of 1 MiB replaces `max_adverts` and `max_advert_value`; the count is bounded only by the
    wire's u16; `max_advert_key` stays 256; Fanout's interest bound becomes a matching (iv) setting; the startup check refuses a
    `max_advert_bytes` above `roster_limits.max_bytes`.
  - Admin kit note accepted with its four recommendations (the first withdrawn: the design's Q2 is SHA3-256, see
    above): SHA-256 over 32 random bytes (a high-entropy token needs no Argon2 and
    SHA-256 holds post-quantum), per-route step-up in the kit, event streams with no deadline beyond idle, the tool named
    `dannan-admin`. The note's estimate is dropped (the maintainer's rule: no estimates). Passed to Tir Admin. The kit comes first of
    the new work.
  - (iii) digest names: (A), mapped in Agreement at the proposer; listings show the digest form with the decode helper public; a store
    that must list full names decodes the envelopes of its long names only; the reserved-prefix refusal stands.
  - D3 accepted: a `std::string` piece, 405 for another method; passed to Aonbharr; after the admin kit.
  - Aonbharr's four D3 additions (a24b7c82), accepted and folded into the note (a316b26f): `Representation::status` (Range and the
    conditionals not applied off 200, HEAD reading nothing); the encoded bytes are the representation, Vary and Content-Encoding sent
    on 200, 206, 304 and 412 with Vary kept on 304 (RFC 9110 15.4.5); `ServeOptions::retry_after` on an unavailable 503; and
    `ServeOptions::read_deadline` (default the route's idle deadline), since serve() must not rely on a source's own deadline.
  - Order 78: (a), the names answer carries the pending set.
  - Order 120: yes. A test comes from the specification; line 1121 asserted more than `contract/ack_level.h:32` promises. The new test
    red first, then 1121 changed under the new rule, every other line kept; the commit records that the line misread the contract.
  - The size-blind round: (a). A round bounds silence; a moving transfer is bounded by its no-progress watch. (b) guesses at a link,
    the kind of guess refused. The 20 s TSan deadline is checked with the fix in, on the hosted runner, and raised only on evidence.
  - Order 114's findings: (1) an order: a pass's exchanges run in parallel, bounded by a setting, so one unreachable peer never delays a
    reachable one; (2) gossip back-dates `seen` from the record, as load() does, with a test that a peer dead for hours is not active
    through gossip.
  - Tir Admin's six refinements to the admin kit note, accepted by the coordinating session (folded in, d9714df9; 1, 3, 5 change
    shapes, settle them first): (1) step-up carries max_age beside acr per route, Principal gains auth_time, the RFC 9470 challenge
    adds max_age="<s>" (Tir Admin adds it to admin-api.md to cite); (2) no ordering of acr values: a route lists the acr values it
    accepts, the principal's must be one, Lugh's adapter maps its own levels; (3) lists from a store in version one:
    page(spec, source, query), a source reads in key order with the filter pushed down, a vector is one source; ListSpec's q ignores
    case, time fields take range filters; (4) the manifest and module get the Api routes' CORS origins though StaticSite serves them;
    no-store covers /api/v1/, /health, /ready only; the content-hashed module is max-age=31536000, immutable, the manifest no-cache;
    (5) an event stream ends when its credential does: Verdict carries an expiry, the kit closes the stream at it, the client
    reconnects with a fresh token; the idle bound is a named setting with a stated default; (6) 503 busy and 429 rate_limited are "a
    host's own" unless the kit sends them, then each has a setting; with no limit given a default page size, a setting at or below the
    ceiling, its default named; read_json answers 400 invalid both for a body that does not parse and for a Content-Type
    other than application/json (corrected: 415 is not in the contract's errors table, and a code uses only its statuses). The
    max_age line is in admin-api.md at Tir Admin's develop c9324fa; the challenge carries acr_values, max_age, or both. The revised note's commit goes to the
    coordinating session, who passes it to Tir Admin.
  - The 0.16.0 guide carries dagda-ee's lesson: a deadline handed to a Dannan wait comes from the node's TimeSource, not
    `contract::Clock::now()`.

- **A guard a whole-node test cannot reach is forced in its own unit test (2026-12-14, Dannan's own).** The restart test's frame
  is kept out by the stop's order before any of the three looks behind it is reached, so taking them out left it green. Rather
  than reorder the stop for a red that would race, each look got a test where the order is the test's own (Session, Scheduler),
  and the restart test names the order as its guard. Reason: a red must fail every time (deterministic proof).
- **The escape's last resort writes through std::cerr (2026-12-13, Dannan's own).** IocCheck flagged a `::write(STDERR_FILENO)`
  in node_program.cpp; adding the root to the check's file-write allowance would loosen a test, so the last resort uses the
  stream the file's other stderr lines already use.
- **Manannan's conditional write is already offered (2026-12-13, answered to the coordinating session).** Registers::change
  (one name, decline to write nothing) and Registers::transact (several names, locked and read at the agreed state, all or
  none) are the call; no 0.16.0 item. The caveat given: a value over 16 MiB never commits in 0.15.0 (the capacity fix).
- **A refusal for good reaches the agreement as `agree::Unanswered{why, standing}` (2026-12-13, Dannan's own, within the
  too-large ruling below).** `Agreement::Call`'s `done` takes `Unanswered` in place of `std::string`; it is made implicitly
  from a string, so existing callers compile unchanged. The node's adapter marks a 413 standing, and nothing else: a 501 or
  404 may be a peer still starting. A standing refusal counts as the accept refused there (taken nowhere). The change
  ends once every answer of the attempt is in and the refusals leave no majority, with "refused for good by too many
  replicas to commit: <the peer's text>". Reason: ending at the second refusal while a third replica is silent would
  call every such end unknown, and waiting for that answer is bounded by the round, not the deadline. One refusal
  of three still lets the other two commit. The ABI changes, so this ships in 0.16.0.

- **The HTTP server guards each handler call; run_io stays the last line (the coordinating session, 2026-12-13).**
  Reason: a handler's throw as it starts is one request's fault, and every hosted system (Ilmarinen, Mimir's dashboard,
  Manannan's admin, Aonbharr) ended its node on it. Before the answer has begun it is a 500; after, the connection is
  aborted; either is ERROR with method, path and what(), and counted. Later callbacks are not wrapped one by one;
  run_io logs anything else before the process ends. Both go on one branch: one subject, one red and one green run.

- **A request larger than its queue's whole bound is refused as 413 too_large, and no default queue is below what
  a default session accepts (the coordinating session, 2026-12-13).** Reason: such a request can never be served,
  so "overloaded, try later" made every large commit retry to its deadline and fail as a bare "not committed".
  It is refused as a standing refusal, logged at WARN and counted; the sender fails at once with the reason.
  control_pending_bytes and data_pending_bytes default to 256 MiB, the fast queue holds a whole roster, and a
  node refuses at startup a ServerLimits below its SessionLimits::max_message_bytes (fast: RosterLimits) naming
  the setting. AQueueOverItsByteBoundRefusesAndCounts changes its assertion to too_large, with the coordinating
  session's yes: every case in it was a lone oversized message, and none was overload; a true-overload test
  sits beside it. Memory: the queues are class shares of the node's 768 MiB RetainedMemoryLedger, which leases
  every queued frame, so the worst case stays 768 MiB per node and does not grow with peers; the docs say so.
  512 MiB values come through pieces, not larger messages.

- **StaticSite serves from disk through storage::FileSystem (the coordinating session, 2026-12-13).** Only
  `StaticSite(StaticSiteOptions, storage::FileSystem&)` in 0.16.0: a default disk adapter inside StaticSite would break IoC,
  and the existing port (list, stat, open, read_at; PosixFileSystem, FaultingFileSystem, the sim disk) beats a new
  `SiteFiles` port: one port, the fakes exist, no second disk adapter. `storage::Entry` gains `modified_ns` (st_mtim; the
  fakes' own clock), in the 0.16.0 ABI window. Bodies stream; a bounded LRU cache; the ETag is a digest of path, size and
  mtime in nanoseconds, which the docs say (a same-size rewrite inside the clock's resolution keeps its ETag). A read that
  fails mid-stream ends that response cleanly, keeps nothing broken in the cache, and is tested with FaultingFileSystem.
  The CHANGELOG gives the one line each root needs; Lir, Louhi and Kvasir are stopped, and the coordinating session tells
  Mimir when it moves to 0.16.0. Why: files of any size and number without loading them all, and IoC.
- **Cluster priority (the coordinating session, 2026-12-13):** Ilmarinen first (the maintainer's P0, source management),
  ahead of Dannan.
- **Content coding uses zlib (the maintainer, through the coordinating session, 2026-12-13):** gzip and deflate for Aonbharr's
  D5, on the `dannan/encoding/zlib` wrapper Dannan already has (zlib was a dependency already; the ask for approval was
  needless, and corrected with the coordinating session). Brotli and zstd only if Aonbharr asks.
- **No sign-in by pasting a token into a page (the maintainer, through the coordinating session, 2026-12-13):** "You never
  sign in by pasting a token in a webpage - this is a hard rule everywhere for everything." Any Dannan web surface offering
  it is reported to the coordinating session and removed. Dannan has none; bearer tokens made by `dannan-admin token` are for
  programs. Aonbharr counts as a dependant under the capability principle: its asks of Dannan are dependant need.
- **CMake says 0.16.0 on develop (the maintainer's yes, 2026-12-13):** a version bump only, so the abi job compares with the
  minor in work; a release still needs a fresh yes.
- **A dependant is never capped by Dannan (the maintainer, through the coordinating session, 2026-12-13):** "We don't limit
  functionality to make things easier for ourselves or because of some arbitary underlying limit. Mimir is a Redis compatible
  server, so it must ALWAYS be as capable as Redis." A bound of Dannan's that reaches a dependant's users is a defect: it is
  made configurable or lifted. Its first consequence, transactions of any
  size, was dropped on 2026-12-15. Clarified (the maintainer,
  through the coordinating session, 2026-12-13): "Dannan / Dagda are special cases. Their capabilties are what other sessions
  need from them." Dannan's yardstick is what its dependants need, not a reference system, so CLAUDE.md gains no line; the
  capacity item stands in full. The CMake bump to 0.16.0 on develop (to clear the abi job) is with the maintainer, not a yes.
- **Everything planned is in the minor in work (the maintainer, through the coordinating session, 2026-12-13):** "ALL new
  functionality planned until the end of time is 0.3.0. We MIGHT descope and leave more for 0.4.0, but we only plan one minor
  version ahead" (Mimir's numbers as the example). For Dannan every planned feature is 0.16.0's; leaving one out is a deliberate
  descope, proposed to the coordinating session with its reason, which takes it to the maintainer. No later version is numbered
  or planned. Reason: one minor ahead is the only plan; work does not drift onto future numbers.
- **A listener certificate is revoked by a zero-node revocation (the coordinating session's ruling, 2026-12-13):** zero node id,
  non-zero serial, matched only against a no-node, non-CA leaf of the same issuer; `listen::ClientTls` gets an injected `revoked`
  check; a tool's revocations file goes through the gossip decoder and refuses the connection when named but unreadable. Reason:
  `Revocation` names a node and a listener leaf names none, and no client checked revocations; dropping revocation would leave a
  leaked admin key trusted until expiry. Details and conditions in the design note, section 3.
- **A release only for new functionality, a need, or batched fixes to a version in use (the maintainer, relayed by the
  coordinating session, 2026-12-13):** "there should only ever be a release if we have new functionality or something needs
  it", amended: "Or, if there's software in the wild and it's a bug fix - but not 10 patch versions for ten bugs - one patch
  version for 10 bugs." Being staged or tagged is no reason to ship. A request for a version names the new functionality or
  what needs it; fixes alone wait, or go out together in one patch. No tag, bump or staging without the coordinating
  session's yes, as before. Reason: less version churn. 0.16.0 passes the test: it adds functionality.

- **The peer-learned address uses the handshake's observed address, with no new wire type (the maintainer, 2026-12-13).**
  The post-quantum handshake's authenticated ack already carries the address and port the server's socket saw the dialler
  at (`Established::observed`, channel.cpp:228), and `reach::Paths::observe` (paths.cpp:1636) already reads it from fresh
  probe-lane dials. So design section 4's `address_seen` request is dropped: there is no wire change and no 'unknown' case.
  `PublicConnectivity` gets an injected peer-view port. The node's adapter makes fresh probe dials to direct public peers and
  returns each one's observed host; the address is taken on a majority, else none. The lookup runs only with no capable peer;
  the simulated network answers through a fake of the port.

- **Repin-once overruled (the maintainer, relayed by the coordinating session, 2026-12-13):** consumers release on 0.15.0 now
  and move to 0.16 only for its own features (Aonbharr's listener and stand_down, perhaps Mimir's ML-DSA certificates). 0.16.0
  is built in its order as before; its public types still land early. The entry below is superseded.

- **The forge's Dependabot branch forced level (the maintainer, 2026-12-13, through the coordinating session and then
  directly):** upload-artifact-7 on the forge was set to GitHub's 36b2b1fc by a force-with-lease on 53468f91, that branch only.
  Reason: the forge is a carbon copy of GitHub, and GitHub had rebased the branch. No other force is authorised.

- **(Superseded) Every dependant repins once, onto 0.16.0 (the coordinating session, 2026-12-13).** Dagda 0.9.0, and through it Manannan 0.6.0,
  Ath, Aonbharr, Ilmarinen 0.2.0 and Mimir 0.3.0, build on 0.16.0; nobody ships on 0.15. Reason: the SONAME is major.minor
  (dannan/CMakeLists.txt:132), so 0.16.0 forces a rebuild anyway. Effects: 0.16.0 is on the critical path; the order stands; the
  public type changes (`listen::CertificatePaths`' second pair, the reach status fields, the kit's interfaces) land early and
  stable on develop, ahead of their behaviour, so the final repin is only a pin; the kit's design note goes out as soon as it
  is ready. No tag without the coordinating session's yes.

- **Workflow actions pinned by commit (the coordinating session, 2026-12-13, at Ilmarinen's notice).** Every action in every
  workflow is named by full commit sha with its version in a comment; each workflow grants `permissions: {}` and each job the
  least it needs (contents: read; CodeQL analyze also security-events: write). Reason: a moved tag must not change what runs.
  Dependabot updates the pins; its pull requests are reviewed like any change and fall under the develop and main CI rule.

- **The peer-learned address is asked over a fresh dial (the maintainer, 2026-12-13):** a peer sees a node's real source address
  only on a connection the node opened; two peers share one control session, so for one of them the peer dialled and sees only the
  address it dialled, and the design's two-node test (zero lookups) would fail. The asker sends "the address you see" on a short
  connection it dials itself, as the dial-back probe does, and the peer answers with that connection's source address. Still a new
  request type, as designed; the handshake is unchanged. Rejected: carrying it in the handshake (changes the handshake), counting only
  answers on accepted sessions (a node only ever dialled would fall back to checkip).
- **Versions wait for the coordinating session's yes (the maintainer, relayed 2026-12-13: less version churn):** no tag,
  version bump, release, package build or staging, or announcement of a version without asking it first and waiting for a fresh
  yes, given when the work is done; that includes versions already planned or approved (0.16.0, any 0.15.x). Feature branches,
  develop, gates and test runs go on as usual. When a version seems due, say what it carries and why it cannot be folded into a
  later one. Staged packages stay as they are; the coordinating session handles the signing alerts. Why: fewer versions, changes
  folded together. This supersedes "tag on gate" and "release when done" for the version step.
- **The 0.16.0 design is approved in its order (the coordinating session, 2026-12-13, on 0c41ef02):**
  - Q1: the namespace is `dannan::admin`.
  - Q2: tokens are stored as SHA3-256 hashes of 256-bit random tokens, the bytes from the Suite's entropy port.
  - Q3: `/ready`'s `why` names the checks that are not ready, never their detail.
  - Q4: `openapi.json` is the kit's own paths plus a fragment from the service.
  - Added by P0: each fallback has a named retirement step, watched by a count. The ECDSA certificate retires when the
    per-handshake count shows browsers take ML-DSA; checkip retires when the lookup count shows every node has a capable
    peer.
  - Added by IoC: the hash store goes through a port with a fake.
  Why: the design kept to the contract and the rules. The additions close P0's "then retire the fallbacks" and the IoC
  rule.

- **Post-quantum only where both ends are ours, fallbacks retired (the maintainer, relayed 2026-12-13):** "move all encryption that
  we control both ends of, and all certs we run, to PQE ASAP with minimal fallbacks, then retire the fallbacks." Every fallback is a
  named Relaxation with a WARN per use, a refuse setting and a named retirement step; one without a retirement step is a finding. For
  Dannan: `reach.external_ip` retires by the peer-learned address (0.16.0); the kit's ECDSA browser certificate retires by its refuse
  setting once browsers take ML-DSA. Why: it extends P0, and a fallback with no end stays for ever.
- **The two-certificate listener WARNs per handshake that used ECDSA, plus a count (2026-12-13):** not once where configured, as the
  coordinating session first wrote; P0's "WARN per connection" (the maintainer) governs, and the coordinating session agreed.
- **The release's trials are rebuilt against the tagged packages (2026-12-13):** the upgrade trial's `dannan-node` is compiled against the
  unpacked libdannan-dev 0.15.0 by its CMake package, not reused from an earlier build, so the trial runs the shipped library.
- **No 0.14.3 for the signed-char moved names (the maintainer, 2026-12-13, asked with a 0.14.3 recommended):** "0.15.0 only". The fix
  ships in 0.15.0; no amd64 package of 0.9.0 to 0.14.2 exists, and nobody we run is exposed.
- **"Agreement" in the admin routes meant the partition reading (the coordinating session, 2026-12-13):** served as
  `/api/v1/dannan/partition`; `/agreement` stays reserved, and a view of `dannan::agree` is a new question if a host asks.
- **The Dannan admin routes take the host's scope, `<service>:read` (the coordinating session, via Tir Admin, 2026-12-13):** each
  service serves them from its own kit, and admin-api.md's rule is that every route of a service needs one of that service's scopes.
- **The need_whole double apply goes into 0.15.0, as its own squash commit (the coordinating session, 2026-12-13):** it corrupts data,
  which is the stated exception to "anything found from now on goes to 0.16.0". The mend counts a need_whole answer as neither refused
  nor taken. A second test of the same order with a repeatable change is owed, so the mend cannot turn every need_whole into unknown.
- **No 0.14.3 for the need_whole fault (the coordinating session, 2026-12-13):** no project we run is exposed: Mimir's changes are
  repeatable and send no deltas, and Dagda does not call the agreement. The fault is named in 0.15.0's changelog under fixes.
- **Order 87's outcome was never unknown (the coordinating session accepted, 2026-12-13):** only `decide()` sets a transaction's
  unknown, so condition 1 was met by the code as it was; only the reason text changed.
- **Order 87 keeps the floor; contention on a first lock may abort, never end unknown (the coordinating session, 2026-12-13):** of
  (a) accept the cost or (b) hold 87 for a mend keeping the older transaction committing under partial refusal, (a). Its reason: no sound
  way is known to tell whether a reader saw a record laid at a minority, and a client can act on an abort but not on unknown, so the
  abort must be definite, shown by evidence that nothing was laid at a majority.
- **The exposure statement (the coordinating session, 2026-12-13):** the double apply reaches only changes that are not repeatable,
  or that claim to be repeatable without honouring it; shown by the marked case ("vx" with and without the mend). It is 0.15.0's
  CHANGELOG wording.
- **No push to develop while a gate run is open (the coordinating session, 2026-12-13):** a notes push cancelled the gate's hosted
  run. The `ci.yml` change waits for 0.16.0, since making it now would itself cancel the open run and put a workflow change between
  the gate and the tag.
- **No call to lower the HLC ceiling (the maintainer, 2026-12-13, asked interactively):** Dagda asked for one for dagda-restamp (a
  stopped node whose ceiling ran ahead). Of operator attestation, a floor reported by hosted systems, log only, or none: "Do not add
  it". Lowering can reissue a (stamp, node id) in any hosted system. A node whose ceiling is ahead waits for real time, or takes a new
  identity. Dagda and the coordinating session are told.
- **The level-0 pinned circuit is mended in 0.15.0 (the coordinating session, 2026-12-13):** a pair that passes or fails by timing
  is a flaky test, a gate with a red job has not passed, and a circuit pinned until a route dies is a liveness fault in the bottom
  layer. Order: a forced test red on 2ee8010d, the mend, the input read, one hosted run and the signed-char suite on the mend.
- **The level-0 mend's shape (the coordinating session, 2026-12-13):** not a parked read at end-of-file alone, since a session with
  more than one chunk queued ahead of its end parks one and stops again. Whenever the pump is held by its window, it waits for credit
  up to `finish_wait` on the node's time, restarted by any credit; if none comes it closes with its count exact, at end-of-file or not.
  A far end that pays no credit for the finish bound is already a dead circuit; one that pays slowly is never cut. The parked chunk is
  left out. A third forced test, with two or more windows still to read, is owed and written (7aaf3bf3).
- **SimNetwork hold and release by message type is 0.16.0's first item (the coordinating session, 2026-12-13):** it is the seam that seed
  loops stood in for; 0.15.0 takes no new feature.
- **Work resumes, and order 87 lands without another word (2026-12-13):** the maintainer, in this session, ended the stop of 2026-12-11;
  the coordinating session confirmed its go-ahead for 87 stands, on the whole suite once and a read of every changed file that takes
  peer, stored or network bytes. Its reason: the mend's four points were checked by reading and accepted before the stop.
- **A recovery that cannot finish a slot's second move does not hold 0.15.0 (2026-12-11, with the coordinating session; order 78, by reading):**
  the node goes on refusing to vote, so no value is lost, and any other call on the slot ends it. 0.14.2 finishes no such move either: it
  passes to the next slot and votes with no record of the move, so 0.15.0 is the safer, though 0.14.2 comes back where 0.15.0 may not.
  It is a known limit in the changelog. Its test is the first order after the tag, red before any mend, and ends with the node voting again;
  with it, every place that asks under the genesis set for want of a record is looked at.
- **No clang or sanitizer run on the build machines for the move's mend (the coordinating session, 2026-12-11):** 0.15.0 has had its one of each,
  the maintainer's rule is once per release, and a finding is checked by the configuration that found it. The hosted jobs run theirs.
- **The gate's signed-char run is CONTRIBUTING.md's command for now (2026-12-11):** a step of its own in `tools/ci.sh` would cost a whole build to
  try, so it is added with 0.16.0's first gate, which runs it anyway.
- **The move's mend files each answer's value under its own name in one map keyed by string (2026-12-11, with the coordinating session):** no
  second comparison of names is left, so a name that was read cannot go out without its value, and no separate check for that is needed.
- **Every gate runs the whole suite once more on a Pi built with `-fsigned-char` (2026-12-11, with the coordinating session).** Our machines are
  arm64 Linux, where `char` is unsigned, and the move's loss of high-byte names showed on hosted x86-64 alone, for 18 releases.
- **The move's mend is ordinary work, pushed to develop before its release (2026-12-11):** it is a correctness fault that shows when an
  operator moves a slot, and nothing a caller does to a running service sets it off.
- **The relayed calls hold the tag only if 0.15.0 is worse there than 0.14.2 (the coordinating session, 2026-12-11).**
- **`issuing()` false for a ceiling far ahead does not hold the tag (2026-12-11, with the coordinating session):** it costs availability on one
  node and neither loses nor repeats a stamp. A host that issues none asks `Nodes::clock_in_bounds()`; Mimir has that in its plan, with a
  test first. The tag note says it.
- **The forge is a carbon copy of GitHub, every branch and tag (the maintainer's rule; the coordinating session's correction,
  2026-12-13):** the earlier forge hold was the coordinating session's error, not the maintainer's word, and is withdrawn.
  CI and CodeQL were off for the rewrite's push alone (2026-12-11).
- **0.15.0 is squashed by taking the branch's tree (2026-12-11):** develop's one commit of its own was the merge of 0.14.2, whose parents the
  branch holds, so a three-way merge could only conflict with what is already in it.
- **Nodes whose clocks all disagree all stop stamping (2026-12-11, agreed with the coordinating session).** No majority says which clock is
  right, and a reader that relies on the bound (`agree/operations.h`) would be wrong on every one of them. A host that would rather go on,
  as Lugh's signing does, decides so for itself from the offsets and their ages. The clocks guide says what an operator sees and does.
- **The export check is told Asio's names (2026-12-11),** rather than the library hiding them: they are Boost's and weak, and Dannan and its
  host must share one copy. A strong symbol of the same name is still refused.
- **An unreleased fix for a fault usable against a running service stays on this machine until its release (2026-12-11, from the coordinating
  session),** with a bundle under `../backups`: the forge can be read without signing in, so a branch there is as public as on GitHub.
- **The rewritten history is pushed to both servers before the tag (the maintainer, 2026-12-11)**, rather than 0.15.0 tagged on the old one
  and its ids changed under whoever pins it. Dependabot's pull requests are left as they are.
- **The rewrite is done by our own script, not filter-repo (2026-12-11, after Ilmarinen's):** filter-repo carries cited ids in messages
  alone, and the notes cite over a thousand. A commit that cites another is rewritten after it, whichever branch that one is on.
- **Private projects are "a private project" in the history, example.net is example.net, and git.tomcully.com stays (2026-12-11, the
  coordinating session).** tomcully.com is a public site and stays; only its repository's name goes.
- **The container that stands for hosted CI is given SYS_NICE and the host's user namespace (2026-12-11),** rather than its steps running
  at nice 0 or the test being changed: the cluster's rule is nice 19, and `Command.ItRunsAtItsNiceValue` has to lower that to 7. The kernel
  looks for the capability in the host's namespace, so under Docker's remapped root the capability alone does nothing (tried).
- **An upgraded stream lets its connection go once that has ended (2026-12-11),** rather than the guide telling a route not to keep its
  streams: keeping them is what a service with sessions does, and its destructors would never run.
- **TSan's and ASan's whole suites run again on the final code (2026-12-11),** not only the 382 related tests: few files are built anew, and a
  whole run on the tagged code needs no argument about what the last two commits reach.
- **`SimNodes` gives a node's clock by an accessor (2026-12-11),** not by a wider `configure` hook: the hook's shape stays as its users have it,
  and the clocks are there before any node starts. Into 0.15.0, as it is 0.15.0 that took the clocks out of `NodeConfig`.
- **A transaction's record is told to no hosted system (2026-12-11),** by notice, repair or recovery alike: the design says so of notices, and a
  host cannot read it. Recovery still catches the acceptor up on it. The mend goes into 0.15.0, whose fault it is, before the suite runs.
- **`.clang-format` names `DANNAN_API` under `AttributeMacros` (2026-12-11),** rather than the two lines being rewritten: clang-format 19 took
  `struct DANNAN_API X {` for a braced initialiser, 22 does not, and with it both accept all 396 files as they stand. The format check is
  run with 19, CI's version; the Mac's alone proves nothing.
- **The gate's fuzzing is by libFuzzer with the library instrumented too, 5 minutes a target (2026-12-11).** Built with GCC a target is a replay
  driver that finds nothing new, and with only the target instrumented libFuzzer has no coverage of the parsers to steer by.
- **The docs gate takes new headers whole, and in older ones only what 0.15.0 adds or changes (2026-12-11)**, as 0.13.0 and 0.14.0 were
  tagged. `storage/file_system.h` is on the gate whole although older, as the fault injector's overrides take their text from it.
  `http/carried_stream.h` is not: it is internal and not installed.
- **Atomic commit and admission land as two commits split by file, not by history (2026-12-11).** Their mends are interleaved, and only
  `Admission`'s own files stand apart. The fixes to moves and former members go with the first, as transactions rest on them too.
- **A constructor's documentation claims an exception only where the code throws one (2026-12-11).** Most components require their time
  source and do not check it, so their headers say "required", and no check was added to make a sentence true.
- **An internal function that a test calls is compiled into the tests, not exported for them (2026-12-11):** `http/head.cpp`, as
  `macha_import.cpp` already is. An export made for a test would be interface a patch may not change.
- **The ABI suppressions stay (2026-12-11):** std's and Boost's template instances are still exported, weakly, as the interface is marked
  without a version script, so both are still noise to abidiff.
- **The export check runs in CI's `release` and `clang` steps, not in a step of its own (2026-12-11)**: both build the library
  anyway, and the two compilers may emit different instances.
- **Doxygen reads `DANNAN_API` as nothing (`PREDEFINED`, 2026-12-11)**: expanded, it broke the parsing of every marked function.
- **An upgraded stream may outlive its server or client, but not the io context they ran on (2026-12-11).** upgrade.h states it as the
  contract, with no guard. Reason: its socket and strand are the context's own objects, as with any Asio stream.
- **The upgrade page promises no way back from 0.15.0 (2026-12-11).** 0.14 cannot open a version 2 custody, and putting back an older
  copy of the sealed counters could repeat a stamp. So docs/upgrading.md offers no rollback, rather than one nobody has tried.
- **`dannan-custody ceiling` takes no lock (2026-12-11).** Every state file is replaced whole by a rename, so a read beside a running node
  sees whole files; taking the lock would write to the directory, and refusing would hide the ceiling of the node asked about.
- **The HTTP client's connection shares its exchange's strand (2026-12-11)**, `ConnectorConfig::strand_per_stream` off. Reason: everything of
  one exchange is then in one order, and an upgraded connection is told why it ends before the connector closes it.
- **A joining node that asks for a value after a finished move is not waited for (2026-12-11).** The run's own change goes out at once, above
  the move's ballot; the node lags like any minority until a read, a catch-up or a change gives it the value. Sending the value whole
  at first would undo what the catch-up before a move is for.
- **NIST's vectors are kept as they were generated, outside the formatter** (2026-12-11): folded, each case is hundreds of lines that no
  one reads and every later change of a formatter touches.
- **A refused certificate is named for what it is** (2026-12-11, agreed with the coordinating session). `identity::free_of_rsa` stays the
  one judgement, and `identity::refused_algorithm` only words it, so the two cannot come to differ on what is taken. Reason: an ML-DSA
  certificate refused as "RSA" sent Aonbharr looking for RSA that was not there.
- **A sealed counter's held value moves only once its write is durable** (2026-12-11, agreed with the coordinating session), and a re-seal
  keeps the old key until then. Reason: a caller refuses older state, or issues stamps, on the counter's word, and a value that is only in
  memory is lost at the next start. A note stays readable at once, by its own contract.
- **A check that finds nothing to check fails** (2026-12-11). Reason: `git ls-files` in a tree without its .git lists nothing, and the
  format step passed on it.
- **The HTTP upgrade's shape** (settled 2026-12-10). `http::UpgradedStream` is a port, as `Requester` is, so a consumer tests against
  its own, and `http::Upgrader` is apart from `Requester`, whose fakes stay whole. No bytes is the peer's end. A read past its deadline
  loses nothing, what arrives later being the next read's; a write past its deadline ends the stream, as part of it may have gone.
  One read and one write at a time, a second refused. Letting the stream go closes it, a write in hand first. An upgrade that cannot
  be leaves the exchange unanswered, so the handler answers as it likes. An upgraded stream is no longer an exchange: it leaves
  `in_flight`, the idle deadline and the total, and the listener's limits hold. `Server::stop()` and `~Client` end it, so neither
  waits for ever on one.
- **One object owns an HTTP exchange's place and gives it back once, however the exchange ends** (2026-12-11), rather than a release
  added to each way it can end. 5af5355, which describes the fault and is on both servers, stays as it is, with no rewrite for it (the
  coordinating session).
- **0.14.2 carries the HTTP server's two fixes alone, ahead of 0.15.0's work** (the coordinating session, 2026-12-11), because services
  on 0.14.1 are exposed to the first. For the same reason nothing about it was pushed before its gate had passed.
- **The `AppliedWindow` rework keeps its spans in 0.15.0** (2026-12-11): every rule of it has a test that fails without it. Its limit, a
  false "unknown" and never a double apply, is documented; Mimir's count of drops is weighed for 0.16.0.
- **The hybrid clock refuses once it is too far ahead** (the maintainer, 2026-12-11: "Refuse (Recommended)"). Once its stamp would be
  more than `max_ahead` (5 s by default) past the machine's clock, `now()` throws `ClockOutOfBounds` until real time catches up. Such
  stamps are refused by every peer anyway, so the node says so at once. Reads and other nodes go on. In 0.15.0.
  As built: `issuing()` is false then too, but `clock_in_bounds()` and `true_time()` keep the peers' judgement alone, as the
  clock itself is right again. The check `dannan.clock` reads degraded, not not_ready: such a node serves everything that needs no
  new stamp, and clocks set fast together and corrected together would otherwise take every node out at once. A stamp received
  in that state is still judged by the wall and admitted; the receipt carries the last stamp made, and none is issued.
- **The agreement reads its deadline again before each thing it sends** (2026-12-11): when a value has been fetched, after the change
  function has run, and before an accept is sent again whole. An answer already on its way that completes a majority still
  counts, as it sends nothing new and tells the truth. A transfer's further sends are left as they are.
- **Leftover transaction records are finished by a call, not a timer** (2026-12-11). Only an owner's death between its last give-back
  and its clear leaves one, so it is rare; a timer would cost every space a listing of its names.
- **The acceptor, not the writer, judges whether a move is making progress** (2026-12-11), by the steps it sees itself, in memory only.
  The slot's promise outlives a settled move, so it cannot tell a live move from an old one; a writer that never met the move
  would pass it anyway; and nothing on the wire or kept has to change. Each step renews one hold (`move_hold`, 500 ms, a setting;
  0 turns it off), so a dead driver's move is passed once it is over. A move that takes no step holds the slot once in eight
  holds, so one that gets nowhere cannot keep writers out.
- **Cleared transaction records are purged in bounded batches, by a purge that declines a name holding a value** (2026-12-11).
  Deleting a committed record before its intents are resolved would lose the commit. 64 names to a slot alone would be a large
  bound over 8192 slots, hence the cap for the space; both are settings, as a host may want others. A batch that fails is left to
  `txn_sweep()`, so a node's memory stays bounded while a replica is away. The sweep leaves a state that holds only a promise, as
  an owner may be laying that record at that moment.
- **Symbols are hidden by default and the interface marked `DANNAN_API`; no linker version script** (2026-12-10). An io context
  passes between libdannan and its host, so Asio's service ids and per-thread call stacks must be one copy; a script that kept
  only Dannan's names would split them. The export check allows weak std, Boost and yaml-cpp instances for the same reason.
- **`Agreement::seed()` sends one slot to one joining node, and retries nothing** (2026-12-10). Several nodes go side by side as
  several calls; a call made again sends only what is still lacked, so `Admission` can be what decides when. It loads each
  lacked value alone, as no header says how large one is, and its batch is the wire's `max_piece`, not a setting.
- **A seed is sent only from a settled record** (2026-12-10). While a move is not known to be committed, the older set may still
  serve, and the node being seeded may be one of it, holding states that count.
- **A finished move made again is not refused, but counts only the new set's nodes** (2026-12-10). A proposer that did not hear
  its commit must be able to make the move again, and a refusal would leave it unable to tell; what must not count is a
  straggler's old state, which may name what the new set has forgotten.
- **Admission's catching up is pushed by the driver from its own acceptor, not read from a majority** (2026-12-10). A
  seeded state is only ever compared by ballot and summary, so a stale one costs a resend and no safety; and a pull
  would need a fetch by a node outside the set, whose refusal is what keeps a space founded onto some nodes theirs.
- **The wanted set is placement over the agreed roster, `members()`, not over who is live** (2026-12-10): absence never takes
  a node out of it, so a restart moves nothing. Who is live only chooses who drives.
- 2026-12-10, a store that merges is told when to replace (`AcceptorState::replaces`) rather than left to work it out: only the
  acceptor knows which set the held state must count for. Never kept nor loaded, as `delta` is not.
- 2026-12-10, `Admission`'s drivers take turns: the first live node of the set, then each after it one `deadline` later. Two
  drivers are safe, and a node that does nothing must not hold a slot. `live` should be false for a node out of the agreed roster.
- 2026-12-10, `Admission::Wanted` is fed the agreed roster with health ignored, and answers none until every member's record is
  known, so neither a restart nor a drain moves a slot. Retirement is per node, so rosters that differ can move a slot back and
  forth until they agree; the guide says to retire on every node.
- 2026-12-10, a transaction's step follows a move even when it may have been taken where it was, since a step made twice is made
  once. A caller's own change is not known to be repeatable, so there the attempt first hears out the answers still due (a round at
  most) and is followed only where nobody took it.
- 2026-12-10, a move's accept goes to the old set first, and to its joining nodes once a majority of the old set has taken it.
  From then on the old set serves no change, so it can forget nothing a joining node holds from that move. It costs one
  more round trip per move that brings nodes in. The other ways need the ballot of the committed move in every slot record
  and on the wire, or a forget() that knows of nodes outside its set.
- **A state stored before 0.15.0 gets its `set_version` once, durably, before its slot's record can change (2026-12-11, Dagda's question).**
  Worked out at each load it would take a later set's version after a move and count again, the fault the version is there to stop; and
  at a name's first load is too late for a name not loaded before the move. The contract and the CHANGELOG say so.
- **libdannan exports Boost.JSON (2026-12-11)**: `json.h` promises its compiled part to the whole stack, and a second copy in a host is what
  that avoids. `encoding::detail`'s three helpers are exported too, as public templates call them from the host.
- 2026-12-10, a name's state counts only for the set it was accepted under (`AcceptorState::set_version`). Safe, as a
  committed move puts every live name on a majority of its new set. A version on the state, not a ballot on the slot's
  record: a write taken by a node cut off on the old set may have a ballot above the move's. The acceptor applies it, so the
  wire is unchanged. In a move, a joining node's states give a value only if its record already names the new set: a move
  repeated after it committed may find the newest write on the joining nodes alone, so they cannot simply be left out.

- **A `Registers` facade holds the agreement's core weakly, and each call holds it strongly while it runs** (2026-12-10).
  An idle facade so keeps nothing alive past the node, whose io context must outlast the core's strand. A call made once
  the Agreement has gone is refused at once, saying so. `found_on()` alone keeps the reference.
- **A change committed under a lock is told as committed, with the value the lock kept, and is not tried again**
  (2026-12-10). The caller's function is never shown an intent, and returning one fails the change, so a committed change or
  forget whose value is an intent was accepted before the lock was laid. Tried again it would be applied twice. Only a
  declined change, or a read, that finds an intent waits and tries again. Where the lock cannot be read, the answer is
  committed with no values, saying why. Test: `RegistersTxn.AChangeUnderALockLaidSinceIsNotAppliedAgain`, the `forget()`
  test's shape with a live intent in place of "v2".
- **The refusal of a proposer outside the named set says which set serves the slot** (2026-12-10), so that a facade that
  learnt a set without its node hears at once that the slot came back. In `admitted()` (caspaxos.cpp), only where the
  request is no transfer, the slot's record is as new as the set named, and it is not the same set still pending: that one
  keeps the plain refusal, as the move is not settled. Goes in with the `Registers` calls, with a red test at the
  acceptor and for a plain `change()`.
- **The `Registers` calls wait for a lock by one path** (2026-12-10): a change and a forget decline on a lock and a
  read returns it, so one follow-up finishes the transaction and tries again for all three. After a look, a
  deadline's reason says a transaction had the name; its pause never outlasts the deadline.
- **A facade's transaction whose clock gives no stamp is refused in its answer** (2026-12-10), not thrown: it may
  begin after a read, on the executor, where nobody could catch it.
- **A finisher's early answer is the result of the slot it was met in, and nothing else** (2026-12-10): what
  became of another slot is nothing to one who waits for this name. A finisher told at the end still
  reports every slot.
- **A step of a transaction follows at most `registers_moves` moves of its slot** (2026-12-10), the bound
  the `Registers` facade already has, so one tuning governs both.
- **A transaction and a finisher step on a strand of the agreement's executor; the caller's only gets the
  answers** (2026-12-10). The caller's may have many threads or be busy, and neither may touch the locks.
- **An older transaction revokes a younger one's record in the call that finishes it**, not in two, as one
  change of one register decides both (2026-12-10).
- **`txn_finish()` is told where the intent was met, and every `Registers` facade looks for intents**
  (2026-12-10). An aborted record names no parts, so only that place can be given back; and the
  transaction may be another node's, so a facade that never transacts can still meet its lock.
- **A transaction's record is measured, not encoded twice** (2026-12-10): `record_size()` gives its
  size, since a record may be as large as one value, 256 MiB.
- **A value so near `max_value` that its intent passes the bound is left as it is** (2026-12-10): its
  lock waits out the deadline, like any accept too large, until 0.16.0's item that tells one at once.
- **The recovery fixes go into 0.15.0, not a 0.14.x patch** (the coordinating session, 2026-12-10): no
  product calls `recover()` yet, and Mimir can fix its own recovery on 0.14.1.
- **The simulated clock is made thread-safe** (settled 2026-12-10; Dagda and the coordinating session
  agree): its port promises it, and a rule that every wait be cancelled on the stepping thread would
  be a new one for every caller.
- **The CMake version is raised when a minor opens, not at its release** (2026-12-10, asked by the
  coordinating session after Manannan met it). A branch with 0.15.0's API that calls itself 0.14.1
  refuses the consumer that asks rightly and accepts the one it cannot serve. `develop` keeps
  0.14.1 until 0.15.0's API lands on it. The pins in README.md and docs/ name the last release
  until the docs step.
- **The IoC check lists its leave by rule and by file, each with its reason, and leave nothing
  needs fails the test** (settled 2026-12-10). A list that can only be too long hides debt; this one
  says what is true. `ThreadCpuReporter` is given its `TimeSource` and its CPU reading, with no
  defaults, for the same reason as the rest: a hidden clock is a clock the root cannot replace.
- **Superseded 2026-12-21 by the maintainer ("Move in 0.16.0"): every timer in the client and the path maker is on the
  port, the dial, the reverse waits, the observation and the punch included; stop() cancels them on any clock.** Was:
  **The reach paths' bounds are on the node's clock; their waits on real sockets are not** (settled
  2026-12-10, under the maintainer's IoC rule). On it: the finish bounds at the relay and the far
  end, the move-up interval, and the wait for a DATA lane. On real timers, as the client's dials
  are: the observation's timeout, a punch's attempts, pauses and window, and a full queue's
  retries, since a clock that stands still would otherwise hold a worker, and `stop()` with it.
  `Paths` holds its waits and cancels them in `stop()`: a wait must not outlive the root's clock.
- **Every component requires a log sink; a root that wants none makes a `status::NullSink`**
  (settled 2026-12-10, under the maintainer's IoC rule): the old default was a function-static, and
  a component left without a log was silent with nothing to say so.
- **A component that cannot apply a socket option returns what happened, and its owner logs it**
  (settled 2026-12-10, under the maintainer's IoC rule): a process-wide "already warned" flag is
  static state, and it hid the warning from every node but the first.
- **A clock that knows when its time will reach a point says so through `TimeSource::wake_at`**
  (settled 2026-12-10). It defaults to `watch`, so other projects' clocks build unchanged. The
  simulated world keeps its nodes' clocks until it ends, since a call lost in it may still hold a
  wait on one.
- **The process environment is read through the root's `ProcessEnvironment` alone** (settled
  2026-12-10, under the maintainer's IoC rule).
  - It is a public class the root makes, since a function-static is forbidden, and has its own
    light header, so `listen` and `identity` do not take in yaml-cpp.
  - `Reader::environment` stays a field and is refused when null, so a caller that sets it still
    builds.
  - No connection trusts the system's CAs unless told to. One that checks a chain and names no
    trust is refused: that fails closed.
  - The external IP lookup's trust is made at each lookup, so nothing is read while it is off, a
    renewed bundle is seen, and a bad one is the lookup's own failure.
- **Dannan's own random draws take the injected Entropy; the free functions stay** (settled
  2026-12-08 from the crypto design, lines 240-245, which keeps `identity::random_bytes` and the
  rest for consumers to move in their own time). The components that draw take `Entropy&` as a
  required argument, since a default would be a hidden draw: their signatures change in 0.15.0,
  which every consumer rebuilds for anyway, and the CHANGELOG names each. No free function goes. The IoC
  check forbids the free draws in Dannan's own code outside the adapters and the kept
  `identity/crypto.cpp`.
- **0.15.0 grows** (the maintainer, 2026-12-08, asked interactively): this replaces the 2026-12-07
  scope ruling for these items.
  - **Atomic commit across replica sets goes into 0.15.0**, after the partition work (4a). It
    resumes `feature/atomic-commit`, so Mimir can lift its ruling 35 and a private project's multi-key
    MULTI stops being refused. Mimir is told the API shape when it is settled.
  - **Node admission over `Agreement::transfer()` (item 7) goes into 0.15.0.**
  - **Argon2 costs: a caller-set ceiling with a documented default** on memory, time and
    parallelism, always enforced on stored PHC strings given to verify, refused with evidence,
    test first (item 4b). In 0.15.0.
  - **`agree::Registers` takes a caller's slot function**, defaulting to `slot_of`, in 0.16.0.
- **Admitting a node is Dannan's, a thin policy over `Agreement::transfer()`** (the maintainer,
  2026-12-08, relayed by Mimir). When placement changes a slot's replica set, Dannan catches up the
  new acceptors and then calls transfer() for that slot; proposers keep the slot's recorded set
  until then. Without it, following placement's live answer lets two disjoint majorities decide
  one key. This is not item 6's staged placement; it is item 5 of 0.15.0. Mimir drops
  its own copies (operation ids, the applied list for AppliedWindow, commit notices for
  on_committed, recover(), run_node_program, add_node_settings) when it moves to 0.15.0, and takes
  the repin as a whole-cluster restart with ML-DSA-65 certificates.
- **The cluster wire's hybrid is already 0.15.0's** (answered to the coordinator, 2026-12-08, after
  Mimir's audit of 0.14.1 found it classical): step (c1) made the wire version 3 only, with
  X25519MLKEM768 and ML-DSA-65 through the Suite, and refuses any other key exchange. No classical
  path is kept on the cluster wire: it is internal, and the maintainer accepts non-PQC "for
  external systems only". The classical code stays in the library as adapters. Every cluster
  (Macha, Mimir, Lir, Dagda's peers) moves to 0.15.0 together, as already decided.
- **Membership belongs to Dannan and Dagda** (the maintainer, 2026-12-08, relayed by Mimir and the
  coordinator: "membership should be handled by dannan and dagda"). Mimir drops its own slot
  moves and replica picking and follows the replica set Dannan's placement names for a slot. So
  a node can join a running Mimir cluster only once placement moves a slot's state to its new
  replica set before naming that set (item 6 under "After 0.15.0"). Until then a Mimir cluster is
  its founding nodes.
- **http is not in Ports** (step 4, 2026-12-07): `http::Requester` is the port and
  `http::Client` its adapter, but a Node root would have to build a `dns::Resolver` (which reads
  resolv.conf and can throw) for a port Node never uses. It joins the network port and io runner
  when the network work comes; ports.h says so.
- **0.15.0's scope** (the coordinator for the maintainer, 2026-12-07; grown by the maintainer
  2026-12-08, above): the post-quantum work, TLS policy, IoC ports, U1, docs and gate, plus the
  partition vote, the Argon2 ceiling, atomic commit and node admission. check_openapi and D11 go
  to 0.16.0 rather than hold 0.15.0 back.
- **Dannan's own external IP lookup is a Relaxation** (step 3, 2026-12-07): icanhazip's chain is
  WebPKI ECDSA, an external system we cannot change, so it is accepted under
  `reach.external_ip` with a WARN per lookup and a refuse setting, as the maintainer's rule asks;
  its key exchange is the Suite's hybrid alone.
- **listen_test keeps the ES256 PKI** (step 3): it tests the kept classical code under test
  Relaxations; the post-quantum path is the policy test's.
- **A prefix guard after transact** (the maintainer, 2026-12-07, relayed by Lir): one register
  written or cleared only if nothing under a name prefix changed since revision R, phantoms and
  clears included, refused with the current revision. Placed in 0.16.0 after the packaging (0.15.0
  is the crypto mission, and Lir builds nothing until it ships, so nothing waits in 0.15.0).
- **Tags without asking** (the maintainer, 2026-12-07, relayed): a minor or patch is tagged as soon
  as its full gate passes; a major bump is still the maintainer's. Each tag is reported to the coordinating
  session and its debs staged to tomcully-apt/incoming; the maintainer is told what to sign. Every consumer is
  told when 0.15.0 is on apt.
- **A listener's classical certificate is a Relaxation, WARNed per connection** (the maintainer,
  2026-12-07, step 3; first a WARN at load, then: "Actually no, WARN per connection").
  WebPKI issues no ML-DSA certificate, so a browser-facing listener serves the operator's ECDSA or
  Ed25519 one. Its policy names a Relaxation for it: each handshake that served it logs one WARN
  naming the case and the peer. Set to refuse, the listener will not start or reload with a
  classical certificate. A classical group is the same, per connection.
- **Both architectures again** (2026-12-10, replacing "arm64 only for now"): every release gets amd64
  packages after its tag, from the hand-started Packages workflow, and arm64 does not wait for them.
  The sanitized -dev packages stay arm64 only.

These are not reopened without asking. Each has its reason.

**Dependencies (the maintainer, 2026-12-07)**
- **Link dependencies, never copy their sources in** ("You should be linking dependecies, NOT
  copying in their sources", relayed by Lir). Audit: one copied-in library, `third_party/sha1dc`;
  zlib, OpenSSL, yaml-cpp, Boost and GoogleTest are already `find_package`.
- **sha1dc is packaged** (asked: "Package it"): a stack deb, `libsha1dc-dev`, built from the
  upstream tag in its own repository like dannan-boost; Dannan finds it and drops `third_party/`.
  Plain SHA-1 would lose collision detection for Ilmarinen.
- **The FetchContent route for consumers goes** (asked: "Remove it"): the docs name the apt
  packages and `find_package(dannan x.y.z)`, or a sibling's install prefix in development;
  `test/package/boost-first` is rewritten to install Dannan into a prefix and `find_package` it
  (not deleted).
- **After the mission** (the maintainer's rulings, relayed by Lir): sha1dc and the sanitized
  packages come after 0.15.0, in the release after it. Consumers' sanitizer steps build Dannan from
  source until those packages are on apt. Macha asked for asan backports to 0.12.4 and 0.13.1 (the
  maintainer said yes), then withdrew the request: it moves to 0.15.0. So there are no backports.
- **Dannan ships sanitized -dev packages** (the maintainer's choice, relayed by Dagda):
  `libdannan-asan-dev` (GCC, ASan with UBSan) and `libdannan-tsan-dev` (clang), in
  `/opt/dannan/asan` and `/opt/dannan/tsan`, each with its CMake config and
  `tsan-suppressions.txt`, so a consumer's sanitizer build links a matching libdannan.

**Partition (the maintainer, 2026-12-08, from a private project's report)**
- With no split there is no minority. A member that left on purpose is on no side. The reading
  counts voting members only; a drain gives up the vote before it is announced. The reason and
  the counterexample are in `TODO/2026-12-08-partition-presence.md`.
- The reading is whole, majority, minority or leaving. `majority` stays as a field.
- It ships in 0.15.0, which already restarts every cluster together.
- A silent member: `retire()`, an optional silence timeout (off by default), and a stood-down
  command. A return during a split is the join limit of 2026-11-14, documented only.
- Settled in building it (2026-12-08): "silent too long" is computed in the reading, not kept
  as a roster mark, so it needs no write and ends when the member is seen. A stood-down member's
  old record cannot give its vote back, since that record is still known while it is silent;
  only a join does. The node reads its own drain synchronously from `Readiness::draining()`; the
  advert follows on the health step, so Readiness posts nothing that names the node.
- The hybrid clock is judged against the members not departed (step 8, 2026-12-08): no code
  forgets a peer's clock offset, so a departed member's last offset kept a node left alone among
  departed members from ever issuing. A draining member is still reachable and still counts; a
  silent one counts with its last offset, as before.
- `Nodes::stand_down` stands beside `retire()` and is API only, like it (found in step 7,
  2026-12-08): Dannan has no admin command line, so the verb is the hosted system's to give its
  operators, as `retire()` is. It answers with evidence (`membership::StandDown`: the outcome, how
  long the member was unheard, the reading after), and refuses a member heard within `dead_after`.
- The reading follows `dead_after`, not the membership pass (found in step 6, 2026-12-08): the
  health step re-reads the roster on every pass. The pass alone re-read only when it ended, after
  waiting up to `exchange_budget` (30 s) on each peer that does not answer, so a crash of two of
  three read whole for a minute; the sim test with no timeout proves it at 3 s.

**Crypto (0.15.0)**
- **The cluster id under a CA is the Suite's hash of the CA's key** (the maintainer, 2026-12-07,
  asked: "Suite's hash"). `identity::cluster_id_of(ca, hash)` takes the first 16 bytes of SHA-384,
  as handshake v3 already proved it; `dannan-ca` had printed a SHA-256 id that no handshake used.
- **All cryptography moves to post-quantum algorithms behind IoC ports.** (the maintainer,
  2026-12-06, P0)
  - The algorithms:
    - ML-DSA-65 for node keys and the CA;
    - X25519MLKEM768 for key exchange;
    - 256-bit symmetric crypto;
    - HKDF-SHA384;
    - SHA-384 fingerprints.
  - OpenSSL 3.5's own providers, never hand-rolled.
  - Handshake v3 only: every cluster restarts together, and there is no v2 path.
  - Dannan owns the stack's crypto ports.
  - The RSA and ECC code is kept as adapters, and nothing in `identity::` is removed.
  - Why: the maintainer's order. The rest of the system must not care what the algorithms are.
- **Post-quantum is never weakened for brevity or compatibility.** Our nodes and listeners use
  X25519MLKEM768 and ML-DSA-65 only. Why: "You shall accept non PCE for external systems only."
- **Every relaxation for an external system is a named `crypto::Relaxation`.**
  - It is accepted by default and has a refuse setting.
  - Each use logs one WARN: each classical TLS connection, and each classical signature verified
    through `RelaxedVerifier`.
  - Why: the maintainer's words, "logged WARN, and there shall be config to reject it".
- **Ilmarinen's relaxations: "Accept, logged"** (2026-12-06). Each is its own Relaxation:
  - `git-https-classical-key-exchange`: X25519 ranked after the hybrid; the WARN names the client
    and User-Agent; the refuse setting is `https.refuse_classical_key_exchange`;
  - `webpki-ecdsa-certificate`;
  - certbot's ACME;
  - Ed25519 and ECDSA SSH user keys;
  - the SSH host key.

  Why: Debian's git (GnuTLS 3.8.9) and the WebPKI and SSH tools cannot yet do post-quantum.
- **The cluster key v2 is the Suite's Hash and Kdf over the same file** (agreed with Macha,
  2026-12-06).
  - The master is SHA-384 of the file, with trailing CR and LF stripped.
  - Each subkey is HKDF-SHA384(master, label, size).
  - Dannan's labels are "dannan/auth/2" and "dannan/cluster-id/2".
  - Why: one derivation cannot split a cluster. v1 is the same code built with the SHA-256
    adapters.
- **A `ClusterKey` holds its Kdf by `shared_ptr<const crypto::Kdf>`.** Why: the key is a value
  copied through NodeConfig, Credentials, NodeIdentity and Macha's bridge, and a reference to the
  Kdf would dangle.
- **The cluster key is passed by type, not queried** (Lir, 2026-12-06).
  - Whatever needs it takes a `const ClusterKey&`, or the Kdf or StorageKey made from it, in its
    constructor.
  - Only the root unwraps `NodeConfig::key`, and throws `config::ConfigError` without it.
  - A node with no key derives nothing: `derive_key` throws `logic_error`.
  - Why: the IoC ruling. The compiler answers whether there is a key.
- **The v1 store key is a bridge, for 0.15.0 only** (the maintainer, 2026-12-06).
  - Each use logs WARN once at startup.
  - Dagda's v20 migration re-encrypts under `dagda/storage/2`, and Louhi's under
    `louhi/storage/2`.
  - The release after deletes the v1 path.
  - Pinned by ClusterKeyTest.StoreKeysCarryOverThroughV1Only and StoreKeysMoveToTheseV2Keys.
- **Custody v2 comes before handshake v3** (2026-12-07).
  - Why: the v3 certificate proof signs with the node's ML-DSA-65 key, which only custody v2
    holds.
  - A v1 custody is upgraded with `dannan-custody upgrade`. The upgrade keeps the seal root and
    makes a new node key. A 0.15.0 node never opens v1.
- **Node-local keys move to HKDF-SHA384, and consumers re-seal** (the maintainer, 2026-12-07:
  "SHA-384, consumers re-seal").
  - The hosted Identity offers `derive_local_v1(label)`. Kept through 0.16.x with kdf_v1 and cluster_key_v1
    (Decisions, 2026-12-25), read-only use until Dagda's v20 re-seal.
  - **The custody upgrade moves 0.14 revocations aside** (the maintainer, 2026-12-07). It renames
    `<state>/identity/revocations` to `revocations.v1`. Why: the old CA's revocations cover no
    certificate that survives (c), and the store stays strict, so a file it cannot verify still
    stops a node.
  - Its HKDF-SHA256 is `crypto::Suite::kdf_v1`, built in StandardSuite. Why: the node names no
    adapter, and every root gets it with no change; it goes with derive_local_v1.
  - Dannan's own sealed counters are re-sealed by the upgrade.
- **The crypto root helper is `crypto::openssl::StandardSuite`.** It is made once per
  composition root, and the IoC check allows it. Why: the stack's choice of algorithms is written
  in one place.
- **`identity::Certificate::alt_names()`** gives DNS, IP and URI names (the maintainer,
  2026-12-07). Matching stays the caller's job.
- **`identity::Digest48` is Dannan's.** It is named for its size, not its algorithm. Why: Dannan
  is the lowest project that needs a 48-byte value.

**Structure**
- **Inversion of control by plain code** (`~/.claude/CLAUDE.md`).
  - External adapters come in as one ports struct from the root, with no defaults.
  - Node builds its own domain parts.
  - `Session::create` becomes a constructor.
  - Hosted classes take the one service they use, not the Context.
- **Dannan stays a shared library with the ABI gate** (the maintainer, 2026-12-06: "Shared,
  hidden symbols").
  - The build uses `-fvisibility=hidden`, explicit export macros, and a check on the export list.
  - Patches keep their ABI. A minor may change it, with additions only within a minor
    (`tools/ci.sh abi`).
- **Dannan's HTTP client is a port, `http::Requester`**, with `http::Client` as its adapter. Why:
  consumers fake the port instead of each writing a curl adapter.
- **No Unix-domain listener** (the maintainer, 2026-12-07: "weirdo design, brittle and needlessly
  complex"). A forced command reaches its daemon over the TCP listener on loopback.
- **nghttp2 is an approved dependency**, for D8 only (the maintainer, 2026-12-06). CLAUDE.md
  gains it in the commit that adds it.
- **One stack, no duplicated code.** What more than one project needs lives once, in the lowest
  project that needs it.
- **Dagda is a separate peer.** A node may run Dannan alone.
- **Hosted systems never address one another.**
- **Dannan serves no DNS.** Manannan does that. Dannan does have a DNS client.
- **The hosted-system ABI is C++, with a build identity check.** No C ABI is promised.
- **Dannan's wire is its own, versioned from 1.** Nothing of protocol 23 binds it. Its own wire
  must not break across releases, except at a declared restart-together, as in 0.15.0.
- **Message types:** Dannan's core types are 1 to 511, and their rules cannot be redefined. User
  types start at 512 and belong to whoever registers them. An unregistered user type is not
  policed.
- **Four channel contracts:** notify, stream, bulk and retained.
- **Anything that can use agreement waits for it.** Agreement has no root except at genesis.
  The `ack_level` names are ephemeral, persisted, decided and replicated. The sim harness is
  built once, in Dannan.
- **The control lane is never starved by bulk data.** This is done by backpressure plus a reserve
  (2026-12-03).
- **Macha runs on Dannan and Dagda, with no loss of function.** CLAUDE.md's "one rule" defines
  unchanged.

**Process**
- **No release dates.** A tag is cut when the gate passes.
- **No patch release** until a downstream project needs one.
- **Gates** (the maintainer, 2026-12-01):
  - a branch or patch gets a release build and the suite on the cluster;
  - its sanitizers run on the cluster with the minor's full matrix, or for a patch on the suites it touches;
  - the full matrix (ASan, UBSan, TSan, fuzz) runs once per minor;
  - no test is run more than 10 times;
  - a flake is made deterministic by reading the code.
- **Where things build:**
  - The Pi 5 cluster only, through the claim board. Any machine with free cores will do; rsync
    the tree and build cold.
  - No builds or tests on the Mac without asking.
  - Docker on build-1 needs `--userns=host` for a bind-mounted tree.
- **Hosted CI runs on develop and main, and passes** (the maintainer, 2026-12-10: "There absolutely should be Github CI. But it
  should work properly."). It replaces the ruling of 2026-12-07 that it was off. The rules are in step 8. The full sanitizer matrix,
  fuzzing and coverage stay on the Pis.
- **Releases:**
  - A minor or patch is tagged, and `main` moved, when its full gate passes (2026-12-07); a major
    needs the maintainer's word. The debs are staged to tomcully-apt/incoming, and the maintainer signs them.
  - A patch is `fix/<name>-<minor>` off main, merged as "Merge fix/... for x.y.z", tagged, then
    squashed onto develop.
  - After pushing a tag, rerun main's run and take that attempt's debs into `debs-<version>/ci/`.
  - No release is tagged without Doxygen comments, guides and examples for what it adds.
- **Boost is 1.92.0 exactly**, from `dannan-boost1.92-dev` (`../dannan-boost`, which Dannan owns).
  A consumer links Boost.JSON only through libdannan.
- **Context** (the maintainer, 2026-12-03, sharpened 2026-12-07): the compaction hook warns from
  170k. When it does, cut this file to the current state before anything else. The same after every compaction, before any
  other work, however current the summary says this file is (the maintainer, 2026-12-11).
