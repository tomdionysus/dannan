//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: a transaction whose parts a hosted system lays itself, and whose
/// one decision is one register, its record.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan implements `Transactions` yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7). Not here until its model passes: the engine's
/// own change over several registers of one set or over several sets.
///
/// How it goes. begin() makes the record, pending. The host then lays its intents, each a change of
/// one register by Registers, in that register's own set; an intent is part of the host's own value,
/// in the host's own form, and carries the TxnRef. commit() or abort() gives the record its verdict,
/// which is written once and never changed. Then each place that holds an intent is resolved by the
/// host's resolver, and the record is removed. Whoever meets an intent asks state() of its TxnRef, or
/// finish().
///
/// The record and the intents are ordinary decided registers, so they are carried over every change of
/// formation. The places may be in any slots, of any spaces, of any domain the host opens. Before a
/// space that holds intents, or the record's own space, is ended, the host's sweep() has finished.

#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "dannan/cluster/reason.h"
#include "dannan/cluster/registers.h"
#include "dannan/cluster/standing.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"

namespace dannan::cluster {

/// A transaction's id: the stamp it began at (8 bytes, big-endian), then what makes it unique to the
/// node and the run that began it. Ordered as bytes, so an older transaction has the smaller id on
/// every node, which is what "older wins" compares.
struct TxnId {
  std::array<uint8_t, 40> bytes{};
  auto operator<=>(const TxnId&) const = default;

  /// The stamp it began at: the id's first eight bytes, which a host may rely on.
  constexpr contract::HlcStamp stamp() const noexcept {
    uint64_t value = 0;
    for (size_t at = 0; at < 8; ++at) value = (value << 8) | bytes[at];
    return contract::HlcStamp{value};
  }
};

/// What an intent carries: which transaction it is of and where its record is. The host keeps it in
/// its value, every field of it.
struct TxnRef {
  TxnId id;
  /// The record's register, and which life of the space it was made in (`SetState::space_count`).
  Space space;
  uint64_t space_count = 0;
  Name name;
  /// Where the record was made: what tells a record that was removed from one that was lost.
  At made;
  bool operator==(const TxnRef&) const = default;

  /// Whether a record that is not found may have been lost, not removed: `loss`, the mark of the
  /// record's set, is of a formation newer than the one the record was made in.
  bool may_be_lost(const LossMark& loss) const noexcept {
    return loss.any() && std::tie(loss.generation, loss.formation) > std::tie(made.generation, made.formation);
  }
};

/// One place a transaction laid intents in: a slot of a space's register table, as
/// Registers::slot_of answers it (nought where the space is one set). The record names the places,
/// so that another node can finish the transaction.
struct TxnPlace {
  Space space;
  uint64_t space_count = 0;
  uint32_t slot = 0;
  bool operator==(const TxnPlace&) const = default;
};

/// The most places one transaction has.
inline constexpr size_t max_txn_places = 256;

/// Where a transaction stands.
enum class TxnState : uint8_t {
  /// No verdict yet. A reader takes what stood before the intent; a writer waits, or finishes it once
  /// it has expired.
  pending = 1,
  /// Verdict: every intent becomes what it was laid to become.
  committed = 2,
  /// Verdict: every intent goes back to what stood before it.
  aborted = 3,
  /// No record is held, and it was not lost: it was resolved and removed. Whoever met an intent reads
  /// that register again: an intent still there was never committed.
  gone = 4,
  /// No record is held, and the record's set has since opened with a reported loss: the verdict may
  /// have been lost with it, committed or aborted. The engine resolves nothing by this; the host
  /// decides from what it holds.
  lost = 5,
};

/// "pending", "committed", "aborted", "gone", "lost".
constexpr std::string_view txn_state_name(TxnState state) noexcept {
  switch (state) {
    case TxnState::pending:
      return "pending";
    case TxnState::committed:
      return "committed";
    case TxnState::aborted:
      return "aborted";
    case TxnState::gone:
      return "gone";
    case TxnState::lost:
      return "lost";
  }
  return "unknown";
}

/// Whether the state is a verdict, which never changes.
constexpr bool is_verdict(TxnState state) noexcept { return state == TxnState::committed || state == TxnState::aborted; }

/// The answer to begin().
struct TxnBegun {
  /// applied: the record is decided, pending. refused: nothing was made. not_known: a record may have
  /// been made; no intent was laid for it, and a sweep removes it once it has expired.
  Result result = Result::applied;
  Refusal refusal;
  /// applied: what every intent carries.
  TxnRef ref;
  /// The stamp after which another may abort it while it is pending.
  contract::HlcStamp expires;
  Ballot ballot;
  Evidence evidence;
};

/// The answer to commit(), abort(), state() and finish().
struct TxnAnswer {
  /// applied: the transaction stands as was asked (state() always, where it could be read).
  /// declined: it stands otherwise, and `state` says how. refused: nothing was started. not_known: the
  /// end of the round that would have given the verdict was not learnt; state() settles it.
  Result result = Result::applied;
  Refusal refusal;
  /// Where it stands. Read with applied and declined only.
  TxnState state = TxnState::pending;
  /// committed: the stamp it committed at, above every push and above the `after` its host gave.
  contract::HlcStamp commit_stamp;
  /// pending: the stamp it expires at, and the highest push so far: it commits only above that.
  contract::HlcStamp expires;
  contract::HlcStamp pushed_to;
  /// A verdict: the places named with it.
  std::vector<TxnPlace> places;
  Ballot ballot;
  Evidence evidence;
};

/// What became of a transaction's places after its verdict.
struct TxnResolved {
  /// Whether every place was resolved and the record removed.
  bool whole = false;
  /// The places not resolved. The record stays while there are any after a commit, for the next that
  /// meets an intent, or a sweep.
  std::vector<TxnPlace> left;
  /// The first reason, for a person. Empty when whole.
  std::string why;
};

/// What a sweep found and did.
struct TxnSwept {
  /// Records whose places were resolved and which were removed.
  size_t finished = 0;
  /// Pending and not expired: left as they are.
  size_t live = 0;
  /// Left for another sweep.
  size_t left = 0;
  /// Whether every record this node holds of the space was gone through.
  bool whole = false;
  /// Why something was left, or why the sweep stopped. Empty when nothing was.
  std::string why;
};

/// Transactions, as a hosted system is handed them. Thread-safe: any call from any thread. No call
/// waits; each answers through `done`, posted to the executor passed, exactly once and never inline.
class Transactions {
 public:
  virtual ~Transactions() = default;

  /// Resolves every intent of `ref` in `place`, and calls `done` once: with nothing when none is left
  /// there, or with why not. `state` is `committed` (each to its new value, at `commit_stamp`), or
  /// `aborted` or `gone` (each to what stood before it); never `pending` or `lost`. It may be called for
  /// a place no intent reached, again for the same place, and on several nodes at once: it resolves
  /// what it finds, each a decided change conditional on the intent being there. Run on the executor
  /// of the call it was given to; `done` may be called from any thread.
  using Resolver =
      std::function<void(const TxnPlace& place, const TxnRef& ref, TxnState state, contract::HlcStamp commit_stamp, std::function<void(std::string why)> done)>;

  /// Begins a transaction: makes its record, pending, as a register of `space` named by the engine, in
  /// the slot that name falls in. `lifetime` is to outlast the laying of every intent and the commit:
  /// past it any node may abort the transaction. One dropped by its owner does nothing but expire.
  virtual void begin(const Space& space, std::chrono::milliseconds lifetime, contract::Deadline deadline, contract::Executor executor,
                     contract::Done<contract::Outcome<TxnBegun>> done) = 0;

  /// Commits it, in one change of its record: at a stamp above every push and above `after` (a zero
  /// stamp: no bound), which the answer tells. Every intent has been laid before this is asked, and
  /// `places` names every place that has one. Declined where it was aborted already, or is `gone` or
  /// `lost`: a commit makes no record. The verdict is written once, so a commit whose end was not known
  /// may be asked again with the same places: where the first was decided, the answer is that one's,
  /// its stamp included.
  ///
  /// With a verdict, `resolver` is then called for each place, and the record is removed when all are
  /// resolved: told to `resolved` (may be empty), once, after `done`. After `not_known` nothing is
  /// resolved, and `resolved` says so.
  /// The fault is `invalid`, and nothing was started, for more than `max_txn_places` places, one given
  /// twice, or places with no resolver.
  virtual void commit(const TxnRef& ref, std::vector<TxnPlace> places, contract::HlcStamp after, Resolver resolver, contract::Deadline deadline,
                      contract::Executor executor, contract::Done<contract::Outcome<TxnAnswer>> done, std::function<void(TxnResolved)> resolved) = 0;

  /// Aborts it, expired or not: for its owner, or for one who knows that it has lost or that its owner
  /// is gone. Declined where it was committed already, or is `gone` or `lost`. Otherwise as commit().
  virtual void abort(const TxnRef& ref, std::vector<TxnPlace> places, Resolver resolver, contract::Deadline deadline, contract::Executor executor,
                     contract::Done<contract::Outcome<TxnAnswer>> done, std::function<void(TxnResolved)> resolved) = 0;

  /// Where the transaction stands: a strict read of its record. With a `snapshot` it is a push as
  /// well: where the record is pending, the asking makes it decided that the transaction commits only
  /// above `snapshot`, so a reader at that stamp may take what stood before the intent, and that stays
  /// true. The push is part of the record's decided value and outlives a change of formation.
  virtual void state(const TxnRef& ref, std::optional<contract::HlcStamp> snapshot, contract::Deadline deadline, contract::Executor executor,
                     contract::Done<contract::Outcome<TxnAnswer>> done) = 0;

  /// Finishes the transaction of an intent met in `met`, as far as it may be. With a verdict: every
  /// place the record names, and `met`, is resolved, and the record removed. Pending and expired by
  /// this node's corrected time: it is aborted, then the same; its record names no places yet, so `met`
  /// alone is resolved, and any other intent finds the transaction `gone`. `gone`: `met` is resolved.
  /// Pending and live, or `lost`: nothing is done, and the answer says which. Any number of nodes may
  /// finish one transaction at once, its owner included.
  virtual void finish(const TxnRef& ref, const TxnPlace& met, Resolver resolver, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<TxnAnswer>> done, std::function<void(TxnResolved)> resolved) = 0;

  /// Finishes the transactions whose records are in `space` and that nobody will meet again: an owner
  /// that died before its record was removed leaves one. It goes through the records this node holds,
  /// so a call on each member now and then finds them all; the host says when, for the engine has no
  /// timer for it. Safe beside any other call. Records removed leave no names to forget: the engine
  /// drops a removal itself.
  virtual void sweep(const Space& space, Resolver resolver, contract::Deadline deadline, contract::Executor executor,
                     contract::Done<contract::Outcome<TxnSwept>> done) = 0;
};

}  // namespace dannan::cluster
