//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/assembler.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace dannan::net {

MessageAssembler::MessageAssembler(size_t max_incomplete_messages, size_t max_incomplete_bytes, size_t max_message_bytes, sched::RetainedMemoryLedger* memory,
                                   std::shared_ptr<sched::BufferPool> buffers, sched::MemoryOwner owner)
    : _max_messages(max_incomplete_messages),
      _max_bytes(max_incomplete_bytes),
      _max_message(max_message_bytes),
      _memory(memory),
      _buffers(std::move(buffers)),
      _owner(owner) {
  if (!_max_messages || !_max_bytes || !_max_message) throw std::invalid_argument("reassembly bounds must be nonzero");
}

sched::FrameType MessageAssembler::charged_class(const WireFragment& fragment) const {
  if (fragment.request_id == 0 || fragment.first) return fragment.frame;
  const auto found = _partial.find(fragment.request_id);
  return found == _partial.end() ? fragment.frame : more_urgent(fragment.frame, found->second.frame);
}

bool MessageAssembler::reserve(const WireFragment& fragment, std::function<void()> retry) {
  if (!_memory || _reserved) return true;
  auto attempt = _memory->try_acquire_or_notify(sched::work_class(charged_class(fragment)), _owner, charged_bytes(fragment.payload.size()), std::move(retry));
  if (attempt.refused) throw FrameRefused("process retained-memory reassembly cannot hold this fragment");
  if (!attempt.lease) return false;
  _reserved = std::move(attempt.lease);
  return true;
}

void MessageAssembler::charge(MemoryHold& memory, sched::FrameType frame, size_t bytes) {
  if (!_memory) return;
  if (!memory) memory = std::make_shared<std::vector<sched::RetainedMemoryLedger::Lease>>();
  // The lease reserve() took for this fragment, when it took one.
  if (auto reserved = std::exchange(_reserved, std::nullopt); reserved && reserved->bytes() == charged_bytes(bytes)) {
    memory->push_back(std::move(*reserved));
    return;
  }
  auto lease = _memory->try_acquire(sched::work_class(frame), _owner, charged_bytes(bytes));
  if (!lease) throw FrameRefused("process retained-memory reassembly saturated");
  memory->push_back(std::move(*lease));
}

std::optional<Frame> MessageAssembler::push(WireFragment fragment) {
  if (fragment.request_id == 0) {
    if (!fragment.first || !fragment.last) throw FrameRefused("a notification must fit one frame");
    MemoryHold memory;
    charge(memory, fragment.frame, fragment.payload.size());
    return Frame{0, fragment.frame, {fragment.type, std::move(fragment.payload), std::move(memory)}};
  }
  if (fragment.total && (!fragment.first || fragment.last)) throw FrameRefused("only the first fragment of a message of more than one tells a total");
  auto found = _partial.find(fragment.request_id);
  if (fragment.first) {
    if (found != _partial.end()) throw FrameRefused("duplicate first fragment");
    if (_partial.size() >= _max_messages) throw FrameRefused("too many incomplete messages");
    if (const auto total = fragment.total) {
      // The whole is held from here: its buffer is taken now.
      if (*total > _max_message) throw FrameRefused("message too large");
      if (*total <= fragment.payload.size()) throw FrameRefused("a told total is no more than its first fragment");
      if (_partial_bytes > _max_bytes || *total > _max_bytes - _partial_bytes) throw FrameRefused("incomplete reassembly budget exceeded");
    }
    found = _partial.emplace(fragment.request_id, Partial{fragment.frame, fragment.type, {}, 0, {}, fragment.total, {}}).first;
    _partial_bytes += found->second.held();
  } else if (found == _partial.end()) {
    throw FrameRefused("continuation without a first fragment");
  }
  auto& partial = found->second;
  if (partial.type != fragment.type) throw FrameRefused("message type changed during transfer");
  if (sched::frame_priority(fragment.frame) > sched::frame_priority(partial.frame)) throw FrameRefused("frame class was demoted during transfer");
  partial.frame = more_urgent(fragment.frame, partial.frame);
  const auto bytes = fragment.payload.size();
  if (partial.total) {
    if (bytes > *partial.total - partial.size) throw FrameRefused("a fragment runs past its message's told total");
    if (fragment.last && partial.size + bytes != *partial.total) throw FrameRefused("a message ends short of its told total");
  } else {
    if (partial.size > _max_message || bytes > _max_message - partial.size) throw FrameRefused("message too large");
    if (_partial_bytes > _max_bytes || bytes > _max_bytes - _partial_bytes) throw FrameRefused("incomplete reassembly budget exceeded");
  }
  charge(partial.memory, partial.frame, bytes);
  partial.size += bytes;
  if (partial.total) {
    // Copied into the whole and let go at once, so the message holds its total and one fragment.
    if (fragment.first) {
      if (_buffers)
        partial.joined = _buffers->take(static_cast<size_t>(*partial.total));
      else
        partial.joined.reserve(static_cast<size_t>(*partial.total));
    }
    partial.joined.insert(partial.joined.end(), fragment.payload.begin(), fragment.payload.end());
    if (_buffers) _buffers->give(std::move(fragment.payload));
    if (!fragment.last) return std::nullopt;
    Frame out{fragment.request_id, partial.frame, {partial.type, std::move(partial.joined), std::move(partial.memory)}};
    _partial_bytes -= partial.held();
    _partial.erase(found);
    return out;
  }
  _partial_bytes += bytes;
  partial.pieces.push_back(std::move(fragment.payload));
  if (!fragment.last) return std::nullopt;
  if (partial.pieces.size() == 1 && (_buffers || partial.pieces.front().capacity() == partial.size)) {
    Frame out{fragment.request_id, partial.frame, {partial.type, std::move(partial.pieces.front()), std::move(partial.memory)}};
    _partial_bytes -= partial.size;
    _partial.erase(found);
    return out;
  }
  // Joined by join_some(), a piece a call, so the whole message is never copied in one step.
  _joining.push_back(Joining{fragment.request_id, std::move(partial), {}, 0});
  _partial.erase(found);
  return std::nullopt;
}

std::optional<Frame> MessageAssembler::join_some() {
  if (_joining.empty()) return std::nullopt;
  auto& joining = _joining.front();
  auto& partial = joining.partial;
  // One buffer of exactly the message's size; each piece is let go as it is copied, so at
  // most one fragment more than the message is held while they are joined.
  // With the node's pool, the buffer comes from it and each piece goes back to it.
  if (joining.next == 0) {
    if (_buffers)
      joining.whole = _buffers->take(partial.size);
    else
      joining.whole.reserve(partial.size);
  }
  auto& piece = partial.pieces[joining.next++];
  joining.whole.insert(joining.whole.end(), piece.begin(), piece.end());
  if (_buffers)
    _buffers->give(std::move(piece));
  else
    Bytes().swap(piece);
  if (joining.next < partial.pieces.size()) return std::nullopt;
  Frame out{joining.request_id, partial.frame, {partial.type, std::move(joining.whole), std::move(partial.memory)}};
  _partial_bytes -= partial.size;
  _joining.pop_front();
  return out;
}

void MessageAssembler::promote(uint64_t request_id, sched::FrameType frame) {
  const auto found = _partial.find(request_id);
  if (found != _partial.end()) found->second.frame = more_urgent(frame, found->second.frame);
  // Whole on the wire but not yet joined: its promotion may come after its last fragment.
  for (auto& joining : _joining)
    if (joining.request_id == request_id) joining.partial.frame = more_urgent(frame, joining.partial.frame);
}

void MessageAssembler::discard(uint64_t request_id) {
  const auto joining = std::find_if(_joining.begin(), _joining.end(), [request_id](const Joining& each) { return each.request_id == request_id; });
  if (joining != _joining.end()) {
    _partial_bytes -= joining->partial.size;
    if (_buffers) _buffers->give(std::move(joining->whole));
    _joining.erase(joining);
    return;
  }
  const auto found = _partial.find(request_id);
  if (found == _partial.end()) return;
  _partial_bytes -= found->second.held();
  if (_buffers && found->second.total) _buffers->give(std::move(found->second.joined));
  _partial.erase(found);
}

void MessageAssembler::clear() {
  _partial.clear();
  _joining.clear();
  _partial_bytes = 0;
  _reserved.reset();
}

}  // namespace dannan::net
