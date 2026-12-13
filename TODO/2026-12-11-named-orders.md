# Named orders for the agreement protocol, in place of seed sweeps

Draft, 2026-12-11. The first work after 0.15.0's tag; nothing here is built. Why: "No proof by repetition" in
[`ACTIVE.md`](ACTIVE.md).

## How it is done

- One test for each order below. It delivers, holds, drops, repeats or reorders named messages, one at a time, with no random choice.
- Each is shown red once with its rule taken out of the code, and green with it. The rule taken out is named in the test's comment.
- "Has" names a test that looks, by its title, to force the order already. **None has been checked against its rule taken out.** That check
  is the first step: one that stays green does not cover the order, and the order is written.
- Of the core's 54, 26 have such a test, in part at least; 28 have none, or only a sweep. Numbers are never reused, so later rows are out of order.
- "None seen" means no title suggests it. The test file is read before anything is written.
- **Order of work:** the orders with no test first; then those with one, each with its rule taken out; then sections 7 to 11. Order 78 comes before them all.
- **An order that is red on the code as it is stops the work** and is told to the coordinating session before any mend.
- **Cost:** for each rule only the changed file is compiled, into a small program of the agreement's tests, on one claimed core, and only that
  order's test is run. The changes are patches under `build/`, never a switch in the product. The whole suite runs once, at the end.
- The sweeps stay as they are until every order is in place. Then each sweep's test keeps its name and holds the orders of its part.
- A rule that no order turns red without is a finding: either it is not needed, or an order is missing. It is told, not removed.

The cases come from `dannan/agree/caspaxos.cpp` at develop, read from `admitted()` to `Attempt::on_accept()`. The runtime's part
and the transactions' (sections 7 and 8) come from `agreement.cpp`, and section 9 from its head and `admission.cpp`; both are read whole.

A, B, C are acceptors, P and Q proposers; P's ballot is below Q's unless said.

## 1. Two proposers, one name

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 1 | Q is promised by B and C; P's accept then reaches B and C | an accept below the promise is refused | None seen at this level; `Simulation.TheCheckersCatchAnAcceptorThatAcceptsBelowItsPromise` by seeds |
| 2 | P's accept is taken by A alone; Q prepares at A and B | the base is the answer with the highest accepted ballot | `Agreement.ARetryDoesNotApplyItsChangeAgainOnAValueThatAdoptedItsPartialAccept`, in part |
| 3 | P's accept is taken by A alone; Q prepares at B and C and commits; R prepares at A and B | the same, where the two answers differ | None seen |
| 4 | P commits at A and B; Q's prepare is answered by B and C | a majority is needed to go on (one answer fewer taken as enough) | `Agreement.AMinorityCommitsNothing`, for the accept only |
| 5 | The same promise is delivered to P twice, and no other | each node is heard once in a phase | None seen |
| 6 | The same accept answer is delivered twice, and no other | the same | None seen |
| 7 | An answer comes from a node outside the set | only recipients are counted | `Agreement.OnlyTheSetsMembersTakePart`, the acceptor's side |
| 8 | A late promise arrives when P is already accepting | a phase takes only its own answers | None seen |
| 9 | A prepare at exactly the ballot promised arrives | a prepare passes the promise, never equals it | None seen |
| 10 | P's accept, taken, is delivered again after Q is promised | an accept already taken is answered as taken | `Agreement.AnAcceptAlreadyTakenIsAnsweredAsTakenAgain` |
| 11 | P's accept, never taken at A, reaches A after Q committed there | as 1, with a value chosen | None seen |
| 47 | P's accept is taken by A alone; a read over A and B returns it; a second read over B and C follows | a read commits what it found at a majority before it answers | None seen |
| 48 | As 47, for a value-less read, which may answer from the promises alone | it does so only where every promiser of the majority answered the same ballot, summary and value | None seen |
| 49 | P and Q with the same counter and different nodes, reaching the acceptors in opposite orders | a ballot is ordered by its node as well, the same way everywhere | None seen; `AgreementWire.ABallotsBytesOrderAsItDoes` is the encoding only |

## 2. A change retried

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 12 | P's accept is taken by A alone; P tries again over A and B | an earlier accept in every base is not applied again | `Agreement.ARetryAfterAPartialAcceptAppliesTheChangeOnce` |
| 13 | As 12, but Q built on it before P tries again | the ancestry, not the last ballot alone, is looked at | `Agreement.ARetryDoesNotApplyItsChangeAgainOnAValueThatAdoptedItsPartialAccept` |
| 14 | So many built on it that the ancestry no longer reaches it | unknown is told, and not applied again | `Agreement.ARetryThatCannotTellEndsUnknownUnlessRepeatable` |
| 50 | P's change is taken by A and B and every answer to P is lost; Q writes on top; P tries again | as 13, the change having been chosen and not only taken by A | None seen; 13 has A alone |
| 15 | Two names; the earlier accept is in one's base and not in the other's | found in every base, or not at all | None seen |
| 16 | As 12 and 14, for a value-less change | the same rules in `delta_bases()` | None seen |
| 17 | A delta reaches an acceptor whose value is at another ballot | a delta needs its base | `Deltas.TheRuleAsksWholeOffTheBaseAndNeverAppliesADeltaTwice` |
| 18 | The same, at the base's ballot with another summary | the summary is compared too | None seen |
| 19 | An accept of two names is kept in part | a change of several names is one keep | `Agreement.AChangeOfSeveralNamesIsNeverHalfTaken` |

## 3. The fast path

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 20 | Q prepares at A and B between P's commit and P's fast accept | nothing was prepared since | `FastPath.AnythingPreparedInBetweenRefusesIt` |
| 21 | P's fast accept is taken by A alone; Q commits at B and C; R reads A and B | the fast ballot is the reservation and no other | `FastPath.AFastValueAtAMinorityNeverOutranksACommitInBetween` |
| 22 | A move's promise, and no accept yet, comes before the fast accept | the slot's promise refuses it | `FastPath.IsLostAcrossATransfer`, perhaps only after the move |
| 23 | A fast accept meets a slot still pending | the slot is settled | None seen |

## 4. A restart

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 24 | A promises Q, stops before its store has the promise, starts again; P's accept arrives | a promise is kept before it is answered | None seen; `Simulation.TheCheckersCatchALyingSyncThatIsTrusted` by seeds |
| 25 | A takes P's accept and stops before the store has it; P counts A | an accept is kept before it is answered | None seen; the same test by seeds |
| 26 | A loses its whole state, and Q prepares at A and B, where the value was on A and C | a node that lost its state catches up before it votes | `Simulation.ANodeThatLostItsStateCatchesUpBeforeItVotes`, to be read for its seeds |
| 27 | P stops after an accept at ballot n and starts again with its clock behind | no ballot is issued twice | None seen |

## 5. A name forgotten

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 28 | An old accept for the name arrives after the purge | nothing at or below the floor is accepted | `Simulation.ANodeCaughtUpAfterLosingItsStateRefusesAStaleAcceptForAForgottenName` |
| 29 | An old prepare arrives after the purge | nor promised | None seen |
| 30 | The name is written again just before the purge arrives | only the tombstone itself is forgotten | None seen |

## 6. A move of the slot

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 31 | A plain prepare below the move's promise | the slot's promise counts for a plain change | `Reconfiguration.AChangeRacingATransferIsCarriedOrRefusesIt`, in part |
| 32 | A plain accept, promised before the move was, arrives after the move's promise | the same, for an accept | The same, to be read |
| 33 | A name written above the move's ballot after the move's promise to others | a move passes everything held in the slot, named or not | None seen |
| 34 | A majority of the new set accepts, and a minority of the old | a move needs a majority of both | None seen |
| 51 | 34 turned round: a majority of the old set accepts, and a minority of the new | the same; 34 alone stays green if only the old set is counted | None seen |
| 52 | A node stops after it answered the move's promise and before its store has it; a plain change below that ballot comes | a move's promise is kept before it is answered | None seen |
| 53 | The same, for the move's accept; the old set is asked again | a move's accept is kept before it is answered | None seen |
| 54 | The same, for the settle; a change then comes to each set | a settle is kept before it is answered, or its loss leaves only an unfinished move | None seen |
| 35 | The move's accept is taken by the new set's nodes first | they are sent it only once the old set has taken it | `Reconfiguration.AMovesAcceptReachesTheJoiningNodesOnceTheOldSetHasTakenIt` |
| 36 | The mover stops after its accept, before the settle; a plain change comes to each set | an unfinished move is finished first | `Reconfiguration.AnUnfinishedTransferIsNeitherTakenFromItsHintNorLost` |
| 37 | Two moves out of one set, to different sets; one loses | the loser's pending record is dead | `Reconfiguration.ATransferThatLostDoesNotLeaveAnAcceptorRefusingTheSetThatWon` |
| 38 | The settle reaches a node that missed the accept | it refuses the old set from then | `Reconfiguration.SettleReachesAnAcceptorThatMissedTheAccept` |
| 39 | The settle arrives twice, and again after a later move | a settle moves nothing back | None seen |
| 40 | The move made again, with the newest write on the joining nodes alone | they vouch once they have it recorded | `Reconfiguration.AMoveMadeAgainKeepsAWriteOnlyTheJoiningNodesHold` |
| 41 | The move made again once settled, with a straggler holding a forgotten name | only the new set's recorded nodes vouch | `Reconfiguration.AFinishedMoveMadeAgainTakesNothingFromAStraggler` and `...FromANodeItLeftOut` |
| 42 | A former member comes back with states of an older set | a state counts only for its own set | `Reconfiguration.AStateOfAnOlderSetIsAnsweredAsNeverAccepted` |
| 43 | A set with no record of the slot, not the genesis set, asks | the proof rule | `Reconfiguration.AnUnrecordedSlotBelongsToTheGenesisSet` |
| 44 | A name of any bytes is moved | each state is filed under its own name | `Reconfiguration.ATransferCarriesANameOfAnyBytes` (not yet landed) |
| 45 | A seed older than what a joining node has accepted arrives late | only what is newer is taken | `Seeding.OnlyWhatIsOlderOrDiffersIsTaken` |
| 46 | A member is added, and the next change reaches only it and one old member | 34 and 42 together | `Simulation.AOneNodeGenesisGrowsToFiveUnderFaults`, by seeds |

## 7. The runtime (`agreement.cpp`, read from `serve()` to the pager)

A draft, not yet sent to the coordinating session. "Has" is by title, as above.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 55 | The store answers a keep late; the reply is looked for before it | the answer goes out from the keep's completion only | None seen; the runtime's side of 24, 25, 52 to 54 |
| 56 | The store says that it kept nothing | the answer is then a refusal | None seen |
| 57 | Two requests for one name arrive while the first is still loading | a space's requests run one at a time, load to keep | None seen |
| 58 | A prepare's answer from the attempt before arrives in the next | an answer counts for its own generation only | None seen |
| 59 | An accept's answer from the attempt before arrives late, as taken | it is noted for that accept, and not counted for the one under way | None seen |
| 60 | Every recipient refuses an accept, the last after the retry began | an accept that all refused was taken nowhere, so the change may be made again | `Registers.AChangeInOneRoundFollowsAMove`, in part |
| 61 | As 60, with one recipient silent | a silent one may have taken it: unknown | `Registers.AChangeInOneRoundThatMayHaveBeenTakenIsNotMadeAgain` |
| 62 | The first holder of a base gives a piece and goes silent; the next holds another total | pieces are joined only where total and kind agree | None seen |
| 63 | The same past a summary: one answers the tail, the next the whole | the fetch starts again at the next holder | None seen |
| 64 | A holder takes a newer accept between two pieces | a fetch answers at the ballot asked, and at no other | None seen |
| 65 | A prepare's majority is complete at 10 s or later | a promise is counted for `promise_life` | `PromiseLife.APromiseHandledPastItIsNotCounted` |
| 66 | The call's deadline passes before the promise, the fetch, the change or the whole accept is handled | nothing new is sent past it | `PromiseLife.APromiseHandledPastTheCallsDeadlineEndsIt` and `CallDeadline.*` |
| 67 | Two retries of one run are both due | only the last one begins | None seen |
| 68 | A change finds a move to its set unfinished, and the move's own attempt loses | the move is finished before the change | `Recovery.AMoveLeftUnfinishedIsFinished`, in part |
| 69 | A plain prepare comes between a move's promise and its accept, inside the move's hold | it is held back, and goes through once the move is settled or the hold is past | None seen here |
| 70 | A fast accept comes in the same place | the same, as it asked for no promise | None seen; 22 is the acceptor's side |
| 71 | One of three misses the tombstone's accept; `forget()` goes on | every replica holds the tombstone before any forgets it | None seen |
| 72 | The tombstone commits with its answers lost, the name is written again, `forget()` tries again | what was written stays | `Registers.AForgetTakenBeforeANewerWriteLeavesIt` |
| 73 | A catch-up's read commits, and the owner is gone before the install | nothing is installed over a later start's state | None seen |
| 74 | A catch-up installs where the store kept a higher promise | a promise is never lowered | None seen |
| 75 | A name was purged; a node catches up; the name's old accept arrives | the floor rises to the read's ballot | `Simulation.ANodeCaughtUpAfterLosingItsStateRefusesAStaleAcceptForAForgottenName` |
| 76 | The slot moves between two pages of its names | the paging begins again | None seen |
| 77 | A replica fails after its first page | the next is paged from the first name | None seen |

Looked at and no finding: `fetched_piece()` sends an accept however old its promises are. It may: only the collecting of promises is
bounded, as a complete majority always meets a recovery's read (the register layer's design, "What 0.15.0 changes, and why").

## 8. Recovery, seeding, repair and transactions (`agreement.cpp`, read from the pager to its end)

A draft, not yet sent. "Has" is by title; those marked "read" had the test's body read.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 78 | A slot moved once already; its next move, to a set without the recovering node, is accepted but unsettled at every replica paged; nobody else calls the slot | the recovery finishes a move it finds, whatever set the slot was in before | None: `Recovery.AMoveLeftUnfinishedIsFinished` (read) moves from the genesis set only. **May be red on the code as it is**, see below |
| 79 | The recovery's read finishes a move that brings names no page listed | the slot is paged again after it | None seen |
| 80 | The slot moves between the recovery's pages and its read | it is paged again, until the deadline | None seen |
| 81 | The only replica that heard of a move out of this node's set is the lost node | the record of the other set is kept before the node votes | `Recovery.ASlotMovedOnTheLostNodesVoteStaysMoved` (read) |
| 82 | A move's promise given in an empty slot is forgotten in the restart | a slot with no names is caught up once too | `Recovery.ATransferPreparedBeforeARestartLosesNoWrite` (read) |
| 83 | The record stops being the settled one between a seeding's page and its values | each load looks at the record again | `SeedSending.NothingIsSentFromARecordThatIsNotSettled`, in part |
| 84 | A notice arrives while its slot is being repaired | the digest differs again at the next round, and the name is told | None seen |
| 85 | An owner stops after each step: the record and first part laid, each other part, the decide, each resolve, the clear | all or nothing, by the record | `TransactionProof.AnOwnerThatDiesAtAnyStepLeavesAllOrNothing` and the stepwise one |
| 86 | A lock is taken with its answers lost; another aborts and resolves it; the lock is tried again | an intent no longer there is not taken for locked | None seen |
| 87 | The same for the first part, with the record cleared and its name forgotten in between, after a reader at S raised its floor: the record is laid anew | a commit is above every floor raised for its transaction. **Red on the code as it is, by reading:** the new record's floor is 0, and the forgotten name has no ancestry to tell the retry by | None seen |
| 88 | The commit is taken with its answers lost; another finishes and clears the record; the decide is tried again | a record gone after a commit was proposed is told as unknown, not as aborted | `Stepwise.AnUnknownOutcomeIsSettledByTheRecordOrNotAtAll`, in part |
| 89 | A reader's floor and the commit meet at the record, in either order | the commit's stamp is worked out in the change, above the floor | `TransactionProof.ACommitOnItsWayGoesAboveASnapshotThatReadsItsRecordFirst`, one order of the two |
| 90 | One part of a committed transaction cannot be resolved | a committed record stays until every intent is resolved | `Finishing.ARecordStaysUntilEveryPartIsResolved` |
| 91 | An older and a younger transaction each hold what the other wants | the younger waits, the older aborts | `OlderWins.*`, each half alone |
| 92 | A record's name is being forgotten as a late lock lays a value there | only names still absent are buried | None seen |
| 93 | A slot moves between any two steps of a transaction | each step begins at the newest set known | `Moves.*` |
| 94 | A sweep meets a record name that is only promised | it is left alone | `Sweep.ANameOnlyPromisedIsLeftAlone` |

**78, by reading only.** `SlotPager::gather()` passes over a pending move to a set without this node, so with every replica pending there is no
record and the genesis set is asked. A refusal starts the finishing of a move only where its `pending_from` is the set asked
(`caspaxos.cpp:609`), which after an earlier move it is not. The recovery would then page again until its deadline and say that the slot was not
caught up, and the node would go on refusing to vote. No value is lost, and any other call on the slot, `Admission`'s included, finishes the move
and lets the next recovery through. To be shown in a test before anything is mended; the test ends with the node voting again.
- 0.14.2, read: it finishes no such move. It sees that the node is not in the pending set, passes to the next slot, and the node votes with no
  record of the move. So 0.15.0 is the safer, and stays out of the vote where 0.14.2 came back.
- With the test: every place that asks under the genesis set for want of a record is looked at, and whether a pending move seen in `gather()`
  should itself give the record. That would be the cause, and the condition at line 609 only where it shows.

## 9. Holds, the fast path's cache and admission (`agreement.cpp` to line 432, and `admission.cpp` whole)

A draft, not yet sent. "Has" is by title.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 95 | A move prepares again and again and gets nowhere, while a writer waits | a hold ends, and no new one starts until eight have passed | `Admission.AMoveEndsByItsFirstDriverWhateverIsWritten`, by seeds |
| 96 | A settle of a slot's earlier move arrives after its next move has prepared | a settle ends only the hold of its own version or an older one | None seen |
| 97 | Two changes of the same names by one node end out of order, and the older is kept for the fast path | an acceptor refuses a reserved ballot that is not its last | `FastPath.AnythingPreparedInBetweenRefusesIt`, the rule but not this way to it |
| 98 | A space is closed with one request in its store and others queued | those queued are refused, and the store's late answer reaches nothing | None seen |
| 99 | Two drivers want different sets, and each has one acceptor of the old set | a move is taken only from the set that serves, and one pending keeps another out | `Admission.TwoSidesThatWantDifferentSetsNeverSplitAName`, by seeds |
| 100 | Two drivers make the same move at once | the second finds it made, and makes no other | `Admission.TwoDriversMakeOneMove` |
| 101 | A driver stops after each step of its move | the next live node finishes it | `Admission.ADriverThatCrashesAtAnyStepLeavesTheMoveToAnother` |
| 102 | A catch-up's answer for an attempt that is over arrives in the next one | each attempt has its own turn | None seen |
| 103 | A catch-up answers twice, or after its half of the deadline | a node is counted once, and not after it was given up | None seen |
| 104 | The slot moves between the reading of its record and the transfer | the refusal's set is learned and looked at now | `Admission.ADriverThatIsBehindLearnsTheNewerSet` |
| 105 | This node's record holds a move unfinished that it has heard is made | what is learned is the word, and the move is not made again | None seen |
| 106 | The set wanted changes while the move to the earlier one is under way | one move at a time; the new set is looked at when it ends | `Admission.ASetChangedTwiceWithinSettleMovesOnce`, before the move only |
| 107 | `changed()` is called while a slot's record is being read | everything is looked at again after it | None seen |
| 108 | The node ahead dies during its turn | the next one's turn is worked out again | `Admission.AFirstNodeThatLeavesTheSlotBeIsPassedOver`, for a live one |

## 10. The isolation checker's stores and the node simulations (`sim_isolation_test.cpp` from line 196, `sim_nodes_test.cpp` from line 400)

A draft, not yet sent. Both tests' bodies were read; "Has" is from them.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 109 | Two snapshot transactions each read both names and append to the one the other read | the checker tells write skew above snapshot | The history by hand: `Isolation.WriteSkewIsG2AllowedAtSnapshot`; from a store, by 40 seeds |
| 110 | A read-committed transaction reads one name before and one after another's commit | the checker tells read skew above read committed | By hand: `Isolation.ReadSkewIsGSingleAllowedOnlyAtReadCommitted`; from a store, by 40 seeds |
| 111 | A dirty store's append is read, then taken back | the checker tells an aborted read | By hand: `Isolation.ReadingAnAbortedWriteIsG1a`; from a store, by 40 seeds |
| 112 | Two snapshot transactions append to one name | the store's first committer wins, so the history keeps its level | By 40 seeds only |
| 113 | Five nodes split three and two, each having reached every other; then healed | a peer not heard from is dropped, and met again | `SimNodes.ACleanSplitIsSeenFromBothSidesAndHealed`, the same order on 10 seeds |
| 114 | The split comes while a peer is known only through gossip | a live peer on the same side may be dropped before it is reached, and comes back when it is: the test's own comment says so and steps round it. Beside it: a node that first hears of a dead one by gossip names it active for `dead_after` from then, which is written nowhere | None |
| 115 | An advert is set before the node has met any peer | the first contact carries the newest record | `SimNodes.AnAdvertSetBeforeAPeerIsMetReachesItAtFirstContact`, the same order on 4 seeds |
| 116 | Under a split, each side proposes to the genesis set and to the set of its own roster | a set that does not serve the slot is refused; a minority commits nothing | `SimNodes.TwoRostersNamingDifferentSetsNeverBothCommit`, by 10 seeds |
| 117 | A node restarts with its store during a change; another loses its store and votes only once caught up | the store is not ready until then | `SimNodes.AgreementOverRealMembershipStaysLinearizableUnderFaults`, by 10 seeds |

- The replay tests (`ASeedReplaysExactly`, `ASeedReplaysExactlyWithAgreementOverTheNodes`, `AClientsRunReplaysFromItsSeed`) prove that a seed gives
  the same run twice. That is their subject, not a search; one seed each is enough.
- In 117 the lost store is caught up by `catch_up()` with no wait first, which the changelog says owes `recovery_wait`. The order is written
  with the wait, or with `recover()`.

## 11. The decided store, merge writes and the checkers (`sim_agreement_test.cpp`, lines 560 to 1208)

A draft, not yet sent. The sweeps' bodies were read; "Has" is from them.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 118 | Five replicas, stores that sync later: a write is taken by A, B and C alone and answered; the three stop together, unsynced, and come back voting | none: the loss is the one the contract allows, and the checker excuses it at `decided` and refuses it at `replicated` | `Simulation.ADecidedCommitIsLostOnlyWhenAMajorityStopsBeforeSyncing`, 60 seeds; `Simulation.TheCheckersCatchADecidedStoreTakenForReplicated`, up to 200 |
| 119 | As 118, with stores that sync before they answer | the keep is durable before the accept is answered | `Simulation.AReplicatedCommitSurvivesAMajorityKilledTogether`, 60 seeds |
| 120 | As 118, with A alone synced after the answer; the next majority is B, C and D | see below: the checker's own rule | None: no seed reached it |
| 121 | As 118, with one node alone stopped, its store lost | it catches up before it votes | By seeds only; order 78's family in part |
| 122 | A merge write is on A, B and C; a command's base comes from D, which lacks it | every promiser's merged state is united | `Simulation.EveryCommandSeesTheMergeWritesAcknowledgedBeforeIt`, 40 seeds; the broken one, `Simulation.TheCheckersCatchAReducerThatDropsAReplicatedMergeWrite`, up to 400 |
| 123 | A merge write lands at an acceptor between a command's promise there and its accept | the accept's value is united with what the store holds, not put over it | None seen; the sweep may reach it |
| 124 | The replicas of a merged name differ, with no fault left; one more command runs | its accept brings every replica to the same set | The same sweep, at its end |
| 125 | One node founds a slot and it grows to five, a driver stopping or cut off between two moves | as orders 101 and the moves' of section 6 | `Simulation.AOneNodeGenesisGrowsToFiveUnderFaults`, 60 seeds |

**The checkers.** Each test below looks for its broken protocol over up to 400 seeds. Each gets the one order that shows its fault, with the fault
put in by the test's own store or reducer, as now:

| # | Broken on purpose | The order that shows it |
|---|---|---|
| 126 | An acceptor votes after it lost its state | P commits at A and B; B loses its state; Q prepares and commits at B and C |
| 127 | A proposer skips prepare | P commits at A and B; Q, not having asked, sends its accept to B and C at a higher ballot |
| 128 | An acceptor forgets its promises | order 1 |
| 129 | A reducer rolls the base back | order 3, the older answer taken |
| 130 | A sync that keeps nothing is trusted | order 126, B restarting on what its disk gave back |
| 131 | Two rosters name different sets | P commits to A and B of A, B, C; Q to D and E of C, D, E, the two majorities not meeting |

**Order 120 is a fault in the tests, by reading; nothing in the product.** `fixtures/sim/durability.h` excuses a decided loss only if a whole majority
stopped together and none of them had synced. The contract (`contract/ack_level.h`) says only that a majority lost power together, and it is right: with the write
on A, B and C, and B and C losing it, B, C and D are a majority that never heard of it. The fixture would call that loss a defect. The test is written first,
against the contract; then the fixture's rule is brought to it. `Durability.EachLevelIsExcusedOnlyByWhatLosesIt` has one line that holds the stricter rule and
changes with it: the specification did not change, the line misread it.

### Asked for by the coordinating session (they belong to section 8)

Read in the code before order 87's mend is shaped; their tests wait until after the tag.

| # | Order | Rule taken out | Has |
|---|---|---|---|
| 132 | The owner's commit and another's abort meet at the record, in both orders, and once with the loser's answers lost | The record is decided once, and the loser is told what was decided. By reading it holds: each change leaves a decided record as it is (`abort_record()`, `decide()`); a commit that finds no record writes none, and is told as aborted if it never proposed, as unknown if it had | 85, 88 and 89 are beside it |
| 133 | A resolve of a finished transaction, delayed or repeated, arrives after a later transaction has locked the name | A resolve touches only its own transaction's intent. By reading it holds: `give_back()` changes a name only where `own()` finds this id, and an old accept is below the ballot the later lock was taken at | None seen |
| 134 | A lock's accept, delayed, arrives after the record is cleared and forgotten, and its owner does not try again | It lays nothing. By reading it holds: the names given back and the record's tombstone are at higher ballots, and forgetting a name raises the slot's floor above its tombstone's (`on_purge()`), at or below which no accept is taken | None seen |
