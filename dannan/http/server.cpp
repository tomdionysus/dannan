//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/server.h"

#include <algorithm>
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
#include <cctype>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"
#include "dannan/encoding/percent.h"
#include "dannan/http/carried_stream.h"
#include "dannan/listen/beast.h"

namespace dannan::http {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;

namespace {

std::string lowered(std::string_view text) {
  std::string out(text);
  for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

// Beast's HTTP parse errors, as opposed to the stream's own.
bool is_http(const boost::beast::error_code& error) { return error.category() == bhttp::make_error_code(bhttp::error::need_buffer).category(); }

std::vector<std::string_view> split(std::string_view text, char on) {
  std::vector<std::string_view> out;
  size_t from = 0;
  for (;;) {
    const auto at = text.find(on, from);
    out.push_back(text.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));
    if (at == std::string_view::npos) return out;
    from = at + 1;
  }
}

// An address as a forwarded field writes it: bare, "[v6]", "[v6]:port", "v4:port", or quoted.
std::optional<asio::ip::address> address_of(std::string_view text) {
  text = trimmed(text);
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
  if (!text.empty() && text.front() == '[') {
    const auto close = text.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    text = text.substr(1, close - 1);
  } else if (std::count(text.begin(), text.end(), ':') == 1) {
    text = text.substr(0, text.find(':'));
  }
  boost::system::error_code error;
  const auto address = asio::ip::make_address(std::string(text), error);
  if (error) return std::nullopt;
  return listen::unmapped(address);
}

// The values of one Forwarded parameter (for=, proto=), in the order the hops wrote them.
std::vector<std::string> forwarded_values(const Request& head, std::string_view parameter) {
  std::vector<std::string> out;
  const auto range = head.equal_range(bhttp::field::forwarded);
  for (auto field = range.first; field != range.second; ++field) {
    for (const auto hop : split(field->value(), ','))
      for (const auto pair : split(hop, ';')) {
        const auto equals = pair.find('=');
        if (equals == std::string_view::npos) continue;
        if (lowered(trimmed(pair.substr(0, equals))) != parameter) continue;
        auto value = trimmed(pair.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        out.emplace_back(value);
      }
  }
  return out;
}

}  // namespace

namespace detail {

Target parse_target(std::string_view target) {
  if (target.empty() || target.front() != '/') throw std::invalid_argument("a request target in origin form begins with '/'");
  Target out;
  const auto question = target.find('?');
  const auto raw_path = target.substr(0, question);
  const auto segments = split(raw_path.substr(1), '/');
  for (const auto segment : segments) {
    out.segments.push_back(encoding::percent_decode(segment, encoding::Decoding::strict, encoding::MalformedEscape::refuse));
    out.path += "/" + out.segments.back();
  }
  if (question != std::string_view::npos) {
    for (const auto pair : split(target.substr(question + 1), '&')) {
      if (pair.empty()) continue;
      const auto equals = pair.find('=');
      out.query.emplace(encoding::percent_decode(pair.substr(0, equals), encoding::Decoding::form, encoding::MalformedEscape::refuse),
                        equals == std::string_view::npos
                            ? std::string()
                            : encoding::percent_decode(pair.substr(equals + 1), encoding::Decoding::form, encoding::MalformedEscape::refuse));
    }
  }
  return out;
}

asio::ip::address forwarded_client(const Request& head, const asio::ip::address& peer, const std::vector<listen::Prefix>& trusted) {
  const auto from = listen::unmapped(peer);
  if (!listen::within(trusted, from)) return from;
  // The hops in order, the nearest last: the client is the nearest hop not itself a trusted proxy.
  auto hops = forwarded_values(head, "for");
  if (hops.empty()) hops = field_values(head, "X-Forwarded-For");
  for (auto it = hops.rbegin(); it != hops.rend(); ++it) {
    const auto address = address_of(*it);
    if (!address) return from;
    if (!listen::within(trusted, *address)) return *address;
  }
  return hops.empty() ? from : *address_of(hops.front());
}

std::string forwarded_scheme(const Request& head, const asio::ip::address& peer, const std::vector<listen::Prefix>& trusted, std::string own) {
  if (!listen::within(trusted, listen::unmapped(peer))) return own;
  auto protos = forwarded_values(head, "proto");
  if (protos.empty()) protos = field_values(head, "X-Forwarded-Proto");
  if (protos.empty()) return own;
  const auto scheme = lowered(protos.front());
  return scheme == "https" || scheme == "http" ? scheme : own;
}

}  // namespace detail

// --- The router -------------------------------------------------------------

void Router::add(Verb method, std::string pattern, Handler handler, RouteOptions options) {
  if (pattern.empty() || pattern.front() != '/') throw std::invalid_argument("a route's pattern begins with '/': " + pattern);
  Route route{method, {}, std::move(handler), options};
  std::set<std::string> names;
  const auto parts = split(std::string_view(pattern).substr(1), '/');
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
  routes.push_back(std::move(route));
}

void Router::fallback(std::function<void(std::shared_ptr<Exchange>, bool, std::vector<Verb>)> handler) { unmatched = std::move(handler); }

Router::Match Router::match(Verb method, const std::vector<std::string>& segments) const {
  Match out;
  for (const auto& route : routes) {
    std::map<std::string, std::string> captured;
    bool fits = true;
    size_t i = 0;
    for (; i < route.segments.size() && fits; ++i) {
      const auto& part = route.segments[i];
      const bool capture = part.size() >= 2 && part.front() == '{' && part.back() == '}';
      if (capture && part.ends_with("...}")) {
        std::string rest;
        for (size_t j = i; j < segments.size(); ++j) rest += (j == i ? "" : "/") + segments[j];
        captured[part.substr(1, part.size() - 5)] = rest;
        i = route.segments.size();
        break;
      }
      if (i >= segments.size()) {
        fits = false;
      } else if (capture) {
        captured[part.substr(1, part.size() - 2)] = segments[i];
      } else if (part != segments[i]) {
        fits = false;
      }
    }
    const bool tail = !route.segments.empty() && route.segments.back().ends_with("...}");
    if (!fits || (!tail && segments.size() != route.segments.size())) continue;
    if (route.method != method) {
      if (std::find(out.allowed.begin(), out.allowed.end(), route.method) == out.allowed.end()) out.allowed.push_back(route.method);
      continue;
    }
    if (!out.route) {
      out.route = &route;
      out.parameters = std::move(captured);
    }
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
  std::chrono::milliseconds idle{0};
  bool waiting_head = false;
  // The exchange in flight, if any: it holds its place until it ends.
  std::optional<Place> place;
  bool answered = false;
  bool begun = false;
  bool ended = false;
  bool continued = false;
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
    answered = begun = ended = continued = false;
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
    if (shared->readiness && target.path == "/health" && (request.method() == Verb::get || request.method() == Verb::head)) return health();
    auto matched = shared->router.match(request.method(), target.segments);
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
    progress();
    arm_idle();
    if (options.total)
      total_wait = contract::TimeWait::start(executor(), time, time.now() + *options.total, [self = shared_from_this()] {
        if (self->place) self->abort();
      });
    // The exchange's own copy of its head, client and scheme: the parser is the next request's once
    // this one is answered.
    const auto peer = stream->peer().address();
    auto client = detail::forwarded_client(request, peer, shared->options.trusted_proxies);
    auto scheme = detail::forwarded_scheme(request, peer, shared->options.trusted_proxies, stream->is_tls() ? "https" : "http");
    auto exchange = std::make_shared<Exchange>(shared_from_this(), request, std::move(client), std::move(scheme), std::move(target.path),
                                               std::move(matched.parameters), std::move(target.query), options.body_limit);
    {
      contract::Lock lock(serials_mutex);
      serials[exchange.get()] = serial;
    }
    asio::post(executor(), [call = std::move(call), exchange = std::move(exchange)]() mutable { call(std::move(exchange)); });
  }

  // --- Deadlines ---------------------------------------------------------

  void progress() { last_progress = time.now(); }

  void arm_idle() {
    if (idle.count() <= 0) return;
    idle_wait = contract::TimeWait::start(executor(), time, last_progress + idle, [self = shared_from_this()] {
      if (!self->place || self->closing) return;
      if (self->time.now() - self->last_progress >= self->idle) return self->abort();
      self->arm_idle();
    });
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
    if (head_only) {
      message->content_length(response.body.size());
    } else {
      message->body() = std::move(response.body);
      message->prepare_payload();
    }
    if (head_only) {
      auto writer = std::make_shared<bhttp::response_serializer<bhttp::string_body>>(*message);
      bhttp::async_write_header(*stream, *writer,
                                [self = shared_from_this(), message, writer, keep](boost::beast::error_code error, size_t) { self->written(error, keep); });
      return;
    }
    bhttp::async_write(*stream, *message, [self = shared_from_this(), message, keep](boost::beast::error_code error, size_t) { self->written(error, keep); });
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
    else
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
      bhttp::async_write_header(*stream, *serializer, [self = shared_from_this(), ready = std::move(ready)](boost::beast::error_code error, size_t) {
        self->progress();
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
    bhttp::async_write(*stream, *serializer, [self = shared_from_this(), held, ready = std::move(ready)](boost::beast::error_code error, size_t) {
      if (error == bhttp::error::need_buffer) error = {};
      self->progress();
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
      bhttp::async_write(*stream, *message,
                         [self = shared_from_this(), message, protocol, caller, done = std::move(done)](boost::beast::error_code error, size_t) mutable {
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

  // --- Bodies --------------------------------------------------------------

  // `Expect: 100-continue` is answered by the first read. `then` is told once: empty, or why there
  // is no body to read: the interim answer could not be written (the connection is then aborted), or
  // the exchange was answered meanwhile. An answer that waited for it is written after.
  void continue_then(std::function<void(std::string why)> then) {
    if (continued || !parser || lowered(std::string(head()[bhttp::field::expect])) != "100-continue") {
      continued = true;
      return then({});
    }
    continued = true;
    interim = true;
    static constexpr std::string_view one_hundred = "HTTP/1.1 100 Continue\r\n\r\n";
    asio::async_write(*stream, asio::buffer(one_hundred), [self = shared_from_this(), then = std::move(then)](boost::system::error_code error, size_t) {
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
      bhttp::async_read(*self->stream, self->buffer, *self->parser,
                        [self, piece, room, limit, done = std::move(done)](boost::beast::error_code error, size_t) mutable {
                          if (error == bhttp::error::need_buffer) error = {};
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

Exchange::Exchange(std::shared_ptr<detail::Connection> connection, Request head, asio::ip::address client, std::string scheme, std::string path,
                   std::map<std::string, std::string> parameters, std::multimap<std::string, std::string> query, uint64_t body_limit)
    : _connection(std::move(connection)),
      _head(std::move(head)),
      _client(std::move(client)),
      _scheme(std::move(scheme)),
      _path(std::move(path)),
      _parameters(std::move(parameters)),
      _query(std::move(query)),
      _body_limit(body_limit) {}

Exchange::~Exchange() {
  asio::post(_connection->executor(), [connection = _connection, of = _connection->forget(this), path = _path] { connection->unanswered(of, path); });
}

const std::optional<listen::ClientCertificate>& Exchange::peer_certificate() const noexcept { return _connection->stream->peer_certificate(); }

const std::string& Exchange::listener() const noexcept { return _connection->stream->listener(); }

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

size_t Server::in_flight() const noexcept { return _shared->in_flight.load(); }

}  // namespace dannan::http
