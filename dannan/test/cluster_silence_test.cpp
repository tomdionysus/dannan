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
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/silence.h"
#include "dannan/net/codec.h"
#include "dannan/test/fixtures/sim/disk.h"

// Members no longer heard, from the design's 4.5.
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using Said = SilenceAnswer::Said;

constexpr milliseconds heartbeat{100};
constexpr milliseconds crossing{1};
constexpr milliseconds dead_after{1000};
constexpr milliseconds notice{3000};
// Past `dead_after` by a few looks and one decision.
constexpr milliseconds noticed{1500};
// The cluster's clock where this one's reads nothing.
constexpr uint64_t epoch_ms = 1'000'000;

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

class ClusterSilence : public testing::Test {
 protected:
  struct Seat {
    Seat(ClusterSilence& of, uint8_t last) : self(id_of(last)) {
      EXPECT_TRUE(disk.make_directories("/state").ok());
      EXPECT_TRUE(disk.sync_directory("/").ok());
      log = std::make_unique<ChainLog>(disk, "/state/chain");
      EXPECT_TRUE(log->open(of.marks[last]).ok());
      member = std::make_unique<ChainMember>(*log, of.time, self, 1, id_of(static_cast<uint8_t>(100 + last)), true);
      driver = std::make_unique<ChainDriver>(ChainDriver::Ports{.executor = of.io.get_executor(),
                                                                .self = self,
                                                                .member = member.get(),
                                                                .schedule = of.schedule(last),
                                                                .call = of.caller(last),
                                                                .random = [](uint64_t) { return uint64_t{0}; },
                                                                .moved = {},
                                                                .differs = {},
                                                                .heard = [this](const NodeId& node) { watch->heard(node); },
                                                                .round = milliseconds(50)});
      watch = std::make_unique<SilenceWatch>(SilenceWatch::Ports{.executor = of.io.get_executor(),
                                                                 .self = self,
                                                                 .time = &of.time,
                                                                 .member = member.get(),
                                                                 .driver = driver.get(),
                                                                 .schedule = of.schedule(last),
                                                                 .call = of.caller(last),
                                                                 .stamp = [&of] { return contract::HlcStamp::of(of.cluster_ms(), 0); },
                                                                 .every = heartbeat,
                                                                 .round = milliseconds(50),
                                                                 .within = milliseconds(1000)});
      driver->start();
      watch->start();
    }
    NodeId self;
    test::sim::Random random{1};
    test::sim::Disk disk{random};
    std::unique_ptr<ChainLog> log;
    std::unique_ptr<ChainMember> member;
    std::unique_ptr<ChainDriver> driver;
    std::unique_ptr<SilenceWatch> watch;
  };

  Seat& seat(uint8_t node) {
    auto& held = seats[node];
    if (!held) held = std::make_unique<Seat>(*this, node);
    return *held;
  }
  RecordHash found(const std::vector<uint8_t>& nodes) {
    FoundedChange change;
    change.random.fill(nodes.front());
    change.settings.heartbeat = heartbeat;
    change.settings.dead_after = dead_after;
    change.settings.notice = notice;
    change.settings.automatic_retire = automatic_retire;
    for (const uint8_t each : nodes) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
    const Bytes first = link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
    for (const uint8_t each : nodes) seat(each).driver->found(first, io.get_executor(), [](std::optional<Learnt> came) { EXPECT_EQ(came, Learnt::learnt); });
    run(heartbeat * 3);
    return hash_record(first);
  }

  // What a sleeping node set to happen happens when it wakes.
  contract::Schedule schedule(uint8_t owner) {
    return [this, owner](milliseconds wait, std::function<void()> task) -> contract::Cancel {
      const auto live = std::make_shared<bool>(true);
      events.emplace(time.now() + wait, [this, owner, live, task = std::move(task)] {
        if (!*live) return;
        if (asleep.contains(owner))
          waiting.push_back(task);
        else
          task();
      });
      return [live] { *live = false; };
    };
  }
  void wake(uint8_t node) {
    asleep.erase(node);
    for (auto& task : std::exchange(waiting, {})) task();
  }
  bool apart(uint8_t one, uint8_t other) const {
    return down.contains(one) || down.contains(other) || asleep.contains(one) || asleep.contains(other) || cut.contains(std::minmax(one, other));
  }
  ChainDriver::Call caller(uint8_t from) {
    return [this, from](const NodeId& to, net::MessageType type, Bytes payload, milliseconds deadline,
                        std::function<void(std::optional<Bytes>, std::string)> done) {
      const uint8_t node = to.bytes.back();
      if (type == net::message::chain_silence) asked.emplace_back(from, node);
      if (apart(from, node)) {
        schedule(from)(deadline, [done] { done(std::nullopt, "silent"); });
        return;
      }
      schedule(node)(crosses, [this, from, node, type, payload = std::move(payload), done] {
        auto back = [this, from, done](std::optional<Bytes> answer) { schedule(from)(crosses, [done, answer] { done(answer, "refused"); }); };
        if (type == net::message::chain_silence)
          back(garbled ? std::optional(Bytes{9}) : seat(node).watch->serve(payload));
        else
          seat(node).driver->serve(id_of(from), type, payload, back);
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
  uint64_t cluster_ms() const { return epoch_ms + static_cast<uint64_t>(std::chrono::duration_cast<milliseconds>(time.now().time_since_epoch()).count()); }
  uint64_t version(uint8_t node) { return seat(node).member->view()->version; }
  // As `node` lists `which`.
  const Member* listed(uint8_t node, uint8_t which) {
    views.push_back(seat(node).member->view());
    return views.back()->list.find(id_of(which));
  }
  bool marked(uint8_t node, uint8_t which) {
    const Member* const member = listed(node, which);
    return member != nullptr && member->silent_since.has_value();
  }
  SilenceAnswer told(uint8_t node, const SilenceAsk& ask) {
    const auto answer = seat(node).watch->serve(encode_silence_ask(ask));
    EXPECT_TRUE(answer);
    return answer ? decode_silence_answer(*answer) : SilenceAnswer{};
  }

  boost::asio::io_context io;
  HandTime time;
  std::multimap<contract::TimePoint, std::function<void()>> events;
  std::map<uint8_t, std::unique_ptr<Seat>> seats;
  std::vector<decltype(std::declval<ChainMember&>().view())> views;
  std::vector<std::function<void()>> waiting;
  std::set<uint8_t> down;
  std::map<uint8_t, NodeId> marks;  // what the chain file of a seat made after this is given
  std::set<uint8_t> asleep;
  std::set<std::pair<uint8_t, uint8_t>> cut;
  std::vector<std::pair<uint8_t, uint8_t>> asked;
  milliseconds crosses = crossing;
  bool garbled = false;
  bool automatic_retire = true;
};

// The messages.

TEST_F(ClusterSilence, AQuestionAndEachAnswerAreReadAsWritten) {
  SilenceAsk ask{.founding = {}, .node = id_of(3), .incarnation = 7};
  ask.founding.bytes.fill(5);
  EXPECT_EQ(decode_silence_ask(encode_silence_ask(ask)), ask);
  for (const Said said : {Said::heard, Said::not_heard, Said::cannot_say}) {
    const SilenceAnswer answer{.said = said, .silent = milliseconds(41)};
    EXPECT_EQ(decode_silence_answer(encode_silence_answer(answer)), answer);
  }
}

TEST_F(ClusterSilence, WhatIsCutShortLeftOverOrUnknownIsRefused) {
  const Bytes ask = encode_silence_ask({});
  const Bytes answer = encode_silence_answer({});
  for (size_t length = 0; length < ask.size(); ++length) EXPECT_THROW(decode_silence_ask(std::span(ask).first(length)), net::DecodeError) << length;
  for (size_t length = 0; length < answer.size(); ++length) EXPECT_THROW(decode_silence_answer(std::span(answer).first(length)), net::DecodeError) << length;
  Bytes longer = ask;
  longer.push_back(0);
  EXPECT_THROW(decode_silence_ask(longer), net::DecodeError);
  EXPECT_EQ(seat(1).watch->serve(longer), std::nullopt);
  longer = answer;
  longer.push_back(0);
  EXPECT_THROW(decode_silence_answer(longer), net::DecodeError);
  for (const uint8_t meaning : std::vector<uint8_t>{0, 4}) {
    Bytes other = answer;
    other[0] = meaning;
    EXPECT_THROW(decode_silence_answer(other), net::DecodeError);
  }
  EXPECT_THROW(decode_silence_answer(encode_silence_answer({.said = Said::not_heard, .silent = milliseconds(-1)})), net::DecodeError);
}

// What a member answers.

TEST_F(ClusterSilence, AMemberThatHasNotWatchedForSoLongCannotSay) {
  down = {3};
  const RecordHash founding = found({1, 2, 3});
  const SilenceAsk ask{.founding = founding, .node = id_of(3), .incarnation = 1};
  EXPECT_EQ(told(1, ask).said, Said::cannot_say);
  EXPECT_EQ(told(1, {.founding = founding, .node = id_of(2), .incarnation = 1}).said, Said::heard);
  EXPECT_EQ(told(1, {.founding = founding, .node = id_of(1), .incarnation = 1}).said, Said::heard) << "itself";
  run(noticed);
  const SilenceAnswer later = told(1, ask);
  EXPECT_EQ(later.said, Said::not_heard);
  EXPECT_GE(later.silent, dead_after);
  EXPECT_LE(later.silent, noticed + heartbeat * 3);
}

TEST_F(ClusterSilence, OfASeatItDoesNotListAMemberCannotSay) {
  down = {3};
  const RecordHash founding = found({1, 2, 3});
  run(noticed);
  ASSERT_EQ(told(1, {.founding = founding, .node = id_of(3), .incarnation = 1}).said, Said::not_heard);
  EXPECT_EQ(told(1, {.founding = founding, .node = id_of(3), .incarnation = 2}).said, Said::cannot_say) << "another incarnation";
  EXPECT_EQ(told(1, {.founding = founding, .node = id_of(4), .incarnation = 1}).said, Said::cannot_say) << "no member";
  EXPECT_EQ(told(1, {.founding = {}, .node = id_of(3), .incarnation = 1}).said, Said::cannot_say) << "another founding";
}

// The mark.

TEST_F(ClusterSilence, AmongMembersThatHearEachOtherNobodyIsMarked) {
  found({1, 2, 3});
  run(dead_after * 20);
  EXPECT_EQ(version(1), 1u);
  EXPECT_TRUE(asked.empty());
}

TEST_F(ClusterSilence, AMemberNobodyHearsIsMarkedOnceDeadAfterHasPassed) {
  found({1, 2, 3});
  down = {3};
  const uint64_t last_heard = cluster_ms();
  run(dead_after - heartbeat * 2);
  EXPECT_EQ(version(1), 1u) << "before its time";
  run(noticed - dead_after + heartbeat * 2);
  ASSERT_TRUE(marked(1, 3));
  EXPECT_TRUE(marked(2, 3));
  EXPECT_EQ(version(1), 2u) << "one record, whoever proposed it";
  const uint64_t since = listed(1, 3)->silent_since->unix_ms();
  EXPECT_LE(since, last_heard + 5) << "since when it was silent, not since it was marked";
  EXPECT_GE(since + 2 * static_cast<uint64_t>(heartbeat.count()), last_heard);
  EXPECT_FALSE(std::any_of(asked.begin(), asked.end(), [](const auto& each) { return each.second == 3; })) << "it was asked about itself";
}

// It asks about nobody, and has no vote to give the only other member left, so nobody is marked.
TEST_F(ClusterSilence, AMemberWhoseDiskLostTheChainAsksAboutNobodyAndMarksNobody) {
  marks[1] = id_of(71);
  found({1, 2, 3});
  down = {3};
  asked.clear();
  run(noticed);
  ASSERT_FALSE(seat(1).member->view()->seated);
  EXPECT_FALSE(std::any_of(asked.begin(), asked.end(), [](const auto& each) { return each.first == 1; }));
  EXPECT_FALSE(marked(2, 3));
  EXPECT_EQ(version(2), 1u);
}

TEST_F(ClusterSilence, AMemberAnotherStillHearsIsNotMarked) {
  found({1, 2, 3});
  cut = {{1, 3}};
  run(dead_after * 5);
  EXPECT_FALSE(asked.empty());
  EXPECT_FALSE(marked(2, 3));
  EXPECT_FALSE(marked(2, 1));
}

TEST_F(ClusterSilence, FewerThanADecidingHalfMarkNobody) {
  found({1, 2, 3});
  down = {2, 3};
  run(dead_after * 10);
  EXPECT_EQ(version(1), 1u);
}

TEST_F(ClusterSilence, AnAnswerThatCannotBeReadCountsForNothing) {
  found({1, 2, 3});
  garbled = true;
  down = {3};
  run(dead_after * 3);
  EXPECT_FALSE(asked.empty());
  EXPECT_EQ(version(1), 1u);
  garbled = false;
  run(noticed);
  EXPECT_TRUE(marked(1, 3));
}

TEST_F(ClusterSilence, OfAPairTheFirstMarksAndRetiresTheSecondAlone) {
  found({1, 2});
  down = {2};
  run(noticed);
  EXPECT_TRUE(marked(1, 2));
  run(notice + noticed);
  EXPECT_EQ(listed(1, 2), nullptr);
}

TEST_F(ClusterSilence, OfAPairTheSecondDoesNothingWithoutTheFirst) {
  found({1, 2});
  down = {1};
  run(notice + dead_after * 10);
  EXPECT_EQ(version(2), 1u);
}

// Its own absence is not the others' silence.
TEST_F(ClusterSilence, AFirstMemberThatSleptDoesNotMarkTheSecondWhenItWakes) {
  found({1, 2});
  run(heartbeat / 2);  // nothing under way, to be heard on waking
  asleep = {1};
  run(dead_after * 10);
  ASSERT_EQ(version(2), 1u);
  wake(1);
  run(dead_after * 5);
  EXPECT_EQ(version(1), 1u);
  EXPECT_EQ(version(2), 1u);
}

// Past the driver's round, so the mark would be decided before the second is heard.
TEST_F(ClusterSilence, AFirstMemberThatSleptDoesNotMarkASecondThatIsSlowToAnswer) {
  found({1, 2});
  run(heartbeat / 2);  // nothing under way, to be heard on waking
  asleep = {1};
  run(dead_after * 10);
  ASSERT_EQ(version(2), 1u);
  crosses = milliseconds(80);
  wake(1);
  run(dead_after * 5);
  EXPECT_EQ(version(1), 1u);
  EXPECT_EQ(version(2), 1u);
}

// The return.

TEST_F(ClusterSilence, AMarkedMemberThatComesBackSaysSoItselfAndIsNotRetired) {
  found({1, 2, 3});
  down = {3};
  run(noticed);
  ASSERT_TRUE(marked(1, 3));
  down = {};
  run(noticed);
  ASSERT_NE(listed(1, 3), nullptr);
  EXPECT_FALSE(marked(1, 3));
  EXPECT_FALSE(marked(3, 3));
  EXPECT_EQ(version(1), 3u);
  run(notice * 3);
  EXPECT_EQ(version(1), 3u) << "nothing is left over of the mark";
}

// The retiring.

TEST_F(ClusterSilence, AMarkedMemberIsRetiredOnceTheNoticeTimeHasRun) {
  found({1, 2, 3});
  down = {3};
  run(noticed);
  ASSERT_TRUE(marked(1, 3));
  run(notice - noticed);
  EXPECT_TRUE(marked(1, 3)) << "hosts were not given their time";
  run(noticed * 2);
  EXPECT_EQ(listed(1, 3), nullptr);
  EXPECT_EQ(listed(2, 3), nullptr);
  EXPECT_EQ(version(1), 3u);
  run(notice * 3);
  EXPECT_EQ(version(1), 3u) << "the two that are left hear each other";
}

TEST_F(ClusterSilence, WithAutomaticRetireOffAMemberIsMarkedAndKept) {
  automatic_retire = false;
  found({1, 2, 3});
  down = {3};
  run(notice * 10);
  EXPECT_TRUE(marked(1, 3));
  EXPECT_EQ(version(1), 2u);
}

TEST_F(ClusterSilence, AMemberHeardSinceTheMarkIsRetiredTheNoticeTimeAfterThat) {
  found({1, 2, 3});
  down = {3};
  run(notice);
  ASSERT_TRUE(marked(1, 3));
  seat(1).watch->heard(id_of(3));
  seat(2).watch->heard(id_of(3));
  run(notice - heartbeat);
  EXPECT_TRUE(marked(1, 3)) << "the notice time ran on from the mark";
  run(noticed);
  EXPECT_EQ(listed(1, 3), nullptr);
}

TEST_F(ClusterSilence, AMarkedMemberAnotherHasJustHeardIsNotRetired) {
  found({1, 2, 3});
  down = {3};
  run(noticed);
  ASSERT_TRUE(marked(1, 3));
  for (int round = 0; round < 20; ++round) {
    seat(2).watch->heard(id_of(3));
    run(dead_after / 2);
  }
  EXPECT_TRUE(marked(1, 3));
}

// A new incarnation of a seat is watched from its own beginning.
TEST_F(ClusterSilence, ANewIncarnationIsNotJudgedByTheOldOnesSilence) {
  const RecordHash founding = found({1, 2, 3});
  down = {3};
  run(dead_after - heartbeat * 3);
  change(1, IncarnationChange{.node = id_of(3), .system = {}, .incarnation = 2, .cause = "its disk was lost"});
  run(heartbeat);
  EXPECT_FALSE(marked(1, 3));
  EXPECT_EQ(told(1, {.founding = founding, .node = id_of(3), .incarnation = 2}).said, Said::cannot_say);
  run(noticed);
  EXPECT_TRUE(marked(1, 3));
}

TEST_F(ClusterSilence, AfterAStopNothingIsAskedAnsweredOrProposed) {
  const RecordHash founding = found({1, 2, 3});
  seat(1).watch->stop();
  seat(2).watch->stop();
  down = {3};
  run(notice * 3);
  // The third's own watch still runs, and asks the two it no longer hears.
  EXPECT_TRUE(std::all_of(asked.begin(), asked.end(), [](const auto& each) { return each.first == 3; }));
  EXPECT_EQ(version(1), 1u);
  EXPECT_EQ(seat(1).watch->serve(encode_silence_ask({.founding = founding, .node = id_of(3), .incarnation = 1})), std::nullopt);
}

}  // namespace
}  // namespace dannan::cluster
