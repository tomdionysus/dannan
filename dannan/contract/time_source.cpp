//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/contract/time_source.h"

#include <ctime>

namespace dannan::contract {

TimePoint BootTimeSource::now() const noexcept {
#ifdef CLOCK_BOOTTIME
  constexpr clockid_t counts_sleep = CLOCK_BOOTTIME;
#else
  constexpr clockid_t counts_sleep = CLOCK_MONOTONIC_RAW;
#endif
  // Cannot fail: the clock is one the system has, and the address is good.
  timespec read{};
  clock_gettime(counts_sleep, &read);
  return TimePoint(std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(read.tv_sec) + std::chrono::nanoseconds(read.tv_nsec)));
}

std::chrono::milliseconds BootTimeSource::wake_within(std::chrono::milliseconds remaining) const noexcept { return remaining; }

}  // namespace dannan::contract
