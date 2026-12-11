//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The stack's own choice of algorithms, as one object for a program's root.

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"

namespace dannan::crypto::openssl {

/// The stack's own choice (TODO/2026-12-06-crypto-ports.md), for a composition root to make once and
/// keep while anything holds its Suite: X25519MLKEM768, ML-DSA-65, AES-256-GCM, HKDF, HMAC and
/// SHA-384, Argon2id, and TLS with no classical fallback. It owns the adapters and lends them as
/// a Suite; the choice is written here once, so the stack's roots cannot drift apart.
/// `identity` replaces the signature algorithm, for a root bound to an existing cluster's keys.
/// `password_limits` is the ceiling a stored password's costs are held to before any are spent.
class DANNAN_API StandardSuite {
 public:
  /// @throws std::runtime_error when the provider lacks an algorithm, std::invalid_argument when `identity` is not a
  ///   signature EvpSigner makes.
  explicit StandardSuite(AlgorithmId identity = algorithm::ml_dsa_65, identity::Argon2Limits password_limits = {})
      : _signer(identity, _entropy),
        _verifier(identity),
        _passwords(_entropy, password_limits),
        _suite{_entropy, _exchange, _signer, _verifier, _frames, _kdf, _mac, _hash, _certificates, _passwords, {"X25519MLKEM768", "mldsa65"}, _kdf_v1} {}
  /// Not copyable.
  StandardSuite(const StandardSuite&) = delete;
  /// Not copyable.
  StandardSuite& operator=(const StandardSuite&) = delete;

  /// The ports, valid for as long as this.
  const Suite& suite() const noexcept { return _suite; }

 private:
  SystemEntropy _entropy;
  EvpKem _exchange{algorithm::x25519_ml_kem_768, _entropy};
  EvpSigner _signer;
  EvpVerifier _verifier;
  EvpAead _frames{algorithm::aes_256_gcm};
  EvpHkdf _kdf{algorithm::sha384};
  EvpHkdf _kdf_v1{algorithm::sha256};
  EvpHmac _mac{algorithm::sha384};
  EvpHash _hash{algorithm::sha384};
  X509Certificates _certificates;
  Argon2id _passwords;
  Suite _suite;
};

}  // namespace dannan::crypto::openssl
