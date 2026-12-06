//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A relaxation of external security (TODO/2026-12-06-crypto-ports.md, "Relaxations"): accepted by
// default, one WARN line each time it is used, refused when its setting says so.

#include <gtest/gtest.h>

#include <memory>
#include <new>
#include <string>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/relaxation.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/recording_sink.h"

namespace dannan::crypto {
namespace {

using status::LogLevel;

struct Logged {
  std::shared_ptr<test::RecordingSink> sink = std::make_shared<test::RecordingSink>();
  status::ScopedLogger logger{sink, "relax"};
};

TEST(Crypto, ARelaxationAdmitsByDefaultAndWarnsEachUse) {
  Logged log;
  const Relaxation relaxation{"dnssec.nsec3", "SHA-1 in NSEC3"};
  EXPECT_FALSE(relaxation.refuse);
  EXPECT_TRUE(relaxation.admit(log.logger, "192.0.2.1", "an NSEC3 proof"));
  EXPECT_TRUE(relaxation.admit(log.logger, "", "a zone signed"));
  const auto warnings = log.sink->lines(LogLevel::warn);
  ASSERT_EQ(warnings.size(), 2u);
  EXPECT_NE(warnings[0].find("dnssec.nsec3"), std::string::npos);
  EXPECT_NE(warnings[0].find("SHA-1 in NSEC3"), std::string::npos);
  EXPECT_NE(warnings[0].find("an NSEC3 proof"), std::string::npos);
  EXPECT_NE(warnings[0].find("192.0.2.1"), std::string::npos);
  EXPECT_EQ(warnings[1].find("peer"), std::string::npos);
}

TEST(Crypto, ARefusedRelaxationAdmitsNothingAndWarnsNothing) {
  Logged log;
  const Relaxation relaxation{"aws.route53", "an RSA chain", true};
  EXPECT_FALSE(relaxation.admit(log.logger, "route53.amazonaws.com", "an RSA chain"));
  EXPECT_TRUE(log.sink->lines(LogLevel::warn).empty());
  EXPECT_EQ(log.sink->count(LogLevel::info, "aws.route53"), 1u);
}

class RelaxedVerifierTest : public ::testing::Test {
 protected:
  test::SeededEntropy _entropy{7};
  openssl::EvpSigner _signer{algorithm::es256, _entropy};
  openssl::EvpVerifier _classical{algorithm::es256};
  Secret _key = _signer.generate();
  Bytes _public = _signer.public_key(_key);
  Bytes _message = Bytes{'a', 'b', 'c'};
  Bytes _signature = _signer.sign(_key, _message);
  Logged _log;
};

TEST_F(RelaxedVerifierTest, AcceptsAndWarnsWhenAdmitted) {
  test::CountingVerifier counted(_classical);
  const RelaxedVerifier relaxed(counted, Relaxation{"webauthn.es256", "an ECDSA signature"}, _log.logger);
  EXPECT_EQ(relaxed.id(), algorithm::es256);
  EXPECT_TRUE(relaxed.verify(_public, _message, _signature));
  EXPECT_EQ(counted.calls(), 1u);
  EXPECT_EQ(_log.sink->count(LogLevel::warn, "webauthn.es256"), 1u);
}

TEST_F(RelaxedVerifierTest, ASignatureThatFailsUsesNoRelaxation) {
  const RelaxedVerifier relaxed(_classical, Relaxation{"webauthn.es256", "an ECDSA signature"}, _log.logger);
  Bytes wrong = _message;
  wrong[0] ^= 1;
  EXPECT_FALSE(relaxed.verify(_public, wrong, _signature));
  EXPECT_TRUE(_log.sink->lines(LogLevel::warn).empty());
}

TEST_F(RelaxedVerifierTest, RefusedVerifiesNothing) {
  test::CountingVerifier counted(_classical);
  const RelaxedVerifier relaxed(counted, Relaxation{"webauthn.es256", "an ECDSA signature", true}, _log.logger);
  EXPECT_FALSE(relaxed.verify(_public, _message, _signature));
  EXPECT_EQ(counted.calls(), 0u);
  EXPECT_TRUE(_log.sink->lines(LogLevel::warn).empty());
  EXPECT_EQ(_log.sink->count(LogLevel::info, "webauthn.es256"), 1u);
}

class FailingSink final : public status::LogSink {
 public:
  bool enabled(LogLevel) const noexcept override { return true; }
  void write(LogLevel, std::string_view, std::string_view) override { throw std::bad_alloc(); }
};

TEST_F(RelaxedVerifierTest, AUseThatCannotBeLoggedIsNotAdmitted) {
  const RelaxedVerifier relaxed(_classical, Relaxation{"webauthn.es256", "an ECDSA signature"}, status::ScopedLogger(std::make_shared<FailingSink>(), "relax"));
  EXPECT_FALSE(relaxed.verify(_public, _message, _signature));
}

}  // namespace
}  // namespace dannan::crypto
