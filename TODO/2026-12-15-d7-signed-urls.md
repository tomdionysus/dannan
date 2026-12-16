# D7: signed, expiring URLs (design, 2026-12-15, accepted 2026-12-16)

Aonbharr's ask D7 (`../aonbharr/TODO/2026-12-06-requests.md`), in 0.16.0. On the `Mac` port; the key is the caller's, as a rule from
`Identity::derive_key(label)`, which is the same on every node, so one node's URL is good at another.

## What is added

```cpp
// http/signed_url.h
struct UrlGrant {
  Verb method = Verb::get;                       // a GET's is good for HEAD too
  std::string path;                              // as it is sent, percent-encoded; with `prefix`, all under it
  bool prefix = false;
  int64_t expires_unix_s = 0;                    // good before this second
  std::optional<boost::asio::ip::address> client;
  std::multimap<std::string, std::string> query; // the parameters the URL has beside the signature's own
  bool open_query = false;                       // true: the client may add others
};
struct UrlKeys { crypto::Secret current; std::vector<crypto::Secret> accepted; };   // signs with the first, takes any

class UrlSigner {
 public:
  UrlSigner(const crypto::Mac& mac, UrlKeys keys, const contract::WallClock& wall);
  std::string sign(const UrlGrant& grant) const;                   // the whole query, the grant's own parameters included
  contract::Outcome<UrlGrant> check(const Exchange& exchange) const;  // refused, and why, for the log
};
```

## Rules

1. The MAC is over a label with a version ("dannan/http/url/1") and every field of the grant, each with its length before it, so that no two grants give the
   same bytes. Anything not covered is refused or stated, never passed over.
2. The path is compared by its segments, each decoded: `/a%2Fb` is not `/a/b`, which `Exchange::path()` cannot tell apart, and `%41` is `A`.
3. A prefix is whole segments: `/a/b` covers `/a/b` and `/a/b/c`, not `/a/bc`. Under a prefix a `.` or `..` segment, encoded or not, is refused: a
   handler that resolves it would leave the prefix.
4. The query is covered: a parameter neither granted nor the signature's own is refused, unless `open_query`, which is signed too. A handler may give meaning to a
   parameter (a file's name, a version), and a URL is signed for what it means. Any parameter sent twice where it was granted once is refused.
5. The signature's parameters: `dn-expires`, `dn-prefix` (the prefix, when there is one), `dn-client=1` (the address is not written in the URL, only that one
   is bound), `dn-open=1`, `dn-sig` (base64url, whole). `sign()` refuses a grant that has one of these names itself.
6. The MAC is checked first, by `Mac::verify`, against each key; only then the expiry, the method and the client, so that a forged URL is told nothing but that it
   is forged. At its second the URL has expired.
7. The client is `Exchange::client()`: behind a proxy it is right only where `trusted_proxies` names the proxy. An IPv4 address in its IPv6 form is the same one.
8. Rotation: the new key is `current`, the old one in `accepted` until the last URL signed with it has expired. `UrlSigner` is remade, and holds no window itself.
9. It never logs a URL, and the reason `check()` gives has no part of one. The docs say that a signed URL in an access log or a Referer is a key until it expires.

## Ruled (the coordinating session, 2026-12-16)

Accepted as proposed, the signatures and the covered query with `open_query` signed itself, and with these, which win over the text above:

- The MAC is HMAC-SHA3-256 or KMAC256, and a key is 256 bits or more; a shorter one is refused. The comparison is in constant time.
- The expiry is judged against a `now` that the host passes to `check()`, from its own clock, as `evaluate()` has it. `UrlSigner` takes no clock.
- Each reason for a refusal has a test of its own.

## Settled while building (2026-12-16)

- `dn-open` holds the names that are signed, not `1`: with an open query `check()` must tell them from what the client added. A name there
  covers every parameter sent under it, so one repeated is refused.
- The method is not written in the URL, as the client is not: a wrong one of either gives another MAC, and is told as a signature that does not match. Rule 6's
  order is then the MAC, the path under the prefix, the expiry.
- The reasons have kinds a program can tell apart: `invalid` for no signature or one that cannot be read, `refused` for one that does not match or a path outside its
  prefix, `timed_out` for an expired one, with what it granted beside it.
- A prefix's last `/` counts for nothing: `/a/b/` is `/a/b`. The `.` and `..` of rule 3 are looked for behind a `%2F` too, as `Exchange::path()` decodes it.
- `check()` is also given a request's head and an address, which is what the tests and the fuzz target call.
- `UrlSigner` refuses a MAC that is not HMAC-SHA3-256, as it is made. There is no KMAC256 adapter.

## Changed from the ask

- `check()` gives an `Outcome`, not an optional: a caller answers an expired URL otherwise than a forged one, and an operator needs to know which.
- The keys are several, as the ask's own test of rotation needs. `query` and `open_query` are new (rule 4). The client is an address, not text.

## Tests, each seen red first

1. Signed at one signer, good at another with the same key; expiry on a stepped wall clock, the second before and at it.
2. Each field changed alone in the URL is refused: method, path, prefix, expiry, client, a granted parameter's value, one added, one repeated, one taken away.
3. GET's for HEAD, and not for POST; POST's for POST alone.
4. The segments of rules 2 and 3 by table.
5. Two grants whose fields, run together, are the same text have different signatures.
6. The old key accepted, refused once it is out; the new one signs.
7. The order of rule 6: a forged and expired URL is told as forged.
8. `sign()` refuses an empty path, one that does not begin with `/`, and the signature's own names.

A fuzz target over `check()` on any target: no throw, and nothing not signed is ever granted.
