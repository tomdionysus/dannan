# The admin server kit: design note (0.16.0, step 4)

For the coordinating session, copied to Tir Admin. Nothing is built until it is agreed. The contract it serves
is tir-admin's `docs/admin-api.md` (read at 1b6bab9) and the coordinating session's admin-plugins plan, "Server
side", items 1 to 9. Where this note and the contract differ, the contract wins and the note changes.

## Shape

One new subsystem, `dannan::admin`, on top of `dannan::http` (Router, Exchange, StaticSite) and the
two-certificate listener (landed, aa420c14). It does not touch the node's own wire. Wiring follows the IoC rule:
each piece takes its collaborators through its constructor, and the host's root builds and wires them. The kit
holds no defaults or globals, and nothing in it names a clock, socket or file.

- **`admin::Verifier`** (port): `verify(credential, executor, done(Verdict))`, asynchronous, posting to the
  executor. `Verdict` is one of: `Principal{subject, name (optional), scopes, assurance (optional)}`,
  `unresolved{why}` or `failed{why}`. `failed` means the verifier itself could not answer (Lugh unreachable)
  and becomes 503 `unavailable`, never 401. Adapters: `admin::TokenVerifier` (below) in Dannan; Lugh's
  OIDC adapter in Lugh's own package; a project's own login (Manannan's password, AthenaSIP's sessions) as
  further adapters.
- **`admin::TokenVerifier`** (Dannan's minimal adapter, for programs only and never typed into a page): tokens
  are configured on the node as `admin.tokens: [{subject, name, sha256, scopes}]`. A token is 32 random bytes
  (base64url), so a plain SHA-256 is enough: it is a key, not a password, and nothing guessable needs a slow
  hash. Lookup compares in constant time. The token list is re-read on the node's config reload. A tool,
  `dannan-admin token`, prints a new token once together with the config line holding its hash. No RSA
  anywhere.
- **`admin::Api`** wraps one `http::Router`: `api.add(verb, pattern, Scope, handler, AdminRouteOptions)`. For
  every route, before the handler runs, it does the following:
  - CORS from `admin.cors.origins`, none by default. It answers the preflight without a credential, puts
    `Vary: Origin` on every answer (errors and event streams included), and exposes `ETag, WWW-Authenticate`.
    It never sends Allow-Credentials.
  - Auth: a missing or unresolved credential gets 401 `unauthorized` with `WWW-Authenticate: Bearer
    realm="<service>"`. A missing scope gets 403 `forbidden`. If a route sets `assurance` and the principal's
    is lower, the answer is 401 `step_up_required` with RFC 9470's challenge.
  - `Cache-Control: no-store` on every answer.
  - The deadline (`admin.deadline_ms`, overridable per route) is set as the exchange's `total`. When it
    passes, the answer is 503 `timed_out` if nothing has been answered yet.
  - The fallback is 404 `not_found`, and the server's own answers go through `error_body`, all in the shared
    error shape.
- **Errors:** `admin::Code` is the contract's table, from `invalid` to `timed_out`, plus
  `Code::own("<service>.<code>", Status)`, which is refused unless the status is in the table.
  `admin::refuse(exchange, Code, message)` writes `{"error":{"code","message"}}`.
- **Bodies:** `admin::read_json(exchange, Fields, done)` reads up to the route's body bound
  (`admin.body_bytes`, per route) and refuses with 400 `invalid` on a body that is not JSON, on an unknown
  field, or on a field of the wrong type. A body past the bound is 413 `invalid`. A route with no natural size,
  such as an import, streams through `Exchange::read_body` with no whole-body bound.
- **Changes:** `admin::etag_of(bytes)` gives a strong ETag: the first 16 bytes of the SHA-256, in quotes.
  `admin::if_match(exchange, current)` passes, or answers 428 `if_match_required` or 412 `changed`, before
  anything is changed.
- **Lists:** `admin::ListSpec<T>` names each sortable and filterable field with its kind (string, number,
  boolean, time, or an enumeration with its listed order), the id, the default order and the text fields
  that `q` searches. `admin::page(spec, items, query)` sorts and filters the whole list, then cuts one page:
  - `sort=` with `-` for descending, with the id as the last tie-break;
  - `null` after every value in either direction, and never passing a filter;
  - `filter[f]=` with `,` for any of several values, `filter[f][gt|gte|lt|lte]=` for ranges, and `q=`;
  - an unknown field or a malformed value is 400 `invalid`;
  - `limit` is cut to the ceiling `admin.page_ceiling` (1000), and a limit that is not a whole number from 1
    is 400 `invalid`.

  The cursor is opaque: base64url of the last item's sort key and id, plus a digest of the sort and filter.
  Sent back with different ones, it is 400 `invalid`. Because a page resumes after a key rather than at an
  offset, an item added or removed between pages neither repeats nor drops one. A host whose list lives in a
  store instead gives `page` a source that reads in key order. Version one takes whole vectors, as every list
  in the contract today is the node's own.
- **The fixed routes**, which a host gets by constructing `admin::Common` and `admin::DannanRoutes` in its root:
  - `/health` and `/ready`: readiness comes from the host's checks, `std::function<Readiness()>`.
  - `/.well-known/tir-admin.json`: the host's manifest, as JSON.
  - The plugin's module, through StaticSite.
  - `whoami`, `cluster` (with the host's cluster id and version), and `node` (with uptime and the host's
    checks).
  - `/api/v1/dannan/members`, `peers`, `partition` and `clock`: the contract's fields, read from
    `Context::nodes()`, the paths and the clock, every one already public. `/agreement` is reserved and
    answers 404 until it is described.
- **OpenAPI:** `Api` records each route's method, path, scope, summary and ListSpec. `GET
  /api/v1/openapi.json` (`<service>:read`) is generated from that record, so it cannot drift from the routes.

## Settings (`admin.*`, every one with a default no legitimate use meets)

| Setting | Default |
|---|---|
| `cors.origins` | none |
| `page_ceiling` | 1000 |
| `deadline_ms` | 30000, per route |
| `body_bytes` | 1 MiB, per route; an import streams |
| `tokens` | none: a node with no tokens and no other verifier answers 401 to every route but `/health`, `/ready`, the manifest and the module |

## Tests, each written first and seen to fail

- Every row of the error table, both 401 kinds with their headers, and 403.
- CORS on errors, the preflight with no token, and no Allow-Credentials.
- 428 and 412, with nothing changed either way.
- Lists:
  - each sort and filter form, `null` sorting last in both directions;
  - a cursor sent with another sort, which is 400;
  - items inserted between pages, none repeated or dropped;
  - the ceiling, and bad limits.
- An unknown body field, which is 400, and the 413.
- The deadline's 503 `timed_out`, on SteppedTime.
- The Dannan routes on a Pair, matching the contract's JSON, and the OpenAPI document holding every route.
- The token adapter: constant-time compare, reload, and a malformed hash refused at startup.

## Open questions, each with a recommendation

1. **The token hash:** SHA-256 over 32 random bytes (recommended), or Argon2id. The token is a key, not a
   password, so a slow hash adds nothing.
2. **Assurance:** a per-route `assurance` level that the verifier's principal must meet (recommended), or
   leave step-up to Lugh's adapter alone. The per-route level keeps the 401 challenge in one place.
3. **Event streams:** the kit gives a stream route the same CORS and auth, and no deadline beyond idle
   (recommended). The contract names event streams but no route uses one yet.
4. **The tool's name:** `dannan-admin` (recommended), or a subcommand of `dannan-ca`, which is about
   certificates.

Cost: about eight to ten days for the kit and its tests; the Dannan routes need no new state.
