//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/carried_stream.h"

#include <algorithm>
#include <boost/asio/buffer.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/string.hpp>
#include <utility>

namespace dannan::http::detail {

namespace asio = boost::asio;
using contract::Fault;

namespace {

constexpr size_t max_piece = 64 * 1024;

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

// What the caller holds: its going closes the connection, while the state lives on until the last
// operation has ended.
class Handle final : public UpgradedStream {
 public:
  explicit Handle(std::shared_ptr<CarriedStream> carried) : _carried(std::move(carried)) {}
  ~Handle() override { _carried->close(); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;

  void read(size_t max, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<std::string>)> done) override {
    _carried->read(max, deadline, std::move(done));
  }
  void write(std::string bytes, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<>)> done) override {
    _carried->write(std::move(bytes), deadline, std::move(done));
  }
  void close() override { _carried->close(); }
  void abort() override { _carried->abort(); }
  const std::string& protocol() const noexcept override { return _carried->protocol(); }

 private:
  const std::shared_ptr<CarriedStream> _carried;
};

}  // namespace

std::vector<std::string> list_items(std::string_view list) {
  std::vector<std::string> out;
  for (;;) {
    const auto comma = list.find(',');
    out.emplace_back(trimmed(list.substr(0, comma)));
    if (comma == std::string_view::npos) return out;
    list.remove_prefix(comma + 1);
  }
}

std::vector<std::string> field_values(const Headers& headers, std::string_view name) {
  std::vector<std::string> out;
  const auto range = headers.equal_range(name);
  for (auto field = range.first; field != range.second; ++field)
    for (auto& item : list_items(field->value())) out.push_back(std::move(item));
  return out;
}

bool names(const std::vector<std::string>& values, std::string_view name) {
  return std::any_of(values.begin(), values.end(), [name](const std::string& value) { return boost::beast::iequals(value, name); });
}

CarriedStream::CarriedStream(std::shared_ptr<listen::Stream> stream, const contract::TimeSource& time, asio::any_io_executor caller, std::string protocol,
                             std::string held, std::shared_ptr<void> keeps)
    : _stream(std::move(stream)),
      _strand(_stream->get_executor()),
      _time(time),
      _caller(std::move(caller)),
      _protocol(std::move(protocol)),
      _held(std::move(held)),
      _keeps(std::move(keeps)) {}

std::shared_ptr<UpgradedStream> CarriedStream::open() {
  _stream->when_finished([weak = weak_from_this()] {
    if (const auto self = weak.lock()) self->finished();
  });
  return std::make_shared<Handle>(shared_from_this());
}

void CarriedStream::end(std::string why) {
  asio::dispatch(_strand, [self = shared_from_this(), why = std::move(why)] {
    // Closed by its holder already: a write it waits for has its own deadline.
    if (self->_over) return;
    if (self->_writing) return self->fail(why);
    self->over(Fault::unavailable, why);
    self->_stream->close();
  });
}

void CarriedStream::read(size_t max, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<std::string>)> done) {
  asio::post(_strand, [self = shared_from_this(), max, deadline, done = std::move(done)]() mutable {
    using Out = contract::Outcome<std::string>;
    const auto now = [&](Out out) { contract::answer_now<Out>(self->_caller, std::move(done), std::move(out)); };
    if (max == 0) return now(Out::failure(Fault::invalid, "a read asks for at least one byte"));
    if (self->_over) return now(Out::failure(self->_over->fault, self->_over->why));
    if (self->_reading) return now(Out::failure(Fault::refused, "a read is under way"));
    if (!self->_held.empty()) return now(Out::success(self->take(max)));
    if (self->_peer_ended) return now(Out::success({}));
    const auto turn = ++self->_read_turn;
    self->_reading = Reading{max, std::move(done),
                             contract::TimeWait::start(self->_strand, self->_time, self->_time.now() + deadline, [weak = self->weak_from_this(), turn] {
                               const auto late = weak.lock();
                               if (late && late->_reading && late->_read_turn == turn)
                                 late->tell_read(Out::failure(Fault::timed_out, "nothing came before the deadline"));
                             })};
    self->fetch(max);
  });
}

void CarriedStream::write(std::string bytes, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<>)> done) {
  asio::post(_strand, [self = shared_from_this(), bytes = std::make_shared<std::string>(std::move(bytes)), deadline, done = std::move(done)]() mutable {
    using Out = contract::Outcome<>;
    const auto now = [&](Out out) { contract::answer_now<Out>(self->_caller, std::move(done), std::move(out)); };
    if (self->_over) return now(Out::failure(self->_over->fault, self->_over->why));
    if (self->_writing) return now(Out::failure(Fault::refused, "a write is under way"));
    if (bytes->empty()) return now(Out::success());
    const auto turn = ++self->_write_turn;
    self->_writing =
        Writing{std::move(done), contract::TimeWait::start(self->_strand, self->_time, self->_time.now() + deadline, [weak = self->weak_from_this(), turn] {
                  const auto late = weak.lock();
                  if (!late || !late->_writing || late->_write_turn != turn) return;
                  late->tell_write(Out::failure(Fault::timed_out, "the bytes were not all taken before the deadline"));
                  late->fail("a write missed its deadline");
                })};
    asio::async_write(*self->_stream, asio::buffer(*bytes), [self, bytes, turn](boost::system::error_code error, size_t) { self->written(turn, error); });
  });
}

void CarriedStream::close() {
  asio::post(_strand, [self = shared_from_this()] {
    if (self->_over) return;
    self->over(Fault::cancelled, "the stream was closed");
    // A write under way goes first: written() closes after it.
    if (!self->_writing) self->_stream->close();
  });
}

void CarriedStream::abort() {
  asio::post(_strand, [self = shared_from_this()] {
    self->over(Fault::cancelled, "the stream was aborted");
    self->tell_write(contract::Outcome<>::failure(Fault::cancelled, "the stream was aborted"));
    self->_stream->abort();
  });
}

void CarriedStream::fetch(size_t max) {
  if (_fetching) return;
  _fetching = true;
  _piece.resize(std::min(max, max_piece));
  _stream->async_read_some(asio::buffer(_piece), [self = shared_from_this()](boost::system::error_code error, size_t size) { self->fetched(error, size); });
}

void CarriedStream::fetched(boost::system::error_code error, size_t size) {
  _fetching = false;
  _held.append(_piece, 0, size);
  if (error == asio::error::eof)
    _peer_ended = true;
  else if (error && !_over)
    return fail("the connection failed: " + error.message());
  if (!_reading) return;
  if (!_held.empty() || _peer_ended) return tell_read(contract::Outcome<std::string>::success(take(_reading->max)));
  fetch(_reading->max);
}

void CarriedStream::written(uint64_t turn, boost::system::error_code error) {
  if (!_writing || _write_turn != turn) return;
  if (error) return fail("the connection failed: " + error.message());
  tell_write(contract::Outcome<>::success());
  if (_over) _stream->close();
}

void CarriedStream::tell_read(contract::Outcome<std::string> out) {
  if (!_reading) return;
  _reading->wait->cancel();
  contract::answer_now<contract::Outcome<std::string>>(_caller, std::move(_reading->done), std::move(out));
  _reading.reset();
}

void CarriedStream::tell_write(contract::Outcome<> out) {
  if (!_writing) return;
  _writing->wait->cancel();
  contract::answer_now<contract::Outcome<>>(_caller, std::move(_writing->done), std::move(out));
  _writing.reset();
}

void CarriedStream::over(Fault fault, const std::string& why) {
  if (!_over) _over = Over{fault, why};
  tell_read(contract::Outcome<std::string>::failure(_over->fault, _over->why));
}

void CarriedStream::fail(const std::string& why) {
  over(Fault::unavailable, why);
  tell_write(contract::Outcome<>::failure(Fault::unavailable, why));
  _stream->abort();
}

void CarriedStream::finished() {
  over(Fault::unavailable, "the connection has ended");
  tell_write(contract::Outcome<>::failure(Fault::unavailable, "the connection has ended"));
  _keeps.reset();
}

std::string CarriedStream::take(size_t max) {
  auto out = _held.substr(0, max);
  _held.erase(0, out.size());
  return out;
}

}  // namespace dannan::http::detail
