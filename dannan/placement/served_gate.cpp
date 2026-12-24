//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/served_gate.h"

namespace dannan::placement {

struct ServedGate::Shared {};

ServedGate::ServedGate(ServedGatePorts ports) { (void)ports; }

ServedGate::~ServedGate() = default;

std::shared_ptr<agree::AcceptorStore> ServedGate::wrap(const std::string& space, std::shared_ptr<agree::AcceptorStore> store) {
  (void)space;
  return store;
}

void ServedGate::start() {}

bool ServedGate::fresh(const std::string& space) const {
  (void)space;
  return false;
}

std::vector<ServedGate::Refused> ServedGate::refused() const { return {}; }

}  // namespace dannan::placement
