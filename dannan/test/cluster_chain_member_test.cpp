//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_member.h"
#include "dannan/test/fixtures/sim/disk.h"

// One node's part in the chain (the design's 4.1): what it votes, learns and proposes, over a disk that fails.
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using test::sim::Disk;
using test::sim::Random;

constexpr milliseconds heartbeat{100};
constexpr milliseconds fence{1000};

NodeId id_of(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

class HandTime final : public contract::TimeSource {
 public:
  contract::TimePoint now() const noexcept override { return _now; }
  void pass(milliseconds time) { _now += time; }

 private:
  contract::TimePoint _now{};
};

Bytes founding_record(std::vector<uint8_t> nodes, uint8_t random = 1, milliseconds of_fence = milliseconds(0)) {
  FoundedChange change;
  change.random.fill(random);
  change.settings.heartbeat = heartbeat;
  change.settings.fence = of_fence;
  for (const uint8_t each : nodes) change.members.push_back({.node = id_of(each), .incarnation = 1, .systems = {}});
  return link_record({.version = 1, .previous = {}}, encode_change({.stamp = {}, .change = change}));
}

// A node: its disk, its log and its member, which a restart makes anew.
struct Node {
  Node(uint8_t last, const HandTime& of) : time(of), self(id_of(last)) {
    EXPECT_TRUE(disk.make_directories("/state").ok());
    EXPECT_TRUE(disk.sync_directory("/").ok());
    start();
  }
  void start(bool may_vote = true) {
    member.reset();
    log = std::make_unique<ChainLog>(disk, "/state/chain");
    ASSERT_TRUE(log->open(mark).ok());
    member = std::make_unique<ChainMember>(*log, time, self, incarnation, id_of(static_cast<uint8_t>(100 + ++starts)), may_vote);
  }
  // The disk loses the chain, and with it the votes given; the file made in its place has another mark.
  void lose(uint8_t new_mark) {
    ASSERT_TRUE(disk.remove("/state/chain").ok());
    mark = id_of(new_mark);
    start();
  }
  uint64_t version() const { return member->view()->version; }

  const HandTime& time;
  NodeId self;
  Random random{1};
  Disk disk{random};
  NodeId mark;
  uint64_t incarnation = 1;
  std::unique_ptr<ChainLog> log;
  std::unique_ptr<ChainMember> member;
  int starts = 0;
};

class ClusterChainMember : public testing::Test {
 protected:
  // Nodes 1 to `count`, all holding one founding of them all.
  void found(uint8_t count, milliseconds of_fence = milliseconds(0)) {
    std::vector<uint8_t> ids;
    for (uint8_t each = 1; each <= count; ++each) ids.push_back(each);
    const std::vector<Bytes> first{founding_record(ids, 1, of_fence)};
    founding = hash_record(first[0]);
    for (const uint8_t each : ids) {
      nodes.push_back(std::make_unique<Node>(each, time));
      EXPECT_EQ(nodes.back()->member->learn(first, founding), Learnt::learnt);
    }
  }
  ChainMember& member(size_t place) { return *nodes[place]->member; }
  // Sends the attempt's asks to these nodes until it moves no more.
  StepAttempt::Phase run(StepAttempt& attempt, const std::vector<size_t>& reached) {
    for (int round = 0; round < 2; ++round) {
      const StepAttempt::Phase phase = attempt.phase();
      const StepAsk ask = attempt.ask();
      for (const size_t place : reached) attempt.take(nodes[place]->self, phase, member(place).answer(ask));
    }
    return attempt.phase();
  }
  // One heartbeat's question from one node to another, and its answer.
  Learnt ask(size_t from, size_t to) {
    const ChainQuestion question = member(from).question();
    return member(from).heard(nodes[to]->self, question, time.now(), member(to).stand(nodes[from]->self, question));
  }
  void all_acknowledge(size_t to) {
    for (size_t from = 0; from < nodes.size(); ++from) ask(to, from);
  }

  // How long the node's lease holds from now with nothing more heard.
  std::optional<milliseconds> leased(size_t place) const {
    const auto until = nodes[place]->member->leased_until();
    if (!until) return std::nullopt;
    return std::chrono::duration_cast<milliseconds>(*until - time.now());
  }
  // Node 3's change, promised by nodes 1 and 3 and sent to nobody yet to be accepted.
  StepAttempt half_done() {
    time.pass(heartbeat);
    all_acknowledge(2);
    auto attempt = member(2).propose({.stamp = {}, .change = LeavingChange{id_of(2)}});
    EXPECT_TRUE(attempt.has_value());
    const StepAsk ask = attempt->ask();
    for (const size_t place : {0u, 2u}) attempt->take(nodes[place]->self, StepAttempt::Phase::promising, member(place).answer(ask));
    EXPECT_EQ(attempt->phase(), StepAttempt::Phase::accepting);
    return std::move(*attempt);
  }

  HandTime time;
  std::vector<std::unique_ptr<Node>> nodes;
  RecordHash founding;
};

const StampedChange node_two_leaves{.stamp = {}, .change = LeavingChange{id_of(2)}};

TEST_F(ClusterChainMember, ANodeThatHoldsNothingIsNoMemberAndGivesNoVote) {
  Node node(1, time);
  EXPECT_EQ(node.version(), 0u);
  EXPECT_FALSE(node.member->view()->list.founding.founded());
  EXPECT_EQ(node.member->may_begin(), MayBegin::not_a_member);
  EXPECT_FALSE(node.member->propose(node_two_leaves).has_value());
  EXPECT_FALSE(node.member->complete().has_value());
  EXPECT_EQ(node.member->answer({.founding = {}, .out_of = 0, .hash = {}, .ballot = {}, .record = {}}).said, StepSaid::other_founding);
}

TEST_F(ClusterChainMember, AProposedChangeIsChosenLearntAndInTheList) {
  found(3);
  time.pass(heartbeat);
  all_acknowledge(0);
  auto attempt = member(0).propose(node_two_leaves);
  ASSERT_TRUE(attempt.has_value());
  EXPECT_EQ(run(*attempt, {0, 2}), StepAttempt::Phase::chosen);
  EXPECT_TRUE(attempt->own());
  const std::vector<Bytes> chosen{*attempt->record()};
  const auto before = member(0).view();
  EXPECT_EQ(member(0).learn(chosen, founding), Learnt::learnt);
  EXPECT_EQ(member(0).learn(chosen, founding), Learnt::nothing_new);
  EXPECT_EQ(before->version, 1u) << "a view does not change";
  const auto view = member(0).view();
  EXPECT_EQ(view->version, 2u);
  EXPECT_EQ(view->founding, founding);
  EXPECT_EQ(view->hash, hash_record(chosen[0]));
  EXPECT_EQ(view->list.version, 2u);
  EXPECT_TRUE(view->list.find(id_of(2))->leaving);
}

// It has forgotten what it voted, so it may not help to choose anything until the others have given it its
// next incarnation, decided without its vote.
TEST_F(ClusterChainMember, AMemberWhoseDiskLostTheChainTakesNoPartUntilItsNextIncarnation) {
  found(3);
  const std::vector<Bytes> first = nodes[0]->log->chain().above(0);
  nodes[2]->lose(77);
  EXPECT_FALSE(member(2).view()->seated);
  ASSERT_EQ(member(2).learn(first, founding), Learnt::learnt);
  for (int life = 0; life < 2; ++life) {  // the second, over a restart
    SCOPED_TRACE(life);
    EXPECT_NE(member(2).view()->list.find(id_of(3)), nullptr);
    EXPECT_FALSE(member(2).view()->seated);
    time.pass(heartbeat);
    all_acknowledge(2);
    EXPECT_EQ(member(2).may_begin(), MayBegin::not_a_member);
    EXPECT_FALSE(member(2).propose(node_two_leaves).has_value());
    EXPECT_FALSE(member(2).complete().has_value());
    EXPECT_FALSE(member(2).stand(id_of(1), member(0).question()).acknowledges);
    nodes[2]->start();
  }
  ask(0, 2);
  EXPECT_EQ(member(0).may_begin(), MayBegin::not_acknowledged);
  ask(0, 1);
  auto alone = member(0).propose(node_two_leaves);
  ASSERT_TRUE(alone.has_value());
  EXPECT_NE(run(*alone, {0, 2}), StepAttempt::Phase::chosen) << "one of three, and one that gives no vote";

  const IncarnationChange next{.node = id_of(3), .system = {}, .incarnation = 2, .cause = "its disk lost the chain", .mark = id_of(77)};
  ask(1, 0);
  member(1).outrun_by(alone->ask().ballot);
  auto attempt = member(1).propose({.stamp = {}, .change = next});
  ASSERT_TRUE(attempt.has_value());
  ASSERT_EQ(run(*attempt, {0, 1}), StepAttempt::Phase::chosen);
  for (size_t each = 0; each < 3; ++each) ASSERT_EQ(member(each).learn(std::vector<Bytes>{*attempt->record()}, founding), Learnt::learnt);

  EXPECT_TRUE(member(2).view()->seated);
  EXPECT_EQ(member(2).view()->incarnation, 2u);
  EXPECT_TRUE(member(2).stand(id_of(1), member(0).question()).acknowledges);
  time.pass(heartbeat);
  ask(2, 1);
  EXPECT_EQ(member(2).may_begin(), MayBegin::now);
  auto own = member(2).propose(node_two_leaves);
  ASSERT_TRUE(own.has_value());
  EXPECT_EQ(run(*own, {1, 2}), StepAttempt::Phase::chosen) << "its vote counts again";
}

TEST_F(ClusterChainMember, ANewStepWaitsAHeartbeatAndADecidingHalf) {
  found(4);
  EXPECT_EQ(member(1).may_begin(), MayBegin::too_soon);
  time.pass(heartbeat - milliseconds(1));
  EXPECT_EQ(member(1).may_begin(), MayBegin::too_soon);
  time.pass(milliseconds(1));
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_acknowledged);
  ask(1, 2);
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_acknowledged) << "half, without the first member";
  const ChainQuestion question = member(1).question();
  ChainStanding other = member(2).stand(id_of(2), question);
  member(1).heard(id_of(9), question, time.now(), other);
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_acknowledged) << "no member";
  other.acknowledges = false;
  member(1).heard(id_of(4), question, time.now(), other);
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_acknowledged) << "an answer that acknowledges nothing";
  EXPECT_FALSE(member(1).propose(node_two_leaves).has_value());
  ask(1, 3);
  EXPECT_EQ(member(1).may_begin(), MayBegin::now);
  ask(0, 1);
  EXPECT_EQ(member(0).may_begin(), MayBegin::now) << "half, with the first member";

  auto attempt = member(1).propose(node_two_leaves);
  ASSERT_TRUE(attempt.has_value());
  ASSERT_EQ(run(*attempt, {1, 2, 3}), StepAttempt::Phase::chosen);
  ASSERT_EQ(member(1).learn(std::vector<Bytes>{*attempt->record()}, founding), Learnt::learnt);
  EXPECT_EQ(member(1).may_begin(), MayBegin::too_soon) << "paced again from the new version";
  time.pass(heartbeat);
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_acknowledged) << "what was said of the old version says nothing of the new";
}

TEST_F(ClusterChainMember, AStepLeftHalfDoneIsFinishedByAnotherUnpaced) {
  found(3);
  time.pass(heartbeat);
  all_acknowledge(0);
  auto first = member(0).propose(node_two_leaves);
  ASSERT_TRUE(first.has_value());
  for (const size_t place : {0u, 2u}) first->take(nodes[place]->self, StepAttempt::Phase::promising, member(place).answer(first->ask()));
  ASSERT_EQ(first->phase(), StepAttempt::Phase::accepting);
  const Bytes record = *first->ask().record;
  EXPECT_EQ(member(2).answer(first->ask()).said, StepSaid::accepted);  // and the proposer is heard no more

  nodes[2]->disk.crash();
  nodes[2]->start();
  EXPECT_EQ(member(2).may_begin(), MayBegin::too_soon);
  auto second = member(2).complete();
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(run(*second, {1, 2}), StepAttempt::Phase::chosen);
  EXPECT_FALSE(second->own());
  EXPECT_EQ(*second->record(), record);
}

TEST_F(ClusterChainMember, AnAttemptGoesAboveEveryBallotHeardOfAndNoneIsUsedTwice) {
  found(3);
  auto high = member(0).complete();
  for (int more = 0; more < 5; ++more) high = member(0).complete();
  EXPECT_EQ(high->ask().ballot.counter, 6u);
  EXPECT_EQ(member(1).answer(high->ask()).said, StepSaid::promised);
  EXPECT_EQ(member(1).complete()->ask().ballot.counter, 7u);

  auto low = member(2).complete();
  EXPECT_EQ(run(*low, {1}), StepAttempt::Phase::outrun);
  member(2).outrun_by(low->highest());
  EXPECT_GT(member(2).complete()->ask().ballot, high->ask().ballot);

  nodes[1]->disk.crash();
  nodes[1]->start();
  const StepBallot after = member(1).complete()->ask().ballot;
  EXPECT_EQ(after.counter, 7u) << "above what it had promised";
  EXPECT_EQ(after.epoch, id_of(102)) << "and told from the one before the restart by its epoch";
}

TEST_F(ClusterChainMember, AVoteIsKeptOverACrashAndNotGivenWhereItCannotBeKept) {
  found(3);
  const auto high = [this] {
    member(0).complete();
    return member(0).complete();
  }();
  const auto low = member(2).complete();
  ASSERT_EQ(member(1).answer(high->ask()).said, StepSaid::promised);
  nodes[1]->disk.crash();
  nodes[1]->start();
  EXPECT_EQ(member(1).answer(low->ask()).said, StepSaid::outrun);

  nodes[1]->disk.fail_syncs_one_in(1);
  const auto higher = member(0).complete();
  const StepAnswer none = member(1).answer(higher->ask());
  EXPECT_EQ(none.said, StepSaid::may_not_vote);
  EXPECT_FALSE(none.accepted.has_value());
  EXPECT_EQ(none.holds, 1u);
  nodes[1]->disk.fail_syncs_one_in(0);
  EXPECT_EQ(member(1).answer(higher->ask()).said, StepSaid::may_not_vote) << "nor afterwards, until it is started anew";
  nodes[1]->start();
  EXPECT_EQ(member(1).answer(higher->ask()).said, StepSaid::promised);
}

TEST_F(ClusterChainMember, ARestoredMemberGivesNoVoteUntilItMay) {
  found(3);
  nodes[1]->start(false);
  const auto attempt = member(0).complete();
  EXPECT_EQ(member(1).answer(attempt->ask()).said, StepSaid::may_not_vote);
  member(1).set_may_vote(true);
  EXPECT_EQ(member(1).answer(attempt->ask()).said, StepSaid::promised);
}

TEST_F(ClusterChainMember, RecordsAreLearntOnlyWhereTheyFollow) {
  found(1);
  Node joiner(5, time);
  Chain chain;
  chain.append(founding_record({1}));
  for (const auto each : std::initializer_list<uint8_t>{5, 6, 7}) {
    const JoinedChange joined{.node = id_of(each), .incarnation = 1, .systems = {}, .former_of = {}};
    chain.append(link_record({.version = chain.version() + 1, .previous = *chain.hash_at(chain.version())}, encode_change({.stamp = {}, .change = joined})));
  }
  const std::vector<Bytes> all = chain.above(0);
  EXPECT_EQ(joiner.member->learn(chain.above(1), founding), Learnt::gap);
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{founding_record({1}, 2)}, founding), Learnt::other_founding);
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{Bytes{1, 2}}, founding), Learnt::not_a_record);
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{link_record({}, {})}, founding), Learnt::not_a_record);
  EXPECT_EQ(joiner.member->learn({}, founding), Learnt::nothing_new);
  EXPECT_EQ(joiner.version(), 0u);
  EXPECT_EQ(joiner.member->learn(std::span(all).first(2), founding), Learnt::learnt);
  EXPECT_EQ(joiner.member->learn(all, RecordHash{}), Learnt::other_founding);
  EXPECT_EQ(joiner.member->learn(std::span(all).last(1), founding), Learnt::gap);
  EXPECT_EQ(joiner.version(), 2u);
  EXPECT_NE(joiner.member->view()->list.find(id_of(5)), nullptr);

  // Another record in the same place, and one that names another before it.
  const Bytes other = encode_change(node_two_leaves);
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{link_record({.version = 2, .previous = founding}, other)}, founding), Learnt::chains_differ);
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{link_record({.version = 3, .previous = founding}, other)}, founding), Learnt::chains_differ);
  EXPECT_EQ(joiner.version(), 2u);
  // What came before a bad one is kept.
  EXPECT_EQ(joiner.member->learn(std::vector<Bytes>{all[2], Bytes{1}}, founding), Learnt::not_a_record);
  EXPECT_EQ(joiner.version(), 3u);
  EXPECT_NE(joiner.member->view()->list.find(id_of(6)), nullptr);

  joiner.disk.fail_syncs_one_in(1);
  EXPECT_EQ(joiner.member->learn(all, founding), Learnt::not_kept);
  EXPECT_EQ(joiner.version(), 3u);
  joiner.disk.fail_syncs_one_in(0);
  joiner.disk.crash();
  joiner.start();
  EXPECT_GE(joiner.version(), 3u);
  EXPECT_NE(joiner.member->learn(all, founding), Learnt::chains_differ);
  EXPECT_EQ(joiner.version(), 4u);
  EXPECT_EQ(joiner.member->view()->list.members.size(), 4u);
}

TEST_F(ClusterChainMember, ANodeBehindLearnsByAskingAndTheAnswerAcknowledges) {
  found(3);
  time.pass(heartbeat);
  all_acknowledge(0);
  auto attempt = member(0).propose(node_two_leaves);
  ASSERT_TRUE(attempt.has_value());
  ASSERT_EQ(run(*attempt, {0, 1}), StepAttempt::Phase::chosen);
  ASSERT_EQ(member(0).learn(std::vector<Bytes>{*attempt->record()}, founding), Learnt::learnt);

  const ChainStanding in_flight = member(1).stand(id_of(3), member(2).question());
  EXPECT_TRUE(in_flight.voted);
  EXPECT_FALSE(in_flight.acknowledges) << "it has voted out of the version it holds";
  EXPECT_EQ(in_flight.holds, 1u);
  EXPECT_TRUE(member(2).stand(id_of(1), member(0).question()).acknowledges);
  EXPECT_TRUE(member(2).stand(id_of(1), member(0).question()).records.empty()) << "the asker is ahead";

  EXPECT_EQ(ask(1, 2), Learnt::nothing_new);
  EXPECT_EQ(ask(1, 0), Learnt::learnt);
  EXPECT_EQ(nodes[1]->version(), 2u);
  const ChainStanding after = member(1).stand(id_of(1), member(0).question());
  EXPECT_FALSE(after.voted) << "the step it voted on is in its chain";
  EXPECT_TRUE(after.acknowledges);
  EXPECT_EQ(after.hash, member(0).view()->hash);
  time.pass(heartbeat);
  EXPECT_EQ(member(1).may_begin(), MayBegin::now) << "the answer that taught it the version acknowledged it too";
}

TEST_F(ClusterChainMember, OnlyTheSeatInTheListIsAcknowledgedAndOnlyByOneThatMayVote) {
  found(2);
  const ChainQuestion question = member(0).question();
  EXPECT_EQ(question.founding, founding);
  EXPECT_EQ(question.holds, 1u);
  EXPECT_EQ(question.incarnation, 1u);
  EXPECT_TRUE(member(1).stand(id_of(1), question).acknowledges);
  EXPECT_FALSE(member(1).stand(id_of(9), question).acknowledges) << "no member";
  ChainQuestion replaced = question;
  replaced.incarnation = 2;
  EXPECT_FALSE(member(1).stand(id_of(1), replaced).acknowledges) << "another incarnation";
  member(1).set_may_vote(false);
  EXPECT_FALSE(member(1).stand(id_of(1), question).acknowledges) << "restored";
}

TEST_F(ClusterChainMember, ANodeThatJoinsIsGivenTheChainOfTheFoundingItNames) {
  found(1);
  Node joiner(5, time);
  const auto ask_as_joiner = [&](const RecordHash& named) {
    const ChainQuestion question = joiner.member->question(named);
    return joiner.member->heard(id_of(1), question, time.now(), member(0).stand(id_of(5), question));
  };
  EXPECT_EQ(ask_as_joiner({}), Learnt::other_founding);
  EXPECT_EQ(ask_as_joiner(hash_record(founding_record({1}, 2))), Learnt::other_founding);
  EXPECT_EQ(joiner.version(), 0u);
  const ChainQuestion of_nothing = member(0).question();
  EXPECT_EQ(member(0).heard(id_of(5), of_nothing, time.now(), joiner.member->stand(id_of(1), of_nothing)), Learnt::other_founding);
  EXPECT_EQ(ask_as_joiner(founding), Learnt::learnt);
  EXPECT_EQ(joiner.member->view()->hash, member(0).view()->hash);
  EXPECT_EQ(joiner.member->question(RecordHash{}).founding, founding) << "it asks about its own from now on";
}

TEST_F(ClusterChainMember, TwoChainsOfOneFoundingAreToldApartWhicheverIsLonger) {
  found(2);
  const auto next = [this](size_t place, const StampedChange& change) {
    const auto view = member(place).view();
    return member(place).learn(std::vector<Bytes>{link_record({.version = view->version + 1, .previous = view->hash}, encode_change(change))}, founding);
  };
  ASSERT_EQ(next(0, node_two_leaves), Learnt::learnt);
  ASSERT_EQ(next(1, {.stamp = {}, .change = LeavingChange{id_of(1)}}), Learnt::learnt);
  EXPECT_TRUE(member(1).stand(id_of(1), member(0).question()).differs);
  EXPECT_EQ(ask(0, 1), Learnt::chains_differ);
  ASSERT_EQ(next(1, node_two_leaves), Learnt::learnt);
  EXPECT_EQ(ask(0, 1), Learnt::chains_differ) << "the longer one answers";
  EXPECT_TRUE(member(1).stand(id_of(1), member(0).question()).records.empty());
  EXPECT_FALSE(member(0).stand(id_of(2), member(1).question()).differs) << "it holds nothing at the asker's version";
  EXPECT_EQ(ask(1, 0), Learnt::chains_differ) << "so the asker sees it by the hash it is told";
  EXPECT_EQ(nodes[0]->version(), 2u);
  EXPECT_EQ(nodes[1]->version(), 3u);
}

TEST_F(ClusterChainMember, AnAnswerRenewsTheLeaseFromWhenItsQuestionWasSent) {
  found(3, fence);
  EXPECT_EQ(leased(0), std::nullopt) << "one of three";
  const ChainQuestion question = member(0).question();
  const contract::TimePoint sent = time.now();
  time.pass(milliseconds(300));
  member(0).heard(id_of(2), question, sent, member(1).stand(id_of(1), question));
  EXPECT_EQ(leased(0), milliseconds(700));
  time.pass(milliseconds(700));
  EXPECT_EQ(leased(0), milliseconds(0));
  time.pass(milliseconds(1));
  EXPECT_EQ(leased(0), std::nullopt);
  ask(0, 2);
  EXPECT_EQ(leased(0), fence) << "and any deciding half gives it again";
}

TEST_F(ClusterChainMember, ItsOwnVoteOutOfAVersionEndsItsPartInTheLease) {
  found(3, fence);
  const StepAttempt attempt = half_done();
  ask(0, 1);
  EXPECT_EQ(leased(0), fence) << "a promise takes nothing away";
  time.pass(milliseconds(200));
  ASSERT_EQ(member(0).answer(attempt.ask()).said, StepSaid::accepted);
  time.pass(milliseconds(300));
  ask(0, 1);
  EXPECT_EQ(leased(0), milliseconds(700)) << "from its own vote on, one other is not enough";
  ask(0, 2);
  EXPECT_EQ(leased(0), fence) << "two others are";
}

TEST_F(ClusterChainMember, AVoteThatWasNotKeptLeavesTheLease) {
  found(3, fence);
  const StepAttempt attempt = half_done();
  nodes[0]->disk.fail_syncs_one_in(1);
  ASSERT_EQ(member(0).answer(attempt.ask()).said, StepSaid::may_not_vote);
  time.pass(milliseconds(300));
  ask(0, 1);
  EXPECT_EQ(leased(0), fence);
}

TEST_F(ClusterChainMember, ANodeStartedAgainHoldsNoLeaseUntilItIsAcknowledgedAndCountsNoVoteItGave) {
  found(3, fence);
  const StepAttempt attempt = half_done();
  ask(0, 1);
  nodes[0]->start();
  EXPECT_EQ(leased(0), std::nullopt) << "what was said to the process before it";
  ask(0, 1);
  EXPECT_EQ(leased(0), fence);

  ASSERT_EQ(member(0).answer(attempt.ask()).said, StepSaid::accepted);
  nodes[0]->start();
  ask(0, 1);
  EXPECT_EQ(leased(0), std::nullopt) << "it voted out of this version before the restart, and cannot say when";
}

TEST_F(ClusterChainMember, OnlyTheSeatTheListShowsIsLeased) {
  found(3, fence);
  all_acknowledge(2);
  EXPECT_EQ(leased(2), fence);
  const std::vector<Bytes> first = nodes[0]->log->chain().above(0);
  nodes[2]->lose(77);
  ASSERT_EQ(member(2).learn(first, founding), Learnt::learnt);
  ASSERT_TRUE(member(0).stand(id_of(3), member(2).question()).acknowledges) << "the others cannot tell";
  all_acknowledge(2);
  EXPECT_EQ(leased(2), std::nullopt) << "the disk that was seated is lost";

  all_acknowledge(1);
  EXPECT_EQ(leased(1), fence);
  const Bytes retired = link_record({.version = 2, .previous = founding}, encode_change({.stamp = {}, .change = RetiredChange{.node = id_of(2)}}));
  ASSERT_EQ(member(1).learn(std::vector<Bytes>{retired}, founding), Learnt::learnt);
  EXPECT_EQ(leased(1), std::nullopt) << "at once, on learning that it is retired";
}

TEST_F(ClusterChainMember, ASeatOfAnEarlierIncarnationIsNotLeasedToALaterOne) {
  found(1, fence);
  EXPECT_EQ(leased(0), fence) << "alone, it is its own deciding half";
  nodes[0]->incarnation = 2;
  nodes[0]->start();
  EXPECT_EQ(member(0).view()->incarnation, 2u);
  EXPECT_TRUE(member(0).view()->seated) << "the disk is the one the list seats";
  EXPECT_EQ(leased(0), std::nullopt) << "the list seats the incarnation before this one";
}

TEST_F(ClusterChainMember, ANodeThatMayNotVoteIsLeasedByTheOthersAlone) {
  found(3, fence);
  member(1).set_may_vote(false);
  ask(1, 0);
  EXPECT_EQ(leased(1), std::nullopt);
  ask(1, 2);
  EXPECT_EQ(leased(1), fence);
}

TEST_F(ClusterChainMember, TheLeaseOfTheVersionBeforeRunsOutUnlessTheNewOneIsAcknowledged) {
  found(3, fence);
  ask(0, 1);
  time.pass(milliseconds(300));
  const std::vector<Bytes> second{link_record({.version = 2, .previous = founding}, encode_change(node_two_leaves))};
  ASSERT_EQ(member(0).learn(second, founding), Learnt::learnt);
  EXPECT_EQ(leased(0), milliseconds(700)) << "learning a version costs no lease";
  time.pass(milliseconds(300));
  ASSERT_EQ(member(1).learn(second, founding), Learnt::learnt);
  ask(0, 1);
  EXPECT_EQ(leased(0), fence);
}

TEST_F(ClusterChainMember, ARecordItCannotReadLetsTheLeaseRunOut) {
  found(1, fence);
  time.pass(fence * 5);
  EXPECT_EQ(leased(0), fence) << "alone, it is its own deciding half";
  Bytes later = encode_change(node_two_leaves);
  later[0] = 200;  // a kind of a later build
  ASSERT_EQ(member(0).learn(std::vector<Bytes>{link_record({.version = 2, .previous = founding}, later)}, founding), Learnt::learnt);
  EXPECT_EQ(leased(0), fence);
  time.pass(fence);
  EXPECT_EQ(leased(0), milliseconds(0));
  time.pass(milliseconds(1));
  EXPECT_EQ(leased(0), std::nullopt);
}

TEST_F(ClusterChainMember, ALongChainIsGivenAPartAtATime) {
  found(1);
  // Three of these are more than one answer carries.
  const std::vector<std::string> spaces(6, std::string(60000, 's'));
  for (int more = 0; more < 5; ++more) {
    const auto view = member(0).view();
    const HoldChange hold{.member = {}, .system = {}, .spaces = spaces, .reason = {}, .delay = false};
    const Bytes record = link_record({.version = view->version + 1, .previous = view->hash}, encode_change({.stamp = {}, .change = hold}));
    ASSERT_EQ(member(0).learn(std::vector<Bytes>{record}, founding), Learnt::learnt);
  }
  Node joiner(5, time);
  std::vector<uint64_t> versions;
  while (joiner.version() < nodes[0]->version()) {
    const ChainQuestion question = joiner.member->question(founding);
    ASSERT_EQ(joiner.member->heard(id_of(1), question, time.now(), member(0).stand(id_of(5), question)), Learnt::learnt);
    versions.push_back(joiner.version());
  }
  EXPECT_EQ(versions, (std::vector<uint64_t>{3, 5, 6}));
  EXPECT_FALSE(joiner.member->view()->unread.has_value());
}

// The list never shows a node both seated and retired: a retirement stands for it only where it is not a member, so its
// seat's incarnation, above the one it was retired with, is the one it holds.
TEST_F(ClusterChainMember, ANodeSeatedAgainAboveItsRetirementHoldsItsSeat) {
  found(2);
  const Bytes retired = link_record({.version = 2, .previous = founding}, encode_change({.stamp = {}, .change = RetiredChange{.node = id_of(2)}}));
  const JoinedChange back{.node = id_of(2), .incarnation = 2, .systems = {}, .former_of = {}, .mark = nodes[1]->log->mark()};
  const Bytes joined = link_record({.version = 3, .previous = hash_record(retired)}, encode_change({.stamp = {}, .change = back}));
  for (const size_t place : {0u, 1u}) ASSERT_EQ(member(place).learn(std::vector<Bytes>{retired, joined}, founding), Learnt::learnt);
  const auto view = member(1).view();
  ASSERT_NE(view->list.find(id_of(2)), nullptr);
  EXPECT_EQ(std::ranges::count(view->list.retired, id_of(2), &Retired::node), 1) << "its retirement is kept";
  EXPECT_EQ(view->retired(id_of(2)), nullptr) << "a member's: none, though it was retired once";
  EXPECT_TRUE(view->seated);
  EXPECT_EQ(view->incarnation, 2u) << "its seat's";
  EXPECT_TRUE(member(1).stand(id_of(1), member(0).question()).acknowledges) << "it holds its seat";
}

TEST_F(ClusterChainMember, ARetiredNodeAndOneThatCannotReadTheListBeginNothing) {
  found(2);
  const Bytes retired = link_record({.version = 2, .previous = founding}, encode_change({.stamp = {}, .change = RetiredChange{.node = id_of(2)}}));
  for (const size_t place : {0u, 1u}) ASSERT_EQ(member(place).learn(std::vector<Bytes>{retired}, founding), Learnt::learnt);
  time.pass(heartbeat);
  EXPECT_EQ(member(0).may_begin(), MayBegin::now) << "alone in the list";
  EXPECT_EQ(member(1).may_begin(), MayBegin::not_a_member);
  EXPECT_FALSE(member(1).complete().has_value());
  EXPECT_FALSE(member(0).stand(id_of(2), member(1).question()).acknowledges);

  Bytes later = encode_change(node_two_leaves);
  later[0] = 200;  // a kind of a later build
  ASSERT_NE(member(1).view()->retired(id_of(2)), nullptr);
  EXPECT_EQ(member(1).view()->retired(id_of(2))->node, id_of(2));
  EXPECT_EQ(member(1).view()->retired(id_of(1)), nullptr) << "a member's: none";
  const Bytes unreadable = link_record({.version = 3, .previous = hash_record(retired)}, later);
  ASSERT_EQ(member(0).learn(std::vector<Bytes>{unreadable}, founding), Learnt::learnt) << "it is kept all the same";
  time.pass(heartbeat);
  EXPECT_EQ(member(0).may_begin(), MayBegin::unread);
  EXPECT_FALSE(member(0).complete().has_value());
  EXPECT_FALSE(member(0).stand(id_of(1), member(0).question()).acknowledges) << "it cannot tell whom its list shows";
  EXPECT_EQ(member(0).view()->version, 3u);
  EXPECT_EQ(member(0).view()->unread, 3u);
  EXPECT_EQ(member(0).view()->list.version, 2u);
}

}  // namespace
}  // namespace dannan::cluster
