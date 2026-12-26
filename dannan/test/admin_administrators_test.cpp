//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The administrators' space, its keys and values (TODO/2026-12-26-cluster-design.md, 3.8): ids that are random or
// derived, the record that stops a node's own setting, the seed's marks, and a record nobody here can read.

#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/admin/administrators.h"
#include "dannan/admin/user_store.h"
#include "dannan/crypto/openssl/adapters.h"

namespace dannan::admin {
namespace {

struct Counting final : crypto::Entropy {
  uint8_t next = 0;
  void fill(std::span<uint8_t> out) override {
    for (auto& b : out) b = next++;
  }
};

struct Fixture : ::testing::Test {
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  const crypto::Bytes founding = crypto::Bytes(16, 0x11);
  const crypto::Bytes other_founding = crypto::Bytes(16, 0x22);

  static Administrator user(const std::string& username) {
    Administrator who;
    who.username = username;
    who.stored = "$argon2id$v=19$m=19456,t=2,p=1$c2FsdHNhbHQ$aGFzaA";
    who.subject = "subject-of-" + username;
    who.name = "Name of " + username;
    who.scopes = {"dannan:read", "dannan:write"};
    who.made_unix_ms = 1766786400000;
    return who;
  }

  static Administrator token(uint8_t fill) {
    Administrator who;
    who.kind = AdministratorKind::token;
    who.digest = crypto::Bytes(32, fill);
    who.subject = "robot";
    who.scopes = {"dannan:read"};
    who.made_unix_ms = 7;
    return who;
  }
};

using AdminRecords = Fixture;

TEST_F(AdminRecords, ANewAdministratorsKeyIsItsPrefixAndRandomBytes) {
  Counting entropy;
  const auto first = records::new_key(entropy);
  EXPECT_EQ(first, "administrator/000102030405060708090a0b0c0d0e0f");
  EXPECT_NE(records::new_key(entropy), first);
  EXPECT_TRUE(records::is_administrator(first));
}

TEST_F(AdminRecords, ASeededKeyIsOfTheFoundingAndTheUsernameAndNothingElse) {
  const auto key = records::seeded_key_of(sha3, founding, user("alice"));
  EXPECT_TRUE(records::is_administrator(key));
  auto edited = user("alice");
  edited.stored = "another password";
  edited.scopes.clear();
  edited.subject = "another";
  EXPECT_EQ(records::seeded_key_of(sha3, founding, edited), key);
  EXPECT_NE(records::seeded_key_of(sha3, founding, user("bob")), key);
  EXPECT_NE(records::seeded_key_of(sha3, other_founding, user("alice")), key);
}

TEST_F(AdminRecords, ATokensSeededKeyIsOfItsHash) {
  const auto key = records::seeded_key_of(sha3, founding, token(1));
  EXPECT_EQ(records::seeded_key_of(sha3, founding, token(1)), key);
  EXPECT_NE(records::seeded_key_of(sha3, founding, token(2)), key);
  // A user whose name is the same 32 bytes is another person.
  EXPECT_NE(records::seeded_key_of(sha3, founding, user(std::string(32, '\x01'))), key);
}

TEST_F(AdminRecords, ACarriedKeyIsOfTheOldKeyAndTheNewFounding) {
  const auto key = records::carried_key_of(sha3, founding, "administrator/old");
  EXPECT_TRUE(records::is_administrator(key));
  EXPECT_EQ(records::carried_key_of(sha3, founding, "administrator/old"), key);
  EXPECT_NE(records::carried_key_of(sha3, founding, "administrator/older"), key);
  EXPECT_NE(records::carried_key_of(sha3, other_founding, "administrator/old"), key);
  // Never the key of a seeded setting of that name.
  EXPECT_NE(records::seeded_key_of(sha3, founding, user("administrator/old")), key);
  EXPECT_THROW(records::carried_key_of(sha3, founding, ""), std::invalid_argument);
}

TEST_F(AdminRecords, AStoppedSettingIsFoundByItsNameOrHashAlone) {
  auto setting = user("alice");
  setting.stored = "whatever this node's file says";
  setting.subject.clear();
  const auto key = records::stopped_key_of(sha3, user("alice"));
  EXPECT_EQ(records::stopped_key_of(sha3, setting), key);
  EXPECT_NE(records::stopped_key_of(sha3, user("Alice")), key);
  EXPECT_NE(records::stopped_key_of(sha3, token(1)), records::stopped_key_of(sha3, token(2)));
  EXPECT_NE(records::stopped_key_of(sha3, user(std::string(32, '\x01'))), records::stopped_key_of(sha3, token(1)));
  EXPECT_FALSE(records::is_administrator(key));
}

TEST_F(AdminRecords, EveryKeyFitsTheStore) {
  const auto longest = user(std::string(256, 'n'));
  for (const auto& key :
       {records::seeded_key_of(sha3, founding, longest), records::stopped_key_of(sha3, longest),
        records::carried_key_of(sha3, founding, std::string(4096, 'k')), std::string(records::seed_judged_key), std::string(records::seeded_key)}) {
    EXPECT_FALSE(key.empty());
    EXPECT_LE(key.size(), max_user_key) << key;
  }
}

TEST_F(AdminRecords, AKeyWithNothingToDeriveFromOrAnotherHashIsRefused) {
  const crypto::openssl::EvpHash sha2{crypto::algorithm::sha256};
  EXPECT_THROW(records::seeded_key_of(sha3, founding, user("")), std::invalid_argument);
  auto no_hash = token(1);
  no_hash.digest.clear();
  EXPECT_THROW(records::stopped_key_of(sha3, no_hash), std::invalid_argument);
  EXPECT_THROW(records::seeded_key_of(sha2, founding, user("alice")), std::invalid_argument);
  EXPECT_THROW(records::stopped_key_of(sha2, user("alice")), std::invalid_argument);
  EXPECT_THROW(records::carried_key_of(sha2, founding, "k"), std::invalid_argument);
}

TEST_F(AdminRecords, OnlyAPrefixAndAnIdIsAnAdministrator) {
  const std::string id = "000102030405060708090a0b0c0d0e0f";
  EXPECT_TRUE(records::is_administrator("administrator/" + id));
  for (const auto& key : {id, "administrator/" + id.substr(1), "administrator/" + id + "0", "administrator/" + id.substr(1) + "G",
                          "administrator/" + id.substr(1) + "F", std::string("administrator/"), std::string(), std::string("seed/done")})
    EXPECT_FALSE(records::is_administrator(key)) << key;
}

TEST_F(AdminRecords, AnAdministratorReadsBackAsWritten) {
  auto plain = user("bob");
  plain.name.reset();
  plain.scopes.clear();
  auto late = token(9);
  late.made_unix_ms = std::numeric_limits<uint64_t>::max();
  for (const auto& who : {user("alice"), user("\xc3\xa9lodie"), plain, token(3), late}) {
    std::string why;
    const auto back = records::administrator_of(records::value_of(who), &why);
    ASSERT_TRUE(back) << why;
    EXPECT_EQ(*back, who);
  }
}

TEST_F(AdminRecords, AnUnfitAdministratorIsNotWrittenAndItsPasswordIsNotNamed) {
  std::vector<Administrator> unfit(11, user("alice"));
  unfit[0].subject.clear();
  unfit[1].subject = "\xff";
  unfit[2].name = "\xff";
  unfit[3].scopes = {"\xff"};
  unfit[4].username.clear();
  unfit[5].username = std::string(257, 'n');
  unfit[6].username = "\xff";
  unfit[7].stored.clear();
  unfit[8].stored = "secret\xff";
  unfit[9] = token(1);
  unfit[9].digest.pop_back();
  unfit[10] = token(1);
  unfit[10].digest.push_back(0);
  for (size_t i = 0; i < unfit.size(); ++i) {
    try {
      records::value_of(unfit[i]);
      ADD_FAILURE() << "written: " << i;
    } catch (const std::invalid_argument& e) {
      EXPECT_EQ(std::string(e.what()).find("secret"), std::string::npos) << e.what();
      EXPECT_EQ(std::string(e.what()).find("argon2id"), std::string::npos) << e.what();
    }
  }
}

TEST_F(AdminRecords, AnEditKeepsAFieldThisVersionDoesNotKnow) {
  auto value = records::value_of(user("alice"));
  value.insert(value.size() - 1, R"(,"colour":"green")");
  auto edited = user("alice");
  edited.name.reset();
  edited.scopes = {"dannan:read"};
  const auto written = records::value_of(edited, value);
  EXPECT_NE(written.find(R"("colour":"green")"), std::string::npos) << written;
  const auto back = records::administrator_of(written);
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, edited);
  // Nothing of a user is left in what became a token, and nothing is kept of a value that cannot be read.
  EXPECT_EQ(records::value_of(token(1), records::value_of(user("alice"))).find("argon2id"), std::string::npos);
  EXPECT_EQ(records::value_of(edited, R"({"v":2,"colour":"green"})"), records::value_of(edited));
  EXPECT_EQ(records::value_of(edited, "not JSON"), records::value_of(edited));
}

TEST_F(AdminRecords, AValueThatIsNotAnAdministratorOfThisVersionGrantsNothing) {
  const std::string rest = R"("username":"a","argon2id":"form","subject":"s","scopes":[],"made_unix_ms":1})";
  ASSERT_TRUE(records::administrator_of(R"({"v":1,"kind":"user",)" + rest));
  const std::string hash(64, 'a');
  ASSERT_TRUE(records::administrator_of(R"({"v":1,"kind":"token","sha3_256":")" + hash + R"(","subject":"s","scopes":[],"made_unix_ms":1})"));
  const std::vector<std::string> wrong = {
      "",
      "not JSON",
      "[]",
      R"({"kind":"user",)" + rest,
      R"({"v":2,"kind":"user",)" + rest,
      R"({"v":"1","kind":"user",)" + rest,
      R"({"v":1,)" + rest,
      R"({"v":1,"kind":"group",)" + rest,
      R"({"v":1,"kind":"token",)" + rest,
      R"({"v":1,"kind":"token","sha3_256":"zz",)" + rest,
      R"({"v":1,"kind":"user","name":7,)" + rest,
      R"({"v":1,"kind":"user","argon2id":"form","subject":"s","scopes":[],"made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","subject":"s","scopes":[],"made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","scopes":[],"made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","subject":"s","made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","subject":"s","scopes":"all","made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","subject":"s","scopes":[1],"made_unix_ms":1})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","subject":"s","scopes":[]})",
      R"({"v":1,"kind":"user","username":"a","argon2id":"form","subject":"s","scopes":[],"made_unix_ms":-1})",
  };
  for (const auto& value : wrong) {
    std::string why;
    EXPECT_FALSE(records::administrator_of(value, &why)) << value;
    EXPECT_FALSE(why.empty()) << value;
    EXPECT_EQ(why.find("form\""), std::string::npos) << why;
    EXPECT_FALSE(records::administrator_of(value)) << value;
  }
}

TEST_F(AdminRecords, TheSeedsJudgementReadsBackAndAnythingElseIsNone) {
  for (const auto judged : {SeedJudged::seeding, SeedJudged::carrying, SeedJudged::nothing})
    EXPECT_EQ(records::judged_of(records::judged_value(judged)), judged);
  for (const char* value : {"", "seeding", R"({"judged":"seeding"})", R"({"v":2,"judged":"seeding"})", R"({"v":1,"judged":"perhaps"})", R"({"v":1})"})
    EXPECT_FALSE(records::judged_of(value)) << value;
}

TEST_F(AdminRecords, AMarkSaysWhenItWasMade) {
  EXPECT_EQ(records::stopped_value(12), R"({"v":1,"stopped_unix_ms":12})");
  EXPECT_EQ(records::seeded_value(13), R"({"v":1,"seeded_unix_ms":13})");
}

}  // namespace
}  // namespace dannan::admin
