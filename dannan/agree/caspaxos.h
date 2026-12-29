//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/cluster/deciding.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"

// Leaderless per-key agreement's rules (TODO/2026-11-15-agreement-design.md): CASPaxos
// (Rystsov, 2018), a linearizable register per name changed by a function of its current
// value and committed by a majority of a replica set, with no leader and no log.
//
// "A majority" here and in the engine is any part of a set that may decide for it (0.16.0): more than
// half, or exactly half with the set's first member (cluster/deciding.h). ReplicaSet::may_decide()
// is the one place that says so; nothing counts for itself.
//
// This file is the protocol's pure core: the acceptor's rules over the state the hosted
// system keeps, and one proposer's attempt over the answers it receives. Neither does
// I/O nor reads a clock, so a test drives every interleaving of their messages. Where
// the protocol's safety lives, it is here, written once.
namespace dannan::agree {

using Bytes = std::vector<uint8_t>;
// A register's name: any bytes, NUL included (Mimir's review: Redis keys are binary).
using Name = Bytes;
// The largest value a peer's message may carry, and the default bound on what a space keeps for fetches
// (AgreementTuning::fetch_keep_bytes).
inline constexpr size_t max_value = 256u * 1024 * 1024;

// Totally ordered, never reused by any node across restarts: a counter, then the node's
// id, then its durability epoch (fresh every process start).
struct DANNAN_API Ballot {
  uint64_t counter = 0;
  identity::NodeId node{};
  identity::NodeId epoch{};
  auto operator<=>(const Ballot&) const = default;
  bool zero() const noexcept { return counter == 0; }
};

// The nodes a slot's acceptors are, and the configuration's version. Sorted and unique.
struct DANNAN_API ReplicaSet {
  std::vector<identity::NodeId> nodes;
  uint64_t version = 0;
  auto operator<=>(const ReplicaSet&) const = default;

  // Sorted and deduplicated; throws std::invalid_argument for an empty set.
  static ReplicaSet of(std::vector<identity::NodeId> nodes, uint64_t version);
  /// Whether the members `answered` says yes to may decide for the set: more than half, or exactly half
  /// with the set's first member (cluster/deciding.h). `nodes` has one order on every node.
  template <typename Answered>
    requires std::predicate<Answered&, const identity::NodeId&>
  bool may_decide(Answered answered) const {
    return cluster::may_decide(nodes, std::move(answered));
  }
  /// Whether every part of the set that may decide has a member `with` says yes to.
  template <typename With>
    requires std::predicate<With&, const identity::NodeId&>
  bool may_block(With with) const {
    return !may_decide([&with](const identity::NodeId& node) { return !with(node); });
  }
  bool may_decide(const std::vector<identity::NodeId>& answered) const;
  bool may_block(const std::vector<identity::NodeId>& with) const;
  bool contains(const identity::NodeId& node) const noexcept;
};

// Every name belongs to one slot of a fixed table, and a slot's record says which set
// serves it (the design's "Reconfiguration"). The caller names the slot: a hosted system
// with its own scheme (Mimir's hash tags) computes it; slot_of is the default, FNV-1a 64
// over the name's bytes modulo `count`, fixed for the cluster's life.
using Slot = uint32_t;
inline constexpr uint32_t default_slots = 256;
inline constexpr uint32_t max_slots = 8192;
// Throws std::invalid_argument for a count of zero or above max_slots.
DANNAN_API Slot slot_of(std::span<const uint8_t> name, uint32_t count);

// The owner's summary of one name's value: at most this many bytes, the store's to choose (a
// version, a length, a digest of merge state). Dannan carries it and never reads it.
inline constexpr size_t max_summary = 64;

// A value's ancestry (the review of 2026-11-17): the ballots it was derived through, newest
// first, its base's ballot then the base's own ancestry, at most this many. A zero ballot ends
// it: derived from nothing. A retry reads it to tell whether an earlier accept of its own change
// is in the value it found, so a change is applied once and a contended one still commits.
inline constexpr size_t max_ancestry = 16;
// The ancestry of a value derived from a base accepted at `ballot` whose own ancestry is `of`.
DANNAN_API std::vector<Ballot> descend(const Ballot& ballot, const std::vector<Ballot>& of);

// What one acceptor keeps for one name: the hosted system's to hold, in memory or
// durably, and the protocol's to change.
struct DANNAN_API AcceptorState {
  Ballot promised;
  Ballot accepted;
  // Empty either when nothing is held or when the state was loaded value-less;
  // `has_value` says which.
  std::optional<Bytes> value;
  // The ballot of the last change that altered the value: a fencing token, stable across
  // identity changes and strict reads (Louhi's review).
  Ballot changed_at;
  // The store's, set by keep() for a value it takes (the design's "Value-less prepare and
  // deltas"). An accept leaves it empty for the store to fill.
  Bytes summary{};
  // Whether a value is held, loaded or not. A state that holds one but carries none is kept
  // with the store's value unchanged.
  bool has_value = false;
  // Only in what an accept gives keep(), never loaded: the delta keep() applies to the value
  // it holds at exactly `base` (the value is empty and `has_value` set). keep() applies every
  // delta and keeps everything, or nothing.
  std::optional<Bytes> delta{};
  Ballot base{};
  // The accepted value's ancestry (max_ancestry). Kept with the state, as the ballots are.
  std::vector<Ballot> ancestry{};
  /// The version of the replica set it was accepted under, kept with the state. One of an older set
  /// than the slot is served by counts as never accepted: a committed move puts every live name on a
  /// majority of its new set, so what only a former member or a laggard still holds was forgotten,
  /// or never committed. A node that a move leaves out keeps the old set's version on what it accepts
  /// of the move: it is in no newer set. A store that held states before 0.15.0 gives each its slot's `served`
  /// version, once and durably (AcceptorStore::keep()).
  uint64_t set_version = 0;
  /// Only in what is given to keep() with a value, never loaded: the value held is one that no longer
  /// counts, and may be of a name forgotten since. A store that merges a value into the one it holds
  /// puts this one in its place instead.
  bool replaces = false;
  auto operator<=>(const AcceptorState&) const = default;
};
/// Whether a state counts for the set of `version`: accepted under it, or under a newer one.
inline bool counts_for(const AcceptorState& state, uint64_t version) noexcept { return state.set_version >= version; }
// Whether a state holds a value, whether it was loaded with it or not.
inline bool holds_value(const AcceptorState& state) noexcept { return state.has_value || state.value.has_value(); }
/// Whether what is held is replaced, never merged, by a value taken for the set of `version`.
inline bool replaced_by(const AcceptorState& held, uint64_t version) noexcept { return holds_value(held) && !counts_for(held, version); }

// What one acceptor keeps for one slot. Unrecorded (no `served`) until a change or a
// transfer is accepted for it.
struct DANNAN_API SlotState {
  // The set the slot is served by.
  std::optional<ReplicaSet> served;
  // The set it is moving from while a transfer is not known to be committed; cleared by
  // settle, or by a plain change accepted on `served`.
  std::optional<ReplicaSet> pending_from;
  // The highest ballot promised for the whole slot, by a transfer or a change with a prefix guard: a plain
  // change must be above it.
  Ballot promised;
  /// The stamp floor (0.16.0): a transaction that locks a name of the slot commits above it. It only
  /// rises, and is kept as durably as a promise.
  uint64_t stamp_floor = 0;
  /// The forget floor (0.16.0): the highest changed_at of any name of the slot forgotten, which is what a name
  /// with none of its own reads as, so a name written and forgotten is told from one never written. It only
  /// rises, and is kept as durably as a promise. No request at or below it is taken for the slot.
  Ballot forget_floor{};
  auto operator<=>(const SlotState&) const = default;
};

// What one acceptor holds for one request: the slot's record, the space's floor (the
// highest ballot any name this acceptor has forgotten held), and the names' states, one per
// name. For a transfer, `names` is the request's names and then every other name held in
// the slot.
struct DANNAN_API Held {
  SlotState slot;
  Ballot floor;
  std::vector<Name> names;
  std::vector<AcceptorState> states;
  /// For a request with a prefix: the highest ballot promised or accepted of any name under it (highest_under()).
  Ballot under{};
};

// One name's state as a prepare answer carries it: the value only when the prepare wanted
// values, and always whether one is held and the store's summary of it.
struct DANNAN_API NameState {
  Ballot accepted;
  std::optional<Bytes> value;
  Ballot changed_at;
  Bytes summary{};
  bool has_value = false;
  // Fetched for the owner's reduction with a `since`: true when `value` is only what the
  // holder keeps past that summary, false when it is the whole value (a holder may always
  // answer whole; Mimir's digest cannot always be served past).
  bool past = false;
  // The accepted value's ancestry.
  std::vector<Ballot> ancestry{};
  /// Field by field.
  bool operator==(const NameState&) const = default;
};

/// A guard (0.16.0, Mimir's ask A): a name of the change's slot that must still have been last
/// altered at `changed_at` when the change commits (zero: never written). A clear is a change. A name with no
/// changed_at of its own, never written or forgotten since, is judged by the slot's forget floor, which is what a
/// read of it tells: forgetting another name of the slot may so fail a guard on an absent one, once. It holds
/// no lock and is never written: the acceptors promise its name in the prepare and check that promise at
/// the accept. A guarded change is linearized before any change of a guard name that does not refuse it.
/// It may still reach a majority after such a change has committed, which only an observer that sends no accept
/// can see (names(), a commit notice, a store's own view, read_prefix(), a change_deltas() that makes no delta).
struct DANNAN_API Guard {
  Name name;          ///< The guarded name.
  Ballot changed_at;  ///< The ballot that last altered it, as the caller read it.
  bool operator==(const Guard&) const = default;
};

/// What one acceptor holds of a guard name, as a guarded prepare's answer carries it: never its value.
struct DANNAN_API GuardState {
  Ballot accepted;         ///< The ballot its state was accepted at.
  Ballot changed_at;       ///< The ballot that last altered it.
  bool has_value = false;  ///< Whether a value is held.
  bool intent = false;     ///< Whether that value is a transaction's intent (transaction.h).
  bool operator==(const GuardState&) const = default;
};

// A plain change names `set`; a transfer names the set it moves from as `set`, and `to`.
struct DANNAN_API Prepare {
  ReplicaSet set;
  std::optional<ReplicaSet> to;
  Slot slot = 0;
  Ballot ballot;
  // A plain change's names; empty for a transfer, which is answered with every name held.
  std::vector<Name> names;
  // Whether the answers carry values. Without, each carries whether it holds one and its
  // summary, and the proposer fetches what it needs.
  bool values = true;
  /// A plain change's guard names (Guard), promised as `names` are and answered in
  /// PrepareAnswer::guards. Distinct from `names` and from each other.
  std::vector<Name> guards{};
  /// Raises the slot's stamp floor to this once promised, and asks to be told it (0.16.0): zero asks
  /// alone. The forget floor is told with it. Sent only to nodes whose stores keep both floors.
  std::optional<uint64_t> raise_stamp{};
  /// A plain change's prefix guard (PrefixGuard): the ballot must pass every promise under it, and the slot's
  /// promise rises to it, so that no older change of any name of the slot, written yet or not, is accepted after.
  std::optional<Bytes> prefix{};
};

// A refusal names why: a higher ballot to pass, or the set this acceptor serves the slot by
// (and, while a transfer is unfinished, the set it is moving from).
struct DANNAN_API Refusal {
  std::string why;
  std::optional<Ballot> higher;
  std::optional<ReplicaSet> serving;
  std::optional<ReplicaSet> pending_from;
};

struct DANNAN_API PrepareAnswer {
  std::optional<Refusal> refused;
  // The slot's record at this acceptor: the proposer's proof of which set serves it.
  std::optional<ReplicaSet> served;
  std::optional<ReplicaSet> pending_from;
  // A transfer's: every name held in the slot. A plain change's: empty.
  std::vector<Name> names;
  // One per name, in the request's order (a transfer's: in `names`' order), when promised.
  std::vector<NameState> states;
  /// One per guard name of the prepare, in its order, when promised.
  std::vector<GuardState> guards{};
  /// The slot's stamp floor, when promised and asked for (Prepare::raise_stamp).
  std::optional<uint64_t> stamp_floor{};
  /// The slot's forget floor, told with the stamp floor and never without it.
  Ballot forget_floor{};
  /// The revision of the prepare's prefix here (prefix.h), when promised and asked for.
  Bytes revision{};
};

struct DANNAN_API Accept {
  ReplicaSet set;
  std::optional<ReplicaSet> to;
  Slot slot = 0;
  Ballot ballot;
  std::vector<Name> names;
  std::vector<std::optional<Bytes>> values;
  std::vector<Ballot> changed_at;
  // The fast path (the design's "Fast path", CASPaxos's one-round optimisation). A plain
  // accept may `reserve` the proposer's next ballot: an acceptor that takes it promises the
  // reservation, not the accept's own ballot. The proposer's next change of the same names is
  // then an accept at the reserved ballot with `fast_from` its last ballot, taken only where
  // every name still holds that reservation as its promise and `fast_from` as accepted, the
  // slot served by the set with no transfer promised since. Any prepare that wins in between
  // must pass the reservation at a majority, so it outranks the fast value wherever both are.
  std::optional<Ballot> fast_from{};
  std::optional<Ballot> reserve{};
  // Deltas (the design's "Value-less prepare and deltas"), one per name or none at all: where
  // `deltas[i]` is set, this acceptor is sent the delta against the value it holds at exactly
  // `bases[i]`, not `values[i]` (left empty); the proposer still knows the whole value.
  std::vector<std::optional<Bytes>> deltas{};
  std::vector<Ballot> bases{};
  // The ballot only (Kvasir's "already held"), one per name or none at all: where `held[i]` is
  // 1, this acceptor already holds the value at exactly `bases[i]`, unchanged by the change,
  // and is sent neither it nor a delta (`values[i]` left empty).
  std::vector<uint8_t> held{};
  // With the compact forms, each one's base summary: an acceptor at the base's ballot whose
  // summary differs (a merge write outside agreement) holds another value, and asks whole.
  // Empty: the ballot alone is checked.
  std::vector<Bytes> summaries{};
  // One per name, or none: each new value's ancestry, kept with it.
  std::vector<std::vector<Ballot>> ancestry{};
  /// The prepare's guard names: refused where any is promised above the ballot. Nothing is kept for them.
  std::vector<Name> guards{};
  /// As Prepare::raise_stamp, once accepted. An accept that raises the floor and any later one of the slot share
  /// an acceptor, so the later one's answers tell its proposer of it.
  std::optional<uint64_t> raise_stamp{};
  /// Raises the slot's forget floor to the highest its promisers told, so no later read is told a lower one, and
  /// a transfer's new set holds it. Carried with raise_stamp and never without it; below the accept's ballot.
  Ballot forget_floor{};
  /// The prepare's prefix: refused where any name under it is promised above the ballot, and taken at the slot's
  /// promise as well as above it, since its own prepare raised that. Nothing is kept for it.
  std::optional<Bytes> prefix{};
  /// A stamped change's (0.16.0): refused where the slot's stamp floor is at or above it, the floor told with the refusal;
  /// otherwise taken, and the floor raised to it. A plain change's only, and carried with raise_stamp.
  std::optional<uint64_t> stamp{};
};

/// Why a fast accept is refused where its last ballot is not the last held: that acceptor missed a commit, or another
/// proposer has been there. The proposer knows it by this text and goes the full way next (0.16.0).
inline constexpr std::string_view fast_path_behind = "the fast path's last ballot is not the last here";

// Refused; or, for an accept whose deltas this acceptor could not take (its state not at a
// delta's base, or the store's own check), the names it needs whole, by their index in the
// accept, and nothing kept. Otherwise accepted.
struct DANNAN_API AcceptAnswer {
  std::optional<Refusal> refused;
  std::vector<size_t> need_whole{};
  /// The slot's stamp floor, when accepted and asked for (Accept::raise_stamp); and with a refusal of a stamp at or below it
  /// (Accept::stamp).
  std::optional<uint64_t> stamp_floor{};
  /// The slot's forget floor, told with the stamp floor and never without it.
  Ballot forget_floor{};
};

// After a transfer committed on majorities of both sets: the slot's move is settled.
struct DANNAN_API Settle {
  ReplicaSet from;
  ReplicaSet to;
  Slot slot = 0;
  Ballot ballot;
};

// The acceptor's rules. Given what is held for the request and who sent it, the answer and
// what to keep: the hosted system keeps it, durably if it is durable, before the answer
// goes. Refused, and nothing kept: a request from a node outside the set (a plain one is told
// which set serves the slot, where that is known and no older than the one named), or to one; a
// plain request for a slot served by another set or moving away from it; a transfer
// from a set the slot is not served by (or, for a slot recorded nowhere, from any set but
// `genesis`); a ballot not above every promise held, naming the highest (Lugh's and
// Dagda's reviews, and the design's "Reconfiguration: the gap ... and the fix").
//
// Every request must be above the floor, so a forgotten name behaves as though still
// promised at the floor and no stale proposer brings a forgotten value back.
//
// A plain request with guards is given `held` for its names and then its guards, in order: a
// prepare promises the guards as it does the names, and an accept is refused where a guard is
// promised above its ballot, and keeps only its names.
struct DANNAN_API Step {
  // None: refused, and nothing is to be kept.
  std::optional<Held> keep;
};
struct DANNAN_API PrepareStep : Step {
  PrepareAnswer answer;
};
struct DANNAN_API AcceptStep : Step {
  AcceptAnswer answer;
};
DANNAN_API PrepareStep on_prepare(const identity::NodeId& self, const identity::NodeId& from, const Prepare& request, const Held& held,
                                  const ReplicaSet& genesis);
DANNAN_API AcceptStep on_accept(const identity::NodeId& self, const identity::NodeId& from, const Accept& request, const Held& held, const ReplicaSet& genesis);
// Clears a pending move to `to` from `from`. A record already elsewhere is left alone.
DANNAN_API AcceptStep on_settle(const identity::NodeId& self, const identity::NodeId& from, const Settle& request, const Held& held);

// Forgetting names (the design's "Deleting a name", Dagda's review), once a tombstone (no
// value) was committed at `ballot` and every acceptor of the set was seen to hold it. Each
// name is forgotten only where it holds exactly that tombstone, so a newer write, or an
// acceptor that missed the tombstone, keeps its state. `keep` holds a default state for each
// name forgotten (a store may drop such entries) and the rest unchanged, and the floor
// raised past every ballot a forgotten name held. The slot's forget floor rises, in the same keep, to the
// changed_at of each name forgotten; a transaction's record raises none, as no guard names one.
struct DANNAN_API Purge {
  ReplicaSet set;
  Slot slot = 0;
  Ballot ballot;
  std::vector<Name> names;
};
struct DANNAN_API PurgeStep {
  std::optional<Refusal> refused;
  Held keep;
  size_t forgotten = 0;
};
DANNAN_API PurgeStep on_purge(const identity::NodeId& self, const identity::NodeId& from, const Purge& request, const Held& held);

/// What a member of a slot's set sends a node that is to join it, ahead of the move, so that the move
/// itself carries little (admission's design note): names with what the sender's acceptor holds. A
/// state that says a value is held and carries none is a header, and the answer lists the headers
/// whose value is needed, by their index. The sender's record of `set` must be settled: until a move
/// is known to be committed the older set may still serve, with states here that count, and this
/// acceptor cannot tell.
struct DANNAN_API Seed {
  ReplicaSet set;                 ///< The set the slot is served by, as the sender holds it.
  Slot slot = 0;                  ///< The slot.
  std::vector<Name> names;        ///< The names, at most max_names.
  std::vector<NameState> states;  ///< One state per name, in their order.
};
/// What a Seed is answered with.
struct DANNAN_API SeedAnswer {
  std::optional<Refusal> refused;  ///< Why nothing was kept; none when the seed was taken.
  std::vector<size_t> lacks{};     ///< The headers whose value is needed, by their index in the seed, ascending.
};
/// What on_seed() decided: what is to be kept, and the answer once it is.
struct DANNAN_API SeedStep : Step {
  SeedAnswer answer;  ///< The answer to the sender.
};
/// Kept as accepted under `set`, so a later move compares it and a name forgotten since counts for
/// nothing; the slot's record is left alone. A name held here at a higher ballot that counts, or at
/// the same ballot with the same summary, stays as it is. Refused, and nothing kept: from a node
/// outside the set, to one in it, or where the slot is recorded under another set no older.
DANNAN_API SeedStep on_seed(const identity::NodeId& self, const identity::NodeId& from, const Seed& request, const Held& held);

// What a change makes of the current values: the new values, one per name (none: absent),
// and an opaque result for the caller (a popped element, SET NX's answer). It may run more
// than once across retries; only the committed attempt's result is the caller's (Mimir's
// review). Deterministic over its input.
struct DANNAN_API Changed {
  std::vector<std::optional<Bytes>> values;
  Bytes result;
  // Optional, one per name: the owner's delta from the value it was given to `values[i]`, sent
  // instead of the whole value to every acceptor that holds that base. The owner's store
  // applies it in keep(); Dannan never reads it. Empty: every value goes whole.
  std::vector<std::optional<Bytes>> deltas{};
  // Whether this change may be applied to a value that may already hold it: a read, a
  // compare-and-set on a version, a write that recognises its own mark. A retry that cannot
  // tell whether another proposer built on an earlier accept of this change runs a repeatable
  // change again, on the retry's own base; any other ends not committed, its outcome unknown (the
  // maintainer, 2026-11-17). Where an earlier accept is known to be under every base, the change is
  // in it already: it is not run again, repeatable or not, and the outcome's values are those found,
  // which another may have written since. An owner that needs its own mark there looks for it.
  bool repeatable = false;
  // The owner declines (0.13.0, Lugh's): nothing is written, and `values` and `result` are
  // ignored. The attempt still commits its read as an identity change, so the value the decline
  // was made on is a majority's, as strict as a read; the outcome says declined, not committed.
  bool decline = false;
  // A stamp the slot's floor is raised to by this change's accept (0.16.0), where the attempt asks for the floor
  // at all: for a change that works its stamp out from the values it is given. Zero: none.
  uint64_t stamp = 0;
};
using Change = std::function<Changed(std::span<const std::optional<Bytes>> current)>;
// A stamped change's (Agreement::change_stamped(), 0.16.0): handed the stamp its accept raises the slot's floor to as well.
using StampedChange = std::function<Changed(std::span<const std::optional<Bytes>> current, uint64_t stamp)>;

// What a reduction makes of one name's answers: its value (none: absent); or, before it can
// say, the answers whose values it needs.
struct DANNAN_API Reduced {
  // One answer's value, by its index in `answers`: whole, or with `since` (a summary, the
  // owner's) only what the holder keeps past it, in the owner's own form (Mimir: the merge
  // operations past a frontier).
  struct Need {
    size_t answer = 0;
    std::optional<Bytes> since{};
  };
  std::optional<Bytes> value{};
  std::vector<Need> need{};
};

// How a majority's answers for one name become its current value (Mimir's review, ask B,
// and option (a) of the design's "Value-less prepare and deltas"). Given the highest-ballot
// answer (the base), with its value, and every answer, each with its summary; an answer's
// value is there only when the prepare carried values or the reduction asked for it. It
// returns the value, or what it needs; once that is fetched it is called again, with those
// values in. Asking twice for one answer refuses the attempt. The default is the base's
// value. Contract: the result is the base advanced by zero or more operations, each later
// than the base's commit in the owner's total order and not already in it; never rolled
// back to an earlier state; deterministic over its input.
using Reduce = std::function<Reduced(const NameState& base, std::span<const NameState> answers)>;

// The value-less change (part 6, Mimir's and Kvasir's ask): one name's base as it is given
// such a change, with no value. `local`: this node's own acceptor answered holding exactly it
// (on the fast path: this node took the last commit), so the owner may read it in place; the
// owner checks its own state still is that base before relying on it.
struct DANNAN_API Base {
  Ballot ballot;
  Bytes summary{};
  bool has_value = false;
  bool local = false;
};
// What a value-less change makes of its bases: a delta per name (none: unchanged) and a
// result; or `decline`, which ends the change at once ("declined"), sending nothing.
// `summaries`, per name: the summary the owner's keep() will set for the base and its delta
// (or the base unchanged). A name without one takes no fast path. A summary that differs from
// what keep() then sets is the owner's bug, costing a slow round, never safety.
struct DANNAN_API Deltas {
  std::vector<std::optional<Bytes>> deltas;
  Bytes result;
  bool decline = false;
  std::vector<std::optional<Bytes>> summaries{};
  // As Changed::repeatable.
  bool repeatable = false;
};
using DeltaChange = std::function<Deltas(std::span<const Base> bases)>;

/// What one acceptor holds of a name under a prefix, never its value.
struct DANNAN_API PrefixEntry {
  Name name;               ///< The name, whole.
  Ballot accepted;         ///< The ballot its state was accepted at.
  Ballot changed_at;       ///< The ballot that last altered it.
  bool has_value = false;  ///< Whether a value is held (false: cleared).
  bool intent = false;     ///< Whether that value is a transaction's intent (transaction.h).
  bool operator==(const PrefixEntry&) const = default;
};

/// What one acceptor holds under a prefix in a slot.
struct DANNAN_API PrefixHeld {
  Ballot forget_floor;               ///< The slot's forget floor there.
  std::vector<PrefixEntry> entries;  ///< In the names' byte order.
};

/// A guard on every name of a slot under a prefix (0.16.0): the change commits only while the prefix's revision there is this.
struct DANNAN_API PrefixGuard {
  Bytes prefix;    ///< The prefix; empty: every name of the slot.
  Bytes revision;  ///< What the prefix was read at (prefix.h, revision()).
  bool operator==(const PrefixGuard&) const = default;
};

// One proposer's attempt under one ballot: prepare, reduce, change, accept. Fed each answer
// as it arrives, in any order; once committed or refused it ignores more.
//
// A plain change goes on to its accept only with proof that its set serves the slot: a
// promiser holding the set settled, or, for a slot no promiser has recorded, the set being
// `genesis`. A promiser holding the set pending from another means a transfer is
// unfinished: the attempt is refused naming it (`unfinished()`), for the runtime to finish.
//
// A transfer moves a whole slot: prepare and accept must each reach a majority of both
// sets, and its accept carries every name the promisers hold, reduced, unchanged.
class DANNAN_API Attempt {
 public:
  enum class Phase : uint8_t { preparing, comparing, fetching, accepting, committed, refused };

  // A value to fetch (the design's "Value-less prepare and deltas"): a name's base, or an
  // answer the owner's reduction asked for. The index of the name, and of the answer (none:
  // the base); the ballot whose value it is; the summary to fetch past (none: the whole
  // value); and the promisers that answered holding exactly that ballot with the same
  // summary, in node order. Any of them holds the same value, so a fetch may move between
  // them. `id` names it to fetched().
  struct Wanted {
    size_t id = 0;
    size_t name = 0;
    // The name itself (a transfer's names are the promisers', not the prepare's).
    Name key;
    std::optional<size_t> answer;
    Ballot ballot;
    std::optional<Bytes> since;
    std::vector<identity::NodeId> holders;
  };

  // A plain change of `names` (none: the slot's record alone, as founding writes it).
  // Throws std::invalid_argument for a ballot of zero or no change.
  Attempt(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, Change change, Reduce reduce, ReplicaSet genesis);
  // A transfer of `slot` from `from` to `to`. Throws std::invalid_argument for a ballot of
  // zero, or a `to` whose version is not above `from`'s.
  static Attempt transfer(ReplicaSet from, ReplicaSet to, Slot slot, Ballot ballot, Reduce reduce = {});
  // The fast path: a plain change by the proposer whose change of `names` at `last`, which
  // reserved `ballot`, was the last committed, with `values` and `changed_at` as it committed
  // them. One round: the attempt starts accepting at the reserved ballot. Throws
  // std::invalid_argument for a ballot not above `last`.
  // `ancestry`, one per name or none: the last commit's values' ancestry.
  static Attempt fast(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, Change change, Ballot last,
                      const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                      const std::vector<std::vector<Ballot>>& ancestry = {});
  /// A stamped change of one name (0.16.0): its accept carries the stamp the change is handed, and each acceptor refuses it
  /// at or below the slot's stamp floor, telling the floor, and otherwise raises the floor to it. The stamp is `from`
  /// (stamp_from()) or one above the highest floor the promisers told, whichever is higher. A change that answers
  /// repeatable, or with deltas, throws std::logic_error: made again, it would be made under another stamp. Throws
  /// std::invalid_argument for other than one name, and as the plain form does.
  Attempt(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, StampedChange change, ReplicaSet genesis);
  /// Its fast path, as fast() is: no promiser has told a floor, so the stamp is `from`.
  static Attempt fast(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, StampedChange change, uint64_t from, Ballot last,
                      const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                      const std::vector<std::vector<Ballot>>& ancestry = {});
  /// A stamped change's lowest stamp: the proposer's clock, or above a floor a refusal told it. Throws std::invalid_argument
  /// for a change not stamped, or once answered.
  void stamp_from(uint64_t from);
  bool is_stamped() const noexcept { return static_cast<bool>(_stamped); }
  /// The stamp this attempt handed its change; none before it ran it, or where it found an earlier accept of the change
  /// already in the values (found_own()) or the change declined.
  const std::optional<uint64_t>& stamp() const noexcept { return _stamp; }
  /// The highest stamp floor a refusal of this attempt's stamp told.
  uint64_t stamp_refused() const noexcept { return _stamp_refused; }
  /// The ballot of the earlier accept of this change (own()) found in the values, which are committed as they are.
  const std::optional<Ballot>& found_own() const noexcept { return _found_own; }
  // A value-less change of `names` by `self` (part 6): value-less, nothing fetched, the change
  // run on the bases. Every recipient is sent the same accept: the deltas, the ballot only for
  // a name left as it is. An acceptor that lacks a base answers need_whole: it is not counted,
  // and is named in need_whole(). Where no name has a delta and every promiser answered every
  // name with its base, that state is chosen already, and the attempt commits with no accept
  // (a current read: one round). Throws std::invalid_argument for a ballot of zero or no change.
  static Attempt deltas(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, DeltaChange change, ReplicaSet genesis, identity::NodeId self);
  // Its fast path: the last commit of `names` by this node was at `last`, reserving `ballot`,
  // leaving each name with `summaries` and `changed_at`; `local` if this node took it. Throws
  // std::invalid_argument for a ballot not above `last` or counts that differ.
  static Attempt fast_deltas(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, DeltaChange change, Ballot last,
                             const std::vector<Bytes>& summaries, const std::vector<Ballot>& changed_at, bool local, identity::NodeId self,
                             const std::vector<std::vector<Ballot>>& ancestry = {});
  /// A catching-up node's read (0.16.0). `self`'s store refuses to vote while it catches up, so `self` is asked
  /// nothing, and the attempt commits once the others that answered may decide without it. Safety: any two groups
  /// that may decide share a member (cluster/deciding.h), so the others that answered meet every deciding half,
  /// whether or not `self` is in it. Each value committed is therefore seen, and once they have promised at this
  /// ballot no ballot below it commits; any two catching-up nodes' reads meet in the same way. `self`'s own state,
  /// wiped or kept, is never counted, so a store that kept its promises across a restart catches up by the same rule.
  /// The second of two so recovers from the first. Throws std::invalid_argument for a transfer, a `self` outside the
  /// set or that may decide by itself (the first of two, or one alone: what it decided so, no other can tell), or
  /// once answered.
  void catching_up(const identity::NodeId& self);
  // Whether this attempt is on the fast path.
  bool is_fast() const noexcept { return _accept && _accept->fast_from.has_value(); }
  // A value-less change: whether the owner declined; the acceptors that needed a name whole;
  // each name's summary as the owner said the commit leaves it; whether it committed without an
  // accept.
  bool declined() const noexcept { return _declined; }
  // A plain change whose owner declined (Changed::decline): the attempt goes on as an identity
  // change, and its commit is a decline, not a change.
  bool declined_change() const noexcept { return _declined_change; }
  // Each name's changed_at before this attempt: what a commit notice says it replaced (the
  // register layer's chaining). Empty until the attempt has its bases.
  const std::vector<Ballot>& previous_changed_at() const noexcept { return _previous; }
  // Each name: 1 where its base's last change is held by fewer than a majority of the set among the
  // promisers' answers, so this proposer did not know it committed and its commit chooses it (0.16.0,
  // the orphan notice). Empty on the fast path and for a transfer.
  const std::vector<uint8_t>& adopted() const noexcept { return _adopted; }
  // Each name's base's transaction id where it held a readable intent, empty bytes otherwise (0.16.0,
  // the resolution notice). Empty for a value-less change and a transfer.
  const std::vector<Bytes>& base_intents() const noexcept { return _base_intents; }
  const std::vector<identity::NodeId>& need_whole() const noexcept { return _need_whole_nodes; }
  const std::vector<std::optional<Bytes>>& summaries() const noexcept { return _new_summaries; }
  bool read_only() const noexcept { return _read_only; }
  bool is_deltas() const noexcept { return static_cast<bool>(_deltas_change); }
  // The ballots this proposer's earlier attempts at the same change sent accepts under that an
  // acceptor may have taken, with each one's result. Where a majority's newest value for every
  // name is one of them, the change is already in it: the attempt commits it unchanged and
  // reports that result. Where every name's newest is below all of them, the change cannot be
  // in it, and is applied. Otherwise another proposer may have built on one of them: a
  // repeatable change is applied, and any other refuses the attempt, its outcome unknown. So a
  // change is never applied twice.
  void own(std::vector<std::pair<Ballot, Bytes>> earlier) { _own = std::move(earlier); }
  // Refused because an earlier accept of this change may be in the value found (own()).
  bool unknown() const noexcept { return _unknown; }
  /// Guards the change (Guard): set before the prepare is sent, on a plain change of names. The
  /// prepare and the accept carry their names; once a majority has promised, each guard's state is
  /// its highest-ballot answer's, and the attempt is refused unless every one was last altered at the
  /// guard's ballot and holds no intent. Throws std::invalid_argument for a transfer, for an
  /// attempt already answered, or for a guard naming one of the names or another guard's name.
  void guard(std::vector<Guard> guards);
  /// Takes some guards as held though an intent is on their name: each by the guard's name and the changed_at the
  /// intent itself was written at, so only that very write passes. For a caller that has read whose intent it is and that it was
  /// laid over the guarded ballot, and that sees to it that its transaction never commits. Throws
  /// std::invalid_argument once answered, or for a name that is no guard's.
  void take_held(std::vector<Guard> held);
  /// What last altered each name a change is given, in their order, as a guard on it would give it (Guard): the forget floor
  /// for an absent name without a changed_at of its own, and none where no floor was asked for.
  using Bases = std::vector<std::optional<Ballot>>;
  /// Fills `bases` each time before this attempt runs its change, for a change that writes down what it was made on. Not for the
  /// fast path, which has run its change already.
  void tell_bases(std::shared_ptr<Bases> bases) { _told_bases = std::move(bases); }
  /// Raises the slot's stamp floor to `stamp` with the prepare and the accept, and asks for it and the forget
  /// floor (zero: asks alone); a transfer carries the highest its promisers hold to every node. Throws std::invalid_argument
  /// once answered.
  void raise_stamp(uint64_t stamp);
  /// The highest stamp floor the acceptors told: once committed, at least every stamp the floor was raised
  /// to by a change or a check of the slot that a majority took before. Zero unless asked for.
  uint64_t stamp_floor() const noexcept { return _stamp_floor; }
  /// The highest forget floor the acceptors told: what a name whose changed_at is zero is judged by, and reads
  /// as. Zero unless the floors were asked for (raise_stamp()).
  const Ballot& forget_floor() const noexcept { return _forget_floor; }
  /// Each guard's state as the majority that promised said it, once it has; in the guards' order.
  const std::vector<GuardState>& guard_states() const noexcept { return _guard_states; }
  /// Refused because a guard's name was altered since its ballot.
  bool guard_failed() const noexcept { return _guard_failed; }
  /// Refused because a guard's name holds a transaction's intent: finish it, then try again.
  bool guard_intent() const noexcept { return _guard_intent; }
  /// The revision of what is held under the guarded prefix in the slot: prefix.h's revision(), with the owner's hash.
  using Revise = std::function<Bytes(const PrefixHeld& held)>;
  /// Guards the change by a prefix, beside any guards on names: set before the prepare is answered, on a plain change of
  /// names. A majority that all answer with the guard's revision hold it. Where they differ the attempt is `comparing`
  /// until each has told what it holds (told_prefix()), and judges the highest of each name. The change may write under the
  /// prefix: a name found as an earlier accept of it (own()) left it is judged as `before` has it, the prefix_before() of the first
  /// attempt that sent an accept. Throws std::invalid_argument for a transfer, once answered, for no `revise`, or for a guard with
  /// no revision.
  void guard_prefix(PrefixGuard guard, Revise revise, std::optional<std::vector<PrefixEntry>> before = std::nullopt);
  /// Comparing: the promisers still to tell what they hold under the prefix.
  const std::vector<identity::NodeId>& comparing() const noexcept { return _comparing; }
  /// What a promiser holds under the prefix, whole, read since it promised; the accept to send, as on_prepare()'s. Ignored unless
  /// comparing and `from` is still to tell.
  std::optional<Accept> told_prefix(const identity::NodeId& from, PrefixHeld held);
  /// A promiser did not tell what it holds: refused, for another ballot.
  void untold_prefix(std::string why);
  /// Once the prefix guard held: the change's own names under the prefix as they stood in its revision, for a later attempt's
  /// `before`.
  const std::optional<std::vector<PrefixEntry>>& prefix_before() const noexcept { return _before; }
  /// Refused because what is held under the prefix is not the guard's revision; guard_failed() too.
  bool prefix_failed() const noexcept { return _prefix_failed; }
  /// Refused so: the prefix's revision as the promisers hold it. It may count a write that never commits, and says nothing of what
  /// changed: read the prefix again before writing at it.
  const Bytes& prefix_found() const noexcept { return _prefix_found; }
  // Asks for no values where it can: a change or a transfer, not yet prepared. Its answers then
  // say what is held, and once enough have promised the attempt is fetching until every base
  // that holds a value, and every answer the reduction asks for, is in. Returns whether it
  // asks for none.
  bool value_less();

  const Prepare& prepare() const noexcept { return _prepare; }
  // The accept, once there is one (at once, on the fast path).
  const std::optional<Accept>& accept() const noexcept { return _accept; }
  // Every node the attempt's messages go to: the set, or both sets of a transfer.
  const std::vector<identity::NodeId>& recipients() const noexcept { return _recipients; }
  // An answer to the prepare; the accept, once enough have promised and only then, to be sent to
  // the nodes due() names.
  std::optional<Accept> on_prepare(const identity::NodeId& from, const PrepareAnswer& answer);
  // Fetching: the values still to fetch.
  const std::vector<Wanted>& wanted() const noexcept { return _wanted; }
  // The value of `wanted()`'s entry `id`, fetched by its ballot: whole, or with `past` only
  // what lies past its `since` (never for an entry without one); the accept to send once
  // everything is in. Ignored unless fetching and still wanted, or `past` with no `since`.
  std::optional<Accept> fetched(size_t id, Bytes value, bool past = false);
  // No holder gave a base's value: refused, for another ballot.
  void unfetched(std::string why);
  // The accept as `node` is sent it, from `accept` (the attempt's, with anything the runtime
  // added). For a name whose base holds a value, unless `node` answered the prepare holding
  // something else or has asked for it whole: the ballot only if the value is unchanged, else
  // the delta if the change gave one, each with the base's ballot and summary. A node not heard
  // from is sent these too, and asks for what it lacks whole. Everything else whole.
  Accept accept_for(const identity::NodeId& node, Accept accept) const;
  /// An answer to the prepare that came once enough had promised: it is never counted, but what it shows its node holds decides
  /// the form of that node's accept as an early one's does (known_lacking(), accept_for()). A transfer's, a refusal and one
  /// misshapen say nothing.
  void promised_late(const identity::NodeId& from, const PrepareAnswer& answer);
  // Whether `node` promised this attempt and showed other than some name's base: it is sent that name whole, and it now
  // refuses every accept of a lower ballot.
  bool known_lacking(const identity::NodeId& node) const;
  /// The recipients the accept is to be sent to now, each named once: ask again after each answer. A
  /// plain change's go at once. A transfer's joining nodes wait until a majority of the old set has
  /// accepted: from then on that set serves no change, so it forgets nothing that a joining node
  /// holds from this move, were the move given up and made again.
  std::vector<identity::NodeId> due();
  // An answer to the accept. An acceptor that needs names whole is not counted: the accept to
  // send it again, with those names whole. One that needs whole a name it was sent whole is
  // counted as refusing.
  std::optional<Accept> on_accept(const identity::NodeId& from, const AcceptAnswer& answer);

  Phase phase() const noexcept { return _phase; }
  // Committed: the names (a transfer's: every name it carried), the values and the change's
  // result. Refused: why, and the highest ballot a refusal named, for the next attempt.
  const std::vector<Name>& names() const noexcept { return _accept ? _accept->names : _prepare.names; }
  const std::vector<std::optional<Bytes>>& values() const noexcept { return _accept ? _accept->values : _none; }
  const std::vector<Ballot>& changed_at() const noexcept { return _accept ? _accept->changed_at : _no_ballots; }
  const Bytes& result() const noexcept { return _result; }
  const std::string& why() const noexcept { return _why; }
  const std::optional<Ballot>& higher() const noexcept { return _higher; }
  const std::optional<ReplicaSet>& serving() const noexcept { return _serving; }
  // Refused because a transfer to this set from the set named is unfinished.
  const std::optional<ReplicaSet>& unfinished() const noexcept { return _unfinished; }
  /// Refused by an acceptor holding an unfinished transfer from this set: the set it goes to. None
  /// once a settled record names another set.
  const std::optional<ReplicaSet>& moving() const noexcept { return _moving; }
  // Evidence: who promised or accepted, who refused.
  const std::vector<identity::NodeId>& accepted() const noexcept { return _accepted; }
  const std::vector<identity::NodeId>& refused() const noexcept { return _refusers; }

 private:
  Attempt() = default;
  // The fast path's accept, from the last commit, once `out` is made.
  static Attempt made_fast(Attempt out, Ballot last, const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                           const std::vector<std::vector<Ballot>>& ancestry);
  bool counted(const identity::NodeId& from);
  // Whether `node` answered the prepare holding other than the base of name `name`.
  bool shows_other(size_t name, const identity::NodeId& node) const;
  void refuse(const identity::NodeId& from, const Refusal& refusal);
  // Whether `nodes` hold a majority of the set, and of `to` for a transfer.
  bool enough(const std::vector<identity::NodeId>& nodes) const;
  std::optional<Accept> plain_accept();
  // Once every base is in: each name reduced, fetching what a reduction asks for, then the
  // change's accept. None while fetching, or once refused.
  std::optional<Accept> reduce_names();
  // Adds a value to fetch: from the promisers that answered `name` with `of`'s ballot and
  // summary.
  void want(size_t name, std::optional<size_t> answer, const NameState& of, std::optional<Bytes> since);
  // A plain change's accept from its names' current values; none once refused as unknown.
  std::optional<Accept> change_bases(std::vector<std::optional<Bytes>> current);
  // Whether an earlier accept of this change (own()) is in the bases, read from each base's
  // ancestry: in every name through one accept (the change is in, once), in none with every
  // ancestry reaching below them all (it is not), or neither (unknown).
  enum class Earlier : uint8_t { none, in, unknown };
  std::pair<Earlier, const std::pair<Ballot, Bytes>*> earlier() const;
  // Each name's new ancestry, from its base.
  std::vector<std::vector<Ballot>> descended() const;
  // A transfer's accept: every name's current value, unchanged by any change.
  Accept transfer_bases(std::vector<std::optional<Bytes>> current);
  // A value-less change's accept from its bases, or none once committed (read) or declined.
  std::optional<Accept> delta_bases();
  // An accept carrying `deltas` (none: the ballot only, where the base holds a value) against
  // `bases`, with `summaries` the bases' summaries.
  Accept compact(std::vector<std::optional<Bytes>> deltas, const std::vector<Ballot>& bases, const std::vector<Bytes>& summaries,
                 const std::vector<uint8_t>& has_value, const std::vector<Ballot>& changed_at) const;
  // Once `_names`, `_per_name` and `_from` are set: the bases, then fetching or reducing.
  std::optional<Accept> gather();
  void note_unchanged(const Accept& accept);
  std::optional<Accept> transfer_accept();
  // The accept made: the attempt is accepting.
  Accept accepting(Accept accept);

  Prepare _prepare;
  std::vector<identity::NodeId> _recipients;
  // catching_up()'s node, asked nothing and never counted.
  std::optional<identity::NodeId> _catching_up;
  Change _change;
  Reduce _reduce;
  ReplicaSet _genesis;
  std::vector<std::pair<Ballot, Bytes>> _own;
  std::vector<Guard> _guards;
  std::vector<GuardState> _guard_states;
  std::vector<Guard> _held_guards;
  std::shared_ptr<Bases> _told_bases;
  bool _guard_failed = false;
  bool _guard_intent = false;
  // Changed::stamp, of the change as this attempt made it; a stamped change's own stamp.
  uint64_t _change_stamp = 0;
  // A stamped change's: the change, its lowest stamp, the stamp handed it, and the floor its refusals told.
  StampedChange _stamped;
  uint64_t _stamp_from = 0;
  std::optional<uint64_t> _stamp;
  uint64_t _stamp_refused = 0;
  std::optional<Ballot> _found_own;
  // The change run on `values`: a stamped one handed its stamp, its answer checked.
  Changed run_change(std::span<const std::optional<Bytes>> values);
  uint64_t _stamp_floor = 0;
  Ballot _forget_floor;
  // Each answer's floors, the highest kept.
  template <typename Answer>
  void told_floors(const Answer& answer) {
    _stamp_floor = std::max(_stamp_floor, answer.stamp_floor.value_or(0));
    _forget_floor = std::max(_forget_floor, answer.forget_floor);
  }
  // Once a majority has promised: refused, and true, where a guard does not hold.
  bool guards_broken();
  // Once a majority has promised: whether the prefix guard holds, or is refused, or is to be compared.
  bool prefix_holds();
  void prefix_altered(Bytes found);
  // Whether an earlier accept of this change left `entry` as it is.
  bool own_write(const PrefixEntry& entry) const;
  // The change's own names among `entries`, kept as _before where there is none yet.
  void note_before(const std::vector<PrefixEntry>& entries);
  // Every guard holds: the change's accept, or a transfer's.
  std::optional<Accept> proceed();
  std::optional<PrefixGuard> _prefix;
  Revise _revise;
  std::optional<std::vector<PrefixEntry>> _before;
  std::vector<identity::NodeId> _comparing;
  std::vector<PrefixHeld> _told_held;
  std::vector<identity::NodeId> _told_by;  // whose each of _told_held is
  Bytes _prefix_found;
  bool _prefix_failed = false;
  Phase _phase = Phase::preparing;
  std::vector<identity::NodeId> _heard;
  std::vector<PrepareAnswer> _answers;  // per promise
  std::vector<identity::NodeId> _promised;
  // Once enough have promised: the names (a transfer's, every one any promiser holds), each
  // one's base, its answers and who gave each, and whether the accept leaves it unchanged.
  std::vector<Name> _names;
  std::vector<NameState> _bases;
  std::vector<std::vector<NameState>> _per_name;
  std::vector<std::vector<identity::NodeId>> _from;
  // What each that promised late showed, by name, without its values.
  std::map<identity::NodeId, std::vector<NameState>> _late;
  std::vector<uint8_t> _unchanged;
  // Each name's current value once reduced, and the answers its reduction has asked for.
  std::vector<std::optional<std::optional<Bytes>>> _current;
  std::vector<std::vector<size_t>> _asked;
  std::vector<Wanted> _wanted;
  size_t _next_wanted = 0;
  // The names each acceptor asked for whole, by index.
  std::map<identity::NodeId, std::vector<size_t>> _whole;
  // A value-less change's.
  DeltaChange _deltas_change;
  identity::NodeId _self;
  bool _declined = false;
  bool _declined_change = false;
  std::vector<Ballot> _previous;
  std::vector<uint8_t> _adopted;
  std::vector<Bytes> _base_intents;
  bool _read_only = false;
  bool _unknown = false;
  // Refusals naming another set held only pending, while they all name one: that set, and how
  // many.
  std::optional<ReplicaSet> _pending_elsewhere;
  size_t _pending_count = 0;
  std::vector<identity::NodeId> _need_whole_nodes;
  std::vector<std::optional<Bytes>> _new_summaries;
  std::vector<identity::NodeId> _accepted;
  std::vector<identity::NodeId> _sent;  // named by due()
  std::vector<identity::NodeId> _refusers;
  std::optional<Accept> _accept;
  Bytes _result;
  std::string _why;
  std::optional<Ballot> _higher;
  std::optional<ReplicaSet> _serving;
  std::optional<ReplicaSet> _unfinished;
  std::optional<ReplicaSet> _moving;
  std::vector<std::optional<Bytes>> _none;
  std::vector<Ballot> _no_ballots;
};

}  // namespace dannan::agree
