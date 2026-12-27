//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The cluster's administrators on one node (TODO/2026-12-26-cluster-design.md, 3.8): nobody is granted anything before
// the store is read, a removal reaches every node and stops the settings of its name, and an administrator is
// added, edited and removed with what came of it told.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/admin/cluster_administrators.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/test/fixtures/hand_schedule.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/user_store_fake.h"

namespace dannan::test {
namespace {

using admin::Administrator;
using admin::AdministratorKind;
using admin::UserWrite;
using contract::Fault;
using status::LogLevel;
using Changed = contract::Outcome<admin::AdministratorChanged>;
using namespace std::chrono_literals;

struct Counting final : crypto::Entropy {
  uint8_t next = 0;
  void fill(std::span<uint8_t> out) override {
    for (auto& b : out) b = next++;
  }
};

struct Users final : admin::ConfiguredUsers {
  std::vector<admin::User> list;
  bool broken = false;
  std::vector<admin::User> users() override {
    if (broken) throw std::runtime_error("the configuration cannot be read");
    return list;
  }
};

struct Tokens final : admin::TokenStore {
  std::vector<admin::Token> list;
  std::vector<admin::Token> tokens() override { return list; }
};

struct AdminCluster : ::testing::Test {
  boost::asio::io_context io;
  HeldUserStore store;
  Users own_users;
  Tokens own_tokens;
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  Counting entropy;
  SteppedWall wall;
  HandSchedule later;
  std::shared_ptr<RecordingSink> log = std::make_shared<RecordingSink>();
  int told = 0;
  std::unique_ptr<admin::ClusterAdministrators> node;

  static Administrator user(const std::string& username) {
    Administrator who;
    who.username = username;
    who.stored = "stored form of " + username;
    who.subject = "subject-of-" + username;
    who.name = "Name of " + username;
    who.scopes = {"dannan:read"};
    return who;
  }
  static Administrator token(uint8_t fill) {
    Administrator who;
    who.kind = AdministratorKind::token;
    who.digest = crypto::Bytes(32, fill);
    who.subject = "robot";
    who.scopes = {"dannan:read"};
    return who;
  }
  static admin::User setting(const std::string& username) { return {username, username, std::nullopt, "this node's form of " + username, {"dannan:write"}}; }

  void run() {
    io.restart();
    io.run();
  }
  void make() {
    node = std::make_unique<admin::ClusterAdministrators>(admin::ClusterAdministratorsOptions{}, store, own_users, own_tokens, sha3, entropy, wall,
                                                          later.schedule(), io.get_executor(), status::ScopedLogger(log, "admin.administrators"));
  }
  void start() {
    make();
    node->start([this] { ++told; });
    run();
  }
  // What another node wrote reaches this one.
  void arrives(const std::string& key, const Administrator& who) {
    store.arrive({UserWrite::put(key, admin::records::value_of(who))});
    run();
  }

  std::vector<std::string> names() {
    std::vector<std::string> out;
    for (const auto& one : node->users()) out.push_back(one.username);
    return out;
  }

  template <typename Call>
  Changed answer_of(Call call) {
    std::optional<Changed> out;
    int answers = 0;
    call(contract::Done<Changed>([&](Changed came) {
      ++answers;
      out = std::move(came);
    }));
    EXPECT_FALSE(out) << "answered inline";
    run();
    EXPECT_EQ(answers, 1);
    return out.value();
  }
  Changed add(const Administrator& who) {
    return answer_of([&](auto done) { node->add(who, 1s, io.get_executor(), std::move(done)); });
  }
  Changed edit(const std::string& key, const std::string& version, admin::AdministratorEdit edit) {
    return answer_of([&](auto done) { node->edit(key, version, std::move(edit), 1s, io.get_executor(), std::move(done)); });
  }
  Changed remove(const std::string& key) {
    return answer_of([&](auto done) { node->remove(key, 1s, io.get_executor(), std::move(done)); });
  }
};

const std::string first_key = "administrator/000102030405060708090a0b0c0d0e0f";
const std::string other_key = "administrator/ffffffffffffffffffffffffffffffff";
using Names = std::vector<std::string>;

TEST_F(AdminCluster, NobodySignsInBeforeTheStoreIsReadNotEvenByTheNodesOwnSettings) {
  own_users.list = {setting("root")};
  own_tokens.list = {{"robot", std::nullopt, crypto::Bytes(32, 7), {"dannan:read"}}};
  make();
  EXPECT_TRUE(node->users().empty());
  EXPECT_TRUE(node->tokens().empty());
  EXPECT_FALSE(node->now().read);
  EXPECT_TRUE(node->now().behind);
  node->start([this] { ++told; });
  EXPECT_TRUE(node->users().empty());
  EXPECT_EQ(told, 0) << "told inline";
  run();
  EXPECT_EQ(names(), Names{"root"});
  EXPECT_EQ(node->tokens().size(), 1u);
  EXPECT_TRUE(node->now().read);
  EXPECT_FALSE(node->now().behind);
  EXPECT_EQ(told, 1);
}

TEST_F(AdminCluster, AStoreThatCannotBeReadGrantsNobodyAndIsAskedAgain) {
  own_users.list = {setting("root")};
  store.broken = Fault::unavailable;
  start();
  EXPECT_TRUE(node->users().empty());
  EXPECT_EQ(told, 0);
  ASSERT_TRUE(later.booked(1s));
  later.run();
  run();
  EXPECT_EQ(store.reads, 2);
  EXPECT_EQ(log->count(LogLevel::warn, "cannot be read"), 1u) << "said once while it lasts\n" << log->text();
  store.broken.reset();
  later.run();
  run();
  EXPECT_EQ(names(), Names{"root"});
  EXPECT_EQ(told, 1);
  EXPECT_EQ(later.live(), 0u);
}

TEST_F(AdminCluster, AStoreThatFailsLaterLeavesTheLastCopyInForce) {
  start();
  arrives(first_key, user("alice"));
  store.broken = Fault::timed_out;
  store.set_behind(true);
  run();
  EXPECT_EQ(names(), Names{"alice"});
  EXPECT_TRUE(node->now().read);
  EXPECT_EQ(later.live(), 1u);
}

TEST_F(AdminCluster, AnAdministratorAddedOnAnotherNodeSignsInHereAndItsRemovalEndsIt) {
  own_users.list = {setting("alice")};
  start();
  arrives(first_key, user("alice"));
  ASSERT_EQ(names(), Names{"alice"});
  EXPECT_EQ(node->users().at(0).stored, "stored form of alice") << "the record's, not the setting's";
  EXPECT_EQ(told, 2);
  store.arrive({UserWrite::remove(first_key), UserWrite::put(admin::records::stopped_key_of(sha3, user("alice")), admin::records::stopped_value(1))});
  run();
  EXPECT_TRUE(node->users().empty()) << "the setting of that name grants again";
  EXPECT_EQ(told, 3);
  EXPECT_EQ(log->count(LogLevel::warn, "the configured user alice does not sign in: that administrator was removed"), 1u) << log->text();
}

TEST_F(AdminCluster, ACopyThatFallsBehindIsSaidAndTheSignOnIsNotReadAgain) {
  start();
  arrives(first_key, user("alice"));
  const int before = told;
  store.set_behind(true);
  run();
  EXPECT_TRUE(node->now().behind);
  EXPECT_EQ(told, before);
  store.set_behind(false);
  run();
  EXPECT_FALSE(node->now().behind);
}

TEST_F(AdminCluster, AChangeDuringAReadIsReadAfterIt) {
  make();
  node->start([this] { ++told; });
  // The first read has taken its copy, and is not yet answered.
  ASSERT_EQ(store.reads, 1);
  store.arrive({UserWrite::put(first_key, admin::records::value_of(user("alice")))});
  store.arrive({UserWrite::put(other_key, admin::records::value_of(user("bob")))});
  run();
  EXPECT_EQ(names(), (Names{"alice", "bob"}));
}

TEST_F(AdminCluster, TheSignOnMayReadTheUsersWhileItIsTold) {
  make();
  Names seen;
  node->start([&] {
    seen = names();
    EXPECT_TRUE(node->now().read);
  });
  arrives(first_key, user("alice"));
  EXPECT_EQ(seen, Names{"alice"});
}

TEST_F(AdminCluster, ASignOnThatFailsToReadThemIsLoggedAndToldAgainAtTheNextChange) {
  make();
  node->start([this] {
    ++told;
    throw std::runtime_error("no");
  });
  run();
  EXPECT_EQ(log->count(LogLevel::error, "the sign-on did not take them: no"), 1u);
  arrives(first_key, user("alice"));
  EXPECT_EQ(told, 2);
}

TEST_F(AdminCluster, AReloadJudgesTheNodesNewSettingsAgainstTheCopyHeld) {
  own_users.list = {setting("root")};
  start();
  own_users.list = {setting("root"), setting("second")};
  node->reload();
  EXPECT_EQ(names(), (Names{"root", "second"}));
  EXPECT_EQ(told, 2);
  EXPECT_EQ(store.reads, 1);
  EXPECT_EQ(log->count(LogLevel::warn, "the configured user root signs in on this node alone"), 1u) << "said again with nothing changed";
}

TEST_F(AdminCluster, AReloadThatCannotReadTheSettingsKeepsThoseHeld) {
  own_users.list = {setting("root")};
  start();
  own_users.broken = true;
  EXPECT_THROW(node->reload(), std::runtime_error);
  arrives(first_key, user("alice"));
  EXPECT_EQ(names(), (Names{"alice", "root"}));
}

TEST_F(AdminCluster, AReloadBeforeTheFirstReadGrantsNothing) {
  make();
  own_users.list = {setting("root")};
  node->reload();
  EXPECT_TRUE(node->users().empty());
  node->start([this] { ++told; });
  run();
  EXPECT_EQ(names(), Names{"root"});
}

TEST_F(AdminCluster, WhatCannotSignInIsSaid) {
  own_users.list = {setting("root"), setting("root"), setting("")};
  own_tokens.list = {{"robot", std::nullopt, crypto::Bytes(32, 7), {}}};
  start();
  auto late = user("alice");
  late.made_unix_ms = 9;
  arrives(first_key, user("alice"));
  arrives(other_key, late);
  store.arrive({UserWrite::put("administrator/eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", "{\"v\":99}"),
                UserWrite::put("administrator/dddddddddddddddddddddddddddddddd", admin::records::value_of(token(7)))});
  run();
  EXPECT_EQ(log->count(LogLevel::warn, "the configured user root is configured more than once"), 1u) << log->text();
  EXPECT_EQ(log->count(LogLevel::warn, "lacks what a sign-in needs"), 1u) << log->text();
  EXPECT_EQ(log->count(LogLevel::warn, other_key + " does not sign in: another administrator has the same username"), 1u) << log->text();
  EXPECT_EQ(log->count(LogLevel::warn, "administrator/eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee does not sign in here: this version cannot read"), 1u) << log->text();
  EXPECT_EQ(log->count(LogLevel::info, "the configured token of robot is an administrator of the cluster"), 1u) << log->text();
  EXPECT_EQ(log->text().find("stored form"), std::string::npos) << "a password's stored form is in the log";
}

TEST_F(AdminCluster, AnAdministratorAddedSignsInHereBeforeTheAnswer) {
  start();
  store.spread = {2, 3};
  const auto out = add(user("alice"));
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value.key, first_key);
  EXPECT_EQ(out.value.spread.held, 2u);
  EXPECT_EQ(out.value.spread.sought, 3u);
  EXPECT_TRUE(out.value.in_force_here);
  const auto now = node->now();
  ASSERT_EQ(now.in_force.administrators.size(), 1u);
  auto expected = user("alice");
  expected.made_unix_ms = wall.unix_ms();
  EXPECT_EQ(now.in_force.administrators.at(0).who, expected);
  EXPECT_EQ(names(), Names{"alice"});
}

TEST_F(AdminCluster, ATokensAdministratorIsAddedToo) {
  start();
  ASSERT_TRUE(add(token(7)).ok());
  ASSERT_EQ(node->tokens().size(), 1u);
  EXPECT_EQ(node->tokens().at(0).digest, crypto::Bytes(32, 7));
  EXPECT_EQ(add(token(7)).fault, Fault::duplicate);
  EXPECT_TRUE(add(token(8)).ok());
}

TEST_F(AdminCluster, ASecondOfOneUsernameIsRefused) {
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  EXPECT_EQ(add(user("alice")).fault, Fault::duplicate);
  EXPECT_EQ(store.changes, 1);
}

TEST_F(AdminCluster, OneThatCannotBeWrittenIsInvalid) {
  start();
  EXPECT_EQ(add(user("")).fault, Fault::invalid);
  EXPECT_EQ(store.changes, 0);
}

TEST_F(AdminCluster, NothingIsChangedBeforeTheFirstRead) {
  make();
  EXPECT_EQ(add(user("alice")).fault, Fault::unavailable);
  EXPECT_EQ(edit(first_key, "w1", {}).fault, Fault::unavailable);
  EXPECT_EQ(remove(first_key).fault, Fault::unavailable);
  EXPECT_EQ(store.changes, 0);
}

TEST_F(AdminCluster, AStoresFailureIsToldWithTheKeyItMayStandUnder) {
  start();
  store.broken = Fault::timed_out;
  const auto out = add(user("alice"));
  EXPECT_EQ(out.fault, Fault::timed_out);
  EXPECT_EQ(out.value.key, first_key);
  EXPECT_FALSE(out.value.in_force_here);
  EXPECT_EQ(store.reads, 2) << "what it holds is not known, so it is read again";
}

TEST_F(AdminCluster, AnEditChangesWhatItNamesAndKeepsTheRest) {
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  const auto before = node->now().in_force.administrators.at(0);
  wall.advance(1h);
  admin::AdministratorEdit change;
  change.stored = "another form";
  change.scopes = std::vector<std::string>{"dannan:read", "dannan:write"};
  ASSERT_TRUE(edit(before.key, before.version, change).ok());
  auto expected = before.who;
  expected.stored = "another form";
  expected.scopes = {"dannan:read", "dannan:write"};
  EXPECT_EQ(node->now().in_force.administrators.at(0).who, expected);

  admin::AdministratorEdit named;
  named.name = "";
  named.subject = "someone else";
  ASSERT_TRUE(edit(before.key, node->now().in_force.administrators.at(0).version, named).ok());
  expected.name.reset();
  expected.subject = "someone else";
  EXPECT_EQ(node->now().in_force.administrators.at(0).who, expected);
}

TEST_F(AdminCluster, AnEditKeepsAFieldALaterVersionWrote) {
  start();
  auto value = admin::records::value_of(user("alice"));
  value.insert(value.rfind('}'), ",\"later\":\"kept\"");
  store.arrive({UserWrite::put(first_key, value)});
  run();
  admin::AdministratorEdit change;
  change.subject = "someone else";
  ASSERT_TRUE(edit(first_key, node->now().in_force.administrators.at(0).version, change).ok());
  std::string written;
  store.read(1s, io.get_executor(), [&](auto out) { written = out.value.entries.at(0).value; });
  run();
  EXPECT_NE(written.find("later"), std::string::npos) << "the field is lost";
}

TEST_F(AdminCluster, AnEditThatCannotBeMadeSaysWhy) {
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  ASSERT_TRUE(add(token(7)).ok());
  const auto held = node->now().in_force.administrators;
  ASSERT_EQ(held.size(), 2u);
  admin::AdministratorEdit change;
  change.stored = "another form";
  EXPECT_EQ(edit(held.at(0).key, "another version", change).fault, Fault::conflict);
  EXPECT_EQ(edit(held.at(1).key, held.at(1).version, change).fault, Fault::invalid) << "a token has no password";
  EXPECT_EQ(edit(other_key, "w1", change).fault, Fault::not_found);
  admin::AdministratorEdit nobody;
  nobody.subject = "";
  EXPECT_EQ(edit(held.at(0).key, held.at(0).version, nobody).fault, Fault::invalid);
  store.arrive({UserWrite::put(other_key, "{\"v\":99}")});
  run();
  std::string version;
  store.read(1s, io.get_executor(), [&](auto out) {
    for (const auto& one : out.value.entries)
      if (one.key == other_key) version = one.version;
  });
  run();
  EXPECT_EQ(edit(other_key, version, change).fault, Fault::refused);
  EXPECT_EQ(store.changes, 2);
}

TEST_F(AdminCluster, AnEditOfOneChangedMeanwhileElsewhereIsAConflictAndIsReadAgain) {
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  const auto held = node->now().in_force.administrators.at(0);
  auto edited = user("alice");
  edited.subject = "by another node";
  // It has reached the store, and this node has not been told: only the change that fails can have it read again.
  store.quiet = true;
  store.arrive({UserWrite::put(held.key, admin::records::value_of(edited))});
  admin::AdministratorEdit change;
  change.subject = "by this node";
  EXPECT_EQ(edit(held.key, held.version, change).fault, Fault::conflict);
  EXPECT_EQ(node->now().in_force.administrators.at(0).who.subject, "by another node");
}

TEST_F(AdminCluster, ARemovalStopsTheSettingOfThatNameInTheSameChange) {
  own_users.list = {setting("alice")};
  own_tokens.list = {{"robot", std::nullopt, crypto::Bytes(32, 7), {}}};
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  ASSERT_TRUE(add(token(7)).ok());
  const auto held = node->now().in_force.administrators;
  ASSERT_EQ(held.size(), 2u);
  const auto out = remove(held.at(0).key);
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value.key, held.at(0).key);
  EXPECT_TRUE(out.value.in_force_here);
  EXPECT_EQ(store.changes, 3) << "one change, not two";
  EXPECT_TRUE(node->users().empty());
  EXPECT_EQ(node->tokens().size(), 1u);
  ASSERT_TRUE(remove(held.at(1).key).ok());
  EXPECT_TRUE(node->tokens().empty());
}

TEST_F(AdminCluster, ARemovalOfOneAlreadyRemovedIsMadeAndOfOneNeverHeldIsNotKnown) {
  start();
  ASSERT_TRUE(add(user("alice")).ok());
  ASSERT_TRUE(remove(first_key).ok());
  const auto twice = remove(first_key);
  EXPECT_TRUE(twice.ok());
  EXPECT_EQ(twice.value.spread.sought, 0u);
  EXPECT_EQ(store.changes, 2);
  EXPECT_EQ(remove(other_key).fault, Fault::not_found);
  // Removed elsewhere, and never held here: known as removed once that has arrived.
  store.arrive({UserWrite::remove(other_key)});
  run();
  EXPECT_TRUE(remove(other_key).ok());
}

TEST_F(AdminCluster, OneThisVersionCannotReadIsNotRemovedSinceItsSettingWouldGrant) {
  start();
  store.arrive({UserWrite::put(first_key, "{\"v\":99}")});
  run();
  EXPECT_EQ(remove(first_key).fault, Fault::refused);
  EXPECT_EQ(store.changes, 0);
}

TEST_F(AdminCluster, AChangeIsAnsweredThoughItIsDestroyedMeanwhile) {
  start();
  std::optional<Changed> out;
  node->add(user("alice"), 1s, io.get_executor(), [&](Changed came) { out = std::move(came); });
  node.reset();
  run();
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->ok());
  EXPECT_FALSE(out->value.in_force_here);
}

TEST_F(AdminCluster, AChangeWaitingForItsReadIsAnsweredByAStop) {
  start();
  // Not told of the change, so that the one read is the change's own, and it waits on that read.
  store.quiet = true;
  std::optional<Changed> out;
  node->add(user("alice"), 1s, io.get_executor(), [&](Changed came) { out = std::move(came); });
  // Up to the read that follows the change, and no further.
  const int before = store.reads;
  io.restart();
  while (store.reads == before && io.poll_one() > 0) {
  }
  ASSERT_EQ(store.reads, before + 1);
  ASSERT_FALSE(out);
  node->stop();
  EXPECT_FALSE(out) << "answered inline";
  run();
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->ok());
}

TEST_F(AdminCluster, AChangeWaitingForTheReadAfterOneInFlightIsAnsweredByAStop) {
  start();
  std::optional<Changed> out;
  node->add(user("alice"), 1s, io.get_executor(), [&](Changed came) { out = std::move(came); });
  // The store's word of the change is told first, and begins a read that may be too early for it.
  const int before = store.reads;
  io.restart();
  while (store.reads == before && io.poll_one() > 0) {
  }
  ASSERT_EQ(store.reads, before + 1);
  // Then the change is answered, and waits for the read after that one.
  ASSERT_EQ(io.poll_one(), 1u);
  ASSERT_EQ(store.reads, before + 1);
  ASSERT_FALSE(out);
  node->stop();
  EXPECT_FALSE(out) << "answered inline";
  run();
  ASSERT_TRUE(out);
  EXPECT_TRUE(out->ok());
  EXPECT_FALSE(out->value.in_force_here);
}

TEST_F(AdminCluster, NothingIsToldOrReadAfterAStop) {
  start();
  store.broken = Fault::unavailable;
  store.set_behind(true);
  run();
  ASSERT_EQ(later.live(), 1u);
  node->stop();
  node->stop();
  EXPECT_EQ(later.live(), 0u);
  store.broken.reset();
  const int reads = store.reads;
  const int before = told;
  store.arrive({UserWrite::put(first_key, admin::records::value_of(user("alice")))});
  run();
  EXPECT_EQ(store.reads, reads);
  EXPECT_EQ(told, before);
}

TEST_F(AdminCluster, AnotherHashThanSha3IsRefused) {
  const crypto::openssl::EvpHash sha2{crypto::algorithm::sha256};
  EXPECT_THROW(admin::ClusterAdministrators({}, store, own_users, own_tokens, sha2, entropy, wall, later.schedule(), io.get_executor(),
                                            status::ScopedLogger(log, "admin.administrators")),
               std::invalid_argument);
}

struct AdminSeed : AdminCluster {
  using Seeded = contract::Outcome<admin::AdministratorsSeeded>;
  const crypto::Bytes founding = crypto::Bytes(16, 0x11);

  Seeded seed(std::optional<admin::UserEntries> old = std::nullopt) {
    std::optional<Seeded> out;
    node->seed({founding, std::move(old)}, 1s, io.get_executor(), [&](Seeded came) { out = std::move(came); });
    EXPECT_FALSE(out) << "answered inline";
    run();
    return out.value();
  }
  static admin::UserEntry old_one(const std::string& key, const std::string& value) { return {key, value, "old"}; }
};

TEST_F(AdminSeed, TheSettingsAreWrittenOnceAndNeverReadIntoTheSpaceAgain) {
  own_users.list = {setting("alice"), setting("alice")};
  own_tokens.list = {{"robot", std::nullopt, crypto::Bytes(32, 7), {"dannan:read"}}};
  start();
  const auto out = seed();
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value.judged, admin::SeedJudged::seeding);
  EXPECT_EQ(out.value.written, 2u);
  const auto held = node->now().in_force.administrators;
  ASSERT_EQ(held.size(), 2u);
  for (const auto& one : held) EXPECT_EQ(one.key, admin::records::seeded_key_of(sha3, founding, one.who));
  EXPECT_EQ(node->now().in_force.settings.at(0).standing, admin::JudgedSetting::Standing::held);
  for (const auto& one : held) ASSERT_TRUE(remove(one.key).ok());
  const auto again = seed();
  EXPECT_TRUE(again.ok());
  EXPECT_TRUE(again.value.already);
  EXPECT_TRUE(node->users().empty());
  EXPECT_TRUE(node->tokens().empty());
}

TEST_F(AdminSeed, ARunCutShortIsGoneOnWithByItsOwnJudgement) {
  own_users.list = {setting("alice")};
  start();
  store.arrive({UserWrite::put(std::string(admin::records::seed_judged_key), admin::records::judged_value(admin::SeedJudged::nothing))});
  run();
  const auto out = seed();
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value.judged, admin::SeedJudged::nothing);
  EXPECT_EQ(out.value.written, 0u);
  EXPECT_TRUE(node->now().in_force.administrators.empty());
  EXPECT_TRUE(seed().value.already);
}

TEST_F(AdminSeed, ANameThatWasStoppedIsPassedOver) {
  own_users.list = {setting("alice"), setting("bob")};
  start();
  store.arrive({UserWrite::put(admin::records::stopped_key_of(sha3, user("alice")), admin::records::stopped_value(1))});
  run();
  EXPECT_EQ(seed().value.written, 1u);
  EXPECT_EQ(names(), Names{"bob"});
}

TEST_F(AdminSeed, AnOldStatesAdministratorsAreCarriedOverAndTheSettingsAreNot) {
  own_users.list = {setting("alice"), setting("bob")};
  start();
  admin::UserEntries old;
  old.entries = {old_one(first_key, admin::records::value_of(user("carol"))), old_one(other_key, "{\"v\":99}"),
                 old_one(admin::records::stopped_key_of(sha3, user("bob")), admin::records::stopped_value(1)),
                 old_one(std::string(admin::records::seeded_key), admin::records::seeded_value(1))};
  const auto out = seed(old);
  ASSERT_TRUE(out.ok()) << out.message;
  EXPECT_EQ(out.value.judged, admin::SeedJudged::carrying);
  EXPECT_EQ(out.value.written, 2u);
  const auto now = node->now().in_force;
  ASSERT_EQ(now.administrators.size(), 1u);
  EXPECT_EQ(now.administrators.at(0).key, admin::records::carried_key_of(sha3, founding, first_key));
  EXPECT_EQ(now.administrators.at(0).who, user("carol"));
  EXPECT_EQ(now.unreadable, Names{admin::records::carried_key_of(sha3, founding, other_key)});
  // Alice's setting is this node's break-glass; bob was removed in the old state.
  EXPECT_EQ(names(), (Names{"carol", "alice"}));
}

TEST_F(AdminSeed, AnOldStateWhoseAdministratorsWereAllRemovedIsCarriedOverToo) {
  own_users.list = {setting("alice")};
  start();
  admin::UserEntries old;
  old.removed = {first_key};
  EXPECT_EQ(seed(old).value.judged, admin::SeedJudged::carrying);
  EXPECT_TRUE(node->now().in_force.administrators.empty());
}

TEST_F(AdminSeed, AnOldStateThatHeldNoneIsSeededFromTheSettings) {
  own_users.list = {setting("alice")};
  start();
  EXPECT_EQ(seed(admin::UserEntries{}).value.judged, admin::SeedJudged::seeding);
}

TEST_F(AdminSeed, WhatCannotBeSeededSaysWhy) {
  make();
  EXPECT_EQ(seed().fault, Fault::unavailable);
  node->start([] {});
  store.arrive({UserWrite::put(std::string(admin::records::seed_judged_key), admin::records::judged_value(admin::SeedJudged::carrying))});
  run();
  EXPECT_EQ(seed().fault, Fault::invalid);
  store.arrive({UserWrite::put(std::string(admin::records::seed_judged_key), "{\"v\":99}")});
  run();
  EXPECT_EQ(seed().fault, Fault::refused);
  EXPECT_EQ(store.changes, 0);
}

TEST_F(AdminSeed, ASettingThatCannotBeWrittenIsPassedOverAndSaid) {
  auto formless = setting("alice");
  formless.stored.clear();
  own_users.list = {formless, setting("bob")};
  start();
  EXPECT_EQ(seed().value.written, 1u);
  EXPECT_EQ(log->count(LogLevel::warn, "the setting of alice is not seeded"), 1u) << log->text();
}

TEST_F(AdminSeed, AStoreThatFailsLeavesTheSpaceUnseeded) {
  own_users.list = {setting("alice")};
  start();
  store.broken = Fault::unavailable;
  EXPECT_EQ(seed().fault, Fault::unavailable);
  store.broken.reset();
  later.run();
  run();
  EXPECT_FALSE(seed().value.already);
  EXPECT_EQ(node->now().in_force.administrators.size(), 1u);
}

}  // namespace
}  // namespace dannan::test
