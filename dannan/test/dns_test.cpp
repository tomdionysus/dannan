//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The DNS client (0.13.0; TODO/2026-11-29-dns-client.md): the wire, read and written, compression
// bounded; resolv.conf read; and a resolver against a fake server on loopback: answers, no such
// name against no data against an outage against a timeout, CNAMEs, search domains, truncation to
// TCP, a reply from the wrong server ignored, the cache, RFC 8305's order and a confirmed reverse.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/dns/resolver.h"
#include "dannan/dns/wire.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
dannan::crypto::openssl::SystemEntropy real_entropy;
dannan::storage::PosixFileSystem real_files;
}  // namespace

namespace dannan::dns {
namespace {

namespace asio = boost::asio;
using udp = asio::ip::udp;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

// --- Building replies by hand ------------------------------------------------

void put16(std::vector<uint8_t>& out, uint16_t value) {
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
  put16(out, static_cast<uint16_t>(value >> 16));
  put16(out, static_cast<uint16_t>(value));
}
void put_name(std::vector<uint8_t>& out, const std::string& name) {
  size_t from = 0;
  while (from < name.size()) {
    const auto dot = name.find('.', from);
    const auto label = name.substr(from, dot == std::string::npos ? std::string::npos : dot - from);
    out.push_back(static_cast<uint8_t>(label.size()));
    out.insert(out.end(), label.begin(), label.end());
    if (dot == std::string::npos) break;
    from = dot + 1;
  }
  out.push_back(0);
}

// A record as the fake server writes it: its owner, type, TTL and data already encoded.
struct Raw {
  std::string name;
  Type type;
  uint32_t ttl;
  std::vector<uint8_t> data;
};
Raw a(const std::string& name, const std::string& address, uint32_t ttl = 300) {
  const auto bytes = asio::ip::make_address_v4(address).to_bytes();
  return {name, Type::a, ttl, {bytes.begin(), bytes.end()}};
}
Raw aaaa(const std::string& name, const std::string& address, uint32_t ttl = 300) {
  const auto bytes = asio::ip::make_address_v6(address).to_bytes();
  return {name, Type::aaaa, ttl, {bytes.begin(), bytes.end()}};
}
Raw named(const std::string& name, Type type, const std::string& target, uint32_t ttl = 300) {
  std::vector<uint8_t> data;
  put_name(data, target);
  return {name, type, ttl, data};
}
Raw soa(const std::string& name, uint32_t minimum) {
  std::vector<uint8_t> data;
  put_name(data, "ns." + name);
  put_name(data, "admin." + name);
  for (const uint32_t value : {1u, 3600u, 600u, 86400u, minimum}) put32(data, value);
  return {name, Type::soa, minimum, data};
}

struct Reply {
  Reply() = default;
  Reply(uint8_t r, std::vector<Raw> a, std::vector<Raw> au) : rcode(r), answers(std::move(a)), authority(std::move(au)) {}
  uint8_t rcode = 0;
  std::vector<Raw> answers;
  std::vector<Raw> authority;
  bool truncate = false;
};

std::vector<uint8_t> encode_reply(uint16_t id, const std::string& question, Type type, const Reply& reply, bool truncated) {
  std::vector<uint8_t> out;
  put16(out, id);
  put16(out, static_cast<uint16_t>(0x8180 | reply.rcode | (truncated ? 0x0200 : 0)));
  put16(out, 1);
  put16(out, truncated ? 0 : static_cast<uint16_t>(reply.answers.size()));
  put16(out, truncated ? 0 : static_cast<uint16_t>(reply.authority.size()));
  put16(out, 0);
  put_name(out, question);
  put16(out, static_cast<uint16_t>(type));
  put16(out, 1);
  if (truncated) return out;
  for (const auto* section : {&reply.answers, &reply.authority})
    for (const auto& record : *section) {
      put_name(out, record.name);
      put16(out, static_cast<uint16_t>(record.type));
      put16(out, 1);
      put32(out, record.ttl);
      put16(out, static_cast<uint16_t>(record.data.size()));
      out.insert(out.end(), record.data.begin(), record.data.end());
    }
  return out;
}

// UDP and TCP on one loopback port, `first` tried before any other. A port free for UDP need not
// be free for TCP (another process on a shared build machine may hold it), so a pair that does
// not bind whole is given up and a fresh one tried.
uint16_t bind_pair(udp::socket& datagram, tcp::acceptor& acceptor, uint16_t first = 0) {
  const auto loopback = asio::ip::make_address("127.0.0.1");
  for (int attempt = 0; attempt < 64; ++attempt) {
    boost::system::error_code error;
    datagram.open(udp::v4());
    datagram.bind({loopback, attempt == 0 ? first : uint16_t{0}}, error);
    if (!error) {
      const auto port = datagram.local_endpoint().port();
      acceptor.open(tcp::v4());
      acceptor.set_option(tcp::acceptor::reuse_address(true));
      acceptor.bind({loopback, port}, error);
      if (!error) acceptor.listen(asio::socket_base::max_listen_connections, error);
      if (!error) return port;
      acceptor.close();
    }
    datagram.close();
  }
  throw std::runtime_error("no loopback port was free for both UDP and TCP");
}

// A DNS server on loopback, UDP and TCP on one port, answering from a table by name and type.
// Silent for a name it does not hold unless told otherwise; counts the questions it is asked.
struct FakeServer {
  asio::io_context io;
  udp::socket datagram{io};
  tcp::acceptor acceptor{io};
  uint16_t port = bind_pair(datagram, acceptor);
  std::mutex mutex;
  std::map<std::pair<std::string, Type>, Reply> table;
  std::vector<uint16_t> ids;  // of every question, in the order asked
  std::atomic<int> asked{0};
  std::atomic<int> over_tcp{0};
  // An answer from somewhere else first: the same reply, sent from a second socket.
  bool spoof = false;
  udp::socket spoofer{io, udp::endpoint(asio::ip::make_address("127.0.0.1"), 0)};
  std::array<uint8_t, 512> buffer{};
  udp::endpoint from;
  std::thread thread;

  FakeServer() {
    receive();
    accept();
    thread = std::thread([this] { io.run(); });
  }
  ~FakeServer() {
    io.stop();
    thread.join();
  }
  udp::endpoint endpoint() const { return datagram.local_endpoint(); }
  void set(const std::string& name, Type type, Reply reply) {
    std::lock_guard lock(mutex);
    table[{name, type}] = std::move(reply);
  }
  std::optional<std::vector<uint8_t>> answer(std::span<const uint8_t> query, bool by_stream) {
    const auto message = decode_message(query);
    ++asked;
    std::lock_guard lock(mutex);
    ids.push_back(message.id);
    const auto found = table.find({message.question, message.question_type});
    if (found == table.end()) return std::nullopt;
    return encode_reply(message.id, message.question, message.question_type, found->second, found->second.truncate && !by_stream);
  }
  void receive() {
    datagram.async_receive_from(asio::buffer(buffer), from, [this](const boost::system::error_code& error, size_t size) {
      if (error) return;
      if (const auto reply = answer(std::span(buffer.data(), size), false)) {
        if (spoof) spoofer.send_to(asio::buffer(*reply), from);
        datagram.send_to(asio::buffer(*reply), from);
      }
      receive();
    });
  }
  void accept() {
    acceptor.async_accept([this](const boost::system::error_code& error, tcp::socket socket) {
      if (error) return;
      ++over_tcp;
      std::array<uint8_t, 2> length{};
      asio::read(socket, asio::buffer(length));
      std::vector<uint8_t> query((size_t{length[0]} << 8) | length[1]);
      asio::read(socket, asio::buffer(query));
      if (const auto reply = answer(query, true)) {
        std::vector<uint8_t> framed{static_cast<uint8_t>(reply->size() >> 8), static_cast<uint8_t>(reply->size())};
        framed.insert(framed.end(), reply->begin(), reply->end());
        asio::write(socket, asio::buffer(framed));
      }
      accept();
    });
  }
};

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

ResolverOptions to(const FakeServer& server) {
  ResolverOptions options;
  options.time = &real_time;
  options.entropy = &real_entropy;
  options.files = &real_files;
  options.servers = {server.endpoint()};
  options.resolv_conf = "/nonexistent";
  options.try_timeout = 300ms;
  options.attempts = 1;
  return options;
}

// The fake server's own footing: a port another socket holds for TCP is passed over, not thrown
// on (the 0.13.0 TSan gate on a shared Pi failed here once, with "bind: Address already in use").
TEST(DnsFakeServer, APortHeldForTcpIsPassedOver) {
  asio::io_context io;
  tcp::acceptor holder{io, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)};
  const auto held = holder.local_endpoint().port();
  udp::socket datagram{io};
  tcp::acceptor acceptor{io};
  const auto port = bind_pair(datagram, acceptor, held);
  EXPECT_NE(port, held);
  EXPECT_EQ(datagram.local_endpoint().port(), port);
  EXPECT_EQ(acceptor.local_endpoint().port(), port);
}

template <typename Call>
Answer wait_for(Call call) {
  std::promise<Answer> promise;
  call([&](Answer answer) { promise.set_value(std::move(answer)); });
  auto future = promise.get_future();
  EXPECT_EQ(future.wait_for(10s), std::future_status::ready);
  return future.get();
}

// --- The wire ----------------------------------------------------------------

TEST(DnsWire, AQueryAndAReplyRoundTrip) {
  const auto query = encode_query(0x1234, "Example.ORG.", Type::srv);
  const auto parsed = decode_message(query);
  EXPECT_EQ(parsed.id, 0x1234);
  EXPECT_FALSE(parsed.response);
  EXPECT_EQ(parsed.question, "example.org");
  EXPECT_EQ(parsed.question_type, Type::srv);
  Reply reply;
  reply.answers = {a("example.org", "192.0.2.1", 60), aaaa("example.org", "2001:db8::1", 90)};
  const auto bytes = encode_reply(7, "example.org", Type::a, reply, false);
  const auto message = decode_message(bytes);
  ASSERT_EQ(message.answers.size(), 2u);
  EXPECT_EQ(std::get<asio::ip::address>(message.answers[0].data), asio::ip::make_address("192.0.2.1"));
  EXPECT_EQ(message.answers[1].ttl, 90u);
  EXPECT_THROW(encode_query(1, std::string(64, 'a') + ".org", Type::a), std::invalid_argument);
  EXPECT_THROW(encode_query(1, "a..org", Type::a), std::invalid_argument);
}

TEST(DnsWire, CompressionPointersMayOnlyPointBack) {
  // A reply whose answer's owner is a pointer to the question's name.
  auto bytes = encode_reply(1, "example.org", Type::a, Reply{}, false);
  bytes[7] = 1;  // one answer
  bytes.insert(bytes.end(), {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 10, 0, 0, 1});
  EXPECT_EQ(decode_message(bytes).answers.at(0).name, "example.org");
  // A pointer to itself, or forward, never loops: it is refused.
  auto looping = encode_reply(1, "example.org", Type::a, Reply{}, false);
  looping[7] = 1;
  const auto at = looping.size();
  looping.insert(looping.end(), {0xC0, static_cast<uint8_t>(at), 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 10, 0, 0, 1});
  EXPECT_THROW(decode_message(looping), WireError);
  auto short_data = encode_reply(1, "example.org", Type::a, Reply{}, false);
  short_data[7] = 1;
  short_data.insert(short_data.end(), {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 3, 10, 0, 0});
  EXPECT_THROW(decode_message(short_data), WireError);
  EXPECT_THROW(decode_message(std::vector<uint8_t>{0, 1, 2}), WireError);
}

TEST(DnsWire, EveryRecordTypeIsRead) {
  Reply reply;
  std::vector<uint8_t> srv;
  for (const uint16_t value : {uint16_t{10}, uint16_t{60}, uint16_t{5060}}) put16(srv, value);
  put_name(srv, "sip.example.org");
  std::vector<uint8_t> naptr;
  put16(naptr, 100);
  put16(naptr, 10);
  for (const std::string text : {"S", "SIP+D2U", ""}) {
    naptr.push_back(static_cast<uint8_t>(text.size()));
    naptr.insert(naptr.end(), text.begin(), text.end());
  }
  put_name(naptr, "_sip._udp.example.org");
  std::vector<uint8_t> txt{3, 'o', 'n', 'e', 3, 't', 'w', 'o'};
  std::vector<uint8_t> mx;
  put16(mx, 5);
  put_name(mx, "mail.example.org");
  reply.answers = {{"example.org", Type::srv, 1, srv},
                   {"example.org", Type::naptr, 1, naptr},
                   {"example.org", Type::txt, 1, txt},
                   {"example.org", Type::mx, 1, mx},
                   named("example.org", Type::ns, "ns1.example.org"),
                   {"example.org", static_cast<Type>(99), 1, {1, 2, 3}}};
  reply.authority = {soa("example.org", 30)};
  const auto message = decode_message(encode_reply(1, "example.org", Type::srv, reply, false));
  EXPECT_EQ(std::get<Srv>(message.answers[0].data), (Srv{10, 60, 5060, "sip.example.org"}));
  EXPECT_EQ(std::get<Naptr>(message.answers[1].data), (Naptr{100, 10, "S", "SIP+D2U", "", "_sip._udp.example.org"}));
  EXPECT_EQ(std::get<Txt>(message.answers[2].data).strings, (std::vector<std::string>{"one", "two"}));
  EXPECT_EQ(std::get<Mx>(message.answers[3].data), (Mx{5, "mail.example.org"}));
  EXPECT_EQ(std::get<std::string>(message.answers[4].data), "ns1.example.org");
  EXPECT_EQ(std::get<Other>(message.answers[5].data).bytes, (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_EQ(std::get<Soa>(message.authority[0].data).minimum, 30u);
  EXPECT_EQ(type_name(Type::naptr), "NAPTR");
  EXPECT_EQ(type_name(static_cast<Type>(99)), "TYPE99");
}

TEST(DnsWire, AReverseNameIsWrittenByFamily) {
  EXPECT_EQ(reverse_name(asio::ip::make_address("192.0.2.5")), "5.2.0.192.in-addr.arpa");
  EXPECT_EQ(reverse_name(asio::ip::make_address("2001:db8::1")), "1.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.8.b.d.0.1.0.0.2.ip6.arpa");
}

TEST(DnsResolvConf, ServersSearchAndOptionsAreRead) {
  const auto read = read_resolv_conf(
      "# a comment\nnameserver 10.0.0.53\nnameserver 2001:db8::53\nsearch Corp.example lab.example\noptions ndots:2 timeout:3 attempts:9 rotate\n");
  ASSERT_EQ(read.servers.size(), 2u);
  EXPECT_EQ(read.servers[0], udp::endpoint(asio::ip::make_address("10.0.0.53"), 53));
  EXPECT_EQ(read.search, (std::vector<std::string>{"corp.example", "lab.example"}));
  EXPECT_EQ(read.ndots, 2u);
  EXPECT_EQ(read.try_timeout, 3s);
  EXPECT_EQ(read.attempts, 5u);
  EXPECT_EQ(read_resolv_conf("domain one.example\nsearch two.example\n").search, (std::vector<std::string>{"two.example"}));
  EXPECT_TRUE(read_resolv_conf("nameserver not-an-address\n").servers.empty());
}

// --- The resolver ------------------------------------------------------------

TEST(DnsResolver, AnswersNoSuchNameNoDataAndAnOutageAreToldApart) {
  FakeServer server;
  server.set("www.example.org", Type::a, {0, {a("www.example.org", "192.0.2.10")}, {}});
  server.set("missing.example.org", Type::a, {3, {}, {soa("example.org", 60)}});
  server.set("www.example.org", Type::txt, {0, {}, {soa("example.org", 60)}});
  server.set("broken.example.org", Type::a, {2, {}, {}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto ask = [&](const std::string& name, Type type) {
    return wait_for([&](auto done) { resolver.query(name, type, 2s, io.context.get_executor(), done); });
  };
  const auto found = ask("www.example.org", Type::a);
  EXPECT_EQ(found.status, Status::answered);
  ASSERT_EQ(found.records.size(), 1u);
  EXPECT_EQ(std::get<asio::ip::address>(found.records[0].data), asio::ip::make_address("192.0.2.10"));
  EXPECT_EQ(ask("missing.example.org", Type::a).status, Status::no_such_name);
  EXPECT_EQ(ask("www.example.org", Type::txt).status, Status::no_data);
  EXPECT_EQ(ask("broken.example.org", Type::a).status, Status::unavailable);
  EXPECT_EQ(ask("silent.example.org", Type::a).status, Status::unavailable);
  auto quick = to(server);
  quick.try_timeout = 5s;
  Resolver patient(io.context.get_executor(), quick);
  const auto late = wait_for([&](auto done) { patient.query("silent.example.org", Type::a, 200ms, io.context.get_executor(), done); });
  EXPECT_EQ(late.status, Status::timed_out);
}

TEST(DnsResolver, AnAnswerIsCachedForItsTtlAndANegativeOneForItsSoa) {
  FakeServer server;
  server.set("www.example.org", Type::a, {0, {a("www.example.org", "192.0.2.10", 300)}, {}});
  server.set("missing.example.org", Type::a, {3, {}, {soa("example.org", 60)}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto ask = [&](const std::string& name) { return wait_for([&](auto done) { resolver.query(name, Type::a, 2s, io.context.get_executor(), done); }); };
  EXPECT_FALSE(ask("www.example.org").from_cache);
  EXPECT_TRUE(ask("WWW.example.org.").from_cache);
  EXPECT_EQ(ask("missing.example.org").status, Status::no_such_name);
  const auto again = ask("missing.example.org");
  EXPECT_EQ(again.status, Status::no_such_name);
  EXPECT_TRUE(again.from_cache);
  EXPECT_EQ(server.asked.load(), 2);
}

TEST(DnsResolver, CnamesAreFollowedWithinAReplyAndAcrossReplies) {
  FakeServer server;
  server.set("alias.example.org", Type::a, {0, {named("alias.example.org", Type::cname, "real.example.org"), a("real.example.org", "192.0.2.20")}, {}});
  server.set("far.example.org", Type::a, {0, {named("far.example.org", Type::cname, "elsewhere.example.net")}, {}});
  server.set("elsewhere.example.net", Type::a, {0, {a("elsewhere.example.net", "192.0.2.30")}, {}});
  server.set("loop.example.org", Type::a, {0, {named("loop.example.org", Type::cname, "loop.example.org")}, {}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto ask = [&](const std::string& name) { return wait_for([&](auto done) { resolver.query(name, Type::a, 2s, io.context.get_executor(), done); }); };
  const auto within = ask("alias.example.org");
  ASSERT_EQ(within.records.size(), 1u);
  EXPECT_EQ(within.records[0].name, "real.example.org");
  const auto across = ask("far.example.org");
  ASSERT_EQ(across.status, Status::answered);
  EXPECT_EQ(std::get<asio::ip::address>(across.records[0].data), asio::ip::make_address("192.0.2.30"));
  const auto looping = ask("loop.example.org");
  EXPECT_EQ(looping.status, Status::unavailable);
  EXPECT_NE(looping.why.find("CNAMEs"), std::string::npos) << looping.why;
}

TEST(DnsResolver, SearchDomainsAreTriedForAShortName) {
  FakeServer server;
  server.set("db.corp.example", Type::a, {0, {a("db.corp.example", "10.1.1.1")}, {}});
  server.set("db.lab.example", Type::a, {3, {}, {}});
  Io io;
  auto options = to(server);
  options.search = {"lab.example", "corp.example"};
  Resolver resolver(io.context.get_executor(), options);
  const auto found = wait_for([&](auto done) { resolver.query("db", Type::a, 2s, io.context.get_executor(), done); });
  ASSERT_EQ(found.status, Status::answered);
  EXPECT_EQ(found.records[0].name, "db.corp.example");
  // An absolute name is asked as it is.
  const auto absolute = wait_for([&](auto done) { resolver.query("db.", Type::a, 2s, io.context.get_executor(), done); });
  EXPECT_NE(absolute.status, Status::answered);
}

TEST(DnsResolver, ATruncatedReplyIsAskedAgainOverTcp) {
  FakeServer server;
  Reply big;
  big.truncate = true;
  for (int i = 1; i <= 3; ++i) big.answers.push_back(a("many.example.org", "192.0.2." + std::to_string(i)));
  server.set("many.example.org", Type::a, big);
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto found = wait_for([&](auto done) { resolver.query("many.example.org", Type::a, 2s, io.context.get_executor(), done); });
  ASSERT_EQ(found.status, Status::answered);
  EXPECT_EQ(found.records.size(), 3u);
  EXPECT_EQ(server.over_tcp.load(), 1);
}

TEST(DnsResolver, AReplyFromAnotherAddressIsIgnored) {
  FakeServer server;
  server.spoof = true;
  server.set("www.example.org", Type::a, {0, {a("www.example.org", "192.0.2.10")}, {}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto found = wait_for([&](auto done) { resolver.query("www.example.org", Type::a, 2s, io.context.get_executor(), done); });
  EXPECT_EQ(found.status, Status::answered);
}

TEST(DnsResolver, TheNextServerIsAskedWhenOneFails) {
  FakeServer broken;
  broken.set("www.example.org", Type::a, {5, {}, {}});
  FakeServer working;
  working.set("www.example.org", Type::a, {0, {a("www.example.org", "192.0.2.10")}, {}});
  Io io;
  auto options = to(broken);
  options.servers.push_back(working.endpoint());
  Resolver resolver(io.context.get_executor(), options);
  const auto found = wait_for([&](auto done) { resolver.query("www.example.org", Type::a, 2s, io.context.get_executor(), done); });
  EXPECT_EQ(found.status, Status::answered);
  EXPECT_EQ(broken.asked.load(), 1);
}

TEST(DnsResolver, AddressesComeInRfc8305OrderAndALiteralAnswersItself) {
  FakeServer server;
  server.set("dual.example.org", Type::aaaa, {0, {aaaa("dual.example.org", "2001:db8::1"), aaaa("dual.example.org", "2001:db8::2")}, {}});
  server.set("dual.example.org", Type::a, {0, {a("dual.example.org", "192.0.2.1")}, {}});
  server.set("four.example.org", Type::aaaa, {0, {}, {soa("example.org", 60)}});
  server.set("four.example.org", Type::a, {0, {a("four.example.org", "192.0.2.4")}, {}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto dual = wait_for([&](auto done) { resolver.addresses("dual.example.org", 2s, io.context.get_executor(), done); });
  ASSERT_EQ(dual.records.size(), 3u);
  EXPECT_EQ(std::get<asio::ip::address>(dual.records[0].data), asio::ip::make_address("2001:db8::1"));
  EXPECT_EQ(std::get<asio::ip::address>(dual.records[1].data), asio::ip::make_address("192.0.2.1"));
  EXPECT_EQ(std::get<asio::ip::address>(dual.records[2].data), asio::ip::make_address("2001:db8::2"));
  EXPECT_EQ(wait_for([&](auto done) { resolver.addresses("four.example.org", 2s, io.context.get_executor(), done); }).records.size(), 1u);
  const auto literal = wait_for([&](auto done) { resolver.addresses("[2001:db8::9]", 2s, io.context.get_executor(), done); });
  ASSERT_EQ(literal.status, Status::answered);
  EXPECT_EQ(std::get<asio::ip::address>(literal.records[0].data), asio::ip::make_address("2001:db8::9"));
  const auto before = server.asked.load();
  (void)wait_for([&](auto done) { resolver.addresses("10.0.0.1", 2s, io.context.get_executor(), done); });
  EXPECT_EQ(server.asked.load(), before);
}

TEST(DnsResolver, AReverseLookupIsConfirmedForward) {
  FakeServer server;
  server.set("5.2.0.192.in-addr.arpa", Type::ptr,
             {0, {named("5.2.0.192.in-addr.arpa", Type::ptr, "host.example.org"), named("5.2.0.192.in-addr.arpa", Type::ptr, "liar.example.org")}, {}});
  server.set("host.example.org", Type::a, {0, {a("host.example.org", "192.0.2.5")}, {}});
  server.set("host.example.org", Type::aaaa, {0, {}, {}});
  server.set("liar.example.org", Type::a, {0, {a("liar.example.org", "198.51.100.1")}, {}});
  server.set("liar.example.org", Type::aaaa, {0, {}, {}});
  server.set("6.2.0.192.in-addr.arpa", Type::ptr, {0, {named("6.2.0.192.in-addr.arpa", Type::ptr, "liar.example.org")}, {}});
  Io io;
  Resolver resolver(io.context.get_executor(), to(server));
  const auto confirmed = wait_for([&](auto done) { resolver.reverse(asio::ip::make_address("192.0.2.5"), 2s, io.context.get_executor(), done); });
  ASSERT_EQ(confirmed.status, Status::answered);
  ASSERT_EQ(confirmed.records.size(), 1u);
  EXPECT_EQ(std::get<std::string>(confirmed.records[0].data), "host.example.org");
  const auto unconfirmed = wait_for([&](auto done) { resolver.reverse(asio::ip::make_address("192.0.2.6"), 2s, io.context.get_executor(), done); });
  EXPECT_EQ(unconfirmed.status, Status::no_such_name);
}

TEST(DnsResolver, WithoutServersItRefusesToBeMade) {
  Io io;
  ResolverOptions none;
  none.time = &real_time;
  none.entropy = &real_entropy;
  none.files = &real_files;
  none.resolv_conf = "/nonexistent";
  EXPECT_THROW(Resolver(io.context.get_executor(), none), std::runtime_error);
}

// A port left out is the caller's mistake, said at once and by name.
TEST(DnsResolver, WithoutOneOfItsPortsItRefusesToBeMade) {
  FakeServer server;
  Io io;
  const auto refusal = [&](auto leave_out) -> std::string {
    auto options = to(server);
    leave_out(options);
    try {
      Resolver resolver(io.context.get_executor(), options);
    } catch (const std::invalid_argument& error) {
      return error.what();
    }
    return "made";
  };
  EXPECT_NE(refusal([](ResolverOptions& options) { options.time = nullptr; }).find("ResolverOptions::time"), std::string::npos);
  EXPECT_NE(refusal([](ResolverOptions& options) { options.entropy = nullptr; }).find("ResolverOptions::entropy"), std::string::npos);
  EXPECT_NE(refusal([](ResolverOptions& options) { options.files = nullptr; }).find("ResolverOptions::files"), std::string::npos);
}

// Each question's id is two fresh bytes of the entropy given (RFC 5452: an id a stranger can guess
// lets it answer first).
TEST(DnsResolver, AQuestionsIdIsDrawnFromTheEntropyGiven) {
  FakeServer server;
  server.set("example.org", Type::a, {0, {a("example.org", "192.0.2.1")}, {}});
  server.set("example.com", Type::a, {0, {a("example.com", "192.0.2.2")}, {}});
  test::SeededEntropy entropy(11), same(11);
  auto options = to(server);
  options.entropy = &entropy;
  Io io;
  Resolver resolver(io.context.get_executor(), options);
  for (const auto* name : {"example.org", "example.com"})
    EXPECT_EQ(wait_for([&](auto done) { resolver.query(name, Type::a, 2s, io.context.get_executor(), done); }).status, Status::answered);
  std::vector<uint16_t> expected;
  for (int i = 0; i < 2; ++i) {
    std::array<uint8_t, 2> drawn{};
    same.fill(drawn);
    expected.push_back(static_cast<uint16_t>((drawn[0] << 8) | drawn[1]));
  }
  std::lock_guard lock(server.mutex);
  EXPECT_EQ(server.ids, expected);
}

// resolv.conf is read through the file system given: one that cannot be read names no server.
TEST(DnsResolver, ResolvConfIsReadThroughTheFileSystemGiven) {
  test::TempDir dir;
  const auto path = dir.path() / "resolv.conf";
  std::ofstream(path) << "nameserver 127.0.0.1\n";
  storage::FaultingFileSystem files(real_files);
  Io io;
  ResolverOptions options;
  options.time = &real_time;
  options.entropy = &real_entropy;
  options.files = &files;
  options.resolv_conf = path;
  EXPECT_NO_THROW(Resolver(io.context.get_executor(), options));
  files.arm({path, storage::opening_to_read, EACCES});
  EXPECT_THROW(Resolver(io.context.get_executor(), options), std::runtime_error);
}

}  // namespace
}  // namespace dannan::dns
