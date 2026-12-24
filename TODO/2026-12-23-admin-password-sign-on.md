# The admin kit's password sign-on (0.16.0): design note, draft 2

2026-12-23. Draft 2: the coordinating session accepted the shape, answered questions 4 to 6 and asked six
mends (a to f), all taken below. Code starts once Tir Admin has answered its three, after the gate of four.
The maintainer's ruling: the one password sign-on for services' standalone admin pages is built in Dannan's
admin kit, in 0.16.0, as an adapter of the Verifier port plus its sign-on route. Lir, Louhi, Mimir and Kvasir
write none of their own.

## What it is, in one paragraph

A person posts a username and password to one open route. A right pair answers a session token: the fixed prefix `dss_` and 32
random bytes as base64url, sent once, of which the node keeps only the SHA3-256 digest. The page then sends it as
`Authorization: Bearer <token>`, exactly as the console sends Lugh's and a script sends a configured token.
`admin::PasswordSignOn` is the Verifier that resolves those tokens, and the thing that adds the route. The
Verifier port, Verdict and Principal do not change; nor does the Api's credential handling, CORS, or any
route a service has written.

## Why a bearer token and not a cookie

The contract's credential is a bearer token; a cookie "is the service's own". A bearer session needs no CSRF
token, no change to how the Api reads a credential, and leaves the CORS rule ("no cookies are sent, so never
Allow-Credentials") true. Its cost, said plainly: a script injected into the page can read a token held in
the page, where it could only use an HttpOnly cookie, not carry it off. A cookie form can be added beside
this later without changing it; it is not proposed for 0.16.0.

## The pieces (dannan/admin/sign_on.h, one new header)

- `User`: `username` (what is typed; exact bytes, 1 to 256), `subject` (stable; the username when not given),
  `name` (optional), `stored` (the password's PHC string), `scopes`.
- `UserStore`, a port, as TokenStore is: `users()`. The root's adapter reads the node's configuration; a
  test's fake holds a list; a service with users of its own gives its own. `users_from(YAML)` reads
  `admin.users`: `- {username, argon2id, scopes, subject?, name?}`. Dannan keeps no user: there is no write
  path, and a password is changed by changing the configuration (Dannan is not a data store).
- `make_user(...)` and `dannan-admin user <username> --scope ...`: reads the password from the terminal with
  echo off, twice, or one line from standard input when it is not a terminal; prints the configuration line
  and nothing else. Never an argument, never an environment variable.
- `PasswordSignOn final : public Verifier`. Constructor: its options, `UserStore&`,
  `const crypto::PasswordHash&` (Argon2id, the port and adapter Dannan already has for key custody),
  `const crypto::Hash&` (SHA3-256), `crypto::Entropy&`, `const contract::TimeSource&`,
  `const contract::WallClock&`, the executor the hashing runs on, a scoped logger. `add_routes(Api&)`,
  `reload()` (the config reload), `verify()` (the port).
- `FirstOf final : public Verifier`, over a list of entries, each a verifier and the prefix it owns (empty
  for none). A credential that begins with an owned prefix goes to that verifier alone, and its answer is
  the answer: a session token is never shown to a verifier that calls out, and one this node does not know
  is 401 without anyone else being asked. Any other credential goes to the entries with no prefix, in order;
  the first that resolves answers; if none resolves and any failed, the answer is failed (503, never 401);
  a credential nobody claims is 401, with no back-off, since it is a guess at 256 bits. This is what "both a
  username/password and Lugh" needs: one Api takes one Verifier, and a service wants sessions, Lugh's tokens
  and configured tokens at once. It holds references; the root that built them keeps them.
  `PasswordSignOn::verify` itself answers unresolved for a credential without its prefix before any digest
  is taken, so a credential of another kind costs the session table nothing.

No RSA anywhere: Argon2id and SHA3-256 only. The transport's keys are the listener's, already ML-DSA or
ECDSA. Nothing here is a singleton, static or factory; every clock, the entropy and the hash are injected.

## The route

`POST <path>` (open, no scope; the path is the contract's to name, see the questions), body
`{"username": "...", "password": "..."}`:

- 200 `{"token", "token_type": "Bearer", "expires_unix_ms", "subject", "name", "scopes"}`, `no-store`.
- 401 `unauthorized` for a wrong password and for an unknown user alike: same status, code, sentence and
  cost. An unknown user is checked against a stored form made at construction at the configured cost, so it
  spends what a real one does.
- 400 `invalid` for a body that is not that object; 413 `invalid` past the body ceiling.
- 429 `rate_limited` with `Retry-After` while a back-off runs (below); nothing is hashed.
- 503 `busy` with `Retry-After` when the hashing queue is full.

`DELETE <path>` with the bearer ends that session: 204 whether or not it named one.

Ruled by Tir Admin (2026-12-23, its admin-api.md, "Signing on with a password"): the path is
`POST /session` and `DELETE /session`, outside `/api/v1/`, `no-store`, DELETE with no If-Match; the manifest
gains one optional field, `"password": "/session"`, left out when the service offers none (the contract
number stays 1); the route answers the configured allowed origins as the API does, preflight included (a
plugin in the console may sign on by password to a system outside its cluster's Lugh); and the body is
taken only as `Content-Type: application/json`, else 400 `invalid`, so that no page can send guesses from a
visitor's browser without a preflight. The page holds the token in memory only, never localStorage or
sessionStorage: a reload signs on again. The guide says so.

Held to by the coordinating session (2026-12-23), which has no objection to that ruling on CORS:

- only the configured allowed origins are answered, never a wildcard and never `Allow-Credentials`;
- with no origins configured, the route answers no cross-origin page at all (both are tested);
- `application/json` only, else 400, tested with each of the form types a page can send without a preflight
  (`application/x-www-form-urlencoded`, `multipart/form-data`, `text/plain`) and with no type;
- the token stays in page memory in the console too;
- the guide says the cost: a script on an allowed origin can put guesses to this route, bounded by the same
  back-off as any other client.

A session this node does not know (another node's, or one from before a restart) is 401 `unauthorized`,
which nothing else answers to a bearer the page sent: a weak credential is `step_up_required`, a verifier
that cannot answer is 503. So the page shows the form on that code, not an error.

## Bounds

Every one is an option with a default; none is a refusal that cannot be set (no nanny code).

- The body: 4 KiB. The password: 1024 bytes. The username: 256.
- Hashing: `hashing` at once (default 1) on the executor given, never on the caller's; `waiting` queued
  (default 16), past which 503 `busy`. Memory is therefore `hashing` times the cost's ceiling, known ahead.
  The stored form's costs are held to the PasswordHash's ceiling before anything is spent (already so).
- Sessions: `sessions` in all (default 1024) and `sessions_per_user` (default 16); past either, that user's
  oldest ends. `lifetime` (default 12 h) and `idle` (default 30 min; 0 for none), both counted on the time
  source, so a step of the wall clock neither stretches nor cuts a session. The wall clock gives only the
  figures shown: each verify answers `expires_unix_ms` as the wall now plus what is left, and
  `auth_time_unix_ms` as the wall now less the time since the password was checked, so a route's `max_age`
  is held to the time source too.
- Back-off: a configured user's count is kept with the user, one each, never evicted. Unknown usernames
  and addresses each have a table of `tracked` entries (default 4096); when full, the entry whose back-off
  ends soonest goes.

Sessions live in the memory of the node that gave them (accepted for 0.16.0 by the coordinating session).
The cost, for the guide, where an operator reads it: behind one name with several nodes a person is signed
out whenever the answering node changes or restarts, and signs on again; nothing worse. A session any node
of the cluster can check is later work, designed when a service asks (it needs a shared key, and shared
state to sign out). `reload()` ends the sessions of a user who is gone, or whose stored form or scopes
changed.

## Back-off

Two counts, each doubling per consecutive failure from `backoff_first` (default 1 s) to its ceiling:

- per address, whatever the username: the exchange's `client()` (the peer, or what a trusted proxy names),
  an IPv6 address by its /64. Ceiling `backoff_address_ceiling`, default 5 min.
- per username, whatever the address, for known and unknown names alike. Ceiling `backoff_user_ceiling`,
  default 30 s.

While either runs, an attempt is refused 429 before any hash, and does not lengthen it. A success clears
both. All of it runs on the injected time source, stepped by hand in tests.

The cost, said plainly: the per-user count lets anyone who can reach the admin listener delay a named
user's sign-on, by at most the user ceiling a try. That is the price of bounding guesses at one user from
many addresses; the low default ceiling keeps it a delay, never a lock-out, and 0 turns either count off.

Under a flood of made-up usernames: a configured user's running back-off cannot be evicted, since it is not
in a table (a test fills and churns the unknown table and then shows the user still refused). What the
flood can evict is another made-up name's count, and that name then answers 401 where a configured one
would answer 429: someone who floods more than `tracked` names can so tell a configured name from a made-up
one. The per-address count is what makes that flood cost many addresses. Said in the guide.

## The password itself

- Held in a `crypto::Secret` (wiped when freed) from the parsed body to the hash; the body's own buffer is
  wiped once parsed, where the kit owns it (to be proven when written; if the HTTP layer keeps a copy the
  kit cannot reach, the note and the guide say so and it becomes a finding).
- Never logged, never in an error sentence, never echoed in an answer. A failed attempt is logged with the
  address and, only when it is a configured user, the username: a password typed into the username field is
  not written down. A success is logged with the subject and address.
- A sign-on over a listener that is not TLS is a WARN for each such sign-on, loopback excepted, and
  `refuse_plain` (default off) refuses it with 400. (The P0 rule: a relaxation is WARN per connection with
  a setting to refuse it.)

## The stored forms

- `admin.users` holds password hashes. They are secrets: the guide says the configuration file is readable
  by the service's user only, as for key material; `reload()` and every log line name the user, never the
  form; and a service's redaction walk treats the forms as it does any secret (Mimir's CONFIG GET list
  included; Mimir told).
- A form whose Argon2id cost is below `cost_floor` (default 19456 KiB and 2 passes, the lowest OWASP lists)
  is still accepted, with a WARN at load and at each reload naming the user. Its cost is read from the
  form; no hash is spent.
- A form past the PasswordHash's ceiling, or one it cannot read, refuses that user's sign-on with the same
  401, and is a WARN at load and reload naming the user and the reason.

## What a session counts as for step-up

A session is a sign-on that happened, so it says so, and says no more:

- `auth_time_unix_ms` is when the password was checked (by the time source, as above). A route's `max_age`
  is met by a fresh sign-on and refused when it is older; the page signs on again.
- `acr` is `urn:dannan:acr:password` (one factor, not phishing-resistant).
- A route that lists only `urn:lugh:acr:phr` refuses a session with 401 `step_up_required`, as it does a
  configured token: to pass it would assert a sign-on that did not happen. A service's operator who wants a
  cluster with no Lugh administered whole lists `urn:dannan:acr:password` in that route's `acr_values`,
  which are already the service's setting (Tir Admin's ruling 3).

## Tests, each seen red first

Stepped time and wall, a fake UserStore, a counting fake PasswordHash where calls are counted and the real
Argon2id at its smallest cost where the stored form matters. By behaviour: the right pair resolves with
subject, scopes, acr and auth_time; wrong password and unknown user are byte-identical and each spends one
hash; each back-off (first delay, doubling, ceiling, no hash while it runs, cleared by success, /64, table
bound); sessions (lifetime, idle, sign-out, both ceilings, reload); the body's bounds and shapes; the
hashing and queue ceilings; no log line or answer holds the password or an unconfigured username; the
plain-listener WARN and refusal; CORS (an allowed origin, another origin, none configured, the preflight;
every body type but JSON refused); step-up three ways; FirstOf's four outcomes; `users_from` and
`dannan-admin user`. The IoC check covers the new files.

## Its place in 0.16.0

After the gate of four, which it does not touch or wait for; on its own branch off develop, with its own
reds and its own gate. Order proposed: the gate of four; the `<service>:admin` scope rule (written, reds to
run); this; then the Codec call if the maintainer takes it, fairness, Boost 1.93.0, the matrix. It adds
symbols and changes none, so the ABI of what is on develop holds.

## Questions

For Tir Admin, as the contract's owner (answered 2026-12-23: 1 yes; 2 yes, `"password": "/session"`; 3 yes,
named in the contract, taken by a route only if its acr_values list it and within its max_age; 4a CORS as
the API, JSON only):

1. The route's path. Every route under `/api/v1/` needs a scope, and sign-on can have none. Proposed:
   `POST /session` and `DELETE /session`, outside `/api/v1/`, with `no-store`.
2. Whether the manifest says a service takes a password (so a page or the console can tell), and how.
3. `urn:dannan:acr:password` as the acr's name.
4a. That the route answers no cross-origin page and the page holds the token in memory only (above).

For the coordinating session (answered 2026-12-23: 4 as proposed, loopback excepted; 5 one node's memory,
with its cost in the guide and the cluster-checkable session recorded as later work; 6 30 s):

4. The plain-listener default: WARN and allow, with `refuse_plain` to refuse (proposed, by the P0 rule and
   no nanny code), or refuse by default.
5. Sessions in one node's memory (proposed), against a token any node of the cluster can check, which
   needs a shared key and cannot be signed out without shared state.
6. The per-user back-off's default ceiling of 30 s, given what it costs.
