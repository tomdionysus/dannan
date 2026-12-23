//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-custody (the binary DANNAN_CUSTODY_BINARY names), as Macha's deploy
// runs it between a node's stop and its start: custody made under a systemd
// credential, its root printed once for sealing, then opened with that root
// as the unit will find it, and neither while a node holds the state. And the hybrid clock's
// ceiling, read as it is, beside a node or not.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/encoding/base.h"
#include "dannan/identity/clock_ceiling.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/key_custody.h"
#include "dannan/identity/node_identity.h"
#include "dannan/identity/sealed_counters.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/custody_v1.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan {
namespace {

using namespace std::chrono_literals;

struct Ran {
  int status = -1;
  std::string out;
  std::string err;
};

Ran run(const test::TempDir& dir, std::vector<std::string> argv, std::optional<std::vector<std::string>> environment = std::nullopt) {
  argv.insert(argv.begin(), DANNAN_CUSTODY_BINARY);
  const auto log = dir.path() / "custody.log";
  test::ChildOptions options;
  options.environment = std::move(environment);
  Ran ran;
  {
    test::ChildProcess child(argv, log, options);
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    ran.out = child.read_all(deadline);
    ran.status = child.wait(deadline).value_or(-1);
  }
  std::ifstream input(log);
  ran.err.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return ran;
}

// The root as systemd puts it: the file named for the credential.
void place_credential(const std::filesystem::path& directory, const std::string& name, const std::string& root) {
  std::filesystem::create_directories(directory);
  std::ofstream(directory / name) << root;
}

// init prints the new root and nothing else; show opens custody with it and
// names the node and its key; a second init is refused and changes nothing.
TEST(CustodyTool, MakesCustodyUnderACredentialAndShowsTheIdentity) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = (dir.path() / "state").string();
  const auto made = run(dir, {"init", "--state", state, "--credential", "dannan-root"});
  ASSERT_EQ(made.status, 0) << made.err;
  ASSERT_TRUE(std::regex_match(made.out, std::regex("[0-9a-f]{64}\n"))) << made.out;
  EXPECT_TRUE(identity::KeyCustody::exists(files, state));
  // The node's id comes with its custody.
  EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(state) / "node-id"));

  const auto credentials = dir.path() / "credentials";
  place_credential(credentials, "dannan-root", made.out);
  const auto shown = run(dir, {"show", "--state", state, "--credential", "dannan-root", "--credentials-dir", credentials.string()});
  ASSERT_EQ(shown.status, 0) << shown.err;
  std::smatch match;
  ASSERT_TRUE(std::regex_match(shown.out, match, std::regex(R"re(\{"id":"([0-9a-f]{32})","public_key":"([0-9a-f]+)"\}\n)re"))) << shown.out;
  const crypto::openssl::StandardSuite suite;  // the tool's
  EXPECT_EQ(match[1].str(), identity::to_string(identity::load_or_create_node_id(state, files, suite.suite().entropy)));
  const auto opened = identity::KeyCustody::open(files, state, identity::KeySource::systemd_credential("dannan-root", credentials), suite.suite());
  EXPECT_EQ(match[2].str(), identity::hex(opened.public_key()));

  const auto again = run(dir, {"init", "--state", state, "--credential", "dannan-root"});
  EXPECT_EQ(again.status, 1);
  EXPECT_TRUE(again.out.empty()) << again.out;
  EXPECT_NE(again.err.find("never replaced"), std::string::npos) << again.err;
  const auto still = run(dir, {"show", "--state", state, "--credential", "dannan-root", "--credentials-dir", credentials.string()});
  EXPECT_EQ(still.out, shown.out);
}

// Custody under a passphrase from a variable (0.13.0, the audit: a credential only before): init
// prints nothing, show opens it with the same variable, and with another passphrase it fails.
TEST(CustodyTool, MakesCustodyUnderAPassphraseFromAVariable) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = (dir.path() / "state").string();
  const std::vector<std::string> env{"CUSTODY_PASS=correct horse", "PATH=/usr/bin:/bin"};
  const auto made = run(dir, {"init", "--state", state, "--passphrase-env", "CUSTODY_PASS"}, env);
  ASSERT_EQ(made.status, 0) << made.err;
  EXPECT_TRUE(made.out.empty()) << made.out;
  EXPECT_TRUE(identity::KeyCustody::exists(files, state));
  const auto shown = run(dir, {"show", "--state", state, "--passphrase-env", "CUSTODY_PASS"}, env);
  ASSERT_EQ(shown.status, 0) << shown.err;
  EXPECT_TRUE(std::regex_match(shown.out, std::regex(R"re(\{"id":"[0-9a-f]{32}","public_key":"[0-9a-f]+"\}\n)re"))) << shown.out;
  const auto wrong = run(dir, {"show", "--state", state, "--passphrase-env", "CUSTODY_PASS"}, std::vector<std::string>{"CUSTODY_PASS=battery staple"});
  EXPECT_EQ(wrong.status, 1);
  const auto empty = run(dir, {"show", "--state", state, "--passphrase-env", "CUSTODY_PASS"}, std::vector<std::string>{});
  EXPECT_EQ(empty.status, 1);
  EXPECT_NE(empty.err.find("is empty"), std::string::npos) << empty.err;
  const auto both = run(dir, {"show", "--state", state, "--passphrase-env", "CUSTODY_PASS", "--credential", "dannan-root"}, env);
  EXPECT_EQ(both.status, 2);
}

// Runs the tool under /bin/sh with its stdout redirected as `redirect` says,
// returning its status and what it wrote to stderr.
Ran run_redirected(const test::TempDir& dir, const std::filesystem::path& state, const std::string& redirect) {
  const auto log = dir.path() / "redirected.log";
  Ran ran;
  {
    const std::string command = std::string("exec '") + DANNAN_CUSTODY_BINARY + "' init --state '" + state.string() + "' --credential dannan-root " + redirect +
                                " 2>'" + log.string() + "'";
    test::ChildProcess child({"/bin/sh", "-c", command}, dir.path() / "sh.log");
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    (void)child.read_all(deadline);
    ran.status = child.wait(deadline).value_or(-1);
  }
  std::ifstream input(log);
  ran.err.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return ran;
}

// With stdout closed, the next file opened would take its descriptor and the
// root be written into it in clear: refused before anything is made.
TEST(CustodyTool, InitRefusesAClosedStdoutBeforeMakingAnything) {
  test::TempDir dir;
  const auto state = dir.path() / "state";
  const auto closed = run_redirected(dir, state, "1>&-");
  EXPECT_EQ(closed.status, 1) << closed.err;
  EXPECT_NE(closed.err.find("standard output is closed"), std::string::npos) << closed.err;
  EXPECT_FALSE(std::filesystem::exists(state));
}

// The root is printed once and custody is never replaced, so a root that
// cannot be written takes its custody back (Macha's review): init fails,
// leaves no custody, and runs again cleanly after. /dev/full refuses every
// write; Linux has it.
TEST(CustodyTool, InitTakesCustodyBackWhenTheRootCannotBeWritten) {
  if (!std::filesystem::exists("/dev/full")) GTEST_SKIP() << "no /dev/full here";
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  const auto full = run_redirected(dir, state, "1>/dev/full");
  EXPECT_EQ(full.status, 1) << full.err;
  EXPECT_NE(full.err.find("could not be written"), std::string::npos) << full.err;
  EXPECT_NE(full.err.find("init may run again"), std::string::npos) << full.err;
  EXPECT_FALSE(identity::KeyCustody::exists(files, state));

  const auto made = run(dir, {"init", "--state", state.string(), "--credential", "dannan-root"});
  EXPECT_EQ(made.status, 0) << made.err;
  EXPECT_TRUE(identity::KeyCustody::exists(files, state));
}

// init keeps an id already there (a Macha node's, written before the cutover).
TEST(CustodyTool, InitKeepsTheNodesIdAlreadyThere) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  const crypto::openssl::StandardSuite suite;
  const auto id = identity::load_or_create_node_id(state, files, suite.suite().entropy);
  const auto made = run(dir, {"init", "--state", state.string(), "--credential", "dannan-root"});
  ASSERT_EQ(made.status, 0) << made.err;
  EXPECT_EQ(identity::load_or_create_node_id(state, files, suite.suite().entropy), id);
}

// show reads and never writes (Macha's review): a directory with no node id,
// mistyped or fresh, is refused and gains none.
TEST(CustodyTool, ShowRefusesAndWritesNothingWithoutANodeId) {
  test::TempDir dir;
  const auto state = dir.path() / "state";
  const auto made = run(dir, {"init", "--state", state.string(), "--credential", "dannan-root"});
  ASSERT_EQ(made.status, 0) << made.err;
  std::filesystem::remove(state / "node-id");
  const auto credentials = dir.path() / "credentials";
  place_credential(credentials, "dannan-root", made.out);
  const auto shown = run(dir, {"show", "--state", state.string(), "--credential", "dannan-root", "--credentials-dir", credentials.string()});
  EXPECT_EQ(shown.status, 1);
  EXPECT_TRUE(shown.out.empty()) << shown.out;
  EXPECT_NE(shown.err.find("no node identity in"), std::string::npos) << shown.err;
  EXPECT_FALSE(std::filesystem::exists(state / "node-id"));

  const auto elsewhere = dir.path() / "mistyped";
  EXPECT_EQ(run(dir, {"show", "--state", elsewhere.string(), "--credential", "dannan-root", "--credentials-dir", credentials.string()}).status, 1);
  EXPECT_FALSE(std::filesystem::exists(elsewhere));
}

// Without --credentials-dir, show reads $CREDENTIALS_DIRECTORY, as the unit
// will; a root that does not open custody is refused.
TEST(CustodyTool, ShowReadsTheUnitsCredentialsAndRefusesAWrongRoot) {
  test::TempDir dir;
  const auto state = (dir.path() / "state").string();
  const auto made = run(dir, {"init", "--state", state, "--credential", "dannan-root"});
  ASSERT_EQ(made.status, 0) << made.err;
  const auto credentials = dir.path() / "credentials";
  place_credential(credentials, "dannan-root", made.out);
  const auto shown =
      run(dir, {"show", "--state", state, "--credential", "dannan-root"}, std::vector<std::string>{"CREDENTIALS_DIRECTORY=" + credentials.string()});
  EXPECT_EQ(shown.status, 0) << shown.err;
  EXPECT_NE(shown.out.find("\"public_key\""), std::string::npos) << shown.out;

  const auto wrong = dir.path() / "wrong";
  place_credential(wrong, "dannan-root", std::string(64, '0') + "\n");
  const auto refused = run(dir, {"show", "--state", state, "--credential", "dannan-root", "--credentials-dir", wrong.string()});
  EXPECT_EQ(refused.status, 1);
  EXPECT_TRUE(refused.out.empty()) << refused.out;
  EXPECT_FALSE(refused.err.empty());
}

// Neither runs beside a node: the state's lock held refuses both, saying the
// path is in use, and init makes nothing.
TEST(CustodyTool, RefusesWhileTheStateIsLocked) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  const crypto::openssl::StandardSuite suite;
  (void)identity::load_or_create_node_id(state, files, suite.suite().entropy);
  {
    const identity::StateLock held(state, ".dannan.lock", files);
    const auto made = run(dir, {"init", "--state", state.string(), "--credential", "dannan-root"});
    EXPECT_EQ(made.status, 1);
    EXPECT_TRUE(made.out.empty()) << made.out;
    EXPECT_NE(made.err.find("in use"), std::string::npos) << made.err;
    EXPECT_FALSE(identity::KeyCustody::exists(files, state));
    const auto shown = run(dir, {"show", "--state", state.string(), "--credential", "dannan-root", "--credentials-dir", dir.path().string()});
    EXPECT_EQ(shown.status, 1);
    EXPECT_NE(shown.err.find("in use"), std::string::npos) << shown.err;
  }
  EXPECT_EQ(run(dir, {"init", "--state", state.string(), "--credential", "dannan-root"}).status, 0);
}

// A version 1 custody (0.14) is upgraded once, offline: show refuses it and says to run upgrade;
// upgrade keeps the node's id and seal root, names the new key as show does, and a second
// upgrade is refused and changes nothing.
TEST(CustodyTool, UpgradesAVersion1CustodyOnce) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  const crypto::openssl::StandardSuite suite;
  const auto id = identity::load_or_create_node_id(state, files, suite.suite().entropy);
  const auto root = identity::Secret::random(32);
  const auto seal_root = identity::Secret::random(32);
  test::write_v1(state, seal_root, &root, nullptr, {1024, 1, 1}, "dannan-root");
  const auto credentials = dir.path() / "credentials";
  place_credential(credentials, "dannan-root", encoding::hex(root.reveal()) + "\n");
  const std::vector<std::string> with{"--state", state.string(), "--credential", "dannan-root", "--credentials-dir", credentials.string()};
  const auto command = [&](std::string name) {
    std::vector<std::string> argv{std::move(name)};
    argv.insert(argv.end(), with.begin(), with.end());
    return run(dir, argv);
  };

  const auto refused = command("show");
  EXPECT_EQ(refused.status, 1);
  EXPECT_NE(refused.err.find("dannan-custody upgrade"), std::string::npos) << refused.err;

  const auto upgraded = command("upgrade");
  ASSERT_EQ(upgraded.status, 0) << upgraded.err;
  std::smatch match;
  ASSERT_TRUE(std::regex_match(upgraded.out, match, std::regex(R"re(\{"id":"([0-9a-f]{32})","public_key":"([0-9a-f]+)"\}\n)re"))) << upgraded.out;
  EXPECT_EQ(match[1].str(), identity::to_string(id));
  const auto opened = identity::KeyCustody::open(files, state, identity::KeySource::systemd_credential("dannan-root", credentials), suite.suite());
  EXPECT_EQ(match[2].str(), identity::hex(opened.public_key()));
  EXPECT_EQ(command("show").out, upgraded.out);

  const auto again = command("upgrade");
  EXPECT_EQ(again.status, 1);
  EXPECT_TRUE(again.out.empty()) << again.out;
  EXPECT_NE(again.err.find("version 2 already"), std::string::npos) << again.err;
  EXPECT_EQ(command("show").out, upgraded.out);
}

// An upgrade moves a 0.14 revocation set (DNNREV01: the node reads it no more and would not start
// on it) aside to revocations.v1, and says so; a set already version 2 is left where it is.
TEST(CustodyTool, UpgradeMovesAVersion1RevocationSetAside) {
  for (const std::string magic : {"DNNREV01", "DNNREV02"}) {
    SCOPED_TRACE(magic);
    test::TempDir dir;
    storage::PosixFileSystem files;
    const auto state = dir.path() / "state";
    const crypto::openssl::StandardSuite suite;
    (void)identity::load_or_create_node_id(state, files, suite.suite().entropy);
    const auto root = identity::Secret::random(32);
    const auto seal_root = identity::Secret::random(32);
    test::write_v1(state, seal_root, &root, nullptr, {1024, 1, 1}, "dannan-root");
    const auto credentials = dir.path() / "credentials";
    place_credential(credentials, "dannan-root", encoding::hex(root.reveal()) + "\n");
    const auto revocations = state / "identity" / "revocations";
    const auto aside = state / "identity" / "revocations.v1";
    const std::string held = magic + std::string(4, '\0');
    std::ofstream(revocations, std::ios::binary) << held;

    const auto upgraded = run(dir, {"upgrade", "--state", state.string(), "--credential", "dannan-root", "--credentials-dir", credentials.string()});
    ASSERT_EQ(upgraded.status, 0) << upgraded.err;
    const bool old = magic == "DNNREV01";
    EXPECT_EQ(std::filesystem::exists(revocations), !old);
    EXPECT_EQ(std::filesystem::exists(aside), old);
    std::ifstream kept(old ? aside : revocations, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(kept), {}), held);
    EXPECT_EQ(upgraded.err.find("revocations.v1") != std::string::npos, old) << upgraded.err;
  }
}

// --- ceiling ---------------------------------------------------------------

constexpr int64_t hour = 3'600'000;

uint64_t unix_now() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

// Everything under a directory: each file's bytes and when it was last written, and each directory.
using Tree = std::map<std::string, std::pair<std::string, std::filesystem::file_time_type>>;
Tree tree_of(const std::filesystem::path& root) {
  Tree out;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    std::string held;
    if (entry.is_regular_file()) {
      std::ifstream input(entry.path(), std::ios::binary);
      held.assign(std::istreambuf_iterator<char>(input), {});
    }
    out[entry.path().string()] = {held, entry.last_write_time()};
  }
  return out;
}

struct Answer {
  std::string id;
  std::optional<uint64_t> ceiling;
  uint64_t wall = 0;
  std::optional<int64_t> ahead;
  int64_t max_ahead = 0;
  std::string from;
};

// The one line ceiling prints; nothing for anything else.
std::optional<Answer> answer_of(const std::string& out) {
  static const std::regex line(
      R"re(\{"id":"([0-9a-f]{32})","ceiling_ms":(null|\d+),"wall_ms":(\d+),"ahead_ms":(null|-?\d+),"max_ahead_ms":(\d+),"read_from":(null|"[a-z/-]+")\}\n)re");
  std::smatch match;
  if (!std::regex_match(out, match, line)) return std::nullopt;
  Answer answer;
  answer.id = match[1];
  if (match[2] != "null") answer.ceiling = std::stoull(match[2]);
  answer.wall = std::stoull(match[3]);
  if (match[4] != "null") answer.ahead = std::stoll(match[4]);
  answer.max_ahead = std::stoll(match[5]);
  answer.from = match[6];
  return answer;
}

// A state directory with a node id, and custody of either version made in it as a node's would be.
struct CeilingState {
  CeilingState() { id = identity::to_string(identity::load_or_create_node_id(state, files, suite.suite().entropy)); }

  // 0.14's and before: a version 1 custody, its counters under HKDF-SHA256's key.
  void version_1(uint64_t ceiling) {
    test::write_v1(state, seal_root, &root, nullptr, {1024, 1, 1}, "dannan-root");
    place_credential(credentials, "dannan-root", encoding::hex(root.reveal()) + "\n");
    seal(identity::hkdf_sha256_secret(seal_root.reveal(), {}, test::v1_text(identity::counters_label)), ceiling);
  }
  // 0.15.0's, under a credential or the passphrase a variable holds.
  void version_2(uint64_t ceiling) {
    const auto made = identity::KeyCustody::create(files, state, identity::KeySource::systemd_credential("dannan-root", credentials), suite.suite());
    place_credential(credentials, "dannan-root", encoding::hex(made->reveal()) + "\n");
    const auto custody = identity::KeyCustody::open(files, state, identity::KeySource::systemd_credential("dannan-root", credentials), suite.suite());
    if (ceiling) seal(custody.derive(identity::counters_label), ceiling);
  }
  void seal(identity::Secret key, uint64_t ceiling) {
    identity::SealedCounters(files, state, std::move(key), suite.suite().entropy).advance(identity::clock_ceiling_label, ceiling);
  }

  // Asks for the ceiling, and that the state directory is afterwards what it was, to the byte.
  Ran ask(std::vector<std::string> more = {}, std::optional<std::vector<std::string>> environment = std::nullopt) {
    std::vector<std::string> argv{"ceiling", "--state", state.string()};
    argv.insert(argv.end(), more.begin(), more.end());
    const auto before = tree_of(state);
    auto ran = run(dir, argv, std::move(environment));
    EXPECT_EQ(tree_of(state), before) << "the state directory was changed";
    const auto secret = encoding::hex(root.reveal());
    EXPECT_EQ((ran.out + ran.err).find(secret), std::string::npos) << "the credential was printed";
    return ran;
  }
  std::vector<std::string> sealed() const { return {"--credential", "dannan-root", "--credentials-dir", credentials.string()}; }

  test::TempDir dir;
  storage::PosixFileSystem files;
  const crypto::openssl::StandardSuite suite;
  const std::filesystem::path state = dir.path() / "state";
  const std::filesystem::path credentials = dir.path() / "credentials";
  const identity::Secret root = identity::Secret::random(32);
  const identity::Secret seal_root = identity::Secret::random(32);
  std::string id;
};

// What was answered for a ceiling an hour ahead: said as it is, and past the limit.
void expect_an_hour_ahead(const Ran& ran, const CeilingState& node, uint64_t ceiling, const std::string& from) {
  EXPECT_EQ(ran.status, 3) << ran.err;
  const auto answer = answer_of(ran.out);
  ASSERT_TRUE(answer) << ran.out << ran.err;
  EXPECT_EQ(answer->id, node.id);
  EXPECT_EQ(answer->ceiling, ceiling);
  EXPECT_EQ(answer->ahead, static_cast<int64_t>(ceiling - answer->wall));
  EXPECT_LE(answer->wall, unix_now());
  EXPECT_EQ(answer->max_ahead, 5000);
  EXPECT_EQ(answer->from, "\"" + from + "\"");
}

// Without key custody the ceiling is a plain file, as every release has written it, and no
// credential is needed.
TEST(CustodyTool, CeilingReadsAPlainCeilingWithoutACredential) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  std::filesystem::create_directories(node.state / "clock");
  std::ofstream(node.state / "clock" / "hlc-ceiling") << ceiling << "\n";
  expect_an_hour_ahead(node.ask(), node, ceiling, "clock/hlc-ceiling");
}

// Sealed under a version 1 custody (0.14 and before): read, and left a version 1 custody.
TEST(CustodyTool, CeilingReadsAVersion1CustodyAndConvertsNothing) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  node.version_1(ceiling);
  expect_an_hour_ahead(node.ask(node.sealed()), node, ceiling, "identity/counters");
}

TEST(CustodyTool, CeilingReadsAVersion2Custody) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  node.version_2(ceiling);
  expect_an_hour_ahead(node.ask(node.sealed()), node, ceiling, "identity/counters");
}

// An upgrade cut short has re-sealed the counters and not yet replaced the custody.
TEST(CustodyTool, CeilingReadsWhatAnUpgradeCutShortLeft) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  test::write_v1(node.state, node.seal_root, &node.root, nullptr, {1024, 1, 1}, "dannan-root");
  place_credential(node.credentials, "dannan-root", encoding::hex(node.root.reveal()) + "\n");
  node.seal(node.suite.suite().kdf.derive(node.seal_root.reveal(), {}, test::v1_text(identity::counters_label), 32), ceiling);
  expect_an_hour_ahead(node.ask(node.sealed()), node, ceiling, "identity/counters");
}

TEST(CustodyTool, CeilingReadsCustodyUnderAPassphrase) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  const std::string text = "correct horse";
  const identity::Secret passphrase(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
  test::write_v1(node.state, node.seal_root, nullptr, &passphrase);
  node.seal(identity::hkdf_sha256_secret(node.seal_root.reveal(), {}, test::v1_text(identity::counters_label)), ceiling);
  const auto ran = node.ask({"--passphrase-env", "CUSTODY_PASS"}, std::vector<std::string>{"CUSTODY_PASS=" + text});
  expect_an_hour_ahead(ran, node, ceiling, "identity/counters");
  EXPECT_EQ((ran.out + ran.err).find(text), std::string::npos);
  EXPECT_EQ(node.ask({"--passphrase-env", "CUSTODY_PASS"}, std::vector<std::string>{"CUSTODY_PASS=battery staple"}).status, 1);
}

// The limit is the node's own cluster.hlc_max_ahead_ms: within it 0, past it 3.
TEST(CustodyTool, CeilingJudgesByTheLimitItIsGiven) {
  CeilingState node;
  identity::write_clock_ceiling(node.files, node.state, unix_now() + hour);
  const auto within = node.ask({"--max-ahead-ms", std::to_string(2 * hour)});
  EXPECT_EQ(within.status, 0) << within.err;
  ASSERT_TRUE(answer_of(within.out)) << within.out;
  EXPECT_EQ(answer_of(within.out)->max_ahead, 2 * hour);
  EXPECT_EQ(node.ask({"--max-ahead-ms", std::to_string(hour / 2)}).status, 3);
}

// A ceiling behind the wall is the usual one of a node long stopped.
TEST(CustodyTool, CeilingBehindTheWallIsWithinTheLimit) {
  CeilingState node;
  identity::write_clock_ceiling(node.files, node.state, unix_now() - hour);
  const auto ran = node.ask();
  EXPECT_EQ(ran.status, 0) << ran.err;
  ASSERT_TRUE(answer_of(ran.out)) << ran.out;
  EXPECT_LE(answer_of(ran.out)->ahead, -hour);
}

// A node that has issued no stamp holds no ceiling, which is an answer, and said.
TEST(CustodyTool, CeilingOfANodeThatIssuedNoStampIsNone) {
  for (const bool custody : {false, true}) {
    SCOPED_TRACE(custody);
    CeilingState node;
    if (custody) node.version_2(0);
    const auto ran = node.ask(custody ? node.sealed() : std::vector<std::string>{});
    EXPECT_EQ(ran.status, 0) << ran.err;
    const auto answer = answer_of(ran.out);
    ASSERT_TRUE(answer) << ran.out;
    EXPECT_FALSE(answer->ceiling);
    EXPECT_FALSE(answer->ahead);
    EXPECT_EQ(answer->from, "null");
    EXPECT_NE(ran.err.find("no ceiling is held"), std::string::npos) << ran.err;
  }
}

// Beside a running node: its lock neither refuses the question nor is waited for.
TEST(CustodyTool, CeilingIsReadBesideARunningNode) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  node.version_2(ceiling);
  const identity::StateLock held(node.state, ".dannan.lock", node.files);
  expect_an_hour_ahead(node.ask(node.sealed()), node, ceiling, "identity/counters");
}

// A plain ceiling from before the node had custody is not passed over in silence; below the sealed
// one, the sealed one is what the node starts from.
TEST(CustodyTool, CeilingUnderCustodyNamesAPlainOneLeftBehind) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  node.version_2(ceiling);
  identity::write_clock_ceiling(node.files, node.state, 5);
  const auto ran = node.ask(node.sealed());
  expect_an_hour_ahead(ran, node, ceiling, "identity/counters");
  EXPECT_NE(ran.err.find("hlc-ceiling is there too"), std::string::npos) << ran.err;
}

// Above the sealed one (custody given to a state that ran without it), the plain ceiling is what
// the node starts from (0.16.0), and the answer says so.
TEST(CustodyTool, CeilingUnderCustodyAnswersAPlainOneAboveTheSealed) {
  CeilingState node;
  const auto ceiling = unix_now() + hour;
  node.version_2(5);
  identity::write_clock_ceiling(node.files, node.state, ceiling);
  const auto ran = node.ask(node.sealed());
  expect_an_hour_ahead(ran, node, ceiling, "clock/hlc-ceiling");
  EXPECT_NE(ran.err.find("hlc-ceiling is there too"), std::string::npos) << ran.err;
}

// What cannot be told is 1, with the reason and no answer: never a ceiling of none.
TEST(CustodyTool, CeilingThatCannotBeToldIsOneAndSaysWhy) {
  const auto refused = [](const Ran& ran, const std::string& why) {
    EXPECT_EQ(ran.status, 1) << ran.out;
    EXPECT_TRUE(ran.out.empty()) << ran.out;
    EXPECT_NE(ran.err.find(why), std::string::npos) << ran.err;
  };
  {
    CeilingState node;
    node.version_1(unix_now());
    refused(node.ask(), "give --credential or --passphrase-env");
    refused(node.ask({"--credential", "dannan-root"}, std::vector<std::string>{}), "CREDENTIALS_DIRECTORY");
    place_credential(node.credentials, "dannan-root", std::string(64, '0') + "\n");
    refused(node.ask(node.sealed()), "does not open");
  }
  {
    CeilingState node;
    node.version_2(unix_now());
    std::ofstream(node.state / "identity" / "counters", std::ios::binary) << "not counters";
    refused(node.ask(node.sealed()), "counters");
    // Their custody gone, sealed counters are not a node without any.
    std::filesystem::remove(node.state / "identity" / "custody");
    refused(node.ask(), "no key custody to open them with");
  }
  {
    CeilingState node;
    std::filesystem::create_directories(node.state / "clock");
    std::ofstream(node.state / "clock" / "hlc-ceiling") << "soon\n";
    refused(node.ask(), "is not a ceiling");
    std::filesystem::remove(node.state / "node-id");
    refused(node.ask(), "no node identity in");
  }
  test::TempDir dir;
  const auto elsewhere = dir.path() / "mistyped";
  refused(run(dir, {"ceiling", "--state", elsewhere.string()}), "no node identity in");
  EXPECT_FALSE(std::filesystem::exists(elsewhere));
}

// An answer that could not be written is not an answer. /dev/full refuses every write.
TEST(CustodyTool, CeilingThatCannotBeWrittenIsOne) {
  if (!std::filesystem::exists("/dev/full")) GTEST_SKIP() << "no /dev/full here";
  CeilingState node;
  identity::write_clock_ceiling(node.files, node.state, unix_now() + hour);
  const std::string command = std::string("exec '") + DANNAN_CUSTODY_BINARY + "' ceiling --state '" + node.state.string() + "' >/dev/full";
  test::ChildProcess child({"/bin/sh", "-c", command}, node.dir.path() / "sh.log");
  const auto deadline = std::chrono::steady_clock::now() + 30s;
  (void)child.read_all(deadline);
  EXPECT_EQ(child.wait(deadline).value_or(-1), 1);
}

// A usage error is 2 and changes nothing.
TEST(CustodyTool, AUsageErrorIsTwo) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = (dir.path() / "state").string();
  EXPECT_EQ(run(dir, {}).status, 2);
  EXPECT_EQ(run(dir, {"make", "--state", state, "--credential", "x"}).status, 2);
  EXPECT_EQ(run(dir, {"init", "--state", state}).status, 2);
  EXPECT_EQ(run(dir, {"init", "--credential", "x"}).status, 2);
  EXPECT_EQ(run(dir, {"init", "--state", state, "--credential", "x", "--passphrase-env", "P"}).status, 2);
  EXPECT_EQ(run(dir, {"init", "--state", state, "--credential", "x", "--credentials-dir", state}).status, 2);
  EXPECT_EQ(run(dir, {"upgrade", "--state", state}).status, 2);
  EXPECT_EQ(run(dir, {"ceiling"}).status, 2);
  EXPECT_EQ(run(dir, {"ceiling", "--state", state, "--credentials-dir", state}).status, 2);
  EXPECT_EQ(run(dir, {"show", "--state", state, "--credential", "x", "--max-ahead-ms", "5000"}).status, 2);
  for (const std::string limit : {"0", "-1", "5s", "", "99999999999999999999"})
    EXPECT_EQ(run(dir, {"ceiling", "--state", state, "--max-ahead-ms", limit}).status, 2) << limit;
  EXPECT_FALSE(identity::KeyCustody::exists(files, state));
}

}  // namespace
}  // namespace dannan
