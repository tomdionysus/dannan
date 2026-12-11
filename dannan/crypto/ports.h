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
#include "dannan/export.h"

namespace dannan::crypto {

/// Random bytes from a cryptographic generator.
class DANNAN_API Entropy {
 public:
  virtual ~Entropy() = default;
  /// Fills all of `out`.
  virtual void fill(std::span<uint8_t> out) = 0;
};

/// One digest being taken over input that comes in pieces.
class DANNAN_API HashState {
 public:
  virtual ~HashState() = default;
  /// Takes the next piece. @throws std::logic_error after finish().
  virtual void update(std::span<const uint8_t> data) = 0;
  /// The digest, once; after it the state takes nothing more (std::logic_error).
  virtual Bytes finish() = 0;
};

/// A hash function.
class DANNAN_API Hash {
 public:
  virtual ~Hash() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// The digest's bytes.
  virtual size_t size() const noexcept = 0;
  /// The digest of `data`, size() bytes.
  virtual Bytes digest(std::span<const uint8_t> data) const = 0;
  /// A digest taken in pieces, by one thread at a time. This Hash outlives it.
  virtual std::unique_ptr<HashState> begin() const = 0;
};

/// A message authentication code.
class DANNAN_API Mac {
 public:
  virtual ~Mac() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// The tag's bytes.
  virtual size_t size() const noexcept = 0;
  /// The tag of `data` under `key`, size() bytes.
  virtual Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const = 0;
  /// Whether `tag` is that of `data` under `key`, in constant time; false for a tag of another size.
  virtual bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept = 0;
};

/// Derives keys from secret material.
class DANNAN_API Kdf {
 public:
  virtual ~Kdf() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// `length` bytes into secure memory, from the secret `ikm`, bound to `info`. An empty salt is no salt.
  /// @throws std::invalid_argument for a length the algorithm cannot give, zero included.
  virtual Secret derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const = 0;
};

/// Authenticated encryption with associated data.
class DANNAN_API Aead {
 public:
  virtual ~Aead() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// A key's bytes.
  virtual size_t key_size() const noexcept = 0;
  /// A nonce's bytes.
  virtual size_t nonce_size() const noexcept = 0;
  /// A tag's bytes.
  virtual size_t tag_size() const noexcept = 0;
  /// The ciphertext followed by the tag, which covers `aad` too. The caller never uses a nonce twice with one key.
  /// @throws std::invalid_argument for a key or nonce of another size.
  virtual Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext, std::span<const uint8_t> aad) const = 0;
  /// The plaintext of what seal() gave, in secure memory; nothing when it does not authenticate, or a size is wrong.
  virtual std::optional<Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const = 0;
  /// In the caller's memory, for large messages (a store's extents): `out` is `in`'s size and either
  /// `in` itself or apart from it (a partial overlap is std::invalid_argument); `tag` is tag_size().
  virtual void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                         std::span<const uint8_t> aad, std::span<uint8_t> tag) const = 0;
  /// Opens what seal_into() gave, `out` as there. False when it does not authenticate, and `out` is then zeroed;
  /// false too for a wrong size or a partial overlap, and `out` is then left as it was.
  virtual bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                         std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept = 0;
};

/// A key encapsulation key pair.
struct DANNAN_API KemKeyPair {
  /// What a peer encapsulates to.
  Bytes public_key;
  /// What decapsulate() takes.
  Secret private_key;
};

/// What encapsulating to a public key gives.
struct DANNAN_API Encapsulated {
  /// For the key's holder, who recovers `shared` from it.
  Bytes ciphertext;
  /// The shared secret.
  Secret shared;
};

/// Key encapsulation. A hybrid's keys, ciphertexts and secrets concatenate its parts as TLS does.
class DANNAN_API Kem {
 public:
  virtual ~Kem() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// The bytes derive() takes.
  virtual size_t seed_size() const noexcept = 0;
  /// A new key pair.
  virtual KemKeyPair generate() const = 0;
  /// Deterministic from a seed of seed_size() bytes (ML-KEM: d||z; X25519: the private key; the
  /// hybrid: both). std::invalid_argument for another size.
  virtual KemKeyPair derive(const Secret& seed) const = 0;
  /// A fresh shared secret for the holder of `public_key`; nothing for a public key that is not one.
  virtual std::optional<Encapsulated> encapsulate(std::span<const uint8_t> public_key) const = 0;
  /// The shared secret in `ciphertext`; nothing for a ciphertext that is not one. (ML-KEM's implicit rejection still answers a
  /// well-formed wrong ciphertext with a secret: a wrong secret fails at the first AEAD open.)
  /// @throws std::invalid_argument for a private key of another size.
  virtual std::optional<Secret> decapsulate(const Secret& private_key, std::span<const uint8_t> ciphertext) const = 0;
};

/// Makes and uses private keys. A private key is PKCS#8 DER in secure memory; a public key is a
/// SubjectPublicKeyInfo. Signatures are in the algorithm's own form: ECDSA as raw r||s (JOSE and
/// DNSSEC), the rest as their standards define.
class DANNAN_API Signer {
 public:
  virtual ~Signer() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// The bytes derive() takes; zero for an algorithm without a seed form.
  virtual size_t seed_size() const noexcept = 0;
  /// A new private key.
  virtual Secret generate() const = 0;
  /// Deterministic from a seed of seed_size() bytes (Ed25519, ML-DSA: 32). std::invalid_argument
  /// for another size, std::logic_error for an algorithm without a seed form.
  virtual Secret derive(const Secret& seed) const = 0;
  /// The public key of `private_key`.
  /// @throws std::invalid_argument for a key that is not this algorithm's.
  virtual Bytes public_key(const Secret& private_key) const = 0;
  /// The signature of `message`. @throws std::invalid_argument for a key that is not this algorithm's.
  virtual Bytes sign(const Secret& private_key, std::span<const uint8_t> message) const = 0;
};

/// Checks signatures a Signer of the same algorithm made, in the same forms.
class DANNAN_API Verifier {
 public:
  virtual ~Verifier() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// Whether `signature` is that of `message` under `public_key`. Malformed input, or a key of another
  /// algorithm, is false.
  virtual bool verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept = 0;
};

/// What hashing a password costs.
struct DANNAN_API PasswordCost {
  /// Memory, in KiB.
  uint32_t memory_kib = 65536;
  /// Passes over it.
  uint32_t iterations = 3;
  /// Lanes the memory is divided into.
  uint32_t lanes = 1;
  /// Equal in every cost.
  bool operator==(const PasswordCost&) const = default;
};

/// What a check of a stored password found.
enum class PasswordVerdict : uint8_t {
  matches,      ///< The password is the stored one.
  differs,      ///< It is not.
  unreadable,   ///< Not a stored form this algorithm reads.
  past_limits,  ///< Its costs are past the verifier's ceiling; nothing was spent on it.
  failed,       ///< The computation failed: no memory, say.
};

/// What a check of a stored password found. True only for a match, so `if (check)` is the sign-in;
/// the rest is for the log, where a record past the ceiling must not pass for a wrong password.
struct DANNAN_API PasswordCheck {
  PasswordVerdict verdict = PasswordVerdict::failed;  ///< What it found.
  PasswordCost stored;                                ///< The stored form's costs, once it has been read.
  PasswordCost limits;                                ///< The ceiling they were held to.
  /// Whether the password matched.
  explicit operator bool() const noexcept { return verdict == PasswordVerdict::matches; }
  /// Why it was refused, in words; empty for a match. Never holds the password or the hash.
  std::string reason() const;
};

/// Password hashing; the stored form names the algorithm and its cost (the PHC string).
class DANNAN_API PasswordHash {
 public:
  virtual ~PasswordHash() = default;
  /// The algorithm.
  virtual AlgorithmId id() const noexcept = 0;
  /// The stored form of `password`, hashed at `cost` under a new salt.
  /// @throws std::invalid_argument for a cost the algorithm does not take.
  virtual std::string hash(const Secret& password, const PasswordCost& cost) const = 0;
  /// Checks `password` against what hash() gave. Holds the stored form's costs to this verifier's ceiling before spending anything on them.
  virtual PasswordCheck verify(const Secret& password, std::string_view stored) const noexcept = 0;
  /// `length` bytes of key from a password and salt (key custody's key-encryption key).
  /// @throws std::invalid_argument for a cost or salt the algorithm does not take.
  virtual Secret derive(const Secret& password, std::span<const uint8_t> salt, const PasswordCost& cost, size_t length) const = 0;
};

}  // namespace dannan::crypto
