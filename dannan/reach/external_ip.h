//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <string>
#include <string_view>

namespace dannan::reach {

// The address in a lookup service's answer: an IPv4 literal, surrounding
// space trimmed. Throws std::runtime_error for anything else.
std::string external_ip_from_body(std::string_view body);

// This node's address as the internet sees it, from https://ipv4.icanhazip.com/
// over IPv4 (0.12.3: checkip.amazonaws.com before, which is RSA from end to end),
// the certificate verified against the system's roots and the host name, with
// no RSA in the handshake or the chain (identity::refuse_rsa). Throws with the
// reason. Waits on the network, within `timeout`. The name is kept for the ABI.
std::string checkip_external_ip(std::chrono::milliseconds timeout);

}  // namespace dannan::reach
