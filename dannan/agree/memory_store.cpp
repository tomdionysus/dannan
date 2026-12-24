//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/memory_store.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <limits>
#include <stdexcept>
#include <string>

#include "dannan/agree/transaction.h"
#include "dannan/identity/crypto.h"

namespace dannan::agree {

MemoryStore::MemoryStore(boost::asio::any_io_executor executor, bool ready, Codec codec, std::optional<status::ScopedLogger> log, std::string space)
    : _executor(std::move(executor)), _ready(ready), _codec(std::move(codec)), _log(std::move(log)), _space(std::move(space)) {
  // The default summary digests the whole value, so no chain can advance it: a replica that took a value whole
  // and one that took it by deltas would hold different summaries for ever.
  if (_codec.chain && !_codec.summary) throw std::invalid_argument("MemoryStore: a codec with chain needs its own summary, one a delta can advance");
}

uint64_t MemoryStore::chain_faults() const {
  contract::Lock lock(_mutex);
  return _chain_faults;
}

Bytes MemoryStore::summary_of(const Bytes& value) const {
  if (_codec.summary) return _codec.summary(value);
  const auto digest = identity::sha256(value);
  return Bytes(digest.bytes.begin(), digest.bytes.end());
}

Held MemoryStore::held_now(Slot slot, std::span<const Name> names, bool every) const {
  Held out;
  contract::Lock lock(_mutex);
  out.floor = _floor;
  const auto found = _slots.find(slot);
  if (found != _slots.end()) out.slot = found->second.record;
  for (const auto& name : names) {
    out.names.push_back(name);
    AcceptorState state;
    if (found != _slots.end()) {
      const auto held = found->second.names.find(key_of(name));
      if (held != found->second.names.end()) state = held->second;
    }
    out.states.push_back(std::move(state));
  }
  if (every && found != _slots.end())
    for (const auto& [key, state] : found->second.names) {
      const Name name(key.begin(), key.end());
      if (std::find(names.begin(), names.end(), name) != names.end()) continue;
      out.names.push_back(name);
      out.states.push_back(state);
    }
  return out;
}

void MemoryStore::load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) {
  Held out = held_now(slot, names, every);
  if (!values)
    for (auto& state : out.states) state.value.reset();
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

namespace {

// A state as a prefix load gives it: no value but an intent.
AcceptorState bare_of(const AcceptorState& state) {
  if (!state.value || is_intent(*state.value)) return state;
  AcceptorState bare{state.promised, state.accepted, std::nullopt, state.changed_at, state.summary, true};
  bare.ancestry = state.ancestry;
  bare.set_version = state.set_version;
  return bare;
}

}  // namespace

void MemoryStore::load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) {
  load_page(slot, prefix, std::nullopt, std::numeric_limits<size_t>::max(), std::move(done));
}

void MemoryStore::load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) {
  Held out;
  {
    contract::Lock lock(_mutex);
    out.floor = _floor;
    const auto found = _slots.find(slot);
    if (found != _slots.end()) {
      out.slot = found->second.record;
      const auto& names = found->second.names;
      const auto key = key_of(prefix);
      auto it = names.lower_bound(key);
      // Past `after` where it sorts within or past the prefix; one before the prefix asks from its start.
      if (after && !names.key_comp()(key_of(*after), key)) it = names.upper_bound(key_of(*after));
      for (; it != names.end() && it->first.starts_with(key) && out.names.size() < limit; ++it) {
        out.names.emplace_back(it->first.begin(), it->first.end());
        out.states.push_back(bare_of(it->second));
      }
    }
  }
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

void MemoryStore::value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, uint64_t offset, uint64_t length,
                        std::function<void(std::optional<Fetched>)> done) {
  (void)since;
  std::optional<Fetched> out;
  {
    contract::Lock lock(_mutex);
    const auto found = _slots.find(slot);
    if (found != _slots.end()) {
      const auto held = found->second.names.find(key_of(name));
      if (held != found->second.names.end() && held->second.accepted == ballot && held->second.value) {
        const auto& value = *held->second.value;
        const auto start = std::min<uint64_t>(offset, value.size());
        const auto end = start + std::min<uint64_t>(length, value.size() - start);
        out = Fetched{Bytes(value.begin() + static_cast<std::ptrdiff_t>(start), value.begin() + static_cast<std::ptrdiff_t>(end)), false, start, value.size(),
                      held->second.summary};
      }
    }
  }
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

std::optional<std::vector<AcceptorState>> MemoryStore::prepared(Slot slot, const Held& held, Kept& refusal, uint64_t& chain_faults) const {
  const auto found = _slots.find(slot);
  // Taken here, under the lock prepared() requires: the analysis does not carry it into a lambda.
  const bool none = found == _slots.end();
  const auto current = [&](size_t i) -> const AcceptorState* {
    if (none) return nullptr;
    const auto it = found->second.names.find(key_of(held.names[i]));
    return it == found->second.names.end() ? nullptr : &it->second;
  };
  std::vector<AcceptorState> out;
  out.reserve(held.states.size());
  bool too_long = false;
  for (size_t i = 0; i < held.states.size(); ++i) {
    auto state = held.states[i];
    // Every value taken here replaces the one held, so it says nothing new.
    state.replaces = false;
    if (state == AcceptorState{}) {
      out.push_back(std::move(state));
      continue;
    }
    const auto* before = current(i);
    if (state.delta) {
      const auto at = before ? before->accepted : Ballot{};
      std::optional<Bytes> applied;
      std::optional<std::pair<Bytes, uint64_t>> chained;
      if (at == state.base && _codec.apply) {
        const Bytes nothing;
        const Bytes& base = before && before->value ? *before->value : nothing;
        // Asked of what is held alone, as a store that keeps without applying would ask it. This store holds the
        // value, so apply decides what is kept, and a chain that said otherwise is the codec's fault.
        if (_codec.chain) chained = _codec.chain(before ? before->summary : nothing, base.size(), *state.delta);
        applied = _codec.apply(base, *state.delta);
      }
      if (!applied) {
        if (chained) ++chain_faults;
        refusal.need_whole.push_back(i);
        out.push_back(std::move(state));
        continue;
      }
      state.value = std::move(*applied);
      state.delta.reset();
      state.base = {};
      state.has_value = true;
      state.summary = summary_of(*state.value);
      if (chained && (chained->first != state.summary || chained->second != state.value->size())) ++chain_faults;
    } else if (state.has_value && !state.value) {
      // Held, not carried: the value and its summary stay as they are.
      if (before) {
        state.value = before->value;
        state.summary = before->summary;
      }
    } else {
      state.has_value = state.value.has_value();
      state.summary = state.value ? summary_of(*state.value) : Bytes{};
    }
    if (state.summary.size() > max_summary) too_long = true;
    out.push_back(std::move(state));
  }
  if (too_long) {
    // Refused whole: no name is asked for again, since sending it whole would not help.
    refusal.need_whole.clear();
    return std::nullopt;
  }
  if (!refusal.need_whole.empty()) return std::nullopt;
  return out;
}

void MemoryStore::keep(Slot slot, const Held& held, std::function<void(Kept)> done) {
  auto out = keep_now(slot, held);
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

MemoryStore::Kept MemoryStore::keep_now(Slot slot, const Held& held) {
  Kept out;
  bool first_fault = false;
  {
    contract::Lock lock(_mutex);
    uint64_t faults = 0;
    auto states = prepared(slot, held, out, faults);
    if (faults > 0) {
      first_fault = _chain_faults == 0;
      _chain_faults += faults;
    }
    if (states) {
      _floor = held.floor;
      auto& at = _slots[slot];
      at.record = held.slot;
      for (size_t i = 0; i < held.names.size(); ++i) {
        const auto key = key_of(held.names[i]);
        if ((*states)[i] == AcceptorState{})
          at.names.erase(key);
        else
          at.names[key] = std::move((*states)[i]);
      }
      out.kept = true;
    }
  }
  // Once, at the first: the count says the rest.
  if (first_fault && _log)
    _log->warn("space '" + _space + "': the codec's chain answered other than its apply (another summary or length, or a delta apply refuses); " +
               "kept by apply, counted in chain_faults(), not said again");
  return out;
}

void MemoryStore::restore(Slot slot, const Held& held) {
  contract::Lock lock(_mutex);
  _floor = held.floor;
  auto& at = _slots[slot];
  at.record = held.slot;
  for (size_t i = 0; i < held.names.size() && i < held.states.size(); ++i) {
    const auto key = key_of(held.names[i]);
    if (held.states[i] == AcceptorState{})
      at.names.erase(key);
    else
      at.names[key] = held.states[i];
  }
}

std::vector<std::pair<Slot, Held>> MemoryStore::image() const {
  std::vector<Slot> slots;
  {
    contract::Lock lock(_mutex);
    for (const auto& [slot, held] : _slots) slots.push_back(slot);
  }
  std::vector<std::pair<Slot, Held>> out;
  for (const auto slot : slots) out.emplace_back(slot, held_now(slot, {}, true));
  return out;
}

void MemoryStore::records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) {
  std::vector<std::pair<Slot, SlotState>> out;
  {
    contract::Lock lock(_mutex);
    for (const auto& [slot, held] : _slots) out.emplace_back(slot, held.record);
  }
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

std::optional<AcceptorState> MemoryStore::state(Slot slot, const Name& name) const {
  contract::Lock lock(_mutex);
  const auto found = _slots.find(slot);
  if (found == _slots.end()) return std::nullopt;
  const auto held = found->second.names.find(key_of(name));
  if (held == found->second.names.end()) return std::nullopt;
  return held->second;
}

size_t MemoryStore::size() const {
  contract::Lock lock(_mutex);
  size_t total = 0;
  for (const auto& [slot, held] : _slots) total += held.names.size();
  return total;
}

void MemoryStore::each_held(Slot slot, const std::optional<Name>& after, const std::function<bool(const Name&, const AcceptorState&)>& visit) const {
  contract::Lock lock(_mutex);
  const auto found = _slots.find(slot);
  if (found == _slots.end()) return;
  const auto& names = found->second.names;
  // What an older set left here is not the slot's any more.
  const auto version = found->second.record.served ? found->second.record.served->version : 0;
  // The keys compare as unsigned bytes (char_traits<char>), so this is the names' bytes order.
  for (auto it = after ? names.upper_bound(key_of(*after)) : names.begin(); it != names.end(); ++it) {
    if (!it->second.has_value || !counts_for(it->second, version)) continue;
    if (!visit(Name(it->first.begin(), it->first.end()), it->second)) return;
  }
}

}  // namespace dannan::agree
