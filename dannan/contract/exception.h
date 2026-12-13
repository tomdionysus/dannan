//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>

#include "dannan/export.h"

namespace dannan::contract {

/// The exception being handled, for a log line: its type, demangled where the runtime can, then
/// ": " and what() when it is a std::exception ("std::runtime_error: boom", "int"). Called only
/// inside a catch block. Never throws: "unknown" when even that cannot be said.
DANNAN_API std::string describe_current_exception() noexcept;

}  // namespace dannan::contract
