//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-admin token <subject> [--name NAME] [--scope SCOPE]...: a new bearer token for a program, printed
// once, and the admin.tokens entry that holds its SHA3-256. The root: the entropy and the hash are made here.

#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/tokens.h"
#include "dannan/crypto/openssl/adapters.h"

namespace {

int usage() {
  std::cerr << "usage: dannan-admin token <subject> [--name NAME] [--scope SCOPE]...\n";
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> arguments(argv + 1, argv + argc);
  if (arguments.empty() || arguments[0] != "token") return usage();
  std::string subject;
  std::optional<std::string> name;
  std::vector<std::string> scopes;
  for (size_t i = 1; i < arguments.size(); ++i) {
    const auto& argument = arguments[i];
    if (argument == "--name" && i + 1 < arguments.size()) {
      name = arguments[++i];
    } else if (argument == "--scope" && i + 1 < arguments.size()) {
      scopes.push_back(arguments[++i]);
    } else if (subject.empty() && !argument.empty() && !argument.starts_with("-")) {
      subject = argument;
    } else {
      return usage();
    }
  }
  if (subject.empty()) return usage();
  dannan::crypto::openssl::SystemEntropy entropy;
  const dannan::crypto::openssl::EvpHash sha3_256(dannan::crypto::algorithm::sha3_256);
  try {
    const auto made = dannan::admin::make_token(entropy, sha3_256, subject, name, scopes);
    std::cout << made.text << "\n" << made.line << "\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "failed: " << error.what() << "\n";
    return 1;
  }
}
