//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/listen/certificates.h"

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>

#include "dannan/identity/certificate.h"
#include "dannan/listen/detail.h"

namespace dannan::listen {

namespace asio = boost::asio;
namespace ssl = boost::asio::ssl;

Certificates::Material::~Material() {
  if (!key.empty()) OPENSSL_cleanse(key.data(), key.size());
}

namespace {

std::string read(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("cannot read " + path.string());
  std::string out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (!in.good() && !in.eof()) throw std::runtime_error("cannot read " + path.string());
  return out;
}

int select_alpn(SSL*, const unsigned char** out, unsigned char* out_length, const unsigned char* in, unsigned int in_length, void* arg) {
  const auto* wire = static_cast<const std::string*>(arg);
  unsigned char* chosen = nullptr;
  unsigned char chosen_length = 0;
  // The server's order decides: the first of its protocols the client offered.
  if (SSL_select_next_proto(&chosen, &chosen_length, reinterpret_cast<const unsigned char*>(wire->data()), static_cast<unsigned>(wire->size()), in,
                            in_length) != OPENSSL_NPN_NEGOTIATED)
    return SSL_TLSEXT_ERR_NOACK;
  *out = chosen;
  *out_length = chosen_length;
  return SSL_TLSEXT_ERR_OK;
}

// Under `optional` the chain's verdict is recorded and the handshake goes on, unless the chain
// uses RSA, which the stack takes from no one (0.12.3).
int keep_going(int, X509_STORE_CTX* context) {
  if (identity::free_of_rsa(X509_STORE_CTX_get_current_cert(context))) return 1;
  X509_STORE_CTX_set_error(context, X509_V_ERR_APPLICATION_VERIFICATION);
  return 0;
}

// Every certificate of a PEM text free of RSA; throws naming `path` if not, or if it holds none.
void refuse_rsa_in(const std::string& pem, const std::filesystem::path& path) {
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
  size_t count = 0;
  while (bio) {
    std::unique_ptr<X509, decltype(&X509_free)> certificate(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr), X509_free);
    if (!certificate) break;
    ++count;
    if (!identity::free_of_rsa(certificate.get()))
      throw std::runtime_error(path.string() + ": a certificate with an RSA key or signature (certificate " + std::to_string(count) +
                               "); the stack takes no RSA, so use an ECDSA or Ed25519 chain");
  }
  ERR_clear_error();
}

// Builds and checks a load under a default policy: the chain, the key that is its
// leaf's, the client bundle. Each failure names the path, never what was in it.
void check(const Certificates::Material& material, const CertificatePaths& paths) {
  ssl::context context(ssl::context::tls_server);
  boost::system::error_code error;
  context.use_certificate_chain(asio::buffer(material.chain), error);
  if (error) throw std::runtime_error(paths.chain.string() + ": not a PEM certificate chain");
  // The key read apart from the chain, then matched to its leaf: OpenSSL's
  // use_private_key refuses a mismatched pair itself, which read as "not a key"
  // (Lugh's finding), so each failure is told for what it is.
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(material.key.data(), static_cast<int>(material.key.size())), BIO_free);
  // A passphrase is never prompted for (OpenSSL's default would ask a terminal, and fail
  // under systemd): an encrypted key given no passphrase is refused for
  // what it is (Lugh).
  bool encrypted = false;
  const auto refuse_passphrase = [](char*, int, int, void* asked) -> int {
    *static_cast<bool*>(asked) = true;
    return -1;
  };
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, refuse_passphrase, &encrypted) : nullptr,
                                                          EVP_PKEY_free);
  if (!key) {
    ERR_clear_error();
    throw std::runtime_error(paths.key.string() + (encrypted ? ": an encrypted key, and no passphrase given for it" : ": not a PEM private key"));
  }
  X509* leaf = SSL_CTX_get0_certificate(context.native_handle());
  if (!leaf || X509_check_private_key(leaf, key.get()) != 1) {
    ERR_clear_error();
    throw std::runtime_error(paths.key.string() + ": not the key of " + paths.chain.string());
  }
  refuse_rsa_in(material.chain, paths.chain);
  context.use_private_key(asio::buffer(material.key), ssl::context::pem, error);
  if (error) throw std::runtime_error(paths.key.string() + ": not a PEM private key");
  if (!paths.client_ca.empty()) {
    context.add_certificate_authority(asio::buffer(material.client_ca), error);
    if (error) throw std::runtime_error(paths.client_ca.string() + ": not a PEM certificate bundle");
    refuse_rsa_in(material.client_ca, paths.client_ca);
  }
}

// An encrypted key, decrypted with the operator's passphrase into the PEM the contexts use, so
// nothing downstream asks again. Throws naming the path, never a value.
std::string decrypted(const std::string& pem, const std::function<std::string()>& ask, const std::filesystem::path& path) {
  std::unique_ptr<BIO, decltype(&BIO_free)> in(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
  struct Asked {
    const std::function<std::string()>* ask;
  } asked{&ask};
  const auto give = [](char* buffer, int size, int, void* user) -> int {
    const auto phrase = (*static_cast<Asked*>(user)->ask)();
    const auto length = std::min<size_t>(phrase.size(), static_cast<size_t>(size));
    std::copy_n(phrase.data(), length, buffer);
    return static_cast<int>(length);
  };
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(in ? PEM_read_bio_PrivateKey(in.get(), nullptr, give, &asked) : nullptr, EVP_PKEY_free);
  if (!key) {
    ERR_clear_error();
    throw std::runtime_error(path.string() + ": not a PEM private key that the passphrase opens");
  }
  std::unique_ptr<BIO, decltype(&BIO_free)> out(BIO_new(BIO_s_mem()), BIO_free);
  if (!out || PEM_write_bio_PrivateKey(out.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
    ERR_clear_error();
    throw std::runtime_error(path.string() + ": cannot hold the decrypted key");
  }
  char* data = nullptr;
  const auto size = BIO_get_mem_data(out.get(), &data);
  std::string plain(data, static_cast<size_t>(size));
  OPENSSL_cleanse(data, static_cast<size_t>(size));
  return plain;
}

int openssl_version(TlsVersion version) {
  switch (version) {
    case TlsVersion::tls10:
      return TLS1_VERSION;
    case TlsVersion::tls11:
      return TLS1_1_VERSION;
    case TlsVersion::tls12:
      return TLS1_2_VERSION;
    case TlsVersion::tls13:
      return TLS1_3_VERSION;
  }
  return TLS1_2_VERSION;
}

}  // namespace

namespace detail {

void apply_tuning(SSL_CTX* native, TlsVersion minimum, const TlsTuning& tuning, const std::string& who, bool allow_rsa) {
  // The security level first: it decides what the versions and lists below may name.
  if (tuning.security_level) SSL_CTX_set_security_level(native, *tuning.security_level);
  if (SSL_CTX_set_min_proto_version(native, openssl_version(minimum)) != 1) throw std::runtime_error(who + ": cannot set the minimum TLS version");
  if (tuning.maximum && SSL_CTX_set_max_proto_version(native, openssl_version(*tuning.maximum)) != 1)
    throw std::runtime_error(who + ": cannot set the maximum TLS version");
  // The stack takes no RSA (0.12.3), whatever the caller lists: no static RSA key exchange and
  // no RSA-authenticated suite, so every TLS 1.2 session is forward secret, and no RSA
  // handshake signature, a list naming one refused. A connection allowed RSA (an external
  // system that forces it, the maintainer's rule) takes the caller's lists as they are.
  if (!allow_rsa) identity::refuse_rsa(native, who);
  if (tuning.ciphers) {
    const auto list = allow_rsa ? *tuning.ciphers : *tuning.ciphers + ":" + rsa_free_cipher_rule;
    if (SSL_CTX_set_cipher_list(native, list.c_str()) != 1) throw std::runtime_error(who + ": cannot use its cipher list");
  }
  if (tuning.ciphersuites && SSL_CTX_set_ciphersuites(native, tuning.ciphersuites->c_str()) != 1)
    throw std::runtime_error(who + ": cannot use its TLS 1.3 suites");
  if (tuning.groups && SSL_CTX_set1_groups_list(native, tuning.groups->c_str()) != 1) throw std::runtime_error(who + ": cannot use its groups");
  if (tuning.signature_algorithms) {
    std::string lower = *tuning.signature_algorithms;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!allow_rsa && lower.find("rsa") != std::string::npos)
      throw std::runtime_error(who + ": its signature algorithms name RSA, which the stack takes from no one");
    if (SSL_CTX_set1_sigalgs_list(native, tuning.signature_algorithms->c_str()) != 1) throw std::runtime_error(who + ": cannot use its signature algorithms");
  }
  ERR_clear_error();
}

}  // namespace detail

Certificates::Certificates(CertificatePaths paths, std::function<std::string()> passphrase) : _paths(std::move(paths)), _passphrase(std::move(passphrase)) {
  reload();
}

Certificates::~Certificates() = default;

void Certificates::reload() {
  auto material = std::make_shared<Material>();
  material->chain = read(_paths.chain);
  material->key = read(_paths.key);
  if (_passphrase) material->key = decrypted(material->key, _passphrase, _paths.key);
  if (!_paths.client_ca.empty()) material->client_ca = read(_paths.client_ca);
  check(*material, _paths);
  contract::Lock lock(_mutex);
  _material = std::move(material);
  ++_generation;
}

std::shared_ptr<const Certificates::Material> Certificates::current() const {
  contract::Lock lock(_mutex);
  return _material;
}

uint64_t Certificates::generation() const {
  contract::Lock lock(_mutex);
  return _generation;
}

namespace detail {

std::shared_ptr<ServerTls> server_tls(const Certificates::Material& material, const TlsPolicy& policy, const std::string& listener) {
  auto out = std::make_shared<ServerTls>(ssl::context::tls_server);
  auto& context = out->context;
  SSL_CTX* native = context.native_handle();
  // The versions are the policy's (TlsVersion has nothing below TLS 1.0), as is the rest of
  // what the context offers (0.13.0, the audit), but for RSA, which it never offers (0.12.3).
  context.set_options(ssl::context::default_workarounds | ssl::context::no_sslv2 | ssl::context::no_sslv3);
  apply_tuning(native, policy.minimum, policy.tuning, listener);
  boost::system::error_code error;
  context.use_certificate_chain(asio::buffer(material.chain), error);
  if (!error) context.use_private_key(asio::buffer(material.key), ssl::context::pem, error);
  if (error) throw std::runtime_error(listener + ": cannot use its certificate");
  out->client_bundle = !material.client_ca.empty();
  if (out->client_bundle) {
    context.add_certificate_authority(asio::buffer(material.client_ca), error);
    if (error) throw std::runtime_error(listener + ": cannot use its client bundle");
  }
  // Verifying peers needs a session id context, or a resumed session is refused.
  static const unsigned char session_context[] = "dannan-listen";
  SSL_CTX_set_session_id_context(native, session_context, sizeof(session_context) - 1);
  switch (policy.client_certificates) {
    case ClientCertificates::never:
      SSL_CTX_set_verify(native, SSL_VERIFY_NONE, nullptr);
      break;
    case ClientCertificates::optional:
      SSL_CTX_set_verify(native, SSL_VERIFY_PEER, keep_going);
      break;
    case ClientCertificates::required:
      SSL_CTX_set_verify(native, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, identity::verify_without_rsa);
      break;
  }
  if (!policy.alpn.empty()) {
    for (const auto& protocol : policy.alpn) {
      if (protocol.empty() || protocol.size() > 255) throw std::runtime_error(listener + ": an ALPN protocol name is 1 to 255 bytes");
      out->alpn_wire.push_back(static_cast<char>(protocol.size()));
      out->alpn_wire += protocol;
    }
    SSL_CTX_set_alpn_select_cb(native, select_alpn, &out->alpn_wire);
  }
  return out;
}

void when_time_reaches(const std::shared_ptr<asio::steady_timer>& timer, const contract::TimeSource& time, contract::TimePoint at, std::function<void()> fire) {
  const auto remaining = std::max(std::chrono::ceil<std::chrono::milliseconds>(at - time.now()), std::chrono::milliseconds(0));
  timer->expires_after(time.wake_within(remaining));
  timer->async_wait([timer, &time, at, fire = std::move(fire)](const boost::system::error_code& error) mutable {
    if (error) return;
    if (time.now() >= at) return fire();
    when_time_reaches(timer, time, at, std::move(fire));
  });
}

}  // namespace detail

}  // namespace dannan::listen
