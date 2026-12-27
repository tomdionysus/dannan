//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Dannan's own operator's acts as the operator's route carries them: their names, what each is asked
/// with and how each is answered. Each decode throws net::DecodeError for bytes that are not one.

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "dannan/cluster/cluster.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// The names, as the node lists them and the operator's tool takes them.
namespace acts {
inline constexpr const char* found_here = "found-here";
inline constexpr const char* found_again = "found-again";
inline constexpr const char* join = "join";
inline constexpr const char* declare_gone = "declare-gone";
inline constexpr const char* start_without_lost = "start-without-lost";
inline constexpr const char* declare_store_lost = "declare-store-lost";
inline constexpr const char* end_hold = "end-hold";
inline constexpr const char* make_new = "make-new";
inline constexpr const char* keep_objects_for = "keep-objects-for";
inline constexpr const char* stand_as_restored = "stand-as-restored";
}  // namespace acts

/// What an act is asked with. `found_here`, `make_new` and `stand_as_restored` are asked with nothing, and
/// `found_again` with a FoundAgain.
struct JoinTerms {
  std::string address;
  bool leave_first = false;
  bool operator==(const JoinTerms&) const = default;
};
struct GoneTerms {
  NodeId member;
  bool operator==(const GoneTerms&) const = default;
};
/// `start_without_lost`, whose directory is empty, and `declare_store_lost`.
struct StoreTerms {
  System system;
  std::string directory;
  bool operator==(const StoreTerms&) const = default;
};
struct HoldTerms {
  uint64_t hold_version = 0;
  std::optional<NodeId> member;
  bool operator==(const HoldTerms&) const = default;
};
struct KeepTerms {
  std::chrono::seconds time{0};
  bool operator==(const KeepTerms&) const = default;
};

DANNAN_API Bytes encode_terms(const FoundAgain& terms);
DANNAN_API Bytes encode_terms(const JoinTerms& terms);
DANNAN_API Bytes encode_terms(const GoneTerms& terms);
DANNAN_API Bytes encode_terms(const StoreTerms& terms);
DANNAN_API Bytes encode_terms(const HoldTerms& terms);
DANNAN_API Bytes encode_terms(const KeepTerms& terms);
DANNAN_API FoundAgain decode_found_again(std::span<const uint8_t> bytes);
DANNAN_API JoinTerms decode_join_terms(std::span<const uint8_t> bytes);
DANNAN_API GoneTerms decode_gone_terms(std::span<const uint8_t> bytes);
DANNAN_API StoreTerms decode_store_terms(std::span<const uint8_t> bytes);
DANNAN_API HoldTerms decode_hold_terms(std::span<const uint8_t> bytes);
DANNAN_API KeepTerms decode_keep_terms(std::span<const uint8_t> bytes);

DANNAN_API Bytes encode_found(const Found& found);
DANNAN_API Found decode_found(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_acted(const Acted& acted);
DANNAN_API Acted decode_acted(std::span<const uint8_t> bytes);

}  // namespace dannan::cluster
