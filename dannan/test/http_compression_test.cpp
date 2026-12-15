//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "dannan/http/compression.h"

namespace dannan::http {
namespace {

struct Case {
  std::string accept;
  std::string chosen;  // empty: no coding
};

void expect_each(const std::vector<std::string>& offered, const std::vector<Case>& cases) {
  for (const auto& one : cases) EXPECT_EQ(choose_encoding(one.accept, offered).value_or(""), one.chosen) << "Accept-Encoding: " << one.accept;
}

TEST(HttpCompression, TheExamplesOfTheRfcAreChosenAsItSays) {
  expect_each({"gzip"},
              {{"compress, gzip", "gzip"}, {"", ""}, {"*", "gzip"}, {"compress;q=0.5, gzip;q=1.0", "gzip"}, {"gzip;q=1.0, identity; q=0.5, *;q=0", "gzip"}});
}

TEST(HttpCompression, TheHighestWeightWinsAndATieGoesToTheServersOrder) {
  expect_each({"br", "gzip"}, {{"gzip, br", "br"},
                               {"gzip;q=0.8, br;q=0.8", "br"},
                               {"br;q=0.799, gzip;q=0.8", "gzip"},
                               {"br;q=0.001", "br"},
                               {"br;q=0.5, *", "gzip"},
                               {"gzip;q=0.5, *;q=0.4", "gzip"}});
}

TEST(HttpCompression, AWeightOfZeroIsNever) {
  expect_each({"gzip"}, {{"gzip;q=0", ""}, {"gzip;q=0.000", ""}, {"*;q=0", ""}, {"gzip;q=0, *", ""}, {"deflate", ""}, {"identity;q=0", ""}});
}

TEST(HttpCompression, IdentityWinsOnlyWhenNamedWithAHigherWeight) {
  expect_each({"gzip"},
              {{"identity, gzip;q=0.9", ""}, {"identity, gzip", "gzip"}, {"identity;q=0.5, gzip;q=0.6", "gzip"}, {"gzip;q=0.1", "gzip"}, {"identity", ""}});
}

TEST(HttpCompression, NamesAreComparedWithoutCaseAndTheOldNameIsGzip) {
  expect_each({"gzip"}, {{"GZip", "gzip"}, {"x-gzip", "gzip"}, {"X-GZIP;Q=0.5", "gzip"}, {"x-gzip;q=0, *", ""}, {"IDENTITY, gzip;q=0.5", ""}});
}

TEST(HttpCompression, TheFirstMentionCounts) { expect_each({"gzip"}, {{"gzip;q=0, gzip", ""}, {"gzip, gzip;q=0", "gzip"}}); }

TEST(HttpCompression, SpacesAndEmptyItemsAreAllowed) { expect_each({"gzip"}, {{" , gzip \t;\t q=0.5 ,, ", "gzip"}, {" ", ""}, {",", ""}}); }

TEST(HttpCompression, AWeightHasAtMostThreePlacesAndIsNoMoreThanOne) {
  expect_each({"gzip"}, {{"gzip;q=1", "gzip"}, {"gzip;q=1.000", "gzip"}, {"gzip;q=0.", ""}, {"gzip;q=1.", "gzip"}, {"gzip;q=0.123", "gzip"}});
}

TEST(HttpCompression, AFieldThatIsNotValidChoosesNothing) {
  expect_each({"gzip"}, {{"gzip;q=", ""},
                         {"gzip;q=2", ""},
                         {"gzip;q=1.001", ""},
                         {"gzip;q=0.1234", ""},
                         {"gzip;q=0,5", ""},
                         {"gzip;q=05", ""},
                         {"gzip;q=0.x", ""},
                         {"gzip;q=-1", ""},
                         {"gzip;", ""},
                         {"gzip;level=9", ""},
                         {"gzip;q:1", ""},
                         {"gzip;q=1;q=1", ""},
                         {"g zip, gzip", ""},
                         {";q=1, gzip", ""},
                         {"gzip, \"br\"", ""}});
}

TEST(HttpCompression, WithNothingOfferedNothingIsChosen) { expect_each({}, {{"gzip, *", ""}}); }

}  // namespace
}  // namespace dannan::http
