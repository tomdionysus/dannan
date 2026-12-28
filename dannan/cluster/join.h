//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A new node's coming into a cluster's list (the design's 4.4): what it asks a member, the member's
/// answer, and the node's own part, which asks one founding at a time and remembers which.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/change.h"
#include "dannan/cluster/reason.h"
#include "dannan/export.h"
#include "dannan/storage/file_system.h"

namespace dannan::cluster {

/// "Have me decided a member of this founding."
struct DANNAN_API JoinAsk {
  uint32_t contract = contract_version;
  RecordHash founding;
  /// The asker itself: a member asks for no other. Where the list shows it with another mark, this asks
  /// for that member's next incarnation, and must name one above the one shown.
  JoinedChange joined;
  /// How long the asker waits.
  std::chrono::milliseconds within{0};
  bool operator==(const JoinAsk&) const = default;
};

struct DANNAN_API JoinAnswer {
  enum class Said : uint8_t {
    /// The list shows the asker, at `version` and since.
    member = 1,
    /// For `refusal`: nothing was made.
    refused,
    /// The record was proposed and its end is not known. Asking again is safe.
    not_known,
  };
  Said said = Said::not_known;
  uint64_t version = 0;
  Refusal refusal;
  bool operator==(const JoinAnswer&) const = default;
};

/// Every decode refuses what is cut short, what is left over and what it does not know, with
/// net::DecodeError. An ask of another contract version is read as far as that version, no further.
DANNAN_API Bytes encode_join_ask(const JoinAsk& ask);
DANNAN_API JoinAsk decode_join_ask(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_join_answer(const JoinAnswer& answer);
DANNAN_API JoinAnswer decode_join_answer(std::span<const uint8_t> bytes);

/// A member's part: judges an ask and has the `joined` record decided. Thread-safe; it keeps nothing.
class DANNAN_API JoinDesk {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    NodeId self;
    /// Both outlive the desk, and every ask it has in hand.
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    std::function<contract::HlcStamp()> stamp;
    /// The longest an ask is worked on, whatever it says.
    std::chrono::milliseconds most{30'000};
  };

  explicit JoinDesk(Ports ports);

  /// Answers `chain_join` from `from`: the answer's payload, or none for a message this build does not
  /// read. Told once, on the executor or on the caller's thread.
  void serve(const NodeId& from, std::span<const uint8_t> payload, std::function<void(std::optional<Bytes>)> answer) const;

 private:
  Ports _ports;
};

/// A new node's part. While the node holds no chain, it asks its peers which founding they hold; it
/// writes the one it will ask on its disk before it asks, so that a restart does not make it ask
/// another; it asks a member of it, and fetches the chain. It never founds. Where its peers hold more
/// than one founding it asks none of them: an operator says which.
///
/// A member that was retired as silent comes back in the same way, by itself, under the incarnation after
/// the one it was retired with. One that stood down comes back only by an operator's word.
///
/// A member whose disk lost its chain finds itself in the list it fetches, under another disk's mark
/// (ChainView::seated): it asks for the next incarnation, and takes no part until it has it.
class DANNAN_API Joiner {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    contract::Schedule schedule;
    /// The three outlive the joiner.
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    storage::FileSystem* files = nullptr;
    /// Where the founding asked is kept. Its directory exists.
    storage::Path file;
    ChainDriver::Call call;
    std::function<FoundedChange::First()> self;
    /// The configured peers in reach.
    std::function<std::vector<NodeId>()> peers;
    /// The stores of an earlier version this node holds, each named: where there are any it asks nobody (the
    /// design's 4.9), and says so with the one remedy that applies. May wait for the disk.
    std::function<std::vector<std::string>()> older;
    /// The founding whose list this node held and has lost (ChainLog::lost). Only with it is its operator
    /// told to remove anything.
    std::optional<RecordHash> lost;
    /// Why it is not joined, for an operator; told on the strand, and again only when it changes.
    std::function<void(const std::string&)> held_up;
    /// Between one round of asking and the next.
    std::chrono::milliseconds every{1000};
    /// How long a member is given to have the record decided.
    std::chrono::milliseconds within{10'000};
  };

  /// Reads the founding asked before, if one was. Waits for the disk.
  /// @throws std::runtime_error where the file cannot be read, or is not one.
  explicit Joiner(Ports ports);
  /// As stop().
  ~Joiner();
  Joiner(const Joiner&) = delete;
  Joiner& operator=(const Joiner&) = delete;

  /// Begins, where this node is not in a list it holds; it ends by itself when it is.
  void start();
  /// Asks `founding` from here on, whatever was asked before or not chosen: an operator's word. `done` is
  /// told, on `executor`, whether this node's disk kept it. A node that holds a chain keeps nothing new,
  /// and is answered so: a member stays as it is, and one that stood down asks to come back, until it has
  /// or this process ends. Not told after a stop.
  void join(const RecordHash& founding, contract::Executor executor, std::function<void(bool kept)> done);
  /// The list this node holds has changed: it may show this node retired. Never waits.
  void moved();
  /// Asks nothing more. It waits for what runs on the strand, and is not to be called there.
  void stop();

  /// The founding this node has asked to join, now or before a restart. Never waits for the disk.
  std::optional<RecordHash> asked() const;

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
