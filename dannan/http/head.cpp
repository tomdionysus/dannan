//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/head.h"

#include <algorithm>
#include <array>
#include <boost/beast/core/string.hpp>
#include <cctype>
#include <optional>
#include <stdexcept>
#include <utility>

#include "dannan/encoding/percent.h"

namespace dannan::http::detail {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;

std::string lowered(std::string_view text) {
  std::string out(text);
  for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

std::vector<std::string_view> split(std::string_view text, char on) {
  std::vector<std::string_view> out;
  size_t from = 0;
  for (;;) {
    const auto at = text.find(on, from);
    out.push_back(text.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));
    if (at == std::string_view::npos) return out;
    from = at + 1;
  }
}

std::vector<std::string> list_items(std::string_view list) {
  std::vector<std::string> out;
  for (;;) {
    const auto comma = list.find(',');
    out.emplace_back(trimmed(list.substr(0, comma)));
    if (comma == std::string_view::npos) return out;
    list.remove_prefix(comma + 1);
  }
}

std::vector<std::string> field_values(const Headers& headers, std::string_view name) {
  std::vector<std::string> out;
  const auto range = headers.equal_range(name);
  for (auto field = range.first; field != range.second; ++field)
    for (auto& item : list_items(field->value())) out.push_back(std::move(item));
  return out;
}

bool names(const std::vector<std::string>& values, std::string_view name) {
  return std::any_of(values.begin(), values.end(), [name](const std::string& value) { return boost::beast::iequals(value, name); });
}

std::string imf_fixdate(std::chrono::system_clock::time_point at) {
  static constexpr std::array<const char*, 7> days{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static constexpr std::array<const char*, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const auto day = std::chrono::floor<std::chrono::days>(at);
  const std::chrono::year_month_day date(day);
  const std::chrono::hh_mm_ss time(std::chrono::floor<std::chrono::seconds>(at - day));
  const auto padded = [](long long value, size_t width) {
    auto out = std::to_string(value);
    if (out.size() < width) out.insert(0, width - out.size(), '0');
    return out;
  };
  return std::string(days[std::chrono::weekday(day).c_encoding()]) + ", " + padded(static_cast<unsigned>(date.day()), 2) + " " +
         months[static_cast<unsigned>(date.month()) - 1] + " " + padded(static_cast<int>(date.year()), 4) + " " + padded(time.hours().count(), 2) + ":" +
         padded(time.minutes().count(), 2) + ":" + padded(time.seconds().count(), 2) + " GMT";
}

namespace {

// An address as a forwarded field writes it: bare, "[v6]", "[v6]:port", "v4:port", or quoted.
std::optional<asio::ip::address> address_of(std::string_view text) {
  text = trimmed(text);
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
  if (!text.empty() && text.front() == '[') {
    const auto close = text.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    text = text.substr(1, close - 1);
  } else if (std::count(text.begin(), text.end(), ':') == 1) {
    text = text.substr(0, text.find(':'));
  }
  boost::system::error_code error;
  const auto address = asio::ip::make_address(std::string(text), error);
  if (error) return std::nullopt;
  return listen::unmapped(address);
}

// The values of one Forwarded parameter (for=, proto=), in the order the hops wrote them.
std::vector<std::string> forwarded_values(const Request& head, std::string_view parameter) {
  std::vector<std::string> out;
  const auto range = head.equal_range(bhttp::field::forwarded);
  for (auto field = range.first; field != range.second; ++field) {
    for (const auto hop : split(field->value(), ','))
      for (const auto pair : split(hop, ';')) {
        const auto equals = pair.find('=');
        if (equals == std::string_view::npos) continue;
        if (lowered(trimmed(pair.substr(0, equals))) != parameter) continue;
        auto value = trimmed(pair.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        out.emplace_back(value);
      }
  }
  return out;
}

}  // namespace

Target parse_target(std::string_view target) {
  if (target.empty() || target.front() != '/') throw std::invalid_argument("a request target in origin form begins with '/'");
  Target out;
  const auto question = target.find('?');
  const auto raw_path = target.substr(0, question);
  const auto segments = split(raw_path.substr(1), '/');
  for (const auto segment : segments) {
    out.segments.push_back(encoding::percent_decode(segment, encoding::Decoding::strict, encoding::MalformedEscape::refuse));
    out.path += "/" + out.segments.back();
  }
  if (question != std::string_view::npos) {
    for (const auto pair : split(target.substr(question + 1), '&')) {
      if (pair.empty()) continue;
      const auto equals = pair.find('=');
      out.query.emplace(encoding::percent_decode(pair.substr(0, equals), encoding::Decoding::form, encoding::MalformedEscape::refuse),
                        equals == std::string_view::npos
                            ? std::string()
                            : encoding::percent_decode(pair.substr(equals + 1), encoding::Decoding::form, encoding::MalformedEscape::refuse));
    }
  }
  return out;
}

asio::ip::address forwarded_client(const Request& head, const asio::ip::address& peer, const std::vector<listen::Prefix>& trusted) {
  const auto from = listen::unmapped(peer);
  if (!listen::within(trusted, from)) return from;
  // The hops in order, the nearest last: the client is the nearest hop not itself a trusted proxy.
  auto hops = forwarded_values(head, "for");
  if (hops.empty()) hops = field_values(head, "X-Forwarded-For");
  for (auto it = hops.rbegin(); it != hops.rend(); ++it) {
    const auto address = address_of(*it);
    if (!address) return from;
    if (!listen::within(trusted, *address)) return *address;
  }
  return hops.empty() ? from : *address_of(hops.front());
}

std::string forwarded_scheme(const Request& head, const asio::ip::address& peer, const std::vector<listen::Prefix>& trusted, std::string own) {
  if (!listen::within(trusted, listen::unmapped(peer))) return own;
  auto protos = forwarded_values(head, "proto");
  if (protos.empty()) protos = field_values(head, "X-Forwarded-Proto");
  if (protos.empty()) return own;
  const auto scheme = lowered(protos.front());
  return scheme == "https" || scheme == "http" ? scheme : own;
}

}  // namespace dannan::http::detail
