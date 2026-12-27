//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's own settings that sign somebody in are told to the whole cluster (design 3.8: "a logged break-glass, reported
// cluster-wide").

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "dannan/admin/break_glass.h"

namespace dannan::test {
namespace {

using admin::AdministratorKind;
using Standing = admin::JudgedSetting::Standing;
using Names = std::vector<std::string>;

admin::InForce with(std::vector<admin::JudgedSetting> settings) {
  admin::InForce in_force;
  in_force.settings = std::move(settings);
  return in_force;
}

membership::NodeRecord node_that_tells(uint8_t id, const std::string& key, const net::Bytes& value) {
  membership::NodeRecord node;
  node.id.bytes[0] = id;
  node.adverts[key] = value;
  return node;
}

std::vector<admin::BreakGlass> read_back(const admin::InForce& in_force) {
  return admin::break_glass_in({node_that_tells(1, admin::break_glass_advert("lir"), admin::break_glass_told(in_force).value())}, "lir");
}

TEST(AdminBreakGlass, WhatANodeGrantsOfItsOwnIsToldAndReadBack) {
  const auto read = read_back(with({{AdministratorKind::user, "alice", Standing::granted},
                                    {AdministratorKind::user, "bob", Standing::held},
                                    {AdministratorKind::token, "robot", Standing::granted},
                                    {AdministratorKind::token, "gone", Standing::stopped}}));
  ASSERT_EQ(read.size(), 1u);
  EXPECT_EQ(read[0].node.bytes[0], 1);
  EXPECT_EQ(read[0].users, Names{"alice"});
  EXPECT_EQ(read[0].tokens, Names{"robot"});
  EXPECT_EQ(read[0].unnamed, 0u);
  EXPECT_FALSE(read[0].unreadable);
}

TEST(AdminBreakGlass, ANodeThatGrantsNothingOfItsOwnTellsNothing) {
  EXPECT_FALSE(admin::break_glass_told({}));
  EXPECT_FALSE(admin::break_glass_told(with({{AdministratorKind::user, "alice", Standing::held},
                                             {AdministratorKind::user, "bob", Standing::stopped},
                                             {AdministratorKind::user, "carol", Standing::unusable},
                                             {AdministratorKind::user, "dan", Standing::repeated}})));
}

TEST(AdminBreakGlass, WhatDoesNotFitAnAdvertIsCounted) {
  std::vector<admin::JudgedSetting> many;
  for (int i = 0; i < 100; ++i) many.push_back({AdministratorKind::user, "administrator-" + std::to_string(i), Standing::granted});
  // One too long to name does not keep out those after it.
  many.insert(many.begin(), {AdministratorKind::token, std::string(2000, 'x'), Standing::granted});
  const auto told = admin::break_glass_told(with(many));
  ASSERT_TRUE(told);
  EXPECT_LE(told->size(), membership::max_advert_value);
  const auto read = read_back(with(many));
  ASSERT_EQ(read.size(), 1u);
  EXPECT_GT(read[0].users.size(), 20u);
  EXPECT_TRUE(read[0].tokens.empty());
  EXPECT_EQ(read[0].users.size() + read[0].unnamed, 101u);
}

TEST(AdminBreakGlass, ANameThatIsNotTextIsCounted) {
  const auto read = read_back(with({{AdministratorKind::user, "\xff", Standing::granted}}));
  ASSERT_EQ(read.size(), 1u);
  EXPECT_TRUE(read[0].users.empty());
  EXPECT_EQ(read[0].unnamed, 1u);
}

TEST(AdminBreakGlass, WhatCannotBeReadIsSaidAndNotPassedOver) {
  const auto key = admin::break_glass_advert("lir");
  for (const std::string text :
       {"", "[]", "{}", R"({"v":2,"users":[],"tokens":[],"unnamed":0})", R"({"v":1,"users":["a"],"tokens":[1],"unnamed":0})",
        R"({"v":1,"users":"a","tokens":[],"unnamed":0})", R"({"v":1,"users":[],"tokens":[]})", R"({"v":1,"users":[],"tokens":[],"unnamed":-1})"}) {
    const auto read = admin::break_glass_in({node_that_tells(1, key, {text.begin(), text.end()})}, "lir");
    ASSERT_EQ(read.size(), 1u) << text;
    EXPECT_TRUE(read[0].unreadable) << text;
    EXPECT_TRUE(read[0].users.empty()) << text;
  }
}

TEST(AdminBreakGlass, OneHostedSystemsIsNotAnothers) {
  const auto told = admin::break_glass_told(with({{AdministratorKind::user, "alice", Standing::granted}})).value();
  const std::vector<membership::NodeRecord> roster{
      node_that_tells(1, admin::break_glass_advert("kvasir"), told), {}, node_that_tells(3, admin::break_glass_advert("lir"), told)};
  const auto read = admin::break_glass_in(roster, "lir");
  ASSERT_EQ(read.size(), 1u);
  EXPECT_EQ(read[0].node.bytes[0], 3);
}

}  // namespace
}  // namespace dannan::test
