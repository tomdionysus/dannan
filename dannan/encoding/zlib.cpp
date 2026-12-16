//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/encoding/zlib.h"

#include <zlib.h>

#include <algorithm>
#include <climits>
#include <stdexcept>
#include <string>

namespace dannan::encoding {
namespace {

// zlib's own spelling of each framing: 15 the zlib header, negative none, 16 added gzip's.
int window_bits(Framing framing) {
  switch (framing) {
    case Framing::zlib:
      return 15;
    case Framing::raw:
      return -15;
    case Framing::gzip:
      return 15 + 16;
  }
  return 15;
}

// zlib counts in uInt: a span past that is fed in turns.
uInt clamp(size_t size) { return static_cast<uInt>(std::min<size_t>(size, UINT_MAX)); }

// zlib's own message names the fault, never the data.
std::runtime_error fault(const char* what, const z_stream& stream) {
  return std::runtime_error(std::string(what) + (stream.msg ? std::string(": ") + stream.msg : std::string()));
}

}  // namespace

std::string zlib_library_version() { return ::zlibVersion(); }

struct Inflater::State {
  z_stream stream{};
  Limits limits;
  bool finished = false;
  explicit State(Limits l, Framing framing) : limits(l) {
    if (inflateInit2(&stream, window_bits(framing)) != Z_OK) throw std::runtime_error("zlib could not start an inflate stream");
  }
  ~State() { inflateEnd(&stream); }
  State(const State&) = delete;
  State& operator=(const State&) = delete;
};

Inflater::Inflater(Limits limits, Framing framing) : _state(std::make_unique<State>(limits, framing)) {}
Inflater::~Inflater() = default;
Inflater::Inflater(Inflater&&) noexcept = default;
Inflater& Inflater::operator=(Inflater&&) noexcept = default;

Inflater::Step Inflater::inflate(std::span<const uint8_t> input, std::span<uint8_t> output) {
  auto& state = *_state;
  if (state.finished) throw std::runtime_error("inflate after the end of the stream");
  auto& z = state.stream;
  // One byte past the bound is room enough to see the bound broken.
  // Saturating: with no bound (the largest value) the +1 would wrap to no room at all.
  const uint64_t left = state.limits.max_output >= z.total_out ? state.limits.max_output - z.total_out : 0;
  const uint64_t allowed = left == std::numeric_limits<uint64_t>::max() ? left : left + 1;
  z.next_in = const_cast<Bytef*>(input.data());
  z.avail_in = clamp(input.size());
  z.next_out = output.data();
  z.avail_out = clamp(static_cast<size_t>(std::min<uint64_t>(output.size(), allowed)));
  const auto in_before = z.avail_in;
  const auto out_before = z.avail_out;
  const auto result = ::inflate(&z, Z_NO_FLUSH);
  Step step{in_before - z.avail_in, out_before - z.avail_out, false};
  switch (result) {
    case Z_STREAM_END:
      state.finished = true;
      step.finished = true;
      break;
    case Z_OK:
    case Z_BUF_ERROR:  // no progress possible with what was given: more input, or more room
      break;
    case Z_NEED_DICT:
      throw std::runtime_error("the stream asks for a preset dictionary");
    case Z_DATA_ERROR:
      throw fault("a corrupt deflate stream", z);
    case Z_MEM_ERROR:
      throw std::runtime_error("zlib is out of memory");
    default:
      throw fault("zlib failed to inflate", z);
  }
  if (z.total_out > state.limits.max_output)
    throw std::runtime_error("the stream inflates past its bound of " + std::to_string(state.limits.max_output) + " bytes");
  return step;
}

bool Inflater::finished() const noexcept { return _state->finished; }
uint64_t Inflater::total_in() const noexcept { return _state->stream.total_in; }
uint64_t Inflater::total_out() const noexcept { return _state->stream.total_out; }

void Inflater::reset() {
  if (inflateReset(&_state->stream) != Z_OK) throw std::runtime_error("zlib could not reset an inflate stream");
  _state->finished = false;
}

void Inflater::reset(Limits limits) {
  reset();
  _state->limits = limits;
}

struct Deflater::State {
  z_stream stream{};
  bool finished = false;
  State(int level, Framing framing) {
    if (level < 0 || level > 9) throw std::invalid_argument("a deflate level is 0 to 9");
    if (deflateInit2(&stream, level, Z_DEFLATED, window_bits(framing), 8, Z_DEFAULT_STRATEGY) != Z_OK)
      throw std::runtime_error("zlib could not start a deflate stream");
  }
  ~State() { deflateEnd(&stream); }
  State(const State&) = delete;
  State& operator=(const State&) = delete;
};

Deflater::Deflater(int level, Framing framing) : _state(std::make_unique<State>(level, framing)) {}
Deflater::~Deflater() = default;
Deflater::Deflater(Deflater&&) noexcept = default;
Deflater& Deflater::operator=(Deflater&&) noexcept = default;

Deflater::Step Deflater::deflate(std::span<const uint8_t> input, std::span<uint8_t> output, bool finish) {
  auto& state = *_state;
  if (state.finished) throw std::runtime_error("deflate after the end of the stream");
  auto& z = state.stream;
  z.next_in = const_cast<Bytef*>(input.data());
  z.avail_in = clamp(input.size());
  z.next_out = output.data();
  z.avail_out = clamp(output.size());
  const auto in_before = z.avail_in;
  const auto out_before = z.avail_out;
  // Only the last of a span past uInt's reach may finish the stream.
  const bool all_given = input.size() <= UINT_MAX;
  const auto result = ::deflate(&z, finish && all_given ? Z_FINISH : Z_NO_FLUSH);
  Step step{in_before - z.avail_in, out_before - z.avail_out, false};
  if (result == Z_STREAM_END) {
    state.finished = true;
    step.finished = true;
  } else if (result != Z_OK && result != Z_BUF_ERROR) {
    throw fault("zlib failed to deflate", z);
  }
  return step;
}

void Deflater::reset() {
  if (deflateReset(&_state->stream) != Z_OK) throw std::runtime_error("zlib could not reset a deflate stream");
  _state->finished = false;
}

Inflated inflate(std::span<const uint8_t> input, uint64_t max_output, Framing framing) {
  Inflater inflater(Inflater::Limits{max_output}, framing);
  Inflated out;
  constexpr size_t chunk = 64 * 1024;
  while (!inflater.finished()) {
    const auto at = out.bytes.size();
    out.bytes.resize(at + chunk);
    const auto step = inflater.inflate(input.subspan(out.consumed), std::span(out.bytes).subspan(at));
    out.bytes.resize(at + step.produced);
    out.consumed += step.consumed;
    if (!step.finished && step.consumed == 0 && step.produced == 0) throw std::runtime_error("the input ends before the stream does");
  }
  return out;
}

std::vector<uint8_t> deflate(std::span<const uint8_t> input, int level, Framing framing) {
  Deflater deflater(level, framing);
  std::vector<uint8_t> out;
  size_t consumed = 0;
  constexpr size_t chunk = 64 * 1024;
  for (;;) {
    const auto at = out.size();
    out.resize(at + std::max<size_t>(chunk, input.size() / 2));
    const auto step = deflater.deflate(input.subspan(consumed), std::span(out).subspan(at), true);
    out.resize(at + step.produced);
    consumed += step.consumed;
    if (step.finished) return out;
  }
}

}  // namespace dannan::encoding
