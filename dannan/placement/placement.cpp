//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/placement.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>

#include "dannan/identity/crypto.h"
#include "dannan/status/readiness.h"

namespace dannan::placement {
namespace {

using Bytes = std::vector<uint8_t>;
// A GCC and clang extension, which -Wpedantic would otherwise refuse.
__extension__ typedef unsigned __int128 u128;

Bytes concat(std::span<const uint8_t> a, std::span<const uint8_t> b) {
  Bytes out(a.begin(), a.end());
  out.insert(out.end(), b.begin(), b.end());
  return out;
}

std::span<const uint8_t> text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

uint64_t saturating_add(uint64_t a, uint64_t b) { return b > std::numeric_limits<uint64_t>::max() - a ? std::numeric_limits<uint64_t>::max() : a + b; }

Shard shard_of(std::span<const uint8_t> key) {
  std::array<uint8_t, 4> head{};
  if (key.size() >= head.size())
    std::copy_n(key.begin(), head.size(), head.begin());
  else
    std::copy_n(identity::sha256(key).bytes.begin(), head.size(), head.begin());
  return (Shard{head[0]} << 24) | (Shard{head[1]} << 16) | (Shard{head[2]} << 8) | Shard{head[3]};
}

std::array<uint8_t, 4> shard_bytes(std::span<const uint8_t> key) {
  const auto shard = shard_of(key);
  return {static_cast<uint8_t>(shard >> 24), static_cast<uint8_t>(shard >> 16), static_cast<uint8_t>(shard >> 8), static_cast<uint8_t>(shard)};
}

// The water level L that R copies fill: each entity holds min(capacity, L)
// and the total is R * L. Kept as a fraction, exactly.
struct Level {
  u128 numerator = 0;
  uint64_t denominator = 1;
};

Level water_level(const std::vector<uint64_t>& capacities, size_t replicas) {
  if (capacities.empty() || !replicas) return {};
  replicas = std::min(replicas, capacities.size());
  auto sorted = capacities;
  std::sort(sorted.begin(), sorted.end());
  u128 prefix = 0;
  const auto n = static_cast<int64_t>(sorted.size());
  for (size_t k = 0; k < sorted.size(); ++k) {
    prefix += sorted[k];
    // The k+1 smallest are below the level; the rest are capped at it.
    const int64_t denominator = static_cast<int64_t>(replicas) - n + static_cast<int64_t>(k) + 1;
    if (denominator <= 0) continue;
    if (k + 1 == sorted.size() || prefix <= static_cast<u128>(denominator) * sorted[k + 1]) return {prefix, static_cast<uint64_t>(denominator)};
  }
  return {};
}

// How many of the R * 2^32 replica slots each entity owns: in proportion to
// min(capacity, L), largest remainders rounded up, ties to the lower index.
std::vector<uint64_t> quotas(const std::vector<uint64_t>& capacities, size_t replicas) {
  const size_t n = capacities.size();
  std::vector<uint64_t> out(n);
  if (!n || !replicas) return out;
  replicas = std::min(replicas, n);
  const u128 required = static_cast<u128>(replicas) * shard_count;
  const auto level = water_level(capacities, replicas);
  if (!level.numerator) {
    // No capacity to weigh by: spread evenly, in order.
    const auto base = static_cast<uint64_t>(required / n);
    auto extra = static_cast<uint64_t>(required % n);
    for (auto& quota : out) {
      quota = base + (extra ? 1 : 0);
      if (extra) --extra;
    }
    return out;
  }
  std::vector<std::pair<size_t, u128>> remainders;
  u128 assigned = 0;
  for (size_t i = 0; i < n; ++i) {
    const u128 scaled = static_cast<u128>(capacities[i]) * level.denominator;
    if (scaled >= level.numerator) {
      out[i] = shard_count;
      assigned += shard_count;
      remainders.emplace_back(i, 0);
      continue;
    }
    const u128 exact = scaled * shard_count;
    out[i] = static_cast<uint64_t>(exact / level.numerator);
    assigned += out[i];
    remainders.emplace_back(i, exact % level.numerator);
  }
  std::sort(remainders.begin(), remainders.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  for (const auto& [index, _] : remainders) {
    if (assigned >= required) break;
    if (out[index] < shard_count) {
      ++out[index];
      ++assigned;
    }
  }
  for (size_t i = 0; assigned < required && i < n; ++i) {
    if (out[i] < shard_count) {
      ++out[i];
      ++assigned;
    }
  }
  return out;
}

// The quotas lay the R * 2^32 slots end to end; the key's shard s picks the
// owners of s, s + 2^32, ...: one per copy, each entity chosen exactly as
// often as its quota over the whole space.
std::vector<size_t> sample(std::span<const uint8_t> key, const std::vector<uint64_t>& capacities, size_t replicas) {
  std::vector<size_t> picked;
  if (capacities.empty() || !replicas) return picked;
  replicas = std::min(replicas, capacities.size());
  const auto owned = quotas(capacities, replicas);
  const uint64_t shard = shard_of(key);
  u128 begin = 0;
  for (size_t i = 0; i < owned.size(); ++i) {
    const u128 end = begin + owned[i];
    for (size_t copy = 0; copy < replicas; ++copy) {
      const u128 point = shard + static_cast<u128>(copy) * shard_count;
      if (point >= begin && point < end) {
        picked.push_back(i);
        break;
      }
    }
    begin = end;
  }
  for (size_t i = 0; i < capacities.size() && picked.size() < replicas; ++i)
    if (std::find(picked.begin(), picked.end(), i) == picked.end()) picked.push_back(i);
  return picked;
}

// Placement ranks pointers into the caller's roster and copies only the answer:
// a record carries its whole advert map, and a hosted system places on every
// write (Dagda's measurement: one call copied every record about five times).
using Node = const NodeRecord*;

struct Domain {
  std::string name;
  uint64_t capacity = 0;
  std::vector<Node> nodes;
};

// Failure domains in name order, each node alone in one if it names none;
// nodes within a domain in id order.
std::vector<Domain> domains_of(const std::vector<Node>& nodes, const std::string& advert) {
  std::vector<Domain> out;
  for (const auto node : nodes) {
    const auto capacity = capacity_of(*node, advert);
    auto name = node->failure_domain.empty() ? "node:" + identity::to_string(node->id) : "domain:" + node->failure_domain;
    const auto found = std::find_if(out.begin(), out.end(), [&](const Domain& d) { return d.name == name; });
    if (found == out.end()) {
      out.push_back({std::move(name), capacity, {node}});
    } else {
      found->capacity = saturating_add(found->capacity, capacity);
      found->nodes.push_back(node);
    }
  }
  std::sort(out.begin(), out.end(), [](const Domain& a, const Domain& b) { return a.name < b.name; });
  for (auto& domain : out) std::sort(domain.nodes.begin(), domain.nodes.end(), [](Node a, Node b) { return a->id < b->id; });
  return out;
}

std::vector<uint64_t> capacities(const std::vector<Domain>& domains) {
  std::vector<uint64_t> out;
  out.reserve(domains.size());
  for (const auto& domain : domains) out.push_back(domain.capacity);
  return out;
}

std::vector<uint64_t> capacities(const std::vector<Node>& nodes, const std::string& advert) {
  std::vector<uint64_t> out;
  out.reserve(nodes.size());
  for (const auto node : nodes) out.push_back(capacity_of(*node, advert));
  return out;
}

Node within(std::span<const uint8_t> key, const Domain& domain, const std::string& advert) {
  if (domain.nodes.size() == 1) return domain.nodes.front();
  const auto inner = identity::sha256(concat(key, text(domain.name)));
  const auto picked = sample(inner.bytes, capacities(domain.nodes, advert), 1);
  return domain.nodes[picked.empty() ? 0 : picked.front()];
}

// Weighted rendezvous: -ln(u) / capacity with u uniform in (0, 1) from the
// hash; the lowest wins. A node with no capacity weighs 1.
long double fallback_score(std::span<const uint8_t> key, const NodeRecord& node, std::string_view salt, const std::string& advert) {
  const auto hash = identity::sha256(concat(concat(key, text(salt)), node.id.bytes));
  uint64_t value = 0;
  for (size_t i = 0; i < 8; ++i) value = (value << 8) | hash.bytes[i];
  const long double u = (static_cast<long double>(value) + 1.0L) / (static_cast<long double>(std::numeric_limits<uint64_t>::max()) + 2.0L);
  const auto capacity = capacity_of(node, advert);
  const long double weight = capacity ? static_cast<long double>(capacity) : 1.0L;
  return -std::log(u) / weight;
}

// Each node's score is hashed once, not at every comparison.
void sort_by_fallback(std::vector<Node>& nodes, std::span<const uint8_t> key, std::string_view salt, const std::string& advert) {
  std::vector<std::pair<long double, Node>> scored;
  scored.reserve(nodes.size());
  for (const auto node : nodes) scored.emplace_back(fallback_score(key, *node, salt, advert), node);
  std::sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second->id < b.second->id; });
  for (size_t i = 0; i < scored.size(); ++i) nodes[i] = scored[i].second;
}

std::vector<Node> ranked(std::span<const uint8_t> key, const std::vector<Node>& nodes, size_t count, const Scheme& scheme) {
  if (nodes.empty() || !count) return {};
  if (!scheme.ignore_health) {
    // Item 7: nodes advertising draining, then not_ready, follow the ready and degraded ones as
    // fallbacks while there are enough of those, each part in its own placement order.
    std::vector<Node> healthy, draining, unready;
    for (const auto node : nodes) {
      const auto health = status::health_of(*node);
      (health == status::Health::draining ? draining : health == status::Health::not_ready ? unready : healthy).push_back(node);
    }
    if (healthy.size() < nodes.size() && healthy.size() >= std::min(count, nodes.size())) {
      auto plain = scheme;
      plain.ignore_health = true;
      auto out = ranked(key, healthy, count, plain);
      for (const auto* part : {&draining, &unready}) {
        const auto spill = ranked(key, *part, part->size(), plain);
        out.insert(out.end(), spill.begin(), spill.end());
      }
      return out;
    }
  }
  if (scheme.demote_relay_only) {
    std::vector<Node> reachable;
    std::vector<Node> relayed;
    for (const auto node : nodes) (node->path_class == membership::PathClass::relay_only ? relayed : reachable).push_back(node);
    if (!relayed.empty() && reachable.size() >= std::min(count, nodes.size())) {
      auto plain = scheme;
      plain.demote_relay_only = false;
      auto out = ranked(key, reachable, count, plain);
      const auto preferred = std::min(count, out.size());
      // The relay-only nodes lead the fallbacks, in their own placement
      // order, so a full or offline owner still spills to them first.
      const auto spill = ranked(key, relayed, relayed.size(), plain);
      out.insert(out.begin() + static_cast<std::ptrdiff_t>(preferred), spill.begin(), spill.end());
      return out;
    }
  }
  const auto& advert = scheme.capacity_advert;
  count = std::min(count, nodes.size());
  if (count == 1) {
    auto out = nodes;
    sort_by_fallback(out, shard_bytes(key), scheme.fallback_salt, advert);
    return out;
  }
  const auto domains = domains_of(nodes, advert);
  std::vector<Node> out;
  std::set<identity::NodeId> chosen;
  for (const auto index : sample(key, capacities(domains), std::min(count, domains.size()))) {
    const auto node = within(key, domains[index], advert);
    if (chosen.insert(node->id).second) out.push_back(node);
  }
  // Fewer domains than copies: one node from every domain is in; the rest
  // come from the unused nodes, by capacity.
  if (out.size() < count) {
    std::vector<Node> remaining;
    for (const auto node : nodes)
      if (!chosen.contains(node->id)) remaining.push_back(node);
    std::sort(remaining.begin(), remaining.end(), [](Node a, Node b) { return a->id < b->id; });
    const auto extra_key = identity::sha256(concat(key, text(scheme.extra_domain_salt)));
    for (const auto index : sample(extra_key.bytes, capacities(remaining, advert), count - out.size()))
      if (chosen.insert(remaining[index]->id).second) out.push_back(remaining[index]);
  }
  std::vector<Node> fallback;
  for (const auto node : nodes)
    if (!chosen.contains(node->id)) fallback.push_back(node);
  sort_by_fallback(fallback, key, scheme.fallback_salt, advert);
  out.insert(out.end(), fallback.begin(), fallback.end());
  return out;
}

std::vector<Node> pointers(const std::vector<NodeRecord>& nodes) {
  std::vector<Node> out;
  out.reserve(nodes.size());
  for (const auto& node : nodes) out.push_back(&node);
  return out;
}

}  // namespace

uint64_t capacity_of(const NodeRecord& node, const std::string& advert) { return advert.empty() ? 0 : node.advert_u64(advert).value_or(0); }

std::vector<NodeRecord> rendezvous(std::span<const uint8_t> key, const std::vector<NodeRecord>& nodes, size_t count, bool ignore_health) {
  if (!ignore_health) {
    std::vector<NodeRecord> healthy, draining, unready;
    for (const auto& node : nodes) {
      const auto health = status::health_of(node);
      (health == status::Health::draining ? draining : health == status::Health::not_ready ? unready : healthy).push_back(node);
    }
    if (healthy.size() < nodes.size() && healthy.size() >= std::min(count, nodes.size())) return rendezvous(key, healthy, count, true);
  }
  std::vector<std::pair<identity::Hash256, const NodeRecord*>> scored;
  for (const auto& node : nodes) scored.emplace_back(identity::sha256(concat(key, node.id.bytes)), &node);
  std::sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second->id > b.second->id; });
  count = std::min(count, scored.size());
  std::vector<NodeRecord> out;
  std::set<std::string> domains;
  std::set<identity::NodeId> chosen;
  for (const auto& [_, node] : scored) {
    if (out.size() == count) break;
    const auto domain = node->failure_domain.empty() ? identity::to_string(node->id) : node->failure_domain;
    if (domains.insert(domain).second) {
      out.push_back(*node);
      chosen.insert(node->id);
    }
  }
  for (const auto& [_, node] : scored) {
    if (out.size() == count) break;
    if (chosen.insert(node->id).second) out.push_back(*node);
  }
  return out;
}

std::vector<NodeRecord> by_capacity(std::span<const uint8_t> key, const std::vector<NodeRecord>& nodes, size_t count, const Scheme& scheme) {
  if (scheme.fallback_salt.empty() || scheme.extra_domain_salt.empty()) throw std::invalid_argument("a placement scheme names both its salts");
  // Ranked over pointers; each record copied once, into the answer.
  const auto order = ranked(key, pointers(nodes), count, scheme);
  std::vector<NodeRecord> out;
  out.reserve(order.size());
  for (const auto node : order) out.push_back(*node);
  return out;
}

uint64_t logical_capacity(const std::vector<NodeRecord>& nodes, size_t replicas, const std::string& capacity_advert) {
  if (nodes.empty() || !replicas) return 0;
  replicas = std::min(replicas, nodes.size());
  const auto all = pointers(nodes);
  const auto domains = domains_of(all, capacity_advert);
  const auto level = water_level(domains.size() >= replicas ? capacities(domains) : capacities(all, capacity_advert), replicas);
  if (!level.numerator) return 0;
  const u128 value = level.numerator / level.denominator;
  return value > std::numeric_limits<uint64_t>::max() ? std::numeric_limits<uint64_t>::max() : static_cast<uint64_t>(value);
}

std::vector<NodeRecord> order_commit_replicas(std::vector<NodeRecord> replicas, const identity::NodeId& local,
                                              const std::function<std::optional<std::chrono::milliseconds>(const identity::NodeId&)>& latency) {
  const auto rank = [&](const NodeRecord& node) -> std::pair<int, int64_t> {
    if (node.id == local) return {0, 0};
    if (const auto measured = latency ? latency(node.id) : std::nullopt) return {1, measured->count()};
    return {2, 0};
  };
  std::stable_sort(replicas.begin(), replicas.end(), [&](const NodeRecord& a, const NodeRecord& b) { return rank(a) < rank(b); });
  return replicas;
}

std::vector<NodeRecord> with_advert(const std::vector<NodeRecord>& nodes, const std::string& key) {
  std::vector<NodeRecord> out;
  for (const auto& node : nodes)
    if (node.adverts.contains(key)) out.push_back(node);
  return out;
}

std::map<std::string, identity::NodeId> named_slots(const std::vector<std::string>& slots, const std::vector<identity::NodeId>& candidates,
                                                    const std::map<std::string, identity::NodeId>& previous, std::string_view salt) {
  std::map<std::string, identity::NodeId> out;
  std::set<identity::NodeId> taken;
  const std::set<identity::NodeId> present(candidates.begin(), candidates.end());
  // Each slot keeps its node while that node is a candidate (and no earlier slot holds it, which a
  // `previous` never agreed upon could say).
  for (const auto& slot : slots) {
    const auto held = previous.find(slot);
    if (held == previous.end() || !present.contains(held->second) || taken.contains(held->second)) continue;
    out.emplace(slot, held->second);
    taken.insert(held->second);
  }
  // The rest take, in order, the free candidate highest by rendezvous for each.
  for (const auto& slot : slots) {
    if (out.contains(slot)) continue;
    std::optional<identity::NodeId> best;
    identity::Hash256 best_weight{};
    for (const auto& node : present) {
      if (taken.contains(node)) continue;
      Bytes input(text(salt).begin(), text(salt).end());
      input.push_back(0);
      input.insert(input.end(), slot.begin(), slot.end());
      input.push_back(0);
      input.insert(input.end(), node.bytes.begin(), node.bytes.end());
      const auto weight = identity::sha256(input);
      if (!best || weight.bytes > best_weight.bytes) {
        best = node;
        best_weight = weight;
      }
    }
    if (!best) break;
    out.emplace(slot, *best);
    taken.insert(*best);
  }
  return out;
}

}  // namespace dannan::placement
