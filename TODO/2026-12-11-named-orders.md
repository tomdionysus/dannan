# Named orders for the agreement protocol, in place of seed sweeps

Draft, 2026-12-11. The first work after 0.15.0's tag; nothing here is built. Why: "No proof by repetition" in
[`ACTIVE.md`](ACTIVE.md).

## How it is done

- One test for each order below. It delivers, holds, drops, repeats or reorders named messages, one at a time, with no random choice.
- Each is shown red once with its rule taken out of the code, and green with it. The rule taken out is named in the test's comment.
- "Has" names a test that looks, by its title, to force the order already. **None has been checked against its rule taken out.** That check
  is the first step: one that stays green does not cover the order, and the order is written.
- Of the 54, 26 have such a test, in part at least; 28 have none, or only a sweep. Numbers are never reused, so later rows are out of order.
- "None seen" means no title suggests it. The test file is read before anything is written.
- **Order of work:** the orders with no test first; then those with one, each with its rule taken out; then section 7's lists.
- **An order that is red on the code as it is stops the work** and is told to the coordinating session before any mend.
- **Cost:** for each rule only the changed file is compiled, into a small program of the agreement's tests, on one claimed core, and only that
  order's test is run. The changes are patches under `build/`, never a switch in the product. The whole suite runs once, at the end.
- The sweeps stay as they are until every order is in place. Then each sweep's test keeps its name and holds the orders of its part.
- A rule that no order turns red without is a finding: either it is not needed, or an order is missing. It is told, not removed.

The cases come from `dannan/agree/caspaxos.cpp` at develop, read from `admitted()` to `Attempt::on_accept()`. The runtime's part
(`agreement.cpp`) and the transactions' are still to be read for theirs; those lists below are a start, not complete.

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

## 7. Still to be listed

- `agreement.cpp`: the retry and its deadline, the fetch, the catch-up, the order of keeps and answers, a duplicate request at the runtime.
- Transactions: the lock, the decide and the apply, each with its owner stopped between, and a slot moved between.
- Admission, the decided store, merge writes, isolation, and the node simulations: each has a sweep, and each sweep's cases are read from its
  own code before they are listed.
- The checkers: each "TheCheckersCatch..." test finds its fault by seeds now. Each gets the one order that shows its fault, from the tables.
