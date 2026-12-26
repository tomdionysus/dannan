# Registers and transactions

## One name

dannan::agree::Registers is one space's names over the node's Agreement. Each name is a **register**:
`change` runs a function over its value and commits the new one, `read` is a strict read, which only a
**deciding half** of its replicas answers (below), and `forget` deletes it. A hosted system never handles a replica set: the facade finds
the one that serves the name's slot and follows it when it moves.

**What decides** (0.16.0): more than half of the replica set, or, in a set of even size, exactly half of it with the
set's first member. Any two such parts share a node, so what one decided the next finds. A set of two therefore goes
on with its first member alone, and never with its second alone; in a set of four, two decide where one of them is the
first. The first is the first of `ReplicaSet::nodes`, one order on every node. A set of odd size needs what it always
did. This page says "a majority" for it. The rule tells what may be decided, not how safe it is: `Outcome::accepted`
says how many replicas hold a change, and a pair's change can be held by one.

A name's slot is `agree::slot_of(name, slots)` unless the facade is given its own function (0.16.0), the last
argument of its constructor: Mimir places a key by its Valkey hash slot. Every call places names by it,
transactions included, and a forwarded operation carries the slot so chosen, so the member makes it there.
Every node's facades for a space must place names alike. A slot the function answers past the table refuses
that call, saying so.

## Listing a slot: names

`Registers::names(slot, after, limit, deadline, ...)` (0.16.0) answers a strict page of a slot's names in byte
order: every name committed with a value, and no other. Every replica of the set is paged at once and the pages
merged; a name they do not agree on, held by too few, locked by a transaction or cleared on some, is decided by
a strict read, which finishes what it can, as `read()` does. A transaction's record is never listed. The page's
`last` is the cursor for the next, and `more` says whether to ask again; past the deadline, what was proven is
answered with `more`. A node outside the slot's set has a member make each page, and
asks the next member if one refuses or goes silent, since a page changes nothing. If none answers, what was proven
is answered with `more`; with nothing proven, the call fails with `NamesPage::serving` naming the set.

## From a node outside the set: apply

Only a slot's set may change its names, so a node outside it (one that joined after the space was founded
onto some nodes, say) has `change`, `read` and `forget` refused at once, with `Outcome::serving` naming the
set. `Registers::apply(op, deadline, ...)` (0.16.0) takes the operation as data instead of a function, and
from outside the set forwards it to a member, which makes it as its own call and answers the whole Outcome;
inside the set it runs here, as `change` or `forget` would. An `agree::RegisterOp` is one of
`set(name, value)`, `clear(name)`, `compare_and_set(name, expected, value)` (expected none: absent),
`forget(name)` and `forget_if_absent(name)`. A function cannot cross the wire, so `change` is never forwarded.

The members are asked in turn. One that refuses (it does not serve the space or the slot, does not let this
node write it, or is too old to know forwarding) is passed for the next, whatever the operation. One that
goes silent is another matter, since it may have made the operation before its answer was lost:

- a **compare-and-set** moves on to the next member, since made twice it declines the second time, with the
  value that stands in `Outcome::values`; so does a **conditional forget**, which made twice deletes no value;
- a **set, clear or forget** is answered `unknown` and no other member is asked, as a member's own call is
  when its round goes silent: another member would make it again, over whatever was written between.

So a caller that must retry safely uses `compare_and_set`, and reads a decline whose standing value is its
own as done: Manannan's journal step is a compare-and-set from the expected entry, or absent, to the next.

`forget_if_absent` (0.16.0, also `Registers::forget_if_absent` inside the set) frees a name only once nothing
holds it. A lock released by clearing it and then forgetting the name is the case: another node may take the
lock between the two, and a plain `forget` would bury it, leaving the name free under its new holder. The
conditional forget declines instead, with the lock that stands in `Outcome::values`, and the name stays held.
With no member that would make it, the caller is told `Outcome::serving`, as `change` is.

A transaction needs no such choice: `transact` from a node outside any of its sets, or all of them, is coordinated
there (0.16.0). See the end of the next section.

## Several names: all or none

`Registers::transact(names, fn, deadline, ...)` (0.15.0) changes names in any slots together. `fn` is given
every current value and answers every new one, or declines. Either all are written or none is, whoever
crashes when, and a transaction sees no other's half.

There is no coordinator to lose. Each name is first locked by an **intent**,
which keeps the value it had; beside the first is the transaction's **record**. One change of that record,
from pending to committed, is the decision, and the caller is answered then; the intents are resolved to
their new values after it, and `resolved` is told.

- A reader never waits: a name whose transaction is undecided reads as the value its intent kept.
- A change, a `forget` or a transaction waits for a locked name until its own deadline.
- An owner that dies leaves nothing to clean up by hand: whoever next meets one of its intents finishes it
  if it was committed, and aborts it once it is past its lifetime.
  What nobody meets again is the sweep's, below.
- Two that want each other's names never wait for each other: the older aborts the younger, whose caller is
  told so and may try again. It begins again as a younger transaction, since its age is its stamp at begin, and
  so may lose again: leave a pause between tries that grows.
- A slot that moves in the middle is followed.
- A transaction may abort because the network lost the answers to its first lock, with no other in its way, or
  because another change or transaction on the names of its first lock promised in the middle of it, so that
  some replicas took that lock and others refused it. Nothing is written, `unknown` is false, and the caller
  begins it again. Its record is laid once: a second one
  would not have the floor a snapshot's reader may have left in the first.
- dannan::agree::Outcome::unknown: the decision was tried and its record could not be read after. Put a mark of your own
  in what you write, and decline on seeing it, if you must try again.

A transaction that neither committed nor was declined says how it ended by type (0.16.0):
dannan::agree::TxnOutcome::ended, and dannan::agree::Outcome::ended from the facade, a dannan::agree::TxnEnded. A
hosted system maps the kind to its own answers. `why` says the same for a person, and is never parsed.

| Kind | What happened | What a host does |
|------|---------------|------------------|
| `none` | It committed, or its function declined. | Reads `committed` and `declined`. |
| `refused` | As made it can never commit: no name, a name twice or one that cannot be placed, parts or sets that are not well formed, a function that threw or answered what cannot be used, or new values together past one value's bound. | Does not begin it again unchanged: changes it, or answers that it cannot be done. |
| `aborted` | Contention, with nothing written: another transaction aborted it or took a lock back, its first lock was lost, or a guard had changed or is held. | Begins it again, as a new transaction, from what the names and guards now hold, with a pause between tries that grows. |
| `unreached` | The cluster, or this node, could not carry it through in the time given: too few acceptors answered, a member did not make a step, another held a name until the deadline, a guard could not be checked, a replica does not publish what a guard needs, the clock gave no stamp, or the node's agreement or the facade had ended. Nothing of it stands, and nothing is known to be wrong with it. | Tries later, or answers unavailable. |
| `unknown` | `unknown` is set: the commit was tried, and it cannot be told from here whether it was taken. | Never treats it as nothing written. Settles it first, by its own mark in what it writes or by the record, and begins again only with a function that declines on seeing the mark. |

A single change, a read and every other call that is not a transaction leave `ended` at `none`.

A transaction may be begun on any node that serves the space, in its names' sets or not (0.16.0). Its function runs where it was begun, and
each of its steps in a slot whose set does not hold that node is made by a member of the set. The members are asked in
turn:

- One that refuses (it does not serve the space, or is of 0.15 and knows no steps) did nothing, and is passed for the
  next. Where every member refused, the slot's acceptors are asked where it is now, and the step follows it there, perhaps
  to this node. If it has not moved, nothing is written, and `Outcome::serving` names the set.
- One that goes silent while it lays a lock ends the transaction: not committed, not `unknown`, and `why` names
  the member. No other is asked to lay it, as the silent one may yet do so, late. Begin it again.
- One that goes silent at any later step is passed for the next, which makes the step again to no further effect.
- A commit with guards that a later member refuses for its guards, once one was silent, is told `unknown`: the silent one may
  have committed while they held.

dannan::agree::TxnOutcome::forwarded, and dannan::agree::Outcome::forwarded from the facade, list those steps: the slot, the
member that made each, and the members passed over before it, each with why and whether it may have made the step all the
same (`unknown`). A step that this node makes itself is not in the list, nor are those that resolve the transaction after
its answer.

A transaction says who said what, as a single change does (0.16.0): dannan::agree::TxnOutcome::accepted, `refused` and
`silent`, carried into the same three fields of dannan::agree::Outcome by the facade. They name the acceptors of the
round that decided the transaction's record: those that took it, a majority of the record's set where it committed,
those that refused it, and those that had not answered when it was decided. A round ends the moment a majority has
taken it, so with nothing wrong a replica may still be told as `silent`. They are told when the transaction committed
and when its commit is `unknown`, where they say who was asked for a commit that may have been taken; on every other
ending they are empty. Where the record's set does not hold this node the round is the member's that made the step,
and with no member answering the lists are empty too.

A transaction of guards alone writes no record, and commits on its checks, one round in each guarded slot. Its lists
are those rounds taken together: `accepted` is every node that took every check asked of it, `refused` every node that
refused any, and `silent` the rest of those asked, each in order and no node twice. The lists then span the guarded
slots' replica sets and are not one round's. Every check had a majority of its own set, yet with more than one
guarded slot `accepted` may hold fewer than a majority of any: do not count it against one set.

A facade needs a clock to transact: dannan::agree::TxnClock, made of the node's hybrid clock and a lifetime in
its stamps. The new values together are bounded by one value's size, and a transaction by
dannan::agree::max_txn_parts slots.

## Unchanged since it was read: guards

`Registers::change(name, guards, fn, ...)` and `Registers::transact(names, guards, fn, ...)` (0.16.0) commit
only if every dannan::agree::Guard's name was last altered at the `changed_at` the guard names: a write that
depends on what was read of other names, without writing them. A name that reads absent has a `changed_at` too, so
a phantom fails its guard; a clear is a change, and so is an abort that puts a name's kept value back, which gets a
new `changed_at`.

The guarantee: **a guarded change is linearized before any change of a guard name that does not refuse it.**
A guard is promised at the prepare, checked by the proposer at the majority, and checked again by every
acceptor at the accept, so nothing about it is kept, and no guard value crosses the wire unless it fails.

- A failed guard is told `guard_failed`, with every guard's value and `changed_at` in `guard_values` and
  `guard_changed_at`, read strictly after the refusal (empty if that read failed): what to try again with.
- `unknown` may be set with it: a replica, often the proposer itself, took the write before the others refused it. Read the name
  strictly to settle it: the write is there, ordered before the change that failed the guard, or never will be.
- Guard an absent name at the `changed_at` a strict read told for it, never at a zero of your own. A name cleared
  long enough is forgotten, its `changed_at` with it; each slot keeps the highest it has forgotten, its **forget
  floor**, and every absent name of the slot without a `changed_at` of its own reads as that (zero until one is
  forgotten). So a name written, cleared and forgotten since it was read fails its guard. Forgetting another name of
  the slot fails it too, once, with nothing of the guarded name altered: try again with what `guard_changed_at`
  tells.
- A guard's name locked by a live transaction fails at once, told `guard_held`: a name being written is not
  unchanged, as WATCH has it, and waiting could go round in a circle between two transactions. A holder already
  committed is finished, and the guard judged on what it wrote.
- A lock says which version of the name it was laid over. Where that is the guarded one, and its transaction is
  aborted, the name was never altered and the guard holds: an orphan, past its lifetime, is aborted and fails no guard.
  `Agreement::change` judges no holder expired; the facade and a transaction do. A lock laid by 0.15, or while a
  replica's store keeps no floors, does not say, and aborted it fails the guard once, as its abort is a change.
- Of two transactions that each guard what the other writes, one commits: the older aborts the younger, whatever its
  lifetime, and only once every guard of its own has been checked.
- `change` takes guards in the changed name's slot. `transact` takes them in any slots, whether or not it writes
  there, and with no names at all: it then commits if every guard held together, and writes nothing. A failing
  guard aborts the transaction, and every name keeps its value. A guard naming a name of the call is refused with
  `std::invalid_argument`.
- Guards all in the slot of the transaction's record cost it no round: they are checked in its commit. In more slots, or
  where a lock on one has to be aborted first, they are checked in one round before it, at the stamp it will commit at. Whoever changes a guard's name after that check
  commits above the transaction; a snapshot that reads past the stamp in between has the checks made again at a
  higher one, within the deadline.
- A guarded change takes no fast path, and reserves none.
- One slot takes at most 4096 guards in a call, and a transaction may have that many in each of its slots. More are
  refused with `std::invalid_argument`, naming the slot and both counts, before anything is sent.
- Every replica of each guarded slot's set must publish `Agreement::guards_advert(space)`, as a 0.16.0 node serving the
  space does; otherwise the call is refused before anything is sent, so an older replica never ignores a guard.

## Unchanged under a prefix: the prefix guard

A dannan::agree::PrefixGuard (0.16.0) commits a change only if nothing whose name begins with a prefix was written,
cleared or created since the names under it were read. A guard needs a name; this one sees a name that did not exist
at the read.

1. `Registers::read_prefix(prefix, ...)` tells the names under the prefix (`Outcome::names`), the version each is at
   (`changed_at`) and their **revision** (`prefix_revision`), an opaque value that any node of the cluster works out alike.
   A cleared name is told until it is forgotten.
2. Read the values needed, each with `read()`. One whose `changed_at` is not what step 1 told has changed since: begin again.
3. `Registers::change(name, guards, PrefixGuard{prefix, revision}, fn, ...)` commits only at that revision. `guards` may be
   empty; with both, both must hold. The name may itself be under the prefix.

`Agreement::read_prefix()` and `Agreement::change()` take the same, with the slot and its set named.

- **The facade needs a separator**, its constructor's last argument: a byte such as `/`. A name's slot is then worked out from the part
  before its first separator, so every name sharing that part is in one slot. A prefix must hold the separator (`a/`, `a/b/`), and
  the changed name must be in the prefix's slot, as every name with the same first part is. Any other prefix is refused
  with `std::invalid_argument`: its names may be in several slots, and a guard sees one.
- Every node's facades for the space must be given the same slot function and separator, as placement already needs.
- **Call `Registers::misplaced()` once at the start.** A name written under another placement, or through `Agreement` in a slot of the
  caller's choosing, would not be seen by the guard. So `read_prefix()` and a change with a prefix guard are refused until a pass over every slot's names has
  been made whole and found none out of place. It tells each such name, the slot it is in and the slot it belongs in, for the system to
  move or forget; then ask again. `checked` false means that the pass was cut short, and says why. It walks the whole space,
  not the prefix alone.
- In `Agreement` the caller names the slot, so a prefix there is of that slot's names alone.
- A failed guard sets `guard_failed`, `prefix_failed` and `prefix_revision`, the revision held now, and `unknown` as above. Never try again with that
  one without reading the names again: it covers the change that failed the guard.
- A revision is compared for equality alone: it says that something changed, not what. It can fail with nothing under the
  prefix altered, never hold where something was: any name of the slot forgotten moves it, once, as does a transaction that
  locked a name under the prefix, even one aborted. Keep forgets rare in a slot guarded this way.
- A live transaction's lock under the prefix ends the change at once, told `guard_held`, as on a guard's name. `read_prefix()`
  waits for it, until its deadline. The facade aborts a holder past its lifetime.
- It is for a prefix of few names: each replica walks every name under the prefix twice for a change, and a read pages through
  them. A store that can walk its names in order answers from the prefix's range alone (`AcceptorStore::load_prefix()`), and a
  page from the page alone (`AcceptorStore::load_page()`); the defaults load the slot. Only names and versions cross the wire, and for a change only where the replicas' revisions differ.
- Measured on one node (Release, `MemoryStore`, 256 slots, every name under one prefix; `dannan-bench names`): at 100,000 names the
  `misplaced()` pass takes 0.69 s and a `read_prefix()` 0.51 s; at 1,000,000, 4.3 s and 4.2 s, with 1.9 GB resident at the peak.
  Both grow with the names, as does the whole-space pass with the space.
- It takes no fast path. `transact()` takes no prefix guard.
- Every replica of the slot's set must publish `Agreement::prefix_advert(space)`, as a 0.16.0 node does while its store keeps
  the floors (`AcceptorStore::keeps_stamp_floor()`) and it has a hash; otherwise the call is refused before anything is sent.

## The order of commit stamps

A transaction commits above every transaction it follows (0.16.0): one whose name it overwrites or reads under
its lock, and one that was guarded by a name it changes. So no snapshot holds the second without the first,
whatever the two nodes' clocks say. Each slot keeps a **stamp floor**, one number that only rises: resolving a
committed transaction raises it to that transaction's commit stamp in the same accept that writes the new
values, a guarded transaction raises that of every slot it has a guard in, and every lock is told it.

- A commit stamp may be higher than it need be, as a slot has one floor for all its names. It is never lower.
- It needs every replica's store to keep the floor (`AcceptorStore::keeps_stamp_floor()`, published as
  `Agreement::stamps_advert(space)`). While one does not, a guarded transaction is refused before anything is
  sent, and any other commits without the floor, as in 0.15: pass `TxnChanged::after` there to commit above a
  stamp you know of.
- It moves with the slot. A slot whose floor is in use is not moved to a joining node whose store keeps none: the
  transfer fails, naming the node, and is made once that node is upgraded. A slot no transaction has used moves
  anywhere.
- It orders transactions. A plain change has no stamp.
- The forget floor (guards, above) is kept, told and moved with it, under the same advert. While a replica's store
  keeps neither, an absent name with no `changed_at` of its own reads as zero, and a guard on it cannot tell that it
  was written and forgotten. A move is never refused for a forget floor: one to a node whose store keeps none can
  lose it.

## Told unknown, and applying once

A change told `unknown` may yet commit: its accept may be held somewhere and taken later. What bounds that
(0.16.0, on `change()` and `transact()`): **once a change's done is posted, no accept of it reaches a majority
after a later change of the same name, proposed by the same node, has committed.** After done the proposer sends
nothing more of it; the later change's ballot is above the first's; and its prepare raised a majority's promise
above that ballot, which every majority meets. So a node that is told unknown, and then commits a change or a
strict read of the name (`Registers::read`, `Agreement::read`), knows the first is settled: in what it read, or
never.

- It is per node. A later change from another node may carry a lower ballot, and says nothing of it.
- A value-less change (`change_deltas`) that makes no delta, its majority all answering one base, commits with
  no accept and settles nothing: a later reader may still adopt the first. Settle with a strict read.
- A restart is covered: the ballot carries the node's epoch, and the fast path is not kept across one.

To apply an operation once, whatever its retries, keep a dannan::agree::AppliedWindow inside the value: the
change function looks the operation's id up and answers its first reply, or notes it with its reply and
changes the value. The window is bounded by count and a horizon, and refuses what it cannot judge rather than
apply twice. In 0.16.0:

- `release(issuer, open)` forgets an issuer's ids below `open`, its lowest counter still open on that name,
  so a window need not hold every finished id until the horizon. A retry of one is told `Noted::released`.
  It rests on the guarantee above: the release is itself a later change from the issuer's node.
- `note_all(batch, now)` notes a batch all or none.
- Format 3 groups ids by issuer, 16 bytes and the reply per id, against format 2's 48. It is chosen per window
  by `AppliedWindowBounds::encoding`; format 2 stays the default, and `release` needs format 3. Turn it on
  only once no node is on 0.15.x, which cannot read it (docs/upgrading.md).
- A restart leaves its old issuer behind, dropped once it holds nothing. A node gone for good is dropped by
  `retire_departed(roster)` at each window's next change; Dannan never reads a hosted value, so it cannot.
- An id is retried only by the process that issued it.

A transaction's function runs at most once, and never after its done is posted or its Registers facade is
destroyed (0.16.0), so it may hold what the facade's owner owns. One whose facade goes first is not run, and
ends not committed. A copy of a facade is a facade of its own.

## Values that are not registers

A system that keeps its own rows takes the steps itself. `Agreement::txn_begin` writes the record and gives
a dannan::agree::Agreement::Transaction. The system lays its intents where it stores its rows, each naming
the transaction and its record's slot, and then calls `commit` or `abort` with every slot it laid one in. Its
**resolver** is called for each slot, with the outcome and the commit stamp, and may be called again for a
slot it has resolved. For its commits to follow one another as a register's do (The order of commit stamps,
above), the change that lays an intent passes `raise_stamp` 0 to `Agreement::change` or `change_deltas`, the
highest `Outcome::stamp_floor` told goes to `commit` as `after`, and the change that resolves a committed intent
passes the commit stamp. A row met with an intent in it is finished by `Agreement::txn_finish`, with the same
resolver, on any node.

A snapshot read at a stamp that meets an intent asks `Agreement::txn_state` with that stamp: a transaction
still pending is then made to commit above it, so the snapshot never sees one of its writes without the rest.

A snapshot read at stamp S keeps later commits out of what it read by raising each slot it read to S: an identity
change (one that gives back the values it is shown) of any name of the slot, with `raise_stamp` S. Once it has
committed, every transaction that commits in that slot stamps above S (0.16.0, a guarantee), whatever the deciding
node's clock says, on the fast path too: its lock is told the floor, as above. The floor only rises, so a raise at or
below it changes nothing and is no error; the outcome tells the floor as it stands. It holds while every replica
publishes `Agreement::stamps_advert`; without that nothing is raised or told.

A row a system changes on its own, outside any transaction, can be stamped the same way: `Agreement::change_stamped`
hands the change a stamp above the slot's floor, from the system's clock or just above the floor, and its accept
raises the floor to it (0.16.0). An acceptor refuses a stamp at or below its floor and tells it, and the change is
made again above. `Outcome::stamp` tells the stamp committed. A change committed after a raise to S is stamped above
S, but a raise orders only changes of its own name: a snapshot that must order a row's stamped changes raises with
an identity change of that row. A change that says it is repeatable, or gives deltas, ends not committed, as made
again it would carry another stamp.

What a hosted system is told of its names, by a commit notice, a repair or `Agreement::recover`, may be an intent
too: check `is_intent` before taking a value. It is never told of a transaction's record.

A notice of a commit that resolves a transaction's intents, committed or aborted, names it in `resolved_txn`, with
`resolved_count` the names that commit resolved, which are all the transaction's names in that slot, each told by
its own notice. A receiver holding a transaction's names apart until it has them all can count them in. Notices are
best effort, as ever: one that waits on the rest asks `txn_state()` under a deadline rather than waiting for notices
that may never come. A 0.15 node's notice advert keeps the fields from it.

A commit that chose a value no notice told of, an accept that reached too few acceptors to be known committed,
taken up by a later change or a strict read, is told as a repair: `previous` empty, `repair` set, applied if newer.

## A delta kept without the value

A change may hand its delta instead of its new value (`Changed::deltas`, `Agreement::change_deltas`), and an
acceptor at exactly the delta's base applies it to the value it holds. Nobody applies a delta before the
acceptors do: Dannan never reads the owner's delta, and a value-less change holds no value to apply it to. An
acceptor's apply at the keep is therefore what stops a wrong delta, by asking for the name whole.

For a store whose values are large, that apply reads the whole value to keep a few bytes. The store's codec may
carry a third call beside `summary` and `apply` (0.16.0):

```cpp
// The summary and length of apply(value, delta) for any value with this summary and length; nothing: it
// cannot tell without the value.
codec.chain = [](const Bytes& summary, uint64_t length, const Bytes& delta) -> std::optional<std::pair<Bytes, uint64_t>> { ... };
```

- It is asked only for a delta whose base is held, never for a whole value. Whether a name is asked for whole is
  decided as before; chain never changes it. Nothing from chain means "not without the value", never "the delta
  does not apply": the store then reads the value and calls `apply`.
- It needs a summary that is a function of the value alone and that a delta advances without the value (a field
  of the owner's record, say). The default, SHA-256 of the value, cannot be advanced, so a codec with `chain`
  and no `summary` is refused when the store is made (`std::invalid_argument`).
- The contract (`AcceptorStore::keep()`) lets a store keep the delta beside its base, with the chained summary
  and length, and make the value when a load or a fetch first wants it, the same after a restart.
- `MemoryStore` asks chain and still applies, since it holds its values. Where chain answered another summary
  or length than apply's result has, or answered for a delta apply refuses, it counts the fault
  (`chain_faults()`), says it once at WARN naming the space it was made with, and goes on by apply. A hosted
  system's own tests should end with `chain_faults()` at 0.

What a store that keeps on chain alone gives up is the apply at the keep. A delta can fail to apply when the
value is finally made for four reasons:

1. the summary does not name one value: a weak summary, or an accept that carries none, lets a delta through
   to a base it was not made for, where the hosted system also changes values outside agreement;
2. `apply` is not deterministic, or not the same function on every replica (two builds during an upgrade);
3. the base or a kept delta is read back damaged;
4. the owner's delta maker made a delta its own `apply` refuses, on a base that is exactly right.

The first three exist today for a store that applies. The fourth is caught today by every acceptor's apply and by
nothing else. The cost, plainly: if every acceptor of a quorum kept such a delta on chain alone, the committed
value is held nowhere. So no durable store keeps on chain alone yet: until Dannan's accept makes sure a delta
has been applied by someone before a quorum can commit it (planned with 0.17.0's batched round), a durable store
applies at every keep, and uses chain as `MemoryStore` does, as a check.

## The sweep: what nobody meets

Two things can be left that no reader or writer comes across:

- **A record whose owner died** before it laid an intent, or after its intents were resolved and before it
  cleared the record. A committed one carries every value it wrote, up to one value's bound.
- **The name of a cleared record.** A deleted name leaves a small state on every replica until it is forgotten.
  A node forgets the names it knows to be cleared in batches (`AgreementTuning::txn_cleared_batch` to a slot,
  `txn_cleared_max` over a space's slots). A batch needs every replica: one made while a replica was away is not
  tried again, and what a node has not yet batched when it stops is left.

`Agreement::txn_sweep()` finishes and forgets both, in the slots its node serves. Nothing calls it for you: **a host
whose space has transactions calls it on every member, after a start and then now and again**, an hour apart, say,
with the node's hybrid stamp, so that a record past its expiry can be aborted, and with its resolver if it lays
intents of its own. It costs a listing of the node's own names and nothing on the network where there is nothing to
finish. Its answer counts what it finished, forgot and left, and says why.

It finishes every slot's records before it forgets any name. A finish needs a majority of a slot's replicas and a
forget every one of them, so **while a replica is away a sweep still finishes every record, and leaves the names**:
`left` counts them, `why` says the first reason, and the next sweep with every replica back forgets them. A forget
waits for its slot's replicas `AgreementTuning::resolve_wait` at most, so a sweep given longer than that for each
such slot still goes through them all (`whole`); one given less stops at its deadline, forgetting.

A host that never calls it loses nothing
and answers nothing wrongly: its replicas' stores grow by a record for each owner that dies at such a moment, and
by some hundred bytes for each transaction cleared while a replica was away.

## Where to read on

- dannan::agree::Registers: change, read, forget, transact.
- dannan::agree::AppliedWindow: find, note, note_all, release, retire_departed.
- dannan::agree::Agreement: transact, txn_begin, txn_finish, txn_state, txn_sweep.
- [Founding and agreement](founding.md): the slots and sets beneath.
- TODO/2026-11-29-atomic-commit.md: the design, and what proves it.
