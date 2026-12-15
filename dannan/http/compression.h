//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The content coding a request would have an answer in (RFC 9110 12.5.3; 0.16.0).

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "dannan/export.h"

namespace dannan::http {

/// The coding of `offered`, which is in the server's order of preference, that an Accept-Encoding field's value `accept` gives
/// the highest weight; among equals the earlier one. A field of several lines is given joined by commas.
/// "*" is every coding the field does not name, "x-gzip" is gzip, and the first mention of a coding is the one that counts.
/// None, for no coding: none of them is accepted, the field names "identity" with a higher weight than any, or it is empty or
/// not valid. Refusing "identity" too still gives none: 12.5.3 lets an answer be sent as it is.
DANNAN_API std::optional<std::string> choose_encoding(std::string_view accept, std::span<const std::string> offered);

}  // namespace dannan::http
