//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/prefix.h"

#include <algorithm>
#include <array>
#include <map>

#include "dannan/agree/agreement.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"

namespace dannan::agree {

namespace {

// The encoding's version, the revision's first byte: one made by another encoding is never equal.
constexpr uint8_t revision_version = 1;

void number(crypto::HashState& into, uint64_t value) {
  std::array<uint8_t, 8> bytes{};
  for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(value >> (8 * (bytes.size() - 1 - i)));
  into.update(bytes);
}

void ballot(crypto::HashState& into, const Ballot& value) {
  number(into, value.counter);
  into.update(value.node.bytes);
  into.update(value.epoch.bytes);
}

void counted(crypto::HashState& into, std::span<const uint8_t> bytes) {
  number(into, bytes.size());
  into.update(bytes);
}

// Whether a revision is of `entry`, in a slot whose forget floor is `floor`.
bool counts(const PrefixEntry& entry, const Ballot& floor) {
  if (entry.accepted.zero() || is_reserved(entry.name)) return false;
  return entry.has_value || entry.changed_at > floor;
}

}  // namespace

bool under(std::span<const uint8_t> name, std::span<const uint8_t> prefix) noexcept {
  return name.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), name.begin());
}

void AcceptorStore::load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) {
  load(slot, {}, true, true, [prefix = Bytes(prefix.begin(), prefix.end()), done = std::move(done)](Held held) {
    Held out{held.slot, held.floor, {}, {}};
    for (size_t i = 0; i < held.names.size(); ++i) {
      if (!under(held.names[i], prefix)) continue;
      auto& state = held.states[i];
      state.has_value = holds_value(state);
      if (state.value && !is_intent(*state.value)) state.value.reset();
      out.names.push_back(std::move(held.names[i]));
      out.states.push_back(std::move(state));
    }
    done(std::move(out));
  });
}

void AcceptorStore::load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) {
  load_prefix(slot, prefix, [after, limit, done = std::move(done)](Held held) {
    std::vector<size_t> order;
    for (size_t i = 0; i < held.names.size() && i < held.states.size(); ++i)
      if (!after || name_before(*after, held.names[i])) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return name_before(held.names[a], held.names[b]); });
    if (order.size() > limit) order.resize(limit);
    Held out{held.slot, held.floor, {}, {}};
    for (const auto i : order) {
      out.names.push_back(std::move(held.names[i]));
      out.states.push_back(std::move(held.states[i]));
    }
    done(std::move(out));
  });
}

PrefixHeld held_under(const Held& loaded, uint64_t version) {
  PrefixHeld out{loaded.slot.forget_floor, {}};
  for (size_t i = 0; i < loaded.names.size(); ++i) {
    const auto& state = loaded.states[i];
    if (state.accepted.zero() || !counts_for(state, version) || is_reserved(loaded.names[i])) continue;
    out.entries.push_back({loaded.names[i], state.accepted, state.changed_at, holds_value(state), state.value && is_intent(*state.value)});
  }
  std::sort(out.entries.begin(), out.entries.end(), [](const PrefixEntry& a, const PrefixEntry& b) { return name_before(a.name, b.name); });
  return out;
}

Ballot highest_under(const Held& loaded) {
  Ballot highest;
  for (size_t i = 0; i < loaded.names.size(); ++i)
    if (!is_reserved(loaded.names[i])) highest = std::max({highest, loaded.states[i].promised, loaded.states[i].accepted});
  return highest;
}

PrefixMerged merge(const std::vector<identity::NodeId>& from, const std::vector<PrefixHeld>& answers, const ReplicaSet& set) {
  if (from.size() != answers.size()) throw std::invalid_argument("each answer has the one node it is from");
  PrefixMerged out;
  // Each name's highest accepted, and who holds it.
  std::map<Name, std::pair<PrefixEntry, std::vector<identity::NodeId>>, NameBefore> highest;
  for (size_t i = 0; i < answers.size(); ++i) {
    const auto& answer = answers[i];
    out.forget_floor = std::max(out.forget_floor, answer.forget_floor);
    for (const auto& entry : answer.entries) {
      auto& [held, holders] = highest[entry.name];
      if (holders.empty() || entry.accepted > held.accepted) {
        held = entry;
        holders = {from[i]};
      } else if (entry.accepted == held.accepted) {
        holders.push_back(from[i]);
      }
    }
  }
  for (auto& [name, held] : highest) {
    if (!counts(held.first, out.forget_floor)) continue;
    if (!set.may_decide(held.second)) out.uncertain.push_back(name);
    out.entries.push_back(std::move(held.first));
  }
  return out;
}

Bytes revision(const crypto::Hash& hash, std::span<const uint8_t> prefix, Slot slot, const PrefixHeld& held) {
  const auto state = hash.begin();
  const auto of = [&held](const PrefixEntry& entry) { return counts(entry, held.forget_floor); };
  counted(*state, prefix);
  number(*state, slot);
  ballot(*state, held.forget_floor);
  number(*state, static_cast<uint64_t>(std::count_if(held.entries.begin(), held.entries.end(), of)));
  for (const auto& entry : held.entries) {
    if (!of(entry)) continue;
    counted(*state, entry.name);
    ballot(*state, entry.changed_at);
  }
  Bytes out{revision_version};
  const auto digest = state->finish();
  out.insert(out.end(), digest.begin(), digest.end());
  return out;
}

}  // namespace dannan::agree
