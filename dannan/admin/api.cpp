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
#include <cstdint>
#include <exception>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dannan/http/head.h"
#include "dannan/identity/crypto.h"

namespace dannan::admin {

namespace bhttp = boost::beast::http;

namespace {

constexpr size_t read_piece = 64 * 1024;

// --- The OpenAPI document's parts ---

// A router pattern as OpenAPI writes its path, and its captures: `{rest...}` is `{rest}`.
std::pair<std::string, std::vector<std::string>> openapi_path(const std::string& pattern) {
  std::string path;
  std::vector<std::string> captures;
  size_t at = 0;
  while (at < pattern.size()) {
    const auto open = pattern.find('{', at);
    const auto close = open == std::string::npos ? std::string::npos : pattern.find('}', open);
    if (close == std::string::npos) {
      path += pattern.substr(at);
      break;
    }
    std::string name = pattern.substr(open + 1, close - open - 1);
    if (name.ends_with("...")) name.resize(name.size() - 3);
    path += pattern.substr(at, open - at) + "{" + name + "}";
    captures.push_back(std::move(name));
    at = close + 1;
  }
  return {std::move(path), std::move(captures)};
}

json::value whole(uint64_t n) {
  if (n <= static_cast<uint64_t>(INT64_MAX)) return static_cast<int64_t>(n);
  return n;
}

const char* kind_name(FieldKind kind) {
  switch (kind) {
    case FieldKind::string:
      return "string";
    case FieldKind::number:
      return "number";
    case FieldKind::boolean:
      return "boolean";
    case FieldKind::time:
      return "time";
    case FieldKind::enumeration:
      return "enumeration";
  }
  return "string";
}

json::object query_parameter(const std::string& name, json::object schema, const std::string& description) {
  return json::object{{"name", name}, {"in", "query"}, {"required", false}, {"schema", std::move(schema)}, {"description", description}};
}

std::string joined(const std::vector<std::string>& names) {
  std::string out;
  for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
  return out;
}

// A list's query parameters, as lists.h reads them, and its x-tir-list.
void describe_list(const ListSchema& schema, const Paging& paging, json::array& parameters, json::object& operation) {
  const std::string default_sort = schema.default_sort.empty() ? "id" : schema.default_sort;
  std::vector<std::string> names, texts;
  for (const auto& field : schema.fields) {
    names.push_back(field.name);
    if (field.text) texts.push_back(field.name);
  }
  parameters.push_back(
      query_parameter("limit", json::object{{"type", "integer"}, {"minimum", 1}},
                      "the most items on the page: above " + std::to_string(paging.ceiling) + " it is cut to it; none: " + std::to_string(paging.page)));
  parameters.push_back(query_parameter("cursor", json::object{{"type", "string"}}, "where the page resumes: a page's next, sent back as it came"));
  parameters.push_back(
      query_parameter("sort", json::object{{"type", "string"}},
                      "fields joined by ',', each '-' first for descending, the id breaking the last tie: " + joined(names) + "; none: " + default_sort));
  if (!texts.empty())
    parameters.push_back(query_parameter("q", json::object{{"type", "string"}}, "keeps items whose " + joined(texts) + " contains it, case ignored"));
  json::array fields;
  for (const auto& field : schema.fields) {
    parameters.push_back(query_parameter("filter[" + field.name + "]", json::object{{"type", "string"}},
                                         "keeps items whose " + field.name + " is one of these values, joined by ','"));
    if (field.kind == FieldKind::number || field.kind == FieldKind::time) {
      const char* type = field.kind == FieldKind::number ? "number" : "integer";
      for (const char* op : {"gt", "gte", "lt", "lte"})
        parameters.push_back(
            query_parameter("filter[" + field.name + "][" + op + "]", json::object{{"type", type}}, "keeps a range of " + field.name + " (" + op + ")"));
    }
    json::object about{{"name", field.name}, {"kind", kind_name(field.kind)}};
    if (field.kind == FieldKind::enumeration) {
      json::array values;
      for (const auto& value : field.order) values.push_back(json::string(value));
      about["values"] = std::move(values);
    }
    about["text"] = field.text;
    fields.push_back(std::move(about));
  }
  operation["x-tir-list"] = json::object{
      {"fields", std::move(fields)}, {"default_sort", default_sort}, {"page_default", whole(paging.page)}, {"page_ceiling", whole(paging.ceiling)}};
}

json::object components() {
  const json::object error_body{{"type", "object"},
                                {"required", json::array{"code", "message"}},
                                {"properties", json::object{{"code", json::object{{"type", "string"}}}, {"message", json::object{{"type", "string"}}}}}};
  return json::object{
      {"securitySchemes", json::object{{"bearer", json::object{{"type", "http"}, {"scheme", "bearer"}}}}},
      {"schemas",
       json::object{
           {"Error", json::object{{"type", "object"}, {"required", json::array{"error"}}, {"properties", json::object{{"error", error_body}}}}},
           {"Page", json::object{{"type", "object"},
                                 {"required", json::array{"items", "next"}},
                                 {"properties",
                                  json::object{{"items", json::object{{"type", "array"}}}, {"next", json::object{{"type", json::array{"string", "null"}}}}}}}},
       }},
  };
}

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

bool no_store(std::string_view path, const std::string& base) { return path.starts_with(base + "api/v1/") || path == "/health" || path == "/ready"; }

// The route rule (admin-api.md, "Scopes"): a scope is held by that scope, and a scope of this service by its
// admin scope too; no other scope includes another.
bool holds(const std::vector<std::string>& scopes, const std::string& service, const std::string& wanted) {
  const auto admin = service + ":admin";
  const bool ours = wanted.starts_with(service + ":");
  bool held = false;
  for (const auto& scope : scopes) held = held || same(scope, wanted) || (ours && same(scope, admin));
  return held;
}

// The WWW-Authenticate a sign-on short of `acr` or `max_age` is answered with; none when it meets both.
std::optional<std::string> step_up_challenge(const Principal& principal, const std::vector<std::string>& acr, std::optional<std::chrono::seconds> max_age,
                                             uint64_t now) {
  const bool acr_short = !acr.empty() && (!principal.acr || std::find(acr.begin(), acr.end(), *principal.acr) == acr.end());
  const bool age_short = max_age && (!principal.auth_time_unix_ms || *principal.auth_time_unix_ms > now ||
                                     now - *principal.auth_time_unix_ms > static_cast<uint64_t>(max_age->count()) * 1000);
  if (!acr_short && !age_short) return std::nullopt;
  std::string challenge = "Bearer error=\"insufficient_user_authentication\"";
  if (!acr.empty()) {
    challenge += ", acr_values=\"";
    for (size_t i = 0; i < acr.size(); ++i) challenge += (i ? " " : "") + acr[i];
    challenge += "\"";
  }
  if (max_age) challenge += ", max_age=\"" + std::to_string(max_age->count()) + "\"";
  return challenge;
}

constexpr const char* step_up_message = "this route needs a stronger or more recent sign-in";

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
Code Code::internal() { return {"internal", http::Status::internal_server_error}; }
Code Code::no_majority() { return {"no_majority", http::Status::conflict}; }
Code Code::short_of_majority() { return {"short_of_majority", http::Status::service_unavailable}; }

Code Code::own(std::string name, http::Status status) {
  const auto dot = name.find('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 == name.size()) throw std::invalid_argument("admin: a service's own code is <service>.<code>: " + name);
  if (std::find(table_statuses.begin(), table_statuses.end(), status) == table_statuses.end())
    throw std::invalid_argument("admin: a service's own code takes one of the table's statuses: " + name);
  return {std::move(name), status};
}

json::value error_json(const Code& code, const std::string& message, json::object evidence) {
  json::object error{{"code", code.name}, {"message", message}};
  if (!evidence.empty()) error["evidence"] = std::move(evidence);
  return json::object{{"error", std::move(error)}};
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

Call::Call(std::shared_ptr<http::Exchange> exchange, std::string service, Principal principal, std::optional<uint64_t> expires_unix_ms, CallBounds bounds,
           Paging paging, http::Headers kit_headers, boost::asio::any_io_executor executor, std::shared_ptr<RouteCounters> counters)
    : _exchange(std::move(exchange)),
      _service(std::move(service)),
      _principal(std::move(principal)),
      _expires_unix_ms(expires_unix_ms),
      _bounds(bounds),
      _paging(paging),
      _kit_headers(std::move(kit_headers)),
      _executor(std::move(executor)),
      _counters(counters ? std::move(counters) : std::make_shared<RouteCounters>()) {}

Call::~Call() {
  contract::Lock lock(_mutex);
  if (_deadline) _deadline->cancel();
  if (_expiry) _expiry->cancel();
}

void Call::arm(const contract::TimeSource& time, const contract::WallClock& wall, std::chrono::milliseconds deadline, bool stream) {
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
  const auto now = time.now();
  auto wait = contract::TimeWait::start(_executor, time, now + deadline, std::move(expire));
  {
    contract::Lock lock(_mutex);
    _deadline = std::move(wait);
    _expiry = std::move(expiry);
    _wall = &wall;
    _time = &time;
    _deadline_at = now + deadline;
    _latest = now + deadline + _bounds.transfer;
  }
}

void Call::pause_deadline() {
  contract::Lock lock(_mutex);
  if (!_time || !_deadline || _paused) return;
  _deadline->cancel();
  _paused = true;
  _paused_at = _time->now();
}

void Call::resume_deadline() {
  if (_answered.load()) return;
  contract::Lock lock(_mutex);
  if (!_paused) return;
  _paused = false;
  // What was left of the deadline when the body began, run from now, and never past what the core allows.
  const auto left = std::max(_deadline_at - _paused_at, contract::TimePoint::duration::zero());
  const auto at = std::min(_time->now() + left, _latest);
  _deadline_at = at;
  std::weak_ptr<Call> weak = weak_from_this();
  _deadline = contract::TimeWait::start(_executor, *_time, at, [weak] {
    if (auto call = weak.lock()) call->refuse(Code::timed_out(), "the request was not answered within its deadline");
  });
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

bool Call::respond_spread(http::Status status, json::object body, const Spread& spread, http::Headers headers) {
  if (spread.held >= spread.sought) {
    if (status == http::Status::no_content) return respond_empty(status, std::move(headers));
    return respond(status, std::move(body), std::move(headers));
  }
  headers.set("Tir-Spread", "held=" + std::to_string(spread.held) + ", sought=" + std::to_string(spread.sought));
  body["spread"] = json::object{{"held", whole(spread.held)}, {"sought", whole(spread.sought)}};
  return respond(status == http::Status::no_content ? http::Status::ok : status, std::move(body), std::move(headers));
}

bool Call::refuse(const Code& code, const std::string& message, http::Headers headers, json::object evidence) {
  return respond(code.status, error_json(code, message, std::move(evidence)), std::move(headers));
}

bool Call::begin(http::Status status, http::Headers headers, std::function<void(bool ok)> ready) {
  if (!claim()) return false;
  {
    // The head is the first write: what is written before it has gone waits behind it.
    contract::Lock lock(_mutex);
    _writing = true;
  }
  _begun = true;
  _exchange->begin(status, merged(std::move(headers)), std::nullopt, [self = shared_from_this(), ready = std::move(ready)](bool ok) {
    if (ready) ready(ok);
    self->pump();
  });
  return true;
}

void Call::write(std::string piece, std::function<void(bool ok)> ready) {
  const auto refused = [this](std::function<void(bool ok)> told) {
    if (told) boost::asio::post(_executor, [told = std::move(told)] { told(false); });
  };
  if (_ended.load() || !_begun.load()) return refused(std::move(ready));
  if (piece.size() > _bounds.event_bytes) {
    // The service's own fault, not the client's: the stream goes on.
    ++_counters->events_refused;
    return refused(std::move(ready));
  }
  std::vector<std::function<void(bool ok)>> dropped;
  bool overflowed = false;
  bool late = false;
  bool start = false;
  {
    contract::Lock lock(_mutex);
    if (_queued_bytes + piece.size() > _bounds.queue_bytes) {
      // The client takes less than the service says: the stream ends behind the write in flight, and the
      // client reconnects. An end() that came first already queued the end.
      if (_ended.exchange(true)) {
        late = true;
      } else {
        for (auto& queued : _queue)
          if (queued.ready) dropped.push_back(std::move(queued.ready));
        _queue.clear();
        _queued_bytes = 0;
        _queue.push_back(Piece{{}, {}, true});
        if (_expiry) _expiry->cancel();
        overflowed = true;
      }
    } else {
      _queued_bytes += piece.size();
      _queue.push_back(Piece{std::move(piece), std::move(ready), false});
    }
    if (!late && !_writing) start = _writing = true;
  }
  if (late) return refused(std::move(ready));
  if (overflowed) {
    ++_counters->stream_overflows;
    refused(std::move(ready));
    for (auto& told : dropped) refused(std::move(told));
  }
  if (start) pump();
}

void Call::end() {
  if (!_begun.load() || _ended.exchange(true)) return;
  {
    contract::Lock lock(_mutex);
    if (_expiry) _expiry->cancel();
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
    _queued_bytes -= next.text.size();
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

namespace {

// A body may hold a password: no copy of one is left in memory the allocator hands on.
void wipe(std::string& text) {
  identity::cleanse(std::span(reinterpret_cast<uint8_t*>(text.data()), text.size()));
  text.clear();
}

// Appends `piece` and wipes it. A string growing by itself frees its old buffer as it was, so it is grown by hand.
void append_wiped(std::string& body, std::string& piece) {
  if (body.capacity() - body.size() < piece.size()) {
    std::string larger;
    larger.reserve(std::max(body.capacity() * 2, body.size() + piece.size()));
    larger.append(body);
    wipe(body);
    body = std::move(larger);
  }
  body.append(piece);
  wipe(piece);
}

}  // namespace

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
    if (error == std::errc() && end == length.data() + length.size() && declared > _bounds.body_bytes)
      return refused(Code::too_large(), "the body is larger than this route takes (" + std::to_string(_bounds.body_bytes) + " bytes)");
  }
  pause_deadline();
  read_more(std::make_shared<std::string>(), std::move(fields), std::move(done));
}

void Call::read_more(std::shared_ptr<std::string> body, std::vector<Field> fields, std::function<void(std::optional<json::object>)> done) {
  const auto bound = _bounds.body_bytes;
  const auto room = static_cast<size_t>(std::min<uint64_t>(read_piece, bound - std::min<uint64_t>(bound, body->size()) + 1));
  _exchange->read_body(
      room, [self = shared_from_this(), body, fields = std::move(fields), done = std::move(done)](std::optional<std::string> piece, std::string) mutable {
        if (!piece) {
          // The connection failed; nobody is left to answer.
          wipe(*body);
          self->claim();
          done(std::nullopt);
          return;
        }
        if (piece->empty()) {
          self->resume_deadline();
          return self->finish_json(*body, fields, std::move(done));
        }
        append_wiped(*body, *piece);
        if (body->size() > self->_bounds.body_bytes) {
          wipe(*body);
          self->refuse(Code::too_large(), "the body is larger than this route takes (" + std::to_string(self->_bounds.body_bytes) + " bytes)");
          done(std::nullopt);
          return;
        }
        self->read_more(std::move(body), std::move(fields), std::move(done));
      });
}

void Call::finish_json(std::string& body, const std::vector<Field>& fields, std::function<void(std::optional<json::object>)> done) {
  auto refused = [&](const std::string& message) {
    refuse(Code::invalid(), message);
    done(std::nullopt);
  };
  std::string why;
  auto value = json::parse(std::string_view(body), &why);
  wipe(body);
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

bool Call::has_scope(const std::string& scope) const { return holds(_principal.scopes, _service, scope); }

bool Call::demand_scope(const std::string& scope) {
  if (has_scope(scope)) return true;
  refuse(Code::forbidden(), "the credential lacks the scope " + scope);
  return false;
}

bool Call::demand_step_up(const std::vector<std::string>& acr_values, std::optional<std::chrono::seconds> max_age) {
  const contract::WallClock* wall;
  {
    contract::Lock lock(_mutex);
    wall = _wall;
  }
  // Unarmed, a call has no clock: only a test makes one, and then only a sign-on with no max_age is met.
  const auto challenge = step_up_challenge(_principal, acr_values, max_age, wall ? wall->unix_ms() : 0);
  if (!challenge) return true;
  http::Headers headers;
  headers.set(bhttp::field::www_authenticate, *challenge);
  refuse(Code::step_up_required(), step_up_message, std::move(headers));
  return false;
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

bool Call::if_held(const std::string& held) {
  const auto& head = _exchange->head();
  // `*` names no version; any tag is a guard this object cannot keep.
  if (const auto match = head.find(bhttp::field::if_match); match != head.end() && trim(std::string_view(match->value())) != "*") {
    refuse(Code::invalid(), "this object is merged, so If-Match cannot guard it: send If-Held with the version this node showed");
    return false;
  }
  const auto found = head.find("If-Held");
  if (found == head.end()) return true;
  // One tag, compared whole: a list, a weak tag or `*` names no version this node holds.
  if (!held.empty() && trim(std::string_view(found->value())) == held) return true;
  refuse(Code::own(_service + ".not_held", http::Status::precondition_failed), "this node holds another version than the one named");
  return false;
}

// --- Api -----------------------------------------------------------------------

Api::Api(ApiOptions options, Verifier& verifier, const contract::TimeSource& time, const contract::WallClock& wall, boost::asio::any_io_executor executor,
         status::ScopedLogger logger)
    : _options(std::move(options)), _verifier(verifier), _time(time), _wall(wall), _executor(std::move(executor)), _logger(std::move(logger)) {
  if (_options.page_default == 0 || _options.page_default > _options.page_ceiling)
    throw std::invalid_argument("admin.page_default must be from 1 to admin.page_ceiling (" + std::to_string(_options.page_ceiling) + "), not " +
                                std::to_string(_options.page_default));
  http::detail::base_segments(_options.base);
  RouteOptions document;
  document.summary = "this document: the service's API, OpenAPI 3.1";
  document.head = true;
  add(
      http::Verb::get, "/api/v1/openapi.json", _options.service + ":read", [this](std::shared_ptr<Call> call) { call->respond(http::Status::ok, openapi()); },
      std::move(document));
}

// A stream's writes are bounded by the stream idle; it has no handler bound, since a stream with nothing to
// say holds its exchange with nothing pending, ended by its credential. Any other route's handler is
// bounded by its deadline, which the core's bounds must not reach first, or the connection closes
// unanswered.
// The whole exchange is bounded by deadline + transfer, with the same margin, so the kit's 503 comes first
// when the handler is late; a stream by stream_total alone. The core tells when the whole bound passed.
http::RouteOptions Api::core_options(const RouteOptions& options, std::shared_ptr<RouteCounters> counters) const {
  http::RouteOptions http_options;
  // read_json counts the body itself, so its 413 carries the kit's headers.
  http_options.body_limit = UINT64_MAX;
  http_options.dot_names = options.dot_names;
  const auto margin = std::chrono::seconds(1);
  if (options.stream) {
    http_options.idle = _options.stream_idle;
    http_options.handler_idle = std::chrono::milliseconds(0);
    http_options.total = _options.stream_total;
  } else {
    const auto deadline = options.deadline.value_or(_options.deadline);
    http_options.idle = deadline + margin;
    http_options.total = deadline + options.transfer.value_or(_options.transfer) + margin;
  }
  http_options.total_passed = [counters = std::move(counters)](bool answered) { ++(answered ? counters->bodies_timed_out : counters->answers_cut); };
  return http_options;
}

CallBounds Api::bounds(const RouteOptions& options) const {
  CallBounds out;
  out.body_bytes = options.body_bytes.value_or(_options.body_bytes);
  out.event_bytes = options.event_bytes.value_or(out.body_bytes);
  const auto queue = options.stream_queue_bytes ? options.stream_queue_bytes : _options.stream_queue_bytes;
  out.queue_bytes = queue.value_or(out.event_bytes > UINT64_MAX / 4 ? UINT64_MAX : out.event_bytes * 4);
  out.transfer = options.transfer.value_or(_options.transfer);
  return out;
}

std::vector<Api::Counts> Api::counts() const {
  std::vector<Counts> out;
  out.reserve(_routes.size());
  for (const auto& route : _routes)
    out.push_back({route.method, route.pattern, route.counters->stream_overflows.load(), route.counters->events_refused.load(),
                   route.counters->bodies_timed_out.load(), route.counters->answers_cut.load()});
  return out;
}

void Api::add(http::Verb method, std::string pattern, std::string scope, Handler handler, RouteOptions options) {
  if (scope.empty()) throw std::invalid_argument("admin: a route needs a scope: " + pattern);
  auto counters = std::make_shared<RouteCounters>();
  const auto http_options = core_options(options, counters);
  _added.push_back({method, pattern, scope, options});
  _routes.push_back({method, std::move(pattern), std::move(scope), std::move(handler), false, std::move(options), http_options, std::move(counters)});
}

void Api::open(http::Verb method, std::string pattern, Handler handler, RouteOptions options) {
  auto counters = std::make_shared<RouteCounters>();
  const auto http_options = core_options(options, counters);
  options.acr_values.clear();
  options.max_age.reset();
  _added.push_back({method, pattern, {}, options});
  _routes.push_back({method, std::move(pattern), {}, std::move(handler), true, std::move(options), http_options, std::move(counters)});
}

json::object Api::openapi() const {
  const Paging paging{_options.page_ceiling, _options.page_default};
  json::object paths;
  for (const auto& added : _added) {
    const auto& options = added.options;
    auto [path, captures] = openapi_path(placed(added.pattern, options));
    json::object operation;
    if (!options.summary.empty()) operation["summary"] = options.summary;
    json::array security;
    if (!added.scope.empty()) security.push_back(json::object{{"bearer", json::array{json::string(added.scope)}}});
    operation["security"] = std::move(security);
    json::array parameters;
    for (const auto& capture : captures)
      parameters.push_back(json::object{{"name", capture}, {"in", "path"}, {"required", true}, {"schema", json::object{{"type", "string"}}}});
    if (options.list) describe_list(*options.list, paging, parameters, operation);
    for (const auto& parameter : options.parameters) parameters.push_back(parameter);
    if (!parameters.empty()) operation["parameters"] = std::move(parameters);

    if (options.request_body) operation["requestBody"] = *options.request_body;

    json::object responses;
    if (options.list) {
      json::value page = json::object{{"$ref", "#/components/schemas/Page"}};
      if (options.item_schema) {
        json::object items{{"type", "array"}, {"items", *options.item_schema}};
        json::object typed{{"type", "object"}, {"properties", json::object{{"items", std::move(items)}}}};
        page = json::object{{"allOf", json::array{std::move(page), std::move(typed)}}};
      }
      responses["200"] = json::object{{"description", "a page"}, {"content", json::object{{"application/json", json::object{{"schema", std::move(page)}}}}}};
    } else if (options.stream)
      responses["200"] = json::object{{"description", "the event stream"},
                                      {"content", json::object{{"text/event-stream", json::object{{"schema", json::object{{"type", "string"}}}}}}}};
    else
      responses["2XX"] = json::object{{"description", "the answer"}};
    responses["default"] =
        json::object{{"description", "an error in the contract's shape"},
                     {"content", json::object{{"application/json", json::object{{"schema", json::object{{"$ref", "#/components/schemas/Error"}}}}}}}};
    for (const auto& [status, response] : options.responses) responses[status] = response;
    operation["responses"] = std::move(responses);

    operation["x-tir-deadline-ms"] = static_cast<int64_t>(options.deadline.value_or(_options.deadline).count());
    const auto route_bounds = bounds(options);
    operation["x-tir-body-bytes"] = whole(route_bounds.body_bytes);
    if (options.stream) {
      operation["x-tir-event-bytes"] = whole(route_bounds.event_bytes);
      operation["x-tir-queue-bytes"] = whole(route_bounds.queue_bytes);
      if (_options.stream_total) operation["x-tir-total-ms"] = static_cast<int64_t>(_options.stream_total->count());
    } else {
      operation["x-tir-transfer-ms"] = static_cast<int64_t>(route_bounds.transfer.count());
    }
    if (!options.acr_values.empty() || options.max_age) {
      json::object step_up;
      if (!options.acr_values.empty()) {
        json::array acr;
        for (const auto& value : options.acr_values) acr.push_back(json::string(value));
        step_up["acr_values"] = std::move(acr);
      }
      if (options.max_age) step_up["max_age_s"] = static_cast<int64_t>(options.max_age->count());
      operation["x-tir-step-up"] = std::move(step_up);
    }
    if (options.stream) operation["x-tir-stream"] = true;

    auto& entry = paths[path];
    if (!entry.is_object()) entry = json::object{};
    entry.as_object()[lower(bhttp::to_string(added.method))] = std::move(operation);
  }
  auto parts = components();
  auto& schemas = parts["schemas"].as_object();
  for (const auto& [name, schema] : _options.schemas)
    if (!schemas.contains(name)) schemas[name] = schema;
  return json::object{{"openapi", "3.1.0"},
                      {"info", json::object{{"title", _options.service}, {"version", _options.version}}},
                      {"paths", std::move(paths)},
                      {"components", std::move(parts)}};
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

std::string Api::placed(const std::string& pattern, const RouteOptions& options) const {
  // A pattern that does not begin with '/' is left for the router to refuse.
  return options.at_root || !pattern.starts_with('/') ? pattern : _options.base + pattern.substr(1);
}

void Api::install(http::Router& router) const {
  std::vector<std::string> patterns;
  for (size_t i = 0; i < _routes.size(); ++i) {
    const auto pattern = placed(_routes[i].pattern, _routes[i].options);
    router.add(_routes[i].method, pattern, [this, i](std::shared_ptr<http::Exchange> exchange) { serve(i, std::move(exchange)); }, _routes[i].http_options);
    // HEAD is GET's handler and checks; the core sends the head of the answer and no body (RFC 9110 9.3.2).
    if (_routes[i].method == http::Verb::get && _routes[i].options.head)
      router.add(http::Verb::head, pattern, [this, i](std::shared_ptr<http::Exchange> exchange) { serve(i, std::move(exchange)); }, _routes[i].http_options);
    if (std::find(patterns.begin(), patterns.end(), pattern) == patterns.end()) patterns.push_back(pattern);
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
    out.set(bhttp::field::access_control_expose_headers, "ETag, WWW-Authenticate, Tir-Spread");
  }
  if (no_store(exchange.path(), _options.base)) out.set(bhttp::field::cache_control, "no-store");
  return out;
}

void Api::refuse(const std::shared_ptr<http::Exchange>& exchange, const Code& code, const std::string& message, http::Headers headers,
                 json::object evidence) const {
  http::Response response{code.status, kit_headers(*exchange), body_of(error_json(code, message, std::move(evidence)))};
  for (const auto& field : headers) response.headers.set(field.name_string(), field.value());
  response.headers.set(bhttp::field::content_type, "application/json");
  exchange->respond(std::move(response));
}

void Api::preflight(const std::shared_ptr<http::Exchange>& exchange) const {
  http::Response response{http::Status::no_content, kit_headers(*exchange), {}};
  if (response.headers.count(bhttp::field::access_control_allow_origin) > 0) {
    response.headers.set(bhttp::field::access_control_allow_headers, "Authorization, Content-Type, If-Match, If-Held");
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
    if (!holds(principal.scopes, _options.service, route.scope)) return refuse(exchange, Code::forbidden(), "the credential lacks the scope " + route.scope);
    if (const auto challenge = step_up_challenge(principal, route.options.acr_values, route.options.max_age, now)) {
      http::Headers headers;
      headers.set(bhttp::field::www_authenticate, *challenge);
      return refuse(exchange, Code::step_up_required(), step_up_message, std::move(headers));
    }
  }
  auto headers = kit_headers(*exchange);
  auto call = std::make_shared<Call>(std::move(exchange), _options.service, principal, verdict.expires_unix_ms, bounds(route.options),
                                     Paging{_options.page_ceiling, _options.page_default}, std::move(headers), _executor, route.counters);
  call->arm(_time, _wall, route.options.deadline.value_or(_options.deadline), route.options.stream);
  try {
    route.handler(call);
  } catch (const std::exception& error) {
    _logger.error("an admin handler threw for " + call->exchange()->path() + ": " + error.what());
  } catch (...) {
    _logger.error("an admin handler threw for " + call->exchange()->path());
  }
}

}  // namespace dannan::admin
