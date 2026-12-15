//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The byte ranges a request asks for (RFC 9110 14.1 and 14.2; 0.16.0). Exchange::serve answers them by itself.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "dannan/export.h"

namespace dannan::http {

/// Some of a representation's bytes: at least one, all of them inside it.
struct DANNAN_API ByteRange {
  /// The first byte's place.
  uint64_t offset = 0;
  /// How many there are.
  uint64_t length = 0;
  /// The same bytes.
  bool operator==(const ByteRange&) const = default;
};

/// What a Range field's value asks of a representation of `length` bytes. Ranges that overlap or touch are joined, in the place
/// of the first of them, and the rest keep the order asked, so the lengths never add up to more than `length`.
/// None: the field is to be ignored and the answer is whole, as for another unit than bytes, bad syntax, more than `most`
/// ranges, or ranges that as asked come to more than `length` bytes. Empty: no range asked for can be satisfied, which is a 416.
DANNAN_API std::optional<std::vector<ByteRange>> parse_ranges(std::string_view value, uint64_t length, size_t most);

}  // namespace dannan::http
