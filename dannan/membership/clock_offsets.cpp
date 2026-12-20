//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/membership/clock_offsets.h"

#include <algorithm>
#include <cstdlib>

namespace dannan::membership {

void ClockOffsets::record(const identity::NodeId& peer, uint64_t sent, uint64_t answered, uint64_t returned) {
  if (returned < sent) return;
  const auto rtt = returned - sent;
  // t1 - (t0 + t3) / 2, in signed arithmetic, without overflowing on Unix milliseconds.
  const auto offset = static_cast<int64_t>(answered) - static_cast<int64_t>(sent) - static_cast<int64_t>(rtt / 2);
  const auto now = _time.now();
  contract::Lock lock(_mutex);
  auto& samples = _samples[peer];
  samples.push_back({offset, rtt, now});
  while (samples.size() > window || now - samples.front().at > _lifetime) samples.pop_front();
}

std::optional<std::chrono::milliseconds> ClockOffsets::offset(const identity::NodeId& peer) const {
  const auto out = measured(peer);
  if (!out) return std::nullopt;
  return out->offset;
}

std::optional<ClockOffsets::Measured> ClockOffsets::measured(const identity::NodeId& peer) const {
  const auto now = _time.now();
  contract::Lock lock(_mutex);
  const auto found = _samples.find(peer);
  if (found == _samples.end()) return std::nullopt;
  // The shortest round trip of those not expired; of equal ones the newest, so a clock stepped since
  // shows at the next probe when the path's delay is steady.
  const Sample* best = nullptr;
  for (const auto& sample : found->second)
    if (now - sample.at <= _lifetime && (!best || sample.rtt_ms <= best->rtt_ms)) best = &sample;
  if (!best) return std::nullopt;
  return Measured{std::chrono::milliseconds(best->offset_ms), std::chrono::duration_cast<std::chrono::milliseconds>(now - best->at)};
}

void ClockOffsets::forget(const identity::NodeId& peer) {
  contract::Lock lock(_mutex);
  _samples.erase(peer);
}

void ClockOffsets::retain(const std::set<identity::NodeId>& peers) {
  contract::Lock lock(_mutex);
  std::erase_if(_samples, [&](const auto& each) { return !peers.contains(each.first); });
}

bool ClockOffsets::out_of_bounds(const identity::NodeId& self, const std::set<identity::NodeId>& roster, std::chrono::milliseconds bound) const {
  size_t past = 0;
  for (const auto& member : roster) {
    if (member == self) continue;
    const auto measured = offset(member);
    if (measured && std::llabs(measured->count()) > bound.count()) ++past;
  }
  return past > roster.size() / 2;
}

net::Bytes encode_probe(uint64_t sent) {
  net::Writer writer;
  writer.u64(sent);
  return writer.take();
}

uint64_t decode_probe(std::span<const uint8_t> payload) {
  net::Reader reader(payload);
  const auto sent = reader.u64();
  reader.finish();
  return sent;
}

net::Bytes encode_answer(const ProbeAnswer& answer) {
  net::Writer writer;
  writer.u64(answer.sent);
  writer.u64(answer.answered);
  return writer.take();
}

ProbeAnswer decode_answer(std::span<const uint8_t> payload) {
  net::Reader reader(payload);
  ProbeAnswer out;
  out.sent = reader.u64();
  out.answered = reader.u64();
  reader.finish();
  return out;
}

}  // namespace dannan::membership
