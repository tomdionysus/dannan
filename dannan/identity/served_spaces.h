//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The spaces this node's id has served (TODO/2026-12-24-placement.md, part 1, the served-spaces record), kept beside
/// the node id. A store may vote while empty only in a space its node never served: an id with no record has an
/// unknown past and votes empty nowhere. The record is made empty before an id is drawn, and a space is named in it,
/// durably, before the space is first served. Its sequence rises with each space named, so a copy of the state
/// directory restored from earlier shows a lower sequence than the one agreed for the node. A node restored so cannot
/// know what it served since the copy was made: its record says it was restored, for good, and from then a space it does
/// not name is one that may have been served, not a new one.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "dannan/export.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

/// What the record holds. A value: reading and writing it are the functions below.
struct DANNAN_API ServedSpaces {
  /// Raised by one for each space named; never lowered.
  uint64_t sequence = 0;
  std::set<std::string> spaces;
  /// This node was once restored from earlier and took the agreed sequence back. Never cleared: a space not named may
  /// have been served here, so it recovers before it is named.
  bool restored = false;

  bool names(std::string_view space) const;
  /// The record with `space` named and the sequence raised, or the same record when it is named already. Throws
  /// std::invalid_argument for an empty name, or one holding a line end or a NUL.
  ServedSpaces with(std::string space) const;
  /// The record of a restored node taking back the sequence agreed for it, once every space it serves has caught up:
  /// the sequence raised to `agreed` when that is higher, only the names in `recovered` kept, and `restored` set.
  ServedSpaces adopting(uint64_t agreed, const std::set<std::string>& recovered) const;

  friend bool operator==(const ServedSpaces&, const ServedSpaces&) = default;
};

/// `state`/served-spaces, read through `fs`: none when there is no file, and nothing is made. Throws
/// std::runtime_error for a file that is not a record, or one that cannot be read.
DANNAN_API std::optional<ServedSpaces> load_served_spaces(const std::filesystem::path& state, storage::FileSystem& fs);
/// Replaces `state`/served-spaces with `record`, durably (durable_replace_file). Throws std::runtime_error when it
/// cannot, leaving the old record. Waits on the state device.
DANNAN_API void store_served_spaces(const std::filesystem::path& state, const ServedSpaces& record, storage::FileSystem& fs);

}  // namespace dannan::identity
