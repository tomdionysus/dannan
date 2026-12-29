//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A wait on injected time that arms no timer while a stepped clock stands still.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <functional>
#include <memory>
#include <optional>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::contract {

/// Runs a task once a TimeSource's time reaches a point (0.12.0).
///
/// The task is posted to the executor given, never run inline, and not at all if the wait is
/// cancelled before the executor runs it, even after the wait has fired (0.16.0). On a source that says when it moves (TimeSource::watch, as test::SteppedTime
/// does) no timer is armed: a move that reaches the point fires the wait, and a move that does not
/// posts nothing, so a frozen test clock with thousands of waits costs nothing. Any other source
/// keeps one steady timer that looks again every TimeSource::wake_within; the real clock's answer
/// is exact, so that is one wake.
///
/// Why: thousands of waiters polling a frozen test clock every 5 ms starved a shared io_context
/// under TSan (Dagda, 2026-11-20).
///
/// Ownership: the wait keeps itself until it fires or is cancelled, as a pending timer does, so a
/// caller may drop the pointer start() returns. The TimeSource must outlive the wait until it fires, or until
/// cancel() or expire() returns (0.16.0): a look at the source begun on another thread has ended by then, and
/// none begins after, so a handler still queued reads nothing of it. (dc549b32 had asked instead that the
/// source outlive the executor's last handler; audit fix 3 mends the cause.)
///
/// Re-entry: a poll looks at the source under a lock that cancel() and expire() take, so the source's now() and
/// wake_within() must call nothing back into the wait, as TimeSource requires of them. The lock is innermost:
/// nothing of the wait's is taken under it, and it is held over nothing but those two calls.
///
/// Thread safety: every member may be called from any thread; cancel() and expire() wait only as they say. The wait's own work
/// (its timer, armed and cancelled) runs on a strand it makes over the executor given, so a
/// cancel() racing the timer's arming is safe on a multi-threaded io_context (0.13.0; Dagda's TSan,
/// 2026-11-29 and 2026-12-01). The task itself is posted to the executor given, as before. A wait on
/// a source that says when it moves makes no strand (0.16.0): one still watching when the io_context
/// is gone holds nothing of it, so the source may let it go after.
///
/// @code
/// auto wait = contract::TimeWait::start(executor, time, time.now() + std::chrono::seconds(5),
///                                       [] { /* five seconds of `time` have passed */ });
/// // ... the answer came first:
/// wait->cancel();
/// @endcode
class DANNAN_API TimeWait : public std::enable_shared_from_this<TimeWait> {
 public:
  /// Begins a wait.
  /// @param executor where `fn` is posted when the time is reached.
  /// @param time the source the point is in; it must outlive the wait, as the class says.
  /// @param at the point: a time already reached fires at once, still posted.
  /// @param fn the task, run at most once.
  /// @return the wait, for cancel(); it need not be kept.
  static std::shared_ptr<TimeWait> start(boost::asio::any_io_executor executor, const TimeSource& time, TimePoint at, std::function<void()> fn);
  /// Stops watching the source, if it still is.
  ~TimeWait();
  /// Not copyable: one wait, one task.
  TimeWait(const TimeWait&) = delete;
  /// Not copyable.
  TimeWait& operator=(const TimeWait&) = delete;

  /// Cancels the wait: its task is not run if it has not begun, even when the wait has fired and its
  /// post is still queued (0.16.0), and what the task held is let go at once. Cancelling one whose
  /// task has run, or cancelling twice, does nothing more. Waits only for a look at the source going on
  /// on another thread, which is one call of TimeSource::now() and wake_within(); after it returns the wait
  /// begins no look of its own, and a watching source is read only inside its own call of the watcher.
  void cancel();
  /// Ends the wait now, as if its time had come, whatever the source does (0.16.0): the task is
  /// posted, unless the wait is already over, and a timer it polled by is let go. What a waiter's
  /// stop() or an early answer ends a wait with on a clock that may never move. Waits as cancel() does, and
  /// after it returns the wait reads the source no more.
  void expire();
  /// Whether the wait has fired or been cancelled.
  bool over() const noexcept { return _over.load(); }

 private:
  TimeWait(boost::asio::any_io_executor executor, const TimeSource& time, TimePoint at, std::function<void()> fn);
  void begin();
  void fire();
  void poll();

  const boost::asio::any_io_executor _executor;
  // The wait's own work: the timer is armed, rearmed and cancelled only here. Made by begin() only for a source that
  // does not say when it moves, before start() returns; never after.
  std::optional<boost::asio::strand<boost::asio::any_io_executor>> _strand;
  const TimeSource& _time;
  const TimePoint _at;
  std::atomic<bool> _over{false};
  // Held over a poll's look at the source and over the end of the wait (fire(), cancel()), so that the two never overlap.
  // Never held with _mutex.
  Mutex _looking;
  Mutex _mutex;
  std::function<void()> _fn DANNAN_GUARDED_BY(_mutex);
  uint64_t _watch DANNAN_GUARDED_BY(_mutex) = 0;
  // Only for a source that does not say when it moves; touched only on the strand.
  std::unique_ptr<boost::asio::steady_timer> _timer;
};

}  // namespace dannan::contract
