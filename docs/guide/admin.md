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
allowed origin; every answer under the base's `api/v1/`, `/health` and `/ready` carries
`Cache-Control: no-store`. The core's own errors (400, 404, 405, 408, 413, 431, 500, 503) take the
same shape through Api::error_body().

A handler gets a dannan::admin::Call: the exchange, the principal, `read_json` for a bounded body
with its fields checked, `if_match` against the current ETag (dannan::admin::etag_of), and
`respond`, `refuse` with a Code from the table or the service's own (`Code::own`), or `begin`,
`write` and `end` for an event stream.

A change is guarded in one of two ways, by the kind of object it changes (the stack's web standard,
"Changes and their safety"). An object in decided data, whose change needs a majority, takes `if_match`:
428 `if_match_required` without If-Match, 412 `changed` when it names another version. An object in merged
data, whose change a cut-off node accepts, takes `if_held` with the version this node holds: a request
without If-Held goes on, and one whose If-Held names another version is answered 412 `<service>.not_held`.
If-Held is one tag, compared whole; it promises that this node held what the caller saw, never that nobody
else changed it. An If-Match that names a tag there is 400 `invalid`, with a message that names If-Held: merged
data cannot keep what it asks. A preflight allows Authorization, Content-Type, If-Match and If-Held.

A merged write is made as soon as this node holds it, and may be held by fewer members than it sought. It is
answered with dannan::admin::Call::respond_spread, which says so twice when it is short: the header
`Tir-Spread: held=1, sought=3`, exposed through CORS, and `"spread": {"held": 1, "sought": 3}` in the body. The
write succeeded all the same. Such an answer is never 204. Held by all it sought, it carries neither.

The table is Tir Admin's whole: `internal` (500), `no_majority` (409: the change needs a majority this node does not
reach, and was not made) and `short_of_majority` (503: it is kept by fewer members than it needs) beside the rest.
A refusal may carry `evidence`, an object beside the code and message with the figures behind it (`reachable`,
`needed`, `members` with `no_majority`; `held`, `needed`, `members` with `short_of_majority`); a client acts on the
code, never the evidence.

A check that depends on the request, a field of a change or the account it names, runs in the handler by the
route's own rules: `Call::has_scope` holds a scope as a route would (by it, or for a scope of the service by
`<service>:admin`), `demand_scope` answers the same 403 when it is not held, and `demand_step_up` the same 401 and
challenge a route with those `acr_values` and `max_age` sends. Each demand returns false once it has answered.

A route's OpenAPI entry is made from its settings and may be told more, as given and never validated:
`RouteOptions::parameters` (after the path captures and a list's), `request_body`, `responses` by status (each
replaces the kit's for that status; the kit's `default` and others stay), and for a list `item_schema`, the type of
its page's `items`. `ApiOptions::schemas` adds component schemas beside the kit's `Error` and `Page`, which keep
their names.

## Lists

A list route answers pages (dannan::admin::ListSpec, ListSource, `page()`): `limit` cut to
`admin.page_ceiling`, an opaque cursor, `sort` on a declared field, `filter[f]` and its ranges, and
`q` over the text fields, case ignored by Unicode simple case folding (`encoding::fold_case`: É
matches é and Σ matches ς, but ß does not match ss). `add_list` adds one in a line and carries its
schema into the OpenAPI document. The ceiling bounds a page, never a list: a client pages to the
end.

## The base, and a page beside the routes

`ApiOptions::base` says where the service's admin stands on its listener: `/`, or `/name/` with as many names as
wanted, each of letters, digits, `.`, `_`, `~` and `-`. Anything else throws as the Api is made, so a service with a
malformed base does not start. Every route is served under the base and the OpenAPI document names it there. A route
with `RouteOptions::at_root` stays at the listener's root: `/health` and `/ready` always do, and a host sets it for its
`/metrics`. The base is the operator's configuration, one for each listener, and is never read from a request.

A path cannot carry an empty name, `.` or `..`: a client's URL parser takes them out. A route with
`RouteOptions::dot_names` reads `~`, `~.` and `~..` as those three, and a name already of that form is sent with one
more `~` before it. Every other name, `~bob` included, is itself.

The page is a dannan::http::StaticSite with `StaticSiteOptions::page`, a dannan::http::SitePage with the same base. It
takes the router's last place (`Router::add_last`), so it answers a GET under the base that no route takes, a deep link
with a dot in it included. `placeholder` is replaced in the page by the base. A path whose first name is in `reserved`
(`assets`, `api`, `.well-known`, the module's prefix) is a file or 404, never the page; `missing` answers that 404, and
a host gives it one that calls `Api::refuse`, so it has the kit's error shape. The base without its last slash answers
307 to the base, its query kept. A GET route that shares its path with a page is limited with
`http::RouteOptions::accept`: it answers only a request that names one of its media types, a range such as `*/*` names
none, and every answer at that path carries `Vary: Accept`.

## The fixed routes

dannan::admin::Common serves what every service answers: `/health`, `/ready` (503 with the
names of the checks not ready), the manifest at `/.well-known/tir-admin.json`, the console module,
and under `<service>:read` whoami, cluster and node. dannan::admin::DannanRoutes adds a node's own
view: members, peers, partition, clock, shares (what background work is kept, the memory floors in force and who asks
for more) and bounds. The Api adds `GET /api/v1/openapi.json` itself, an
OpenAPI 3.1 document made from the routes as added, so it cannot drift from them.
Every one of these GET routes answers HEAD too, checked as GET is: the status and fields of GET's answer, no
body. A service's own GET route answers HEAD only when it sets `RouteOptions::head`. A service with no plugin
leaves `CommonOptions::manifest` empty, and the manifest answers 404 `not_found`, with the CORS fields and
`no-cache` as its 200 has, so a console says the service has none and looks again next time.

## Event streams

A route added with `stream` answers `text/event-stream`. Once begun it has no deadline: it lasts
until the service ends it, the client goes, the credential expires (the Verdict's `expires`), or
`admin.stream_total_ms` passes when it is set (none by default, or 0), and the client then reconnects. A
write that the client does not take is bounded by `admin.stream_idle_ms` (60000); a stream with nothing to say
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

Every other route has two bounds. The deadline (`admin.deadline_ms`, 30000, or the route's) bounds the
handler: unanswered past it, 503 `timed_out`. It does not run while `read_json` reads the body: a
client sending slowly is the client's time, not the handler's. Once the body is in, the deadline
runs what was left of it, but never past the deadline and the transfer from the call's start.

The transfer (`admin.transfer_ms`, 30000, or the route's `transfer`) bounds the client's side. The whole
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

## Signing on with a password

A service's standalone admin page, served with no Lugh beside it, needs a person to sign on.
dannan::admin::PasswordSignOn (`dannan/admin/sign_on.h`) is the one password sign-on for it: a
username and a password posted to one open route, answered with a session token the page then sends
as its bearer credential. It is a Verifier, so the routes behind it are checked as any others are.
The sign-on itself keeps no user and has no write path: users are configured, or are the cluster's
("The cluster's administrators", below).

### Configuring a user

`dannan-admin user ada --scope lir:admin --scope lir:read` asks for the password at the terminal,
twice, with the echo off, and prints the `admin.users` entry and nothing else:

    - {username: ada, argon2id: "$argon2id$v=19$m=65536,t=3,p=1$...", scopes: [lir:admin, lir:read]}

When standard input is not a terminal it reads one line from it instead, the password without its
line end. A password is never taken from an argument or from the environment, where other processes
would see it, and an empty one is refused. `--subject` sets who the user is to the service (stable
and opaque; the username when left out), `--name` a name to show, and `--memory-kib` and `--passes`
the Argon2id cost (64 MiB and 3 passes when left out).

The entry holds the password's Argon2id form. **It is a secret**: whoever reads it can try passwords
against it at their own pace. Keep the configuration that holds it as you keep a key: mode 0600,
out of version control, out of logs and bug reports. Dannan logs a user by name and never the form.

The users come through a dannan::admin::ConfiguredUsers, the root's adapter over the node's
configuration (`users_from()` reads `admin.users`); `reload()` reads them again on the
configuration reload. A reload ends the sessions of a user who is gone or whose stored form, scopes
or subject changed, and keeps everyone else's. A list that cannot be read or is refused (a username
given twice, an entry with no username) leaves the users and sessions in force.

A stored form made below `cost_floor` still signs on, with a WARN at load and at each reload naming
the user: make it again. A form that cannot be read as Argon2id, or that costs more than the
PasswordHash will spend, is a WARN naming the user and the reason, and that user's sign-on is
answered 401 as a wrong password is; the other users are untouched.

### The root

    admin::PasswordSignOn sign_on(options, users, argon2id, sha3_256, entropy, time, wall,
                                  workers.get_executor(), context.logger("admin.sign-on"));
    admin::FirstOf verifier({{sign_on, std::string(admin::session_prefix)}, {tokens, {}}, {lugh, {}}});
    admin::Api api(api_options, verifier, time, wall, executor, context.logger("admin"));
    sign_on.add_routes(api);

Passwords are hashed on the executor given, never on the caller's: give it workers, not an io
thread. The root stops or drains that executor before the sign-on is destroyed. dannan::admin::FirstOf
puts several verifiers behind the one an Api takes. A credential that begins with a prefix an entry
owns (`dss_` for sessions) goes to that verifier alone, so a session token is never sent to a
verifier that calls out, and one this node does not hold is 401 without anyone else being asked.
Any other credential goes to the entries that own no prefix, in order: the first that resolves
answers; if none does and one failed, the answer is 503, never 401.

A manifest may tell the page where to sign on with the optional field `"password": "session"`, relative to the base.
The manifest is the service's own object, so the service adds the field.

### The route

`POST /session` takes `{"username": "...", "password": "..."}` as `application/json` and nothing
else: any other type (a form's included) is 400, so a page on another origin cannot post it without
a preflight, and the preflight allows only the origins in `admin.cors_origins` (none by default).
The route asks for no credential. Every answer is `Cache-Control: no-store`.

| Answer | When |
|---|---|
| 200 `{"token", "token_type": "Bearer", "expires_unix_ms", "subject", "name", "scopes"}` | the pair is right; `name` is null when the user has none |
| 401 `unauthorized`, `WWW-Authenticate: Bearer realm="<service>"` | a wrong password and an unknown user, told apart by nothing: the same bytes, the same hash spent |
| 400 `invalid` | a body that is not that object (another field, a field that is not a string, one missing), another content type, an empty username, a username or password past its bound, or a plain listener under `refuse_plain` |
| 413 `invalid` | a body past `body_bytes` |
| 429 `rate_limited`, `Retry-After` | a back-off is running; nothing was hashed |
| 503 `busy`, `Retry-After` | `hashing` passwords are being hashed and `waiting` more wait; nothing was hashed |

`DELETE /session` ends the session its `Authorization: Bearer` names and answers 204 whether or
not it named one.

A host with a front end of its own calls `sign_on()` and `sign_out()` instead, which answer the
same outcomes as a value.

### The session

The token is `dss_` and 32 random bytes as unpadded base64url. It is sent once, in the 200; the
node keeps only its SHA3-256, compared in constant time. The page should hold it in memory only,
never in localStorage, sessionStorage or a cookie: a reload of the page is then a new sign-on, and
script injected later finds nothing stored.

A session ends at `lifetime` from its sign-on (12 h), or when unused for `idle` (30 min), at a
`DELETE`, at a reload that changes its user, or when a ceiling is passed (`sessions_per_user`, then
`sessions`: the oldest of the user signing on ends, or the oldest of all when that user holds
none). All of it counts on the node's TimeSource, so
a step of the wall clock neither stretches nor cuts a session; `expires_unix_ms` is the lifetime
shown on the wall clock, and the idle bound may end the session before it.

**Sessions are one node's memory.** A restart ends them all, and another node does not know them: a
token given by one node is 401 on the next. Behind several nodes, either send a page's requests to
the node it signed on at (a sticky balancer, or the page calling one node by name), or accept that
the page signs on again when its request lands elsewhere. Nothing is replicated and nothing is
written to disk.

A session's principal carries `acr` `urn:dannan:acr:password` and the time the password was
checked. A route that lists `acr_values` without it answers a session 401 `step_up_required`, as
does a route whose `max_age` the sign-on is older than; a route that needs a phishing-resistant
sign-on lists Lugh's acr and not this one. A scope never stands in for step-up.

### Guessing

A failed sign-on starts a back-off for its address and for its username, each doubling with every
failure in a row from `backoff_first` to its ceiling. While either runs, a sign-on is refused with
429 and `Retry-After` before any hash is spent; a refused try does not lengthen the wait, and a
success clears both. An IPv4 address is counted by itself and an IPv6 address by its /64. A
configured user's count is kept with the user and never evicted; addresses and usernames that are
not configured are counted in tables of `tracked` entries each, and when one is full the entry whose
back-off ends soonest goes.

What that costs: anyone who can reach the listener can keep a named user waiting, up to
`backoff_user_ceiling` (30 s) a try, by failing as that user. That ceiling is low for that reason;
the address's (5 min) is what slows one guesser. Set either to 0 to count nothing of its kind.
Behind a proxy, list it in the server's trusted proxies, or every client shares the proxy's address
and its back-off; a trusted proxy's `Forwarded` or `X-Forwarded-For` names the client, and its
`X-Forwarded-Proto` the scheme.

Each sign-on spends one Argon2id hash, 64 MiB by default, so at most `hashing` run at once and
`waiting` more queue; past that, 503. The memory a node gives sign-on is `hashing` times the cost.

### Plain listeners

A password posted over a listener without TLS crosses the network in the clear. Each such sign-on
is a WARN naming the address, loopback excepted, and is still answered; with `refuse_plain` it is
refused with 400 instead, before the body is read. Behind a trusted proxy that ends TLS, the scheme
is the one the proxy reports.

### What is kept and what is not

The password is moved into locked, wiped memory as soon as the body is parsed, hashed, and wiped.
It is never logged, never in an error's sentence and never in an answer. A failed sign-on is logged
with the address and, only for a configured user, the username: a username that is not configured
may be a password typed into the wrong box. A success is logged with the subject and the address.

Plainly: the request's bytes also pass through buffers the kit does not own and does not wipe. The
HTTP core's read buffer, the TLS layer's, and the JSON parser's working memory hold the body until
they are reused or freed, and the answer's buffer holds the token until it is written. The kit
wipes its own copy of the body and the parsed password; it does not claim the process's memory is
clean of either.

### Bounds

Every bound is a field of dannan::admin::SignOnOptions, and none refuses what cannot be set.

| Option | Default | What it bounds |
|---|---|---|
| `path` | `/session` | the route |
| `deadline` | the Api's | the route's deadline; a sign-on may wait for `waiting` hashes before its own |
| `body_bytes` | 4096 | the body read; past it, 413 |
| `password_bytes` | 1024 | the password; past it, 400 unhashed |
| `username_bytes` | 256 | the username; past it, 400 unhashed |
| `hashing` | 1 | passwords hashed at once |
| `waiting` | 16 | sign-ons waiting for a hash; past it, 503 |
| `sessions` | 1024 | sessions held in all |
| `sessions_per_user` | 16 | sessions one user holds |
| `lifetime` | 12 h | a session, from its sign-on |
| `idle` | 30 min | a session unused; 0 for no such bound |
| `tracked` | 4096 | addresses counted, and as many usernames that are not configured; 0 counts neither |
| `backoff_first` | 1 s | the wait after a first failure |
| `backoff_address_ceiling` | 5 min | the most an address waits; 0 counts no address |
| `backoff_user_ceiling` | 30 s | the most a username waits; 0 counts no username |
| `busy_retry` | 1 s | the `Retry-After` of a 503 |
| `refuse_plain` | off | refuse a sign-on over a listener without TLS |
| `cost_floor` | 19456 KiB, 2 passes | below it, a stored form is warned of |
| `stored_ceiling` | 2 GiB, 64 passes, 64 lanes | past it, a stored form is warned of at load; the PasswordHash refuses it |
| `unknown_cost` | 65536 KiB, 3 passes, 1 lane | the cost an unknown username is checked at: set it to the cost the users' forms were made at, or timing tells a configured name from another |

## The cluster's administrators

Configured users and tokens are one node's: another node does not know them, and changing them means editing a
file on each. A service that has a store of its own can keep its administrators there instead, added, edited and
removed through any node. dannan::admin::ClusterAdministrators (`dannan/admin/cluster_administrators.h`) does this;
a root that builds none has the configured ones alone, as before.

Dannan stores none of them. The service gives a dannan::admin::UserStore, an adapter over a merged space it keeps for
this alone, and the kit makes every key and reads every value. The adapter keeps four rules, stated in full in the
header: a removal is final, otherwise the later write wins, a change is whole on every node, and nothing else is
removed or expires there. The values hold passwords' stored forms, so that space is as secret as the configuration.

### Who signs in

A node judges the store's copy it holds together with its own `admin.users` and `admin.tokens`:

- An administrator of the cluster signs in on every node that holds it, one that is cut off included.
- A node's own setting signs in on that node only while the cluster has no administrator of that username or
  token. This is break-glass: a way in kept on the machine itself. The log warns of each one that grants.
- Removing an administrator is for good. It also stops every node's setting of that username or token, now and
  after any later founding. The same person may be added again, as a new administrator, and then signs in by that record.
- Two sides of a split may each add the same username. The one made first signs in; the other is `marked`,
  and does not until an administrator removes one of them.
- **Until the store has been read once after a start, nobody signs in**, the node's own settings included, since
  one of them may have been stopped. After that a store that cannot be read leaves the last copy in force.

A node that is cut off goes on admitting an administrator removed elsewhere until the removal reaches it. `behind` in
the list says that its copy may not be the latest.

Nothing refuses removing the last administrator, or oneself. A setting under a name that was never an administrator's is
then the way back in.

### The root

    admin::ClusterAdministrators administrators({}, store, configured_users, configured_tokens, sha3_256, entropy, wall,
                                                schedule, executor, context.logger("admin.administrators"));
    admin::PasswordSignOn sign_on(options, administrators, argon2id, sha3_256, entropy, time, wall,
                                  workers.get_executor(), context.logger("admin.sign-on"));
    admin::TokenVerifier tokens(administrators, sha3_256);
    // The verifier and the Api, as above.
    admin::AdministratorsRoutes routes({}, api, administrators, [&] { return context.nodes().roster(); }, argon2id,
                                       sha3_256, entropy, workers.get_executor(), context.logger("admin.administrators"));
    administrators.start([&] {
      sign_on.reload();
      tokens.reload();
      const auto advert = admin::break_glass_advert("lir");
      if (auto told = admin::break_glass_told(administrators.now().in_force))
        context.nodes().advertise(advert, std::move(*told));
      else
        context.nodes().withdraw(advert);
    });

The function given to `start` runs each time who signs in may have changed; it must not call `reload()` or `stop()` of the
ClusterAdministrators. On a configuration reload the root calls `administrators.reload()`, and that runs it. The advert
tells the other nodes which names this node's settings let in, never a secret, so that every node's list can show them.
Stop the ClusterAdministrators before what that function touches is destroyed, and drain the hashing executor before the routes are.

### The routes

Every one asks for `<service>:admin`. The three that change something ask for step-up too when `acr_values` or `max_age`
is set; a password session carries `urn:dannan:acr:password`, and a token never passes step-up.

| Route | What it does |
|---|---|
| `GET /api/v1/administrators` | `items`, all of them; `read` and `behind`; `unreadable`, ids this version cannot read; `settings`, what became of this node's own; `break_glass`, the nodes whose settings let somebody in |
| `POST /api/v1/administrators` | adds one: `kind` (`user` or `token`), `subject`, `scopes`, optionally `name`; a user has `username` and `password` too. 201; a token's text is in `token`, this once |
| `GET /api/v1/administrators/{id}` | one, with its ETag |
| `PATCH /api/v1/administrators/{id}` | any of `password`, `subject`, `name` (null for none) and `scopes`. A username or a token is not edited: add another and remove this one |
| `DELETE /api/v1/administrators/{id}` | removes it for good; 204, and 204 again when asked again |

An administrator is `id`, `kind`, `username` (null for a token), `subject`, `name`, `scopes`, `made_unix_ms`, `marked` and
`etag`. No answer holds a stored form or a token's hash, and no error repeats what a password's field held.

They are merged data: PATCH and DELETE take `If-Held` with an `etag`, and an answer held in fewer places than sought says
so (`Tir-Spread`, above). A change is answered once this node has read it back and so signs in by it. When that read
failed, the change is made all the same and the answer is its `id` and `"in_force_here": false`, with a new token's `token`.

| Answer | When |
|---|---|
| 400 `invalid` | a body that cannot be an administrator or an edit, or a plain listener under `refuse_plain` |
| 404 `not_found` | this node's copy does not have it, which is not to say that it was removed: look at `behind` |
| 409 `duplicate` | an administrator of that username is known here |
| 409 `<service>.unreadable` | a later version wrote the record: change it on a node that can read it |
| 412 `<service>.not_held` | it stands at another version than `If-Held` names, or changed while this change was made: read it again |
| 500 `internal` | the password could not be hashed; nothing was changed |
| 503 `unavailable` | the store cannot be read or written now, or has not been read yet |
| 503 `timed_out` | whether the change was made is not known; `evidence` has the `id` it would stand under |

| Option | Default | What it sets |
|---|---|---|
| `cost` | 65536 KiB, 3 passes, 1 lane | what hashing a new password costs: keep it equal to the sign-on's `unknown_cost` |
| `password_bytes` | 1024 | the longest password: keep it equal to the sign-on's |
| `refuse_plain` | off | refuse an add or an edit over a listener without TLS; without it one that carries a secret is warned of. A removal carries none and is always taken |
| `deadline` | 10 s | how long the store may take over a change |
| `acr_values`, `max_age` | none | step-up for the three routes that change something |

### The first ones

After a founding the space is empty. `ClusterAdministrators::seed` fills it once: with the administrators of the state founded
over, when there were any, or else from the settings of the node that ran the founding. After it, editing `admin.users`
does not change an administrator the seed wrote: use the routes. The node that ran the founding calls it of itself, and
never after a restore or when it has lost its stores, where an administrator removed long ago would come back; there
an operator decides, on a node that has caught up. A seed cut short is gone on with by calling it again.
