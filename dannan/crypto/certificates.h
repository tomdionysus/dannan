//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// X.509 issuing through the ports (TODO/2026-12-06-crypto-ports.md): the cluster CA, node
/// certificates, revocations and self-signed server certificates, each signed by whatever Signer
/// the root chose. Parsing stays identity::Certificate.

#include <chrono>
#include <string>
#include <vector>

#include "dannan/crypto/ports.h"
#include "dannan/identity/certificate.h"

namespace dannan::crypto {

struct Validity {
  uint64_t not_before_unix_ms = 0;
  std::chrono::hours length{};
};

/// A subjectAltName: a DNS name, an IP address (text) or a URI.
struct AltName {
  enum class Kind : uint8_t { dns, ip, uri };
  Kind kind = Kind::dns;
  std::string value;
};

class Certificates {
 public:
  virtual ~Certificates() = default;
  /// A CA certificate (CA:TRUE, pathlen 0) over `ca_key`, signed by itself.
  virtual identity::Certificate make_ca(const Signer& signer, const Secret& ca_key, const std::string& name, const Validity& validity) const = 0;
  /// A node certificate over `node_public_key` naming `node` ("dannan:node:<hex>").
  virtual identity::Certificate issue_node(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, const identity::NodeId& node,
                                           std::span<const uint8_t> node_public_key, uint64_t serial, const Validity& validity) const = 0;
  /// A self-signed server certificate with `names` as its subjectAltName.
  virtual identity::Certificate self_signed(const Signer& signer, const Secret& key, const std::string& subject, const std::vector<AltName>& names,
                                            uint64_t serial, const Validity& validity) const = 0;
  virtual identity::Revocation revoke(const Signer& signer, const Secret& ca_key, const identity::NodeId& node, uint64_t serial, uint64_t now_unix_ms,
                                      std::string reason) const = 0;
  /// Why `node` is not accepted (empty: it is), as identity::check_node_certificate, with the
  /// signature checked by `verifier`.
  virtual std::string check_node(const Verifier& verifier, const identity::Certificate& node, const identity::Certificate& ca, uint64_t now_unix_ms) const = 0;
  virtual bool verify_revocation(const Verifier& verifier, const identity::Revocation& revocation, const identity::Certificate& ca) const noexcept = 0;
};

}  // namespace dannan::crypto
