//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace dannan::reach {

// Which address family a lookup uses and takes.
enum class AddressFamily : uint8_t { any, v4, v6 };

// The address in a lookup service's answer: an address literal of `family`,
// surrounding space trimmed. Throws std::runtime_error for anything else.
std::string external_ip_from_body(std::string_view body, AddressFamily family = AddressFamily::any);

// This node's address as the internet sees it, from https://icanhazip.com/ over
// `family` (either, by default: whichever connects first; ipv4. or ipv6.icanhazip.com
// for one), the certificate verified against the system's roots and the host name,
// with no RSA in the handshake or the chain (identity::refuse_rsa; 0.12.3:
// checkip.amazonaws.com before, which is RSA from end to end). Throws with the
// reason. Waits on the network, within `timeout`.
// @param host another service answering GET / with the address alone (0.13.0, the audit: the
//   caller's); empty: icanhazip.com as above. Its certificate is held to the same rules.
std::string checkip_external_ip(std::chrono::milliseconds timeout, AddressFamily family = AddressFamily::any, const std::string& host = {});

}  // namespace dannan::reach
