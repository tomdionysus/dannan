//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/change.h"
#include "dannan/cluster/declaring.h"
#include "dannan/test/fixtures/sim/disk.h"

// What a node's host declares it runs, brought into the list: the design's 4.1 (`system`) and 4.11.
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds heartbeat{100};
constexpr milliseconds crossing{1};
// Several looks, and the decisions they lead to.
constexpr milliseconds a_while{3000};

NodeId id_of(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

SystemFields runs(const std::string& system, uint64_t capacity) {
  return {
      .system = system, .holds_heads = true, .stores_objects = true, .capacity = capacity, .stored_format = 1, .capabilities = {"guards"}, .incarnation = 1};
}

class HandTime final : public contract::TimeSource {
 public:
  contract::TimePoint now() const noexcept override { return _now; }
  void reach(contract::TimePoint at) { _now = at; }

 private:
  contract::TimePoint _now{};
};

class ClusterDeclaring : public testing::Test {
 protected:
  struct Seat {
    Seat(ClusterDeclaring& of, uint8_t node) : self(id_of(node)) {
      EXPECT_TRUE(disk.make_directories("/state").ok());
      EXPECT_TRUE(disk.sync_directory("/").ok());
      EXPECT_TRUE(log.open({}).ok());
      member = std::make_unique<ChainMember>(log, of.time, self, 1, id_of(static_cast<uint8_t>(100 + node)), true);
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
    }
    NodeId self;
    test::sim::Random random{1};
    test::sim::Disk disk{random};
    ChainLog log{disk, "/state/chain"};
    std::unique_ptr<ChainMember> member;
    std::unique_ptr<ChainDriver> driver;
    std::unique_ptr<Declaring> declaring;
  };

  Seat& seat(uint8_t node) {
    auto& held = seats[node];
    if (!held) held = std::make_unique<Seat>(*this, node);
    return *held;
  }
  // Nodes 1 to 3; node 1 runs `systems` by the founding's own record.
  void found(const std::vector<SystemFields>& systems, NodeId mark_of_first = {}) {
    FoundedChange change;
    change.random.fill(1);
    change.settings.heartbeat = heartbeat;
    change.settings.dead_after = milliseconds(1000);
    for (const uint8_t each : nodes) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
    change.members.front().systems = systems;
    change.members.front().mark = mark_of_first;
    const Bytes first = link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
    for (const uint8_t each : nodes) seat(each).driver->found(first, io.get_executor(), [](std::optional<Learnt> came) { EXPECT_EQ(came, Learnt::learnt); });
    run(heartbeat * 3);
  }
  // Node 1 is started with this declaration.
  void declare(std::vector<SystemFields> systems) {
    Seat& of = seat(1);
    of.declaring = std::make_unique<Declaring>(Declaring::Ports{.executor = io.get_executor(),
                                                                .self = of.self,
                                                                .member = of.member.get(),
                                                                .driver = of.driver.get(),
                                                                .schedule = schedule(),
                                                                .stamp = [] { return contract::HlcStamp::of(1'000'000, 0); },
                                                                .systems = declared(std::move(systems)),
                                                                .every = milliseconds(100),
                                                                .within = milliseconds(500)});
    of.declaring->start();
  }
  void change(uint8_t node, ListChange wanted) {
    bool chosen = false;
    seat(node).driver->change([wanted](const ChainView&) { return StampedChange{.stamp = {}, .change = wanted}; }, milliseconds(1000), io.get_executor(),
                              [&chosen](const ChangeCame& came) { chosen = came.how == ChangeCame::How::chosen; });
    run(milliseconds(500));
    EXPECT_TRUE(chosen);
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
  ChainDriver::Call caller(uint8_t from) {
    return [this, from](const NodeId& to, net::MessageType type, Bytes payload, milliseconds deadline,
                        std::function<void(std::optional<Bytes>, std::string)> done) {
      const uint8_t node = to.bytes.back();
      if (down.contains(from) || down.contains(node)) {
        schedule()(deadline, [done] { done(std::nullopt, "silent"); });
        return;
      }
      schedule()(crossing, [this, from, node, type, payload = std::move(payload), done] {
        seat(node).driver->serve(id_of(from), type, payload,
                                 [this, done](std::optional<Bytes> answer) { schedule()(crossing, [done, answer] { done(answer, "refused"); }); });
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
  uint64_t version() { return seat(2).member->view()->version; }
  // What the list, as node 2 holds it, shows node 1 to run.
  std::vector<SystemFields> shown() {
    const auto view = seat(2).member->view();
    const Member* const member = view->list.find(id_of(1));
    return member == nullptr ? std::vector<SystemFields>{} : member->systems;
  }

  const std::vector<uint8_t> nodes{1, 2, 3};
  boost::asio::io_context io;
  HandTime time;
  std::multimap<contract::TimePoint, std::function<void()>> events;
  std::map<uint8_t, std::unique_ptr<Seat>> seats;
  std::set<uint8_t> down;
};

TEST_F(ClusterDeclaring, ADeclarationIsPutInOneFormWhateverOrderItWasWrittenIn) {
  SystemFields written = runs("macha", 7);
  written.capabilities = {"stamps", "guards", "stamps"};
  written.incarnation = 9;
  const auto systems = declared({written});
  ASSERT_EQ(systems.size(), 1u);
  EXPECT_EQ(systems[0].capabilities, (std::vector<std::string>{"guards", "stamps"}));
  EXPECT_EQ(systems[0].incarnation, 1u) << "the host does not choose it";
  EXPECT_EQ(systems[0].capacity, 7u);
}

TEST_F(ClusterDeclaring, ASystemWithoutANameOrDeclaredTwiceIsRefused) {
  EXPECT_THROW(declared({runs("", 1)}), std::invalid_argument);
  EXPECT_THROW(declared({runs("macha", 1), runs("dagda", 1), runs("macha", 2)}), std::invalid_argument);
  EXPECT_NO_THROW(declared({runs("macha", 1), runs("dagda", 1)}));
}

TEST_F(ClusterDeclaring, WhatDiffersIsRecordedOneRecordForEachSystem) {
  found({runs("macha", 1), runs("lir", 1)});
  declare({runs("macha", 2), runs("dagda", 3), runs("lir", 1)});
  run(a_while);
  EXPECT_EQ(shown(), (std::vector<SystemFields>{runs("macha", 2), runs("lir", 1), runs("dagda", 3)}));
  EXPECT_EQ(version(), 3u);
}

TEST_F(ClusterDeclaring, WhatTheListShowsAlreadyMakesNoRecordWhateverItsIncarnation) {
  found({runs("macha", 1)});
  change(2, IncarnationChange{.node = id_of(1), .system = "macha", .incarnation = 4, .cause = "lost", .mark = {}});
  declare({runs("macha", 1)});
  run(a_while);
  EXPECT_EQ(version(), 2u);
  declare({runs("macha", 2)});
  run(a_while);
  ASSERT_EQ(shown().size(), 1u);
  EXPECT_EQ(shown()[0].capacity, 2u);
  EXPECT_EQ(shown()[0].incarnation, 4u);
}

TEST_F(ClusterDeclaring, ASystemLeftOutOfTheDeclarationStaysAsItIs) {
  found({runs("macha", 1), runs("dagda", 1)});
  declare({runs("macha", 1)});
  run(a_while);
  EXPECT_EQ(version(), 1u);
  EXPECT_EQ(shown().size(), 2u);
}

TEST_F(ClusterDeclaring, WhatIsChangedAfterItWasShownIsNotUndone) {
  found({});
  declare({runs("macha", 1)});
  run(a_while);
  ASSERT_EQ(shown(), std::vector<SystemFields>{runs("macha", 1)});
  change(2, SystemChange{.node = id_of(1), .fields = runs("macha", 5)});
  run(a_while);
  EXPECT_EQ(shown(), std::vector<SystemFields>{runs("macha", 5)});
  EXPECT_EQ(version(), 3u);
}

TEST_F(ClusterDeclaring, ANodeOfNoFoundingWaitsUntilTheListShowsIt) {
  declare({runs("macha", 1)});
  run(a_while);
  EXPECT_EQ(seat(1).member->view()->version, 0u);
  found({});
  run(a_while);
  EXPECT_EQ(shown(), std::vector<SystemFields>{runs("macha", 1)});
}

TEST_F(ClusterDeclaring, WhileTheListCannotBeChangedItIsAskedAgain) {
  found({});
  down = {2, 3};
  declare({runs("macha", 1)});
  run(a_while);
  EXPECT_EQ(seat(1).member->view()->version, 1u);
  down.clear();
  run(a_while);
  EXPECT_EQ(shown(), std::vector<SystemFields>{runs("macha", 1)});
  EXPECT_EQ(version(), 2u);
}

// The seat is another disk's: what this node runs is said once the seat is its own again.
TEST_F(ClusterDeclaring, ANodeWhoseSeatIsAnotherDisksDeclaresNothing) {
  found({}, id_of(77));
  ASSERT_FALSE(seat(1).member->view()->seated);
  declare({runs("macha", 1)});
  run(a_while);
  EXPECT_EQ(version(), 1u);
  change(2, IncarnationChange{.node = id_of(1), .system = {}, .incarnation = 2, .cause = "its disk was lost", .mark = {}});
  run(a_while);
  EXPECT_EQ(shown(), std::vector<SystemFields>{runs("macha", 1)});
}

TEST_F(ClusterDeclaring, StoppedItProposesNothingMore) {
  found({});
  declare({runs("macha", 1)});
  seat(1).declaring->stop();
  run(a_while);
  EXPECT_EQ(version(), 1u);
}

}  // namespace
}  // namespace dannan::cluster
