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

/// Public bytes: keys, ciphertexts, tags, digests.
using Bytes = identity::Bytes;
/// Secret bytes, in secure memory.
using Secret = identity::Secret;
/// Names an algorithm; a value of dannan::crypto::algorithm.
using AlgorithmId = uint16_t;

/// The algorithms' ids.
namespace algorithm {

// Key encapsulation: TLS supported-group codepoints.
/// X25519 (RFC 7748), classical: for an external system that forces it.
inline constexpr AlgorithmId x25519 = 0x001D;
/// ML-KEM-768 (FIPS 203).
inline constexpr AlgorithmId ml_kem_768 = 0x0201;
/// X25519MLKEM768, the hybrid: what Dannan exchanges keys with.
inline constexpr AlgorithmId x25519_ml_kem_768 = 0x11EC;

// Signatures: TLS signature-scheme codepoints where they exist.
/// RSA PKCS#1 v1.5 with SHA-256: verify only, forced by WebAuthn, and by DKIM and ARC rsa-sha256 (RFC 6376, 8617).
inline constexpr AlgorithmId rs256 = 0x0401;
/// ECDSA on P-256 with SHA-256, classical.
inline constexpr AlgorithmId es256 = 0x0403;
/// ECDSA on P-384 with SHA-384, classical.
inline constexpr AlgorithmId es384 = 0x0503;
/// RSA PKCS#1 v1.5 with SHA-512: verify only, forced by DNSSEC algorithm 10.
inline constexpr AlgorithmId rs512 = 0x0601;
/// Ed25519 (RFC 8032), classical.
inline constexpr AlgorithmId ed25519 = 0x0807;
/// Ed448 (RFC 8032), classical.
inline constexpr AlgorithmId ed448 = 0x0808;
/// ML-DSA-44 (FIPS 204).
inline constexpr AlgorithmId ml_dsa_44 = 0x0904;
/// ML-DSA-65 (FIPS 204): what Dannan signs with.
inline constexpr AlgorithmId ml_dsa_65 = 0x0905;
/// ML-DSA-87 (FIPS 204).
inline constexpr AlgorithmId ml_dsa_87 = 0x0906;
/// SLH-DSA-SHA2-128s (FIPS 205).
inline constexpr AlgorithmId slh_dsa_sha2_128s = 0xFE01;
/// SLH-DSA-SHA2-256s (FIPS 205).
inline constexpr AlgorithmId slh_dsa_sha2_256s = 0xFE02;

// Authenticated encryption.
/// AES-256-GCM: what Dannan encrypts with.
inline constexpr AlgorithmId aes_256_gcm = 0xFE10;
/// ChaCha20-Poly1305 (RFC 8439).
inline constexpr AlgorithmId chacha20_poly1305 = 0xFE11;

// Hashes; HMAC and HKDF over each take the hash's id plus 0x0100 and 0x0200 (0xF1xx and 0xF2xx,
// so neither wraps nor meets another id).
/// SHA-256.
inline constexpr AlgorithmId sha256 = 0xF020;
/// SHA-384: what Dannan hashes with.
inline constexpr AlgorithmId sha384 = 0xF021;
/// SHA-512.
inline constexpr AlgorithmId sha512 = 0xF022;
/// SHA3-256.
inline constexpr AlgorithmId sha3_256 = 0xF023;
/// SHA3-512.
inline constexpr AlgorithmId sha3_512 = 0xF024;
/// BLAKE2b with a 64-byte digest.
inline constexpr AlgorithmId blake2b_512 = 0xF025;
/// SHA-1, hash and HMAC only, never chosen: forced by external formats (NSEC3, RFC 5155;
/// BitTorrent v1; TOTP, RFC 6238). No HKDF over it. A consumer that uses it records a named
/// Relaxation, WARN-logged with a refuse setting.
inline constexpr AlgorithmId sha1 = 0xF02F;
/// Added to a hash's id: HMAC over it.
inline constexpr AlgorithmId hmac_offset = 0x0100;
/// Added to a hash's id: HKDF over it.
inline constexpr AlgorithmId hkdf_offset = 0x0200;

// Password hashing.
/// Argon2id (RFC 9106).
inline constexpr AlgorithmId argon2id = 0xFE40;

}  // namespace algorithm

}  // namespace dannan::crypto
