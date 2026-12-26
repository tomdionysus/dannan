//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "dannan/sched/shares.h"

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

}  // namespace
}  // namespace dannan::sched
