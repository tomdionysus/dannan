//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// One node's part in the list's chain: the chain it holds and the list read from it, its votes on
/// the next record, and the records it learns or proposes (the design's 4.1).

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>

#include "dannan/cluster/chain_log.h"
#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/change.h"
#include "dannan/cluster/fence.h"
#include "dannan/cluster/step.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// The chain as this node holds it, at one version. It never changes: a newer version is another.
struct ChainView {
  /// The hash of record 1, and of the newest record; all noughts where nothing is held.
  RecordHash founding;
  RecordHash hash;
  uint64_t version = 0;
  /// At `version`, unless `unread` names a record this build cannot read: then at the one before it.
  List list;
  std::optional<uint64_t> unread;
  /// This node's own: its seat's, or where it was retired the one it last had.
  uint64_t incarnation = 0;
  /// The list shows this node with its own disk's mark. Where it is a member and this is false, the
  /// disk that voted under that seat is lost: it neither votes nor counts until it has the next
  /// incarnation.
  bool seated = false;

  /// The newest retirement of `node`, where the list does not show it now; none where it never was in it.
  DANNAN_API const Retired* retired(const NodeId& node) const;
};

/// What came of records given to learn.
enum class Learnt : uint8_t {
  /// The chain is longer.
  learnt = 1,
  /// All of them were held already.
  nothing_new,
  /// They begin above the next version: records between are missing.
  gap,
  /// One differs from the record held at its version, or does not name the hash of the one held
  /// before it. For an operator.
  chains_differ,
  /// They are of another founding than the one named, or the chain held is.
  other_founding,
  /// Not a record.
  not_a_record,
  /// The disk would not keep it.
  not_kept,
};

/// Whether this node may begin a step now, and if not, why.
enum class MayBegin : uint8_t {
  now = 1,
  /// No chain is held, or the list read from it does not show this node with its own disk's mark.
  not_a_member,
  /// The chain holds a record this build cannot read, so its voters are not known.
  unread,
  /// Less than one heartbeat since this node learnt the newest version.
  too_soon,
  /// No deciding half has acknowledged the newest version to this node.
  not_acknowledged,
};

/// Thread-safe. Every call but `view` waits for the disk, or for one that does.
class DANNAN_API ChainMember {
 public:
  /// `log` is open, and is used by nothing else from here on; it and `time` outlive this. `time` counts
  /// the time the machine was suspended (contract::BootTimeSource): the lease is told by it. `epoch` is
  /// drawn at random at every start of the process. `may_vote`: false where this node stands as
  /// restored: it may have forgotten a vote. `incarnation` is this node's own, unless the chain shows a
  /// higher one of it.
  ChainMember(ChainLog& log, const contract::TimeSource& time, const NodeId& self, uint64_t incarnation, const NodeId& epoch, bool may_vote);

  /// The chain and the list, at the version held. Never waits for the disk.
  std::shared_ptr<const ChainView> view() const;

  /// This member's clock now: what a question's sending time is read from, just before it is sent.
  contract::TimePoint now() const { return _time.now(); }
  /// Until when this node holds the fence's lease with nothing more heard, on that clock; none where it
  /// does not hold it now (the design's 4.6). Never waits for the disk.
  std::optional<contract::TimePoint> leased_until() const;

  /// The hash of the record held at `version`; none where it is not held.
  std::optional<RecordHash> hash_at(uint64_t version) const;

  /// This node's answer to a proposer, its vote already durable. A vote the disk would not keep is
  /// not given, nor one of a node that is not seated (ChainView::seated): the answer is then
  /// `may_not_vote`.
  StepAnswer answer(const StepAsk& ask);
  void set_may_vote(bool may_vote);

  /// Takes records that were chosen: those of another member's chain, or the one a finished attempt
  /// chose. A node that holds nothing takes record 1 only where its hash is `founding`.
  /// The records before a bad one are kept.
  Learnt learn(std::span<const Bytes> records, const RecordHash& founding);

  /// What to ask another member at a heartbeat, or at once when a record is new here: one that is
  /// behind asks back. `joining` is the founding to ask about where this node holds nothing.
  ChainQuestion question(const RecordHash& joining = {}) const;
  /// The answer to `from`'s question. It gives the records of the founding asked about to any node
  /// that asks, a retired one too, which so learns that it is retired.
  ChainStanding stand(const NodeId& from, const ChainQuestion& question) const;
  /// Takes `from`'s answer to `asked`, sent when now() was `sent`: learns its records and notes its
  /// acknowledgement. Nothing is learnt from an answer of another founding than the one asked about.
  Learnt heard(const NodeId& from, const ChainQuestion& asked, contract::TimePoint sent, const ChainStanding& standing);

  /// Whether a step of this node's own may begin now.
  MayBegin may_begin() const;
  /// An attempt to have `change` chosen as the next record; or none, where may_begin() is not `now`.
  /// Whether the change still applies to the list is the caller's to judge, at the version of
  /// `view()`, which it reads again after this: a record of no effect is harmless.
  /// @throws std::invalid_argument for a change that no node could read back (encode_change).
  std::optional<StepAttempt> propose(const StampedChange& change);
  /// An attempt to finish a step some member has voted on, if there is one. It is not paced: none
  /// only where the voters are not known.
  std::optional<StepAttempt> complete();
  /// Another proposer's ballot, from an attempt that was outrun: the next one goes above it.
  void outrun_by(const StepBallot& ballot);

 private:
  Learnt take_records(std::span<const Bytes> records, const RecordHash& founding) DANNAN_REQUIRES(_mutex);
  bool seated() const DANNAN_REQUIRES(_mutex);
  MayBegin can_count() const DANNAN_REQUIRES(_mutex);
  MayBegin paced() const DANNAN_REQUIRES(_mutex);
  StepAttempt attempt(std::optional<Bytes> own) DANNAN_REQUIRES(_mutex);
  // Whether this node has voted out of the newest version.
  bool voted() const DANNAN_REQUIRES(_mutex);
  void show(contract::TimePoint now) DANNAN_REQUIRES(_mutex);

  const contract::TimeSource& _time;
  const NodeId _self;
  const uint64_t _incarnation;
  const NodeId _epoch;

  // Held across the disk's writes, and taken before _view_mutex.
  mutable contract::IoMutex _mutex;
  ChainLog& _log DANNAN_GUARDED_BY(_mutex);
  ListReader _reader DANNAN_GUARDED_BY(_mutex);
  bool _may_vote DANNAN_GUARDED_BY(_mutex);
  // The highest ballot counter used or heard of.
  uint64_t _counter DANNAN_GUARDED_BY(_mutex) = 0;
  // When the newest version was learnt, and who has acknowledged it.
  contract::TimePoint _learnt_at DANNAN_GUARDED_BY(_mutex);
  std::set<NodeId> _acknowledged DANNAN_GUARDED_BY(_mutex);

  mutable contract::Mutex _view_mutex;
  std::shared_ptr<const ChainView> _view DANNAN_GUARDED_BY(_view_mutex);
  Fence _fence DANNAN_GUARDED_BY(_view_mutex);
};

}  // namespace dannan::cluster
