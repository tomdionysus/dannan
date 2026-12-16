//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// URLs that carry their own permission: signed, and good until a time (0.16.0; TODO/2026-12-15-d7-signed-urls.md).

#include <boost/asio/ip/address.hpp>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/http/fields.h"
#include "dannan/http/server.h"

namespace dannan::http {

/// What a signed URL lets whoever holds it do.
struct DANNAN_API UrlGrant {
  /// The method. A GET's URL is good for a HEAD too.
  Verb method = Verb::get;
  /// The path as it is sent, percent-encoded, without a query. Compared a segment at a time, each decoded: `/%41` is `/A`, and `/a%2Fb` is
  /// not `/a/b`.
  std::string path;
  /// The URL is good for every path under `path` by whole segments: `/a/b` (or `/a/b/`) is for `/a/b` and `/a/b/c`, and not for `/a/bc`. A path with
  /// a `.` or `..` in it, encoded or not, is then refused, as a handler that resolved it could leave the prefix.
  bool prefix = false;
  /// Good before this second of Unix time, and not at it.
  int64_t expires_unix_s = 0;
  /// The one client it is good for, as Exchange::client() gives it: behind a proxy that is right only where ServerOptions::trusted_proxies names
  /// the proxy. An IPv4 address in its IPv6 form is the same one. None: any client.
  std::optional<boost::asio::ip::address> client;
  /// The query's parameters beside the signature's own, decoded. They are signed: none can be changed, taken away or repeated.
  std::multimap<std::string, std::string> query;
  /// The client may add parameters of other names. They are not signed, so a handler must not trust them. False: a URL with any added is refused.
  bool open_query = false;
};

/// The keys of a UrlSigner, each of 32 bytes or more. Identity::derive_key() gives every node of a cluster the same one, so that one node's URL is good at
/// another.
struct DANNAN_API UrlKeys {
  /// What URLs are signed with; taken too.
  crypto::Secret current;
  /// Taken beside it. To change the key, move the old one here until the last URL signed with it has expired.
  std::vector<crypto::Secret> accepted;
};

/// Signs URLs and checks them. Thread-safe. It keeps no list, so a URL cannot be withdrawn before it expires but by taking its key away.
///
/// A signed URL is a key to what it names until it expires: whoever sees it in an access log, a Referer field or a browser's history can use it. Keep
/// its time short, and leave the query out of logs (the server's own never have it).
///
/// @code
/// const crypto::openssl::EvpHmac mac(crypto::algorithm::sha3_256);
/// const http::UrlSigner signer(mac, {identity.derive_key("downloads"), {}});
/// const auto url = "/files/7?" + signer.sign({.path = "/files/7", .expires_unix_s = now_s + 300});
/// // ... in the route's handler:
/// const auto grant = signer.check(*exchange, std::chrono::system_clock::time_point(std::chrono::milliseconds(wall.unix_ms())));
/// if (!grant.ok()) return exchange->respond({.status = http::Status::forbidden});
/// @endcode
class DANNAN_API UrlSigner {
 public:
  /// @param mac HMAC over SHA3-256; it outlives the signer.
  /// @throws std::invalid_argument for another MAC, or a key of fewer than 32 bytes.
  UrlSigner(const crypto::Mac& mac, UrlKeys keys);

  /// The whole query of the URL, without its '?': the grant's own parameters, then the signature's (`dn-expires`, `dn-prefix`, `dn-client`, `dn-open` and
  /// `dn-sig`).
  /// @throws std::invalid_argument for a path that is empty, does not begin with '/', has a query or a malformed escape; for a prefix with a `.` or
  ///   `..` segment; for a parameter with one of the signature's names; and for an unknown method.
  std::string sign(const UrlGrant& grant) const;

  /// What the request's URL grants, `now` being the time by the host's own clock. Refused, the message says why, and has no part of the URL:
  /// - Fault::invalid: there is no signature, or the URL or a parameter of the signature cannot be read;
  /// - Fault::refused: the signature is not of this URL with this method and client under any key; or the path is outside the prefix;
  /// - Fault::timed_out: it was good, and has expired; the value is then what it granted.
  ///
  /// Nothing else is told of a URL whose signature is wrong.
  contract::Outcome<UrlGrant> check(const Exchange& exchange, std::chrono::system_clock::time_point now) const;
  /// The same, of a request's head and the client it is from.
  contract::Outcome<UrlGrant> check(const Request& request, const boost::asio::ip::address& client, std::chrono::system_clock::time_point now) const;

 private:
  const crypto::Mac& _mac;
  const UrlKeys _keys;
};

}  // namespace dannan::http
