//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What each record of the list's chain says, and the list read from them (the design's 4.1).
///
/// A record is chosen before anyone judges what it says, so reading is total: a change that does not
/// fit the list before it (a member retired twice, a hold ended that is not there) has no effect, and
/// every node that reads the chain finds the same.

#include <array>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dannan/cluster/cluster.h"
#include "dannan/cluster/list.h"
#include "dannan/cluster/step.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// Record 1. Its hash is the founding's id, so it carries bytes drawn at random: no two are alike.
struct FoundedChange {
  std::array<uint8_t, 32> random{};
  uint64_t generation = 1;
  /// One of the first list, in its order.
  struct First {
    NodeId node;
    uint64_t incarnation = 0;
    std::vector<SystemFields> systems;
    /// The mark of its disk (Member::mark).
    NodeId mark{};
    bool operator==(const First&) const = default;
  };
  std::vector<First> members;
  std::optional<Ancestor> made_over;
  std::vector<Ancestor> ancestors;
  std::vector<FormerMember> former;
  Settings settings;
  bool operator==(const FoundedChange&) const = default;
};

/// A node comes into the list, last in its order. No effect for a member, nor under an incarnation
/// that is not above every one the node was retired with.
struct JoinedChange {
  NodeId node;
  uint64_t incarnation = 0;
  std::vector<SystemFields> systems;
  /// The founding it was last of, when it joins as a former member.
  std::optional<FoundingId> former_of;
  /// The mark of its disk (Member::mark).
  NodeId mark{};
  bool operator==(const JoinedChange&) const = default;
};

/// What a member runs of one system, in place of what the list said. The incarnation counts only for
/// a system new to that member: afterwards an `incarnation` record alone changes it.
struct SystemChange {
  NodeId node;
  SystemFields fields;
  bool operator==(const SystemChange&) const = default;
};

/// A higher incarnation of a member, or of one system on it.
struct IncarnationChange {
  NodeId node;
  /// Empty: the node itself.
  System system;
  uint64_t incarnation = 0;
  std::string cause;
  /// The mark of the node's disk (Member::mark). Counts only where `system` is empty.
  NodeId mark{};
  bool operator==(const IncarnationChange&) const = default;
};

struct SilentChange {
  NodeId node;
  /// The cluster time since which it has not been heard.
  contract::HlcStamp since;
  bool operator==(const SilentChange&) const = default;
};

struct ReturnedChange {
  NodeId node;
  bool operator==(const ReturnedChange&) const = default;
};

struct LeavingChange {
  NodeId node;
  bool operator==(const LeavingChange&) const = default;
};

struct RetiredChange {
  NodeId node;
  RetiredFor cause = RetiredFor::silent;
  bool operator==(const RetiredChange&) const = default;
};

/// A hold; it is named from then on by the version of its record.
struct HoldChange {
  std::optional<NodeId> member;
  System system;
  std::vector<std::string> spaces;
  std::string reason;
  bool delay = false;
  bool operator==(const HoldChange&) const = default;
};

struct HoldEndedChange {
  uint64_t hold = 0;
  /// A standing hold: the one member it ends for, until that member joins again.
  std::optional<NodeId> member;
  bool operator==(const HoldEndedChange&) const = default;
};

/// A former member is gone for good: missing no longer, and released from every standing hold.
struct GoneChange {
  NodeId node;
  bool operator==(const GoneChange&) const = default;
};

struct SpaceSettingsChange {
  System system;
  std::vector<SpaceSettings> entries;
  bool operator==(const SpaceSettingsChange&) const = default;
};

/// The settings of the list, each by its field in Settings.
enum class SettingName : uint8_t {
  dead_after = 1,
  heartbeat,
  fence,
  guard,
  rate_fast_ppm,
  rate_slow_ppm,
  notice,
  automatic_retire,
  keep_objects_for,
  placement_function,
};

/// One setting. A value its field cannot hold, or a time below nought, has no effect.
struct SettingChange {
  SettingName name = SettingName::dead_after;
  int64_t value = 0;
  bool operator==(const SettingChange&) const = default;
};

/// Gives the setting its new value. @return whether that changed it.
DANNAN_API bool put_setting(Settings& settings, const SettingChange& change);
/// The fence's figures for the `dead_after` already there: the fence time a third of it, the guard twice
/// the fence time, clocks within five per cent, and a heartbeat longer than a quarter of the fence time
/// made that quarter, so that a question lost does not cost the lease.
DANNAN_API void set_fence_defaults(Settings& settings);
/// The setting that keeps a founding with these from having a fence, by its name in Settings: there is a
/// fence time, it holds (Settings::fence_holds), and four heartbeats fit in it. Empty where all is well.
DANNAN_API std::string_view unfit_for_fence(const Settings& settings);

/// What a record says, in the order of RecordKind.
using ListChange = std::variant<FoundedChange, JoinedChange, SystemChange, IncarnationChange, SilentChange, ReturnedChange, LeavingChange, RetiredChange,
                                HoldChange, HoldEndedChange, GoneChange, SpaceSettingsChange, SettingChange>;

/// The kind of record that carries this change.
DANNAN_API RecordKind kind_of(const ListChange& change) noexcept;

/// A change and the cluster time it was proposed at: what follows the link in a record.
struct StampedChange {
  contract::HlcStamp stamp;
  ListChange change;
  bool operator==(const StampedChange&) const = default;
};
/// @throws std::invalid_argument for a change that would not read back as it is (a text over 65536
/// bytes, a value of no known meaning): once chosen, such a record would stop the list on every node.
DANNAN_API Bytes encode_change(const StampedChange& change);
/// @throws net::DecodeError for anything that is not exactly one change of a kind this node knows.
DANNAN_API StampedChange decode_change(std::span<const uint8_t> bytes);

/// The list, read from the chain a record at a time. A plain value: a copy goes on by itself.
/// Thread safety: none of its own.
class DANNAN_API ListReader {
 public:
  /// Reads the next record; the caller gives them in order, as a Chain holds them.
  /// @return the record as a subscription delivers it, where `placement_reads` says whether it moved
  /// the placement version, which a record of no effect does not. None when this node cannot read
  /// it, or could not read one before it: the list then stands at the last version read, and
  /// `unread()` names the first that was not.
  std::optional<Record> take(const Bytes& record);

  const List& list() const noexcept { return _list; }
  /// The first version that could not be read (a record of a later build); none when all were.
  std::optional<uint64_t> unread() const noexcept { return _unread; }

  /// One system's entry for a space or a domain, and the version of the record that carried it.
  struct Entry {
    uint64_t version = 0;
    SpaceSettings settings;
  };
  /// Every entry for this system, oldest first. Which have effect is not the list's to say: a space's
  /// own birth, which the directory holds, decides that.
  std::span<const Entry> space_settings(const System& system) const;

 private:
  bool apply(const FoundedChange& change);
  bool apply(const JoinedChange& change);
  bool apply(const SystemChange& change);
  bool apply(const IncarnationChange& change);
  bool apply(const SilentChange& change);
  bool apply(const ReturnedChange& change);
  bool apply(const LeavingChange& change);
  bool apply(const RetiredChange& change);
  bool apply(const HoldChange& change);
  bool apply(const HoldEndedChange& change);
  bool apply(const GoneChange& change);
  bool apply(const SpaceSettingsChange& change);
  bool apply(const SettingChange& change);
  Member* member(const NodeId& node) noexcept;
  bool missing_no_longer(const NodeId& node);

  List _list;
  std::optional<uint64_t> _unread;
  // The record being read: its version and its stamp.
  uint64_t _version = 0;
  contract::HlcStamp _stamp;
  // When each silent member was marked so, for its Retired.
  std::map<NodeId, contract::HlcStamp> _marked_silent;
  std::map<System, std::vector<Entry>> _space_settings;
};

}  // namespace dannan::cluster
