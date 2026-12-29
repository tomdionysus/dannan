//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// What this node's host declared it runs, brought into the list after a start (the cluster design, 4.1
// and 4.11). A founding or a join carries the declaration itself; this is for a declaration that has
// changed since.
//
#pragma once

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>

#include "dannan/cluster/chain_driver.h"
#include "dannan/cluster/chain_member.h"
#include "dannan/cluster/list.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// `systems` as a record carries them: the incarnation is 1, and each one's capabilities are in order and
/// named once, so that the same declaration written in another order changes nothing. Throws
/// std::invalid_argument for a system without a name, one declared twice, or one no record could carry.
DANNAN_API std::vector<SystemFields> declared(std::vector<SystemFields> systems);

/// One node's part. Thread-safe; nothing here waits for the disk. Each system is proposed until the list
/// has shown it as declared once, and is then let be: what changes it afterwards is not undone. A system
/// the list shows and the declaration lacks is left as it is.
class DANNAN_API Declaring {
 public:
  struct Ports {
    boost::asio::any_io_executor executor;
    NodeId self;
    /// Both outlive this.
    const ChainMember* member = nullptr;
    ChainDriver* driver = nullptr;
    contract::Schedule schedule;
    std::function<contract::HlcStamp()> stamp;
    /// As declared() gives them.
    std::vector<SystemFields> systems;
    /// Between one look and the next.
    std::chrono::milliseconds every{1000};
    /// How long a record is given to be decided; the next look asks for it again.
    std::chrono::milliseconds within{10'000};
  };

  explicit Declaring(Ports ports);
  /// As stop().
  ~Declaring();
  Declaring(const Declaring&) = delete;
  Declaring& operator=(const Declaring&) = delete;

  void start();
  /// Proposes nothing more.
  void stop();

 private:
  struct Core;
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::cluster
