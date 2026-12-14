//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Bearer tokens configured on the node (TODO/2026-12-13-admin-kit-note.md): the kit's minimal Verifier,
/// for programs only, never typed into a page. A token is 32 random bytes as unpadded base64url; the node
/// keeps only its SHA3-256 (the 0.16.0 design, Q2), under `admin.tokens` as `[{subject, name, sha3_256,
/// scopes}]`. A high-entropy key needs no slow hash. `dannan-admin token` makes one.

#include <yaml-cpp/yaml.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"

namespace dannan::admin {

/// One configured token, as the node keeps it.
struct DANNAN_API Token {
  /// Who it names: stable, opaque, not empty.
  std::string subject;
  /// A name to show; none when not given.
  std::optional<std::string> name;
  /// The hash of the token's text, the Hash's size.
  crypto::Bytes digest;
  /// Its scopes, each `<service>:<what>`.
  std::vector<std::string> scopes;
};

/// The port the configured tokens are read through: the root's adapter reads the node's configuration,
/// a test's fake holds a list.
class DANNAN_API TokenStore {
 public:
  virtual ~TokenStore() = default;
  /// The tokens as now configured. @throws when they cannot be read.
  virtual std::vector<Token> tokens() = 0;
};

/// The tokens in an `admin.tokens` node: a sequence of maps with `subject`, `sha3_256` (lower- or upper-case
/// hex) and `scopes`, and optionally `name`. An undefined or null node is none.
/// @throws std::invalid_argument naming the entry, for any other shape, an unknown key, a missing subject or
///   hash, or a hash that is not 32 bytes of hex.
DANNAN_API std::vector<Token> tokens_from(const YAML::Node& node);

/// A token made for a subject, and the line that configures it.
struct DANNAN_API NewToken {
  /// The token: shown once and never stored.
  std::string text;
  /// One `admin.tokens` entry holding its hash, as a YAML flow map: `- {subject: ..., sha3_256: ..., scopes: [...]}`.
  std::string line;
};

/// A new token: 32 bytes from `entropy` as unpadded base64url, and its entry hashed by `sha3_256`.
/// @throws std::invalid_argument for an empty subject, or a hash that is not SHA3-256 (by its id()); nothing
///   is drawn from `entropy` then.
DANNAN_API NewToken make_token(crypto::Entropy& entropy, const crypto::Hash& sha3_256, const std::string& subject, const std::optional<std::string>& name,
                               const std::vector<std::string>& scopes);

/// The Verifier over configured tokens. A credential resolves when the hash of its text equals a
/// configured digest; every digest is compared, each in constant time. The principal carries no acr
/// and no auth_time, so a route that asks for step-up refuses it, and the verdict no expiry.
class DANNAN_API TokenVerifier final : public Verifier {
 public:
  /// Reads `store` once. Both outlive this.
  /// @throws std::invalid_argument for a hash that is not SHA3-256 (by its id()), or what reload() throws.
  TokenVerifier(TokenStore& store, const crypto::Hash& sha3_256);

  /// Reads the store again and serves what it holds from the next verify on: the node's config reload.
  /// Thread-safe. Waits on the store's read.
  /// @throws what the store throws, or std::invalid_argument for an empty subject, a digest not the
  ///   hash's size, or two tokens with one digest; the tokens in force are then kept.
  void reload();

  /// How many tokens are in force.
  size_t size() const;

  void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) override;

 private:
  TokenStore& _store;
  const crypto::Hash& _hash;
  mutable contract::Mutex _mutex;
  std::shared_ptr<const std::vector<Token>> _tokens DANNAN_GUARDED_BY(_mutex);
};

}  // namespace dannan::admin
