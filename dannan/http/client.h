//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The HTTP and HTTPS client every project shares (0.13.0, item 24): one exchange within one
/// deadline, names looked up through Dannan's DNS client. No weirdo magic: nothing is refused or
/// added that the caller did not ask for.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/contract/time_source.h"
#include "dannan/dns/resolver.h"
#include "dannan/export.h"
#include "dannan/http/requester.h"
#include "dannan/http/server.h"
#include "dannan/http/upgrade.h"
#include "dannan/listen/connector.h"
#include "dannan/listen/limits.h"

namespace dannan::http {

/// What the client does beyond one plain exchange; each off or unbounded by default.
struct DANNAN_API ClientOptions {
  /// The most body taken; none: no limit. Past it the exchange fails as Fault::invalid.
  std::optional<uint64_t> answer_limit;
  /// Redirects followed (301, 302, 303, 307, 308 with a Location); 0: a 3xx is the answer. 303,
  /// and 301 or 302 of anything but GET or HEAD, follow as GET without the body; 307 and 308 keep
  /// the method and the body.
  uint32_t redirects = 0;
  /// Addresses never dialled (a webhook to a user's URL, say); empty: none refused. Every address
  /// a name resolves to is checked before the dial.
  std::vector<listen::Prefix> refused;
  /// TLS for https: the chain and the name are checked against `tls.trust`, the caller's to name
  /// (the system's roots are listen::ClientTrust(environment); none named, https fails as
  /// unavailable), and every check the caller's to change (listen::ClientTls). server_name is set
  /// from the URL.
  listen::ClientTls tls;
};

/// An HTTP/1.1 client. Each exchange looks its host up through `resolver` (the addresses it
/// returns, in order, never asking twice), dials each in turn past the refused prefixes, takes the
/// handshake for https, sends the request and reads the answer, all within the caller's deadline;
/// the connection closes after, unless upgrade() changed its protocol. Thread-safe.
///
/// @code
/// http::Client client(executor, resolver, {});
/// http::ClientRequest request{http::Verb::get, "https://api.example.org/v1/status"};
/// client.send(std::move(request), std::chrono::seconds(10), executor, [](contract::Outcome<http::ClientResponse> out) {
///   if (out.ok()) use(out.value.status, out.value.body);
/// });
/// @endcode
class DANNAN_API Client final : public Requester, public Upgrader {
 public:
  /// @param resolver looks hosts up; it must outlive the client.
  Client(boost::asio::any_io_executor executor, dns::Resolver& resolver, const contract::TimeSource* time, ClientOptions options = {});
  /// Exchanges still in flight end as the connector's connections close, and so does every stream
  /// upgrade() gave, its calls told Fault::unavailable.
  ~Client() override;
  /// Not copyable.
  Client(const Client&) = delete;
  /// Not copyable.
  Client& operator=(const Client&) = delete;

  /// One exchange within `deadline`, `done` posted to `executor` once. Its fault says which step
  /// failed: invalid (a URL that cannot be used, an answer past answer_limit or one that does not
  /// parse), not_found (no such name), refused (every address refused by the filter), unavailable
  /// (nothing answered: no address connected, or the handshake failed), timed_out.
  void send(ClientRequest request, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            std::function<void(contract::Outcome<ClientResponse>)> done) override;

  /// As send(), asking the server to change protocol (0.15.0; Upgrader::upgrade). Redirects are
  /// followed as ClientOptions::redirects says, each asking again.
  void upgrade(ClientRequest request, std::string protocol, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
               std::function<void(contract::Outcome<ClientUpgrade>)> done) override;

  /// @cond internal
  struct Core;
  /// @endcond

 private:
  std::shared_ptr<Core> _core;
};

/// A URL split for a request.
struct DANNAN_API Url {
  /// "http" or "https".
  std::string scheme;
  /// The host, without brackets.
  std::string host;
  /// The port.
  uint16_t port = 0;
  /// The path and query, "/" when empty.
  std::string target;
};
/// Splits `url`.
/// @throws std::invalid_argument for a scheme other than http or https, no host, a port that is not
///   a number from 1 to 65535, or user information ("user@host": a credential belongs in a field).
DANNAN_API Url parse_url(std::string_view url);
/// `location` (absolute, or relative to `base`) as an absolute URL.
/// @throws std::invalid_argument as parse_url.
DANNAN_API std::string resolve_url(const Url& base, std::string_view location);

}  // namespace dannan::http
