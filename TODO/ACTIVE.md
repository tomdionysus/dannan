# Dannan - Active Work

Last updated: 2026-12-11, 02:40Z by the build machines' clock. Recovery and the `forget()` fix are proven and pushed. In
hand: atomic commit (step 4 below), written, documented and merged with this branch as `feature/transact` (6e34e3b, local
only); and node admission (step 5) in the same worktree `build/wt-atomic`, on `feature/admission` (d5deebd, local only), which
also holds step 4's later fixes. **The head (d5deebd) built and is not green: 256 passed, 11 failed** (step 4 below); the causes
are known and reported to the coordinating session, grouped. The eleven reds still to run wait for a green head, as they
prove nothing before it. In `build/wt-crypto`, uncommitted: the `AppliedWindow` rework, green and each rule's red seen, and the two
HTTP server fixes, green, their tests seen red.
The three mends for a merging store and a move (`FormerMember.AMergingStore*`) are written in `build/wt-atomic`, uncommitted and
not yet built, and so are the closed-core helper, all the tests' corrections (B2, C1 to C4) and the two warnings. The sweep
and the purge of cleared records are written with their tests (`agree_transaction_sweep_test.cpp`), and the facade's test for an
ended agreement; not built. The sweep's documents are written (the guide, the CHANGELOG, the design). The seed 611 test and the
give-way rule (`AgreementTuning::move_hold`, `cluster.agree.move_hold_ms`, its tests and documents) are written too, not built.
Every mend is written; next there, all of it built together.

**Next, in order (agreed with the coordinating session, 2026-12-10):**
1. **0.14.2, a patch for the HTTP server's two faults** (ordered by the coordinating session, 2026-12-11; ahead of everything here).
   Branch `fix/http-places`, from main (1127f40: 0.14.1 and its `LLMS.yaml`, which adds no product code), in `build/wt-http`.
   Until it is staged it comes before all other work, the mends included. The fixes and their tests are committed there (9a802aa,
   99d28d2), and so is the release text (e29872a: the CHANGELOG, the version numbers, `LLMS.yaml` checked); all local only. The
   tests' red run on 0.14.1's code is as expected: 13 of 40 `HttpServer.*` red, the guard for a refused body green. With the
   fixes all 40 pass. The gate runs on build-2 since 01:46Z (`/root/dannan-0142-gate.sh`, its log `/root/dannan-0142-gate.log`):
   the whole suite in release passed (1447, and one root skip, still to be run once as nobody); the ASan
   build was at 205 of 240 objects at 02:37Z; ASan's run, TSan and abidiff follow (the claim runs to 06:00Z).
   - No installed header changes but for one comment and `version.h`'s number, so a host built against 0.14.1 takes it by
     replacing the library (compared over all 134 headers; abidiff on the built libraries is part of the gate).
   - Both fixes and nothing else; the server's own files only, or the second waits for 0.15.0. No API, ABI or wire change.
   - One owner gives an exchange's place back exactly once. Tests: more than 256 exchanges ended in each way, then a normal
     answer; the count never below zero.
   - Gate: the red tests green, the whole suite once in release, the HTTP tests once each under ASan and TSan, the soname and
     exported symbols compared with 0.14.1's. `LLMS.yaml` and the CHANGELOG (the versions with the fault, the workaround).
   - **Nothing about it is pushed, this branch included, until that gate has passed**; then push, tag and packages in one go.
     Both architectures staged, the sha256s to the coordinating session, the maintainer flagged to publish apt.
2. The mends of the eleven, in `build/wt-atomic`, with the record sweep and the tombstones' bound (step 4), tests first; all built
   together, the tests concerned run, then the full suite once; the coordinating session told when the head is green.
3. The `AppliedWindow` rework's commit, the deadline before an accept, the once-fast clock's refusal and readiness (step 4).
4. The reds; then the squash of step 4.

**0.15.0's scope is closed:** what is found from now on goes to 0.16.0, unless it loses or corrupts data or 0.15.0 itself brings it
in. Step 7 (the HTTP upgrade) is designed and is written while the machines are busy.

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
to origin and forge (2026-12-10, 20:30Z). Done (COMPLETED.md): steps (c1) to (c5), 2, 3 (the TLS policy), step
4's Ports commit, the partition reading (a4ef1b9), and the clock-default removal (05d2a0f; gate on build-1 1552 ran, 1552 passed;
Dagda and the coordinating session told 2026-12-08, the coordinating session relays to Ilmarinen
and the rest).

**Recovery: done (COMPLETED.md, "0.15.0: recovery").** What remains of it:
- The patch that was to be 0.14.2 is held and has no number now: no product calls `recover()`. `fix/recover-every-name` (from
  the 0.14.1 tag, `build/wt-0142`) becomes a release only if Mimir needs a change here. Mimir's 0.3.0 stays on
  0.14.x, and it moves to `recover()` when it repins to 0.15.0.
- Known limits, documented: a machine suspended clock and all can still count a stale promise; two moves out of
  one set that each hold one acceptor block each other, as they do today.
- **Owed to the gate report (the coordinating session, 2026-12-10): all members restarting together.** The tests are
  written on `feature/admission`, not yet run: `Recovery.MembersThatKeptTheirState*` (two of three commit at once) and
  `Recovery.MembersThatAllLostTheirState*` (each ends at its deadline saying why, none made ready). 0.15.0's upgrade page
  says that a member that recovers takes at least 11 s longer to vote, and that a shorter deadline is refused. It also
  says, in one sentence, that with every member's state lost `recover()` ends at its deadline, and what the operator does
  then (the coordinating session, 2026-12-10: a sentence, not new code for 0.15.0).

**`forget()` deleting a newer write: fixed and proven (COMPLETED.md).** 0.14.x has the defect; no hosted system was
found to call it.

- Dagda's durable store (2026-12-10): opens ready after a crash, told that a node may start ready only
  when it forgot nothing it answered; `fresh` is for an id that never voted; a synced-sequence record
  in two copies detects a damaged tail (its option 2), as treating every dropped tail as lost state
  would leave a whole cluster unready after a power cut: `recover()` needs a majority of ready peers.
- **Told (2026-12-10):** Mimir (ask both peers; list names holding only a promise, which
  `MemoryStore::each_held` leaves out and `load(slot, {}, true, false)` gives; 0.14.1 is enough for A),
  the coordinating session (A, B, the clock), Dagda (the clock; what `load` and `ready()` owe a
  recovery). All three know that B has landed (4372dbd).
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
   - **Proven, committed and pushed 2026-12-10** (COMPLETED.md, "0.15.0: the audit's fixes"): the log sinks', the
     paths' and the CPU reporter's clocks, the IoC check, several nodes in one process, the simulated clock and
     transport, the clock ceiling, the rotation's warning, and the password evidence. Left: the
     simulated clock's tests under TSan before the gate.
   - `Agreement::Repair` pages one replica too. A wrong page there misses a notice, not a commit; it
     is looked at next to the docs step.
   - The audit's items the IoC check does not cover, still open: raw sockets (6), `Session::create`
     (9, needs a ruling), the hosted Context (10, 11, the maintainer's call), `std::mutex` beside
     `contract::Lock` (12), the lifecycle audit (14). The threads components start themselves (5) are
     on its list as debt.
   - A finding left as it is, reported to the maintainer: `supervised_loop` without `SupervisedThreads` never
     resets its backoff, which supervised.h says, and a Node's own loops all have them.
3. **Argon2 costs** (4b): done, 5ed0e12. `identity::from_phc` and `verify_password` are unchanged, as Lugh
   and Kvasir use them. The `failed` verdict has no test (only a failed allocation reaches it).
4. **Atomic commit across replica sets** (item 26; Decisions, "0.15.0 grows").
   Design: [`2026-11-29-atomic-commit.md`](2026-11-29-atomic-commit.md), newer on that branch.
   Customers: Mimir (lifts
   its ruling 35 for a private project), Kvasir, Ath (a one-shot `transact()` over 2 to 4 registers,
   the slot named, sometimes across slots) and Lir (whose prefix guard follows in 0.16.0).
   The first slice's four commits are on this line as `feature/transact` (local, not built), in
   `build/wt-atomic`; work goes on there.
   - Written: the one-shot `transact()`, finishing and older wins, following a moved slot, the `Registers` calls, the stepwise
     `Transaction`, the proof section's tests, docs/guide/transactions.md and the CHANGELOG's entry. What was found by
     reading on the way is in that branch's commits and the design.
   - Judged on build-3, red and green as expected: 03e30da, 70eade5, a9388b7, 7705b6a, 6a27e1a, 7cdf3a2, p3red. p3green was 93
     passed and 7 failed, all found by reading and mended on `feature/admission`:
     - `Moves.*` (three): a name this node wrote last goes out in one round, and the first refusal naming the newer set ended the
       attempt with the other accepts unanswered, so `unknown`, which was not followed. 960c588 follows it, as every change a
       transaction makes is repeatable.
     - The same cause told a plain change of a name just written as unknown after every move of its slot. 541b43d hears out the
       answers still due, each within its round. A member that is silent, or that took it, still makes it unknown.
     - The tests' own: `Agreement.ASenderOutsideTheSet*` (a version), `RegistersTxn` (two) and `OlderWins.AnOlder*` (9b18ccc)
       bounded by steps, now by time.
   - **The proof of steps 4 and 5.** `queue14.sh` and `queue15.sh` were stopped when d1green (cdf52b2) did not build:
     `Seed` stood in the middle of agreement.cpp's `Request`, so its positional initialisers no longer fitted. Every red tree
     since ab300c9 has the fault, and `build/fix_request.py <tree>` mends it there. A new queue runs the head first, then the
     same reds. Trees in `/root/dannan-txn-src/<step>/`, results in `/root/dannan-txn/build/t-<step>.log` (`-build`, `-run`
     beside it), ending with DONE. Reds from before 960c588 also show p3green's failures.
     - p4red (done): the 17 `Stepwise.*` red, and p3green's seven. **The head**: all green, no warnings.
     - d1red: `Admission.AFirstNodeThatLeavesTheSlotBe*` alone. m2red: `Registers.AChangeInOneRoundFollowsAMove` alone.
     - adbroken (the driver names the wanted set as the one that serves): `Admission.TwoSidesThatWant*`, and tests that expect a move.
     - s3red: `SeedSending.NothingIsSentFromARecordThatIsNotSettled` alone. s2broken, s1broken: the `SeedSending.*` and
       `Seeding.*` of the rules taken out.
     - a3red: the two straggler tests alone. a2broken: `FormerMember` 601-603, `AMoveMadeAgain*`, `AStateOfAnOlderSet*`,
       `EachHeldLeavesOut*`, `NamesPage.*`. a2red: `FormerMember.AMoveGivenUp*` alone. a1red: `FormerMember.*` 601-603.
     - p5broken: the three `TransactionProof.*`.
   - **The head's eleven failures (t-head-run.log on the build machine), the tests and the code read, nothing changed yet:**
     `Admission.ASlotMovesOntoANodeThatJoins`, `Admission.TwoSidesThatWant*`, `FormerMember.AMergingStore*IntoAMove` and
     `*IntoASeed`, `FormerMember.AMoveGivenUp*`, `OlderWins.AnOlderTransactionInTheWayIsWaitedFor`,
     `Reconfiguration.AnUnfinishedTransferIsNeither*`, `Simulation.AMovedSlotIsFoundFromTheAdverts*`,
     `Stepwise.AnUnknownOutcomeIsSettled*`, `Stepwise.OneThatOutlivesItsAgreement*`, `TransactionProof.AnOwnerThatDies*`.
     What reading says (no run has proved it yet):
     - **Tests that state the old rule** (5d53cb5: a move reaches a joining node only once the old set has taken it):
       `Reconfiguration.AnUnfinishedTransfer*` (put the pending record on node 4 by hand, as an older build's state can hold it) and
       `Simulation.AMovedSlotIsFound*` (let the world run on before the hint is read). Nothing else in them changes.
     - **Tests at fault:** `FormerMember.AMoveGivenUp*` waits for a fetch that goes to the mover's own acceptor, which is never recorded;
       `Clients::check()` in sim_admission_test.cpp writes from node 0 after it has left the set (`TwoSidesThatWant*`, and the first
       failure of `ASlotMovesOnto*`).
     - **The code, `*IntoAMove`:** a joining node whose promise came late is sent the ballot only, answers `need_whole` after the move
       has committed, and is never sent the value. Reads stay right, as its old state does not count; the replica lacks the value.
     - **The code, `*IntoASeed`:** a node that leaves by a move takes that move's accept with the new set's version, though it is not in
       that set, so what it holds later counts as the new set's.
     - **The code, no test yet:** `transfer_accept()`, told that a move has settled, lets a leaving node of the old set vouch for a name
       the new set may have forgotten. Only members of the new set should. A test first.
     - **The code, `OneThatOutlivesItsAgreement*`:** slow, not unsafe. The core is held by finished runs' timers, so a transaction takes
       an ended agreement for a live one until its deadline. Written in `build/wt-atomic`, uncommitted and not built: `Transaction`
       and the `Registers` facade both ask whether the core is closed (`open_core()`). The facade's two places need a test.
     - **Test at fault, `AnUnknownOutcome*`** (its healing case, read through `decide()`, `decided()` and `settle()`): node 0 is cut off from
       the others but its own acceptor still takes the decision, so once healed the record is found committed, and committed is the right
       answer. The test is to assert that the slots are told what the record says, with the aborted side covered by a case of its own.
     - **Run alone with their reasons printed (2026-12-11, 16 passed, 5 failed):** three new tests of the faults above are red
       on the old code, as wanted (`Reconfiguration.AFinishedMoveMadeAgainTakesNothingFromANodeItLeftOut`,
       `ANodeAMoveLeavesOutKeepsItsStatesAsTheOldSets`, `AJoiningNodeThatAsksWholeAfterTheCommitIsSentTheValue`; uncommitted in
       `build/wt-atomic`), and the mended `AnUnfinishedTransfer*` is green.
     - **Test at fault, proved, `OlderWins.AnOlder*`:** its plain write of the record ended unknown, "an earlier accept of this change
       may be in the value found". An owner's decide is repeatable, so the test's write is to be too.
     - **The code, the record left when the owner dies (`AnOwnerThatDies*`, 91 to 108 steps), found by reading:** the owner had told
       its caller and sent the last give-back of its intents, then died before clearing the record. What it had sent still arrives, so
       no intent is left, nobody meets the transaction, and its record stays for ever. A committed record carries every new value
       of the transaction (up to `max_value`), not the 70 bytes the design's known limit says. **Decided:** an explicit call that
       finishes every record in the slots this node serves (`Agreement::txn_sweep()`): a decided one is finished and cleared, a
       pending one only past its expiry, a live one left. The hosted system says when. No timer of Dannan's own, as that would
       list every name of every slot for systems that never transact. The test keeps its expectation, made after a sweep; the
       design's limit, the guide and the CHANGELOG say it.
     - **The code, a cleared record leaves a tombstone (confirmed by reading, 2026-12-11; a test first):** clearing is a plain change to
       no value, and only a purge drops the state, so every transaction leaves its record's name and ballots on every replica, without
       bound. 0.15.0 brings it in. **Decided:** records are purged in batches, as a purge raises the space's floor and makes other
       names' next one-round change miss: the owner forgets its cleared records 64 to a slot at a time, and `txn_sweep()` the rest.
       The names waiting are capped for the space too (4096; past it the slot with the most goes), both as `AgreementTuning` fields.
       The purge declines a batch in which any name holds a value again.
     - **The sweep's shape:** it lists each slot's reserved names from this node's own store. A majority holds every record, so a call
       on each member finds them all. One record at a time, one deadline for the whole, evidence of what was finished, left and not read.
       A state with only a promise is left alone. Its tests (seeds 116 to 133), code and
       documents are written; nothing is built.
     - **The purge's details (settled 2026-12-11; tests and code written, not built):** the core keeps the cleared names by space and slot under a mutex
       of their own, each slot's with the newest set seen; a batch whose slot has moved fails and is left to the sweep, as
       `forget_on()` follows no move. A batch of 0 forgets nothing here and leaves all to `txn_sweep()`. A name is added wherever a
       clear has committed, and wherever a record is read as gone (`txn_state()`, `txn_abort()`, `txn_revoke()`, a finisher), as
       that strict read leaves a valueless state too. `forget_on()` is told to decline on any value, not only on an intent.
       Why it is safe: a late accept of the owner's laying is below the raised floor; a laying ordered before the tombstone
       makes the batch decline; one ordered after it changes the state's ballot, so the purge refuses.
     - **The code, `ASlotMovesOnto*`: a move is starved by several writers** (measured 2026-12-11, ten seeds, a temporary test): no
       writers 154 to 177 ms; one writer 185 to 360 ms; three writers 307 to 4230 ms and up to 693 prepares. A longer retry pause
       does not cure it. Without 5d53cb5's extra round trip, three writers: 326 to 2565 ms, up to 383 prepares. So the weakness is
       older than 0.15.0, which may make it somewhat worse. Slow, not unsafe: the second driver's turn finishes the move.
       **Ruled (the coordinating session, 2026-12-11): mended in 0.15.0.** A writer gives way to a move that is making progress; it
       does not sleep a set time. A move whose driver died is still contested. Pass mark: with three writers the move ends by its
       first driver on every seed, over at least 100 seeds in simulated time, and the writers finish too. A new field on a
       refusal, if one is needed, goes into wire v3 now.
       **Written 2026-12-11, not built:** the acceptor judges the move (Decisions); no wire or stored change was needed. Tests:
       `Admission.AMoveEndsByItsFirstDriverWhateverIsWritten` (seeds 742 to 841, the pass mark) and `GivingWay.*` (612 to 616).
       A fetch is no step: only the node asked sees it, never a majority, so it could hold nobody back. So a move whose values take
       longer than the hold to fetch or send can still be passed; seeding keeps them out of it. An accept on the new set ends
       the hold, as it proves the move is over, even where its settle was lost. Nodes that
       finish another's move are not held back; a rule for them only if the 100 seeds ask for it.
     - Ruled with it: the sweep's documents say when a host must call it and what grows if it never does; the tombstones' test is
       seen to fail first, then bounded, as 0.15.0 brings them in; a test is changed only where the rule changed, with 5d53cb5's
       reason in it, and what the old one guarded that is still true stays; both sides of `AnUnknownOutcomeIsSettled*` as two cases.
     - Decided for the mends: a joining node that answers `need_whole` is sent the value after the commit too, rather than every
       silent joining node being sent it whole, which would lose the saving for the nodes `seed()` has filled. A node that a move
       leaves out keeps the old set's version on its states, and an unfinished move asks it by that version, or the value it holds
       would be missed when the move is made again. The facade and `Transaction` both ask whether the core is closed.
     - Decided: a finished move's attempt is kept through the rest of its run, by generation, so that a late `need_whole` is
       answered even when the run has gone on to its own change.
     Two warnings to mend: an unused `bytes()` at agree_stepwise_test.cpp:31, a dangling else at sim_admission_test.cpp:194.
   - The dangling else is fixed in the same commit. Look for an unused `met` in agreement.cpp in the green builds' logs.
   - Open, to decide: Mimir's other shape for `AppliedWindow` (one bar and a count of the writes that dropped an id, the proposal
     remembering the lowest count it saw). It refuses no first try, where the spans can tell one unknown while a fast node writes. The
     spans stay for 0.15.0, with that limit documented; the count is considered for 0.16.0. Mimir is to be answered.
   - Next: judge; fix; squash it onto this branch, push, and move this step to COMPLETED.md. Then
     `git rebase --onto` puts `feature/admission` on the result.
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
   - **`AppliedWindow` could take one operation twice (Mimir's reading, 2026-12-10; in 0.13.0 to 0.14.1): the fix is written on
     this branch, uncommitted and not built, spans and tests included** after Mimir and the coordinating session found two gaps:
     - Wall time, not the hybrid stamp (written): a node once far ahead stamps
       far ahead for good, so its stamp proves nothing. `note(id, reply, issued_unix_ms, now_unix_ms)` takes the proposing
       node's `WallClock`, and issuing and proposing both need `HlcClock::issuing()`, the caller's duty.
     - Spans of dropped issue times, not one bar (written): a fast node that drops its own far-ahead id would set the bar an
       hour on and hold everybody off. An unheld id is refused (`too_old`: told unknown) only when its issue time lies inside a
       span the window dropped, which is exact, as a retry carries its first issue time. A drop joins the spans within a horizon
       of it; at most 8 spans, and past that the lowest two are joined, not the two with the smallest gap: the lowest are the longest past,
       where nobody begins an operation, while the smallest gap may be the one between now and a far-ahead time. Only a value
       with eight far-ahead spans at once can then hold others off (told unknown), never a double apply. A window of format 1 gives one span, from 0 to its newest (or now, if that is past now) less the horizon.
     - Kept: an issue time more than `Bounds::ahead` past `now` is refused; the change runs at the proposer only, so replicas
       cannot differ. The limit: an id a far-ahead format 1 window dropped less than a horizon before the upgrade.
     - Tests written. To add: the ninth span where one is far ahead, and a sentence in the header on the worst case.
     - Left: build green; seen red with each rule taken out (`too_old`, `ahead`, one bar in place of spans, the format 1
       settling); then tell the coordinating session, Mimir (which must choose the same for its own window) and Kvasir. Seeds 35, 36.
   - **An accept can go out after its call's deadline (Mimir's reading, 2026-12-10; confirmed in the code).** `prepared()`
     checks the deadline on this branch; `fetched_piece()`, `send_accept()` (after a slow change function) and the accept sent
     again whole in `accepted()` do not. **Decided:** 0.15.0 checks in all three, on the injected time; nothing is then sent and the call ends,
     unknown only if an earlier accept may have been taken. Tests on the `Alone` fixture of agree_registers_test.cpp (as
     `PromiseLife.APromiseHandledPastTheCallsDeadlineEndsIt`). It narrows the gap and cannot close it: a process may
     stop between the check and the send.
     - Read for Mimir, so no longer open: a decline on a later attempt is never told over an accept that may be in the value
       (caspaxos.cpp `change_bases`): `unknown` instead, unless the change says it is repeatable.
   - **A clock that counts a suspend: not in 0.15.0.** Asio's timers and many components read the steady clock directly, so
     changing `SteadyTimeSource` alone would mix two clocks. Proposed for 0.16.0: a `TimeSource` on CLOCK_BOOTTIME given to the
     agreement alone, which would also close "a suspended machine can still count a stale promise". For the maintainer.
   - **A node once far ahead stamps far ahead after its clock is corrected, through a restart too (Mimir, 2026-12-10; confirmed
     by reading, hlc.cpp `now()` and the constructor; every release with `HybridClock`).** Its peers refuse its stamps as
     `ahead` until real time catches up, while its readiness says its clock is fine; its transactions' records expire that much
     late, and as a finisher it finds others' expired early (an abort, never a split). To do for 0.15.0 if small: readiness
     `dannan.clock` says so when the last stamp is more than `max_ahead` past the wall (`Node::health_step`), a test, and the limit in
     docs/guide/clocks.md. **Ruled (Decisions): `now()` refuses too.** The coordinating session asks for a simulated test, the size
     of the fix, and which releases have it.
5. **Node admission over `Agreement::transfer()`** (Decisions). The design, its 12 tests and the order of work:
   `TODO/2026-12-10-admission.md` on `feature/admission`. The disjoint-majorities case is the red test.
   - **Three ways a forgotten name came back, defects since 0.9.0, fixed first** since admission makes leaving and returning
     ordinary: a former member's copy counted on its return (9693d7f); a move's accept went to both sets at once (5d53cb5);
     a straggler made a finished move again (ab4157b). The CHANGELOG, the AcceptorStore contract, the founding guide and
     the agreement design say so.
   - Step 1, `agree.seed`: ab300c9. Step 2, `Agreement::seed()`, one slot to one joining node: fe2d95e, ten tests
     (`SeedSending.*`). Step 3, `Agreement::recorded()` and `Admission`: f96949d and 27716ba, 19 tests (`Admission.*`), the
     note's 12 among them; **not compiled yet**. What building it settled is in the note, "How `Admission` is built".
     Step 4, the guide's page (docs/guide/admission.md) and the CHANGELOG: cdf52b2. Left: rule by rule, break `Admission` for the
     tests adbroken does not show red.
   - Found while writing the page: the first live node drove and the rest left it to that node for good, so one that wants
     itself kept (a node cannot retire itself) or runs no `Admission` held its slots for ever. Now each node after it takes its
     turn a `deadline` later (cdf52b2, seed 741).
   - fbe91d3: `seed()` no longer tells a set whose move is pending as the one that serves: until it is settled the older set may.
   - **A merging store (Mimir's)** merged the value it was given into a forgotten name's, left from before the slot moved. 0608051:
     the acceptor says `AcceptorState::replaces` with a value where what is held no longer counts (an accept, a seed, a catch-up);
     what still counts is merged as before. In the same queue, g1red (four `FormerMember.AMergingStore*`,
     `Reconfiguration.AnAcceptSays*`, `Seeding.AFormerMembersOlderState*` red, no other).
     To tell Mimir: honour `replaces`; and a merge write counts as replicated only on a replica whose state for the name has the
     `set_version` of the set that serves the slot, since an older state is answered as never accepted.
   - Dagda's store must keep the new `AcceptorState::set_version`, and give states stored before 0.15.0 their slot's
     `served` version; Kvasir and Mimir too if they keep states of their own. Tell them once it is green.
6. **Hidden symbol visibility.** Hidden by default, `DANNAN_API` on the interface (Decisions); drop the abi suppressions this
   makes unneeded; a build check that fails on an exported internal name. Prepared, git-ignored, in `build/wt-atomic/build/`
   (`mark_exports.py`, `export-step/`); applied on its own commit once step 4 has landed, and the check seen to fail once.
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
   - On `feature/http-upgrade` (local, `build/wt-upgrade`), tests first. Settled while reading (2026-12-10):
     - `http::UpgradedStream` is a port, as `Requester` is, so a consumer tests against its own; `http::Upgrader` is the client's,
       apart from `Requester`, whose fakes stay whole. The executor is given once, at the upgrade.
     - A read answered with no bytes is the peer's end. A read past its deadline loses nothing: what arrives later is the next
       read's. A write past its deadline ends the stream, as part of it may have gone.
     - One read and one write at a time, each independent of the other; a second is refused. Letting the stream go closes it, a
       write in hand first.
     - An upgrade that cannot be (HTTP/1.0, a protocol the client did not name, a body unread) is told in `done`, the exchange
       unanswered still, so the handler answers as it likes. A bodiless request's `Expect: 100-continue` gets its 100 first.
     - An upgraded stream is no longer an exchange: it leaves `in_flight`, the idle deadline and the total; the listener's limits
       hold. `Server::stop()` closes it and waits for it, and it ends with its `Client`, so neither can wait for ever on one.
     - **Found (Aonbharr, confirmed by reading, since 0.13.0):** an answer given while the 100 Continue is being written starts a
       second write on the stream (`respond()`, `begin()`, a dropped exchange's 500). Mended with this step, its own commit, test
       first: the answer waits for the 100, the read is told the exchange is over, and `http/server.h` says that answering during a
       read is allowed.
     - **Found by reading, since 0.13.0, a test first:** only `finish_exchange()` lowers `in_flight`, and only a completed answer
       calls it, so an exchange ended by a deadline, an abort or a failed write keeps its place for good. After `in_flight` of
       them (256 by default) the server answers 503 to everything. Its own commit.
     - Both are fixed and green here, uncommitted, and go out first as 0.14.2; this branch takes 0.14.2's form of them.
     - **Found:** `http::Client` gives an interim answer (100, 103) as the answer, against RFC 9110 15.2. Mended in the same step.
8. **The docs, the restart-together procedure, and the gate.**
   - The gate includes coverage of the malformed-DER branches of `X509Certificates`.
   - Lir's two questions, answered in the gate report: (1) does a given-up vote change only the
     reading, or also Agreement's and Registers' quorums? From the code, only the reading: CASPaxos
     counts its own replica sets. Cite a test. (2) Which test shows a node that gave notice, then
     returned during a split unseen? It can vote on its own side, the documented return limit.
     Cite the sim test that records it, or write it.
   - **`LLMS.yaml`**, written against the format's 0.7.0 (the order file's last section: manifest links, `provided_by`,
     `identifier`, `checked_against`, its checker; interface names that can be kept, as others refer to them), in the repository root, linked from README.md (the maintainer's standing order
     of 2026-12-10, relayed by the coordinating session; the steps are in
     `../private-project/build/llms-yaml-order.md`). Validated by hand, never a gate step.
     0.14.1's is on main (1127f40) and on this branch, and the LLMS.yaml session has its answers. Left: 0.15.0's text.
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
- **Fanout: dropping many subscriptions costs the square of their number** (Lir, 2026-12-10; proposed, the maintainer to confirm).
  Measured by Lir on 0.14.1: 10,000 subscriptions on one channel take more than 45 s to drop, with every io thread in
  `Fanout::unsubscribe`. Confirmed by reading: each subscribe and unsubscribe copies, sorts and encodes every prefix left on the channel,
  under `_advertising` (`Fanout::readvertise`). Proposed: one advert for a burst of changes, so no caller changes; what a returned
  `subscribe()` promises about the advert is to be kept. A test that counts the adverts first.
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

- **0.14.2 carries the HTTP server's two fixes alone, ahead of 0.15.0's work** (the coordinating session, 2026-12-11), because services
  on 0.14.1 are exposed to the first. For the same reason nothing about it is pushed before its gate has passed.
- **The `AppliedWindow` rework keeps its spans in 0.15.0** (2026-12-11): every rule of it has a test that fails without it. Its limit, a
  false "unknown" and never a double apply, is documented; Mimir's count of drops is weighed for 0.16.0.
- **The hybrid clock refuses once it is too far ahead** (the maintainer, 2026-12-11: "Refuse (Recommended)"). Once its stamp would be
  more than `max_ahead` (5 s by default) past the machine's clock, `now()` throws `ClockOutOfBounds` until real time catches up. Such
  stamps are refused by every peer anyway, so the node says so at once. Reads and other nodes go on. In 0.15.0.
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
  keeps the plain refusal, as the move is not settled. Goes in with the `Registers` calls in wt-atomic, with a red test at the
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
