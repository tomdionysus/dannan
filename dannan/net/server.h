//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"
#include "dannan/export.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/net/scheduler.h"
#include "dannan/net/session.h"
#include "dannan/net/socket_options.h"
#include "dannan/net/wire_notices.h"
#include "dannan/status/log.h"

namespace dannan::net {

/// What became of the congestion control a peer socket was asked to use.
struct DANNAN_API PeerSocketOutcome {
  bool congestion_control = false;  ///< The socket has the one asked for.
  /// Why it does not, an errno; 0 when none was asked for, or the platform has no choice of one.
  int error = 0;
};
/// Applies `options` to a peer socket. It logs nothing: the Server and the Client each warn once of a
/// congestion control they could not have, so every node in a process says so in its own log.
DANNAN_API PeerSocketOutcome peer_socket_options(int fd, const PeerSocketOptions& options = {});
DANNAN_API std::string congestion_control_unavailable(int error, const std::string& name = "bbr");

struct DANNAN_API ServerOptions {
  // How this node proves itself and checks its peers.
  Credentials credentials;
  // The node's current record, read at each handshake.
  std::function<membership::NodeRecord()> local;
  size_t max_frame = 256 * 1024;
  std::shared_ptr<const RouteTable> routes;
  ServerLimits limits;
  sched::RetainedMemoryLedger* memory = nullptr;
  // The node's shares for background work (0.16.0), read at each turn; outlive this. None: the defaults.
  const sched::Shares* shares = nullptr;
  // The node's transfer buffers, for its sessions; none, plain allocation.
  std::shared_ptr<sched::BufferPool> buffers;
  std::shared_ptr<TransportTraffic> traffic;
  const contract::TimeSource* time = nullptr;  ///< Required: the root's clock; null is std::invalid_argument.
  // Where the server writes its journal lines. Required; null is std::invalid_argument.
  std::shared_ptr<status::LogSink> log;
  // Where the workers' faults are recorded; none, nowhere readable.
  supervise::SupervisedThreads* threads = nullptr;
  // Connections accepted and not yet authenticated; past it a new one is
  // closed at once, so unauthenticated sockets cost bounded resources. 256 by default (0.13.0, the
  // audit: 8 dropped honest peers when many nodes restarted together, two lanes each).
  size_t max_pre_auth = 256;
  // What each accepted session holds of a peer's messages.
  SessionLimits session_limits;
  // Called as each connection is admitted; a test's way to make admitting fail.
  std::function<void()> admit_hook;
  // How long an accepted connection has to authenticate, on `time` (0.16.0: on `time`, not the real clock).
  std::chrono::milliseconds handshake_timeout{5000};
  // How long the listener waits, on `time`, before accepting again after an accept failed (out of descriptors,
  // say), rather than spin an io thread while the listener stays readable (0.16.0).
  std::chrono::milliseconds accept_pause{100};
  // Asked after each accept that succeeded; an error it answers is taken as the accept's own, so the socket
  // closes and the pause follows. A test's way to fail an accept, which running out of descriptors, a
  // process-wide state, cannot do deterministically (0.16.0).
  std::function<boost::system::error_code()> accept_fault;
  // What each accepted peer socket is given.
  PeerSocketOptions socket;
  // SO_REUSEADDR on the listening socket, so a restart binds while old connections linger.
  bool reuse_address = true;
  // The listen backlog; 0: the system's most.
  int backlog = 0;
};

// Accepts peers' connections, authenticates them, and serves their requests
// through the scheduler. An established session is offered to `admitted`
// (the client, so it can call back over it); a probe is closed once it has
// authenticated. Thread-safe.
class DANNAN_API Server {
 public:
  using Admitted = std::function<void(const std::shared_ptr<Session>&)>;

  Server(boost::asio::io_context& io, std::string listen_host, uint16_t port, ServerOptions options, DeferringHandler handler, Admitted admitted = {});
  Server(boost::asio::io_context& io, std::string listen_host, uint16_t port, ServerOptions options, RequestHandler handler, Admitted admitted = {});
  ~Server();
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  // Binds and starts accepting. Throws if the address cannot be bound.
  void start();
  // Stops accepting, closes every connection and session, waits for their
  // handlers, stops the scheduler. Must not run on the io context's only
  // thread.
  void stop();

  uint16_t bound_port() const noexcept { return _bound_port; }
  size_t sessions() const;
  size_t pre_auth() const;
  WorkStats work_stats() const;
  // Where the node's client sends requests that arrive on the sessions it
  // dialled, so every request is served by the same workers.
  RequestScheduler& scheduler() noexcept { return _scheduler; }
  const std::shared_ptr<TransportTraffic>& traffic() const noexcept { return _options.traffic; }

 private:
  struct Handshaking;

  void accept();
  void admit(boost::asio::ip::tcp::socket tcp);
  void established(const std::shared_ptr<Handshaking>& connection, std::exception_ptr error, Established session);
  // Every asynchronous operation that will touch this object is counted;
  // stop() waits for the count to reach zero.
  void begin_operation();
  void end_operation();

  boost::asio::io_context& _io;
  const std::string _host;
  const uint16_t _port;
  ServerOptions _options;
  const status::ScopedLogger _log;
  RequestScheduler _scheduler;
  Admitted _admitted;
  boost::asio::ip::tcp::acceptor _acceptor;
  // The pause after a failed accept, on the acceptor's strand; stop() expires it.
  std::shared_ptr<contract::TimeWait> _accept_pause;
  uint16_t _bound_port = 0;

  mutable contract::Mutex _mutex;
  std::condition_variable _idle;
  std::map<const Session*, std::shared_ptr<Session>> _sessions DANNAN_GUARDED_BY(_mutex);
  std::map<const Handshaking*, std::shared_ptr<Handshaking>> _handshaking DANNAN_GUARDED_BY(_mutex);
  size_t _operations DANNAN_GUARDED_BY(_mutex) = 0;
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
  // The congestion control's absence is warned of once.
  std::atomic<bool> _warned_of_congestion_control{false};
  WireNotices _wire_notices;
};

}  // namespace dannan::net
