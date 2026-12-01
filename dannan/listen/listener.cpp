//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/listen/listener.h"

#include <sys/socket.h>

#include <atomic>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <cerrno>
#include <chrono>
#include <functional>
#include <future>
#include <stdexcept>
#include <system_error>

#include "dannan/contract/time_wait.h"
#include "dannan/listen/detail.h"
#include "dannan/listen/proxy.h"

namespace dannan::listen {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;

namespace {

// The hosted system's hand-up behind a gate stop_accepting() shuts, so nothing is
// handed up once it has returned, whether or not the acceptor's close has run yet.
// Kept inside the std::function and found again by its type, so the shared state's
// layout (an installed header's) is unchanged within the minor.
struct Gate {
  // Whether the accept loop has begun: claimed once, by the loop's first step or by
  // a stop_accepting() that came first (Lugh: a node whose start failed returns
  // before its io context ever runs).
  enum Loop : int { waiting, running, never };
  std::shared_ptr<std::atomic<bool>> shut;
  std::shared_ptr<std::atomic<int>> loop;
  std::function<void(std::shared_ptr<Stream>)> accepted;
  void operator()(std::shared_ptr<Stream> stream) const {
    if (shut->load()) return stream->abort();
    if (accepted) accepted(std::move(stream));
  }
};

bool gate_shut(const ListenerShared& shared) {
  const auto* gate = shared.accepted.target<Gate>();
  return gate && gate->shut->load();
}

}  // namespace

std::shared_ptr<detail::ServerTls> ListenerShared::current_tls() {
  if (!config.certificates) return nullptr;
  const auto generation = config.certificates->generation();
  const auto material = config.certificates->current();
  contract::Lock lock(mutex);
  if (!tls || tls_generation != generation) {
    tls = detail::server_tls(*material, config.tls, config.name);
    tls_generation = generation;
  }
  return tls;
}

StreamListener::StreamListener(asio::io_context& io, ListenerConfig config, const contract::TimeSource* time)
    : _shared(std::make_shared<ListenerShared>(io, std::move(config), time)) {
  if (_shared->config.accept_rate) {
    contract::Lock lock(_shared->mutex);
    _shared->accept_bucket.emplace(*_shared->config.accept_rate, time->now());
  }
}

StreamListener::~StreamListener() { stop(); }

const ListenerConfig& StreamListener::config() const noexcept { return _shared->config; }

void StreamListener::start(asio::any_io_executor executor, Accepted accepted) {
  // Fails here, not at the first connection, for TLS that cannot be set up.
  (void)_shared->current_tls();
  _shared->executor = std::move(executor);
  auto loop = std::make_shared<std::atomic<int>>(Gate::waiting);
  _shared->accepted = Gate{std::make_shared<std::atomic<bool>>(false), loop, std::move(accepted)};
  auto& acceptor = _shared->acceptor;
  const auto& settings = _shared->config;
  if (settings.inherited) {
    sockaddr_storage address{};
    socklen_t length = sizeof(address);
    if (::getsockname(*settings.inherited, reinterpret_cast<sockaddr*>(&address), &length) != 0)
      throw std::system_error(errno, std::generic_category(), settings.name + ": the inherited socket");
    acceptor.assign(address.ss_family == AF_INET6 ? tcp::v6() : tcp::v4(), *settings.inherited);
  } else {
    const tcp::endpoint endpoint(asio::ip::make_address(settings.host), settings.port);
    acceptor.open(endpoint.protocol());
    acceptor.set_option(tcp::acceptor::reuse_address(settings.reuse_address));
    if (settings.reuse_port) {
#ifdef SO_REUSEPORT
      const int on = 1;
      if (::setsockopt(acceptor.native_handle(), SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) != 0)
        throw std::system_error(errno, std::generic_category(), settings.name + ": SO_REUSEPORT");
#else
      throw std::invalid_argument(settings.name + ": SO_REUSEPORT is not offered here");
#endif
    }
    if (settings.v6_only && endpoint.address().is_v6()) acceptor.set_option(asio::ip::v6_only(*settings.v6_only));
    acceptor.bind(endpoint);
    acceptor.listen(settings.backlog > 0 ? settings.backlog : asio::socket_base::max_listen_connections);
  }
  _port = acceptor.local_endpoint().port();
  _accepting = true;
  asio::post(acceptor.get_executor(), [shared = _shared, loop] {
    // A stop_accepting() that came first has closed the acceptor itself.
    int expected = Gate::waiting;
    if (!loop->compare_exchange_strong(expected, Gate::running)) return;
    accept(shared);
  });
}

void StreamListener::accept(const std::shared_ptr<ListenerShared>& shared) {
  const auto executor = shared->config.strand_per_stream ? asio::any_io_executor(asio::make_strand(shared->executor)) : shared->executor;
  shared->acceptor.async_accept(executor, [shared](const boost::system::error_code& error, tcp::socket socket) {
    if (!shared->acceptor.is_open()) return;
    if (!error) {
      // Every public protocol's small packets go out at once (Lir: Nagle behind the
      // peer's delayed ACK cost an MQTT PUBACK about 40 ms); Stream::set_no_delay undoes it.
      boost::system::error_code ignored;
      socket.set_option(tcp::no_delay(true), ignored);
      served(shared, socket_carrier(std::move(socket)));
    }
    // A failed accept (a descriptor short, say) is that connection's alone.
    accept(shared);
  });
}

void StreamListener::proxied(const std::shared_ptr<ListenerShared>& shared, std::unique_ptr<Carrier> carrier) {
  // One header read exactly, the fixed part then the rest, so no byte of the protocol after it is
  // taken; within the handshake deadline, on the carrier's executor.
  struct Reading : std::enable_shared_from_this<Reading> {
    std::shared_ptr<ListenerShared> shared;
    std::unique_ptr<Carrier> carrier;
    std::array<uint8_t, proxy_v2_fixed> fixed{};
    std::vector<uint8_t> rest;
    std::shared_ptr<contract::TimeWait> deadline;
    bool over = false;

    void read(uint8_t* into, size_t want, size_t got, std::function<void()> then) {
      if (got == want) return then();
      carrier->async_read_some(asio::buffer(into + got, want - got), [self = shared_from_this(), into, want, got, then = std::move(then)](
                                                                         const boost::system::error_code& error, size_t size) mutable {
        if (self->over) return;
        if (error) return self->refuse();
        self->read(into, want, got + size, std::move(then));
      });
    }
    void refuse() {
      if (over) return;
      over = true;
      if (deadline) deadline->cancel();
      {
        contract::Lock lock(shared->mutex);
        ++shared->counters.refused_proxy;
      }
      boost::system::error_code ignored;
      carrier->close(ignored);
    }
    void begin() {
      deadline =
          contract::TimeWait::start(carrier->get_executor(), *shared->time, shared->time->now() + shared->config.handshake_timeout, [weak = weak_from_this()] {
            if (const auto self = weak.lock()) self->refuse();
          });
      read(fixed.data(), fixed.size(), 0, [self = shared_from_this()] {
        size_t length = 0;
        try {
          length = proxy_v2_length(self->fixed);
        } catch (const ProxyError&) {
          return self->refuse();
        }
        self->rest.resize(length);
        self->read(self->rest.data(), length, 0, [self] {
          std::optional<tcp::endpoint> client;
          try {
            client = proxy_v2_source(self->fixed, self->rest);
          } catch (const ProxyError&) {
            return self->refuse();
          }
          self->over = true;
          self->deadline->cancel();
          served(self->shared, std::move(self->carrier), true, client);
        });
      });
    }
  };
  auto reading = std::make_shared<Reading>();
  reading->shared = shared;
  reading->carrier = std::move(carrier);
  const auto executor = reading->carrier->get_executor();
  asio::post(executor, [reading] { reading->begin(); });
}

void StreamListener::served(const std::shared_ptr<ListenerShared>& shared, std::unique_ptr<Carrier> carrier, bool header_read,
                            std::optional<tcp::endpoint> client) {
  boost::system::error_code ignored;
  // Accepted before the acceptor's close ran, after stop_accepting() returned.
  if (gate_shut(*shared)) {
    carrier->close(ignored);
    return;
  }
  const auto& settings = shared->config;
  const auto connected = carrier->remote_endpoint(ignored);
  if (!header_read && !settings.proxies.empty() && within(settings.proxies, unmapped(connected.address()))) return proxied(shared, std::move(carrier));
  // The client a proxy named, or the connection's own peer.
  const auto peer = client.value_or(connected);
  // What refuses at accept closes at once: a hosted system that answers its own
  // "busy" sets these only as a backstop above its own.
  const auto refuse = [&](uint64_t ListenerCounters::* counter) {
    {
      contract::Lock lock(shared->mutex);
      ++(shared->counters.*counter);
    }
    carrier->close(ignored);
  };
  {
    contract::Lock lock(shared->mutex);
    if (settings.max_connections && shared->counters.open >= *settings.max_connections) {
      ++shared->counters.refused_cap;
      carrier->close(ignored);
      return;
    }
    if (shared->accept_bucket && !shared->accept_bucket->take(shared->time->now())) {
      ++shared->counters.refused_rate;
      carrier->close(ignored);
      return;
    }
  }
  if (settings.limits) {
    switch (settings.limits->admit(peer.address())) {
      case Limits::Verdict::admitted:
        break;
      case Limits::Verdict::address:
        return refuse(&ListenerCounters::refused_address);
      case Limits::Verdict::caller:
        return refuse(&ListenerCounters::refused_caller);
    }
  }
  auto stream = std::make_shared<Stream>(Stream::Private{}, std::move(carrier), shared);
  if (client) stream->_peer = *client;
  {
    contract::Lock lock(shared->mutex);
    ++shared->counters.accepted;
    ++shared->counters.open;
    std::erase_if(shared->open, [](const std::weak_ptr<Stream>& each) { return each.expired(); });
    shared->open.push_back(stream);
  }
  const auto hand_up = [shared, stream] {
    if (shared->accepted) shared->accepted(stream);
  };
  if (settings.certificates && !settings.start_tls) {
    // On the stream's strand: the handshake, then the hosted system.
    asio::post(stream->get_executor(), [stream, hand_up] {
      stream->handshake([hand_up](const std::string& why) {
        if (why.empty()) hand_up();
      });
    });
  } else {
    asio::post(stream->get_executor(), hand_up);
  }
}

StreamListener::Injected StreamListener::inject(asio::any_io_executor client, MemoryOptions options) {
  if (!_accepting.load()) throw std::logic_error("listener " + _shared->config.name + ": inject before start() or after stop_accepting()");
  const auto server = _shared->config.strand_per_stream ? asio::any_io_executor(asio::make_strand(_shared->executor)) : _shared->executor;
  auto pair = memory_pair(std::move(client), server, std::move(options));
  // Served on the accept loop's strand, as an accepted socket is.
  asio::post(_shared->acceptor.get_executor(), [shared = _shared, server_end = std::move(pair.server)]() mutable { served(shared, std::move(server_end)); });
  return Injected{std::move(pair.client), std::move(pair.link)};
}

void StreamListener::stop_accepting() {
  // Once: a later call (the destructor's, after stop()) waits on nothing, so a
  // listener outliving its io context's run does not hang.
  if (!_accepting.exchange(false)) return;
  auto shared = _shared;
  const auto close = [shared] {
    boost::system::error_code ignored;
    shared->acceptor.close(ignored);
  };
  // Nothing is handed up after this, whenever the acceptor's close runs.
  if (auto* gate = shared->accepted.target<Gate>()) {
    gate->shut->store(true);
    // The accept loop never began (its io context has not run since start(), Lugh's
    // failed start): it never will touch the acceptor now, so it is closed here.
    int expected = Gate::waiting;
    if (gate->loop->compare_exchange_strong(expected, Gate::never)) return close();
  }
  // The acceptor's strand is on the io context the listener was made with; checked,
  // not assumed (Lir's review), and without one the bounded wait below is taken.
  const auto executor = shared->acceptor.get_executor();
  const auto* strand = executor.target<asio::strand<asio::io_context::executor_type>>();
  asio::io_context* io = strand ? &strand->get_inner_executor().context() : nullptr;
  // Lugh's review: waiting on the acceptor's strand deadlocked where nothing else
  // could run it. With the io context stopped (a listener destroyed after it), no
  // handler runs beside this: closed here. A context stopped for want of work and
  // later restarted on another thread would race this close (Lir's review): a
  // listener is stopped before its io context is run again, not during.
  if (io && io->stopped()) return close();
  // Called on a thread running the io context (a signal handler there, a one-thread
  // context): the close goes on the strand, at once if this is it, and is not waited
  // for; until it runs a connection may reach the backlog, and is closed unserved.
  if (io && io->get_executor().running_in_this_thread()) {
    asio::dispatch(shared->acceptor.get_executor(), close);
    return;
  }
  // From any other thread the acceptor is closed when this returns, so a connect
  // after it is refused; within a bound, as no call waits without one.
  auto closed = std::make_shared<std::promise<void>>();
  auto done = closed->get_future();
  asio::post(shared->acceptor.get_executor(), [close, closed] {
    close();
    closed->set_value();
  });
  (void)done.wait_for(shared->config.stop_wait);
}

void StreamListener::close_all() { close_all({}, {}); }

void StreamListener::close_all(asio::any_io_executor executor, std::function<void()> done) {
  detail::close_open(*_shared, std::move(executor), std::move(done));
}

namespace detail {

void close_open(ListenerShared& shared, asio::any_io_executor executor, std::function<void()> done) {
  std::vector<std::shared_ptr<Stream>> open;
  {
    contract::Lock lock(shared.mutex);
    for (const auto& each : shared.open)
      if (auto stream = each.lock()) open.push_back(std::move(stream));
    shared.open.clear();
  }
  if (done) {
    if (open.empty()) {
      asio::post(executor, std::move(done));
    } else {
      // Told once, when the last of them has finished.
      auto left = std::make_shared<std::atomic<size_t>>(open.size());
      auto once = std::make_shared<std::function<void()>>(std::move(done));
      for (auto& stream : open)
        stream->when_finished([left, once, executor] {
          if (--*left == 0) asio::post(executor, *once);
        });
    }
  }
  for (auto& stream : open) stream->close();
}

}  // namespace detail

void StreamListener::stop() {
  stop_accepting();
  close_all();
}

ListenerCounters StreamListener::counters() const {
  contract::Lock lock(_shared->mutex);
  return _shared->counters;
}

}  // namespace dannan::listen
