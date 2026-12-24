//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster_driver.h"

namespace dannan::placement {

struct RosterDriver::Shared {
  RosterDriverPorts ports;
};

RosterDriver::RosterDriver(RosterDriverPorts ports) : _shared(std::make_shared<Shared>()) { _shared->ports = std::move(ports); }

RosterDriver::~RosterDriver() = default;

void RosterDriver::start() {}

RosterDriver::Standing RosterDriver::standing() const { return {"idle", {}}; }

}  // namespace dannan::placement
