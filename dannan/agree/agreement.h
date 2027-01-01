//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Leaderless per-key agreement over the cluster: the runtime around caspaxos.h's rules.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/agree/operations.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/txn_step.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/net/codec.h"
#include "dannan/net/message.h"
#include "dannan/net/progress.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/sched/work.h"
#include "dannan/status/log.h"

/// Leaderless per-key agreement (TODO/2026-11-15-agreement-design.md, and docs/guide/founding.md):
/// a hosted system serves its space's acceptors with a store of its own, and changes registers from
/// any node; Dannan stores nothing.
namespace dannan::agree {

/// How long an attempt's first round lets each prepare, accept and fetch move nothing, no byte of its
/// request or answer, before a silent acceptor counts as not answering and the attempt retries, or a
/// fetch moves to the next holder; doubled with each attempt of a change, and never past its deadline,
/// so one silent acceptor never holds a change until its deadline. A value still crossing is not silence.
inline constexpr std::chrono::milliseconds first_round{250};

/// Why a call to a peer brought no answer. `standing` when the peer refused the request for good: it is larger
/// than the peer, or a session to it, will ever queue (413 too_large), or the peer cannot read it or it names what cannot be (400
/// invalid_request, 0.16.0), so asked again it is refused again, and a change that a majority refuses so ends at
/// once with the reason rather than at its deadline. A plain reason is not standing.
struct DANNAN_API Unanswered {
  /// The reason, as the transport or the peer gave it.
  std::string why;
  /// True when the peer refused for good: asked again, it refuses again.
  bool standing = false;
  /// True when the peer answered with a refusal (0.16.0), so the request was not carried out there: told apart
  /// from silence, after which it may have been. Always so when `standing`.
  bool refused = false;

  /// No reason.
  Unanswered() = default;
  /// A reason, standing when `for_good`, a refusal when `refusal` or `for_good`.
  Unanswered(std::string reason, bool for_good = false, bool refusal = false) : why(std::move(reason)), standing(for_good), refused(refusal || for_good) {}
  /// A plain reason, never standing.
  Unanswered(const char* reason) : why(reason) {}
};

/// What a peer's error reply tells the caller (0.16.0): always a refusal, and standing when it is of the request
/// itself, 413 or 400 invalid_request, not of the moment. A transport fault is never one: a frame that cannot be read ends its
/// session, and the call with it, with no reply. A caller's own transport uses it to say what the node's does.
DANNAN_API Unanswered refused_by(const net::Refusal& refusal);

/// One space's acceptor state, the hosted system's to keep: in memory (MemoryStore), or durably
/// before keep() says it is done.
///
/// Called one request at a time per space; `done` may be called from any thread, never inline from
/// a store's lengthy work on the caller's strand. Names are kept per slot, and each slot has its
/// record.
class DANNAN_API AcceptorStore {
 public:
  virtual ~AcceptorStore() = default;
  /// What is held for `names` in `slot`: the slot's record, the space's floor, and one state per name
  /// in order (a name never seen is a default AcceptorState).
  /// @param every Held::names and Held::states go on with every other name held in the slot, in any
  ///   order: a transfer moves them all.
  /// @param values without, each state's value is left empty, with `has_value` and `summary` saying
  ///   what is held (a value-less prepare).
  virtual void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) = 0;
  /// What is held under `prefix` in `slot`, for a prefix guard (0.16.0): the slot's record, the space's floor, and every
  /// name that begins with `prefix` (an empty one: every name), each once and in any order. A name holding
  /// only a promise, or cleared, is one of them, and so is one accepted under an older set. No value is
  /// wanted but a transaction's intent (is_intent()), which is given whole; any other is left empty, with `has_value` saying one
  /// is held. The default loads the whole slot, values and all, and drops the rest: a store that can walk its
  /// names in order answers from the prefix's range alone.
  virtual void load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done);
  /// A page of it (0.16.0): what load_prefix() gives, but only the names after `after` (none: from the first), in name order
  /// (name_before()), and at most `limit` of them; fewer than `limit` say the prefix ends there. A names page, and so a recovery, a
  /// repair, Registers::names() and Registers::misplaced(), and a prefix page, and so Registers::read_prefix(), ask for a slot page
  /// by page. The default calls load_prefix() and sorts and cuts what it gives, so each page costs the whole prefix, and going
  /// through a slot of n names about n * n / limit: a store that walks its names in order answers from the page alone.
  virtual void load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done);
  /// What keep() did: everything, or nothing.
  struct Kept {
    /// Kept, durably.
    bool kept = false;
    /// Not kept, and these names (by index in `held`) asked for whole: their delta could not be
    /// applied. Not kept with this empty: it could not keep at all, and the request is refused.
    std::vector<size_t> need_whole{};
  };
  /// Keeps all of `held` for `slot`, as one durable step, all of it or nothing: the record, the
  /// floor, and each name's state (a default state may be dropped).
  /// - `set_version` is kept with its state. A state stored before 0.15.0 has none: the store gives it
  ///   the version of the slot's `served` set once, durably, for every name of the slot, before the slot's record can
  ///   change. Worked out again at a later load, after the slot has moved, it would make a state from before the move
  ///   count. On a node that a move leaves out it is the old set's still.
  /// - A state carrying a value is given the store's summary of it, at most max_summary bytes.
  /// - A store that merges such a value into the one it holds must not where the state says `replaces`: what
  ///   it holds is from before the slot moved, and the name may have been forgotten since. `replaces` is not
  ///   kept, and load() never gives it.
  /// - A store that also changes a value outside agreement (a merge write) counts that write as replicated only
  ///   on a replica whose state for the name has the `set_version` of the set that serves the slot: an older
  ///   state is answered as never accepted.
  /// - A state with `has_value` and no value keeps the value and summary already held.
  /// - A state with a `delta` has it applied, in place, to the value held at exactly its `base`, and
  ///   the result summarised. Every delta is checked before any is applied; one the store cannot
  ///   apply answers `need_whole`, and nothing of `held` is kept.
  /// - A store may keep a delta without applying it (0.16.0) where its codec's chain (MemoryStore::Codec::chain)
  ///   answers the summary and length the delta leaves: it keeps those, and the delta beside its base. It then owes
  ///   the value at the first load() or value() that wants it, the same bytes, summary and total as a store that
  ///   applied at the keep, and across a restart at any point between: the base, each delta and their order are
  ///   durable before `done`. A delta that does not apply when the value is made is state lost after it was answered
  ///   kept: the store gives no value it could not make, stops being ready() before it answers anything further, and
  ///   is caught up. A made value whose summary or length is not the chained one is not state lost: the store stays
  ///   ready and answers the summary of the value it made from then on. No durable store keeps this way on trust
  ///   yet (docs/guide/transactions.md, "A delta kept without the value"); MemoryStore applies at every keep.
  ///
  /// "Kept" means it survives a crash at any point after `done`.
  virtual void keep(Slot slot, const Held& held, std::function<void(Kept)> done) = 0;
  /// The same, told where to note its steps (0.16.0). A store whose keep of a large value can take longer than
  /// the caller's round (AgreementTuning::first_round) notes each write it finishes, and the caller waits on; one that
  /// notes nothing is taken for stuck after a round without progress, and the attempt is made again. Note only work
  /// done, never from a timer. The default notes nothing and calls keep() above.
  virtual void keep(Slot slot, const Held& held, std::function<void(Kept)> done, net::Progress progress) {
    (void)progress;
    keep(slot, held, std::move(done));
  }
  /// What value() answers.
  struct Fetched {
    /// The value, or only what lies past the `since` asked with: all of it, or a part of it.
    Bytes bytes;
    /// Whether `bytes` is only what lies past `since` (false: the whole value).
    bool past = false;
    /// Where `bytes` begins in what it is part of (0.16.0).
    uint64_t offset = 0;
    /// The size of what `bytes` is part of; none: `bytes` runs to its end (0.16.0).
    std::optional<uint64_t> total{};
    /// The store's summary of the version of the value `bytes` is from (0.16.0); empty: none. Each piece
    /// of a fetch carries it, so a fetcher that finds it changed mid-fetch (a merge write outside agreement)
    /// starts again rather than join pieces of two versions.
    Bytes summary{};
  };
  /// The value of `name` held at exactly `ballot`, for a proposer's fetch; nothing if the name holds
  /// another ballot or no value. With `since` (a summary this store gave, asked for by the owner's
  /// reduction), it may answer only what it keeps past that summary, in the owner's form, saying so
  /// with `past`; it may always answer whole instead.
  ///
  /// A fetch is answered in pieces: `offset` and `length` (0.16.0) are the piece asked for now. A store
  /// may answer just that range, copying nothing else, or any part that holds it, or the whole; a part
  /// that ends before the piece does must reach the value's end. What it answers beyond the piece is
  /// kept by the Agreement for the same fetch's next pieces, so the store is asked once per fetch. The
  /// default loads the name and answers the whole value; a store holding large values answers the range.
  virtual void value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, uint64_t offset, uint64_t length,
                     std::function<void(std::optional<Fetched>)> done) {
    (void)since;
    (void)offset;
    (void)length;
    load(slot, std::vector<Name>{name}, false, true, [ballot, done = std::move(done)](Held held) {
      if (held.states.size() == 1 && held.states[0].accepted == ballot && held.states[0].value)
        return done(Fetched{std::move(*held.states[0].value), false, 0, std::nullopt, std::move(held.states[0].summary)});
      done(std::nullopt);
    });
  }
  /// Whether this acceptor may vote: false after a restart that lost its state, until it has caught
  /// up. A store that votes with lost state can commit two values for one name.
  virtual bool ready() const = 0;
  /// Whether this store keeps SlotState::stamp_floor and SlotState::forget_floor with the rest of a slot's
  /// record, as durably as a promise (0.16.0). The same for the store's life. The default says no, as a store that
  /// writes the record field by field would drop a floor without a word. While any replica's store of a slot says
  /// no, a guarded transaction there is refused, any other takes its stamp without the floor, and a forgotten name
  /// reads as one never written. A purge erases its names and raises the forget floor in one keep(), and both must
  /// be held or neither. A store that has lost a floor has lost state, as one that lost a promise has: it is not
  /// ready().
  virtual bool keeps_stamp_floor() const { return false; }
  /// Every slot record the store holds, for the slot advert after a start. The default holds none,
  /// and the advert fills as requests arrive.
  virtual void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) { done({}); }
  /// Told when Agreement::recover() has caught every slot this node serves up (0.13.0), so a store
  /// that lost its state may say ready() from now on. The default does nothing.
  virtual void caught_up() {}
};

/// One step of a transaction in a slot whose set does not hold the node that began it (0.16.0): the member that made
/// it, and those that were asked first.
struct DANNAN_API ForwardedStep {
  /// A member that was asked and did not make the step, or did not say so.
  struct DANNAN_API Passed {
    identity::NodeId member;  ///< Which.
    bool unknown = false;     ///< It did not answer, or could not say: it may have made the step, or may yet. Else it did not.
    std::string why;          ///< What it answered, or how it was not heard.
  };
  TxnStep::Kind kind = TxnStep::Kind::read;  ///< Which step.
  Slot slot = 0;                             ///< The slot it is made in.
  /// The member whose answer was taken: this node, where the slot moved to a set that holds it. None: no member answered.
  std::optional<identity::NodeId> member;
  std::vector<Passed> passed;  ///< Those passed over before it, in the order asked.
};

/// How a transaction ended that neither committed nor was declined (0.16.0), by type: what a hosted system maps to its
/// own answers, so that `why`, which is for a person, is never parsed. In every kind but `unknown` the transaction did
/// not commit and never will: every name goes back to the value its intent kept.
enum class TxnEnded : uint8_t {
  /// It committed or was declined (`committed`, `declined`), or the outcome is not a transaction's.
  none,
  /// Refused as made: the transaction as given can never succeed. It was refused at start for how it was formed (its
  /// parts, names, slots or sets), its function threw or answered what cannot be used, or its new values together are
  /// past one value's bound (`max_value`). Nothing of it stands. Beginning it again unchanged ends the same way: change
  /// it, or tell the caller it cannot be done.
  refused,
  /// Aborted with nothing written, by contention: another transaction aborted it or took its lock back, its first lock
  /// was lost, or a guard had changed or is held (`guard_failed`, `guard_held`). Nothing is wrong with the transaction:
  /// begin it again, as a new one, from what the names and guards now hold, leaving a pause between tries that grows.
  aborted,
  /// Not reached: it could not be carried through in the time given, and nothing is known to be wrong with the
  /// transaction itself. Too few acceptors answered, a member asked for a step did not make it, the deadline came while
  /// another transaction held a name, or this node could not go on (its clock gave no stamp, its agreement has ended, a
  /// replica does not yet serve what a guard needs). Nothing of it stands. The same transaction may succeed once the
  /// cluster is reached: try later, or tell the caller it is unavailable.
  unreached,
  /// `unknown` is set: the commit was tried and it cannot be told from here whether it was taken. Never "nothing
  /// written": settle it first, by reading the record (txn_state()) or the caller's own mark in what it writes, and
  /// begin again only with a function that declines on seeing that mark.
  unknown,
};

/// What an agreement call did, and who said what: never a boolean.
struct DANNAN_API Outcome {
  /// Whether it committed.
  bool committed = false;
  /// Committed: one value per name (none: absent).
  std::vector<std::optional<Bytes>> values;
  /// Committed: the ballot that last altered each name (a fencing token). A name never written, or forgotten
  /// since, reads as `forget_floor`, so a guard that holds it passes until the name is written, or another name
  /// of the slot is forgotten.
  std::vector<Ballot> changed_at;
  /// Committed: the change's result, from the attempt that committed.
  Bytes result;
  /// The ballot it committed at.
  Ballot ballot;
  /// The acceptors that took the last round. Registers::transact() (0.16.0): TxnOutcome::accepted, refused and silent,
  /// the round that decided the transaction's record, told when it committed and when it is `unknown`.
  std::vector<identity::NodeId> accepted;
  /// Those that refused it.
  std::vector<identity::NodeId> refused;
  /// Those that did not answer.
  std::vector<identity::NodeId> silent;
  /// Not committed: why. A set refusal names the set the slot is served by.
  std::string why;
  /// Not committed, and an accept of this change may have been taken and built on: it may have taken
  /// effect, once (never twice). Settle it by reading back, or by the owner's own mark in the value.
  /// Never set when committed.
  bool unknown = false;
  /// A set refusal: the set that serves the slot now, and its version.
  std::optional<ReplicaSet> serving;
  /// A transfer: the names it carried to the new set. read_prefix(): the names under the prefix, in byte order, a cleared
  /// one above the forget floor included, each one's `changed_at` beside it.
  std::vector<Name> names;
  /// Unfinished transfers this call finished on its way.
  uint32_t finished = 0;
  /// Attempts made, retries included.
  uint32_t attempts = 0;
  /// Committed in one round, on the fast path.
  bool fast = false;
  /// forget(): every replica held the tombstone and was told to purge it.
  bool forgotten = false;
  /// The change's function declined (Changed::decline, 0.13.0): nothing was written, `committed`
  /// and `unknown` are false, and `values` hold what the function was given, read from a
  /// majority. Told apart from not decided (a minority side, the deadline, unknown).
  bool declined = false;
  /// change_deltas(): the acceptors that needed a name whole, which it does not carry; the owner
  /// catches them up by its own copy, or by an identity change().
  std::vector<identity::NodeId> need_whole;
  /// A guarded change (0.16.0) refused because a guard's name was altered since the guard's ballot:
  /// not committed. This attempt wrote nothing, unless `unknown` is set too: an acceptor took its accept before the rest
  /// refused it, as the proposer's own may, and it is settled as any unknown is.
  bool guard_failed = false;
  /// A guarded change refused because a guard's name is held by a live transaction's intent: told at once,
  /// not waited out (a name being written is not unchanged). Not committed; this attempt wrote nothing.
  bool guard_held = false;
  /// guard_failed: each guard's value as a strict read after the refusal found it (none: absent), in
  /// the guards' order; empty when that read did not commit within the deadline.
  std::vector<std::optional<Bytes>> guard_values;
  /// guard_failed: the ballot that last altered each guard's name, as `guard_values` was read.
  std::vector<Ballot> guard_changed_at;
  /// A change with a prefix guard (0.16.0) refused because something under the prefix was written, cleared or forgotten, or
  /// created, since the guard's revision, or a name of the slot was forgotten; `guard_failed` too, and `unknown` as there.
  bool prefix_failed = false;
  /// read_prefix(): the prefix's revision, for a PrefixGuard. prefix_failed: the revision as it is now, read after the refusal,
  /// empty when that read did not commit within the deadline; a caller that guards by it without reading what changed
  /// writes over it unseen.
  Bytes prefix_revision;
  /// Committed, by a call that asked for the slot's stamp floor of a set whose every store keeps it (0.16.0): the
  /// highest its acceptors told. Empty where it was not asked for, or a replica's store keeps none.
  std::optional<uint64_t> stamp_floor;
  /// Committed, by change_stamped(): the stamp the committed attempt's change was handed.
  std::optional<uint64_t> stamp;
  /// Committed: the slot's forget floor (0.16.0), the highest its acceptors told; zero where nothing was ever
  /// forgotten there, or a replica's store keeps no floors.
  Ballot forget_floor;
  /// A transaction (0.16.0): TxnOutcome::forwarded. Not carried in a forwarded operation's answer, which has none.
  std::vector<ForwardedStep> forwarded;
  /// Registers::transact() (0.16.0): TxnOutcome::ended, how a transaction that neither committed nor was declined ended.
  /// `none` from every other call: a change of one register, a read, a forget, a transfer and the stepwise calls
  /// (txn_begin(), txn_state(), txn_finish() and the rest) leave it so, and say how they ended by the fields above.
  /// Never sent: a forwarded operation's answer has none.
  TxnEnded ended = TxnEnded::none;
};

/// What Agreement::seed() did.
struct DANNAN_API Seeded {
  /// Whether the node now holds, or said it needs none of, everything this one had to send.
  bool complete = false;
  /// Not complete: why.
  std::string why;
  /// The set that serves the slot, where that node's record, or this one's, is settled on a newer one.
  std::optional<ReplicaSet> serving;
  /// Names offered to the node.
  size_t names = 0;
  /// Those it lacked, sent with their values and kept.
  size_t sent = 0;
  /// Those values' bytes.
  size_t bytes = 0;
};

/// A commit notice (0.13.0, the register layer): a change that altered a register committed, told
/// to the slot's replicas that asked for notices. Best effort and at most once: never retried and
/// never waited for. Gaps are seen by chaining: `previous` is the version the change replaced, so
/// a receiver whose view holds another version, or none for a name with a `previous`, missed one.
/// A commit that adopted what no notice told of (an accept that reached too few acceptors to be known
/// committed, chosen by this commit, a strict read's included) is told as a repair (0.16.0): `previous`
/// empty and `repair` set, applied only if newer, as some receivers may hold it already.
struct DANNAN_API Notice {
  /// The space and slot.
  std::string space;
  /// The slot.
  Slot slot = 0;
  /// The register.
  Name name;
  /// version_of(changed_at) after the commit.
  Bytes version;
  /// version_of(the changed_at it replaced); empty for a name that held nothing.
  Bytes previous;
  /// The new value, inline when it is at most the inline bound (and not a value-less change's);
  /// otherwise read it. A name a transaction has locked carries the intent (is_intent()): keep its
  /// version for chaining, not its value; another notice follows when it is resolved.
  std::optional<Bytes> value;
  /// The register now holds nothing (a forget's tombstone, a change to absent).
  bool deleted = false;
  /// Delivered by repair, not by a commit: `previous` is empty, and a receiver applies it only if
  /// it is newer than what it holds.
  bool repair = false;
  /// The commit resolved this transaction's intent on the name, committed or aborted (0.16.0): the
  /// transaction. Best effort like every notice: a receiver that holds some of a transaction's names
  /// and waits for the rest asks txn_state() under a deadline rather than waiting on notices. Never
  /// sent to a node whose notice advert is 0.15's, which cannot read it.
  std::optional<TxnId> resolved_txn;
  /// With resolved_txn: how many of the commit's names it resolved, which are all that transaction's
  /// names in this slot, each told by its own notice.
  uint32_t resolved_count = 0;
};

/// The inline bound's default (the maintainer, 2026-11-29): the node setting agree.notice_inline.
inline constexpr size_t default_notice_inline = 4096;
/// The ceiling's default: the most a notice carries inline, sent or taken (agree.notice_ceiling;
/// 0.13.0, the audit: the node's to set, alike on every node).
inline constexpr size_t max_notice_inline = 16384;

/// How a space is served beyond its store.
struct DANNAN_API ServeOptions {
  /// Told each notice for a name of this space this node serves, on `executor` (empty: the
  /// Agreement's). Empty: no notices are asked for, and none are sent here.
  std::function<void(Notice)> on_committed;
  /// Where on_committed runs.
  boost::asio::any_io_executor executor;
  /// Anti-entropy (0.13.0, opt-in, needs on_committed): each slot this node serves is compared with
  /// a replica's once per interval, and repaired when what notices told this node differs from what
  /// the replicas hold two rounds running (once may be an accept not yet committed). It finds what
  /// chaining cannot: a lost notice on a name never changed again. A repair delivers each of the
  /// slot's registers as a Notice with `repair` set. A transaction's record (is_reserved()) is neither
  /// compared nor delivered, as no notice tells of one. Zero, the default: off.
  std::chrono::milliseconds anti_entropy{0};
};

/// What anti-entropy has done for a space on this node, for Status.
struct DANNAN_API AntiEntropyStats {
  /// Slots compared.
  uint64_t rounds = 0;
  /// Comparisons that differed (or found nothing known yet).
  uint64_t mismatches = 0;
  /// Slots repaired.
  uint64_t repairs = 0;
  /// Registers delivered by repairs.
  uint64_t names_repaired = 0;
};

/// How long a proposer may count the promises of one prepare: a majority of them not complete within
/// it of the prepare's start is dropped, and the prepare made again under a new ballot (0.15.0). Not
/// a tuning, as every node relies on every other's: past it, a promise an acceptor forgot in a
/// restart is counted by nobody.
///
/// Measured on each node's own steady clock, which stops while its machine is suspended: a proposer
/// suspended between a promise and its count, and woken after the promiser recovered, may still count it.
inline constexpr std::chrono::milliseconds promise_life{10000};
/// How long Agreement::recover() waits before it reads anything, so that every promise this node gave
/// before its restart is past promise_life; a tenth more, for clocks that do not run at one rate.
/// Whoever recovers by catch_up() alone owes the same wait, from the restart.
inline constexpr std::chrono::milliseconds recovery_wait = promise_life + promise_life / 10;
/// The deadline to give Agreement::recover() for reads that each take up to `step`: recovery_wait, then
/// `step`. Derived here so that no caller's deadline falls within the wait, where recover() refuses it.
constexpr std::chrono::milliseconds recovery_deadline(std::chrono::milliseconds step) { return recovery_wait + step; }

/// The runtime's pacing and bounds (0.13.0, the audit: the caller's, these defaults as before).
/// None of it is on the wire, so nodes of one cluster may differ.
struct DANNAN_API AgreementTuning {
  /// An attempt's first round's wait for each answer (agree::first_round). A prepare's is never
  /// longer than promise_life. It decides when the attempt goes on without a silent replica, never when an accept is
  /// given up (0.16.0): that is the change's own deadline.
  std::chrono::milliseconds first_round = agree::first_round;
  /// How many times the round's wait doubles, attempt by attempt; at most 30.
  uint32_t round_doublings = 16;
  /// How long a value a store answered whole is kept for its fetch's next pieces once the fetch stops
  /// asking (0.16.0): a proposer that moved to another holder, or gave up. The last piece lets it go at once.
  /// Zero: nothing is kept, and each piece asks the store. Throws std::invalid_argument below zero.
  std::chrono::milliseconds fetch_keep{1000};
  /// The most bytes a space keeps for fetches at once (0.16.0). A fetch whose part would pass it keeps
  /// nothing, and its next piece asks the store again. Zero: nothing is kept.
  uint64_t fetch_keep_bytes = max_value;
  /// The most bytes one accept to a peer may take (0.16.0). A change whose accept too few replicas of a set could
  /// be sent ends before any is sent it, committed nowhere, its reason naming the size and this bound. A node lowers
  /// it to what its sessions queue (session_limits.outbound: 120 MiB by default).
  size_t max_send_bytes = std::numeric_limits<size_t>::max();
  /// The ceiling on a retry's random pause; it grows 1, 2, 4 ... ms up to this. Zero: a retry
  /// pauses 1 ms, unjittered.
  std::chrono::milliseconds retry_jitter{50};
  /// The ceiling on a transaction's pause before it looks again at a name that an older one holds; it
  /// grows 1, 2, 4 ... ms up to this. Each look is a round on the older one's record too.
  std::chrono::milliseconds lock_retry{100};
  /// How long an acceptor holds a slot's other changes back after the last step it saw a move of the slot
  /// take (0.15.0): a busy slot's writers would otherwise pass the move's ballot over and over. A move that
  /// takes no step, its driver dead or its joining nodes out of reach, is passed once this is over, and tried
  /// again it holds the slot only once in eight times this long. Values that the move's driver must fetch or
  /// send whole are no step until they arrive: more than these where they take longer. 0: nothing is held back.
  std::chrono::milliseconds move_hold{500};
  /// How long a commit notice waits for its answer before it is let go.
  std::chrono::milliseconds notice_wait{2000};
  /// How long a recovery or repair waits for one replica's page of a slot's names before it asks
  /// the next.
  std::chrono::milliseconds page_wait{1000};
  /// How many slots found() rounds at once; at least 1.
  uint32_t found_window = 16;
  /// How many names a recovery or repair reads in one strict read; at least 1.
  size_t catch_up_batch = 256;
  /// How many name lists the fast path remembers, the oldest forgotten first; 0: no fast path.
  size_t fast_path_entries = 65536;
  /// How many times one Registers call, or one step of a transaction, follows a refusal to a newer set.
  uint32_t registers_moves = 8;
  /// How long each step of resolving a transaction may take once its caller has been answered: what
  /// is left of the caller's deadline says nothing of it.
  std::chrono::milliseconds resolve_wait{30'000};
  /// How many cleared transaction records of one slot this node forgets at a time, in one purge
  /// (0.15.0): a cleared record leaves its name and ballots on every replica until one does. A purge makes
  /// the next one-round change of other names take two. 0: none is forgotten here, all are left to
  /// Agreement::txn_sweep().
  size_t txn_cleared_batch = 64;
  /// How many cleared records of one space, over all its slots, may wait for that; past it the slot with
  /// the most is forgotten at once.
  size_t txn_cleared_max = 4096;
};

/// One slot's part of a transaction (atomic commit, 0.15.0): its slot, its set as for change(), and
/// its names. Where the proposing node is not in the set, the set's members make the part's changes (0.16.0).
struct DANNAN_API TxnPart {
  /// The slot.
  Slot slot = 0;
  /// Its replica set, as for change().
  std::vector<identity::NodeId> replicas;
  /// The set's version.
  uint64_t version = 0;
  /// Its names, none reserved. May be empty where it has guards.
  std::vector<Name> names;
  /// Names of its slot that must be unchanged (0.16.0), as for change() with guards, whether or not the part
  /// writes any. A failing guard aborts the transaction. Guards on the first part alone are checked in the
  /// commit round; with any on another part, all are checked in a round before it.
  std::vector<Guard> guards{};
};

/// What a transaction's function makes of every part's current values (part by part, name by
/// name): the new values in the same shape and a result; or a decline, and nothing is written.
struct DANNAN_API TxnChanged {
  /// New values, part by part, name by name (none: absent).
  std::vector<std::vector<std::optional<Bytes>>> values;
  /// The caller's result.
  Bytes result;
  /// Nothing is written: the transaction aborts, told as declined.
  bool decline = false;
  /// What the commit must follow, such as the latest snapshot a name it writes was read at: the commit
  /// stamp is above it.
  uint64_t after = 0;
};

/// What transact() did: never a boolean.
struct DANNAN_API TxnOutcome {
  /// Whether it committed: its record decided committed, so every part's new values are the
  /// transaction's, whatever is still being resolved.
  bool committed = false;
  /// The function declined: nothing was written.
  bool declined = false;
  /// The transaction.
  TxnId id;
  /// The hybrid clock's stamp chosen at decide.
  uint64_t commit_stamp = 0;
  /// Committed: the new values, part by part.
  std::vector<std::vector<std::optional<Bytes>>> values;
  /// Committed: the function's result.
  Bytes result;
  /// Not committed: the part that could not be locked, when one could not.
  std::optional<size_t> refused_part;
  /// Not committed: why.
  std::string why;
  /// Not committed, and the decide may have been taken: settled by reading the record.
  bool unknown = false;
  /// Aborted because a guard had changed: guard_values and guard_changed_at say how each guard stands, as
  /// read strictly after the refusal (empty if any slot's read failed).
  bool guard_failed = false;
  /// Aborted because a guard's name is held by a live transaction's intent: told at once, as in Outcome.
  bool guard_held = false;
  /// With guard_failed: every guard's value, part by part, guard by guard (none: absent).
  std::vector<std::optional<Bytes>> guard_values{};
  /// With guard_failed: every guard's changed_at, in order.
  std::vector<Ballot> guard_changed_at{};
  /// The slots found on a newer set than the caller named, and that set: where to begin next time.
  std::vector<std::pair<Slot, ReplicaSet>> moved{};
  /// Every step that members of a set without this node were asked for (0.16.0), in the order they ended, up to this
  /// answer. Those that resolve the transaction come after it: `resolved` says whether they all were made.
  std::vector<ForwardedStep> forwarded{};
  /// Neither committed nor declined: how it ended, by type (0.16.0), so that `why` need not be read to choose what to
  /// do next. `none` when committed or declined; `unknown` exactly when `unknown` is set; else `refused`, `aborted` or
  /// `unreached`, with the flags above keeping their meaning (`guard_failed` and `guard_held` go with `aborted`).
  /// Transaction::commit() answers it as transact() does.
  TxnEnded ended = TxnEnded::none;
  /// Who said what, as in Outcome (0.16.0): the acceptors that took the last round of the commit of the transaction's
  /// record, the round that decided it or found it decided. Told when committed, and when `unknown`, where it is who
  /// was asked for a commit that may have been taken; empty on every other ending, and where the record's set does not
  /// hold this node and no member of it answered. Made by a member of the record's set, the round is that member's.
  ///
  /// A transaction of guards alone writes no record, and commits on its checks, one round in each guarded slot, each
  /// with its own replica set. Its lists are those rounds taken together: `accepted` is every node that took every
  /// check asked of it, `refused` every node that refused any, and `silent` the rest of those asked; each sorted, and
  /// no node twice. The lists then span the guarded slots' replica sets and are not one round's: every check had a
  /// majority of its own set, yet with more than one guarded slot `accepted` may hold fewer than a majority of any.
  std::vector<identity::NodeId> accepted{};
  /// Those that refused that round, or any check of a transaction of guards alone; as `accepted` says.
  std::vector<identity::NodeId> refused{};
  /// Those asked that had not answered when it was decided; as `accepted` says.
  std::vector<identity::NodeId> silent{};
};

/// A recovery's caller's choices (Agreement::recover).
struct DANNAN_API RecoverOptions {
  /// The caller states that no other node can have counted a promise of this one: a cluster of one that lost its
  /// store, founded again by this act. Refused where the genesis set or a slot advert heard names another node. Off,
  /// a recovery that hears from no other node fails, saying so; it is never taken for alone.
  bool alone = false;
};

/// Leaderless per-key agreement over the cluster, as Context::agreement().
///
/// Each space a hosted system serves is divided into slots (slot_of()), each served by a replica set
/// whose acceptors vote on every change to its names. Anything in the stack that can use agreement
/// uses this, and builds no consensus of its own. Every call takes a deadline, an executor and a
/// `done` posted to it once; every call may be made from any thread.
///
/// An acceptor's votes never depend on its node's clocks (0.16.0, stated for Mimir): an Agreement is given no wall
/// clock, its steady clock times only its own waits and deadlines, and its acceptor reads no hybrid stamp. A node
/// whose clock is out of bounds, or whose HlcClock::issuing() is false, still promises and accepts, so its peers'
/// changes commit on its vote; what it cannot do is stamp, so its own transactions are refused at their beginning
/// (TxnClock).
///
/// @code
/// auto& agreement = context.agreement();
/// agreement.serve("mine", "mine", std::make_shared<agree::MemoryStore>(executor, true));  // on every serving node
/// const auto slot = agree::slot_of(name, agreement.table().slots);
/// agreement.change("mine", slot, {name}, replicas, version, [&](auto current) {
///   agree::Changed out;
///   out.values.assign(current.size(), new_value);
///   return out;
/// }, {}, std::chrono::seconds(5), executor, [](agree::Outcome out) {
///   if (!out.committed && out.serving) { /* the slot moved: retry on out.serving */ }
/// });
/// @endcode
class DANNAN_API Agreement {
  struct Transacting;

 public:
  /// The way to call a peer: the reply's payload, or nothing and why. Told once. `deadline` is the most the
  /// call may take; `silence`, when not zero, how long it may go with nothing moving either way (no byte of the
  /// request or the answer) before the peer counts as silent and the call is given up; zero, only the deadline ends it.
  /// A round bounds an acceptor's silence, not the time a large value takes to cross, and an accept is sent with none
  /// (0.16.0): its change's deadline is its own, and a round only decides when the change goes on without it. `moving` is noted each time the call does move,
  /// from any thread, so a member making a forwarded operation tells its forwarder of it; an empty one counts nothing. `as` is the class the request and its
  /// answer travel in, always on the control lane. Returned (0.16.0): what gives the call up, `done` then told of no answer, if it was not told already; never
  /// empty, and it keeps nothing of the call alive.
  using Call = std::function<contract::Cancel(const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline,
                                              std::chrono::milliseconds silence, net::Progress moving, sched::WorkClass as,
                                              std::function<void(std::optional<net::Bytes>, Unanswered)> done)>;
  /// Whether a node advertises `capability` (a space's owner's).
  using Advertises = std::function<bool(const identity::NodeId& node, const std::string& capability)>;
  /// Runs `task` once `after` has passed on the injected time: retries' backoff and the deadline.
  /// Empty: a timer on the executor reading the time source. The simulation harness gives its own,
  /// so a run's every wait is an event in its world.
  /// The task's contract::Cancel is returned (0.16.0), with the contract's guarantees.
  using Schedule = contract::Schedule;
  /// Sets this node's advert `key` to `value`, or withdraws it (none).
  using Publish = std::function<void(const std::string& key, std::optional<net::Bytes> value)>;
  /// Every node's advert `key`, by node.
  using Adverts = std::function<std::vector<std::pair<identity::NodeId, net::Bytes>>(const std::string& key)>;
  /// Told when a node with no genesis set is sent a request naming a table not its own: it fetches
  /// the founding record from `from` and adopts it, then calls `then`, once, whatever came of it,
  /// and the request is served again (founding.h).
  using Unknown = std::function<void(const identity::NodeId& from, uint64_t table, std::function<void()> then)>;
  /// Gives the store `space` is served from, made from the one serve() was given (0.16.0): the node's served-spaces gate,
  /// which holds a store back from voting until its space is named and acknowledged (placement/served_gate.h). Called
  /// once per serve() that is not refused, before the space votes, on serve()'s thread; must not wait.
  using Wrap = std::function<std::shared_ptr<AcceptorStore>(const std::string& space, std::shared_ptr<AcceptorStore> store)>;

  /// The advert a node's served slots of `space` are published under: one bitmap of ceil(slots / 8)
  /// bytes, bit i (slot i % 8 of byte i / 8, low bit first) set where this node's record says it
  /// serves slot i. A hint, never authority: the acceptors' records and their refusals are the truth.
  /// Held empty from serve() until the space's first slot is noted, so its room in a record at the
  /// advert cap is kept (0.16.0); an empty one names no slot.
  static std::string slot_advert(const std::string& space) { return "agree.slots/" + space; }
  /// The advert a node's slot table is published under: its fingerprint (table_fingerprint), a u64.
  /// A node whose table differs is refused when it joins, as well as at every agreement request.
  static std::string table_advert() { return "agree.table"; }
  /// The advert a node publishes while it asks for `space`'s notices: a proposer sends a commit's
  /// notice only to the replicas that publish it.
  static std::string notice_advert(const std::string& space) { return "agree.notices/" + space; }
  /// The advert a node publishes while it serves `space`, saying its acceptors check guards (0.16.0): a
  /// guarded change is made only on a set every node of which publishes it.
  static std::string guards_advert(const std::string& space) { return "agree.guards/" + space; }
  /// The advert a node publishes while it serves `space`, saying its acceptors tag each fetched piece with the
  /// value's summary (0.16.0): a fetcher asks for the tag only from a node that publishes it, as a 0.15 node
  /// refuses the request that asks.
  static std::string summaries_advert(const std::string& space) { return "agree.summaries/" + space; }
  /// The advert a node publishes while it serves `space` with a store that keeps the stamp floor and the
  /// forget floor (0.16.0, AcceptorStore::keeps_stamp_floor()): both are raised and asked for only where every
  /// replica publishes it.
  static std::string stamps_advert(const std::string& space) { return "agree.stamps/" + space; }
  /// The advert a node publishes while it serves `space`, saying its acceptors check a prefix guard (0.16.0): its store
  /// keeps the floors, which a revision is of, and it has a hash to make one with. A change with a prefix guard is made
  /// only on a set every node of which publishes it.
  static std::string prefix_advert(const std::string& space) { return "agree.prefix/" + space; }

  /// The runtime's pacing and bounds (AgreementTuning).
  using Tuning = AgreementTuning;

  /// The cluster's slot table, fixed for its life once it has a genesis set.
  struct Table {
    /// The slot count.
    uint32_t slots = default_slots;
    /// The genesis set, which serves a slot no acceptor has recorded, as version 0. Empty until
    /// configured or founded (adopt).
    ReplicaSet genesis;
  };

  /// The node builds its own; a test or the simulation may build one directly.
  /// @param executor runs the proposers' and acceptors' steps.
  /// @param epoch the node's durability epoch, so a restart never reuses a ballot.
  /// @param publish and @p adverts carry the slot advert; without them there is none.
  /// @param tuning the runtime's pacing and bounds.
  /// @param unknown looks up a table this node does not have while it has no genesis set; without
  ///   it, such a request is refused.
  /// @param memory the node's ledger, charged with what a holder keeps for a fetch begun again past
  ///   fetch_keep_bytes (sched::MemoryOwner::fetch_kept); outlives the agreement. Without it nothing is
  ///   charged and that copy is kept all the same.
  /// @param hash makes the revisions of prefix guards; every node of a cluster has the same algorithm. Outlives the
  ///   agreement. Without it this node serves no prefix guard.
  /// @param wrap each served store goes through it (Wrap); without it a store is served as given.
  /// @param log says a stop called from inside one of the owner's own ports (stop()); without it nothing is said.
  /// @throws std::invalid_argument for a table of no slots or more than max_slots, or a tuning with
  ///   a first round or page wait of zero or less, more than 30 doublings, a negative jitter or
  ///   notice wait, or a window or batch of 0.
  Agreement(boost::asio::any_io_executor executor, identity::NodeId self, identity::NodeId epoch, Table table, Call call, Advertises advertises,
            const contract::TimeSource* time, Schedule schedule = {}, Publish publish = {}, Adverts adverts = {}, Tuning tuning = {}, Unknown unknown = {},
            sched::RetainedMemoryLedger* memory = nullptr, const crypto::Hash* hash = nullptr, Wrap wrap = {}, std::optional<status::ScopedLogger> log = {});
  /// Ends the agreement before its owner frees what the ports reach (0.16.0, Node's stop order, step 4). From here no
  /// port is called again: every space is closed, its queued requests refused, and no answer, advert or call reaches
  /// the owner. A port call already running is waited for until it returns, not until its `done`: a store whose call
  /// returns before its work is done (AcceptorStore) finishes that work on its own, and its owner stops it after this.
  /// A call outstanding on the network is not waited for: its ending is brought forward and posted, as at the
  /// destructor. A second stop does nothing.
  /// Called from inside one of the ports, it closes the same way without waiting, since that port's own call holds
  /// what the wait would take. It says so at error level, as a fault: its owner must stop it from outside.
  /// Thread safety: any thread. Waits: for a port call under way, which is the owner's code.
  void stop();
  /// Stops it, as stop() does, which ends every call in flight. Each call's ending is posted to the executor its caller passed (the executor rule),
  /// and so runs after this destructor has returned (0.16.0, the contract stated for Kvasir). Before destroying an
  /// Agreement, its owner stops or drains those executors, or keeps alive whatever the calls' completions capture:
  /// a completion that runs after what it reaches is gone reads freed memory. Dannan cannot see what a caller's
  /// completions capture, so nothing here checks it; AddressSanitizer finds it.
  ~Agreement();
  /// Not copyable.
  Agreement(const Agreement&) = delete;
  /// Not copyable.
  Agreement& operator=(const Agreement&) = delete;

  /// What an agreement's end brought forward (0.16.0): the waits it took back and posted, and the
  /// waits asked for after it, each posted as it was asked. A count after the end that keeps growing
  /// is a path that books again on a closed core without looking.
  struct BroughtForward {
    /// Waits still booked at the end, taken back and posted.
    uint64_t at_end = 0;
    /// Waits asked for after the end, posted as asked.
    uint64_t after_end = 0;
  };
  /// Reads the counts, from any thread, before the end and after it: the reader outlives the
  /// agreement. Waits on nothing.
  std::function<BroughtForward()> brought_forward() const;

  /// Serves `space`'s acceptors on this node from `store`, to proposers advertising `capability`
  /// (only the owner's nodes vote or write).
  /// @throws std::invalid_argument for an empty or overlong space, or one already served.
  void serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store);
  /// As above, with commit notices asked for (ServeOptions::on_committed).
  void serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store, ServeOptions options);

  /// What anti-entropy has done for `space` here; nothing when it is not on for it.
  std::optional<AntiEntropyStats> anti_entropy(const std::string& space) const;

  /// How many slots of `space` this node still owes to their sets (0.16.0): a change committed by exactly half of an even
  /// set, the first of two alone say, is owed until more than half hold it. Settled in the background; one that stays
  /// above zero says a member is away, and what it lacks may be on one disk. Zero for a space not served here.
  size_t owed_slots(const std::string& space) const;

  /// The inline bound for the notices this node sends: a value at most this long travels in the
  /// notice. The node sets it from agree.notice_inline.
  /// @throws std::invalid_argument above the ceiling (set_notice_ceiling, max_notice_inline by
  ///   default).
  void set_notice_inline(size_t bytes);
  /// The most a notice carries inline, sent or taken: a notice whose value is longer is refused
  /// (400). The node sets it from agree.notice_ceiling; every node of a cluster sets the same. An
  /// inline bound above it is lowered to it.
  void set_notice_ceiling(size_t bytes);
  /// Stops serving `space`.
  void unserve(const std::string& space);

  /// The slot table, as it is now: its genesis set is empty until one is configured or founded.
  Table table() const;
  /// The table's fingerprint, as carried on every request: table_fingerprint of the slots and
  /// genesis set as configured, or of the founded record once adopted.
  uint64_t fingerprint() const;
  /// Takes the founded genesis set and the record's fingerprint: the one change from no genesis set
  /// to one. Adopting the same again does nothing. Thread-safe; waits on nothing.
  /// @throws std::invalid_argument for an empty set, or when it has a different one already.
  void adopt(ReplicaSet genesis, uint64_t fingerprint);
  /// The tuning it was built with.
  const Tuning& tuning() const noexcept;
  /// This node's id: a proposer must be a member of the set it names.
  const identity::NodeId& self() const noexcept;

  /// This node's own record of `slot`, as its store holds it: which set serves the slot, and the set it is
  /// moving from while that is not settled. Nothing when `space` is not served here. What one node
  /// records, not what a majority does: it may be behind.
  /// @throws std::invalid_argument for a slot past the table.
  void recorded(std::string space, Slot slot, boost::asio::any_io_executor executor, std::function<void(std::optional<SlotState>)> done);

  /// A new operation id: this node's id, its durability epoch and a counter, so no node and no
  /// restart ever issues one twice (Mimir 2c). Thread-safe; waits on nothing.
  OperationId operation_id();

  /// The nodes whose advert says they serve `slot` of `space`, sorted: where to look first for a
  /// slot that has moved. A stale or wrong hint costs one refusal, which names the set and its
  /// version. Empty when no node advertises it.
  std::vector<identity::NodeId> hint(const std::string& space, Slot slot) const;

  /// Changes `names`, all of `slot`, together over `replicas` (version `version` of the slot's
  /// configuration): `change` is given their current values and returns the new ones and a result.
  ///
  /// Retries above any higher ballot it hears of, with backoff, finishing a transfer to its set that
  /// it finds unfinished, until committed, refused for its set (`Outcome::serving` says which serves
  /// the slot), or `deadline` passes on the injected time. A change is never applied twice: a retry
  /// that cannot tell whether another proposer built on an earlier accept of it ends
  /// `Outcome::unknown`, unless the change says it is repeatable (Changed::repeatable). A `change` or a
  /// `reduce` that throws ends it, not committed, with what was thrown in `Outcome::why`.
  ///
  /// Once done is posted, the change is done with, whatever it says (0.16.0, a guarantee): no accept of it
  /// reaches a majority after a later change of the same name proposed by this node has committed, a
  /// strict read() included, and nothing of it is sent after done. So an Outcome::unknown is settled by the
  /// node's next act on the name: that act either holds the change's effect, ordered first, or the
  /// change never takes effect. It holds across this node's restarts (the ballot carries the epoch) and on
  /// the fast path. It says nothing about a later change of the name proposed by another node, whose
  /// ballot may be lower. change_deltas() is the exception: a delta change may commit with no accept,
  /// which raises no acceptor's promise past an earlier change's.
  /// @param reduce how a majority's answers become each name's current value; empty: the
  ///   highest-ballot answer's.
  /// @param raise_stamp for a system that lays a transaction's intents itself (txn_begin(), 0.16.0): the stamp the
  ///   slot's floor is raised to as this commits, or 0 to be told it alone. The change that lays an intent passes 0,
  ///   and the highest Outcome::stamp_floor told of any is passed to Transaction::commit() as `after`; the
  ///   change that resolves one of a committed transaction passes its commit stamp. So a transaction commits above
  ///   every one it follows. A snapshot read at S passes S with an identity change of any name of the slot: every
  ///   transaction that commits in the slot after it stamps above S (0.16.0, a guarantee). The floor only rises, so a
  ///   raise at or below it is a silent no-op, and Outcome::stamp_floor tells it as it stands. Nothing is raised or
  ///   told unless every node of the set publishes stamps_advert(). A raise orders only stamped changes of its own
  ///   name (change_stamped()): one of another name, taken by a minority before the raise, may still commit below it.
  /// @throws std::invalid_argument for more than one name, as a change of several could be half taken:
  ///   transact() changes several together. A read may name several.
  void change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
              std::optional<uint64_t> raise_stamp = std::nullopt);
  /// change(), stamped (0.16.0, Kvasir's): `change` is handed a stamp above the slot's stamp floor as the accept finds it,
  /// and the accept raises the floor to it. Each acceptor refuses an accept whose stamp is at or below its floor, telling
  /// the floor, and the change is made again above it. The stamp is taken from `now`, the hosted system's clock, or just
  /// above the floor where the clock is behind it; Outcome::stamp tells the committed change's. So a change committed
  /// after a raise to S is stamped above S. A raise orders only changes of its own name: one of the stamped change's
  /// name either holds the change, read before it, or the change commits above it or never, while an accept of the
  /// change taken by a minority before a raise of another name may still commit below that raise. A change that says
  /// it is repeatable (Changed::repeatable) or gives deltas ends not committed, its outcome known: made again, it would
  /// be made under another stamp. It is refused unless every node of the set publishes stamps_advert().
  /// @throws std::invalid_argument for other than one name, or no change or clock.
  void change_stamped(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, StampedChange change,
                      std::function<uint64_t()> now, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                      std::function<void(Outcome)> done);
  /// change(), guarded (0.16.0): it commits only if every guard's name was last altered at the guard's
  /// ballot (Guard; of an absent name, the changed_at a strict read told for it; a clear is a change). The
  /// guards are promised in the prepare and checked at its majority, and each acceptor refuses the
  /// accept should a guard's name have been promised above its ballot since. Nothing is written to a
  /// guard's name, and its value is not sent unless the guard fails.
  ///
  /// The guarantee: a guarded change is linearized before any change of a guard name that does not
  /// refuse it. Its accept may still reach a majority after such a change has committed; only an
  /// observer that sends no accept can see that (names(), a commit notice, a store's own view, read_prefix(), a
  /// change_deltas() that makes no delta). A strict read, a change, or a transaction sees the two in that order.
  ///
  /// A guard whose name holds a transaction's intent: the transaction is finished if decided (txn_finish(),
  /// judging no expiry) and the guards checked again, where one that was aborted fails no guard whose version its
  /// intent says it was laid over (Intent::base); one still live fails the call at once with
  /// `guard_held`, since a name being written is not unchanged. A failed guard ends the call with
  /// `guard_failed` and every guard's value read strictly. Never on the fast path, and it reserves
  /// nothing for one. No guards: change() as above.
  /// @throws std::invalid_argument as change() does, and for a guard naming one of `names` or another
  ///   guard's name. Refused, before any prepare is sent, unless every node of the set publishes
  ///   guards_advert().
  void change(std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards, std::vector<identity::NodeId> replicas, uint64_t version,
              Change change, Reduce reduce, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
              std::optional<uint64_t> raise_stamp = std::nullopt);
  /// change() above, guarded by a prefix too (0.16.0): made only if nothing under `prefix.prefix` in this slot was written,
  /// cleared or created since read_prefix() gave `prefix.revision`, checked in the round that commits. `guards` may be empty; with both, both
  /// must hold. The name changed may itself be under the prefix.
  ///
  /// **A prefix here is of one slot's names.** The slot is part of which register is meant, so the same name in another slot is another
  /// register, and is not looked at. agree::Registers, which places names itself, takes only a prefix whose names are all in one slot.
  ///
  /// Compared for equality alone. Any forget() in the slot alters the revision, so the guard then fails once though nothing under the
  /// prefix changed; clearing a transaction's record does not. A refusal sets `guard_failed`, `prefix_failed` and the
  /// `prefix_revision` held now: read the names again before guarding by it. A transaction's intent under the prefix is
  /// treated as on a guard's name: finished if decided, and `guard_held` at once if live. Finishing one
  /// writes its name, so a transaction under the prefix fails the guard even where it aborted.
  ///
  /// It costs each replica a walk of every name under the prefix, twice. Other changes in flight in the slot are made again once, at a
  /// higher ballot.
  /// @throws std::invalid_argument as the guarded change() does, and for a prefix longer than a name may be, or a revision
  ///   that is empty or longer than max_revision. Refused, before any prepare is sent, unless every node of the set publishes
  ///   prefix_advert(), and guards_advert() where there are guards.
  void change(std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards, PrefixGuard prefix, std::vector<identity::NodeId> replicas,
              uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
              std::function<void(Outcome)> done, std::optional<uint64_t> raise_stamp = std::nullopt);
  /// A strict read of what is under `prefix` in `slot` (0.16.0), an empty prefix being every name: Outcome::names and `changed_at`, and their
  /// `prefix_revision` for a guarded change. No values: read() gives them, each with the `changed_at` to match against
  /// these. Dannan's own names are left out.
  ///
  /// Every name told was committed at the version told. It is no snapshot over them, and need not be: a guard by the revision holds only while every one is
  /// still at the version read. It makes no promise, so it sends no writer round again, but a name found at fewer than a majority is read strictly first, and a
  /// transaction's intent is finished or waited out, until the deadline.
  /// @throws std::invalid_argument for a slot out of the table, or a prefix longer than a name may be.
  void read_prefix(std::string space, Slot slot, Bytes prefix, std::vector<identity::NodeId> replicas, uint64_t version, std::chrono::milliseconds deadline,
                   boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// A value-less change: `change` is given each name's base (ballot, summary, whether it holds a
  /// value, whether this node's own acceptor holds exactly it) and returns a delta per name, or
  /// declines. No value is fetched, built or sent: holders take the delta. It commits on a majority
  /// that takes it, and ends as change() does when `change` throws; an acceptor needing a name whole is
  /// not counted and is named in Outcome::need_whole. `Outcome::values` is empty; `changed_at` is set.
  ///
  /// `change` is not shown values, so it cannot see a transaction's intent as one, and its delta would be
  /// applied to it. A hosted system that also transacts on such names must tell a lock by its summary, and
  /// decline.
  /// @param raise_stamp as change()'s.
  void change_deltas(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, DeltaChange change,
                     std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                     std::optional<uint64_t> raise_stamp = std::nullopt);
  /// A strict read: an identity change, so it returns only what a majority holds; a minority side is
  /// refused. Values in Outcome::values, one per name.
  /// @param as the class its rounds travel and are answered in (0.16.0): control unless the reader says it is background work.
  void read(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Reduce reduce,
            std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
            sched::WorkClass as = sched::WorkClass::control);

  /// Moves `slot` from `from` (version `from_version`) to `to` (a higher version): taken by
  /// a majority of the old set, then of the new, carrying every name the old set holds, then settled at both, after
  /// which a proposer naming the old set is refused and told the new one. Safe for any two sets;
  /// growing one node at a time is the hosted system's choice. A slot holding more names than one
  /// message carries is refused, saying so.
  void transfer(std::string space, Slot slot, std::vector<identity::NodeId> from, uint64_t from_version, std::vector<identity::NodeId> to, uint64_t to_version,
                std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// Sends `to`, a node that is to join `slot`'s set, what this node's store holds of the slot, so the
  /// transfer() that follows need not carry it. The names go first with their ballots and summaries,
  /// then the values the node says it lacks, about 1 MiB at a time or one larger value alone. What it
  /// keeps is only ever compared by a later move, so this changes nothing a reader can see; a call cut
  /// short is made again, and sends only what is still lacked.
  ///
  /// Nothing is sent unless this node's own record of the slot is the set named and settled: while a
  /// move to it may yet fail, the set before it may serve, with states at `to` that count.
  ///
  /// @param replicas the set that serves the slot, this node in it and `to` not, at `version`.
  void seed(std::string space, Slot slot, std::vector<identity::NodeId> replicas, uint64_t version, identity::NodeId to, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, std::function<void(Seeded)> done);
  /// Founds `space`: records every slot as served by the genesis set, one change per slot with no
  /// names, so the genesis constant is used once. Committed when every slot is; otherwise `why` names
  /// the first slot that was not. Repeatable.
  /// @param deadline one deadline for the whole founding (0.12.0): every slot's round ends by it, and
  ///   a slot not begun when it passes is not tried.
  void found(std::string space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Deletes `names`: commits a tombstone (no value), and only once every replica is seen to hold it,
  /// purges it, each acceptor raising its space's floor past what the names held so no stale
  /// proposer brings a value back. A replica that cannot be reached leaves the tombstone in place,
  /// which reads as absent; `Outcome::why` says so and the call may be repeated. Committed: the
  /// tombstone is committed; forgotten is said in `Outcome::forgotten`. A name written again by
  /// another before this call learnt that its tombstone was taken keeps that value: committed, not
  /// forgotten, with the newer value in `Outcome::values`. A name that holds a transaction's intent is
  /// declined and left: finish the transaction first (txn_finish()).
  void forget(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// For a store that restarted without its state (the design's restart rule): a strict read of
  /// `names` at enough of the other replicas to decide without this one, installed into this node's store for `space`
  /// at the committing ballot, with the slot recorded as served by `replicas`. Those others meet every deciding half of
  /// the set, so nothing decided is missed (Attempt::catching_up()); the second of two so recovers from the first
  /// (0.16.0). A node that may decide by itself, the first of two or one alone, is refused at once: what it decided so,
  /// no other can tell. The store says ready() once
  /// every name it serves has caught up, by this or by its own transfer.
  ///
  /// The store must not be voting on `names` while the call runs, as one catching up is not: the
  /// install is the store's own load and keep, outside the order its acceptor takes prepares and
  /// accepts in, so an accept it took in between would be written over by the older value read. A
  /// store that kept its state does not call this; to see what is committed it reads (read()).
  ///
  /// An unfinished transfer it meets is finished first, to this set or from it; from it, the call then
  /// ends not committed, with the set that serves the slot in Outcome::serving.
  ///
  /// recover() does the whole of a restart. A caller that does it by this call alone owes what
  /// recover() does besides: recovery_wait between the restart and its first call; the names any of
  /// enough replicas holds, those holding a promise and no value included; and one call for a slot
  /// with no names.
  /// @param as as read()'s.
  void catch_up(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                sched::WorkClass as = sched::WorkClass::control);

  /// The set that serves a slot, as the caller knows it.
  using Serving = std::function<ReplicaSet(Slot)>;
  /// What a transaction is given beside its parts and its function.
  struct TxnOptions {
    /// The hybrid clock's stamp now: the id's at begin, the commit stamp's at decide, and what another's
    /// expiry is judged by. What it throws at begin is the caller's, with nothing laid; at decide it
    /// aborts the transaction; and between, no expiry is judged.
    std::function<uint64_t()> now = {};
    /// How many stamp units after begin another may abort it while pending.
    uint64_t lifetime = 0;
    /// The set of any slot but the parts' own, where another transaction it meets has its record or other
    /// names; empty, or for a slot it does not know: the genesis set. Asked on the Agreement's executor.
    Serving serving = {};
  };
  /// Changes names in several slots together (atomic commit, 0.15.0; TODO/2026-11-29-atomic-commit.md).
  /// The first part is locked with the transaction's record, pending, beside it; then every other part,
  /// each name by an intent in its value; then `fn` is run once over every current value; then one
  /// change of the record, pending to committed, the commit point, and the caller is answered; then
  /// each intent is resolved to its new value and the record cleared. A slot that has moved to a newer set
  /// is followed there at every step (`TxnOutcome::moved`), up to AgreementTuning::registers_moves. A part
  /// that cannot be locked, or an `fn` that declines, throws, or answers the wrong shape or a value that is
  /// itself an intent, aborts it: the caller is told why, and every name goes back to the value its intent
  /// kept. So does a first lock whose answers were lost, or which only some replicas refused, when it cannot
  /// be told afterwards whether it was taken: the record is laid once, and never again without the floor a
  /// reader may have left in it (txn_state()).
  ///
  /// `TxnOutcome::ended` says by type how one that neither committed nor was declined ended (0.16.0); `why` says it
  /// for a person and is never to be parsed. `TxnEnded::refused`: as made it can never commit (how it is formed, an
  /// `fn` that throws or answers what cannot be used, new values past one value's bound, a slot whose stamp floor is
  /// the largest stamp): beginning it again unchanged ends the same way. `TxnEnded::aborted`: contention, with nothing
  /// of it written (aborted by another, a lock taken back, a first lock lost, a guard that had changed or is held):
  /// begin it again, as a new one. `TxnEnded::unreached`: the cluster, or this node, could not carry it through in the
  /// time given (a part not locked, a name another held until the deadline, a guard that could not be checked, a
  /// replica that does not publish what a guard needs, a clock that gave no stamp): nothing of it stands, and the same
  /// transaction may succeed later. `TxnEnded::unknown`: with `unknown`, as below, and never read as nothing written.
  ///
  /// `TxnOutcome::accepted`, `refused` and `silent` say who said what (0.16.0), when it committed and when its commit
  /// is `unknown`: the acceptors of the round that decided its record, a majority of the record's set having taken
  /// it where it committed. Empty on every other ending. A transaction of guards alone has no record: its lists are
  /// its checks' taken together, across the guarded slots' sets, as the fields say.
  ///
  /// `TxnOutcome::unknown`: the record could not be read after a commit of it was tried. The record
  /// says which way it went until it is cleared, and nothing does after. A caller that may try again
  /// keeps a mark of its own in what it writes, and has `fn` decline on seeing it. Each step is a change,
  /// and change()'s guarantee holds for each (0.16.0): a lock or a commit left unknown never takes effect
  /// after this node's next change of that name has committed. The resolution that follows the answer is
  /// made of new changes, never a step sent again.
  ///
  /// A name held by another transaction's intent: what can be finished of that one is (txn_finish()), and
  /// the lock is tried again, within the deadline. While it is live, the older of the two wins, by their
  /// ids: an older one aborts the younger at once (txn_revoke()), and a younger one waits. So two that
  /// want each other's names never wait for each other. One aborted so is told it was, and may begin
  /// again: as a new transaction, younger than it was, since an id is its stamp at begin. An intent or a record this build cannot read aborts this one, saying
  /// so.
  ///
  /// Refused at once: a part whose set excludes this node, more than `max_txn_parts` parts, and a part of
  /// more than `max_names` names (one fewer in the first, beside the record). All the new values go in one
  /// record, so together they are bounded by one value's size, and past it abort it. `TxnOptions::now` after
  /// begin and `fn` run on the Agreement's executor, as a change's function does, and never two of one
  /// transaction's at once. `fn` is run at most once, and never after `done` is posted (0.16.0). Only the answers need `executor`, so one that is busy holds no
  /// lock.
  /// @throws std::invalid_argument without a part, a clock or a function; and what the clock throws at begin.
  /// @param resolved told once the intents are resolved and the record cleared, or why not; may be
  ///   empty.
  void transact(std::string space, std::vector<TxnPart> parts, TxnOptions options,
                std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn, std::chrono::milliseconds deadline,
                boost::asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved = {});

  /// Where the transaction an intent names stands: a strict read of its record (in the intent's
  /// record slot, served by `replicas` at `version`). `TxnState::gone` when there is none: read the
  /// intent's register again, since its transaction may have committed, been resolved and been cleared
  /// between the two reads. An intent still there was never decided committed, so its kept value
  /// stands. `done` gets the state and the record as read; no state, when it could not be read or holds
  /// what this build does not understand, the outcome's `why` saying which.
  /// @param at the snapshot the caller reads at, when it reads at one: a pending record's floor is
  ///   raised to it in the same change, so the transaction, if it commits, does so above it. The
  ///   caller then takes the kept value of a pending transaction or of one committed above `at`, and
  ///   the new value otherwise. None: a read.
  /// @throws std::invalid_argument for the largest stamp, which no commit could be above.
  void txn_state(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, std::optional<uint64_t> at = {});
  /// Aborts the transaction an intent names, if it may be: a pending record becomes aborted once its
  /// expiry is below `now` (the hybrid clock's); a decided one stands; and where there is none nothing
  /// is written (`TxnState::gone`), since a commit that finds no record writes none. One register: a racing
  /// decide and abort are ordered, and exactly one wins. `done` gets the state the record holds after, and the record.
  void txn_abort(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, uint64_t now,
                 std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done);
  /// Aborts the transaction an intent names whether or not it has expired: a pending record becomes
  /// aborted, and its owner's commit then finds it so. For a transaction that is known to have lost, or
  /// whose owner is known to be gone; otherwise txn_finish(), which respects the expiry. As txn_abort()
  /// in everything else.
  void txn_revoke(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, std::chrono::milliseconds deadline,
                  boost::asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done);

  /// Resolves what a hosted system laid itself in `slot` for transaction `id`, and calls `done` once: with
  /// nothing when every intent of it there is resolved, or with why not. `TxnState::committed`: each to its new
  /// value, the commit stamp being `commit_stamp`. Any other state (aborted, or gone, which is its record
  /// cleared): each to what it was before, since one still there was never committed. It is called for every
  /// slot given, one whose intents never arrived included, and may be called again for the same slot, by
  /// another node too: it resolves what it finds. It runs on the Agreement's executor, never two of one
  /// transaction's at once, and must not block; `done` may be called from any thread, at once or later. What it
  /// throws is its reason, and only its first answer counts.
  using Resolver = std::function<void(Slot slot, const TxnId& id, TxnState state, uint64_t commit_stamp, std::function<void(std::string why)> done)>;

  /// A transaction begun by txn_begin(), whose owner lays the intents itself, wherever and however it stores
  /// them, each an Intent of id() and record_slot(); and then ends it, once, by commit() or abort(). One
  /// dropped without either does nothing: its record expires, and whoever meets an intent of it aborts it.
  /// It keeps nothing of the node alive, so it may be kept past it. Every call may be made from any thread.
  class Transaction {
   public:
    ~Transaction();
    /// Not copyable.
    Transaction(const Transaction&) = delete;
    /// Not copyable.
    Transaction& operator=(const Transaction&) = delete;

    /// The transaction, for its intents.
    const TxnId& id() const noexcept;
    /// The slot its record is in, for its intents.
    Slot record_slot() const noexcept;

    /// Commits it: one change of its record, above every floor a reader left there and above `after`, then the
    /// answer, as transact() does (`TxnOutcome::values` and `result` are empty); then `resolver` for each of
    /// `slots`, with the outcome as it went. Every intent must have been laid before this is called, and
    /// every slot that has one named in `slots`: the record names them, for another node to finish it by.
    /// `TxnOutcome::ended` says how one that did not commit ended, as transact() says: aborted by another, the
    /// commit's outcome unknown, or not reached, where this node's agreement had ended or its clock gave no stamp.
    /// `TxnOutcome::accepted`, `refused` and `silent` name the acceptors of that change of the record, when it
    /// committed and when it is unknown, as transact() says.
    ///
    /// A committed record is cleared once every slot is resolved, and stays otherwise. An aborted one is cleared
    /// whatever became of its slots. A slot that has not answered within AgreementTuning::resolve_wait is told
    /// as not resolved. An outcome that stays unknown resolves nothing, and `resolved` says why.
    /// @param resolved told once the slots are resolved and the record cleared, or why not; may be empty.
    /// @throws std::invalid_argument for a slot past the table or given twice, more than `max_txn_parts` slots,
    ///   slots without a resolver, or `after` the largest stamp: the transaction is as it was.
    /// @throws std::logic_error when it has been committed or aborted already.
    void commit(std::vector<Slot> slots, uint64_t after, Resolver resolver, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved = {});
    /// Aborts it: `resolver` for each of `slots`, then the record cleared. Throws as commit() does.
    void abort(std::vector<Slot> slots, Resolver resolver, boost::asio::any_io_executor executor, std::function<void(std::string)> resolved = {});

   private:
    friend class Agreement;
    struct State;
    explicit Transaction(std::unique_ptr<State> state);
    // Its end, ready but for its first step; null when the node's agreement has ended.
    std::shared_ptr<Transacting> ending(std::vector<Slot> slots, Resolver resolver, uint64_t after, boost::asio::any_io_executor executor,
                                        std::function<void(std::string)> resolved);
    std::unique_ptr<State> _state;
  };

  /// Begins a transaction whose intents the caller lays itself: for a hosted system whose values are not
  /// registers, or are changed by deltas. Writes its record, pending, in `slot`, and gives the transaction
  /// once a majority holds it; no transaction when it could not be written, the outcome's `why` saying why. A
  /// slot that has moved is followed, as transact() does.
  ///
  /// A transact() or a call of Registers that meets such an intent on a register cannot resolve a committed one,
  /// and waits for it: the system that laid it finishes it, by txn_finish() with its resolver.
  /// @param options its clock and lifetime. The lifetime must outlast the laying of every intent and the commit.
  /// @throws std::invalid_argument without a clock; and what the clock throws.
  void txn_begin(std::string space, Slot slot, std::vector<identity::NodeId> replicas, uint64_t version, TxnOptions options, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(std::shared_ptr<Transaction>, Outcome)> done);

  /// Finishes the transaction whose intent was met in `met`, as far as it may be. Committed: every part
  /// its record names is resolved to its new values, then the record is cleared. Aborted, or pending and
  /// past its expiry at `now` (the hybrid clock's), which aborts it, or with no record: `met`'s names
  /// that still hold its intent go back to what it kept. Pending and live: nothing is done. Any number
  /// may finish one transaction at once, its owner included.
  ///
  /// `done` gets where it stood and its record, as txn_abort() does, once that is done. The outcome is
  /// committed when there is nothing left to finish here or nothing was to be done; otherwise `why` says
  /// what was not resolved, and the record is left for the next to meet an intent of it.
  ///
  /// A slot whose record names no register in it holds intents a hosted system laid itself (txn_begin()):
  /// `resolver` is called for it, and given until the deadline. Without one it is told as not resolved.
  /// @param met where the intent was met: its slot, its set and the names; no names, with a resolver, for an
  ///   intent that is not a register's.
  /// @param serving the set of any other slot, asked on the Agreement's executor; empty, or for a slot it
  ///   does not know: the genesis set. A newer set that a refusal names is followed within the deadline.
  /// @throws std::invalid_argument when `met` names no register and there is no resolver.
  void txn_finish(std::string space, const Intent& intent, TxnPart met, Serving serving, uint64_t now, std::chrono::milliseconds deadline,
                  boost::asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, Resolver resolver = {});

  /// What txn_sweep() found and did, over every slot it went through.
  struct Swept {
    /// Records resolved and cleared: committed, aborted, or pending and past their expiry.
    size_t finished = 0;
    /// Records of transactions still live, left as they are.
    size_t live = 0;
    /// Cleared records' names forgotten on every replica, those just finished among them.
    size_t forgotten = 0;
    /// Records and names left for another sweep, `why` giving the first one's reason. What a sweep that
    /// stopped had found and not dealt with is counted too (0.16.0).
    size_t left = 0;
    /// Why something was left, or why the sweep stopped; empty when nothing was.
    std::string why;
    /// Whether every slot was gone through, for its records and then for its names; false when the deadline
    /// passed, the Agreement ended, or this node's store was catching up.
    bool whole = false;
  };

  /// Finishes the transactions of `space` that nobody will meet again, and forgets the names of records
  /// already cleared (0.15.0). An owner that dies after its last intent was resolved and before its record was
  /// cleared leaves that record, with every value the transaction wrote; and a cleared record's name stays
  /// on every replica until it is forgotten, which an owner does a batch at a time
  /// (AgreementTuning::txn_cleared_batch).
  ///
  /// The hosted system says when: Dannan has no timer for it. One call on each member now and then, such
  /// as after a member was lost, is enough. Without any, what is left grows by one record for each owner that
  /// dies so, and by the names of each batch that failed or was not yet full when its node stopped.
  ///
  /// It reads this node's own store, slot by slot, for the slots whose set includes this node. A record is
  /// held by a majority, so a call on every member finds them all. A live transaction's is left, and so is one
  /// this build cannot read. Safe beside any transaction, finisher or other sweep.
  ///
  /// Every slot's records are finished before any name is forgotten (0.16.0): a finish needs a majority of
  /// a slot's set and a forget every replica of it. With a replica away the records are still finished, every
  /// slot's, and the names are left, counted and told why. Each forget waits AgreementTuning::resolve_wait at
  /// most, and never past the deadline.
  /// @param serving each slot's set where this node's store has no settled record of it; empty, or for a slot it
  ///   does not know: the genesis set. Asked on the Agreement's executor.
  /// @param now the hybrid clock's stamp: a pending transaction whose expiry it is past is aborted. 0: none is.
  /// @param deadline one for the whole sweep.
  /// @param done told once, on `executor`.
  /// @param resolver as for txn_finish(): without one, a record with a part that a hosted system laid is left.
  /// @throws std::invalid_argument for a space this node does not serve.
  void txn_sweep(std::string space, Serving serving, uint64_t now, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 std::function<void(Swept)> done, Resolver resolver = {});

  /// A register recover() hands over: its slot, its name, its value (none: absent) and its version.
  /// Never a transaction's record (is_reserved()), which is caught up and is Dannan's own; a value may
  /// be an intent (is_intent()).
  using Recovered = std::function<void(Slot slot, const Name& name, const std::optional<Bytes>& value, const Bytes& version)>;

  /// Recovers `space` for a store that restarted without its state (0.13.0, Mimir 2a): every slot
  /// whose set includes this node has its names paged (never a whole slot in one message) and caught
  /// up in batches (catch_up()); each register goes to `on_register` on `executor`; and the store is
  /// told caught_up() at the end.
  ///
  /// The names are those any of enough ready replicas holds, promises included: enough that one of
  /// them is in every part of the set that may decide (both others of three, three others of five, all
  /// three others for the first of four; 0.16.0). So it needs that many of the slot's other replicas ready: a cluster whose every node
  /// lost its state recovers nothing. One that fails, or is silent for AgreementTuning::page_wait, is
  /// left for the next; while too few have answered, the rest are asked again until the deadline.
  ///
  /// A node that is a deciding half by itself, the first of a set of two or the only one of its set, may have decided
  /// what no other holds: with every other replica paged it ends at once, not committed, and `why` says so
  /// (0.16.0). The store stays as it was, not voting.
  ///
  /// It waits recovery_wait before it reads anything (0.15.0), except where this node is the only one
  /// there is: a promise given before the restart is forgotten here, and may be counted until then. A
  /// deadline within that wait fails at once. See promise_life for what it trusts of the clock.
  ///
  /// A transfer it finds half done is finished. A slot that has moved to a set without this node is
  /// recorded here as moved, so the set it left is refused, and hands over no register. A slot that
  /// moves while it is recovered is begun again, and may hand a register over twice.
  ///
  /// Committed when every such slot is caught up; otherwise `why` names the first that was not. One
  /// deadline for the whole; an Agreement destroyed meanwhile ends it, not committed.
  /// @throws std::invalid_argument for a space this node does not serve.
  void recover(std::string space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Recovered on_register,
               std::function<void(Outcome)> done, RecoverOptions options = {});

  /// A peer's agreement request (prepare, accept, purge or settle), answered through `answer`, later.
  /// The node routes them here.
  /// @param progress where each step of the work is noted (net::Answer::progress(); 0.16.0).
  /// @return the message to answer at once when it cannot be served (an unknown space, a refusal
  ///   before the store is asked), or nothing when the answer will be given.
  std::optional<net::Message> serve_request(const identity::NodeId& from, const net::Message& request, std::function<void(net::Message)> answer,
                                            net::Progress progress = {});

  /// @cond internal
 private:
  struct Core;
  struct Run;
  struct Guarded;
  struct PrefixReading;
  struct Recovery;
  struct Seeding;
  struct Repair;
  struct Owing;
  struct Finishing;
  struct Sweeping;
  // A call through the facade may outlast the Agreement, so it holds the core.
  friend class Registers;
  // The core, or null once its Agreement has gone: work under way may hold a closed one a while longer.
  static std::shared_ptr<Core> open_core(const std::weak_ptr<Core>& held);
  // The genesis set as it is now: empty until founded, and once the core has gone.
  static ReplicaSet genesis_on(const std::weak_ptr<Core>& held);
  // txn_finish() for a transaction too, which holds only the core; without `now`, whatever the expiry.
  // `early`: told once the names met are resolved, the rest going on within the deadline. No `met`: a
  // sweep's, which found the record itself. `record_only`: the record is aborted if it may be, and nothing resolved.
  static void finish_on(const std::shared_ptr<Core>& core, std::string space, const Intent& intent, std::optional<TxnPart> met, Serving serving,
                        std::optional<uint64_t> now, bool early, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                        std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, Resolver resolver = {}, bool record_only = false);

  // The core's own forms of the calls above, without change()'s one-name rule, for work that must not hold the Agreement
  // (recover()); and a read's identity change. `finish_moves`: an unfinished transfer from the
  // change's own set is finished too, as one to it always is. `moving`, here and below: noted as its calls
  // move, for an operation made for a forwarder. `raise`, here and below: the stamp the slot's floor is raised to,
  // zero to ask for it alone, where every replica's store keeps one; told in Outcome::stamp_floor. Empty: the
  // floors are asked for all the same, for an absent name's changed_at, and the stamp's is not told. `bases`, here
  // and below: filled before each run of the change with what last altered each name; empty where a replica's store keeps no floors.
  static void any_change_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                            uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                            std::function<void(Outcome)> done, bool finish_moves = false, net::Progress moving = {},
                            std::optional<uint64_t> raise = std::nullopt, std::shared_ptr<Attempt::Bases> bases = {},
                            sched::WorkClass as = sched::WorkClass::control);
  // change() with guards or a prefix guard, holding only the core: the facade's. `judge`: the stamp a guard
  // holder's expiry is judged at; none judges no holder expired.
  static void guarded_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards,
                         std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline,
                         boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                         std::function<std::optional<uint64_t>(const Intent&)> judge = {}, net::Progress moving = {},
                         std::optional<uint64_t> raise = std::nullopt, std::optional<PrefixGuard> prefix = std::nullopt);
  static void read_prefix_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, Bytes prefix, std::vector<identity::NodeId> replicas,
                             uint64_t version, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                             std::function<std::optional<uint64_t>(const Intent&)> judge = {});
  // forget()'s and transact()'s. `only_absent`: declined where any name holds a value, for records, of which a
  // committed one must outlive its intents. transact_on() throws what its clock does at begin.
  static void forget_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                        uint64_t version, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                        bool only_absent = false, net::Progress moving = {});
  static void forget_cleared(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set, const Name& record);
  // A change of a transaction's record, told as txn_state() tells it.
  void record_change(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, Change change,
                     std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                     std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done);
  static void transact_on(const std::shared_ptr<Core>& core, std::string space, std::vector<TxnPart> parts, TxnOptions options,
                          std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn, std::chrono::milliseconds deadline,
                          boost::asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved);
  // Posts `task` to `executor` after the pause that follows look number `look` (from 0) at a name
  // another transaction holds: AgreementTuning::lock_retry's, never longer than `within`.
  static void pause_on(const std::shared_ptr<Core>& core, uint32_t look, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                       std::function<void()> task);
  static void catch_up_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                          uint64_t version, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
                          sched::WorkClass as = sched::WorkClass::control);
  // A change, on `set` and again on each newer set a refusal names, up to tuning.registers_moves; told the
  // outcome and the set it ended on. `again`: it bears repeating, so it is made on the newer set even when it
  // may have been taken where it was; else it then ends there, its outcome unknown. `moving` as any_change_on()'s.
  static void change_followed(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, std::vector<Name> names, Change make,
                              contract::TimePoint until, boost::asio::any_io_executor executor, std::function<void(Outcome, const ReplicaSet&)> done,
                              uint32_t moves = 0, bool again = true, std::optional<uint64_t> raise = std::nullopt, std::shared_ptr<Attempt::Bases> bases = {},
                              net::Progress moving = {});
  static Change identity_change();
  using StepDone = std::function<void(Outcome, const TxnTold&, const ReplicaSet&)>;
  struct Stepping;
  // A step made by this node, in `set` and the sets it moves to while this node is in them.
  static void step_here(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, TxnStep step, contract::TimePoint until,
                        boost::asio::any_io_executor executor, StepDone done, net::Progress moving = {}, Serving serving = {});
  // A transaction's step, on `set` and the sets it moves to; told what the step tells its coordinator too, and the set it
  // ended on. Where this node is not in the set, a member of it makes the step (Stepping).
  static void step_on(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, TxnStep step, contract::TimePoint until,
                      boost::asio::any_io_executor executor, StepDone done, Serving serving = {});
  static Change abort_change(const TxnId& id, std::optional<uint64_t> now);
  // A register operation forwarded here by a node outside its slot's set (0.16.0): the one call through
  // the peer-call port that is not a round's, and the table it names.
  static void call_on(const std::shared_ptr<Core>& core, const identity::NodeId& to, net::MessageType type, net::Bytes payload,
                      std::chrono::milliseconds deadline, std::chrono::milliseconds silence, std::function<void(std::optional<net::Bytes>, Unanswered)> done);
  static uint64_t fingerprint_on(const std::shared_ptr<Core>& core);
  // What this node's own store holds for `names` in `slot`, values and all, for Registers::names() to
  // tell a transaction's lock from a value; none when it serves no such space. `done` may run on any thread.
  static void held_on(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, std::vector<Name> names,
                      std::function<void(std::optional<Held>)> done);
  // Notes that no more than half of `set`, an even one, holds what was decided in `slot`; Owing brings the others over.
  // `until`: its accept is still on its way, till then at the latest, so no pass starts before accept_ended() is told the
  // note returned.
  static uint64_t owe(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set,
                      std::optional<contract::TimePoint> until = std::nullopt);
  // The accept `note` was made for has ended, more than half of `set` holding what it carried, or not.
  static void accept_ended(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set, uint64_t note, bool held);
  // Starts anti-entropy's rounds for a space just served.
  static void start_repair(const std::shared_ptr<Core>& core, const std::string& space, std::chrono::milliseconds interval);

  // Shared with every change in flight, so none outlives what it uses.
  std::shared_ptr<Core> _core;
  /// @endcond
};

}  // namespace dannan::agree
