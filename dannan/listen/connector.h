//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <openssl/x509_vfy.h>

#include <array>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/config/environment.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/stream.h"

// The outbound side of dannan::listen (TODO/2026-11-15-p3-stream-connector.md):
// connecting out over TCP or TLS, handing up the same Stream an accepted
// connection is, so a protocol's framing serves both ends. Asked by Lir (its
// client library), Lugh (its publisher and HTTPS exchange) and Mimir.
namespace dannan::identity {
class Certificate;
}

namespace dannan::listen {

struct ListenerShared;
namespace detail {
struct ConnectAttempt;
}

// The CAs a connection's server is checked against, read once and kept in memory, so
// a bad bundle is found when this is made, not at the first connection, and no
// handshake reads a file (Lugh's review). Thread-safe.
class DANNAN_API ClientTrust {
 public:
  /// A PEM bundle of the CAs trusted, and or a hashed directory of them (c_rehash's). Throws
  /// std::invalid_argument when neither is named, and std::runtime_error naming the path when
  /// one given cannot be read. Waits on the device.
  explicit ClientTrust(std::filesystem::path bundle, std::filesystem::path directory = {});
  /// The system's: its default bundle file (SSL_CERT_FILE in `environment` when set; Debian's
  /// /etc/ssl/certs/ca-certificates.crt), or its default directory (SSL_CERT_DIR) when there is
  /// no such file. Which of them is settled here, and reload() reads it again. Throws and waits
  /// as above.
  explicit ClientTrust(const config::Environment& environment);
  ~ClientTrust();
  ClientTrust(const ClientTrust&) = delete;
  ClientTrust& operator=(const ClientTrust&) = delete;

  // Reads the bundle again. On failure keeps what it had and throws as the
  // constructor does. Connections already open keep what they began with.
  void reload();
  // Moves on at each successful load.
  uint64_t generation() const;
  // The bundle read; empty when only a directory is.
  const std::filesystem::path& bundle() const noexcept { return _bundle; }
  // The store as it is now, for a connection to verify against.
  std::shared_ptr<X509_STORE> store() const;

 private:
  const std::filesystem::path _bundle;
  const std::filesystem::path _directory;
  mutable contract::Mutex _mutex;
  std::shared_ptr<X509_STORE> _store DANNAN_GUARDED_BY(_mutex);
  uint64_t _generation DANNAN_GUARDED_BY(_mutex) = 0;
};

// How a connection checks the server it reached (0.13.0, the audit). Whatever is chosen,
// the server's certificate and the verdict on it are kept on the stream (peer_certificate()).
enum class ServerVerify : uint8_t {
  // Its chain against `trust`, and its name against `server_name`: the default.
  chain_and_name,
  // Its chain only, whatever name it carries.
  chain_only,
  // Nothing refused: the verdict is recorded for the caller to judge.
  record_only,
  // Nothing checked (a pinned fingerprint, when set, still is).
  none
};

// TLS out. By default the server's chain is checked against `trust` and its name against
// `server_name` (a DNS name with one wildcard label at most; an IP literal against the
// certificate's IP addresses, and then no SNI is sent, RFC 6066 section 3); every check is
// the caller's to change. No OCSP or CRL check (Lugh's review).
struct DANNAN_API ClientTls {
  // The CAs a chain is checked against, the caller's to name: the system's are
  // ClientTrust(environment), made once and shared. None under chain_and_name or chain_only
  // refuses the connection, saying so; under record_only and none it may be left out.
  std::shared_ptr<const ClientTrust> trust;
  ServerVerify verify = ServerVerify::chain_and_name;
  // SHA-256 thumbprints of the server certificates accepted; set, the server's leaf must be one
  // of them, whatever `verify` says.
  std::vector<std::array<uint8_t, 32>> pinned;
  // The SNI sent, when it should differ from the name checked; an empty string sends none.
  std::optional<std::string> sni;
  // Partial wildcards ("w*.example.com") accepted in the name check.
  bool partial_wildcards = false;
  TlsTuning tuning;
  // The name the server's certificate must carry, also sent as SNI; empty: the host
  // connected to. An IPv6 address is given bare ("::1"), not bracketed: "[::1]" is
  // refused as a name that cannot be checked (Lir's review), as is a scoped one
  // ("fe80::1%eth0", Lugh's). A DNS name's trailing dot is allowed, and left out of the
  // SNI.
  std::string server_name;
  // The client's own chain and key (CertificatePaths::client_ca unused), reloadable as
  // a listener's are; none: no client certificate is offered.
  std::shared_ptr<Certificates> certificate;
  TlsVersion minimum = TlsVersion::tls12;
  // The stack takes no RSA (0.12.3): a server with an RSA key or signature anywhere in its
  // chain, the trust anchor included, is refused, as are RSA handshake signatures and suites.
  // True only for a connection to an external system that forces RSA and cannot change (the
  // maintainer's rule): then the chain and the tuning are taken as they are, for this
  // connection alone. Never for anything the stack runs or serves.
  bool allow_rsa = false;
  // Offered in order; the server's choice is Stream::alpn().
  std::vector<std::string> alpn;
  // Asked of the server's leaf once its chain is trusted: true refuses it as revoked, naming
  // its serial, and a throw refuses it with the reason (the 0.16.0 design, section 3: a stack
  // client wires its RevocationStore here). Empty: nothing is asked. Called on the connection's
  // strand, during the handshake.
  std::function<bool(const identity::Certificate&)> revoked;
};

struct DANNAN_API ConnectorConfig {
  // Names the connector in its counters and its streams (Stream::listener()).
  std::string name;
  // How long a clean close may take before the socket goes anyway.
  std::chrono::milliseconds close_bound{2000};
  // Bytes send() may hold for a slow reader before the stream is closed; zero: no bound.
  size_t outbound_bound = 4u << 20;
  // True: each stream on its own strand of connect()'s executor. False: on that executor
  // as it is given, so a client passing its own strand shares it with its timers and
  // callbacks (Lir's review); the executor must then serialise the attempt and the stream
  // itself, as a strand does.
  bool strand_per_stream = true;
  // For tests: resolves in place of the system's resolver. Empty: the system's.
  std::function<void(const std::string& host, const std::string& port,
                     std::function<void(boost::system::error_code, boost::asio::ip::tcp::resolver::results_type)> done)>
      resolve;
  // For a simulation (TODO/2026-11-20-stack-plan.md, item 17): reaches `host`:`port` in place of
  // resolving and connecting over TCP, telling `done` the carrier made, or none and why (refused).
  // One that never answers is cut by connect()'s deadline, as a TCP connect to a node cut off
  // would be. Empty: TCP.
  using Dial = std::function<void(const std::string& host, uint16_t port, boost::asio::any_io_executor executor,
                                  std::function<void(std::unique_ptr<Carrier>, std::string why)> done)>;
  Dial dial;
};

// An attempt that runs its steps ends in exactly one of connected, refused_resolve,
// refused_connect, handshakes_failed and timed_out (a handshake cut short by the
// deadline is timed out); one refused before it starts (its TLS could not be set up) or
// told that the connector closed is in none.
struct DANNAN_API ConnectorCounters {
  uint64_t attempts = 0;
  uint64_t connected = 0;
  uint64_t refused_resolve = 0;
  uint64_t refused_connect = 0;
  uint64_t handshakes_failed = 0;
  uint64_t timed_out = 0;
  uint64_t closed_clean = 0;
  uint64_t closed_abrupt = 0;
  uint64_t slow_readers = 0;
  uint64_t open = 0;
};

// Connects out. Connecting only: reconnect policy and backoff are the caller's protocol
// state. Thread-safe.
class DANNAN_API StreamConnector {
 public:
  using Connected = std::function<void(std::shared_ptr<Stream>, std::string)>;

  /// On `io`, which outlives it and every stream it makes. `time` is required and outlives it.
  StreamConnector(boost::asio::io_context& io, ConnectorConfig config, const contract::TimeSource* time);
  /// On an executor of an io context, or a strand of one (Lir's review); any other
  /// executor throws std::invalid_argument.
  StreamConnector(boost::asio::any_io_executor executor, ConnectorConfig config, const contract::TimeSource* time);
  // Closes what it made, and tells a connection still being made that it failed. Never
  // waits.
  ~StreamConnector();
  StreamConnector(const StreamConnector&) = delete;
  StreamConnector& operator=(const StreamConnector&) = delete;

  // Resolves `host`, connects to each address in turn, sets TCP_NODELAY, and with `tls`
  // takes the handshake, all within `deadline` on the injected time. `done` is posted to
  // `executor` once: the stream (on its own strand of `executor`, or on it as given), or
  // none and why, naming the host and the step, never a value read. From any thread. With
  // strand_per_stream off, `executor` must serialise the attempt and the stream (a strand),
  // or its deadline and its steps race (Lugh's review).
  void connect(boost::asio::any_io_executor executor, std::string host, uint16_t port, std::optional<ClientTls> tls, std::chrono::milliseconds deadline,
               Connected done);

  // A carrier already connected (StreamListener::inject's client end, a pipe of a test's own)
  // made into this connector's Stream, with `tls`'s handshake as connect() takes it, within
  // `deadline`; `done` posted to `executor` once. The stream runs on the carrier's executor.
  void adopt(boost::asio::any_io_executor executor, std::unique_ptr<Carrier> carrier, std::optional<ClientTls> tls, std::chrono::milliseconds deadline,
             Connected done);
  // StartTLS from the client's side (Kvasir: MySQL's SSLRequest, then the handshake at once):
  // `stream`, one of this connector's in plaintext, takes `tls`'s handshake within `deadline`;
  // `done` on the stream's executor, empty when it completed. Refused for a stream already in TLS.
  void upgrade(std::shared_ptr<Stream> stream, ClientTls tls, std::chrono::milliseconds deadline, std::function<void(std::string)> done);

  // Closes every connection it made, cleanly within the close bound.
  void close_all();
  // The same, and `done` posted to `executor` once every one of them has finished.
  void close_all(boost::asio::any_io_executor executor, std::function<void()> done);

  ConnectorCounters counters() const;
  const ConnectorConfig& config() const noexcept { return _config; }

 private:
  struct Attempts;

  // TLS out as `tls` asks: the context, and the name its server must carry (`host` when the
  // name is not given). Throws std::runtime_error when the context cannot be set up (no trust
  // named for a chain to be checked against, say).
  std::pair<std::shared_ptr<detail::ServerTls>, std::string> client_tls(const ClientTls& tls, const std::string& host) const;
  // A connected carrier made a Stream of `attempt`'s, then its handshake with `context`, then told.
  static void hand_over(const std::shared_ptr<detail::ConnectAttempt>& attempt, std::unique_ptr<Carrier> carrier, std::shared_ptr<detail::ServerTls> context,
                        const std::string& name);

  const ConnectorConfig _config;
  std::shared_ptr<ListenerShared> _shared;
  std::shared_ptr<Attempts> _attempts;
};

}  // namespace dannan::listen
