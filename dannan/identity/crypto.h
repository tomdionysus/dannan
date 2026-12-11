//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// The primitives the channel seals and authenticates with, over OpenSSL.
// Every failure throws std::runtime_error; a failed open or verify is never
// a value a caller could mistake for success.
#include "dannan/encoding/base.h"
#include "dannan/export.h"
#include "dannan/identity/secure_memory.h"

namespace dannan::identity {

using Bytes = std::vector<uint8_t>;

struct DANNAN_API Hash256 {
  std::array<uint8_t, 32> bytes{};
  auto operator<=>(const Hash256&) const = default;
};

/// A 48-byte digest as a value (0.15.0): Dannan's fingerprints and Dagda's ids. Which hash made it
/// is the root's choice (the Suite), never this type's. Read off the wire with
/// `net::Reader::fixed<48>()`.
struct DANNAN_API Digest48 {
  std::array<uint8_t, 48> bytes{};  ///< The digest.
  /// In byte order.
  auto operator<=>(const Digest48&) const = default;
};

struct DANNAN_API SealedData {
  std::array<uint8_t, 12> nonce{};
  std::array<uint8_t, 16> tag{};
  Bytes ciphertext;
};

struct DANNAN_API X25519KeyPair {
  std::array<uint8_t, 32> private_key{};
  std::array<uint8_t, 32> public_key{};
};

class DANNAN_API Sha256Hasher {
 public:
  Sha256Hasher();
  ~Sha256Hasher();
  Sha256Hasher(Sha256Hasher&&) noexcept;
  Sha256Hasher& operator=(Sha256Hasher&&) noexcept;
  Sha256Hasher(const Sha256Hasher&) = delete;
  Sha256Hasher& operator=(const Sha256Hasher&) = delete;
  void update(std::span<const uint8_t>);
  Hash256 finish();

 private:
  struct State;
  std::unique_ptr<State> _state;
};

DANNAN_API Hash256 sha256(std::span<const uint8_t>);
DANNAN_API std::array<uint8_t, 32> hmac_sha256(std::span<const uint8_t> key, std::span<const uint8_t> data);
// SHA-1 and HMAC-SHA-1 (TODO/2026-11-20-stack-plan.md, item 12), for formats that fix them: a
// Valkey script's id (Mimir), TOTP (RFC 6238, Lugh). Never for a new design: SHA-1 is broken for
// collisions.
DANNAN_API std::array<uint8_t, 20> sha1(std::span<const uint8_t> data);
// Incremental SHA-1 (0.13.0, Ilmarinen's): for formats that fix SHA-1 over streams that cannot be one
// span, git's object ids and pack checksums. With collision detection (SHA-1DC, the code git
// ships), finish() refuses a digest whose input carries a known collision attack;
// collision_detection() says whether this build has it. Never for a new design.
struct DANNAN_API Sha1Collision : std::runtime_error {
  using std::runtime_error::runtime_error;
};
class DANNAN_API Sha1Hasher {
 public:
  Sha1Hasher();
  ~Sha1Hasher();
  Sha1Hasher(Sha1Hasher&&) noexcept;
  Sha1Hasher& operator=(Sha1Hasher&&) noexcept;
  Sha1Hasher(const Sha1Hasher&) = delete;
  Sha1Hasher& operator=(const Sha1Hasher&) = delete;
  // Throws std::runtime_error once finished.
  void update(std::span<const uint8_t>);
  // Throws Sha1Collision when the input shows a collision attack (with detection), and
  // std::runtime_error once finished.
  std::array<uint8_t, 20> finish();
  // Whether finish() screens for collision attacks in this build.
  static bool collision_detection() noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};
DANNAN_API std::array<uint8_t, 20> hmac_sha1(std::span<const uint8_t> key, std::span<const uint8_t> data);
// HKDF-SHA256 (RFC 5869), 32 bytes of output. An empty salt is no salt.
DANNAN_API std::array<uint8_t, 32> hkdf_sha256(std::span<const uint8_t> key, std::span<const uint8_t> salt, std::span<const uint8_t> info);
// As above, into secure memory: for a key that must never sit in ordinary
// memory (a key-encryption key, a derived domain key).
DANNAN_API Secret hkdf_sha256_secret(std::span<const uint8_t> key, std::span<const uint8_t> salt, std::span<const uint8_t> info);
// AES-256-GCM with a fresh random 12-byte nonce and a 16-byte tag.
DANNAN_API SealedData aes_gcm_seal(std::span<const uint8_t, 32> key, std::span<const uint8_t> plaintext, std::span<const uint8_t> associated = {});
// As above under the nonce given. A nonce must never be used twice with one
// key: this is for a caller that draws its own from its entropy, and for a test that reproduces
// another implementation's frame.
DANNAN_API SealedData aes_gcm_seal(std::span<const uint8_t, 32> key, std::span<const uint8_t, 12> nonce, std::span<const uint8_t> plaintext,
                                   std::span<const uint8_t> associated = {});
DANNAN_API Bytes aes_gcm_open(std::span<const uint8_t, 32> key, std::span<const uint8_t, 12> nonce, std::span<const uint8_t, 16> tag,
                              std::span<const uint8_t> ciphertext, std::span<const uint8_t> associated = {});
// Into the caller's buffer, so a large message needs no second one (Dagda's object paths).
// `out` is exactly the input's size, and either the input itself (in place) or apart from it;
// anything else is std::invalid_argument. A message that does not authenticate throws as
// aes_gcm_open does and leaves `out` zeroed.
struct DANNAN_API GcmSeal {
  std::array<uint8_t, 12> nonce{};
  std::array<uint8_t, 16> tag{};
};
DANNAN_API GcmSeal aes_gcm_seal_into(std::span<const uint8_t, 32> key, std::span<const uint8_t> plaintext, std::span<uint8_t> out,
                                     std::span<const uint8_t> associated = {});
// Under the nonce given: see aes_gcm_seal's.
DANNAN_API GcmSeal aes_gcm_seal_into(std::span<const uint8_t, 32> key, std::span<const uint8_t, 12> nonce, std::span<const uint8_t> plaintext,
                                     std::span<uint8_t> out, std::span<const uint8_t> associated = {});
DANNAN_API void aes_gcm_open_into(std::span<const uint8_t, 32> key, std::span<const uint8_t, 12> nonce, std::span<const uint8_t, 16> tag,
                                  std::span<const uint8_t> ciphertext, std::span<uint8_t> out, std::span<const uint8_t> associated = {});
// As aes_gcm_open, the plaintext into secure memory: for a record holding secrets.
DANNAN_API SecureBuffer aes_gcm_open_secure(std::span<const uint8_t, 32> key, std::span<const uint8_t, 12> nonce, std::span<const uint8_t, 16> tag,
                                            std::span<const uint8_t> ciphertext, std::span<const uint8_t> associated = {});
DANNAN_API X25519KeyPair x25519_generate();
// The public half of an X25519 private key (RFC 7748: the scalar times the
// base point): for a key derived rather than generated.
DANNAN_API std::array<uint8_t, 32> x25519_public(std::span<const uint8_t, 32> private_key);
DANNAN_API std::array<uint8_t, 32> x25519_shared(std::span<const uint8_t, 32> private_key, std::span<const uint8_t, 32> peer_public_key);
DANNAN_API Bytes random_bytes(size_t count);
DANNAN_API bool constant_time_equal(std::span<const uint8_t>, std::span<const uint8_t>);
// Overwrites memory the optimiser may not elide.
DANNAN_API void cleanse(std::span<uint8_t>) noexcept;

// hex and unhex live in dannan/encoding/base.h (the plan's item 9); these names forward to them
// for one minor.
using encoding::hex;
using encoding::unhex;
inline std::string hex(const Hash256& hash) { return encoding::hex(hash.bytes); }
/// The digest in lower case hex, 96 digits.
inline std::string hex(const Digest48& digest) { return encoding::hex(digest.bytes); }

}  // namespace dannan::identity

/// A digest's bytes are already uniform, so its first eight are its hash.
template <>
struct std::hash<dannan::identity::Hash256> {
  /// The digest's first eight bytes.
  size_t operator()(const dannan::identity::Hash256& digest) const noexcept {
    uint64_t out = 0;
    std::memcpy(&out, digest.bytes.data(), sizeof(out));
    return static_cast<size_t>(out);
  }
};
/// As Hash256's.
template <>
struct std::hash<dannan::identity::Digest48> {
  /// The digest's first eight bytes.
  size_t operator()(const dannan::identity::Digest48& digest) const noexcept {
    uint64_t out = 0;
    std::memcpy(&out, digest.bytes.data(), sizeof(out));
    return static_cast<size_t>(out);
  }
};
