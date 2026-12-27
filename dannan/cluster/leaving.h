//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A member's own going (the design's 4.5, "Asked retire and stand-down"): it is marked leaving, it is
/// retired once it sits in no open formation, and it may stop once enough of those that stay hold that.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/change.h"
#include "dannan/cluster/cluster.h"
#include "dannan/contract/completion.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// One node's part. Thread-safe; nothing here waits for the disk. What the list shows is all it goes
/// by, so a member that was marked and started again goes on from there.
class DANNAN_API Leaving {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    NodeId self;
    uint64_t incarnation = 0;
    /// Both outlive this.
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    contract::Schedule schedule;
    ChainDriver::Call call;
    std::function<contract::HlcStamp()> stamp;
    /// Whether this node sits in no open formation, which only it can know. Never waits; called on the
    /// driver's strand and on the executor.
    std::function<bool()> free;
    /// Told once, on the executor: this node is retired, and those that stay hold the record. It may stop.
    std::function<void()> stood_down;
    /// Between one look and the next.
    std::chrono::milliseconds every{1000};
    /// How long one question may take.
    std::chrono::milliseconds round{1000};
    /// How long the `retired` record is given to be decided; the next look asks for it again.
    std::chrono::milliseconds within{10'000};
  };

  explicit Leaving(Ports ports);
  /// As stop().
  ~Leaving();
  Leaving(const Leaving&) = delete;
  Leaving& operator=(const Leaving&) = delete;

  void start();
  /// Asks and proposes nothing more. A leave() in hand still ends, with the driver.
  void stop();

  /// Cluster::leave: ends when the mark is decided, long before the node is retired. A node that is
  /// marked already is answered as one marked now, at the newest version. The cluster's only member is
  /// refused: nobody would be left to hold what it holds.
  void leave(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Recorded>> done) const;

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
