//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/operations.h"

#include <algorithm>
#include <stdexcept>

#include "dannan/agree/wire.h"
#include "dannan/net/codec.h"

namespace dannan::agree {
namespace {

constexpr uint8_t window_format = 1;
// A window's own ceiling, whatever bounds it is read under: what a peer's value can claim.
constexpr uint32_t max_window_entries = 1u << 20;

}  // namespace

// The wire's own ordered form (encode_ballot, Louhi's fencing token), as bytes.
Bytes version_of(const Ballot& ballot) {
  const auto bytes = encode_ballot(ballot);
  return Bytes(bytes.begin(), bytes.end());
}

std::optional<Ballot> ballot_of(std::span<const uint8_t> version) {
  if (version.size() != 40) return std::nullopt;
  net::Reader in(version);
  Ballot out;
  out.counter = in.u64();
  out.node.bytes = in.fixed<16>();
  out.epoch.bytes = in.fixed<16>();
  return out;
}

AppliedWindow::AppliedWindow(Bounds bounds) : _bounds(bounds) {}

AppliedWindow AppliedWindow::decode(std::span<const uint8_t> bytes, Bounds bounds) {
  AppliedWindow out(bounds);
  try {
    net::Reader in(bytes);
    if (in.u8() != window_format) throw std::runtime_error("an applied window in a format this build does not know");
    out._newest = in.u64();
    const auto count = in.u32();
    if (count > max_window_entries) throw std::runtime_error("an applied window holding more ids than any window keeps");
    out._entries.reserve(std::min<size_t>(count, in.remaining() / 52));
    for (uint32_t i = 0; i < count; ++i) {
      Entry entry;
      entry.id.bytes = in.fixed<40>();
      entry.issued_unix_ms = in.u64();
      entry.reply = in.bytes();
      out._entries.push_back(std::move(entry));
    }
    in.finish();
  } catch (const net::DecodeError& error) {
    throw std::runtime_error(std::string("a malformed applied window: ") + error.what());
  }
  return out;
}

Bytes AppliedWindow::encode() const {
  net::Writer out;
  out.u8(window_format);
  out.u64(_newest);
  out.u32(static_cast<uint32_t>(_entries.size()));
  for (const auto& entry : _entries) {
    out.fixed(entry.id.bytes);
    out.u64(entry.issued_unix_ms);
    out.bytes(entry.reply);
  }
  return out.take();
}

std::optional<Bytes> AppliedWindow::find(const OperationId& id) const {
  const auto found = std::find_if(_entries.begin(), _entries.end(), [&](const Entry& entry) { return entry.id == id; });
  if (found == _entries.end()) return std::nullopt;
  return found->reply;
}

void AppliedWindow::expire(uint64_t newest) {
  const auto horizon = static_cast<uint64_t>(std::max<int64_t>(0, _bounds.horizon.count()));
  if (newest <= horizon) return;
  const auto oldest_kept = newest - horizon;
  std::erase_if(_entries, [&](const Entry& entry) { return entry.issued_unix_ms < oldest_kept; });
}

bool AppliedWindow::note(const OperationId& id, Bytes reply, uint64_t issued_unix_ms) {
  if (find(id)) return true;
  const auto newest = std::max(_newest, issued_unix_ms);
  expire(newest);
  if (_entries.size() >= _bounds.count) return false;
  _newest = newest;
  _entries.push_back(Entry{id, issued_unix_ms, std::move(reply)});
  return true;
}

size_t AppliedWindow::size() const noexcept { return _entries.size(); }

}  // namespace dannan::agree
