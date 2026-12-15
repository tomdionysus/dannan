# D2: conditional requests in full (accepted with one change, 2026-12-15)

For Aonbharr's D2 (`../aonbharr/TODO/2026-12-06-requests.md`), on D3 (`2026-12-13-d3-body-source.md`). RFC 9110 section 13. Its
acceptance cases are Aonbharr's `rfc9110_cases.h`: the matrix of 243 and the twelve cases of field values.

## Signatures

`dannan/http/conditional.h`:

```cpp
/// What a request's preconditions decide before its method runs (RFC 9110 13.2.2).
enum class Precondition { proceed, not_modified, failed };

/// `current` is the resource as it stands; none: there is no such resource yet, as for an upload that makes it.
/// `now` is the time by the caller's own clock, for the old form of date that gives two digits of a year.
Precondition evaluate(const Request& request, const std::optional<Validators>& current, std::chrono::system_clock::time_point now);

/// A time as a field gives it, to the second: "Sun, 06 Nov 1994 08:49:37 GMT".
std::string http_date(std::chrono::system_clock::time_point at);

/// Any of the three forms RFC 9110 5.6.7 has a recipient accept; none for anything else. A year of two digits
/// that would be more than 50 years after `now` is the latest past year with those digits.
std::optional<std::chrono::system_clock::time_point> parse_http_date(std::string_view text, std::chrono::system_clock::time_point now);
```

`dannan/http/caching.h`, the helpers asked for:

```cpp
struct CacheControl {  // each field given is written; text() is the field's value
  bool no_store, no_cache, is_private, is_public, must_revalidate, no_transform, immutable;
  std::optional<std::chrono::seconds> max_age, s_maxage, stale_while_revalidate, stale_if_error;
  std::string text() const;
};
void add_vary(Headers& headers, std::string_view field);       // once each whatever the case; "*" stands alone
void set_age(Headers& headers, std::chrono::seconds age);      // never below 0
```

Last-Modified is `http_date`. `detail::imf_fixdate` becomes it.

## What it does

- 13.2.2's order: If-Match, else If-Unmodified-Since; then If-None-Match, else If-Modified-Since, the last for GET and HEAD alone.
  False at the first pair is `failed`; false If-None-Match is `not_modified` for GET and HEAD and `failed` for another method.
- If-Match compares strongly: a weak tag, on either side, matches nothing. If-None-Match compares weakly.
- `*` matches any current resource and none that is absent. So `If-None-Match: *` on an upload is "only if new", and any If-Match on an
  absent resource is `failed`.
- A field sent on several lines is one list. A tag may hold a comma. What is not a tag, `*` among tags included, matches nothing:
  a malformed If-Match refuses the change it guarded, the safe side.
- Times compare to the second, as Last-Modified gives them. A date that is not one, or a date field sent twice, is ignored, and so is a date condition
  when the resource has no time.
- `serve()` evaluates when the status is 200, before its source is read, with the server's injected wall clock. 304 has ETag, the representation's headers and `always`,
  no Content-Type and no Content-Length, and Last-Modified only when there is no ETag (RFC 9110 15.4.5). 412 is a refusal, with `always` and
  the representation's Vary.
- StaticSite's own If-None-Match code goes; it gains the rest.

## Choices, as the coordinating session ruled (2026-12-15)

1. **`evaluate` takes an optional**, where Aonbharr asked for `const Validators&`. A `Validators` still passes as it is. Without it an upload to
   a new name cannot be judged: `If-None-Match: *` would always fail.
   Accepted.
2. **The RFC's rule for a two-digit year, judged against now.** The note had proposed the resource's own time instead, to need no clock; refused.
   `evaluate` takes `now` as a plain argument from the host's injected clock, so it is still a pure function.
3. **412 does not carry Content-Encoding**, where D3's accepted note says it does: the refusal's own body is plain, so a client told it
   is gzip would fail to read it. Vary stays. Accepted, and D3's note is
   corrected.

## Tests (red first)

1. The matrix: every combination of the four fields, absent, true and false, for GET, HEAD and PUT (243), against 13.2.2 transcribed.
2. Each case of field values in `rfc9110_cases.h`, bound here by the same values.
3. An absent resource: `*` and a tag, in If-Match and If-None-Match; the dates ignored.
4. Tags: several lines, a comma inside a tag, a weak current tag under each comparison, no current tag, an empty field, malformed lists.
5. Dates: the three forms; every way each can be malformed (the wrong weekday is accepted, as it carries nothing); a leap second; a day
   its month has not; a field given twice; a time of fractions of a second; no time; the two-digit year on both sides of 50, with `now` stepped
   across a century's end.
6. `serve()`: 304 on GET and HEAD with its fields and nothing read; 412 with Vary and without Content-Encoding; `always` on both; a
   status other than 200 unconditioned; the connection serves on after each.
7. StaticSite: its present tests, then If-Match. It sends no Last-Modified today, and that does not change.
8. The helpers: each directive, none, all; Vary added twice, in another case, and with `*`; an age below 0.
9. A fuzz target over the date and the tag parsers: no crash, and a date written by `http_date` reads back as itself.

## Settled while building (2026-12-15)

- `ServerOptions::wall` is optional: without it `serve()` ignores a date in the two-digit form, and the answer is whole. `detail::evaluate` takes the
  time as an optional for that one caller; the public `evaluate` always takes it.
- A two-digit year is the latest that puts the date no more than 50 years after now, so one just ahead of a century's end is read as such.
- The day's name must be one, and is not checked against the date. A leap second is the second after. A date past what the clock's type holds is the
  nearest it does. A date field sent twice is ignored.
- `*` counts only when it is the field's one item. A malformed item is passed over to the next comma, and hides no tag beside it.
- CONNECT, OPTIONS and TRACE have no preconditions (RFC 9110 13.2.1).
- A 412 has the representation's Vary as one line, and nothing else of its headers.
- A 204 and a 304 are written with no Content-Length, whoever answers them.
- StaticSite evaluates once more before it opens a file, so a request that stops opens none. It has no Last-Modified, so needs no clock.
