//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The TLS policy taken from the Suite (TODO/2026-12-06-crypto-ports.md, "TLS (listen/)"), both
// ends. The maintainer, 2026-12-06: "You shall not weaken PCE for brevity or compatibility", "You
// shall accept non PCE for external systems only", and "Each time external secuity is relaxed for
// compatibility, it shall be logged WARN, and there shall be config to reject it"; 2026-12-07, on
// a classical certificate: "WARN per connection".

#include <gtest/gtest.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/contract/time_source.h"
#include "dannan/crypto/relaxation.h"
#include "dannan/identity/certificate.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/connector.h"
#include "dannan/listen/listener.h"
#include "dannan/listen/stream.h"
#include "dannan/status/log.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "dannan/test/fixtures/tls_tuning.h"

namespace dannan::listen {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using status::LogLevel;

constexpr const char* hybrid = "X25519MLKEM768";
constexpr const char* mldsa = "mldsa65";

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds bound = 10s) {
  const auto until = std::chrono::steady_clock::now() + bound;
  while (std::chrono::steady_clock::now() < until) {
    if (condition()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

struct Io {
  // The root's clock, handed in (the overloads without one go in step 4).
  contract::SteadyTimeSource time;
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  Io() {
    for (int i = 0; i < 2; ++i) threads.emplace_back([this] { context.run(); });
  }
  ~Io() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

using Key = std::shared_ptr<EVP_PKEY>;

// "ML-DSA-65", "EC" (P-256) or "RSA" (2048 bits, to be refused).
Key key_of(const std::string& type) {
  EVP_PKEY* key = type == "EC"    ? EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256")
                  : type == "RSA" ? EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", static_cast<size_t>(2048))
                                  : EVP_PKEY_Q_keygen(nullptr, nullptr, type.c_str());
  if (!key) throw std::runtime_error("cannot generate " + type);
  return Key(key, EVP_PKEY_free);
}

std::string pem_of_key(EVP_PKEY* key) {
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), BIO_free);
  PEM_write_bio_PrivateKey(bio.get(), key, nullptr, nullptr, 0, nullptr, nullptr);
  char* data = nullptr;
  const auto size = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<size_t>(size));
}

// A CA and its leaves, all of one key type, as an operator's tool would make them.
struct Pki {
  test::TempDir dir;
  std::string type;
  Key ca_key;
  std::shared_ptr<X509> ca;
  std::string ca_pem;

  explicit Pki(std::string key_type) : type(std::move(key_type)), ca_key(key_of(type)) {
    ca = make(ca_key.get(), nullptr, true, {});
    ca_pem = pem(ca.get());
    write("ca.pem", ca_pem);
  }

  std::shared_ptr<X509> make(EVP_PKEY* subject, X509* issuer, bool is_ca, const std::string& san) {
    std::shared_ptr<X509> certificate(X509_new(), X509_free);
    X509_set_version(certificate.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), is_ca ? 1 : 2);
    X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -60);
    X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 3600);
    X509_NAME_add_entry_by_txt(X509_get_subject_name(certificate.get()), "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char*>(is_ca ? "policy ca" : "policy leaf"), -1, -1, 0);
    X509* signer = issuer ? issuer : certificate.get();
    X509_set_issuer_name(certificate.get(), X509_get_subject_name(signer));
    X509_set_pubkey(certificate.get(), subject);
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, signer, certificate.get(), nullptr, nullptr, 0);
    X509_EXTENSION* extension = is_ca ? X509V3_EXT_conf_nid(nullptr, &context, NID_basic_constraints, "critical,CA:TRUE")
                                      : X509V3_EXT_conf_nid(nullptr, &context, NID_subject_alt_name, san.c_str());
    X509_add_ext(certificate.get(), extension, -1);
    X509_EXTENSION_free(extension);
    // ML-DSA signs the whole message: no digest is named.
    X509_sign(certificate.get(), ca_key.get(), type == "EC" || type == "RSA" ? EVP_sha256() : nullptr);
    return certificate;
  }

  static std::string pem(X509* certificate) {
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), BIO_free);
    PEM_write_bio_X509(bio.get(), certificate);
    char* data = nullptr;
    const auto size = BIO_get_mem_data(bio.get(), &data);
    return std::string(data, static_cast<size_t>(size));
  }

  std::filesystem::path write(const std::string& name, const std::string& text) {
    std::ofstream(dir.path() / name) << text;
    return dir.path() / name;
  }

  // A leaf naming 127.0.0.1, its chain (leaf first) and key written as `name`.crt and `name`.key,
  // over what was there.
  struct Issued {
    std::shared_ptr<X509> leaf;
    std::filesystem::path chain;
    std::filesystem::path key;
  };
  Issued issue(const std::string& name) {
    const auto key = key_of(type);
    auto certificate = make(key.get(), ca.get(), false, "IP:127.0.0.1");
    const auto chain = write(name + ".crt", pem(certificate.get()) + ca_pem);
    const auto key_path = write(name + ".key", pem_of_key(key.get()));
    return {std::move(certificate), chain, key_path};
  }

  // A leaf as issue() makes it, with the CA as the client bundle.
  std::shared_ptr<Certificates> leaf(const std::string& name) {
    const auto issued = issue(name);
    return std::make_shared<Certificates>(CertificatePaths{.chain = issued.chain, .key = issued.key, .client_ca = dir.path() / "ca.pem"});
  }

  std::shared_ptr<ClientTrust> trust() const { return std::make_shared<ClientTrust>(dir.path() / "ca.pem"); }
};

// What every context is given by the root: the Suite's lists, nothing classical.
TlsTuning suite_tuning() {
  TlsTuning tuning;
  tuning.groups = hybrid;
  tuning.signature_algorithms = mldsa;
  return tuning;
}

crypto::Relaxation relaxation(std::string name, std::string allows, bool refuse = false) { return {std::move(name), std::move(allows), refuse}; }

struct Served {
  std::mutex mutex;
  std::vector<std::shared_ptr<Stream>> streams;
  StreamListener::Accepted handler() {
    return [this](std::shared_ptr<Stream> stream) {
      std::lock_guard lock(mutex);
      streams.push_back(std::move(stream));
    };
  }
  std::shared_ptr<Stream> at(size_t i) {
    std::lock_guard lock(mutex);
    return i < streams.size() ? streams[i] : nullptr;
  }
  size_t count() {
    std::lock_guard lock(mutex);
    return streams.size();
  }
};

// A listener on 127.0.0.1 under `certificates` and `tuning`, TLS 1.3 by default.
struct Server {
  Served served;
  StreamListener listener;
  Server(Io& io, std::shared_ptr<Certificates> certificates, TlsTuning tuning, TlsVersion minimum = TlsVersion::tls13)
      : listener(io.context, config(std::move(certificates), std::move(tuning), minimum), &io.time) {
    listener.start(io.context.get_executor(), served.handler());
  }
  static ListenerConfig config(std::shared_ptr<Certificates> certificates, TlsTuning tuning, TlsVersion minimum) {
    ListenerConfig out;
    out.name = "policy";
    out.host = "127.0.0.1";
    out.certificates = std::move(certificates);
    out.tls.minimum = minimum;
    out.tls.tuning = std::move(tuning);
    return out;
  }
  ~Server() { listener.stop(); }
};

struct Connected {
  std::shared_ptr<Stream> stream;
  std::string why;
};

Connected connect(StreamConnector& connector, Io& io, uint16_t port, ClientTls tls) {
  auto told = std::make_shared<std::promise<Connected>>();
  connector.connect(io.context.get_executor(), "127.0.0.1", port, std::move(tls), 10s,
                    [told](std::shared_ptr<Stream> stream, std::string why) { told->set_value({std::move(stream), std::move(why)}); });
  auto future = told->get_future();
  if (future.wait_for(30s) != std::future_status::ready) return {nullptr, "not told"};
  return future.get();
}

ClientTls client_tls(const Pki& pki, TlsTuning tuning) {
  ClientTls tls;
  tls.trust = pki.trust();
  tls.tuning = std::move(tuning);
  return tls;
}

ConnectorConfig connector_config() {
  ConnectorConfig config;
  config.name = "out";
  return config;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// A sink whose writes fail, as a full disk would.
class FailingSink final : public status::LogSink {
 public:
  bool enabled(LogLevel) const noexcept override { return true; }
  void write(LogLevel, std::string_view, std::string_view) override { throw std::runtime_error("the log cannot be written"); }
};

// Between our own ends: ML-DSA-65 certificates under an ML-DSA-65 CA, the hybrid group, the
// Suite's lists alone. The handshake comes out post-quantum, the stream names its group on both
// ends, and nothing is logged.
TEST(TlsPolicy, AnMlDsaListenerMeetsAnMlDsaClientOverTheHybridGroup) {
  Io io;
  Pki pki("ML-DSA-65");
  Server server(io, pki.leaf("server"), suite_tuning());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  const auto out = connect(connector, io, server.listener.port(), client_tls(pki, suite_tuning()));
  ASSERT_TRUE(out.stream) << out.why;
  EXPECT_EQ(out.stream->group(), hybrid);
  ASSERT_TRUE(eventually([&] { return server.served.count() == 1; }));
  EXPECT_EQ(server.served.at(0)->group(), hybrid);
  ASSERT_TRUE(out.stream->peer_certificate());
  EXPECT_TRUE(out.stream->peer_certificate()->verified);
  connector.close_all();
}

// The 0.16.0 design, section 3: a stack client asks the revocation check it was given about the
// server's leaf once the chain is trusted. A revoked leaf is refused, naming its serial; a check
// that cannot answer refuses too, saying why; with no check the leaf is taken.
TEST(TlsPolicy, AClientRefusesARevokedServerCertificate) {
  Io io;
  Pki pki("ML-DSA-65");
  Server server(io, pki.leaf("server"), suite_tuning());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  std::vector<uint64_t> asked;
  auto tls = client_tls(pki, suite_tuning());
  tls.revoked = [&](const identity::Certificate& leaf) {
    asked.push_back(leaf.serial());
    return false;
  };
  const auto taken = connect(connector, io, server.listener.port(), tls);
  ASSERT_TRUE(taken.stream) << taken.why;
  EXPECT_EQ(asked, std::vector<uint64_t>{2});
  tls.revoked = [](const identity::Certificate& leaf) { return leaf.serial() == 2; };
  const auto revoked = connect(connector, io, server.listener.port(), tls);
  EXPECT_FALSE(revoked.stream);
  EXPECT_TRUE(contains(revoked.why, "the server's certificate (serial 2) is revoked")) << revoked.why;
  tls.revoked = [](const identity::Certificate&) -> bool { throw std::runtime_error("the revocations file is gone"); };
  const auto unchecked = connect(connector, io, server.listener.port(), tls);
  EXPECT_FALSE(unchecked.stream);
  EXPECT_TRUE(contains(unchecked.why, "cannot check the server's certificate for revocation: the revocations file is gone")) << unchecked.why;
  EXPECT_TRUE(connect(connector, io, server.listener.port(), client_tls(pki, suite_tuning())).stream);
  connector.close_all();
}

// The Suite's lists have no default: a context given no groups, or no signature algorithms, is
// refused at its build, naming what is missing.
TEST(TlsPolicy, NoGroupsOrNoSignatureAlgorithmsIsRefusedAtTheBuild) {
  Io io;
  Pki pki("ML-DSA-65");
  Server server(io, pki.leaf("server"), suite_tuning());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  auto no_groups = suite_tuning();
  no_groups.groups.clear();
  const auto without_groups = connect(connector, io, server.listener.port(), client_tls(pki, no_groups));
  EXPECT_FALSE(without_groups.stream);
  EXPECT_TRUE(contains(without_groups.why, "groups")) << without_groups.why;
  auto no_signatures = suite_tuning();
  no_signatures.signature_algorithms.clear();
  const auto without_signatures = connect(connector, io, server.listener.port(), client_tls(pki, no_signatures));
  EXPECT_FALSE(without_signatures.stream);
  EXPECT_TRUE(contains(without_signatures.why, "signature algorithms")) << without_signatures.why;
  // And a listener given none does not start, saying what is missing.
  try {
    Server bare(io, pki.leaf("bare"), no_groups);
    ADD_FAILURE() << "a listener without groups started";
  } catch (const std::runtime_error& error) {
    EXPECT_TRUE(contains(error.what(), "groups")) << error.what();
  }
}

// A classical group in the list is a fallback offered: refused at the build without its
// Relaxation, naming the group; a classical signature algorithm likewise, without a Relaxation
// for a classical certificate at either end.
TEST(TlsPolicy, AClassicalListEntryNeedsItsRelaxation) {
  Io io;
  Pki pki("ML-DSA-65");
  Server server(io, pki.leaf("server"), suite_tuning());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  auto fallback = suite_tuning();
  fallback.groups = std::string(hybrid) + ":X25519";
  const auto group = connect(connector, io, server.listener.port(), client_tls(pki, fallback));
  EXPECT_FALSE(group.stream);
  EXPECT_TRUE(contains(group.why, "X25519") && contains(group.why, "classical")) << group.why;
  auto ecdsa = suite_tuning();
  ecdsa.signature_algorithms = std::string(mldsa) + ":ECDSA+SHA256";
  const auto signature = connect(connector, io, server.listener.port(), client_tls(pki, ecdsa));
  EXPECT_FALSE(signature.stream);
  EXPECT_TRUE(contains(signature.why, "ECDSA+SHA256") && contains(signature.why, "classical")) << signature.why;
  // A Relaxation needs a logger to WARN through.
  auto unlogged = fallback;
  unlogged.classical.groups = relaxation("test.groups", "a classical group");
  const auto silent = connect(connector, io, server.listener.port(), client_tls(pki, unlogged));
  EXPECT_FALSE(silent.stream);
  EXPECT_TRUE(contains(silent.why, "logger")) << silent.why;
  // ClientTls::allow_rsa is a classical peer: it needs the peer Relaxation.
  auto rsa = client_tls(pki, suite_tuning());
  rsa.allow_rsa = true;
  const auto allowed = connect(connector, io, server.listener.port(), rsa);
  EXPECT_FALSE(allowed.stream);
  EXPECT_TRUE(contains(allowed.why, "allow_rsa")) << allowed.why;
}

// With its Relaxation, a classical group is offered, and each connection that negotiates one
// WARNs at each end, naming the group and the peer; one that comes out hybrid logs nothing.
TEST(TlsPolicy, AClassicalGroupNegotiatedIsWarnedPerConnection) {
  Io io;
  Pki pki("ML-DSA-65");
  const auto server_log = std::make_shared<test::RecordingSink>();
  auto served = suite_tuning();
  served.groups = std::string(hybrid) + ":X25519";
  served.classical.logger.emplace(server_log, "listen");
  served.classical.groups = relaxation("test.groups", "a classical group");
  Server server(io, pki.leaf("server"), served);
  const auto client_log = std::make_shared<test::RecordingSink>();
  auto classical = suite_tuning();
  classical.groups = "X25519";
  classical.classical.logger.emplace(client_log, "out");
  classical.classical.groups = relaxation("test.groups", "a classical group");
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  for (int i = 0; i < 2; ++i) {
    const auto out = connect(connector, io, server.listener.port(), client_tls(pki, classical));
    ASSERT_TRUE(out.stream) << out.why;
    EXPECT_EQ(out.stream->group(), "x25519");  // OpenSSL names it in lower case
  }
  ASSERT_TRUE(eventually([&] { return server.served.count() == 2; }));
  EXPECT_EQ(server.served.at(1)->group(), "x25519");
  EXPECT_EQ(client_log->count(LogLevel::warn, "x25519"), 2u);
  EXPECT_EQ(client_log->count(LogLevel::warn, "127.0.0.1"), 2u);
  EXPECT_EQ(server_log->count(LogLevel::warn, "x25519"), 2u);
  EXPECT_EQ(server_log->count(LogLevel::warn, "127.0.0.1"), 2u);
  // The hybrid still comes first where both ends can do it: nothing classical, nothing logged.
  const auto pq = connect(connector, io, server.listener.port(), client_tls(pki, suite_tuning()));
  ASSERT_TRUE(pq.stream) << pq.why;
  EXPECT_EQ(pq.stream->group(), hybrid);
  ASSERT_TRUE(eventually([&] { return server.served.count() == 3; }));
  EXPECT_EQ(server_log->count(LogLevel::warn, "x25519"), 2u);
  connector.close_all();
}

// A list that relaxes to a classical group keeps the hybrid in a tuple of its own ("/"): within one tuple (":")
// OpenSSL takes whichever group the caller sent a key share for, so a caller able to do the hybrid, whose
// first share is X25519, would get X25519. The test fixture's mixed list is such a list (Louhi's finding).
TEST(TlsPolicy, AHybridCapableCallerGetsTheHybridFromAMixedList) {
  Io io;
  Pki pki("ML-DSA-65");
  const auto server_log = std::make_shared<test::RecordingSink>();
  Server server(io, pki.leaf("server"), test::classical_tuning(server_log));
  auto capable = suite_tuning();
  // One tuple: X25519's key share is sent, the hybrid only listed as supported.
  capable.groups = std::string("X25519:") + hybrid;
  capable.classical.logger.emplace(std::make_shared<test::RecordingSink>(), "out");
  capable.classical.groups = relaxation("test.groups", "a classical group");
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  const auto out = connect(connector, io, server.listener.port(), client_tls(pki, capable));
  ASSERT_TRUE(out.stream) << out.why;
  EXPECT_EQ(out.stream->group(), hybrid) << "a caller able to do the hybrid was given a classical group";
  ASSERT_TRUE(eventually([&] { return server.served.count() == 1; }));
  EXPECT_EQ(server_log->count(LogLevel::warn, "x25519"), 0u);
  connector.close_all();
}

// A Relaxation the operator refused (`refuse`) fails the build with its INFO line, as any other
// refusal does, and offers nothing classical.
TEST(TlsPolicy, ARefusedRelaxationFailsTheBuildWithItsInfoLine) {
  Io io;
  Pki pki("ML-DSA-65");
  Server server(io, pki.leaf("server"), suite_tuning());
  const auto log = std::make_shared<test::RecordingSink>();
  auto refused = suite_tuning();
  refused.groups = std::string(hybrid) + ":X25519";
  refused.classical.logger.emplace(log, "out");
  refused.classical.groups = relaxation("test.groups", "a classical group", true);
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  const auto out = connect(connector, io, server.listener.port(), client_tls(pki, refused));
  EXPECT_FALSE(out.stream);
  EXPECT_TRUE(contains(out.why, "test.groups")) << out.why;
  EXPECT_EQ(log->count(LogLevel::info, "test.groups"), 1u);
  EXPECT_EQ(log->count(LogLevel::warn, "test.groups"), 0u);
}

// A classical certificate: this end's own (an operator's ECDSA chain for browsers) needs the
// certificate Relaxation, and the peer's (a WebPKI server) the peer Relaxation. Each handshake
// that uses one WARNs (the maintainer, 2026-12-07: "WARN per connection"); without its
// Relaxation, the listener's build is refused and the client refuses the server.
TEST(TlsPolicy, AClassicalCertificateIsWarnedPerHandshake) {
  Io io;
  Pki pki("EC");
  const auto server_log = std::make_shared<test::RecordingSink>();
  auto served = suite_tuning();
  served.signature_algorithms = std::string(mldsa) + ":ECDSA+SHA256";
  served.classical.logger.emplace(server_log, "listen");
  served.classical.certificate = relaxation("test.certificate", "an ECDSA certificate for browsers");
  Server server(io, pki.leaf("server"), served);
  const auto client_log = std::make_shared<test::RecordingSink>();
  auto webpki = suite_tuning();
  webpki.signature_algorithms = std::string(mldsa) + ":ECDSA+SHA256";
  webpki.classical.logger.emplace(client_log, "out");
  webpki.classical.peer = relaxation("test.peer", "a WebPKI chain");
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  for (int i = 0; i < 2; ++i) {
    const auto out = connect(connector, io, server.listener.port(), client_tls(pki, webpki));
    ASSERT_TRUE(out.stream) << out.why;
    EXPECT_EQ(out.stream->group(), hybrid);
  }
  ASSERT_TRUE(eventually([&] { return server.served.count() == 2; }));
  EXPECT_EQ(server_log->count(LogLevel::warn, "test.certificate"), 2u);
  EXPECT_EQ(client_log->count(LogLevel::warn, "test.peer"), 2u);
  EXPECT_EQ(client_log->count(LogLevel::warn, "127.0.0.1"), 2u);
  // Without the peer Relaxation the client refuses the server's classical certificate.
  auto strict = webpki;
  strict.classical.peer.reset();
  strict.classical.certificate = relaxation("test.own", "unused here");
  const auto refused = connect(connector, io, server.listener.port(), client_tls(pki, strict));
  EXPECT_FALSE(refused.stream);
  EXPECT_TRUE(contains(refused.why, "classical")) << refused.why;
  // Without the certificate Relaxation a listener cannot serve its classical certificate.
  auto unrelaxed = served;
  unrelaxed.classical.certificate.reset();
  unrelaxed.classical.peer = relaxation("test.client", "unused here");
  try {
    Server bare(io, pki.leaf("bare"), unrelaxed);
    ADD_FAILURE() << "a listener with an unrelaxed classical certificate started";
  } catch (const std::runtime_error& error) {
    EXPECT_TRUE(contains(error.what(), "classical certificate")) << error.what();
  }
  connector.close_all();
}

// The WARN is the Relaxation's condition: a connection whose WARN cannot be written is refused.
TEST(TlsPolicy, AConnectionWhoseWarnCannotBeWrittenIsRefused) {
  Io io;
  Pki pki("ML-DSA-65");
  auto served = suite_tuning();
  served.groups = std::string(hybrid) + ":X25519";
  served.classical.logger.emplace(std::make_shared<test::RecordingSink>(), "listen");
  served.classical.groups = relaxation("test.groups", "a classical group");
  Server server(io, pki.leaf("server"), served);
  auto classical = suite_tuning();
  classical.groups = "X25519";
  classical.classical.logger.emplace(std::make_shared<FailingSink>(), "out");
  classical.classical.groups = relaxation("test.groups", "a classical group");
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  const auto out = connect(connector, io, server.listener.port(), client_tls(pki, classical));
  EXPECT_FALSE(out.stream);
  EXPECT_TRUE(contains(out.why, "WARN")) << out.why;
  EXPECT_EQ(connector.counters().handshakes_failed, 1u);
}

// The 0.16.0 design, section 2: a listener with two certificates, ML-DSA for the stack's own
// clients and ECDSA for a browser that cannot verify ML-DSA, under two CAs a client trusts both
// of. The server's lists are the admin kit's default.
struct TwoCertificates {
  Pki post_quantum{"ML-DSA-65"};
  Pki classical{"EC"};
  Pki::Issued first = post_quantum.issue("server");
  Pki::Issued second = classical.issue("server");
  std::filesystem::path both = post_quantum.write("both.pem", post_quantum.ca_pem + classical.ca_pem);
  std::shared_ptr<test::RecordingSink> server_log = std::make_shared<test::RecordingSink>();

  CertificatePaths paths() const { return {first.chain, first.key, {}, second.chain, second.key}; }

  TlsTuning served(bool refuse = false) const {
    auto tuning = suite_tuning();
    tuning.signature_algorithms = "mldsa65:ecdsa_secp256r1_sha256:ecdsa_secp384r1_sha384";
    tuning.classical.logger.emplace(server_log, "listen");
    tuning.classical.certificate = relaxation("test.certificate", "an ECDSA certificate for browsers", refuse);
    return tuning;
  }

  // A client offering ML-DSA alone, or ECDSA alone (as a browser without ML-DSA does).
  ClientTls ml_dsa_client() const { return client(suite_tuning()); }
  ClientTls ecdsa_client() const {
    auto tuning = suite_tuning();
    tuning.signature_algorithms = "ecdsa_secp256r1_sha256";
    tuning.classical.logger.emplace(std::make_shared<test::RecordingSink>(), "out");
    tuning.classical.peer = relaxation("test.peer", "the listener's ECDSA certificate");
    return client(std::move(tuning));
  }
  ClientTls client(TlsTuning tuning) const {
    ClientTls tls;
    tls.trust = std::make_shared<ClientTrust>(both);
    tls.tuning = std::move(tuning);
    return tls;
  }
};

std::array<uint8_t, 32> thumbprint_of(X509* certificate) {
  std::array<uint8_t, 32> out{};
  unsigned int size = 0;
  X509_digest(certificate, EVP_sha256(), out.data(), &size);
  return out;
}

// The thumbprint of the leaf a connection was served, or zeroes when it was refused.
std::array<uint8_t, 32> served_leaf(StreamConnector& connector, Io& io, uint16_t port, ClientTls tls) {
  const auto out = connect(connector, io, port, std::move(tls));
  EXPECT_TRUE(out.stream) << out.why;
  if (!out.stream || !out.stream->peer_certificate()) return {};
  return out.stream->peer_certificate()->thumbprint;
}

// Test 1: a client offering ML-DSA alone is served the ML-DSA leaf, and nothing is WARNed or
// counted, though the listener also holds an ECDSA certificate.
TEST(TwoCertificateListener, AnMlDsaClientIsServedTheMlDsaLeaf) {
  Io io;
  TwoCertificates two;
  Server server(io, std::make_shared<Certificates>(two.paths()), two.served());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  EXPECT_EQ(served_leaf(connector, io, server.listener.port(), two.ml_dsa_client()), thumbprint_of(two.first.leaf.get()));
  ASSERT_TRUE(eventually([&] { return server.served.count() == 1; }));
  EXPECT_EQ(two.server_log->count(LogLevel::warn, "test.certificate"), 0u);
  EXPECT_EQ(server.listener.counters().classical_certificates, 0u);
  connector.close_all();
}

// Test 2: a client offering ECDSA alone is served the ECDSA leaf, WARNed once naming the peer and
// counted; an ML-DSA client after it adds neither.
TEST(TwoCertificateListener, AnEcdsaClientIsServedTheEcdsaLeafWithOneWarn) {
  Io io;
  TwoCertificates two;
  Server server(io, std::make_shared<Certificates>(two.paths()), two.served());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  EXPECT_EQ(served_leaf(connector, io, server.listener.port(), two.ecdsa_client()), thumbprint_of(two.second.leaf.get()));
  ASSERT_TRUE(eventually([&] { return server.served.count() == 1; }));
  EXPECT_EQ(two.server_log->count(LogLevel::warn, "test.certificate"), 1u);
  EXPECT_EQ(two.server_log->count(LogLevel::warn, "127.0.0.1"), 1u);
  EXPECT_EQ(server.listener.counters().classical_certificates, 1u);
  EXPECT_EQ(served_leaf(connector, io, server.listener.port(), two.ml_dsa_client()), thumbprint_of(two.first.leaf.get()));
  ASSERT_TRUE(eventually([&] { return server.served.count() == 2; }));
  EXPECT_EQ(two.server_log->count(LogLevel::warn, "test.certificate"), 1u);
  EXPECT_EQ(server.listener.counters().classical_certificates, 1u);
  connector.close_all();
}

// Test 3, retirement: with the certificate Relaxation set to refuse, the listener still starts;
// an ECDSA client is turned away with the Relaxation's INFO line and no WARN, and an ML-DSA
// client carries on.
TEST(TwoCertificateListener, RefusingTheClassicalCertificateTurnsAwayOnlyEcdsaClients) {
  Io io;
  TwoCertificates two;
  Server server(io, std::make_shared<Certificates>(two.paths()), two.served(true));
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  connect(connector, io, server.listener.port(), two.ecdsa_client());
  ASSERT_TRUE(eventually([&] { return server.listener.counters().handshakes_failed == 1; }));
  EXPECT_EQ(server.served.count(), 0u);
  EXPECT_EQ(two.server_log->count(LogLevel::info, "test.certificate"), 1u);
  EXPECT_EQ(two.server_log->count(LogLevel::warn, "test.certificate"), 0u);
  EXPECT_EQ(server.listener.counters().classical_certificates, 0u);
  EXPECT_EQ(served_leaf(connector, io, server.listener.port(), two.ml_dsa_client()), thumbprint_of(two.first.leaf.get()));
  ASSERT_TRUE(eventually([&] { return server.served.count() == 1; }));
  EXPECT_EQ(server.listener.counters().handshakes_failed, 1u);
  connector.close_all();
}

// Test 4: a reload whose classical pair is broken fails naming its path, and both old chains go
// on serving; a good reload swaps both.
TEST(TwoCertificateListener, AReloadSwapsBothPairsOrNeither) {
  Io io;
  TwoCertificates two;
  const auto certificates = std::make_shared<Certificates>(two.paths());
  Server server(io, certificates, two.served());
  StreamConnector connector(io.context.get_executor(), connector_config(), &io.time);
  const auto port = server.listener.port();
  EXPECT_EQ(served_leaf(connector, io, port, two.ml_dsa_client()), thumbprint_of(two.first.leaf.get()));
  EXPECT_EQ(served_leaf(connector, io, port, two.ecdsa_client()), thumbprint_of(two.second.leaf.get()));
  // A new ML-DSA pair, beside an ECDSA key that is not its leaf's.
  const auto old_first = two.first;
  const auto old_second = two.second;
  two.first = two.post_quantum.issue("server");
  two.classical.write("server.key", pem_of_key(key_of("EC").get()));
  try {
    certificates->reload();
    ADD_FAILURE() << "a reload with a broken classical pair succeeded";
  } catch (const std::runtime_error& error) {
    EXPECT_TRUE(contains(error.what(), two.second.key.string())) << error.what();
  }
  EXPECT_EQ(certificates->generation(), 1u);
  EXPECT_EQ(served_leaf(connector, io, port, two.ml_dsa_client()), thumbprint_of(old_first.leaf.get()));
  EXPECT_EQ(served_leaf(connector, io, port, two.ecdsa_client()), thumbprint_of(old_second.leaf.get()));
  two.second = two.classical.issue("server");
  certificates->reload();
  EXPECT_EQ(certificates->generation(), 2u);
  EXPECT_EQ(served_leaf(connector, io, port, two.ml_dsa_client()), thumbprint_of(two.first.leaf.get()));
  EXPECT_EQ(served_leaf(connector, io, port, two.ecdsa_client()), thumbprint_of(two.second.leaf.get()));
  connector.close_all();
}

// The load's checks of the classical pair: both paths or neither, a post-quantum first key, an
// ECDSA second key and never RSA, and each key its own leaf's. Each refusal names its path.
TEST(TwoCertificateListener, TheClassicalPairIsCheckedAtTheLoad) {
  TwoCertificates two;
  const auto refused = [](CertificatePaths paths, const std::string& part) {
    try {
      Certificates certificates(std::move(paths));
      ADD_FAILURE() << "loaded, though it should have been refused for " << part;
    } catch (const std::runtime_error& error) {
      EXPECT_TRUE(contains(error.what(), part)) << error.what();
    }
  };
  auto half = two.paths();
  half.classical_key.clear();
  refused(half, two.second.chain.string());
  half = two.paths();
  half.classical_chain.clear();
  refused(half, two.second.key.string());
  // The first pair classical too.
  Pki other("EC");
  const auto classical_first = other.issue("first");
  refused({classical_first.chain, classical_first.key, {}, two.second.chain, two.second.key}, classical_first.key.string());
  // A second pair that is not ECDSA: ML-DSA, or RSA.
  const auto pq_second = two.post_quantum.issue("second");
  refused({two.first.chain, two.first.key, {}, pq_second.chain, pq_second.key}, pq_second.key.string());
  Pki rsa("RSA");
  const auto rsa_second = rsa.issue("second");
  refused({two.first.chain, two.first.key, {}, rsa_second.chain, rsa_second.key}, "RSA");
  // A second key that is not its leaf's.
  const auto stray = two.classical.write("stray.key", pem_of_key(key_of("EC").get()));
  refused({two.first.chain, two.first.key, {}, two.second.chain, stray}, stray.string());
  // The pair as made loads.
  EXPECT_NO_THROW(Certificates certificates(two.paths()));
}

}  // namespace
}  // namespace dannan::listen
