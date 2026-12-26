//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: decided operations on one register, and the register lease.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan implements `Registers` yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7). Not here until its model passes: a change
/// over several registers of one set, and a change over several sets.
///
/// Every call takes its arguments, then a deadline, the caller's executor and `done`, which is posted
/// to that executor exactly once and never called inline. A call names a space and a register; the
/// set that decides it is placement's, and is never named by a caller.

#include <chrono>
#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/reason.h"
#include "dannan/contract/ack_level.h"
#include "dannan/contract/completion.h"

namespace dannan::cluster {

/// A value's bytes.
using Bytes = std::vector<uint8_t>;

/// A register's name within its space.
using Name = std::string;

/// A member's node id, as the list shows it.
using NodeId = std::string;

/// The space a register is in: its domain and its name. A space is made and opened by its owner
/// before it is used; it is never made by a first write.
struct Space {
  std::string domain;
  std::string name;
  bool operator==(const Space&) const = default;
};

/// Where a decided value stands: the founding's generation, the formation that decided it, and the
/// register's count. Ordered, so "newer" is a comparison. A count never repeats at a register, a
/// removal included, so a condition on a count read before a removal never holds again.
struct At {
  uint64_t generation = 0;
  uint64_t formation = 0;
  /// Nought: the register has never held a decided value.
  uint64_t count = 0;
  auto operator<=>(const At&) const = default;
};

/// A round's ballot, given with "outcome not known" so that a caller can ask about it again.
struct Ballot {
  uint64_t number = 0;
  NodeId proposer;
  bool operator==(const Ballot&) const = default;
};

/// What a change requires of the register before it applies.
struct Expect {
  enum class Kind : uint8_t {
    /// Nothing: the change applies whatever stands.
    any = 0,
    /// The register holds `value` now (none: holds nothing).
    value,
    /// The register's count is `count` now.
    count,
  };
  Kind kind = Kind::any;
  std::optional<Bytes> value;
  uint64_t count = 0;

  static Expect any() { return {}; }
  /// The register holds `value` (none: holds nothing).
  static Expect value_is(std::optional<Bytes> value) { return {Kind::value, std::move(value), 0}; }
  /// The register holds nothing.
  static Expect absent() { return {Kind::value, std::nullopt, 0}; }
  /// The register's count is `count`.
  static Expect count_is(uint64_t count) { return {Kind::count, std::nullopt, count}; }
};

/// One change of one register, carried as data so that it can be passed on to a member that may
/// decide it. A function of the current value is not data and is never passed on.
struct Change {
  enum class Kind : uint8_t {
    /// The register holds `value` from now on.
    set = 1,
    /// The register holds nothing from now on. The engine drops the removal's record itself once
    /// every member holds it; a host forgets nothing as a second act.
    remove = 2,
  };
  Kind kind = Kind::set;
  Name name;
  Expect expect;
  /// set: the new value.
  Bytes value;

  static Change set(Name name, Bytes value, Expect expect = Expect::any()) { return {Kind::set, std::move(name), std::move(expect), std::move(value)}; }
  static Change remove(Name name, Expect expect = Expect::any()) { return {Kind::remove, std::move(name), std::move(expect), {}}; }
};

/// Which members of the deciding set took part: evidence, never a bare yes or no.
struct Evidence {
  /// The members that accepted, in the list's order.
  std::vector<NodeId> accepted;
  /// How many members the set has.
  uint32_t of = 0;
  /// The level reached when the node answered.
  contract::AckLevel level = contract::AckLevel::decided;
};

/// How a decided operation ended.
enum class Result : uint8_t {
  /// Decided as asked.
  applied = 0,
  /// The condition did not hold: nothing changed, and the answer carries what stands.
  declined,
  /// Refused at once, for the answer's reason: nothing was started.
  refused,
  /// A round was started and its end could not be learnt: never yes or no. Carries the ballot.
  not_known,
};

/// The answer to a change.
struct Changed {
  Result result = Result::applied;
  Refusal refusal;
  /// applied: the register's new place. declined: the place of what stands.
  At at;
  /// declined: the value that stands (none: nothing).
  std::optional<Bytes> stands;
  /// not_known: the round's ballot.
  Ballot ballot;
  /// Whether another member decided it, the request having been passed on, and which.
  bool passed_on = false;
  NodeId decided_by;
  Evidence evidence;
  Marks marks;
};

/// The answer to a read. A read that finds nothing succeeds with no value.
struct ReadAnswer {
  Refusal refusal;
  std::optional<Bytes> value;
  At at;
  Absence absence = Absence::none;
  /// A local read may carry `behind` and `not_known_decided`; either read may carry `set_moving`.
  Marks marks;
  Evidence evidence;
};

/// A lease on a register: the register holds `holder` for the term, and nobody else is granted it
/// until the term has run out or it is given up. Its number rises with every grant of that register,
/// so a holder's writes elsewhere can be fenced by it.
struct Lease {
  Space space;
  Name name;
  Bytes holder;
  uint64_t number = 0;
  /// The term, counted on the holder's own elapsed-time clock from the moment it SENT the request
  /// that was granted, never from the answer's arrival.
  std::chrono::milliseconds term{0};
  /// That moment, on the holder's injected elapsed-time source, in milliseconds.
  uint64_t sent_ms = 0;
  At at;
};

/// The answer to a lease request, a renewal or a giving up.
struct LeaseAnswer {
  /// applied: granted, renewed or given up. declined: another holds it (see `holder`).
  /// refused: `lease_wait` carries the time left; `leaving` means it was passed on, or names nobody
  /// to pass to. not_known: the round's end could not be learnt; the lease may or may not be held.
  Result result = Result::applied;
  Refusal refusal;
  Lease lease;
  /// declined: who holds it, and its number.
  std::optional<Bytes> holder;
  uint64_t holder_number = 0;
  Ballot ballot;
  Evidence evidence;
  Marks marks;
};

/// Told when a lease this node held is lost: its term ran out unrenewed, the node lost the fence's
/// lease, or the register was decided otherwise.
struct LeaseLost {
  enum class Why : uint8_t { term_ended = 0, cut_off, decided_otherwise, given_up };
  Lease lease;
  Why why = Why::term_ended;
};

/// One decided change, as a subscription delivers it, in the order decided.
struct Decided {
  Space space;
  Name name;
  /// None: the register was removed.
  std::optional<Bytes> value;
  At at;
  /// The subscription could not resume from where it stood: some changes may have been missed. Read
  /// again; delivery goes on from the present value.
  bool some_may_be_missed = false;
};

/// Decided operations on registers, as a hosted system is handed them. Thread-safe: any call from
/// any thread. No call waits; each answers through `done` within its deadline.
class Registers {
 public:
  virtual ~Registers() = default;

  /// Decides one change. `level` is decided or replicated. On a member that may not decide (cut off,
  /// leaving, not in the set) the change is passed on to one that may, and the answer says so.
  virtual void change(const Space& space, Change change, contract::AckLevel level, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<Changed>> done) = 0;

  /// A strict read: the value a deciding half of the set holds as decided now. Until this seat has
  /// arrived it answers `arriving`.
  virtual void read(const Space& space, Name name, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<ReadAnswer>> done) = 0;

  /// A local read: what this node holds, marked `behind`, and `not_known_decided` where that is so.
  /// Never refused for `arriving`, `no_majority` or `change_pending`.
  virtual void read_local(const Space& space, Name name, contract::Deadline deadline, contract::Executor executor,
                          contract::Done<contract::Outcome<ReadAnswer>> done) = 0;

  /// Asks for the lease on a register for `term`, holding `holder`.
  virtual void lease(const Space& space, Name name, Bytes holder, std::chrono::milliseconds term, contract::Deadline deadline, contract::Executor executor,
                     contract::Done<contract::Outcome<LeaseAnswer>> done) = 0;

  /// Renews a lease this node holds, for its term again from the moment this request is sent.
  virtual void renew(const Lease& lease, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<LeaseAnswer>> done) = 0;

  /// Gives a lease up before its term ends.
  virtual void give_up(const Lease& lease, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<LeaseAnswer>> done) = 0;

  /// Tells `told`, on `executor`, each time a lease this node held is lost. The returned Cancel ends it.
  virtual contract::Cancel on_lease_lost(contract::Executor executor, std::function<void(const LeaseLost&)> told) = 0;

  /// Tells `told`, on `executor`, when a `lease_wait` on this node ends for `space`.
  virtual contract::Cancel on_lease_wait_ended(const Space& space, contract::Executor executor, std::function<void()> told) = 0;

  /// Delivers each decided change of one register (or, with no name, of the whole space) after
  /// `from`, in order. One that cannot resume from `from` says so once and goes on from the present.
  virtual contract::Cancel subscribe(const Space& space, std::optional<Name> name, At from, contract::Executor executor,
                                     std::function<void(const Decided&)> told) = 0;
};

}  // namespace dannan::cluster
