//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>

#include "dannan/config/node_settings.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/storage/file_system.h"

// The cluster key as a node's root loads it: v2, Dannan's suite (SHA-384, HKDF-SHA384), from the
// real disk. Each call makes its own adapters; the key keeps its Kdf.
namespace dannan::test {

inline identity::ClusterKey load_cluster_key(const std::filesystem::path& path) {
  const crypto::openssl::EvpHash hash(crypto::algorithm::sha384);
  return identity::load_cluster_key(storage::posix_file_system(), path, hash, std::make_shared<const crypto::openssl::EvpHkdf>(crypto::algorithm::sha384),
                                    identity::cluster_key_v2);
}

// Writes `secret` to `path` as an operator would, then loads it.
inline identity::ClusterKey write_cluster_key(const std::filesystem::path& path, std::string_view secret) {
  std::ofstream(path) << secret;
  return load_cluster_key(path);
}

inline config::ClusterKeyReader cluster_key_reader() {
  return [](const std::filesystem::path& path) { return load_cluster_key(path); };
}

}  // namespace dannan::test
