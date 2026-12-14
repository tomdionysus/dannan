//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"

namespace dannan::membership {

// What a node does for the cluster, gossiped so every peer makes the same
// dialling decisions. Unknown bits are kept as they came.
inline constexpr uint32_t capability_inbound = 1U << 0;  // dialable at host:port
inline constexpr uint32_t capability_relay = 1U << 1;    // forwards circuits for others
inline constexpr uint32_t capabilities_default = capability_inbound;

// What a node knows of its own reachability (wire v1, section 5): public is
// dial-back confirmed; punchable kept the same external port for two
// different peers, so a brokered simultaneous open can work; relay_only is
// neither.
enum class PathClass : uint8_t { public_path = 0, punchable = 1, relay_only = 2 };
DANNAN_API const char* path_class_name(PathClass) noexcept;

// An address this node was seen at from outside: every handshake's
// observed address is one. Confirmed once a peer reached the node there.
struct DANNAN_API Candidate {
  std::string host;
  uint16_t port = 0;
  bool confirmed = false;
  uint64_t confirmed_unix_ms = 0;
  bool operator==(const Candidate&) const = default;
};

// The defaults of the bounds every decoder checks and every setter refuses past.
inline constexpr size_t max_candidates = 16;
inline constexpr size_t max_advert_key = 256;
// The adverts' keys and values summed (the advert defaults, 2026-12-14): their count is the
// wire's u16 alone, and no one value has a bound of its own.
inline constexpr size_t max_advert_bytes = 1024 * 1024;

// The bounds a node record is held to, its own by the setters and a peer's by every decoder
// (0.13.0, the audit: the node's to set, the same on every node of a cluster, as a node refuses a
// peer's record past its own). The counts are u16 on the wire.
struct DANNAN_API RecordLimits {
  size_t max_candidates = membership::max_candidates;
  size_t max_advert_key = membership::max_advert_key;
  size_t max_advert_bytes = membership::max_advert_bytes;
};

// A node as the roster gossips it and every handshake carries it (wire v1,
// section 3). The adverts are the hosted system's: a store puts its
// capacity, use and write floor there, and Dannan carries them without
// reading them, except where a caller names one (placement's capacity).
struct DANNAN_API NodeRecord {
  identity::NodeId id;
  std::string host;
  uint16_t port = 0;
  std::string failure_domain;
  uint64_t seen_unix_ms = 0;
  // The node's process (its durability epoch): a new one is a restart, not
  // a reconnect. Unordered: it says "the same process or not", never which
  // is newer.
  identity::NodeId incarnation;
  uint32_t capabilities = capabilities_default;
  PathClass path_class = PathClass::public_path;
  std::vector<Candidate> candidates;
  std::map<std::string, net::Bytes> adverts;

  // Peers never dial a node without it: it reaches them, and they answer
  // over the sessions it opened.
  bool inbound_capable() const noexcept { return (capabilities & capability_inbound) != 0; }
  bool relays() const noexcept { return (capabilities & capability_relay) != 0; }

  // The advert under `key`, or nothing.
  std::optional<std::span<const uint8_t>> advert(const std::string& key) const;
  // An advert holding a u64 (big-endian, eight bytes); nothing when absent
  // or of another width.
  std::optional<uint64_t> advert_u64(const std::string& key) const;

  bool operator==(const NodeRecord&) const = default;
};

// The eight bytes advert_u64 reads.
DANNAN_API net::Bytes u64_advert(uint64_t value);

// What pushing this node's record to its peers reached (Nodes::advertise with a deadline;
// the maintainer, 2026-11-16, for Lir): the peers that hold it as pushed, or a newer one of this
// node's, and those that did not answer so within the deadline, each with why.
struct DANNAN_API Pushed {
  std::vector<identity::NodeId> held;
  std::vector<std::pair<identity::NodeId, std::string>> missed;
  // Past their own bound (net::PeerBound; 0.13.0, item 8): not waited for and not failed. The push
  // still goes to them, and they hold it once it lands.
  std::vector<identity::NodeId> slow;
};

DANNAN_API void encode(net::Writer&, const NodeRecord&);
// Strings are bounded at 4096 bytes, candidates, adverts and their sizes by
// `limits`. Throws net::DecodeError, also for a path class out of range.
DANNAN_API NodeRecord decode(net::Reader&, const RecordLimits& limits = {});

}  // namespace dannan::membership
