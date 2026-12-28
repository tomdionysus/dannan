//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/step.h"

#include <algorithm>
#include <utility>

#include "dannan/cluster/deciding.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

Bytes link_record(const Link& link, std::span<const uint8_t> change) {
  net::Writer out;
  out.u64(link.version);
  out.fixed(link.previous.bytes);
  out.raw(change);
  return out.take();
}

Link read_link(std::span<const uint8_t> record) {
  net::Reader in(record);
  Link link;
  link.version = in.u64();
  link.previous.bytes = in.fixed<32>();
  return link;
}

RecordHash hash_record(std::span<const uint8_t> record) { return identity::sha256(record); }

namespace {

// Whether `record` is one that may stand at `version` after the record hashed `previous`.
bool follows(std::span<const uint8_t> record, uint64_t version, const RecordHash& previous) {
  try {
    return read_link(record) == Link{.version = version, .previous = previous};
  } catch (const net::DecodeError&) {
    return false;
  }
}

}  // namespace

bool Chain::append(Bytes record) {
  if (!follows(record, version() + 1, _hashes.empty() ? RecordHash{} : _hashes.back())) return false;
  _hashes.push_back(hash_record(record));
  _records.push_back(std::move(record));
  return true;
}

std::optional<RecordHash> Chain::hash_at(uint64_t version) const {
  if (version == 0 || version > _hashes.size()) return std::nullopt;
  return _hashes[version - 1];
}

std::vector<Bytes> Chain::above(uint64_t version, size_t most) const {
  std::vector<Bytes> records;
  size_t bytes = 0;
  for (uint64_t at = version; at < _records.size(); ++at) {
    const size_t next = _records[at].size();
    if (!records.empty() && (bytes > most || next > most - bytes)) break;
    records.push_back(_records[at]);
    bytes += next;
  }
  return records;
}

StepAnswer answer_step(const Chain& chain, StepState& state, const StepAsk& ask, bool may_vote) {
  StepAnswer answer;
  answer.holds = chain.version();
  const auto say = [&answer](StepSaid said) {
    answer.said = said;
    return answer;
  };

  if (chain.founding() != ask.founding) return say(StepSaid::other_founding);
  const std::optional<RecordHash> held = chain.hash_at(ask.out_of);
  if (!held) return say(StepSaid::lacks_records);
  if (*held != ask.hash) return say(StepSaid::chains_differ);
  if (chain.version() > ask.out_of) {
    answer.records = chain.above(ask.out_of, most_records_bytes);
    return say(StepSaid::newer);
  }
  if (!may_vote) return say(StepSaid::may_not_vote);
  if (ask.record && !follows(*ask.record, ask.out_of + 1, *held)) return say(StepSaid::not_a_successor);

  // What was kept of a step out of an older version is of no more use: that step is in the chain.
  StepState next = state.out_of == ask.out_of ? state : StepState{.out_of = ask.out_of, .promised = {}, .accepted = {}};
  if (next.promised && *next.promised > ask.ballot) {
    answer.ballot = next.promised;
    return say(StepSaid::outrun);
  }
  next.promised = ask.ballot;
  if (ask.record) {
    next.accepted = AcceptedStep{.ballot = ask.ballot, .record = *ask.record};
  } else {
    answer.accepted = next.accepted;
  }
  answer.keep = next != state;
  state = std::move(next);
  return say(ask.record ? StepSaid::accepted : StepSaid::promised);
}

StepAttempt::StepAttempt(std::vector<NodeId> voters, StepAsk ask, std::optional<Bytes> own)
    : _voters(std::move(voters)), _ask(std::move(ask)), _own(std::move(own)), _highest(_ask.ballot) {
  _ask.record.reset();
}

bool StepAttempt::decided() const {
  return may_decide(_voters, [this](const NodeId& node) { return std::ranges::find(_yes, node) != _yes.end(); });
}

StepAttempt::Phase StepAttempt::take(const NodeId& from, Phase phase, const StepAnswer& answer) {
  const bool asking = _phase == Phase::promising || _phase == Phase::accepting;
  if (!asking || phase != _phase) return _phase;
  if (std::ranges::find(_voters, from) == _voters.end() || std::ranges::find(_yes, from) != _yes.end()) return _phase;

  switch (answer.said) {
    case StepSaid::chains_differ:
      if (std::ranges::find(_differing, from) == _differing.end()) _differing.push_back(from);
      return _phase;
    case StepSaid::newer:
      // Newer records are believed only where they follow the one this step is made out of.
      if (answer.records.empty() || !follows(answer.records.front(), _ask.out_of + 1, _ask.hash)) return _phase;
      _newer = answer.records;
      return _phase = Phase::behind;
    case StepSaid::outrun:
      if (answer.ballot) _highest = std::max(_highest, *answer.ballot);
      return _phase = Phase::outrun;
    case StepSaid::promised:
      if (_phase != Phase::promising) return _phase;
      if (answer.accepted && (!_found || answer.accepted->ballot > _found->ballot)) _found = answer.accepted;
      break;
    case StepSaid::accepted:
      if (_phase != Phase::accepting) return _phase;
      break;
    case StepSaid::lacks_records:
    case StepSaid::other_founding:
    case StepSaid::may_not_vote:
    case StepSaid::not_a_successor:
      return _phase;
  }

  _yes.push_back(from);
  if (!decided()) return _phase;
  if (_phase == Phase::accepting) return _phase = Phase::chosen;

  // The record last accepted by any of a deciding half may have been chosen: it goes before one's own.
  _is_own = !_found && _own;
  if (_found) {
    _ask.record = _found->record;
  } else if (_own) {
    _ask.record = _own;
  } else {
    _nothing = true;
    return _phase;
  }
  _nothing = false;
  _yes.clear();
  return _phase = Phase::accepting;
}

}  // namespace dannan::cluster
