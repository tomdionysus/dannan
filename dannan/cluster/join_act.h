//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/cluster.h"
#include "dannan/cluster/join.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/step_gate.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// The operator's act that makes this node ask the founding of the member at an address (the cluster
/// design, 4.4), whatever it asked before: the way out where its peers hold more than one. The joiner
/// does the asking. A node that has a founding does not leave it for another here. Thread-safe.
class DANNAN_API JoinAct {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    contract::Schedule schedule;
    /// The three outlive the act, and every run of it.
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    Joiner* joiner = nullptr;
    NodeId self;
    /// The peer in reach at an address; none where there is none.
    std::function<std::optional<NodeId>(const std::string& address)> find;
    /// The stores of an earlier version or founding this node holds, each named. May wait for the disk.
    std::function<std::vector<std::string>()> stores;
    /// Between one look at the list and the next.
    std::chrono::milliseconds every{1000};
  };

  explicit JoinAct(Ports ports);
  // Closes the gate if stop() was not called: no step queued before this ends reaches a port after.
  ~JoinAct();
  JoinAct(const JoinAct&) = delete;
  JoinAct& operator=(const JoinAct&) = delete;

  /// Answers once, on `executor`. `already_founded`, with how it came: this node is a member of that
  /// founding, by this act or before it. `not_known`: it asks, and goes on asking after the answer.
  void run(std::string address, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) const;
  /// Closes the act's steps, so no act begun reaches a port after it, and waits for a step under way, calling `waiting`
  /// first if there is one; an act it cuts short is answered that this node is stopping. From inside one of the act's
  /// steps it closes and does not wait, and says `inside`. Waits: for the step under way, if any.
  contract::StepGate::Stopped stop(const std::function<void()>& waiting = {});

 private:
  struct Run;
  Ports _ports;
  // Shared with every act begun, which may outlive this object: closed, it runs none of their steps. Held by
  // shared_ptr, not by value, because a Run outlives this act and a gate held here would leave it a dangling
  // reference; made here, shared only with this act's Runs, and stopped by this act.
  const std::shared_ptr<contract::StepGate> _steps = std::make_shared<contract::StepGate>();
};

}  // namespace dannan::cluster
