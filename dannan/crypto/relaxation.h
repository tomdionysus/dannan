//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// External security relaxed for compatibility (TODO/2026-12-06-crypto-ports.md, "Relaxations").
/// Each use is logged WARN, and a setting refuses it. Non-post-quantum crypto is accepted for external
/// systems only, each case named in its program's root.

#include <string>
#include <string_view>

#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/status/log.h"

namespace dannan::crypto {

/// One named case: accepted by default, so the external system keeps working; refused when its
/// setting says so (a program's `refuse` under `tls.relaxations` and its name, supervise::add_relaxation_setting;
/// the node's own under `cluster`; a consumer may name its own). A value, built in the root.
struct DANNAN_API Relaxation {
  std::string name;     ///< Its name: "dnssec.nsec3", "aws.route53".
  std::string allows;   ///< What it lets through: "SHA-1 in NSEC3", "an RSA chain".
  bool refuse = false;  ///< Whether its use is refused.

  /// Asked each time the relaxation would be used. Admitted: one WARN line naming the case, what
  /// was accepted and the peer (left out when empty), and true. Refused: one INFO line, and false,
  /// so the caller fails as for any other refusal. Thread-safe.
  bool admit(const status::ScopedLogger& logger, std::string_view peer, std::string_view accepted) const;
};

/// A classical Verifier under a Relaxation, so the code that verifies holds only a Verifier. A
/// refused relaxation verifies nothing; a signature that verifies is a use, and WARNs; one that
/// does not used nothing, and one whose WARN cannot be written is false. The Verifier port carries
/// no peer, so the line names the algorithm.
/// Holds `inner` by reference: the root that built both keeps it alive.
class DANNAN_API RelaxedVerifier final : public Verifier {
 public:
  /// `logger` writes each use's WARN.
  RelaxedVerifier(const Verifier& inner, Relaxation relaxation, status::ScopedLogger logger);
  /// The algorithm of `inner`.
  AlgorithmId id() const noexcept override { return _inner.id(); }
  /// As Verifier::verify(), under the relaxation.
  bool verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept override;

 private:
  const Verifier& _inner;
  Relaxation _relaxation;
  status::ScopedLogger _logger;
};

}  // namespace dannan::crypto
