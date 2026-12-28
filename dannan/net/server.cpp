//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/server.h"

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <cerrno>
#include <cstring>

namespace dannan::net {

namespace asio = boost::asio;

std::string congestion_control_unavailable(int error, const std::string& name) {
  return "peer sockets keep the system congestion control: " + name + " unavailable (" + std::strerror(error) + ")";
}

PeerSocketOutcome peer_socket_options(int fd, const PeerSocketOptions& options) {
  const int on = options.no_delay ? 1 : 0;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
  const int keepalive = options.keepalive ? 1 : 0;
  ::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
  if (options.keepalive) {
    const int idle = static_cast<int>(options.keepalive_idle.count());
    const int interval = static_cast<int>(options.keepalive_interval.count());
    const int count = options.keepalive_count;
#ifdef TCP_KEEPIDLE
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
#else
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof(idle));
#endif
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
  }
  if (options.congestion_control.empty()) return {};
#ifdef TCP_CONGESTION
  const auto& name = options.congestion_control;
  if (::setsockopt(fd, IPPROTO_TCP, TCP_CONGESTION, name.data(), static_cast<socklen_t>(name.size())) == 0) return {.congestion_control = true, .error = 0};
  return {.congestion_control = false, .error = errno};
#else
  return {};
#endif
}

// A connection between accept and authentication. Its socket and its
// bound run on one strand, so the bound's close never races the reads.
struct Server::Handshaking {
  asio::strand<asio::any_io_executor> strand;
  Session::Socket socket;
  // The handshake's bound, on the server's time (0.16.0); on the strand.
  std::shared_ptr<contract::TimeWait> bound;
  Endpoint remote;

  // The family is read before the descriptor is released: arguments of one call have no
  // order, and g++ evaluates these right to left. Asked of the socket as opened, not of
  // the kernel: a peer's reset may already have left it no local address to report.
  static int family_of(const asio::ip::tcp::socket& tcp) {
    boost::system::error_code ec;
    const auto local = tcp.local_endpoint(ec);
    return ec ? AF_INET : local.protocol().family();
  }
  Handshaking(asio::io_context& io, asio::ip::tcp::socket& tcp, Endpoint from) : Handshaking(io, tcp, std::move(from), family_of(tcp)) {}
  Handshaking(asio::io_context& io, asio::ip::tcp::socket& tcp, Endpoint from, int family)
      : strand(asio::make_strand(io.get_executor())),
        socket(strand, Session::Socket::protocol_type(family, SOCK_STREAM), tcp.release()),
        remote(std::move(from)) {}

  // On the strand.
  void close() {
    boost::system::error_code ignored;
    socket.shutdown(asio::socket_base::shutdown_both, ignored);
    socket.close(ignored);
    if (bound) bound->cancel();
  }
};

Server::Server(asio::io_context& io, std::string listen_host, uint16_t port, ServerOptions options, RequestHandler handler, Admitted admitted)
    : Server(
          io, std::move(listen_host), port, std::move(options),
          [handler = std::move(handler)](const membership::NodeRecord& peer, sched::FrameType frame, Message request, Answer&) {
            return handler(peer, frame, request);
          },
          std::move(admitted)) {}

namespace {

ServerOptions checked(ServerOptions options) {
  if (!options.time) throw std::invalid_argument("a server needs a time source (ServerOptions::time)");
  if (!options.log) throw std::invalid_argument("a server needs a log (ServerOptions::log; status::NullSink for none)");
  if (options.credentials.certificate && !options.credentials.certificate->wall)
    throw std::invalid_argument("a certificate credential needs a wall clock (CertificateCredential::wall)");
  return options;
}

}  // namespace

Server::Server(asio::io_context& io, std::string listen_host, uint16_t port, ServerOptions options, DeferringHandler handler, Admitted admitted)
    : _io(io),
      _host(std::move(listen_host)),
      _port(port),
      _options(checked(std::move(options))),
      _log(_options.log, "net"),
      _scheduler(
          _options.routes, _options.limits,
          [this, handler = std::move(handler)](const membership::NodeRecord& peer, sched::FrameType frame, Message request, Answer& answer) {
            try {
              return handler(peer, frame, std::move(request), answer);
            } catch (const std::exception& failure) {
              _log.debug(std::string("RPC handler: ") + failure.what());
              throw;
            }
          },
          _options.time, _options.log, _options.memory, _options.threads, _options.shares),
      _admitted(std::move(admitted)),
      // On a strand: its accept handler and stop()'s close never run at once.
      _acceptor(asio::make_strand(io)) {
  if (!_options.traffic) _options.traffic = std::make_shared<TransportTraffic>();
}

Server::~Server() { stop(); }

void Server::start() {
  const asio::ip::tcp::endpoint endpoint(asio::ip::make_address(_host), _port);
  _acceptor.open(endpoint.protocol());
  _acceptor.set_option(asio::socket_base::reuse_address(_options.reuse_address));
  _acceptor.bind(endpoint);
  _acceptor.listen(_options.backlog > 0 ? _options.backlog : asio::socket_base::max_listen_connections);
  _bound_port = _acceptor.local_endpoint().port();
  accept();
}

void Server::begin_operation() {
  contract::Lock lock(_mutex);
  ++_operations;
}

void Server::end_operation() {
  // Under the lock: stop() may return and this server go the moment the count is seen
  // at zero, and the condition variable with it.
  contract::Lock lock(_mutex);
  --_operations;
  _idle.notify_all();
}

void Server::accept() {
  {
    contract::Lock lock(_mutex);
    if (_stopped) return;
    ++_operations;
  }
  _acceptor.async_accept(_io, [this](boost::system::error_code error, asio::ip::tcp::socket tcp) {
    // A failure the options' fault answers is the accept's own: the socket closes as it goes out of scope.
    if (!error && _options.accept_fault) error = _options.accept_fault();
    // One connection's trouble is that connection's: whatever happens, the
    // listener goes on and this operation ends.
    try {
      if (!error) admit(std::move(tcp));
    } catch (const std::exception& failure) {
      _log.debug(std::string("RPC session: ") + failure.what());
    } catch (...) {
      _log.debug("RPC session: admitting a connection failed");
    }
    if (error == asio::error::operation_aborted) return end_operation();
    if (!error) {
      accept();
      return end_operation();
    }
    // Out of descriptors, say: the listener stays readable, so asking again at
    // once would spin an io thread until one frees. The pause runs its task either way, at its
    // time or at stop()'s expire(), so this operation always ends; accept() refuses once stopped.
    _accept_pause = contract::TimeWait::start(_acceptor.get_executor(), *_options.time, _options.time->now() + _options.accept_pause, [this] {
      accept();
      end_operation();
    });
  });
}

void Server::admit(asio::ip::tcp::socket tcp) {
  if (_options.admit_hook) _options.admit_hook();
  // The handshake's bound runs from its accept.
  const auto bound = _options.time->now() + _options.handshake_timeout;
  boost::system::error_code ec;
  const auto remote = tcp.remote_endpoint(ec);
  if (ec) return;
  std::shared_ptr<Handshaking> connection;
  PeerSocketOutcome applied;
  {
    contract::Lock lock(_mutex);
    // Past the bound the socket closes as it goes out of scope.
    if (_stopped || _handshaking.size() >= _options.max_pre_auth) return;
    applied = peer_socket_options(tcp.native_handle(), _options.socket);
    connection = std::make_shared<Handshaking>(_io, tcp, Endpoint{remote.address().to_string(), remote.port()});
    _handshaking.emplace(connection.get(), connection);
    _operations += 1;
  }
  if (applied.error != 0 && !_warned_of_congestion_control.exchange(true))
    _log.warn(congestion_control_unavailable(applied.error, _options.socket.congestion_control));
  // Before the peer's record is read, so a word of its owner heard meanwhile is known to be later.
  const auto began = _options.time->now();
  asio::dispatch(connection->strand, [this, connection, bound, began] {
    connection->bound = contract::TimeWait::start(connection->strand, *_options.time, bound, [connection] { connection->close(); });
    try {
      async_accept_handshake(connection->socket, _options.credentials, _options.local(), _options.max_frame, connection->remote,
                             [this, connection, began](std::exception_ptr error, Established session) {
                               session.began = began;
                               established(connection, error, std::move(session));
                             });
    } catch (...) {
      established(connection, std::current_exception(), {});
    }
  });
}

void Server::established(const std::shared_ptr<Handshaking>& connection, std::exception_ptr error, Established session) {
  if (connection->bound) connection->bound->cancel();
  bool stopped;
  {
    contract::Lock lock(_mutex);
    _handshaking.erase(connection.get());
    stopped = _stopped;
  }
  // A probe proves the peer is reachable and authentic; it carries nothing.
  if (error || stopped || session.lane == Lane::probe) {
    if (error) {
      try {
        std::rethrow_exception(error);
      } catch (const WireVersionMismatch& mismatch) {
        _options.traffic->wire_mismatches.fetch_add(1, std::memory_order_relaxed);
        const auto who = to_string(*mismatch.peer);
        if (_wire_notices.first(who))
          _log.warn("node " + who.substr(0, 12) + " at " + connection->remote.host + " refused: it speaks wire version " + to_string(mismatch.theirs) +
                    ", this node " + to_string(mismatch.ours));
      } catch (const std::exception& failure) {
        _log.debug(std::string("RPC session: ") + failure.what());
      } catch (...) {
      }
    } else if (!stopped) {
      _log.debug("node connection probe accepted peer=" + to_string(session.peer.id).substr(0, 12) + " remote=" + connection->remote.host);
    }
    connection->close();
    return end_operation();
  }
  _wire_notices.agreed(to_string(session.peer.id));
  // One copy of the peer's record for the session, shared by its requests.
  const auto peer = std::make_shared<const membership::NodeRecord>(session.peer);
  SessionHandlers handlers;
  handlers.request = [this, peer](Frame frame, Reply reply) { _scheduler.submit(peer, std::move(frame), std::move(reply)); };
  handlers.promoted = [this, id = peer->id](uint64_t request_id, sched::FrameType frame) { _scheduler.promote(id, request_id, frame); };
  handlers.cancelled = [this, id = peer->id](uint64_t request_id) { _scheduler.cancel(id, request_id); };
  auto key = std::make_shared<const Session*>(nullptr);
  handlers.closed = [this, key](std::string) {
    {
      contract::Lock lock(_mutex);
      _sessions.erase(*key);
    }
    end_operation();
  };
  SessionOptions options;
  options.memory = _options.memory;
  options.shares = _options.shares;
  options.buffers = _options.buffers;
  options.traffic = _options.traffic;
  options.time = _options.time;
  options.log = _options.log;
  options.max_incomplete_messages = _options.session_limits.max_incomplete_messages;
  options.max_incomplete_bytes = _options.session_limits.max_incomplete_bytes;
  options.max_message_bytes = _options.session_limits.max_message_bytes;
  options.outbound = _options.session_limits.outbound;
  options.answer_progress = _options.session_limits.answer_progress;
  if (const auto linger = _options.session_limits.retire_linger) options.retire_linger = *linger;
  auto established = Session::create(std::move(connection->socket), std::move(session), Role::acceptor, _options.routes, std::move(handlers), options);
  *key = established.get();
  {
    contract::Lock lock(_mutex);
    stopped = _stopped;
    if (!stopped) _sessions.emplace(established.get(), established);
  }
  // Known before its first request can be read: a peer that has authenticated is
  // never refused for not being on the roster yet.
  if (!stopped) {
    _log.info("node connection inbound peer=" + to_string(peer->id).substr(0, 12) + " lane=" + lane_name(established->lane()) +
              " remote=" + connection->remote.host + " advertised=" + peer->host + ":" + std::to_string(peer->port));
    if (_admitted) _admitted(established);
  }
  // The handshake's count passes to the session; its close handler ends it.
  established->start();
  if (stopped) established->close("server stopping");
}

void Server::stop() {
  std::vector<std::shared_ptr<Session>> sessions;
  std::vector<std::shared_ptr<Handshaking>> handshaking;
  bool again;
  {
    contract::Lock lock(_mutex);
    again = _stopped;
    // Stopped already: the acceptor is closed and the sessions told. Only what is still in
    // flight is waited for, and nothing is posted, since a destructor's stop can come after
    // the io has stopped and would wait for ever on a handler that never runs (Louhi,
    // 2026-11-16).
    if (again) {
      _idle.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _operations == 0; });
      return;
    }
    _stopped = true;
    for (auto& [_, session] : _sessions) sessions.push_back(session);
    for (auto& [_, connection] : _handshaking) handshaking.push_back(connection);
    // The acceptor's close below touches this object: counted, so the wait
    // covers it.
    ++_operations;
  }
  if (!again) {
    _log.debug("shutdown: RpcServer::stop begin");
    _log.debug("shutdown: RPC accept thread joining");
  }
  asio::post(_acceptor.get_executor(), [this] {
    boost::system::error_code ignored;
    _acceptor.close(ignored);
    // Expired, not cancelled: its task ends the operation it holds, on a clock that may never move.
    if (_accept_pause) _accept_pause->expire();
    end_operation();
  });
  for (auto& connection : handshaking) asio::post(connection->strand, [connection] { connection->close(); });
  if (!again) {
    _log.debug("shutdown: RPC accept thread joined");
    _log.debug("shutdown: RPC sessions reaping count=" + std::to_string(sessions.size()));
  }
  for (auto& session : sessions) session->close("server stopping");
  {
    contract::Lock lock(_mutex);
    _idle.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _operations == 0; });
  }
  if (!again) _log.debug("shutdown: RPC sessions reaped");
  _scheduler.stop();
  if (!again) _log.debug("shutdown: RpcServer::stop complete");
}

size_t Server::sessions() const {
  contract::Lock lock(_mutex);
  return _sessions.size();
}

WorkStats Server::work_stats() const {
  auto stats = _scheduler.stats();
  stats.sessions = sessions();
  return stats;
}

size_t Server::pre_auth() const {
  contract::Lock lock(_mutex);
  return _handshaking.size();
}

}  // namespace dannan::net
