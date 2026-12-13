//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <filesystem>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/crypto/certificates.h"
#include "dannan/export.h"
#include "dannan/identity/certificate.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

// The revocations a node holds (TODO/2026-11-04-identity.md, section 3):
// grow-only, each signed by the cluster's CA and checked before it is kept
// (through the Certificates and Verifier ports, which must outlive the store),
// persisted under the state path (DNNREV02) so a restart forgets none.
// Thread-safe; add() waits on the file. Lock order: _persist_mutex before
// _mutex; revoked() and all() take only _mutex, so a check never waits on
// the file.
class DANNAN_API RevocationStore {
 public:
  /// Persisted at `at` (its file system outlives the store); empty, nothing persisted. A file that
  /// cannot be read, or holds a revocation the CA did not sign, is refused (std::runtime_error): a
  /// revocation silently lost is a node silently let back in. An absent file is none held, or with
  /// Absent::refused is refused as one that cannot be read: a tool that names its revocations file
  /// is never quietly given none (the 0.16.0 design, section 3, condition (d)).
  enum class Absent { empty, refused };
  RevocationStore(const crypto::Certificates& certificates, const crypto::Verifier& verifier, Certificate ca, storage::Location at = {},
                  Absent absent = Absent::empty);

  // Keeps those the CA signed and this store did not hold; the ones kept,
  // for the caller to act on (close the revoked node's sessions) and pass
  // on. Persists before returning when any was kept.
  std::vector<Revocation> add(const std::vector<Revocation>& revocations);
  // Whether a revocation held covers `certificate`, a listener's leaf only when this store's CA
  // issued it (Revocation::covers with the CA).
  bool revoked(const Certificate& certificate) const;
  std::vector<Revocation> all() const;

 private:
  bool signed_by_ca(const Revocation& revocation) const noexcept { return _certificates.verify_revocation(_verifier, revocation, _ca); }

  const crypto::Certificates& _certificates;
  const crypto::Verifier& _verifier;
  const Certificate _ca;
  const storage::Location _at;
  // Orders whole adds, file write included.
  contract::IoMutex _persist_mutex;
  mutable contract::Mutex _mutex;
  std::vector<Revocation> _held DANNAN_GUARDED_BY(_mutex);
};

}  // namespace dannan::identity
