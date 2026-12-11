//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/membership/node_record.h"
#include "dannan/net/client.h"
#include "dannan/storage/file_system.h"

namespace dannan::reach {

// Whether peers can connect to this node: configured, or decided by
// dial-back (`automatic`).
enum class Inbound : uint8_t { yes, no, automatic };

struct DANNAN_API InboundState {
  Inbound mode = Inbound::automatic;
  bool capable = true;
  // configured, default, persisted, or probe:<peer id>.
  std::string source;
  uint64_t decided_unix_ms = 0;
  uint64_t last_probe_unix_ms = 0;
  std::string last_probe_peer;
  std::string last_probe_error;
  unsigned consecutive_failures = 0;
};

// What a dial-back's answer did, and when to ask again.
struct DANNAN_API ProbeVerdict {
  bool changed = false;
  std::chrono::milliseconds next_probe{};
  // Why the answer could not be persisted; it still holds in memory, and a
  // probe decides again after a restart.
  std::string persist_error;
};

// The answer to "can peers connect to me?". A configured value is final.
// `automatic` starts from the persisted answer, so a restart does not look
// like a join or a leave, else as capable until a dial-back says otherwise.
// The evidence is a peer reporting whether a fresh connection to this
// node's advertised endpoint completed a handshake. Sticky: capable to
// incapable takes two failures in a row, back takes one success. Persisted
// under the state path as connectivity/inbound.bin (DNNINB01).
// Thread-safe; waits on the file when it persists.
class DANNAN_API InboundResolver {
 public:
  static constexpr std::chrono::milliseconds confirm_after{5000};

  /// `files` outlives the resolver.
  InboundResolver(Inbound mode, storage::FileSystem& files, std::filesystem::path state, const contract::WallClock* wall,
                  std::chrono::milliseconds reprobe_while_capable = std::chrono::hours(1),
                  std::chrono::milliseconds reprobe_while_incapable = std::chrono::minutes(10), std::chrono::milliseconds confirm = confirm_after);

  bool capable() const;
  InboundState state() const;
  // A peer's answer to this node's dial-back request. Nothing changes for a
  // configured mode.
  ProbeVerdict observe_probe(const identity::NodeId& peer, bool reachable, const std::string& error);
  // Why what was persisted could not be read; empty if it could, or was not there.
  const std::string& load_error() const noexcept { return _load_error; }

 private:
  void persist(const InboundState& state);

  storage::FileSystem& _files;
  const std::filesystem::path _path;
  const contract::WallClock* const _wall;
  const std::chrono::milliseconds _reprobe_capable;
  const std::chrono::milliseconds _reprobe_incapable;
  const std::chrono::milliseconds _confirm;
  std::string _load_error;
  mutable contract::Mutex _mutex;
  InboundState _state DANNAN_GUARDED_BY(_mutex);
  // Orders writes of the file; guards nothing else.
  contract::IoMutex _persist_mutex;
};

// Why, in the operator's terms, a node that takes no inbound connection could be reached by
// nobody (it founds the cluster, or its every bootstrap peer is known to take none either); or
// nothing when it could be. The node warns of it, and refuses to start only when told to
// (NodeConfig::refuse_unreachable_cluster, 0.13.0, the audit).
DANNAN_API std::optional<std::string> impossible_cluster(Inbound mode, const std::vector<net::Endpoint>& bootstrap,
                                                         const std::vector<membership::NodeRecord>& known, const identity::NodeId& self);
// As impossible_cluster(), thrown as std::runtime_error.
DANNAN_API void refuse_impossible_cluster(Inbound mode, const std::vector<net::Endpoint>& bootstrap, const std::vector<membership::NodeRecord>& known,
                                          const identity::NodeId& self);

}  // namespace dannan::reach
