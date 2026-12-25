//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The algorithms a program runs with, chosen in its root and held by reference everywhere else
/// (TODO/2026-12-06-crypto-ports.md). Dannan's own choice: X25519MLKEM768, ML-DSA-65, AES-256-GCM,
/// HKDF-SHA384, HMAC-SHA384, SHA-384.

#include <string>

#include "dannan/crypto/certificates.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"

namespace dannan::crypto {

/// What every TLS context is given, in OpenSSL's names. Dannan's own: groups "X25519MLKEM768",
/// signature algorithms "mldsa65", with no classical fallback (post-quantum is never weakened for
/// compatibility). A connection to an external system that forces classical crypto gets its own,
/// named in the root.
struct DANNAN_API TlsAlgorithms {
  /// The key exchange groups, as OpenSSL 3.5 lists them: the preferred first. A ':' joins groups into one
  /// tuple, within which a server takes whichever the caller sent a key share for; a '/' starts the next
  /// tuple, tried only when the caller can do nothing in the one before. A list that relaxes to a classical
  /// group keeps the hybrid in a tuple of its own ("X25519MLKEM768/X25519"), or a caller able to do the
  /// hybrid whose share is X25519 gets X25519.
  std::string groups;
  /// The signature algorithms, likewise.
  std::string signature_algorithms;
};

/// The ports a program runs with, one for each use. It owns none of them: the root that built them keeps
/// them alive while anything holds the Suite (openssl::StandardSuite does both).
struct DANNAN_API Suite {
  /// Random bytes.
  Entropy& entropy;
  /// Key exchange.
  const Kem& exchange;
  /// Signs, for the cluster's CA and for a node.
  const Signer& identity;
  /// Checks what `identity` signs.
  const Verifier& verifier;
  /// Authenticated encryption.
  const Aead& frames;
  /// Derives keys.
  const Kdf& kdf;
  /// Authenticates messages under a shared key.
  const Mac& mac;
  /// Hashes.
  const Hash& hash;
  /// Issues and checks certificates.
  const Certificates& certificates;
  /// Hashes passwords, and derives a key from one.
  const PasswordHash& passwords;
  /// What every TLS context is given.
  TlsAlgorithms tls;
  /// HKDF-SHA256, what a version 1 custody derived node-local keys with: for a hosted system
  /// re-sealing under the new derivation (Context's derive_local_v1()), and nothing else. Kept
  /// through 0.16.x, read-only use for existing state until hosted stores have re-sealed.
  const Kdf& kdf_v1;
};

}  // namespace dannan::crypto
