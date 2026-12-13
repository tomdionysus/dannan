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
#include "dannan/export.h"
#include "dannan/identity/certificate.h"

namespace dannan::crypto {

/// When a certificate is valid.
struct DANNAN_API Validity {
  /// From when, in milliseconds since 1970; kept to the second.
  uint64_t not_before_unix_ms = 0;
  /// For how long.
  std::chrono::hours length{};
};

/// A subjectAltName: a DNS name, an IP address (text) or a URI.
using AltName = identity::AltName;

/// Issues certificates and revocations, and checks them. Each call that makes a certificate throws
/// std::invalid_argument for a key that is not of the signer's algorithm, a signer X.509 has no identifier
/// for, or a negative validity.
class DANNAN_API Certificates {
 public:
  virtual ~Certificates() = default;
  /// A CA certificate (CA:TRUE, pathlen 0) over `ca_key`, signed by itself.
  virtual identity::Certificate make_ca(const Signer& signer, const Secret& ca_key, const std::string& name, const Validity& validity) const = 0;
  /// A node certificate over `node_public_key` naming `node` (its id in hexadecimal after "dannan:node:").
  /// @throws std::invalid_argument too when `ca` is no CA's certificate, or `ca_key` is not its key.
  virtual identity::Certificate issue_node(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, const identity::NodeId& node,
                                           std::span<const uint8_t> node_public_key, uint64_t serial, const Validity& validity) const = 0;
  /// A self-signed server certificate with `names` as its subjectAltName.
  /// @throws std::invalid_argument too for an address that is not one.
  virtual identity::Certificate self_signed(const Signer& signer, const Secret& key, const std::string& subject, const std::vector<AltName>& names,
                                            uint64_t serial, const Validity& validity) const = 0;
  /// A listener's certificate over `public_key`, issued by `ca` for a service's TLS port (the 0.16.0
  /// design, section 3): CA:FALSE, digitalSignature, serverAuth, `names` as its subjectAltName, no
  /// node named. Revoked by a revocation of node zero and `serial`.
  /// @throws std::invalid_argument too for serial zero, no names, an address that is not one, `ca`
  /// no CA's certificate, or `ca_key` not its key.
  virtual identity::Certificate issue_listener(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, std::span<const uint8_t> public_key,
                                               const std::string& subject, const std::vector<AltName>& names, uint64_t serial,
                                               const Validity& validity) const = 0;
  /// A revocation of `node`'s certificate `serial`, made at `now_unix_ms`, signed with the CA's key.
  virtual identity::Revocation revoke(const Signer& signer, const Secret& ca_key, const identity::NodeId& node, uint64_t serial, uint64_t now_unix_ms,
                                      std::string reason) const = 0;
  /// Why `node` is not accepted (empty: it is), as identity::check_node_certificate, with the
  /// signature checked by `verifier`.
  virtual std::string check_node(const Verifier& verifier, const identity::Certificate& node, const identity::Certificate& ca, uint64_t now_unix_ms) const = 0;
  /// Whether `ca`'s key, which must be of the verifier's algorithm, signed `revocation`.
  virtual bool verify_revocation(const Verifier& verifier, const identity::Revocation& revocation, const identity::Certificate& ca) const noexcept = 0;
};

}  // namespace dannan::crypto
