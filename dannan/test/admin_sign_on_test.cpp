//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The admin kit's password sign-on, without HTTP (TODO/2026-12-23-admin-password-sign-on.md, "Tests, each
// seen red first"): the sign-on, its back-off, its sessions, its stored forms, its bounds, its executors
// and its log, then FirstOf, users_from and make_user. Time is stepped by hand and both executors are
// driven by hand; one test, of the hashing ceiling, runs the hashing executor on threads and holds the
// hashes at a gate. The routes are admin_sign_on_http_test.cpp's.

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/admin/sign_on.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/sign_on_fakes.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::admin {
namespace {

using namespace std::chrono_literals;
using Kind = SignedOn::Kind;
using test::secret_of;

constexpr uint64_t now_ms = 1793700000000ull;
constexpr uint64_t hour_ms = 60ull * 60 * 1000;
// The password every user of these tests has.
const std::string password = "correct horse battery staple";
const size_t npos = std::string::npos;

SignOnFrom from(const std::string& address, bool plain = false, bool loopback = false) {
  SignOnFrom out;
  out.address = address;
  out.plain = plain;
  out.loopback = loopback;
  return out;
}

struct Fixture : ::testing::Test {
  const crypto::openssl::EvpHash sha3{crypto::algorithm::sha3_256};
  test::CountingHash digests{sha3};
  test::SeededEntropy entropy{7};
  test::SteppedTime time;
  test::SteppedWall wall{now_ms};
  std::shared_ptr<test::RecordingSink> log = std::make_shared<test::RecordingSink>();
  // The caller's executor, and the one passwords are hashed on: each run by hand.
  boost::asio::io_context io;
  boost::asio::io_context workers;
  test::HeldUsers store;
  // `forms` makes the users' stored forms, so that `hasher`, the sign-on's own, counts the sign-on alone.
  test::FormHash forms;
  test::FormHash hasher;
  SignOnOptions options;
  std::unique_ptr<PasswordSignOn> made;

  Fixture() {
    options.unknown_cost = test::form_cost;
    auto ada = user("ada", {"lir:admin", "lir:read"});
    ada.subject = "user-1";
    ada.name = "Ada";
    store.held.push_back(std::move(ada));
  }

  User user(const std::string& username, std::vector<std::string> scopes = {"lir:read"}, const crypto::PasswordCost& cost = test::form_cost,
            const std::string& secret = password) {
    User out;
    out.username = username;
    out.subject = username + "-subject";
    out.stored = forms.hash(secret_of(secret), cost);
    out.scopes = std::move(scopes);
    return out;
  }

  status::ScopedLogger logger() { return status::ScopedLogger(log, "admin.sign-on"); }

  std::unique_ptr<PasswordSignOn> build(const crypto::Hash& hash) {
    return std::make_unique<PasswordSignOn>(options, store, hasher, hash, entropy, time, wall, workers.get_executor(), logger());
  }

  // The sign-on, made at first use: a test sets its options and its users before.
  PasswordSignOn& sign_on() {
    if (!made) made = build(digests);
    return *made;
  }

  // Runs both executors until neither has anything left.
  void settle() {
    for (;;) {
      workers.restart();
      io.restart();
      if (workers.poll() + io.poll() == 0) return;
    }
  }

  // Starts a sign-on and runs nothing: its answer lands in `into` once the executors are run.
  void start(const std::string& username, const std::string& secret, const std::string& address, std::optional<SignedOn>& into) {
    sign_on().sign_on(username, secret_of(secret), from(address), io.get_executor(), [&into](SignedOn answer) { into = std::move(answer); });
  }

  SignedOn attempt(const std::string& username, const std::string& secret, const SignOnFrom& where = from("192.0.2.1")) {
    std::optional<SignedOn> got;
    sign_on().sign_on(username, secret_of(secret), where, io.get_executor(), [&got](SignedOn answer) { got = std::move(answer); });
    settle();
    if (!got) throw std::logic_error("no answer");
    return *got;
  }

  // The right pair, which must sign on.
  SignedOn on(const std::string& username = "ada", const std::string& address = "192.0.2.1") {
    auto answer = attempt(username, password, from(address));
    EXPECT_EQ(answer.kind, Kind::signed_on) << username << " was not signed on";
    return answer;
  }

  // A wrong password that must be hashed: the name's count and the address's each go up by one.
  void fail(const std::string& username, const std::string& address) {
    const auto before = hasher.spent();
    EXPECT_EQ(attempt(username, "not the password", from(address)).kind, Kind::unauthorized);
    EXPECT_EQ(hasher.spent(), before + 1) << "the attempt was not hashed";
  }

  // The seconds the right pair is refused for now, by its answer; -1 when it is not refused.
  int64_t refused_for(const std::string& username, const std::string& address) {
    const auto answer = attempt(username, password, from(address));
    return answer.kind == Kind::rate_limited ? static_cast<int64_t>(answer.retry_after.count()) : -1;
  }

  Verdict verdict(Verifier& verifier, const std::string& credential) {
    std::optional<Verdict> got;
    verifier.verify(credential, io.get_executor(), [&got](Verdict answer) { got = std::move(answer); });
    settle();
    if (!got) throw std::logic_error("no verdict");
    return *got;
  }

  Verdict verdict(const std::string& credential) { return verdict(sign_on(), credential); }

  bool resolves(const std::string& token) { return verdict(token).kind == Verdict::Kind::resolved; }

  // A ceiling of 1024 KiB on the sign-on and on its hash alike, and one user whose form is past it.
  void hold_forms_to_a_megabyte() {
    hasher.limits.max_memory_kib = 1024;
    hasher.limits.max_iterations = 4;
    hasher.limits.max_lanes = 4;
    options.stored_ceiling = crypto::PasswordCost{1024, 4, 4};
    options.cost_floor = crypto::PasswordCost{8, 1, 1};
    options.unknown_cost = crypto::PasswordCost{1024, 2, 1};
    store.held.clear();
    store.held.push_back(user("big", {"lir:read"}, crypto::PasswordCost{2048, 2, 1}));
  }

  // One user whose stored form is no Argon2id form at all.
  void add_an_unreadable_form() {
    auto bad = user("bad");
    bad.stored = "$argon2id$this-is-not-a-form";
    store.held.push_back(std::move(bad));
  }
};

using AdminSignOn = Fixture;

// --- Signing on ------------------------------------------------------------------

TEST_F(AdminSignOn, TheRightPairSignsOnWithSubjectNameScopesAcrAndAuthTime) {
  const auto answer = attempt("ada", password);
  ASSERT_EQ(answer.kind, Kind::signed_on);
  EXPECT_EQ(answer.principal.subject, "user-1");
  EXPECT_EQ(answer.principal.name, std::optional<std::string>("Ada"));
  EXPECT_EQ(answer.principal.scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
  EXPECT_EQ(answer.principal.acr, std::optional<std::string>("urn:dannan:acr:password"));
  EXPECT_EQ(answer.principal.auth_time_unix_ms, std::optional<uint64_t>(now_ms));
  EXPECT_EQ(answer.expires_unix_ms, now_ms + 12 * hour_ms);
  EXPECT_EQ(sign_on().session_count(), 1u);
}

TEST_F(AdminSignOn, ASessionTokenIsThePrefixThen32BytesAsUnpaddedBase64url) {
  const auto token = attempt("ada", password).token;
  ASSERT_EQ(token.size(), 47u);
  EXPECT_EQ(token.substr(0, 4), "dss_");
  EXPECT_EQ(token.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_", 4), npos) << token;
}

TEST_F(AdminSignOn, TwoSignOnsGiveTwoTokens) {
  const auto first = on().token;
  const auto second = on().token;
  EXPECT_NE(first, second);
  EXPECT_EQ(sign_on().session_count(), 2u);
}

TEST_F(AdminSignOn, ASessionTokenResolvesToItsUser) {
  const auto token = on().token;
  const auto answer = verdict(token);
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "user-1");
  EXPECT_EQ(answer.principal.name, std::optional<std::string>("Ada"));
  EXPECT_EQ(answer.principal.scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
  EXPECT_EQ(answer.principal.acr, std::optional<std::string>("urn:dannan:acr:password"));
}

TEST_F(AdminSignOn, AWrongPasswordIsUnauthorizedAndSpendsOneHash) {
  const auto answer = attempt("ada", "not the password");
  EXPECT_EQ(answer.kind, Kind::unauthorized);
  EXPECT_TRUE(answer.token.empty());
  EXPECT_EQ(hasher.spent(), 1u);
  EXPECT_EQ(hasher.checks(), 1u);
  EXPECT_EQ(sign_on().session_count(), 0u);
}

TEST_F(AdminSignOn, AnUnknownUserIsUnauthorizedAndSpendsOneHash) {
  const auto answer = attempt("nobody", password);
  EXPECT_EQ(answer.kind, Kind::unauthorized);
  EXPECT_TRUE(answer.token.empty());
  EXPECT_EQ(hasher.spent(), 1u);
  EXPECT_EQ(hasher.checks(), 1u);
  EXPECT_EQ(sign_on().session_count(), 0u);
}

TEST_F(AdminSignOn, AWrongPasswordAndAnUnknownUserAreToldApartByNothing) {
  const auto wrong = attempt("ada", "not the password", from("192.0.2.1"));
  const auto unknown = attempt("nobody", password, from("192.0.2.2"));
  ASSERT_EQ(hasher.spent(), 2u);
  EXPECT_EQ(wrong.kind, unknown.kind);
  EXPECT_EQ(wrong.token, unknown.token);
  EXPECT_EQ(wrong.expires_unix_ms, unknown.expires_unix_ms);
  EXPECT_EQ(wrong.retry_after.count(), unknown.retry_after.count());
  EXPECT_EQ(wrong.principal.subject, unknown.principal.subject);
  EXPECT_EQ(wrong.principal.name, unknown.principal.name);
  EXPECT_EQ(wrong.principal.scopes, unknown.principal.scopes);
  EXPECT_EQ(wrong.principal.acr, unknown.principal.acr);
  EXPECT_EQ(wrong.principal.auth_time_unix_ms, unknown.principal.auth_time_unix_ms);
  EXPECT_TRUE(wrong.principal.subject.empty());
}

TEST_F(AdminSignOn, AnEmptyPasswordIsCheckedLikeAnyOther) {
  EXPECT_EQ(attempt("ada", "").kind, Kind::unauthorized);
  EXPECT_EQ(hasher.spent(), 1u);
}

// --- Back-off --------------------------------------------------------------------

TEST_F(AdminSignOn, AFirstFailureIsRefusedForTheFirstDelay) {
  fail("ada", "192.0.2.1");
  const auto again = attempt("ada", password);
  EXPECT_EQ(again.kind, Kind::rate_limited);
  EXPECT_EQ(again.retry_after.count(), 1);
  time.advance(999ms);
  EXPECT_EQ(attempt("ada", password).kind, Kind::rate_limited);
  time.advance(1ms);
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, TheFirstDelayIsTheOptionGiven) {
  options.backoff_first = 5000ms;
  fail("ada", "192.0.2.1");
  EXPECT_EQ(refused_for("ada", "192.0.2.1"), 5);
}

TEST_F(AdminSignOn, TheBackOffDoublesWithEachFailureInARow) {
  for (const int expected : {1, 2, 4, 8, 16}) {
    fail("ada", "192.0.2.1");
    EXPECT_EQ(refused_for("ada", "192.0.2.1"), expected);
    time.advance(std::chrono::seconds(expected));
  }
}

TEST_F(AdminSignOn, AUsernamesBackOffStopsAtItsCeiling) {
  int tried = 0;
  for (const int expected : {1, 2, 4, 8, 16, 30, 30, 30}) {
    // Each failure from an address of its own, and each look from one that never failed: the name's count alone.
    fail("ada", "192.0.2." + std::to_string(++tried));
    EXPECT_EQ(refused_for("ada", "198.51.100." + std::to_string(tried)), expected);
    time.advance(std::chrono::seconds(expected));
  }
}

TEST_F(AdminSignOn, AnAddresssBackOffStopsAtItsCeiling) {
  int tried = 0;
  for (const int expected : {1, 2, 4, 8, 16, 32, 64, 128, 256, 300, 300}) {
    // Each failure under a name of its own, and each look as a user who never failed: the address's count alone.
    fail("nobody-" + std::to_string(++tried), "192.0.2.1");
    EXPECT_EQ(refused_for("ada", "192.0.2.1"), expected);
    time.advance(std::chrono::seconds(expected));
  }
}

TEST_F(AdminSignOn, NothingIsHashedWhileABackOffRuns) {
  fail("ada", "192.0.2.1");
  const auto checks = hasher.checks();
  EXPECT_EQ(attempt("ada", password).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", "not the password").kind, Kind::rate_limited);
  EXPECT_EQ(hasher.checks(), checks);
}

TEST_F(AdminSignOn, AnAttemptDuringABackOffDoesNotLengthenIt) {
  fail("ada", "192.0.2.1");
  time.advance(600ms);
  EXPECT_EQ(attempt("ada", "not the password").kind, Kind::rate_limited);
  time.advance(400ms);
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, ASuccessClearsTheUsernamesCount) {
  fail("ada", "192.0.2.1");
  time.advance(1s);
  fail("ada", "192.0.2.2");
  time.advance(2s);
  on("ada", "192.0.2.3");
  fail("ada", "192.0.2.4");
  EXPECT_EQ(refused_for("ada", "192.0.2.5"), 1);
}

TEST_F(AdminSignOn, ASuccessClearsTheAddresssCount) {
  fail("nobody-1", "192.0.2.1");
  time.advance(1s);
  fail("nobody-2", "192.0.2.1");
  time.advance(2s);
  on("ada", "192.0.2.1");
  fail("nobody-3", "192.0.2.1");
  EXPECT_EQ(refused_for("ada", "192.0.2.1"), 1);
}

TEST_F(AdminSignOn, AnAddressIsCountedWhateverTheUsername) {
  fail("nobody", "192.0.2.1");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.1")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", password, from("192.0.2.2")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AUsernameIsCountedWhateverTheAddress) {
  store.held.push_back(user("bob"));
  fail("ada", "192.0.2.1");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.2")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("bob", password, from("192.0.2.2")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AUsernameThatIsNotConfiguredIsCountedAsOneThatIs) {
  fail("nobody", "192.0.2.1");
  const auto again = attempt("nobody", password, from("192.0.2.2"));
  EXPECT_EQ(again.kind, Kind::rate_limited);
  EXPECT_EQ(again.retry_after.count(), 1);
}

TEST_F(AdminSignOn, AnIpv6AddressIsCountedByItsSlash64) {
  fail("nobody", "2001:db8:1:2::1");
  EXPECT_EQ(attempt("ada", password, from("2001:db8:1:2:ffff:ffff:ffff:9")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", password, from("2001:db8:1:3::1")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AnIpv4MappedAddressIsCountedAsItsIpv4) {
  fail("nobody", "::ffff:192.0.2.7");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.7")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", password, from("192.0.2.8")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, TheAddressTableHoldsTrackedEntriesAndTheSoonestToEndGoes) {
  options.tracked = 2;
  fail("nobody-1", "192.0.2.1");
  time.advance(500ms);
  fail("nobody-2", "192.0.2.2");
  // The table is full: the third address takes the place of the first, whose back-off ends soonest.
  fail("nobody-3", "192.0.2.3");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.2")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", password, from("192.0.2.3")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("ada", password, from("192.0.2.1")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, TheUnknownNameTableHoldsTrackedEntriesAndTheSoonestToEndGoes) {
  options.tracked = 2;
  fail("nobody-1", "192.0.2.1");
  time.advance(500ms);
  fail("nobody-2", "192.0.2.2");
  fail("nobody-3", "192.0.2.3");
  // Each look comes from an address that never failed, so it is the name that is counted or not.
  EXPECT_EQ(attempt("nobody-2", password, from("198.51.100.2")).kind, Kind::rate_limited);
  EXPECT_EQ(attempt("nobody-3", password, from("198.51.100.3")).kind, Kind::rate_limited);
  fail("nobody-1", "198.51.100.1");
}

TEST_F(AdminSignOn, AFloodOfMadeUpNamesDoesNotEvictAConfiguredUsersBackOff) {
  options.tracked = 4;
  fail("ada", "192.0.2.1");
  // Five times what either table holds, each name and each address new: both tables fill and churn.
  for (int i = 0; i < 20; ++i) fail("made-up-" + std::to_string(i), "10.0.0." + std::to_string(i + 1));
  EXPECT_EQ(refused_for("ada", "198.51.100.9"), 1);
}

TEST_F(AdminSignOn, AUserCeilingOfZeroCountsNoUsername) {
  options.backoff_user_ceiling = 0ms;
  fail("ada", "192.0.2.1");
  fail("nobody", "192.0.2.2");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.3")).kind, Kind::signed_on);
  fail("nobody", "192.0.2.4");
}

TEST_F(AdminSignOn, AnAddressCeilingOfZeroCountsNoAddress) {
  options.backoff_address_ceiling = 0ms;
  fail("nobody", "192.0.2.1");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.1")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, TrackedOfZeroCountsNoAddressAndNoUnknownName) {
  options.tracked = 0;
  fail("nobody", "192.0.2.1");
  fail("nobody", "192.0.2.1");
  EXPECT_EQ(attempt("ada", password, from("192.0.2.1")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, TrackedOfZeroStillCountsAConfiguredUser) {
  options.tracked = 0;
  fail("ada", "192.0.2.1");
  EXPECT_EQ(refused_for("ada", "192.0.2.2"), 1);
}

TEST_F(AdminSignOn, ABackOffCountsOnTheTimeSourceNotTheWallClock) {
  fail("ada", "192.0.2.1");
  wall.advance(std::chrono::hours(1));
  EXPECT_EQ(attempt("ada", password).kind, Kind::rate_limited);
  time.advance(1s);
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

// --- Sessions --------------------------------------------------------------------

TEST_F(AdminSignOn, ASessionEndsAtItsLifetime) {
  options.idle = 0s;
  const auto token = on().token;
  time.advance(12h - 1s);
  EXPECT_TRUE(resolves(token));
  time.advance(1s);
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(sign_on().session_count(), 0u);
}

TEST_F(AdminSignOn, TheLifetimeIsTheOptionGiven) {
  options.lifetime = 60s;
  const auto answer = on();
  EXPECT_EQ(answer.expires_unix_ms, now_ms + 60'000);
  time.advance(59s);
  EXPECT_TRUE(resolves(answer.token));
  time.advance(1s);
  EXPECT_FALSE(resolves(answer.token));
}

TEST_F(AdminSignOn, ASessionEndsWhenItHasNotBeenUsedForTheIdleTime) {
  const auto token = on().token;
  time.advance(30min - 1s);
  EXPECT_EQ(sign_on().session_count(), 1u);
  time.advance(1s);
  EXPECT_FALSE(resolves(token));
}

TEST_F(AdminSignOn, AUseMovesTheIdleBoundOn) {
  const auto token = on().token;
  time.advance(29min);
  EXPECT_TRUE(resolves(token));
  time.advance(29min);
  EXPECT_TRUE(resolves(token));
  time.advance(30min);
  EXPECT_FALSE(resolves(token));
}

TEST_F(AdminSignOn, AnIdleOfZeroIsNoIdleBound) {
  options.idle = 0s;
  const auto token = on().token;
  time.advance(11h);
  EXPECT_TRUE(resolves(token));
}

TEST_F(AdminSignOn, AStepOfTheWallClockNeitherStretchesNorCutsASession) {
  options.idle = 0s;
  const auto token = on().token;
  // A day forward on the wall clock ends nothing; twelve hours on the time source, the wall clock still, does.
  wall.advance(std::chrono::hours(24));
  EXPECT_TRUE(resolves(token));
  time.advance(12h);
  EXPECT_FALSE(resolves(token));
}

TEST_F(AdminSignOn, AVerdictShowsWhenThePasswordWasCheckedAndWhenTheSessionEnds) {
  options.idle = 0s;
  const auto token = on().token;
  time.advance(10min);
  wall.advance(std::chrono::minutes(10));
  const auto answer = verdict(token);
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.auth_time_unix_ms, std::optional<uint64_t>(now_ms));
  EXPECT_EQ(answer.expires_unix_ms, std::optional<uint64_t>(now_ms + 12 * hour_ms));
}

TEST_F(AdminSignOn, AVerdictsFiguresAreTheWallClockNowLessAndPlusTheTimeSources) {
  options.idle = 0s;
  const auto token = on().token;
  time.advance(10min);
  // The wall clock has been stepped an hour on: ten minutes passed, and it says seventy.
  wall.advance(std::chrono::minutes(70));
  const auto answer = verdict(token);
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.auth_time_unix_ms, std::optional<uint64_t>(now_ms + hour_ms));
  EXPECT_EQ(answer.expires_unix_ms, std::optional<uint64_t>(now_ms + 13 * hour_ms));
}

TEST_F(AdminSignOn, SigningOutEndsTheSession) {
  const auto token = on().token;
  EXPECT_TRUE(sign_on().sign_out(token));
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(sign_on().session_count(), 0u);
}

TEST_F(AdminSignOn, SigningOutEndsThatSessionAlone) {
  const auto first = on().token;
  const auto second = on().token;
  EXPECT_TRUE(sign_on().sign_out(first));
  EXPECT_FALSE(resolves(first));
  EXPECT_TRUE(resolves(second));
}

TEST_F(AdminSignOn, SigningOutATokenThatNamesNoSessionEndsNothing) {
  const auto token = on().token;
  EXPECT_FALSE(sign_on().sign_out("dss_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
  EXPECT_FALSE(sign_on().sign_out("a-configured-token"));
  EXPECT_FALSE(sign_on().sign_out(""));
  EXPECT_EQ(sign_on().session_count(), 1u);
  EXPECT_TRUE(resolves(token));
}

TEST_F(AdminSignOn, SigningOutTwiceIsFalseTheSecondTime) {
  const auto token = on().token;
  EXPECT_TRUE(sign_on().sign_out(token));
  EXPECT_FALSE(sign_on().sign_out(token));
}

TEST_F(AdminSignOn, AUserHoldsSessionsPerUserAndTheOldestEnds) {
  options.sessions_per_user = 2;
  const auto first = on().token;
  const auto second = on().token;
  const auto third = on().token;
  EXPECT_EQ(sign_on().session_count(), 2u);
  EXPECT_FALSE(resolves(first));
  EXPECT_TRUE(resolves(second));
  EXPECT_TRUE(resolves(third));
}

TEST_F(AdminSignOn, PastTheSessionCeilingTheOldestOfTheUserSigningOnEnds) {
  options.sessions = 2;
  store.held.push_back(user("bob"));
  // Bob's is the oldest of all, and it is Ada who signs on again: Ada's own oldest goes.
  const auto bobs = on("bob").token;
  const auto first = on("ada").token;
  const auto second = on("ada").token;
  EXPECT_EQ(sign_on().session_count(), 2u);
  EXPECT_TRUE(resolves(bobs));
  EXPECT_FALSE(resolves(first));
  EXPECT_TRUE(resolves(second));
}

TEST_F(AdminSignOn, PastTheSessionCeilingAUserWithNoSessionTakesThePlaceOfTheOldestOfAll) {
  options.sessions = 2;
  store.held.push_back(user("bob"));
  store.held.push_back(user("cat"));
  const auto adas = on("ada").token;
  const auto bobs = on("bob").token;
  const auto cats = on("cat").token;
  EXPECT_EQ(sign_on().session_count(), 2u);
  EXPECT_FALSE(resolves(adas));
  EXPECT_TRUE(resolves(bobs));
  EXPECT_TRUE(resolves(cats));
}

TEST_F(AdminSignOn, AnEndedSessionMakesRoomBeforeALiveOneEnds) {
  options.sessions = 2;
  store.held.push_back(user("bob"));
  store.held.push_back(user("cat"));
  const auto bobs = on("bob").token;
  time.advance(1min);
  const auto adas = on("ada").token;
  time.advance(19min);
  EXPECT_TRUE(resolves(bobs));
  time.advance(12min);
  // Ada's has now gone unused past the idle time; Bob's, the oldest of all, was used and lives.
  const auto cats = on("cat").token;
  EXPECT_EQ(sign_on().session_count(), 2u);
  EXPECT_TRUE(resolves(bobs));
  EXPECT_TRUE(resolves(cats));
  EXPECT_FALSE(resolves(adas));
}

// --- Reload ----------------------------------------------------------------------

TEST_F(AdminSignOn, AReloadEndsTheSessionsOfAUserWhoIsGone) {
  const auto token = on().token;
  store.held.clear();
  store.held.push_back(user("bob"));
  sign_on().reload();
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(sign_on().session_count(), 0u);
  EXPECT_EQ(attempt("ada", password).kind, Kind::unauthorized);
}

TEST_F(AdminSignOn, AReloadEndsTheSessionsOfAUserWhoseStoredFormChanged) {
  const auto token = on().token;
  store.held[0].stored = forms.hash(secret_of("another password"), test::form_cost);
  sign_on().reload();
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(attempt("ada", "another password").kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AReloadEndsTheSessionsOfAUserWhoseScopesChanged) {
  const auto token = on().token;
  store.held[0].scopes = {"lir:read"};
  sign_on().reload();
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(on().principal.scopes, (std::vector<std::string>{"lir:read"}));
}

TEST_F(AdminSignOn, AReloadEndsTheSessionsOfAUserWhoseSubjectChanged) {
  const auto token = on().token;
  store.held[0].subject = "user-2";
  sign_on().reload();
  EXPECT_FALSE(resolves(token));
  EXPECT_EQ(on().principal.subject, "user-2");
}

TEST_F(AdminSignOn, AReloadKeepsTheSessionsOfAUserItLeavesAsItWas) {
  const auto token = on().token;
  store.held.push_back(user("bob"));
  sign_on().reload();
  EXPECT_EQ(store.reads, 2);
  EXPECT_TRUE(resolves(token));
}

TEST_F(AdminSignOn, AKeptSessionShowsItsUsersNewName) {
  const auto token = on().token;
  store.held[0].name = "Countess of Lovelace";
  sign_on().reload();
  const auto answer = verdict(token);
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.name, std::optional<std::string>("Countess of Lovelace"));
}

TEST_F(AdminSignOn, AReloadKeepsAUsersBackOff) {
  fail("ada", "192.0.2.1");
  sign_on().reload();
  EXPECT_EQ(refused_for("ada", "192.0.2.2"), 1);
}

TEST_F(AdminSignOn, AUserAddedAtAReloadCanSignOn) {
  EXPECT_EQ(attempt("bob", password, from("192.0.2.1")).kind, Kind::unauthorized);
  store.held.push_back(user("bob"));
  sign_on().reload();
  const auto answer = attempt("bob", password, from("192.0.2.2"));
  ASSERT_EQ(answer.kind, Kind::signed_on);
  EXPECT_EQ(answer.principal.subject, "bob-subject");
}

TEST_F(AdminSignOn, ANameThatBecomesAUsersIsNoLongerCountedAsAnUnknownOne) {
  fail("bob", "192.0.2.1");
  store.held.push_back(user("bob"));
  sign_on().reload();
  EXPECT_EQ(attempt("bob", password, from("192.0.2.2")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AReloadSpendsNoHash) {
  sign_on();
  const auto hashes = hasher.hashes();
  const auto checks = hasher.checks();
  sign_on().reload();
  EXPECT_EQ(store.reads, 2);
  EXPECT_EQ(hasher.hashes(), hashes);
  EXPECT_EQ(hasher.checks(), checks);
}

TEST_F(AdminSignOn, AStoreThatCannotBeReadAtAReloadKeepsTheUsersAndTheSessions) {
  const auto token = on().token;
  store.broken = true;
  EXPECT_THROW(sign_on().reload(), std::runtime_error);
  EXPECT_TRUE(resolves(token));
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AUserGivenTwiceAtAReloadIsRefusedAndNothingChanges) {
  const auto token = on().token;
  auto changed = store.held[0];
  changed.scopes = {"lir:read"};
  store.held.clear();
  store.held.push_back(changed);
  store.held.push_back(changed);
  EXPECT_THROW(sign_on().reload(), std::invalid_argument);
  const auto answer = verdict(token);
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
}

TEST_F(AdminSignOn, AUserWithNoUsernameAtAReloadIsRefusedAndNothingChanges) {
  const auto token = on().token;
  store.held.push_back(user(""));
  EXPECT_THROW(sign_on().reload(), std::invalid_argument);
  EXPECT_TRUE(resolves(token));
}

// --- Stored forms ----------------------------------------------------------------

TEST_F(AdminSignOn, AFormBelowTheCostFloorIsWarnedOfAtLoadAndAtEachReload) {
  store.held.push_back(user("low", {"lir:read"}, crypto::PasswordCost{8192, 1, 1}));
  sign_on();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user low has a stored form made below the cost floor (8192 KiB, 1 passes, 1 lanes"), 1u) << log->text();
  sign_on().reload();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user low has a stored form made below the cost floor"), 2u);
  // The cost was read from the form: nothing was spent to find it.
  EXPECT_EQ(hasher.checks(), 0u);
}

TEST_F(AdminSignOn, AFormBelowTheCostFloorStillSignsOn) {
  store.held.push_back(user("low", {"lir:read"}, crypto::PasswordCost{8192, 1, 1}));
  EXPECT_EQ(attempt("low", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AFormAtTheFloorIsNotWarnedOf) {
  sign_on();
  EXPECT_EQ(store.reads, 1);
  EXPECT_EQ(log->count(status::LogLevel::warn, "ada"), 0u) << log->text();
}

TEST_F(AdminSignOn, TheCostFloorIsTheOptionGiven) {
  options.cost_floor = crypto::PasswordCost{32768, 2, 1};
  sign_on();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user ada has a stored form made below the cost floor"), 1u) << log->text();
}

TEST_F(AdminSignOn, AFormThatCannotBeReadIsWarnedOfAtLoadAndAtEachReload) {
  add_an_unreadable_form();
  sign_on();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user bad cannot sign on: the stored form cannot be read as Argon2id"), 1u) << log->text();
  sign_on().reload();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user bad cannot sign on: the stored form cannot be read as Argon2id"), 2u);
}

TEST_F(AdminSignOn, AFormThatCannotBeReadAnswersAsAWrongPasswordDoesAndSpendsOneHash) {
  add_an_unreadable_form();
  const auto answer = attempt("bad", password);
  EXPECT_EQ(answer.kind, Kind::unauthorized);
  EXPECT_TRUE(answer.token.empty());
  EXPECT_EQ(hasher.spent(), 1u);
}

TEST_F(AdminSignOn, AFormThatCannotBeReadCostsOneUserAndNotTheOthers) {
  add_an_unreadable_form();
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AFormPastTheCeilingIsWarnedOfAtLoadAndAtEachReload) {
  hold_forms_to_a_megabyte();
  sign_on();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user big cannot sign on: the stored form costs more than is spent on one (2048 KiB, 2 passes, 1 lanes)"),
            1u)
      << log->text();
  sign_on().reload();
  EXPECT_EQ(log->count(status::LogLevel::warn, "the user big cannot sign on: the stored form costs more than is spent on one"), 2u);
  EXPECT_EQ(hasher.checks(), 0u);
}

TEST_F(AdminSignOn, AFormPastTheCeilingAnswersAsAWrongPasswordDoesAndSpendsOneHash) {
  hold_forms_to_a_megabyte();
  const auto answer = attempt("big", password);
  EXPECT_EQ(answer.kind, Kind::unauthorized);
  EXPECT_TRUE(answer.token.empty());
  // Nothing is spent on the form past the ceiling; the one hash is the unknown user's, so the answer costs the same.
  EXPECT_EQ(hasher.checks(), 2u);
  EXPECT_EQ(hasher.spent(), 1u);
}

TEST_F(AdminSignOn, AFailureOnAFormThatCannotBeUsedSaysSoInTheLog) {
  hold_forms_to_a_megabyte();
  attempt("big", password);
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on failed from 192.0.2.1 for big, whose stored form cannot be used ("), 1u) << log->text();
}

TEST_F(AdminSignOn, AFailureOnAFormThatCannotBeUsedIsCounted) {
  add_an_unreadable_form();
  EXPECT_EQ(attempt("bad", password, from("192.0.2.1")).kind, Kind::unauthorized);
  EXPECT_EQ(attempt("bad", password, from("192.0.2.2")).kind, Kind::rate_limited);
}

TEST_F(AdminSignOn, NoLogLineHoldsAStoredForm) {
  add_an_unreadable_form();
  store.held.push_back(user("low", {"lir:read"}, crypto::PasswordCost{8192, 1, 1}));
  sign_on();
  sign_on().reload();
  attempt("bad", password, from("192.0.2.1"));
  attempt("low", "not the password", from("192.0.2.2"));
  attempt("ada", password, from("192.0.2.3"));
  ASSERT_GE(log->count(status::LogLevel::warn, "cannot sign on"), 2u);
  const auto said = log->text();
  for (const auto& held : store.held) EXPECT_EQ(said.find(held.stored), npos) << held.username;
  EXPECT_EQ(said.find("$argon2id$"), npos) << said;
}

// --- Bounds ----------------------------------------------------------------------

TEST_F(AdminSignOn, APasswordPastItsBoundIsRefusedUnhashedAndUncounted) {
  options.password_bytes = password.size();
  EXPECT_EQ(attempt("ada", password + "x").kind, Kind::invalid);
  EXPECT_EQ(hasher.checks(), 0u);
  // Nothing was counted: the right pair is taken at once.
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, APasswordOfExactlyItsBoundIsTaken) {
  options.password_bytes = password.size();
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AUsernamePastItsBoundIsRefusedUnhashedAndUncounted) {
  options.username_bytes = 3;
  EXPECT_EQ(attempt("adaa", password).kind, Kind::invalid);
  EXPECT_EQ(hasher.checks(), 0u);
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, AnEmptyUsernameIsRefusedUnhashedAndUncounted) {
  EXPECT_EQ(attempt("", password).kind, Kind::invalid);
  EXPECT_EQ(hasher.checks(), 0u);
  EXPECT_EQ(attempt("ada", password).kind, Kind::signed_on);
}

// --- Executors and ceilings ------------------------------------------------------

TEST_F(AdminSignOn, APasswordIsHashedOnTheHashingExecutorNeverTheCallers) {
  std::optional<SignedOn> got;
  start("ada", password, "192.0.2.1", got);
  EXPECT_EQ(hasher.checks(), 0u);
  io.restart();
  io.poll();
  EXPECT_EQ(hasher.checks(), 0u);
  EXPECT_FALSE(got);
  workers.restart();
  workers.poll();
  EXPECT_EQ(hasher.checks(), 1u);
  EXPECT_FALSE(got);
  io.restart();
  io.poll();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Kind::signed_on);
}

TEST_F(AdminSignOn, ARefusalIsPostedNeverCalledInline) {
  fail("ada", "192.0.2.1");
  std::optional<SignedOn> got;
  start("ada", password, "192.0.2.1", got);
  EXPECT_FALSE(got);
  settle();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Kind::rate_limited);
}

TEST_F(AdminSignOn, AVerdictIsPostedNeverCalledInline) {
  const auto token = on().token;
  std::optional<Verdict> got;
  sign_on().verify(token, io.get_executor(), [&got](Verdict answer) { got = std::move(answer); });
  EXPECT_FALSE(got);
  settle();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Verdict::Kind::resolved);
}

TEST_F(AdminSignOn, WithOneHashingAndNoneWaitingASecondSignOnIsBusy) {
  options.hashing = 1;
  options.waiting = 0;
  options.busy_retry = 7s;
  std::optional<SignedOn> first;
  std::optional<SignedOn> second;
  start("ada", password, "192.0.2.1", first);
  start("ada", password, "192.0.2.2", second);
  io.restart();
  io.poll();
  EXPECT_FALSE(first);
  ASSERT_TRUE(second);
  EXPECT_EQ(second->kind, Kind::busy);
  EXPECT_EQ(second->retry_after.count(), 7);
  settle();
  ASSERT_TRUE(first);
  EXPECT_EQ(first->kind, Kind::signed_on);
  EXPECT_EQ(hasher.checks(), 1u);
}

TEST_F(AdminSignOn, ABusyAnswerCountsNoFailure) {
  options.hashing = 1;
  options.waiting = 0;
  std::optional<SignedOn> first;
  std::optional<SignedOn> second;
  start("ada", password, "192.0.2.1", first);
  start("ada", "not the password", "192.0.2.2", second);
  settle();
  ASSERT_TRUE(second);
  EXPECT_EQ(second->kind, Kind::busy);
  EXPECT_EQ(attempt("ada", password, from("192.0.2.2")).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, HashingOfTwoTakesTwoBeforeAnyIsBusy) {
  options.hashing = 2;
  options.waiting = 0;
  std::optional<SignedOn> first;
  std::optional<SignedOn> second;
  std::optional<SignedOn> third;
  start("ada", password, "192.0.2.1", first);
  start("ada", password, "192.0.2.2", second);
  start("ada", password, "192.0.2.3", third);
  io.restart();
  io.poll();
  EXPECT_FALSE(first);
  EXPECT_FALSE(second);
  ASSERT_TRUE(third);
  EXPECT_EQ(third->kind, Kind::busy);
  settle();
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_EQ(first->kind, Kind::signed_on);
  EXPECT_EQ(second->kind, Kind::signed_on);
}

TEST_F(AdminSignOn, SignOnsWaitUpToWaitingAndAreAnsweredInTheOrderTheyCame) {
  options.hashing = 1;
  options.waiting = 2;
  // What was answered, in order: a sign-on's place, negative when it was not signed on.
  std::vector<int> order;
  for (int place = 1; place <= 4; ++place)
    sign_on().sign_on("ada", secret_of(password), from("192.0.2." + std::to_string(place)), io.get_executor(),
                      [&order, place](SignedOn answer) { order.push_back(answer.kind == Kind::signed_on ? place : -place); });
  io.restart();
  io.poll();
  EXPECT_EQ(order, (std::vector<int>{-4}));
  settle();
  EXPECT_EQ(order, (std::vector<int>{-4, 1, 2, 3}));
  EXPECT_EQ(hasher.checks(), 3u);
}

TEST_F(AdminSignOn, AWaitingPlaceIsFreeAgainOnceItsSignOnIsAnswered) {
  options.hashing = 1;
  options.waiting = 1;
  std::optional<SignedOn> first;
  std::optional<SignedOn> second;
  start("ada", password, "192.0.2.1", first);
  start("ada", password, "192.0.2.2", second);
  settle();
  ASSERT_TRUE(second);
  EXPECT_EQ(second->kind, Kind::signed_on);
  std::optional<SignedOn> third;
  std::optional<SignedOn> fourth;
  start("ada", password, "192.0.2.3", third);
  start("ada", password, "192.0.2.4", fourth);
  settle();
  ASSERT_TRUE(fourth);
  EXPECT_EQ(fourth->kind, Kind::signed_on);
}

// The one test on threads: the hashing executor is run by one thread more than `hashing`, and every hash
// waits at a gate. Were a third hash started, the spare thread would be standing at the gate with it and the
// marker posted behind would never run.
TEST_F(AdminSignOn, NoMoreThanHashingPasswordsAreHashedAtOnce) {
  options.hashing = 2;
  options.waiting = 16;
  test::Gate gate;
  hasher.entering = [&gate] { gate.enter_and_wait(); };
  std::atomic<int> signed_on{0};
  for (int place = 1; place <= 5; ++place)
    sign_on().sign_on("ada", secret_of(password), from("192.0.2." + std::to_string(place)), io.get_executor(), [&signed_on](SignedOn answer) {
      if (answer.kind == Kind::signed_on) ++signed_on;
    });

  bool two_entered = false;
  bool spare_ran = false;
  size_t at_once = 0;
  {
    std::promise<void> spare;
    auto work = boost::asio::make_work_guard(workers);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < options.hashing + 1; ++i) threads.emplace_back([this] { workers.run(); });
    two_entered = gate.wait_for_entries(2, 10s);
    boost::asio::post(workers, [&spare] { spare.set_value(); });
    spare_ran = spare.get_future().wait_for(10s) == std::future_status::ready;
    at_once = gate.entered();
    gate.open();
    work.reset();
    for (auto& thread : threads) thread.join();
  }
  EXPECT_TRUE(two_entered);
  EXPECT_TRUE(spare_ran);
  EXPECT_EQ(at_once, 2u);
  settle();
  EXPECT_EQ(signed_on.load(), 5);
  EXPECT_EQ(hasher.checks(), 5u);
}

// --- The log ---------------------------------------------------------------------

TEST_F(AdminSignOn, NoLogLineHoldsAPassword) {
  const std::string mistyped = "correct horse battery stapel";
  attempt("ada", mistyped, from("192.0.2.1"));
  attempt("nobody", mistyped, from("192.0.2.2"));
  attempt("ada", mistyped, from("192.0.2.1"));
  // Past ada's back-off, which is kept by name whatever the address, so that the right pair signs on.
  time.advance(std::chrono::hours(1));
  attempt("ada", password, from("203.0.113.5", true));
  ASSERT_EQ(log->count(status::LogLevel::info, "signed on"), 1u) << log->text();
  const auto said = log->text();
  EXPECT_EQ(said.find(password), npos);
  EXPECT_EQ(said.find(mistyped), npos);
  EXPECT_EQ(said.find("battery"), npos);
}

TEST_F(AdminSignOn, NoLogLineHoldsASessionToken) {
  const auto token = on().token;
  EXPECT_TRUE(resolves(token));
  EXPECT_TRUE(sign_on().sign_out(token));
  ASSERT_EQ(token.size(), 47u);
  const auto said = log->text();
  EXPECT_EQ(said.find(token), npos);
  EXPECT_EQ(said.find(token.substr(4)), npos);
}

TEST_F(AdminSignOn, AFailureIsLoggedWithTheAddressAndAConfiguredUsername) {
  attempt("ada", "not the password", from("192.0.2.1"));
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on failed from 192.0.2.1 for ada"), 1u) << log->text();
}

TEST_F(AdminSignOn, AUsernameThatIsNotConfiguredIsNeverLogged) {
  // What a person types into the wrong box: a password, as likely as not.
  const std::string typed = "hunter2-in-the-wrong-box";
  attempt(typed, password, from("192.0.2.1"));
  attempt(typed, password, from("192.0.2.1"));
  attempt(typed, password, from("203.0.113.5", true));
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on failed from 192.0.2.1"), 1u) << log->text();
  EXPECT_EQ(log->text().find(typed), npos);
  EXPECT_EQ(log->text().find("hunter2"), npos);
}

TEST_F(AdminSignOn, ASuccessIsLoggedWithTheSubjectAndTheAddress) {
  on("ada", "192.0.2.1");
  EXPECT_EQ(log->count(status::LogLevel::info, "signed on: user-1 from 192.0.2.1"), 1u) << log->text();
}

// --- A listener without TLS ------------------------------------------------------

TEST_F(AdminSignOn, ASignOnOverAListenerWithoutTlsIsWarnedOfEachTimeAndStillSignsOn) {
  EXPECT_EQ(attempt("ada", password, from("203.0.113.5", true)).kind, Kind::signed_on);
  EXPECT_EQ(attempt("ada", password, from("203.0.113.5", true)).kind, Kind::signed_on);
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on from 203.0.113.5 came over a listener without TLS"), 2u) << log->text();
}

TEST_F(AdminSignOn, AFailedSignOnOverAListenerWithoutTlsIsWarnedOfToo) {
  EXPECT_EQ(attempt("ada", "not the password", from("203.0.113.5", true)).kind, Kind::unauthorized);
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on from 203.0.113.5 came over a listener without TLS"), 1u) << log->text();
}

TEST_F(AdminSignOn, APlainSignOnFromLoopbackIsNotWarnedOf) {
  EXPECT_EQ(attempt("ada", password, from("127.0.0.1", true, true)).kind, Kind::signed_on);
  EXPECT_EQ(log->count(status::LogLevel::warn, "without TLS"), 0u) << log->text();
}

TEST_F(AdminSignOn, ASignOnOverTlsIsNotWarnedOf) {
  EXPECT_EQ(attempt("ada", password, from("203.0.113.5")).kind, Kind::signed_on);
  EXPECT_EQ(log->count(status::LogLevel::warn, "without TLS"), 0u) << log->text();
}

TEST_F(AdminSignOn, WithRefusePlainAPlainSignOnIsRefusedUnhashedWithAWarn) {
  options.refuse_plain = true;
  EXPECT_EQ(attempt("ada", password, from("203.0.113.5", true)).kind, Kind::refused_plain);
  EXPECT_EQ(hasher.checks(), 0u);
  EXPECT_EQ(sign_on().session_count(), 0u);
  EXPECT_EQ(log->count(status::LogLevel::warn, "a sign-on from 203.0.113.5 over a listener without TLS was refused"), 1u) << log->text();
}

TEST_F(AdminSignOn, RefusePlainStillTakesLoopback) {
  options.refuse_plain = true;
  EXPECT_EQ(attempt("ada", password, from("127.0.0.1", true, true)).kind, Kind::signed_on);
}

TEST_F(AdminSignOn, RefusePlainStillTakesTls) {
  options.refuse_plain = true;
  EXPECT_EQ(attempt("ada", password, from("203.0.113.5")).kind, Kind::signed_on);
}

// --- The verifier ----------------------------------------------------------------

TEST_F(AdminSignOn, ACredentialWithoutThePrefixIsUnresolvedBeforeAnyDigestIsTaken) {
  const auto token = on().token;
  const auto before = digests.calls();
  EXPECT_EQ(verdict("a-configured-token").kind, Verdict::Kind::unresolved);
  EXPECT_EQ(verdict("").kind, Verdict::Kind::unresolved);
  EXPECT_EQ(verdict("DSS_" + token.substr(4)).kind, Verdict::Kind::unresolved);
  EXPECT_EQ(digests.calls(), before);
  // A credential with it is digested: the count is a true one.
  EXPECT_TRUE(resolves(token));
  EXPECT_EQ(digests.calls(), before + 1);
}

TEST_F(AdminSignOn, SigningOutACredentialWithoutThePrefixTakesNoDigest) {
  on();
  const auto before = digests.calls();
  EXPECT_FALSE(sign_on().sign_out("a-configured-token"));
  EXPECT_EQ(digests.calls(), before);
  EXPECT_EQ(sign_on().session_count(), 1u);
}

TEST_F(AdminSignOn, ATokenThisNodeDoesNotHoldIsUnresolved) {
  sign_on();
  const auto before = digests.calls();
  const auto answer = verdict("dss_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
  EXPECT_EQ(answer.kind, Verdict::Kind::unresolved);
  EXPECT_TRUE(answer.why.empty());
  EXPECT_EQ(digests.calls(), before + 1);
}

TEST_F(AdminSignOn, AnotherNodesSessionIsUnresolvedHere) {
  const auto token = on().token;
  const auto other = build(digests);
  EXPECT_EQ(verdict(*other, token).kind, Verdict::Kind::unresolved);
  EXPECT_TRUE(resolves(token));
}

// --- Construction ----------------------------------------------------------------

TEST_F(AdminSignOn, TheUsersAreReadOnceAtConstruction) {
  sign_on();
  EXPECT_EQ(store.reads, 1);
}

TEST_F(AdminSignOn, TheUnknownUsersFormIsMadeOnceAtUnknownCost) {
  options.unknown_cost = crypto::PasswordCost{4096, 3, 1};
  options.cost_floor = crypto::PasswordCost{8, 1, 1};
  sign_on();
  EXPECT_EQ(hasher.hashes(), 1u);
  EXPECT_EQ(hasher.made, (crypto::PasswordCost{4096, 3, 1}));
  fail("nobody-1", "192.0.2.1");
  fail("nobody-2", "192.0.2.2");
  EXPECT_EQ(hasher.hashes(), 1u);
}

TEST_F(AdminSignOn, AHashThatIsNotSha3256IsRefused) {
  const crypto::openssl::EvpHash sha2{crypto::algorithm::sha256};
  EXPECT_THROW(build(sha2), std::invalid_argument);
}

TEST_F(AdminSignOn, APasswordHashThatIsNotArgon2idIsRefused) {
  hasher.named = crypto::algorithm::sha3_256;
  EXPECT_THROW(build(digests), std::invalid_argument);
}

TEST_F(AdminSignOn, OptionsThatSignNobodyOnAreRefused) {
  const std::vector<std::function<void(SignOnOptions&)>> wrong = {
      [](SignOnOptions& o) { o.hashing = 0; },   [](SignOnOptions& o) { o.sessions = 0; }, [](SignOnOptions& o) { o.sessions_per_user = 0; },
      [](SignOnOptions& o) { o.lifetime = 0s; }, [](SignOnOptions& o) { o.path = ""; },    [](SignOnOptions& o) { o.path = "session"; },
  };
  const auto good = options;
  for (size_t i = 0; i < wrong.size(); ++i) {
    options = good;
    wrong[i](options);
    EXPECT_THROW(build(digests), std::invalid_argument) << "option " << i;
  }
}

TEST_F(AdminSignOn, AStoreThatCannotBeReadAtConstructionThrows) {
  store.broken = true;
  EXPECT_THROW(build(digests), std::runtime_error);
  EXPECT_EQ(store.reads, 1);
}

TEST_F(AdminSignOn, AUserGivenTwiceAtConstructionIsRefused) {
  store.held.push_back(store.held[0]);
  EXPECT_THROW(build(digests), std::invalid_argument);
}

// --- FirstOf ---------------------------------------------------------------------

// Answers what it was set to, as a verifier must: posted to the executor.
struct Scripted final : Verifier {
  Verdict answer;
  int asked = 0;
  std::string last;
  void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) override {
    ++asked;
    last = credential;
    boost::asio::post(executor, [done = std::move(done), verdict = answer]() mutable { done(std::move(verdict)); });
  }
};

Verdict resolved_as(const std::string& subject) {
  Verdict verdict;
  verdict.kind = Verdict::Kind::resolved;
  verdict.principal.subject = subject;
  return verdict;
}

Verdict failed_with(const std::string& why) {
  Verdict verdict;
  verdict.kind = Verdict::Kind::failed;
  verdict.why = why;
  return verdict;
}

FirstOf::Entry entry(Verifier& verifier, std::string prefix = {}) { return FirstOf::Entry{verifier, std::move(prefix)}; }

struct Chain : ::testing::Test {
  boost::asio::io_context io;
  // `sessions` owns the prefix; the two others are asked in turn for anything else.
  Scripted sessions;
  Scripted tokens;
  Scripted issuer;
  FirstOf first{{entry(sessions, "dss_"), entry(tokens), entry(issuer)}};

  Verdict verdict(const std::string& credential) {
    std::optional<Verdict> got;
    first.verify(credential, io.get_executor(), [&got](Verdict answer) { got = std::move(answer); });
    io.restart();
    io.run();
    if (!got) throw std::logic_error("no verdict");
    return *got;
  }
};

using AdminFirstOf = Chain;

TEST_F(AdminFirstOf, ACredentialWithAnOwnedPrefixGoesToItsVerifierAlone) {
  sessions.answer = resolved_as("a-session");
  tokens.answer = resolved_as("a-token");
  issuer.answer = resolved_as("a-person");
  const auto answer = verdict("dss_abc");
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "a-session");
  EXPECT_EQ(sessions.asked, 1);
  EXPECT_EQ(sessions.last, "dss_abc");
  EXPECT_EQ(tokens.asked, 0);
  EXPECT_EQ(issuer.asked, 0);
}

TEST_F(AdminFirstOf, AnOwnedPrefixThatDoesNotResolveAsksNobodyElse) {
  tokens.answer = resolved_as("a-token");
  issuer.answer = resolved_as("a-person");
  EXPECT_EQ(verdict("dss_abc").kind, Verdict::Kind::unresolved);
  EXPECT_EQ(sessions.asked, 1);
  EXPECT_EQ(tokens.asked, 0);
  EXPECT_EQ(issuer.asked, 0);
}

TEST_F(AdminFirstOf, AnOwnedPrefixThatFailsAnswersFailedWithItsWhy) {
  sessions.answer = failed_with("the sessions could not be read");
  tokens.answer = resolved_as("a-token");
  const auto answer = verdict("dss_abc");
  EXPECT_EQ(answer.kind, Verdict::Kind::failed);
  EXPECT_EQ(answer.why, "the sessions could not be read");
  EXPECT_EQ(tokens.asked, 0);
}

TEST_F(AdminFirstOf, ACredentialWithoutAnOwnedPrefixIsNotGivenToThePrefixsOwner) {
  sessions.answer = resolved_as("a-session");
  tokens.answer = resolved_as("a-token");
  const auto answer = verdict("tok-abc");
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "a-token");
  EXPECT_EQ(sessions.asked, 0);
  EXPECT_EQ(tokens.last, "tok-abc");
}

TEST_F(AdminFirstOf, TheFirstThatResolvesAnswersAndTheOnesAfterItAreNotAsked) {
  tokens.answer = resolved_as("a-token");
  issuer.answer = resolved_as("a-person");
  const auto answer = verdict("tok-abc");
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "a-token");
  EXPECT_EQ(tokens.asked, 1);
  EXPECT_EQ(issuer.asked, 0);
}

TEST_F(AdminFirstOf, OneThatDoesNotResolveHandsOnToTheNext) {
  issuer.answer = resolved_as("a-person");
  const auto answer = verdict("eyJ.a.jwt");
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "a-person");
  EXPECT_EQ(tokens.asked, 1);
  EXPECT_EQ(issuer.asked, 1);
  EXPECT_EQ(issuer.last, "eyJ.a.jwt");
}

TEST_F(AdminFirstOf, WhenNoneResolvesAndOneFailedTheAnswerIsFailedWithItsWhy) {
  tokens.answer = failed_with("the configuration could not be read");
  const auto answer = verdict("tok-abc");
  EXPECT_EQ(answer.kind, Verdict::Kind::failed);
  EXPECT_EQ(answer.why, "the configuration could not be read");
  EXPECT_EQ(issuer.asked, 1);
}

TEST_F(AdminFirstOf, AFailureDoesNotStopALaterVerifierResolving) {
  tokens.answer = failed_with("the configuration could not be read");
  issuer.answer = resolved_as("a-person");
  const auto answer = verdict("eyJ.a.jwt");
  ASSERT_EQ(answer.kind, Verdict::Kind::resolved);
  EXPECT_EQ(answer.principal.subject, "a-person");
}

TEST_F(AdminFirstOf, OfTwoFailuresTheFirstIsTheOneAnswered) {
  tokens.answer = failed_with("the configuration could not be read");
  issuer.answer = failed_with("the issuer is unreachable");
  const auto answer = verdict("tok-abc");
  EXPECT_EQ(answer.kind, Verdict::Kind::failed);
  EXPECT_EQ(answer.why, "the configuration could not be read");
}

TEST_F(AdminFirstOf, WhenNoneResolvesOrFailsTheAnswerIsUnresolved) {
  const auto answer = verdict("tok-abc");
  EXPECT_EQ(answer.kind, Verdict::Kind::unresolved);
  EXPECT_TRUE(answer.why.empty());
  EXPECT_EQ(sessions.asked, 0);
  EXPECT_EQ(tokens.asked, 1);
  EXPECT_EQ(issuer.asked, 1);
}

TEST_F(AdminFirstOf, TheVerdictIsPostedNeverCalledInline) {
  tokens.answer = resolved_as("a-token");
  std::optional<Verdict> got;
  first.verify("tok-abc", io.get_executor(), [&got](Verdict answer) { got = std::move(answer); });
  EXPECT_FALSE(got);
  io.restart();
  io.run();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Verdict::Kind::resolved);
}

TEST_F(AdminFirstOf, AnUnresolvedVerdictIsPostedNeverCalledInline) {
  std::optional<Verdict> got;
  first.verify("tok-abc", io.get_executor(), [&got](Verdict answer) { got = std::move(answer); });
  EXPECT_FALSE(got);
  io.restart();
  io.run();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->kind, Verdict::Kind::unresolved);
  EXPECT_EQ(issuer.asked, 1);
}

TEST_F(AdminSignOn, BehindFirstOfASessionTokenIsResolvedByTheSignOnAndNobodyElseIsAsked) {
  Scripted tokens;
  tokens.answer = resolved_as("a-token");
  FirstOf first({entry(sign_on(), std::string(session_prefix)), entry(tokens)});
  const auto token = on().token;
  const auto session = verdict(first, token);
  ASSERT_EQ(session.kind, Verdict::Kind::resolved);
  EXPECT_EQ(session.principal.subject, "user-1");
  EXPECT_EQ(tokens.asked, 0);
  const auto other = verdict(first, "tok-abc");
  ASSERT_EQ(other.kind, Verdict::Kind::resolved);
  EXPECT_EQ(other.principal.subject, "a-token");
}

// --- users_from ------------------------------------------------------------------

// A stored form as a configuration holds it; no test here reads it as one.
const std::string form = "$argon2id$v=19$m=19456,t=2,p=1$c2FsdHNhbHRzYWx0c2FsdA$dGhpcy1pcy1ub3QtYS1yZWFsLWhhc2gtYXQtYWxsISE";

TEST(AdminUsers, EveryFieldOfAnEntryIsRead) {
  const auto users = users_from(YAML::Load("- {username: ada, subject: user-1, name: Ada Lovelace, argon2id: \"" + form +
                                           "\", scopes: [lir:admin, lir:read]}\n"
                                           "- {username: bob, argon2id: \"" +
                                           form + "\", scopes: [lir:read]}\n"));
  ASSERT_EQ(users.size(), 2u);
  EXPECT_EQ(users[0].username, "ada");
  EXPECT_EQ(users[0].subject, "user-1");
  EXPECT_EQ(users[0].name, std::optional<std::string>("Ada Lovelace"));
  EXPECT_EQ(users[0].stored, form);
  EXPECT_EQ(users[0].scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
  EXPECT_EQ(users[1].username, "bob");
}

TEST(AdminUsers, ASubjectLeftOutIsTheUsernameAndANameLeftOutIsNone) {
  const auto users = users_from(YAML::Load("- {username: bob, argon2id: \"" + form + "\", scopes: [lir:read]}"));
  ASSERT_EQ(users.size(), 1u);
  EXPECT_EQ(users[0].subject, "bob");
  EXPECT_FALSE(users[0].name);
}

TEST(AdminUsers, NoNodeANullAndAnEmptyListAreNoUsers) {
  EXPECT_TRUE(users_from(YAML::Node()).empty());
  EXPECT_TRUE(users_from(YAML::Load("admin: {}")["users"]).empty());
  EXPECT_TRUE(users_from(YAML::Load("users: ~")["users"]).empty());
  EXPECT_TRUE(users_from(YAML::Load("[]")).empty());
}

TEST(AdminUsers, AStoredFormIsNotReadThere) {
  const auto users = users_from(YAML::Load("- {username: bob, argon2id: not-a-form, scopes: [lir:read]}"));
  ASSERT_EQ(users.size(), 1u);
  EXPECT_EQ(users[0].stored, "not-a-form");
}

TEST(AdminUsers, WhatIsNotAUserIsRefusedNamingItsEntryAndNeverItsForm) {
  const std::string quoted = "\"" + form + "\"";
  const std::vector<std::string> refused = {
      "just-text",
      "{username: ada}",
      "[just-text]",
      "[[a, b]]",
      "[{argon2id: " + quoted + ", scopes: [a]}]",
      "[{username: ada, scopes: [a]}]",
      "[{username: ada, argon2id: " + quoted + "}]",
      "[{username: ada, argon2id: " + quoted + ", scopes: a}]",
      "[{username: ada, argon2id: " + quoted + ", scopes: [[a]]}]",
      "[{username: ada, argon2id: " + quoted + ", scopes: [a], password: hunter2}]",
      "[{username: [a], argon2id: " + quoted + ", scopes: [a]}]",
      "[{username: ada, argon2id: [" + quoted + "], scopes: [a]}]",
      "[{username: ada, subject: '', argon2id: " + quoted + ", scopes: [a]}]",
      "[{username: ada, name: [a], argon2id: " + quoted + ", scopes: [a]}]",
      "[{username: '', argon2id: " + quoted + ", scopes: [a]}]",
      "[{username: ada, argon2id: " + quoted + ", scopes: [a], [a, b]: c}]",
      "[{username: " + std::string(257, 'a') + ", argon2id: " + quoted + ", scopes: [a]}]",
  };
  for (const auto& text : refused) {
    try {
      users_from(YAML::Load(text));
      ADD_FAILURE() << "taken: " << text;
    } catch (const std::invalid_argument& error) {
      const std::string said = error.what();
      EXPECT_NE(said.find("admin.users"), npos) << said;
      EXPECT_EQ(said.find(form), npos) << said;
      EXPECT_EQ(said.find("hunter2"), npos) << said;
    }
  }
}

TEST(AdminUsers, AnEntryRefusedIsNamedByItsPlace) {
  try {
    users_from(YAML::Load("[{username: ada, argon2id: x, scopes: [a]}, {username: bob, scopes: [a]}]"));
    ADD_FAILURE() << "taken";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("admin.users[1]"), npos) << error.what();
  }
}

TEST(AdminUsers, AUsernameGivenTwiceIsRefusedNamingTheLaterEntry) {
  try {
    users_from(YAML::Load("[{username: ada, argon2id: x, scopes: [a]}, {username: ada, argon2id: y, scopes: [b]}]"));
    ADD_FAILURE() << "taken";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("admin.users[1]"), npos) << error.what();
  }
}

TEST(AdminUsers, AUsernameOfExactly256BytesIsTaken) {
  const auto users = users_from(YAML::Load("[{username: " + std::string(256, 'a') + ", argon2id: x, scopes: [a]}]"));
  ASSERT_EQ(users.size(), 1u);
  EXPECT_EQ(users[0].username.size(), 256u);
}

// --- make_user -------------------------------------------------------------------

// Real Argon2id, at the smallest cost it takes: the stored form is what these are about.
struct Making : ::testing::Test {
  crypto::openssl::SystemEntropy entropy;
  crypto::openssl::Argon2id argon2id{entropy};
  const crypto::PasswordCost smallest{8, 1, 1};
};

using AdminMakeUser = Making;

TEST_F(AdminMakeUser, TheLineIsReadBackByUsersFromAndItsFormVerifiesThePassword) {
  const auto line = make_user(argon2id, secret_of(password), smallest, "ada", std::optional<std::string>("user-1"), std::optional<std::string>("Ada Lovelace"),
                              {"lir:admin", "lir:read"});
  const auto users = users_from(YAML::Load(line));
  ASSERT_EQ(users.size(), 1u) << line;
  EXPECT_EQ(users[0].username, "ada");
  EXPECT_EQ(users[0].subject, "user-1");
  EXPECT_EQ(users[0].name, std::optional<std::string>("Ada Lovelace"));
  EXPECT_EQ(users[0].scopes, (std::vector<std::string>{"lir:admin", "lir:read"}));
  EXPECT_EQ(users[0].stored.rfind("$argon2id$v=19$m=8,t=1,p=1$", 0), 0u) << users[0].stored;
  EXPECT_EQ(argon2id.verify(secret_of(password), users[0].stored).verdict, crypto::PasswordVerdict::matches);
  EXPECT_EQ(argon2id.verify(secret_of("not the password"), users[0].stored).verdict, crypto::PasswordVerdict::differs);
}

TEST_F(AdminMakeUser, ASubjectAndANameNotGivenAreLeftOutOfTheLine) {
  const auto line = make_user(argon2id, secret_of(password), smallest, "ada", std::nullopt, std::nullopt, {"lir:read"});
  EXPECT_EQ(line.find("subject"), npos) << line;
  EXPECT_EQ(line.find(" name:"), npos) << line;
  const auto users = users_from(YAML::Load(line));
  ASSERT_EQ(users.size(), 1u) << line;
  EXPECT_EQ(users[0].subject, "ada");
  EXPECT_FALSE(users[0].name);
}

TEST_F(AdminMakeUser, TheLineIsOneListEntryAndHoldsNoPassword) {
  const auto line = make_user(argon2id, secret_of(password), smallest, "ada", std::nullopt, std::nullopt, {"lir:read"});
  EXPECT_EQ(line.rfind("- {username: ada, argon2id: \"$argon2id$", 0), 0u) << line;
  EXPECT_EQ(line.find('\n'), npos);
  EXPECT_EQ(line.find(password), npos);
}

TEST_F(AdminMakeUser, AUsernameThatNeedsQuotingIsReadBackAsItWasGiven) {
  const std::string awkward = "ada: the \"first\" #1";
  const auto line = make_user(argon2id, secret_of(password), smallest, awkward, std::nullopt, std::nullopt, {"lir:read"});
  const auto users = users_from(YAML::Load(line));
  ASSERT_EQ(users.size(), 1u) << line;
  EXPECT_EQ(users[0].username, awkward);
}

TEST_F(AdminMakeUser, TwoLinesForOnePasswordHoldTwoForms) {
  const auto first = make_user(argon2id, secret_of(password), smallest, "ada", std::nullopt, std::nullopt, {"lir:read"});
  const auto second = make_user(argon2id, secret_of(password), smallest, "ada", std::nullopt, std::nullopt, {"lir:read"});
  ASSERT_FALSE(first.empty());
  EXPECT_NE(first, second);
}

TEST_F(AdminMakeUser, AUsernameThatIsEmptyOrPast256BytesIsRefused) {
  EXPECT_THROW(make_user(argon2id, secret_of(password), smallest, "", std::nullopt, std::nullopt, {"lir:read"}), std::invalid_argument);
  EXPECT_THROW(make_user(argon2id, secret_of(password), smallest, std::string(257, 'a'), std::nullopt, std::nullopt, {"lir:read"}), std::invalid_argument);
}

TEST_F(AdminMakeUser, AnEmptySubjectIsRefused) {
  EXPECT_THROW(make_user(argon2id, secret_of(password), smallest, "ada", std::optional<std::string>(""), std::nullopt, {"lir:read"}), std::invalid_argument);
}

TEST_F(AdminMakeUser, APasswordHashThatIsNotArgon2idIsRefused) {
  test::FormHash other;
  other.named = crypto::algorithm::sha3_256;
  EXPECT_THROW(make_user(other, secret_of(password), smallest, "ada", std::nullopt, std::nullopt, {"lir:read"}), std::invalid_argument);
}

TEST_F(AdminMakeUser, TheFormIsMadeAtTheCostGiven) {
  test::FormHash counting;
  const auto line = make_user(counting, secret_of(password), crypto::PasswordCost{4096, 3, 2}, "ada", std::nullopt, std::nullopt, {"lir:read"});
  EXPECT_EQ(counting.hashes(), 1u);
  EXPECT_EQ(counting.made, (crypto::PasswordCost{4096, 3, 2}));
  EXPECT_NE(line.find("m=4096,t=3,p=2"), npos) << line;
}

}  // namespace
}  // namespace dannan::admin
