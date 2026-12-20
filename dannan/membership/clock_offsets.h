//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"

// Each peer's clock offset, from clock probes on the heartbeat (TODO/2026-11-20-stack-plan.md,
// item 6), and the rule that takes this node out of bounds. A probe is NTP's: sent at t0 on this
// node's wall, answered at t1 on the peer's, back at t3 on this node's; the offset is t1 less the
// midpoint of t0 and t3. Of a peer's recent probes the one with the shortest round trip is
// believed, as NTP's clock filter does: its offset is the least bent by an asymmetric path.
// A probe was measured with this node's clock as it then was, so one older than the lifetime is
// not believed (0.16.0): a clock mended while its peers are silent is judged again by fresh probes,
// not held out by old ones. Thread-safe.
namespace dannan::membership {

class DANNAN_API ClockOffsets {
 public:
  // How many recent probes are kept per peer.
  static constexpr size_t window = 8;

  // `time` dates each probe (monotonic); a probe older than `lifetime` is not believed.
  ClockOffsets(const contract::TimeSource& time, std::chrono::milliseconds lifetime) : _time(time), _lifetime(lifetime) {}

  // The offset believed and how long ago its probe came back.
  struct Measured {
    std::chrono::milliseconds offset{};
    std::chrono::milliseconds age{};
  };

  // A probe's three times, in Unix milliseconds. One whose round trip is negative (t3 before t0:
  // this node's wall stepped back between) is not kept.
  void record(const identity::NodeId& peer, uint64_t sent, uint64_t answered, uint64_t returned);
  // Positive: the peer's clock is ahead of this node's. Nothing before a probe has come back.
  // Nothing too when every probe kept is past the lifetime.
  std::optional<std::chrono::milliseconds> offset(const identity::NodeId& peer) const;
  // The same, with its age.
  std::optional<Measured> measured(const identity::NodeId& peer) const;
  void forget(const identity::NodeId& peer);
  // Forgets every peer not in `peers`.
  void retain(const std::set<identity::NodeId>& peers);

  // Whether this node's clock is out of bounds: its offset is past `bound` against more than half
  // of `roster`, itself counted at zero and a peer with no probe believed counted as within. One or two
  // nodes can never reach that majority against themselves, so they are never out by this rule.
  bool out_of_bounds(const identity::NodeId& self, const std::set<identity::NodeId>& roster, std::chrono::milliseconds bound) const;

 private:
  struct Sample {
    int64_t offset_ms;
    uint64_t rtt_ms;
    contract::TimePoint at;
  };
  const contract::TimeSource& _time;
  const std::chrono::milliseconds _lifetime;
  mutable contract::Mutex _mutex;
  std::map<identity::NodeId, std::deque<Sample>> _samples DANNAN_GUARDED_BY(_mutex);
};

// The clock probe on the wire (net::message::clock_probe and its reply): the request carries the
// sender's wall at sending, eight bytes big-endian; the answer echoes it and adds the answerer's
// wall at answering. Each decoder throws net::DecodeError for anything else.
DANNAN_API net::Bytes encode_probe(uint64_t sent);
DANNAN_API uint64_t decode_probe(std::span<const uint8_t> payload);
struct DANNAN_API ProbeAnswer {
  uint64_t sent = 0;
  uint64_t answered = 0;
};
DANNAN_API net::Bytes encode_answer(const ProbeAnswer& answer);
DANNAN_API ProbeAnswer decode_answer(std::span<const uint8_t> payload);

}  // namespace dannan::membership
