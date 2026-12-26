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
/// over several registers of one set, and a change over several sets. A transaction whose parts the
/// host lays itself, each a change of one register, is in transaction.h.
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

#include "dannan/cluster/founding.h"
#include "dannan/cluster/reason.h"
#include "dannan/cluster/standing.h"
#include "dannan/contract/ack_level.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"

namespace dannan::cluster {

/// A register's name within its space.
using Name = std::string;

/// The space a register is in: its domain and its name. A space is made and opened by its owner
/// before it is used; it is never made by a first write.
struct Space {
  std::string domain;
  std::string name;
  bool operator==(const Space&) const = default;
};

/// Where a decided value stands: the formation that decided it, which is (the founding's generation,
/// the list version the set was placed at), and the register's count. Ordered, so "newer" is a
/// comparison. Within a founding, and from a founding to one made over it, a place never goes back.
/// A count alone can come again after a formation opened with a loss; a place cannot, so a
/// condition is on the place.
struct At {
  uint64_t generation = 0;
  /// The list version the deciding formation was placed at.
  uint64_t formation = 0;
  /// Nought: the register has never held a decided value.
  uint64_t count = 0;
  auto operator<=>(const At&) const = default;
};

/// A round's ballot, given with "outcome not known": it names the round in evidence and in logs.
/// No call takes one. What became of the round is learnt by a strict read (see Result::not_known).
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
    /// The register stands at exactly `at` now: the place a read gave, its count with the formation
    /// that decided it.
    at,
  };
  Kind kind = Kind::any;
  std::optional<Bytes> value;
  At at;

  static Expect any() { return {}; }
  /// The register holds `value` (none: holds nothing).
  static Expect value_is(std::optional<Bytes> value) { return {Kind::value, std::move(value), {}}; }
  /// The register holds nothing.
  static Expect absent() { return {Kind::value, std::nullopt, {}}; }
  /// The register stands at `at`, as a read answered it.
  static Expect at_is(At at) { return {Kind::at, std::nullopt, at}; }
};

/// One change of one register, carried as data so that it can be passed on to a member that may
/// decide it. A function of the current value (`Decide`) is not data and is never passed on.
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

/// What a function of the current value answers.
struct Next {
  enum class Kind : uint8_t {
    /// Leave the register as it is: the operation ends `declined`, with what stands.
    keep = 0,
    set,
    remove,
  };
  Kind kind = Kind::keep;
  Bytes value;
  /// What the function hands back to its caller, for `keep` as well: the answer carries it from the
  /// run that was decided (`Changed::answer`). Never stored and never sent. The function may run
  /// several times, and a variable it captured cannot say which run stood (Kvasir).
  Bytes answer;

  static Next keep(Bytes answer = {}) { return {Kind::keep, {}, std::move(answer)}; }
  static Next set(Bytes value, Bytes answer = {}) { return {Kind::set, std::move(value), std::move(answer)}; }
  static Next remove(Bytes answer = {}) { return {Kind::remove, {}, std::move(answer)}; }
};

/// A change given as a function of the current value (none: the register holds nothing) and its
/// place. Run on the asking node, which proposes; it may be run more than once, and must answer the
/// same for the same value. Never passed on.
using Decide = std::function<Next(const std::optional<Bytes>& current, const At& at)>;

/// The same under a stamp the engine picked for this attempt (see Registers::change_stamped): the
/// function is run again, with a new stamp, each time the round is tried again.
using DecideStamped = std::function<Next(const std::optional<Bytes>& current, const At& at, const contract::HlcStamp& stamp)>;

/// What a decided answer was counted in, and by whom: evidence, never a bare yes or no.
struct Evidence {
  /// The founding it was counted in.
  FoundingId founding;
  /// The list version and the set's formation it was counted in.
  uint64_t list_version = 0;
  uint64_t formation = 0;
  /// The members that voted for it, in the list's order, and how many members the set has.
  std::vector<NodeId> voted;
  uint32_t of = 0;
  /// How many nodes hold the result: a real count, apart from whether a deciding half voted.
  uint32_t holders = 0;
  /// The level reached when the node answered.
  contract::AckLevel level = contract::AckLevel::decided;
  /// The loss mark of the set that decided it: every decided answer tells it.
  LossMark loss;
};

/// How a decided operation ended.
enum class Result : uint8_t {
  /// Decided as asked.
  applied = 0,
  /// The condition did not hold: nothing changed, and the answer carries what stands.
  declined,
  /// Refused at once, for the answer's reason: nothing was started.
  refused,
  /// A round was started and its end could not be learnt: never yes or no. Carries the ballot and
  /// the place the change would have taken. A strict read afterwards settles the round: one that
  /// answers a place below that one shows the change did not happen and never will; one that
  /// answers that place holds this change or another proposer's, told apart by the value; one that
  /// answers a later place cannot say. A host that must know which change stands puts its own id in
  /// the value. A strict read is itself a round, so once one has answered for the register the
  /// unknown round can no longer take effect: it stands already in the line of values the read
  /// answered from, or it never will. And a change asked after the answer, by this node or another,
  /// is decided at a later place than the unknown round's, if that round was decided at all.
  not_known,
};

/// The fault an Outcome carries beside a result (the rule is beside `fault_of(Reason)`): none for
/// applied and declined, refused for refused, timed_out for not_known.
constexpr contract::Fault fault_of(Result result) noexcept {
  switch (result) {
    case Result::applied:
    case Result::declined:
      return contract::Fault::none;
    case Result::refused:
      return contract::Fault::refused;
    case Result::not_known:
      return contract::Fault::timed_out;
  }
  return contract::Fault::failed;
}

/// The answer to a change.
struct Changed {
  Result result = Result::applied;
  Refusal refusal;
  /// applied: the register's new place. declined: the place of what stands. not_known: the place
  /// the change would have taken.
  At at;
  /// The stamp the change was decided under, where it carried one: the one the engine picked for the
  /// attempt that stood.
  std::optional<contract::HlcStamp> stamp;
  /// The set's stamp floor after the round, where a deciding half answered: no stamped change at or
  /// below it is decided in the set afterwards.
  contract::HlcStamp floor;
  /// What the function handed back (`Next::answer`) from the run that was decided; with `declined`,
  /// from the run that answered keep. Empty for a change carried as data.
  Bytes answer;
  /// declined: the value that stands (none: nothing).
  std::optional<Bytes> stands;
  /// not_known: the round's ballot.
  Ballot ballot;
  /// Whether another member decided it, the request having been passed on, and which.
  bool passed_on = false;
  NodeId decided_by;
  /// The longest lease wait still running among the members that answered the round; nought: none.
  /// A host that keeps locks as values of its own grants none while it runs.
  std::chrono::milliseconds lease_wait_left{0};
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
  /// A strict read: the set's stamp floor as a deciding half answered it, after any raise asked.
  contract::HlcStamp floor;
  /// A strict read: as `Changed::lease_wait_left`.
  std::chrono::milliseconds lease_wait_left{0};
  /// This node's standing in the register's set when it answered.
  SetState standing;
  Evidence evidence;
};

/// A lease on a register: the register holds `holder` for the term, and nobody else is granted it
/// until the term has run out or it is given up. Its number is the place of the grant, (the
/// formation, the register's count), and never goes back within a founding or from a founding to
/// one made over it, so a holder's writes elsewhere can be fenced by it. Two foundings made from one
/// have numbers that are not ordered: compare `founding` first.
struct Lease {
  Space space;
  Name name;
  Bytes holder;
  FoundingId founding;
  At number;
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
  At holder_number;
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

  /// The slot of the space's register table that `name` falls in: a fixed function of the name and
  /// the table's slot count, or of the scheme the host gave at its birth. With it a host asks
  /// Cluster::place which formation decides a register, and finds which of its registers a
  /// `set_reformed` names. None: this node knows no such space. Never waits.
  virtual std::optional<uint32_t> slot_of(const Space& space, const Name& name) const = 0;

  /// Decides one change. `level` is decided or replicated. On a member that may not decide (cut off,
  /// leaving, not in the set) the change is passed on to one that may, and the answer says so.
  virtual void change(const Space& space, Change change, contract::AckLevel level, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<Changed>> done) = 0;

  /// Decides a change given as a function of the current value, with no stamp. This node proposes
  /// it itself: that needs no vote here, only the list, the formation and a deciding half of the
  /// set in reach. `raise_floor_to` raises the set's stamp floor to at least that stamp in the same
  /// round (a zero stamp: raise nothing, only tell it); the floor is told in `Changed::floor`. The
  /// raise is taken with the round's first phase at a deciding half, so it holds whatever the
  /// function answered, `keep` included; where the answer is refused or not known it may or may not
  /// hold. An unstamped change is never refused for the floor (Kvasir: a lay and a resolve).
  virtual void change_with(const Space& space, Name name, Decide decide, contract::HlcStamp raise_floor_to, contract::AckLevel level,
                           contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Changed>> done) = 0;

  /// Decides a change given as a function, under a stamp the engine picks: at each attempt a new
  /// stamp from this node's clock, above the set's stamp floor as the members answered it and at or
  /// above `not_before` (a zero stamp: no bound). The function is handed the stamp, the answer tells
  /// the one that stood (`Changed::stamp`), and the decided change raises the set's floor to it. No
  /// caller picks the stamp of a change of one register, so none is refused for a slow clock.
  virtual void change_stamped(const Space& space, Name name, DecideStamped decide, contract::HlcStamp not_before, contract::AckLevel level,
                              contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Changed>> done) = 0;

  /// A strict read of now that also raises the set's stamp floor to at least `raise_floor_to` (a
  /// zero stamp: raise nothing, only tell it), in the one round; the floor is told in
  /// `ReadAnswer::floor`. No stamped change at or below the floor is decided afterwards, so what a
  /// reader at that stamp saw stays so. The engine keeps one decided value a register and no
  /// history: there is no read of what stood at an earlier stamp. Run by this node as the proposer.
  virtual void read_raising(const Space& space, Name name, contract::HlcStamp raise_floor_to, contract::Deadline deadline, contract::Executor executor,
                            contract::Done<contract::Outcome<ReadAnswer>> done) = 0;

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

  /// Delivers each decided change of one register after `from`, in order. One that cannot resume
  /// from `from` says so once and goes on from the present. With no name it delivers the changes
  /// of every register of the space, each register's in order, from the present: a space has no
  /// place of its own, so `from` is not read, and a caller that must miss nothing subscribes first
  /// and then reads.
  virtual contract::Cancel subscribe(const Space& space, std::optional<Name> name, At from, contract::Executor executor,
                                     std::function<void(const Decided&)> told) = 0;
};

}  // namespace dannan::cluster
