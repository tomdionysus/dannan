//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The operator's route, its asking half: what Dannan's tool and a host's own command ask a running
/// node with.

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "dannan/cluster/cluster.h"
#include "dannan/cluster/operator_desk.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/http/requester.h"

namespace dannan::cluster {

/// Believes only what the node signed. Where the act was sent and no answer so proven came back, the end
/// is not known (`timed_out`), whatever was said: a process that has taken the port must not be able to
/// say that nothing happened. Before that, the fault is `unavailable`, and nothing was started.
///
/// Thread-safe. What the ports point at outlives every act begun.
class DANNAN_API OperatorCaller final : public Operator {
 public:
  struct Ports {
    http::Requester* http = nullptr;
    const contract::TimeSource* time = nullptr;
    const crypto::Verifier* verifier = nullptr;
    /// Where the node answers, "http://127.0.0.1:<port>".
    std::string url;
    /// The node's key: its public half, and a signature made with it.
    Bytes public_key;
    std::function<Bytes(std::span<const uint8_t>)> sign;
  };

  explicit OperatorCaller(Ports ports);

  /// Every act the node will run, the hosts' own among them.
  void list(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<std::vector<ListedAct>>> done);

  void found_here(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) override;
  void found_again(FoundAgain act, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) override;
  void join(std::string address, bool leave_first, contract::Deadline deadline, contract::Executor executor,
            contract::Done<contract::Outcome<Found>> done) override;
  void declare_gone(NodeId member, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) override;
  void start_without_lost(const System& system, contract::Deadline deadline, contract::Executor executor,
                          contract::Done<contract::Outcome<Acted>> done) override;
  void declare_store_lost(const System& system, std::string directory, contract::Deadline deadline, contract::Executor executor,
                          contract::Done<contract::Outcome<Acted>> done) override;
  void end_hold(uint64_t hold_version, std::optional<NodeId> member, contract::Deadline deadline, contract::Executor executor,
                contract::Done<contract::Outcome<Acted>> done) override;
  void make_new(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) override;
  void keep_objects_for(std::chrono::seconds time, contract::Deadline deadline, contract::Executor executor,
                        contract::Done<contract::Outcome<Acted>> done) override;
  void stand_as_restored(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) override;
  void run_host_act(const System& system, std::string name, Bytes request, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<Bytes>> done) override;

 private:
  struct Core;
  std::shared_ptr<const Core> _core;
};

}  // namespace dannan::cluster
