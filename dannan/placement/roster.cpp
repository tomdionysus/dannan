//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster.h"

// A stub: the tests come first.

namespace dannan::placement {

const RosterMember* Roster::find(const identity::NodeId&) const { return nullptr; }
std::vector<identity::NodeId> Roster::in_state(MemberState) const { return {}; }
net::Bytes encode(const Roster&) { return {}; }
Roster decode(std::span<const uint8_t>) { return {}; }
Roster founded(const std::vector<Joining>&) { return {}; }
std::optional<Roster> joined(const Roster&, const Joining&) { return std::nullopt; }
std::optional<Roster> with_state(const Roster&, const identity::NodeId&, MemberState) { return std::nullopt; }
std::optional<Roster> with_weight(const Roster&, const identity::NodeId&, uint64_t) { return std::nullopt; }
std::optional<Roster> with_domain(const Roster&, const identity::NodeId&, std::string) { return std::nullopt; }

}  // namespace dannan::placement
