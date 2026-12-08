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

#include "dannan/identity/cluster_key.h"
#include "dannan/identity/node_id.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

// An exclusive lock on a state path, held for the process's life: taken
// before any state file is read, so two processes never share one. Throws
// std::runtime_error if the path is already in use. Taken through `fs` (the simulated disk in the
// harness). A node's is named ".dannan.lock".
class StateLock {
 public:
  StateLock(const std::filesystem::path& root, std::string_view name, storage::FileSystem& fs);
  ~StateLock();
  StateLock(const StateLock&) = delete;
  StateLock& operator=(const StateLock&) = delete;

 private:
  std::unique_ptr<storage::Lock> _lock;
};

// The node's durable id, from `state`/node-id (thirty-two hex digits),
// created with a random id, owner-only and durably, on first start, through `fs`. Throws
// std::runtime_error for a file that is not an id, or one that cannot be read.
NodeId load_or_create_node_id(const std::filesystem::path& state, storage::FileSystem& fs);

// Who this node is: the cluster key, its durable id, and this process's
// durability epoch, fresh on every start, so peers can tell a restart from
// a reconnect. Built while the state lock is held; read-only afterwards.
struct NodeIdentity {
  // `epoch`: the durability epoch; none, a fresh random one.
  NodeIdentity(const std::filesystem::path& state, storage::FileSystem& fs, std::optional<ClusterKey> key, std::optional<NodeId> epoch = {});

  // None: a node known by its certificate alone.
  std::optional<ClusterKey> key;
  NodeId id;
  NodeId durability_epoch;
};

}  // namespace dannan::identity
