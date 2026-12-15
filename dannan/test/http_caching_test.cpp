//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The fields that tell a cache what it may do (0.16.0; TODO/2026-12-15-d2-conditionals.md, test 8).

#include <gtest/gtest.h>

#include <chrono>
#include <string>

#include "dannan/http/caching.h"

namespace dannan::http {
namespace {

using namespace std::chrono_literals;

TEST(HttpCaching, EachDirectiveIsWrittenAloneAndNoneIsNothing) {
  EXPECT_EQ(CacheControl{}.text(), "");
  const auto with = [](auto set) {
    CacheControl out;
    set(out);
    return out.text();
  };
  EXPECT_EQ(with([](auto& c) { c.is_public = true; }), "public");
  EXPECT_EQ(with([](auto& c) { c.is_private = true; }), "private");
  EXPECT_EQ(with([](auto& c) { c.no_cache = true; }), "no-cache");
  EXPECT_EQ(with([](auto& c) { c.no_store = true; }), "no-store");
  EXPECT_EQ(with([](auto& c) { c.must_revalidate = true; }), "must-revalidate");
  EXPECT_EQ(with([](auto& c) { c.no_transform = true; }), "no-transform");
  EXPECT_EQ(with([](auto& c) { c.immutable = true; }), "immutable");
  EXPECT_EQ(with([](auto& c) { c.max_age = 60s; }), "max-age=60");
  EXPECT_EQ(with([](auto& c) { c.s_maxage = 61s; }), "s-maxage=61");
  EXPECT_EQ(with([](auto& c) { c.stale_while_revalidate = 62s; }), "stale-while-revalidate=62");
  EXPECT_EQ(with([](auto& c) { c.stale_if_error = 63s; }), "stale-if-error=63");
}

TEST(HttpCaching, AllOfThemAreOneListAndATimeBelowNothingIsNothing) {
  CacheControl all{true, true, true, true, true, true, true, 0s, -5s, 1h, 24h};
  EXPECT_EQ(all.text(),
            "public, private, no-cache, no-store, must-revalidate, no-transform, immutable, max-age=0, s-maxage=0, "
            "stale-while-revalidate=3600, stale-if-error=86400");
}

TEST(HttpCaching, VaryHasEachFieldOnceWhateverItsCase) {
  Headers headers;
  add_vary(headers, "");
  EXPECT_EQ(headers.count("Vary"), 0u);
  add_vary(headers, "Origin");
  add_vary(headers, "origin");
  add_vary(headers, "Accept-Encoding, ORIGIN");
  EXPECT_EQ(headers["Vary"], "Origin, Accept-Encoding");
  headers.insert("Vary", "Accept");
  add_vary(headers, "Accept-Encoding");
  EXPECT_EQ(headers.count("Vary"), 1u);
  EXPECT_EQ(headers["Vary"], "Origin, Accept-Encoding, Accept");
}

TEST(HttpCaching, AStarInVaryStandsAloneWhicheverCameFirst) {
  Headers after;
  add_vary(after, "Origin");
  add_vary(after, "*");
  EXPECT_EQ(after["Vary"], "*");
  add_vary(after, "Accept");
  EXPECT_EQ(after["Vary"], "*");
}

TEST(HttpCaching, AgeIsWholeSecondsAndNeverBelowNothing) {
  Headers headers;
  set_age(headers, 90s);
  EXPECT_EQ(headers["Age"], "90");
  set_age(headers, -1s);
  EXPECT_EQ(headers["Age"], "0");
  EXPECT_EQ(headers.count("Age"), 1u);
}

}  // namespace
}  // namespace dannan::http
