//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/file_store.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>

#include "dannan/agree/wire.h"
#include "dannan/identity/crypto.h"
#include "dannan/net/codec.h"

// The red step's stub leaves the codec unused.
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-const-variable"

namespace dannan::agree {
namespace {

using net::Reader;
using net::Writer;

// A record: its length, the length again inverted (so a cut length is told from a corrupt one), the payload's SHA-256,
// then the payload.
constexpr size_t record_head = 4 + 4 + 32;
// A snapshot: these bytes, a format version, then the body, then the SHA-256 of all before it.
constexpr std::array<uint8_t, 4> snapshot_magic{'D', 'N', 'A', 'S'};
constexpr uint8_t snapshot_version = 1;
// Nothing written here comes near this; a length past it is corrupt, never a record.
constexpr uint32_t max_record = 512u * 1024 * 1024;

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

void put(Writer& out, const std::optional<ReplicaSet>& set) {
  out.u8(set ? 1 : 0);
  if (!set) return;
  out.u64(set->version);
  out.u32(static_cast<uint32_t>(set->nodes.size()));
  for (const auto& node : set->nodes) out.fixed(node.bytes);
}

std::optional<ReplicaSet> get_set(Reader& in) {
  if (in.u8() == 0) return std::nullopt;
  ReplicaSet out;
  out.version = in.u64();
  const auto count = in.u32();
  if (count > max_replicas) throw net::DecodeError("a replica set too large");
  for (uint32_t i = 0; i < count; ++i) {
    identity::NodeId node;
    node.bytes = in.fixed<16>();
    out.nodes.push_back(node);
  }
  return out;
}

void put(Writer& out, const std::optional<Bytes>& bytes) {
  out.u8(bytes ? 1 : 0);
  if (bytes) out.bytes(*bytes);
}

std::optional<Bytes> get_optional(Reader& in) {
  if (in.u8() == 0) return std::nullopt;
  return in.bytes(max_value);
}

void put(Writer& out, const SlotState& slot) {
  put(out, slot.served);
  put(out, slot.pending_from);
  put(out, slot.promised);
  out.u64(slot.stamp_floor);
  put(out, slot.forget_floor);
}

SlotState get_slot_state(Reader& in) {
  SlotState out;
  out.served = get_set(in);
  out.pending_from = get_set(in);
  out.promised = get_ballot(in);
  out.stamp_floor = in.u64();
  out.forget_floor = get_ballot(in);
  return out;
}

// Whole: a state kept never carries a delta, and `replaces` is never loaded.
void put(Writer& out, const AcceptorState& state) {
  put(out, state.promised);
  put(out, state.accepted);
  put(out, state.value);
  put(out, state.changed_at);
  out.bytes(state.summary);
  out.u8(state.has_value ? 1 : 0);
  out.u32(static_cast<uint32_t>(state.ancestry.size()));
  for (const auto& ballot : state.ancestry) put(out, ballot);
  out.u64(state.set_version);
}

AcceptorState get_state(Reader& in) {
  AcceptorState out;
  out.promised = get_ballot(in);
  out.accepted = get_ballot(in);
  out.value = get_optional(in);
  out.changed_at = get_ballot(in);
  out.summary = in.bytes(max_summary);
  out.has_value = in.u8() != 0;
  const auto ancestry = in.u32();
  if (ancestry > max_ancestry) throw net::DecodeError("an ancestry too long");
  for (uint32_t i = 0; i < ancestry; ++i) out.ancestry.push_back(get_ballot(in));
  out.set_version = in.u64();
  return out;
}

void put(Writer& out, const Held& held) {
  put(out, held.slot);
  put(out, held.floor);
  out.u32(static_cast<uint32_t>(held.names.size()));
  for (size_t i = 0; i < held.names.size(); ++i) {
    out.bytes(held.names[i]);
    put(out, held.states[i]);
  }
}

Held get_held(Reader& in) {
  Held out;
  out.slot = get_slot_state(in);
  out.floor = get_ballot(in);
  const auto count = in.u32();
  for (uint32_t i = 0; i < count; ++i) {
    out.names.push_back(in.bytes(max_name));
    out.states.push_back(get_state(in));
  }
  return out;
}

std::array<uint8_t, 32> digest_of(std::span<const uint8_t> bytes) { return identity::sha256(bytes).bytes; }

uint32_t u32_at(std::span<const uint8_t> bytes, size_t at) {
  return (uint32_t{bytes[at]} << 24) | (uint32_t{bytes[at + 1]} << 16) | (uint32_t{bytes[at + 2]} << 8) | uint32_t{bytes[at + 3]};
}

}  // namespace

FileStore::FileStore(boost::asio::any_io_executor executor, storage::FileSystem& files, FileStoreOptions options, std::optional<status::ScopedLogger> log,
                     std::string space)
    : _executor(std::move(executor)),
      _files(files),
      _options(std::move(options)),
      _log(std::move(log)),
      _space(std::move(space)),
      _memory(_executor, true, _options.codec, _log, _space) {
  _files.make_directories(_options.directory).or_throw();
  _files.sync_directory(_options.directory).or_throw();
  // Each directory above it, so one just made survives a crash with what it holds; one this process may not open is
  // left as it is.
  for (auto at = _options.directory; at != at.parent_path() && !at.parent_path().empty();) {
    at = at.parent_path();
    (void)_files.sync_directory(at);
  }
  _lock = _files.lock(_options.directory / "lock").or_throw();
  contract::Lock lock(_mutex);
  _intact.store(read_back());
}

FileStore::~FileStore() {
  contract::Lock lock(_mutex);
  if (_journal) (void)_journal->close();
}

bool FileStore::read_back() {
  // The red step's stub: nothing is read.
  _journal = _files.open(_options.directory / "log", storage::OpenMode::creating()).or_throw();
  return _options.ready_if_empty;
}

void FileStore::lose(const std::string& why) {
  _failed.store(true);
  if (_log) _log->error("space '" + _space + "': " + why + "; what its disk holds is unknown, so it votes no more until it is opened again");
}

bool FileStore::append(Slot, const Held&) { return true; }

bool FileStore::snapshot() { return true; }

void FileStore::keep(Slot slot, const Held& held, std::function<void(Kept)> done) {
  Kept out;
  {
    contract::Lock lock(_mutex);
    if (!_failed.load()) {
      out = _memory.keep_now(slot, held);
      if (out.kept) {
        // The states as kept, whole, so reading them back needs no codec.
        const auto after = _memory.held_now(slot, held.names, false);
        if (!append(slot, after))
          out = Kept{};
        else if (_journal_bytes > _options.snapshot_after)
          (void)snapshot();
      }
    }
  }
  boost::asio::post(_executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

void FileStore::load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) {
  _memory.load(slot, names, every, values, std::move(done));
}

void FileStore::load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) { _memory.load_prefix(slot, prefix, std::move(done)); }

void FileStore::load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) {
  _memory.load_page(slot, prefix, after, limit, std::move(done));
}

void FileStore::value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, uint64_t offset, uint64_t length,
                      std::function<void(std::optional<Fetched>)> done) {
  _memory.value(slot, name, ballot, since, offset, length, std::move(done));
}

void FileStore::records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) { _memory.records(std::move(done)); }

bool FileStore::ready() const { return _intact.load() && !_failed.load(); }

void FileStore::caught_up() { _intact.store(true); }

uint64_t FileStore::snapshots() const {
  contract::Lock lock(_mutex);
  return _snapshots;
}

}  // namespace dannan::agree
