//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The register layer's pieces a hosted system keeps inside its values: ordered versions,
/// operation ids, and the applied window that makes a retried change apply once.

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "dannan/agree/caspaxos.h"

namespace dannan::agree {

/// A ballot as 40 bytes whose byte order is the ballot's order: the counter (8 bytes,
/// big-endian), then the node, then the epoch. A register's version is version_of(changed_at),
/// so two versions compare as bytes, without decoding (Mimir 2d).
Bytes version_of(const Ballot& ballot);

/// The ballot a version names, or nothing for anything not exactly 40 bytes.
std::optional<Ballot> ballot_of(std::span<const uint8_t> version);

/// An operation's id, unique across the cluster and every restart: the issuing node's id (16
/// bytes), its durability epoch (16), and a counter (8, big-endian). Issued by
/// Agreement::operation_id(). Ordered as bytes.
struct OperationId {
  /// The id's bytes.
  std::array<uint8_t, 40> bytes{};
  /// Ordered as bytes.
  auto operator<=>(const OperationId&) const = default;
};

/// How much an AppliedWindow keeps. At namespace scope so it can be a default argument inside the
/// class (GCC refuses a nested one with member defaults there).
struct AppliedWindowBounds {
  /// Ids kept at most.
  size_t count = 1024;
  /// How long before the newest issue time an id is kept.
  std::chrono::milliseconds horizon{120000};
};

/// A value's record of the operations already applied to it, each with its reply, so a change
/// retried after an unknown outcome answers its first reply rather than applying twice. Not a
/// delivery guarantee: an operation never retried is never recorded.
///
/// Kept inside the value by the hosted system, as encode() makes it. Bounded by count and by a
/// horizon measured against the newest issue time noted (the hybrid clock's), never a wall clock,
/// so every replica bounds a value alike. Full of ids still inside the horizon, it refuses a new
/// one rather than evict one: an evicted id could be applied twice.
///
/// Not thread-safe; it lives inside one change function's run.
///
/// @code
/// auto window = agree::AppliedWindow::decode(stored_window);
/// if (const auto first = window.find(op)) return unchanged_with(*first);
/// if (!window.note(op, reply, issued_unix_ms)) return refused("too many operations in flight");
/// return changed_with(new_value, window.encode(), reply);
/// @endcode
class AppliedWindow {
 public:
  /// How much a window keeps.
  using Bounds = AppliedWindowBounds;

  /// An empty window.
  explicit AppliedWindow(Bounds bounds = {});
  /// The window `bytes` encode, held to `bounds` from now on (not the ones it was written under).
  /// @throws std::runtime_error for bytes encode() did not make.
  static AppliedWindow decode(std::span<const uint8_t> bytes, Bounds bounds = {});
  /// The window as bytes, to keep inside the value.
  Bytes encode() const;

  /// The reply `id` was applied with, or nothing if it was not.
  std::optional<Bytes> find(const OperationId& id) const;
  /// Notes `id` as applied with `reply`, issued at `issued_unix_ms`. Ids issued more than the
  /// horizon before the newest issue time noted are dropped first. An id already noted keeps its
  /// first reply, and is true.
  /// @return false, noting nothing, when the window is full of ids inside the horizon.
  bool note(const OperationId& id, Bytes reply, uint64_t issued_unix_ms);
  /// The ids held.
  size_t size() const noexcept;

  /// @cond PRIVATE
 private:
  struct Entry {
    OperationId id;
    uint64_t issued_unix_ms = 0;
    Bytes reply;
  };
  void expire(uint64_t newest);

  Bounds _bounds;
  // In the order noted.
  std::vector<Entry> _entries;
  uint64_t _newest = 0;
  /// @endcond
};

}  // namespace dannan::agree
