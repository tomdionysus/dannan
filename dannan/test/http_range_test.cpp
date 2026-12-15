//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

#include "dannan/http/range.h"

namespace dannan::http {
namespace {

using Ranges = std::vector<ByteRange>;
constexpr uint64_t largest = std::numeric_limits<uint64_t>::max();

std::optional<Ranges> of(std::string_view value, uint64_t length = 10000, size_t most = 64) { return parse_ranges(value, length, most); }

TEST(HttpRange, OneRangeIsGivenAsItsPlaceAndLength) {
  EXPECT_EQ(of("bytes=0-499"), (Ranges{{0, 500}}));
  EXPECT_EQ(of("bytes=500-999"), (Ranges{{500, 500}}));
  EXPECT_EQ(of("bytes=0-0"), (Ranges{{0, 1}}));
  EXPECT_EQ(of("bytes=9500-"), (Ranges{{9500, 500}}));
  EXPECT_EQ(of("bytes=-500"), (Ranges{{9500, 500}}));
  EXPECT_EQ(of("bytes=0009-0010"), (Ranges{{9, 2}}));
  EXPECT_EQ(of("BYTES = 1-2 "), (Ranges{{1, 2}}));
}

TEST(HttpRange, APositionPastTheEndMeansTheEnd) {
  EXPECT_EQ(of("bytes=9500-20000"), (Ranges{{9500, 500}}));
  EXPECT_EQ(of("bytes=-20000"), (Ranges{{0, 10000}}));
  EXPECT_EQ(of("bytes=9999-99999999999999999999999"), (Ranges{{9999, 1}}));
  EXPECT_EQ(of("bytes=-99999999999999999999999"), (Ranges{{0, 10000}}));
  // 2^64 and a little more, which would be 0 and 5 in 64 bits.
  EXPECT_EQ(of("bytes=5-18446744073709551616"), (Ranges{{5, 9995}}));
  EXPECT_EQ(of("bytes=-18446744073709551621"), (Ranges{{0, 10000}}));
  EXPECT_EQ(of("bytes=0-", largest), (Ranges{{0, largest}}));
  EXPECT_EQ(of("bytes=18446744073709551614-18446744073709551615", largest), (Ranges{{largest - 1, 1}}));
}

TEST(HttpRange, RangesThatCannotBeSatisfiedAreLeftOutAndNoneLeftIsEmpty) {
  EXPECT_EQ(of("bytes=0-99,20000-20100"), (Ranges{{0, 100}}));
  for (const auto* value : {"bytes=10000-10100", "bytes=10000-", "bytes=-0", "bytes=-000", "bytes=18446744073709551616-18446744073709551617"})
    EXPECT_EQ(of(value), Ranges{}) << value;
  EXPECT_EQ(of("bytes=0-0", 0), Ranges{});
  EXPECT_EQ(of("bytes=-0", 0), Ranges{});
}

TEST(HttpRange, TheLastBytesOfAnEmptyRepresentationAreAllOfIt) {
  EXPECT_EQ(of("bytes=-5", 0), std::nullopt);
  EXPECT_EQ(of("bytes=0-0,-5", 0), std::nullopt);
}

TEST(HttpRange, WhatIsNotARangeInBytesIsIgnoredWhole) {
  for (const auto* value :
       {"", "bytes", "bytes=", "bytes=,", "items=0-5", "bytes=abc", "bytes=5", "bytes=-", "bytes=a-5", "bytes=5-a", "bytes=-a", "bytes=1 -2", "bytes=+1-2",
        "bytes=1-2-3", "bytes=--1", "bytes=0-5,x", "bytes=500-400", "bytes=18446744073709551617-18446744073709551616"})
    EXPECT_EQ(of(value), std::nullopt) << value;
}

TEST(HttpRange, SeveralKeepTheOrderAskedAndEmptyItemsArePassedOver) {
  EXPECT_EQ(of("bytes=0-99,200-299"), (Ranges{{0, 100}, {200, 100}}));
  EXPECT_EQ(of("bytes=500-599,0-99"), (Ranges{{500, 100}, {0, 100}}));
  EXPECT_EQ(of("bytes=, 500-599 ,,\t0-99,"), (Ranges{{500, 100}, {0, 100}}));
}

TEST(HttpRange, RangesThatOverlapOrTouchAreJoinedInThePlaceOfTheFirst) {
  EXPECT_EQ(of("bytes=0-499,400-999"), (Ranges{{0, 1000}}));
  EXPECT_EQ(of("bytes=0-99,100-199"), (Ranges{{0, 200}}));
  EXPECT_EQ(of("bytes=0-99,101-199"), (Ranges{{0, 100}, {101, 99}}));
  EXPECT_EQ(of("bytes=0-999,100-199"), (Ranges{{0, 1000}}));
  EXPECT_EQ(of("bytes=600-699,0-9,400-499,500-599"), (Ranges{{400, 300}, {0, 10}}));
}

TEST(HttpRange, RangesThatComeToMoreThanThereIsAreIgnoredWhole) {
  EXPECT_EQ(of("bytes=0-4999,0-4999"), (Ranges{{0, 5000}}));
  EXPECT_EQ(of("bytes=0-4999,0-5000"), std::nullopt);
  EXPECT_EQ(of("bytes=0-,20000-"), (Ranges{{0, 10000}}));
  EXPECT_EQ(of("bytes=0-,0-,-1", largest), std::nullopt);
}

TEST(HttpRange, MoreThanTheBoundIsIgnoredWhole) {
  EXPECT_EQ(of("bytes=0-0,2-2", 10000, 2), (Ranges{{0, 1}, {2, 1}}));
  EXPECT_EQ(of("bytes=0-0,,2-2,", 10000, 2), (Ranges{{0, 1}, {2, 1}}));
  EXPECT_EQ(of("bytes=0-0,2-2,4-4", 10000, 2), std::nullopt);
  EXPECT_EQ(of("bytes=0-0,2-2,20000-", 10000, 2), std::nullopt);
  EXPECT_EQ(of("bytes=0-0", 10000, 0), std::nullopt);
}

}  // namespace
}  // namespace dannan::http
