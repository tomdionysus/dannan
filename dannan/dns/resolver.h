//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The DNS client every project on Dannan shares (0.13.0; TODO/2026-11-29-dns-client.md): any
/// servers, asynchronous on the caller's executor within a deadline, cached by TTL.

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/udp.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/dns/wire.h"
#include "dannan/export.h"
#include "dannan/storage/file_system.h"

namespace dannan::dns {

/// How a lookup ended. Told apart, never folded together (Kvasir: MySQL falls back to the address
/// only on a real "no such name"; AthenaSIP and Lugh: empty is not failed).
enum class Status : uint8_t {
  /// Records found (possibly after CNAMEs).
  answered,
  /// NXDOMAIN: no such name; cached negatively (RFC 2308).
  no_such_name,
  /// The name exists with no records of the type; cached negatively too.
  no_data,
  /// Every server refused, failed (SERVFAIL) or could not be reached.
  unavailable,
  /// The deadline passed first.
  timed_out,
  /// A reply that does not parse, from every server asked.
  malformed,
};
/// "answered", "no_such_name", and so on.
DANNAN_API const char* status_name(Status status) noexcept;

/// What a lookup found.
struct DANNAN_API Answer {
  /// How it ended.
  Status status = Status::unavailable;
  /// The records of the type asked (after any CNAMEs), in the order given.
  std::vector<Record> records;
  /// Why, for a person, when not answered.
  std::string why;
  /// Whether it came from the cache.
  bool from_cache = false;
};

/// The servers and the rules: resolv.conf(5)'s, or the caller's.
struct DANNAN_API ResolverOptions {
  /// The servers, in order; empty: resolv_conf's nameserver lines.
  std::vector<boost::asio::ip::udp::endpoint> servers;
  /// Read for its servers when none is given, and for search, ndots, timeout and attempts.
  std::filesystem::path resolv_conf = "/etc/resolv.conf";
  /// Domains tried for a name with fewer dots than `ndots`; empty: resolv_conf's search line
  /// (only when the servers come from it too).
  std::vector<std::string> search;
  /// resolv.conf's ndots (1 when it does not say).
  uint32_t ndots = 1;
  /// One try's wait for a server's reply (resolv.conf's timeout, 5 s when it does not say).
  std::chrono::milliseconds try_timeout{5000};
  /// Rounds over the servers (resolv.conf's attempts, 2 when it does not say).
  uint32_t attempts = 2;
  /// CNAMEs followed at most.
  uint32_t cname_chain = 8;
  /// Answers cached at most; the least recently used go first. 0: no cache.
  size_t cache_entries = 4096;
  /// A negative answer is cached for its SOA's minimum, at most this (RFC 2308).
  std::chrono::seconds negative_ceiling{300};
  /// A positive one for its records' least TTL, at most this.
  std::chrono::seconds positive_ceiling{86400};
  /// The time deadlines and TTLs are kept on.
  const contract::TimeSource* time = nullptr;  // Required: the root's clock; null is std::invalid_argument.
  /// Where each query's id is drawn (RFC 5452: an id a stranger can guess lets it answer).
  crypto::Entropy* entropy = nullptr;  // Required: the root's; null is std::invalid_argument.
  /// What resolv_conf is read through.
  storage::FileSystem* files = nullptr;  // Required: the root's; null is std::invalid_argument.
};

/// The servers and rules a resolv.conf names: nameserver, search, domain, and options ndots,
/// timeout and attempts. Lines it does not know are skipped.
DANNAN_API ResolverOptions read_resolv_conf(const std::string& text, ResolverOptions base = {});

/// A DNS client. Never blocks a thread: every lookup is asynchronous, on UDP from a fresh port with a
/// fresh id (RFC 5452), and on TCP when a reply is truncated; a reply is taken only from the server
/// asked, with the id and question sent. Each server in turn, `attempts` rounds, as resolv.conf(5)
/// does. Thread-safe; its sockets run on the executor it was made with.
///
/// @code
/// dns::ResolverOptions options;
/// options.time = &steady;  // the root's ports
/// options.entropy = &suite.entropy;
/// options.files = &files;
/// dns::Resolver resolver(executor, options);
/// resolver.addresses("db.example.org", std::chrono::seconds(2), executor, [](dns::Answer answer) {
///   if (answer.status == dns::Status::answered) { /* dial each, in order */ }
/// });
/// @endcode
class DANNAN_API Resolver {
 public:
  /// @throws std::invalid_argument without a time source, an entropy or a file system.
  /// @throws std::runtime_error when no servers are given and resolv_conf names none.
  Resolver(boost::asio::any_io_executor executor, ResolverOptions options);
  /// Lookups in flight run on to their ends (they hold what they use), but a reverse() still
  /// confirming its names must not outlive the resolver.
  ~Resolver();
  /// Not copyable.
  Resolver(const Resolver&) = delete;
  /// Not copyable.
  Resolver& operator=(const Resolver&) = delete;

  /// One name and type within `deadline`, `done` posted to `executor` once. CNAMEs followed.
  void query(std::string name, Type type, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Answer)> done);
  /// AAAA and A together, for a dial: the addresses interleaved as RFC 8305 orders them, IPv6 first,
  /// and answered if either has any. An address literal answers itself.
  void addresses(std::string host, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Answer)> done);
  /// A reverse lookup and its forward confirmation (Kvasir's host-named accounts): the PTR names whose
  /// own addresses include `address`, as records; no_such_name when none confirms.
  void reverse(boost::asio::ip::address address, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Answer)> done);

  /// The servers and rules in use.
  const ResolverOptions& options() const noexcept;

  /// @cond internal
  struct Core;
  /// @endcond

 private:
  std::shared_ptr<Core> _core;
};

}  // namespace dannan::dns
