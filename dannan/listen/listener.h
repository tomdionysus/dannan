//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/limits.h"
#include "dannan/listen/memory.h"
#include "dannan/listen/stream.h"

namespace dannan::listen {

struct DANNAN_API ListenerConfig {
  // Names the listener in its counters and its streams.
  std::string name;
  std::string host = "0.0.0.0";
  // Zero: any; port() says which.
  uint16_t port = 0;
  // A listening socket handed in (inherited_socket()), adopted in place of binding;
  // the listener owns it from start().
  std::optional<int> inherited;
  // TLS: the material and the policy. None: plaintext.
  std::shared_ptr<Certificates> certificates;
  TlsPolicy tls;
  // With certificates: TLS comes later, when the hosted system calls start_tls(),
  // rather than at accept (StartTLS).
  bool start_tls = false;
  // The TLS handshake's deadline, at accept or at start_tls().
  std::chrono::milliseconds handshake_timeout{10000};
  // How long a clean close may take before the socket goes anyway (Lir's 2 s).
  std::chrono::milliseconds close_bound{2000};
  // Bytes send() may hold for a slow reader before the stream is closed; zero: no bound.
  size_t outbound_bound = 4u << 20;
  // Optional, off by default: connections open at once, and accepts a second.
  std::optional<size_t> max_connections;
  std::optional<Rate> accept_rate;
  // Shared with the hosted system's other listeners; none: no per-address or
  // per-caller limit.
  std::shared_ptr<Limits> limits;
  // True: each stream on its own strand of start()'s executor. False: on that
  // executor as it is given, for a hosted system that confines its connections to one
  // strand of its own (Lir's review); the executor must then serialise them itself.
  bool strand_per_stream = true;
  // TCP-mode proxies (HAProxy) that send the PROXY protocol's version 2 header first (0.13.0,
  // Ilmarinen's): from a peer within these the header is required, read before anything else
  // (TLS's handshake included) within handshake_timeout, and its client becomes the stream's peer,
  // so limits, forwarded_for and the hosted system see the client. A connection from one of them
  // without a good header is refused and counted; from any other peer, no header is read.
  std::vector<Prefix> proxies;
  // The listening socket (0.13.0, the audit: the caller's, these defaults as before):
  // SO_REUSEADDR, so a restart binds while old connections linger; SO_REUSEPORT, so several
  // processes may share the port; IPV6_V6ONLY on an IPv6 address (none: the system's); and the
  // backlog (0: the system's most). Not applied to an inherited socket.
  bool reuse_address = true;
  bool reuse_port = false;
  std::optional<bool> v6_only;
  int backlog = 0;
  // How long stop_accepting() from a thread outside the io context waits for the acceptor's close.
  std::chrono::milliseconds stop_wait{5000};
};

struct DANNAN_API ListenerCounters {
  uint64_t accepted = 0;
  uint64_t refused_cap = 0;
  uint64_t refused_rate = 0;
  uint64_t refused_address = 0;
  uint64_t refused_caller = 0;
  uint64_t handshakes_failed = 0;
  uint64_t closed_clean = 0;
  uint64_t closed_abrupt = 0;
  uint64_t slow_readers = 0;
  // From a proxy, without a good PROXY header in time.
  uint64_t refused_proxy = 0;
  // Handshakes that served the listener's classical certificate, each WARNed (refused ones
  // are in handshakes_failed instead).
  uint64_t classical_certificates = 0;
  uint64_t open = 0;
};

// The public side's acceptor below the protocols (P3): accept, TLS or StartTLS,
// limits, deadlines on injected time, a bounded close, a stop in two steps and
// binding. Each connection served is handed up as a Stream on a strand of the
// executor given to start(). Parsing what flows over it is the hosted system's.
// Thread-safe.
class DANNAN_API StreamListener {
 public:
  using Accepted = std::function<void(std::shared_ptr<Stream>)>;

  /// Binds nothing until start(). `io` outlives it and every stream it hands up. `time` is required and outlives it.
  StreamListener(boost::asio::io_context& io, ListenerConfig config, const contract::TimeSource* time);
  ~StreamListener();
  StreamListener(const StreamListener&) = delete;
  StreamListener& operator=(const StreamListener&) = delete;

  // Binds (or adopts the inherited socket) and accepts, each connection served handed
  // to `accepted` on its own strand of `executor`. Throws std::system_error when it
  // cannot bind, std::runtime_error for TLS it cannot set up.
  void start(boost::asio::any_io_executor executor, Accepted accepted);
  uint16_t port() const noexcept { return _port.load(); }

  // Stops accepting; what is open stays open, and nothing is handed up after it
  // returns. From any thread, the io context's own included (a signal handler on a
  // one-thread context, Lugh's review), and after the io context has stopped (the
  // destructor's case), or before it has ever run (a start that failed further on,
  // Lugh's review). From a thread outside a running io context the acceptor is closed
  // when it returns, so a connect after it is refused; it waits up to five seconds
  // for the strand. From one of its threads the close is queued and not waited for:
  // until it runs, a connection may reach the backlog, and is closed unserved.
  void stop_accepting();
  // Closes every connection it handed up, cleanly within the close bound.
  void close_all();
  // The same, and `done` posted to `executor` once every one of them has finished
  // (Lir's review: its stop waits for every client to go, bounded by the close bound).
  void close_all(boost::asio::any_io_executor executor, std::function<void()> done);
  // Both, with no window between: for a hosted system that tells its clients nothing.
  void stop();

  ListenerCounters counters() const;
  const ListenerConfig& config() const noexcept;

  // A connection made in memory and served by this listener as an accepted one is: the same
  // limits, counters, TLS or StartTLS, and hand-up to `accepted` on a strand of the listener's
  // executor (TODO/2026-11-20-stack-plan.md, item 17). The test holds the client end, delivering
  // on `client`, and the link (pieces, stall, resume, sever); the server end reports
  // options.client_address as its peer (Lugh's rate limits and X-Forwarded-For key on it). A
  // client that wants a Stream of its own, TLS included, adopts the end with
  // StreamConnector::adopt. Throws std::logic_error before start() or after stop_accepting().
  struct Injected {
    std::unique_ptr<Carrier> client;
    std::shared_ptr<MemoryLink> link;
  };
  Injected inject(boost::asio::any_io_executor client, MemoryOptions options = {});

 private:
  // The accept loop holds only the shared state, never the listener, which may go first.
  static void accept(const std::shared_ptr<ListenerShared>& shared);
  // `header_read`: a proxy's header has been read, naming `client` (none for its LOCAL command).
  static void served(const std::shared_ptr<ListenerShared>& shared, std::unique_ptr<Carrier> carrier, bool header_read = false,
                     std::optional<boost::asio::ip::tcp::endpoint> client = std::nullopt);
  // Reads a proxy's PROXY header, then serves the connection as its client's.
  static void proxied(const std::shared_ptr<ListenerShared>& shared, std::unique_ptr<Carrier> carrier);

  std::shared_ptr<ListenerShared> _shared;
  std::atomic<uint16_t> _port{0};
  std::atomic<bool> _accepting{false};
};

}  // namespace dannan::listen
