//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Founding without a founder (0.16.0, TODO/ACTIVE.md "0.16.0: founding without a founder"): one
/// explicit act, on any node, chooses the cluster's genesis record, and every other node adopts it
/// from the roster while it runs.

#include <array>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/contract/step_gate.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/identity/random_id.h"
#include "dannan/net/codec.h"
#include "dannan/net/message.h"
#include "dannan/status/log.h"
#include "dannan/storage/file_system.h"

namespace dannan::agree {

/// Names a founding record: drawn at random by the act that proposes it, so nothing chooses by node id.
struct FoundingTag;
/// A founding record's id.
using FoundingId = identity::RandomId<FoundingTag>;

/// The cluster's founding record: what one founding act chose, kept by every node that holds it.
struct DANNAN_API Genesis {
  /// The slot count, fixed for the cluster's life.
  uint32_t slots = default_slots;
  /// The genesis set, sorted, no node twice: it serves a slot no acceptor has recorded, as version 0.
  std::vector<identity::NodeId> set;
  /// The node whose act proposed the record.
  identity::NodeId founder;
  /// The record's own id, drawn by that act.
  FoundingId id;
  /// Field by field.
  bool operator==(const Genesis&) const = default;
};

/// The record on the wire and on disk.
DANNAN_API net::Bytes encode_genesis(const Genesis& record);
/// @throws net::DecodeError for anything else, a set that is empty, unsorted or repeats a node included.
DANNAN_API Genesis decode_genesis(std::span<const uint8_t> bytes);
/// SHA-256 of the encoded record.
DANNAN_API std::array<uint8_t, 32> genesis_digest(const Genesis& record);
/// The agreement table's fingerprint once the record is adopted: over the whole record, its id
/// included, so two clusters founded apart over the same set differ.
DANNAN_API uint64_t table_fingerprint(const Genesis& record);
/// One line naming the record for logs and Status: its id, its founder, its set's size and its slots.
DANNAN_API std::string describe(const Genesis& record);

/// What every holder of a record advertises, of a fixed size (69 bytes) whatever the set's size, so it
/// never meets a record bound.
struct DANNAN_API GenesisAdvert {
  /// The record's slot count.
  uint32_t slots = 0;
  /// The record's id.
  FoundingId id;
  /// The record's founder.
  identity::NodeId founder;
  /// The record's digest (genesis_digest).
  std::array<uint8_t, 32> digest{};
  /// Field by field.
  bool operator==(const GenesisAdvert&) const = default;
};
/// The advert's key on a node's record.
inline constexpr const char* genesis_advert_key = "dannan.genesis";
/// The advert a holder of `record` publishes.
DANNAN_API GenesisAdvert advert_of(const Genesis& record);
/// The advert's value.
DANNAN_API net::Bytes encode_advert(const GenesisAdvert& advert);
/// Nothing for a value that is not one this build reads.
DANNAN_API std::optional<GenesisAdvert> decode_advert(std::span<const uint8_t> bytes);

/// A founding act's ballot: a counter, then the id of the record the act proposes.
struct DANNAN_API FoundingBallot {
  /// Raised above any ballot the act has heard.
  uint64_t counter = 0;
  /// The proposed record's id: two acts never share one.
  FoundingId id;
  /// Counter first.
  auto operator<=>(const FoundingBallot&) const = default;
};

/// The founding register as one node keeps it: its acceptor's promise and accepted record, and the
/// record it holds as the cluster's.
struct DANNAN_API FoundingState {
  /// The highest ballot promised.
  std::optional<FoundingBallot> promised;
  /// The record last accepted, and the ballot it was accepted at.
  std::optional<std::pair<FoundingBallot, Genesis>> accepted;
  /// The record this node holds as chosen: its own act's, or one adopted from another holder.
  std::optional<Genesis> adopted;
  /// Field by field.
  bool operator==(const FoundingState&) const = default;
};
/// The state on disk.
DANNAN_API net::Bytes encode_state(const FoundingState& state);
/// @throws net::DecodeError for anything else.
DANNAN_API FoundingState decode_state(std::span<const uint8_t> bytes);

/// Where a node keeps its founding register: durable before any answer that depends on it.
///
/// Waits: a durable write of a few hundred bytes, on the founding messages' handler; founding is
/// rare, and nothing else waits behind it.
class DANNAN_API FoundingStore {
 public:
  virtual ~FoundingStore() = default;
  /// What was kept; empty when nothing was.
  /// @throws std::runtime_error when what was kept cannot be read.
  virtual FoundingState load() = 0;
  /// Keeps `state` durably, replacing what was kept.
  /// @throws std::runtime_error when it cannot.
  virtual void keep(const FoundingState& state) = 0;
};

/// Kept in memory only: for a test, or a node with no state directory.
class DANNAN_API MemoryFoundingStore final : public FoundingStore {
 public:
  FoundingState load() override;
  void keep(const FoundingState& state) override;

 private:
  contract::Mutex _mutex;
  FoundingState _state DANNAN_GUARDED_BY(_mutex);
};

/// Kept in a file, replaced durably (identity::durable_replace_file): the node keeps it at
/// `<state>/agreement/genesis`.
class DANNAN_API FileFoundingStore final : public FoundingStore {
 public:
  /// `files` outlives this.
  FileFoundingStore(storage::FileSystem& files, std::filesystem::path path);
  FoundingState load() override;
  void keep(const FoundingState& state) override;

 private:
  storage::FileSystem& _files;
  std::filesystem::path _path;
};

/// What a founding act ended with.
struct DANNAN_API Founded {
  /// This node holds the cluster's record now: chosen by this act, or by another and adopted.
  bool founded = false;
  /// The record this node holds, founded or not (a second founding refused names it).
  std::optional<Genesis> record;
  /// The record held is the one this act proposed.
  bool chosen_here = false;
  /// The Status line: why it is not founded, or, founded with another act's record, whose it is.
  std::string why;
  /// Not founded: the nodes of the view that had not answered when it ended.
  std::vector<identity::NodeId> waiting;
};

/// The founding act and register of one node (the design in TODO/ACTIVE.md).
///
/// The act is a single-decree Paxos on one founding register that every node holds as an acceptor
/// from its first start. Its view V, the founder's active roster at the act, is carried in each
/// prepare and accept, and both phases need every node of V: an acceptor refuses a V that lacks a
/// node it counts active, so two acts are never chosen by disjoint quorums inside one connected
/// cluster. The cost is liveness only: the act waits on every node it counts active, naming the ones
/// that have not answered, until they answer or the roster drops them.
///
/// Every node that holds the record advertises it under genesis_advert_key; a node with none that
/// sees the advert fetches the record from any holder, checks it against the advert's digest, keeps
/// it and adopts it, with no restart and no window in which peers refuse each other.
///
/// Every call may be made from any thread; completions are posted to the executor the caller names.
class DANNAN_API Founding {
 public:
  /// What a node gives its Founding.
  struct Ports {
    /// Runs the act's steps and the retries' waits.
    boost::asio::any_io_executor executor;
    /// This node.
    identity::NodeId self;
    /// The slot count this node is configured with: a record with another is not adopted.
    uint32_t slots = default_slots;
    /// The configured genesis set, when there is one: such a node takes no part in founding.
    std::vector<identity::NodeId> configured;
    /// Calls a peer, as agreement does.
    Agreement::Call call;
    /// The active roster as this node reads it now, itself included.
    std::function<std::vector<identity::NodeId>()> active;
    /// Sets or withdraws this node's advert.
    Agreement::Publish publish;
    /// Every node's advert under a key.
    Agreement::Adverts adverts;
    /// A fresh record id for each act.
    std::function<FoundingId()> fresh;
    /// Told once, with the record this node now holds, before any answer of this node names it: the
    /// node adopts it into its agreement.
    std::function<void(const Genesis&)> adopted;
    /// Where the register is kept.
    std::shared_ptr<FoundingStore> store;
    /// The node's time: how long the act has waited.
    const contract::TimeSource* time = nullptr;
    /// Runs a task after a wait on the node's time (Agreement::Schedule); empty: a timer on the executor.
    Agreement::Schedule schedule;
    /// The node's logger for founding.
    std::optional<status::ScopedLogger> log;
    /// How long an attempt's call to one node may go unanswered before the act counts it as waiting.
    std::chrono::milliseconds round{1000};
  };

  /// Loads the kept register, and tells `adopted` of a record kept, before anything is served.
  /// @throws std::invalid_argument for a kept record whose slot count is not `ports.slots`, or one
  ///   held beside a configured genesis set that differs from its set; std::runtime_error when the
  ///   store cannot be read.
  explicit Founding(Ports ports);
  /// Ends the act in flight, not founded.
  ~Founding();
  /// Not copyable.
  Founding(const Founding&) = delete;
  /// Not copyable.
  Founding& operator=(const Founding&) = delete;

  /// Publishes the advert of a record kept; else adopts from any holder already advertising one.
  void start();
  /// Ends the act in flight, answered unfounded, and every fetch, its `then` told; answers nothing more. No step of
  /// this Founding (the act's, a fetch's, a retry's or a timer's) reaches a port after it returns (Node's stop order,
  /// row 8), except one it is called from inside, which goes on after: said as `inside`. serve() runs on its caller's
  /// thread, bounded by the caller's own stop. Waits: for a step under way, calling `waiting` first if there is one.
  contract::StepGate::Stopped stop(const std::function<void()>& waiting = {});

  /// Founds the cluster: chooses a record whose set is `set`, or this node's active roster when
  /// `set` is empty, unless a record is chosen already, which this node then adopts. Founded when
  /// this node holds the chosen record; a node that already holds one answers at once, refusing a
  /// `set` that is not the record's. Repeatable.
  /// @param deadline the whole act's: past it, it ends not founded, naming what it waits on.
  void found(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Founded)> done);

  /// The record this node holds; nothing before it holds one.
  std::optional<Genesis> record() const;
  /// The Status line: the record held, the act under way and what it waits on, or two foundings met.
  std::string status() const;

  /// Serves a founding request from `from` (found_prepare, found_accept, found_fetch): `answer` is
  /// told once, on this Founding's executor or at once.
  void serve(const identity::NodeId& from, const net::Message& request, std::function<void(net::Message)> answer);
  /// A peer's advert changed: a node holding no record adopts from a holder.
  void heard();
  /// Fetches the record from `from` and adopts it, for a request naming a table this node does not
  /// have; `then` is told once either way, on this Founding's executor.
  void fetch_from(const identity::NodeId& from, std::function<void()> then);
  /// The handshake's check of a peer's adverts, its genesis_advert_key and its table fingerprint
  /// (Agreement::table_advert): empty to admit, else why not. Refused: a peer whose record and this
  /// node's both exist and differ, or whose slot count differs; and, where either side has a
  /// configured genesis set, a peer whose table fingerprint differs from this node's. A peer with no
  /// record and no configured set (fingerprint of the slots and no set) is admitted, to adopt.
  std::string admit(std::optional<std::span<const uint8_t>> peer_genesis, std::optional<uint64_t> peer_table) const;
  /// This node's table fingerprint now: of the configured set, of the record held, or of the slots
  /// and no set.
  uint64_t table() const;

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::agree
