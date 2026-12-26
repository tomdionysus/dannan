//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: what a former member brought, handed to the host that keeps its
/// registers in the engine directly. A store above gives the same for its own spaces.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan implements `HandOver` yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7).
///
/// When a node that decided things in an earlier founding joins this one, nothing it holds is put in
/// place unasked: it is brought data, and the host says what becomes of it. The event
/// `former_member_joined` tells of it. The host reads each item, writes what it wants kept by an
/// ordinary change, and then answers the item. The hand-over is readable on every member and is kept
/// over restarts until every item is answered or an operator ends it; until then the returning node's
/// own copies are kept.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "dannan/cluster/founding.h"
#include "dannan/cluster/list.h"
#include "dannan/cluster/reason.h"
#include "dannan/cluster/registers.h"
#include "dannan/contract/completion.h"

namespace dannan::cluster {

/// What a register held in this founding, at one moment.
struct Stood {
  /// None: nothing, or a removal; `at` tells which (a count of nought: never held anything).
  std::optional<Bytes> value;
  At at;
  /// The founding it was decided under.
  FoundingId founding;
  /// False: carried over a founding again and not known to be decided.
  bool known_decided = false;
};

/// One value a former member brought for a register: decided, or accepted and never learnt decided.
struct Brought {
  /// Who brought it, and the founding it was a member of.
  NodeId from;
  FoundingId member_of;
  /// None: a removal, which is the host's to apply.
  std::optional<Bytes> value;
  /// Where it stands and the ballot it was accepted under, both as the register is READ in the store
  /// that was brought: where it was not written since its set last opened, these are the opening's,
  /// never the older ones stored beside the value.
  At at;
  Ballot ballot;
  /// The founding it was decided or accepted under.
  FoundingId founding;
  /// Whether its bringer knew it decided. False says nothing either way.
  bool known_decided = false;
};

/// Which of two values brought for one register may have been decided over the other: `greater`, the
/// first. Of one founding's members, the later formation, then the higher ballot: a value decided
/// under a lower ballot would have been built on by the higher, and stand at a later place. It says
/// which MAY have been decided, never that it was. Members of different foundings: unordered, and the
/// host judges.
inline std::partial_ordering compare_brought(const Brought& a, const Brought& b) noexcept {
  if (a.member_of != b.member_of) return std::partial_ordering::unordered;
  return std::tie(a.at.generation, a.at.formation, a.ballot.number, a.ballot.proposer) <=>
         std::tie(b.at.generation, b.at.formation, b.ballot.number, b.ballot.proposer);
}

/// One register of the hand-over. A register whose brought value equals what the cluster holds is not
/// in it.
struct HandOverItem {
  Name name;
  /// Goes up each time the item changes, as when another former member brings a value for the register:
  /// an answer names the revision it was given to. An item answered already comes back, at a later
  /// revision, where a later arrival stands before the values it was answered on.
  uint64_t revision = 0;
  /// The value as this founding was founded, kept until every former member is back or declared gone.
  Stood as_founded;
  /// The value now, and whether it was changed since.
  Stood now;
  bool changed_since = false;
  /// What was brought, by the founding its bringers were members of; within one founding in the order
  /// of `compare_brought`, the one that may have been decided first.
  std::vector<Brought> brought;
};

/// A record of an earlier founding's list, above the version this founding was made out of: a
/// `space_settings`, `hold`, `hold_ended`, `setting` or `gone`. None is applied. Each is for the system
/// it names; a `setting` and a `gone` are for the operator.
struct BroughtRecord {
  FoundingId founding;
  Record record;
};

/// The answer to a read of the hand-over: one page of a space's items, by name.
struct HandedOver {
  Refusal refusal;
  std::vector<HandOverItem> items;
  /// Where the next page begins: pass it as `after`. None: this was the last.
  std::optional<Name> next;
  /// The former members not back yet: each may still bring more.
  std::vector<FormerMember> missing;
};

/// The answer to a read of the records brought.
struct HandedOverRecords {
  Refusal refusal;
  std::vector<BroughtRecord> records;
};

/// The answer to an answer.
struct HandOverAnswered {
  /// applied: the item is answered (again, where it was already at that revision). declined: the item
  /// has a later revision, or there is none of that name; read it again. refused: nothing was started.
  /// not_known: ask again, which is safe.
  Result result = Result::applied;
  Refusal refusal;
  /// declined: the item's revision now; nought: there is no such item.
  uint64_t revision = 0;
  Ballot ballot;
  Evidence evidence;
};

/// The hand-over, as a hosted system is handed it. Thread-safe: any call from any thread. No call
/// waits; each answers through `done`, posted to the executor passed, exactly once and never inline.
class HandOver {
 public:
  virtual ~HandOver() = default;

  /// Reads up to `limit` items of `space` after the name `after` (none: from the first). A space with
  /// nothing brought answers with no items. A `limit` of nought is `invalid`.
  virtual void read_handover(const Space& space, std::optional<Name> after, size_t limit, contract::Deadline deadline, contract::Executor executor,
                             contract::Done<contract::Outcome<HandedOver>> done) = 0;

  /// The records brought that are for `system`; an empty system: those for the operator.
  virtual void read_records(const System& system, contract::Deadline deadline, contract::Executor executor,
                            contract::Done<contract::Outcome<HandedOverRecords>> done) = 0;

  /// Says the host has done what it wants with the item as it stood at `revision`. It changes no
  /// register: what is to be kept has been written before this is asked.
  virtual void answer(const Space& space, Name name, uint64_t revision, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<HandOverAnswered>> done) = 0;
};

}  // namespace dannan::cluster
