//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/crypto/relaxation.h"

#include <cstdio>
#include <utility>

namespace dannan::crypto {

bool Relaxation::admit(const status::ScopedLogger& logger, std::string_view peer, std::string_view accepted) const {
  std::string line = "relaxation " + name + (refuse ? " refused " : " used: accepted ");
  line.append(accepted);
  if (!peer.empty()) line.append(" from peer ").append(peer);
  line += " (" + allows + ")";
  if (refuse) {
    logger.info(line);
    return false;
  }
  logger.warn(line);
  return true;
}

RelaxedVerifier::RelaxedVerifier(const Verifier& inner, Relaxation relaxation, status::ScopedLogger logger)
    : _inner(inner), _relaxation(std::move(relaxation)), _logger(std::move(logger)) {}

bool RelaxedVerifier::verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept {
  char what[48];
  std::snprintf(what, sizeof what, "a signature, algorithm 0x%04x", static_cast<unsigned>(_inner.id()));
  try {
    if (_relaxation.refuse) return _relaxation.admit(_logger, {}, what);
    if (!_inner.verify(public_key, message, signature)) return false;
    _relaxation.admit(_logger, {}, what);
    return true;
  } catch (...) {
    // A use that could not be logged is not admitted: the WARN is the relaxation's condition.
    return false;
  }
}

}  // namespace dannan::crypto
