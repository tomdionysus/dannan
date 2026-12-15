//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Internal to the HTTP server and client: reading a message's head. Not installed, and not exported
// from the library, so the tests compile head.cpp themselves.

#include <boost/asio/ip/address.hpp>
#include <chrono>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/http/server.h"
#include "dannan/listen/limits.h"

namespace dannan::http::detail {

// In lower case, ASCII alone.
std::string lowered(std::string_view text);
// Without the spaces and tabs at its ends.
std::string_view trimmed(std::string_view text);
// The pieces between each `on`, empty ones included.
std::vector<std::string_view> split(std::string_view text, char on);

// The items of a comma-separated list, trimmed; an empty one stays.
std::vector<std::string> list_items(std::string_view list);
// The items of a list field, over every line of it.
std::vector<std::string> field_values(const Headers& headers, std::string_view name);
// Whether `values` has `name`, whatever the case of either.
bool names(const std::vector<std::string>& values, std::string_view name);

// A time as a field gives it, to the second: "Sun, 06 Nov 1994 08:49:37 GMT" (RFC 9110 5.6.7).
std::string imf_fixdate(std::chrono::system_clock::time_point at);

// The path and query of a request target, split and decoded strictly: the path's segments (each
// decoded), the decoded path, and the query. Throws std::invalid_argument for a malformed escape or
// a target that is not origin-form.
struct Target {
  std::vector<std::string> segments;
  std::string path;
  std::multimap<std::string, std::string> query;
};
Target parse_target(std::string_view target);
// The client a request names when its peer is trusted, or the peer.
boost::asio::ip::address forwarded_client(const Request& head, const boost::asio::ip::address& peer, const std::vector<listen::Prefix>& trusted);
// The scheme the same way, or `own`.
std::string forwarded_scheme(const Request& head, const boost::asio::ip::address& peer, const std::vector<listen::Prefix>& trusted, std::string own);

}  // namespace dannan::http::detail
