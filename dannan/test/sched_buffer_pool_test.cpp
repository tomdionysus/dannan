//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The node's pool of large transfer buffers (0.11.0; Dagda's numbers, the maintainer's yes): a
// block of an extent's size is reused rather than freed and allocated again, since glibc's
// sliding mmap threshold keeps each freed 16 MiB block in a per-thread arena for good. Bounded
// in bytes held, charged to the retained-memory ledger, safe from any thread and after its node
// has gone.

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

#include "dannan/sched/buffer_pool.h"

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::sched {
namespace {

constexpr size_t mib = 1024 * 1024;

Bytes filled(size_t n) {
  Bytes out(n, 0x5a);
  return out;
}

// A host sizes its own windows to fit inside the pool (Dagda's repair, 0.11.1), so it reads the
// pool's bound and floor rather than restating the node's defaults.
TEST(BufferPool, ItsBoundAndFloorAreReadable) {
  const BufferPool pool(64 * mib, mib);
  EXPECT_EQ(pool.bound(), 64 * mib);
  EXPECT_EQ(pool.floor(), mib);
}

TEST(BufferPool, ABufferGivenBackIsTakenAgain) {
  BufferPool pool(64 * mib, mib);
  auto first = pool.take(16 * mib);
  EXPECT_EQ(first.size(), 0u);
  EXPECT_GE(first.capacity(), 16 * mib);
  first.resize(16 * mib);
  const auto* block = first.data();
  pool.give(std::move(first));
  EXPECT_EQ(pool.stats().held_bytes, 16 * mib);
  auto again = pool.take(16 * mib - 36);
  EXPECT_EQ(again.data(), block);
  EXPECT_EQ(again.size(), 0u);
  EXPECT_EQ(pool.stats().held_bytes, 0u);
  EXPECT_EQ(pool.stats().reused, 1u);
}

// How much larger than asked for a held buffer may be is the caller's (0.13.0, the audit): with a
// factor of 16 a 1 MiB take is answered by a 16 MiB block; with 1, only a whole-size take is.
TEST(BufferPool, TheReuseFactorIsTheCallers) {
  BufferPool wide(64 * mib, mib, nullptr, 16);
  wide.give(filled(16 * mib));
  EXPECT_GE(wide.take(mib).capacity(), 16 * mib);
  EXPECT_EQ(wide.stats().reused, 1u);
  BufferPool exact(64 * mib, mib, nullptr, 1);
  exact.give(filled(16 * mib));
  EXPECT_EQ(exact.take(16 * mib - 1).capacity(), 16 * mib - 1);
  EXPECT_EQ(exact.stats().reused, 0u);
  EXPECT_GE(exact.take(16 * mib).capacity(), 16 * mib);
  EXPECT_EQ(exact.stats().reused, 1u);
  BufferPool zero(64 * mib, mib, nullptr, 0);
  zero.give(filled(2 * mib));
  EXPECT_EQ(zero.take(mib).capacity(), mib);
}

// Never much larger than asked for: a 1 MiB request does not take a 16 MiB block the next
// extent would want (Dagda).
TEST(BufferPool, ABufferMoreThanTwiceTheRequestIsLeftForALargerOne) {
  BufferPool pool(64 * mib, mib);
  pool.give(filled(16 * mib));
  auto small = pool.take(mib);
  EXPECT_EQ(small.capacity(), mib);
  EXPECT_EQ(pool.stats().held_bytes, 16 * mib);
  auto large = pool.take(9 * mib);
  EXPECT_GE(large.capacity(), 16 * mib);
  EXPECT_EQ(pool.stats().held_bytes, 0u);
}

TEST(BufferPool, ItTakesTheSmallestThatFits) {
  BufferPool pool(64 * mib, mib);
  pool.give(filled(16 * mib));
  pool.give(filled(4 * mib));
  pool.give(filled(8 * mib));
  EXPECT_EQ(pool.take(3 * mib).capacity(), 4 * mib);
  EXPECT_EQ(pool.take(5 * mib).capacity(), 8 * mib);
}

TEST(BufferPool, SmallBuffersAreNotKept) {
  BufferPool pool(64 * mib, mib);
  pool.give(filled(mib - 1));
  EXPECT_EQ(pool.stats().held_bytes, 0u);
  EXPECT_EQ(pool.take(mib - 1).capacity(), mib - 1);
}

// Why each give was freed is counted, so a gate can say what it sees (Dagda).
TEST(BufferPool, ItCountsWhyEachFreedBufferWasFreed) {
  RetainedMemoryLedger ledger(64 * mib, 8 * mib, 8 * mib, 8 * mib, 8 * mib, &ledger_clock);
  BufferPool pool(36 * mib, mib, &ledger);
  pool.give(filled(mib / 2));
  EXPECT_EQ(pool.stats().freed_small, 1u);
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  pool.give(filled(8 * mib));
  EXPECT_EQ(pool.stats().freed_bound, 1u);
  EXPECT_EQ(pool.stats().freed_ledger, 0u);
  // 32 MiB of the ledger's 64 is held already: another 16 for speculative work is refused.
  BufferPool tight(256 * mib, mib, &ledger);
  tight.give(filled(16 * mib));
  EXPECT_EQ(tight.stats().freed_ledger, 1u);
  pool.detach();
  pool.give(filled(16 * mib));
  EXPECT_EQ(pool.stats().freed_detached, 1u);
  EXPECT_EQ(pool.stats().freed,
            pool.stats().freed_small + pool.stats().freed_bound + pool.stats().freed_ledger + pool.stats().freed_shed + pool.stats().freed_detached);
}

TEST(BufferPool, WhatItHoldsStaysWithinItsBound) {
  BufferPool pool(40 * mib, mib);
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  EXPECT_EQ(pool.stats().held_bytes, 32 * mib);
  EXPECT_EQ(pool.stats().freed, 1u);
}

// At its bound, a large buffer given back is kept and smaller idle ones are freed to make room,
// smallest first (Dagda's repair gate: idle 256 KiB frame buffers filled the pool, and each 16 MiB
// extent given back was the one freed, into a glibc arena for good). Only when that makes room:
// otherwise nothing held is freed, and the returning buffer goes.
TEST(BufferPool, AtItsBoundALargerBufferDisplacesSmallerIdleOnes) {
  BufferPool pool(20 * mib, mib);
  for (int i = 0; i < 4; ++i) pool.give(filled(4 * mib));
  pool.give(filled(2 * mib));
  pool.give(filled(2 * mib));
  ASSERT_EQ(pool.stats().held_bytes, 20 * mib);
  pool.give(filled(16 * mib));
  // The two 2 MiB and three of the 4 MiB went: 16 + 4 is the bound.
  EXPECT_EQ(pool.stats().held_bytes, 20 * mib);
  EXPECT_EQ(pool.stats().held_buffers, 2u);
  EXPECT_EQ(pool.stats().freed_bound, 5u);
  EXPECT_GE(pool.take(16 * mib).capacity(), 16 * mib);
  // A buffer no smaller ones could make room for is the one freed, and nothing else.
  BufferPool full(20 * mib, mib);
  full.give(filled(16 * mib));
  full.give(filled(2 * mib));
  full.give(filled(2 * mib));
  full.give(filled(8 * mib));
  EXPECT_EQ(full.stats().held_bytes, 20 * mib);
  EXPECT_EQ(full.stats().held_buffers, 3u);
  EXPECT_EQ(full.stats().freed_bound, 1u);
  // One no larger than what is idle never displaces it.
  full.give(filled(2 * mib));
  EXPECT_EQ(full.stats().held_buffers, 3u);
  EXPECT_EQ(full.stats().freed_bound, 2u);
}

TEST(BufferPool, WhatItHoldsIsChargedToTheLedger) {
  RetainedMemoryLedger ledger(256 * mib, 16 * mib, 16 * mib, 16 * mib, 16 * mib, &ledger_clock);
  BufferPool pool(64 * mib, mib, &ledger);
  pool.give(filled(16 * mib));
  EXPECT_EQ(ledger.stats().owner_bytes[MemoryOwner::transfer_buffers], 16 * mib);
  (void)pool.take(16 * mib);
  EXPECT_EQ(ledger.stats().owner_bytes[MemoryOwner::transfer_buffers], 0u);
}

// The ledger full, a buffer is freed rather than kept uncharged.
TEST(BufferPool, ABufferTheLedgerRefusesIsFreed) {
  RetainedMemoryLedger ledger(64 * mib, 8 * mib, 8 * mib, 8 * mib, 8 * mib, &ledger_clock);
  BufferPool pool(256 * mib, mib, &ledger);
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  EXPECT_LE(pool.stats().held_bytes, 64 * mib);
  EXPECT_GE(pool.stats().freed, 1u);
  EXPECT_EQ(ledger.stats().owner_bytes[MemoryOwner::transfer_buffers], pool.stats().held_bytes);
}

// Idle buffers are no part of speculative work's floor: they leave it free, and its own work still has it.
TEST(BufferPool, IdleBuffersLeaveSpeculativeWorkItsFloor) {
  RetainedMemoryLedger ledger(64 * mib, 8 * mib, 8 * mib, 8 * mib, 8 * mib, &ledger_clock);
  ledger.set_floors(0, 16 * mib);
  const auto foreground = ledger.try_acquire(WorkClass::foreground, MemoryOwner::hosted, 16 * mib);
  ASSERT_TRUE(foreground);
  BufferPool pool(256 * mib, mib, &ledger);
  pool.give(filled(16 * mib));
  pool.give(filled(16 * mib));
  EXPECT_EQ(pool.stats().held_buffers, 1u);
  EXPECT_EQ(pool.stats().freed_ledger, 1u);
  EXPECT_TRUE(ledger.try_acquire(WorkClass::speculative, MemoryOwner::hosted, 16 * mib));
}

// A waiter for memory has the idle buffers freed, whether it waits on its thread or asks to be told, and whatever its
// class: they are only kept while nothing needs the room.
TEST(BufferPool, IdleBuffersAreFreedForAWaiter) {
  for (const auto work : {WorkClass::foreground, WorkClass::loader, WorkClass::speculative}) {
    for (const bool told : {false, true}) {
      RetainedMemoryLedger ledger(64 * mib, 8 * mib, 8 * mib, 8 * mib, 8 * mib, &ledger_clock);
      BufferPool pool(256 * mib, mib, &ledger);
      pool.give(filled(16 * mib));
      pool.give(filled(16 * mib));
      ASSERT_EQ(pool.stats().held_buffers, 2u);
      const auto lease = told ? ledger.try_acquire_or_notify(work, MemoryOwner::hosted, 32 * mib, [] {}).lease
                              : ledger.acquire(work, MemoryOwner::hosted, 32 * mib, contract::Clock::now() + std::chrono::seconds(10));
      EXPECT_TRUE(lease) << static_cast<int>(work) << (told ? " told" : " waiting");
      EXPECT_EQ(pool.stats().held_bytes, 0u);
      EXPECT_EQ(pool.stats().freed_shed, 2u);
    }
  }
}

// A node's default figures (0.16.0): with 52 MiB idle, a 16 MiB request of a 64 MiB class gets in at once, by a wait and
// by a try, though the idle buffers fill what is left of its budget.
TEST(BufferPool, ABackgroundRequestGetsInPastIdleBuffersAtANodesDefaultFigures) {
  for (const bool waits : {false, true}) {
    RetainedMemoryLedger ledger(384 * mib, 64 * mib, 192 * mib, 64 * mib, 32 * mib, &ledger_clock);
    BufferPool pool(256 * mib, mib, &ledger);
    for (int i = 0; i < 4; ++i) pool.give(filled(13 * mib));
    ASSERT_GE(pool.stats().held_bytes, 52 * mib);
    const auto lease = waits ? ledger.acquire(WorkClass::speculative, MemoryOwner::hosted, 16 * mib, contract::Clock::now() + std::chrono::seconds(10))
                             : ledger.try_acquire(WorkClass::speculative, MemoryOwner::hosted, 16 * mib);
    EXPECT_TRUE(lease) << (waits ? "waiting" : "trying");
    EXPECT_EQ(pool.stats().held_bytes, 0u);
  }
}

// A pool that goes without detach() leaves the ledger its room, and nothing to ask for it back.
TEST(BufferPool, APoolThatHasGoneLeavesTheLedgerItsRoom) {
  RetainedMemoryLedger ledger(64 * mib, 8 * mib, 8 * mib, 8 * mib, 8 * mib, &ledger_clock);
  {
    BufferPool pool(256 * mib, mib, &ledger);
    pool.give(filled(16 * mib));
  }
  EXPECT_EQ(ledger.stats().reclaimable_bytes, 0u);
  EXPECT_TRUE(ledger.try_acquire_or_notify(WorkClass::foreground, MemoryOwner::hosted, 40 * mib, [] {}).lease);
}

// A holder may give a buffer back after its node has gone: the pool, detached from the ledger,
// frees what it is given and holds nothing.
TEST(BufferPool, AfterItIsDetachedItFreesWhatItIsGiven) {
  auto ledger = std::make_unique<RetainedMemoryLedger>(256 * mib, 16 * mib, 16 * mib, 16 * mib, 16 * mib, &ledger_clock);
  auto pool = std::make_shared<BufferPool>(64 * mib, mib, ledger.get());
  pool->give(filled(16 * mib));
  pool->detach();
  ledger.reset();
  EXPECT_EQ(pool->stats().held_bytes, 0u);
  pool->give(filled(16 * mib));
  EXPECT_EQ(pool->stats().held_bytes, 0u);
  EXPECT_GE(pool->take(16 * mib).capacity(), 16 * mib);
}

TEST(BufferPool, ManyThreadsTakeAndGiveAtOnce) {
  RetainedMemoryLedger ledger(512 * mib, 16 * mib, 16 * mib, 16 * mib, 16 * mib, &ledger_clock);
  BufferPool pool(128 * mib, mib, &ledger);
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t)
    threads.emplace_back([&pool, t] {
      for (int i = 0; i < 200; ++i) {
        auto buffer = pool.take(static_cast<size_t>(1 + (i + t) % 4) * mib);
        buffer.resize(buffer.capacity());
        pool.give(std::move(buffer));
      }
    });
  for (auto& thread : threads) thread.join();
  EXPECT_LE(pool.stats().held_bytes, 128 * mib);
  EXPECT_EQ(ledger.stats().owner_bytes[MemoryOwner::transfer_buffers], pool.stats().held_bytes);
}

}  // namespace
}  // namespace dannan::sched
