# The admin kit (0.16.0)

Every Tir service answers an admin API that Tir Admin's console, and any program, can call. The
contract is Tir Admin's `docs/admin-api.md`: credentials and scopes, step-up, one error shape,
CORS, no-store, deadlines, body bounds, If-Match, lists and event streams. The kit,
dannan::admin, serves that contract on dannan::http, so a service writes only its routes.

## Shape

A service makes one dannan::admin::Api with its name and settings, a Verifier, the clocks and an
executor, and adds its routes, each with the scope it needs (`<service>:read`, `<service>:write`).
`install(router)` puts them on an http::Router, with every pattern's preflight and the fallback.
Before a handler runs, the kit:

- answers a preflight (OPTIONS) with no credential, for the configured origins only, and never
  sends Allow-Credentials;
- resolves the bearer credential through the Verifier: none, or one that names nobody, is 401
  `unauthorized` with `WWW-Authenticate: Bearer realm="<service>"`; a verifier that could not
  answer is 503 `unavailable`, never 401;
- checks the route's scope (403 `forbidden`) and its step-up (401 `step_up_required`, RFC 9470).
  `<service>:admin` includes every other scope of that service, the kit's own routes included; no
  other scope includes another (`<service>:write` does not include `<service>:read`), and `whoami`
  answers the scopes as granted;
- runs the route's deadline: unanswered past it, 503 `timed_out`.

Every answer, errors and streams included, carries `Vary: Origin` and the CORS fields for an
allowed origin; every answer under `/api/v1/`, `/health` and `/ready` carries
`Cache-Control: no-store`. The core's own errors (400, 404, 405, 408, 413, 431, 500, 503) take the
same shape through Api::error_body().

A handler gets a dannan::admin::Call: the exchange, the principal, `read_json` for a bounded body
with its fields checked, `if_match` against the current ETag (dannan::admin::etag_of), and
`respond`, `refuse` with a Code from the table or the service's own (`Code::own`), or `begin`,
`write` and `end` for an event stream.

## Lists

A list route answers pages (dannan::admin::ListSpec, ListSource, `page()`): `limit` cut to
`admin.page_ceiling`, an opaque cursor, `sort` on a declared field, `filter[f]` and its ranges, and
`q` over the text fields, case ignored by Unicode simple case folding (`encoding::fold_case`: É
matches é and Σ matches ς, but ß does not match ss). `add_list` adds one in a line and carries its
schema into the OpenAPI document. The ceiling bounds a page, never a list: a client pages to the
end.

## The fixed routes

dannan::admin::Common serves what every service answers: `/health`, `/ready` (503 with the
names of the checks not ready), the manifest at `/.well-known/tir-admin.json`, the console module,
and under `<service>:read` whoami, cluster and node. dannan::admin::DannanRoutes adds a node's own
view: members, peers, partition, clock and bounds. The Api adds `GET /api/v1/openapi.json` itself, an
OpenAPI 3.1 document made from the routes as added, so it cannot drift from them.

## Event streams

A route added with `stream` answers `text/event-stream`. Once begun it has no deadline: it lasts
until the service ends it, the client goes, the credential expires (the Verdict's `expires`), or
`admin.stream_total` passes when it is set (none by default), and the client then reconnects. A
write that the client does not take is bounded by `admin.stream_idle`; a stream with nothing to say
is not, and sends nothing to keep itself open. The idle bound runs from the write's last progress,
so it bounds a client that takes nothing, not one that takes slowly.

Each stream route declares its largest event, `event_bytes`, by default its body bound (1 MiB). A
write larger than that is the service's own fault: it is told false at once, counted as
`events_refused`, and the stream goes on. Pieces written while one is going wait in the Call up to
`stream_queue_bytes`, by default four times the route's event bound, set for the kit or a route. The
write that would pass it ends the stream behind the piece in flight: it and the pieces queued are
told false at once, the end is sent, `stream_overflows` counts it, and the client reconnects. What a
slow client holds of a service is so bounded, whatever the service writes.

## Bounds

Every other route has two bounds. The deadline (`admin.deadline`, 30 s, or the route's) bounds the
handler: unanswered past it, 503 `timed_out`. It does not run while `read_json` reads the body: a
client sending slowly is the client's time, not the handler's. Once the body is in, the deadline
runs what was left of it, but never past the deadline and the transfer from the call's start.

The transfer (`admin.transfer`, 30 s, or the route's `transfer`) bounds the client's side. The whole
exchange, its body read, its handler and its answer written, ends at the deadline, the transfer and
one second of margin. A body still coming then is answered 408 and counted as `bodies_timed_out`; an
answer still being written is cut, the connection closed, and counted as `answers_cut`. The floor is
the route's body bound in its transfer: 1 MiB in 30 s, about 35 KB/s, by default; a route that takes
larger bodies, or serves slow clients, raises its transfer.

The OpenAPI document carries each route's bounds: `x-tir-deadline-ms` and `x-tir-body-bytes` on
every route, `x-tir-transfer-ms` on all but streams, and on a stream `x-tir-event-bytes`,
`x-tir-queue-bytes` and, when set, `x-tir-total-ms`. `GET /api/v1/dannan/bounds`, under
`dannan:read`, gives each route's four counts since the node started (Api::counts()); the counts are
the record, and the kit logs none of them.

## Credentials

The Verifier is a port: one credential in, a Verdict out (resolved with its principal, unresolved,
or failed). Lugh's OIDC verifier lives in Lugh's package; a service with its own login brings its
own. Dannan's own, dannan::admin::TokenVerifier, takes bearer tokens configured on the node, for
programs only: a token is never typed into a page.

`dannan-admin token <subject> --scope dannan:read` makes one. It prints the token, once, and the
`admin.tokens` entry that holds its SHA3-256:

    - {subject: ci, sha3_256: 5f1e..., scopes: [dannan:read]}

A token is 32 random bytes, so a plain SHA3-256 is enough (the verifier refuses any other hash): it is a key, not a password, and nothing
guessable needs a slow hash. A request's token is hashed and compared with every configured
digest, each in constant time. The tokens come through a dannan::admin::TokenStore, the root's
adapter over the node's configuration; `reload()` reads them again on the configuration reload,
and a list that cannot be read or is refused leaves the tokens in force. A token carries no
sign-on, so a route that asks for step-up refuses it. A node with no tokens and no other verifier
answers 401 to every route but the open ones.
