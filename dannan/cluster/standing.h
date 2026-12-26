//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: a node's standing in one set, as events tell it and answers
/// carry it.

#include <cstdint>
#include <string>
#include <vector>

#include "dannan/cluster/founding.h"

namespace dannan::cluster {

/// A set's loss mark: the number of its newest formation that opened with a reported loss.
struct LossMark {
  /// Nought and nought: none.
  uint64_t generation = 0;
  uint64_t formation = 0;
  /// What was lost, in words for an operator, and the seats lost.
  std::string cause;
  std::vector<NodeId> seats_lost;
  /// The formation was opened at a founding again for which no named node held a store of the set:
  /// what was lost is not known, and may be everything. A node that starts later and finds a name
  /// absent tells by this "never made" from "may have been lost".
  bool made_with_no_store = false;
  bool any() const noexcept { return generation != 0 || formation != 0; }
};

/// This node's standing in one set or space it is in. Told when each is gained and lost, and
/// carried on read answers (`ReadAnswer::standing`).
struct SetState {
  /// Latched: a formation that includes this seat has opened here and the node holds the set's
  /// state. Lost at a new incarnation. Until it holds, strict reads and decided operations of the
  /// set answer `arriving`; plain writes and local reads of a merged space never do.
  bool arrived = false;
  /// Now: behind no holder of the set that it reaches, however few those are. A node that reaches
  /// none is not behind: a cluster of one, or of two with one away, is level with all it can see.
  bool not_behind = false;
  /// Now: how many holders of the set this node reaches, itself not counted. Nought beside
  /// `not_behind` is a node level with nobody: there is no holder to pass a call on to, nor to be
  /// behind. A node whose stores are lost reads this to tell "a holder is in reach" from "alone".
  uint32_t holders_reached = 0;
  /// Now: not behind, and it and the holders it reaches are more than half the set (a set of one is
  /// caught up).
  bool caught_up = false;
  /// In touch with a deciding half of the set, arrived, and holding the fence's lease.
  bool may_decide = false;
  /// A new formation is due and not yet open.
  bool moving = false;
  LossMark loss;
  /// Which life of the space this standing is in: a space ended and made again under the same name
  /// counts one more. Nought: this node knows no such space.
  uint64_t space_count = 0;
};

}  // namespace dannan::cluster
