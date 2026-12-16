//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// zlib over Debian's zlib1g (Ilmarinen's git objects and packs): streams split exactly where they
// end, bounds that refuse an inflation bomb, the caller's buffer only, and errors that name the
// fault, never the data.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "dannan/encoding/zlib.h"

namespace dannan::encoding {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

std::vector<uint8_t> varied(size_t size) {
  std::vector<uint8_t> out(size);
  uint32_t x = 2463534242u;
  for (auto& byte : out) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    byte = static_cast<uint8_t>(x % 7 == 0 ? x : 'a' + x % 4);
  }
  return out;
}

// zlib.compress(b"hello") as every zlib makes it: the RFC 1950 framing read as published.
TEST(Zlib, InflatesAKnownStream) {
  const std::vector<uint8_t> stream{0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x06, 0x2c, 0x02, 0x15};
  const auto out = inflate(stream, 100);
  EXPECT_EQ(out.bytes, bytes("hello"));
  EXPECT_EQ(out.consumed, stream.size());
}

TEST(Zlib, SaysItsVersion) {
  const auto version = zlib_library_version();
  EXPECT_TRUE(version.starts_with("1.")) << version;
  EXPECT_EQ(version, zlib_library_version());
}

// gzip (RFC 1952), git's Content-Encoding for large upload-pack bodies: its magic, its trailer
// checked, and never mistaken for the zlib framing.
TEST(Zlib, GzipFramingIsGzips) {
  const auto input = varied(5000);
  const auto packed = deflate(input, 6, Framing::gzip);
  ASSERT_GE(packed.size(), 18u);
  EXPECT_EQ(packed[0], 0x1f);
  EXPECT_EQ(packed[1], 0x8b);
  EXPECT_EQ(inflate(packed, 5000, Framing::gzip).bytes, input);
  EXPECT_THROW(inflate(packed, 5000, Framing::zlib), std::runtime_error);
  EXPECT_THROW(inflate(deflate(input), 5000, Framing::gzip), std::runtime_error);
  // A corrupt CRC-32 in the trailer is refused.
  auto bad = packed;
  bad[bad.size() - 5] ^= 0xff;
  EXPECT_THROW(inflate(bad, 5000, Framing::gzip), std::runtime_error);
}

TEST(Zlib, RoundTripsEverySizeLevelAndFraming) {
  for (const auto framing : {Framing::zlib, Framing::raw, Framing::gzip})
    for (const int level : {0, 1, 6, 9})
      for (const size_t size : {size_t{0}, size_t{1}, size_t{100}, size_t{70000}, size_t{300000}}) {
        const auto input = varied(size);
        const auto packed = deflate(input, level, framing);
        const auto out = inflate(packed, size, framing);
        EXPECT_EQ(out.bytes, input) << size << " " << level;
        EXPECT_EQ(out.consumed, packed.size());
      }
}

// A git pack: streams one after another with nothing between. Each ends exactly where it does,
// input past the end is not an error, and the next is read from there.
TEST(Zlib, ConcatenatedStreamsSplitExactly) {
  const auto a = deflate(varied(5000));
  const auto b = deflate(bytes("the second object"));
  std::vector<uint8_t> pack = a;
  pack.insert(pack.end(), b.begin(), b.end());
  pack.insert(pack.end(), {'X', 'Y', 'Z'});
  Inflater inflater(Inflater::Limits{5000});
  std::vector<uint8_t> buffer(100000);
  const auto first = inflater.inflate(pack, buffer);
  ASSERT_TRUE(first.finished);
  EXPECT_EQ(first.consumed, a.size());
  EXPECT_EQ(first.produced, 5000u);
  EXPECT_EQ(inflater.total_in(), a.size());
  EXPECT_THROW(inflater.inflate(std::span(pack).subspan(first.consumed), buffer), std::runtime_error);
  inflater.reset(Inflater::Limits{17});
  const auto second = inflater.inflate(std::span(pack).subspan(first.consumed), buffer);
  ASSERT_TRUE(second.finished);
  EXPECT_EQ(second.consumed, b.size());
  EXPECT_EQ(std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(second.produced)), bytes("the second object"));
  EXPECT_EQ(pack.size() - first.consumed - second.consumed, 3u);
}

// A byte in and a byte out at a time: the caller's buffer only, never more than its size.
TEST(Zlib, StreamsInTheSmallestPieces) {
  const auto input = varied(3000);
  const auto packed = deflate(input, 9);
  Inflater inflater(Inflater::Limits{3000});
  std::vector<uint8_t> out;
  size_t at = 0;
  uint8_t one = 0;
  while (!inflater.finished()) {
    const auto step = inflater.inflate(std::span(packed).subspan(at, std::min<size_t>(1, packed.size() - at)), std::span(&one, 1));
    ASSERT_LE(step.produced, 1u);
    if (step.produced) out.push_back(one);
    at += step.consumed;
    ASSERT_TRUE(step.consumed || step.produced || step.finished);
  }
  EXPECT_EQ(out, input);
  EXPECT_EQ(at, packed.size());
  // Deflated in pieces too, it inflates the same.
  Deflater deflater(6);
  std::vector<uint8_t> streamed;
  std::vector<uint8_t> room(7);
  size_t given = 0;
  for (;;) {
    const bool last = given == input.size();
    const auto step = deflater.deflate(std::span(input).subspan(given, std::min<size_t>(13, input.size() - given)), room, last);
    given += step.consumed;
    streamed.insert(streamed.end(), room.begin(), room.begin() + static_cast<std::ptrdiff_t>(step.produced));
    if (step.finished) break;
  }
  EXPECT_EQ(inflate(streamed, 3000).bytes, input);
  EXPECT_THROW(deflater.deflate({}, room, true), std::runtime_error);
  deflater.reset();
  EXPECT_NO_THROW(deflater.deflate(input, room, false));
}

// Ten megabytes of zeros deflate to a few kilobytes: past its bound the stream is refused.
TEST(Zlib, AnInflationBombIsRefusedAtItsBound) {
  const auto bomb = deflate(std::vector<uint8_t>(10u << 20, 0), 9);
  ASSERT_LT(bomb.size(), 64u * 1024);
  try {
    (void)inflate(bomb, 1u << 20);
    FAIL() << "inflated past its bound";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("bound"), std::string::npos) << error.what();
  }
  // Exactly at its bound, it is not.
  EXPECT_EQ(inflate(bomb, 10u << 20).bytes.size(), 10u << 20);
  // An inflater's bound is the caller's: none by default (the audit), so past 64 MiB it goes on.
  EXPECT_EQ(Inflater::Limits{}.max_output, std::numeric_limits<uint64_t>::max());
  const auto large = deflate(std::vector<uint8_t>(80u << 20, 0), 9);
  Inflater inflater;
  std::vector<uint8_t> buffer(1u << 20);
  uint64_t produced = 0;
  // Bounded, so a call that makes no progress fails here rather than hangs: with no bound, room
  // for output was once computed as zero (the bound plus one, wrapped).
  size_t calls = 0;
  for (size_t at = 0; !inflater.finished() && calls < 10000; ++calls) {
    const auto step = inflater.inflate(std::span(large).subspan(at), buffer);
    at += step.consumed;
    produced += step.produced;
  }
  EXPECT_TRUE(inflater.finished());
  EXPECT_EQ(produced, 80ull << 20);
}

// Faults name themselves, never the data.
TEST(Zlib, FaultsAreRefusedNamingTheFault) {
  auto packed = deflate(bytes("a secret the error must not carry, a secret the error must not carry"));
  packed[5] ^= 0xff;
  packed[6] ^= 0xff;
  try {
    (void)inflate(packed, 1000);
    FAIL() << "a corrupt stream inflated";
  } catch (const std::runtime_error& error) {
    EXPECT_EQ(std::string(error.what()).find("secret"), std::string::npos) << error.what();
  }
  // A header asking for a preset dictionary (FDICT): refused, saying so.
  const std::vector<uint8_t> dictionary{0x78, 0xbb, 0x00, 0x00, 0x00, 0x01, 0x03, 0x00};
  try {
    (void)inflate(dictionary, 1000);
    FAIL() << "a stream asking for a dictionary inflated";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("dictionary"), std::string::npos) << error.what();
  }
  // Cut short: the input ends before the stream.
  const auto whole = deflate(varied(1000));
  EXPECT_THROW(inflate(std::span(whole).first(whole.size() - 3), 1000), std::runtime_error);
  EXPECT_THROW(inflate({}, 1000), std::runtime_error);
}

TEST(Zlib, ALevelOutsideZeroToNineIsRefused) {
  EXPECT_THROW(Deflater(-1), std::invalid_argument);
  EXPECT_THROW(Deflater(10), std::invalid_argument);
  EXPECT_THROW(deflate(bytes("x"), 10), std::invalid_argument);
}

// Moved, an inflater carries its stream on.
TEST(Zlib, AnInflaterMoves) {
  const auto packed = deflate(varied(2000));
  Inflater first(Inflater::Limits{2000});
  std::vector<uint8_t> buffer(4000);
  const auto part = first.inflate(std::span(packed).first(packed.size() / 2), buffer);
  Inflater moved(std::move(first));
  const auto rest = moved.inflate(std::span(packed).subspan(part.consumed), std::span(buffer).subspan(part.produced));
  EXPECT_TRUE(rest.finished);
  EXPECT_EQ(moved.total_out(), 2000u);
  EXPECT_EQ(std::vector<uint8_t>(buffer.begin(), buffer.begin() + 2000), varied(2000));
}

}  // namespace
}  // namespace dannan::encoding
