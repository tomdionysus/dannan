//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: the agreed list, as values.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan answers with these yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7).
///
/// The list is a chain of records: record 1 is the founding, each later record is one change.
/// The list at a version is the chain read up to that record; versions only rise. A member is in
/// the list from its `joined` record until it is retired, in one order every node holds alike:
/// that order, never placement's rank, is the order of every set. Whether a member can be reached
/// is advice (`Reach`), never membership: a silent member stays in its sets until it is retired.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dannan/cluster/founding.h"
#include "dannan/contract/hlc.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// What a member runs of one hosted system: the fields of its `joined` record, as changed by its
/// `system` and `incarnation` records.
struct SystemFields {
  System system;
  /// Holds heads: a space is held by the members that hold heads.
  bool holds_heads = false;
  /// Stores objects; these may be fewer than those that hold heads.
  bool stores_objects = false;
  /// The size offered, in bytes; changed only by an operator's act, never free space.
  uint64_t capacity = 0;
  /// The stored-format version it reads and writes.
  uint32_t stored_format = 0;
  /// The capabilities it has, by name (whether it checks guards, keeps the stamp floor, ...).
  std::vector<std::string> capabilities = {};
  /// That system's incarnation on this member; a new one is a different seat in every set.
  uint64_t incarnation = 0;
  bool operator==(const SystemFields&) const = default;
};

/// How a member came into this founding.
enum class Came : uint8_t {
  /// In the founding's first list.
  founded = 0,
  /// Joined as new.
  joined,
  /// Joined as a former member of `Member::former_of`.
  former,
};

/// One member, as the list at a version shows it.
struct Member {
  NodeId node;
  /// The node's incarnation.
  uint64_t incarnation = 0;
  std::vector<SystemFields> systems;
  Came came = Came::joined;
  /// For `Came::former`: the founding it was last of.
  FoundingId former_of;
  /// The version of the record that brought it into the list.
  uint64_t since = 0;
  /// The version of the record that gave it the node incarnation it has now (`since`, if it has had one).
  uint64_t incarnation_since = 0;
  /// Marked silent: the cluster time since which it has not been heard. Still a member, still in its sets.
  std::optional<contract::HlcStamp> silent_since;
  /// It has asked to go: placed in no new formation, granted no new seat or lease.
  bool leaving = false;
  /// The mark of the disk's memory of the list it has under this incarnation. A node whose disk shows
  /// another has forgotten what it voted: it neither votes nor counts until it has the next
  /// incarnation.
  NodeId mark{};
  bool operator==(const Member&) const = default;
};

/// Why a member was retired.
enum class RetiredFor : uint8_t { silent = 0, stood_down };

/// A member the list no longer shows, kept readable at any time.
struct Retired {
  NodeId node;
  uint64_t incarnation = 0;
  RetiredFor cause = RetiredFor::silent;
  /// When it was marked silent, if it was.
  std::optional<contract::HlcStamp> silent_at;
  /// When it was retired, and at which version.
  contract::HlcStamp retired_at;
  uint64_t at_version = 0;
  bool operator==(const Retired&) const = default;
};

/// The settings the list carries. Changed by a `setting` record, one a record.
struct Settings {
  std::chrono::milliseconds dead_after{0};
  std::chrono::milliseconds heartbeat{0};
  /// F: the fence time.
  std::chrono::milliseconds fence{0};
  /// G: the guard.
  std::chrono::milliseconds guard{0};
  /// The two clock rates the fence is scaled by, in parts per million from true: fast and slow.
  int32_t rate_fast_ppm = 0;
  int32_t rate_slow_ppm = 0;
  std::chrono::milliseconds notice{0};
  /// Whether a member long silent is retired without an operator.
  bool automatic_retire = false;
  /// How long objects are kept after a founding again.
  std::chrono::seconds keep_objects_for{0};
  /// The version of the placement function in force; a node that lacks it does not place.
  uint32_t placement_function = 0;
  bool operator==(const Settings&) const = default;
  /// Whether no lease can outlast the guard: a guard counted on the fastest clock is longer than a fence
  /// time counted on the slowest, and the fence time is shorter than `dead_after`. A fence time of
  /// nought holds: nobody has a lease by another's word.
  DANNAN_API bool fence_holds() const;
};

/// A hold: the named system keeps the member's seats (or any member's) from being retired or moved
/// for the spaces named.
struct Hold {
  /// The record's version: what `hold_ended` names.
  uint64_t version = 0;
  /// None: a standing hold, for any member.
  std::optional<NodeId> member;
  System system;
  /// The spaces named; empty: the whole system.
  std::vector<std::string> spaces;
  std::string reason;
  /// A standing hold: the members it has been ended for, each until it joins again.
  std::vector<NodeId> ended_for;
  /// A delay of the member's own `retired` at a stand-down (`member` names it), asked by the system
  /// named. It holds nothing else; an operator or the system ends it by its version like any hold.
  bool delay = false;
  bool operator==(const Hold&) const = default;
};

/// The kinds of record in the chain.
enum class RecordKind : uint8_t {
  founded = 1,
  joined,
  system,
  incarnation,
  silent,
  returned,
  leaving,
  retired,
  hold,
  hold_ended,
  gone,
  space_settings,
  setting,
};

/// One record of the chain, as a subscription delivers it: its place, its kind, whom it is about,
/// and its bytes. The list after it is read with `Cluster::list()`.
struct Record {
  uint64_t version = 0;
  RecordKind kind = RecordKind::founded;
  /// The member it is about, where it is about one.
  NodeId member;
  /// The system it is about, where it is about one.
  System system;
  /// Whether placement reads it: only such a record moves the placement version.
  bool placement_reads = false;
  contract::HlcStamp stamp;
  /// The hash of the record before it, and its own, as lower-case hex.
  std::string previous;
  std::string hash;
  /// The record as the chain keeps it.
  Bytes bytes;
};

/// The list at one version: read at once, at the version this node holds.
struct List {
  Founding founding;
  /// The version of its newest record. Nought: not founded.
  uint64_t version = 0;
  /// The version of the newest record that placement reads.
  uint64_t placement_version = 0;
  /// The members, in the list's order.
  std::vector<Member> members;
  std::vector<Retired> retired;
  Settings settings;
  std::vector<Hold> holds;

  /// The member with this id, or none.
  const Member* find(const NodeId& node) const noexcept {
    for (const Member& member : members)
      if (member.node == node) return &member;
    return nullptr;
  }

  /// Whether this incarnation of this node has been a member at every version from `from_version`
  /// to this list's own: it is in the list now under that incarnation, and has been since
  /// `from_version` or before. A member that was retired and joined again has a new incarnation,
  /// so a break shows.
  bool member_throughout(const NodeId& node, uint64_t incarnation, uint64_t from_version) const noexcept {
    const Member* member = find(node);
    return member != nullptr && member->incarnation == incarnation && member->incarnation_since <= from_version && from_version <= version;
  }
};

/// Advice only, beside the list: what this node knows of reaching one member now.
struct Reach {
  NodeId node;
  bool in_reach = false;
  /// Its current address, as last learnt.
  std::string address;
  /// When it was last heard, on this node's elapsed-time source, in milliseconds. Nought: never.
  uint64_t last_heard_ms = 0;
};

}  // namespace dannan::cluster
