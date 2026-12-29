//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The fence: this node's lease on the list, held for its own seat (the design's 4.6). It ends within
/// the fence time of any record that ends the seat, whether or not the node has heard of it.

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"

namespace dannan::cluster {

using identity::NodeId;

/// The acknowledgements this node's seat has, version by version, and the lease they give. Every
/// point is on one clock, which counts the time the machine was suspended. Not thread-safe.
class DANNAN_API Fence {
 public:
  /// The list at one version, where it shows this node's seat.
  struct Seat {
    uint64_t version = 0;
    uint64_t incarnation = 0;
    /// The members in the list's order.
    std::vector<NodeId> voters;
    /// F, at this version.
    std::chrono::milliseconds fence{0};
  };

  explicit Fence(const NodeId& self) : _self(self) {}

  /// The newest list now shows the seat so. What was acknowledged to another incarnation is forgotten.
  /// `voted`: this node voted out of the version before it started, at a time not known.
  void seated(Seat seat, bool voted, contract::TimePoint now);
  /// The newest version is one whose list cannot be read: nothing new is acknowledged under it.
  void superseded(contract::TimePoint now);
  /// The newest list does not show the seat: there is no lease.
  void unseated() { _held.clear(); }
  /// This node votes out of `version`: from here on it acknowledges that version as of `at` only.
  void voted_out(uint64_t version, contract::TimePoint at);
  /// Whether this node acknowledges anything to itself.
  void set_may_vote(bool may_vote) { _may_vote = may_vote; }
  /// `by` acknowledged `version` to the seat under `incarnation`, in answer to a question sent at `sent`.
  void acknowledged(const NodeId& by, uint64_t version, uint64_t incarnation, contract::TimePoint sent);

  /// Until when the lease is held, with nothing more heard; none where it is not held at `now`.
  std::optional<contract::TimePoint> until(contract::TimePoint now) const;

 private:
  struct Held {
    Seat seat;
    std::map<NodeId, contract::TimePoint> acknowledged;
    // This node's own acknowledgement: as of now while `counts` is set, and then as of `last`, if ever.
    bool counts = true;
    std::optional<contract::TimePoint> last;
    // When a newer version was learnt.
    std::optional<contract::TimePoint> superseded_at;
  };
  static void end_own(Held& held, contract::TimePoint at);

  NodeId _self;
  bool _may_vote = true;
  std::map<uint64_t, Held> _held;
};

}  // namespace dannan::cluster
