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
#include <string>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/found_act.h"
#include "dannan/identity/crypto.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/sim/disk.h"

// The found act, from the design's 4.4 and the column F of its state table (section 6).
namespace dannan::cluster {
namespace {

using contract::Fault;
using std::chrono::milliseconds;
using Answer = contract::Outcome<Found>;

constexpr milliseconds round_time{50};
constexpr milliseconds plenty{1000};

NodeId id_of(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

class StillTime final : public contract::TimeSource {
 public:
  contract::TimePoint now() const noexcept override { return {}; }
};

FoundedChange::First first_of(uint8_t node) {
  SystemFields dagda;
  dagda.system = "dagda";
  dagda.holds_heads = true;
  dagda.stores_objects = true;
  dagda.capacity = 7;
  return {.node = id_of(node), .incarnation = 4, .systems = {dagda}};
}

Bytes founded_by(uint8_t node) {
  FoundedChange change;
  change.random.fill(node);
  change.members.push_back(first_of(node));
  return link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
}

class ClusterFoundAct : public testing::Test {
 protected:
  ClusterFoundAct() {
    EXPECT_TRUE(disk.make_directories("/state").ok());
    EXPECT_TRUE(disk.sync_directory("/").ok());
    EXPECT_TRUE(log.open({}).ok());
    member = std::make_unique<ChainMember>(log, time, id_of(1), 4, id_of(101), true);
    settings.heartbeat = milliseconds(100);
    settings.dead_after = milliseconds(900);
    settings.placement_function = 3;
    set_fence_defaults(settings);
    driver = std::make_unique<ChainDriver>(
        ChainDriver::Ports{.executor = io.get_executor(),
                           .self = id_of(1),
                           .member = member.get(),
                           .schedule = [this](milliseconds after, std::function<void()> task) { return book(after, std::move(task)); },
                           .call =
                               [this](const NodeId& to, net::MessageType, Bytes, milliseconds, std::function<void(std::optional<Bytes>, std::string)> done) {
                                 asked.push_back(to);
                                 if (silent) {
                                   waiting.push_back(std::move(done));
                                   return;
                                 }
                                 ChainStanding standing;
                                 if (const auto held = peers_founded.find(to); held != peers_founded.end()) {
                                   standing.founding = held->second;
                                   standing.holds = 3;
                                 }
                                 done(encode_standing(standing), "");
                               },
                           .random = [](uint64_t) { return uint64_t{0}; },
                           .moved = {},
                           .differs = {},
                           .round = round_time});
    act =
        std::make_unique<FoundAct>(FoundAct::Ports{.executor = io.get_executor(),
                                                   .schedule = [this](milliseconds after, std::function<void()> task) { return book(after, std::move(task)); },
                                                   .member = member.get(),
                                                   .driver = driver.get(),
                                                   .entropy = &entropy,
                                                   .stamp = [] { return contract::HlcStamp{77}; },
                                                   .self = [] { return first_of(1); },
                                                   .settings =
                                                       [this] {
                                                         ++reached;
                                                         return settings;
                                                       },
                                                   .joining =
                                                       [this] {
                                                         ++reached;
                                                         return joining;
                                                       },
                                                   .stores =
                                                       [this] {
                                                         ++reached;
                                                         return stores;
                                                       },
                                                   .peers =
                                                       [this] {
                                                         ++reached;
                                                         if (when_asked) when_asked();
                                                         return peers;
                                                       }});
  }
  contract::Cancel book(milliseconds after, std::function<void()> task) {
    const auto place = booked.emplace(after, std::move(task));
    return [place, live = std::make_shared<bool>(true)] {
      if (*live) place->second = nullptr;
      *live = false;
    };
  }
  // Runs what was booked for this long after its booking.
  void pass(milliseconds after) {
    for (auto [each, end] = booked.equal_range(after); each != end; ++each) {
      if (each->second) std::exchange(each->second, nullptr)();
    }
  }
  std::shared_ptr<std::vector<Answer>> run() {
    auto came = std::make_shared<std::vector<Answer>>();
    act->run(plenty, io.get_executor(), [came](Answer answer) { came->push_back(std::move(answer)); });
    return came;
  }
  void settle() {
    io.restart();
    io.poll();
  }
  Answer run_whole() {
    const auto came = run();
    settle();
    EXPECT_EQ(came->size(), 1u);
    return came->empty() ? Answer{} : came->front();
  }
  void hold(uint8_t node) {
    const std::vector<Bytes> first{founded_by(node)};
    ASSERT_EQ(member->learn(first, hash_record(first[0])), Learnt::learnt);
  }

  boost::asio::io_context io;
  StillTime time;
  test::sim::Random random{1};
  test::sim::Disk disk{random};
  ChainLog log{disk, "/state/chain"};
  test::SeededEntropy entropy{5};
  std::unique_ptr<ChainMember> member;
  std::unique_ptr<ChainDriver> driver;
  std::unique_ptr<FoundAct> act;
  std::multimap<milliseconds, std::function<void()>> booked;
  Settings settings;
  bool joining = false;
  bool silent = false;
  std::vector<std::string> stores;
  std::vector<NodeId> peers;
  std::map<NodeId, RecordHash> peers_founded;
  std::vector<NodeId> asked;
  std::vector<std::function<void(std::optional<Bytes>, std::string)>> waiting;
  std::function<void()> when_asked;
  // How often the act entered one of the owner's ports.
  int reached = 0;
};

TEST_F(ClusterFoundAct, ANewNodeBecomesAClusterOfOne) {
  const Answer answer = run_whole();
  ASSERT_TRUE(answer.ok()) << answer.message;
  EXPECT_EQ(answer.value.result, FoundResult::founded);
  EXPECT_EQ(answer.value.cause, MemberCause::founded);
  const List& list = member->view()->list;
  EXPECT_EQ(answer.value.founding, list.founding);
  EXPECT_EQ(list.founding.id, identity::hex(hash_record(answer.value.record)));
  EXPECT_EQ(list.founding.generation, 1u);
  EXPECT_FALSE(list.founding.made_over.has_value());
  EXPECT_EQ(list.version, 1u);
  EXPECT_EQ(list.settings, settings);
  ASSERT_EQ(list.members.size(), 1u);
  EXPECT_EQ(list.members[0].node, id_of(1));
  EXPECT_EQ(list.members[0].incarnation, 4u);
  EXPECT_EQ(list.members[0].systems, first_of(1).systems);
  EXPECT_EQ(list.members[0].came, Came::founded);
  const auto before_change = link_record(read_link(answer.value.record), {}).size();
  EXPECT_EQ(decode_change(std::span(answer.value.record).subspan(before_change)).stamp, contract::HlcStamp{77});
  EXPECT_TRUE(asked.empty()) << "nobody else is asked for anything";
}

TEST_F(ClusterFoundAct, TheFoundingOutlivesAPowerCut) {
  const Answer answer = run_whole();
  ASSERT_TRUE(answer.ok());
  disk.crash();
  ChainLog again(disk, "/state/chain");
  ASSERT_TRUE(again.open({}).ok());
  EXPECT_EQ(again.chain().founding(), hash_record(answer.value.record));
}

TEST_F(ClusterFoundAct, RunAgainItSaysAlreadyFoundedAndChangesNothing) {
  const Answer first = run_whole();
  const Answer second = run_whole();
  EXPECT_TRUE(second.ok()) << "a distinct answer, not a failure";
  EXPECT_EQ(second.value.result, FoundResult::already_founded);
  EXPECT_EQ(second.value.cause, MemberCause::founded);
  EXPECT_EQ(second.value.founding, first.value.founding);
  EXPECT_EQ(member->view()->version, 1u);
}

TEST_F(ClusterFoundAct, OfTwoRunAtOnceOneFounds) {
  const auto one = run();
  const auto other = run();
  settle();
  ASSERT_EQ(one->size(), 1u);
  ASSERT_EQ(other->size(), 1u);
  EXPECT_EQ(one->front().value.result, FoundResult::founded);
  EXPECT_EQ(other->front().value.result, FoundResult::already_founded);
  EXPECT_TRUE(other->front().ok());
  EXPECT_EQ(one->front().value.founding, other->front().value.founding);
}

TEST_F(ClusterFoundAct, AMemberThatJoinedIsToldSo) {
  JoinedChange change{.node = id_of(1), .incarnation = 4, .systems = {}, .former_of = {}};
  const std::vector<Bytes> chain{founded_by(2),
                                 link_record({.version = 2, .previous = hash_record(founded_by(2))}, encode_change({.stamp = {}, .change = change}))};
  ASSERT_EQ(member->learn(chain, hash_record(chain[0])), Learnt::learnt);
  const Answer answer = run_whole();
  EXPECT_EQ(answer.value.result, FoundResult::already_founded);
  EXPECT_EQ(answer.value.cause, MemberCause::joined);
}

TEST_F(ClusterFoundAct, ANodeItsListDoesNotShowDidNotFoundIt) {
  hold(2);
  const Answer answer = run_whole();
  EXPECT_EQ(answer.value.result, FoundResult::already_founded);
  EXPECT_NE(answer.value.cause, MemberCause::founded) << "a setup step goes on only where it founded";
}

TEST_F(ClusterFoundAct, AJoiningNodeDoesNotFound) {
  joining = true;
  const Answer answer = run_whole();
  EXPECT_TRUE(answer.ok());
  EXPECT_EQ(answer.value.result, FoundResult::already_founded);
  EXPECT_EQ(answer.value.cause, MemberCause::joined);
  EXPECT_EQ(member->view()->version, 0u);
}

TEST_F(ClusterFoundAct, ANodeThatBeganToJoinMeanwhileDoesNotFound) {
  when_asked = [this] { joining = true; };
  const Answer answer = run_whole();
  EXPECT_EQ(answer.value.result, FoundResult::already_founded);
  EXPECT_EQ(member->view()->version, 0u);
}

TEST_F(ClusterFoundAct, ItRefusesOverOldStoresAndNamesThem) {
  stores = {"dagda /srv/heads", "lir /srv/lir"};
  peers = {id_of(2)};
  const Answer answer = run_whole();
  EXPECT_EQ(answer.fault, Fault::refused);
  EXPECT_EQ(answer.value.result, FoundResult::refused);
  EXPECT_EQ(answer.value.refusal.reason, Reason::holds_stores);
  EXPECT_EQ(answer.value.refusal.names, "dagda /srv/heads, lir /srv/lir");
  EXPECT_NE(answer.message.find("found again"), std::string::npos) << answer.message;
  EXPECT_EQ(member->view()->version, 0u);
}

TEST_F(ClusterFoundAct, ItRefusesSettingsThatCannotCarryTheFenceAndNamesTheOne) {
  peers = {id_of(2)};
  const Settings fit = settings;
  const auto refused_over = [&](std::string_view name) {
    const Answer answer = run_whole();
    EXPECT_EQ(answer.fault, Fault::refused) << name;
    EXPECT_EQ(answer.value.result, FoundResult::refused) << name;
    EXPECT_EQ(answer.value.refusal.reason, Reason::settings_unfit) << name;
    EXPECT_EQ(answer.value.refusal.names, name);
    EXPECT_NE(answer.message.find(name), std::string::npos) << answer.message;
    EXPECT_EQ(member->view()->version, 0u) << name;
    settings = fit;
  };
  settings.heartbeat = fit.fence / 4 + milliseconds(1);
  refused_over("heartbeat");
  settings.heartbeat = milliseconds(0);
  refused_over("heartbeat");
  settings.guard = fit.fence;
  refused_over("fence");
  settings.dead_after = milliseconds(11);
  set_fence_defaults(settings);
  refused_over("dead_after");
  settings.dead_after = milliseconds(2);
  set_fence_defaults(settings);
  refused_over("dead_after");
  EXPECT_TRUE(asked.empty()) << "refused before any peer is asked";
  settings.dead_after = milliseconds(12);
  set_fence_defaults(settings);
  EXPECT_TRUE(run_whole().ok()) << "the shortest that will do";
  EXPECT_EQ(member->view()->list.settings, settings) << "founded with what was given";
}

TEST_F(ClusterFoundAct, ItRefusesWhereAPeerIsFoundedAndNamesIt) {
  peers = {id_of(2), id_of(3)};
  peers_founded[id_of(3)].bytes.fill(9);
  const Answer answer = run_whole();
  EXPECT_EQ(asked, peers);
  EXPECT_EQ(answer.fault, Fault::refused);
  EXPECT_EQ(answer.value.result, FoundResult::refused);
  EXPECT_EQ(answer.value.refusal.reason, Reason::already_founded);
  EXPECT_EQ(answer.value.refusal.names, identity::to_string(id_of(3)));
  EXPECT_NE(answer.message.find("join"), std::string::npos) << answer.message;
  EXPECT_EQ(member->view()->version, 0u);
}

TEST_F(ClusterFoundAct, PeersThatAreNotFoundedDoNotStopIt) {
  peers = {id_of(2), id_of(3)};
  const Answer answer = run_whole();
  EXPECT_EQ(answer.value.result, FoundResult::founded);
  EXPECT_EQ(asked, peers);
  EXPECT_EQ(member->view()->list.members.size(), 1u) << "they join; they are not founded with it";
}

TEST_F(ClusterFoundAct, WhereTheTimePassesWhilePeersAreAskedNothingIsFounded) {
  peers = {id_of(2)};
  silent = true;
  const auto came = run();
  settle();
  EXPECT_TRUE(came->empty());
  pass(plenty);
  settle();
  ASSERT_EQ(came->size(), 1u);
  EXPECT_EQ(came->front().fault, Fault::unavailable);
  for (const auto& done : waiting) done(std::nullopt, "silent");
  settle();
  EXPECT_EQ(came->size(), 1u);
  EXPECT_EQ(member->view()->version, 0u) << "the caller was told that nothing was begun";
}

TEST_F(ClusterFoundAct, WhereTheTimePassesWhileItFoundsTheEndIsNotKnown) {
  // The stamp is the last thing taken before the record is handed over; the poll after it is the driver's.
  const auto came = run();
  while (member->view()->version == 0 && io.poll_one() != 0) {
  }
  ASSERT_EQ(member->view()->version, 1u);
  pass(plenty);
  settle();
  ASSERT_EQ(came->size(), 1u);
  EXPECT_EQ(came->front().fault, Fault::timed_out);
  EXPECT_EQ(came->front().value.result, FoundResult::not_known);
}

TEST_F(ClusterFoundAct, WhereTheDiskDoesNotKeepItTheEndIsNotKnown) {
  disk.fail_syncs_one_in(1);
  const Answer answer = run_whole();
  EXPECT_EQ(answer.fault, Fault::timed_out);
  EXPECT_EQ(answer.value.result, FoundResult::not_known);
  EXPECT_EQ(member->view()->version, 0u);
}

TEST_F(ClusterFoundAct, AStoppedNodeFoundsNothing) {
  driver->stop();
  const Answer answer = run_whole();
  EXPECT_EQ(answer.fault, Fault::unavailable);
  EXPECT_EQ(member->view()->version, 0u);
}

// Node's stop order, row 6: once its owner is done with it, an act begun before reaches none of the owner's ports.
TEST_F(ClusterFoundAct, AStepQueuedReachesNoPortOnceItsOwnerIsDone) {
  const auto came = run();
  EXPECT_EQ(act->stop(), contract::StepGate::Stopped::idle);
  act.reset();
  settle();
  EXPECT_EQ(reached, 0) << "a step queued before its owner was done reached the owner's ports after";
  ASSERT_EQ(came->size(), 1u) << "the caller is answered";
  EXPECT_EQ(came->front().fault, Fault::unavailable);
  EXPECT_EQ(member->view()->version, 0u);
}

// The owner that destroys the act without stopping it: the destructor closes the gate.
TEST_F(ClusterFoundAct, AStepQueuedReachesNoPortOnceItsOwnerDestroysItUnstopped) {
  const auto came = run();
  act.reset();
  settle();
  EXPECT_EQ(reached, 0) << "a step queued before its owner destroyed it reached the owner's ports after";
  ASSERT_EQ(came->size(), 1u) << "the caller is answered";
  EXPECT_EQ(came->front().fault, Fault::unavailable);
  EXPECT_EQ(member->view()->version, 0u);
}

}  // namespace
}  // namespace dannan::cluster
