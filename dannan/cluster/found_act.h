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
#include <string>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/change.h"
#include "dannan/cluster/cluster.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"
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

  /// Operator::found_here. Where the deadline passes, the fault says whether anything was begun:
  /// `unavailable`, and this node is not founded by this act; or `timed_out` with `not_known`, and the
  /// node's own state says.
  void run(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) const;

 private:
  struct Run;
  const Ports _ports;
};

}  // namespace dannan::cluster
