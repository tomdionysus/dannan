//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The primitives the channel and the store seal with, against their
// published test vectors, and the cluster key: the inventory's rows "the
// cluster key file; the channel keyed from it" and "a durable node id".

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <unordered_set>

#include "dannan/identity/cluster_key.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

Bytes from_hex(std::string_view text) { return *unhex(std::string(text)); }

template <size_t N>
std::array<uint8_t, N> array_hex(std::string_view text) {
  const auto bytes = from_hex(text);
  std::array<uint8_t, N> out{};
  std::copy(bytes.begin(), bytes.end(), out.begin());
  return out;
}

// Dagda's ids and Dannan's fingerprints are 48-byte digests from 0.15.0: a fixed value beside
// Hash256, named for its size, not for the algorithm the root chose.
TEST(Crypto, Digest48OrdersHexesHashesAndReadsAsFixed) {
  Digest48 low;
  Digest48 high;
  high.bytes[47] = 1;
  EXPECT_LT(low, high);
  EXPECT_EQ(low, Digest48{});
  EXPECT_EQ(hex(high), std::string(94, '0') + "01");

  std::unordered_set<Digest48> set{low, high, high};
  EXPECT_EQ(set.size(), 2u);
  std::unordered_set<Hash256> set256{Hash256{}, Hash256{}};
  EXPECT_EQ(set256.size(), 1u);
  high.bytes[0] = 0xAB;
  EXPECT_NE(std::hash<Digest48>{}(high), std::hash<Digest48>{}(low));

  net::Writer writer;
  writer.raw(high.bytes);
  net::Reader reader(writer.data());
  Digest48 read;
  read.bytes = reader.fixed<48>();
  reader.finish();
  EXPECT_EQ(read, high);
}

TEST(Crypto, Sha256MatchesFips180) {
  const std::string abc = "abc";
  EXPECT_EQ(hex(sha256(std::span(reinterpret_cast<const uint8_t*>(abc.data()), abc.size()))),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  Sha256Hasher hasher;
  hasher.update(std::span(reinterpret_cast<const uint8_t*>(abc.data()), 1));
  hasher.update(std::span(reinterpret_cast<const uint8_t*>(abc.data()) + 1, 2));
  EXPECT_EQ(hex(hasher.finish()), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Crypto, HmacSha256MatchesRfc4231) {
  const Bytes key(20, 0x0b);
  const std::string data = "Hi There";
  EXPECT_EQ(hex(hmac_sha256(key, std::span(reinterpret_cast<const uint8_t*>(data.data()), data.size()))),
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
}

// The first 32 bytes of RFC 5869's first case.
TEST(Crypto, HkdfSha256MatchesRfc5869) {
  const Bytes ikm(22, 0x0b);
  const auto salt = from_hex("000102030405060708090a0b0c");
  const auto info = from_hex("f0f1f2f3f4f5f6f7f8f9");
  EXPECT_EQ(hex(hkdf_sha256(ikm, salt, info)), "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf");
}

TEST(Crypto, X25519MatchesRfc7748) {
  const auto alice_private = array_hex<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const auto bob_public = array_hex<32>("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
  EXPECT_EQ(hex(x25519_shared(alice_private, bob_public)), "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
}

TEST(Crypto, X25519KeyPairsAgree) {
  const auto alice = x25519_generate();
  const auto bob = x25519_generate();
  EXPECT_EQ(x25519_shared(alice.private_key, bob.public_key), x25519_shared(bob.private_key, alice.public_key));
}

TEST(Crypto, AesGcmOpensWhatItSealedWithTheSameAssociatedData) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const Bytes plain(1000, 0x5a);
  const Bytes aad{1, 2, 3};
  const auto sealed = aes_gcm_seal(key, plain, aad);
  EXPECT_EQ(sealed.ciphertext.size(), plain.size());
  EXPECT_EQ(aes_gcm_open(key, sealed.nonce, sealed.tag, sealed.ciphertext, aad), plain);
}

// An empty plaintext with associated data seals to an empty ciphertext.
TEST(Crypto, AesGcmSealsAnEmptyMessage) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const Bytes aad{1, 2, 3, 4, 5};
  const auto sealed = aes_gcm_seal(key, {}, aad);
  EXPECT_TRUE(sealed.ciphertext.empty());
  EXPECT_TRUE(aes_gcm_open(key, sealed.nonce, sealed.tag, sealed.ciphertext, aad).empty());
}

TEST(Crypto, AesGcmRefusesAnyAlteration) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const Bytes plain{1, 2, 3, 4};
  const Bytes aad{9};
  auto sealed = aes_gcm_seal(key, plain, aad);
  auto bad_text = sealed;
  bad_text.ciphertext[0] ^= 1;
  EXPECT_THROW(aes_gcm_open(key, bad_text.nonce, bad_text.tag, bad_text.ciphertext, aad), std::runtime_error);
  auto bad_tag = sealed;
  bad_tag.tag[0] ^= 1;
  EXPECT_THROW(aes_gcm_open(key, bad_tag.nonce, bad_tag.tag, bad_tag.ciphertext, aad), std::runtime_error);
  EXPECT_THROW(aes_gcm_open(key, sealed.nonce, sealed.tag, sealed.ciphertext, Bytes{8}), std::runtime_error);
}

// Sealing and opening into the caller's buffer (Dagda's single-buffer object paths): the
// same bytes as the allocating forms, out of place or exactly in place.
TEST(Crypto, AesGcmSealIntoMatchesSealInAndOutOfPlace) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const auto nonce = array_hex<12>("0f0e0d0c0b0a090807060504");
  Bytes plain(70000);
  for (size_t i = 0; i < plain.size(); ++i) plain[i] = static_cast<uint8_t>(i * 7);
  const Bytes aad{4, 5, 6};
  const auto sealed = aes_gcm_seal(key, nonce, plain, aad);
  Bytes out(plain.size());
  const auto apart = aes_gcm_seal_into(key, nonce, plain, out, aad);
  EXPECT_EQ(out, sealed.ciphertext);
  EXPECT_EQ(apart.nonce, sealed.nonce);
  EXPECT_EQ(apart.tag, sealed.tag);
  auto buffer = plain;
  const auto in_place = aes_gcm_seal_into(key, nonce, buffer, buffer, aad);
  EXPECT_EQ(buffer, sealed.ciphertext);
  EXPECT_EQ(in_place.tag, sealed.tag);
  // A fresh nonce each time, and what it seals opens.
  auto fresh = plain;
  const auto random = aes_gcm_seal_into(key, fresh, fresh, aad);
  EXPECT_NE(random.nonce, sealed.nonce);
  EXPECT_EQ(aes_gcm_open(key, random.nonce, random.tag, fresh, aad), plain);
}

TEST(Crypto, AesGcmOpenIntoMatchesOpenInAndOutOfPlace) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  Bytes plain(70000);
  for (size_t i = 0; i < plain.size(); ++i) plain[i] = static_cast<uint8_t>(i * 13);
  const Bytes aad{7};
  const auto sealed = aes_gcm_seal(key, plain, aad);
  Bytes out(plain.size());
  aes_gcm_open_into(key, sealed.nonce, sealed.tag, sealed.ciphertext, out, aad);
  EXPECT_EQ(out, plain);
  auto buffer = sealed.ciphertext;
  aes_gcm_open_into(key, sealed.nonce, sealed.tag, buffer, buffer, aad);
  EXPECT_EQ(buffer, plain);
}

TEST(Crypto, AesGcmIntoHandlesAnEmptyMessage) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const Bytes aad{1, 2};
  Bytes nothing;
  const auto seal = aes_gcm_seal_into(key, nothing, nothing, aad);
  EXPECT_TRUE(aes_gcm_open(key, seal.nonce, seal.tag, nothing, aad).empty());
  EXPECT_NO_THROW(aes_gcm_open_into(key, seal.nonce, seal.tag, nothing, nothing, aad));
}

// A message that does not authenticate leaves no plaintext behind: out is zeroed, in place
// or not, and the refusal is the one aes_gcm_open gives.
TEST(Crypto, AesGcmOpenIntoZeroesItsOutputOnAnyAlteration) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  const Bytes plain(4096, 0x33);
  const Bytes aad{9};
  auto sealed = aes_gcm_seal(key, plain, aad);
  sealed.tag[0] ^= 1;
  Bytes out(plain.size(), 0xee);
  EXPECT_THROW(aes_gcm_open_into(key, sealed.nonce, sealed.tag, sealed.ciphertext, out, aad), std::runtime_error);
  EXPECT_EQ(out, Bytes(plain.size(), 0));
  auto buffer = sealed.ciphertext;
  EXPECT_THROW(aes_gcm_open_into(key, sealed.nonce, sealed.tag, buffer, buffer, aad), std::runtime_error);
  EXPECT_EQ(buffer, Bytes(plain.size(), 0));
}

// The output is exactly the input's size, and either the input itself or apart from it.
TEST(Crypto, AesGcmIntoRefusesAWrongSizeOrAPartialOverlap) {
  const auto key = array_hex<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  Bytes buffer(64, 1);
  Bytes small(63);
  EXPECT_THROW(aes_gcm_seal_into(key, buffer, small), std::invalid_argument);
  const auto seal = aes_gcm_seal_into(key, buffer, buffer);
  EXPECT_THROW(aes_gcm_open_into(key, seal.nonce, seal.tag, buffer, small), std::invalid_argument);
  Bytes wide(80, 1);
  const auto front = std::span<uint8_t>(wide).first(64);
  const auto shifted = std::span<uint8_t>(wide).subspan(8, 64);
  EXPECT_THROW(aes_gcm_seal_into(key, front, shifted), std::invalid_argument);
  EXPECT_THROW(aes_gcm_open_into(key, seal.nonce, seal.tag, front, shifted), std::invalid_argument);
}

TEST(Crypto, ConstantTimeEqualComparesLengthAndContent) {
  EXPECT_TRUE(constant_time_equal(Bytes{1, 2}, Bytes{1, 2}));
  EXPECT_FALSE(constant_time_equal(Bytes{1, 2}, Bytes{1, 3}));
  EXPECT_FALSE(constant_time_equal(Bytes{1, 2}, Bytes{1, 2, 3}));
}

TEST(NodeId, IsSixteenRandomBytesShownAsHex) {
  const auto a = NodeId::random();
  const auto b = NodeId::random();
  EXPECT_NE(a, b);
  EXPECT_EQ(to_string(a).size(), 32u);
  EXPECT_EQ(NodeId::parse(to_string(a)), a);
  EXPECT_FALSE(NodeId::parse("xyz").has_value());
  EXPECT_FALSE(NodeId::parse(std::string(30, 'a')).has_value());
}

// The cluster key file is a secret shared by every node. Its derivation is
// wire v1's and is pinned here by its labels: master is SHA-256 of the file
// without trailing line ends; auth and the cluster id are HKDF of master
// under "dannan/auth/1" and "dannan/cluster-id/1".
TEST(ClusterKey, DerivesFromTheFileWithoutItsLineEnds) {
  test::TempDir dir;
  const auto a = dir.path() / "a.key";
  const auto b = dir.path() / "b.key";
  std::ofstream(a) << "shared secret\n\r\n";
  std::ofstream(b) << "shared secret";
  const auto ka = load_cluster_key(a);
  const auto kb = load_cluster_key(b);
  EXPECT_EQ(ka.master, kb.master);
  const std::string secret = "shared secret";
  const auto master = sha256(std::span(reinterpret_cast<const uint8_t*>(secret.data()), secret.size()));
  EXPECT_EQ(ka.master, master.bytes);
  const std::string auth_label = "dannan/auth/1";
  EXPECT_EQ(ka.auth, hkdf_sha256(ka.master, {}, std::span(reinterpret_cast<const uint8_t*>(auth_label.data()), auth_label.size())));
  const std::string id_label = "dannan/cluster-id/1";
  const auto id = hkdf_sha256(ka.master, {}, std::span(reinterpret_cast<const uint8_t*>(id_label.data()), id_label.size()));
  EXPECT_TRUE(std::equal(ka.cluster_id.begin(), ka.cluster_id.end(), id.begin()));
}

// A hosted system that holds the master another way (Macha's own key file)
// takes the same keys from Dannan, not by repeating its labels: the labels
// are Dannan's, named once, and the derivation from master is the file's.
TEST(ClusterKey, IsDerivedFromItsMasterUnderDannansOwnLabels) {
  EXPECT_EQ(cluster_auth_label, "dannan/auth/1");
  EXPECT_EQ(cluster_id_label, "dannan/cluster-id/1");
  test::TempDir dir;
  std::ofstream(dir.path() / "a.key") << "shared secret\n";
  const auto loaded = load_cluster_key(dir.path() / "a.key");
  const auto derived = ClusterKey::from_master(loaded.master);
  EXPECT_EQ(derived.master, loaded.master);
  EXPECT_EQ(derived.auth, loaded.auth);
  EXPECT_EQ(derived.cluster_id, loaded.cluster_id);
}

TEST(ClusterKey, AnotherSecretIsAnotherCluster) {
  test::TempDir dir;
  std::ofstream(dir.path() / "a.key") << "one";
  std::ofstream(dir.path() / "b.key") << "two";
  const auto a = load_cluster_key(dir.path() / "a.key");
  const auto b = load_cluster_key(dir.path() / "b.key");
  EXPECT_NE(a.auth, b.auth);
  EXPECT_NE(a.cluster_id, b.cluster_id);
}

TEST(ClusterKey, RefusesAMissingOrEmptyFile) {
  test::TempDir dir;
  EXPECT_THROW(load_cluster_key(dir.path() / "absent.key"), std::runtime_error);
  std::ofstream(dir.path() / "empty.key") << "\n";
  EXPECT_THROW(load_cluster_key(dir.path() / "empty.key"), std::runtime_error);
}

// A hosted system's keys are its own derivations from the master, under
// its own labels; Dannan names none of them.
TEST(ClusterKey, DerivesAHostedSystemsKeyUnderItsLabel) {
  test::TempDir dir;
  std::ofstream(dir.path() / "a.key") << "secret";
  const auto key = load_cluster_key(dir.path() / "a.key");
  const std::string label = "store/storage/1";
  EXPECT_EQ(key.derive("store/storage/1"), hkdf_sha256(key.master, {}, std::span(reinterpret_cast<const uint8_t*>(label.data()), label.size())));
}

// Sealing under a given nonce is what sealing under a fresh one does with
// that nonce: deterministic, and opened by the ordinary open. It exists so
// a frame's bytes can be pinned in a test.
TEST(Crypto, SealingUnderAGivenNonceMatchesTheRandomPath) {
  std::array<uint8_t, 32> key{};
  for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(i * 7 + 1);
  const Bytes plaintext{'f', 'r', 'a', 'm', 'e'};
  const Bytes associated{1, 2, 3, 4};
  const auto random = aes_gcm_seal(key, plaintext, associated);
  const auto given = aes_gcm_seal(key, random.nonce, plaintext, associated);
  EXPECT_EQ(given.nonce, random.nonce);
  EXPECT_EQ(given.tag, random.tag);
  EXPECT_EQ(given.ciphertext, random.ciphertext);
  EXPECT_EQ(aes_gcm_open(key, given.nonce, given.tag, given.ciphertext, associated), plaintext);
}
// The public half of a private scalar, RFC 7748 section 6.1's vector; the
// same as the generated pair's, and as the scalar times the base point.
TEST(Crypto, X25519PublicFromPrivate) {
  const auto alice_private = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  ASSERT_TRUE(alice_private && alice_private->size() == 32);
  const auto alice_public = x25519_public(std::span<const uint8_t, 32>(alice_private->data(), 32));
  EXPECT_EQ(hex(alice_public), "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
  const auto pair = x25519_generate();
  EXPECT_EQ(x25519_public(pair.private_key), pair.public_key);
  std::array<uint8_t, 32> base{9};
  EXPECT_EQ(x25519_public(pair.private_key), x25519_shared(pair.private_key, base));
}

// Macha's own code gave these (crypto.cpp at 9a08846, load_cluster_keys, this file's secret). The
// disk is sealed under the storage key, so a difference here leaves every object unreadable.
TEST(ClusterKey, DerivesWhatMachaDerivesFromTheSameFile) {
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << "known answer secret\n";
  const auto key = load_cluster_key(dir.path() / "k");
  const auto hex = [](std::span<const uint8_t> bytes) {
    std::string out;
    char pair[3];
    for (const auto byte : bytes) {
      std::snprintf(pair, sizeof(pair), "%02x", byte);
      out += pair;
    }
    return out;
  };
  EXPECT_EQ(hex(key.master), "899183ea0b780db7dad763cfa9603c34e807f81c0d166626d14956561f2ed36d");
  EXPECT_EQ(hex(key.derive("macha/storage/v1")), "57632772427dd7afc4b4523f54d127611d6f3bc1d1611897957ef88d23c1cb21");
  EXPECT_EQ(hex(key.derive("macha/auth/v1")), "0472aa22d3453676c52c4dc0e57604008e7fdeaa351db45afc0d4ed56ecdb220");
}

}  // namespace
}  // namespace dannan::identity
