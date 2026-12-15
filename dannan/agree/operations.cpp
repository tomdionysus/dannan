//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/operations.h"

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

#include "dannan/agree/wire.h"
#include "dannan/net/codec.h"

namespace dannan::agree {
namespace {

// Format 1 (0.13.0 to 0.14.1) held the newest issue time noted where 2 holds the spans dropped.
constexpr uint8_t first_window_format = 1;
constexpr uint8_t window_format = 2;
// Grouped by issuer, each group with its watermark (0.16.0).
constexpr uint8_t grouped_window_format = 3;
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

OperationIssuer OperationId::issuer() const noexcept {
  OperationIssuer out;
  std::copy_n(bytes.begin(), out.bytes.size(), out.bytes.begin());
  return out;
}

uint64_t OperationId::counter() const noexcept {
  uint64_t out = 0;
  for (size_t i = 32; i < bytes.size(); ++i) out = (out << 8) | bytes[i];
  return out;
}

namespace {

OperationId id_of(const OperationIssuer& issuer, uint64_t counter) {
  OperationId out;
  std::copy(issuer.bytes.begin(), issuer.bytes.end(), out.bytes.begin());
  for (size_t i = 0; i < 8; ++i) out.bytes[39 - i] = static_cast<uint8_t>(counter >> (8 * i));
  return out;
}

bool same_node(const OperationIssuer& a, const OperationIssuer& b) { return std::equal(a.bytes.begin(), a.bytes.begin() + 16, b.bytes.begin()); }

}  // namespace

AppliedWindow::AppliedWindow(Bounds bounds) : _bounds(bounds) {}

AppliedWindow AppliedWindow::decode(std::span<const uint8_t> bytes, Bounds bounds) {
  AppliedWindow out(bounds);
  try {
    net::Reader in(bytes);
    const auto format = in.u8();
    if (format != first_window_format && format != window_format && format != grouped_window_format)
      throw std::runtime_error("an applied window in format " + std::to_string(format) + ", which this build does not read: written by a later build");
    const auto too_many = [&](uint64_t count) {
      return std::runtime_error("an applied window holding " + std::to_string(count) + " ids, more than the " + std::to_string(bounds.decode_count) +
                                " this node takes (AppliedWindowBounds::decode_count)");
    };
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
    std::set<OperationIssuer> seen;
    if (format == grouped_window_format) {
      const auto groups = in.u32();
      if (groups > bounds.decode_count || groups > in.remaining() / 44)
        throw std::runtime_error("an applied window claiming " + std::to_string(groups) + " issuers, more than it could hold");
      uint64_t total = 0;
      for (uint32_t g = 0; g < groups; ++g) {
        Group group;
        group.issuer.bytes = in.fixed<32>();
        group.watermark = in.u64();
        if (!seen.insert(group.issuer).second) throw std::runtime_error("an applied window naming an issuer twice");
        const auto count = in.u32();
        total += count;
        if (total > bounds.decode_count) throw too_many(total);
        out._groups.push_back(group);
        for (uint32_t i = 0; i < count; ++i) {
          Entry entry;
          const auto counter = in.u64();
          if (counter < group.watermark) throw std::runtime_error("an applied window holding an id its issuer released");
          entry.id = id_of(group.issuer, counter);
          entry.issued_unix_ms = in.u64();
          entry.reply = in.bytes();
          out._entries.push_back(std::move(entry));
        }
      }
    } else {
      const auto count = in.u32();
      if (count > bounds.decode_count) throw too_many(count);
      out._entries.reserve(std::min<size_t>(count, in.remaining() / 52));
      for (uint32_t i = 0; i < count; ++i) {
        Entry entry;
        entry.id.bytes = in.fixed<40>();
        entry.issued_unix_ms = in.u64();
        entry.reply = in.bytes();
        if (seen.insert(entry.id.issuer()).second) out._groups.push_back(Group{entry.id.issuer(), 0});
        out._entries.push_back(std::move(entry));
      }
    }
    in.finish();
  } catch (const net::DecodeError& error) {
    throw std::runtime_error(std::string("a malformed applied window: ") + error.what());
  }
  return out;
}

Bytes AppliedWindow::encode() const {
  net::Writer out;
  const bool grouped = !_first_format_newest && _bounds.encoding == WindowEncoding::v3;
  if (!grouped && std::any_of(_groups.begin(), _groups.end(), [](const Group& group) { return group.watermark != 0; }))
    throw std::logic_error("an applied window holding a watermark cannot be written in the second format, which would drop it");
  out.u8(_first_format_newest ? first_window_format : grouped ? grouped_window_format : window_format);
  if (_first_format_newest) {
    out.u64(*_first_format_newest);
  } else {
    out.u8(static_cast<uint8_t>(_dropped.size()));
    for (const auto& span : _dropped) {
      out.u64(span.from);
      out.u64(span.to);
    }
  }
  if (grouped) {
    out.u32(static_cast<uint32_t>(_groups.size()));
    std::map<OperationIssuer, std::vector<const Entry*>> held;
    for (const auto& entry : _entries) held[entry.id.issuer()].push_back(&entry);
    for (const auto& group : _groups) {
      out.fixed(group.issuer.bytes);
      out.u64(group.watermark);
      const auto& entries = held[group.issuer];
      out.u32(static_cast<uint32_t>(entries.size()));
      for (const auto* entry : entries) {
        out.u64(entry->id.counter());
        out.u64(entry->issued_unix_ms);
        out.bytes(entry->reply);
      }
    }
    return out.take();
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
  if (const auto* group = group_of(id.issuer()); group && id.counter() < group->watermark) return Noted::released;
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
  reap();
  // What was just dropped may have been issued when this one was.
  if (dropped_at(issued_unix_ms)) return Noted::too_old;
  if (_entries.size() >= _bounds.count) return Noted::full;
  if (!group_of(id.issuer())) _groups.push_back(Group{id.issuer(), 0});
  _entries.push_back(Entry{id, issued_unix_ms, std::move(reply)});
  reap();
  return Noted::noted;
}

AppliedWindow::NoteAll AppliedWindow::note_all(std::vector<Note> batch, uint64_t now_unix_ms) {
  auto next = *this;
  for (size_t i = 0; i < batch.size(); ++i) {
    const auto noted = next.note(batch[i].id, std::move(batch[i].reply), batch[i].issued_unix_ms, now_unix_ms);
    if (noted != Noted::noted) return {noted, i};
  }
  *this = std::move(next);
  return {Noted::noted, batch.size()};
}

AppliedWindow::Group* AppliedWindow::group_of(const OperationIssuer& issuer) noexcept {
  const auto found = std::find_if(_groups.begin(), _groups.end(), [&](const Group& group) { return group.issuer == issuer; });
  return found == _groups.end() ? nullptr : &*found;
}

const AppliedWindow::Group* AppliedWindow::group_of(const OperationIssuer& issuer) const noexcept {
  const auto found = std::find_if(_groups.begin(), _groups.end(), [&](const Group& group) { return group.issuer == issuer; });
  return found == _groups.end() ? nullptr : &*found;
}

void AppliedWindow::reap() {
  std::set<OperationIssuer> holding;
  for (const auto& entry : _entries) holding.insert(entry.id.issuer());
  std::vector<Group> kept;
  for (size_t i = 0; i < _groups.size(); ++i) {
    const auto& group = _groups[i];
    if (holding.contains(group.issuer)) {
      kept.push_back(group);
      continue;
    }
    // Only its own process could retry an earlier start's ids, and that process is gone once a later start of its node is here.
    const bool restarted = std::any_of(_groups.begin() + static_cast<std::ptrdiff_t>(i) + 1, _groups.end(),
                                       [&](const Group& later) { return same_node(later.issuer, group.issuer); });
    if (group.watermark != 0 && !restarted) kept.push_back(group);
  }
  _groups = std::move(kept);
}

void AppliedWindow::release(const OperationIssuer& issuer, uint64_t open) {
  if (_bounds.encoding == WindowEncoding::v2) throw std::logic_error("release() needs the third format: the second cannot keep a watermark");
  if (_first_format_newest) throw std::logic_error("release() on a window written before 0.15.0, noted to nothing yet");
  auto* group = group_of(issuer);
  if (group && open <= group->watermark) return;
  if (!group) {
    _groups.push_back(Group{issuer, 0});
    group = &_groups.back();
  }
  group->watermark = open;
  std::erase_if(_entries, [&](const Entry& entry) { return entry.id.issuer() == issuer && entry.id.counter() < open; });
  reap();
}

void AppliedWindow::retire(const OperationIssuer& issuer) {
  std::erase_if(_entries, [&](const Entry& entry) {
    if (entry.id.issuer() != issuer) return false;
    remember_dropped(entry.issued_unix_ms);
    return true;
  });
  std::erase_if(_groups, [&](const Group& group) { return group.issuer == issuer; });
}

void AppliedWindow::retire_departed(std::span<const identity::NodeId> roster) {
  std::vector<OperationIssuer> departed;
  for (const auto& group : _groups)
    if (std::none_of(roster.begin(), roster.end(),
                     [&](const identity::NodeId& node) { return std::equal(node.bytes.begin(), node.bytes.end(), group.issuer.bytes.begin()); }))
      departed.push_back(group.issuer);
  for (const auto& issuer : departed) retire(issuer);
}

size_t AppliedWindow::issuers() const noexcept { return _groups.size(); }

size_t AppliedWindow::size() const noexcept { return _entries.size(); }

}  // namespace dannan::agree
