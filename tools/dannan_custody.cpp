//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-custody: makes and checks a node's key custody, on the node, with the
// node stopped (Macha's deploy runs it between stop and start). Custody is
// sealed under a systemd credential's root, never on disk in clear.
//
//   dannan-custody init --state DIR --credential NAME
//       makes custody; prints the new root (hex) once, for `systemd-creds
//       encrypt`, and nothing else on stdout
//   dannan-custody show --state DIR --credential NAME [--credentials-dir DIR]
//       opens custody with the sealed credential as the unit will
//       ($CREDENTIALS_DIRECTORY unless a directory is given) and prints
//       {"id":...,"public_key":...}
//   dannan-custody upgrade --state DIR --credential NAME [--credentials-dir DIR]
//       rewrites a version 1 custody (0.14 and before) as version 2 under the same root, once:
//       a new ML-DSA-65 node key, the seal root kept, the sealed counters re-sealed; prints
//       {"id":...,"public_key":...} as show does. A 0.14 revocation set (DNNREV01) is moved
//       aside to identity/revocations.v1 first, and that is said on stderr
//
// Either takes --passphrase-env VAR in place of --credential (0.13.0, the audit): custody sealed
// under the passphrase that variable holds, as cluster.custody.passphrase_env; init then prints
// nothing. Each refuses while a node holds the state directory's lock.

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <string_view>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/key_custody.h"
#include "dannan/identity/node_identity.h"
#include "dannan/identity/secure_memory.h"
#include "dannan/storage/file_system.h"

namespace {

using namespace dannan;

std::map<std::string, std::string> parse(int argc, char** argv, int from) {
  std::map<std::string, std::string> out;
  for (int i = from; i < argc; ++i) {
    const std::string option = argv[i];
    if (option.rfind("--", 0) != 0 || i + 1 >= argc) throw std::invalid_argument("expected --option value, at " + option);
    const auto name = option.substr(2);
    if (name != "state" && name != "credential" && name != "credentials-dir" && name != "passphrase-env")
      throw std::invalid_argument("unknown option " + option);
    out[name] = argv[++i];
  }
  return out;
}

std::string need(const std::map<std::string, std::string>& options, const std::string& name) {
  const auto found = options.find(name);
  if (found == options.end() || found->second.empty()) throw std::invalid_argument("--" + name + " is required");
  return found->second;
}

}  // namespace

int main(int argc, char** argv) {
  const char* usage =
      "usage: dannan-custody init --state DIR (--credential NAME | --passphrase-env VAR)\n"
      "       dannan-custody show --state DIR (--credential NAME [--credentials-dir DIR] | --passphrase-env VAR)\n"
      "       dannan-custody upgrade --state DIR (--credential NAME [--credentials-dir DIR] | --passphrase-env VAR)\n";
  if (argc < 2) {
    std::cerr << usage;
    return 2;
  }
  const std::string command = argv[1];
  std::map<std::string, std::string> options;
  std::filesystem::path state;
  identity::KeySource source;
  try {
    if (command != "init" && command != "show" && command != "upgrade") throw std::invalid_argument("unknown command " + command);
    options = parse(argc, argv, 2);
    if (command == "init" && options.contains("credentials-dir")) throw std::invalid_argument("init reads no credential: --credentials-dir is for show");
    state = need(options, "state");
    if (options.contains("passphrase-env")) {
      if (options.contains("credential") || options.contains("credentials-dir")) throw std::invalid_argument("--passphrase-env goes without --credential");
      const auto variable = need(options, "passphrase-env");
      // Read when the custody is made or opened, not now: the passphrase is never held longer.
      source = identity::KeySource::typed_passphrase([variable] {
        const char* value = std::getenv(variable.c_str());
        if (!value || !*value) throw std::runtime_error("the passphrase variable " + variable + " is empty");
        return identity::Secret(std::span(reinterpret_cast<const uint8_t*>(value), std::char_traits<char>::length(value)));
      });
    } else {
      const auto directory = options.contains("credentials-dir") ? std::filesystem::path(options.at("credentials-dir")) : std::filesystem::path();
      source = identity::KeySource::systemd_credential(need(options, "credential"), directory);
    }
  } catch (const std::exception& error) {
    std::cerr << "dannan-custody: " << error.what() << "\n" << usage;
    return 2;
  }
  // Standard output closed, the next file opened (the lock, the node's id, the
  // custody) would be handed its descriptor, and the root written into it in
  // clear: refused before anything is opened.
  if (::fcntl(STDOUT_FILENO, F_GETFD) == -1) {
    std::cerr << "dannan-custody: standard output is closed; nothing was made or read\n";
    return 1;
  }
  // The stack's Suite: the CA and node keys are ML-DSA-65.
  const crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  storage::PosixFileSystem files;
  try {
    // show reads and never writes (Macha's review): a mistyped or fresh
    // directory must not gain an id it would print as the node's, nor a lock
    // file, so this is asked before the lock is taken.
    if (command != "init" && !std::filesystem::exists(state / "node-id")) throw std::runtime_error("no node identity in " + state.string());
    // A running node holds this lock for its whole life: custody is never made
    // or read beside one.
    const identity::StateLock lock(state, ".dannan.lock", files);
    if (command == "init") {
      // The root is printed once and custody is never replaced, so a root lost
      // after create() would leave custody nothing opens and an init that will
      // not run again (Macha's review). Whatever can fail comes first: the
      // node's id is made before the custody, as a node makes it at its first
      // start (one there already, Macha's, is kept).
      (void)identity::load_or_create_node_id(state, files, suite.entropy);
      const auto root = identity::KeyCustody::create(files, state, source, suite);
      // Under a passphrase there is no root to print.
      if (source.kind == identity::KeySource::Kind::passphrase) return 0;
      if (!root) throw std::runtime_error("no root was made");
      // The new root goes to stdout and nowhere else. A write that fails (a
      // closed stdout, a reader that went: no SIGPIPE, so EPIPE) takes the
      // custody back: nothing has used the root, and the node is stopped.
      std::signal(SIGPIPE, SIG_IGN);
      // The hex line lives in secure memory and is written from there, past
      // stdio's buffer, so the root is never in ordinary memory (Macha's review).
      const auto bytes = root->reveal();
      identity::SecureBytes line(bytes.size() * 2 + 1);
      static constexpr char digits[] = "0123456789abcdef";
      for (size_t i = 0; i < bytes.size(); ++i) {
        line.data()[2 * i] = static_cast<uint8_t>(digits[bytes[i] >> 4]);
        line.data()[2 * i + 1] = static_cast<uint8_t>(digits[bytes[i] & 0x0f]);
      }
      line.data()[line.size() - 1] = '\n';
      size_t done = 0;
      int why = 0;
      while (done < line.size()) {
        const auto wrote = ::write(STDOUT_FILENO, line.data() + done, line.size() - done);
        if (wrote > 0) {
          done += static_cast<size_t>(wrote);
        } else if (wrote < 0 && errno == EINTR) {
          continue;
        } else {
          why = wrote < 0 ? errno : EIO;
          break;
        }
      }
      if (done < line.size()) {
        std::error_code removed;
        std::filesystem::remove(state / "identity" / "custody", removed);
        std::cerr << "dannan-custody: the new root could not be written to stdout (" << std::strerror(why) << "); "
                  << (removed ? "the custody made could not be removed, " + (state / "identity" / "custody").string() + ": remove it before init again"
                              : std::string("the custody made is removed, so init may run again"))
                  << "\n";
        return 1;
      }
      return 0;
    }
    if (command == "upgrade") {
      // A 0.14 revocation set was signed under the CA the restart replaces, and a node refuses to
      // start on one: it is kept aside, before the custody changes, so a move that fails leaves
      // the custody to upgrade again.
      const auto revocations = state / "identity" / "revocations";
      std::ifstream input(revocations, std::ios::binary);
      char magic[8] = {};
      if (input.read(magic, sizeof(magic)) && std::string_view(magic, sizeof(magic)) == "DNNREV01") {
        input.close();
        const auto aside = state / "identity" / "revocations.v1";
        std::filesystem::rename(revocations, aside);
        std::cerr << "dannan-custody: the 0.14 revocation set is kept as " << aside.string() << "; the node starts with none\n";
      }
    }
    const auto custody = [&] {
      if (command == "show") return identity::KeyCustody::open(files, state, source, suite);
      // What version 1 was sealed and derived with, named here and nowhere else.
      const crypto::openssl::EvpHkdf sha256(crypto::algorithm::sha256);
      const crypto::openssl::EvpAead aes(crypto::algorithm::aes_256_gcm);
      return identity::KeyCustody::upgrade(files, state, source, suite, identity::CustodyV1{sha256, aes});
    }();
    std::printf("{\"id\":\"%s\",\"public_key\":\"%s\"}\n", identity::to_string(identity::load_or_create_node_id(state, files, suite.entropy)).c_str(),
                identity::hex(custody.public_key()).c_str());
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "dannan-custody: " << error.what() << "\n";
    return 1;
  }
}
