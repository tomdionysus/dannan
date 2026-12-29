//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

#include "dannan/contract/time_source.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/identity/certificate.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/identity/crypto.h"
#include "dannan/membership/node_record.h"
#include "dannan/net/codec.h"
#include "dannan/net/routes.h"
#include "dannan/sched/buffer_pool.h"
#include "dannan/sched/work.h"

// The authenticated channel, without I/O: the handshake and its sealed
// frames as functions over bytes. The transport moves the bytes; everything
// that decides whether they are right is here, where it can be tested alone.
// Every primitive is the credentials' Suite's (TODO/2026-12-06-crypto-ports.md,
// "The wire: handshake v3"); nothing here names an algorithm.
//
// The handshake (its labels are the third form's, unchanged at wire 5).
// The client's hello says the wire versions it speaks, its frame limit, the
// lane, its node id, a fresh nonce, the Suite's key exchange (its id and an
// ephemeral public key), why it connects (with the path token of a punched or
// relayed connection) and its node record; then one proof per credential it
// holds, each naming the cluster it proves membership of:
//
//   cluster key: the Suite's Mac under the key's auth secret over
//                "dannan/hello/3", the hello and the cluster id;
//   certificate: the node's certificate and its key's signature (the Suite's
//                identity algorithm) over the same.
//
// The server takes the certificate proof if both ends hold certificates of
// one cluster, else the cluster key's (neither: refused), and answers with an
// ack (the version, the smaller frame limit, the lane, its id, nonce, the key
// exchange's ciphertext and record, and the address the connection came from)
// proved the same way over hello and ack under "dannan/ack/3", the proof's
// kind first. A certificate is checked against the cluster's CA at the
// receiver's clock, must name the node the hello or ack names, and must not be
// revoked. Each side derives its send and receive keys by the Suite's Kdf over
// the exchange's shared secret, salted with the key's auth secret or the
// cluster id, under "dannan/keys/3" with the direction, the Suite's Hash of the
// transcript, both node ids and both nonces. The session id is the client's
// nonce.
//
// Frames. A 32-byte header (magic, frame type, flags, payload size, message
// type, counter, request id), a 12-byte nonce, a 16-byte tag, then the
// payload under the Suite's frames Aead (a 32-byte key) with the header as
// associated data. Each direction counts its frames from 1; a frame out of
// sequence is refused. The first fragment of a message of more than one begins
// its payload with the message's total size (u64), so the reader takes one
// buffer for the whole at once and copies each fragment in as it arrives.
namespace dannan::net {

/// The oldest wire version this build speaks. A node speaks a range, and the server picks the
/// highest version both ends share. 5 alone in 0.16.0: message types are 64 bits, and no table
/// translates between those and wire 3's 16; and wire 4, never released, was spoken by nodes that
/// decide for a set of even size by another rule. A change in what decides raises the version, as a
/// change of the bytes does: two nodes that count by different rules must refuse each other.
inline constexpr uint16_t min_wire_version = 5;
/// The newest wire version this build speaks.
inline constexpr uint16_t max_wire_version = 5;
/// What a told total takes of a first fragment's payload.
inline constexpr size_t told_total_size = 8;
inline constexpr size_t min_frame_size = 4 * 1024;
inline constexpr size_t max_frame_size = 4 * 1024 * 1024;
/// A hello or an ack: a post-quantum certificate (about 5.6 KB for ML-DSA-65), its signature (3309
/// bytes), the key exchange's key or ciphertext and the node record, with room for a larger
/// signature algorithm (SLH-DSA).
inline constexpr size_t max_handshake_blob = 64 * 1024;
inline constexpr size_t frame_header_size = 32;
inline constexpr size_t frame_overhead = frame_header_size + 12 + 16;

struct DANNAN_API Endpoint {
  std::string host;
  uint16_t port = 0;
  auto operator<=>(const Endpoint&) const = default;
};

struct DANNAN_API WireVersions {
  uint16_t min = min_wire_version;
  uint16_t max = max_wire_version;
};
// "5..5", for a log or a refusal.
DANNAN_API std::string to_string(const WireVersions&);

// Why a connection was opened: an ordinary dial to a listening port, or
// one end of a punched or relayed path. The last two carry the token the
// broker or relay handed both ends, so a stray connection fails the
// handshake rather than after it.
enum class Purpose : uint8_t { ordinary = 0, punched = 1, relayed = 2 };
DANNAN_API const char* purpose_name(Purpose) noexcept;
using PathToken = std::array<uint8_t, 16>;

// What an acceptor of a punched or relayed connection expects of its
// hello: the purpose, the token and who is at the other end.
struct DANNAN_API Expected {
  Purpose purpose = Purpose::punched;
  PathToken token{};
  identity::NodeId peer;
};

// A node certificate and what it is checked against.
struct DANNAN_API CertificateCredential {
  identity::Certificate ca;
  identity::Certificate own;
  /// The node key, PKCS#8 for the Suite's identity signer (key custody's), shared by copies.
  std::shared_ptr<const identity::Secret> key;
  // Whether a peer's certificate is revoked; null: none is.
  std::function<bool(const identity::Certificate&)> revoked;
  const contract::WallClock* wall = nullptr;  ///< Required: the root's clock; null is std::invalid_argument.
};

// How a node proves itself and checks its peers: a cluster key, a certificate,
// or both while a cluster moves from one to the other; and the Suite every
// handshake and frame is made with.
struct DANNAN_API Credentials {
  Credentials() = default;
  /// A cluster key alone. `crypto` outlives what is made with these.
  Credentials(const crypto::Suite& crypto, identity::ClusterKey cluster_key) : suite(&crypto), key(std::move(cluster_key)) {}
  /// A certificate alone. `crypto` outlives what is made with these.
  Credentials(const crypto::Suite& crypto, CertificateCredential certificate_credential) : suite(&crypto), certificate(std::move(certificate_credential)) {}

  /// Must outlive every handshake and session made with these; a handshake without one is
  /// std::logic_error.
  const crypto::Suite* suite = nullptr;
  std::optional<identity::ClusterKey> key;
  std::optional<CertificateCredential> certificate;
  // Whether an authenticated peer, by the record it sent, may join: empty, or why not (a
  // slot table that differs, say). Both sides ask it; null: every peer may.
  std::function<std::string(const membership::NodeRecord& peer)> admit;
  // The versions to speak (0.13.0, the audit). None: every version this build speaks. A node that
  // holds a cluster key too speaks certificates only by leaving `key` empty.
  std::optional<WireVersions> speak;
  // What a peer's record in a handshake is held to: the same on every node of a cluster
  // (NodeConfig::roster_limits.records).
  membership::RecordLimits record_limits;

  // The versions to speak: `speak`, or every version this build speaks. Throws std::logic_error
  // with neither a key nor a certificate.
  WireVersions versions() const;
};

// A handshake that did not authenticate or did not agree; the session ends.
class DANNAN_API HandshakeRefused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The two ends share no wire version (0.16.0). Thrown by the acceptor of a hello whose sender proved
// itself, and by a dialler given a refusal that did: a range nobody proved is a plain HandshakeRefused.
class DANNAN_API WireVersionMismatch : public HandshakeRefused {
 public:
  WireVersionMismatch(WireVersions ours_, WireVersions theirs_, std::optional<identity::NodeId> peer_ = std::nullopt, Bytes refusal_ = {});

  WireVersions ours;
  WireVersions theirs;
  // At the acceptor only: who dialled, and the refusal to write before closing, its u32 length first.
  std::optional<identity::NodeId> peer;
  Bytes refusal;
};

// The peer closed the connection before it answered the hello, and so said nothing of why: a proof it
// did not accept, a node going down, or one from before 0.16.0, which does not say its wire version.
class DANNAN_API HandshakeClosed : public HandshakeRefused {
 public:
  using HandshakeRefused::HandshakeRefused;
};

// A frame that is malformed, out of sequence, off its lane or class, or
// fails authentication; the session ends.
class DANNAN_API FrameRefused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct DANNAN_API SessionKeys {
  std::array<uint8_t, 32> tx{};
  std::array<uint8_t, 32> rx{};
  std::array<uint8_t, 32> session_id{};
};

// A completed handshake, from one end.
struct DANNAN_API Established {
  membership::NodeRecord peer;
  Lane lane = Lane::control;
  size_t max_frame = 0;
  uint16_t version = 0;
  Purpose purpose = Purpose::ordinary;
  // The client's side only: its own address as the server's socket saw it,
  // the received/rport idea; how a node learns its candidate addresses.
  Endpoint observed;
  // The peer's certificate, checked, when it proved itself by one.
  std::optional<identity::Certificate> peer_certificate;
  SessionKeys keys;
  /// The Suite the handshake was made with; the frames are sealed and opened under it.
  const crypto::Suite* suite = nullptr;
  /// When this end took or began to open the connection, on its own time: the peer's record may have
  /// been made as early as that. The server and the client set it; none for a handshake made by hand.
  std::optional<contract::TimePoint> began;
};

// Throws std::invalid_argument unless 4 KiB <= size <= 4 MiB.
DANNAN_API void validate_frame_limit(size_t size);

// The client's half. Construct, send hello_blob(), read the server's blob
// (its u32 length checked against max_handshake_blob by the transport), and
// pass its body to finish(). Single owner.
class DANNAN_API ClientHandshake {
 public:
  // Throws std::invalid_argument for a frame limit outside 4K..4M, a version
  // range this build does not speak, or a token without a purpose that takes
  // one; std::logic_error for credentials without a Suite or a proof.
  // `versions` defaults to the credentials'.
  ClientHandshake(Credentials credentials, membership::NodeRecord local, size_t max_frame, Lane lane, Purpose purpose = Purpose::ordinary, PathToken token = {},
                  std::optional<WireVersions> versions = std::nullopt);
  ~ClientHandshake();
  ClientHandshake(const ClientHandshake&) = delete;
  ClientHandshake& operator=(const ClientHandshake&) = delete;

  // The hello as it goes on the wire, its u32 length first.
  const Bytes& hello_blob() const noexcept { return _blob; }
  // Throws HandshakeRefused for an ack that does not authenticate or agree,
  // WireVersionMismatch for a proven refusal naming the server's versions.
  Established finish(std::span<const uint8_t> response);

 private:
  Credentials _credentials;
  membership::NodeRecord _local;
  size_t _max_frame;
  Lane _lane;
  Purpose _purpose;
  WireVersions _versions;
  std::array<uint8_t, 32> _nonce{};
  crypto::KemKeyPair _ephemeral;
  Bytes _hello;
  Bytes _blob;
};

struct DANNAN_API ServerReply {
  // The ack as it goes on the wire, its u32 length first.
  Bytes response_blob;
  Established session;
};

// The server's half, from the body of the client's blob. `remote` is where
// the connection came from: its host stands in when the client advertises
// none, and both go back as the observed address. A listening server
// expects ordinary hellos (`expected` null); the acceptor of a punched or
// relayed connection names what it expects, and anything else is refused.
// `versions` defaults to the credentials'. Throws HandshakeRefused for a
// hello that does not authenticate or agree, WireVersionMismatch for one
// that authenticates and shares no version, std::invalid_argument for a
// frame limit outside 4K..4M, std::logic_error for credentials without a
// Suite.
DANNAN_API ServerReply server_handshake(const Credentials& credentials, const membership::NodeRecord& local, size_t max_frame, std::span<const uint8_t> hello,
                                        const Endpoint& remote, const Expected* expected = nullptr, std::optional<WireVersions> versions = std::nullopt);

struct DANNAN_API WireFragment {
  uint64_t request_id = 0;
  sched::FrameType frame = sched::FrameType::control;
  MessageType type{};
  bool first = false;
  bool last = false;
  Bytes payload;
  // The message's whole size, which the first fragment of a message of more than one tells.
  std::optional<uint64_t> total{};
  // Inbound: when its header was read here, on the session's time source (0.16.0). Never on the wire.
  std::optional<contract::TimePoint> arrived{};
};

// Seals one direction's frames. Single owner: the session's writer.
class DANNAN_API FrameSealer {
 public:
  // The table is the node's, shared by every session. Throws std::invalid_argument for a session
  // without a Suite or a table.
  FrameSealer(const Established& session, std::shared_ptr<const RouteTable> routes);
  ~FrameSealer();
  // The frame as it goes on the wire, telling `total` ahead of the payload. Throws
  // std::invalid_argument for a payload over the negotiated limit (a told total counted in it), a
  // type the table forbids on this lane in this class, or a total that is missing from, or told by, a
  // fragment that is not the first of a message of more than one.
  Bytes seal(uint64_t request_id, sched::FrameType frame, MessageType type, bool first, bool last, std::span<const uint8_t> payload,
             std::optional<uint64_t> total = std::nullopt);
  uint64_t counter() const noexcept { return _counter; }

 private:
  const crypto::Aead& _aead;
  crypto::Entropy& _entropy;
  std::array<uint8_t, 32> _key;
  Lane _lane;
  size_t _max_frame;
  std::shared_ptr<const RouteTable> _routes;
  uint64_t _counter = 0;
};

// The smallest frame opened into a pooled buffer; a smaller one (a ping) is a plain allocation.
inline constexpr size_t pooled_frame_least = 16 * 1024;

// Opens the other direction's frames, header first, so a bad frame is
// refused before its body is read. Single owner: the session's reader.
class DANNAN_API FrameOpener {
 public:
  // `buffers`, if given, is where an opened frame's bytes come from. Throws std::invalid_argument
  // for a session without a Suite or a table.
  FrameOpener(const Established& session, std::shared_ptr<const RouteTable> routes, std::shared_ptr<sched::BufferPool> buffers = {});
  ~FrameOpener();
  // Checks a header and returns the bytes that follow it (nonce, tag and
  // payload). Throws FrameRefused.
  size_t header(std::span<const uint8_t, frame_header_size> header);
  // Opens the body of the frame whose header was just accepted, lifting a told total off a first
  // fragment's payload. Throws FrameRefused if it does not authenticate, or if such a
  // fragment has no room for its total.
  WireFragment open(std::span<const uint8_t> body);
  uint64_t counter() const noexcept { return _counter; }

 private:
  const crypto::Aead& _aead;
  std::array<uint8_t, 32> _key;
  Lane _lane;
  size_t _max_frame;
  std::shared_ptr<const RouteTable> _routes;
  std::shared_ptr<sched::BufferPool> _buffers;
  uint64_t _counter = 0;
  std::array<uint8_t, frame_header_size> _header{};
  WireFragment _pending;
  size_t _pending_size = 0;
  bool _have_header = false;
};

}  // namespace dannan::net
