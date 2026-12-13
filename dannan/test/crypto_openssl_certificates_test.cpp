//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The OpenSSL Certificates adapter (TODO/2026-12-06-crypto-ports.md, step 2b): the cluster CA,
// node certificates, self-signed server certificates and revocations, signed through the Signer
// port and checked through the Verifier port. OpenSSL's own X509_verify is the independent
// witness that what the adapter writes is X.509 as OpenSSL reads it.

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/crypto/certificates.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/identity/certificate.h"
#include "dannan/test/fixtures/forged_certificate.h"

namespace dannan::crypto {
namespace {

namespace alg = algorithm;
using identity::Certificate;
using identity::NodeId;
using openssl::EvpSigner;
using openssl::EvpVerifier;
using openssl::SystemEntropy;
using openssl::X509Certificates;

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;

constexpr uint64_t now_ms = 1'780'000'000'000;
constexpr uint64_t hour_ms = 3'600'000;
const Validity year{now_ms, std::chrono::hours(24 * 365)};

Key key_of(std::span<const uint8_t> spki) {
  const unsigned char* cursor = spki.data();
  return Key(d2i_PUBKEY(nullptr, &cursor, static_cast<long>(spki.size())), EVP_PKEY_free);
}

// OpenSSL's own check of `certificate`'s signature under `issuer_spki`.
bool openssl_verifies(const Certificate& certificate, std::span<const uint8_t> issuer_spki) {
  const auto key = key_of(issuer_spki);
  return key && X509_verify(certificate.native_handle(), key.get()) == 1;
}

int signature_nid(const Certificate& certificate) { return X509_get_signature_nid(certificate.native_handle()); }

// `der` with one byte flipped `from_end` bytes before its end (inside the signature).
Bytes flipped(Bytes der, size_t from_end) {
  der[der.size() - from_end] ^= 0x01;
  return der;
}

Bytes octets(const ASN1_OCTET_STRING* string) {
  const auto* data = ASN1_STRING_get0_data(string);
  return Bytes(data, data + ASN1_STRING_length(string));
}

// RFC 7093 method 1: the leftmost 160 bits of SHA-256 over the subjectPublicKey's bits.
Bytes rfc7093_key_id(const Certificate& certificate) {
  const ASN1_BIT_STRING* bits = X509_get0_pubkey_bitstr(certificate.native_handle());
  std::array<uint8_t, 32> digest{};
  unsigned int size = 0;
  EXPECT_EQ(EVP_Digest(ASN1_STRING_get0_data(bits), static_cast<size_t>(ASN1_STRING_length(bits)), digest.data(), &size, EVP_sha256(), nullptr), 1);
  return Bytes(digest.begin(), digest.begin() + 20);
}

// One algorithm's signer and verifier.
struct Scheme {
  SystemEntropy entropy;
  EvpSigner signer;
  EvpVerifier verifier;
  explicit Scheme(AlgorithmId id) : signer(id, entropy), verifier(id) {}
};

// A cluster under one algorithm: its CA key and certificate, and one node key.
struct Cluster {
  Scheme scheme;
  X509Certificates certificates;
  Secret ca_key;
  Certificate ca;
  Secret node_key;
  NodeId node = NodeId::random();

  explicit Cluster(AlgorithmId id)
      : scheme(id), ca_key(scheme.signer.generate()), ca(certificates.make_ca(scheme.signer, ca_key, "cluster ca", year)), node_key(scheme.signer.generate()) {}

  Certificate issue(uint64_t serial = 7, const Validity& validity = year) const {
    return certificates.issue_node(scheme.signer, ca_key, ca, node, scheme.signer.public_key(node_key), serial, validity);
  }
};

TEST(CryptoOpensslCertificates, MakesAnMlDsa65Ca) {
  Cluster cluster(alg::ml_dsa_65);
  const auto& ca = cluster.ca;
  EXPECT_TRUE(ca.is_ca());
  EXPECT_EQ(ca.subject(), "CN=cluster ca");
  EXPECT_EQ(ca.serial(), 1u);
  EXPECT_FALSE(ca.node_id());
  EXPECT_EQ(ca.public_key(), cluster.scheme.signer.public_key(cluster.ca_key));
  EXPECT_EQ(ca.not_before_unix_ms(), now_ms);
  EXPECT_EQ(ca.not_after_unix_ms(), now_ms + 24 * 365 * hour_ms);
  EXPECT_EQ(signature_nid(ca), NID_ML_DSA_65);
  EXPECT_TRUE(openssl_verifies(ca, ca.public_key()));
  // CA:TRUE with pathlen 0, keyCertSign and cRLSign, both critical.
  auto* constraints = static_cast<BASIC_CONSTRAINTS*>(X509_get_ext_d2i(ca.native_handle(), NID_basic_constraints, nullptr, nullptr));
  ASSERT_NE(constraints, nullptr);
  EXPECT_TRUE(constraints->ca);
  EXPECT_EQ(ASN1_INTEGER_get(constraints->pathlen), 0);
  BASIC_CONSTRAINTS_free(constraints);
  EXPECT_EQ(X509_get_key_usage(ca.native_handle()), static_cast<uint32_t>(KU_KEY_CERT_SIGN | KU_CRL_SIGN));
  EXPECT_EQ(X509_EXTENSION_get_critical(X509_get_ext(ca.native_handle(), X509_get_ext_by_NID(ca.native_handle(), NID_basic_constraints, -1))), 1);
  EXPECT_EQ(X509_EXTENSION_get_critical(X509_get_ext(ca.native_handle(), X509_get_ext_by_NID(ca.native_handle(), NID_key_usage, -1))), 1);
}

TEST(CryptoOpensslCertificates, IssuesANodeCertificateItsCaAccepts) {
  Cluster cluster(alg::ml_dsa_65);
  const auto node = cluster.issue(42);
  EXPECT_FALSE(node.is_ca());
  ASSERT_TRUE(node.node_id());
  EXPECT_EQ(*node.node_id(), cluster.node);
  EXPECT_EQ(node.subject(), "CN=" + identity::to_string(cluster.node));
  EXPECT_EQ(node.serial(), 42u);
  EXPECT_EQ(node.public_key(), cluster.scheme.signer.public_key(cluster.node_key));
  EXPECT_EQ(node.not_before_unix_ms(), now_ms);
  EXPECT_EQ(signature_nid(node), NID_ML_DSA_65);
  EXPECT_TRUE(openssl_verifies(node, cluster.ca.public_key()));
  EXPECT_EQ(X509_check_issued(cluster.ca.native_handle(), node.native_handle()), X509_V_OK);
  EXPECT_EQ(X509_get_key_usage(node.native_handle()), static_cast<uint32_t>(KU_DIGITAL_SIGNATURE));
  EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, node, cluster.ca, now_ms + hour_ms), "");
}

TEST(CryptoOpensslCertificates, KeyIdentifiersAreRfc7093sNotSha1) {
  Cluster cluster(alg::ml_dsa_65);
  const auto node = cluster.issue();
  const auto* ca_id = X509_get0_subject_key_id(cluster.ca.native_handle());
  const auto* node_id = X509_get0_subject_key_id(node.native_handle());
  const auto* authority = X509_get0_authority_key_id(node.native_handle());
  ASSERT_NE(ca_id, nullptr);
  ASSERT_NE(node_id, nullptr);
  ASSERT_NE(authority, nullptr);
  EXPECT_EQ(octets(ca_id), rfc7093_key_id(cluster.ca));
  EXPECT_EQ(octets(node_id), rfc7093_key_id(node));
  EXPECT_EQ(octets(authority), octets(ca_id));
}

TEST(CryptoOpensslCertificates, EverySignatureTheAdapterMakesRoundTrips) {
  struct Case {
    AlgorithmId id;
    int nid;
  };
  for (const auto& [id, nid] : std::vector<Case>{{alg::ml_dsa_44, NID_ML_DSA_44},
                                                 {alg::ml_dsa_65, NID_ML_DSA_65},
                                                 {alg::ml_dsa_87, NID_ML_DSA_87},
                                                 {alg::slh_dsa_sha2_128s, NID_SLH_DSA_SHA2_128s},
                                                 {alg::slh_dsa_sha2_256s, NID_SLH_DSA_SHA2_256s},
                                                 {alg::ed25519, NID_ED25519},
                                                 {alg::ed448, NID_ED448},
                                                 {alg::es256, NID_ecdsa_with_SHA256},
                                                 {alg::es384, NID_ecdsa_with_SHA384}}) {
    SCOPED_TRACE(id);
    Cluster cluster(id);
    const auto node = cluster.issue();
    EXPECT_EQ(signature_nid(cluster.ca), nid);
    EXPECT_EQ(signature_nid(node), nid);
    EXPECT_TRUE(openssl_verifies(cluster.ca, cluster.ca.public_key()));
    EXPECT_TRUE(openssl_verifies(node, cluster.ca.public_key()));
    EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, node, cluster.ca, now_ms), "");
    const auto revocation = cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, cluster.node, 7, now_ms, "lost");
    EXPECT_TRUE(revocation.covers(node));
    EXPECT_TRUE(cluster.certificates.verify_revocation(cluster.scheme.verifier, revocation, cluster.ca));
  }
}

TEST(CryptoOpensslCertificates, ClassicalCertificatesStillPassTheKeptChecks) {
  // The kept ES256 and Ed25519 code reads what the adapter writes: the ECDSA signature is DER in
  // the certificate though the port's is r||s.
  for (const auto id : {alg::es256, alg::ed25519}) {
    SCOPED_TRACE(id);
    Cluster cluster(id);
    EXPECT_EQ(identity::check_node_certificate(cluster.issue(), cluster.ca, now_ms), "");
    EXPECT_TRUE(identity::free_of_rsa(cluster.ca.native_handle()));
  }
}

TEST(CryptoOpensslCertificates, CheckNodeRefusesWhatItShould) {
  Cluster cluster(alg::ml_dsa_65);
  const auto& certificates = cluster.certificates;
  const auto& verifier = cluster.scheme.verifier;
  const auto node = cluster.issue(7, {now_ms, std::chrono::hours(1)});
  EXPECT_EQ(certificates.check_node(verifier, node, cluster.ca, now_ms - 1000), "the certificate is not valid yet");
  EXPECT_EQ(certificates.check_node(verifier, node, cluster.ca, now_ms + 2 * hour_ms), "the certificate has expired");
  EXPECT_EQ(certificates.check_node(verifier, cluster.ca, cluster.ca, now_ms), "a CA's certificate is no node's");
  const auto unnamed = certificates.self_signed(cluster.scheme.signer, cluster.node_key, "server", {}, 3, year);
  EXPECT_EQ(certificates.check_node(verifier, unnamed, cluster.ca, now_ms), "the certificate names no node");
  // Issued by another CA of the same algorithm and the same name.
  Cluster other(alg::ml_dsa_65);
  EXPECT_EQ(certificates.check_node(verifier, other.issue(), cluster.ca, now_ms), "the certificate was not issued by this cluster's CA");
  // Its signature altered.
  const auto tampered = Certificate::from_der(flipped(node.der(), 10));
  EXPECT_EQ(certificates.check_node(verifier, tampered, cluster.ca, now_ms), "the certificate was not issued by this cluster's CA");
  // A verifier of another algorithm: the cluster's suite is not this one.
  Scheme ed25519(alg::ed25519);
  EXPECT_EQ(certificates.check_node(ed25519.verifier, node, cluster.ca, now_ms), "the CA's key is not the verifier's algorithm");
  // A node key of another algorithm, under the right CA.
  const auto mixed =
      certificates.issue_node(cluster.scheme.signer, cluster.ca_key, cluster.ca, cluster.node, ed25519.signer.public_key(ed25519.signer.generate()), 9, year);
  EXPECT_TRUE(openssl_verifies(mixed, cluster.ca.public_key()));
  EXPECT_EQ(certificates.check_node(verifier, mixed, cluster.ca, now_ms), "the certificate's key is not the verifier's algorithm");
}

TEST(CryptoOpensslCertificates, ARevocationIsCheckedWhole) {
  Cluster cluster(alg::ml_dsa_65);
  const auto& certificates = cluster.certificates;
  const auto& verifier = cluster.scheme.verifier;
  const auto revocation = certificates.revoke(cluster.scheme.signer, cluster.ca_key, cluster.node, 7, now_ms, "key lost");
  EXPECT_EQ(revocation.node, cluster.node);
  EXPECT_EQ(revocation.serial, 7u);
  EXPECT_EQ(revocation.revoked_unix_ms, now_ms);
  EXPECT_EQ(revocation.reason, "key lost");
  EXPECT_TRUE(certificates.verify_revocation(verifier, revocation, cluster.ca));
  auto altered = revocation;
  altered.serial = 8;
  EXPECT_FALSE(certificates.verify_revocation(verifier, altered, cluster.ca));
  altered = revocation;
  altered.revoked_unix_ms += 1;
  EXPECT_FALSE(certificates.verify_revocation(verifier, altered, cluster.ca));
  altered = revocation;
  altered.reason = "key found";
  EXPECT_FALSE(certificates.verify_revocation(verifier, altered, cluster.ca));
  altered = revocation;
  altered.node = NodeId::random();
  EXPECT_FALSE(certificates.verify_revocation(verifier, altered, cluster.ca));
  altered = revocation;
  altered.signature.clear();
  EXPECT_FALSE(certificates.verify_revocation(verifier, altered, cluster.ca));
  Cluster other(alg::ml_dsa_65);
  EXPECT_FALSE(certificates.verify_revocation(verifier, revocation, other.ca));
  Scheme ed25519(alg::ed25519);
  EXPECT_FALSE(certificates.verify_revocation(ed25519.verifier, revocation, cluster.ca));
}

TEST(CryptoOpensslCertificates, AKeptV1RevocationIsNotAV2One) {
  // The same CA key and the same fields, signed by the kept code under "dannan/revocation/1":
  // the adapter signs under "dannan/revocation/2", so neither passes for the other.
  auto authority = identity::CertificateAuthority::create("v1", now_ms, identity::SigningKey::generate(identity::SigningAlgorithm::es256));
  const auto v1 = authority.revoke(NodeId::random(), 7, now_ms, "lost");
  ASSERT_TRUE(identity::verify_revocation(v1, authority.certificate()));
  X509Certificates certificates;
  EXPECT_FALSE(certificates.verify_revocation(EvpVerifier(alg::es256), v1, authority.certificate()));
}

TEST(CryptoOpensslCertificates, MakesASelfSignedServerCertificate) {
  Scheme scheme(alg::ml_dsa_65);
  X509Certificates certificates;
  const auto key = scheme.signer.generate();
  const std::vector<AltName> names{{AltName::Kind::dns, "node.example.net"},
                                   {AltName::Kind::dns, "a,b.example.net"},
                                   {AltName::Kind::ip, "192.0.2.7"},
                                   {AltName::Kind::ip, "2001:db8::7"},
                                   {AltName::Kind::uri, "https://node.example.net/"}};
  const auto certificate = certificates.self_signed(scheme.signer, key, "node server", names, 99, year);
  EXPECT_FALSE(certificate.is_ca());
  EXPECT_EQ(certificate.subject(), "CN=node server");
  EXPECT_EQ(certificate.serial(), 99u);
  EXPECT_EQ(certificate.public_key(), scheme.signer.public_key(key));
  EXPECT_TRUE(openssl_verifies(certificate, certificate.public_key()));
  EXPECT_EQ(X509_check_host(certificate.native_handle(), "node.example.net", 0, 0, nullptr), 1);
  EXPECT_EQ(X509_check_host(certificate.native_handle(), "a,b.example.net", 0, 0, nullptr), 1);
  EXPECT_EQ(X509_check_ip_asc(certificate.native_handle(), "192.0.2.7", 0), 1);
  EXPECT_EQ(X509_check_ip_asc(certificate.native_handle(), "2001:db8::7", 0), 1);
  EXPECT_EQ(X509_check_ip_asc(certificate.native_handle(), "192.0.2.8", 0), 0);
  auto* sans = static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(certificate.native_handle(), NID_subject_alt_name, nullptr, nullptr));
  ASSERT_NE(sans, nullptr);
  ASSERT_EQ(sk_GENERAL_NAME_num(sans), 5);
  const GENERAL_NAME* uri = sk_GENERAL_NAME_value(sans, 4);
  ASSERT_EQ(uri->type, GEN_URI);
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri->d.uniformResourceIdentifier))), "https://node.example.net/");
  GENERAL_NAMES_free(sans);
  EXPECT_EQ(X509_get_extended_key_usage(certificate.native_handle()), static_cast<uint32_t>(XKU_SSL_SERVER));
  // No names: no subjectAltName at all.
  const auto bare = certificates.self_signed(scheme.signer, key, "bare", {}, 1, year);
  EXPECT_EQ(X509_get_ext_by_NID(bare.native_handle(), NID_subject_alt_name, -1), -1);
}

TEST(CryptoOpensslCertificates, ACertificateListsItsAltNames) {
  Scheme scheme(alg::ml_dsa_65);
  X509Certificates certificates;
  const auto key = scheme.signer.generate();
  const std::vector<AltName> names{{AltName::Kind::dns, "node.example.net"},
                                   {AltName::Kind::ip, "192.0.2.7"},
                                   {AltName::Kind::uri, "https://node.example.net/"},
                                   {AltName::Kind::ip, "2001:0DB8:0:0:0:0:0:7"},
                                   {AltName::Kind::dns, "*.example.net"}};
  const auto certificate = certificates.self_signed(scheme.signer, key, "node server", names, 99, year);
  // The certificate's order; an IPv6 address in RFC 5952's form.
  const std::vector<AltName> listed{{AltName::Kind::dns, "node.example.net"},
                                    {AltName::Kind::ip, "192.0.2.7"},
                                    {AltName::Kind::uri, "https://node.example.net/"},
                                    {AltName::Kind::ip, "2001:db8::7"},
                                    {AltName::Kind::dns, "*.example.net"}};
  EXPECT_EQ(certificate.alt_names(), listed);
  // Read back from DER, the same.
  EXPECT_EQ(Certificate::from_der(certificate.der()).alt_names(), listed);
  // None, and a CA's: an empty list.
  EXPECT_TRUE(certificates.self_signed(scheme.signer, key, "bare", {}, 1, year).alt_names().empty());
  const Cluster cluster(alg::ml_dsa_65);
  EXPECT_TRUE(cluster.ca.alt_names().empty());
  // A node's: its node URI.
  const std::vector<AltName> node{{AltName::Kind::uri, "dannan:node:" + identity::to_string(cluster.node)}};
  EXPECT_EQ(cluster.issue().alt_names(), node);
}

// A certificate made by OpenSSL alone, carrying `names`, signed by a P-256 key of its own.
Certificate made_by_openssl(GENERAL_NAMES* names) {
  Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
  std::unique_ptr<X509, decltype(&X509_free)> x509(X509_new(), X509_free);
  EXPECT_TRUE(key && x509);
  X509_set_version(x509.get(), 2);
  ASN1_INTEGER_set(X509_get_serialNumber(x509.get()), 1);
  X509_gmtime_adj(X509_getm_notBefore(x509.get()), 0);
  X509_gmtime_adj(X509_getm_notAfter(x509.get()), 3600);
  X509_set_pubkey(x509.get(), key.get());
  EXPECT_EQ(X509_add1_ext_i2d(x509.get(), NID_subject_alt_name, names, 0, X509V3_ADD_DEFAULT), 1);
  GENERAL_NAMES_free(names);
  EXPECT_GT(X509_sign(x509.get(), key.get(), EVP_sha256()), 0);
  unsigned char* der = nullptr;
  const int size = i2d_X509(x509.get(), &der);
  EXPECT_GT(size, 0);
  const Bytes out(der, der + size);
  OPENSSL_free(der);
  return Certificate::from_der(out);
}

GENERAL_NAME* text_name(int type, const char* text) {
  auto* string = ASN1_IA5STRING_new();
  ASN1_STRING_set(string, text, -1);
  auto* name = GENERAL_NAME_new();
  GENERAL_NAME_set0_value(name, type, string);
  return name;
}

GENERAL_NAME* ip_name(Bytes octets) {
  auto* string = ASN1_OCTET_STRING_new();
  ASN1_OCTET_STRING_set(string, octets.data(), static_cast<int>(octets.size()));
  auto* name = GENERAL_NAME_new();
  GENERAL_NAME_set0_value(name, GEN_IPADD, string);
  return name;
}

TEST(CryptoOpensslCertificates, AltNamesLeaveOutWhatIsNoNameToCover) {
  auto* names = sk_GENERAL_NAME_new_null();
  sk_GENERAL_NAME_push(names, text_name(GEN_EMAIL, "admin@example.net"));
  sk_GENERAL_NAME_push(names, text_name(GEN_DNS, "kept.example.net"));
  sk_GENERAL_NAME_push(names, ip_name({192, 0, 2, 7, 1}));
  sk_GENERAL_NAME_push(names, ip_name({10, 0, 0, 1}));
  sk_GENERAL_NAME_push(names, ip_name(Bytes(16, 0)));
  sk_GENERAL_NAME_push(names, ip_name({}));
  sk_GENERAL_NAME_push(names, text_name(GEN_URI, "urn:kept"));
  const auto certificate = made_by_openssl(names);
  const std::vector<AltName> listed{
      {AltName::Kind::dns, "kept.example.net"}, {AltName::Kind::ip, "10.0.0.1"}, {AltName::Kind::ip, "::"}, {AltName::Kind::uri, "urn:kept"}};
  EXPECT_EQ(certificate.alt_names(), listed);
}

// The two parts of a Certificate its signature is laid beside, each as DER.
struct Parts {
  Bytes tbs;
  Bytes algorithm;
};

Bytes encoded(const std::function<int(unsigned char**)>& write) {
  Bytes out(static_cast<size_t>(write(nullptr)));
  unsigned char* cursor = out.data();
  EXPECT_EQ(write(&cursor), static_cast<int>(out.size()));
  return out;
}

// Those of `certificate` once `edit` has had its way with it: unsigned, as an edit breaks the signature.
Parts parts_of(const Certificate& certificate, const std::function<void(X509*)>& edit = {}) {
  std::unique_ptr<X509, decltype(&X509_free)> copy(X509_dup(certificate.native_handle()), X509_free);
  if (edit) edit(copy.get());
  return {encoded([&](unsigned char** out) { return i2d_re_X509_tbs(copy.get(), out); }),
          encoded([&](unsigned char** out) { return i2d_X509_ALGOR(X509_get0_tbs_sigalg(copy.get()), out); })};
}

void append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

Bytes element(uint8_t tag, const Bytes& content) {
  Bytes out{tag, 0x83, static_cast<uint8_t>(content.size() >> 16), static_cast<uint8_t>(content.size() >> 8), static_cast<uint8_t>(content.size())};
  append(out, content);
  return out;
}

// A Certificate of these parts. OpenSSL reads lengths longer than DER allows, and writes its own.
Certificate assembled(const Parts& parts, const Bytes& signature, uint8_t unused_bits = 0) {
  Bytes bits{unused_bits};
  append(bits, signature);
  Bytes content = parts.tbs;
  append(content, parts.algorithm);
  append(content, element(0x03, bits));
  return Certificate::from_der(element(0x30, content));
}

// Each certificate is signed by the cluster's CA over the very bytes it carries, so that what is
// refused is the encoding alone.
TEST(CryptoOpensslCertificates, AMalformedCertificateIsRefusedThoughItsSignatureHolds) {
  const Cluster cluster(alg::ml_dsa_65);
  const auto node = cluster.issue();
  const auto sign = [&](const Bytes& tbs) { return cluster.scheme.signer.sign(cluster.ca_key, tbs); };
  const auto check = [&](const Certificate& certificate) { return cluster.certificates.check_node(cluster.scheme.verifier, certificate, cluster.ca, now_ms); };
  const std::string not_issued = "the certificate was not issued by this cluster's CA";
  const auto whole = parts_of(node);
  ASSERT_EQ(check(assembled(whole, sign(whole.tbs))), "") << "taken apart and put together, it passes";

  // The TBSCertificate names another algorithm than the Certificate.
  const auto other =
      parts_of(node, [](X509* x509) { X509_ALGOR_set0(const_cast<X509_ALGOR*>(X509_get0_tbs_sigalg(x509)), OBJ_nid2obj(NID_ED25519), V_ASN1_UNDEF, nullptr); });
  EXPECT_EQ(check(assembled({other.tbs, whole.algorithm}, sign(other.tbs))), not_issued);
  EXPECT_EQ(check(assembled({whole.tbs, other.algorithm}, sign(whole.tbs))), not_issued);

  // Parameters, which none of these algorithms takes, in both.
  const auto with_null = parts_of(
      node, [](X509* x509) { X509_ALGOR_set0(const_cast<X509_ALGOR*>(X509_get0_tbs_sigalg(x509)), OBJ_nid2obj(NID_ML_DSA_65), V_ASN1_NULL, nullptr); });
  EXPECT_EQ(check(assembled(with_null, sign(with_null.tbs))), not_issued);

  // A signature said to be a bit short. OpenSSL clears that bit, so one that is clear already.
  auto even = sign(whole.tbs);
  while (even.back() & 0x01) even = sign(whole.tbs);
  EXPECT_EQ(check(assembled(whole, even)), "");
  EXPECT_EQ(check(assembled(whole, even, 1)), not_issued);

  // The TBSCertificate's length in BER's other forms: indefinite, and in five digits.
  const size_t header = 2 + (whole.tbs[1] & 0x7Fu);
  ASSERT_GE(whole.tbs[1], 0x80);
  const Bytes content(whole.tbs.begin() + static_cast<std::ptrdiff_t>(header), whole.tbs.end());
  Bytes indefinite{0x30, 0x80};
  append(indefinite, content);
  append(indefinite, {0, 0});
  EXPECT_EQ(check(assembled({indefinite, whole.algorithm}, sign(indefinite))), not_issued);
  Bytes long_length{0x30, 0x85, 0, 0, 0, static_cast<uint8_t>(content.size() >> 8), static_cast<uint8_t>(content.size())};
  append(long_length, content);
  EXPECT_EQ(check(assembled({long_length, whole.algorithm}, sign(long_length))), not_issued);
}

TEST(CryptoOpensslCertificates, ACertificateWhoseFieldsCannotBeReadIsRefused) {
  const Cluster cluster(alg::ml_dsa_65);
  const auto node = cluster.issue();
  const auto check = [&](const Parts& parts) {
    const auto certificate = assembled(parts, cluster.scheme.signer.sign(cluster.ca_key, parts.tbs));
    return cluster.certificates.check_node(cluster.scheme.verifier, certificate, cluster.ca, now_ms);
  };
  // A key of an algorithm nobody has.
  const auto unknown_key = parts_of(
      node, [](X509* x509) { X509_PUBKEY_set0_param(X509_get_X509_PUBKEY(x509), OBJ_txt2obj("1.3.6.1.4.1.55555.1", 1), V_ASN1_UNDEF, nullptr, nullptr, 0); });
  EXPECT_EQ(check(unknown_key), "the certificate's key is not the verifier's algorithm");
  // A time that is none, yet as long as one: OpenSSL itself refuses a shorter one as it parses.
  const auto no_time = parts_of(node, [](X509* x509) { ASN1_STRING_set(X509_getm_notAfter(x509), "some time next summer", -1); });
  EXPECT_EQ(check(no_time), "a certificate time that cannot be read");
}

TEST(CryptoOpensslCertificates, AnEcdsaSignatureThatIsNotDerIsRefused) {
  const Cluster cluster(alg::es256);
  const auto parts = parts_of(cluster.issue());
  EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, assembled(parts, {1, 2, 3}), cluster.ca, now_ms),
            "the certificate was not issued by this cluster's CA");
}

// A Signer whose algorithm X.509 has no identifier for in this adapter.
class UnknownSigner final : public Signer {
 public:
  AlgorithmId id() const noexcept override { return 0x1234; }
  size_t seed_size() const noexcept override { return 0; }
  Secret generate() const override { return Secret(); }
  Secret derive(const Secret&) const override { return Secret(); }
  Bytes public_key(const Secret&) const override { return _inner.public_key(_key); }
  Bytes sign(const Secret&, std::span<const uint8_t> message) const override { return _inner.sign(_key, message); }

 private:
  SystemEntropy _entropy;
  EvpSigner _inner{alg::ed25519, _entropy};
  Secret _key = _inner.generate();
};

TEST(CryptoOpensslCertificates, RefusesWhatCannotBeIssued) {
  Cluster cluster(alg::ml_dsa_65);
  const auto& certificates = cluster.certificates;
  const auto& signer = cluster.scheme.signer;
  const auto node_public = signer.public_key(cluster.node_key);
  // A key that is not the CA certificate's.
  EXPECT_THROW(certificates.issue_node(signer, cluster.node_key, cluster.ca, cluster.node, node_public, 1, year), std::invalid_argument);
  // A certificate that is not a CA's.
  const auto node = cluster.issue();
  EXPECT_THROW(certificates.issue_node(signer, cluster.node_key, node, cluster.node, node_public, 1, year), std::invalid_argument);
  // A node key that is no SubjectPublicKeyInfo, or one with trailing bytes.
  EXPECT_THROW(certificates.issue_node(signer, cluster.ca_key, cluster.ca, cluster.node, Bytes{1, 2, 3}, 1, year), std::invalid_argument);
  auto trailing = node_public;
  trailing.push_back(0);
  EXPECT_THROW(certificates.issue_node(signer, cluster.ca_key, cluster.ca, cluster.node, trailing, 1, year), std::invalid_argument);
  EXPECT_THROW(certificates.issue_node(signer, cluster.ca_key, cluster.ca, cluster.node, Bytes{}, 1, year), std::invalid_argument);
  // A key that parses and that no signature made here goes with: one that signs nothing, and RSA.
  for (const auto& other : {Key(EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519"), EVP_PKEY_free), Key(EVP_RSA_gen(2048), EVP_PKEY_free)}) {
    ASSERT_TRUE(other);
    unsigned char* der = nullptr;
    const int size = i2d_PUBKEY(other.get(), &der);
    ASSERT_GT(size, 0);
    const Bytes refused(der, der + size);
    OPENSSL_free(der);
    EXPECT_THROW(certificates.issue_node(signer, cluster.ca_key, cluster.ca, cluster.node, refused, 1, year), std::invalid_argument);
  }
  // A validity that ends before it starts.
  EXPECT_THROW(certificates.make_ca(signer, cluster.ca_key, "ca", {now_ms, std::chrono::hours(-1)}), std::invalid_argument);
  // An IP name that is not an address.
  EXPECT_THROW(certificates.self_signed(signer, cluster.node_key, "s", {{AltName::Kind::ip, "not an address"}}, 1, year), std::invalid_argument);
  // A signer of an algorithm the adapter has no X.509 identifier for.
  EXPECT_THROW(certificates.make_ca(UnknownSigner(), Secret(), "ca", year), std::invalid_argument);
  // A verifier likewise: refused, not thrown.
  class UnknownVerifier final : public Verifier {
   public:
    AlgorithmId id() const noexcept override { return 0x1234; }
    bool verify(std::span<const uint8_t>, std::span<const uint8_t>, std::span<const uint8_t>) const noexcept override { return true; }
  };
  EXPECT_EQ(certificates.check_node(UnknownVerifier(), node, cluster.ca, now_ms), "the verifier's algorithm has no X.509 identifier here");
  EXPECT_FALSE(certificates.verify_revocation(UnknownVerifier(), certificates.revoke(signer, cluster.ca_key, cluster.node, 0, now_ms, ""), cluster.ca));
}

// The 0.16.0 design, section 3: a listener's leaf, signed by the cluster CA for a service's TLS port,
// so the stack's own clients trust the cluster CA and no outside one.
const std::vector<AltName> listener_names{{AltName::Kind::dns, "admin.example.net"}, {AltName::Kind::ip, "192.0.2.9"}};

Certificate listener_leaf(const Cluster& cluster, uint64_t serial) {
  return cluster.certificates.issue_listener(cluster.scheme.signer, cluster.ca_key, cluster.ca, cluster.scheme.signer.public_key(cluster.node_key), "admin",
                                             listener_names, serial, year);
}

TEST(CryptoOpensslCertificates, IssuesAListenerCertificateItsCaSigns) {
  const Cluster cluster(alg::ml_dsa_65);
  const auto leaf = listener_leaf(cluster, 77);
  EXPECT_FALSE(leaf.is_ca());
  EXPECT_FALSE(leaf.node_id());
  EXPECT_EQ(leaf.subject(), "CN=admin");
  EXPECT_EQ(leaf.serial(), 77u);
  EXPECT_EQ(leaf.public_key(), cluster.scheme.signer.public_key(cluster.node_key));
  EXPECT_EQ(signature_nid(leaf), NID_ML_DSA_65);
  EXPECT_TRUE(openssl_verifies(leaf, cluster.ca.public_key()));
  EXPECT_EQ(X509_check_issued(cluster.ca.native_handle(), leaf.native_handle()), X509_V_OK);
  EXPECT_EQ(leaf.alt_names(), listener_names);
  EXPECT_EQ(X509_check_host(leaf.native_handle(), "admin.example.net", 0, 0, nullptr), 1);
  EXPECT_EQ(X509_check_host(leaf.native_handle(), "other.example.net", 0, 0, nullptr), 0);
  EXPECT_EQ(X509_check_ip_asc(leaf.native_handle(), "192.0.2.9", 0), 1);
  EXPECT_EQ(X509_get_key_usage(leaf.native_handle()), static_cast<uint32_t>(KU_DIGITAL_SIGNATURE));
  EXPECT_EQ(X509_get_extended_key_usage(leaf.native_handle()), static_cast<uint32_t>(XKU_SSL_SERVER));
  auto* constraints = static_cast<BASIC_CONSTRAINTS*>(X509_get_ext_d2i(leaf.native_handle(), NID_basic_constraints, nullptr, nullptr));
  ASSERT_NE(constraints, nullptr);
  EXPECT_FALSE(constraints->ca);
  BASIC_CONSTRAINTS_free(constraints);
  ASSERT_NE(X509_get0_authority_key_id(leaf.native_handle()), nullptr);
  EXPECT_EQ(octets(X509_get0_authority_key_id(leaf.native_handle())), octets(X509_get0_subject_key_id(cluster.ca.native_handle())));
  EXPECT_EQ(octets(X509_get0_subject_key_id(leaf.native_handle())), rfc7093_key_id(leaf));
  // It is no node's certificate.
  EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, leaf, cluster.ca, now_ms), "the certificate names no node");
}

TEST(CryptoOpensslCertificates, RefusesWhatCannotBeIssuedAsAListener) {
  const Cluster cluster(alg::ml_dsa_65);
  const auto& certificates = cluster.certificates;
  const auto& signer = cluster.scheme.signer;
  const auto key = signer.public_key(cluster.node_key);
  // Serial zero, which a listener revocation cannot name.
  EXPECT_THROW(certificates.issue_listener(signer, cluster.ca_key, cluster.ca, key, "admin", listener_names, 0, year), std::invalid_argument);
  // No names: a leaf no client could check.
  EXPECT_THROW(certificates.issue_listener(signer, cluster.ca_key, cluster.ca, key, "admin", {}, 1, year), std::invalid_argument);
  // A certificate that is not a CA's, and a key that is not the CA's.
  EXPECT_THROW(certificates.issue_listener(signer, cluster.ca_key, cluster.issue(), key, "admin", listener_names, 1, year), std::invalid_argument);
  EXPECT_THROW(certificates.issue_listener(signer, cluster.node_key, cluster.ca, key, "admin", listener_names, 1, year), std::invalid_argument);
  // An IP name that is not an address, and a key that is no SubjectPublicKeyInfo.
  EXPECT_THROW(certificates.issue_listener(signer, cluster.ca_key, cluster.ca, key, "admin", {{AltName::Kind::ip, "nowhere"}}, 1, year), std::invalid_argument);
  EXPECT_THROW(certificates.issue_listener(signer, cluster.ca_key, cluster.ca, Bytes{1, 2, 3}, "admin", listener_names, 1, year), std::invalid_argument);
  EXPECT_THROW(certificates.issue_listener(UnknownSigner(), Secret(), cluster.ca, key, "admin", listener_names, 1, year), std::invalid_argument);
}

// Condition (a): node zero names a listener's revocation, so it is never a node's id. Not issued,
// and not accepted when a certificate naming it is made some other way.
TEST(CryptoOpensslCertificates, NodeZeroIsNeitherIssuedNorAccepted) {
  const Cluster cluster(alg::ml_dsa_65);
  const NodeId zero;
  const auto key = cluster.scheme.signer.public_key(cluster.node_key);
  EXPECT_THROW(cluster.certificates.issue_node(cluster.scheme.signer, cluster.ca_key, cluster.ca, zero, key, 7, year), std::invalid_argument);
  const auto forged = test::forged_node_certificate(cluster.ca_key, cluster.ca, zero, key, 7, now_ms, std::chrono::hours(24));
  ASSERT_EQ(forged.node_id(), zero);
  ASSERT_TRUE(openssl_verifies(forged, cluster.ca.public_key()));
  EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, forged, cluster.ca, now_ms), "the certificate names node zero, which is no node");
  // The forger makes what the checks accept, so the refusal is zero's.
  const auto named = test::forged_node_certificate(cluster.ca_key, cluster.ca, cluster.node, key, 7, now_ms, std::chrono::hours(24));
  EXPECT_EQ(cluster.certificates.check_node(cluster.scheme.verifier, named, cluster.ca, now_ms), "");
}

TEST(CryptoOpensslCertificates, AListenerRevocationNamesASerial) {
  const Cluster cluster(alg::ml_dsa_65);
  EXPECT_THROW(cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, NodeId(), 0, now_ms, "every listener"), std::invalid_argument);
  const auto revocation = cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, NodeId(), 77, now_ms, "admin key lost");
  EXPECT_EQ(revocation.node, NodeId());
  EXPECT_EQ(revocation.serial, 77u);
  EXPECT_TRUE(cluster.certificates.verify_revocation(cluster.scheme.verifier, revocation, cluster.ca));
}

// Condition (c): the issuer check lives in covers() itself. Without the issuing CA a listener
// revocation matches nothing; with it, only that CA's leaf of that serial.
TEST(CryptoOpensslCertificates, AListenerRevocationCoversOnlyItsCasLeaf) {
  const Cluster cluster(alg::ml_dsa_65);
  const Cluster other(alg::ml_dsa_65);
  const auto leaf = listener_leaf(cluster, 77);
  const auto revocation = cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, NodeId(), 77, now_ms, "admin key lost");
  EXPECT_FALSE(revocation.covers(leaf));
  EXPECT_TRUE(revocation.covers(leaf, cluster.ca));
  // Another serial, another CA's leaf of the same serial and subject, a node's certificate of that
  // serial, the CA itself, and the leaf with its signature altered.
  EXPECT_FALSE(revocation.covers(listener_leaf(cluster, 78), cluster.ca));
  EXPECT_FALSE(revocation.covers(listener_leaf(other, 77), cluster.ca));
  EXPECT_FALSE(revocation.covers(cluster.issue(77), cluster.ca));
  const auto of_ca = cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, NodeId(), cluster.ca.serial(), now_ms, "x");
  EXPECT_FALSE(of_ca.covers(cluster.ca, cluster.ca));
  EXPECT_FALSE(revocation.covers(Certificate::from_der(flipped(leaf.der(), 10)), cluster.ca));
  // A node's revocation reads as before with the CA given, and never covers a listener's leaf.
  const auto node_revocation = cluster.certificates.revoke(cluster.scheme.signer, cluster.ca_key, cluster.node, 0, now_ms, "lost");
  EXPECT_TRUE(node_revocation.covers(cluster.issue(77), cluster.ca));
  EXPECT_FALSE(node_revocation.covers(leaf, cluster.ca));
}

}  // namespace
}  // namespace dannan::crypto
