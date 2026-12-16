//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <span>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/crypto/ports.h"

namespace dannan::agree {

/// The longest a revision is: its version byte and a digest of 64 bytes.
inline constexpr size_t max_revision = 65;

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

/// What a majority's answers come to together.
struct DANNAN_API PrefixMerged {
  Ballot forget_floor;               ///< The highest told.
  std::vector<PrefixEntry> entries;  ///< Each name's highest accepted, in byte order, without what a revision leaves out.
  std::vector<Name> uncertain;       ///< Names whose highest fewer than `majority` answers hold: perhaps never committed.
};

/// Whether `name` begins with `prefix`. An empty prefix is of every name.
DANNAN_API bool under(std::span<const uint8_t> name, std::span<const uint8_t> prefix) noexcept;

/// What an acceptor holds under a prefix, from its store's load of it (AcceptorStore::load_prefix()), in byte order: names
/// accepted under the set of `version` or a newer one, Dannan's reserved names left out.
DANNAN_API PrefixHeld held_under(const Held& loaded, uint64_t version);
/// The highest ballot promised or accepted of any of them, whatever set it counts for (Held::under).
DANNAN_API Ballot highest_under(const Held& loaded);

/// Puts acceptors' answers together.
DANNAN_API PrefixMerged merge(const std::vector<PrefixHeld>& answers, size_t majority);

/// The revision of a prefix in a slot: a version byte, then the hash of the prefix, the slot, its forget floor and
/// each name's changed_at, in one encoding. Compared for equality only. Left out: Dannan's reserved names, a name
/// never accepted, and a cleared name at or below the forget floor, as a purge that has reached only some acceptors must not
/// give one state two revisions. `entries` are in byte order.
DANNAN_API Bytes revision(const crypto::Hash& hash, std::span<const uint8_t> prefix, Slot slot, const PrefixHeld& held);

}  // namespace dannan::agree
