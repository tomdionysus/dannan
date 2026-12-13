//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/listen/connector.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>

#include <atomic>
#include <boost/asio/connect.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <stdexcept>
#include <tuple>

#include "dannan/identity/certificate.h"
#include "dannan/listen/detail.h"

namespace dannan::listen {

namespace asio = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = asio::ip::tcp;

namespace {

std::shared_ptr<X509_STORE> load_store(const std::filesystem::path& bundle, const std::filesystem::path& directory) {
  std::shared_ptr<X509_STORE> store(X509_STORE_new(), X509_STORE_free);
  if (!store) throw std::runtime_error("cannot make a certificate store");
  const auto load_file = [&](const std::filesystem::path& path) {
    if (X509_STORE_load_file(store.get(), path.c_str()) != 1) {
      ERR_clear_error();
      throw std::runtime_error(path.string() + ": not a PEM certificate bundle");
    }
  };
  // A directory is read lazily by OpenSSL, during handshakes (c_rehash's hashed names), and one
  // that is not there is taken without a word: it is opened here first.
  const auto load_directory = [&](const std::filesystem::path& path) {
    std::error_code unreadable;
    const std::filesystem::directory_iterator opened(path, unreadable);
    if (unreadable) throw std::runtime_error(path.string() + ": not a certificate directory: " + unreadable.message());
    if (X509_STORE_load_path(store.get(), path.c_str()) != 1) {
      ERR_clear_error();
      throw std::runtime_error(path.string() + ": not a certificate directory");
    }
  };
  if (!bundle.empty()) load_file(bundle);
  if (!directory.empty()) load_directory(directory);
  return store;
}

std::filesystem::path named_or(const config::Environment& environment, const char* variable, const char* otherwise) {
  const auto named = environment.get(variable);
  return named && !named->empty() ? std::filesystem::path(*named) : std::filesystem::path(otherwise);
}

// The system's default bundle file, when there is one.
std::filesystem::path system_bundle(const config::Environment& environment) {
  auto file = named_or(environment, X509_get_default_cert_file_env(), X509_get_default_cert_file());
  std::error_code missing;
  return std::filesystem::exists(file, missing) ? file : std::filesystem::path();
}

asio::io_context& context_of(const asio::any_io_executor& executor) {
  if (const auto* plain = executor.target<asio::io_context::executor_type>()) return plain->context();
  if (const auto* strand = executor.target<asio::strand<asio::io_context::executor_type>>()) return strand->get_inner_executor().context();
  throw std::invalid_argument("a stream connector runs on an io context's executor or a strand of one");
}

ListenerConfig listener_config(const ConnectorConfig& config) {
  ListenerConfig out;
  out.name = config.name;
  out.close_bound = config.close_bound;
  out.outbound_bound = config.outbound_bound;
  out.strand_per_stream = config.strand_per_stream;
  return out;
}

}  // namespace

// --- ClientTrust -------------------------------------------------------------------

ClientTrust::ClientTrust(std::filesystem::path bundle, std::filesystem::path directory) : _bundle(std::move(bundle)), _directory(std::move(directory)) {
  if (_bundle.empty() && _directory.empty())
    throw std::invalid_argument("a ClientTrust names a bundle or a directory; the system's is ClientTrust(environment)");
  reload();
}

ClientTrust::ClientTrust(const config::Environment& environment)
    : _bundle(system_bundle(environment)),
      _directory(_bundle.empty() ? named_or(environment, X509_get_default_cert_dir_env(), X509_get_default_cert_dir()) : std::filesystem::path()) {
  reload();
}

ClientTrust::~ClientTrust() = default;

void ClientTrust::reload() {
  auto store = load_store(_bundle, _directory);
  contract::Lock lock(_mutex);
  _store = std::move(store);
  ++_generation;
}

uint64_t ClientTrust::generation() const {
  contract::Lock lock(_mutex);
  return _generation;
}

std::shared_ptr<X509_STORE> ClientTrust::store() const {
  contract::Lock lock(_mutex);
  return _store;
}

namespace detail {

std::shared_ptr<ServerTls> client_tls(const std::shared_ptr<X509_STORE>& store, const ClientTls& tls, const Certificates::Material* material,
                                      const std::string& connector) {
  auto out = std::make_shared<ServerTls>(ssl::context::tls_client);
  SSL_CTX* native = out->context.native_handle();
  apply_tuning(native, tls.minimum, tls.tuning, connector, tls.allow_rsa);
  out->verify = tls.verify;
  out->pinned = tls.pinned;
  out->sni = tls.sni;
  out->partial_wildcards = tls.partial_wildcards;
  out->allow_rsa = tls.allow_rsa;
  out->revoked = tls.revoked;
  // The store is shared, read once (Lugh's review): the context takes a reference. Under
  // record_only and none the chain is still checked when there is a store, for the verdict.
  const bool refusing = tls.verify == ServerVerify::chain_and_name || tls.verify == ServerVerify::chain_only;
  if (refusing && !store) throw std::runtime_error(connector + ": no trust is named to check the server's certificate chain against (ClientTls::trust)");
  if (store) SSL_CTX_set1_cert_store(native, store.get());
  // The stack takes no RSA (0.12.3): nowhere in the chain as built, its trust anchor included,
  // so a factored RSA root vouches for nothing. Under record_only and none the chain the
  // server presented is checked once the handshake ends (Stream::client_handshake).
  SSL_CTX_set_verify(native, refusing ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, tls.allow_rsa ? nullptr : identity::verify_without_rsa);
  const auto& alpn = tls.alpn;
  if (material) {
    boost::system::error_code error;
    out->context.use_certificate_chain(asio::buffer(material->chain), error);
    if (!error) out->context.use_private_key(asio::buffer(material->key), ssl::context::pem, error);
    if (error) throw std::runtime_error(connector + ": cannot use its client certificate");
    own_certificate(*out, tls.tuning.classical, connector);
  } else {
    out->classical = tls.tuning.classical;
  }
  if (!alpn.empty()) {
    for (const auto& protocol : alpn) {
      if (protocol.empty() || protocol.size() > 255) throw std::runtime_error(connector + ": an ALPN protocol name is 1 to 255 bytes");
      out->alpn_wire.push_back(static_cast<char>(protocol.size()));
      out->alpn_wire += protocol;
    }
    if (SSL_CTX_set_alpn_protos(native, reinterpret_cast<const unsigned char*>(out->alpn_wire.data()), static_cast<unsigned>(out->alpn_wire.size())) != 0)
      throw std::runtime_error(connector + ": cannot offer its ALPN protocols");
  }
  return out;
}

}  // namespace detail

// --- StreamConnector ---------------------------------------------------------------

namespace detail {

// One connection being made: told once, whichever of its steps, its deadline or the
// connector's end comes first; a late step's result is dropped.
struct ConnectAttempt {
  ConnectAttempt(asio::any_io_executor on, asio::any_io_executor told, std::shared_ptr<ListenerShared> state, std::string to, uint16_t at,
                 StreamConnector::Connected tell)
      : executor(std::move(on)),
        reply(std::move(told)),
        shared(std::move(state)),
        host(std::move(to)),
        port(at),
        done(std::move(tell)),
        resolver(executor),
        socket(executor),
        timer(std::make_shared<asio::steady_timer>(executor)) {}

  asio::any_io_executor executor;
  asio::any_io_executor reply;
  std::shared_ptr<ListenerShared> shared;
  std::string host;
  uint16_t port;
  StreamConnector::Connected done;
  tcp::resolver resolver;
  tcp::socket socket;
  std::shared_ptr<asio::steady_timer> timer;
  std::atomic<bool> finished{false};
  // On the attempt's executor.
  const char* step = "resolve";
  std::shared_ptr<Stream> stream;

  std::string where() const { return host + ":" + std::to_string(port); }

  void count(uint64_t ListenerCounters::* counter) {
    contract::Lock lock(shared->mutex);
    ++(shared->counters.*counter);
  }

  void fail(std::string why) {
    if (finished.exchange(true)) return;
    timer->cancel();
    boost::system::error_code ignored;
    resolver.cancel();
    socket.close(ignored);
    if (stream) stream->abort();
    asio::post(reply, [done = std::move(done), why = std::move(why)] { done(nullptr, why); });
  }

  void succeed(std::shared_ptr<Stream> made) {
    if (finished.exchange(true)) return made->abort();
    // Counted when told, so an attempt is connected or failed, never both.
    count(&ListenerCounters::accepted);
    timer->cancel();
    asio::post(reply, [done = std::move(done), made = std::move(made)] { done(made, {}); });
  }
};

}  // namespace detail

using Attempt = detail::ConnectAttempt;

struct StreamConnector::Attempts {
  contract::Mutex mutex;
  std::vector<std::weak_ptr<Attempt>> pending DANNAN_GUARDED_BY(mutex);
};

// ListenerCounters keep the connector's counts, so no 0.8 type changes (the design's
// "How it stays a patch"): accepted is connected, refused_caller attempts,
// refused_cap resolution refused, refused_rate connection refused, refused_address
// timed out.
StreamConnector::StreamConnector(asio::io_context& io, ConnectorConfig config, const contract::TimeSource* time)
    : _config(std::move(config)), _shared(std::make_shared<ListenerShared>(io, listener_config(_config), time)), _attempts(std::make_shared<Attempts>()) {}

StreamConnector::StreamConnector(asio::any_io_executor executor, ConnectorConfig config, const contract::TimeSource* time)
    : StreamConnector(context_of(executor), std::move(config), time) {}

StreamConnector::~StreamConnector() {
  std::vector<std::shared_ptr<Attempt>> pending;
  {
    contract::Lock lock(_attempts->mutex);
    for (const auto& each : _attempts->pending)
      if (auto attempt = each.lock()) pending.push_back(std::move(attempt));
    _attempts->pending.clear();
  }
  for (auto& attempt : pending) asio::post(attempt->executor, [attempt] { attempt->fail(attempt->where() + ": the connector was closed"); });
  close_all();
}

void StreamConnector::connect(asio::any_io_executor executor, std::string host, uint16_t port, std::optional<ClientTls> tls, std::chrono::milliseconds deadline,
                              Connected done) {
  const auto on = _config.strand_per_stream ? asio::any_io_executor(asio::make_strand(executor)) : executor;
  auto attempt = std::make_shared<Attempt>(on, executor, _shared, std::move(host), port, std::move(done));
  attempt->count(&ListenerCounters::refused_caller);
  // What TLS needs is checked now, and its files were read when they were made: the
  // handshake reads none.
  std::shared_ptr<detail::ServerTls> context;
  std::string name;
  if (tls) {
    try {
      std::tie(context, name) = client_tls(*tls, attempt->host);
    } catch (const std::exception& error) {
      asio::post(attempt->executor, [attempt, why = std::string(error.what())] { attempt->fail(why); });
      return;
    }
  }
  {
    contract::Lock lock(_attempts->mutex);
    std::erase_if(_attempts->pending, [](const std::weak_ptr<Attempt>& each) { return each.expired(); });
    _attempts->pending.push_back(attempt);
  }
  const auto resolve = _config.resolve;
  const auto dial = _config.dial;
  // The time source outlives every attempt; held by pointer, not a reference to a local
  // (Lir's review).
  const contract::TimeSource* time = _shared->time;
  asio::post(attempt->executor, [attempt, context, name, resolve, dial, deadline, time] {
    // One deadline over every step; a resolver that never answers is not waited for
    // (Lugh's review: getaddrinfo cannot be cancelled), and its late answer is dropped.
    // The deadline holds the attempt until it is told, whatever a step lets go of (a
    // resolver that drops its callback); telling it cancels the timer, which lets go.
    detail::when_time_reaches(attempt->timer, *time, time->now() + deadline, [attempt] {
      if (attempt->finished.load()) return;
      attempt->count(&ListenerCounters::refused_address);
      attempt->fail(attempt->where() + ": did not " + attempt->step + " within the deadline");
    });
    const auto resolved = [attempt, context, name](boost::system::error_code error, tcp::resolver::results_type addresses) {
      asio::post(attempt->executor, [attempt, context, name, error, addresses = std::move(addresses)] {
        if (attempt->finished.load()) return;
        if (error) {
          attempt->count(&ListenerCounters::refused_cap);
          return attempt->fail(attempt->where() + ": did not resolve: " + error.message());
        }
        attempt->step = "connect";
        asio::async_connect(attempt->socket, addresses, [attempt, context, name](boost::system::error_code connected, const tcp::endpoint&) {
          if (attempt->finished.load()) return;
          if (connected) {
            attempt->count(&ListenerCounters::refused_rate);
            return attempt->fail(attempt->where() + ": did not connect: " + connected.message());
          }
          boost::system::error_code ignored;
          attempt->socket.set_option(tcp::no_delay(true), ignored);
          hand_over(attempt, socket_carrier(std::move(attempt->socket)), context, name);
        });
      });
    };
    if (dial) {
      attempt->step = "connect";
      dial(attempt->host, attempt->port, attempt->executor, [attempt, context, name](std::unique_ptr<Carrier> carrier, std::string why) {
        asio::post(attempt->executor, [attempt, context, name, carrier = std::move(carrier), why = std::move(why)]() mutable {
          if (attempt->finished.load()) return;
          if (!carrier) {
            attempt->count(&ListenerCounters::refused_rate);
            return attempt->fail(attempt->where() + ": did not connect: " + why);
          }
          hand_over(attempt, std::move(carrier), context, name);
        });
      });
    } else if (resolve) {
      resolve(attempt->host, std::to_string(attempt->port), resolved);
    } else {
      attempt->resolver.async_resolve(attempt->host, std::to_string(attempt->port), resolved);
    }
  });
}

std::pair<std::shared_ptr<detail::ServerTls>, std::string> StreamConnector::client_tls(const ClientTls& tls, const std::string& host) const {
  const auto material = tls.certificate ? tls.certificate->current() : nullptr;
  const auto store = tls.trust ? tls.trust->store() : nullptr;
  return {detail::client_tls(store, tls, material.get(), _config.name), tls.server_name.empty() ? host : tls.server_name};
}

void StreamConnector::hand_over(const std::shared_ptr<Attempt>& attempt, std::unique_ptr<Carrier> carrier, std::shared_ptr<detail::ServerTls> context,
                                const std::string& name) {
  auto stream = std::make_shared<Stream>(Stream::Private{}, std::move(carrier), attempt->shared);
  {
    contract::Lock lock(attempt->shared->mutex);
    ++attempt->shared->counters.open;
    std::erase_if(attempt->shared->open, [](const std::weak_ptr<Stream>& each) { return each.expired(); });
    attempt->shared->open.push_back(stream);
  }
  if (!context) return attempt->succeed(std::move(stream));
  attempt->step = "complete the TLS handshake";
  attempt->stream = stream;
  stream->client_handshake(std::move(context), name, [attempt, stream](const std::string& why) {
    if (!why.empty()) return attempt->fail(attempt->where() + ": " + why);
    attempt->succeed(stream);
  });
}

void StreamConnector::adopt(asio::any_io_executor executor, std::unique_ptr<Carrier> carrier, std::optional<ClientTls> tls, std::chrono::milliseconds deadline,
                            Connected done) {
  const auto on = carrier->get_executor();
  boost::system::error_code ignored;
  const auto peer = carrier->remote_endpoint(ignored);
  auto attempt = std::make_shared<Attempt>(on, std::move(executor), _shared, peer.address().to_string(), peer.port(), std::move(done));
  attempt->count(&ListenerCounters::refused_caller);
  std::shared_ptr<detail::ServerTls> context;
  std::string name;
  if (tls) {
    try {
      std::tie(context, name) = client_tls(*tls, attempt->host);
    } catch (const std::exception& error) {
      asio::post(attempt->executor, [attempt, why = std::string(error.what())] { attempt->fail(why); });
      return;
    }
  }
  const contract::TimeSource* time = _shared->time;
  asio::post(attempt->executor, [attempt, carrier = std::move(carrier), context, name, deadline, time]() mutable {
    detail::when_time_reaches(attempt->timer, *time, time->now() + deadline, [attempt] {
      if (attempt->finished.load()) return;
      attempt->count(&ListenerCounters::refused_address);
      attempt->fail(attempt->where() + ": did not " + attempt->step + " within the deadline");
    });
    attempt->step = "complete the TLS handshake";
    hand_over(attempt, std::move(carrier), context, name);
  });
}

void StreamConnector::upgrade(std::shared_ptr<Stream> stream, ClientTls tls, std::chrono::milliseconds deadline, std::function<void(std::string)> done) {
  std::shared_ptr<detail::ServerTls> context;
  std::string name;
  try {
    std::tie(context, name) = client_tls(tls, stream->peer().address().to_string());
  } catch (const std::exception& error) {
    asio::post(stream->get_executor(), [done = std::move(done), why = std::string(error.what())] { done(why); });
    return;
  }
  const contract::TimeSource* time = _shared->time;
  asio::dispatch(stream->get_executor(), [stream, context, name, deadline, time, done = std::move(done)]() mutable {
    if (stream->is_tls()) return asio::post(stream->get_executor(), [done = std::move(done)] { done("TLS is already started"); });
    auto timer = std::make_shared<asio::steady_timer>(stream->get_executor());
    std::weak_ptr<Stream> weak = stream;
    detail::when_time_reaches(timer, *time, time->now() + deadline, [weak] {
      if (auto held = weak.lock()) held->abort();
    });
    stream->client_handshake(context, name, [timer, done = std::move(done)](const std::string& why) {
      timer->cancel();
      done(why);
    });
  });
}

void StreamConnector::close_all() { close_all({}, {}); }

void StreamConnector::close_all(asio::any_io_executor executor, std::function<void()> done) {
  detail::close_open(*_shared, std::move(executor), std::move(done));
}

ConnectorCounters StreamConnector::counters() const {
  ListenerCounters kept;
  {
    contract::Lock lock(_shared->mutex);
    kept = _shared->counters;
  }
  ConnectorCounters out;
  out.attempts = kept.refused_caller;
  out.connected = kept.accepted;
  out.refused_resolve = kept.refused_cap;
  out.refused_connect = kept.refused_rate;
  out.timed_out = kept.refused_address;
  out.handshakes_failed = kept.handshakes_failed;
  out.closed_clean = kept.closed_clean;
  out.closed_abrupt = kept.closed_abrupt;
  out.slow_readers = kept.slow_readers;
  out.open = kept.open;
  return out;
}

}  // namespace dannan::listen
