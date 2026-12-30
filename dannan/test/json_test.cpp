//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// JSON through Boost.JSON, compiled once in libdannan (item 24's JSON half, in 0.11.0 for Lir's
// system topics): what Lir builds, objects of strings, int64 and uint64 kept apart, booleans and
// arrays, serialised to bytes; and a parse that never throws for bad input.

#include "dannan/json/json.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>

namespace dannan::json {
namespace {

std::string text_of(const std::vector<uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

TEST(Json, AnObjectOfTheKindsLirUsesSerialisesCompactlyInItsOrder) {
  object topic;
  topic["client"] = "sensor-7";
  topic["connected"] = true;
  topic["sessions"] = std::int64_t{-3};
  topic["bytes"] = std::uint64_t{42};
  topic["tags"] = array{"a", "b"};
  EXPECT_EQ(text_of(to_bytes(topic)), R"({"client":"sensor-7","connected":true,"sessions":-3,"bytes":42,"tags":["a","b"]})");
}

// A count above INT64_MAX stays a uint64, and a negative stays an int64, through bytes and back.
TEST(Json, Int64AndUint64StayApartThroughARoundTrip) {
  object counts;
  counts["big"] = std::numeric_limits<std::uint64_t>::max();
  counts["small"] = std::numeric_limits<std::int64_t>::min();
  const auto bytes = to_bytes(counts);
  const auto back = parse(std::span<const uint8_t>(bytes));
  ASSERT_TRUE(back.has_value());
  const auto& again = back->as_object();
  EXPECT_EQ(again.at("big").kind(), kind::uint64);
  EXPECT_EQ(again.at("big").as_uint64(), std::numeric_limits<std::uint64_t>::max());
  EXPECT_EQ(again.at("small").kind(), kind::int64);
  EXPECT_EQ(again.at("small").as_int64(), std::numeric_limits<std::int64_t>::min());
}

TEST(Json, AParseOfBadTextSaysWhyAndThrowsNothing) {
  std::string why;
  EXPECT_FALSE(parse(std::string_view(R"({"a":)"), &why).has_value());
  EXPECT_FALSE(why.empty());
  why.clear();
  // One text only: anything after it is refused.
  EXPECT_FALSE(parse(std::string_view(R"({"a":1} 2)"), &why).has_value());
  EXPECT_FALSE(why.empty());
  EXPECT_FALSE(parse(std::string_view("")).has_value());
}

TEST(Json, AParseReadsBytesAsText) {
  const std::string text = R"(["x",true,null,1.5])";
  const auto parsed = parse(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
  ASSERT_TRUE(parsed.has_value());
  const auto& items = parsed->as_array();
  ASSERT_EQ(items.size(), 4u);
  EXPECT_EQ(items[0].as_string(), "x");
  EXPECT_TRUE(items[1].as_bool());
  EXPECT_TRUE(items[2].is_null());
  EXPECT_DOUBLE_EQ(items[3].as_double(), 1.5);
}

// By default an integer past 64 bits is a double, as Boost.JSON makes it (Ilmarinen, 2026-12-23).
TEST(Json, AnIntegerPast64BitsIsADoubleByDefault) {
  const auto parsed = parse(std::string_view("18446744073709551616"), ParseOptions{});
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->kind(), kind::double_);
}

// A reader that must not lose digits refuses such an integer, and is told where it began.
TEST(Json, ARefusingParseSaysWhereAnIntegerPast64BitsBegan) {
  const ParseOptions refuse{.refuse_wide_integers = true};
  std::string why;
  EXPECT_FALSE(parse(std::string_view(R"({"a":[1,18446744073709551616]})"), refuse, &why).has_value());
  EXPECT_NE(why.find("outside 64 bits"), std::string::npos) << why;
  EXPECT_NE(why.find("byte 8"), std::string::npos) << why;
  why.clear();
  const std::string below = "-9223372036854775809";
  EXPECT_FALSE(parse(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(below.data()), below.size()), refuse, &why).has_value());
  EXPECT_NE(why.find("byte 0"), std::string::npos) << why;
  why.clear();
  EXPECT_FALSE(parse(std::string_view("[123456789012345678901234567890]"), refuse, &why).has_value());
  EXPECT_NE(why.find("byte 1"), std::string::npos) << why;
}

// The edges of int64 and uint64 are kept; a number spelt with a fraction or an exponent is a double
// by its own spelling, and digits in a string are text.
TEST(Json, ARefusingParseKeepsEverythingElse) {
  const ParseOptions refuse{.refuse_wide_integers = true};
  std::string why;
  const auto edges = parse(std::string_view("[18446744073709551615,-9223372036854775808,0,-0]"), refuse, &why);
  ASSERT_TRUE(edges.has_value()) << why;
  EXPECT_EQ(edges->as_array()[0].as_uint64(), std::numeric_limits<std::uint64_t>::max());
  EXPECT_EQ(edges->as_array()[1].as_int64(), std::numeric_limits<std::int64_t>::min());
  const auto others = parse(std::string_view(R"({"n":1e30,"f":123456789012345678901234.5,"s":"18446744073709551616\"9"})"), refuse, &why);
  ASSERT_TRUE(others.has_value()) << why;
  EXPECT_EQ(others->as_object().at("s").as_string(), "18446744073709551616\"9");
  // Bad text is still bad text, with its own why.
  why.clear();
  EXPECT_FALSE(parse(std::string_view(R"({"a":)"), refuse, &why).has_value());
  EXPECT_FALSE(why.empty());
}

std::string nested(size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); }

// Nesting is bounded at 32 by default, Boost.JSON's own figure, because a value's depth is the
// stack its destruction takes (the maintainer, 2026-12-30: an option, keep 32).
TEST(Json, NestingPast32IsRefusedByDefaultAndSaysSo) {
  std::string why;
  EXPECT_TRUE(parse(std::string_view(nested(32)), ParseOptions{}, &why).has_value()) << why;
  EXPECT_FALSE(parse(std::string_view(nested(33)), ParseOptions{}, &why).has_value());
  EXPECT_NE(why.find("deeper than 32"), std::string::npos) << why;
  EXPECT_FALSE(parse(std::string_view(nested(33))).has_value());
}

// A reader that needs more depth asks for it, and the bound it names is the one kept.
TEST(Json, AParseThatAsksForMoreDepthGetsExactlyThat) {
  const ParseOptions deep{.max_depth = 200};
  std::string why;
  const auto parsed = parse(std::string_view(nested(200)), deep, &why);
  ASSERT_TRUE(parsed.has_value()) << why;
  EXPECT_EQ(parsed->kind(), kind::array);
  EXPECT_FALSE(parse(std::string_view(nested(201)), deep, &why).has_value());
  EXPECT_NE(why.find("deeper than 200"), std::string::npos) << why;
  const ParseOptions both{.refuse_wide_integers = true, .max_depth = 40};
  EXPECT_TRUE(parse(std::string_view("[" + nested(39) + "]"), both, &why).has_value()) << why;
  EXPECT_FALSE(parse(std::string_view("[[18446744073709551616]]"), both, &why).has_value());
  EXPECT_NE(why.find("outside 64 bits"), std::string::npos) << why;
}

}  // namespace
}  // namespace dannan::json
