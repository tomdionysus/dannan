//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The cluster key, v2 (TODO/2026-12-06-crypto-ports.md, "At rest"; agreed with Macha): the file
// read through the FileSystem port, its master the Suite's Hash over the file without trailing
// line ends, every subkey the Suite's Kdf over the master, no salt, under a label. Dannan's labels
// are "dannan/auth/2" (32 bytes) and "dannan/cluster-id/2" (16). v1 is the same code given the
// SHA-256 adapters and the /1 labels, so a host can open its v1 data at the restart.
//
// The known answers were computed apart from the adapters (Python's hashlib and hmac, RFC 5869 by
// hand, 2026-12-06), so the adapters are not checked against themselves.

#include <gtest/gtest.h>

#include <cerrno>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/sim/disk.h"

namespace dannan::identity {
namespace {

std::string hex(std::span<const uint8_t> bytes) {
  std::string out;
  char pair[3];
  for (const auto byte : bytes) {
    std::snprintf(pair, sizeof(pair), "%02x", byte);
    out += pair;
  }
  return out;
}

// A file that fails as it is told: its size, its read, or a read that finds the file shorter than
// its size said (it shrank between the two).
class FaultyFile final : public storage::File {
 public:
  enum class Fault { size, read, shrunk };
  explicit FaultyFile(Fault fault) : _fault(fault) {}
  storage::Result<size_t> read_at(uint64_t offset, std::span<uint8_t> into) override {
    if (_fault == Fault::read) return failed();
    if (offset > 0) return size_t{0};
    into[0] = 'k';
    return size_t{1};
  }
  storage::Result<size_t> write_at(uint64_t, std::span<const uint8_t>) override { return failed(); }
  storage::Result<size_t> append(std::span<const uint8_t>) override { return failed(); }
  storage::Result<void> truncate(uint64_t) override { return failed(); }
  storage::Result<uint64_t> size() override {
    if (_fault == Fault::size) return failed();
    return uint64_t{8};
  }
  storage::Result<void> sync() override { return failed(); }
  storage::Result<void> close() override { return {}; }

 private:
  static storage::Error failed() { return {"read", "/k", EIO, storage::ErrorClass::io}; }
  Fault _fault;
};

// The disk, but the next file opened is a FaultyFile.
class FaultyFiles final : public storage::FileSystem {
 public:
  FaultyFiles(storage::FileSystem& inner, FaultyFile::Fault fault) : _inner(inner), _fault(fault) {}
  storage::Result<std::unique_ptr<storage::File>> open(const storage::Path&, storage::OpenMode) override {
    return std::unique_ptr<storage::File>(std::make_unique<FaultyFile>(_fault));
  }
  storage::Result<void> rename(const storage::Path& from, const storage::Path& to) override { return _inner.rename(from, to); }
  storage::Result<void> link(const storage::Path& from, const storage::Path& to) override { return _inner.link(from, to); }
  storage::Result<void> remove(const storage::Path& path) override { return _inner.remove(path); }
  storage::Result<std::vector<storage::Entry>> list(const storage::Path& directory) override { return _inner.list(directory); }
  storage::Result<storage::Entry> stat(const storage::Path& path) override { return _inner.stat(path); }
  storage::Result<void> make_directories(const storage::Path& path, unsigned permissions) override { return _inner.make_directories(path, permissions); }
  storage::Result<void> sync_directory(const storage::Path& directory) override { return _inner.sync_directory(directory); }
  storage::Result<void> sync_all(const storage::Path& any_on_it) override { return _inner.sync_all(any_on_it); }
  storage::Result<storage::Space> space(const storage::Path& any_on_it) override { return _inner.space(any_on_it); }
  storage::Result<std::unique_ptr<storage::Lock>> lock(const storage::Path& path) override { return _inner.lock(path); }

 private:
  storage::FileSystem& _inner;
  FaultyFile::Fault _fault;
};

class ClusterKeyTest : public ::testing::Test {
 protected:
  void write(const storage::Path& path, std::string_view text) {
    auto file = disk.open(path, storage::OpenMode::creating()).or_throw();
    file->append(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size())).or_throw();
    file->close().or_throw();
  }
  ClusterKey load(const storage::Path& path) { return load_cluster_key(disk, path, sha384, hkdf384, cluster_key_v2); }

  test::sim::Random random{1};
  test::sim::Disk disk{random};
  crypto::openssl::EvpHash sha384{crypto::algorithm::sha384};
  std::shared_ptr<const crypto::Kdf> hkdf384 = std::make_shared<crypto::openssl::EvpHkdf>(crypto::algorithm::sha384);
  crypto::openssl::EvpHash sha256{crypto::algorithm::sha256};
  std::shared_ptr<const crypto::Kdf> hkdf256 = std::make_shared<crypto::openssl::EvpHkdf>(crypto::algorithm::sha256);
};

TEST_F(ClusterKeyTest, DannansLabelsAreTheV2Ones) {
  EXPECT_EQ(cluster_key_v2.auth, "dannan/auth/2");
  EXPECT_EQ(cluster_key_v2.cluster_id, "dannan/cluster-id/2");
  EXPECT_EQ(cluster_key_v1.auth, "dannan/auth/1");
  EXPECT_EQ(cluster_key_v1.cluster_id, "dannan/cluster-id/1");
}

TEST_F(ClusterKeyTest, DerivesV2FromTheFileThroughThePorts) {
  write("/k", "known answer secret\n");
  const auto key = load("/k");
  EXPECT_EQ(hex(key.master().reveal()), "8e995bf0bf1a28f21247eb927579d163d3e9b46f11b4fecf8b50c1db79066a71b54a2b83a30f1a8075f86277c63b3713");
  EXPECT_EQ(hex(key.auth().reveal()), "fb48e5943cba88c7aa99abfe8313ae013bba9bc8fa2b21b034d57a6588c32f85");
  EXPECT_EQ(hex(key.cluster_id()), "76d088bbebdb5427d1caf2eebc28a9ab");
}

// A hosted system's keys are its own derivations from the master, under its own labels and sizes;
// it names no algorithm (Macha, 2026-12-06).
TEST_F(ClusterKeyTest, DerivesAHostedSystemsKeyUnderItsLabel) {
  write("/k", "known answer secret");
  const auto key = load("/k");
  EXPECT_EQ(hex(key.derive("store/storage/1", 32).reveal()), "aa9914c8c62e51f0a53111d64446dccdb93bd6c058b14c9ea1fdffafd540ce6a");
  EXPECT_EQ(key.derive("store/storage/1", 64).size(), 64u);
  EXPECT_EQ(hex(key.derive("store/storage/1", 64).reveal()).substr(0, 64), hex(key.derive("store/storage/1", 32).reveal()));
}

TEST_F(ClusterKeyTest, IgnoresTheFilesTrailingLineEnds) {
  write("/a", "shared secret\n\r\n");
  write("/b", "shared secret");
  const auto a = load("/a");
  const auto b = load("/b");
  EXPECT_EQ(a.master(), b.master());
  EXPECT_EQ(a.auth(), b.auth());
  EXPECT_EQ(a.cluster_id(), b.cluster_id());
}

TEST_F(ClusterKeyTest, AnotherSecretIsAnotherCluster) {
  write("/a", "one");
  write("/b", "two");
  const auto a = load("/a");
  const auto b = load("/b");
  EXPECT_FALSE(a.auth() == b.auth());
  EXPECT_NE(a.cluster_id(), b.cluster_id());
}

TEST_F(ClusterKeyTest, RefusesAMissingOrEmptyFile) {
  EXPECT_THROW(load("/absent"), std::runtime_error);
  write("/empty", "\r\n");
  EXPECT_THROW(load("/empty"), std::runtime_error);
}

// A read that fails is refused, saying so; a file that shrank between its size and its read is
// read for what it holds.
TEST_F(ClusterKeyTest, RefusesAFileThatCannotBeRead) {
  FaultyFiles no_size(disk, FaultyFile::Fault::size);
  EXPECT_THROW(load_cluster_key(no_size, "/k", sha384, hkdf384, cluster_key_v2), std::runtime_error);
  FaultyFiles no_read(disk, FaultyFile::Fault::read);
  EXPECT_THROW(load_cluster_key(no_read, "/k", sha384, hkdf384, cluster_key_v2), std::runtime_error);
  FaultyFiles shrunk(disk, FaultyFile::Fault::shrunk);
  write("/one", "k");
  EXPECT_EQ(load_cluster_key(shrunk, "/k", sha384, hkdf384, cluster_key_v2).master(), load("/one").master());
}

// A host that holds the master another way (its own key file) takes the same keys from Dannan, so
// a change of label cannot split a cluster.
TEST_F(ClusterKeyTest, IsTheSameFromItsMaster) {
  write("/k", "known answer secret");
  const auto loaded = load("/k");
  const ClusterKey made(Secret(loaded.master().reveal()), hkdf384, cluster_key_v2);
  EXPECT_EQ(made.master(), loaded.master());
  EXPECT_EQ(made.auth(), loaded.auth());
  EXPECT_EQ(made.cluster_id(), loaded.cluster_id());
}

// Copies share the key and its Kdf; each outlives the one it was copied from and the root's own
// handle on the Kdf.
TEST_F(ClusterKeyTest, CopiesHoldTheSameKey) {
  write("/k", "known answer secret");
  auto first = std::make_unique<ClusterKey>(load("/k"));
  hkdf384.reset();
  const ClusterKey copy = *first;
  first.reset();
  EXPECT_EQ(hex(copy.auth().reveal()), "fb48e5943cba88c7aa99abfe8313ae013bba9bc8fa2b21b034d57a6588c32f85");
  EXPECT_EQ(hex(copy.derive("store/storage/1", 32).reveal()), "aa9914c8c62e51f0a53111d64446dccdb93bd6c058b14c9ea1fdffafd540ce6a");
}

// The Kdf the root chose is the one used, for every subkey.
TEST_F(ClusterKeyTest, DerivesThroughTheKdfItWasGiven) {
  write("/k", "known answer secret");
  const auto counting = std::make_shared<test::CountingKdf>(*hkdf384);
  const auto key = load_cluster_key(disk, "/k", sha384, counting, cluster_key_v2);
  EXPECT_EQ(counting->calls(), 2u);
  (void)key.derive("store/storage/1", 32);
  EXPECT_EQ(counting->calls(), 3u);
}

TEST_F(ClusterKeyTest, RefusesToBeMadeWithoutAKdf) {
  EXPECT_THROW(ClusterKey(Secret(std::vector<uint8_t>(48, 1)), nullptr, cluster_key_v2), std::invalid_argument);
}

// v1, built in the root with the SHA-256 adapters and the /1 labels, derives what 0.14 and Macha
// derived: Macha's values from its crypto.cpp at 9a08846 (load_cluster_keys), so a host opens its
// v1 data unchanged.
TEST_F(ClusterKeyTest, V1DerivesWhatMachaDerivesFromTheSameFile) {
  write("/k", "known answer secret\n");
  const auto key = load_cluster_key(disk, "/k", sha256, hkdf256, cluster_key_v1);
  EXPECT_EQ(hex(key.master().reveal()), "899183ea0b780db7dad763cfa9603c34e807f81c0d166626d14956561f2ed36d");
  EXPECT_EQ(hex(key.derive("macha/storage/v1", 32).reveal()), "57632772427dd7afc4b4523f54d127611d6f3bc1d1611897957ef88d23c1cb21");
  EXPECT_EQ(hex(key.derive("macha/auth/v1", 32).reveal()), "0472aa22d3453676c52c4dc0e57604008e7fdeaa351db45afc0d4ed56ecdb220");
  EXPECT_EQ(hex(key.auth().reveal()), "f026f27ddd529c2f82d619d70db4902d94c4e035b487c662243fd7fa726656be");
  EXPECT_EQ(hex(key.cluster_id()), "847870566d62e12be264ed008b27e265");
}

// The stores' keys carry over the 0.15.0 restart only through v1: Dagda's (StorageKey::derive_v1,
// "macha/storage/v1") and Louhi's ("louhi/storage/v1") are HKDF-SHA256 over the SHA-256 master, so
// a root loads the v1 key beside the v2 one for them. The v2 master is another hash of the same
// file, and a store keyed from it could not open its data (Lir's re-keying question, 2026-12-06).
TEST_F(ClusterKeyTest, StoreKeysCarryOverThroughV1Only) {
  write("/k", "known answer secret\n");
  const auto v1 = load_cluster_key(disk, "/k", sha256, hkdf256, cluster_key_v1);
  EXPECT_EQ(hex(v1.derive("macha/storage/v1", 32).reveal()), "57632772427dd7afc4b4523f54d127611d6f3bc1d1611897957ef88d23c1cb21");
  EXPECT_EQ(hex(v1.derive("louhi/storage/v1", 32).reveal()), "e8a72b5512ca3bba9b4a2a351246fcdf1d8e39918f1e013544fb47a889f87277");
  const auto v2 = load("/k");
  EXPECT_FALSE(v2.derive("macha/storage/v1", 32) == v1.derive("macha/storage/v1", 32));
}

// Where the stores move (the maintainer, 2026-12-06, through the coordinating session): the v1
// load is a bridge. Dagda's v20 migration, and Louhi's in turn, re-encrypt each store under a key
// derived from v2 (HKDF-SHA384 over the SHA-384 master), then the root stops loading v1, and the
// release after deletes it. These are the keys they move to, computed apart from Dannan.
TEST_F(ClusterKeyTest, StoreKeysMoveToTheseV2Keys) {
  write("/k", "known answer secret\n");
  const auto v2 = load("/k");
  EXPECT_EQ(hex(v2.derive("dagda/storage/2", 32).reveal()), "eec8742b28a0085f318af3a72c787ab9e6b076d336e2cdb30ccde7a0e7304abc");
  EXPECT_EQ(hex(v2.derive("louhi/storage/2", 32).reveal()), "cc5c45eef11f32460f8fadb95a2c7af702a8f60020ee52cdbac9c9da75bfe9e4");
}

}  // namespace
}  // namespace dannan::identity
