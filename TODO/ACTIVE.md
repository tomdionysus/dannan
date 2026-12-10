# Dannan - Active Work

Last updated: 2026-12-10, 20:30Z (the undo proof is done and as designed; its restored run is going).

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

**Standing order, every release (the maintainer, 2026-12-10, relayed by the coordinating session):
"Before any release, LLMS.yaml MUST be updated and rationalised."** No tag, patch releases included,
until it is done: read whole against this release's code, documents and packages; corrected, added to,
cut; every path and link resolving; validated, committed, and said in the release report. No gate is
rerun for it. It names another project only when that project's repository is public. Detail: "Before
every release" in `../private-project/build/llms-yaml-order.md`.

**Standing order, branches (the maintainer, 2026-12-10, relayed by the coordinating session):** every
commit on GitHub is also on the forge, and a completely merged branch is removed from both servers; part
of every merge. A squash-merged one goes too, after a check that its work is in develop by content (his
ruling, the same day). Both clean-outs are in COMPLETED.md; Dependabot's checkout-7 branch differs on the
forge, and is compared again after the history rewrite.

**The cluster (the maintainer, 2026-12-07, relayed by the coordinating session):** priority is
Dannan, Ilmarinen, Dagda, Manannan; a private project keeps 1 core per node. Every step runs at -j2, or
waits in the queue. Sync to a Pi with `rsync -rlpc` (not `-a`), or ninja may rebuild nothing.

**Resumed (the maintainer, 2026-12-10: "Complete all TODO autonomously please. Commit and push
when required. Flag me to publish apt.").** Tell the coordinating session before the tag; keep the
gate whole; the debs are staged and the maintainer is told, and nothing is published to apt by
this session.

**In progress: 0.15.0 (P0).** Branch `feature/crypto-ports`, in `build/wt-crypto`; pushed
to origin and forge as far as 9b8afa3, the rest after the build's proofs. Done (COMPLETED.md): steps (c1) to (c5), 2, 3 (the TLS policy), step
4's Ports commit, the partition reading (a4ef1b9), and the clock-default removal (05d2a0f; gate on build-1 1552 ran, 1552 passed;
Dagda and the coordinating session told 2026-12-08, the coordinating session relays to Ilmarinen
and the rest).

**First: recovery, proven and fixed, into 0.15.0.** The coordinating session (2026-12-10) holds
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
  - **Tests still to write, each red first:** the margin; an answer handled after the attempt's deadline
    by a paused process (`prepared`, `accepted` and `fetched_piece` do not check it); the late accept
    and the empty slot, below; a slot asked for again when none answered.
    - The late accept's, the empty slot's and the moved slot's are written (uncommitted) in
      agree_registers_test.cpp after B's. `/root/dannan-crypto` on build-3 was synced 19:40Z with fix A, these
      tests and none of B's fix: the proof build "third" there is their red run, so **do not sync B's fix
      over it before that build and the undo run are done**.
    - **B's code, tests and CHANGELOG entry are written in the worktree** (2026-12-10, 19:55Z; uncommitted,
      never compiled): wire (`pending`), caspaxos (`Attempt::moving()`), agreement (`promise_life`,
      `recovery_wait`, `Run::prepared`, `finish_moves`, `SlotPager`, `Recovery`).
    - Its tests: `Recovery.*` and `PromiseLife.*` (agree_registers_test.cpp; the latter hold an
      `Agreement`'s every call and wait), `Reconfiguration.AnAttemptSaysWhereItsOwnSetIsMoving` and
      `AgreementWire.*` (agree_caspaxos_test.cpp). Next: the red runs on the tree without the fix, which
      build-3 already holds, then build and run these, then commit B alone and tell those waiting on it.
    - The red runs and the undo proof of steps 2 and 3 are one script, `build/proof.sh` in
      `/root/dannan-crypto` on build-3 (third build, undo, each test red alone, restore, green; writes
      `proof.log`, ending in DONE). Its red run (20:08Z) is as designed: 39 passed, 3 failed, which are B's
      test, `Recovery.ATransferPreparedBeforeARestartLosesNoWrite` (the empty slot) and
      `Recovery.ASlotMovedOnTheLostNodesVoteStaysMoved`. The undo runs follow it.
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
- Dagda's durable store (2026-12-10): opens ready after a crash, told that a node may start ready only
  when it forgot nothing it answered; `fresh` is for an id that never voted; a synced-sequence record
  in two copies detects a damaged tail (its option 2), as treating every dropped tail as lost state
  would leave a whole cluster unready after a power cut: `recover()` needs a majority of ready peers,
  which agreement.h should say.
- **Told (2026-12-10):** Mimir (ask both peers; list names holding only a promise, which
  `MemoryStore::each_held` leaves out and `load(slot, {}, true, false)` gives; 0.14.1 is enough for A),
  the coordinating session (A, B, the clock), Dagda (the clock; what `load` and `ready()` owe a
  recovery). Owed to all three: both results (Mimir also B's landing, and the moved slot's result). memory_store.h's comment on `each_held` should say that
  it is not a list to recover from.
- Mimir's large values on 0.14.1, three nodes on loopback: 8 MiB commits in 0.6 s; 64 to 512 MiB fail
  at its deadline (19 to 33 s), the writer's memory reaching 4.9 GiB. Cause unknown; Mimir is asked to
  try 64 MiB with `agree.first_round` at 10 s, since an attempt slower than its round sends the value
  again from the start. Dagda: one object is at most 16 MiB by default, 128 MiB on the wire.

**Then the rest of 0.15.0, in order. Each step is test first.**
1. **Partition: who has a vote** (4a). Done (COMPLETED.md). Owed: its note to Lugh and Macha,
   whose sessions were not running (the text is in COMPLETED.md's entry).
2. **The rest of step 4, the IoC fixes and the IoC check test.**
   - Done (COMPLETED.md): the entropy (85fd271); the process environment (8c63632); the
     simulation's clocks (efe1126, Lir told).
   - `build/step-all.sh <name> <filter>` on build-3 builds every target and runs the filter; the
     result is `build/<name>.log` (ends with DONE), with `<name>-build.log` and `<name>-run.log`.
     build-4 has the older `step.sh` (`dannan_tests` alone).
   - **The second whole build (19:23Z, build-3): no errors, and of the proof filter 493 passed, 3 failed.**
     One is B's red. The other two were the tests' own and are corrected here, not rebuilt: two leaves
     the IoC check no longer needs (supervise/command.cpp for the environment, status/telemetry.cpp for
     threads), and `Paths.NeedTheNodesTime` made its client without `local`.
   - **The undo proof is done (20:19Z, build-3, `build/proof.log`):** with every fix undone and a breach of
     each IoC rule planted, every test named in b) to e), g), the transport, the password and the two findings
     failed, each run alone. The exceptions, as planned: `Node.TwoClustersInOneProcess*`, `SimClock.WaitsMayBe*`
     (TSan's) and `Argon2idSaysWhy*` (its call is new). The tree is restored and its run ("restored") is going;
     green, the commits below are made.
   - Uncommitted, each to be its own commit with its CHANGELOG entry (all written, but for B of f and for g) and its proof (the test seen to
     fail with the change undone on the Pi's copy only), the suite green once over them all:
     a) done, 0c42ee6: the missed call in `net_scheduler_test.cpp`, which belongs with ae49d4e (the
        `null_sink` defaults, local);
     b) the log sinks on the root's wall clock;
     c) the reach paths on the node's clock (Decisions): `dannan/reach/paths.{h,cpp}`, one line in
        node.cpp, four tests;
     d) `ThreadCpuReporter`'s clock (Decisions): its files, four calls each in node.cpp and
        net/scheduler.cpp. With it the IoC check,
        `dannan/test/ioc_check_test.cpp`: its first run says whether its leave lists are exact; then a
        planted breach of each rule is seen to fail;
     e) several nodes in one process (Ath): `Node.TwoClustersInOneProcessTouchNothingOfEachOther`;
        then the docs say it is supported (docs/guide/nodes.md);
     f) recovery learns every name: item A above, and B when settled;
     g) the simulated clock is thread-safe, as its port promises: fixtures/sim/world.h and two
        `SimClock.*` tests. `AnUnwatchOnAnotherThreadWaitsForTheWaitBeingAdded` must be seen to fail
        with `build/world-unlocked.h` (main checkout); the other shows its race under TSan only.
   - `Agreement::Repair` pages one replica too. A wrong page there misses a notice, not a commit; it
     is looked at after A and B.
   - **The simulated clock is not thread-safe, though the port says every TimeSource is** (Lir,
     2026-12-10; time_source.h:34). A `TimeWait` cancelled on a thread of Dagda's calls
     `WorldClock::unwatch` while the world steps, and Lir's suite crashes (4 of 4 alone). Ours to fix,
     before the 0.15.0 gate; decided: it is made thread-safe, as the port promises, not refused.
     - Written and green: g) above. Tell Lir, Dagda and the coordinating session when it lands;
       Lir is owed an answer.
     - Confirmed by Lir (2026-12-10): on efe1126 its crashing test failed 3 of 3 with the old header and
       passed 10 of 10 with ours; its whole suite ran to the end, 324 of 325, the one failure
       (`ClientIds.AfterAHealTheOlderConnectionEnds`) there on 0.14.1 too and Dagda's. Both its
       slow-peer tests in simulated time pass. It ran no TSan; ours does before the gate.
   - **The simulated transport ignored a call's no-progress watch** (Dagda, 2026-12-10). Written and
     green, its own commit: `net::no_progress_of` is the one rule, asked by Client and by
     `SimTransport`, whose hooks now carry the routes and the lanes' deadlines; tests
     `SimNodes.ALostCall*`, the first to be seen to fail with the watch undone. Dagda carries a
     wrapper until then (dd8c200, its `SimStore.ACallTheNetworkLost*` proves the fault on 0.14.1: 30 s
     held where 500 ms was asked), so tell it when this lands. It asks for the type's and the node's
     defaults, which ours has, and the stall notice: decided 2026-12-10, not simulated, since in the real
     client (`Watchdog::check`) it is a debug line in the journal and changes no call's outcome. Dagda is
     to be told that with the landing; the fixture's comment should say so.
   - The audit's items the IoC check does not cover, still open: raw sockets (6), `Session::create`
     (9, needs a ruling), the hosted Context (10, 11, the maintainer's call), `std::mutex` beside
     `contract::Lock` (12), the lifecycle audit (14). The threads components start themselves (5) are
     on its list as debt.
   - Findings, reported to the maintainer 2026-12-10. Two are written and green, one commit
     each: a clock ceiling without key custody that is there and cannot be read refuses the start
     (`Node.AClockCeilingThatCannotBeReadRefusesTheStart`); a rotation the disk refuses is warned of
     once per run (`Observation.AWriteTheDiskRefusesIsSaidOncePerRun`). The third stays as it is:
     `supervised_loop` without `SupervisedThreads` never resets its backoff, which supervised.h says,
     and a Node's own loops all have them.
3. **Argon2 costs** (4b; Decisions, "0.15.0 grows"). The ceiling was there and enforced on stored
   PHC strings; what it lacked is written and green, its own commit: `crypto::PasswordHash::verify`
   answers a `PasswordCheck` (crypto/ports.{h,cpp}) that tells a record past the ceiling from a wrong
   password, and `StandardSuite` takes the ceiling. Tests: `CryptoOpenssl.Argon2idSaysWhy*` and
   `CryptoOpenssl.TheStandardSuiteHolds*`, to be seen to fail with the limits not passed on.
   `identity::from_phc` and `verify_password` are unchanged, as Lugh and Kvasir use them. The
   `failed` verdict has no test (only a failed allocation reaches it). Then tell the coordinating
   session it is in 0.15.0.
4. **Atomic commit across replica sets** (item 26; Decisions, "0.15.0 grows").
   Design: [`2026-11-29-atomic-commit.md`](2026-11-29-atomic-commit.md), newer on that branch.
   Customers: Mimir (lifts
   its ruling 35 for a private project), Kvasir, Ath (a one-shot `transact()` over 2 to 4 registers,
   the slot named, sometimes across slots) and Lir (whose prefix guard follows in 0.16.0).
   The first slice's four commits are on this line as `feature/transact` (local, not built), in
   `build/wt-atomic`; work goes on there.
   - The branch has the encodings, `transact()`, `txn_state()` and `txn_abort()`; it has no older-wins,
     no finishing of another's transaction and no stepwise `Transaction`.
   - Reading it (2026-12-10, nothing run) found holes: a reader can take a value older than an answered
     commit when the record is cleared between its two reads; a commit that finds no record still
     writes committed; resolving runs on what is left of the caller's deadline; a function answering in
     the wrong shape throws with the locks laid. The corrections and the interface for 0.15.0 are in
     the design on that branch ("Corrections for 0.15.0"); each is a failing test first.
   - On the branch (local): the commit "The simulated cluster can hold a link's requests back" is the
     red state, the failing tests with only `TxnRecord::slots` and `TxnState::gone` added. It is copied
     to `/root/dannan-txn` on build-3. **Seen red (19:58Z, `build/red2.log`)**: 5 failed as the corrections
     say, 9 passed: `Transact.ACommitWhoseRecordIsGoneIsAborted`, `.AFunctionThatFailsAborts`,
     `.AnIntentsRecordIsReadAndAbortedOnlyWhenItMayBe`, `.NoIntentIsLaidBeforeTheRecord`,
     `.ResolvesPastTheCallersDeadline`. The corrections (03e30da) are synced there; `build/green.sh`
     builds and runs them when the proof ends, into `build/green.log`.
   - Then the additions. 70eade5 is their red state, not compiled: archive that commit (not the working
     tree) to `/root/dannan-txn` and run `Txn*:Intents*:Transact*:Snapshots*:Changes.AFunction*` red.
     Their code is the next commit there (40f19a7, never compiled): the bounds, the throwing
     `decode_intent()`, no notice for a reserved name, `Run::ran()` round the owner's functions, the
     decide's stamp worked out in the change, `txn_state()`'s `at`, and a record that cannot be read told
     by every reader of one (`Transacting::standing()`). Left: the CHANGELOG entry.
   - Then `txn_revoke()`, `txn_finish()`, `forget()` declining a lock, a clock that throws at the decide, and
     a transaction's steps on a strand of their own: failing tests at a9388b7, code at 33142e9.
   - Then older wins: `transact()` takes a `TxnOptions` (`now`, `lifetime`, `serving`), and a lock that
     meets another's intent finishes it, whatever its expiry when this one is older, or tries again after
     a doubling pause up to the tuning `lock_retry` (100 ms), within the deadline. Failing tests
     (`OlderWins.*`) at 7705b6a, code at 8f7e9ff. `ANameLockedByAnotherAbortsAndRestores` is kept, with a live,
     older record behind its intent.
   - **Nothing from 70eade5 on is compiled.** Four builds of `git archive`s, never the working tree, in
     `/root/dannan-txn` after `green.sh`: 70eade5 (the additions' tests red); a9388b7 (the additions green;
     `Finishing.*`, `Transact.AClockThatRefusesAtTheDecideAborts`, `Transact.OnlyItsAnswersNeedTheCallersExecutor`
     red); 7705b6a (those green; `OlderWins.*` red); 8f7e9ff (all green). Since:
     6a27e1a (failing tests `Moves.*` and `OlderWins.ASlotThatCannotBeReachedHoldsUpNoOther`, against 8f7e9ff's code), whose code is being
     written; build it in 8f7e9ff's place (all else green, those red), then its code's commit (all green).
   - **Found by reading (2026-12-10): a transaction stepped on the caller's executor.** With several threads
     there two parts' answers raced on its counts, and a busy one held its locks. Fixed in 33142e9.
   - Next, tests first, as the design's "How the rest is built" sets out (settled 2026-12-10, nothing
     written): (1) the owner follows a moved slot, found missing by reading; (2) a finisher that answers early,
     so one unreachable slot does not hold up the names of others; (3) the Registers calls; (4) the stepwise
     `Transaction`. Then the CHANGELOG entry (none yet) and the proof section.
   - **Found by reading (2026-12-10): the hybrid clock's `now()` can throw in `decide()`**, on the executor
     with the locks laid. It aborts the transaction, in 33142e9; while a lock waits, such a clock judges no expiry.
   - **A repeatable change can be answered with values it did not make** (by reading, 2026-12-10):
     `Attempt::change_bases()` commits what it finds unchanged when an earlier accept of the change is
     under every base (`Earlier::in`), before the function is run. So a lock can commit over a value
     another has written since; `locked_part()` now counts that as a part that failed. Test:
     `Transact.ALockTakenBackBeforeItIsHeardAborts`. The comment on `Changed::repeatable` says the
     function always runs again; corrected in 40f19a7.
   - **A `Change` or a `Reduce` that throws is caught nowhere in `Run`** (by reading, 2026-12-10): it
     leaves through the strand into the node's io loop, or, when it is a `net::DecodeError`, is taken
     for a malformed answer and retried. Test: `Changes.AFunctionThatThrowsFailsTheChangeAndNotTheNode`
     (on that branch). Fixed in `Run`, not in each caller: the change fails, not committed, with what was
     thrown as its reason, so every hosted system's function is covered.
   - **The shape is confirmed by Mimir and Kvasir (2026-12-10)**, by reading, with additions, all taken:
     the design's "Confirmed by Mimir and Kvasir" on that branch is what is built. In short: the size
     bound told; an unreadable intent an error; no notice for a record's name; a floor in the record
     for readers at a snapshot; a hosted system's own intents and asynchronous resolver; only the
     record's set must include the node; `txn_revoke()` apart from `txn_finish()`; no `extend()`.
     Kvasir would not ship transactions across ranges without the floor. Its ranges
     remember resolved ids and a floor of begin stamps, and refuse a lay at or below either (2026-12-10).
     It relies on two things, both promised: `TxnId` begins with the begin stamp, read by `stamp()`
     (say so in the header); and a hosted resolver is called for every part given, one whose lay
     never arrived included, committed or aborted (its own test). Resolver calls may repeat.
   - Order there: (1) the new tests seen to fail, done; (2) the corrections, their green run due; (3) the additions, each test
     first (the tests that an unreadable intent is nothing, `Intents.RoundTrip*`, change to a throw);
     (4) `txn_finish()` and older wins, written; `Registers::transact()` and the stepwise form, next; (5) the proof section.
5. **Node admission over `Agreement::transfer()`** (Decisions). On a placement change of a slot's
   set: catch up the new acceptors, then transfer(), with evidence and a deadline; proposers use
   the recorded set meanwhile. The disjoint-majorities case is the red test.
6. **Hidden symbol visibility.** Export macros; drop the abi suppressions this makes unneeded; a
   build check that fails on any symbol exported outside the export list.
7. **U1: HTTP/1.1 Upgrade**, RFC 9110 7.8 and 15.2.2. Ilmarinen's ask; its plan is
   `ilmarinen TODO/2026-12-07-ssh.md`. If the Stream's shape changes, tell Ilmarinen before it
   lands.
   - **Server: `Exchange::upgrade(protocol, done(Stream))`.** Writes the 101 with Upgrade and
     Connection: Upgrade; hands over the connection, its TLS session and any bytes read past the
     head; leaves keep-alive and stays under the carrier's limits; `client()`, after PROXY, is
     still readable.
   - **Stream.** `read(max, deadline, done(bytes | eof))` and `write(bytes, deadline, done)`;
     completions posted to the caller's executor; nothing is read unless asked.
   - **Client: `Client::upgrade(request, deadline, done(head, Stream | refusal))`.** A non-101
     answer comes back with its head and a bounded body; TLS verified as `ClientOptions.tls` says.
   - Dannan authenticates nothing; the handler does that before the upgrade.
8. **The docs, the restart-together procedure, and the gate.**
   - The gate includes coverage of the malformed-DER branches of `X509Certificates`.
   - Lir's two questions, answered in the gate report: (1) does a given-up vote change only the
     reading, or also Agreement's and Registers' quorums? From the code, only the reading: CASPaxos
     counts its own replica sets. Cite a test. (2) Which test shows a node that gave notice, then
     returned during a split unseen? It can vote on its own side, the documented return limit.
     Cite the sim test that records it, or write it.
   - **`LLMS.yaml`** in the repository root, linked from README.md (the maintainer's standing order
     of 2026-12-10, relayed by the coordinating session; the steps are in
     `../private-project/build/llms-yaml-order.md`). Validated by hand, never a gate step; then
     its three answers go to the LLMS.yaml session.
     Detailed, as the maintainer expects of a core library ("How detailed" in that file): every
     integration route, contract, outside standard with honest conformance (the cryptographic
     ones included), package, dependency, component and document, with real limits and non-goals,
     each claim taken from the code or docs. Its path goes to the coordinating session before the tag.
     It points, it does not embed (the maintainer's later ruling, relayed by the LLMS.yaml
     session): one `interfaces` entry per contract a consumer would choose to build against, a
     sentence or two and a `specification` naming the full reference, never classes or members.
     Where no reference exists, point to the public header directory and report the gap. At most
     1,000,000 bytes (the maintainer; its specification 0.2.0, section 6.4 for the rule above).
     Standing from then on: a schema improvement found here is suggested to that session (what it
     is, a real example, who would use it), never holding work for an answer; a field of our own
     begins with `x-` until the maintainer has reviewed it.
   - **amd64 packages, straight after the tag, not holding arm64** (the maintainer, 2026-12-10: "we need
     intel versions of all the packages - and all the versions of all the packages"; relayed, rules in
     `../private-project/build/intel-packages-order.md`). Dannan's published versions all have them.
     The workflow is written (`.github/workflows/packages.yml`, docs/packaging.md) and has never run: its
     commands are tried in a debian:trixie container on a claimed Pi before the tag, and it can be
     started only once it is on the default branch. Its artifact is copied to tomcully-apt/incoming.
   - The repin notes say that other projects' simulated tests may change timing (efe1126).
   - Then tell the coordinating session, tag, stage the arm64 debs to tomcully-apt/incoming, flag
     the maintainer to publish apt, and tell every consumer.

   - **Hosted CI exists, runs on develop and main only, and passes** (the maintainer, 2026-12-10, as
     corrected: "There absolutely should be Github CI. But it should work properly."; relayed by the
     coordinating session, whose order file holds the rules). ci.yml's `pull_request` is gone on this
     branch; check every trigger against the order when 0.15.0 lands (push to the two branches, and a
     schedule that passes; sanitizers, fuzzing and the matrix stay on the Pis). CI and CodeQL pass at
     main's tip and must pass on develop when 0.15.0 lands; Hunt stays disabled. A failing workflow is
     off only until its cause is fixed. Every workflow is disabled before the rewrite's force push,
     and CI and CodeQL enabled after it. Then report each one's runs to the coordinating session.
   - **The history rewrite, after the gate and before the tag** (the maintainer's "Rewrite all three",
     relayed by the coordinating session). Live host names, lab and public addresses, private domains
     and a private repository's name leave the history as well as the files; no more are added now.
     1) Clean the current files in a commit before the gate. 2) Keep a local bundle of the old history,
     never pushed; rewrite in a separate clone with tools already here; our own commit ids cited in the
     notes change with it (Ilmarinen has the method). 3) Compare every branch tip and tag with the old,
     and search every version and message. 4) **Ask the maintainer here before any force push**, listing
     the refs, the moved tags (0.14.0, 0.14.1), any releases and pull request refs, and that GitHub may
     go on serving old commits by id. 5) Send the coordinating session the old and new ids of 0.14.0,
     0.14.1 and the 0.15.0 commit. Touched outside the notes, by its count: sched_memory_test.cpp,
     net_session_test.cpp, net_assembler_test.cpp and cmake/DannanBoostCheck.cmake; if any line is more
     than a comment, it is told before the gate.

**Lugh's 0.15.0 needs** (answered 2026-12-07): everything from step (c) and step 3 is on the
branch (the Evp signers, verifiers, hash, HMAC, AEAD and HKDF ports, Argon2id with `verify`,
SystemEntropy, `dannan-custody upgrade`, ML-DSA-65 identity and handshake v3, the TLS group list
at both ends). The free identity functions stay as kept code. The sanitized -dev packages are
0.16.0's.

**0.16.0, after the 0.15.0 tag:**
- `agree::Registers` takes a caller's slot function, defaulting to `slot_of` (Mimir's ask; the
  maintainer, 2026-12-08).
- Lir's prefix guard, after transact: write or clear one register only if nothing under a name
  prefix changed since revision R, absent names and phantoms included (ruled 2026-12-07).
- **`http::check_openapi(document, router, prefix)` and a documented read-only route table.** Two
  reports: each route under the prefix missing from `paths`, and each documented path and method
  with no route. `{name}` segments compare by position; a `{name...}` tail is one segment; no
  servers prefix; GET does not imply HEAD. Ilmarinen's item 10 test waits for it.
- **D11 constants**, if ready: Aonbharr's `MemoryOwner` range (beside Dagda's 257-271 and
  Ilmarinen's from 272) and its block of message types from 512, in the registry header.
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
- **Agreement: a message too large to send is told as silence** (the same question). An accept over the
  session's outbound bound (120 MiB at the defaults) is refused before it is sent, `send_accept_to`
  drops the reason, and the change retries to its deadline. Report it at once, naming the bound; a
  failing test first. `max_value` (256 MiB) is above what a default session carries, and a transfer's
  accept has no byte bound. Proposed, the maintainer to confirm.

**Who waits on what**
- **Lugh**: pins the 0.15.0 tag; its step-3 need is the TLS group list.
- **Lir**: the simulated clocks are pushed and its slow-peer tests pass; waits for the clock's locks to land, atomic commit (0.15.0), then the prefix guard (0.16.0; Lir builds nothing until it
  ships); the helper's retire command and DTLS/UDP after it.
- **Mimir**: atomic commit and node admission (0.15.0); the Registers slot function (0.16.0);
  repins at 0.15.0 as a whole-cluster restart.
- **Macha**: starts its PQC step 4 from the 0.15.0 tag.
- **Dagda**:
  - its 0.9.0 takes the clock removal (05d2a0f) and the Ports commit (6d8b2ca), after its 0.8.3;
    its gate waits on the 0.15.0 tag;
  - its v2 store-key pin comes with its v20 migration.
- **Ilmarinen**: U1 in 0.15.0; check_openapi in 0.16.0.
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
- **0.16.0's two agreement items** above, and Aonbharr's Host and absolute-form work: confirm.
- **Dependabot:** Dannan's two pull requests (actions/checkout 4 to 7, codecov-action 5 to 7) are
  held.
- **The open defect:** a retiring session can close "peer closed" instead of "retired".
  - Once both ends have retired, our read can take the EOF before our write's completion settles
    us as retired.
  - The likely fix: an EOF after both ends have retired closes "retired".
  - It needs a deterministic test of two handlers ordered on one strand, and his word.
- **Held until he says:**
  - anything on node-one or node-two, the cutover included;
  - the Pi baselines;
  - the real IGD run;
  - the AthenaSIP port (step 11);
  - cloud spend for a chaos cluster;
  - Dannan's RetainedMemoryLedger beside Dagda's arbiter and IoReserve.

**Seen once each, not since:**
- LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound (CI run 43900791401);
- ChildProcess.ChildrenStartOnManyThreadsAtOnce, a TSan hang (CI run 44116803795).

**With other sessions, 2026-12-10.**
- The coordinating session: the version is 0.15.0 on this branch (365dab6; Decisions); tell it, and it
  tells Manannan, once that commit is pushed with the sinks' step.
- Dagda: told that 0.14.1's TimeWait ended by real time on simulated clocks, fixed by efe1126; its
  package build's failure is not shown to be that.
- Mimir: its restore from checkpoints is dropped (the maintainer, through Mimir: 0.3.0 waits for
  Dagda's DurableStore), so its questions on that are closed. **Answer owed: values of 512 MiB**, the
  maintainer's word being that Mimir takes what Redis takes. Read so far: `max_value` is 256 MiB,
  compiled in (agree/wire.h); a session's `SessionLimits::max_message_bytes` is 128 MiB and its
  outbound bound 120 MiB, both the node's to set; an accept goes whole, a fetch in 1 MiB pieces; a
  space serves one request at a time. So settings alone cannot do it. It will send a run of 8 to 512
  MiB on real nodes.
- The stack on Dannan and Dagda is **the Tir stack** (the maintainer, 2026-12-10); every dependent
  project was told that day, and the released CHANGELOG entries keep the old name.

## After 0.15.0

0. **0.16.0 is the first minor after 0.15.0** (2026-12-07, the audit): the packaging below
   first, then the prefix guard (Lir's, ruled by the maintainer 2026-12-07: write or clear one
   register only if nothing under a name prefix was written or cleared since revision R, phantoms
   and clears included; refused with the current revision, checked where the write applies),
   then Aonbharr's D-list, then Kvasir's four asks behind it. `dannan::ssh`, on hold, takes
   no number until it is taken up.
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
   **An IoC check helper in the testing library, for 0.16.0** (the same). Lugh and Louhi each wrote the
   mechanism (comments blanked, forbidden names matched, the root and adapters exempt), and Dannan's
   `ioc_check_test.cpp` is a third. One copy here; each project keeps its rules and exemptions.
   Mimir will bring a design on `agree::AppliedWindow`'s bounds (1,024 operations in 120 s on one key)
   after its 0.2.1.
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
   `../aonbharr/TODO/2026-12-06-requests.md`, section "Dannan".
   - **D3**: `http::BodySource` and `Exchange::serve(Representation)`. A read answers
     `contract::Outcome<Bytes>`, and empty means the end.
   - **D2**: RFC 9110 13.2.2 and `evaluate()`.
   - **D1**: ranges, multipart and If-Range. It follows Macha 0.97.2's rules, with the range bound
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
6. **Placement with transfer** (the membership ruling, 2026-12-08; unscheduled, not started).
   Placement today is computed: rendezvous hashing over the roster, so a join changes the replica
   set it names for a slot at once, and nothing moves the slot's state first. Needed: a placement
   change that is staged, so the new replicas get the state, the old set is fenced, and only
   then is the new set named, with evidence and a deadline. Mimir's requirement (confirmed
   2026-12-08): the new replicas hold the slot's state before they are named, and no write commits
   on both sets. Mimir is auditing what Dannan and Dagda already do so that it can drop its own
   copies; any gap it finds comes through the coordinator. Design note first, and settle with
   Dagda which half is whose (likely Dannan the staged, fenced placement and its notice; Dagda
   the data movement for what it stores). Its release falls after 0.16.0's frozen list unless the
   maintainer puts it earlier.
7. Mimir's notice ceiling (2026-12-08): no change needed; `agree.notice_ceiling` is a node setting
   (16 KiB is only its default), so Mimir sets 64 KiB alike on every node.

**After the mission (0.15.0), first:** link, don't copy (Decisions). Package sha1dc as
`libsha1dc-dev` (its own stack repository) and link it. Rewrite test/package/boost-first to use an
installed prefix, and remove FetchContent from docs/building.md and docs/packaging.md. Ship
`libdannan-asan-dev` and `libdannan-tsan-dev`. Tell Dagda, Macha, Aonbharr and Ath the package names
once they are on apt.

## State

- **Releases:**
  - 0.14.1 is the last release. It is on apt for both architectures.
  - 0.13.x stays on Debian's Boost 1.83. A patch would be cut from the `0.13.1` tag.
- **Worktrees:**
  - `build/wt-crypto` is on `feature/crypto-ports`;
  - `build/wt-main` is on main;
  - the main checkout is on develop, and basemind indexes it.
- **The Pis:** a 0.14 or later build on a Pi without `dannan-boost1.92-dev` installs it first. Claim
  one core, post a board note, and run `apt-get install ./<deb>` from `../dannan-boost/build-deb/`.
- **The forge:** `forge` is set up in dannan and dannan-boost, with a credential helper that reads
  the token file. After each origin push, push the same named branches and `--tags` to forge.

## Decisions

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
- **The recovery fixes go into 0.15.0, not a 0.14.2** (the coordinating session, 2026-12-10): no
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
- **The reach paths' bounds are on the node's clock; their waits on real sockets are not** (settled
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
  as its full gate passes; a major bump is still his. Each tag is reported to the coordinating
  session and its debs staged to tomcully-apt/incoming; he is told what to sign. Every consumer is
  told when 0.15.0 is on apt.
- **A listener's classical certificate is a Relaxation, WARNed per connection** (the maintainer,
  2026-12-07, step 3; he first chose a WARN at load, then: "Actually no, WARN per connection").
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
  - The hosted Identity offers `derive_local_v1(label)` for 0.15.x only. It goes in 0.16.0.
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
- **Macha is the first customer, and is ported with no loss of function.** CLAUDE.md's "one rule"
  defines unchanged.

**Process**
- **No release dates.** A tag is cut when the gate passes.
- **No patch release** until a downstream project needs one.
- **Gates** (the maintainer, 2026-12-01):
  - a branch or patch gets a release build and the suite on the cluster;
  - its sanitizers ran on hosted CI; with no hosted CI (2026-12-07) they run with the minor's
    full matrix on the cluster;
  - the full matrix (ASan, UBSan, TSan, fuzz) runs once per minor;
  - no test is run more than 10 times;
  - a flake is made deterministic by reading the code.
- **Where things build:**
  - The Pi 5 cluster only, through the claim board. Any machine with free cores will do; rsync
    the tree and build cold.
  - No builds or tests on the Mac without asking.
  - Docker on build-1 needs `--userns=host` for a bind-mounted tree.
- **Hosted CI** is off for now (the maintainer, 2026-12-07: arm64 only, no hosted CI). The
  workflow files stay; nothing waits on a hosted run.
- **Releases:**
  - A minor or patch is tagged, and `main` moved, when its full gate passes (2026-12-07); a major
    needs the maintainer's word. The debs are staged to tomcully-apt/incoming and he signs them.
  - A patch is `fix/<name>-<minor>` off main, merged as "Merge fix/... for x.y.z", tagged, then
    squashed onto develop.
  - After pushing a tag, rerun main's run and take that attempt's debs into `debs-<version>/ci/`.
  - No release is tagged without Doxygen comments, guides and examples for what it adds.
- **Boost is 1.92.0 exactly**, from `dannan-boost1.92-dev` (`../dannan-boost`, which Dannan owns).
  A consumer links Boost.JSON only through libdannan.
- **Context** (the maintainer, 2026-12-03, sharpened 2026-12-07): the compaction hook warns from
  170k. When it does, cut this file to the current state before anything else.
