//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/caspaxos.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

#include "dannan/agree/prefix.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"

namespace dannan::agree {

ReplicaSet ReplicaSet::of(std::vector<identity::NodeId> nodes, uint64_t version) {
  if (nodes.empty()) throw std::invalid_argument("a replica set has at least one node");
  std::sort(nodes.begin(), nodes.end());
  nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
  return {std::move(nodes), version};
}

bool ReplicaSet::contains(const identity::NodeId& node) const noexcept { return std::binary_search(nodes.begin(), nodes.end(), node); }

namespace {

auto is_in(const std::vector<identity::NodeId>& nodes) {
  return [&nodes](const identity::NodeId& node) { return std::find(nodes.begin(), nodes.end(), node) != nodes.end(); };
}

}  // namespace

bool ReplicaSet::may_decide(const std::vector<identity::NodeId>& answered) const { return may_decide(is_in(answered)); }

bool ReplicaSet::may_block(const std::vector<identity::NodeId>& with) const { return may_block(is_in(with)); }

std::vector<Ballot> descend(const Ballot& ballot, const std::vector<Ballot>& of) {
  std::vector<Ballot> out{ballot};
  if (ballot.zero()) return out;
  for (const auto& each : of) {
    if (out.size() == max_ancestry) break;
    out.push_back(each);
    if (each.zero()) break;
  }
  return out;
}

Slot slot_of(std::span<const uint8_t> name, uint32_t count) {
  if (count == 0 || count > max_slots) throw std::invalid_argument("a slot table holds 1 to 8192 slots");
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const auto byte : name) {
    hash ^= byte;
    hash *= 0x100000001b3ull;
  }
  return static_cast<Slot>(hash % count);
}

namespace {

Refusal refusal(std::string why) { return Refusal{std::move(why), std::nullopt, std::nullopt, std::nullopt}; }

Refusal served_elsewhere(std::string why, const SlotState& slot) { return Refusal{std::move(why), std::nullopt, slot.served, slot.pending_from}; }

bool in_either(const identity::NodeId& node, const ReplicaSet& set, const std::optional<ReplicaSet>& to) {
  return set.contains(node) || (to && to->contains(node));
}

// Refusals every request meets before its ballot is looked at: who may take part, and
// which set serves the slot.
std::optional<Refusal> admitted(const identity::NodeId& self, const identity::NodeId& from, const ReplicaSet& set, const std::optional<ReplicaSet>& to,
                                const Held& held, size_t names, const ReplicaSet& genesis) {
  if (held.states.size() != held.names.size() || held.names.size() < names) return refusal("the request and the state held name different counts");
  if (!in_either(self, set, to)) return refusal("this node is not in the replica set named");
  const auto& slot = held.slot;
  if (!in_either(from, set, to)) {
    const std::string why = "the sender is not in the replica set named";
    // A plain request's sender is told which set serves the slot, so it learns at once of a slot
    // that has come back to it. A move to the set it named, not yet settled, is not its to finish.
    const bool known = !to && slot.served && !(slot.served->version < set.version) && !(*slot.served == set && slot.pending_from);
    return known ? served_elsewhere(why, slot) : refusal(why);
  }
  if (!to) {
    // A record of an older configuration than the request's is a laggard's (it missed a
    // transfer and its settle): it promises, showing what it holds, and the proposer's proof
    // rule decides, as for an acceptor with no record.
    if (slot.served && *slot.served != set && !(slot.served->version < set.version)) return served_elsewhere("the slot is served by another replica set", slot);
    return std::nullopt;
  }
  if (!(to->version > set.version)) return refusal("a transfer's new set has a version above the old one's");
  // A node joining takes whatever a majority of the old set gives it: the old set's
  // members are the ones who vouch for the slot, so only their records are looked at.
  if (!set.contains(self)) return std::nullopt;
  if (!slot.served) {
    if (set != genesis) return refusal("the slot is recorded nowhere here, and only the genesis set moves an unrecorded slot");
    return std::nullopt;
  }
  // From the old set once its own move is settled, or again to the same new set.
  if (*slot.served == set && !slot.pending_from) return std::nullopt;
  if (*slot.served == *to && (!slot.pending_from || *slot.pending_from == set)) return std::nullopt;
  return served_elsewhere("the slot is served by another replica set", slot);
}

// The highest ballot held for the slot, its names and the floor: what a transfer passes.
Ballot highest_in_slot(const Held& held) {
  Ballot highest = std::max({held.floor, held.slot.promised, held.slot.forget_floor});
  for (const auto& state : held.states) highest = std::max({highest, state.promised, state.accepted});
  return highest;
}

// The same over the request's own names only: what a plain change passes.
Ballot highest_of(const Held& held, size_t names) {
  Ballot highest;
  for (size_t i = 0; i < names; ++i) highest = std::max({highest, held.states[i].promised, held.states[i].accepted});
  return highest;
}

// Raises the stamp floor kept, where the request asks, and answers with what both floors then are.
template <typename Request, typename Answer>
void raise_floors(const Request& request, SlotState& keep, Answer& answer) {
  if (!request.raise_stamp) return;
  keep.stamp_floor = std::max(keep.stamp_floor, *request.raise_stamp);
  answer.stamp_floor = keep.stamp_floor;
  answer.forget_floor = keep.forget_floor;
}

}  // namespace

PrepareStep on_prepare(const identity::NodeId& self, const identity::NodeId& from, const Prepare& request, const Held& held, const ReplicaSet& genesis) {
  PrepareStep out;
  const size_t names = request.to ? 0 : request.names.size();
  const size_t guards = request.to ? 0 : request.guards.size();
  if (auto refused = admitted(self, from, request.set, request.to, held, names + guards, genesis)) {
    out.answer.refused = std::move(refused);
    return out;
  }
  if (request.to && (!request.guards.empty() || request.prefix)) {
    out.answer.refused = refusal("a transfer is never guarded");
    return out;
  }
  // A plain change passes its names' and its guards' promises, the slot's transfer promise and both
  // floors; a transfer passes everything held in the slot. Above the forget floor, so whatever a reader is
  // told of it is below the reader's ballot, and below every later write of the name it read.
  // One with a prefix passes every promise under it too, and then holds the slot's promise.
  const Ballot highest =
      request.to ? highest_in_slot(held)
                 : std::max({highest_of(held, names + guards), held.slot.promised, held.slot.forget_floor, held.floor, request.prefix ? held.under : Ballot{}});
  if (!(request.ballot > highest)) {
    out.answer.refused = Refusal{"a higher ballot is promised", highest, std::nullopt, std::nullopt};
    return out;
  }
  const auto answered = request.to ? held.states.size() : names;
  for (size_t i = 0; i < answered; ++i)
    if (held.states[i].summary.size() > max_summary) {
      out.answer.refused = refusal("the store's summary of a name is over 64 bytes");
      return out;
    }
  // The set a state must have been accepted under to count. A transfer asked again, of an acceptor of
  // the new set that has it recorded, asks for what that set holds; one the move leaves out holds the old set's.
  const auto version = request.to && held.slot.served == request.to && request.to->contains(self) ? request.to->version : request.set.version;
  const auto answer_of = [&request, version](const AcceptorState& state) {
    if (!counts_for(state, version)) return NameState{};
    return NameState{state.accepted, request.values ? state.value : std::nullopt, state.changed_at, state.summary, holds_value(state), false, state.ancestry};
  };
  Held keep = held;
  out.answer.served = held.slot.served;
  out.answer.pending_from = held.slot.pending_from;
  if (request.to) {
    keep.slot.promised = request.ballot;
    for (size_t i = 0; i < held.states.size(); ++i) {
      if (!counts_for(held.states[i], version)) continue;
      out.answer.names.push_back(held.names[i]);
      out.answer.states.push_back(answer_of(held.states[i]));
    }
  } else {
    if (request.prefix) keep.slot.promised = request.ballot;
    for (size_t i = 0; i < names; ++i) {
      keep.states[i].promised = request.ballot;
      out.answer.states.push_back(answer_of(held.states[i]));
    }
    // A guard is promised as a name is, and answered with its state, never its value.
    for (size_t i = names; i < names + guards; ++i) {
      const auto& state = held.states[i];
      keep.states[i].promised = request.ballot;
      // Loaded with its value to tell an intent; kept with the store's value as it is.
      keep.states[i].has_value = holds_value(state);
      keep.states[i].value.reset();
      if (!counts_for(state, version)) {
        out.answer.guards.emplace_back();
        continue;
      }
      out.answer.guards.push_back(GuardState{state.accepted, state.changed_at, holds_value(state), state.value && is_intent(*state.value)});
    }
  }
  raise_floors(request, keep.slot, out.answer);
  out.keep = std::move(keep);
  return out;
}

AcceptStep on_accept(const identity::NodeId& self, const identity::NodeId& from, const Accept& request, const Held& held, const ReplicaSet& genesis) {
  AcceptStep out;
  const size_t names = request.names.size();
  const size_t guards = request.guards.size();
  if (auto refused = admitted(self, from, request.set, request.to, held, names + guards, genesis)) {
    out.answer.refused = std::move(refused);
    return out;
  }
  if ((guards > 0 || request.prefix) && (request.to || request.fast_from)) {
    out.answer.refused = refusal("only a plain change's prepared accept is guarded");
    return out;
  }

  const bool compact = !request.deltas.empty() || !request.held.empty();
  if (request.values.size() != names || request.changed_at.size() != names || (!request.deltas.empty() && request.deltas.size() != names) ||
      (!request.held.empty() && request.held.size() != names) || (compact && request.bases.size() != names) ||
      (!request.summaries.empty() && request.summaries.size() != names) || (!request.ancestry.empty() && request.ancestry.size() != names)) {
    out.answer.refused = refusal("the accept names, values and changes differ in count");
    return out;
  }
  // This accept again (resent, duplicated, or forget()'s check that every replica holds its
  // tombstone): every name it carries already accepted at its ballot, the slot recorded as it
  // leaves it. Answered as taken, nothing kept. A promise given since, the reservation the
  // accept itself made included, refuses no accept already taken (the review of 2026-11-17).
  const bool recorded = request.to ? held.slot.served == request.to : held.slot.served == request.set;
  if (names > 0 && recorded &&
      std::all_of(held.states.begin(), held.states.begin() + static_cast<std::ptrdiff_t>(names),
                  [&request](const AcceptorState& state) { return state.accepted == request.ballot; })) {
    // The floor was raised when it was taken; it may have risen since.
    if (request.raise_stamp) {
      out.answer.stamp_floor = held.slot.stamp_floor;
      out.answer.forget_floor = held.slot.forget_floor;
    }
    return out;
  }
  // After the resend above: a promise given since refuses no accept already taken.
  // A guard promised above the ballot: a change of its name has been prepared since this change's
  // prepare read it, and may commit first.
  if (guards > 0) {
    Ballot higher;
    for (size_t i = names; i < names + guards; ++i) higher = std::max(higher, held.states[i].promised);
    if (higher > request.ballot) {
      out.answer.refused = Refusal{"a guard's name is promised above the ballot", higher, std::nullopt, std::nullopt};
      return out;
    }
  }
  // As a guard's: a write under the prefix prepared since may commit first, and the revision be out of date.
  if (request.prefix && held.under > request.ballot) {
    out.answer.refused = Refusal{"a name under the guard's prefix is promised above the ballot", held.under, std::nullopt, std::nullopt};
    return out;
  }
  const auto delta_at = [&request](size_t i) { return !request.deltas.empty() && request.deltas[i].has_value(); };
  const auto held_at = [&request](size_t i) { return !request.held.empty() && request.held[i] != 0; };
  for (size_t i = 0; i < names; ++i)
    if ((delta_at(i) && (request.values[i] || held_at(i))) || (held_at(i) && request.values[i])) {
      out.answer.refused = refusal("an accept carries a name in two forms");
      return out;
    }
  // The fast path: nothing may have been prepared since its last ballot, here, for these
  // names or for the slot, and the slot is still the set's, settled.
  if (request.fast_from) {
    const auto& last = *request.fast_from;
    bool untouched = !request.to && held.slot.served == request.set && !held.slot.pending_from && !(held.slot.promised > last) && request.ballot > last &&
                     request.ballot > held.floor;
    // Still the reservation the last commit made, and nothing accepted since.
    for (size_t i = 0; i < names && untouched; ++i) untouched = held.states[i].promised == request.ballot && held.states[i].accepted == last;
    if (!untouched) {
      out.answer.refused = Refusal{std::string(fast_path_behind), std::max({highest_of(held, names), held.floor, held.slot.promised, held.slot.forget_floor}),
                                   std::nullopt, std::nullopt};
      return out;
    }
  }
  // Accepted at the ballot promised or above; equal is the same proposer's retry. Never at
  // or below the floor, and a plain change never at or below the slot's promise, but for the prepared
  // change with a prefix that made it: ballots are unique, so at that ballot it is that change. A
  // transfer is refused where anything in the slot, named or not, holds a higher ballot.
  const Ballot highest =
      request.to ? std::max(held.slot.promised, highest_in_slot(Held{held.slot, Ballot{}, held.names, held.states})) : highest_of(held, names);
  const bool below = request.ballot < highest || !(request.ballot > held.floor) || !(request.ballot > held.slot.forget_floor) ||
                     (!request.to && (request.prefix ? request.ballot < held.slot.promised : !(request.ballot > held.slot.promised)));
  if (below) {
    out.answer.refused =
        Refusal{"a higher ballot is promised", std::max({highest, held.floor, held.slot.promised, held.slot.forget_floor}), std::nullopt, std::nullopt};
    return out;
  }
  if (request.reserve && (request.to || !(*request.reserve > request.ballot))) {
    out.answer.refused = refusal("a reservation is a plain accept's, above its ballot");
    return out;
  }
  if (request.stamp) {
    if (request.to || !request.raise_stamp) {
      out.answer.refused = refusal("a stamp is a plain accept's, carried with the floor");
      return out;
    }
    // A raise at or above it may have been read already: the change is made again above.
    if (*request.stamp <= held.slot.stamp_floor) {
      out.answer.refused = refusal("the stamp is at or below the slot's stamp floor");
      out.answer.stamp_floor = held.slot.stamp_floor;
      out.answer.forget_floor = held.slot.forget_floor;
      return out;
    }
  }
  // A delta needs its base held here exactly; otherwise the name is asked for whole and
  // nothing is kept. A name already at this ballot is this accept again (resent, or replayed):
  // kept already, its delta never applied twice.
  // The ballot only likewise needs the value held here at its base.
  for (size_t i = 0; i < names; ++i)
    if ((delta_at(i) || held_at(i)) && held.states[i].accepted != request.ballot &&
        (held.states[i].accepted != request.bases[i] || (held_at(i) && !holds_value(held.states[i])) ||
         (!request.summaries.empty() && held.states[i].summary != request.summaries[i])))
      out.answer.need_whole.push_back(i);
  if (!out.answer.need_whole.empty()) return out;
  // The set a state held must count for to be merged with: as in a prepare's answer.
  const bool joins = request.to && request.to->contains(self);
  const auto version = recorded && joins ? request.to->version : request.set.version;
  Held keep = held;
  // Nothing is kept for a guard.
  keep.names.erase(keep.names.begin() + static_cast<std::ptrdiff_t>(names), keep.names.begin() + static_cast<std::ptrdiff_t>(names + guards));
  keep.states.erase(keep.states.begin() + static_cast<std::ptrdiff_t>(names), keep.states.begin() + static_cast<std::ptrdiff_t>(names + guards));
  for (size_t i = 0; i < names; ++i) {
    auto& state = keep.states[i];
    state.promised = request.reserve.value_or(request.ballot);
    // A node the move leaves out keeps the old set's: what it holds counts for no set it is not in.
    state.set_version = joins ? request.to->version : request.set.version;
    state.changed_at = request.changed_at[i];
    state.ancestry = request.ancestry.empty() ? std::vector<Ballot>{} : request.ancestry[i];
    if (held_at(i)) {
      // The value held stays as it is, at the new ballot.
      state.accepted = request.ballot;
      state.value.reset();
      state.has_value = true;
      continue;
    }
    if (delta_at(i)) {
      if (held.states[i].accepted == request.ballot) continue;
      // Applied by the store to what it holds at the base, and summarised.
      state.accepted = request.ballot;
      state.value.reset();
      state.has_value = true;
      state.summary.clear();
      state.delta = request.deltas[i];
      state.base = request.bases[i];
      continue;
    }
    state.accepted = request.ballot;
    state.value = request.values[i];
    state.has_value = request.values[i].has_value();
    state.replaces = replaced_by(held.states[i], version);
    // The store summarises the value it takes.
    state.summary.clear();
  }
  if (request.to) {
    // Pending until settled, unless this acceptor already holds the move settled.
    const bool settled = held.slot.served == request.to && !held.slot.pending_from;
    keep.slot.promised = request.ballot;
    keep.slot.served = request.to;
    keep.slot.pending_from = settled ? std::nullopt : std::optional<ReplicaSet>(request.set);
  } else {
    // The proposer had proof the set serves the slot: recorded, and settled.
    keep.slot.served = request.set;
    keep.slot.pending_from.reset();
  }
  // Never to the accept's own ballot or past it: no proposer is told a floor that high.
  if (request.raise_stamp && request.forget_floor < request.ballot) keep.slot.forget_floor = std::max(keep.slot.forget_floor, request.forget_floor);
  if (request.stamp) keep.slot.stamp_floor = std::max(keep.slot.stamp_floor, *request.stamp);
  raise_floors(request, keep.slot, out.answer);
  out.keep = std::move(keep);
  return out;
}

AcceptStep on_settle(const identity::NodeId& self, const identity::NodeId& from, const Settle& request, const Held& held) {
  AcceptStep out;
  if (!in_either(self, request.from, request.to)) {
    out.answer.refused = refusal("this node is not in the replica set named");
    return out;
  }
  if (!in_either(from, request.from, request.to)) {
    out.answer.refused = refusal("the sender is not in the replica set named");
    return out;
  }
  const auto& slot = held.slot;
  Held keep = held;
  if (slot.served == request.to && slot.pending_from == request.from) {
    keep.slot.pending_from.reset();
  } else if (slot.served == request.from && !slot.pending_from) {
    // Missed the transfer's accept: the move is committed, so it now refuses the old set.
    keep.slot.served = request.to;
  } else if (slot.pending_from == request.from && slot.served != request.to) {
    // A transfer out of the same set to another, which lost: at most one transfer out of a set
    // commits (their majorities of it share an acceptor, which takes only one), and a settle is
    // sent only after a commit. The record pending to the other set is dead.
    keep.slot.served = request.to;
    keep.slot.pending_from.reset();
  } else if (!slot.served && request.to.contains(self)) {
    keep.slot.served = request.to;
  } else {
    return out;  // already settled, or moved on since: nothing to keep
  }
  keep.slot.promised = std::max(keep.slot.promised, request.ballot);
  out.keep = std::move(keep);
  return out;
}

SeedStep on_seed(const identity::NodeId& self, const identity::NodeId& from, const Seed& request, const Held& held) {
  SeedStep out;
  const auto refused = [&out](Refusal why) {
    out.answer.refused = std::move(why);
    return out;
  };
  const size_t names = request.names.size();
  if (request.states.size() != names || held.states.size() != held.names.size() || held.names.size() < names)
    return refused(refusal("the seed and the state held name different counts"));
  if (!request.set.contains(from)) return refused(refusal("the sender is not in the replica set named"));
  const auto& slot = held.slot;
  if (slot.served && *slot.served != request.set && !(slot.served->version < request.set.version))
    return refused(served_elsewhere("the slot is served by another replica set", slot));
  if (request.set.contains(self)) return refused(refusal("this node is in the replica set named, and is not seeded"));
  Held keep{held.slot, held.floor, {}, {}};
  for (size_t i = 0; i < names; ++i) {
    const auto& given = request.states[i];
    const auto& mine = held.states[i];
    if (given.accepted == Ballot{}) continue;
    const bool same = mine.accepted == given.accepted && holds_value(mine) == (given.has_value || given.value) && mine.summary == given.summary;
    if (counts_for(mine, request.set.version) && (mine.accepted > given.accepted || same)) continue;
    if (given.has_value && !given.value) {
      out.answer.lacks.push_back(i);
      continue;
    }
    AcceptorState state;
    state.promised = std::max(mine.promised, given.accepted);
    state.accepted = given.accepted;
    // The store summarises the value it takes.
    state.value = given.value;
    state.has_value = given.value.has_value();
    state.changed_at = given.changed_at;
    state.ancestry = given.ancestry;
    state.set_version = request.set.version;
    state.replaces = replaced_by(mine, request.set.version);
    keep.names.push_back(held.names[i]);
    keep.states.push_back(std::move(state));
  }
  if (!keep.names.empty()) out.keep = std::move(keep);
  return out;
}

PurgeStep on_purge(const identity::NodeId& self, const identity::NodeId& from, const Purge& request, const Held& held) {
  PurgeStep out;
  out.keep = held;
  if (auto refused = admitted(self, from, request.set, std::nullopt, held, request.names.size(), request.set)) {
    out.refused = std::move(refused);
    return out;
  }
  for (size_t i = 0; i < request.names.size(); ++i) {
    auto& state = out.keep.states[i];
    // Only the tombstone itself: a newer write, or a state that never saw it, stays.
    if (state.accepted != request.ballot || holds_value(state)) continue;
    out.keep.floor = std::max({out.keep.floor, state.promised, state.accepted});
    if (!is_reserved(request.names[i])) out.keep.slot.forget_floor = std::max(out.keep.slot.forget_floor, state.changed_at);
    state = AcceptorState{};
    ++out.forgotten;
  }
  return out;
}

Attempt::Attempt(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, Change change, Reduce reduce, ReplicaSet genesis)
    : _prepare{std::move(set), std::nullopt, slot, ballot, std::move(names), true},
      _change(std::move(change)),
      _reduce(std::move(reduce)),
      _genesis(std::move(genesis)) {
  if (ballot.zero()) throw std::invalid_argument("a ballot's counter starts at one");
  if (!_change) throw std::invalid_argument("an attempt needs its change");
  _recipients = _prepare.set.nodes;
}

Attempt::Attempt(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, StampedChange change, ReplicaSet genesis)
    : Attempt(
          std::move(set), slot, ballot, std::move(names),
          [](std::span<const std::optional<Bytes>>) -> Changed { throw std::logic_error("a stamped change is handed its stamp"); }, {}, std::move(genesis)) {
  if (!change) throw std::invalid_argument("an attempt needs its change");
  if (_prepare.names.size() != 1) throw std::invalid_argument("a stamped change names one register");
  _stamped = std::move(change);
}

void Attempt::stamp_from(uint64_t from) {
  if (!_stamped) throw std::invalid_argument("only a stamped change has a stamp");
  if (!_heard.empty() || _accept) throw std::invalid_argument("a stamp's lowest is set before the first answer");
  _stamp_from = from;
}

Changed Attempt::run_change(std::span<const std::optional<Bytes>> values) {
  if (!_stamped) return _change(values);
  // Above every floor a promiser told: a stamp at or below one is refused there.
  if (_stamp_floor == std::numeric_limits<uint64_t>::max()) throw std::logic_error("the slot's stamp floor is at its highest, so no stamp is above it");
  const auto stamp = std::max(_stamp_from, _stamp_floor + 1);
  auto changed = _stamped(values, stamp);
  if (changed.repeatable) throw std::logic_error("a stamped change is never repeatable: made again, it would be made under another stamp");
  if (!changed.deltas.empty()) throw std::logic_error("a stamped change carries no deltas");
  if (!changed.decline) {
    _stamp = stamp;
    changed.stamp = std::max(changed.stamp, stamp);
  }
  return changed;
}

Attempt Attempt::transfer(ReplicaSet from, ReplicaSet to, Slot slot, Ballot ballot, Reduce reduce) {
  if (ballot.zero()) throw std::invalid_argument("a ballot's counter starts at one");
  if (!(to.version > from.version)) throw std::invalid_argument("a transfer's new set has a version above the old one's");
  Attempt out;
  out._prepare = Prepare{std::move(from), std::move(to), slot, ballot, {}, true};
  out._reduce = std::move(reduce);
  out._recipients = out._prepare.set.nodes;
  for (const auto& node : out._prepare.to->nodes)
    if (!out._prepare.set.contains(node)) out._recipients.push_back(node);
  std::sort(out._recipients.begin(), out._recipients.end());
  return out;
}

namespace {
// Each value's transaction id where it is a readable intent, empty bytes otherwise.
std::vector<Bytes> intent_ids(std::span<const std::optional<Bytes>> values) {
  std::vector<Bytes> out(values.size());
  for (size_t i = 0; i < values.size(); ++i) {
    if (!values[i] || !is_intent(*values[i])) continue;
    try {
      if (const auto intent = decode_intent(*values[i])) out[i].assign(intent->id.bytes.begin(), intent->id.bytes.end());
    } catch (const std::runtime_error&) {
      // A later build's lock: not one this build resolves.
    }
  }
  return out;
}
}  // namespace

Attempt Attempt::fast(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, Change change, Ballot last,
                      const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                      const std::vector<std::vector<Ballot>>& ancestry) {
  return made_fast(Attempt(std::move(set), slot, ballot, std::move(names), std::move(change), {}, ReplicaSet{}), last, values, changed_at, ancestry);
}

Attempt Attempt::fast(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, StampedChange change, uint64_t from, Ballot last,
                      const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                      const std::vector<std::vector<Ballot>>& ancestry) {
  Attempt out(std::move(set), slot, ballot, std::move(names), std::move(change), ReplicaSet{});
  out.stamp_from(from);
  return made_fast(std::move(out), last, values, changed_at, ancestry);
}

Attempt Attempt::made_fast(Attempt out, Ballot last, const std::vector<std::optional<Bytes>>& values, const std::vector<Ballot>& changed_at,
                           const std::vector<std::vector<Ballot>>& ancestry) {
  const auto slot = out._prepare.slot;
  const auto ballot = out._prepare.ballot;
  if (!(ballot > last)) throw std::invalid_argument("the fast path's ballot is above its last");
  if (values.size() != out._prepare.names.size() || changed_at.size() != out._prepare.names.size())
    throw std::invalid_argument("the fast path's last values name a different count");
  out._previous = changed_at;
  out._base_intents = intent_ids(values);
  auto changed = out.run_change(values);
  // Declined: the same values go back unchanged, an identity change, so the decline is a read.
  if (changed.decline) {
    out._declined_change = true;
    changed.values = values;
    changed.result.clear();
  }
  if (changed.values.size() != values.size()) throw std::logic_error("a change returned a different count of values");
  Accept accept{out._prepare.set, std::nullopt, slot, ballot, out._prepare.names, std::move(changed.values), {}, last, std::nullopt};
  for (size_t i = 0; i < values.size(); ++i) accept.changed_at.push_back(accept.values[i] == values[i] ? changed_at[i] : ballot);
  for (size_t i = 0; i < values.size(); ++i) accept.ancestry.push_back(descend(last, i < ancestry.size() ? ancestry[i] : std::vector<Ballot>{}));
  out._result = std::move(changed.result);
  if (!changed.decline) out._change_stamp = changed.stamp;
  accept.stamp = out._stamp;
  out._accept = std::move(accept);
  out._phase = Phase::accepting;
  return out;
}

Attempt Attempt::deltas(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, DeltaChange change, ReplicaSet genesis, identity::NodeId self) {
  if (ballot.zero()) throw std::invalid_argument("a ballot's counter starts at one");
  if (!change) throw std::invalid_argument("an attempt needs its change");
  Attempt out;
  out._prepare = Prepare{std::move(set), std::nullopt, slot, ballot, std::move(names), false};
  out._recipients = out._prepare.set.nodes;
  out._genesis = std::move(genesis);
  out._deltas_change = std::move(change);
  out._self = self;
  return out;
}

Attempt Attempt::fast_deltas(ReplicaSet set, Slot slot, Ballot ballot, std::vector<Name> names, DeltaChange change, Ballot last,
                             const std::vector<Bytes>& summaries, const std::vector<Ballot>& changed_at, bool local, identity::NodeId self,
                             const std::vector<std::vector<Ballot>>& ancestry) {
  if (!(ballot > last)) throw std::invalid_argument("the fast path's ballot is above its last");
  if (summaries.size() != names.size() || changed_at.size() != names.size()) throw std::invalid_argument("the fast path's last state names a different count");
  auto out = deltas(std::move(set), slot, ballot, std::move(names), std::move(change), ReplicaSet{}, self);
  const size_t count = out._prepare.names.size();
  std::vector<Base> bases;
  for (size_t i = 0; i < count; ++i) bases.push_back(Base{last, summaries[i], true, local});
  out._previous = changed_at;
  auto made = out._deltas_change(bases);
  if (made.decline) {
    out._declined = true;
    out._why = "declined";
    out._phase = Phase::refused;
    return out;
  }
  if ((!made.deltas.empty() && made.deltas.size() != count) || (!made.summaries.empty() && made.summaries.size() != count))
    throw std::logic_error("a value-less change returned a different count");
  made.deltas.resize(count);
  made.summaries.resize(count);
  out._names = out._prepare.names;
  std::vector<Ballot> at(count, last);
  std::vector<uint8_t> has_value(count, 1);
  std::vector<Ballot> moved;
  for (size_t i = 0; i < count; ++i) moved.push_back(made.deltas[i] ? ballot : changed_at[i]);
  auto accept = out.compact(std::move(made.deltas), at, summaries, has_value, moved);
  accept.fast_from = last;
  accept.ancestry.clear();
  for (size_t i = 0; i < count; ++i) accept.ancestry.push_back(descend(last, i < ancestry.size() ? ancestry[i] : std::vector<Ballot>{}));
  for (size_t i = 0; i < count; ++i)
    if (!made.summaries[i]) made.summaries[i] = summaries[i];
  out._new_summaries = std::move(made.summaries);
  out._result = std::move(made.result);
  out._accept = std::move(accept);
  out._phase = Phase::accepting;
  return out;
}

Accept Attempt::compact(std::vector<std::optional<Bytes>> deltas, const std::vector<Ballot>& bases, const std::vector<Bytes>& summaries,
                        const std::vector<uint8_t>& has_value, const std::vector<Ballot>& changed_at) const {
  const size_t count = _prepare.names.size();
  Accept accept{_prepare.set, std::nullopt, _prepare.slot, _prepare.ballot, _prepare.names, std::vector<std::optional<Bytes>>(count),
                changed_at,   std::nullopt, std::nullopt};
  accept.held.assign(count, 0);
  for (size_t i = 0; i < count; ++i)
    if (!deltas[i] && has_value[i]) accept.held[i] = 1;
  accept.deltas = std::move(deltas);
  accept.bases = bases;
  accept.summaries = summaries;
  if (_bases.size() == count) accept.ancestry = descended();
  return accept;
}

std::vector<std::vector<Ballot>> Attempt::descended() const {
  std::vector<std::vector<Ballot>> out;
  for (const auto& base : _bases) out.push_back(descend(base.accepted, base.ancestry));
  return out;
}

std::pair<Attempt::Earlier, const std::pair<Ballot, Bytes>*> Attempt::earlier() const {
  if (_own.empty() || _bases.empty()) return {Earlier::none, nullptr};
  const auto lowest = std::min_element(_own.begin(), _own.end(), [](const auto& a, const auto& b) { return a.first < b.first; })->first;
  const std::pair<Ballot, Bytes>* found = nullptr;
  bool every_in = true;
  bool every_out = true;
  for (const auto& base : _bases) {
    const auto chain = descend(base.accepted, base.ancestry);
    const std::pair<Ballot, Bytes>* hit = nullptr;
    for (const auto& each : _own)
      if (std::find(chain.begin(), chain.end(), each.first) != chain.end()) hit = &each;
    if (hit) {
      every_out = false;
      if (found && found->first != hit->first) every_in = false;
      if (!found) found = hit;
      continue;
    }
    every_in = false;
    // Not in it: known only where the ancestry reaches below every earlier accept.
    if (std::none_of(chain.begin(), chain.end(), [&lowest](const Ballot& each) { return each < lowest; })) every_out = false;
  }
  if (every_in && found) return {Earlier::in, found};
  if (every_out) return {Earlier::none, nullptr};
  return {Earlier::unknown, nullptr};
}

std::optional<Accept> Attempt::delta_bases() {
  const size_t count = _names.size();
  std::vector<Ballot> at;
  std::vector<Bytes> summaries;
  std::vector<uint8_t> has_value;
  std::vector<Ballot> changed_at;
  for (const auto& base : _bases) {
    at.push_back(base.accepted);
    summaries.push_back(base.summary);
    has_value.push_back(base.has_value ? 1 : 0);
    changed_at.push_back(base.changed_at);
  }
  _previous = changed_at;
  // An earlier accept of this change is in every base (its ancestry says so): its deltas are
  // already in. It is committed as it stands, the ballot only, never applied twice.
  const auto [found, own] = earlier();
  if (found == Earlier::in) {
    _result = own->second;
    _new_summaries.assign(summaries.begin(), summaries.end());
    return compact(std::vector<std::optional<Bytes>>(count), at, summaries, has_value, changed_at);
  }
  std::vector<Base> bases;
  for (size_t i = 0; i < count; ++i) {
    Base base{_bases[i].accepted, _bases[i].summary, _bases[i].has_value, false};
    const auto mine = std::find(_from[i].begin(), _from[i].end(), _self);
    if (mine != _from[i].end()) {
      const auto& answered = _per_name[i][static_cast<size_t>(mine - _from[i].begin())];
      base.local = answered.accepted == base.ballot && answered.summary == base.summary && answered.has_value == base.has_value;
    }
    bases.push_back(std::move(base));
  }
  auto made = _deltas_change(bases);
  if (made.decline) {
    _declined = true;
    _why = "declined";
    _phase = Phase::refused;
    return std::nullopt;
  }
  if ((!made.deltas.empty() && made.deltas.size() != count) || (!made.summaries.empty() && made.summaries.size() != count))
    throw std::logic_error("a value-less change returned a different count");
  made.deltas.resize(count);
  made.summaries.resize(count);
  for (size_t i = 0; i < count; ++i)
    if (!made.summaries[i] && !made.deltas[i]) made.summaries[i] = summaries[i];
  const bool any = std::any_of(made.deltas.begin(), made.deltas.end(), [](const std::optional<Bytes>& delta) { return delta.has_value(); });
  // As change_bases: a delta is never applied where an earlier one of this change may be.
  if (any && !made.repeatable && found == Earlier::unknown) {
    _unknown = true;
    _why = "an earlier accept of this change may be in the value found, so it is not applied again: its outcome is unknown";
    _phase = Phase::refused;
    return std::nullopt;
  }
  _new_summaries = std::move(made.summaries);
  _result = std::move(made.result);
  // A read whose promisers all answered every name with its base: chosen already, by them.
  // One with no changed_at of its own reads as the forget floor, so they must agree on that too.
  bool agreed = std::none_of(_bases.begin(), _bases.end(), [](const NameState& base) { return base.changed_at.zero(); }) ||
                std::all_of(_answers.begin(), _answers.end(), [this](const PrepareAnswer& answer) { return answer.forget_floor == _forget_floor; });
  for (size_t i = 0; i < count && agreed; ++i)
    for (const auto& answer : _per_name[i])
      if (answer.accepted != _bases[i].accepted || answer.summary != _bases[i].summary || answer.has_value != _bases[i].has_value) agreed = false;
  if (!any && agreed) {
    _accept = Accept{_prepare.set, std::nullopt, _prepare.slot, _prepare.ballot, _names, std::vector<std::optional<Bytes>>(count),
                     changed_at,   std::nullopt, std::nullopt};
    _accepted = _promised;
    _read_only = true;
    _phase = Phase::committed;
    return std::nullopt;
  }
  for (size_t i = 0; i < count; ++i)
    if (made.deltas[i]) changed_at[i] = _prepare.ballot;
  return compact(std::move(made.deltas), at, summaries, has_value, changed_at);
}

// Each recipient is heard once per phase; anything else (a stranger, a repeat) is ignored.
bool Attempt::counted(const identity::NodeId& from) {
  if (!std::binary_search(_recipients.begin(), _recipients.end(), from)) return false;
  if (std::find(_heard.begin(), _heard.end(), from) != _heard.end()) return false;
  _heard.push_back(from);
  return true;
}

void Attempt::catching_up(const identity::NodeId& self) {
  if (_prepare.to) throw std::invalid_argument("a transfer is no catching-up read");
  if (!_prepare.set.contains(self)) throw std::invalid_argument("a catching-up node is one of the set");
  if (_prepare.set.may_decide({self})) throw std::invalid_argument("a catching-up node that may decide by itself cannot learn from the others what it decided");
  if (!_heard.empty() || _accept) throw std::invalid_argument("an attempt catches up from before its first answer");
  _catching_up = self;
  std::erase(_recipients, self);
}

bool Attempt::enough(const std::vector<identity::NodeId>& nodes) const {
  return _prepare.set.may_decide(nodes) && (!_prepare.to || _prepare.to->may_decide(nodes));
}

void Attempt::refuse(const identity::NodeId& from, const Refusal& refusal) {
  _refusers.push_back(from);
  if (refusal.higher && (!_higher || *refusal.higher > *_higher)) _higher = refusal.higher;
  if (_why.empty()) _why = refusal.why;
  // Served by a configuration as new as this attempt's or newer: this attempt's set is wrong.
  // An older one is a laggard's record, refused like any other.
  if (refusal.serving && !(refusal.serving->version < _prepare.set.version)) {
    // A record of another set held only pending may be a transfer that lost and never
    // committed (the review of 2026-11-17): one acceptor's word, counted as one refusal. Only
    // when every refusal that ends the attempt names that one set is it taken as the set.
    if (refusal.pending_from && *refusal.serving != _prepare.set) {
      if (*refusal.pending_from == _prepare.set && (!_moving || _moving->version < refusal.serving->version)) _moving = refusal.serving;
      if (!_pending_elsewhere || *_pending_elsewhere == *refusal.serving) {
        _pending_elsewhere = refusal.serving;
        ++_pending_count;
      }
    } else {
      _serving = refusal.serving;
      _moving.reset();
      // The set this attempt starts from is the target of an unfinished transfer: the
      // runtime finishes it, then tries again.
      if (refusal.pending_from && *refusal.serving == _prepare.set) _unfinished = refusal.pending_from;
      _phase = Phase::refused;
      return;
    }
  }
  // Too many refusals for either set to decide; a catching-up node, which is not asked, gives no more than one that refused.
  auto lost = _refusers;
  if (_catching_up) lost.push_back(*_catching_up);
  if (_prepare.set.may_block(lost) || (_prepare.to && _prepare.to->may_block(lost))) {
    if (_pending_elsewhere && _pending_count == _refusers.size()) _serving = _pending_elsewhere;
    _phase = Phase::refused;
  }
}

std::optional<Accept> Attempt::on_prepare(const identity::NodeId& from, const PrepareAnswer& answer) {
  if (_phase != Phase::preparing || !counted(from)) return std::nullopt;
  if (answer.refused) {
    refuse(from, *answer.refused);
    return std::nullopt;
  }
  const bool shaped =
      _prepare.to ? answer.states.size() == answer.names.size()
                  : answer.states.size() == _prepare.names.size() && answer.guards.size() == _prepare.guards.size() && answer.revision.empty() == !_prefix;
  if (!shaped) {
    refuse(from,
           Refusal{"a prepare answer named a different count, or told a revision not asked for or none that was", std::nullopt, std::nullopt, std::nullopt});
    return std::nullopt;
  }
  _promised.push_back(from);
  _answers.push_back(answer);
  told_floors(answer);
  if (!enough(_promised)) return std::nullopt;
  if (!_guards.empty() && guards_broken()) return std::nullopt;
  if (_prefix && !prefix_holds()) return std::nullopt;
  return proceed();
}

std::optional<Accept> Attempt::proceed() {
  auto accept = _prepare.to ? transfer_accept() : plain_accept();
  if (!accept) return std::nullopt;
  return accepting(std::move(*accept));
}

void Attempt::guard_prefix(PrefixGuard guard, Revise revise, std::optional<std::vector<PrefixEntry>> before) {
  if (_prepare.to) throw std::invalid_argument("a transfer is never guarded");
  if (_phase != Phase::preparing || !_heard.empty() || _accept) throw std::invalid_argument("guards are set before the prepare is answered");
  if (guard.revision.empty() || !revise) throw std::invalid_argument("a prefix guard needs a revision, and a way to make one");
  _prepare.prefix = guard.prefix;
  // A revision is of the forget floor too.
  if (!_prepare.raise_stamp) _prepare.raise_stamp = 0;
  _prefix = std::move(guard);
  _revise = std::move(revise);
  _before = std::move(before);
}

bool Attempt::prefix_holds() {
  if (std::all_of(_answers.begin(), _answers.end(), [this](const PrepareAnswer& answer) { return answer.revision == _prefix->revision; })) {
    // Each name is the same at all of them, whatever ballot each has it accepted at.
    std::vector<PrefixEntry> entries;
    for (size_t i = 0; i < _prepare.names.size(); ++i) {
      const auto& state = _answers.front().states[i];
      if (!state.accepted.zero()) entries.push_back({_prepare.names[i], state.accepted, state.changed_at, state.has_value || state.value, false});
    }
    note_before(entries);
    return true;
  }
  // All alike and not the guard's: known altered, unless what altered it may be this change itself.
  const auto& first = _answers.front().revision;
  if (_own.empty() && std::all_of(_answers.begin(), _answers.end(), [&first](const PrepareAnswer& answer) { return answer.revision == first; })) {
    prefix_altered(first);
    return false;
  }
  _comparing = _promised;
  _phase = Phase::comparing;
  return false;
}

void Attempt::prefix_altered(Bytes found) {
  _prefix_found = std::move(found);
  _prefix_failed = true;
  _guard_failed = true;
  _why = "a name under the guard's prefix was altered since its revision";
  _phase = Phase::refused;
}

bool Attempt::own_write(const PrefixEntry& entry) const {
  return std::find(_prepare.names.begin(), _prepare.names.end(), entry.name) != _prepare.names.end() &&
         std::any_of(_own.begin(), _own.end(), [&entry](const auto& each) { return each.first == entry.changed_at; });
}

void Attempt::note_before(const std::vector<PrefixEntry>& entries) {
  if (_before) return;
  _before.emplace();
  for (const auto& entry : entries)
    if (under(entry.name, _prefix->prefix) && std::find(_prepare.names.begin(), _prepare.names.end(), entry.name) != _prepare.names.end())
      _before->push_back(entry);
}

std::optional<Accept> Attempt::told_prefix(const identity::NodeId& from, PrefixHeld held) {
  if (_phase != Phase::comparing) return std::nullopt;
  const auto asked = std::find(_comparing.begin(), _comparing.end(), from);
  if (asked == _comparing.end()) return std::nullopt;
  _comparing.erase(asked);
  _told_held.push_back(std::move(held));
  _told_by.push_back(from);
  if (!_comparing.empty()) return std::nullopt;
  // Each name's highest: a majority promised, so no change of one is chosen that is not there or below it, and one
  // read above the ballot has another changed_at.
  auto merged = merge(_told_by, _told_held, _prepare.set);
  PrefixHeld found{merged.forget_floor, std::move(merged.entries)};
  PrefixHeld judged{found.forget_floor, {}};
  for (const auto& entry : found.entries) {
    if (!_before || !own_write(entry)) {
      judged.entries.push_back(entry);
      continue;
    }
    const auto was = std::find_if(_before->begin(), _before->end(), [&entry](const PrefixEntry& each) { return each.name == entry.name; });
    if (was != _before->end()) judged.entries.push_back(*was);
  }
  if (_revise(judged) != _prefix->revision) {
    prefix_altered(_revise(found));
    return std::nullopt;
  }
  note_before(judged.entries);
  return proceed();
}

void Attempt::untold_prefix(std::string why) {
  if (_phase != Phase::comparing) return;
  _comparing.clear();
  _why = std::move(why);
  _phase = Phase::refused;
}

void Attempt::guard(std::vector<Guard> guards) {
  if (_prepare.to) throw std::invalid_argument("a transfer is never guarded");
  if (_phase != Phase::preparing || !_heard.empty() || _accept) throw std::invalid_argument("guards are set before the prepare is answered");
  std::set<Name, NameBefore> seen(_prepare.names.begin(), _prepare.names.end());
  for (const auto& each : guards)
    if (!seen.insert(each.name).second) throw std::invalid_argument("a guard names one of the change's names, or another guard's");
  _prepare.guards.clear();
  for (const auto& each : guards) _prepare.guards.push_back(each.name);
  _guards = std::move(guards);
}

void Attempt::take_held(std::vector<Guard> held) {
  if (_phase != Phase::preparing || !_heard.empty() || _accept) throw std::invalid_argument("guards are taken as held before the prepare is answered");
  for (const auto& each : held)
    if (std::none_of(_guards.begin(), _guards.end(), [&](const Guard& guard) { return guard.name == each.name; }))
      throw std::invalid_argument("only a guard's name is taken as held");
  _held_guards = std::move(held);
}

void Attempt::raise_stamp(uint64_t stamp) {
  if (!_heard.empty()) throw std::invalid_argument("the stamp floor is raised from before the first answer");
  _prepare.raise_stamp = stamp;
  // The fast path has its accept already.
  if (_accept) _accept->raise_stamp = std::max(stamp, _change_stamp);
}

bool Attempt::guards_broken() {
  // Each guard's state is its highest-ballot answer's, as a name's base is: a majority promised, so no
  // change of the name is chosen that is not there or below it.
  _guard_states.clear();
  for (size_t i = 0; i < _guards.size(); ++i) {
    const GuardState* best = nullptr;
    for (const auto& answer : _answers)
      if (!best || answer.guards[i].accepted > best->accepted) best = &answer.guards[i];
    _guard_states.push_back(*best);
  }
  const auto taken = [this](size_t i) {
    return _guard_states[i].intent &&
           std::find(_held_guards.begin(), _held_guards.end(), Guard{_guards[i].name, _guard_states[i].changed_at}) != _held_guards.end();
  };
  for (size_t i = 0; i < _guards.size(); ++i)
    if (_guard_states[i].intent && !taken(i)) {
      _guard_intent = true;
      _why = "a guard's name is held by a transaction's intent";
      _phase = Phase::refused;
      return true;
    }
  for (size_t i = 0; i < _guards.size(); ++i)
    // One with no changed_at of its own was never written or is forgotten: only the floor the caller read says
    // which. Exactly that floor: a changed_at above it may be one that never committed.
    if (!taken(i) && (_guard_states[i].changed_at.zero() ? _forget_floor : _guard_states[i].changed_at) != _guards[i].changed_at) {
      _guard_failed = true;
      _why = "a guard's name was altered since its ballot";
      _phase = Phase::refused;
      return true;
    }
  return false;
}

Accept Attempt::accepting(Accept accept) {
  // A plain change's accept carries its guards' names, for each acceptor to check their promises.
  if (!_prepare.to) {
    accept.guards = _prepare.guards;
    accept.prefix = _prepare.prefix;
  }
  // The highest floor any promiser holds, so a transfer's goes to every node of the new set.
  if (_prepare.raise_stamp) {
    accept.raise_stamp = std::max({*_prepare.raise_stamp, _stamp_floor, _change_stamp});
    accept.forget_floor = _forget_floor;
  }
  _accept = accept;
  _phase = Phase::accepting;
  _heard.clear();
  _refusers.clear();
  _pending_elsewhere.reset();
  _pending_count = 0;
  _moving.reset();
  _why.clear();
  return accept;
}

bool Attempt::value_less() {
  if (_phase != Phase::preparing || !_promised.empty() || _accept) return false;
  _prepare.values = false;
  return true;
}

std::optional<Accept> Attempt::fetched(size_t id, Bytes value, bool past) {
  if (_phase != Phase::fetching) return std::nullopt;
  const auto wanted = std::find_if(_wanted.begin(), _wanted.end(), [id](const Wanted& each) { return each.id == id; });
  if (wanted == _wanted.end() || (past && !wanted->since)) return std::nullopt;
  if (wanted->answer) {
    auto& answer = _per_name[wanted->name][*wanted->answer];
    answer.value = std::move(value);
    answer.past = past;
  } else {
    _bases[wanted->name].value = std::move(value);
  }
  _wanted.erase(wanted);
  if (!_wanted.empty()) return std::nullopt;
  // Reduced, asking for more (fetching again), refused, or the accept.
  auto accept = reduce_names();
  if (!accept) return std::nullopt;
  return accepting(std::move(*accept));
}

void Attempt::unfetched(std::string why) {
  if (_phase != Phase::fetching) return;
  _wanted.clear();
  _why = std::move(why);
  _phase = Phase::refused;
}

std::optional<Accept> Attempt::plain_accept() {
  const auto& set = _prepare.set;
  const auto settled = std::any_of(_answers.begin(), _answers.end(), [&set](const PrepareAnswer& a) { return a.served == set && !a.pending_from; });
  const auto unrecorded = std::all_of(_answers.begin(), _answers.end(), [](const PrepareAnswer& a) { return !a.served; });
  if (!settled && !(unrecorded && set == _genesis)) {
    const auto pending = std::find_if(_answers.begin(), _answers.end(), [&set](const PrepareAnswer& a) { return a.served == set && a.pending_from; });
    if (pending != _answers.end()) {
      _unfinished = pending->pending_from;
      _serving = set;
      _why = "a transfer of the slot to this set is unfinished";
    } else {
      _why = "no acceptor of this set holds the slot as served by it";
    }
    _phase = Phase::refused;
    return std::nullopt;
  }
  // Each name's answers, in promise order.
  _names = _prepare.names;
  _per_name.clear();
  _from.clear();
  for (size_t i = 0; i < _names.size(); ++i) {
    std::vector<NameState> answers;
    for (const auto& each : _answers) answers.push_back(each.states[i]);
    _per_name.push_back(std::move(answers));
    _from.push_back(_promised);
  }
  return gather();
}

std::optional<Accept> Attempt::gather() {
  // Each name's base: the answer with the highest accepted ballot.
  const size_t count = _names.size();
  _bases.clear();
  for (const auto& answers : _per_name)
    _bases.push_back(*std::max_element(answers.begin(), answers.end(), [](const NameState& a, const NameState& b) { return a.accepted < b.accepted; }));
  // Each base whose last change too few of the set hold for it to be known committed: adopted.
  _adopted.assign(count, 0);
  if (!_prepare.to)
    for (size_t i = 0; i < count; ++i) {
      const auto& at = _bases[i].changed_at;
      if (at.zero()) continue;
      std::vector<identity::NodeId> holding;
      for (size_t a = 0; a < _per_name[i].size(); ++a)
        if (_per_name[i][a].changed_at == at) holding.push_back(_from[i][a]);
      _adopted[i] = _prepare.set.may_decide(holding) ? 0 : 1;
    }
  // Value-less: a base that holds a value is fetched, by its ballot, from a promiser that
  // answered holding exactly that ballot. One that holds none (never written, or a
  // tombstone) needs nothing.
  _wanted.clear();
  _current.assign(count, std::nullopt);
  _asked.assign(count, {});
  // A value-less change fetches nothing: it never sees a value.
  if (!_prepare.values && !_deltas_change)
    for (size_t i = 0; i < count; ++i)
      if (_bases[i].has_value && !_bases[i].value) want(i, std::nullopt, _bases[i], std::nullopt);
  if (!_wanted.empty()) {
    _phase = Phase::fetching;
    return std::nullopt;
  }
  return reduce_names();
}

void Attempt::want(size_t name, std::optional<size_t> answer, const NameState& of, std::optional<Bytes> since) {
  Wanted wanted{_next_wanted++, name, _names[name], answer, of.accepted, std::move(since), {}};
  // Holders of exactly that state: its ballot, and its summary, since a merge write outside
  // agreement leaves acceptors at one ballot with different values, told apart by summary.
  const auto& answers = _per_name[name];
  for (size_t at = 0; at < answers.size(); ++at) {
    const auto& state = answers[at];
    if (state.has_value && state.accepted == of.accepted && state.summary == of.summary) wanted.holders.push_back(_from[name][at]);
  }
  std::sort(wanted.holders.begin(), wanted.holders.end());
  _wanted.push_back(std::move(wanted));
}

std::optional<Accept> Attempt::reduce_names() {
  const size_t count = _names.size();
  if (_deltas_change) return delta_bases();
  if (!_reduce) {
    std::vector<std::optional<Bytes>> current;
    for (const auto& base : _bases) current.push_back(base.value);
    if (_prepare.to) return transfer_bases(std::move(current));
    return change_bases(std::move(current));
  }
  // Each name not yet reduced; a reduction that needs more asks, and is called again once it
  // is in. Every answer is asked for at most once per name, so this ends.
  for (size_t i = 0; i < count; ++i) {
    while (!_current[i]) {
      auto reduced = _reduce(_bases[i], _per_name[i]);
      if (reduced.need.empty()) {
        _current[i].emplace(std::move(reduced.value));
        break;
      }
      bool fetching = false;
      for (auto& need : reduced.need) {
        auto& answers = _per_name[i];
        auto& asked = _asked[i];
        if (need.answer >= answers.size() || std::find(asked.begin(), asked.end(), need.answer) != asked.end()) {
          _why = "the owner's reduction asked for an answer it was given, or that does not exist";
          _phase = Phase::refused;
          return std::nullopt;
        }
        asked.push_back(need.answer);
        auto& answer = answers[need.answer];
        // Nothing held: given as it is. The base's state, whole: the base's value.
        if (!answer.has_value || answer.value) continue;
        if (!need.since && answer.accepted == _bases[i].accepted && answer.summary == _bases[i].summary) {
          answer.value = _bases[i].value;
          continue;
        }
        want(i, need.answer, answer, std::move(need.since));
        fetching = true;
      }
      if (fetching) break;
    }
  }
  if (!_wanted.empty()) {
    _phase = Phase::fetching;
    return std::nullopt;
  }
  std::vector<std::optional<Bytes>> current;
  for (auto& value : _current) current.push_back(std::move(*value));
  if (_prepare.to) return transfer_bases(std::move(current));
  return change_bases(std::move(current));
}

std::optional<Accept> Attempt::change_bases(std::vector<std::optional<Bytes>> current) {
  const auto& set = _prepare.set;
  const size_t count = _prepare.names.size();
  const auto& bases = _bases;
  _previous.clear();
  for (const auto& base : bases) _previous.push_back(base.changed_at);
  _base_intents = intent_ids(current);
  // An earlier accept of this change is in every base (its ancestry says so, whoever built on
  // it since): the change is already in the values, which are committed as they are (reduced,
  // with an owner's reduction), with that attempt's result.
  const auto [found, own] = count > 0 ? earlier() : std::pair<Earlier, const std::pair<Ballot, Bytes>*>{Earlier::none, nullptr};
  if (found == Earlier::in) {
    Accept accept{set, std::nullopt, _prepare.slot, _prepare.ballot, _prepare.names, current, {}, std::nullopt, std::nullopt};
    for (const auto& base : bases) accept.changed_at.push_back(base.changed_at);
    accept.ancestry = descended();
    note_unchanged(accept);
    _result = own->second;
    _found_own = own->first;
    return accept;
  }
  if (_told_bases) {
    _told_bases->clear();
    for (const auto& base : bases)
      if (!base.changed_at.zero())
        _told_bases->emplace_back(base.changed_at);
      else
        _told_bases->push_back(_prepare.raise_stamp ? std::optional(_forget_floor) : std::nullopt);
  }
  auto changed = run_change(current);
  // Another proposer may have built on an earlier accept of this change: applied again, it
  // could be in the value twice. Only a repeatable change goes on. A decline is no exception:
  // made over a value that may hold this change's own earlier accept, it could refuse what was
  // in fact taken (a TOTP step written once, then called a replay).
  if (!changed.repeatable && found == Earlier::unknown) {
    _unknown = true;
    _why = "an earlier accept of this change may be in the value found, so it is not applied again: its outcome is unknown";
    _phase = Phase::refused;
    return std::nullopt;
  }
  // Declined: nothing is applied; the attempt commits the values it found unchanged, an identity
  // change, so the decline is as strict as a read.
  if (changed.decline) {
    _declined_change = true;
    Accept accept{set, std::nullopt, _prepare.slot, _prepare.ballot, _prepare.names, std::move(current), {}, std::nullopt, std::nullopt};
    for (const auto& base : bases) accept.changed_at.push_back(base.changed_at);
    accept.ancestry = descended();
    note_unchanged(accept);
    _result.clear();
    return accept;
  }
  if (changed.values.size() != count) throw std::logic_error("a change returned a different count of values");
  if (!changed.deltas.empty() && changed.deltas.size() != count) throw std::logic_error("a change returned a different count of deltas");
  Accept accept{set, std::nullopt, _prepare.slot, _prepare.ballot, _prepare.names, std::move(changed.values), {}, std::nullopt, std::nullopt};
  for (size_t i = 0; i < count; ++i)
    // Unaltered, a value keeps the ballot that last changed it: a stable fencing token.
    accept.changed_at.push_back(accept.values[i] == bases[i].value ? bases[i].changed_at : _prepare.ballot);
  accept.ancestry = descended();
  // Each delta is against the base the change was given.
  if (std::any_of(changed.deltas.begin(), changed.deltas.end(), [](const std::optional<Bytes>& delta) { return delta.has_value(); })) {
    accept.deltas = std::move(changed.deltas);
    for (const auto& base : bases) accept.bases.push_back(base.accepted);
  }
  accept.stamp = _stamp;
  note_unchanged(accept);
  _result = std::move(changed.result);
  _change_stamp = changed.stamp;
  return accept;
}

void Attempt::note_unchanged(const Accept& accept) {
  // A value held and left as it was can go to its holders as the ballot only.
  _unchanged.assign(_names.size(), 0);
  for (size_t i = 0; i < _names.size(); ++i) _unchanged[i] = _bases[i].has_value && _bases[i].value && accept.values[i] == _bases[i].value ? 1 : 0;
}

std::optional<Accept> Attempt::transfer_accept() {
  // Every name the promisers who vouch for the slot hold, in byte order; a promiser that lacks one
  // answers it as never accepted. The old set's members vouch, and a joining node only once it has
  // the new set recorded: this move was made before, and the newest write may be on the joining
  // nodes alone. Any other joining node may be a former member, with names forgotten since it left.
  // Where a promiser knows the move to be settled, only the nodes that have it recorded vouch: the
  // new set serves the slot, every write since is on a majority of it, and a straggler of the old set
  // may hold what it has forgotten, as may a node the move left out, which hears of no write since: only
  // the new set's nodes vouch then. Forgetting a name settles every replica, so a quorum says so.
  // Keyed by the bytes as a string (GCC 14 at -O3 misreads a map of byte
  // vectors' compare).
  std::map<std::string, std::vector<NameState>> by_name;
  const bool settled = std::any_of(_answers.begin(), _answers.end(), [this](const PrepareAnswer& a) { return a.served == _prepare.to && !a.pending_from; });
  const auto vouches = [this, settled](size_t at) {
    const bool has = _answers[at].served == _prepare.to;
    return settled ? has && _prepare.to->contains(_promised[at]) : has || _prepare.set.contains(_promised[at]);
  };
  for (size_t at = 0; at < _answers.size(); ++at)
    if (vouches(at))
      for (const auto& name : _answers[at].names) by_name.try_emplace(std::string(name.begin(), name.end()), _answers.size());
  // Each state is filed under its own name, found the one way: a name that is carried cannot go without it.
  for (size_t at = 0; at < _answers.size(); ++at)
    for (size_t i = 0; i < _answers[at].names.size(); ++i) {
      const auto& name = _answers[at].names[i];
      const auto held = by_name.find(std::string(name.begin(), name.end()));
      if (held != by_name.end()) held->second[at] = _answers[at].states[i];
    }
  _names.clear();
  _per_name.clear();
  _from.clear();
  for (auto& [key, answers] : by_name) {
    _names.emplace_back(key.begin(), key.end());
    // A node that does not vouch is asked for nothing but whether it holds the newest already (a
    // store's own catch-up), so it is not sent the value.
    Ballot newest;
    Bytes summary;
    for (size_t at = 0; at < answers.size(); ++at)
      if (vouches(at) && answers[at].accepted > newest) {
        newest = answers[at].accepted;
        summary = answers[at].summary;
      }
    for (size_t at = 0; at < answers.size(); ++at)
      if (!vouches(at) && (answers[at].accepted != newest || answers[at].summary != summary)) answers[at] = NameState{};
    _per_name.push_back(std::move(answers));
    _from.push_back(_promised);
  }
  return gather();
}

Accept Attempt::transfer_bases(std::vector<std::optional<Bytes>> current) {
  Accept accept{_prepare.set, _prepare.to, _prepare.slot, _prepare.ballot, _names, std::move(current), {}, std::nullopt, std::nullopt};
  for (const auto& base : _bases) accept.changed_at.push_back(base.changed_at);
  accept.ancestry = descended();
  note_unchanged(accept);
  return accept;
}

bool Attempt::shows_other(size_t name, const identity::NodeId& node) const {
  const auto other = [&base = _bases[name]](const NameState& answered) {
    return answered.accepted != base.accepted || answered.summary != base.summary || !answered.has_value;
  };
  const auto& from = _from[name];
  if (const auto at = std::find(from.begin(), from.end(), node); at != from.end()) return other(_per_name[name][static_cast<size_t>(at - from.begin())]);
  const auto late = _late.find(node);
  return late != _late.end() && other(late->second[name]);
}

void Attempt::promised_late(const identity::NodeId& from, const PrepareAnswer& answer) {
  if (_phase == Phase::preparing || _prepare.to || answer.refused || answer.states.size() != _prepare.names.size()) return;
  if (!std::binary_search(_recipients.begin(), _recipients.end(), from) || std::find(_promised.begin(), _promised.end(), from) != _promised.end()) return;
  auto& shown = _late[from];
  shown = answer.states;
  for (auto& state : shown) state.value.reset();
}

bool Attempt::known_lacking(const identity::NodeId& node) const {
  for (size_t i = 0; i < _bases.size() && i < _from.size(); ++i)
    if (_bases[i].has_value && shows_other(i, node)) return true;
  return false;
}

Accept Attempt::accept_for(const identity::NodeId& node, Accept accept) const {
  // A value-less change has no whole value to send: every recipient gets the compact accept,
  // and one lacking a base asks for it whole.
  if (_deltas_change) return accept;
  const size_t count = accept.names.size();
  if (count != _names.size() || _bases.size() != count) return accept;
  const auto whole = _whole.find(node);
  std::vector<std::optional<Bytes>> deltas(count);
  std::vector<uint8_t> held(count, 0);
  std::vector<Ballot> bases(count);
  std::vector<Bytes> summaries(count);
  bool any = false;
  for (size_t i = 0; i < count; ++i) {
    if (!_bases[i].has_value) continue;
    if (whole != _whole.end() && std::find(whole->second.begin(), whole->second.end(), i) != whole->second.end()) continue;
    // What `node` answered for this name, if it promised: the base's ballot and summary. One
    // not heard from is assumed to hold it; the rule asks whole where it does not.
    if (shows_other(i, node)) continue;
    bases[i] = _bases[i].accepted;
    summaries[i] = _bases[i].summary;
    if (i < _unchanged.size() && _unchanged[i]) {
      held[i] = 1;
    } else if (!accept.deltas.empty() && accept.deltas[i]) {
      deltas[i] = accept.deltas[i];
    } else {
      continue;
    }
    accept.values[i].reset();
    any = true;
  }
  if (any) {
    accept.deltas = std::move(deltas);
    accept.held = std::move(held);
    accept.bases = std::move(bases);
    accept.summaries = std::move(summaries);
  } else {
    accept.deltas.clear();
    accept.held.clear();
    accept.bases.clear();
    accept.summaries.clear();
  }
  return accept;
}

std::vector<identity::NodeId> Attempt::due() {
  std::vector<identity::NodeId> out;
  if (!_accept || (_phase != Phase::accepting && _phase != Phase::committed)) return out;
  const auto& old = _prepare.set;
  const bool taken = old.may_decide(_accepted);
  for (const auto& node : _recipients)
    if ((old.contains(node) || taken) && std::find(_sent.begin(), _sent.end(), node) == _sent.end()) out.push_back(node);
  _sent.insert(_sent.end(), out.begin(), out.end());
  return out;
}

std::optional<Accept> Attempt::on_accept(const identity::NodeId& from, const AcceptAnswer& answer) {
  // Committed, it still records who else accepted: the evidence names them all.
  if (_phase == Phase::committed && !answer.refused && answer.need_whole.empty() && counted(from)) {
    _accepted.push_back(from);
    told_floors(answer);
    return std::nullopt;
  }
  // A member may ask for a value whole after the change has committed without it: it is sent it all the same, or a joining
  // node would serve the slot with the value missing, and the second of two would never hold what the first decided alone.
  const bool late = _phase == Phase::committed;
  if ((_phase != Phase::accepting && !late) || !_accept) return std::nullopt;
  if (!answer.refused && !answer.need_whole.empty()) {
    if (!std::binary_search(_recipients.begin(), _recipients.end(), from) || std::find(_heard.begin(), _heard.end(), from) != _heard.end()) return std::nullopt;
    // A value-less change has nothing whole to send: the acceptor is named, for its owner to
    // catch up, and not counted.
    if (_deltas_change) {
      if (late) return std::nullopt;
      counted(from);
      _need_whole_nodes.push_back(from);
      refuse(from, refusal("the acceptor needs a name whole, which a value-less change does not carry"));
      return std::nullopt;
    }
    // Asked whole again for a name already sent whole: nothing more to send.
    auto& whole = _whole[from];
    bool more = false;
    for (const auto i : answer.need_whole) {
      if (i >= _accept->names.size() || std::find(whole.begin(), whole.end(), i) != whole.end()) {
        more = false;
        break;
      }
      whole.push_back(i);
      more = true;
    }
    if (more) return accept_for(from, *_accept);
    if (late) return std::nullopt;
    counted(from);
    refuse(from, refusal("the acceptor asked whole for what it was sent whole"));
    return std::nullopt;
  }
  if (late || !counted(from)) return std::nullopt;
  if (answer.refused) {
    // A stamp refused at the floor: the next attempt stamps above it.
    if (_accept->stamp && answer.stamp_floor) _stamp_refused = std::max(_stamp_refused, *answer.stamp_floor);
    refuse(from, *answer.refused);
    return std::nullopt;
  }
  _accepted.push_back(from);
  told_floors(answer);
  if (enough(_accepted)) _phase = Phase::committed;
  return std::nullopt;
}

}  // namespace dannan::agree
