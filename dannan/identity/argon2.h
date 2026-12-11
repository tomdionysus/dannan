//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "dannan/export.h"
#include "dannan/identity/secure_memory.h"

// Argon2id (RFC 9106), for the whole stack: Dannan stretches a typed
// passphrase into a node's custody root with it, Lugh hashes passwords with
// it. One home (the maintainer, 2026-11-03).
namespace dannan::identity {

// What one evaluation costs: memory in KiB, passes over it, and lanes.
// The default is RFC 9106's second recommended option (64 MiB, 3 passes,
// 4 lanes).
struct DANNAN_API Argon2Costs {
  uint32_t memory_kib = 64 * 1024;
  uint32_t iterations = 3;
  uint32_t lanes = 4;

  // The default ceiling on costs read from a file or a record (Argon2Limits): checked before
  // anything is spent, so a crafted record cannot make a node allocate a terabyte. Costs the
  // caller chooses itself are its own, held to well_formed() only (0.13.0, the audit).
  static constexpr uint32_t max_memory_kib = 2u * 1024 * 1024;  // 2 GiB
  static constexpr uint32_t max_iterations = 64;
  static constexpr uint32_t max_lanes = 64;
  // What Argon2id itself needs: at least one lane and one pass, 8 KiB per lane, and RFC 9106's
  // lane limit (2^24 - 1).
  bool well_formed() const noexcept { return lanes && lanes <= 0xFFFFFFu && iterations && memory_kib >= 8u * lanes; }
  // Well formed and within the default ceiling: for costs read from a record.
  bool valid() const noexcept { return well_formed() && lanes <= max_lanes && iterations <= max_iterations && memory_kib <= max_memory_kib; }

  bool operator==(const Argon2Costs&) const = default;
};

// The ceiling on costs read from a record or a file, the caller's to set (0.13.0, the audit):
// a store whose records were made with costs past the default raises it to match.
struct DANNAN_API Argon2Limits {
  uint32_t max_memory_kib = Argon2Costs::max_memory_kib;
  uint32_t max_iterations = Argon2Costs::max_iterations;
  uint32_t max_lanes = Argon2Costs::max_lanes;
  /// No ceiling: for reading a record's costs to report them, never to spend them.
  static constexpr Argon2Limits none() noexcept { return {UINT32_MAX, UINT32_MAX, UINT32_MAX}; }
  // Whether `costs` are well formed and within these limits.
  bool admit(const Argon2Costs& costs) const noexcept {
    return costs.well_formed() && costs.lanes <= max_lanes && costs.iterations <= max_iterations && costs.memory_kib <= max_memory_kib;
  }
};

// The tag, `length` bytes in secure memory. A salt is at least 8 bytes;
// `secret` and `associated` are Argon2's optional K and X. Throws
// std::invalid_argument for a short salt or costs that are not well_formed(),
// std::runtime_error if the computation fails. Waits on the CPU and memory
// it is told to spend, so it runs on a worker.
DANNAN_API Secret argon2id(std::span<const uint8_t> password, std::span<const uint8_t> salt, const Argon2Costs& costs, size_t length = 32,
                           std::span<const uint8_t> secret = {}, std::span<const uint8_t> associated = {});

}  // namespace dannan::identity
