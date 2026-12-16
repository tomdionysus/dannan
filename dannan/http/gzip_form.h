//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Internal to the HTTP server: which form of a representation a request is answered in, and the making of its gzip form.
// Not installed, and not exported from the library.

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/encoding/zlib.h"
#include "dannan/http/compression.h"
#include "dannan/http/fields.h"
#include "dannan/http/representation.h"

namespace dannan::http::detail {

// The form a request is answered in.
enum class Form {
  // The only one there is: no request could have had another.
  only,
  // As it is, where another request would have had gzip.
  plain,
  gzip,
};

// Chooses the form of `what`, whose body is `length` bytes, and makes what is said of it true of that form: Vary where there was a
// choice, and for gzip the Content-Encoding and the tag. The body itself is left to the caller.
Form negotiate(const Request& head, const Compression& compress, uint64_t length, Representation& what);

// Whether zlib has such a level.
bool is_level(int level);

// The tag without the end negotiate() gives one for its gzip form, whichever node's zlib made it; none if it has no such end.
std::optional<std::string> plain_tag(std::string_view tag);

// Makes one gzip stream. zlib is given blocks of one size whatever the pieces that came, so that the same body is always the same bytes.
class GzipForm {
 public:
  explicit GzipForm(int level) : _deflater(level, encoding::Framing::gzip) {}
  void add(std::string_view piece);
  // The whole stream, after the last piece.
  std::string finish();

 private:
  static constexpr size_t block_bytes = 32 * 1024;

  void feed(bool last);

  encoding::Deflater _deflater;
  std::string _block;
  std::array<uint8_t, block_bytes> _out{};
  std::string _made;
};

// Bytes already in memory, shared with whoever else holds them.
class HeldSource final : public BodySource {
 public:
  explicit HeldSource(std::shared_ptr<const std::string> bytes) : _bytes(std::move(bytes)) {}
  uint64_t length() const override { return _bytes->size(); }
  void read(uint64_t offset, size_t room, boost::asio::any_io_executor executor, std::function<void(contract::Outcome<std::string>)> done) override;

 private:
  const std::shared_ptr<const std::string> _bytes;
};

}  // namespace dannan::http::detail
