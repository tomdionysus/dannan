//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The crypto ports' real adapters, on OpenSSL 3.5 (TODO/2026-12-06-crypto-ports.md). Only a
/// program's root names these; everything else holds the port. Each is stateless past the
/// algorithm it was built for, so one instance serves every thread. A constructor given an
/// algorithm it does not offer throws std::invalid_argument, and one whose provider lacks the
/// algorithm throws std::runtime_error, so a build on an older OpenSSL fails at the root.

#include <openssl/types.h>

#include <memory>
#include <string>

#include "dannan/crypto/certificates.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/argon2.h"

namespace dannan::crypto::openssl {

/// Frees a hash fetched once from the provider, shared by every call (OpenSSL's fetched objects
/// are reference counted and safe to use from many threads).
struct DANNAN_API FreeDigest {
  /// Frees it.
  void operator()(EVP_MD* md) const noexcept;
};
/// FreeDigest for a cipher.
struct DANNAN_API FreeCipher {
  /// Frees it.
  void operator()(EVP_CIPHER* cipher) const noexcept;
};
/// A fetched hash.
using Digest = std::unique_ptr<EVP_MD, FreeDigest>;
/// A fetched cipher.
using Cipher = std::unique_ptr<EVP_CIPHER, FreeCipher>;

/// RAND_priv_bytes: OpenSSL's private DRBG, seeded from the system.
class DANNAN_API SystemEntropy final : public Entropy {
 public:
  void fill(std::span<uint8_t> out) override;
};

/// sha256, sha384, sha512, sha3_256, sha3_512, blake2b_512.
class DANNAN_API EvpHash final : public Hash {
 public:
  /// For the hash `id`; sha1 too, for the formats that fix it.
  explicit EvpHash(AlgorithmId id);
  AlgorithmId id() const noexcept override { return _id; }
  size_t size() const noexcept override { return _size; }
  Bytes digest(std::span<const uint8_t> data) const override;
  std::unique_ptr<HashState> begin() const override;

 private:
  AlgorithmId _id;
  Digest _md;
  size_t _size;
};

/// HMAC over one of EvpHash's hashes; its id is the hash's plus algorithm::hmac_offset.
class DANNAN_API EvpHmac final : public Mac {
 public:
  /// HMAC over `hash`.
  explicit EvpHmac(AlgorithmId hash);
  AlgorithmId id() const noexcept override { return _id; }
  size_t size() const noexcept override { return _size; }
  Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const override;
  bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept override;

 private:
  AlgorithmId _id;
  std::string _hash;
  size_t _size;
};

/// HKDF (RFC 5869) over one of EvpHash's hashes; its id is the hash's plus algorithm::hkdf_offset.
class DANNAN_API EvpHkdf final : public Kdf {
 public:
  /// HKDF over `hash`; sha1 is refused.
  explicit EvpHkdf(AlgorithmId hash);
  AlgorithmId id() const noexcept override { return _id; }
  Secret derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const override;

 private:
  AlgorithmId _id;
  std::string _hash;
  size_t _size;
};

/// aes_256_gcm or chacha20_poly1305: 32-byte keys, 12-byte nonces, 16-byte tags.
class DANNAN_API EvpAead final : public Aead {
 public:
  /// For the cipher `id`.
  explicit EvpAead(AlgorithmId id);
  AlgorithmId id() const noexcept override { return _id; }
  size_t key_size() const noexcept override { return 32; }
  size_t nonce_size() const noexcept override { return 12; }
  size_t tag_size() const noexcept override { return 16; }
  Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext, std::span<const uint8_t> aad) const override;
  std::optional<Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                             std::span<const uint8_t> aad) const override;
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override;
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override;

 private:
  AlgorithmId _id;
  Cipher _cipher;
};

/// x25519, ml_kem_768 or x25519_ml_kem_768 (TLS's X25519MLKEM768: ML-KEM's part first). Public keys,
/// ciphertexts and secrets are the raw forms TLS carries; a private key is the seed (derive()'s
/// input), from which the key is rebuilt on each use. Every random input (a generated seed, ML-KEM's
/// encapsulation randomness, X25519's ephemeral key) is drawn from `entropy`. X25519 is TLS's raw
/// Diffie-Hellman, not RFC 9180's DHKEM. The hybrid joins OpenSSL's two parts in TLS's order, since
/// OpenSSL's own X25519MLKEM768 key takes no seed; the tests hold it to OpenSSL's.
class DANNAN_API EvpKem final : public Kem {
 public:
  /// For the algorithm `id`. `entropy` outlives this.
  EvpKem(AlgorithmId id, Entropy& entropy);
  AlgorithmId id() const noexcept override { return _id; }
  size_t seed_size() const noexcept override;
  KemKeyPair generate() const override;
  KemKeyPair derive(const Secret& seed) const override;
  std::optional<Encapsulated> encapsulate(std::span<const uint8_t> public_key) const override;
  std::optional<Secret> decapsulate(const Secret& private_key, std::span<const uint8_t> ciphertext) const override;

 private:
  AlgorithmId _id;
  Entropy& _entropy;
};

/// ml_dsa_44/65/87, slh_dsa_sha2_128s/256s, ed25519, ed448, es256, es384. RSA is never offered.
/// generate() draws a seed from `entropy` and derives from it; ECDSA, which has no seed form, takes
/// the provider's generator. Signing is pure, with an empty context, and hedged where the
/// algorithm offers it.
class DANNAN_API EvpSigner final : public Signer {
 public:
  /// For the algorithm `id`. `entropy` outlives this.
  EvpSigner(AlgorithmId id, Entropy& entropy);
  AlgorithmId id() const noexcept override { return _id; }
  size_t seed_size() const noexcept override;
  Secret generate() const override;
  Secret derive(const Secret& seed) const override;
  Bytes public_key(const Secret& private_key) const override;
  Bytes sign(const Secret& private_key, std::span<const uint8_t> message) const override;

 private:
  AlgorithmId _id;
  Entropy& _entropy;
};

/// Every EvpSigner algorithm, plus rs256 and rs512 for the external systems that force them
/// (WebAuthn's RS256 credentials, DKIM and ARC rsa-sha256, DNSSEC algorithm 10): verifying a third party's signature only.
class DANNAN_API EvpVerifier final : public Verifier {
 public:
  /// For the algorithm `id`.
  explicit EvpVerifier(AlgorithmId id);
  AlgorithmId id() const noexcept override { return _id; }
  bool verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept override;

 private:
  AlgorithmId _id;
};

/// X.509 on OpenSSL, signed through the Signer port and checked through the Verifier port
/// (TODO/2026-12-06-crypto-ports.md, "How the OpenSSL adapter signs through the port"): OpenSSL
/// builds and parses, X509_sign is never called. Offers every algorithm EvpSigner makes, with
/// ECDSA's r||s written as X.509's DER. Key identifiers are RFC 7093's (the leftmost 160 bits of
/// SHA-256 over the subjectPublicKey), so no SHA-1 is used. A cluster is one algorithm: check_node
/// and verify_revocation take only a CA key, and a node key, of the verifier's. Revocations are
/// signed under "dannan/revocation/2", so the kept code's v1 ones never pass here.
class DANNAN_API X509Certificates final : public Certificates {
 public:
  identity::Certificate make_ca(const Signer& signer, const Secret& ca_key, const std::string& name, const Validity& validity) const override;
  identity::Certificate issue_node(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, const identity::NodeId& node,
                                   std::span<const uint8_t> node_public_key, uint64_t serial, const Validity& validity) const override;
  identity::Certificate self_signed(const Signer& signer, const Secret& key, const std::string& subject, const std::vector<AltName>& names, uint64_t serial,
                                    const Validity& validity) const override;
  identity::Certificate issue_listener(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, std::span<const uint8_t> public_key,
                                       const std::string& subject, const std::vector<AltName>& names, uint64_t serial, const Validity& validity) const override;
  identity::Revocation revoke(const Signer& signer, const Secret& ca_key, const identity::NodeId& node, uint64_t serial, uint64_t now_unix_ms,
                              std::string reason) const override;
  std::string check_node(const Verifier& verifier, const identity::Certificate& node, const identity::Certificate& ca, uint64_t now_unix_ms) const override;
  bool verify_revocation(const Verifier& verifier, const identity::Revocation& revocation, const identity::Certificate& ca) const noexcept override;
};

/// Argon2id (RFC 9106) through OpenSSL's KDF (identity::argon2id), stored as a PHC string
/// (identity::to_phc): a 16-byte salt from `entropy`, a 32-byte hash. verify() holds a stored
/// string's costs to `limits` before spending anything.
class DANNAN_API Argon2id final : public PasswordHash {
 public:
  /// `entropy` outlives this.
  explicit Argon2id(Entropy& entropy, identity::Argon2Limits limits = {}) : _entropy(entropy), _limits(limits) {}
  AlgorithmId id() const noexcept override { return algorithm::argon2id; }
  std::string hash(const Secret& password, const PasswordCost& cost) const override;
  PasswordCheck verify(const Secret& password, std::string_view stored) const noexcept override;
  Secret derive(const Secret& password, std::span<const uint8_t> salt, const PasswordCost& cost, size_t length) const override;

 private:
  Entropy& _entropy;
  identity::Argon2Limits _limits;
};

}  // namespace dannan::crypto::openssl
