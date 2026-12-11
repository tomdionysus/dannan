//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/membership/agreed_roster.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

#include "dannan/net/codec.h"

namespace dannan::membership {
namespace {

constexpr std::string_view magic_v1 = "DNNAGR01";
constexpr std::string_view magic = "DNNAGR02";

}  // namespace

Partition read_partition(const identity::NodeId& self, const std::set<identity::NodeId>& members, const std::set<identity::NodeId>& voting,
                         const std::set<identity::NodeId>& active, uint64_t unix_ms) {
  Partition out;
  out.members = members.size();
  out.unix_ms = unix_ms;
  for (const auto& id : members) {
    const bool reachable = active.contains(id);
    if (!voting.contains(id)) {
      (reachable ? out.draining : out.departed).push_back(id);
      continue;
    }
    ++out.voting;
    if (reachable)
      ++out.reachable;
    else
      out.unreachable.push_back(id);
  }
  if (!members.contains(self) || !voting.contains(self))
    out.reading = Reading::leaving;
  else if (out.unreachable.empty())
    out.reading = Reading::whole;
  else
    out.reading = out.reachable * 2 > out.voting ? Reading::majority : Reading::minority;
  out.majority = out.reading == Reading::whole || out.reading == Reading::majority;
  return out;
}

bool leaving_of(const NodeRecord& node) {
  const auto value = node.advert(leaving_advert);
  return value && value->size() == 1 && (*value)[0] == 1;
}

AgreedRoster::AgreedRoster(identity::NodeId self, storage::Location at) : _self(self), _at(std::move(at)) {
  contract::Lock lock(_mutex);
  if (_at) {
    auto held = storage::read_whole(*_at.files, _at.path);
    if (!held && held.error().kind != storage::ErrorClass::absent)
      throw std::runtime_error("cannot read the agreed roster " + _at.path.string() + ": " + storage::describe(held.error()));
    if (held) {
      const auto& bytes = held.value();
      try {
        net::Reader reader(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
        const auto head = reader.view(magic.size());
        const std::string_view version(reinterpret_cast<const char*>(head.data()), head.size());
        if (version != magic && version != magic_v1) throw net::DecodeError("not an agreed roster");
        const auto count = reader.u32();
        for (uint32_t i = 0; i < count; ++i) {
          identity::NodeId id;
          id.bytes = reader.fixed<sizeof(id.bytes)>();
          auto vote = Vote::voting;
          if (version == magic) {
            const auto byte = reader.u8();
            if (byte > static_cast<uint8_t>(Vote::stood_down)) throw net::DecodeError("an unknown vote");
            vote = static_cast<Vote>(byte);
          }
          _members[id] = vote;
        }
        reader.finish();
      } catch (const net::DecodeError& error) {
        throw std::runtime_error("the agreed roster " + _at.path.string() + " cannot be read: " + error.what());
      }
      _found = true;
    }
  }
  _members[_self] = Vote::voting;
}

bool AgreedRoster::join(const std::vector<identity::NodeId>& ids) {
  contract::Lock lock(_mutex);
  bool changed = false;
  for (const auto& id : ids) {
    const auto [at, added] = _members.try_emplace(id, Vote::voting);
    if (!added && at->second == Vote::stood_down) {
      at->second = Vote::voting;
      changed = true;
    }
    changed = changed || added;
  }
  if (changed) _unwritten = true;
  return changed;
}

bool AgreedRoster::set_leaving(const identity::NodeId& id, bool leaving) {
  contract::Lock lock(_mutex);
  const auto at = _members.find(id);
  if (at == _members.end() || at->second == Vote::stood_down) return false;
  const auto vote = leaving ? Vote::leaving : Vote::voting;
  if (at->second == vote) return false;
  at->second = vote;
  _unwritten = true;
  return true;
}

bool AgreedRoster::stand_down(const identity::NodeId& id) {
  if (id == _self) throw std::invalid_argument("a node cannot stand itself down");
  Encoded encoded;
  {
    contract::Lock lock(_mutex);
    const auto at = _members.find(id);
    if (at == _members.end() || at->second == Vote::stood_down) return false;
    at->second = Vote::stood_down;
    encoded = encode_locked();
  }
  write(encoded);
  return true;
}

bool AgreedRoster::retire(const identity::NodeId& id) {
  if (id == _self) throw std::invalid_argument("a node cannot retire itself from the agreed roster");
  Encoded encoded;
  {
    contract::Lock lock(_mutex);
    if (!_members.erase(id)) return false;
    encoded = encode_locked();
  }
  write(encoded);
  return true;
}

std::set<identity::NodeId> AgreedRoster::members() const {
  contract::Lock lock(_mutex);
  std::set<identity::NodeId> out;
  for (const auto& [id, _] : _members) out.insert(out.end(), id);
  return out;
}

std::set<identity::NodeId> AgreedRoster::voting() const {
  contract::Lock lock(_mutex);
  std::set<identity::NodeId> out;
  for (const auto& [id, vote] : _members)
    if (vote == Vote::voting) out.insert(out.end(), id);
  return out;
}

std::map<identity::NodeId, Vote> AgreedRoster::votes() const {
  contract::Lock lock(_mutex);
  return _members;
}

void AgreedRoster::flush() {
  Encoded encoded;
  {
    contract::Lock lock(_mutex);
    if (!_unwritten) return;
    encoded = encode_locked();
  }
  write(encoded);
}

AgreedRoster::Encoded AgreedRoster::encode_locked() {
  net::Writer writer;
  writer.raw(std::span(reinterpret_cast<const uint8_t*>(magic.data()), magic.size()));
  writer.u32(static_cast<uint32_t>(_members.size()));
  for (const auto& [id, vote] : _members) {
    writer.raw(id.bytes);
    writer.u8(static_cast<uint8_t>(vote));
  }
  const auto bytes = writer.take();
  _unwritten = false;
  return {++_sequence, std::string(bytes.begin(), bytes.end())};
}

void AgreedRoster::write(const Encoded& encoded) {
  try {
    _file.write(encoded.sequence, encoded.bytes);
  } catch (...) {
    contract::Lock lock(_mutex);
    _unwritten = true;
    throw;
  }
}

}  // namespace dannan::membership
