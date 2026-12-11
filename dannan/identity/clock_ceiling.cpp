//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/clock_ceiling.h"

#include <charconv>
#include <stdexcept>
#include <string>

#include "dannan/identity/durable_file.h"

namespace dannan::identity {

std::filesystem::path clock_ceiling_file(const std::filesystem::path& state) { return state / "clock" / "hlc-ceiling"; }

std::optional<uint64_t> read_clock_ceiling(storage::FileSystem& files, const std::filesystem::path& state) {
  const auto file = clock_ceiling_file(state);
  const auto held = storage::read_whole(files, file);
  if (!held && held.error().kind == storage::ErrorClass::absent) return std::nullopt;
  if (!held) throw std::runtime_error("the hybrid clock's ceiling at " + file.string() + " cannot be read: " + storage::describe(held.error()));
  uint64_t value = 0;
  const auto* begin = reinterpret_cast<const char*>(held.value().data());
  const auto* end = begin + held.value().size();
  const auto [after, error] = std::from_chars(begin, end, value);
  if (error != std::errc() || std::string_view(after, end) != "\n")
    throw std::runtime_error("the hybrid clock's ceiling at " + file.string() + " is not a ceiling this node wrote");
  return value;
}

void write_clock_ceiling(storage::FileSystem& files, const std::filesystem::path& state, uint64_t unix_ms) {
  durable_replace_file(clock_ceiling_file(state), std::to_string(unix_ms) + "\n", files);
}

}  // namespace dannan::identity
