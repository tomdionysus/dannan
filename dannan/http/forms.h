//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Forms and cookies for the HTTP server (0.13.0, item 24): generic, the policy the caller's.

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dannan/export.h"
#include "dannan/http/server.h"

namespace dannan::http {

/// A form or cookie that cannot be used, naming why.
class DANNAN_API FormError : public std::invalid_argument {
 public:
  /// With why.
  using std::invalid_argument::invalid_argument;
};

/// An application/x-www-form-urlencoded body, decoded ('+' a space), every name once.
/// @param limit the most bytes taken: past it, refused.
/// @throws FormError for a body past `limit`, a malformed escape, an empty name, or a name given
///   twice: a form whose meaning would depend on which value wins is refused rather than guessed.
DANNAN_API std::map<std::string, std::string> parse_form(std::string_view body, size_t limit = 64 * 1024);

/// The value of cookie `name` in a request's Cookie fields: nothing when it is absent, or present
/// more than once (which of two would be the browser's is unknowable).
DANNAN_API std::optional<std::string> cookie(const Request& head, std::string_view name);

/// SameSite.
enum class SameSite : uint8_t { none, lax, strict };

/// A Set-Cookie value. The policy is the caller's: nothing is set it does not ask for.
struct DANNAN_API SetCookie {
  /// The name: a token (RFC 6265).
  std::string name;
  /// The value: cookie octets, no space, quote, comma, semicolon or backslash.
  std::string value;
  /// Path=; empty: none.
  std::string path;
  /// Domain=; empty: none (and so host-only).
  std::string domain;
  /// Max-Age=, in seconds; none: a session cookie.
  std::optional<std::chrono::seconds> max_age;
  /// Secure.
  bool secure = false;
  /// HttpOnly.
  bool http_only = false;
  /// SameSite=; none: not said.
  std::optional<SameSite> same_site;

  /// The field's value.
  /// @throws FormError for a name that is not a token, a value with octets a cookie may not hold,
  ///   or a `__Host-` name without Secure, with a Domain, or with a Path other than "/", or a
  ///   `__Secure-` name without Secure (RFC 6265bis's prefixes), or SameSite=None without Secure.
  std::string to_string() const;
};

}  // namespace dannan::http
