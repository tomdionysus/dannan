//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The configured-token verifier and its tool's line (TODO/2026-12-13-admin-kit-note.md, "TokenVerifier";
// the 0.16.0 design's IoC section: the tokens come through a store port, the bytes through Entropy).

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/admin/tokens.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/encoding/base.h"

namespace dannan::admin {
namespace {

struct Store final : TokenStore {
  std::vector<Token> held;
  bool broken = false;
  int reads = 0;
  std::vector<Token> tokens() override {
    ++reads;
    if (broken) throw std::runtime_error("the configuration could not be read");
    return held;
  }
};

// Fills with one byte value, counting up from `next`, so a token is known in advance.
struct Counting final : crypto::Entropy {
  uint8_t next = 0;
  void fill(std::span<uint8_t> out) override {
    for (auto& b : out) b = next++;
  }
};

crypto::Bytes digest_of(const crypto::Hash& hash, const std::string& text) {
  return hash.digest(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

struct Fixture : ::testing::Test {
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  boost::asio::io_context io;
  Store store;

  Token token(const std::string& text, const std::string& subject, std::vector<std::string> scopes, std::optional<std::string> name = std::nullopt) {
    return Token{subject, std::move(name), digest_of(sha3, text), std::move(scopes)};
  }

  Verdict verdict(TokenVerifier& verifier, const std::string& credential) {
    std::optional<Verdict> got;
    verifier.verify(credential, io.get_executor(), [&](Verdict v) { got = std::move(v); });
    io.restart();
    io.run();
    if (!got) throw std::logic_error("no verdict");
    return *got;
  }
};

using AdminTokens = Fixture;

TEST_F(AdminTokens, AConfiguredTokenResolvesToItsSubjectNameAndScopes) {
  store.held = {token("tok-a", "ops", {"dannan:read", "dannan:write"}, "Operations"), token("tok-b", "ci", {"dannan:read"})};
  TokenVerifier verifier(store, sha3);
  EXPECT_EQ(verifier.size(), 2u);

  const auto a = verdict(verifier, "tok-a");
  ASSERT_EQ(a.kind, Verdict::Kind::resolved);
  EXPECT_EQ(a.principal.subject, "ops");
  EXPECT_EQ(a.principal.name, std::optional<std::string>("Operations"));
  EXPECT_EQ(a.principal.scopes, (std::vector<std::string>{"dannan:read", "dannan:write"}));
  // A configured token says nothing of a sign-on, so step-up refuses it, and it does not expire.
  EXPECT_FALSE(a.principal.acr);
  EXPECT_FALSE(a.principal.auth_time_unix_ms);
  EXPECT_FALSE(a.expires_unix_ms);

  const auto b = verdict(verifier, "tok-b");
  ASSERT_EQ(b.kind, Verdict::Kind::resolved);
  EXPECT_EQ(b.principal.subject, "ci");
  EXPECT_FALSE(b.principal.name);
}

TEST_F(AdminTokens, AnUnknownOrEmptyTokenIsUnresolvedAndItsWhyHoldsNoToken) {
  store.held = {token("tok-a", "ops", {"dannan:read"})};
  TokenVerifier verifier(store, sha3);
  for (const std::string credential : {"tok-b", "tok-a ", "TOK-A", ""}) {
    const auto v = verdict(verifier, credential);
    EXPECT_EQ(v.kind, Verdict::Kind::unresolved) << credential;
    EXPECT_FALSE(v.why.empty());
    if (!credential.empty()) {
      EXPECT_EQ(v.why.find(credential), std::string::npos) << v.why;
    }
  }
}

TEST_F(AdminTokens, NoTokensConfiguredResolvesNothing) {
  TokenVerifier verifier(store, sha3);
  EXPECT_EQ(verifier.size(), 0u);
  EXPECT_EQ(verdict(verifier, "anything").kind, Verdict::Kind::unresolved);
}

TEST_F(AdminTokens, TheVerdictIsPostedNeverCalledInline) {
  store.held = {token("tok-a", "ops", {"dannan:read"})};
  TokenVerifier verifier(store, sha3);
  bool called = false;
  verifier.verify("tok-a", io.get_executor(), [&](Verdict) { called = true; });
  EXPECT_FALSE(called);
  io.run();
  EXPECT_TRUE(called);
}

TEST_F(AdminTokens, AReloadServesTheStoresNewTokens) {
  store.held = {token("tok-a", "ops", {"dannan:read"})};
  TokenVerifier verifier(store, sha3);
  EXPECT_EQ(store.reads, 1);

  store.held = {token("tok-c", "ops", {"dannan:admin"})};
  verifier.reload();
  EXPECT_EQ(store.reads, 2);
  EXPECT_EQ(verdict(verifier, "tok-a").kind, Verdict::Kind::unresolved);
  const auto c = verdict(verifier, "tok-c");
  ASSERT_EQ(c.kind, Verdict::Kind::resolved);
  EXPECT_EQ(c.principal.scopes, std::vector<std::string>{"dannan:admin"});
}

TEST_F(AdminTokens, AReloadThatFailsKeepsTheTokensInForce) {
  store.held = {token("tok-a", "ops", {"dannan:read"})};
  TokenVerifier verifier(store, sha3);

  store.broken = true;
  EXPECT_THROW(verifier.reload(), std::runtime_error);
  store.broken = false;

  // Each refusal, after a good list was in force.
  const std::vector<std::vector<Token>> refused = {
      {token("tok-b", "", {"dannan:read"})},                                       // an empty subject
      {Token{"ops", std::nullopt, crypto::Bytes(31, 1), {"dannan:read"}}},         // a digest too short
      {token("tok-b", "ops", {"dannan:read"}), token("tok-b", "ci", {"x:read"})},  // one digest twice
  };
  for (const auto& list : refused) {
    store.held = list;
    EXPECT_THROW(verifier.reload(), std::invalid_argument);
    EXPECT_EQ(verifier.size(), 1u);
    EXPECT_EQ(verdict(verifier, "tok-a").kind, Verdict::Kind::resolved);
    EXPECT_EQ(verdict(verifier, "tok-b").kind, Verdict::Kind::unresolved);
  }
}

TEST_F(AdminTokens, ABadListAtConstructionIsRefused) {
  store.held = {token("tok-a", "", {"dannan:read"})};
  EXPECT_THROW(TokenVerifier(store, sha3), std::invalid_argument);
  store.broken = true;
  EXPECT_THROW(TokenVerifier(store, sha3), std::runtime_error);
}

// The design's Q2: a token is kept as its SHA3-256. A SHA-256 digest of the same token, the same size, is
// not taken for it.
TEST_F(AdminTokens, ATokenConfiguredByItsSha256DigestDoesNotResolve) {
  const crypto::openssl::EvpHash sha256(crypto::algorithm::sha256);
  store.held = {Token{"ops", std::nullopt, digest_of(sha256, "tok-a"), {"dannan:read"}}};
  TokenVerifier verifier(store, sha3);
  EXPECT_EQ(verdict(verifier, "tok-a").kind, Verdict::Kind::unresolved);
}

// The configuration's key names the hash, so a verifier on any other is refused, even one of the same size.
TEST_F(AdminTokens, AVerifierOnAHashOtherThanSha3_256IsRefused) {
  const crypto::openssl::EvpHash sha256(crypto::algorithm::sha256);
  const crypto::openssl::EvpHash sha3_512(crypto::algorithm::sha3_512);
  EXPECT_THROW(TokenVerifier(store, sha256), std::invalid_argument);
  EXPECT_THROW(TokenVerifier(store, sha3_512), std::invalid_argument);
}

TEST(AdminTokensFrom, ReadsEachEntryWithItsHexDigest) {
  const std::string a(64, 'a');
  const std::string b = "00112233445566778899AABBCCDDEEFF00112233445566778899aabbccddeeff";
  const auto node = YAML::Load("- {subject: ops, name: Operations, sha3_256: " + a + ", scopes: [dannan:read, dannan:write]}\n" +
                               "- {subject: ci, sha3_256: " + b + ", scopes: []}\n");
  const auto tokens = tokens_from(node);
  ASSERT_EQ(tokens.size(), 2u);
  EXPECT_EQ(tokens[0].subject, "ops");
  EXPECT_EQ(tokens[0].name, std::optional<std::string>("Operations"));
  EXPECT_EQ(tokens[0].digest, crypto::Bytes(32, 0xaa));
  EXPECT_EQ(tokens[0].scopes, (std::vector<std::string>{"dannan:read", "dannan:write"}));
  EXPECT_EQ(tokens[1].subject, "ci");
  EXPECT_FALSE(tokens[1].name);
  EXPECT_EQ(encoding::hex(tokens[1].digest), "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff");
  EXPECT_TRUE(tokens[1].scopes.empty());
}

TEST(AdminTokensFrom, NoNodeOrANullOneIsNone) {
  EXPECT_TRUE(tokens_from(YAML::Node()).empty());
  EXPECT_TRUE(tokens_from(YAML::Load("~")).empty());
  EXPECT_TRUE(tokens_from(YAML::Load("[]")).empty());
}

TEST(AdminTokensFrom, RefusesEveryOtherShapeNamingTheEntry) {
  const std::string h(64, '0');
  const std::vector<std::string> refused = {
      "{subject: ops}",                                                        // not a sequence
      "[ops]",                                                                 // an entry not a map
      "[{sha3_256: " + h + ", scopes: []}]",                                   // no subject
      "[{subject: '', sha3_256: " + h + ", scopes: []}]",                      // an empty subject
      "[{subject: ops, scopes: []}]",                                          // no hash
      "[{subject: ops, sha3_256: " + h.substr(2) + ", scopes: []}]",           // 31 bytes
      "[{subject: ops, sha3_256: " + h + "0, scopes: []}]",                    // odd hex
      "[{subject: ops, sha3_256: " + std::string(64, 'g') + ", scopes: []}]",  // not hex
      "[{subject: ops, sha3_256: " + h + ", scope: [dannan:read]}]",           // a misspelt key
      "[{subject: ops, sha3_256: " + h + ", scopes: dannan:read}]",            // scopes not a list
      "[{subject: ops, sha3_256: " + h + ", scopes: [[a]]}]",                  // a scope not a scalar
      "[{subject: [ops], sha3_256: " + h + ", scopes: []}]",                   // a subject not a scalar
      "[{subject: ops, name: {a: b}, sha3_256: " + h + ", scopes: []}]",       // a name not a scalar
      "[{subject: ops, sha256: " + h + ", scopes: []}]",                       // the SHA-256 key, not this hash's
  };
  for (const auto& text : refused) {
    try {
      tokens_from(YAML::Load(text));
      ADD_FAILURE() << "taken: " << text;
    } catch (const std::invalid_argument& e) {
      // A refused entry is named by its place.
      if (text.front() == '[') {
        EXPECT_NE(std::string(e.what()).find("admin.tokens[0]"), std::string::npos) << e.what();
      }
    }
  }
}

TEST(AdminMakeToken, IsThirtyTwoEntropyBytesAsBase64UrlWithALineHoldingItsHash) {
  const crypto::openssl::EvpHash sha3(crypto::algorithm::sha3_256);
  Counting entropy;
  const auto made = make_token(entropy, sha3, "ops", std::string("Operations: on call"), {"dannan:read", "dannan:admin"});

  crypto::Bytes expected(32);
  for (size_t i = 0; i < 32; ++i) expected[i] = static_cast<uint8_t>(i);
  EXPECT_EQ(made.text, encoding::base64url(expected));
  EXPECT_EQ(made.text.size(), 43u);
  EXPECT_EQ(entropy.next, 32);

  // The line is one entry, read back by tokens_from as the token it was made for, the name quoted as YAML needs.
  ASSERT_EQ(made.line.rfind("- {", 0), 0u) << made.line;
  EXPECT_NE(made.line.find("sha3_256: "), std::string::npos) << made.line;
  EXPECT_EQ(made.line.find('\n'), std::string::npos) << made.line;
  const auto tokens = tokens_from(YAML::Load(made.line));
  ASSERT_EQ(tokens.size(), 1u);
  EXPECT_EQ(tokens[0].subject, "ops");
  EXPECT_EQ(tokens[0].name, std::optional<std::string>("Operations: on call"));
  EXPECT_EQ(tokens[0].digest, digest_of(sha3, made.text));
  EXPECT_EQ(tokens[0].scopes, (std::vector<std::string>{"dannan:read", "dannan:admin"}));

  // And the verifier resolves the token from that line.
  struct Line final : TokenStore {
    std::vector<Token> held;
    std::vector<Token> tokens() override { return held; }
  } store;
  store.held = tokens;
  TokenVerifier verifier(store, sha3);
  boost::asio::io_context io;
  std::optional<Verdict> got;
  verifier.verify(made.text, io.get_executor(), [&](Verdict v) { got = v; });
  io.run();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Verdict::Kind::resolved);
  EXPECT_EQ(got->principal.subject, "ops");

  // No name: the key is left out.
  const auto plain = make_token(entropy, sha3, "ci", std::nullopt, {});
  EXPECT_EQ(plain.line.find("name"), std::string::npos) << plain.line;
  EXPECT_NE(plain.text, made.text);
  EXPECT_FALSE(tokens_from(YAML::Load(plain.line))[0].name);
}

TEST(AdminMakeToken, RefusesAnEmptySubjectOrAHashNotSha3_256) {
  const crypto::openssl::EvpHash sha3(crypto::algorithm::sha3_256);
  const crypto::openssl::EvpHash sha256(crypto::algorithm::sha256);
  const crypto::openssl::EvpHash sha512(crypto::algorithm::sha512);
  Counting entropy;
  EXPECT_THROW(make_token(entropy, sha3, "", std::nullopt, {}), std::invalid_argument);
  EXPECT_THROW(make_token(entropy, sha256, "ops", std::nullopt, {}), std::invalid_argument);
  EXPECT_THROW(make_token(entropy, sha512, "ops", std::nullopt, {}), std::invalid_argument);
  // Nothing is drawn for a token that is refused.
  EXPECT_EQ(entropy.next, 0);
}

}  // namespace
}  // namespace dannan::admin
