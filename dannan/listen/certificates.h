//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"

// The public side's certificates and TLS policy (P3). The public side never meets
// the cluster's CA or key: these are the operator's files for public clients.
namespace dannan::listen {

// Where a listener's certificates are, as the operator keeps them: the chain (leaf
// first) and its key, in PEM, and the PEM bundle client certificates are checked
// against (empty: none).
struct CertificatePaths {
  std::filesystem::path chain;
  std::filesystem::path key;
  std::filesystem::path client_ca;
};

// The protocol versions a context may use. TLS 1.0 and 1.1 are there for old devices on a
// private network; under OpenSSL 3 they also need TlsTuning::security_level 0.
enum class TlsVersion : uint8_t { tls10, tls11, tls12, tls13 };

// What every TLS 1.2 and below cipher list is given, the caller's too: no static RSA key
// exchange, whose sessions anyone who factors the server's key could read, and no
// RSA-authenticated suite (0.12.3: the stack takes no RSA).
inline constexpr const char* rsa_free_cipher_rule = "!kRSA:!aRSA";

// What a TLS context offers and accepts beyond its versions, either end (0.13.0, the audit):
// each unset leaves OpenSSL's own default, but never RSA (identity::refuse_rsa, 0.12.3). The
// strings are OpenSSL's own syntax.
struct TlsTuning {
  // The highest version; none: the highest OpenSSL has.
  std::optional<TlsVersion> maximum;
  // TLS 1.2 and below cipher list (SSL_CTX_set_cipher_list), with rsa_free_cipher_rule
  // appended. None: OpenSSL's DEFAULT with it.
  std::optional<std::string> ciphers;
  // TLS 1.3 suites (SSL_CTX_set_ciphersuites).
  std::optional<std::string> ciphersuites;
  // Key exchange groups (SSL_CTX_set1_groups_list).
  std::optional<std::string> groups;
  // Signature algorithms (SSL_CTX_set1_sigalgs_list). A list naming RSA is refused. None:
  // ECDSA, Ed25519 and Ed448.
  std::optional<std::string> signature_algorithms;
  // OpenSSL's security level, 0 to 5 (SSL_CTX_set_security_level).
  std::optional<int> security_level;
};
// Whether a listener asks for a client certificate. `optional` asks every
// connection and never ends the handshake on the chain: the verdict is kept on the
// stream for the hosted system to judge (RFC 8705's certificate-bound tokens bind to
// any certificate, self-signed included). Under `optional` a hosted system that
// trusts the chain must check `verified`, not only that a certificate is present:
// one from another CA is handed up with verified false, never as no certificate
// (Lir refuses such a stream itself). `required` ends it on a chain that does not
// verify. A browser-facing listener says `never`.
enum class ClientCertificates : uint8_t { never, optional, required };

struct TlsPolicy {
  // TLS 1.2 by default (0.13.0, the audit; 1.3 before turned ordinary 1.2 clients away).
  TlsVersion minimum = TlsVersion::tls12;
  ClientCertificates client_certificates = ClientCertificates::never;
  // The protocols offered, in preference order ("http/1.1"); none: no ALPN.
  std::vector<std::string> alpn;
  TlsTuning tuning;
};

// The operator's certificate material, loaded and checked (the key is the chain's
// leaf's). One may serve several listeners, and one reload changes them all at their
// next handshake; connections already open keep what they began with. Thread-safe.
class Certificates {
 public:
  // What a load produced: opaque to the hosted system.
  struct Material;

  // Throws std::runtime_error naming the path that failed (never a value read from
  // it). Waits on the device.
  // @param passphrase the key's passphrase, asked at each load, for an encrypted key (0.13.0);
  //   empty: an encrypted key is refused, saying so.
  explicit Certificates(CertificatePaths paths, std::function<std::string()> passphrase = {});
  ~Certificates();
  Certificates(const Certificates&) = delete;
  Certificates& operator=(const Certificates&) = delete;

  // Loads the files again, the client bundle included. On failure keeps what it had
  // and throws std::runtime_error naming the path. Waits on the device.
  void reload();

  std::shared_ptr<const Material> current() const;
  // Moves on at each successful load.
  uint64_t generation() const;
  const CertificatePaths& paths() const noexcept { return _paths; }

 private:
  const CertificatePaths _paths;
  const std::function<std::string()> _passphrase;
  mutable contract::Mutex _mutex;
  std::shared_ptr<const Material> _material DANNAN_GUARDED_BY(_mutex);
  uint64_t _generation DANNAN_GUARDED_BY(_mutex) = 0;
};

}  // namespace dannan::listen
