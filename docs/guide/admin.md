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
- checks the route's scope (403 `forbidden`) and its step-up (401 `step_up_required`, RFC 9470);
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
view: members, peers, partition and clock. The Api adds `GET /api/v1/openapi.json` itself, an
OpenAPI 3.1 document made from the routes as added, so it cannot drift from them.

## Event streams

A route added with `stream` answers `text/event-stream`. Once begun it has no deadline: it lasts
until the service ends it, the client goes, or the credential expires (the Verdict's `expires`),
and the client then reconnects. A write that the client does not take is bounded by
`admin.stream_idle`; a stream with nothing to say is not, and sends nothing to keep itself open.

The idle bound runs from the write's last progress, so it bounds a client that takes nothing, not
one that takes slowly: a client that takes a byte within each bound keeps its stream open. Nothing
else bounds a stream's length or rate but its credential's expiry. Pieces written while one is
going wait in the Call, without limit: a writer that must bound what a slow client holds of it
waits for each write's `ready` before the next, and ends the stream when they fall too far behind.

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
