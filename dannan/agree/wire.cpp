//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/wire.h"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace dannan::agree {
namespace {

// Every message begins with its own version, so a later one can be refused by name.
constexpr uint8_t message_version = 1;

using net::DecodeError;
using net::Reader;
using net::Writer;

void put(Writer& out, const Ballot& ballot) {
  out.u64(ballot.counter);
  out.fixed(ballot.node.bytes);
  out.fixed(ballot.epoch.bytes);
}

Ballot get_ballot(Reader& in) {
  Ballot out;
  out.counter = in.u64();
  out.node.bytes = in.fixed<16>();
  out.epoch.bytes = in.fixed<16>();
  return out;
}

// A value's ancestry: a count, then the ballots.
void put_ancestry(Writer& out, const std::vector<Ballot>& ancestry) {
  if (ancestry.size() > max_ancestry) throw std::invalid_argument("an ancestry holds at most 16 ballots");
  out.u8(static_cast<uint8_t>(ancestry.size()));
  for (const auto& ballot : ancestry) put(out, ballot);
}

std::vector<Ballot> get_ancestry(Reader& in) {
  const auto count = in.u8();
  if (count > max_ancestry) throw DecodeError("an ancestry of " + std::to_string(count) + " ballots");
  std::vector<Ballot> out;
  for (uint8_t i = 0; i < count; ++i) out.push_back(get_ballot(in));
  return out;
}

void put(Writer& out, const ReplicaSet& set) {
  out.u64(set.version);
  out.u16(static_cast<uint16_t>(set.nodes.size()));
  for (const auto& node : set.nodes) out.fixed(node.bytes);
}

ReplicaSet get_set(Reader& in) {
  ReplicaSet out;
  out.version = in.u64();
  const auto count = in.u16();
  if (count == 0 || count > max_replicas) throw DecodeError("a replica set of " + std::to_string(count) + " nodes");
  for (uint16_t i = 0; i < count; ++i) {
    identity::NodeId node;
    node.bytes = in.fixed<16>();
    // Sorted and unique as made, so no decoder accepts two spellings of one set.
    if (!out.nodes.empty() && !(out.nodes.back() < node)) throw DecodeError("a replica set's nodes out of order");
    out.nodes.push_back(node);
  }
  return out;
}

void put(Writer& out, const std::optional<ReplicaSet>& set) {
  out.u8(set ? 1 : 0);
  if (set) put(out, *set);
}

std::optional<ReplicaSet> get_optional_set(Reader& in, const char* what) {
  const auto present = in.u8();
  if (present > 1) throw DecodeError(std::string(what) + "'s presence is 0 or 1");
  if (!present) return std::nullopt;
  return get_set(in);
}

void put(Writer& out, const std::optional<Bytes>& value) {
  out.u8(value ? 1 : 0);
  if (value) out.bytes(*value);
}

std::optional<Bytes> get_value(Reader& in) {
  const auto present = in.u8();
  if (present > 1) throw DecodeError("a value's presence is 0 or 1");
  if (!present) return std::nullopt;
  return in.bytes(max_value);
}

Slot get_slot(Reader& in) {
  const auto slot = in.u32();
  if (slot >= max_slots) throw DecodeError("slot " + std::to_string(slot) + " is past the largest table");
  return slot;
}

void put_names(Writer& out, const std::vector<Name>& names) {
  out.u32(static_cast<uint32_t>(names.size()));
  for (const auto& name : names) out.bytes(name);
}

// None is allowed: a transfer's prepare and founding name no register.
std::vector<Name> get_names(Reader& in) {
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("a message naming " + std::to_string(count) + " registers");
  std::vector<Name> out;
  out.reserve(count);
  for (uint32_t i = 0; i < count; ++i) out.push_back(in.bytes(max_name));
  return out;
}

void put_states(Writer& out, const std::vector<NameState>& states) {
  out.u32(static_cast<uint32_t>(states.size()));
  for (const auto& state : states) {
    put(out, state.accepted);
    put(out, state.value);
    put(out, state.changed_at);
    if (state.summary.size() > max_summary) throw std::invalid_argument("a summary is at most 64 bytes");
    out.bytes(state.summary);
    out.u8(state.has_value || state.value ? 1 : 0);
    put_ancestry(out, state.ancestry);
  }
}

std::vector<NameState> get_states(Reader& in) {
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("the states of " + std::to_string(count) + " registers");
  std::vector<NameState> out;
  for (uint32_t i = 0; i < count; ++i) {
    NameState state;
    state.accepted = get_ballot(in);
    state.value = get_value(in);
    state.changed_at = get_ballot(in);
    state.summary = in.bytes(max_summary);
    const auto held = in.u8();
    if (held > 1) throw DecodeError("a name's has-value is 0 or 1");
    state.has_value = held == 1;
    if (state.value && !state.has_value) throw DecodeError("a value carried for a name that holds none");
    state.ancestry = get_ancestry(in);
    out.push_back(std::move(state));
  }
  return out;
}

void put(Writer& out, const std::optional<Refusal>& refusal) {
  out.u8(refusal ? 1 : 0);
  if (!refusal) return;
  out.string(refusal->why);
  out.u8(refusal->higher ? 1 : 0);
  if (refusal->higher) put(out, *refusal->higher);
  put(out, refusal->serving);
  put(out, refusal->pending_from);
}

std::optional<Refusal> get_refusal(Reader& in) {
  const auto present = in.u8();
  if (present > 1) throw DecodeError("a refusal's presence is 0 or 1");
  if (!present) return std::nullopt;
  Refusal out;
  out.why = in.string(max_why);
  const auto higher = in.u8();
  if (higher > 1) throw DecodeError("a higher ballot's presence is 0 or 1");
  if (higher) out.higher = get_ballot(in);
  out.serving = get_optional_set(in, "a serving set");
  out.pending_from = get_optional_set(in, "a pending set");
  return out;
}

// A plain prepare's or accept's trailing guard names: absent when unguarded, never written empty, never a
// transfer's or a fast accept's, each distinct from the others.
// A list of none is written only where a stamp floor follows.
std::vector<Name> get_guards(Reader& in, bool unguarded) {
  if (in.remaining() == 0) return {};
  auto guards = get_names(in);
  if (guards.empty() && in.remaining() == 0) throw DecodeError("no guards written as a list of none");
  if (guards.empty()) return guards;
  if (unguarded) throw DecodeError("a transfer or a fast accept is never guarded");
  if (std::set<Name, NameBefore>(guards.begin(), guards.end()).size() != guards.size()) throw DecodeError("a guard named twice");
  return guards;
}

std::optional<uint64_t> get_stamp(Reader& in) {
  if (in.remaining() == 0) return std::nullopt;
  return in.u64();
}

// A prefix guard's, after the floors and never without them, as a revision is of the forget floor: absent, or the prefix, which may
// be empty.
std::optional<Bytes> get_prefix(Reader& in, bool unguarded) {
  if (in.remaining() == 0) return std::nullopt;
  if (unguarded) throw DecodeError("a transfer or a fast accept is never guarded");
  return in.bytes(max_name);
}

template <typename Request>
void put_prefix(Writer& out, const Request& request) {
  if (!request.prefix) return;
  if (!request.raise_stamp) throw std::invalid_argument("a prefix guard asks for the floors");
  if (request.prefix->size() > max_name) throw std::invalid_argument("a prefix is at most a name's length");
  out.bytes(*request.prefix);
}

// A prepare's and an accept's trailing guards and stamp: as a 0.15.0 message without both, which refuses either.
template <typename Request>
void put_trailing(Writer& out, const Request& request) {
  if (!request.guards.empty() || request.raise_stamp) put_names(out, request.guards);
  if (request.raise_stamp) out.u64(*request.raise_stamp);
}

void open(Reader& in) {
  const auto version = in.u8();
  if (version != message_version) throw DecodeError("an agreement message of version " + std::to_string(version));
}

}  // namespace

net::Bytes encode(const PrepareMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.prepare.set);
  put(out, message.prepare.to);
  out.u32(message.prepare.slot);
  put(out, message.prepare.ballot);
  put_names(out, message.prepare.names);
  out.u8(message.prepare.values ? 1 : 0);
  // Trailing, and only when guarded: an unguarded prepare is the bytes 0.15.0 wrote, and a 0.15.0 node refuses a
  // guarded one as undecodable rather than take it unguarded.
  put_trailing(out, message.prepare);
  put_prefix(out, message.prepare);
  return out.take();
}

net::Bytes encode(const AcceptMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.accept.set);
  put(out, message.accept.to);
  out.u32(message.accept.slot);
  put(out, message.accept.ballot);
  put_names(out, message.accept.names);
  for (const auto& value : message.accept.values) put(out, value);
  for (const auto& changed : message.accept.changed_at) put(out, changed);
  out.u8(message.accept.fast_from ? 1 : 0);
  if (message.accept.fast_from) put(out, *message.accept.fast_from);
  out.u8(message.accept.reserve ? 1 : 0);
  if (message.accept.reserve) put(out, *message.accept.reserve);
  // Compact forms: none, or one entry per name: 0 whole, 1 a base ballot and the delta, 2 a
  // base ballot only (already held).
  const auto& accept = message.accept;
  const auto count = accept.names.size();
  const bool compact = !accept.deltas.empty() || !accept.held.empty();
  if ((!accept.deltas.empty() && accept.deltas.size() != count) || (!accept.held.empty() && accept.held.size() != count) ||
      (compact && accept.bases.size() != count) || (!accept.summaries.empty() && accept.summaries.size() != count))
    throw std::invalid_argument("an accept's deltas name a different count");
  out.u8(compact ? 1 : 0);
  if (compact)
    for (size_t i = 0; i < count; ++i) {
      const bool held = !accept.held.empty() && accept.held[i];
      const bool delta = !accept.deltas.empty() && accept.deltas[i];
      out.u8(held ? 2 : delta ? 1 : 0);
      if (!held && !delta) continue;
      put(out, accept.bases[i]);
      const auto& summary = accept.summaries.empty() ? Bytes{} : accept.summaries[i];
      if (summary.size() > max_summary) throw std::invalid_argument("a base's summary is at most 64 bytes");
      out.bytes(summary);
      if (delta && !held) out.bytes(*accept.deltas[i]);
    }
  // Each new value's ancestry: none, or one per name.
  if (!accept.ancestry.empty() && accept.ancestry.size() != count) throw std::invalid_argument("an accept's ancestry names a different count");
  out.u8(accept.ancestry.empty() ? 0 : 1);
  for (const auto& each : accept.ancestry) put_ancestry(out, each);
  // Trailing, and only when guarded, as the prepare's; the forget floor with the stamp, never alone.
  put_trailing(out, accept);
  if (accept.raise_stamp) put(out, accept.forget_floor);
  // Then, where either follows the floors, a form byte: 1 a prefix guard's prefix, 2 a stamped change's stamp, in that order.
  if (accept.prefix || accept.stamp) {
    if (!accept.raise_stamp) throw std::invalid_argument("a prefix guard or a stamp asks for the floors");
    out.u8(static_cast<uint8_t>((accept.prefix ? 1 : 0) | (accept.stamp ? 2 : 0)));
    if (accept.prefix) {
      if (accept.prefix->size() > max_name) throw std::invalid_argument("a prefix is at most a name's length");
      out.bytes(*accept.prefix);
    }
    if (accept.stamp) out.u64(*accept.stamp);
  }
  return out.take();
}

net::Bytes encode(const PurgeMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.purge.set);
  out.u32(message.purge.slot);
  put(out, message.purge.ballot);
  put_names(out, message.purge.names);
  return out.take();
}

net::Bytes encode(const SettleMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.settle.from);
  put(out, message.settle.to);
  out.u32(message.settle.slot);
  put(out, message.settle.ballot);
  return out.take();
}

PurgeMessage decode_purge(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  PurgeMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.purge.set = get_set(in);
  out.purge.slot = get_slot(in);
  out.purge.ballot = get_ballot(in);
  out.purge.names = get_names(in);
  in.finish();
  return out;
}

SettleMessage decode_settle(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  SettleMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.settle.from = get_set(in);
  out.settle.to = get_set(in);
  out.settle.slot = get_slot(in);
  out.settle.ballot = get_ballot(in);
  in.finish();
  return out;
}

net::Bytes encode(const SeedMessage& message) {
  const auto& seed = message.seed;
  if (seed.states.size() != seed.names.size()) throw std::invalid_argument("a seed's states name a different count");
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, seed.set);
  out.u32(seed.slot);
  put_names(out, seed.names);
  put_states(out, seed.states);
  return out.take();
}

SeedMessage decode_seed(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  SeedMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.seed.set = get_set(in);
  out.seed.slot = get_slot(in);
  out.seed.names = get_names(in);
  for (size_t i = 1; i < out.seed.names.size(); ++i)
    if (!name_before(out.seed.names[i - 1], out.seed.names[i])) throw DecodeError("a seed's names out of order");
  out.seed.states = get_states(in);
  if (out.seed.states.size() != out.seed.names.size()) throw DecodeError("a seed's states name a different count");
  in.finish();
  return out;
}

net::Bytes encode(const SeedAnswer& answer) {
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  out.u32(static_cast<uint32_t>(answer.lacks.size()));
  for (const auto i : answer.lacks) out.u32(static_cast<uint32_t>(i));
  return out.take();
}

SeedAnswer decode_seed_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  SeedAnswer out;
  out.refused = get_refusal(in);
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("an answer lacking " + std::to_string(count) + " names");
  for (uint32_t i = 0; i < count; ++i) {
    const auto index = in.u32();
    if (index >= max_names || (!out.lacks.empty() && index <= out.lacks.back())) throw DecodeError("a name lacked past the largest seed, or out of order");
    out.lacks.push_back(index);
  }
  if (out.refused && !out.lacks.empty()) throw DecodeError("a refusal that also lacks names");
  in.finish();
  return out;
}

net::Bytes encode(const PrepareAnswer& answer) {
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  put(out, answer.served);
  put(out, answer.pending_from);
  put_names(out, answer.names);
  put_states(out, answer.states);
  // Trailing, and only for a guarded prepare's: each guard's state, never its value.
  if (!answer.guards.empty() || answer.stamp_floor) {
    out.u32(static_cast<uint32_t>(answer.guards.size()));
    for (const auto& guard : answer.guards) {
      put(out, guard.accepted);
      put(out, guard.changed_at);
      out.u8(static_cast<uint8_t>((guard.has_value ? 1 : 0) | (guard.intent ? 2 : 0)));
    }
  }
  if (answer.stamp_floor) {
    out.u64(*answer.stamp_floor);
    put(out, answer.forget_floor);
  }
  if (!answer.revision.empty()) {
    if (!answer.stamp_floor || answer.revision.size() > max_revision) throw std::invalid_argument("a revision follows the floors, at most 65 bytes");
    out.bytes(answer.revision);
  }
  return out.take();
}

net::Bytes encode(const AcceptAnswer& answer) {
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  out.u32(static_cast<uint32_t>(answer.need_whole.size()));
  for (const auto i : answer.need_whole) out.u32(static_cast<uint32_t>(i));
  if (answer.stamp_floor) {
    out.u64(*answer.stamp_floor);
    put(out, answer.forget_floor);
  }
  return out.take();
}

net::Bytes encode(const PrefixMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.set);
  out.u32(message.slot);
  out.bytes(message.prefix);
  out.u8(message.after ? 1 : 0);
  if (message.after) out.bytes(*message.after);
  out.u32(message.limit);
  return out.take();
}

PrefixMessage decode_prefix(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  PrefixMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.set = get_set(in);
  out.slot = get_slot(in);
  out.prefix = in.bytes(max_name);
  const auto after = in.u8();
  if (after > 1) throw DecodeError("a prefix page's start's presence is 0 or 1");
  if (after) out.after = in.bytes(max_name);
  if (out.after && !under(*out.after, out.prefix)) throw DecodeError("a prefix page from a name that is not under it");
  out.limit = in.u32();
  if (out.limit == 0 || out.limit > max_names_page) throw DecodeError("a prefix page of " + std::to_string(out.limit) + " names");
  in.finish();
  return out;
}

net::Bytes encode(const PrefixAnswer& answer) {
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  if (answer.refused) return out.take();
  put(out, answer.served);
  put(out, answer.pending_from);
  put(out, answer.held.forget_floor);
  out.u32(static_cast<uint32_t>(answer.held.entries.size()));
  for (const auto& entry : answer.held.entries) {
    out.bytes(entry.name);
    put(out, entry.accepted);
    put(out, entry.changed_at);
    out.u8(static_cast<uint8_t>((entry.has_value ? 1 : 0) | (entry.intent ? 2 : 0)));
  }
  out.u8(answer.more ? 1 : 0);
  return out.take();
}

PrefixAnswer decode_prefix_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  PrefixAnswer out;
  out.refused = get_refusal(in);
  if (!out.refused) {
    out.served = get_optional_set(in, "a served set");
    out.pending_from = get_optional_set(in, "a pending set");
    if (out.pending_from && !out.served) throw DecodeError("a move of a slot that is not recorded");
    out.held.forget_floor = get_ballot(in);
    const auto count = in.u32();
    if (count > max_names_page) throw DecodeError("a prefix page of " + std::to_string(count) + " names");
    for (uint32_t i = 0; i < count; ++i) {
      PrefixEntry entry;
      entry.name = in.bytes(max_name);
      if (!out.held.entries.empty() && !name_before(out.held.entries.back().name, entry.name)) throw DecodeError("a prefix page out of order");
      entry.accepted = get_ballot(in);
      entry.changed_at = get_ballot(in);
      if (entry.accepted.zero() || entry.changed_at > entry.accepted) throw DecodeError("a prefix page's name never accepted, or altered above its ballot");
      const auto flags = in.u8();
      if (flags > 3) throw DecodeError("a name's flags are has-value and intent");
      entry.has_value = (flags & 1) != 0;
      entry.intent = (flags & 2) != 0;
      if (entry.intent && !entry.has_value) throw DecodeError("an intent on a name that holds no value");
      out.held.entries.push_back(std::move(entry));
    }
    const auto more = in.u8();
    if (more > 1 || (more && count == 0)) throw DecodeError("names past a prefix page is 0 or 1, and 1 only after a name");
    out.more = more == 1;
  }
  in.finish();
  return out;
}

PrepareMessage decode_prepare(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  PrepareMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.prepare.set = get_set(in);
  out.prepare.to = get_optional_set(in, "a transfer's set");
  out.prepare.slot = get_slot(in);
  out.prepare.ballot = get_ballot(in);
  out.prepare.names = get_names(in);
  // A transfer is answered with every name held, so it names none itself.
  if (out.prepare.to && !out.prepare.names.empty()) throw DecodeError("a transfer's prepare names registers");
  const auto values = in.u8();
  if (values > 1) throw DecodeError("a prepare's values wanted is 0 or 1");
  out.prepare.values = values == 1;
  out.prepare.guards = get_guards(in, out.prepare.to.has_value());
  out.prepare.raise_stamp = get_stamp(in);
  out.prepare.prefix = get_prefix(in, out.prepare.to.has_value());
  in.finish();
  return out;
}

AcceptMessage decode_accept(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  AcceptMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.accept.set = get_set(in);
  out.accept.to = get_optional_set(in, "a transfer's set");
  out.accept.slot = get_slot(in);
  out.accept.ballot = get_ballot(in);
  out.accept.names = get_names(in);
  for (size_t i = 0; i < out.accept.names.size(); ++i) out.accept.values.push_back(get_value(in));
  for (size_t i = 0; i < out.accept.names.size(); ++i) out.accept.changed_at.push_back(get_ballot(in));
  const auto fast = in.u8();
  if (fast > 1) throw DecodeError("a fast path's presence is 0 or 1");
  if (fast) out.accept.fast_from = get_ballot(in);
  const auto reserved = in.u8();
  if (reserved > 1) throw DecodeError("a reservation's presence is 0 or 1");
  if (reserved) out.accept.reserve = get_ballot(in);
  // The fast path is a plain change's alone.
  if ((out.accept.fast_from || out.accept.reserve) && out.accept.to) throw DecodeError("a transfer on the fast path");
  const auto deltas = in.u8();
  if (deltas > 1) throw DecodeError("an accept's deltas' presence is 0 or 1");
  if (deltas) {
    const auto count = out.accept.names.size();
    out.accept.deltas.resize(count);
    out.accept.held.resize(count, 0);
    out.accept.bases.resize(count);
    out.accept.summaries.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const auto form = in.u8();
      if (form > 2) throw DecodeError("a name's form is 0, 1 or 2");
      if (!form) continue;
      out.accept.bases[i] = get_ballot(in);
      out.accept.summaries[i] = in.bytes(max_summary);
      if (form == 1)
        out.accept.deltas[i] = in.bytes(max_value);
      else
        out.accept.held[i] = 1;
      if (out.accept.values[i]) throw DecodeError("a name carried in two forms");
    }
  }
  const auto ancestry = in.u8();
  if (ancestry > 1) throw DecodeError("an accept's ancestry's presence is 0 or 1");
  if (ancestry)
    for (size_t i = 0; i < out.accept.names.size(); ++i) out.accept.ancestry.push_back(get_ancestry(in));
  out.accept.guards = get_guards(in, out.accept.to || out.accept.fast_from);
  out.accept.raise_stamp = get_stamp(in);
  if (out.accept.raise_stamp) out.accept.forget_floor = get_ballot(in);
  if (!(out.accept.forget_floor < out.accept.ballot) && !out.accept.forget_floor.zero()) throw DecodeError("a forget floor not below the accept's ballot");
  if (in.remaining() > 0) {
    const auto form = in.u8();
    if (form == 0 || form > 3) throw DecodeError("an accept's trailing form is a prefix, a stamp or both");
    if (form & 1) {
      if (out.accept.to || out.accept.fast_from) throw DecodeError("a transfer or a fast accept is never guarded");
      out.accept.prefix = in.bytes(max_name);
    }
    if (form & 2) {
      if (out.accept.to) throw DecodeError("a transfer is never stamped");
      out.accept.stamp = in.u64();
    }
  }
  in.finish();
  return out;
}

PrepareAnswer decode_prepare_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  PrepareAnswer out;
  out.refused = get_refusal(in);
  out.served = get_optional_set(in, "a served set");
  out.pending_from = get_optional_set(in, "a pending set");
  out.names = get_names(in);
  out.states = get_states(in);
  if (in.remaining() > 0) {
    const auto count = in.u32();
    if ((count == 0 && in.remaining() == 0) || count > max_names) throw DecodeError("the states of " + std::to_string(count) + " guards");
    for (uint32_t i = 0; i < count; ++i) {
      GuardState guard;
      guard.accepted = get_ballot(in);
      guard.changed_at = get_ballot(in);
      const auto flags = in.u8();
      if (flags > 3) throw DecodeError("a guard's flags are has-value and intent");
      guard.has_value = (flags & 1) != 0;
      guard.intent = (flags & 2) != 0;
      if (guard.intent && !guard.has_value) throw DecodeError("an intent on a guard that holds no value");
      out.guards.push_back(guard);
    }
  }
  out.stamp_floor = get_stamp(in);
  if (out.stamp_floor) out.forget_floor = get_ballot(in);
  if (out.refused && out.stamp_floor) throw DecodeError("a refusal that also tells the stamp floor");
  if (in.remaining() > 0) {
    out.revision = in.bytes(max_revision);
    if (out.revision.empty()) throw DecodeError("no revision written as one of no bytes");
  }
  in.finish();
  return out;
}

AcceptAnswer decode_accept_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  AcceptAnswer out;
  out.refused = get_refusal(in);
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("an answer needing " + std::to_string(count) + " names whole");
  for (uint32_t i = 0; i < count; ++i) {
    const auto index = in.u32();
    if (index >= max_names) throw DecodeError("a name needed whole past the largest accept");
    out.need_whole.push_back(index);
  }
  if (out.refused && !out.need_whole.empty()) throw DecodeError("a refusal that also needs names whole");
  out.stamp_floor = get_stamp(in);
  if (out.stamp_floor) out.forget_floor = get_ballot(in);
  // A refusal tells the floor only where a stamp at or below it was refused.
  if (out.stamp_floor && !out.need_whole.empty()) throw DecodeError("an accept needing names whole that also tells the stamp floor");
  in.finish();
  return out;
}

net::Bytes encode(const FetchMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.set);
  out.u32(message.slot);
  out.bytes(message.name);
  put(out, message.ballot);
  out.u64(message.offset);
  if (message.since && message.since->size() > max_summary) throw std::invalid_argument("a fetch's since is a summary, at most 64 bytes");
  put(out, message.since);
  put(out, message.to);
  if (message.summaries) out.u8(1);
  if (message.restart) {
    if (!message.summaries) throw std::invalid_argument("a fetch begun again asks for summaries, as only a change of summary begins one again");
    out.u64(message.restart->total);
    out.u64(message.restart->wait_ms);
  }
  return out.take();
}

net::Bytes encode(const FetchAnswer& answer) {
  if (answer.piece.size() > max_piece) throw std::invalid_argument("a fetched piece is at most 1 MiB");
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  out.u8(answer.held ? 1 : 0);
  out.u64(answer.total);
  out.u64(answer.offset);
  out.bytes(answer.piece);
  out.u8(answer.past ? 1 : 0);
  if (answer.summary) {
    if (answer.summary->size() > max_summary) throw std::invalid_argument("a fetched piece's summary is at most 64 bytes");
    out.bytes(*answer.summary);
  }
  return out.take();
}

FetchMessage decode_fetch(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  FetchMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.set = get_set(in);
  out.slot = get_slot(in);
  out.name = in.bytes(max_name);
  out.ballot = get_ballot(in);
  out.offset = in.u64();
  if (out.offset > max_value) throw DecodeError("a fetch's offset is past the largest value");
  const auto since = in.u8();
  if (since > 1) throw DecodeError("a fetch's since's presence is 0 or 1");
  if (since) out.since = in.bytes(max_summary);
  out.to = get_optional_set(in, "a transfer's set");
  if (in.remaining() > 0) {
    if (in.u8() != 1) throw DecodeError("a fetch's summaries flag is written only when set");
    out.summaries = true;
  }
  if (in.remaining() > 0) {
    FetchMessage::Restart restart;
    restart.total = in.u64();
    if (restart.total > max_value) throw DecodeError("a fetch begun again tells a total past the largest value");
    restart.wait_ms = in.u64();
    out.restart = restart;
  }
  in.finish();
  return out;
}

FetchAnswer decode_fetch_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  FetchAnswer out;
  out.refused = get_refusal(in);
  const auto held = in.u8();
  if (held > 1) throw DecodeError("a fetch's held is 0 or 1");
  out.held = held == 1;
  out.total = in.u64();
  out.offset = in.u64();
  out.piece = in.bytes(max_piece);
  const auto past = in.u8();
  if (past > 1) throw DecodeError("a fetch's past is 0 or 1");
  out.past = past == 1;
  if (in.remaining() > 0) out.summary = in.bytes(max_summary);
  in.finish();
  if (out.total > max_value) throw DecodeError("a fetched value over the largest value");
  if (!out.held && (out.total || out.offset || !out.piece.empty() || out.past || out.summary)) throw DecodeError("a fetch not held carries a piece");
  if (out.offset > out.total || out.piece.size() > out.total - out.offset) throw DecodeError("a fetched piece outside its value");
  return out;
}

bool name_before(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept {
  const auto common = std::min(a.size(), b.size());
  for (size_t i = 0; i < common; ++i)
    if (a[i] != b[i]) return a[i] < b[i];
  return a.size() < b.size();
}

net::Bytes encode(const NamesMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u32(message.slot);
  out.u64(message.table);
  put(out, message.after);
  out.u32(message.limit);
  return out.take();
}

NamesMessage decode_names(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  NamesMessage out;
  out.space = in.string(max_space);
  out.slot = get_slot(in);
  out.table = in.u64();
  const auto present = in.u8();
  if (present > 1) throw DecodeError("a names page's start is 0 or 1");
  if (present) out.after = in.bytes(max_name);
  out.limit = in.u32();
  in.finish();
  if (out.limit == 0 || out.limit > max_names_page) throw DecodeError("a names page of " + std::to_string(out.limit) + " names");
  return out;
}

net::Bytes encode(const NamesAnswer& answer) {
  if (answer.changed_at.size() != answer.names.size() || answer.has_value.size() != answer.names.size())
    throw std::invalid_argument("a names page's lists differ in length");
  if (!answer.on_its_way.empty() && answer.on_its_way.size() != answer.names.size()) throw std::invalid_argument("a names page's lists differ in length");
  if (answer.pending && !answer.served) throw std::invalid_argument("a names page's pending move has no record");
  if (answer.pending_from && !answer.pending) throw std::invalid_argument("a names page names a set left with no pending move");
  Writer out;
  out.u8(message_version);
  put(out, answer.refused);
  put(out, answer.served);
  out.u8(answer.pending ? 1 : 0);
  out.u32(static_cast<uint32_t>(answer.names.size()));
  for (size_t i = 0; i < answer.names.size(); ++i) {
    out.bytes(answer.names[i]);
    put(out, answer.changed_at[i]);
    out.u8(static_cast<uint8_t>((answer.has_value[i] ? 1 : 0) | (!answer.on_its_way.empty() && answer.on_its_way[i] ? 2 : 0)));
  }
  out.u8(answer.more ? 1 : 0);
  if (answer.pending_from) put(out, *answer.pending_from);
  return out.take();
}

NamesAnswer decode_names_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  NamesAnswer out;
  out.refused = get_refusal(in);
  out.served = get_optional_set(in, "a slot's record");
  const auto pending = in.u8();
  if (pending > 1) throw DecodeError("a names page's pending is 0 or 1");
  if (pending && !out.served) throw DecodeError("a names page's pending move has no record");
  out.pending = pending == 1;
  const auto count = in.u32();
  if (count > max_names_page) throw DecodeError("a names page of " + std::to_string(count) + " names");
  for (uint32_t i = 0; i < count; ++i) {
    auto name = in.bytes(max_name);
    if (!out.names.empty() && !name_before(out.names.back(), name)) throw DecodeError("a names page out of byte order");
    out.names.push_back(std::move(name));
    out.changed_at.push_back(get_ballot(in));
    const auto has = in.u8();
    if (has > 3) throw DecodeError("a name's value presence is 0 to 3");
    out.has_value.push_back(has & 1);
    if (has & 2) out.on_its_way.resize(count);
    if (has & 2) out.on_its_way[i] = 1;
  }
  const auto more = in.u8();
  if (more > 1) throw DecodeError("a names page's more is 0 or 1");
  out.more = more == 1;
  // The set a pending move leaves, only when there is one; an older node writes none.
  if (in.remaining() > 0) {
    if (!out.pending) throw DecodeError("a names page names a set left with no pending move");
    out.pending_from = get_set(in);
  }
  in.finish();
  return out;
}

namespace {

void put_nodes(Writer& out, const std::vector<identity::NodeId>& nodes) {
  out.u16(static_cast<uint16_t>(nodes.size()));
  for (const auto& node : nodes) out.fixed(node.bytes);
}

std::vector<identity::NodeId> get_nodes(Reader& in) {
  const auto count = in.u16();
  if (count > max_replicas) throw DecodeError("a list of " + std::to_string(count) + " nodes");
  std::vector<identity::NodeId> out(count);
  for (auto& node : out) node.bytes = in.fixed<16>();
  return out;
}

bool get_flag(Reader& in, const char* what) {
  const auto flag = in.u8();
  if (flag > 1) throw DecodeError(std::string(what) + " is 0 or 1");
  return flag == 1;
}

}  // namespace

namespace {

// What is left of an operation's time. Its receiver adds it to its own clock, which counts nanoseconds: one that
// would run past that clock's end is refused.
std::chrono::milliseconds get_deadline(Reader& in) {
  constexpr auto most = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds::max()) / 2;
  const auto left = in.u64();
  if (left > static_cast<uint64_t>(most.count())) throw DecodeError("a deadline past any clock");
  return std::chrono::milliseconds(static_cast<int64_t>(left));
}

}  // namespace

net::Bytes encode(const ForwardMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.set);
  out.u32(message.slot);
  out.u8(static_cast<uint8_t>(message.op.kind));
  out.bytes(message.op.name);
  put(out, message.op.expected);
  put(out, message.op.value);
  out.u64(static_cast<uint64_t>(std::max<int64_t>(0, message.deadline.count())));
  return out.take();
}

ForwardMessage decode_forward(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  ForwardMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.set = get_set(in);
  out.slot = in.u32();
  const auto kind = in.u8();
  if (kind < 1 || kind > 5) throw DecodeError("a register operation of kind " + std::to_string(kind));
  out.op.kind = static_cast<RegisterOp::Kind>(kind);
  out.op.name = in.bytes(max_name);
  out.op.expected = get_value(in);
  out.op.value = get_value(in);
  using K = RegisterOp::Kind;
  const bool valued = out.op.kind == K::set || out.op.kind == K::compare_and_set;
  if (valued != out.op.value.has_value()) throw DecodeError(valued ? "a set with no value" : "a clear or forget with a value");
  if (out.op.kind != K::compare_and_set && out.op.expected) throw DecodeError("an expected value on an operation that compares nothing");
  out.deadline = get_deadline(in);
  // What follows is a field a later version appended, passed over (0.16.0 freezes this much).
  return out;
}

namespace {

// Every list of values and ballots an Outcome holds is one per name, or per guard.
void put_values(Writer& out, const std::vector<std::optional<Bytes>>& values) {
  out.u32(static_cast<uint32_t>(values.size()));
  for (const auto& value : values) put(out, value);
}

std::vector<std::optional<Bytes>> get_values(Reader& in) {
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("the values of " + std::to_string(count) + " registers");
  std::vector<std::optional<Bytes>> out;
  for (uint32_t i = 0; i < count; ++i) out.push_back(get_value(in));
  return out;
}

void put_ballots(Writer& out, const std::vector<Ballot>& ballots) {
  out.u32(static_cast<uint32_t>(ballots.size()));
  for (const auto& ballot : ballots) put(out, ballot);
}

std::vector<Ballot> get_ballots(Reader& in) {
  const auto count = in.u32();
  if (count > max_names) throw DecodeError("the ballots of " + std::to_string(count) + " registers");
  std::vector<Ballot> out;
  for (uint32_t i = 0; i < count; ++i) out.push_back(get_ballot(in));
  return out;
}

void put(Writer& out, const std::optional<uint64_t>& number) {
  out.u8(number ? 1 : 0);
  if (number) out.u64(*number);
}

std::optional<uint64_t> get_number(Reader& in, const char* what) {
  if (!get_flag(in, what)) return std::nullopt;
  return in.u64();
}

void put(Writer& out, const Outcome& outcome) {
  out.u8(outcome.committed ? 1 : 0);
  put_values(out, outcome.values);
  put_ballots(out, outcome.changed_at);
  out.bytes(outcome.result);
  put(out, outcome.ballot);
  put_nodes(out, outcome.accepted);
  put_nodes(out, outcome.refused);
  put_nodes(out, outcome.silent);
  // A reason is for people, and is cut to the bound rather than refused.
  out.string(outcome.why.substr(0, max_why));
  out.u8(outcome.unknown ? 1 : 0);
  put(out, outcome.serving);
  put_names(out, outcome.names);
  out.u32(outcome.finished);
  out.u32(outcome.attempts);
  out.u8(outcome.fast ? 1 : 0);
  out.u8(outcome.forgotten ? 1 : 0);
  out.u8(outcome.declined ? 1 : 0);
  put_nodes(out, outcome.need_whole);
  out.u8(outcome.guard_failed ? 1 : 0);
  out.u8(outcome.guard_held ? 1 : 0);
  put_values(out, outcome.guard_values);
  put_ballots(out, outcome.guard_changed_at);
  put(out, outcome.stamp_floor);
  put(out, outcome.forget_floor);
}

Outcome get_outcome(Reader& in) {
  Outcome out;
  out.committed = get_flag(in, "committed");
  out.values = get_values(in);
  out.changed_at = get_ballots(in);
  out.result = in.bytes(max_value);
  out.ballot = get_ballot(in);
  out.accepted = get_nodes(in);
  out.refused = get_nodes(in);
  out.silent = get_nodes(in);
  out.why = in.string(max_why);
  out.unknown = get_flag(in, "unknown");
  out.serving = get_optional_set(in, "a serving set");
  out.names = get_names(in);
  out.finished = in.u32();
  out.attempts = in.u32();
  out.fast = get_flag(in, "fast");
  out.forgotten = get_flag(in, "forgotten");
  out.declined = get_flag(in, "declined");
  out.need_whole = get_nodes(in);
  out.guard_failed = get_flag(in, "a failed guard");
  out.guard_held = get_flag(in, "a held guard");
  out.guard_values = get_values(in);
  out.guard_changed_at = get_ballots(in);
  out.stamp_floor = get_number(in, "a stamp floor's presence");
  out.forget_floor = get_ballot(in);
  return out;
}

}  // namespace

net::Bytes encode_forward_answer(const Outcome& outcome) {
  Writer out;
  out.u8(message_version);
  put(out, outcome);
  return out.take();
}

Outcome decode_forward_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  // As decode_forward(): a later version's fields are passed over.
  return get_outcome(in);
}

net::Bytes encode(const ListMessage& message) {
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.set);
  out.u32(message.slot);
  out.u8(message.after ? 1 : 0);
  if (message.after) out.bytes(*message.after);
  out.u32(message.limit);
  out.u64(static_cast<uint64_t>(std::max<int64_t>(0, message.deadline.count())));
  return out.take();
}

ListMessage decode_list(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  ListMessage out;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.set = get_set(in);
  out.slot = in.u32();
  if (get_flag(in, "a names page's start")) out.after = in.bytes(max_name);
  out.limit = in.u32();
  if (out.limit == 0 || out.limit > max_names_page) throw DecodeError("a names page of " + std::to_string(out.limit) + " names");
  out.deadline = get_deadline(in);
  return out;
}

net::Bytes encode_names_page(const NamesPage& page) {
  if (page.names.size() > max_names_page) throw std::invalid_argument("a names page of " + std::to_string(page.names.size()) + " names");
  Writer out;
  out.u8(message_version);
  out.u8(page.listed ? 1 : 0);
  out.u32(static_cast<uint32_t>(page.names.size()));
  for (const auto& name : page.names) out.bytes(name);
  out.u8(page.more ? 1 : 0);
  out.u8(page.last ? 1 : 0);
  if (page.last) out.bytes(*page.last);
  put_nodes(out, page.answered);
  out.string(page.why.substr(0, max_why));
  put(out, page.serving);
  return out.take();
}

NamesPage decode_names_page(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  NamesPage out;
  out.listed = get_flag(in, "listed");
  const auto count = in.u32();
  if (count > max_names_page) throw DecodeError("a names page of " + std::to_string(count) + " names");
  if (count > 0 && !out.listed) throw DecodeError("names on a page that was not proven");
  for (uint32_t i = 0; i < count; ++i) {
    auto name = in.bytes(max_name);
    if (!out.names.empty() && !name_before(out.names.back(), name)) throw DecodeError("a names page out of byte order");
    out.names.push_back(std::move(name));
  }
  out.more = get_flag(in, "a names page's more");
  if (get_flag(in, "a names page's end")) out.last = in.bytes(max_name);
  if (!out.names.empty() && (!out.last || name_before(*out.last, out.names.back()))) throw DecodeError("a names page ends before its last name");
  out.answered = get_nodes(in);
  out.why = in.string(max_why);
  out.serving = get_optional_set(in, "a serving set");
  return out;
}

net::Bytes encode(const StepMessage& message) {
  const auto& step = message.step;
  Writer out;
  out.u8(message_version);
  out.string(message.space);
  out.u64(message.table);
  put(out, message.set);
  out.u32(message.slot);
  out.u64(static_cast<uint64_t>(std::max<int64_t>(0, message.deadline.count())));
  out.u8(static_cast<uint8_t>(step.kind));
  out.fixed(step.id.bytes);
  put_names(out, step.names);
  out.u32(step.record_slot);
  out.u8(step.with_record ? 1 : 0);
  out.u8(step.record_seen ? 1 : 0);
  out.u64(step.expiry_stamp);
  // A commit alone has one.
  if (step.kind == TxnStep::Kind::commit) out.bytes(encode_record(step.decision));
  out.u64(step.stamp);
  out.u64(step.after);
  out.u8(step.exact ? 1 : 0);
  out.u8(step.values ? 1 : 0);
  if (step.values) put_values(out, *step.values);
  put(out, step.now);
  out.u32(static_cast<uint32_t>(step.guards.size()));
  for (const auto& guard : step.guards) {
    out.bytes(guard.name);
    put(out, guard.changed_at);
  }
  out.u32(static_cast<uint32_t>(step.ended.size()));
  for (const auto& id : step.ended) out.fixed(id.bytes);
  return out.take();
}

StepMessage decode_step(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  StepMessage out;
  auto& step = out.step;
  out.space = in.string(max_space);
  out.table = in.u64();
  out.set = get_set(in);
  out.slot = in.u32();
  out.deadline = get_deadline(in);
  const auto kind = in.u8();
  if (kind < 1 || kind > 8) throw DecodeError("a transaction's step of kind " + std::to_string(kind));
  step.kind = static_cast<TxnStep::Kind>(kind);
  step.id.bytes = in.fixed<40>();
  step.names = get_names(in);
  step.record_slot = in.u32();
  step.with_record = get_flag(in, "a lock's record");
  step.record_seen = get_flag(in, "a record seen");
  step.expiry_stamp = in.u64();
  if (step.kind == TxnStep::Kind::commit) {
    const auto decision = in.bytes(max_value);
    try {
      step.decision = decode_record(decision);
    } catch (const std::runtime_error& error) {
      throw DecodeError(std::string("a commit's decision: ") + error.what());
    }
  }
  step.stamp = in.u64();
  step.after = in.u64();
  step.exact = get_flag(in, "an exact commit");
  if (get_flag(in, "a step's values' presence")) step.values = get_values(in);
  step.now = get_number(in, "a judging stamp's presence");
  const auto guards = in.u32();
  if (guards > max_names) throw DecodeError("a transaction's step with " + std::to_string(guards) + " guards");
  for (uint32_t i = 0; i < guards; ++i) {
    auto name = in.bytes(max_name);
    step.guards.push_back(Guard{std::move(name), get_ballot(in)});
  }
  // Each is written with its bytes, so the message itself bounds them.
  const auto ended = in.u32();
  for (uint32_t i = 0; i < ended; ++i) step.ended.push_back(TxnId{in.fixed<40>()});
  return out;
}

net::Bytes encode(const StepAnswer& answer) {
  const auto& told = answer.told;
  Writer out;
  out.u8(message_version);
  put(out, answer.outcome);
  out.u8(told.theirs ? 1 : 0);
  // What it kept is nothing to the coordinator, and may be a whole value.
  if (told.theirs) {
    out.fixed(told.theirs->id.bytes);
    out.u32(told.theirs->record_slot);
  }
  out.u8(told.record_seen ? 1 : 0);
  out.u8(told.proposed ? 1 : 0);
  put(out, told.raised);
  out.u32(static_cast<uint32_t>(told.held.size()));
  for (const auto& holder : told.held) {
    out.fixed(holder.id.bytes);
    out.u32(holder.record_slot);
    put_names(out, holder.names);
  }
  out.u8(told.own_round ? 1 : 0);
  return out.take();
}

StepAnswer decode_step_answer(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  open(in);
  StepAnswer out;
  auto& told = out.told;
  out.outcome = get_outcome(in);
  if (get_flag(in, "an intent met's presence")) {
    Intent theirs;
    theirs.id.bytes = in.fixed<40>();
    theirs.record_slot = in.u32();
    told.theirs = std::move(theirs);
  }
  told.record_seen = get_flag(in, "a record seen");
  told.proposed = get_flag(in, "a commit proposed");
  told.raised = get_number(in, "a raised floor's presence");
  // One for each guard at most.
  const auto held = in.u32();
  if (held > max_names) throw DecodeError("the holders of " + std::to_string(held) + " guards");
  for (uint32_t i = 0; i < held; ++i) {
    TxnHolder holder;
    holder.id.bytes = in.fixed<40>();
    holder.record_slot = in.u32();
    holder.names = get_names(in);
    told.held.push_back(std::move(holder));
  }
  told.own_round = get_flag(in, "a round of its own");
  return out;
}

uint64_t table_fingerprint(uint32_t slots, const ReplicaSet& genesis) {
  Writer out;
  out.u32(slots);
  out.u64(genesis.version);
  out.u16(static_cast<uint16_t>(genesis.nodes.size()));
  for (const auto& node : genesis.nodes) out.fixed(node.bytes);
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const auto byte : out.take()) {
    hash ^= byte;
    hash *= 0x100000001b3ull;
  }
  return hash;
}

std::array<uint8_t, 40> encode_ballot(const Ballot& ballot) noexcept {
  std::array<uint8_t, 40> out{};
  for (int i = 0; i < 8; ++i) out[static_cast<size_t>(i)] = static_cast<uint8_t>(ballot.counter >> (56 - 8 * i));
  std::copy(ballot.node.bytes.begin(), ballot.node.bytes.end(), out.begin() + 8);
  std::copy(ballot.epoch.bytes.begin(), ballot.epoch.bytes.end(), out.begin() + 24);
  return out;
}

}  // namespace dannan::agree
