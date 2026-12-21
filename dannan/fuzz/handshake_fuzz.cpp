//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The first bytes a stranger sends: a hello to the server, an ack to the
// client, and a frame's header and body. Each may throw only its refusal
// (HandshakeRefused, FrameRefused).

#include <memory>
#include <vector>

#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/fuzz/fuzz.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/net/channel.h"
#include "dannan/test/fixtures/other_wire.h"

namespace dannan::fuzz {
namespace {

// The fuzzer's root, beside its registrations: the stack's own Suite, made once, as a node's root
// makes it, before the registrations below that use it.
const crypto::openssl::StandardSuite standard;
const crypto::Suite& suite() { return standard.suite(); }

// A fixed key, so seeds made with it authenticate and a mutator gets past
// the MAC to the parser behind it. Made per call, with its own Kdf.
net::Credentials key() {
  return net::Credentials(suite(), identity::ClusterKey(identity::Secret(std::vector<uint8_t>(48, 7)),
                                                        std::make_shared<const crypto::openssl::EvpHkdf>(crypto::algorithm::sha384), identity::cluster_key_v2));
}

membership::NodeRecord node(uint8_t n) {
  membership::NodeRecord out;
  out.id.bytes.fill(n);
  out.host = "10.0.0." + std::to_string(n);
  out.port = 7437;
  return out;
}

std::span<const uint8_t> body(const net::Bytes& blob) { return std::span(blob).subspan(4); }

// A fixed clock inside the certificates' validity.
struct test_wall final : contract::WallClock {
  uint64_t unix_ms() const noexcept override { return 1'800'000'000'000 + 1000; }
};

const Registration hello(
    "handshake_hello",
    [](std::span<const uint8_t> data) {
      try {
        (void)net::server_handshake(key(), node(2), 65536, data, {"192.0.2.1", 1});
      } catch (const net::HandshakeRefused&) {
      }
    },
    [] {
      net::ClientHandshake client(key(), node(1), 65536, net::Lane::control);
      const auto& blob = client.hello_blob();
      // The second is proven and shares no version, so it is answered with a refusal.
      return std::vector<net::Bytes>{net::Bytes(body(blob).begin(), body(blob).end()), test::hello_speaking(key(), node(1), {3, 3})};
    });

// A certificate (ML-DSA-65) hello: certificate parsing and checks, then the
// signature, on a stranger's bytes.

// A node of a fresh CA, with its certificate credential.
net::Credentials certificate(uint8_t n, uint64_t serial) {
  static test_wall wall;
  const auto& s = suite();
  const auto ca_key = s.identity.generate();
  const auto ca = s.certificates.make_ca(s.identity, ca_key, "fuzz", {1'800'000'000'000, std::chrono::hours(24 * 365)});
  auto key = std::make_shared<const identity::Secret>(s.identity.generate());
  auto own = s.certificates.issue_node(s.identity, ca_key, ca, node(n).id, s.identity.public_key(*key), serial, {1'800'000'000'000, std::chrono::hours(24)});
  return net::Credentials(s, net::CertificateCredential{ca, std::move(own), std::move(key), {}, &wall});
}

const Registration hello_v2(
    "handshake_hello_v2",
    [](std::span<const uint8_t> data) {
      static const auto server = certificate(2, 2);
      try {
        (void)net::server_handshake(server, node(2), 65536, data, {"192.0.2.1", 1});
      } catch (const net::HandshakeRefused&) {
      }
    },
    [] {
      net::ClientHandshake client(certificate(1, 1), node(1), 65536, net::Lane::control);
      const auto& blob = client.hello_blob();
      return std::vector<net::Bytes>{net::Bytes(body(blob).begin(), body(blob).end())};
    });

const Registration ack(
    "handshake_ack",
    [](std::span<const uint8_t> data) {
      net::ClientHandshake client(key(), node(1), 65536, net::Lane::control);
      try {
        (void)client.finish(data);
      } catch (const net::HandshakeRefused&) {
      }
    },
    [] {
      // An ack to another hello authenticates under no client, but its shape
      // is right, which is what the mutator needs.
      net::ClientHandshake client(key(), node(1), 65536, net::Lane::control);
      const auto reply = net::server_handshake(key(), node(2), 65536, body(client.hello_blob()), {"192.0.2.1", 1});
      return std::vector<net::Bytes>{net::Bytes(body(reply.response_blob).begin(), body(reply.response_blob).end()),
                                     test::refusal_naming(key(), body(client.hello_blob()), {3, 3})};
    });

const Registration frame(
    "frame",
    [](std::span<const uint8_t> data) {
      static const auto pair = [] {
        net::ClientHandshake client(key(), node(1), 65536, net::Lane::control);
        auto reply = net::server_handshake(key(), node(2), 65536, body(client.hello_blob()), {"192.0.2.1", 1});
        return std::make_pair(client.finish(body(reply.response_blob)), reply.session);
      }();
      const auto routes = std::make_shared<const net::RouteTable>(net::RouteTable::with_dannan_types());
      net::FrameOpener opener(pair.second, routes);
      try {
        if (data.size() < net::frame_header_size) return;
        const auto rest = opener.header(std::span<const uint8_t, net::frame_header_size>(data.data(), net::frame_header_size));
        (void)rest;
        (void)opener.open(data.subspan(net::frame_header_size));
      } catch (const net::FrameRefused&) {
      }
    },
    [] {
      net::ClientHandshake client(key(), node(1), 65536, net::Lane::control);
      auto reply = net::server_handshake(key(), node(2), 65536, body(client.hello_blob()), {"192.0.2.1", 1});
      const auto established = client.finish(body(reply.response_blob));
      const auto routes = std::make_shared<const net::RouteTable>(net::RouteTable::with_dannan_types());
      net::FrameSealer sealer(established, routes);
      return std::vector<net::Bytes>{sealer.seal(1, sched::FrameType::control, net::message::members, true, true, net::Bytes{1, 2, 3})};
    });

}  // namespace
}  // namespace dannan::fuzz
