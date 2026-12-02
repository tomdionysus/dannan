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
#include "dannan/http/server.h"
#include "dannan/listen/connector.h"
#include "dannan/listen/limits.h"

namespace dannan::http {

/// A request.
struct ClientRequest {
  /// The method.
  Verb method = Verb::get;
  /// "http://host[:port]/target" or "https://...": an IPv6 literal in brackets, the scheme's port by
  /// default.
  std::string url;
  /// The fields sent. Host is set from the URL, and Content-Length from the body; nothing else is
  /// added.
  Headers headers;
  /// The body; empty: none.
  std::string body;
};

/// An answer.
struct ClientResponse {
  /// The status code.
  unsigned status = 0;
  /// Its fields.
  Headers headers;
  /// Its body.
  std::string body;
  /// The URL it came from, after any redirects followed.
  std::string url;
};

/// What the client does beyond one plain exchange; each off or unbounded by default.
struct ClientOptions {
  /// The most body taken; none: no limit. Past it the exchange fails as Fault::invalid.
  std::optional<uint64_t> answer_limit;
  /// Redirects followed (301, 302, 303, 307, 308 with a Location); 0: a 3xx is the answer. 303,
  /// and 301 or 302 of anything but GET or HEAD, follow as GET without the body; 307 and 308 keep
  /// the method and the body.
  uint32_t redirects = 0;
  /// Addresses never dialled (a webhook to a user's URL, say); empty: none refused. Every address
  /// a name resolves to is checked before the dial.
  std::vector<listen::Prefix> refused;
  /// TLS for https: verification of the chain and the name against the system's roots by default,
  /// and every check the caller's to change (listen::ClientTls). server_name is set from the URL.
  listen::ClientTls tls;
};

/// An HTTP/1.1 client. Each exchange looks its host up through `resolver` (the addresses it
/// returns, in order, never asking twice), dials each in turn past the refused prefixes, takes the
/// handshake for https, sends the request and reads the answer, all within the caller's deadline;
/// the connection closes after. Thread-safe.
///
/// @code
/// http::Client client(executor, resolver, {});
/// http::ClientRequest request{http::Verb::get, "https://api.example.org/v1/status"};
/// client.send(std::move(request), std::chrono::seconds(10), executor, [](contract::Outcome<http::ClientResponse> out) {
///   if (out.ok()) use(out.value.status, out.value.body);
/// });
/// @endcode
class Client {
 public:
  /// @param resolver looks hosts up; it must outlive the client.
  Client(boost::asio::any_io_executor executor, dns::Resolver& resolver, ClientOptions options = {},
         const contract::TimeSource* time = &contract::steady_time_source());
  /// Exchanges still in flight end as the connector's connections close.
  ~Client();
  /// Not copyable.
  Client(const Client&) = delete;
  /// Not copyable.
  Client& operator=(const Client&) = delete;

  /// One exchange within `deadline`, `done` posted to `executor` once. Its fault says which step
  /// failed: invalid (a URL that cannot be used, an answer past answer_limit or one that does not
  /// parse), not_found (no such name), refused (every address refused by the filter), unavailable
  /// (nothing answered: no address connected, or the handshake failed), timed_out.
  void send(ClientRequest request, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            std::function<void(contract::Outcome<ClientResponse>)> done);

  /// @cond internal
  struct Core;
  /// @endcond

 private:
  std::shared_ptr<Core> _core;
};

/// A URL split for a request.
struct Url {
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
Url parse_url(std::string_view url);
/// `location` (absolute, or relative to `base`) as an absolute URL.
/// @throws std::invalid_argument as parse_url.
std::string resolve_url(const Url& base, std::string_view location);

}  // namespace dannan::http
