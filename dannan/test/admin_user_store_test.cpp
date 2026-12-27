//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The administrators' store port, by its rules (dannan/admin/user_store.h), over the fake the kit's tests use: a fake
// that broke one would let the kit's own tests pass on what no adapter does.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/user_store.h"
#include "dannan/test/fixtures/user_store_fake.h"

namespace dannan::test {
namespace {

using admin::UserWrite;
using contract::Fault;

struct UserStorePort : ::testing::Test {
  boost::asio::io_context io;
  HeldUserStore held;
  admin::UserStore& store = held;

  void run() {
    io.restart();
    io.run();
  }

  contract::Outcome<admin::UserEntries> read() {
    std::optional<contract::Outcome<admin::UserEntries>> out;
    store.read(std::chrono::seconds(1), io.get_executor(), [&](auto answer) { out = std::move(answer); });
    EXPECT_FALSE(out) << "answered inline";
    run();
    return out.value();
  }

  contract::Outcome<admin::UsersChanged> change(std::vector<UserWrite> writes) {
    std::optional<contract::Outcome<admin::UsersChanged>> out;
    store.change(std::move(writes), std::chrono::seconds(1), io.get_executor(), [&](auto answer) { out = std::move(answer); });
    EXPECT_FALSE(out) << "answered inline";
    run();
    return out.value();
  }
};

TEST_F(UserStorePort, AnEmptyStoreReadsAsNoEntries) {
  const auto out = read();
  ASSERT_TRUE(out.ok());
  EXPECT_TRUE(out.value.entries.empty());
  EXPECT_TRUE(out.value.removed.empty());
}

TEST_F(UserStorePort, AStoreThatCannotBeReadIsNeverToldAsEmpty) {
  held.broken = Fault::unavailable;
  EXPECT_EQ(read().fault, Fault::unavailable);
  EXPECT_EQ(change({UserWrite::put("a", "1")}).fault, Fault::unavailable);
}

TEST_F(UserStorePort, EveryWriteOfAKeyGivesItAnotherVersion) {
  ASSERT_TRUE(change({UserWrite::put_new("a", "1")}).ok());
  const auto first = read().value.entries.at(0);
  EXPECT_EQ(first.value, "1");
  EXPECT_FALSE(first.version.empty());
  ASSERT_TRUE(change({UserWrite::put_over("a", "1", first.version)}).ok());
  EXPECT_NE(read().value.entries.at(0).version, first.version);
  const auto stale = change({UserWrite::put_over("a", "2", first.version)});
  EXPECT_EQ(stale.fault, Fault::conflict);
  EXPECT_EQ(stale.value.conflicting, "a");
  EXPECT_FALSE(stale.value.removed);
}

TEST_F(UserStorePort, ARemovalIsFinal) {
  ASSERT_TRUE(change({UserWrite::put("a", "1")}).ok());
  const auto version = read().value.entries.at(0).version;
  ASSERT_TRUE(change({UserWrite::remove("a")}).ok());
  for (const auto& write : {UserWrite::put("a", "2"), UserWrite::put_new("a", "2"), UserWrite::put_over("a", "2", version)}) {
    const auto out = change({write});
    EXPECT_EQ(out.fault, Fault::conflict);
    EXPECT_EQ(out.value.conflicting, "a");
    EXPECT_TRUE(out.value.removed);
  }
  // One made on another node, however late, does not bring it back.
  held.arrive({UserWrite::put("a", "3")});
  const auto out = read().value;
  EXPECT_TRUE(out.entries.empty());
  EXPECT_EQ(out.removed, std::vector<std::string>{"a"});
}

TEST_F(UserStorePort, ARemovalThatArrivesBeforeItsEntryStillWins) {
  held.arrive({UserWrite::remove("a"), UserWrite::put("stopped/a", "x")});
  held.arrive({UserWrite::put("a", "1")});
  const auto out = read().value;
  ASSERT_EQ(out.entries.size(), 1u);
  EXPECT_EQ(out.entries[0].key, "stopped/a");
  EXPECT_EQ(out.removed, std::vector<std::string>{"a"});
}

TEST_F(UserStorePort, ARemoveThatFindsNothingIsNoConflict) {
  const auto out = change({UserWrite::remove("never")});
  ASSERT_TRUE(out.ok());
  EXPECT_EQ(out.value.not_here, std::vector<std::string>{"never"});
  EXPECT_EQ(out.value.spread.held, 0u);
  EXPECT_EQ(out.value.spread.sought, 0u);
  EXPECT_TRUE(read().value.removed.empty());
  ASSERT_TRUE(change({UserWrite::put("a", "1")}).ok());
  ASSERT_TRUE(change({UserWrite::remove("a")}).ok());
  const auto again = change({UserWrite::remove("a")});
  ASSERT_TRUE(again.ok());
  EXPECT_TRUE(again.value.not_here.empty()) << "it is known here to be removed";
  EXPECT_EQ(read().value.removed.size(), 1u);
}

TEST_F(UserStorePort, AChangeIsMadeWholeOrNotAtAll) {
  ASSERT_TRUE(change({UserWrite::put("a", "1")}).ok());
  const auto out = change({UserWrite::remove("a"), UserWrite::put("stopped/a", "x"), UserWrite::put_new("a2", "1"), UserWrite::put_over("b", "1", "w9")});
  EXPECT_EQ(out.fault, Fault::conflict);
  EXPECT_EQ(out.value.conflicting, "b");
  const auto after = read().value;
  ASSERT_EQ(after.entries.size(), 1u);
  EXPECT_EQ(after.entries[0].key, "a");
  EXPECT_TRUE(after.removed.empty());
}

TEST_F(UserStorePort, AMisshapenChangeIsRefused) {
  EXPECT_EQ(change({}).fault, Fault::invalid);
  EXPECT_EQ(change({UserWrite::put("", "1")}).fault, Fault::invalid);
  EXPECT_EQ(change({UserWrite::put(std::string(admin::max_user_key + 1, 'k'), "1")}).fault, Fault::invalid);
  EXPECT_EQ(change({UserWrite::put("a", std::string(admin::max_user_value + 1, 'v'))}).fault, Fault::invalid);
  EXPECT_EQ(change({UserWrite::put("a", "1"), UserWrite::remove("a")}).fault, Fault::invalid);
  EXPECT_TRUE(read().value.entries.empty());
}

TEST_F(UserStorePort, AChangeShortOfItsSpreadIsASuccessThatSaysSo) {
  held.spread = {1, 3};
  const auto out = change({UserWrite::put("a", "1")});
  ASSERT_TRUE(out.ok());
  EXPECT_EQ(out.value.spread.held, 1u);
  EXPECT_EQ(out.value.spread.sought, 3u);
}

TEST_F(UserStorePort, AWatcherHearsWhenTheCopyFallsBehindOrComesLevel) {
  int told = 0;
  const auto cancel = store.watch(io.get_executor(), [&] { ++told; });
  held.set_behind(true);
  run();
  EXPECT_EQ(told, 1);
  EXPECT_TRUE(read().value.behind);
  held.set_behind(false);
  run();
  EXPECT_EQ(told, 2);
  EXPECT_FALSE(read().value.behind);
}

TEST_F(UserStorePort, AWatcherHearsOfAChangeMadeHereOrElsewhereUntilItEnds) {
  int told = 0;
  const auto cancel = store.watch(io.get_executor(), [&] { ++told; });
  ASSERT_TRUE(change({UserWrite::put("a", "1")}).ok());
  EXPECT_EQ(told, 1);
  held.arrive({UserWrite::remove("a")});
  EXPECT_EQ(told, 1) << "told inline";
  run();
  EXPECT_EQ(told, 2);
  held.arrive({UserWrite::put("b", "1")});
  cancel();
  run();
  EXPECT_EQ(told, 2) << "told after it ended";
}

}  // namespace
}  // namespace dannan::test
