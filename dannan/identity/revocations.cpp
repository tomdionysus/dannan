//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/revocations.h"

#include <algorithm>
#include <stdexcept>

#include "dannan/identity/durable_file.h"

namespace dannan::identity {

RevocationStore::RevocationStore(const crypto::Certificates& certificates, const crypto::Verifier& verifier, Certificate ca, storage::Location at,
                                 Absent absent)
    : _certificates(certificates), _verifier(verifier), _ca(std::move(ca)), _at(std::move(at)) {
  if (!_at) return;
  auto held = storage::read_whole(*_at.files, _at.path);
  if (!held && held.error().kind == storage::ErrorClass::absent && absent == Absent::empty) return;
  if (!held) throw std::runtime_error("the revocations at " + _at.path.string() + " cannot be read: " + storage::describe(held.error()));
  const Bytes& bytes = held.value();
  std::vector<Revocation> loaded;
  try {
    loaded = decode_revocations(bytes);
  } catch (const net::DecodeError& error) {
    throw std::runtime_error("the revocations at " + _at.path.string() + " cannot be read: " + error.what());
  }
  for (const auto& revocation : loaded)
    if (!signed_by_ca(revocation)) throw std::runtime_error("the revocations at " + _at.path.string() + " hold one this cluster's CA did not sign");
  contract::Lock lock(_mutex);
  _held = std::move(loaded);
}

std::vector<Revocation> RevocationStore::add(const std::vector<Revocation>& revocations) {
  contract::Lock persisting(_persist_mutex);
  std::vector<Revocation> kept;
  Bytes encoded;
  {
    contract::Lock lock(_mutex);
    for (const auto& revocation : revocations) {
      if (std::find(_held.begin(), _held.end(), revocation) != _held.end()) continue;
      if (!signed_by_ca(revocation)) continue;
      _held.push_back(revocation);
      kept.push_back(revocation);
    }
    if (kept.empty() || !_at) return kept;
    encoded = encode_revocations(_held);
  }
  // Written under the persist lock: a later add holds every earlier one.
  durable_replace_file(_at.path, std::string_view(reinterpret_cast<const char*>(encoded.data()), encoded.size()), *_at.files);
  return kept;
}

bool RevocationStore::revoked(const Certificate& certificate) const {
  contract::Lock lock(_mutex);
  return std::any_of(_held.begin(), _held.end(), [&](const Revocation& r) { return r.covers(certificate, _ca); });
}

std::vector<Revocation> RevocationStore::all() const {
  contract::Lock lock(_mutex);
  return _held;
}

}  // namespace dannan::identity
