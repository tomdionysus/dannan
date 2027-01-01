//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Agreement::stop() (0.16.0, Node's stop order, row 1): once stopped, no port of the owner is entered again; a second
// stop waits for nothing and says nothing; a stop from inside one of the ports closes without waiting and says so.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/status/log.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::agree {
namespace {

struct Lines final : status::LogSink {
  std::vector<std::string> lines;
  size_t errors = 0;
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel level, std::string_view, std::string_view message) override {
    lines.emplace_back(message);
    if (level == status::LogLevel::error) ++errors;
  }
  size_t holding(const std::string& part) const {
    return static_cast<size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; }));
  }
};

// An agreement whose only advert is this node's slot 0 of space "s", read through `adverts`, and counted.
struct Owner {
  boost::asio::io_context io;
  test::SteppedTime time;
  std::shared_ptr<Lines> said = std::make_shared<Lines>();
  identity::NodeId self = [] {
    identity::NodeId out;
    out.bytes[15] = 1;
    return out;
  }();
  size_t read = 0;
  std::function<void()> inside;
  std::unique_ptr<Agreement> agreement = std::make_unique<Agreement>(
      io.get_executor(), self, identity::NodeId{}, Agreement::Table{8, ReplicaSet::of({self}, 0)},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, Unanswered)>) { return contract::Cancel([] {}); },
      [](const identity::NodeId&, const std::string&) { return true; }, &time, Agreement::Schedule{}, Agreement::Publish{},
      [this](const std::string&) {
        ++read;
        if (inside) inside();
        return std::vector<std::pair<identity::NodeId, net::Bytes>>{{self, net::Bytes{0x01}}};
      },
      Agreement::Tuning{}, Agreement::Unknown{}, nullptr, nullptr, Agreement::Wrap{}, status::ScopedLogger(said, "agree"));
};

TEST(AgreementStop, NoPortIsEnteredAfterAStopAndASecondStopSaysNothing) {
  Owner owner;
  EXPECT_EQ(owner.agreement->hint("s", 0), std::vector<identity::NodeId>{owner.self}) << "the control: a running agreement reads its owner's adverts";
  EXPECT_EQ(owner.read, 1u);
  owner.agreement->stop();
  EXPECT_TRUE(owner.agreement->hint("s", 0).empty());
  EXPECT_EQ(owner.read, 1u) << "the owner's advert port was entered after the stop";
  owner.agreement->stop();
  owner.agreement.reset();
  EXPECT_TRUE(owner.said->lines.empty()) << "a second stop, or the destructor's after a stop, said something";
}

// The in-port rule (the stop order's amendment 4): inside a port the stop's wait would be on its own caller, so it
// closes, says so at error level and returns; the owner's stop from outside, here the destructor's, still ends it.
// Break: the error line taken out of stop().
TEST(AgreementStop, AStopFromInsideAPortClosesAndIsSaidAsAFault) {
  Owner owner;
  owner.inside = [&owner] {
    owner.inside = {};
    owner.agreement->stop();
  };
  (void)owner.agreement->hint("s", 0);
  EXPECT_EQ(owner.said->holding("from inside one of its owner's ports"), 1u);
  EXPECT_EQ(owner.said->errors, 1u);
  EXPECT_TRUE(owner.agreement->hint("s", 0).empty());
  EXPECT_EQ(owner.read, 1u) << "a port was entered after a stop from inside one";
  owner.agreement.reset();
  EXPECT_EQ(owner.said->errors, 1u) << "the stop from outside, after the one inside, said something";
}

// The stop order's row 10: an agreement once stopped serves no space, so no store is handed to it after the stop.
TEST(AgreementStop, AStoppedAgreementRefusesToServeASpace) {
  Owner owner;
  owner.agreement->stop();
  try {
    owner.agreement->serve("s", "s", std::make_shared<MemoryStore>(owner.io.get_executor(), true));
    ADD_FAILURE() << "a space was served after the stop";
  } catch (const std::invalid_argument& error) {
    EXPECT_STREQ(error.what(), "the agreement has stopped");
  }
}

}  // namespace
}  // namespace dannan::agree
