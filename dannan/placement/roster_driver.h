//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What a node does with the agreed roster by itself (0.16.0, the placement paper, sections 1 and 9): it founds the
/// roster where none is, joins it, and moves the roster space onto the roster's set, each step until it holds.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/agree/agreement.h"
#include "dannan/export.h"
#include "dannan/placement/roster_keeper.h"
#include "dannan/status/log.h"

namespace dannan::placement {

/// What a driver is built from: the keeper's three calls, and a schedule for the waits between tries.
struct DANNAN_API RosterDriverPorts {
  /// Every completion and retry runs here.
  boost::asio::any_io_executor executor;
  /// One keeper call (RosterKeeper::found, join, place) with its deadline, executor and completion.
  using Call = std::function<void(std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RosterOutcome)>)>;
  /// Founds the roster where none is (RosterKeeper::found).
  Call found;
  /// Joins this node (RosterKeeper::join).
  Call join;
  /// Moves the roster space onto the roster's set (RosterKeeper::place).
  Call place;
  /// Runs a task once a wait has passed (Agreement::Schedule): the wait before a step not done is tried again.
  agree::Agreement::Schedule schedule;
  /// Each step's deadline.
  std::chrono::milliseconds deadline{std::chrono::seconds(10)};
  /// The wait before a step not done is tried again.
  std::chrono::milliseconds retry{std::chrono::seconds(1)};
  /// Where the driver says what it waits on.
  std::optional<status::ScopedLogger> log;
};

/// Founds, joins and places, in that order, each step tried again after `retry` until it is done; the later steps wait
/// for the earlier. Once all three are done it stops: what changes the roster after (a retire, self-repair) is its own
/// caller's. A node restarted runs it again, and finds each step already done.
///
/// Thread-safe. Every port is called on the executor, one step at a time.
class DANNAN_API RosterDriver {
 public:
  /// Where a driver stands: the step it is on, and why the last try of it was not done.
  struct Standing {
    /// "found", "join", "place", or "done"; "idle" before start().
    std::string step;
    /// The last try's reason, empty while none failed.
    std::string why;
  };

  /// @throws std::invalid_argument when a port is empty or the deadline or retry is not positive.
  explicit RosterDriver(RosterDriverPorts ports);
  /// Stops it, as stop() does.
  ~RosterDriver();
  RosterDriver(const RosterDriver&) = delete;
  RosterDriver& operator=(const RosterDriver&) = delete;

  /// Begins with the founding; a second start does nothing.
  void start();
  /// No step, completion or retry of this driver runs after it returns, and one under way has ended: it waits for it,
  /// saying so through the log. Its owner calls it before freeing what the ports reach. Called from inside one of its
  /// own steps it closes and says so as an error: that step cannot be waited for, and goes on after. A second stop
  /// waits as the first. Waits: for the step under way, if any. Thread-safe.
  void stop();
  /// Where it stands now, for status.
  Standing standing() const;

  /// @cond PRIVATE
 private:
  struct Shared;
  std::shared_ptr<Shared> _shared;
  /// @endcond
};

}  // namespace dannan::placement
