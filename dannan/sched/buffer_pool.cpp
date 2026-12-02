//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/buffer_pool.h"

#include <algorithm>
#include <utility>

namespace dannan::sched {

BufferPool::BufferPool(size_t bound_bytes, size_t floor_bytes, RetainedMemoryLedger* ledger, size_t reuse_factor)
    : _bound(bound_bytes), _floor(floor_bytes), _reuse_factor(std::max<size_t>(reuse_factor, 1)), _ledger(ledger) {}

Bytes BufferPool::take(size_t n) {
  Bytes out;
  {
    // What is let go here (a lease) goes after the lock.
    std::optional<Held> found;
    {
      contract::Lock lock(_mutex);
      ++_stats.taken;
      if (n >= _floor) {
        const auto fit = _held.lower_bound(n);
        if (fit != _held.end() && fit->first / _reuse_factor <= n) {
          found = std::move(fit->second);
          _stats.held_bytes -= fit->first;
          --_stats.held_buffers;
          ++_stats.reused;
          _held.erase(fit);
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
  const auto capacity = buffer.capacity();
  std::optional<RetainedMemoryLedger::Lease> lease;
  // Smaller idle buffers displaced to keep this one: freed after the lock, as `buffer` would be.
  std::vector<Held> displaced;
  contract::Lock lock(_mutex);
  // Why it is freed, if it is: freed as `buffer` goes, after the lock.
  uint64_t BufferPoolStats::* why = nullptr;
  if (_detached) {
    why = &BufferPoolStats::freed_detached;
  } else if (capacity < _floor) {
    why = &BufferPoolStats::freed_small;
  } else if (_stats.held_bytes + capacity > _bound && !make_room_locked(capacity, displaced)) {
    why = &BufferPoolStats::freed_bound;
  } else if (_ledger) {
    lease = _ledger->try_acquire(WorkClass::speculative, MemoryOwner::transfer_buffers, capacity);
    if (!lease) why = &BufferPoolStats::freed_ledger;
  }
  if (why) {
    ++_stats.freed;
    ++(_stats.*why);
    return;
  }
  _held.emplace(capacity, Held{std::move(buffer), lease ? std::move(*lease) : RetainedMemoryLedger::Lease{}});
  _stats.held_bytes += capacity;
  ++_stats.held_buffers;
  ++_stats.kept;
}

bool BufferPool::make_room_locked(size_t capacity, std::vector<Held>& displaced) {
  if (capacity > _bound) return false;
  const uint64_t needed = _stats.held_bytes + capacity - _bound;
  // Only smaller ones go, smallest first, and only if together they make the room: a large block
  // is what glibc keeps for good once freed, a small one it reuses (Dagda's repair gate).
  uint64_t smaller = 0;
  for (auto it = _held.begin(); it != _held.end() && it->first < capacity && smaller < needed; ++it) smaller += it->first;
  if (smaller < needed) return false;
  uint64_t freed = 0;
  while (freed < needed) {
    const auto smallest = _held.begin();
    freed += smallest->first;
    _stats.held_bytes -= smallest->first;
    --_stats.held_buffers;
    ++_stats.freed;
    ++_stats.freed_bound;
    displaced.push_back(std::move(smallest->second));
    _held.erase(smallest);
  }
  return true;
}

void BufferPool::detach() {
  std::multimap<size_t, Held> dropped;
  {
    contract::Lock lock(_mutex);
    _detached = true;
    _ledger = nullptr;
    dropped.swap(_held);
    _stats.held_bytes = 0;
    _stats.held_buffers = 0;
  }
}

BufferPoolStats BufferPool::stats() const {
  contract::Lock lock(_mutex);
  return _stats;
}

}  // namespace dannan::sched
