//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/transaction.h"

#include <algorithm>
#include <stdexcept>

#include "dannan/agree/wire.h"
#include "dannan/net/codec.h"

namespace dannan::agree {
namespace {

// An intent's mark, then its format.
constexpr std::array<uint8_t, 5> intent_mark{0xFF, 'D', 'N', 'T', 'I'};
constexpr uint8_t intent_format = 1;
constexpr uint8_t record_format = 1;
constexpr std::array<uint8_t, 13> prefix{0xFF, 0x00, 'd', 'a', 'n', 'n', 'a', 'n', '.', 't', 'x', 'n', '/'};
// A record names at most this many parts, each at most max_names names: what one commit carries.
constexpr uint32_t max_parts = 256;

void put_optional(net::Writer& out, const std::optional<Bytes>& value) {
  out.u8(value ? 1 : 0);
  if (value) out.bytes(*value);
}

std::optional<Bytes> get_optional(net::Reader& in) {
  const auto present = in.u8();
  if (present > 1) throw net::DecodeError("a value's presence is 0 or 1");
  if (!present) return std::nullopt;
  return in.bytes(max_value);
}

}  // namespace

TxnId TxnId::of(uint64_t stamp, const identity::NodeId& node, const identity::NodeId& epoch) noexcept {
  TxnId out;
  for (int i = 0; i < 8; ++i) out.bytes[static_cast<size_t>(i)] = static_cast<uint8_t>(stamp >> (56 - 8 * i));
  std::copy(node.bytes.begin(), node.bytes.end(), out.bytes.begin() + 8);
  std::copy(epoch.bytes.begin(), epoch.bytes.end(), out.bytes.begin() + 24);
  return out;
}

uint64_t TxnId::stamp() const noexcept {
  uint64_t out = 0;
  for (size_t i = 0; i < 8; ++i) out = (out << 8) | bytes[i];
  return out;
}

Bytes encode_intent(const Intent& intent) {
  net::Writer out;
  out.raw(intent_mark);
  out.u8(intent_format);
  out.fixed(intent.id.bytes);
  out.u32(intent.record_slot);
  put_optional(out, intent.kept);
  return out.take();
}

std::optional<Intent> decode_intent(std::span<const uint8_t> bytes) {
  if (bytes.size() < intent_mark.size() || !std::equal(intent_mark.begin(), intent_mark.end(), bytes.begin())) return std::nullopt;
  try {
    net::Reader in(bytes.subspan(intent_mark.size()));
    if (in.u8() != intent_format) return std::nullopt;
    Intent out;
    out.id.bytes = in.fixed<40>();
    out.record_slot = in.u32();
    if (out.record_slot >= max_slots) return std::nullopt;
    out.kept = get_optional(in);
    in.finish();
    return out;
  } catch (const net::DecodeError&) {
    return std::nullopt;
  }
}

Bytes encode_record(const TxnRecord& record) {
  if (record.names.size() != record.values.size()) throw std::invalid_argument("a record's names and values differ in parts");
  net::Writer out;
  out.u8(record_format);
  out.u8(static_cast<uint8_t>(record.state));
  out.u64(record.expiry_stamp);
  out.u64(record.commit_stamp);
  out.u32(static_cast<uint32_t>(record.names.size()));
  for (size_t part = 0; part < record.names.size(); ++part) {
    if (record.names[part].size() != record.values[part].size()) throw std::invalid_argument("a record's part names and values differ in count");
    out.u32(static_cast<uint32_t>(record.names[part].size()));
    for (size_t i = 0; i < record.names[part].size(); ++i) {
      out.bytes(record.names[part][i]);
      put_optional(out, record.values[part][i]);
    }
  }
  return out.take();
}

TxnRecord decode_record(std::span<const uint8_t> bytes) {
  try {
    net::Reader in(bytes);
    if (in.u8() != record_format) throw std::runtime_error("a transaction record in a format this build does not know");
    TxnRecord out;
    const auto state = in.u8();
    if (state < 1 || state > 3) throw std::runtime_error("a transaction record in no known state");
    out.state = static_cast<TxnState>(state);
    out.expiry_stamp = in.u64();
    out.commit_stamp = in.u64();
    const auto parts = in.u32();
    if (parts > max_parts) throw std::runtime_error("a transaction record of more parts than one commit carries");
    for (uint32_t part = 0; part < parts; ++part) {
      const auto count = in.u32();
      if (count > max_names) throw std::runtime_error("a transaction record's part of more names than one commit carries");
      out.names.emplace_back();
      out.values.emplace_back();
      for (uint32_t i = 0; i < count; ++i) {
        out.names.back().push_back(in.bytes(max_name));
        out.values.back().push_back(get_optional(in));
      }
    }
    in.finish();
    return out;
  } catch (const net::DecodeError& error) {
    throw std::runtime_error(std::string("a malformed transaction record: ") + error.what());
  }
}

std::span<const uint8_t> reserved_prefix() noexcept { return prefix; }

bool is_reserved(std::span<const uint8_t> name) noexcept { return name.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), name.begin()); }

Name record_name(const TxnId& id) {
  Name out(prefix.begin(), prefix.end());
  out.insert(out.end(), id.bytes.begin(), id.bytes.end());
  return out;
}

}  // namespace dannan::agree
