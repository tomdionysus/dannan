//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// SimNetwork's hold and release by message type (0.16.0's first item; Mimir's six network orders and
// this project's named orders). A named order is made by holding a type's requests or answers and
// releasing them at the step it names, in send order, with no random choice.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;
using Leg = SimNetwork::Leg;

constexpr net::MessageType echo = net::message_type("test/echo");
constexpr net::MessageType other = net::message_type("test/other");

// Two or three nodes that know each other, each serving `echo` and `other` by answering the payload
// and writing down each payload served, in the order served.
struct Bed {
  explicit Bed(size_t size = 2) : nodes(world, size, {}, 0, 0, false) {
    served.resize(size);
    nodes.prepare = [this](size_t index, Node& node) {
      for (const auto type : {echo, other})
        node.context().routes().add({type == echo ? "test/echo" : "test/other", net::Lanes::control, net::Frames::any, false},
                                    [this, index](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
                                      served[index].push_back(request.payload.empty() ? 0 : request.payload[0]);
                                      return net::Handled::processed({net::message::ok, request.payload, {}});
                                    });
    };
    nodes.start_all();
    joined = world.run_until(
        [&] {
          for (size_t i = 0; i < nodes.size(); ++i)
            for (size_t j = 0; j < nodes.size(); ++j)
              if (i != j && !record(i, j)) return false;
          return true;
        },
        2'000'000);
  }

  // Node `of`'s record of node `about`, once it has one.
  std::optional<membership::NodeRecord> record(size_t of, size_t about) {
    for (const auto& record : nodes.node(of).context().nodes().active())
      if (record.id == nodes.id(about)) return record;
    return std::nullopt;
  }

  // A call of `type` from `from` to `to` carrying `byte`; its outcome lands in the returned slot.
  std::shared_ptr<std::optional<net::CallOutcome>> call(size_t from, size_t to, net::MessageType type, uint8_t byte) {
    auto slot = std::make_shared<std::optional<net::CallOutcome>>();
    (void)nodes.node(from).context().routes().call(*record(from, to), type, net::Bytes{byte}, sched::FrameType::control, 5s, world.io.get_executor(),
                                                   [slot](net::CallOutcome outcome) { *slot = std::move(outcome); });
    return slot;
  }

  void run_for(uint64_t ms) {
    const auto until = world.now_ms() + ms;
    world.run_until([&] { return world.now_ms() >= until; }, 2'000'000);
  }

  World world{3};
  std::vector<std::vector<uint8_t>> served;
  SimNodes nodes;
  bool joined = false;
};

TEST(SimHold, AHeldRequestIsServedOnlyOnceReleased) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  const auto answer = bed.call(1, 0, echo, 7);
  bed.run_for(1000);
  EXPECT_TRUE(bed.served[0].empty());
  EXPECT_FALSE(answer->has_value());
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  EXPECT_EQ(bed.nodes.network().release(hold), 1u);
  EXPECT_EQ(bed.nodes.network().held(hold), 0u);
  ASSERT_TRUE(bed.world.run_until([&] { return answer->has_value(); }, 2'000'000));
  ASSERT_TRUE((*answer)->reply) << (*answer)->failure;
  EXPECT_EQ((*answer)->reply->payload, net::Bytes{7});
  EXPECT_EQ(bed.served[0], std::vector<uint8_t>{7});
}

TEST(SimHold, AHeldAnswerLeavesTheRequestServedAndTheCallerWaiting) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::answer});
  const auto answer = bed.call(1, 0, echo, 9);
  bed.run_for(1000);
  EXPECT_EQ(bed.served[0], std::vector<uint8_t>{9});
  EXPECT_FALSE(answer->has_value());
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  bed.nodes.network().release(hold);
  ASSERT_TRUE(bed.world.run_until([&] { return answer->has_value(); }, 2'000'000));
  ASSERT_TRUE((*answer)->reply) << (*answer)->failure;
  EXPECT_EQ((*answer)->reply->payload, net::Bytes{9});
}

TEST(SimHold, HeldMessagesAreReleasedInTheOrderTheyWereSent) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  for (uint8_t byte = 1; byte <= 5; ++byte) {
    (void)bed.call(1, 0, echo, byte);
    bed.run_for(10);
  }
  ASSERT_EQ(bed.nodes.network().held(hold), 5u);
  bed.nodes.network().release(hold);
  bed.run_for(1000);
  EXPECT_EQ(bed.served[0], (std::vector<uint8_t>{1, 2, 3, 4, 5}));
}

TEST(SimHold, ARuleOnTheBytesKeepsOnlyTheMessagesItNames) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto requests = bed.nodes.network().hold({echo, Leg::request, {}, {}, [](const net::Bytes& bytes) { return bytes == net::Bytes{2}; }});
  const auto answers = bed.nodes.network().hold({echo, Leg::answer, {}, {}, [](const net::Bytes& bytes) { return bytes == net::Bytes{3}; }});
  for (uint8_t byte = 1; byte <= 3; ++byte) {
    (void)bed.call(1, 0, echo, byte);
    bed.run_for(100);
  }
  EXPECT_EQ(bed.served[0], (std::vector<uint8_t>{1, 3}));
  EXPECT_EQ(bed.nodes.network().held(requests), 1u);
  EXPECT_EQ(bed.nodes.network().held(answers), 1u);
}

TEST(SimHold, ACountReleasesTheFirstAndKeepsTheRest) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  for (uint8_t byte = 1; byte <= 3; ++byte) (void)bed.call(1, 0, echo, byte);
  bed.run_for(100);
  EXPECT_EQ(bed.nodes.network().release(hold, 1), 1u);
  bed.run_for(1000);
  EXPECT_EQ(bed.served[0], std::vector<uint8_t>{1});
  EXPECT_EQ(bed.nodes.network().held(hold), 2u);
  // Still holding: a fourth is kept behind the two.
  (void)bed.call(1, 0, echo, 4);
  bed.run_for(100);
  EXPECT_EQ(bed.nodes.network().held(hold), 3u);
  EXPECT_EQ(bed.nodes.network().release(hold, 10), 3u);
  bed.run_for(1000);
  EXPECT_EQ(bed.served[0], (std::vector<uint8_t>{1, 2, 3, 4}));
}

TEST(SimHold, DroppedMessagesNeverArriveAndTheCallEndsAtItsDeadline) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  const auto first = bed.call(1, 0, echo, 1);
  const auto second = bed.call(1, 0, echo, 2);
  bed.run_for(100);
  EXPECT_EQ(bed.nodes.network().drop(hold, 1), 1u);
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  EXPECT_EQ(bed.nodes.network().drop(hold), 1u);
  ASSERT_TRUE(bed.world.run_until([&] { return first->has_value() && second->has_value(); }, 2'000'000));
  EXPECT_FALSE((*first)->reply);
  EXPECT_FALSE((*second)->reply);
  EXPECT_TRUE(bed.served[0].empty());
}

TEST(SimHold, AHoldTakesOnlyItsTypeLegAndLink) {
  Bed bed(3);
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request, 1, 0});
  const auto other_type = bed.call(1, 0, other, 1);
  const auto other_sender = bed.call(2, 0, echo, 2);
  const auto other_receiver = bed.call(1, 2, echo, 3);
  const auto kept = bed.call(1, 0, echo, 4);
  ASSERT_TRUE(bed.world.run_until([&] { return other_type->has_value() && other_sender->has_value() && other_receiver->has_value(); }, 2'000'000));
  EXPECT_TRUE((*other_type)->reply);
  EXPECT_TRUE((*other_sender)->reply);
  EXPECT_TRUE((*other_receiver)->reply);
  EXPECT_FALSE(kept->has_value());
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  // An answer rule on the same link names the answering node as its sender.
  const auto answers = bed.nodes.network().hold({other, Leg::answer, 0, 1});
  const auto held_answer = bed.call(1, 0, other, 5);
  bed.run_for(1000);
  EXPECT_FALSE(held_answer->has_value());
  EXPECT_EQ(bed.nodes.network().held(answers), 1u);
}

TEST(SimHold, AnEndedHoldKeepsWhatItHeldAndTakesNoMore) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  const auto kept = bed.call(1, 0, echo, 1);
  bed.run_for(100);
  bed.nodes.network().end(hold);
  const auto passed = bed.call(1, 0, echo, 2);
  ASSERT_TRUE(bed.world.run_until([&] { return passed->has_value(); }, 2'000'000));
  EXPECT_TRUE((*passed)->reply);
  EXPECT_FALSE(kept->has_value());
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  bed.nodes.network().release(hold);
  ASSERT_TRUE(bed.world.run_until([&] { return kept->has_value(); }, 2'000'000));
  EXPECT_EQ(bed.served[0], (std::vector<uint8_t>{2, 1}));
}

TEST(SimHold, TheFirstMatchingHoldTakesAMessage) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto first = bed.nodes.network().hold({echo, Leg::request});
  const auto second = bed.nodes.network().hold({echo, Leg::request, 1});
  (void)bed.call(1, 0, echo, 1);
  bed.run_for(100);
  EXPECT_EQ(bed.nodes.network().held(first), 1u);
  EXPECT_EQ(bed.nodes.network().held(second), 0u);
}

TEST(SimHold, ANotificationIsHeldAsARequest) {
  Bed bed;
  ASSERT_TRUE(bed.joined);
  const auto hold = bed.nodes.network().hold({echo, Leg::request});
  ASSERT_TRUE(bed.nodes.network().at(1)->send(bed.nodes.id(0), net::Lane::control, net::Message{echo, net::Bytes{6}, {}}, sched::FrameType::control));
  bed.run_for(1000);
  EXPECT_TRUE(bed.served[0].empty());
  EXPECT_EQ(bed.nodes.network().held(hold), 1u);
  bed.nodes.network().release(hold);
  bed.run_for(1000);
  EXPECT_EQ(bed.served[0], std::vector<uint8_t>{6});
}

}  // namespace
}  // namespace dannan::test::sim
