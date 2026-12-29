//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/place.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <string>
#include <vector>

#include "dannan/identity/crypto.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {
namespace {

// A GCC and clang extension, which -Wpedantic would otherwise refuse.
__extension__ typedef unsigned __int128 u128;

constexpr int fraction_bits = 56;

// -log2((hash + 1) / 2^64) in whole numbers of 2^-56. Whole numbers throughout: every node must have the same answer, and a
// logarithm in floating point is not the same on every processor.
uint64_t distance_of(uint64_t hash) {
  if (hash == std::numeric_limits<uint64_t>::max()) return 0;
  const uint64_t x = hash + 1;
  const int zeros = std::countl_zero(x);
  // x scaled into [1, 2), with 63 bits after the point; squaring it brings out its logarithm a bit at a time.
  uint64_t scaled = x << zeros;
  uint64_t logarithm = static_cast<uint64_t>(63 - zeros);
  for (int bit = 0; bit < fraction_bits; ++bit) {
    const u128 square = (static_cast<u128>(scaled) * scaled) >> 63;
    const bool two_or_more = (square >> 64) != 0;
    scaled = static_cast<uint64_t>(two_or_more ? square >> 1 : square);
    logarithm = (logarithm << 1) | (two_or_more ? 1U : 0U);
  }
  return (uint64_t{64} << fraction_bits) - logarithm;
}

// What the set is hashed under. Spaces of one shared name are one here, slot by slot.
Bytes key_of(const PlaceQuery& query) {
  net::Writer out;
  out.string("dannan.place.0");
  out.string(query.system);
  out.u8(query.shared_name.empty() ? 0 : 1);
  if (query.shared_name.empty()) {
    out.string(query.space.domain);
    out.string(query.space.name);
    out.u64(query.space_count);
  } else {
    out.string(query.shared_name);
  }
  out.u32(query.slot);
  return out.take();
}

struct Candidate {
  // Its place in the list.
  size_t at = 0;
  NodeId node;
  uint64_t distance = 0;
  uint64_t weight = 1;
};

// The lowest distance for its weight comes first.
bool before(const Candidate& a, const Candidate& b) {
  const u128 left = static_cast<u128>(a.distance) * b.weight;
  const u128 right = static_cast<u128>(b.distance) * a.weight;
  return left != right ? left < right : a.node < b.node;
}

uint64_t distance_from(const Bytes& key, const NodeId& node) {
  Bytes said = key;
  said.insert(said.end(), node.bytes.begin(), node.bytes.end());
  const identity::Hash256 hash = identity::sha256(said);
  uint64_t head = 0;
  for (size_t i = 0; i < sizeof(head); ++i) head = (head << 8) | hash.bytes[i];
  return distance_of(head);
}

}  // namespace

Placed place(const List& list, const PlaceQuery& query, const SpaceSettings& settings, uint64_t settings_version) {
  Placed placed;
  if (list.version == 0) {
    placed.refusal.reason = Reason::not_founded;
    return placed;
  }
  if (list.settings.placement_function > newest_placement_function) {
    placed.refusal.reason = Reason::version_refused;
    return placed;
  }
  placed.generation = list.founding.generation;
  placed.formation = std::max(list.placement_version, settings_version);

  const Bytes key = key_of(query);
  const bool objects = query.space.name.empty();
  std::vector<Candidate> candidates;
  for (size_t at = 0; at < list.members.size(); ++at) {
    const Member& member = list.members[at];
    if (member.leaving) continue;
    const auto fields = std::ranges::find(member.systems, query.system, &SystemFields::system);
    if (fields == member.systems.end() || !(objects ? fields->stores_objects : fields->holds_heads)) continue;
    const bool able = std::ranges::all_of(settings.capabilities_needed, [&fields](const std::string& needed) {
      return std::ranges::find(fields->capabilities, needed) != fields->capabilities.end();
    });
    if (!able) {
      placed.lacking_capability.push_back(member.node);
      continue;
    }
    candidates.push_back({.at = at, .node = member.node, .distance = distance_from(key, member.node), .weight = std::max<uint64_t>(fields->capacity, 1)});
  }

  if (settings.replicas != 0 && settings.replicas < candidates.size()) {
    std::ranges::sort(candidates, before);
    candidates.resize(settings.replicas);
    std::ranges::sort(candidates, {}, &Candidate::at);
  }
  for (const Candidate& chosen : candidates) placed.members.push_back(chosen.node);
  return placed;
}

}  // namespace dannan::cluster
