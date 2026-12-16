//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What a resource's bytes are and where they are read from, which Exchange::serve answers from (0.16.0).

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/completion.h"
#include "dannan/export.h"
#include "dannan/http/compression.h"
#include "dannan/http/fields.h"

namespace dannan::storage {
class File;
}

namespace dannan::http {

/// What tells one version of a representation from another (RFC 9110 8.8).
struct DANNAN_API Validators {
  /// The opaque tag, its quotes included: "\"v1\"". None: no ETag is sent.
  std::optional<std::string> etag;
  /// The tag is weak, and is sent W/.
  bool weak = false;
  /// Sent as Last-Modified, to the second. None: not sent.
  std::optional<std::chrono::system_clock::time_point> last_modified;
};

/// A source of a representation's bytes. It is asked for one read at a time.
class DANNAN_API BodySource {
 public:
  virtual ~BodySource() = default;
  /// How many bytes there are. It is the answer's Content-Length, so it does not change while it is served.
  virtual uint64_t length() const = 0;
  /// At most `room` bytes from `offset`: an empty piece only at the end, a fault when it cannot read. `done` is
  /// posted to `executor`, never called inline. The caller keeps the deadline, and drops an answer that comes after it.
  /// Every read is answered in the end, however late: `done` keeps the source, and the connection, until it is let go.
  virtual void read(uint64_t offset, size_t room, boost::asio::any_io_executor executor, std::function<void(contract::Outcome<std::string>)> done) = 0;
};

/// A resource's bytes and what is said of them.
struct DANNAN_API Representation {
  /// Its validators.
  Validators validators;
  /// Its Content-Type. Empty: not sent.
  std::string media_type;
  /// Further fields: Cache-Control, Content-Disposition, Vary, Content-Encoding. An encoded body is its own
  /// representation, with validators and a length of its own.
  Headers headers;
  /// Its bytes.
  std::shared_ptr<BodySource> source;
  /// Another than 200 sends the whole body under that status, as for an error's own page.
  Status status = Status::ok;
};

/// Fields for every answer, whatever its status, such as a host's CORS and Vary. Each takes the place of any of the same name.
class DANNAN_API AnswerFields {
 public:
  /// None.
  AnswerFields() = default;
  /// @throws std::invalid_argument for a field that frames the message or says what its body is, as no one value is true
  ///   of every answer: Content-Length, Content-Type, Content-Encoding, Content-Range, Transfer-Encoding, Trailer, TE,
  ///   Connection, Keep-Alive, Proxy-Connection and Upgrade.
  AnswerFields(Headers fields);
  /// Puts them into `headers`, every one of a name, in place of what it has of that name.
  void put(Headers& headers) const;

 private:
  Headers _fields;
};

/// How a representation is served.
struct DANNAN_API ServeOptions {
  /// The most one read asks for, and so the most a slow client holds in memory.
  size_t piece_bytes = 64 * 1024;
  /// Sent as Retry-After on the 503 given when the source is unavailable, or late, before the head has gone. None: not sent.
  std::optional<std::chrono::seconds> retry_after;
  /// How long one read may take: past it the answer is 503, or, once the head has gone, the connection closes.
  /// The route's handler bound does not run from the first such read until the next request, so this may be the longer; its total does. None: the
  /// handler bound alone holds, which closes the connection.
  std::optional<std::chrono::milliseconds> read_deadline;
  /// Fields on every answer serve() gives, its 405, 500 and 503 included: for a host's CORS and Vary, not for what
  /// describes the body. Representation::headers goes only with the representation.
  AnswerFields always;
  /// The most ranges one request may ask for: past it the answer is whole, as it is when the ranges as asked come to more
  /// bytes than there are. 0: every answer is whole, and no Accept-Ranges is sent.
  size_t most_ranges = 64;
  /// What is sent as gzip to who accepts it: a 200 of a type named, of a length within the bounds and with no Content-Encoding of its own.
  /// Accept-Encoding is then in its Vary, whichever form is sent, and the gzip form has a tag of its own, made from the
  /// representation's: "v1" is "v1-gzip-1.3.1-6", with zlib's version and the level, so one tag is the same bytes from every
  /// node. Preconditions and ranges are of the form sent. The source is read whole before the head goes. A HEAD reads nothing
  /// and, where a GET would be sent gzip, has no Content-Length. A level outside 0 to 9 answers 500 with a WARN.
  Compression compress;
};

/// The bytes of one open file, read on an executor whose threads may block. A busy file is Fault::unavailable, an
/// absent one not_found, a denied one refused, and any other error failed.
class DANNAN_API FileSource final : public BodySource {
 public:
  /// `length` bytes of `file`, read on `blocking`; an empty executor reads on the one each answer is wanted on, which
  /// then waits on the device.
  FileSource(std::unique_ptr<storage::File> file, uint64_t length, boost::asio::any_io_executor blocking);
  uint64_t length() const override { return _length; }
  void read(uint64_t offset, size_t room, boost::asio::any_io_executor executor, std::function<void(contract::Outcome<std::string>)> done) override;

 private:
  // Shared with a read under way, which may outlive the answer.
  const std::shared_ptr<storage::File> _file;
  const uint64_t _length;
  const boost::asio::any_io_executor _blocking;
};

}  // namespace dannan::http
