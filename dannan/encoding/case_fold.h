//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Unicode simple case folding, for matching text with case ignored: the admin kit's `q`, and a host's own.
/// The mappings of status C and S in Unicode 17.0.0's CaseFolding.txt (third_party/unicode), made into a
/// table by the build (tools/case_fold_table.cpp). Simple folding maps one code point to one: É and é fold
/// alike, as do Σ, σ and ς, and K (the Kelvin sign) and k; ß stays ß, so "Straße" does not match "STRASSE",
/// which full folding (status F) would allow. No normalisation: a precomposed é and an e with a combining
/// accent are different text.

#include <string>
#include <string_view>

#include "dannan/export.h"

namespace dannan::encoding {

/// `code` folded; a code point with no simple folding, and anything not a code point, is itself.
DANNAN_API char32_t fold_case(char32_t code) noexcept;

/// `utf8` with every code point folded, encoded as UTF-8 again. A byte that does not begin a well-formed
/// UTF-8 sequence (an overlong form, a surrogate, past U+10FFFF, cut short) passes through as itself, so
/// folding never fails and ASCII folds whatever surrounds it.
DANNAN_API std::string fold_case(std::string_view utf8);

}  // namespace dannan::encoding
