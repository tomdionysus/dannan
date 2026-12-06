//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Algorithm ids and the byte types every crypto port uses (TODO/2026-12-06-crypto-ports.md). An id
/// is the TLS codepoint where one exists, Dannan's own (0xFExx) otherwise. Only adapters and a
/// program's root name an algorithm; everything else holds a port.

#include <cstdint>

#include "dannan/identity/crypto.h"
#include "dannan/identity/secure_memory.h"

namespace dannan::crypto {

using Bytes = identity::Bytes;
using Secret = identity::Secret;
using AlgorithmId = uint16_t;

namespace algorithm {

// Key encapsulation: TLS supported-group codepoints.
inline constexpr AlgorithmId x25519 = 0x001D;
inline constexpr AlgorithmId ml_kem_768 = 0x0201;
inline constexpr AlgorithmId x25519_ml_kem_768 = 0x11EC;

// Signatures: TLS signature-scheme codepoints where they exist.
inline constexpr AlgorithmId rs256 = 0x0401;  // verify only, forced by WebAuthn
inline constexpr AlgorithmId es256 = 0x0403;
inline constexpr AlgorithmId es384 = 0x0503;
inline constexpr AlgorithmId rs512 = 0x0601;  // verify only, forced by DNSSEC algorithm 10
inline constexpr AlgorithmId ed25519 = 0x0807;
inline constexpr AlgorithmId ed448 = 0x0808;
inline constexpr AlgorithmId ml_dsa_44 = 0x0904;
inline constexpr AlgorithmId ml_dsa_65 = 0x0905;
inline constexpr AlgorithmId ml_dsa_87 = 0x0906;
inline constexpr AlgorithmId slh_dsa_sha2_128s = 0xFE01;
inline constexpr AlgorithmId slh_dsa_sha2_256s = 0xFE02;

// Authenticated encryption.
inline constexpr AlgorithmId aes_256_gcm = 0xFE10;
inline constexpr AlgorithmId chacha20_poly1305 = 0xFE11;

// Hashes; HMAC and HKDF over each take the hash's id plus 0x0100 and 0x0200 (0xF1xx and 0xF2xx,
// so neither wraps nor meets another id).
inline constexpr AlgorithmId sha256 = 0xF020;
inline constexpr AlgorithmId sha384 = 0xF021;
inline constexpr AlgorithmId sha512 = 0xF022;
inline constexpr AlgorithmId sha3_256 = 0xF023;
inline constexpr AlgorithmId sha3_512 = 0xF024;
inline constexpr AlgorithmId blake2b_512 = 0xF025;
// SHA-1, hash and HMAC only, never chosen: forced by external formats (NSEC3, RFC 5155;
// BitTorrent v1; TOTP, RFC 6238). No HKDF over it. A consumer that uses it records a named
// Relaxation, WARN-logged with a refuse setting (the maintainer, 2026-12-06).
inline constexpr AlgorithmId sha1 = 0xF02F;
inline constexpr AlgorithmId hmac_offset = 0x0100;
inline constexpr AlgorithmId hkdf_offset = 0x0200;

// Password hashing.
inline constexpr AlgorithmId argon2id = 0xFE40;

}  // namespace algorithm

}  // namespace dannan::crypto
