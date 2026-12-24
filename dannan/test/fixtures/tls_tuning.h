//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <memory>
#include <string>

#include "dannan/crypto/relaxation.h"
#include "dannan/listen/certificates.h"
#include "dannan/test/fixtures/recording_sink.h"

// The TLS tunings a test's root hands its contexts (0.15.0, step 3: the Suite's lists are
// required, and anything classical is under a named Relaxation).
namespace dannan::test {

inline constexpr const char* hybrid_group = "X25519MLKEM768";
inline constexpr const char* mldsa_signature = "mldsa65";

// The Suite's lists alone: what our own ends are given.
inline listen::TlsTuning suite_tuning() {
  listen::TlsTuning tuning;
  tuning.groups = hybrid_group;
  tuning.signature_algorithms = mldsa_signature;
  return tuning;
}

// For a test of the kept classical code (an ES256 PKI, TLS 1.2): the hybrid in a tuple of its own, then X25519
// and P-256, and the classical signatures, each part under a test Relaxation, WARNing into `log`.
inline listen::TlsTuning classical_tuning(std::shared_ptr<RecordingSink> log = std::make_shared<RecordingSink>()) {
  auto tuning = suite_tuning();
  tuning.groups = std::string(hybrid_group) + "/X25519:P-256";
  tuning.signature_algorithms = std::string(mldsa_signature) + ":ECDSA+SHA256:ECDSA+SHA384:ed25519";
  tuning.classical.logger.emplace(std::move(log), "tls");
  tuning.classical.groups = crypto::Relaxation{"test.groups", "a classical group, for TLS 1.2", false};
  tuning.classical.certificate = crypto::Relaxation{"test.certificate", "the test PKI's ES256 certificate", false};
  tuning.classical.peer = crypto::Relaxation{"test.peer", "the test PKI's ES256 peer", false};
  return tuning;
}

}  // namespace dannan::test
