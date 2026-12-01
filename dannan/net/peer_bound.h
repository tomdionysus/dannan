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

namespace dannan::net {

/// How long each peer is waited for, beside the call's deadline (0.13.0, Lir's L2;
/// TODO/2026-12-01-slow-peers.md). A peer past its bound is slow: not waited for, never counted as
/// failed, and what was sent to it still goes and still counts when it lands.
struct PeerBound {
  /// The least a peer is waited for.
  std::chrono::milliseconds per_peer{0};
  /// A peer with a measured round trip is waited for at least this many of them, so a far peer is
  /// not called slow for its distance; an unmeasured one gets per_peer alone.
  uint32_t latency_multiple = 4;

  /// One peer's bound, given its measured round trip, never past the call's deadline.
  std::chrono::milliseconds for_peer(std::optional<std::chrono::milliseconds> latency, std::chrono::milliseconds deadline) const noexcept {
    auto bound = per_peer;
    if (latency) bound = std::max(bound, *latency * static_cast<int64_t>(latency_multiple));
    return std::min(bound, deadline);
  }
};

}  // namespace dannan::net
