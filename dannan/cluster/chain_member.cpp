//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/chain_member.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "dannan/cluster/deciding.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

std::vector<NodeId> voters_of(const List& list) {
  std::vector<NodeId> voters;
  voters.reserve(list.members.size());
  for (const Member& member : list.members) voters.push_back(member.node);
  return voters;
}

}  // namespace

const Retired* ChainView::retired(const NodeId& node) const {
  if (list.find(node) != nullptr) return nullptr;
  const Retired* newest = nullptr;
  for (const Retired& each : list.retired)
    if (each.node == node && (newest == nullptr || each.incarnation > newest->incarnation)) newest = &each;
  return newest;
}

ChainMember::ChainMember(ChainLog& log, const contract::TimeSource& time, const NodeId& self, uint64_t incarnation, const NodeId& epoch, bool may_vote)
    : _time(time), _self(self), _incarnation(incarnation), _epoch(epoch), _log(log), _may_vote(may_vote), _learnt_at(time.now()), _fence(self) {
  contract::Lock lock(_mutex);
  for (const Bytes& record : _log.chain().above(0)) _reader.take(record);
  {
    contract::Lock view(_view_mutex);
    _fence.set_may_vote(may_vote);
  }
  show(_learnt_at);
}

std::shared_ptr<const ChainView> ChainMember::view() const {
  contract::Lock lock(_view_mutex);
  return _view;
}

std::optional<contract::TimePoint> ChainMember::leased_until() const {
  contract::Lock lock(_view_mutex);
  return _fence.until(_time.now());
}

bool ChainMember::voted() const {
  const StepState& step = _log.step();
  return step.out_of == _log.chain().version() && step.accepted.has_value();
}

void ChainMember::show(contract::TimePoint now) {
  const Chain& chain = _log.chain();
  auto view = std::make_shared<ChainView>();
  view->founding = chain.founding().value_or(RecordHash{});
  view->version = chain.version();
  view->hash = chain.hash_at(chain.version()).value_or(RecordHash{});
  view->list = _reader.list();
  view->unread = _reader.unread();
  view->seated = seated();
  view->incarnation = _incarnation;
  if (const Member* const seat = view->list.find(_self)) view->incarnation = std::max(_incarnation, seat->incarnation);
  if (const Retired* const last = view->retired(_self)) view->incarnation = std::max(_incarnation, last->incarnation);
  std::optional<Fence::Seat> held;
  if (const Member* const seat = view->list.find(_self); view->seated && seat->incarnation == view->incarnation)
    held = Fence::Seat{.version = view->version, .incarnation = seat->incarnation, .voters = voters_of(view->list), .fence = view->list.settings.fence};
  const bool out = voted();
  contract::Lock lock(_view_mutex);
  if (view->unread)
    _fence.superseded(now);
  else if (held)
    _fence.seated(std::move(*held), out, now);
  else
    _fence.unseated();
  _view = std::move(view);
}

bool ChainMember::seated() const {
  const Member* const seat = _reader.list().find(_self);
  return seat != nullptr && seat->mark == _log.mark();
}

std::optional<RecordHash> ChainMember::hash_at(uint64_t version) const {
  contract::Lock lock(_mutex);
  return _log.chain().hash_at(version);
}

StepAnswer ChainMember::answer(const StepAsk& ask) {
  contract::Lock lock(_mutex);
  StepState next = _log.step();
  StepAnswer answer = answer_step(_log.chain(), next, ask, _may_vote && seated());
  _counter = std::max(_counter, ask.ballot.counter);
  if (!answer.keep) return answer;
  const contract::TimePoint before = _time.now();
  if (!_log.keep(next).ok()) {
    StepAnswer none;
    none.said = StepSaid::may_not_vote;
    none.holds = answer.holds;
    return none;
  }
  if (voted()) {
    contract::Lock view(_view_mutex);
    _fence.voted_out(_log.chain().version(), before);
  }
  return answer;
}

void ChainMember::set_may_vote(bool may_vote) {
  contract::Lock lock(_mutex);
  _may_vote = may_vote;
  contract::Lock view(_view_mutex);
  _fence.set_may_vote(may_vote);
}

Learnt ChainMember::learn(std::span<const Bytes> records, const RecordHash& founding) {
  contract::Lock lock(_mutex);
  return take_records(records, founding);
}

Learnt ChainMember::take_records(std::span<const Bytes> records, const RecordHash& founding) {
  if (const auto held = _log.chain().founding(); held && *held != founding) return Learnt::other_founding;
  const uint64_t before = _log.chain().version();
  Learnt came = Learnt::nothing_new;
  for (const Bytes& record : records) {
    Link link;
    try {
      link = read_link(record);
    } catch (const net::DecodeError&) {
      came = Learnt::not_a_record;
      break;
    }
    const uint64_t newest = _log.chain().version();
    const RecordHash hash = hash_record(record);
    if (link.version == 0) {
      came = Learnt::not_a_record;
      break;
    }
    if (link.version <= newest) {
      if (_log.chain().hash_at(link.version) == hash) continue;
      came = Learnt::chains_differ;
      break;
    }
    if (link.version > newest + 1) {
      came = Learnt::gap;
      break;
    }
    if (newest == 0 && hash != founding) {
      came = Learnt::other_founding;
      break;
    }
    if (link.previous != _log.chain().hash_at(newest).value_or(RecordHash{})) {
      came = Learnt::chains_differ;
      break;
    }
    if (!_log.keep(record).ok()) {
      came = Learnt::not_kept;
      break;
    }
    _reader.take(record);
    came = Learnt::learnt;
  }
  if (_log.chain().version() != before) {
    _learnt_at = _time.now();
    _acknowledged.clear();
    show(_learnt_at);
    // What was held already, after what was new, does not make it less.
    if (came == Learnt::nothing_new) came = Learnt::learnt;
  }
  return came;
}

ChainQuestion ChainMember::question(const RecordHash& joining) const {
  const std::shared_ptr<const ChainView> now = view();
  return {.founding = now->version == 0 ? joining : now->founding, .holds = now->version, .hash = now->hash, .incarnation = now->incarnation};
}

ChainStanding ChainMember::stand(const NodeId& from, const ChainQuestion& question) const {
  contract::Lock lock(_mutex);
  const Chain& chain = _log.chain();
  ChainStanding standing;
  if (chain.version() == 0) return standing;
  standing.founding = *chain.founding();
  standing.holds = chain.version();
  standing.hash = *chain.hash_at(chain.version());
  if (standing.founding != question.founding) return standing;
  standing.voted = voted();
  const Member* seat = _reader.unread() ? nullptr : _reader.list().find(from);
  standing.acknowledges = !standing.voted && _may_vote && seated() && seat != nullptr && seat->incarnation == question.incarnation;
  // Above the newest here there is nothing to hold against the asker's.
  if (question.holds > chain.version()) return standing;
  standing.differs = question.holds > 0 && chain.hash_at(question.holds) != question.hash;
  if (!standing.differs) standing.records = chain.above(question.holds, most_records_bytes);
  return standing;
}

Learnt ChainMember::heard(const NodeId& from, const ChainQuestion& asked, contract::TimePoint sent, const ChainStanding& standing) {
  contract::Lock lock(_mutex);
  if (standing.founding != asked.founding) return Learnt::other_founding;
  if (standing.differs) return Learnt::chains_differ;
  const Learnt came = take_records(standing.records, asked.founding);
  const Chain& chain = _log.chain();
  if (const auto held = chain.hash_at(standing.holds); held && *held != standing.hash) return Learnt::chains_differ;
  if (!standing.acknowledges) return came;
  if (standing.holds == chain.version()) _acknowledged.insert(from);
  contract::Lock view(_view_mutex);
  _fence.acknowledged(from, standing.holds, asked.incarnation, sent);
  return came;
}

void ChainMember::outrun_by(const StepBallot& ballot) {
  contract::Lock lock(_mutex);
  _counter = std::max(_counter, ballot.counter);
}

MayBegin ChainMember::can_count() const {
  if (_log.chain().version() == 0) return MayBegin::not_a_member;
  if (_reader.unread()) return MayBegin::unread;
  return seated() ? MayBegin::now : MayBegin::not_a_member;
}

MayBegin ChainMember::paced() const {
  if (const MayBegin counted = can_count(); counted != MayBegin::now) return counted;
  if (_time.now() - _learnt_at < _reader.list().settings.heartbeat) return MayBegin::too_soon;
  const std::vector<NodeId> voters = voters_of(_reader.list());
  const std::set<NodeId>& said = _acknowledged;
  const bool enough = may_decide(voters, [this, &said](const NodeId& node) { return node == _self || said.contains(node); });
  return enough ? MayBegin::now : MayBegin::not_acknowledged;
}

MayBegin ChainMember::may_begin() const {
  contract::Lock lock(_mutex);
  return paced();
}

StepAttempt ChainMember::attempt(std::optional<Bytes> own) {
  const Chain& chain = _log.chain();
  if (_log.step().promised) _counter = std::max(_counter, _log.step().promised->counter);
  StepAsk ask{.founding = *chain.founding(),
              .out_of = chain.version(),
              .hash = *chain.hash_at(chain.version()),
              .ballot = {.counter = ++_counter, .node = _self, .epoch = _epoch},
              .record = {}};
  return {voters_of(_reader.list()), std::move(ask), std::move(own)};
}

std::optional<StepAttempt> ChainMember::propose(const StampedChange& change) {
  contract::Lock lock(_mutex);
  if (paced() != MayBegin::now) return std::nullopt;
  const Chain& chain = _log.chain();
  return attempt(link_record({.version = chain.version() + 1, .previous = *chain.hash_at(chain.version())}, encode_change(change)));
}

std::optional<StepAttempt> ChainMember::complete() {
  contract::Lock lock(_mutex);
  if (can_count() != MayBegin::now) return std::nullopt;
  return attempt(std::nullopt);
}

}  // namespace dannan::cluster
