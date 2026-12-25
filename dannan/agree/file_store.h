//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A durable acceptor store over the file system port (TODO/2026-12-24-placement.md, part 0): for Dannan's own small
/// spaces, the agreed roster first, and for a hosted system that wants one. It holds registers, never bulk.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/status/log.h"
#include "dannan/storage/file_system.h"

namespace dannan::agree {

/// Where a FileStore keeps a space, and how.
struct DANNAN_API FileStoreOptions {
  /// The space's own directory, made if absent: `snapshot`, `log` and `lock` are kept in it.
  storage::Path directory;
  /// Whether an empty directory may vote at once: true only at a cluster's first start, or for a node that never held
  /// state, as MemoryStore's `ready`. A directory holding state votes if what it holds reads back whole.
  bool ready_if_empty = false;
  /// The log's size past which the next keep writes a snapshot and empties the log.
  uint64_t snapshot_after = 4u * 1024 * 1024;
  /// MemoryStore's codec: how a value is summarised and a delta applied.
  MemoryStore::Codec codec{};
  /// Called once in the store's life, under its lock, before the first record it appends is written: so the caller
  /// marks, durably, that the store has answered before any answer can be given (the roster's mark, beside the node's
  /// id, node.cpp). A throw fails that keep, not kept, and the store votes no more, as a failed append does. None: no
  /// call.
  std::function<void()> before_first_keep;
};

/// An AcceptorStore kept on disk: every load answered from memory, every keep durable before it is answered.
///
/// keep() keeps in memory, then appends the names' resulting states, whole, to the log as one record (its length, its
/// SHA-256, a sequence number, the slot, the states, the record and the floor) and syncs it before `done`. So a record
/// read back never needs the codec. A failed append or sync answers not kept, and the store stops being ready: what
/// the disk holds is then unknown. Past `snapshot_after` a snapshot of every slot is written beside the log, synced
/// and renamed into place, then the log is emptied; a record at or below the snapshot's sequence number is not read
/// again.
///
/// At construction it reads the snapshot and the log back. A last record cut short (a crash during its append, so
/// never answered) is cut off. A bad record with more after it, or a bad snapshot, is state lost: the store answers
/// from what it read and is not ready until caught_up(). A second FileStore on the same directory, in this
/// process or another, is refused by the lock.
///
/// Every completion is posted to the executor, never called inline. Thread-safe; requests come one at a time per
/// space, as AcceptorStore says.
class DANNAN_API FileStore final : public AcceptorStore {
 public:
  /// Reads the directory through `files`, which outlives this. @throws storage::StorageError when the directory
  /// cannot be made or its lock is held, or the files cannot be read at all.
  FileStore(boost::asio::any_io_executor executor, storage::FileSystem& files, FileStoreOptions options, std::optional<status::ScopedLogger> log = std::nullopt,
            std::string space = {});
  ~FileStore() override;

  void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) override;
  void load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) override;
  void load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) override;
  void keep(Slot slot, const Held& held, std::function<void(Kept)> done) override;
  void value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, uint64_t offset, uint64_t length,
             std::function<void(std::optional<Fetched>)> done) override;
  bool ready() const override;
  /// Kept in each record and snapshot with the rest of the slot's record.
  bool keeps_stamp_floor() const override { return true; }
  void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) override;
  /// Agreement::recover() caught every slot up: ready from now on, unless a write has failed since.
  void caught_up() override;

  /// What this acceptor holds for `name`, for tests and Status.
  std::optional<AcceptorState> state(Slot slot, const Name& name) const { return _memory.state(slot, name); }
  /// How many snapshots it has written, for tests and Status.
  uint64_t snapshots() const;

 private:
  // Appends one record for `slot` holding `after`, synced; false when it could not, the store then not ready.
  bool append(Slot slot, const Held& after) DANNAN_REQUIRES(_mutex);
  // Writes a snapshot of everything and empties the log; false when it could not, the store then not ready.
  bool snapshot() DANNAN_REQUIRES(_mutex);
  // Reads the snapshot and the log into memory; false when state was lost.
  bool read_back() DANNAN_REQUIRES(_mutex);
  void lose(const std::string& why);

  boost::asio::any_io_executor _executor;
  storage::FileSystem& _files;
  const FileStoreOptions _options;
  const std::optional<status::ScopedLogger> _log;
  const std::string _space;
  MemoryStore _memory;
  std::unique_ptr<storage::Lock> _lock;
  std::atomic<bool> _intact{true};
  std::atomic<bool> _failed{false};
  mutable contract::Mutex _mutex;
  std::unique_ptr<storage::File> _journal DANNAN_GUARDED_BY(_mutex);
  uint64_t _journal_bytes DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _sequence DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _snapshots DANNAN_GUARDED_BY(_mutex) = 0;
  // Whether before_first_keep has been called and returned.
  bool _marked DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace dannan::agree
