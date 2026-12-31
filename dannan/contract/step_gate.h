//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The gate a component's own steps run through, so its stop can close them and wait for one under way (0.16.0, Node's
/// stop order, TODO/node-stop-order.md, "One in-step rule for every driver").

#include <atomic>
#include <functional>
#include <shared_mutex>

#include "dannan/export.h"

namespace dannan::contract {

/// Runs a component's steps (each posted step, completion and retry) while it is open; stop() closes it and returns once
/// none is under way. A component holds one by value, runs every step through run(), and calls stop() from its own
/// stop, before its owner frees what the steps reach.
///
/// A step run from inside another, on the same thread, runs as part of it. A stop from inside one of the gate's own
/// steps closes and does not wait: that step cannot be waited for, and goes on after; stop() says so.
///
/// Thread-safe. Names no thread or clock: the wait is for a step already running, which the gate does not schedule.
class DANNAN_API StepGate {
 public:
  /// What a stop found.
  enum class Stopped {
    /// No step was under way.
    idle,
    /// A step was under way, and has ended.
    waited,
    /// Called from inside one of this gate's own steps, which goes on after the stop returns: a fault in the owner.
    inside,
  };

  StepGate() = default;
  /// Stops the gate if it is still open.
  ~StepGate();
  StepGate(const StepGate&) = delete;
  StepGate& operator=(const StepGate&) = delete;

  /// Runs `step` now, on this thread, unless the gate is closed. Waits: for a stop under way to finish (it then does not
  /// run the step).
  void run(const std::function<void()>& step);
  /// Closes the gate, so no step starts after it; then, called from outside the gate's steps, waits for one under way,
  /// calling `waiting` first if there is one. A second stop waits as the first. Waits: for the step under way, if any.
  Stopped stop(const std::function<void()>& waiting = {});

 private:
  std::atomic<bool> _open{true};
  std::shared_mutex _running;
};

}  // namespace dannan::contract
