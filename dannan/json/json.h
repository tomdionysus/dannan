//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// JSON for every project in the stack, through Boost.JSON (TODO/2026-11-20-stack-plan.md, item
// 24; the maintainer, 2026-11-20 and 2026-11-22). Boost.JSON's compiled part is carried once, in
// libdannan (json.cpp): a project includes this header, uses Boost.JSON's own types, and links
// dannan::dannan, never Boost.JSON's library of its own, which would carry it twice.
//
// A value keeps int64 and uint64 apart (kind::int64, kind::uint64): a count above INT64_MAX
// stays a uint64 through a round trip, and a negative stays an int64.

#include <boost/json.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/export.h"

namespace dannan::json {

using boost::json::array;
using boost::json::kind;
using boost::json::object;
using boost::json::string;
using boost::json::value;

// A value's compact text, as bytes (no whitespace, keys in the object's order). Waits on
// nothing; thread-safe for distinct values.
DANNAN_API std::vector<uint8_t> to_bytes(const value& from);

// One JSON text, all of `text`: the value, or nothing with `why` set to where and what was
// wrong. Never throws for bad input. Waits on nothing; thread-safe.
DANNAN_API std::optional<value> parse(std::span<const uint8_t> text, std::string* why = nullptr);
DANNAN_API std::optional<value> parse(std::string_view text, std::string* why = nullptr);

// How a parse goes (0.16.0). An integer outside int64 and uint64 is a double by default, as
// Boost.JSON makes it, and loses digits; a reader that must not lose them refuses it, and `why`
// says at which byte it began. Exact integers of any size wait for a value of Dannan's own (0.17.0).
// Nesting deeper than `max_depth` is refused, and `why` says so. The default is Boost.JSON's 32, which
// the parse without options keeps too. A value's depth is the stack its destruction takes, so a
// reader that raises it bounds what it will hold.
struct ParseOptions {
  bool refuse_wide_integers = false;
  std::size_t max_depth = 32;
};
DANNAN_API std::optional<value> parse(std::span<const uint8_t> text, const ParseOptions& options, std::string* why = nullptr);
DANNAN_API std::optional<value> parse(std::string_view text, const ParseOptions& options, std::string* why = nullptr);

}  // namespace dannan::json
