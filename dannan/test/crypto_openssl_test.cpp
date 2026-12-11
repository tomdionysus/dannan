//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The OpenSSL adapters of the crypto ports, against the standards' published vectors
// (TODO/2026-12-06-crypto-ports.md, step 1).

#include <gtest/gtest.h>

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/encoding/base.h"

namespace dannan::crypto {
namespace {

namespace alg = algorithm;
using openssl::EvpAead;
using openssl::EvpHash;
using openssl::EvpHkdf;
using openssl::EvpHmac;
using openssl::SystemEntropy;

Bytes from_hex(std::string_view text) {
  auto bytes = encoding::unhex(text);
  if (!bytes) throw std::invalid_argument("bad hex in a test vector");
  return *bytes;
}

std::span<const uint8_t> text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

std::string hex_of(std::span<const uint8_t> bytes) { return encoding::hex(bytes); }

TEST(CryptoOpenssl, EntropyFillsWhatItIsGiven) {
  SystemEntropy entropy;
  std::array<uint8_t, 64> a{};
  std::array<uint8_t, 64> b{};
  entropy.fill(a);
  entropy.fill(b);
  EXPECT_NE(a, b);
  EXPECT_NE(a, (std::array<uint8_t, 64>{}));
  entropy.fill({});  // nothing asked, nothing done
}

// FIPS 180-4 and FIPS 202 "abc" vectors, one-shot and in pieces.
TEST(CryptoOpenssl, HashMatchesTheStandardsVectors) {
  struct Case {
    AlgorithmId id;
    size_t size;
    std::string_view digest;
  };
  const Case cases[] = {
      {alg::sha256, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
      {alg::sha384, 48, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"},
      {alg::sha512, 64, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"},
      {alg::sha3_256, 32, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"},
  };
  for (const auto& c : cases) {
    EvpHash hash(c.id);
    EXPECT_EQ(hash.id(), c.id);
    EXPECT_EQ(hash.size(), c.size);
    EXPECT_EQ(hex_of(hash.digest(text("abc"))), c.digest);
    auto state = hash.begin();
    state->update(text("a"));
    state->update({});
    state->update(text("bc"));
    EXPECT_EQ(hex_of(state->finish()), c.digest);
    EXPECT_THROW(state->update(text("x")), std::logic_error);
    EXPECT_THROW(state->finish(), std::logic_error);
  }
  EXPECT_EQ(EvpHash(alg::sha512).digest({}).size(), 64u);
  EXPECT_EQ(EvpHash(alg::sha3_512).size(), 64u);
  EXPECT_EQ(EvpHash(alg::blake2b_512).size(), 64u);
}

TEST(CryptoOpenssl, AnAlgorithmAnAdapterDoesNotOfferIsRefusedAtConstruction) {
  EXPECT_THROW(EvpHash{alg::aes_256_gcm}, std::invalid_argument);
  EXPECT_THROW(EvpHmac{alg::ml_dsa_65}, std::invalid_argument);
  EXPECT_THROW(EvpHkdf{alg::x25519}, std::invalid_argument);
  EXPECT_THROW(EvpAead{alg::sha256}, std::invalid_argument);
}

// RFC 4231, test case 2.
TEST(CryptoOpenssl, HmacMatchesRfc4231) {
  const auto key = text("Jefe");
  const auto data = text("what do ya want for nothing?");
  struct Case {
    AlgorithmId hash;
    std::string_view tag;
  };
  const Case cases[] = {
      {alg::sha256, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
      {alg::sha384, "af45d2e376484031617f78d2b58a6b1b9c7ef464f5a01b47e42ec3736322445e8e2240ca5e69e2c78b3239ecfab21649"},
      {alg::sha512, "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea2505549758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737"},
  };
  for (const auto& c : cases) {
    EvpHmac mac(c.hash);
    EXPECT_EQ(mac.id(), static_cast<AlgorithmId>(c.hash + alg::hmac_offset));
    EXPECT_EQ(mac.size(), c.tag.size() / 2);
    const auto tag = mac.compute(key, data);
    EXPECT_EQ(hex_of(tag), c.tag);
    EXPECT_TRUE(mac.verify(key, data, tag));
    auto wrong = tag;
    wrong.back() ^= 1;
    EXPECT_FALSE(mac.verify(key, data, wrong));
    EXPECT_FALSE(mac.verify(key, data, std::span(tag).first(tag.size() - 1)));
    EXPECT_FALSE(mac.verify(text("Jeff"), data, tag));
  }
}

// RFC 5869, test cases 1 (salt and info) and 3 (neither).
TEST(CryptoOpenssl, HkdfMatchesRfc5869) {
  EvpHkdf kdf(alg::sha256);
  EXPECT_EQ(kdf.id(), static_cast<AlgorithmId>(alg::sha256 + alg::hkdf_offset));
  const auto ikm = from_hex("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b");
  const auto one = kdf.derive(ikm, from_hex("000102030405060708090a0b0c"), from_hex("f0f1f2f3f4f5f6f7f8f9"), 42);
  EXPECT_EQ(hex_of(one.reveal()), "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
  const auto three = kdf.derive(ikm, {}, {}, 42);
  EXPECT_EQ(hex_of(three.reveal()), "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
  // Over SHA-384 a label gives its own key, and the same inputs the same key.
  EvpHkdf kdf384(alg::sha384);
  EXPECT_TRUE(kdf384.derive(ikm, {}, text("a"), 32) == kdf384.derive(ikm, {}, text("a"), 32));
  EXPECT_FALSE(kdf384.derive(ikm, {}, text("a"), 32) == kdf384.derive(ikm, {}, text("b"), 32));
  EXPECT_FALSE(kdf384.derive(ikm, {}, text("a"), 32) == kdf.derive(ikm, {}, text("a"), 32));
  EXPECT_THROW(kdf.derive(ikm, {}, {}, 0), std::invalid_argument);
  EXPECT_THROW(kdf.derive(ikm, {}, {}, 255 * 32 + 1), std::invalid_argument);
}

// The GCM specification's test cases 13 and 14 (AES-256, zero key and nonce).
TEST(CryptoOpenssl, AesGcmMatchesTheSpecification) {
  EvpAead aead(alg::aes_256_gcm);
  EXPECT_EQ(aead.id(), alg::aes_256_gcm);
  const Bytes key(32, 0);
  const Bytes nonce(12, 0);
  EXPECT_EQ(hex_of(aead.seal(key, nonce, {}, {})), "530f8afbc74536b9a963b4f1c4cb738b");
  const auto sealed = aead.seal(key, nonce, Bytes(16, 0), {});
  EXPECT_EQ(hex_of(sealed), "cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919");
  const auto opened = aead.open(key, nonce, sealed, {});
  ASSERT_TRUE(opened);
  EXPECT_EQ(hex_of(opened->reveal()), std::string(32, '0'));
}

// RFC 8439, section 2.8.2. The tag covers the whole ciphertext, so the tag and the first block
// prove the rest.
TEST(CryptoOpenssl, ChaCha20Poly1305MatchesRfc8439) {
  EvpAead aead(alg::chacha20_poly1305);
  const auto key = from_hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  const auto nonce = from_hex("070000004041424344454647");
  const auto aad = from_hex("50515253c0c1c2c3c4c5c6c7");
  const std::string_view plain = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
  const auto sealed = aead.seal(key, nonce, text(plain), aad);
  ASSERT_EQ(sealed.size(), plain.size() + 16);
  EXPECT_EQ(hex_of(std::span(sealed).first(16)), "d31a8d34648e60db7b86afbc53ef7ec2");
  EXPECT_EQ(hex_of(std::span(sealed).last(16)), "1ae10b594f09e26a7e902ecbd0600691");
  const auto opened = aead.open(key, nonce, sealed, aad);
  ASSERT_TRUE(opened);
  EXPECT_EQ(std::string(opened->reveal().begin(), opened->reveal().end()), plain);
}

TEST(CryptoOpenssl, AnAeadOpensNothingThatDoesNotAuthenticate) {
  for (const auto id : {alg::aes_256_gcm, alg::chacha20_poly1305}) {
    EvpAead aead(id);
    const Bytes key(32, 7);
    const Bytes nonce(12, 9);
    auto sealed = aead.seal(key, nonce, text("payload"), text("aad"));
    EXPECT_FALSE(aead.open(key, nonce, sealed, text("other")));
    EXPECT_FALSE(aead.open(Bytes(32, 8), nonce, sealed, text("aad")));
    EXPECT_FALSE(aead.open(key, nonce, std::span(sealed).first(15), text("aad")));  // shorter than a tag
    EXPECT_FALSE(aead.open(key, Bytes(11, 9), sealed, text("aad")));                // a wrong-size nonce
    EXPECT_FALSE(aead.open(Bytes(31, 7), nonce, sealed, text("aad")));              // a wrong-size key
    sealed[0] ^= 1;
    EXPECT_FALSE(aead.open(key, nonce, sealed, text("aad")));
    EXPECT_THROW(aead.seal(Bytes(31, 7), nonce, text("x"), {}), std::invalid_argument);
    EXPECT_THROW(aead.seal(key, Bytes(13, 0), text("x"), {}), std::invalid_argument);
  }
}

TEST(CryptoOpenssl, AnAeadSealsAndOpensInPlaceAndApart) {
  for (const auto id : {alg::aes_256_gcm, alg::chacha20_poly1305}) {
    EvpAead aead(id);
    const Bytes key(32, 1);
    const Bytes nonce(12, 2);
    const auto plain = text("an extent of some size, sealed where it lies");
    const auto whole = aead.seal(key, nonce, plain, text("ad"));

    Bytes buffer(plain.begin(), plain.end());
    std::array<uint8_t, 16> tag{};
    aead.seal_into(key, nonce, buffer, buffer, text("ad"), tag);
    EXPECT_EQ(Bytes(buffer.begin(), buffer.end()), Bytes(whole.begin(), whole.end() - 16));
    EXPECT_EQ(hex_of(tag), hex_of(std::span(whole).last(16)));
    ASSERT_TRUE(aead.open_into(key, nonce, tag, buffer, buffer, text("ad")));
    EXPECT_EQ(Bytes(buffer.begin(), buffer.end()), Bytes(plain.begin(), plain.end()));

    Bytes out(plain.size());
    aead.seal_into(key, nonce, plain, out, text("ad"), tag);
    Bytes back(plain.size(), 0xAA);
    ASSERT_TRUE(aead.open_into(key, nonce, tag, out, back, text("ad")));
    EXPECT_EQ(back, Bytes(plain.begin(), plain.end()));

    tag[0] ^= 1;
    EXPECT_FALSE(aead.open_into(key, nonce, tag, out, back, text("ad")));
    EXPECT_EQ(back, Bytes(plain.size(), 0));  // zeroed on failure
    EXPECT_FALSE(aead.open_into(key, nonce, std::span(tag).first(15), out, back, text("ad")));
    EXPECT_FALSE(aead.open_into(key, nonce, tag, out, std::span(back).first(3), text("ad")));

    Bytes overlap(plain.size() + 1);
    EXPECT_THROW(aead.seal_into(key, nonce, std::span(overlap).first(plain.size()), std::span(overlap).last(plain.size()), {}, tag), std::invalid_argument);
    EXPECT_THROW(aead.seal_into(key, nonce, plain, std::span(out).first(1), {}, tag), std::invalid_argument);
    EXPECT_THROW(aead.seal_into(key, nonce, plain, out, {}, std::span(tag).first(8)), std::invalid_argument);

    std::array<uint8_t, 16> empty_tag{};
    aead.seal_into(key, nonce, {}, {}, text("only ad"), empty_tag);
    EXPECT_TRUE(aead.open_into(key, nonce, empty_tag, {}, {}, text("only ad")));
  }
}

}  // namespace
}  // namespace dannan::crypto
