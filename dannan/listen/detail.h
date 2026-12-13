//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The listener's own: what it and its streams share. Not for hosted systems.

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/connector.h"
#include "dannan/listen/limits.h"
#include "dannan/listen/listener.h"

namespace dannan::listen {

// One load of the operator's files, as read: the key cleared from memory when the
// last listener lets the load go.
struct Certificates::Material {
  Material() = default;
  ~Material();
  Material(const Material&) = delete;
  Material& operator=(const Material&) = delete;
  std::string chain;
  std::string key;
  std::string client_ca;
  // CertificatePaths' classical pair; empty: none.
  std::string classical_chain;
  std::string classical_key;
};

namespace detail {

// A server context built from one load under one policy, with the ALPN list its
// selection reads.
struct ServerTls {
  explicit ServerTls(boost::asio::ssl::context::method method) : context(method) {}
  boost::asio::ssl::context context;
  std::string alpn_wire;
  bool client_bundle = false;
  // A client context's checks of the server, as its ClientTls said.
  ServerVerify verify = ServerVerify::chain_and_name;
  std::vector<std::array<uint8_t, 32>> pinned;
  std::optional<std::string> sni;
  bool partial_wildcards = false;
  // ClientTls::allow_rsa: this connection may meet an RSA server.
  bool allow_rsa = false;
  // ClientTls::revoked: asked of the server's leaf once its chain is trusted.
  std::function<bool(const identity::Certificate&)> revoked;
  // What the context may use that is not post-quantum, judged after each handshake, and whether
  // it holds a classical certificate of its own (alone, or beside a post-quantum one).
  ClassicalTls classical;
  bool own_classical = false;
};

// The versions and the tuning on a context, either end, without RSA unless `allow_rsa` (a
// connector's, for one connection; never a listener's). Throws std::runtime_error naming
// `who`, never a value.
void apply_tuning(SSL_CTX* native, TlsVersion minimum, const TlsTuning& tuning, const std::string& who, bool allow_rsa = false);

// Whether `key` is post-quantum: ML-DSA or SLH-DSA.
bool post_quantum_key(const EVP_PKEY* key) noexcept;

// Takes `classical` onto `tls`, and judges the certificate its context now holds: a classical one
// needs the certificate Relaxation, and one refused fails with its INFO line, unless it is
// `beside_post_quantum` (CertificatePaths' classical pair), when a refusal is judged per handshake.
// Throws std::runtime_error naming `who`.
void own_certificate(ServerTls& tls, const ClassicalTls& classical, const std::string& who, bool beside_post_quantum = false);

// Whether a finished handshake on `session` served this end's classical certificate.
bool served_classical(const ServerTls& tls, SSL* session) noexcept;

// What a finished handshake on `session` used that is not post-quantum (a classical group, this
// end's classical certificate, the peer's classical leaf), each admitted under its Relaxation in
// `tls.classical`: one WARN per use, naming `peer`. Empty: the connection may go on; otherwise
// why it is refused (no Relaxation, one refused, or a WARN that could not be written).
std::string admit_classical(const ServerTls& tls, SSL* session, const std::string& peer);

// Throws std::runtime_error naming the listener, never a value.
std::shared_ptr<ServerTls> server_tls(const Certificates::Material& material, const TlsPolicy& policy, const std::string& listener);

// A client context (the connector's), as `tls` says: verifying the server against `store`
// (null: only where `tls` reads none), offering `alpn` and, with `material`, a client
// certificate. Throws std::runtime_error naming the connector, never a value.
std::shared_ptr<ServerTls> client_tls(const std::shared_ptr<X509_STORE>& store, const ClientTls& tls, const Certificates::Material* material,
                                      const std::string& connector);

// Runs `fire` on `timer`'s executor once `time` reaches `at`, unless the timer is
// cancelled first. Looks again as the source says (a stepped source moves without
// waking a timer).
void when_time_reaches(const std::shared_ptr<boost::asio::steady_timer>& timer, const contract::TimeSource& time, contract::TimePoint at,
                       std::function<void()> fire);

}  // namespace detail

struct ListenerShared {
  ListenerShared(boost::asio::io_context& io, ListenerConfig given, const contract::TimeSource* source)
      : config(std::move(given)), time(source), acceptor(boost::asio::make_strand(io)) {}

  // The TLS context for the material as it is now, rebuilt after a reload.
  std::shared_ptr<detail::ServerTls> current_tls();

  const ListenerConfig config;
  const contract::TimeSource* const time;
  // On its strand: accept, stop_accepting.
  boost::asio::ip::tcp::acceptor acceptor;
  boost::asio::any_io_executor executor;
  std::function<void(std::shared_ptr<Stream>)> accepted;

  mutable contract::Mutex mutex;
  ListenerCounters counters DANNAN_GUARDED_BY(mutex);
  std::vector<std::weak_ptr<Stream>> open DANNAN_GUARDED_BY(mutex);
  std::optional<Bucket> accept_bucket DANNAN_GUARDED_BY(mutex);
  std::shared_ptr<detail::ServerTls> tls DANNAN_GUARDED_BY(mutex);
  uint64_t tls_generation DANNAN_GUARDED_BY(mutex) = 0;
};

namespace detail {

// Closes every stream `shared` still holds, cleanly within its close bound, and with
// `done` posts it to `executor` once every one has finished: the listener's and the
// connector's close_all.
void close_open(ListenerShared& shared, boost::asio::any_io_executor executor, std::function<void()> done);

}  // namespace detail

}  // namespace dannan::listen
