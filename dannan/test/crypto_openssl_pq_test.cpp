//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The OpenSSL adapters for key encapsulation, signatures and password hashing, against NIST's
// ACVP cases for FIPS 203, 204 and 205 (test/fixtures/nist_acvp.h), RFC 7748 and RFC 8032, the
// Argon2 reference implementation, and OpenSSL's own X25519MLKEM768
// (TODO/2026-12-06-crypto-ports.md, step 1).

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/x509.h>

#include <deque>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/encoding/base.h"
#include "dannan/test/fixtures/nist_acvp.h"

namespace dannan::crypto {
namespace {

namespace alg = algorithm;
using openssl::Argon2id;
using openssl::EvpKem;
using openssl::EvpSigner;
using openssl::EvpVerifier;
using openssl::SystemEntropy;

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

Bytes from_hex(std::string_view text) {
  auto bytes = encoding::unhex(text);
  if (!bytes) throw std::invalid_argument("bad hex in a test vector");
  return *bytes;
}

Bytes joined(std::string_view a, std::string_view b) {
  auto out = from_hex(a);
  const auto tail = from_hex(b);
  out.insert(out.end(), tail.begin(), tail.end());
  return out;
}

std::span<const uint8_t> text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

Bytes revealed(const Secret& secret) { return {secret.reveal().begin(), secret.reveal().end()}; }

// Entropy that hands out the bytes it was given, in order, each draw exactly one of them: a test's
// way to replay a vector's randomness through the port.
class ScriptedEntropy final : public Entropy {
 public:
  void then(Bytes bytes) { _draws.push_back(std::move(bytes)); }
  void fill(std::span<uint8_t> out) override {
    if (_draws.empty() || _draws.front().size() != out.size()) throw std::logic_error("the script has no draw of that size next");
    std::copy(_draws.front().begin(), _draws.front().end(), out.begin());
    _draws.pop_front();
  }
  bool spent() const { return _draws.empty(); }

 private:
  std::deque<Bytes> _draws;
};

AlgorithmId signature_id(std::string_view set) {
  if (set == "ML-DSA-44") return alg::ml_dsa_44;
  if (set == "ML-DSA-65") return alg::ml_dsa_65;
  if (set == "ML-DSA-87") return alg::ml_dsa_87;
  if (set == "SLH-DSA-SHA2-128s") return alg::slh_dsa_sha2_128s;
  if (set == "SLH-DSA-SHA2-256s") return alg::slh_dsa_sha2_256s;
  throw std::invalid_argument("not a parameter set the adapters offer");
}

// A raw public key as the SubjectPublicKeyInfo the ports carry, made by OpenSSL.
Bytes spki(const char* type, std::span<const uint8_t> raw) {
  Key key(EVP_PKEY_new_raw_public_key_ex(nullptr, type, nullptr, raw.data(), raw.size()), EVP_PKEY_free);
  if (!key) throw std::runtime_error("OpenSSL refused a vector's public key");
  Bytes out(static_cast<size_t>(i2d_PUBKEY(key.get(), nullptr)));
  unsigned char* cursor = out.data();
  i2d_PUBKEY(key.get(), &cursor);
  return out;
}

bool ends_with(std::span<const uint8_t> whole, std::span<const uint8_t> tail) {
  return whole.size() >= tail.size() && std::equal(tail.begin(), tail.end(), whole.end() - static_cast<std::ptrdiff_t>(tail.size()));
}

TEST(CryptoOpenssl, KemMlKem768KeysMatchFips203) {
  SystemEntropy entropy;
  const EvpKem kem(alg::ml_kem_768, entropy);
  EXPECT_EQ(kem.seed_size(), 64u);
  for (const auto& c : test::nist::ml_kem_768_keygen) {
    SCOPED_TRACE("tcId " + std::to_string(c.tc));
    const auto pair = kem.derive(Secret(joined(c.d, c.z)));
    EXPECT_EQ(pair.public_key, from_hex(c.ek));
    EXPECT_EQ(revealed(pair.private_key), joined(c.d, c.z));  // the private key is the seed
  }
}

TEST(CryptoOpenssl, KemMlKem768EncapsulationMatchesFips203) {
  for (const auto& c : test::nist::ml_kem_768_encap) {
    SCOPED_TRACE("tcId " + std::to_string(c.tc));
    ScriptedEntropy entropy;
    entropy.then(from_hex(c.m));
    const EvpKem kem(alg::ml_kem_768, entropy);
    const auto out = kem.encapsulate(from_hex(c.ek));
    ASSERT_TRUE(out);
    EXPECT_EQ(out->ciphertext, from_hex(c.c));
    EXPECT_EQ(revealed(out->shared), from_hex(c.k));
    EXPECT_TRUE(entropy.spent());
  }
}

// RFC 7748, section 6.1: Alice's key is the private key; Bob's is the ephemeral one.
TEST(CryptoOpenssl, KemX25519MatchesRfc7748) {
  const auto alice = from_hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const auto alice_public = from_hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
  const auto bob = from_hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  const auto bob_public = from_hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
  const auto shared = from_hex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
  ScriptedEntropy entropy;
  entropy.then(bob);
  const EvpKem kem(alg::x25519, entropy);
  EXPECT_EQ(kem.derive(Secret(alice)).public_key, alice_public);
  const auto out = kem.encapsulate(alice_public);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->ciphertext, bob_public);
  EXPECT_EQ(revealed(out->shared), shared);
  const auto back = kem.decapsulate(Secret(alice), bob_public);
  ASSERT_TRUE(back);
  EXPECT_EQ(revealed(*back), shared);
}

TEST(CryptoOpenssl, KemRoundTripsEachAlgorithm) {
  struct Case {
    AlgorithmId id;
    size_t seed, public_key, ciphertext, shared;
  };
  const Case cases[] = {{alg::x25519, 32, 32, 32, 32}, {alg::ml_kem_768, 64, 1184, 1088, 32}, {alg::x25519_ml_kem_768, 96, 1216, 1120, 64}};
  SystemEntropy entropy;
  for (const auto& c : cases) {
    SCOPED_TRACE("algorithm " + std::to_string(c.id));
    const EvpKem kem(c.id, entropy);
    EXPECT_EQ(kem.id(), c.id);
    EXPECT_EQ(kem.seed_size(), c.seed);
    const auto pair = kem.generate();
    EXPECT_EQ(pair.public_key.size(), c.public_key);
    EXPECT_EQ(pair.private_key.size(), c.seed);
    EXPECT_EQ(kem.derive(pair.private_key).public_key, pair.public_key);  // deterministic from the seed
    const auto sent = kem.encapsulate(pair.public_key);
    ASSERT_TRUE(sent);
    EXPECT_EQ(sent->ciphertext.size(), c.ciphertext);
    EXPECT_EQ(sent->shared.size(), c.shared);
    const auto got = kem.decapsulate(pair.private_key, sent->ciphertext);
    ASSERT_TRUE(got);
    EXPECT_EQ(*got, sent->shared);
  }
}

// The hybrid, joined from its parts, is TLS's X25519MLKEM768 exactly: OpenSSL's own implementation
// of the group encapsulates to this adapter's key and decapsulates this adapter's ciphertext.
TEST(CryptoOpenssl, KemHybridAgreesWithOpensslsX25519MlKem768) {
  SystemEntropy entropy;
  const EvpKem kem(alg::x25519_ml_kem_768, entropy);

  const auto mine = kem.generate();
  Key theirs_view(EVP_PKEY_new_raw_public_key_ex(nullptr, "X25519MLKEM768", nullptr, mine.public_key.data(), mine.public_key.size()), EVP_PKEY_free);
  ASSERT_TRUE(theirs_view);
  KeyContext encapsulate(EVP_PKEY_CTX_new_from_pkey(nullptr, theirs_view.get(), nullptr), EVP_PKEY_CTX_free);
  ASSERT_EQ(EVP_PKEY_encapsulate_init(encapsulate.get(), nullptr), 1);
  size_t ciphertext_size = 0;
  size_t shared_size = 0;
  ASSERT_EQ(EVP_PKEY_encapsulate(encapsulate.get(), nullptr, &ciphertext_size, nullptr, &shared_size), 1);
  Bytes ciphertext(ciphertext_size);
  Bytes shared(shared_size);
  ASSERT_EQ(EVP_PKEY_encapsulate(encapsulate.get(), ciphertext.data(), &ciphertext_size, shared.data(), &shared_size), 1);
  const auto got = kem.decapsulate(mine.private_key, ciphertext);
  ASSERT_TRUE(got);
  EXPECT_EQ(revealed(*got), shared);

  Key theirs(EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519MLKEM768"), EVP_PKEY_free);
  ASSERT_TRUE(theirs);
  size_t public_size = 0;
  ASSERT_EQ(EVP_PKEY_get_raw_public_key(theirs.get(), nullptr, &public_size), 1);
  Bytes public_key(public_size);
  ASSERT_EQ(EVP_PKEY_get_raw_public_key(theirs.get(), public_key.data(), &public_size), 1);
  const auto sent = kem.encapsulate(public_key);
  ASSERT_TRUE(sent);
  KeyContext decapsulate(EVP_PKEY_CTX_new_from_pkey(nullptr, theirs.get(), nullptr), EVP_PKEY_CTX_free);
  ASSERT_EQ(EVP_PKEY_decapsulate_init(decapsulate.get(), nullptr), 1);
  Bytes opened(64);
  size_t opened_size = opened.size();
  ASSERT_EQ(EVP_PKEY_decapsulate(decapsulate.get(), opened.data(), &opened_size, sent->ciphertext.data(), sent->ciphertext.size()), 1);
  opened.resize(opened_size);
  EXPECT_EQ(opened, revealed(sent->shared));
}

TEST(CryptoOpenssl, KemRefusesWhatIsNotAKeyOrACiphertext) {
  SystemEntropy entropy;
  EXPECT_THROW(EvpKem(alg::ml_dsa_65, entropy), std::invalid_argument);
  for (const auto id : {alg::x25519, alg::ml_kem_768, alg::x25519_ml_kem_768}) {
    SCOPED_TRACE("algorithm " + std::to_string(id));
    const EvpKem kem(id, entropy);
    const auto pair = kem.generate();
    EXPECT_THROW(kem.derive(Secret(Bytes(kem.seed_size() + 1, 7))), std::invalid_argument);
    EXPECT_THROW((void)kem.decapsulate(Secret(Bytes(3, 7)), Bytes(10)), std::invalid_argument);
    EXPECT_FALSE(kem.encapsulate(Bytes(pair.public_key.size() - 1, 7)));
    EXPECT_FALSE(kem.encapsulate({}));
    const auto sent = kem.encapsulate(pair.public_key);
    ASSERT_TRUE(sent);
    EXPECT_FALSE(kem.decapsulate(pair.private_key, std::span<const uint8_t>(sent->ciphertext).first(sent->ciphertext.size() - 1)));
    EXPECT_FALSE(kem.decapsulate(pair.private_key, {}));
  }
  // An ML-KEM key whose coefficients are out of range fails FIPS 203's check.
  const EvpKem ml_kem(alg::ml_kem_768, entropy);
  EXPECT_FALSE(ml_kem.encapsulate(Bytes(1184, 0xFF)));
  // An X25519 point of small order gives the all-zero secret, and is refused.
  const EvpKem x25519(alg::x25519, entropy);
  EXPECT_FALSE(x25519.encapsulate(Bytes(32, 0)));
  EXPECT_FALSE(x25519.decapsulate(x25519.generate().private_key, Bytes(32, 0)));
  // ML-KEM's implicit rejection: a changed ciphertext still opens, to another secret.
  const auto pair = ml_kem.generate();
  auto sent = ml_kem.encapsulate(pair.public_key);
  ASSERT_TRUE(sent);
  sent->ciphertext[0] ^= 1;
  const auto wrong = ml_kem.decapsulate(pair.private_key, sent->ciphertext);
  ASSERT_TRUE(wrong);
  EXPECT_FALSE(*wrong == sent->shared);
}

TEST(CryptoOpenssl, SignerKeysMatchFips204And205) {
  SystemEntropy entropy;
  for (const auto& c : test::nist::signer_keygen) {
    SCOPED_TRACE(std::string(c.set) + " tcId " + std::to_string(c.tc));
    const EvpSigner signer(signature_id(c.set), entropy);
    const auto seed = from_hex(c.seed);
    EXPECT_EQ(signer.seed_size(), seed.size());
    const auto key = signer.derive(Secret(seed));
    const auto public_key = signer.public_key(key);
    // A SubjectPublicKeyInfo for these algorithms ends with the raw key.
    EXPECT_TRUE(ends_with(public_key, from_hex(c.pk)));
    EXPECT_EQ(public_key, spki(std::string(c.set).c_str(), from_hex(c.pk)));
    EXPECT_EQ(signer.public_key(signer.derive(Secret(seed))), public_key);
  }
}

TEST(CryptoOpenssl, VerifierMatchesFips204And205) {
  for (const auto& c : test::nist::signatures) {
    SCOPED_TRACE(std::string(c.set) + " tcId " + std::to_string(c.tc) + ": " + std::string(c.reason));
    const EvpVerifier verifier(signature_id(c.set));
    const auto public_key = spki(std::string(c.set).c_str(), from_hex(c.pk));
    const auto message = from_hex(c.message);
    auto signature = from_hex(c.signature);
    EXPECT_EQ(verifier.verify(public_key, message, signature), c.valid);
    if (c.valid) {
      signature[signature.size() / 2] ^= 1;
      EXPECT_FALSE(verifier.verify(public_key, message, signature));
    }
  }
}

// RFC 8032, section 7.1, test 1: Ed25519 is deterministic, so the signature itself is checked.
TEST(CryptoOpenssl, SignerEd25519MatchesRfc8032) {
  SystemEntropy entropy;
  const EvpSigner signer(alg::ed25519, entropy);
  const auto key = signer.derive(Secret(from_hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")));
  const auto public_key = signer.public_key(key);
  EXPECT_TRUE(ends_with(public_key, from_hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")));
  const auto signature = signer.sign(key, {});
  EXPECT_EQ(signature,
            from_hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"));
  EXPECT_TRUE(EvpVerifier(alg::ed25519).verify(public_key, {}, signature));
}

TEST(CryptoOpenssl, SignerRoundTripsEachAlgorithm) {
  struct Case {
    AlgorithmId id;
    size_t seed;
  };
  const Case cases[] = {
      {alg::ml_dsa_44, 32}, {alg::ml_dsa_65, 32}, {alg::ml_dsa_87, 32}, {alg::slh_dsa_sha2_128s, 48}, {alg::slh_dsa_sha2_256s, 96}, {alg::ed25519, 32},
      {alg::ed448, 57},     {alg::es256, 0},      {alg::es384, 0}};
  SystemEntropy entropy;
  const auto message = text("the substrate signs");
  for (const auto& c : cases) {
    SCOPED_TRACE("algorithm " + std::to_string(c.id));
    const EvpSigner signer(c.id, entropy);
    const EvpVerifier verifier(c.id);
    EXPECT_EQ(signer.id(), c.id);
    EXPECT_EQ(verifier.id(), c.id);
    EXPECT_EQ(signer.seed_size(), c.seed);
    const auto key = signer.generate();
    const auto public_key = signer.public_key(key);
    const auto signature = signer.sign(key, message);
    EXPECT_TRUE(verifier.verify(public_key, message, signature));
    EXPECT_FALSE(verifier.verify(public_key, text("the substrate signed"), signature));
    EXPECT_TRUE(verifier.verify(public_key, {}, signer.sign(key, {})));
    if (c.id == alg::es256) {
      EXPECT_EQ(signature.size(), 64u);  // raw r || s
    }
    if (c.id == alg::es384) {
      EXPECT_EQ(signature.size(), 96u);
    }
    if (c.seed == 0) {
      EXPECT_THROW(signer.derive(Secret(Bytes(32, 1))), std::logic_error);
    } else {
      EXPECT_THROW(signer.derive(Secret(Bytes(c.seed + 1, 1))), std::invalid_argument);
    }
  }
}

TEST(CryptoOpenssl, SignerAndVerifierRefuseAnotherAlgorithmsKey) {
  SystemEntropy entropy;
  const EvpSigner ml_dsa(alg::ml_dsa_65, entropy);
  const EvpSigner ed25519(alg::ed25519, entropy);
  const EvpSigner es256(alg::es256, entropy);
  const EvpSigner es384(alg::es384, entropy);
  const auto ml_dsa_key = ml_dsa.generate();
  const auto es256_key = es256.generate();
  EXPECT_THROW(ed25519.public_key(ml_dsa_key), std::invalid_argument);
  EXPECT_THROW(ed25519.sign(ml_dsa_key, text("x")), std::invalid_argument);
  EXPECT_THROW(es384.sign(es256_key, text("x")), std::invalid_argument);  // the curve is checked
  EXPECT_THROW(ml_dsa.public_key(Secret(Bytes(40, 3))), std::invalid_argument);
  EXPECT_THROW(ml_dsa.public_key(Secret()), std::invalid_argument);

  const auto signature = ml_dsa.sign(ml_dsa_key, text("x"));
  EXPECT_FALSE(EvpVerifier(alg::ml_dsa_44).verify(ml_dsa.public_key(ml_dsa_key), text("x"), signature));
  EXPECT_FALSE(EvpVerifier(alg::es384).verify(es256.public_key(es256_key), text("x"), es256.sign(es256_key, text("x"))));
  auto trailing = ml_dsa.public_key(ml_dsa_key);
  trailing.push_back(0);
  EXPECT_FALSE(EvpVerifier(alg::ml_dsa_65).verify(trailing, text("x"), signature));
  EXPECT_FALSE(EvpVerifier(alg::ml_dsa_65).verify({}, text("x"), signature));
  EXPECT_FALSE(EvpVerifier(alg::es256).verify(es256.public_key(es256_key), text("x"), Bytes(63, 1)));
}

// RSA is verify only, for the external systems that force it; nothing makes an RSA key.
TEST(CryptoOpenssl, RsaIsVerifiedButNeverMade) {
  SystemEntropy entropy;
  EXPECT_THROW(EvpSigner(alg::rs256, entropy), std::invalid_argument);
  EXPECT_THROW(EvpSigner(alg::rs512, entropy), std::invalid_argument);
  EXPECT_THROW(EvpVerifier(alg::x25519), std::invalid_argument);

  Key key(EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", size_t{2048}), EVP_PKEY_free);
  ASSERT_TRUE(key);
  Bytes public_key(static_cast<size_t>(i2d_PUBKEY(key.get(), nullptr)));
  unsigned char* cursor = public_key.data();
  i2d_PUBKEY(key.get(), &cursor);
  const auto message = text("a third party's signature");
  for (const auto& [id, digest] : {std::pair{alg::rs256, "SHA2-256"}, std::pair{alg::rs512, "SHA2-512"}}) {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    ASSERT_EQ(EVP_DigestSignInit_ex(context.get(), nullptr, digest, nullptr, nullptr, key.get(), nullptr), 1);
    size_t size = 0;
    ASSERT_EQ(EVP_DigestSign(context.get(), nullptr, &size, message.data(), message.size()), 1);
    Bytes signature(size);
    ASSERT_EQ(EVP_DigestSign(context.get(), signature.data(), &size, message.data(), message.size()), 1);
    const EvpVerifier verifier(id);
    EXPECT_TRUE(verifier.verify(public_key, message, signature));
    EXPECT_FALSE(verifier.verify(public_key, text("another"), signature));
    EXPECT_FALSE(EvpVerifier(id == alg::rs256 ? alg::rs512 : alg::rs256).verify(public_key, message, signature));
  }
}

// SHA-1, for the formats that fix it: FIPS 180's "abc", RFC 2202's first HMAC-SHA1 case. No HKDF.
TEST(CryptoOpenssl, Sha1IsAHashAndAnHmacOnly) {
  const openssl::EvpHash hash(alg::sha1);
  EXPECT_EQ(hash.id(), alg::sha1);
  EXPECT_EQ(hash.digest(text("abc")), from_hex("a9993e364706816aba3e25717850c26c9cd0d89d"));
  const openssl::EvpHmac hmac(alg::sha1);
  EXPECT_EQ(hmac.id(), alg::sha1 + alg::hmac_offset);
  const Bytes key(20, 0x0b);
  const auto tag = hmac.compute(key, text("Hi There"));
  EXPECT_EQ(tag, from_hex("b617318655057264e28bc0b6fb378c8ef146be00"));
  EXPECT_TRUE(hmac.verify(key, text("Hi There"), tag));
  EXPECT_THROW(openssl::EvpHkdf(alg::sha1), std::invalid_argument);
}

// The Argon2 reference implementation's test (phc-winner-argon2, test.c): Argon2id version 19,
// t=2, m=2^16 KiB, p=1, "password" under "somesalt".
TEST(CryptoOpenssl, Argon2idMatchesTheReferenceImplementation) {
  SystemEntropy entropy;
  const Argon2id argon2(entropy);
  EXPECT_EQ(argon2.id(), alg::argon2id);
  const auto tag = argon2.derive(Secret(text("password")), text("somesalt"), {65536, 2, 1}, 32);
  EXPECT_EQ(revealed(tag), from_hex("09316115d5cf24ed5a15a31a3ba326e5cf32edc24702987c02b6566f61913cf7"));
}

TEST(CryptoOpenssl, Argon2idStoresAPhcStringAndVerifiesIt) {
  ScriptedEntropy entropy;
  entropy.then(Bytes(16, 0x5A));
  const Argon2id argon2(entropy, identity::Argon2Limits{1024, 4, 2});
  const auto stored = argon2.hash(Secret(text("correct horse")), {256, 2, 1});
  EXPECT_TRUE(entropy.spent());  // the salt came from the port
  EXPECT_EQ(stored.rfind("$argon2id$v=19$m=256,t=2,p=1$WlpaWlpaWlpaWlpaWlpaWg$", 0), 0u) << stored;
  EXPECT_TRUE(argon2.verify(Secret(text("correct horse")), stored));
  EXPECT_FALSE(argon2.verify(Secret(text("correct horsE")), stored));
  EXPECT_FALSE(argon2.verify(Secret(text("correct horse")), "$argon2i$v=19$m=256,t=2,p=1$WlpaWlpaWlpaWlpaWlpaWg$AAAA"));
  EXPECT_FALSE(argon2.verify(Secret(text("correct horse")), "not a phc string"));
  // A string made elsewhere: the tag is OpenSSL's (`openssl kdf ... ARGON2ID`, t=2, m=2^16 KiB,
  // p=1, "password" under "somesaltsomesalt").
  const std::string reference = "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHRzb21lc2FsdA$/DO3gTkjHTS3Fia9YkXB1y76GQrWBcPYFmpyrc7fosI";
  EXPECT_TRUE(Argon2id(entropy).verify(Secret(text("password")), reference));
  EXPECT_FALSE(Argon2id(entropy).verify(Secret(text("passwore")), reference));
  // Costs past the limits are refused before anything is spent.
  EXPECT_FALSE(argon2.verify(Secret(text("password")), reference));
  // A stored password's salt is 16 bytes (identity::password_salt_bytes): the reference test's
  // 8-byte "somesalt" is refused, though its tag is right.
  EXPECT_FALSE(Argon2id(entropy).verify(Secret(text("password")), "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc"));
}

// A refusal says why: a record past the ceiling is the operator's to fix, not a wrong password.
TEST(CryptoOpenssl, Argon2idSaysWhyAStoredStringWasRefused) {
  SystemEntropy entropy;
  const Argon2id argon2(entropy, identity::Argon2Limits{1024, 4, 2});
  const Secret right(text("correct horse"));
  const auto stored = argon2.hash(right, {256, 2, 1});

  const auto matches = argon2.verify(right, stored);
  EXPECT_EQ(matches.verdict, PasswordVerdict::matches);
  EXPECT_EQ(matches.stored, (PasswordCost{256, 2, 1}));
  EXPECT_EQ(matches.reason(), "");
  const auto differs = argon2.verify(Secret(text("wrong")), stored);
  EXPECT_EQ(differs.verdict, PasswordVerdict::differs);
  EXPECT_EQ(differs.reason(), "the password does not match");
  const auto unreadable = argon2.verify(right, "not a phc string");
  EXPECT_EQ(unreadable.verdict, PasswordVerdict::unreadable);
  EXPECT_EQ(unreadable.reason(), "the stored password is not one this algorithm reads");

  const auto costing = [&](const std::string& costs) {
    return argon2.verify(right, "$argon2id$v=19$" + costs + "$WlpaWlpaWlpaWlpaWlpaWg$/DO3gTkjHTS3Fia9YkXB1y76GQrWBcPYFmpyrc7fosI");
  };
  // Costs Argon2id itself cannot run are no stored password, whatever the ceiling.
  EXPECT_EQ(costing("m=256,t=0,p=1").verdict, PasswordVerdict::unreadable);
  // Each cost has its own ceiling, and nothing is spent past it: the first names four terabytes.
  const auto memory = costing("m=4294967295,t=2,p=1");
  EXPECT_EQ(memory.verdict, PasswordVerdict::past_limits);
  EXPECT_EQ(memory.stored, (PasswordCost{4294967295u, 2, 1}));
  EXPECT_EQ(memory.limits, (PasswordCost{1024, 4, 2}));
  EXPECT_EQ(memory.reason(), "the stored password's costs (m=4294967295 KiB, t=2, p=1) are past the limits (m=1024 KiB, t=4, p=2)");
  EXPECT_EQ(costing("m=256,t=5,p=1").verdict, PasswordVerdict::past_limits);
  EXPECT_EQ(costing("m=256,t=2,p=3").verdict, PasswordVerdict::past_limits);
  EXPECT_EQ(costing("m=1024,t=4,p=2").verdict, PasswordVerdict::differs);  // at the ceiling is within it
  EXPECT_EQ(PasswordCheck{}.reason(), "the password could not be checked");
}

// The root chooses the ceiling once, where it makes the suite.
TEST(CryptoOpenssl, TheStandardSuiteHoldsStoredPasswordsToItsRootsCeiling) {
  const Secret password(text("correct horse"));
  const openssl::StandardSuite plain;
  const auto stored = plain.suite().passwords.hash(password, {256, 2, 1});
  EXPECT_TRUE(plain.suite().passwords.verify(password, stored));
  const openssl::StandardSuite tight(alg::ml_dsa_65, identity::Argon2Limits{128, 4, 1});
  EXPECT_EQ(tight.suite().passwords.verify(password, stored).verdict, PasswordVerdict::past_limits);
}

}  // namespace
}  // namespace dannan::crypto
