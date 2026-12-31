//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/cluster/operator_acts.h"
#include "dannan/cluster/operator_caller.h"
#include "dannan/cluster/operator_route.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/http/client.h"
#include "dannan/net/codec.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/stepped_time.h"

// The operator's route, from the design's 3.12: what an act carries, what the asking half believes, and
// the two over a real connection.
namespace dannan::cluster {
namespace {

using contract::Fault;
using contract::Outcome;
using std::chrono::milliseconds;
using namespace std::chrono_literals;

Bytes bytes_of(const std::string& text) { return {text.begin(), text.end()}; }
std::string text_of(const Bytes& bytes) { return {bytes.begin(), bytes.end()}; }

NodeId node_of(uint8_t number) {
  NodeId id;
  id.bytes.back() = number;
  return id;
}

// Every byte string shorter than a good one, one longer, and one of another version, is refused.
template <typename Decode>
void only_whole(const Bytes& good, Decode decode) {
  for (size_t size = 0; size < good.size(); ++size)
    EXPECT_THROW(decode(std::span<const uint8_t>(good.data(), size)), net::DecodeError) << size << " bytes of " << good.size();
  Bytes longer = good;
  longer.push_back(0);
  EXPECT_THROW(decode(longer), net::DecodeError);
  Bytes other = good;
  other.front() = 2;
  EXPECT_THROW(decode(other), net::DecodeError);
}

Found a_found() {
  Found found;
  found.result = FoundResult::part_way;
  found.refusal = {.reason = last_reason, .names = "a peer", .time_left = 1500ms};
  found.founding.id = "this";
  found.founding.generation = 3;
  found.founding.made_over = Ancestor{.id = "before", .generation = 2, .made_out_of = 9};
  found.founding.ancestors = {{.id = "before", .generation = 2, .made_out_of = 9}, {.id = "first", .generation = 1, .made_out_of = 0}};
  found.founding.former_missing = {{.node = node_of(4), .of = "before"}};
  found.cause = MemberCause::back_from_away;
  found.record = bytes_of("record 1");
  found.adopted = {node_of(1), node_of(2)};
  found.not_in_reach = {node_of(3)};
  found.warnings = {"one", "two"};
  return found;
}

TEST(ClusterOperatorActs, AFoundingsAnswerComesBackWhole) {
  const Bytes sent = encode_found(a_found());
  const Found came = decode_found(sent);
  EXPECT_EQ(came.result, FoundResult::part_way);
  EXPECT_EQ(came.refusal.reason, last_reason);
  EXPECT_EQ(came.refusal.names, "a peer");
  EXPECT_EQ(came.refusal.time_left, 1500ms);
  EXPECT_EQ(came.founding, a_found().founding);
  EXPECT_EQ(came.cause, MemberCause::back_from_away);
  EXPECT_EQ(came.record, bytes_of("record 1"));
  EXPECT_EQ(came.adopted, (std::vector<NodeId>{node_of(1), node_of(2)}));
  EXPECT_EQ(came.not_in_reach, (std::vector<NodeId>{node_of(3)}));
  EXPECT_EQ(came.warnings, (std::vector<std::string>{"one", "two"}));
  EXPECT_EQ(encode_found(came), sent);
  only_whole(sent, decode_found);
}

TEST(ClusterOperatorActs, AnActsAnswerComesBackWhole) {
  Acted acted;
  acted.result = Result::not_known;
  acted.refusal = {.reason = last_reason, .names = "a member", .time_left = 20ms};
  acted.version = 1ull << 40;
  acted.warnings = {"mind"};
  const Bytes sent = encode_acted(acted);
  const Acted came = decode_acted(sent);
  EXPECT_EQ(came.result, Result::not_known);
  EXPECT_EQ(came.refusal.reason, last_reason);
  EXPECT_EQ(came.refusal.names, "a member");
  EXPECT_EQ(came.refusal.time_left, 20ms);
  EXPECT_EQ(came.version, 1ull << 40);
  EXPECT_EQ(came.warnings, (std::vector<std::string>{"mind"}));
  only_whole(sent, decode_acted);
}

TEST(ClusterOperatorActs, AnEndAReasonOrACauseThisBuildDoesNotKnowIsRefused) {
  // The version, the end, then the reason.
  Bytes acted = encode_acted({});
  acted[1] = static_cast<uint8_t>(Result::not_known) + 1;
  EXPECT_THROW(decode_acted(acted), net::DecodeError);
  acted = encode_acted({});
  acted[2] = static_cast<uint8_t>(last_reason) + 1;
  EXPECT_THROW(decode_acted(acted), net::DecodeError);
  Bytes found = encode_found({});
  found[1] = static_cast<uint8_t>(FoundResult::not_known) + 1;
  EXPECT_THROW(decode_found(found), net::DecodeError);
  // The cause stands before four empty lists, of four bytes each.
  found = encode_found({});
  found[found.size() - 17] = static_cast<uint8_t>(MemberCause::back_from_away) + 1;
  EXPECT_THROW(decode_found(found), net::DecodeError);
}

TEST(ClusterOperatorActs, WhatAnActIsAskedWithComesBackWhole) {
  FoundAgain again;
  again.going_on = {node_of(1), node_of(2)};
  again.spaces = {{.domain = "mail", .space = "a", .kind = "newest"}, {.domain = "calls", .space = std::nullopt, .kind = ""}};
  again.keep_objects_for = std::chrono::hours(24);
  again.record = bytes_of("record 1");
  const FoundAgain came = decode_found_again(encode_terms(again));
  EXPECT_EQ(came.going_on, again.going_on);
  ASSERT_EQ(came.spaces.size(), 2u);
  EXPECT_EQ(came.spaces[0].domain, "mail");
  EXPECT_EQ(came.spaces[0].space, "a");
  EXPECT_EQ(came.spaces[0].kind, "newest");
  EXPECT_EQ(came.spaces[1].domain, "calls");
  EXPECT_FALSE(came.spaces[1].space);
  EXPECT_EQ(came.keep_objects_for, again.keep_objects_for);
  EXPECT_EQ(came.record, again.record);
  only_whole(encode_terms(again), decode_found_again);
  const FoundAgain bare = decode_found_again(encode_terms(FoundAgain{}));
  EXPECT_FALSE(bare.keep_objects_for);
  EXPECT_FALSE(bare.record);

  const JoinTerms join{.address = "192.0.2.1:7000", .leave_first = true};
  EXPECT_EQ(decode_join_terms(encode_terms(join)), join);
  only_whole(encode_terms(join), decode_join_terms);
  Bytes neither = encode_terms(join);
  neither.back() = 2;
  EXPECT_THROW(decode_join_terms(neither), net::DecodeError);
  const GoneTerms gone{.member = node_of(5)};
  EXPECT_EQ(decode_gone_terms(encode_terms(gone)), gone);
  only_whole(encode_terms(gone), decode_gone_terms);
  const StoreTerms store{.system = "dagda", .directory = "/var/lib/x"};
  EXPECT_EQ(decode_store_terms(encode_terms(store)), store);
  only_whole(encode_terms(store), decode_store_terms);
  const HoldTerms hold{.hold_version = 12, .member = node_of(6)};
  EXPECT_EQ(decode_hold_terms(encode_terms(hold)), hold);
  only_whole(encode_terms(hold), decode_hold_terms);
  EXPECT_FALSE(decode_hold_terms(encode_terms(HoldTerms{.hold_version = 1, .member = std::nullopt})).member);
  const KeepTerms keep{.time = std::chrono::seconds(90)};
  EXPECT_EQ(decode_keep_terms(encode_terms(keep)), keep);
  only_whole(encode_terms(keep), decode_keep_terms);
}

// What stands between the caller and the desk: it serves as the route does, and may alter either answer.
class Between final : public http::Requester {
 public:
  explicit Between(boost::asio::io_context& io) : _io(io) {}
  using Came = Outcome<http::ClientResponse>;

  void send(http::ClientRequest request, milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Came)> done) override {
    sent.push_back({request.method, request.url, deadline});
    if (request.method == http::Verb::get) {
      if (before_greeting) before_greeting();
      Came came = answer(encode_operator_greeting(desk->greet()));
      if (greeting) greeting(came);
      boost::asio::post(executor, [came, done] { done(came); });
      return;
    }
    const Bytes body = bytes_of(request.body);
    asked = decode_operator_ask(body);
    desk->serve(*asked, _io.get_executor(), [this, executor, done](const OperatorReply& reply) {
      Came came = answer(encode_operator_reply(reply));
      if (replied) replied(came);
      boost::asio::post(executor, [came, done] { done(came); });
    });
  }
  static Came answer(const Bytes& bytes) {
    http::ClientResponse response;
    response.status = 200;
    response.body = text_of(bytes);
    return Came::success(std::move(response));
  }

  struct Sent {
    http::Verb method;
    std::string url;
    milliseconds deadline;
  };
  OperatorDesk* desk = nullptr;
  std::vector<Sent> sent;
  std::optional<OperatorAsk> asked;
  std::function<void()> before_greeting;
  std::function<void(Came&)> greeting;
  std::function<void(Came&)> replied;

 private:
  boost::asio::io_context& _io;
};

class ClusterOperatorCaller : public testing::Test {
 protected:
  ClusterOperatorCaller() {
    desk = std::make_unique<OperatorDesk>(OperatorDesk::Ports{.schedule = [](milliseconds, std::function<void()>) { return contract::Cancel([] {}); },
                                                              .time = &time,
                                                              .entropy = &suite.entropy,
                                                              .mac = &suite.mac,
                                                              .verifier = &suite.verifier,
                                                              .node = node_of(7),
                                                              .public_key = suite.identity.public_key(key),
                                                              .sign = signing(),
                                                              .challenge_life = 30s});
    between.desk = desk.get();
    caller = std::make_unique<OperatorCaller>(ports());
  }
  std::function<Bytes(std::span<const uint8_t>)> signing() {
    return [this](std::span<const uint8_t> message) { return suite.identity.sign(key, message); };
  }
  OperatorCaller::Ports ports() {
    return {.http = &between,
            .time = &time,
            .verifier = &suite.verifier,
            .url = "http://127.0.0.1:7001",
            .public_key = suite.identity.public_key(key),
            .sign = signing()};
  }
  // The act answers with `fault` and `value`, whatever it is asked.
  void answers(const System& system, const std::string& name, Outcome<Bytes> answer) {
    withdraw.push_back(desk->add(system,
                                 {{.name = name,
                                   .about = "As told.",
                                   .run =
                                       [this, name, answer](Bytes request, contract::Deadline, contract::Done<Outcome<Bytes>> done) {
                                         ran.push_back(name);
                                         given = std::move(request);
                                         done(answer);
                                       }}},
                                 io.get_executor()));
  }
  template <typename T, typename Ask>
  Outcome<T> come(Ask ask) {
    std::vector<Outcome<T>> came;
    ask([&came](Outcome<T> out) { came.push_back(std::move(out)); });
    EXPECT_TRUE(came.empty()) << "answered inline";
    io.restart();
    io.poll();
    EXPECT_EQ(came.size(), 1u);
    return came.empty() ? Outcome<T>::failure(Fault::failed, "no answer") : came.front();
  }
  Outcome<Bytes> host_act(const std::string& name = "start", const std::string& request = "now") {
    return come<Bytes>([&](auto done) { caller->run_host_act("dagda", name, bytes_of(request), 1000ms, io.get_executor(), done); });
  }
  Outcome<Found> found_here() {
    return come<Found>([&](auto done) { caller->found_here(1000ms, io.get_executor(), done); });
  }
  Outcome<Acted> make_new() {
    return come<Acted>([&](auto done) { caller->make_new(1000ms, io.get_executor(), done); });
  }

  boost::asio::io_context io;
  test::SteppedTime time;
  crypto::openssl::StandardSuite standard;
  const crypto::Suite& suite = standard.suite();
  crypto::Secret key = suite.identity.generate();
  Between between{io};
  std::vector<std::string> ran;
  Bytes given;
  std::unique_ptr<OperatorDesk> desk;
  std::vector<contract::Cancel> withdraw;
  std::unique_ptr<OperatorCaller> caller;
};

TEST_F(ClusterOperatorCaller, AHostsActIsRunWithItsBytesAndAnswersWithItsOwn) {
  answers("dagda", "start", Outcome<Bytes>::success(bytes_of("done")));
  const auto came = host_act();
  ASSERT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value, bytes_of("done"));
  EXPECT_EQ(given, bytes_of("now"));
  ASSERT_EQ(between.sent.size(), 2u);
  EXPECT_EQ(between.sent[0].url, "http://127.0.0.1:7001/dannan/operator/1");
  EXPECT_EQ(between.sent[1].url, between.sent[0].url);
  // The node answers before the caller gives up on it.
  EXPECT_LT(between.asked->deadline, between.sent[1].deadline);
  EXPECT_EQ(between.asked->deadline, 900ms);
}

TEST_F(ClusterOperatorCaller, AnActNobodyRegisteredIsNotFound) { EXPECT_EQ(host_act("nothing").fault, Fault::not_found); }

TEST_F(ClusterOperatorCaller, EveryActIsListed) {
  answers("dagda", "start", Outcome<Bytes>::success({}));
  const auto came = come<std::vector<ListedAct>>([&](auto done) { caller->list(1000ms, io.get_executor(), done); });
  ASSERT_TRUE(came.ok()) << came.message;
  bool listed = false;
  for (const ListedAct& act : came.value) listed = listed || (act.system == "dagda" && act.name == "start" && act.about == "As told.");
  EXPECT_TRUE(listed);
}

TEST_F(ClusterOperatorCaller, EachOfDannansActsIsAskedByItsNameWithItsTerms) {
  const Bytes found = encode_found(a_found());
  const Bytes acted = encode_acted({.result = Result::applied, .refusal = {}, .version = 8, .warnings = {}});
  for (const char* name : {acts::found_here, acts::found_again, acts::join}) answers("", name, Outcome<Bytes>::success(found));
  for (const char* name : {acts::declare_gone, acts::start_without_lost, acts::declare_store_lost, acts::end_hold, acts::make_new, acts::keep_objects_for,
                           acts::stand_as_restored})
    answers("", name, Outcome<Bytes>::success(acted));
  const auto executor = io.get_executor();
  const auto founds = [&](const char* name, auto ask) {
    const auto came = come<Found>(ask);
    EXPECT_TRUE(came.ok()) << name << ": " << came.message;
    EXPECT_EQ(encode_found(came.value), found) << name;
    EXPECT_EQ(ran.back(), name);
  };
  const auto acts_done = [&](const char* name, auto ask) {
    const auto came = come<Acted>(ask);
    EXPECT_TRUE(came.ok()) << name << ": " << came.message;
    EXPECT_EQ(came.value.version, 8u) << name;
    EXPECT_EQ(ran.back(), name);
  };
  founds(acts::found_here, [&](auto done) { caller->found_here(1s, executor, done); });
  EXPECT_TRUE(given.empty());
  FoundAgain again;
  again.going_on = {node_of(2)};
  founds(acts::found_again, [&](auto done) { caller->found_again(again, 1s, executor, done); });
  EXPECT_EQ(decode_found_again(given).going_on, again.going_on);
  founds(acts::join, [&](auto done) { caller->join("192.0.2.1:7000", true, 1s, executor, done); });
  EXPECT_EQ(decode_join_terms(given), (JoinTerms{.address = "192.0.2.1:7000", .leave_first = true}));
  acts_done(acts::declare_gone, [&](auto done) { caller->declare_gone(node_of(3), 1s, executor, done); });
  EXPECT_EQ(decode_gone_terms(given).member, node_of(3));
  acts_done(acts::start_without_lost, [&](auto done) { caller->start_without_lost("dagda", 1s, executor, done); });
  EXPECT_EQ(decode_store_terms(given), (StoreTerms{.system = "dagda", .directory = ""}));
  acts_done(acts::declare_store_lost, [&](auto done) { caller->declare_store_lost("dagda", "/x", 1s, executor, done); });
  EXPECT_EQ(decode_store_terms(given), (StoreTerms{.system = "dagda", .directory = "/x"}));
  acts_done(acts::end_hold, [&](auto done) { caller->end_hold(4, node_of(1), 1s, executor, done); });
  EXPECT_EQ(decode_hold_terms(given), (HoldTerms{.hold_version = 4, .member = node_of(1)}));
  acts_done(acts::make_new, [&](auto done) { caller->make_new(1s, executor, done); });
  EXPECT_TRUE(given.empty());
  acts_done(acts::keep_objects_for, [&](auto done) { caller->keep_objects_for(60s, 1s, executor, done); });
  EXPECT_EQ(decode_keep_terms(given).time, 60s);
  acts_done(acts::stand_as_restored, [&](auto done) { caller->stand_as_restored(1s, executor, done); });
  EXPECT_TRUE(given.empty());
}

TEST_F(ClusterOperatorCaller, WhereNoNodeGreetsNothingWasStarted) {
  answers("dagda", "start", Outcome<Bytes>::success({}));
  const std::vector<std::function<void(Between::Came&)>> ways = {
      [](Between::Came& came) { came = Between::Came::failure(Fault::unavailable, "refused"); },
      // A slow port is no different: the act was not sent.
      [](Between::Came& came) { came = Between::Came::failure(Fault::timed_out, "slow"); },
      [](Between::Came& came) { came.value.status = 404; },
      [](Between::Came& came) { came.value.body = "hello"; },
  };
  for (size_t way = 0; way < ways.size(); ++way) {
    between.greeting = ways[way];
    const auto came = host_act();
    EXPECT_EQ(came.fault, Fault::unavailable) << way << ": " << came.message;
    EXPECT_NE(came.message.find("nothing was asked"), std::string::npos) << came.message;
  }
  EXPECT_TRUE(ran.empty());
  EXPECT_EQ(found_here().value.result, FoundResult::refused);
  EXPECT_EQ(make_new().value.result, Result::refused);
}

TEST_F(ClusterOperatorCaller, ADeadlineSpentOnTheGreetingAsksNothing) {
  answers("dagda", "start", Outcome<Bytes>::success({}));
  between.before_greeting = [this] { time.advance(1000ms); };
  EXPECT_EQ(host_act().fault, Fault::unavailable);
  EXPECT_EQ(between.sent.size(), 1u);
  EXPECT_TRUE(ran.empty());
}

TEST_F(ClusterOperatorCaller, TheTimeTheGreetingTookIsNotGivenTwice) {
  answers("dagda", "start", Outcome<Bytes>::success({}));
  between.before_greeting = [this] { time.advance(400ms); };
  EXPECT_TRUE(host_act().ok());
  EXPECT_EQ(between.sent[1].deadline, 600ms);
  EXPECT_EQ(between.asked->deadline, 540ms);
}

TEST_F(ClusterOperatorCaller, AKeyThatCannotSignAsksNothing) {
  auto broken = ports();
  broken.sign = [](std::span<const uint8_t>) -> Bytes { throw std::runtime_error("no key"); };
  caller = std::make_unique<OperatorCaller>(std::move(broken));
  const auto came = host_act();
  EXPECT_EQ(came.fault, Fault::unavailable);
  EXPECT_NE(came.message.find("no key"), std::string::npos) << came.message;
  EXPECT_EQ(between.sent.size(), 1u);
}

TEST_F(ClusterOperatorCaller, AnAnswerTheNodeDidNotProveNeverSaysThatNothingHappened) {
  answers("dagda", "start", Outcome<Bytes>::success(bytes_of("done")));
  const auto another = suite.identity.generate();
  const std::vector<std::function<void(Between::Came&)>> ways = {
      [](Between::Came& came) { came = Between::Came::failure(Fault::unavailable, "cut"); },
      [](Between::Came& came) { came.value.status = 503; },
      [](Between::Came& came) { came.value.body = "nonsense"; },
      // Another process says that it was refused, signed with a key of its own.
      [&](Between::Came& came) {
        OperatorReply forged{.fault = Fault::refused, .message = "no", .value = {}, .signature = {}};
        forged.signature = suite.identity.sign(another, operator_reply_text(node_of(7), between.asked->challenge, forged));
        came = Between::answer(encode_operator_reply(forged));
      },
      // The node's own word, altered on the way.
      [](Between::Came& came) {
        OperatorReply reply = decode_operator_reply(bytes_of(came.value.body));
        reply.fault = Fault::refused;
        came = Between::answer(encode_operator_reply(reply));
      },
      // The node's own word on another challenge.
      [&](Between::Came& came) {
        OperatorReply old{.fault = Fault::refused, .message = "no", .value = {}, .signature = {}};
        old.signature = suite.identity.sign(key, operator_reply_text(node_of(7), bytes_of("before"), old));
        came = Between::answer(encode_operator_reply(old));
      },
  };
  for (size_t way = 0; way < ways.size(); ++way) {
    between.replied = ways[way];
    const auto came = host_act();
    EXPECT_EQ(came.fault, Fault::timed_out) << way << ": " << came.message;
    EXPECT_NE(came.message.find("may have happened"), std::string::npos) << came.message;
    EXPECT_TRUE(came.value.empty()) << way;
  }
  EXPECT_EQ(ran.size(), ways.size());
  EXPECT_EQ(found_here().value.result, FoundResult::not_known);
  EXPECT_EQ(make_new().value.result, Result::not_known);
}

// A stopped node's desk answers unsigned: read as not known, its words quoted, bounded and escaped, never vouched for.
TEST_F(ClusterOperatorCaller, AnUnsignedAnswerIsReadAsUnverifiedNotAsForged) {
  answers("dagda", "start", Outcome<Bytes>::success(bytes_of("done")));
  const std::string said = "this node is stopping\n\\" + std::string(300, 'z');
  between.replied = [&](Between::Came& came) {
    came = Between::answer(encode_operator_reply({.fault = Fault::unavailable, .message = said, .value = {}, .signature = {}}));
  };
  const auto came = host_act();
  EXPECT_EQ(came.fault, Fault::timed_out) << came.message;
  const std::string reading = "the node answered unsigned (a stopping node does; not verified); it said: this node is stopping\\x0a\\x5c";
  EXPECT_EQ(came.message.substr(0, reading.size()), reading) << came.message;
  // 200 bytes quoted: the 23 before the z's, then 177 of them.
  EXPECT_NE(came.message.find(std::string(177, 'z') + "...: the act was sent, and may have happened"), std::string::npos) << came.message;
  EXPECT_EQ(came.message.find(std::string(178, 'z')), std::string::npos) << "quoted past its bound: " << came.message;
  EXPECT_EQ(came.message.find("not signed with the node's key"), std::string::npos) << came.message;
}

// A signature that is there but not the node's keeps its own reading, apart from the unsigned one.
TEST_F(ClusterOperatorCaller, AWronglySignedAnswerIsReadAsNotTheNodes) {
  answers("dagda", "start", Outcome<Bytes>::success(bytes_of("done")));
  const auto another = suite.identity.generate();
  between.replied = [&](Between::Came& came) {
    OperatorReply forged{.fault = Fault::unavailable, .message = "this node is stopping", .value = {}, .signature = {}};
    forged.signature = suite.identity.sign(another, operator_reply_text(node_of(7), between.asked->challenge, forged));
    came = Between::answer(encode_operator_reply(forged));
  };
  const auto came = host_act();
  EXPECT_EQ(came.fault, Fault::timed_out) << came.message;
  EXPECT_EQ(came.message, "the answer is not signed with the node's key: the act was sent, and may have happened");
}

TEST_F(ClusterOperatorCaller, ARefusalsAnswerIsReadBesideItsFault) {
  Found refused;
  refused.result = FoundResult::refused;
  refused.refusal = {.reason = last_reason, .names = "a store", .time_left = 0ms};
  answers("", acts::found_here, {.fault = Fault::refused, .message = "it holds a store", .value = encode_found(refused)});
  const auto came = found_here();
  EXPECT_EQ(came.fault, Fault::refused);
  EXPECT_EQ(came.message, "it holds a store");
  EXPECT_EQ(came.value.result, FoundResult::refused);
  EXPECT_EQ(came.value.refusal.names, "a store");
}

TEST_F(ClusterOperatorCaller, AFaultWithNoAnswerNeverReadsAsDone) {
  answers("", acts::found_here, Outcome<Bytes>::failure(Fault::refused, "no"));
  answers("", acts::make_new, Outcome<Bytes>::failure(Fault::timed_out, "late"));
  EXPECT_EQ(found_here().value.result, FoundResult::refused);
  const auto late = make_new();
  EXPECT_EQ(late.fault, Fault::timed_out);
  EXPECT_EQ(late.value.result, Result::not_known);
}

TEST_F(ClusterOperatorCaller, AnAnswerInAFormThisBuildCannotReadIsNotKnown) {
  answers("", acts::found_here, Outcome<Bytes>::success(bytes_of("later form")));
  answers("", acts::make_new, {.fault = Fault::refused, .message = "no", .value = bytes_of("later form")});
  const auto came = found_here();
  EXPECT_EQ(came.fault, Fault::timed_out);
  EXPECT_EQ(came.value.result, FoundResult::not_known);
  // Why it was refused still stands.
  const auto refused = make_new();
  EXPECT_EQ(refused.fault, Fault::refused);
  EXPECT_EQ(refused.message, "no");
  EXPECT_EQ(refused.value.result, Result::refused);
}

// These wait on real time: they are over a real connection.
const contract::SteadyTimeSource real_time;
crypto::openssl::SystemEntropy real_entropy;
storage::PosixFileSystem real_files;

class ClusterOperatorRoute : public testing::Test {
 protected:
  ClusterOperatorRoute() {
    http::Router router;
    add_operator_route(router, desk, io.get_executor(), {.body_limit = 4096});
    http::ServerOptions options;
    options.time = &real_time;
    server = std::make_unique<http::Server>(io.get_executor(), std::move(options), std::move(router), nullptr,
                                            status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(listener);
    dns::ResolverOptions names;
    names.time = &real_time;
    names.entropy = &real_entropy;
    names.files = &real_files;
    names.servers = {{boost::asio::ip::address_v4::loopback(), 53}};  // never asked: the address is a number
    resolver = std::make_unique<dns::Resolver>(io.get_executor(), names);
    client = std::make_unique<http::Client>(io.get_executor(), *resolver, &real_time, http::ClientOptions{});
    thread = std::thread([this] { io.run(); });
  }
  ~ClusterOperatorRoute() override {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    EXPECT_EQ(stopped.get_future().wait_for(5s), std::future_status::ready);
    listener.stop();
    work.reset();
    io.stop();
    thread.join();
  }
  static listen::ListenerConfig loopback() {
    listen::ListenerConfig config;
    config.name = "operator";
    config.host = "127.0.0.1";
    return config;
  }
  std::string url() const { return "http://127.0.0.1:" + std::to_string(listener.port()); }
  Outcome<http::ClientResponse> send(http::ClientRequest request) {
    std::promise<Outcome<http::ClientResponse>> came;
    client->send(std::move(request), 5s, io.get_executor(), [&](Outcome<http::ClientResponse> out) { came.set_value(std::move(out)); });
    return came.get_future().get();
  }

  boost::asio::io_context io;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work{io.get_executor()};
  crypto::openssl::StandardSuite standard;
  const crypto::Suite& suite = standard.suite();
  crypto::Secret key = suite.identity.generate();
  std::function<Bytes(std::span<const uint8_t>)> sign = [this](std::span<const uint8_t> message) { return suite.identity.sign(key, message); };
  OperatorDesk desk{{.schedule = [](milliseconds, std::function<void()>) { return contract::Cancel([] {}); },
                     .time = &real_time,
                     .entropy = &suite.entropy,
                     .mac = &suite.mac,
                     .verifier = &suite.verifier,
                     .node = node_of(7),
                     .public_key = suite.identity.public_key(key),
                     .sign = sign,
                     .challenge_life = 30s}};
  listen::StreamListener listener{io, loopback(), &real_time};
  std::unique_ptr<http::Server> server;
  std::unique_ptr<dns::Resolver> resolver;
  std::unique_ptr<http::Client> client;
  std::thread thread;
};

TEST_F(ClusterOperatorRoute, AnActIsAskedAndAnsweredOverARealConnection) {
  const auto withdraw = desk.add("dagda",
                                 {{.name = "start",
                                   .about = "Starts.",
                                   .run =
                                       [](Bytes request, contract::Deadline, contract::Done<Outcome<Bytes>> done) {
                                         request.push_back('!');
                                         done(Outcome<Bytes>::success(std::move(request)));
                                       }}},
                                 io.get_executor());
  OperatorCaller caller(
      {.http = client.get(), .time = &real_time, .verifier = &suite.verifier, .url = url(), .public_key = suite.identity.public_key(key), .sign = sign});
  const auto ask = [&](const std::string& name) {
    std::promise<Outcome<Bytes>> came;
    caller.run_host_act("dagda", name, bytes_of("now"), 5s, io.get_executor(), [&](Outcome<Bytes> out) { came.set_value(std::move(out)); });
    return came.get_future().get();
  };
  const auto came = ask("start");
  ASSERT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value, bytes_of("now!"));
  // A refusal crosses as the node's own signed word, not as an HTTP status.
  EXPECT_EQ(ask("nothing").fault, Fault::not_found);
}

TEST_F(ClusterOperatorRoute, WhatIsNotAnAskIsRefusedAsSuch) {
  http::ClientRequest request;
  request.method = http::Verb::post;
  request.url = url() + operator_path;
  request.body = "hello";
  const auto came = send(request);
  ASSERT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value.status, 400u);
  request.body = std::string(4097, 'x');
  const auto large = send(request);
  ASSERT_TRUE(large.ok()) << large.message;
  EXPECT_EQ(large.value.status, 413u);
}

TEST_F(ClusterOperatorRoute, AnAskNotSignedWithTheNodesKeyIsAnsweredSigned) {
  http::ClientRequest request;
  request.url = url() + operator_path;
  const auto greeted = send(request);
  ASSERT_TRUE(greeted.ok()) << greeted.message;
  EXPECT_EQ(greeted.value.headers["Cache-Control"], "no-store");
  const OperatorGreeting greeting = decode_operator_greeting(bytes_of(greeted.value.body));
  EXPECT_EQ(greeting.node, node_of(7));
  request.method = http::Verb::post;
  request.body =
      text_of(encode_operator_ask({.challenge = greeting.challenge, .system = "", .act = list_acts, .request = {}, .deadline = 1s, .signature = {}}));
  const auto came = send(request);
  ASSERT_TRUE(came.ok()) << came.message;
  EXPECT_EQ(came.value.status, 200u);
  const OperatorReply reply = decode_operator_reply(bytes_of(came.value.body));
  EXPECT_EQ(reply.fault, Fault::refused);
  EXPECT_TRUE(suite.verifier.verify(suite.identity.public_key(key), operator_reply_text(greeting.node, greeting.challenge, reply), reply.signature));
}

}  // namespace
}  // namespace dannan::cluster
