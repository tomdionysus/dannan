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

// Format 1 (0.13.0 to 0.14.1) held the newest issue time noted where 2 holds the spans dropped.
constexpr uint8_t first_window_format = 1;
constexpr uint8_t window_format = 2;
// A window's own ceiling, whatever bounds it is read under: what a peer's value can claim.
constexpr uint32_t max_window_entries = 1u << 20;
// Spans of dropped issue times kept. A value in steady use has one.
constexpr size_t max_spans = 8;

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
    const auto format = in.u8();
    if (format != first_window_format && format != window_format) throw std::runtime_error("an applied window in a format this build does not know");
    if (format == first_window_format) {
      out._first_format_newest = in.u64();
    } else {
      const auto spans = in.u8();
      if (spans > max_spans) throw std::runtime_error("an applied window holding more spans than any window keeps");
      for (uint8_t i = 0; i < spans; ++i) {
        Span span;
        span.from = in.u64();
        span.to = in.u64();
        if (span.from > span.to || (!out._dropped.empty() && span.from <= out._dropped.back().to))
          throw std::runtime_error("an applied window whose spans are out of order");
        out._dropped.push_back(span);
      }
    }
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
  out.u8(_first_format_newest ? first_window_format : window_format);
  if (_first_format_newest) {
    out.u64(*_first_format_newest);
  } else {
    out.u8(static_cast<uint8_t>(_dropped.size()));
    for (const auto& span : _dropped) {
      out.u64(span.from);
      out.u64(span.to);
    }
  }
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

uint64_t AppliedWindow::horizon() const noexcept { return static_cast<uint64_t>(std::max<int64_t>(0, _bounds.horizon.count())); }

bool AppliedWindow::dropped_at(uint64_t issued_unix_ms) const noexcept {
  return std::any_of(_dropped.begin(), _dropped.end(), [&](const Span& span) { return issued_unix_ms >= span.from && issued_unix_ms <= span.to; });
}

void AppliedWindow::remember_dropped(uint64_t issued_unix_ms) {
  const auto after = std::find_if(_dropped.begin(), _dropped.end(), [&](const Span& span) { return span.from > issued_unix_ms; });
  _dropped.insert(after, Span{issued_unix_ms, issued_unix_ms});
  // Spans within a horizon of each other are one. Past the count, the two lowest are: the times
  // between them are the longest past, where nobody begins an operation now.
  std::vector<Span> joined;
  for (const auto& span : _dropped) {
    if (!joined.empty() && (span.from <= joined.back().to || span.from - joined.back().to <= horizon()))
      joined.back().to = std::max(joined.back().to, span.to);
    else
      joined.push_back(span);
  }
  if (joined.size() > max_spans) {
    joined[1].from = joined[0].from;
    joined.erase(joined.begin());
  }
  _dropped = std::move(joined);
}

void AppliedWindow::settle_first_format(uint64_t now) {
  if (!_first_format_newest) return;
  // It dropped by the newest issue time it had noted. One past `now` came from a wrong clock, and
  // would refuse everybody until their clocks reached it: it counts as now, and so do its ids'.
  const auto newest = std::min(*_first_format_newest, now);
  for (auto& entry : _entries) entry.issued_unix_ms = std::min(entry.issued_unix_ms, now);
  if (newest > horizon()) _dropped = {Span{0, newest - horizon() - 1}};
  _first_format_newest.reset();
}

Noted AppliedWindow::note(const OperationId& id, Bytes reply, uint64_t issued_unix_ms, uint64_t now_unix_ms) {
  if (find(id)) return Noted::noted;
  settle_first_format(now_unix_ms);
  if (dropped_at(issued_unix_ms)) return Noted::too_old;
  const auto ahead = static_cast<uint64_t>(std::max<int64_t>(0, _bounds.ahead.count()));
  if (issued_unix_ms > now_unix_ms && issued_unix_ms - now_unix_ms > ahead) return Noted::ahead;
  const auto oldest_kept = now_unix_ms <= horizon() ? 0 : now_unix_ms - horizon();
  std::erase_if(_entries, [&](const Entry& entry) {
    if (entry.issued_unix_ms >= oldest_kept) return false;
    remember_dropped(entry.issued_unix_ms);
    return true;
  });
  // What was just dropped may have been issued when this one was.
  if (dropped_at(issued_unix_ms)) return Noted::too_old;
  if (_entries.size() >= _bounds.count) return Noted::full;
  _entries.push_back(Entry{id, issued_unix_ms, std::move(reply)});
  return Noted::noted;
}

size_t AppliedWindow::size() const noexcept { return _entries.size(); }

}  // namespace dannan::agree
