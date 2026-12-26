//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/chain_wire.h"

#include <stdexcept>

#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

using net::Reader;
using net::Writer;

void put(Writer& out, bool value) { out.u8(value ? 1 : 0); }
bool get_bool(Reader& in) {
  const uint8_t value = in.u8();
  if (value > 1) throw net::DecodeError("neither yes nor no");
  return value == 1;
}

void put(Writer& out, const StepBallot& ballot) {
  out.u64(ballot.counter);
  out.fixed(ballot.node.bytes);
  out.fixed(ballot.epoch.bytes);
}
StepBallot get_ballot(Reader& in) {
  StepBallot ballot;
  ballot.counter = in.u64();
  ballot.node.bytes = in.fixed<16>();
  ballot.epoch.bytes = in.fixed<16>();
  return ballot;
}

void put(Writer& out, const std::vector<Bytes>& records) {
  out.u32(static_cast<uint32_t>(records.size()));
  for (const Bytes& record : records) out.bytes(record);
}
std::vector<Bytes> get_records(Reader& in) {
  std::vector<Bytes> records;
  // Never reserved: the count is only what the peer claims.
  for (uint32_t left = in.u32(); left > 0; --left) records.push_back(in.bytes());
  return records;
}

RecordHash get_hash(Reader& in) {
  RecordHash hash;
  hash.bytes = in.fixed<32>();
  return hash;
}

}  // namespace

Bytes encode_step_ask(const StepAsk& ask) {
  Writer out;
  out.fixed(ask.founding.bytes);
  out.u64(ask.out_of);
  out.fixed(ask.hash.bytes);
  put(out, ask.ballot);
  put(out, ask.record.has_value());
  if (ask.record) out.bytes(*ask.record);
  return out.take();
}

StepAsk decode_step_ask(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  StepAsk ask;
  ask.founding = get_hash(in);
  ask.out_of = in.u64();
  ask.hash = get_hash(in);
  ask.ballot = get_ballot(in);
  if (get_bool(in)) ask.record = in.bytes();
  in.finish();
  return ask;
}

Bytes encode_step_answer(const StepAnswer& answer) {
  Writer out;
  out.u8(static_cast<uint8_t>(answer.said));
  out.u64(answer.holds);
  switch (answer.said) {
    case StepSaid::promised:
      put(out, answer.accepted.has_value());
      if (answer.accepted) {
        put(out, answer.accepted->ballot);
        out.bytes(answer.accepted->record);
      }
      break;
    case StepSaid::outrun:
      if (!answer.ballot) throw std::invalid_argument("an answer that a higher ballot is promised names it");
      put(out, *answer.ballot);
      break;
    case StepSaid::newer:
      put(out, answer.records);
      break;
    case StepSaid::accepted:
    case StepSaid::lacks_records:
    case StepSaid::chains_differ:
    case StepSaid::other_founding:
    case StepSaid::may_not_vote:
    case StepSaid::not_a_successor:
      break;
  }
  return out.take();
}

StepAnswer decode_step_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  StepAnswer answer;
  const uint8_t said = in.u8();
  if (said < static_cast<uint8_t>(StepSaid::promised) || said > static_cast<uint8_t>(StepSaid::not_a_successor))
    throw net::DecodeError("an answer to a step that this build does not know");
  answer.said = static_cast<StepSaid>(said);
  answer.holds = in.u64();
  if (answer.said == StepSaid::promised && get_bool(in)) {
    answer.accepted.emplace();
    answer.accepted->ballot = get_ballot(in);
    answer.accepted->record = in.bytes();
  }
  if (answer.said == StepSaid::outrun) answer.ballot = get_ballot(in);
  if (answer.said == StepSaid::newer) answer.records = get_records(in);
  in.finish();
  return answer;
}

Bytes encode_question(const ChainQuestion& question) {
  Writer out;
  out.fixed(question.founding.bytes);
  out.u64(question.holds);
  out.fixed(question.hash.bytes);
  out.u64(question.incarnation);
  return out.take();
}

ChainQuestion decode_question(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  ChainQuestion question;
  question.founding = get_hash(in);
  question.holds = in.u64();
  question.hash = get_hash(in);
  question.incarnation = in.u64();
  in.finish();
  return question;
}

Bytes encode_standing(const ChainStanding& standing) {
  Writer out;
  out.fixed(standing.founding.bytes);
  out.u64(standing.holds);
  out.fixed(standing.hash.bytes);
  put(out, standing.voted);
  put(out, standing.acknowledges);
  put(out, standing.differs);
  put(out, standing.records);
  return out.take();
}

ChainStanding decode_standing(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  ChainStanding standing;
  standing.founding = get_hash(in);
  standing.holds = in.u64();
  standing.hash = get_hash(in);
  standing.voted = get_bool(in);
  standing.acknowledges = get_bool(in);
  standing.differs = get_bool(in);
  standing.records = get_records(in);
  in.finish();
  return standing;
}

}  // namespace dannan::cluster
