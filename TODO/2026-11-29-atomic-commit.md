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
