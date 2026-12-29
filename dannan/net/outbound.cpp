//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/outbound.h"

#include <algorithm>
#include <array>
#include <string>

#include "dannan/net/assembler.h"
#include "dannan/net/channel.h"

namespace dannan::net {
namespace {

constexpr const char* memory_refusal = "process retained-memory RPC admission saturated";

Message reply_not_sent(const std::string& why) { return error_reply(503, "transport_busy", "reply not sent: " + why); }

// A payload the queue drops goes back to the node's pool, as a written one does: freed instead,
// a 16 MiB reply went straight to glibc and stayed in its arena (Dagda's trace of 0.11.0).
void give_back(const std::shared_ptr<sched::BufferPool>& buffers, Bytes& payload) {
  if (buffers) buffers->give(std::move(payload));
}

}  // namespace

const char* outbound_refusal(size_t queued, size_t queued_bytes, size_t payload, const OutboundLimits& limits) noexcept {
  const bool small = payload <= limits.small_message;
  // A reserve as large as the cap leaves large messages nothing.
  const size_t message_cap = small ? limits.max_messages : limits.max_messages - std::min(limits.small_reserve_messages, limits.max_messages);
  const size_t byte_cap = small ? limits.max_bytes : limits.max_bytes - std::min(limits.small_reserve_bytes, limits.max_bytes);
  if (queued >= message_cap) return "peer outbound queue full";
  if (payload > byte_cap || queued_bytes > byte_cap - payload) return "peer outbound byte queue full";
  return nullptr;
}

size_t largest_outbound(const OutboundLimits& limits) noexcept {
  if (limits.max_messages == 0) return 0;
  const size_t small = std::min(limits.small_message, limits.max_bytes);
  if (limits.small_reserve_messages >= limits.max_messages) return small;
  return std::max(small, limits.max_bytes - std::min(limits.small_reserve_bytes, limits.max_bytes));
}

void OutboundQueue::push_report(Message message, std::vector<uint64_t> names) {
  (void)push(0, sched::FrameType::control, std::move(message), false);
  _queue.back().reports = std::move(names);
}

bool OutboundQueue::push(uint64_t request_id, sched::FrameType frame, Message message, bool reply, Sent sent) {
  if (reply) {
    if (_cancelled_inbound.erase(request_id)) {
      _inbound.erase(request_id);
      give_back(_buffers, message.payload);
      return false;
    }
    if (const auto found = _inbound.find(request_id); found != _inbound.end()) frame = more_urgent(found->second, frame);
  }
  std::optional<sched::RetainedMemoryLedger::Lease> lease;
  // Looked at first: a full ledger or queue is of the moment, and this is not.
  const size_t bytes = message.payload.size();
  const bool too_large = bytes > largest_outbound(_limits);
  std::string refused;
  if (too_large) {
    refused = "message of " + std::to_string(bytes) + " bytes is larger than the " + std::to_string(largest_outbound(_limits)) +
              " a session will ever queue (session_limits.outbound)";
  } else if (_memory) {
    lease = _memory->try_acquire_under_lock(sched::work_class(frame), _owner, sizeof(Item) + message.payload.size());
    if (!lease) refused = memory_refusal;
  }
  if (refused.empty())
    if (const char* why = outbound_refusal(size(), _bytes, bytes, _limits)) refused = why;
  if (!refused.empty()) {
    give_back(_buffers, message.payload);
    if (!reply) throw OutboundRefused(refused, too_large);
    if (size() >= _limits.with_refusals()) throw OutboundRefused("peer outbound queue full of refusals");
    message = reply_not_sent(refused);
    lease.reset();
  }
  if (!reply && request_id) _outgoing[request_id] = frame;
  _bytes += message.payload.size();
  Item item;
  item.request_id = request_id;
  item.frame = frame;
  item.message = std::move(message);
  item.reply = reply;
  item.sent = std::move(sent);
  if (lease) item.memory = std::move(*lease);
  _queue.push_back(std::move(item));
  return true;
}

void OutboundQueue::register_inbound(uint64_t request_id, sched::FrameType frame) { _inbound[request_id] = frame; }

void OutboundQueue::promote_inbound(uint64_t request_id, sched::FrameType frame) {
  if (frame != sched::FrameType::foreground && frame != sched::FrameType::read_ahead) return;
  if (const auto found = _inbound.find(request_id); found != _inbound.end()) found->second = more_urgent(frame, found->second);
  for (auto& item : _queue)
    if (item.reply && item.request_id == request_id) item.frame = more_urgent(frame, item.frame);
  if (_in_flight && _in_flight->reply && _in_flight->request_id == request_id) _in_flight->frame = more_urgent(frame, _in_flight->frame);
}

void OutboundQueue::cancel_inbound(uint64_t request_id) {
  // Untrusted input: only a registered request makes a tombstone, so the
  // set is bounded by real work in flight.
  if (!_inbound.contains(request_id)) return;
  _inbound.erase(request_id);
  _cancelled_inbound.insert(request_id);
  std::erase_if(_queue, [&](Item& item) {
    if (!item.reply || item.request_id != request_id) return false;
    _bytes -= item.message.payload.size();
    give_back(_buffers, item.message.payload);
    return true;
  });
}

void OutboundQueue::promote_outgoing(uint64_t request_id, sched::FrameType frame) {
  if (const auto found = _outgoing.find(request_id); found != _outgoing.end()) found->second = more_urgent(frame, found->second);
  for (auto& item : _queue)
    if (!item.reply && item.request_id == request_id) item.frame = more_urgent(frame, item.frame);
  if (_in_flight && !_in_flight->reply && _in_flight->request_id == request_id) _in_flight->frame = more_urgent(frame, _in_flight->frame);
}

void OutboundQueue::cancel_outgoing(uint64_t request_id) {
  std::erase_if(_queue, [&](Item& item) {
    if (item.reply || item.request_id != request_id) return false;
    _bytes -= item.message.payload.size();
    give_back(_buffers, item.message.payload);
    return true;
  });
  _outgoing.erase(request_id);
  if (_in_flight && !_in_flight->reply && _in_flight->request_id == request_id) _cancelled_outgoing.insert(request_id);
}

std::deque<OutboundQueue::Item>::iterator OutboundQueue::choose(size_t max_frame) {
  // The first of the most urgent: equal classes take turns, since a partly
  // written message goes to the back.
  auto best = _queue.begin();
  std::array<std::deque<Item>::iterator, 4> first;
  first.fill(_queue.end());
  for (auto it = _queue.begin(); it != _queue.end(); ++it) {
    if (sched::frame_priority(it->frame) < sched::frame_priority(best->frame)) best = it;
    auto& of_class = first[static_cast<size_t>(sched::work_class(it->frame))];
    if (of_class == _queue.end()) of_class = it;
  }
  if (sched::work_class(best->frame) == sched::WorkClass::control) return best;
  // An empty message still takes a frame.
  const auto cost = [&](const Item& item) -> uint64_t { return std::max<size_t>(1, std::min(item.message.payload.size() - item.offset, max_frame)); };
  sched::FairTurns::Waiting waiting{};
  for (size_t i = 0; i < first.size(); ++i)
    if (first[i] != _queue.end()) waiting[i] = cost(*first[i]);
  if (const auto due = _turns.next(waiting)) best = first[static_cast<size_t>(*due)];
  _turns.spent(sched::work_class(best->frame), cost(*best), waiting, sched::shares_now(_shares));
  return best;
}

std::optional<OutboundQueue::Fragment> OutboundQueue::next(size_t max_frame) {
  if (_in_flight) return std::nullopt;
  for (;;) {
    if (_queue.empty()) return std::nullopt;
    const auto best = choose(max_frame);
    _in_flight = std::move(*best);
    _queue.erase(best);
    if (!says_nothing(*_in_flight)) break;
    auto item = std::move(*_in_flight);
    _in_flight.reset();
    _bytes -= item.message.payload.size();
    ++_reports_dropped;
    finish(item, false);
    give_back(_buffers, item.message.payload);
  }
  auto& item = *_in_flight;
  if (item.reply)
    if (const auto found = _inbound.find(item.request_id); found != _inbound.end()) item.frame = more_urgent(found->second, item.frame);
  const auto& payload = item.message.payload;
  const size_t remaining = payload.size() - item.offset;
  Fragment out;
  out.first = item.offset == 0;
  out.last = remaining <= max_frame;
  if (out.first && !out.last) {
    out.total = payload.size();
    max_frame -= told_total_size;
  }
  item.written_now = std::min(remaining, max_frame);
  out.request_id = item.request_id;
  out.frame = item.frame;
  out.type = item.message.type;
  out.payload = std::span<const uint8_t>(payload).subspan(item.offset, item.written_now);
  return out;
}

void OutboundQueue::written() {
  if (!_in_flight) return;
  auto item = std::move(*_in_flight);
  _in_flight.reset();
  item.offset += item.written_now;
  const bool done = item.offset >= item.message.payload.size();
  if (!done) {
    const bool cancelled = item.reply ? _cancelled_inbound.contains(item.request_id) : _cancelled_outgoing.erase(item.request_id) > 0;
    if (cancelled) {
      if (item.reply) {
        _cancelled_inbound.erase(item.request_id);
        _inbound.erase(item.request_id);
      } else {
        _outgoing.erase(item.request_id);
      }
      _bytes -= item.message.payload.size();
      give_back(_buffers, item.message.payload);
      return;
    }
    const auto& classes = item.reply ? _inbound : _outgoing;
    if (const auto found = classes.find(item.request_id); found != classes.end()) item.frame = more_urgent(found->second, item.frame);
    _queue.push_back(std::move(item));
    return;
  }
  _bytes -= item.message.payload.size();
  if (item.reply) {
    _inbound.erase(item.request_id);
    _cancelled_inbound.erase(item.request_id);
  } else if (item.request_id) {
    _outgoing.erase(item.request_id);
    _cancelled_outgoing.erase(item.request_id);
  }
  finish(item, true);
  // Written: its buffer goes round again.
  if (_buffers) _buffers->give(std::move(item.message.payload));
}

bool OutboundQueue::says_nothing(const Item& item) const {
  if (!item.reports || item.offset != 0) return false;
  return std::none_of(item.reports->begin(), item.reports->end(), [this](uint64_t id) { return _inbound.contains(id); });
}

void OutboundQueue::finish(Item& item, bool sent) {
  if (item.sent) {
    auto told = std::move(item.sent);
    item.sent = {};
    told(sent);
  }
}

void OutboundQueue::abandon() {
  if (_in_flight) {
    finish(*_in_flight, false);
    if (_buffers) _buffers->give(std::move(_in_flight->message.payload));
    _in_flight.reset();
  }
  for (auto& item : _queue) {
    finish(item, false);
    if (_buffers) _buffers->give(std::move(item.message.payload));
  }
  _queue.clear();
  _bytes = 0;
  _outgoing.clear();
  _cancelled_outgoing.clear();
}

}  // namespace dannan::net
