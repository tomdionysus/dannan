//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/secure_memory.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

/// The labels Dannan derives its own two keys under. A host never repeats them: it takes the keys
/// from a ClusterKey, so a change of label cannot split a cluster.
struct DANNAN_API ClusterKeyLabels {
  std::string_view auth;        ///< The authentication key's.
  std::string_view cluster_id;  ///< The cluster id's.
};

/// Version 2, the wire's from 3 (TODO/2026-12-06-crypto-ports.md, "At rest").
inline constexpr ClusterKeyLabels cluster_key_v2{"dannan/auth/2", "dannan/cluster-id/2"};
/// Version 1, 0.14's and Macha's: given the SHA-256 adapters, so a host opens its v1 data. A bridge
/// for stores only (the maintainer, 2026-12-06): a root that loads it logs WARN once at startup
/// naming the store, stops once the store's migration has re-encrypted it under a v2-derived key.
/// Kept through 0.16.x, read-only use for existing state, until hosted stores have re-sealed.
inline constexpr ClusterKeyLabels cluster_key_v1{"dannan/auth/1", "dannan/cluster-id/1"};

/// The secret every node of a cluster shares, until certificates replace it (the degenerate
/// cluster CA with one node class):
///
///   master      the root's Hash over the key file, trailing CR and LF removed
///   auth        Kdf(master, no salt, labels.auth, 32 bytes)
///   cluster_id  Kdf(master, no salt, labels.cluster_id, 16 bytes)
///
/// Every other key is a hosted system's own, derive()d from master under its own label and size;
/// Dannan names none of them, and the host names no algorithm. Copies share one key and the Kdf,
/// which a copy keeps alive: the key is a value, carried in a NodeConfig, the channel's credentials
/// and a host's bridge. Thread-safe: nothing in it changes.
class DANNAN_API ClusterKey {
 public:
  /// Derives the two keys from `master`. @throws std::invalid_argument without a `kdf`.
  ClusterKey(Secret master, std::shared_ptr<const crypto::Kdf> kdf, ClusterKeyLabels labels);

  /// The secret the others are derived from. Valid while this or a copy lives.
  const Secret& master() const noexcept { return _keys->master; }
  /// The key the handshake proves. Valid while this or a copy lives.
  const Secret& auth() const noexcept { return _keys->auth; }
  /// What tells one cluster from another; not secret. Valid while this or a copy lives.
  const std::array<uint8_t, 16>& cluster_id() const noexcept { return _keys->cluster_id; }

  /// `size` bytes under `label`.
  Secret derive(std::string_view label, size_t size) const;

 private:
  struct Keys {
    Secret master;
    Secret auth;
    std::array<uint8_t, 16> cluster_id{};
  };
  std::shared_ptr<const Keys> _keys;
  std::shared_ptr<const crypto::Kdf> _kdf;
};

/// Reads the key file through `files`. Throws std::runtime_error when it cannot be read or holds
/// nothing but line ends. Waits on the state device.
DANNAN_API ClusterKey load_cluster_key(storage::FileSystem& files, const storage::Path& path, const crypto::Hash& hash, std::shared_ptr<const crypto::Kdf> kdf,
                                       ClusterKeyLabels labels);

}  // namespace dannan::identity
