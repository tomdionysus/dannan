//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/cluster/operator_desk.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/net/codec.h"
#include "dannan/test/fixtures/stepped_time.h"

// The operator's route, from the design's 3.12: the caller proves it can read the node's key, for one
// act at a time, and the node proves its answer.
namespace dannan::cluster {
namespace {

using contract::Fault;
using std::chrono::milliseconds;
using Came = contract::Outcome<Bytes>;

constexpr milliseconds plenty{1000};

Bytes bytes_of(const std::string& text) { return {text.begin(), text.end()}; }

class ClusterOperatorDesk : public testing::Test {
 protected:
  ClusterOperatorDesk() {
    node.bytes.back() = 7;
    desk = std::make_unique<OperatorDesk>(ports_with(key));
  }
  OperatorDesk::Ports ports_with(const crypto::Secret& secret) {
    return {.schedule = [this](milliseconds after, std::function<void()> task) { return book(after, std::move(task)); },
            .time = &time,
            .entropy = &suite.entropy,
            .mac = &suite.mac,
            .verifier = &suite.verifier,
            .node = node,
            .public_key = suite.identity.public_key(secret),
            .sign =
                [this, &secret](std::span<const uint8_t> message) {
                  ++signatures;
                  return suite.identity.sign(secret, message);
                },
            .challenge_life = milliseconds(30000)};
  }
  contract::Cancel book(milliseconds after, std::function<void()> task) {
    booked.push_back({after, std::move(task)});
    const auto place = std::prev(booked.end());
    return [place] { place->second = nullptr; };
  }
  void deadline_passes() {
    for (auto& [after, task] : booked) {
      if (task) std::exchange(task, nullptr)();
    }
  }
  // An act that answers its request with "did: " before it.
  OperatorAct echo(const std::string& name) {
    return {.name = name, .about = "Echoes.", .run = [this, name](Bytes request, contract::Deadline deadline, contract::Done<Came> done) {
              ran.push_back(name);
              given = deadline;
              Bytes answer = bytes_of("did: ");
              answer.insert(answer.end(), request.begin(), request.end());
              done(Came::success(std::move(answer)));
            }};
  }
  OperatorAsk ask_of(const System& system, const std::string& act, const std::string& request = "") {
    return {.challenge = desk->greet().challenge, .system = system, .act = act, .request = bytes_of(request), .deadline = plenty, .signature = {}};
  }
  OperatorAsk sign(OperatorAsk ask) {
    ask.signature = suite.identity.sign(key, operator_ask_text(node, ask));
    return ask;
  }
  std::shared_ptr<std::vector<OperatorReply>> serve(OperatorAsk ask) {
    auto came = std::make_shared<std::vector<OperatorReply>>();
    desk->serve(std::move(ask), io.get_executor(), [came](OperatorReply reply) { came->push_back(std::move(reply)); });
    EXPECT_TRUE(came->empty()) << "answered inline";
    return came;
  }
  void settle() {
    io.restart();
    io.poll();
  }
  OperatorReply serve_whole(OperatorAsk ask) {
    const auto came = serve(std::move(ask));
    settle();
    EXPECT_EQ(came->size(), 1u);
    return came->empty() ? OperatorReply{} : came->front();
  }
  bool proven(const Bytes& challenge, const OperatorReply& reply) const {
    return suite.verifier.verify(suite.identity.public_key(key), operator_reply_text(node, challenge, reply), reply.signature);
  }

  boost::asio::io_context io;
  test::SteppedTime time;
  crypto::openssl::StandardSuite standard;
  const crypto::Suite& suite = standard.suite();
  crypto::Secret key = suite.identity.generate();
  NodeId node;
  std::list<std::pair<milliseconds, std::function<void()>>> booked;
  std::vector<std::string> ran;
  // How often the desk entered its signing port.
  int signatures = 0;
  contract::Deadline given{0};
  std::unique_ptr<OperatorDesk> desk;
};

TEST_F(ClusterOperatorDesk, AnActSignedWithTheNodesKeyIsRunAndItsAnswerProven) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  EXPECT_EQ(desk->greet().node, node);
  const OperatorAsk ask = sign(ask_of("dagda", "start", "now"));
  const OperatorReply reply = serve_whole(ask);
  EXPECT_EQ(reply.fault, Fault::none) << reply.message;
  EXPECT_EQ(reply.value, bytes_of("did: now"));
  EXPECT_EQ(given, plenty);
  EXPECT_TRUE(proven(ask.challenge, reply));
  EXPECT_FALSE(proven(desk->greet().challenge, reply));
}

TEST_F(ClusterOperatorDesk, AnotherKeysSignatureRunsNothing) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  OperatorAsk ask = ask_of("dagda", "start");
  ask.signature = suite.identity.sign(suite.identity.generate(), operator_ask_text(node, ask));
  const OperatorReply reply = serve_whole(ask);
  EXPECT_EQ(reply.fault, Fault::refused);
  EXPECT_NE(reply.message.find("this node's key"), std::string::npos) << reply.message;
  EXPECT_TRUE(ran.empty());
  EXPECT_TRUE(proven(ask.challenge, reply));
}

TEST_F(ClusterOperatorDesk, ASignatureIsGoodForThatOneActAlone) {
  const auto withdraw = desk->add("dagda", {echo("start"), echo("stop")}, io.get_executor());
  const auto other = desk->add("lir", {echo("start")}, io.get_executor());
  const std::vector<std::function<void(OperatorAsk&)>> changes{
      [](OperatorAsk& ask) { ask.act = "stop"; },
      [](OperatorAsk& ask) { ask.system = "lir"; },
      [](OperatorAsk& ask) { ask.request.push_back(1); },
      [](OperatorAsk& ask) { ask.deadline += milliseconds(1); },
      [this](OperatorAsk& ask) { ask.challenge = desk->greet().challenge; },
  };
  for (size_t each = 0; each < changes.size(); ++each) {
    OperatorAsk ask = sign(ask_of("dagda", "start", "now"));
    changes[each](ask);
    EXPECT_EQ(serve_whole(ask).fault, Fault::refused) << each;
  }
  // The same words signed for another node.
  OperatorAsk ask = ask_of("dagda", "start", "now");
  NodeId elsewhere = node;
  elsewhere.bytes.back() = 8;
  ask.signature = suite.identity.sign(key, operator_ask_text(elsewhere, ask));
  EXPECT_EQ(serve_whole(ask).fault, Fault::refused);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, AnAnswersSignatureIsNeverAnAsks) {
  const OperatorAsk ask = ask_of("dagda", "start");
  // By what stands before the node's id, whatever follows it.
  const auto kind = [this](const Bytes& text) { return Bytes(text.begin(), std::ranges::search(text, node.bytes).begin()); };
  const Bytes asks = kind(operator_ask_text(node, ask));
  const Bytes answers = kind(operator_reply_text(node, ask.challenge, {}));
  EXPECT_FALSE(asks.empty());
  EXPECT_NE(asks, answers);
}

TEST_F(ClusterOperatorDesk, AChallengeIsGoodOnce) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  const OperatorAsk ask = sign(ask_of("dagda", "start"));
  EXPECT_EQ(serve_whole(ask).fault, Fault::none);
  // Remembered to the end of its life, whatever else is asked meanwhile.
  time.advance(milliseconds(29999));
  EXPECT_EQ(serve_whole(sign(ask_of("dagda", "start"))).fault, Fault::none);
  const OperatorReply again = serve_whole(ask);
  EXPECT_EQ(again.fault, Fault::refused);
  EXPECT_NE(again.message.find("has been used"), std::string::npos) << again.message;
  EXPECT_EQ(ran.size(), 2u);
}

TEST_F(ClusterOperatorDesk, AnUnprovenAskDoesNotSpendItsChallenge) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  OperatorAsk ask = ask_of("dagda", "start");
  EXPECT_EQ(serve_whole(ask).fault, Fault::refused);
  EXPECT_EQ(serve_whole(sign(ask)).fault, Fault::none);
}

TEST_F(ClusterOperatorDesk, AChallengeEndsWithItsTime) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  const OperatorAsk ask = sign(ask_of("dagda", "start"));
  time.advance(milliseconds(30001));
  const OperatorReply reply = serve_whole(ask);
  EXPECT_EQ(reply.fault, Fault::refused);
  EXPECT_NE(reply.message.find("too old"), std::string::npos) << reply.message;
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, AChallengeThisDeskDidNotGiveIsRefused) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  // From the node's run before this one: the same key, another desk.
  OperatorDesk before(ports_with(key));
  OperatorAsk ask = ask_of("dagda", "start");
  ask.challenge = before.greet().challenge;
  EXPECT_EQ(serve_whole(sign(ask)).fault, Fault::refused);
  ask.challenge = {};
  EXPECT_EQ(serve_whole(sign(ask)).fault, Fault::refused);
  ask.challenge = Bytes(24, 0);
  EXPECT_EQ(serve_whole(sign(ask)).fault, Fault::refused);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, NoTwoChallengesAreAlike) { EXPECT_NE(desk->greet().challenge, desk->greet().challenge); }

TEST_F(ClusterOperatorDesk, AnActNobodyRegisteredIsNotFound) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  const OperatorReply reply = serve_whole(sign(ask_of("dagda", "stop")));
  EXPECT_EQ(reply.fault, Fault::not_found);
  EXPECT_NE(reply.message.find("'stop' of dagda"), std::string::npos) << reply.message;
  EXPECT_EQ(serve_whole(sign(ask_of("", "start"))).fault, Fault::not_found);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, AnActWithNoTimeIsInvalid) {
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  OperatorAsk ask = ask_of("dagda", "start");
  ask.deadline = milliseconds(0);
  EXPECT_EQ(serve_whole(sign(ask)).fault, Fault::invalid);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, AnActPastItsDeadlineIsAnsweredAsNotKnown) {
  contract::Done<Came> late;
  const auto withdraw =
      desk->add("dagda", {{.name = "slow", .about = "", .run = [&late](Bytes, contract::Deadline, contract::Done<Came> done) { late = std::move(done); }}},
                io.get_executor());
  const OperatorAsk ask = sign(ask_of("dagda", "slow"));
  const auto came = serve(ask);
  settle();
  EXPECT_TRUE(came->empty());
  ASSERT_TRUE(late);
  ASSERT_EQ(booked.size(), 1u);
  EXPECT_EQ(booked.front().first, plenty);
  deadline_passes();
  settle();
  ASSERT_EQ(came->size(), 1u);
  EXPECT_EQ(came->front().fault, Fault::timed_out);
  EXPECT_NE(came->front().message.find("may yet happen"), std::string::npos) << came->front().message;
  EXPECT_TRUE(proven(ask.challenge, came->front()));
  late(Came::success({}));
  settle();
  EXPECT_EQ(came->size(), 1u);
}

TEST_F(ClusterOperatorDesk, AnActAnsweredBeforeItBeganIsNotRun) {
  boost::asio::io_context host;
  const auto withdraw = desk->add("dagda", {echo("start")}, host.get_executor());
  const auto came = serve(sign(ask_of("dagda", "start")));
  deadline_passes();
  host.poll();
  settle();
  ASSERT_EQ(came->size(), 1u);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorDesk, AnActsOwnFaultAndEvidenceAreGivenOn) {
  const auto withdraw =
      desk->add("dagda",
                {{.name = "no",
                  .about = "",
                  .run = [](Bytes, contract::Deadline, contract::Done<Came> done) { done(Came::failure(Fault::conflict, "not now", bytes_of("why"))); }},
                 {.name = "throws", .about = "", .run = [](Bytes, contract::Deadline, contract::Done<Came>) { throw std::runtime_error("broke"); }}},
                io.get_executor());
  const OperatorReply no = serve_whole(sign(ask_of("dagda", "no")));
  EXPECT_EQ(no.fault, Fault::conflict);
  EXPECT_EQ(no.message, "not now");
  EXPECT_EQ(no.value, bytes_of("why"));
  const OperatorReply thrown = serve_whole(sign(ask_of("dagda", "throws")));
  EXPECT_EQ(thrown.fault, Fault::failed);
  EXPECT_NE(thrown.message.find("broke"), std::string::npos) << thrown.message;
}

TEST_F(ClusterOperatorDesk, AnActRunsOnItsOwnersExecutor) {
  boost::asio::io_context host;
  const auto withdraw = desk->add("dagda", {echo("start")}, host.get_executor());
  const auto came = serve(sign(ask_of("dagda", "start")));
  settle();
  EXPECT_TRUE(ran.empty());
  host.poll();
  EXPECT_EQ(ran.size(), 1u);
  settle();
  EXPECT_EQ(came->size(), 1u);
}

TEST_F(ClusterOperatorDesk, TheActsAreListedToTheOperatorOnly) {
  const auto own = desk->add("", {echo("found_here")}, io.get_executor());
  const auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  EXPECT_EQ(serve_whole(ask_of("", list_acts)).fault, Fault::refused);
  const OperatorReply reply = serve_whole(sign(ask_of("", list_acts)));
  ASSERT_EQ(reply.fault, Fault::none) << reply.message;
  const std::vector<ListedAct> acts = decode_listed_acts(reply.value);
  ASSERT_EQ(acts.size(), 3u);
  EXPECT_EQ(acts[0].name, list_acts);
  EXPECT_EQ(acts[1], (ListedAct{.system = "", .name = "found_here", .about = "Echoes."}));
  EXPECT_EQ(acts[2], (ListedAct{.system = "dagda", .name = "start", .about = "Echoes."}));
}

TEST_F(ClusterOperatorDesk, AWithdrawnActIsGoneAndItsReplacementStays) {
  const auto first = desk->add("dagda", {echo("start"), echo("stop")}, io.get_executor());
  OperatorAct second = echo("start");
  second.about = "The second.";
  const auto withdraw = desk->add("dagda", {second}, io.get_executor());
  first();
  EXPECT_EQ(serve_whole(sign(ask_of("dagda", "stop"))).fault, Fault::not_found);
  EXPECT_EQ(serve_whole(sign(ask_of("dagda", "start"))).fault, Fault::none);
  // A request in hand is still answered.
  const auto came = serve(sign(ask_of("dagda", "start")));
  withdraw();
  settle();
  ASSERT_EQ(came->size(), 1u);
  EXPECT_EQ(came->front().fault, Fault::none);
  EXPECT_EQ(serve_whole(sign(ask_of("dagda", "start"))).fault, Fault::not_found);
  // Nothing to withdraw from.
  const auto after = desk->add("dagda", {echo("start")}, io.get_executor());
  desk.reset();
  after();
}

TEST_F(ClusterOperatorDesk, AnActThatCannotBeRunIsRefusedWhenItIsAdded) {
  EXPECT_THROW((void)desk->add("dagda", {{.name = "", .about = "", .run = echo("x").run}}, io.get_executor()), std::invalid_argument);
  EXPECT_THROW((void)desk->add("dagda", {{.name = "x", .about = "", .run = {}}}, io.get_executor()), std::invalid_argument);
  EXPECT_THROW((void)desk->add("", {echo(list_acts)}, io.get_executor()), std::invalid_argument);
  EXPECT_NO_THROW((void)desk->add("dagda", {echo(list_acts)}, io.get_executor()));
}

TEST_F(ClusterOperatorDesk, TheWireFormsReadBackAndRefuseWhatTheyAreNot) {
  const OperatorGreeting greeting = desk->greet();
  EXPECT_EQ(decode_operator_greeting(encode_operator_greeting(greeting)), greeting);
  const OperatorAsk ask = sign(ask_of("dagda", "start", "now"));
  EXPECT_EQ(decode_operator_ask(encode_operator_ask(ask)), ask);
  const OperatorReply reply{.fault = Fault::cancelled, .message = "m", .value = {1, 2}, .signature = {3}};
  EXPECT_EQ(decode_operator_reply(encode_operator_reply(reply)), reply);

  Bytes other = encode_operator_ask(ask);
  other[0] = 2;
  EXPECT_THROW((void)decode_operator_ask(other), net::DecodeError);
  Bytes longer = encode_operator_greeting(greeting);
  longer.push_back(0);
  EXPECT_THROW((void)decode_operator_greeting(longer), net::DecodeError);
  Bytes fault = encode_operator_reply(reply);
  fault[1] = 10;
  EXPECT_THROW((void)decode_operator_reply(fault), net::DecodeError);
  EXPECT_THROW((void)decode_listed_acts(Bytes{1, 0, 0, 0, 1}), net::DecodeError);
}

// The owner withdraws its acts and is done (Node::stop): a step already queued reaches neither the act nor the
// node's key, and the caller is still answered.
TEST_F(ClusterOperatorDesk, AStepQueuedReachesNothingOnceItsOwnerIsDone) {
  auto withdraw = desk->add("dagda", {echo("start")}, io.get_executor());
  const auto came = serve(sign(ask_of("dagda", "start", "now")));
  withdraw();
  EXPECT_EQ(desk->stop(), contract::StepGate::Stopped::idle);
  desk.reset();
  settle();
  EXPECT_TRUE(ran.empty()) << "a step queued before its owner was done ran the act after";
  EXPECT_EQ(signatures, 0) << "a step queued before its owner was done entered the node's key after";
  ASSERT_EQ(came->size(), 1u) << "the caller is answered";
  EXPECT_EQ(came->front().fault, Fault::unavailable);
  EXPECT_TRUE(came->front().signature.empty()) << "unsigned: signing would enter the node's key";
}

// An act begun before the stop whose deadline passes after it: the timeout's answer enters no key either.
TEST_F(ClusterOperatorDesk, ATimeoutAnsweredAfterItsOwnerIsDoneEntersNoKey) {
  std::vector<contract::Done<Came>> held;
  auto withdraw = desk->add(
      "dagda",
      {{.name = "hang", .about = "Never answers.", .run = [&held](Bytes, contract::Deadline, contract::Done<Came> done) { held.push_back(std::move(done)); }}},
      io.get_executor());
  const auto came = serve(sign(ask_of("dagda", "hang")));
  settle();
  ASSERT_EQ(held.size(), 1u) << "the act was begun before the stop";
  withdraw();
  EXPECT_EQ(desk->stop(), contract::StepGate::Stopped::idle);
  desk.reset();
  deadline_passes();
  settle();
  EXPECT_EQ(signatures, 0) << "a timeout answered after its owner was done entered the node's key";
  ASSERT_EQ(came->size(), 1u) << "the caller is answered";
  EXPECT_EQ(came->front().fault, Fault::unavailable);
  EXPECT_TRUE(came->front().signature.empty());
}

}  // namespace
}  // namespace dannan::cluster
