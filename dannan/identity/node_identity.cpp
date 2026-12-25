//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/node_identity.h"

#include <cctype>
#include <cstring>
#include <stdexcept>
#include <string>

#include "dannan/identity/durable_file.h"
#include "dannan/identity/served_spaces.h"

namespace dannan::identity {

StateLock::StateLock(const std::filesystem::path& root, std::string_view name, storage::FileSystem& fs) {
  // As create_directories made them: the process's umask decides.
  if (const auto made = fs.make_directories(root, 0777); !made) throw storage::StorageError(made.error());
  const auto path = root / std::string(name);
  auto locked = fs.lock(path);
  if (!locked) {
    const auto& error = locked.error();
    if (error.operation == "open lock") throw std::runtime_error("cannot open the state lock " + path.string() + ": " + std::strerror(error.code));
    throw std::runtime_error("the state path " + root.string() + " is already in use: " + std::strerror(error.code));
  }
  _lock = std::move(locked).value();
}

StateLock::~StateLock() = default;

std::optional<NodeId> load_node_id(const std::filesystem::path& state, storage::FileSystem& fs) {
  const auto file = state / "node-id";
  auto held = storage::read_whole(fs, file);
  if (held) {
    std::string text(held.value().begin(), held.value().end());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    const auto id = NodeId::parse(text);
    if (!id) throw std::runtime_error("invalid node id in " + file.string());
    return id;
  }
  if (held.error().kind != storage::ErrorClass::absent) throw std::runtime_error("cannot read the node id: " + storage::describe(held.error()));
  return std::nullopt;
}

NodeId load_or_create_node_id(const std::filesystem::path& state, storage::FileSystem& fs, crypto::Entropy& entropy) {
  durable_create_directories(state, 0777, fs);
  if (const auto held = load_node_id(state, fs)) return *held;
  // The served-spaces record first: an id is never on disk without it, so an id without one is older than it.
  if (!load_served_spaces(state, fs)) store_served_spaces(state, ServedSpaces{}, fs);
  const auto id = NodeId::random(entropy);
  durable_replace_file(state / "node-id", to_string(id) + "\n", fs);
  return id;
}

bool roster_kept(const std::filesystem::path& state, storage::FileSystem& fs) {
  const auto held = fs.stat(state / "roster-kept");
  if (held) return true;
  if (held.error().kind != storage::ErrorClass::absent) throw std::runtime_error("cannot read the roster mark: " + storage::describe(held.error()));
  return false;
}

void mark_roster_kept(const std::filesystem::path& state, storage::FileSystem& fs) {
  if (!roster_kept(state, fs)) durable_replace_file(state / "roster-kept", "", fs);
}

NodeIdentity::NodeIdentity(const std::filesystem::path& state, storage::FileSystem& fs, crypto::Entropy& entropy, std::optional<ClusterKey> cluster_key,
                           std::optional<NodeId> epoch)
    : key(std::move(cluster_key)), id(load_or_create_node_id(state, fs, entropy)), durability_epoch(epoch ? *epoch : NodeId::random(entropy)) {}

}  // namespace dannan::identity
