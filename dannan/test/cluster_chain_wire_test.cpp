//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/net/codec.h"

// The chain's messages: each reads back as it was written, and nothing else is read.
namespace dannan::cluster {
namespace {

RecordHash hash_of(uint8_t fill) {
  RecordHash hash;
  hash.bytes.fill(fill);
  return hash;
}

StepBallot ballot_of(uint64_t counter) {
  StepBallot ballot{.counter = counter, .node = {}, .epoch = {}};
  ballot.node.bytes.fill(7);
  ballot.epoch.bytes.fill(8);
  return ballot;
}

// Every part of the message cut short is refused, and so is one with a byte more.
template <class Decode>
void refuses_all_but_whole(const Bytes& bytes, Decode decode) {
  EXPECT_NO_THROW(decode(bytes));
  for (size_t kept = 0; kept < bytes.size(); ++kept) EXPECT_THROW(decode(std::span(bytes).first(kept)), net::DecodeError) << kept;
  Bytes longer = bytes;
  longer.push_back(0);
  EXPECT_THROW(decode(longer), net::DecodeError);
}

TEST(ClusterChainWire, AStepsAskIsReadAsWritten) {
  for (const std::optional<Bytes>& record : {std::optional<Bytes>{}, std::optional<Bytes>{Bytes{}}, std::optional<Bytes>{Bytes{1, 2, 3}}}) {
    const StepAsk ask{.founding = hash_of(1), .out_of = 5, .hash = hash_of(2), .ballot = ballot_of(9), .record = record};
    const Bytes bytes = encode_step_ask(ask);
    const StepAsk back = decode_step_ask(bytes);
    EXPECT_EQ(back.founding, ask.founding);
    EXPECT_EQ(back.out_of, ask.out_of);
    EXPECT_EQ(back.hash, ask.hash);
    EXPECT_EQ(back.ballot, ask.ballot);
    EXPECT_EQ(back.record, ask.record);
    refuses_all_but_whole(bytes, decode_step_ask);
  }
}

TEST(ClusterChainWire, EveryAnswerToAStepIsReadAsWritten) {
  const AcceptedStep accepted{.ballot = ballot_of(4), .record = {1, 2}};
  std::vector<StepAnswer> answers;
  for (uint8_t said = 1; said <= static_cast<uint8_t>(StepSaid::not_a_successor); ++said) {
    StepAnswer answer;
    answer.said = static_cast<StepSaid>(said);
    answer.holds = 40u + said;
    if (answer.said == StepSaid::outrun) answer.ballot = ballot_of(6);
    if (answer.said == StepSaid::newer) answer.records = {{1}, {}, {2, 3}};
    answers.push_back(answer);
  }
  answers.push_back(answers.front());
  answers.back().accepted = accepted;
  for (const StepAnswer& answer : answers) {
    SCOPED_TRACE(static_cast<int>(answer.said));
    const Bytes bytes = encode_step_answer(answer);
    const StepAnswer back = decode_step_answer(bytes);
    EXPECT_EQ(back.said, answer.said);
    EXPECT_FALSE(back.keep);
    EXPECT_EQ(back.holds, answer.holds);
    EXPECT_EQ(back.ballot, answer.ballot);
    EXPECT_EQ(back.accepted, answer.accepted);
    EXPECT_EQ(back.records, answer.records);
    refuses_all_but_whole(bytes, decode_step_answer);
  }
  StepAnswer unnamed;
  unnamed.said = StepSaid::outrun;
  EXPECT_THROW(encode_step_answer(unnamed), std::invalid_argument);
}

TEST(ClusterChainWire, TheQuestionAndItsAnswerAreReadAsWritten) {
  const ChainQuestion question{.founding = hash_of(1), .holds = 12, .hash = hash_of(3), .incarnation = 4};
  EXPECT_EQ(decode_question(encode_question(question)), question);
  refuses_all_but_whole(encode_question(question), decode_question);
  for (const int set : {0, 1, 2, 3}) {
    const ChainStanding standing{.founding = hash_of(1),
                                 .holds = 13,
                                 .hash = hash_of(4),
                                 .voted = set == 1,
                                 .acknowledges = set == 2,
                                 .differs = set == 3,
                                 .records = set == 0 ? std::vector<Bytes>{} : std::vector<Bytes>{{1, 2}, {3}}};
    EXPECT_EQ(decode_standing(encode_standing(standing)), standing);
    refuses_all_but_whole(encode_standing(standing), decode_standing);
  }
}

TEST(ClusterChainWire, WhatIsNotKnownIsRefused) {
  StepAnswer answer;
  answer.said = StepSaid::accepted;
  Bytes bytes = encode_step_answer(answer);
  for (const auto said : std::initializer_list<uint8_t>{0, 10, 255}) {
    bytes[0] = said;
    EXPECT_THROW(decode_step_answer(bytes), net::DecodeError) << int{said};
  }
  Bytes ask = encode_step_ask({.founding = {}, .out_of = 1, .hash = {}, .ballot = {}, .record = {}});
  ask.back() = 2;
  EXPECT_THROW(decode_step_ask(ask), net::DecodeError) << "neither yes nor no";
  // A count of records that are not there costs nothing but the refusal.
  Bytes standing = encode_standing({});
  for (size_t back = 1; back <= 4; ++back) standing[standing.size() - back] = 0xff;
  EXPECT_THROW(decode_standing(standing), net::DecodeError);
}

}  // namespace
}  // namespace dannan::cluster
