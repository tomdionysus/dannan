//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Log levels and scoped loggers: the inventory's row "log levels, scoped
// prefixes"; each component logs through its own scope.

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

#include "dannan/status/log.h"
#include "dannan/test/fixtures/gate.h"

namespace dannan::status {
namespace {

class Recording final : public LogSink {
 public:
  explicit Recording(LogLevel lowest) : floor(lowest) {}
  bool enabled(LogLevel level) const noexcept override { return static_cast<int>(level) >= static_cast<int>(floor); }
  void write(LogLevel level, std::string_view scope, std::string_view message) override {
    lines.push_back(std::string(log_level_name(level)) + " " + std::string(scope) + ": " + std::string(message));
  }
  LogLevel floor;
  std::vector<std::string> lines;
};

TEST(LogLevel, ParsesTheDocumentedSpellingsInAnyCase) {
  EXPECT_EQ(parse_log_level("all"), LogLevel::all);
  EXPECT_EQ(parse_log_level("Debug"), LogLevel::debug);
  EXPECT_EQ(parse_log_level("INFO"), LogLevel::info);
  EXPECT_EQ(parse_log_level("warning"), LogLevel::warn);
  EXPECT_EQ(parse_log_level("WARN"), LogLevel::warn);
  EXPECT_EQ(parse_log_level("error"), LogLevel::error);
  EXPECT_THROW(parse_log_level("verbose"), std::invalid_argument);
}

TEST(LogLevel, NamesRoundTrip) {
  for (const auto level : {LogLevel::all, LogLevel::debug, LogLevel::info, LogLevel::warn, LogLevel::error})
    EXPECT_EQ(parse_log_level(log_level_name(level)), level);
}

TEST(ScopedLogger, WritesOnlyWhatTheSinkEnablesUnderItsScope) {
  auto sink = std::make_shared<Recording>(LogLevel::info);
  const ScopedLogger logger(sink, "net");
  logger.debug("hidden");
  logger.info("dialled");
  logger.error("lost");
  ASSERT_EQ(sink->lines.size(), 2u);
  EXPECT_EQ(sink->lines[0], "INFO net: dialled");
  EXPECT_EQ(sink->lines[1], "ERROR net: lost");
}

TEST(ScopedLogger, AChildNamesThePartOfItsComponent) {
  auto sink = std::make_shared<Recording>(LogLevel::all);
  ScopedLogger(sink, "net").child("client").warn("x");
  ASSERT_EQ(sink->lines.size(), 1u);
  EXPECT_EQ(sink->lines[0], "WARN net.client: x");
}

// Named by its scope, so whoever wired a component without a log is told which.
TEST(ScopedLogger, RefusesToLogNowhere) {
  try {
    const ScopedLogger logger(nullptr, "net.client");
    FAIL() << "taken";
  } catch (const std::invalid_argument& refused) {
    EXPECT_NE(std::string(refused.what()).find("\"net.client\""), std::string::npos) << refused.what();
  }
}

TEST(NullSink, TakesNothingAtAnyLevel) {
  NullSink sink;
  for (const auto level : {LogLevel::all, LogLevel::debug, LogLevel::info, LogLevel::warn, LogLevel::error}) {
    EXPECT_FALSE(sink.enabled(level));
    sink.write(level, "net", "nowhere");
  }
}

const contract::SystemWallClock real_wall;

// 2026-11-03T18:40:01Z, whatever the machine's own clock says.
class FixedWall final : public contract::WallClock {
 public:
  uint64_t unix_ms() const noexcept override { return 1'793'731'201'000; }
};

TEST(ConsoleSink, EnablesItsLevelAndAbove) {
  const ConsoleSink sink(real_wall, LogLevel::warn);
  EXPECT_FALSE(sink.enabled(LogLevel::info));
  EXPECT_TRUE(sink.enabled(LogLevel::warn));
  EXPECT_TRUE(sink.enabled(LogLevel::error));
  EXPECT_TRUE(ConsoleSink(real_wall, LogLevel::all).enabled(LogLevel::all));
}

// The text sink: UTC time, level, scope and message on one line.
TEST(ConsoleSink, WritesOneLinePerRecord) {
  const FixedWall wall;
  std::ostringstream out;
  ConsoleSink sink(wall, LogLevel::info, &out);
  ScopedLogger(std::shared_ptr<LogSink>(&sink, [](LogSink*) {}), "net").warn("a peer left");
  EXPECT_EQ(out.str(), "2026-11-03 18:40:01Z WARN net: a peer left\n");
}

// The JSON sink: one object per line for a shipper, the same time and
// filtering, the message escaped as JSON requires.
TEST(JsonSink, WritesOneObjectPerLineEscaped) {
  const FixedWall wall;
  std::ostringstream out;
  auto sink = std::make_shared<JsonSink>(wall, LogLevel::info, &out);
  const ScopedLogger logger(std::shared_ptr<LogSink>(sink.get(), [](LogSink*) {}), "lugh.oauth");
  logger.debug("not written");
  logger.error("a \"quoted\" \\ path\nand a tab\t and \x01");
  EXPECT_TRUE(std::regex_match(
      out.str(),
      std::regex(
          R"re(\{"time":"2026-11-03T18:40:01Z","level":"ERROR","scope":"lugh\.oauth","message":"a \\"quoted\\" \\\\ path\\nand a tab\\t and \\u0001"\}\n)re")))
      << out.str();
}

// An inner sink whose device is held shut until the test opens it.
class Held final : public LogSink {
 public:
  bool enabled(LogLevel level) const noexcept override { return level >= LogLevel::info; }
  void write(LogLevel level, std::string_view scope, std::string_view message) override { write_at(std::chrono::system_clock::now(), level, scope, message); }
  void write_at(std::chrono::system_clock::time_point at, LogLevel level, std::string_view scope, std::string_view message) override {
    gate.enter_and_wait();
    std::lock_guard lock(mutex);
    lines.push_back(std::string(log_level_name(level)) + " " + std::string(scope) + ": " + std::string(message));
    times.push_back(at);
  }
  std::vector<std::string> taken() {
    std::lock_guard lock(mutex);
    return lines;
  }
  std::vector<std::chrono::system_clock::time_point> stamped() {
    std::lock_guard lock(mutex);
    return times;
  }
  test::Gate gate;
  std::mutex mutex;
  std::vector<std::string> lines;
  std::vector<std::chrono::system_clock::time_point> times;
};

// The asynchronous stage (P6): a writer never waits on the inner sink's
// device; past the queue's bound records are dropped and counted, and the
// count is written through after what was queued, in order.
TEST(AsyncSink, NeverWaitsOnItsSinkAndReportsWhatItDropped) {
  auto inner = std::make_shared<Held>();
  AsyncSink sink(inner, real_wall, 4);
  // Opened before the stage joins its thread, however the test leaves.
  test::GateOpener opener(inner->gate);
  EXPECT_TRUE(sink.enabled(LogLevel::info));
  EXPECT_FALSE(sink.enabled(LogLevel::debug));
  const ScopedLogger logger(std::shared_ptr<LogSink>(&sink, [](LogSink*) {}), "net");
  logger.info("record 0");
  // The stage's thread holds record 0 in the shut device: the queue is empty.
  ASSERT_TRUE(inner->gate.wait_for_entries(1));
  for (int i = 1; i <= 7; ++i) logger.info("record " + std::to_string(i));
  // Every write above returned with the device still shut.
  EXPECT_TRUE(inner->taken().empty());
  EXPECT_EQ(sink.dropped(), 3u);
  // Each record keeps the time it was written, not the time it went through.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto opened = std::chrono::system_clock::now();
  inner->gate.open();
  sink.flush();
  const auto times = inner->stamped();
  ASSERT_EQ(times.size(), 6u);
  for (size_t i = 0; i < 5; ++i) EXPECT_LT(times[i], opened) << i;
  const std::vector<std::string> expected{"INFO net: record 0", "INFO net: record 1", "INFO net: record 2",
                                          "INFO net: record 3", "INFO net: record 4", "WARN log: dropped 3 record(s): the log queue was full"};
  EXPECT_EQ(inner->taken(), expected);
  logger.warn("after");
  sink.flush();
  EXPECT_EQ(inner->taken().back(), "WARN net: after");
  EXPECT_EQ(sink.dropped(), 3u);
}

// A record's time, and the dropped line's, are the clock's the stage was given.
TEST(AsyncSink, StampsByTheClockItIsGiven) {
  const FixedWall wall;
  auto inner = std::make_shared<Held>();
  AsyncSink sink(inner, wall, 1);
  test::GateOpener opener(inner->gate);
  sink.write(LogLevel::info, "net", "record 0");
  ASSERT_TRUE(inner->gate.wait_for_entries(1));
  sink.write(LogLevel::info, "net", "record 1");
  sink.write(LogLevel::info, "net", "dropped");
  inner->gate.open();
  sink.flush();
  const std::chrono::system_clock::time_point at{std::chrono::milliseconds(wall.unix_ms())};
  EXPECT_EQ(inner->taken().back(), "WARN log: dropped 1 record(s): the log queue was full");
  EXPECT_EQ(inner->stamped(), (std::vector<std::chrono::system_clock::time_point>(3, at)));
}

// Asked to block (0.13.0, the audit), a writer that finds the queue full waits for room, and
// nothing is dropped.
TEST(AsyncSink, MayBlockRatherThanDrop) {
  auto inner = std::make_shared<Held>();
  AsyncSink sink(inner, real_wall, 2, AsyncSink::OnFull::block);
  test::GateOpener opener(inner->gate);
  sink.write(LogLevel::info, "net", "record 0");
  ASSERT_TRUE(inner->gate.wait_for_entries(1));
  sink.write(LogLevel::info, "net", "record 1");
  sink.write(LogLevel::info, "net", "record 2");
  std::atomic<bool> writing{false};
  std::thread release([&] {
    while (!writing.load()) std::this_thread::yield();
    inner->gate.open();
  });
  writing = true;
  sink.write(LogLevel::info, "net", "record 3");
  release.join();
  sink.flush();
  EXPECT_EQ(sink.dropped(), 0u);
  const std::vector<std::string> expected{"INFO net: record 0", "INFO net: record 1", "INFO net: record 2", "INFO net: record 3"};
  EXPECT_EQ(inner->taken(), expected);
}

// Destruction writes what is still queued before it joins.
TEST(AsyncSink, WritesWhatIsQueuedWhenDestroyed) {
  auto inner = std::make_shared<Held>();
  inner->gate.open();
  {
    AsyncSink sink(inner, real_wall, 64);
    for (int i = 0; i < 20; ++i) sink.write(LogLevel::info, "net", "record " + std::to_string(i));
  }
  const auto lines = inner->taken();
  ASSERT_EQ(lines.size(), 20u);
  EXPECT_EQ(lines.back(), "INFO net: record 19");
  EXPECT_THROW(AsyncSink(nullptr, real_wall), std::invalid_argument);
  EXPECT_THROW(AsyncSink(inner, real_wall, 0), std::invalid_argument);
}

TEST(LogFormat, ParsesTextAndJsonInAnyCase) {
  EXPECT_EQ(parse_log_format("text"), LogFormat::text);
  EXPECT_EQ(parse_log_format("JSON"), LogFormat::json);
  EXPECT_THROW(parse_log_format("xml"), std::invalid_argument);
  EXPECT_NE(dynamic_cast<JsonSink*>(console_sink(LogFormat::json, LogLevel::info, real_wall).get()), nullptr);
  EXPECT_NE(dynamic_cast<ConsoleSink*>(console_sink(LogFormat::text, LogLevel::info, real_wall).get()), nullptr);
}

}  // namespace
}  // namespace dannan::status
