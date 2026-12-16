# D5: compression negotiation (design, 2026-12-15, accepted 2026-12-16)

Aonbharr's ask D5 (`../aonbharr/TODO/2026-12-06-requests.md`), in 0.16.0. Built on D3's `serve()`, D2's `evaluate()` and D1's ranges. RFC 9110 12.5.3,
8.4, 8.8.3; RFC 1952. No new dependency: `encoding::Deflater` is there.

## What is added

```cpp
// http/compression.h
// The coding of `offered`, in the server's order of preference, that Accept-Encoding allows best; none: no coding.
std::optional<std::string> choose_encoding(std::string_view accept, std::span<const std::string> offered);

struct Compression {
  std::set<std::string> types;        // media types, without parameters; empty (the default): nothing is compressed
  uint64_t least = 1024;              // a shorter body is sent as it is
  uint64_t most = 1024 * 1024;        // and so is a longer one, as the gzip form is held whole
  int level = 6;
};
// ServeOptions
Compression compress;
```

## Rules

1. Off unless the caller names types. Compressing a secret beside what a client put there, over TLS, tells the secret by its length (BREACH); only the caller
   knows which answers have neither. The docs say so beside the option.
2. `choose_encoding`: q-values to three places; `*` is every coding not named; q=0 is never; `x-gzip` is gzip; compared without regard to case. The
   highest q wins, a tie goes to the server's order. `identity` wins only if it is named with a higher q. An empty field, one that is not valid, and none
   at all: no coding. Where identity is refused too, still no coding: 12.5.3 asks for 415 or lets it be sent, and a body is of more use.
3. A representation is compressed when it is answered 200 to GET or HEAD, its type is named, its length is within the bounds, and it has no Content-Encoding.
4. Whenever only the request decides it, `Vary: Accept-Encoding` is added, whether or not the answer is compressed, on the 200, 206, 304, 412 and 416.
5. The coding is chosen before the preconditions and the range are looked at, since both are about the representation chosen (13.1, 14.2).
6. The gzip form has a tag of its own, made from the caller's: `"v1"` is `"v1-gzip-<zlib's version>-<level>"`, and weak if the caller's is. A strong tag
   promises the same bytes, and two nodes of a cluster may have different zlibs; with the version and the level in it, and zlib fed the same fixed
   pieces however the source answers its reads, the same tag is the same bytes. Last-Modified is kept, but If-Range by date does not stand for a gzip form.
7. `serve()` needs the length before the head, so the gzip form is made whole first: the source is read by `piece_bytes` under `read_deadline`, each piece
   compressed on the connection's strand, other connections' work going on between them. A fault then is always before the head: 500 or 503. A range is then
   cut from the bytes made, as D1 does from any representation with a Content-Encoding (one range 206, several whole).
8. HEAD compresses nothing: it has the GET's fields but Content-Length, which 9.3.2 lets it leave out.
9. `StaticSiteOptions::compress`, the same struct. A site keeps the gzip form of a small file in its cache, counted in `cache_bytes`, so a range or a second
   request does not compress again.

## Ruled (the coordinating session, 2026-12-16)

- **If-Match on a write.** A client that read the gzip form has its tag, and sends it in If-Match on a PUT. The handler's `evaluate()` has the plain tag, so
  every such write would be 412. So for a method other than GET and HEAD, `evaluate()` takes the gzip suffix off a tag in the request before it compares, as
  both forms are of the same version: only Dannan's own suffix, and what is left matches only where it is the current plain tag exactly. The other way was a
  function the handler calls; it would be forgotten.
- **`most` at 1 MiB.** It is memory held for each such answer under way. A caller raises it. Accepted, with the rest of the defaults: off unless types are
  named, 1 KiB at least. The docs warn against compressing an answer that has a secret beside what a client sent.

## Settled while building (2026-12-16)

- `AnswerFields always` puts its own Vary in place of the representation's, so Accept-Encoding is added after it: what decides the answer is always named.
- The source is fed to zlib in fixed blocks, filled from however it answers, so rule 6's "same bytes" does not rest on zlib hiding the joins.
- `evaluate()` takes off `-gzip-<version>-<level>` whatever the version is, as another node may have made the form. It is taken off once, and only
  after the tag as sent has matched nothing.
- A level outside 0 to 9 is the caller's mistake: `StaticSite` throws as it is made, and `serve()`, which has no way to throw to its caller, answers 500 with a warning.
- A site's gzip form has its own key in the cache, one no file's name can be, and goes when the file's size or time changes, as the plain form does.
- Only the five statuses of rule 4 name Accept-Encoding in Vary. A 500, 503 or 405 does not: the request's fields had no part in it.
- A HEAD of the gzip form has no length to say, so `Exchange::begin()` no longer sends a HEAD as chunked, for any caller.
- zlib's version is `encoding::zlib_library_version()`: zlib's own header has a macro named `zlib_version`.

## Tests, each seen red first

1. `choose_encoding` by table: each line of rule 2, and 12.5.3's own examples.
2. `serve()`: gzip to who asks, and inflated it is the source's bytes; plain to who does not; each bound at it and one past it; a type with parameters;
   a representation already encoded; a 404's page.
3. Vary on all five statuses, added to the caller's and not repeated.
4. The tag: 304 for the gzip form's to a gzip request alone; If-Match both ways; weak kept weak. A PUT with the
   gzip form's tag goes ahead; one with a stale gzip tag is 412.
5. The same bytes whatever sizes the source answers in, and whatever `piece_bytes` is.
6. A range of the gzip form is a range of the bytes a 200 sends; several are whole.
7. A fault in the last read is a 500 with no part of a body; a read past its deadline a 503.
8. HEAD reads nothing.
9. StaticSite: the second request reads no file and compresses nothing; a changed file is compressed anew; the cache's bound counts both forms.

A fuzz target over `choose_encoding`: no throw, and what it gives is one of those offered.
