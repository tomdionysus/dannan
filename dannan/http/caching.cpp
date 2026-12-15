//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/caching.h"

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <vector>

#include "dannan/http/head.h"

namespace dannan::http {

namespace {

std::string seconds_of(std::chrono::seconds time) { return std::to_string(std::max<std::chrono::seconds::rep>(time.count(), 0)); }

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

}  // namespace

std::string CacheControl::text() const {
  std::vector<std::string> out;
  for (const auto& [given, name] : std::initializer_list<std::pair<bool, const char*>>{{is_public, "public"},
                                                                                       {is_private, "private"},
                                                                                       {no_cache, "no-cache"},
                                                                                       {no_store, "no-store"},
                                                                                       {must_revalidate, "must-revalidate"},
                                                                                       {no_transform, "no-transform"},
                                                                                       {immutable, "immutable"}})
    if (given) out.emplace_back(name);
  for (const auto& [time, name] : std::initializer_list<std::pair<std::optional<std::chrono::seconds>, const char*>>{
           {max_age, "max-age="}, {s_maxage, "s-maxage="}, {stale_while_revalidate, "stale-while-revalidate="}, {stale_if_error, "stale-if-error="}})
    if (time) out.push_back(name + seconds_of(*time));
  return joined(out);
}

void add_vary(Headers& headers, std::string_view field) {
  std::vector<std::string> fields;
  const auto add = [&fields](const std::vector<std::string>& items) {
    for (const auto& item : items)
      if (!item.empty() && !detail::names(fields, item)) fields.push_back(item);
  };
  add(detail::field_values(headers, "Vary"));
  add(detail::list_items(field));
  if (fields.empty()) return;
  headers.set(boost::beast::http::field::vary, detail::names(fields, "*") ? "*" : joined(fields));
}

void set_age(Headers& headers, std::chrono::seconds age) { headers.set(boost::beast::http::field::age, seconds_of(age)); }

}  // namespace dannan::http
