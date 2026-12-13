//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Certificates and revocations (TODO/2026-11-04-identity.md, sections 1 and
// 3): a cluster CA (EC P-256, self-signed, CA:TRUE pathlen 0), node
// certificates it issues over a node's own key naming the node id in a
// subjectAltName URI, the checks a node certificate must pass, the cluster
// id from the CA's key, and revocations the CA signs.

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <string>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/identity/certificate.h"
#include "dannan/identity/durable_file.h"
#include "dannan/identity/revocations.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

using namespace std::chrono_literals;

constexpr uint64_t now = 1'800'000'000'000;  // 2027-01-15, the tests' clock
constexpr uint64_t day = 24ull * 3600 * 1000;

NodeId node(uint8_t n) {
  NodeId out;
  out.bytes.fill(n);
  return out;
}

TEST(Certificate, TheCaIsSelfSignedAndNamesTheCluster) {
  const auto ca = CertificateAuthority::create("test cluster", now);
  const auto& cert = ca.certificate();
  EXPECT_TRUE(cert.is_ca());
  EXPECT_FALSE(cert.node_id());
  EXPECT_EQ(cert.subject(), "CN=test cluster");
  EXPECT_LE(cert.not_before_unix_ms(), now);
  EXPECT_GT(cert.not_after_unix_ms(), now + 365 * day);
  EXPECT_EQ(cert.public_key(), ca.key().public_key());
}

TEST(Certificate, ANodeCertificateNamesItsNodeAndKey) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto key = SigningKey::generate(SigningAlgorithm::es256);
  const auto cert = ca.issue(node(7), key.public_key(), 42, now);
  EXPECT_FALSE(cert.is_ca());
  EXPECT_EQ(cert.node_id(), node(7));
  EXPECT_EQ(cert.serial(), 42u);
  EXPECT_EQ(cert.public_key(), key.public_key());
  EXPECT_EQ(cert.not_after_unix_ms() - cert.not_before_unix_ms(), 2 * 365 * day);
  EXPECT_EQ(check_node_certificate(cert, ca.certificate(), now), "");
}

TEST(Certificate, RoundTripsThroughDerAndPem) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto cert = ca.issue(node(1), SigningKey::generate(SigningAlgorithm::es256).public_key(), 9, now);
  EXPECT_EQ(Certificate::from_der(cert.der()).der(), cert.der());
  const auto pem = cert.pem();
  EXPECT_EQ(pem.rfind("-----BEGIN CERTIFICATE-----", 0), 0u);
  EXPECT_EQ(Certificate::from_pem(pem).der(), cert.der());
  EXPECT_EQ(Certificate::from_der(cert.der()).node_id(), node(1));
  EXPECT_THROW(Certificate::from_der(Bytes{1, 2, 3}), std::runtime_error);
  EXPECT_THROW(Certificate::from_pem("not a certificate"), std::runtime_error);
}

// What a node certificate must be: issued by this CA, within its validity
// at the receiver's clock, a leaf, and naming a node.
TEST(Certificate, ANodeCertificateIsCheckedAgainstTheCaAndTheClock) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto other = CertificateAuthority::create("c", now);
  const auto key = SigningKey::generate(SigningAlgorithm::es256).public_key();
  const auto cert = ca.issue(node(3), key, 1, now);
  EXPECT_NE(check_node_certificate(cert, other.certificate(), now), "");
  EXPECT_NE(check_node_certificate(other.issue(node(3), key, 1, now), ca.certificate(), now), "");
  EXPECT_NE(check_node_certificate(cert, ca.certificate(), now - day), "");            // not yet valid
  EXPECT_NE(check_node_certificate(cert, ca.certificate(), now + 3 * 365 * day), "");  // expired
  EXPECT_NE(check_node_certificate(ca.certificate(), ca.certificate(), now), "");      // a CA is no node
  const auto short_lived = ca.issue(node(3), key, 2, now, 24h);
  EXPECT_EQ(check_node_certificate(short_lived, ca.certificate(), now + day / 2), "");
  EXPECT_NE(check_node_certificate(short_lived, ca.certificate(), now + 2 * day), "");
  EXPECT_THROW(ca.issue(node(3), Bytes{1, 2, 3}, 3, now), std::runtime_error);
}

// A certificate made outside this library: `subject` signed by `issuer` with SHA-256,
// a CA or a leaf naming `named` in the subjectAltName URI a node certificate carries.
Certificate made(EVP_PKEY* subject, EVP_PKEY* issuer, bool ca, const NodeId& named, const Certificate* issuer_certificate = nullptr,
                 const EVP_MD* digest = EVP_sha256()) {
  X509* x509 = X509_new();
  X509_set_version(x509, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
  ASN1_TIME_set(X509_getm_notBefore(x509), static_cast<time_t>((now - day) / 1000));
  ASN1_TIME_set(X509_getm_notAfter(x509), static_cast<time_t>((now + 365 * day) / 1000));
  X509_NAME_add_entry_by_txt(X509_get_subject_name(x509), "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>("outside"), -1, -1, 0);
  X509_set_issuer_name(x509, X509_get_subject_name(issuer_certificate ? issuer_certificate->native_handle() : x509));
  X509_set_pubkey(x509, subject);
  X509V3_CTX context;
  X509V3_set_ctx(&context, x509, x509, nullptr, nullptr, 0);
  const std::string san = "URI:dannan:node:" + to_string(named);
  X509_EXTENSION* extension = ca ? X509V3_EXT_conf_nid(nullptr, &context, NID_basic_constraints, "critical,CA:TRUE,pathlen:0")
                                 : X509V3_EXT_conf_nid(nullptr, &context, NID_subject_alt_name, san.c_str());
  X509_add_ext(x509, extension, -1);
  X509_EXTENSION_free(extension);
  const bool signed_ok = X509_sign(x509, issuer, EVP_PKEY_is_a(issuer, "ED25519") ? nullptr : digest) > 0;
  const auto der = [&] {
    Bytes out(static_cast<size_t>(i2d_X509(x509, nullptr)));
    unsigned char* cursor = out.data();
    i2d_X509(x509, &cursor);
    return out;
  }();
  X509_free(x509);
  if (!signed_ok) throw std::runtime_error("the test could not sign its certificate");
  return Certificate::from_der(der);
}

// The cluster's trust is ES256 or Ed25519 at both ends: a CA of another key (RSA, made
// outside this library) could sign no revocation verify_revocation accepts, so it is no
// cluster's CA, and a node key of another kind is no node's.
TEST(Certificate, OnlyEs256AndEd25519KeysAreTheClustersTrust) {
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> rsa(EVP_RSA_gen(2048), EVP_PKEY_free);
  ASSERT_TRUE(rsa);
  const auto node_key = SigningKey::generate(SigningAlgorithm::es256);
  const auto rsa_ca = made(rsa.get(), rsa.get(), true, node(1));
  ASSERT_TRUE(rsa_ca.is_ca());
  const auto under_rsa = made(node_key.native_handle(), rsa.get(), false, node(2), &rsa_ca);
  ASSERT_EQ(under_rsa.node_id(), node(2));
  EXPECT_EQ(check_node_certificate(under_rsa, rsa_ca, now), "the CA's key is neither ES256 nor Ed25519");
  EXPECT_FALSE(verify_revocation(Revocation{node(2), 0, now, "x", {}}, rsa_ca));
  // An ES256 CA's leaf over an RSA key.
  const auto ca = CertificateAuthority::create("c", now);
  const auto rsa_leaf = made(rsa.get(), ca.key().native_handle(), false, node(3), &ca.certificate());
  EXPECT_EQ(check_node_certificate(rsa_leaf, ca.certificate(), now), "the certificate's key is neither ES256 nor Ed25519");
  // The same made by hand over an ES256 key passes, so the refusals are the keys'.
  EXPECT_EQ(check_node_certificate(made(node_key.native_handle(), ca.key().native_handle(), false, node(3), &ca.certificate()), ca.certificate(), now), "");
  const auto ed_ca = CertificateAuthority::create("c", now, SigningKey::generate(SigningAlgorithm::ed25519));
  EXPECT_EQ(check_node_certificate(ed_ca.issue(node(4), node_key.public_key(), 1, now), ed_ca.certificate(), now), "");
  // free_of_rsa, as TLS uses it: an RSA key or an RSA signature, either, is RSA.
  EXPECT_FALSE(free_of_rsa(rsa_ca.native_handle()));
  EXPECT_FALSE(free_of_rsa(under_rsa.native_handle()));
  EXPECT_FALSE(free_of_rsa(rsa_leaf.native_handle()));
  EXPECT_FALSE(free_of_rsa(nullptr));
  EXPECT_TRUE(free_of_rsa(ca.certificate().native_handle()));
  EXPECT_TRUE(free_of_rsa(ed_ca.certificate().native_handle()));
  EXPECT_TRUE(free_of_rsa(ed_ca.issue(node(5), node_key.public_key(), 2, now).native_handle()));
}

// Aonbharr's finding of 2026-12-11: an ML-DSA certificate was refused as RSA. What is refused is
// named for what it is, and RSA only where there is RSA.
TEST(Certificate, ARefusedAlgorithmIsNamedForWhatItIs) {
  using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
  const Key rsa(EVP_RSA_gen(2048), EVP_PKEY_free);
  const Key agreement(EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519"), EVP_PKEY_free);
  const Key sm2(EVP_PKEY_Q_keygen(nullptr, nullptr, "SM2"), EVP_PKEY_free);
  ASSERT_TRUE(rsa && agreement && sm2);
  const auto key = SigningKey::generate(SigningAlgorithm::es256);
  const auto ca = CertificateAuthority::create("c", now);
  EXPECT_EQ(refused_algorithm(ca.certificate().native_handle()), "");
  EXPECT_EQ(refused_algorithm(nullptr), "no certificate");
  const auto over_rsa = made(rsa.get(), ca.key().native_handle(), false, node(2), &ca.certificate());
  EXPECT_EQ(refused_algorithm(over_rsa.native_handle()), "an RSA key, which the stack takes from no one");
  const auto by_rsa = made(key.native_handle(), rsa.get(), false, node(3));
  EXPECT_EQ(refused_algorithm(by_rsa.native_handle()), "an RSA signature, which the stack takes from no one");
  const std::string unlisted = ", which is not on the list the stack takes (EC, Ed25519, Ed448, ML-DSA, SLH-DSA)";
  const auto over_agreement = made(agreement.get(), ca.key().native_handle(), false, node(4), &ca.certificate());
  EXPECT_FALSE(free_of_rsa(over_agreement.native_handle()));
  EXPECT_EQ(refused_algorithm(over_agreement.native_handle()), "a key of X25519" + unlisted);
  const auto by_sm2 = made(key.native_handle(), sm2.get(), false, node(5), nullptr, EVP_sm3());
  EXPECT_FALSE(free_of_rsa(by_sm2.native_handle()));
  EXPECT_EQ(refused_algorithm(by_sm2.native_handle()), "a signature by SM2-SM3" + unlisted);
}

// The CA's key and certificate come back together; a key that is not the
// certificate's is refused.
TEST(Certificate, ACaIsLoadedFromItsKeyAndCertificate) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto loaded = CertificateAuthority(SigningKey::from_pkcs8(ca.key().to_pkcs8().reveal()), Certificate::from_der(ca.certificate().der()));
  const auto cert = loaded.issue(node(4), SigningKey::generate(SigningAlgorithm::es256).public_key(), 5, now);
  EXPECT_EQ(check_node_certificate(cert, ca.certificate(), now), "");
  EXPECT_THROW(CertificateAuthority(SigningKey::generate(SigningAlgorithm::es256), ca.certificate()), std::invalid_argument);
}

// A revocation the CA signs: its signature is checked against the CA, it
// covers the certificate it names (or every certificate of the node with
// serial zero), and it round-trips, alone and as a set.
TEST(Revocation, IsSignedByTheCaAndCoversWhatItNames) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto key = SigningKey::generate(SigningAlgorithm::es256).public_key();
  const auto first = ca.issue(node(5), key, 10, now);
  const auto second = ca.issue(node(5), key, 11, now);
  const auto one = ca.revoke(node(5), 10, now, "lost laptop");
  EXPECT_TRUE(verify_revocation(one, ca.certificate()));
  EXPECT_TRUE(one.covers(first));
  EXPECT_FALSE(one.covers(second));
  const auto all = ca.revoke(node(5), 0, now, "decommissioned");
  EXPECT_TRUE(all.covers(first) && all.covers(second));
  EXPECT_FALSE(all.covers(ca.issue(node(6), key, 12, now)));
  // Another CA's, or one altered, is not this cluster's revocation.
  EXPECT_FALSE(verify_revocation(CertificateAuthority::create("c", now).revoke(node(5), 10, now, "x"), ca.certificate()));
  auto altered = one;
  altered.serial = 11;
  EXPECT_FALSE(verify_revocation(altered, ca.certificate()));
  const auto set = decode_revocations(encode_revocations({one, all}));
  ASSERT_EQ(set.size(), 2u);
  EXPECT_EQ(set[0], one);
  EXPECT_TRUE(verify_revocation(set[1], ca.certificate()));
  auto bad = encode_revocations({one});
  bad[0] = 'X';
  EXPECT_THROW(decode_revocations(bad), net::DecodeError);
}

// The set is DNNREV02 (0.15.0): its signatures run to 32 KiB, room for every signer the ports
// offer (SLH-DSA-SHA2-256s signs in 29792 bytes); DNNREV01, whose 512 bytes held no ML-DSA
// signature, is not read.
TEST(Revocation, TheSetIsVersionTwoAndHoldsEverySignerTheSuiteOffers) {
  Revocation largest;
  largest.node = node(5);
  largest.serial = 10;
  largest.revoked_unix_ms = now;
  largest.reason = "lost";
  largest.signature.assign(max_revocation_signature, 0x5a);
  const auto encoded = encode_revocations({largest});
  ASSERT_GE(encoded.size(), 8u);
  EXPECT_EQ(std::string(encoded.begin(), encoded.begin() + 8), "DNNREV02");
  const auto decoded = decode_revocations(encoded);
  ASSERT_EQ(decoded.size(), 1u);
  EXPECT_EQ(decoded[0], largest);
  auto over = largest;
  over.signature.push_back(0x5a);
  EXPECT_THROW(decode_revocations(encode_revocations({over})), net::DecodeError);
  auto version1 = encode_revocations({});
  version1[7] = '1';
  EXPECT_THROW(decode_revocations(version1), net::DecodeError);
}

// The kept classical CA keeps node zero for listener revocations as the ports do (the 0.16.0
// design, section 3): it issues no certificate naming zero, nor a revocation of zero with no serial.
TEST(CertificateAuthority, NodeZeroIsNoNodesId) {
  const auto ca = CertificateAuthority::create("c", now);
  const auto key = SigningKey::generate(SigningAlgorithm::es256);
  EXPECT_THROW(ca.issue(NodeId(), key.public_key(), 1, now), std::invalid_argument);
  EXPECT_THROW(ca.revoke(NodeId(), 0, now, "every listener"), std::invalid_argument);
  EXPECT_EQ(ca.revoke(NodeId(), 4, now, "a listener").serial, 4u);
}

// A node's revocations, checked through the Certificates and Verifier ports: only the CA's are
// kept, each once; they survive a restart; a file holding a forged one is refused rather than
// half read.
struct PortCa {
  crypto::openssl::SystemEntropy entropy;
  crypto::openssl::EvpSigner signer;
  crypto::openssl::EvpVerifier verifier;
  crypto::openssl::X509Certificates certificates;
  crypto::Secret key;
  Certificate certificate;
  explicit PortCa(crypto::AlgorithmId id)
      : signer(id, entropy), verifier(id), key(signer.generate()), certificate(certificates.make_ca(signer, key, "c", {now, std::chrono::hours(24 * 365)})) {}
  Revocation revoke(const NodeId& node, uint64_t serial, std::string reason) const {
    return certificates.revoke(signer, key, node, serial, now, std::move(reason));
  }
  Certificate issue(const NodeId& node, uint64_t serial) const {
    const auto node_key = signer.generate();
    return certificates.issue_node(signer, key, certificate, node, signer.public_key(node_key), serial, {now, std::chrono::hours(24)});
  }
};

TEST(RevocationStore, KeepsTheCasOnlyAndPersists) {
  test::TempDir dir;
  // ML-DSA-65, the cluster's CA: its 3309-byte signatures persist in DNNREV02.
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  const PortCa other(crypto::algorithm::ml_dsa_65);
  const auto cert = ca.issue(node(8), 3);
  storage::PosixFileSystem files;
  const auto path = dir.path() / "identity" / "revocations";
  {
    RevocationStore store(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path));
    EXPECT_FALSE(store.revoked(cert));
    const auto revocation = ca.revoke(node(8), 3, "lost");
    const auto kept = store.add({revocation, other.revoke(node(9), 0, "forged"), revocation});
    ASSERT_EQ(kept.size(), 1u);
    EXPECT_TRUE(store.revoked(cert));
    EXPECT_TRUE(store.add({revocation}).empty());
  }
  RevocationStore reloaded(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path));
  EXPECT_TRUE(reloaded.revoked(cert));
  EXPECT_EQ(reloaded.all().size(), 1u);
  // Another cluster's store refuses this file outright.
  EXPECT_THROW(RevocationStore(other.certificates, other.verifier, other.certificate, storage::Location(files, path)), std::runtime_error);
}

// Without a location the store keeps its revocations in memory and writes nothing.
TEST(RevocationStore, WithoutALocationPersistsNothing) {
  test::TempDir dir;
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  RevocationStore store(ca.certificates, ca.verifier, ca.certificate);
  EXPECT_EQ(store.add({ca.revoke(node(8), 3, "lost")}).size(), 1u);
  EXPECT_TRUE(store.revoked(ca.issue(node(8), 3)));
  EXPECT_TRUE(std::filesystem::is_empty(dir.path()));
}

// A listener's leaf (node zero and its serial, the 0.16.0 design, section 3) is revoked in the store
// only when it is the store's CA's: another CA's leaf of the same serial is not.
TEST(RevocationStore, RevokesAListenerLeafOfItsOwnCaOnly) {
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  const PortCa other(crypto::algorithm::ml_dsa_65);
  const auto leaf_of = [](const PortCa& issuer, uint64_t serial) {
    return issuer.certificates.issue_listener(issuer.signer, issuer.key, issuer.certificate, issuer.signer.public_key(issuer.signer.generate()), "admin",
                                              {{AltName::Kind::dns, "admin.example.net"}}, serial, {now, std::chrono::hours(24)});
  };
  RevocationStore store(ca.certificates, ca.verifier, ca.certificate);
  ASSERT_EQ(store.add({ca.revoke(NodeId(), 5, "admin key lost")}).size(), 1u);
  EXPECT_TRUE(store.revoked(leaf_of(ca, 5)));
  EXPECT_FALSE(store.revoked(leaf_of(ca, 6)));
  EXPECT_FALSE(store.revoked(leaf_of(other, 5)));
  EXPECT_FALSE(store.revoked(ca.issue(node(8), 5)));
}

// Condition (d): a tool names its revocations file, and a file named that is absent is refused like
// one that cannot be read, when the caller asks; a node's store takes an absent file as none.
TEST(RevocationStore, AnAbsentFileIsRefusedWhenTheCallerSaysSo) {
  test::TempDir dir;
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  storage::PosixFileSystem files;
  const auto path = dir.path() / "revocations";
  EXPECT_NO_THROW(RevocationStore(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path)));
  try {
    RevocationStore refused(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path), RevocationStore::Absent::refused);
    ADD_FAILURE() << "a store opened over a file that is not there";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find(path.string()), std::string::npos) << error.what();
  }
  const auto encoded = encode_revocations({ca.revoke(NodeId(), 5, "lost")});
  durable_create_file(path, std::string_view(reinterpret_cast<const char*>(encoded.data()), encoded.size()), files);
  EXPECT_EQ(RevocationStore(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path), RevocationStore::Absent::refused).all().size(), 1u);
}

// A file that is there but cannot be read refuses the store, naming the path, rather than being
// taken as no revocations: a revoked node would be let back in.
TEST(RevocationStore, AFileThatCannotBeReadIsRefused) {
  test::TempDir dir;
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const auto path = dir.path() / "revocations";
  {
    RevocationStore store(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path));
    ASSERT_EQ(store.add({ca.revoke(node(8), 3, "lost")}).size(), 1u);
  }
  files.arm({path, storage::opening_to_read, EIO});
  try {
    RevocationStore refused(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path));
    ADD_FAILURE() << "a store opened over a file it could not read";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find(path.string()), std::string::npos) << error.what();
  }
}

// A revocation the kept identity code signed (its version 1 label), under the very same CA key,
// is not one the ports accept: the store checks through the port, and a file holding one is
// refused.
TEST(RevocationStore, RefusesARevocationSignedUnderTheVersion1Label) {
  test::TempDir dir;
  const PortCa ca(crypto::algorithm::es256);
  const CertificateAuthority classical(SigningKey::from_pkcs8(ca.key.reveal()), ca.certificate);
  const auto v1 = classical.revoke(node(8), 3, now, "lost");
  ASSERT_TRUE(verify_revocation(v1, ca.certificate));
  storage::PosixFileSystem files;
  const auto path = dir.path() / "revocations";
  RevocationStore store(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path));
  EXPECT_TRUE(store.add({v1}).empty());
  EXPECT_FALSE(store.revoked(ca.issue(node(8), 3)));
  const auto encoded = encode_revocations({v1});
  durable_create_file(path, std::string_view(reinterpret_cast<const char*>(encoded.data()), encoded.size()), files);
  EXPECT_THROW(RevocationStore(ca.certificates, ca.verifier, ca.certificate, storage::Location(files, path)), std::runtime_error);
}

// Every signer the ports offer is free of RSA (0.15.0): a CA and a node certificate over ML-DSA or
// SLH-DSA pass as TLS checks them.
TEST(Certificate, PostQuantumCertificatesAreFreeOfRsa) {
  namespace alg = crypto::algorithm;
  for (const auto id : {alg::ml_dsa_44, alg::ml_dsa_65, alg::ml_dsa_87, alg::slh_dsa_sha2_128s, alg::slh_dsa_sha2_256s}) {
    SCOPED_TRACE(id);
    const PortCa ca(id);
    EXPECT_TRUE(free_of_rsa(ca.certificate.native_handle()));
    EXPECT_TRUE(free_of_rsa(ca.issue(node(1), 1).native_handle()));
  }
}

// A fingerprint is the Suite's 48-byte digest of the DER (SHA-384 in the stack's Suite); a hash
// of another size makes none.
TEST(Certificate, TheFingerprintIsTheSuitesDigestOfTheDer) {
  const crypto::openssl::EvpHash sha384(crypto::algorithm::sha384);
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  const auto print = ca.certificate.fingerprint(sha384);
  const auto expected = sha384.digest(ca.certificate.der());
  EXPECT_TRUE(std::equal(print.bytes.begin(), print.bytes.end(), expected.begin(), expected.end()));
  EXPECT_NE(print, ca.issue(node(1), 1).fingerprint(sha384));
  const crypto::openssl::EvpHash sha256(crypto::algorithm::sha256);
  EXPECT_THROW((void)ca.certificate.fingerprint(sha256), std::invalid_argument);
}

// The cluster's id is the first 16 bytes of the Suite's hash (SHA-384) of the CA's key: what
// dannan-ca prints is what the handshake proves (the maintainer, 2026-12-07).
TEST(Certificate, TheClusterIdIsTheSuitesHashOfTheCasKey) {
  const crypto::openssl::EvpHash sha384(crypto::algorithm::sha384);
  const PortCa ca(crypto::algorithm::ml_dsa_65);
  const auto digest = sha384.digest(ca.certificate.public_key());
  const auto id = cluster_id_of(ca.certificate, sha384);
  EXPECT_TRUE(std::equal(id.begin(), id.end(), digest.begin(), digest.begin() + 16));
  EXPECT_NE(id, cluster_id_of(PortCa(crypto::algorithm::ml_dsa_65).certificate, sha384));
  // A digest shorter than the id makes none.
  struct Short final : crypto::Hash {
    crypto::AlgorithmId id() const noexcept override { return crypto::algorithm::sha256; }
    size_t size() const noexcept override { return 8; }
    crypto::Bytes digest(std::span<const uint8_t>) const override { return crypto::Bytes(8); }
    std::unique_ptr<crypto::HashState> begin() const override { return nullptr; }
  } short_hash;
  EXPECT_THROW((void)cluster_id_of(ca.certificate, short_hash), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::identity
