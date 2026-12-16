//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/gzip_form.h"

#include <algorithm>
#include <span>

#include "dannan/contract/completion.h"
#include "dannan/http/caching.h"
#include "dannan/http/head.h"

namespace dannan::http::detail {
namespace {

namespace bhttp = boost::beast::http;

constexpr std::string_view mark = "-gzip-";

bool plain_character(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.'; }

// What a gzip form's tag has after the plain one's: all that decides its bytes beside the body.
std::string tag_end(int level) {
  auto version = encoding::zlib_library_version();
  std::replace_if(version.begin(), version.end(), [](char c) { return !plain_character(c); }, '.');
  return std::string(mark) + version + "-" + std::to_string(level);
}

}  // namespace

Form negotiate(const Request& head, const Compression& compress, uint64_t length, Representation& what) {
  if (what.status != Status::ok || length < compress.least || length > compress.most || what.headers.count(bhttp::field::content_encoding) > 0)
    return Form::only;
  std::string_view given = what.media_type;
  if (given.empty()) given = what.headers[bhttp::field::content_type];
  const auto type = lowered(trimmed(given.substr(0, given.find(';'))));
  if (std::none_of(compress.types.begin(), compress.types.end(), [&](const std::string& named) { return lowered(named) == type; })) return Form::only;

  add_vary(what.headers, "Accept-Encoding");
  std::string accept;
  for (const auto& item : field_values(head, "Accept-Encoding")) accept += item + ",";
  const std::array<std::string, 1> offered{"gzip"};
  if (!choose_encoding(accept, offered)) return Form::plain;
  what.headers.set(bhttp::field::content_encoding, "gzip");
  if (auto& tag = what.validators.etag) tag->insert(tag->size() - (tag->ends_with('"') ? 1 : 0), tag_end(compress.level));
  return Form::gzip;
}

bool is_level(int level) { return level >= 0 && level <= 9; }

std::optional<std::string> plain_tag(std::string_view tag) {
  const auto at = tag.rfind(mark);
  if (at == std::string_view::npos) return std::nullopt;
  // The version, "-", the level's one digit and the quote.
  const auto end = tag.substr(at + mark.size());
  if (end.size() < 4 || end.back() != '"') return std::nullopt;
  const auto level = end[end.size() - 2];
  const auto version = end.substr(0, end.size() - 3);
  if (level < '0' || level > '9' || end[end.size() - 3] != '-' || !std::all_of(version.begin(), version.end(), plain_character)) return std::nullopt;
  return std::string(tag.substr(0, at)) + '"';
}

void GzipForm::add(std::string_view piece) {
  while (!piece.empty()) {
    const auto taken = piece.substr(0, block_bytes - _block.size());
    _block += taken;
    piece.remove_prefix(taken.size());
    if (_block.size() == block_bytes) feed(false);
  }
}

std::string GzipForm::finish() {
  feed(true);
  return std::move(_made);
}

void GzipForm::feed(bool last) {
  std::span<const uint8_t> left(reinterpret_cast<const uint8_t*>(_block.data()), _block.size());
  for (bool more = true; more;) {
    const auto step = _deflater.deflate(left, _out, last);
    left = left.subspan(step.consumed);
    _made.append(reinterpret_cast<const char*>(_out.data()), step.produced);
    more = last ? !step.finished : !left.empty();
  }
  _block.clear();
}

void HeldSource::read(uint64_t offset, size_t room, boost::asio::any_io_executor executor, std::function<void(contract::Outcome<std::string>)> done) {
  using Read = contract::Outcome<std::string>;
  contract::answer_now<Read>(executor, std::move(done), Read::success(_bytes->substr(static_cast<size_t>(offset), room)));
}

}  // namespace dannan::http::detail
