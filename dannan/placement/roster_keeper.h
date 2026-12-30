//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The agreed roster's writer (0.16.0, the placement paper, sections 1, 4 and 9): founds the roster once every member
/// proposes itself, joins this node, moves the roster space onto the roster's set, and keeps this node's
/// acknowledged served-spaces sequence. Every write is a compare-and-set, so two writers never both win.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/registers.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/placement/roster.h"

namespace dannan::placement {

/// What a keeper's call did: never a boolean.
struct DANNAN_API RosterOutcome {
  /// What the call is for holds now: the roster founded, this node a member, the space on the roster's set, the
  /// sequence acknowledged, or the roster or a sequence read.
  bool done = false;
  /// This call made it so: it committed a write or a move. False and done: it already held, or another made it.
  bool changed = false;
  /// The roster as it stands after the call, as read or as written; none when it is not founded, or could not be read.
  std::optional<Roster> roster;
  /// acknowledge() and acknowledged(): the agreed sequence, 0 where none was acknowledged.
  uint64_t sequence = 0;
  /// Not done: why (a member that proposes nothing yet, a refusal, a minority side, the deadline).
  std::string why;
  /// The last agreement call's outcome, as evidence: who accepted, refused or was silent.
  agree::Outcome outcome;
};

/// A roster keeper's caller's choices.
struct DANNAN_API RosterKeeperOptions {
  /// Refuse to join when this node's weight source differs from a member's (section 4). Off: it joins, and the mix
  /// shows in status.
  bool refuse_mixed_weights = false;
  /// How many members the roster space is served by at most (section 1); the wire's bound, max_replicas, by default.
  size_t max_set = 64;
};

/// Writes the agreed roster through one space's registers. Holds no state of its own: each call reads what is
/// agreed, decides, and writes by compare-and-set, so any node may call any of them at any time.
///
/// A node outside the space's set writes by forwarding (Registers::apply) and reads by a compare-and-set that cannot
/// match, whose decline carries the value that stands, read from a majority.
///
/// Every call takes a deadline, an executor and a `done` posted to it once, never inline; any thread may call. A
/// call under way when the keeper is destroyed ends at its next step, told so; the Agreement must outlive the keeper.
class DANNAN_API RosterKeeper {
 public:
  /// A member as this node's membership sees it now: its id, and its proposal where it advertises one.
  struct Candidate {
    /// The node.
    identity::NodeId id;
    /// Its `roster_space` advert's value; none where it publishes none, or one that is not a proposal.
    std::optional<Proposal> proposal;
    /// Its record carries roster_recovering_advert: it recovers its roster store from its peers, advertising its
    /// proposal so they serve it the space, and is no candidate for a founding until the mark is gone.
    bool recovering = false;
  };
  /// The members a founding must hear from: every active member, this node among them or not. Called on a call's
  /// executor; must not wait.
  using Members = std::function<std::vector<Candidate>()>;
  /// The caller's choices.
  using Options = RosterKeeperOptions;

  /// @param agreement the node's, for the move of the roster space; must outlive this.
  /// @param registers the roster space's facade, built with roster_slot(); copied, so what it learns is shared.
  /// @param space the space the registers are of: roster_space, but a test's own.
  /// @param self this node.
  /// @param own what this node proposes for itself.
  /// @throws std::invalid_argument for an empty space or members function, or a max_set of zero.
  RosterKeeper(agree::Agreement& agreement, const agree::Registers& registers, std::string space, identity::NodeId self, Proposal own, Members members,
               Options options = {});
  /// Calls under way end at their next step, told so.
  ~RosterKeeper();
  /// The same as the destructor, for its owner's stop: calls under way end at their next step, told so, and a call made
  /// after is told so at once. Waits for nothing. Thread-safe.
  void stop();
  RosterKeeper(const RosterKeeper&) = delete;
  RosterKeeper& operator=(const RosterKeeper&) = delete;

  /// A strict read of the roster: done with `roster` set, or none when it is not founded.
  void read(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done);
  /// Founds the roster (section 1, "Founding and upgrade"): where none is, and every candidate proposes itself, writes
  /// founded() of every candidate, this node with its own proposal whether or not it is among them, by a
  /// compare-and-set on the absent register. Done when a roster stands, this call's or another's; not done, naming
  /// them, while a candidate proposes nothing.
  void found(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done);
  /// Joins this node with its own proposal (joined()): done at once where it is a member active or retiring. Not done
  /// where no roster is founded, or, with refuse_mixed_weights, where its weight source differs from a member's.
  void join(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done);
  /// Moves the roster space's slot onto roster_set() of the roster, from the set that serves it now, where the two
  /// differ (Agreement::transfer). Done when the slot is on that set. Not done where no roster is founded, or the
  /// roster's set is empty.
  void place(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done);
  /// Raises this node's served register to `sequence` (the served-spaces record's acknowledgement), never lowering
  /// it: done with the agreed sequence once it is at least `sequence`.
  void acknowledge(uint64_t sequence, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done);
  /// A strict read of `node`'s served register: done with the sequence, 0 where it acknowledged none.
  void acknowledged(const identity::NodeId& node, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(RosterOutcome)> done);

  /// @cond PRIVATE
 private:
  struct Shared;
  std::shared_ptr<Shared> _shared;
  /// @endcond
};

}  // namespace dannan::placement
