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
  bool intact = true;
  bool empty = true;
  uint64_t snapshot_sequence = 0;
  const auto directory = _options.directory;
  // A snapshot left half written by a crash was never renamed into place.
  if (const auto removed = _files.remove(directory / "snapshot.tmp"); !removed && removed.error().kind != storage::ErrorClass::absent) removed.or_throw();

  auto snapshot = storage::read_whole(_files, directory / "snapshot");
  if (!snapshot && snapshot.error().kind != storage::ErrorClass::absent) throw storage::StorageError(snapshot.error());
  if (snapshot) {
    empty = false;
    const auto& bytes = snapshot.value();
    bool good = bytes.size() >= snapshot_magic.size() + 1 + 32;
    if (good) {
      const auto body = std::span<const uint8_t>(bytes).first(bytes.size() - 32);
      good = std::equal(snapshot_magic.begin(), snapshot_magic.end(), bytes.begin()) && digest_of(body) == [&] {
        std::array<uint8_t, 32> tail{};
        std::copy(bytes.end() - 32, bytes.end(), tail.begin());
        return tail;
      }();
      if (good) try {
          Reader in(body.subspan(snapshot_magic.size()));
          if (in.u8() != snapshot_version) throw net::DecodeError("a snapshot of another version");
          snapshot_sequence = in.u64();
          const auto slots = in.u32();
          std::vector<std::pair<Slot, Held>> read;
          for (uint32_t i = 0; i < slots; ++i) {
            const auto slot = in.u32();
            read.emplace_back(slot, get_held(in));
          }
          in.finish();
          for (const auto& [slot, held] : read) _memory.restore(slot, held);
        } catch (const net::DecodeError&) {
          good = false;
        }
    }
    if (!good) {
      intact = false;
      snapshot_sequence = 0;
      if (_log)
        _log->error("space '" + _space + "': its snapshot at " + (directory / "snapshot").string() + " does not read back; it votes only once caught up");
    }
  }

  _journal = _files.open(directory / "log", storage::OpenMode::creating()).or_throw();
  _files.sync_directory(directory).or_throw();
  const auto size = _journal->size().or_throw();
  Bytes bytes(size);
  if (size > 0) {
    const auto read = _journal->read_at(0, bytes).or_throw();
    bytes.resize(read);
  }
  if (!bytes.empty()) empty = false;
  _sequence = snapshot_sequence;
  size_t at = 0;
  std::optional<size_t> cut;
  while (at < bytes.size()) {
    const auto left = bytes.size() - at;
    if (left < record_head) {
      cut = at;
      break;
    }
    const auto length = u32_at(bytes, at);
    if (length != ~u32_at(bytes, at + 4) || length > max_record) {
      intact = false;
      if (_log)
        _log->error("space '" + _space + "': a record of its log has a corrupt length at byte " + std::to_string(at) + "; it votes only once caught up");
      break;
    }
    if (left - record_head < length) {
      cut = at;
      break;
    }
    const auto payload = std::span<const uint8_t>(bytes).subspan(at + record_head, length);
    const bool last = at + record_head + length == bytes.size();
    std::array<uint8_t, 32> digest{};
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at + 8), 32, digest.begin());
    if (digest_of(payload) != digest) {
      if (last) {
        cut = at;
        break;
      }
      intact = false;
      if (_log) _log->error("space '" + _space + "': a record of its log does not read back at byte " + std::to_string(at) + "; it votes only once caught up");
      break;
    }
    try {
      Reader in(payload);
      const auto sequence = in.u64();
      const auto slot = in.u32();
      auto held = get_held(in);
      in.finish();
      // One written before the snapshot that holds it, left by a crash before the log was emptied.
      if (sequence > snapshot_sequence) {
        _memory.restore(slot, held);
        _sequence = std::max(_sequence, sequence);
      }
    } catch (const net::DecodeError&) {
      intact = false;
      if (_log) _log->error("space '" + _space + "': a record of its log does not decode at byte " + std::to_string(at) + "; it votes only once caught up");
      break;
    }
    at += record_head + length;
  }
  _journal_bytes = bytes.size();
  if (cut) {
    // A record cut short by a crash during its append was never answered: dropped.
    if (_log)
      _log->warn("space '" + _space + "': its log's last record was cut short at byte " + std::to_string(*cut) + " (a crash while it was written); dropped");
    _journal->truncate(*cut).or_throw();
    _journal->sync().or_throw();
    _journal_bytes = *cut;
  }
  if (empty) return _options.ready_if_empty;
  return intact;
}

void FileStore::lose(const std::string& why) {
  _failed.store(true);
  if (_log) _log->error("space '" + _space + "': " + why + "; what its disk holds is unknown, so it votes no more until it is opened again");
}

bool FileStore::append(Slot slot, const Held& after) {
  if (_options.before_first_keep && !_marked) {
    try {
      _options.before_first_keep();
    } catch (const std::exception& error) {
      lose(std::string("its first keep could not be marked: ") + error.what());
      return false;
    }
    _marked = true;
  }
  Writer payload;
  payload.u64(_sequence + 1);
  payload.u32(slot);
  put(payload, after);
  const auto& body = payload.data();
  Writer record;
  const auto length = static_cast<uint32_t>(body.size());
  record.u32(length);
  record.u32(~length);
  record.fixed(digest_of(body));
  record.raw(body);
  if (const auto wrote = _journal->append(record.data()); !wrote) {
    lose(storage::describe(wrote.error()));
    return false;
  }
  if (const auto synced = _journal->sync(); !synced) {
    lose(storage::describe(synced.error()));
    return false;
  }
  ++_sequence;
  _journal_bytes += record.data().size();
  return true;
}

bool FileStore::snapshot() {
  Writer out;
  out.raw(snapshot_magic);
  out.u8(snapshot_version);
  out.u64(_sequence);
  const auto image = _memory.image();
  out.u32(static_cast<uint32_t>(image.size()));
  for (const auto& [slot, held] : image) {
    out.u32(slot);
    put(out, held);
  }
  out.fixed(digest_of(out.data()));
  const auto directory = _options.directory;
  const auto fail = [&](const storage::Error& error) {
    lose(storage::describe(error));
    return false;
  };
  auto file = _files.open(directory / "snapshot.tmp", {true, true, true, false, true, 0600});
  if (!file) return fail(file.error());
  if (const auto r = file.value()->write_at(0, out.data()); !r) return fail(r.error());
  if (const auto r = file.value()->sync(); !r) return fail(r.error());
  if (const auto r = file.value()->close(); !r) return fail(r.error());
  if (const auto r = _files.rename(directory / "snapshot.tmp", directory / "snapshot"); !r) return fail(r.error());
  if (const auto r = _files.sync_directory(directory); !r) return fail(r.error());
  // The snapshot holds every record now: those left by a crash from here are skipped by their sequence.
  if (const auto r = _journal->truncate(0); !r) return fail(r.error());
  if (const auto r = _journal->sync(); !r) return fail(r.error());
  _journal_bytes = 0;
  ++_snapshots;
  return true;
}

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
