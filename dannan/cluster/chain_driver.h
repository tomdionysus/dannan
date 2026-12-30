//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What moves one node's chain: the question asked of every member at each heartbeat, the answers
/// to the others' messages, and the attempts to have a change chosen (the design's 4.1 and 4.6).

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/cluster/chain_member.h"
#include "dannan/contract/completion.h"
#include "dannan/export.h"
#include "dannan/net/routes.h"

namespace dannan::cluster {

/// What came of a change asked for.
struct DANNAN_API ChangeCame {
  enum class How : uint8_t {
    /// It is the record at `version`.
    chosen = 1,
    /// The list no longer calls for it, at `version`: nothing was made.
    not_called_for,
    /// No deciding half of the list at `version` answered in the time given and may vote; `silent`
    /// did not answer, or may not: a member whose disk lost the chain answers, and has no vote.
    no_majority,
    /// A deciding half answered and may vote, but the time ran out first.
    timed_out,
    /// This node may not propose: it is no member, or holds a record it cannot read.
    may_not_propose,
    /// The change wanted would not read back from its record (encode_change): nothing was made.
    not_a_change,
    /// With this setting a lease could outlast the guard (Settings::fence_holds), or the fence time would
    /// be nought: nothing was made.
    breaks_the_fence,
    /// The driver was stopped.
    stopped,
  };
  How how = How::stopped;
  uint64_t version = 0;
  /// Not `chosen`, but a record of it was sent to be accepted: it may yet be chosen, by whoever
  /// completes that step.
  bool may_yet_be = false;
  std::vector<NodeId> silent;
};

/// Every call may be made from any thread; completions are posted to the executor the caller names.
/// The member's disk is waited for on the driver's own strand, never on the caller's thread.
class DANNAN_API ChainDriver {
 public:
  /// Calls a node: its answer's payload, or none and why. Told once, on any thread.
  using Call = std::function<void(const NodeId& to, net::MessageType type, Bytes payload, std::chrono::milliseconds deadline,
                                  std::function<void(std::optional<Bytes>, std::string why)> done)>;
  /// The change wanted, over the chain as it stands, asked again for each new version: none when the
  /// list no longer calls for it. Called on the driver's strand; it waits for nothing.
  using Wanted = std::function<std::optional<StampedChange>(const ChainView&)>;

  struct Ports {
    boost::asio::any_io_executor executor;
    NodeId self;
    /// Outlives the driver, and is changed by no other while it runs; its view is anyone's to read.
    ChainMember* member = nullptr;
    contract::Schedule schedule;
    Call call;
    /// A number at random below the one given: the wait before an outrun proposer tries again, so
    /// that two do not outrun each other for ever.
    std::function<uint64_t(uint64_t)> random;
    /// Told on the strand when the view is newer, always of the newest.
    std::function<void(std::shared_ptr<const ChainView>)> moved;
    /// Told on the strand of a member whose chain differs from this node's: for an operator.
    std::function<void(const NodeId&)> differs;
    /// Told on the strand of a node that itself asked or answered.
    std::function<void(const NodeId&)> heard{};
    /// Told on the strand when this node gains the fence's lease and when it is seen to have lost it, at
    /// the next heartbeat at the latest. Whoever keeps a vote asks ChainMember::leased_until() instead.
    std::function<void(bool)> leased{};
    /// How long one call may take.
    std::chrono::milliseconds round{1000};
  };

  explicit ChainDriver(Ports ports);
  /// As stop().
  ~ChainDriver();
  ChainDriver(const ChainDriver&) = delete;
  ChainDriver& operator=(const ChainDriver&) = delete;

  /// Asks every member at once, and from then on at each heartbeat the list sets; while no list is
  /// held it asks and waits for nothing.
  void start();
  /// Ends every change in hand as `stopped`, and answers and asks nothing more. It waits for what runs
  /// on the strand; the member is not used after it returns. Not to be called on the strand: not
  /// from `moved`, `differs`, `heard`, `leased`, a Wanted or an answer to serve().
  void stop();

  /// Answers `chain_step` or `chain_question` from `from`: the answer's payload, or none for a
  /// message this build does not read. A node found to be ahead of this one is asked in its turn.
  void serve(const NodeId& from, net::MessageType type, Bytes payload, std::function<void(std::optional<Bytes>)> answer);

  /// Has `wanted` chosen as the next record. It waits out the pacing, completes any step found half
  /// done, and proposes again on top of whatever is chosen before it, until `deadline`. It knows its
  /// own record however it learns of it, from its own attempt or from one who completed it, so a
  /// change is never made twice.
  void change(Wanted wanted, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(ChangeCame)> done);

  /// Asks `node` for the chain of `founding`, part after part, until this node holds what `node`
  /// does: how a node that holds nothing comes to hold the chain. Ends with what came last.
  void fetch(const NodeId& node, const RecordHash& founding, boost::asio::any_io_executor executor, std::function<void(std::optional<Learnt>)> done);

  /// Has this node, which holds nothing, hold `record` as record 1: it founds. Ends with `learnt`, or
  /// with `other_founding` where it holds a chain already, however shortly before it came to; none
  /// where the driver was stopped.
  void found(Bytes record, boost::asio::any_io_executor executor, std::function<void(std::optional<Learnt>)> done);
  /// Asks each of `nodes` which founding it holds, one round at the most, and learns nothing else.
  /// Told of those that answered and hold one.
  void foundings(std::vector<NodeId> nodes, boost::asio::any_io_executor executor, std::function<void(std::map<NodeId, RecordHash>)> done);

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
