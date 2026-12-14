//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/lists.h"

#include <charconv>
#include <cmath>
#include <string_view>
#include <tuple>

#include "dannan/encoding/base.h"

namespace dannan::admin {

namespace {

std::optional<size_t> field_named(const ListSchema& schema, std::string_view name) {
  for (size_t i = 0; i < schema.fields.size(); ++i)
    if (schema.fields[i].name == name) return i;
  return std::nullopt;
}

std::vector<std::string_view> split(std::string_view text, char by) {
  std::vector<std::string_view> out;
  size_t at = 0;
  for (;;) {
    const auto end = text.find(by, at);
    out.push_back(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
    if (end == std::string_view::npos) return out;
    at = end + 1;
  }
}

// `sort=`'s text, or nothing with why.
std::optional<std::vector<SortKey>> sort_of(const ListSchema& schema, std::string_view text, std::string& why) {
  std::vector<SortKey> out;
  for (auto piece : split(text, ',')) {
    SortKey key;
    if (!piece.empty() && piece.front() == '-') {
      key.descending = true;
      piece.remove_prefix(1);
    }
    const auto field = field_named(schema, piece);
    if (!field) {
      why = "the list cannot be sorted by '" + std::string(piece) + "'";
      return std::nullopt;
    }
    key.field = *field;
    out.push_back(key);
  }
  return out;
}

// A whole number, an optional '-' then digits only.
template <class Int>
std::optional<Int> whole(std::string_view text) {
  if (text.empty() || text.front() == '+') return std::nullopt;
  Int out{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
  if (error != std::errc() || end != text.data() + text.size()) return std::nullopt;
  return out;
}

std::optional<FieldValue> number_of(std::string_view text) {
  if (const auto value = whole<int64_t>(text)) return FieldValue(*value);
  if (const auto value = whole<uint64_t>(text)) return FieldValue(*value);
  // A decimal: digits, a point and an exponent, never inf, nan or hex.
  if (text.empty() || text.find_first_not_of("0123456789.eE+-") != std::string_view::npos || text.front() == '+') return std::nullopt;
  double out = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
  if (error != std::errc() || end != text.data() + text.size() || !std::isfinite(out)) return std::nullopt;
  return FieldValue(out);
}

// One value of a field's kind, or nothing.
std::optional<FieldValue> parsed(const ListField& field, std::string_view text) {
  switch (field.kind) {
    case FieldKind::string:
      return FieldValue(std::string(text));
    case FieldKind::enumeration:
      if (std::find(field.order.begin(), field.order.end(), text) == field.order.end()) return std::nullopt;
      return FieldValue(std::string(text));
    case FieldKind::boolean:
      if (text == "true") return FieldValue(true);
      if (text == "false") return FieldValue(false);
      return std::nullopt;
    case FieldKind::time:
      if (const auto value = whole<int64_t>(text)) return FieldValue(*value);
      return std::nullopt;
    case FieldKind::number:
      return number_of(text);
  }
  return std::nullopt;
}

bool is_number(const FieldValue& value) {
  return std::holds_alternative<int64_t>(value) || std::holds_alternative<uint64_t>(value) || std::holds_alternative<double>(value);
}

int sign(long double a, long double b) { return a < b ? -1 : (b < a ? 1 : 0); }

// Two numbers by value, whatever their representations: integers exactly, a double against an integer
// in long double (exact for every 64-bit integer where Dannan builds).
int compare_numbers(const FieldValue& a, const FieldValue& b) {
  if (const auto* x = std::get_if<int64_t>(&a)) {
    if (const auto* y = std::get_if<int64_t>(&b)) return *x < *y ? -1 : (*y < *x ? 1 : 0);
    if (const auto* y = std::get_if<uint64_t>(&b)) return *x < 0 ? -1 : (static_cast<uint64_t>(*x) < *y ? -1 : (*y < static_cast<uint64_t>(*x) ? 1 : 0));
  }
  if (const auto* x = std::get_if<uint64_t>(&a)) {
    if (const auto* y = std::get_if<uint64_t>(&b)) return *x < *y ? -1 : (*y < *x ? 1 : 0);
    if (std::holds_alternative<int64_t>(b)) return -compare_numbers(b, a);
  }
  const auto wide = [](const FieldValue& v) -> long double {
    if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<long double>(*i);
    if (const auto* u = std::get_if<uint64_t>(&v)) return static_cast<long double>(*u);
    return static_cast<long double>(std::get<double>(v));
  };
  return sign(wide(a), wide(b));
}

// Two values of one field, neither null.
int compare_values(const ListField& field, const FieldValue& a, const FieldValue& b) {
  if (is_number(a) && is_number(b)) return compare_numbers(a, b);
  if (a.index() != b.index()) return a.index() < b.index() ? -1 : 1;  // a getter of the wrong kind: still a total order
  if (const auto* x = std::get_if<bool>(&a)) return static_cast<int>(*x) - static_cast<int>(std::get<bool>(b));
  const auto& x = std::get<std::string>(a);
  const auto& y = std::get<std::string>(b);
  if (field.kind == FieldKind::enumeration) {
    // In the order listed; a value not listed after those that are, by its text.
    const auto at = [&](const std::string& v) { return static_cast<size_t>(std::find(field.order.begin(), field.order.end(), v) - field.order.begin()); };
    const auto i = at(x);
    const auto j = at(y);
    if (i != j) return i < j ? -1 : 1;
  }
  const auto c = x.compare(y);
  return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

char folded(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string fold(std::string_view text) {
  std::string out(text);
  for (auto& c : out) c = folded(c);
  return out;
}

json::value json_of(const FieldValue& value) {
  return std::visit(
      [](const auto& v) -> json::value {
        using V = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<V, std::monostate>)
          return nullptr;
        else if constexpr (std::is_same_v<V, std::string>)
          return json::string(v);
        else
          return json::value(v);
      },
      value);
}

// A cursor's key value for `field`, or nothing when it is not of the field's kind.
std::optional<FieldValue> key_value(const ListField& field, const json::value& value) {
  if (value.is_null()) return FieldValue(std::monostate{});
  switch (field.kind) {
    case FieldKind::string:
    case FieldKind::enumeration:
      if (value.is_string()) return FieldValue(std::string(value.as_string()));
      return std::nullopt;
    case FieldKind::boolean:
      if (value.is_bool()) return FieldValue(value.as_bool());
      return std::nullopt;
    case FieldKind::time:
      if (value.is_int64()) return FieldValue(value.as_int64());
      return std::nullopt;
    case FieldKind::number:
      if (value.is_int64()) return FieldValue(value.as_int64());
      if (value.is_uint64()) return FieldValue(value.as_uint64());
      if (value.is_double()) return FieldValue(value.as_double());
      return std::nullopt;
  }
  return std::nullopt;
}

// Where a cursor resumes, or nothing when it was not made by this list with this shape.
std::optional<ListAfter> after_of(const ListSchema& schema, const ListQuery& query, std::string_view cursor) {
  const auto bytes = encoding::base64url_decode(cursor, encoding::Padding::none, encoding::Strictness::canonical);
  if (!bytes) return std::nullopt;
  const auto made = json::parse(std::span<const uint8_t>(*bytes));
  if (!made || !made->is_object()) return std::nullopt;
  const auto& object = made->as_object();
  const auto* shape = object.if_contains("s");
  const auto* key = object.if_contains("k");
  const auto* id = object.if_contains("i");
  if (object.size() != 3 || !shape || !key || !id || !shape->is_string() || !key->is_array() || !id->is_string()) return std::nullopt;
  if (shape->as_string() != query.shape || key->as_array().size() != query.sort.size()) return std::nullopt;
  ListAfter out;
  out.id = std::string(id->as_string());
  for (size_t i = 0; i < query.sort.size(); ++i) {
    auto value = key_value(schema.fields[query.sort[i].field], key->as_array()[i]);
    if (!value) return std::nullopt;
    out.key.push_back(std::move(*value));
  }
  return out;
}

constexpr std::string_view op_names[] = {"", "gt", "gte", "lt", "lte"};

}  // namespace

void check(const ListSchema& schema) {
  for (size_t i = 0; i < schema.fields.size(); ++i) {
    const auto& field = schema.fields[i];
    if (field.name.empty() || field.name.front() == '-' || field.name.find_first_of(",[]") != std::string::npos)
      throw std::invalid_argument("admin: a list's field needs a name without ',', '[' or ']', not starting '-': '" + field.name + "'");
    if (field_named(schema, field.name) != i) throw std::invalid_argument("admin: a list names its field twice: " + field.name);
    if (field.kind == FieldKind::enumeration) {
      if (field.order.empty()) throw std::invalid_argument("admin: a list's enumeration lists no values: " + field.name);
      for (size_t j = 0; j < field.order.size(); ++j)
        if (std::find(field.order.begin(), field.order.begin() + static_cast<std::ptrdiff_t>(j), field.order[j]) !=
            field.order.begin() + static_cast<std::ptrdiff_t>(j))
          throw std::invalid_argument("admin: a list's enumeration lists a value twice: " + field.name + " " + field.order[j]);
    }
    if (field.text && field.kind != FieldKind::string && field.kind != FieldKind::enumeration)
      throw std::invalid_argument("admin: only a string or an enumeration is searched by q: " + field.name);
  }
  std::string why;
  if (!schema.default_sort.empty() && !sort_of(schema, schema.default_sort, why)) throw std::invalid_argument("admin: a list's default order: " + why);
}

std::optional<ListQuery> list_query(const ListSchema& schema, const std::multimap<std::string, std::string>& query, const Paging& paging, std::string* why) {
  std::string reason;
  const auto refuse = [&](std::string text) -> std::optional<ListQuery> {
    if (why) *why = std::move(text);
    return std::nullopt;
  };
  ListQuery out;
  out.limit = paging.page;
  // The filters' canonical form: field, op and the text as given, in one order whatever the request's.
  std::vector<std::tuple<std::string, std::string, std::string>> shaped;
  std::optional<std::string> cursor;
  bool sorted = false;
  for (const auto& name : {"sort", "q", "limit", "cursor"})
    if (query.count(name) > 1) return refuse(std::string("'") + name + "' is given more than once");
  for (const auto& [name, value] : query) {
    if (name == "sort") {
      auto sort = sort_of(schema, value, reason);
      if (!sort) return refuse(reason);
      out.sort = std::move(*sort);
      sorted = true;
    } else if (name == "q") {
      if (!value.empty()) out.q = fold(value);
    } else if (name == "limit") {
      if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos) return refuse("the limit is not a whole number from 1: '" + value + "'");
      const auto limit = whole<uint64_t>(value);
      if (limit && *limit == 0) return refuse("the limit is not a whole number from 1: '" + value + "'");
      // Past what a uint64 holds is past the ceiling too.
      out.limit = limit ? static_cast<size_t>(std::min<uint64_t>(*limit, paging.ceiling)) : paging.ceiling;
    } else if (name == "cursor") {
      cursor = value;
    } else if (name == "filter" || name.rfind("filter[", 0) == 0) {
      // filter[<field>] or filter[<field>][<op>], nothing after.
      std::string_view rest(name);
      rest.remove_prefix(std::string_view("filter").size());
      const auto bracket = [&](std::string& into) {
        if (rest.empty() || rest.front() != '[') return false;
        const auto close = rest.find(']');
        if (close == std::string_view::npos || close == 1) return false;
        into = std::string(rest.substr(1, close - 1));
        rest.remove_prefix(close + 1);
        return true;
      };
      std::string field_name, op_name;
      if (!bracket(field_name) || (!rest.empty() && !bracket(op_name)) || !rest.empty())
        return refuse("a filter is filter[<field>] or filter[<field>][<op>]: '" + name + "'");
      const auto field = field_named(schema, field_name);
      if (!field) return refuse("the list cannot be filtered by '" + field_name + "'");
      const auto& about = schema.fields[*field];
      ListFilter filter;
      filter.field = *field;
      if (!op_name.empty()) {
        const auto op = std::find(std::begin(op_names) + 1, std::end(op_names), op_name);
        if (op == std::end(op_names)) return refuse("a range is gt, gte, lt or lte, not '" + op_name + "'");
        if (about.kind != FieldKind::number && about.kind != FieldKind::time)
          return refuse("'" + field_name + "' is neither a number nor a time, so takes no range");
        filter.op = static_cast<ListFilter::Op>(op - std::begin(op_names));
        auto one = parsed(about, value);
        if (!one) return refuse("'" + value + "' is not a value of '" + field_name + "'");
        filter.values.push_back(std::move(*one));
      } else {
        for (const auto piece : split(value, ',')) {
          auto one = parsed(about, piece);
          if (!one) return refuse("'" + std::string(piece) + "' is not a value of '" + field_name + "'");
          filter.values.push_back(std::move(*one));
        }
      }
      out.filters.push_back(std::move(filter));
      shaped.emplace_back(field_name, op_name, value);
    }
  }
  if (!sorted && !schema.default_sort.empty()) out.sort = *sort_of(schema, schema.default_sort, reason);
  // The shape: the sort, the filters and q, canonical, as JSON text so no value can pass for another.
  std::sort(shaped.begin(), shaped.end());
  json::array sort, filters;
  for (const auto& by : out.sort) sort.emplace_back(json::string((by.descending ? "-" : "") + schema.fields[by.field].name));
  for (const auto& [field, op, value] : shaped) filters.emplace_back(json::array{json::string(field), json::string(op), json::string(value)});
  out.shape = boost::json::serialize(
      json::object{{"sort", std::move(sort)}, {"filter", std::move(filters)}, {"q", out.q ? json::value(json::string(*out.q)) : nullptr}});
  if (cursor) {
    out.after = after_of(schema, out, *cursor);
    if (!out.after) return refuse("the cursor was not made by this list with this sort and filter");
  }
  return out;
}

int compare_keys(const ListSchema& schema, const ListQuery& query, std::span<const FieldValue> a, const std::string& a_id, std::span<const FieldValue> b,
                 const std::string& b_id) {
  for (size_t i = 0; i < query.sort.size() && i < a.size() && i < b.size(); ++i) {
    const bool a_null = std::holds_alternative<std::monostate>(a[i]);
    const bool b_null = std::holds_alternative<std::monostate>(b[i]);
    // A null after every value, ascending or descending.
    if (a_null || b_null) {
      if (a_null != b_null) return a_null ? 1 : -1;
      continue;
    }
    const auto c = compare_values(schema.fields[query.sort[i].field], a[i], b[i]);
    if (c != 0) return query.sort[i].descending ? -c : c;
  }
  const auto c = a_id.compare(b_id);
  return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

bool passes(const ListSchema& schema, const ListQuery& query, const std::function<FieldValue(size_t field)>& value_of) {
  for (const auto& filter : query.filters) {
    const auto value = value_of(filter.field);
    if (std::holds_alternative<std::monostate>(value)) return false;
    const auto& field = schema.fields[filter.field];
    const auto c = [&](const FieldValue& against) { return compare_values(field, value, against); };
    bool kept = false;
    switch (filter.op) {
      case ListFilter::Op::any:
        kept = std::any_of(filter.values.begin(), filter.values.end(), [&](const FieldValue& v) { return c(v) == 0; });
        break;
      case ListFilter::Op::gt:
        kept = c(filter.values.at(0)) > 0;
        break;
      case ListFilter::Op::gte:
        kept = c(filter.values.at(0)) >= 0;
        break;
      case ListFilter::Op::lt:
        kept = c(filter.values.at(0)) < 0;
        break;
      case ListFilter::Op::lte:
        kept = c(filter.values.at(0)) <= 0;
        break;
    }
    if (!kept) return false;
  }
  if (!query.q) return true;
  for (size_t i = 0; i < schema.fields.size(); ++i) {
    if (!schema.fields[i].text) continue;
    const auto value = value_of(i);
    if (const auto* text = std::get_if<std::string>(&value); text && fold(*text).find(*query.q) != std::string::npos) return true;
  }
  return false;
}

std::string cursor_of(const ListQuery& query, std::span<const FieldValue> key, const std::string& id) {
  json::array values;
  for (const auto& value : key) values.push_back(json_of(value));
  return encoding::base64url(json::to_bytes(json::object{{"s", query.shape}, {"k", std::move(values)}, {"i", id}}));
}

}  // namespace dannan::admin
