//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/status/log.h"

namespace dannan::status {

// CPU this thread has used, in nanoseconds; zero where the platform cannot say.
DANNAN_API uint64_t thread_cpu_ns() noexcept;

// When a thread's CPU is reported (0.13.0, the audit: the caller's, these defaults as before).
struct DANNAN_API ThreadCpuThresholds {
  // At DEBUG: a thread at or above this percent is hot, reported again every hot_repeat while it
  // stays so, and once more when it falls to recovered_percent or below.
  double hot_percent = 10.0;
  double recovered_percent = 5.0;
  std::chrono::milliseconds hot_repeat{60000};
  // At ALL: a period below this percent with no work done is not reported, unless report_idle.
  double idle_percent = 1.0;
};

// Reports a thread's CPU use, under its pool's name: Macha's DIAG lines, a pool
// here where Macha has a thread per connection. At ALL every period; at DEBUG
// only a sustained hot thread, again each hot_repeat, and once when it has
// recovered, so the diagnostic stays quiet. One per thread: not thread-safe.
class DANNAN_API ThreadCpuReporter {
 public:
  /// `time` says when a period has passed, and outlives this; `cpu_ns` is the thread's CPU, in a
  /// node thread_cpu_ns.
  ThreadCpuReporter(std::string name, std::chrono::milliseconds interval, ScopedLogger log, const contract::TimeSource& time, std::function<uint64_t()> cpu_ns,
                    ThreadCpuThresholds thresholds = {}, bool report_idle = false);

  // A unit of work done, or a wake with none: reports if a period has passed.
  void tick(uint64_t iterations = 1);

 private:
  const std::string _name;
  const std::chrono::milliseconds _interval;
  const ScopedLogger _log;
  const bool _report_idle;
  const std::function<uint64_t()> _cpu_ns;
  const contract::TimeSource& _time;
  const ThreadCpuThresholds _thresholds;
  contract::TimePoint _wall_started;
  uint64_t _cpu_started;
  uint64_t _iterations = 0;
  bool _hot = false;
  contract::TimePoint _last_report{};
};

}  // namespace dannan::status
