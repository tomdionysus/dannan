//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The fields that tell a cache what it may do with an answer (0.16.0; RFC 9110 12.5.5, RFC 9111 5.1 and 5.2.2, RFC 5861,
/// RFC 8246). Last-Modified is http_date() (dannan/http/conditional.h).

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/export.h"
#include "dannan/http/fields.h"

namespace dannan::http {

/// Cache-Control's directives for an answer. Nothing is implied: what is given is written, and nothing else.
struct DANNAN_API CacheControl {
  bool is_public = false;
  bool is_private = false;
  bool no_cache = false;
  bool no_store = false;
  bool must_revalidate = false;
  bool no_transform = false;
  bool immutable = false;
  /// A time below 0 is written as 0.
  std::optional<std::chrono::seconds> max_age;
  std::optional<std::chrono::seconds> s_maxage;
  std::optional<std::chrono::seconds> stale_while_revalidate;
  std::optional<std::chrono::seconds> stale_if_error;
  /// The field's value: "public, max-age=60". Empty when nothing is given.
  std::string text() const;
};

/// Adds a field's name, or a list of them, to Vary: each once, whatever its case, on one line. "*" stands alone, whichever came first.
DANNAN_API void add_vary(Headers& headers, std::string_view field);

/// Sets Age. A time below 0 is 0.
DANNAN_API void set_age(Headers& headers, std::chrono::seconds age);

}  // namespace dannan::http
