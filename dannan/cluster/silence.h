//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Members that are no longer heard (the design's 4.5): marked silent by a deciding half that agrees,
/// retired once the notice time has run, and brought back by nobody but themselves.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/change.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// "Have you heard this seat within the list's `dead_after`?"
struct DANNAN_API SilenceAsk {
  RecordHash founding;
  NodeId node;
  uint64_t incarnation = 0;
  bool operator==(const SilenceAsk&) const = default;
};

struct DANNAN_API SilenceAnswer {
  enum class Said : uint8_t {
    heard = 1,
    not_heard,
    /// The answerer has not watched that seat for so long, or its list does not show it.
    cannot_say,
  };
  Said said = Said::cannot_say;
  /// For `not_heard`: how long.
  std::chrono::milliseconds silent{0};
  bool operator==(const SilenceAnswer&) const = default;
};

/// Every decode refuses what is cut short, what is left over and what it does not know, with
/// net::DecodeError.
DANNAN_API Bytes encode_silence_ask(const SilenceAsk& ask);
DANNAN_API SilenceAsk decode_silence_ask(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_silence_answer(const SilenceAnswer& answer);
DANNAN_API SilenceAnswer decode_silence_answer(std::span<const uint8_t> bytes);

/// One node's part. All times are its own elapsed time. Thread-safe; nothing here waits for the disk.
class DANNAN_API SilenceWatch {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    NodeId self;
    /// The three outlive the watch.
    const contract::TimeSource* time = nullptr;
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    contract::Schedule schedule;
    ChainDriver::Call call;
    std::function<contract::HlcStamp()> stamp;
    /// Between one look and the next.
    std::chrono::milliseconds every{1000};
    /// How long one question may take.
    std::chrono::milliseconds round{1000};
    /// How long a record is given to be decided; the next look asks for it again.
    std::chrono::milliseconds within{10'000};
  };

  explicit SilenceWatch(Ports ports);
  /// As stop().
  ~SilenceWatch();
  SilenceWatch(const SilenceWatch&) = delete;
  SilenceWatch& operator=(const SilenceWatch&) = delete;

  void start();
  /// Asks and proposes nothing more.
  void stop();

  /// `node` itself sent this node something: the driver's `heard`.
  void heard(const NodeId& node);
  /// Answers `chain_silence`: the answer's payload, or none for a message this build does not read.
  std::optional<Bytes> serve(std::span<const uint8_t> payload);

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
