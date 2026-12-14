//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/tokens.h"

#include <boost/asio/post.hpp>
#include <stdexcept>
#include <unordered_set>

#include "dannan/crypto/algorithm.h"
#include "dannan/encoding/base.h"

namespace dannan::admin {

namespace {

constexpr size_t token_bytes = 32;
constexpr size_t digest_bytes = 32;
constexpr const char* key = "sha3_256";

// The configuration's key names the hash: a digest under it is SHA3-256, and nothing else is taken for one.
void check_hash(const crypto::Hash& hash) {
  if (hash.id() != crypto::algorithm::sha3_256 || hash.size() != digest_bytes)
    throw std::invalid_argument("configured tokens are hashed with SHA3-256, and this hash is another");
}

std::string scalar(const YAML::Node& node, const std::string& where, const std::string& field) {
  if (!node.IsScalar()) throw std::invalid_argument(where + "." + field + " is not text");
  return node.Scalar();
}

// Equal sizes, every byte looked at whatever the first difference.
bool same(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept {
  if (a.size() != b.size()) return false;
  volatile uint8_t differ = 0;
  for (size_t i = 0; i < a.size(); ++i) differ = differ | (a[i] ^ b[i]);
  return differ == 0;
}

}  // namespace

std::vector<Token> tokens_from(const YAML::Node& node) {
  std::vector<Token> tokens;
  if (!node.IsDefined() || node.IsNull()) return tokens;
  if (!node.IsSequence()) throw std::invalid_argument("admin.tokens is not a list of {subject, name, sha3_256, scopes}");
  for (size_t i = 0; i < node.size(); ++i) {
    const auto where = "admin.tokens[" + std::to_string(i) + "]";
    const auto& entry = node[i];
    if (!entry.IsMap()) throw std::invalid_argument(where + " is not a map of subject, name, sha3_256 and scopes");
    Token token;
    bool hashed = false;
    for (const auto& field : entry) {
      const auto name = field.first.as<std::string>();
      const auto& value = field.second;
      if (name == "subject") {
        token.subject = scalar(value, where, name);
      } else if (name == "name") {
        token.name = scalar(value, where, name);
      } else if (name == key) {
        auto digest = encoding::unhex(scalar(value, where, name));
        if (!digest || digest->size() != digest_bytes) throw std::invalid_argument(where + ".sha3_256 is not 32 bytes of hex");
        token.digest = std::move(*digest);
        hashed = true;
      } else if (name == "scopes") {
        if (!value.IsSequence()) throw std::invalid_argument(where + ".scopes is not a list");
        for (size_t s = 0; s < value.size(); ++s) token.scopes.push_back(scalar(value[s], where, "scopes[" + std::to_string(s) + "]"));
      } else {
        throw std::invalid_argument(where + " has " + name + ", which is not subject, name, sha3_256 or scopes");
      }
    }
    if (token.subject.empty()) throw std::invalid_argument(where + " has no subject");
    if (!hashed) throw std::invalid_argument(where + " has no sha3_256");
    tokens.push_back(std::move(token));
  }
  return tokens;
}

NewToken make_token(crypto::Entropy& entropy, const crypto::Hash& sha3_256, const std::string& subject, const std::optional<std::string>& name,
                    const std::vector<std::string>& scopes) {
  if (subject.empty()) throw std::invalid_argument("a token needs a subject");
  check_hash(sha3_256);
  crypto::Bytes bytes(token_bytes);
  entropy.fill(bytes);
  NewToken made;
  made.text = encoding::base64url(bytes);
  const auto digest = sha3_256.digest(std::span(reinterpret_cast<const uint8_t*>(made.text.data()), made.text.size()));

  // The emitter quotes what YAML would otherwise read as something else.
  YAML::Emitter out;
  out << YAML::Flow << YAML::BeginMap << YAML::Key << "subject" << YAML::Value << subject;
  if (name) out << YAML::Key << "name" << YAML::Value << *name;
  out << YAML::Key << key << YAML::Value << encoding::hex(digest);
  out << YAML::Key << "scopes" << YAML::Value << YAML::Flow << YAML::BeginSeq;
  for (const auto& scope : scopes) out << scope;
  out << YAML::EndSeq << YAML::EndMap;
  made.line = std::string("- ") + out.c_str();
  return made;
}

TokenVerifier::TokenVerifier(TokenStore& store, const crypto::Hash& sha3_256) : _store(store), _hash(sha3_256) {
  check_hash(_hash);
  reload();
}

void TokenVerifier::reload() {
  auto tokens = std::make_shared<std::vector<Token>>(_store.tokens());
  // Unordered: GCC 14 at -O3 on x86-64 warns falsely (stringop-overread) on a set of byte vectors' compare.
  std::unordered_set<std::string> digests;
  for (const auto& token : *tokens) {
    if (token.subject.empty()) throw std::invalid_argument("a configured token has no subject");
    if (token.digest.size() != _hash.size())
      throw std::invalid_argument("the token for " + token.subject + " has a digest of " + std::to_string(token.digest.size()) + " bytes, not " +
                                  std::to_string(_hash.size()));
    if (!digests.emplace(token.digest.begin(), token.digest.end()).second)
      throw std::invalid_argument("the token for " + token.subject + " is configured twice");
  }
  contract::Lock lock(_mutex);
  _tokens = std::move(tokens);
}

size_t TokenVerifier::size() const {
  contract::Lock lock(_mutex);
  return _tokens ? _tokens->size() : 0;
}

void TokenVerifier::verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  std::shared_ptr<const std::vector<Token>> tokens;
  {
    contract::Lock lock(_mutex);
    tokens = _tokens;
  }
  const auto digest = _hash.digest(std::span(reinterpret_cast<const uint8_t*>(credential.data()), credential.size()));
  // Every digest is compared, so the time taken does not say how far down the list a match was.
  const Token* match = nullptr;
  for (const auto& token : *tokens)
    if (same(digest, token.digest)) match = &token;
  Verdict verdict;
  if (credential.empty()) {
    verdict.why = "an empty token";
  } else if (match) {
    verdict.kind = Verdict::Kind::resolved;
    verdict.principal.subject = match->subject;
    verdict.principal.name = match->name;
    verdict.principal.scopes = match->scopes;
  } else {
    verdict.why = "no configured token matches";
  }
  boost::asio::post(executor, [done = std::move(done), verdict = std::move(verdict)]() mutable { done(std::move(verdict)); });
}

}  // namespace dannan::admin
