//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// SHA-1 and HMAC-SHA-1 (TODO/2026-11-20-stack-plan.md, item 12) against the published vectors:
// FIPS 180's for SHA-1, RFC 2202's for HMAC-SHA-1, and RFC 6238's first TOTP value, which is
// what Lugh computes with it.

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/identity/crypto.h"

namespace dannan::identity {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

TEST(Sha1, MatchesFips180) {
  EXPECT_EQ(hex(sha1(bytes(""))), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EXPECT_EQ(hex(sha1(bytes("abc"))), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_EQ(hex(sha1(bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))), "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}

// A caller's bytes at any address (Ilmarinen's report, 2026-11-29: a commit at an odd offset in a
// pack): whole blocks read from a span starting at every offset 0 to 7 give the same digest, and
// nothing reads a uint32_t from an address not aligned for it (UBSan, in the ASan step, refuses
// such a read).
TEST(Sha1Hasher, TakesBytesAtAnyAlignment) {
  std::vector<uint8_t> backing(8 + 1000);
  for (size_t i = 0; i < backing.size(); ++i) backing[i] = static_cast<uint8_t>(i * 31 + 7);
  std::optional<std::string> first;
  for (size_t offset = 0; offset < 8; ++offset) {
    std::vector<uint8_t> shifted(backing.size());
    std::copy(backing.begin() + 8, backing.end(), shifted.begin() + static_cast<std::ptrdiff_t>(offset));
    Sha1Hasher hasher;
    hasher.update(std::span(shifted).subspan(offset, 1000));
    const auto digest = hex(hasher.finish());
    if (!first) first = digest;
    EXPECT_EQ(digest, *first) << offset;
  }
  EXPECT_EQ(*first, hex(sha1(std::span(backing).subspan(8))));
}

// Incremental (Ilmarinen's git objects and packs): the same digest however the input is split,
// FIPS 180's million-a vector among them, and a hasher used once.
TEST(Sha1Hasher, MatchesTheOneShotHoweverSplit) {
  const auto text = bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
  for (size_t split = 0; split <= text.size(); ++split) {
    Sha1Hasher hasher;
    hasher.update(std::span(text).first(split));
    hasher.update(std::span(text).subspan(split));
    EXPECT_EQ(hex(hasher.finish()), "84983e441c3bd26ebaae4aa1f95129e5e54670f1") << split;
  }
  Sha1Hasher million;
  const std::vector<uint8_t> chunk(1000, 'a');
  for (int i = 0; i < 1000; ++i) million.update(chunk);
  EXPECT_EQ(hex(million.finish()), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
  Sha1Hasher empty;
  EXPECT_EQ(hex(empty.finish()), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EXPECT_THROW(empty.finish(), std::runtime_error);
  EXPECT_THROW(empty.update(text), std::runtime_error);
}

TEST(Sha1Hasher, MovesAndSaysWhetherItDetects) {
  Sha1Hasher first;
  first.update(bytes("ab"));
  Sha1Hasher moved(std::move(first));
  moved.update(bytes("c"));
  EXPECT_EQ(hex(moved.finish()), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_TRUE(Sha1Hasher::collision_detection());
}

std::vector<uint8_t> data_file(const char* name) {
  std::ifstream in(std::string(DANNAN_TEST_FIXTURES) + "/sha1dc/" + name, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The SHAttered pair's first 320 bytes: two different inputs with one plain SHA-1
// (f92d74e3874587aaf443d1db961d4e26dde13e9c), which a git server must refuse (Ilmarinen's).
TEST(Sha1Hasher, RefusesTheShatteredCollision) {
  const auto one = data_file("shattered-1-prefix.bin");
  const auto two = data_file("shattered-2-prefix.bin");
  ASSERT_EQ(one.size(), 320u);
  ASSERT_EQ(two.size(), 320u);
  ASSERT_NE(one, two);
  // The collision is real: the one-shot, plain, gives both the same digest.
  EXPECT_EQ(hex(sha1(one)), "f92d74e3874587aaf443d1db961d4e26dde13e9c");
  EXPECT_EQ(hex(sha1(two)), "f92d74e3874587aaf443d1db961d4e26dde13e9c");
  for (const auto* input : {&one, &two}) {
    Sha1Hasher hasher;
    hasher.update(*input);
    EXPECT_THROW(hasher.finish(), Sha1Collision);
  }
  // Fed in pieces, the same.
  Sha1Hasher pieces;
  for (size_t at = 0; at < one.size(); at += 7) pieces.update(std::span(one).subspan(at, std::min<size_t>(7, one.size() - at)));
  EXPECT_THROW(pieces.finish(), Sha1Collision);
  EXPECT_THROW(pieces.finish(), std::runtime_error);
}

TEST(HmacSha1, MatchesRfc2202) {
  EXPECT_EQ(hex(hmac_sha1(std::vector<uint8_t>(20, 0x0b), bytes("Hi There"))), "b617318655057264e28bc0b6fb378c8ef146be00");
  EXPECT_EQ(hex(hmac_sha1(bytes("Jefe"), bytes("what do ya want for nothing?"))), "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
  // A key longer than the block is hashed first (case 6).
  EXPECT_EQ(hex(hmac_sha1(std::vector<uint8_t>(80, 0xaa), bytes("Test Using Larger Than Block-Size Key - Hash Key First"))),
            "aa4ae5e15272d00e95705637ce8a3b55ed402112");
}

TEST(HmacSha1, GivesRfc6238sFirstTotp) {
  // The SHA-1 seed, at T = 59 s with a 30 s step: counter 1, eight digits 94287082.
  const auto key = bytes("12345678901234567890");
  const std::vector<uint8_t> counter{0, 0, 0, 0, 0, 0, 0, 1};
  const auto mac = hmac_sha1(key, counter);
  const auto offset = mac[19] & 0x0f;
  const uint32_t code = ((mac[offset] & 0x7fu) << 24) | (mac[offset + 1] << 16) | (mac[offset + 2] << 8) | mac[offset + 3];
  EXPECT_EQ(code % 100'000'000u, 94287082u);
}

}  // namespace
}  // namespace dannan::identity
