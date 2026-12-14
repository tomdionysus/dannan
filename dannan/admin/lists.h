//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The admin kit's lists (0.16.0; TODO/2026-12-13-admin-kit-note.md, and Tir Admin's docs/admin-api.md,
/// "Lists"): a list read in pages, sorted and filtered by the service whatever holds it, resumed after a
/// key so an item added or removed between pages neither repeats nor drops one.
///
/// A host names its items' fields in a ListSpec, gives a ListSource (VectorSource for a list it holds; its
/// own for one in a store, reading in the order asked from after a key with the filter pushed down), and
/// answers a route with admin::page.

#include <algorithm>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/post.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/export.h"
#include "dannan/json/json.h"

namespace dannan::admin {

/// What a list's field holds, which says how it sorts and filters.
enum class FieldKind {
  string,       ///< text: equality, `q` when marked text
  number,       ///< int64, uint64 or double: equality and ranges
  boolean,      ///< `true` or `false`
  time,         ///< Unix milliseconds (int64), as the contract's `_unix_ms`: equality and ranges
  enumeration,  ///< one of its listed values (a state), sorting in the order listed
};

/// One item's value of one field. None (monostate) is the contract's `null`: it sorts after every value in
/// either direction and passes no filter on its field.
using FieldValue = std::variant<std::monostate, std::string, int64_t, uint64_t, double, bool>;

/// A field a list sorts and filters on, as its OpenAPI names it.
struct DANNAN_API ListField {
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

/// One key of a list's order.
struct DANNAN_API SortKey {
  size_t field = 0;         ///< its index in ListSchema::fields
  bool descending = false;  ///< `-<field>`
};

/// One filter. Several on a query keep the items that pass them all.
struct DANNAN_API ListFilter {
  /// `filter[f]=` keeps any of its values; the others keep a range of a number or a time.
  enum class Op { any, gt, gte, lt, lte };
  size_t field = 0;                ///< its index in ListSchema::fields
  Op op = Op::any;                 ///< which test
  std::vector<FieldValue> values;  ///< any: one or more; a range: one
};

/// Where a page resumes: strictly after the item with this key (its values of the sort's fields, in order)
/// and id.
struct DANNAN_API ListAfter {
  std::vector<FieldValue> key;  ///< the sort's fields' values, in the sort's order
  std::string id;               ///< the item's id
};

/// One request for a page, as list_query reads it from the query string.
struct DANNAN_API ListQuery {
  /// The order; the item's id breaks the last tie, ascending.
  std::vector<SortKey> sort;
  /// Filters, all of which an item passes.
  std::vector<ListFilter> filters;
  /// `q=`, which an item passes when a text field contains it, ASCII letters' case ignored.
  std::optional<std::string> q;
  /// The page: `limit`, cut to the ceiling, or the default page.
  size_t limit = 0;
  /// Resumed from a cursor; none for the first page.
  std::optional<ListAfter> after;
  /// The sort, the filters and q in one canonical text, which the cursor carries and must match.
  std::string shape;
};

/// The page `query` asks of a list with `schema`: `sort`, `filter[f]` and `filter[f][gt|gte|lt|lte]`, `q`,
/// `limit` and `cursor`; any other name is the route's own and passed over. Nothing, `why` set, for what
/// is 400 `invalid`: a field the schema lacks, a malformed value or bracket, a range on a field that is
/// not a number or a time, a limit that is not a whole number from 1, one of sort, q, limit or cursor
/// given twice, and a cursor not made by this list or made with another sort or filter. Waits on nothing.
DANNAN_API std::optional<ListQuery> list_query(const ListSchema& schema, const std::multimap<std::string, std::string>& query, const Paging& paging,
                                               std::string* why = nullptr);

/// The order of two items, by their keys (the sort's fields' values, in order) and ids: below zero when
/// `a` comes first, zero for the same key and id.
DANNAN_API int compare_keys(const ListSchema& schema, const ListQuery& query, std::span<const FieldValue> a, const std::string& a_id,
                            std::span<const FieldValue> b, const std::string& b_id);

/// Whether an item passes every filter and `q`, `value_of(field)` giving its value of each field.
DANNAN_API bool passes(const ListSchema& schema, const ListQuery& query, const std::function<FieldValue(size_t field)>& value_of);

/// The opaque cursor resuming after the item with `key` and `id`: base64url, carrying the query's shape.
DANNAN_API std::string cursor_of(const ListQuery& query, std::span<const FieldValue> key, const std::string& id);

/// A list's items of type T: its fields, how to get each from an item, its id and its JSON.
template <class T>
class ListSpec {
 public:
  /// A field and its getter.
  struct Field {
    ListField about;                          ///< what the field is
    std::function<FieldValue(const T&)> get;  ///< an item's value of it
  };

  /// @throws std::invalid_argument as check(), or for a field with no getter.
  ListSpec(std::vector<Field> fields, std::function<std::string(const T&)> id, std::function<json::value(const T&)> to_json, std::string default_sort = {})
      : _id(std::move(id)), _json(std::move(to_json)) {
    _schema.default_sort = std::move(default_sort);
    for (auto& field : fields) {
      if (!field.get) throw std::invalid_argument("admin: a list's field has no getter: " + field.about.name);
      _schema.fields.push_back(std::move(field.about));
      _getters.push_back(std::move(field.get));
    }
    if (!_id || !_json) throw std::invalid_argument("admin: a list needs its items' id and JSON");
    check(_schema);
  }

  /// The fields, without the getters.
  const ListSchema& schema() const noexcept { return _schema; }
  /// An item's value of field `field`.
  FieldValue value(const T& item, size_t field) const { return _getters.at(field)(item); }
  /// An item's id.
  std::string id(const T& item) const { return _id(item); }
  /// An item as the page carries it.
  json::value json(const T& item) const { return _json(item); }

  /// An item's key under `query`'s order.
  std::vector<FieldValue> key(const ListQuery& query, const T& item) const {
    std::vector<FieldValue> out;
    out.reserve(query.sort.size());
    for (const auto& by : query.sort) out.push_back(value(item, by.field));
    return out;
  }
  /// Whether an item passes `query`'s filters and q.
  bool passes(const ListQuery& query, const T& item) const {
    return admin::passes(_schema, query, [&](size_t field) { return value(item, field); });
  }
  /// Whether `a` comes before `b` in `query`'s order.
  bool before(const ListQuery& query, const T& a, const T& b) const { return compare_keys(_schema, query, key(query, a), id(a), key(query, b), id(b)) < 0; }
  /// Whether an item comes strictly after where `query` resumes; true for every item on a first page.
  bool after(const ListQuery& query, const T& item) const {
    return !query.after || compare_keys(_schema, query, key(query, item), id(item), query.after->key, query.after->id) > 0;
  }

 private:
  ListSchema _schema;
  std::vector<std::function<FieldValue(const T&)>> _getters;
  std::function<std::string(const T&)> _id;
  std::function<json::value(const T&)> _json;
};

/// Where a list's items come from. A source reads in the order asked, strictly after query.after, keeping
/// only items that pass the query's filters and q, so a list in a store is never loaded whole to cut one
/// page from it.
template <class T>
class ListSource {
 public:
  virtual ~ListSource() = default;
  /// Up to `most` items, as above. `done` is posted to `executor`: the items, or nothing with why the list
  /// could not be read. Thread-safe as the source documents.
  virtual void read(const ListQuery& query, size_t most, boost::asio::any_io_executor executor,
                    std::function<void(std::optional<std::vector<T>> items, std::string why)> done) = 0;
};

/// A source over items the host holds: `items` is asked for them at each read, which filters, sorts and
/// cuts them. `spec` outlives it. Thread-safe as `items` is.
template <class T>
class VectorSource final : public ListSource<T> {
 public:
  VectorSource(const ListSpec<T>& spec, std::function<std::vector<T>()> items) : _spec(spec), _items(std::move(items)) {}

  void read(const ListQuery& query, size_t most, boost::asio::any_io_executor executor,
            std::function<void(std::optional<std::vector<T>> items, std::string why)> done) override {
    std::vector<T> kept;
    for (auto& item : _items())
      if (_spec.passes(query, item) && _spec.after(query, item)) kept.push_back(std::move(item));
    std::sort(kept.begin(), kept.end(), [&](const T& a, const T& b) { return _spec.before(query, a, b); });
    if (kept.size() > most) kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(most), kept.end());
    boost::asio::post(executor, [done = std::move(done), kept = std::move(kept)]() mutable { done(std::move(kept), std::string()); });
  }

 private:
  const ListSpec<T>& _spec;
  std::function<std::vector<T>()> _items;
};

/// One page of `query` from `source`: `done` is posted to `executor` with `{"items":[...],"next":<cursor or
/// null>}`, or nothing with the source's why. `spec` and `source` outlive the read.
template <class T>
void read_page(const ListSpec<T>& spec, ListSource<T>& source, ListQuery query, boost::asio::any_io_executor executor,
               std::function<void(std::optional<json::object> page, std::string why)> done) {
  const auto most = query.limit + 1;
  auto held = std::make_shared<ListQuery>(std::move(query));
  source.read(*held, most, executor, [&spec, held, done = std::move(done)](std::optional<std::vector<T>> items, std::string why) {
    if (!items) return done(std::nullopt, std::move(why));
    json::value next = nullptr;
    if (items->size() > held->limit) {
      items->erase(items->begin() + static_cast<std::ptrdiff_t>(held->limit), items->end());
      next = json::string(cursor_of(*held, spec.key(*held, items->back()), spec.id(items->back())));
    }
    json::array out;
    out.reserve(items->size());
    for (const auto& item : *items) out.push_back(spec.json(item));
    done(json::object{{"items", std::move(out)}, {"next", std::move(next)}}, std::string());
  });
}

/// Answers `call` with the page its query asks of `source`: 400 `invalid` as list_query says, 503
/// `unavailable` when the source cannot read, otherwise 200 with the page. `spec` and `source` outlive
/// the call.
template <class T>
void page(const std::shared_ptr<Call>& call, const ListSpec<T>& spec, ListSource<T>& source) {
  std::string why;
  auto query = list_query(spec.schema(), call->exchange()->query(), call->paging(), &why);
  if (!query) {
    call->refuse(Code::invalid(), why);
    return;
  }
  read_page(spec, source, std::move(*query), call->executor(), [call](std::optional<json::object> page, std::string) {
    if (!page) {
      call->refuse(Code::unavailable(), "the list could not be read");
      return;
    }
    call->respond(http::Status::ok, *page);
  });
}

}  // namespace dannan::admin
