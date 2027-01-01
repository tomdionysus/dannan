//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The HTTP server every project on Dannan shares (0.13.0, item 24; TODO/2026-11-29-http-core.md):
/// routes, bodies streamed both ways, bounds and deadlines on every wait, and a health route.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/ip/address.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/http/fields.h"
#include "dannan/http/representation.h"
#include "dannan/json/json.h"
#include "dannan/listen/limits.h"
#include "dannan/listen/listener.h"
#include "dannan/status/log.h"
#include "dannan/status/readiness.h"

namespace dannan::http {

/// A whole answer: its status, its fields and its body (any bytes).
struct DANNAN_API Response {
  /// The status.
  Status status = Status::ok;
  /// The fields; the core adds Content-Length, and ServerOptions::default_headers for any name not
  /// set here.
  Headers headers;
  /// The body.
  std::string body;
};

namespace detail {
struct Connection;
}
class UpgradedStream;

/// One request and its answer (0.13.0). Every member may be called from any thread; the work is
/// done on the connection's strand, and every completion is posted there, never called inline.
///
/// The body is read in pieces with backpressure (read_body), or whole up to a limit (read_whole);
/// `Expect: 100-continue` is answered by the first read, never when the handler answers without
/// reading. A body left unread when the answer is complete closes the connection after it. An answer
/// given while the 100 Continue is being written follows it, and the read that asked for it then
/// fails, as it does when the 100 Continue cannot be written.
///
/// The answer is given once: whole (respond), or a head (begin), pieces (write, one at a time) and
/// the end (end). A second respond() or begin() does nothing. The last reference to an exchange
/// dropped unanswered: 500 when nothing was begun, the connection closed when an answer was under
/// way, each logged WARN (with the server's logger) naming the method and the path.
///
/// Once answered, an exchange touches nothing of the connection's next request (0.14.1): a later
/// respond() or begin() does nothing, write() is told false, a read fails, and its release does
/// nothing. head(), client() and scheme() are the exchange's own, taken when its head was read: they
/// stay readable after the answer, while the connection serves the next request (0.15.0).
///
/// While an answer is streamed nothing is read from the connection, so a client that closes it is
/// not told to the handler as it happens: a later write() is told false (the first after the
/// close may still be taken by the kernel's buffer). A handler that holds its exchange with nothing pending is
/// ended by the route's handler bound (its idle, 30 s, unless set) or its total, which close the connection;
/// a route with neither waits for the handler to write, end or drop it. A write the client does not take is
/// ended by the route's idle.
class DANNAN_API Exchange : public std::enable_shared_from_this<Exchange> {
 public:
  /// Made by the server.
  Exchange(std::shared_ptr<detail::Connection> connection, Request head, boost::asio::ip::address client, std::string scheme, std::string host,
           std::string path, std::map<std::string, std::string> parameters, std::multimap<std::string, std::string> query, uint64_t body_limit);
  /// Answers 500, or closes the connection, when it was never answered.
  ~Exchange();
  /// Not copyable.
  Exchange(const Exchange&) = delete;
  /// Not copyable.
  Exchange& operator=(const Exchange&) = delete;

  /// The request's head.
  const Request& head() const noexcept { return _head; }
  /// The path, its segments decoded, without the query.
  const std::string& path() const noexcept { return _path; }
  /// The route's {name} and {name...} captures, decoded.
  const std::map<std::string, std::string>& parameters() const noexcept { return _parameters; }
  /// The query's names and values, decoded ('+' a space).
  const std::multimap<std::string, std::string>& query() const noexcept { return _query; }
  /// The client: the peer, or, when the peer is a trusted proxy (ServerOptions::trusted_proxies),
  /// the address the forwarded fields name (RFC 7239 Forwarded, then X-Forwarded-For).
  const boost::asio::ip::address& client() const noexcept { return _client; }
  /// "https" or "http": the forwarded protocol from a trusted proxy (Forwarded proto=, then
  /// X-Forwarded-Proto), or the listener's own.
  const std::string& scheme() const noexcept { return _scheme; }
  /// The host the request is for (0.16.0): an absolute-form target's authority, else its Host, as
  /// sent (case and port kept); empty for an HTTP/1.0 request with neither. A request with no Host
  /// in HTTP/1.1, or several, or an invalid one, is answered 400 before any route (RFC 9112 3.2).
  const std::string& host() const noexcept { return _host; }
  /// The certificate the client presented, on a listener that asks for one.
  const std::optional<listen::ClientCertificate>& peer_certificate() const noexcept;
  /// The name of the listener it arrived on.
  const std::string& listener() const noexcept;

  /// Sets this exchange's wire bound (RouteOptions::idle) from now on, in place of its route's (0.16.0): for a bound that
  /// changes while the node runs, which a route, fixed when it is added, cannot follow. Called before the handler reads
  /// the body or begins its answer, it bounds all of them. Where the route left `handler_idle` unset, the handler bound
  /// follows it, as it follows the route's idle; one the route set stays. Each runs from the exchange's last progress,
  /// so a bound already passed closes the connection. 0: none. The next exchange on the connection has its route's
  /// bounds. Nothing, once this exchange has ended.
  void set_idle(std::chrono::milliseconds idle);

  /// Reads the body's next piece, at most `room` bytes (at least 1): `done` gets the piece, an
  /// empty one at the end, or nothing and why the read failed. Nothing more is read from the
  /// connection until it is asked for again. Past the route's body limit the core answers 413 and
  /// the read fails.
  void read_body(size_t room, std::function<void(std::optional<std::string> piece, std::string why)> done);
  /// Reads the whole body, at most `limit` bytes: past it the core answers 413 and `done` gets
  /// nothing.
  void read_whole(uint64_t limit, std::function<void(std::optional<std::string> body, std::string why)> done);

  /// Answers whole.
  void respond(Response response);
  /// Answers with a JSON body (application/json).
  void respond_json(Status status, const json::value& value);
  /// Begins a streamed answer: its head, chunked unless `length` is given. `ready` is told whether
  /// the head went.
  void begin(Status status, Headers headers, std::optional<uint64_t> length, std::function<void(bool ok)> ready);
  /// Writes the next piece of a streamed answer; one at a time: the next waits for `ready`.
  void write(std::string piece, std::function<void(bool ok)> ready);
  /// Ends a streamed answer.
  void end();

  /// Answers a GET or a HEAD with a representation (0.16.0; dannan/http/representation.h): its head with the length,
  /// the type and the validators, then, for a GET, its bytes, each piece read once the last has been written, so a slow
  /// client holds one piece. A HEAD reads nothing. Another method is answered 405 with Allow.
  ///
  /// When its status is 200 the request's preconditions are evaluated first (dannan/http/conditional.h), and nothing is
  /// read when they do not let it proceed: 304 with the ETag and the representation's headers, and Last-Modified only
  /// when there is no ETag; or 412 with its Vary.
  ///
  /// A GET's Range is answered then, if If-Range allows it (dannan/http/range.h): 206 with the one range, or with several as
  /// multipart/byteranges in the order asked, those that overlap or touch joined; 416 when none can be satisfied. It is answered whole
  /// when it asks for more than ServeOptions::most_ranges or than there is, and when several are asked for with no ServerOptions::entropy
  /// or of a representation with a Content-Encoding. Nothing outside the ranges is read.
  ///
  /// The first piece is read before the head goes, so a source that cannot give it is still answered: 503 when it
  /// is unavailable or late (ServeOptions), 500 for any other fault. A fault after that, or a source whose bytes are not
  /// its length, closes the connection: the client sees a short body, never a wrong one. Each is logged WARN with the
  /// method, the path and why. It keeps the exchange until the answer is over.
  void serve(Representation representation, ServeOptions options = {});

  /// Answers 101 Switching Protocols and hands the connection over to `protocol`, one the request
  /// offered (0.15.0; dannan/http/upgrade.h, RFC 9110 7.8). `headers` go with the 101, and the default
  /// headers; its Upgrade and Connection are the core's. `done` is posted to `executor` once, and so
  /// is every completion of the stream it is given. Bytes the client sent after its request are the
  /// stream's first.
  ///
  /// Refused, nothing has been sent and the exchange is still to be answered: Fault::invalid when the
  /// request is not HTTP/1.1, its Connection does not say Upgrade, or it did not offer `protocol`;
  /// Fault::refused when its body has not been read to the end, or it was answered already;
  /// Fault::unavailable when the server is stopping. Fault::unavailable too when the 101 could not be
  /// written, and the connection is then gone.
  ///
  /// Once changed, the connection is no longer among ServerOptions::in_flight and the route's bounds
  /// are over: the stream's reads and writes have deadlines of their own. Server::stop() ends it.
  void upgrade(std::string protocol, Headers headers, boost::asio::any_io_executor executor,
               std::function<void(contract::Outcome<std::shared_ptr<UpgradedStream>>)> done);

 private:
  friend struct detail::Connection;
  const std::shared_ptr<detail::Connection> _connection;
  const Request _head;
  const boost::asio::ip::address _client;
  const std::string _scheme;
  const std::string _host;
  const std::string _path;
  const std::map<std::string, std::string> _parameters;
  const std::multimap<std::string, std::string> _query;
  const uint64_t _body_limit;
};

/// A handler: given each exchange its route matched, on the connection's strand.
using Handler = std::function<void(std::shared_ptr<Exchange>)>;

/// A route's bounds.
struct DANNAN_API RouteOptions {
  /// The most body read_body() reads in all, decoded (chunked or not): past it, 413.
  uint64_t body_limit = 64 * 1024;
  /// The wire bound: a read or a write is pending and no byte of it has moved for this long, so the client
  /// sends or takes nothing: the connection closes. Progress is counted as bytes move, not only when a
  /// piece completes, so a slow client that keeps taking is never cut off mid-piece. 0: none.
  std::chrono::milliseconds idle{30000};
  /// The handler bound (0.16.0): the exchange is held with nothing pending (the handler neither answers,
  /// writes, ends nor reads) for this long: the connection closes. None: the same as `idle`, which is the
  /// bound every route had before 0.16.0. 0: none, for an answer that may stay quiet (an event stream).
  std::optional<std::chrono::milliseconds> handler_idle;
  /// The whole exchange, from its head; none: unbounded. When it passes with nothing answered and the body
  /// not read to its end, the client is too slow sending it: the core answers 408 and closes (0.16.0).
  /// Otherwise the connection closes.
  std::optional<std::chrono::milliseconds> total;
  /// Told on the strand when `total` passed with the exchange in flight: true when the core answers 408,
  /// false when it closes the connection (0.16.0). Told before either, so a count kept here is there for a
  /// client that has seen the end. Empty: told nothing.
  std::function<void(bool answered)> total_passed;
  /// The media types the route is limited to: it fits only a request whose Accept names one of them with a weight above
  /// 0, so one with no Accept, or only a range (`*/*`, `application/*`), goes on to the routes after it, and to
  /// Router::add_last. A parameter given here (`application/ld+json;profile="https://..."`) must be named too. Every answer at
  /// a path such a route fits, whichever route or none gives it, carries `Vary: Accept`. Empty: any request.
  std::vector<std::string> accept;
  /// Each captured name is read with the "~" escape (0.16.0): a client cannot send an empty name, "." or ".." in a path, so it
  /// sends "~", "~." or "~..", and one more "~" before a name that is already one of those. Any other name, one
  /// beginning with "~" included, is itself. In a `{name...}` each of its names.
  bool dot_names = false;
};

/// The routes. Patterns are split on '/': `{name}` matches one segment, `{name...}` the rest of
/// the path and only as the last segment, anything else itself. The first route added that matches
/// wins, and one of add_last only where none of the others has the path.
class DANNAN_API Router {
 public:
  /// A route.
  /// @throws std::invalid_argument for a pattern not starting with '/', an empty or repeated
  ///   capture name, or a `{name...}` that is not the last segment.
  void add(Verb method, std::string pattern, Handler handler, RouteOptions options = {});
  /// A route for every method, in the last place whatever the order of adding: it is asked only for a path no route of
  /// add() has under any method, or has only for media types the request does not name (RouteOptions::accept). So what a
  /// host registers, a catch-all included, always answers before a site's page. Its handler judges the method.
  /// @throws std::invalid_argument as add().
  void add_last(std::string pattern, Handler handler, RouteOptions options = {});
  /// Called when no route matched: `method_differs` when a route matched the path under another
  /// method, and `allowed` those methods. None: the core answers 404, or 405 with Allow.
  void fallback(std::function<void(std::shared_ptr<Exchange>, bool method_differs, std::vector<Verb> allowed)> handler);

  /// @cond internal
  struct Route {
    Verb method;
    std::vector<std::string> segments;
    Handler handler;
    RouteOptions options;
  };
  struct Match {
    const Route* route = nullptr;
    std::map<std::string, std::string> parameters;
    std::vector<Verb> allowed;
    // Whether a route limited by Accept has the path: every answer there says Vary: Accept.
    bool by_accept = false;
  };
  // The route for `method`, the decoded `segments` and the Accept of `head`, and the other methods that match the path.
  Match match(Verb method, const std::vector<std::string>& segments, const Headers& head) const;
  std::vector<Route> routes;
  std::vector<Route> last;
  std::function<void(std::shared_ptr<Exchange>, bool, std::vector<Verb>)> unmatched;
  /// @endcond
};

/// The server's bounds and policy. Nothing is refused or added that is not asked for here.
struct DANNAN_API ServerOptions {
  /// The request head's bytes at most: past it, 431. 64 KiB, as AWS's load balancers take (nginx
  /// and Cloudflare 32 KiB).
  size_t header_bytes = 64 * 1024;
  /// The request head's fields at most: past it, 431.
  size_t header_count = 256;
  /// Exchanges in flight at once, over every connection: past it, 503 with Retry-After: 1.
  size_t in_flight = 256;
  /// How long a request head may take to arrive, from the connection's start or the last answer:
  /// past it, 408.
  std::chrono::milliseconds head_deadline{10000};
  /// The proxies whose forwarded fields are believed; none: the peer is always the client.
  std::vector<listen::Prefix> trusted_proxies;
  /// Added to every response, the core's own included, for each name the response does not set.
  Headers default_headers;
  /// The body of the core's own answers (400, 404, 405, 408, 413, 431, 500, 503), given the status
  /// and a reason; none: the reason as plain text.
  std::function<Response(Status status, const std::string& reason)> error_body;
  /// The time deadlines are kept on.
  const contract::TimeSource* time = nullptr;  // Required: the root's clock; null is std::invalid_argument.
  /// The time of day, by which Exchange::serve judges a condition's date in the old form, with two digits of a year
  /// (0.16.0). It outlives the server. None: such a date is ignored, so the answer is the whole one.
  const contract::WallClock* wall = nullptr;
  /// Where the boundary of an answer in several parts is drawn from, 128 bits for each (0.16.0). It outlives the server. None: a
  /// request for several ranges is answered whole, as a boundary that could be foretold would let whoever wrote a stored
  /// file forge parts of the answer; a request for one range is still answered with it alone.
  crypto::Entropy* entropy = nullptr;
};

/// An HTTP/1.1 server over Dannan's listeners (plain or TLS, as each is set). Thread-safe.
///
/// @code
/// http::Router router;
/// router.add(http::Verb::get, "/repos/{name}", [](std::shared_ptr<http::Exchange> exchange) {
///   exchange->respond_json(http::Status::ok, json::object{{"name", exchange->parameters().at("name")}});
/// });
/// http::Server server(executor, {}, std::move(router), &context.readiness(), context.logger("http"));
/// server.serve(listener);
/// // ... at the end:
/// server.stop([] { /* every connection has finished */ });
/// @endcode
class DANNAN_API Server {
 public:
  /// @param readiness when given, GET or HEAD /health answers 200 while the health is ready or
  ///   degraded and 503 otherwise, with a JSON body naming the health and every check that is not
  ///   ready (never a reason: the route is unauthenticated). It must outlive the server.
  /// @param logger where it logs: a WARN for each exchange dropped unanswered or before its answer
  ///   ended, naming the method and the path, never the query or a field.
  Server(boost::asio::any_io_executor executor, ServerOptions options, Router router, status::Readiness* readiness, status::ScopedLogger logger);
  /// Stops, if not stopped.
  ~Server();
  /// Not copyable.
  Server(const Server&) = delete;
  /// Not copyable.
  Server& operator=(const Server&) = delete;

  /// Serves every connection `listener` accepts, the same routes on each; once per listener. It
  /// starts the listener, which must not be started yet, and must outlive the server or be stopped
  /// first.
  void serve(listen::StreamListener& listener);
  /// Stops accepting; an idle connection closes at once, one with an exchange in flight after its
  /// answer (or its deadline). A streamed answer is waited for, not cut short: its writes go on
  /// until end(), the idle deadline or the total, then the connection closes. `done` is posted to
  /// the server's executor once every connection has finished.
  void stop(std::function<void()> done = {});
  /// Exchanges in flight now.
  size_t in_flight() const noexcept;
  /// Handler calls that threw as they started, since the server was made. Each was logged ERROR
  /// with the method, the path and what was thrown; its exchange was answered 500 if its answer had
  /// not begun, its connection aborted if the answer had begun and not ended, and the server served on.
  uint64_t handler_throws() const noexcept;

  /// @cond internal
  struct Shared;
  /// @endcond

 private:
  std::shared_ptr<Shared> _shared;
};

}  // namespace dannan::http
