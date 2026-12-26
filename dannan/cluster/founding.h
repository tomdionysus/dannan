//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: the founding, and the small values every other header uses.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan answers with these yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7).
///
/// Everything a node keeps or sends belongs to one founding: its chain, its stores, each session,
/// each ballot, each formation and each lease number. A message or a store of another founding is
/// refused whole.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dannan/identity/node_id.h"

namespace dannan::cluster {

/// A value's bytes.
using Bytes = std::vector<uint8_t>;

/// A member's node id: the one type a node is named by in Dannan and in every system it hosts,
/// sixteen bytes, ordered by its bytes. Its text form is identity::to_string, thirty-two lower-case
/// hex digits, and identity::NodeId::parse reads it back; a store may key on either.
using NodeId = identity::NodeId;

/// A hosted system's name, as the list's records carry it.
using System = std::string;

/// A founding's id: the hash of its record 1, as lower-case hex. Empty: none.
using FoundingId = std::string;

/// A founding that a founding was made over, directly or further back.
struct Ancestor {
  FoundingId id;
  uint64_t generation = 0;
  /// The version of that founding's list the next one was made out of.
  uint64_t made_out_of = 0;
  bool operator==(const Ancestor&) const = default;
};

/// A member of an earlier founding that was not carried on, and has not yet joined as a former
/// member or been declared gone.
struct FormerMember {
  NodeId node;
  /// The founding it was a member of.
  FoundingId of;
  bool operator==(const FormerMember&) const = default;
};

/// The founding this node has adopted. Readable at once from a session and from a store.
struct Founding {
  /// Empty: this node is not founded.
  FoundingId id;
  /// 1 for a cluster founded new; one more than the founding it was made over.
  uint64_t generation = 0;
  /// The founding it was made over, if any.
  std::optional<Ancestor> made_over;
  /// That one's own ancestors, nearest first.
  std::vector<Ancestor> ancestors;
  /// The former members still missing.
  std::vector<FormerMember> former_missing;

  bool founded() const noexcept { return !id.empty(); }
  bool operator==(const Founding&) const = default;
};

}  // namespace dannan::cluster
