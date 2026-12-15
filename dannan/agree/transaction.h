//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Atomic commit across slots (item 26, 0.15.0): a transaction's id, the intent a part leaves in
/// a value, and the record whose one change is the commit point. The design is
/// TODO/2026-11-29-atomic-commit.md; this header is its encodings, which every node reads alike.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/export.h"

namespace dannan::agree {

/// A transaction's id: the hybrid clock's stamp when it began (8 bytes, big-endian), the node that
/// began it (16) and that node's durability epoch (16). Ordered as bytes, so an older transaction
/// has the smaller id across the whole cluster, which is what "older wins" compares; and unique,
/// since one node's stamps never repeat within an epoch.
struct DANNAN_API TxnId {
  /// The id's bytes.
  std::array<uint8_t, 40> bytes{};
  /// Ordered as bytes: older first.
  auto operator<=>(const TxnId&) const = default;

  /// The id of a transaction begun at `stamp` (the HLC's) on `node` in `epoch`.
  static TxnId of(uint64_t stamp, const identity::NodeId& node, const identity::NodeId& epoch) noexcept;
  /// The stamp it began at: the id's first eight bytes, which a hosted system may rely on.
  uint64_t stamp() const noexcept;
};

/// What a part leaves in a value it locks: whose it is, where its record is, and the value as it
/// was before (none: absent), which a reader of a pending transaction takes. The hosted system
/// keeps it inside its own value at its own granularity (a Kvasir row, a Mimir key).
struct DANNAN_API Intent {
  /// The transaction.
  TxnId id;
  /// The slot its record lives in.
  Slot record_slot = 0;
  /// The value before the transaction.
  std::optional<Bytes> kept;
  /// What last altered the value before it was laid, as a guard on the name would give it (Guard): zero for a name never
  /// written. None where it is not known: an intent of 0.15, or one laid where a replica keeps no floors.
  std::optional<Ballot> base{};
  /// As written.
  auto operator<=>(const Intent&) const = default;
};

/// Whether `bytes` begin with an intent's mark, readable here or not.
DANNAN_API bool is_intent(std::span<const uint8_t> bytes) noexcept;
/// An intent as bytes, beginning with a mark no other value of Dannan's begins with. One with a base is in a format
/// that 0.15 refuses to read (decode_intent() throws there); one without is in 0.15's own.
DANNAN_API Bytes encode_intent(const Intent& intent);
/// The intent `bytes` hold, or nothing when they do not begin with an intent's mark (any other value).
/// @throws std::runtime_error for bytes that have the mark and cannot be read, such as one in a later
///   format: a lock this build does not understand, never a plain value.
DANNAN_API std::optional<Intent> decode_intent(std::span<const uint8_t> bytes);

/// Where a transaction stands, as its record says.
enum class TxnState : uint8_t {
  /// Begun; neither decided. A reader takes an intent's kept value; a writer waits, or aborts it past
  /// its expiry.
  pending = 1,
  /// Decided: every intent becomes the record's value for its name.
  committed = 2,
  /// Decided: every intent becomes its kept value.
  aborted = 3,
  /// No record is held: it was decided, resolved and cleared, or never laid. Never in a record. Who
  /// met the intent reads its register again: an intent still there was never decided committed.
  gone = 4
};

/// A transaction's record: one register in its record slot, whose change from pending to
/// committed or aborted is the transaction's one decision.
struct DANNAN_API TxnRecord {
  /// Where it stands.
  TxnState state = TxnState::pending;
  /// The hybrid clock's time after which another may abort it while pending.
  uint64_t expiry_stamp = 0;
  /// Committed: the hybrid clock's stamp chosen at decide, after every read it must follow.
  uint64_t commit_stamp = 0;
  /// The highest snapshot a reader has been told it may read below this transaction at: the commit
  /// stamp is above it.
  uint64_t floor = 0;
  /// Committed: each part's slot, so whoever finishes the transaction can finish all of it.
  std::vector<Slot> slots;
  /// Committed: each part's names and new values (none: absent), part by part.
  std::vector<std::vector<Name>> names;
  /// Committed: each part's new values, in the order of `names`.
  std::vector<std::vector<std::optional<Bytes>>> values;
  /// As written.
  auto operator<=>(const TxnRecord&) const = default;
};

/// The most parts one transaction has: what its record names.
constexpr uint32_t max_txn_parts = 256;

/// How many bytes encode_record() makes of `record`, without making them.
DANNAN_API size_t record_size(const TxnRecord& record) noexcept;
/// A record as bytes.
DANNAN_API Bytes encode_record(const TxnRecord& record);
/// The record `bytes` hold.
/// @throws std::runtime_error for bytes encode_record() did not make.
DANNAN_API TxnRecord decode_record(std::span<const uint8_t> bytes);

/// The prefix every record's name begins with in its slot: 0xFF 0x00 "dannan.txn/". A hosted name
/// with it is refused (a hosted system whose names are any bytes escapes this one prefix).
DANNAN_API std::span<const uint8_t> reserved_prefix() noexcept;
/// Whether `name` begins with the reserved prefix.
DANNAN_API bool is_reserved(std::span<const uint8_t> name) noexcept;
/// The record's name for `id`: the prefix, then the id.
DANNAN_API Name record_name(const TxnId& id);

}  // namespace dannan::agree
