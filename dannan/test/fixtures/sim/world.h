//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <atomic>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"

// The deterministic simulation harness (TODO/2026-11-15-simulation-harness.md): a world
// on one thread, with no real time, sockets or disks; every choice drawn from one seed, so
// a seed reproduces a run exactly, on any compiler.
namespace dannan::test::sim {

// SplitMix64, with draws of the harness's own: the standard library's distributions
// differ between libc++ and libstdc++, so a seed found on a Pi would not replay on the Mac
// (Kvasir's review).
class Random {
 public:
  explicit Random(uint64_t seed) noexcept : _state(seed) {}
  uint64_t next() noexcept {
    uint64_t z = (_state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  // In [0, bound); 0 for a bound of 0.
  uint64_t below(uint64_t bound) noexcept { return bound ? next() % bound : 0; }
  // True one time in `in`.
  bool one_in(uint64_t in) noexcept { return in && below(in) == 0; }

 private:
  uint64_t _state;
};

// The world: its time, its queue of events, and one io_context whose ready handlers run
// between events, one at a time. Everything runs on the one thread that steps it, and the rest of it
// is that thread's alone; but after(), schedule(), cancel() and now_ms() are thread-safe, since the
// clocks on it are (0.15.0): a component may end a wait on a thread of its own. A run some other
// thread schedules in is no longer its seed's alone.
class World {
  // The events and their sequence. No task, and no task's end, runs under it. Lock order: a
  // WorldClock's before this.
  contract::Mutex _events_mutex;
  // What outlives everything the world still holds (keep()): first, so destroyed last.
  std::vector<std::shared_ptr<const void>> _kept;
  std::vector<std::function<void()>> _endings;
  using Events = std::multimap<std::pair<uint64_t, uint64_t>, std::function<void()>>;
  Events _events DANNAN_GUARDED_BY(_events_mutex);
  uint64_t _sequence DANNAN_GUARDED_BY(_events_mutex) = 0;

 public:
  explicit World(uint64_t seed) : random(seed) {}
  // The events go one at a time, the world still whole: one's end may cancel another. Then what was
  // kept lets go of what it holds, then the io context goes with its handlers, then what was kept.
  ~World() {
    while (next()) {
    }
    for (const auto& ending : _endings) ending();
  }
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  Random random;
  boost::asio::io_context io;

  // Milliseconds of simulated time; starts away from zero so a deadline in the past is
  // still a real time point.
  // Atomic: anything of a node's still on a thread of its own may read its clock while the world
  // moves it. Its loops and its worker pool run on the world's schedule.
  uint64_t now_ms() const noexcept { return _now.load(std::memory_order_relaxed); }

  // Runs `task` once `ms` of simulated time have passed; events at one time run in the
  // order they were scheduled.
  void after(uint64_t ms, std::function<void()> task) { (void)schedule(ms, std::move(task)); }
  // The same, the event named for cancel().
  using Event = std::pair<uint64_t, uint64_t>;
  Event schedule(uint64_t ms, std::function<void()> task) {
    contract::Lock lock(_events_mutex);
    const Event event(now_ms() + ms, _sequence++);
    _events.emplace(event, std::move(task));
    return event;
  }
  // The same as a contract::Schedule's (0.16.0): the cancel takes the event out, from any thread,
  // after it ran and twice. The world outlives what holds it.
  contract::Cancel schedule_cancel(std::chrono::milliseconds after, std::function<void()> task) {
    const auto event = schedule(static_cast<uint64_t>(after.count()), std::move(task));
    return [this, event] { cancel(event); };
  }
  // Takes an event out, its task never run; one that has run, or Event(), is nothing to take.
  void cancel(const Event& event) noexcept {
    // Out of the map, and the lock let go, before it is destroyed: its end may cancel another.
    Events::node_type taken;
    contract::Lock lock(_events_mutex);
    taken = _events.extract(event);
  }
  // Keeps a clock until everything the world holds has gone, as it must be when a call lost on the
  // way still waits on it. Its own waits go before the io context they are posted to.
  template <class Clock>
  void keep(std::shared_ptr<Clock> clock) {
    _endings.emplace_back([held = clock.get()] { held->let_go(); });
    _kept.push_back(std::move(clock));
  }

  // Called after every step: a checker that looks at the whole world each time (agreement's
  // invariants). Empty: none.
  std::function<void()> observer;

  // One step: a ready handler if there is one, else the next event, moving time to it.
  // False when nothing is left to do.
  bool step() {
    io.restart();
    if (io.poll_one() > 0) return observed();
    const auto event = next(true);
    if (!event) return false;
    event.mapped()();
    return observed();
  }

  // Steps until `done` holds, or `max_steps` have run, or nothing is left; whether `done`
  // held.
  template <class Done>
  bool run_until(Done&& done, uint64_t max_steps) {
    for (uint64_t i = 0; i < max_steps; ++i) {
      if (done()) return true;
      if (!step()) return done();
    }
    return done();
  }

 private:
  // The earliest event, taken out, time moved to it when it is to run; empty when none is left.
  Events::node_type next(bool run = false) {
    contract::Lock lock(_events_mutex);
    if (_events.empty()) return {};
    if (run) _now.store(_events.begin()->first.first, std::memory_order_relaxed);
    return _events.extract(_events.begin());
  }
  bool observed() {
    if (observer) observer();
    return true;
  }

  std::atomic<uint64_t> _now{1'000'000};
};

// A clock that goes by the world's. A wait on one (contract::TimeWait) is an event in the world at
// its point, so it ends there however little real time passes (0.15.0; Lir, 2026-12-10: before, it
// armed a real timer, and the world stepped past the point). Thread-safe, as the port promises: a wait
// may be started or ended on any thread while the world steps; what it tells is told on the thread
// that steps the world, or sets the clock on. The world outlives it.
class WorldClock : public contract::TimeSource {
 public:
  explicit WorldClock(World& world) : _world(world) {}
  // The events of the waits still on it find _alive gone, and do nothing.
  ~WorldClock() override { let_go(); }
  WorldClock(const WorldClock&) = delete;
  WorldClock& operator=(const WorldClock&) = delete;

  // Frees the waits on it, never run.
  void let_go() noexcept {
    // Out of the map, and the lock let go, before they are destroyed: a wait's end unwatches.
    std::map<uint64_t, Wake> wakes;
    contract::Lock lock(_mutex);
    _alive.reset();
    wakes.swap(_wakes);
  }
  std::chrono::milliseconds wake_within(std::chrono::milliseconds remaining) const noexcept override { return remaining; }
  uint64_t wake_at(contract::TimePoint at, std::function<void()> moved) const override {
    auto told = std::make_shared<const std::function<void()>>(std::move(moved));
    contract::Lock lock(_mutex);
    const auto id = ++_last;
    const auto wake = _wakes.emplace(id, Wake{at, std::move(told), {}}).first;
    arm(id, wake->second);
    return id;
  }
  void unwatch(uint64_t id) const noexcept override {
    // Destroyed on the way out, the lock let go: its end may unwatch another.
    std::map<uint64_t, Wake>::node_type wake;
    contract::Lock lock(_mutex);
    wake = _wakes.extract(id);
    if (wake) _world.cancel(wake.mapped().event);
  }

 protected:
  // How much of the world's time passes before `remaining` (over zero) of this clock's has, or a
  // little less, when it is asked again. Called under the clock's lock: it looks at nothing but the
  // clock's own rate.
  virtual uint64_t world_ms(uint64_t remaining) const noexcept { return remaining; }
  // This clock was set on: those it brought to their points are told, the rest waited for anew.
  void set_on() const {
    std::vector<uint64_t> ids;
    {
      contract::Lock lock(_mutex);
      for (const auto& [id, _] : _wakes) ids.push_back(id);
    }
    for (const auto id : ids) due(id, true);
  }
  const World& world() const noexcept { return _world; }

 private:
  struct Wake {
    contract::TimePoint at;
    std::shared_ptr<const std::function<void()>> moved;
    World::Event event;
  };
  void arm(uint64_t id, Wake& wake) const DANNAN_REQUIRES(_mutex) {
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(wake.at - now()).count();
    const uint64_t in = remaining > 0 ? std::max<uint64_t>(1, world_ms(static_cast<uint64_t>(remaining))) : 0;
    wake.event = _world.schedule(in, [this, alive = std::weak_ptr<const bool>(_alive), id] {
      if (alive.lock()) due(id);
    });
  }
  // Its event has come, or, `early`, the clock was set on and the event is still to come.
  void due(uint64_t id, bool early = false) const {
    // Held here, and told outside the lock: it may unwatch itself.
    std::shared_ptr<const std::function<void()>> moved;
    {
      contract::Lock lock(_mutex);
      const auto wake = _wakes.find(id);
      if (wake == _wakes.end()) return;
      // Only this clock's own closure goes with it, so it may go under the lock.
      if (early) _world.cancel(wake->second.event);
      if (now() < wake->second.at) return arm(id, wake->second);
      moved = wake->second.moved;
    }
    (*moved)();
  }

  World& _world;
  // The waits. Nothing is told, and no wait's closure ends, under it. Lock order: this before the world's.
  mutable contract::Mutex _mutex;
  std::shared_ptr<const bool> _alive DANNAN_GUARDED_BY(_mutex) = std::make_shared<const bool>(true);
  mutable uint64_t _last DANNAN_GUARDED_BY(_mutex) = 0;
  mutable std::map<uint64_t, Wake> _wakes DANNAN_GUARDED_BY(_mutex);
};

// The world's time, as a node's TimeSource.
class Time final : public WorldClock {
 public:
  using WorldClock::WorldClock;
  contract::TimePoint now() const noexcept override { return contract::TimePoint(std::chrono::milliseconds(world().now_ms())); }
};

}  // namespace dannan::test::sim
