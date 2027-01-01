//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/membership/membership.h"

#include <algorithm>
#include <array>
#include <stdexcept>

#include "dannan/identity/durable_file.h"

namespace dannan::membership {

namespace {

// A changed record's stamp: strictly newer than every copy of the record before it, a peer
// keeping only a newer stamp. A gossip reply or handshake stamps the copy it carries with the
// wall's millisecond then, never later than the wall now, so the change takes the next
// millisecond; and past the last change, for several changes within one.
uint64_t changed_stamp(const contract::WallClock& wall, uint64_t last) { return std::max(wall.unix_ms() + 1, last + 1); }

// The latest stamp taken from a record at this wall: a stamp past it is held there.
uint64_t stamp_limit(uint64_t wall, std::chrono::milliseconds tolerance) {
  const auto ahead = static_cast<uint64_t>(std::max<int64_t>(tolerance.count(), 0));
  return wall > UINT64_MAX - ahead ? UINT64_MAX : wall + ahead;
}

}  // namespace
namespace {

using Magic = std::array<uint8_t, 8>;
constexpr Magic magic{'D', 'N', 'N', 'M', 'E', 'M', '0', '1'};
// How far a last-heard time may move before the roster is rewritten for it.
constexpr uint64_t heard_persist_step_ms = 60ull * 60 * 1000;

}  // namespace

Membership::Membership(NodeRecord self, std::chrono::milliseconds dead_after, const contract::TimeSource* time, const contract::WallClock* wall,
                       storage::Location known, std::chrono::milliseconds forget_after, RosterLimits limits)
    : _dead_after(dead_after), _forget_after(forget_after), _known(std::move(known)), _time(time), _wall(wall), _limits(limits) {
  contract::Lock lock(_mutex);
  _self = std::move(self);
  load();
}

void Membership::load() {
  if (!_known) return;
  const auto stat = _known.files->stat(_known.path);
  if (!stat && stat.error().kind == storage::ErrorClass::absent) return;
  if (!stat) throw std::runtime_error("cannot read known-node roster " + _known.path.string() + ": " + storage::describe(stat.error()));
  if (stat.value().size > _limits.max_bytes) throw std::runtime_error("known-node roster is too large");
  auto held = storage::read_whole(*_known.files, _known.path);
  if (!held) throw std::runtime_error("cannot read known-node roster " + _known.path.string() + ": " + storage::describe(held.error()));
  const auto& bytes = held.value();
  net::Reader reader(bytes);
  if (reader.fixed<8>() != magic) throw net::DecodeError("bad known-node roster magic");
  const auto count = reader.u32();
  if (count > _limits.max_nodes) throw net::DecodeError("too many known nodes");
  // Known, not live: a reloaded node is active only once heard from again.
  // When it was last heard of comes back from the wall time persisted, so
  // its absence keeps its length across the restart.
  const auto now = _time->now();
  const auto wall = _wall->unix_ms();
  const auto stale = now - _dead_after - std::chrono::milliseconds(1);
  for (uint32_t i = 0; i < count; ++i) {
    auto node = decode(reader, _limits.records);
    // Stamps from before the clamp, or from a wall since set back, are held as observe() holds them.
    const uint64_t heard = std::min(reader.u64(), wall);
    node.seen_unix_ms = std::min(node.seen_unix_ms, stamp_limit(wall, _limits.stamp_tolerance));
    if (node.id == identity::NodeId{} || node.id == _self.id || node.host.empty() || !node.port) throw net::DecodeError("bad known-node roster entry");
    const auto id = node.id;
    const auto seen = wall > heard ? std::min(stale, now - std::chrono::milliseconds(wall - heard)) : stale;
    if (!_nodes.emplace(id, Known{std::move(node), seen, std::nullopt, heard, heard}).second) throw net::DecodeError("duplicate known-node roster entry");
  }
  const auto resets = reader.u32();
  if (resets > _limits.max_resets) throw net::DecodeError("too many identity association resets");
  for (uint32_t i = 0; i < resets; ++i) {
    IdentityReset reset;
    reset.host = reader.string(4096);
    reset.port = reader.u16();
    reset.stale_node_id.bytes = reader.fixed<16>();
    reset.epoch = reader.u64();
    reset.reset_unix_ms = reader.u64();
    reset.reset_by.bytes = reader.fixed<16>();
    reset.reason = reader.string(4096);
    if (reset.host.empty() || !reset.epoch) throw net::DecodeError("bad identity association reset");
    const auto key = reset.key();
    if (!_resets.emplace(key, std::move(reset)).second) throw net::DecodeError("duplicate identity association reset");
  }
  std::erase_if(_nodes, [&](const auto& item) DANNAN_REQUIRES(_mutex) {
    const auto& node = item.second.record;
    return std::any_of(_resets.begin(), _resets.end(), [&](const auto& entry) {
      const auto& reset = entry.second;
      return reset.matches_endpoint(node.host, node.port) && reset.matches_node(node.id) && node.seen_unix_ms <= reset.reset_unix_ms;
    });
  });
  reader.finish();
}

Membership::Encoded Membership::encode_locked() {
  if (!_known) return {};
  if (_nodes.size() > _limits.max_nodes) throw std::runtime_error("too many known nodes");
  if (_resets.size() > _limits.max_resets) throw std::runtime_error("too many identity association resets");
  std::vector<const Known*> ordered;
  ordered.reserve(_nodes.size());
  for (const auto& [_, known] : _nodes) ordered.push_back(&known);
  std::sort(ordered.begin(), ordered.end(), [](const Known* a, const Known* b) { return a->record.id < b->record.id; });
  net::Writer writer;
  writer.raw(magic);
  writer.u32(static_cast<uint32_t>(ordered.size()));
  for (const auto* known : ordered) {
    encode(writer, known->record);
    writer.u64(known->last_heard_unix_ms);
  }
  std::vector<const IdentityReset*> resets;
  for (const auto& [_, reset] : _resets) resets.push_back(&reset);
  std::sort(resets.begin(), resets.end(), [](const IdentityReset* a, const IdentityReset* b) { return a->key() < b->key(); });
  writer.u32(static_cast<uint32_t>(resets.size()));
  for (const auto* reset : resets) {
    writer.string(reset->host);
    writer.u16(reset->port);
    writer.raw(reset->stale_node_id.bytes);
    writer.u64(reset->epoch);
    writer.u64(reset->reset_unix_ms);
    writer.raw(reset->reset_by.bytes);
    writer.string(reset->reason);
  }
  const auto& bytes = writer.data();
  if (bytes.size() > _limits.max_bytes) throw std::runtime_error("known-node roster is too large");
  for (auto& [_, known] : _nodes) known.persisted_heard_unix_ms = known.last_heard_unix_ms;
  // Whatever writes this has what deferred observations left.
  _unwritten = false;
  return {++_sequence, std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size())};
}

void SequencedFile::write(uint64_t sequence, const std::string& bytes) {
  if (!_at) return;
  contract::Lock lock(_mutex);
  // Encoded later, written already: this one is older.
  if (sequence <= _written) return;
  identity::durable_replace_file(_at.path, bytes, *_at.files);
  _written = sequence;
}

void Membership::write(const Encoded& roster) { _file.write(roster.sequence, roster.bytes); }

NodeRecord Membership::self() const {
  contract::Lock lock(_mutex);
  auto out = _self;
  // Never behind its own last change: an advert set within this millisecond keeps the
  // stamp it was given, so the record carrying it reads as newer.
  out.seen_unix_ms = std::max(_wall->unix_ms(), _self.seen_unix_ms);
  return out;
}

void Membership::set_endpoint(std::string host, uint16_t port) {
  if (host.empty() || !port) throw std::invalid_argument("a membership endpoint needs a host and a port");
  contract::Lock lock(_mutex);
  _self.host = std::move(host);
  _self.port = port;
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
}

bool Membership::set_capabilities(uint32_t capabilities) {
  contract::Lock lock(_mutex);
  if (_self.capabilities == capabilities) return false;
  _self.capabilities = capabilities;
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

bool Membership::set_inbound_capable(bool capable) {
  contract::Lock lock(_mutex);
  const auto capabilities = capable ? _self.capabilities | capability_inbound : _self.capabilities & ~capability_inbound;
  if (_self.capabilities == capabilities) return false;
  _self.capabilities = capabilities;
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

bool Membership::set_path_class(PathClass path) {
  contract::Lock lock(_mutex);
  if (_self.path_class == path) return false;
  _self.path_class = path;
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

bool Membership::set_candidates(std::vector<Candidate> candidates) {
  // The count is a u16 on the wire, whatever the limits say.
  if (candidates.size() > std::min<size_t>(_limits.records.max_candidates, UINT16_MAX)) throw std::invalid_argument("too many candidates");
  contract::Lock lock(_mutex);
  if (_self.candidates == candidates) return false;
  _self.candidates = std::move(candidates);
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

bool Membership::set_advert(const std::string& key, net::Bytes value) {
  const auto& limits = _limits.records;
  if (key.empty() || key.size() > limits.max_advert_key)
    throw std::invalid_argument("an advert key is 1 to " + std::to_string(limits.max_advert_key) + " bytes");
  if (value.size() > limits.max_advert_value) throw std::invalid_argument("an advert is at most " + std::to_string(limits.max_advert_value) + " bytes");
  contract::Lock lock(_mutex);
  const auto found = _self.adverts.find(key);
  if (found != _self.adverts.end() && found->second == value) return false;
  if (found == _self.adverts.end()) {
    const auto cap = std::min<size_t>(limits.max_adverts, UINT16_MAX);
    // A reserved key may take its own room; any other leaves room for the reserved keys not yet held.
    size_t kept = 0;
    if (std::find(_reserved.begin(), _reserved.end(), key) == _reserved.end())
      for (const auto& reserved : _reserved) kept += _self.adverts.contains(reserved) ? 0 : 1;
    if (_self.adverts.size() + kept >= cap)
      throw std::invalid_argument("a node advertises at most " + std::to_string(limits.max_adverts) + " things, " + std::to_string(_reserved.size()) +
                                  " of them its own");
  }
  _self.adverts[key] = std::move(value);
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

void Membership::reserve(std::vector<std::string> keys) {
  contract::Lock lock(_mutex);
  _reserved = std::move(keys);
}

bool Membership::clear_advert(const std::string& key) {
  contract::Lock lock(_mutex);
  if (!_self.adverts.erase(key)) return false;
  _self.seen_unix_ms = changed_stamp(*_wall, _self.seen_unix_ms);
  return true;
}

bool Membership::inbound_capable(const identity::NodeId& id) const {
  contract::Lock lock(_mutex);
  if (id == _self.id) return _self.inbound_capable();
  const auto found = _nodes.find(id);
  return found == _nodes.end() || found->second.record.inbound_capable();
}

void Membership::observe(NodeRecord record, bool direct, std::optional<contract::TimePoint> began) {
  if (record.host.empty() || !record.port) return;
  Encoded roster;
  std::function<void()> wake;
  {
    contract::Lock lock(_mutex);
    if (record.id == _self.id) return;
    const auto wall = _wall->unix_ms();
    const auto stamp = record.seen_unix_ms;
    record.seen_unix_ms = std::min(stamp, stamp_limit(wall, _limits.stamp_tolerance));
    for (const auto& [_, reset] : _resets) {
      if (!reset.matches_endpoint(record.host, record.port) || !reset.matches_node(record.id)) continue;
      // Only the node itself, or gossip newer than the reset, brings it back.
      if (!direct && record.seen_unix_ms <= reset.reset_unix_ms) return;
    }
    const auto now = _time->now();
    // Gossip hears of a node when it last spoke for itself, the stamp its record carries, as a reload
    // does (order 114): never later than now, so a stamp ahead of this wall counts as now.
    const uint64_t spoke_ms = direct ? wall : std::min(wall, record.seen_unix_ms);
    const auto spoke = now - std::chrono::milliseconds(wall - spoke_ms);
    bool changed = false;
    const auto found = _nodes.find(record.id);
    if (found == _nodes.end()) {
      // Gossip about a node unheard of for the horizon only teaches back
      // what was forgotten.
      if (!direct && wall >= record.seen_unix_ms && wall - record.seen_unix_ms >= static_cast<uint64_t>(_forget_after.count())) return;
      const auto id = record.id;
      auto& known =
          _nodes.emplace(id, Known{std::move(record), spoke, direct ? std::optional<contract::TimePoint>(now) : std::nullopt, spoke_ms, 0}).first->second;
      if (direct) known.said = Word{stamp, now};
      if (now - known.seen <= _dead_after) known.arrival = ++_arrivals;
      changed = true;
    } else {
      auto& known = found->second;
      const bool was_active = now - known.seen <= _dead_after;
      const bool association_changed = known.record.host != record.host || known.record.port != record.port ||
                                       known.record.failure_domain != record.failure_domain || known.record.capabilities != record.capabilities ||
                                       known.record.path_class != record.path_class;
      // The newer stamp wins. A stamp ahead of this wall no owner gave yet (a forger's, held at
      // the wall plus the tolerance, or a fast clock's): the owner's own record replaces it. A
      // handshake's copy older than honest gossip held is not taken, so nothing goes back.
      // Nor is one the owner made before its last direct word: a slow handshake's, or the copy a
      // session opened with, offered again by a ping. A connection begun after that word is the
      // exception, whatever its stamp: the owner may have come back with its clock behind.
      const bool outdated = direct && known.said && stamp < known.said->stamp && (!began || *began <= known.said->at);
      const bool newer = !outdated && (record.seen_unix_ms > known.record.seen_unix_ms || (direct && known.record.seen_unix_ms > wall));
      // A word heard again keeps the time it was first heard.
      if (direct && !outdated && !(known.said && known.said->stamp == stamp)) known.said = Word{stamp, now};
      if (newer) {
        known.record = std::move(record);
        known.seen = std::max(known.seen, spoke);
        changed = association_changed;
      } else if (direct) {
        known.seen = now;
      }
      if (direct) known.direct_seen = now;
      if (!was_active && now - known.seen <= _dead_after) known.arrival = ++_arrivals;
      if (newer || direct) {
        known.last_heard_unix_ms = std::max(known.last_heard_unix_ms, spoke_ms);
        changed = changed || (known.last_heard_unix_ms > known.persisted_heard_unix_ms &&
                              known.last_heard_unix_ms - known.persisted_heard_unix_ms >= heard_persist_step_ms);
      }
    }
    if (!changed) return;
    if (_wake_writer) {
      _unwritten = true;
      wake = _wake_writer;
    } else {
      roster = encode_locked();
    }
  }
  if (wake) return wake();
  write(roster);
}

void Membership::defer_observed_writes(std::function<void()> wake) {
  contract::Lock lock(_mutex);
  _wake_writer = std::move(wake);
}

void Membership::flush() {
  Encoded roster;
  {
    contract::Lock lock(_mutex);
    if (!_unwritten) return;
    _unwritten = false;
    roster = encode_locked();
  }
  try {
    write(roster);
  } catch (...) {
    contract::Lock lock(_mutex);
    _unwritten = true;
    throw;
  }
}

bool Membership::apply_identity_reset(const IdentityReset& reset) {
  if (reset.host.empty() || !reset.epoch) return false;
  Encoded roster;
  {
    contract::Lock lock(_mutex);
    const auto key = reset.key();
    if (const auto held = _resets.find(key); held != _resets.end() && held->second.epoch >= reset.epoch) return false;
    _resets[key] = reset;
    std::erase_if(_nodes,
                  [&](const auto& item) { return reset.matches_endpoint(item.second.record.host, item.second.record.port) && reset.matches_node(item.first); });
    // The tombstone is persisted even with no member to drop, so the reset
    // survives a restart.
    roster = encode_locked();
  }
  write(roster);
  return true;
}

std::vector<IdentityReset> Membership::identity_resets() const {
  contract::Lock lock(_mutex);
  std::vector<IdentityReset> out;
  for (const auto& [_, reset] : _resets) out.push_back(reset);
  return out;
}

std::vector<NodeRecord> Membership::all_locked() const {
  std::vector<NodeRecord> out{_self};
  out[0].seen_unix_ms = std::max(_wall->unix_ms(), _self.seen_unix_ms);
  for (const auto& [_, known] : _nodes) out.push_back(known.record);
  return out;
}

std::vector<NodeRecord> Membership::active_locked() const {
  const auto now = _time->now();
  std::vector<NodeRecord> out{_self};
  out[0].seen_unix_ms = std::max(_wall->unix_ms(), _self.seen_unix_ms);
  for (const auto& [_, known] : _nodes)
    if (now - known.seen <= _dead_after) out.push_back(known.record);
  return out;
}

std::vector<NodeRecord> Membership::all() const {
  contract::Lock lock(_mutex);
  return all_locked();
}

std::vector<NodeRecord> Membership::active() const {
  contract::Lock lock(_mutex);
  return active_locked();
}

std::vector<Arrived> Membership::arrived() const {
  contract::Lock lock(_mutex);
  const auto now = _time->now();
  std::vector<Arrived> out{{_self, 0}};
  out[0].record.seen_unix_ms = std::max(_wall->unix_ms(), _self.seen_unix_ms);
  for (const auto& [_, known] : _nodes)
    if (now - known.seen <= _dead_after) out.push_back({known.record, known.arrival});
  return out;
}

std::pair<std::vector<NodeRecord>, std::vector<NodeRecord>> Membership::all_and_active() const {
  contract::Lock lock(_mutex);
  return {all_locked(), active_locked()};
}

std::optional<contract::TimePoint> Membership::absent_since(const identity::NodeId& id) const {
  contract::Lock lock(_mutex);
  const auto found = _nodes.find(id);
  if (found == _nodes.end() || _time->now() - found->second.seen <= _dead_after) return std::nullopt;
  return found->second.seen;
}

bool Membership::directly_reachable(const identity::NodeId& id) const {
  contract::Lock lock(_mutex);
  if (id == _self.id) return true;
  const auto found = _nodes.find(id);
  return found != _nodes.end() && found->second.direct_seen && _time->now() - *found->second.direct_seen <= _dead_after;
}

size_t Membership::forget_unseen() {
  Encoded roster;
  size_t forgotten = 0;
  {
    contract::Lock lock(_mutex);
    const auto now = _time->now();
    const auto wall = _wall->unix_ms();
    forgotten = std::erase_if(_nodes, [&](const auto& item) {
      const auto& known = item.second;
      return now - known.seen > _dead_after && wall >= known.last_heard_unix_ms &&
             wall - known.last_heard_unix_ms >= static_cast<uint64_t>(_forget_after.count());
    });
    if (!forgotten) return 0;
    roster = encode_locked();
  }
  write(roster);
  return forgotten;
}

bool Membership::all_known_reachable() const {
  contract::Lock lock(_mutex);
  const auto now = _time->now();
  const bool self_capable = _self.inbound_capable();
  return std::all_of(_nodes.begin(), _nodes.end(), [&](const auto& item) {
    if (!self_capable && !item.second.record.inbound_capable()) return true;
    return item.second.direct_seen && now - *item.second.direct_seen <= _dead_after;
  });
}

}  // namespace dannan::membership
