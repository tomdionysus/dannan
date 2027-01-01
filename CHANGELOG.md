# Unreleased

- NOTICE, the advert cap: a node keeps room in its record for the three adverts it places late (`dannan.leaving`,
  `dannan.health`, `dannan.roster.recovering`), so a hosted system gets 3 fewer than `max_adverts` (61 of the default
  64). Before, a hosted system that filled the record made the node's stop throw, out of `~Node` too, and its drain or a
  worse health throw from the telemetry step. `Agreement::serve` at the cap now refuses the space whole: its throw
  leaves neither the space served nor any of its adverts, and counts the space's slot advert (`agree.slots/<space>`),
  which `serve` now places empty so a space served is never left unseen by its peers. A slot advert with no room, and any of the node's own that
  still finds none, is logged and counted (`adverts.refused` on the status surface) rather than thrown.
- Breaking, wire: version 5 alone. No release spoke version 4. The number is raised because a node now counts a replica
  set of even size by another rule (the next entry), and one that counts by the older rule must be refused at the
  handshake, by name, not trusted to be kept out. A page of a slot's names also tells which have an accept on its way,
  which a node of version 4 would refuse. A cluster on a build of `develop` that spoke
  version 4 stops and starts again together, as one on 0.15 does.
- NOTICE, a change in what decides: a replica set of even size also decides with exactly half of it, where that half
  has the set's first member. A set of two goes on with its first member alone, and never with its second alone. Sets
  of odd size are as they were. The rule is `cluster::may_decide()` (`dannan/cluster/deciding.h`), asked through
  `ReplicaSet::may_decide()` and `may_block()`; `ReplicaSet::majority()` is removed, and `agree::merge()` over prefix
  answers takes who gave each answer and the set. See docs/upgrading.md. With two nodes, a decided write may be on
  one disk until the second has it. So `Agreement::recover()` on the first of two, its state lost, ends not committed
  and says why once the second has answered, and its store does not vote. What exactly half of an even set decided is
  owed to the set: it is brought to the others in the background until more than half hold it, and
  `Agreement::owed_slots()` counts the slots still owed. That work begins with a page of names, so `agree_names` and
  its reply travel in any class, on the control lane.
- Changed: agreement's messages may travel in any frame class on the control lane, no longer control frames only. A read or a
  catch-up is sent under the work class it is asked with (`sched::WorkClass`, control by default); a settle stays control.
- Added: the cluster's list, as a chain of records each decided by the members before it (`dannan/cluster/`), kept
  under `cluster/` in the state path, with the founding named beside it in `list-held`, so that a node which lost its
  list alone is told from one of an earlier version and its log gives the one remedy that applies. An operator founds it once on one node, the others join by themselves, and a
  member nobody hears is marked silent, then retired, and joins again by itself when it is back. One whose disk lost the
  chain gives no vote until the others have decided its next incarnation. A member goes for good by `Node::leaving()`.
  Nothing else in Dannan reads the list yet. New messages: 39 to 42, answered by 125, 126, 128 and 129.
- Added: `cluster.list` (`NodeConfig::keep_list`), off by default. Nothing reads the cluster's list yet, so a node
  keeps it, with its operator's desk, key and port file, only when told to; off, none of it is built, the list's
  messages are refused by name (`no_list`), and `Node::found_act()`, `leaving()` and `chain_view()` throw.
  `found_at_each_start` needs it. See docs/guide/founding.md.
- Added: `dannan-operator`, the acts an operator runs on a running node (`found-here`, `join`, `acts`, `run`), over a signed
  route on a loopback port that each node now opens. The operator is whoever can read the node's key: the
  custody's, or without custody `cluster/operator-key`, mode 0600, which the node makes. See
  docs/guide/founding.md.
- Added: `NodeConfig::found_at_each_start`, for a node that keeps nothing on disk and has no configured peer.
- Added: `NodeConfig::systems`, what a node runs, declared by its host: each system's name, whether it holds heads and
  stores objects, the capacity it offers, its stored format and its capabilities. The list carries it from the founding
  or the join, and a declaration changed at a start is proposed to the list. A system left out stays in the list as it
  is (docs/guide/founding.md, "What a node runs").
- Added: `cluster::place()` (`dannan/cluster/place.h`), who holds a set: a pure function of the cluster's list and the
  space's settings, by weighted rendezvous in whole numbers. No set is moved by it yet.
- Mended: an accept was given up when its acceptor had moved nothing for the attempt's first round (250 ms), so a dial
  slower than that lost the value, and the replica stayed without it. An accept now lives to its change's deadline; the
  round only decides when the change goes on without that replica. One attempt's accept to a replica takes the place of an
  older attempt's still on its way there, and a change that first finishes a move sends a replica nothing beside the move's
  accept, so a large value waits at its sender once; a slot is brought to a replica by the background work only when no
  accept that may still bring it is on its way. A finished move's accept still on its way answers a replica that asks for
  its names whole: that request was dropped, and a node joining a set that held the move widely without it could stay
  without the names. `agree::Agreement::Call` returns what gives the call up. See docs/upgrading.md.
- Stated (no behaviour change, for Mimir): an acceptor's votes never depend on its node's clocks. An Agreement is
  given no wall clock and its acceptor reads no hybrid stamp, so a node out of bounds, or not issuing stamps, still
  promises and accepts and its peers' changes commit on it; its own transactions are refused at their beginning.
  Tested by RegistersTxn.AnAcceptorThatIssuesNoStampStillVotes.
- Fixed: a call's stall notice could come a period late, or not at all, when the clock moved while the previous notice
  was being written: the watchdog counted the next period from when it re-armed, not from when it measured the quiet.
- Added: a node's stop says, at info under `node`, "stopping: waiting for a step on the node's time already under way"
  when it finds one running and waits for it to end.
- Fixed: `contract::TimeWait::cancel()` and `expire()` could return while the wait's poll was still reading its time
  source on another thread, so a node's clock destroyed after the node, with the io running on, could be read once
  more (ASan, a node test). They now wait out a look in progress, and the wait reads its source no more once either
  has returned. And `Node::stop()` left the waits `Node::after()` had begun running on the clock (five per node, the
  silence watch, the leaving, the joiner, the roster driver and the served gate): it now ends them, and an `after()`
  past the stop is refused. So the source need outlive a wait only until it fires or is ended, and what `dannan::Ports`
  names only the node, as the words said before. Tested by TimeWait.ACancelReturnsOnlyAfterALookAtTheSourceHasEnded,
  TimeWait.AnExpireReturnsOnlyAfterALookAtTheSourceHasEnded and Node.AStoppedNodeReadsItsClockNoMore. See
  docs/upgrading.md.
- Added: `Agreement::stop()`, and an optional `status::ScopedLogger` as the constructor's last parameter, defaulted.
  After a stop, no port of the owner is entered again: every space is closed and its queued requests refused, and no
  answer, advert or call reaches the owner. A port call under way is waited for, a call on the network is not, and a
  second stop does nothing. A stop called from inside one of the ports closes without waiting, and the logger says so
  at error level. The destructor stops it as before. A Node stops its agreement in its own `stop()`, after the parts
  that call it, so the agreement no longer reaches a stopped node.
- Stated (no behaviour change, the coordinating session for Kvasir): `~Agreement` posts each call's ending to the
  caller's executor, run after the destructor returns, so its owner stops or drains that executor, or keeps what
  the completions capture alive, before destroying it. Not checked: Dannan cannot see a caller's captures, and
  AddressSanitizer finds the fault. See docs/upgrading.md.
- Mended, in no release (found by Nightcap on a develop pin): a cluster founded while its nodes run serves its spaces with
  no restart. `agree::Registers` kept the genesis set as it was when made, so one made before the founding, the node's
  own for the roster among them, never had one. It asks the agreement each time now.
- Fixed: finishing another node's transaction (`Agreement::txn_finish`) on a node of a cluster not yet founded, where no node serves
  the transaction's record, threw out of the io context. It now ends unanswered and says that the space is not yet founded.
- A register's refusal where no node serves its slot now begins "the space is not yet founded".
- Mended: on x86-64 the roster keeper's failures lost their reason and ended at the colon ("the roster could not be
  read: "), in five messages, `Diagnostics::roster_why` among them: the outcome was moved away before its reason was
  read, in an order the compiler chooses. arm64 was not touched. Tested by Node.AnUnfoundedNodeSaysWhyItsRosterWaits.
- `tools/ci.sh tidy`, a hosted job: clang-tidy's bugprone-use-after-move over every source, starting at no hit and
  without suppressions. It names the fault above on either architecture. Ten places that were right but not plainly
  so were rewritten, with no change of behaviour.
- NOTICE, a change of behaviour, the reserved share: loader and speculative work each keep a tenth of the node while
  foreground never stops, in the worker pool, the request scheduler, each session's link, the class gates and the
  memory ledger. Before, a steady foreground could hold them off for good. Set by `NodeConfig::shares` or
  `cluster.shares.loader`, `.speculative` and `.bound` (thousandths: 100, 100, 500). A system that is behind asks for
  more through the new `Context::shares()`, `demand(work, name).set(thousandths)`; the largest demand for a class
  counts, and the two together never pass the bound. Control stays first and uncounted. What a host may notice:
  - a class gate at its default weights (95 to 5) gives background work a tenth rather than a twentieth; weights that
    give more than the share are kept;
  - a gate charges a burst the time it used, at least one microsecond, where it charged at least a millisecond, so
    short background tasks get their share of the time;
  - foreground's largest single admission to the memory ledger is smaller by the two floors. Where they would leave no
    room for `SessionLimits::max_message_bytes` they are lowered, with a WARN at the start (`MEMORY FLOORS LOWERED`);
    `RetainedMemoryStats` shows the floors in force;
  - the buffer pool's idle buffers are reclaimable: freed for a waiter of any class, counted in
    `BufferPoolStats::freed_shed`;
  - `RetainedMemoryLedger::try_acquire_or_notify()` asks for shedding before it keeps the retry, so shed callbacks run
    on its caller's thread: call it under no lock that one of them takes.
- NOTICE, wire 4, unreleased until now: an agreement's prepares, accepts, fetches and their answers may travel in any
  class, on the control lane only. An agreement read, `Registers::read` and `catch_up` take an optional class, control by default; votes,
  commits and sweeps stay control's.
- FIX, a replica that missed a commit was left behind by the fast path. A node that changes the same names again and
  again goes one round, on the base its last commit left; a replica that had missed one commit refused every such base
  while the others committed without it, so it stayed at its old value, and its set one replica short, until something
  else prepared those names. A replica that answers that it is behind now sends the next change of those names the full
  way, which brings it up, and the one after is one round again. A replica that is merely down, or takes no votes,
  costs nothing. Nothing committed was lost. Nothing in the API or on the wire changes.
- API: `dannan::Ports` has a last member, `boot_time`, a clock that counts the time the machine was suspended, and
  `contract::BootTimeSource` is it. No default: each program that makes its own ports names it.
- The cluster list's fence (the design's 4.6): each member keeps a lease on the list, renewed by the members' answers and
  ended within the fence time of any record that ends its seat, whether or not it has heard of it. The node logs when it
  gains the lease and when it loses it. A founding sets the fence time to a third of `cluster.dead_after_ms` and the guard to twice
  that, and the members ask one another at least four times in a fence time: more often than `cluster.heartbeat_ms` where that is
  too long for it, which the node logs. Settings that cannot carry the fence (a `dead_after` under 12 ms) are refused as
  `settings_unfit`, a new last `cluster::Reason`, naming the setting. Nothing is decided under the lease yet.
- The cluster contract's second version, as first headers: `dannan/cluster/` declares the founding and the list as
  values, the Cluster, Clock and Operator ports, decided registers with their reasons and marks, the transaction
  record, the hand-over of what a former member held, and the store port of the decided-space engine. A host can
  write its ports and fakes against them. Nothing in Dannan answers with them yet, and a name or a shape may still
  be corrected until the second version works. An addition: nothing that built before changes.
- An admin page and its routes under a base of the operator's choosing (tir-admin's admin-base.md). Additions, each off
  unless asked for: `admin::ApiOptions::base` puts every route, the OpenAPI document's paths and `admin::Common`'s module
  under `/name/`, while `/health`, `/ready` and any route with `admin::RouteOptions::at_root` stay at the listener's root;
  `http::StaticSiteOptions::page` (`http::SitePage`: `base`, `placeholder`, `reserved`, `missing`) answers one page for every
  path under the base that no route takes, a dotted deep link included, with a 307 from the base without its last slash;
  `http::Router::add_last` is the place it takes; `http::RouteOptions::accept` limits a route to requests that name its
  media type, with `Vary: Accept` on every answer there; `dot_names`, on both `RouteOptions`, reads the names `~`, `~.` and
  `~..` as the empty name, `.` and `..`. A base that is not one throws at the start. A site with `spa_fallback` and no
  `page` is as before. See docs/guide/admin.md.
- The admin kit guards a change of a merged object: `admin::Call::if_held(held)`, beside `if_match`. A request
  without `If-Held` goes on; one whose `If-Held` names another version than the node holds is answered 412
  `<service>.not_held`, and nothing is to be changed. The guard is one tag, compared whole. An `If-Match`
  that names a tag is refused there, 400 `invalid`, with a message that names `If-Held`: a merged object cannot keep
  what it asks. A preflight's
  `Access-Control-Allow-Headers` is now `Authorization, Content-Type, If-Match, If-Held`. An addition: nothing
  that built before changes.
- The admin kit answers a merged write that fewer members hold than it sought: `admin::Call::respond_spread(status,
  body, spread)`, with `admin::Spread{held, sought}`. The write succeeded; the answer says how far it has gone in the
  header `Tir-Spread: held=<n>, sought=<m>`, which CORS exposes, and in a body field `"spread": {"held", "sought"}`.
  A route that answers 204 answers 200 when short, since a 204 has no body. Held by all it sought, a write is
  answered as before, with neither. An addition: a route that does not call it is unchanged but for the exposed header.
- NOTICE, a source change, as the coordinating session ruled on Kvasir's finding: a booked wait can be taken back.
  A schedule returns the new `contract::Cancel` (`std::function<void()>`): `contract::Schedule` is now
  `std::function<contract::Cancel(std::chrono::milliseconds, std::function<void()>)>`, and
  `agree::Agreement::Schedule`, `NodeConfig::schedule` and `sched::WorkerPoolConfig::schedule` are that type. The
  hosted clock port's `dannan::Time::after` returns the Cancel (not `[[nodiscard]]`; it may be dropped), so an
  implementation of `Time` changes its signature, and a void function that returned `time.after(...)` drops the
  `return`. Every provider's Cancel is never empty, safe from any thread, after the task ran and twice; once
  called the task never runs and what it held is let go. A schedule of a program's own returns one (`[] {}`
  where nothing can be taken back). Used: `contract::Completion` takes back its deadline when answered; a
  `sched::WorkerPool` on a schedule takes back its turn at `stop()`, which waits for a turn already running
  unless called from inside it; an `Agreement` takes back a change's or a sweep's deadline when it ends, and when
  it is destroyed takes every wait it still holds off the schedule and brings it forward instead, posting its task
  to the agreement's executor at once (a wait asked for after that is posted as it is asked, never booked);
  `Agreement::brought_forward()` reads how many it brought forward. `contract::TimeWait::cancel()` now takes the
  task back even after the wait fired and before the executor ran it. No wire change. See docs/upgrading.md.
- Changed, as the coordinating session ruled with the cancellable schedule: a call still in flight when its
  `Agreement` is destroyed now ends at once, not committed, with "the node is stopping" as its reason. Before, it
  stayed unanswered until its deadline passed and then ended as not committed within the deadline. A change whose
  run is let go unanswered, its executor destroyed before it ran again, answers the same on the caller's executor.
  The completion is posted while the `Agreement` is being destroyed and runs on the caller's executor, so it can
  run inside the owner's own teardown: whatever it touches (a captured reference, an object it writes) must
  outlive the `Agreement`. A test declares a callback's target before the node or fixture that owns the agreement.
- Changed, as the coordinating session ruled on Dagda's finding: a node that lost its agreement state no longer
  votes from nothing. Before, `Agreement::recover` that heard from no other node, or found no slot advert, took
  the node for a cluster of one and finished, so a wiped node alone in its genesis set inside a larger cluster
  voted from an empty store; and a node that kept its id and lost `state/agreement/roster` served the roster space
  ready at once. Now a recovery that can ask no other node fails, naming why, and a cluster of one that lost its
  store is founded again only by the explicit act: `Agreement::recover(..., RecoverOptions{.alone = true})`, which
  a node makes when its operator sets the new `cluster.agree.recover_alone` (`NodeConfig::agreement_recover_alone`).
  It is refused where the genesis set or a slot advert heard names another node, and the refusal names that node.
  Used, it is logged at WARN naming the node and the operator's statement, and Status shows it
  (`Diagnostics::recovered_alone`). A node marks `state/roster-kept`, durably, before its roster store's first
  keep. With the mark present and the roster store empty, the node holds the roster space back (listed in
  `Diagnostics::held_spaces`), recovers it, and only then votes. Its roster proposal stays advertised, so its peers
  serve it the space, with the mark `dannan.roster.recovering` beside it while it recovers: the roster's founding
  passes over a node so marked, naming it, and a marked node founds nothing. With no mark (a new id, an id made by `init-custody` before
  its first start, a node upgraded from 0.15.0) an empty roster store votes at once, as before. The mark is a file
  of its own because a 0.15.0 node reads `node-id` as the id alone, so a rollback still starts. Test setup: the
  test `Recovery.AClusterOfOneRecoversAtOnce` now passes the option, and a new test beside it asserts the refusal
  without it. New: `agree::RecoverOptions`, `agree::recovery_deadline(step)` (the deadline to give a recovery:
  `recovery_wait`, then the step, so that none falls within the wait, where `recover` refuses it at once),
  `FileStoreOptions::before_first_keep`, `identity::roster_kept` and `identity::mark_roster_kept`. See
  docs/guide/founding.md, "Losing state, and recovering alone".
- Fixed: a node that stopped could go on being counted by a peer that had heard it leave, until it was silent for
  `dead_after` and then as a member lost, not one that left. An older copy of its record, from a slow handshake or offered
  again as a session's ping was answered, replaced the goodbye where that was stamped ahead of the peer's clock, as a change
  is by a millisecond. A direct copy its owner made before its last direct word now changes nothing.
  `Membership::observe()` takes when the connection the copy came by was begun; `net::Established::began` says it.
- Added: a node that stops says in its log which peers did not hear it leave, and why.
- Fixed: a node whose state directory was put back from an older copy could vote with no memory in a space it had served
  since the copy was made. The record of the spaces it has served did not name such a space, so the node took it for a
  new one and voted in it from an empty store. The record now says, for good, that the node was restored
  (`identity::ServedSpaces::restored`), and a space it does not name recovers from its peers before it is named and
  votes. `ServedSpaces::adopting` takes the spaces that have recovered beside the sequence, and keeps only those names.
- Fixed: a restored space could never finish its recovery through the served-spaces gate, whose deadline fell within the
  wait `Agreement::recover` makes before it reads. The gate now gives `agree::recovery_deadline(deadline)`, so
  `placement::ServedGatePorts::deadline` is the time for the reads alone.
- Fixed: the second node of two that lost its store can recover from the first. The catching-up read of
  `Agreement::catch_up` and `Agreement::recover` counted the node that is catching up among those it needs, and that
  node cannot answer, so with two nodes it never committed. It now asks the others alone and commits once those that
  answered may decide without it, so they meet every part of the set that may decide. For an odd size that is the
  number it was. The first of two, which may decide alone, is refused.
- Changed: `Identity::derive_local_v1`, `crypto::Suite::kdf_v1` and `identity::cluster_key_v1`, announced as
  going in 0.16.0, stay through 0.16.x, so a hosted store can still open state sealed under them until it has
  re-sealed. They are for reading existing state only.
- NOTICE, wire, beside the schedule's: the register forward gains kind 5, `forget_if_absent`. Forwarding is new in
  0.16.0 and a 0.15 node takes no forward at all, so no released node is affected; a forward of kind 5 reaches only
  0.16.0 members, which decode it.
- Added, as Ath asked: `agree::Registers::forget_if_absent(name, ...)` and `agree::RegisterOp::forget_if_absent(name)`
  (kind 5 on the forward's wire), a forget that deletes the name only when it holds no value, and otherwise
  declines with the value that stands in `Outcome::values`. A lock released by a clear and then a forget could
  have the plain forget bury a lock another node took between the two; the conditional forget leaves it. Made
  twice it deletes no value, so a forwarded one moves on from a silent member as a compare-and-set does. A
  transaction's lock declines it as it does `forget`. See docs/guide/transactions.md.
- Fixed, Aonbharr's finding: a node that waits says why once. A node of a cluster not yet founded tries the roster's
  steps and the read of its agreed sequence every retry for as long as it runs, and each try wrote a line: two a
  second, about 32 MB a node in seventeen hours. Now `placement::RosterDriver` says a step's reason once and again
  only when the reason changes, and `placement::ServedGate` does the same for the read; the tries go on as
  before, and `standing()` and `refused()` keep the newest reason. Each of those lines also ended in nothing: a
  change forwarded from outside a slot's set, or a page of its names, named the last member's refusal, and a set
  with no member has none. `agree::Registers::apply()` and `names()` now answer that no node serves the slot yet.
- Fixed, Dagda's finding: a gossiped node record carries no signature and the roster kept the copy with the
  highest stamp, so a member, or a node whose clock once ran ahead, could pin another node's record (its address,
  adverts and failure domain) with a far-future stamp until the owner's wall passed it, and the roster file kept
  it across restarts. Now a gossiped or persisted stamp is held to the wall plus the new
  `membership::RosterLimits::stamp_tolerance` (one minute), and the owner's own record, from its handshake or a
  push on its own connection, replaces a held copy stamped ahead of the wall. A roster file holding such a stamp
  loads clamped. A stale handshake never undoes newer gossip, except from an owner whose clock runs ahead within
  the tolerance, and then only until this node's wall passes the held stamp. A member re-sending forged stamps
  is not stopped; owner-signed records are on the 0.17.0 list. `RosterLimits` grows a field: code building it
  with designated initialisers is unaffected, code that lists every field positionally adds one. No wire
  change. See docs/guide/membership.md.
- Added `agree::FileStore` (TODO/2026-12-24-placement.md, part 0): a durable acceptor store over the file system
  port, a log synced before every keep is answered, a snapshot past `snapshot_after`, read back at start so a
  restarted node votes at once. A cut last record is dropped; a corrupt one with more after it, or a corrupt
  snapshot, leaves it not ready until caught up; a failed write or sync stops it voting. `MemoryStore` gains
  `keep_now`, `held_now`, `restore` and `image` for a store built over it. See docs/guide/founding.md.
- Added, as Manannan asked and Dagda backed: `supervise::ProgramSpec::custody_created`, called once with the node
  id when `--init-custody` has made the node's key custody, and never on `--show-identity` or a start, so a host
  founds its stores (fresh) when the node is new; until now the id already existed at the first start and a host
  could not tell. If it throws, the program exits 1 and keeps the custody. See docs/guide/settings.md.
- Added, the admin kit (docs/guide/admin.md), as its consumers asked: the rest of Tir Admin's error table,
  `Code::internal` (500), `no_majority` (409) and `short_of_majority` (503), and an optional `evidence` object beside
  a refusal's code and message (`error_json`, `Call::refuse`, `Api::refuse`); checks in a handler by the route's
  rules, `Call::has_scope`, `demand_scope` (403) and `demand_step_up` (401 with the route's challenge); HEAD on the
  kit's own GET routes, and on a service's with `RouteOptions::head`; a route's own OpenAPI parameters, request
  body, responses and list item schema, and the service's component schemas (`ApiOptions::schemas`). Changed: the
  manifest answers 404 `not_found`, no-cache, for a service with no plugin, where it answered 200 `{}`; `Call`'s
  constructor takes the service's name. See docs/upgrading.md.
- Noted for a codec of a program's own: `agree::MemoryStore::Codec`'s new member `chain` is an aggregate member, so
  a codec built with designated or positional initialisers under `-Werror=missing-field-initializers` names it
  (`.chain = {}`) or the build stops.
- Added, transactions (docs/guide/transactions.md): how one that did not commit ended, by type. `agree::TxnEnded`
  (`none`, `refused`, `aborted`, `unreached`, `unknown`) in the new field `ended` of `agree::TxnOutcome`, carried into
  `agree::Outcome::ended` by `Registers::transact`. `refused`: as made it can never commit, so beginning it again
  unchanged is pointless. `aborted`: contention, nothing written, begin again. `unreached`: the cluster or this node
  could not carry it through in time, and nothing is known to be wrong with it. `unknown`: set with `unknown`, never
  to be read as nothing written. A hosted system maps the kind to its own answers and no longer parses `why`, which
  is unchanged. Local to the node that began the transaction: nothing of it is sent, and no wire changes. Both
  structs grow by the field, at their end. And who said what: `agree::TxnOutcome` gains `accepted`, `refused` and
  `silent`, the acceptors of the round that decided the transaction's record, told when it committed and when its
  commit is `unknown`, and empty on every other ending; `Transaction::commit` answers them too. `Registers::transact`
  carries them into `agree::Outcome`'s own three lists, which a committed transaction answered empty before. A
  transaction of guards alone has no record: its lists are its checks' taken together (accepted every check asked of
  it, refused any, silent otherwise), so they span the guarded slots' replica sets and are not one round's.
  `TxnOutcome` grows by these three as well, after `ended`.
- Fixed, the fuzz build: `DANNAN_BUILD_FUZZING` under a compiler with libFuzzer instrumented the fuzz binaries alone,
  so the parsers they call carried neither libFuzzer's coverage nor ASan and UBSan: the fuzzer steered by the few lines
  of each target, and a bad read inside a parser went unseen (found by reading, in Epona). Every Dannan target is now
  built with `-fsanitize=fuzzer-no-link,address,undefined` there, and the fuzz binaries link libFuzzer's main;
  `DANNAN_SANITIZE=thread` beside it is refused. The `Fuzz.*` smoke test was never affected. docs/building.md.
- Added, the admin kit: administrators kept by the cluster ([docs/guide/admin.md](docs/guide/admin.md)), so that one added,
  edited or removed on any node is so on all. `admin::UserStore` (`dannan/admin/user_store.h`) is the port they are read
  and changed through: a service gives an adapter over a merged space of its own store, and Dannan stores nothing.
  `admin::ClusterAdministrators` reads and watches it, judges it with the node's own `admin.users` and `admin.tokens`, and
  is what `PasswordSignOn` and `TokenVerifier` read; `admin::AdministratorsRoutes` adds `/api/v1/administrators`, to list, add,
  edit and remove, at `<service>:admin`. A removal is for good and stops every node's setting of that name or token. A
  setting of a name the cluster does not have still signs in on its own node, and every node's list shows it, by an advert
  (`dannan/admin/break_glass.h`). `ClusterAdministrators::seed` fills the space once after a founding. Off unless a root
  builds them: nothing that built before changes.
- Added, the admin kit: a password sign-on for a service's standalone admin page (`dannan/admin/sign_on.h`,
  [docs/guide/admin.md](docs/guide/admin.md)). `admin::PasswordSignOn` adds `POST /session` and `DELETE /session`:
  a username and a password, as `application/json` only, answered with a session token (`dss_` and 32 random bytes,
  of which the node keeps the SHA3-256) that the page sends as its bearer credential, and which the same object
  resolves as the Api's `Verifier`, with `acr` `urn:dannan:acr:password`. Users are configured under `admin.users`
  with the password's Argon2id form (`admin::ConfiguredUsers`, `admin::users_from`); `dannan-admin user <username>` makes
  the entry, reading the password from the terminal or one line of standard input, never an argument. Sessions are
  one node's memory and count on the `TimeSource`; a failed sign-on backs off by address (an IPv6 /64) and by
  username, refused with 429 before any hash; hashing runs on the executor given, bounded and queued, 503 past it.
  A sign-on over a listener without TLS is a WARN, or refused with `SignOnOptions::refuse_plain`. Every bound is a
  field of `admin::SignOnOptions`. `admin::FirstOf` puts several verifiers behind one, a session token going to its
  own verifier alone. A manifest may name the route with the optional `"password": "/session"`.
- Fixed, the client: a dial ended only when the stage it was in was told, so the abort `Client::stop()` gives it,
  or its own bound's (`connect_timeout`), was lost when it came before the dial's first stage had run or while its
  name was being resolved, where a resolver past its cancel answers as if never asked to stop. The dial then went on
  with nothing left to end it: to a peer that takes the connection and never answers, on a clock that never moves,
  `stop()` did not return (a test hung on hosted CI), and with the system's resolver slow a call outlived its
  `connect_timeout` by as long as the resolver took. A dial, and the handshake on a stream the client adopts, now
  ends at once at `stop()` and at its bound, whatever stage it is in; what that stage had pending is told later to a
  dial that has ended, and touches nothing of the client, which may be gone. **Behaviour change:** a dial or an
  adoption that `stop()` ends says "client stopped", where it gave the error of whatever the stop had closed.
  One limit stays, and it is the operating system's: Asio's resolver thread is joined when the io context is
  destroyed, so a process's last teardown can still wait for a `getaddrinfo` that is slow to give up
  (docs/guide/delivery.md).
- Added, API: `net::ClientOptions::resolve`, the name resolver a dial asks, a port: called on the dial's strand with
  the host, the port as text, that strand and a completion (`ClientOptions::Resolved`) to run there once, with an
  error or the endpoints to connect to. Unset, a dial asks Asio's resolver as before. A test's fake keeps a name's
  answer for as long as it likes, which is how the fix above is proven. `ClientOptions` grows by the field.
- Fixed, the node program helper: a node that could not start after `ProgramSpec::prepare` had run (its port
  taken, say) was destroyed with no step run, so what a binary had built in `prepare` on the node's Context
  outlived it (found by reading, in Hearth). New: `ProgramSpec::unprepare`, called once before the node is
  destroyed whenever `prepare` has returned and the hosted root is never called; a binary that makes its store in
  `prepare` drops it there and in an `on_stop` step. `ProgramSpec` grows by the field.
- New, agreement: the store codec's `chain` (`agree::MemoryStore::Codec`), the summary and length a delta leaves,
  worked out without the value (Mimir's ask, with Dagda's; docs/guide/transactions.md, "A delta kept without the
  value"). `AcceptorStore::keep()`'s contract now lets a store keep a delta beside its base on chain's answer and
  make the value when it is first wanted. `MemoryStore` asks chain and still applies: a chain that answers
  otherwise than apply is counted (`chain_faults()`) and said once at WARN, naming the space, which its
  constructor now takes with a logger (both optional). A codec with `chain` and the default summary is refused at
  construction. No durable store keeps on chain alone yet: the guide says what that would give up.
- Changed, the admin kit (unreleased until now): a credential holding `<service>:admin` passes every route of that
  service, whatever scope the route names (Tir Admin's contract, admin-api.md). Before, a route's scope was matched
  exactly, so a person holding only admin was refused the read routes. No other scope includes another, and
  `whoami` still answers the scopes as granted.
- Fixed, relays: a DATA circuit opened before an end's DATA lane to the relay was up carried its bulk on CONTROL
  for as long as it lived, at the relay and at that end, in front of the pings on the CONTROL session (law 1). It
  now moves onto DATA, at each hop, once that lane is up; never back down. New: `reach::PathStats::end_circuits`,
  the circuits a node is an end of and the lane each takes to its relay, so all four carriers can be read.
- Fixed, relays: a DATA circuit asked for while the far end's DATA lane to the relay was down, or both ends' were, was
  not made: the far end's handshake is timed from the offer, and the relay waited for that lane after it. The relay now
  waits for neither lane, and takes one when it lands. The opener, the relay and the far end also each waited up to a connect timeout for a lane, and together outlasted the time the opener
  gave them. An open now has one deadline, the caller's: `reach::Paths::make_path` and `net::ClientOptions::make_path`
  take it as `within`, `relay_open` and `relay_offer` carry what is left of it (wire 4), and no wait inside passes it. A
  wait for a lane takes at most half of what is left, so there is time to go on by CONTROL; punches leave half for the
  relays.
- Fixed, level 0 paths: the client's wait for a path, and the handshake on a punched or relayed stream it adopts,
  were bounded on real timers, though the path maker counted the same deadline on `ClientOptions::time`. Both now
  count on `time`, so one deadline runs on one clock and a stepped clock ends them. So do a dial's own bound
  (`connect_timeout`, counted from the call) and the waits for a peer's reverse dial or its session. `Client::stop()`
  ends every such wait at once, on any clock, one that never moves included.
- Fixed, level 0 paths: a simultaneous open whose connect met the far end just as its attempt's timeout or its window
  ended closed the socket under the connect's answer, and the answer then threw on the dead socket and ended the
  process. The timeout and the window now cancel a connect rather than close it, and a connect that met the far end is
  taken as the connection it is.
- Fixed, level 0 paths: an observation that failed (`reach::observe_from`: its bound ended, the connect or the
  handshake was refused) handed its failure to the caller as an exception the io thread also held, so the caller read
  the failure's text as that thread let the exception go, ordered only by the exception's own count inside the C++
  runtime. A host running its own suite under ThreadSanitizer could see that reported as a data race, now and then;
  nothing behaved wrongly. The failure's text now crosses as a value and the caller throws its own
  `std::runtime_error`, saying what it said before.
- Added, API, tests only: `reach::PunchOptions::connect_answered`, run on the open's strand as a connect answers, with
  the answer acted on after whatever it queued, so a test can end an attempt between the two.
- Changed, API: `reach::observe_from` and `reach::simultaneous_open` take the caller's `contract::TimeSource` after the
  io_context, and a last `BoundTold` that is told the call's bound before it waits. An observation's timeout, and an
  open's window, its attempts' timeouts and its pauses, all count on that time; the observation's real-clock guard is
  gone. `expire()` on the told bound ends the call at once. `reach::Paths::stop()` ends every observation and open
  under way, on any clock.
- Changed: the client's heartbeat and pings, the path maker's remaining waits and the server's accept pause and handshake
  bound count on their owner's `TimeSource` too, so no wait in the client, the path maker or the server is on a real timer.
  Dannan's IoC check now refuses a real timer, a sleep or a real `wait_for` outside the adapters and the root.
  `Server::stop()` ends a handshake's bound and the accept pause on any clock.
- New, API: `net::ServerOptions::accept_pause` (100 ms, as before): how long the listener waits, on `time`, before
  accepting again after an accept failed. `net::ServerOptions::accept_fault`, for tests: asked after each accept
  that succeeded, an error it answers is taken as the accept's own, so the pause can be tested without running a
  process out of descriptors.
- New: `contract::TimeWait::expire()` ends a wait now: its task is posted once, at once, unless the wait is already
  over, and on a clock that is not watched its polling timer is let go.
- New, API: a session's room and a client's route are told. `net::Session::notify` and `net::Client::send_paced` take
  a last `room`: a send refused because the queue is full leaves it waiting, registered under the lock that refused, and
  it is posted to the caller's executor once, true when a write has made room, false when the session closes.
  `net::Client::when_route(peer, lane, executor, told)` posts `told` once, true when a route is there (at once if it is
  now), false at `stop()`; the look and the registration are one step under the client's lock, so no route is missed
  between them, and `drop_route_wait(id)` lets a waiter whose own bound passed go. The path maker waits on these
  rather than retrying every 5 ms of real time: a relay's circuit, and an end's, that its session takes nothing from
  within `finish_wait` ends; a wait for a DATA lane is woken by the lane, bounded on the node's time.
  `reach::PathsConfig::full_hook` and `NodeConfig::relay_full_hook` (tests only) refuse an end's chunks as full.
- Fixed, transactions: with a replica away, `Agreement::txn_sweep()` spent its whole deadline forgetting the cleared names of
  the first slot that had any, since a forget needs every replica, and so never reached the slots after it: a dead owner's
  records there were finished by no sweep until the replica came back (Kvasir's finding). No answer was wrong; a reader that
  met an intent still finished it. A sweep now finishes every slot's records first and forgets names afterwards, each forget
  waiting `AgreementTuning::resolve_wait` at most. **Behaviour change:** `Swept::left` also counts what a sweep that stopped
  had found and not dealt with, and a sweep stopped while forgetting says so in `why`.
- New, JSON: `json::ParseOptions` and a `json::parse` overload taking it. With `refuse_wide_integers` (off by default) a
  parse refuses an integer outside int64 and uint64, which Boost.JSON otherwise makes a double and so loses digits, and
  `why` says at which byte it began (Ilmarinen's `--jq`, which must not differ from gojq silently). Exact integers of any
  size, with a value of Dannan's own, are 0.17.0's. With `max_depth` (32 by default, Boost.JSON's own figure, which the parse
  without options keeps) a reader that needs deeper nesting asks for it; a text nested deeper is refused, and `why` says
  "nesting deeper than" the bound. A value's depth is the stack its destruction takes, so the bound is the reader's to choose
  (the maintainer, 2026-12-30; Ilmarinen's finding).
- New, wire: a node that shares no wire version with a peer says so. Once the peer has proved itself, the accepting node sends
  a proven refusal naming the versions it speaks, then closes; before, it closed without a word, so only one end could log
  why. Both ends warn once for a peer and count every time (`wire_mismatches` in `Node::traffic()`). A dial closed without an
  answer is warned of with this node's own versions, as possibly a node before 0.16.0, and counted in `handshakes_closed`.
  New: `net::WireVersionMismatch` and `net::HandshakeClosed`, both `HandshakeRefused`.
- Fixed, the hybrid clock: a node given key custody after running without it began at the wall, as its new sealed
  counters held no ceiling and the plain `clock/hlc-ceiling` was no longer read, so with the wall behind that ceiling a
  stamp could repeat (Mimir's). The node now starts from the larger of the two, and its first stamp seals it.
  `dannan-custody ceiling` answers the larger and names the file it is in.
- Fixed, the roster watch: a peer silent past `dead_after` and heard again, directly or by gossip, before the node next looked at its
  roster was told to nobody, though a `left` and a `joined` are promised (Ilmarinen's reading). It is now told as `left`, with the
  record last held, then `joined`, with the new one; an advert watcher is told the withdrawal, then the value. **Behaviour change:** a
  watcher sees this pair after a short silence where it saw nothing before, and the two incarnations say whether the peer restarted.
  New: `membership::Membership::arrived()`, the active nodes, each with the number of its arrival.
- Fixed, HTTP: the server served an HTTP/1.1 request with no Host, and one with several or an invalid one, and
  refused a target in absolute form (RFC 9112 3.2 and 3.2.2). Each of the first is now 400 before any route or
  `/health`; an absolute-form target (`http://` or `https://`, no userinfo) is taken, and its authority is the
  request's host whatever Host says. New: `Exchange::host()`, the host the request is for, as sent.
- Fixed, clocks: a clock put right while its peers were silent stayed out of bounds until enough of them answered, as
  each silent member counted with the last offset measured, from when the clock was wrong (Lugh's reading). A clock
  probe's answer is believed for `NodeConfig::clock_sample_lifetime` (`cluster.clock_sample_ms`, a minute) and no
  longer; a peer with none newer counts as not yet probed, and one neither agreed nor active is forgotten. New:
  `Nodes::clock_sample(peer)`, the offset with its age, `age_ms` in `/api/v1/dannan/clock`, and
  `membership::ClockOffsets` takes a time source and the lifetime.

- New, HTTP: URLs that carry their own permission (`dannan/http/signed_url.h`). `http::UrlSigner` signs a `UrlGrant`: a method, a path
  or everything under a prefix, the time it expires, the query's parameters, and one client where wanted. `check(exchange, now)` gives
  back what was granted, or why not: unsigned or unreadable, not matching, or expired. It is HMAC-SHA3-256 under a key of 32 bytes or
  more, with older keys taken beside the current one while it is changed. A key from `Identity::derive_key` makes one node's URL good at
  every node of the cluster. Whoever holds such a URL can use it until it expires, so keep the time short and the query out of logs.
- Fixed, transactions: a transaction could commit at a stamp below one whose name it overwrote, or one guarded by a
  name it changed, where its node's clock was behind, so a snapshot between the two held the later without the
  earlier. Each slot now keeps a stamp floor (`SlotState::stamp_floor`), raised by a resolve and by a guarded commit
  and told to every lock, and a transaction commits above it. `AcceptorStore::keeps_stamp_floor()` (default no) says a
  store keeps it, and `Agreement::stamps_advert` publishes it; a system that lays its own intents asks and raises it
  with `raise_stamp` on `change` and `change_deltas`; a guarded transaction is refused while a replica of its
  first part's set does not. A transfer carries the floor, and fails, naming the node, where a joining node's store
  would lose one in use (docs/guide/transactions.md, docs/upgrading.md).
- New, transactions, a guarantee: a snapshot read at stamp S that raises its slot's floor to S, by an identity change
  of any name of the slot with `raise_stamp` S, orders every later commit in that slot above S, on the fast path
  too and whatever the deciding node's clock. A raise at or below the floor is a silent no-op, and the floor is told as
  it stands (docs/guide/transactions.md).
- New, agreement: a stamped change (`Agreement::change_stamped`, Kvasir's). The change is handed a stamp above its slot's
  stamp floor, taken from the hosted system's clock or just above the floor where the clock is behind it, and its accept
  raises the floor to it; an acceptor refuses a stamp at or below its floor, telling the floor, and the change is made
  again above it. `Outcome::stamp` tells the committed change's. So a change committed after a raise to S is stamped
  above S. A raise orders only changes of its own name: an accept of the change taken by a minority before a raise of
  another name may still commit below it. A repeatable change or deltas ends not committed. It needs every replica to
  publish `stamps_advert()`. Wire: an accept carries a form byte after its floors (a prefix guard, a stamp), and an
  accept answer may tell the floor with a refusal.
- Fixed, guards: a guard on an absent name held though the name had been written, cleared and forgotten since it was
  read, as forgetting a name took its `changed_at` too. Each slot now keeps the highest it has forgotten
  (`SlotState::forget_floor`), beside its stamp floor and under the same advert. An absent name reads as it, and a
  guard on one holds only at exactly that.
- Fixed, fuzz: a smoke's inputs depended on the compiler, as a mutation's two draws were arguments of one call; x86-64 and
  arm64 tried different ones from the same seed. They are drawn in a stated order now.
- Fixed, agreement: a change whose prepare or accept a majority of its replicas refuse as one they cannot read (400
  `invalid_request`) was asked again until its deadline, hiding the reason. It now ends once the attempt's answers are
  in, as a 413 does, with the peer's words. A minority's refusal ends nothing, and a transport fault is still retried.
  `agree::refused_by(refusal)` is the rule, for a caller's own transport to use.
- Fixed, agreement: a change whose accept is larger than this node's sessions ever queue (`session_limits.outbound`, 120 MiB
  by default) was retried until its deadline without its reason. It now ends before any replica is sent it, committed
  nowhere, its reason naming the size and the bound; a transfer looks at its joining nodes too. New:
  `AgreementTuning::max_send_bytes`, `net::largest_outbound()`, and `too_large` in `net::CallOutcome`, `net::Admission`
  and `net::OutboundRefused`.
- Changed: `sched::ClassWaits` serves waiters by class, highest first, then in the order they arrived. A waiter
  that does not fit the figures it shares holds back those behind it, so small work that comes and goes can no
  longer starve a large waiter in its class; one waiting on its own owner's share or its class's ceiling holds back
  nothing. `available()` answers a `ClassWaits::Fit` (`fits`, `reserved`, `wait_shared`, `wait_own`) in place of a
  boolean, `wait()` loses its `changed` condition variable (each waiter sleeps on its own), and `blocked()` and
  `wake_all()` are new: an API and ABI change. The retained-memory ledger's `try_acquire` refuses, and
  `try_acquire_or_notify` keeps its retry, while a waiter ahead holds back; that retry is also called when such a
  waiter leaves. A higher class still goes ahead of a lower one for as long as it waits, bounded only by the lower
  waiter's deadline.
- Fixed: an end of a relayed circuit pays credit in whole batches. Chunks that landed while a credit was being
  written were paid as an odd amount, so where a sender held by its window stopped depended on timing, up to seven
  chunks short of the window. Nothing was lost, and the wire is unchanged.
- Breaking, wire: version 5 alone, so every node of a cluster stops and starts again together (docs/upgrading.md). A
  message type is 64 bits, in a header of 32 bytes (a frame costs 60 bytes, where it cost 56).
- Breaking, API: a hosted system registers its message types by name, `system/message`, and the name gives the 64-bit
  number (`net::message_type(name)`, a constant). `Routes::add(registration, handler)` returns the type and
  `Routes::retire(name)` takes the name; `net::first_user_type` is gone, and nobody chooses a number. Two names on one
  number on a node are refused, the error giving both. `net::WorkStats::unrecognised` counts what arrived of types
  nothing here handles, and only the first 256 such types have timings of their own.
- Breaking, API: a hosted system names its memory owners the same way. `sched::MemoryOwner` is 64 bits,
  `sched::memory_owner(name)` is the owner a name stands for, and `Budget::add_owner(name)` takes the name into use, so
  `RetainedMemoryStats::owner_names` gives it beside the figure. `MemoryOwner::hosted_first` and the ranges kept for Dagda
  and Ilmarinen are gone; `Budget::reserve(work, bytes)` charges `MemoryOwner::hosted`.
- Changed, wire: the first fragment of a message of more than one tells its total (a u64 at the head of its payload,
  counted in the frame), so the reader takes one buffer of that size at once, copies each fragment in and gives it
  back as it arrives, and refuses a total past `max_message_bytes` or one the fragments do not match. A 64 MiB
  message no longer waits for its last fragment and then copies 64 MiB in one turn of the session's strand.
- Added, the admin server kit (`dannan::admin`; docs/guide/admin.md): a Tir service's admin API on
  `dannan::http`, as Tir Admin's contract states it. `admin::Api` adds routes, each with its scope, behind one
  `admin::Verifier`, and before each handler answers the preflight, resolves the bearer credential (401
  `unauthorized`, 503 `unavailable` when the verifier cannot answer), checks the scope (403) and step-up (401
  `step_up_required`, RFC 9470), and runs the route's deadline (503 `timed_out`). Every answer carries `Vary:
  Origin` and the CORS fields for a configured origin (none by default, never Allow-Credentials), and `no-store`
  under `/api/v1/`, `/health` and `/ready`; the core's own errors take the contract's shape through
  `error_body()`. A handler's `admin::Call` reads a bounded JSON body (`read_json`, its own 413), checks
  `If-Match` against `etag_of`, answers or refuses with the error table or `Code::own`, or streams
  `text/event-stream`, ended at the credential's expiry or `admin.stream_total`. A stream route's largest event
  (`event_bytes`) refuses a larger write and its queue (`stream_queue_bytes`, four events) ends the stream when a
  slow client falls past it; any other route's exchange is bounded by its deadline and `admin.transfer` (30 s),
  the body read off the deadline, a body still coming at that bound 408. Each route counts what its bounds ended
  (`Api::counts()`, served at `GET /api/v1/dannan/bounds`), and the OpenAPI document states every route's bounds. Lists (`admin/lists.h`): `ListSpec`, `ListSource`,
  `page()` and `add_list`, with limit (cut to `admin.page_ceiling`, 1000), cursor, sort, `filter[f]` and its
  ranges, and q, which ignores case by Unicode simple case folding. `admin::Common` serves `/health`, `/ready`, the manifest, the console module, whoami, cluster
  and node; `admin::DannanRoutes` a node's members, peers, partition, clock, shares and bounds. The Api serves its own `GET
  /api/v1/openapi.json`, OpenAPI 3.1 made from the routes as added. `admin::TokenVerifier` resolves bearer
  tokens configured on the node (`admin.tokens`: subject, name, the token's SHA3-256 as `sha3_256`, scopes), read through an
  `admin::TokenStore` and again on `reload()`, each digest compared in constant time; the new tool
  `dannan-admin token` (dannan-tools) makes one and prints its config line. A token is for programs, never
  typed into a page. Added on the way: `http::StaticSite::answer(exchange, path, extra)`, whose fields replace
  same-named ones on every answer, and `Node::votes()`, for the members route.
- Fixed, agreement: a value fetched in pieces loaded the whole value from the store once per piece, so an n-piece
  fetch copied it n times (64 MiB: 4 GiB; 256 MiB: 64 GiB), and a large accept whose round was cut could not finish
  its retry's fetch before its deadline. `AcceptorStore::value` takes the piece asked for (`offset`, `length`) and
  may answer just that range, any part holding it, or the whole; `Fetched` gains `offset`, `total` and `summary`.
  What a store answers beyond the piece is kept for that fetch's next pieces, let go at its last piece, after
  `AgreementTuning::fetch_keep` (1 s) idle, or as the space closes, and never past `fetch_keep_bytes` per space
  (default `max_value`); past it, the next piece asks the store again. Each piece carries the summary of the
  version it is from, as a trailing field of the fetch's answer written only when the fetch asks for it; a
  fetcher asks only of a node that publishes `Agreement::summaries_advert(space)`, and starts again from the
  first piece when a summary changes mid-fetch (a merge write outside agreement), never joining two versions.
  The fetch begun again asks its holder, in a trailing field after the summaries flag, to load the value once,
  whole, and keep it for the rest of the fetch past `fetch_keep_bytes`, charging what is past it to the node's
  retained-memory ledger (new owner `sched::MemoryOwner::fetch_kept`) before the load: a wait for room ends at the
  fetch's deadline, a value the ledger could never hold is refused at once, both saying so, and the fetch's
  reason names the last refusal. So a store written between every piece commits at the fetch's second beginning.
  Changed, ABI: `Agreement`'s constructor takes the ledger as a trailing optional parameter.
  `MemoryStore` answers the range. Changed, API: the `value` override takes the two new parameters; the
  default still loads the name and answers the whole value. `agree::max_value` moved to `caspaxos.h`.
- Added, `encoding::fold_case` (`dannan/encoding/case_fold.h`): Unicode 17.0.0 simple case folding (statuses C
  and S) of a code point or a UTF-8 string, ill-formed bytes passed through. Its table is made at build time
  by `tools/case_fold_table.cpp` from Unicode's `CaseFolding.txt`, vendored in `third_party/unicode` under the
  Unicode License V3.
- Added, guarded changes (docs/guide/transactions.md): `agree::Guard {name, changed_at}`, taken by new
  overloads of `Agreement::change`, `Registers::change` and `Registers::transact`, and by `TxnPart::guards` (any
  part, whether or not it writes: checked in the commit round where only the first has them, else in a round
  before it; a transaction of guards alone writes nothing). The change commits only if every guard's name was last altered
  at its `changed_at`, and is linearized before any change of a guard name that does not refuse it. Guards are
  promised at the prepare and checked at the accept, trailing fields of `Prepare`, `Accept` and the prepare's
  answer written only when present, so an unguarded message is 0.15.0's bytes; nothing of a guard is kept. A
  failure is told `guard_failed`, with the guards' values and `changed_at` read strictly; a guard locked by a
  live transaction fails at once, told `guard_held`; a decided holder is finished, and one past its lifetime
  aborted through the facade, before the guard is judged. An intent says which version it was laid over
  (`Intent::base`, the intent's format 2), so one that is aborted fails no guard on that version, and of two transactions
  that guard each other's writes one commits. A
  failing guard aborts a transaction. No fast path and no reservation for a guarded change. A node publishes
  `Agreement::guards_advert(space)` while serving a space, and a guarded call is refused before any prepare,
  and again before the accept, unless every replica of the set publishes it.
- Added, the prefix guard (Lir's ask; docs/guide/transactions.md): `agree::PrefixGuard {prefix, revision}`, taken by new overloads
  of `Agreement::change` and `Registers::change`, alone or with named guards. The change commits only if nothing under the prefix in its
  slot was written, cleared or created since `read_prefix()` gave the revision, a digest of every name under it and its version,
  made by the port `crypto::Hash` (the last argument of `Agreement`'s constructor). Each acceptor gives its revision with the
  promise; where they differ the prefix's names are paged (`agree_prefix`, message 38, answered by 124) and the majority's
  revision worked out; each checks again at the accept. A refusal tells `prefix_failed` and the revision held now. `Registers`
  takes a separator byte, its constructor's last argument, and places a name by the part before the first one, so every name under a prefix
  that holds it is in one slot; any other prefix is refused. `Registers::misplaced()` tells the names kept in another slot than the
  facade places them in, and no prefix is guarded by until a whole pass has found none. `AcceptorStore::load_prefix()` has a default. Refused unless every replica of the set publishes
  `Agreement::prefix_advert(space)`; an unguarded message's bytes do not change.
- Fixed, agreement: every finished call (a change, read, transfer, forget or catch-up) was kept, with its change function and its
  caller's, until its deadline, as the deadline's timer, which cannot be cancelled, owned it, from 0.9.0 to 0.15.0: about 10 KB a call, so a node making
  1000 calls a second under a 30-second deadline held some 300 MB for nothing, and a million names written under a long deadline ran
  out of memory (`std::bad_alloc` under a 9 GB cap, at about 10 KB a name). The timer now holds a call only until it finishes. A sweep (`txn_sweep()`) was kept the same way, with its resolver
  and the names of the slot in hand; and a fetch begun again that waited for retained memory kept its answer, and what that holds,
  until the fetch's deadline after room was made. Neither does now. A call nothing else answers is still told at its deadline.
- Added, agreement: `AcceptorStore::load_page(slot, prefix, after, limit, done)`, a page of a slot's names in name order. A names
  page (recovery, repair, `Registers::names()` and `misplaced()`) and a prefix page (`read_prefix()`) read the store through it, a
  store page at a time, going on past names the page leaves out; each read the whole slot or prefix per page before, so going
  through a slot of n names read about n * n / limit states. The default sorts and cuts `load_prefix()`; `MemoryStore` walks the
  page alone.
- Added, the applied window's release and grouped encoding (Mimir's ask B): `AppliedWindow::release(issuer,
  open)` keeps a rising watermark per issuer (`OperationIssuer`, an id's node and epoch; `OperationId::issuer()`
  and `counter()`) and drops that issuer's ids below it, leaving no span; a note of one is `Noted::released`,
  never taken as new. `retire(issuer)` and `retire_departed(roster)` drop a departed node's groups, its held ids
  into the spans, so a late retry is `too_old`; a restarted node's empty old groups go by themselves, so a window
  holds at most one empty group per node. `note_all(batch, now)` notes a batch all or none. Format 3
  (`AppliedWindowBounds::encoding = WindowEncoding::v3`) groups ids by issuer, 16 bytes and the reply an id
  against format 2's 48; `v2` stays the default and is 0.15.0's bytes. decode() reads 1, 2 and 3, names the
  format of a later build's window, and takes at most `AppliedWindowBounds::decode_count` ids. The done
  guarantee, stated on `Agreement::change()` and `transact()`: once done is posted, no accept of the change
  reaches a majority after a later change of the name by the same node has committed, a strict read included,
  across restarts and on the fast path; `change_deltas()` is the exception. See docs/upgrading.md for turning v3
  on.
- Added, a transaction's function and its facade's lifetime (Mimir's ask C): `Registers::transact()` runs `fn` at
  most once, and never after done is posted or the facade is destroyed, so `fn` may hold what the facade's owner
  owns. A transaction whose facade is destroyed before `fn` runs ends not committed, saying so, every name keeping
  its value; ~Registers waits for an `fn` running. Registers now declares its copy and move: a copy is a facade
  of its own, whose transactions end with it. `Agreement::transact()` states the first half: `fn` at most once,
  never after done.
- Added, a transaction's resolution in its notices (Mimir's ask): a `Notice` of a commit that resolves a
  transaction's intents carries `resolved_txn` and `resolved_count`, the names that commit resolved for it. A
  lock's notice and a plain change's carry neither. The notice advert is now 2; a node advertising 1 (0.15) is sent
  notices without the fields.
- Fixed, a value adopted unseen was never told: a commit that chose an accept too few acceptors held to be known
  committed, a strict read's or a retry committing its own earlier accept, sent no notice. It now tells every
  subscriber as a repair (`previous` empty, `repair` set), so a receiver applies it if newer, a 0.15 one included.
  A commit cannot tell an accept that reached a majority from one that did not when its quorum met one copy, so
  such a value may be told once more, as a repair a receiver that holds it ignores.
- Added, `agree::Registers` takes a caller's slot function, `Registers::SlotFn`, its constructor's last
  argument, defaulting to `slot_of`: change, read, forget, apply and transact place every name by it, and a slot
  it answers past the table refuses the call. `ForwardMessage` carries the slot the sender chose, and the member
  makes the forwarded operation there.
- Added, `agree::Registers::names(slot, after, limit, deadline, executor, done)`: a strict page of a slot's
  names in byte order, every name committed with a value and no other, answered as an `agree::NamesPage`
  (`listed`, `names`, `more`, `last` as the next cursor, `answered`, `why`, `serving`). Every replica of the set
  is paged at once and the pages merged; a name they do not agree on (held by too few, locked by a transaction,
  cleared on some) is decided by a strict read, which finishes what it can. A transaction's record is never
  listed. From a node outside the slot's set a member is asked for the page, and the next one when it goes silent or
  refuses, since a page changes nothing: new core messages `agree_list` (type 37) and `agree_list_reply` (123).
- Fixed, a retiring session could close "Broken pipe" rather than "retired": a progress report queued at a tick
  while the reply to the far end's last call was being written followed that reply, and met the far end's close. A
  report is now told as of its writing: the outbound queue drops the session's own report when every request it
  names has been answered or cancelled by its turn (`OutboundQueue::push_report`, `reports_dropped`). A caller's
  own call_progress notification is sent as given.
- Changed, HTTP server: an exchange has two idle bounds. `http::RouteOptions::idle` is now the wire bound: it
  runs only while a read or a write is pending, and every read_some and write_some that moves bytes is progress,
  so a client taking one large piece slowly is not cut off part way. The new `handler_idle` bounds an exchange
  held with nothing pending (a handler that has not answered, a stream with nothing to say); unset it is
  `idle`, so a route that sets only `idle` keeps the stall protection it had, and 0 turns it off. An event
  stream sets `handler_idle` to 0 and lasts until it ends or its deadline. Changed, ABI: `RouteOptions` gains
  `handler_idle`. See docs/upgrading.md.
- Added, HTTP server: `http::Exchange::set_idle(ms)` sets one exchange's wire bound from then on, in place of its
  route's, for a bound changed while the node runs, which a route, fixed when it is added, cannot follow. Where the
  route left `handler_idle` unset the handler bound follows it; one the route set stays. The next exchange on the
  connection has its route's bounds.
- Changed, HTTP server: a route's `total` passing with nothing answered and the body still coming is the client's
  slowness, answered 408 ("the body did not come in time") before the connection closes; anything else at the
  total (an answer still being written, a handler holding a body it has read) closes it, as before. The new
  `RouteOptions::total_passed(bool)` is told which, true for the 408. Changed, ABI: `RouteOptions` gains
  `total_passed`.
- Added, agreement: register forwarding. `agree::Registers::apply(op, deadline, ...)` takes an
  `agree::RegisterOp` (`set`, `clear`, `compare_and_set` with absent as an expected value, `forget`) and, from a
  node outside the slot's set, forwards it to a member, which makes it as its own call and answers the whole
  Outcome; inside the set it runs here. A member that refuses (no such space, not permitted, another table, a
  0.15 node's 501) is passed for the next. One that goes silent is passed only for a compare-and-set, which made
  twice declines with the standing value; a set, a clear or a forget is answered `unknown`, as a member's own
  silent round is, and no other member is asked, so a caller that must retry safely uses compare-and-set.
  `change`, `read` and `forget` still answer `serving` outside the set: a function does not cross the wire.
  New core messages `agree_forward` (type 35) and `agree_forward_reply` (121), on the control lane. Changed, ABI:
  `agree::Unanswered` gains `refused`, a refusal told apart from silence. See docs/upgrading.md.
- Added, agreement: a transaction from a node outside its parts' sets, which need share no node. `transact` runs as
  before where it is called, and each step of it in a set without this node (the read, the lock, the guards' check, the
  commit, the resolving) is made by a member of that set. `TxnOutcome::forwarded` tells, as `agree::ForwardedStep`, which
  member answered each step and which were passed over. A lock whose member goes silent is not asked of another, as it
  may be laid late: the transaction ends not committed. A commit is asked of the next, and is `unknown` when none
  can say how it ended. `Outcome::forwarded` tells the same of one change. New core messages `agree_step` (type 36) and
  `agree_step_reply` (122), on the control lane. Changed, ABI: both outcomes gain `forwarded`. See docs/upgrading.md.
- Added, agreement: founding without a founder (`agree::Founding`, `Context::founding()`). Nodes started with no
  `agreement_genesis` run unfounded, and any one of them founds the cluster while it runs: `found(set, deadline, ...)`
  asks every active node and chooses one record (slot count, genesis set, founder, a fresh id), which every node keeps
  under `agreement/genesis`, advertises, and fetches and adopts when it was down or joins later. Two acts at once leave
  one record; a node that does not answer holds the act back and is named in a warn and in `status()`. Two clusters that
  each founded refuse each other at the handshake, warn once naming both records, and list the other in `status()`. A
  node with `agreement_genesis` set works as before. New message types 31 to 33 (`found_prepare`, `found_accept`,
  `found_fetch`) and replies 118 to 120. Changed, ABI: `Context` gains `founding()`; `agree::Agreement` takes a trailing
  `Unknown` hook, returns `table()` by value and gains `adopt(set, fingerprint)` and `fingerprint()`;
  `net::TransportHooks` gains `admit`. See docs/upgrading.md.
- Added, listeners: two certificates on one port. `listen::CertificatePaths` gains `classical_chain` and `classical_key`,
  given together beside a post-quantum (ML-DSA or SLH-DSA) pair; OpenSSL serves each handshake the one the client's
  signature algorithms allow. The classical key must be ECDSA. A client served it comes in under the Relaxation
  `ClassicalTls::certificate`, with a WARN per handshake, and is counted in `ListenerCounters::classical_certificates`;
  `refuse` turns away those clients only, and the rest are served. A reload reads, checks and swaps both pairs together,
  or keeps everything. A node program sets them as `<name>.tls.classical_certificate` and `<name>.tls.classical_key`,
  refused one without the other or without `<name>.tls.certificate`.
- Docs: a groups list relaxed to a classical group keeps the hybrid in a tuple of its own,
  `X25519MLKEM768/X25519:P-256`. In one `:` tuple OpenSSL 3.5 takes whichever group the caller sent a key share for,
  so a caller able to do the hybrid could get X25519. Dannan's own lists are the hybrid alone; the test fixture's mixed
  list was the one such list, and it is mended (`crypto::TlsAlgorithms::groups`, docs/guide/nodes.md).
- Changed, HTTP server: a request head may be 64 KiB with 256 fields by default (`ServerOptions::header_bytes` and
  `header_count`), where it was 16 KiB and 100. nginx and Cloudflare take 32 KiB and AWS's load balancers 64 KiB, so a
  head they pass is no longer refused with 431 behind them. A server that wants the old bounds sets them.

- Fixed, membership: a membership pass exchanged with one peer at a time, so a peer that did not answer held back every
  peer after it for its whole exchange budget (30 s), and a pass over a roster with a few silent peers took minutes. A pass
  now runs up to `cluster.exchange_parallel` exchanges at once (`NodeConfig::exchange_parallel`, default 32; 1 is one peer
  at a time, 0 is refused), and a stop waits for those in flight. Changed, ABI: `NodeConfig` gains the field.

- Fixed, membership: a node heard of only through gossip was counted as heard when the gossip came, not when it last spoke
  for itself, so a peer dead for hours stayed active as long as others repeated its record. Gossip now counts it from its
  record's stamp, never later than now, as a reload already did, and persists that stamp as its last-heard time.

- Fixed, agreement: an acceptor whose own work on a request (decoding a large value, a slow durable keep) outlasted the
  round looked silent to the caller once the last byte had gone, so the attempt was abandoned and the value sent again;
  under TSan a 64 MiB change took four attempts. A session now tells the far end, every `cluster.answer_progress_ms`
  (`SessionLimits::answer_progress`, default 100 ms; 0: never, as a 0.15 node), which of its requests moved since it was
  last told, in a new core control message `call_progress` (type 34, request id 0); the caller counts each as progress on
  that call. A 0.15 node ignores it and is cut at the round as before, so it needs no wire version of
  its own. A session sends at most one report per interval, of 8 bytes for each request that moved, and none when nothing did;
  a full outbound queue drops it. A request moves when
  its handler notes a step (`net::Progress`, from `Answer::progress()`) or, once answered, while the session writes;
  never from a timer, so a blocked handler, a deadlocked store or a lost continuation is cut at its caller's round. An
  acceptor notes a request decoded and loaded, and its store the parts of a keep (`AcceptorStore::keep`'s new overload). A
  prepare's round now bounds an acceptor's silence too, as an accept's does. A member making a forwarded operation tells
  its forwarder of what its own calls move, so a large forwarded compare-and-set is not cut at 250 ms.
  Changed, ABI: `SessionLimits`, `SessionOptions` and `net::TransportHooks` gain `answer_progress`; `CallWatch` and
  `Session::call` gain `moving`, and `agree::Agreement::Call` takes a `net::Progress` after its silence.

- Added: `net::Answer::arrived()`, when a request reached this node: the reading of its first fragment's header, on the
  node's own clock, before any wait for memory, for its other fragments or for a worker. A handler that counted its
  caller's deadline from its own start missed those waits. It narrows an overrun and does not close it: a write that must
  not land after its caller has given up needs a check of its own (a generation or a ballot). Nothing changes on the wire.
  Changed, ABI: `net::Frame` and `net::WireFragment` gain `arrived`, their last member; `net::Answer::to()` takes the time
  as an optional second argument. The simulator gives each node's requests their arrival on that node's clock.

- Fixed, agreement: a value that took longer than an attempt's round to cross a link was abandoned at each round and sent
  again whole, so a large change committed late or not within its deadline, every link moving the whole time. A round now
  bounds an acceptor's silence, not a transfer: accepts and fetches wait for what is left of the deadline, and a peer
  counts as silent once nothing has moved for a round, through the client's no-progress watch. Changed, ABI:
  `agree::Agreement::Call` takes `silence` after `deadline`; a caller that builds its own Agreement passes it on, or
  treats it as a bound on time without the answer.

- Fixed, agreement: a node recovering with its state lost could never finish when the slot had a move left pending to a set
  without it (a second move whose mover was lost, the node left out of the first): every replica's record held that move,
  and the recovery found no record to catch up under. The names answer now carries the set a pending move leaves, after
  its other fields and only with such a move, so other answers keep their bytes and a rolling upgrade is unaffected; the
  recovery catches up under that set and the move is finished on the way.

- Fixed, scheduler: a request larger than its queue could ever hold was refused as "try later" for ever, and logged
  nothing; a change of more than 16 MiB never committed, since an accept queues as control work. It is now refused for
  good, 413 `too_large`, with a WARN naming the setting and its bound, and counted in `WorkStats::too_large`. Changed,
  `net::ServerLimits`: each queue now holds the largest message its class carries. Control and DATA queue 256 MiB (were
  16 MiB and 64 MiB) and fast control 32 MiB (was 1 MiB), at least a whole roster. The queues are shares of the node's
  one retained-memory ledger (768 MiB), which every queued request leases from, so this raises no memory the node holds
  (docs/running.md). A node refuses at startup a queue set below `session_limits.max_message_bytes` (fast control below
  `roster_limits.max_bytes`; the ordered queue less its control share too, unless the share is 100), naming the setting.

- Fixed, agreement: a change whose accept its replicas refuse as larger than they will ever queue (413 too_large) ended
  only at its deadline, as a bare "not committed", after retrying all the while. It now ends once the attempt's answers
  are in and the refusals leave no majority, with "refused for good by too many replicas to commit:" and the peer's
  reason, which names the setting and its bound. Refused everywhere, it is not unknown. One refusal of three still
  commits on the other two. Breaking, `agree::Agreement::Call`: its `done` takes `agree::Unanswered{why, standing}`
  where it took a string. `Unanswered` is made from a string, so a caller that passes a reason compiles unchanged;
  a caller's own transport sets `standing` for a refusal that asking again cannot change.
- Added, test seam: `net::CallFault::answer(reply)` ends a call at once with that reply, as if the peer had sent it, and
  nothing goes on the wire (`NodeConfig::call_fault`). A test can hand a node an answer no live peer would give, such
  as a refusal past a bound the startup check keeps out of reach. `CallFault` gains the `reply` member.

- Added: `http::Exchange::serve(Representation, ServeOptions)` ([http/representation.h](dannan/http/representation.h))
  answers a GET or a HEAD with a resource's bytes from an `http::BodySource`: the head with the length, the type, the
  ETag and Last-Modified, then one piece at a time, each read once the last is written, so a slow client holds one
  piece. A HEAD reads nothing. The first piece is read before the head goes, so a source that fails at once is answered: 503
  when it is unavailable, or late by `read_deadline`, with `retry_after` as Retry-After, and 500 for any other fault. A
  fault after that closes the connection, so a client sees a short body and never a wrong one. Each is logged WARN.
  `ServeOptions::always` puts fields such as CORS and Vary on every answer, refusals included; a field that frames the message
  or describes its body is refused when the `http::AnswerFields` is made.
  `http::FileSource` is a source over an open `storage::File`, read on an executor whose threads may block.
  `http::StaticSite` answers through it, and `StaticSiteOptions::blocking` names that executor. A streamed file whose first
  read fails now answers 500, or 503 when it is busy, where it closed the connection.
- Added: preconditions, evaluated in full (RFC 9110 13, [http/conditional.h](dannan/http/conditional.h)). `http::evaluate()` takes a
  request, the resource's validators (none when it does not exist) and the time, and says whether to proceed, or answer 304
  or 412, in the RFC's order over If-Match, If-Unmodified-Since, If-None-Match and If-Modified-Since. `Exchange::serve()` evaluates
  them before it reads anything, when its status is 200: a 304 has the ETag and the representation's headers, with Last-Modified only
  when there is no ETag, and a 412 its Vary. `http::StaticSite` answers through it, so lists of tags, weak tags and If-Match count there too.
- Added: `http::http_date()` and `http::parse_http_date()`, which reads all three forms RFC 9110 names. A year of two digits is judged
  against the time of day, so `http::ServerOptions` gains `wall`, a `contract::WallClock`; without one such a date is ignored.
- Added: ranges (RFC 9110 14, [http/range.h](dannan/http/range.h)). `Exchange::serve()`, and so `http::StaticSite`, answers a GET's
  Range with 206 and the bytes asked for alone: one range by itself, several as `multipart/byteranges` in the order asked, those that overlap or
  touch joined; 416 with the length when none can be satisfied. If-Range is judged first. Nothing outside the ranges is read.
  `ServeOptions::most_ranges` (64; 0 for no ranges) bounds what one request may ask, and a request for more bytes than there are
  is answered whole. Several ranges need `ServerOptions::entropy`, from which each answer's boundary is drawn; without it, or for a
  representation with a Content-Encoding, they are answered whole, and a single range still with 206. `http::parse_ranges()` is the parser.
- Added: answers sent as gzip to who accepts it (RFC 9110 12.5.3, [http/compression.h](dannan/http/compression.h)). `ServeOptions::compress` and
  `StaticSiteOptions::compress`, an `http::Compression`, name the media types; none is named by default, and nothing is compressed. A 200 of a type
  named, of 1 KiB to 1 MiB (both settings) and not encoded already is then sent as the request's Accept-Encoding likes best, with Accept-Encoding in its
  Vary whichever form goes. The gzip form has a tag of its own (`"v1"` is `"v1-gzip-1.3.1-6"`), and preconditions and ranges are of the form sent.
  It is made whole before the head goes, so a source's fault is still answered; a site caches a small file's. Do not name the type of an answer that
  holds a secret beside what a client sent: its length tells the secret (BREACH). `http::choose_encoding()` is the negotiation by itself, and
  `encoding::zlib_library_version()` zlib's version.
- Added: for a method other than GET and HEAD, `http::evaluate()` takes the tag of a resource's gzip form for the resource's own, so a client that
  read that form may send its tag in If-Match with a PUT. Only Dannan's own ending is taken off, and the rest must be the current tag.
- Mended: `http::Exchange::begin()` with no length sends no Transfer-Encoding to a HEAD, and so no last chunk where no body belongs.
- Added: `http::CacheControl`, `http::add_vary()` and `http::set_age()` ([http/caching.h](dannan/http/caching.h)), which write those fields.
- Mended: a 204 or a 304 is sent with no Content-Length, where a GET's said 0, and a body given to either is not sent, where the answer
  failed (RFC 9110 8.6).
- Breaking, `http::StaticSite(options, files)`: the site reads through the `storage::FileSystem` its root hands it
  (each root passes its `PosixFileSystem`), as each request asks, where it loaded every file into memory once. No bound
  of its own limits a site: `max_files` and `max_bytes` default to no limit. A file of at most `cache_file_bytes` (1 MiB)
  is read whole and kept in a cache of `cache_bytes` (64 MiB, the least recently served dropped first); a larger one is
  streamed `piece_bytes` (256 KiB) at a time and never held whole. Each request stats its file, and the ETag is made from
  the path, the size and the modification time, so a file rewritten in place is served new at once. `reload()` lists the
  root again, keeping the old listing if it fails. A link to a file is served; a link to a directory is not followed.
  A small file's failed read is 500 and cached nothing; a large file's read that fails part way ends that answer, and the
  server closes the connection with its WARN. Users: Lir, Louhi, Kvasir and Mimir.
- Added: `storage::Entry::modified_ns`, a file's modification time to the nanosecond (as fine as its device keeps it),
  from `list()` and `stat()`. `FaultingFileSystem` gains `reading_files` and `Fault::from_offset`: a read of an open file
  that reaches past the offset fails, as a disk failing part way through a file does. `every_operation` leaves it out.
- Added: `supervise::run_io(io, escape)`, for every io thread. An exception escaping a completion handler still ends the
  process, but is first logged at ERROR with its type and what() and flushed; a logger that throws leaves the line to
  `Escape::last_resort`. The logger, flush, last resort and terminate are the root's, with no default. The node-program
  helper, `dannan-node` and `dannan-bench` run their io threads through it; before, such an exit said nothing.

- Fixed, `http::Server`: a handler that threw as it started ended the node, the throw reaching the io thread (Ilmarinen,
  2026-12-13). Every handler and fallback call now runs under a guard. A throw before the answer has begun is answered
  500 and the connection closed after it; one after the answer began and before it ended aborts that connection; one
  after a whole answer leaves the answer standing. Each is logged at ERROR with the method, the decoded path and what was
  thrown (its type, and what() for a `std::exception`), never the query or a field, and counted in the new
  `Server::handler_throws()`; the server serves on. A throw from a later callback (a body read, a write's `ready`) is
  not caught here and still reaches `supervise::run_io`.
- Added: `contract::describe_current_exception()`, the type and what() of the exception being handled, for a log line;
  `run_io` and the HTTP server's guard both use it.

- Added, `dannan-ca issue-listener`: a certificate for a service's TLS port, signed by the cluster's CA (ML-DSA-65 key,
  serverAuth, the `--dns` and `--ip` names as its subjectAltName, no node named, not a CA). It writes `cert.pem` and a new
  `key.pem` (0600) to `--out`, or keeps the key given with `--key`. The port `crypto::Certificates` gains `issue_listener`.
  A listener certificate is revoked by `dannan-ca revoke --serial N` without `--node`: a revocation of node zero, which
  `Revocation::covers(cert, issuing_ca)` matches only against a no-node, non-CA certificate of that serial issued by that CA
  (`covers(cert)` never matches one). `RevocationStore::revoked` uses it.

- Added, listeners: `listen::ClientTls::revoked`, a check asked of the server's certificate once its chain is trusted. A
  revoked server is refused ("the server's certificate (serial N) is revoked"), and so is a check that throws, with its
  reason. Empty by default. `RevocationStore` gains `Absent::refused`, so a tool can read a revocations file it was named
  strictly: absent is unreadable.

- Changed, identity: node zero is no node's id. Issuing a node certificate naming it, loading one, and a handshake
  presenting one are each refused ("the certificate names node zero, which is no node"), and so is a revocation of node zero
  with serial 0, by the port and by the classical `CertificateAuthority`.

- Changed, reachability: a node learns its external address from its peers. With `cluster.external_ip.enabled`, it dials its
  direct public peers (at most `cluster.paths.observers` of them) and takes the address a majority saw the dial come from.
  Peers that disagree give no address, and the status says so (`peers_disagree`). The lookup service, a classical relaxation
  that WARNs at each call, runs only when no capable peer is known once `cluster.external_ip.peer_wait_ms` (10000) has passed
  since start. `ExternalIpStatus` gains `source` (`peers` or `lookup`), `peers_asked`, `peers_answered` and `lookups`;
  `advertised_source` can be `peers` or `upnp+peers`. The log line says `source=lookup` where it wrongly said `source=aws`.

- Added, test fixtures: a simulated network holds and releases messages by type
  (`SimNetwork::hold`, `held`, `release`, `drop`, `end` in `dannan/test/fixtures/sim/nodes.h`). A
  `HoldRule` names a message type, the request or answer leg, and optionally the sending and receiving
  node. Kept messages go on in the order sent, 1 ms after `release`, unless a block cuts their link by
  then. A test can hold an accept's answers, or a prepare, while other messages pass, with no random
  choice; seeds set no hold and replay as before.

- Added, test fixtures: `SteppedTime::await_watchers(n, within)` and `await_reads(n, within)` wait, with a real-time deadline,
  until another thread has watched the stepped clock, or read it, that many times, and say whether it did. A test steps the
  clock once a component is waiting on it, with no sleep and no wrapper of its own (Mimir's ask).

- Fixed, a peer session writes nothing after its own retirement notice. `notify` once the notice is queued gives
  `sent(false)` and logs why at debug; `cancel` and `promote` of a call already answered write no `cancel_transfer`
  or `promote_foreground`. A finished retirement now shuts only its send side and closes on the peer's own close,
  so a write the peer made before reading this end's last word meets an open reader rather than "Broken pipe".
  The wait has a deadline, `cluster.retire_linger_ms` (default `cluster.dead_after_ms`; 0 closes outright as
  before), past which the session closes "retired" and counts `TransportTraffic::retire_lingers_cut`, reported by `Node::traffic()`. The wire is
  unchanged: a 0.15 end, which closes outright, retires cleanly against a lingering one in either order.

- Fixed, the retained-memory ledger refuses at once what a class could never hold. A loader or speculative request above
  its class's budget, though below the node's memory, was queued as if room might come: a wait ran to its deadline, or
  for ever without one, and `try_acquire_or_notify` kept a retry that could not succeed. A waiter that a raised floor
  leaves no room for is now refused then.
- Fixed, `RetainedMemoryLedger::try_acquire()` and `Budget::reserve()` for loader and speculative work have what may be
  shed for them shed first, as a wait does. They were refused beside a pool of idle buffers that nobody was using.
  The holder's give-back runs on the caller's thread, so a caller that holds a lock of its own uses the new
  `RetainedMemoryLedger::try_acquire_under_lock()`, which has only a buffer pool's idle memory given back.
- Added: a refused request says why. `sched::MemoryRefusal` (`never_fits`, `full`, `deadline`, `cancelled`, `stopped`)
  comes through a last, optional parameter of the ledger's `acquire()` and `try_acquire()` and of `Budget`'s `acquire()`
  and `reserve()`. `RetainedMemoryStats` gains `never_fit_refusals`, `deadline_waits` and `stopped_waits`;
  `cancelled_waits` counts cancelled waits only, where it counted all three ends. `ClassWaits::Outcome::gave_up` is now
  `stopped`, `cancelled` and `deadline`, with `never_fits` beside them. See docs/upgrading.md.

# Current release

## 0.15.0: crypto behind ports, post-quantum by default

- Breaking: nodes speak wire version 3 alone, so every node of a cluster stops and restarts on
  0.15.0 together: one left on 0.14 or earlier is refused, and refuses (docs/upgrading.md). Session keys come from
  X25519MLKEM768 and HKDF-SHA384. A node proves itself by an ML-DSA-65 certificate or the cluster key
  (HMAC-SHA384), both in the one version. Frames are sealed with AES-256-GCM as before.
- Fixed, data loss: moving a slot lost the value of every name holding a byte of 0x80 or more, where `char` is
  signed: x86-64 Linux, and Macs of either kind. arm64 Linux is not affected. In every release from 0.9.0 to
  0.14.2. Transaction records have such names, as do names in UTF-8 beyond ASCII, hashes and binary keys.
  - Which node counts: the one that carries the names, which is the one that asked for the move
    (`Registers::found_on()`, `Agreement::transfer()`) or any whose own call on the slot met the move
    unfinished and finished it. One such node in a cluster of arm64 ones is enough.
  - In those releases nothing in Dannan starts a move by itself: only a program's call to one of those two does.
    A cluster whose programs make neither call has lost nothing to this.
  - A lost name reads as one never written. It can be neither told apart for certain nor read back through
    Dannan: the move replaces the value on the old set's nodes as well. Restore it from a backup, or from the
    program's own records. If a loss is suspected, keep the store of any node that was down or cut off during
    the move, and do not wipe it: it may still hold the value.
  - Until every node that runs the agreement has this fix, or is arm64 Linux, move no slots from any node.
    Where one must be moved, take a backup first.
- Breaking: `Node(io, ports, config)` takes a `dannan::Ports` (`dannan/ports.h`), which the root builds
  and keeps alive past the node: the steady clock, the wall clock, the environment, the files, the log
  and the `crypto::Suite`. `NodeConfig::time`, `wall` and `log` are gone.
  In a simulated cluster a `SimNodes::configure` hook reads its node's clocks from `SimNodes::clock(i)`.
  `run_node_program(argc, argv, suite, spec, host)` takes the Suite and makes the other ports itself.
  `crypto::openssl::StandardSuite` is the stack's: ML-DSA-65, X25519MLKEM768, AES-256-GCM, HKDF, HMAC
  and SHA-384, Argon2id. README.md has a whole root.
- Breaking: no component has a clock of its own. `contract::steady_time_source()` and
  `system_wall_clock()` are gone, with every default argument and option that named them. A root makes
  one `contract::SteadyTimeSource` and one `contract::SystemWallClock` and hands them on; they outlive
  what they are handed to. A null clock is `std::invalid_argument`, naming it.
  - A required option, null until set: `time` in `http::ServerOptions`, `net::ClientOptions`,
    `net::ServerOptions`, `net::SessionOptions`, `dns::ResolverOptions`, `net::Fanout::Hooks`,
    `supervise::SupervisorOptions`, `supervise::SubsystemContext` and
    `supervise::StartupWatch::Options`; `wall` in `net::Credentials`.
  - An argument without its default, in the same place: `agree::Agreement`, `agree::Registers`,
    `listen::StreamConnector`, `listen::StreamListener`, `net::CallHandle`, `net::RequestScheduler`,
    `reach::DialBackResponder`, `reach::PublicConnectivity`, `sched::WorkerPool`,
    `status::ObservedDuration`.
  - A new argument, last: the clock of `sched::RetainedMemoryLedger`, which reads a wait's deadline on it.
  - An argument that moved: `listen::Limits(time, config)`, `sched::ClassGate(work, time, config)`,
    `sched::ClassGates(time, loader, speculative)`, `http::Client(executor, resolver, time, options)`,
    `status::Readiness(wall, planes)`, `status::TelemetryStore(self, boot, time, wall, ...)`,
    `supervise::SupervisedThreads(wall, time, log, ...)`,
    `membership::Membership(self, dead_after, time, wall, known, ...)`.
- Breaking: no component has a file system of its own. `storage::posix_file_system()` is gone: a root
  makes a `storage::PosixFileSystem` and hands it on. It is required, without a default, by the
  `identity::durable_*` functions, `StateLock`, `load_node_id`, `load_or_create_node_id`,
  `load_cluster_key`, `NodeIdentity`, `SealedCounters`, every static function of `KeyCustody` (its
  first argument), `reach::InboundResolver` and `status::ObservationLog`.
  `membership::Membership`, `membership::AgreedRoster` and `status::TelemetryStore` take a
  `storage::Location`, the files and a path on them, where they took a path, and
  `supervise::SupervisorOptions::plugin_dir` is `plugins`, a `Location` too.
- Added: `storage::FaultingFileSystem`, which fails chosen operations under a path, for a test of what a
  program does when its disk does.
- Breaking: key custody is version 2 (`DNNKEY02`), sealed and signed through the Suite, its node key
  ML-DSA-65. `KeyCustody::create`, `adopt`, `open` and `create_and_open` take the files and the Suite;
  `public_key()` and `sign()` are on the custody, `node_key()` is the PKCS#8.
  `KeySource::node_key_algorithm` is gone: the Suite's identity signer is the node key's algorithm.
- Version 1 custody is refused at open, saying to run `dannan-custody upgrade` once with the node
  stopped: the seal root and id are kept, a new node key is made, and the sealed counters are
  re-sealed. A hosted system that sealed its own data under `derive()` re-seals it: `derive(kdf,
  label)` gives the version 1 derivation through an HKDF-SHA256 Kdf.
- `identity::counters_label` names the sealed counters' derivation.
- Breaking: `dannan-ca` makes the CA, issues and revokes through the Suite's `Certificates`.
  Revocations are signed under "dannan/revocation/2"; one from an earlier `dannan-ca` is refused.
  `identity::RevocationStore` takes the Suite's `Certificates` and `Verifier`, and a node checks its
  own certificate and every revocation through them.
- Breaking: a node's revocation set is version 2 (`DNNREV02`), its signatures up to 32 KiB, room for
  every signer the Suite offers (SLH-DSA-SHA2-256s's are 29,792 bytes). A 0.14 set (`DNNREV01`) is
  not read; `dannan-custody upgrade` moves it to `identity/revocations.v1` and says so.
- Breaking: `Certificate::fingerprint(hash)` is a `Digest48`, the Suite's hash (SHA-384) over the
  DER, in place of SHA-256; `dannan-ca show` prints it so.
- Breaking: `identity::cluster_id_of(ca, hash)` takes the Suite's hash: the first 16 bytes of
  SHA-384 over the CA's key, the id handshake v3 proves. `dannan-ca` printed a SHA-256 id before.
- Breaking: the cluster key is version 2. `ClusterKey(master, kdf, labels)` and
  `load_cluster_key(files, path, hash, kdf, labels)` take the root's Hash and Kdf (SHA-384 and
  HKDF-SHA384 in the stack's Suite) and `identity::cluster_key_v2`'s labels, "dannan/auth/2" and
  "dannan/cluster-id/2": the auth key and the key's cluster id change with it. `cluster_key_v1`,
  given the SHA-256 adapters, opens a store's v1 data for 0.15.0 only, logging WARN once at
  startup; the release after deletes it. A `ClusterKey` keeps its Kdf alive.
  It is a class now: the constructor takes the place of `ClusterKey::from_master()`, `master()`, `auth()` and
  `cluster_id()` that of the fields, and `derive(label, size)` takes the size and returns a `Secret`.
  `cluster_auth_label` and `cluster_id_label` are gone: the labels are `cluster_key_v2`'s.
  `NodeConfig::key` and `NodeIdentity::key` are optional, as a node may prove itself by certificate alone.
- Breaking: `net::Credentials(suite, key or certificate)` takes the Suite every handshake and frame is made with;
  one without it is `std::logic_error`, and a `ClusterKey` no longer converts to one.
  `net::CertificateCredential::key` is the node key's PKCS#8 as a shared `Secret`, which is what
  `KeyCustody::node_key()` gives, where it was a `SigningKey`.
- Changed: `net::max_handshake_blob` is 64 KiB, from 16: post-quantum keys, certificates and signatures are larger.
- **Breaking:** Dannan needs OpenSSL 3.5 or later (ML-KEM, ML-DSA and SLH-DSA). CMake and
  the consumer's `find_package(dannan)` refuse an older one, and the packages depend on
  `libssl-dev (>= 3.5)` (Ilmarinen's audit).
- Breaking: the library exports its interface alone, which its headers mark `DANNAN_API`, and the
  Boost.JSON it carries for the stack (`dannan/json/json.h`); every other symbol is hidden. A program
  that uses what the documentation describes links as before. One that named something in a `detail`
  namespace does not, and `dannan/listen/detail.h` and the request target's checks in `http::detail`
  are no longer installed (docs/packaging.md, "The ABI").
- `identity::free_of_rsa`, and so TLS's chain check, accepts ML-DSA and SLH-DSA keys and
  signatures (the pure parameter sets) beside ECDSA, Ed25519 and Ed448.
- Fixed: a certificate of an algorithm the stack does not take was refused as RSA, whatever it was.
  The refusal now names the key's or the signature's algorithm, and RSA only where it is RSA, at
  loading, from the connector under every verify mode and in the external IP lookup. Added:
  `identity::refused_algorithm(certificate)`, which says it (Aonbharr).
- Fixed: a node-local counter's advance whose write failed threw and yet was read back as taken, and
  the same advance tried again returned as durable with nothing written, so a restart went back to
  the old value. The hybrid clock's ceiling is kept there on a node with custody, and a raise tried
  again within the millisecond could be taken for done. `Context::advance_counter` and
  `advance_counters` now move nothing until the write is durable (Manannan).
  **Known faults of 0.8.0 to 0.14.2** (the clock's, with key custody, from 0.9.0). What leads there is
  any write of the state directory that fails: refused, an I/O error, or a full disk that later has
  room. For the clock, a restart then within the few seconds a node's stamps may run ahead of its own
  wall can repeat a stamp; no clock set back is needed. A counter of a hosted system's own has no wall
  behind it: one that goes on after a failed advance is given the same numbers again after any restart.
- Added: `dannan-custody ceiling`, which prints how far ahead of the machine's clock a node's hybrid
  clock may already have stamped. It writes nothing, needs no node stopped, and reads the state
  directory of any release from 0.9.0, with or without custody. Its parts are
  `identity::read_clock_ceiling` and `KeyCustody::counters`.
- Changed: the hybrid clock's ceiling is kept at most 2 s ahead of the stamps. It was two fifths of
  `cluster.hlc_max_ahead_ms` however long that was, so each restart could move a node's stamps on by
  minutes.
- **Known fault, from 0.10.0 and still in 0.15.0:** a clock offset has no age. A node whose clock was wrong
  and has been put right still judges it against members that went silent meanwhile, by the offsets it
  measured while it was wrong. While those are more than half of the roster it issues no stamp, though
  its clock is right. Restarting the node clears it. To be mended in 0.16.0 (Lugh).
- **Known limit in 0.15.0, found by reading the code, not yet shown in a test:** a node that lost its state may
  not get through `Agreement::recover()` while a slot is in the middle of its second or a later move, to a
  set without that node. The recovery ends at its deadline saying that the slot was not caught up, and the
  node goes on refusing to vote; no value is lost. Any other call on that slot finishes the move, and the
  next recovery then gets through. To be mended in 0.16.0.
- `dannan-ca`, `dannan-node`, `dannan-custody` and `dannan-bench` use the stack's Suite: CA and
  node keys are ML-DSA-65.
- Added: `Context::identity().derive_local_v1(label)`, the node-local key as 0.14 derived it
  (HKDF-SHA256), for re-sealing once; `crypto::Suite::kdf_v1` supplies it. Both go in 0.16.0.
- Breaking: TLS takes the Suite's lists at both ends. `listen::TlsTuning::groups` and
  `signature_algorithms` are required (the root sets them from `suite.tls`); an empty one is
  refused when the context is built, which for `StreamListener` is `start()`. Anything classical
  is under a named `crypto::Relaxation` in `TlsTuning::classical` (`ClassicalTls`: `groups`,
  `certificate`, `peer`, and the logger they WARN through): a classical group, an own ECDSA or
  Ed25519 certificate, or a classical peer leaf is refused unless its Relaxation admits it, and an
  admitted one is WARNed at each handshake with the peer's address. `allow_rsa` needs `peer`,
  and the tuning's `signature_algorithms` name the RSA ones that system signs with.
  `Stream::group()` names the negotiated group.
- Breaking: the built-in external IP lookup offers the Suite's hybrid group alone and takes the
  service's classical (WebPKI ECDSA) certificate under the Relaxation `reach.external_ip`, WARNed
  at each lookup; `cluster.tls.relaxations.reach.external_ip.refuse` refuses it.
  `reach::checkip_external_ip` takes a `LookupTls`.
- Added: `supervise::add_relaxation_setting` and `relaxation_setting`, a program's
  `tls.relaxations.<name>.refuse` toggle and the `crypto::Relaxation` it reads as.
- Fixed: without key custody, a hybrid clock's ceiling (`clock/hlc-ceiling`) that is there and
  cannot be read, or is no number, refuses the node's start, naming the file. It was taken as no
  ceiling, and a node whose wall clock had gone back could repeat a stamp.
- Fixed: an observation log whose rotation the disk refuses warns, once per run of refusals. It grew
  past its bound and said nothing.
- Breaking: `crypto::PasswordHash::verify` answers a `PasswordCheck`, true for a match alone, in
  place of a bool: a stored password that is unreadable, or whose costs are past the ceiling, is
  told from a wrong password, with the costs and the ceiling (`reason()`, for the log).
  `crypto::openssl::StandardSuite` takes the ceiling, an `identity::Argon2Limits` (by default 2 GiB,
  64 passes, 64 lanes), and `Argon2Limits::none()` is no ceiling, for reading costs to report them.
- Breaking: the partition reading counts votes (docs/guide/membership.md, "Votes"). A member
  drained, stopped cleanly, stood down or past the silence timeout gives up its vote and is on no
  side; only a silent voting member is evidence of a split. `membership::Partition` gains
  `reading` (whole, majority, minority, leaving), `voting`, `departed` and `draining`; `majority`
  stays, true for whole and majority. A cluster whose member left on purpose no longer reads
  minority. `membership::read_partition(self, members, voting, active, unix_ms)` takes this node's id and
  the members that vote.
- Breaking: the agreed roster file is `DNNAGR02`, the ids and their votes; a `DNNAGR01` reads as
  every member voting.
- Breaking: `Node::stop()` gives up the vote and says so before it closes, waiting up to
  `NodeConfig::leave_notice` (1 s, `cluster.leave_notice_ms`; 0 says nothing).
- Added: `Nodes::stand_down(node)`, an operator's word that a silent member has gone for now,
  answered with `membership::StandDown` evidence; a reachable member is refused.
- Added: `NodeConfig::silent_vote_timeout` (`cluster.silent_vote_timeout_ms`), none by default.
- Breaking: every random byte a node draws comes from its root's `crypto::Entropy`.
  `identity::load_or_create_node_id`, `NodeIdentity`, `SealedCounters` and
  `reach::simultaneous_open` take it, and `status::TelemetryStore` takes its boot id, required,
  after the node's.
- Breaking: `dns::ResolverOptions::entropy` and `files` are required, beside `time`: the resolver
  draws each question's id from the one and reads `resolv_conf` through the other. One left null is
  `std::invalid_argument`, naming it.
- Breaking: the process environment is the root's to pass. `config::process_environment()` is gone:
  a root makes a `config::ProcessEnvironment` (`dannan/config/environment.h`) and gives it to
  `Ports`, to `Reader::environment` (null by default now, and refused as `std::invalid_argument`),
  to `config::node_config(settings, environment, read_key)`, where it must outlive the NodeConfig,
  and to `listen::inherited_socket(name, environment)`.
- Breaking: `identity::KeySource::systemd_credential` takes its directory, or the environment that
  names it. Added: `KeySource::passphrase_variable(environment, variable)`.
- Breaking: no TLS connection trusts the system's CAs by default. `listen::ClientTrust()` is gone;
  the system's are `listen::ClientTrust(environment)`. A `ClientTls` (https in `http::Client`
  included) that checks the chain and names no trust is refused, saying so.
- Breaking: `reach::LookupTls` gains `trust`, and `checkip_external_ip` without one is refused
  before it connects. The node's own lookup reads the CAs its root's environment names, at each
  lookup; it had let OpenSSL read the process's SSL_CERT_FILE for itself.
- Fixed: a wait (`contract::TimeWait`) on the simulation's clocks ended by real time, so the
  simulated world stepped past its point; a slow peer's bound, for one, was never told in the
  world's time (Lir). It is now an event in the world. A simulated test that had passed over such a
  wait may change its timing. `test::sim::Time` and `NodeClock` take a `World&` that is not const.
- Breaking: every component requires its log sink, and `status::null_sink()` is gone: a root that
  wants no log makes a `status::NullSink`. A null sink is `std::invalid_argument`, naming the
  option or the scope: `net::ClientOptions::log`, `net::ServerOptions::log`,
  `net::SessionOptions::log`, `supervise::SupervisorOptions::log`, and the last argument, now
  without a default, of `reach::PublicConnectivity`, `reach::DialBackResponder` and
  `status::ObservationLog`. The log follows the clock in
  `net::RequestScheduler(routes, limits, handler, time, log, memory, threads)` and
  `supervise::SupervisedThreads(wall, time, log, initial, ceiling)`. `http::Server` always takes a
  `status::ScopedLogger`: its constructor without one is gone.
- Breaking: the log sinks tell the time by the root's wall clock:
  `status::ConsoleSink(wall, level, out)`, `status::JsonSink(wall, level, out)`,
  `status::AsyncSink(inner, wall, capacity, on_full)` and `status::console_sink(format, level, wall)`.
  The clock outlives the sink.
- Added: several nodes in one process, of one cluster or of several, are supported and tested
  (docs/guide/nodes.md).
- Breaking: `reach::PathsConfig::time` is required: the level 0 paths' waits and ages are on the
  node's clock. Null is `std::invalid_argument`.
- Breaking: `status::ThreadCpuReporter` takes the clock it reports on and the reader of a thread's
  CPU time (`status::thread_cpu_ns`), in its constructor.
- Fixed: `Agreement::recover()` took a slot's names from the first replica that answered, so a
  register, or a promise, that only another replica held was missed and the node then voted as if it
  had never known it. It asks as many replicas as make every majority meet one of them, takes the
  union of their names, promises included, and asks a silent replica again until its deadline, also
  when none has answered yet.
- Fixed: a promise an acceptor forgot in a restart could still be counted by a proposer that had asked
  for it before, so a recovered node could help two values commit. A proposer drops promises older
  than `agree::promise_life` (10 s) and one handled past its call's deadline, and
  `Agreement::recover()` waits `agree::recovery_wait` (11 s) before it reads anything; a cluster of one
  does not wait. A deadline within the wait is refused at once. Whoever recovers by `catch_up()` alone
  owes the same wait, from the restart.
- Fixed: `Agreement::forget()` could delete a newer write. Where the answers to its tombstone were
  lost and another node wrote the name again before it tried once more, it sent the tombstone over
  that write and purged the name. It now leaves the newer value, and answers committed, not
  forgotten, with that value and why.
- Fixed: `Agreement::recover()` left a slot holding no names, and one moved to a set without this
  node, with no record, so the node could vote in a set that no longer served the slot. Each slot is
  caught up once, names or none; a move found committed is recorded, and one left unfinished is
  finished, by `catch_up()` too.
- Fixed: a name forgotten while a node was out of a slot's set could come back with that node, its old
  value counted by the move that returned it or by a later read. A state now counts only for the set it
  was accepted under. It could also come back from a joining node that alone had taken a move given up
  since: a move's accept now reaches its joining nodes once a majority of the old set has taken it, one
  round trip more for a move that brings nodes in. And from a member of the old set that missed a
  finished move and made it again: once a move is settled, only nodes that have it recorded are counted.
- Breaking: `agree::AcceptorState` gained `set_version`, last. An acceptor store keeps it with the
  state, and gives a state stored before it the version of its slot's `served` set: once, durably, for every
  name of the slot, before the slot's record can change, never again at each load. On a node that a move
  leaves out it stays the old set's.
- Breaking: `agree::AcceptorState::replaces`, last, tells an acceptor store that merges the values it is given
  to replace the one it holds: it is left from before the slot moved, and the name may have been forgotten
  since. A store that replaces values anyway has only to leave it out of what it keeps. A write made outside
  agreement counts only on a replica whose state has the `set_version` of the set that serves the slot.
- Added: `agree_seed` (30) and `agree_seed_reply` (117): a member of a slot's set sends a node that is to
  join it names, ballots and values ahead of the move, asked first with headers so that only what the
  node lacks is sent. The move then carries no value the node already holds.
- Added: `Agreement::seed()`, which sends one node what this one holds of a slot, and answers with what was
  sent (`Seeded`). It sends only from a settled record of the set it is given.
- Added: `agree::Admission` (docs/guide/admission.md), one per space on each node: it moves the space's slots
  onto the sets its caller wants as members join and are retired, catching the joining nodes up first. Until
  a move commits the recorded set serves, so nodes that want different sets cannot split a name.
- Fixed: a slot that several nodes wrote to all the time could be moved only after seconds, as each writer
  passed the move's ballot in turn. An acceptor now holds the slot's other changes back while it sees the move
  take steps, and for `AgreementTuning::move_hold` (`cluster.agree.move_hold_ms`, 500 ms) after the last, so a
  move whose driver died holds nobody for longer. Nothing of it is on the wire or kept.
- Added: `Agreement::recorded()`, this node's own record of one slot.
- Fixed: a change could send its accepts after its call's deadline, where a fetched value came late or the
  change function ran past it, and commit after its caller had been told it was not committed. The
  deadline is read again before each accept is sent. A process stopped between that reading and the
  send can still send late: a caller that must not have its change applied later uses an operation id.
- Fixed, data corruption, from 0.10.0 to 0.14.2: a change that is not repeatable and sends deltas could be
  applied twice. An acceptor that cannot apply a delta asks for the names whole, and its asking was counted
  as a refusal, though the whole value is sent after it. If that acceptor took the whole value, its answer
  was lost, and every other acceptor refused (a higher promise), the change counted as taken nowhere, and a
  retry applied it again on top. An acceptor sent the whole value is now settled only by that accept's own
  answer, so the retry finds the change in the value it reads and commits it once. The double apply reaches
  only changes that are not repeatable, or that claim to be repeatable without honouring it (a repeatable
  change recognises its own mark in the value it is given). Changes that send no deltas were never affected.
- Fixed, from 0.11.0 to 0.14.2: a relayed circuit could stay open after its session closed. An end reads
  its session only while its window of 32 unanswered chunks is open, and learns of the close only from a
  failed read or a failed write. If a chunk was lost toward the far end, that end paid no more credit, the
  window stayed full, and a close after that point was not seen until something came back over the
  circuit. At the defaults the next health ping after a probe gives up frees it, within about dead_after /
  ping_attempts plus a heartbeat (about 15 s). It stayed pinned only where health pings stop or the probe
  budget is long. An end held by its window now waits for credit for at most the relay's finish bound
  (`relay_finish_wait`) on the node's time, started again by any credit that comes, and then closes with
  the exact count of chunks the relay took. A far end that still pays, however slowly, is not cut.
- Fixed: `agree::AppliedWindow` could let an operation be applied twice. It took a retry of an id it
  had dropped as new, so nodes' clocks apart by its horizon (120 s), or a retry that late, were
  enough. It now remembers the spans of issue times it dropped and refuses an id it does not hold
  issued within one. An issue time more than `Bounds::ahead` (5 s) past the proposing node's wall
  clock is refused. One wrong clock does not hold the other nodes off a value.
- Breaking: `AppliedWindow::note()` takes the proposing node's wall time and answers `agree::Noted`
  (`noted`, `full`, `too_old`, `ahead`) in place of a bool. `too_old` means the operation may have
  been applied: tell its caller unknown, never failed. Issue times are wall times too, not hybrid
  stamps, which stay ahead once a clock has been. A window 0.13.0 to 0.14.1 stored is read, and
  written in its new form at its first note.
- Breaking: the answer to `agree.names` says whether the move in its record is known to be committed.
- Added: `net::no_progress_of`, the no-progress deadline that watches a call, and the fields a
  transport of the harness's own needs to ask it: `net::TransportHooks::routes`,
  `control_no_progress` and `data_no_progress`.
- Breaking: `net::peer_socket_options(fd, options)` takes no logger and returns a
  `PeerSocketOutcome`: whether the socket has the congestion control asked for, and the errno if not.
- Breaking: `contract::HlcClock::now()` also throws `ClockOutOfBounds` when its stamp would be more
  than `max_ahead()` (five seconds by default) past this node's wall time. A node whose wall clock was
  far fast, and was put right, went on from its fast stamps, through restarts too, and every peer
  refused them while its health read ready. It now says so at once, until real time catches up:
  `dannan.clock` reads degraded with the reason, and a WARN is logged. `issuing()` is false then;
  `HlcClock::out_of_bounds()` is new and says what the peers judge, which `Nodes::clock_in_bounds()`
  and `Time::true_time()` follow. Whatever implements `HlcClock` supplies it. Peers' stamps are
  still admitted. Every release from 0.9.0 has the fault.
- Fixed: a congestion control a peer socket could not have was warned of once per process, so a
  second node in the process never said so, and a connection made by a punch could use the warning
  up unseen. Each `net::Server` and `net::Client` now warns once in its own node's log.
- Added: `contract::TimeSource::wake_at(at, moved)`, for a clock that knows when its time will
  reach a point; by default it is `watch(moved)`, so a TimeSource of your own needs no change.
- Fixed: a `listen::ClientTrust` naming a directory that is not there, or cannot be read, was made
  without a word, and then trusted nothing; it is refused when it is made, naming the directory.
- Fixed: a DNS question's id came from a generator a stranger could predict from the ids it had
  seen (RFC 5452); it is now two fresh bytes of the root's entropy.
- Added: `identity::load_node_id`, which reads a node's id and makes nothing, and
  `NodeId::random(entropy)` and `RandomId::random(entropy)`.
- Removed: `net::FrameSealer::use_nonces_for_test`; a test gives the sealer its own entropy.
- Fixed: the partition reading, and the roster's "left" changes, follow `dead_after`: a crash was
  heard only when the membership pass ended, after waiting `exchange_budget` (30 s) on each peer
  that did not answer.
- Fixed: the hybrid clock is judged against the members not departed, so a node alone among
  departed members still issues stamps.
- Fixed: an `http::Exchange` keeps its own head, client and scheme, taken when its head was read,
  so they stay right after its answer while the connection serves the next request. `client()` and
  `scheme()` now return references; the constructor, made only by the server, takes them.
- Fixed: a read whose `Expect: 100-continue` answer cannot be written fails, once, saying why; it
  was left waiting.
- Fixed: `http::Client` gave an interim answer (100, 103) as the answer to its request, so the real one
  was lost and the connection was closed on it. It passes over any status from 100 to 199 but 101, the
  request's deadline still running (RFC 9110 15.2). In every release with the client, from 0.13.0.
- Added: HTTP/1.1 Upgrade (RFC 9110 7.8). `http::Exchange::upgrade()` answers 101 and hands the
  connection over as an `http::UpgradedStream`, with its TLS session and any bytes that came after the
  head; `http::Client::upgrade()`, behind the `http::Upgrader` port, asks a server for one and gives
  its answer, with the stream if it changed protocol. Every read and write has its own deadline, and
  nothing is read until it is asked for. An upgraded connection stays under its listener's limits and
  ends when its server or client does. Dannan authenticates nobody: check the caller before the
  upgrade.
- Changed: a 101 that answers `http::Client::send()`, which asked for no upgrade, is `Fault::invalid`.
- Added: atomic commit, several names in any slots changed together, all or none
  (docs/guide/transactions.md). `agree::Registers::transact()` by name, given an `agree::TxnClock`;
  `Agreement::transact()` by slot; and for a hosted system whose values are not registers,
  `Agreement::txn_begin()`, `Transaction::commit()` and `abort()`, each slot resolved by a `Resolver`
  of its own. `txn_state()`, `txn_abort()`, `txn_revoke()` and `txn_finish()` are what a system that
  meets an intent needs, a snapshot's floor included. `Agreement::txn_sweep()` finishes the records that owners
  died and left, and forgets the names of cleared ones: a host whose space has transactions calls it on every
  member after a start and now and again. `AgreementTuning::txn_cleared_batch` and `txn_cleared_max` bound the
  cleared names a node keeps before it has them forgotten. A transaction's record is laid once: where its first
  lock cannot be told taken or not (its answers lost, or refused by only some replicas), the transaction ends
  aborted, never `unknown`, with nothing written, and begun again it is a new and younger one. So contention on
  the names of a transaction's first lock can abort it, and the caller begins it again.
- Breaking: a register may hold a transaction's intent. `Registers` never shows one; a system that
  reads by `Agreement::read()` names that others transact on checks `agree::is_intent()`.
  Names beginning `0xFF 0x00 "dannan.txn/"` (`agree::reserved_prefix()`) are the transactions' records.
  No notice, repair or `recover()` hands one to the host.
- `Agreement::forget()` declines a name that a transaction has locked.
- Fixed: a change of a name this node wrote last was told as `unknown` whenever the name's slot had moved since. The first
  refusal naming the newer set ended it with the other answers unheard. It hears them out, a round at most, and where no node
  took the change `Registers` makes it on the newer set.
- Added: `AgreementTuning::lock_retry` and `resolve_wait`.

### Adopting 0.15.0

- **The whole cluster moves at once, and not back.** docs/upgrading.md has the steps in order: what to do
  before the outage, the restart, and what to check after it.
- **Rebuild.** The library package is libdannan0.15, and a program moves its pin to 0.15.0 in one step.
  The entries marked Breaking above are what may need a change; most are a port or a Suite that the
  composition root now passes.
- **The hybrid clock can refuse.** `Context::hlc().now()` throws `contract::ClockOutOfBounds` while this
  node's stamps are more than `cluster.hlc_max_ahead_ms` (5000) ahead of its own wall clock, as it
  already did while its clock was out of bounds against its peers. It comes of a wall clock set back:
  by more than 5 s, or by about 3 s with a restart. The node still starts, votes, reads and takes
  its peers' stamps; only what needs a new stamp fails there, and `dannan.clock` reads degraded. Catch
  it where you stamp and fail that operation as unavailable. It ends when real time catches up, and a
  restart does not shorten it. "When a node refuses to stamp" in docs/guide/clocks.md has the limits
  and what an operator does.
- **Read the ceiling on every node before the upgrade.** It is kept through it, so a node whose stamps are
  far ahead, in any release from 0.9.0, says so for the first time when it starts on 0.15.0.
  `dannan-custody ceiling --state <dir>` tells beforehand: it only reads, runs beside the old release
  from unpacked packages (man dannan-custody), and exits 3 for a node that would refuse. Begin with the
  nodes that ran 0.9 to 0.11 or have crash-looped.
  - One node far ahead: retire it and join a new one, with a new id, an empty state directory, and no
    data by file copy.
  - Every node far ahead: wait, or raise `cluster.hlc_max_ahead_ms` on all of them past the largest
    reading until real time catches up. docs/guide/clocks.md, "How far ahead a node already is".
- **A `cluster.hlc_max_ahead_ms` above 5000** no longer lengthens the ceiling's margin, which is at most
  2 s. It is still written once a second under load; a write later than 2 s now makes a stamp wait.

## 0.14.2: an HTTP server no longer loses its places, and an answer no longer crosses a 100 Continue

A patch: the ABI is 0.14.1's, and nothing is added to it. **Every service that uses `http::Server`
should take it.** Both faults are in every release since 0.13.0: 0.13.0, 0.13.1, 0.14.0 and 0.14.1
on the apt repository have them.

- **Fixed: an exchange that ended badly kept its place.** The server takes at most
  `ServerOptions::in_flight` exchanges at once, 256 unless set. One that ended badly was still counted
  until a restart, so a server that had been up for long enough could answer 503 to every request but
  `/health`, with nothing in flight.
  `Server::in_flight()` showed the count. A place is now held by one object and given back once,
  however the exchange ends. **Until you take this release, a restart clears the count.**
- **Fixed: an answer given while the 100 Continue was being written** (Aonbharr, 2026-12-11) was
  written at the same time, and the two could arrive mixed. The answer now follows the
  100 Continue, and the read that asked for it fails with "the exchange is over".
- **Fixed with it: a read whose 100 Continue could not be written** was never answered. It now
  fails, and says why.

Adopting 0.14.2: upgrade libdannan0.14 and restart the service. Nothing needs to be rebuilt. A
pin moves from 0.14.1. `/health` is answered whatever the count is, so a check on it does not show
the first fault; a route of the service's own does.

## 0.14.1: an HTTP exchange released after its answer no longer answers the next request

A patch: the ABI is 0.14.0's, with one constructor added (`http::Server`'s with a logger).

- **Fixed, Ilmarinen's 500** (2026-12-06; a git clone through a node failed with it). An
  `http::Exchange` released after its answer, as a completion that captured it releases it later,
  answered the next request on the same keep-alive connection with "500 the request was not
  answered". A late `respond()`, `begin()`, `write()`, `end()` or read on it acted on that next
  request too. Each exchange now carries its own serial. Once answered it touches nothing of the
  next request: a late `respond()` or `begin()` does nothing, `write()` is told false, a read fails
  with "the exchange is over", and its release does nothing. `head()`, `client()` and `scheme()`
  still read the connection's current request, so call them while the exchange is in flight.
- **Added, at Lir's ask:** `http::Server(executor, options, router, readiness, logger)`. It
  writes a WARN for each exchange dropped unanswered (the 500) or before its streamed answer ended
  (the connection closed). The WARN names the method and the decoded path, never the query or a
  field. The constructor without a logger logs nothing, as before.

Adopting 0.14.1: move a pin from 0.14.0. To have dropped exchanges logged, pass a
`status::ScopedLogger` to the server.

## 0.14.0: the stack's Boost 1.92.0, and bulk transfers can no longer starve the control lane

A new minor: the ABI changes (Boost's types are in it, and `MemoryOwner` gains a value), so move a
pin from 0.13.x to 0.14.0 in one step. The library package is libdannan0.14. Read "Adopting 0.14.0"
at the end of this entry.

- **The stack's Boost, 1.92.0 exactly** (the maintainer, 2026-11-24): Dannan builds against the
  package `dannan-boost1.92-dev`, Boost 1.92.0's headers and CMake configuration under
  `/opt/dannan/boost-1.92.0`, in place of Debian 13's 1.83. `libdannan-dev` depends on it, and
  Dannan's installed CMake configuration finds that exact version there, so a consumer needs
  nothing more. Boost's types are in Dannan's ABI, so this is a minor's change.
  `tools/ci.sh boost` installs it from dannan-boost's tag; `install-debs` does so first.
- **Bulk transfers can no longer starve the control lane** (law 1; on a node of Ilmarinen's,
  2026-12-03). In 0.13.x, a fragment the node's retained-memory ledger could not hold at once was
  refused, and its session ended. Twenty 16 MiB replies filled a 384 MiB node's share, so the
  control lane's next heads or lease frame was refused, and the control session was redialled
  286 times in 15 minutes.
  - A session whose fragment the ledger cannot hold now pauses its reads: nothing more is read,
    so the peer's writes back off, until a release lets it go on. A pause that never ends is
    broken by the caller's no-progress deadline (`data_no_progress`), which closes the session
    and frees what its incomplete messages hold. Only what the ledger could never hold for the
    lane is refused.
  - A data lane's reassembly and outbound queue are charged as a new owner,
    `MemoryOwner::bulk_frame` (4), which never takes the reassembly reserve: outside control it
    stops short of control's reserve and the reassembly reserve both. The control lane's frames
    keep that reserve however full the data lane runs. With the defaults the reserve is 32 MiB;
    a node whose control lane carries more than that at once raises `reassembly_reserve_bytes`.
  - `RetainedMemoryLedger::try_acquire_or_notify()` takes a lease now, or keeps a retry it calls
    once memory is released or the ledger stops. `RetainedMemoryStats` gains `release_waiters`
    and `release_waits`.
  - Status's per-owner figures list owner 4 for a data lane's bytes, which were owner 1's before.

### Adopting 0.14.0

Install `dannan-boost1.92-dev` (libdannan-dev depends on it, so the package manager does) and
build against Boost 1.92.0: a program that uses Boost itself, beside Dannan, takes it from the
same package, because Boost's types cross Dannan's interface. Move the pin to 0.14.0. Nothing else
changes at compile time. A dashboard or alert that reads retained memory by owner adds owner 4
(`bulk_frame`) to owner 1 to keep the old figure. A node whose control lane holds more than the
32 MiB reassembly reserve at once raises `reassembly_reserve_bytes`.

# Earlier releases

## 0.13.1: settings for the rest of a node's connectivity

A patch: the ABI is 0.13.0's (settings added inside `add_node_settings` and `node_config`,
no type or symbol changed).

Added, at Macha's ask: seven `cluster.*` keys for NodeConfig's connectivity fields that had
none, each defaulting to the field's own default.

- `cluster.upnp.enabled` (no), `.external_port` (0: the listen port), `.discovery_timeout_ms`
  (2000) and `.lease_seconds` (0: until the mapping is removed).
- `cluster.connectivity_check.enabled` (no) and `.timeout_ms` (3000).
- `cluster.external_ip.timeout_ms` (3000), beside `.enabled`, `.host` and `.family`.

Adopting 0.13.1: move a pin from 0.13.0; nothing else changes. A program that read these keys
itself and set the fields after `node_config()` may drop that code.

## 0.13.0: the register layer, an HTTP server and client, a DNS client, slow peers, and restrictions made the caller's

A new minor: the ABI changes, so move a pin from 0.12.x to 0.13.0 in one step. The library
package is libdannan0.13. Read "Adopting 0.13.0" at the end of this entry first: decoding is
lenient by default now, and nothing fails at compile time.

The register layer (item 2), first in 0.13.0 (the maintainer's reprioritisation, 2026-11-24);
the design is `TODO/2026-11-29-register-layer.md`. An ABI change: Agreement, AcceptorStore,
Changed and Outcome gain members.

- `agree::Registers`: a space's registers by name. change(), read() and forget() without naming a
  slot or set (the genesis set until a refusal names another, then that one), and found_on(), which
  founds a space onto some nodes only, so no other node votes on its names (Lugh's).
- A decline: `Changed::decline` and `Outcome::declined`. The function said no, nothing was
  written, and the value it was given is a majority's; told apart from not decided (a minority
  side, the deadline, unknown).
- `agree/operations.h`: `version_of()` and `ballot_of()` (a register's version as ordered bytes),
  `OperationId` from `Agreement::operation_id()` (node, epoch, counter), and `AppliedWindow`, kept
  inside a value so a retried change answers its first reply; bounded by count and a horizon on
  issue times, refusing rather than evicting a live id (Mimir 2c and 2d).
- Commit notices: `serve()` with `ServeOptions::on_committed`. After a change that altered a
  register commits, its proposer tells each replica that asked: the name, its version, the version
  it replaced (so a receiver sees a gap), and the value inline up to `cluster.agree.notice_inline`
  (4 KiB by default, at most `cluster.agree.notice_ceiling`, 16 KiB by default). Best effort, at
  most once.
- Anti-entropy, opt-in (`ServeOptions::anti_entropy`): a per-slot digest of what notices told this
  node, compared each interval with a replica's, and a slot that differs two rounds running is
  read and each register delivered as a repair notice. `Agreement::anti_entropy()` for Status.
- `Agreement::recover()`: a store that lost its state is caught up slot by slot, its names paged
  from a ready replica (never a whole slot in one message), each register handed over, then
  `AcceptorStore::caught_up()`. `MemoryStore` becomes ready by it.
- `placement::named_slots()`: named slots (Manannan's ns1 to ns4) filled from candidates, each a
  distinct node moving only when its own node leaves, the rest by rendezvous.
- `Time::true_time()`: the wall time widened by the clock's offset bound, nothing while this
  node's clock is out of bounds (Manannan's RRSIG windows).
- The external address per family (Manannan's A and AAAA): `ExternalIpStatus::v4` and `v6`, each
  with when it was seen, kept when a later lookup of that family fails; with family any both are
  asked for, IPv4 advertised when found. `ExternalIpLookup` takes the family asked, and an answer of
  another family is refused.
- `Identity::watch_revocations()` and `unwatch_revocations()`: each revocation newly held here,
  however it came, told once on the caller's executor (Dagda's lease-bound secrets).
- Slow peers (item 8, Lir's L2; `TODO/2026-12-01-slow-peers.md`, coded to the draft with the
  maintainer's word, for Lir to review): `net::PeerBound` (a per-peer floor and a multiple of the
  peer's measured round trip) on `Nodes::advertise`, `Channels::subscribe` and `publish_bulk` with a
  deadline, and `Pushed::slow` and `Published::slow` naming the peers past their bound apart from the
  missed. A slow peer is not waited for; what was sent still reaches it.
- `KeyCustody::adopt()`: custody under a root the source already holds (Lugh's P8.1).
- `identity::Sha1Hasher`: incremental SHA-1 with collision detection (Ilmarinen's git objects),
  Stevens and Shumow's sha1collisiondetection vendored unmodified (MIT) in third_party/sha1dc;
  `Sha1Collision` for an input carrying a collision attack. The one-shot `sha1()` stays plain.
- `encoding/zlib.h`: streaming inflate and deflate over Debian's zlib1g, exact stream ends for
  concatenated streams, a bound per stream, one-shot forms, a fuzz target. A new build dependency,
  `zlib1g-dev`, private to libdannan (the maintainer, 2026-11-29).
- The library package is `libdannan0.13`.
- Core message types `agree_notice` (28), `agree_names` (29) and `agree_names_reply` (116).

The HTTP server (item 24; `TODO/2026-11-29-http-core.md`, read by Lugh, Louhi, Lir, Kvasir,
Mimir, Manannan and Ilmarinen), `dannan/http/`, over Beast on Dannan's listeners, plain or TLS:

- `http::Router`: `{name}` and `{name...}` (a tail) captures, the first route added that matches,
  and a fallback told whether only the method differed; without one, 404, or 405 with Allow.
- `http::Exchange`: the head, the decoded path, captures and query, the client and scheme from
  trusted proxies' forwarded fields (RFC 7239 Forwarded, then X-Forwarded-For and
  X-Forwarded-Proto), the client certificate and the listener. Bodies read in pieces with
  backpressure (`read_body`) or whole up to a limit (`read_whole`), `Expect: 100-continue` answered
  by the first read; answers whole (`respond`, `respond_json`) or streamed (`begin`, `write`,
  `end`), once; an exchange dropped unanswered is 500.
- Bounds and deadlines on every wait (`ServerOptions`, `RouteOptions`): head bytes and fields
  (431), the head's deadline (408), a body limit per route (413), exchanges in flight (503,
  Retry-After), and per route an idle deadline and an optional total. A malformed target or head is
  400. The core's answers carry `default_headers` (none unless set) and `error_body`'s body when
  set.
- GET /health from `status::Readiness`: 200 while ready or degraded, 503 otherwise, naming each
  check not ready and never a reason.
- `http::parse_form`, `http::cookie` and `http::SetCookie` (RFC 6265bis's `__Host-` and
  `__Secure-` prefixes held); `http::StaticSite`, files loaded once and bounded, a strong ETag and
  304, immutable assets under a prefix, and a single-page app's fallback.
- `http::Client`: one exchange within one deadline, http or https, the host looked up through
  `dns::Resolver` and each address dialled in turn (TLS through `listen::ClientTls`, checked as
  the connector checks it, no RSA). Off or unbounded unless asked: redirects followed (303, and
  301 or 302 of anything but GET or HEAD, as GET), an answer limit, refused address prefixes
  (none by default: the stack runs on private networks). Its fault says which step failed.
  `parse_url` and `resolve_url`.
- The PROXY protocol, version 2, at the listener (`ListenerConfig::proxies`; Ilmarinen behind
  HAProxy): from those peers the header is required and read first, within the handshake
  deadline, and its client becomes the stream's peer; without it the connection is refused and
  counted (`ListenerCounters::refused_proxy`). `listen/proxy.h` parses it.
The DNS client (`TODO/2026-11-29-dns-client.md`, read by AthenaSIP, Kvasir, Louhi, Lugh and
Mimir), `dannan/dns/`, hand-written over Asio, working with any servers:

- `dns::Resolver::query()`: one name and type within a deadline, on UDP from a fresh port and id
  (RFC 5452, a reply taken only from the server asked, with the id and question sent), TCP when a
  reply is truncated; each server in turn for resolv.conf's attempts; CNAMEs followed (8 at
  most); search domains and ndots as resolv.conf(5) has them; cached by TTL, a negative answer by
  its SOA (RFC 2308), the least recently used going first.
- `dns::Status` tells answered, no_such_name, no_data, unavailable, timed_out and malformed apart.
- `addresses()`: AAAA and A together in RFC 8305's order, an address literal answering itself;
  `reverse()`: PTR names confirmed forward (Kvasir's host-named accounts).
- `dns/wire.h`: A, AAAA, CNAME, NS, PTR, MX, TXT, SOA, SRV and NAPTR read; compression pointers
  only backwards, so none loops; a fuzz target, `dns_reply`. `read_resolv_conf()` for the rules.

The no-nanny audit (the maintainer's ruling, 2026-11-29: a library refuses only for a real
protocol or safety invariant; every other restriction is the caller's option, with a permissive
default; `TODO/2026-11-29-nanny-audit.md`). Changed defaults first, as they change behaviour:

- A node relays by default (`NodeConfig::relay`, `PathsConfig::relay`, `cluster.relay`).
- A node nobody could reach (inbound off, no reachable seed) is warned of and starts;
  `NodeConfig::refuse_unreachable_cluster` refuses it as before.
- A call after a failed dial dials again at once; `ClientOptions::fail_in_backoff` restores the
  refusal, and `dial_backoff`, `dial_backoff_max` set the lane upkeep's pacing.
- `ServerOptions::max_pre_auth` is 256 (was 8).
- Background work is not paced by CPU unless asked (`GateConfig::cpu_target` 0; any positive
  figure in cores), and only while contended (`pace_only_when_contended`).
- Decoding is lenient (the maintainer's ruling): base64, base64url and base32 take padding or none,
  skip whitespace and ignore trailing bits; `encoding::Strictness::canonical` for tokens. A malformed percent escape
  is kept as written; `MalformedEscape::refuse` throws as before. A PHC string stays canonical.
- `forget_after` is taken as given (it was raised to twice `dead_after`).
- The external address may be IPv6 (`ConnectivityConfig::ExternalIp::family`, any by default).
- An `Inflater`'s output bound is none unless set.
- TLS: `ClientTls` takes `verify` (`ServerVerify`: chain and name by default, chain only, record
  only, none), `pinned` thumbprints, `sni`, `partial_wildcards`, `trust` (a bundle or hashed
  directory; the system's, loaded lazily, by default) and `tuning`; `TlsPolicy::minimum` takes
  TLS 1.0 and 1.1; `Certificates` takes an encrypted key with a passphrase source.
- Identity: `Argon2Limits` bound stored costs only (`verify_password`, `from_phc`); `make_password`
  and `argon2id` take any well-formed cost; an empty custody passphrase is allowed;
  `KeySource::node_key_algorithm`.

Config gives the caller yaml-cpp's native node (the maintainer, 2026-12-01, on Manannan's plugin
blocks): `Settings::document()` is the file with `secrets.yaml` merged over it, `Settings::node(key)`
any block at a dotted key, and `Setting::Kind::node` a subtree the binary reads itself, warned
about nowhere and with no flag or variable. yaml-cpp is now part of Dannan's interface:
`dannan::dannan` links it publicly, the package config finds it, and `libdannan-dev` depends on
`libyaml-cpp-dev`. `supervise::add_program_settings(reader, prefix)` declares what
`run_node_program` reads besides the program's own (Lugh's ask), so a binary's config tests read
exactly what the helper would.

Fixed: `contract::TimeWait` armed its timer in poll() and cancelled it from cancel()'s handler,
both posted to the executor it was given, so on a multi-threaded io_context a cancel raced a
rearm (Dagda's TSan, 2026-11-29 and 2026-12-01, through every call watchdog). The wait now makes
its own strand over that executor for its timer; its task is still posted to the executor itself.

Fixed: a node program's drain step's `done` posted to the helper's io context, so one called from
another thread could still be inside that post as the helper destroyed the context, and one called
after the deadline or after `run_node_program` returned touched what was gone (TSan, 2026-12-01).
`done` now counts under the drain's own lock and touches nothing once the drain is over; it is safe
from any thread at any time.

No RSA (0.12.3, carried on; the maintainer's rule, 2026-11-30: no RSA except where an external
system forces it). `identity::verify_rs256` is removed. A `TlsTuning` list cannot bring RSA back:
`rsa_free_cipher_rule` is appended to the caller's cipher list, and signature algorithms naming RSA
are refused. The connector refuses RSA under every `ServerVerify` mode, `record_only` and `none`
included, by the chain the server presented and the chain as built. `ClientTls::allow_rsa`, off by
default, takes an RSA server on that one connection, for an external system that forces it and
cannot change; a listener has no such option.

Now the caller's (current values as defaults): `SessionLimits` through `ClientOptions` and
`ServerOptions` (never passed before); `Invocation::environment`, `search_path`, `output_mode`,
`kill_group_on_exit` and a nice of -20 to 19; `ProgramSpec::stop_signals`, `reload_signals`,
`second_signal_hard_stop`, `ignore_sigpipe`, and the node program's settings bounded by what a timer
holds; `cluster.*_ms` past a day; `config::Reader::secrets_name`; `NodeConfig::roster_limits`
(`RosterLimits`, with `RecordLimits` for every record decoded, and `net::Credentials::record_limits`
in the handshake); `Credentials::speak` and `NodeConfig::wire_versions`;
`cluster.agree.notice_ceiling` (`Agreement::set_notice_ceiling`, both ends);
`NodeConfig::telemetry_persistence` (a file past it keeps its newest); `NodeConfig::event_kinds`;
`AsyncSink::OnFull::block`; the UPnP response bound; the retained-memory ledger's foreground and
loader reserves may be 0; `agree::Agreement::Tuning` (`NodeConfig::agreement_tuning`,
`cluster.agree.*`): the first round and its doublings, the retry jitter, the notice and page
waits, found()'s window, the catch-up batch, the fast path's entries (now forgetting the oldest
first, where it was cleared whole) and how many moves a `Registers` call follows. The hybrid
clock's ceiling reserve follows `max_ahead` (two fifths of it, `HybridClock::reserve()`), where
it was 2 s whatever `max_ahead` was; a `max_ahead` of zero or less is refused.
`net::PeerSocketOptions` (`ServerOptions::socket`, `ClientOptions::socket`, `PathsConfig::socket`,
`NodeConfig::peer_socket`, `cluster.tcp.*`): Nagle, keepalive and its timings, and the congestion
control by name, or none; `ServerOptions::reuse_address` and `backlog` for the listening socket.
`net::OutboundLimits` (`SessionLimits::outbound`): calls awaiting replies, the queue's messages
and bytes, the small-message reserve, and what a best-effort notification waits behind;
`ServerLimits::ordered_control_share`, the ordered queue's share kept for control work (a quarter);
`ClientOptions::ping_attempts`, `ping_attempt_floor`, `ping_retry_pause` and `max_reroutes`
(`NodeConfig`, `cluster.ping.*`, `cluster.reroutes`); `Fanout::Hooks::warm_on_miss`
(`NodeConfig::channel_warm_on_miss`, `cluster.channels.warm_on_miss`), the warm-up ping a publish
sends on a miss; `ListenerConfig::reuse_address`, `reuse_port`, `v6_only`, `backlog` and
`stop_wait` (stop_accepting()'s 5 s); `identity::HardeningOptions` for `harden_process()`, core
dumps and attaching chosen apart; the mode a durable file is made with (`durable_replace_file`,
`durable_create_file`; 0600 by default); node settings for `NodeConfig`'s timings and sizes
(`cluster.dead_after_ms`, apart from the heartbeat's six beats, and fifteen more: docs/config.md);
the node's own pacing, each fixed before (`NodeConfig::telemetry_floor`, `telemetry_gossip_every`,
`telemetry_gossip_records`, `telemetry_min_ttl`, `roster_flush_every`, `cpu_report_every`,
`thread_restart_backoff`, `thread_restart_backoff_max`, `clock_probe_deadline` and
`certificate_warning`, with `cluster.*` settings); `ProgramSpec::drained_exit`,
`drain_timeout_exit` and `hard_stop_exit`, the node program's exit codes (0, 0 and 1); `status::ThreadCpuThresholds` (hot 10%, recovered 5%, repeated each minute, idle 1%), for a
`ThreadCpuReporter`, `NodeConfig::thread_cpu` and `ServerLimits::thread_cpu` with
`cpu_report_every`; `BufferPool`'s reuse factor (a held buffer answers a take of half its size or more;
`NodeConfig::transfer_buffers_reuse_factor`); `fit_to_limit`'s floor
(`NodeConfig::memory_limit_floor_bytes`, 1 MiB); `TelemetryPersistence::boot_skew`, how far behind
a new boot's record may be (a minute); the external address lookup's service
(`ConnectivityConfig::ExternalIp::host`, `checkip_external_ip(..., host)`, `cluster.external_ip.*`);
UPnP's mapping description (`Upnp::description`), replacing a stale mapping this node made
(`Upnp::replace_own`, off; `Gateway::Mapping::description`), and a `UpnpGateway`'s protocol, TCP
or UDP; `reach::PunchOptions` for `simultaneous_open` (a connect's wait, the pause between), and
`PathsConfig::punch_attempts`, `workers` and `observers` (`NodeConfig`, `cluster.punch.*`,
`cluster.paths.*`); dannan-node's `io_threads` and `echo_deadline_ms`, its telemetry at the heartbeat only
when `cluster.telemetry_ms` is not given; `DANNAN_CI_JOBS` for `tools/ci.sh`; `dannan-custody
--passphrase-env VAR`, custody under a passphrase as well as a credential; `NodeConfig::session_limits` passes `SessionLimits` to
the node's client and server.

### Adopting 0.13.0

First, because nothing fails at compile time: decoding is lenient by default
now, so every decoder call that parses what a client sends needs its old strictness asked for.
Pass `encoding::Strictness::canonical` to the base64, base64url and base32 decoders and
`MalformedEscape::refuse` to percent-decoding wherever a value must have one spelling or a
malformed escape must fail: tokens, HTTP Basic credentials, form bodies, query and path escapes,
topic scopes, base32 TOTP keys (Lugh needed it at eleven call sites). Then: set `fail_in_backoff`,
`refuse_unreachable_cluster` or a CPU target if you relied on the old behaviour; drop
`verify_rs256`, and set `ClientTls::allow_rsa` only on a connection to an external system that
forces RSA. Set the same
`roster_limits.records` and notice ceiling on every node of a cluster.

## 0.12.4: a stream channel keeps its order when a replay and a new frame settle together

A patch: the ABI is 0.12.3's.

Fixed: a stream channel settled which frames were ready under its lock, but posted them to the
subscriber after releasing it. When a gap's replay and a newly arrived frame settled at the same
moment, their posts interleaved and the subscriber saw them out of order (hosted CI on 0.12.3:
1, 2, 5, 3, 4), breaking the stream's promise. Settled frames are now posted under the lock, as
an ordered channel's always were (0.11.1), so they reach the subscriber's strand in the order
they settled. Found by hosted CI on 0.12.3; not new in it.

Test only: the scheduler's deferred-answer test waits for a refused hold's count, which the
handler takes after `Answer::hold` has already sent the 503.

Adopting 0.12.4: move a pin from any 0.12.x; nothing else changes.

## 0.12.3: no RSA anywhere

A patch: the ABI is 0.12.2's (three functions added, none changed).

RSA-2048 may have been broken, so the stack takes no RSA, from anyone, with no option to take it
back (the maintainer, 2026-11-30). The cluster wire, its signatures, custody and key exchange
never used RSA (X25519, AES-GCM, ES256, Ed25519); what did:

- The cluster's CA. A node took any CA certificate as `NodeConfig::ca_certificate`, so a CA
  made outside Dannan over RSA, of any size and hash, was trusted for every handshake, while
  its revocations, verified only as ES256 or Ed25519, could never take effect. Now
  `identity::check_node_certificate` refuses a CA or node certificate whose key is neither
  ES256 nor Ed25519: a node refuses at construction, a handshake refuses the peer. A cluster
  `dannan-ca` made is unaffected.
- `identity::verify_rs256` (WebAuthn's RS256) is false for every input; it goes in 0.13.0.
- TLS, both ends (`listen::StreamListener`, `listen::StreamConnector`): no static RSA key
  exchange and no RSA-authenticated suite, only ECDSA, Ed25519 and Ed448 handshake signatures,
  and a chain as built refused if any certificate in it, the trust anchor included, has an RSA
  key or signature, so a factored RSA root vouches for nothing. `listen::Certificates` refuses
  at load a chain or a client bundle holding such a certificate, naming the path; under
  `ClientCertificates::optional` such a client chain ends the handshake. Added
  `identity::free_of_rsa`, `identity::refuse_rsa` and `identity::verify_without_rsa`, which do it.
- `reach::checkip_external_ip` asks https://ipv4.icanhazip.com/ (ECDSA to Google Trust Services'
  ECDSA root): checkip.amazonaws.com is RSA from end to end.

Adopting 0.12.3: move a pin from 0.12.0, 0.12.1 or 0.12.2. Reissue a cluster CA made outside
Dannan over RSA with `dannan-ca`; replace an RSA server or client certificate, or one under an
RSA CA, with an ECDSA or Ed25519 one; drop RS256 passkeys. A server Dannan connects to must
present an ECDSA or EdDSA chain to an ECDSA or EdDSA root: most public servers still present
RSA and will be refused.

## 0.12.2: the transfer-buffer pool keeps a large block over small idle ones

A patch: the ABI is 0.12.1's.

Fixed: at its bound, `sched::BufferPool` freed whatever buffer was given back, so during Dagda's
repair, with the pool full of idle 256 KiB frame buffers, each 16 MiB extent given back was the
one freed, and glibc kept it in an arena for good: memory beyond the pools climbed by 16 MiB a
round. Now a buffer given back displaces idle smaller ones, smallest first, when together they
make room for it (counted as `freed_bound`); otherwise nothing held is touched and the returning
one is freed as before. Dagda's memory gate passes 16 of 16 on it (4 to 8 of 16 before), memory
beyond the pools flat across its rounds. 0.13.0 carries it too.

Adopting 0.12.2: move a pin from 0.12.0 or 0.12.1; nothing else changes.

## 0.12.1: a call's watchdog counts from the call, not from its arming

A patch: the ABI is 0.12.0's.

Fixed: 0.12.0's call watchdog counted its first wait from when it armed, which is after its call
is handed to the session; a stepped test clock moved in that gap (the request already at the
peer) put the first stall notice or no-progress deadline a whole interval late. It counts from the
call's own last progress now, and a check already due runs at once. On the real clock the gap is
microseconds; with a stepped clock it failed `Journal.ATypesOwnNoticeReplacesItsLanes` in 0.12.0's
arm64 package build, so 0.12.0 has packages for x86-64 only and 0.12.1 is its arm64 release too.
Proven by the code's construction (the maintainer's ruling, 2026-11-24); a test that moves the
clock exactly in that gap needs a new ClientOptions seam, which changes its layout, and comes
with 0.13.0.

## 0.12.0: readiness and health, the node-program helper, limits, passwords, a process runner, and documentation

A new minor: the ABI changes, so move a pin from 0.11.x to 0.12.0 in one step. The library
package is libdannan0.12. The first release under the documentation gate: everything it adds or
changes is documented in the API reference (`-DDANNAN_BUILD_DOCS=ON`, the `docs` target) and the
guides in docs/guide/.

Added:
- Readiness and health (item 7): `status::Readiness` gains a node's health after startup, the
  worst of the operator's drain and every check a hosted system pushes (`set`, with an optional
  valid time after which a silent check reads not ready), `checks()` ordered by name, and
  `on_change` posted. The node checks its clock, its ledger's headroom and its certificate's
  expiry, and its record advertises its health (`dannan.health`) once a worse one has held for
  `NodeConfig::health_hold` (10 s); draining and recovery at once. `status::health_of` reads a
  peer's. Placement demotes draining, then not ready, nodes behind the healthy ones while there
  are enough of those (`Scheme::ignore_health`, or rendezvous's argument, turns it off).
- The node-program helper (item 14): `supervise::run_node_program`, a node binary's main: one
  reader for `cluster.*`, `log.*`, `node.*` and the program's own settings, a default file,
  `--help`, `--version` and command words, configure, before_start and prepare hooks, io threads,
  the drain on SIGTERM or SIGINT within `node.drain_ms`, a second signal stopping at once, SIGHUP
  reloading, `Program::stop()` and `node.seconds`, `node.status` lines, and the stack's exit codes.
  `add_listener_settings` and `listener_settings` name a listener's address, port and TLS paths
  alike in every program.
- Keyed limits (item 10): `listen::RateLimiter`, token buckets keyed by a caller's string with a
  wait for Retry-After and a hard bound on the keys.
- The stored password (item 11): `identity::make_password`, `verify_password`, `verify_decoy`,
  `needs_rehash`, and the PHC string (`to_phc`, `from_phc`): Argon2id, a 16-byte salt and a
  32-byte hash, costs out of bounds refused before any work.
- A process runner (item 23): `supervise::ProcessCommands`: no shell, a fixed environment, output
  bounded or to a file, a nice value, each run its own process group killed whole at its
  deadline, on cancel, on stop and as its leader exits; one posted Outcome.
- `contract::TimeWait`, and `TimeSource::watch` and `unwatch`: a source that says when it moves,
  so a wait on a stepped clock arms no timer while it stands (Dagda's stalls under TSan). A node's
  per-call deadline, its `after()` and each call's watchdog wait this way; `test::SteppedTime`
  watches.
- `WallClock::unix_us()` (Kvasir, for NOW(6)), defaulting to `unix_ms() * 1000`; the system clock
  and `test::SteppedWall` give real microseconds.
- `net::Answer::hold(bytes)`: what a deferring handler holds for its answer, charged to the ledger
  as `MemoryOwner::deferred_reply`; refused, a 503. `ServerLimits::max_deferred_per_peer`, a quarter
  of `max_deferred` by default (Macha).
- `SimNodes::prepare`, called on each node before it starts, so a hosted system registers its types
  in the simulation as on a real node (Mimir).
- Context's `readiness()` and `threads()` gain const overloads (Macha).
- The API reference by Doxygen, warnings as errors, and its CI job; the concept guides in
  docs/guide/; the examples in examples/, built and run with the tests.

Changed:
- `listen::Backoff`'s bound is hard: forgotten keys first, then the fewest failures, oldest first,
  so a flood of made-up names never evicts a real name's penalty.
- `agree::Agreement::found` has one deadline for the whole founding (the maintainer's ruling): with
  its genesis majority out of reach, a founding of 64 slots took a deadline per window of 16.
- An idle hybrid clock writes nothing: the constructor writes no ceiling, and `keep_ahead` follows
  the last stamp issued, never the wall (Lir's finding: every node rewrote it once a second). The
  first stamp after an idle spell raises the ceiling once on the write path.
- A call's watchdog checks when its deadline or next stall notice could be reached, rather than
  every quarter of it, and a finished call stops its watchdog at once.

Fixed:
- `identity::argon2id` derives from an empty password instead of throwing, so a sign-in that
  submits nothing is refused rather than thrown at (found by item 11's tests).

Adopting 0.12.0:
- Push your health as checks on Context::readiness() (`set` with a valid time on your status
  loop), and read a peer's with `status::health_of`. Placement now demotes draining and not ready
  nodes; set `Scheme::ignore_health` if you judge health yourself.
- A node binary's main becomes `supervise::run_node_program` and your root; drop your own reader,
  signals and drain.
- Replace your own rate limiter, password hashing and process runner with Dannan's.
- A test fixture's stepped clocks now notify: waits on them arm no timers.

## 0.11.1: an ordered channel delivery

A patch: the ABI is 0.11.0's.

Added: `net::Delivery::ordered`, at most once and in order per origin (Lir's MQTT 5.0 ordered
QoS 0, MQTT-4.6.0-6). Each origin's messages to each destination are numbered as a stream's;
the receiver delivers one only if it is newer than the last it delivered from that origin on
that channel, and drops a late one: nothing is held, refilled or asked for, and no replay
buffer is kept (open it with `replay_bytes` 0). Sent best effort, as notify is. A node on 0.11.0
refuses a publish of this kind.

Added: `test::sim::NetworkFaults::in_order`, links that delay without overtaking, as one
session does. Off by default; off, every seed replays as before.

Fixed: a payload the outbound queue dropped went to malloc, not back to the node's pool: a reply
to a cancelled request, a refused reply (its 503 sent instead), a refused request, a queued one
cancelled, one cancelled while partly written, and a reply or notification a closed session
would not send. Each 16 MiB one stayed in a glibc arena, about one a round in Dagda's repair
case (its trace of 0.11.0). They all go back to the pool now.

Added: `sched::BufferPool::bound()` and `floor()`, inline, so a host sizes its own windows to
fit inside the node's pool (`Context::buffers()`): Dagda keeps its repair window under the
bound, so what it gives back is kept, not freed.

Adopting 0.11.1: open a channel with `Delivery::ordered` where messages from one origin must
arrive in the order published and a lost one may be lost; a simulation of a live session sets
`faults.in_order`.

## 0.11.0: transfer buffers, node settings, streams, JSON and the clock rules

A new minor: the ABI changes, so move a pin from 0.10.x to 0.11.0 in one step. The library
package is libdannan0.11.

Added:

- `sched::BufferPool`, the node's pool of large transfer buffers, as `Context::buffers()`
  (`std::shared_ptr`, safe to give back to from any thread, after the node has gone too). A
  block of an extent's size is reused rather than freed: glibc's mmap threshold slides past the
  first large free, and every later block stayed in a per-thread arena (Dagda's repair case held
  400-620 MiB against 6 MiB in use). Bounded (`NodeConfig::transfer_buffers_bound`, 256 MiB) and
  charged to the ledger as `MemoryOwner::transfer_buffers`. Dannan's sessions take from it and
  give back: a frame's opened bytes, a joined message, a written payload, a served request's
  payload once a handler that answers by returning has returned.
- `dannan/config/node_settings.h`: the node settings every node binary takes, under `cluster.*`
  (key, bootstrap, state, name, domain, relay, listen.*, heartbeat_ms, path_class, punch_ms,
  reprobe_ms, custody.*, identity.*): `add_node_settings(reader, prefix)`, `node_config(settings)`
  and `node_revocations(settings)`. docs/config.md lists them.
- The stream carrier (for Lir): a Stream's bytes go through a `Carrier`, a socket or an in-memory
  pipe that behaves as a TCP connection (`listen::memory_pair`, with stall, resume and sever);
  `StreamListener::inject` serves an injected connection through its own accept path;
  `test/fixtures/sim/streams.h` dials inside the simulation.
- `dannan/json/json.h`: JSON through Boost.JSON, its compiled part carried once in libdannan;
  `to_bytes` and `parse`, int64 and uint64 kept apart (Lir).
- The clock rules (item 6): each node measures every peer's clock offset on the heartbeat
  (message types 27 and 115), and one past the bound against more than half of the agreed roster
  stops issuing hybrid-clock stamps (`ClockOutOfBounds`) until it is back.
- `identity::aes_gcm_seal_into` and `aes_gcm_open_into`, in place or apart, a bad tag zeroing the
  output (Dagda's single-buffer object paths).
- `Outcome<T>::failure(fault, message, evidence)`; `Fault::cancelled`, after `failed`.
- `NodeConfig::liveness_time`: what a node's links judge liveness on, so a test may step `time`.
- The TSan suppressions are installed with libdannan-dev, and `DANNAN_TSAN_SUPPRESSIONS` names
  their path, installed or fetched.
- `ClientStats::dials_joined`.

Changed:

- dannan-node takes the shared node settings: `--cluster-key`, `--cluster-state`,
  `--cluster-listen-port` and so on, as `DANNAN_CLUSTER_*` variables, its file named by
  `DANNAN_CONFIG`. Its own `--status-ms`, `--echo-ms`, `--seconds`, `--init-custody` and
  `--show-identity` are as they were.
- A reassembled message holds exactly its size (a 16 MiB + 36 B message held 32 MiB).
- `timed_out` reads "the outcome is unknown, and a write may yet land".

Fixed:

- A relay circuit end that closed while its session to the relay was gone dropped its close, and
  the circuit and the far end stayed: the close now goes by CONTROL.
- A punch that crossed (connected to its own port, seen where nodes share a host) was final; it is
  tried again from fresh ports, up to three times through one broker.
- A starting node dialled a peer's CONTROL lane twice, by address and by id, and a call could find
  no route while the loser was retired: one dial is shared.
- A child process's deadline under a millisecond away read nothing (test fixture).

Adopting 0.11.0:
- A `switch` over `Fault` needs a case for `cancelled`.
- A node binary drops its own reading of the node settings for `add_node_settings` and
  `node_config`, its operators renaming keys to `cluster.*`.
- A hosted system with large buffers takes and gives them through `Context::buffers()`.
- A TSan run passes `suppressions=${DANNAN_TSAN_SUPPRESSIONS}`.

## 0.10.2: a request whose reply throws leaves nothing held; SteppedTime takes a poll

A patch: the ABI is 0.10.0's.

Fixed: a request whose reply could not be sent, a throw past the scheduler's run, left its worker's
mark set. The supervisor restarted the worker, but the peer's later ordered requests, or every
background request once the background share was used up, waited with the workers idle. Each mark
is now cleared however the run ends.

Added: `test::SteppedTime(poll)`, the real time a waiter on it waits before looking again (5 ms, as
before, by default). At 5 ms a frozen stepped clock with thousands of waiting calls, each with
its watchdog, starved a shared io_context under TSan (Dagda's stalls). At 250 ms they were gone.

Adopting 0.10.2: a fixture that wraps SteppedTime only to coarsen `wake_within` can drop the
wrapper for `SteppedTime(std::chrono::milliseconds(250))`.

## 0.10.1: a node's stop waits for a scheduled step; MemoryStore::each_held

A patch: the ABI is 0.10.0's, so a host built against 0.10.0 loads it.

Fixed: with a schedule (`NodeConfig::schedule`, the simulation's), a step that had passed its
check before the node stopped ran on while the node was destroyed. Hosted CI's TSan on 0.10.0
caught a roster step writing to a freed path. The stop now waits for a step already under way,
once it has released what that step might wait on. A node without a schedule was not affected.

Fixed: `tools/ci.sh install-debs` replaced the caller's `DEB_BUILD_OPTIONS` with `nocheck`, so a
caller's `parallel=1` was lost and the build ran on every CPU (Mimir's container, 1.5 GB on one
core, had its compiler killed). The caller's options are kept, with `nocheck` added.

Added: `agree::MemoryStore::each_held(slot, after, visit)`, the names a slot holds a value for,
in the order of their bytes, from strictly past `after`, until the visitor returns false (Mimir's
ask). Pages by the last name given, so a name removed between pages skips no other.

Adopting 0.10.1: a hosted system that keeps an in-memory acceptor store only to list what a
slot holds can drop it for `MemoryStore`. A test that worked round a node's stop racing its
scheduled steps can drop the workaround.

## 0.10.0: the Cluster Stack's first minor

A new minor: the ABI changes, so move a pin from 0.9.2 to 0.10.0 in one step (TODO/2026-11-20-stack-plan.md,
the first of three). Added:

- `contract/completion.h`: the stack's callback vocabulary. `Completion<T>` posts one answer to
  the caller's executor, never inline, by its deadline on a steady timer or an injected
  schedule; `Outcome<T>` with one `Fault` kind for every hosted system (none, not_found,
  conflict, duplicate, invalid, refused, unavailable, timed_out, failed). `contract/ack_level.h`:
  the four ack levels in order, with their standard names.
- `status::SwappableSink`, a root's sink from its first line with a lock-free filter and a
  race-free swap; `ScopedLogger::emit`, past the filter. `test::RecordingSink` keeps scopes.
- `agree::MemoryStore`, the production in-memory acceptor store.
- `dannan::testing`: the fuzz harness (`smoke`, `mutate`, `replay`, `run_all` on SplitMix64) with
  the simulation's checkers, installed with `fuzz/fuzz.h`; `dannan::sim_checkers` now names the
  checkers in a fetched build too.
- `RetryPolicy::unbounded(initial, ceiling)`, a policy that never parks.
- `identity::RandomId<Tag>`, a random 16-byte id, one type per kind.
- `identity::sha1` and `hmac_sha1`, for Valkey script ids and TOTP only.
- `identity::durable_create_directories` and `durable_sync_directory`; `durable_replace_file` and
  `durable_create_file` take the mode of the directories they make (0700 by default, as before).
- `encoding/base.h`: base64, base64url (padded or not), base32, exact decoders into any buffer
  (a secret into `SecureBuffer`), and `utf8_length`, `valid_utf8`, `printable`. `hex` and `unhex`
  move here; `identity::hex` and `identity::unhex` forward to them.
- `tools/ci.sh install-debs <tag>`: a dependant's CI builds and installs a release's packages in
  one step.
- `CODE_OF_CONDUCT.md`, the Contributor Covenant 2.1.
- `DANNAN_SANITIZE=address|thread`: instruments every target Dannan builds, fetched or not, and
  carries the flags to what links `dannan::dannan` in the build tree, so a consumer's sanitizer
  build never links an uninstrumented Dannan. `tools/ci.sh asan` and `tsan` build through it and
  check the library carries the runtime's symbols. `docs/building.md` has every option.

- `HlcClock::admit(stamp, peer)`, the one check a receiver makes of a peer's stamp, with an
  `AdmitVerdict` (admitted, ahead, self_out_of_bounds) and a reason; `issuing()` and
  `set_out_of_bounds()`, while which `now()` throws `ClockOutOfBounds` at once.
- Clock probes (message types 27 and 115) on each heartbeat measure every peer's clock offset,
  NTP-style. `Nodes::clock_offset(node)` reads it; `Nodes::clock_in_bounds()` is false while this
  node's clock is past `NodeConfig::clock_offset_bound` (two seconds) against more than half of
  the agreed roster, itself counted at zero, and then it issues no hybrid-clock stamp. A 0.9 node
  answers a probe with an error and gives no sample.

Changed:

- The hybrid clock's `max_ahead` defaults to five seconds, from one minute (`NodeConfig::
  hlc_max_ahead` too): a stamp more than five seconds past this node's wall is not merged.
- A change to a node's own record (endpoint, capabilities, path class, candidates) is stamped
  past the last change, as adverts were, so a wall clock stepped back no longer hides it from peers.
- `listen::Prefix::parse` refuses host bits set past the length ("10.0.0.1/8" is now an error
  naming it, where it was read as 10.0.0.0/8 before) and a length that is not plain digits; an
  IPv4-mapped prefix or bare address is read as the IPv4 one, which `contains()` could never
  match before. `Prefix::to_string` and `listen::unmapped` are added.
- `fuzz_smoke_test` draws its inputs from SplitMix64, so they differ from 0.9.2's (the same on
  every standard library now).
- Fixed: an `Agreement` that went while a change still retried leaked its core, its served spaces
  and their stores, which held one another (Mimir's LeakSanitizer report on 0.9.2). Its end now
  closes each space, refusing what is queued, and a store's completions hold nothing of the space.
  `unserve` closes its space the same way.
- Fixed: a keep that a store completed after its `Agreement` had gone published the slot advert into
  the node's freed roster and answered the peer through the freed node (Mimir's ASan report on
  0.9.2). Once the `Agreement` has gone, nothing reaches the owner: no answer, no advert, no call.
- The library package is `libdannan0.10`. The README is about installing and using Dannan;
  why it exists and what it does moved to `docs/overview.md`.

Adopting 0.10.0: what a dependant can now delete or replace in its own code, and what to check.
Each is one home in the stack, so a copy kept elsewhere breaks the no-duplication rule.

- Your own callback result types, error enums or "posted, never inline" helpers: replace them with
  `Completion<T>` and `Outcome<T>` (`contract/completion.h`), and your ack-level names with
  `contract/ack_level.h`.
- A logger that drops lines written before the real sink is set, or swaps its sink under a lock:
  use `status::SwappableSink`. Tests that capture log lines by scope: use `test::RecordingSink`.
- An acceptor store kept in memory for tests or a single-node mode: use `agree::MemoryStore`.
- Your own fuzz driver, mutator or corpus replay: register targets with `dannan::testing`, and run
  them through `dannan::fuzz::smoke` in your own test binary. Your own copies of the simulation's
  checkers: link `dannan::sim_checkers`, now available in a fetched build too.
- A retry loop written by hand because `RetryPolicy` parked after its failure budget: use
  `RetryPolicy::unbounded(initial, ceiling)`.
- Your own 16-byte random ids: use `identity::RandomId<Tag>`, one type per kind of id.
- SHA-1 or HMAC-SHA1 code, or a dependency for it (Valkey script ids, TOTP): use `identity::sha1`
  and `identity::hmac_sha1`.
- `mkdir -p` plus fsync written by hand: use `identity::durable_create_directories` and
  `durable_sync_directory`.
- base64, base64url, base32, hex or UTF-8 checks of your own: use `encoding/base.h`, decoding
  secrets straight into a `SecureBuffer`.
- A CI step that builds Dannan's packages itself: replace it with `tools/ci.sh install-debs 0.10.0`.
- Sanitizer builds: build Dannan from source with `DANNAN_SANITIZE=address` or `thread`
  (`docs/building.md`), never against the Debian package, and check the library carries the
  `__asan_` or `__tsan_` symbols.
- Check: anything that parses an allow-list prefix with `listen::Prefix::parse` and wrote "a.b.c.d/n"
  with host bits set now gets an error. Write the network address instead.
- Delete: any teardown ordering you added to keep an `Agreement`, or the node under it, alive until
  your store's completions had run (posted turns before `node.reset()`, a store kept past the
  node). Both lifetime faults are fixed, so a store may complete after the node has gone.

Dependencies are unchanged: Boost 1.83 or later (Asio, headers only), OpenSSL 3 and yaml-cpp 0.7 or
later, Debian 13's own versions. No dependency moved in this release; reading their newer releases
against Dannan's code is planned work for the next.

## 0.9.2: an advert reaches a peer met after it was set

Fixed: an advert set before a node had met a peer, as when a hosted system advertises at
start while its bootstrap connection is still being made, was pushed to no one, and the peer
kept the older record the session's handshake carried until its own next exchange, a whole
heartbeat later (Lir, on 0.9.1). A node now sends its current record to each peer it meets
directly for the first time. `Nodes::advertise` with a deadline still answers only for the
peers known when it is called.

The ABI is 0.9.0's.

## 0.9.1: an advert change never ties a copy of the record already sent

Fixed: an advert set or cleared in the same millisecond as a gossip reply or handshake that
had carried the record before it got the same stamp, with new content, and a peer holding that
copy refused it, keeping only a newer stamp. `Nodes::advertise` and `Channels::subscribe` with a
deadline reported such peers as missed ("the peer holds an older record of this node"), and the
interest an advert carried could reach them only at the next change, so a message published
after a subscription was acknowledged could be lost (Lir, on 0.9.0). A change is now stamped
after every copy of the record already handed out.

The ABI is 0.9.0's.

## 0.9.0: agreement, the simulation harness, one file system, the hybrid clock

A new minor: the ABI and some of the API change (below). Move a pin from 0.8.x in one step.

**Agreement** (`Context::agreement()`, `dannan/agree/`): leaderless per-key agreement,
CASPaxos-shaped, over a caller-named replica set and slot (`max_slots` 8192): `change()`,
`change_deltas()` (deltas, a declined change, summaries, repeatable), `read()` with no accept,
`forget()`, `catch_up()`; reconfiguration between replica sets, the fast path checking ballot
and summary, value-less prepare. Acceptor state lives behind the hosted system's
`AcceptorStore` (`load`, `keep` answering `Kept{kept, need_whole}`, `value` answering
`Fetched{bytes, past}`, ancestry optional). After the review against the paper: a change is
never applied twice (ancestry, and `Outcome::unknown` when a retry cannot tell, failing
closed); a change naming several names in one slot is refused until atomic commit lands
(0.10.0); the round timeout is `agree::first_round`, doubling.

**The simulation harness** (`dannan/test/fixtures/sim/`, installed; link
`dannan::sim_checkers`, define `DANNAN_TEST_TEMP_ROOT` for `SimNodes`): a seeded world on one
thread; whole nodes in it (`SimNodes`, `host`, `restart(i, Wipe)`, `NodeClock` skew and drift,
`SimNetwork::partition` and `heal`) through `NodeConfig::schedule`, `NodeConfig::transport`
and `NodeConfig::fresh_id`; the worker pool on the schedule; clients as actors; and the
checkers: linearizability (Wing-Gong with Lowe's memo, models over groups of keys),
transactions by isolation level (Adya's cycles over list-append histories, with session or
real-time order), convergence for merge classes, durability per acknowledgement level.

**One file system** (`dannan/storage/file_system.h`): `FileSystem` and `File` returning
`Result` with the errno's class (`no_room`, `absent`, `io`, `exists`, `denied`, `busy`),
`or_throw()`, `list` with type and size, `stat`, `link`, `sync_directory`, `sync_all`,
`space`, an exclusive `lock`; POSIX by default, and `test::sim::Disk`, which crashes, lies,
tears and fills as a seed says. `durable_replace_file`, `durable_create_file` and `StateLock`
go through it.

**The hybrid logical clock** (`Context::hlc()`, `dannan/contract/hlc.h`): one per node,
48-bit milliseconds and 16-bit counter, big-endian on the wire, lock-free, never reissuing a
stamp across a restart (a persisted ceiling: the sealed counter `dannan/hlc` with custody, a
durable file without); `NodeConfig::hlc_max_ahead`, one minute; its counts and each peer's
skew on `Diagnostics::hlc`.

Also: `Nodes::advertise(key, value, deadline, executor, done)` telling who holds an advert
(`membership::Pushed`), and `Channels::subscribe` with a deadline (Lir's SUBACK hold).

Fixed: the 0.8 ledger's double free (Lir's TSan report); a durable write that made its
directories synced only the file's own, so a crash could lose a new directory and the file
in it (found by the simulated disk); a stopped node no longer runs what it had booked.

**Changed, for a caller moving from 0.8.x:**
- `CallOutcome::peer` is a `std::shared_ptr<const NodeRecord>`, null when no reply came: one
  record per session, no longer copied into every call (Dagda's profile).
- `net::InboundHandlers::request` takes that pointer; `RequestScheduler::submit`
  takes it too, with an overload that copies a record.
- `WorkerPoolConfig` has `schedule`; `NodeConfig` has `schedule`, `transport`, `fresh_id` and
  `hlc_max_ahead`; `Context` has `hlc()`; `Diagnostics` has `hlc`. Each defaults to 0.8.5's
  behaviour.
- `durable_replace_file`, `durable_create_file` and `StateLock` take a `FileSystem&`,
  defaulting to POSIX; `NodeIdentity` and `TelemetryStore` take an optional fresh id.
- Unchanged in shape: `listen::Backoff`, `StreamListener` and `Stream::start_tls` and
  `start_tls_unanswered`, `ClassGates`, `WorkerPool`'s interface.

**Moved to 0.10.0** (no stack project needs them yet): DTLS and UDP for `dannan::listen`;
the peer-witnessed high-water mark; atomic commit across replica sets (and several names in
one slot); loader promotion at the peer; the fuzz harness exported.

## 0.8.5: a sign-in's back-off, and a node destroyed after its io stopped

`listen::Backoff` (`dannan/listen/backoff.h`, header-only): failed sign-ins per key (a
principal, a source address), answered with a growing wait rather than a lock, so knowing a
user's name cannot lock them out. Some free failures, then a wait doubling up to a ceiling,
forgotten after an idle time; keys bounded by pruning the forgotten; on injected time;
thread-safe. Ask it before any costly check. Lugh's, moved into Dannan so Lugh and Kvasir
link one copy.

Fixed: a node stopped while its io ran, then destroyed after the io had stopped, hung in its
client's and its server's second stop, each of which posted to the stopped io and waited for
it (Louhi). A second stop now waits only for what is still in flight.

The ABI is 0.8.0's.

## 0.8.4: StartTLS with no answer, a stoppable wait for node events, and a deferred answer's slot freed in time

`Stream::start_tls_unanswered(done)`: StartTLS for a protocol that sends no answer, where
the client begins its handshake right behind its request (MySQL's SSLRequest, then its
ClientHello: Kvasir). Nothing is written and the bytes already waiting are taken as the
handshake. Every other check of `start_tls` stands: certificates present, once only,
nothing queued by `send()`. The hosted system must have read exactly the request.

`NodeEvents::wait_for_change(seen, timeout, std::stop_token)`: returns when the total
moves, when the token is stopped, or at the timeout; `milliseconds::max()` waits with no
timeout. A component's stop ends its wait at once, with no polling and no artificial kind
(Macha, whose NodeEvents become Dannan's).

Fixed: a deferred `Answer` sent its reply before giving back its `max_deferred` place and
bytes, so a caller that asked again at once could be refused as overloaded. Found by ASan
in hosted CI.

The ABI is 0.8.0's.

## 0.8.3: connecting out, and RS256 for WebAuthn

`dannan::listen`'s outbound side, `StreamConnector`: connects over TCP or TLS and hands
up the same `Stream` an accepted connection is, so a protocol's framing serves both ends
(Lir's MQTT client library, Lugh's publisher and HTTPS exchange, Mimir). One deadline on
the injected time covers resolution, connection and the handshake, a resolver that never
answers included; `done` is told once with the stream or why. TLS: `ClientTrust` reads
the CAs once (a named bundle, or the system's default file), so a bad bundle is found at
start and no handshake reads a file; the server's name is checked with no partial
wildcards, an IP literal against the certificate's addresses with no SNI, a trailing dot
allowed; a client certificate may be offered; there is no option that turns verification
off. TCP_NODELAY is on. `Stream::peer_certificate()` names the other end's certificate at
either end.

Identity: `verify_rs256(n, e, message, signature)`, RSASSA-PKCS1-v1_5 with SHA-256 under a
COSE RSA key (Lugh's WebAuthn), verify only: a modulus outside 2048 to 8192 bits, an even
or small exponent, or malformed input is false, never an exception.

Fixed: a sealed counters test that altered nothing one time in 256.

The ABI is 0.8.0's.

## 0.8.2: placement copies only its answer, and a listener's key is refused for what is wrong with it

Placement: `Nodes::placement` takes one copy of the roster and narrows it in place,
and `placement::by_capacity` ranks pointers into it, copying each record (adverts
and all) once, into the answer; before, one call copied every record about five
times. The fallback order hashes each node once rather than at every comparison.
The answers are the same. Measured by Dagda on a Pi 5 (200 files of 64 KiB, two
nodes): the placement copies are gone from the profile, and CPU per run is
unchanged within its spread, so this is no speed-up on that workload.

`dannan::listen`: a key that is not the chain's leaf's is refused as "not the key
of" the chain, not as "not a PEM private key", which OpenSSL's own pair check had
made it. A passphrase is never asked for: an encrypted key is refused as one,
where OpenSSL's default would prompt on a terminal and fail under systemd.

The ABI is 0.8.0's.

## 0.8.1: public sockets send at once, and a listener stops from anywhere

`dannan::listen`: every accepted socket sends at once (TCP_NODELAY), so a public
protocol's small packets never wait on Nagle behind the peer's delayed ACK, which
cost an MQTT PUBACK about 40 ms. `Stream::set_no_delay(false)` turns Nagle back on
for a stream; `Stream::no_delay()` reads it on the stream's executor.

`StreamListener::stop_accepting()`, and so `stop()` and the destructor, no longer
hang. It waited without a bound on the acceptor's strand, so it never returned
from a handler on a one-thread io context (a signal handler's place), after the io
context stopped (a node's usual teardown), or on one that never ran (a failed
start). Nothing is handed up once it returns; from a thread outside the io context
it still closes the acceptor first, waiting at most five seconds.

Stated: under optional client certificates a hosted system checks `verified`, not
only that a certificate is present.

The ABI is 0.8.0's; the ABI check now leaves out the standard library's template
instances, which a host instantiates itself.

## 0.8.0: work by class, a public listener, and counters that only go up

Scheduling: `sched::WorkerPool` runs tasks on supervised threads by work class
(control, foreground, loader, speculative). Each class has a bounded queue that
refuses at once with its reason, a cap on how many run, and workers held back for
the classes above. A queued task whose deadline passes, or that is cancelled, is
dropped and its caller told; tasks may own what cannot be copied. Loader and
speculative work is paced by `sched::ClassGate`, one per class per node, which a
long-running loop holds and every pool runs through, so a class never takes more
than its share. A background task rests by the CPU time it used while the rest of
the process is busy (`sched/cpu_pacing.h`, as Dagda's). The node owns the gates and
one pool (`Context::gates()`, `workers()`); a hosted system may run its own pool
beside it.

Public side: `dannan::listen`, the layer below a hosted system's protocols. It
accepts plaintext, TLS and StartTLS connections, and hands each up as a `Stream`
that Asio and Beast treat as any socket (`listen/beast.h` for the WebSocket). A
stream carries the peer, any client certificate with its chain verdict, and ALPN.
The listener adds:
- certificates that reload when the hosted system says, shared by its listeners;
- limits by listener, address and caller, all optional and bounded, with trusted
  proxies exempt by prefix;
- deadlines on injected time;
- a close that sends what was queued first;
- a stop in two steps, and systemd's sockets.
DTLS follows in 0.9.0.

Identity: counters that only go up, sealed beside custody (`Identity::counter`,
`advance_counter`, `advance_counters`, `note_counter`), for node-local state to refuse
a copy of itself restored from before. They refuse one directory restored alone, not
a whole state; the peers' witness follows in 0.9.0.

Memory: a hosted system waits on the node's budget for room, under a deadline on
the steady clock and a cancel flag (`Budget::acquire`, `wake`), and charges what it
holds to an owner of its own (`Budget::reserve(work, owner, bytes)`), which
`Budget::stats()` shows. An owner of Dannan's, or a wait without a deadline, is
refused.

Tools: `dannan-custody`, installed with a manual page, makes a node's key custody
under a systemd credential with the node stopped, printing the new root once for
`systemd-creds encrypt`, and shows the node's id and key once the sealed credential
opens it. Both refuse while a node holds the state; show writes nothing.

For hosted systems: a call refused or stalled by peer and type, and a bare peer, for
owners' tests (`NodeConfig::call_fault`, `test/fixtures/bare_peer.h`). A watch on one
advert's changes, rate-limited (`Nodes::watch_advert`). An asynchronous log stage that
never waits on its sink and counts what it drops (`status::AsyncSink`). Statics that
outlive a thread no longer leave it a destroyed clock. `DANNAN_BUILD_TOOLS=OFF` builds
the library alone. `dannan-bench calls` measures small messages: on one Pi 5 the call
path holds 12,000 calls/s at p99 under 1 ms. The ABI changes, so the library is
`libdannan.so.0.8` (`libdannan0.8`); a host is rebuilt once against 0.8.0.

## 0.7.0: an answer may come later, and a node knows its side of a split

Transport: a request handler may answer later, from any thread, holding no worker
while it waits. `Routes::bind_deferred` binds a handler that is given the request by
value and its `net::Answer`: it moves the Answer out, returns `Handled::deferred()`,
and gives it once, from a group commit's thread for example. An Answer dropped
ungiven refuses the call (500, "abandoned"), and deferred requests are bounded per
work class (`ServerLimits::max_deferred`, 4096) and keep their bytes charged until
answered. A handler bound the old way is unchanged. A deferring handler owns the
request, so it takes the payload without a copy.

Membership: `Nodes::partition()` says which side of a split this node is on, read
against the roster as last agreed: a majority only with more than half of it
reachable, so an even split is a minority. A node joins the agreed roster when it is
seen to join, and only `Nodes::retire()` (an operator's word) or an identity reset
takes it out, never absence. It is persisted beside the roster. `watch_partition`
reports each change. Nodes joined during a split can give both sides a majority: join
nodes to a whole cluster.

Fixes: a call cancelled before it is placed now completes at once, as its handle
says, rather than when its dial ends; "cancelled" means the caller stopped waiting,
not that the peer never acted. A call's `idle_for()` counts from when it was made,
its dial included. A request's timing is counted before its answer goes.

For hosted systems: `ClusterKey::from_master()` and the two cluster key labels, named
once; a const `Node::inbound()`; test ports from below every kernel's ephemeral
range; and a type is to be registered on every node that calls or answers it (said
on `Routes::add`). The ABI changes, so the library is `libdannan.so.0.7`
(`libdannan0.7`); a host is rebuilt once against 0.7.0.

## 0.6.0: the ABI is kept within a minor

Compatibility: from 0.6.0 a patch release keeps the ABI. The SONAME and the library's
package are major.minor (`libdannan.so.0.6`, `libdannan0.6`), and the CMake package
accepts any later patch of the minor it was asked for, so `find_package(dannan 0.6.0
CONFIG)` takes 0.6.0 and every 0.6 patch after it. CI compares every build's library
with its minor's last release by abidiff and fails on any change but an addition; an
ABI change waits for the next minor. A host's package depends on `libdannan0.6` at the
patch it was built with or later.

The promise starts at a new minor because the old SONAME cannot carry it. 0.5.0 to
0.5.5 were all `libdannan.so.0.5`, yet 0.5.4 changed the ABI: against 0.5.3 it removed
five functions, among them the old `reach::simultaneous_open`, and changed the type of
`NodeConfig::relay_drop_hook`. A host built against any 0.5 release, or 0.5.6's
`libdannan.so.0.5.6`, is rebuilt once against 0.6.0. The library's interface is
otherwise 0.5.6's.

Tests: a process started through the `ChildProcess` fixture no longer outlives a test
process that dies without running its destructors (a crash, an abort or SIGKILL).
Each child has a reaper that ends it when the test goes, and that never signals a
child already waited for.

## 0.5.6: Debian packages

Packaging: Dannan is packaged for Debian trixie on amd64 and arm64, for the
tomcully.com apt repository. `libdannan<version>` (for example `libdannan0.5.6`)
is the shared library, `libdannan-dev` the headers, the `libdannan.so` link and
the CMake package configuration, depending on exactly its own release's library,
and `dannan-tools` carries `dannan-ca`, `dannan-import-macha` and `dannan-version`,
each with a manual page. Debug symbols come as `-dbgsym` packages.

Compatibility: the SONAME is now the whole version, `libdannan.so.0.5.6`, where it
was the major and minor (`libdannan.so.0.5`). No release promises another's ABI
yet, so a host built against one release loads only that release, and two releases
can be installed side by side. The CMake package matches: `find_package(dannan
0.5.6 CONFIG)` accepts only that exact version, where any 0.5 was accepted before.
The library's code is unchanged from 0.5.5.

## 0.5.5: a stop cannot fall between a dial and its slot

Transport: `Client::dialled` read whether the client had stopped and took the
dialled session's slot in two separate sections, so a stop between them could leave
a route open. Both now happen in one section.

Level 0: a refused simultaneous open was retried every 0.2 to 2 ms, which hammered
a closed port with hundreds of attempts a second. The retry is now close at first,
widening to a 5 ms mean. Retry timing alone still did not let two ends meet reliably
on some Linux loopbacks, so a refused end now also listens on its punch port until
the open ends, taking only the far end's punch endpoint and what its listener has
queued.

## 0.5.4: a call on a session the peer retired ends at stop

Transport: a session the peer retired was dropped from the route tables untracked,
so `Client::stop()` missed a call waiting on it, which then ran to its deadline.
Every session made a route is now held until stop closes it. A refused simultaneous
open retried at a fixed 5 ms, so two ends that began out of step stayed out of step;
it now retries after a random interval.

Telemetry: `Telemetry::set_bytes` with an empty value stored zero bytes; it now
removes the field, as the header says and every other setter does for its default.

Build: the tree builds clean under g++ with warnings as errors, by renames only,
with GCC's libstdc++ false positives ignored around the codec's writer alone.

## 0.5.3: the installed package finds Debian's Boost

Build: the installed CMake package asked for Boost 1.87 while the build accepts
1.83, so nothing could `find_package(dannan)` on Debian. One number now feeds both.
CMake only; the library's code is 0.5.2's.

## 0.5.2: a retiring session cannot hold stop

Transport: when two sessions to one peer settled into one, the loser left the route
tables under the client's lock and joined the retiring list only after the lock was
released. A `Client::stop()` between the two found it in neither, so a call already
on it waited out its deadline. A loser that reaches retirement after stop is now
closed, an admission holds an operation across its table change that stop waits
for, and a client operation ends through a guard, so a throw on the way out cannot
hold stop for ever.

## 0.5.1: relay chunks numbered and credited

Level 0: a relay circuit's chunks are numbered, so a hop may pipeline them and they
may move between sessions, and the far end puts them back in order. Circuits are
paced by credit, every wait for a missing chunk is bounded, and a circuit finishes
only after its last chunk; the exact count comes only after an orderly drain (wire
v1 section 6). A relay closing a circuit for a lost end is counted.

Transport: a session runs a copy of its handler, so a reply that closes the session
cannot destroy the one running. Bytes sent count as a call's progress, a peer is
known before its first request is read, and nothing is delivered after a session
closes. The listener keeps going through a failed admit or accept. Node: the node's
loops are woken under their wait's mutex; a forced public connectivity refresh asked
for between a loop's test and its wait had waited for the next heartbeat, and
telemetry demand and the roster write were delayed the same way. The roster is
written off the io threads.

## 0.5.0: Macha's behaviour, case by case

Dannan matched against Macha's own behaviour and cases, for the port. The journal's
lines are written in Macha's words through the node's sink, with stall notices and
per-type deadlines; health probes behave as Macha's do, one pass at a time, and a
lost control route is dialled again. The lifecycle follows Macha's: readiness,
closed sessions, escalation, supervised threads and `request_stop`. A call is
watched for progress only when it asks. A call's deadline, the node's timers, the
health loop and the supervisor's backoff follow injected time. An empty advertised
host and failure domain fall back as Macha's do, `frame_type_name` says
`read-ahead`, and a UPnP removal that cannot find the gateway keeps the mapping to
try again. New tools: `dannan-import-macha` converts Macha's state files to Dannan's,
writing the `dagda/extents` advert, and `dannan-bench` measures the transport,
through the test bed's NATs among other paths.

Fixes: the handshake's evaluation order crashed every inbound connection when built
with g++; Dannan now builds on Debian 13 with Boost 1.83. A fault sink kept past a
supervisor's stop was a use-after-free and is now ignored, and the supervisor clears
at stop. Stopping could destroy a condition variable still in use. Each log record
is written whole, so two nodes in one process do not interleave on stderr. Level 0:
a relay circuit is paced end to end and waits out a full queue instead of closing,
a DATA circuit's bytes take the DATA lane at each hop (they had all gone on CONTROL,
ahead of its pings), a relayed session counts its circuit's movement as proof of
life and gets the whole liveness budget again after its path moves, and a punch is
retried almost at once after a refusal.

## 0.4.1: hosted systems declare their readiness planes

Status: `status::Readiness::declare`, through the Context, lets a hosted system
declare its own readiness planes until the node starts, so the node is never ready
before every plane is known. After start it throws `std::logic_error`. A patch, so
`find_package(dannan 0.4 CONFIG)` takes it unchanged.

## 0.4.0: one settings reader for every node binary

Config: `dannan::config`, the layered settings reader every node binary shares, on
yaml-cpp (a new dependency). A binary declares its settings; the reader layers the
defaults, the file, `secrets.yaml` beside it, the environment and the flags, says
where each value came from, and reports keys nothing reads. `dannan-node` reads
through it, adding a file and `DANNAN_NODE_*` to its flags.

Encoding: percent-encoding in `dannan::encoding`, strict (RFC 3986) and form
decoding, and encoding by a set of literal bytes. Identity: `identity::x25519_public`,
`Nodes::certificate(node)` (the certificate a peer proved in its latest version 2
handshake) and `Identity::ca_certificate()`; `contract::Principal` compares with
`==`. The CMake package is `find_package(dannan 0.4 CONFIG)`.

## 0.3.0: identity on certificates

Identity: X.509 certificates through OpenSSL, as wire version 2 beside version 1. A
node proves itself by certificate, by the cluster key, or both while a cluster
moves, and refuses to start if its certificate does not name it, is not the CA's,
is out of date or is revoked. Revocations are signed by the CA, held, gossiped with
every member exchange and enforced: a new one closes the revoked node's sessions and
refuses its next handshake. `dannan-ca` (`init`, `issue`, `revoke`, `show`) and
`dannan-node`'s identity options give the operator's flow. The scope seam
(`Identity::install_scope_source`, `Identity::verify`) is declared here. The cluster
id left the hello's body, so 0.2.0 nodes do not meet 0.3.0 nodes.

For the hosted systems: `contract::Unlocked`, a scoped release of a held lock; a
call whose deadline passes is cancelled, freeing its reply slot and telling the
peer; `Time::source()` and `Time::executor()` on the Context; `sched::DutyShare`, a
background loop's duty cycle by weight; a membership event count that adverts do
not move; `Nodes::absent_since`, a node's absence kept across a restart; process
facts, thread names and timed spans. The CMake package is
`find_package(dannan 0.3 CONFIG)`.

## 0.2.0: Dannan's own wire, the node and level 0

Wire: Dannan speaks its own wire, version 1, in place of Macha's protocol 23, and
no longer interoperates with Macha. It has its own node record, telemetry, roster
and inbound files. User message types start at 512. The node, `dannan::Node` and
`dannan::Context`, brings membership and placement, identity, status and telemetry,
reach (inbound resolution, dial-back, public connectivity, UPnP) and supervision.
Handlers report whether they processed, failed or did not recognise a message.

Level 0: path classes, brokered punches and relays, so nodes behind NAT reach each
other; a relayed pair moves up to a punch when it can, CONTROL relay is
unconditional and DATA relay budgeted, and placement can keep relay-only nodes out
of the preferred owners. Channels: notify, stream and bulk, subscribed by topic
prefix. The roster-change feed, and each node's incarnation in its record.

Foundations for the stack: secure memory and buffers for key material, ES256 and
Ed25519 signing, Argon2id, node key custody under a systemd credential or a
passphrase, durable file creation that never replaces, JSON log lines, fuzz targets
for every untrusted parser, and shared test fixtures. Directories that durable
writes create are owner-only. Fixed: a call on a session retired off the route table
outlived `Client::stop()`. Installed for consumers as `find_package(dannan 0.2
CONFIG)` and `dannan::dannan`.

## 0.1.0: the transport on Asio

The first release: the vocabulary (locks, time, snapshots, work classes, retry,
logging, the retained-memory ledger and memory limit, the wire codec and durable
files) and the transport on Asio: the channel, sessions, the server and its request
scheduler, the client's routes and dials, health pings, dial backoff, broadcasts,
reverse dial and maintained peers. It speaks Macha's protocol 23 byte for byte,
proven in process against Macha's frames and in two processes against a Macha node.
