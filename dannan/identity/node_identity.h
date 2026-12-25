//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/identity/node_id.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

// An exclusive lock on a state path, held for the process's life: taken
// before any state file is read, so two processes never share one. Throws
// std::runtime_error if the path is already in use. Taken through `fs` (the simulated disk in the
// harness). A node's is named ".dannan.lock".
class DANNAN_API StateLock {
 public:
  /// Takes the lock `name` in `root`, which is made if missing. Waits on the state device, never for the lock. `fs` outlives it.
  StateLock(const std::filesystem::path& root, std::string_view name, storage::FileSystem& fs);
  ~StateLock();
  StateLock(const StateLock&) = delete;
  StateLock& operator=(const StateLock&) = delete;

 private:
  std::unique_ptr<storage::Lock> _lock;
};

/// The node's durable id, from `state`/node-id (thirty-two hex digits), read through `fs`; nothing
/// when there is none, and nothing is made. Throws std::runtime_error for a file that is not an
/// id, or one that cannot be read.
DANNAN_API std::optional<NodeId> load_node_id(const std::filesystem::path& state, storage::FileSystem& fs);
/// As above, and on first start created with an id drawn from `entropy`, owner-only and durably. Before it draws an
/// id it writes an empty served-spaces record (served_spaces.h) where there is none, so an id is never on disk without
/// one; an id already there gets none made.
DANNAN_API NodeId load_or_create_node_id(const std::filesystem::path& state, storage::FileSystem& fs, crypto::Entropy& entropy);

/// Whether this node's id has answered in the roster space (0.16.0): `state`/roster-kept, beside node-id and outside
/// the agreement directory. Absent, the id never served the roster (a new id, a custody id before its first start, a
/// node of 0.15.0), so an empty roster store answered nothing and votes at once; present with the roster store empty,
/// the store was lost under a kept id, and it recovers before it votes. Kept apart from node-id because a 0.15.0 node
/// reads that file as the id alone and refuses anything more, so a node rolled back would not start. Throws
/// std::runtime_error when it cannot be told.
DANNAN_API bool roster_kept(const std::filesystem::path& state, storage::FileSystem& fs);
/// Writes `state`/roster-kept durably (write, sync, rename, sync the directory) where it is absent: before the roster
/// store's first keep, so no answer is ever given without it. Throws std::runtime_error on failure.
DANNAN_API void mark_roster_kept(const std::filesystem::path& state, storage::FileSystem& fs);

// Who this node is: the cluster key, its durable id, and this process's
// durability epoch, fresh on every start, so peers can tell a restart from
// a reconnect. Built while the state lock is held; read-only afterwards.
struct DANNAN_API NodeIdentity {
  /// `epoch`: the durability epoch; none, a fresh one drawn from `entropy`.
  NodeIdentity(const std::filesystem::path& state, storage::FileSystem& fs, crypto::Entropy& entropy, std::optional<ClusterKey> key,
               std::optional<NodeId> epoch = {});

  /// None: a node known by its certificate alone.
  std::optional<ClusterKey> key;
  NodeId id;
  NodeId durability_epoch;
};

}  // namespace dannan::identity
