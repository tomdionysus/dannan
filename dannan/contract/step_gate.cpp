//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/contract/step_gate.h"

#include <mutex>

namespace dannan::contract {

namespace {

// The gate whose step this thread is in, so a stop from inside it does not wait for itself.
thread_local const StepGate* t_current = nullptr;

}  // namespace

StepGate::~StepGate() {
  if (_open.load()) (void)stop();
}

void StepGate::run(const std::function<void()>& step) {
  if (t_current == this) {
    if (_open.load()) step();
    return;
  }
  std::shared_lock lock(_running);
  if (!_open.load()) return;
  const auto* outer = t_current;
  t_current = this;
  struct Restore {
    const StepGate* outer;
    ~Restore() { t_current = outer; }
  } restore{outer};
  step();
}

StepGate::Stopped StepGate::stop(const std::function<void()>& waiting) {
  _open.store(false);
  if (t_current == this) return Stopped::inside;
  std::unique_lock lock(_running, std::try_to_lock);
  if (lock.owns_lock()) return Stopped::idle;
  if (waiting) waiting();
  lock.lock();
  return Stopped::waited;
}

}  // namespace dannan::contract
