//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/server.h"

#include <algorithm>
#include <array>
#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/buffer_body.hpp>
#include <boost/beast/http/empty_body.hpp>
#include <boost/beast/http/error.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/serializer.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dannan/contract/exception.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"
#include "dannan/encoding/base.h"
#include "dannan/http/caching.h"
#include "dannan/http/carried_stream.h"
#include "dannan/http/conditional.h"
#include "dannan/http/gzip_form.h"
#include "dannan/http/head.h"
#include "dannan/http/range.h"
#include "dannan/listen/beast.h"

namespace dannan::http {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;

namespace {

// Beast's HTTP parse errors, as opposed to the stream's own.
bool is_http(const boost::beast::error_code& error) { return error.category() == bhttp::make_error_code(bhttp::error::need_buffer).category(); }

}  // namespace

// --- The router -------------------------------------------------------------

namespace {

Router::Route made_route(Verb method, const std::string& pattern, Handler handler, RouteOptions options) {
  if (pattern.empty() || pattern.front() != '/') throw std::invalid_argument("a route's pattern begins with '/': " + pattern);
  Router::Route route{method, {}, std::move(handler), std::move(options)};
  std::set<std::string> names;
  const auto parts = detail::split(std::string_view(pattern).substr(1), '/');
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string part(parts[i]);
    if (part.size() >= 2 && part.front() == '{' && part.back() == '}') {
      auto name = part.substr(1, part.size() - 2);
      const bool tail = name.size() > 3 && name.ends_with("...");
      if (tail) name.resize(name.size() - 3);
      if (name.empty()) throw std::invalid_argument("an empty capture in " + pattern);
      if (!names.insert(name).second) throw std::invalid_argument("capture " + name + " twice in " + pattern);
      if (tail && i + 1 != parts.size()) throw std::invalid_argument("{" + name + "...} must be the last segment of " + pattern);
    }
    route.segments.push_back(part);
  }
  return route;
}

// What `route` captures of the path, or none when it has another.
std::optional<std::map<std::string, std::string>> captures(const Router::Route& route, const std::vector<std::string>& segments) {
  std::map<std::string, std::string> captured;
  const auto name_of = [&route](const std::string& sent) { return route.options.dot_names ? detail::undotted(sent) : sent; };
  for (size_t i = 0; i < route.segments.size(); ++i) {
    const auto& part = route.segments[i];
    const bool capture = part.size() >= 2 && part.front() == '{' && part.back() == '}';
    if (capture && part.ends_with("...}")) {
      std::string rest;
      for (size_t j = i; j < segments.size(); ++j) rest += (j == i ? "" : "/") + name_of(segments[j]);
      captured[part.substr(1, part.size() - 5)] = rest;
      return captured;
    }
    if (i >= segments.size()) return std::nullopt;
    if (capture)
      captured[part.substr(1, part.size() - 2)] = name_of(segments[i]);
    else if (part != segments[i])
      return std::nullopt;
  }
  if (segments.size() != route.segments.size()) return std::nullopt;
  return captured;
}

}  // namespace

void Router::add(Verb method, std::string pattern, Handler handler, RouteOptions options) {
  routes.push_back(made_route(method, pattern, std::move(handler), std::move(options)));
}

void Router::add_last(std::string pattern, Handler handler, RouteOptions options) {
  last.push_back(made_route(Verb::unknown, pattern, std::move(handler), std::move(options)));
}

void Router::fallback(std::function<void(std::shared_ptr<Exchange>, bool, std::vector<Verb>)> handler) { unmatched = std::move(handler); }

Router::Match Router::match(Verb method, const std::vector<std::string>& segments, const Headers& head) const {
  Match out;
  // Whether a route has the path under this method, for media types the request does not name.
  bool passed_over = false;
  for (const auto& route : routes) {
    auto captured = captures(route, segments);
    if (!captured) continue;
    if (!route.options.accept.empty()) out.by_accept = true;
    if (route.method != method) {
      if (std::find(out.allowed.begin(), out.allowed.end(), route.method) == out.allowed.end()) out.allowed.push_back(route.method);
      // A HEAD is answered from where its GET would be.
      if (method == Verb::head && route.method == Verb::get && !route.options.accept.empty() && !detail::accept_names(head, route.options.accept))
        passed_over = true;
      continue;
    }
    if (!route.options.accept.empty() && !detail::accept_names(head, route.options.accept)) {
      passed_over = true;
      continue;
    }
    if (!out.route) {
      out.route = &route;
      out.parameters = std::move(*captured);
    }
  }
  if (out.route || (!out.allowed.empty() && !passed_over)) return out;
  // The method is one the path has, so if nothing in the last place takes it the answer is 404 and not 405.
  out.allowed.clear();
  for (const auto& route : last) {
    auto captured = captures(route, segments);
    if (!captured) continue;
    if (!route.options.accept.empty()) {
      out.by_accept = true;
      if (!detail::accept_names(head, route.options.accept)) continue;
    }
    if (out.route) continue;
    out.route = &route;
    out.parameters = std::move(*captured);
  }
  return out;
}

// --- The server's shared state ----------------------------------------------

struct Server::Shared : std::enable_shared_from_this<Shared> {
  asio::any_io_executor executor;
  ServerOptions options;
  Router router;
  status::Readiness* readiness = nullptr;
  const status::ScopedLogger logger;
  std::atomic<size_t> in_flight{0};
  std::atomic<uint64_t> handler_throws{0};
  std::mutex mutex;
  std::vector<listen::StreamListener*> listeners;
  std::set<detail::Connection*> connections;
  bool stopping = false;
  std::vector<std::function<void()>> stopped;

  explicit Shared(status::ScopedLogger log) : logger(std::move(log)) {}
  void gone(detail::Connection* connection);
  void finish_stop_locked(std::unique_lock<std::mutex>& lock);
};

namespace detail {

// An exchange's place among those in flight, taken as it is made and given back as it goes: the one
// thing that changes the count, so each is given back once, however the exchange ends.
class Place {
 public:
  explicit Place(std::atomic<size_t>& in_flight) : _in_flight(in_flight) { ++_in_flight; }
  ~Place() { --_in_flight; }
  Place(const Place&) = delete;
  Place& operator=(const Place&) = delete;

 private:
  std::atomic<size_t>& _in_flight;
};

// One connection: its requests one after another, each an exchange. Everything here runs on the
// stream's strand.
struct Connection : std::enable_shared_from_this<Connection> {
  using Parser = bhttp::request_parser<bhttp::buffer_body>;
  using Streamed = bhttp::response<bhttp::buffer_body>;
  using Upgraded = contract::Outcome<std::shared_ptr<UpgradedStream>>;

  std::shared_ptr<listen::Stream> stream;
  std::shared_ptr<Server::Shared> shared;
  const contract::TimeSource& time;
  boost::beast::flat_buffer buffer;
  std::optional<Parser> parser;
  std::shared_ptr<contract::TimeWait> head_wait;
  std::shared_ptr<contract::TimeWait> idle_wait;
  std::shared_ptr<contract::TimeWait> total_wait;
  contract::TimePoint last_progress{};
  // The exchange's bounds: the wire's while a read or a write is pending, the handler's while none is.
  std::chrono::milliseconds idle{0};
  std::chrono::milliseconds handler_idle{0};
  // The route left the handler bound unset, so it follows the wire bound, the exchange's own idle included.
  bool handler_follows = false;
  // A source's reads are under a deadline of their own, and the handler's bound does not run: until the next head.
  bool timed_read = false;
  // Reads and writes of the exchange on the wire now.
  int pending = 0;
  bool waiting_head = false;
  // The exchange in flight, if any: it holds its place until it ends.
  std::optional<Place> place;
  bool answered = false;
  bool begun = false;
  bool ended = false;
  bool continued = false;
  // The path has a route limited by Accept, so its answers say Vary: Accept.
  bool vary_accept = false;
  // Whether a 100 Continue is being written, and the answer that waits for it.
  bool interim = false;
  std::function<void()> held_answer;
  bool closing = false;
  uint64_t body_read = 0;
  // Each exchange's serial, so that one released or called after its answer touches nothing of
  // the next request (Ilmarinen, 2026-12-06; 0.14.1). `serial` is the newest exchange's, from 1;
  // an exchange is current while it is in flight with that serial.
  uint64_t serial = 0;
  contract::Mutex serials_mutex;
  std::unordered_map<const Exchange*, uint64_t> serials DANNAN_GUARDED_BY(serials_mutex);
  std::unique_ptr<Streamed> streamed;
  std::unique_ptr<bhttp::serializer<false, bhttp::buffer_body>> serializer;
  // Once the protocol was changed: what has the connection now, and keeps this.
  std::weak_ptr<CarriedStream> carried;

  Connection(std::shared_ptr<listen::Stream> s, std::shared_ptr<Server::Shared> sh)
      : stream(std::move(s)), shared(std::move(sh)), time(*shared->options.time) {}
  ~Connection() {
    for (auto* wait : {&head_wait, &idle_wait, &total_wait})
      if (*wait) (*wait)->cancel();
    place.reset();
    shared->gone(this);
  }

  asio::any_io_executor executor() { return stream->get_executor(); }
  const Request& head() const { return parser->get().base(); }

  bool current(uint64_t of) const { return place && serial == of; }

  // An exchange's serial, from any thread; 0, never current, once it is forgotten.
  uint64_t serial_of(const Exchange* exchange) {
    contract::Lock lock(serials_mutex);
    const auto found = serials.find(exchange);
    return found == serials.end() ? 0 : found->second;
  }

  // Called as the exchange is destroyed, so its address never names a later one.
  uint64_t forget(const Exchange* exchange) {
    contract::Lock lock(serials_mutex);
    const auto found = serials.find(exchange);
    if (found == serials.end()) return 0;
    const auto of = found->second;
    serials.erase(found);
    return of;
  }

  void close() {
    if (closing) return;
    closing = true;
    for (auto* wait : {&head_wait, &idle_wait, &total_wait})
      if (*wait) (*wait)->cancel();
    stream->close();
  }

  bool stopping() {
    std::lock_guard lock(shared->mutex);
    return shared->stopping;
  }

  // --- Heads -------------------------------------------------------------

  void read_head() {
    if (closing) return;
    if (stopping()) return close();
    parser.emplace();
    parser->header_limit(static_cast<std::uint32_t>(std::min<size_t>(shared->options.header_bytes, UINT32_MAX)));
    parser->body_limit(boost::none);
    answered = begun = ended = continued = vary_accept = false;
    body_read = 0;
    streamed.reset();
    serializer.reset();
    waiting_head = true;
    head_wait = contract::TimeWait::start(executor(), time, time.now() + shared->options.head_deadline, [self = shared_from_this()] {
      if (self->waiting_head) self->core_answer(Status::request_timeout, "the request head did not arrive in time");
    });
    bhttp::async_read_header(*stream, buffer, *parser, [self = shared_from_this()](boost::beast::error_code error, size_t) { self->headed(error); });
  }

  void headed(boost::beast::error_code error) {
    if (!waiting_head) return;
    waiting_head = false;
    head_wait->cancel();
    if (error == bhttp::error::header_limit) return core_answer(Status::request_header_fields_too_large, "the request head is too large");
    if (error && is_http(error) && error != bhttp::error::end_of_stream)
      return core_answer(Status::bad_request, "the request is malformed: " + error.message());
    if (error) return close();
    const auto& request = head();
    if (static_cast<size_t>(std::distance(request.begin(), request.end())) > shared->options.header_count)
      return core_answer(Status::request_header_fields_too_large, "the request has too many fields");
    detail::Target target;
    try {
      target = detail::parse_target(request.target());
    } catch (const std::invalid_argument& why) {
      return core_answer(Status::bad_request, why.what());
    }
    // RFC 9112 3.2: Host once, valid, and in HTTP/1.1 present; an absolute-form target's authority
    // is the host whatever it says (3.2.2).
    const auto hosts = request.equal_range(bhttp::field::host);
    const auto host_lines = std::distance(hosts.first, hosts.second);
    if (host_lines > 1) return core_answer(Status::bad_request, "the request has more than one Host");
    if (host_lines == 0 && request.version() >= 11) return core_answer(Status::bad_request, "the request has no Host");
    if (host_lines == 1 && !detail::valid_host(hosts.first->value())) return core_answer(Status::bad_request, "the request's Host is not a host");
    auto host = target.authority ? std::move(*target.authority) : host_lines == 1 ? std::string(hosts.first->value()) : std::string();
    if (shared->readiness && target.path == "/health" && (request.method() == Verb::get || request.method() == Verb::head)) return health();
    auto matched = shared->router.match(request.method(), target.segments, request);
    vary_accept = matched.by_accept;
    if (shared->in_flight.load() >= shared->options.in_flight) {
      Headers retry;
      retry.set(bhttp::field::retry_after, "1");
      return core_answer(Status::service_unavailable, "the server is busy", std::move(retry));
    }
    const RouteOptions options = matched.route ? matched.route->options : RouteOptions{};
    std::function<void(std::shared_ptr<Exchange>)> call;
    if (matched.route) {
      call = matched.route->handler;
    } else if (shared->router.unmatched) {
      call = [unmatched = shared->router.unmatched, differs = !matched.allowed.empty(), allowed = matched.allowed](std::shared_ptr<Exchange> exchange) {
        unmatched(std::move(exchange), differs, allowed);
      };
    } else if (!matched.allowed.empty()) {
      std::string allow;
      for (const auto verb : matched.allowed) allow += (allow.empty() ? "" : ", ") + std::string(bhttp::to_string(verb));
      Headers allowed;
      allowed.set(bhttp::field::allow, allow);
      return core_answer(Status::method_not_allowed, "the method is not allowed here", std::move(allowed));
    } else {
      return core_answer(Status::not_found, "nothing is here");
    }
    place.emplace(shared->in_flight);
    ++serial;
    idle = options.idle;
    handler_idle = options.handler_idle.value_or(options.idle);
    handler_follows = !options.handler_idle;
    timed_read = false;
    progress();
    arm_idle();
    if (options.total)
      total_wait = contract::TimeWait::start(executor(), time, time.now() + *options.total,
                                             [self = shared_from_this(), told = options.total_passed] { self->total_passed(told); });
    // The exchange's own copy of its head, client and scheme: the parser is the next request's once
    // this one is answered.
    const auto peer = stream->peer().address();
    auto client = detail::forwarded_client(request, peer, shared->options.trusted_proxies);
    auto scheme = detail::forwarded_scheme(request, peer, shared->options.trusted_proxies, stream->is_tls() ? "https" : "http");
    auto exchange = std::make_shared<Exchange>(shared_from_this(), request, std::move(client), std::move(scheme), std::move(host), std::move(target.path),
                                               std::move(matched.parameters), std::move(target.query), options.body_limit);
    {
      contract::Lock lock(serials_mutex);
      serials[exchange.get()] = serial;
    }
    // The handler runs guarded: what it throws as it starts is its own fault, never the node's. What
    // it asked before throwing (an answer, a begun one) is already posted, so the throw is posted
    // after it and judged on what it did; the exchange is held until then, so that its release is
    // judged after the throw, never in its place.
    asio::post(executor(), [self = shared_from_this(), of = serial, call = std::move(call), exchange = std::move(exchange)]() mutable {
      const auto method = exchange->head().method();
      auto path = exchange->path();
      auto held = exchange;
      try {
        call(std::move(exchange));
      } catch (...) {
        asio::post(self->executor(),
                   [self, of, method, path = std::move(path), why = contract::describe_current_exception()] { self->threw(of, method, path, why); });
      }
    });
  }

  // --- Deadlines ---------------------------------------------------------

  void progress() { last_progress = time.now(); }

  std::chrono::milliseconds bound() const {
    if (pending > 0) return idle;
    return timed_read ? std::chrono::milliseconds{0} : handler_idle;
  }

  // The exchange's own idle, from its last progress; the handler bound follows it where the route left that unset.
  void set_idle(uint64_t of, std::chrono::milliseconds bound) {
    if (!current(of)) return;
    idle = bound;
    if (handler_follows) handler_idle = bound;
    arm_idle();
  }

  void time_read() {
    timed_read = true;
    progress();
    arm_idle();
  }

  // Runs the bound that holds now from the last progress; a change of state calls it again.
  void arm_idle() {
    if (idle_wait) idle_wait->cancel();
    if (!place || closing || bound().count() <= 0) return;
    idle_wait = contract::TimeWait::start(executor(), time, last_progress + bound(), [self = shared_from_this()] {
      if (!self->place || self->closing || self->bound().count() <= 0) return;
      if (self->time.now() - self->last_progress >= self->bound()) return self->abort();
      self->arm_idle();
    });
  }

  // A read or a write goes on the wire, or comes off it: each turns from one bound to the other, and
  // starts it from now.
  void wire_begin() {
    progress();
    if (pending++ == 0) arm_idle();
  }
  void wire_end() {
    progress();
    if (--pending == 0) arm_idle();
  }

  // Writes from `out` a write_some at a time, each one progress, until `over` holds or the body waits for
  // its next piece; `keep` holds what the serializer reads. The write is pending throughout.
  template <typename Serializer, typename Over>
  void write_out(Serializer& out, Over over, std::shared_ptr<void> keep, std::function<void(boost::beast::error_code)> done) {
    wire_begin();
    write_some(out, over, std::move(keep), std::move(done));
  }
  template <typename Serializer, typename Over>
  void write_some(Serializer& out, Over over, std::shared_ptr<void> keep, std::function<void(boost::beast::error_code)> done) {
    bhttp::async_write_some(
        *stream, out, [self = shared_from_this(), &out, over, keep = std::move(keep), done = std::move(done)](boost::beast::error_code error, size_t) mutable {
          if (error == bhttp::error::need_buffer)
            error = {};
          else if (!error && !over(out)) {
            self->progress();
            return self->write_some(out, over, std::move(keep), std::move(done));
          }
          self->wire_end();
          done(error);
        });
  }

  // The total passed: a body still coming with nothing answered is the client's slowness, told 408; anything
  // else is closed. The hook is told first, so what it counts is there before the client can see the end.
  void total_passed(const std::function<void(bool)>& told) {
    if (!place || closing) return;
    const bool slow_body = !answered && !body_over();
    if (told) told(slow_body);
    if (slow_body) {
      answered = begun = ended = true;
      after_interim([this] { write_whole(made(Status::request_timeout, "the body did not come in time"), false, head().version(), false); });
    } else {
      abort();
    }
  }

  // Ends the exchange too, so its place is given back before the client can see the end.
  void abort() {
    closing = true;
    finish_exchange();
    for (auto* wait : {&head_wait, &idle_wait, &total_wait})
      if (*wait) (*wait)->cancel();
    stream->abort();
  }

  // --- The core's own answers ---------------------------------------------

  Response made(Status status, const std::string& reason) const {
    if (shared->options.error_body) return shared->options.error_body(status, reason);
    Response out;
    out.status = status;
    out.headers.set(bhttp::field::content_type, "text/plain; charset=utf-8");
    out.body = reason + "\n";
    return out;
  }

  // Answers and closes the connection after.
  void core_answer(Status status, const std::string& reason, Headers extra = {}) {
    waiting_head = false;
    auto response = made(status, reason);
    for (const auto& field : extra) response.headers.set(field.name_string(), field.value());
    write_whole(std::move(response), false, 11, false);
  }

  void health() {
    const auto health = shared->readiness->health();
    const bool serving = health == status::Health::ready || health == status::Health::degraded;
    json::array failing;
    for (const auto& check : shared->readiness->checks())
      if (check.health != status::Health::ready) failing.emplace_back(json::object{{"name", check.name}, {"health", status::health_name(check.health)}});
    json::object body{{"health", status::health_name(health)}, {"checks", std::move(failing)}};
    if (!shared->readiness->complete()) body["starting"] = true;
    const auto bytes = json::to_bytes(body);
    Response response;
    response.status = serving ? Status::ok : Status::service_unavailable;
    response.headers.set(bhttp::field::content_type, "application/json");
    response.headers.set(bhttp::field::cache_control, "no-store");
    response.body.assign(bytes.begin(), bytes.end());
    // A health check sends no body, so the connection may go on.
    const auto& request = parser->get();
    write_whole(std::move(response), request.keep_alive() && !request.has_content_length() && !request.chunked(), head().version(),
                head().method() == Verb::head);
  }

  // --- Answers ------------------------------------------------------------

  void add_defaults(Headers& headers) const {
    for (const auto& field : shared->options.default_headers)
      if (headers.find(field.name_string()) == headers.end()) headers.insert(field.name_string(), field.value());
    if (vary_accept) add_vary(headers, "Accept");
  }

  // Whether the connection can take another request after this answer: the client asked to keep
  // it, the body was read to its end, and the server is not stopping.
  bool reusable() {
    if (!parser || !parser->get().keep_alive() || stopping()) return false;
    return body_over();
  }

  bool body_over() const { return parser->is_done() || (!parser->get().has_content_length() && !parser->get().chunked()); }

  void write_whole(Response response, bool keep, unsigned version, bool head_only) {
    if (closing) return;
    auto message = std::make_shared<bhttp::response<bhttp::string_body>>(response.status, version);
    for (const auto& field : response.headers) message->insert(field.name_string(), field.value());
    add_defaults(message->base());
    message->keep_alive(keep);
    if (response.status == Status::not_modified || response.status == Status::no_content) {
      // Neither has a body, and the length of an empty one would be false of a 304 and is forbidden on a 204 (RFC 9110 8.6).
      message->content_length(boost::none);
    } else if (head_only) {
      message->content_length(response.body.size());
    } else {
      message->body() = std::move(response.body);
      message->prepare_payload();
    }
    auto writer = std::make_shared<bhttp::response_serializer<bhttp::string_body>>(*message);
    writer->split(head_only);
    auto held = std::make_shared<std::pair<decltype(message), decltype(writer)>>(message, writer);
    const auto over = [head_only](auto& out) { return head_only ? out.is_header_done() : out.is_done(); };
    write_out(*writer, over, std::move(held), [self = shared_from_this(), keep](boost::beast::error_code error) { self->written(error, keep); });
  }

  void written(boost::beast::error_code error, bool keep) {
    finish_exchange();
    if (error || !keep) return close();
    read_head();
  }

  void finish_exchange() {
    if (!place) return;
    place.reset();
    for (auto* wait : {&idle_wait, &total_wait})
      if (*wait) (*wait)->cancel();
  }

  // Writes an answer once nothing else is being written.
  void after_interim(std::function<void()> write_answer) {
    if (!interim) return write_answer();
    held_answer = std::move(write_answer);
  }

  void respond(uint64_t of, Response response) {
    if (!current(of) || answered || closing) return;
    answered = begun = ended = true;
    progress();
    after_interim(
        [this, response = std::move(response)]() mutable { write_whole(std::move(response), reusable(), head().version(), head().method() == Verb::head); });
  }

  void begin(uint64_t of, Status status, Headers headers, std::optional<uint64_t> length, std::function<void(bool)> ready) {
    if (!current(of) || answered || closing) return;
    answered = begun = true;
    progress();
    streamed = std::make_unique<Streamed>(status, head().version());
    for (const auto& field : headers) streamed->insert(field.name_string(), field.value());
    add_defaults(streamed->base());
    if (length)
      streamed->content_length(*length);
    else if (head().method() != Verb::head)  // which has no body to frame
      streamed->chunked(true);
    streamed->keep_alive(reusable());
    streamed->body().data = nullptr;
    streamed->body().more = true;
    serializer = std::make_unique<bhttp::serializer<false, bhttp::buffer_body>>(*streamed);
    after_interim([this, ready = std::move(ready)]() mutable {
      if (closing) {
        if (ready) ready(false);
        return;
      }
      serializer->split(true);
      write_out(
          *serializer, [](auto& out) { return out.is_header_done(); }, nullptr,
          [self = shared_from_this(), ready = std::move(ready)](boost::beast::error_code error) {
            if (error) self->abort();
            if (ready) ready(!error);
          });
    });
  }

  void write(uint64_t of, std::string piece, std::function<void(bool)> ready) {
    if (!current(of) || !serializer || ended || closing) {
      if (ready) asio::post(executor(), [ready = std::move(ready)] { ready(false); });
      return;
    }
    auto held = std::make_shared<std::string>(std::move(piece));
    streamed->body().data = held->data();
    streamed->body().size = held->size();
    streamed->body().more = true;
    write_out(
        *serializer, [](auto& out) { return out.is_done(); }, held,
        [self = shared_from_this(), ready = std::move(ready)](boost::beast::error_code error) {
          if (error) self->abort();
          if (ready) ready(!error);
        });
  }

  void end(uint64_t of) {
    if (!current(of) || !serializer || ended || closing) return;
    ended = true;
    streamed->body().data = nullptr;
    streamed->body().size = 0;
    streamed->body().more = false;
    const bool keep = streamed->keep_alive();
    bhttp::async_write(*stream, *serializer, [self = shared_from_this(), keep](boost::beast::error_code error, size_t) {
      if (error == bhttp::error::need_buffer) error = {};
      self->written(error, keep);
    });
  }

  // --- Another protocol -----------------------------------------------------

  void upgrade(uint64_t of, const std::string& protocol, const Headers& headers, asio::any_io_executor caller, std::function<void(Upgraded)> done) {
    using contract::Fault;
    const auto refuse = [&](Fault fault, const char* why) { contract::answer_now<Upgraded>(caller, std::move(done), Upgraded::failure(fault, why)); };
    if (!current(of) || answered || closing) return refuse(Fault::refused, "the exchange is over");
    if (head().version() != 11) return refuse(Fault::invalid, "only an HTTP/1.1 request can change protocol");
    if (!names(field_values(head(), "Connection"), "upgrade")) return refuse(Fault::invalid, "the request's Connection does not say Upgrade");
    if (protocol.empty() || !names(field_values(head(), "Upgrade"), protocol)) return refuse(Fault::invalid, "the request did not offer that protocol");
    if (!body_over()) return refuse(Fault::refused, "the request's body has not been read to its end");
    if (stopping()) return refuse(Fault::unavailable, "the HTTP server is stopping");
    answered = begun = ended = true;
    progress();
    auto message = std::make_shared<bhttp::response<bhttp::empty_body>>(Status::switching_protocols, 11);
    for (const auto& field : headers) message->insert(field.name_string(), field.value());
    add_defaults(message->base());
    // RFC 9110 8.6 and RFC 9112 6.1: neither goes with a 1xx.
    message->erase(bhttp::field::content_length);
    message->erase(bhttp::field::transfer_encoding);
    message->set(bhttp::field::connection, "Upgrade");
    message->set(bhttp::field::upgrade, protocol);
    // A client that expects a 100 Continue gets it before the 101 (RFC 9110 7.8).
    continue_then([](const std::string&) {});
    after_interim([this, protocol, message, caller = std::move(caller), done = std::move(done)]() mutable {
      if (closing) return contract::answer_now<Upgraded>(caller, std::move(done), Upgraded::failure(Fault::unavailable, "the connection has ended"));
      wire_begin();
      bhttp::async_write(*stream, *message,
                         [self = shared_from_this(), message, protocol, caller, done = std::move(done)](boost::beast::error_code error, size_t) mutable {
                           self->wire_end();
                           contract::answer_now<Upgraded>(caller, std::move(done), self->changed(protocol, caller, error));
                         });
    });
  }

  // The 101 has gone, or has not: the exchange is over, and the connection is the new protocol's or
  // nobody's.
  Upgraded changed(const std::string& protocol, const asio::any_io_executor& caller, boost::beast::error_code error) {
    if (error) {
      abort();
      return Upgraded::failure(contract::Fault::unavailable, "the 101 could not be written: " + error.message());
    }
    finish_exchange();
    if (closing || stopping()) {
      close();
      return Upgraded::failure(contract::Fault::unavailable, "the connection ended as its protocol changed");
    }
    auto held = boost::beast::buffers_to_string(buffer.data());
    buffer.clear();
    const auto made = std::make_shared<CarriedStream>(stream, time, caller, protocol, std::move(held), shared_from_this());
    carried = made;
    return Upgraded::success(made->open());
  }

  // The exchange was dropped: 500 if nothing was begun, the connection closed if an answer was
  // under way, each with a WARN naming the method and the path, never the query or a field (Lir,
  // 2026-12-06). One dropped after its answer does nothing.
  void unanswered(uint64_t of, const std::string& path) {
    if (!current(of) || closing) return;
    const auto what = std::string(bhttp::to_string(head().method())) + " " + path;
    if (!answered) {
      shared->logger.warn(what + ": the exchange was dropped unanswered; answered 500");
      answered = begun = ended = true;
      return after_interim([this] { write_whole(made(Status::internal_server_error, "the request was not answered"), false, head().version(), false); });
    }
    if (!ended) {
      shared->logger.warn(what + ": the exchange was dropped before its answer ended; the connection is closed");
      abort();
    }
  }

  // A handler that threw as it started (Ilmarinen, 2026-12-13): logged ERROR with the method, the
  // path and what was thrown, and counted. Its exchange is answered 500 if nothing was begun, or
  // its connection aborted if its answer had begun and not ended; an answer already whole stands.
  void threw(uint64_t of, Verb method, const std::string& path, const std::string& why) {
    ++shared->handler_throws;
    const auto what = std::string(bhttp::to_string(method)) + " " + path + ": the handler threw " + why;
    if (!current(of) || closing) return shared->logger.error(what);
    if (!answered) {
      shared->logger.error(what + "; answered 500");
      answered = begun = ended = true;
      return after_interim([this] { write_whole(made(Status::internal_server_error, "the request failed"), false, head().version(), false); });
    }
    if (!ended) {
      shared->logger.error(what + " after its answer began; the connection is closed");
      return abort();
    }
    shared->logger.error(what + " after its answer");
  }

  // --- Bodies --------------------------------------------------------------

  // `Expect: 100-continue` is answered by the first read. `then` is told once: empty, or why there
  // is no body to read: the interim answer could not be written (the connection is then aborted), or
  // the exchange was answered meanwhile. An answer that waited for it is written after.
  void continue_then(std::function<void(std::string why)> then) {
    if (continued || !parser || detail::lowered(std::string(head()[bhttp::field::expect])) != "100-continue") {
      continued = true;
      return then({});
    }
    continued = true;
    interim = true;
    static constexpr std::string_view one_hundred = "HTTP/1.1 100 Continue\r\n\r\n";
    wire_begin();
    asio::async_write(*stream, asio::buffer(one_hundred), [self = shared_from_this(), then = std::move(then)](boost::system::error_code error, size_t) {
      self->wire_end();
      self->interim = false;
      const auto held = std::exchange(self->held_answer, nullptr);
      if (error) {
        self->abort();
        then("the 100 Continue could not be written: " + error.message());
      } else {
        then(self->answered ? "the exchange is over" : "");
      }
      if (held) held();
    });
  }

  void read_body(uint64_t of, size_t room, uint64_t limit, std::function<void(std::optional<std::string>, std::string)> done) {
    if (!current(of) || closing || answered) return asio::post(executor(), [done = std::move(done)] { done(std::nullopt, "the exchange is over"); });
    if (parser->is_done()) return asio::post(executor(), [done = std::move(done)] { done(std::string(), {}); });
    continue_then([self = shared_from_this(), room = std::max<size_t>(room, 1), limit, done = std::move(done)](std::string why) mutable {
      if (!why.empty()) return done(std::nullopt, std::move(why));
      auto piece = std::make_shared<std::string>(room, '\0');
      self->parser->get().body().data = piece->data();
      self->parser->get().body().size = piece->size();
      self->wire_begin();
      self->read_some([self, piece, room, limit, done = std::move(done)](boost::beast::error_code error) mutable {
        self->wire_end();
        if (error) {
          if (is_http(error) && !self->answered) {
            self->answered = self->begun = self->ended = true;
            self->core_answer(Status::bad_request, "the request body is malformed: " + error.message());
          } else {
            self->abort();
          }
          return done(std::nullopt, error.message());
        }
        const auto used = room - self->parser->get().body().size;
        piece->resize(used);
        self->body_read += used;
        self->progress();
        if (self->body_read > limit) {
          if (!self->answered) {
            self->answered = self->begun = self->ended = true;
            self->core_answer(Status::payload_too_large, "the request body is too large");
          }
          return done(std::nullopt, "the body is past its limit");
        }
        done(std::move(*piece), {});
      });
    });
  }

  // Reads into the body's room a read_some at a time, each one progress, until the room is full or the
  // body is over.
  void read_some(std::function<void(boost::beast::error_code)> done) {
    bhttp::async_read_some(*stream, buffer, *parser, [self = shared_from_this(), done = std::move(done)](boost::beast::error_code error, size_t) mutable {
      if (error == bhttp::error::need_buffer)
        error = {};
      else if (!error && !self->parser->is_done() && self->parser->get().body().size > 0) {
        self->progress();
        return self->read_some(std::move(done));
      }
      done(error);
    });
  }
};

// One representation being answered, on the connection's strand: a piece read, written, and the next once it has gone.
// The first is read before the head goes, so that its fault can still be answered.
struct Serving : std::enable_shared_from_this<Serving> {
  std::shared_ptr<Connection> connection;
  std::shared_ptr<Exchange> exchange;
  uint64_t of = 0;
  Representation what;
  ServeOptions options;
  // The representation's length, and the answer's body's.
  uint64_t length = 0;
  uint64_t size = 0;
  // The form it is answered in, and its gzip form while that is made, which is before anything is written.
  Form form = Form::only;
  std::optional<GzipForm> making;
  // What the body is made of: bytes of the source, each run after what is written before it, and what ends them all. A whole
  // answer is one run with neither.
  struct Part {
    std::string before;
    uint64_t offset;
    uint64_t end;
  };
  std::vector<Part> parts;
  std::string ending;
  // The part being read, and the next byte of it.
  size_t part = 0;
  uint64_t offset = 0;
  // What a 206 says of itself: its one range, or the type of its several.
  std::string content_range;
  std::string multipart;
  // Whether a read's answer is awaited, and the wait that ends it.
  bool reading = false;
  bool begun = false;
  std::shared_ptr<contract::TimeWait> late;

  // Not ended, nor answered by another call before this one began.
  bool live() const { return connection->current(of) && !connection->closing && (begun || !connection->answered); }

  void warn(const std::string& why) const {
    connection->shared->logger.warn(std::string(bhttp::to_string(exchange->head().method())) + " " + exchange->path() + ": " + why);
  }

  void start() {
    if (!live()) return;
    const auto method = exchange->head().method();
    if (method != Verb::get && method != Verb::head) {
      warn("a representation answers GET and HEAD alone; answered 405");
      Headers allow;
      allow.set(bhttp::field::allow, "GET, HEAD");
      return refuse(Status::method_not_allowed, "the method is not allowed here", allow);
    }
    if (!what.source) return fail(contract::Fault::invalid, "the representation has no source");
    length = size = what.source->length();
    parts = {{{}, 0, length}};
    // The form first, as the preconditions and the range are of the one sent.
    form = negotiate(exchange->head(), options.compress, length, what);
    if (form == Form::gzip && !is_level(options.compress.level))
      return fail(contract::Fault::invalid, "there is no compression level " + std::to_string(options.compress.level));
    if (what.status == Status::ok && !proceeds()) return;
    if (form == Form::gzip && method == Verb::get) {
      making.emplace(options.compress.level);
      return length == 0 ? compressed() : read();
    }
    send();
  }

  // Answers with the source's bytes, or those of its ranges.
  void send() {
    const auto method = exchange->head().method();
    if (method == Verb::get && what.status == Status::ok && !ranged()) return;
    if (method == Verb::head || length == 0) return begin({});
    offset = parts.front().offset;
    read();
  }

  // The whole source has been read, so its gzip form takes its place.
  void compressed() {
    what.source = std::make_shared<HeldSource>(std::make_shared<const std::string>(making->finish()));
    making.reset();
    length = size = what.source->length();
    parts = {{{}, 0, length}};
    send();
  }

  // Leaves the parts as the request's ranges have them, or whole where they are to be ignored; false when it has answered 416.
  bool ranged() {
    const auto& head = exchange->head();
    auto validators = what.validators;
    // Both forms have the one date, so it does not say which of them the client has a part of.
    if (form == Form::gzip) validators.last_modified.reset();
    if (options.most_ranges == 0 || head.count(bhttp::field::range) != 1 || !range_stands(head, validators, now())) return true;
    const auto ranges = parse_ranges(head[bhttp::field::range], length, options.most_ranges);
    if (!ranges) return true;
    const auto of_length = "/" + std::to_string(length);
    if (ranges->empty()) {
      auto extra = vary();
      extra.set(bhttp::field::content_range, "bytes *" + of_length);
      refuse(Status::range_not_satisfiable, "there are no such bytes", extra);
      return false;
    }
    const auto placed = [&](const ByteRange& range) {
      return "bytes " + std::to_string(range.offset) + "-" + std::to_string(range.offset + range.length - 1) + of_length;
    };
    if (ranges->size() == 1) {
      const auto& only = ranges->front();
      parts = {{{}, only.offset, only.offset + only.length}};
      size = only.length;
      content_range = placed(only);
      return true;
    }
    // Content-Encoding on an answer in parts would say that the parts' heads are encoded too.
    auto* entropy = connection->shared->options.entropy;
    if (!entropy || what.headers.count(bhttp::field::content_encoding) > 0) return true;
    std::array<uint8_t, 16> drawn{};
    try {
      entropy->fill(drawn);
    } catch (const std::exception& error) {
      warn(std::string("no boundary could be drawn, so its ranges are answered whole: ") + error.what());
      return true;
    }
    const auto boundary = encoding::hex(drawn);
    const std::string type = what.media_type.empty() ? std::string(what.headers[bhttp::field::content_type]) : what.media_type;
    multipart = "multipart/byteranges; boundary=" + boundary;
    ending = "\r\n--" + boundary + "--\r\n";
    size = ending.size();
    parts.clear();
    for (const auto& range : *ranges) {
      auto before = (parts.empty() ? "--" : "\r\n--") + boundary + "\r\n" + (type.empty() ? "" : "Content-Type: " + type + "\r\n") +
                    "Content-Range: " + placed(range) + "\r\n\r\n";
      size += before.size() + range.length;
      parts.push_back({std::move(before), range.offset, range.offset + range.length});
    }
    return true;
  }

  std::optional<std::chrono::system_clock::time_point> now() const {
    const auto* wall = connection->shared->options.wall;
    if (!wall) return std::nullopt;
    return std::chrono::system_clock::time_point(std::chrono::milliseconds(wall->unix_ms()));
  }

  // The representation's Vary, which a refusal made from the request's fields has too.
  Headers vary() const {
    Headers out;
    for (auto [field, end] = what.headers.equal_range(bhttp::field::vary); field != end; ++field) add_vary(out, field->value());
    return out;
  }

  // Whether the request's preconditions let it be answered whole; else they have answered it.
  bool proceeds() {
    switch (evaluate(exchange->head(), what.validators, now())) {
      case Precondition::proceed:
        return true;
      case Precondition::not_modified:
        not_modified();
        return false;
      case Precondition::failed:
        refuse(Status::precondition_failed, "the resource is not as the request requires", vary());
        return false;
    }
    return true;
  }

  // The fields for every answer. Their Vary takes the place of the representation's, so what decided the form is said again.
  void put_always(Headers& headers) const {
    options.always.put(headers);
    if (form != Form::only) add_vary(headers, "Accept-Encoding");
  }

  void not_modified() {
    Response response;
    response.status = Status::not_modified;
    response.headers = std::move(what.headers);
    response.headers.erase(bhttp::field::content_type);
    response.headers.erase(bhttp::field::content_length);
    if (form == Form::gzip) response.headers.erase(bhttp::field::content_encoding);
    if (what.validators.etag)
      response.headers.set(bhttp::field::etag, (what.validators.weak ? "W/" : "") + *what.validators.etag);
    else if (what.validators.last_modified)
      response.headers.set(bhttp::field::last_modified, http_date(*what.validators.last_modified));
    put_always(response.headers);
    connection->respond(of, std::move(response));
  }

  void read() {
    reading = true;
    const auto room = static_cast<size_t>(std::min<uint64_t>(std::max<size_t>(options.piece_bytes, 1), parts[part].end - offset));
    if (options.read_deadline) {
      connection->time_read();
      late = contract::TimeWait::start(connection->executor(), connection->time, connection->time.now() + *options.read_deadline, [self = shared_from_this()] {
        if (self->answered())
          self->fail(contract::Fault::unavailable, "its source did not answer a read in " + std::to_string(self->options.read_deadline->count()) + " ms");
      });
    }
    what.source->read(offset, room, connection->executor(), [self = shared_from_this(), room](contract::Outcome<std::string> got) {
      if (self->answered()) self->took(room, std::move(got));
    });
  }

  // Whether what came ends the read under way: the first of its answer and its deadline does, and the other is dropped.
  bool answered() {
    if (!std::exchange(reading, false)) return false;
    if (late) std::exchange(late, nullptr)->cancel();
    return live();
  }

  void took(size_t room, contract::Outcome<std::string> got) {
    if (!got.ok()) return fail(got.fault, "its source could not be read: " + got.message);
    if (got.value.empty()) return fail(contract::Fault::failed, "its source ended at " + std::to_string(offset) + " of " + std::to_string(length) + " bytes");
    if (got.value.size() > room)
      return fail(contract::Fault::failed, "its source gave " + std::to_string(got.value.size()) + " bytes where " + std::to_string(room) + " were asked");
    if (making) {
      making->add(got.value);
      offset += got.value.size();
      return offset == length ? compressed() : read();
    }
    const bool first = offset == parts[part].offset;
    offset += got.value.size();
    if (first) got.value.insert(0, parts[part].before);
    if (offset == parts[part].end) {
      if (++part < parts.size())
        offset = parts[part].offset;
      else
        got.value += ending;
    }
    if (!begun) return begin(std::move(got.value));
    write(std::move(got.value));
  }

  // The head, then `first` if there is one; with none the answer is over.
  void begin(std::string first) {
    begun = true;
    auto headers = std::move(what.headers);
    if (!what.media_type.empty()) headers.set(bhttp::field::content_type, what.media_type);
    if (what.validators.etag) headers.set(bhttp::field::etag, (what.validators.weak ? "W/" : "") + *what.validators.etag);
    if (what.validators.last_modified) headers.set(bhttp::field::last_modified, http_date(*what.validators.last_modified));
    if (what.status == Status::ok && options.most_ranges > 0) headers.set(bhttp::field::accept_ranges, "bytes");
    if (!content_range.empty()) headers.set(bhttp::field::content_range, content_range);
    if (!multipart.empty()) headers.set(bhttp::field::content_type, multipart);
    const bool partial = !content_range.empty() || !multipart.empty();
    put_always(headers);
    // Only making the gzip form would tell a HEAD its length (RFC 9110 9.3.2).
    const bool untold = form == Form::gzip && exchange->head().method() == Verb::head;
    connection->begin(of, partial ? Status::partial_content : what.status, std::move(headers), untold ? std::nullopt : std::optional(size),
                      [self = shared_from_this(), first = std::move(first)](bool ok) mutable {
                        if (!ok) return;
                        if (first.empty()) return self->connection->end(self->of);
                        self->write(std::move(first));
                      });
  }

  void write(std::string piece) {
    connection->write(of, std::move(piece), [self = shared_from_this()](bool ok) {
      if (!ok || !self->live()) return;
      if (self->part == self->parts.size()) return self->connection->end(self->of);
      self->read();
    });
  }

  void fail(contract::Fault fault, const std::string& why) {
    if (begun) {
      warn(why + "; the connection is closed");
      return connection->abort();
    }
    const bool passing = fault == contract::Fault::unavailable;
    warn(why + (passing ? "; answered 503" : "; answered 500"));
    Headers retry;
    if (passing && options.retry_after) retry.set(bhttp::field::retry_after, std::to_string(options.retry_after->count()));
    refuse(passing ? Status::service_unavailable : Status::internal_server_error, passing ? "try again later" : "the request failed", retry);
  }

  void refuse(Status status, const std::string& reason, const Headers& extra) {
    auto response = connection->made(status, reason);
    for (const auto& field : extra) response.headers.set(field.name_string(), field.value());
    // What the request's fields had no part in, such as a fault, does not vary by them.
    if (extra.count(bhttp::field::vary) > 0)
      put_always(response.headers);
    else
      options.always.put(response.headers);
    connection->respond(of, std::move(response));
  }
};

}  // namespace detail

void Server::Shared::gone(detail::Connection* connection) {
  std::unique_lock lock(mutex);
  connections.erase(connection);
  finish_stop_locked(lock);
}

void Server::Shared::finish_stop_locked(std::unique_lock<std::mutex>& lock) {
  if (!stopping || !connections.empty() || stopped.empty()) return;
  auto done = std::move(stopped);
  stopped.clear();
  lock.unlock();
  for (auto& each : done) asio::post(executor, std::move(each));
}

// --- The exchange -----------------------------------------------------------

Exchange::Exchange(std::shared_ptr<detail::Connection> connection, Request head, asio::ip::address client, std::string scheme, std::string host,
                   std::string path, std::map<std::string, std::string> parameters, std::multimap<std::string, std::string> query, uint64_t body_limit)
    : _connection(std::move(connection)),
      _head(std::move(head)),
      _client(std::move(client)),
      _scheme(std::move(scheme)),
      _host(std::move(host)),
      _path(std::move(path)),
      _parameters(std::move(parameters)),
      _query(std::move(query)),
      _body_limit(body_limit) {}

Exchange::~Exchange() {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->forget(this), path = _path] { connection->unanswered(of, path); });
}

const std::optional<listen::ClientCertificate>& Exchange::peer_certificate() const noexcept { return _connection->stream->peer_certificate(); }

const std::string& Exchange::listener() const noexcept { return _connection->stream->listener(); }

void Exchange::set_idle(std::chrono::milliseconds idle) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), idle] { connection->set_idle(of, idle); });
}

void Exchange::read_body(size_t room, std::function<void(std::optional<std::string>, std::string)> done) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), room, limit = _body_limit,
                                       done = std::move(done)]() mutable { connection->read_body(of, room, limit, std::move(done)); });
}

void Exchange::read_whole(uint64_t limit, std::function<void(std::optional<std::string>, std::string)> done) {
  struct Whole : std::enable_shared_from_this<Whole> {
    std::shared_ptr<detail::Connection> connection;
    uint64_t of;
    uint64_t limit;
    std::string body;
    std::function<void(std::optional<std::string>, std::string)> done;
    void next() {
      connection->read_body(of, 64 * 1024, limit, [self = shared_from_this()](std::optional<std::string> piece, std::string why) {
        if (!piece) return self->done(std::nullopt, why);
        if (piece->empty()) return self->done(std::move(self->body), {});
        self->body += *piece;
        self->next();
      });
    }
  };
  auto whole = std::make_shared<Whole>();
  whole->connection = _connection;
  whole->of = _connection->serial_of(this);
  whole->limit = std::min(limit, _body_limit);
  whole->done = std::move(done);
  asio::post(_connection->executor(), [whole] { whole->next(); });
}

void Exchange::respond(Response response) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), response = std::move(response)]() mutable {
    connection->respond(of, std::move(response));
  });
}

void Exchange::respond_json(Status status, const json::value& value) {
  Response response;
  response.status = status;
  response.headers.set(boost::beast::http::field::content_type, "application/json");
  const auto bytes = json::to_bytes(value);
  response.body.assign(bytes.begin(), bytes.end());
  respond(std::move(response));
}

void Exchange::begin(Status status, Headers headers, std::optional<uint64_t> length, std::function<void(bool)> ready) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), status, headers = std::move(headers), length,
                                       ready = std::move(ready)]() mutable { connection->begin(of, status, std::move(headers), length, std::move(ready)); });
}

void Exchange::write(std::string piece, std::function<void(bool)> ready) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), piece = std::move(piece),
                                       ready = std::move(ready)]() mutable { connection->write(of, std::move(piece), std::move(ready)); });
}

void Exchange::end() {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this)] { connection->end(of); });
}

void Exchange::serve(Representation representation, ServeOptions options) {
  auto serving = std::make_shared<detail::Serving>();
  serving->connection = _connection;
  serving->exchange = shared_from_this();
  serving->of = _connection->serial_of(this);
  serving->what = std::move(representation);
  serving->options = std::move(options);
  asio::post(_connection->executor(), [serving] { serving->start(); });
}

void Exchange::upgrade(std::string protocol, Headers headers, asio::any_io_executor executor,
                       std::function<void(contract::Outcome<std::shared_ptr<UpgradedStream>>)> done) {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->serial_of(this), protocol = std::move(protocol),
                                       headers = std::move(headers), executor = std::move(executor),
                                       done = std::move(done)]() mutable { connection->upgrade(of, protocol, headers, std::move(executor), std::move(done)); });
}

// --- The server --------------------------------------------------------------

Server::Server(asio::any_io_executor executor, ServerOptions options, Router router, status::Readiness* readiness, status::ScopedLogger logger)
    : _shared(std::make_shared<Shared>(std::move(logger))) {
  if (!options.time) throw std::invalid_argument("an HTTP server needs a time source");
  _shared->executor = std::move(executor);
  _shared->options = std::move(options);
  _shared->router = std::move(router);
  _shared->readiness = readiness;
}

Server::~Server() { stop(); }

void Server::serve(listen::StreamListener& listener) {
  {
    std::lock_guard lock(_shared->mutex);
    if (_shared->stopping) throw std::logic_error("the HTTP server has stopped");
    _shared->listeners.push_back(&listener);
  }
  listener.start(_shared->executor, [shared = _shared](std::shared_ptr<listen::Stream> stream) {
    auto connection = std::make_shared<detail::Connection>(std::move(stream), shared);
    {
      std::lock_guard lock(shared->mutex);
      if (shared->stopping) {
        connection->stream->close();
        return;
      }
      shared->connections.insert(connection.get());
    }
    connection->read_head();
  });
}

void Server::stop(std::function<void()> done) {
  std::vector<listen::StreamListener*> listeners;
  {
    std::lock_guard lock(_shared->mutex);
    if (done) _shared->stopped.push_back(std::move(done));
    if (!_shared->stopping) {
      _shared->stopping = true;
      listeners.swap(_shared->listeners);
    }
  }
  for (auto* listener : listeners) listener->stop_accepting();
  // Each connection closes where it waits for a head, or speaks another protocol; one in an exchange
  // closes after its answer.
  {
    std::unique_lock lock(_shared->mutex);
    for (auto* connection : _shared->connections)
      asio::post(connection->executor(), [weak = connection->weak_from_this()] {
        const auto live = weak.lock();
        if (!live) return;
        if (live->waiting_head) {
          live->waiting_head = false;
          live->close();
        } else if (const auto carried = live->carried.lock()) {
          carried->end("the HTTP server has stopped");
        }
      });
    _shared->finish_stop_locked(lock);
  }
}

uint64_t Server::handler_throws() const noexcept { return _shared->handler_throws.load(); }

size_t Server::in_flight() const noexcept { return _shared->in_flight.load(); }

}  // namespace dannan::http
