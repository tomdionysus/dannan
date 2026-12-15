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
#include "dannan/identity/node_id.h"

namespace dannan::agree {

/// A ballot as 40 bytes whose byte order is the ballot's order: the counter (8 bytes,
/// big-endian), then the node, then the epoch. A register's version is version_of(changed_at),
/// so two versions compare as bytes, without decoding (Mimir 2d).
DANNAN_API Bytes version_of(const Ballot& ballot);

/// The ballot a version names, or nothing for anything not exactly 40 bytes.
DANNAN_API std::optional<Ballot> ballot_of(std::span<const uint8_t> version);

/// An operation's id, unique across the cluster and every restart: the issuing node's id (16
/// bytes), its durability epoch (16), and a counter (8, big-endian). Issued by
/// Who issues operation ids (0.16.0): one start of one node, its id then its epoch, the first 32 bytes
/// of every id it issues. Ordered as bytes.
struct DANNAN_API OperationIssuer {
  /// The node's id, then its epoch.
  std::array<uint8_t, 32> bytes{};
  /// Ordered as bytes.
  auto operator<=>(const OperationIssuer&) const = default;
};

/// Agreement::operation_id(). Ordered as bytes.
struct DANNAN_API OperationId {
  /// The id's bytes.
  std::array<uint8_t, 40> bytes{};
  /// Ordered as bytes.
  auto operator<=>(const OperationId&) const = default;
  /// The start that issued it (0.16.0).
  OperationIssuer issuer() const noexcept;
  /// Its place in its issuer's sequence, from 1 (0.16.0): the last eight bytes, big-endian.
  uint64_t counter() const noexcept;
};

/// The format an AppliedWindow writes (0.16.0). Every build from 0.16.0 reads both.
enum class WindowEncoding : uint8_t {
  /// 0.15.0's: ids whole, in the order noted. Holds no watermark, so release() is refused under it.
  v2 = 2,
  /// Grouped by issuer, each with its watermark: an id costs its counter. 0.15 nodes refuse it, so a
  /// hosted system turns it on for a window only once no 0.15 node remains.
  v3 = 3,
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
  /// The format encode() writes (0.16.0).
  WindowEncoding encoding = WindowEncoding::v2;
  /// The most ids decode() takes (0.16.0): a peer's value claiming more is refused, naming both. A window
  /// written under larger bounds than `count` still decodes up to this.
  uint32_t decode_count = 1u << 20;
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
  /// Refused (0.16.0): its issuer released it, below the issuer's watermark. Its retry is the caller's
  /// error: it was applied, and taken as new it would be applied twice.
  released,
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
///   case agree::Noted::released: return refused("released by its issuer, so already applied");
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

  /// The issuer says every id of its below `open` is done with on this window's name (0.16.0): its
  /// lowest counter still open there. They go, leaving no span, and a note of one is Noted::released. A
  /// lower watermark than the last changes nothing.
  /// @throws std::logic_error under WindowEncoding::v2, which cannot keep the watermark, and on a window
  ///   written before 0.15.0 not yet noted to.
  void release(const OperationIssuer& issuer, uint64_t open);
  /// Drops the issuer's group (0.16.0): a node gone for good. Its held ids go into the spans, so a late
  /// retry of one is told too_old, never taken as new.
  void retire(const OperationIssuer& issuer);
  /// Retires every group of a node not in `roster` (0.16.0), the nodes that remain.
  void retire_departed(std::span<const identity::NodeId> roster);
  /// The issuers it keeps a group for (0.16.0): at most one empty group per node of the roster last given
  /// to retire_departed(), plus those holding ids.
  size_t issuers() const noexcept;

  /// One id of a batch, for note_all().
  struct Note {
    /// The operation.
    OperationId id;
    /// What it answered, given to its retries.
    Bytes reply;
    /// When it was issued, on its issuing node's wall clock.
    uint64_t issued_unix_ms = 0;
  };
  /// What note_all() did: the first refusal, and the index of the id refused; Noted::noted and the batch's
  /// size when all were noted.
  struct NoteAll {
    /// The first refusal, or Noted::noted.
    Noted noted = Noted::noted;
    /// The refused id's place in the batch, or the batch's size.
    size_t index = 0;
  };
  /// Notes each id in order, each against the window the earlier ones left, all or none (0.16.0): a
  /// refusal leaves the window as it was.
  [[nodiscard]] NoteAll note_all(std::vector<Note> batch, uint64_t now_unix_ms);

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
  struct Group;
  Group* group_of(const OperationIssuer& issuer) noexcept;
  const Group* group_of(const OperationIssuer& issuer) const noexcept;
  // Drops what holds nothing and whose watermark is 0, or an earlier start of a node with a later one.
  void reap();

  Bounds _bounds;
  // In the order noted.
  std::vector<Entry> _entries;
  // Ascending, more than a horizon apart, and few: see remember_dropped().
  std::vector<Span> _dropped;
  // A window written before 0.15.0 (format 1), until its first note: the newest issue time it had
  // noted, which nothing had checked.
  std::optional<uint64_t> _first_format_newest;
  // One per issuer with a watermark or ids, in the order made.
  struct Group {
    OperationIssuer issuer;
    uint64_t watermark = 0;
  };
  std::vector<Group> _groups;
  /// @endcond
};

}  // namespace dannan::agree
