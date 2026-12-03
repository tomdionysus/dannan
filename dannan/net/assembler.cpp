//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/assembler.h"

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
  auto found = _partial.find(fragment.request_id);
  if (fragment.first) {
    if (found != _partial.end()) throw FrameRefused("duplicate first fragment");
    if (_partial.size() >= _max_messages) throw FrameRefused("too many incomplete messages");
    found = _partial.emplace(fragment.request_id, Partial{fragment.frame, fragment.type, {}, 0, {}}).first;
  } else if (found == _partial.end()) {
    throw FrameRefused("continuation without a first fragment");
  }
  auto& partial = found->second;
  if (partial.type != fragment.type) throw FrameRefused("message type changed during transfer");
  if (sched::frame_priority(fragment.frame) > sched::frame_priority(partial.frame)) throw FrameRefused("frame class was demoted during transfer");
  partial.frame = more_urgent(fragment.frame, partial.frame);
  if (partial.size > _max_message || fragment.payload.size() > _max_message - partial.size) throw FrameRefused("message too large");
  if (_partial_bytes > _max_bytes || fragment.payload.size() > _max_bytes - _partial_bytes) throw FrameRefused("incomplete reassembly budget exceeded");
  charge(partial.memory, partial.frame, fragment.payload.size());
  partial.size += fragment.payload.size();
  _partial_bytes += fragment.payload.size();
  partial.pieces.push_back(std::move(fragment.payload));
  if (!fragment.last) return std::nullopt;
  // One buffer of exactly the message's size; each piece is let go as it is copied, so at
  // most one fragment more than the message is held while they are joined.
  // With the node's pool, the buffer comes from it and each piece goes back to it.
  Bytes payload;
  if (partial.pieces.size() == 1 && (_buffers || partial.pieces.front().capacity() == partial.size)) {
    payload = std::move(partial.pieces.front());
  } else {
    if (_buffers)
      payload = _buffers->take(partial.size);
    else
      payload.reserve(partial.size);
    for (auto& piece : partial.pieces) {
      payload.insert(payload.end(), piece.begin(), piece.end());
      if (_buffers)
        _buffers->give(std::move(piece));
      else
        Bytes().swap(piece);
    }
  }
  Frame out{fragment.request_id, partial.frame, {partial.type, std::move(payload), std::move(partial.memory)}};
  _partial_bytes -= partial.size;
  _partial.erase(found);
  return out;
}

void MessageAssembler::promote(uint64_t request_id, sched::FrameType frame) {
  const auto found = _partial.find(request_id);
  if (found != _partial.end()) found->second.frame = more_urgent(frame, found->second.frame);
}

void MessageAssembler::discard(uint64_t request_id) {
  const auto found = _partial.find(request_id);
  if (found == _partial.end()) return;
  _partial_bytes -= found->second.size;
  _partial.erase(found);
}

void MessageAssembler::clear() {
  _partial.clear();
  _partial_bytes = 0;
  _reserved.reset();
}

}  // namespace dannan::net
