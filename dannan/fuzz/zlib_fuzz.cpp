//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// zlib's inflate over untrusted bytes (a git pack a client pushed, Ilmarinen's): it may throw only
// std::runtime_error, never writes past the caller's buffer, never passes its bound, and inflating
// in pieces gives what the one-shot form gives. The first byte steers the pieces' sizes.

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "dannan/fuzz/fuzz.h"

namespace dannan::fuzz {
namespace {

constexpr uint64_t bound = 1u << 20;

void inflate_both_ways(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const size_t in_piece = 1 + (data[0] & 0x0f);
  const size_t out_piece = 1 + (data[0] >> 4) * 64;
  const auto input = data.subspan(1);
  std::optional<encoding::Inflated> whole;
  try {
    whole = encoding::inflate(input, bound);
  } catch (const std::runtime_error&) {
  }
  encoding::Inflater inflater(encoding::Inflater::Limits{bound});
  std::vector<uint8_t> out;
  std::vector<uint8_t> buffer(out_piece);
  size_t at = 0;
  try {
    while (!inflater.finished()) {
      const auto step = inflater.inflate(input.subspan(at, std::min(in_piece, input.size() - at)), buffer);
      if (step.produced > buffer.size()) throw std::logic_error("inflate wrote past the caller's buffer");
      out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(step.produced));
      at += step.consumed;
      if (out.size() > bound) throw std::logic_error("inflate passed its bound");
      if (!step.finished && step.consumed == 0 && step.produced == 0) break;
    }
  } catch (const std::runtime_error&) {
    return;
  }
  if (inflater.finished() && whole && (whole->bytes != out || whole->consumed != at))
    throw std::logic_error("inflating in pieces differs from the one-shot form");
}

const Registration zlib_inflate("zlib_inflate", inflate_both_ways, [] {
  const std::vector<uint8_t> text{'a', 'b', 'c', 'a', 'b', 'c', 'a', 'b', 'c'};
  std::vector<std::vector<uint8_t>> out;
  for (const uint8_t steer : std::initializer_list<uint8_t>{0x00, 0x3f, 0xf1}) {
    std::vector<uint8_t> seed{steer};
    const auto packed = encoding::deflate(text);
    seed.insert(seed.end(), packed.begin(), packed.end());
    out.push_back(std::move(seed));
  }
  return out;
});

}  // namespace
}  // namespace dannan::fuzz
