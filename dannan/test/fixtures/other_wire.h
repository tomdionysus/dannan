//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>

#include "dannan/net/channel.h"

// A peer that speaks a wire version this build does not, which its own handshake refuses to be: its
// hello and its refusal, laid out by hand from the wire's description.
namespace dannan::test {

// Bytes as they go on the wire, their u32 length first.
inline net::Bytes with_length(const net::Bytes& body) {
  net::Writer out;
  out.bytes(body);
  return out.take();
}

// The hello of a node that speaks `range` alone, without its u32 length: a real hello with its range
// written over and proved again by the cluster key.
inline net::Bytes hello_speaking(const net::Credentials& credentials, const membership::NodeRecord& from, net::WireVersions range,
                                 net::Lane lane = net::Lane::control) {
  net::ClientHandshake real(credentials, from, 65536, lane);
  net::Reader envelope(std::span(real.hello_blob()).subspan(4));
  auto hello = envelope.bytes(net::max_handshake_blob);
  net::Writer versions;
  versions.u16(range.min);
  versions.u16(range.max);
  const auto front = versions.take();
  std::copy(front.begin(), front.end(), hello.begin());
  const auto cluster = credentials.key->cluster_id();
  const std::string label = "dannan/hello/3";
  net::Bytes proved(label.begin(), label.end());
  proved.insert(proved.end(), hello.begin(), hello.end());
  proved.insert(proved.end(), cluster.begin(), cluster.end());
  net::Writer out;
  out.bytes(hello);
  out.u8(1);
  out.u8(1);
  out.fixed(cluster);
  out.bytes(credentials.suite->mac.compute(credentials.key->auth().reveal(), proved));
  return out.take();
}

// The refusal, without its u32 length, that a node speaking `range` answers `hello` with (a hello
// without its own): proved by the credentials' certificate if they hold one, else by their key.
inline net::Bytes refusal_naming(const net::Credentials& credentials, std::span<const uint8_t> hello_blob, net::WireVersions range) {
  net::Reader envelope(hello_blob);
  const auto hello = envelope.bytes(net::max_handshake_blob);
  net::Writer body;
  body.u16(0);
  body.u16(range.min);
  body.u16(range.max);
  body.u8(credentials.certificate ? 2 : 1);
  const auto refusal = body.take();
  const std::string label = "dannan/refusal/1";
  net::Bytes proved(label.begin(), label.end());
  proved.insert(proved.end(), hello.begin(), hello.end());
  proved.insert(proved.end(), refusal.begin(), refusal.end());
  net::Writer out;
  out.bytes(refusal);
  if (credentials.certificate) {
    out.bytes(credentials.certificate->own.der());
    out.bytes(credentials.suite->identity.sign(*credentials.certificate->key, proved));
  } else {
    out.bytes(credentials.suite->mac.compute(credentials.key->auth().reveal(), proved));
  }
  return out.take();
}

}  // namespace dannan::test
