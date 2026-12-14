//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/founding.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <string_view>

#include "dannan/agree/wire.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/durable_file.h"
#include "dannan/net/message.h"

namespace dannan::agree {

namespace asio = boost::asio;
using net::Reader;
using net::Writer;

namespace {

constexpr uint8_t record_version = 1;
constexpr uint8_t advert_version = 1;
constexpr uint8_t state_version = 1;
constexpr size_t advert_size = 1 + 4 + 16 + 16 + 32;
// The most nodes a record names: a set's count is a u16 on the wire.
constexpr size_t max_set = 0xffff;

void put_record(Writer& out, const Genesis& record) {
  if (record.set.empty() || record.set.size() > max_set) throw std::invalid_argument("a founding record's set names 1 to 65535 nodes");
  out.u8(record_version);
  out.u32(record.slots);
  out.u16(static_cast<uint16_t>(record.set.size()));
  for (const auto& node : record.set) out.fixed(node.bytes);
  out.fixed(record.founder.bytes);
  out.fixed(record.id.bytes);
}

Genesis get_record(Reader& in) {
  if (in.u8() != record_version) throw net::DecodeError("a founding record of a version this build does not read");
  Genesis out;
  out.slots = in.u32();
  if (out.slots == 0 || out.slots > max_slots) throw net::DecodeError("a founding record's slot count is out of range");
  const auto count = in.u16();
  if (count == 0) throw net::DecodeError("a founding record's set is empty");
  out.set.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    identity::NodeId node;
    node.bytes = in.fixed<16>();
    if (!out.set.empty() && !(out.set.back() < node)) throw net::DecodeError("a founding record's set is not sorted, or repeats a node");
    out.set.push_back(node);
  }
  out.founder.bytes = in.fixed<16>();
  out.id.bytes = in.fixed<16>();
  return out;
}

void put_ballot(Writer& out, const FoundingBallot& ballot) {
  out.u64(ballot.counter);
  out.fixed(ballot.id.bytes);
}

FoundingBallot get_ballot(Reader& in) {
  FoundingBallot out;
  out.counter = in.u64();
  out.id.bytes = in.fixed<16>();
  return out;
}

std::string short_id(const FoundingId& id) { return to_string(id).substr(0, 8); }

}  // namespace

net::Bytes encode_genesis(const Genesis& record) {
  Writer out;
  put_record(out, record);
  return out.take();
}

Genesis decode_genesis(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  auto out = get_record(in);
  in.finish();
  return out;
}

std::array<uint8_t, 32> genesis_digest(const Genesis& record) {
  identity::Sha256Hasher hasher;
  hasher.update(encode_genesis(record));
  return hasher.finish().bytes;
}

uint64_t table_fingerprint(const Genesis& record) {
  // Over the whole record, so it never equals the fingerprint of a configured set, which has no id.
  const auto encoded = encode_genesis(record);
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const auto byte : encoded) {
    hash ^= byte;
    hash *= 0x100000001b3ull;
  }
  return hash;
}

std::string describe(const Genesis& record) {
  return "founding record " + short_id(record.id) + " (founder " + to_string(record.founder).substr(0, 8) + ", " + std::to_string(record.set.size()) +
         (record.set.size() == 1 ? " node, " : " nodes, ") + std::to_string(record.slots) + " slots)";
}

GenesisAdvert advert_of(const Genesis& record) { return {record.slots, record.id, record.founder, genesis_digest(record)}; }

net::Bytes encode_advert(const GenesisAdvert& advert) {
  Writer out;
  out.u8(advert_version);
  out.u32(advert.slots);
  out.fixed(advert.id.bytes);
  out.fixed(advert.founder.bytes);
  out.fixed(advert.digest);
  return out.take();
}

std::optional<GenesisAdvert> decode_advert(std::span<const uint8_t> bytes) {
  if (bytes.size() != advert_size || bytes[0] != advert_version) return std::nullopt;
  Reader in(bytes);
  (void)in.u8();
  GenesisAdvert out;
  out.slots = in.u32();
  out.id.bytes = in.fixed<16>();
  out.founder.bytes = in.fixed<16>();
  out.digest = in.fixed<32>();
  return out;
}

net::Bytes encode_state(const FoundingState& state) {
  Writer out;
  out.u8(state_version);
  out.u8(static_cast<uint8_t>((state.promised ? 1 : 0) | (state.accepted ? 2 : 0) | (state.adopted ? 4 : 0)));
  if (state.promised) put_ballot(out, *state.promised);
  if (state.accepted) {
    put_ballot(out, state.accepted->first);
    put_record(out, state.accepted->second);
  }
  if (state.adopted) put_record(out, *state.adopted);
  return out.take();
}

FoundingState decode_state(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  if (in.u8() != state_version) throw net::DecodeError("a founding state of a version this build does not read");
  const auto flags = in.u8();
  if (flags & ~7u) throw net::DecodeError("a founding state with flags this build does not read");
  FoundingState out;
  if (flags & 1) out.promised = get_ballot(in);
  if (flags & 2) {
    auto ballot = get_ballot(in);
    out.accepted.emplace(ballot, get_record(in));
  }
  if (flags & 4) out.adopted = get_record(in);
  in.finish();
  return out;
}

FoundingState MemoryFoundingStore::load() {
  contract::Lock lock(_mutex);
  return _state;
}

void MemoryFoundingStore::keep(const FoundingState& state) {
  contract::Lock lock(_mutex);
  _state = state;
}

FileFoundingStore::FileFoundingStore(storage::FileSystem& files, std::filesystem::path path) : _files(files), _path(std::move(path)) {}

FoundingState FileFoundingStore::load() {
  auto read = storage::read_whole(_files, _path);
  if (!read) {
    if (read.error().kind == storage::ErrorClass::absent) return {};
    throw std::runtime_error("the founding register cannot be read: " + storage::describe(read.error()));
  }
  try {
    return decode_state(read.value());
  } catch (const net::DecodeError& error) {
    throw std::runtime_error("the founding register at " + _path.string() + " is not one this build reads: " + error.what());
  }
}

void FileFoundingStore::keep(const FoundingState& state) {
  const auto bytes = encode_state(state);
  identity::durable_replace_file(_path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), _files);
}

struct Founding::Core : std::enable_shared_from_this<Core> {
  Ports ports;
  // The configured set's fingerprint, or the slots' with no set.
  uint64_t configured_table = 0;
  uint64_t empty_table = 0;
  mutable contract::Mutex mutex;
  FoundingState state DANNAN_GUARDED_BY(mutex);
  bool started DANNAN_GUARDED_BY(mutex) = false;
  bool stopped DANNAN_GUARDED_BY(mutex) = false;

  std::optional<Genesis> held() const {
    contract::Lock lock(mutex);
    return state.adopted;
  }
};

Founding::Founding(Ports ports) : _core(std::make_shared<Core>()) {
  auto& core = *_core;
  core.ports = std::move(ports);
  std::sort(core.ports.configured.begin(), core.ports.configured.end());
  core.ports.configured.erase(std::unique(core.ports.configured.begin(), core.ports.configured.end()), core.ports.configured.end());
  core.empty_table = agree::table_fingerprint(core.ports.slots, ReplicaSet{});
  core.configured_table =
      core.ports.configured.empty() ? core.empty_table : agree::table_fingerprint(core.ports.slots, ReplicaSet::of(core.ports.configured, 0));
  if (!core.ports.store) core.ports.store = std::make_shared<MemoryFoundingStore>();
  auto state = core.ports.store->load();
  if (state.adopted) {
    if (state.adopted->slots != core.ports.slots)
      throw std::invalid_argument("this node keeps " + describe(*state.adopted) + ", and is configured with " + std::to_string(core.ports.slots) + " slots");
    if (!core.ports.configured.empty())
      throw std::invalid_argument("this node keeps " + describe(*state.adopted) + ", and is configured with a genesis set (agreement_genesis): keep one");
  }
  {
    contract::Lock lock(core.mutex);
    core.state = state;
  }
  if (state.adopted && core.ports.adopted) core.ports.adopted(*state.adopted);
}

Founding::~Founding() { stop(); }

void Founding::start() {
  std::optional<Genesis> held;
  {
    contract::Lock lock(_core->mutex);
    if (_core->started || _core->stopped) return;
    _core->started = true;
    held = _core->state.adopted;
  }
  if (held && _core->ports.publish) _core->ports.publish(genesis_advert_key, encode_advert(advert_of(*held)));
}

void Founding::stop() {
  contract::Lock lock(_core->mutex);
  _core->stopped = true;
}

void Founding::found(std::vector<identity::NodeId>, std::chrono::milliseconds, asio::any_io_executor executor, std::function<void(Founded)> done) {
  Founded out;
  out.record = _core->held();
  out.founded = out.record.has_value();
  if (!out.founded) out.why = "founding is not built yet";
  asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
}

std::optional<Genesis> Founding::record() const { return _core->held(); }

std::string Founding::status() const {
  const auto held = _core->held();
  if (held) return describe(*held);
  if (!_core->ports.configured.empty()) return "a configured genesis set: this node takes no part in founding";
  return "not founded";
}

void Founding::serve(const identity::NodeId&, const net::Message&, std::function<void(net::Message)> answer) {
  answer(net::error_reply(501, "not_built", "founding is not built yet"));
}

void Founding::heard() {}

void Founding::fetch_from(const identity::NodeId&, std::function<void()> then) { asio::post(_core->ports.executor, std::move(then)); }

uint64_t Founding::table() const {
  if (const auto held = _core->held()) return agree::table_fingerprint(*held);
  return _core->configured_table;
}

std::string Founding::admit(std::optional<std::span<const uint8_t>> peer_genesis, std::optional<uint64_t> peer_table) const {
  const auto held = _core->held();
  const auto& configured = _core->ports.configured;
  if (peer_genesis) {
    if (const auto theirs = decode_advert(*peer_genesis)) {
      if (theirs->slots != _core->ports.slots)
        return "the peer's agreement slot count (" + std::to_string(theirs->slots) + ") differs from this node's (" + std::to_string(_core->ports.slots) + ")";
      if (held && advert_of(*held) != *theirs)
        return "the peer holds founding record " + short_id(theirs->id) + " (founder " + to_string(theirs->founder).substr(0, 8) + "), and this node " +
               describe(*held) + ": two foundings never meet";
      if (!configured.empty())
        return "the peer holds founding record " + short_id(theirs->id) + ", and this node has a configured genesis set (agreement_genesis)";
      return {};
    }
  }
  // A peer that advertises no table (an older node) joins, and is refused at every agreement request.
  if (!peer_table) return {};
  const auto mine = table();
  if (*peer_table == mine) return {};
  // A founded node admits one with no record and no set, which adopts.
  if (held && *peer_table == _core->empty_table) return {};
  return "the peer's agreement slot table (count or genesis set) differs from this node's";
}

}  // namespace dannan::agree
