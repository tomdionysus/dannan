# D3: a body source the core answers from (design note, 2026-12-13)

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
  Headers headers;                     // extra fields (Cache-Control, Content-Disposition): sent on 200, 206 and 304
  std::shared_ptr<BodySource> source;
};
struct ServeOptions {
  size_t piece_bytes = 64 * 1024;     // the most one read asks for, and so the most a slow client holds
  size_t most_ranges = 64;             // D1: more is answered whole (Aonbharr passes 16)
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
- HEAD: the same head, and nothing is read from the source.
- Any other method: serve() is for GET and HEAD. Another method is answered 405 with Allow: GET, HEAD, and logged as
  the caller's mistake.
- A fault before the head is sent: 503 for `unavailable`, 500 for any other, with the fault's reason logged. A fault
  after the head: the connection is aborted, as for any streamed answer cut short. The client sees a short body and
  never a wrong one.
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

## Cost

Five days, as sent.

## Open points (for the coordinating session to settle or pass to Aonbharr)

1. The piece is a std::string, not Bytes, for the reason above. Recommended.
2. Another method is answered 405 rather than refused at compile time or thrown. Recommended, since a route
   registered for GET may be reached by HEAD's fallback.
