//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Names and their numbers, from the wire spec, section 4 ("Hosted types from wire 4").

#include "dannan/contract/names.h"

#include <gtest/gtest.h>
#include <openssl/sha.h>

#include <array>
#include <stdexcept>
#include <string>
#include <utility>

namespace dannan::contract {
namespace {

uint64_t by_openssl(const std::string& name) {
  std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
  SHA256(reinterpret_cast<const unsigned char*>(name.data()), name.size(), digest.data());
  uint64_t out = 0;
  for (size_t i = 0; i < 8; ++i) out = out << 8 | digest[i];
  return out;
}

std::string refusal(NameTable& table, const std::string& name) {
  try {
    table.add(name);
  } catch (const std::invalid_argument& error) {
    return error.what();
  }
  return "";
}

// A number is a compile-time constant, so it can be a case label.
static_assert(name_number("dagda/put") == 0xb1d0801dcb80cc2f);

TEST(Names, TheSpecsVectors) {
  const std::pair<const char*, uint64_t> vectors[] = {
      {"dagda/put", 0xb1d0801dcb80cc2f}, {"dagda/put_reply", 0xd21f0c7ef3275406},
      {"Dagda/put", 0x1d1819cf20ece0bf}, {"mimir/part/3", 0x36b6f31810582a27},
      {"a/b", 0xc14cddc033f64b9d},       {"example/a-message-whose-name-is-longer-than-one-sha-256-block-of-64-bytes", 0x06c68aef6e829c95},
  };
  for (const auto& [name, number] : vectors) EXPECT_EQ(name_number(name), number) << name;
}

// Every length over three blocks: the padding's edges (55, 56, 63, 64 bytes) are among them.
TEST(Names, TheNumberIsOpenSslsSha256AtEveryLength) {
  std::string name = "a/b";
  while (name.size() < 200) {
    EXPECT_EQ(name_number(name), by_openssl(name)) << name.size();
    name.push_back(static_cast<char>('!' + name.size() % 94));
  }
}

TEST(Names, AWellFormedNameIsASystemASlashAndAMessageInPrintableAscii) {
  for (const auto* name : {"a/b", "mimir/part/3", "a//", "!/~", "Dagda/put"}) EXPECT_TRUE(well_formed_name(name)) << name;
  for (const auto* name : {"", "/", "a", "a/", "/b", "a b/c", "a/b c", "a/b\n", "a/\x7f", "a/\xc3\xa9"}) EXPECT_FALSE(well_formed_name(name)) << name;
  EXPECT_FALSE(well_formed_name(std::string("a/b\0", 4)));
  // Any byte outside 0x21 to 0x7e, and none inside it.
  for (int byte = 0; byte < 256; ++byte) EXPECT_EQ(well_formed_name(std::string("a/") + static_cast<char>(byte)), byte >= 0x21 && byte <= 0x7e) << byte;
  EXPECT_TRUE(well_formed_name("a/" + std::string(100'000, 'x')));  // no length limit
}

TEST(Names, AMalformedNameHasNoNumber) {
  EXPECT_THROW(name_number("put"), std::invalid_argument);
  EXPECT_THROW(name_number(""), std::invalid_argument);
}

TEST(Names, ANumberIsWrittenInHexAndDannansInDecimal) {
  EXPECT_EQ(number_text(0x06c68aef6e829c95), "06c68aef6e829c95");
  EXPECT_EQ(number_text(512), "0000000000000200");
  EXPECT_EQ(number_text(511), "511");
}

TEST(NameTable, GivesANameItsNumberAndTheNumberItsName) {
  NameTable table;
  EXPECT_EQ(table.add("dagda/put"), name_number("dagda/put"));
  ASSERT_NE(table.find(name_number("dagda/put")), nullptr);
  EXPECT_EQ(*table.find(name_number("dagda/put")), "dagda/put");
  EXPECT_EQ(table.find(name_number("a/b")), nullptr);
  EXPECT_NE(refusal(table, "put").find("\"put\""), std::string::npos) << "a malformed name is refused by name";
}

TEST(NameTable, TheSameNameAgainIsTheSameNumber) {
  NameTable table;
  const auto first = table.add("dagda/put");
  EXPECT_EQ(table.add("dagda/put"), first);
}

// Real names on one number are not to be found, so the numbering is handed in.
TEST(NameTable, TwoNamesOnOneNumberAreRefusedNamingBoth) {
  NameTable table([](std::string_view) { return uint64_t{0xabcdef0123456789}; });
  table.add("dagda/put");
  const auto why = refusal(table, "mimir/part");
  EXPECT_NE(why.find("dagda/put"), std::string::npos) << why;
  EXPECT_NE(why.find("mimir/part"), std::string::npos) << why;
  EXPECT_NE(why.find("abcdef0123456789"), std::string::npos) << why;
  EXPECT_EQ(*table.find(0xabcdef0123456789), "dagda/put") << "the first keeps it";
}

// Below 512 is Dannan's own.
TEST(NameTable, ANameWhoseNumberIsDannansIsRefused) {
  uint64_t number = 511;
  NameTable table([&](std::string_view) { return number; });
  const auto why = refusal(table, "dagda/put");
  EXPECT_NE(why.find("dagda/put"), std::string::npos) << why;
  EXPECT_NE(why.find("Dannan"), std::string::npos) << why;
  number = 512;
  EXPECT_EQ(table.add("dagda/put"), 512u);
}

}  // namespace
}  // namespace dannan::contract
