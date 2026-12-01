//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/forms.h"

#include <boost/beast/http/field.hpp>

#include "dannan/encoding/percent.h"

namespace dannan::http {
namespace {

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

// RFC 9110's tchar.
bool token(std::string_view text) {
  if (text.empty()) return false;
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    const bool alnum = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
    if (!alnum && std::string_view("!#$%&'*+-.^_`|~").find(c) == std::string_view::npos) return false;
  }
  return true;
}

// RFC 6265's cookie-octet.
bool cookie_octets(std::string_view text) {
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x21 || u > 0x7e || c == '"' || c == ',' || c == ';' || c == '\\') return false;
  }
  return true;
}

}  // namespace

std::map<std::string, std::string> parse_form(std::string_view body, size_t limit) {
  if (body.size() > limit) throw FormError("the form is larger than " + std::to_string(limit) + " bytes");
  std::map<std::string, std::string> out;
  size_t from = 0;
  while (from <= body.size()) {
    const auto at = body.find('&', from);
    const auto pair = body.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from);
    from = at == std::string_view::npos ? body.size() + 1 : at + 1;
    if (pair.empty()) continue;
    const auto equals = pair.find('=');
    std::string name;
    std::string value;
    try {
      name = encoding::percent_decode(pair.substr(0, equals), encoding::Decoding::form, encoding::MalformedEscape::refuse);
      if (equals != std::string_view::npos)
        value = encoding::percent_decode(pair.substr(equals + 1), encoding::Decoding::form, encoding::MalformedEscape::refuse);
    } catch (const std::invalid_argument&) {
      throw FormError("the form has a malformed escape");
    }
    if (name.empty()) throw FormError("the form has an empty name");
    if (!out.emplace(name, std::move(value)).second) throw FormError("the form names " + name + " twice");
  }
  return out;
}

std::optional<std::string> cookie(const Request& head, std::string_view name) {
  std::optional<std::string> found;
  bool twice = false;
  const auto range = head.equal_range(boost::beast::http::field::cookie);
  for (auto field = range.first; field != range.second; ++field) {
    const std::string_view text = field->value();
    size_t from = 0;
    while (from <= text.size()) {
      const auto at = text.find(';', from);
      const auto pair = trimmed(text.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));
      from = at == std::string_view::npos ? text.size() + 1 : at + 1;
      const auto equals = pair.find('=');
      if (equals == std::string_view::npos || trimmed(pair.substr(0, equals)) != name) continue;
      auto value = trimmed(pair.substr(equals + 1));
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
      if (found) twice = true;
      found = std::string(value);
    }
  }
  if (twice) return std::nullopt;
  return found;
}

std::string SetCookie::to_string() const {
  if (!token(name)) throw FormError("a cookie's name is a token: " + name);
  if (!cookie_octets(value)) throw FormError("cookie " + name + "'s value holds octets a cookie may not");
  if (name.starts_with("__Host-") && (!secure || !domain.empty() || path != "/"))
    throw FormError("a __Host- cookie is Secure, with Path=/ and no Domain: " + name);
  if (name.starts_with("__Secure-") && !secure) throw FormError("a __Secure- cookie is Secure: " + name);
  if (same_site == SameSite::none && !secure) throw FormError("a SameSite=None cookie is Secure: " + name);
  std::string out = name + "=" + value;
  if (!path.empty()) out += "; Path=" + path;
  if (!domain.empty()) out += "; Domain=" + domain;
  if (max_age) out += "; Max-Age=" + std::to_string(max_age->count());
  if (secure) out += "; Secure";
  if (http_only) out += "; HttpOnly";
  if (same_site) out += *same_site == SameSite::strict ? "; SameSite=Strict" : *same_site == SameSite::lax ? "; SameSite=Lax" : "; SameSite=None";
  return out;
}

}  // namespace dannan::http
