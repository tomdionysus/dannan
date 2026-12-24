//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/served_spaces.h"

namespace dannan::identity {

bool ServedSpaces::names(std::string_view) const { return false; }

ServedSpaces ServedSpaces::with(std::string) const { return *this; }

ServedSpaces ServedSpaces::adopting(uint64_t) const { return *this; }

std::optional<ServedSpaces> load_served_spaces(const std::filesystem::path&, storage::FileSystem&) { return std::nullopt; }

void store_served_spaces(const std::filesystem::path&, const ServedSpaces&, storage::FileSystem&) {}

}  // namespace dannan::identity
