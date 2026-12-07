# Dannan - Active Work

Last updated: 2026-12-06, 0.14.1 tagged, debs being staged; 0.15.0 step (2b) next.
`COMPLETED.md` is the record; move items across as they land, with what shipped and the gate
counts. The Cluster Stack's items are numbered as in [`2026-11-20-stack-plan.md`](2026-11-20-stack-plan.md);
the library's design is the maintainer's, 2026-11-02, in [`2026-11-02-dannan-plan.md`](2026-11-02-dannan-plan.md).
These copies are the masters (the maintainer, 2026-11-04); the Claude Docs the projects started from
are never read for direction or edited. The history this file carried until 2026-12-02 (the 0.12
and 0.13 plans, the documentation order, earlier outcomes) is in `COMPLETED.md`, "Moved here from
ACTIVE at the 2026-12-02 rationalisation".

## Resume here (2026-12-07: building 0.15.0, crypto ports and IoC)

**0.14.0 is cut** (COMPLETED.md): the stack's Boost 1.92.0 and the reassembly backpressure fix.
Its debs are on apt (the maintainer's upload, checked in the live Packages files).

**0.14.1 is tagged** (2026-12-06): `0.14.1` (annotated, tag object 5c0e59f) on 2e06d07, main's run
47694038769 all green; squashed onto develop (d2a2a79), merged into `feature/crypto-ports`. Its
debs (run 47694038769 attempt 3, artifacts 16008281874 and 16007539876, all 0.14.1) are signed and
published by the maintainer; the live Packages files serve all ten at 0.14.1 with the staged
SHA-256s (checked 2026-12-06). Ilmarinen repinned (f0d34a2); Manannan told. Owed to 0.15.0 from it: Exchange keeps its own copy of the head,
client and scheme, taken in headed() on the strand; today a read after the answer is written sees
the next request's parser (a race and a use-after-free; the coordinating session, 2026-12-07). No
0.14.2: no consumer reads an exchange after answering it (Ilmarinen's audit, Manannan). Test first:
answer an exchange, let a second request with other fields arrive, read the old head().
Also owed to 0.15.0 (the coordinating session, 2026-12-07): `continue_then()` in
`dannan/http/server.cpp` aborts on a failed 100 Continue write without calling `then()`, so
read_body's done is never called; on that error call done(nullopt, reason) after abort(), as the
read's error path does. Test first: Expect: 100-continue, the write failed, read_body, done
exactly once with nullopt and a reason.

**Waiting: the forge mirror** (the maintainer, 2026-12-06, Decisions). Ilmarinen says when
`/Users/tom/.claude/git.tomcully.com/dannan.token` exists. Then, in dannan and dannan-boost, the
remote `forge` and a credential helper reading that file, and the first push (`--all`, `--tags`,
and `refs/remotes/origin/*:refs/heads/*`); after that every origin push also goes to forge.

**Next (P0): 0.15.0, crypto ports and IoC**, on `feature/crypto-ports` in `build/wt-crypto`,
every commit pushed. Design and order of work: `TODO/2026-12-06-crypto-ports.md`; the audit:
`build/ioc-audit/report.md`.
- **Step (1) done:** the port interfaces (9b0e0bf), `identity::Digest48` (750924f), the OpenSSL
  adapters (e8ae015, ebd0223; NIST ACVP vectors in `dannan/test/fixtures/nist_acvp.h`), SHA-1 and
  HMAC-SHA1 for external formats (54be95c), `crypto::Relaxation`, `RelaxedVerifier` and the fakes
  (8007e84). Crypto tests 57/57, suite 1470 passed and one skipped (root) on build-3. Also: the
  `MemoryOwner` ranges for Dagda and Ilmarinen (94716fd) and Lir's Boost pin guard (07ff1f1).
- **Step (2) next:** identity and `net/channel` onto the Suite: handshake v3, custody v2, ML-DSA-65
  certificates through `crypto::Certificates`, the cluster key v2 (`derive(label, size)`), NodeId
  random, SHA-384 fingerprints, and the tools. Macha waits on the cluster key v2.
  Sub-steps, each test first (scoped 2026-12-06; about 50 files touch these types, the most in
  `dannan/test/net_channel_test.cpp`, `identity_key_custody_test.cpp`, `fuzz/handshake_fuzz.cpp`):
  (a) **Done** (COMPLETED.md): the cluster key v2, every caller ported, 1477 passed and 1 skipped
  on build-2. Dagda is on it: feature/wrap2 6d73852 (its root loads v1 by name for domain v1's
  StorageKey; `dagda::Node` takes the key in its constructor and refuses a null one), gate on
  build-2 against crypto-ports 1310 ran, 1307 passed and 3 permission cases passed unprivileged;
  its v2 store-key pin comes with v20. (b) **Done** (COMPLETED.md): `crypto::openssl::X509Certificates`, 1491 passed
  and 1 skipped on build-3. Found for (c): `identity::free_of_rsa` passes only EC and EdDSA keys,
  so it must learn ML-DSA and SLH-DSA; the DNNREV01 set caps a signature at 512 bytes, so
  revocations need DNNREV02 (cap about 32 KiB). (b') **Done** (COMPLETED.md): `identity::Certificate::alt_names()`
  (ruled 2026-12-07), 1493 passed and 1 skipped on build-1; Manannan told. (c) `net/channel` v3: `Credentials` and the handshake
  take the Suite (Kem X25519MLKEM768, Signer/Verifier ML-DSA-65, Mac HMAC-SHA384, Kdf HKDF-SHA384,
  Aead frames), versions [3] only, the larger hello and ack limits (`max_handshake_blob`, the 512-byte
  signature bound). (d) Custody v2 and `dannan-custody upgrade`, `dannan-ca` on the adapter.
  **Order changed (2026-12-07): (d) before (c)**, because the v3 certificate proof signs with the
  node's ML-DSA-65 key, which only custody v2 holds. (d) in pieces, each test first:
  (d1) `KeyCustody` v2: "DNNKEY02", the node key a PKCS#8 Secret made by the Suite's Signer
  (ML-DSA-65; `KeySource::node_key_algorithm` goes), its algorithm id in the body and checked at
  open, the KEK and `derive(label, size)` through the Suite's Kdf (HKDF-SHA384, "dannan/custody/2"),
  sealing through its Aead, passphrases through its PasswordHash, randomness from its Entropy;
  the seal root kept. A v1 file is refused by open with "run `dannan-custody upgrade`";
  `upgrade(state, source, suite, CustodyV1{kdf, seal})` opens v1 (the root names HKDF-SHA256 and
  AES-256-GCM), keeps the seal root, re-seals `identity/counters` first (`SealedCounters::rekey`;
  a rerun after a crash finds them re-sealed), makes a new node key and rewrites v2 durably;
  `derive(kdf, label)` derives through another Kdf, so a host (Dagda's node-local keys)
  re-derives its v1 keys and re-seals (ruled 2026-12-07). The crypto root helper is
  `crypto::openssl::StandardSuite` (the stack's choice written once; the IoC check allows it).
  **(d1) done (COMPLETED.md).** Interim until (d2) and (c): the CA, the node certificate credential
  (`SigningKey::from_pkcs8`) and handshake v2 are ES256 or Ed25519 only, so `dannan-ca`,
  `dannan-node`, `dannan-custody` and `dannan-bench` build `StandardSuite(es256)`, and node tests
  with certificates use `Io(es256)`; all move to ML-DSA-65 together at (c).
  (d2) next: `dannan-ca` on `X509Certificates` (ML-DSA-65 CA); then (c). Tell Dagda, Lugh, Manannan
  and Lir of the Node and run_node_program signature changes and the custody re-seal step.
- Then (3) the TLS policy from the Suite (a listener's ordered groups, classical only under a
  named Relaxation, the negotiated group per connection); (4) the IoC fixes and the IoC check
  test, with a fake filesystem for Supervisor.ADirectoryThatCannotBeListedIsWarnedOf (Dagda waits
  for its Ports commit); (5) the docs, the restart-together procedure, and the gate. Also hidden
  symbol visibility with export macros (ruled), then drop the suppressions it makes unneeded, and a
  build check that fails on any symbol exported outside the export list.
- **Also in 0.15.0, after the crypto steps (the maintainer, relayed by the coordinating session,
  2026-12-07): G1, `http::Client` streaming**, test first: a request body written in pieces,
  chunked, each write completed when sent; the answer's head, then its body read in pieces on
  demand; a no-progress deadline in place of a total. Aonbharr's pull-through needs it.
- **U1 in 0.15.0, after G1** (the maintainer's yes, 2026-12-07; Ilmarinen's ask, its plan
  ilmarinen TODO/2026-12-07-ssh.md at 1a1b030): an HTTP/1.1 Upgrade (RFC 9110 7.8, 101 in 15.2.2).
  Server: `Exchange::upgrade(protocol, done(Stream))` writes the 101 (Upgrade, Connection: Upgrade)
  and hands over the connection, its TLS session and any bytes read past the head; it leaves
  keep-alive, stays under the carrier's limits, `client()` (after PROXY) still readable. Stream:
  `read(max, deadline, done(bytes | eof))`, `write(bytes, deadline, done)`, completions posted to
  the caller's executor, nothing read unasked. Client: `Client::upgrade(request, deadline,
  done(head, Stream | refusal))`, a non-101 with its head and a bounded body, TLS verified as
  ClientOptions.tls says. Dannan authenticates nothing (the handler does, before upgrade). Tests
  first: 7.8 and 15.2.2, bytes past the head, a refused upgrade as normal HTTP, each operation's
  deadline, fuzz-safe head parse.
- **On hold, no consumer: `dannan::ssh`** (the coordinating session's ruling, 2026-12-07, after the
  maintainer refused a forced-command thin client): RFC 4253 transport, RFC 4252 publickey
  authentication with the decision the host's, RFC 4254 session channels (exec, env, windows,
  bounds), kex `mlkem768x25519-sha256` only, AEAD ciphers, no RSA, an Ed25519 host key as a named
  WARN relaxation with a refuse setting. Ilmarinen hosts git on the channel streams; one plan with
  tests from the RFC sections comes before any code. Boundary answered to Ilmarinen (2026-12-07,
  its plan ilmarinen TODO/2026-12-07-ssh.md at cfe2deb): the split holds; release 0.16.0, the SSH
  algorithms as adapters behind the crypto ports with it; no RSA, parsing included. Asked of the
  interface: Ed25519 and P-256 client keys are relaxations too (WARN per sign-in, refuse setting);
  the host key is the hosted system's, passed in; bounds for auth deadline and attempts, rekey by
  bytes and time, channels per connection, packet and window sizes, keepalive; authorize takes a
  Deadline; Channel adds exit_signal and the peer's address. On hold: the maintainer chose sshd's
  AuthorizedKeysCommand plus a forced command piping to ilmarinend (2026-12-07), so it has no
  consumer; U1 above serves that shape.
- Who waits: Manannan (on 54be95c; moves `dnssec.nsec3` onto `crypto::Relaxation`), Macha (starts its PQC step 4 from the 0.15.0 tag, told of 60a5928),
  Dagda (step 4), Ilmarinen (check_openapi waits for 0.15.0).

**External cases (2026-12-06):** Manannan's eight and Macha's five (macha_client_tls included)
are in the design's table; Dagda, Pi5 WiFi SDR and a private project have none. Ilmarinen's answer: Debian's
git (GnuTLS 3.8.9) cannot do X25519MLKEM768, so it proposes to Lir the relaxation
`git-https-classical-key-exchange` (X25519 ranked after the hybrid, WARN per classical connection),
plus the ECDSA WebPKI certificate, certbot's ACME and SSH keys. Ruled by the maintainer
(2026-12-06, relayed by the coordinating session): "Accept, logged" (Decisions). Dannan's part, step (3): a listener's ordered group list,
a classical group only under a named Relaxation, and the negotiated group exposed per connection.

**Sent (2026-12-06):** the design to the coordinating session, Dagda, Ilmarinen and Manannan
(they consume the ports. The RSA and ECC code is kept, the maintainer 2026-12-06, so nothing
in `identity::` is removed). The relaxation rules went to every session on the machine. The
scheduler's priority stays Dagda, Ilmarinen and Manannan; Dannan's claims yield to them.

**State.**
- **0.14.1 is the last release** (above).
- **0.13.x** stays on Debian's Boost 1.83; a 0.13.x patch is cut from the `0.13.1` tag if one is
  ever needed.
- **The laws** (the maintainer's ask, 2026-12-02): `docs/principles-and-laws.md` restated in full
  for the network layer (f434d8a), with the principle behind the laws the style document requires,
  Dannan's conceptual boundary, what non-recoverable means for a node, and fuller review gates.
  The local CLAUDE.md still points at Macha's copy; it changes only on the maintainer's word.
- **On apt** (the maintainer's upload, 2026-12-02): Dannan 0.13.0 and 0.13.1 (main's run
  46872658761 built 0.13.1 from the tag's commit 69d6fdc) and `dannan-boost1.92-dev` 1.92.0-1, on
  both architectures. Checked against the served Packages files: every file in the pool, the
  InRelease signature good.
- **Worktrees.** 0.15.0 work is in `build/wt-crypto` (`feature/crypto-ports`); `build/wt-main` is on
  main. The main checkout is on develop (Lir's order, 2026-12-06; `build/wt-fix` removed, clean), and
  basemind indexes it.
- **The Pis.** build-3 and build-1 have `dannan-boost1.92-dev` installed. A 0.14 build on another Pi installs it
  first (one core claimed, a board note, `apt-get install ./<deb>` from
  `../dannan-boost/build-deb/`). The 0.13.x line still builds on Debian's 1.83.

**After the crypto ports and IoC, in order (0.15.0):**
1. Atomic commit (item 26): `feature/atomic-commit` has four commits (b586a63 to 56c5b07,
   2026-11-29) on a develop before the register layer's last changes; bring it onto develop, then
   continue from the design ([`2026-11-29-atomic-commit.md`](2026-11-29-atomic-commit.md), its
   proof section first).
   Customers: Mimir, Kvasir, and Ath (2026-12-06): a POSIX filesystem whose metadata lives in
   registers, one space per filesystem; one-shot transact() over 2 to 4 registers, the slot named
   so a directory and its new inodes share one, sometimes across slots (a rename, mkdir, link, a
   shard split). After Dannan's answers Ath dropped its other asks: clients are not members (they
   speak Ath's own protocol to store nodes, so no forwarding), registers are pages under 1 MiB
   spread so no slot nears 4096 names, and nothing lists names. It still wants several nodes per
   process (step 4's IoC). Told: its client protocol is its own, on dannan::listen's mutual TLS and
   the crypto ports; steps (2) and (3) bring ML-DSA certificates and the hybrid group policy.

**Requested by Aonbharr (2026-12-06), planned, not ranked:** Aonbharr comes after P0 and the
Ilmarinen mission (the maintainer's ranking, as Aonbharr relays it). The asks, in full, are in
`../aonbharr/TODO/2026-12-06-requests.md`, section "Dannan". None goes into 0.15.0 but D11's
constants. Placed for 0.16.0 and after, in this order, each with its own design note first:
D11 (a MemoryOwner range and types from 512: constants, may ride in 0.15.0); D3 (`http::BodySource`
and `Exchange::serve(Representation)`, shaped to Dannan's rules: a read answers
`contract::Outcome<Bytes>`, empty meaning the end, not `optional<string>` and a reason; the files
port behind FileSource); D2 (RFC 9110 13.2.2 in order, plus `evaluate()`); D1 (ranges, multipart,
If-Range, a bound on ranges); D5 (Accept-Encoding on the Deflater); D7 (`UrlSigner` on the Mac
and Kdf ports, a cluster-key subkey; two users, Aonbharr and Macha, so Dannan keeps it); D4
(`listen::CertificateSet` by SNI, after step (3) gives the listener its TLS from the Suite); D6
(the pooled, streamed client behind `http::Requester`); D10 (strict reads from a non-voter,
registers' item 3, already owed); D9 (an observer role outside AgreedRoster's majority: an
agreement change, its proof first). D8 (HTTP/2 by nghttp2) comes last; the dependency is approved
(Decisions).
Found on the way: Macha's `parse_range` answers 416 to a satisfiable multi-range, where RFC 9110
allows 200 whole, and to a Range in another unit or of bad syntax, which RFC 9110 says to ignore.
Told to Macha (2026-12-06): its found-issues 27. The maintainer ruled "Serve the ranges";
fixed on macha `fix/http-multirange` 5e493f24, shipping in Macha 0.97.2: 206 multipart/byteranges, ascending,
overlapping and adjacent ranges merged, at most 64 specs; another unit, bad syntax or over 64
specs ignored (200 whole); 416 with `bytes */size` only when nothing is satisfiable; a
deterministic boundary. D1 follows the same rules, with the bound a caller option (64 by default)
and If-Range besides.

**Owed:** Lir's review of slow peers. Louhi (its tokens, padded base64url) and Kvasir (its
credentials) still need telling that decoding is lenient by default from 0.13.0 (a token must pass
`encoding::Strictness::canonical`; a caller relying on a malformed percent escape throwing passes
`MalformedEscape::refuse`): the coordinating session relays when they are next up. The CLAUDE.md
update relayed as authorised stays undone until the maintainer says it directly in the session.

## The plan

Each minor changes the ABI; within one, only additions (`tools/ci.sh abi`). The order is the
coordinator's survey (2026-11-23) of who waits on what, with the maintainer's reprioritisations.

1. **0.14.0** shipped 2026-12-03 (COMPLETED.md): the stack's Boost 1.92.0 and the reassembly fix.
2. **The next minor (0.15.0)**, when Dannan is called again:
   - Atomic commit across replica sets (26): Kvasir step 3 and every multi-key write in Mimir. Its
     intents live in register values (item 2, shipped in 0.13.0). The design is Mimir's proposal
     with Kvasir's corrections.
   - As additions, the crypto an SSH server needs, as wrappers over OpenSSL (Ilmarinen, the
     maintainer's yes, 2026-11-29): ML-KEM-768 for the mlkem768x25519-sha256 hybrid key exchange,
     SHA-512 and HMAC-SHA-512, OpenSSH's chacha20-poly1305 (its two-key construction, not RFC
     8439), and SSH key-format helpers (Ed25519 and P-256 public keys and signatures to and from
     SSH's wire forms; no RSA at all, Ilmarinen 2026-12-07). They land with `dannan::ssh` in
     0.16.0.
   - As additions, OpenAPI against the route table (stack plan item 24's notes; Ilmarinen, the
     maintainer's yes, 2026-12-02): a documented read-only route table on `http::Router` (method
     and pattern per route; `Router::routes` stays internal), and
     `http::check_openapi(const json::value& document, const Router&, prefix)` reporting each route
     under the prefix missing from the document's `paths`, and each documented path and method with
     no route. `{name}` segments compare by position, not name; a `{name...}` tail is one templated
     segment; no `servers[].url` prefix and no HEAD implied by GET (Ilmarinen confirmed the shape).
     Ilmarinen's item 10 test waits for it.
3. **Then: the SSH server listener** (Ilmarinen, the maintainer's yes,
   2026-11-29), generic, beside listen/ and the HTTP core: the transport (RFC 4253) and key exchange
   with rekeying, user authentication by public key decided by a callback into the hosted system
   (Dannan keeps no key list), and the connection protocol (channels, windows, exec requests, exit
   status); the carrier's limits and RateLimiter and Backoff for failed sign-ins. Ilmarinen keeps
   what is git's. No libssh (its own event loop breaks the executor rule). The interface goes to
   Ilmarinen to read against its design before any of it is written.
   Superseded by `dannan::ssh` (0.15.0 section above, 0.16.0): the maintainer refused SSH through
   the hosts' sshd, so Ilmarinen is the consumer again.
3. **Then:** selective channel interest (31: Lir), and the stack plan's third minor (3, 4, 5, 22).
   After those, unless a waiting project says one blocks it: DTLS and UDP for `dannan::listen`;
   the peer-witnessed high-water mark (it also covers the hybrid clock's restore without custody);
   loader promotion at the peer (its design to Macha first); Kvasir's sync-free current read
   (needs its simulator run of crashes between the read's promise and a lower-ballot accept).
4. **Documentation**, the maintainer's gate (2026-11-23): no release is tagged without Doxygen
   comments, guides and examples for everything it adds or changes; the backfill of the rest of the
   public API continues header by header, each joining the gate's input (docs/CMakeLists.txt) as it
   is done.

**Open, each pinned before anything is changed:**
- A retiring session can close "peer closed" instead of "retired" (found 2026-11-30, present in
  0.12.x): once both ends have retired, the peer closes as our notice lands, and our read can take
  the EOF before our write's completion settles us as retired. Likely fix: an EOF after both
  retired closes "retired". Wants a deterministic test (the order of two handlers on one strand)
  and the maintainer's word. (The other half, a close read before our own retire write completed,
  was fixed on 2026-12-01.)
- Seen once each, unseen since: LevelZero.AChunkLostWithTheSendersSessionEndsTheCircuitWithinTheBound
  (CI run 43900791401) and ChildProcess.ChildrenStartOnManyThreadsAtOnce's TSan hang (CI run
  44116803795).
- Dannan's two Dependabot pull requests (actions/checkout 4 to 7, codecov-action 5 to 7), held.
  (dannan-boost's own were landed on the maintainer's word, 2026-12-02.)

## Standing rulings

**Gates** (the maintainer, 2026-12-01; CLAUDE-STYLE-2026.md under Tests):
- A branch or a patch gets a release build and the suite on the cluster; its sanitizers run on
  hosted CI. The full local matrix (ASan, UBSan, TSan, fuzz) runs once per minor release, plus
  reruns until a finding from that run is fixed, and to hunt a bug; never on branches or to confirm.
- No test is run more than 10 times; a suspected flake is made deterministic by reading the code.
- No patch release until a downstream project needs one (0.13.1 was Macha's).
- Context (the maintainer, 2026-12-03, replacing the 200k hand-off rule): auto-compaction runs at
  200k; a hook asks once, at about 170k and again after a compaction, to "Rationalise TODO and
  docs, and prepare for compaction". Then bring this file to the current state with a short
  "Resume here", move finished items to COMPLETED.md, update the docs the work touched, record
  decisions, and carry on.

**Where things are built and tested:**
- The Pi 5 cluster only (build-1, build-2, build-3, build-4; `ssh root@<ip>`, the claim board names
  them). No builds or tests on the Mac without asking the maintainer first (2026-11-17, the macOS
  gate included); editing, git, gh, reading CI logs and clang-format are fine.
- No preferred node (see Workflow below). All four boot a 4K-page 48-bit kernel, so ASan, UBSan and
  TSan run everywhere. Docker on build-1 remaps container users: a bind-mounted tree needs
  `--userns=host`.
- Hosted CI (`.github/workflows/ci.yml`) runs on develop and main only: release, clang, ASan, TSan,
  coverage, abi, deb, package and docs, on Debian x86-64 and arm64. To run it on a feature branch,
  add a temporary commit putting the branch in `on.push.branches`, and drop it before the merge.
  Its logs come down with `curl` and `gh auth token` into `build/ci/`. CodeQL is a separate run.
- node-one and node-two, which run Macha: anything on them needs the maintainer's word.

**Release rules and mechanics:**
- Tags, `main` and the apt upload need the maintainer's word; develop and feature branches are
  pushed freely. Features land on develop as one squash commit.
- A patch is a `fix/<name>-<minor>` branch off main, merged to main as "Merge fix/... for x.y.z",
  tagged there, then squashed onto develop.
- The version commit changes CMake, README, CHANGELOG, COMPLETED and ACTIVE, and
  `debian/control`'s library package when a minor starts.
- The `.deb`s CI builds before the tag exists come out versioned `<last>+gitN`. After pushing the
  tag, re-run main's whole run (`gh run rerun <id>`), then download that attempt's artifacts by id
  into `debs-<version>/ci/`.

**Boost:** the stack's Boost is 1.92.0 exactly, from `dannan-boost1.92-dev` (Dannan owns
`../dannan-boost`; a new Boost is taken there first, `docs/packaging.md`). `dannan/json/json.h` is
public and is Boost.JSON's own types: a consumer uses the Boost Dannan was built with and links
Boost.JSON's compiled part only from libdannan, never its own copy.

**Dependencies:** read Boost's, OpenSSL's and yaml-cpp's newer releases against Dannan's code (the
maintainer, 2026-11-20).

**From the maintainer's rulings (2026-11-15):** anything that can use agreement waits for it (no
stack project builds its own consensus); the `ack_level` names are ephemeral, persisted, decided,
replicated; the sim harness is built once, in Dannan.

## The one rule

**Macha is ported onto Dannan and Dagda with no loss of function.** Not
"no regression a test catches": every behaviour Macha has today, whether
a test names it or not, is still there once it runs on the two libraries,
and a Macha user, operator or client cannot tell. "Unchanged" is defined,
not felt: the correctness gates in `macha/VALIDATION.md`, the crash matrix
in `macha/docs/durability.md`, every route in `macha/docs/api.md` and
every contract in `macha/TODO/CLIENT-CONTRACTS.md`, the config schema as
`macha.yaml.example` and the config golden define it, every field of
`GET /api/v1/status` and its sub-resources (the Status golden), the FUSE
behaviour, the tools, the plugin loading and build-identity refusal,
`build/deploy.sh` and the rollback directories. The inventory lists the
rest, with how each is proven, and a port step that cannot name the proof
for a behaviour it touches does not happen.

**Dannan is written from the design, not transcribed from Macha.** Its
shape, names, namespaces, style and tests are its own from the first file.
Macha's code is read for what it does, where the inventory points, and
never copied; a Dannan test comes from the design, the laws and the
inventory row, and is written before the code. Where the design and
Macha's behaviour differ, the behaviour is the plan (the maintainer, 2026-11-05).

The wire is Dannan's own, versioned from 1 (Decisions, 2026-11-03 night):
nothing of protocol 23 or layout v18 binds it, and "No byte moves" and the
protocol-23 two-process test went with that decision. What must not move
now is Dannan's own wire across its releases: a cluster upgraded node by
node mixes versions, as the 0.5.3 and 0.9.2 window does.

## Waiting on the maintainer

Each stops something; a session that has lost its context sees them first. "Resume here" lists
the current asks; these stand longer:

- **Held until he says:** anything on node-one or node-two, the cutover included; the Pi baselines and
  measurements; the real IGD run. Each push and release is his word too (`origin` is
  `git@github.com:tomdionysus/dannan.git`).
- **The AthenaSIP port (step 11): not yet** (the maintainer, 2026-11-04). AthenaSIP is a direct consumer
  meanwhile (2026-11-23: a dagda:// datastore and a dannan:// event system, one Dannan per node).
- **Cloud providers and budget for the chaos cluster**, when level 0 is ready to be tried for real. Until then: the
  compose cluster only (the maintainer, 2026-11-03), and no cloud spend.
- **Under discussion with the Macha session, from the maintainer's 2026-11-05 ruling on disk limits:** Dannan's
  `sched::RetainedMemoryLedger` and Dagda's `DataResourceArbiter` and `IoReserve` look like one admission mechanism
  written three times, with different policies. It is not for now.

The first cutover's settled rulings (2026-11-05: deadlines, thread rows, DIAG lines, bounds, disk limits) and the
earlier settled questions are in `COMPLETED.md` ("Moved here from ACTIVE at the 2026-11-19 rationalisation", and
"Settled questions moved from ACTIVE, 2026-11-18").

## How to prove it

Two gates, and both are run.

**Dannan's own gate**, every commit here.
- Hosted CI on every push: Debian 13 x86-64 and arm64, with release, clang, ASan, TSan, coverage, abi, deb and
  package jobs.
- Locally, on a claimed Pi: `dannan_tests` (`-DDANNAN_BUILD_TESTING=ON`; run the binary, not `ctest`), with the
  counts recorded in `COMPLETED.md` and never lower. A test is never deleted. Time is injected and nothing sleeps.
- Sanitizers before a release, or to hunt a bug that cannot be pinned any other way: ASan with
  `ASAN_OPTIONS=detect_container_overflow=0`, TSan with
  `TSAN_OPTIONS=suppressions=$PWD/dannan/test/tsan-suppressions.txt`.
- A wire change is also run against the previous release's `dannan-node`, as `build/mixed-version.sh` does for 0.5.3
  against 0.9.2.

**The port gate** is Macha's, in `../macha` on the Pis: its suite with counts equal or above, the config golden,
the Status golden, the route list, the plugins, the install, the diff reviewed with every content change named, and
the inventory updated. The live nodes are never both down at once. Macha's runbook adds the two-version smoke test
before the first node.

For AthenaSIP (step 11, not yet): `./build-tests/athenasip_tests` with Redis and MQTT set, then
`test/e2e/cluster.sh` with the second node behind CGNAT and no public address (`docs/testing.md` there).

## Principles

1. **Dannan is the network layer, the virtual PHY and MAC.** It owns
   reachability, lanes and channels, membership and capabilities, node
   identity and scope, placement as a pure function, work classes and
   budgets, supervision, time and status. It stores nothing for anyone.
2. **Dagda is a separate library and a peer**, one hosted system among
   the others, not a floor under them: objects, claims, GC, the trie,
   opaque heads, leases, domains. A node may run Dannan alone.
3. **The membership test**: a thing is Dannan only if every hosted system
   needs it identically and none needs it in its own shape. What fails
   stays out permanently.
4. **Hosted systems never address one another**; they share objects, heads
   and channels. HTTP and client protocols are theirs.
5. **The four laws and five disciplines** (`docs/principles-and-laws.md`,
   stated in Dannan's own words for a network layer since 0.13.0, the
   stack's numbering kept) apply, cited by number. "Viewer" is a
   hosted-system word; Dannan says foreground.
6. **Every call carries a work class, a deadline and a principal, and
   returns evidence**, never a boolean; no call waits without a deadline;
   every completion is posted to the caller's executor, never run inline.
7. **Limits are boundaries, not gaps**: no consensus, quorum, leader,
   lock, transaction, uniqueness guarantee, global clock, exactly-once
   delivery or cross-origin ordering; trusted non-Byzantine peers only.
8. **Written here from the design; proven on Macha first, then
   AthenaSIP**, which pulls from the opposite side; the door is right when
   the next hosted system needs no core edit. A boundary is pulled on from
   both sides as early as the plan allows: Macha links Dannan's transport
   (step 3) before the rest of Dannan exists.

## Decisions

Dated, from the design documents unless marked here, and not reopened
without asking. A superseded decision stays listed, struck through in
words, so a session does not re-derive it.

- **Node-local keys move to HKDF-SHA384; consumers re-seal** (the maintainer, 2026-12-07, on the
  question of custody v2's derivations): "SHA-384, consumers re-seal". Custody v2 keeps the seal
  root and derives through the Suite's Kdf; the hosted Identity offers `derive_local_v1(label)`
  (HKDF-SHA256, the v1 derivation) for 0.15.x only, so Dagda, Lugh, Manannan and Lir open their
  sealed state under the old key and re-seal it at their 0.15.0 adoption; it goes in 0.16.0.
  Dannan's own sealed counters are re-sealed by `dannan-custody upgrade`.
- **Custody v2 before handshake v3** (2026-12-07): the v3 certificate proof signs with the node's
  ML-DSA-65 key, which only custody v2 holds; a v1 custody is upgraded (`dannan-custody upgrade`),
  keeping its seal root and making a new ML-DSA-65 node key, never opened as v1 by a 0.15.0 node.
- **No Unix-domain listener in Dannan** (the maintainer, 2026-12-07, on Ilmarinen's SSH push
  reaching ilmarinend): "No. That's weirdo design, brittle and needlessly complex. Rethink." The
  forced command reaches the daemon over what Dannan already has (its TCP listener on loopback,
  with the daemon's own authentication), not over a new listener family.
- **identity::Certificate lists its subjectAltNames** (the maintainer, 2026-12-07, on Manannan's
  ask for its P0 step C.5): `std::vector<AltName> alt_names() const` giving DNS, IP as text and
  URI; AltName moves into `identity`, `crypto::AltName` becomes an alias. Matching stays the
  caller's. On `feature/crypto-ports`, test first, in 0.15.0; Manannan repins to its commit.
- **nghttp2 is an approved dependency** for D8, HTTP/2 (the maintainer, in this session,
  2026-12-06: "I do approve nghttp2"). Its place in the order is unchanged (last of Aonbharr's
  requests, after 0.15.0); CLAUDE.md's list of dependencies gains it in the commit that adds it.
- **The v1 store key is a bridge** (the maintainer, 2026-12-06, through the coordinating
  session). The double load is accepted for 0.15.0 only as named, transitional code: each use
  logs WARN once at startup naming the store. Dagda's in-place v20 migration, cut at the 0.15.0
  restart, re-encrypts each store under a v2-derived key (`dagda/storage/2`, HKDF-SHA384); once
  migration_done() the root stops loading v1, and the release after deletes the v1 path. Louhi
  likewise (`louhi/storage/2`) when its session runs; its v1 pin is owed meanwhile. Pinned:
  ClusterKeyTest.StoreKeysCarryOverThroughV1Only and StoreKeysMoveToTheseV2Keys.
- (2026-12-06, Lir, after Dannan's answers on the zero key) **The cluster key by type, not by
  query**. Whatever needs the cluster key takes a `const ClusterKey&` (or the Kdf or StorageKey made
  from it) in its constructor, never an optional and never through the Context; only the root
  unwraps `NodeConfig::key`, throwing `config::ConfigError` naming the system before anything
  starts; `derive_key` keeps its `logic_error` as the backstop. No `require_cluster_key`. Why: a
  hosted class takes the one service it uses (the IoC ruling), and "is there a key" becomes a
  question the compiler answers. The zero key exposed nothing (no consumer calls `derive_key`;
  every store requires its own key), so no 0.14.x patch and no re-key step. A store's key carries
  over the restart only through v1: the root loads the same file as v1 for it (the v2 master is
  SHA-384 of the file, 0.14's SHA-256).
- (2026-12-06, the maintainer, directly) **Every push is mirrored to git.tomcully.com** ("Yes, mirror
  there (Recommended)"): dannan and dannan-boost, all branches and tags, remote `forge`, HTTPS
  with a token file read by a credential helper; never --mirror, never force.
- (2026-12-06, this session) **A `ClusterKey` holds its Kdf by `shared_ptr<const crypto::Kdf>`**,
  not the `const Kdf&` the design wrote: the key is a value copied through NodeConfig,
  Credentials, NodeIdentity and Macha's bridge, and a reference would dangle once the root's
  adapter went. The root still makes the adapter; the key only keeps it alive.
- (2026-12-06, this session, a finding) **A node with no cluster key derives nothing**: until now
  a certificate-only node held an all-zero `ClusterKey{}` and `Context::derive_key` derived hosted
  systems' keys from that public master. `NodeConfig::key` is now optional and `derive_key`
  throws `logic_error` without one. A node with neither key nor certificate still starts (Mimir
  runs a cluster of one with neither). Reported to Lir with the commit.
- (2026-12-06, this session) **The v2 labels change the v1 wire's auth and every derived key**:
  this is inside 0.15.0's restart-together plan; a hosted system opens data kept under v1 by
  loading a `cluster_key_v1` key in its own root.
- (2026-12-06, the maintainer, through Lir) **Dannan stays a shared library with the ABI gate**
  ("Shared, hidden symbols", over linking statically and dropping the gate): libdannan0.x stays,
  patches keep their ABI. 0.15.0 builds with `-fvisibility=hidden` and
  `-fvisibility-inlines-hidden`, exports the public interface by explicit macros, removes every
  suppression that no longer applies (both `detail::Connection` patterns included), and adds a
  check that fails the build when a symbol outside the export list is exported.
- (2026-12-06, the maintainer, through Lir) **0.14.1's abi step suppresses the private
  `http::detail::Connection`** ("Suppress, fix in 0.15.0"): a type every public header only
  forward-declares is not interface; the root fix is hidden visibility in 0.15.0.
- (2026-12-06, the maintainer) **The stale exchange fix ships as 0.14.1**, a patch from main
  ("Patch 0.14.1 (Recommended)"), ahead of the 0.15.0 crypto work; Lir set the same order. A
  consumer's report, so it needed his word (the consumer-asks rule): the hole is Dannan's and
  broke live git clones.
- (2026-12-06, the maintainer, relayed by the coordinating session) **Ilmarinen's external
  relaxations: "Accept, logged".** Each is its own named `crypto::Relaxation`, WARN-logged per use,
  with config to refuse it: `git-https-classical-key-exchange` (X25519 ranked after the hybrid;
  the WARN names the client address and User-Agent; `https.refuse_classical_key_exchange`),
  `webpki-ecdsa-certificate`, certbot's ACME, Ed25519/ECDSA SSH user keys, and the SSH host key.
  Reason: Debian's git (GnuTLS 3.8.9) and the WebPKI and SSH tools cannot yet do post-quantum,
  and the maintainer accepts non-PQ for external systems only, logged and refusable.
- (2026-12-06, the maintainer, P0) **All cryptography moves to post-quantum algorithms behind
  IoC ports**, with RSA and ECC kept as adapters. The design is
  `TODO/2026-12-06-crypto-ports.md`. Node keys and the CA use ML-DSA-65. Key exchange is the
  hybrid X25519 + ML-KEM-768. Symmetric crypto is at 256-bit strength, with HKDF-SHA384 and
  SHA-384 fingerprints. The providers are OpenSSL 3.5's own, never hand-rolled. Handshake v3
  only: every cluster restarts onto it together, with no v2 path. Dannan owns the stack's
  crypto ports.
- (2026-12-06, the maintainer) **Inversion of control by plain code** (~/.claude/CLAUDE.md).
  External adapters come in as one ports struct from the program's root, with no defaults.
  Node keeps building its own domain parts. Session::create becomes a constructor. Hosted
  classes take the one service they use, not the Context. The audit is
  `build/ioc-audit/report.md`, and its fixes land in 0.15.0 after the crypto ports.
- (2026-12-06, the maintainer) **0.15.0 is crypto and IoC first.** Atomic commit,
  check_openapi and the SSH crypto follow them.
- (2026-12-06) **Dannan's HTTP client is a port, `http::Requester`**, with `http::Client` as its
  adapter, in `Ports`. Why: Manannan asked for an HTTP client; Dannan has had one since 0.13.0, so
  consumers fake the port rather than each writing a curl adapter.
- (2026-12-06, Dagda's ask) **`identity::Digest48` is Dannan's.** Why: Dannan's fingerprints are
  SHA-384, and it is the lowest project needing a fixed 48-byte value, so Dagda does not define
  its own. Named for its size, not its algorithm (the maintainer, 2026-12-06): the rest of the
  system never names an algorithm.
- (2026-12-06, the maintainer) **The RSA and ECC code is kept**: it becomes adapters behind the
  ports, and nothing in `identity::` is removed.
- (2026-12-06, the maintainer) **Post-quantum is never weakened for brevity or compatibility.**
  Our nodes and our listeners use X25519MLKEM768 and ML-DSA-65 only, with no classical
  fallback. Classical crypto is allowed only on a connection to an external system that forces
  it, each case listed in the design ("You shall accept non PCE for external systems only").
- (2026-12-06, the maintainer) **Every relaxation for an external system is logged WARN, and
  config can refuse it** ("Each time external security is relaxed for compatibility, it shall be
  logged WARN, and there shall be config to reject it"). Each case is a named
  `crypto::Relaxation`, accepted by default with a `refuse` setting. Each use logs one WARN
  line: every TLS connection that negotiated classical crypto, and every classical signature
  verified (through `crypto::RelaxedVerifier`). Design: "Every relaxation is logged WARN".
- (2026-12-06, agreed with Macha at the coordinating session's direction) **The cluster key v2
  is the Suite's Hash and Kdf over the same file**: master = SHA-384 of the file (trailing CR/LF
  stripped, no salt), and each subkey is HKDF-SHA384(master, label, size), with Dannan's labels
  "dannan/auth/2" and "dannan/cluster-id/2" (16 bytes). `ClusterKey` holds the master and a
  `const crypto::Kdf&` and offers `derive(label, size)`. Why: Macha passes only its own labels
  and drops its copy, so one derivation cannot split a cluster; v1 is the same code built with the
  SHA-256 adapters, so a host can open v1 data and re-seal it at its restart-together.

- (2026-12-03, the maintainer) **The control lane is never starved by bulk data, fixed as
  backpressure plus a reserve**: a session the ledger cannot serve pauses its reads rather than
  ending, and a data lane's memory (`MemoryOwner::bulk_frame`) never takes the reassembly
  reserve. Chosen over a reserve alone (bulk transfers would keep failing on small nodes) and
  backpressure alone (control could still wait behind bulk).
- (2026-12-03, the maintainer) **The fix ships as an early 0.14.0, not a 0.13.x patch.** Every
  header is installed, so the patch ABI gate fails on the new members in `net::Session`,
  `net::MessageAssembler` and the ledger; suppressing those internal types was declined. 0.14.0
  is develop as it stands plus the fix; atomic commit, check_openapi and the SSH crypto move to
  the next minor. Dagda and Ilmarinen move to it.
- (2026-12-03, the maintainer, relayed) **No release dates**: tag when the gate passes.
- (2026-12-02, the maintainer) The SSH crypto and listener stay planned with no consumer, after
  Ilmarinen moved git to the hosts' own OpenSSH.
- (2026-12-02, the maintainer) check_openapi and a read-only route table were planned for 0.14.0;
  moved to the next minor on 2026-12-03 (above).

- (2026-11-02, design) **Name: Dannan.** Two libraries: Dannan (network)
  and Dagda (the store). Dagda links Dannan and is a hosted system.
- (2026-11-02, design; **superseded 2026-11-03 evening, the maintainer**) ~~In-tree
  first: Dannan starts in Macha as a CMake target and becomes its own
  repository only after AthenaSIP runs on it.~~ Replaced by **Here
  first**: Dannan and Dagda are written in this repository from the
  design, and Macha is ported onto them piece by piece, each piece
  linked as a tag of this repository. The boundary is still pulled on
  from two sides: Macha at every port step, AthenaSIP at step 11.
- (2026-11-02, design) **Harness before seams** becomes: Dannan's own
  test fixtures (the in-process cluster, the gate, the stepped clock)
  are step 0; the compose cluster gates level 0; the local suites gate
  every commit.
- (2026-11-02, design) **Strangler order, cheapest first, the snapshot
  last**, now as port steps: transport, then the control plane, then the
  store, the opaque heads last; one step per session and branch; gates
  green before and after.
- (2026-11-02, design) **Grandfathering.** The FS owner's codec for its
  opaque head state is the existing SM15 to SM18 and DLT9/DLT10
  encodings, so Dagda's generic head is byte-compatible with 0.91 by
  construction. The first generic format is FS-shaped and that is
  accepted; a layout bump (v18 to v19) and protocol bump (23 to 24) with
  a `macha-namespace-migrate`-style one-shot are reserved for the first
  state the FS encoding cannot carry.
- (2026-11-02, design) **Head stays in the core**: Dagda knows what
  divergence is and calls the owner's merge; it never merges itself.
- (2026-11-02, design) **Identity is the certificate, never the address.**
  AthenaSIP's cluster CA (EC P-256, two-year node certs with SANs, mutual
  TLS, `ca.key` offline) is the model; Macha's single shared key is the
  degenerate case, a CA with one node class. Users and services are Lugh
  principals. Until protocol 25 Dannan's identity is the shared cluster
  key, exactly as Macha's handshake uses it.
- (2026-11-02, design) **Four channel contracts and no more**: notify,
  stream, bulk, retained. Subscription is node-local; fan-out follows
  gossip. The event system's broker is built on top, not in.
- (2026-11-02, design) **CONTROL relay is unconditional, DATA relay is
  budgeted**; a path change is a reconnect under the same identity.
- (2026-11-02, design; the maintainer, 2026-11-23) **Dannan serves no DNS.** Manannan is a full
  cluster DNS server, its own project; no project depends on it. Dannan does get a **DNS client**,
  better than the system's lookup calls, that works with any DNS servers (the system's configured
  ones by default, or servers named) and never relies on Manannan.
- (2026-11-02, design) **The hosted-system ABI is the C++ ABI with a build
  identity check**, as both repositories do today. No C ABI is promised.
- (2026-11-02, design) **One wire protocol number for the whole cluster**,
  owned by Dannan; mismatch fails the handshake; fresh-genesis state.
- (2026-11-03, this plan) **HTTP route registration is Macha-internal, off
  the critical path.** `HttpServer` and its route classifier stay in
  Macha; the seam is kept in Parked for when two hosted systems share one
  listener.
- (2026-11-03, this plan; **superseded 2026-11-03 evening**) ~~Two seams
  the designs assume but do not name come first: the config split and the
  `NodeRuntime` split.~~ They are no longer prerequisites for anything
  here: Dannan's transport takes its parameters by constructor, as
  Macha's does today, so Macha links it (step 3) with `Config` and
  `NodeRuntime` as they are. Both splits are Macha-side work at step 6,
  when Macha's control plane becomes Dannan's node, and their text in the
  extraction document (seams 1 and 2) still says what they are.
- (2026-11-03, this plan; **superseded 2026-11-03 evening**) ~~Namespaces
  stay `macha` in-tree; the rename and the reformat are one mechanical
  commit at the split.~~ There is no split. Namespaces are
  `dannan::<subsystem>` and `dagda::<subsystem>` and the style is
  Dannan's from the first file.
- (2026-11-03, this plan; **superseded 2026-11-03 evening**) ~~The route
  table must widen before it opens.~~ Dannan's route table is open from
  the first commit: a 16-bit type number, registered with lane, class,
  whether it is a notification and its handler; Dannan reserves its own
  numbers (the extraction document, seam 4, lists them); Macha's table is
  not widened, it is replaced at step 3 by registrations of Macha's
  numbers.
- (2026-11-03, this plan; **superseded 2026-11-03 evening**) ~~Macha's
  own test runner carries the moved tests through the split.~~ No test
  moves. Dannan's tests are GoogleTest from the first file, written from
  the design and the inventory; Macha's tests stay Macha's and are the
  port gate. `TestCluster`, `TestNode`, `TestGate` and `SteppedTime` are
  the model for Dannan's fixtures (`test/`), written fresh.
- (2026-11-03, the maintainer) **Status is a Dannan noun.** One Status surface per
  node: `publish(key, value)` and `counter(name)` on the context, every
  hosted system publishing into it, the parked state and the counters of
  Dannan itself beside them. Macha's `GET /api/v1/status` reads Dannan's
  surface plus its own and stays byte-identical (the Status golden);
  AthenaSIP's `GET /api/v1/nodes` reads the same surface. The telemetry
  record's generic shape at protocol 25 is this surface's gossip.
- (2026-11-03, the maintainer) **The laptop is MacPorts for everything.** Done.
- (2026-11-03, the maintainer) **Extraction proceeds on the laptop now.** The pause
  on Macha development does not cover it; deployment to the live nodes is the gate
  it already is, taken when convenient.
- (2026-11-03, the maintainer) **The store is Dagda.** Target `dagda`, directory
  `dagda/`, namespace `dagda`. The Dagda's cauldron never runs empty.
- (2026-11-03, the maintainer; applied from the first file, not at a split)
  **AthenaSIP's mechanics are Dannan's style**: Google base, 160 columns,
  two-space indent, `.h`, the header block, `_name` members,
  `dannan::<subsystem>` namespaces. Macha itself stays in its own style.
- (2026-11-03, the maintainer) **Boost.Asio from the start.** The transport is
  Dannan's first substantial piece (step 2), on Asio, speaking protocol
  23 byte for byte, with every transport behaviour in the inventory kept
  and the executor rule native. Macha replaces `cluster/net.cpp` with it
  at step 3, before anything else of Dannan exists, because the thread
  model is what the single live node exercises hardest.
- (2026-11-03, the maintainer) **Head spaces carry a replica policy from the start.**
  `replicas: N` is accepted at `open()` in v1, with CONTROL placement per
  space and forwarded reads over CONTROL that say so in the evidence.
  Macha's own space is opened every-node.
- (2026-11-03, the maintainer) **Scope is looked up in the Lugh head at write time**,
  by every replica that counts toward the floor; a node that has lost the
  Lugh space accepts a short-lived credential's scope instead.
- (2026-11-03, the maintainer) **TCP simultaneous open first; UDP later.** Level 0
  ships with TCP punching and relay; the lanes, `SecureChannel`, fragments
  and BBR are untouched. A UDP lane is a later step.
- (2026-11-03, the maintainer) **Two protocol bumps**: 24 for level 0 (path classes,
  relay, the punch broker's messages), 25 for identity (certificates in
  the handshake). Level 0 is proven on a cluster before the handshake
  changes.
- (2026-11-03, the maintainer) **The compose cluster only, for now.** One machine,
  docker networks for NAT, a scenario runner for terminate, partition and
  clock skew. No cloud spend until level 0 is ready to be tried for real.
- (2026-11-03, the maintainer) **Write every owed transport proof before the
  transport is rewritten.** Done in Macha (21 cases, `c71370e`); they are
  the model for Dannan's transport tests and the port gate for step 3.
- (2026-11-03 evening, this plan) **One version number for the
  repository**, both libraries: `project(dannan VERSION x.y.z)`, the tag
  and `--version` agree. The first tag is cut when Macha first links
  Dannan (step 3); Macha and later AthenaSIP pin a tag, and
  `kBuildIdentity` there includes it.
- (2026-11-03 evening, this plan) **Dannan's transport exposes what its
  tests need.** Two behaviours could not be proven in Macha for want of a
  seam (best-effort broadcast skipping a busy route table; session
  reaping). Dannan is new code: a session count in the server's work
  stats (kept out of the Status JSON) and a test-only hook on the client's
  route table are part of the design, not a retrofit.
- (2026-11-03 night, the maintainer) **Macha is the first customer. The design is not
  complete until Macha can be refactored to use it.** Every call Macha
  makes into its network layer must map to a `dannan::Context` operation
  before step 5 counts as done; the audit is
  `TODO/2026-11-03-macha-on-context-audit.md`, and its gaps are work, not
  questions. Macha's move to the new wire is a flag day (no protocol 23
  mode), noted for the Macha agent.
- (2026-11-03 night, the maintainer) **Dannan is a new project with its own wire,
  versioned from 1.** It is not an extension of Macha; Macha is refactored
  to use it. This supersedes "the one rule"'s byte-for-byte protocol 23 and
  "No byte moves": nothing of protocol 23 binds Dannan (versions, labels,
  magics, record layouts, message numbers). Dannan does everything to
  maintain the PHY (reachability included). Level 0's wire is
  `TODO/2026-11-03-dannan-wire-v1.md`. Docker is used for the compose test
  bed and nothing else. Identity (step 10) waits.
- (2026-11-03 night, the maintainer: "Continue please" on the draft) **Wire v1 as
  drafted, with the draft's recommendations.** The Macha interop suite
  (`dannan_interop_tests`), `tools/macha_types.h` and `dannan-node`'s Macha
  script go with protocol 23; "a test is never deleted" is set aside for
  them by this decision, and a Dannan-only two-process test replaces the
  cross-process proof. A punched or relayed connection proves its token
  inside the hello (a purpose byte and a 16-byte token), so a stray
  connection fails the handshake.
- (2026-11-03 night, the maintainer) **Dagda is its own project, with its own agent.**
  Steps 7 and 8 leave this plan; the `dagda/` stub here goes when that
  project starts. **Macha is not moving yet:** the port steps (3, 6) are
  the main Macha agent's, later. This plan finishes Dannan's own code:
  steps 4 and 5, then Dannan's part of 9 and 10. Dannan's API is not
  stable and nothing uses it yet: change it freely.
- (2026-11-03 night, the maintainer) **Core message types, and user types under the
  user's control.** Dannan's own types (`with_dannan_types`) are core:
  their rules are Dannan's and cannot be redefined. Every other number is
  a user type: its lanes, classes, notification flag and handling are the
  registrant's. A user type nobody on this node registered is not
  policed (either lane, any class) and goes to the user's handler, a
  notification included, so a peer is never cut off for traffic this node
  does not host. Supersedes protocol 23's default (control lane, control
  frame only) for unknown numbers; no byte changes. Follows from it, the maintainer's
  question the same night: a handler reports whether it processed the
  message, failed, or does not recognise it.
- (2026-11-04, the maintainer, asked in turn) **The stack's open questions, settled:**
  - Tag `0.2.0` (wire v1, level 0, channels, the roster feed, the
    foundations) with CMake install and export targets, so Dagda, Lugh
    and Lir use `find_package(dannan)` and pin a tag.
  - Message numbers: Dannan's core types are 1 to 511; user types start at
    512 and are registered freely, with no blocks per system; a clash
    shows at registration.
  - Scope: Dannan declares `contract::ScopeSource` and `Identity::verify`;
    Lugh installs the source; Dagda's write-floor replicas and every other
    hosted system check through it.
  - Lugh's data is two domains: `lugh/scope` (every node a member) and
    `lugh/secrets` (Lugh nodes members, others blind at most).
  - One process per node: a product binary links Dannan (and Dagda) and is
    a node; several may share a machine; each advertises what it hosts.
  - Node revocation in step 10: a CA-signed, grow-only revocation record,
    gossiped and persisted, refused at every handshake, sessions closed.
  - Authentication in Lir is pluggable, as everywhere else; a Lugh plugin
    depends on Lugh. Token verification does not move into Dannan.
  - HTTP stays each hosted system's (the plan's rule); no shared HTTPS
    stack.
- (2026-11-04, the maintainer, asked in turn) **Identity (step 10)**: certificates
  are X.509 through OpenSSL; they are wire version 2 beside version 1 (a
  node with both speaks both, so a cluster moves node by node); the CA key
  is offline, used through a `dannan-ca` tool, never on a node. The design
  is `TODO/2026-11-04-identity.md`.
- (2026-11-03 night, the maintainer) **One stack, no duplicated code.** Dagda and
  Lugh use Dannan as their network layer; Lugh uses Dagda as its
  datastore. No code is duplicated between the three projects: what more
  than one needs (crypto primitives, durable files, the thread-safety
  contract, time sources, logging, the Status surface) lives once, in the
  lowest project that needs it, and the others link it.
- (2026-11-03 night, the maintainer) **Identical styles, conventions and layouts** in
  all three: one `.clang-format`, one header block form, one naming scheme,
  one repository layout (`<project>/<subsystem>/`, `<project>/include/`,
  `<project>/test/`, `tools/`, `docs/`, `TODO/`), one branch and tag
  scheme, one set of rules in `CLAUDE.md` and `CONTRIBUTING.md`.
- (2026-11-03 night, the maintainer, in Lugh's session, as Lugh reported it) **Lugh
  goes callback style**, Dannan's shape (deadline, caller's executor,
  completion posted there): no completion-token wrappers are needed by
  anyone now. **Lugh links Dannan now**, by FetchContent of this tree pinned
  to `feature/wire-v1` at `785e393`, moving to a tag once one carries the
  Context. Lugh adopts Dannan's conventions; its header is "Lugh - The
  Directory".
- (2026-11-03 night) **The stack has one document**:
  `../dagda/TODO/2026-11-03-stack.md`, kept by the Dagda session, checked
  by the Dannan and Lugh sessions. What each of Dannan, Dagda and Lugh owns,
  the seams (the scope source Dannan declares and Lugh installs, Lugh's two
  domains, one process per node, node revocation) and what is proposed for
  the maintainer are there, not restated here.
- (2026-11-03 evening, this plan) **0.91.3's reply rule is a transport
  behaviour Dannan keeps.** A reply to an admitted request is never
  dropped for capacity: refused by the outbound limits or the memory
  lease, it is replaced by a 503 `transport_busy` error reply allowed past
  the cap, up to `max_pending_rpc_requests` extra; past that the
  connection closes, which answers every pending call. In the inventory's
  transport table.

- (2026-11-03 evening, this plan; step 2's open design points) **How a
  request is executed is a property of its type's registration**, beside
  its lanes and classes: `fast_control` (answered by the small pool that
  never queues behind storage-backed control work; Dannan's `ping` and
  `members`) and `ordered` (one job per peer at a time, in arrival order,
  across a small bounded pool; Macha registers its three metadata
  mutations so). The server's per-class queue byte bounds and worker
  counts are Dannan's, as `ServerLimits`; the ordered class's job and
  byte bounds are the registering hosted system's to size, defaulting to
  Macha's.
- (2026-11-15, the maintainer) **Agreement has no root except at genesis, and a
  genesis root may be a single node.** Names hash to a fixed slot table.
  Every slot is touched at founding on the genesis set, and from then on
  each slot's set is recorded in its own acceptors and moved only by
  `transfer()`. No node or operator holds a role after genesis
  (`TODO/2026-11-15-agreement-design.md`, "Reconfiguration").

## Standing rules

### Style

Dannan's own, from the first file; `CLAUDE.md` and `CONTRIBUTING.md`
state it and `.clang-format` enforces the mechanics. C++20; Google base
at 160 columns, two-space indent, braces on the same line, `clang-format
-i` on the files you changed; headers `.h`, `#pragma once`, the header
block, includes relative to the repository root (`dannan/net/channel.h`);
`snake_case` for functions, methods, variables and files, `PascalCase`
for types, `_name` for private and protected members; namespaces
`dannan::<subsystem>` (`net`, `membership`, `placement`, `sched`,
`supervise`, `identity`, `reach`, `status`) and `dagda::<subsystem>`
(`domain`, `store`, `ledger`, `heads`, `lease`); no emoji anywhere;
comments sparse and about intent; collaborators by constructor reference
or `std::shared_ptr`, no frameworks, no DI containers, the io context the
only process global; each component logs through its own scoped logger
with a short scope name; prefer writing a thing by hand over adding a
library and say so when a dependency really is right (the stack's Boost,
OpenSSL, yaml-cpp, zlib and GoogleTest are the dependencies); version and document every
public, wire and on-disk format; time is injected and no test sleeps past
an interval; tests from the design, the laws and the inventory, never
from current behaviour; `main` the last stable state, `develop` where
work happens, `feature/<name>` off `develop`; tags exactly `x.y.z`,
annotated, no `v`, cut from `main`; commit subjects short imperative
prose, unrelated changes in separate commits, no ticket prefixes, no
Claude or Anthropic attribution anywhere; GPLv3.

Kept from Macha, because they are substance: thread-safety annotations
(`dannan/contract/thread_safety.h`, `DANNAN_GUARDED_BY` and the rest,
checked by clang `-Wthread-safety`) on every guarded member with the lock
order stated where two locks nest; contracts that declare their waits and
thread safety beside each operation (`static constexpr Waits x_waits`,
`ThreadSafety x_safety`) with the wait guard as the runtime check; the
executor rule (a completion is posted to the executor the caller passed,
never called inline, even when the answer is already known); the
contract versioned and async from its first version, a hosted system
reporting the version it was built against and a mismatch refused;
registries keyed by name; a read that finds nothing succeeds with an
empty value and failure means the operation could not happen; every call
returning evidence for anything that happened on more than one node; no
call waiting without a deadline. The habits of Macha's runner (`TestCluster`
and `TestGate` over sleeps, `SteppedTime` over the clock, case names that
state the invariant) as GoogleTest fixtures under `test/`.

Macha's style is Macha's: a port step in `../macha` matches the file it
lands in (`.hpp`, the SPDX line, `name_`, LLVM base at 100 columns) and
changes nothing it does not have to.

### Workflow

- **No preferred node** (the maintainer, 2026-11-23, through the coordinating session). A job takes
  whichever Pi has the cores free now, never queues for one because it holds a warm build tree or
  an earlier build: rsync the tree there and build from scratch. A missing build tool, compiler
  or -dev package is installed there (one core claimed, `nice -n 19 apt-get install -y`, a board
  note naming the package and the Pi). Wait only when no machine has the cores, naming every
  machine (`claim-board wait --any`). The one exception is a job that must run on one machine (a
  service or instance that lives there, or build-1 for TSan with clang 19), said in the claim's
  job text.
- **Two kinds of session.** A *build session* takes one step here, on
  `feature/<step>` off this repository's `develop`, writes the tests from
  the inventory rows and the design first, watches them fail, builds the
  piece, leaves `dannan_tests` and `dagda_tests` green with the counts in
  `COMPLETED.md`. A *port session* takes one port step in `../macha`, on
  `feature/dannan-port-<piece>` off Macha's `develop`, pins this
  repository's tag, swaps the piece, leaves the port gate green with its
  counts in `COMPLETED.md` here and in the "Dannan extraction" section of
  `../macha/TODO/ACTIVE.md`, and deploys to the live nodes when convenient.
- **Report findings before fixing; prove a mechanism before editing.**
  Design questions go to the maintainer with a recommendation. Decisions above are
  not reopened without asking.
- **A port is reviewed as a swap**: the Macha diff removes a file or a
  class and adds a registration or an adapter; a content change beyond
  that is named in its commit, and a port whose diff touches a codec is
  wrong.
- **Every step ends with the inventory updated**: each row it covered
  gains the Dannan or Dagda case that proves it here; each row a port
  touched keeps its Macha case as the port's gate.
- **Nothing is published.** The design is in this folder, and these
  copies are the masters (the maintainer, 2026-11-04). Pushing is a separate,
  explicit request.
- Code lookups in Macha and AthenaSIP go through basemind when it is up
  (all three trees carry `basemind.toml`); rescan after edits.
- The Macha session (another Claude session on this machine, "Macha
  Server") works in `../macha` on the maintainer's Macha asks; tell it before a port
  session touches that tree, and it tells this one.

---

## Parked

Kept in the design or the tree, not on any list:

- **HTTP route registration** (`HttpServer::register_route`, the prefix
  list at `macha/src/service/service.cpp:73`): Macha-internal; wanted only
  when two hosted systems share one listener.
- **A stable C ABI for hosted systems**: not promised; a hosted system is
  rebuilt with Dannan.
- **A UDP lane and UDP punching**: after level 0, when the relay-only
  count on real clusters says it is worth it.
- **The relay as an anonymity property**: it is not one and will not be.
- **A many-tenant public service**: a different trust and placement model.
- **The blind domain role in practice**: specified at step 7, exercised
  when a cloud node is first asked to hold what it cannot read.
