//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/listen/proxy.h"

#include <algorithm>

namespace dannan::listen {
namespace {

constexpr std::array<uint8_t, 12> signature{0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A, 0x51, 0x55, 0x49, 0x54, 0x0A};

uint16_t u16(std::span<const uint8_t> bytes, size_t at) { return static_cast<uint16_t>((bytes[at] << 8) | bytes[at + 1]); }

}  // namespace

size_t proxy_v2_length(std::span<const uint8_t, proxy_v2_fixed> fixed) {
  if (!std::equal(signature.begin(), signature.end(), fixed.begin())) throw ProxyError("not a PROXY protocol version 2 header");
  if ((fixed[12] >> 4) != 2) throw ProxyError("a PROXY header of another version");
  const auto command = fixed[12] & 0x0F;
  if (command > 1) throw ProxyError("a PROXY header with an unknown command");
  return u16(fixed, 14);
}

std::optional<boost::asio::ip::tcp::endpoint> proxy_v2_source(std::span<const uint8_t, proxy_v2_fixed> fixed, std::span<const uint8_t> rest) {
  if (rest.size() != proxy_v2_length(fixed)) throw ProxyError("a PROXY header's length is not what it says");
  // LOCAL: the proxy speaking for itself.
  if ((fixed[12] & 0x0F) == 0) return std::nullopt;
  const auto family = fixed[13] >> 4;
  const auto protocol = fixed[13] & 0x0F;
  // Only a stream (TCP) carries a client this listener can name; UNSPEC and UDP leave the peer.
  if (protocol != 1) return std::nullopt;
  if (family == 1) {
    if (rest.size() < 12) throw ProxyError("a PROXY header's IPv4 block is short");
    boost::asio::ip::address_v4::bytes_type address;
    std::copy_n(rest.begin(), 4, address.begin());
    return boost::asio::ip::tcp::endpoint(boost::asio::ip::address_v4(address), u16(rest, 8));
  }
  if (family == 2) {
    if (rest.size() < 36) throw ProxyError("a PROXY header's IPv6 block is short");
    boost::asio::ip::address_v6::bytes_type address;
    std::copy_n(rest.begin(), 16, address.begin());
    return boost::asio::ip::tcp::endpoint(boost::asio::ip::address_v6(address), u16(rest, 32));
  }
  return std::nullopt;
}

}  // namespace dannan::listen
