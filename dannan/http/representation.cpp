//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/representation.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <span>
#include <stdexcept>
#include <utility>

#include "dannan/storage/file_system.h"

namespace dannan::http {
namespace {

contract::Fault fault_of(storage::ErrorClass kind) {
  switch (kind) {
    case storage::ErrorClass::absent:
      return contract::Fault::not_found;
    case storage::ErrorClass::denied:
      return contract::Fault::refused;
    case storage::ErrorClass::busy:
      return contract::Fault::unavailable;
    default:
      return contract::Fault::failed;
  }
}

}  // namespace

AnswerFields::AnswerFields(Headers fields) : _fields(std::move(fields)) {
  using boost::beast::http::field;
  for (const auto& each : _fields) switch (each.name()) {
      case field::content_length:
      case field::content_type:
      case field::content_encoding:
      case field::content_range:
      case field::transfer_encoding:
      case field::trailer:
      case field::te:
      case field::connection:
      case field::keep_alive:
      case field::proxy_connection:
      case field::upgrade:
        throw std::invalid_argument(std::string(each.name_string()) + " is not a field for every answer: it frames one message or describes its body");
      default:
        break;
    }
}

void AnswerFields::put(Headers& headers) const {
  for (const auto& field : _fields) headers.erase(field.name_string());
  for (const auto& field : _fields) headers.insert(field.name_string(), field.value());
}

FileSource::FileSource(std::unique_ptr<storage::File> file, uint64_t length, boost::asio::any_io_executor blocking)
    : _file(std::move(file)), _length(length), _blocking(std::move(blocking)) {}

void FileSource::read(uint64_t offset, size_t room, boost::asio::any_io_executor executor, std::function<void(contract::Outcome<std::string>)> done) {
  const auto on = _blocking ? _blocking : executor;
  boost::asio::post(on, [file = _file, left = _length - std::min(offset, _length), offset, room, executor, done = std::move(done)]() mutable {
    using Read = contract::Outcome<std::string>;
    std::string piece(static_cast<size_t>(std::min<uint64_t>(room, left)), '\0');
    if (piece.empty()) return contract::answer_now<Read>(executor, std::move(done), Read::success());
    const auto read = file->read_at(offset, std::span(reinterpret_cast<uint8_t*>(piece.data()), piece.size()));
    if (!read) return contract::answer_now<Read>(executor, std::move(done), Read::failure(fault_of(read.error().kind), storage::describe(read.error())));
    piece.resize(read.value());
    contract::answer_now<Read>(executor, std::move(done), Read::success(std::move(piece)));
  });
}

}  // namespace dannan::http
