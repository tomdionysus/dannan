//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The retained-memory ledger and the memory limit: the inventory's row
// "three memory reserves plus the reassembly reserve inside one retained
// total; a memory limit shrinks the configured parts pro rata with a MEMORY
// OVER LIMIT warning"; laws 1 to 4, discipline 5.

#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include "dannan/sched/memory_limit.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::sched {
namespace {

using namespace std::chrono_literals;

constexpr auto hosted = memory_owner("test/hosted");

// 1000 bytes: control reserve 100, foreground 200, loader 100, reassembly 50.
RetainedMemoryLedger ledger() { return RetainedMemoryLedger(1000, 100, 200, 100, 50, &ledger_clock); }

// Lir's TSan finding: a call completion still on a shared io context held a lease after
// its node, and so its ledger, was destroyed, and the release read freed memory. A lease
// that outlives its ledger now releases nothing; ASan and TSan would see it otherwise.
TEST(RetainedMemory, ALeaseThatOutlivesItsLedgerReleasesNothing) {
  std::optional<RetainedMemoryLedger::Lease> kept;
  std::optional<RetainedMemoryLedger::Lease> moved;
  {
    auto memory = ledger();
    kept = memory.try_acquire(WorkClass::foreground, hosted, 10);
    moved = memory.try_acquire(WorkClass::foreground, hosted, 20);
    ASSERT_TRUE(kept && *kept);
    ASSERT_TRUE(moved && *moved);
  }
  RetainedMemoryLedger::Lease taken = std::move(*moved);
  kept->reset();
  EXPECT_FALSE(*kept);
  taken.reset();
  EXPECT_FALSE(taken);
}

TEST(RetainedMemory, RefusesReservesThatDoNotFitTheTotal) {
  EXPECT_THROW(RetainedMemoryLedger(0, 1, 1, 1, 1, &ledger_clock), std::invalid_argument);
  EXPECT_THROW(RetainedMemoryLedger(100, 0, 1, 1, 1, &ledger_clock), std::invalid_argument);
  EXPECT_THROW(RetainedMemoryLedger(100, 50, 40, 20, 1, &ledger_clock), std::invalid_argument);
  EXPECT_THROW(RetainedMemoryLedger(100, 10, 10, 10, 0, &ledger_clock), std::invalid_argument);
  EXPECT_THROW(RetainedMemoryLedger(100, 50, 30, 20, 1, &ledger_clock), std::invalid_argument);  // no room left for reassembly
  EXPECT_NO_THROW(RetainedMemoryLedger(100, 50, 30, 10, 1, &ledger_clock));
}

// The clock a wait's deadline is read on comes from the root; there is no default to fall back to.
TEST(RetainedMemory, RefusesToBeBuiltWithoutAClock) { EXPECT_THROW(RetainedMemoryLedger(100, 50, 30, 10, 1, nullptr), std::invalid_argument); }

// Foreground's and loader's reserves may be 0 (0.13.0, the audit): nothing kept back from the
// classes below, so speculative work may hold all that control and reassembly leave.
TEST(RetainedMemory, ForegroundAndLoaderReservesMayBeZero) {
  RetainedMemoryLedger ledger(100, 10, 0, 0, 1, &ledger_clock);
  auto speculative = ledger.try_acquire(WorkClass::speculative, hosted, 90);
  ASSERT_TRUE(speculative);
  EXPECT_FALSE(ledger.try_acquire(WorkClass::foreground, hosted, 1));
  EXPECT_TRUE(ledger.try_acquire(WorkClass::control, hosted, 10));
}

// Law 1: control may use the whole total; nothing else may touch its reserve.
TEST(RetainedMemory, ControlAloneMayUseItsReserve) {
  auto memory = ledger();
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 900);
  ASSERT_TRUE(foreground);
  EXPECT_FALSE(memory.try_acquire(WorkClass::foreground, hosted, 1));
  auto control = memory.try_acquire(WorkClass::control, hosted, 100);
  EXPECT_TRUE(control);
  EXPECT_FALSE(memory.try_acquire(WorkClass::control, hosted, 1));
}

// Law 2: loader and speculative never take the foreground reserve.
TEST(RetainedMemory, LowerClassesLeaveTheForegroundReserve) {
  auto memory = ledger();
  auto loader = memory.try_acquire(WorkClass::loader, hosted, 700);
  ASSERT_TRUE(loader);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 1));
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 200);
  EXPECT_TRUE(foreground);
}

// Law 3: speculative never takes the loader reserve.
TEST(RetainedMemory, SpeculativeLeavesTheLoaderReserve) {
  auto memory = ledger();
  auto speculative = memory.try_acquire(WorkClass::speculative, hosted, 600);
  ASSERT_TRUE(speculative);
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 1));
  auto loader = memory.try_acquire(WorkClass::loader, hosted, 100);
  EXPECT_TRUE(loader);
}

// Law 2's reserved share, in memory: foreground stops short of what loader and speculative are kept, each may hold its
// own floor with foreground full and no more, and what they hold of it already is not kept from foreground twice.
TEST(RetainedMemory, ForegroundLeavesTheBackgroundFloors) {
  auto memory = ledger();
  memory.set_floors(100, 100);
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 700);
  ASSERT_TRUE(foreground);
  EXPECT_FALSE(memory.try_acquire(WorkClass::foreground, hosted, 1));
  auto loader = memory.try_acquire(WorkClass::loader, hosted, 100);
  EXPECT_TRUE(loader);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 1));
  auto speculative = memory.try_acquire(WorkClass::speculative, hosted, 100);
  EXPECT_TRUE(speculative);
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 1));
  EXPECT_TRUE(memory.try_acquire(WorkClass::control, hosted, 100));
  foreground.reset();
  EXPECT_TRUE(memory.try_acquire(WorkClass::foreground, hosted, 700));
}

// A ledger whose floors would leave a class above them nothing is refused, and the floors stay as they were.
TEST(RetainedMemory, RefusesFloorsThatDoNotFitBesideTheReserves) {
  auto memory = ledger();
  EXPECT_NO_THROW(memory.set_floors(325, 325));
  EXPECT_THROW(memory.set_floors(326, 325), std::invalid_argument);
  EXPECT_THROW(memory.set_floors(651, 0), std::invalid_argument);
  EXPECT_THROW(memory.set_floors(1, UINT64_MAX), std::invalid_argument);
  EXPECT_TRUE(memory.try_acquire(WorkClass::foreground, hosted, 250));
  EXPECT_FALSE(memory.try_acquire(WorkClass::foreground, hosted, 251));
}

// What a class could never hold with the floors kept is refused at once, not waited for.
TEST(RetainedMemory, MoreThanTheFloorsLeaveIsRefusedAtOnce) {
  auto memory = ledger();
  memory.set_floors(100, 150);
  EXPECT_TRUE(memory.try_acquire_or_notify(WorkClass::foreground, hosted, 651, [] {}).refused);
  EXPECT_FALSE(memory.try_acquire_or_notify(WorkClass::foreground, hosted, 650, [] {}).refused);
  EXPECT_TRUE(memory.try_acquire_or_notify(WorkClass::loader, hosted, 751, [] {}).refused);
  EXPECT_TRUE(memory.try_acquire_or_notify(WorkClass::speculative, hosted, 801, [] {}).refused);
  EXPECT_TRUE(memory.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 601, [] {}).refused);
  auto why = MemoryRefusal::none;
  EXPECT_FALSE(memory.acquire(WorkClass::foreground, hosted, 651, ledger_clock.now() + 5s, nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::never_fits);
}

// The most each class may ever hold, for each kind of owner (0.16.0): one byte more is refused at once, kept by no retry,
// and the most itself is not. Loader's and speculative's durable budgets bind there, not only the whole: a request between
// the two once waited out its deadline though nothing could ever admit it.
TEST(RetainedMemory, WhatAClassCouldNeverHoldIsRefusedAtOnceWhateverItsOwner) {
  struct Case {
    WorkClass work;
    MemoryOwner owner;
    uint64_t loader_floor, speculative_floor, most;
  };
  for (const auto& c : {
           Case{WorkClass::control, hosted, 0, 0, 1000},
           Case{WorkClass::control, hosted, 100, 150, 1000},
           Case{WorkClass::foreground, hosted, 0, 0, 900},
           Case{WorkClass::foreground, MemoryOwner::bulk_frame, 100, 150, 600},
           Case{WorkClass::loader, hosted, 0, 0, 700},
           Case{WorkClass::loader, hosted, 0, 100, 700},
           Case{WorkClass::loader, hosted, 0, 250, 650},
           Case{WorkClass::loader, MemoryOwner::rpc_frame, 0, 0, 900},
           Case{WorkClass::loader, MemoryOwner::bulk_frame, 0, 0, 850},
           Case{WorkClass::speculative, hosted, 0, 0, 600},
           Case{WorkClass::speculative, hosted, 400, 0, 500},
           // Its own floor is its own, though larger than what its budget leaves.
           Case{WorkClass::speculative, hosted, 0, 650, 650},
           Case{WorkClass::speculative, MemoryOwner::rpc_frame, 0, 0, 900},
           Case{WorkClass::speculative, MemoryOwner::bulk_frame, 0, 0, 850},
       }) {
    const auto what = std::string(work_class_name(c.work)) + " of owner " + std::to_string(static_cast<uint64_t>(c.owner)) + ", floors " +
                      std::to_string(c.loader_floor) + " and " + std::to_string(c.speculative_floor);
    auto memory = ledger();
    memory.set_floors(c.loader_floor, c.speculative_floor);
    const auto over = memory.try_acquire_or_notify(c.work, c.owner, c.most + 1, [] {});
    EXPECT_TRUE(over.refused) << what;
    EXPECT_FALSE(over.lease) << what;
    EXPECT_EQ(memory.stats().release_waiters, 0u) << what;
    EXPECT_TRUE(memory.try_acquire_or_notify(c.work, c.owner, c.most, [] {}).lease) << what;
  }
}

// The same through a wait: it ends at once, before its deadline. The clock stands still, so only the refusal ends it.
TEST(RetainedMemory, AWaitForWhatAClassCouldNeverHoldEndsAtOnce) {
  struct Case {
    WorkClass work;
    MemoryOwner owner;
    bool reclaimable;
    uint64_t most;
  };
  for (const auto& c : {
           Case{WorkClass::loader, hosted, false, 700},
           Case{WorkClass::speculative, hosted, false, 600},
           // Reclaimable bytes borrow what no floor keeps, their own class's included; idle buffers keep to the durable budget.
           Case{WorkClass::loader, hosted, true, 850},
           Case{WorkClass::speculative, hosted, true, 850},
           Case{WorkClass::speculative, MemoryOwner::transfer_buffers, true, 600},
       }) {
    const auto what =
        std::string(work_class_name(c.work)) + (c.reclaimable ? " reclaimable" : " durable") + " of owner " + std::to_string(static_cast<uint64_t>(c.owner));
    test::SteppedTime still;
    RetainedMemoryLedger memory(1000, 100, 200, 100, 50, &still);
    if (c.reclaimable) memory.set_floors(25, 25);
    std::atomic_bool cancelled{false};
    const auto shed = c.reclaimable ? std::function<void()>([] {}) : std::function<void()>{};
    auto waiter = std::async(std::launch::async,
                             [&] { return memory.acquire(c.work, c.owner, c.most + 1, still.now() + 30s, &cancelled, c.reclaimable, shed).has_value(); });
    EXPECT_EQ(waiter.wait_for(5s), std::future_status::ready) << what;
    cancelled = true;
    memory.wake();
    EXPECT_FALSE(waiter.get()) << what;
    EXPECT_TRUE(memory.acquire(c.work, c.owner, c.most, still.now() + 30s, nullptr, c.reclaimable, shed)) << what;
  }
}

// A floor raised while someone waits may leave a request no room ever: it is refused then, not at its deadline, and the
// waiter behind it goes on.
TEST(RetainedMemory, ARaisedFloorRefusesTheWaiterItLeavesNoRoom) {
  test::SteppedTime still;
  RetainedMemoryLedger memory(1000, 100, 200, 100, 50, &still);
  auto held = memory.try_acquire(WorkClass::foreground, hosted, 200);
  ASSERT_TRUE(held);
  std::atomic_bool cancelled{false};
  auto large = std::async(std::launch::async, [&] { return memory.acquire(WorkClass::foreground, hosted, 800, still.now() + 30s, &cancelled).has_value(); });
  while (memory.stats().waits[1] == 0) std::this_thread::yield();
  auto behind = std::async(std::launch::async, [&] { return memory.acquire(WorkClass::foreground, hosted, 100, still.now() + 30s, &cancelled).has_value(); });
  while (memory.stats().waits[1] < 2) std::this_thread::yield();
  memory.set_floors(100, 100);
  EXPECT_EQ(large.wait_for(5s), std::future_status::ready) << "waits for what it can never have";
  EXPECT_EQ(behind.wait_for(5s), std::future_status::ready) << "held back by a waiter that can never be admitted";
  cancelled = true;
  memory.wake();
  EXPECT_FALSE(large.get());
  EXPECT_TRUE(behind.get());
}

// A loader or speculative caller that never waits has what may be shed shed, as a waiter does (0.16.0): without it, it
// was refused for as long as nobody waited.
TEST(RetainedMemory, ATryOfALowerClassHasReclaimableMemoryShed) {
  for (const auto work : {WorkClass::loader, WorkClass::speculative}) {
    auto memory = ledger();
    std::optional<RetainedMemoryLedger::Lease> idle;
    idle = memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 600, true, [&] { idle.reset(); });
    ASSERT_TRUE(idle);
    EXPECT_TRUE(memory.try_acquire(work, hosted, 200)) << work_class_name(work);
    EXPECT_FALSE(idle) << work_class_name(work);
    EXPECT_EQ(memory.stats().shed_requests, 1u) << work_class_name(work);
  }
}

// A try sheds for durable loader and speculative work alone: a pool takes reclaimable bytes under the very lock its own shed
// callback takes, and the reserves already keep room for the classes above.
TEST(RetainedMemory, ATryForReclaimableBytesOrAHigherClassShedsNothing) {
  auto memory = ledger();
  int asked = 0;
  auto idle = memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 600, true, [&] { ++asked; });
  ASSERT_TRUE(idle);
  auto why = MemoryRefusal::none;
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 400, true, [] {}, &why));
  EXPECT_EQ(why, MemoryRefusal::full);
  EXPECT_EQ(asked, 0) << "for reclaimable bytes";
  for (const auto work : {WorkClass::control, WorkClass::foreground}) {
    EXPECT_FALSE(memory.try_acquire(work, hosted, 500, false, {}, &why)) << work_class_name(work);
    EXPECT_EQ(why, MemoryRefusal::full) << work_class_name(work);
    EXPECT_FALSE(memory.try_acquire_under_lock(work, hosted, 500)) << work_class_name(work);
    EXPECT_EQ(asked, 0) << work_class_name(work);
  }
}

// A class's floor is for its durable work: idle buffers larger than the budget are never let in by it.
TEST(RetainedMemory, AFloorLetsInNoIdleBuffersBeyondTheBudget) {
  test::SteppedTime still;
  RetainedMemoryLedger memory(1000, 100, 600, 100, 50, &still);
  memory.set_floors(0, 250);
  auto why = MemoryRefusal::none;
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 201, true, [] {}, &why));
  EXPECT_EQ(why, MemoryRefusal::never_fits);
  EXPECT_TRUE(memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 200, true, [] {}));
}

// Nothing is shed for a try that could never be admitted, nor twice for a holder that has been asked.
TEST(RetainedMemory, ATryShedsNothingInVain) {
  auto memory = ledger();
  int asked = 0;
  auto idle = memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 600, true, [&] { ++asked; });
  ASSERT_TRUE(idle);
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 601));
  EXPECT_EQ(asked, 0);
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 200));
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 200));
  EXPECT_EQ(asked, 1);
}

// A holder may give back on its own executor, after the callback has returned: the try that asked is refused, no thread
// waits, and the next one gets in.
TEST(RetainedMemory, AHolderThatGivesBackOnAnotherExecutorServesTheNextTry) {
  auto memory = ledger();
  std::optional<RetainedMemoryLedger::Lease> idle;
  std::promise<void> asked;
  std::promise<void> refused;
  idle = memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 600, true, [&] { asked.set_value(); });
  ASSERT_TRUE(idle);
  std::thread holder([&] {
    if (asked.get_future().wait_for(10s) != std::future_status::ready) return;
    refused.get_future().wait();
    idle.reset();
  });
  EXPECT_FALSE(memory.try_acquire(WorkClass::speculative, hosted, 200));
  refused.set_value();
  holder.join();
  EXPECT_FALSE(idle) << "the holder was never asked";
  EXPECT_TRUE(memory.try_acquire(WorkClass::speculative, hosted, 200));
}

// A caller that holds a lock has the pool's idle buffers shed and no one else's callback run: a session asks under its own
// lock, and a holder's callback may wait for a lock whose owner is sending on that session (0.16.0).
TEST(RetainedMemory, ATryUnderALockShedsIdleBuffersAndCallsNoOtherHolder) {
  test::SteppedTime still;
  RetainedMemoryLedger memory(1000, 100, 200, 100, 50, &still);
  int asked = 0;
  std::optional<RetainedMemoryLedger::Lease> cache = memory.try_acquire(WorkClass::speculative, hosted, 300, true, [&] {
    ++asked;
    cache.reset();
  });
  ASSERT_TRUE(cache);
  std::optional<RetainedMemoryLedger::Lease> idle = memory.try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, 500, true, [&] { idle.reset(); });
  ASSERT_TRUE(idle);
  // 800 of 900 used: 400 fits once the idle buffers are gone, the cache still held.
  EXPECT_TRUE(memory.try_acquire_under_lock(WorkClass::loader, hosted, 400));
  EXPECT_FALSE(idle);
  EXPECT_EQ(asked, 0);
  // What only the cache's bytes would make room for is refused here, and served by a try that may ask for them.
  EXPECT_FALSE(memory.try_acquire_under_lock(WorkClass::loader, hosted, 650));
  EXPECT_EQ(asked, 0);
  EXPECT_TRUE(cache);
  EXPECT_TRUE(memory.try_acquire(WorkClass::loader, hosted, 650));
  EXPECT_EQ(asked, 1);
}

// A refusal says why, to a caller that asks, and each end of a wait has a count of its own (0.16.0): the cancelled, the
// late and the stopped were one figure, and what could never fit was none.
TEST(RetainedMemory, ARefusalSaysWhyAndIsCountedAsItself) {
  auto memory = ledger();
  auto why = MemoryRefusal::full;
  auto held = memory.try_acquire(WorkClass::loader, hosted, 700, false, {}, &why);
  ASSERT_TRUE(held);
  EXPECT_EQ(why, MemoryRefusal::none);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 1, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::full);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 701, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::never_fits);
  EXPECT_TRUE(memory.try_acquire_or_notify(WorkClass::loader, hosted, 701, [] {}).refused);
  why = MemoryRefusal::none;
  EXPECT_FALSE(memory.acquire(WorkClass::loader, hosted, 701, ledger_clock.now() + 5s, nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::never_fits);
  EXPECT_FALSE(memory.acquire(WorkClass::loader, hosted, 1, ledger_clock.now(), nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::deadline);
  std::atomic_bool cancelled{true};
  EXPECT_FALSE(memory.acquire(WorkClass::loader, hosted, 1, ledger_clock.now() + 5s, &cancelled, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::cancelled);
  EXPECT_TRUE(memory.acquire(WorkClass::foreground, hosted, 1, ledger_clock.now() + 5s, nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::none);
  auto stats = memory.stats();
  EXPECT_EQ(stats.never_fit_refusals, 3u);
  EXPECT_EQ(stats.deadline_waits, 1u);
  EXPECT_EQ(stats.cancelled_waits, 1u);
  EXPECT_EQ(stats.stopped_waits, 0u);
  memory.stop();
  EXPECT_FALSE(memory.acquire(WorkClass::loader, hosted, 1, ledger_clock.now() + 5s, nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::stopped);
  why = MemoryRefusal::none;
  EXPECT_FALSE(memory.try_acquire(WorkClass::control, hosted, 1, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::stopped);
  stats = memory.stats();
  EXPECT_EQ(stats.stopped_waits, 1u);
  EXPECT_EQ(stats.never_fit_refusals, 3u);
  EXPECT_EQ(stats.deadline_waits, 1u);
  EXPECT_EQ(stats.cancelled_waits, 1u);
}

// Reclaimable bytes, a pool's idle buffers say, do not use a floor up: they are given back when asked.
TEST(RetainedMemory, ReclaimableBytesDoNotFillAFloor) {
  auto memory = ledger();
  memory.set_floors(100, 100);
  auto idle = memory.try_acquire(WorkClass::speculative, hosted, 100, true, [] {});
  ASSERT_TRUE(idle);
  EXPECT_FALSE(memory.try_acquire(WorkClass::foreground, hosted, 601));
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 600);
  ASSERT_TRUE(foreground);
  EXPECT_TRUE(memory.try_acquire(WorkClass::speculative, hosted, 100));
}

// A floor lowered while someone waits on it is told: the waiter goes on, and a kept retry is called.
TEST(RetainedMemory, ALoweredFloorIsToldToThoseWaiting) {
  auto memory = ledger();
  memory.set_floors(100, 100);
  auto held = memory.try_acquire(WorkClass::foreground, hosted, 700);
  ASSERT_TRUE(held);
  int retried = 0;
  EXPECT_FALSE(memory.try_acquire_or_notify(WorkClass::foreground, hosted, 100, [&] { ++retried; }).lease);
  auto waiter = std::async(std::launch::async, [&] { return memory.acquire(WorkClass::foreground, hosted, 100, ledger_clock.now() + 30s).has_value(); });
  while (memory.stats().waits[1] == 0) std::this_thread::yield();
  memory.set_floors(0, 0);
  EXPECT_TRUE(waiter.get());
  EXPECT_GE(retried, 1);
}

// Background work waiting on its own floor is woken by a release though a foreground waiter is ahead and still does
// not fit, and one floor's waiters are served in the order they came: the small one behind does not pass the large.
TEST(RetainedMemory, AFloorsWaitersGoOnPastAWaitingForegroundInTheirOrder) {
  auto memory = ledger();
  memory.set_floors(100, 100);
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 700);
  auto loader = memory.try_acquire(WorkClass::loader, hosted, 60);
  auto rest = memory.try_acquire(WorkClass::loader, hosted, 40);
  ASSERT_TRUE(foreground && loader && rest);
  std::atomic_bool cancelled{false};
  auto ahead = std::async(std::launch::async, [&] { return memory.acquire(WorkClass::foreground, hosted, 300, {}, &cancelled).has_value(); });
  while (memory.stats().waits[1] == 0) std::this_thread::yield();
  auto large = std::async(std::launch::async, [&] { return memory.acquire(WorkClass::loader, hosted, 80, ledger_clock.now() + 30s); });
  while (memory.stats().waits[2] == 0) std::this_thread::yield();
  rest.reset();
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 40)) << "the large waiter was passed";
  loader.reset();
  EXPECT_TRUE(large.get()) << "not woken while foreground waits";
  cancelled = true;
  memory.wake();
  EXPECT_FALSE(ahead.get());
}

TEST(RetainedMemory, ALeaseReleasesItsBytesWhenItGoes) {
  auto memory = ledger();
  {
    auto lease = memory.try_acquire(WorkClass::foreground, hosted, 300);
    ASSERT_TRUE(lease);
    EXPECT_EQ(lease->bytes(), 300u);
    EXPECT_EQ(memory.stats().used_bytes, 300u);
    auto moved = std::move(*lease);
    EXPECT_EQ(memory.stats().used_bytes, 300u);
  }
  EXPECT_EQ(memory.stats().used_bytes, 0u);
  EXPECT_EQ(memory.stats().peak_used_bytes, 300u);
}

TEST(RetainedMemory, AZeroByteRequestIsChargedOneByte) {
  auto memory = ledger();
  auto lease = memory.try_acquire(WorkClass::loader, hosted, 0);
  ASSERT_TRUE(lease);
  EXPECT_EQ(memory.stats().used_bytes, 1u);
}

TEST(RetainedMemory, CountsBytesPerOwner) {
  auto memory = ledger();
  auto a = memory.try_acquire(WorkClass::loader, hosted, 10);
  auto b = memory.try_acquire(WorkClass::loader, MemoryOwner::rpc_frame, 20);
  const auto stats = memory.stats();
  EXPECT_EQ(stats.owner_bytes.at(hosted), 10u);
  EXPECT_EQ(stats.owner_bytes.at(MemoryOwner::rpc_frame), 20u);
}

// Every figure can be read by name: Dannan's own always, a hosted system's once it is added. One
// charged and never added keeps its figure, without a name.
TEST(RetainedMemory, NamesTheOwnersHoldingBytes) {
  auto memory = ledger();
  EXPECT_EQ(memory.add_owner("test/hosted"), hosted);
  EXPECT_EQ(memory.add_owner("test/hosted"), hosted);
  constexpr auto unnamed = memory_owner("test/unnamed");
  std::vector<RetainedMemoryLedger::Lease> held;
  for (const auto owner : {MemoryOwner::rpc_frame, MemoryOwner::transfer_buffers, MemoryOwner::deferred_reply, MemoryOwner::bulk_frame, MemoryOwner::fetch_kept,
                           MemoryOwner::hosted, hosted, unnamed}) {
    auto lease = memory.try_acquire(WorkClass::control, owner, 10);
    ASSERT_TRUE(lease);
    held.push_back(std::move(*lease));
  }
  const std::map<MemoryOwner, std::string> names = {
      {MemoryOwner::rpc_frame, "dannan/rpc-frame"},
      {MemoryOwner::transfer_buffers, "dannan/transfer-buffers"},
      {MemoryOwner::deferred_reply, "dannan/deferred-reply"},
      {MemoryOwner::bulk_frame, "dannan/bulk-frame"},
      {MemoryOwner::fetch_kept, "dannan/fetch-kept"},
      {MemoryOwner::hosted, "dannan/hosted"},
      {hosted, "test/hosted"},
  };
  const auto stats = memory.stats();
  EXPECT_EQ(stats.owner_names, names);
  EXPECT_EQ(stats.owner_bytes.at(unnamed), 10u);
  held.clear();
  EXPECT_TRUE(memory.stats().owner_names.empty());
}

TEST(RetainedMemory, RefusesAnOwnerNameThatIsNotWellFormed) {
  auto memory = ledger();
  EXPECT_THROW((void)memory.add_owner("hosted"), std::invalid_argument);
  EXPECT_THROW((void)memory.add_owner(""), std::invalid_argument);
}

// Inbound reassembly gets a small reserve ahead of the lower-class gates and
// is exempt from the durable-lower budget: it is what releases that budget,
// since publication holds its bytes until a peer's confirmation is
// reassembled. Control's reserve still binds it.
TEST(RetainedMemory, ReassemblyIsNeverHeldBehindTheDurableLowerBudget) {
  auto memory = ledger();
  auto loader = memory.try_acquire(WorkClass::loader, hosted, 700);
  ASSERT_TRUE(loader);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 1));
  auto frame = memory.try_acquire(WorkClass::loader, MemoryOwner::rpc_frame, 200);
  EXPECT_TRUE(frame);
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, MemoryOwner::rpc_frame, 1));
}

// The reassembly reserve sits below the waiter gate: while foreground work
// waits, reassembly stands aside like any other lower-class work (law 2).
TEST(RetainedMemory, ReassemblyStandsAsideForWaitingForegroundWork) {
  auto memory = ledger();
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 850);
  ASSERT_TRUE(foreground);
  std::thread waiter([&] { EXPECT_TRUE(memory.acquire(WorkClass::foreground, hosted, 100, {})); });
  while (memory.stats().waits[static_cast<size_t>(WorkClass::foreground)] == 0) std::this_thread::yield();
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, MemoryOwner::rpc_frame, 10));
  foreground.reset();
  waiter.join();
  EXPECT_TRUE(memory.try_acquire(WorkClass::loader, MemoryOwner::rpc_frame, 10));
}

// Lower classes stand aside while a higher one is waiting.
TEST(RetainedMemory, ALowerClassDoesNotOvertakeAWaitingHigherOne) {
  auto memory = ledger();
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 850);
  ASSERT_TRUE(foreground);
  std::atomic_bool waiting{false};
  std::thread waiter([&] {
    waiting = true;
    auto lease = memory.acquire(WorkClass::foreground, hosted, 100, {});
    EXPECT_TRUE(lease);
  });
  while (memory.stats().waits[static_cast<size_t>(WorkClass::foreground)] == 0) std::this_thread::yield();
  EXPECT_FALSE(memory.try_acquire(WorkClass::loader, hosted, 10));
  foreground.reset();
  waiter.join();
}

// Reclaimable memory may borrow idle headroom only if it can give it back: a
// higher class that would wait asks for it, and the lower holder sheds.
TEST(RetainedMemory, AHigherClassMakesReclaimableLowerMemoryShed) {
  auto memory = ledger();
  std::optional<RetainedMemoryLedger::Lease> cache;
  cache = memory.try_acquire(WorkClass::speculative, hosted, 800, true, [&] { cache.reset(); });
  ASSERT_TRUE(cache);
  auto foreground = memory.acquire(WorkClass::foreground, hosted, 500, {});
  EXPECT_TRUE(foreground);
  EXPECT_FALSE(cache.has_value());
  EXPECT_EQ(memory.stats().shed_requests, 1u);
}

TEST(RetainedMemory, ReclaimableMemoryNeedsAShedCallback) {
  auto memory = ledger();
  EXPECT_THROW(memory.try_acquire(WorkClass::loader, hosted, 10, true), std::invalid_argument);
}

// Recovery of acknowledged work is never refused; the overcommit blocks new
// admissions until it drains.
TEST(RetainedMemory, RestoreIsNeverRefusedAndBlocksNewAdmissions) {
  auto memory = ledger();
  auto restored = memory.restore(WorkClass::loader, hosted, 1500);
  EXPECT_EQ(memory.stats().used_bytes, 1500u);
  EXPECT_EQ(memory.stats().restored_bytes, 1500u);
  EXPECT_FALSE(memory.try_acquire(WorkClass::control, hosted, 1));
  restored = RetainedMemoryLedger::Lease{};
  EXPECT_TRUE(memory.try_acquire(WorkClass::control, hosted, 1));
}

TEST(RetainedMemory, AWaitEndsOnCancellation) {
  auto memory = ledger();
  auto all = memory.try_acquire(WorkClass::control, hosted, 1000);
  ASSERT_TRUE(all);
  std::atomic_bool cancelled{false};
  std::optional<RetainedMemoryLedger::Lease> got;
  bool returned = false;
  std::thread waiter([&] {
    got = memory.acquire(WorkClass::loader, hosted, 10, {}, &cancelled);
    returned = true;
  });
  while (memory.stats().waits[static_cast<size_t>(WorkClass::loader)] == 0) std::this_thread::yield();
  cancelled = true;
  memory.wake();
  waiter.join();
  EXPECT_TRUE(returned);
  EXPECT_FALSE(got.has_value());
  EXPECT_EQ(memory.stats().cancelled_waits, 1u);
}

TEST(RetainedMemory, AWaitEndsAtItsDeadline) {
  auto memory = ledger();
  auto all = memory.try_acquire(WorkClass::control, hosted, 1000);
  ASSERT_TRUE(all);
  EXPECT_FALSE(memory.acquire(WorkClass::loader, hosted, 10, Clock::now() + std::chrono::milliseconds(20)));
}

TEST(RetainedMemory, StoppingReleasesEveryWaiterEmpty) {
  auto memory = ledger();
  auto all = memory.try_acquire(WorkClass::control, hosted, 1000);
  ASSERT_TRUE(all);
  std::optional<RetainedMemoryLedger::Lease> got;
  std::thread waiter([&] { got = memory.acquire(WorkClass::foreground, hosted, 10, {}); });
  while (memory.stats().waits[static_cast<size_t>(WorkClass::foreground)] == 0) std::this_thread::yield();
  memory.stop();
  waiter.join();
  EXPECT_FALSE(got.has_value());
  EXPECT_FALSE(memory.try_acquire(WorkClass::control, hosted, 1));
}

TEST(RetainedMemory, ARequestLargerThanItsClassCanEverHaveIsRefusedAtOnce) {
  auto memory = ledger();
  auto why = MemoryRefusal::none;
  EXPECT_FALSE(memory.acquire(WorkClass::foreground, hosted, 901, ledger_clock.now() + 5s, nullptr, false, {}, &why));
  EXPECT_EQ(why, MemoryRefusal::never_fits);
}

// Discipline 5's guard on the parts: over the limit, every part and every
// reserve shrinks by the same fraction, never below 1 MiB, and the node is
// told once what changed.
TEST(MemoryLimit, UnderTheLimitNothingChanges) {
  MemoryPlan plan{{{"a", 100ull << 20}, {"b", 100ull << 20}}, {{"control", 10ull << 20}}};
  EXPECT_FALSE(fit_to_limit(300ull << 20, plan).has_value());
  EXPECT_EQ(plan.parts[0].bytes, 100ull << 20);
  EXPECT_FALSE(fit_to_limit(0, plan).has_value());
}

TEST(MemoryLimit, OverTheLimitEveryPartAndReserveShrinksByTheSameFraction) {
  MemoryPlan plan{
      {{"dht.metadata_materialization_cache_bytes", 128ull << 20}, {"runtime.retained_memory_bytes", 768ull << 20}, {"storage.ledger_cache", 128ull << 20}},
      {{"control", 64ull << 20}, {"foreground", 192ull << 20}, {"loader", 64ull << 20}, {"reassembly", 32ull << 20}}};
  const auto warning = fit_to_limit(512ull << 20, plan);
  ASSERT_TRUE(warning.has_value());
  EXPECT_EQ(plan.parts[0].bytes, 64ull << 20);
  EXPECT_EQ(plan.parts[1].bytes, 384ull << 20);
  EXPECT_EQ(plan.parts[2].bytes, 64ull << 20);
  EXPECT_EQ(plan.reserves[1].bytes, 96ull << 20);
  EXPECT_EQ(plan.reserves[3].bytes, 16ull << 20);
  EXPECT_EQ(warning->rfind("MEMORY OVER LIMIT: the configured parts total 1024M, over runtime.memory_bytes 512M", 0), 0u);
  EXPECT_NE(warning->find("runtime.retained_memory_bytes 768M to 384M"), std::string::npos);
  EXPECT_NE(warning->find("(in-flight reserves control 64M to 32M"), std::string::npos);
}

TEST(MemoryLimit, NoPartShrinksBelowOneMebibyte) {
  MemoryPlan plan{{{"a", 2ull << 20}, {"b", 2000ull << 20}}, {}};
  ASSERT_TRUE(fit_to_limit(10ull << 20, plan).has_value());
  EXPECT_EQ(plan.parts[0].bytes, 1ull << 20);
}

// The floor is the caller's (0.13.0, the audit): with none, a part shrinks by the fraction alone.
TEST(MemoryLimit, TheFloorIsTheCallers) {
  MemoryPlan plan{{{"a", 2ull << 20}, {"b", 2000ull << 20}}, {}};
  ASSERT_TRUE(fit_to_limit(10ull << 20, plan, 0).has_value());
  EXPECT_LT(plan.parts[0].bytes, 1ull << 20);
  EXPECT_EQ(plan.parts[0].bytes, (2ull << 20) * (10ull << 20) / (2002ull << 20));
}

// Macha's rule for the reassembly reserve: a queued lower waiter does not shut
// reassembly out of it, a queued foreground does, and it is bounded, not absolute.
TEST(RetainedMemory, ReassemblyUsesItsReserveBesideALowerWaiter) {
  constexpr auto other_owner = memory_owner("test/other");
  RetainedMemoryLedger ledger(100, 10, 30, 10, 5, &ledger_clock);
  auto publication = ledger.try_acquire(WorkClass::loader, other_owner, 60);
  ASSERT_TRUE(publication.has_value());
  std::atomic_bool cancel_lower{false};
  std::thread lower([&] { (void)ledger.acquire(WorkClass::loader, other_owner, 40, {}, &cancel_lower); });
  for (int i = 0; i < 2000 && ledger.stats().waits[2] == 0; ++i) std::this_thread::sleep_for(1ms);
  ASSERT_GT(ledger.stats().waits[2], 0u);
  std::atomic_bool cancel_viewer{false};
  std::thread viewer([&] { (void)ledger.acquire(WorkClass::foreground, other_owner, 40, {}, &cancel_viewer); });
  for (int i = 0; i < 2000 && ledger.stats().waits[1] == 0; ++i) std::this_thread::sleep_for(1ms);
  ASSERT_GT(ledger.stats().waits[1], 0u);
  // A queued foreground always outranks reassembly.
  EXPECT_FALSE(ledger.try_acquire(WorkClass::speculative, MemoryOwner::rpc_frame, 1).has_value());
  cancel_viewer = true;
  ledger.wake();
  viewer.join();
  {
    auto inside = ledger.try_acquire(WorkClass::speculative, MemoryOwner::rpc_frame, 4);
    ASSERT_TRUE(inside.has_value());
    // Beyond the reserve it defers.
    EXPECT_FALSE(ledger.try_acquire(WorkClass::speculative, MemoryOwner::rpc_frame, 4).has_value());
    // The reserve is for reassembly only.
    EXPECT_FALSE(ledger.try_acquire(WorkClass::speculative, other_owner, 1).has_value());
  }
  cancel_lower = true;
  ledger.wake();
  lower.join();
  publication.reset();
  EXPECT_EQ(ledger.stats().used_bytes, 0u);
}

// Law 1 for the control lane (on a node of Ilmarinen's, 2026-12-03): a data lane's reassembly never
// takes the reassembly reserve, so however full the data lane runs, the control lane's
// foreground frames still have room. Total 100: control 10, reassembly 20, so a data lane's
// foreground stops at 70 and the control lane's goes on to 90.
TEST(RetainedMemory, ADataLaneLeavesTheReassemblyReserveToTheControlLane) {
  RetainedMemoryLedger ledger(100, 10, 0, 0, 20, &ledger_clock);
  auto data = ledger.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 70);
  ASSERT_TRUE(data.has_value());
  EXPECT_FALSE(ledger.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 1).has_value());
  EXPECT_FALSE(ledger.try_acquire(WorkClass::loader, MemoryOwner::bulk_frame, 1).has_value());
  auto control_lane = ledger.try_acquire(WorkClass::foreground, MemoryOwner::rpc_frame, 20);
  ASSERT_TRUE(control_lane.has_value());
  // Control's own reserve is untouched by either.
  EXPECT_TRUE(ledger.try_acquire(WorkClass::control, MemoryOwner::rpc_frame, 10).has_value());
  EXPECT_EQ(ledger.stats().owner_bytes.at(MemoryOwner::bulk_frame), 70u);
}

// A data lane's reassembly is bounded by the transport's own limits, as the control lane's is:
// it is exempt from the durable-lower budget, never from the reserves above it.
TEST(RetainedMemory, ADataLanesLowerFramesSkipTheDurableLowerBudget) {
  RetainedMemoryLedger ledger(100, 10, 30, 10, 5, &ledger_clock);
  // Loader's durable budget is 60 (100 less control's 10 and foreground's 30); a data lane's
  // loader frames go past it, to 85: 100 less control's 10 and the reassembly reserve's 5.
  auto data = ledger.try_acquire(WorkClass::loader, MemoryOwner::bulk_frame, 85);
  ASSERT_TRUE(data.has_value());
  EXPECT_FALSE(ledger.try_acquire(WorkClass::loader, MemoryOwner::bulk_frame, 1).has_value());
}

// Never waits and never blocks a thread: what cannot be held now is told to try again, once,
// when memory is released (a session's reader pauses on it rather than failing).
TEST(RetainedMemory, WhatCannotBeHeldNowIsToldWhenMemoryIsReleased) {
  RetainedMemoryLedger ledger(100, 10, 0, 0, 20, &ledger_clock);
  auto first = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 70, [] { FAIL() << "admitted: no retry"; });
  ASSERT_TRUE(first.lease.has_value());
  EXPECT_FALSE(first.refused);
  std::atomic<int> retries{0};
  auto second = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 10, [&] { ++retries; });
  EXPECT_FALSE(second.lease.has_value());
  EXPECT_FALSE(second.refused);
  EXPECT_EQ(retries.load(), 0);
  // Another holder's release, not this one's own: the retry runs once.
  auto other = ledger.try_acquire(WorkClass::control, MemoryOwner::rpc_frame, 5);
  ASSERT_TRUE(other.has_value());
  other.reset();
  EXPECT_EQ(retries.load(), 1);
  first.lease.reset();
  EXPECT_EQ(retries.load(), 1);
  auto third = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 10, [&] { ++retries; });
  EXPECT_TRUE(third.lease.has_value());
}

// What a class could never hold is refused at once and never waited for: more than the data
// lane's share, or anything once the ledger stops. A waiter is told when it stops.
TEST(RetainedMemory, WhatCouldNeverBeHeldIsRefusedAndAStopTellsTheWaiters) {
  RetainedMemoryLedger ledger(100, 10, 0, 0, 20, &ledger_clock);
  bool called = false;
  auto too_big = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 71, [&] { called = true; });
  EXPECT_FALSE(too_big.lease.has_value());
  EXPECT_TRUE(too_big.refused);
  // The control lane's share is larger.
  auto control_lane = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::rpc_frame, 71, [] {});
  EXPECT_TRUE(control_lane.lease.has_value());
  int stopped = 0;
  auto waiting = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 50, [&] { ++stopped; });
  ASSERT_FALSE(waiting.lease.has_value());
  ASSERT_FALSE(waiting.refused);
  ledger.stop();
  EXPECT_EQ(stopped, 1);
  const auto after = ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::bulk_frame, 1, [&] { called = true; });
  EXPECT_TRUE(after.refused);
  EXPECT_FALSE(called);
}

// --- The order waiters are served in (Decisions 2026-12-15): by class, highest first, then by arrival.

uint64_t waits(const RetainedMemoryLedger& memory, WorkClass work) { return memory.stats().waits[static_cast<size_t>(work)]; }

// Class comes first: control that arrives behind a data lane's head is admitted at the release that has room for
// it and not for the head.
TEST(RetainedMemory, AControlWaiterBehindABulkHeadIsAdmittedFirst) {
  auto memory = ledger();
  auto most = memory.try_acquire(WorkClass::foreground, hosted, 800);
  auto rest = memory.try_acquire(WorkClass::foreground, hosted, 100);
  ASSERT_TRUE(most && rest);
  std::atomic_bool cancel_bulk{false};
  std::thread bulk([&] { EXPECT_FALSE(memory.acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 850, {}, &cancel_bulk)); });
  while (waits(memory, WorkClass::foreground) == 0) std::this_thread::yield();
  std::promise<bool> admitted;
  std::thread control([&] { admitted.set_value(memory.acquire(WorkClass::control, hosted, 150, {}).has_value()); });
  while (waits(memory, WorkClass::control) == 0) std::this_thread::yield();
  // 800 held: room for control's 150, not for the head's 850.
  rest.reset();
  auto told = admitted.get_future();
  EXPECT_EQ(told.wait_for(10s), std::future_status::ready) << "control waited behind the head";
  memory.stop();
  control.join();
  bulk.join();
  EXPECT_TRUE(told.get());
}

// A head waiting on its own owner's share holds back no other owner: a data lane at its share waits, and other
// work, from the shared room, goes past it.
TEST(RetainedMemory, AHeadWaitingOnItsOwnOwnersShareHoldsBackNoOtherOwner) {
  RetainedMemoryLedger memory(100, 10, 0, 0, 20, &ledger_clock);
  auto data = memory.try_acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 70);
  ASSERT_TRUE(data.has_value());
  std::atomic_bool cancel{false};
  std::thread waiter([&] { (void)memory.acquire(WorkClass::foreground, MemoryOwner::bulk_frame, 10, {}, &cancel); });
  while (waits(memory, WorkClass::foreground) == 0) std::this_thread::yield();
  EXPECT_TRUE(memory.try_acquire(WorkClass::foreground, hosted, 10).has_value());
  cancel = true;
  memory.wake();
  waiter.join();
}

// A try-once never goes ahead of a waiter that holds back: try_acquire is refused while it waits, and
// try_acquire_or_notify keeps its retry, called at the next release.
TEST(RetainedMemory, ATryIsRefusedWhileALargerWaiterHoldsBack) {
  auto memory = ledger();
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 850);
  ASSERT_TRUE(foreground);
  std::thread waiter([&] { EXPECT_TRUE(memory.acquire(WorkClass::foreground, hosted, 100, {})); });
  while (waits(memory, WorkClass::foreground) == 0) std::this_thread::yield();
  // 50 free: room for 10, but the waiter came first.
  EXPECT_FALSE(memory.try_acquire(WorkClass::foreground, hosted, 10));
  std::atomic<int> retries{0};
  auto attempt = memory.try_acquire_or_notify(WorkClass::foreground, hosted, 10, [&] { ++retries; });
  EXPECT_FALSE(attempt.lease.has_value());
  EXPECT_FALSE(attempt.refused);
  foreground.reset();
  waiter.join();
  EXPECT_EQ(retries.load(), 1);
}

// A retry held back by a waiter is called when that waiter leaves, with nothing released: here the waiter is
// cancelled.
TEST(RetainedMemory, ARetryHeldBackByAWaiterIsCalledWhenTheWaiterLeaves) {
  auto memory = ledger();
  auto foreground = memory.try_acquire(WorkClass::foreground, hosted, 850);
  ASSERT_TRUE(foreground);
  std::atomic_bool cancel{false};
  std::thread waiter([&] { EXPECT_FALSE(memory.acquire(WorkClass::foreground, hosted, 100, {}, &cancel)); });
  while (waits(memory, WorkClass::foreground) == 0) std::this_thread::yield();
  std::promise<void> retried;
  auto attempt = memory.try_acquire_or_notify(WorkClass::foreground, hosted, 10, [&] { retried.set_value(); });
  EXPECT_FALSE(attempt.lease.has_value());
  cancel = true;
  memory.wake();
  EXPECT_EQ(retried.get_future().wait_for(10s), std::future_status::ready) << "the retry was not called when the waiter left";
  waiter.join();
}

}  // namespace
}  // namespace dannan::sched
