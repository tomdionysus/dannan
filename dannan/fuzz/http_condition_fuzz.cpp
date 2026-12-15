//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A request's preconditions, as any client may send them: lists of tags and dates in three forms. Nothing throws, what has no tag
// and no time is never 304 but by "*", and a date read is the one its own writing gives. The first byte picks the method, the first
// line is a date, and each line after is one of the four fields in turn.

#include <chrono>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/http/conditional.h"

namespace dannan::fuzz {
namespace {

void judge(std::span<const uint8_t> data) {
  if (data.empty() || data.size() > 4096) return;
  const auto now = std::chrono::system_clock::time_point(std::chrono::sys_days(std::chrono::year(2026) / 12 / 7));
  const http::Verb methods[] = {http::Verb::get, http::Verb::head, http::Verb::put};
  const std::string text(data.begin() + 1, data.end());
  std::vector<std::string> lines;
  for (size_t from = 0; from <= text.size();) {
    const auto end = std::min(text.find('\n', from), text.size());
    lines.push_back(text.substr(from, end - from));
    from = end + 1;
  }
  if (const auto at = http::parse_http_date(lines[0], now); at && http::parse_http_date(http::http_date(*at), now) != at)
    throw std::logic_error("a date is not the one its own writing gives");

  const char* const names[] = {"If-Match", "If-None-Match", "If-Modified-Since", "If-Unmodified-Since"};
  http::Request request;
  request.method(methods[data[0] % 3]);
  bool star = false;
  for (size_t i = 1; i < lines.size(); ++i) {
    request.insert(names[(i - 1) % 4], lines[i]);
    star = star || lines[i].find('*') != std::string::npos;
  }
  http::Validators current;
  if (http::evaluate(request, current, now) == http::Precondition::not_modified && !star) throw std::logic_error("304 with nothing to compare");
  current.etag = "\"v1\"";
  current.last_modified = now - std::chrono::hours(24);
  (void)http::evaluate(request, current, now);
  current.weak = true;
  (void)http::evaluate(request, current, now);
  (void)http::evaluate(request, std::nullopt, now);
}

const Registration http_condition("http_condition", judge, [] {
  std::vector<std::vector<uint8_t>> out;
  for (const std::string seed : {"0Sun, 06 Nov 1994 08:49:37 GMT\n\"v0\", W/\"v1\"\n*\nSun, 06 Dec 2026 12:00:00 GMT\nSun, 06 Dec 2026 12:00:00 GMT",
                                 "1Sunday, 06-Nov-94 08:49:37 GMT\n*\n\"a,b\" , \"v1\"", "2Sun Nov  6 08:49:37 1994\n\n\"v1\"\nSunday, 06-Dec-26 12:00:00 GMT"})
    out.emplace_back(seed.begin(), seed.end());
  return out;
});

}  // namespace
}  // namespace dannan::fuzz
