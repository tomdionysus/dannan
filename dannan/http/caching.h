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
  /// `public`: any cache may keep it, one shared between users too.
  bool is_public = false;
  /// `private`: only the user's own cache may keep it.
  bool is_private = false;
  /// `no-cache`: kept, but asked about again before each use.
  bool no_cache = false;
  /// `no-store`: not kept at all.
  bool no_store = false;
  /// `must-revalidate`: never used once stale without asking again.
  bool must_revalidate = false;
  /// `no-transform`: passed on with its body as it is.
  bool no_transform = false;
  /// `immutable`: will not change while fresh, so a reload need not ask.
  bool immutable = false;
  /// `max-age`: how long it is fresh. Here and below, a time below 0 is written as 0.
  std::optional<std::chrono::seconds> max_age;
  /// `s-maxage`: how long it is fresh in a shared cache, in place of `max_age`.
  std::optional<std::chrono::seconds> s_maxage;
  /// `stale-while-revalidate`: how long past fresh it may be used while it is asked about again.
  std::optional<std::chrono::seconds> stale_while_revalidate;
  /// `stale-if-error`: how long past fresh it may be used when asking again fails.
  std::optional<std::chrono::seconds> stale_if_error;
  /// The field's value: "public, max-age=60". Empty when nothing is given.
  std::string text() const;
};

/// Adds a field's name, or a list of them, to Vary: each once, whatever its case, on one line. "*" stands alone, whichever came first.
DANNAN_API void add_vary(Headers& headers, std::string_view field);

/// Sets Age. A time below 0 is 0.
DANNAN_API void set_age(Headers& headers, std::chrono::seconds age);

}  // namespace dannan::http
