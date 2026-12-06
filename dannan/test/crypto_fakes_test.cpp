//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The crypto fakes (TODO/2026-12-06-crypto-ports.md, "Adapters"): a seeded Entropy that makes
// every key a test generates the same on every run, and a counting wrapper over each port that
// answers as the port it wraps.

#include "dannan/test/fixtures/crypto_fakes.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "dannan/crypto/openssl/adapters.h"

namespace dannan::crypto {
namespace {

namespace alg = algorithm;
using namespace dannan::test;

Bytes drawn(Entropy& entropy, size_t size) {
  Bytes out(size);
  entropy.fill(out);
  return out;
}

Secret secret_of(std::string_view text) { return Secret(Bytes(text.begin(), text.end())); }

TEST(CryptoFakes, SeededEntropyRepeatsForItsSeedAndOnlyForIt) {
  SeededEntropy first(42), again(42), other(43);
  const Bytes a = drawn(first, 40);
  EXPECT_EQ(a, drawn(again, 40));
  EXPECT_NE(a, drawn(other, 40));
  EXPECT_NE(a, drawn(first, 40));
  EXPECT_TRUE(drawn(first, 0).empty());
}

TEST(CryptoFakes, SeededEntropyMakesTheSameKeysThroughTheAdapters) {
  SeededEntropy one(5), two(5);
  const openssl::EvpSigner signer_one(alg::ml_dsa_65, one), signer_two(alg::ml_dsa_65, two);
  EXPECT_EQ(signer_one.public_key(signer_one.generate()), signer_two.public_key(signer_two.generate()));
  const openssl::EvpKem kem_one(alg::x25519_ml_kem_768, one), kem_two(alg::x25519_ml_kem_768, two);
  EXPECT_EQ(kem_one.generate().public_key, kem_two.generate().public_key);
}

TEST(CryptoFakes, CountingEntropyCountsEachFill) {
  SeededEntropy seeded(1), reference(1);
  CountingEntropy counted(seeded);
  EXPECT_EQ(drawn(counted, 16), drawn(reference, 16));
  drawn(counted, 8);
  EXPECT_EQ(counted.calls(), 2u);
}

TEST(CryptoFakes, CountingHashAnswersAsItsHash) {
  const openssl::EvpHash sha384(alg::sha384);
  CountingHash counted(sha384);
  const Bytes data{1, 2, 3};
  EXPECT_EQ(counted.id(), alg::sha384);
  EXPECT_EQ(counted.size(), 48u);
  EXPECT_EQ(counted.digest(data), sha384.digest(data));
  auto state = counted.begin();
  state->update(data);
  EXPECT_EQ(state->finish(), sha384.digest(data));
  EXPECT_EQ(counted.calls(), 2u);
}

TEST(CryptoFakes, CountingMacAnswersAsItsMac) {
  const openssl::EvpHmac hmac(alg::sha384);
  CountingMac counted(hmac);
  const Bytes key(48, 0x0b), data{'h', 'i'};
  EXPECT_EQ(counted.id(), hmac.id());
  EXPECT_EQ(counted.size(), hmac.size());
  const Bytes tag = counted.compute(key, data);
  EXPECT_EQ(tag, hmac.compute(key, data));
  EXPECT_TRUE(counted.verify(key, data, tag));
  EXPECT_EQ(counted.calls(), 2u);
}

TEST(CryptoFakes, CountingKdfAnswersAsItsKdf) {
  const openssl::EvpHkdf hkdf(alg::sha384);
  CountingKdf counted(hkdf);
  const Bytes ikm(32, 7), salt{1}, info{2};
  EXPECT_EQ(counted.id(), hkdf.id());
  EXPECT_EQ(counted.derive(ikm, salt, info, 32), hkdf.derive(ikm, salt, info, 32));
  EXPECT_EQ(counted.calls(), 1u);
}

TEST(CryptoFakes, CountingAeadAnswersAsItsAead) {
  const openssl::EvpAead aes(alg::aes_256_gcm);
  CountingAead counted(aes);
  const Bytes key(32, 1), nonce(12, 2), plain{'p'}, aad{'a'};
  EXPECT_EQ(counted.id(), aes.id());
  EXPECT_EQ(counted.key_size(), 32u);
  EXPECT_EQ(counted.nonce_size(), 12u);
  EXPECT_EQ(counted.tag_size(), 16u);
  const Bytes sealed = counted.seal(key, nonce, plain, aad);
  EXPECT_EQ(sealed, aes.seal(key, nonce, plain, aad));
  ASSERT_TRUE(counted.open(key, nonce, sealed, aad).has_value());
  Bytes out(1), tag(16);
  counted.seal_into(key, nonce, plain, out, aad, tag);
  Bytes back(1);
  EXPECT_TRUE(counted.open_into(key, nonce, tag, out, back, aad));
  EXPECT_EQ(back, plain);
  EXPECT_EQ(counted.calls(), 4u);
}

TEST(CryptoFakes, CountingKemAnswersAsItsKem) {
  SeededEntropy entropy(9);
  const openssl::EvpKem kem(alg::ml_kem_768, entropy);
  CountingKem counted(kem);
  EXPECT_EQ(counted.id(), alg::ml_kem_768);
  EXPECT_EQ(counted.seed_size(), kem.seed_size());
  const KemKeyPair pair = counted.generate();
  const KemKeyPair same = counted.derive(pair.private_key);
  EXPECT_EQ(same.public_key, pair.public_key);
  const auto sent = counted.encapsulate(pair.public_key);
  ASSERT_TRUE(sent.has_value());
  const auto received = counted.decapsulate(pair.private_key, sent->ciphertext);
  ASSERT_TRUE(received.has_value());
  EXPECT_EQ(*received, sent->shared);
  EXPECT_EQ(counted.calls(), 4u);
}

TEST(CryptoFakes, CountingSignerAndVerifierAnswerAsTheirs) {
  SeededEntropy entropy(3);
  const openssl::EvpSigner signer(alg::ed25519, entropy);
  const openssl::EvpVerifier verifier(alg::ed25519);
  CountingSigner signing(signer);
  CountingVerifier verifying(verifier);
  EXPECT_EQ(signing.id(), alg::ed25519);
  EXPECT_EQ(signing.seed_size(), 32u);
  EXPECT_EQ(verifying.id(), alg::ed25519);
  const Secret key = signing.generate();
  EXPECT_EQ(signing.public_key(signing.derive(Secret(Bytes(32, 4)))), signer.public_key(signer.derive(Secret(Bytes(32, 4)))));
  const Bytes message{'m'};
  const Bytes signature = signing.sign(key, message);
  EXPECT_TRUE(verifying.verify(signing.public_key(key), message, signature));
  EXPECT_EQ(signing.calls(), 5u);
  EXPECT_EQ(verifying.calls(), 1u);
}

TEST(CryptoFakes, CountingPasswordHashAnswersAsItsHash) {
  SeededEntropy entropy(11);
  const openssl::Argon2id argon(entropy);
  CountingPasswordHash counted(argon);
  const PasswordCost cheap{1024, 1, 1};
  EXPECT_EQ(counted.id(), alg::argon2id);
  const std::string stored = counted.hash(secret_of("password"), cheap);
  EXPECT_TRUE(counted.verify(secret_of("password"), stored));
  const std::array<uint8_t, 16> salt{};
  EXPECT_EQ(counted.derive(secret_of("password"), salt, cheap, 32), argon.derive(secret_of("password"), salt, cheap, 32));
  EXPECT_EQ(counted.calls(), 3u);
}

}  // namespace
}  // namespace dannan::crypto
