//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/steady_timer.hpp>
#include <functional>
#include <memory>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"

namespace dannan::contract {

// Runs `fn` once `time` reaches `at`, posted to `executor`, never inline, unless cancelled first
// (0.12.0, the notifying TimeSource). A source that says when it moves (TimeSource::watch) arms
// no timer: a move to `at` or past it fires the wait. Any other source keeps one steady timer,
// looking again every wake_within: the real clock's answer is exact, so that is one wake. It
// keeps itself until it fires or is cancelled, as a pending timer does. Thread-safe; nothing
// waits.
class TimeWait : public std::enable_shared_from_this<TimeWait> {
 public:
  static std::shared_ptr<TimeWait> start(boost::asio::any_io_executor executor, const TimeSource& time, TimePoint at, std::function<void()> fn);
  ~TimeWait();
  TimeWait(const TimeWait&) = delete;
  TimeWait& operator=(const TimeWait&) = delete;

  // `fn` is not run if it has not begun. Waits on nothing.
  void cancel();
  // Whether it fired or was cancelled.
  bool over() const noexcept { return _over.load(); }

 private:
  TimeWait(boost::asio::any_io_executor executor, const TimeSource& time, TimePoint at, std::function<void()> fn);
  void begin();
  void fire();
  void poll();

  const boost::asio::any_io_executor _executor;
  const TimeSource& _time;
  const TimePoint _at;
  std::atomic<bool> _over{false};
  Mutex _mutex;
  std::function<void()> _fn DANNAN_GUARDED_BY(_mutex);
  uint64_t _watch DANNAN_GUARDED_BY(_mutex) = 0;
  // Only for a source that does not say when it moves; touched only on the executor.
  std::unique_ptr<boost::asio::steady_timer> _timer;
};

}  // namespace dannan::contract
