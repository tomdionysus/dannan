//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>

#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/cluster.h"
#include "dannan/contract/completion.h"

// The answers the found act and the join act have in common.
namespace dannan::cluster {

/// What a node with a founding answers: the founding, and how `self` came into its list. One the list
/// no longer shows founded nothing that it still has, and is said to have joined.
Found already_founded(const ChainView& view, const NodeId& self);
/// Nothing was changed, for `reason`.
contract::Outcome<Found> refused_found(Reason reason, std::string names, std::string message);
/// It was begun, and its end could not be learnt.
contract::Outcome<Found> not_known_found(std::string message);

}  // namespace dannan::cluster
