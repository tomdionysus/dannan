//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/signed_url.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dannan/encoding/base.h"
#include "dannan/encoding/percent.h"
#include "dannan/http/head.h"
#include "dannan/listen/limits.h"

namespace dannan::http {
namespace {

using Segments = std::vector<std::string>;
using Checked = contract::Outcome<UrlGrant>;
using contract::Fault;

constexpr size_t least_key = 32;
constexpr std::string_view expires_name = "dn-expires";
constexpr std::string_view prefix_name = "dn-prefix";
constexpr std::string_view client_name = "dn-client";
constexpr std::string_view open_name = "dn-open";
constexpr std::string_view signature_name = "dn-sig";
constexpr std::array own_names{expires_name, prefix_name, client_name, open_name, signature_name};

bool is_own(std::string_view name) { return std::find(own_names.begin(), own_names.end(), name) != own_names.end(); }

// The path's segments, decoded. A prefix's last '/' adds none.
Segments segments_of(std::string_view path, bool prefix) {
  auto segments = detail::parse_target(path).segments;
  if (prefix && segments.back().empty()) segments.pop_back();
  return segments;
}

// Whether a handler that resolved the path could go up it: a '/' written %2F parts segments there too.
bool has_dots(const Segments& segments) {
  for (const auto& segment : segments)
    for (const auto part : detail::split(segment, '/'))
      if (part == "." || part == "..") return true;
  return false;
}

// What is signed: a label with its version, then every field with its length before it, so that no two grants give the same bytes.
crypto::Bytes signed_bytes(const UrlGrant& grant, const Segments& segments) {
  crypto::Bytes out;
  const auto number = [&](uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
  };
  const auto text = [&](std::string_view value) {
    number(value.size());
    out.insert(out.end(), value.begin(), value.end());
  };
  text("dannan/http/url/1");
  text(boost::beast::http::to_string(grant.method));
  number(grant.prefix);
  number(segments.size());
  for (const auto& segment : segments) text(segment);
  number(static_cast<uint64_t>(grant.expires_unix_s));
  text(grant.client ? listen::unmapped(*grant.client).to_string() : std::string());
  number(grant.open_query);
  number(grant.query.size());
  for (const auto& [name, value] : grant.query) {
    text(name);
    text(value);
  }
  return out;
}

Checked unreadable(const char* why) { return Checked::failure(Fault::invalid, why); }

}  // namespace

UrlSigner::UrlSigner(const crypto::Mac& mac, UrlKeys keys) : _mac(mac), _keys(std::move(keys)) {
  if (mac.id() != crypto::algorithm::sha3_256 + crypto::algorithm::hmac_offset) throw std::invalid_argument("a URL is signed with HMAC over SHA3-256");
  const auto is_short = [](const crypto::Secret& key) { return key.size() < least_key; };
  if (is_short(_keys.current) || std::any_of(_keys.accepted.begin(), _keys.accepted.end(), is_short))
    throw std::invalid_argument("a key that signs URLs is of 32 bytes or more");
}

std::string UrlSigner::sign(const UrlGrant& grant) const {
  if (grant.method == Verb::unknown) throw std::invalid_argument("a URL is signed for a method that is known");
  if (grant.path.find('?') != std::string::npos) throw std::invalid_argument("the path of a URL to sign has no query: its parameters are the grant's");
  const auto segments = segments_of(grant.path, grant.prefix);
  if (grant.prefix && has_dots(segments)) throw std::invalid_argument("a prefix has no '.' or '..' segment");

  std::string out;
  const auto add = [&out](std::string_view name, std::string_view value) {
    if (!out.empty()) out += '&';
    out += encoding::percent_encode(name) + "=" + encoding::percent_encode(value);
  };
  std::string names;
  for (const auto& [name, value] : grant.query) {
    if (is_own(name)) throw std::invalid_argument("a parameter has a name the signature uses");
    add(name, value);
    names += (names.empty() ? "" : ",") + encoding::percent_encode(name);
  }
  add(expires_name, std::to_string(grant.expires_unix_s));
  if (grant.prefix) add(prefix_name, grant.path);
  if (grant.client) add(client_name, "1");
  // The names that are signed, so that check() can tell them from what the client added.
  if (grant.open_query) add(open_name, names);
  add(signature_name, encoding::base64url(_mac.compute(_keys.current.reveal(), signed_bytes(grant, segments))));
  return out;
}

Checked UrlSigner::check(const Exchange& exchange, std::chrono::system_clock::time_point now) const { return check(exchange.head(), exchange.client(), now); }

Checked UrlSigner::check(const Request& request, const boost::asio::ip::address& client, std::chrono::system_clock::time_point now) const {
  const std::string_view sent(request.target().data(), request.target().size());
  detail::Target target;
  try {
    target = detail::parse_target(sent);
  } catch (const std::invalid_argument&) {
    return unreadable("the request's target cannot be read");
  }

  std::map<std::string_view, std::string> own;
  for (const auto name : own_names) {
    const auto [first, last] = target.query.equal_range(std::string(name));
    if (first == last) continue;
    if (std::next(first) != last) return unreadable("a parameter of the signature is there twice");
    own.emplace(name, first->second);
  }
  if (!own.contains(signature_name)) return unreadable("the URL is not signed");
  const auto signature = encoding::base64url_decode(own[signature_name], encoding::Padding::none, encoding::Strictness::canonical);
  if (!signature) return unreadable("the signature cannot be read");

  UrlGrant grant;
  const auto& expires = own[expires_name];
  const auto read = std::from_chars(expires.data(), expires.data() + expires.size(), grant.expires_unix_s);
  if (read.ec != std::errc() || read.ptr != expires.data() + expires.size()) return unreadable("the time the URL expires cannot be read");
  if (own.contains(client_name)) {
    if (own[client_name] != "1") return unreadable("whether the URL is for one client cannot be read");
    grant.client = listen::unmapped(client);
  }
  grant.prefix = own.contains(prefix_name);
  grant.path = grant.prefix ? own[prefix_name] : std::string(sent.substr(0, sent.find('?')));
  Segments granted;
  try {
    granted = segments_of(grant.path, grant.prefix);
  } catch (const std::invalid_argument&) {
    return unreadable("the prefix cannot be read");
  }

  grant.open_query = own.contains(open_name);
  std::set<std::string> names;
  if (grant.open_query)
    for (const auto name : detail::split(own[open_name], ',')) names.insert(encoding::percent_decode(name));
  // Every one sent of a name that is signed is covered, so one repeated is not what was signed.
  for (const auto& [name, value] : target.query)
    if (!is_own(name) && (!grant.open_query || names.contains(name))) grant.query.emplace(name, value);

  const auto is_signed = [&](Verb method) {
    grant.method = method;
    const auto data = signed_bytes(grant, granted);
    const auto with = [&](const crypto::Secret& key) { return _mac.verify(key.reveal(), data, *signature); };
    return with(_keys.current) || std::any_of(_keys.accepted.begin(), _keys.accepted.end(), with);
  };
  if (!is_signed(request.method()) && !(request.method() == Verb::head && is_signed(Verb::get)))
    return Checked::failure(Fault::refused, "the signature is not of this URL with this method and client");

  if (grant.prefix) {
    if (has_dots(target.segments)) return Checked::failure(Fault::refused, "the path has a '.' or '..' segment, under a prefix");
    if (target.segments.size() < granted.size() || !std::equal(granted.begin(), granted.end(), target.segments.begin()))
      return Checked::failure(Fault::refused, "the path is outside the prefix");
  }
  if (std::chrono::floor<std::chrono::seconds>(now.time_since_epoch()).count() >= grant.expires_unix_s)
    return Checked::failure(Fault::timed_out, "the URL has expired", std::move(grant));
  return Checked::success(std::move(grant));
}

}  // namespace dannan::http
