//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The admin server kit (0.16.0; TODO/2026-12-13-admin-kit-note.md): what every Tir service's admin API
/// shares, on dannan::http. The contract it serves is Tir Admin's docs/admin-api.md: credentials and
/// scopes, step-up, the error table, CORS, no-store, deadlines, body bounds and If-Match.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/admin/list_schema.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/http/server.h"
#include "dannan/json/json.h"
#include "dannan/status/log.h"

namespace dannan::admin {

/// Who a credential names, as the verifier resolved it.
struct DANNAN_API Principal {
  /// The subject: stable, opaque.
  std::string subject;
  /// A name to show; none when the verifier knows none.
  std::optional<std::string> name;
  /// The scopes in force for this service, each `<service>:<what>`.
  std::vector<std::string> scopes;
  /// The assurance the sign-on reached (OIDC acr); none when the verifier knows none.
  std::optional<std::string> acr;
  /// When the principal last authenticated, Unix milliseconds; none when unknown.
  std::optional<uint64_t> auth_time_unix_ms;
};

/// A verifier's answer for one credential.
struct DANNAN_API Verdict {
  /// What the verifier found.
  enum class Kind {
    resolved,    ///< the credential names `principal`
    unresolved,  ///< the credential names nobody: 401 unauthorized
    failed,      ///< the verifier could not answer (its issuer unreachable): 503 unavailable, never 401
  };
  /// What it found.
  Kind kind = Kind::unresolved;
  /// The principal, when resolved.
  Principal principal;
  /// When the credential stops being good, Unix milliseconds: an event stream ends then. None: never.
  std::optional<uint64_t> expires_unix_ms;
  /// Why, when not resolved: logged, never sent.
  std::string why;
};

/// The port that turns a credential into a principal. Adapters: TokenVerifier (configured tokens),
/// Lugh's OIDC adapter, a project's own login.
class DANNAN_API Verifier {
 public:
  virtual ~Verifier() = default;
  /// Resolves `credential`, the bearer token's text. `done` is posted to `executor`, never called
  /// inline. Thread-safe; waits on nothing.
  virtual void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) = 0;
};

/// An error code with its status: the contract's table, or a service's own.
struct DANNAN_API Code {
  /// The code as sent: `invalid`, or `service.code` (the service's name, a dot, its code) for a service's own.
  std::string name;
  /// Its status.
  http::Status status;

  static Code invalid();            ///< 400: the request is not understood
  static Code unauthorized();       ///< 401: no credential, or one that does not resolve
  static Code step_up_required();   ///< 401: the credential is too weak for the route
  static Code forbidden();          ///< 403: the credential lacks the route's scope
  static Code not_found();          ///< 404: no such resource or route
  static Code duplicate();          ///< 409: the name or key is taken
  static Code changed();            ///< 412: If-Match names a version no longer current
  static Code too_large();          ///< 413 `invalid`: the body is larger than the route takes
  static Code if_match_required();  ///< 428: a change came without If-Match
  static Code rate_limited();       ///< 429: too many requests (the host sets Retry-After)
  static Code busy();               ///< 503: the service cannot take the request now
  static Code unavailable();        ///< 503: something the service needs cannot be reached
  static Code timed_out();          ///< 503: the service gave up waiting; the change may still be made
  static Code internal();           ///< 500: the service failed; the change may have been made
  static Code no_majority();        ///< 409: the change needs a majority this node does not reach; not made
  static Code short_of_majority();  ///< 503: the change is kept by fewer members than it needs; it may take effect
  /// A service's own code, `service.code`.
  /// @throws std::invalid_argument when `name` is not `service.code`, or `status` is not one of the
  ///   table's.
  static Code own(std::string name, http::Status status);
};

/// The error body: `{"error":{"code","message"}}`, and `evidence` beside them when `evidence` is not empty
/// (the figures behind the code, each optional: `reachable`, `needed`, `members` with no_majority, `held`,
/// `needed`, `members` with short_of_majority). A client acts on the code, never on the evidence.
DANNAN_API json::value error_json(const Code& code, const std::string& message, json::object evidence = {});

/// A strong ETag for `bytes`: the first 16 bytes of `hash`'s digest (the root passes SHA-256), hex, in
/// quotes.
DANNAN_API std::string etag_of(const crypto::Hash& hash, std::span<const uint8_t> bytes);

/// The kit's settings (`admin.*`), each with a default no legitimate use meets.
struct DANNAN_API ApiOptions {
  /// The service's name: the realm of a 401's challenge, and the OpenAPI document's title.
  std::string service;
  /// The service's version: the OpenAPI document's `info.version`.
  std::string version;
  /// The origins CORS answers; none by default.
  std::vector<std::string> cors_origins;
  /// Where the service's admin stands on this listener (0.16.0): "/", or "/name/" (http::SitePage::base). Every route is
  /// served, and named in the OpenAPI document, under it: "/api/v1/things" is "/lir/api/v1/things" at "/lir/". The
  /// operator's configuration, never taken from a request.
  std::string base = "/";
  /// A route's deadline unless it sets its own.
  std::chrono::milliseconds deadline{30000};
  /// The most body read_json reads unless the route sets its own.
  uint64_t body_bytes = 1024 * 1024;
  /// How long an event stream's write may wait for a client that takes nothing. A stream with nothing to
  /// say is not bounded by it: nothing is pending (http::RouteOptions::idle).
  std::chrono::milliseconds stream_idle{60000};
  /// The time a request's body and its answer take on the wire, past the route's deadline: a route's whole
  /// exchange is bounded by deadline + transfer (60 s by default). The body is read off the handler's
  /// clock, so a slow client costs the transfer, not the deadline. At the default body bound, 1 MiB in
  /// 30 s: about 35 KB/s is the slowest client served. A body still coming at the bound is answered 408;
  /// an answer still going is cut. Not for streams (stream_total).
  std::chrono::milliseconds transfer{30000};
  /// The whole of an event stream, from its request; none: until its credential ends it.
  std::optional<std::chrono::milliseconds> stream_total;
  /// The most bytes a stream's queue holds, past the write in flight, unless the route sets its own; none:
  /// four of the route's largest event. A write that would pass it ends the stream: the write and the
  /// queued ones are told false, and the client reconnects.
  std::optional<uint64_t> stream_queue_bytes;
  /// The most items a list's page holds, whatever `limit` asks. It bounds a page, never a list.
  size_t page_ceiling = 1000;
  /// A list's page when the request names no `limit`; from 1 to the ceiling.
  size_t page_default = 100;
  /// The service's OpenAPI component schemas, by name, merged into the document's `components.schemas`
  /// beside the kit's `Error` and `Page`; a name the kit uses keeps the kit's. Not validated.
  json::object schemas;
};

/// A list's page sizes, from ApiOptions.
struct DANNAN_API Paging {
  size_t ceiling = 1000;  ///< ApiOptions::page_ceiling
  size_t page = 100;      ///< ApiOptions::page_default
};

/// One route's own settings.
struct DANNAN_API RouteOptions {
  /// The route's deadline; none: ApiOptions::deadline. A stream has none once it has begun.
  std::optional<std::chrono::milliseconds> deadline;
  /// The most body read_json reads; none: ApiOptions::body_bytes.
  std::optional<uint64_t> body_bytes;
  /// The route's transfer (ApiOptions::transfer); none: the kit's.
  std::optional<std::chrono::milliseconds> transfer;
  /// A stream's largest event: a write larger is refused, told false, and counted, and the stream goes on.
  /// None: the route's body bound.
  std::optional<uint64_t> event_bytes;
  /// A stream's queue bound (ApiOptions::stream_queue_bytes); none: the kit's.
  std::optional<uint64_t> stream_queue_bytes;
  /// Step-up: the acr values the route accepts, listed and never ordered; empty: any.
  std::vector<std::string> acr_values;
  /// Step-up: the most time since the principal authenticated; none: any.
  std::optional<std::chrono::seconds> max_age;
  /// An event stream (text/event-stream): no deadline once begun, the stream idle bound on its writes,
  /// ended at the credential's expiry.
  bool stream = false;
  /// One line for the OpenAPI document.
  std::string summary;
  /// A list route: its fields and default order, which the OpenAPI document names as the route's `sort`,
  /// `filter[...]` and `q`. add_list sets it; a route that wraps its page sets it itself.
  std::optional<ListSchema> list;
  /// A GET route answers HEAD too, by the same handler and checks: the head of its answer, no body. The
  /// kit's own GET routes set it; a service's answer HEAD only when they set it.
  bool head = false;
  /// The route stays at the listener's root whatever ApiOptions::base says: `/health`, `/ready` and `/metrics`, which a probe
  /// asks for with no knowledge of the base (0.16.0). The kit sets it for its own two.
  bool at_root = false;
  /// Its captured names are read with the "~" escape (http::RouteOptions::dot_names, 0.16.0).
  bool dot_names = false;
  /// OpenAPI, as given and not validated: Parameter objects after the kit's own (path captures, a list's).
  json::array parameters;
  /// OpenAPI: the route's Request Body object; none: the document names none.
  std::optional<json::object> request_body;
  /// OpenAPI: Response objects by status ("200", "404", "default"), each with its headers as given; each
  /// replaces the kit's for its status, and the kit's others stay.
  json::object responses;
  /// OpenAPI: a list route's item schema, its page's `items` described as an array of it. Not for a route
  /// without `list`.
  std::optional<json::object> item_schema;
};

class Api;

/// What a route's bounds ended, counted as it happens (Api::counts).
struct DANNAN_API RouteCounters {
  std::atomic<uint64_t> stream_overflows{0};  ///< streams ended as their queue passed its bound
  std::atomic<uint64_t> events_refused{0};    ///< stream writes larger than the route's largest event
  std::atomic<uint64_t> bodies_timed_out{0};  ///< bodies still coming at the route's whole bound: 408
  std::atomic<uint64_t> answers_cut{0};       ///< exchanges closed at the route's whole bound otherwise
};

/// A Call's bounds, from its route's settings and the kit's.
struct DANNAN_API CallBounds {
  uint64_t body_bytes = 1024 * 1024;          ///< read_json's most
  uint64_t event_bytes = 1024 * 1024;         ///< a stream write's most
  uint64_t queue_bytes = 4 * 1024 * 1024;     ///< a stream's queue's most
  std::chrono::milliseconds transfer{30000};  ///< the body's time past the deadline
};

/// How far a merged write has gone: the members that hold it, and those it was to reach.
struct DANNAN_API Spread {
  uint64_t held = 0;    ///< members that hold the write, this node counted
  uint64_t sought = 0;  ///< members it was to be held by
};

/// One admin request, past CORS, the credential, the scope and step-up. Its members may be called from
/// any thread. The answer is given once; the kit's headers (CORS, Vary, no-store) are added to it.
class DANNAN_API Call : public std::enable_shared_from_this<Call> {
 public:
  /// Made by the Api; `service` is the Api's, for the scope rule and the realm.
  Call(std::shared_ptr<http::Exchange> exchange, std::string service, Principal principal, std::optional<uint64_t> expires_unix_ms, CallBounds bounds,
       Paging paging, http::Headers kit_headers, boost::asio::any_io_executor executor, std::shared_ptr<RouteCounters> counters);
  /// Cancels its waits.
  ~Call();
  /// Not copyable.
  Call(const Call&) = delete;
  /// Not copyable.
  Call& operator=(const Call&) = delete;

  /// The exchange: its head, path, captures, query, and read_body for a route that streams its input.
  const std::shared_ptr<http::Exchange>& exchange() const noexcept { return _exchange; }
  /// Who called.
  const Principal& principal() const noexcept { return _principal; }
  /// The list page sizes (admin::page reads them).
  const Paging& paging() const noexcept { return _paging; }
  /// The executor the kit posts to; a handler's own completions may go there.
  const boost::asio::any_io_executor& executor() const noexcept { return _executor; }

  /// Answers with JSON, `headers` (an ETag, say) added to the kit's. False when already answered.
  bool respond(http::Status status, const json::value& body, http::Headers headers = {});
  /// Answers with no body (204, say). False when already answered.
  bool respond_empty(http::Status status, http::Headers headers = {});
  /// Answers a merged write that was made, saying so when fewer members hold it than it sought: the answer then
  /// carries `Tir-Spread: held=<n>, sought=<m>` and a `spread` field `{"held","sought"}` in its body, and a
  /// 204 is sent as 200, since a 204 has no body to say it in. Held by all it sought, it is respond() with
  /// `body`, or respond_empty() for a 204. False when already answered.
  bool respond_spread(http::Status status, json::object body, const Spread& spread, http::Headers headers = {});
  /// Answers an error in the contract's shape, `evidence` beside the code when not empty (error_json). False
  /// when already answered.
  bool refuse(const Code& code, const std::string& message, http::Headers headers = {}, json::object evidence = {});
  /// Whether an answer has been given or begun.
  bool answered() const noexcept { return _answered.load(); }

  /// Begins a streamed answer (an event stream), the kit's headers added. False when already answered;
  /// `ready` is then not called.
  bool begin(http::Status status, http::Headers headers, std::function<void(bool ok)> ready);
  /// The next piece of a streamed answer, queued behind any before it; `ready` is told whether it went,
  /// false once the stream has ended. A piece larger than the route's largest event is told false and
  /// the stream goes on; one that would pass the queue's bound ends the stream, it and the queued pieces
  /// told false.
  void write(std::string piece, std::function<void(bool ok)> ready);
  /// Ends a streamed answer once what is queued has gone; the kit ends it at the credential's expiry.
  /// Once only.
  void end();

  /// A field read_json takes.
  struct Field {
    std::string name;       ///< the field's name
    json::kind kind;        ///< its kind; json::kind::null for any
    bool required = false;  ///< refused when absent
  };
  /// Reads the body as a JSON object, at most the route's body bound, off the deadline's clock (the
  /// deadline stops while the body comes, within the route's transfer), and checks it against `fields`
  /// (each name and its kind; a field marked required must be present). `done` is posted with the
  /// object, or nothing when the request was refused, already answered: 413 `invalid` past the bound,
  /// 400 `invalid` for a Content-Type other than application/json, a body that does not parse or is
  /// not an object, an unknown field, a field of the wrong kind or a required one missing.
  void read_json(std::vector<Field> fields, std::function<void(std::optional<json::object>)> done);

  /// For a change: true when If-Match names `current`; otherwise answers 428 `if_match_required` (no
  /// If-Match) or 412 `changed` (another, or `*` naming nothing when current is empty) and returns
  /// false. Nothing is to be changed when it returns false.
  bool if_match(const std::string& current);
  /// For a change of a merged object, which a cut-off node accepts: true when the request carries no
  /// If-Held, or one that names `held`, the version this node holds (empty: it holds none); otherwise
  /// answers 412 `<service>.not_held` and returns false, and nothing is to be changed. The guard is one tag,
  /// compared whole: it promises "this node held what you saw", never "nobody else changed it". A request whose
  /// If-Match names a tag asks for a promise merged data cannot give: 400 `invalid`, naming If-Held.
  bool if_held(const std::string& held);

  /// Whether the caller holds `scope` by the route rule: by that scope, or, for a scope of this service, by
  /// `<service>:admin`. An open route's call holds none. From any thread; waits on nothing.
  bool has_scope(const std::string& scope) const;
  /// For a check that depends on the request (a field of a change, the account it names): true when the
  /// caller holds `scope`; otherwise answers 403 `forbidden`, as a route without it would, and returns false.
  bool demand_scope(const std::string& scope);
  /// True when the caller's sign-on meets `acr_values` (listed, never ordered; empty: any) and `max_age`
  /// (none: any), as a route's step-up settings are met; otherwise answers 401 `step_up_required` with the
  /// challenge such a route sends, and returns false.
  bool demand_step_up(const std::vector<std::string>& acr_values, std::optional<std::chrono::seconds> max_age);

  /// @cond internal
  // Starts the deadline (answered 503 timed_out) and, for a stream, the end at the credential's expiry.
  void arm(const contract::TimeSource& time, const contract::WallClock& wall, std::chrono::milliseconds deadline, bool stream);
  /// @endcond

 private:
  // Takes the one answer: false when given already; cancels the deadline.
  bool claim();
  // Stops the deadline while read_json reads the body, and runs what was left of it once the body is in.
  void pause_deadline();
  void resume_deadline();
  http::Headers merged(http::Headers headers) const;
  void read_more(std::shared_ptr<std::string> body, std::vector<Field> fields, std::function<void(std::optional<json::object>)> done);
  void finish_json(const std::string& body, const std::vector<Field>& fields, std::function<void(std::optional<json::object>)> done);
  // One piece of a streamed answer, or its end.
  struct Piece {
    std::string text;
    std::function<void(bool ok)> ready;
    bool end = false;
  };
  // Queues a piece and writes it when nothing is being written.
  void queue(Piece piece);
  // Writes the next queued piece, if any and none is being written.
  void pump();

  const std::shared_ptr<http::Exchange> _exchange;
  const std::string _service;
  const Principal _principal;
  const std::optional<uint64_t> _expires_unix_ms;
  const CallBounds _bounds;
  const Paging _paging;
  const http::Headers _kit_headers;
  const boost::asio::any_io_executor _executor;
  const std::shared_ptr<RouteCounters> _counters;
  std::atomic<bool> _answered{false};
  std::atomic<bool> _begun{false};
  std::atomic<bool> _ended{false};
  mutable contract::Mutex _mutex;
  std::shared_ptr<contract::TimeWait> _deadline DANNAN_GUARDED_BY(_mutex);
  // Set by arm(): the clock, when the deadline passes, and the last point it may be moved to while the
  // body is read (arm + deadline + transfer).
  const contract::TimeSource* _time DANNAN_GUARDED_BY(_mutex) = nullptr;
  const contract::WallClock* _wall DANNAN_GUARDED_BY(_mutex) = nullptr;
  contract::TimePoint _deadline_at DANNAN_GUARDED_BY(_mutex){};
  contract::TimePoint _latest DANNAN_GUARDED_BY(_mutex){};
  // While read_json reads the body: the deadline is stopped, and when.
  bool _paused DANNAN_GUARDED_BY(_mutex) = false;
  contract::TimePoint _paused_at DANNAN_GUARDED_BY(_mutex){};
  std::shared_ptr<contract::TimeWait> _expiry DANNAN_GUARDED_BY(_mutex);
  // A streamed answer's pieces, one written at a time: the core takes no write while one is in flight.
  std::deque<Piece> _queue DANNAN_GUARDED_BY(_mutex);
  bool _writing DANNAN_GUARDED_BY(_mutex) = false;
  // The queued pieces' bytes, past the one in flight.
  uint64_t _queued_bytes DANNAN_GUARDED_BY(_mutex) = 0;
};

/// A route's handler: given each call that passed the checks.
using Handler = std::function<void(std::shared_ptr<Call>)>;

/// The admin API: routes, each with its scope, behind one Verifier, on one http::Router. It adds its own
/// `GET /api/v1/openapi.json` at `<service>:read`, which answers openapi(). Every answer,
/// the kit's own included, carries `Vary: Origin`, and the CORS fields for an allowed origin; every
/// answer to a path under the base's `api/v1/`, `/health` or `/ready` carries `Cache-Control: no-store`.
///
/// For each request, before its handler: a preflight (OPTIONS) is answered without a credential; no
/// credential or one that does not resolve is 401 `unauthorized` with `WWW-Authenticate: Bearer
/// realm="<service>"`; a failed verifier is 503 `unavailable`; a credential without the route's scope is
/// 403 `forbidden`, where holding `<service>:admin` is holding every other scope of this service and no
/// other scope includes another; one whose acr is not listed, or whose auth_time is past max_age or absent where max_age
/// is set, is 401 `step_up_required` with RFC 9470's challenge. A path no route matches is 404 `not_found`.
/// The deadline then runs: past it, unanswered, 503 `timed_out`.
///
/// @code
/// admin::Api api({.service = "lir", .cors_origins = {"https://console.example"}}, verifier, time, wall, executor, logger);
/// api.add(http::Verb::get, "/api/v1/things", "lir:read", [](std::shared_ptr<admin::Call> call) {
///   call->respond(http::Status::ok, json::object{{"items", json::array{}}, {"next", nullptr}});
/// });
/// http::Router router;
/// api.install(router);
/// http::ServerOptions options;
/// options.error_body = api.error_body();
/// @endcode
class DANNAN_API Api {
 public:
  /// `verifier`, `time` and `wall` outlive the Api and every call it makes.
  /// @throws std::invalid_argument when page_default is 0 or above page_ceiling, or for a base that is not one.
  Api(ApiOptions options, Verifier& verifier, const contract::TimeSource& time, const contract::WallClock& wall, boost::asio::any_io_executor executor,
      status::ScopedLogger logger);

  /// A route, needing `scope` (the full name, `<service>:read`): a credential holds it by that scope, or, for a
  /// scope of this service, by `<service>:admin`.
  /// @throws std::invalid_argument for an empty scope, or as http::Router::add for the pattern.
  void add(http::Verb method, std::string pattern, std::string scope, Handler handler, RouteOptions options = {});
  /// A route needing no credential (the manifest, the module, health): CORS, Vary, no-store and the
  /// deadline as any other; its call's principal is empty. Step-up settings in `options` are ignored.
  void open(http::Verb method, std::string pattern, Handler handler, RouteOptions options = {});

  /// Puts every route on `router`, each pattern's preflight, and the fallback. Once, after the last add.
  void install(http::Router& router) const;
  /// The core's own answers (400, 404, 405, 408, 413, 431, 500, 503) in the contract's error shape, for
  /// http::ServerOptions::error_body.
  std::function<http::Response(http::Status, const std::string&)> error_body() const;

  /// What was added, for the OpenAPI document.
  struct Added {
    http::Verb method;     ///< the method
    std::string pattern;   ///< the pattern
    std::string scope;     ///< the scope; empty for an open route
    RouteOptions options;  ///< its settings
  };
  /// One route's counts.
  struct Counts {
    http::Verb method;              ///< the method
    std::string pattern;            ///< the pattern
    uint64_t stream_overflows = 0;  ///< RouteCounters::stream_overflows
    uint64_t events_refused = 0;    ///< RouteCounters::events_refused
    uint64_t bodies_timed_out = 0;  ///< RouteCounters::bodies_timed_out
    uint64_t answers_cut = 0;       ///< RouteCounters::answers_cut
  };
  /// Every route's counts, in the order added, as they are now. From any thread; waits on nothing.
  std::vector<Counts> counts() const;
  /// Every route added, in order, the OpenAPI document's own first.
  const std::vector<Added>& added() const noexcept { return _added; }
  /// The OpenAPI 3.1 document of every route added: each path and method, its summary, its scope as the
  /// bearer scheme's, its path captures, a list's paging, sort, filters and q, and the kit's settings for
  /// it as `x-tir-` fields (deadline, body bound, step-up, stream). Made from added(), so it cannot drift
  /// from the routes. Waits on nothing.
  json::object openapi() const;
  /// The service's name, as ApiOptions gave it: a route's scopes are `<service>:<what>`.
  const std::string& service() const noexcept { return _options.service; }
  /// ApiOptions::base.
  const std::string& base() const noexcept { return _options.base; }

  /// The headers the kit adds to an answer to `exchange`: Vary, and the CORS fields for an allowed origin,
  /// and no-store on the paths that take it.
  http::Headers kit_headers(const http::Exchange& exchange) const;
  /// Answers `exchange` with an error in the contract's shape, the kit's headers added, `evidence` beside the
  /// code when not empty.
  void refuse(const std::shared_ptr<http::Exchange>& exchange, const Code& code, const std::string& message, http::Headers headers = {},
              json::object evidence = {}) const;

 private:
  struct Route {
    http::Verb method;
    std::string pattern;
    std::string scope;
    Handler handler;
    bool open = false;
    RouteOptions options;
    http::RouteOptions http_options;
    std::shared_ptr<RouteCounters> counters;
  };
  // Where a route added as `pattern` is served.
  std::string placed(const std::string& pattern, const RouteOptions& options) const;
  // The core's bounds for a route of these settings, its whole bound counted in `counters`.
  http::RouteOptions core_options(const RouteOptions& options, std::shared_ptr<RouteCounters> counters) const;
  // A Call's bounds for a route of these settings.
  CallBounds bounds(const RouteOptions& options) const;
  // Every method a route uses, in the order first added: the preflight's Allow-Methods.
  std::string methods() const;
  void serve(size_t route, std::shared_ptr<http::Exchange> exchange) const;
  void checked(size_t route, std::shared_ptr<http::Exchange> exchange, Verdict verdict) const;
  void preflight(const std::shared_ptr<http::Exchange>& exchange) const;

  const ApiOptions _options;
  Verifier& _verifier;
  const contract::TimeSource& _time;
  const contract::WallClock& _wall;
  const boost::asio::any_io_executor _executor;
  const status::ScopedLogger _logger;
  std::vector<Route> _routes;
  std::vector<Added> _added;
};

}  // namespace dannan::admin
