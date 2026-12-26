//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/head.h"

#include <algorithm>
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

namespace {

// The pieces between each `on` outside a quoted string, trimmed.
std::vector<std::string_view> split_unquoted(std::string_view text, char on) {
  std::vector<std::string_view> out;
  size_t from = 0;
  bool quoted = false;
  for (size_t i = 0; i < text.size(); ++i) {
    if (quoted && text[i] == '\\')
      ++i;
    else if (text[i] == '"')
      quoted = !quoted;
    else if (!quoted && text[i] == on) {
      out.push_back(trimmed(text.substr(from, i - from)));
      from = i + 1;
    }
  }
  out.push_back(trimmed(text.substr(from)));
  return out;
}

struct MediaType {
  std::string type;
  std::vector<std::pair<std::string, std::string>> parameters;
};

// A media type as Accept writes it: the type and the parameters' names in lower case, the values unquoted.
MediaType media_type(std::string_view text) {
  MediaType out;
  const auto parts = split_unquoted(text, ';');
  out.type = lowered(parts.front());
  for (size_t i = 1; i < parts.size(); ++i) {
    const auto equals = parts[i].find('=');
    if (equals == std::string_view::npos) continue;
    const auto value = trimmed(parts[i].substr(equals + 1));
    std::string plain;
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      for (size_t j = 1; j + 1 < value.size(); ++j) {
        if (value[j] == '\\' && j + 2 < value.size()) ++j;
        plain += value[j];
      }
    } else {
      plain = value;
    }
    out.parameters.emplace_back(lowered(trimmed(parts[i].substr(0, equals))), std::move(plain));
  }
  return out;
}

bool fits(const MediaType& offered, const MediaType& wanted) {
  if (offered.type != wanted.type) return false;
  for (const auto& [name, value] : offered.parameters)
    // A weight with no digit above 0 is 0, or is no weight.
    if (name == "q" && value.find_first_of("123456789") == std::string::npos) return false;
  return std::all_of(wanted.parameters.begin(), wanted.parameters.end(), [&offered](const auto& needed) {
    return std::any_of(offered.parameters.begin(), offered.parameters.end(), [&needed](const auto& given) {
      if (given.first != needed.first) return false;
      if (given.first != "profile") return boost::beast::iequals(given.second, needed.second);
      const auto listed = split(given.second, ' ');
      return std::find(listed.begin(), listed.end(), needed.second) != listed.end();
    });
  });
}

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

namespace {

bool hex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

// RFC 3986's reg-name: unreserved, sub-delims, and percent-escapes.
bool reg_name(std::string_view name) {
  for (size_t i = 0; i < name.size(); ++i) {
    const auto c = name[i];
    if (c == '%') {
      if (i + 2 >= name.size() || !hex(name[i + 1]) || !hex(name[i + 2])) return false;
      i += 2;
      continue;
    }
    if (std::isalnum(static_cast<unsigned char>(c)) || std::string_view("-._~!$&'()*+,;=").find(c) != std::string_view::npos) continue;
    return false;
  }
  return true;
}

}  // namespace

bool valid_host(std::string_view host) {
  std::string_view name = host;
  std::string_view port;
  if (!host.empty() && host.front() == '[') {
    const auto close = host.find(']');
    if (close == std::string_view::npos) return false;
    boost::system::error_code error;
    (void)asio::ip::make_address_v6(std::string(host.substr(1, close - 1)), error);
    if (error) return false;
    const auto rest = host.substr(close + 1);
    if (!rest.empty() && rest.front() != ':') return false;
    port = rest.empty() ? rest : rest.substr(1);
    name = {};
  } else if (const auto colon = host.find(':'); colon != std::string_view::npos) {
    name = host.substr(0, colon);
    port = host.substr(colon + 1);
  }
  return reg_name(name) && std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; });
}

Target parse_target(std::string_view target) {
  std::optional<std::string> authority;
  // Absolute form: the scheme, "://", the authority, then the path (none means "/").
  const auto colon = target.find("://");
  if (colon != std::string_view::npos && (boost::beast::iequals(target.substr(0, colon), "http") || boost::beast::iequals(target.substr(0, colon), "https"))) {
    const auto rest = target.substr(colon + 3);
    const auto end = rest.find_first_of("/?");
    const auto named = rest.substr(0, end);
    if (named.empty() || named.find('@') != std::string_view::npos || !valid_host(named))
      throw std::invalid_argument("an absolute-form request target names a host, and no user");
    authority = std::string(named);
    const auto tail = end == std::string_view::npos ? std::string_view() : rest.substr(end);
    if (tail.empty() || tail.front() != '/') {
      auto out = parse_target("/" + std::string(tail));
      out.authority = std::move(authority);
      return out;
    }
    target = tail;
  }
  if (target.empty() || target.front() != '/') throw std::invalid_argument("a request target in origin form begins with '/'");
  Target out;
  out.authority = std::move(authority);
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

std::vector<std::string> base_segments(const std::string& base) {
  const auto refuse = [&base] { throw std::invalid_argument("a base begins and ends with '/' and has plain segments, not " + base); };
  if (base.empty() || base.front() != '/' || base.back() != '/') refuse();
  std::vector<std::string> out;
  if (base == "/") return out;
  for (const auto part : split(std::string_view(base).substr(1, base.size() - 2), '/')) {
    const bool plain = std::all_of(part.begin(), part.end(), [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '~' || c == '-';
    });
    if (part.empty() || part == "." || part == ".." || !plain) refuse();
    out.emplace_back(part);
  }
  return out;
}

std::string undotted(std::string_view name) {
  const auto rest = name.find_first_not_of('~');
  const auto after = rest == std::string_view::npos ? std::string_view() : name.substr(rest);
  const bool escaped = !name.empty() && name.front() == '~' && (after.empty() || after == "." || after == "..");
  return std::string(escaped ? name.substr(1) : name);
}

bool accept_names(const Headers& head, const std::vector<std::string>& wanted) {
  const auto lines = head.equal_range(bhttp::field::accept);
  for (auto line = lines.first; line != lines.second; ++line)
    for (const auto item : split_unquoted(line->value(), ',')) {
      const auto offered = media_type(item);
      if (std::any_of(wanted.begin(), wanted.end(), [&offered](const std::string& type) { return fits(offered, media_type(type)); })) return true;
    }
  return false;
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
