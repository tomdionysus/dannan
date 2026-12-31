//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The found act (TODO/2026-12-26-cluster-design.md, 4.4): run once, on one node, it makes that node
/// a cluster of one. It never runs by itself.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/change.h"
#include "dannan/cluster/cluster.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"
#include "dannan/contract/step_gate.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// Thread-safe. What the ports point at outlives every act begun.
class DANNAN_API FoundAct {
 public:
  struct Ports {
    /// Where the act's own steps run. `stores` may wait for the disk there.
    contract::Executor executor;
    contract::Schedule schedule;
    ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    crypto::Entropy* entropy = nullptr;
    /// The cluster time now.
    std::function<contract::HlcStamp()> stamp;
    /// This node as the first list shows it: its id, its incarnation, and what it runs.
    std::function<FoundedChange::First()> self;
    /// The settings the founding begins with. Where they cannot carry the fence the act refuses with
    /// `settings_unfit` and changes none of them.
    std::function<Settings()> settings;
    /// Whether this node has asked to join a founding.
    std::function<bool()> joining;
    /// The stores this node holds that are bound to a founding or come from an older version, each as a
    /// person knows it.
    std::function<std::vector<std::string>()> stores;
    /// The configured peers in reach now.
    std::function<std::vector<NodeId>()> peers;
  };

  explicit FoundAct(Ports ports);
  // Closes the gate if stop() was not called: no step queued before this ends reaches a port after.
  ~FoundAct();
  FoundAct(const FoundAct&) = delete;
  FoundAct& operator=(const FoundAct&) = delete;

  /// Operator::found_here. Where the deadline passes, the fault says whether anything was begun:
  /// `unavailable`, and this node is not founded by this act; or `timed_out` with `not_known`, and the
  /// node's own state says.
  void run(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) const;
  /// Closes the act's steps, so no act begun reaches a port after it, and waits for a step under way, calling `waiting`
  /// first if there is one; an act it cuts short is answered that this node is stopping. From inside one of the act's
  /// steps it closes and does not wait, and says `inside`. Waits: for the step under way, if any.
  contract::StepGate::Stopped stop(const std::function<void()>& waiting = {});

 private:
  struct Run;
  const Ports _ports;
  // Shared with every act begun, which may outlive this object: closed, it runs none of their steps. Held by
  // shared_ptr, not by value, because a Run outlives this act and a gate held here would leave it a dangling
  // reference; made here, shared only with this act's Runs, and stopped by this act.
  const std::shared_ptr<contract::StepGate> _steps = std::make_shared<contract::StepGate>();
};

}  // namespace dannan::cluster
