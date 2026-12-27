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
#include <string>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/join.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/durable_file.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"
#include "dannan/test/fixtures/sim/disk.h"

// A new node's joining, from the design's 4.4.
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using Said = JoinAnswer::Said;

constexpr milliseconds heartbeat{100};
constexpr milliseconds crossing{1};
constexpr milliseconds within{1000};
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

Bytes founded_by(std::vector<uint8_t> nodes) {
  FoundedChange change;
  change.random.fill(nodes.front());
  change.settings.heartbeat = heartbeat;
  for (const uint8_t each : nodes) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
  return link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
}

JoinAsk ask_of(uint8_t node, const RecordHash& founding, uint64_t incarnation = 1) {
  JoinAsk ask;
  ask.founding = founding;
  ask.joined = {.node = id_of(node), .incarnation = incarnation, .systems = {}, .former_of = {}};
  ask.within = within;
  return ask;
}

class ClusterJoin : public testing::Test {
 protected:
  struct Seat {
    Seat(ClusterJoin& of, uint8_t last) : self(id_of(last)) {
      EXPECT_TRUE(disk.make_directories("/state").ok());
      EXPECT_TRUE(disk.sync_directory("/").ok());
      boot(of, last);
    }
    // As its process starts, from what its disk holds.
    void boot(ClusterJoin& of, uint8_t last) {
      desk.reset();
      driver.reset();
      member.reset();
      log = std::make_unique<ChainLog>(disk, "/state/chain");
      EXPECT_TRUE(log->open().ok());
      member = std::make_unique<ChainMember>(*log, of.time, self, 1, id_of(static_cast<uint8_t>(100 + last)), true);
      driver = std::make_unique<ChainDriver>(ChainDriver::Ports{.executor = of.io.get_executor(),
                                                                .self = self,
                                                                .member = member.get(),
                                                                .schedule = of.schedule(),
                                                                .call = of.caller(last),
                                                                .random = [](uint64_t) { return uint64_t{0}; },
                                                                .moved = {},
                                                                .differs = {},
                                                                .round = milliseconds(50)});
      desk = std::make_unique<JoinDesk>(JoinDesk::Ports{
          .executor = of.io.get_executor(), .self = self, .member = member.get(), .driver = driver.get(), .stamp = [] { return contract::HlcStamp{77}; }});
      driver->start();
    }
    NodeId self;
    test::sim::Random random{1};
    test::sim::Disk disk{random};
    std::unique_ptr<ChainLog> log;
    std::unique_ptr<ChainMember> member;
    std::unique_ptr<ChainDriver> driver;
    std::unique_ptr<JoinDesk> desk;
  };

  Seat& seat(uint8_t node) {
    auto& held = seats[node];
    if (!held) held = std::make_unique<Seat>(*this, node);
    return *held;
  }
  RecordHash found(const std::vector<uint8_t>& nodes) {
    const std::vector<Bytes> first{founded_by(nodes)};
    for (const uint8_t each : nodes) {
      Seat& of = seat(each);
      of.driver->found(first[0], io.get_executor(), [](std::optional<Learnt> came) { EXPECT_EQ(came, Learnt::learnt); });
    }
    settle();
    return hash_record(first[0]);
  }
  // Node 9 begins to join.
  Joiner& begin() {
    Seat& of = seat(9);
    joiner.reset();
    joiner = std::make_unique<Joiner>(Joiner::Ports{.executor = io.get_executor(),
                                                    .schedule = schedule(),
                                                    .member = of.member.get(),
                                                    .driver = of.driver.get(),
                                                    .files = &of.disk,
                                                    .file = "/state/joining",
                                                    .call = caller(9),
                                                    .self = [] { return FoundedChange::First{.node = id_of(9), .incarnation = 1, .systems = {}}; },
                                                    .peers = [this] { return peers; },
                                                    .older = [this] { return older; },
                                                    .held_up = [this](const std::string& why) { said.push_back(why); },
                                                    .every = heartbeat,
                                                    .within = within});
    joiner->start();
    return *joiner;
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
      if (type == net::message::chain_join) {
        asked.push_back(node);
        kept_when_asked = storage::read_whole(seat(9).disk, "/state/joining").ok();
      }
      ++sent;
      if (down.contains(node) || down.contains(from)) {
        schedule()(deadline, [done] { done(std::nullopt, "silent"); });
        return;
      }
      schedule()(crossing, [this, from, node, type, payload = std::move(payload), done] {
        auto back = [this, done](std::optional<Bytes> answer) { schedule()(crossing, [done, answer] { done(answer, "refused"); }); };
        if (type == net::message::chain_join)
          seat(node).desk->serve(id_of(from), payload, back);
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
  // What the desk of `node` answers `from`; none for a message it does not read.
  std::optional<JoinAnswer> served(uint8_t node, uint8_t from, const Bytes& payload) {
    std::vector<std::optional<Bytes>> came;
    seat(node).desk->serve(id_of(from), payload, [&came](std::optional<Bytes> answer) { came.push_back(std::move(answer)); });
    run(plenty);
    EXPECT_EQ(came.size(), 1u);
    if (came.empty() || !came[0]) return std::nullopt;
    return decode_join_answer(*came[0]);
  }
  void change(uint8_t node, ListChange wanted) {
    bool chosen = false;
    seat(node).driver->change([wanted](const ChainView&) { return StampedChange{.stamp = {}, .change = wanted}; }, plenty, io.get_executor(),
                              [&chosen](const ChangeCame& came) { chosen = came.how == ChangeCame::How::chosen; });
    run(plenty);
    EXPECT_TRUE(chosen);
  }
  uint64_t version(uint8_t node) { return seat(node).member->view()->version; }
  bool shows(uint8_t node, uint8_t which) { return seat(node).member->view()->list.find(id_of(which)) != nullptr; }

  boost::asio::io_context io;
  HandTime time;
  std::multimap<contract::TimePoint, std::function<void()>> events;
  std::map<uint8_t, std::unique_ptr<Seat>> seats;
  std::unique_ptr<Joiner> joiner;
  std::vector<NodeId> peers{id_of(1)};
  bool older = false;
  std::vector<std::string> said;
  std::vector<uint8_t> asked;
  bool kept_when_asked = false;
  std::set<uint8_t> down;
  int sent = 0;
};

// The messages.

TEST_F(ClusterJoin, AnAskAndEachAnswerAreReadAsWritten) {
  JoinAsk ask = ask_of(9, hash_record(founded_by({1})), 5);
  SystemFields dagda;
  dagda.system = "dagda";
  dagda.holds_heads = true;
  dagda.stores_objects = true;
  dagda.capacity = 7;
  ask.joined.systems = {dagda};
  EXPECT_EQ(decode_join_ask(encode_join_ask(ask)), ask);
  const std::vector<JoinAnswer> answers{{.said = Said::member, .version = 8, .refusal = {}},
                                        {.said = Said::refused, .version = 0, .refusal = {.reason = Reason::no_majority, .names = "list", .time_left = {}}},
                                        {}};
  for (const JoinAnswer& each : answers) EXPECT_EQ(decode_join_answer(encode_join_answer(each)), each);
}

TEST_F(ClusterJoin, WhatIsCutShortLeftOverOrUnknownIsRefused) {
  const Bytes ask = encode_join_ask(ask_of(9, {}));
  const Bytes answer = encode_join_answer({});
  for (size_t length = 0; length < ask.size(); ++length) EXPECT_THROW(decode_join_ask(std::span(ask).first(length)), net::DecodeError) << length;
  for (size_t length = 0; length < answer.size(); ++length) EXPECT_THROW(decode_join_answer(std::span(answer).first(length)), net::DecodeError) << length;
  Bytes longer = ask;
  longer.push_back(0);
  EXPECT_THROW(decode_join_ask(longer), net::DecodeError);
  longer = answer;
  longer.push_back(0);
  EXPECT_THROW(decode_join_answer(longer), net::DecodeError);
  for (const uint8_t meaning : std::vector<uint8_t>{0, 4}) {
    Bytes other = answer;
    other[0] = meaning;
    EXPECT_THROW(decode_join_answer(other), net::DecodeError);
  }
  Bytes reason = answer;
  reason[9] = static_cast<uint8_t>(last_reason) + 1;
  EXPECT_THROW(decode_join_answer(reason), net::DecodeError);

  net::Writer other;
  other.u32(contract_version);
  other.fixed(RecordHash{}.bytes);
  other.bytes(encode_change({.stamp = {}, .change = LeavingChange{id_of(9)}}));
  other.i64(1);
  EXPECT_THROW(decode_join_ask(other.take()), net::DecodeError);
}

// A member's part.

TEST_F(ClusterJoin, AMemberHasANewNodeDecidedOnceHoweverOftenItAsks) {
  const RecordHash founding = found({1, 2, 3});
  const Bytes ask = encode_join_ask(ask_of(9, founding));
  const auto first = served(1, 9, ask);
  ASSERT_TRUE(first);
  EXPECT_EQ(first->said, Said::member);
  EXPECT_EQ(first->version, 2u);
  const Member* seated = seat(1).member->view()->list.find(id_of(9));
  ASSERT_NE(seated, nullptr);
  EXPECT_EQ(seated->incarnation, 1u);
  const auto again = served(2, 9, ask);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->said, Said::member);
  EXPECT_EQ(version(1), 2u);
}

TEST_F(ClusterJoin, AMemberRefusesByNameWhatItCannotMake) {
  const RecordHash founding = found({1});
  const auto reason = [&](uint8_t node, const JoinAsk& ask) {
    const auto answer = served(node, 9, encode_join_ask(ask));
    EXPECT_TRUE(answer);
    EXPECT_EQ(answer->said, Said::refused);
    return answer->refusal;
  };
  EXPECT_EQ(reason(2, ask_of(9, founding)).reason, Reason::not_founded);
  const Refusal other = reason(1, ask_of(9, hash_record(founded_by({2}))));
  EXPECT_EQ(other.reason, Reason::other_founding);
  EXPECT_EQ(other.names, identity::hex(founding));
  JoinAsk later = ask_of(9, founding);
  later.contract = contract_version + 1;
  EXPECT_EQ(reason(1, later).reason, Reason::version_refused);
  EXPECT_EQ(version(1), 1u);
}

TEST_F(ClusterJoin, AMemberAsksForNoNodeButTheOneThatAsks) {
  const RecordHash founding = found({1});
  EXPECT_FALSE(served(1, 8, encode_join_ask(ask_of(9, founding))));
  EXPECT_FALSE(served(1, 9, {1, 2, 3}));
  EXPECT_EQ(version(1), 1u);
}

TEST_F(ClusterJoin, ARetiredNodeComesBackOnlyUnderAHigherIncarnation) {
  const RecordHash founding = found({1});
  ASSERT_EQ(served(1, 9, encode_join_ask(ask_of(9, founding, 4)))->said, Said::member);
  EXPECT_EQ(served(1, 9, encode_join_ask(ask_of(9, founding, 5)))->refusal.reason, Reason::not_a_member) << "its seat has another incarnation";
  change(1, RetiredChange{id_of(9)});
  ASSERT_FALSE(shows(1, 9));
  EXPECT_EQ(served(1, 9, encode_join_ask(ask_of(9, founding, 4)))->refusal.reason, Reason::retired);
  EXPECT_EQ(served(1, 9, encode_join_ask(ask_of(9, founding, 5)))->said, Said::member);
}

TEST_F(ClusterJoin, ANodeTheListDoesNotShowTakesNobodyIn) {
  const RecordHash founding = found({1, 2});
  change(1, RetiredChange{id_of(2)});
  bool fetched = false;
  seat(2).driver->fetch(id_of(1), founding, io.get_executor(), [&fetched](std::optional<Learnt>) { fetched = true; });
  run(plenty);
  ASSERT_TRUE(fetched);
  ASSERT_FALSE(shows(2, 2));
  EXPECT_EQ(served(2, 9, encode_join_ask(ask_of(9, founding)))->refusal.reason, Reason::not_a_member);
}

TEST_F(ClusterJoin, WithNoDecidingHalfTheListIsNamed) {
  const RecordHash founding = found({1, 2, 3});
  down = {2, 3};
  const auto answer = served(1, 9, encode_join_ask(ask_of(9, founding)));
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->said, Said::refused);
  EXPECT_EQ(answer->refusal.reason, Reason::no_majority);
  EXPECT_EQ(answer->refusal.names, "list");
}

// The new node's part.

TEST_F(ClusterJoin, ANewNodeBecomesAMemberByItself) {
  const RecordHash founding = found({1, 2});
  Joiner& of = begin();
  run(plenty);
  EXPECT_TRUE(shows(1, 9));
  EXPECT_TRUE(shows(9, 9));
  EXPECT_EQ(seat(9).member->view()->founding, founding);
  EXPECT_EQ(of.asked(), founding);
  EXPECT_TRUE(kept_when_asked) << "it asked before its disk held which founding";
  EXPECT_EQ(asked, std::vector<uint8_t>{1});
  EXPECT_TRUE(said.empty());
}

TEST_F(ClusterJoin, ItWaitsWhileNobodyIsFoundedAndFoundsNothing) {
  seat(1);
  Joiner& of = begin();
  run(plenty);
  EXPECT_FALSE(of.asked());
  EXPECT_EQ(version(9), 0u);
  EXPECT_TRUE(asked.empty());
  found({1});
  run(plenty);
  EXPECT_TRUE(shows(9, 9));
}

TEST_F(ClusterJoin, BetweenTwoFoundingsItChoosesNeitherAndNamesBothOnce) {
  const RecordHash one = found({1});
  const RecordHash two = found({2});
  peers = {id_of(1), id_of(2)};
  Joiner& of = begin();
  run(plenty);
  EXPECT_FALSE(of.asked());
  EXPECT_TRUE(asked.empty());
  ASSERT_EQ(said.size(), 1u);
  EXPECT_NE(said[0].find(identity::hex(one)), std::string::npos);
  EXPECT_NE(said[0].find(identity::hex(two)), std::string::npos);
}

TEST_F(ClusterJoin, AfterARestartItAsksTheFoundingItAskedBefore) {
  const RecordHash one = found({1, 3});
  found({2});
  peers = {id_of(1), id_of(2)};
  down = {2, 3};
  begin();
  run(heartbeat * 3);
  ASSERT_EQ(asked, std::vector<uint8_t>{1});
  ASSERT_FALSE(shows(1, 9)) << "node 1 cannot decide alone";

  down = {1, 3};
  joiner.reset();
  seat(9).disk.crash();
  seat(9).boot(*this, 9);
  Joiner& of = begin();
  EXPECT_EQ(of.asked(), one);
  run(plenty);
  EXPECT_EQ(asked, std::vector<uint8_t>{1}) << "it asked the other founding";
  ASSERT_FALSE(said.empty());
  EXPECT_NE(said.back().find(identity::hex(one)), std::string::npos);

  down.clear();
  run(plenty);
  EXPECT_TRUE(shows(9, 9));
  EXPECT_EQ(seat(9).member->view()->founding, one);
}

TEST_F(ClusterJoin, AMemberThatCannotHelpIsFollowedByTheNext) {
  found({1, 2, 3});
  peers = {id_of(1), id_of(2)};
  change(2, RetiredChange{id_of(1)});
  ASSERT_TRUE(shows(2, 2));
  begin();
  run(plenty * 2);
  EXPECT_TRUE(shows(9, 9));
}

TEST_F(ClusterJoin, WhatItsDiskDidNotKeepItDoesNotAsk) {
  found({1});
  seat(9).disk.fail_syncs_one_in(1);
  Joiner& of = begin();
  run(plenty);
  EXPECT_FALSE(of.asked());
  EXPECT_TRUE(asked.empty());
  EXPECT_FALSE(said.empty());
}

TEST_F(ClusterJoin, ANodeOfAnEarlierVersionAsksNobody) {
  found({1});
  older = true;
  begin();
  const int before = sent;
  run(plenty);
  EXPECT_EQ(sent, before);
  EXPECT_FALSE(joiner->asked());
}

TEST_F(ClusterJoin, AnEarlierVersionsStoreMadeSinceTheStartIsSeenBeforeItAsks) {
  begin();
  seat(1);
  run(heartbeat * 3);
  older = true;
  found({1});
  run(plenty);
  EXPECT_FALSE(joiner->asked());
  EXPECT_TRUE(asked.empty());
}

TEST_F(ClusterJoin, ANodeFoundedMeanwhileStopsAsking) {
  seat(1);
  begin();
  run(heartbeat * 3);
  found({9});
  found({1});
  run(plenty);
  EXPECT_FALSE(joiner->asked());
  EXPECT_TRUE(asked.empty());
  EXPECT_FALSE(shows(1, 9));
}

TEST_F(ClusterJoin, NothingIsAskedAfterAStop) {
  seat(1);
  begin().stop();
  found({1});
  run(plenty);
  EXPECT_TRUE(asked.empty());
  EXPECT_FALSE(shows(1, 9));
}

TEST_F(ClusterJoin, ADamagedNoteOfWhatItAskedIsNotTakenForNone) {
  identity::durable_replace_file("/state/joining", "not a founding\n", seat(9).disk);
  EXPECT_THROW(begin(), std::runtime_error);
}

}  // namespace
}  // namespace dannan::cluster
