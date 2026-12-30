//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_wire.h"
#include "dannan/test/fixtures/sim/disk.h"

// What moves the chain (the design's 4.1 and 4.6), over a network and a clock moved by hand: every
// wait is an event, so each run is the same.
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using How = ChangeCame::How;
using test::sim::Disk;
using test::sim::Random;

constexpr milliseconds heartbeat{100};
constexpr milliseconds crossing{1};
constexpr milliseconds plenty{10'000};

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

struct World {
  contract::Cancel after(milliseconds wait, std::function<void()> task) {
    const auto live = std::make_shared<bool>(true);
    events.emplace(time.now() + wait, [live, task = std::move(task)] {
      if (*live) task();
    });
    return [live] { *live = false; };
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

  HandTime time;
  boost::asio::io_context io;
  std::multimap<contract::TimePoint, std::function<void()>> events;
};

FoundedChange founding_of(uint8_t count, milliseconds fence = milliseconds(0)) {
  FoundedChange change;
  change.random.fill(1);
  change.settings.heartbeat = heartbeat;
  change.settings.fence = fence;
  for (uint8_t each = 1; each <= count; ++each) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
  return change;
}

struct Node {
  Node(uint8_t last, World& world, const NodeId& mark = {}) : self(id_of(last)), log(disk, "/state/chain") {
    EXPECT_TRUE(disk.make_directories("/state").ok());
    EXPECT_TRUE(disk.sync_directory("/").ok());
    EXPECT_TRUE(log.open(mark).ok());
    member = std::make_unique<ChainMember>(log, world.time, self, 1, id_of(static_cast<uint8_t>(100 + last)), true);
  }
  NodeId self;
  Random random{1};
  Disk disk{random};
  ChainLog log;
  std::unique_ptr<ChainMember> member;
  std::unique_ptr<ChainDriver> driver;
  std::vector<uint64_t> moved;
  std::set<NodeId> differs;
  std::vector<bool> leases;
};

class ClusterChainDriver : public testing::Test {
 protected:
  // Nodes 1 to `count` founded together, with `more` that hold nothing.
  void found(uint8_t count, uint8_t more = 0) {
    const std::vector<Bytes> first{link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = founding_of(count, fence)}))};
    founding = hash_record(first[0]);
    record_one = first;
    for (uint8_t each = 1; each <= count + more; ++each) {
      nodes.push_back(std::make_unique<Node>(each, world));
      if (each <= count) {
        EXPECT_EQ(nodes.back()->member->learn(first, founding), Learnt::learnt);
      }
      drive(nodes.size() - 1);
    }
  }
  // The node's disk lost the chain: the file made in its place has another mark than the list shows.
  void lose_disk(size_t place) {
    nodes[place] = std::make_unique<Node>(static_cast<uint8_t>(place + 1), world, id_of(71));
    EXPECT_EQ(nodes[place]->member->learn(record_one, founding), Learnt::learnt);
    EXPECT_FALSE(nodes[place]->member->view()->seated);
    drive(place);
  }
  void drive(size_t place) {
    Node& node = *nodes[place];
    node.driver = std::make_unique<ChainDriver>(ChainDriver::Ports{
        .executor = world.io.get_executor(),
        .self = node.self,
        .member = node.member.get(),
        .schedule = [this](milliseconds wait, std::function<void()> task) { return world.after(wait, std::move(task)); },
        .call = [this, place](
                    const NodeId& to, net::MessageType type, Bytes payload, milliseconds deadline,
                    std::function<void(std::optional<Bytes>, std::string)> done) { call(place, to, type, std::move(payload), deadline, std::move(done)); },
        .random = [this](uint64_t below) { return below == 0 ? 0 : (seed = seed * 6364136223846793005u + 1442695040888963407u, (seed >> 33) % below); },
        .moved = [&node](const std::shared_ptr<const ChainView>& view) { node.moved.push_back(view->version); },
        .differs = [&node](const NodeId& other) { node.differs.insert(other); },
        .leased = [&node](bool leased) { node.leases.push_back(leased); },
        .round = round});
  }
  void start() {
    for (const auto& node : nodes) node->driver->start();
  }
  // Whether a message of this kind gets from one node to the other; an answer needs only its way back.
  bool passes(size_t from, size_t to) const { return !down.contains(from) && !down.contains(to) && !cut.contains({from, to}); }
  void call(size_t from, const NodeId& to, net::MessageType type, Bytes payload, milliseconds deadline,
            std::function<void(std::optional<Bytes>, std::string)> done) {
    const auto place = static_cast<size_t>(to.bytes.back()) - 1;
    ++sent[type];
    waits[type] = deadline;
    if (!passes(from, place)) {
      world.after(deadline, [done] { done(std::nullopt, "silent"); });
      return;
    }
    world.after(crossing, [this, from, place, type, payload = std::move(payload), done, deadline] {
      nodes[place]->driver->serve(nodes[from]->self, type, payload, [this, from, place, done, deadline, type](std::optional<Bytes> answer) {
        if (!passes(place, from) || lost_answers.contains({type, place})) {
          world.after(deadline, [done] { done(std::nullopt, "silent"); });
          return;
        }
        world.after(crossing, [done, answer] { done(answer, ""); });
      });
    });
  }
  // Asks `place` for a change the list calls for whatever it says.
  std::shared_ptr<std::optional<ChangeCame>> change(size_t place, ListChange wanted, milliseconds deadline = plenty) {
    return change_if(place, [wanted](const ChainView&) { return std::optional<StampedChange>({.stamp = {}, .change = wanted}); }, deadline);
  }
  std::shared_ptr<std::optional<ChangeCame>> change_if(size_t place, ChainDriver::Wanted wanted, milliseconds deadline = plenty) {
    auto came = std::make_shared<std::optional<ChangeCame>>();
    nodes[place]->driver->change(std::move(wanted), deadline, world.io.get_executor(), [came](ChangeCame each) {
      EXPECT_FALSE(came->has_value()) << "told twice";
      *came = std::move(each);
    });
    return came;
  }
  // From the start, with a change asked of node 1: node 2 accepts the record, its answer is lost, and
  // node 1 is cut off. The promise is asked at 100 and heard at 102; the accept is taken at 103.
  void accepted_unheard() {
    world.run(heartbeat + crossing * 2);
    lost_answers = {{net::message::chain_step, 1}};
    world.run(crossing);
    lost_answers.clear();
    down = {0};
  }
  const ChainView& view(size_t place) { return *(held = nodes[place]->member->view()); }
  void expect_all_at(uint64_t version) {
    for (const auto& node : nodes) {
      EXPECT_EQ(node->member->view()->version, version);
      EXPECT_EQ(node->member->view()->hash, nodes[0]->member->view()->hash);
    }
  }

  bool leased(size_t place) const { return nodes[place]->member->leased_until().has_value(); }

  // Set before found().
  milliseconds fence{0};
  milliseconds round{50};

  World world;
  std::vector<std::unique_ptr<Node>> nodes;
  RecordHash founding;
  std::vector<Bytes> record_one;
  std::set<size_t> down;
  std::set<std::pair<size_t, size_t>> cut;
  std::set<std::pair<net::MessageType, size_t>> lost_answers;
  std::map<net::MessageType, int> sent;
  std::map<net::MessageType, milliseconds> waits;
  uint64_t seed = 7;
  std::shared_ptr<const ChainView> held;
};

SettingChange notice_of(int64_t value) { return {SettingName::notice, value}; }

TEST_F(ClusterChainDriver, AChangeIsChosenAndReachesEveryMemberWithoutAHeartbeatsWait) {
  found(3);
  start();
  const auto came = change(0, LeavingChange{id_of(2)});
  world.run(heartbeat - milliseconds(1));
  EXPECT_FALSE(came->has_value()) << "a new step waits a heartbeat";
  world.run(milliseconds(20));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen);
  EXPECT_EQ((*came)->version, 2u);
  EXPECT_FALSE((*came)->may_yet_be);
  expect_all_at(2);
  EXPECT_TRUE(view(1).list.find(id_of(2))->leaving);
  EXPECT_EQ(nodes[2]->moved, std::vector<uint64_t>{2});
}

TEST_F(ClusterChainDriver, AMemberAloneDecidesForItself) {
  found(1);
  start();
  const auto came = change(0, notice_of(5));
  world.run(heartbeat * 2);
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen);
  EXPECT_TRUE(sent.empty());
}

TEST_F(ClusterChainDriver, ChangesFromEveryMemberAreEachMadeOnce) {
  found(3);
  start();
  std::vector<std::shared_ptr<std::optional<ChangeCame>>> all;
  for (size_t place = 0; place < 3; ++place) {
    all.push_back(change(place, notice_of(static_cast<int64_t>(place) + 1)));
    all.push_back(change(place, notice_of(static_cast<int64_t>(place) + 11)));
  }
  world.run(plenty);
  std::set<uint64_t> versions;
  for (const auto& came : all) {
    ASSERT_TRUE(came->has_value());
    EXPECT_EQ((*came)->how, How::chosen);
    versions.insert((*came)->version);
  }
  EXPECT_EQ(versions, (std::set<uint64_t>{2, 3, 4, 5, 6, 7}));
  expect_all_at(7);
}

TEST_F(ClusterChainDriver, AChangeNoLongerCalledForIsNotMade) {
  found(3);
  start();
  const ChainDriver::Wanted leave = [](const ChainView& now) -> std::optional<StampedChange> {
    if (now.list.find(id_of(2))->leaving) return std::nullopt;
    return StampedChange{.stamp = {}, .change = LeavingChange{id_of(2)}};
  };
  // The stamps differ, so the two are two records.
  const auto one = change_if(0, leave);
  const auto other = change_if(1, [leave](const ChainView& now) {
    auto wanted = leave(now);
    if (wanted) wanted->stamp.value = 9;
    return wanted;
  });
  world.run(plenty);
  ASSERT_TRUE(one->has_value() && other->has_value());
  EXPECT_NE((*one)->how, (*other)->how);
  const ChangeCame& lost = (*one)->how == How::chosen ? **other : **one;
  EXPECT_EQ(lost.how, How::not_called_for);
  EXPECT_FALSE(lost.may_yet_be);
  expect_all_at(2);
}

TEST_F(ClusterChainDriver, WithoutADecidingHalfItSaysWhoIsSilent) {
  found(3);
  down = {1, 2};
  start();
  const auto came = change(0, notice_of(5), milliseconds(1000));
  world.run(milliseconds(999));
  EXPECT_FALSE(came->has_value());
  world.run(milliseconds(2));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::no_majority);
  EXPECT_EQ((*came)->silent, (std::vector<NodeId>{id_of(2), id_of(3)}));
  EXPECT_FALSE((*came)->may_yet_be) << "nothing was sent to be accepted";
}

TEST_F(ClusterChainDriver, MembersThatAnswerButMayNotVoteAreNoDecidingHalf) {
  found(3);
  lose_disk(1);
  lose_disk(2);
  start();
  const auto came = change(0, notice_of(5), milliseconds(1000));
  world.run(milliseconds(1001));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::no_majority);
  EXPECT_EQ((*came)->silent, (std::vector<NodeId>{id_of(2), id_of(3)}));
  EXPECT_FALSE((*came)->may_yet_be);
}

// They acknowledged the version while they could vote, so the step itself is what they refuse.
TEST_F(ClusterChainDriver, MembersThatMayVoteNoLongerRefuseTheStepAndAreNoDecidingHalf) {
  found(3);
  start();
  world.run(heartbeat + heartbeat / 4);
  nodes[1]->member->set_may_vote(false);
  nodes[2]->member->set_may_vote(false);
  const auto came = change(0, notice_of(5), heartbeat / 4);
  world.run(heartbeat / 4 + milliseconds(1));
  ASSERT_TRUE(came->has_value());
  EXPECT_GT(sent[net::message::chain_step], 0);
  EXPECT_EQ((*came)->how, How::no_majority);
  EXPECT_EQ((*came)->silent, (std::vector<NodeId>{id_of(2), id_of(3)}));
  EXPECT_FALSE((*came)->may_yet_be);
}

TEST_F(ClusterChainDriver, AMemberThatMayVoteAgainIsNoLongerNamedAsSilent) {
  found(5);
  for (size_t place = 1; place < 5; ++place) nodes[place]->member->set_may_vote(false);
  start();
  world.run(heartbeat * 2);
  nodes[1]->member->set_may_vote(true);
  world.run(heartbeat * 2);
  const auto came = change(0, notice_of(5), heartbeat * 2);
  world.run(heartbeat * 2 + milliseconds(1));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::no_majority) << "two of five";
  EXPECT_EQ((*came)->silent, (std::vector<NodeId>{id_of(3), id_of(4), id_of(5)}));
}

TEST_F(ClusterChainDriver, TimeThatRanOutWithMembersAnsweringIsNotNoMajority) {
  found(3);
  start();
  const auto came = change(0, notice_of(5), heartbeat / 2);
  world.run(heartbeat);
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::timed_out);
  EXPECT_TRUE((*came)->silent.empty());
  world.run(plenty);
  expect_all_at(1);
}

TEST_F(ClusterChainDriver, AStepItsProposerLeftIsFinishedByTheOthers) {
  found(3);
  start();
  cut = {{0, 2}, {2, 0}};
  const auto came = change(0, notice_of(5), heartbeat + milliseconds(4));
  accepted_unheard();
  world.run(milliseconds(1));
  ASSERT_TRUE(came->has_value());
  EXPECT_NE((*came)->how, How::chosen);
  EXPECT_TRUE((*came)->may_yet_be);
  world.run(heartbeat * 6);
  EXPECT_EQ(view(1).version, 2u);
  EXPECT_EQ(view(2).version, 2u);
  EXPECT_EQ(view(1).list.settings.notice, milliseconds(5));
  down.clear();
  cut.clear();
  world.run(heartbeat * 3);
  expect_all_at(2);
}

TEST_F(ClusterChainDriver, AChangeFinishedByAnotherIsKnownForItsOwn) {
  found(3);
  start();
  cut = {{0, 2}, {2, 0}};
  const auto came = change(0, notice_of(5));
  accepted_unheard();
  world.run(heartbeat * 6);
  ASSERT_EQ(view(1).version, 2u) << "the others finished it";
  EXPECT_FALSE(came->has_value());
  down.clear();
  cut.clear();
  world.run(heartbeat * 5);
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen);
  EXPECT_EQ((*came)->version, 2u);
  world.run(plenty);
  expect_all_at(2);
}

TEST_F(ClusterChainDriver, AMemberBehindIsBroughtUpByBeingAsked) {
  found(3);
  down = {2};
  start();
  change(0, notice_of(5));
  world.run(heartbeat * 3);
  change(0, notice_of(6));
  world.run(heartbeat * 3);
  ASSERT_EQ(view(0).version, 3u);
  ASSERT_EQ(view(2).version, 1u);
  // Past the end of the question node 3 asked at the last heartbeat, which nobody answered.
  world.run(milliseconds(55));
  // Node 3 is needed now, and its own next question is most of a heartbeat away: it learns by asking back.
  down = {1};
  const auto came = change(0, notice_of(7));
  world.run(milliseconds(40));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen);
  EXPECT_EQ(view(2).version, 4u);
}

TEST_F(ClusterChainDriver, MembersGoBeforeSpaces) {
  found(1);
  start();
  const auto spaces = change(0, SpaceSettingsChange{.system = "dagda", .entries = {}});
  const auto leaving = change(0, LeavingChange{id_of(1)});
  world.run(plenty);
  ASSERT_TRUE(spaces->has_value() && leaving->has_value());
  EXPECT_EQ((*leaving)->version, 2u);
  EXPECT_EQ((*spaces)->version, 3u);
}

TEST_F(ClusterChainDriver, ANodeThatIsNoMemberMayNotPropose) {
  found(2, 1);
  start();
  const auto came = change(2, notice_of(5));
  world.run(milliseconds(1));
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::may_not_propose);
}

TEST_F(ClusterChainDriver, AChangeThatWouldNotReadBackIsRefusedAndTheNextGoesOn) {
  found(1);
  start();
  HoldChange hold;
  hold.reason = std::string(65537, 'r');
  const auto bad = change(0, hold);
  const auto good = change(0, notice_of(5));
  world.run(heartbeat * 3);
  ASSERT_TRUE(bad->has_value() && good->has_value());
  EXPECT_EQ((*bad)->how, How::not_a_change);
  EXPECT_EQ((*good)->how, How::chosen);
  EXPECT_EQ((*good)->version, 2u);
}

TEST_F(ClusterChainDriver, ASettingThatWouldLetALeaseOutlastTheGuardIsRefusedAndTheNextGoesOn) {
  found(1);
  start();
  const auto too_long = change(0, SettingChange{SettingName::fence, 100});
  const auto guard = change(0, SettingChange{SettingName::guard, 300});
  world.run(heartbeat * 3);
  ASSERT_TRUE(too_long->has_value() && guard->has_value());
  EXPECT_EQ((*too_long)->how, How::breaks_the_fence);
  EXPECT_EQ((*too_long)->version, 1u);
  EXPECT_FALSE((*too_long)->may_yet_be);
  EXPECT_EQ((*guard)->how, How::chosen);
  const auto dead = change(0, SettingChange{SettingName::dead_after, 1000});
  world.run(heartbeat * 3);
  const auto fits = change(0, SettingChange{SettingName::fence, 100});
  world.run(heartbeat * 3);
  ASSERT_TRUE(dead->has_value() && fits->has_value());
  EXPECT_EQ((*fits)->how, How::chosen);
  EXPECT_EQ(view(0).list.settings.fence, milliseconds(100));
  // The other side of the rule: what stands is judged with it.
  const auto shorter = change(0, SettingChange{SettingName::guard, 100});
  world.run(heartbeat * 3);
  ASSERT_TRUE(shorter->has_value());
  EXPECT_EQ((*shorter)->how, How::breaks_the_fence);
}

// A fence time of nought "holds" only because there is no lease: once a cluster has a fence, a setting
// that takes it to nought is refused (audit B8). Before it has one, nought stands, as here at founding.
TEST_F(ClusterChainDriver, ASettingThatWouldTakeTheFenceAwayIsRefused) {
  found(1);
  start();
  for (const auto& each : {SettingChange{SettingName::dead_after, 1000}, SettingChange{SettingName::guard, 300}, SettingChange{SettingName::fence, 100}}) {
    const auto came = change(0, each);
    world.run(heartbeat * 3);
    ASSERT_TRUE(came->has_value());
    ASSERT_EQ((*came)->how, How::chosen);
  }
  ASSERT_EQ(view(0).list.settings.fence, milliseconds(100));
  const auto none = change(0, SettingChange{SettingName::fence, 0});
  world.run(heartbeat * 3);
  ASSERT_TRUE(none->has_value());
  EXPECT_EQ((*none)->how, How::breaks_the_fence);
  EXPECT_FALSE((*none)->may_yet_be);
  EXPECT_GT(view(0).list.settings.fence.count(), 0);
}

// Else a list founded with such figures could never be mended a setting at a time.
TEST_F(ClusterChainDriver, AListWhoseFenceDoesNotHoldMayBeMendedASettingAtATime) {
  fence = heartbeat;
  found(1);
  ASSERT_FALSE(view(0).list.settings.fence_holds());
  start();
  const auto guard = change(0, SettingChange{SettingName::guard, 300});
  world.run(heartbeat * 3);
  const auto dead = change(0, SettingChange{SettingName::dead_after, 1000});
  world.run(heartbeat * 3);
  ASSERT_TRUE(guard->has_value() && dead->has_value());
  EXPECT_EQ((*guard)->how, How::chosen);
  EXPECT_EQ((*dead)->how, How::chosen);
  EXPECT_TRUE(view(0).list.settings.fence_holds());
}

TEST_F(ClusterChainDriver, ANodeThatHoldsNothingFetchesTheChainPartAfterPart) {
  found(1, 1);
  start();
  HoldChange hold;
  hold.spaces.assign(6, std::string(60000, 's'));
  for (int each = 0; each < 5; ++each) {
    // Changes alike in every byte would be one record, and one version.
    hold.reason = std::to_string(each);
    change(0, hold);
  }
  world.run(plenty);
  ASSERT_EQ(view(0).version, 6u);
  std::optional<Learnt> came;
  bool told = false;
  const int before = sent[net::message::chain_question];
  nodes[1]->driver->fetch(id_of(1), founding, world.io.get_executor(), [&](std::optional<Learnt> each) {
    told = true;
    came = each;
  });
  world.run(heartbeat);
  ASSERT_TRUE(told);
  EXPECT_EQ(came, Learnt::learnt);
  EXPECT_GT(sent[net::message::chain_question] - before, 1) << "more than one part";
  expect_all_at(6);
}

TEST_F(ClusterChainDriver, AFetchFromASilentNodeOrOfAnotherFoundingLearnsNothing) {
  found(1, 1);
  start();
  std::vector<std::optional<Learnt>> came;
  const auto note = [&came](std::optional<Learnt> each) { came.push_back(each); };
  RecordHash other = founding;
  other.bytes.front() ^= 1;
  nodes[1]->driver->fetch(id_of(1), other, world.io.get_executor(), note);
  world.run(heartbeat);
  down = {0};
  nodes[1]->driver->fetch(id_of(1), founding, world.io.get_executor(), note);
  world.run(heartbeat);
  EXPECT_EQ(came, (std::vector<std::optional<Learnt>>{Learnt::other_founding, std::nullopt}));
  EXPECT_EQ(view(1).version, 0u);
}

TEST_F(ClusterChainDriver, AMemberWhoseChainDiffersIsNamed) {
  found(3);
  // Node 3 took another record 2 than the others did: a fault, from a disk put back or worse.
  const auto record = [this](int64_t value) {
    return std::vector<Bytes>{link_record({.version = 2, .previous = founding}, encode_change({.stamp = {}, .change = notice_of(value)}))};
  };
  for (const size_t place : {0, 1}) ASSERT_EQ(nodes[place]->member->learn(record(1), founding), Learnt::learnt);
  ASSERT_EQ(nodes[2]->member->learn(record(2), founding), Learnt::learnt);
  for (size_t place = 0; place < 3; ++place) drive(place);
  start();
  const auto came = change(0, notice_of(5));
  world.run(heartbeat * 4);
  EXPECT_EQ(nodes[0]->differs, std::set<NodeId>{id_of(3)});
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen) << "one damaged member does not stop the rest";
}

TEST_F(ClusterChainDriver, ANodeThatHoldsNothingRestsUntilItsFirstRecord) {
  found(0, 1);
  start();
  world.settle();
  EXPECT_TRUE(world.events.empty()) << "nobody to ask, and no heartbeat set";
  FoundedChange change = founding_of(1);
  nodes[0]->driver->found(link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change})), world.io.get_executor(),
                          [](std::optional<Learnt> came) { EXPECT_EQ(came, Learnt::learnt); });
  world.settle();
  EXPECT_FALSE(world.events.empty()) << "its first record begins its heartbeat";
}

TEST_F(ClusterChainDriver, ANodeThatHoldsNothingHoldsTheRecordItFoundsWith) {
  found(0, 1);
  start();
  const auto record = [](int64_t notice) {
    FoundedChange change = founding_of(1);
    change.settings.notice = milliseconds(notice);
    return link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
  };
  std::vector<std::optional<Learnt>> came;
  for (const int64_t notice : {1, 2}) {
    nodes[0]->driver->found(record(notice), world.io.get_executor(), [&came](std::optional<Learnt> each) { came.push_back(each); });
  }
  world.run(milliseconds(1));
  EXPECT_EQ(came, (std::vector<std::optional<Learnt>>{Learnt::learnt, Learnt::other_founding})) << "it founds once";
  EXPECT_EQ(view(0).founding, hash_record(record(1)));
  EXPECT_EQ(nodes[0]->moved, std::vector<uint64_t>{1});
  const auto changed = change(0, notice_of(5));
  world.run(heartbeat * 3);
  ASSERT_TRUE(changed->has_value());
  EXPECT_EQ((*changed)->how, How::chosen) << "and decides alone";
}

TEST_F(ClusterChainDriver, ItTellsWhichNodesHoldAFounding) {
  found(2, 2);
  down = {1};
  std::optional<std::map<NodeId, RecordHash>> came;
  const auto note = [&came](std::map<NodeId, RecordHash> each) { came = std::move(each); };
  nodes[2]->driver->foundings({id_of(1), id_of(2), id_of(4)}, world.io.get_executor(), note);
  world.run(milliseconds(49));
  EXPECT_FALSE(came.has_value()) << "one has not answered, and has a round to";
  world.run(milliseconds(2));
  EXPECT_EQ(came, (std::map<NodeId, RecordHash>{{id_of(1), founding}}));
  EXPECT_EQ(view(2).version, 0u) << "asking learns nothing";
  came.reset();
  nodes[2]->driver->foundings({}, world.io.get_executor(), note);
  world.settle();
  EXPECT_EQ(came, (std::map<NodeId, RecordHash>{}));
}

// Node 3 is away, so node 1 needs node 2's every answer. The one asked for at 200 is lost.
TEST_F(ClusterChainDriver, OneLostAnswerDoesNotCostTheLease) {
  fence = heartbeat * 4;
  round = milliseconds(5000);
  found(3);
  down = {2};
  start();
  world.run(heartbeat + heartbeat / 2);
  ASSERT_TRUE(leased(0));
  EXPECT_EQ(waits[net::message::chain_question], fence / 2);
  lost_answers = {{net::message::chain_question, 1}};
  world.run(heartbeat);
  lost_answers.clear();
  for (int more = 0; more < 1000; ++more) {
    ASSERT_TRUE(leased(0)) << more;
    world.run(milliseconds(1));
  }
}

TEST_F(ClusterChainDriver, ACutOffMembersLeaseEndsWithinTheFenceAndTheOthersKeepTheirs) {
  fence = heartbeat * 4;
  found(3);
  start();
  world.run(heartbeat * 2 + heartbeat / 2);
  ASSERT_TRUE(leased(0));
  EXPECT_EQ(waits[net::message::chain_question], round);
  down = {0};
  const auto came = change(1, RetiredChange{.node = id_of(1)});
  for (milliseconds passed{0}; passed < fence * 3; passed += milliseconds(1)) {
    ASSERT_TRUE(leased(1) && leased(2)) << passed.count();
    if (passed > fence) {
      ASSERT_FALSE(leased(0)) << passed.count();
    }
    world.run(milliseconds(1));
  }
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ((*came)->how, How::chosen);
  EXPECT_EQ(view(0).version, 1u) << "it has not learnt that it is retired, and needs not to";
}

TEST_F(ClusterChainDriver, TheLeaseIsToldOnceWhenGainedAndOnceWhenLost) {
  fence = heartbeat * 4;
  found(3);
  start();
  EXPECT_TRUE(nodes[0]->leases.empty());
  world.run(heartbeat * 10);
  EXPECT_EQ(nodes[0]->leases, std::vector<bool>{true});
  down = {0};
  world.run(fence + heartbeat * 2);
  EXPECT_EQ(nodes[0]->leases, (std::vector<bool>{true, false}));
  world.run(heartbeat * 10);
  EXPECT_EQ(nodes[0]->leases, (std::vector<bool>{true, false}));
  down.clear();
  world.run(heartbeat * 3);
  EXPECT_EQ(nodes[0]->leases, (std::vector<bool>{true, false, true}));
}

TEST_F(ClusterChainDriver, ARetiredMemberIsToldOfItsLeasesEndWithTheRecord) {
  fence = heartbeat * 400;
  found(3);
  start();
  world.run(heartbeat * 2);
  ASSERT_EQ(nodes[0]->leases, std::vector<bool>{true});
  const auto came = change(1, RetiredChange{.node = id_of(1)});
  world.run(heartbeat * 3);
  ASSERT_TRUE(came->has_value());
  ASSERT_EQ(view(0).version, 2u);
  EXPECT_EQ(nodes[0]->leases, (std::vector<bool>{true, false}));
}

TEST_F(ClusterChainDriver, AQuestionWaitsAHeartbeatAtLeastAndAStepItsWholeRound) {
  fence = heartbeat;
  round = milliseconds(5000);
  found(3);
  start();
  const auto came = change(0, LeavingChange{id_of(2)});
  world.run(heartbeat * 2);
  ASSERT_TRUE(came->has_value());
  EXPECT_EQ(waits[net::message::chain_question], heartbeat);
  EXPECT_EQ(waits[net::message::chain_step], round);
}

TEST_F(ClusterChainDriver, WhatItCannotReadIsNotAnswered) {
  found(1);
  int told = 0;
  const auto none = [&told](std::optional<Bytes> answer) {
    ++told;
    EXPECT_FALSE(answer.has_value());
  };
  nodes[0]->driver->serve(id_of(2), net::message::chain_question, {1, 2, 3}, none);
  nodes[0]->driver->serve(id_of(2), net::message::chain_step, {}, none);
  nodes[0]->driver->serve(id_of(2), net::message::error, {}, none);
  world.settle();
  EXPECT_EQ(told, 3);
}

TEST_F(ClusterChainDriver, StoppedItEndsWhatIsInHandAndAnswersNothingMore) {
  found(3);
  start();
  const auto came = change(0, notice_of(5));
  world.run(heartbeat / 2);
  nodes[0]->driver->stop();
  nodes[0]->driver->stop();
  const auto after = change(0, notice_of(6));
  bool told = false;
  nodes[0]->driver->serve(id_of(2), net::message::chain_question, encode_question({}), [&told](std::optional<Bytes> answer) {
    told = true;
    EXPECT_FALSE(answer.has_value());
  });
  bool fetched = false;
  nodes[0]->driver->fetch(id_of(2), founding, world.io.get_executor(), [&fetched](std::optional<Learnt> learnt) {
    fetched = true;
    EXPECT_FALSE(learnt.has_value());
  });
  int ended = 0;
  nodes[0]->driver->found({}, world.io.get_executor(), [&ended](std::optional<Learnt> learnt) {
    ++ended;
    EXPECT_FALSE(learnt.has_value());
  });
  nodes[0]->driver->foundings({id_of(2)}, world.io.get_executor(), [&ended](const std::map<NodeId, RecordHash>& heard) {
    ++ended;
    EXPECT_TRUE(heard.empty());
  });
  world.settle();
  EXPECT_EQ(ended, 2);
  ASSERT_TRUE(came->has_value() && after->has_value());
  EXPECT_EQ((*came)->how, How::stopped);
  EXPECT_EQ((*after)->how, How::stopped);
  EXPECT_TRUE(told && fetched);
  // Nothing uses the member again, whatever was booked or on its way.
  nodes[0]->driver.reset();
  nodes[0]->member.reset();
  down = {0};
  world.run(plenty);
}

}  // namespace
}  // namespace dannan::cluster
