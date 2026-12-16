//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The content coding a request would have an answer in (RFC 9110 12.5.3; 0.16.0), and which answers are compressed.

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

#include "dannan/export.h"

namespace dannan::http {

/// Which answers are sent as gzip to a client that accepts it. Off until a type is named.
///
/// @warning An answer that holds a secret (a token, another's data) beside anything the client sent must not be compressed
/// over TLS: its length tells an onlooker how much of the secret a guess has right (the BREACH attack). Only the caller knows
/// which answers have both, so name the types of a route that has no such answer, and leave the rest as they are.
struct DANNAN_API Compression {
  /// The media types compressed, without parameters and whatever their case: "text/html" is "text/html; charset=utf-8" too.
  /// Empty: nothing is compressed.
  std::set<std::string> types;
  /// A body of fewer bytes is sent as it is.
  uint64_t least = 1024;
  /// And so is one of more, as the gzip form is made and held whole before the answer begins.
  uint64_t most = 1024 * 1024;
  /// zlib's level, 0 (stored) to 9 (smallest).
  int level = 6;
};

/// The coding of `offered`, which is in the server's order of preference, that an Accept-Encoding field's value `accept` gives
/// the highest weight; among equals the earlier one. A field of several lines is given joined by commas.
/// "*" is every coding the field does not name, "x-gzip" is gzip, and the first mention of a coding is the one that counts.
/// None, for no coding: none of them is accepted, the field names "identity" with a higher weight than any, or it is empty or
/// not valid. Refusing "identity" too still gives none: 12.5.3 lets an answer be sent as it is.
DANNAN_API std::optional<std::string> choose_encoding(std::string_view accept, std::span<const std::string> offered);

}  // namespace dannan::http
