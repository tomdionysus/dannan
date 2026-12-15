# D3: a body source the core answers from (design note, 2026-12-13; revised 2026-12-14)

Accepted by the coordinating session (2026-12-14) with the std::string piece and 405 with Allow; Aonbharr read it
(a24b7c82), found the signatures fit its binding test, and asked four additions, accepted and folded in below (status,
Content-Encoding and Vary, Retry-After, the read deadline).

Aonbharr's request D3 (`../aonbharr/TODO/2026-12-06-requests.md`), first of the D-list in the order the coordinating
session ruled. D2 (conditionals) and D1 (ranges) are built on it, and its acceptance cases are Aonbharr's
`aonbharr/test/fixtures/rfc9110_cases.h`. This note fixes the signatures the binding test runs those cases through.

## What exists

`Exchange` answers whole (`respond`) or streamed (`begin`, `write` one piece at a time, `end`), with backpressure
through `write`'s ready. `StaticSite` streams a large file in `piece_bytes` pieces, sets ETag, and answers
If-None-Match with 304 (static_site.h:88). `storage::File` reads synchronously (`read_at`). Nothing parses an HTTP-date.

## Signatures (dannan/http/representation.h)

```cpp
namespace dannan::http {
struct Validators {
  std::optional<std::string> etag;  // the opaque tag, quotes included: "\"v1\""
  bool weak = false;
  std::optional<std::chrono::system_clock::time_point> last_modified;
};
// A source of a representation's bytes. One read outstanding at a time; done posted to `executor`, never inline.
class BodySource {
 public:
  virtual ~BodySource() = default;
  virtual uint64_t length() const = 0;
  // At most `room` bytes from `offset`; an empty piece only at the end, a fault when it cannot read.
  virtual void read(uint64_t offset, size_t room, boost::asio::any_io_executor executor,
                    std::function<void(contract::Outcome<std::string>)> done) = 0;
};
struct Representation {
  Validators validators;
  std::string media_type;
  Headers headers;                     // extra fields (Cache-Control, Content-Disposition, Vary, Content-Encoding)
  std::shared_ptr<BodySource> source;
  Status status = Status::ok;          // another: a file's bytes under another status (error_page, an SPA fallback)
};
struct ServeOptions {
  size_t piece_bytes = 64 * 1024;     // the most one read asks for, and so the most a slow client holds
  size_t most_ranges = 64;             // D1: more is answered whole (Aonbharr passes 16)
  // Sent as Retry-After on the 503 that an unavailable fault, or a read past read_deadline, before the head
  // gives; none: no Retry-After.
  std::optional<std::chrono::seconds> retry_after;
  // How long one read may take: past it, before the head 503, after it aborted as a fault mid-body; none: the route's idle
  // deadline. serve() never relies on the source's own deadline.
  std::optional<std::chrono::milliseconds> read_deadline;
};
// A BodySource over one open file, read on `blocking` (an executor whose threads may block), done posted
// to the read's own executor.
class FileSource final : public BodySource {
 public:
  FileSource(std::unique_ptr<storage::File> file, uint64_t length, boost::asio::any_io_executor blocking);
};
// On Exchange:
void serve(Representation representation, ServeOptions options = {});
}
```

The piece is a `std::string`, the type `Exchange::write` takes, so a piece reaches the socket without a copy. This
refines Dannan's earlier answer, `Outcome<Bytes>`: the http module has no Bytes type, and every one of its pieces is
already a string.

The caller opens the file through its `storage::FileSystem` and hands FileSource the open file; nothing in http opens
a file. The root supplies `blocking`, so no thread is made here.

## What serve() does in D3

- GET: 200, with Content-Length = length(), Content-Type, ETag (W/ when weak), Last-Modified as an IMF-fixdate,
  Accept-Ranges: bytes, and the representation's headers. Then the bytes are read in pieces of at most piece_bytes,
  each written before the next is read. So a slow client holds one piece, and the route's idle deadline governs as
  for any streamed answer.
- HEAD: the same head, and nothing is read from the source, whatever the status.
- A status other than 200 (Representation::status): the head and the whole body under that status. Range and the D2
  conditionals do not apply to it, as nginx's error_page and try_files serve a file's bytes.
- Content-Encoding and Vary: D1 and D2 take the encoded bytes as the representation, so an ETag and a range are per
  variant. Vary and Content-Encoding given in the headers go out on 200, 206 and 304, and Vary alone on 412 (corrected 2026-12-15: a
  412's own body is plain, so a client told it is gzip could not read it), and serve() keeps Vary on
  304 (RFC 9110 15.4.5). The other headers go out on 200, 206 and 304.
- Any other method: serve() is for GET and HEAD. Another method is answered 405 with Allow: GET, HEAD, and logged as
  the caller's mistake.
- A fault before the head is sent: 503 for `unavailable`, with Retry-After when ServeOptions::retry_after is set,
  500 for any other, with the fault's reason logged. A fault
  after the head: the connection is aborted, as for any streamed answer cut short. The client sees a short body and
  never a wrong one.
- A read that does not complete within the read deadline ends the answer: before the head 503 `unavailable` (a slow store is a passing condition), with Retry-After when
  retry_after is set; after it
  aborted as a fault mid-body, logged WARN naming the path. A completion that comes later is dropped.
- A source that ends early (an empty piece before length()) or reads past it: aborted the same way, logged WARN
  naming the path. A length that changed under the server is never sent as if whole.
- D2 adds `evaluate()` and 304 and 412 in front of this. D1 adds Range, If-Range, 206, 416 and multipart/byteranges.
  Each is a stage before the body loop, so D3's loop is the one all three use.
- StaticSite moves onto serve(): its cached files become an in-memory BodySource, and its large files a FileSource.
  Its own If-None-Match code goes when D2 lands.

## Tests (red first)

1. GET 200 head and body through a fake source; HEAD has the same head and makes no read.
2. A slow client: with the writes held back, the source has at most one read outstanding and one piece held.
3. A fault before the head (unavailable gives 503, any other fault 500); a fault mid-body aborts the connection.
4. A short source and a long source abort, logged.
5. A zero-length representation gives 200 with Content-Length: 0 and makes no read.
6. A weak ETag is sent W/; Last-Modified is an IMF-fixdate.
7. Another method gives 405 with Allow.
8. FileSource reads a real file on `blocking`, posts done to the read's executor, and reports a storage fault.
9. StaticSite's existing tests still pass on serve().
10. Binding: the 200 and HEAD cases of rfc9110_cases.h. The rest bind as D2 and D1 land.
11. A status other than 200 sends the body under it; HEAD under it reads nothing; D2 and D1 leave it alone as they land.
12. Vary and Content-Encoding from the headers go out on 200 (and on 206 and 304 as D1 and D2 land), and Vary alone on 412.
13. An unavailable fault before the head with retry_after set gives 503 with Retry-After; unset, none.
14. A read that never completes: before the head 503 (with Retry-After when retry_after is set), mid-body aborted, both at the read deadline on injected time;
    with none set, the route's idle deadline governs; the late completion is dropped.

## Settled (2026-12-14)

1. The piece is a std::string, not Bytes, for the reason above.
2. Another method is answered 405 with Allow, since a route registered for GET may be reached by HEAD's fallback.
3. Aonbharr's four additions: the status, Content-Encoding and Vary, Retry-After, the read deadline.

## Settled while building (2026-12-15)

Dannan's own choices, where the note was silent or two of its rules met; none changes a signature Aonbharr binds to.

1. **The read deadline holds the handler bound off.** A read under `read_deadline` has nothing pending on the wire, so the route's
   handler bound (30 s unless set) would close the connection first and a longer deadline would never give its 503. The handler
   bound does not run from the first such read until the connection's next request: between reads only writes are waited on, which
   the wire bound covers, and setting it back after each read gained nothing. The route's total runs throughout.
2. **`ServeOptions::always`**: fields on every answer `serve()` gives, its 405, 500 and 503 included, in place of any of the same name.
   `StaticSite::answer(exchange, path, extra)` promises its extra fields whatever the status, and `Representation::headers` goes only with the
   representation, so a host's CORS fields would be missing from a refusal. Accepted by the coordinating session with a bound (2026-12-15): it
   refuses, when it is made, a field that would break the framing or lie about the body: Content-Length, Transfer-Encoding, Connection
   and the other hop-by-hop fields, Content-Encoding and Content-Type. It is for fields such as CORS and Vary.
   Built as `http::AnswerFields`, which also refuses Content-Range and is the type of `StaticSite::answer`'s extra fields.
3. **A source that ends early, or gives more than was asked, on its first read** is answered 500: nothing has been promised yet. After the
   head it closes the connection, as the note says.
4. **An empty `blocking` executor** in `FileSource` reads on the executor the answer is wanted on, as StaticSite does today, so StaticSite needs no new
   argument to move onto `serve()`.
5. **Accept-Ranges goes out on 200 alone**, since ranges do not apply to another status.
   `FileSource` tells a busy file as `unavailable` (503), an absent one `not_found`, a denied one `refused` and any other error `failed` (each 500).
