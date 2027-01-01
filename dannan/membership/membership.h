//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/membership/identity_reset.h"
#include "dannan/membership/node_record.h"
#include "dannan/storage/file_system.h"

namespace dannan::membership {

// The roster: every node this one knows, from its own connections (direct)
// and from gossip. A node is active while heard of within dead_after, and
// directly reachable while authenticated directly within it; gossip never
// makes a node directly reachable. A node unheard of for the forgetting
// horizon is dropped, and gossip that old does not teach it back. The
// roster is persisted under the state path (DNNMEM01: each record as the
// wire carries it, then when this node last heard of it), so a restarting
// node knows its peers
// and which of them it must not dial before it has heard from anyone.
//
// A file replaced durably by states encoded under one lock and written outside
// it: a state encoded earlier that reaches the file later is skipped, so the
// file never goes backwards. An empty location writes nothing. Thread-safe; waits
// on the file.
class DANNAN_API SequencedFile {
 public:
  /// Writes to `at`, whose file system outlives it.
  explicit SequencedFile(storage::Location at) : _at(std::move(at)) {}
  void write(uint64_t sequence, const std::string& bytes);

 private:
  const storage::Location _at;
  contract::IoMutex _mutex;
  uint64_t _written DANNAN_GUARDED_BY(_mutex) = 0;
};

// How large a roster file this node writes and reads (0.13.0, the audit: a cluster larger than
// these persists its roster by raising them). The counts are u32 on the wire.
struct DANNAN_API RosterLimits {
  uint32_t max_nodes = 65536;
  uint32_t max_resets = 65536;
  uint64_t max_bytes = 16ull * 1024 * 1024;
  // What a record is held to: this node's own by the setters, and every record the roster file
  // holds (the same on every node of a cluster; net::Credentials carries it to the handshake).
  RecordLimits records;
  // How far ahead of this node's wall a record's stamp is taken; a stamp past it, gossiped or
  // loaded from the roster file, is held at the wall plus this. A record stamped far ahead,
  // by a forger or by a node whose clock once ran fast, would otherwise outrank the owner's
  // own records until the owner's wall passed it (Dagda's finding). The trade: a node whose
  // wall runs further ahead than this has its gossiped stamps held back to the receiver's, so
  // two of its changes gossiped within one millisecond of the receiver's wall keep the first.
  // The owner's own record, direct, replaces a held stamp ahead of the wall. A node whose wall
  // runs ahead by less than this can have a stale handshake replace its newer gossip, until the
  // receiver's wall passes the held stamp; never a newer word it gave this node itself.
  std::chrono::milliseconds stamp_tolerance{std::chrono::minutes(1)};
};

/// An active node, and which of its arrivals it is here by. The number is new each time the node is
/// heard of after not being active, and never used twice, so a reader that kept it knows a node that
/// left and came back between two readings. Zero for this node itself.
struct DANNAN_API Arrived {
  /// The node.
  NodeRecord record;
  /// Its arrival.
  uint64_t arrival = 0;
};

// Thread-safe. Waits only to write the roster file, never while holding
// the roster: it is encoded under _mutex and written by a SequencedFile, in
// sequence order (_mutex is not held across the write).
class DANNAN_API Membership {
 public:
  /// `known` empty: nothing persisted. `forget_after` is taken as given
  /// (0.13.0, the audit: it was raised to twice dead_after). Throws if a roster
  /// file exists and cannot be read (DecodeError if corrupt), or is past `limits`.
  Membership(NodeRecord self, std::chrono::milliseconds dead_after, const contract::TimeSource* time, const contract::WallClock* wall,
             storage::Location known = {}, std::chrono::milliseconds forget_after = std::chrono::milliseconds::max(), RosterLimits limits = {});
  Membership(const Membership&) = delete;
  Membership& operator=(const Membership&) = delete;

  // From now on what observe() learns reaches the file by flush(), and `wake` says one
  // is wanted: observe() may be on an io thread, which must not wait on a disk. Nothing
  // else defers: an identity reset is durable before it returns. Empty: observe() writes
  // again. Consecutive observations combine into one write.
  void defer_observed_writes(std::function<void()> wake);
  // Writes what deferred observations left unwritten, if any. Waits on the disk; throws
  // if it cannot write, leaving it still to be written.
  void flush();

  // This node's record, seen now.
  NodeRecord self() const;
  // Throws std::invalid_argument for an empty host or a zero port.
  void set_endpoint(std::string host, uint16_t port);
  // Each is true when the record changed; a change makes the record newer,
  // so gossip carries it.
  bool set_capabilities(uint32_t capabilities);
  bool set_inbound_capable(bool capable);
  bool set_path_class(PathClass path);
  // Throws std::invalid_argument past 16.
  bool set_candidates(std::vector<Candidate> candidates);
  // The hosted system's adverts. Throws std::invalid_argument for an empty
  // or over-long key, a value over 1 KiB, or an advert past max_adverts less
  // the reserved keys not yet held.
  bool set_advert(const std::string& key, net::Bytes value);
  bool clear_advert(const std::string& key);
  // Keeps room for the node's own adverts that come late (0.16.0, the advert cap): any other advert is refused once
  // the record and these keys not yet held reach max_adverts, so a hosted system never takes their room.
  void reserve(std::vector<std::string> keys);

  // As gossiped, self included; a node not known reports true.
  bool inbound_capable(const identity::NodeId& id) const;

  // A record heard of: from the node's own authenticated connection
  // (`direct`) or from gossip. Its stamp is held to the wall plus
  // RosterLimits::stamp_tolerance. The newer (by seen_unix_ms) wins; the
  // owner's direct record also replaces a held stamp ahead of this wall, so a
  // handshake's older copy never undoes honest gossip. Nor does an outdated direct
  // copy undo the owner's last direct word: one the owner stamped before that word, off
  // a connection begun no later than the word was heard. It proves the node alive and
  // changes nothing else. `began`: when the connection the copy came by was begun, on
  // this node's time; none when its handshake was heard already, and then the owner's
  // stamp alone decides. Gossip counts
  // the node as heard when it last spoke for itself (its record's stamp, on
  // this node's wall, never later than now), so a node dead for hours is not
  // made active by a relay; it assumes the walls agree to well within
  // dead_after. A record without an address, or this node's own, is ignored.
  void observe(NodeRecord record, bool direct = false, std::optional<contract::TimePoint> began = std::nullopt);

  // Applies a reset newer than any held for its endpoint: drops the stale
  // members and persists the tombstone. False if it was not newer.
  bool apply_identity_reset(const IdentityReset& reset);
  std::vector<IdentityReset> identity_resets() const;

  // Self first, then every known node.
  std::vector<NodeRecord> all() const;
  // Self first, then every node heard of within dead_after.
  std::vector<NodeRecord> active() const;
  // active(), each node with its arrival, from one reading.
  std::vector<Arrived> arrived() const;
  // all() and active() from one reading, so a node cannot be active and not known.
  std::pair<std::vector<NodeRecord>, std::vector<NodeRecord>> all_and_active() const;
  // When a node not heard of within dead_after was last heard of, on the
  // steady clock; none for self, an active node, or one not known. Across a
  // restart it is rebuilt from the wall time persisted with the roster.
  std::optional<contract::TimePoint> absent_since(const identity::NodeId& id) const;
  // Self, or authenticated directly within dead_after.
  bool directly_reachable(const identity::NodeId& id) const;
  // Drops every node not heard of for the horizon; how many went.
  size_t forget_unseen();
  // Every known node directly reachable, except a pair that both refuse
  // inbound connections: they cannot meet, and that is not a fault.
  bool all_known_reachable() const;

 private:
  // What a node said of itself on its own connection: the stamp it gave, before any clamp, and
  // when this node first heard it.
  struct Word {
    uint64_t stamp = 0;
    contract::TimePoint at;
  };
  struct Known {
    NodeRecord record;
    contract::TimePoint seen;
    std::optional<contract::TimePoint> direct_seen;
    // Wall time this node last heard of it, and the value last persisted.
    uint64_t last_heard_unix_ms = 0;
    uint64_t persisted_heard_unix_ms = 0;
    // Which arrival it is, or was last, active by; zero until it is first active.
    uint64_t arrival = 0;
    // The owner's last direct word since this node started; none if it gave none.
    std::optional<Word> said{};
  };
  struct Encoded {
    uint64_t sequence = 0;
    std::string bytes;
  };

  void load() DANNAN_REQUIRES(_mutex);
  std::vector<NodeRecord> all_locked() const DANNAN_REQUIRES(_mutex);
  std::vector<NodeRecord> active_locked() const DANNAN_REQUIRES(_mutex);
  Encoded encode_locked() DANNAN_REQUIRES(_mutex);
  void write(const Encoded& roster) DANNAN_EXCLUDES(_mutex);

  const std::chrono::milliseconds _dead_after;
  const std::chrono::milliseconds _forget_after;
  const storage::Location _known;
  const contract::TimeSource* const _time;
  const contract::WallClock* const _wall;
  const RosterLimits _limits;

  mutable contract::Mutex _mutex;
  NodeRecord _self DANNAN_GUARDED_BY(_mutex);
  std::vector<std::string> _reserved DANNAN_GUARDED_BY(_mutex);
  std::unordered_map<identity::NodeId, Known, identity::NodeIdHash> _nodes DANNAN_GUARDED_BY(_mutex);
  std::unordered_map<std::string, IdentityReset> _resets DANNAN_GUARDED_BY(_mutex);
  uint64_t _sequence DANNAN_GUARDED_BY(_mutex) = 0;
  // The arrivals so far, over every node: one forgotten and met again takes a new number too.
  uint64_t _arrivals DANNAN_GUARDED_BY(_mutex) = 0;

  // Guards nothing but the order of writes.
  SequencedFile _file{_known};
  std::function<void()> _wake_writer DANNAN_GUARDED_BY(_mutex);
  bool _unwritten DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace dannan::membership
