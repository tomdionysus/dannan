//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The PROXY protocol, version 2 (HAProxy's proxy-protocol.txt, section 2.2): the binary header a
// TCP-mode proxy sends first, naming the client it carries (0.13.0, for Ilmarinen behind HAProxy).

#include <array>
#include <boost/asio/ip/tcp.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>

#include "dannan/export.h"

namespace dannan::listen {

// The fixed part of a version 2 header: the signature, the version and command, the family and
// protocol, and the length of what follows.
inline constexpr size_t proxy_v2_fixed = 16;
// The most a header's variable part may be: its length field's range.
inline constexpr size_t proxy_v2_most = 65535;

// A header that is not version 2, or is malformed.
class DANNAN_API ProxyError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// How many bytes follow the fixed part.
// @throws ProxyError for a signature, version or command that is not version 2's.
DANNAN_API size_t proxy_v2_length(std::span<const uint8_t, proxy_v2_fixed> fixed);

// What a header says: the client's address for a PROXY command over TCP on IPv4 or IPv6; nothing
// for LOCAL (the proxy's own connection, a health check) or for a family or protocol it does not
// carry, when the connection's own peer stands.
// @throws ProxyError for a header whose address block is shorter than its family needs.
DANNAN_API std::optional<boost::asio::ip::tcp::endpoint> proxy_v2_source(std::span<const uint8_t, proxy_v2_fixed> fixed, std::span<const uint8_t> rest);

}  // namespace dannan::listen
