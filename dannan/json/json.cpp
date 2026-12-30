//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Boost.JSON's compiled part, once for the whole stack: every project links it from here, so what it
// declares BOOST_JSON_DECL is exported, as its own shared library would.
#define BOOST_JSON_SOURCE
#define BOOST_JSON_DYN_LINK

#include "dannan/json/json.h"

#include <boost/json/src.hpp>

namespace dannan::json {

std::vector<uint8_t> to_bytes(const value& from) {
  const auto text = boost::json::serialize(from);
  return {text.begin(), text.end()};
}

std::optional<value> parse(std::string_view text, std::string* why) {
  boost::system::error_code error;
  auto out = boost::json::parse(text, error);
  if (error) {
    if (why) *why = error.message();
    return std::nullopt;
  }
  return out;
}

std::optional<value> parse(std::span<const uint8_t> text, std::string* why) {
  return parse(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), why);
}

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

// The byte at which the first integer outside int64 and uint64 begins, in text already parsed as
// JSON, so its grammar holds: no leading zeros, and a number with a fraction or an exponent is a
// double by its own spelling. Digits are compared as text, so nothing here can overflow.
std::optional<size_t> first_wide_integer(std::string_view text) {
  constexpr std::string_view most = "18446744073709551615";  // UINT64_MAX
  constexpr std::string_view least = "9223372036854775808";  // -INT64_MIN
  size_t at = 0;
  while (at < text.size()) {
    const char c = text[at];
    if (c == '"') {
      for (++at; text[at] != '"'; ++at)
        if (text[at] == '\\') ++at;
      ++at;
      continue;
    }
    if (c != '-' && !digit(c)) {
      ++at;
      continue;
    }
    const size_t begins = at;
    const bool negative = c == '-';
    if (negative) ++at;
    const size_t digits_from = at;
    while (at < text.size() && digit(text[at])) ++at;
    const auto digits = text.substr(digits_from, at - digits_from);
    if (at < text.size() && (text[at] == '.' || text[at] == 'e' || text[at] == 'E')) {
      while (at < text.size() && (digit(text[at]) || text[at] == '.' || text[at] == 'e' || text[at] == 'E' || text[at] == '+' || text[at] == '-')) ++at;
      continue;
    }
    const auto bound = negative ? least : most;
    if (digits.size() > bound.size() || (digits.size() == bound.size() && digits > bound)) return begins;
  }
  return std::nullopt;
}

}  // namespace

std::optional<value> parse(std::string_view text, const ParseOptions& options, std::string* why) {
  boost::json::parse_options boost_options;
  boost_options.max_depth = options.max_depth;
  boost::system::error_code error;
  std::optional<value> out = boost::json::parse(text, error, {}, boost_options);
  if (error) {
    if (why) *why = error == boost::json::error::too_deep ? "nesting deeper than " + std::to_string(options.max_depth) : error.message();
    return std::nullopt;
  }
  if (!options.refuse_wide_integers) return out;
  if (const auto at = first_wide_integer(text)) {
    if (why) *why = "an integer outside 64 bits at byte " + std::to_string(*at);
    return std::nullopt;
  }
  return out;
}

std::optional<value> parse(std::span<const uint8_t> text, const ParseOptions& options, std::string* why) {
  return parse(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), options, why);
}

}  // namespace dannan::json
