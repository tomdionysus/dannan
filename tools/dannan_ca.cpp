//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-ca: a cluster's certificate authority, on an operator's machine,
// never on a node (TODO/2026-11-04-identity.md, section 4). The CA's key
// is held in key custody under the CA's directory, sealed under a systemd
// credential or a passphrase, never on disk in clear; the CA's certificate
// is <dir>/ca.pem. It signs through the Suite: the key is the Suite's
// identity algorithm, and certificates and revocations are its
// Certificates'.
//
//   dannan-ca init   --dir DIR --name NAME KEY [--days N]
//       makes the CA; under a credential, prints the new root (hex) for
//       `systemd-creds encrypt`
//   dannan-ca issue  --dir DIR KEY --node ID --public-key HEX [--serial N] [--days N]
//       prints a node certificate (PEM) over the node's key, as
//       `dannan-node --show-identity` printed them
//   dannan-ca issue-listener --dir DIR KEY --dns NAME... [--ip ADDR...] --out OUTDIR
//                            [--name CN] [--key FILE] [--serial N] [--days N]
//       a service's TLS certificate (no node named, serverAuth, the names as
//       its subjectAltName) in OUTDIR/cert.pem, over a new ML-DSA-65 key in
//       OUTDIR/key.pem (0600), or over the key in FILE, for a renewal; --dns
//       and --ip repeat, and one of them is required
//   dannan-ca revoke --dir DIR KEY --node ID [--serial N] --reason TEXT --out FILE
//       writes a revocation (serial 0 or none: every certificate of the
//       node), for `dannan-node --revocations FILE` on any node; without
//       --node it revokes the listener certificate --serial N
//   dannan-ca show   FILE
//       what a certificate (PEM) or a revocation file says
//
// KEY is --passphrase-env VAR (the passphrase in that environment
// variable) or --credential NAME [--credentials-dir DIR].

#include <openssl/crypto.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/config/environment.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/encoding/base.h"
#include "dannan/identity/certificate.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/durable_file.h"
#include "dannan/identity/key_custody.h"
#include "dannan/storage/file_system.h"

namespace {

using namespace dannan;

uint64_t now_ms() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

std::map<std::string, std::string> parse(int argc, char** argv, int from) {
  std::map<std::string, std::string> out;
  for (int i = from; i < argc; ++i) {
    const std::string option = argv[i];
    if (option.rfind("--", 0) != 0 || i + 1 >= argc) throw std::runtime_error("expected --option value, at " + option);
    const auto name = option.substr(2);
    const std::string value = argv[++i];
    const auto [at, fresh] = out.emplace(name, value);
    // --dns and --ip repeat, kept one per line; any other option given twice is a mistake.
    if (fresh) continue;
    if (name != "dns" && name != "ip") throw std::runtime_error(option + " is given twice");
    at->second += "\n" + value;
  }
  return out;
}

std::string need(const std::map<std::string, std::string>& options, const std::string& name) {
  const auto found = options.find(name);
  if (found == options.end()) throw std::runtime_error("--" + name + " is required");
  return found->second;
}

identity::KeySource key_source(const std::map<std::string, std::string>& options, const config::Environment& environment) {
  if (const auto variable = options.find("passphrase-env"); variable != options.end())
    return identity::KeySource::passphrase_variable(environment, variable->second);
  if (const auto credential = options.find("credential"); credential != options.end()) {
    if (const auto directory = options.find("credentials-dir"); directory != options.end())
      return identity::KeySource::systemd_credential(credential->second, std::filesystem::path(directory->second));
    return identity::KeySource::systemd_credential(credential->second, environment);
  }
  throw std::runtime_error("the CA key's source: --passphrase-env VAR or --credential NAME");
}

identity::Certificate read_certificate(const std::filesystem::path& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("cannot read " + path.string());
  const std::string pem((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  return identity::Certificate::from_pem(pem);
}

// The CA as dannan-ca holds it: its key in custody and its certificate.
struct Ca {
  identity::KeyCustody custody;
  identity::Certificate certificate;
};

Ca open_ca(storage::FileSystem& files, const std::map<std::string, std::string>& options, const config::Environment& environment, const crypto::Suite& suite) {
  const std::filesystem::path dir = need(options, "dir");
  return {identity::KeyCustody::open(files, dir, key_source(options, environment), suite), read_certificate(dir / "ca.pem")};
}

identity::NodeId node_of(const std::map<std::string, std::string>& options) {
  const auto id = identity::NodeId::parse(need(options, "node"));
  if (!id) throw std::runtime_error("--node is a node id, 32 hex digits");
  return *id;
}

uint64_t serial_of(const std::map<std::string, std::string>& options, crypto::Entropy& entropy) {
  if (const auto given = options.find("serial"); given != options.end()) return std::stoull(given->second);
  // Random, 63 bits: positive in X.509, and never two alike in practice.
  std::array<uint8_t, 8> bytes{};
  entropy.fill(bytes);
  uint64_t out = 0;
  for (const auto byte : bytes) out = (out << 8) | byte;
  return (out >> 1) | 1;
}

// A repeating option's values, in the order given; none when it is absent.
std::vector<std::string> all_of(const std::map<std::string, std::string>& options, const std::string& name) {
  std::vector<std::string> out;
  const auto found = options.find(name);
  if (found == options.end()) return out;
  size_t from = 0;
  for (size_t at; (at = found->second.find('\n', from)) != std::string::npos; from = at + 1) out.push_back(found->second.substr(from, at - from));
  out.push_back(found->second.substr(from));
  return out;
}

// A private key (PKCS#8 DER) as PEM, the form a listener's key file takes.
std::string private_key_pem(const crypto::Secret& key) {
  std::string body = encoding::base64(key.reveal());
  std::string out = "-----BEGIN PRIVATE KEY-----\n";
  for (size_t at = 0; at < body.size(); at += 64) out += body.substr(at, 64) + "\n";
  out += "-----END PRIVATE KEY-----\n";
  OPENSSL_cleanse(body.data(), body.size());
  return out;
}

// The private key in a PEM file private_key_pem() wrote (or OpenSSL's PKCS#8 PEM).
crypto::Secret read_private_key(const std::filesystem::path& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("cannot read " + path.string());
  std::string pem((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  const std::string begin = "-----BEGIN PRIVATE KEY-----", end = "-----END PRIVATE KEY-----";
  const auto first = pem.find(begin), last = pem.find(end);
  std::optional<std::vector<uint8_t>> der;
  if (first != std::string::npos && last != std::string::npos && last > first)
    der = encoding::base64_decode(std::string_view(pem).substr(first + begin.size(), last - first - begin.size()));
  OPENSSL_cleanse(pem.data(), pem.size());
  if (!der) throw std::runtime_error(path.string() + " holds no PKCS#8 PEM private key");
  crypto::Secret out{std::span<const uint8_t>(*der)};
  OPENSSL_cleanse(der->data(), der->size());
  return out;
}

std::chrono::hours days(const std::map<std::string, std::string>& options, std::chrono::hours otherwise) {
  const auto given = options.find("days");
  return given == options.end() ? otherwise : std::chrono::hours(24 * std::stoll(given->second));
}

std::string date(uint64_t unix_ms) {
  const auto seconds = static_cast<std::time_t>(unix_ms / 1000);
  std::tm tm{};
  gmtime_r(&seconds, &tm);
  char out[32];
  std::strftime(out, sizeof(out), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: dannan-ca init|issue|issue-listener|revoke|show ...\n";
    return 2;
  }
  const std::string command = argv[1];
  // The stack's Suite: the CA and node keys are ML-DSA-65.
  const crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  storage::PosixFileSystem files;
  const config::ProcessEnvironment environment;
  try {
    if (command == "show") {
      if (argc != 3) throw std::runtime_error("usage: dannan-ca show FILE");
      std::ifstream input(argv[2], std::ios::binary);
      if (!input) throw std::runtime_error(std::string("cannot read ") + argv[2]);
      const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      if (bytes.rfind("-----BEGIN CERTIFICATE-----", 0) == 0) {
        const auto cert = identity::Certificate::from_pem(bytes);
        std::printf("certificate\n  subject %s\n  %s\n  serial %llu\n  valid %s to %s\n  fingerprint %s\n", cert.subject().c_str(),
                    cert.is_ca() ? "a CA" : ("node " + (cert.node_id() ? identity::to_string(*cert.node_id()) : std::string("none"))).c_str(),
                    static_cast<unsigned long long>(cert.serial()), date(cert.not_before_unix_ms()).c_str(), date(cert.not_after_unix_ms()).c_str(),
                    identity::hex(cert.fingerprint(suite.hash)).c_str());
        if (cert.is_ca()) std::printf("  cluster %s\n", identity::hex(identity::cluster_id_of(cert, suite.hash)).c_str());
        return 0;
      }
      const auto revocations = identity::decode_revocations(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
      for (const auto& revocation : revocations)
        std::printf("revocation\n  node %s\n  serial %llu%s\n  at %s\n  reason %s\n", identity::to_string(revocation.node).c_str(),
                    static_cast<unsigned long long>(revocation.serial),
                    revocation.node == identity::NodeId{} ? " (a listener's certificate)"
                    : revocation.serial                   ? ""
                                                          : " (every certificate)",
                    date(revocation.revoked_unix_ms).c_str(), revocation.reason.c_str());
      return 0;
    }
    const auto options = parse(argc, argv, 2);
    if (command == "init") {
      const std::filesystem::path dir = need(options, "dir");
      const auto name = need(options, "name");
      if (std::filesystem::exists(dir / "ca.pem")) throw std::runtime_error("a CA already exists in " + dir.string() + ": it is never replaced");
      // The root of a new credential stays in memory, never on disk in clear.
      auto [custody, root] = identity::KeyCustody::create_and_open(files, dir, key_source(options, environment), suite);
      const auto ca = suite.certificates.make_ca(suite.identity, custody.node_key(), name, {now_ms(), days(options, identity::default_ca_validity)});
      identity::durable_create_file(dir / "ca.pem", ca.pem(), files);
      std::fprintf(stderr, "dannan-ca: CA \"%s\" made in %s, cluster %s\n", name.c_str(), dir.string().c_str(),
                   identity::hex(identity::cluster_id_of(ca, suite.hash)).c_str());
      // The root goes to stdout, for `systemd-creds encrypt`, and nowhere
      // else.
      if (root) std::printf("%s\n", identity::hex(root->reveal()).c_str());
      return 0;
    }
    if (command == "issue") {
      const auto ca = open_ca(files, options, environment, suite);
      const auto key = identity::unhex(need(options, "public-key"));
      if (!key) throw std::runtime_error("--public-key is hex");
      const auto cert = suite.certificates.issue_node(suite.identity, ca.custody.node_key(), ca.certificate, node_of(options), *key,
                                                      serial_of(options, suite.entropy), {now_ms(), days(options, identity::default_node_validity)});
      std::printf("%s", cert.pem().c_str());
      return 0;
    }
    if (command == "issue-listener") {
      const auto ca = open_ca(files, options, environment, suite);
      std::vector<identity::AltName> names;
      for (auto& dns : all_of(options, "dns")) names.push_back({identity::AltName::Kind::dns, std::move(dns)});
      for (auto& ip : all_of(options, "ip")) names.push_back({identity::AltName::Kind::ip, std::move(ip)});
      if (names.empty()) throw std::runtime_error("--dns NAME or --ip ADDR is required");
      const std::filesystem::path out = need(options, "out");
      const auto given = options.find("key");
      const auto key = given != options.end() ? read_private_key(given->second) : suite.identity.generate();
      const auto name = options.contains("name") ? options.at("name") : names.front().value;
      const auto serial = serial_of(options, suite.entropy);
      const auto cert = suite.certificates.issue_listener(suite.identity, ca.custody.node_key(), ca.certificate, suite.identity.public_key(key), name, names,
                                                          serial, {now_ms(), days(options, identity::default_node_validity)});
      // A new key is written first: a certificate never stands without its key.
      if (given == options.end()) {
        auto pem = private_key_pem(key);
        identity::durable_create_file(out / "key.pem", pem, files);
        OPENSSL_cleanse(pem.data(), pem.size());
      }
      identity::durable_create_file(out / "cert.pem", cert.pem(), files, 0700, 0644);
      std::fprintf(stderr, "dannan-ca: listener certificate serial %llu in %s\n", static_cast<unsigned long long>(serial), (out / "cert.pem").string().c_str());
      return 0;
    }
    if (command == "revoke") {
      const auto ca = open_ca(files, options, environment, suite);
      const auto serial = options.contains("serial") ? std::stoull(options.at("serial")) : 0;
      // No --node: a listener's certificate, which names none, revoked by node zero and its serial.
      const auto node = options.contains("node") ? node_of(options) : identity::NodeId{};
      const auto revocation = suite.certificates.revoke(suite.identity, ca.custody.node_key(), node, serial, now_ms(), need(options, "reason"));
      const auto encoded = identity::encode_revocations({revocation});
      identity::durable_create_file(need(options, "out"), std::string_view(reinterpret_cast<const char*>(encoded.data()), encoded.size()), files);
      return 0;
    }
    throw std::runtime_error("unknown command " + command);
  } catch (const std::exception& error) {
    std::cerr << "dannan-ca: " << error.what() << "\n";
    return 1;
  }
}
