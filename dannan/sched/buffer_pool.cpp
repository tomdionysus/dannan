//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/buffer_pool.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

namespace dannan::sched {

struct BufferPool::Held {
  Bytes buffer;
  RetainedMemoryLedger::Lease lease;
};

struct BufferPool::State {
  explicit State(RetainedMemoryLedger* charged) : _ledger(charged) {}

  // Before the ledger's own lock: give() charges it under this one. The ledger calls shed() under neither.
  contract::Mutex _mutex;
  RetainedMemoryLedger* _ledger DANNAN_GUARDED_BY(_mutex);
  bool _detached DANNAN_GUARDED_BY(_mutex) = false;
  // By capacity.
  std::multimap<size_t, Held> _held DANNAN_GUARDED_BY(_mutex);
  BufferPoolStats _stats DANNAN_GUARDED_BY(_mutex);
};

BufferPool::BufferPool(size_t bound_bytes, size_t floor_bytes, RetainedMemoryLedger* ledger, size_t reuse_factor)
    : _bound(bound_bytes), _floor(floor_bytes), _reuse_factor(std::max<size_t>(reuse_factor, 1)), _state(std::make_shared<State>(ledger)) {}

BufferPool::~BufferPool() = default;

Bytes BufferPool::take(size_t n) {
  auto& state = *_state;
  Bytes out;
  {
    // What is let go here (a lease) goes after the lock.
    std::optional<Held> found;
    {
      contract::Lock lock(state._mutex);
      ++state._stats.taken;
      if (n >= _floor) {
        const auto fit = state._held.lower_bound(n);
        if (fit != state._held.end() && fit->first / _reuse_factor <= n) {
          found = std::move(fit->second);
          state._stats.held_bytes -= fit->first;
          --state._stats.held_buffers;
          ++state._stats.reused;
          state._held.erase(fit);
        }
      }
    }
    if (found) {
      out = std::move(found->buffer);
      out.clear();
      return out;
    }
  }
  out.reserve(n);
  return out;
}

void BufferPool::give(Bytes buffer) {
  auto& state = *_state;
  const auto capacity = buffer.capacity();
  std::optional<RetainedMemoryLedger::Lease> lease;
  // Smaller idle buffers displaced to keep this one: freed after the lock, as `buffer` would be.
  std::vector<Held> displaced;
  contract::Lock lock(state._mutex);
  // Why it is freed, if it is: freed as `buffer` goes, after the lock.
  uint64_t BufferPoolStats::* why = nullptr;
  if (state._detached) {
    why = &BufferPoolStats::freed_detached;
  } else if (capacity < _floor) {
    why = &BufferPoolStats::freed_small;
  } else if (state._stats.held_bytes + capacity > _bound && !make_room_locked(state, _bound, capacity, displaced)) {
    why = &BufferPoolStats::freed_bound;
  } else if (state._ledger) {
    lease = state._ledger->try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, capacity, true, [idle = std::weak_ptr<State>(_state)] {
      if (const auto held = idle.lock()) shed(*held);
    });
    if (!lease) why = &BufferPoolStats::freed_ledger;
  }
  if (why) {
    ++state._stats.freed;
    ++(state._stats.*why);
    return;
  }
  state._held.emplace(capacity, Held{std::move(buffer), lease ? std::move(*lease) : RetainedMemoryLedger::Lease{}});
  state._stats.held_bytes += capacity;
  ++state._stats.held_buffers;
  ++state._stats.kept;
}

bool BufferPool::make_room_locked(State& state, size_t bound, size_t capacity, std::vector<Held>& displaced) {
  if (capacity > bound) return false;
  const uint64_t needed = state._stats.held_bytes + capacity - bound;
  // Only smaller ones go, smallest first, and only if together they make the room: a large block
  // is what glibc keeps for good once freed, a small one it reuses (Dagda's repair gate).
  uint64_t smaller = 0;
  for (auto it = state._held.begin(); it != state._held.end() && it->first < capacity && smaller < needed; ++it) smaller += it->first;
  if (smaller < needed) return false;
  uint64_t freed = 0;
  while (freed < needed) {
    const auto smallest = state._held.begin();
    freed += smallest->first;
    state._stats.held_bytes -= smallest->first;
    --state._stats.held_buffers;
    ++state._stats.freed;
    ++state._stats.freed_bound;
    displaced.push_back(std::move(smallest->second));
    state._held.erase(smallest);
  }
  return true;
}

void BufferPool::shed(State& state) {
  // Freed, and their leases released, after the lock.
  std::multimap<size_t, Held> idle;
  contract::Lock lock(state._mutex);
  idle.swap(state._held);
  state._stats.freed += idle.size();
  state._stats.freed_shed += idle.size();
  state._stats.held_bytes = 0;
  state._stats.held_buffers = 0;
}

void BufferPool::detach() {
  auto& state = *_state;
  std::multimap<size_t, Held> dropped;
  {
    contract::Lock lock(state._mutex);
    state._detached = true;
    state._ledger = nullptr;
    dropped.swap(state._held);
    state._stats.held_bytes = 0;
    state._stats.held_buffers = 0;
  }
}

BufferPoolStats BufferPool::stats() const {
  auto& state = *_state;
  contract::Lock lock(state._mutex);
  return state._stats;
}

}  // namespace dannan::sched
