//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <boost/asio/connect.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/http/server.h"
#include "dannan/http/signed_url.h"
#include "dannan/listen/listener.h"

namespace dannan::http {
namespace {

using boost::asio::ip::make_address;
using contract::Fault;
using std::chrono::milliseconds;
using std::chrono::seconds;
using Instant = std::chrono::system_clock::time_point;

constexpr int64_t expiry = 1'800'000'000;
const Instant before{seconds(expiry - 1)};
const auto someone = make_address("192.0.2.7");

crypto::Secret key(uint8_t fill, size_t size = 32) { return crypto::Secret(std::span<const uint8_t>(crypto::Bytes(size, fill))); }

struct Signing {
  crypto::openssl::EvpHmac mac{crypto::algorithm::sha3_256};
  UrlSigner signer;
  explicit Signing(uint8_t current = 1, const std::vector<uint8_t>& accepted = {}) : signer(mac, keys(current, accepted)) {}
  static UrlKeys keys(uint8_t current, const std::vector<uint8_t>& accepted) {
    UrlKeys out;
    out.current = key(current);
    for (const auto fill : accepted) out.accepted.push_back(key(fill));
    return out;
  }
  std::string url(const UrlGrant& grant, const std::string& path = {}) const { return (path.empty() ? grant.path : path) + "?" + signer.sign(grant); }
  contract::Outcome<UrlGrant> check(const std::string& target, Verb method = Verb::get, const boost::asio::ip::address& client = someone,
                                    Instant now = before) const {
    Request request;
    request.method(method);
    request.target(target);
    return signer.check(request, client, now);
  }
};

UrlGrant of(std::string path, bool prefix = false) {
  UrlGrant out;
  out.path = std::move(path);
  out.prefix = prefix;
  out.expires_unix_s = expiry;
  return out;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
  const auto at = text.find(from);
  EXPECT_NE(at, std::string::npos) << from << " in " << text;
  return at == std::string::npos ? text : text.replace(at, from.size(), to);
}

TEST(HttpSignedUrl, WhatOneSignerSignsAnotherWithItsKeyGrants) {
  auto grant = of("/files/a%20b");
  grant.query = {{"name", "résumé & co+.pdf"}, {"v", "1"}, {"v", "2"}, {"", "no name"}};
  grant.client = someone;
  const auto got = Signing().check(Signing().url(grant), Verb::get);
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_EQ(got.value.method, Verb::get);
  EXPECT_EQ(got.value.path, "/files/a%20b");
  EXPECT_FALSE(got.value.prefix);
  EXPECT_EQ(got.value.expires_unix_s, expiry);
  EXPECT_EQ(got.value.client, someone);
  EXPECT_EQ(got.value.query, grant.query);
  EXPECT_FALSE(got.value.open_query);
}

TEST(HttpSignedUrl, ItIsGoodUntilItsSecondAndNotAtIt) {
  const Signing signing;
  const auto url = signing.url(of("/a"));
  EXPECT_TRUE(signing.check(url, Verb::get, someone, Instant(seconds(expiry)) - milliseconds(1)).ok());
  const auto late = signing.check(url, Verb::get, someone, Instant(seconds(expiry)));
  EXPECT_EQ(late.fault, Fault::timed_out);
  EXPECT_EQ(late.message, "the URL has expired");
  EXPECT_EQ(late.value.path, "/a");
  // Before 1970 a part of a second is still in the second it is in.
  auto old = of("/a");
  old.expires_unix_s = -1;
  EXPECT_TRUE(signing.check(signing.url(old), Verb::get, someone, Instant(milliseconds(-1500))).ok());
  EXPECT_EQ(signing.check(signing.url(old), Verb::get, someone, Instant(milliseconds(-500))).fault, Fault::timed_out);
}

TEST(HttpSignedUrl, AnythingChangedIsRefused) {
  const Signing signing;
  auto grant = of("/a/b");
  grant.query = {{"v", "1"}, {"w", "2"}};
  grant.client = someone;
  const auto url = signing.url(grant);
  ASSERT_TRUE(signing.check(url).ok());
  const auto refused = [&](const std::string& target, Verb method = Verb::get, const boost::asio::ip::address& client = someone) {
    const auto got = signing.check(target, method, client);
    EXPECT_EQ(got.fault, Fault::refused) << target;
    EXPECT_EQ(got.message, "the signature is not of this URL with this method and client") << target;
    EXPECT_EQ(got.value.path, "") << target;
  };
  refused(url, Verb::post);
  refused(url, Verb::get, make_address("192.0.2.8"));
  refused(replaced(url, "dn-client=1&", ""));
  refused(replaced(url, "/a/b", "/a/c"));
  refused(replaced(url, "/a/b", "/a/b/"));
  refused(replaced(url, std::to_string(expiry), std::to_string(expiry + 1)));
  refused(replaced(url, "v=1", "v=2"));
  refused(replaced(url, "v=1&", ""));
  refused(replaced(url, "v=1&", "u=1&"));
  refused(replaced(url, "v=1", "v=1&v=1"));
  refused(url + "&x=1");
  refused(url + "&dn-prefix=/a");
  refused(url + "&dn-open=v,w");
}

TEST(HttpSignedUrl, AGetsIsForAHeadAndNoOthers) {
  const Signing signing;
  auto grant = of("/a");
  EXPECT_TRUE(signing.check(signing.url(grant), Verb::head).ok());
  for (const auto method : {Verb::post, Verb::put, Verb::delete_}) EXPECT_FALSE(signing.check(signing.url(grant), method).ok());
  grant.method = Verb::post;
  EXPECT_TRUE(signing.check(signing.url(grant), Verb::post).ok());
  for (const auto method : {Verb::get, Verb::head, Verb::put}) EXPECT_FALSE(signing.check(signing.url(grant), method).ok());
  grant.method = Verb::head;
  EXPECT_TRUE(signing.check(signing.url(grant), Verb::head).ok());
  EXPECT_FALSE(signing.check(signing.url(grant), Verb::get).ok());
}

TEST(HttpSignedUrl, APathIsComparedByItsDecodedSegments) {
  const Signing signing;
  const auto good = [&](const std::string& granted, const std::string& asked) { return signing.check(signing.url(of(granted), asked)).ok(); };
  EXPECT_TRUE(good("/A/b", "/%41/b"));
  EXPECT_TRUE(good("/a%2fb", "/a%2Fb"));
  EXPECT_FALSE(good("/a%2Fb", "/a/b"));
  EXPECT_FALSE(good("/a/b", "/a%2Fb"));
  EXPECT_FALSE(good("/a/b", "/a//b"));
  EXPECT_FALSE(good("/a+b", "/a%20b"));
}

TEST(HttpSignedUrl, APrefixIsWholeSegments) {
  const Signing signing;
  const auto ask = [&](const std::string& granted, const std::string& asked) { return signing.check(signing.url(of(granted, true), asked)); };
  const auto got = ask("/a/b", "/a/b/c%20d/e");
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_TRUE(got.value.prefix);
  EXPECT_EQ(got.value.path, "/a/b");
  for (const auto* granted : {"/a/b", "/a/b/", "/%61/b"})
    for (const auto* asked : {"/a/b", "/a/b/", "/a/b/c", "/a/%62/c"}) EXPECT_TRUE(ask(granted, asked).ok()) << granted << " " << asked;
  EXPECT_TRUE(ask("/", "/anything/at/all").ok());
  for (const auto* asked : {"/a/bc", "/a", "/", "/b/a/b", "/a%2Fb/c", "/a/b%2Fc"}) {
    const auto outside = ask("/a/b", asked);
    EXPECT_EQ(outside.fault, Fault::refused) << asked;
    EXPECT_EQ(outside.message, "the path is outside the prefix") << asked;
  }
}

TEST(HttpSignedUrl, ADotSegmentUnderAPrefixIsRefused) {
  const Signing signing;
  for (const auto* asked : {"/a/../b", "/a/./b", "/a/%2e%2E/b", "/a/..%2Fb", "/a/b%2F..%2F..%2Fc", "/a/.."}) {
    const auto got = signing.check(signing.url(of("/a", true), asked));
    EXPECT_EQ(got.fault, Fault::refused) << asked;
    EXPECT_EQ(got.message, "the path has a '.' or '..' segment, under a prefix") << asked;
  }
  EXPECT_TRUE(signing.check(signing.url(of("/a", true), "/a/..b/c.")).ok());
  // A path signed whole is what it is.
  EXPECT_TRUE(signing.check(signing.url(of("/a/../b"))).ok());
}

TEST(HttpSignedUrl, AnOpenQueryTakesOtherNamesAndKeepsItsOwn) {
  const Signing signing;
  auto grant = of("/a");
  grant.query = {{"a,b", "1"}, {"v", "2"}};
  grant.open_query = true;
  const auto url = signing.url(grant);
  const auto got = signing.check(url + "&x=1&a=3&x=2");
  ASSERT_TRUE(got.ok()) << got.message;
  EXPECT_TRUE(got.value.open_query);
  // What was added is not among what was granted.
  EXPECT_EQ(got.value.query, grant.query);
  EXPECT_FALSE(signing.check(url + "&v=2").ok());
  EXPECT_FALSE(signing.check(url + "&a%2Cb=1").ok());
  EXPECT_FALSE(signing.check(replaced(url, "v=2", "v=3")).ok());
  EXPECT_FALSE(signing.check(replaced(url, "v=2&", "")).ok());
  // A name taken out of the list, so that its parameter would pass for one added.
  EXPECT_FALSE(signing.check(replaced(url, "%2Cv", "")).ok());
  grant.query.clear();
  EXPECT_TRUE(signing.check(signing.url(grant) + "&x=1").ok());
}

TEST(HttpSignedUrl, TheClientIsOneAddressInEitherForm) {
  const Signing signing;
  auto grant = of("/a");
  EXPECT_TRUE(signing.check(signing.url(grant), Verb::get, make_address("2001:db8::1")).ok());
  EXPECT_FALSE(signing.check(signing.url(grant)).value.client);
  grant.client = make_address("::ffff:192.0.2.7");
  EXPECT_TRUE(signing.check(signing.url(grant), Verb::get, someone).ok());
  grant.client = someone;
  const auto mapped = signing.check(signing.url(grant), Verb::get, make_address("::ffff:192.0.2.7"));
  ASSERT_TRUE(mapped.ok()) << mapped.message;
  EXPECT_EQ(mapped.value.client, someone);
  EXPECT_FALSE(signing.check(signing.url(grant), Verb::get, make_address("2001:db8::1")).ok());
  // The address itself is not in the URL.
  EXPECT_EQ(signing.url(grant).find("192"), std::string::npos);
}

TEST(HttpSignedUrl, NoTwoGrantsHaveOneSignature) {
  const Signing signing;
  std::vector<UrlGrant> grants{of("/ab/c"), of("/a/bc"), of("/abc"), of("/ab/c", true)};
  const auto with = [&](std::multimap<std::string, std::string> query, bool open = false) {
    grants.push_back(of("/ab/c"));
    grants.back().query = std::move(query);
    grants.back().open_query = open;
  };
  with({{"a", "bc"}});
  with({{"b", "bc"}});
  with({{"ab", "c"}});
  with({{"a", "b"}, {"c", ""}});
  with({{"a", "bc"}}, true);
  with({}, true);
  grants.push_back(of("/ab/c"));
  grants.back().client = someone;
  grants.push_back(of("/ab/c"));
  grants.back().method = Verb::post;
  std::set<std::string> signatures;
  for (const auto& grant : grants) {
    const auto query = signing.signer.sign(grant);
    signatures.insert(query.substr(query.find("dn-sig=")));
  }
  EXPECT_EQ(signatures.size(), grants.size());
}

TEST(HttpSignedUrl, AnOldKeyIsTakenUntilItIsOutAndTheNewOneSigns) {
  const auto grant = of("/a");
  const auto old_url = Signing(1).url(grant);
  const Signing changing(2, {3, 1});
  EXPECT_TRUE(changing.check(old_url).ok());
  EXPECT_EQ(changing.url(grant), Signing(2).url(grant));
  EXPECT_TRUE(changing.check(changing.url(grant)).ok());
  EXPECT_EQ(Signing(2).check(old_url).fault, Fault::refused);
}

TEST(HttpSignedUrl, AForgedUrlIsToldNothingButThat) {
  const Signing signing;
  const auto later = Instant(seconds(expiry + 1));
  const auto forged = Signing(9).url(of("/a", true), "/b/../c");
  const auto got = signing.check(forged, Verb::get, someone, later);
  EXPECT_EQ(got.fault, Fault::refused);
  EXPECT_EQ(got.message, "the signature is not of this URL with this method and client");
  // Signed, outside its prefix and expired: the place is told first.
  EXPECT_EQ(signing.check(signing.url(of("/a", true), "/b"), Verb::get, someone, later).message, "the path is outside the prefix");
}

TEST(HttpSignedUrl, WhatCannotBeReadIsToldAsThat) {
  const Signing signing;
  auto grant = of("/a", true);
  grant.client = someone;
  const auto url = signing.url(grant);
  ASSERT_TRUE(signing.check(url).ok());
  const auto signature = url.substr(url.find("dn-sig="));
  const auto time = std::to_string(expiry);
  const std::vector<std::pair<std::string, std::string>> cases{
      {"/a", "the URL is not signed"},
      {"/a?x=1", "the URL is not signed"},
      {replaced(url, "/a?", "/%zz?"), "the request's target cannot be read"},
      {"*", "the request's target cannot be read"},
      {url + "&" + signature, "a parameter of the signature is there twice"},
      {url + "&dn-client=1", "a parameter of the signature is there twice"},
      {replaced(url, signature, "dn-sig=*"), "the signature cannot be read"},
      {url + "=", "the signature cannot be read"},
      {replaced(url, "dn-expires=" + time + "&", ""), "the time the URL expires cannot be read"},
      {replaced(url, time, time + "x"), "the time the URL expires cannot be read"},
      {replaced(url, time, "99999999999999999999"), "the time the URL expires cannot be read"},
      {replaced(url, "dn-client=1", "dn-client=2"), "whether the URL is for one client cannot be read"},
      {replaced(url, "dn-prefix=%2Fa", "dn-prefix=a"), "the prefix cannot be read"},
      {replaced(url, "dn-prefix=%2Fa", "dn-prefix=%2F%25z"), "the prefix cannot be read"},
  };
  for (const auto& [target, why] : cases) {
    const auto got = signing.check(target);
    EXPECT_EQ(got.fault, Fault::invalid) << target;
    EXPECT_EQ(got.message, why) << target;
  }
  // Readable, and not a signature: of no bytes, and one byte short.
  EXPECT_EQ(signing.check(replaced(url, signature, "dn-sig=")).fault, Fault::refused);
  EXPECT_EQ(signing.check(replaced(url, signature, "dn-sig=" + std::string(42, 'A'))).fault, Fault::refused);
}

TEST(HttpSignedUrl, AGrantThatCannotBeSignedIsRefused) {
  const Signing signing;
  for (const auto* path : {"", "a", "/a?b=c", "/%zz", "/%"}) {
    EXPECT_THROW(signing.signer.sign(of(path)), std::invalid_argument) << path;
    EXPECT_THROW(signing.signer.sign(of(path, true)), std::invalid_argument) << path;
  }
  for (const auto* path : {"/a/..", "/./a", "/a%2F..", "/%2e"}) EXPECT_THROW(signing.signer.sign(of(path, true)), std::invalid_argument) << path;
  for (const auto* name : {"dn-expires", "dn-prefix", "dn-client", "dn-open", "dn-sig"}) {
    auto grant = of("/a");
    grant.query = {{name, "1"}};
    EXPECT_THROW(signing.signer.sign(grant), std::invalid_argument) << name;
  }
  auto grant = of("/a");
  grant.query = {{"dn-other", "1"}};
  EXPECT_NO_THROW(signing.signer.sign(grant));
  grant.method = Verb::unknown;
  EXPECT_THROW(signing.signer.sign(grant), std::invalid_argument);
}

TEST(HttpSignedUrl, AShortKeyOrAnotherMacIsRefused) {
  const crypto::openssl::EvpHmac mac(crypto::algorithm::sha3_256);
  const auto make = [](const crypto::Mac& with, size_t current, size_t accepted) {
    UrlKeys keys;
    keys.current = key(1, current);
    keys.accepted.push_back(key(2, 32));
    keys.accepted.push_back(key(3, accepted));
    return UrlSigner(with, std::move(keys));
  };
  EXPECT_NO_THROW(make(mac, 32, 64));
  EXPECT_THROW(make(mac, 31, 32), std::invalid_argument);
  EXPECT_THROW(make(mac, 32, 31), std::invalid_argument);
  EXPECT_THROW(make(crypto::openssl::EvpHmac(crypto::algorithm::sha256), 32, 32), std::invalid_argument);
}

// A handler gives what it was handed: the head, and the client as the server judged it.
TEST(HttpSignedUrl, AHandlerChecksTheExchangeItIsGiven) {
  namespace asio = boost::asio;
  namespace bhttp = boost::beast::http;
  const contract::SteadyTimeSource time;
  const Signing signing;
  asio::io_context context;
  auto work = asio::make_work_guard(context);
  std::thread thread([&] { context.run(); });
  {
    listen::ListenerConfig config;
    config.name = "web";
    config.host = "127.0.0.1";
    listen::StreamListener listener(context, config, &time);
    Router router;
    router.add(Verb::get, "/files/{rest...}", [&](std::shared_ptr<Exchange> exchange) {
      const auto got = signing.signer.check(*exchange, before);
      exchange->respond({got.ok() ? Status::ok : Status::forbidden, {}, got.ok() ? got.value.path : got.message});
    });
    ServerOptions options;
    options.time = &time;
    Server server(context.get_executor(), std::move(options), std::move(router), nullptr, status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server.serve(listener);
    const auto ask = [&](const std::string& target) {
      asio::io_context io;
      asio::ip::tcp::socket socket(io);
      socket.connect({make_address("127.0.0.1"), listener.port()});
      asio::write(socket, asio::buffer("GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n"));
      boost::beast::flat_buffer buffer;
      bhttp::response<bhttp::string_body> answer;
      bhttp::read(socket, buffer, answer);
      return std::pair(answer.result(), answer.body());
    };
    auto grant = of("/files/a");
    grant.client = make_address("127.0.0.1");
    EXPECT_EQ(ask(signing.url(grant)), std::pair(Status::ok, std::string("/files/a")));
    grant.client = someone;
    EXPECT_EQ(ask(signing.url(grant)).first, Status::forbidden);
    EXPECT_EQ(ask("/files/a"), std::pair(Status::forbidden, std::string("the URL is not signed")));
    std::promise<void> stopped;
    server.stop([&] { stopped.set_value(); });
    EXPECT_EQ(stopped.get_future().wait_for(seconds(10)), std::future_status::ready);
    listener.stop();
  }
  work.reset();
  context.stop();
  thread.join();
}

}  // namespace
}  // namespace dannan::http
