//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A list's fields, without its items' type: what a list route sorts and filters on, which the route's
/// settings carry for the OpenAPI document and lists.h reads queries by.

#include <string>
#include <utility>
#include <vector>

#include "dannan/export.h"

namespace dannan::admin {

/// What a list's field holds, which says how it sorts and filters.
enum class FieldKind {
  string,       ///< text: equality, `q` when marked text
  number,       ///< int64, uint64 or double: equality and ranges
  boolean,      ///< `true` or `false`
  time,         ///< Unix milliseconds (int64), as the contract's `_unix_ms`: equality and ranges
  enumeration,  ///< one of its listed values (a state), sorting in the order listed
};

/// A field a list sorts and filters on, as its OpenAPI names it.
struct DANNAN_API ListField {
  /// A field named `name_` of kind `kind_`; `order_` an enumeration's values; `text_` searched by `q`.
  ListField(std::string name_, FieldKind kind_ = FieldKind::string, std::vector<std::string> order_ = {}, bool text_ = false)
      : name(std::move(name_)), kind(kind_), order(std::move(order_)), text(text_) {}
  /// Its name in `sort=` and `filter[...]`.
  std::string name;
  /// What it holds.
  FieldKind kind = FieldKind::string;
  /// An enumeration's values, in the order they sort.
  std::vector<std::string> order;
  /// Searched by `q` (a string or an enumeration).
  bool text = false;
};

/// A list's fields and its default order, without its items' type.
struct DANNAN_API ListSchema {
  /// The fields, by name.
  std::vector<ListField> fields;
  /// The order with no `sort=`, in sort='s form ("state,id"); empty: by id.
  std::string default_sort;
};

/// @throws std::invalid_argument for a field named twice or not at all, or with a name `sort=` or
/// `filter[...]` cannot carry (holding ',', '[' or ']', or starting '-'), an enumeration with no values or
/// one listed twice, `text` on a field neither a string nor an enumeration, or a default order that names
/// a field the schema lacks.
DANNAN_API void check(const ListSchema& schema);

}  // namespace dannan::admin
