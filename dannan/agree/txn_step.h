//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// One step of a transaction as data (0.16.0): what its coordinator asks of one slot, made into a Change by
/// whichever node may propose there. A coordinator in the slot's set makes it itself; one outside sends it to a
/// member. Either way the change is the one change_of() makes. The design is section 5b of
/// TODO/2026-12-13-0.16.0-design.md.

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/agree/transaction.h"
#include "dannan/export.h"

namespace dannan::agree {

/// One change a transaction makes of one slot's names.
struct DANNAN_API TxnStep {
  /// Which of the closed few it is.
  enum class Kind : uint8_t {
    /// No change: the names as they stand.
    read = 1,
    /// An intent laid on each name, and on the first part the record, pending, whose name is the last.
    lock = 2,
    /// The record of a stepwise transaction laid, pending.
    begin = 3,
    /// The record from pending to committed. Only the transaction's own coordinator makes this step.
    commit = 4,
    /// Each name from the transaction's intent to its new value, or to what the intent kept.
    give_back = 5,
    /// The record from pending to aborted.
    abort = 6,
    /// The record cleared.
    clear = 7,
    /// The guards of one slot checked at `stamp`, which its floor is raised to; no name is changed.
    check = 8
  };
  Kind kind = Kind::read;    ///< Which step.
  TxnId id;                  ///< The transaction it is a step of.
  std::vector<Name> names;   ///< The names it changes, or reads.
  Slot record_slot = 0;      ///< lock: the slot of the record, which each intent names.
  bool with_record = false;  ///< lock: whether the last name is the record.
  /// lock: whether an earlier try found the record, so that one now missing was decided and cleared.
  bool record_seen = false;
  uint64_t expiry_stamp = 0;  ///< lock, begin: the pending record's.
  TxnRecord decision;         ///< commit: the record to write, but for its floor and its commit stamp.
  /// commit: the stamp to commit at, or the lowest. give_back with `values`: the transaction's commit stamp, which the
  /// slot's floor is raised to.
  uint64_t stamp = 0;
  uint64_t after = 0;  ///< commit, not `exact`: a stamp the commit is to be above.
  /// commit: at `stamp` and no other, as its guards were checked there; a record whose floor has reached it is left pending.
  bool exact = false;
  /// give_back: the new values, name by name; none where the transaction did not commit.
  std::optional<std::vector<std::optional<Bytes>>> values;
  /// abort: the stamp its expiry is judged at; none: aborted whatever its expiry. A step with guards: the stamp the
  /// expiry of an older transaction that holds one of their names is judged at; a younger is aborted whatever its expiry.
  std::optional<uint64_t> now;
  /// check, and a commit whose guards are all in the record's slot: what must be unchanged.
  std::vector<Guard> guards;
  /// A step with guards: transactions known to have committed or gone, whose intents are finished and never taken as held.
  std::vector<TxnId> ended;
  /// Field by field.
  bool operator==(const TxnStep&) const = default;
};

/// Another transaction's intents on names that a step guards, laid over exactly the guarded versions: while it never
/// commits, those guards hold.
struct DANNAN_API TxnHolder {
  TxnId id;                 ///< That transaction.
  Slot record_slot = 0;     ///< Where its record is.
  std::vector<Name> names;  ///< The guarded names it holds.
  /// Field by field.
  bool operator==(const TxnHolder&) const = default;
};

/// What a step tells its coordinator beside the outcome, gathered over every run of its change.
struct DANNAN_API TxnTold {
  /// lock: another transaction's intent on one of the names, as last found. From a step made by another node, its
  /// transaction and its record's slot alone.
  std::optional<Intent> theirs;
  bool record_seen = false;        ///< lock: whether any try found the record.
  bool proposed = false;           ///< commit: whether any try may have written it.
  std::optional<uint64_t> raised;  ///< commit, `exact`: the record's floor that refused it, as last found.
  std::vector<TxnHolder> held;     ///< check: the transactions taken as held, for the coordinator to abort.
  /// commit with guards: nothing was sent, as a holder of one has to be aborted between a check and the commit.
  bool own_round = false;
  /// Field by field.
  bool operator==(const TxnTold&) const = default;
};

/// Whether a step may be made again where an earlier try may have been taken: every one but the lock that lays the record.
DANNAN_API bool repeats(const TxnStep& step) noexcept;
/// What the slot's stamp floor is raised to as the step is made: a commit's stamp where its values are written, a check's
/// where its guards are, zero (the floor asked for alone) for a lock and for a commit with guards, and none for the rest.
DANNAN_API std::optional<uint64_t> raise_of(const TxnStep& step) noexcept;
/// Why `step` may not be made: a name under the reserved prefix that is not its own record's, the record missing from a
/// step that is of it, guards on a step that has none or twice on one name, or counts that differ. Empty when it may. What a member asks of a step sent to it.
DANNAN_API std::string unusable(const TxnStep& step);
/// The change `step` is, telling `told` as it runs. `bases`, for a lock: what last altered each name, as the attempt finds it.
DANNAN_API Change change_of(TxnStep step, std::shared_ptr<TxnTold> told, std::shared_ptr<const Attempt::Bases> bases = {});

/// This transaction's own intent in `value`, if that is what is there.
DANNAN_API std::optional<Intent> own_intent(const TxnId& id, const std::optional<Bytes>& value);

}  // namespace dannan::agree
