//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/range.h"

#include <algorithm>
#include <boost/beast/core/string.hpp>
#include <limits>

namespace dannan::http {

namespace {

constexpr uint64_t furthest = std::numeric_limits<uint64_t>::max();

std::string_view trimmed(std::string_view text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string_view::npos) return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// A run of digits without its leading zeros; none if it is not one.
std::optional<std::string_view> digits(std::string_view text) {
  if (text.empty() || text.find_first_not_of("0123456789") != std::string_view::npos) return std::nullopt;
  text.remove_prefix(std::min(text.find_first_not_of('0'), text.size()));
  return text;
}

// Its value, or `furthest` for one too large, which is past any representation's end.
uint64_t value_of(std::string_view digits) {
  uint64_t value = 0;
  for (const char each : digits) {
    const auto digit = static_cast<uint64_t>(each - '0');
    if (value > (furthest - digit) / 10) return furthest;
    value = value * 10 + digit;
  }
  return value;
}

// Compared as written, so that two too large for 64 bits still compare.
bool below(std::string_view a, std::string_view b) { return a.size() != b.size() ? a.size() < b.size() : a < b; }

struct Asked {
  ByteRange range;
  size_t place;
};

std::vector<ByteRange> joined(std::vector<Asked> asked) {
  std::sort(asked.begin(), asked.end(), [](const Asked& a, const Asked& b) { return a.range.offset < b.range.offset; });
  std::vector<Asked> apart;
  for (const auto& each : asked) {
    // No sum here passes the representation's length.
    if (apart.empty() || each.range.offset > apart.back().range.offset + apart.back().range.length) {
      apart.push_back(each);
      continue;
    }
    auto& last = apart.back();
    last.range.length = std::max(last.range.offset + last.range.length, each.range.offset + each.range.length) - last.range.offset;
    last.place = std::min(last.place, each.place);
  }
  std::sort(apart.begin(), apart.end(), [](const Asked& a, const Asked& b) { return a.place < b.place; });
  std::vector<ByteRange> ranges;
  ranges.reserve(apart.size());
  for (const auto& each : apart) ranges.push_back(each.range);
  return ranges;
}

}  // namespace

std::optional<std::vector<ByteRange>> parse_ranges(std::string_view value, uint64_t length, size_t most) {
  const auto equals = value.find('=');
  if (equals == std::string_view::npos || !boost::beast::iequals(trimmed(value.substr(0, equals)), "bytes")) return std::nullopt;
  std::vector<Asked> asked;
  size_t count = 0;
  bool all_of_nothing = false;
  for (auto rest = value.substr(equals + 1);;) {
    const auto comma = rest.find(',');
    if (const auto item = trimmed(rest.substr(0, comma)); !item.empty()) {
      if (++count > most) return std::nullopt;
      const auto dash = item.find('-');
      if (dash == std::string_view::npos) return std::nullopt;
      const auto left = item.substr(0, dash);
      const auto right = item.substr(dash + 1);
      if (left.empty()) {
        const auto suffix = digits(right);
        if (!suffix) return std::nullopt;
        const auto size = std::min(value_of(*suffix), length);
        if (size > 0) asked.push_back({{length - size, size}, count});
        all_of_nothing = all_of_nothing || (length == 0 && !suffix->empty());
      } else {
        const auto first = digits(left);
        const auto last = digits(right);
        if (!first || (!last && !right.empty()) || (last && below(*last, *first))) return std::nullopt;
        const auto offset = value_of(*first);
        if (offset < length) asked.push_back({{offset, std::min(last ? value_of(*last) : furthest, length - 1) - offset + 1}, count});
      }
    }
    if (comma == std::string_view::npos) break;
    rest.remove_prefix(comma + 1);
  }
  // The last bytes of an empty representation can be given, but no Content-Range can say so.
  if (count == 0 || all_of_nothing) return std::nullopt;
  uint64_t left = length;
  for (const auto& each : asked) {
    if (each.range.length > left) return std::nullopt;
    left -= each.range.length;
  }
  return joined(std::move(asked));
}

}  // namespace dannan::http
