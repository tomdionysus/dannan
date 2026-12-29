//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: its version, and the named reasons and marks every answer uses.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan answers with these yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7). One set of names serves Dannan's half and
/// Dagda's, so a caller branches the same way whichever answered.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/contract/completion.h"

namespace dannan::cluster {

/// The version of this contract. A hosted system reports the version it was built against, and a
/// mismatch is refused (`Reason::version_refused`).
inline constexpr uint32_t contract_version = 2;

/// Why an operation was refused. Each is a refusal at once: nothing was started, and nothing may
/// yet land. The numbers are stable: a new reason is added last.
enum class Reason : uint8_t {
  /// Not refused.
  none = 0,
  /// This node has adopted no founding: it was neither founded here nor joined.
  not_founded,
  /// A found act on a node that already has a founding.
  already_founded,
  /// A found or join act on a node whose stores are bound to a founding it was not told to keep.
  holds_stores,
  /// No deciding half is in touch. Names the set; names the list when the fence is the cause.
  no_majority,
  /// Founding again was asked while a deciding half is in reach.
  majority_in_reach,
  /// A decided vote or a list vote was asked of a node that is still joining.
  joining,
  /// A strict read or a decided operation on a set this seat has not yet arrived in.
  arriving,
  /// The node is behind a holder it reaches, for an operation that needs it level.
  not_caught_up,
  /// A new seat or a new lease was asked of a leaving member; it grants none and passes the request on.
  leaving,
  /// The node is retired from the list.
  retired,
  /// A step or a vote from a node the list at that version does not show.
  not_a_member,
  /// A member lacks a capability the operation or the placement needs.
  capability_missing,
  /// Built against a contract version this node does not serve.
  version_refused,
  /// Stores this node held under the founding are lost; an operator must act.
  stores_lost,
  /// A store this node holds cannot be read now.
  store_unavailable,
  /// A space opened with options that differ from the ones it has.
  options_differ,
  /// The space is being ended.
  space_ending,
  /// The domain was ended; it takes nothing and answers nothing.
  domain_ended,
  /// A change over several sets is still pending at a set this one needs. Names the change and its first set.
  change_pending,
  /// The directory of sets is recovering. Names the domain.
  directory_recovering,
  /// A lease's wait has not run out. Carries the time left.
  lease_wait,
  /// Two chains of the list differ; an operator picks the one to keep.
  chains_differ,
  /// The other node belongs to another cluster.
  other_cluster,
  /// The other node holds another founding of this cluster.
  other_founding,
  /// Dagda's half alone: a write to a space opened with no kind given.
  no_merge_given,
  /// Dagda's half alone: a stored format this build does not read.
  format_not_read,
  /// A decided call in a domain that has no decided entry and whose maker cannot decide it: the
  /// host decides the entry or ends the domain.
  domain_not_decided,
  /// Dagda's half alone: the operation names a domain this node holds no catalogue entry for (never
  /// made, or ended and since gone; or a fixed domain declared on a node the decided record of its
  /// identity has not yet reached). Names the domain.
  no_entry,
  /// Dagda's half alone: a write or a reference names a class its domain was not born with. Names
  /// the class. A class that exists and cannot reach its copies is a shortfall, never this.
  no_such_class,
  /// A block of a node's own numbers would pass the last number the caller allows. Names the name.
  numbers_spent,
  /// Dagda's half alone: an object put that neither names the heads space it is for nor says that it
  /// is kept for the grace time only.
  no_space_named,
  /// A founding whose settings cannot carry the fence. Names the setting.
  settings_unfit,
};

/// The reason's name as the design writes it: "not_founded", "no_majority", and so on.
constexpr std::string_view reason_name(Reason reason) noexcept {
  switch (reason) {
    case Reason::none:
      return "none";
    case Reason::not_founded:
      return "not_founded";
    case Reason::already_founded:
      return "already_founded";
    case Reason::holds_stores:
      return "holds_stores";
    case Reason::no_majority:
      return "no_majority";
    case Reason::majority_in_reach:
      return "majority_in_reach";
    case Reason::joining:
      return "joining";
    case Reason::arriving:
      return "arriving";
    case Reason::not_caught_up:
      return "not_caught_up";
    case Reason::leaving:
      return "leaving";
    case Reason::retired:
      return "retired";
    case Reason::not_a_member:
      return "not_a_member";
    case Reason::capability_missing:
      return "capability_missing";
    case Reason::version_refused:
      return "version_refused";
    case Reason::stores_lost:
      return "stores_lost";
    case Reason::store_unavailable:
      return "store_unavailable";
    case Reason::options_differ:
      return "options_differ";
    case Reason::space_ending:
      return "space_ending";
    case Reason::domain_ended:
      return "domain_ended";
    case Reason::change_pending:
      return "change_pending";
    case Reason::directory_recovering:
      return "directory_recovering";
    case Reason::lease_wait:
      return "lease_wait";
    case Reason::chains_differ:
      return "chains_differ";
    case Reason::other_cluster:
      return "other_cluster";
    case Reason::other_founding:
      return "other_founding";
    case Reason::no_merge_given:
      return "no_merge_given";
    case Reason::format_not_read:
      return "format_not_read";
    case Reason::domain_not_decided:
      return "domain_not_decided";
    case Reason::no_entry:
      return "no_entry";
    case Reason::no_such_class:
      return "no_such_class";
    case Reason::numbers_spent:
      return "numbers_spent";
    case Reason::no_space_named:
      return "no_space_named";
    case Reason::settings_unfit:
      return "settings_unfit";
  }
  return "unknown";
}

/// The last reason, for a loop over them all.
inline constexpr Reason last_reason = Reason::settings_unfit;

/// Exactly one of the names above; anything else is not a reason.
constexpr std::optional<Reason> parse_reason(std::string_view name) noexcept {
  for (uint8_t at = 0; at <= static_cast<uint8_t>(last_reason); ++at)
    if (reason_name(static_cast<Reason>(at)) == name) return static_cast<Reason>(at);
  return std::nullopt;
}

/// A refusal as an answer carries it: the reason, what it names, and for `lease_wait` the time left.
/// Beside it the answer's `contract::Outcome` has `Fault::refused` and a message for a person.
struct Refusal {
  Reason reason = Reason::none;
  /// What the reason names, where it names something: the set or "list" (`no_majority`), the domain
  /// (`directory_recovering`, `domain_ended`, `no_entry`), the change and its first set
  /// (`change_pending`), the capability (`capability_missing`), the class (`no_such_class`), the
  /// numbers' name (`numbers_spent`). Empty otherwise.
  std::string names;
  /// `lease_wait` only: how long until the wait runs out, on the answering node's clock.
  std::chrono::milliseconds time_left{0};

  /// Whether anything was refused.
  bool refused() const noexcept { return reason != Reason::none; }
  bool operator==(const Refusal&) const = default;
};

/// The fault an Outcome carries beside a reason: none for none, refused for every other.
///
/// Where a failure goes, for every call of this contract. The value always carries the detail, and
/// `Outcome::fault` is the one word a caller branches on first:
///   none       it happened, or its condition did not hold (`declined`): read the value;
///   refused    refused at once, for the value's `refusal`: nothing was started and nothing may land;
///   timed_out  the change was sent and its end was not learnt, whatever ended the wait (the deadline,
///              a cancel, a shutdown, a lost link): the value says `not_known`, with the ballot, the
///              place and the evidence. The one fault after which a write may yet land;
///   cancelled  the caller cancelled before anything was sent: nothing was started;
///   invalid    an argument of the wrong shape: nothing was started;
///   unavailable  the port is stopped, or the deadline passed, before anything was sent: nothing was
///              started.
/// No other fault is given. A refusal is never told by the fault alone, and never by the value alone.
constexpr contract::Fault fault_of(Reason reason) noexcept { return reason == Reason::none ? contract::Fault::none : contract::Fault::refused; }

/// What a read found where it found no value and was not refused. A read that finds nothing
/// succeeds with an empty value; these say more than "nothing".
enum class Absence : uint8_t {
  /// A value, or plainly nothing.
  none = 0,
  /// No copy is in reach now; the value may exist.
  copies_unreachable,
  /// Named, and collected. Also told as an event.
  named_and_gone,
};

/// "none", "copies_unreachable", "named_and_gone".
constexpr std::string_view absence_name(Absence absence) noexcept {
  switch (absence) {
    case Absence::none:
      return "none";
    case Absence::copies_unreachable:
      return "copies_unreachable";
    case Absence::named_and_gone:
      return "named_and_gone";
  }
  return "unknown";
}

/// A mark on an answer: the operation happened, and this is true of what it returned. Never a
/// refusal. Each is one bit, so an answer carries a set of them (`Marks`); a new mark is added last.
enum class Mark : uint32_t {
  /// Data that arrived after its space had moved on (a late return); handed to the host, never merged unasked.
  late = 1u << 0,
  /// The stamp was issued while the node's clock was outside the cluster's bound.
  clock_out_of_bounds = 1u << 1,
  /// A name not yet confirmed as its identity's.
  name_unconfirmed = 1u << 2,
  /// A number from the agreed order that is not yet decided.
  number_pending = 1u << 3,
  /// For a decided set: a formation is being opened. For objects: the current placement is not yet repaired by all.
  set_moving = 1u << 4,
  /// On the writes of the open that lost: the space stands with other options.
  options_differ = 1u << 5,
  /// The value is held here and this node does not know it decided.
  not_known_decided = 1u << 6,
  /// A local read answered from a node that may be behind.
  behind = 1u << 7,
  /// The hand-over's own, on an item that names objects: this founding holds what it names.
  held = 1u << 8,
  /// The hand-over's own: only the returning node's store holds what it names, and keeps it until the host has answered.
  brought = 1u << 9,
  /// The hand-over's own: nobody holds what it names; final.
  named_and_gone = 1u << 10,
};

/// The mark's name as the design writes it.
constexpr std::string_view mark_name(Mark mark) noexcept {
  switch (mark) {
    case Mark::late:
      return "late";
    case Mark::clock_out_of_bounds:
      return "clock_out_of_bounds";
    case Mark::name_unconfirmed:
      return "name_unconfirmed";
    case Mark::number_pending:
      return "number_pending";
    case Mark::set_moving:
      return "set_moving";
    case Mark::options_differ:
      return "options_differ";
    case Mark::not_known_decided:
      return "not_known_decided";
    case Mark::behind:
      return "behind";
    case Mark::held:
      return "held";
    case Mark::brought:
      return "brought";
    case Mark::named_and_gone:
      return "named_and_gone";
  }
  return "unknown";
}

/// The marks on one answer.
struct Marks {
  uint32_t bits = 0;

  constexpr bool has(Mark mark) const noexcept { return (bits & static_cast<uint32_t>(mark)) != 0; }
  constexpr bool none() const noexcept { return bits == 0; }
  constexpr Marks& add(Mark mark) noexcept {
    bits |= static_cast<uint32_t>(mark);
    return *this;
  }
  constexpr Marks with(Mark mark) const noexcept { return Marks{bits | static_cast<uint32_t>(mark)}; }
  bool operator==(const Marks&) const = default;
};

}  // namespace dannan::cluster
