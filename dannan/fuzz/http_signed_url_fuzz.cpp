//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A request's target, as any client may send it, to a signer that has signed two URLs. Nothing throws, and what is granted is one of
// the two grants, whatever the target is. The first byte picks the method, and the rest is the target.

#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/fuzz/fuzz.h"
#include "dannan/http/signed_url.h"

namespace dannan::fuzz {
namespace {

http::UrlKeys keys() {
  http::UrlKeys out;
  out.current = crypto::Secret(std::span<const uint8_t>(crypto::Bytes(32, 7)));
  return out;
}

http::UrlGrant whole() {
  http::UrlGrant out;
  out.path = "/a/b";
  out.expires_unix_s = 100;
  out.query = {{"v", "1"}};
  return out;
}

http::UrlGrant under() {
  http::UrlGrant out;
  out.path = "/p";
  out.prefix = true;
  out.expires_unix_s = 100;
  out.query = {{"v", "1"}};
  out.open_query = true;
  return out;
}

bool same(const http::UrlGrant& a, const http::UrlGrant& b) {
  return a.method == b.method && a.prefix == b.prefix && a.expires_unix_s == b.expires_unix_s && a.client == b.client && a.query == b.query &&
         a.open_query == b.open_query;
}

void judge(std::span<const uint8_t> data) {
  if (data.empty() || data.size() > 4096) return;
  const crypto::openssl::EvpHmac mac(crypto::algorithm::sha3_256);
  const http::UrlSigner signer(mac, keys());
  http::Request request;
  const http::Verb methods[] = {http::Verb::get, http::Verb::head, http::Verb::post};
  request.method(methods[data[0] % 3]);
  request.target(std::string(data.begin() + 1, data.end()));
  const auto got = signer.check(request, boost::asio::ip::make_address("192.0.2.1"), std::chrono::system_clock::time_point(std::chrono::seconds(50)));
  if (!got.ok()) return;
  if (request.method() == http::Verb::post) throw std::logic_error("a method that was not signed is granted");
  if (!same(got.value, got.value.prefix ? under() : whole())) throw std::logic_error("a grant that was not signed");
}

const Registration http_signed_url("http_signed_url", judge, [] {
  const crypto::openssl::EvpHmac mac(crypto::algorithm::sha3_256);
  const http::UrlSigner signer(mac, keys());
  std::vector<std::vector<uint8_t>> out;
  for (const std::string& seed : {"0/a/b?" + signer.sign(whole()), "0/p/q?" + signer.sign(under()), "0/p/%2e%2e/x?x=1&" + signer.sign(under()),
                                  std::string("1/a?dn-sig=&dn-expires=-1&dn-client=1&dn-open=%2C&dn-prefix=%2F")})
    out.emplace_back(seed.begin(), seed.end());
  return out;
});

}  // namespace
}  // namespace dannan::fuzz
