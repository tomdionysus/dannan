//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// zlib (RFC 1950 and 1951), streaming both ways, over Debian's zlib1g: one zlib for every project
/// on Dannan (the maintainer, 2026-11-29). Ilmarinen's git objects and packs are its first users.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "dannan/export.h"

namespace dannan::encoding {

/// The version of the zlib in use, as it names itself: "1.3.1". Two versions may deflate the same bytes differently.
DANNAN_API std::string zlib_library_version();

/// How a stream is framed.
enum class Framing : uint8_t {
  /// RFC 1950: a two-byte header and an Adler-32 trailer around the deflate data (git's).
  zlib,
  /// RFC 1951 alone.
  raw,
  /// RFC 1952: gzip's header and CRC-32 trailer (git's Content-Encoding: gzip request bodies).
  gzip
};

/// The bounds on one inflated stream. At namespace scope so it can be a default argument inside
/// Inflater (GCC refuses a nested one with member defaults there).
struct DANNAN_API InflateLimits {
  /// Output past this is refused, as an inflation bomb would make it. None by default (the audit:
  /// the caller bounds what it inflates; the inflater never grows a buffer of its own).
  uint64_t max_output = std::numeric_limits<uint64_t>::max();
};

/// A streaming inflater: fed input, it writes into the caller's buffer only, never growing one, and
/// says exactly where its stream ended in the input, so concatenated streams with no length between
/// them (a git pack's objects) are each found exactly.
///
/// Errors throw std::runtime_error naming the reason (a corrupt stream, a dictionary asked for, past
/// max_output, input after the end), never the data. Movable, not copyable; one thread at a time,
/// separate instances in parallel. Waits on nothing.
///
/// @code
/// encoding::Inflater inflater(encoding::Inflater::Limits{object_size});
/// while (!inflater.finished()) {
///   const auto step = inflater.inflate(pack.subspan(at), buffer);
///   at += step.consumed;
///   sink(std::span(buffer).first(step.produced));
///   if (!step.finished && step.consumed == 0 && step.produced == 0) need_more_input();
/// }
/// // `at` is the next object's header.
/// @endcode
class DANNAN_API Inflater {
 public:
  /// The bounds on one stream.
  using Limits = InflateLimits;
  /// What one inflate() did.
  struct Step {
    /// Input bytes used by this call. When `finished`, the stream's last byte is the last of them,
    /// and any input after it is left for the caller.
    size_t consumed = 0;
    /// Bytes written into `output`.
    size_t produced = 0;
    /// The stream ended in this call.
    bool finished = false;
  };

  /// An inflater for one stream at a time.
  explicit Inflater(Limits limits = {}, Framing framing = Framing::zlib);
  /// Ends zlib's state.
  ~Inflater();
  /// Movable.
  Inflater(Inflater&&) noexcept;
  /// Movable.
  Inflater& operator=(Inflater&&) noexcept;
  /// Not copyable.
  Inflater(const Inflater&) = delete;
  /// Not copyable.
  Inflater& operator=(const Inflater&) = delete;

  /// Feeds `input` and writes at most output.size() bytes. Input that runs past the stream's end
  /// is not an error: the call ends at the end, `finished`, with `consumed` short of input.size().
  /// @throws std::runtime_error for a corrupt stream, a preset dictionary, output past
  ///   max_output, or a call once finished.
  Step inflate(std::span<const uint8_t> input, std::span<uint8_t> output);
  /// Whether the stream has ended.
  bool finished() const noexcept;
  /// Input used so far; once finished, the whole stream's compressed length.
  uint64_t total_in() const noexcept;
  /// Output written so far.
  uint64_t total_out() const noexcept;
  /// Ready for the next stream, under the same limits; zlib's state is reused.
  void reset();
  /// Ready for the next stream, under `limits` (each of a pack's objects has its own size).
  void reset(Limits limits);

  /// @cond PRIVATE
 private:
  struct State;
  std::unique_ptr<State> _state;
  /// @endcond
};

/// A streaming deflater. Movable, not copyable; one thread at a time. Waits on nothing.
class DANNAN_API Deflater {
 public:
  /// What one deflate() did.
  struct Step {
    /// Input bytes used by this call.
    size_t consumed = 0;
    /// Bytes written into `output`.
    size_t produced = 0;
    /// The stream is complete: everything given has been written, with its trailer.
    bool finished = false;
  };

  /// A deflater at `level`, 0 (stored) to 9 (smallest).
  /// @throws std::invalid_argument for a level outside 0 to 9.
  explicit Deflater(int level = 6, Framing framing = Framing::zlib);
  /// Ends zlib's state.
  ~Deflater();
  /// Movable.
  Deflater(Deflater&&) noexcept;
  /// Movable.
  Deflater& operator=(Deflater&&) noexcept;
  /// Not copyable.
  Deflater(const Deflater&) = delete;
  /// Not copyable.
  Deflater& operator=(const Deflater&) = delete;

  /// Compresses what it can of `input` into `output`. With `finish`, the stream is ended: call
  /// again with more room while not `finished`, giving the input not yet consumed.
  /// @throws std::runtime_error for a call once finished.
  Step deflate(std::span<const uint8_t> input, std::span<uint8_t> output, bool finish);
  /// Ready for the next stream, at the same level.
  void reset();

  /// @cond PRIVATE
 private:
  struct State;
  std::unique_ptr<State> _state;
  /// @endcond
};

/// A whole stream inflated at once, for small objects.
struct DANNAN_API Inflated {
  /// The output.
  std::vector<uint8_t> bytes;
  /// Where the stream ended in the input: any input after it is the caller's.
  size_t consumed = 0;
};

/// Inflates the stream at the start of `input`, at most `max_output` bytes of it.
/// @throws std::runtime_error as Inflater::inflate does, and for input that ends before the stream.
DANNAN_API Inflated inflate(std::span<const uint8_t> input, uint64_t max_output, Framing framing = Framing::zlib);
/// Deflates `input` whole at `level`.
/// @throws std::invalid_argument for a level outside 0 to 9.
DANNAN_API std::vector<uint8_t> deflate(std::span<const uint8_t> input, int level = 6, Framing framing = Framing::zlib);

}  // namespace dannan::encoding
