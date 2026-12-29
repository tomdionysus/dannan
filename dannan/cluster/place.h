//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Who holds a set: a pure function of the cluster's list and the space's settings.

#include <cstdint>

#include "dannan/cluster/cluster.h"
#include "dannan/cluster/list.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// The newest placement function this build has, and so the last it may place by (Settings::placement_function).
inline constexpr uint32_t newest_placement_function = 0;

/// The members of a set at the list's version: the same on every node that holds that version, whatever it has heard of who is in reach.
///
/// Placed on are the members that are not leaving, run the system and have every capability the space needs: of those, the ones that
/// hold heads for a space, and the ones that store objects where the query names no space (a domain's objects). A silent member is one
/// of them until it is retired. Each is chosen in proportion to its capacity, nought counting as one byte. A member that
/// joins changes a set only by entering it, and one that goes only by leaving it.
///
/// @param list the list at the version to place at: the caller has taken PlaceQuery::at_version into account.
/// @param settings the space's, as they are at that version.
/// @param settings_version the version of the `space_settings` record they are from; nought for those of the space's birth.
/// @return `version_refused` where the list's placement function is one this build lacks, `not_founded` for a list with no founding.
///   `not_arrived` is left empty: it is a node's own advice.
DANNAN_API Placed place(const List& list, const PlaceQuery& query, const SpaceSettings& settings, uint64_t settings_version);

}  // namespace dannan::cluster
