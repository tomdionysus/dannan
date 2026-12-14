# The admin server kit: design note (0.16.0, step 4; revised 2026-12-14)

For the coordinating session, copied to Tir Admin. The contract it serves is tir-admin's `docs/admin-api.md` (read at
50b0ee0; the max_age line at Tir Admin's develop c9324fa) and the coordinating session's admin-plugins plan, "Server
side", items 1 to 9. Where this note and the contract differ, the contract wins and the note changes.

Agreed by the coordinating session (2026-12-14) with its four recommendations (now under "Settled"). Tir Admin then
asked six refinements, accepted and folded in below: step-up carries max_age; acr values are listed, never ordered;
lists from a store are in version one; the manifest and module get CORS and their own caching; an event stream ends
with its credential; and three small items (busy and rate-limited answers, a default page size, read_json's status).

## Shape

One new subsystem, `dannan::admin`, on top of `dannan::http` (Router, Exchange, StaticSite) and the
two-certificate listener (landed, aa420c14). It does not touch the node's own wire. Wiring follows the IoC rule:
each piece takes its collaborators through its constructor, and the host's root builds and wires them. The kit
holds no defaults or globals, and nothing in it names a clock, socket or file.

- **`admin::Verifier`** (port): `verify(credential, executor, done(Verdict))`, asynchronous, posting to the
  executor. `Verdict` is one of: `Principal{subject, name (optional), scopes, acr (optional), auth_time
  (optional)}` with the time the credential expires (`expires`, optional), `unresolved{why}` or `failed{why}`. `failed` means the verifier itself could not answer (Lugh unreachable)
  and becomes 503 `unavailable`, never 401. Adapters: `admin::TokenVerifier` (below) in Dannan; Lugh's
  OIDC adapter in Lugh's own package; a project's own login (Manannan's password, AthenaSIP's sessions) as
  further adapters.
- **`admin::TokenVerifier`** (Dannan's minimal adapter, for programs only and never typed into a page): tokens
  are configured on the node as `admin.tokens: [{subject, name, sha3_256, scopes}]`. A token is 32 random bytes
  (base64url), so a plain SHA3-256 (the 0.16.0 design, Q2) is enough: it is a key, not a password, and nothing guessable needs a slow
  hash. Lookup compares in constant time. The token list is re-read on the node's config reload. A tool,
  `dannan-admin token`, prints a new token once together with the config line holding its hash. No RSA
  anywhere.
- **`admin::Api`** wraps one `http::Router`: `api.add(verb, pattern, Scope, handler, AdminRouteOptions)`. For
  every route, before the handler runs, it does the following:
  - CORS from `admin.cors.origins`, none by default. It answers the preflight without a credential, puts
    `Vary: Origin` on every answer (errors and event streams included), and exposes `ETag, WWW-Authenticate`.
    It never sends Allow-Credentials.
  - Auth: a missing or unresolved credential gets 401 `unauthorized` with `WWW-Authenticate: Bearer
    realm="<service>"`. A missing scope gets 403 `forbidden`.
  - Step-up: a route may set `acr_values`, the acr values it accepts, and `max_age`, the most seconds since the
    principal authenticated. The kit puts no order on acr values: the principal's `acr` must be one of the route's,
    and a verifier with its own levels (Lugh's adapter) maps them. A principal whose acr is not listed, or whose
    `auth_time` is older than max_age (or absent where max_age is set), gets 401 `step_up_required` with RFC 9470's
    challenge: `WWW-Authenticate: Bearer error="insufficient_user_authentication"`, carrying `acr_values="..."`,
    `max_age="<s>"`, or both, as the route sets them.
  - `Cache-Control: no-store` on every answer under `/api/v1/`, `/health` and `/ready`.
  - The deadline (`admin.deadline_ms`, overridable per route) is the kit's own wait per call (not the exchange's
    `total`, which aborts the connection unanswered; revised 2026-12-14). When it passes, the answer is 503
    `timed_out` if nothing has been answered yet.
  - The fallback is 404 `not_found`, and the server's own answers go through `error_body`, all in the shared
    error shape.
- **Errors:** `admin::Code` is the contract's table, from `invalid` to `timed_out`, plus
  `Code::own("<service>.<code>", Status)`, which is refused unless the status is in the table.
  `admin::refuse(exchange, Code, message)` writes `{"error":{"code","message"}}`.
- **Bodies:** `admin::read_json(exchange, Fields, done)` reads up to the route's body bound
  (`admin.body_bytes`, per route) and refuses with 400 `invalid` on a Content-Type other than application/json, on
  a body that does not parse, on an unknown field, or on a field of the wrong type (400 and not 415: a code uses
  only the contract's statuses, and 415 is not among them). A body past the bound is 413 `invalid`. A route with no natural size,
  such as an import, streams through `Exchange::read_body` with no whole-body bound.
- **Changes:** `admin::etag_of(bytes)` gives a strong ETag: the first 16 bytes of the SHA-256, in quotes.
  `admin::if_match(exchange, current)` passes, or answers 428 `if_match_required` or 412 `changed`, before
  anything is changed.
- **Lists:** `admin::ListSpec<T>` names each sortable and filterable field with its kind (string, number,
  boolean, time, or an enumeration with its listed order), the id, the default order and the text fields
  that `q` searches. `admin::page(spec, source, query)` cuts one page from an `admin::ListSource<T>`: a source reads
  in the order asked, from after a key, with the filter pushed down to it, so a store's list is never loaded whole.
  `admin::VectorSource<T>` is one source, sorting and filtering a vector the host holds; a host whose list lives in a
  store gives its own. The rules, the same whatever the source:
  - `sort=` with `-` for descending, with the id as the last tie-break;
  - `null` after every value in either direction, and never passing a filter;
  - `filter[f]=` with `,` for any of several values, `filter[f][gt|gte|lt|lte]=` for ranges on number and time
    fields, and `q=`, which ignores case;
  - an unknown field or a malformed value is 400 `invalid`;
  - `limit` is cut to the ceiling `admin.page_ceiling` (1000); with no limit given the page is
    `admin.page_default` (100), which the startup check refuses above the ceiling; a limit that is not a whole
    number from 1 is 400 `invalid`.

  The cursor is opaque: base64url of JSON holding the last item's sort key and id and the sort, filters and q
  in canonical form (compared exactly; Decisions 2026-12-14).
  Sent back with different ones, it is 400 `invalid`. Because a page resumes after a key rather than at an
  offset, an item added or removed between pages neither repeats nor drops one.
- **The fixed routes**, which a host gets by constructing `admin::Common` and `admin::DannanRoutes` in its root:
  - `/health` and `/ready`: readiness comes from the host's checks, `std::function<Readiness()>`.
  - `/.well-known/tir-admin.json`: the host's manifest, as JSON.
  - The plugin's module, through StaticSite.
  - The manifest and the module get the same CORS origins as the Api routes, though StaticSite serves them, and are
    not forced to no-store: the content-hashed module is `Cache-Control: max-age=31536000, immutable`, the manifest
    `no-cache`.
  - `whoami`, `cluster` (with the host's cluster id and version), and `node` (with uptime and the host's
    checks).
  - `/api/v1/dannan/members`, `peers`, `partition` and `clock`: the contract's fields, read from
    `Context::nodes()`, the paths and the clock, every one already public. `/agreement` is reserved and
    answers 404 until it is described.
- **Event streams:** a stream route gets the same CORS and auth. It ends when its credential does: the kit closes
  the stream at the Verdict's `expires`, and the client reconnects with a fresh token. Past that it has no deadline
  but idle: `admin.stream_idle_ms` (60000), how long a write may wait for a client that takes nothing.
- **Busy and rate-limited:** 503 `busy` and 429 `rate_limited` are a host's own; the kit sends neither in version
  one, so it has no setting for them.
- **OpenAPI:** `Api` records each route's method, path, scope, summary and ListSpec. `GET
  /api/v1/openapi.json` (`<service>:read`) is generated from that record, so it cannot drift from the routes.

## Settings (`admin.*`, every one with a default no legitimate use meets)

| Setting | Default |
|---|---|
| `cors.origins` | none |
| `page_ceiling` | 1000 |
| `page_default` | 100, at or below the ceiling |
| `stream_idle_ms` | 60000 |
| `deadline_ms` | 30000, per route |
| `body_bytes` | 1 MiB, per route; an import streams |
| `tokens` | none: a node with no tokens and no other verifier answers 401 to every route but `/health`, `/ready`, the manifest and the module |

## Tests, each written first and seen to fail

- Every row of the error table, both 401 kinds with their headers, and 403.
- CORS on errors, the preflight with no token, and no Allow-Credentials; the manifest and module carry the
  origins, the module `max-age=31536000, immutable`, the manifest `no-cache`, and no-store only under `/api/v1/`,
  `/health` and `/ready`.
- Step-up: an acr not listed, an auth_time past max_age, and an absent auth_time where max_age is set, each 401
  with the challenge carrying acr_values, max_age or both as the route sets them; a listed acr passes whatever its
  name.
- 428 and 412, with nothing changed either way.
- Lists:
  - each sort and filter form, `null` sorting last in both directions;
  - a cursor sent with another sort, which is 400;
  - items inserted between pages, none repeated or dropped;
  - the ceiling, the default page size, and bad limits; the default above the ceiling refused at startup;
  - `q` ignoring case, and range filters on a time field;
  - a store-like source given only key-ordered reads with the filter, never asked for the whole list.
- An unknown body field, a body that does not parse and a Content-Type other than application/json, each 400
  `invalid`, and the 413.
- An event stream closed at its credential's expiry, and at the idle bound, on SteppedTime.
- The deadline's 503 `timed_out`, on SteppedTime.
- The Dannan routes on a Pair, matching the contract's JSON, and the OpenAPI document holding every route.
- The token adapter: constant-time compare, reload, and a malformed hash refused at startup.

## Settled (2026-12-14)

1. **The token hash:** SHA3-256 over 32 random bytes, as the 0.16.0 design's Q2 approved. This note first said SHA-256
   without naming Q2; that was drift, mended 2026-12-14 (ACTIVE.md, Decisions). A high-entropy token needs no slow hash.
2. **Step-up:** per route in the kit, with acr_values and max_age as above.
3. **Event streams:** the same CORS and auth, ended with the credential, and no deadline beyond idle.
4. **The tool's name:** `dannan-admin`.
