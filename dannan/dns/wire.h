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

#include "dannan/export.h"

namespace dannan::dns {

/// A record type.
enum class Type : uint16_t {
  /// IPv4 address.
  a = 1,
  /// Name server.
  ns = 2,
  /// Alias.
  cname = 5,
  /// Start of authority.
  soa = 6,
  /// Pointer (reverse).
  ptr = 12,
  /// Mail exchange.
  mx = 15,
  /// Text.
  txt = 16,
  /// IPv6 address.
  aaaa = 28,
  /// Service (RFC 2782).
  srv = 33,
  /// Naming authority pointer (RFC 3403).
  naptr = 35
};
/// "A", "AAAA", "SRV", or "TYPE<n>".
DANNAN_API std::string type_name(Type type);

/// An SRV record's data (RFC 2782).
struct DANNAN_API Srv {
  /// Lower is tried first.
  uint16_t priority = 0;
  /// Among equal priorities, the share of choices.
  uint16_t weight = 0;
  /// The port.
  uint16_t port = 0;
  /// The host.
  std::string target;
  /// Equal field by field.
  bool operator==(const Srv&) const = default;
};
/// A NAPTR record's data (RFC 3403).
struct DANNAN_API Naptr {
  /// Lower is used first.
  uint16_t order = 0;
  /// Among equal orders, lower first.
  uint16_t preference = 0;
  /// "S", "A", "U" or "P".
  std::string flags;
  /// "SIP+D2U", say.
  std::string service;
  /// The rewrite, when there is one.
  std::string regexp;
  /// The next name, when there is no rewrite.
  std::string replacement;
  /// Equal field by field.
  bool operator==(const Naptr&) const = default;
};
/// An MX record's data.
struct DANNAN_API Mx {
  /// Lower first.
  uint16_t preference = 0;
  /// The mail host.
  std::string exchange;
  /// Equal field by field.
  bool operator==(const Mx&) const = default;
};
/// An SOA record's data; its minimum bounds a negative answer's life (RFC 2308).
struct DANNAN_API Soa {
  /// The primary server.
  std::string mname;
  /// The administrator's mailbox, as a name.
  std::string rname;
  /// The zone's serial.
  uint32_t serial = 0;
  /// Secondaries' refresh, in seconds.
  uint32_t refresh = 0;
  /// Their retry, in seconds.
  uint32_t retry = 0;
  /// Their expiry, in seconds.
  uint32_t expire = 0;
  /// The negative-caching TTL (RFC 2308), in seconds.
  uint32_t minimum = 0;
  /// Equal field by field.
  bool operator==(const Soa&) const = default;
};
/// A TXT record's strings, in order.
struct DANNAN_API Txt {
  /// Each character-string.
  std::vector<std::string> strings;
  /// Equal field by field.
  bool operator==(const Txt&) const = default;
};
/// A record of a type not read: its data as it came.
struct DANNAN_API Other {
  /// The record's data.
  std::vector<uint8_t> bytes;
  /// Equal field by field.
  bool operator==(const Other&) const = default;
};

/// One resource record: its owner (lower case, no trailing dot), its type, its TTL and its data.
/// A, AAAA: an address; CNAME, NS, PTR: a name; and the rest by type.
struct DANNAN_API Record {
  /// Its owner.
  std::string name;
  /// Its type.
  Type type = Type::a;
  /// Its time to live, in seconds (what is left of it, from the cache).
  uint32_t ttl = 0;
  /// Its data.
  std::variant<boost::asio::ip::address, std::string, Srv, Naptr, Mx, Soa, Txt, Other> data;
};

/// A reply's response codes that matter here.
enum class Rcode : uint8_t {
  /// Answered.
  no_error = 0,
  /// The query was malformed.
  form_error = 1,
  /// SERVFAIL.
  server_failure = 2,
  /// NXDOMAIN.
  name_error = 3,
  /// Not implemented.
  not_implemented = 4,
  /// Refused.
  refused = 5
};

/// A reply.
struct DANNAN_API Message {
  /// Its id: a reply carries the query's.
  uint16_t id = 0;
  /// A reply, not a query.
  bool response = false;
  /// Authoritative.
  bool authoritative = false;
  /// Truncated: ask again over TCP.
  bool truncated = false;
  /// The server recurses.
  bool recursion_available = false;
  /// Its response code (Rcode).
  uint8_t rcode = 0;
  /// Its question's name (lower case, no trailing dot); a reply carries the one asked.
  std::string question;
  /// Its question's type.
  Type question_type = Type::a;
  /// The answer section.
  std::vector<Record> answers;
  /// The authority section (an SOA for a negative answer).
  std::vector<Record> authority;
};

/// A reply that does not parse, saying where.
class DANNAN_API WireError : public std::runtime_error {
 public:
  /// With where and what.
  using std::runtime_error::runtime_error;
};

/// A name as compared and cached: lower case, without the trailing dot.
DANNAN_API std::string canonical(std::string_view name);

/// A query: one question, recursion desired.
/// @throws std::invalid_argument for a name that cannot be encoded (a label over 63 bytes, the
///   whole over 253, or an empty label).
DANNAN_API std::vector<uint8_t> encode_query(uint16_t id, std::string_view name, Type type);

/// Reads a message: its header, one question, its answer and authority sections (the additional
/// section is not read).
/// @throws WireError for anything malformed: a section past the end, a label over 63 bytes, a name
///   over 255, a compression pointer forward or into itself, a record's data shorter than its type
///   needs, or more than one question.
DANNAN_API Message decode_message(std::span<const uint8_t> bytes);

/// The name a reverse lookup asks for: "4.3.2.1.in-addr.arpa", or IPv6's nibbles under ip6.arpa.
DANNAN_API std::string reverse_name(const boost::asio::ip::address& address);

}  // namespace dannan::dns
