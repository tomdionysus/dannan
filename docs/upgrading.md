# Upgrading a cluster

A patch release (0.14.1 to 0.14.2) is installed one node at a time: it keeps the ABI and the wire. A
minor release says in `CHANGELOG.md` what it changes. This page is for the releases that need more than
that.

## To 0.16.0 (in progress): for a program built on Dannan

**The whole cluster stops and starts again together.** 0.16.0 speaks wire version 5 alone and 0.15 speaks 3 alone,
so a node of one and a node of the other cannot talk. Stop every node, upgrade each, then start them. A node keeps
its id, its state directory and the hosted systems' data.

A node missed out and left on 0.15 finds no peers and the rest of the cluster lists it as gone. Every connection
between the two is refused at the handshake: the lanes each keeps up are tried again after 250 ms, doubling to
4 seconds, and a call made meanwhile dials once and fails at once. Nothing is damaged; upgrade the node and start it.

Look for these warnings on the upgraded nodes, each once for a peer until it is mended; every refusal is counted:

- `node <id> at <address> refused: it speaks wire version 3..3, this node 5..5`: that node dialled this one and was
  missed out. `Node::traffic().wire_mismatches`.
- `the node at <address> closed the handshake without saying why; this node speaks wire version 5..5: possibly a node
  before 0.16.0, ...`: this node dialled it. A 0.15 node does not say why it closes, and one of another cluster, or
  stopping, looks the same. `Node::traffic().handshakes_closed`.

The missed node logs its own refusal at debug only, as 0.15 always has.

0.16.0 is not released; this lists the interface changes landed for it so far, for whoever repins on it.

- **A replica set of even size also decides with exactly half of it, where that half has the set's first member**
  (docs/guide/transactions.md, "What decides"). A set of two goes on with its first member alone, where before it
  needed both; one of four with two, where before it needed three. Sets of odd size are as they were. A host that
  took `committed` in a pair to mean both hold it counts `Outcome::accepted` instead. With two nodes, a decided
  write may be on one disk until the second has it; ask for a spread of two if you must have both. The second is
  brought what it missed in the background, within seconds of its answering again, and each node looks for such slots
  at its start; `Agreement::owed_slots(space)` says how many are still owed, and one that stays above zero says a
  member is away. A first member of
  two that comes back with its state lost is not caught up by `Agreement::recover()`: what it decided alone is on no
  other disk, so the recovery ends saying so and the store does not vote. `ReplicaSet::majority()` is gone:
  ask `ReplicaSet::may_decide(nodes)` whether some nodes are enough, or `may_block(nodes)` whether every deciding part
  has one of them. `agree::merge()` over prefix answers takes who gave each answer and the set, not a count. The rule
  itself is `cluster::may_decide()` in `dannan/cluster/deciding.h`.
- Each node keeps the cluster's list under `cluster/` in its state path, and listens for its operator on a port of
  127.0.0.1 that the system picks, written to `cluster/operator-port`. Without key custody it makes a key there too,
  `cluster/operator-key`, mode 0600: whoever can read it may run the operator's acts (docs/guide/founding.md, "The
  cluster's list, and its operator"). Nothing need be founded for what worked before to work.
- Fixed: a stopped node's last waits could read its clock on the io's threads after the node was destroyed, so a
  program that destroyed a node and its adapters while the io ran on could crash. `contract::TimeWait`'s `cancel()`
  and `expire()` now wait out a look at the source in progress (one `now()` and `wake_within()` call), and the wait
  reads its source no more after either. `Node::stop()` now ends the waits `Node::after()` began (`context().time().after()`),
  and one asked for after the stop is refused: its task never runs. What `dannan::Ports` names need outlive only the
  node. Nothing to change.
- A schedule returns a `contract::Cancel` (`std::function<void()>`) that takes the task back. Changed:
  `contract::Schedule`, `agree::Agreement::Schedule`, `NodeConfig::schedule`, `sched::WorkerPoolConfig::schedule`
  and `dannan::Time::after`. A schedule or a `Time` of a program's own returns one: the provider's own cancel, or
  `[] {}` where nothing can be taken back. It must be safe from any thread, after the task ran and twice, and once
  called the task must never run. A void function that ended `return time.after(...);` drops the `return`. A
  `WorkerPool` on a schedule now waits in `stop()` for a turn already running, except from inside that turn.
- A call still in flight when its `agree::Agreement` is destroyed ends at once, not committed, with "the node is
  stopping" as its reason, where before it waited out its deadline. A caller that told an agreement's end from a
  deadline by the reason's wording reads it here. `Agreement::brought_forward()` is new.
  That completion is posted during the `Agreement`'s destruction and runs on the caller's executor, which can be
  inside the owner's own teardown: a pending callback's state (a captured reference, the object it writes) must
  outlive the `Agreement`. Declare it before the node or fixture that owns the agreement.

- The admin kit gains a password sign-on ([guide/admin.md](guide/admin.md)): `dannan/admin/sign_on.h`, with
  `admin::PasswordSignOn`, `admin::FirstOf`, `admin::ConfiguredUsers`, `admin::users_from` and `admin::make_user`, and
  `dannan-admin user`. Nothing changes for a service that does not use it: no route is added and no configuration
  is read until its root builds one. `admin::Verifier`, `Verdict`, `Principal`, `Api` and `Call` are as they were.
- The admin kit can keep administrators in the service's own store, for every node ([guide/admin.md](guide/admin.md), "The
  cluster's administrators"). To take it up, give an `admin::UserStore` over a space kept for it alone, and hand the
  sign-on and the token verifier an `admin::ClusterAdministrators` in place of the configured users and tokens. Two things
  then differ for an operator: nobody signs in until the store has been read once after a start, and a name removed
  through the routes no longer signs in by any node's configuration. A service that builds none is unchanged. One
  limit across versions: an administrator whose record a node cannot read, one a later version wrote, holds no name on
  that node, so the node's own `admin.users` or `admin.tokens` entry of the same name or token still signs in there. While
  nodes of two versions run side by side, do not give a configured entry the name of an administrator of the cluster.
- `net::ClientOptions` gains `resolve`, the name resolver a dial asks, and the alias `Resolved` for its completion;
  unset, a dial asks Asio's resolver as before, so nothing need change. A dial, or an adoption, that
  `net::Client::stop()` ends now says "client stopped" and not the error of what the stop closed, and `stop()` and
  `connect_timeout` no longer wait for the system's resolver.
- `supervise::ProgramSpec` gains `unprepare`, a function called once before the node is destroyed whenever
  `prepare` has returned and the hosted root is never called (the node could not start). A binary that builds on
  the node's Context in `prepare` sets it and drops what it built there; one that sets nothing behaves as before.
- `supervise::ProgramSpec` gains `custody_created`, called once with the node id when `--init-custody` has made the
  node's key custody, so a binary founds its stores then (docs/guide/settings.md); one that sets nothing behaves as
  before. It is a new member of an installed struct: rebuild against the new header.
- `agree::MemoryStore::Codec` gains a third, optional call, `chain` (docs/guide/transactions.md, "A delta kept
  without the value"), and `MemoryStore`'s constructor two trailing arguments with defaults, a
  `status::ScopedLogger` and the space's name. Code that names the Codec's members or passes the first three
  constructor arguments compiles unchanged; a store of your own that takes the Codec refuses one with `chain` and
  no `summary` when it is made, as `MemoryStore` does. A codec that sets no `chain` behaves as before.
- `reach::PathStats` gains `end_circuits` (`reach::CircuitEndStats`: circuit, relay, far end, lane, carrier). A
  relayed circuit's carriers can now change during its life, from CONTROL up to DATA.
- `dannan::Ports` gains a last member, `boot_time`: a clock that counts the time the machine was suspended. The root
  that makes the ports adds `const contract::BootTimeSource boot;` and gives it last; there is no default, because a
  node whose clock stands still while it is suspended could take a lease for its own that has run out. A test's root
  gives the time source it gives as `time`. `run_node_program` makes it itself.
- `cluster::Reason` gains a last value, `settings_unfit`: a founding whose times cannot carry the list's fence, a
  `cluster.dead_after_ms` under 12 with the rest at their defaults. A switch over the reasons takes a case for it. The
  list's members ask one another more often than `cluster.heartbeat_ms` where that is too long for the fence
  (docs/guide/founding.md, "The settings a founding fixes").
- `reach::observe_from` and `reach::simultaneous_open` take the caller's `contract::TimeSource` after the
  io_context, and a last `BoundTold`: a program that calls either directly passes its time source. Their timeouts,
  windows and pauses count on that time, and `reach::Paths::stop()` ends every one under way. A node built through
  `Node` needs no change.
- No wait in the client, the path maker or the server is on a real timer: each counts on its owner's `TimeSource`
  (`ClientOptions::time`, `ServerOptions::time`). A test that steps its clock by hand must step it past these
  waits; none passes on its own. `net::ServerOptions::accept_pause` (100 ms, as before) is the listener's pause
  after a failed accept.
- `net::Session::notify` and `net::Client::send_paced` take an optional last `room`, told once when a full queue
  has room again or the session closes; `net::Client::when_route` tells when a route is there. A sender that
  retried on a real timer after a full queue can wait on these instead. Calls written before still compile.
- A relayed open has one deadline, the caller's `path_timeout`: `relay_open` and `relay_offer` carry what is left
  of it. An open that once outlived the caller's deadline, each hop waiting a connect timeout of its own, now ends
  within it.
- The HTTP server answers 400 to an HTTP/1.1 request without Host, and to any with several Host lines or an
  invalid one (RFC 9112 3.2). A client that sends none (a hand-written probe or health check, say) must send one;
  an empty `Host:` is valid. A target in absolute form is now served, its authority taken as the host.
  `http::Exchange::host()` gives that host; `Exchange`'s constructor, which only the server calls, takes it after
  the scheme.
- `Nodes` gains `clock_sample(peer)`, the clock offset with how long ago it was measured: a test double of
  `Nodes` implements it. `membership::ClockOffsets` is constructed with a `contract::TimeSource` and the
  lifetime of a sample (`NodeConfig::clock_sample_lifetime`, a minute by default); an offset older is not
  believed, so `clock_offset()` may give nothing where it gave a stale figure before.

- `Nodes::watch` tells a peer that was silent past `dead_after` and came back as `left`, then `joined`, every time.
  Before, a return heard before the node had looked at its roster was told to nobody, so a program may see the pair
  after a short silence where it saw nothing. Nothing need change in one that waits on `joined`; one that does
  costly work on `left` should expect the `joined` straight after. Compare the two records' `incarnation` to tell a
  restart from a silence. `Nodes::watch_advert` tells the withdrawal, then the value, in the same case.
- `sched::ClassWaits` serves by class, then arrival. A limit written on it (Dagda's DATA credit and device slots)
  changes at its repin: `available()` returns `ClassWaits::Fit`, `wait_shared` when it waits on figures it shares
  (the waiter then holds back those behind it), `wait_own` when it waits on its own share or ceiling, `reserved`
  when it fits from what is its own alone; `wait()` takes no condition variable, `released()` wakes the head,
  `wake_all()` follows a stop or a cancel, and a try-once checks `blocked(work)` before taking what fits. A higher
  class can still hold a lower one for as long as it waits; the lower waiter's deadline bounds that.
- Loader and speculative work each keep a tenth of the node while foreground never stops
  ([running.md](running.md), "Background work's share"). A program that implements `Context` itself adds `shares()`.
  A program with repair or upkeep of its own runs it as `loader` or `speculative` work, asks for more through
  `Context::shares()` while it is behind, and no longer needs a limiter of its own to keep it moving. One that sized
  `cluster.memory_bytes` closely reads its log once for `MEMORY FLOORS LOWERED`, and counts the floors out of the
  largest thing it holds as foreground. A program that calls `RetainedMemoryLedger::try_acquire_or_notify()` does so
  under no lock that a shed callback takes: those now run on its thread.
- `agree::Agreement::Call` takes `std::chrono::milliseconds silence` and `net::Progress moving` after `deadline`.
  `moving` is noted each time the call moves (a byte either way, or a report from the peer), as the node does with
  `net::CallWatch::moving`; a transport that does not know may leave it alone, and a large operation forwarded
  through it is then cut at the forwarder's round. `silence` is how long the call may move nothing before the peer
  counts as silent, and zero says there is no such bound, only `deadline`: an accept is sent so, and a transport with a
  silence of its own must not put it in zero's place. The function returns a `contract::Cancel`, never empty, that gives
  the call up: `done` is then told of no answer, if it was not told already. It keeps nothing of the call alive (hold the
  call weakly in it). A transport that cannot give a call up returns one that does nothing. A program that builds its own `agree::Agreement` (Mimir and
  Manannan's tests, say) adds the parameters and the return. A transport that moves bytes maps it to its idle watch, as the
  node does with `net::CallWatch::no_progress`; one whose messages arrive whole may treat it as a bound on time
  without the answer, `std::min(deadline, silence)` when it is not zero.
- Founding without a founder ([guide/founding.md](guide/founding.md)):
  - `Context` gains `founding()`, returning `agree::Founding&`. A program that implements `Context` itself (a
    test double) implements it.
  - `agree::Agreement`'s constructor takes a trailing `Unknown` hook: the node fetches and adopts the asker's
    record before serving a request whose table is not its own. A program that builds its own Agreement passes
    an empty one to keep 0.15's refusal.
  - `agree::Agreement::table()` returns by value; `adopt(set, fingerprint)` and `fingerprint()` are new.
  - `net::TransportHooks` gains `admit`. A transport of a program's own with no handshake asks it on both sides
    where a handshake would run, and serves nothing that either side refuses.
- `agree::AcceptorStore::value` takes `offset` and `length`, the piece a fetch asks for now, after `since`. A
  store that overrides it adds them; it may still answer the whole value, and the node keeps what lies beyond
  the piece for the fetch's next pieces, so a store holding large values does best to answer the range.
  `Fetched` gains `offset`, `total` and `summary`; fill `summary` with the summary of the version answered,
  or a fetch that sees a merge write mid-way cannot tell.
- A fetch that sees a summary change starts again and asks its holder to load the value once, whole, and keep it
  for the rest of the fetch, even past `AgreementTuning::fetch_keep_bytes`, so a store written outside agreement
  between every piece does not restart the fetch until its deadline. A holder can therefore hold one whole value
  per fetch begun again beyond `fetch_keep_bytes`; what is past it is charged to the node's retained-memory
  ledger as `sched::MemoryOwner::fetch_kept`, waited for no longer than the fetch's deadline, and refused at once,
  saying so, when the ledger could never hold it. `agree::Agreement`'s constructor takes the ledger as a trailing
  optional parameter: a program that builds its own Agreement and passes none has nothing charged, and the copy
  is kept all the same.
- `agree::SlotState` gains `stamp_floor`, a u64 that only rises, and `agree::AcceptorStore` gains
  `keeps_stamp_floor()`, which answers no by default. A store that writes the record keeps the field with the
  rest, as durably as a promise, and then answers yes; one that answers no goes on as before, but a guarded
  transaction is refused on its slots. Let a store answer yes only where what it already holds reads back as a
  floor of 0.
  Once floors are in use, a node taken back below 0.16.0 drops its own: wipe its store and recover it before it
  votes again.
- `agree::SlotState` gains `forget_floor` beside it, an `agree::Ballot`: the highest `changed_at` of any name of the
  slot forgotten. `keeps_stamp_floor()` answers for both, so a store that says yes keeps both, reads back a zero one
  from what it already holds, and, on a purge, erases the names and keeps the slot's record in one durable step.
- `agree::AcceptorStore` gains `load_prefix(slot, prefix, done)`, for the prefix guard: the slot's record and every name
  under the prefix with its versions, values not needed. Its default loads the whole slot and drops the rest, so nothing need
  change; a store that keeps its names in order overrides it to walk the prefix's range alone.
- `agree::AcceptorStore` gains `load_page(slot, prefix, after, limit, done)`: what `load_prefix()` gives, but only the names
  after `after`, in name order (`agree::name_before()`), at most `limit` of them, fewer saying the prefix ends there. Every
  names page (recovery, repair, `Registers::names()`, `Registers::misplaced()`) and every prefix page (`Registers::read_prefix()`)
  now reads the store through it. Its default calls `load_prefix()` and sorts and cuts the answer, so nothing need change, but
  each page then costs the whole prefix, and going through a slot of n names about n * n / limit states: a store that keeps
  its names in order overrides it to answer from the page alone, as `MemoryStore` does.
- A transaction's lock is written in a second format (`agree::Intent::base`), 40 bytes longer, where every replica of
  the name's set publishes `Agreement::stamps_advert(space)`, and in 0.15's elsewhere. A 0.15 node outside that set that reads
  such a name is told that it cannot read the lock; it never takes one for a value.
- A read of an absent name may now tell a `changed_at` that is not zero: its slot's forget floor. A program that took
  a zero `changed_at` to mean "no value" looks at the value instead.
- A cluster with `agreement_genesis` configured runs as before and never needs founding. A cluster that founds
  at run time upgrades every node to 0.16.0 first: the act asks every active node, so an active 0.15 node,
  which does not know the act, holds it back until it is upgraded, and the act names it.
- A node tells a caller which of its requests moved since it was last told, every `cluster.answer_progress_ms`
  (100 ms), so an acceptor busy on a large value is not counted silent at the round. A request moves when its handler
  notes a step, or, once answered, while the session writes; never from a timer, so a blocked handler, or a request
  still queued in the scheduler, is cut at its caller's round as on 0.15. A handler notes its steps through
  `net::Answer::progress()`. A store whose keep takes longer than a round overrides
  `agree::AcceptorStore::keep(slot, held, done, net::Progress)` and calls `note()` as each part of the write is done;
  the old `keep` still works, and its whole length counts as silence. `net::TransportHooks`, `net::SessionLimits` and
  `net::SessionOptions` gain `answer_progress`. A transport of a program's own that holds a deferred answer may tell
  its caller the same way, or leave it at 0 and behave as 0.15 did.
- A handler that counts its caller's deadline counts it from `net::Answer::arrived()`, when the request's first fragment
  was read here, and no longer from its own start, which comes after any wait for memory or for a worker. Bind such a
  handler with `bind_deferred`, which gives it the `Answer`. It narrows an overrun and does not close it: a write that must
  not land late keeps its own check. A transport of a program's own passes the time to `net::Answer::to(reply, arrived)`;
  one that does not leaves `arrived()` empty, and a handler must allow for that.
- Register forwarding ([guide/transactions.md](guide/transactions.md)): `agree::Registers::apply(op, ...)` makes
  an `agree::RegisterOp` (set, clear, compare-and-set, forget, and the conditional forget `forget_if_absent`) here, or from a node outside the slot's set
  forwards it to a member. A compare-and-set or a conditional forget moves on to the next member when one goes silent; a set, a clear
  or a forget is answered `unknown` instead, so a caller that must retry safely uses compare-and-set. `change`,
  `read` and `forget` are still refused outside the set, with `Outcome::serving`. `agree::Unanswered` gains
  `refused`, set when the peer answered with a refusal rather than going silent; a peer-call port of a
  program's own sets it from `net::refusal_of`, as the node does, or every refusal counts as silence and a
  forwarded set answers `unknown` where it could have asked the next member.
- `agree::Registers::transact` and `names` work from a node outside the slots' sets ([guide/transactions.md](guide/transactions.md)),
  where 0.15.0 refused the transaction: a member of each set makes its steps. A program that looked for that refusal
  and sent its transaction to a member itself may stop doing so. `TxnOutcome` and `Outcome` gain `forwarded`, which names the
  members. A 0.15 member answers a step with 501 and is passed; with only 0.15 members in a set the transaction
  ends not committed, unless the slot has since moved to a set that can make its steps.
- A transaction that did not commit says how it ended by type ([guide/transactions.md](guide/transactions.md)):
  `agree::TxnEnded` (`none`, `refused`, `aborted`, `unreached`, `unknown`), in the new field `ended` of `TxnOutcome`
  and of `Outcome`. Both installed structs grow by that field, at their end, so a program built on them is rebuilt. A
  host that parsed `why` to tell these apart can stop: `why` is as it was, and is for a person. Every existing flag
  keeps its meaning; `ended` is `unknown` exactly when `unknown` is set on a transaction's outcome, and `none` on
  one that committed or was declined and on every call that is not a transaction.
- A transaction says who said what ([guide/transactions.md](guide/transactions.md)): `TxnOutcome` gains `accepted`,
  `refused` and `silent`, after `ended`, so the installed struct grows by these three too. They name the acceptors of
  the round that decided the transaction's record, when it committed and when its commit is `unknown`.
  `Registers::transact` now fills `Outcome`'s `accepted`, `refused` and `silent` from them: a program that took the
  three empty lists of a committed transaction to mean anything reads them again. Of guards alone, the lists span the
  guarded slots' replica sets and are not one round's, so `accepted` is not counted against one set's majority.
- Guarded changes ([guide/transactions.md](guide/transactions.md)): `agree::Guard`; overloads of
  `Agreement::change` and `Registers::change`/`transact` taking guards; `TxnPart::guards`; `Outcome` and
  `TxnOutcome` gain `guard_failed`, `guard_held`, `guard_values` and `guard_changed_at`;
  `Agreement::guards_advert(space)`. An unguarded call's bytes are 0.15.0's. A guarded call is refused before
  anything is sent until every replica of the slot's set runs 0.16.0, so upgrade a set before guarding on it.
- The prefix guard ([guide/transactions.md](guide/transactions.md)): `agree::PrefixGuard`; `Agreement::read_prefix()` and
  `Registers::read_prefix()`; an overload of each `change` taking one after its guards; `Outcome` gains `prefix_failed` and
  `prefix_revision`; `Agreement::prefix_advert(space)`. `Agreement`'s constructor takes a `const crypto::Hash*` last, none by default: a
  program that makes its own `Agreement` passes one to serve or use a prefix guard, the same algorithm on every node of the
  cluster. `Node` passes its suite's. Refused until every replica of the set publishes the advert. Through `Registers` it needs the
  constructor's new last argument, a separator byte, by which names are placed. Giving one to a space that already has
  names changes the slots they are looked for in: `Registers::misplaced()` tells which are left behind, and the guard is refused until it finds none.
- `http::RouteOptions` gains `handler_idle`, and `idle` changes meaning. `idle` is the wire bound: it runs only
  while a read or a write is pending and is reset by every partial read and write. `handler_idle` bounds an
  exchange held with nothing pending; unset it equals `idle`, so a route that sets only `idle` is closed when it
  stalls, as before, and needs no change. A stream that may stay quiet, such as server-sent events, sets
  `handler_idle` to 0 and needs no keepalive comments; a client that stops reading is still closed at `idle`.
  The admin kit's stream routes do this already, and no longer write comment lines.
- `http::Exchange` gains `set_idle(std::chrono::milliseconds)`: a handler that takes its bound from a setting changed
  live calls it before it reads the body or begins its answer, rather than timing the
  exchange itself. A route that left `handler_idle` unset has its handler bound follow it; one that set it keeps it.
  Nothing else changes.
- `http::RouteOptions::total` passing on an exchange whose body is still coming, with nothing answered, now
  answers 408 before it closes the connection; anything else at the total closes it, as before. The new
  `total_passed` is told which (true for the 408), for a route that counts them. A route needs no change.
- `http::Exchange::serve()` answers with a file, or any source of bytes: the program gives the bytes as an
  `http::BodySource` (`http::FileSource` for an open file), with their type, ETag and time. Nothing need change to take the
  release; a handler that streamed a file with `begin`, `write` and `end` may use it instead. `ServeOptions::always` is for fields such as CORS and Vary on
  every answer; Content-Length, Content-Type, Content-Encoding, Connection and their like throw `std::invalid_argument`.
- `http::Exchange::serve()` evaluates a request's preconditions itself, so a handler moved onto it drops its own If-None-Match. One that
  answers otherwise, or changes a resource (a PUT, a DELETE), calls `http::evaluate()` with the resource's validators as they are now; the check and
  the change must be one step in the store, or another writer may come between them.
- `http::ServerOptions::wall` is optional. Give the root's `contract::SystemWallClock` to have dates in the old two-digit form judged.
- `http::Exchange::serve()` and `http::StaticSite` answer a Range with 206, where they sent the whole. Give `http::ServerOptions::entropy` the
  root's `crypto::Entropy` to have several ranges answered in one `multipart/byteranges`; without it such a request is answered whole,
  since a boundary that could be foretold would let whoever wrote a stored file forge parts of the answer. One range needs nothing.
  A representation with a Content-Encoding is answered whole for several ranges, and one range of it is of the encoded
  bytes. `ServeOptions::most_ranges` set to 0 turns ranges off.
- `http::ServeOptions::compress` and `http::StaticSiteOptions::compress` send an answer as gzip to who accepts it. Nothing is compressed until a
  media type is named, so nothing need change. Before naming one, see that no answer of that type on the route has a secret (a token, another
  user's data) beside anything the client sent: over TLS its compressed length tells the secret, a guess at a time (the BREACH attack). The two forms have two
  tags; a handler that judges a write with `http::evaluate()` needs no change, as it takes either. One that compares If-Match by hand does not.
- A 204 or a 304 no longer carries `Content-Length: 0`.
- `http::StaticSiteOptions` gains `blocking`, the executor a streamed file's pieces are read on; unset, they are read on
  the server's own, as before. Its answers now carry `Accept-Ranges: bytes`. The extra fields given to `answer()` are
  `http::AnswerFields` (a `Headers` still converts), so one that frames the message or describes its body throws.
- A retiring peer session that has finished shuts only its send side and closes on the peer's own close, bounded
  by `cluster.retire_linger_ms` (default `cluster.dead_after_ms`; 0 closes outright, as 0.15 did). Past the bound
  it closes "retired" and counts it in `status::TrafficTotals::retire_lingers_cut` (`Node::traffic()`).
  `net::SessionOptions` gains `retire_linger` and `on_eof`, `net::SessionLimits` gains `retire_linger`,
  `net::TransportTraffic` gains `retire_lingers_cut`, `wire_mismatches` and `handshakes_closed`, and `net::ClientOptions::dead_after` defaults to the new
  `net::default_dead_after`.
  `Session::notify` after this end's retirement notice is now refused with `sent(false)`.
- The applied window (`agree::AppliedWindow`) gains `release(issuer, open)`, `retire(issuer)`,
  `retire_departed(roster)`, `note_all(batch, now)`, `issuers()`, `Noted::released`, and a third format, grouped
  by issuer with a watermark each, chosen by `AppliedWindowBounds::encoding`. The default stays `v2`, 0.15.0's
  bytes, so windows already kept are read as they are. The format is per window, chosen by whichever node writes
  it: turn `v3` on on every node together. `release()` needs `v3` (under `v2` it is a `std::logic_error`, as a watermark could not be kept), and a
  `v2` node that reads a v3 window holding a watermark cannot write it back; so turn `v3` on everywhere before
  anything releases. `AppliedWindowBounds::decode_count` (1 << 20, 0.15.0's ceiling) caps the ids a decode takes.
  `OperationId` gains `issuer()` and `counter()`. An operation is retried only by the process that issued its
  id, which is what lets a restarted node's old groups go.
- Message types are registered by name, and the name gives the number ([guide/delivery.md](guide/delivery.md)):
  - `routes().add(type, {"put", ...}, handler)` becomes `routes().add({"my-system/put", ...}, handler)`, and returns
    the type. The name is `system/message`; a name with no `/`, a space or a control character is refused.
  - A constant `constexpr net::MessageType put{1234};` becomes `= net::message_type("my-system/put");`. It is still a
    constant, so it may still be a `case` label. `net::MessageType` is a `uint64_t`: a cast to `uint16_t` cuts it.
  - `retire(type)` becomes `retire("my-system/put")`. `net::first_user_type` is gone.
  - Logs and evidence give a type by that name, and one the node does not know as sixteen hex digits.
- Memory owners are named the same way. `static_cast<sched::MemoryOwner>(hosted_first + n)` becomes
  `sched::memory_owner("my-system/payload")`, a constant; `budget().add_owner("my-system/payload")`, once, puts the name
  beside the figure in `RetainedMemoryStats::owner_names` and refuses two names on one number. `MemoryOwner` is a
  `uint64_t`; `hosted_first`, `hosted_owner_base` and the `dagda_owners_*` and `ilmarinen_owners_first` constants are gone.
  A program that implements `Budget` itself (a test double) implements `add_owner`.
- Wire version 5, and no other (above). No release spoke version 4: builds of `develop` did before a replica set of
  even size could decide with half of it. Such a build and 0.16.0 refuse each other at the handshake, because two
  nodes that count a set by different rules could each decide a different value: move every node together. A page of a
  slot's names also tells which have an accept on its way, which version 4 cannot read. The first fragment of a message of more than one tells the message's total,
  so the reader takes one buffer for it at once and copies each fragment in as it arrives, rather than joining the
  whole at the last fragment. The frame header is 32 bytes, for a 64-bit message type.
- `agree::Notice` gains `resolved_txn` and `resolved_count` ([guide/transactions.md](guide/transactions.md)), and a
  commit may now tell a value adopted unseen as a repair (`previous` empty, `repair` set), which a receiver that
  already holds it ignores, as with anti-entropy's repairs.
- A peer's 400 `invalid_request` now stands, as its 413 did: a change whose prepare or accept a majority of its
  replicas cannot read ends as soon as the attempt's answers are in, with "refused for good by too many replicas to
  commit:" and the peer's words, where it was asked again until its deadline. A minority's ends nothing, and a
  transport fault is still retried. A peer-call port of a program's own makes its answer with the new
  `agree::refused_by(refusal)`, as the node does.
- A change whose accept is larger than the node's own sessions ever queue (120 MiB at the defaults) ends at once,
  committed nowhere, with "too large to send to enough replicas to commit:", the size and the bound, where it was retried
  until its deadline without saying why. So does a transfer its joining nodes could not be sent. New, each with a default
  that keeps existing callers' code as it is: `AgreementTuning::max_send_bytes`, `too_large` in `net::CallOutcome`,
  `net::Admission` and `net::OutboundRefused`, and the function `net::largest_outbound()`. A peer-call port of a program's
  own sets the first to what its transport carries.
- The admin kit (guide/admin.md): `/.well-known/tir-admin.json` answers 404 `not_found` ("this service has no admin
  plugin"), still `Cache-Control: no-cache`, for a service whose `CommonOptions::manifest` is empty, where it answered
  200 with `{}`. The kit's own GET routes (health, ready, the manifest, whoami, cluster, node, openapi.json) answer
  HEAD; a service's answer it only with `RouteOptions::head`. `admin::Call`'s constructor takes the service's name
  after the exchange; only the Api makes a Call, so a service's code changes only if it made one itself, as a test
  might. New, each defaulted so existing code is unchanged: `Code::internal`, `no_majority` and `short_of_majority`;
  an `evidence` object last on `error_json`, `Call::refuse` and `Api::refuse`; `Call::has_scope`, `demand_scope` and
  `demand_step_up`; and the OpenAPI fields `RouteOptions::parameters`, `request_body`, `responses`, `item_schema` and
  `ApiOptions::schemas`.

- The retained-memory ledger (`sched::RetainedMemoryLedger`, and `Budget` in a hosted system's context):
  - `Budget::reserve()` and the ledger's `try_acquire()` for loader and speculative work now have idle memory given back,
    on the caller's thread, when they find no room. A node's own is the buffer pool's, whose giving back takes no lock of
    yours. A program that holds reclaimable leases of its own (through `Node::memory()`, or a ledger it built) calls
    these under no lock that its shed callbacks take, or the thread waits for itself. Dannan's sessions, which ask under
    their own locks, have the pool's memory given back and call no callback of yours there
    (`try_acquire_under_lock()`, new). Foreground and control requests, and reclaimable ones, shed nothing here.
  - A request its class could never hold ends at once, where a loader or speculative one waited until its deadline. Ask
    why with the new last parameter, `sched::MemoryRefusal*`: `never_fits` is not worth another try, `full` is.
    `Budget::declare()` finds such a unit at the start.
  - Calls compile unchanged. A program that implements `Budget` itself, as a test's fake might, adds the parameter to its
    overrides of `acquire()` and both of `reserve()`.
  - `ClassWaits::Outcome::gave_up` is gone: name `stopped`, `cancelled` or `deadline`. `ClassWaits::gave_up()` is
    `ended(outcome)`. `ClassWaits::Fit::never` is new, for a limit that knows a request can never be admitted.
  - `RetainedMemoryStats::cancelled_waits` falls for a program that watched it: deadlines and stops are now in
    `deadline_waits` and `stopped_waits`. Watch `never_fit_refusals`; anything but 0 is a unit larger than its budget.

**Destroying an Agreement, or the node that owns it.** `~Agreement` ends every call in flight by posting each
call's ending to the executor its caller passed, so those endings run after the destructor has returned. A program
that destroys one stops or drains those executors first, or keeps alive whatever its completions capture: a
completion that runs after what it reaches is gone reads freed memory. Nothing in Dannan can see what a
caller's completions capture, so nothing checks it; AddressSanitizer finds it. This was so before 0.16.0 and is
stated now (`agree::Agreement::~Agreement`).

## To 0.15.0: every node restarts together

0.15.0 speaks wire version 3 alone, and 0.14 and earlier do not speak it. A node of one refuses a node of
the other, so the whole cluster stops and starts again together. Plan an outage as long as the steps
below take on the slowest node.

A node keeps its id, its state directory and the hosted systems' data. What changes is its proof:

- **with a cluster key**, the file stays as it is. The keys derived from it are new;
- **with certificates**, the CA and every node key are new (ML-DSA-65), and so is every node certificate.

Either way the **cluster id** changes, as it is a hash of the CA's key or is derived from the cluster key. A
hosted system that keyed anything by the old id moves it to the new one.

There is no way back for a node once it has started on 0.15.0: 0.14 cannot open what it has written.

### Before the outage

1. **OpenSSL 3.5 or later** is on every node (Debian 13 has it).
2. **Every node's clock ceiling has been read**, with 0.15.0's `dannan-custody`, before any other step. Read
   first the nodes that ran 0.9 to 0.11 or have restarted over and over:

   ```
   dannan-custody ceiling --state /path/to/state
   ```

   It only reads, and 0.15.0's own runs from unpacked packages beside the older release (man
   dannan-custody). 0 is well, 3 is a node that would refuse to stamp: what to do with it is in
   [the clocks](guide/clocks.md), "How far ahead a node already is".
3. **Every node's wall clock is right**, and kept so by time synchronisation. A node whose clock was once
   far fast keeps its fast stamps through the upgrade, and from 0.15.0 refuses to issue more until real
   time catches up ([the clocks](guide/clocks.md), "When a node refuses to stamp").
4. **Each hosted system's own notes** are read: what it sealed under a node-local key it re-seals once, on
   its first start.
5. **With certificates, the new CA is made**, on the operator's machine and in a new directory, as
   `dannan-ca` never replaces a CA:

   ```
   dannan-ca init --dir /path/to/new-ca --name "my cluster" --passphrase-env CA_PASSPHRASE
   ```

   It prints the new cluster id.

### The restart

1. Stop every node of the cluster.
2. Install 0.15.0 on every node, and the hosted systems built on it.
3. On each node that has key custody, upgrade it once, with the credential or the passphrase it already
   has:

   ```
   systemd-run --wait --pipe -p LoadCredentialEncrypted=dannan-root \
     dannan-custody upgrade --state /var/lib/node --credential dannan-root
   ```

   It keeps the node's id and the seal root, makes the new node key, re-seals the node's counters, and
   prints the id and the public key as one line of JSON. A 0.14 revocation set is moved aside, to
   `identity/revocations.v1`. A node whose custody was not upgraded refuses to start, and says to run this.
4. With certificates, issue each node its certificate from the new CA, with the id and the public key just
   printed:

   ```
   dannan-ca issue --dir /path/to/new-ca --passphrase-env CA_PASSPHRASE --node ID --public-key HEX > node.pem
   ```

   Put `node.pem` where the node's `cluster.identity.certificate` names it, and the new CA's `ca.pem` where
   `cluster.identity.ca` does. A node that was revoked is not issued one; the old revocations are not
   needed again, as nothing trusts the CA that signed them.
5. Start every node. In any order: none waits for another to be ready before it starts.

### What to expect as they come up

- **A member that kept its state** votes as soon as its store is ready.
- **A member that lost its state**, or keeps none on disk, recovers it from the others
  (dannan::agree::Agreement::recover) before it votes. From 0.15.0 that takes at least 11 seconds, so that
  no promise it gave before the restart can still be counted. A recovery given a deadline shorter than that is
  refused at once.
- **Unless a majority of a slot's members kept their state, recovery cannot finish.** It ends at its
  deadline, saying so. So a space whose members all keep their state in memory alone does not survive this
  restart: its hosted system writes the contents out first, or founds the space again and fills it from
  its own source.
- **TLS to outside systems**: a connection that has to take a classical algorithm logs one WARN each time,
  naming the case. Its setting, `cluster.tls.relaxations.reach.external_ip.refuse` for Dannan's one case,
  refuses it instead.

### For a program built on Dannan

The SONAME is new, and a program is rebuilt. `CHANGELOG.md`'s 0.15.0 section lists every changed interface.
The first one met is that the program's root chooses the algorithms: it makes a
dannan::crypto::openssl::StandardSuite and hands its Suite to the node.

No outgoing TLS connection trusts the system's CAs by default any more: a `listen::ClientTls` that checks the chain
(`ServerVerify::chain_and_name`, the default, or `chain_only`) and names no `trust` is refused before it dials, and that
includes https in `http::Client`. The refusal names the setting: "<connector>: no trust is named to check the server's
certificate chain against (ClientTls::trust)", which `http::Client` reports as `Fault::unavailable`, "no address of <host>
answered: <address>: ...". A program that relied on the old default names the trust once, in its root, and shares it:

```cpp
auto trust = std::make_shared<const dannan::listen::ClientTrust>(environment);  // the system's: SSL_CERT_FILE, else the distribution's bundle, else SSL_CERT_DIR
// or one CA file, or a directory of them, named:
// auto trust = std::make_shared<const dannan::listen::ClientTrust>("/etc/ssl/my-ca.pem");
options.tls.trust = trust;  // http::ClientOptions, or any ClientTls
```

Known in 0.15.0: a transaction's commit stamp can be lower than that of a transaction whose name it overwrites, where the
overwriting node's clock is behind. The values are right either way; what can be wrong is a snapshot read at a stamp
between the two, which then holds the second without the first. A program that knows the first's stamp passes it as
`TxnChanged::after`, and the second commits above it. One that reads snapshots at commit stamps and cannot know it needs 0.16.0.
