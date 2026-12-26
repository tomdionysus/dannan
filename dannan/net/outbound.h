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
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/export.h"
#include "dannan/net/message.h"
#include "dannan/sched/buffer_pool.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/sched/shares.h"

namespace dannan::net {

// Per-session limits, protocol 23's. A pipelining caller sizes its window
// against them; the queue binds first, since the writer drains it as it goes.
inline constexpr size_t max_pending_replies = 512;
inline constexpr size_t max_outbound_messages = 256;
inline constexpr size_t max_outbound_bytes = 128ull * 1024 * 1024;
// A message this small (a ping, membership, account or session gossip) may
// use a reserve larger ones cannot, so no number of large messages crowds a
// small one out.
inline constexpr size_t small_message = 64 * 1024;
inline constexpr size_t small_reserve_messages = 32;
inline constexpr size_t small_reserve_bytes = 8ull * 1024 * 1024;
// Substitutes for refused replies may pass the queue's own limit, one per
// reply a caller can be awaiting; beyond that the session closes, which
// answers every caller on it.
inline constexpr size_t max_outbound_with_refusals = max_outbound_messages + max_pending_replies;

// One session's outbound bounds (0.13.0, the audit: the caller's, through SessionLimits; the
// constants above are the defaults).
struct DANNAN_API OutboundLimits {
  // Calls awaiting their replies at once.
  size_t max_pending_replies = net::max_pending_replies;
  // Messages and bytes queued.
  size_t max_messages = max_outbound_messages;
  size_t max_bytes = max_outbound_bytes;
  // A message this small may use the reserve below, which larger ones may not.
  size_t small_message = net::small_message;
  size_t small_reserve_messages = net::small_reserve_messages;
  size_t small_reserve_bytes = net::small_reserve_bytes;
  // A best-effort notification this small may wait behind at most try_notify_backlog bytes; a
  // larger one only behind nothing (Session::try_notify).
  size_t try_notify_payload = 64 * 1024;
  size_t try_notify_backlog = 1024 * 1024;
  // The most queued with refused replies' substitutes: one per reply a caller can await.
  size_t with_refusals() const noexcept { return max_messages + max_pending_replies; }
};

// Why a message of `payload` bytes may not join a queue holding `queued`
// messages of `queued_bytes`; null when it may.
DANNAN_API const char* outbound_refusal(size_t queued, size_t queued_bytes, size_t payload, const OutboundLimits& limits = {}) noexcept;

// The largest payload a session of these limits ever queues, its queue empty (0.16.0).
DANNAN_API size_t largest_outbound(const OutboundLimits& limits) noexcept;

// A request or notification the queue would not take, and why.
class DANNAN_API OutboundRefused : public std::runtime_error {
 public:
  explicit OutboundRefused(const std::string& why, bool for_good = false) : std::runtime_error(why), too_large(for_good) {}
  // Larger than largest_outbound(): refused again however often it is sent (0.16.0).
  bool too_large = false;
};

// One session's outbound messages, chosen frame by frame: the most urgent
// class first (law 1: control never queues behind data), equal classes
// taking turns by frame, so a long transfer never holds the lane and urgent
// work overtakes it between its frames. Loader and speculative messages keep
// their shares of the bytes written while more urgent data never stops coming
// (0.16.0); control waits behind neither. A reply to an admitted request is
// never dropped for capacity: a 503 transport_busy goes in its place.
//
// Not synchronised: owned by the session's strand. The writer takes a
// fragment with next(), writes it, then calls written(); a promotion or
// cancellation in between applies to the rest of that message.
class DANNAN_API OutboundQueue {
 public:
  // Told once whether a notification went out (true) or was abandoned.
  using Sent = std::function<void(bool sent)>;

  struct Fragment {
    uint64_t request_id = 0;
    sched::FrameType frame = sched::FrameType::control;
    MessageType type{};
    bool first = false;
    bool last = false;
    std::span<const uint8_t> payload;
    // The message's whole size, told by the first fragment of a message of more than one when the
    // session's wire tells totals (wire 4, 0.16.0).
    std::optional<uint64_t> total{};
  };

  // `memory` may be null; queued messages are charged to it as `owner` (a data lane's apart from
  // the control lane's, 0.14.0). `buffers`, if given, takes each message's payload back once it is
  // written, or dropped as the session closes. `limits` bounds what it holds. `shares`, the node's, are read at each
  // turn and outlive it; null: the defaults (0.16.0).
  explicit OutboundQueue(sched::RetainedMemoryLedger* memory = nullptr, std::shared_ptr<sched::BufferPool> buffers = {}, OutboundLimits limits = {},
                         sched::MemoryOwner owner = sched::MemoryOwner::rpc_frame, const sched::Shares* shares = nullptr)
      : _memory(memory), _buffers(std::move(buffers)), _limits(limits), _owner(owner), _shares(shares) {}

  // Queues a request (an odd or even id), a notification (id 0) or a reply.
  // A request or notification the queue or the memory ledger refuses throws
  // OutboundRefused with the reason; a reply is substituted, and throws only
  // past the limits' with_refusals(). False when the reply's request was
  // cancelled and nothing was queued.
  bool push(uint64_t request_id, sched::FrameType frame, Message message, bool reply, Sent sent = {});

  // Queues this end's own progress report (0.16.0), a control notification naming the inbound requests
  // `names`. A report is told as of its writing: one whose every request is fully answered by its turn
  // says nothing and is dropped unwritten, as it would otherwise follow the reply to the far end's last
  // call. Refused as push() refuses a notification.
  void push_report(Message message, std::vector<uint64_t> names);
  // How many reports have been dropped unwritten, for a writer to tell whether next() dropped any.
  uint64_t reports_dropped() const noexcept { return _reports_dropped; }

  // Inbound requests whose replies this queue will carry: their class
  // (which the reply travels at), a promotion, and a cancellation, after
  // which the reply is never sent. Only a registered request is cancelled.
  void register_inbound(uint64_t request_id, sched::FrameType frame);
  void promote_inbound(uint64_t request_id, sched::FrameType frame);
  void cancel_inbound(uint64_t request_id);

  // This side's own requests: a promotion, or a cancellation that removes
  // the request even if part of it has been written.
  void promote_outgoing(uint64_t request_id, sched::FrameType frame);
  void cancel_outgoing(uint64_t request_id);

  // The next fragment to write, at most `max_frame` bytes of payload, or
  // none. Its payload stays valid until written(). The first fragment of a
  // message of more than one tells the total, which takes told_total_size of
  // its frame.
  std::optional<Fragment> next(size_t max_frame);
  // The fragment from next() has been written.
  void written();
  // The session is closing: every waiting notification is told it was not
  // sent, and everything is dropped.
  void abandon();

  size_t size() const noexcept { return _queue.size() + (_in_flight ? 1 : 0); }
  uint64_t bytes() const noexcept { return _bytes; }
  bool writing() const noexcept { return _in_flight.has_value(); }
  // Nothing queued or being written, and no inbound request awaiting its reply.
  bool drained() const noexcept { return _queue.empty() && !_in_flight && _inbound.empty(); }
  // The inbound requests not yet fully answered, in id order (0.16.0): what the far end is told
  // is still under way.
  std::vector<uint64_t> inbound() const {
    std::vector<uint64_t> out;
    out.reserve(_inbound.size());
    for (const auto& [id, _] : _inbound) out.push_back(id);
    return out;
  }

 private:
  struct Item {
    uint64_t request_id = 0;
    sched::FrameType frame = sched::FrameType::control;
    Message message;
    size_t offset = 0;
    bool reply = false;
    Sent sent;
    sched::RetainedMemoryLedger::Lease memory;
    size_t written_now = 0;
    // A progress report's requests; none for any other message.
    std::optional<std::vector<uint64_t>> reports;
  };

  void finish(Item& item, bool sent);
  bool says_nothing(const Item& item) const;
  // The queued message whose fragment, of at most `max_frame` bytes, is written next; the queue is not empty.
  std::deque<Item>::iterator choose(size_t max_frame);

  uint64_t _reports_dropped = 0;
  sched::RetainedMemoryLedger* _memory;
  std::shared_ptr<sched::BufferPool> _buffers;
  OutboundLimits _limits;
  sched::MemoryOwner _owner;
  std::deque<Item> _queue;
  std::optional<Item> _in_flight;
  uint64_t _bytes = 0;
  sched::FairTurns _turns;
  const sched::Shares* _shares;
  std::map<uint64_t, sched::FrameType> _inbound;
  std::set<uint64_t> _cancelled_inbound;
  std::map<uint64_t, sched::FrameType> _outgoing;
  std::set<uint64_t> _cancelled_outgoing;
};

}  // namespace dannan::net
