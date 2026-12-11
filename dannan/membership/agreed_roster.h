//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/membership/membership.h"

namespace dannan::membership {

// What a partition reading says (the maintainer, 2026-12-08; TODO/2026-12-08-partition-presence.md).
enum class Reading {
  whole,     // every voting member is reachable: there is no split
  majority,  // some voting members are silent, and this node is with more than half of the voters
  minority,  // some voting members are silent, and this node is with half or fewer
  leaving,   // this node has given up its vote: it acts for nobody
};

// Which side of a split this node is on, read against the roster as last
// agreed (P2; the maintainer, 2026-11-13 and 2026-12-08). Each member is
// reachable or not (heard of within dead_after, a fact about the network) and
// voting or not (it has not given up its vote, a fact about membership):
// present, draining (reachable, not voting), departed (neither) or silent
// (voting, not reachable). Only a silent member is evidence of a split, since a
// crash and a split cannot be told apart from inside; the draining and the
// departed are on no side. A majority only with more than half of the voting
// members reachable, this node counted: an even split is a minority, so two
// halves never both act as the majority. One rule for every hosted system.
//
// The limit (the maintainer, 2026-11-14 and 2026-12-08, kept as built): a join,
// or a member's return to voting, is seen at once on the side that sees it, so
// nodes joined or returned during a split can give both sides a majority.
// Agreed {A,B,C,D} split {A,B} | {C,D} reads minority on both, but three nodes
// joining each side makes both read 5 of 7. So is a new node first started
// during a split, which seeds its roster from the few it knows. Join and return
// nodes to a whole cluster.
struct DANNAN_API Partition {
  Reading reading = Reading::minority;  ///< Which side of a split this node is on.
  // True for whole and majority: the side that may act.
  bool majority = false;
  // The agreed roster, this node included; how many of it vote; and how many
  // voting members are reachable, this node counted if it votes.
  size_t members = 0;
  size_t voting = 0;  ///< How many of the members vote.
  size_t reachable = 0;
  // The evidence: the silent (voting, not reachable), the departed (not
  // voting, not reachable) and the draining (not voting, still reachable).
  std::vector<identity::NodeId> unreachable;
  std::vector<identity::NodeId> departed;  ///< Not voting and not reachable.
  std::vector<identity::NodeId> draining;  ///< Not voting, still reachable.
  // When it was read, on the wall clock.
  uint64_t unix_ms = 0;
  bool operator==(const Partition&) const = default;
};

// The partition reading of `self` among `members` (self among them), with
// `voting` the members that have not given up their vote and `active` the nodes
// reachable now. A node voting or active but not a member counts for nothing.
DANNAN_API Partition read_partition(const identity::NodeId& self, const std::set<identity::NodeId>& members, const std::set<identity::NodeId>& voting,
                                    const std::set<identity::NodeId>& active, uint64_t unix_ms);

/// What an operator's stand-down did (the partition design, 2026-12-08, step 7): its outcome, how
/// long the member had been unheard, and the reading after it.
struct DANNAN_API StandDown {
  /// How a stand-down ended.
  enum class Outcome {
    stood_down,          // marked departed, kept in the roster, written at once
    not_a_member,        // not in the agreed roster: nothing to stand down
    already_stood_down,  // marked before: nothing changed
    reachable,           // heard of within dead_after: refused, since it can still say so itself
  };
  Outcome outcome = Outcome::not_a_member;  ///< How it ended.
  /// How long it had been unheard, on this node's steady clock; none when reachable or not known.
  std::optional<std::chrono::milliseconds> silent_for;
  Partition partition;  ///< The reading after it.
};

// A member's vote in the partition reading (the maintainer, 2026-12-08).
enum class Vote : uint8_t {
  voting = 0,
  leaving = 1,     // given up by its own word: its record carries dannan.leaving
  stood_down = 2,  // taken by an operator while it was silent; back when it is seen to join
};

// A member gives up its vote in its own record (the partition design, 2026-12-08): one byte, 1,
// absent while it votes. The record's own stamp orders it, so a late "leaving" after a return is
// already dropped by the newer record. Health cannot carry it: a drain under a worse check is hidden
// there.
inline constexpr const char* leaving_advert = "dannan.leaving";
// Whether `node`'s record says it is leaving. Any other value, or none, reads voting.
DANNAN_API bool leaving_of(const NodeRecord& node);

// The roster as last agreed: the nodes a partition reading counts, each with
// its vote. A node joins it when it is seen to join; only an operator's retire
// (or an identity reset of its id) takes it out, never absence, so a split
// cannot shrink it until each side calls itself the majority. A retired node
// that is seen to join again, a restart included, is a voting member again.
// Persisted under the state path (DNNAGR02: the ids and their votes; DNNAGR01,
// the ids alone, still reads as every member voting). This node's own vote is
// not kept: a node that starts always votes. Joins and votes heard are held in
// memory and written by flush(), off the io threads; a retire or a stand-down
// is written at once. Thread-safe.
class DANNAN_API AgreedRoster {
 public:
  /// Throws std::runtime_error if the file exists and cannot be read. An empty
  /// location persists nothing.
  AgreedRoster(identity::NodeId self, storage::Location at);
  AgreedRoster(const AgreedRoster&) = delete;
  AgreedRoster& operator=(const AgreedRoster&) = delete;

  // Whether a file was there to load: when not, the node seeds the roster
  // from the nodes it knows.
  bool found() const noexcept { return _found; }
  // Adds those not members, voting, and gives a stood-down member seen to join
  // its vote back; true if anything changed. Waits on nothing.
  bool join(const std::vector<identity::NodeId>& ids);
  /// A member's own word, as its record says it: leaving, or voting again. A
  /// stood-down member keeps that mark (its last record is known while it is
  /// silent) until it is seen to join. False if `id` is not a member, is stood
  /// down, or nothing changed. Waits on nothing.
  bool set_leaving(const identity::NodeId& id, bool leaving);
  /// Marks a member as stood down and writes at once; false if it was not a
  /// member or already stood down. Whether it is reachable is the caller's to
  /// check. Throws std::invalid_argument for this node. Waits on the state device.
  bool stand_down(const identity::NodeId& id);
  // Takes `id` out and writes at once; false if it was not a member. Throws
  // std::invalid_argument for this node. Waits on the state device.
  bool retire(const identity::NodeId& id);
  std::set<identity::NodeId> members() const;
  /// The members that vote, and every member's vote.
  std::set<identity::NodeId> voting() const;
  /// Every member, with its vote.
  std::map<identity::NodeId, Vote> votes() const;
  // Writes what joins and votes left unwritten. Waits on the state device;
  // throws if it cannot, leaving it still to be written.
  void flush();

 private:
  struct Encoded {
    uint64_t sequence = 0;
    std::string bytes;
  };
  Encoded encode_locked() DANNAN_REQUIRES(_mutex);
  void write(const Encoded& encoded) DANNAN_EXCLUDES(_mutex);

  const identity::NodeId _self;
  const storage::Location _at;
  bool _found = false;
  // Never held across the write: encoded under it, written by the sequenced
  // file outside it, so a reader never waits on the disk.
  mutable contract::Mutex _mutex;
  std::map<identity::NodeId, Vote> _members DANNAN_GUARDED_BY(_mutex);
  uint64_t _sequence DANNAN_GUARDED_BY(_mutex) = 0;
  bool _unwritten DANNAN_GUARDED_BY(_mutex) = false;
  SequencedFile _file{_at};
};

}  // namespace dannan::membership
