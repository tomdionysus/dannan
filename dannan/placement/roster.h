//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The agreed roster's value (0.16.0, the placement paper, section 1): who the cluster's members are,
/// each with its state, weight and failure domain. Pure: what is agreed is the encoded value, kept in
/// one register of the `dannan.roster` space and changed only by compare-and-set, so every node
/// places from the same input. Adverts, liveness and the failure detector never feed it.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"

namespace dannan::placement {

/// The space the roster is kept in, and the advert a node publishes once it can serve and write it.
inline constexpr const char* roster_space = "dannan.roster";
/// The mark a node's record carries while it recovers the roster space's store, lost under its kept id, from its
/// peers: one byte, 1, cleared once it has recovered. Its roster_space advert stays set meanwhile, so its peers serve
/// it the space; a founding passes it over (RosterKeeper::Candidate::recovering).
inline constexpr const char* roster_recovering_advert = "dannan.roster.recovering";
/// The longest failure domain a roster entry carries, as a node record's advert value may be.
inline constexpr size_t max_roster_domain = 1024;
/// The most members a roster holds: a value of about 60 bytes each stays small data every node reads.
inline constexpr size_t max_roster_members = 65536;

/// Where a member stands.
enum class MemberState : uint8_t {
  /// Placed on.
  active = 1,
  /// Being emptied: placed on by nothing new, its slots moved off (section 2).
  retiring = 2,
  /// Gone: holds nothing. A retired node that joins again comes back at its next incarnation.
  retired = 3,
};

/// Where a member's weight came from (section 4): weights are relative, so a mix misleads, and the roster says
/// which each is.
enum class WeightSource : uint8_t {
  /// The operator's number: placement.weight, or a committed set_weight.
  operator_set = 1,
  /// The total size of the file system or byte budget the node's stores use.
  measured = 2,
  /// Neither: 1.
  fallback = 3,
};

/// One member as the roster has it.
struct DANNAN_API RosterMember {
  /// The node.
  identity::NodeId id;
  /// From 1; raised when a retired node joins again, so its old records are told apart.
  uint64_t incarnation = 1;
  /// Where it stands.
  MemberState state = MemberState::active;
  /// Its capacity weight (section 4); 0 holds nothing.
  uint64_t weight = 0;
  /// Its failure domain, as its node record says it; empty for none.
  std::string domain;
  /// The roster version at which `state` was set.
  uint64_t since = 0;
  /// Where `weight` came from.
  WeightSource weight_source = WeightSource::fallback;
  bool operator==(const RosterMember&) const = default;
};

/// The roster: a version raised by every change, and the members in id order, one entry each.
struct DANNAN_API Roster {
  /// 0 for the empty roster no founding has written; every change raises it by one.
  uint64_t version = 0;
  /// In id order, no id twice.
  std::vector<RosterMember> members;
  bool operator==(const Roster&) const = default;

  /// The member with `id`, or none.
  const RosterMember* find(const identity::NodeId& id) const;
  /// The members in `state`, in id order.
  std::vector<identity::NodeId> in_state(MemberState state) const;
};

/// The encoded value, as the register keeps it.
DANNAN_API net::Bytes encode(const Roster& roster);
/// The value the register holds.
/// @throws net::DecodeError for anything not encode()'s: a wrong mark or format, a state unknown, ids out
///   of order or twice, an incarnation of 0, a since past the version, a domain or count past its bound,
///   or bytes left over.
DANNAN_API Roster decode(std::span<const uint8_t> bytes);

/// A member as it joins: its weight and domain, proposed by itself (section 4).
struct DANNAN_API Joining {
  /// The node.
  identity::NodeId id;
  /// Its proposed weight.
  uint64_t weight = 0;
  /// Its failure domain.
  std::string domain;
  /// Where its weight came from.
  WeightSource weight_source = WeightSource::fallback;
};

/// What a node proposes for itself (section 4), published as its `roster_space` advert's value once it can serve
/// and write the roster, so whoever founds the roster writes every member's own proposal.
struct DANNAN_API Proposal {
  /// Its weight.
  uint64_t weight = 1;
  /// Where the weight came from.
  WeightSource weight_source = WeightSource::fallback;
  /// Its failure domain: NodeRecord::failure_domain, else its host (4a).
  std::string domain;
  bool operator==(const Proposal&) const = default;
};

/// The advert's value.
DANNAN_API net::Bytes encode(const Proposal& proposal);
/// A node's advert value as a proposal.
/// @throws net::DecodeError for anything not encode()'s: a wrong mark or format, a source unknown, a domain past its
///   bound, or bytes left over.
DANNAN_API Proposal decode_proposal(std::span<const uint8_t> bytes);

/// The first roster, version 1: every one of `members` active at incarnation 1.
/// @throws std::invalid_argument for none, an id twice, a domain past its bound, or more than
///   max_roster_members.
DANNAN_API Roster founded(const std::vector<Joining>& members);
/// `roster` with `member` joined, at the next version: a node not in it is added active at incarnation 1; a
/// retired one comes back active at its next incarnation, with the weight and domain it proposes now. None
/// when it is a member active or retiring: a join changes nothing of a member.
/// @throws std::invalid_argument for a domain past its bound, or a roster already at max_roster_members.
DANNAN_API std::optional<Roster> joined(const Roster& roster, const Joining& member);
/// `roster` with `id` moved to `state`, at the next version, `since` set to it. None when it is not a
/// member or is in `state` already. A retired member moves only by joining again.
DANNAN_API std::optional<Roster> with_state(const Roster& roster, const identity::NodeId& id, MemberState state);
/// `roster` with `id`'s weight set from `source`, at the next version. None when it is not a member, is retired, or
/// has that weight from that source.
DANNAN_API std::optional<Roster> with_weight(const Roster& roster, const identity::NodeId& id, uint64_t weight,
                                             WeightSource source = WeightSource::operator_set);
/// `roster` with `id`'s failure domain set, at the next version. None when it is not a member, is
/// retired, or is in that domain.
/// @throws std::invalid_argument for a domain past its bound.
DANNAN_API std::optional<Roster> with_domain(const Roster& roster, const identity::NodeId& id, std::string domain);

/// The register the roster is kept in.
inline constexpr const char* roster_name = "roster";
/// The register that holds the highest served-spaces sequence `node` has acknowledged (identity/served_spaces.h).
DANNAN_API std::vector<uint8_t> served_name(const identity::NodeId& node);
/// Where every name of the roster space lives: slot 0, whatever the table, so the roster and every node's served
/// register move together onto the roster's set. Every node's facade over the space must be given it.
DANNAN_API uint32_t roster_slot(std::span<const uint8_t> name, uint32_t count);
/// The set the roster space is served by (section 1, full replication): every member not retired whose weight is
/// over 0, in id order, when at most `max` are; past it the `max` heaviest, ties by a hash of the id. Integers
/// only, so every node computes the same set. Empty when no member qualifies.
DANNAN_API std::vector<identity::NodeId> roster_set(const Roster& roster, size_t max = 64);

}  // namespace dannan::placement
