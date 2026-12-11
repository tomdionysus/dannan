# Atomic commit across slots (item 26), 0.14.0: the design for Mimir and Kvasir

Drafted 2026-11-29 from Mimir's proposal (`../mimir/TODO/2026-11-15-cross-slot-commit-proposal.md`)
and Kvasir's review of it, for both to read before any of it is written. It goes to them once
the register layer's shape (`2026-11-29-register-layer.md`) is fixed, and its code starts the day
the register layer is on develop (the maintainer, 2026-11-24). It is built over the register
layer: intents live in register values, and the record is a register.

## The shape, as proposed and kept

Two-phase commit whose coordinator state is an agreed register (Paxos Commit; Percolator's
primary lock), so no node is a coordinator and any node finishes a transaction another started:

1. **Lock and read**: one change per part, in parallel, each on its own slot and set, laying an
   intent on each name it will write and returning current values. The record's slot also
   writes the record, pending.
2. **Compute**: the hosted system's function, once, on the proposer.
3. **Decide**: one change of the record, pending to committed with every new value, only if it
   is still pending. This is the commit point; the caller is answered here.
4. **Resolve**, after the answer: each intent replaced by its value, or dropped if aborted; then
   the record forgotten once every part is resolved.

Whoever meets an intent finishes it, reading the record: committed, take the record's value;
aborted, the kept value; pending, a reader takes the kept value (ordered before the transaction)
and a writer waits within its deadline, or aborts the record once it has expired. Older wins
between transactions, so none deadlocks and every wait has its deadline (law 2).

## What Kvasir's review changes, taken

- **Intents at the hosted system's granularity.** Dannan owns the record, the decide and the
  finishing. The hosted system lays, finds and resolves intents inside its own value (a row of a
  Kvasir range, a Mimir key that is its own register). Dannan gives the intent's encoding as a
  helper, and the Registers facade can resolve whole-register intents itself (Mimir's case).
- **The conflict rule is the hosted system's.** Older-wins is the default; Kvasir decides at its
  lock table which intent gives way, and Dannan only offers `abort(id)` through the record.
- **The record carries a commit stamp**, from the hybrid clock, chosen at decide after every read
  it must follow.
- **Known writes and interactive transactions.** One-shot `transact()` with a function over the
  read values (Mimir), or a stepwise `Transaction` whose record stays pending across several
  read-write rounds, intents laid as the reads go, written values known at commit (Kvasir).

## The interface

```cpp
namespace dannan::agree {

// Ordered and unique across the cluster and restarts: an older transaction is a smaller id. The
// hybrid clock's stamp at begin (8), the node (16), its epoch (16): a per-node counter first, as the
// proposal had it, would order by node, not by age, and older-wins needs age (2026-11-29).
struct TxnId { std::array<uint8_t, 40> bytes{}; auto operator<=>(const TxnId&) const = default; };

// What an intent says, inside a value the hosted system keeps: whose it is, where its record is,
// and what the value was before it (so a reader of a pending transaction takes that).
struct Intent { TxnId id; Slot record_slot = 0; std::optional<Bytes> kept; };
Bytes encode_intent(const Intent&);
std::optional<Intent> decode_intent(std::span<const uint8_t>);

// One slot's part: its slot, its set as for change(), its names.
struct Part { Slot slot = 0; std::vector<identity::NodeId> replicas; uint64_t version = 0; std::vector<Name> names; };

struct TxnOutcome {
  bool committed = false;
  TxnId id;
  uint64_t commit_stamp = 0;                          // the hybrid clock's, at decide
  std::vector<std::vector<std::optional<Bytes>>> values;  // per part, per name
  Bytes result;
  std::optional<size_t> refused_part;                  // which part refused, and why
  std::string why;
  bool unknown = false;                                // as Outcome::unknown: settled by reading the record
};

// One shot (Mimir): lock and read every part, run `fn` once over all the values, decide.
void Agreement::transact(std::string space, std::vector<Part> parts,
                         std::function<Changed(std::vector<std::vector<std::optional<Bytes>>>)> fn,
                         std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                         std::function<void(TxnOutcome)> done);

// Stepwise (Kvasir): begin() writes the record, pending; each lock() is the hosted system's own
// change over a part, given the id to lay its intents with; commit() decides with the values
// written; abort() decides aborted. extend() moves the record's expiry on, for a long interactive
// transaction. Every step has its deadline; resolving runs after commit or abort's answer.
class Transaction {
 public:
  static void begin(Agreement&, std::string space, Part record_part, std::chrono::milliseconds expiry,
                    boost::asio::any_io_executor, std::function<void(std::shared_ptr<Transaction>, Outcome)>);
  const TxnId& id() const;
  void lock(Part part, Change change, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(Outcome)>);
  void extend(std::chrono::milliseconds expiry, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(Outcome)>);
  void commit(std::vector<std::vector<std::optional<Bytes>>> values, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor, std::function<void(TxnOutcome)>);
  void abort(std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(TxnOutcome)>);
};

// Finishing another's: what a met intent's record says, read strictly; and aborting a pending
// record past its expiry (exactly one of a racing decide and abort wins: one register).
enum class TxnState : uint8_t { pending, committed, aborted, gone };
void Agreement::txn_state(std::string space, const Intent&, std::chrono::milliseconds deadline,
                          boost::asio::any_io_executor, std::function<void(TxnState, TxnOutcome)>);
void Agreement::txn_abort(std::string space, const Intent&, std::chrono::milliseconds deadline,
                          boost::asio::any_io_executor, std::function<void(TxnOutcome)>);

}  // namespace dannan::agree
```

## Mimir's three questions, answered

1. **The record's names.** A reserved prefix in the record's slot, so a record moves with its
   slot by `transfer()` and no store gains state: names beginning `0xFF 0x00 "dannan.txn/"`,
   followed by the id. The register layer refuses a hosted name with that prefix, saying so. A
   hosted system whose names are arbitrary bytes (a Redis key) escapes that one prefix. The
   alternative, a side table beside the slot record, would make every AcceptorStore (Dagda's
   durable one included) keep and transfer new state. **To confirm: is escaping the prefix
   acceptable to Mimir?**
2. **A change meeting an intent costs a strict read of the record's slot.** Accepted: rare under
   older-wins, and only on contended names.
3. **Deadlines.** Two values. The transaction's deadline bounds the caller's wait. The record's
   expiry, after which another may abort it, is that deadline plus the cluster's clock bound
   (0.10.0's), so no node with a fast clock aborts a transaction its proposer still runs; Kvasir's
   long transactions move it on with extend().

## Found while building the register layer: who may propose a part

Acceptors refuse a proposer that is not a member of the set it names (the register layer, 2026-11-29;
it is what keeps a space founded onto some nodes theirs). So a transaction's proposer can lay
intents only in parts whose sets include it. While every set is the genesis set (Mimir's and
Kvasir's clusters today) every node is in every set and nothing changes. Once sets differ (Lugh's
spaces founded onto some nodes; item 3's sets that follow membership), a part whose set excludes
the proposer needs its lock forwarded to a member: a request "lay this part's intents for
transaction T", answered with the part's values, which the member runs as its own change. That
forwarding is the same as item 3's (Mimir's ruling 38). **Proposed:** 0.14.0's transact() and
Transaction take parts on sets that include the proposer, and refuse any other part at once,
saying which; forwarding arrives with item 3 and lifts the limit for both. **To confirm with Mimir
and Kvasir:** does that limit hold any of your 0.14.0 cases?

## Corrections for 0.15.0 (2026-12-10, from reading the first slice; none proven yet)

These replace the text above where they differ. Each gets a failing test before its code.

1. **The record is laid before any other intent.** Part 0 (its names and the record) is locked first;
   the others follow in parallel once it has committed. Laid together, as the first slice does, an intent
   can be met before its record exists, and whoever meets it must write an aborted record and can never
   safely clear it: a late lock of part 0 would then write the record afresh, pending, and the owner
   could commit over a name already given back. It costs one more round. (A transaction of one
   name is better made with `change()`. One part of several names is not one change: a change of several
   names abandoned half way may be finished by another for some of them only.)
2. **A missing record is `TxnState::gone`, never aborted.** The owner may have resolved and cleared it
   between a reader's two reads, and the kept value would then be older than an answered commit. On
   `gone` the reader reads the register again: an intent still there with no record was never decided
   committed, so its kept value stands.
3. **A commit that finds no record writes nothing.** With 1, the owner's record was there, so another has
   decided and cleared it. It is told as aborted when no earlier attempt of the same decide could have
   been taken, and as unknown when one could: the commit may have stood, and been finished and cleared
   by another, before the owner heard. Only the owner commits, so an owner that gives up answers at once
   and gives its names back without deciding the record first.
4. **Clearing.** An aborted record may be cleared by anyone at any time (by 2 and 3). A committed one only
   when every part is resolved, so the record carries each part's slot beside its names and values,
   and a finisher can finish every part, not only the one it met.
5. **Resolving has a deadline of its own**, not the rest of the caller's, which may be nothing.
6. **A function that throws or answers in the wrong shape aborts the transaction**, saying which, and
   does not throw on the executor with the locks laid.
7. **A new value that is itself an intent is refused.** Otherwise a client whose bytes are stored as
   they came could forge one. A hosted system that stores raw bytes in a register it transacts on must
   wrap them.
8. **Separate reads are separate.** Each single read is strict; two reads of two names may fall either
   side of a commit. A caller that needs both as of one moment reads them in a transaction.

The interface for 0.15.0, proposed to Mimir and Kvasir:

- `Agreement::transact(space, parts, now, lifetime, fn, deadline, executor, done, resolved)`, as in the
  first slice: the caller names slots and sets (Mimir's hash tags).
- `Agreement::txn_state()` with `gone`, and `txn_abort()` for a pending record past its expiry.
- `Agreement::txn_finish(space, intent, sets, now, deadline, executor, done)`, new: what whoever meets
  an intent calls. Decided: every part resolved and the record cleared. Pending and expired: aborted,
  then the same. Pending and live: told so, with the id, for the caller to wait or give way. `sets`
  gives the serving set of a slot.
- Older wins inside `transact()`: a younger live transaction in the way is aborted through its record; an
  older one is waited for within the deadline.
- `Registers::transact(names, fn, ...)`, new: groups names into parts by slot, and from then on that
  facade's `change()`, `read()` and `forget()` finish the intents they meet. For Ath and Lir.
- The stepwise `Transaction` (Kvasir) is built over the same pieces.

## Confirmed by Mimir and Kvasir (2026-12-10), with these additions taken

From reading, by all three; nothing is tested yet. The eight corrections stand.

- **Size, told.** The decided record is one value, so all of a transaction's names and new values
  together are at most `max_value` (256 MiB); each kept value travels in its intent. Checked after `fn`
  and before the decide; past it the transaction aborts, and says the size and the bound. More than 256
  parts, or a part of more names than a change carries (the record is one of part 0's), is refused
  before anything is laid.
- **An intent this build cannot read is an error**, never a plain value: the mark with an unknown
  format, or malformed after it, makes `decode_intent()` throw. Otherwise a caller writes over a lock.
- **Notices.** A resolve is a change, so it sends a notice of each name with its value and version,
  whoever resolves it, best effort as every notice is. Laying an intent is a change too: its notice
  carries the intent, and the receiver keeps the version for chaining and not the value. No notice is
  sent for a reserved name. Nor does a repair or `recover()` hand one over (2026-12-11), though the acceptor
  is caught up on it.
- **After `unknown`**, `gone` does not say how it ended. A caller that may retry keeps its own mark in
  each value, and its `fn` answers unchanged values or a decline on seeing it; both give the locks
  back. The header says so, and that without a mark the outcome cannot be learnt once the record has gone.
- **A read of several names without a transaction:** read them all twice; with no `changed_at` moved
  between the two and no intent met, they are the values of one moment. `Outcome::changed_at` is there.
- **Snapshots (Kvasir).** A reader at stamp S that takes a kept value must not find the same
  transaction's new value elsewhere. So a record carries a floor: `txn_state()` with a stamp raises a
  pending record's floor to it in the same change that reads it, and the decide takes a commit stamp
  above the floor and above one the caller gives. Every answer of a decided record has its stamp.
- **Intents a hosted system lays itself (Kvasir).** Its ranges have their own proposers, so it begins a
  transaction, lays its own intents, and commits with the parts' slots and a floor. The values may stay
  out of the record. Resolving is then its own asynchronous function, called once per part with slot,
  id, state and stamp; Dannan clears the record when every part has answered.
  - What it owes: an intent is never laid again for a transaction already resolved there. A lay
    delivered twice, the second after the resolve and after a later write, would be resolved to the
    transaction's value over that write while the record still stands.
- **Who must be in which set.** Only the record slot's set must include the node that begins, decides,
  reads or clears. `transact()`, which lays the intents itself, still needs its node in every part's set.
- **Aborting a live transaction** is a call of its own, named for it (`txn_revoke()`), never part of
  `txn_finish()`, which respects the expiry. Safe, as the record is one register.
- `extend()` has no user, so it is not built.

Proof added: readers at one snapshot over two parts, racing a commit, never see one part new and the
other old.

### The floor's interface (settled 2026-12-10; its tests first, then the code)

- `TxnRecord::floor` (u64, on the wire after `commit_stamp`; the format stays 1, as none is released):
  the highest snapshot a reader has read below this transaction at.
- `txn_state(..., done, std::optional<uint64_t> at = {})`: a reader at snapshot `at`. A pending record's
  floor becomes the higher of the two in the change that reads it; a decided record, or none, is not
  written. Without `at` it is a read, as now. The reader takes the kept value when pending or when
  `commit_stamp > at`, the new one otherwise.
- `TxnChanged::after` (u64, 0): what the function read that the commit must follow, such as the stamp
  of the latest read of a name it writes.
- The decide stamps the highest of `now()`, the record's floor plus 1 and `after` plus 1. It works this
  out inside the change, from the record that change replaces, so a floor raised in a race is never
  missed. The stamp may be ahead of the owner's clock, so the owner's hybrid clock observes it.
- No stamp is above the largest u64, so `at` of that value throws `std::invalid_argument`, and `after` of
  it aborts the transaction, saying so.
- `txn_abort()`'s `done` gains the record, as `txn_state()`'s has: every answer about a committed
  transaction carries its stamp.
- Tests: the record's round trip; the floor raised, never lowered, and left alone without `at`; a decided
  record and a missing one not written; a commit stamp above a floor raised while the decide was held
  back; above `after`; both refusals; the record in `txn_abort()`'s answer.

### The remaining calls' interface (settled 2026-12-10; the tests first, then the code)

- **`txn_revoke(space, intent, replicas, version, deadline, executor, done)`**: `txn_abort()` without the
  expiry; the two share one body.
- **`txn_finish(space, intent, met, serving, now, deadline, executor, done, resolver)`.** `met` is a
  `TxnPart`: where the caller met the intent. An aborted record names no parts and a missing one says
  nothing, so only the place it was met can be given back. `serving` is a function from a slot to its
  `ReplicaSet` (empty: the genesis set); a refusal naming a newer set is followed within the deadline.
  - It begins as `txn_abort()` at `now`. Pending and live: `done(pending, record)`, nothing else done.
  - Committed: every part the record names is resolved, then the record cleared, only if all were.
  - Aborted or gone: the met names that still hold this transaction's intent go back to what it kept;
    an aborted record is then cleared. After `gone` this is safe, as an intent still there was never
    decided committed.
- **Older wins in `transact()`.** A lock that meets another's intent no longer gives up at once. It
  finishes what may be finished, then: an older one (the smaller id) is waited for, trying again with a
  backoff within the deadline; a younger one is revoked, finished, and the lock tried again. A revoke that
  finds it committed finishes it. No deadlock: only the younger waits while it holds. It needs `serving`
  for the other transaction's slots, so `transact()` takes `now`, `lifetime`, `serving` and `resolver` in
  one `TxnOptions` (the call is unreleased).
- **`forget()` declines a name that holds an intent**, saying so. Otherwise a tombstone written over a lock
  ends before the commit it is then ordered after.
- **Registers.** The constructor takes the clock and the lifetime, `Registers(agreement, space, time,
  TxnClock{now, lifetime})`, by default none. `transact(names, fn, deadline, executor, done, resolved)` groups
  the names by slot. Every facade looks for intents in `change()`, `read()` and `forget()`, whether or not it
  transacts itself, since another node's may: a read takes the kept value of a pending one, reads again on
  `gone`, and finishes a decided one; a change or a forget finishes it, or waits within its deadline. One
  with no clock cannot judge an expiry, so it finishes decided ones and otherwise fails saying a
  transaction holds the name.
- **`change_deltas()` is not shown values**, so a hosted system that transacts on such names must tell a
  lock from the summary. The header says so.
- **The stepwise `Transaction` (Kvasir).** `begin(agreement, space, record part, options, deadline, executor,
  done(transaction, outcome))` writes the record, pending. The hosted system lays its own intents with `id()`
  and the record's slot. `commit(slots, after, ...)` decides, the record naming the slots with no names or
  values; `abort(slots, ...)`. The resolver, `(slot, id, state, commit stamp, done(why))`, is then called once for
  every slot given, one whose lay never arrived included; the record is cleared when every one has
  answered without a reason. A finisher that meets a record naming a slot without names calls its own
  resolver for it, and without one leaves the record and says so.

### How the rest is built (settled 2026-12-10, after reading the code; 1 to 3 are written, 4 is next)

1. **A moved slot is followed by the owner too.** `Transacting` gives up on, or cannot resolve, a part whose set
   moved. One static helper in `Agreement`, taken from `Finishing::change` (the slot's bound, then one change
   on a set, again on a newer set a refusal names, up to `tuning.registers_moves`, within a time), answers the
   outcome and the set it ended on. `Finishing`, and `Transacting`'s lock, decide, settle, resolve and clear, use it;
   each keeps the newer set for its next step. `TxnOutcome::moved` (slot and set) tells the caller. The
   record's place is a member of its own (`home`), not `parts[0]`, so the stepwise form can use it.
   Tests: a part's slot moved before the lock, between the lock and the decide, and before the resolve; the
   same for the record's slot.
2. **A finisher can answer early.** A flag on the private `finish_on()`: told once the part it was met in is
   resolved, the others going on within the deadline. Otherwise one slot that cannot be reached holds up
   every name of the slots that can. Older wins and `Registers` use it; `txn_finish()` answers at the end, as now.
   Test: a committed record over two slots, the other slot's replicas blocked, and the name met still written.
3. **`Registers`** is a friend of `Agreement` and holds its core (with copies of the table, the tuning and
   this node's id), not the reference, for every call that may pause: after a pause the Agreement may
   be gone. `forget()` needs a form on the core. `found_on()` keeps the reference.
   - `TxnClock{now, lifetime}`, the constructor's fourth argument, by default none.
   - `read()`: an intent found is finished early, judged at the clock's now (0 with no clock, or one that
     throws); still pending, its kept value is the answer, with the intent's `changed_at`; otherwise read again.
   - `change()`: the wrapper declines on an intent, keeping it apart from the caller's own decline; finished early,
     then tried again after the same doubling pause as a lock (`lock_retry`), until the deadline, which is told as
     "a transaction has the name locked", neither declined nor unknown. A new value that is itself an intent
     fails the change. `forget()` the same, from its declined outcome's value.
   - `change()`, `forget()` and `transact()` refuse a reserved name.
   - `transact(names, fn, deadline, executor, done, resolved)`: `fn` is a `Change` over the values in the order of
     `names`, and the answer an `Outcome` in that order (no `changed_at`). Names are grouped by slot; a part
     whose known set leaves this node out is read first, which learns its set; `TxnOutcome::moved` is learnt.
     Throws `invalid_argument` with no clock; a name given twice, or none, is refused.
4. **Stepwise.** `Agreement::Resolver = function(Slot, const TxnId&, TxnState, uint64_t commit_stamp, function(string why) done)`.
   `Agreement::txn_begin(space, slot, replicas, version, TxnOptions, deadline, executor, done(shared_ptr<Transaction>, Outcome))`
   writes the record; one that fails is cleared behind it. `Transaction`: `id()`, `record_slot()`,
   `commit(slots, after, resolver, deadline, executor, done, resolved)` and `abort(slots, resolver, executor, resolved)`, one of
   them, once (`logic_error` after); bad slots throw with the transaction still usable. Both run on
   `Transacting`, whose parts then have no names: a part with names is resolved by Dannan, one without by the
   resolver. `txn_finish()` takes a resolver last, on the same rule, and then `met` may name nothing.
   - A resolver is called on the transaction's strand, once for every slot given; what it throws is its reason; its
     answer counts once; and one that does not answer within `resolve_wait` is told as that. It is
     given the state as it is (`gone` is to be treated as aborted). After an outcome that stays unknown
     because the record cannot be read, it is not called, and `resolved` says why.
   - An aborted record is cleared even when a slot was not resolved: an intent with no record goes back to what it kept.
   - Dropped without either, nothing is done and the record expires.
   - A record met by nobody (2026-12-11). One whose owner died before laying any intent, and one whose owner died
     between its last give-back and its clear, which when committed carries every value it wrote. And every
     transaction that clears its record leaves a tombstone of its name on every replica.
     - `Agreement::txn_sweep()` finishes and forgets them from this node's own store: a majority holds every record,
       so a call on each member finds all. It is a call and not a timer, because such a death is rare and a timer
       would cost every space a listing of its names.
     - The owner and the finisher forget cleared names in batches, 64 to a slot and 4096 to a space by default,
       because each purge raises the space's floor and costs other names' next one-round change. The purge declines a
       name that holds a value: a committed record deleted before its intents are resolved would undo the commit. A
       batch that fails is left to the sweep, so a node's memory stays bounded while a replica is away.
     - A name with only a promise is left alone: its owner may be laying it at that moment.
     - A store that is catching up is not swept, as its listing is partial, and the answer says so.
   - Settled 2026-12-10, before the code. A `Transaction` holds the agreement's core weakly until its commit or
     abort, as an idle facade does: one kept by a hosted system must keep nothing alive past the node. With the
     agreement gone, the answer is "this node's agreement has ended".
   - A finisher waits for a resolver until its own deadline, the owner for `resolve_wait`.
   - With no slots, commit and abort go straight to clearing the record.
   - The resolver is not in `TxnOptions`: only the stepwise form's user lays intents of its own. So a `transact()` or a
     `Registers` call that meets one left committed on a register waits for it until its deadline; its
     system finishes it by `txn_finish()` with the resolver.
   - Settled with the code, 2026-12-10. The `done` a resolver is given holds nothing of the node: a hosted system may
     keep it past the io context, where a strand may not be destroyed. Only the timeout holds what waits.
   - An abort does not write the record aborted first, as `transact()` does not: nobody else can commit it, and
     it is cleared once the slots have been told.
   - A move learnt at begin is told with the commit's, in `TxnOutcome::moved`.
   - A commit with the agreement gone is not `unknown`: none was tried, so the transaction can only expire.

**A hole, by reading (2026-12-10):** `HlcClock::now()` throws while the node's clock is out of bounds, and
`decide()` calls it on the executor with every lock laid. It must abort the transaction, saying so. The
one at begin throws to the caller, with nothing laid: the header says so.

## Merge-class writes

Ruled (a) (ruling 29): Mimir's cross-slot MSET and DEL go through transact() as agreement-class
writes; a minority side refuses them.

## Proof (to be written before the code)

- In SimNodes, with crashes of the proposer between every pair of steps: every transaction ends
  committed or aborted everywhere, never both, and no reader sees some of its writes without the
  rest.
- A transaction whose proposer dies after the decide is finished by the next change that meets
  its intent.
- Two transactions on the same names: the older commits, the younger aborts or waits, within
  their deadlines.
- A record moves with its slot by transfer(), and the transaction still finishes.
