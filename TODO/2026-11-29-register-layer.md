# The register layer (item 2), 0.13.0: the interface for the consumers to read

Drafted 2026-11-29 for Mimir, Kvasir, Louhi and Lugh to read before any of it is written (the
stack plan's rule: each consumer confirms the shape first). It sits on `agree::Agreement`
(agree/agreement.h), changes nothing there that a consumer calls today, and adds five things:
the register facade, operation ids with an applied window, ordered versions, commit notices with
gap reporting, and recovery. The needs it answers are in `2026-11-20-stack-plan.md`: Mimir 2a to
2d, Kvasir's 2, Louhi's 2 and 3, Lugh's register calls.

## 1. Registers: a space's registers by name

```cpp
namespace dannan::agree {
class Registers {
 public:
  // One space's registers, over `agreement`. Cheap; make one per space and keep it.
  Registers(Agreement& agreement, std::string space);

  // Changes `name`: `fn` is given its current value (none: absent) and returns the new one, or
  // declines (Changed with no values: refused, nothing written). The slot is slot_of(name); the set
  // is found, not named: the genesis set until an acceptor says otherwise, then the set it names,
  // kept per slot. A refusal naming a newer set is retried on it within the deadline.
  void change(Name name, std::function<Changed(std::optional<Bytes> current)> fn, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  // A strict read of `name` (only what a majority holds; a minority side is refused).
  void read(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  // Deletes `name` (Agreement::forget).
  void forget(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  // The set this facade last learned serves `slot`: the genesis set until told otherwise.
  ReplicaSet serving(Slot slot) const;
};
}
```

- Outcome is Agreement's: `unknown` is reported, never resolved for the caller. Lugh treats it as
  refused (failing closed); Mimir settles it with its applied window (section 2).
- **A decline is told apart** (Lugh, 2026-11-29): `Changed` gains `declined`, and Outcome gains
  `declined`, set with `committed` and `unknown` false and `values` holding the current value
  the function was given. Nothing is written. So "the function said no" (a replayed TOTP step:
  "wrong code") is never confused with "not decided" (a minority side, the deadline, unknown:
  503). A decline is answered from the attempt's own read, so it is as strict as a read.
- **The function** may run more than once (a retry on a newer set, contention): it must be a pure
  function of `current`. It runs on the Agreement's executor (the node's io context), never the
  caller's, and must not wait.
- Names are any bytes up to 64 KiB (agree/wire.h max_name).
- A cluster of one commits at once on itself, with no peers (Kvasir's rule: nothing special-cases
  one node); a test proves it for change, read, forget and decline.
- **A space served by only some nodes** (Lugh's registers only by Lugh nodes): the slot table and
  its genesis set are the cluster's, one per cluster (a node whose table differs is refused), so
  a hosted system never makes its own Agreement. Unfounded slots are served by the genesis set as
  version 0. A space that must not be is founded onto its own set:

```cpp
  // Founds the space (Agreement::found) and transfers every slot onto `set`, one deadline for all.
  // Repeatable: a slot already on `set` is left. Committed when every slot is on it.
  void found_on(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline,
                boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
```

  Serving with the owner's capability (`serve(space, "lugh", store)`) already keeps other nodes
  from writing; found_on keeps them from voting, so none can refuse or stall a change.
- Thread-safe; completions posted to `executor`, never inline. Every call has its deadline.
- Until item 3 (replica sets follow membership), the set only moves when a hosted system calls
  transfer(); the facade follows such a move by the refusal that names the new set.
- **Only the slot's set proposes** (found while writing it, 2026-11-29): acceptors refuse a
  proposer that is not a member of the set it names, which is what keeps a space founded onto
  some nodes theirs. A node outside the set, told so by a refusal, is answered at once with
  `serving` set and a reason, never left to its deadline. Forwarding a change to a member is
  item 3's (Mimir's ruling 38).
- A space with its own slot scheme (Mimir's hash tags) keeps calling Agreement with its slot.

## 2. Operation ids and the applied window

```cpp
// Unique across the cluster and every restart: the node's id, its durability epoch, and a counter.
struct OperationId {
  std::array<uint8_t, 40> bytes{};  // node (16), epoch (16), counter (8, big-endian)
  auto operator<=>(const OperationId&) const = default;
};
OperationId Agreement::operation_id();  // thread-safe, never repeats

// A value's record of operations already applied to it, with each one's reply, kept inside the
// value by the hosted system's own encoding (encode() and decode()). Bounded by count and by a
// horizon measured against the proposing node's wall clock.
class AppliedWindow {
 public:
  struct Bounds { size_t count = 1024; std::chrono::milliseconds horizon{120000}, ahead{5000}; };
  explicit AppliedWindow(Bounds bounds = {});
  static AppliedWindow decode(std::span<const uint8_t> bytes, Bounds bounds = {});  // throws on malformed
  Bytes encode() const;
  // The reply an operation was applied with, or nothing if it was not.
  std::optional<Bytes> find(const OperationId& id) const;
  // Notes `id` as applied with `reply`, issued at `issued_unix_ms` (its first try's, by the
  // wall clock). Ids past the horizon are dropped first, and the spans of issue times dropped are
  // remembered, at most 8. Refuses, rather than apply twice: full of live ids (full); not held and
  // issued within such a span (too_old: perhaps applied); issued more than `ahead` past `now`
  // (ahead). 0.15.0.
  Noted note(const OperationId& id, Bytes reply, uint64_t issued_unix_ms, uint64_t now_unix_ms);
  size_t size() const noexcept;
};
```

The change function does the rest: `if (auto reply = window.find(op)) return {unchanged, reply};`
otherwise apply, `note()`, and write the window back with the value. A retry after `unknown` then
answers once. Optional: Louhi's changes recognise their own mark and need none of this.

## 3. Ordered versions

```cpp
// A ballot as 40 bytes whose byte order is the ballot's order: counter (8, big-endian), node, epoch.
Bytes version_of(const Ballot& ballot);
std::optional<Ballot> ballot_of(std::span<const uint8_t> version);  // nothing for malformed
```

A register's version is its `changed_at`, the ballot of the change that last altered it.

## 4. Commit notices, with gaps reported

```cpp
struct Notice {
  std::string space;
  Slot slot = 0;
  Name name;
  Bytes version;                 // version_of(changed_at) after the commit
  Bytes previous;                // version_of(the changed_at it was derived from); empty for a new name
  std::optional<Bytes> value;    // inline when at most agree.notice_inline bytes; else read it
  bool deleted = false;          // a forget's tombstone
};
struct ServeOptions {
  // Called once per notice received for a name this node serves, on `executor`.
  std::function<void(Notice)> on_committed;
  boost::asio::any_io_executor executor;
};
void Agreement::serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store, ServeOptions options = {});
```

- After a change that altered a value commits (change, change_deltas, forget), the proposer sends
  one notice to every replica of the slot, itself included when it is one. Best effort, at most
  once, a notification with no reply: never retried and never waited for. A read sends none.
- The inline bound is the node setting `agree.notice_inline`: default 4 KiB, at most 16 KiB (the
  maintainer, 2026-11-29). A larger value, or a delta change, sends the version only.
- **Gaps** are reported by chaining, per name: each notice carries the version it replaced. A
  receiver whose view holds version X for the name and is given `previous` other than X has
  missed a change, and reads the name (or catches the slot up). A name the receiver does not
  hold, with a non-empty `previous`, is a gap too. Dannan keeps no per-name state for this: the
  receiver's view already holds each version. (A per-slot sequence, first ruled, would need one
  register every commit in a slot also writes, serialising the slot's names: the maintainer
  chose chaining with anti-entropy, 2026-11-29.)
- **Anti-entropy** (in 0.13.0, the maintainer, 2026-11-29), opt-in per space with
  `ServeOptions::anti_entropy` (an interval; zero, the default, is off): it repairs what chaining
  cannot see, a lost notice for a name never changed again.
  - Per slot this node serves, Dannan keeps one 32-byte digest of what it has delivered: the XOR
    over the slot's names of SHA-256(name, version). Each notice delivered XORs out
    (name, previous) and XORs in (name, version), so it costs O(1) and no per-name state. A
    notice whose `previous` was never delivered spoils the digest, which is the point: that is a
    gap.
  - Each interval, slot by slot in turn, the digest is compared with the same digest computed
    from a ready peer replica's states (`load(slot, {}, every=true, values=false)`, its
    changed_at per name). A mismatch seen on two rounds running (a single one may be an accept
    not yet committed) repairs the slot: its names are paged from the peer, strictly read in
    batches, and each is delivered as a notice with `repair` set and `previous` empty; the
    receiver applies those newer than it holds and ignores the rest. The digest is then reset to
    what was delivered.
  - A restart starts with no digest; recover() delivers every register and sets it.
  - Its cost: one value-less load of the slot at a peer per slot per interval, and a slot's full
    re-read only on a mismatch. Counted in Status: rounds, mismatches, repairs, names repaired.

```cpp
struct Notice {
  // ... as above, and:
  bool repair = false;  // delivered by anti-entropy: apply if newer, previous is empty
};
struct ServeOptions {
  // ... as above, and:
  std::chrono::milliseconds anti_entropy{0};  // each slot compared once per interval; 0: off
};
```

## 5. Recovery

```cpp
// For a store that restarted without its state: finds every slot of `space` whose set includes
// this node, pages each slot's names from a ready replica (never a whole slot in one message),
// catches them up in batches, hands each register to `on_register` (slot, name, value, version),
// and calls the store's caught_up() at the end. Committed when every such slot is caught up; `why`
// names the first that was not. Since 0.15.0: waits recovery_wait first, takes a slot's names from
// enough replicas to meet every majority, and asks a silent replica again until the deadline (below).
void Agreement::recover(std::string space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                        std::function<void(Slot, const Name&, const std::optional<Bytes>&, const Bytes& version)> on_register,
                        std::function<void(Outcome)> done);

// AcceptorStore gains, defaulting to nothing: told when recover() has caught every slot up, so the
// store may say ready(). MemoryStore sets itself ready.
virtual void caught_up() {}
```

- Names are paged by a new request answered from `load(slot, {}, every=true, values=false)`, so
  no store gains a method. Each answer also carries the slot's record, which is how a node that
  lost everything learns which slots it serves. Paging a slot of 10^6 names loads the slot once
  per page; a store with a ranged load is a later addition if that proves slow.
- Waits: every page and every batch has the call's deadline; nothing waits without one.

### What 0.15.0 changes, and why

The first build could let a recovered node vote against what it had forgotten. Each case has a test
in `agree_registers_test.cpp` (`Recovery.*`, `PromiseLife.*`):

1. **Names from one replica.** A register, or a promise for a name never written, that only the lost
   node and one other held was missed. A slot's names are now the union from enough of the other
   replicas to share a node with every majority: both others of three, three others of five.
2. **A promise forgotten in the restart, counted after it.** A proposer still collecting promises
   could count one the node gave before it restarted, though the node had since voted for another
   value under a lower ballot. A proposer now counts a promise for at most `agree::promise_life`
   (10 s) and never past its call's deadline, and `recover()` waits `agree::recovery_wait` (**11 s**,
   a tenth more, for clocks that run at different rates) before it reads anything. A deadline within
   the wait is refused at once, saying so. A cluster of one does not wait. Only the collecting of
   promises needs the bound: a complete prepare majority always meets the recovery's read.
3. **A slot with no names, or one that has moved.** It was left with no record, so the node could vote
   in a set that no longer served it. Every slot is caught up once, names or none. The names answer
   says whether the move in its record is known to be committed (`NamesAnswer::pending`): a committed
   one is recorded, and one left unfinished is finished.

A slot none of whose replicas answers is asked again until the caller's deadline, since nodes
restarting together are not ready for a while.

Limits: the bound trusts a steady clock that does not stop, so a proposer whose whole machine was
suspended could still count an old promise. A caller that recovers by `catch_up()` alone owes the same
wait, from its restart.

## Wire and settings

- Two core message types: `agree_notice` (28), answered at once with `ok` and never waited on (a
  request, so it runs through the agreement's one call seam, and the simulation's world carries
  it), and `agree_names` (29) with `agree_names_reply` (116). Dannan's wire v1 gains them; an
  older peer answers them unrecognised. A notice goes only to the replicas whose advert
  `agree.notices/<space>` says they asked, so a space that wants none costs nothing.
- One node setting, `cluster.agree.notice_inline` (under cluster.* with the others).

## What is not in 0.13.0

- Replica sets following membership (item 3): the facade follows a move it is told of, and
  Dannan does not yet drive transfer() itself.
- Multi-name changes: atomic commit (item 26) in 0.14.0, whose design goes to Mimir and Kvasir as
  soon as this shape is fixed.
