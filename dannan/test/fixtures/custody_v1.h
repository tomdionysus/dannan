//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "dannan/identity/argon2.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/key_custody.h"
#include "dannan/identity/signing.h"
#include "dannan/net/codec.h"

namespace dannan::test {

inline std::span<const uint8_t> v1_text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

// A version 1 custody as 0.14 wrote it (an ES256 node key, HKDF-SHA256, AES-256-GCM), under a
// credential root (the credential named `credential`), or under a passphrase when one is given:
// what upgrade() starts from.
inline void write_v1(const std::filesystem::path& state, const identity::Secret& seal_root, const identity::Secret* root,
                     const identity::Secret* passphrase = nullptr, identity::Argon2Costs costs = {1024, 1, 1}, std::string_view credential = "k") {
  const std::array<uint8_t, 16> salt{7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
  const std::array<uint8_t, 16> file_id{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  net::Writer header;
  header.raw(v1_text("DNNKEY01"));
  std::optional<identity::Secret> stretched;
  if (passphrase) {
    header.u8(static_cast<uint8_t>(identity::KeySource::Kind::passphrase));
    header.u32(costs.memory_kib);
    header.u32(costs.iterations);
    header.u32(costs.lanes);
    header.fixed(salt);
    stretched = identity::argon2id(passphrase->reveal(), salt, costs);
  } else {
    header.u8(static_cast<uint8_t>(identity::KeySource::Kind::credential));
    header.string(std::string(credential));
  }
  header.fixed(file_id);
  const auto pkcs8 = identity::SigningKey::generate(identity::SigningAlgorithm::es256).to_pkcs8();
  net::Writer body;
  body.u8(1);
  body.u32(static_cast<uint32_t>(pkcs8.size()));
  body.raw(pkcs8.reveal());
  body.raw(seal_root.reveal());
  const auto kek = identity::hkdf_sha256_secret((stretched ? *stretched : *root).reveal(), file_id, v1_text("dannan/custody/1"));
  const auto sealed = identity::aes_gcm_seal(std::span<const uint8_t, 32>(kek.reveal().data(), 32), body.data(), header.data());
  net::Writer file;
  file.raw(header.data());
  file.fixed(sealed.nonce);
  file.fixed(sealed.tag);
  file.bytes(sealed.ciphertext);
  std::filesystem::create_directories(state / "identity");
  std::ofstream(state / "identity" / "custody", std::ios::binary)
      .write(reinterpret_cast<const char*>(file.data().data()), static_cast<std::streamsize>(file.data().size()));
}

}  // namespace dannan::test
