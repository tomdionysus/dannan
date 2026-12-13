//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/node_id.h"
#include "dannan/identity/signing.h"
#include "dannan/net/codec.h"

struct x509_st;
struct ssl_ctx_st;
struct x509_store_ctx_st;

// Certificates (TODO/2026-11-04-identity.md): X.509 through OpenSSL (the maintainer,
// 2026-11-04). A cluster is a CA: an EC P-256 key and a self-signed
// certificate, CA:TRUE with pathlen 0, kept offline and used through
// dannan-ca. A node is a certificate the CA issued over the node's own key
// (its custody), naming the node id in a subjectAltName URI
// "dannan:node:<32 hex digits>": the node id is the certificate's, never
// the address.
namespace dannan::identity {

inline constexpr std::chrono::hours default_node_validity{24 * 365 * 2};
inline constexpr std::chrono::hours default_ca_validity{24 * 365 * 10};

/// A subjectAltName: a DNS name, an IP address (text) or a URI.
struct DANNAN_API AltName {
  /// What the name is.
  enum class Kind : uint8_t { dns, ip, uri };
  Kind kind = Kind::dns;  ///< What `value` is.
  std::string value;      ///< The name as text.
  /// The same kind and the same text.
  bool operator==(const AltName&) const = default;
};

// An X.509 certificate, parsed. Immutable; cheap to copy.
class DANNAN_API Certificate {
 public:
  // Throws std::runtime_error for anything that is not one certificate.
  static Certificate from_der(std::span<const uint8_t> der);
  static Certificate from_pem(std::string_view pem);

  Bytes der() const;
  std::string pem() const;
  // SubjectPublicKeyInfo (DER).
  Bytes public_key() const;
  // The node it names; nothing for a certificate that names none (a CA's).
  std::optional<NodeId> node_id() const;
  uint64_t serial() const;
  uint64_t not_before_unix_ms() const;
  uint64_t not_after_unix_ms() const;
  bool is_ca() const;
  // As "CN=name".
  std::string subject() const;
  /// `hash` (the Suite's: SHA-384) over the DER. A hash of other than 48 bytes makes none
  /// (std::invalid_argument).
  Digest48 fingerprint(const crypto::Hash& hash) const;
  /// The subjectAltNames it carries that are DNS names, IP addresses or URIs, in its order: an
  /// address as text (dotted IPv4, RFC 5952 IPv6), the others as written. Other kinds, and an
  /// address of neither 4 nor 16 octets, are not listed. Matching a name against them is the
  /// caller's.
  std::vector<AltName> alt_names() const;

  // This library's own checks (signatures) need it; not for hosted systems.
  x509_st* native_handle() const noexcept { return _x509.get(); }

 private:
  friend class CertificateAuthority;
  explicit Certificate(std::shared_ptr<x509_st> x509) : _x509(std::move(x509)) {}
  std::shared_ptr<x509_st> _x509;
};

/// The cluster's id: the first 16 bytes of `hash` (the Suite's: SHA-384) over the CA's
/// SubjectPublicKeyInfo, as the handshake proves it. Every node of one CA is one cluster.
DANNAN_API std::array<uint8_t, 16> cluster_id_of(const Certificate& ca, const crypto::Hash& hash);

// Why `node` is not a certificate this cluster accepts at `now_unix_ms`
// (the receiver's clock): not issued by `ca`, out of its validity, a CA, or
// naming no node, or either key not ES256 or Ed25519 (0.12.3: a CA of any other
// key could sign no revocation this library verifies). Empty when it is
// accepted. Revocation is checked apart.
DANNAN_API std::string check_node_certificate(const Certificate& node, const Certificate& ca, uint64_t now_unix_ms);

// The stack takes no RSA (0.12.3, the maintainer: RSA-2048 may have been broken). Whether an
// X.509 certificate is free of it: its key EC, Ed25519, Ed448, ML-DSA or SLH-DSA, and its own
// signature ECDSA, Ed25519, Ed448, ML-DSA or SLH-DSA (0.15.0: the pure parameter sets, not the
// prehashed ones). False for a null certificate.
DANNAN_API bool free_of_rsa(const x509_st* certificate) noexcept;

/// Why free_of_rsa refuses a certificate, for a message that reads "it has ..." (0.15.0): its key or
/// its signature, as RSA only where it is RSA, otherwise by the algorithm's name. Empty when it is
/// taken.
DANNAN_API std::string refused_algorithm(const x509_st* certificate);

// What every TLS context of this library is given, either end: no static RSA key exchange
// and no RSA-authenticated suite, and only ML-DSA, ECDSA, Ed25519 and Ed448 handshake
// signatures, so neither side can sign with an RSA key. Throws std::runtime_error naming `who`.
DANNAN_API void refuse_rsa(ssl_ctx_st* context, const std::string& who);

// An OpenSSL verify callback: the chain as built is accepted only if OpenSSL accepted it and
// no certificate in it, the trust anchor included, uses RSA (free_of_rsa). Refused with
// X509_V_ERR_APPLICATION_VERIFICATION.
DANNAN_API int verify_without_rsa(int preverified, x509_store_ctx_st* context) noexcept;

// A revocation the CA signed: the node, the certificate serial (zero: every
// certificate of that node), when and why. Grow-only, gossiped, checked at
// every certificate handshake. Node zero names a listener's leaf by its serial
// (never zero), and is no node's id (the 0.16.0 design, section 3).
struct DANNAN_API Revocation {
  NodeId node;
  uint64_t serial = 0;
  uint64_t revoked_unix_ms = 0;
  std::string reason;
  Bytes signature;

  // A node's certificate this revocation names; never a listener's leaf.
  bool covers(const Certificate& certificate) const;
  // As above for a node's revocation; a listener's revocation covers the leaf of its serial
  // that names no node, is no CA, and `issuing_ca` signed.
  bool covers(const Certificate& certificate, const Certificate& issuing_ca) const;
  bool operator==(const Revocation&) const = default;
};

// Whether `ca` signed it, unaltered.
DANNAN_API bool verify_revocation(const Revocation& revocation, const Certificate& ca) noexcept;
/// The largest revocation signature a set carries: room for every signer the crypto ports offer
/// (SLH-DSA-SHA2-256s, 29792 bytes).
inline constexpr size_t max_revocation_signature = 32 * 1024;
// A set as gossiped and persisted (DNNREV02). Decoding throws
// net::DecodeError; it does not check signatures.
DANNAN_API Bytes encode_revocations(const std::vector<Revocation>& revocations);
DANNAN_API std::vector<Revocation> decode_revocations(std::span<const uint8_t> bytes);

// The CA: its key and certificate. Used by dannan-ca on an operator's
// machine; never held by a node.
class DANNAN_API CertificateAuthority {
 public:
  // A new CA named `name`, valid from `now_unix_ms` for `validity`.
  static CertificateAuthority create(const std::string& name, uint64_t now_unix_ms, std::chrono::hours validity = default_ca_validity);
  // Over a key it is given: the key held in custody, by dannan-ca.
  static CertificateAuthority create(const std::string& name, uint64_t now_unix_ms, SigningKey key, std::chrono::hours validity = default_ca_validity);
  // Throws std::invalid_argument for a key that is not the certificate's,
  // or a certificate that is not a CA's.
  CertificateAuthority(SigningKey key, Certificate certificate);

  const Certificate& certificate() const noexcept { return _certificate; }
  const SigningKey& key() const noexcept { return _key; }

  // A node certificate over `public_key` (SubjectPublicKeyInfo), valid from
  // `now_unix_ms`. Throws std::runtime_error for a key that is not one.
  Certificate issue(const NodeId& node, std::span<const uint8_t> public_key, uint64_t serial, uint64_t now_unix_ms,
                    std::chrono::hours validity = default_node_validity) const;
  Revocation revoke(const NodeId& node, uint64_t serial, uint64_t now_unix_ms, std::string reason) const;

 private:
  SigningKey _key;
  Certificate _certificate;
};

}  // namespace dannan::identity
