//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A contract::Schedule a test runs by hand, keeping the contract (0.16.0): each booked task is an
// entry until it runs or is cancelled; a cancel takes it out and lets go of what it held, from any
// thread, after it ran and twice. live() is what a stop or an answer must leave at none.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "dannan/contract/completion.h"

namespace dannan::test {

class HandSchedule {
 public:
  struct Booked {
    std::chrono::milliseconds after;
    std::function<void()> task;
  };

  contract::Schedule schedule() {
    return [state = _state](std::chrono::milliseconds after, std::function<void()> task) {
      uint64_t id = 0;
      {
        std::lock_guard lock(state->mutex);
        id = ++state->last;
        state->booked.emplace(id, Booked{after, std::move(task)});
        ++state->ever;
      }
      return contract::Cancel([weak = std::weak_ptr<State>(state), id] {
        const auto held = weak.lock();
        if (!held) return;
        // Out of the map, and the lock let go, before it is destroyed: its end may cancel another.
        std::map<uint64_t, Booked>::node_type taken;
        std::lock_guard lock(held->mutex);
        taken = held->booked.extract(id);
        if (taken) ++held->cancelled;
      });
    };
  }

  // The entries still booked: neither run nor cancelled.
  size_t live() const {
    std::lock_guard lock(_state->mutex);
    return _state->booked.size();
  }
  // How many were ever booked, and how many cancelled.
  size_t ever() const {
    std::lock_guard lock(_state->mutex);
    return _state->ever;
  }
  size_t cancelled() const {
    std::lock_guard lock(_state->mutex);
    return _state->cancelled;
  }
  // Whether one is booked for `after`.
  bool booked(std::chrono::milliseconds after) const {
    std::lock_guard lock(_state->mutex);
    return std::any_of(_state->booked.begin(), _state->booked.end(), [after](const auto& entry) { return entry.second.after == after; });
  }
  // The delays still booked, in booking order.
  std::vector<std::chrono::milliseconds> delays() const {
    std::lock_guard lock(_state->mutex);
    std::vector<std::chrono::milliseconds> out;
    for (const auto& [_, entry] : _state->booked) out.push_back(entry.after);
    return out;
  }
  // Runs every task booked so far, in booking order, not those they book; how many ran. Each is out
  // of the book before it runs, so a cancel from inside it finds nothing.
  size_t run() {
    std::map<uint64_t, Booked> now;
    {
      std::lock_guard lock(_state->mutex);
      now.swap(_state->booked);
    }
    for (auto& [_, entry] : now) entry.task();
    return now.size();
  }
  // Runs the first task still booked, if any; whether one ran.
  bool run_one() {
    std::map<uint64_t, Booked>::node_type first;
    {
      std::lock_guard lock(_state->mutex);
      if (_state->booked.empty()) return false;
      first = _state->booked.extract(_state->booked.begin());
    }
    first.mapped().task();
    return true;
  }

 private:
  struct State {
    mutable std::mutex mutex;
    uint64_t last = 0;
    size_t ever = 0;
    size_t cancelled = 0;
    std::map<uint64_t, Booked> booked;
  };
  std::shared_ptr<State> _state = std::make_shared<State>();
};

}  // namespace dannan::test
