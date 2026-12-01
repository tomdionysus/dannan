//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/dns/wire.h"

#include <algorithm>
#include <cctype>

namespace dannan::dns {
namespace {

struct Reader {
  std::span<const uint8_t> bytes;
  size_t at = 0;

  void need(size_t count) const {
    if (count > bytes.size() || at > bytes.size() - count) throw WireError("a DNS message ends early, at byte " + std::to_string(at));
  }
  uint8_t u8() {
    need(1);
    return bytes[at++];
  }
  uint16_t u16() {
    need(2);
    const auto out = static_cast<uint16_t>((bytes[at] << 8) | bytes[at + 1]);
    at += 2;
    return out;
  }
  uint32_t u32() {
    need(4);
    const auto out = (uint32_t{bytes[at]} << 24) | (uint32_t{bytes[at + 1]} << 16) | (uint32_t{bytes[at + 2]} << 8) | uint32_t{bytes[at + 3]};
    at += 4;
    return out;
  }
  std::string text() {
    const auto length = u8();
    need(length);
    std::string out(reinterpret_cast<const char*>(bytes.data() + at), length);
    at += length;
    return out;
  }

  // A name, following compression pointers: each must point before the label that holds it, so
  // a pointer can never loop, and the name is bounded at 255 bytes.
  std::string name() {
    std::string out;
    size_t position = at;
    bool jumped = false;
    size_t wire_length = 0;
    for (;;) {
      if (position >= bytes.size()) throw WireError("a DNS name runs past the message");
      const auto length = bytes[position];
      if ((length & 0xC0) == 0xC0) {
        if (position + 1 >= bytes.size()) throw WireError("a DNS compression pointer runs past the message");
        const size_t target = ((length & 0x3F) << 8) | bytes[position + 1];
        if (target >= position) throw WireError("a DNS compression pointer points forward");
        if (!jumped) at = position + 2;
        jumped = true;
        position = target;
        continue;
      }
      if (length & 0xC0) throw WireError("a DNS label of a reserved kind");
      if (length == 0) {
        if (!jumped) at = position + 1;
        return out;
      }
      if (length > 63) throw WireError("a DNS label over 63 bytes");
      if (position + 1 + length > bytes.size()) throw WireError("a DNS label runs past the message");
      wire_length += length + 1;
      if (wire_length > 255) throw WireError("a DNS name over 255 bytes");
      if (!out.empty()) out += '.';
      for (size_t i = 0; i < length; ++i) out += static_cast<char>(std::tolower(bytes[position + 1 + i]));
      position += 1 + length;
    }
  }

  Record record() {
    Record out;
    out.name = name();
    out.type = static_cast<Type>(u16());
    (void)u16();  // the class
    out.ttl = u32();
    const auto length = u16();
    need(length);
    const auto end = at + length;
    switch (out.type) {
      case Type::a: {
        if (length != 4) throw WireError("an A record's data is not four bytes");
        boost::asio::ip::address_v4::bytes_type v4;
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), 4, v4.begin());
        out.data = boost::asio::ip::address(boost::asio::ip::address_v4(v4));
        break;
      }
      case Type::aaaa: {
        if (length != 16) throw WireError("an AAAA record's data is not sixteen bytes");
        boost::asio::ip::address_v6::bytes_type v6;
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), 16, v6.begin());
        out.data = boost::asio::ip::address(boost::asio::ip::address_v6(v6));
        break;
      }
      case Type::cname:
      case Type::ns:
      case Type::ptr:
        out.data = name();
        break;
      case Type::mx: {
        Mx mx;
        mx.preference = u16();
        mx.exchange = name();
        out.data = std::move(mx);
        break;
      }
      case Type::srv: {
        Srv srv;
        srv.priority = u16();
        srv.weight = u16();
        srv.port = u16();
        srv.target = name();
        out.data = std::move(srv);
        break;
      }
      case Type::naptr: {
        Naptr naptr;
        naptr.order = u16();
        naptr.preference = u16();
        naptr.flags = text();
        naptr.service = text();
        naptr.regexp = text();
        naptr.replacement = name();
        out.data = std::move(naptr);
        break;
      }
      case Type::soa: {
        Soa soa;
        soa.mname = name();
        soa.rname = name();
        soa.serial = u32();
        soa.refresh = u32();
        soa.retry = u32();
        soa.expire = u32();
        soa.minimum = u32();
        out.data = std::move(soa);
        break;
      }
      case Type::txt: {
        Txt txt;
        while (at < end) txt.strings.push_back(text());
        out.data = std::move(txt);
        break;
      }
      default:
        out.data = Other{std::vector<uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(end))};
        at = end;
        break;
    }
    if (at > end) throw WireError("a DNS record's data is longer than its length says");
    if (out.type == Type::a || out.type == Type::aaaa) at = end;
    if (at != end) throw WireError("a DNS record's data is shorter than its length says");
    return out;
  }
};

}  // namespace

std::string type_name(Type type) {
  switch (type) {
    case Type::a:
      return "A";
    case Type::ns:
      return "NS";
    case Type::cname:
      return "CNAME";
    case Type::soa:
      return "SOA";
    case Type::ptr:
      return "PTR";
    case Type::mx:
      return "MX";
    case Type::txt:
      return "TXT";
    case Type::aaaa:
      return "AAAA";
    case Type::srv:
      return "SRV";
    case Type::naptr:
      return "NAPTR";
  }
  return "TYPE" + std::to_string(static_cast<uint16_t>(type));
}

std::string canonical(std::string_view name) {
  std::string out(name);
  while (!out.empty() && out.back() == '.') out.pop_back();
  for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::vector<uint8_t> encode_query(uint16_t id, std::string_view name, Type type) {
  const auto clean = canonical(name);
  if (clean.size() > 253) throw std::invalid_argument("a DNS name over 253 bytes");
  std::vector<uint8_t> out{static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id), 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
  size_t from = 0;
  while (!clean.empty() && from <= clean.size()) {
    const auto dot = clean.find('.', from);
    const auto label = std::string_view(clean).substr(from, dot == std::string::npos ? std::string::npos : dot - from);
    if (label.empty()) throw std::invalid_argument("a DNS name with an empty label: " + clean);
    if (label.size() > 63) throw std::invalid_argument("a DNS label over 63 bytes in " + clean);
    out.push_back(static_cast<uint8_t>(label.size()));
    out.insert(out.end(), label.begin(), label.end());
    if (dot == std::string::npos) break;
    from = dot + 1;
  }
  out.push_back(0);
  const auto code = static_cast<uint16_t>(type);
  out.insert(out.end(), {static_cast<uint8_t>(code >> 8), static_cast<uint8_t>(code), 0, 1});
  return out;
}

Message decode_message(std::span<const uint8_t> bytes) {
  Reader in{bytes};
  Message out;
  out.id = in.u16();
  const auto flags = in.u16();
  out.response = flags & 0x8000;
  out.authoritative = flags & 0x0400;
  out.truncated = flags & 0x0200;
  out.recursion_available = flags & 0x0080;
  out.rcode = static_cast<uint8_t>(flags & 0x000F);
  const auto questions = in.u16();
  const auto answers = in.u16();
  const auto authority = in.u16();
  (void)in.u16();
  if (questions > 1) throw WireError("a DNS reply with more than one question");
  if (questions == 1) {
    out.question = in.name();
    out.question_type = static_cast<Type>(in.u16());
    (void)in.u16();
  }
  // A truncated reply's sections may end early: what is whole is read, and the rest asked over TCP.
  try {
    for (uint16_t i = 0; i < answers; ++i) out.answers.push_back(in.record());
    for (uint16_t i = 0; i < authority; ++i) out.authority.push_back(in.record());
  } catch (const WireError&) {
    if (!out.truncated) throw;
  }
  return out;
}

std::string reverse_name(const boost::asio::ip::address& address) {
  std::string out;
  if (address.is_v4()) {
    const auto bytes = address.to_v4().to_bytes();
    for (auto it = bytes.rbegin(); it != bytes.rend(); ++it) out += std::to_string(*it) + ".";
    return out + "in-addr.arpa";
  }
  static constexpr char digits[] = "0123456789abcdef";
  const auto bytes = address.to_v6().to_bytes();
  for (auto it = bytes.rbegin(); it != bytes.rend(); ++it) {
    out += digits[*it & 0x0F];
    out += '.';
    out += digits[*it >> 4];
    out += '.';
  }
  return out + "ip6.arpa";
}

}  // namespace dannan::dns
