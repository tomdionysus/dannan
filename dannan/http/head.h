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
#include <map>
#include <optional>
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
// Whether the Accept of `head` names one of the media types `wanted`, whole and never by a range, with a weight above 0. A
// parameter of the wanted type must be there too, a profile as one of those listed.
bool accept_names(const Headers& head, const std::vector<std::string>& wanted);

// The names between the slashes of a site's base, "/" or "/name/name/" of unreserved characters, none "." or "..". Throws
// std::invalid_argument for what is not one.
std::vector<std::string> base_segments(const std::string& base);
// A name sent with the "~" escape, read: "~", "~." and "~..", with any number more of "~" before them, lose one; any other is itself.
std::string undotted(std::string_view name);

// The path and query of a request target, split and decoded strictly: the path's segments (each
// decoded), the decoded path, and the query; for one in absolute form (RFC 9112 3.2.2, http or
// https in any case, no userinfo), its authority too, and a path of "/" where it has none. Throws
// std::invalid_argument for a malformed escape or a target in neither form.
struct Target {
  std::vector<std::string> segments;
  std::string path;
  std::multimap<std::string, std::string> query;
  std::optional<std::string> authority;
};
Target parse_target(std::string_view target);
// Whether `host` is a valid Host value, uri-host [ ":" port ] (RFC 9110 7.2, RFC 3986 3.2.2): an
// IP literal in brackets, or a name of unreserved, sub-delims and percent-escapes; empty is valid.
bool valid_host(std::string_view host);
// The client a request names when its peer is trusted, or the peer.
boost::asio::ip::address forwarded_client(const Request& head, const boost::asio::ip::address& peer, const std::vector<listen::Prefix>& trusted);
// The scheme the same way, or `own`.
std::string forwarded_scheme(const Request& head, const boost::asio::ip::address& peer, const std::vector<listen::Prefix>& trusted, std::string own);

}  // namespace dannan::http::detail
