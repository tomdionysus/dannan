//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/channel.h"

#include <algorithm>
#include <cstring>

namespace dannan::net {
namespace {

// "DN". The version is the handshake's; a wire-3 frame's next byte is 0, which is no frame type.
constexpr uint16_t frame_magic = 0x444e;
constexpr uint8_t flag_first = 0x01;
constexpr uint8_t flag_last = 0x02;
constexpr size_t frame_key_size = 32;
constexpr size_t frame_nonce_size = 12;
constexpr size_t frame_tag_size = 16;
// A key proof's tag; room for any Mac.
constexpr size_t max_mac_size = 256;

Bytes framed(const Bytes& body) {
  Writer writer;
  writer.u32(static_cast<uint32_t>(body.size()));
  writer.raw(body);
  return writer.take();
}

// The Suite a handshake is made with. Frames are laid out for a 32-byte key, a 12-byte nonce and
// a 16-byte tag; a Suite whose frames Aead is otherwise cannot carry this wire.
const crypto::Suite& suite_of(const crypto::Suite* suite) {
  if (!suite) throw std::logic_error("credentials without a crypto suite");
  if (suite->frames.key_size() != frame_key_size || suite->frames.nonce_size() != frame_nonce_size || suite->frames.tag_size() != frame_tag_size)
    throw std::logic_error("the suite's frames need a 32-byte key, a 12-byte nonce and a 16-byte tag");
  return *suite;
}

const crypto::Suite& session_suite(const Established& session, const char* who) {
  if (!session.suite) throw std::invalid_argument(std::string(who) + ": a session without a crypto suite");
  return *session.suite;
}

// Both directions' keys, bound to the transcript, both ids and both nonces.
// The client sends with c2s; the server with s2c.
std::pair<std::array<uint8_t, 32>, std::array<uint8_t, 32>> derive_keys(const crypto::Suite& suite, const crypto::Secret& shared, std::span<const uint8_t> salt,
                                                                        const Bytes& hello, const Bytes& ack, const identity::NodeId& client,
                                                                        const identity::NodeId& server, const std::array<uint8_t, 32>& client_nonce,
                                                                        const std::array<uint8_t, 32>& server_nonce) {
  Writer transcript;
  transcript.bytes(hello);
  transcript.bytes(ack);
  const auto digest = suite.hash.digest(transcript.data());
  const auto key = [&](const char* direction) {
    Writer info;
    info.string("dannan/keys/3");
    info.string(direction);
    info.bytes(digest);
    info.fixed(client.bytes);
    info.fixed(server.bytes);
    info.fixed(client_nonce);
    info.fixed(server_nonce);
    const auto derived = suite.kdf.derive(shared.reveal(), salt, info.data(), frame_key_size);
    std::array<uint8_t, 32> out{};
    std::copy_n(derived.reveal().begin(), out.size(), out.begin());
    return out;
  };
  return {key("c2s"), key("s2c")};
}

std::array<uint8_t, 32> random32(crypto::Entropy& entropy) {
  std::array<uint8_t, 32> out{};
  entropy.fill(out);
  return out;
}

void check_limit(size_t size) {
  if (size < min_frame_size || size > max_frame_size) throw HandshakeRefused("max frame size must be 4K..4M");
}

// A range this build can speak: well formed, and holding a version it knows.
void validate_versions(WireVersions versions) {
  if (!versions.min || versions.min > versions.max) throw std::invalid_argument("a wire version range is min..max from 1");
  if (versions.max < min_wire_version || versions.min > max_wire_version)
    throw std::invalid_argument("this build speaks wire versions " + std::to_string(min_wire_version) + ".." + std::to_string(max_wire_version));
}

// Decode errors in a handshake are refusals, not crashes.
template <class F>
auto refusing(F&& f) {
  try {
    return f();
  } catch (const DecodeError& error) {
    throw HandshakeRefused(std::string("malformed handshake: ") + error.what());
  }
}

constexpr uint8_t proof_by_key = 1;
constexpr uint8_t proof_by_certificate = 2;

Bytes concat(std::initializer_list<std::span<const uint8_t>> parts) {
  Bytes out;
  for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
  return out;
}

std::span<const uint8_t> text(const char* s) { return {reinterpret_cast<const uint8_t*>(s), std::strlen(s)}; }

// A cluster's id under its CA, through the Suite's Hash.
std::array<uint8_t, 16> certificate_cluster(const crypto::Suite& suite, const identity::Certificate& ca) { return identity::cluster_id_of(ca, suite.hash); }

// A peer's certificate, checked: this cluster's CA, the receiver's clock,
// naming `node` if one is given, not revoked.
identity::Certificate checked_certificate(const crypto::Suite& suite, const CertificateCredential& mine, std::span<const uint8_t> der,
                                          const std::optional<identity::NodeId>& node) {
  identity::Certificate certificate = [&] {
    try {
      return identity::Certificate::from_der(der);
    } catch (const std::runtime_error& error) {
      throw HandshakeRefused(std::string("not a certificate: ") + error.what());
    }
  }();
  if (const auto why = suite.certificates.check_node(suite.verifier, certificate, mine.ca, mine.wall->unix_ms()); !why.empty()) throw HandshakeRefused(why);
  if (node && certificate.node_id() != *node) throw HandshakeRefused("the certificate names another node");
  if (mine.revoked && mine.revoked(certificate)) throw HandshakeRefused("the certificate is revoked");
  return certificate;
}

void check_signature(const crypto::Suite& suite, const identity::Certificate& certificate, std::span<const uint8_t> message,
                     std::span<const uint8_t> signature) {
  if (!suite.verifier.verify(certificate.public_key(), message, signature)) throw HandshakeRefused("the signature does not verify");
}

Bytes sign(const crypto::Suite& suite, const CertificateCredential& mine, std::span<const uint8_t> message) {
  if (!mine.key) throw std::logic_error("a certificate credential without its key");
  return suite.identity.sign(*mine.key, message);
}

// A version no wire has: an ack that opens with it is a refusal.
constexpr uint16_t refused_version = 0;

// What a refusal's proof is made over. The hello holds the dialler's nonce, so it answers that dial alone.
Bytes refusal_material(std::span<const uint8_t> hello, std::span<const uint8_t> refusal) { return concat({text("dannan/refusal/1"), hello, refusal}); }

// The refusal of a proven peer that shares no wire version, proven as the peer proved itself.
Bytes refusal_blob(const crypto::Suite& suite, const Credentials& credentials, uint8_t kind, std::span<const uint8_t> hello, const WireVersions& ours) {
  Writer writer;
  writer.u16(refused_version);
  writer.u16(ours.min);
  writer.u16(ours.max);
  writer.u8(kind);
  const auto refusal = writer.take();
  const auto material = refusal_material(hello, refusal);
  Writer envelope;
  envelope.bytes(refusal);
  if (kind == proof_by_key) {
    envelope.bytes(suite.mac.compute(credentials.key->auth().reveal(), material));
  } else {
    envelope.bytes(credentials.certificate->own.der());
    envelope.bytes(sign(suite, *credentials.certificate, material));
  }
  return framed(envelope.data());
}

// The versions a refusal names, once its proof checks; `reader` is past its version and `envelope` past it.
WireVersions checked_refusal(const crypto::Suite& suite, const Credentials& credentials, std::span<const uint8_t> hello, std::span<const uint8_t> refusal,
                             Reader& reader, Reader& envelope) {
  WireVersions theirs;
  theirs.min = reader.u16();
  theirs.max = reader.u16();
  const auto kind = reader.u8();
  reader.finish();
  const auto material = refusal_material(hello, refusal);
  if (kind == proof_by_key && credentials.key) {
    const auto mac = envelope.bytes(max_mac_size);
    envelope.finish();
    if (!suite.mac.verify(credentials.key->auth().reveal(), material, mac)) throw HandshakeRefused("a refusal that proves nothing");
  } else if (kind == proof_by_certificate && credentials.certificate) {
    const auto der = envelope.bytes(max_handshake_blob);
    const auto signature = envelope.bytes(max_handshake_blob);
    envelope.finish();
    check_signature(suite, checked_certificate(suite, *credentials.certificate, der, std::nullopt), material, signature);
  } else {
    throw HandshakeRefused("a refusal that proves nothing");
  }
  return theirs;
}

}  // namespace

std::string to_string(const WireVersions& versions) { return std::to_string(versions.min) + ".." + std::to_string(versions.max); }

WireVersionMismatch::WireVersionMismatch(WireVersions ours_, WireVersions theirs_, std::optional<identity::NodeId> peer_, Bytes refusal_)
    : HandshakeRefused("no common wire version: ours " + to_string(ours_) + ", theirs " + to_string(theirs_)),
      ours(ours_),
      theirs(theirs_),
      peer(peer_),
      refusal(std::move(refusal_)) {}

WireVersions Credentials::versions() const {
  if (!key && !certificate) throw std::logic_error("credentials hold neither a cluster key nor a certificate");
  if (speak) return *speak;
  return {min_wire_version, max_wire_version};
}

const char* purpose_name(Purpose purpose) noexcept {
  switch (purpose) {
    case Purpose::ordinary:
      return "ordinary";
    case Purpose::punched:
      return "punched";
    case Purpose::relayed:
      return "relayed";
  }
  return "unknown";
}

void validate_frame_limit(size_t size) {
  if (size < min_frame_size || size > max_frame_size) throw std::invalid_argument("max frame size must be 4K..4M");
}

ClientHandshake::ClientHandshake(Credentials credentials, membership::NodeRecord local, size_t max_frame, Lane lane, Purpose purpose, PathToken token,
                                 std::optional<WireVersions> versions)
    : _credentials(std::move(credentials)), _local(std::move(local)), _max_frame(max_frame), _lane(lane), _purpose(purpose) {
  const auto& suite = suite_of(_credentials.suite);
  validate_frame_limit(_max_frame);
  _versions = versions ? *versions : _credentials.versions();
  validate_versions(_versions);
  if (_purpose == Purpose::ordinary && token != PathToken{}) throw std::invalid_argument("an ordinary connection carries no path token");
  _nonce = random32(suite.entropy);
  _ephemeral = suite.exchange.generate();
  Writer hello;
  hello.u16(_versions.min);
  hello.u16(_versions.max);
  hello.u32(static_cast<uint32_t>(_max_frame));
  hello.u8(static_cast<uint8_t>(_lane));
  hello.fixed(_local.id.bytes);
  hello.fixed(_nonce);
  hello.u16(suite.exchange.id());
  hello.bytes(_ephemeral.public_key);
  hello.u8(static_cast<uint8_t>(_purpose));
  if (_purpose != Purpose::ordinary) hello.fixed(token);
  membership::encode(hello, _local);
  _hello = hello.take();
  Writer envelope;
  envelope.bytes(_hello);
  envelope.u8(static_cast<uint8_t>((_credentials.key ? 1 : 0) + (_credentials.certificate ? 1 : 0)));
  if (_credentials.key) {
    const auto& key = *_credentials.key;
    const auto cluster = key.cluster_id();
    envelope.u8(proof_by_key);
    envelope.fixed(cluster);
    envelope.bytes(suite.mac.compute(key.auth().reveal(), concat({text("dannan/hello/3"), _hello, cluster})));
  }
  if (_credentials.certificate) {
    const auto& mine = *_credentials.certificate;
    const auto cluster = certificate_cluster(suite, mine.ca);
    envelope.u8(proof_by_certificate);
    envelope.fixed(cluster);
    envelope.bytes(mine.own.der());
    envelope.bytes(sign(suite, mine, concat({text("dannan/hello/3"), _hello, cluster})));
  }
  _blob = framed(envelope.data());
}

ClientHandshake::~ClientHandshake() = default;

Established ClientHandshake::finish(std::span<const uint8_t> response) {
  const auto& suite = *_credentials.suite;
  return refusing([&] {
    Reader envelope(response);
    const auto ack = envelope.bytes(max_handshake_blob);
    Reader reader(ack);
    const auto version = reader.u16();
    if (version == refused_version) throw WireVersionMismatch(_versions, checked_refusal(suite, _credentials, _hello, ack, reader, envelope));
    if (version < _versions.min || version > _versions.max) throw HandshakeRefused("peer chose a wire version outside our range");
    const size_t negotiated = reader.u32();
    check_limit(negotiated);
    if (static_cast<Lane>(reader.u8()) != _lane) throw HandshakeRefused("peer acknowledged the wrong transport lane");
    if (negotiated > _max_frame) throw HandshakeRefused("peer negotiated an invalid frame size");
    identity::NodeId server_id{reader.fixed<16>()};
    const auto server_nonce = reader.fixed<32>();
    const auto ciphertext = reader.bytes(max_handshake_blob);
    auto peer = membership::decode(reader, _credentials.record_limits);
    Endpoint observed;
    observed.host = reader.string(4096);
    observed.port = reader.u16();
    const auto kind = reader.u8();
    reader.finish();
    if (peer.id != server_id) throw HandshakeRefused("peer identity mismatch");

    std::optional<identity::Certificate> peer_certificate;
    Bytes salt;
    const auto material = concat({text("dannan/ack/3"), _hello, ack});
    if (kind == proof_by_key) {
      if (!_credentials.key) throw HandshakeRefused("peer proved itself by a cluster key, which this node does not hold");
      const auto mac = envelope.bytes(max_mac_size);
      envelope.finish();
      if (!suite.mac.verify(_credentials.key->auth().reveal(), material, mac)) throw HandshakeRefused("peer auth failed");
      salt.assign(_credentials.key->auth().reveal().begin(), _credentials.key->auth().reveal().end());
    } else if (kind == proof_by_certificate) {
      if (!_credentials.certificate) throw HandshakeRefused("peer proved itself by a certificate, which this node does not hold");
      const auto der = envelope.bytes(max_handshake_blob);
      const auto signature = envelope.bytes(max_handshake_blob);
      envelope.finish();
      peer_certificate = checked_certificate(suite, *_credentials.certificate, der, server_id);
      check_signature(suite, *peer_certificate, material, signature);
      const auto cluster = certificate_cluster(suite, _credentials.certificate->ca);
      salt.assign(cluster.begin(), cluster.end());
    } else {
      throw HandshakeRefused("unknown proof");
    }
    if (_credentials.admit)
      if (const auto why = _credentials.admit(peer); !why.empty()) throw HandshakeRefused(why);

    const auto shared = suite.exchange.decapsulate(_ephemeral.private_key, ciphertext);
    _ephemeral.private_key = crypto::Secret();
    if (!shared) throw HandshakeRefused("the ack's key exchange is not one");
    auto [c2s, s2c] = derive_keys(suite, *shared, salt, _hello, ack, _local.id, peer.id, _nonce, server_nonce);
    Established out;
    out.peer = std::move(peer);
    out.lane = _lane;
    out.max_frame = negotiated;
    out.version = version;
    out.purpose = _purpose;
    out.observed = std::move(observed);
    out.peer_certificate = std::move(peer_certificate);
    out.keys.tx = c2s;
    out.keys.rx = s2c;
    out.keys.session_id = _nonce;
    out.suite = &suite;
    return out;
  });
}

ServerReply server_handshake(const Credentials& credentials, const membership::NodeRecord& local, size_t max_frame, std::span<const uint8_t> envelope_bytes,
                             const Endpoint& remote, const Expected* expected, std::optional<WireVersions> versions_given) {
  const auto& suite = suite_of(credentials.suite);
  validate_frame_limit(max_frame);
  const auto versions = versions_given ? *versions_given : credentials.versions();
  if (!versions.min || versions.min > versions.max) throw std::invalid_argument("a wire version range is min..max from 1");
  return refusing([&] {
    Reader envelope(envelope_bytes);
    const auto hello = envelope.bytes(max_handshake_blob);
    // The proofs, by kind; each names the cluster it proves.
    struct Proof {
      std::array<uint8_t, 16> cluster{};
      Bytes mac;
      Bytes der;
      Bytes signature;
    };
    std::optional<Proof> by_key, by_certificate;
    const auto proofs = envelope.u8();
    if (proofs > 2) throw HandshakeRefused("too many proofs");
    for (uint8_t i = 0; i < proofs; ++i) {
      const auto kind = envelope.u8();
      Proof proof;
      proof.cluster = envelope.fixed<16>();
      if (kind == proof_by_key) {
        proof.mac = envelope.bytes(max_mac_size);
        by_key = std::move(proof);
      } else if (kind == proof_by_certificate) {
        proof.der = envelope.bytes(max_handshake_blob);
        proof.signature = envelope.bytes(max_handshake_blob);
        by_certificate = std::move(proof);
      } else {
        throw HandshakeRefused("unknown proof");
      }
    }
    envelope.finish();

    Reader reader(hello);
    const auto their_min = reader.u16();
    const auto their_max = reader.u16();
    if (!their_min || their_min > their_max) throw HandshakeRefused("invalid wire version range");
    // To here, and no further, a hello is laid out alike in every wire version, as its envelope is.
    const size_t peer_max = reader.u32();
    const auto lane_byte = reader.u8();
    identity::NodeId client_id{reader.fixed<16>()};

    // A certificate if both hold one of this cluster, else the cluster key.
    uint8_t kind = 0;
    std::optional<identity::Certificate> peer_certificate;
    const auto prove = [&] {
      std::string refused = "the hello proves nothing this node can check";
      if (credentials.certificate && by_certificate) {
        const auto& mine = *credentials.certificate;
        if (by_certificate->cluster != certificate_cluster(suite, mine.ca)) {
          refused = "wrong cluster";
        } else {
          peer_certificate = checked_certificate(suite, mine, by_certificate->der, client_id);
          check_signature(suite, *peer_certificate, concat({text("dannan/hello/3"), hello, by_certificate->cluster}), by_certificate->signature);
          kind = proof_by_certificate;
        }
      }
      if (!kind && credentials.key && by_key) {
        const auto& key = *credentials.key;
        if (by_key->cluster != key.cluster_id()) {
          refused = "wrong cluster";
        } else if (!suite.mac.verify(key.auth().reveal(), concat({text("dannan/hello/3"), hello, by_key->cluster}), by_key->mac)) {
          throw HandshakeRefused("client auth failed");
        } else {
          kind = proof_by_key;
        }
      }
      if (!kind) throw HandshakeRefused(refused);
    };

    // The highest version both speak and this build knows. A peer that shares none is told so, and
    // only once it has proved itself: a stranger learns nothing, and raises no warning.
    const WireVersions ours{std::max(versions.min, min_wire_version), std::min(versions.max, max_wire_version)};
    const auto version = std::min(their_max, ours.max);
    if (version < std::max(their_min, ours.min)) {
      prove();
      throw WireVersionMismatch(ours, {their_min, their_max}, client_id, refusal_blob(suite, credentials, kind, hello, ours));
    }
    check_limit(peer_max);
    if (lane_byte < 1 || lane_byte > 3) throw HandshakeRefused("invalid transport lane");
    const auto lane = static_cast<Lane>(lane_byte);
    const auto client_nonce = reader.fixed<32>();
    const auto exchange = reader.u16();
    const auto client_public = reader.bytes(max_handshake_blob);
    const auto purpose_byte = reader.u8();
    if (purpose_byte > static_cast<uint8_t>(Purpose::relayed)) throw HandshakeRefused("invalid connection purpose");
    const auto purpose = static_cast<Purpose>(purpose_byte);
    PathToken token{};
    if (purpose != Purpose::ordinary) token = reader.fixed<16>();
    auto peer = membership::decode(reader, credentials.record_limits);
    reader.finish();
    if (peer.id != client_id) throw HandshakeRefused("client identity mismatch");

    if (exchange != suite.exchange.id()) throw HandshakeRefused("the hello's key exchange is not this cluster's");

    prove();
    if (!expected) {
      if (purpose != Purpose::ordinary) throw HandshakeRefused(std::string("a ") + purpose_name(purpose) + " connection nobody expected");
    } else if (purpose != expected->purpose || !identity::constant_time_equal(token, expected->token) || client_id != expected->peer) {
      throw HandshakeRefused(std::string("not the expected ") + purpose_name(expected->purpose) + " connection");
    }
    if (peer.host.empty() || peer.host == "0.0.0.0" || peer.host == "::") peer.host = remote.host;
    if (credentials.admit)
      if (const auto why = credentials.admit(peer); !why.empty()) throw HandshakeRefused(why);

    auto encapsulated = suite.exchange.encapsulate(client_public);
    if (!encapsulated) throw HandshakeRefused("the hello's key exchange key is not one");
    const auto negotiated = std::min(peer_max, max_frame);
    const auto server_nonce = random32(suite.entropy);
    Writer ack_writer;
    ack_writer.u16(version);
    ack_writer.u32(static_cast<uint32_t>(negotiated));
    ack_writer.u8(lane_byte);
    ack_writer.fixed(local.id.bytes);
    ack_writer.fixed(server_nonce);
    ack_writer.bytes(encapsulated->ciphertext);
    membership::encode(ack_writer, local);
    ack_writer.string(remote.host);
    ack_writer.u16(remote.port);
    ack_writer.u8(kind);
    const auto ack = ack_writer.take();

    Writer response;
    response.bytes(ack);
    Bytes salt;
    const auto material = concat({text("dannan/ack/3"), hello, ack});
    if (kind == proof_by_key) {
      response.bytes(suite.mac.compute(credentials.key->auth().reveal(), material));
      salt.assign(credentials.key->auth().reveal().begin(), credentials.key->auth().reveal().end());
    } else {
      const auto& mine = *credentials.certificate;
      response.bytes(mine.own.der());
      response.bytes(sign(suite, mine, material));
      const auto cluster = certificate_cluster(suite, mine.ca);
      salt.assign(cluster.begin(), cluster.end());
    }

    auto [c2s, s2c] = derive_keys(suite, encapsulated->shared, salt, hello, ack, peer.id, local.id, client_nonce, server_nonce);
    ServerReply out;
    out.response_blob = framed(response.data());
    out.session.peer = std::move(peer);
    out.session.lane = lane;
    out.session.max_frame = negotiated;
    out.session.version = version;
    out.session.purpose = purpose;
    out.session.peer_certificate = std::move(peer_certificate);
    out.session.keys.tx = s2c;
    out.session.keys.rx = c2s;
    out.session.keys.session_id = client_nonce;
    out.session.suite = &suite;
    return out;
  });
}

FrameSealer::FrameSealer(const Established& session, std::shared_ptr<const RouteTable> routes)
    : _aead(session_suite(session, "FrameSealer").frames),
      _entropy(session.suite->entropy),
      _key(session.keys.tx),
      _lane(session.lane),
      _max_frame(session.max_frame),
      _routes(std::move(routes)) {
  if (!_routes) throw std::invalid_argument("FrameSealer: a route table is required");
}

FrameSealer::~FrameSealer() { identity::cleanse(_key); }

Bytes FrameSealer::seal(uint64_t request_id, sched::FrameType frame, MessageType type, bool first, bool last, std::span<const uint8_t> payload,
                        std::optional<uint64_t> total) {
  const bool tells = first && !last;
  if (total.has_value() != tells)
    throw std::invalid_argument(tells ? "the first fragment of a message of more than one tells its total"
                                      : "only the first fragment of a message of more than one tells a total");
  if (total && *total <= payload.size()) throw std::invalid_argument("a told total is more than its first fragment");
  const size_t size = payload.size() + (total ? told_total_size : 0);
  if (size > _max_frame) throw std::invalid_argument("frame payload exceeds the negotiated limit");
  if (!_routes->allowed(type, _lane, frame))
    throw std::invalid_argument("message " + _routes->name(type) + " may not travel as " + sched::frame_type_name(frame) + " on the " + lane_name(_lane) +
                                " lane");
  Writer header;
  header.u16(frame_magic);
  header.u8(static_cast<uint8_t>(frame));
  header.u8(static_cast<uint8_t>((first ? flag_first : 0) | (last ? flag_last : 0)));
  header.u32(static_cast<uint32_t>(size));
  header.u64(static_cast<uint64_t>(type));
  header.u64(++_counter);
  header.u64(request_id);
  auto out = header.take();
  out.resize(frame_header_size + frame_nonce_size + frame_tag_size + size);
  const std::span<uint8_t> whole(out);
  const auto nonce = whole.subspan(frame_header_size, frame_nonce_size);
  _entropy.fill(nonce);
  // A told total goes ahead of the payload; the copy is one frame's, once per message.
  Bytes told;
  if (total) {
    Writer prefix;
    prefix.u64(*total);
    told = prefix.take();
    told.insert(told.end(), payload.begin(), payload.end());
    payload = told;
  }
  _aead.seal_into(_key, nonce, payload, whole.subspan(frame_header_size + frame_nonce_size + frame_tag_size), whole.first(frame_header_size),
                  whole.subspan(frame_header_size + frame_nonce_size, frame_tag_size));
  return out;
}

FrameOpener::FrameOpener(const Established& session, std::shared_ptr<const RouteTable> routes, std::shared_ptr<sched::BufferPool> buffers)
    : _aead(session_suite(session, "FrameOpener").frames),
      _key(session.keys.rx),
      _lane(session.lane),
      _max_frame(session.max_frame),
      _routes(std::move(routes)),
      _buffers(std::move(buffers)) {
  if (!_routes) throw std::invalid_argument("FrameOpener: a route table is required");
}

FrameOpener::~FrameOpener() { identity::cleanse(_key); }

size_t FrameOpener::header(std::span<const uint8_t, frame_header_size> bytes) {
  Reader reader(bytes);
  if (reader.u16() != frame_magic) throw FrameRefused("bad frame magic");
  const auto frame = sched::decode_frame_type(reader.u8());
  if (!frame) throw FrameRefused("bad frame type");
  const auto flags = reader.u8();
  if (flags & ~(flag_first | flag_last)) throw FrameRefused("bad frame flags");
  const auto size = reader.u32();
  const MessageType type{reader.u64()};
  const auto counter = reader.u64();
  const auto request_id = reader.u64();
  if (size > _max_frame || counter != _counter + 1) throw FrameRefused("bad frame sequence");
  if (!_routes->allowed(type, _lane, *frame))
    throw FrameRefused("message " + _routes->name(type) + " is invalid as " + sched::frame_type_name(*frame) + " on the " + lane_name(_lane) + " lane");
  std::copy(bytes.begin(), bytes.end(), _header.begin());
  _pending = WireFragment{request_id, *frame, type, (flags & flag_first) != 0, (flags & flag_last) != 0, {}, {}};
  _pending_size = size;
  _have_header = true;
  return frame_nonce_size + frame_tag_size + size;
}

WireFragment FrameOpener::open(std::span<const uint8_t> body) {
  if (!_have_header) throw FrameRefused("frame body without a header");
  _have_header = false;
  if (body.size() != frame_nonce_size + frame_tag_size + _pending_size) throw FrameRefused("frame body has the wrong length");
  if (_buffers && _pending_size >= pooled_frame_least) {
    // Opened into a pooled buffer of the largest frame, one size that always fits the next, so
    // frames go round the pool; it goes back once the message it joins is done with.
    _pending.payload = _buffers->take(std::max(_pending_size, _max_frame));
    _pending.payload.resize(_pending_size);
  } else {
    _pending.payload = Bytes(_pending_size);
  }
  if (!_aead.open_into(_key, body.first(frame_nonce_size), body.subspan(frame_nonce_size, frame_tag_size), body.subspan(frame_nonce_size + frame_tag_size),
                       _pending.payload, _header))
    throw FrameRefused("frame failed authentication");
  ++_counter;
  if (_pending.first && !_pending.last) {
    if (_pending.payload.size() < told_total_size) throw FrameRefused("a first fragment without room for its total");
    _pending.total = Reader(std::span<const uint8_t>(_pending.payload).first(told_total_size)).u64();
    _pending.payload.erase(_pending.payload.begin(), _pending.payload.begin() + told_total_size);
  }
  return std::move(_pending);
}

}  // namespace dannan::net
