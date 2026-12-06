//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/cluster_key.h"

#include <algorithm>
#include <stdexcept>

#include "dannan/identity/crypto.h"

namespace dannan::identity {
namespace {

std::span<const uint8_t> bytes_of(std::string_view text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

}  // namespace

ClusterKey::ClusterKey(Secret master, std::shared_ptr<const crypto::Kdf> kdf, ClusterKeyLabels labels) : _kdf(std::move(kdf)) {
  if (!_kdf) throw std::invalid_argument("a cluster key needs a Kdf");
  auto keys = std::make_shared<Keys>();
  keys->auth = _kdf->derive(master.reveal(), {}, bytes_of(labels.auth), 32);
  const auto id = _kdf->derive(master.reveal(), {}, bytes_of(labels.cluster_id), keys->cluster_id.size());
  std::copy_n(id.reveal().begin(), keys->cluster_id.size(), keys->cluster_id.begin());
  keys->master = std::move(master);
  _keys = std::move(keys);
}

Secret ClusterKey::derive(std::string_view label, size_t size) const { return _kdf->derive(_keys->master.reveal(), {}, bytes_of(label), size); }

ClusterKey load_cluster_key(storage::FileSystem& files, const storage::Path& path, const crypto::Hash& hash, std::shared_ptr<const crypto::Kdf> kdf,
                            ClusterKeyLabels labels) {
  auto opened = files.open(path, storage::OpenMode::reading());
  if (!opened) throw std::runtime_error("cannot open cluster key file: " + storage::describe(opened.error()));
  auto& file = *opened.value();
  const auto size = file.size();
  if (!size) throw std::runtime_error("cannot read cluster key file: " + storage::describe(size.error()));
  SecureBuffer secret(size.value());
  size_t held_bytes = 0;
  while (held_bytes < secret.size()) {
    const auto read = file.read_at(held_bytes, std::span(secret).subspan(held_bytes));
    if (!read) throw std::runtime_error("cannot read cluster key file: " + storage::describe(read.error()));
    if (read.value() == 0) break;
    held_bytes += read.value();
  }
  secret.resize(held_bytes);
  while (!secret.empty() && (secret.back() == '\n' || secret.back() == '\r')) secret.pop_back();
  if (secret.empty()) throw std::runtime_error("cluster key file " + path.string() + " is empty");
  auto master = hash.digest(secret);
  Secret held(master);
  cleanse(master);
  return ClusterKey(std::move(held), std::move(kdf), labels);
}

}  // namespace dannan::identity
