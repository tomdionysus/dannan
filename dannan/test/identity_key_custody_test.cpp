//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Node key custody, the early slice of step 10 (TODO/ACTIVE.md,
// "Foundations for the stack"): the node's private key and the seal root
// hosted systems derive node-local keys from, sealed on disk under a root
// that is never there in clear: a systemd credential, or a typed
// passphrase stretched with Argon2id. A wrong root and an altered file are
// refused alike; custody is never replaced. Version 2 (0.15.0) works through
// the crypto Suite; version 1 is upgraded, never opened.

#include <gtest/gtest.h>

#include <cerrno>
#include <fstream>
#include <functional>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/argon2.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/key_custody.h"
#include "dannan/identity/sealed_counters.h"
#include "dannan/identity/signing.h"
#include "dannan/net/codec.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/custody_v1.h"
#include "dannan/test/fixtures/environment.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
using test::write_v1;

namespace {

// Light costs: the tests prove the shape, not the hardness.
const Argon2Costs light{1024, 1, 1};

Secret phrase(const std::string& text) { return Secret(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size())); }

std::span<const uint8_t> text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

void put_credential(const std::filesystem::path& directory, const std::string& name, const Secret& root) {
  std::filesystem::create_directories(directory);
  std::ofstream(directory / name, std::ios::binary).write(reinterpret_cast<const char*>(root.reveal().data()), static_cast<std::streamsize>(root.size()));
}

std::string file_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

std::filesystem::path custody_file(const std::filesystem::path& state) { return state / "identity" / "custody"; }

TEST(Argon2id, IsDeterministicPerSaltAndCosts) {
  const std::array<uint8_t, 16> salt{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  const auto password = phrase("correct horse");
  const auto a = argon2id(password.reveal(), salt, light);
  EXPECT_EQ(a.size(), 32u);
  EXPECT_TRUE(a == argon2id(password.reveal(), salt, light));
  auto other_salt = salt;
  other_salt[0] = 9;
  EXPECT_FALSE(a == argon2id(password.reveal(), other_salt, light));
  EXPECT_FALSE(a == argon2id(phrase("correct horsf").reveal(), salt, light));
  EXPECT_FALSE(a == argon2id(password.reveal(), salt, Argon2Costs{2048, 1, 1}));
  EXPECT_EQ(argon2id(password.reveal(), salt, light, 64).size(), 64u);
  EXPECT_THROW(argon2id(password.reveal(), std::span<const uint8_t>(salt.data(), 4), light), std::invalid_argument);
}

// An empty password is a password (RFC 9106: length 0 allowed): a sign-in that submits nothing is
// verified and refused, never thrown at (found by item 11's tests, 2026-11-23).
TEST(Argon2id, AnEmptyPasswordIsAPassword) {
  const std::array<uint8_t, 16> salt{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  const auto empty = argon2id({}, salt, light);
  EXPECT_EQ(empty.size(), 32u);
  EXPECT_TRUE(empty == argon2id(std::span<const uint8_t>(), salt, light));
  const std::array<uint8_t, 1> zero{0};
  EXPECT_FALSE(empty == argon2id(zero, salt, light));
}

// RFC 9106's test vector for Argon2id, so the parameters mean what they
// say everywhere they are used.
TEST(Argon2id, MatchesRfc9106) {
  const std::vector<uint8_t> password(32, 0x01);
  const std::vector<uint8_t> salt(16, 0x02);
  const std::vector<uint8_t> secret(8, 0x03);
  const std::vector<uint8_t> associated(12, 0x04);
  const auto tag = argon2id(password, salt, Argon2Costs{32, 3, 4}, 32, secret, associated);
  EXPECT_EQ(hex(tag.reveal()), "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659");
}

// Costs from a file or a record are checked against a ceiling before anything is spent; the
// ceiling is the caller's (Argon2Limits), and costs the caller chooses are held only to being
// well formed (0.13.0, the audit).
TEST(Argon2id, RefusesCostsBeyondTheCeiling) {
  const std::array<uint8_t, 16> salt{};
  EXPECT_TRUE(Argon2Costs{}.valid());
  EXPECT_FALSE((Argon2Costs{Argon2Costs::max_memory_kib + 1, 1, 1}.valid()));
  EXPECT_FALSE((Argon2Costs{1024, Argon2Costs::max_iterations + 1, 1}.valid()));
  EXPECT_FALSE((Argon2Costs{1u << 20, 1, Argon2Costs::max_lanes + 1}.valid()));
  EXPECT_FALSE((Argon2Costs{1024, 0, 1}.valid()));
  // Past the default ceiling, well formed all the same; a caller's own limits admit it.
  const Argon2Costs heavy{1024, Argon2Costs::max_iterations + 1, 1};
  EXPECT_TRUE(heavy.well_formed());
  EXPECT_FALSE(Argon2Limits{}.admit(heavy));
  Argon2Limits raised;
  raised.max_iterations = 128;
  EXPECT_TRUE(raised.admit(heavy));
  // A caller's own costs past the ceiling are computed (cheap ones here: many passes over 1 MiB).
  EXPECT_EQ(argon2id(phrase("p").reveal(), salt, heavy).size(), 32u);
  // What Argon2id cannot do is still refused.
  EXPECT_THROW(argon2id(phrase("p").reveal(), salt, Argon2Costs{1024, 0, 1}), std::invalid_argument);
  EXPECT_THROW(argon2id(phrase("p").reveal(), salt, Argon2Costs{4, 1, 1}), std::invalid_argument);
}

// The credential's directory and the passphrase come from the environment the root hands in.
TEST(KeyCustody, ACredentialIsFoundWhereTheEnvironmentSays) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::StandardSuite crypto;
  test::GivenEnvironment environment({{"CREDENTIALS_DIRECTORY", (dir.path() / "credentials").string()}});
  const auto source = KeySource::systemd_credential("node-key", environment);
  const auto root = KeyCustody::create(files, dir.path(), source, crypto.suite());
  ASSERT_TRUE(root);
  put_credential(dir.path() / "credentials", "node-key", *root);
  EXPECT_NO_THROW((void)KeyCustody::open(files, dir.path(), source, crypto.suite()));
  // Unset: the source is made, and opening says what is missing.
  const auto unset = KeySource::systemd_credential("node-key", test::GivenEnvironment());
  try {
    (void)KeyCustody::open(files, dir.path(), unset, crypto.suite());
    ADD_FAILURE() << "opened with no credentials directory";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("CREDENTIALS_DIRECTORY is unset"), std::string::npos) << error.what();
  }
}

TEST(KeyCustody, APassphraseVariableIsReadAtEachOpen) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::StandardSuite crypto;
  test::GivenEnvironment environment({{"PHRASE", "correct horse"}});
  const auto source = KeySource::passphrase_variable(environment, "PHRASE", light);
  (void)KeyCustody::create(files, dir.path(), source, crypto.suite());
  EXPECT_NO_THROW((void)KeyCustody::open(files, dir.path(), source, crypto.suite()));
  environment.values["PHRASE"] = "another";
  EXPECT_THROW((void)KeyCustody::open(files, dir.path(), source, crypto.suite()), std::runtime_error);
  for (const bool set : {true, false}) {
    environment.values.clear();
    if (set) environment.values["PHRASE"] = "";
    try {
      (void)KeyCustody::open(files, dir.path(), source, crypto.suite());
      ADD_FAILURE() << "opened with no passphrase";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(std::string(error.what()).find("PHRASE is empty"), std::string::npos) << error.what();
    }
  }
}

// An empty passphrase is a passphrase (0.13.0, the audit; RFC 9106 allows it), and custody's
// node key is the Suite's identity algorithm, ML-DSA-65 in the stack's.
TEST(KeyCustody, AnEmptyPassphraseAndTheSuitesNodeKey) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  const auto source = KeySource::typed_passphrase([] { return phrase(""); }, light);
  ASSERT_NO_THROW(KeyCustody::create(files, dir.path(), source, suite));
  const auto custody = KeyCustody::open(files, dir.path(), source, suite);
  EXPECT_EQ(custody.algorithm(), crypto::algorithm::ml_dsa_65);
  EXPECT_EQ(custody.public_key(), suite.identity.public_key(custody.node_key()));
  const auto message = std::vector<uint8_t>{1, 2, 3};
  EXPECT_TRUE(suite.verifier.verify(custody.public_key(), message, custody.sign(message)));
  EXPECT_THROW(KeyCustody::open(files, dir.path(), KeySource::typed_passphrase([] { return phrase("x"); }, light), suite), std::runtime_error);
}

// Custody's costs are held to the limits it is opened with: create refuses costs those limits
// would not admit, since nothing could open what it made.
TEST(KeyCustody, CostsPastItsOwnLimitsAreRefusedAtCreate) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  auto source = KeySource::typed_passphrase([] { return phrase("p"); }, Argon2Costs{1024, Argon2Costs::max_iterations + 1, 1});
  EXPECT_THROW(KeyCustody::create(files, dir.path(), source, crypto.suite()), std::invalid_argument);
  EXPECT_FALSE(KeyCustody::exists(files, dir.path()));
  source.limits.max_iterations = 128;
  ASSERT_NO_THROW(KeyCustody::create(files, dir.path(), source, crypto.suite()));
  EXPECT_NO_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()));
}

TEST(KeyCustody, MadeUnderACredentialOpensUnderIt) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("dannan-node-key", credentials);
  EXPECT_FALSE(KeyCustody::exists(files, dir.path()));
  const auto root = KeyCustody::create(files, dir.path(), source, suite);
  ASSERT_TRUE(root);
  EXPECT_EQ(root->size(), 32u);
  EXPECT_TRUE(KeyCustody::exists(files, dir.path()));
  put_credential(credentials, "dannan-node-key", *root);
  const auto custody = KeyCustody::open(files, dir.path(), source, suite);
  // The same key every start.
  EXPECT_EQ(KeyCustody::open(files, dir.path(), source, suite).public_key(), custody.public_key());
  const auto message = std::vector<uint8_t>{1, 2, 3};
  EXPECT_TRUE(suite.verifier.verify(custody.public_key(), message, custody.sign(message)));
}

// The root is never on disk in clear, and neither is anything under it.
TEST(KeyCustody, NothingIsOnDiskInClear) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::systemd_credential("k", dir.path() / "credentials");
  const auto root = KeyCustody::create(files, dir.path(), source, crypto.suite());
  put_credential(dir.path() / "credentials", "k", *root);
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  const auto bytes = file_bytes(custody_file(dir.path()));
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(bytes.substr(0, 8), "DNNKEY02");
  const std::string key(reinterpret_cast<const char*>(custody.node_key().reveal().data()), custody.node_key().size());
  const std::string raw(reinterpret_cast<const char*>(root->reveal().data()), root->size());
  EXPECT_EQ(bytes.find(key), std::string::npos);
  EXPECT_EQ(bytes.find(raw), std::string::npos);
}

TEST(KeyCustody, AWrongRootOrAnAlteredFileIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  const auto root = KeyCustody::create(files, dir.path(), source, crypto.suite());
  put_credential(credentials, "k", Secret::random(32));
  EXPECT_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()), std::runtime_error);
  put_credential(credentials, "k", *root);
  EXPECT_NO_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()));
  const auto path = custody_file(dir.path());
  const auto bytes = file_bytes(path);
  for (const size_t at : {size_t{12}, bytes.size() - 1}) {
    auto altered = bytes;
    altered[at] = static_cast<char>(altered[at] ^ 1);
    std::ofstream(path, std::ios::binary) << altered;
    EXPECT_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()), std::runtime_error) << at;
  }
}

// A cluster is one algorithm: custody holding another's node key says so rather than signing
// with a key no peer will take.
TEST(KeyCustody, ANodeKeyOfAnotherAlgorithmIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite ecdsa(crypto::algorithm::es256);
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::typed_passphrase([] { return phrase("p"); }, light);
  (void)KeyCustody::create(files, dir.path(), source, ecdsa.suite());
  EXPECT_EQ(KeyCustody::open(files, dir.path(), source, ecdsa.suite()).algorithm(), crypto::algorithm::es256);
  try {
    (void)KeyCustody::open(files, dir.path(), source, crypto.suite());
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("algorithm"), std::string::npos) << error.what();
  }
}

// A missing credential, or custody that was never made, says so in the
// operator's terms (discipline 3).
TEST(KeyCustody, SaysWhatIsMissing) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::systemd_credential("absent", dir.path() / "credentials");
  try {
    (void)KeyCustody::open(files, dir.path(), source, crypto.suite());
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("no key custody"), std::string::npos) << error.what();
  }
  (void)KeyCustody::create(files, dir.path(), source, crypto.suite());
  try {
    (void)KeyCustody::open(files, dir.path(), source, crypto.suite());
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("absent"), std::string::npos) << error.what();
  }
}

TEST(KeyCustody, IsNeverReplaced) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::systemd_credential("k", dir.path() / "credentials");
  (void)KeyCustody::create(files, dir.path(), source, crypto.suite());
  EXPECT_THROW(KeyCustody::create(files, dir.path(), source, crypto.suite()), std::runtime_error);
}

// Without systemd credentials: a passphrase typed at each start,
// stretched with Argon2id under the salt and costs the file records.
TEST(KeyCustody, MadeUnderAPassphraseOpensUnderIt) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  int asked = 0;
  const auto source = KeySource::typed_passphrase(
      [&] {
        ++asked;
        return phrase("a long passphrase");
      },
      light);
  EXPECT_FALSE(KeyCustody::create(files, dir.path(), source, crypto.suite()));
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  EXPECT_EQ(asked, 2);
  const auto wrong = KeySource::typed_passphrase([] { return phrase("a long passphrasf"); }, light);
  EXPECT_THROW(KeyCustody::open(files, dir.path(), wrong, crypto.suite()), std::runtime_error);
  // Each source opens only what it made.
  EXPECT_THROW(KeyCustody::open(files, dir.path(), KeySource::systemd_credential("k", dir.path() / "credentials"), crypto.suite()), std::runtime_error);
  (void)custody;
}

// A crafted file asking for a terabyte is refused before the passphrase is
// asked for or a byte spent.
TEST(KeyCustody, RefusesCraftedCostsBeforeSpendingAnything) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  net::Writer header;
  header.raw(text("DNNKEY02"));
  header.u8(static_cast<uint8_t>(KeySource::Kind::passphrase));
  header.u32(0xffffffffu);
  header.u32(1);
  header.u32(1);
  header.fixed(std::array<uint8_t, 16>{});
  header.fixed(std::array<uint8_t, 16>{});
  header.fixed(std::array<uint8_t, 12>{});
  header.bytes(net::Bytes(24, 0));
  std::filesystem::create_directories(dir.path() / "identity");
  std::ofstream(custody_file(dir.path()), std::ios::binary)
      .write(reinterpret_cast<const char*>(header.data().data()), static_cast<std::streamsize>(header.data().size()));
  bool asked = false;
  const auto source = KeySource::typed_passphrase([&] {
    asked = true;
    return phrase("p");
  });
  EXPECT_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()), std::runtime_error);
  EXPECT_FALSE(asked);
}

// Keys for hosted systems' node-local use (Dagda seals its node-local
// domain keys under one): one per label and size, the same every start, in secure
// memory, through the Suite's Kdf, and never the node key.
TEST(KeyCustody, DerivesNodeLocalKeysByLabel) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::typed_passphrase([] { return phrase("p"); }, light);
  (void)KeyCustody::create(files, dir.path(), source, crypto.suite());
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  const auto a = custody.derive("dagda/node-local/1");
  EXPECT_EQ(a.size(), 32u);
  EXPECT_EQ(custody.derive("dagda/node-local/1", 48).size(), 48u);
  EXPECT_TRUE(a == KeyCustody::open(files, dir.path(), source, crypto.suite()).derive("dagda/node-local/1"));
  EXPECT_FALSE(a == custody.derive("lugh/keyring/1"));
  const crypto::openssl::EvpHkdf sha256(crypto::algorithm::sha256);
  EXPECT_FALSE(a == custody.derive(sha256, "dagda/node-local/1"));
  EXPECT_THROW(custody.derive(""), std::invalid_argument);
  EXPECT_THROW(custody.derive(sha256, ""), std::invalid_argument);
}

// Every primitive is the Suite's: the key made by its Signer, sealed by its Aead under its Kdf,
// the passphrase stretched by its password hash, the randomness from its Entropy.
TEST(KeyCustody, WorksThroughTheSuite) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto& s = crypto.suite();
  test::CountingEntropy entropy(s.entropy);
  test::CountingSigner signer(s.identity);
  test::CountingKdf kdf(s.kdf);
  test::CountingAead aead(s.frames);
  test::CountingPasswordHash passwords(s.passwords);
  const crypto::Suite counted{entropy, s.exchange, signer, s.verifier, aead, kdf, s.mac, s.hash, s.certificates, passwords, s.tls, s.kdf_v1};
  const auto source = KeySource::typed_passphrase([] { return phrase("p"); }, light);
  (void)KeyCustody::create(files, dir.path(), source, counted);
  EXPECT_GE(signer.calls(), 1u);
  EXPECT_GE(aead.calls(), 1u);
  EXPECT_GE(kdf.calls(), 1u);
  EXPECT_GE(passwords.calls(), 1u);
  EXPECT_GE(entropy.calls(), 1u);
  const auto sealed = aead.calls();
  const auto stretched = passwords.calls();
  const auto custody = KeyCustody::open(files, dir.path(), source, counted);
  EXPECT_GT(aead.calls(), sealed);
  EXPECT_GT(passwords.calls(), stretched);
  const auto derived = kdf.calls();
  (void)custody.derive("x/1");
  EXPECT_EQ(kdf.calls(), derived + 1);
  const auto signed_before = signer.calls();
  (void)custody.sign(std::vector<uint8_t>{1});
  EXPECT_EQ(signer.calls(), signed_before + 1);
}

// Adopting (0.13.0, Lugh's P8.1): custody made under a root the operator already holds, a
// credential already sealed and loaded, so an install keeps its one credential and nothing new is
// ever in clear or handed back to seal.
TEST(KeyCustody, AdoptedUnderALoadedCredentialOpensUnderIt) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("lugh-master-key", credentials);
  const auto existing = Secret::random(32);
  put_credential(credentials, "lugh-master-key", existing);
  KeyCustody::adopt(files, dir.path(), source, crypto.suite());
  EXPECT_TRUE(KeyCustody::exists(files, dir.path()));
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  EXPECT_EQ(custody.algorithm(), crypto::algorithm::ml_dsa_65);
  EXPECT_EQ(KeyCustody::open(files, dir.path(), source, crypto.suite()).public_key(), custody.public_key());
  EXPECT_TRUE(custody.derive("lugh/keyring/1") == KeyCustody::open(files, dir.path(), source, crypto.suite()).derive("lugh/keyring/1"));
  // Under that root and no other.
  put_credential(credentials, "lugh-master-key", Secret::random(32));
  EXPECT_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()), std::runtime_error);
}

// The root as an operator may have typed it, 64 hex digits and a line end, is the same root.
TEST(KeyCustody, AdoptsACredentialWrittenInHex) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  const auto existing = Secret::random(32);
  const auto digits = hex(existing.reveal()) + "\n";
  std::filesystem::create_directories(credentials);
  std::ofstream(credentials / "k", std::ios::binary) << digits;
  KeyCustody::adopt(files, dir.path(), source, crypto.suite());
  put_credential(credentials, "k", existing);
  EXPECT_NO_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()));
}

TEST(KeyCustody, AdoptedNothingIsOnDiskInClear) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::systemd_credential("k", dir.path() / "credentials");
  const auto existing = Secret::random(32);
  put_credential(dir.path() / "credentials", "k", existing);
  KeyCustody::adopt(files, dir.path(), source, crypto.suite());
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  const auto bytes = file_bytes(custody_file(dir.path()));
  const auto& pkcs8 = custody.node_key();
  EXPECT_EQ(bytes.find(std::string(reinterpret_cast<const char*>(pkcs8.reveal().data()), pkcs8.size())), std::string::npos);
  EXPECT_EQ(bytes.find(std::string(reinterpret_cast<const char*>(existing.reveal().data()), existing.size())), std::string::npos);
}

// Never replaced, as create: adopting over custody that exists throws and leaves it as it was.
TEST(KeyCustody, AdoptNeverReplacesCustody) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  const auto existing = Secret::random(32);
  put_credential(credentials, "k", existing);
  KeyCustody::adopt(files, dir.path(), source, crypto.suite());
  const auto key = KeyCustody::open(files, dir.path(), source, crypto.suite()).public_key();
  EXPECT_THROW(KeyCustody::adopt(files, dir.path(), source, crypto.suite()), std::runtime_error);
  EXPECT_EQ(KeyCustody::open(files, dir.path(), source, crypto.suite()).public_key(), key);
}

// A credential not loaded, or not a key, is refused before anything is written: no custody is
// left that nothing could open.
TEST(KeyCustody, AdoptRefusesACredentialItCannotReadAndWritesNothing) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  EXPECT_THROW(KeyCustody::adopt(files, dir.path(), source, crypto.suite()), std::runtime_error);
  EXPECT_FALSE(KeyCustody::exists(files, dir.path()));
  std::filesystem::create_directories(credentials);
  std::ofstream(credentials / "k", std::ios::binary) << "too short";
  EXPECT_THROW(KeyCustody::adopt(files, dir.path(), source, crypto.suite()), std::runtime_error);
  EXPECT_FALSE(KeyCustody::exists(files, dir.path()));
}

// A passphrase is the operator's already: adopting under one is creating under it.
TEST(KeyCustody, AdoptUnderAPassphraseIsCreateUnderIt) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::typed_passphrase([] { return phrase("held already"); }, light);
  KeyCustody::adopt(files, dir.path(), source, crypto.suite());
  EXPECT_NO_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()));
  EXPECT_THROW(KeyCustody::open(files, dir.path(), KeySource::typed_passphrase([] { return phrase("another"); }, light), crypto.suite()), std::runtime_error);
}

// Version 1 is never opened by a 0.15.0 node: it says to upgrade.
TEST(KeyCustody, AVersion1CustodyIsRefusedWithUpgradeIt) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const auto root = Secret::random(32);
  write_v1(dir.path(), Secret::random(32), &root);
  put_credential(dir.path() / "credentials", "k", root);
  try {
    (void)KeyCustody::open(files, dir.path(), KeySource::systemd_credential("k", dir.path() / "credentials"), crypto.suite());
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("dannan-custody upgrade"), std::string::npos) << error.what();
  }
}

struct V1Crypto {
  crypto::openssl::EvpHkdf kdf{crypto::algorithm::sha256};
  crypto::openssl::EvpAead seal{crypto::algorithm::aes_256_gcm};
  CustodyV1 v1{kdf, seal};
};

// The upgrade keeps the seal root (a host re-derives its version 1 keys through the version 1 Kdf
// and re-seals) and the root it is under, and makes a new node key of the Suite's algorithm.
TEST(KeyCustody, UpgradeKeepsTheSealRootAndMakesANewNodeKey) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  write_v1(dir.path(), seal_root, &root);
  const auto credentials = dir.path() / "credentials";
  put_credential(credentials, "k", root);
  const auto source = KeySource::systemd_credential("k", credentials);
  const auto upgraded = KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1);
  EXPECT_EQ(upgraded.algorithm(), crypto::algorithm::ml_dsa_65);
  EXPECT_EQ(file_bytes(custody_file(dir.path())).substr(0, 8), "DNNKEY02");
  const auto custody = KeyCustody::open(files, dir.path(), source, crypto.suite());
  EXPECT_EQ(custody.public_key(), upgraded.public_key());
  EXPECT_TRUE(custody.derive(old.kdf, "dagda/node-local/1") == hkdf_sha256_secret(seal_root.reveal(), {}, text("dagda/node-local/1")));
  EXPECT_TRUE(custody.derive("dagda/node-local/1") == crypto.suite().kdf.derive(seal_root.reveal(), {}, text("dagda/node-local/1"), 32));
  // Done once: version 2 is not upgraded again.
  EXPECT_THROW(KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1), std::runtime_error);
}

TEST(KeyCustody, UpgradesUnderAPassphrase) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto passphrase = phrase("typed");
  write_v1(dir.path(), Secret::random(32), nullptr, &passphrase);
  const auto source = KeySource::typed_passphrase([] { return phrase("typed"); }, light);
  EXPECT_THROW(KeyCustody::upgrade(files, dir.path(), KeySource::typed_passphrase([] { return phrase("wrong"); }, light), crypto.suite(), old.v1),
               std::runtime_error);
  (void)KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1);
  EXPECT_NO_THROW(KeyCustody::open(files, dir.path(), source, crypto.suite()));
}

TEST(KeyCustody, UpgradeWithoutCustodyOrUnderAnotherRootIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  EXPECT_THROW(KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1), std::runtime_error);
  const auto root = Secret::random(32);
  write_v1(dir.path(), Secret::random(32), &root);
  const auto before = file_bytes(custody_file(dir.path()));
  put_credential(credentials, "k", Secret::random(32));
  EXPECT_THROW(KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1), std::runtime_error);
  EXPECT_EQ(file_bytes(custody_file(dir.path())), before);
}

// The counters beside custody are sealed under a key custody derives; the upgrade re-seals them
// so the node keeps every value, and leaves none where there were none.
TEST(KeyCustody, UpgradeResealsTheCounters) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  const auto credentials = dir.path() / "credentials";
  put_credential(credentials, "k", root);
  const auto source = KeySource::systemd_credential("k", credentials);
  {
    test::TempDir bare;
    write_v1(bare.path(), seal_root, &root);
    (void)KeyCustody::upgrade(files, bare.path(), source, crypto.suite(), old.v1);
    EXPECT_FALSE(std::filesystem::exists(bare.path() / "identity" / "counters"));
  }
  write_v1(dir.path(), seal_root, &root);
  SealedCounters(files, dir.path(), hkdf_sha256_secret(seal_root.reveal(), {}, text(counters_label)), crypto.suite().entropy).advance("dagda/space", 7);
  const auto custody = KeyCustody::upgrade(files, dir.path(), source, crypto.suite(), old.v1);
  EXPECT_EQ(SealedCounters(files, dir.path(), custody.derive(counters_label), crypto.suite().entropy).read("dagda/space"), 7u);
}

// A crash after the counters were re-sealed and before custody was rewritten: run again, the
// upgrade finds them re-sealed already and finishes.
TEST(KeyCustody, UpgradeRunsAgainAfterACrash) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  const auto credentials = dir.path() / "credentials";
  put_credential(credentials, "k", root);
  write_v1(dir.path(), seal_root, &root);
  const auto v2_key = crypto.suite().kdf.derive(seal_root.reveal(), {}, text(counters_label), 32);
  {
    SealedCounters counters(files, dir.path(), hkdf_sha256_secret(seal_root.reveal(), {}, text(counters_label)), crypto.suite().entropy);
    counters.advance("dagda/space", 9);
    counters.rekey(crypto.suite().kdf.derive(seal_root.reveal(), {}, text(counters_label), 32));
  }
  const auto custody = KeyCustody::upgrade(files, dir.path(), KeySource::systemd_credential("k", credentials), crypto.suite(), old.v1);
  EXPECT_EQ(SealedCounters(files, dir.path(), custody.derive(counters_label), crypto.suite().entropy).read("dagda/space"), 9u);
  EXPECT_TRUE(custody.derive(counters_label) == v2_key);
}

// counters() reads them where custody is of either version, the half-done upgrade included, and
// writes nothing: what dannan-custody ceiling reads beside a node of any release.
TEST(KeyCustody, CountersAreReadUnderEitherVersionAndNothingIsWritten) {
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  test::TempDir elsewhere;
  put_credential(elsewhere.path(), "k", root);
  const auto source = KeySource::systemd_credential("k", elsewhere.path());
  const auto read = [&](const test::TempDir& dir, const KeySource& from) {
    const auto custody_before = file_bytes(custody_file(dir.path()));
    const auto counters_before = file_bytes(dir.path() / "identity" / "counters");
    const auto value = KeyCustody::counters(files, dir.path(), from, crypto.suite(), old.v1).read("dagda/space");
    EXPECT_EQ(file_bytes(custody_file(dir.path())), custody_before);
    EXPECT_EQ(file_bytes(dir.path() / "identity" / "counters"), counters_before);
    return value;
  };
  {
    SCOPED_TRACE("version 1, and no counters yet");
    test::TempDir dir;
    write_v1(dir.path(), seal_root, &root);
    EXPECT_EQ(read(dir, source), 0u);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "identity" / "counters"));
  }
  {
    SCOPED_TRACE("version 1");
    test::TempDir dir;
    write_v1(dir.path(), seal_root, &root);
    SealedCounters(files, dir.path(), hkdf_sha256_secret(seal_root.reveal(), {}, text(counters_label)), crypto.suite().entropy).advance("dagda/space", 7);
    EXPECT_EQ(read(dir, source), 7u);
  }
  {
    SCOPED_TRACE("version 1, its counters re-sealed by an upgrade that went no further");
    test::TempDir dir;
    write_v1(dir.path(), seal_root, &root);
    SealedCounters(files, dir.path(), crypto.suite().kdf.derive(seal_root.reveal(), {}, text(counters_label), 32), crypto.suite().entropy)
        .advance("dagda/space", 8);
    EXPECT_EQ(read(dir, source), 8u);
  }
  {
    SCOPED_TRACE("version 2");
    test::TempDir dir;
    const auto typed = KeySource::typed_passphrase([] { return phrase("p"); }, light);
    (void)KeyCustody::create(files, dir.path(), typed, crypto.suite());
    SealedCounters(files, dir.path(), KeyCustody::open(files, dir.path(), typed, crypto.suite()).derive(counters_label), crypto.suite().entropy)
        .advance("dagda/space", 9);
    EXPECT_EQ(read(dir, typed), 9u);
  }
}

// What counters() cannot read it refuses: no custody, another root, counters under neither key.
TEST(KeyCustody, CountersThatDoNotOpenAreRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  test::TempDir elsewhere;
  put_credential(elsewhere.path(), "k", root);
  put_credential(elsewhere.path(), "other", Secret::random(32));
  const auto read = [&](const char* credential) {
    return KeyCustody::counters(files, dir.path(), KeySource::systemd_credential(credential, elsewhere.path()), crypto.suite(), old.v1).read("dagda/space");
  };
  EXPECT_THROW((void)read("k"), std::runtime_error);
  write_v1(dir.path(), seal_root, &root);
  EXPECT_THROW((void)read("other"), std::runtime_error);
  SealedCounters(files, dir.path(), Secret::random(32), crypto.suite().entropy).advance("dagda/space", 7);
  EXPECT_THROW((void)read("k"), std::runtime_error);
}

// Custody there but unreadable (a permission, a disk error) is never taken as absent: exists, open
// and create each refuse, naming the file, and create makes nothing over it.
TEST(KeyCustody, AFileThatCannotBeReadIsNotTakenAsAbsent) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const crypto::openssl::StandardSuite crypto;
  const auto source = KeySource::typed_passphrase([] { return phrase("p"); }, light);
  (void)KeyCustody::create(files, dir.path(), source, crypto.suite());
  const auto before = file_bytes(custody_file(dir.path()));
  const auto says_cannot_read = [&](const std::function<void()>& call) {
    try {
      call();
      ADD_FAILURE() << "an unreadable custody was not refused";
    } catch (const std::runtime_error& error) {
      const std::string what = error.what();
      EXPECT_NE(what.find("cannot read key custody at " + custody_file(dir.path()).string()), std::string::npos) << what;
    }
  };
  const auto stating = files.arm({custody_file(dir.path()), storage::stating, EACCES});
  says_cannot_read([&] { (void)KeyCustody::exists(files, dir.path()); });
  says_cannot_read([&] { (void)KeyCustody::open(files, dir.path(), source, crypto.suite()); });
  EXPECT_THROW((void)KeyCustody::create(files, dir.path(), source, crypto.suite()), std::runtime_error);
  files.clear(stating);
  // Stated but not opened: the read itself fails.
  files.arm({custody_file(dir.path()), storage::opening_to_read, EIO});
  EXPECT_TRUE(KeyCustody::exists(files, dir.path()));
  says_cannot_read([&] { (void)KeyCustody::open(files, dir.path(), source, crypto.suite()); });
  files.clear_all();
  EXPECT_EQ(file_bytes(custody_file(dir.path())), before);
  EXPECT_NO_THROW((void)KeyCustody::open(files, dir.path(), source, crypto.suite()));
}

// A credential there but unreadable is told apart from one not loaded: it cannot be read.
TEST(KeyCustody, ACredentialThatCannotBeReadSaysSo) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const crypto::openssl::StandardSuite crypto;
  const auto credentials = dir.path() / "credentials";
  const auto source = KeySource::systemd_credential("k", credentials);
  const auto root = KeyCustody::create(files, dir.path(), source, crypto.suite());
  put_credential(credentials, "k", *root);
  files.arm({credentials / "k", storage::opening_to_read, EACCES});
  try {
    (void)KeyCustody::open(files, dir.path(), source, crypto.suite());
    ADD_FAILURE() << "an unreadable credential was not refused";
  } catch (const std::runtime_error& error) {
    const std::string what = error.what();
    EXPECT_NE(what.find("the systemd credential k cannot be read"), std::string::npos) << what;
    EXPECT_EQ(what.find("is not loaded"), std::string::npos) << what;
  }
  files.clear_all();
  EXPECT_NO_THROW((void)KeyCustody::open(files, dir.path(), source, crypto.suite()));
}

// Counters there but unreadable stop the upgrade before custody is rewritten: re-sealing past
// them would leave counters no key opens.
TEST(KeyCustody, UpgradeRefusesCountersItCannotStat) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const crypto::openssl::StandardSuite crypto;
  const V1Crypto old;
  const auto root = Secret::random(32);
  const auto seal_root = Secret::random(32);
  const auto credentials = dir.path() / "credentials";
  put_credential(credentials, "k", root);
  write_v1(dir.path(), seal_root, &root);
  SealedCounters(disk, dir.path(), hkdf_sha256_secret(seal_root.reveal(), {}, text(counters_label)), crypto.suite().entropy).advance("dagda/space", 3);
  const auto before = file_bytes(custody_file(dir.path()));
  files.arm({dir.path() / "identity" / "counters", storage::stating, EIO});
  try {
    (void)KeyCustody::upgrade(files, dir.path(), KeySource::systemd_credential("k", credentials), crypto.suite(), old.v1);
    ADD_FAILURE() << "an upgrade went past counters it could not stat";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("cannot read the node-local counters"), std::string::npos) << error.what();
  }
  EXPECT_EQ(file_bytes(custody_file(dir.path())), before);
  files.clear_all();
  const auto custody = KeyCustody::upgrade(files, dir.path(), KeySource::systemd_credential("k", credentials), crypto.suite(), old.v1);
  EXPECT_EQ(SealedCounters(files, dir.path(), custody.derive(counters_label), crypto.suite().entropy).read("dagda/space"), 3u);
}

}  // namespace
}  // namespace dannan::identity
