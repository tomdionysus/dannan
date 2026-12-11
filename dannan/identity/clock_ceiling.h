//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

#include "dannan/storage/file_system.h"

// Where a node keeps its hybrid clock's ceiling (contract::HlcCeiling): with key custody, the sealed
// counter `clock_ceiling_label`; without, a durable file, as safe across a crash and not sealed.
// The node writes and reads it, and `dannan-custody ceiling` reads it.
namespace dannan::identity {

inline constexpr std::string_view clock_ceiling_label = "dannan/hlc";

// `<state>/clock/hlc-ceiling`: Unix milliseconds in decimal, and a line end.
std::filesystem::path clock_ceiling_file(const std::filesystem::path& state);
// What that file holds; nothing where there is none. Throws std::runtime_error, naming the file, for
// one that is there and cannot be read or is not a ceiling.
std::optional<uint64_t> read_clock_ceiling(storage::FileSystem& files, const std::filesystem::path& state);
// Replaces it durably. Throws std::filesystem::filesystem_error.
void write_clock_ceiling(storage::FileSystem& files, const std::filesystem::path& state, uint64_t unix_ms);

}  // namespace dannan::identity
