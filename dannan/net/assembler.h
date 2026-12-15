//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>

#include "dannan/export.h"
#include "dannan/net/channel.h"
#include "dannan/net/message.h"
#include "dannan/sched/buffer_pool.h"
#include "dannan/sched/retained_memory.h"

namespace dannan::net {

// Reassembles one session's incoming fragments into messages, with bounds
// beyond the per-message one: how many messages may be incomplete at once,
// and how many bytes they may hold together. A message whose first fragment
// tells its total (wire 4) is joined as it arrives into one buffer of that
// total, which counts against the incomplete budget from its first fragment;
// what arrives is held to it. A message of more than one fragment with no told
// total (wire 3) is joined a fragment at a time by join_some() once its last
// arrives, so its reader may serve other work between pieces; it counts against
// the incomplete budget until it is whole. Every fragment's bytes are
// charged to the node's retained-memory ledger as reassembly, as `owner` (a
// data lane's apart from the control lane's, 0.14.0); the leases travel with
// the finished message. A fragment that breaks a rule throws FrameRefused and
// the session ends. Single owner: the session's reader.
class DANNAN_API MessageAssembler {
 public:
  // Throws std::invalid_argument for a zero bound. `memory` may be null. `buffers`, if given, is
  // where a joined message comes from and where its fragments go back.
  MessageAssembler(size_t max_incomplete_messages, size_t max_incomplete_bytes, size_t max_message_bytes, sched::RetainedMemoryLedger* memory = nullptr,
                   std::shared_ptr<sched::BufferPool> buffers = {}, sched::MemoryOwner owner = sched::MemoryOwner::rpc_frame);

  // Takes the ledger's lease for `fragment` ahead of push(), which then charges it (0.14.0): a
  // reader that cannot have the memory now waits rather than ending its session. False when the
  // ledger cannot hold it now: `retry` is then called once, from any thread, when memory is
  // released, and the reader asks again. True with no ledger, or with a lease already taken.
  // Throws FrameRefused for what the ledger could never hold for this lane, or once it stops.
  bool reserve(const WireFragment& fragment, std::function<void()> retry);
  // The finished message when `fragment` was its last, else empty. Charges the lease reserve()
  // took, or, without one, takes it now and throws FrameRefused when the ledger cannot hold it.
  // A last fragment of an untold message of more than one leaves it to join_some().
  std::optional<Frame> push(WireFragment fragment);
  // Whether a message waits to be joined.
  bool joining() const noexcept { return !_joining.empty(); }
  // The request whose message join_some() goes on with next, if any.
  std::optional<uint64_t> joining_id() const noexcept { return _joining.empty() ? std::nullopt : std::optional<uint64_t>(_joining.front().request_id); }
  // Copies one fragment of the oldest message waiting into its whole, letting the fragment go: the
  // message once whole, else empty. Empty when none waits.
  std::optional<Frame> join_some();
  // A promotion of an incomplete message, or one waiting to be joined, to a more urgent class.
  void promote(uint64_t request_id, sched::FrameType frame);
  // Drops an incomplete message, or one waiting to be joined (its sender cancelled it).
  void discard(uint64_t request_id);
  // Drops every incomplete message, every one waiting to be joined, and the memory they hold.
  void clear();

  size_t incomplete_messages() const noexcept { return _partial.size() + _joining.size(); }
  size_t incomplete_bytes() const noexcept { return _partial_bytes; }

 private:
  struct Partial {
    sched::FrameType frame = sched::FrameType::control;
    MessageType type{};
    // Untold (wire 3): the fragments as they came, joined once when the last arrives, since
    // growing one buffer would leave it up to twice the size.
    std::vector<Bytes> pieces;
    // What has arrived.
    size_t size = 0;
    MemoryHold memory;
    // Told (wire 4): the whole size, and the one buffer each piece is copied into as it arrives.
    std::optional<uint64_t> total{};
    Bytes joined{};
    // What the message holds of the incomplete budget: its told total, else what has arrived.
    size_t held() const noexcept { return total ? static_cast<size_t>(*total) : size; }
  };

  // The class a fragment's bytes are charged at: its message's, raised by any promotion.
  sched::FrameType charged_class(const WireFragment& fragment) const;
  static uint64_t charged_bytes(size_t payload) noexcept { return payload + sizeof(sched::RetainedMemoryLedger::Lease); }
  void charge(MemoryHold& memory, sched::FrameType frame, size_t bytes);

  // An untold message whose last fragment has come, joined a piece at a time into `whole`.
  struct Joining {
    uint64_t request_id = 0;
    Partial partial;
    Bytes whole{};
    size_t next = 0;
  };

  std::map<uint64_t, Partial> _partial;
  std::deque<Joining> _joining;
  size_t _partial_bytes = 0;
  const size_t _max_messages;
  const size_t _max_bytes;
  const size_t _max_message;
  sched::RetainedMemoryLedger* _memory;
  std::shared_ptr<sched::BufferPool> _buffers;
  const sched::MemoryOwner _owner;
  // The lease reserve() took for the next fragment pushed.
  std::optional<sched::RetainedMemoryLedger::Lease> _reserved;
};

// The more urgent of two frame classes.
constexpr sched::FrameType more_urgent(sched::FrameType a, sched::FrameType b) noexcept { return sched::frame_priority(a) <= sched::frame_priority(b) ? a : b; }

}  // namespace dannan::net
