//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/api.h"

#include <algorithm>
#include <array>
#include <boost/asio/post.hpp>
#include <cctype>
#include <charconv>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace dannan::admin {

namespace bhttp = boost::beast::http;

namespace {

constexpr size_t read_piece = 64 * 1024;

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

std::string lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// Compares in time independent of where the two differ; the lengths are not secret.
bool same(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  unsigned char differ = 0;
  for (size_t i = 0; i < a.size(); ++i) differ = static_cast<unsigned char>(differ | (a[i] ^ b[i]));
  return differ == 0;
}

std::string body_of(const json::value& value) {
  const auto bytes = json::to_bytes(value);
  return std::string(bytes.begin(), bytes.end());
}

bool kind_fits(json::kind wanted, const json::value& value) {
  switch (wanted) {
    case json::kind::null:
      return true;
    case json::kind::int64:
      return value.is_int64() || (value.is_uint64() && value.as_uint64() <= static_cast<uint64_t>(INT64_MAX));
    case json::kind::uint64:
      return value.is_uint64() || (value.is_int64() && value.as_int64() >= 0);
    case json::kind::double_:
      return value.is_number();
    default:
      return value.kind() == wanted;
  }
}

bool no_store(std::string_view path) { return path.starts_with("/api/v1/") || path == "/health" || path == "/ready"; }

constexpr std::array<http::Status, 10> table_statuses = {
    http::Status::bad_request,       http::Status::unauthorized,        http::Status::forbidden,         http::Status::not_found,
    http::Status::conflict,          http::Status::precondition_failed, http::Status::payload_too_large, http::Status::precondition_required,
    http::Status::too_many_requests, http::Status::service_unavailable};

}  // namespace

// --- Codes ---------------------------------------------------------------------

Code Code::invalid() { return {"invalid", http::Status::bad_request}; }
Code Code::unauthorized() { return {"unauthorized", http::Status::unauthorized}; }
Code Code::step_up_required() { return {"step_up_required", http::Status::unauthorized}; }
Code Code::forbidden() { return {"forbidden", http::Status::forbidden}; }
Code Code::not_found() { return {"not_found", http::Status::not_found}; }
Code Code::duplicate() { return {"duplicate", http::Status::conflict}; }
Code Code::changed() { return {"changed", http::Status::precondition_failed}; }
Code Code::too_large() { return {"invalid", http::Status::payload_too_large}; }
Code Code::if_match_required() { return {"if_match_required", http::Status::precondition_required}; }
Code Code::rate_limited() { return {"rate_limited", http::Status::too_many_requests}; }
Code Code::busy() { return {"busy", http::Status::service_unavailable}; }
Code Code::unavailable() { return {"unavailable", http::Status::service_unavailable}; }
Code Code::timed_out() { return {"timed_out", http::Status::service_unavailable}; }

Code Code::own(std::string name, http::Status status) {
  const auto dot = name.find('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 == name.size()) throw std::invalid_argument("admin: a service's own code is <service>.<code>: " + name);
  if (std::find(table_statuses.begin(), table_statuses.end(), status) == table_statuses.end())
    throw std::invalid_argument("admin: a service's own code takes one of the table's statuses: " + name);
  return {std::move(name), status};
}

json::value error_json(const Code& code, const std::string& message) {
  return json::object{{"error", json::object{{"code", code.name}, {"message", message}}}};
}

std::string etag_of(const crypto::Hash& hash, std::span<const uint8_t> bytes) {
  constexpr std::string_view digits = "0123456789abcdef";
  const auto digest = hash.digest(bytes);
  std::string out = "\"";
  for (size_t i = 0; i < std::min<size_t>(16, digest.size()); ++i) {
    out += digits[digest[i] >> 4];
    out += digits[digest[i] & 0x0f];
  }
  return out + "\"";
}

// --- Call ----------------------------------------------------------------------

Call::Call(std::shared_ptr<http::Exchange> exchange, Principal principal, std::optional<uint64_t> expires_unix_ms, uint64_t body_bytes, Paging paging,
           http::Headers kit_headers, boost::asio::any_io_executor executor)
    : _exchange(std::move(exchange)),
      _principal(std::move(principal)),
      _expires_unix_ms(expires_unix_ms),
      _body_bytes(body_bytes),
      _paging(paging),
      _kit_headers(std::move(kit_headers)),
      _executor(std::move(executor)) {}

Call::~Call() {
  contract::Lock lock(_mutex);
  if (_deadline) _deadline->cancel();
  if (_expiry) _expiry->cancel();
  if (_beat) _beat->cancel();
}

void Call::arm(const contract::TimeSource& time, const contract::WallClock& wall, std::chrono::milliseconds deadline, bool stream,
               std::chrono::milliseconds stream_idle) {
  std::weak_ptr<Call> weak = weak_from_this();
  auto expire = [weak] {
    if (auto call = weak.lock()) call->refuse(Code::timed_out(), "the request was not answered within its deadline");
  };
  std::shared_ptr<contract::TimeWait> expiry;
  if (stream && _expires_unix_ms) {
    const auto now = wall.unix_ms();
    const auto left = *_expires_unix_ms > now ? *_expires_unix_ms - now : 0;
    expiry = contract::TimeWait::start(_executor, time, time.now() + std::chrono::milliseconds(left), [weak] {
      if (auto call = weak.lock()) call->end();
    });
  }
  auto wait = contract::TimeWait::start(_executor, time, time.now() + deadline, std::move(expire));
  {
    contract::Lock lock(_mutex);
    _deadline = std::move(wait);
    _expiry = std::move(expiry);
  }
  if (stream && stream_idle.count() >= 3) {
    const auto every = stream_idle / 3;
    auto first = contract::TimeWait::start(_executor, time, time.now() + every, [weak, &time, every] {
      if (auto call = weak.lock()) call->beat(time, every);
    });
    contract::Lock lock(_mutex);
    _beat = std::move(first);
  }
}

void Call::beat(const contract::TimeSource& time, std::chrono::milliseconds every) {
  if (_ended.load()) return;
  // The next beat is set before this one's comment goes, so a client that has read a comment knows the
  // next is already due.
  std::weak_ptr<Call> weak = weak_from_this();
  auto next = contract::TimeWait::start(_executor, time, time.now() + every, [weak, &time, every] {
    if (auto call = weak.lock()) call->beat(time, every);
  });
  bool quiet = false;
  {
    contract::Lock lock(_mutex);
    if (_ended.load()) {
      next->cancel();
      return;
    }
    _beat = std::move(next);
    // Behind a write in flight it waits its turn, so one comment at most is ever queued, and a comment
    // read proves the write before it finished.
    quiet = _begun.load() && _queue.empty();
  }
  // An event-stream comment: the client's parser drops it, and its write shows the client still takes.
  if (quiet) queue(Piece{":\n\n", {}, false});
}

bool Call::claim() {
  if (_answered.exchange(true)) return false;
  contract::Lock lock(_mutex);
  if (_deadline) _deadline->cancel();
  return true;
}

http::Headers Call::merged(http::Headers headers) const {
  http::Headers out = _kit_headers;
  for (const auto& field : headers) out.set(field.name_string(), field.value());
  return out;
}

bool Call::respond(http::Status status, const json::value& body, http::Headers headers) {
  if (!claim()) return false;
  http::Response response{status, merged(std::move(headers)), body_of(body)};
  response.headers.set(bhttp::field::content_type, "application/json");
  _exchange->respond(std::move(response));
  return true;
}

bool Call::respond_empty(http::Status status, http::Headers headers) {
  if (!claim()) return false;
  _exchange->respond(http::Response{status, merged(std::move(headers)), {}});
  return true;
}

bool Call::refuse(const Code& code, const std::string& message, http::Headers headers) {
  return respond(code.status, error_json(code, message), std::move(headers));
}

bool Call::begin(http::Status status, http::Headers headers, std::function<void(bool ok)> ready) {
  if (!claim()) return false;
  _begun = true;
  _exchange->begin(status, merged(std::move(headers)), std::nullopt, std::move(ready));
  return true;
}

void Call::write(std::string piece, std::function<void(bool ok)> ready) {
  if (_ended.load() || !_begun.load()) {
    boost::asio::post(_executor, [ready = std::move(ready)] { ready(false); });
    return;
  }
  queue(Piece{std::move(piece), std::move(ready), false});
}

void Call::end() {
  if (!_begun.load() || _ended.exchange(true)) return;
  {
    contract::Lock lock(_mutex);
    if (_expiry) _expiry->cancel();
    if (_beat) _beat->cancel();
  }
  queue(Piece{{}, {}, true});
}

void Call::queue(Piece piece) {
  {
    contract::Lock lock(_mutex);
    _queue.push_back(std::move(piece));
    if (_writing) return;
    _writing = true;
  }
  pump();
}

void Call::pump() {
  Piece next;
  {
    contract::Lock lock(_mutex);
    if (_queue.empty()) {
      _writing = false;
      return;
    }
    next = std::move(_queue.front());
    _queue.pop_front();
  }
  if (next.end) {
    // Nothing follows the end: write() refuses once end() was called.
    _exchange->end();
    return;
  }
  // A failed write closed the connection; the pieces after it are told false by the core in turn.
  _exchange->write(std::move(next.text), [self = shared_from_this(), ready = std::move(next.ready)](bool ok) {
    if (ready) ready(ok);
    self->pump();
  });
}

void Call::read_json(std::vector<Field> fields, std::function<void(std::optional<json::object>)> done) {
  auto refused = [this, &done](const Code& code, const std::string& message) {
    refuse(code, message);
    boost::asio::post(_executor, [done = std::move(done)] { done(std::nullopt); });
  };
  const auto& head = _exchange->head();
  const auto type = std::string_view(head[bhttp::field::content_type]);
  if (lower(trim(type.substr(0, type.find(';')))) != "application/json") return refused(Code::invalid(), "the body must be application/json");
  if (const auto length = std::string_view(head[bhttp::field::content_length]); !length.empty()) {
    uint64_t declared = 0;
    const auto [end, error] = std::from_chars(length.data(), length.data() + length.size(), declared);
    if (error == std::errc() && end == length.data() + length.size() && declared > _body_bytes)
      return refused(Code::too_large(), "the body is larger than this route takes (" + std::to_string(_body_bytes) + " bytes)");
  }
  read_more(std::make_shared<std::string>(), std::move(fields), std::move(done));
}

void Call::read_more(std::shared_ptr<std::string> body, std::vector<Field> fields, std::function<void(std::optional<json::object>)> done) {
  const auto room = static_cast<size_t>(std::min<uint64_t>(read_piece, _body_bytes - std::min<uint64_t>(_body_bytes, body->size()) + 1));
  _exchange->read_body(
      room, [self = shared_from_this(), body, fields = std::move(fields), done = std::move(done)](std::optional<std::string> piece, std::string) mutable {
        if (!piece) {
          // The connection failed; nobody is left to answer.
          self->claim();
          done(std::nullopt);
          return;
        }
        if (piece->empty()) return self->finish_json(*body, fields, std::move(done));
        *body += *piece;
        if (body->size() > self->_body_bytes) {
          self->refuse(Code::too_large(), "the body is larger than this route takes (" + std::to_string(self->_body_bytes) + " bytes)");
          done(std::nullopt);
          return;
        }
        self->read_more(std::move(body), std::move(fields), std::move(done));
      });
}

void Call::finish_json(const std::string& body, const std::vector<Field>& fields, std::function<void(std::optional<json::object>)> done) {
  auto refused = [&](const std::string& message) {
    refuse(Code::invalid(), message);
    done(std::nullopt);
  };
  std::string why;
  auto value = json::parse(std::string_view(body), &why);
  if (!value) return refused("the body is not JSON: " + why);
  if (!value->is_object()) return refused("the body must be a JSON object");
  auto& object = value->as_object();
  for (const auto& [name, field] : object) {
    const auto known = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return f.name == name; });
    if (known == fields.end()) return refused("unknown field: " + std::string(name));
    if (!kind_fits(known->kind, field)) return refused("field of the wrong kind: " + std::string(name));
  }
  for (const auto& field : fields)
    if (field.required && !object.contains(field.name)) return refused("missing field: " + field.name);
  done(std::move(object));
}

bool Call::if_match(const std::string& current) {
  const auto& head = _exchange->head();
  const auto found = head.find(bhttp::field::if_match);
  if (found == head.end()) {
    refuse(Code::if_match_required(), "a change needs If-Match with the version it changes");
    return false;
  }
  std::string_view rest = found->value();
  while (!rest.empty()) {
    const auto comma = rest.find(',');
    const auto tag = trim(rest.substr(0, comma));
    if ((tag == "*" && !current.empty()) || (!current.empty() && tag == current)) return true;
    if (comma == std::string_view::npos) break;
    rest.remove_prefix(comma + 1);
  }
  refuse(Code::changed(), "the version named is no longer current");
  return false;
}

// --- Api -----------------------------------------------------------------------

Api::Api(ApiOptions options, Verifier& verifier, const contract::TimeSource& time, const contract::WallClock& wall, boost::asio::any_io_executor executor,
         status::ScopedLogger logger)
    : _options(std::move(options)), _verifier(verifier), _time(time), _wall(wall), _executor(std::move(executor)), _logger(std::move(logger)) {
  if (_options.page_default == 0 || _options.page_default > _options.page_ceiling)
    throw std::invalid_argument("admin.page_default must be from 1 to admin.page_ceiling (" + std::to_string(_options.page_ceiling) + "), not " +
                                std::to_string(_options.page_default));
}

void Api::add(http::Verb method, std::string pattern, std::string scope, Handler handler, RouteOptions options) {
  if (scope.empty()) throw std::invalid_argument("admin: a route needs a scope: " + pattern);
  http::RouteOptions http_options;
  // read_json counts the body itself, so its 413 carries the kit's headers.
  http_options.body_limit = UINT64_MAX;
  // A stream's writes are bounded by the stream idle; any other route's by its deadline, which the
  // core's idle must not reach first, or the connection closes unanswered.
  http_options.idle = options.stream ? _options.stream_idle : options.deadline.value_or(_options.deadline) + std::chrono::seconds(1);
  _added.push_back({method, pattern, scope, options});
  _routes.push_back({method, std::move(pattern), std::move(scope), std::move(handler), false, std::move(options), http_options});
}

void Api::open(http::Verb method, std::string pattern, Handler handler, RouteOptions options) {
  http::RouteOptions http_options;
  http_options.body_limit = UINT64_MAX;
  // A stream's writes are bounded by the stream idle; any other route's by its deadline, which the
  // core's idle must not reach first, or the connection closes unanswered.
  http_options.idle = options.stream ? _options.stream_idle : options.deadline.value_or(_options.deadline) + std::chrono::seconds(1);
  options.acr_values.clear();
  options.max_age.reset();
  _added.push_back({method, pattern, {}, options});
  _routes.push_back({method, std::move(pattern), {}, std::move(handler), true, std::move(options), http_options});
}

std::string Api::methods() const {
  std::vector<http::Verb> seen;
  std::string out;
  for (const auto& route : _routes) {
    if (std::find(seen.begin(), seen.end(), route.method) != seen.end()) continue;
    seen.push_back(route.method);
    if (!out.empty()) out += ", ";
    out += std::string(bhttp::to_string(route.method));
  }
  return out;
}

void Api::install(http::Router& router) const {
  std::vector<std::string> patterns;
  for (size_t i = 0; i < _routes.size(); ++i) {
    router.add(
        _routes[i].method, _routes[i].pattern, [this, i](std::shared_ptr<http::Exchange> exchange) { serve(i, std::move(exchange)); }, _routes[i].http_options);
    if (std::find(patterns.begin(), patterns.end(), _routes[i].pattern) == patterns.end()) patterns.push_back(_routes[i].pattern);
  }
  for (const auto& pattern : patterns) router.add(http::Verb::options, pattern, [this](std::shared_ptr<http::Exchange> exchange) { preflight(exchange); });
  router.fallback([this](std::shared_ptr<http::Exchange> exchange, bool, std::vector<http::Verb>) { refuse(exchange, Code::not_found(), "no such route"); });
}

std::function<http::Response(http::Status, const std::string&)> Api::error_body() const {
  return [](http::Status status, const std::string& reason) {
    std::string code;
    switch (status) {
      case http::Status::not_found:
      case http::Status::method_not_allowed:
        code = "not_found";
        break;
      case http::Status::service_unavailable:
        code = "busy";
        break;
      case http::Status::internal_server_error:
        code = "internal";
        break;
      default:
        code = "invalid";
    }
    http::Response response{status, {}, body_of(error_json(Code{code, status}, reason))};
    response.headers.set(bhttp::field::content_type, "application/json");
    response.headers.set(bhttp::field::vary, "Origin");
    response.headers.set(bhttp::field::cache_control, "no-store");
    return response;
  };
}

http::Headers Api::kit_headers(const http::Exchange& exchange) const {
  http::Headers out;
  out.set(bhttp::field::vary, "Origin");
  const auto origin = std::string_view(exchange.head()[bhttp::field::origin]);
  if (!origin.empty() && std::find(_options.cors_origins.begin(), _options.cors_origins.end(), origin) != _options.cors_origins.end()) {
    out.set(bhttp::field::access_control_allow_origin, origin);
    out.set(bhttp::field::access_control_expose_headers, "ETag, WWW-Authenticate");
  }
  if (no_store(exchange.path())) out.set(bhttp::field::cache_control, "no-store");
  return out;
}

void Api::refuse(const std::shared_ptr<http::Exchange>& exchange, const Code& code, const std::string& message, http::Headers headers) const {
  http::Response response{code.status, kit_headers(*exchange), body_of(error_json(code, message))};
  for (const auto& field : headers) response.headers.set(field.name_string(), field.value());
  response.headers.set(bhttp::field::content_type, "application/json");
  exchange->respond(std::move(response));
}

void Api::preflight(const std::shared_ptr<http::Exchange>& exchange) const {
  http::Response response{http::Status::no_content, kit_headers(*exchange), {}};
  if (response.headers.count(bhttp::field::access_control_allow_origin) > 0) {
    response.headers.set(bhttp::field::access_control_allow_headers, "Authorization, Content-Type, If-Match");
    response.headers.set(bhttp::field::access_control_allow_methods, methods());
  }
  exchange->respond(std::move(response));
}

void Api::serve(size_t index, std::shared_ptr<http::Exchange> exchange) const {
  const auto& route = _routes[index];
  if (route.open) return checked(index, std::move(exchange), Verdict{Verdict::Kind::resolved, {}, std::nullopt, {}});
  const auto authorization = trim(std::string_view(exchange->head()[bhttp::field::authorization]));
  const auto space = authorization.find(' ');
  const auto token = space == std::string_view::npos ? std::string_view() : trim(authorization.substr(space + 1));
  if (space == std::string_view::npos || lower(authorization.substr(0, space)) != "bearer" || token.empty() || token.find(' ') != std::string_view::npos) {
    http::Headers challenge;
    challenge.set(bhttp::field::www_authenticate, "Bearer realm=\"" + _options.service + "\"");
    return refuse(exchange, Code::unauthorized(), "a bearer credential is needed", std::move(challenge));
  }
  _verifier.verify(std::string(token), _executor,
                   [this, index, exchange = std::move(exchange)](Verdict verdict) mutable { checked(index, std::move(exchange), std::move(verdict)); });
}

void Api::checked(size_t index, std::shared_ptr<http::Exchange> exchange, Verdict verdict) const {
  const auto& route = _routes[index];
  const auto now = _wall.unix_ms();
  if (verdict.kind == Verdict::Kind::failed) {
    _logger.warn("the verifier could not answer for " + exchange->path() + ": " + verdict.why);
    return refuse(exchange, Code::unavailable(), "the credential could not be checked now");
  }
  if (verdict.kind == Verdict::Kind::unresolved || (verdict.expires_unix_ms && *verdict.expires_unix_ms <= now)) {
    http::Headers challenge;
    challenge.set(bhttp::field::www_authenticate, "Bearer realm=\"" + _options.service + "\"");
    return refuse(exchange, Code::unauthorized(), "the credential is not known", std::move(challenge));
  }
  const auto& principal = verdict.principal;
  if (!route.open) {
    bool scoped = false;
    for (const auto& scope : principal.scopes) scoped = scoped || same(scope, route.scope);
    if (!scoped) return refuse(exchange, Code::forbidden(), "the credential lacks the scope " + route.scope);
    const auto& acr = route.options.acr_values;
    const bool acr_short = !acr.empty() && (!principal.acr || std::find(acr.begin(), acr.end(), *principal.acr) == acr.end());
    const auto& max_age = route.options.max_age;
    const bool age_short = max_age && (!principal.auth_time_unix_ms || *principal.auth_time_unix_ms > now ||
                                       now - *principal.auth_time_unix_ms > static_cast<uint64_t>(max_age->count()) * 1000);
    if (acr_short || age_short) {
      std::string challenge = "Bearer error=\"insufficient_user_authentication\"";
      if (!acr.empty()) {
        challenge += ", acr_values=\"";
        for (size_t i = 0; i < acr.size(); ++i) challenge += (i ? " " : "") + acr[i];
        challenge += "\"";
      }
      if (max_age) challenge += ", max_age=\"" + std::to_string(max_age->count()) + "\"";
      http::Headers headers;
      headers.set(bhttp::field::www_authenticate, challenge);
      return refuse(exchange, Code::step_up_required(), "this route needs a stronger or more recent sign-in", std::move(headers));
    }
  }
  auto headers = kit_headers(*exchange);
  auto call = std::make_shared<Call>(std::move(exchange), principal, verdict.expires_unix_ms, route.options.body_bytes.value_or(_options.body_bytes),
                                     Paging{_options.page_ceiling, _options.page_default}, std::move(headers), _executor);
  call->arm(_time, _wall, route.options.deadline.value_or(_options.deadline), route.options.stream, _options.stream_idle);
  try {
    route.handler(call);
  } catch (const std::exception& error) {
    _logger.error("an admin handler threw for " + call->exchange()->path() + ": " + error.what());
  } catch (...) {
    _logger.error("an admin handler threw for " + call->exchange()->path());
  }
}

}  // namespace dannan::admin
