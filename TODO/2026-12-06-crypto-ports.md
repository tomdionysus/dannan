# Crypto ports and inversion of control (0.15.0)

This file is the design. Its source is the maintainer's P0 directive of 2026-12-06: "Move all
cryptography off the system onto post quantum algorithms. All cryptography shall be abstracted
IoC style, so that RSA/ECC and the directed post quantum algorithms shall be implemented without
the rest of the system knowing. Existing RSA and ECC code shall be kept." It also follows the
IoC rule in ~/.claude/CLAUDE.md ("inversion of control, by plain code").

The maintainer's decisions (2026-12-06, asked directly and relayed by the coordinating session):
- Node identity keys are pure ML-DSA-65.
- Key exchange is the hybrid X25519 + ML-KEM-768.
- The cluster CA is ML-DSA-65.
- No v2 acceptance. Every cluster restarts onto handshake v3 together. There is no
  compatibility option and no v2 code path in a v3 node.
- Crypto and IoC land first in 0.15.0, before atomic commit, check_openapi and the SSH crypto.
- Session::create becomes a constructor.
- Hosted classes take the one service they use, not the Context.
- External adapters come in as one ports struct from the program's root, with no defaults.

## The ports (namespace dannan::crypto)

Every port is an abstract class taken by reference. Each is thread-safe and stateless apart from
its keys. Each names its algorithm by an `AlgorithmId` (uint16), and nothing outside an adapter
and the root names an algorithm.

```cpp
using AlgorithmId = uint16_t;

class Entropy { public: virtual void fill(std::span<uint8_t> out) = 0; };

class Hash {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t size() const noexcept = 0;
  virtual Bytes digest(std::span<const uint8_t>) const = 0;
  virtual std::unique_ptr<HashState> begin() const = 0;  // update(), finish()
};

class Mac {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const = 0;
  virtual bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept = 0;
};

class Kdf {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual Secret derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const = 0;
};

class Aead {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual size_t key_size() const noexcept = 0;    // 32
  virtual size_t nonce_size() const noexcept = 0;  // 12
  virtual size_t tag_size() const noexcept = 0;    // 16
  virtual Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext, std::span<const uint8_t> aad) const = 0;
  // Nothing when the tag does not verify; never an exception for outside bytes.
  virtual std::optional<Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed, std::span<const uint8_t> aad) const = 0;
};

struct KemKeyPair { Bytes public_key; Secret private_key; };
struct Encapsulated { Bytes ciphertext; Secret shared; };
class Kem {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual KemKeyPair generate() const = 0;
  virtual Encapsulated encapsulate(std::span<const uint8_t> public_key) const = 0;  // throws on a malformed key
  virtual std::optional<Secret> decapsulate(const Secret& private_key, std::span<const uint8_t> ciphertext) const = 0;
};

// A private key is opaque PKCS#8 in secure memory; only its Signer reads it.
class Signer {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  virtual Secret generate() const = 0;
  virtual Bytes public_key(const Secret& private_key) const = 0;  // SubjectPublicKeyInfo DER
  virtual Bytes sign(const Secret& private_key, std::span<const uint8_t> message) const = 0;
};
class Verifier {
 public:
  virtual AlgorithmId id() const noexcept = 0;
  // Malformed input is false, never an exception.
  virtual bool verify(std::span<const uint8_t> spki, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept = 0;
};

// X.509 for the cluster CA and node certificates: issue, check and revoke, signed by a Signer.
class Certificates { ... };  // the existing certificate.h API, on the ports
// How the OpenSSL adapter signs through the port (proven on build-2, OpenSSL 3.5.9, 2026-12-06):
// OpenSSL builds the TBSCertificate, with its signature AlgorithmIdentifier set in place to
// signer.id()'s OID (X509_get0_tbs_sigalg names a non-const object; ML-DSA's has no parameters);
// i2d_re_X509_tbs gives the bytes, signer.sign signs them, the adapter writes the Certificate
// SEQUENCE (tbs, the same AlgorithmIdentifier, a BIT STRING with no unused bits) and d2i_X509
// reads it back. X509_verify accepts it and refuses a flipped bit. X509_sign is never called, so
// the key never leaves the Signer's form.

// Chosen by the root, held by reference everywhere else.
struct Suite {
  Entropy& entropy;
  Kem& exchange;               // X25519MLKEM768
  Signer& identity;            // ML-DSA-65
  const Verifier& verifier;    // ML-DSA-65
  Aead& frames;                // AES-256-GCM
  Kdf& kdf;                    // HKDF-SHA384
  Mac& mac;                    // HMAC-SHA384
  Hash& hash;                  // SHA-384
  Certificates& certificates;
  TlsAlgorithms tls;           // groups "X25519MLKEM768:X25519"; signature algorithms
};
```

## Adapters (dannan/crypto/openssl/, all on OpenSSL 3.5 EVP)

Never hand-rolled. OpenSSL 3.5.0 becomes the minimum; Debian trixie ships 3.5.

| Port | Adapters (ids) |
|---|---|
| Kem | X25519 (0x001D), ML-KEM-768 (0x0201), X25519MLKEM768 (0x11EC); the TLS group codepoints, and the hybrid concatenates as TLS does |
| Signer, Verifier | ML-DSA-44/65/87 (0x0904/0x0905/0x0906), Ed25519 (0x0807), ES256 (0x0403); SLH-DSA-SHA2-128s/256s (0xFE01/0xFE02, Dannan's own: no TLS codepoint) |
| Verifier only | RS256 (0x0401), for WebAuthn (Lugh). The no-RSA rule holds: it is never selected for anything we run or serve |
| Aead | AES-256-GCM (0xFE10), ChaCha20-Poly1305 (0xFE11) |
| Hash, Mac, Kdf | SHA-256, SHA-384, SHA-512, SHA3-256, SHA3-512; HMAC and HKDF over each (0xFE20 onwards) |
| Entropy | the OpenSSL DRBG (RAND_bytes) |

The fakes for tests sit under dannan/test/fixtures: a seeded Entropy, and a counting wrapper
over each adapter.

## The wire: handshake v3 (Dannan's wire, the only version a v3 node speaks)

- **Hello.** Versions [3], frame limit, lane, node id, a 32-byte nonce, the KEM id and its
  public key (X25519MLKEM768: 1216 bytes), the reason and path token, the node record, then the
  proof.
- **Ack.** The version, frame limit, lane, node id, nonce, the KEM ciphertext (1120 bytes),
  the record and the observed address, then the proof over hello and ack.
- **Proof.** One of two kinds, both post-quantum. Keeping both loses no function from v1 and
  v2.
  - Certificate: the node's ML-DSA-65 X.509 certificate and its signature under
    "dannan/hello/3" (hello) or "dannan/ack/3" (ack).
  - Cluster key: HMAC-SHA384 under the cluster key, labelled the same way.
- **Keys.** HKDF-SHA384. The input is the KEM's shared secret. The salt is the cluster id (or
  the cluster key's proof secret). The info is "dannan/keys/3", then SHA-384 of the transcript,
  both node ids and both nonces.
- **Frames.** AES-256-GCM, exactly as today.
- An ML-DSA-65 certificate is about 5.6 KB and a signature is 3309 bytes, so the hello and ack
  limits rise to fit.

## At rest

- **Key custody format v2.** HKDF-SHA384 and an ML-DSA-65 node key. A v1 custody still opens,
  so its secrets can be read and re-sealed as v2. Its ES256 node key is replaced by a new
  ML-DSA-65 key, and the node needs a new certificate (the restart procedure).
- **Sealed counters.** AES-256-GCM is unchanged; their key comes through the Kdf port.
- **Fingerprints.** SHA-384.
- **NodeId.** Random, not derived from the key, so a node keeps its id across the move. It
  stays 16 bytes (fixed<16> on the wire), and `identity::to_string` is unchanged. Consumers
  that store node ids (Manannan's register keys and FROST holder lists, Ilmarinen's Dot.author)
  need no map: the restart-together re-keys each node in place, keeping its custody and id
  (answered 2026-12-06).
- **The cluster key, v2** (agreed with Macha, 2026-12-06). The file format is unchanged:
  trailing CR and LF are stripped. master = the Suite's Hash over the file (SHA-384, 48 bytes),
  and each subkey = the Suite's Kdf(master, no salt, label, size) (HKDF-SHA384). Dannan's labels
  become "dannan/auth/2" (32 bytes) and "dannan/cluster-id/2" (the first 16 bytes). `ClusterKey`
  holds the master as a Secret and a `const crypto::Kdf&`, and offers `derive(label, size)`, so
  a hosted system (Macha) passes only its own labels and never names an algorithm.
  `load_cluster_key` takes the FileSystem, Hash and Kdf ports. v1 is the same code built in the
  root with the SHA-256 adapters and the /1 labels, so a host can open its v1 data and re-seal it
  at its restart.
- **Digest48.** A fixed 48-byte digest value (Dagda's ids, Dannan's fingerprints), named for its
  size, never for the algorithm the root chose.

## TLS (listen/)

- **Post-quantum is never weakened for brevity or compatibility** (the maintainer, 2026-12-06:
  "You shall not weaken PCE for brevity or compatibility", "You shall accept non PCE for
  external systems only"). Nothing we run or serve offers a classical-only group or signature as
  a fallback.
- TlsPolicy takes the groups and signature algorithms from the Suite, with no default. Between
  our own nodes, and on every listener whose clients are ours, the only group is X25519MLKEM768,
  and certificates are ML-DSA-65, over TLS 1.3 only. A peer that cannot do these is refused.
- A classical group or signature is accepted only on a connection to an external system that
  forces it, for that connection only, and each case is listed here by name. The Suite holds no
  classical fallback, so such a case must be configured in the root.

### Every relaxation is logged WARN, and can be refused by config

The maintainer, 2026-12-06: "Each time external security is relaxed for compatibility, it shall
be logged WARN, and there shall be config to reject it."

- **A relaxation is named.** Each listed external case is a `crypto::Relaxation` in its root: a
  name ("aws.route53"), what it allows (an RSA chain, a classical group, a classical signature
  verified) and `refuse`. By default it is accepted, so an external system keeps working. Set
  `refuse`, and that case fails like any other refusal (no nanny code: the restriction is the
  caller's option).
- **Each use logs WARN.** Every time a relaxation is actually used, one WARN line names the case,
  the peer and what was accepted. That covers each TLS connection that negotiated a classical
  group, or verified an RSA or ECDSA chain, and each classical signature verified. A connection
  that came out hybrid and post-quantum logs nothing.
- **Where it is checked.** TLS: after the handshake, the negotiated group and the peer's
  certificate key are read (SSL_get_negotiated_group, the leaf's key type), then logged or
  refused per the connection's Relaxation, for clients and listeners alike. Signatures: a
  `crypto::RelaxedVerifier` wraps a classical Verifier in the root with its Relaxation and a
  logger, so the code that verifies still holds only a Verifier.
- **Config.** Each Relaxation's `refuse` is a setting, so an operator can reject any case
  without a rebuild. A program's own, through `supervise::add_relaxation_setting`, is
  `tls.relaxations.<name>.refuse`; the node's own are under `cluster.` like every node setting
  (`cluster.tls.relaxations.reach.external_ip.refuse`); a consumer may name its own.

Wherever the far end can do X25519MLKEM768, the key exchange stays hybrid-only, and only what
the far end forces (its certificate's signature) is classical.

| Project | External system | Classical part, and why it is forced | Key exchange |
|---|---|---|---|
| Dannan | icanhazip.com (`reach::checkip_external_ip`, `cluster.external_ip`), outgoing HTTPS | ECDSA WebPKI chain; RSA stays refused; relaxation `reach.external_ip`, WARN per lookup; refuse = no lookup (found in step 3) | hybrid only (icanhazip is Cloudflare's, which offers X25519MLKEM768); a configured host without it fails the lookup |
| Manannan | checkip.amazonaws.com (amazon_check_ip), outgoing HTTPS | RSA certificate chain: AWS serves only RSA (`allow_rsa` on that ClientTls alone) | hybrid first; classical accepted for this connection |
| Manannan | Route 53 API (aws_route53), outgoing HTTPS | RSA certificate chain, as above; SigV4 is HMAC-SHA256 (symmetric, AWS's scheme) | hybrid first; classical accepted for this connection |
| Manannan | Cloudflare trace (1.1.1.1, 2606:4700:4700::1111), outgoing HTTPS | ECDSA WebPKI chain; RSA stays refused | hybrid only (Cloudflare offers X25519MLKEM768) |
| Manannan | Upstream DNSSEC validation | verify-only algorithms 8, 10, 13, 14, 15, 16, defined by the zones; no PQ DNSSEC algorithm exists | n/a |
| Manannan | DNSSEC signing of its zones | Ed25519 (15), ZSK and FROST KSK, the only kind validating resolvers accept; behind Manannan's signing port, to be replaced when a PQ algorithm is standardised | n/a |
| Manannan | Admin API and dashboard, browser-facing | ECDSA P-256 certificate: browsers take no ML-DSA certificates | hybrid only (current browsers offer X25519MLKEM768) |
| Manannan | NSEC3, served and validated (RFC 5155) | SHA-1, the only NSEC3 hash defined (`algorithm::sha1` on the Hash port; the maintainer, 2026-12-06: hash and HMAC both, no HKDF); relaxation `dnssec.nsec3`, WARN per zone signed and per proof validated; refuse = NSEC only | n/a |
| Manannan | TSIG (RFC 2136, NOTIFY, transfers) | HMAC-SHA256 as the RFC defines it (symmetric) | n/a |
| Manannan | External IdP tokens (OIDC, JWT), when they come | verify-only RS256, RS512, ES256, ES384, EdDSA, as the IdP dictates | n/a |

| Macha | metadata_provider_tls: outgoing HTTPS to TMDB, MusicBrainz, Cover Art Archive, Open Library (archive.org), Discogs (off by default) | their WebPKI chains | hybrid first; X25519 accepted, and WARNed, only when the provider negotiates it |
| Macha | torrent_fetch_tls: .torrent fetches from user URLs, HTTPS trackers and web seeds | as above | as above |
| Macha | bittorrent_hashes | SHA-1 (v1) and SHA-256 (v2) piece hashes and info-hashes, set by the protocol; refuse = v2-only torrents | n/a |
| Macha | webpki_certificate: HAProxy :443 | Let's Encrypt ECDSA P-256 certificate for browsers | hybrid only, X25519MLKEM768 in HAProxy's curves; HAProxy is not Macha's process, so its WARN and refuse are HAProxy configuration |
| Macha | macha_client_tls: X25519 on HAProxy :443 (the maintainer's ruling, relayed by the coordinating session) | X25519 key exchange for a client that cannot do the hybrid | logged WARN with a refuse value, in HAProxy's configuration, until every client is shown to negotiate the hybrid |

Node to node, nothing is classical: the transport and the store use the Suite. No cases from
Dagda (its X25519 domain-key wrap becomes X25519MLKEM768 only, at wrap/2) or from Pi5 WiFi SDR
(it makes no secure connection), or from a private project (all its crypto goes through the Suite).

## The API, for consumers

- **New.** `dannan/crypto/*.h` (the ports, Suite and AlgorithmId) and `dannan/ports.h`, the
  one ports struct a program's root builds: io contexts or a runner, clock, wall clock,
  environment, file system, network, log sink and Suite. Node and every component take it by
  reference, with no defaults.
- **The RSA and ECC code is kept** (the maintainer, 2026-12-06: "We keep the RSA/ECC code"),
  and nothing is removed. It becomes adapters behind the ports, beside the post-quantum ones.
  `identity::sha256`, `hmac_sha256`, `hkdf_*`, `aes_gcm_*`, `x25519_*`, `random_bytes`,
  `SigningKey`, `SigningAlgorithm` and `verify` stay as they are, and consumers move to the ports
  in their own time. A consumer's own formats (Dagda's content hashes, for example) are its
  own choice, made in its root.
- **Hosted systems.** A hosted class takes the service it uses (Budget&, Channels&, Identity&,
  and so on) from its own root, not the Context.
- **Session** gets a public constructor; `create` goes.

## The restart-together procedure (for docs/upgrading.md)

1. Stop every node of the cluster. A v3 node and a v2 node cannot talk.
2. Install 0.15.0 everywhere.
3. On the CA host: `dannan-ca init` makes a new ML-DSA-65 CA. The cluster id changes with it:
   it is the Suite's hash of the CA's key (decided 2026-12-07), derived, never configured, so
   anything a hosted system keyed by the old id moves to the one `dannan-ca init` prints.
4. On each node: `dannan-custody upgrade` turns the custody into v2 and makes the ML-DSA-65
   node key. Then `dannan-ca issue` signs its certificate under the new CA.
5. Start every node.

Nothing on the wire carries over from v2.

## Additions from the consumers (2026-12-06)

Dagda's and Manannan's replies to the design. Each fills a real gap: an operation they do
today that the ports could not express.

- **Aead in place (Dagda).** The Aead port adds `seal_into(key, nonce, in, out, aad, tag)` and
  `bool open_into(key, nonce, tag, in, out, aad) noexcept`. `out` is the size of `in` and
  either aliases it or is apart from it. A failed open zeroes `out`. This keeps 0.11.0's
  pooled, in-place extent sealing. The plaintext stays in the caller's memory, not a Secret.
- **Deterministic keys (Dagda, Manannan).** `Kem::derive(const Secret& seed)` makes a
  KemKeyPair: 64 bytes (d||z) for ML-KEM, 32 for X25519, and both concatenated for the hybrid.
  `Signer::derive(const Secret& seed)` makes the private key from its seed: 32 bytes for
  ML-DSA (xi) and for Ed25519. Both use OpenSSL's own seed import. These keep Dagda's wrap key
  and Manannan's DNSSEC zone keys derived from custody, not stored.
- **Signature forms (Manannan).** Each adapter signs and verifies in its algorithm's native
  form. ES256 and ES384 are raw r||s, as JOSE and DNSSEC write them, hashed with SHA-256 and
  SHA-384. ML-DSA, SLH-DSA, Ed25519 and Ed448 are their standard bytes. Public keys are SPKI.
- **More verify-only adapters, forced by external DNS zones (Manannan).** RS512 (DNSSEC
  algorithm 10, RSA PKCS#1 v1.5 with SHA-512), ES384 (14) and Ed448 (16). Like RS256, they are
  never selected for anything we run or serve. ES384 and Ed448 also get Signers, being ECC.
- **PasswordHash port (Manannan).** Argon2id on OpenSSL's ARGON2ID KDF, moving
  identity/argon2 behind it, so no project keeps libsodium for passwords.
- **BLAKE2b-512 Hash adapter (Manannan).** It is in OpenSSL, so a store keyed by BLAKE2b
  keeps its on-disk format with no libsodium. The choice is the consumer's, made in its root.
- **Self-signed certificates (Manannan).** Certificates issues a self-signed server
  certificate for any Signer, subject and SAN list, beside the CA's node certificates.
- **Not Dannan's.** FROST threshold signing stays Manannan's own adapter behind its own port.
  Plugins' TLS groups reach them through Manannan's plugin ABI.

## The order of work (feature/crypto-ports, then feature/ioc)

1. The ports, the OpenSSL adapters and the fakes, each test first (known-answer vectors from
   FIPS 203 and 204 and the RFCs).
2. identity/ and net/channel moved onto the Suite: the cluster key v2, ML-DSA certificates,
   custody v2 (before the handshake, whose certificate proof signs with custody's ML-DSA-65 key),
   then handshake v3, and the tools.
3. listen/ TLS policy from the Suite.
4. The IoC fixes from the audit (build/ioc-audit/report.md), and the IoC check test.
5. The docs, the restart procedure, CHANGELOG, and the gate.
