//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The node's pool of large transfer buffers.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/sched/retained_memory.h"

namespace dannan::sched {

/// A buffer of bytes, as the pool hands them out.
using Bytes = std::vector<uint8_t>;

/// What a BufferPool has done since it was made, for Status.
struct DANNAN_API BufferPoolStats {
  /// Bytes held for reuse now (their capacities).
  uint64_t held_bytes = 0;
  /// Buffers held for reuse now.
  uint64_t held_buffers = 0;
  /// Every take().
  uint64_t taken = 0;
  /// Takes answered from what was held.
  uint64_t reused = 0;
  /// Gives kept for reuse.
  uint64_t kept = 0;
  /// Gives freed, for one of the reasons below.
  uint64_t freed = 0;
  /// Freed being under the floor.
  uint64_t freed_small = 0;
  /// Freed because keeping them would pass the bound: given back with no room, or idle ones
  /// displaced by a larger one given back.
  uint64_t freed_bound = 0;
  /// Freed because the retained-memory ledger refused them.
  uint64_t freed_ledger = 0;
  /// Idle ones freed because something waited for memory (0.16.0).
  uint64_t freed_shed = 0;
  /// Freed because the pool was detached (its node had gone).
  uint64_t freed_detached = 0;
};

/// The node's pool of large transfer buffers (0.11.0), as Context::buffers().
///
/// Why: a block of an extent's size (16 MiB) is reused rather than freed and allocated again.
/// glibc's mmap threshold slides up to the largest block freed, so after the first 16 MiB free
/// every later one comes from a per-thread arena, which keeps its high-water mark for good; a
/// pool keeps the blocks in use instead (Dagda's repair case: held memory fell from 400-620 MiB to
/// flat).
///
/// Bounded in bytes held. At the bound, a buffer given back displaces idle smaller ones, smallest
/// first, when together they make room for it (counted as freed_bound): the large block is the one
/// glibc would keep for good, the small ones it reuses (Dagda's repair gate: idle frame buffers
/// filled the pool and each 16 MiB extent given back was freed). Otherwise the one given back is
/// freed. What it holds is charged to the retained-memory ledger as
/// MemoryOwner::transfer_buffers, and a buffer the ledger refuses is freed. Idle buffers count towards
/// no class's floor and are all freed when any class waits for memory (0.16.0). Buffers under the floor
/// are never kept. A hosted system that keeps windows of large buffers of its own sizes them under
/// bound() (Dagda's repair window: the bound less four extents), so what it gives back is kept.
///
/// Ownership: held by shared_ptr, so a holder may give a buffer back after the node has gone;
/// detach() (the node's, as it goes) lets go of the ledger, and from then on what is given is freed.
/// Thread-safe; waits on nothing but its own lock.
///
/// @code
/// auto pool = context.buffers();
/// auto buffer = pool->take(extent_bytes);  // size 0, capacity at least extent_bytes
/// buffer.resize(extent_bytes);
/// // ... fill it, send it, and when done:
/// pool->give(std::move(buffer));
/// @endcode
class DANNAN_API BufferPool {
 public:
  /// @param bound_bytes the most bytes (capacities) it holds for reuse.
  /// @param floor_bytes buffers smaller than this are never kept.
  /// @param ledger what holding is charged to; none: nothing is charged. It must outlive the pool
  ///   or be let go by detach() first.
  /// @param reuse_factor a held buffer answers a take of at least 1 / reuse_factor of its size
  ///   (0.13.0, the audit: it was half); 1: only a take of its whole size, 0 is taken as 1.
  BufferPool(size_t bound_bytes, size_t floor_bytes, RetainedMemoryLedger* ledger = nullptr, size_t reuse_factor = 2);
  /// Lets go of what it holds.
  ~BufferPool();
  /// Not copyable: one pool, one set of blocks.
  BufferPool(const BufferPool&) = delete;
  /// Not copyable.
  BufferPool& operator=(const BufferPool&) = delete;

  /// A buffer of size 0 and capacity at least `n`: the smallest held one that fits and is at most
  /// twice `n`, else a new one of exactly `n`.
  Bytes take(size_t n);
  /// Gives a buffer back: kept for a later take(), or freed (stats() says why). The caller is done
  /// with it either way.
  void give(Bytes buffer);
  /// Frees all it holds, lets go of the ledger, and keeps nothing more. The node's, as it goes.
  void detach();

  /// What it has done since it was made.
  BufferPoolStats stats() const;
  /// The most bytes it holds (0.11.1, for a host sizing its own windows to fit). Inline.
  size_t bound() const { return _bound; }
  /// The least size it keeps (0.11.1). Inline.
  size_t floor() const { return _floor; }

 private:
  struct Held;
  // Apart from the pool, so that a ledger asking for its idle buffers back may call after it has gone.
  struct State;
  // Past the bound: frees idle buffers smaller than `capacity`, smallest first, into `displaced`,
  // if together they make room for it; otherwise frees nothing and says no. The state's lock is held;
  // the state being incomplete here, the analysis cannot be told so.
  static bool make_room_locked(State& state, size_t bound, size_t capacity, std::vector<Held>& displaced) DANNAN_NO_THREAD_SAFETY_ANALYSIS;
  // Frees every idle buffer: the ledger's, when something waits for memory.
  static void shed(State& state);

  const size_t _bound;
  const size_t _floor;
  const size_t _reuse_factor;
  const std::shared_ptr<State> _state;
};

}  // namespace dannan::sched
