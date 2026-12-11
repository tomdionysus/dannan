//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Moves a space's slots onto the sets the cluster's members call for.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::agree {

/// How Admission paces itself. Nodes of one cluster may differ.
struct DANNAN_API AdmissionOptions {
  /// How long a slot's wanted set must stand before the slot moves, so several joins make one move.
  std::chrono::milliseconds settle{5'000};
  /// How often every slot is looked at when nothing is told; and the longest pause after a failure.
  std::chrono::milliseconds look_every{30'000};
  /// For one slot's catching up and move together. The catching up has the first half at most.
  std::chrono::milliseconds deadline{60'000};
  /// How many slots move at once; at least 1.
  uint32_t at_once = 4;
  /// Catches `to`, a node joining `slot`'s set, up before the move, in place of Agreement::seed(); for a
  /// store with its own means. `done` is told once, on any thread: empty when it is caught up, or why it
  /// is not, which does not stop the move.
  std::function<void(Slot slot, ReplicaSet from, identity::NodeId to, std::chrono::milliseconds deadline, std::function<void(std::string why)> done)>
      catch_up{};
};

/// One slot that is moving, or that should and has not yet.
struct DANNAN_API SlotAdmission {
  /// The slot.
  Slot slot = 0;
  /// The set that serves it, as far as this node knows.
  ReplicaSet serving;
  /// The set it should have; empty when the caller wants none, and nothing is done.
  std::vector<identity::NodeId> wanted;
  /// Since when that set has been wanted.
  contract::TimePoint since{};
  /// Who moves it: the first node of the serving set that is live, or this node once those before it
  /// have each had a deadline and it has not moved.
  identity::NodeId driver{};
  /// Whether this node is moving it now.
  bool moving = false;
  /// Names sent to joining nodes before its move.
  size_t names = 0;
  /// The bytes of their values.
  size_t bytes = 0;
  /// The joining nodes that could not be caught up, and why. Their values went with the move.
  std::vector<std::pair<identity::NodeId, std::string>> unseeded{};
  /// Moves tried since the set was first wanted.
  uint32_t attempts = 0;
  /// Why the last did not commit.
  std::string why;
};

/// What Admission is doing, for Status.
struct DANNAN_API AdmissionStatus {
  /// The slots moving, or still to move, in slot order.
  std::vector<SlotAdmission> slots;
  /// This node's moves since it started that committed.
  uint64_t moved = 0;
  /// Those refused, as another set serves the slot.
  uint64_t refused = 0;
  /// Those that failed.
  uint64_t failed = 0;
};

/// Keeps one space's slots on the sets its caller wants, by Agreement::transfer() (0.15.0).
///
/// A slot is served by the set its acceptors record, and only a transfer moves it. This is what makes one
/// when the two differ: the first live node of the recorded set catches the joining nodes up, then moves
/// the slot. Where it does not, the next does after a further deadline. Every node of the space runs one.
/// What is wanted is only ever proposed: until a move commits, the recorded set serves, so two nodes that
/// want different sets, or both drive, cannot split a name.
///
/// A set that has lost its majority for good cannot be moved; its slots stay in status() with the reason.
///
/// Any thread may call any member. The Agreement and the time source must outlive it.
///
/// @code
/// agree::Admission admission(context.agreement(), "mine",
///     [&](agree::Slot slot) { return placed(slot, context.nodes().members()); },  // the roster, never who is live
///     [&](const identity::NodeId& node) { return context.nodes().directly_reachable(node); }, &time, executor);
/// admission.start();
/// // Where the caller hears that the roster has changed; without it, the next look_every finds out.
/// admission.changed();
/// @endcode
class DANNAN_API Admission {
 public:
  /// The nodes `slot` should be served by, in any order; none: leave it where it is. A function of the
  /// agreed roster, so a node that is only away stays in it and a restart moves nothing.
  using Wanted = std::function<std::vector<identity::NodeId>(Slot slot)>;
  /// Whether a node can be reached now. It chooses only who drives, so a wrong answer costs a delay.
  /// Better false for a node that is leaving: it wants itself kept.
  using Live = std::function<bool(const identity::NodeId& node)>;

  /// `wanted`, `live` and `options.catch_up` run on `executor`, one at a time; they must not wait, and must
  /// not call stop(). None is called once stop() has returned.
  /// @throws std::invalid_argument without a function, a time source or a space, or for an option that is
  ///   not positive (`settle` may be zero).
  Admission(Agreement& agreement, std::string space, Wanted wanted, Live live, const contract::TimeSource* time, boost::asio::any_io_executor executor,
            AdmissionOptions options = {});
  /// Stops it.
  ~Admission();
  /// Not copyable.
  Admission(const Admission&) = delete;
  /// Not copyable.
  Admission& operator=(const Admission&) = delete;

  /// Begins looking, at once. A second call does nothing, nor does one after stop().
  void start();
  /// Starts no more moves, once it returns. One in flight goes on in the Agreement to its deadline, and
  /// its answer is dropped. Waits only for a callback that is running.
  void stop();
  /// The roster may have changed: every slot is looked at now.
  void changed();
  /// What it is doing, as of this node's last look: a slot another node has moved stays listed until the
  /// next, `look_every` at most.
  AdmissionStatus status() const;

  /// @cond PRIVATE
 private:
  struct State;
  std::shared_ptr<State> _state;
  /// @endcond
};

}  // namespace dannan::agree
