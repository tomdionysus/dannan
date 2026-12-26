//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// One step of the list's chain: how the record at version v+1 is chosen by the members of the list
/// at version v (the design's 4.1, "One step").
///
/// The rules only: a member's acceptor over what it keeps, and one proposer's attempt over the
/// answers it receives. Neither does I/O nor reads a clock. The caller keeps `StepState` durably
/// before it sends an answer that says `keep`, and paces new steps.
///
/// A step is write-once: a proposer that finds a record accepted for v+1 by any member proposes that
/// record, never its own, so a chosen record is never replaced. The voters are read from the chain
/// at v alone, and counted by the deciding half (cluster/deciding.h).

#include <compare>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

#include "dannan/cluster/founding.h"
#include "dannan/export.h"
#include "dannan/identity/crypto.h"

namespace dannan::cluster {

/// A record's hash: SHA-256 of its bytes as the chain keeps them.
using RecordHash = identity::Hash256;

/// What every record of the chain begins with; the rest of its bytes is the change.
struct DANNAN_API Link {
  /// The record's place: 1 is the founding.
  uint64_t version = 0;
  /// The hash of the record before it; all noughts for record 1.
  RecordHash previous;
  bool operator==(const Link&) const = default;
};
/// A record: its link, then its change.
DANNAN_API Bytes link_record(const Link& link, std::span<const uint8_t> change);
/// The link a record begins with.
/// @throws net::DecodeError when the bytes are too short to hold one.
DANNAN_API Link read_link(std::span<const uint8_t> record);
/// The record's hash.
DANNAN_API RecordHash hash_record(std::span<const uint8_t> record);

/// The chain as one member holds it: whole, from record 1, each record naming the hash of the last.
class DANNAN_API Chain {
 public:
  /// Takes the next record where it links to the newest held; otherwise changes nothing.
  /// @return whether it was taken.
  bool append(Bytes record);
  /// The version of the newest record; nought when none is held.
  uint64_t version() const noexcept { return _records.size(); }
  /// The hash of record `version`; none when it is not held.
  std::optional<RecordHash> hash_at(uint64_t version) const;
  /// The founding: the hash of record 1; none when nothing is held.
  std::optional<RecordHash> founding() const { return hash_at(1); }
  /// The records above `version`, oldest first: as many as come to no more than `most` bytes, and
  /// one at least where there is one.
  std::vector<Bytes> above(uint64_t version, size_t most = std::numeric_limits<size_t>::max()) const;

 private:
  std::vector<Bytes> _records;
  std::vector<RecordHash> _hashes;
};

/// How many bytes of records one message carries, one record at least. The chain grows for ever: a
/// node far behind is given it a part at a time.
inline constexpr size_t most_records_bytes = 1024 * 1024;

/// Orders the attempts at one step: no two attempts share one.
struct DANNAN_API StepBallot {
  /// Raised above every ballot the proposer has heard of for the step.
  uint64_t counter = 0;
  NodeId node;
  /// Fresh at every process start, so a restarted proposer never repeats a ballot.
  NodeId epoch;
  auto operator<=>(const StepBallot&) const = default;
};

/// A record accepted for v+1, and the ballot it was accepted at.
struct DANNAN_API AcceptedStep {
  StepBallot ballot;
  Bytes record;
  bool operator==(const AcceptedStep&) const = default;
};

/// What a member keeps, durably, of the step out of one version. It belongs to that version only: a
/// member that has learnt a newer record starts anew.
struct DANNAN_API StepState {
  /// The version the step is made out of.
  uint64_t out_of = 0;
  std::optional<StepBallot> promised;
  /// Set: this member has voted out of `out_of`. A promise alone is not that.
  std::optional<AcceptedStep> accepted;
  bool operator==(const StepState&) const = default;
};

/// What a proposer asks of a member: to promise its ballot, or, with a record, to accept it.
struct DANNAN_API StepAsk {
  /// The founding, the version the step is made out of, and that record's hash: in every message.
  RecordHash founding;
  uint64_t out_of = 0;
  RecordHash hash;
  StepBallot ballot;
  std::optional<Bytes> record;
};

/// What a member answers.
enum class StepSaid : uint8_t {
  /// It will take part in no lower ballot; `accepted` is what it had accepted, if anything.
  promised = 1,
  /// It has accepted the record.
  accepted,
  /// It has promised a higher ballot, which `ballot` names.
  outrun,
  /// It holds newer records: `records` are those the asker lacks, or the first of them (most_records_bytes).
  newer,
  /// It does not hold the version yet; `holds` is its newest. It votes once it has been given the rest.
  lacks_records,
  /// It holds another record at that version. For an operator.
  chains_differ,
  /// It belongs to another founding, or to none.
  other_founding,
  /// It may not vote now: its state was put back from a copy, or its disk would not keep the vote.
  may_not_vote,
  /// The record does not follow the version it was offered for: a fault of the asker's.
  not_a_successor,
};

struct DANNAN_API StepAnswer {
  StepSaid said = StepSaid::other_founding;
  /// `state` was changed: it must be durable before this answer is sent.
  bool keep = false;
  /// The newest version the member holds.
  uint64_t holds = 0;
  std::optional<StepBallot> ballot;
  std::optional<AcceptedStep> accepted;
  std::vector<Bytes> records;
};

/// A member's answer to `ask`, over the chain it holds and what it keeps of the step. Changes `state`
/// only where the answer says `keep`. `may_vote`: false while the member stands as restored.
///
/// It never refuses a record for the change it carries.
DANNAN_API StepAnswer answer_step(const Chain& chain, StepState& state, const StepAsk& ask, bool may_vote);

/// One attempt, at one ballot, to have the record at v+1 chosen.
class DANNAN_API StepAttempt {
 public:
  enum class Phase : uint8_t {
    /// Asking for promises.
    promising = 1,
    /// Asking for the record to be accepted.
    accepting,
    /// `record()` is chosen.
    chosen,
    /// Ended by a higher ballot (`highest()`): try again above it.
    outrun,
    /// Ended because a member holds newer records (`newer()`): learn them first.
    behind,
  };

  /// `voters`: the members of the list at v, in its order, all that are not retired. `own` is the
  /// record to propose; none only completes a step already accepted somewhere.
  StepAttempt(std::vector<NodeId> voters, StepAsk ask, std::optional<Bytes> own);

  /// What to send every voter in this phase.
  const StepAsk& ask() const noexcept { return _ask; }
  /// Takes `from`'s answer to what was asked in `phase`; one from an earlier phase, a repeat or one
  /// from a node that is not a voter changes nothing.
  /// @return the phase now: when it moves to `accepting`, `ask()` is to be sent again.
  Phase take(const NodeId& from, Phase phase, const StepAnswer& answer);

  Phase phase() const noexcept { return _phase; }
  /// The record being accepted, or chosen; none before.
  const std::optional<Bytes>& record() const noexcept { return _ask.record; }
  /// Whether `record()` is the caller's own rather than one found accepted.
  bool own() const noexcept { return _is_own; }
  /// A deciding half promised, none of it had accepted anything, and there was no own record.
  bool nothing_to_complete() const noexcept { return _nothing; }
  /// The highest ballot heard of.
  const StepBallot& highest() const noexcept { return _highest; }
  /// The records the caller lacks, once `behind`.
  const std::vector<Bytes>& newer() const noexcept { return _newer; }
  /// The voters that hold another record at v: for an operator. They are not counted, and do not end
  /// the attempt, so one damaged member never stops the rest.
  const std::vector<NodeId>& differing() const noexcept { return _differing; }

 private:
  bool decided() const;

  std::vector<NodeId> _voters;
  StepAsk _ask;
  std::optional<Bytes> _own;
  Phase _phase = Phase::promising;
  std::vector<NodeId> _yes;
  std::optional<AcceptedStep> _found;
  StepBallot _highest;
  std::vector<Bytes> _newer;
  std::vector<NodeId> _differing;
  bool _is_own = false;
  bool _nothing = false;
};

}  // namespace dannan::cluster
