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

namespace dannan::crypto {

/// What every TLS context is given. Groups in preference order, OpenSSL's names
/// ("X25519MLKEM768:X25519"); signature algorithms likewise ("mldsa65:ed25519:ecdsa_secp256r1_sha256").
struct TlsAlgorithms {
  std::string groups;
  std::string signature_algorithms;
};

struct Suite {
  Entropy& entropy;
  const Kem& exchange;
  const Signer& identity;
  const Verifier& verifier;
  const Aead& frames;
  const Kdf& kdf;
  const Mac& mac;
  const Hash& hash;
  const Certificates& certificates;
  const PasswordHash& passwords;
  TlsAlgorithms tls;
};

}  // namespace dannan::crypto
