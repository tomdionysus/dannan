//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// How long each peer is waited for, beside a call's one deadline (0.13.0, item 8: slow peers).

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

#include "dannan/export.h"

namespace dannan::net {

/// How long each peer is waited for, beside the call's deadline (0.13.0, Lir's L2;
/// TODO/2026-12-01-slow-peers.md). A peer past its bound is slow: not waited for and never counted
/// as failed. What was sent to it is one send that goes on after the caller is answered, until it
/// lands or the call's deadline passes; it is not sent again, and an answer after the bound is not
/// reported. For an advert, a send lost that way still reaches the peer: each heartbeat it reads
/// this node's roster, which carries this node's record as it is now.
struct DANNAN_API PeerBound {
  /// The least a peer is waited for.
  std::chrono::milliseconds per_peer{0};
  /// A peer with a measured round trip is waited for at least this many of them, so a far peer is
  /// not called slow for its distance; an unmeasured one gets per_peer alone. 0 means per_peer
  /// alone for every peer.
  uint32_t latency_multiple = 4;

  /// One peer's bound, given its measured round trip, never past the call's deadline.
  std::chrono::milliseconds for_peer(std::optional<std::chrono::milliseconds> latency, std::chrono::milliseconds deadline) const noexcept {
    auto bound = per_peer;
    if (latency) bound = std::max(bound, *latency * static_cast<int64_t>(latency_multiple));
    return std::min(bound, deadline);
  }
};

}  // namespace dannan::net
