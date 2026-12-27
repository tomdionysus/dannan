//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <chrono>

#include "dannan/contract/time_source.h"

namespace dannan::contract {
namespace {

using std::chrono::milliseconds;

TEST(ContractTimeSource, TheBootTimeGoesOnWithTheSteadyTimeWhileTheMachineIsAwake) {
  const SteadyTimeSource steady;
  const BootTimeSource boot;
  const TimePoint boot_before = boot.now();
  const TimePoint steady_before = steady.now();
  while (steady.now() - steady_before < milliseconds(20)) {
  }
  const TimePoint steady_after = steady.now();
  const TimePoint boot_after = boot.now();
  EXPECT_GE(boot_after - boot_before, (steady_after - steady_before) * 9 / 10);
}

TEST(ContractTimeSource, AWaitOnTheBootTimeIsOneTimer) { EXPECT_EQ(BootTimeSource().wake_within(milliseconds(5000)), milliseconds(5000)); }

}  // namespace
}  // namespace dannan::contract
