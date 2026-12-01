//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// DNS messages on the wire (RFC 1035, with RFC 2782's SRV and RFC 3403's NAPTR), hand-written:
/// a query made, a reply read, names' compression bounded so a pointer never loops.

#include <boost/asio/ip/address.hpp>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace dannan::dns {

/// A record type.
enum class Type : uint16_t { a = 1, ns = 2, cname = 5, soa = 6, ptr = 12, mx = 15, txt = 16, aaaa = 28, srv = 33, naptr = 35 };
/// "A", "AAAA", "SRV", or "TYPE<n>".
std::string type_name(Type type);

/// An SRV record's data (RFC 2782).
struct Srv {
  uint16_t priority = 0;
  uint16_t weight = 0;
  uint16_t port = 0;
  std::string target;
  bool operator==(const Srv&) const = default;
};
/// A NAPTR record's data (RFC 3403).
struct Naptr {
  uint16_t order = 0;
  uint16_t preference = 0;
  std::string flags;
  std::string service;
  std::string regexp;
  std::string replacement;
  bool operator==(const Naptr&) const = default;
};
/// An MX record's data.
struct Mx {
  uint16_t preference = 0;
  std::string exchange;
  bool operator==(const Mx&) const = default;
};
/// An SOA record's data; its minimum bounds a negative answer's life (RFC 2308).
struct Soa {
  std::string mname;
  std::string rname;
  uint32_t serial = 0;
  uint32_t refresh = 0;
  uint32_t retry = 0;
  uint32_t expire = 0;
  uint32_t minimum = 0;
  bool operator==(const Soa&) const = default;
};
/// A TXT record's strings, in order.
struct Txt {
  std::vector<std::string> strings;
  bool operator==(const Txt&) const = default;
};
/// A record of a type not read: its data as it came.
struct Other {
  std::vector<uint8_t> bytes;
  bool operator==(const Other&) const = default;
};

/// One resource record: its owner (lower case, no trailing dot), its type, its TTL and its data.
/// A, AAAA: an address; CNAME, NS, PTR: a name; and the rest by type.
struct Record {
  std::string name;
  Type type = Type::a;
  uint32_t ttl = 0;
  std::variant<boost::asio::ip::address, std::string, Srv, Naptr, Mx, Soa, Txt, Other> data;
};

/// A reply's response codes that matter here.
enum class Rcode : uint8_t { no_error = 0, form_error = 1, server_failure = 2, name_error = 3, not_implemented = 4, refused = 5 };

/// A reply.
struct Message {
  uint16_t id = 0;
  bool response = false;
  bool authoritative = false;
  bool truncated = false;
  bool recursion_available = false;
  uint8_t rcode = 0;
  /// Its question's name (lower case, no trailing dot) and type; a reply carries the one asked.
  std::string question;
  Type question_type = Type::a;
  std::vector<Record> answers;
  std::vector<Record> authority;
};

/// A reply that does not parse, saying where.
class WireError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// A name as compared and cached: lower case, without the trailing dot.
std::string canonical(std::string_view name);

/// A query: one question, recursion desired.
/// @throws std::invalid_argument for a name that cannot be encoded (a label over 63 bytes, the
///   whole over 253, or an empty label).
std::vector<uint8_t> encode_query(uint16_t id, std::string_view name, Type type);

/// Reads a message: its header, one question, its answer and authority sections (the additional
/// section is not read).
/// @throws WireError for anything malformed: a section past the end, a label over 63 bytes, a name
///   over 255, a compression pointer forward or into itself, a record's data shorter than its type
///   needs, or more than one question.
Message decode_message(std::span<const uint8_t> bytes);

/// The name a reverse lookup asks for: "4.3.2.1.in-addr.arpa", or IPv6's nibbles under ip6.arpa.
std::string reverse_name(const boost::asio::ip::address& address);

}  // namespace dannan::dns
