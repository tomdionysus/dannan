//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::status {

enum class LogLevel : unsigned char { all = 0, debug = 1, info = 2, warn = 3, error = 4 };

// "ALL", "DEBUG", "INFO", "WARN", "ERROR".
DANNAN_API std::string_view log_level_name(LogLevel) noexcept;
// Case-insensitive; WARNING is accepted for WARN. Throws std::invalid_argument
// naming the accepted spellings.
DANNAN_API LogLevel parse_log_level(std::string_view);

// Where records go. One per node, handed to every component; there is no
// process-wide logger. enabled() is the filter; write() writes an approved
// record and must not filter again.
class DANNAN_API LogSink {
 public:
  virtual ~LogSink() = default;
  virtual bool enabled(LogLevel) const noexcept = 0;
  // May wait on the sink's device; thread-safe.
  virtual void write(LogLevel, std::string_view scope, std::string_view message) = 0;
  // The same record, made at `at` rather than now: what a stage that holds
  // records (AsyncSink) hands on, so a line keeps its record's time. A sink that
  // stamps its lines stamps them `at`; the default writes it as made now.
  virtual void write_at(std::chrono::system_clock::time_point at, LogLevel level, std::string_view scope, std::string_view message) {
    (void)at;
    write(level, scope, message);
  }
};

// stderr, one line per record: "2026-11-03 18:40:01Z WARN scope: message".
// UTC, because nodes run in different timezones and their journals are
// compared side by side. `wall` tells a record's time and outlives the sink. `out` is for tests.
class DANNAN_API ConsoleSink final : public LogSink {
 public:
  /// Writes records of `level` and above, to `out` or, when null, to stderr.
  explicit ConsoleSink(const contract::WallClock& wall, LogLevel level = LogLevel::info, std::ostream* out = nullptr) : _wall(wall), _level(level), _out(out) {}
  bool enabled(LogLevel level) const noexcept override;
  void write(LogLevel, std::string_view scope, std::string_view message) override;
  void write_at(std::chrono::system_clock::time_point at, LogLevel, std::string_view scope, std::string_view message) override;

 private:
  const contract::WallClock& _wall;
  const LogLevel _level;
  std::ostream* const _out;
  // Held across the write.
  contract::IoMutex _mutex;
};

// stderr, one JSON object per line, for a log shipper:
// {"time":"2026-11-03T18:40:01Z","level":"WARN","scope":"net","message":"..."}.
// The same UTC time and filtering as ConsoleSink; the message escaped as
// JSON requires, control characters included. Every node of the stack runs
// under systemd and is shipped alike, so this is the stack's, not one
// project's. `wall` as for ConsoleSink. `out` is for tests.
class DANNAN_API JsonSink final : public LogSink {
 public:
  /// Writes records of `level` and above, to `out` or, when null, to stderr.
  explicit JsonSink(const contract::WallClock& wall, LogLevel level = LogLevel::info, std::ostream* out = nullptr) : _wall(wall), _level(level), _out(out) {}
  bool enabled(LogLevel level) const noexcept override;
  void write(LogLevel, std::string_view scope, std::string_view message) override;
  void write_at(std::chrono::system_clock::time_point at, LogLevel, std::string_view scope, std::string_view message) override;

 private:
  const contract::WallClock& _wall;
  const LogLevel _level;
  std::ostream* const _out;
  contract::IoMutex _mutex;
};

// A stage in front of another sink that never waits on it (P6), so an io
// thread that logs never waits on the journal: write() queues the record and
// returns, and one thread of the stage's own writes the queue through in order.
// The queue holds `capacity` records; one that finds it full is dropped and
// counted, and the count is written through as a WARN line, scope "log",
// after the records queued before it, saying how many went. Or, with
// `on_full` block (0.13.0, the audit), the writer waits for room instead and
// nothing is dropped; a record from the stage's own thread is still dropped,
// never waited for. enabled() is the inner sink's.
// Each record keeps the time write() took it and goes to the inner sink by
// write_at, so a line's time is its record's, not the queue's wait after it.
// Destruction writes what is queued and joins the thread. Thread-safe.
class DANNAN_API AsyncSink final : public LogSink {
 public:
  // What a record that finds the queue full does.
  enum class OnFull : uint8_t { drop, block };

  /// `wall` tells each record's time and outlives the stage.
  AsyncSink(std::shared_ptr<LogSink> inner, const contract::WallClock& wall, size_t capacity = 4096, OnFull on_full = OnFull::drop);
  ~AsyncSink() override;
  AsyncSink(const AsyncSink&) = delete;
  AsyncSink& operator=(const AsyncSink&) = delete;

  bool enabled(LogLevel level) const noexcept override { return _inner->enabled(level); }
  // Waits on nothing but the queue's lock, or, blocking, for room in the queue.
  void write(LogLevel, std::string_view scope, std::string_view message) override;
  void write_at(std::chrono::system_clock::time_point at, LogLevel, std::string_view scope, std::string_view message) override;
  // Records dropped since it was made.
  uint64_t dropped() const;
  // Waits until every record queued before the call is written through, its
  // drops reported. Not from the inner sink.
  void flush();

 private:
  struct Record {
    std::chrono::system_clock::time_point at;
    LogLevel level;
    std::string scope;
    std::string message;
  };
  void run();

  const std::shared_ptr<LogSink> _inner;
  const contract::WallClock& _wall;
  const size_t _capacity;
  const OnFull _on_full;
  mutable contract::Mutex _mutex;
  std::condition_variable _wake;
  std::condition_variable _written;
  std::deque<Record> _queue DANNAN_GUARDED_BY(_mutex);
  uint64_t _dropped DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _unreported DANNAN_GUARDED_BY(_mutex) = 0;
  // Records taken in and written through, for flush().
  uint64_t _queued DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _done DANNAN_GUARDED_BY(_mutex) = 0;
  bool _stopping DANNAN_GUARDED_BY(_mutex) = false;
  std::jthread _thread;
};

/// A sink that takes nothing: what a root makes and hands out when it wants no log. Every
/// component requires a sink, so none is silent without its root having said so.
class DANNAN_API NullSink final : public LogSink {
 public:
  /// False, always.
  bool enabled(LogLevel) const noexcept override { return false; }
  /// Does nothing.
  void write(LogLevel, std::string_view, std::string_view) override {}
};

// The sink a process root owns from its first line, before any node exists, and hands to the
// node and to every component (TODO/2026-11-20-stack-plan.md, item 28; the maintainer, 2026-11-20): what is
// behind it may be swapped while other threads log, and loggers handed out before the swap
// write to the new sink after it. enabled() is one atomic load of the level filter taken from
// the sink at set(), so it never locks or allocates; a sink whose own filter changes is set
// again. write() holds the sink it writes to, so a swap never frees a sink a write is still in.
// Thread-safe.
class DANNAN_API SwappableSink final : public LogSink {
 public:
  explicit SwappableSink(std::shared_ptr<LogSink> initial);

  // Every record after this goes to `sink`. Waits on nothing but a write already copying the
  // previous sink out.
  void set(std::shared_ptr<LogSink> sink);
  std::shared_ptr<LogSink> current() const;

  bool enabled(LogLevel level) const noexcept override;
  void write(LogLevel, std::string_view scope, std::string_view message) override;
  void write_at(std::chrono::system_clock::time_point at, LogLevel, std::string_view scope, std::string_view message) override;

 private:
  static uint8_t mask_of(const LogSink& sink) noexcept;

  // Bit n set: LogLevel n is enabled.
  std::atomic<uint8_t> _mask;
  // Held only to copy the pointer in or out; never across a write.
  mutable contract::Mutex _mutex;
  std::shared_ptr<LogSink> _sink DANNAN_GUARDED_BY(_mutex);
};

// How a node writes its log: "text" (ConsoleSink) or "json" (JsonSink), in
// any case. Throws std::invalid_argument naming the accepted spellings.
enum class LogFormat : unsigned char { text, json };
DANNAN_API LogFormat parse_log_format(std::string_view);
/// A ConsoleSink or a JsonSink on stderr, as `format` says. `wall` outlives it.
DANNAN_API std::shared_ptr<LogSink> console_sink(LogFormat format, LogLevel level, const contract::WallClock& wall);

// A component's logger: the node's sink and the component's short scope
// name, so every line says which component wrote it. Cheap to copy.
class DANNAN_API ScopedLogger {
 public:
  // A null sink is std::invalid_argument, naming the scope.
  ScopedLogger(std::shared_ptr<LogSink> sink, std::string scope);

  bool enabled(LogLevel level) const noexcept { return _sink->enabled(level); }
  void trace(std::string_view message) const { log(LogLevel::all, message); }
  void debug(std::string_view message) const { log(LogLevel::debug, message); }
  void info(std::string_view message) const { log(LogLevel::info, message); }
  void warn(std::string_view message) const { log(LogLevel::warn, message); }
  void error(std::string_view message) const { log(LogLevel::error, message); }
  void log(LogLevel level, std::string_view message) const {
    if (_sink->enabled(level)) _sink->write(level, _scope, message);
  }
  // Writes without asking the filter: for a caller that filtered already by its own rule, such
  // as a library's log callback carrying the library's own level. Safe from any thread.
  void emit(LogLevel level, std::string_view message) const { _sink->write(level, _scope, message); }

  const std::string& scope() const noexcept { return _scope; }
  // A logger for a part of this component: "net" becomes "net.client".
  ScopedLogger child(std::string_view part) const;

 private:
  std::shared_ptr<LogSink> _sink;
  std::string _scope;
};

}  // namespace dannan::status
