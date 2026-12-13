//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "dannan/crypto/relaxation.h"
#include "dannan/export.h"
#include "dannan/listen/connector.h"
#include "dannan/status/log.h"

namespace dannan::reach {

// Which address family a lookup uses and takes.
enum class AddressFamily : uint8_t { any, v4, v6 };

// The address in a lookup service's answer: an address literal of `family`,
// surrounding space trimmed. Throws std::runtime_error for anything else.
DANNAN_API std::string external_ip_from_body(std::string_view body, AddressFamily family = AddressFamily::any);

// The Relaxation the built-in lookup's service is taken under: a WebPKI chain is classical
// (icanhazip.com's is ECDSA), so each lookup that verifies one WARNs, and the setting
// cluster.tls.relaxations.reach.external_ip.refuse refuses it (0.15.0; the maintainer, 2026-12-06).
inline constexpr const char* external_ip_relaxation = "reach.external_ip";

/// What the root hands the built-in lookup's TLS (0.15.0): the Suite's groups, offered alone, the
/// Relaxation for the service's classical certificate, WARNed through `logger`, and the CAs its
/// chain is checked against (the system's: listen::ClientTrust(environment)). With no trust the
/// lookup is refused before it connects.
struct DANNAN_API LookupTls {
  std::string groups;                                ///< Key exchange groups, as TlsTuning::groups.
  status::ScopedLogger logger;                       ///< Where the WARN goes.
  crypto::Relaxation peer;                           ///< The Relaxation the service's certificate is taken under.
  std::shared_ptr<const listen::ClientTrust> trust;  ///< The CAs its chain is checked against; null: the lookup is refused.
};

// This node's address as the internet sees it, from https://icanhazip.com/ over
// `family` (either, by default: whichever connects first; ipv4. or ipv6.icanhazip.com
// for one), the certificate verified against `tls.trust` and the host name,
// with no RSA in the handshake or the chain (identity::refuse_rsa; 0.12.3:
// checkip.amazonaws.com before, which is RSA from end to end). Throws with the
// reason. Waits on the network, within `timeout`. A group negotiated without ML-KEM, or a
// classical certificate that `tls.peer` refuses or whose WARN cannot be written, fails the lookup.
// @param host another service answering GET / with the address alone (0.13.0, the audit: the
//   caller's); empty: icanhazip.com as above. Its certificate is held to the same rules.
DANNAN_API std::string checkip_external_ip(std::chrono::milliseconds timeout, AddressFamily family, const std::string& host, const LookupTls& tls);

}  // namespace dannan::reach
