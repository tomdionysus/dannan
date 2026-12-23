//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Names for what a hosted system adds (message types, memory owners), and the numbers they stand for.
///
/// Dannan keeps no list of them: a number is worked out from its name by the rule below, which the
/// wire spec fixes, so two systems need no agreement but on their own names.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dannan/export.h"

namespace dannan::contract {

/// Numbers below this are Dannan's own; no name may have one.
inline constexpr uint64_t first_named_number = 512;

/// Whether `name` is "system/message": printable ASCII without spaces (bytes 0x21 to 0x7e), with a
/// '/' that has something before it and something after. Case counts, the message's part may hold
/// more slashes, and there is no length limit.
constexpr bool well_formed_name(std::string_view name) noexcept {
  for (const char c : name)
    if (c < 0x21 || c > 0x7e) return false;
  const auto slash = name.find('/');
  return slash != std::string_view::npos && slash > 0 && slash + 1 < name.size();
}

/// @cond PRIVATE
namespace detail {

inline constexpr std::array<uint32_t, 64> sha256_round = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74,
    0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
    0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e,
    0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

constexpr uint32_t rotate_right(uint32_t value, unsigned by) noexcept { return value >> by | value << (32 - by); }

// The first eight bytes, big-endian, of SHA-256 (FIPS 180-4). Written here, and not taken from the
// Suite, because it protects nothing and must be known to the compiler: a type is a case label.
constexpr uint64_t sha256_first_eight(std::string_view text) noexcept {
  std::array<uint32_t, 8> state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const uint64_t bits = static_cast<uint64_t>(text.size()) * 8;
  const size_t blocks = (text.size() + 8) / 64 + 1;  // the text, 0x80, zeros, and its length in bits
  const auto byte_at = [&](size_t at) -> uint32_t {
    if (at < text.size()) return static_cast<uint8_t>(text[at]);
    if (at == text.size()) return 0x80;
    const size_t left = blocks * 64 - at;
    return left <= 8 ? static_cast<uint32_t>(bits >> (8 * (left - 1)) & 0xff) : 0;
  };
  for (size_t block = 0; block < blocks; ++block) {
    std::array<uint32_t, 64> w{};
    for (size_t i = 0; i < 16; ++i) {
      const size_t at = block * 64 + i * 4;
      w[i] = byte_at(at) << 24 | byte_at(at + 1) << 16 | byte_at(at + 2) << 8 | byte_at(at + 3);
    }
    for (size_t i = 16; i < 64; ++i) {
      const uint32_t s0 = rotate_right(w[i - 15], 7) ^ rotate_right(w[i - 15], 18) ^ w[i - 15] >> 3;
      const uint32_t s1 = rotate_right(w[i - 2], 17) ^ rotate_right(w[i - 2], 19) ^ w[i - 2] >> 10;
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (size_t i = 0; i < 64; ++i) {
      const uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
      const uint32_t t1 = h + s1 + ((e & f) ^ (~e & g)) + sha256_round[i] + w[i];
      const uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
      const uint32_t t2 = s0 + ((a & b) ^ (a & c) ^ (b & c));
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    const std::array<uint32_t, 8> added = {a, b, c, d, e, f, g, h};
    for (size_t i = 0; i < 8; ++i) state[i] += added[i];
  }
  return static_cast<uint64_t>(state[0]) << 32 | state[1];
}

}  // namespace detail
/// @endcond

/// The number a name stands for: the first 8 bytes, big-endian, of the SHA-256 of its bytes. A
/// constant expression for a name written in the source.
/// @throws std::invalid_argument for a name that is not well formed; in a constant expression it does
///   not compile.
constexpr uint64_t name_number(std::string_view name) {
  if (!well_formed_name(name))
    throw std::invalid_argument("\"" + std::string(name) + "\" is not a name: it is system/message, in printable ASCII without spaces");
  return detail::sha256_first_eight(name);
}

/// A number as logs and status write it where its name is not known: sixteen hex digits, or decimal
/// for one of Dannan's own.
DANNAN_API std::string number_text(uint64_t number);

/// The names in use for one kind of thing on this node, by number. It is where two names on one
/// number are found, and the second refused. Not thread-safe: its holder guards it.
class DANNAN_API NameTable {
 public:
  /// How a name is numbered.
  using Number = std::function<uint64_t(std::string_view)>;
  /// @param number name_number(), except in a test that needs two names on one number.
  explicit NameTable(Number number = name_number);

  /// Takes a name into use. The same name again is no change.
  /// @return its number.
  /// @throws std::invalid_argument for a name that is not well formed, one whose number another name
  ///   holds (the error gives both), or one whose number is below first_named_number.
  uint64_t add(const std::string& name);
  /// The name in use for `number`, or null.
  const std::string* find(uint64_t number) const noexcept;

 private:
  Number _number;
  std::map<uint64_t, std::string> _names;
};

}  // namespace dannan::contract
