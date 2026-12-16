//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/compression.h"

#include <algorithm>
#include <map>

#include "dannan/http/head.h"

namespace dannan::http {
namespace {

bool token(std::string_view text) {
  constexpr std::string_view marks = "!#$%&'*+-.^_`|~";
  return !text.empty() && std::all_of(text.begin(), text.end(), [&](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || marks.find(c) != std::string_view::npos;
  });
}

// A weight in thousandths (RFC 9110 12.4.2): 0 to 1 with at most three places.
std::optional<int> thousandths(std::string_view text) {
  if (text.empty() || text.size() > 5 || (text[0] != '0' && text[0] != '1')) return std::nullopt;
  if (text.size() > 1 && text[1] != '.') return std::nullopt;
  int value = text[0] - '0';
  for (size_t i = 2; i < 5; ++i) {
    const char digit = i < text.size() ? text[i] : '0';
    if (digit < '0' || digit > '9') return std::nullopt;
    value = value * 10 + (digit - '0');
  }
  if (value > 1000) return std::nullopt;
  return value;
}

std::string coding_name(std::string_view text) {
  auto name = detail::lowered(text);
  return name == "x-gzip" ? "gzip" : name;
}

// Each coding named and its weight; none for a field that is not valid.
std::optional<std::map<std::string, int>> weights(std::string_view accept) {
  std::map<std::string, int> out;
  for (const auto piece : detail::split(accept, ',')) {
    const auto item = detail::trimmed(piece);
    if (item.empty()) continue;
    const auto semicolon = item.find(';');
    const auto name = detail::trimmed(item.substr(0, semicolon));
    if (!token(name)) return std::nullopt;
    int weight = 1000;
    if (semicolon != std::string_view::npos) {
      const auto parameter = detail::trimmed(item.substr(semicolon + 1));
      if (parameter.size() < 2 || (parameter[0] != 'q' && parameter[0] != 'Q') || parameter[1] != '=') return std::nullopt;
      const auto given = thousandths(parameter.substr(2));
      if (!given) return std::nullopt;
      weight = *given;
    }
    out.emplace(coding_name(name), weight);
  }
  return out;
}

}  // namespace

std::optional<std::string> choose_encoding(std::string_view accept, std::span<const std::string> offered) {
  const auto named = weights(accept);
  if (!named) return std::nullopt;
  const auto weight_of = [&](const std::string& name) {
    const auto own = named->find(name);
    return own == named->end() ? 0 : own->second;
  };
  const int others = weight_of("*");
  const int identity = weight_of("identity");
  std::optional<std::string> best;
  int best_weight = 0;
  for (const auto& coding : offered) {
    const auto name = coding_name(coding);
    const int weight = named->contains(name) ? weight_of(name) : others;
    if (weight <= best_weight) continue;
    best = coding;
    best_weight = weight;
  }
  if (identity > best_weight) return std::nullopt;
  return best;
}

}  // namespace dannan::http
