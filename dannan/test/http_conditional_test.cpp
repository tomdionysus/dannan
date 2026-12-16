//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Preconditions and the dates they are written in (0.16.0; TODO/2026-12-15-d2-conditionals.md, tests 1 to 5). The matrix and the
// field values are Aonbharr's cases, bound here by the same values. Exchange::serve's use of them is in
// http_representation_test.cpp.

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/http/conditional.h"

namespace dannan::http {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::system_clock;
using Fields = std::vector<std::pair<std::string, std::string>>;

Clock::time_point at(int year, unsigned month, unsigned day, Clock::duration time = {}) {
  return std::chrono::sys_days(std::chrono::year(year) / std::chrono::month(month) / std::chrono::day(day)) + time;
}

const std::string changed = "Sun, 06 Dec 2026 12:00:00 GMT";
const std::string before = "Sat, 05 Dec 2026 12:00:00 GMT";
const Clock::time_point now = at(2026, 12, 7, 12h);

Validators v1() {
  Validators out;
  out.etag = "\"v1\"";
  out.last_modified = at(2026, 12, 6, 12h);
  return out;
}

Precondition judge(Verb method, const Fields& fields, const std::optional<Validators>& current = v1()) {
  Request request;
  request.method(method);
  for (const auto& [name, value] : fields) request.insert(name, value);
  return evaluate(request, current, now);
}

// --- Preconditions ----------------------------------------------------------------------

// RFC 9110 13.2.2, its steps transcribed.
Precondition steps(bool reads, std::optional<bool> match, std::optional<bool> unmodified, std::optional<bool> none, std::optional<bool> modified) {
  if (match ? !*match : unmodified && !*unmodified) return Precondition::failed;
  if (none) return *none ? Precondition::proceed : reads ? Precondition::not_modified : Precondition::failed;
  return reads && modified && !*modified ? Precondition::not_modified : Precondition::proceed;
}

TEST(HttpConditional, EveryCombinationOfTheFourFieldsIsDecidedInTheRfcsOrder) {
  const std::optional<bool> values[] = {std::nullopt, true, false};
  size_t cases = 0;
  for (const auto method : {Verb::get, Verb::head, Verb::put})
    for (const auto a : values)
      for (const auto b : values)
        for (const auto c : values)
          for (const auto d : values) {
            Fields fields;
            if (a) fields.emplace_back("If-Match", *a ? "\"v1\"" : "\"v0\"");
            if (b) fields.emplace_back("If-Unmodified-Since", *b ? changed : before);
            if (c) fields.emplace_back("If-None-Match", *c ? "\"v0\"" : "\"v1\"");
            if (d) fields.emplace_back("If-Modified-Since", *d ? before : changed);
            std::string shown;
            for (const auto& [name, value] : fields) shown += name + ": " + value + "\n";
            EXPECT_EQ(judge(method, fields), steps(method != Verb::put, a, b, c, d)) << method << "\n" << shown;
            ++cases;
          }
  EXPECT_EQ(cases, 243u);
}

TEST(HttpConditional, TheFieldValuesAreReadAsTheRfcSays) {
  using enum Precondition;
  EXPECT_EQ(judge(Verb::get, {{"If-Match", "*"}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Match", "W/\"v1\""}}), failed);
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"v0\", \"v1\""}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-None-Match", "W/\"v1\""}}), not_modified);
  EXPECT_EQ(judge(Verb::put, {{"If-None-Match", "*"}}), failed);
  EXPECT_EQ(judge(Verb::head, {{"If-None-Match", "\"v1\""}}), not_modified);
  EXPECT_EQ(judge(Verb::put, {{"If-Modified-Since", changed}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", "yesterday"}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Unmodified-Since", "yesterday"}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Match", "\"v1\""}, {"If-Unmodified-Since", before}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-None-Match", "\"v0\""}, {"If-Modified-Since", changed}}), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Match", "\"v0\""}, {"If-None-Match", "\"v1\""}}), failed);
}

TEST(HttpConditional, AResourceThatIsNotThereMatchesNothingAndItsDatesAreIgnored) {
  using enum Precondition;
  EXPECT_EQ(judge(Verb::put, {{"If-None-Match", "*"}}, std::nullopt), proceed);
  EXPECT_EQ(judge(Verb::put, {{"If-None-Match", "\"v1\""}}, std::nullopt), proceed);
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "*"}}, std::nullopt), failed);
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"v1\""}}, std::nullopt), failed);
  EXPECT_EQ(judge(Verb::put, {{"If-Unmodified-Since", before}}, std::nullopt), proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", changed}}, std::nullopt), proceed);
}

TEST(HttpConditional, MethodsThatReadNoRepresentationHaveNoPreconditions) {
  for (const auto method : {Verb::connect, Verb::options, Verb::trace}) EXPECT_EQ(judge(method, {{"If-Match", "\"v0\""}}), Precondition::proceed) << method;
}

// Whether `lines` of If-None-Match, or of If-Match, have the tag.
bool weakly(const std::vector<std::string>& lines, const Validators& current) {
  Fields fields;
  for (const auto& line : lines) fields.emplace_back("If-None-Match", line);
  return judge(Verb::get, fields, current) == Precondition::not_modified;
}
bool strongly(const std::vector<std::string>& lines, const Validators& current) {
  Fields fields;
  for (const auto& line : lines) fields.emplace_back("If-Match", line);
  return judge(Verb::get, fields, current) == Precondition::proceed;
}

TEST(HttpConditional, SeveralLinesAreOneListAndATagMayHoldAComma) {
  for (const auto& has : {weakly, strongly}) {
    EXPECT_TRUE(has({"\"v0\"", "\"v1\""}, v1()));
    EXPECT_TRUE(has({"\"v0\" ,\t\"v1\" , \"v2\""}, v1()));
    EXPECT_TRUE(has({", ,\"v1\","}, v1()));
    EXPECT_FALSE(has({"\"v0\"", "\"v2\""}, v1()));
    auto comma = v1();
    comma.etag = "\"a,b\"";
    EXPECT_TRUE(has({"\"a\", \"a,b\""}, comma));
    EXPECT_FALSE(has({"\"a\", \"b\""}, comma));
    // Inside a longer tag is not the tag.
    EXPECT_FALSE(has({"\"a,\"v1\",b\""}, comma));
    auto high = v1();
    high.etag = "\"\xC3\xA9!\"";
    EXPECT_TRUE(has({"\"\xC3\xA9!\""}, high));
    auto empty = v1();
    empty.etag = "\"\"";
    EXPECT_TRUE(has({"\"\""}, empty));
  }
}

TEST(HttpConditional, AWeakTagOnEitherSideMatchesWeaklyAlone) {
  auto weak = v1();
  weak.weak = true;
  EXPECT_TRUE(weakly({"\"v1\""}, weak));
  EXPECT_TRUE(weakly({"W/\"v1\""}, weak));
  EXPECT_FALSE(strongly({"\"v1\""}, weak));
  EXPECT_FALSE(strongly({"W/\"v1\""}, weak));
  // A resource with no tag is still there.
  Validators none;
  EXPECT_FALSE(weakly({"\"v1\""}, none));
  EXPECT_FALSE(strongly({"\"v1\""}, none));
  EXPECT_TRUE(weakly({"*"}, none));
  EXPECT_TRUE(strongly({"*"}, none));
}

TEST(HttpConditional, WhatIsNotATagMatchesNothing) {
  for (const std::string value :
       {"", "v1", "\"v1", "v1\"", "w/\"v1\"", "W/ \"v1\"", "\"v1\"x", "\"v1\" \"v1\"", "*, \"v0\"", "\"v0\", *", "*, *", "W/*", "W/", "\"v 1\"", "**"}) {
    SCOPED_TRACE(value);
    EXPECT_FALSE(weakly({value}, v1()));
    EXPECT_FALSE(strongly({value}, v1()));
  }
  EXPECT_FALSE(weakly({"*", "\"v0\""}, v1()));
  // What is malformed does not hide a tag beside it.
  EXPECT_TRUE(weakly({"v0, \"v1\""}, v1()));
}

// A client that read the gzip form has its tag, and writes back with it: it is of the same version as the plain one (D5's ruling).
TEST(HttpConditional, AWriteTakesTheGzipFormsTagForThePlainOne) {
  using enum Precondition;
  for (const auto method : {Verb::put, Verb::post, Verb::patch, Verb::delete_}) {
    SCOPED_TRACE(method);
    EXPECT_EQ(judge(method, {{"If-Match", "\"v1-gzip-1.3.1-6\""}}), proceed);
    // Another node's zlib and another level.
    EXPECT_EQ(judge(method, {{"If-Match", "\"v0\", \"v1-gzip-1.2.13.f-9\""}}), proceed);
    EXPECT_EQ(judge(method, {{"If-None-Match", "\"v1-gzip-1.3.1-6\""}}), failed);
    // A stale one.
    EXPECT_EQ(judge(method, {{"If-Match", "\"v0-gzip-1.3.1-6\""}}), failed);
    EXPECT_EQ(judge(method, {{"If-None-Match", "\"v0-gzip-1.3.1-6\""}}), proceed);
    EXPECT_EQ(judge(method, {{"If-Match", "\"v1-gzip-1.3.1-6\""}}, std::nullopt), failed);
  }
  auto weak = v1();
  weak.weak = true;
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"v1-gzip-1.3.1-6\""}}, weak), failed);
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "W/\"v1-gzip-1.3.1-6\""}}), failed);
  EXPECT_EQ(judge(Verb::put, {{"If-None-Match", "W/\"v1-gzip-1.3.1-6\""}}, weak), failed);
}

TEST(HttpConditional, AReadTellsTheGzipFormsTagFromThePlainOne) {
  EXPECT_FALSE(strongly({"\"v1-gzip-1.3.1-6\""}, v1()));
  EXPECT_FALSE(weakly({"\"v1-gzip-1.3.1-6\""}, v1()));
  EXPECT_EQ(judge(Verb::head, {{"If-None-Match", "\"v1-gzip-1.3.1-6\""}}), Precondition::proceed);
}

// Only what Dannan itself adds is taken off, and once.
TEST(HttpConditional, AWriteTakesNoOtherTagForThePlainOne) {
  for (const std::string tag : {"v1-gzip--6", "v1-gzip-1.3.1-", "v1-gzip-1.3.1", "v1-gzip-1.3.1-10", "v1-gzip-1.3.1-x", "v1-gzip-1.3.1-6x", "v1-br-1.3.1-6",
                                "v1-GZIP-1.3.1-6", "v1-gzip-1.3_1-6", "v1-gzip", "v1gzip-1.3.1-6", "v1-gzip-1.3.1-6-gzip-1.3.1-6", "v11-gzip-1.3.1-6"}) {
    EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"" + tag + "\""}}), Precondition::failed) << tag;
  }
  // A caller's own tag of that shape is compared as it is first.
  auto shaped = v1();
  shaped.etag = "\"v1-gzip-1.3.1-6\"";
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"v1-gzip-1.3.1-6\""}}, shaped), Precondition::proceed);
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"v1\""}}, shaped), Precondition::failed);
  auto empty = v1();
  empty.etag = "\"\"";
  EXPECT_EQ(judge(Verb::put, {{"If-Match", "\"-gzip-1.3.1-6\""}}, empty), Precondition::proceed);
}

// An empty field is still there, so the date beside it is not looked at.
TEST(HttpConditional, AnEmptyListStillStandsBeforeItsDate) {
  EXPECT_EQ(judge(Verb::get, {{"If-None-Match", ""}, {"If-Modified-Since", changed}}), Precondition::proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Match", ""}, {"If-Unmodified-Since", changed}}), Precondition::failed);
}

TEST(HttpConditional, TimesCompareToTheSecondAndAFieldSentTwiceIsIgnored) {
  auto part = v1();
  *part.last_modified += 999ms;
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", changed}}, part), Precondition::not_modified);
  EXPECT_EQ(judge(Verb::put, {{"If-Unmodified-Since", changed}}, part), Precondition::proceed);
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", changed}, {"If-Modified-Since", changed}}), Precondition::proceed);
  EXPECT_EQ(judge(Verb::put, {{"If-Unmodified-Since", before}, {"If-Unmodified-Since", before}}), Precondition::proceed);
  auto untimed = v1();
  untimed.last_modified.reset();
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", changed}}, untimed), Precondition::proceed);
  EXPECT_EQ(judge(Verb::put, {{"If-Unmodified-Since", before}}, untimed), Precondition::proceed);
}

// --- Dates ------------------------------------------------------------------------------

TEST(HttpConditional, ATimeIsWrittenAsAnHttpDate) {
  EXPECT_EQ(http_date(at(1994, 11, 6, 8h + 49min + 37s)), "Sun, 06 Nov 1994 08:49:37 GMT");
  EXPECT_EQ(http_date(at(2024, 2, 29, 23h + 59min + 59s + 999ms)), "Thu, 29 Feb 2024 23:59:59 GMT");
  EXPECT_EQ(http_date(at(1970, 1, 1, 0ms)), "Thu, 01 Jan 1970 00:00:00 GMT");
  EXPECT_EQ(http_date(at(1970, 1, 1, -1ms)), "Wed, 31 Dec 1969 23:59:59 GMT");
}

TEST(HttpConditional, EachOfTheThreeFormsIsRead) {
  const auto there = at(1994, 11, 6, 8h + 49min + 37s);
  EXPECT_EQ(parse_http_date("Sun, 06 Nov 1994 08:49:37 GMT", now), there);
  EXPECT_EQ(parse_http_date("Sunday, 06-Nov-94 08:49:37 GMT", now), there);
  EXPECT_EQ(parse_http_date("Sun Nov  6 08:49:37 1994", now), there);
  EXPECT_EQ(parse_http_date("Wed Nov 16 08:49:37 1994", now), at(1994, 11, 16, 8h + 49min + 37s));
  // The day's name carries nothing.
  EXPECT_EQ(parse_http_date("Mon, 06 Nov 1994 08:49:37 GMT", now), there);
  EXPECT_EQ(parse_http_date("Thu, 29 Feb 2024 00:00:00 GMT", now), at(2024, 2, 29));
  EXPECT_EQ(parse_http_date("Sat, 31 Dec 2016 23:59:60 GMT", now), at(2017, 1, 1));
}

TEST(HttpConditional, EveryMonthIsRead) {
  const std::vector<std::string> names{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  for (unsigned i = 0; i < names.size(); ++i) EXPECT_EQ(parse_http_date("Sun, 06 " + names[i] + " 2026 00:00:00 GMT", now), at(2026, i + 1, 6)) << names[i];
}

TEST(HttpConditional, WhatIsNotOneOfThemIsNoDate) {
  for (const std::string text : {"",
                                 "Su",
                                 "Sun",
                                 "yesterday",
                                 "Sun, ",
                                 "sun, 06 Nov 1994 08:49:37 GMT",
                                 "Sun, 6 Nov 1994 08:49:37 GMT",
                                 "Sun, 06 nov 1994 08:49:37 GMT",
                                 "Sun, 06 Nov 94 08:49:37 GMT",
                                 "Sun, 06 Nov 1994 8:49:37 GMT",
                                 "Sun, 06 Nov 1994 08:49 GMT",
                                 "Sun, 06 Nov 1994 08:49:37",
                                 "Sun, 06 Nov 1994 08:49:37 UTC",
                                 "Sun, 06 Nov 1994 08:49:37 GMT ",
                                 " Sun, 06 Nov 1994 08:49:37 GMT",
                                 "Sun,06 Nov 1994 08:49:37 GMT",
                                 "Sun, 00 Nov 1994 08:49:37 GMT",
                                 "Sun, 31 Nov 1994 08:49:37 GMT",
                                 "Sun, 29 Feb 2026 08:49:37 GMT",
                                 "Sun, 06 Nov 1994 24:00:00 GMT",
                                 "Sun, 06 Nov 1994 08:60:37 GMT",
                                 "Sun, 06 Nov 1994 08:49:61 GMT",
                                 "Sun, 06-Nov-94 08:49:37 GMT",
                                 "Sunday, 06-Nov-1994 08:49:37 GMT",
                                 "Sunday, 06 Nov 94 08:49:37 GMT",
                                 "Sunday, 31-Nov-94 08:49:37 GMT",
                                 "Sunday, 06-Nov-94 08:49:37",
                                 "Sun Nov 6 08:49:37 1994",
                                 "Sun Nov 06 08:49:37 94",
                                 "Sun Nov  6 08:49:37 1994 GMT",
                                 "Sun Nov  0 08:49:37 1994"})
    EXPECT_FALSE(parse_http_date(text, now)) << text;
}

// RFC 9110 5.6.7: a date that appears to be more than 50 years ahead is the latest past year with its digits.
TEST(HttpConditional, AYearOfTwoDigitsIsTheLatestNotMoreThanFiftyYearsAhead) {
  const auto there = [](const std::string& year, Clock::time_point when, const std::string& day = "07-Dec-", const std::string& time = " 12:00:00 GMT") {
    return parse_http_date("Monday, " + day + year + time, when);
  };
  EXPECT_EQ(there("26", now), at(2026, 12, 7, 12h));
  EXPECT_EQ(there("76", now), at(2076, 12, 7, 12h));
  EXPECT_EQ(there("76", now, "07-Dec-", " 12:00:01 GMT"), at(1976, 12, 7, 12h + 1s));
  EXPECT_EQ(there("77", now), at(1977, 12, 7, 12h));
  EXPECT_EQ(there("00", now), at(2000, 12, 7, 12h));
  // Either side of a century's end the digits mean the same years.
  for (const auto when : {at(1999, 12, 31, 24h - 1s), at(2000, 1, 1)}) {
    EXPECT_EQ(there("99", when), at(1999, 12, 7, 12h));
    EXPECT_EQ(there("00", when), at(2000, 12, 7, 12h));
    EXPECT_EQ(there("49", when), at(2049, 12, 7, 12h));
    EXPECT_EQ(there("50", when), at(1950, 12, 7, 12h));
  }
  // The 29th of February is of the year chosen, leap or not.
  EXPECT_EQ(there("00", now, "29-Feb-"), at(2000, 2, 29, 12h));
  EXPECT_FALSE(there("00", at(2060, 1, 1), "29-Feb-"));
}

// The clock's first moment is later than its day's midnight, which the clock cannot hold.
TEST(HttpConditional, TheFirstAndLastTimesTheClockHoldsAreWritten) {
  EXPECT_EQ(http_date(Clock::time_point::min()), "Tue, 21 Sep 1677 00:12:43 GMT");
  EXPECT_EQ(http_date(Clock::time_point::max()), "Fri, 11 Apr 2262 23:47:16 GMT");
  // A two-digit year is read against a `now` as early.
  EXPECT_EQ(parse_http_date("Monday, 06-Nov-80 08:49:37 GMT", Clock::time_point::min()), at(1680, 11, 6, 8h + 49min + 37s));
}

TEST(HttpConditional, ATimeTheClockCannotHoldIsTheNearestItCan) {
  const auto far = parse_http_date("Fri, 31 Dec 9999 23:59:59 GMT", now);
  const auto old = parse_http_date("Sat, 01 Jan 0000 00:00:00 GMT", now);
  ASSERT_TRUE(far && old);
  EXPECT_GT(*far, at(2200, 1, 1));
  EXPECT_LT(*old, at(1700, 1, 1));
  EXPECT_EQ(judge(Verb::get, {{"If-Modified-Since", "Fri, 31 Dec 9999 23:59:59 GMT"}}), Precondition::not_modified);
  EXPECT_EQ(judge(Verb::put, {{"If-Unmodified-Since", "Sat, 01 Jan 0000 00:00:00 GMT"}}), Precondition::failed);
}

}  // namespace
}  // namespace dannan::http
