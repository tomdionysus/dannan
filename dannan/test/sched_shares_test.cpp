//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "dannan/sched/class_gate.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/sched/shares.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::sched {
namespace {

constexpr size_t of(WorkClass work) { return static_cast<size_t>(work); }

// What each class spent in `turns` turns, `waiting` standing throughout: the due first, else the most urgent.
std::array<uint64_t, 4> run(FairTurns& turns, int count, const FairTurns::Waiting& waiting, const BackgroundShares& shares = {}) {
  std::array<uint64_t, 4> spent{};
  for (int i = 0; i < count; ++i) {
    auto work = WorkClass::speculative;
    for (const auto each : {WorkClass::loader, WorkClass::foreground})
      if (waiting[of(each)]) work = each;
    if (const auto due = turns.next(waiting)) work = *due;
    turns.spent(work, waiting[of(work)], waiting, shares);
    spent[of(work)] += waiting[of(work)];
  }
  return spent;
}

TEST(FairTurns, EachBackgroundClassHasItsShareAndNoMoreWhileForegroundWaits) {
  FairTurns turns;
  EXPECT_EQ(run(turns, 1000, {0, 1, 1, 1}), (std::array<uint64_t, 4>{0, 800, 100, 100}));
}

TEST(FairTurns, SpeculativeHasItsShareOfWhatLoaderWouldTake) {
  FairTurns turns;
  EXPECT_EQ(run(turns, 1000, {0, 0, 1, 1}), (std::array<uint64_t, 4>{0, 0, 900, 100}));
}

TEST(FairTurns, ASharesSizeIsTheCallers) {
  FairTurns turns;
  EXPECT_EQ(run(turns, 1000, {0, 1, 1, 1}, {.loader = 300, .speculative = 50}), (std::array<uint64_t, 4>{0, 650, 300, 50}));
}

// Pieces of different sizes: the share is of the bytes, to within one piece.
TEST(FairTurns, TheShareIsOfTheCostNotOfTheTurns) {
  FairTurns turns;
  const auto spent = run(turns, 10000, {0, 100, 4096, 0});
  const auto total = spent[1] + spent[2];
  EXPECT_NEAR(static_cast<double>(spent[2]), static_cast<double>(total) / 10, 4096.0);
}

// The first turn is the most urgent's: nothing is owed before anything was spent.
TEST(FairTurns, NothingIsOwedAtFirst) {
  FairTurns turns;
  EXPECT_FALSE(turns.next({0, 1, 1, 1}));
  EXPECT_FALSE(turns.due(WorkClass::foreground, 1));
  EXPECT_FALSE(turns.due(WorkClass::control, 1));
}

// A class that had nothing waiting is owed nothing for that time.
TEST(FairTurns, AClassWithNothingWaitingBanksNothing) {
  FairTurns turns;
  run(turns, 1000, {0, 1, 0, 0});
  EXPECT_FALSE(turns.next({0, 1, 1, 1}));
}

// One that waited and could not run (its gate resting) goes first once it can, but not in a burst.
TEST(FairTurns, AClassHeldBackIsOwedNoBurst) {
  FairTurns turns;
  const FairTurns::Waiting waiting{0, 1, 1, 0};
  for (int i = 0; i < 1000; ++i) turns.spent(WorkClass::foreground, 1, waiting, {});
  EXPECT_LE(run(turns, 100, waiting)[of(WorkClass::loader)], 12u);
}

// What a class took of an idle node is not paid back once foreground comes.
TEST(FairTurns, WhatWasTakenOfAnIdleNodeIsNotRepaid) {
  FairTurns turns;
  run(turns, 1000, {0, 0, 1, 0});
  EXPECT_GE(run(turns, 100, {0, 1, 1, 0})[of(WorkClass::loader)], 9u);
}

// Control is outside the shares: what it spends is credited to nobody.
TEST(FairTurns, ControlsSpendingIsNotCounted) {
  FairTurns turns;
  for (int i = 0; i < 1000; ++i) turns.spent(WorkClass::control, 1, {1, 1, 1, 1}, {});
  EXPECT_FALSE(turns.next({0, 1, 1, 1}));
}

TEST(Shares, NeitherClassIsEverStoppedNorIsForeground) {
  EXPECT_THROW(Shares({.loader = 0}), std::invalid_argument);
  EXPECT_THROW(Shares({.speculative = 0}), std::invalid_argument);
  EXPECT_THROW(Shares({.bound = 1000}), std::invalid_argument);
  EXPECT_THROW(Shares({.loader = 300, .speculative = 201, .bound = 500}), std::invalid_argument);
  EXPECT_THROW(Shares({.loader = 600, .speculative = 100, .bound = 500}), std::invalid_argument);
  EXPECT_NO_THROW(Shares({.loader = 300, .speculative = 200, .bound = 500}));
}

TEST(Shares, WithNoDemandEachClassHasItsConfiguredShare) {
  const Shares shares({.loader = 120, .speculative = 80});
  EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 120, .speculative = 80}));
}

// The largest demand, not the sum; gone with its handle.
TEST(Shares, TheLargestDemandForAClassIsItsShare) {
  Shares shares;
  auto repair = shares.demand(WorkClass::loader, "repair");
  EXPECT_EQ(shares.now().loader, 100u);
  repair.set(250);
  {
    auto scrub = shares.demand(WorkClass::loader, "scrub");
    scrub.set(300);
    EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 300, .speculative = 100}));
  }
  EXPECT_EQ(shares.now().loader, 250u);
  repair.set(0);
  EXPECT_EQ(shares.now().loader, 100u);
}

TEST(Shares, ADemandIsKeptBetweenTheConfiguredShareAndTheBound) {
  Shares shares;
  auto loader = shares.demand(WorkClass::loader, "repair");
  loader.set(5);
  EXPECT_EQ(shares.now().loader, 100u);
  loader.set(4000);
  EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 400, .speculative = 100}));
}

// Past the bound together, the more urgent class is served first and the other keeps its configured share.
TEST(Shares, LoaderIsServedBeforeSpeculativeWithinTheBound) {
  Shares shares;
  auto speculative = shares.demand(WorkClass::speculative, "read-ahead");
  speculative.set(1000);
  EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 100, .speculative = 400}));
  auto loader = shares.demand(WorkClass::loader, "repair");
  loader.set(300);
  EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 300, .speculative = 200}));
  loader.set(1000);
  EXPECT_EQ(shares.now(), (BackgroundShares{.loader = 400, .speculative = 100}));
}

TEST(Shares, ADemandIsForABackgroundClassAndSaysWhoseItIs) {
  Shares shares;
  EXPECT_THROW((void)shares.demand(WorkClass::control, "votes"), std::invalid_argument);
  EXPECT_THROW((void)shares.demand(WorkClass::foreground, "users"), std::invalid_argument);
  EXPECT_THROW((void)shares.demand(WorkClass::loader, ""), std::invalid_argument);
}

TEST(Shares, AMovedDemandIsStillOneDemand) {
  Shares shares;
  auto first = shares.demand(WorkClass::loader, "repair");
  first.set(200);
  auto second = std::move(first);
  EXPECT_EQ(shares.now().loader, 200u);
  auto other = shares.demand(WorkClass::loader, "scrub");
  other.set(300);
  other = std::move(second);  // scrub's is withdrawn
  EXPECT_EQ(shares.now().loader, 200u);
  ASSERT_EQ(shares.asked().size(), 1u);
  EXPECT_EQ(shares.asked().front().name, "repair");
  other = Shares::Demand();
  EXPECT_EQ(shares.now().loader, 100u);
  EXPECT_TRUE(shares.asked().empty());
  Shares::Demand().set(500);  // nobody's: asks nothing
}

TEST(Shares, SaysWhoAsksForWhat) {
  Shares shares;
  auto repair = shares.demand(WorkClass::loader, "repair");
  auto ahead = shares.demand(WorkClass::speculative, "read-ahead");
  ahead.set(150);
  const auto asked = shares.asked();
  ASSERT_EQ(asked.size(), 2u);
  EXPECT_EQ(asked[0].name, "repair");
  EXPECT_EQ(asked[0].work, WorkClass::loader);
  EXPECT_EQ(asked[0].thousandths, 0u);
  EXPECT_EQ(asked[1].name, "read-ahead");
  EXPECT_EQ(asked[1].work, WorkClass::speculative);
  EXPECT_EQ(asked[1].thousandths, 150u);
}

// Told the first shares and then each change, and nothing when a demand changes no share.
TEST(Shares, TellsEachChangeOnce) {
  std::vector<BackgroundShares> told;
  std::optional<Shares> shares(std::in_place, ShareConfig{}, [&](const BackgroundShares& now) { told.push_back(now); });
  auto repair = shares->demand(WorkClass::loader, "repair");
  repair.set(50);
  repair.set(200);
  repair.set(200);
  EXPECT_EQ(told, (std::vector<BackgroundShares>{{100, 100}, {200, 100}}));
  // A demand may outlive the shares, and then does nothing.
  shares.reset();
  repair.set(300);
  EXPECT_EQ(told.size(), 2u);
}

// The node's share is the least a gate gives its class; weights that give it more stand.
TEST(Shares, AGateGivesItsClassTheLargerOfItsWeightsAndTheShare) {
  test::SteppedTime time;
  ClassGates gates(&time, {.higher_weight = 95, .own_weight = 5}, {.higher_weight = 1, .own_weight = 1});
  gates.set_shares({.loader = 100, .speculative = 100});
  gates.note(WorkClass::foreground, 1);
  const auto rest = [&](WorkClass work) {
    auto& gate = gates.gate(work);
    gate.started();
    time.advance(std::chrono::milliseconds(10));
    return gate.finished();
  };
  EXPECT_EQ(rest(WorkClass::loader), std::chrono::milliseconds(90));
  EXPECT_EQ(rest(WorkClass::speculative), std::chrono::milliseconds(10));
  time.advance(std::chrono::seconds(1));
  gates.set_shares({.loader = 500, .speculative = 100});
  EXPECT_EQ(rest(WorkClass::loader), std::chrono::milliseconds(10));
  EXPECT_THROW(gates.gate(WorkClass::loader).set_share(0), std::invalid_argument);
  EXPECT_THROW(gates.gate(WorkClass::loader).set_share(1000), std::invalid_argument);
}

// The ledger's floors are the shares of what its reserves leave, and follow them.
TEST(Shares, TheLedgerKeepsEachClassItsShareOfTheRoom) {
  const test::SteppedTime time;
  // 1000 of room beside the control, foreground and reassembly reserves; a data lane's frames leave the last alone.
  RetainedMemoryLedger ledger(1300, 100, 100, 0, 100, &time);
  ledger.set_shares({.loader = 100, .speculative = 100});
  const auto holds = [&](uint64_t bytes) { return bool(ledger.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, bytes)); };
  EXPECT_TRUE(holds(900));
  EXPECT_FALSE(holds(901));
  ledger.set_shares({.loader = 400, .speculative = 100});
  EXPECT_TRUE(holds(600));
  EXPECT_FALSE(holds(601));
  EXPECT_THROW(ledger.set_shares({.loader = 900, .speculative = 200}), std::invalid_argument);
}

// However high the shares rise, foreground can still hold its largest message; one the ledger never could is no matter.
TEST(Shares, TheLedgersFloorsLeaveForegroundItsLargestMessage) {
  const test::SteppedTime time;
  RetainedMemoryLedger ledger(1300, 100, 100, 0, 100, &time);
  ledger.set_shares({.loader = 400, .speculative = 100}, 1000);
  EXPECT_TRUE(ledger.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 1000));
  EXPECT_FALSE(ledger.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 1001));
  const auto kept = ledger.floors({.loader = 400, .speculative = 100}, 1000);
  EXPECT_EQ(kept.loader, 80u);
  EXPECT_EQ(kept.speculative, 20u);
  EXPECT_EQ(ledger.floors({.loader = 400, .speculative = 100}, 5000).loader, 400u);
}

}  // namespace
}  // namespace dannan::sched
