//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Unicode simple case folding (encoding/case_fold.h): CaseFolding.txt's statuses C and S, and nothing else.

#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "dannan/encoding/case_fold.h"

namespace dannan::encoding {
namespace {

std::string utf8(char32_t code) {
  std::string out;
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
  return out;
}

TEST(EncodingCaseFold, AccentedLettersFoldAlike) {
  EXPECT_EQ(fold_case("É"), "é");  // É, é
  EXPECT_EQ(fold_case("ÉCOLE"), "école");
  EXPECT_EQ(fold_case("école"), "école");
  EXPECT_EQ(fold_case("MaÑana"), "mañana");  // Ñ
}

TEST(EncodingCaseFold, TheThreeSigmasFoldAlike) {
  // Σ, σ and the final ς: one folding, so a word with either sigma matches.
  EXPECT_EQ(fold_case("Σ"), "σ");
  EXPECT_EQ(fold_case("σ"), "σ");
  EXPECT_EQ(fold_case("ς"), "σ");
  EXPECT_EQ(fold_case("ΟΔΟΣ"), fold_case("οδος"));  // ΟΔΟΣ, οδος
}

TEST(EncodingCaseFold, IsSimpleFoldingNotFull) {
  EXPECT_EQ(fold_case(U'K'), U'k');  // the Kelvin sign (C)
  EXPECT_EQ(fold_case(U'ẞ'), U'ß');  // capital sharp s to ß (S), not "ss" (F)
  EXPECT_EQ(fold_case(U'ß'), U'ß');  // ß has only a full folding
  EXPECT_NE(fold_case("Straße"), fold_case("STRASSE"));
  EXPECT_EQ(fold_case("STRAẞE"), fold_case("straße"));
  EXPECT_EQ(fold_case(U'İ'), U'İ');  // İ has only full (F) and Turkic (T) foldings
}

TEST(EncodingCaseFold, FoldsBeyondTheBasicPlane) {
  EXPECT_EQ(fold_case("\U00010400"), "\U00010428");  // Deseret
  EXPECT_EQ(fold_case("\U0001E900"), "\U0001E922");  // Adlam
}

TEST(EncodingCaseFold, ACodePointWithNoFoldingOrNoneAtAllIsItself) {
  EXPECT_EQ(fold_case(U'A'), U'a');
  EXPECT_EQ(fold_case(U'1'), U'1');
  EXPECT_EQ(fold_case(U'中'), U'中');
  EXPECT_EQ(fold_case(static_cast<char32_t>(0xD800)), static_cast<char32_t>(0xD800));
  EXPECT_EQ(fold_case(static_cast<char32_t>(0x110000)), static_cast<char32_t>(0x110000));
  EXPECT_EQ(fold_case(""), "");
}

TEST(EncodingCaseFold, IllFormedBytesPassThroughAndTheRestFolds) {
  const std::string cases[] = {
      std::string("\xC0\xAF"),          // an overlong '/'
      std::string("\xE0\x80\xAF"),      // overlong, three bytes
      std::string("\xED\xA0\x80"),      // a surrogate
      std::string("\xF4\x90\x80\x80"),  // past U+10FFFF
      std::string("\xF0\x80\x80\xAF"),  // overlong, four bytes
      std::string("\xC3"),              // cut short
      std::string("\xE2\x84"),          // cut short
      std::string("\x80"),              // a continuation alone
      std::string("\xFF"),
  };
  for (const auto& bad : cases) {
    EXPECT_EQ(fold_case(bad), bad);
    EXPECT_EQ(fold_case("A" + bad + "É"), "a" + bad + "é");
  }
  // A lead byte followed by a letter: the lead passes, the letter folds.
  EXPECT_EQ(fold_case(std::string("\xC3") + "A"), std::string("\xC3") + "a");
}

// Every status C and S line of the vendored data file, read here on its own, is what fold_case does, both
// ways in; and every other code point is itself, so the table holds nothing the file does not.
TEST(EncodingCaseFold, MatchesEveryCAndSLineOfTheDataFileAndNothingElse) {
  std::ifstream in(std::string(DANNAN_SOURCE_DIR) + "/../third_party/unicode/CaseFolding.txt");
  ASSERT_TRUE(in);
  std::string first;
  std::getline(in, first);
  EXPECT_EQ(first, "# CaseFolding-17.0.0.txt");
  std::map<char32_t, char32_t> simple;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::stringstream fields(line);
    std::string code, status, mapping;
    std::getline(fields, code, ';');
    std::getline(fields, status, ';');
    std::getline(fields, mapping, ';');
    if (status != " C" && status != " S") continue;
    simple[static_cast<char32_t>(std::stoul(code, nullptr, 16))] = static_cast<char32_t>(std::stoul(mapping, nullptr, 16));
  }
  EXPECT_EQ(simple.size(), 1512u);
  for (const auto& [from, to] : simple) {
    EXPECT_EQ(fold_case(from), to) << std::hex << static_cast<uint32_t>(from);
    EXPECT_EQ(fold_case(utf8(from)), utf8(to)) << std::hex << static_cast<uint32_t>(from);
  }
  size_t unchanged = 0;
  for (char32_t code = 0; code <= 0x10FFFF; ++code) {
    if (simple.count(code)) continue;
    if (fold_case(code) == code) ++unchanged;
  }
  EXPECT_EQ(unchanged, 0x110000u - simple.size());
}

}  // namespace
}  // namespace dannan::encoding
