//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A representation answered from a body source (0.16.0; TODO/2026-12-13-d3-body-source.md, whose numbered tests these
// are): the head and its validators, one piece at a time, a fault before the head answered and one after it an abort,
// the read deadline on stepped time, the fields every answer carries, and the source over an open file.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "dannan/http/head.h"
#include "dannan/http/representation.h"
#include "dannan/http/server.h"
#include "dannan/listen/listener.h"
#include "dannan/listen/memory.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::http {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;
using contract::Fault;
using Read = contract::Outcome<std::string>;
using Done = std::function<void(Read)>;

std::string pattern(size_t size) {
  std::string out(size, '\0');
  for (size_t i = 0; i < size; ++i) out[i] = static_cast<char>('a' + i % 26);
  return out;
}

// Bytes in memory that count how they are asked for. A script answers a read in their place: it returns true when it
// has, or holds `done` to answer later.
class ScriptedSource final : public BodySource {
 public:
  using Script = std::function<bool(uint64_t offset, size_t room, const asio::any_io_executor& executor, const Done& done)>;

  explicit ScriptedSource(std::string bytes, Script script = {}) : _bytes(std::move(bytes)), _script(std::move(script)) {}

  uint64_t length() const override { return _bytes.size(); }

  void read(uint64_t offset, size_t room, asio::any_io_executor executor, Done done) override {
    const Done counted = [this, done = std::move(done)](Read got) {
      _outstanding.fetch_sub(1);
      done(std::move(got));
    };
    if (_outstanding.fetch_add(1) > 0) _overlapped = true;
    {
      std::lock_guard lock(_mutex);
      _rooms.push_back(room);
      _offsets.push_back(offset);
    }
    _asked.notify_all();
    if (_script && _script(offset, room, executor, counted)) return;
    contract::answer_now<Read>(executor, counted, Read::success(_bytes.substr(offset, room)));
  }

  std::vector<size_t> rooms() const {
    std::lock_guard lock(_mutex);
    return _rooms;
  }
  // Each read as where it began and where it was to stop.
  std::vector<std::pair<uint64_t, uint64_t>> spans() const {
    std::lock_guard lock(_mutex);
    std::vector<std::pair<uint64_t, uint64_t>> out;
    for (size_t i = 0; i < _rooms.size(); ++i) out.emplace_back(_offsets[i], _offsets[i] + _rooms[i]);
    return out;
  }
  size_t reads() const { return rooms().size(); }
  bool await_reads(size_t at_least) const {
    std::unique_lock lock(_mutex);
    return _asked.wait_for(lock, 10s, [&] { return _rooms.size() >= at_least; });
  }
  // Whether a read was ever asked for before the last had answered.
  bool overlapped() const { return _overlapped; }

 private:
  const std::string _bytes;
  const Script _script;
  std::atomic<int> _outstanding{0};
  std::atomic<bool> _overlapped{false};
  mutable std::mutex _mutex;
  mutable std::condition_variable _asked;
  std::vector<size_t> _rooms;
  std::vector<uint64_t> _offsets;
};

// A script that answers the read at `at` with `answer`.
ScriptedSource::Script answering(uint64_t at, Read answer) {
  return [at, answer](uint64_t offset, size_t, const asio::any_io_executor& executor, const Done& done) {
    if (offset != at) return false;
    contract::answer_now<Read>(executor, done, answer);
    return true;
  };
}

// The read at `at`, held until the test answers it or lets it go. It holds the source, which holds this, so one left here
// is never freed.
struct Held {
  std::promise<std::function<void(Read)>> taken;
  static ScriptedSource::Script at(uint64_t at, const std::shared_ptr<Held>& held) {
    return [at, held](uint64_t offset, size_t, const asio::any_io_executor& executor, const Done& done) {
      if (offset != at) return false;
      held->taken.set_value([executor, done](Read got) { contract::answer_now<Read>(executor, done, std::move(got)); });
      return true;
    };
  }
};

// What came back, and the error that ended the read: none for a whole answer.
struct Answer {
  boost::system::error_code error;
  bhttp::response<bhttp::string_body> response;
};

// A server whose GET, HEAD and POST of /thing answer with what the test sets, on stepped time.
struct Serving {
  test::SteppedTime time;
  test::SteppedWall wall{1796644800000ull};  // 7 December 2026, 12:00.
  std::shared_ptr<test::RecordingSink> sink = std::make_shared<test::RecordingSink>();
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  std::unique_ptr<listen::StreamListener> listener;
  std::unique_ptr<Server> server;

  explicit Serving(Handler handler, RouteOptions bounds = {}, bool dated = true, crypto::Entropy* entropy = nullptr) {
    Router router;
    for (const auto verb : {Verb::get, Verb::head, Verb::post}) router.add(verb, "/thing", handler, bounds);
    listen::ListenerConfig config;
    config.name = "web";
    config.host = "127.0.0.1";
    listener = std::make_unique<listen::StreamListener>(context, config, &time);
    ServerOptions options;
    options.time = &time;
    if (dated) options.wall = &wall;
    options.entropy = entropy;
    server = std::make_unique<Server>(context.get_executor(), std::move(options), std::move(router), nullptr, status::ScopedLogger(sink, "http"));
    server->serve(*listener);
    for (int i = 0; i < 2; ++i) threads.emplace_back([this] { context.run(); });
  }
  Serving(Representation what, ServeOptions options = {}, RouteOptions bounds = {}, bool dated = true, crypto::Entropy* entropy = nullptr)
      : Serving(Handler([what, options](std::shared_ptr<Exchange> exchange) { exchange->serve(what, options); }), bounds, dated, entropy) {}
  ~Serving() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener->stop();
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }

  size_t warned(const std::string& text) const { return sink->count(status::LogLevel::warn, text); }
};

// A client connection; ten seconds of real time bound a hang and never prove anything.
struct Client {
  asio::io_context io;
  tcp::socket socket{io};
  boost::beast::flat_buffer buffer;

  explicit Client(const Serving& serving) { socket.connect({asio::ip::make_address("127.0.0.1"), serving.listener->port()}); }

  void send(const std::string& method, const std::string& more = {}) {
    asio::write(socket, asio::buffer(method + " /thing HTTP/1.1\r\nHost: x\r\n" + (method == "POST" ? "Content-Length: 0\r\n" : "") + more + "\r\n"));
  }
  Answer answer(bool head = false) {
    bhttp::response_parser<bhttp::string_body> parser;
    parser.body_limit(boost::none);
    parser.skip(head);
    std::optional<boost::system::error_code> got;
    bhttp::async_read(socket, buffer, parser, [&](boost::system::error_code error, size_t) { got = error; });
    io.restart();
    io.run_for(10s);
    if (!got) {
      socket.cancel();
      io.restart();
      io.run();
    }
    const auto error = *got;
    return {error, parser.release()};
  }
  Answer ask(const std::string& method, const std::string& more = {}) {
    send(method, more);
    return answer(method == "HEAD");
  }
};

Answer ask(const Serving& serving, const std::string& method = "GET", const std::string& more = {}) { return Client(serving).ask(method, more); }

Representation of(std::shared_ptr<BodySource> source) {
  Representation what;
  what.media_type = "text/plain";
  what.source = std::move(source);
  return what;
}

std::chrono::system_clock::time_point at(int year, unsigned month, unsigned day, std::chrono::milliseconds time) {
  return std::chrono::sys_days(std::chrono::year(year) / std::chrono::month(month) / std::chrono::day(day)) + time;
}

// --- The head and the bytes --------------------------------------------------------------

// Test 1, and test 10's 200 and HEAD cases: Aonbharr's one representation, 10000 bytes, tag "v1".
TEST(HttpRepresentation, AGetHasTheHeadAndTheBytesAndAHeadTheSameHeadWithNoRead) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  auto what = of(source);
  what.validators.etag = "\"v1\"";
  what.validators.last_modified = at(2026, 12, 6, 12h);
  Serving serving(what);
  for (const std::string method : {"HEAD", "GET"}) {
    SCOPED_TRACE(method);
    const auto got = ask(serving, method);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::ok);
    EXPECT_EQ(got.response["Content-Length"], "10000");
    EXPECT_EQ(got.response["Content-Type"], "text/plain");
    EXPECT_EQ(got.response["ETag"], "\"v1\"");
    EXPECT_EQ(got.response["Last-Modified"], "Sun, 06 Dec 2026 12:00:00 GMT");
    EXPECT_EQ(got.response["Accept-Ranges"], "bytes");
    EXPECT_EQ(got.response.body(), method == "GET" ? pattern(10000) : "");
    EXPECT_EQ(source->reads(), method == "GET" ? 1u : 0u);
  }
}

// What is not given is not sent, and a source's pieces are no larger than asked, the last only what is left.
TEST(HttpRepresentation, WhatIsNotGivenIsNotSentAndThePiecesAreTheSizeAsked) {
  const auto source = std::make_shared<ScriptedSource>(pattern(2500));
  Representation what;
  what.source = source;
  ServeOptions options;
  options.piece_bytes = 1000;
  const auto got = ask(Serving(what, options));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.body(), pattern(2500));
  EXPECT_EQ(got.response.count("Content-Type"), 0u);
  EXPECT_EQ(got.response.count("ETag"), 0u);
  EXPECT_EQ(got.response.count("Last-Modified"), 0u);
  EXPECT_EQ(source->rooms(), (std::vector<size_t>{1000, 1000, 500}));
}

// A piece size of nothing still moves on.
TEST(HttpRepresentation, APieceSizeOfNothingIsOneByte) {
  ServeOptions options;
  options.piece_bytes = 0;
  const auto got = ask(Serving(of(std::make_shared<ScriptedSource>("abc")), options));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.body(), "abc");
}

// Test 2. Over a memory link nothing moves but what the test takes, so a read asked for before the last piece was
// written is asked for while its offset is past what the client has taken and the link can hold.
TEST(HttpRepresentation, ASlowClientHoldsOnePiece) {
  constexpr size_t link = 64 * 1024;
  constexpr size_t pieces = 8;
  const auto taken = std::make_shared<std::atomic<size_t>>(0);
  const auto early = std::make_shared<std::atomic<size_t>>(0);
  const auto source =
      std::make_shared<ScriptedSource>(pattern(pieces * link), [taken, early](uint64_t offset, size_t, const asio::any_io_executor&, const Done&) {
        if (offset > 0 && offset >= taken->load() + link) early->fetch_add(1);
        return false;
      });
  Serving serving(of(source));
  listen::MemoryOptions narrow;
  narrow.capacity = link;
  auto injected = serving.listener->inject(serving.context.get_executor(), narrow);
  const std::string request = "GET /thing HTTP/1.1\r\nHost: x\r\n\r\n";
  auto asked = std::make_shared<std::promise<void>>();
  asio::async_write(*injected.client, asio::buffer(request), [asked](boost::system::error_code, size_t) { asked->set_value(); });
  ASSERT_EQ(asked->get_future().wait_for(10s), std::future_status::ready);
  std::string seen;
  size_t whole = std::string::npos;
  while (seen.size() < whole) {
    auto into = std::make_shared<std::vector<char>>(link);
    auto got = std::make_shared<std::promise<std::pair<boost::system::error_code, size_t>>>();
    // Counted before it is taken: the room it makes is the server's from then.
    taken->fetch_add(link / 4);
    injected.client->async_read_some(asio::buffer(into->data(), link / 4),
                                     [got, into](boost::system::error_code error, size_t size) { got->set_value({error, size}); });
    auto future = got->get_future();
    ASSERT_EQ(future.wait_for(10s), std::future_status::ready) << seen.size();
    const auto [error, size] = future.get();
    ASSERT_FALSE(error) << error.message();
    taken->fetch_sub(link / 4 - size);
    seen.append(into->data(), size);
    if (const auto head = seen.find("\r\n\r\n"); head != std::string::npos) whole = head + 4 + pieces * link;
  }
  EXPECT_EQ(seen.substr(whole - pieces * link), pattern(pieces * link));
  EXPECT_EQ(early->load(), 0u);
  EXPECT_FALSE(source->overlapped());
  EXPECT_EQ(source->reads(), pieces);
}

// Test 5.
TEST(HttpRepresentation, AnEmptyRepresentationIsAnsweredWithNoRead) {
  const auto source = std::make_shared<ScriptedSource>("");
  const auto got = ask(Serving(of(source)));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::ok);
  EXPECT_EQ(got.response["Content-Length"], "0");
  EXPECT_EQ(source->reads(), 0u);
}

// Test 6.
TEST(HttpRepresentation, AWeakTagIsSentAsOne) {
  auto what = of(std::make_shared<ScriptedSource>("abc"));
  what.validators.etag = "\"v1\"";
  what.validators.weak = true;
  EXPECT_EQ(ask(Serving(what)).response["ETag"], "W/\"v1\"");
}

// Test 7.
TEST(HttpRepresentation, AnotherMethodIsAnswered405WithAllow) {
  const auto source = std::make_shared<ScriptedSource>("abc");
  Serving serving(of(source));
  const auto got = ask(serving, "POST");
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::method_not_allowed);
  EXPECT_EQ(got.response["Allow"], "GET, HEAD");
  EXPECT_EQ(source->reads(), 0u);
  EXPECT_EQ(serving.warned("POST /thing: "), 1u) << serving.sink->text();
}

// Test 11.
TEST(HttpRepresentation, AnotherStatusSendsTheWholeBodyUnderItAndOffersNoRanges) {
  const auto source = std::make_shared<ScriptedSource>("no such page");
  auto what = of(source);
  what.status = Status::not_found;
  Serving serving(what);
  for (const std::string method : {"HEAD", "GET"}) {
    SCOPED_TRACE(method);
    const auto got = ask(serving, method);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::not_found);
    EXPECT_EQ(got.response["Content-Length"], "12");
    EXPECT_EQ(got.response.count("Accept-Ranges"), 0u);
    EXPECT_EQ(got.response.body(), method == "GET" ? "no such page" : "");
    EXPECT_EQ(source->reads(), method == "GET" ? 1u : 0u);
  }
}

// Test 12.
TEST(HttpRepresentation, ItsOwnFieldsGoWithIt) {
  auto what = of(std::make_shared<ScriptedSource>("abc"));
  what.headers.set("Vary", "Accept-Encoding");
  what.headers.set("Content-Encoding", "gzip");
  what.headers.set("Cache-Control", "max-age=60");
  const auto got = ask(Serving(what));
  EXPECT_EQ(got.response["Vary"], "Accept-Encoding");
  EXPECT_EQ(got.response["Content-Encoding"], "gzip");
  EXPECT_EQ(got.response["Cache-Control"], "max-age=60");
}

// The fields for every answer are on each of them, every one of a name, in place of the representation's own.
TEST(HttpRepresentation, TheFieldsForEveryAnswerAreOnEachOfThem) {
  Headers fields;
  fields.set("Vary", "Origin");
  fields.insert("X-Host", "one");
  fields.insert("X-Host", "two");
  fields.set("Allow", "GET, HEAD, POST");
  ServeOptions options;
  options.always = fields;
  const auto check = [](const Answer& got, Status status) {
    SCOPED_TRACE(static_cast<int>(status));
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), status);
    EXPECT_EQ(got.response.count("Vary"), 1u);
    EXPECT_EQ(got.response["Vary"], "Origin");
    EXPECT_EQ(got.response.count("X-Host"), 2u);
    EXPECT_EQ(got.response["Allow"], "GET, HEAD, POST");
  };
  auto what = of(std::make_shared<ScriptedSource>("abc"));
  what.headers.set("Vary", "Accept-Encoding");
  Serving whole(what, options);
  check(ask(whole), Status::ok);
  check(ask(whole, "POST"), Status::method_not_allowed);
  check(ask(Serving(of(std::make_shared<ScriptedSource>("abc", answering(0, Read::failure(Fault::failed, "broken")))), options)),
        Status::internal_server_error);
  check(ask(Serving(of(std::make_shared<ScriptedSource>("abc", answering(0, Read::failure(Fault::unavailable, "away")))), options)),
        Status::service_unavailable);
}

// --- Preconditions (D2's note, tests 6 and 7) ----------------------------------------------

// Aonbharr's representation with the fields a 304 keeps and those it drops.
Representation conditional(std::shared_ptr<BodySource> source) {
  auto what = of(std::move(source));
  what.validators.etag = "\"v1\"";
  what.validators.last_modified = at(2026, 12, 6, 12h);
  what.headers.set("Cache-Control", "max-age=60");
  what.headers.insert("Vary", "Accept-Encoding");
  what.headers.insert("Vary", "Accept");
  what.headers.set("Content-Encoding", "gzip");
  return what;
}

TEST(HttpRepresentation, AResourceThatHasNotChangedIsAnswered304WithNoRead) {
  const auto source = std::make_shared<ScriptedSource>(pattern(100));
  ServeOptions options;
  Headers every;
  every.set("Access-Control-Allow-Origin", "*");
  options.always = every;
  Serving serving(conditional(source), options);
  // One connection: a length or a body where there is none would break the next answer.
  Client client(serving);
  for (const std::string method : {"GET", "HEAD", "GET"}) {
    SCOPED_TRACE(method);
    const auto got = client.ask(method, "If-None-Match: \"v0\"\r\nIf-None-Match: \"v1\"\r\n");
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::not_modified);
    EXPECT_EQ(got.response["ETag"], "\"v1\"");
    EXPECT_EQ(got.response["Cache-Control"], "max-age=60");
    EXPECT_EQ(got.response.count("Vary"), 2u);
    EXPECT_EQ(got.response["Access-Control-Allow-Origin"], "*");
    for (const std::string none : {"Content-Type", "Content-Length", "Transfer-Encoding", "Last-Modified", "Accept-Ranges"})
      EXPECT_EQ(got.response.count(none), 0u) << none;
  }
  EXPECT_EQ(source->reads(), 0u);
  EXPECT_EQ(client.ask("GET").response.body(), pattern(100));
}

TEST(HttpRepresentation, A304OfAResourceWithNoTagHasItsTimeAndAWeakTagIsSentAsOne) {
  const std::string since = "If-Modified-Since: Sun, 06 Dec 2026 12:00:00 GMT\r\n";
  auto timed = conditional(std::make_shared<ScriptedSource>("abc"));
  timed.validators.etag.reset();
  const auto by_time = ask(Serving(timed), "GET", since);
  EXPECT_EQ(by_time.response.result(), Status::not_modified);
  EXPECT_EQ(by_time.response["Last-Modified"], "Sun, 06 Dec 2026 12:00:00 GMT");
  EXPECT_EQ(by_time.response.count("ETag"), 0u);
  auto weak = conditional(std::make_shared<ScriptedSource>("abc"));
  weak.validators.weak = true;
  const auto by_tag = ask(Serving(weak), "GET", "If-None-Match: \"v1\"\r\n");
  EXPECT_EQ(by_tag.response.result(), Status::not_modified);
  EXPECT_EQ(by_tag.response["ETag"], "W/\"v1\"");
}

TEST(HttpRepresentation, AResourceThatIsNotAsRequiredIsAnswered412WithItsVaryAlone) {
  const auto source = std::make_shared<ScriptedSource>(pattern(100));
  ServeOptions options;
  Headers every;
  every.set("Access-Control-Allow-Origin", "*");
  options.always = every;
  Serving serving(conditional(source), options);
  Client client(serving);
  for (const std::string method : {"GET", "HEAD"}) {
    SCOPED_TRACE(method);
    const auto got = client.ask(method, "If-Match: \"v0\"\r\n");
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::precondition_failed);
    EXPECT_EQ(got.response["Vary"], "Accept-Encoding, Accept");
    EXPECT_EQ(got.response["Access-Control-Allow-Origin"], "*");
    for (const std::string none : {"Content-Encoding", "Cache-Control", "ETag", "Last-Modified", "Accept-Ranges"})
      EXPECT_EQ(got.response.count(none), 0u) << none;
  }
  EXPECT_EQ(source->reads(), 0u);
  // With no Vary of its own there is none.
  EXPECT_EQ(ask(Serving(of(std::make_shared<ScriptedSource>("abc"))), "GET", "If-Match: \"v0\"\r\n").response.count("Vary"), 0u);
}

// RFC 9110 13.2.1: preconditions are of an answer that would be 200, so another status goes as it is.
TEST(HttpRepresentation, PreconditionsAreLookedAtOnlyWhenTheAnswerWouldBe200) {
  auto what = conditional(std::make_shared<ScriptedSource>("gone"));
  what.status = Status::not_found;
  Serving missing(what);
  for (const std::string field : {"If-None-Match: \"v1\"\r\n", "If-Match: \"v0\"\r\n"}) {
    const auto got = ask(missing, "GET", field);
    EXPECT_EQ(got.response.result(), Status::not_found) << field;
    EXPECT_EQ(got.response.body(), "gone");
  }
  Serving serving(conditional(std::make_shared<ScriptedSource>("abc")));
  EXPECT_EQ(ask(serving, "POST", "If-Match: \"v0\"\r\n").response.result(), Status::method_not_allowed);
  EXPECT_EQ(ask(Serving(conditional(nullptr)), "GET", "If-None-Match: \"v1\"\r\n").response.result(), Status::internal_server_error);
}

// A year of two digits needs the time of day; a server given none answers whole.
TEST(HttpRepresentation, AnOldDateIsJudgedByTheWallClockAndIgnoredWithoutOne) {
  const std::string old = "If-Modified-Since: Sunday, 06-Dec-26 12:00:00 GMT\r\n";
  const std::string usual = "If-Modified-Since: Sun, 06 Dec 2026 12:00:00 GMT\r\n";
  const auto what = conditional(std::make_shared<ScriptedSource>("abc"));
  Serving dated(what);
  EXPECT_EQ(ask(dated, "GET", old).response.result(), Status::not_modified);
  EXPECT_EQ(ask(dated, "GET", usual).response.result(), Status::not_modified);
  Serving undated(what, {}, {}, false);
  EXPECT_EQ(ask(undated, "GET", old).response.result(), Status::ok);
  EXPECT_EQ(ask(undated, "GET", usual).response.result(), Status::not_modified);
}

// --- Ranges (D1's note, tests 3 to 10) -------------------------------------------------------

using Spans = std::vector<std::pair<uint64_t, uint64_t>>;

std::string range(const std::string& value) { return "Range: " + value + "\r\n"; }

// Every byte one more than the last drawn, so that each boundary is known and no two are the same.
class RisingEntropy final : public crypto::Entropy {
 public:
  void fill(std::span<uint8_t> out) override {
    for (auto& byte : out) byte = _next++;
  }

 private:
  uint8_t _next = 0;
};
const std::string first_boundary = "000102030405060708090a0b0c0d0e0f";
const std::string second_boundary = "101112131415161718191a1b1c1d1e1f";

class NoEntropy final : public crypto::Entropy {
 public:
  void fill(std::span<uint8_t>) override { throw std::runtime_error("the random generator failed"); }
};

TEST(HttpRepresentation, OneRangeIsAnswered206WithItAloneAndEveryFieldA200Has) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  ServeOptions options;
  Headers every;
  every.set("Access-Control-Allow-Origin", "*");
  options.always = every;
  Serving serving(conditional(source), options);
  Client client(serving);
  const auto got = client.ask("GET", range("bytes=500-999"));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::partial_content);
  EXPECT_EQ(got.response["Content-Range"], "bytes 500-999/10000");
  EXPECT_EQ(got.response["Content-Length"], "500");
  EXPECT_EQ(got.response.body(), pattern(10000).substr(500, 500));
  EXPECT_EQ(source->spans(), (Spans{{500, 1000}}));
  const auto whole = client.ask("GET");
  EXPECT_EQ(whole.response.body(), pattern(10000));
  for (const std::string name :
       {"Content-Type", "ETag", "Last-Modified", "Cache-Control", "Content-Encoding", "Accept-Ranges", "Access-Control-Allow-Origin"}) {
    EXPECT_EQ(got.response.count(name), 1u) << name;
    EXPECT_EQ(got.response[name], whole.response[name]) << name;
  }
  EXPECT_EQ(got.response.count("Vary"), 2u);
  EXPECT_EQ(whole.response.count("Content-Range"), 0u);
}

// The body is written out here by hand, so what is between the parts is held to the byte.
TEST(HttpRepresentation, SeveralRangesAreAnsweredInPartsInTheOrderAsked) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  RisingEntropy entropy;
  auto what = of(source);
  what.validators.etag = "\"v1\"";
  Serving serving(what, {}, {}, true, &entropy);
  const auto got = ask(serving, "GET", range("bytes=500-504,20000-,0-2,7-9,3-4"));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::partial_content);
  EXPECT_EQ(got.response["Content-Type"], "multipart/byteranges; boundary=" + first_boundary);
  EXPECT_EQ(got.response.count("Content-Range"), 0u);
  EXPECT_EQ(got.response["ETag"], "\"v1\"");
  const std::string body = "--" + first_boundary + "\r\nContent-Type: text/plain\r\nContent-Range: bytes 500-504/10000\r\n\r\n" +
                           pattern(10000).substr(500, 5) + "\r\n--" + first_boundary +
                           "\r\nContent-Type: text/plain\r\nContent-Range: bytes 0-4/10000\r\n\r\nabcde\r\n--" + first_boundary +
                           "\r\nContent-Type: text/plain\r\nContent-Range: bytes 7-9/10000\r\n\r\nhij\r\n--" + first_boundary + "--\r\n";
  EXPECT_EQ(got.response.body(), body);
  EXPECT_EQ(got.response["Content-Length"], std::to_string(body.size()));
  EXPECT_EQ(source->spans(), (Spans{{500, 505}, {0, 5}, {7, 10}}));
}

TEST(HttpRepresentation, APartHasTheTypeTheHeadersGiveOrNone) {
  for (const std::string type : {"text/css", ""}) {
    SCOPED_TRACE(type);
    RisingEntropy entropy;
    Representation what;
    what.source = std::make_shared<ScriptedSource>("abcdef");
    if (!type.empty()) what.headers.set("Content-Type", type);
    const auto got = ask(Serving(what, {}, {}, true, &entropy), "GET", range("bytes=0-0,2-2"));
    const std::string typed = type.empty() ? "" : "Content-Type: " + type + "\r\n";
    EXPECT_EQ(got.response.body(), "--" + first_boundary + "\r\n" + typed + "Content-Range: bytes 0-0/6\r\n\r\na\r\n--" + first_boundary + "\r\n" + typed +
                                       "Content-Range: bytes 2-2/6\r\n\r\nc\r\n--" + first_boundary + "--\r\n");
  }
}

TEST(HttpRepresentation, NoByteOutsideTheRangesIsRead) {
  struct Case {
    size_t piece;
    Spans spans;
  };
  for (const auto& each : {Case{4, {{10, 14}, {14, 18}, {18, 20}, {2, 5}}}, Case{10, {{10, 20}, {2, 5}}}, Case{1000, {{10, 20}, {2, 5}}}}) {
    SCOPED_TRACE(each.piece);
    const auto source = std::make_shared<ScriptedSource>(pattern(100));
    RisingEntropy entropy;
    ServeOptions options;
    options.piece_bytes = each.piece;
    const auto got = ask(Serving(of(source), options, {}, true, &entropy), "GET", range("bytes=10-19,2-4"));
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(source->spans(), each.spans);
    EXPECT_NE(got.response.body().find("\r\n\r\nklmnopqrst\r\n--"), std::string::npos) << got.response.body();
    EXPECT_NE(got.response.body().find("\r\n\r\ncde\r\n--"), std::string::npos) << got.response.body();
  }
}

TEST(HttpRepresentation, RangesThatCannotBeSatisfiedAreAnswered416WithTheLength) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  ServeOptions options;
  Headers every;
  every.set("Access-Control-Allow-Origin", "*");
  options.always = every;
  Serving serving(conditional(source), options);
  Client client(serving);
  const auto got = client.ask("GET", range("bytes=10000-"));
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::range_not_satisfiable);
  EXPECT_EQ(got.response["Content-Range"], "bytes */10000");
  EXPECT_EQ(got.response["Vary"], "Accept-Encoding, Accept");
  EXPECT_EQ(got.response["Access-Control-Allow-Origin"], "*");
  for (const std::string none : {"Content-Encoding", "Cache-Control", "ETag", "Last-Modified"}) EXPECT_EQ(got.response.count(none), 0u) << none;
  EXPECT_EQ(source->reads(), 0u);
  EXPECT_EQ(client.ask("GET").response.result(), Status::ok);
  Serving empty(of(std::make_shared<ScriptedSource>("")));
  EXPECT_EQ(ask(empty, "GET", range("bytes=0-0")).response["Content-Range"], "bytes */0");
  const auto suffix = ask(empty, "GET", range("bytes=-5"));
  EXPECT_EQ(suffix.response.result(), Status::ok);
  EXPECT_EQ(suffix.response["Content-Length"], "0");
}

TEST(HttpRepresentation, ARangeIsOnlyForAGetThatWouldBe200) {
  for (const std::string asked : {"bytes=0-0", "bytes=20000-"}) {
    SCOPED_TRACE(asked);
    Serving serving(of(std::make_shared<ScriptedSource>("abc")));
    const auto head = ask(serving, "HEAD", range(asked));
    EXPECT_EQ(head.response.result(), Status::ok);
    EXPECT_EQ(head.response["Content-Length"], "3");
    EXPECT_EQ(head.response.count("Content-Range"), 0u);
    EXPECT_EQ(ask(serving, "POST", range(asked)).response.result(), Status::method_not_allowed);
    auto what = of(std::make_shared<ScriptedSource>("gone"));
    what.status = Status::not_found;
    const auto missing = ask(Serving(what), "GET", range(asked));
    EXPECT_EQ(missing.response.result(), Status::not_found);
    EXPECT_EQ(missing.response.body(), "gone");
  }
}

TEST(HttpRepresentation, ARangeThatIsSentTwiceOrIsNotOneIsAnsweredWhole) {
  Serving serving(of(std::make_shared<ScriptedSource>("abc")));
  for (const auto& fields : {range("bytes=0-0") + range("bytes=1-1"), range("bytes=x"), range("items=0-0")}) {
    const auto got = ask(serving, "GET", fields);
    EXPECT_EQ(got.response.result(), Status::ok) << fields;
    EXPECT_EQ(got.response.body(), "abc") << fields;
  }
}

TEST(HttpRepresentation, PreconditionsAreJudgedBeforeTheRange) {
  Serving serving(conditional(std::make_shared<ScriptedSource>("abc")));
  for (const std::string asked : {"bytes=0-0", "bytes=20000-"}) {
    EXPECT_EQ(ask(serving, "GET", range(asked) + "If-None-Match: \"v1\"\r\n").response.result(), Status::not_modified) << asked;
    EXPECT_EQ(ask(serving, "GET", range(asked) + "If-Match: \"v0\"\r\n").response.result(), Status::precondition_failed) << asked;
  }
  EXPECT_EQ(ask(serving, "GET", range("bytes=0-0") + "If-Match: \"v1\"\r\n").response.result(), Status::partial_content);
}

TEST(HttpRepresentation, IfRangeAllowsTheRangeOnlyForTheVeryVersionTheClientHas) {
  const auto strong = conditional(std::make_shared<ScriptedSource>("abc"));
  auto weak = strong;
  weak.validators.weak = true;
  auto bare = strong;
  bare.validators = {};
  // A file's time has a fraction, which the date told of it has not.
  auto fine = strong;
  *fine.validators.last_modified += 500ms;
  const std::string time = "Sun, 06 Dec 2026 12:00:00 GMT";
  struct Case {
    const Representation& what;
    std::vector<std::string> values;
    bool partial;
  };
  for (const auto& each :
       {Case{strong, {"\"v1\""}, true}, Case{strong, {"\"v0\""}, false}, Case{strong, {"W/\"v1\""}, false}, Case{strong, {"\"v1\", \"v0\""}, false},
        Case{strong, {"*"}, false}, Case{strong, {"v1"}, false}, Case{strong, {"\"v1\"", "\"v1\""}, false}, Case{strong, {time}, true},
        Case{strong, {time, time}, false}, Case{strong, {"Sun, 06 Dec 2026 11:59:59 GMT"}, false}, Case{strong, {"Sun, 06 Dec 2026 12:00:01 GMT"}, false},
        Case{weak, {"\"v1\""}, false}, Case{weak, {"W/\"v1\""}, false}, Case{weak, {time}, true}, Case{bare, {"\"v1\""}, false}, Case{bare, {time}, false},
        Case{fine, {time}, true}}) {
    std::string fields;
    for (const auto& value : each.values) fields += "If-Range: " + value + "\r\n";
    SCOPED_TRACE(fields);
    Serving serving(each.what);
    const auto got = ask(serving, "GET", range("bytes=1-1") + fields);
    EXPECT_EQ(got.response.result(), each.partial ? Status::partial_content : Status::ok);
    EXPECT_EQ(got.response.body(), each.partial ? "b" : "abc");
    // A range that cannot be satisfied is not a 416 of a version the client does not have.
    EXPECT_EQ(ask(serving, "GET", range("bytes=20000-") + fields).response.result(), each.partial ? Status::range_not_satisfiable : Status::ok);
    EXPECT_EQ(ask(serving, "GET", fields).response.result(), Status::ok);
  }
  const std::string old = range("bytes=1-1") + "If-Range: Sunday, 06-Dec-26 12:00:00 GMT\r\n";
  EXPECT_EQ(ask(Serving(strong), "GET", old).response.result(), Status::partial_content);
  EXPECT_EQ(ask(Serving(strong, {}, {}, false), "GET", old).response.result(), Status::ok);
}

TEST(HttpRepresentation, EachAnswerInPartsHasABoundaryOfItsOwn) {
  // The stored bytes hold the first answer's boundary, as of one who saw it and wrote it there.
  const std::string stored = "a\r\n--" + first_boundary + "\r\nb";
  RisingEntropy entropy;
  Serving serving(of(std::make_shared<ScriptedSource>(stored)), {}, {}, true, &entropy);
  const auto asked = range("bytes=0-" + std::to_string(stored.size() - 3) + ",-1");
  EXPECT_EQ(ask(serving, "GET", asked).response["Content-Type"], "multipart/byteranges; boundary=" + first_boundary);
  const auto got = ask(serving, "GET", asked);
  EXPECT_EQ(got.response["Content-Type"], "multipart/byteranges; boundary=" + second_boundary);
  const auto size = std::to_string(stored.size());
  EXPECT_EQ(got.response.body(), "--" + second_boundary + "\r\nContent-Type: text/plain\r\nContent-Range: bytes 0-" + std::to_string(stored.size() - 3) + "/" +
                                     size + "\r\n\r\n" + stored.substr(0, stored.size() - 2) + "\r\n--" + second_boundary +
                                     "\r\nContent-Type: text/plain\r\nContent-Range: bytes " + std::to_string(stored.size() - 1) + "-" +
                                     std::to_string(stored.size() - 1) + "/" + size + "\r\n\r\nb\r\n--" + second_boundary + "--\r\n");
}

TEST(HttpRepresentation, SeveralRangesAreAnsweredWholeWhereNoPartsCanBe) {
  const auto several = range("bytes=0-0,2-2");
  const auto plain = of(std::make_shared<ScriptedSource>("abc"));
  auto encoded = plain;
  encoded.headers.set("Content-Encoding", "gzip");
  RisingEntropy entropy;
  NoEntropy broken;
  Serving none(plain);
  Serving gzip(encoded, {}, {}, true, &entropy);
  Serving failing(plain, {}, {}, true, &broken);
  for (const auto* serving : {&none, &gzip, &failing}) {
    const auto whole = ask(*serving, "GET", several);
    ASSERT_FALSE(whole.error) << whole.error.message();
    EXPECT_EQ(whole.response.result(), Status::ok);
    EXPECT_EQ(whole.response.body(), "abc");
    EXPECT_EQ(whole.response["Content-Type"], "text/plain");
    EXPECT_EQ(ask(*serving, "GET", range("bytes=2-2")).response.body(), "c");
    // Two that join are one.
    EXPECT_EQ(ask(*serving, "GET", range("bytes=1-1,2-2")).response.body(), "bc");
  }
  EXPECT_EQ(failing.warned("no boundary could be drawn"), 1u) << failing.sink->text();
}

TEST(HttpRepresentation, ARequestForTooManyRangesOrTooManyBytesIsAnsweredWhole) {
  RisingEntropy entropy;
  ServeOptions options;
  options.most_ranges = 2;
  Serving two(of(std::make_shared<ScriptedSource>(pattern(10))), options, {}, true, &entropy);
  EXPECT_EQ(ask(two, "GET", range("bytes=0-0,2-2")).response.result(), Status::partial_content);
  EXPECT_EQ(ask(two, "GET", range("bytes=0-0,2-2,4-4")).response.result(), Status::ok);
  EXPECT_EQ(ask(two, "GET", range("bytes=0-4,0-4")).response.result(), Status::partial_content);
  EXPECT_EQ(ask(two, "GET", range("bytes=0-4,0-5")).response.body(), pattern(10));
  options.most_ranges = 0;
  Serving off(of(std::make_shared<ScriptedSource>("abc")), options, {}, true, &entropy);
  for (const std::string asked : {"bytes=0-0", "bytes=20000-"}) {
    const auto got = ask(off, "GET", range(asked));
    EXPECT_EQ(got.response.result(), Status::ok) << asked;
    EXPECT_EQ(got.response.count("Accept-Ranges"), 0u);
  }
}

TEST(HttpRepresentation, AFaultInARangeIsAnsweredBeforeTheHeadAndClosesAfterIt) {
  RisingEntropy entropy;
  const auto asked = range("bytes=5-6,0-1");
  Serving first(of(std::make_shared<ScriptedSource>(pattern(10), answering(5, Read::failure(Fault::failed, "broken")))), {}, {}, true, &entropy);
  const auto refused = ask(first, "GET", asked);
  ASSERT_FALSE(refused.error) << refused.error.message();
  EXPECT_EQ(refused.response.result(), Status::internal_server_error);
  EXPECT_EQ(refused.response.count("Content-Range"), 0u);
  Serving second(of(std::make_shared<ScriptedSource>(pattern(10), answering(0, Read::failure(Fault::failed, "broken")))), {}, {}, true, &entropy);
  const auto cut = ask(second, "GET", asked);
  EXPECT_TRUE(cut.error);
  EXPECT_EQ(cut.response.result(), Status::partial_content);
  EXPECT_EQ(second.warned("the connection is closed"), 1u) << second.sink->text();
}

// RFC 9110 8.6: a handler's own 204 or 304 has no body and no length either, and the connection goes on.
TEST(HttpRepresentation, AnAnswerThatHasNoBodySaysNoLength) {
  for (const auto status : {Status::no_content, Status::not_modified}) {
    SCOPED_TRACE(static_cast<int>(status));
    Serving serving(Handler([status](std::shared_ptr<Exchange> exchange) {
      Response response;
      response.status = status;
      response.body = "not sent";
      exchange->respond(std::move(response));
    }));
    Client client(serving);
    for (const std::string method : {"GET", "HEAD", "POST", "GET"}) {
      const auto got = client.ask(method);
      ASSERT_FALSE(got.error) << method << ": " << got.error.message();
      EXPECT_EQ(got.response.result(), status);
      EXPECT_EQ(got.response.count("Content-Length"), 0u) << method;
      EXPECT_EQ(got.response.count("Transfer-Encoding"), 0u) << method;
    }
  }
}

// What frames a message or describes its body is true of one answer at most, so it is refused as the fields are made.
TEST(HttpRepresentation, AFieldThatFramesOrDescribesTheBodyIsNotForEveryAnswer) {
  for (const std::string name : {"Content-Length", "Content-Type", "Content-Encoding", "Content-Range", "Transfer-Encoding", "Trailer", "TE", "Connection",
                                 "Keep-Alive", "Proxy-Connection", "Upgrade", "content-length"}) {
    SCOPED_TRACE(name);
    Headers fields;
    fields.set("Vary", "Origin");
    fields.set(name, "1");
    try {
      const AnswerFields made(fields);
      ADD_FAILURE() << "taken";
    } catch (const std::invalid_argument& refused) {
      EXPECT_TRUE(std::string(refused.what()).starts_with(name + " ")) << refused.what();
    }
  }
  Headers fields;
  for (const std::string name : {"Vary", "Access-Control-Allow-Origin", "Cache-Control", "Content-Security-Policy", "X-Host"}) fields.set(name, "1");
  EXPECT_NO_THROW(AnswerFields{fields});
}

// --- Compression (TODO/2026-12-15-d5-compression.md, tests 2 to 8) --------------------------

const std::string accepts = "Accept-Encoding: gzip\r\n";

ServeOptions compressing(int level = 6) {
  ServeOptions options;
  options.compress.types = {"text/plain"};
  options.compress.level = level;
  return options;
}

Representation tagged(std::shared_ptr<BodySource> source) {
  auto what = of(std::move(source));
  what.validators.etag = "\"v1\"";
  what.validators.last_modified = at(2026, 12, 6, 12h);
  return what;
}

std::string gzip_tag(int level = 6) { return "\"v1-gzip-" + encoding::zlib_library_version() + "-" + std::to_string(level) + "\""; }

// The whole of one gzip stream, with nothing after it.
std::string inflated(const std::string& gzip) {
  try {
    const std::vector<uint8_t> bytes(gzip.begin(), gzip.end());
    const auto got = encoding::inflate(bytes, 64 * 1024 * 1024, encoding::Framing::gzip);
    EXPECT_EQ(got.consumed, gzip.size());
    return {got.bytes.begin(), got.bytes.end()};
  } catch (const std::runtime_error& refused) {
    return std::string("not gzip: ") + refused.what();
  }
}

TEST(HttpCompression, AnAnswerIsGzipForWhoAcceptsItAndPlainForWhoDoesNot) {
  Serving serving(tagged(std::make_shared<ScriptedSource>(pattern(10000))), compressing());
  Client client(serving);
  for (const std::string asked : {"Accept-Encoding: gzip\r\n", "Accept-Encoding: br\r\nAccept-Encoding: x-gzip;q=0.5\r\n"}) {
    SCOPED_TRACE(asked);
    const auto got = client.ask("GET", asked);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::ok);
    EXPECT_EQ(got.response["Content-Encoding"], "gzip");
    EXPECT_EQ(got.response["Content-Type"], "text/plain");
    EXPECT_EQ(got.response["Content-Length"], std::to_string(got.response.body().size()));
    EXPECT_LT(got.response.body().size(), 1000u);
    EXPECT_EQ(inflated(got.response.body()), pattern(10000));
    EXPECT_EQ(got.response["ETag"], gzip_tag());
    EXPECT_EQ(got.response["Last-Modified"], "Sun, 06 Dec 2026 12:00:00 GMT");
    EXPECT_EQ(got.response["Vary"], "Accept-Encoding");
  }
  // The last: both lines are one list, in which identity is liked better.
  for (const std::string asked :
       {"", "Accept-Encoding: br\r\n", "Accept-Encoding: gzip;q=0\r\n", "Accept-Encoding: gzip;q=0.5\r\nAccept-Encoding: identity\r\n"}) {
    SCOPED_TRACE(asked);
    const auto got = client.ask("GET", asked);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.count("Content-Encoding"), 0u);
    EXPECT_EQ(got.response["Content-Length"], "10000");
    EXPECT_EQ(got.response.body(), pattern(10000));
    EXPECT_EQ(got.response["ETag"], "\"v1\"");
    EXPECT_EQ(got.response["Vary"], "Accept-Encoding");
  }
}

TEST(HttpCompression, OnlyAnAnswerOfATypeNamedAndALengthWithinTheBoundsIsCompressed) {
  struct Case {
    std::string name;
    std::string type;
    size_t length;
    bool gzip;
  };
  for (const auto& c :
       {Case{"the least", "text/plain", 1024, true}, Case{"under the least", "text/plain", 1023, false}, Case{"the most", "text/plain", 5000, true},
        Case{"over the most", "text/plain", 5001, false}, Case{"a parameter", "Text/Plain ; charset=utf-8", 2000, true},
        Case{"another type", "text/plainer", 2000, false}, Case{"no type", "", 2000, false}}) {
    SCOPED_TRACE(c.name);
    auto options = compressing();
    options.compress.most = 5000;
    auto what = tagged(std::make_shared<ScriptedSource>(pattern(c.length)));
    what.media_type = c.type;
    const auto got = ask(Serving(what, options), "GET", accepts);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response["Content-Encoding"], c.gzip ? "gzip" : "");
    EXPECT_EQ(c.gzip ? inflated(got.response.body()) : got.response.body(), pattern(c.length));
    EXPECT_EQ(got.response["ETag"], c.gzip ? gzip_tag() : "\"v1\"");
    // What no request could have compressed does not vary by it.
    EXPECT_EQ(got.response["Vary"], c.gzip ? "Accept-Encoding" : "");
  }
}

TEST(HttpCompression, TheTypeMayBeTheHeadersAndTheTypesNamedInAnyCase) {
  auto options = compressing();
  options.compress.types = {"Text/CSS"};
  auto what = of(std::make_shared<ScriptedSource>(pattern(2000)));
  what.media_type.clear();
  what.headers.set("Content-Type", "text/css; charset=utf-8");
  const auto got = ask(Serving(what, options), "GET", accepts);
  EXPECT_EQ(got.response["Content-Encoding"], "gzip");
  EXPECT_EQ(got.response["Content-Type"], "text/css; charset=utf-8");
  EXPECT_EQ(got.response.count("ETag"), 0u);
}

TEST(HttpCompression, WhatIsEncodedAlreadyOrIsNot200OrHasNoTypesNamedIsSentAsItIs) {
  auto encoded = tagged(std::make_shared<ScriptedSource>(pattern(2000)));
  encoded.headers.set("Content-Encoding", "br");
  auto missing = tagged(std::make_shared<ScriptedSource>(pattern(2000)));
  missing.status = Status::not_found;
  const auto plain = tagged(std::make_shared<ScriptedSource>(pattern(2000)));
  struct Case {
    const Representation& what;
    const ServeOptions& options;
    std::string coding;
  };
  const auto on = compressing();
  const ServeOptions off;
  for (const auto& c : {Case{encoded, on, "br"}, Case{missing, on, ""}, Case{plain, off, ""}}) {
    const auto got = ask(Serving(c.what, c.options), "GET", accepts);
    EXPECT_EQ(got.response["Content-Encoding"], c.coding);
    EXPECT_EQ(got.response.body(), pattern(2000));
    EXPECT_EQ(got.response["ETag"], "\"v1\"");
    EXPECT_EQ(got.response.count("Vary"), 0u);
  }
}

TEST(HttpCompression, AnEmptyBodyIsCompressedWithNoRead) {
  auto options = compressing();
  options.compress.least = 0;
  const auto source = std::make_shared<ScriptedSource>("");
  const auto got = ask(Serving(of(source), options), "GET", accepts);
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response["Content-Encoding"], "gzip");
  EXPECT_FALSE(got.response.body().empty());
  EXPECT_EQ(inflated(got.response.body()), "");
  EXPECT_EQ(source->reads(), 0u);
}

// Every answer the choice was made for says so, whichever way it went, beside what the caller gave and once.
TEST(HttpCompression, EveryStatusOfAnAnswerThatMightBeCompressedVaries) {
  struct Case {
    std::optional<std::string> own;
    std::optional<std::string> every;
    std::string vary;
  };
  struct Asked {
    std::string fields;
    Status status;
  };
  for (const auto& c : {Case{{}, {}, "Accept-Encoding"}, Case{"Accept", {}, "Accept, Accept-Encoding"}, Case{"accept-encoding", {}, "accept-encoding"},
                        Case{{}, "Origin", "Origin, Accept-Encoding"}, Case{"Accept", "Origin", "Origin, Accept-Encoding"}, Case{{}, "*", "*"}}) {
    auto what = tagged(std::make_shared<ScriptedSource>(pattern(10000)));
    if (c.own) what.headers.set("Vary", *c.own);
    auto options = compressing();
    if (c.every) {
      Headers every;
      every.set("Vary", *c.every);
      options.always = every;
    }
    Serving serving(what, options);
    Client client(serving);
    for (const std::string& coding : {accepts, std::string()})
      for (const auto& asked : {Asked{"", Status::ok}, Asked{range("bytes=0-0"), Status::partial_content}, Asked{"If-None-Match: *\r\n", Status::not_modified},
                                Asked{"If-Match: \"v0\"\r\n", Status::precondition_failed}, Asked{range("bytes=20000-"), Status::range_not_satisfiable}}) {
        const auto got = client.ask("GET", coding + asked.fields);
        ASSERT_FALSE(got.error) << got.error.message();
        EXPECT_EQ(got.response.result(), asked.status) << coding << asked.fields;
        EXPECT_EQ(got.response["Vary"], c.vary) << coding << asked.fields;
        EXPECT_EQ(got.response.count("Vary"), 1u) << coding << asked.fields;
      }
  }
}

TEST(HttpCompression, TheGzipFormHasATagOfItsOwnAndPreconditionsAreOfTheFormSent) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  Serving serving(tagged(source), compressing());
  Client client(serving);
  const std::string plain = "\"v1\"";
  struct Case {
    std::string fields;
    Status status;
    std::string tag;
  };
  for (const auto& c :
       {Case{accepts + "If-None-Match: " + gzip_tag() + "\r\n", Status::not_modified, gzip_tag()},
        Case{"If-None-Match: " + plain + "\r\n", Status::not_modified, plain}, Case{accepts + "If-Match: " + plain + "\r\n", Status::precondition_failed, ""},
        Case{"If-Match: " + gzip_tag() + "\r\n", Status::precondition_failed, ""}}) {
    const auto got = client.ask("GET", c.fields);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), c.status) << c.fields;
    EXPECT_EQ(got.response["ETag"], c.tag) << c.fields;
    EXPECT_EQ(got.response.count("Content-Encoding"), 0u) << c.fields;
  }
  EXPECT_EQ(source->reads(), 0u);
  for (const auto& c :
       {Case{accepts + "If-None-Match: " + plain + "\r\n", Status::ok, gzip_tag()}, Case{"If-None-Match: " + gzip_tag() + "\r\n", Status::ok, plain},
        Case{accepts + "If-Match: " + gzip_tag() + "\r\n", Status::ok, gzip_tag()}, Case{"If-Match: " + plain + "\r\n", Status::ok, plain}}) {
    const auto got = client.ask("GET", c.fields);
    EXPECT_EQ(got.response.result(), c.status) << c.fields;
    EXPECT_EQ(got.response["ETag"], c.tag) << c.fields;
  }
  auto weak = tagged(source);
  weak.validators.weak = true;
  EXPECT_EQ(ask(Serving(weak, compressing()), "GET", accepts).response["ETag"], "W/" + gzip_tag());
  EXPECT_EQ(ask(Serving(tagged(source), compressing(9)), "GET", accepts).response["ETag"], gzip_tag(9));
}

// A strong tag promises the same bytes, however the source answered and whatever the server's pieces. Level 0 stores what it is given as it is
// given it, so there the joins would show.
TEST(HttpCompression, TheSameTagIsTheSameBytesHoweverTheSourceIsRead) {
  const auto bytes = pattern(200000);
  for (const int level : {0, 1, 6}) {
    SCOPED_TRACE(level);
    std::optional<std::string> first;
    for (const size_t piece : {size_t{1000000}, size_t{777}, size_t{65536}})
      for (const size_t most : {size_t{1000000}, size_t{5001}}) {
        SCOPED_TRACE(std::to_string(piece) + " asked, " + std::to_string(most) + " given");
        auto options = compressing(level);
        options.piece_bytes = piece;
        const auto source =
            std::make_shared<ScriptedSource>(bytes, [&bytes, most](uint64_t offset, size_t room, const asio::any_io_executor& executor, const Done& done) {
              contract::answer_now<Read>(executor, done, Read::success(bytes.substr(offset, std::min(room, most))));
              return true;
            });
        const auto got = ask(Serving(tagged(source), options), "GET", accepts);
        ASSERT_FALSE(got.error) << got.error.message();
        EXPECT_EQ(got.response["ETag"], gzip_tag(level));
        EXPECT_FALSE(source->overlapped());
        if (!first) {
          first = got.response.body();
          EXPECT_EQ(inflated(*first), bytes);
        }
        EXPECT_TRUE(got.response.body() == *first);
      }
  }
}

TEST(HttpCompression, ARangeOfTheGzipFormIsOfTheBytesAWholeAnswerSends) {
  RisingEntropy entropy;
  Serving serving(tagged(std::make_shared<ScriptedSource>(pattern(10000))), compressing(), {}, true, &entropy);
  Client client(serving);
  const auto whole = client.ask("GET", accepts).response.body();
  ASSERT_GT(whole.size(), 40u);
  const auto size = std::to_string(whole.size());
  const auto part = client.ask("GET", accepts + range("bytes=5-14"));
  ASSERT_FALSE(part.error) << part.error.message();
  EXPECT_EQ(part.response.result(), Status::partial_content);
  EXPECT_EQ(part.response["Content-Range"], "bytes 5-14/" + size);
  EXPECT_EQ(part.response["Content-Encoding"], "gzip");
  EXPECT_EQ(part.response["ETag"], gzip_tag());
  EXPECT_EQ(part.response.body(), whole.substr(5, 10));
  const auto several = client.ask("GET", accepts + range("bytes=0-0,20-29"));
  EXPECT_EQ(several.response.result(), Status::ok);
  EXPECT_EQ(several.response.body(), whole);
  EXPECT_EQ(client.ask("GET", accepts + range("bytes=" + size + "-")).response["Content-Range"], "bytes */" + size);
}

// A date tells the two forms of one version apart no more than it does two writes in a second, so it stands for the plain form alone.
TEST(HttpCompression, IfRangeStandsForTheGzipFormByItsTagAlone) {
  Serving serving(tagged(std::make_shared<ScriptedSource>(pattern(10000))), compressing());
  Client client(serving);
  const auto asked = [&](const std::string& coding, const std::string& version) {
    return client.ask("GET", coding + range("bytes=5-14") + "If-Range: " + version + "\r\n").response.result();
  };
  const std::string date = "Sun, 06 Dec 2026 12:00:00 GMT";
  EXPECT_EQ(asked(accepts, gzip_tag()), Status::partial_content);
  EXPECT_EQ(asked(accepts, "\"v1\""), Status::ok);
  EXPECT_EQ(asked(accepts, date), Status::ok);
  EXPECT_EQ(asked("", "\"v1\""), Status::partial_content);
  EXPECT_EQ(asked("", gzip_tag()), Status::ok);
  EXPECT_EQ(asked("", date), Status::partial_content);
}

// The form is made whole before the head goes, so a fault in the last read is still answered, and the connection serves on.
TEST(HttpCompression, AFaultInAnyReadIsAnsweredBeforeTheHead) {
  struct Case {
    Read answer;
    Status status;
    std::string said;
  };
  for (const auto& c : {Case{Read::failure(Fault::failed, "broken"), Status::internal_server_error, "could not be read: broken"},
                        Case{Read::failure(Fault::unavailable, "away"), Status::service_unavailable, "could not be read: away"},
                        Case{Read::success(""), Status::internal_server_error, "ended at 2000 of 2500 bytes"},
                        Case{Read::success(std::string(501, 'x')), Status::internal_server_error, "gave 501 bytes where 500 were asked"}}) {
    SCOPED_TRACE(c.said);
    auto options = compressing();
    options.piece_bytes = 1000;
    options.retry_after = 7s;
    Serving serving(tagged(std::make_shared<ScriptedSource>(pattern(2500), answering(2000, c.answer))), options);
    Client client(serving);
    for (int time = 0; time < 2; ++time) {
      const auto got = client.ask("GET", accepts);
      ASSERT_FALSE(got.error) << got.error.message();
      EXPECT_EQ(got.response.result(), c.status);
      EXPECT_EQ(got.response["Retry-After"], c.status == Status::service_unavailable ? "7" : "");
      for (const std::string none : {"ETag", "Content-Encoding"}) EXPECT_EQ(got.response.count(none), 0u) << none;
    }
    EXPECT_EQ(serving.warned(c.said), 2u) << serving.sink->text();
  }
}

TEST(HttpCompression, AReadPastItsDeadlineIsAnswered503) {
  auto held = std::make_shared<Held>();
  auto options = compressing();
  options.piece_bytes = 1000;
  options.read_deadline = 2s;
  Serving serving(tagged(std::make_shared<ScriptedSource>(pattern(2500), Held::at(2000, held))), options);
  Client client(serving);
  client.send("GET", accepts);
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(2s);
  const auto got = client.answer();
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::service_unavailable);
  // The late answer is dropped, and its source with it.
  taken.get()(Read::success(pattern(500)));
  EXPECT_EQ(client.ask("HEAD").response.result(), Status::ok);
}

// RFC 9110 9.3.2: a HEAD may leave out what only making the body would tell.
TEST(HttpCompression, AHeadReadsNothingAndHasTheFieldsOfTheGetButItsLength) {
  const auto source = std::make_shared<ScriptedSource>(pattern(10000));
  Serving serving(tagged(source), compressing());
  Client client(serving);
  const auto head = client.ask("HEAD", accepts);
  ASSERT_FALSE(head.error) << head.error.message();
  EXPECT_EQ(head.response.result(), Status::ok);
  for (const std::string none : {"Content-Length", "Transfer-Encoding"}) EXPECT_EQ(head.response.count(none), 0u) << none;
  const auto plain = client.ask("HEAD");
  ASSERT_FALSE(plain.error) << plain.error.message();
  EXPECT_EQ(plain.response["Content-Length"], "10000");
  EXPECT_EQ(client.ask("HEAD", accepts + "If-None-Match: " + gzip_tag() + "\r\n").response.result(), Status::not_modified);
  EXPECT_EQ(source->reads(), 0u);
  const auto got = client.ask("GET", accepts);
  for (const std::string name : {"Content-Type", "Content-Encoding", "ETag", "Last-Modified", "Vary", "Accept-Ranges"}) {
    EXPECT_EQ(got.response.count(name), 1u) << name;
    EXPECT_EQ(head.response[name], got.response[name]) << name;
  }
}

TEST(HttpCompression, ALevelThatIsNotOneIsAnswered500WithAWarning) {
  for (const int level : {-1, 10}) {
    const auto source = std::make_shared<ScriptedSource>(pattern(10000));
    Serving serving(tagged(source), compressing(level));
    Client client(serving);
    for (const std::string method : {"GET", "HEAD"}) {
      const auto got = client.ask(method, accepts);
      ASSERT_FALSE(got.error) << got.error.message();
      EXPECT_EQ(got.response.result(), Status::internal_server_error);
      EXPECT_EQ(serving.warned(method + " /thing: there is no compression level " + std::to_string(level)), 1u) << serving.sink->text();
    }
    EXPECT_EQ(source->reads(), 0u);
    EXPECT_EQ(client.ask("GET").response.body(), pattern(10000));
  }
}

// --- Faults -------------------------------------------------------------------------------

// Tests 3 and 13: before the head has gone a fault is answered, and the connection serves on.
TEST(HttpRepresentation, AFaultBeforeTheHeadIsAnswered) {
  struct Case {
    Fault fault;
    std::optional<std::chrono::seconds> retry_after;
    Status status;
    std::string retry;
  };
  for (const auto& c : {Case{Fault::unavailable, {}, Status::service_unavailable, ""}, Case{Fault::unavailable, 7s, Status::service_unavailable, "7"},
                        Case{Fault::failed, 7s, Status::internal_server_error, ""}, Case{Fault::not_found, {}, Status::internal_server_error, ""}}) {
    SCOPED_TRACE(contract::fault_name(c.fault));
    ServeOptions options;
    options.retry_after = c.retry_after;
    auto what = of(std::make_shared<ScriptedSource>("abc", answering(0, Read::failure(c.fault, "the disk said no"))));
    what.validators.etag = "\"v1\"";
    Serving serving(what, options);
    Client client(serving);
    for (int time = 0; time < 2; ++time) {
      const auto got = client.ask("GET");
      ASSERT_FALSE(got.error) << got.error.message();
      EXPECT_EQ(got.response.result(), c.status);
      EXPECT_EQ(got.response["Retry-After"], c.retry);
      EXPECT_EQ(got.response.count("ETag"), 0u) << "the refusal is not the representation";
      EXPECT_EQ(got.response.body().find("the disk said no"), std::string::npos) << "the reason is for the log";
    }
    EXPECT_EQ(serving.warned("GET /thing: its source could not be read: the disk said no"), 2u) << serving.sink->text();
  }
}

// Test 3: after the head the connection closes on a short body, never a wrong one; test 4: so it does for a source
// that ends early, or gives more than was asked.
TEST(HttpRepresentation, AFaultAfterTheHeadClosesTheConnection) {
  struct Case {
    std::string name;
    Read answer;
    std::string said;
  };
  for (const auto& c : {Case{"a fault", Read::failure(Fault::unavailable, "away"), "could not be read: away"},
                        Case{"a short source", Read::success(""), "ended at 1000 of 2500 bytes"},
                        Case{"a long source", Read::success(std::string(1001, 'x')), "gave 1001 bytes where 1000 were asked"}}) {
    SCOPED_TRACE(c.name);
    ServeOptions options;
    options.piece_bytes = 1000;
    options.retry_after = 7s;
    Serving serving(of(std::make_shared<ScriptedSource>(pattern(2500), answering(1000, c.answer))), options);
    const auto got = ask(serving);
    EXPECT_EQ(got.error, bhttp::error::partial_message) << got.error.message();
    EXPECT_EQ(serving.warned("GET /thing: "), 1u) << serving.sink->text();
    EXPECT_EQ(serving.warned(c.said), 1u) << serving.sink->text();
  }
}

// Test 4, on the first read: nothing has been promised yet, so it is answered.
TEST(HttpRepresentation, ASourceThatIsNotItsLengthAtOnceIsAnswered500) {
  for (const auto& answer : {Read::success(""), Read::success("abcd")}) {
    Serving serving(of(std::make_shared<ScriptedSource>("abc", answering(0, answer))));
    const auto got = ask(serving);
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::internal_server_error);
    EXPECT_EQ(serving.warned("GET /thing: "), 1u) << serving.sink->text();
  }
}

TEST(HttpRepresentation, NoSourceIsAnswered500) {
  Serving serving(of(nullptr));
  const auto got = ask(serving);
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::internal_server_error);
  EXPECT_EQ(serving.warned("GET /thing: the representation has no source"), 1u) << serving.sink->text();
}

// An exchange already answered is left alone.
TEST(HttpRepresentation, AnAnsweredExchangeReadsNothing) {
  const auto source = std::make_shared<ScriptedSource>("abc");
  Serving serving(Handler([source](std::shared_ptr<Exchange> exchange) {
    Response first;
    first.status = Status::accepted;
    exchange->respond(std::move(first));
    exchange->serve(of(source));
  }));
  Client client(serving);
  for (int time = 0; time < 2; ++time) EXPECT_EQ(client.ask("GET").response.result(), Status::accepted);
  EXPECT_EQ(source->reads(), 0u);
}

// A client that takes nothing ends the answer at the wire bound, in the head or in the first piece: no more is read,
// and the source is let go.
TEST(HttpRepresentation, AClientThatTakesNothingEndsTheAnswerAndLetsTheSourceGo) {
  constexpr size_t link = 64 * 1024;
  for (const bool in_the_head : {true, false}) {
    SCOPED_TRACE(in_the_head ? "in the head" : "in the first piece");
    std::weak_ptr<ScriptedSource> kept;
    auto reads = std::make_shared<std::atomic<size_t>>(0);
    auto asked = std::make_shared<std::promise<void>>();
    RouteOptions bounds;
    bounds.idle = 1s;
    Serving serving(Handler([&kept, reads, asked, in_the_head](std::shared_ptr<Exchange> exchange) {
                      const auto source =
                          std::make_shared<ScriptedSource>(pattern(8 * link), [reads, asked](uint64_t, size_t, const asio::any_io_executor&, const Done&) {
                            if (reads->fetch_add(1) == 0) asked->set_value();
                            return false;
                          });
                      kept = source;
                      auto what = of(source);
                      // In several fields, since one holds less than 64 KiB.
                      for (int field = 0; in_the_head && field < 4; ++field) what.headers.insert("X-Long", std::string(link / 2, 'x'));
                      ServeOptions options;
                      options.piece_bytes = 2 * link;
                      exchange->serve(std::move(what), std::move(options));
                    }),
                    bounds);
    listen::MemoryOptions narrow;
    narrow.capacity = link;
    auto injected = serving.listener->inject(serving.context.get_executor(), narrow);
    const std::string request = "GET /thing HTTP/1.1\r\nHost: x\r\n\r\n";
    auto sent = std::make_shared<std::promise<void>>();
    asio::async_write(*injected.client, asio::buffer(request), [sent](boost::system::error_code, size_t) { sent->set_value(); });
    ASSERT_EQ(sent->get_future().wait_for(10s), std::future_status::ready);
    ASSERT_EQ(asked->get_future().wait_for(10s), std::future_status::ready);
    const auto until = std::chrono::steady_clock::now() + 10s;
    while (!kept.expired() && std::chrono::steady_clock::now() < until) {
      serving.time.advance(100ms);
      std::this_thread::sleep_for(1ms);
    }
    EXPECT_TRUE(kept.expired());
    EXPECT_EQ(reads->load(), 1u);
  }
}

// --- The read deadline (test 14) ------------------------------------------------------------

// Before the head it is a passing condition, answered 503; the answer that comes later is dropped, and the connection
// serves the next request.
TEST(HttpRepresentation, AReadPastItsDeadlineBeforeTheHeadIsAnswered503) {
  for (const bool retry : {true, false}) {
    auto held = std::make_shared<Held>();
    const auto late = std::make_shared<ScriptedSource>("abc", Held::at(0, held));
    const auto prompt = std::make_shared<ScriptedSource>("next");
    ServeOptions options;
    options.read_deadline = 2s;
    if (retry) options.retry_after = 5s;
    auto calls = std::make_shared<std::atomic<int>>(0);
    Serving serving(Handler([=](std::shared_ptr<Exchange> exchange) { exchange->serve(of(calls->fetch_add(1) == 0 ? late : prompt), options); }));
    Client client(serving);
    client.send("GET");
    auto taken = held->taken.get_future();
    ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
    serving.time.advance(2s);
    const auto got = client.answer();
    ASSERT_FALSE(got.error) << got.error.message();
    EXPECT_EQ(got.response.result(), Status::service_unavailable);
    EXPECT_EQ(got.response["Retry-After"], retry ? "5" : "");
    EXPECT_EQ(serving.warned("GET /thing: its source did not answer a read in 2000 ms"), 1u) << serving.sink->text();
    taken.get()(Read::success("abc"));
    const auto next = client.ask("GET");
    ASSERT_FALSE(next.error) << next.error.message();
    EXPECT_EQ(next.response.result(), Status::ok);
    EXPECT_EQ(next.response.body(), "next");
  }
}

TEST(HttpRepresentation, AReadPastItsDeadlineAfterTheHeadClosesTheConnection) {
  auto held = std::make_shared<Held>();
  ServeOptions options;
  options.piece_bytes = 1000;
  options.read_deadline = 2s;
  Serving serving(of(std::make_shared<ScriptedSource>(pattern(2500), Held::at(1000, held))), options);
  Client client(serving);
  client.send("GET");
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(2s);
  EXPECT_EQ(client.answer().error, bhttp::error::partial_message);
  EXPECT_EQ(serving.warned("did not answer a read in 2000 ms; the connection is closed"), 1u) << serving.sink->text();
  taken.get();
}

// The deadline has passed and its end is on its way, but the source's answer comes first: that answer stands, and the
// deadline, which can no longer be called off, ends nothing.
TEST(HttpRepresentation, AnAnswerAheadOfADeadlineAlreadyPassedStands) {
  test::SteppedTime* clock = nullptr;
  ServeOptions options;
  options.read_deadline = 2s;
  const auto source = std::make_shared<ScriptedSource>("abc", [&clock](uint64_t, size_t, const asio::any_io_executor& executor, const Done& done) {
    // In one turn of the read's executor: the deadline's end is posted behind this turn, and the answer is given in it.
    asio::post(executor, [&clock, done] {
      clock->advance(2s);
      done(Read::success("abc"));
    });
    return true;
  });
  Serving serving(of(source), options);
  clock = &serving.time;
  const auto got = ask(serving);
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.result(), Status::ok);
  EXPECT_EQ(got.response.body(), "abc");
  EXPECT_EQ(serving.warned("did not answer a read"), 0u) << serving.sink->text();
}

// Each read has the whole of its deadline, and one that answers in time is no fault however many there are.
TEST(HttpRepresentation, EachReadHasItsOwnDeadline) {
  test::SteppedTime* clock = nullptr;
  ServeOptions options;
  options.piece_bytes = 1000;
  options.read_deadline = 2s;
  const auto source =
      std::make_shared<ScriptedSource>(pattern(4000), [&clock](uint64_t offset, size_t room, const asio::any_io_executor& executor, const Done& done) {
        clock->advance(1500ms);
        contract::answer_now<Read>(executor, done, Read::success(pattern(4000).substr(offset, room)));
        return true;
      });
  Serving serving(of(source), options);
  clock = &serving.time;
  const auto got = ask(serving);
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.body(), pattern(4000));
}

// The handler bound does not run during a read with a deadline, which may be the longer.
TEST(HttpRepresentation, AReadsDeadlineMayBeLongerThanTheHandlerBound) {
  auto held = std::make_shared<Held>();
  ServeOptions options;
  options.read_deadline = 10s;
  RouteOptions bounds;
  bounds.handler_idle = 1s;
  Serving serving(of(std::make_shared<ScriptedSource>("abc", Held::at(0, held))), options, bounds);
  Client client(serving);
  client.send("GET");
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(5s);
  taken.get()(Read::success("abc"));
  const auto got = client.answer();
  ASSERT_FALSE(got.error) << got.error.message();
  EXPECT_EQ(got.response.body(), "abc");
}

// It runs again for the connection's next request.
TEST(HttpRepresentation, TheHandlerBoundRunsAgainForTheNextRequest) {
  auto held = std::make_shared<Held>();
  auto calls = std::make_shared<std::atomic<int>>(0);
  const auto prompt = std::make_shared<ScriptedSource>("first");
  const auto silent = std::make_shared<ScriptedSource>("abc", Held::at(0, held));
  ServeOptions timed;
  timed.read_deadline = 10s;
  RouteOptions bounds;
  bounds.handler_idle = 1s;
  Serving serving(Handler([=](std::shared_ptr<Exchange> exchange) {
                    if (calls->fetch_add(1) == 0) return exchange->serve(of(prompt), timed);
                    exchange->serve(of(silent));
                  }),
                  bounds);
  Client client(serving);
  EXPECT_EQ(client.ask("GET").response.body(), "first");
  client.send("GET");
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(1s);
  EXPECT_EQ(client.answer().error, bhttp::error::end_of_stream);
  taken.get();
}

// With no read deadline the handler bound alone governs, and closes the connection unanswered.
TEST(HttpRepresentation, WithNoReadDeadlineTheHandlerBoundGoverns) {
  auto held = std::make_shared<Held>();
  RouteOptions bounds;
  bounds.handler_idle = 1s;
  Serving serving(of(std::make_shared<ScriptedSource>("abc", Held::at(0, held))), {}, bounds);
  Client client(serving);
  client.send("GET");
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(1s);
  EXPECT_EQ(client.answer().error, bhttp::error::end_of_stream);
  taken.get();
}

// The route's total holds during a read with a deadline. What the source says after is dropped, and it is let go.
TEST(HttpRepresentation, TheWholeBoundHoldsDuringARead) {
  auto held = std::make_shared<Held>();
  auto source = std::make_shared<ScriptedSource>("abc", Held::at(0, held));
  const std::weak_ptr<ScriptedSource> kept = source;
  ServeOptions options;
  options.read_deadline = 10s;
  RouteOptions bounds;
  bounds.total = 1s;
  Serving serving(Handler([source = std::exchange(source, nullptr), options](std::shared_ptr<Exchange> exchange) mutable {
                    exchange->serve(of(std::exchange(source, nullptr)), options);
                  }),
                  bounds);
  Client client(serving);
  client.send("GET");
  auto taken = held->taken.get_future();
  ASSERT_EQ(taken.wait_for(10s), std::future_status::ready);
  serving.time.advance(1s);
  EXPECT_TRUE(client.answer().error);
  const auto strong = kept.lock();
  ASSERT_TRUE(strong);
  taken.get()(Read::success("abc"));
  EXPECT_EQ(serving.warned("GET /thing: "), 0u) << serving.sink->text();
  EXPECT_EQ(strong->reads(), 1u);
}

// --- A file -----------------------------------------------------------------------------------

// A file whose reads the test answers.
class ScriptedFile final : public storage::File {
 public:
  using Script = std::function<storage::Result<size_t>(uint64_t offset, std::span<uint8_t> into)>;
  explicit ScriptedFile(Script script) : _script(std::move(script)) {}
  storage::Result<size_t> read_at(uint64_t offset, std::span<uint8_t> into) override { return _script(offset, into); }
  storage::Result<size_t> write_at(uint64_t, std::span<const uint8_t>) override { return refused(); }
  storage::Result<size_t> append(std::span<const uint8_t>) override { return refused(); }
  storage::Result<void> truncate(uint64_t) override { return refused(); }
  storage::Result<uint64_t> size() override { return refused(); }
  storage::Result<void> sync() override { return refused(); }
  storage::Result<void> close() override { return {}; }

 private:
  static storage::Error refused() { return {"write", "/file", EROFS, storage::ErrorClass::denied}; }
  const Script _script;
};

std::unique_ptr<storage::File> holding(const std::string& bytes) {
  return std::make_unique<ScriptedFile>([bytes](uint64_t offset, std::span<uint8_t> into) -> storage::Result<size_t> {
    const auto piece = bytes.substr(std::min<size_t>(offset, bytes.size()), into.size());
    std::copy(piece.begin(), piece.end(), into.begin());
    return piece.size();
  });
}

// Test 8: the device is read on `blocking` and the answer posted to the read's own executor. Both run only here.
TEST(HttpFileSource, ReadsOnBlockingAndAnswersOnTheReadsExecutor) {
  asio::io_context blocking;
  asio::io_context answers;
  FileSource source(holding(pattern(100)), 100, blocking.get_executor());
  EXPECT_EQ(source.length(), 100u);
  std::optional<Read> got;
  source.read(90, 64, answers.get_executor(), [&](Read read) { got = std::move(read); });
  EXPECT_EQ(answers.poll(), 0u) << "nothing to say before the device is read";
  EXPECT_FALSE(got);
  EXPECT_EQ(blocking.poll(), 1u);
  EXPECT_FALSE(got) << "answered on the blocking executor";
  answers.restart();
  EXPECT_EQ(answers.poll(), 1u);
  ASSERT_TRUE(got);
  ASSERT_TRUE(got->ok()) << got->message;
  EXPECT_EQ(got->value, pattern(100).substr(90));
}

// With no blocking executor the read's own does both, and still never inline.
TEST(HttpFileSource, WithNoBlockingExecutorReadsOnTheReadsOwn) {
  asio::io_context answers;
  FileSource source(holding("abc"), 3, {});
  std::optional<Read> got;
  source.read(0, 64, answers.get_executor(), [&](Read read) { got = std::move(read); });
  EXPECT_FALSE(got);
  answers.run();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->value, "abc");
}

// At the end, and past it, an empty piece and no read of the device; a file cut short gives what it has.
TEST(HttpFileSource, TheEndIsAnEmptyPieceAndAFileCutShortGivesWhatItHas) {
  const auto read = [](uint64_t length, uint64_t offset, bool device) {
    asio::io_context answers;
    FileSource source(device ? holding("abc") : std::make_unique<ScriptedFile>([](uint64_t, std::span<uint8_t>) -> storage::Result<size_t> {
                        ADD_FAILURE() << "the device was read";
                        return size_t{0};
                      }),
                      length, {});
    std::optional<Read> got;
    source.read(offset, 64, answers.get_executor(), [&](Read piece) { got = std::move(piece); });
    answers.run();
    return got.value();
  };
  for (const uint64_t offset : {3, 4}) {
    const auto got = read(3, offset, false);
    EXPECT_TRUE(got.ok());
    EXPECT_EQ(got.value, "");
  }
  const auto cut = read(10, 0, true);
  EXPECT_TRUE(cut.ok());
  EXPECT_EQ(cut.value, "abc");
}

TEST(HttpFileSource, AStorageFaultIsTold) {
  using storage::ErrorClass;
  const std::vector<std::pair<ErrorClass, Fault>> cases{
      {ErrorClass::absent, Fault::not_found}, {ErrorClass::denied, Fault::refused}, {ErrorClass::busy, Fault::unavailable}, {ErrorClass::io, Fault::failed},
      {ErrorClass::no_room, Fault::failed},   {ErrorClass::exists, Fault::failed},  {ErrorClass::other, Fault::failed}};
  for (const auto& [kind, fault] : cases) {
    SCOPED_TRACE(storage::class_name(kind));
    const storage::Error error{"read", "/file", EIO, kind};
    asio::io_context answers;
    FileSource source(std::make_unique<ScriptedFile>([&error](uint64_t, std::span<uint8_t>) -> storage::Result<size_t> { return error; }), 3, {});
    std::optional<Read> got;
    source.read(0, 64, answers.get_executor(), [&](Read read) { got = std::move(read); });
    answers.run();
    ASSERT_TRUE(got);
    EXPECT_FALSE(got->ok());
    EXPECT_EQ(got->fault, fault);
    EXPECT_EQ(got->message, storage::describe(error));
  }
}

// A read under way outlives its source.
TEST(HttpFileSource, AReadUnderWayOutlivesItsSource) {
  asio::io_context blocking;
  asio::io_context answers;
  std::optional<Read> got;
  {
    FileSource source(holding("abc"), 3, blocking.get_executor());
    source.read(0, 64, answers.get_executor(), [&](Read read) { got = std::move(read); });
  }
  blocking.run();
  answers.run();
  ASSERT_TRUE(got);
  EXPECT_EQ(got->value, "abc");
}

}  // namespace
}  // namespace dannan::http
