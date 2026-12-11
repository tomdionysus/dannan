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
#include "dannan/export.h"

namespace dannan::agree {

/// A ballot as 40 bytes whose byte order is the ballot's order: the counter (8 bytes,
/// big-endian), then the node, then the epoch. A register's version is version_of(changed_at),
/// so two versions compare as bytes, without decoding (Mimir 2d).
DANNAN_API Bytes version_of(const Ballot& ballot);

/// The ballot a version names, or nothing for anything not exactly 40 bytes.
DANNAN_API std::optional<Ballot> ballot_of(std::span<const uint8_t> version);

/// An operation's id, unique across the cluster and every restart: the issuing node's id (16
/// bytes), its durability epoch (16), and a counter (8, big-endian). Issued by
/// Agreement::operation_id(). Ordered as bytes.
struct DANNAN_API OperationId {
  /// The id's bytes.
  std::array<uint8_t, 40> bytes{};
  /// Ordered as bytes.
  auto operator<=>(const OperationId&) const = default;
};

/// How much an AppliedWindow keeps. At namespace scope so it can be a default argument inside the
/// class (GCC refuses a nested one with member defaults there).
struct DANNAN_API AppliedWindowBounds {
  /// Ids kept at most.
  size_t count = 1024;
  /// How long after its issue an id is kept, and so the latest a retry can be answered.
  std::chrono::milliseconds horizon{120000};
  /// How far past the proposing node's wall clock an issue time may be: the hybrid clock's max_ahead.
  std::chrono::milliseconds ahead{5000};
};

/// What AppliedWindow::note did (0.15.0).
enum class Noted : uint8_t {
  /// The id is in the window, noted now or before.
  noted,
  /// Refused: full of ids inside the horizon. The operation was not applied; a later try may be.
  full,
  /// Refused: an id the window does not hold, issued within a span of times it has dropped. It may
  /// have been applied and dropped itself: tell its caller unknown, never failed.
  too_old,
  /// Refused: issued further past the proposing node's wall clock than Bounds::ahead. Not applied.
  ahead,
};

/// A value's record of the operations already applied to it, each with its reply, so a change
/// retried after an unknown outcome answers its first reply rather than applying twice. Not a
/// delivery guarantee: an operation never retried is never recorded.
///
/// Kept inside the value by the hosted system, as encode() makes it. Bounded by count and by a
/// horizon. Full of ids still inside the horizon, it refuses a new one rather than evict one: an
/// evicted id could be applied twice. For the same reason it remembers the spans of issue times it has
/// dropped and refuses an id it does not hold issued within one, so clocks however far apart, or a
/// retry however late, never apply an operation twice (0.15.0). Spans, not one bar: a far-ahead id
/// that is dropped leaves the times below it open. It remembers eight spans; a ninth joins the two
/// lowest, and ids issued between them are then refused as too_old though none was dropped there. So the
/// worst that clocks far apart can do is hold operations off a value for a while, told unknown.
///
/// Two things are the caller's. A retry carries its first try's issue time. And both times are wall
/// clocks' (contract::WallClock), the issue time where the operation began and `now` at the proposing
/// node, each read while that node's HlcClock::out_of_bounds() is false: a node out of bounds issues no
/// operation and proposes none. Not a hybrid stamp, which stays ahead once its node's clock has been,
/// long after that clock is right. An issue time too far past `now` is refused, so a wrong clock
/// cannot hold other nodes' operations off a value. Neither time decides whether an operation is
/// applied twice: while the value stands, it never is.
///
/// The window goes with its value. A name that was forgotten, or cleared and written anew, has an empty
/// one, so a retry that arrives after that is taken as new. A hosted system that forgets names keeps
/// the window in a value it does not forget, or waits out every retry first.
///
/// Not thread-safe; it lives inside one change function's run.
///
/// @code
/// auto window = agree::AppliedWindow::decode(stored_window);
/// if (const auto first = window.find(op)) return unchanged_with(*first);
/// switch (window.note(op, reply, issued_unix_ms, wall.unix_ms())) {
///   case agree::Noted::noted: break;
///   case agree::Noted::full: return refused("too many operations in flight");
///   case agree::Noted::too_old: return unknown("too late to say whether it was applied");
///   case agree::Noted::ahead: return refused("issued by a clock too far ahead");
/// }
/// return changed_with(new_value, window.encode(), reply);
/// @endcode
class DANNAN_API AppliedWindow {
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
  /// horizon before `now_unix_ms` are dropped first. An id already noted keeps its first reply. Anything but
  /// Noted::noted notes nothing, and the value must then not be changed.
  /// @param now_unix_ms the proposing node's wall clock.
  [[nodiscard]] Noted note(const OperationId& id, Bytes reply, uint64_t issued_unix_ms, uint64_t now_unix_ms);
  /// The ids held.
  size_t size() const noexcept;

  /// @cond PRIVATE
 private:
  struct Entry {
    OperationId id;
    uint64_t issued_unix_ms = 0;
    Bytes reply;
  };
  // Issue times, both ends included: every id dropped was issued within one.
  struct Span {
    uint64_t from = 0;
    uint64_t to = 0;
  };
  bool dropped_at(uint64_t issued_unix_ms) const noexcept;
  void remember_dropped(uint64_t issued_unix_ms);
  // Settles what a window written before 0.15.0 refuses.
  void settle_first_format(uint64_t now);
  uint64_t horizon() const noexcept;

  Bounds _bounds;
  // In the order noted.
  std::vector<Entry> _entries;
  // Ascending, more than a horizon apart, and few: see remember_dropped().
  std::vector<Span> _dropped;
  // A window written before 0.15.0 (format 1), until its first note: the newest issue time it had
  // noted, which nothing had checked.
  std::optional<uint64_t> _first_format_newest;
  /// @endcond
};

}  // namespace dannan::agree
