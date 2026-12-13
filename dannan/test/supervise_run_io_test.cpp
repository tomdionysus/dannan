//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <boost/asio/post.hpp>
#include <stdexcept>

#include "dannan/supervise/run_io.h"
#include "fixtures/recording_sink.h"

using namespace dannan;

namespace {

namespace asio = boost::asio;

struct Escaping {
  std::shared_ptr<test::RecordingSink> sink = std::make_shared<test::RecordingSink>();
  std::vector<std::string> events;
  std::vector<std::string> last;
  supervise::Escape escape{status::ScopedLogger(sink, "io"), [this] { events.push_back("flush"); }, [this](std::string_view line) { last.emplace_back(line); },
                           [this] { events.push_back("terminate"); }};
};

struct Odd {};

// A sink whose every write throws, as a full disk's might.
struct Throwing final : status::LogSink {
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel, std::string_view, std::string_view) override { throw std::runtime_error("no room"); }
};

}  // namespace

TEST(RunIo, AnIoThatRunsOutReturnsAndEndsNothing) {
  Escaping e;
  asio::io_context io;
  int ran = 0;
  asio::post(io, [&] { ++ran; });
  supervise::run_io(io, e.escape);
  EXPECT_EQ(ran, 1);
  EXPECT_TRUE(e.events.empty());
  EXPECT_TRUE(e.sink->lines().empty());
}

TEST(RunIo, AnEscapedExceptionIsLoggedAndFlushedBeforeTheEnd) {
  Escaping e;
  asio::io_context io;
  asio::post(io, [] { throw std::out_of_range("slot 7 past the end"); });
  supervise::run_io(io, e.escape);
  ASSERT_EQ(e.sink->lines(status::LogLevel::error).size(), 1u);
  EXPECT_EQ(e.sink->lines(status::LogLevel::error)[0], "an exception escaped a handler: std::out_of_range: slot 7 past the end");
  EXPECT_EQ(e.events, (std::vector<std::string>{"flush", "terminate"}));
  EXPECT_TRUE(e.last.empty());
}

TEST(RunIo, AnExceptionOfAnyTypeIsNamed) {
  Escaping e;
  asio::io_context io;
  asio::post(io, [] { throw Odd{}; });
  supervise::run_io(io, e.escape);
  ASSERT_EQ(e.sink->lines(status::LogLevel::error).size(), 1u);
  EXPECT_EQ(e.sink->lines(status::LogLevel::error)[0], "an exception escaped a handler: (anonymous namespace)::Odd");
  EXPECT_EQ(e.events, (std::vector<std::string>{"flush", "terminate"}));
}

TEST(RunIo, ALoggerThatThrowsLeavesTheLineToTheLastResortAndStillEnds) {
  Escaping e;
  e.escape.log = status::ScopedLogger(std::make_shared<Throwing>(), "io");
  asio::io_context io;
  asio::post(io, [] { throw std::logic_error("bad state"); });
  supervise::run_io(io, e.escape);
  EXPECT_EQ(e.last, (std::vector<std::string>{"an exception escaped a handler: std::logic_error: bad state"}));
  EXPECT_EQ(e.events, (std::vector<std::string>{"terminate"}));
}

TEST(RunIo, ALastResortThatThrowsStillEnds) {
  Escaping e;
  e.escape.log = status::ScopedLogger(std::make_shared<Throwing>(), "io");
  e.escape.last_resort = [](std::string_view) { throw std::runtime_error("stderr closed"); };
  asio::io_context io;
  asio::post(io, [] { throw 42; });
  supervise::run_io(io, e.escape);
  EXPECT_EQ(e.events, (std::vector<std::string>{"terminate"}));
}

TEST(RunIo, AFlushThatThrowsLeavesTheLineToTheLastResort) {
  Escaping e;
  e.escape.flush = [] { throw std::runtime_error("queue gone"); };
  asio::io_context io;
  asio::post(io, [] { throw std::runtime_error("lost"); });
  supervise::run_io(io, e.escape);
  EXPECT_EQ(e.sink->lines(status::LogLevel::error).size(), 1u);
  EXPECT_EQ(e.last, (std::vector<std::string>{"an exception escaped a handler: std::runtime_error: lost"}));
  EXPECT_EQ(e.events, (std::vector<std::string>{"terminate"}));
}
