//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A finished call keeps nothing of its caller's (0.16.0). Its deadline is waited on through the agreement's schedule, which
// cannot be cancelled: the default arms a timer that lives until the deadline, and the simulation keeps an event till then.
// A wait that owned the call kept every finished call, about 10 KB, and what its caller's functions hold, for the whole of its
// deadline: a node writing 1000 names a second under a 30-second deadline held some 300 MB for nothing.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/registers.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Bytes text(const std::string& of) { return Bytes(of.begin(), of.end()); }

// One node, its own genesis set, nobody to call; every wait it schedules is kept and never run, as a deadline's timer is
// that has not yet come due.
struct OneNode {
  boost::asio::io_context io;
  test::SteppedTime time;
  std::vector<std::function<void()>> waits;
  std::shared_ptr<MemoryStore> store = std::make_shared<MemoryStore>(io.get_executor(), true);
  Agreement agreement{io.get_executor(),
                      node(1),
                      node(9),
                      Agreement::Table{default_slots, ReplicaSet::of({node(1)}, 0)},
                      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                         std::function<void(std::optional<net::Bytes>, Unanswered)> done) { done(std::nullopt, {}); },
                      [](const identity::NodeId&, const std::string&) { return true; },
                      &time,
                      [this](std::chrono::milliseconds, std::function<void()> task) { waits.push_back(std::move(task)); }};
  Registers registers{agreement, "s", &time, TxnClock{}, slot_of, '/'};

  OneNode() { agreement.serve("s", "s", store); }
};

TEST(RunRelease, ACommittedChangeKeepsNothingOfItsCallerPastItsAnswer) {
  OneNode one;
  const auto token = std::make_shared<int>(7);
  std::optional<Outcome> told;
  one.registers.change(
      text("g/1"),
      [token](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, one.io.get_executor(), [&](Outcome out) { told = std::move(out); });
  one.io.run();
  ASSERT_TRUE(told);
  ASSERT_TRUE(told->committed) << told->why;
  // The deadline's wait is still pending, as it is for ten minutes on a real clock.
  ASSERT_FALSE(one.waits.empty());
  EXPECT_EQ(token.use_count(), 1) << "a finished change is still held by a wait that has not come due";
}

TEST(RunRelease, AWaitThatComesDueAfterTheCallIsGoneDoesNothing) {
  OneNode one;
  std::optional<Outcome> told;
  size_t answers = 0;
  one.registers.change(
      text("g/2"),
      [](std::optional<Bytes>) {
        Changed out;
        out.values = {text("v")};
        return out;
      },
      600s, one.io.get_executor(),
      [&](Outcome out) {
        ++answers;
        told = std::move(out);
      });
  one.io.run();
  ASSERT_TRUE(told && told->committed);
  // Past the deadline, every wait comes due: the call is gone, and is answered no second time.
  one.time.advance(601s);
  auto waits = std::move(one.waits);
  for (auto& wait : waits) wait();
  one.io.restart();
  one.io.run();
  EXPECT_EQ(answers, 1u);
}

}  // namespace
}  // namespace dannan::agree
