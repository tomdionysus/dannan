//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The served-spaces gate (0.16.0, the placement paper, part 1; TODO/ACTIVE.md, Decisions, "The served-spaces record"):
/// every acceptor store this node serves is wrapped, and votes only once its space is named in the node's record and
/// the record's sequence is agreed in the roster space (`served/<node id>`). A record older than the agreed sequence
/// is a state directory restored from earlier: every space is refused until each has recovered from its peers, and
/// only then does the node take the agreed sequence back. Its record says from then on that it was restored, and a space
/// the record does not name recovers before it is named, whenever it is first served.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/export.h"
#include "dannan/identity/served_spaces.h"
#include "dannan/placement/roster_keeper.h"
#include "dannan/status/log.h"

namespace dannan::placement {

/// What a gate is built from: the record's reads and writes, the agreed sequence's, and each space's recovery.
struct DANNAN_API ServedGatePorts {
  /// Every completion and retry runs here.
  boost::asio::any_io_executor executor;
  /// The record as kept, read once at construction (identity::load_served_spaces); none: this id has no record, and
  /// the gate holds nothing back and calls no space fresh.
  std::function<std::optional<identity::ServedSpaces>()> load;
  /// Keeps the record durably before returning (identity::store_served_spaces); throws when it cannot.
  std::function<void(const identity::ServedSpaces&)> store;
  /// The sequence agreed for this node (RosterKeeper::acknowledged of this node).
  std::function<void(std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RosterOutcome)>)> acknowledged;
  /// Raises the sequence agreed for this node (RosterKeeper::acknowledge).
  std::function<void(uint64_t, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RosterOutcome)>)> acknowledge;
  /// Catches a space up from its peers (Agreement::recover).
  std::function<void(const std::string&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(agree::Outcome)>)> recover;
  /// Runs a task once a wait has passed (Agreement::Schedule): the wait before a step that failed is tried again.
  agree::Agreement::Schedule schedule;
  /// Each step's deadline; a recovery's is agree::recovery_deadline() of it, the recovery's wait for adverts added.
  std::chrono::milliseconds deadline{std::chrono::seconds(10)};
  /// The wait before a failed step is tried again.
  std::chrono::milliseconds retry{std::chrono::seconds(1)};
  /// The space whose store is not wrapped: the roster space, which bootstraps on the founding and the local record.
  std::string bootstrap;
  /// Where the gate says what it holds back and why.
  std::optional<status::ScopedLogger> log;
};

/// Holds every served store back from voting until its space is named and acknowledged, and every one back after a
/// restore until each has recovered. Steps that fail (a read past its deadline, a minority side, a record that cannot
/// be written) are tried again after `retry`, for as long as the gate lives.
///
/// Thread-safe. Every port is called on the executor, one step at a time.
class DANNAN_API ServedGate {
 public:
  /// A space held back, and why.
  struct Refused {
    std::string space;
    std::string why;
  };

  /// Reads the record (ServedGatePorts::load).
  /// @throws std::invalid_argument when a port is empty or the deadline or retry is not positive.
  explicit ServedGate(ServedGatePorts ports);
  /// Stops the gate (stop()); a wrapped store outliving the gate votes no more.
  ~ServedGate();
  ServedGate(const ServedGate&) = delete;
  ServedGate& operator=(const ServedGate&) = delete;

  /// `store`, wrapped so it votes only once the gate lets `space` through; the bootstrap space's store itself. A
  /// space wrapped once the gate is started is named and acknowledged at once. Must not wait: called inside
  /// Agreement::serve().
  std::shared_ptr<agree::AcceptorStore> wrap(const std::string& space, std::shared_ptr<agree::AcceptorStore> store);
  /// Reads the agreed sequence and lets the spaces through, or finds a restore and recovers every space first.
  void start();
  /// Ends the gate's steps: none starts after it, and it returns once the one under way, if any, has ended, so its
  /// owner may then free what the ports reach (0.16.0, Node's stop order, row 2). Called from inside one of the gate's
  /// own steps it does not wait, and says so at error level. A second stop is harmless. Waits: for the step under way.
  void stop();
  /// Whether a store for `space` may vote while empty (FileStoreOptions::ready_if_empty): the record exists and does
  /// not name it, nor was ever restored. A restore found later still holds the store back until it has recovered.
  bool fresh(const std::string& space) const;
  /// The spaces held back now, for status.
  std::vector<Refused> refused() const;

  /// @cond PRIVATE
 private:
  struct Shared;
  std::shared_ptr<Shared> _shared;
  /// @endcond
};

}  // namespace dannan::placement
