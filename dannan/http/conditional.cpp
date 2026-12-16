//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/conditional.h"

#include <algorithm>
#include <array>
#include <iterator>

#include "dannan/http/gzip_form.h"
#include "dannan/http/head.h"

namespace dannan::http {

namespace {

namespace bhttp = boost::beast::http;
using std::chrono::seconds;
using Clock = std::chrono::system_clock;
using Seconds = std::chrono::sys_seconds;

constexpr std::array<std::string_view, 7> days{"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr std::array<std::string_view, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// --- Dates ------------------------------------------------------------------------------

// Takes a date's parts off the front of what is left; the first that is not there fails the whole.
struct Cursor {
  std::string_view left;
  bool ok = true;

  void literal(std::string_view text) {
    ok = ok && left.starts_with(text);
    if (ok) left.remove_prefix(text.size());
  }
  int digits(size_t count) {
    int out = 0;
    for (size_t i = 0; i < count; ++i) {
      ok = ok && !left.empty() && left.front() >= '0' && left.front() <= '9';
      if (!ok) return 0;
      out = out * 10 + (left.front() - '0');
      left.remove_prefix(1);
    }
    return out;
  }
  unsigned month() {
    const auto found = std::find(months.begin(), months.end(), left.substr(0, 3));
    ok = ok && found != months.end();
    if (!ok) return 0;
    left.remove_prefix(3);
    return static_cast<unsigned>(std::distance(months.begin(), found)) + 1;
  }
  // Within the day. A leap second, 60, is the second after 59.
  seconds time() {
    const int hour = digits(2);
    literal(":");
    const int minute = digits(2);
    literal(":");
    const int second = digits(2);
    ok = ok && hour < 24 && minute < 60 && second <= 60;
    return std::chrono::hours(hour) + std::chrono::minutes(minute) + seconds(second);
  }
};

std::optional<Seconds> time_of(int year, unsigned month, unsigned day, seconds within) {
  const std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month(month), std::chrono::day(day)};
  if (!date.ok()) return std::nullopt;
  return std::chrono::sys_days(date) + within;
}

// The latest year ending in `digits` that puts the date no more than 50 years after `now`.
std::optional<Seconds> recent(int digits, unsigned month, unsigned day, seconds within, Clock::time_point now) {
  const Seconds whole = std::chrono::floor<seconds>(now);
  const auto today = std::chrono::floor<std::chrono::days>(whole);
  const auto ahead = std::chrono::year_month_day(today) + std::chrono::years(50);
  // The 29th of February in a year without one is the 1st of March.
  const Seconds limit = std::chrono::sys_days(ahead) + (whole - today);
  const int last = static_cast<int>(ahead.year());
  int year = last - last % 100 + digits;
  if (year > last) year -= 100;
  const std::chrono::sys_days placed{std::chrono::year(year) / std::chrono::month(month) / std::chrono::day(day)};
  if (placed + within > limit) year -= 100;
  return time_of(year, month, day, within);
}

std::optional<Seconds> parsed(std::string_view text, std::optional<Clock::time_point> now) {
  const auto weekday = std::find_if(days.begin(), days.end(), [text](std::string_view day) { return text.starts_with(day.substr(0, 3)); });
  if (weekday == days.end()) return std::nullopt;
  Cursor at{text};
  std::optional<Seconds> out;
  if (text.substr(3).starts_with(", ")) {  // Sun, 06 Nov 1994 08:49:37 GMT
    at.left.remove_prefix(5);
    const auto day = static_cast<unsigned>(at.digits(2));
    at.literal(" ");
    const auto month = at.month();
    at.literal(" ");
    const int year = at.digits(4);
    at.literal(" ");
    const auto within = at.time();
    at.literal(" GMT");
    if (at.ok) out = time_of(year, month, day, within);
  } else if (text.substr(3).starts_with(" ")) {  // Sun Nov  6 08:49:37 1994
    at.left.remove_prefix(4);
    const auto month = at.month();
    at.literal(" ");
    const bool padded = at.left.starts_with(" ");
    if (padded) at.literal(" ");
    const auto day = static_cast<unsigned>(at.digits(padded ? 1 : 2));
    at.literal(" ");
    const auto within = at.time();
    at.literal(" ");
    const int year = at.digits(4);
    if (at.ok) out = time_of(year, month, day, within);
  } else {  // Sunday, 06-Nov-94 08:49:37 GMT
    at.literal(*weekday);
    at.literal(", ");
    const auto day = static_cast<unsigned>(at.digits(2));
    at.literal("-");
    const auto month = at.month();
    at.literal("-");
    const int year = at.digits(2);
    at.literal(" ");
    const auto within = at.time();
    at.literal(" GMT");
    if (at.ok && now) out = recent(year, month, day, within, *now);
  }
  return at.ok && at.left.empty() ? out : std::nullopt;
}

// --- Preconditions ----------------------------------------------------------------------

// Whether the field's tags, over every line of it, have `current`'s. `*` alone matches whatever there is. A write is of every form of
// the resource, so the tag of its gzip form, which a client was given with it, is then the plain one's.
bool matches(const Request& request, bhttp::field name, const std::optional<Validators>& current, bool strongly, bool reads) {
  if (!current) return false;
  const auto range = request.equal_range(name);
  size_t items = 0;
  bool any = false;
  bool found = false;
  for (auto field = range.first; field != range.second; ++field) {
    std::string_view left = field->value();
    while (!left.empty()) {
      left = detail::trimmed(left);
      const bool weak = left.starts_with("W/");
      if (weak) left.remove_prefix(2);
      // A tag may hold a comma, so its end is found before the item's.
      size_t length = 0;
      if (left.starts_with('"')) {
        const auto close = std::find_if(left.begin() + 1, left.end(), [](char c) {
          const auto byte = static_cast<unsigned char>(c);
          return byte <= 0x20 || byte == '"' || byte == 0x7F;
        });
        if (close != left.end() && *close == '"') length = static_cast<size_t>(close - left.begin()) + 1;
      }
      const auto tag = left.substr(0, length);
      left.remove_prefix(length);
      const auto comma = left.find(',');
      const auto after = detail::trimmed(left.substr(0, comma));
      left = comma == std::string_view::npos ? std::string_view{} : left.substr(comma + 1);
      if (!weak && tag.empty() && after.empty()) continue;
      ++items;
      if (!weak && tag.empty() && after == "*") any = true;
      if (tag.empty() || !after.empty() || (strongly && (weak || current->weak)) || !current->etag) continue;
      if (current->etag == tag || (!reads && current->etag == detail::plain_tag(tag))) found = true;
    }
  }
  return found || (any && items == 1);
}

// The field's time when it is one to judge by: sent once, and a date.
std::optional<Seconds> since(const Request& request, bhttp::field name, std::optional<Clock::time_point> now) {
  if (request.count(name) != 1) return std::nullopt;
  return parsed(detail::trimmed(request[name]), now);
}

}  // namespace

std::string http_date(Clock::time_point at) {
  // In seconds throughout: the midnight before the clock's first moment is more than its own unit can count.
  const Seconds whole = std::chrono::floor<seconds>(at);
  const auto day = std::chrono::floor<std::chrono::days>(whole);
  const std::chrono::year_month_day date(day);
  const std::chrono::hh_mm_ss time(whole - day);
  const auto padded = [](long long value, size_t width) {
    auto out = std::to_string(value);
    if (out.size() < width) out.insert(0, width - out.size(), '0');
    return out;
  };
  return std::string(days[std::chrono::weekday(day).c_encoding()].substr(0, 3)) + ", " + padded(static_cast<unsigned>(date.day()), 2) + " " +
         std::string(months[static_cast<unsigned>(date.month()) - 1]) + " " + padded(static_cast<int>(date.year()), 4) + " " + padded(time.hours().count(), 2) +
         ":" + padded(time.minutes().count(), 2) + ":" + padded(time.seconds().count(), 2) + " GMT";
}

std::optional<Clock::time_point> parse_http_date(std::string_view text, Clock::time_point now) {
  const auto at = parsed(text, now);
  if (!at) return std::nullopt;
  // Whole seconds inside what the clock's own unit can count.
  const auto least = std::chrono::ceil<seconds>(Clock::time_point::min());
  const auto most = std::chrono::floor<seconds>(Clock::time_point::max());
  return std::clamp(*at, least, most);
}

Precondition detail::evaluate(const Request& request, const std::optional<Validators>& current, std::optional<Clock::time_point> now) {
  const auto method = request.method();
  if (method == Verb::connect || method == Verb::options || method == Verb::trace) return Precondition::proceed;
  const bool reads = method == Verb::get || method == Verb::head;
  std::optional<Seconds> changed;
  if (current && current->last_modified) changed = std::chrono::floor<seconds>(*current->last_modified);

  if (request.count(bhttp::field::if_match) > 0) {
    if (!matches(request, bhttp::field::if_match, current, true, reads)) return Precondition::failed;
  } else if (changed) {
    if (const auto date = since(request, bhttp::field::if_unmodified_since, now); date && *changed > *date) return Precondition::failed;
  }
  if (request.count(bhttp::field::if_none_match) > 0) {
    if (matches(request, bhttp::field::if_none_match, current, false, reads)) return reads ? Precondition::not_modified : Precondition::failed;
  } else if (changed && reads) {
    if (const auto date = since(request, bhttp::field::if_modified_since, now); date && *changed <= *date) return Precondition::not_modified;
  }
  return Precondition::proceed;
}

bool detail::range_stands(const Request& request, const Validators& current, std::optional<Clock::time_point> now) {
  if (request.count(bhttp::field::if_range) == 0) return true;
  if (current.etag && !current.weak && request.count(bhttp::field::if_range) == 1 && detail::trimmed(request[bhttp::field::if_range]) == *current.etag)
    return true;
  const auto date = since(request, bhttp::field::if_range, now);
  return date && current.last_modified && *date == std::chrono::floor<seconds>(*current.last_modified);
}

Precondition evaluate(const Request& request, const std::optional<Validators>& current, Clock::time_point now) {
  return detail::evaluate(request, current, std::optional(now));
}

}  // namespace dannan::http
