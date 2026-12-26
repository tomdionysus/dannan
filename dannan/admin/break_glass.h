//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/admin/administrators.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/membership/node_record.h"
#include "dannan/net/codec.h"

namespace dannan::admin {

/// One node on which settings of its own sign somebody in, beside the cluster's administrators.
struct DANNAN_API BreakGlass {
  /// The node.
  identity::NodeId node;
  /// The usernames its settings grant.
  std::vector<std::string> users;
  /// Who the tokens its settings grant sign in as.
  std::vector<std::string> tokens;
  /// How many more it grants than it named.
  uint64_t unnamed = 0;
  /// Whether it says so in a form this version cannot read; then it names none.
  bool unreadable = false;
  /// Field by field.
  bool operator==(const BreakGlass&) const = default;
};

/// The advert a node tells the cluster its break-glass by, one for each hosted system.
/// @param service the hosted system's name, as in admin::ApiOptions.
DANNAN_API std::string break_glass_advert(std::string_view service);

/// What that advert holds: for the host to set with Nodes::advertise() each time ClusterAdministrators says that something
/// changed. It names nothing secret, and as many of the settings as fit in an advert.
/// @param in_force who may sign in on this node (ClusterAdministrators::now()).
/// @return nothing when no setting grants anything: then withdraw it.
DANNAN_API std::optional<net::Bytes> break_glass_told(const InForce& in_force);

/// The nodes on which a setting signs somebody in, from the adverts of a roster.
///
/// A node that is cut off is shown as it was last heard of.
/// @param roster the nodes to look at: Nodes::roster().
/// @param service the hosted system's name.
/// @return in the roster's order.
DANNAN_API std::vector<BreakGlass> break_glass_in(const std::vector<membership::NodeRecord>& roster, std::string_view service);

}  // namespace dannan::admin
