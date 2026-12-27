//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/leaving.h"
#include "dannan/identity/node_id.h"
#include "dannan/test/fixtures/sim/disk.h"

// A member's own going, from the design's 4.5, "Asked retire and stand-down".
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using Left = contract::Outcome<Recorded>;

constexpr milliseconds heartbeat{100};
constexpr milliseconds crossing{1};
constexpr milliseconds look{100};
// Several looks, and the decisions they lead to.
constexpr milliseconds a_while{1500};

NodeId id_of(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

class HandTime final : public contract::TimeSource {
 public:
  contract::TimePoint now() const noexcept override { return _now; }
  void reach(contract::TimePoint at) { _now = at; }

 private:
  contract::TimePoint _now{};
};

class ClusterLeaving : public testing::Test {
 protected:
  struct Seat {
    Seat(ClusterLeaving& of, uint8_t last) : self(id_of(last)), node(last) {
      EXPECT_TRUE(disk.make_directories("/state").ok());
      EXPECT_TRUE(disk.sync_directory("/").ok());
      boot(of, 1);
    }
    // As the node does at each start.
    void boot(ClusterLeaving& of, uint64_t incarnation) {
      leaving.reset();
      driver.reset();
      member.reset();
      log = std::make_unique<ChainLog>(disk, "/state/chain");
      EXPECT_TRUE(log->open(mark).ok());
      member = std::make_unique<ChainMember>(*log, of.time, self, incarnation, id_of(static_cast<uint8_t>(100 + node)), true);
      driver = std::make_unique<ChainDriver>(ChainDriver::Ports{.executor = of.io.get_executor(),
                                                                .self = self,
                                                                .member = member.get(),
                                                                .schedule = of.schedule(),
                                                                .call = of.caller(node),
                                                                .random = [](uint64_t) { return uint64_t{0}; },
                                                                .moved = {},
                                                                .differs = {},
                                                                .heard = {},
                                                                .round = milliseconds(50)});
      driver->start();
      leaving = std::make_unique<Leaving>(Leaving::Ports{.executor = of.io.get_executor(),
                                                         .self = self,
                                                         .member = member.get(),
                                                         .driver = driver.get(),
                                                         .schedule = of.schedule(),
                                                         .call = of.caller(node, true),
                                                         .stamp = [] { return contract::HlcStamp::of(1'000'000, 0); },
                                                         .free = [this] { return free; },
                                                         .stood_down = [this] { ++told; },
                                                         .every = look,
                                                         .round = milliseconds(50),
                                                         .within = milliseconds(1000)});
      leaving->start();
    }
    NodeId self;
    uint8_t node;
    NodeId mark;  // what a chain file made at the next boot is given
    test::sim::Random random{1};
    test::sim::Disk disk{random};
    std::unique_ptr<ChainLog> log;
    std::unique_ptr<ChainMember> member;
    std::unique_ptr<ChainDriver> driver;
    std::unique_ptr<Leaving> leaving;
    bool free = true;
    int told = 0;
  };

  Seat& seat(uint8_t node) {
    auto& held = seats[node];
    if (!held) held = std::make_unique<Seat>(*this, node);
    return *held;
  }
  void found(const std::vector<uint8_t>& nodes) {
    FoundedChange change;
    change.random.fill(nodes.front());
    change.settings.heartbeat = heartbeat;
    change.settings.dead_after = milliseconds(1000);
    for (const uint8_t each : nodes) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
    const Bytes first = link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
    for (const uint8_t each : nodes) seat(each).driver->found(first, io.get_executor(), [](std::optional<Learnt> came) { EXPECT_EQ(came, Learnt::learnt); });
    run(heartbeat * 3);
  }

  contract::Schedule schedule() {
    return [this](milliseconds wait, std::function<void()> task) -> contract::Cancel {
      const auto live = std::make_shared<bool>(true);
      events.emplace(time.now() + wait, [live, task = std::move(task)] {
        if (*live) task();
      });
      return [live] { *live = false; };
    };
  }
  bool apart(uint8_t one, uint8_t other) const { return down.contains(one) || down.contains(other) || cut.contains(std::minmax(one, other)); }
  // `asks`: the questions of the going itself, not the driver's.
  ChainDriver::Call caller(uint8_t from, bool asks = false) {
    return [this, from, asks](const NodeId& to, net::MessageType type, Bytes payload, milliseconds deadline,
                              std::function<void(std::optional<Bytes>, std::string)> done) {
      const uint8_t node = to.bytes.back();
      if (asks) ++asked;
      if (apart(from, node)) {
        schedule()(deadline, [done] { done(std::nullopt, "silent"); });
        return;
      }
      schedule()(crossing, [this, from, node, type, asks, payload = std::move(payload), done] {
        seat(node).driver->serve(id_of(from), type, payload, [this, asks, done](std::optional<Bytes> answer) {
          if (asks && garbled) answer = Bytes{9};
          schedule()(crossing, [done, answer] { done(answer, "refused"); });
        });
      });
    };
  }
  void settle() {
    io.restart();
    io.poll();
  }
  void run(milliseconds length) {
    const contract::TimePoint end = time.now() + length;
    for (settle(); !events.empty() && events.begin()->first <= end; settle()) {
      auto next = events.extract(events.begin());
      time.reach(next.key());
      next.mapped()();
    }
    time.reach(end);
  }
  void change(uint8_t node, ListChange wanted) {
    bool chosen = false;
    seat(node).driver->change([wanted](const ChainView&) { return StampedChange{.stamp = {}, .change = wanted}; }, milliseconds(1000), io.get_executor(),
                              [&chosen](const ChangeCame& came) { chosen = came.how == ChangeCame::How::chosen; });
    run(milliseconds(500));
    EXPECT_TRUE(chosen);
  }
  Left leave(uint8_t node, milliseconds length = a_while) {
    const auto came = std::make_shared<std::optional<Left>>();
    seat(node).leaving->leave(milliseconds(1000), io.get_executor(), [came](Left answer) { *came = std::move(answer); });
    run(length);
    EXPECT_TRUE(came->has_value());
    return came->value_or(Left{});
  }
  void refused(const Left& came, Reason reason, const std::string& names) {
    EXPECT_FALSE(came.ok());
    EXPECT_EQ(came.value.result, Result::refused);
    EXPECT_EQ(came.value.refusal.reason, reason);
    EXPECT_EQ(came.value.refusal.names, names);
  }
  uint64_t version(uint8_t node) { return seat(node).member->view()->version; }
  // As `node` lists `which`.
  bool marked(uint8_t node, uint8_t which) {
    const auto view = seat(node).member->view();
    const Member* const member = view->list.find(id_of(which));
    return member != nullptr && member->leaving;
  }
  bool stood_down(uint8_t node, uint8_t which) {
    const auto view = seat(node).member->view();
    return view->list.find(id_of(which)) == nullptr && std::ranges::any_of(view->list.retired, [which](const Retired& retired) {
             return retired.node == id_of(which) && retired.cause == RetiredFor::stood_down;
           });
  }

  boost::asio::io_context io;
  HandTime time;
  std::multimap<contract::TimePoint, std::function<void()>> events;
  std::map<uint8_t, std::unique_ptr<Seat>> seats;
  std::set<uint8_t> down;
  std::set<std::pair<uint8_t, uint8_t>> cut;
  int asked = 0;
  bool garbled = false;
};

// The mark.

TEST_F(ClusterLeaving, AMemberThatLeavesIsMarkedThenRetiredAndIsToldOnce) {
  found({1, 2, 3});
  const Left came = leave(3);
  EXPECT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value.version, 2u);
  for (const uint8_t each : std::initializer_list<uint8_t>{1, 2, 3}) {
    EXPECT_TRUE(stood_down(each, 3)) << int(each);
    EXPECT_EQ(version(each), 3u) << int(each);
  }
  run(a_while);
  EXPECT_EQ(seat(3).told, 1);
  EXPECT_EQ(seat(1).told + seat(2).told, 0);
}

TEST_F(ClusterLeaving, LeaveEndsAtTheMarkAndAMemberInAnOpenFormationStays) {
  found({1, 2, 3});
  seat(3).free = false;
  EXPECT_TRUE(leave(3).ok());
  run(a_while);
  EXPECT_TRUE(marked(1, 3));
  EXPECT_EQ(version(1), 2u);
  EXPECT_EQ(seat(3).told, 0);
  seat(3).free = true;
  run(a_while);
  EXPECT_TRUE(stood_down(1, 3));
  EXPECT_EQ(seat(3).told, 1);
}

TEST_F(ClusterLeaving, AskedAgainItIsAnsweredAsMarkedAndNoSecondRecordIsMade) {
  found({1, 2, 3});
  seat(3).free = false;
  EXPECT_TRUE(leave(3).ok());
  const Left again = leave(3);
  EXPECT_TRUE(again.ok());
  EXPECT_EQ(again.value.version, 2u);
  EXPECT_EQ(version(1), 2u);
}

TEST_F(ClusterLeaving, TheOnlyMemberIsRefusedAndNotMarked) {
  found({1});
  refused(leave(1), Reason::no_majority, "list");
  EXPECT_FALSE(marked(1, 1));
  EXPECT_EQ(version(1), 1u);
}

TEST_F(ClusterLeaving, ANodeOfNoFoundingAndANodeTheListDoesNotShowAreRefusedByName) {
  refused(leave(9), Reason::not_founded, "");
  found({1, 2, 3});
  EXPECT_TRUE(leave(3).ok());
  ASSERT_TRUE(stood_down(3, 3));
  refused(leave(3), Reason::not_a_member, identity::to_string(id_of(3)));
}

// Its disk lost the chain and it fetched it again: the list shows the node, but not this disk.
TEST_F(ClusterLeaving, ANodeWhoseSeatIsAnotherDisksIsRefusedAndDoesNotGoOnFromTheMark) {
  found({1, 2, 3});
  seat(3).free = false;
  ASSERT_TRUE(leave(3).ok());
  Seat& of = seat(3);
  ASSERT_TRUE(of.disk.remove("/state/chain").ok());
  of.mark = id_of(71);
  of.free = true;
  of.boot(*this, 1);
  of.driver->fetch(id_of(1), seat(1).member->view()->founding, io.get_executor(), [](std::optional<Learnt>) {});
  run(a_while);
  ASSERT_TRUE(marked(3, 3));
  EXPECT_TRUE(marked(1, 3)) << "it stood down for a disk that is gone";
  EXPECT_EQ(of.told, 0);
  refused(leave(3), Reason::not_a_member, identity::to_string(id_of(3)));
}

TEST_F(ClusterLeaving, WithNoDecidingHalfTheListIsNamedAndNothingIsMarked) {
  found({1, 2, 3});
  down = {1, 2};
  refused(leave(3), Reason::no_majority, "list");
  down.clear();
  run(a_while);
  EXPECT_FALSE(marked(1, 3));
}

TEST_F(ClusterLeaving, AfterTheDriverStoppedItIsUnavailable) {
  found({1, 2, 3});
  seat(3).driver->stop();
  EXPECT_EQ(leave(3).fault, contract::Fault::unavailable);
}

// The going.

TEST_F(ClusterLeaving, ADelayKeepsItUntilItIsEndedAndAPlainHoldDoesNot) {
  found({1, 2, 3});
  change(1, HoldChange{.member = id_of(3), .system = "manannan", .spaces = {}, .reason = "draining", .delay = true});
  EXPECT_TRUE(leave(3).ok());
  run(a_while);
  EXPECT_TRUE(marked(1, 3));
  EXPECT_FALSE(stood_down(1, 3));
  // Another member's delay, and a hold that is no delay, keep nothing back.
  change(1, HoldChange{.member = id_of(2), .system = "manannan", .spaces = {}, .reason = "draining", .delay = true});
  change(1, HoldChange{.member = id_of(3), .system = "lir", .spaces = {}, .reason = "queue", .delay = false});
  change(2, HoldEndedChange{.hold = 2, .member = {}});
  run(a_while);
  EXPECT_TRUE(stood_down(1, 3));
}

TEST_F(ClusterLeaving, ItStaysWhileThoseThatWouldBeLeftCannotDecideAlone) {
  found({1, 2, 3});
  down = {1};
  // Two of the three decide the mark; of the two that would be left, the second decides nothing alone.
  EXPECT_TRUE(leave(3).ok());
  run(a_while);
  EXPECT_TRUE(marked(2, 3));
  EXPECT_FALSE(stood_down(2, 3));
  down.clear();
  run(a_while);
  EXPECT_TRUE(stood_down(1, 3));
  EXPECT_EQ(seat(3).told, 1);
}

TEST_F(ClusterLeaving, ItIsNotToldUntilThoseLeftHoldTheRecord) {
  found({1, 2, 3});
  EXPECT_TRUE(leave(3, milliseconds(50)).ok());
  for (int step = 0; step < 2000 && !stood_down(3, 3); ++step) run(crossing);
  ASSERT_TRUE(stood_down(3, 3));
  ASSERT_EQ(seat(3).told, 0);
  // The second alone answers, and it cannot decide without the first.
  cut = {{1, 3}};
  run(a_while);
  EXPECT_EQ(seat(3).told, 0);
  cut.clear();
  run(a_while);
  EXPECT_EQ(seat(3).told, 1);
}

TEST_F(ClusterLeaving, AnAnswerThatCannotBeReadCountsForNothing) {
  found({1, 2, 3});
  garbled = true;
  EXPECT_TRUE(leave(3).ok());
  run(a_while);
  EXPECT_FALSE(stood_down(1, 3));
  garbled = false;
  run(a_while);
  EXPECT_TRUE(stood_down(1, 3));
}

TEST_F(ClusterLeaving, StartedAgainItGoesOnFromTheMarkInItsOwnIncarnationAlone) {
  found({1, 2, 3});
  seat(3).free = false;
  EXPECT_TRUE(leave(3).ok());
  seat(3).free = true;
  seat(3).boot(*this, 2);
  run(a_while);
  EXPECT_FALSE(stood_down(1, 3));
  seat(3).boot(*this, 1);
  run(a_while);
  EXPECT_TRUE(stood_down(1, 3));
  EXPECT_EQ(seat(3).told, 1);
}

TEST_F(ClusterLeaving, OneThatCameBackLeavesAgainAndIsToldAgain) {
  found({1, 2, 3});
  EXPECT_TRUE(leave(3).ok());
  ASSERT_EQ(seat(3).told, 1);
  change(1, JoinedChange{.node = id_of(3), .incarnation = 2, .systems = {}, .former_of = {}});
  seat(3).driver->fetch(id_of(1), seat(1).member->view()->founding, io.get_executor(), [](std::optional<Learnt>) {});
  run(a_while);
  ASSERT_NE(seat(3).member->view()->list.find(id_of(3)), nullptr);
  EXPECT_EQ(seat(3).told, 1);
  EXPECT_TRUE(leave(3).ok());
  run(a_while);
  EXPECT_EQ(seat(1).member->view()->list.find(id_of(3)), nullptr);
  EXPECT_EQ(seat(3).told, 2);
}

TEST_F(ClusterLeaving, WhereEveryMemberLeavesTheLastOneStays) {
  found({1, 2});
  seat(1).free = seat(2).free = false;
  EXPECT_TRUE(leave(1).ok());
  EXPECT_TRUE(leave(2).ok());
  seat(1).free = seat(2).free = true;
  run(a_while * 2);
  EXPECT_EQ(seat(1).told + seat(2).told, 1);
  const uint8_t left = seat(1).told == 0 ? 1 : 2;
  EXPECT_TRUE(marked(left, left));
  EXPECT_TRUE(stood_down(left, left == 1 ? 2 : 1));
}

TEST_F(ClusterLeaving, NothingIsAskedByAMemberThatStaysNorAfterAStop) {
  found({1, 2, 3});
  run(a_while);
  EXPECT_EQ(asked, 0);
  seat(3).free = false;
  EXPECT_TRUE(leave(3).ok());
  seat(3).leaving->stop();
  seat(3).free = true;
  run(a_while);
  EXPECT_EQ(asked, 0);
  EXPECT_FALSE(stood_down(1, 3));
}

}  // namespace
}  // namespace dannan::cluster
