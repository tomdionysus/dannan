//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node certificate no issuer of Dannan's would make, signed by the cluster CA's own key through
// OpenSSL alone: how a test puts a certificate naming node zero (which issue_node refuses) in front
// of the checks that must refuse it too (the 0.16.0 design, section 3, condition (a)).

#include <openssl/evp.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/crypto/ports.h"
#include "dannan/identity/certificate.h"

namespace dannan::test {

// A leaf over `public_key` (a SubjectPublicKeyInfo) naming `node` in the node URI, issued under
// `ca` and signed with `ca_key`, a Signer's Secret (PKCS#8): CA:FALSE, digitalSignature.
inline identity::Certificate forged_node_certificate(const crypto::Secret& ca_key, const identity::Certificate& ca, const identity::NodeId& node,
                                                     std::span<const uint8_t> public_key, uint64_t serial, uint64_t not_before_unix_ms,
                                                     std::chrono::hours length) {
  using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
  const auto secret = ca_key.reveal();
  const unsigned char* cursor = secret.data();
  const Key signer(d2i_AutoPrivateKey(nullptr, &cursor, static_cast<long>(secret.size())), EVP_PKEY_free);
  cursor = public_key.data();
  const Key subject(d2i_PUBKEY(nullptr, &cursor, static_cast<long>(public_key.size())), EVP_PKEY_free);
  if (!signer || !subject) throw std::runtime_error("the forger cannot read its keys");
  std::unique_ptr<X509, decltype(&X509_free)> x509(X509_new(), X509_free);
  const auto id = identity::to_string(node);
  const std::string san = "URI:dannan:node:" + id;
  X509_set_version(x509.get(), X509_VERSION_3);
  ASN1_INTEGER_set_uint64(X509_get_serialNumber(x509.get()), serial);
  ASN1_TIME_set(X509_getm_notBefore(x509.get()), static_cast<time_t>(not_before_unix_ms / 1000));
  ASN1_TIME_set(X509_getm_notAfter(x509.get()), static_cast<time_t>(not_before_unix_ms / 1000 + length.count() * 3600));
  X509_NAME_add_entry_by_txt(X509_get_subject_name(x509.get()), "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(id.c_str()), -1, -1, 0);
  X509_set_issuer_name(x509.get(), X509_get_subject_name(ca.native_handle()));
  X509_set_pubkey(x509.get(), subject.get());
  for (const auto& [nid, value] : {std::pair{NID_basic_constraints, "critical,CA:FALSE"}, std::pair{NID_key_usage, "critical,digitalSignature"},
                                   std::pair{NID_subject_alt_name, san.c_str()}}) {
    X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, nullptr, nid, value);
    if (!extension || X509_add_ext(x509.get(), extension, -1) != 1) throw std::runtime_error("the forger cannot add an extension");
    X509_EXTENSION_free(extension);
  }
  // ML-DSA and EdDSA sign the whole message; ECDSA over SHA-256.
  if (X509_sign(x509.get(), signer.get(), EVP_PKEY_is_a(signer.get(), "EC") ? EVP_sha256() : nullptr) <= 0) throw std::runtime_error("the forger cannot sign");
  std::vector<uint8_t> der(static_cast<size_t>(i2d_X509(x509.get(), nullptr)));
  unsigned char* out = der.data();
  i2d_X509(x509.get(), &out);
  return identity::Certificate::from_der(der);
}

}  // namespace dannan::test
