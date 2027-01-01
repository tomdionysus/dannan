# Node's stop order: the one order every NEITHER mend follows

Accepted by the coordinating session as the order, 2026-12-30, with five amendments (below, "How each row is done").
Written at cfb4a1de on `feature/roster-driver-gate`; updated with each row as it lands.

The rule it serves (the IoC lifecycle rule): whoever builds a thing stops it, in reverse dependency order, and a
component never stops what it was handed. Node's promise from it: when `stop()` returns, no code that reaches the node
is running, and none starts after. `~Node` is `stop()` then `_buffers->detach()`, then the members are destroyed in
reverse declaration order, which is safe only on that promise.

Handed, never stopped by Node: the io context and its threads, the ports (clock, steady time, files, log sink,
random), the cluster key. Everything below is owned: Node builds it, so Node stops it.

Each step is a stop that closes, so nothing new begins, and waits, so nothing begun is still running. "Closes" and
"waits" below are what each must do. Where it does not yet, the row is marked and is an item with its red.

1. **Say it is leaving**, while everything runs: `say_leaving()` (partition step 5). Waits a bounded leave notice.
2. **Close the doors from outside.** `_stopping`; the operator desk's acts (`_operator_acts`); the operator server
   (http::Server::stop); the operator listener (stop_accepting, which waits for the acceptor's close).
   - The server's stop does NOT wait for a handler running in an exchange, and that handler captures the node. To
     mend: the stop is given a `done` and Node waits on it, bounded.
   - The desk's posted acts are NEITHER (row 7, landed as 69f553c9): they and every answer's signature run through a gate in the desk's shared core, which Node::stop closes straight after `_operator_acts`.
3. **Stop the drivers, the parts that start work of their own**, each closing and then waiting for a step in hand. In
   order, the callers before what they call:
   - the founding (`_founding`; its timers are NEITHER, row 8, landed as cef7472d): every strand step runs
     through a `contract::StepGate` in its Core; `stop(waiting)` closes it, waits for a step in hand and answers the act
     inline. So found() builds the act whole before it publishes it; no port runs between the publish and the
     assignments, so no seam reaches that window, and the ordering is a guard (the coordinating session, 2026-12-31);
   - the keep-list five (`_declaring`, `_leaving`, `_silence`, `_joiner`, `_chain_driver`). `_declaring`'s and
     `_leaving`'s posts read `ports.member->view()` before their lock, and `_declaring`'s completion books
     `ports.schedule` with no `_stopped` check: both to check `_stopped` first;
   - `_found_act` and `_join_act` (row 6, landed as 98dbe766; its destructor close, row 6b, as 6276c3ad): each act holds a `contract::StepGate` shared with
     every act begun (an act's Run outlives the object), and every step runs through it: the posted begin, the driver's
     and the joiner's answers, the join act's look again. `stop()` comes after the keep-list five, and the destructor closes it if stop() was not called; a step it closes
     answers the caller (unavailable, or not known once the founding or the join was handed over) and reaches no port.
     The operator desk's done, which an answer reaches, is row 7's (69f553c9). `_join_desk`'s stamp, checked here: it is called only
     inside the change it hands the ChainDriver (join.cpp 129-131), so it runs in the driver's step and the driver's stop
     covers it.
   - the roster driver, then the roster keeper (row 3: done on this branch, 600d1e6d and cfb4a1de);
   - ServedGate (row 2, done: 2ee83376): its steps run through a `contract::StepGate` and its `stop()` comes after the
     roster driver's and before the keeper's;
   - the fanout (row 5, landed as d2891098): its replay ask and replay answer, the steps that call hooks,
     run through a `contract::StepGate`, and its `stop()` comes after the keeper's. Its other posts (deliveries to a
     subscriber's executor, a push's or a bulk publish's done) and its TimeWait reach no hook. A stop from inside one of
     its steps returns `inside` and does not wait (StepGate's contract, kept by the coordinating session's ruling of
     2026-12-31: a value the caller is handed, and a throw would leave the owner half-stopped). Node::stop is never
     reached from inside a fanout step: the steps only place hooks.call, and deliveries run outside the gate. A later
     row that adds a path from inside a step to a stop owes a red for it.
4. **Stop the Agreement and drain it** (row 1, NEITHER, the first item). It has no stop: its header (agreement.h
   706-711) leaves the drain to its owner. Its ports reach `_members`, `_net`, `_founding` and `_gate`, and
   `agreement_call` reads `_members.active()` before it checks `_stopping`. After its callers (step 3), before what it
   reaches (steps 6 and 9). The roster store's first-keep hook (row 9) is closed here with it.
   - Row 9: the hook (node.cpp 1017) runs inside `FileStore::keep`'s own call (file_store.cpp 304-313, 370-387), which
     writes and syncs before it returns and posts `done`. A catch-up's install (agreement.cpp `catch_up_on`) and a
     recovery's record of a slot moved away (`Recovery::moved` and `record_moved`) read `closed` and then called the
     store after letting go, so a store call, and the hook in it, could begin after `stop()` returned. Each of their
     store calls is now made through `Core::into_store`, under a shared hold of `lifetime`. The stop's write waits for
     a call under way, and once it has closed none begins; each continuation is posted out of the hold. The reds are
     `Simulation.ACatchUpStoppedInsideItsInstallKeepsNothingAfterTheStop` and
     `Recovery.ARecoveryStoppedInsideAMovedSlotsRecordKeepsNothingAfterTheStop`. A recovery's last `caught_up()` is
     made the same way, and its finish says it did not recover when the store cannot be told: "the node is stopping" if
     the stop was seen (`ending`, or the spaces already let go), "its space is gone" if the space was unserved. Reds
     `Recovery.ARecoveryStoppedInsideItsLastKeepTellsTheStoreNothingAfterTheStop`,
     `Recovery.ARecoveryEndingInsideItsLastKeepTellsTheStoreNothing` and
     `Recovery.ARecoveryWhoseSpaceIsUnservedInsideItsLastKeepDoesNotSayItRecovered`. Landed as 85797dbd (2027-01-01).
   - Why `lifetime` and not a `contract::StepGate`: the Agreement's stop is already a gate, of the same parts.
     `lifetime` is StepGate's shared lock, `closed` and `ending` its open flag, and `InPort` its inside-marker, and it
     already guards the agreement's other ports (`send`, `published`, `capable`). A StepGate for the store calls alone
     would split one component's stop across two gates. Moving the whole Agreement onto StepGate is a refactor of its
     own, not row 9's.
   - What the port promises: a keep is durable before `done` (agreement.h 142), and `done` may come from any thread
     (81-82). A store that writes after its call returns is doing its own work, which its owner stops after the
     agreement's stop. The node's roster store does all of its work inside the call.
   - The lock order: `lifetime` (shared), then the store's own lock (FileStore `_mutex`), then the hook's file writes
     through Node's `_files`, which takes no lock of the agreement's. `lifetime` is taken for writing only by
     `Agreement::stop` (agreement.cpp, after `forwarding`, `mutex`, `answering` and `publishing` have each been let go),
     and Node calls it holding no lock (node.cpp 1679). Nothing a keep needs is held there.
   - What row 1 mends (accepted 2026-12-30) is the promise, not a use-after-free. Under `lifetime`, which `~Agreement`
     already waits on, the Agreement enters Node's call port (node.cpp 906) and advert ports (941, 955). Those reach
     `_members` (node.h 743) and the net members, all declared before `_agreement` (node.h 805), so they outlive that
     wait. But until `~Agreement` every step still enters them after `stop()` has returned. The red is
     `Node.AStoppedNodesAgreementReachesTheNodeNoMore`: `hint()` still names the node after its stop.
   - Checked and safe, with the reason: `unknown` (node.cpp 962, reaching `_founding`) and `wrap` (968, reaching
     `_gate`) are freed before `~Agreement`. They are called only from the serve entry points, defer_unknown
     (agreement.cpp 816, from serve_request) and `Agreement::serve` (2971). `Server::stop` waits those out at step 6
     (server.cpp 339-341), and hosted callers stop before the node. defer_unknown's second serve passes again=true and
     never calls `unknown` again. **If step 6 moves, check this reason again.**
5. **Close the schedule to new work**: `_scheduled` false, `end_waits()` (no wait `after()` began reads the clock again),
   `request_stop()` for the maintenance loops.
6. **The transport**: `stop_serving`, then `cancel_outbound_calls`, so a loop or task waiting on a call is released.
   The bare call completions `place_call` posts on `_io` (row 4) are mended in `place_call`, through the gate, if every
   completion passes through it; otherwise each is a row.
7. **The workers and the paths**: `_workers.stop()` (queued work told it stopped, running work waited for),
   `_paths->stop()` (joins its workers).
8. **Close the schedule's gate**: `gate_of(_scheduled).close()` waits for a step under way, now that whatever it
   might wait on has been released (steps 6 and 7). After (a)'s mend (01f9a4b1) this covers `after()`'s hosted tasks.
9. **Join the maintenance loops.**
10. **Leave the state on disk**: `flush_counters()`; `_members.defer_observed_writes({})`, which does NOT wait (a wake
    already copied runs after the clear: to clear under the observer's lock, or wait for the wake in hand);
    `_members.flush()`; the connectivity refreshes answered empty; readiness off; then the connectivity mapping and
    the observation recorder, last.

Checked and safe as they are, each with its reason:

- `_shares`' callback: synchronous, called from Demand::set on the caller's thread one at a time; `~Shares` waits for a
  change in hand (sched/shares.h 105); it reaches only `_gates` and `_memory`, declared before `_shares` and so outliving it.

## How each row is done

The order of work: row 1 (the Agreement), then 2, 4, 5, 6, 7, 8, 9, 10, and the two do-not-wait rows of steps 2 and 10.
Everything here blocks the 0.16.0 tag. Each row gets its red, its mend, its neighbours and then the branch gate.

- **The local gate before each landing** (the coordinating session, 2026-12-31): the red once, the whole suite at the
  mend, clang with the warning gate on the changed sources, and clang-tidy's `bugprone-use-after-move` (as
  `tools/ci.sh tidy` runs it) on the changed sources. Tidy was added after row 8's landing passed clang and went red
  at hosted tidy (founding.cpp 852).
- **Row 10** (the coordinating session, 2026-12-31): four store loads still begin after a stop's check with no hold:
  `Seeding::load`, `recorded`, `Sweeping::next` and `held_on` (agreement.cpp). They write nothing and do not reach
  the hook, but the contract says no port is called after `stop()`. Each path the sim can reach gets a red; any it
  cannot reach is said so before the mend.

- **The red's shape** is the lifecycle red's: the component held inside a step by a sink or a port, the node destroyed
  on another thread, and the test waiting, bounded, on one of two events: the node gone (the fault) or the component's
  stop saying it waits (the mend). Waiting on such a line is a presence event (accepted).
- **The order is a table in code, checked by a test** (amendment 2; the maintainer's rule that each milestone has an
  automated, stated rules check). The table is `dannan/node_stop_order.h`, named from the comment on `Node::stop()`: one row per data member of Node, in declaration order, with its step (or handed, or nothing to stop, with why) and what it still owes from the rows here. `NodeStopOrder.*` checks it against node.h's text.
  A test fails when an owned member has no row, and has its own red: a member added without a row, seen to fail. It is
  done when row 1 lands, not at the end.
- **A drain closes and waits for a running step, never for an outstanding call** (amendment 3). Step 4 runs before
  step 6 cancels the calls, so a drain that waited on a call would wait out its deadline. Row 1 says so, and its red
  finishes, on injected time, with no call deadline passing.
- **One in-step rule for every driver** (amendment 4). Each stop in step 3 that can wait (the founding, the keep-list
  five, the found and join acts, ServedGate, the fanout) behaves as the roster driver's when called from inside its own
  step: it says so at error level, closes and does not wait. Each has a red, done with its row rather than as a sweep.
  The rule lives in one place, `contract::StepGate` (dannan/contract/step_gate.h, the coordinating session,
  2026-12-31): each component holds one by value, runs its steps through `run()` and calls `stop()` from its own stop,
  which reports `inside` for the component to say at error level.
- **Every wait is bounded on injected time and leaves evidence when its bound passes** (amendment 5): say_leaving, the
  server's `done`, the listener, the drains and the gate. Where an adapter keeps a real bound, as stop_accepting does,
  the table says so. Never a silent pass.
