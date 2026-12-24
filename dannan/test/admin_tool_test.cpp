//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-admin (the binary DANNAN_ADMIN_BINARY names), run as a person or a script runs it: `user` makes a
// user's configuration line from a password it reads from standard input, one line, and from nowhere else;
// the line is all it prints. The password a terminal is asked for twice is not run here: the child's
// standard input is a socket.

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/sign_on.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/ports.h"
#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/sign_on_fakes.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::admin {
namespace {

using namespace std::chrono_literals;
using test::secret_of;

const std::string password = "correct horse battery staple";
const size_t npos = std::string::npos;

struct Ran {
  int status = -1;
  std::string out;
  std::string err;
};

// Runs the tool with `typed` on its standard input; none: its standard input is /dev/null.
Ran run(std::vector<std::string> argv, std::optional<std::string> typed, std::optional<std::vector<std::string>> environment = std::nullopt) {
  const test::TempDir dir;
  argv.insert(argv.begin(), DANNAN_ADMIN_BINARY);
  const auto log = dir.path() / "admin.log";
  test::ChildOptions options;
  options.environment = std::move(environment);
  options.input = std::move(typed);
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

// `user` at the smallest cost Argon2id takes, so that a test spends no real memory, then `more`.
std::vector<std::string> user(std::vector<std::string> more) {
  std::vector<std::string> argv = {"user", "--memory-kib", "8", "--passes", "1"};
  argv.insert(argv.end(), more.begin(), more.end());
  return argv;
}

// The one user a line printed holds.
std::optional<User> user_of(const Ran& ran) {
  if (ran.status != 0 || ran.out.empty()) return std::nullopt;
  try {
    auto users = users_from(YAML::Load(ran.out));
    if (users.size() != 1) return std::nullopt;
    return users[0];
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

crypto::PasswordVerdict checked(const std::string& stored, const std::string& secret) {
  crypto::openssl::SystemEntropy entropy;
  const crypto::openssl::Argon2id argon2id(entropy);
  return argon2id.verify(secret_of(secret), stored).verdict;
}

void expect_usage(const Ran& ran) {
  EXPECT_EQ(ran.status, 2) << ran.err;
  EXPECT_TRUE(ran.out.empty()) << ran.out;
  EXPECT_NE(ran.err.find("dannan-admin user <username>"), npos) << ran.err;
}

void expect_no_line(const Ran& ran) {
  EXPECT_EQ(ran.status, 1) << ran.err;
  EXPECT_TRUE(ran.out.empty()) << ran.out;
  EXPECT_EQ(ran.err.rfind("failed: ", 0), 0u) << ran.err;
}

TEST(AdminTool, UserPrintsALineThatIsReadBackAndWhoseFormVerifiesThePassword) {
  const auto ran = run(user({"ada", "--scope", "lir:admin"}), password + "\n");
  ASSERT_EQ(ran.status, 0) << ran.err;
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out;
  EXPECT_EQ(made->username, "ada");
  EXPECT_EQ(made->subject, "ada");
  EXPECT_FALSE(made->name);
  EXPECT_EQ(made->scopes, (std::vector<std::string>{"lir:admin"}));
  EXPECT_EQ(checked(made->stored, password), crypto::PasswordVerdict::matches);
  EXPECT_EQ(checked(made->stored, "not the password"), crypto::PasswordVerdict::differs);
}

TEST(AdminTool, UserPrintsTheLineAndNothingElse) {
  const auto ran = run(user({"ada", "--scope", "lir:read"}), password + "\n");
  ASSERT_EQ(ran.status, 0) << ran.err;
  EXPECT_EQ(ran.out.rfind("- {username: ada, argon2id: \"$argon2id$v=19$m=8,t=1,p=1$", 0), 0u) << ran.out;
  ASSERT_FALSE(ran.out.empty());
  EXPECT_EQ(ran.out.find('\n'), ran.out.size() - 1) << ran.out;
  EXPECT_TRUE(ran.err.empty()) << ran.err;
}

TEST(AdminTool, TheSubjectTheNameAndEveryScopeReachTheLine) {
  const auto ran = run(user({"--subject", "user-1", "--name", "Ada Lovelace", "--scope", "lir:admin", "--scope", "lir:read", "ada"}), password + "\n");
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_EQ(made->username, "ada");
  EXPECT_EQ(made->subject, "user-1");
  EXPECT_EQ(made->name, std::optional<std::string>("Ada Lovelace"));
  EXPECT_EQ(made->scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
}

TEST(AdminTool, AUserWithNoScopeIsMadeWithNone) {
  const auto ran = run(user({"ada"}), password + "\n");
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_TRUE(made->scopes.empty());
}

TEST(AdminTool, TheCostGivenIsTheCostOfTheForm) {
  const auto ran = run({"user", "--memory-kib", "16", "--passes", "2", "ada"}, password + "\n");
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_EQ(made->stored.rfind("$argon2id$v=19$m=16,t=2,p=1$", 0), 0u) << made->stored;
}

TEST(AdminTool, NeitherStreamHoldsThePassword) {
  const auto ran = run(user({"ada", "--scope", "lir:read"}), password + "\n");
  ASSERT_EQ(ran.status, 0) << ran.err;
  EXPECT_EQ(ran.out.find(password), npos);
  EXPECT_EQ(ran.err.find(password), npos);
}

TEST(AdminTool, ThePasswordIsTheLineWithoutItsEnd) {
  const std::vector<std::string> ends = {"\n", "\r\n", ""};
  for (const auto& end : ends) {
    const auto ran = run(user({"ada"}), password + end);
    const auto made = user_of(ran);
    ASSERT_TRUE(made) << ran.out << ran.err;
    EXPECT_EQ(checked(made->stored, password), crypto::PasswordVerdict::matches) << end.size();
  }
}

TEST(AdminTool, ThePasswordIsTheFirstLineAlone) {
  const auto ran = run(user({"ada"}), "the first line\nthe second line\n");
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_EQ(checked(made->stored, "the first line"), crypto::PasswordVerdict::matches);
  EXPECT_EQ(checked(made->stored, "the second line"), crypto::PasswordVerdict::differs);
}

TEST(AdminTool, SpacesAtTheEndsOfTheLineArePartOfThePassword) {
  const auto ran = run(user({"ada"}), "  spaced out \n");
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_EQ(checked(made->stored, "  spaced out "), crypto::PasswordVerdict::matches);
  EXPECT_EQ(checked(made->stored, "spaced out"), crypto::PasswordVerdict::differs);
}

TEST(AdminTool, WithNothingOnStandardInputNoLineIsPrinted) {
  expect_no_line(run(user({"ada", "--scope", "lir:read"}), std::nullopt));
  expect_no_line(run(user({"ada", "--scope", "lir:read"}), std::string()));
}

TEST(AdminTool, AnEmptyLineIsNoPassword) {
  expect_no_line(run(user({"ada", "--scope", "lir:read"}), std::string("\n")));
  expect_no_line(run(user({"ada", "--scope", "lir:read"}), std::string("\r\n")));
}

TEST(AdminTool, APasswordIsNeverTakenAsAnArgument) {
  // A second word is not a password: nothing is made of it, whatever standard input holds.
  const auto ran = run(user({"ada", "hunter2", "--scope", "lir:read"}), password + "\n");
  expect_usage(ran);
  EXPECT_EQ(ran.err.find("hunter2"), npos) << ran.err;
}

TEST(AdminTool, APasswordInTheEnvironmentIsNotRead) {
  const std::vector<std::string> environment = {"DANNAN_ADMIN_PASSWORD=hunter2", "DANNAN_PASSWORD=hunter2", "PASSWORD=hunter2"};
  expect_no_line(run(user({"ada", "--scope", "lir:read"}), std::nullopt, environment));
  const auto ran = run(user({"ada"}), password + "\n", environment);
  const auto made = user_of(ran);
  ASSERT_TRUE(made) << ran.out << ran.err;
  EXPECT_EQ(checked(made->stored, password), crypto::PasswordVerdict::matches);
  EXPECT_EQ(checked(made->stored, "hunter2"), crypto::PasswordVerdict::differs);
}

TEST(AdminTool, UserWithNoUsernameIsUsage) {
  expect_usage(run({"user"}, password + "\n"));
  expect_usage(run({"user", "--scope", "lir:read"}, password + "\n"));
}

TEST(AdminTool, AnOptionItDoesNotKnowIsUsage) { expect_usage(run(user({"ada", "--password", "hunter2"}), password + "\n")); }

TEST(AdminTool, AnOptionWithoutItsValueIsUsage) {
  expect_usage(run(user({"ada", "--scope"}), password + "\n"));
  expect_usage(run(user({"ada", "--subject"}), password + "\n"));
}

TEST(AdminTool, ACostThatIsNotANumberIsUsage) {
  expect_usage(run({"user", "--memory-kib", "lots", "ada"}, password + "\n"));
  expect_usage(run({"user", "--passes", "-1", "ada"}, password + "\n"));
}

TEST(AdminTool, AUsernamePastItsBoundFailsAndPrintsNoLine) { expect_no_line(run(user({std::string(257, 'a')}), password + "\n")); }

TEST(AdminTool, ACostArgon2idDoesNotTakeFailsAndPrintsNoLine) {
  const auto ran = run({"user", "--memory-kib", "1", "--passes", "1", "ada"}, password + "\n");
  expect_no_line(ran);
  EXPECT_EQ(ran.err.find(password), npos);
}

TEST(AdminTool, TokenStillPrintsItsTokenAndItsLine) {
  const auto ran = run({"token", "deployer", "--scope", "lir:read"}, std::nullopt);
  ASSERT_EQ(ran.status, 0) << ran.err;
  // 32 bytes as unpadded base64url, then its entry.
  EXPECT_EQ(ran.out.find("\n- {subject: deployer, "), 43u) << ran.out;
}

TEST(AdminTool, NoCommandIsUsageNamingBoth) {
  const auto ran = run({}, std::nullopt);
  expect_usage(ran);
  EXPECT_NE(ran.err.find("dannan-admin token <subject>"), npos) << ran.err;
}

}  // namespace
}  // namespace dannan::admin
