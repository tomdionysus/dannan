//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-admin token <subject> [--name NAME] [--scope SCOPE]...: a new bearer token for a program, printed
// once, and the admin.tokens entry that holds its SHA3-256.
//
// dannan-admin user <username> [--subject SUBJECT] [--name NAME] [--scope SCOPE]... [--memory-kib N]
// [--passes N]: the admin.users entry for a person who signs on with a password, holding the password's
// Argon2id form. The password is read from the terminal with its echo off, twice, or as one line of standard
// input when that is no terminal; never from an argument or the environment. The entry is all it prints.
//
// The root: the entropy, the hashes and the terminal are made and named here.

#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "dannan/admin/sign_on.h"
#include "dannan/admin/tokens.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/ports.h"
#include "dannan/identity/secure_memory.h"

namespace {

using dannan::identity::SecureBuffer;

int usage() {
  std::cerr << "usage: dannan-admin token <subject> [--name NAME] [--scope SCOPE]...\n"
               "       dannan-admin user <username> [--subject SUBJECT] [--name NAME] [--scope SCOPE]... [--memory-kib N] [--passes N]\n"
               "user reads the password from the terminal, or one line of standard input; never from an argument\n";
  return 2;
}

bool number(const std::string& text, uint32_t& out) {
  const auto* end = text.data() + text.size();
  const auto read = std::from_chars(text.data(), end, out);
  return read.ec == std::errc() && read.ptr == end && !text.empty();
}

// The terminal's echo, off while this lives. A password is not read from a terminal that would show it.
class Quiet {
 public:
  Quiet() {
    if (::tcgetattr(STDIN_FILENO, &_before) != 0) throw std::runtime_error("the terminal's settings could not be read");
    termios quiet = _before;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    quiet.c_lflag |= static_cast<tcflag_t>(ECHONL);
    if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet) != 0) throw std::runtime_error("the terminal's echo could not be turned off");
  }
  ~Quiet() { (void)::tcsetattr(STDIN_FILENO, TCSAFLUSH, &_before); }
  Quiet(const Quiet&) = delete;
  Quiet& operator=(const Quiet&) = delete;

 private:
  termios _before{};
};

// One line of standard input, without its end, a byte at a time into pages that are wiped: no stream's
// buffer holds it. Empty at the end of input.
SecureBuffer read_line() {
  SecureBuffer line;
  for (;;) {
    uint8_t byte = 0;
    const auto got = ::read(STDIN_FILENO, &byte, 1);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0 || byte == '\n') break;
    line.push_back(byte);
  }
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

dannan::crypto::Secret read_password(const std::string& username) {
  if (::isatty(STDIN_FILENO) == 0) {
    auto line = read_line();
    if (line.empty()) throw std::runtime_error("no password was given on standard input");
    return dannan::crypto::Secret(std::move(line));
  }
  const Quiet quiet;
  std::cerr << "Password for " << username << ": " << std::flush;
  auto first = read_line();
  std::cerr << "Again: " << std::flush;
  auto second = read_line();
  if (first.empty()) throw std::runtime_error("no password was given");
  if (second.empty()) throw std::runtime_error("the two passwords differ");
  dannan::crypto::Secret password(std::move(first));
  const dannan::crypto::Secret again(std::move(second));
  if (!(password == again)) throw std::runtime_error("the two passwords differ");
  return password;
}

int token_command(const std::vector<std::string>& arguments) {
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

int user_command(const std::vector<std::string>& arguments) {
  std::string username;
  std::optional<std::string> subject;
  std::optional<std::string> name;
  std::vector<std::string> scopes;
  // The cost a sign-on checks an unknown user at unless its host says otherwise (SignOnOptions::unknown_cost).
  dannan::crypto::PasswordCost cost;
  for (size_t i = 1; i < arguments.size(); ++i) {
    const auto& argument = arguments[i];
    const bool valued = i + 1 < arguments.size();
    if (argument == "--subject" && valued) {
      subject = arguments[++i];
    } else if (argument == "--name" && valued) {
      name = arguments[++i];
    } else if (argument == "--scope" && valued) {
      scopes.push_back(arguments[++i]);
    } else if (argument == "--memory-kib" && valued) {
      if (!number(arguments[++i], cost.memory_kib)) return usage();
    } else if (argument == "--passes" && valued) {
      if (!number(arguments[++i], cost.iterations)) return usage();
    } else if (username.empty() && !argument.empty() && !argument.starts_with("-")) {
      username = argument;
    } else {
      // A second word is never taken as a password: an argument is seen by every process on the host.
      return usage();
    }
  }
  if (username.empty()) return usage();
  try {
    const auto password = read_password(username);
    dannan::crypto::openssl::SystemEntropy entropy;
    const dannan::crypto::openssl::Argon2id argon2id(entropy);
    std::cout << dannan::admin::make_user(argon2id, password, cost, username, subject, name, scopes) << "\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "failed: " << error.what() << "\n";
    return 1;
  }
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> arguments(argv + 1, argv + argc);
  if (arguments.empty()) return usage();
  if (arguments[0] == "token") return token_command(arguments);
  if (arguments[0] == "user") return user_command(arguments);
  return usage();
}
