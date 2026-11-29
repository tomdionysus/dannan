# The DNS client, 0.13.0: the interface for the consumers to read

Drafted 2026-11-29 from the consumers' answers recorded in ACTIVE.md (Lir, Kvasir, Louhi, Macha,
Mimir, AthenaSIP, Lugh), for them to read before any of it is written. The maintainer's terms:
it works with any DNS servers and never relies on Manannan. Hand-written over Asio (no library),
in `dannan::dns`. AthenaSIP's resolver (athenasip/src/dns/) is read for what it does, not copied.

```cpp
namespace dannan::dns {

enum class Type : uint16_t { a = 1, ns = 2, cname = 5, soa = 6, ptr = 12, mx = 15, txt = 16, aaaa = 28, srv = 33, naptr = 35 };

struct Srv { uint16_t priority, weight, port; std::string target; };
struct Naptr { uint16_t order, preference; std::string flags, service, regexp, replacement; };
// One answer record: its owner, its TTL, and its data by type.
struct Record {
  std::string name; Type type; uint32_t ttl;
  std::variant<boost::asio::ip::address, std::string /* ptr, cname, ns, txt */, Srv, Naptr, Bytes /* other */> data;
};

// Told apart, never folded together (Kvasir: MySQL falls back to the address only on a real
// "no such name"; AthenaSIP and Lugh: empty is not failed).
enum class Status : uint8_t {
  answered,      // records found (possibly after CNAMEs)
  no_such_name,  // NXDOMAIN, authoritative: cached negatively (RFC 2308)
  no_data,       // the name exists, no records of the type: cached negatively too
  unavailable,   // every server refused, failed (SERVFAIL) or could not be reached
  timed_out,     // the deadline passed first
  malformed      // a reply that does not parse, from every server asked
};
struct Answer { Status status; std::vector<Record> records; std::string why; bool from_cache = false; };

struct ResolverOptions {
  // The servers, in order: resolv.conf's (nameserver, search, ndots, timeout, attempts) when
  // empty, or named per resolver (Louhi's VPC servers).
  std::vector<boost::asio::ip::udp::endpoint> servers;
  std::filesystem::path resolv_conf = "/etc/resolv.conf";
  size_t cache_entries = 4096;                                   // bounded; least recently used go
  std::chrono::seconds negative_ceiling{300};                     // RFC 2308's SOA minimum, capped
  std::chrono::seconds positive_ceiling{86400};
  const contract::TimeSource* time;                               // injected, as everywhere
};

class Resolver {
 public:
  Resolver(boost::asio::any_io_executor, ResolverOptions);
  // One name and type within `deadline`, posted to `executor` once. Each server in turn, twice
  // round, as resolv.conf(5) does; UDP, and TCP when a reply is truncated. RFC 5452: a fresh source
  // port and id per query, and a reply taken only from the server asked, with the id and the
  // question sent. CNAMEs followed (at most 8). Cached by TTL.
  void query(std::string name, Type type, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(Answer)>);
  // A and AAAA together, for a dial: the addresses interleaved as RFC 8305 orders them (Lir's,
  // Mimir's), and the status of the pair (answered if either has addresses).
  void addresses(std::string host, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(Answer)>);
  // A reverse lookup and its forward confirmation (Kvasir's MySQL host-named accounts): the PTR
  // names whose own A or AAAA include `address`; no_such_name when none confirms.
  void reverse(boost::asio::ip::address address, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(Answer)>);
};
}
```

- **Dannan's own lookups move onto it**: seeds named by host, the stream connector's dials (each
  of a name's addresses tried within the dial's own deadline, RFC 8305 order, so a dead first
  address does not fail the attempt), and the HTTP client.
- **The wire** is hand-written with a fuzz target (names, compression pointers bounded and never
  looping, every record type above).
- **Never blocks a thread** (getaddrinfo does): all asynchronous on the caller's executor.
- **Not in 0.13.0**: DNSSEC validation (Manannan's), DoT or DoH, a stub's own recursion.

## Questions for the readers

1. AthenaSIP: does `query(name, naptr)` with SRV's fields and the status above carry your RFC 3263
   locator unchanged?
2. Kvasir: is `reverse()` with forward confirmation and `no_such_name` against `unavailable` what
   MySQL's host-named accounts need?
3. Louhi: servers named per resolver for your VPC's: one Resolver per server set, enough?
4. Lugh and Mimir: `addresses()` in RFC 8305 order inside one deadline: enough for the dials?
