//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The crypto ports (TODO/2026-12-06-crypto-ports.md). Every port is thread-safe and holds no state
/// but its configuration; keys are passed in. Its adapters are on OpenSSL 3.5 (dannan/crypto/openssl),
/// never hand-rolled. Outside bytes that do not verify or open are a false or an empty result, never
/// an exception; a port that cannot work at all (the provider failing) throws std::runtime_error.

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "dannan/crypto/algorithm.h"

namespace dannan::crypto {

/// Random bytes from a cryptographic generator.
class Entropy {
 public:
  virtual ~Entropy() = default;
  virtual void fill(std::span<uint8_t> out) = 0;
};

/// One digest being taken over input that comes in pieces.
class HashState {
 public:
  virtual ~HashState() = default;
  virtual void update(std::span<const uint8_t> data) = 0;
  /// The digest, once; after it the state takes nothing more (std::logic_error).
  virtual Bytes finish() = 0;
};

class Hash {
 public:
  virtual ~Hash() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t size() const noexcept = 0;
  virtual Bytes digest(std::span<const uint8_t> data) const = 0;
  virtual std::unique_ptr<HashState> begin() const = 0;
};

class Mac {
 public:
  virtual ~Mac() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t size() const noexcept = 0;
  virtual Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const = 0;
  /// In constant time.
  virtual bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept = 0;
};

class Kdf {
 public:
  virtual ~Kdf() = default;
  virtual AlgorithmId id() const noexcept = 0;
  /// `length` bytes into secure memory. An empty salt is no salt.
  virtual Secret derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const = 0;
};

class Aead {
 public:
  virtual ~Aead() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t key_size() const noexcept = 0;
  virtual size_t nonce_size() const noexcept = 0;
  virtual size_t tag_size() const noexcept = 0;
  /// The ciphertext followed by the tag. A nonce is never used twice with one key.
  virtual Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext, std::span<const uint8_t> aad) const = 0;
  /// The plaintext, in secure memory; nothing when it does not authenticate.
  virtual std::optional<Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const = 0;
  /// In the caller's memory, for large messages (Dagda's extents): `out` is `in`'s size and either
  /// `in` itself or apart from it (a partial overlap is std::invalid_argument); `tag` is tag_size().
  virtual void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                         std::span<const uint8_t> aad, std::span<uint8_t> tag) const = 0;
  /// As seal_into; false when it does not authenticate (or the sizes are wrong), and `out` is then
  /// zeroed.
  virtual bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                         std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept = 0;
};

struct KemKeyPair {
  Bytes public_key;
  Secret private_key;
};

struct Encapsulated {
  Bytes ciphertext;
  Secret shared;
};

/// Key encapsulation. A hybrid's keys, ciphertexts and secrets concatenate its parts as TLS does.
class Kem {
 public:
  virtual ~Kem() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t seed_size() const noexcept = 0;
  virtual KemKeyPair generate() const = 0;
  /// Deterministic from a seed of seed_size() bytes (ML-KEM: d||z; X25519: the private key; the
  /// hybrid: both). std::invalid_argument for another size.
  virtual KemKeyPair derive(const Secret& seed) const = 0;
  /// Nothing for a public key that is not one.
  virtual std::optional<Encapsulated> encapsulate(std::span<const uint8_t> public_key) const = 0;
  /// Nothing for a ciphertext that is not one. (ML-KEM's implicit rejection still answers a
  /// well-formed wrong ciphertext with a secret: a wrong secret fails at the first AEAD open.)
  virtual std::optional<Secret> decapsulate(const Secret& private_key, std::span<const uint8_t> ciphertext) const = 0;
};

/// Makes and uses private keys. A private key is PKCS#8 DER in secure memory; a public key is a
/// SubjectPublicKeyInfo. Signatures are in the algorithm's own form: ECDSA as raw r||s (JOSE and
/// DNSSEC), the rest as their standards define.
class Signer {
 public:
  virtual ~Signer() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t seed_size() const noexcept = 0;
  virtual Secret generate() const = 0;
  /// Deterministic from a seed of seed_size() bytes (Ed25519, ML-DSA: 32). std::invalid_argument
  /// for another size, std::logic_error for an algorithm without a seed form.
  virtual Secret derive(const Secret& seed) const = 0;
  /// std::invalid_argument for a key that is not this algorithm's.
  virtual Bytes public_key(const Secret& private_key) const = 0;
  virtual Bytes sign(const Secret& private_key, std::span<const uint8_t> message) const = 0;
};

class Verifier {
 public:
  virtual ~Verifier() = default;
  virtual AlgorithmId id() const noexcept = 0;
  /// Malformed input, or a key of another algorithm, is false.
  virtual bool verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept = 0;
};

struct PasswordCost {
  uint32_t memory_kib = 65536;
  uint32_t iterations = 3;
  uint32_t lanes = 1;
  bool operator==(const PasswordCost&) const = default;
};

enum class PasswordVerdict : uint8_t {
  matches,
  differs,
  unreadable,   ///< Not a stored form this algorithm reads.
  past_limits,  ///< Its costs are past the verifier's ceiling; nothing was spent on it.
  failed,       ///< The computation failed: no memory, say.
};

/// What a check of a stored password found. True only for a match, so `if (check)` is the sign-in;
/// the rest is for the log, where a record past the ceiling must not pass for a wrong password.
struct PasswordCheck {
  PasswordVerdict verdict = PasswordVerdict::failed;
  PasswordCost stored;  ///< The stored form's costs, once it has been read.
  PasswordCost limits;  ///< The ceiling they were held to.
  explicit operator bool() const noexcept { return verdict == PasswordVerdict::matches; }
  /// Why it was refused, in words; empty for a match. Never holds the password or the hash.
  std::string reason() const;
};

/// Password hashing; the stored form names the algorithm and its cost (the PHC string).
class PasswordHash {
 public:
  virtual ~PasswordHash() = default;
  virtual AlgorithmId id() const noexcept = 0;
  virtual std::string hash(const Secret& password, const PasswordCost& cost) const = 0;
  /// Holds the stored form's costs to this verifier's ceiling before spending anything on them.
  virtual PasswordCheck verify(const Secret& password, std::string_view stored) const noexcept = 0;
  /// A key from a password and salt (key custody's key-encryption key).
  virtual Secret derive(const Secret& password, std::span<const uint8_t> salt, const PasswordCost& cost, size_t length) const = 0;
};

}  // namespace dannan::crypto
