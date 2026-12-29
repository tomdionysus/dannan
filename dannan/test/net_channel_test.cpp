//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The authenticated channel, sans I/O: the inventory's transport rows "frame
// size negotiated at the handshake, bounded by config", "authenticated
// encrypted channel: AEAD per fragment with counters, a session id", and
// the handshake, wire 4 through the Suite (TODO/2026-12-06-crypto-ports.md,
// "The wire: handshake v3", whose handshake wire 4 keeps): a version range, the highest common version
// chosen, the observed address in the ack, and the path token of a punched or
// relayed connection inside the hello.

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <optional>
#include <tuple>

#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/net/channel.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/forged_certificate.h"
#include "dannan/test/fixtures/other_wire.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::net {
namespace {

using sched::FrameType;

membership::NodeRecord node(const std::string& host) {
  membership::NodeRecord record;
  record.id = identity::NodeId::random();
  record.host = host;
  record.port = 7437;
  record.failure_domain = "test";
  return record;
}

// Strips the u32 length a blob travels with.
std::span<const uint8_t> body(const Bytes& blob) { return std::span(blob).subspan(4); }

struct Pair {
  Established client;
  Established server;
};

constexpr uint64_t now_ms = 1'800'000'000'000;

// A cluster's CA and its nodes' certificate credentials, made through the Suite: ML-DSA-65 with
// the stack's own.
struct Cluster {
  explicit Cluster(const crypto::Suite& crypto)
      : suite(crypto),
        ca_key(crypto.identity.generate()),
        ca(crypto.certificates.make_ca(crypto.identity, ca_key, "test", {now_ms, std::chrono::hours(24 * 365 * 10)})) {}

  const crypto::Suite& suite;
  crypto::Secret ca_key;
  identity::Certificate ca;
  test::SteppedWall wall{now_ms};
  std::vector<identity::Revocation> revoked;
  uint64_t serial = 1;

  CertificateCredential credential(const membership::NodeRecord& node) {
    auto key = std::make_shared<const crypto::Secret>(suite.identity.generate());
    auto own =
        suite.certificates.issue_node(suite.identity, ca_key, ca, node.id, suite.identity.public_key(*key), serial++, {now_ms, std::chrono::hours(24 * 365)});
    CertificateCredential out{ca, std::move(own), std::move(key), {}, &wall};
    out.revoked = [this](const identity::Certificate& c) {
      return std::any_of(revoked.begin(), revoked.end(), [&](const identity::Revocation& r) { return r.covers(c); });
    };
    return out;
  }
  identity::Revocation revoke(const identity::NodeId& node, uint64_t number, std::string reason) {
    return suite.certificates.revoke(suite.identity, ca_key, node, number, now_ms, std::move(reason));
  }
};

// The version mismatch `handshake` is refused with; none if it is refused for anything else.
std::optional<WireVersionMismatch> mismatch_of(const std::function<void()>& handshake) {
  try {
    handshake();
    ADD_FAILURE() << "not refused";
  } catch (const WireVersionMismatch& mismatch) {
    return mismatch;
  } catch (const HandshakeRefused&) {
  }
  return std::nullopt;
}

// Every test makes its handshakes with the stack's own Suite, made for the test.
class ChannelTest : public ::testing::Test {
 protected:
  const crypto::Suite& suite() const { return _crypto.suite(); }

  // A cluster key's credentials, the key loaded as a node's root loads it.
  Credentials key(const std::string& secret) const {
    test::TempDir dir;
    std::ofstream(dir.path() / "k") << secret;
    return Credentials(suite(), test::load_cluster_key(dir.path() / "k"));
  }

  Pair handshake(const Credentials& client_credentials, size_t client_frame, const Credentials& server_credentials, size_t server_frame,
                 Lane lane = Lane::control, const std::string& client_host = "10.0.0.1") const {
    const auto a = node(client_host);
    const auto b = node("10.0.0.2");
    ClientHandshake client(client_credentials, a, client_frame, lane);
    auto reply = server_handshake(server_credentials, b, server_frame, body(client.hello_blob()), {"192.0.2.7", 50123});
    auto established = client.finish(body(reply.response_blob));
    return {std::move(established), std::move(reply.session)};
  }

  Pair handshake(const Credentials& client, const membership::NodeRecord& a, const Credentials& server, const membership::NodeRecord& b) const {
    ClientHandshake hello(client, a, 65536, Lane::control);
    auto reply = server_handshake(server, b, 65536, body(hello.hello_blob()), {"192.0.2.7", 1});
    auto established = hello.finish(body(reply.response_blob));
    return {std::move(established), std::move(reply.session)};
  }

  Pair established() const {
    const auto k = key("cluster");
    return handshake(k, 65536, k, 65536);
  }

  // An ack correctly authenticated by a key holder but saying what no honest
  // server would: `edit` changes it, and the MAC is made afresh.
  std::string forged_ack_refusal(const std::function<void(Bytes&)>& edit, size_t client_frame = 65536) const {
    const auto k = key("cluster");
    ClientHandshake client(k, node("10.0.0.1"), client_frame, Lane::control);
    const auto reply = server_handshake(k, node("10.0.0.2"), 65536, body(client.hello_blob()), {"192.0.2.7", 1});
    Reader hello_envelope(body(client.hello_blob()));
    const auto hello = hello_envelope.bytes(max_handshake_blob);
    Reader envelope(body(reply.response_blob));
    auto ack = envelope.bytes(max_handshake_blob);
    edit(ack);
    Bytes material;
    const std::string label = "dannan/ack/3";
    material.insert(material.end(), label.begin(), label.end());
    material.insert(material.end(), hello.begin(), hello.end());
    material.insert(material.end(), ack.begin(), ack.end());
    Writer forged;
    forged.bytes(ack);
    forged.bytes(suite().mac.compute(k.key->auth().reveal(), material));
    const auto bytes = forged.take();
    try {
      (void)client.finish(bytes);
    } catch (const HandshakeRefused& refused) {
      return refused.what();
    }
    return {};
  }

 private:
  crypto::openssl::StandardSuite _crypto;
};

class Channel : public ChannelTest {};
class Frames : public ChannelTest {};

TEST_F(Channel, BothEndsAgreeOnPeersLaneAndSessionId) {
  const auto k = key("cluster");
  const auto pair = handshake(k, 65536, k, 65536, Lane::data);
  EXPECT_EQ(pair.client.lane, Lane::data);
  EXPECT_EQ(pair.server.lane, Lane::data);
  EXPECT_EQ(pair.client.keys.session_id, pair.server.keys.session_id);
  EXPECT_EQ(pair.client.keys.tx, pair.server.keys.rx);
  EXPECT_EQ(pair.client.keys.rx, pair.server.keys.tx);
  EXPECT_NE(pair.client.keys.tx, pair.client.keys.rx);
  EXPECT_EQ(pair.client.peer.host, "10.0.0.2");
  EXPECT_EQ(pair.server.peer.host, "10.0.0.1");
}

TEST_F(Channel, NoTwoSessionsShareAnIdOrKeys) {
  const auto k = key("cluster");
  const auto a = handshake(k, 65536, k, 65536);
  const auto b = handshake(k, 65536, k, 65536);
  EXPECT_NE(a.client.keys.session_id, b.client.keys.session_id);
  EXPECT_NE(a.client.keys.tx, b.client.keys.tx);
}

// A peer that advertises no address is known by the address it came from.
TEST_F(Channel, AWildcardOrEmptyHostIsTheRemoteAddress) {
  const auto k = key("cluster");
  for (const auto* host : {"", "0.0.0.0", "::"}) EXPECT_EQ(handshake(k, 65536, k, 65536, Lane::control, host).server.peer.host, "192.0.2.7") << host;
}

TEST_F(Channel, BothEndsAgreeOnTheSmallerFrameLimit) {
  const auto k = key("cluster");
  for (const auto& [c, s] : {std::pair<size_t, size_t>{4096, 65536}, {65536, 4096}}) {
    const auto pair = handshake(k, c, k, s);
    EXPECT_EQ(pair.client.max_frame, 4096u);
    EXPECT_EQ(pair.server.max_frame, 4096u);
  }
}

TEST_F(Channel, AFrameLimitOutsideFourKToFourMIsRefused) {
  const auto k = key("cluster");
  EXPECT_THROW(ClientHandshake(k, node("a"), 4095, Lane::control), std::invalid_argument);
  EXPECT_THROW(ClientHandshake(k, node("a"), 4 * 1024 * 1024 + 1, Lane::control), std::invalid_argument);
  EXPECT_THROW(server_handshake(k, node("b"), 1024, body(ClientHandshake(k, node("a"), 4096, Lane::control).hello_blob()), {"h", 1}), std::invalid_argument);
}

TEST_F(Channel, AnotherClustersKeyFailsBothWays) {
  const auto ours = key("ours");
  const auto theirs = key("theirs");
  ClientHandshake client(theirs, node("a"), 65536, Lane::control);
  EXPECT_THROW(server_handshake(ours, node("b"), 65536, body(client.hello_blob()), {"h", 1}), HandshakeRefused);
  ClientHandshake ours_client(ours, node("a"), 65536, Lane::control);
  auto reply = server_handshake(ours, node("b"), 65536, body(ours_client.hello_blob()), {"h", 1});
  ClientHandshake theirs_client(theirs, node("a"), 65536, Lane::control);
  EXPECT_THROW(theirs_client.finish(body(reply.response_blob)), HandshakeRefused);
}

// A peer that authenticates but whose record the node will not admit (a slot table that
// differs, say) is refused at the handshake, naming why, both ways.
TEST_F(Channel, APeerNotAdmittedByItsRecordIsRefusedBothWays) {
  const auto k = key("cluster");
  Credentials picky(k);
  picky.admit = [](const membership::NodeRecord& peer) { return peer.advert("table") ? std::string() : std::string("no table here"); };
  auto with = node("a");
  with.adverts["table"] = {1};
  const auto without = node("b");
  ClientHandshake bare(k, without, 65536, Lane::control);
  try {
    (void)server_handshake(picky, node("s"), 65536, body(bare.hello_blob()), {"h", 1});
    ADD_FAILURE() << "a peer not admitted was answered";
  } catch (const HandshakeRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("no table here"), std::string::npos) << refused.what();
  }
  ClientHandshake good(k, with, 65536, Lane::control);
  EXPECT_NO_THROW((void)server_handshake(picky, node("s"), 65536, body(good.hello_blob()), {"h", 1}));
  // The client asks it of the server's record too.
  ClientHandshake picky_client(picky, with, 65536, Lane::control);
  const auto reply = server_handshake(k, without, 65536, body(picky_client.hello_blob()), {"h", 1});
  EXPECT_THROW(picky_client.finish(body(reply.response_blob)), HandshakeRefused);
}

TEST_F(Channel, AlteredHandshakeBytesAreRefused) {
  const auto k = key("cluster");
  ClientHandshake client(k, node("a"), 65536, Lane::control);
  auto hello = client.hello_blob();
  hello[10] ^= 1;
  EXPECT_THROW(server_handshake(k, node("b"), 65536, body(hello), {"h", 1}), HandshakeRefused);
  auto reply = server_handshake(k, node("b"), 65536, body(client.hello_blob()), {"h", 1});
  reply.response_blob[20] ^= 1;
  EXPECT_THROW(client.finish(body(reply.response_blob)), HandshakeRefused);
}

// The wire is version 5 alone (the maintainer, 2026-12-20: no mixing). Version 4 was never released: a node of it
// decides for a set of even size by the older rule, so the two are never to share a cluster. A cluster key and a certificate prove the same version. A range
// this build does not speak is refused as it is built.
TEST_F(Channel, TheWireIsVersionFive) {
  EXPECT_EQ(min_wire_version, 5);
  EXPECT_EQ(max_wire_version, 5);
  const auto k = key("cluster");
  const auto pair = handshake(k, 65536, k, 65536);
  EXPECT_EQ(pair.client.version, 5);
  EXPECT_EQ(pair.server.version, 5);
  EXPECT_FALSE(pair.client.peer_certificate);
  EXPECT_EQ(pair.client.suite, &suite());
  EXPECT_EQ(pair.server.suite, &suite());
  for (const auto range : {WireVersions{1, 2}, WireVersions{3, 3}, WireVersions{4, 4}, WireVersions{6, 9}})
    EXPECT_THROW(ClientHandshake(k, node("a"), 65536, Lane::control, Purpose::ordinary, {}, range), std::invalid_argument) << range.max;
  EXPECT_FALSE(ClientHandshake(k, node("a"), 65536, Lane::control, Purpose::ordinary, {}, WireVersions{1, 9}).hello_blob().empty());
}

// The hand-made hello is a good one but for its range: the same made with this build's own is answered.
TEST_F(Channel, AHelloWithNoCommonVersionIsRefused) {
  const auto k = key("cluster");
  EXPECT_EQ(server_handshake(k, node("10.0.0.2"), 65536, test::hello_speaking(k, node("10.0.0.1"), {5, 5}), {"192.0.2.7", 1}).session.version, 5);
  EXPECT_EQ(server_handshake(k, node("10.0.0.2"), 65536, test::hello_speaking(k, node("10.0.0.1"), {3, 9}), {"192.0.2.7", 1}).session.version, 5);
  for (const auto range : {WireVersions{3, 3}, WireVersions{4, 4}, WireVersions{6, 7}}) {
    const auto from = node("10.0.0.1");
    const auto hello = test::hello_speaking(k, from, range);
    const auto refused = mismatch_of([&] { (void)server_handshake(k, node("10.0.0.2"), 65536, hello, {"192.0.2.7", 1}); });
    ASSERT_TRUE(refused) << range.min;
    EXPECT_EQ(to_string(refused->theirs), to_string(range));
    EXPECT_EQ(to_string(refused->ours), "5..5");
    ASSERT_TRUE(refused->peer);
    EXPECT_EQ(*refused->peer, from.id);
    EXPECT_NE(std::string(refused->what()).find("no common wire version: ours 5..5, theirs " + to_string(range)), std::string::npos) << refused->what();
    // Byte for byte what the wire's description lays out, its u32 length first.
    EXPECT_EQ(refused->refusal, test::with_length(test::refusal_naming(k, hello, {5, 5})));
  }
}

// The refusal opens with a version below every wire's own, so a dialler that knows no refusals (0.15.0)
// reads it as a version outside its range, and refuses it as it always has.
TEST_F(Channel, ARefusalOpensWithAVersionNoWireHas) {
  const auto k = key("cluster");
  const auto hello = test::hello_speaking(k, node("10.0.0.1"), {3, 3});
  const auto refused = mismatch_of([&] { (void)server_handshake(k, node("10.0.0.2"), 65536, hello, {"192.0.2.7", 1}); });
  ASSERT_TRUE(refused);
  Reader envelope(body(refused->refusal));
  const auto ack = envelope.bytes(max_handshake_blob);
  Reader reader(ack);
  EXPECT_EQ(reader.u16(), 0);
}

// Only a peer that proved itself is told anything, or is worth a warning.
TEST_F(Channel, AStrangerWithAnotherRangeIsAPlainRefusal) {
  const auto ours = key("ours");
  const auto by_theirs = test::hello_speaking(key("theirs"), node("a"), {3, 3});
  EXPECT_FALSE(mismatch_of([&] { (void)server_handshake(ours, node("b"), 65536, by_theirs, {"h", 1}); }));
  auto altered = test::hello_speaking(ours, node("a"), {3, 3});
  altered.back() ^= 1;
  EXPECT_FALSE(mismatch_of([&] { (void)server_handshake(ours, node("b"), 65536, altered, {"h", 1}); }));
  // A revoked node is a stranger too.
  Cluster cluster(suite());
  const auto a = node("a");
  const auto b = node("b");
  const Credentials client(suite(), cluster.credential(a));
  const Credentials server(suite(), cluster.credential(b));
  const ClientHandshake hello(client, a, 65536, Lane::control);
  const auto later = [&] { (void)server_handshake(server, b, 65536, body(hello.hello_blob()), {"h", 1}, nullptr, WireVersions{6, 9}); };
  EXPECT_TRUE(mismatch_of(later));
  cluster.revoked.push_back(cluster.revoke(a.id, 1, "lost"));
  EXPECT_FALSE(mismatch_of(later));
}

// A dialler told the other end's versions by a refusal that proves itself, by key and by certificate,
// has them to log; a refusal from this build's own acceptor is one it believes.
TEST_F(Channel, ADiallerBelievesAProvenRefusal) {
  const auto k = key("cluster");
  ClientHandshake by_key(k, node("a"), 65536, Lane::control);
  const auto told = mismatch_of([&] { (void)by_key.finish(test::refusal_naming(k, body(by_key.hello_blob()), {3, 3})); });
  ASSERT_TRUE(told);
  EXPECT_EQ(to_string(told->theirs), "3..3");
  EXPECT_EQ(to_string(told->ours), "5..5");

  Cluster cluster(suite());
  const auto a = node("a");
  const auto b = node("b");
  const Credentials client(suite(), cluster.credential(a));
  const Credentials server(suite(), cluster.credential(b));
  ClientHandshake by_certificate(client, a, 65536, Lane::control);
  const auto certified = mismatch_of([&] { (void)by_certificate.finish(test::refusal_naming(server, body(by_certificate.hello_blob()), {6, 7})); });
  ASSERT_TRUE(certified);
  EXPECT_EQ(to_string(certified->theirs), "6..7");

  for (const auto& [mine, record, theirs] : {std::tuple(k, a, k), std::tuple(client, a, server)}) {
    ClientHandshake dialler(mine, record, 65536, Lane::control);
    const auto sent = mismatch_of([&] { (void)server_handshake(theirs, b, 65536, body(dialler.hello_blob()), {"h", 1}, nullptr, WireVersions{6, 9}); });
    ASSERT_TRUE(sent);
    EXPECT_TRUE(mismatch_of([&] { (void)dialler.finish(body(sent->refusal)); }));
  }
}

// One that proves nothing tells the dialler nothing but that it was refused.
TEST_F(Channel, AForgedOrReplayedRefusalIsNotBelieved) {
  const auto k = key("cluster");
  const auto believed = [&](const Credentials& mine, const membership::NodeRecord& record, const std::function<Bytes(std::span<const uint8_t>)>& answer) {
    ClientHandshake dialler(mine, record, 65536, Lane::control);
    return mismatch_of([&] { (void)dialler.finish(answer(body(dialler.hello_blob()))); }).has_value();
  };
  const auto a = node("a");
  EXPECT_TRUE(believed(k, a, [&](auto hello) { return test::refusal_naming(k, hello, {3, 3}); }));
  EXPECT_FALSE(believed(k, a, [&](auto hello) { return test::refusal_naming(key("theirs"), hello, {3, 3}); })) << "another cluster's key";
  EXPECT_FALSE(believed(k, a, [&](auto) {
    const ClientHandshake earlier(k, a, 65536, Lane::control);
    return test::refusal_naming(k, body(earlier.hello_blob()), {3, 3});
  })) << "the refusal of an earlier dial";
  // The body is a u32 length, u16 0, u16 min, u16 max, u8 kind.
  EXPECT_FALSE(believed(k, a, [&](auto hello) {
    auto altered = test::refusal_naming(k, hello, {3, 3});
    altered[9] ^= 1;
    return altered;
  })) << "a range written over";
  EXPECT_FALSE(believed(k, a, [&](auto hello) {
    auto altered = test::refusal_naming(k, hello, {3, 3});
    altered[10] = 9;
    return altered;
  })) << "a kind of proof there is not";

  Cluster cluster(suite());
  Cluster other(suite());
  const auto b = node("b");
  const Credentials client(suite(), cluster.credential(a));
  const Credentials server(suite(), cluster.credential(b));
  const Credentials stranger(suite(), other.credential(b));
  const auto by_server = [&](auto hello) { return test::refusal_naming(server, hello, {6, 7}); };
  EXPECT_TRUE(believed(client, a, by_server));
  EXPECT_FALSE(believed(client, a, [&](auto hello) { return test::refusal_naming(stranger, hello, {6, 7}); })) << "another cluster's certificate";
  EXPECT_FALSE(believed(k, a, by_server)) << "a certificate, to a node that holds none";
  EXPECT_FALSE(believed(client, a, [&](auto hello) { return test::refusal_naming(k, hello, {3, 3}); })) << "a key, to a node that holds none";
  EXPECT_FALSE(believed(client, a, [&](auto hello) {
    auto altered = by_server(hello);
    altered.back() ^= 1;
    return altered;
  })) << "a signature altered";
  cluster.revoked.push_back(cluster.revoke(b.id, server.certificate->own.serial(), "lost"));
  EXPECT_FALSE(believed(client, a, by_server)) << "a revoked node's certificate";
}

// Every primitive comes from the credentials' Suite: the key exchange, the MAC, the KDF, the hash,
// the entropy, the signer and verifier and the frames' Aead are each used.
TEST_F(Channel, TheHandshakeAndFramesUseOnlyTheSuite) {
  const auto& base = suite();
  test::CountingEntropy entropy(base.entropy);
  test::CountingKem exchange(base.exchange);
  test::CountingSigner identity(base.identity);
  test::CountingVerifier verifier(base.verifier);
  test::CountingAead frames(base.frames);
  test::CountingKdf kdf(base.kdf);
  test::CountingMac mac(base.mac);
  test::CountingHash hash(base.hash);
  const crypto::Suite counted{entropy, exchange, identity, verifier, frames, kdf, mac, hash, base.certificates, base.passwords, base.tls, base.kdf_v1};
  Cluster cluster(counted);
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  auto client = cluster.credential(a);
  auto server = cluster.credential(b);
  const auto signs_before = identity.calls();
  const auto pair = handshake(Credentials(counted, std::move(client)), a, Credentials(counted, std::move(server)), b);
  EXPECT_EQ(identity.calls() - signs_before, 2u);  // the hello and the ack
  EXPECT_GT(verifier.calls(), 0u);
  EXPECT_EQ(exchange.calls(), 3u);  // generate, encapsulate, decapsulate
  EXPECT_EQ(kdf.calls(), 4u);       // two keys on each side
  EXPECT_GT(hash.calls(), 0u);
  EXPECT_GT(entropy.calls(), 0u);
  EXPECT_EQ(pair.client.suite, &counted);
  const auto keyed = key("cluster");
  const Credentials by_key(counted, *keyed.key);
  const auto keyed_pair = handshake(by_key, 65536, by_key, 65536);
  EXPECT_EQ(mac.calls(), 4u);  // the hello and the ack, made and checked
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(keyed_pair.client, routes);
  FrameOpener opener(keyed_pair.server, routes);
  const auto wire = sealer.seal(1, FrameType::control, message::ping, true, true, Bytes{1, 2});
  opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
  EXPECT_EQ(opener.open(std::span(wire).subspan(frame_header_size)).payload, Bytes({1, 2}));
  EXPECT_EQ(frames.calls(), 2u);
}

// A Kem standing in for the Suite's, answering nothing where told to.
class RefusingKem final : public crypto::Kem {
 public:
  RefusingKem(const crypto::Kem& inner, bool encapsulates, bool decapsulates) : _inner(inner), _encapsulates(encapsulates), _decapsulates(decapsulates) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t seed_size() const noexcept override { return _inner.seed_size(); }
  crypto::KemKeyPair generate() const override { return _inner.generate(); }
  crypto::KemKeyPair derive(const crypto::Secret& seed) const override { return _inner.derive(seed); }
  std::optional<crypto::Encapsulated> encapsulate(std::span<const uint8_t> public_key) const override {
    if (!_encapsulates) return std::nullopt;
    return _inner.encapsulate(public_key);
  }
  std::optional<crypto::Secret> decapsulate(const crypto::Secret& private_key, std::span<const uint8_t> ciphertext) const override {
    if (!_decapsulates) return std::nullopt;
    return _inner.decapsulate(private_key, ciphertext);
  }

 private:
  const crypto::Kem& _inner;
  bool _encapsulates;
  bool _decapsulates;
};

crypto::Suite with_exchange(const crypto::Suite& s, const crypto::Kem& exchange) {
  return {s.entropy, exchange, s.identity, s.verifier, s.frames, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
}

// A hello offering another key exchange than the server's Suite is refused, as are a key and a
// ciphertext the Kem says are not one.
TEST_F(Channel, AnotherKeyExchangeIsRefused) {
  const auto k = key("cluster");
  const crypto::openssl::EvpKem classical(crypto::algorithm::x25519, suite().entropy);
  const auto other = with_exchange(suite(), classical);
  ClientHandshake classical_hello(Credentials(other, *k.key), node("a"), 65536, Lane::control);
  try {
    (void)server_handshake(k, node("b"), 65536, body(classical_hello.hello_blob()), {"h", 1});
    ADD_FAILURE() << "another key exchange was answered";
  } catch (const HandshakeRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("key exchange is not this cluster's"), std::string::npos) << refused.what();
  }
  const RefusingKem no_encapsulation(suite().exchange, false, true);
  const auto server_suite = with_exchange(suite(), no_encapsulation);
  ClientHandshake hello(k, node("a"), 65536, Lane::control);
  EXPECT_THROW(server_handshake(Credentials(server_suite, *k.key), node("b"), 65536, body(hello.hello_blob()), {"h", 1}), HandshakeRefused);
  const RefusingKem no_decapsulation(suite().exchange, true, false);
  const auto client_suite = with_exchange(suite(), no_decapsulation);
  ClientHandshake refusing(Credentials(client_suite, *k.key), node("a"), 65536, Lane::control);
  const auto reply = server_handshake(k, node("b"), 65536, body(refusing.hello_blob()), {"h", 1});
  EXPECT_THROW(refusing.finish(body(reply.response_blob)), HandshakeRefused);
}

// An Aead standing in for the Suite's, with a 16-byte key.
class ShortKeyAead final : public crypto::Aead {
 public:
  explicit ShortKeyAead(const crypto::Aead& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t key_size() const noexcept override { return 16; }
  size_t nonce_size() const noexcept override { return _inner.nonce_size(); }
  size_t tag_size() const noexcept override { return _inner.tag_size(); }
  crypto::Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext,
                     std::span<const uint8_t> aad) const override {
    return _inner.seal(key, nonce, plaintext, aad);
  }
  std::optional<crypto::Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const override {
    return _inner.open(key, nonce, sealed, aad);
  }
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override {
    _inner.seal_into(key, nonce, in, out, aad, tag);
  }
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override {
    return _inner.open_into(key, nonce, tag, in, out, aad);
  }

 private:
  const crypto::Aead& _inner;
};

// Credentials without a Suite, or with one whose frames this wire cannot carry, are a programming
// error on both sides; a session without one makes no sealer or opener.
TEST_F(Channel, ASuiteIsRequiredAndMustFitTheFrames) {
  const auto k = key("cluster");
  Credentials bare = k;
  bare.suite = nullptr;
  EXPECT_THROW(ClientHandshake(bare, node("a"), 65536, Lane::control), std::logic_error);
  ClientHandshake hello(k, node("a"), 65536, Lane::control);
  EXPECT_THROW(server_handshake(bare, node("b"), 65536, body(hello.hello_blob()), {"h", 1}), std::logic_error);
  const ShortKeyAead short_key(suite().frames);
  const crypto::Suite& s = suite();
  const crypto::Suite unfit{s.entropy, s.exchange, s.identity, s.verifier, short_key, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
  EXPECT_THROW(ClientHandshake(Credentials(unfit, *k.key), node("a"), 65536, Lane::control), std::logic_error);
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  const Established none;
  EXPECT_THROW(FrameSealer(none, routes), std::invalid_argument);
  EXPECT_THROW(FrameOpener(none, routes), std::invalid_argument);
}

// The ack says how the server proved itself, inside what it proves: an unknown kind, or one the
// client holds no credential to check, is refused.
TEST_F(Channel, AnAckProvingByWhatTheClientCannotCheckIsRefused) {
  const auto unknown = forged_ack_refusal([](Bytes& ack) { ack.back() = 9; });
  EXPECT_NE(unknown.find("unknown proof"), std::string::npos) << unknown;
  const auto certificate = forged_ack_refusal([](Bytes& ack) { ack.back() = 2; });
  EXPECT_NE(certificate.find("does not hold"), std::string::npos) << certificate;
  // A certificate-only client answered as by a cluster key.
  Cluster cluster{suite()};
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  Credentials both = key("cluster");
  both.certificate = cluster.credential(b);
  ClientHandshake client(Credentials(suite(), cluster.credential(a)), a, 65536, Lane::control);
  const auto reply = server_handshake(both, b, 65536, body(client.hello_blob()), {"h", 1});
  Reader envelope(body(reply.response_blob));
  auto ack = envelope.bytes(max_handshake_blob);
  ack.back() = 1;
  Writer forged;
  forged.bytes(ack);
  forged.bytes(Bytes(48, 0));
  try {
    (void)client.finish(forged.take());
    ADD_FAILURE() << "a key proof was taken by a node without a key";
  } catch (const HandshakeRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("does not hold"), std::string::npos) << refused.what();
  }
}

TEST_F(Channel, AnAckOutsideTheRangeIsRefused) {
  const auto why = forged_ack_refusal([](Bytes& ack) {
    ack[0] = 0;
    ack[1] = 9;
  });
  EXPECT_NE(why.find("outside our range"), std::string::npos) << why;
  const auto zero = forged_ack_refusal([](Bytes& ack) {
    ack[0] = 0;
    ack[1] = 0;
  });
  // Version 0 opens a refusal (wire 4), which an ack's fields are not.
  EXPECT_NE(zero.find("malformed handshake"), std::string::npos) << zero;
}

TEST_F(Channel, ANegotiatedFrameAboveTheLimitIsRefused) {
  // The client offered 16 KiB; the forged ack "negotiates" 32 KiB.
  const auto why = forged_ack_refusal(
      [](Bytes& ack) {
        ack[2] = 0;
        ack[3] = 0;
        ack[4] = 0x80;
        ack[5] = 0;
      },
      16384);
  EXPECT_NE(why.find("invalid frame size"), std::string::npos) << why;
}

// Two nodes of one CA meet by certificate (ML-DSA-65): each checks the
// other's certificate and keeps it; the session works.
TEST_F(Channel, CertificatesProveTheHandshake) {
  Cluster cluster{suite()};
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  const auto pair = handshake(Credentials(suite(), cluster.credential(a)), a, Credentials(suite(), cluster.credential(b)), b);
  EXPECT_EQ(pair.client.version, 5);
  EXPECT_EQ(pair.server.version, 5);
  ASSERT_TRUE(pair.client.peer_certificate && pair.server.peer_certificate);
  EXPECT_EQ(pair.client.peer_certificate->node_id(), b.id);
  EXPECT_EQ(pair.server.peer_certificate->node_id(), a.id);
  EXPECT_EQ(pair.client.keys.tx, pair.server.keys.rx);
  EXPECT_EQ(pair.client.keys.rx, pair.server.keys.tx);
}

// A cluster moving node by node: a node with both a key and a certificate
// meets one with either; two with both use the certificates; a node with only
// a certificate and one with only a key share nothing.
TEST_F(Channel, ANodeWithBothMeetsEither) {
  Cluster cluster{suite()};
  const auto k = key("cluster");
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  const auto both = [&](const membership::NodeRecord& n) {
    Credentials out(k);
    out.certificate = cluster.credential(n);
    return out;
  };
  const auto by_certificate = [](const Pair& pair) { return pair.client.peer_certificate.has_value() && pair.server.peer_certificate.has_value(); };
  EXPECT_TRUE(by_certificate(handshake(both(a), a, both(b), b)));
  EXPECT_FALSE(by_certificate(handshake(both(a), a, Credentials(k), b)));
  EXPECT_FALSE(by_certificate(handshake(Credentials(k), a, both(b), b)));
  EXPECT_TRUE(by_certificate(handshake(both(a), a, Credentials(suite(), cluster.credential(b)), b)));
  ClientHandshake certificate_only(Credentials(suite(), cluster.credential(a)), a, 65536, Lane::control);
  EXPECT_THROW(server_handshake(Credentials(k), b, 65536, body(certificate_only.hello_blob()), {"h", 1}), HandshakeRefused);
  EXPECT_THROW(ClientHandshake(k, node("a"), 65536, Lane::control, Purpose::ordinary, {}, WireVersions{6, 5}), std::invalid_argument);
  EXPECT_THROW(ClientHandshake(k, node("a"), 65536, Lane::control, Purpose::ordinary, {}, WireVersions{0, 5}), std::invalid_argument);
  EXPECT_THROW(Credentials().versions(), std::logic_error);
}

// A node speaks certificates only by holding no cluster key, and then never meets a key-only node
// (0.13.0, the audit; since wire 3 the proof, not the version, says how). The versions a node
// speaks ride in its credentials: a range this build does not speak is refused on either side.
TEST_F(Channel, ANodeMaySpeakCertificatesOnly) {
  Cluster cluster{suite()};
  const auto k = key("cluster");
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  const Credentials strict(suite(), cluster.credential(b));
  EXPECT_EQ(strict.versions().min, 5);
  Credentials both(k);
  both.certificate = cluster.credential(a);
  EXPECT_TRUE(handshake(both, a, strict, b).server.peer_certificate);
  ClientHandshake key_only(Credentials(k), a, 65536, Lane::control);
  EXPECT_THROW(server_handshake(strict, b, 65536, body(key_only.hello_blob()), {"h", 1}), HandshakeRefused);
  Credentials unspeakable(k);
  unspeakable.speak = WireVersions{2, 2};
  EXPECT_THROW(ClientHandshake(unspeakable, a, 65536, Lane::control), std::invalid_argument);
  // A server speaking only what this build does not shares nothing with any hello.
  EXPECT_THROW(server_handshake(unspeakable, b, 65536, body(key_only.hello_blob()), {"h", 1}), HandshakeRefused);
}

// A peer's record in the handshake is held to the credentials' record limits, which are the
// cluster's to set (0.13.0, the audit).
TEST_F(Channel, APeersRecordIsHeldToTheRecordLimits) {
  const auto k = key("cluster");
  auto a = node("10.0.0.1");
  a.adverts["big"] = Bytes(4096, 1);
  const auto b = node("10.0.0.2");
  ClientHandshake hello(Credentials(k), a, 65536, Lane::control);
  EXPECT_THROW(server_handshake(Credentials(k), b, 65536, body(hello.hello_blob()), {"h", 1}), HandshakeRefused);
  Credentials wide(k);
  wide.record_limits.max_advert_value = 8192;
  const auto reply = server_handshake(wide, b, 65536, body(hello.hello_blob()), {"h", 1});
  EXPECT_EQ(reply.session.peer.advert("big")->size(), 4096u);
}

// What a certificate must be, checked inside the handshake both ways:
// this cluster's CA, the receiver's clock, the node the hello names, not
// revoked.
TEST_F(Channel, ACertificateIsCheckedBothWays) {
  Cluster cluster{suite()};
  Cluster other{suite()};
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  const Credentials server(suite(), cluster.credential(b));
  // Another cluster's node.
  EXPECT_THROW(handshake(Credentials(suite(), other.credential(a)), a, server, b), HandshakeRefused);
  // A certificate naming another node than the hello's.
  auto stolen = cluster.credential(node("10.0.0.9"));
  EXPECT_THROW(handshake(Credentials(suite(), stolen), a, server, b), HandshakeRefused);
  // Revoked, by serial or for the whole node.
  auto credential = cluster.credential(a);
  const auto serial = credential.own.serial();
  cluster.revoked.push_back(cluster.revoke(a.id, serial, "lost"));
  EXPECT_THROW(handshake(Credentials(suite(), credential), a, server, b), HandshakeRefused);
  cluster.revoked.clear();
  EXPECT_NO_THROW(handshake(Credentials(suite(), credential), a, server, b));
  // Expired at the receiver's clock.
  cluster.wall.advance(std::chrono::hours(24 * 365 * 3));
  EXPECT_THROW(handshake(Credentials(suite(), cluster.credential(a)), a, server, b), HandshakeRefused);
  cluster.wall.advance(-std::chrono::hours(24 * 365 * 3));
  // And the client checks the server's the same way.
  EXPECT_THROW(handshake(Credentials(suite(), cluster.credential(a)), a, Credentials(suite(), other.credential(b)), b), HandshakeRefused);
}

// Condition (a) of the 0.16.0 design, section 3: node zero names a listener's revocation, so a hello
// from node zero with this CA's certificate naming zero is refused, both ways.
TEST_F(Channel, ACertificateNamingNodeZeroIsRefused) {
  Cluster cluster{suite()};
  auto zero = node("10.0.0.1");
  zero.id = identity::NodeId();
  const auto b = node("10.0.0.2");
  auto key = std::make_shared<const crypto::Secret>(suite().identity.generate());
  auto forged = test::forged_node_certificate(cluster.ca_key, cluster.ca, zero.id, suite().identity.public_key(*key), 99, now_ms, std::chrono::hours(24));
  const CertificateCredential credential{cluster.ca, std::move(forged), std::move(key), {}, &cluster.wall};
  try {
    (void)handshake(Credentials(suite(), credential), zero, Credentials(suite(), cluster.credential(b)), b);
    ADD_FAILURE() << "a certificate naming node zero was taken";
  } catch (const HandshakeRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("node zero"), std::string::npos) << refused.what();
  }
  try {
    (void)handshake(Credentials(suite(), cluster.credential(b)), b, Credentials(suite(), credential), zero);
    ADD_FAILURE() << "a server's certificate naming node zero was taken";
  } catch (const HandshakeRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("node zero"), std::string::npos) << refused.what();
  }
}

// The signature binds the hello: an altered byte is refused.
TEST_F(Channel, ACertificateHelloCannotBeAltered) {
  Cluster cluster{suite()};
  const auto a = node("10.0.0.1");
  const auto b = node("10.0.0.2");
  ClientHandshake hello(Credentials(suite(), cluster.credential(a)), a, 65536, Lane::control);
  auto bent = hello.hello_blob();
  bent[30] ^= 1;
  EXPECT_THROW(server_handshake(Credentials(suite(), cluster.credential(b)), b, 65536, body(bent), {"h", 1}), HandshakeRefused);
}

// The ack tells the client where the server's socket saw it come from:
// how a node learns its candidate addresses without a STUN server.
TEST_F(Channel, TheAckCarriesTheObservedAddress) {
  const auto k = key("cluster");
  const auto pair = handshake(k, 65536, k, 65536);
  EXPECT_EQ(pair.client.observed, (Endpoint{"192.0.2.7", 50123}));
  EXPECT_EQ(pair.client.purpose, Purpose::ordinary);
}

// A punched or relayed connection proves itself inside the hello: the
// acceptor expecting one accepts only that purpose, that token and that
// peer, and a listening server refuses any such hello outright.
TEST_F(Channel, APathTokenIsCheckedInsideTheHandshake) {
  const auto k = key("cluster");
  const auto a = node("10.0.0.1");
  const PathToken token{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  const Expected expected{Purpose::punched, token, a.id};
  {
    ClientHandshake hello(k, a, 65536, Lane::control, Purpose::punched, token);
    auto reply = server_handshake(k, node("b"), 65536, body(hello.hello_blob()), {"h", 1}, &expected);
    EXPECT_EQ(reply.session.purpose, Purpose::punched);
    EXPECT_EQ(hello.finish(body(reply.response_blob)).purpose, Purpose::punched);
  }
  {
    ClientHandshake hello(k, a, 65536, Lane::control, Purpose::punched, token);
    EXPECT_THROW(server_handshake(k, node("b"), 65536, body(hello.hello_blob()), {"h", 1}), HandshakeRefused);
  }
  auto wrong = token;
  wrong[0] ^= 1;
  for (const auto& [purpose, sent, from] :
       {std::tuple{Purpose::punched, wrong, a}, std::tuple{Purpose::relayed, token, a}, std::tuple{Purpose::punched, token, node("10.0.0.9")}}) {
    ClientHandshake hello(k, from, 65536, Lane::control, purpose, sent);
    EXPECT_THROW(server_handshake(k, node("b"), 65536, body(hello.hello_blob()), {"h", 1}, &expected), HandshakeRefused);
  }
  ClientHandshake ordinary(k, a, 65536, Lane::control);
  EXPECT_THROW(server_handshake(k, node("b"), 65536, body(ordinary.hello_blob()), {"h", 1}, &expected), HandshakeRefused);
  EXPECT_THROW(ClientHandshake(k, a, 65536, Lane::control, Purpose::ordinary, token), std::invalid_argument);
}

WireFragment roundtrip(FrameSealer& sealer, FrameOpener& opener, uint64_t id, FrameType type, MessageType message, Bytes payload) {
  const auto wire = sealer.seal(id, type, message, true, true, payload);
  const auto rest = opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
  EXPECT_EQ(rest + frame_header_size, wire.size());
  return opener.open(std::span(wire).subspan(frame_header_size));
}

// At wire 4 the first fragment of a message of more than one tells the message's total, sealed ahead of its
// payload and counted in the frame's limit; the opener lifts it off. No other fragment carries one.
TEST_F(Frames, AtWireFourAFirstFragmentTellsItsMessagesTotal) {
  const auto pair = established();
  ASSERT_EQ(pair.client.version, 5);
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  FrameOpener opener(pair.server, routes);
  const auto open = [&](const Bytes& wire) {
    (void)opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
    return opener.open(std::span(wire).subspan(frame_header_size));
  };
  const auto first = sealer.seal(7, FrameType::control, message::members, true, false, Bytes{1, 2, 3}, 1000);
  EXPECT_EQ(first.size(), frame_overhead + 3 + 8);
  const auto opened = open(first);
  EXPECT_EQ(opened.total, std::optional<uint64_t>(1000));
  EXPECT_EQ(opened.payload, Bytes({1, 2, 3}));
  const auto rest = open(sealer.seal(7, FrameType::control, message::members, false, true, Bytes{4}));
  EXPECT_FALSE(rest.total);
  EXPECT_EQ(rest.payload, Bytes({4}));
  EXPECT_FALSE(open(sealer.seal(8, FrameType::control, message::members, true, true, Bytes{5})).total);
  EXPECT_THROW(sealer.seal(9, FrameType::control, message::members, true, true, Bytes{5}, 1), std::invalid_argument);
  EXPECT_THROW(sealer.seal(9, FrameType::control, message::members, false, false, Bytes{5}, 9), std::invalid_argument);
  EXPECT_THROW(sealer.seal(9, FrameType::control, message::members, true, false, Bytes{5}), std::invalid_argument);
  EXPECT_NO_THROW(sealer.seal(9, FrameType::control, message::members, true, false, Bytes(pair.client.max_frame - 8, 0), 1 << 20));
  EXPECT_THROW(sealer.seal(9, FrameType::control, message::members, true, false, Bytes(pair.client.max_frame - 7, 0), 1 << 20), std::invalid_argument);
}

// A frame sealed here by hand, under the client's key, so a case can send what no sealer would. The header is
// the caller's own bytes.
Bytes sealed_by_hand(const Established& session, const Bytes& header, const Bytes& payload) {
  Bytes out = header;
  out.resize(header.size() + 12 + 16 + payload.size());
  const std::span<uint8_t> whole(out);
  const auto nonce = whole.subspan(header.size(), 12);
  session.suite->entropy.fill(nonce);
  session.suite->frames.seal_into(session.keys.tx, nonce, payload, whole.subspan(header.size() + 28), whole.first(header.size()),
                                  whole.subspan(header.size() + 12, 16));
  return out;
}

// Wire 4's header: magic u16, frame, flags, size u32, type u64, counter u64, request id u64.
Bytes header_by_hand(uint8_t flags, uint32_t size, uint64_t type, uint64_t counter, uint64_t request_id) {
  Writer out;
  out.u16(0x444e);
  out.u8(static_cast<uint8_t>(FrameType::control));
  out.u8(flags);
  out.u32(size);
  out.u64(type);
  out.u64(counter);
  out.u64(request_id);
  return out.take();
}

// The header's layout is the wire spec's: a frame laid out by hand from it opens, all 64 bits of the type
// with it, and the sealer's own header is those bytes.
TEST_F(Frames, TheHeaderIsThirtyTwoBytesAsTheSpecLaysThemOut) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameOpener opener(pair.server, routes);
  const auto header = header_by_hand(3, 2, 0xb1d0801dcb80cc2f, 1, 0x0102030405060708);
  ASSERT_EQ(header.size(), 32u);
  ASSERT_EQ(frame_header_size, 32u);
  const auto wire = sealed_by_hand(pair.client, header, Bytes{4, 5});
  (void)opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
  const auto opened = opener.open(std::span(wire).subspan(frame_header_size));
  EXPECT_EQ(opened.type, MessageType{0xb1d0801dcb80cc2f});
  EXPECT_EQ(opened.request_id, 0x0102030405060708u);
  EXPECT_EQ(opened.payload, Bytes({4, 5}));
  FrameSealer sealer(pair.client, routes);
  const auto sealed = sealer.seal(0x0102030405060708, FrameType::control, MessageType{0xb1d0801dcb80cc2f}, true, true, Bytes{4, 5});
  EXPECT_EQ(Bytes(sealed.begin(), sealed.begin() + frame_header_size), header);
}

// A wire-3 frame (0.15.x's) has the same first two bytes, then the rest of its magic, 0 and 1, where wire 4
// has the frame's type and flags: no type is 0, so the header alone refuses it, whatever follows.
TEST_F(Frames, AWireThreeFrameIsRefusedAtItsHeader) {
  const auto pair = established();
  FrameOpener opener(pair.server, std::make_shared<const RouteTable>(RouteTable::with_dannan_types()));
  Writer three;
  three.u32(0x444e0001);
  three.u8(static_cast<uint8_t>(FrameType::control));
  three.u8(3);
  three.u16(1);
  three.u32(4);
  three.u64(1);
  three.u64(7);
  auto wire = three.take();
  ASSERT_EQ(wire.size(), 28u);
  wire.resize(frame_header_size);
  EXPECT_THROW(opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size)), FrameRefused);
}

// Each byte of the header wrong on its own: refused at the header where a field cannot be so, and by the
// tag, which covers all of it, where it could.
TEST_F(Frames, AnyByteOfTheHeaderChangedIsRefused) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  for (size_t at = 0; at < frame_header_size; ++at) {
    FrameSealer sealer(pair.client, routes);
    FrameOpener opener(pair.server, routes);
    auto wire = sealer.seal(1, FrameType::control, MessageType{0xb1d0801dcb80cc2f}, true, true, Bytes(8, 1));
    wire[at] ^= 0x80;
    EXPECT_THROW(
        {
          (void)opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
          (void)opener.open(std::span(wire).subspan(frame_header_size));
        },
        FrameRefused)
        << at;
  }
}

// A first fragment too short to hold its total ends the session.
TEST_F(Frames, AFirstFragmentWithoutRoomForItsTotalIsRefused) {
  const auto pair = established();
  FrameOpener opener(pair.server, std::make_shared<const RouteTable>(RouteTable::with_dannan_types()));
  const auto wire = sealed_by_hand(pair.client, header_by_hand(1, 7, static_cast<uint64_t>(message::members), 1, 7), Bytes(7, 1));
  (void)opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
  EXPECT_THROW(opener.open(std::span(wire).subspan(frame_header_size)), FrameRefused);
}

TEST_F(Frames, CarryTheirHeaderAndPayloadAcross) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  FrameOpener opener(pair.server, routes);
  const auto fragment = roundtrip(sealer, opener, 7, FrameType::control, message::members, Bytes{1, 2, 3});
  EXPECT_EQ(fragment.request_id, 7u);
  EXPECT_EQ(fragment.frame, FrameType::control);
  EXPECT_EQ(fragment.type, message::members);
  EXPECT_TRUE(fragment.first);
  EXPECT_TRUE(fragment.last);
  EXPECT_EQ(fragment.payload, Bytes({1, 2, 3}));
}

// With a pool, a frame of any size from 16 KiB opens into a buffer of the session's largest frame,
// one size that always fits the next, so frames go round the pool rather than through malloc
// (Dagda's heaptrack: 1643 takes averaging 68 KiB, under the floor, never kept). A small one
// (a ping) is a plain allocation.
TEST_F(Frames, WithAPoolFramesOpenIntoBuffersOfTheLargestFrame) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  auto pool = std::make_shared<sched::BufferPool>(16 * 1024 * 1024, 1024);
  FrameSealer sealer(pair.client, routes);
  FrameOpener opener(pair.server, routes, pool);
  auto first = roundtrip(sealer, opener, 1, FrameType::control, message::members, Bytes(20 * 1024, 7));
  EXPECT_EQ(first.payload.size(), 20u * 1024);
  EXPECT_EQ(first.payload.capacity(), pair.server.max_frame);
  const auto* block = first.payload.data();
  pool->give(std::move(first.payload));
  const auto second = roundtrip(sealer, opener, 2, FrameType::control, message::members, Bytes(40 * 1024, 9));
  EXPECT_EQ(second.payload.data(), block);
  EXPECT_EQ(second.payload, Bytes(40 * 1024, 9));
  const auto small = roundtrip(sealer, opener, 3, FrameType::control, message::members, Bytes(100, 1));
  EXPECT_EQ(small.payload.capacity(), 100u);
}

// The header opens with Dannan's magic, "DN"; the wire's version is the handshake's to settle.
TEST_F(Frames, OpenWithDannansMagic) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  const auto wire = sealer.seal(1, FrameType::control, message::ping, true, true, Bytes{});
  EXPECT_EQ(Bytes(wire.begin(), wire.begin() + 4), (Bytes{'D', 'N', 1, 3}));
}

// The overhead: a 32-byte header, a 12-byte nonce and a 16-byte tag.
TEST_F(Frames, CostSixtyBytesOfOverhead) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  EXPECT_EQ(sealer.seal(1, FrameType::control, message::ping, true, true, Bytes(100, 0)).size(), 160u);
  EXPECT_EQ(frame_overhead, 60u);
}

TEST_F(Frames, NothingLargerThanTheNegotiatedLimitIsSent) {
  const auto k = key("cluster");
  const auto pair = handshake(k, 4096, k, 4096);
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  EXPECT_THROW(sealer.seal(1, FrameType::control, message::ping, true, true, Bytes(4097, 0)), std::invalid_argument);
  EXPECT_NO_THROW(sealer.seal(1, FrameType::control, message::ping, true, true, Bytes(4096, 0)));
}

TEST_F(Frames, ATamperedFragmentIsRefused) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  for (const size_t at : {size_t{27}, size_t{60}}) {
    FrameSealer sealer(pair.client, routes);
    FrameOpener opener(pair.server, routes);
    auto wire = sealer.seal(1, FrameType::control, message::members, true, true, Bytes(8, 1));
    wire[at] ^= 1;
    EXPECT_THROW(
        {
          opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
          opener.open(std::span(wire).subspan(frame_header_size));
        },
        FrameRefused)
        << at;
  }
}

TEST_F(Frames, AReplayedFragmentIsRefused) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  FrameOpener opener(pair.server, routes);
  const auto wire = sealer.seal(1, FrameType::control, message::members, true, true, Bytes{9});
  opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size));
  opener.open(std::span(wire).subspan(frame_header_size));
  EXPECT_THROW(opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size)), FrameRefused);
}

// The receiver, not the sender's lane choice, keeps object traffic off the
// control lane: the opener refuses on the header.
TEST_F(Frames, AMessageOffItsLaneOrClassIsRefusedOnItsHeader) {
  const auto pair = established();
  auto table = RouteTable::with_dannan_types();
  const auto get_object = table.add({"test/get_object", Lanes::data, net::Frames::not_control, false});
  const auto routes = std::make_shared<const RouteTable>(std::move(table));
  // The sender's table has never heard of the rule; the receiver's has.
  FrameSealer sealer(pair.client, std::make_shared<const RouteTable>(RouteTable::with_dannan_types()));
  FrameOpener opener(pair.server, routes);
  const auto wire = sealer.seal(1, FrameType::control, get_object, true, true, Bytes{1});
  EXPECT_THROW(opener.header(std::span<const uint8_t, frame_header_size>(wire.data(), frame_header_size)), FrameRefused);
}

TEST_F(Frames, TheSenderRefusesWhatItsOwnTableForbids) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  EXPECT_THROW(sealer.seal(1, FrameType::loader, message::members, true, true, Bytes{1}), std::invalid_argument);
}

TEST_F(Frames, CountersAdvanceOnEachSide) {
  const auto pair = established();
  const auto routes = std::make_shared<const RouteTable>(RouteTable::with_dannan_types());
  FrameSealer sealer(pair.client, routes);
  FrameOpener opener(pair.server, routes);
  for (uint64_t i = 1; i <= 5; ++i) roundtrip(sealer, opener, i, FrameType::control, message::ping, Bytes{});
  EXPECT_EQ(sealer.counter(), 5u);
  EXPECT_EQ(opener.counter(), 5u);
}

}  // namespace
}  // namespace dannan::net
