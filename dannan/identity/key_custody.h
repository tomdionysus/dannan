//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/config/environment.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/identity/argon2.h"
#include "dannan/identity/secure_memory.h"
#include "dannan/storage/file_system.h"

// Node key custody: what a node holds that must never be on disk in clear. The node's private key
// (the Suite's identity algorithm, ML-DSA-65 in the stack's root; the key the node's certificate
// names) and a seal root that hosted systems derive node-local keys from (Dagda seals its
// node-local domain keys under one), both sealed in `<state>/identity/custody` under a root that is
// itself never on disk in clear.
//
// The root comes from one of two places. A systemd credential: made at create, handed to the
// operator to seal (`systemd-creds encrypt`, bound to the TPM where there is one), and unsealed by
// the unit at each start into `$CREDENTIALS_DIRECTORY`. Or a passphrase typed at each start,
// stretched by the Suite's password hash (Argon2id) under the salt and costs the file records.
//
// Version 2, the file: "DNNKEY02", the source (the credential's name, or the costs and salt), a
// random file id, a nonce, then the body sealed by the Suite's Aead under the Suite's Kdf (root,
// file id, "dannan/custody/2") with everything before the nonce as associated data. The body: the
// node key's algorithm id, its PKCS#8, and the seal root. A wrong root and an altered file are
// refused alike. Every primitive is the Suite's; randomness is its Entropy.
//
// Version 1 ("DNNKEY01": an ES256 or Ed25519 key, HKDF-SHA256 and AES-256-GCM) is not opened; it is
// upgraded once, offline (`dannan-custody upgrade`): the seal root is kept, a new node key is made,
// and the sealed counters beside it are re-sealed under the new derivation.
namespace dannan::identity {

class SealedCounters;

struct DANNAN_API KeySource {
  enum class Kind : uint8_t { credential = 1, passphrase = 2 };

  /// A systemd credential `name`, read from `directory` when the custody is opened.
  static KeySource systemd_credential(std::string name, std::filesystem::path directory);
  /// The same from the directory the unit was given, $CREDENTIALS_DIRECTORY in `environment`;
  /// unset, opening the custody says so.
  static KeySource systemd_credential(std::string name, const config::Environment& environment);
  // A passphrase, asked once per create or open; `costs` apply at create,
  // and open uses what the file records.
  static KeySource typed_passphrase(std::function<Secret()> ask, Argon2Costs costs = {});
  /// The passphrase `variable` holds in `environment`, read at each create or open and held no
  /// longer; `environment` must outlive the source. Unset or empty is refused then.
  static KeySource passphrase_variable(const config::Environment& environment, std::string variable, Argon2Costs costs = {});

  Kind kind = Kind::credential;
  std::string credential;
  std::filesystem::path credentials_directory;
  std::function<Secret()> ask;
  Argon2Costs costs;
  // The ceiling the file's costs are held to when opened (0.13.0, the audit): create refuses
  // costs past it, since nothing could open what it made.
  Argon2Limits limits;
};

/// What a version 1 custody was sealed and derived with, for upgrade(): HKDF-SHA256 and
/// AES-256-GCM, from the root.
struct DANNAN_API CustodyV1 {
  const crypto::Kdf& kdf;    ///< HKDF-SHA256; outlives the call it is given to.
  const crypto::Aead& seal;  ///< AES-256-GCM; outlives the call it is given to.
};

// A node's custody, open. Immutable; thread-safe. It signs and derives through the Suite it was
// opened with, which must outlive it. Every file it reads or writes, the credential included, goes
// through the FileSystem each call is given.
class DANNAN_API KeyCustody {
 public:
  /// Whether `state` holds custody, of either version. Throws std::runtime_error when that cannot be
  /// told. Waits on the state device.
  static bool exists(storage::FileSystem& files, const std::filesystem::path& state);
  /// Makes custody: a fresh node key (the Suite's identity algorithm) and seal root, sealed under
  /// the root the source names. For a credential the root is new and returned, for the operator to
  /// seal and never to store in clear; for a passphrase nothing is returned. Throws
  /// std::runtime_error if custody exists: it is never replaced. Waits on the state device (and
  /// the password hash).
  static std::optional<Secret> create(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite);
  /// Makes custody as create() does, under the root the source already
  /// holds rather than a new one (0.13.0, Lugh's P8.1): for a credential, the
  /// loaded credential's bytes (32 raw, or 64 hex digits), so an install
  /// keeps the one credential it has and has nothing new to seal; for a
  /// passphrase, the same as create(). The root is read before anything is
  /// written, so a credential not loaded or not a key leaves no custody.
  /// Throws std::runtime_error if custody exists, or for a credential it
  /// cannot read. Waits on the state device (and the password hash).
  static void adopt(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite);
  /// Throws std::runtime_error, saying what is wrong in the operator's terms:
  /// no custody, a version 1 custody to upgrade, the credential missing, a root that does not open
  /// it (wrong, or the file altered), or a node key of an algorithm the Suite does not sign with.
  /// Waits on the state device (and the password hash).
  static KeyCustody open(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite);

  /// Makes custody and opens it, the new credential root (if any) kept in
  /// memory rather than read back from where systemd will put it: for a
  /// tool that makes a key and uses it at once (dannan-ca init). The root is
  /// returned as create() returns it.
  static std::pair<KeyCustody, std::optional<Secret>> create_and_open(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source,
                                                                      const crypto::Suite& suite);

  /// Rewrites a version 1 custody as version 2 under the same root: the seal root kept, a new node
  /// key made, and the sealed counters beside it (identity/sealed_counters.h) re-sealed under the
  /// key the new custody derives for them. Safe to run again after a crash: counters already
  /// re-sealed are left alone. Throws std::runtime_error for no custody, one already version 2, or
  /// one the root does not open. The node is stopped while it runs. Waits on the state device.
  static KeyCustody upgrade(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                            const CustodyV1& v1);
  /// The sealed counters beside a custody of either version, to be read: nothing is converted or
  /// written, so it may be asked while the node runs (each file is replaced whole). Counters an
  /// upgrade re-sealed before it was cut short open too. No counters file is counters never
  /// advanced. `files` and the Suite must outlive them. Throws std::runtime_error as open() does,
  /// a version 1 custody excepted. Waits on the state device (and the password hash).
  static SealedCounters counters(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                                 const CustodyV1& v1);

  /// The node key, PKCS#8 in secure memory, for the Suite's Signer and Certificates.
  const Secret& node_key() const noexcept { return _node_key; }
  /// The node key's algorithm, the Suite's identity signer's.
  crypto::AlgorithmId algorithm() const noexcept { return _signer.id(); }
  /// SubjectPublicKeyInfo.
  const Bytes& public_key() const noexcept { return _public_key; }
  /// `message` signed with the node key.
  Bytes sign(std::span<const uint8_t> message) const { return _signer.sign(_node_key, message); }

  /// A key for a hosted system's node-local use, derived from the seal root
  /// under `label` (its own: "dagda/node-local/1") through the Suite's Kdf. Throws
  /// std::invalid_argument for an empty label.
  Secret derive(std::string_view label, size_t size = 32) const { return derive(_kdf, label, size); }
  /// The same through another Kdf. Two uses:
  /// - a host re-sealing what it sealed under a version 1 custody's derivation (HKDF-SHA256), as
  ///   the maintainer ruled on 2026-12-07;
  /// - a host keeping a key it has already published under that derivation.
  Secret derive(const crypto::Kdf& kdf, std::string_view label, size_t size = 32) const;

 private:
  KeyCustody(const crypto::Suite& suite, Secret node_key, Secret seal_root);
  static KeyCustody open_with(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                              const Secret* root);
  static std::optional<Secret> make(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                                    bool adopted);

  const crypto::Signer& _signer;
  const crypto::Kdf& _kdf;
  Secret _node_key;
  Bytes _public_key;
  Secret _seal_root;
};

}  // namespace dannan::identity
