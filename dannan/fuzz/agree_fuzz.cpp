//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Agreement's messages: what a proposer and its acceptors read from each other. Each
// decoder may throw only net::DecodeError.

#include "dannan/agree/wire.h"
#include "dannan/fuzz/fuzz.h"

namespace dannan::fuzz {
namespace {

template <class F>
void decoding(F&& f) {
  try {
    f();
  } catch (const net::DecodeError&) {
  }
}

const Registration agreement(
    "agree_messages",
    [](std::span<const uint8_t> data) {
      decoding([&] { (void)agree::decode_prepare(data); });
      decoding([&] { (void)agree::decode_accept(data); });
      decoding([&] { (void)agree::decode_purge(data); });
      decoding([&] { (void)agree::decode_settle(data); });
      decoding([&] { (void)agree::decode_seed(data); });
      decoding([&] { (void)agree::decode_seed_answer(data); });
      decoding([&] { (void)agree::decode_prepare_answer(data); });
      decoding([&] { (void)agree::decode_accept_answer(data); });
      decoding([&] { (void)agree::decode_forward(data); });
      decoding([&] { (void)agree::decode_forward_answer(data); });
      decoding([&] { (void)agree::decode_step(data); });
      decoding([&] { (void)agree::decode_step_answer(data); });
      decoding([&] { (void)agree::decode_list(data); });
      decoding([&] { (void)agree::decode_names_page(data); });
      decoding([&] { (void)agree::decode_prefix(data); });
      decoding([&] { (void)agree::decode_prefix_answer(data); });
    },
    [] {
      identity::NodeId a;
      a.bytes.fill(1);
      identity::NodeId b;
      b.bytes.fill(2);
      const auto set = agree::ReplicaSet::of({a, b}, 3);
      const auto next = agree::ReplicaSet::of({b}, 4);
      const agree::Ballot ballot{7, a, b};
      const agree::Name name{'k', 0, 'x'};
      agree::StepMessage step{"mimir", 7, set, 5, {}, std::chrono::milliseconds(900)};
      step.step.kind = agree::TxnStep::Kind::commit;
      step.step.id = agree::TxnId::of(3, a, b);
      step.step.names = {agree::record_name(step.step.id)};
      step.step.decision.state = agree::TxnState::committed;
      step.step.guards = {{name, ballot}};
      step.step.ended = {agree::TxnId::of(2, b, a)};
      agree::StepAnswer told;
      told.outcome.values = {agree::Bytes{9}};
      told.outcome.serving = next;
      told.told.theirs = agree::Intent{step.step.ended[0], 4, std::nullopt};
      told.told.held = {{step.step.ended[0], 4, {name}}};
      agree::PrepareMessage under{"mimir", {set, std::nullopt, 5, ballot, {name}}};
      under.prepare.raise_stamp = 0;
      under.prepare.prefix = agree::Bytes{'k'};
      agree::AcceptMessage over{"mimir", {set, std::nullopt, 5, ballot, {name}, {agree::Bytes{1}}, {ballot}, std::nullopt, std::nullopt}};
      over.accept.raise_stamp = 0;
      over.accept.prefix = agree::Bytes{'k'};
      agree::PrepareAnswer revised{std::nullopt, std::nullopt, std::nullopt, {name}, {{ballot, agree::Bytes{9}, ballot}}};
      revised.stamp_floor = 3;
      revised.revision = agree::Bytes(33, 1);
      agree::PrefixAnswer page;
      page.served = next;
      page.pending_from = set;
      page.held.entries = {{name, ballot, ballot, true, true}};
      page.more = true;
      return std::vector<net::Bytes>{
          agree::encode(under),
          agree::encode(over),
          agree::encode(revised),
          agree::encode(agree::PrefixMessage{"mimir", 7, set, 5, agree::Bytes{'k'}, name, 10}),
          agree::encode(page),
          agree::encode(agree::PrepareMessage{"mimir", {set, std::nullopt, 5, ballot, {name}}}),
          agree::encode(agree::PrepareMessage{"mimir", {set, next, 5, ballot, {}}}),
          agree::encode(
              agree::AcceptMessage{"lugh/totp", {set, std::nullopt, 0, ballot, {name}, {agree::Bytes{1, 2, 3}}, {ballot}, ballot, agree::Ballot{8, a, b}}}),
          agree::encode(agree::AcceptMessage{"mimir", {set, next, 5, ballot, {name}, {std::nullopt}, {ballot}, std::nullopt, std::nullopt}}),
          agree::encode(agree::PurgeMessage{"mimir", {set, 5, ballot, {name}}}),
          agree::encode(agree::SettleMessage{"mimir", {set, next, 5, ballot}}),
          agree::encode(agree::SeedMessage{"mimir", {set, 5, {name}, {{ballot, agree::Bytes{9}, ballot}}}}),
          agree::encode(agree::SeedAnswer{std::nullopt, {0, 2}}),
          agree::encode(agree::PrepareAnswer{std::nullopt, next, set, {name}, {{ballot, agree::Bytes{9}, ballot}}}),
          agree::encode(agree::AcceptAnswer{agree::Refusal{"the slot is served by another replica set", ballot, next, set}}),
          agree::encode(agree::ForwardMessage{"mimir", 7, set, 5, agree::RegisterOp::set(name, agree::Bytes{1}), std::chrono::milliseconds(900)}),
          agree::encode_forward_answer(told.outcome),
          agree::encode(step),
          agree::encode(agree::ListMessage{"mimir", 7, set, 5, name, 10, std::chrono::milliseconds(900)}),
          agree::encode_names_page(agree::NamesPage{true, {name}, true, name, {a, b}, {}, std::nullopt}),
          agree::encode(told)};
    });

}  // namespace
}  // namespace dannan::fuzz
