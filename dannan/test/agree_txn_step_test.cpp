//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A transaction's steps as data (section 5b of TODO/2026-12-13-0.16.0-design.md): each is the same change whoever
// makes it, a step made again is a no-op, and a step changes no name but its transaction's.

#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>

#include "dannan/agree/txn_step.h"
#include "dannan/agree/wire.h"

namespace dannan::agree {
namespace {

using Kind = TxnStep::Kind;
using Held = std::vector<std::optional<Bytes>>;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

const TxnId mine = TxnId::of(100, node(1), node(2));
const TxnId other = TxnId::of(90, node(3), node(4));

TxnStep step_of(Kind kind, std::vector<Name> names) {
  TxnStep step;
  step.kind = kind;
  step.id = mine;
  step.names = std::move(names);
  return step;
}
TxnStep record_step(Kind kind) { return step_of(kind, {record_name(mine)}); }

// A lock of `a` and `b`, with the record when `with_record`.
TxnStep lock_step(bool with_record) {
  auto step = step_of(Kind::lock, {bytes("a"), bytes("b")});
  step.record_slot = 7;
  step.with_record = with_record;
  step.expiry_stamp = 500;
  if (with_record) step.names.push_back(record_name(mine));
  return step;
}

Bytes record(TxnState state, uint64_t expiry = 500, uint64_t floor = 0, uint64_t commit_stamp = 0) {
  TxnRecord out;
  out.state = state;
  out.expiry_stamp = expiry;
  out.floor = floor;
  out.commit_stamp = commit_stamp;
  return encode_record(out);
}

struct Made {
  Changed changed;
  TxnTold told;
};
Made make(const TxnStep& step, const Held& values, TxnTold before = {}, std::shared_ptr<const Attempt::Bases> bases = {}) {
  auto told = std::make_shared<TxnTold>(std::move(before));
  auto changed = change_of(step, told, std::move(bases))(values);
  return {std::move(changed), *told};
}

TEST(TxnSteps, AReadChangesNothing) {
  const Held held{bytes("1"), std::nullopt};
  const auto made = make(step_of(Kind::read, {bytes("a"), bytes("b")}), held);
  EXPECT_EQ(made.changed.values, held);
  EXPECT_TRUE(made.changed.repeatable);
  EXPECT_FALSE(made.changed.decline);
}

TEST(TxnSteps, ALockLaysAnIntentOverWhatEachNameHeldAndItsVersion) {
  const Ballot base{9, node(5), node(6)};
  const auto made = make(lock_step(false), {bytes("1"), std::nullopt}, {}, std::make_shared<Attempt::Bases>(Attempt::Bases{base, std::nullopt}));
  ASSERT_EQ(made.changed.values.size(), 2u);
  EXPECT_EQ(decode_intent(*made.changed.values[0]), (Intent{mine, 7, bytes("1"), base}));
  EXPECT_EQ(decode_intent(*made.changed.values[1]), (Intent{mine, 7, std::nullopt, std::nullopt}));
  EXPECT_TRUE(made.changed.repeatable);
  EXPECT_FALSE(made.told.theirs);
}

// Condition 1: a lock made by one member and then by the next leaves the one lock, by its transaction's id alone.
TEST(TxnSteps, ALockMadeAgainLeavesTheOneLock) {
  const auto first = make(lock_step(true), {bytes("1"), std::nullopt, std::nullopt});
  const auto again = make(lock_step(true), first.changed.values);
  EXPECT_EQ(again.changed.values, first.changed.values);
  EXPECT_FALSE(again.changed.decline);
}

// The record is laid once: a second would lack a floor that a reader left in the first.
TEST(TxnSteps, TheRecordIsLaidOnceAndNeverOverOneThatWasSeen) {
  EXPECT_FALSE(repeats(lock_step(true)));
  EXPECT_TRUE(repeats(lock_step(false)));
  EXPECT_TRUE(repeats(record_step(Kind::commit)));

  const Held absent{bytes("1"), std::nullopt, std::nullopt};
  const auto laid = make(lock_step(true), absent);
  EXPECT_FALSE(laid.changed.repeatable);
  EXPECT_FALSE(laid.told.record_seen);
  EXPECT_EQ(decode_record(*laid.changed.values.at(2)).state, TxnState::pending);
  EXPECT_EQ(decode_record(*laid.changed.values.at(2)).expiry_stamp, 500u);

  const auto found = make(lock_step(true), {bytes("1"), std::nullopt, record(TxnState::pending)});
  EXPECT_TRUE(found.changed.repeatable);
  EXPECT_TRUE(found.told.record_seen);

  // Seen by an earlier run of this change, or by a try at another member.
  EXPECT_TRUE(make(lock_step(true), absent, found.told).changed.decline);
  auto seen = lock_step(true);
  seen.record_seen = true;
  EXPECT_TRUE(make(seen, absent).changed.decline);
}

TEST(TxnSteps, ALockDeclinesOnADecidedRecordOrAnothersIntent) {
  const auto theirs = encode_intent(Intent{other, 3, bytes("0")});
  // The record first: whose the names are is then no matter.
  const auto decided = make(lock_step(true), {theirs, std::nullopt, record(TxnState::aborted)});
  EXPECT_TRUE(decided.changed.decline);
  EXPECT_FALSE(decided.told.theirs);

  const auto met = make(lock_step(false), {bytes("1"), theirs});
  EXPECT_TRUE(met.changed.decline);
  ASSERT_TRUE(met.told.theirs);
  EXPECT_EQ(met.told.theirs->id, other);
  // Gone by the next run: not told of any more.
  EXPECT_FALSE(make(lock_step(false), {bytes("1"), std::nullopt}, met.told).told.theirs);
}

TEST(TxnSteps, BeginLaysAPendingRecordAndKeepsOneAlreadyThere) {
  auto begin = record_step(Kind::begin);
  begin.expiry_stamp = 500;
  const auto laid = make(begin, {std::nullopt});
  EXPECT_EQ(laid.changed.values, Held{record(TxnState::pending)});
  const Held raised{record(TxnState::pending, 500, 77)};
  EXPECT_EQ(make(begin, raised).changed.values, raised);
  EXPECT_TRUE(make(begin, {record(TxnState::aborted)}).changed.decline);
}

TEST(TxnSteps, ACommitIsAboveItsStampTheRecordsFloorAndWhatItFollows) {
  auto commit = record_step(Kind::commit);
  commit.decision.state = TxnState::committed;
  commit.decision.expiry_stamp = 500;
  commit.stamp = 200;
  commit.after = 150;
  const auto stamp_over = [&commit](uint64_t floor) {
    const auto made = make(commit, {record(TxnState::pending, 500, floor)});
    EXPECT_TRUE(made.told.proposed);
    const auto written = decode_record(*made.changed.values.at(0));
    EXPECT_EQ(written.state, TxnState::committed);
    EXPECT_EQ(written.floor, floor);
    EXPECT_EQ(made.changed.stamp, written.commit_stamp);
    return written.commit_stamp;
  };
  EXPECT_EQ(stamp_over(10), 200u);
  EXPECT_EQ(stamp_over(300), 301u);
  commit.after = 400;
  EXPECT_EQ(stamp_over(10), 401u);
}

TEST(TxnSteps, AnExactCommitIsAtItsStampOrLeavesTheRecordPending) {
  auto commit = record_step(Kind::commit);
  commit.decision.state = TxnState::committed;
  commit.stamp = 200;
  commit.exact = true;
  const auto made = make(commit, {record(TxnState::pending, 500, 199)});
  EXPECT_EQ(decode_record(*made.changed.values.at(0)).commit_stamp, 200u);
  EXPECT_FALSE(made.told.raised);
  const auto refused = make(commit, {record(TxnState::pending, 500, 200)});
  EXPECT_TRUE(refused.changed.decline);
  EXPECT_FALSE(refused.told.proposed);
  EXPECT_EQ(refused.told.raised, 200u);
}

// A commit never writes a record where none is, nor over one that is decided.
TEST(TxnSteps, ACommitLeavesADecidedOrMissingRecordAsItIs) {
  auto commit = record_step(Kind::commit);
  commit.decision.state = TxnState::committed;
  commit.stamp = 200;
  for (const auto& held : {Held{std::nullopt}, Held{record(TxnState::aborted)}, Held{record(TxnState::committed, 500, 0, 180)}}) {
    const auto made = make(commit, held);
    EXPECT_EQ(made.changed.values, held);
    EXPECT_FALSE(made.told.proposed);
  }
  EXPECT_EQ(make(commit, {record(TxnState::committed, 500, 0, 180)}).changed.stamp, 180u);
  // What an earlier try may have written stays told.
  TxnTold before;
  before.proposed = true;
  EXPECT_TRUE(make(commit, {std::nullopt}, before).told.proposed);
}

// Condition 2a: of every step, the commit alone makes a pending record committed.
TEST(TxnSteps, NoStepButTheCommitMakesARecordCommitted) {
  const auto pending = record(TxnState::pending);
  for (const auto kind : {Kind::begin, Kind::abort, Kind::clear}) {
    const auto made = make(record_step(kind), {pending}).changed;
    if (!made.decline && made.values.at(0)) {
      EXPECT_NE(decode_record(*made.values[0]).state, TxnState::committed);
    }
  }
  const auto locked = make(lock_step(true), {std::nullopt, std::nullopt, pending}).changed;
  EXPECT_EQ(decode_record(*locked.values.at(2)).state, TxnState::pending);
}

TEST(TxnSteps, GivingBackTouchesOnlyTheTransactionsOwnIntents) {
  const auto own = encode_intent(Intent{mine, 7, bytes("old")});
  const auto theirs = encode_intent(Intent{other, 3, bytes("0")});
  auto later = own;
  later.at(5) = 3;  // a later build's format
  auto back = step_of(Kind::give_back, {bytes("a"), bytes("b"), bytes("c"), bytes("d"), bytes("e")});
  const Held held{own, theirs, bytes("plain"), std::nullopt, later};
  EXPECT_EQ(make(back, held).changed.values, (Held{bytes("old"), theirs, bytes("plain"), std::nullopt, later}));
  back.values = Held{bytes("new"), bytes("x"), bytes("x"), bytes("x"), bytes("x")};
  const auto given = make(back, held).changed.values;
  EXPECT_EQ(given, (Held{bytes("new"), theirs, bytes("plain"), std::nullopt, later}));
  EXPECT_EQ(make(back, given).changed.values, given);
}

// Whoever writes a name after a commit's value is above it, wherever the value was written from.
TEST(TxnSteps, WritingACommitsValuesRaisesTheFloorToItsStamp) {
  auto back = step_of(Kind::give_back, {bytes("a")});
  back.stamp = 200;
  EXPECT_EQ(raise_of(back), std::nullopt);
  back.values = Held{bytes("1")};
  EXPECT_EQ(raise_of(back), 200u);
  EXPECT_EQ(raise_of(lock_step(false)), 0u);
  EXPECT_EQ(raise_of(step_of(Kind::read, {bytes("a")})), std::nullopt);
  for (const auto kind : {Kind::begin, Kind::commit, Kind::abort, Kind::clear}) EXPECT_EQ(raise_of(record_step(kind)), std::nullopt);
}

TEST(TxnSteps, AnAbortTakesAPendingRecordPastItsExpiryOrAnyWithoutAStamp) {
  auto abort = record_step(Kind::abort);
  const Held pending{record(TxnState::pending)};
  abort.now = 500;
  EXPECT_EQ(make(abort, pending).changed.values, pending);
  abort.now = 501;
  EXPECT_EQ(make(abort, pending).changed.values, Held{record(TxnState::aborted)});
  abort.now.reset();
  EXPECT_EQ(make(abort, pending).changed.values, Held{record(TxnState::aborted)});
  for (const auto& held : {Held{std::nullopt}, Held{record(TxnState::committed)}}) EXPECT_EQ(make(abort, held).changed.values, held);
}

TEST(TxnSteps, AClearLeavesNoValue) { EXPECT_EQ(make(record_step(Kind::clear), {record(TxnState::aborted)}).changed.values, Held{std::nullopt}); }

// What a member asks of a step sent to it: no names but the transaction's own.
TEST(TxnSteps, AStepOfAReservedNameOrAnothersRecordIsRefused) {
  const auto refused = [](const TxnStep& step) {
    EXPECT_NE(unusable(step), "");
    EXPECT_THROW(change_of(step, std::make_shared<TxnTold>()), std::invalid_argument);
  };
  for (const auto kind : {Kind::read, Kind::lock, Kind::give_back}) {
    refused(step_of(kind, {}));
    refused(step_of(kind, {bytes("a"), record_name(other)}));
    refused(step_of(kind, {record_name(mine)}));
  }
  for (const auto kind : {Kind::begin, Kind::commit, Kind::abort, Kind::clear}) {
    EXPECT_EQ(unusable(record_step(kind)), "");
    refused(step_of(kind, {record_name(other)}));
    refused(step_of(kind, {bytes("a")}));
    refused(step_of(kind, {record_name(mine), bytes("a")}));
  }
  EXPECT_EQ(unusable(lock_step(true)), "");
  auto lock = lock_step(true);
  lock.names.back() = record_name(other);
  refused(lock);
  lock.names.back() = bytes("c");
  refused(lock);
  auto back = step_of(Kind::give_back, {bytes("a")});
  back.values = Held{};
  refused(back);
  refused(step_of(Kind::read, std::vector<Name>(max_names + 1, bytes("a"))));
}

TEST(TxnSteps, ACheckHasGuardsAndNoNamesAndRaisesTheFloorToItsStamp) {
  auto check = step_of(Kind::check, {});
  check.stamp = 200;
  EXPECT_NE(unusable(check), "");
  check.guards = {{bytes("a"), Ballot{9, node(5), node(6)}}};
  EXPECT_EQ(unusable(check), "");
  EXPECT_EQ(raise_of(check), 200u);
  EXPECT_TRUE(repeats(check));
  const auto made = make(check, {});
  EXPECT_TRUE(made.changed.values.empty());
  EXPECT_TRUE(made.changed.repeatable);

  auto named = check;
  named.names = {bytes("b")};
  EXPECT_NE(unusable(named), "");
  auto twice = check;
  twice.guards.push_back(twice.guards[0]);
  EXPECT_NE(unusable(twice), "");
  auto reserved = check;
  reserved.guards[0].name = record_name(mine);
  EXPECT_NE(unusable(reserved), "");
  auto many = check;
  many.guards.clear();
  for (size_t i = 0; i <= max_names; ++i) many.guards.push_back({bytes(std::to_string(i)), {}});
  EXPECT_NE(unusable(many), "");
}

TEST(TxnSteps, OnlyACommitAndACheckHaveGuards) {
  const std::vector<Guard> guards{{bytes("g"), {}}};
  auto commit = record_step(Kind::commit);
  commit.guards = guards;
  EXPECT_EQ(unusable(commit), "");
  EXPECT_EQ(raise_of(commit), 0u);
  for (auto step : {step_of(Kind::read, {bytes("a")}), lock_step(true), record_step(Kind::begin), step_of(Kind::give_back, {bytes("a")}),
                    record_step(Kind::abort), record_step(Kind::clear)}) {
    EXPECT_EQ(unusable(step), "");
    step.guards = guards;
    EXPECT_NE(unusable(step), "");
  }
}

// A step with every field set, whatever its kind makes of them.
StepMessage full_message(Kind kind) {
  StepMessage out;
  out.space = "sim";
  out.table = 7;
  out.set = ReplicaSet::of({node(2), node(3)}, 4);
  out.slot = 3;
  out.deadline = std::chrono::milliseconds(1234);
  auto& step = out.step;
  step = step_of(kind, {bytes("a"), bytes("b")});
  step.record_slot = 7;
  step.with_record = true;
  step.record_seen = true;
  step.expiry_stamp = 500;
  if (kind == Kind::commit) {
    step.decision.state = TxnState::committed;
    step.decision.expiry_stamp = 500;
    step.decision.slots = {3};
    step.decision.names = {{bytes("a")}};
    step.decision.values = {{bytes("1")}};
  }
  step.stamp = 200;
  step.after = 150;
  step.exact = true;
  step.values = Held{bytes("1"), std::nullopt};
  step.now = 450;
  step.guards = {{bytes("g"), Ballot{9, node(5), node(6)}}};
  step.ended = {other};
  return out;
}

TEST(TxnSteps, AStepOfEachKindIsReadAsItWasSent) {
  for (uint8_t kind = 1; kind <= 8; ++kind) {
    const auto sent = full_message(static_cast<Kind>(kind));
    const auto read = decode_step(encode(sent));
    EXPECT_EQ(read.space, sent.space);
    EXPECT_EQ(read.table, sent.table);
    EXPECT_EQ(read.set, sent.set);
    EXPECT_EQ(read.slot, sent.slot);
    EXPECT_EQ(read.deadline, sent.deadline);
    EXPECT_EQ(read.step, sent.step) << int{kind};
  }
  auto plain = full_message(Kind::give_back);
  plain.step.values.reset();
  plain.step.now.reset();
  plain.step.guards.clear();
  plain.step.ended.clear();
  EXPECT_EQ(decode_step(encode(plain)).step, plain.step);
  // Time that has run out is none, never a long time.
  plain.deadline = std::chrono::milliseconds(-5);
  EXPECT_EQ(decode_step(encode(plain)).deadline.count(), 0);
}

TEST(TxnSteps, AnAnswerTellsTheOutcomeAndWhatTheStepTells) {
  StepAnswer sent;
  sent.outcome.committed = true;
  sent.outcome.values = {bytes("1"), std::nullopt};
  sent.outcome.stamp_floor = 70;
  sent.told.theirs = Intent{other, 3, bytes("a whole value"), Ballot{9, node(5), node(6)}};
  sent.told.record_seen = true;
  sent.told.proposed = true;
  sent.told.raised = 60;
  sent.told.held = {{other, 3, {bytes("g"), bytes("h")}}};
  sent.told.own_round = true;
  const auto read = decode_step_answer(encode(sent));
  EXPECT_TRUE(read.outcome.committed);
  EXPECT_EQ(read.outcome.values, sent.outcome.values);
  EXPECT_EQ(read.outcome.stamp_floor, 70u);
  auto told = sent.told;
  told.theirs = Intent{other, 3, std::nullopt};
  EXPECT_EQ(read.told, told);
  EXPECT_EQ(decode_step_answer(encode(StepAnswer{})).told, TxnTold{});
}

// What a later version appends is passed over; what is cut short, or says what nothing can be, is refused, and a
// decision that is no record as any other bytes are.
TEST(TxnSteps, AStepAndItsAnswerArePassedOrRefusedAsTheForwardsAre) {
  auto later = encode(full_message(Kind::commit));
  later.insert(later.end(), {0xab, 0xcd});
  EXPECT_EQ(decode_step(later).step, full_message(Kind::commit).step);
  StepAnswer answer;
  answer.told.held = {{other, 3, {bytes("g")}}};
  auto longer = encode(answer);
  longer.push_back(0xab);
  EXPECT_EQ(decode_step_answer(longer).told, answer.told);

  const auto whole = encode(full_message(Kind::commit));
  for (size_t size = 0; size < whole.size(); ++size) EXPECT_THROW(decode_step(std::span(whole).first(size)), net::DecodeError) << size;
  const auto told = encode(answer);
  for (size_t size = 0; size < told.size(); ++size) EXPECT_THROW(decode_step_answer(std::span(told).first(size)), net::DecodeError) << size;

  auto unknown = full_message(Kind::read);
  for (const auto kind : {0, 9}) {
    unknown.step.kind = static_cast<Kind>(kind);
    EXPECT_THROW(decode_step(encode(unknown)), net::DecodeError) << kind;
  }
  auto many = full_message(Kind::check);
  many.step.guards.assign(max_names + 1, many.step.guards[0]);
  EXPECT_THROW(decode_step(encode(many)), net::DecodeError);
  auto held = answer;
  held.told.held.assign(max_names + 1, held.told.held[0]);
  EXPECT_THROW(decode_step_answer(encode(held)), net::DecodeError);
  auto late = full_message(Kind::read);
  late.deadline = std::chrono::milliseconds::max();
  auto past = encode(late);
  const std::vector<uint8_t> longest{0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  const auto at = std::search(past.begin(), past.end(), longest.begin(), longest.end());
  ASSERT_NE(at, past.end());
  *at = 0x80;
  EXPECT_THROW(decode_step(past), net::DecodeError);
  // Nor one that fits its field, and not a clock that counts nanoseconds.
  EXPECT_THROW(decode_step(encode(late)), net::DecodeError);
  ForwardMessage forward;
  forward.space = "sim";
  forward.set = late.set;
  forward.op = RegisterOp::clear(bytes("a"));
  EXPECT_NO_THROW(decode_forward(encode(forward)));
  forward.deadline = std::chrono::milliseconds::max();
  EXPECT_THROW(decode_forward(encode(forward)), net::DecodeError);
  auto unread = full_message(Kind::commit);
  auto broken = encode(unread);
  const auto record_bytes = encode_record(unread.step.decision);
  const auto where = std::search(broken.begin(), broken.end(), record_bytes.begin(), record_bytes.end());
  ASSERT_NE(where, broken.end());
  *where ^= 0xff;
  EXPECT_THROW(decode_step(broken), net::DecodeError);
}

}  // namespace
}  // namespace dannan::agree
