//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The operator's route, its serving half (TODO/2026-12-26-cluster-design.md, 3.12), with no transport
/// in it: who may ask, what each act is, and how an answer is proven.
///
/// A caller is the operator when it can read the node's key. It is given a challenge, good once and
/// for a short time, and signs with that key the whole of what it asks: the node, the challenge, the
/// act, the request's bytes and the deadline. A signature is therefore good for that one act and no
/// other. The node signs its answer with the same key, over the same challenge, so that a process
/// which has taken a stopped node's port cannot pass off an answer of its own. The two are signed
/// under different labels, so neither can stand for the other.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/cluster.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/step_gate.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// What a caller is given first.
struct OperatorGreeting {
  NodeId node;
  Bytes challenge;
  bool operator==(const OperatorGreeting&) const = default;
};

/// One act asked for.
struct OperatorAsk {
  Bytes challenge;
  /// Whose act it is. Empty: Dannan's own.
  System system;
  std::string act;
  Bytes request;
  contract::Deadline deadline{0};
  /// Over operator_ask_text().
  Bytes signature;
  bool operator==(const OperatorAsk&) const = default;
};

/// Its answer.
struct OperatorReply {
  contract::Fault fault = contract::Fault::none;
  std::string message;
  Bytes value;
  /// Over operator_reply_text().
  Bytes signature;
  bool operator==(const OperatorReply&) const = default;
};

/// An act as the node lists it.
struct ListedAct {
  System system;
  std::string name;
  std::string about;
  bool operator==(const ListedAct&) const = default;
};

/// Dannan's own act that lists every act the node will run, as encode_listed_acts() writes them.
inline constexpr const char* list_acts = "acts";

/// What a caller signs, and what the node signs.
DANNAN_API Bytes operator_ask_text(const NodeId& node, const OperatorAsk& ask);
DANNAN_API Bytes operator_reply_text(const NodeId& node, std::span<const uint8_t> challenge, const OperatorReply& reply);

/// The wire forms. Each decode throws net::DecodeError for bytes that are not one.
DANNAN_API Bytes encode_operator_greeting(const OperatorGreeting& greeting);
DANNAN_API OperatorGreeting decode_operator_greeting(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_operator_ask(const OperatorAsk& ask);
DANNAN_API OperatorAsk decode_operator_ask(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_operator_reply(const OperatorReply& reply);
DANNAN_API OperatorReply decode_operator_reply(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_listed_acts(const std::vector<ListedAct>& acts);
DANNAN_API std::vector<ListedAct> decode_listed_acts(std::span<const uint8_t> bytes);

/// Thread-safe. A copy is the same desk. What the ports point at outlives the desk and every act begun.
class DANNAN_API OperatorDesk {
 public:
  struct Ports {
    contract::Schedule schedule;
    const contract::TimeSource* time = nullptr;
    crypto::Entropy* entropy = nullptr;
    const crypto::Mac* mac = nullptr;
    const crypto::Verifier* verifier = nullptr;
    NodeId node;
    /// The node's key: its public half, and a signature made with it.
    Bytes public_key;
    std::function<Bytes(std::span<const uint8_t>)> sign;
    /// How long a challenge is good for.
    std::chrono::milliseconds challenge_life{30000};
  };

  explicit OperatorDesk(Ports ports);

  /// Never waits, and keeps nothing: a caller that only asks for challenges costs no memory.
  OperatorGreeting greet();

  /// Checks who asks, then runs the act on its own executor. The answer is posted to `executor`, a
  /// refusal's too. An act past the ask's deadline is answered `timed_out`, and may yet happen.
  void serve(OperatorAsk ask, contract::Executor executor, contract::Done<OperatorReply> done);

  /// Cluster::operator_acts, and how the root adds Dannan's own acts (`system` empty).
  /// @throws std::invalid_argument for an act with no name or nothing to run, or Dannan's own `acts`.
  contract::Cancel add(const System& system, std::vector<OperatorAct> acts, contract::Executor executor);

  /// Closes the desk: no act's step begins after it, and no answer is signed after it, so nothing reaches what the
  /// ports point at; a step under way is waited for, `waiting` called first. A step refused answers its caller
  /// `unavailable`, unsigned: the node's key is not entered. The owner calls it; a copy's end closes nothing, as a copy
  /// is the same desk. Returns `inside` without waiting when called from inside one of the desk's own steps.
  contract::StepGate::Stopped stop(const std::function<void()>& waiting = {});

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
