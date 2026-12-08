//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The PROXY protocol, version 2, at the listener (0.13.0, Ilmarinen behind HAProxy): the header
// parsed, its client made the stream's peer, required from a configured proxy and refused and
// counted without it, never read from anyone else.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include "dannan/listen/listener.h"
#include "dannan/listen/proxy.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
}  // namespace

namespace dannan::listen {
namespace {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

std::vector<uint8_t> header(uint8_t command, uint8_t family_protocol, std::vector<uint8_t> block) {
  std::vector<uint8_t> out{0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A, 0x51, 0x55, 0x49, 0x54, 0x0A};
  out.push_back(static_cast<uint8_t>(0x20 | command));
  out.push_back(family_protocol);
  out.push_back(static_cast<uint8_t>(block.size() >> 8));
  out.push_back(static_cast<uint8_t>(block.size()));
  out.insert(out.end(), block.begin(), block.end());
  return out;
}

// PROXY over TCP4: 203.0.113.9:4711 to 10.0.0.1:443.
std::vector<uint8_t> tcp4() { return header(1, 0x11, {203, 0, 113, 9, 10, 0, 0, 1, 0x12, 0x67, 0x01, 0xBB}); }

std::span<const uint8_t, proxy_v2_fixed> fixed_of(const std::vector<uint8_t>& bytes) {
  return std::span<const uint8_t, proxy_v2_fixed>(bytes.data(), proxy_v2_fixed);
}
std::span<const uint8_t> rest_of(const std::vector<uint8_t>& bytes) { return std::span(bytes).subspan(proxy_v2_fixed); }

TEST(ProxyProtocol, AVersionTwoHeaderNamesTheClient) {
  const auto v4 = tcp4();
  EXPECT_EQ(proxy_v2_length(fixed_of(v4)), 12u);
  EXPECT_EQ(proxy_v2_source(fixed_of(v4), rest_of(v4)), tcp::endpoint(asio::ip::make_address("203.0.113.9"), 4711));
  std::vector<uint8_t> six(36, 0);
  six[0] = 0x20;
  six[1] = 0x01;
  six[2] = 0x0d;
  six[3] = 0xb8;
  six[15] = 1;
  six[32] = 0x00;
  six[33] = 80;
  const auto v6 = header(1, 0x21, six);
  EXPECT_EQ(proxy_v2_source(fixed_of(v6), rest_of(v6)), tcp::endpoint(asio::ip::make_address("2001:db8::1"), 80));
  // LOCAL, UDP and UNSPEC leave the connection's own peer.
  const auto local = header(0, 0x00, {});
  EXPECT_FALSE(proxy_v2_source(fixed_of(local), rest_of(local)));
  const auto udp = header(1, 0x12, {203, 0, 113, 9, 10, 0, 0, 1, 0, 1, 0, 2});
  EXPECT_FALSE(proxy_v2_source(fixed_of(udp), rest_of(udp)));
  // TLVs past the addresses are skipped.
  auto with_tlv = tcp4();
  with_tlv[15] = 16;
  with_tlv.insert(with_tlv.end(), {0x04, 0x00, 0x01, 0x00});
  EXPECT_TRUE(proxy_v2_source(fixed_of(with_tlv), rest_of(with_tlv)));
}

TEST(ProxyProtocol, AnythingElseIsRefused) {
  auto bad = tcp4();
  bad[0] = 'P';
  EXPECT_THROW(proxy_v2_length(fixed_of(bad)), ProxyError);
  auto v1 = tcp4();
  v1[12] = 0x11;
  EXPECT_THROW(proxy_v2_length(fixed_of(v1)), ProxyError);
  auto command = tcp4();
  command[12] = 0x22;
  EXPECT_THROW(proxy_v2_length(fixed_of(command)), ProxyError);
  const auto short_block = header(1, 0x11, {1, 2, 3});
  EXPECT_THROW(proxy_v2_source(fixed_of(short_block), rest_of(short_block)), ProxyError);
  const auto v4 = tcp4();
  EXPECT_THROW(proxy_v2_source(fixed_of(v4), std::span(v4).subspan(proxy_v2_fixed, 4)), ProxyError);
}

struct Io {
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::thread thread{[this] { context.run(); }};
  ~Io() {
    work.reset();
    context.stop();
    thread.join();
  }
};

ListenerConfig behind_proxy(std::vector<Prefix> proxies) {
  ListenerConfig config;
  config.name = "proxied";
  config.host = "127.0.0.1";
  config.handshake_timeout = 300ms;
  config.proxies = std::move(proxies);
  return config;
}

TEST(ProxyProtocol, AProxysClientBecomesTheStreamsPeerAndTheBytesAfterAreTheProtocols) {
  Io io;
  StreamListener listener(io.context, behind_proxy({Prefix::parse("127.0.0.1")}), &real_time);
  std::promise<std::pair<tcp::endpoint, std::string>> seen;
  listener.start(io.context.get_executor(), [&](std::shared_ptr<Stream> stream) {
    auto buffer = std::make_shared<std::array<char, 5>>();
    asio::async_read(*stream, asio::buffer(*buffer),
                     [&, stream, buffer](boost::system::error_code, size_t size) { seen.set_value({stream->peer(), std::string(buffer->data(), size)}); });
  });
  asio::io_context client;
  tcp::socket socket(client);
  socket.connect({asio::ip::make_address("127.0.0.1"), listener.port()});
  auto bytes = tcp4();
  for (const char c : std::string("hello")) bytes.push_back(static_cast<uint8_t>(c));
  asio::write(socket, asio::buffer(bytes));
  auto future = seen.get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  const auto [peer, text] = future.get();
  EXPECT_EQ(peer, tcp::endpoint(asio::ip::make_address("203.0.113.9"), 4711));
  EXPECT_EQ(text, "hello");
  listener.stop();
}

TEST(ProxyProtocol, AProxyWithoutAGoodHeaderIsRefusedAndCounted) {
  Io io;
  StreamListener listener(io.context, behind_proxy({Prefix::parse("127.0.0.1")}), &real_time);
  std::atomic<int> handed{0};
  listener.start(io.context.get_executor(), [&](std::shared_ptr<Stream>) { ++handed; });
  const auto closed = [&](const std::string& first) {
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener.port()});
    if (!first.empty()) asio::write(socket, asio::buffer(first));
    char byte;
    boost::system::error_code error;
    socket.read_some(asio::buffer(&byte, 1), error);
    return static_cast<bool>(error);
  };
  EXPECT_TRUE(closed("GET / HTTP/1.1\r\n\r\n"));
  EXPECT_TRUE(closed(""));
  EXPECT_EQ(listener.counters().refused_proxy, 2u);
  EXPECT_EQ(handed.load(), 0);
  listener.stop();
}

TEST(ProxyProtocol, NoHeaderIsReadFromAPeerThatIsNotAProxy) {
  Io io;
  StreamListener listener(io.context, behind_proxy({Prefix::parse("10.9.9.9")}), &real_time);
  std::promise<tcp::endpoint> seen;
  listener.start(io.context.get_executor(), [&](std::shared_ptr<Stream> stream) { seen.set_value(stream->peer()); });
  asio::io_context client;
  tcp::socket socket(client);
  socket.connect({asio::ip::make_address("127.0.0.1"), listener.port()});
  auto future = seen.get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(future.get().address(), asio::ip::make_address("127.0.0.1"));
  listener.stop();
}

}  // namespace
}  // namespace dannan::listen
