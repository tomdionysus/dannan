//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/crypto/openssl/adapters.h"

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <climits>
#include <stdexcept>

namespace dannan::crypto::openssl {

void FreeDigest::operator()(EVP_MD* md) const noexcept { EVP_MD_free(md); }
void FreeCipher::operator()(EVP_CIPHER* cipher) const noexcept { EVP_CIPHER_free(cipher); }

namespace {

using DigestContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using KdfContext = std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)>;
using KdfMethod = std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)>;

constexpr uint8_t no_byte = 0;

// A pointer OpenSSL will read nothing through, for an empty span: some calls refuse a null one.
const uint8_t* never_null(std::span<const uint8_t> data) { return data.empty() ? &no_byte : data.data(); }

int length(size_t size) {
  if (size > static_cast<size_t>(INT_MAX)) throw std::invalid_argument("buffer too large for OpenSSL");
  return static_cast<int>(size);
}

// The provider's name for each hash this adapter offers.
const char* hash_name(AlgorithmId id) {
  switch (id) {
    case algorithm::sha256:
      return "SHA2-256";
    case algorithm::sha384:
      return "SHA2-384";
    case algorithm::sha512:
      return "SHA2-512";
    case algorithm::sha3_256:
      return "SHA3-256";
    case algorithm::sha3_512:
      return "SHA3-512";
    case algorithm::blake2b_512:
      return "BLAKE2B-512";
    default:
      throw std::invalid_argument("not a hash the OpenSSL adapter offers");
  }
}

Digest fetch_digest(AlgorithmId id) {
  Digest md(EVP_MD_fetch(nullptr, hash_name(id), nullptr));
  if (!md) throw std::runtime_error(std::string("the OpenSSL provider lacks ") + hash_name(id));
  return md;
}

// A hash id from an HMAC or HKDF id, with that offset checked.
AlgorithmId hash_under(AlgorithmId id, AlgorithmId offset) {
  hash_name(id);
  return static_cast<AlgorithmId>(id + offset);
}

class EvpHashState final : public HashState {
 public:
  EvpHashState(const EVP_MD* md, size_t size) : _context(EVP_MD_CTX_new(), EVP_MD_CTX_free), _size(size) {
    if (!_context || EVP_DigestInit_ex2(_context.get(), md, nullptr) != 1) throw std::runtime_error("digest init failed");
  }

  void update(std::span<const uint8_t> data) override {
    if (_finished) throw std::logic_error("the digest is already finished");
    if (!data.empty() && EVP_DigestUpdate(_context.get(), data.data(), data.size()) != 1) throw std::runtime_error("digest update failed");
  }

  Bytes finish() override {
    if (_finished) throw std::logic_error("the digest is already finished");
    _finished = true;
    Bytes out(_size);
    unsigned size = 0;
    if (EVP_DigestFinal_ex(_context.get(), out.data(), &size) != 1 || size != _size) throw std::runtime_error("digest final failed");
    return out;
  }

 private:
  DigestContext _context;
  size_t _size;
  bool _finished = false;
};

const char* cipher_name(AlgorithmId id) {
  switch (id) {
    case algorithm::aes_256_gcm:
      return "AES-256-GCM";
    case algorithm::chacha20_poly1305:
      return "ChaCha20-Poly1305";
    default:
      throw std::invalid_argument("not an AEAD the OpenSSL adapter offers");
  }
}

constexpr size_t aead_key = 32;
constexpr size_t aead_nonce = 12;
constexpr size_t aead_tag = 16;

// `out` is exactly `in`'s size, and either `in` itself or apart from it: a cipher works in place,
// never across a partial overlap.
bool exact_or_apart(std::span<const uint8_t> in, std::span<const uint8_t> out) {
  if (out.size() != in.size()) return false;
  if (in.empty() || out.data() == in.data()) return true;
  const auto* a = in.data();
  const auto* b = out.data();
  return !(a < b + out.size() && b < a + in.size());
}

// One AEAD pass over `in` into `out` (its size). Sealing writes `tag`; opening checks it and says
// whether the message authenticated, leaving `out` for the caller to clear when it did not.
bool aead_pass(const EVP_CIPHER* cipher, bool seal, std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, uint8_t* out,
               std::span<const uint8_t> aad, uint8_t* tag) {
  CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
  if (!context || EVP_CipherInit_ex2(context.get(), cipher, key.data(), nonce.data(), seal ? 1 : 0, nullptr) != 1) throw std::runtime_error("AEAD init failed");
  int produced = 0;
  if (!aad.empty() && EVP_CipherUpdate(context.get(), nullptr, &produced, aad.data(), length(aad.size())) != 1)
    throw std::runtime_error("AEAD associated data failed");
  int total = 0;
  if (!in.empty()) {
    if (EVP_CipherUpdate(context.get(), out, &produced, in.data(), length(in.size())) != 1) throw std::runtime_error("AEAD update failed");
    total = produced;
  }
  if (!seal && EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_SET_TAG, static_cast<int>(aead_tag), tag) != 1) throw std::runtime_error("AEAD tag failed");
  std::array<uint8_t, aead_tag> tail{};
  if (EVP_CipherFinal_ex(context.get(), in.empty() ? tail.data() : out + total, &produced) != 1) {
    if (seal) throw std::runtime_error("AEAD final failed");
    return false;
  }
  if (static_cast<size_t>(total + produced) != in.size()) throw std::runtime_error("AEAD produced the wrong length");
  if (seal && EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_GET_TAG, static_cast<int>(aead_tag), tag) != 1) throw std::runtime_error("AEAD tag failed");
  return true;
}

}  // namespace

void SystemEntropy::fill(std::span<uint8_t> out) {
  while (!out.empty()) {
    const size_t chunk = std::min(out.size(), static_cast<size_t>(INT_MAX));
    if (RAND_priv_bytes(out.data(), static_cast<int>(chunk)) != 1) throw std::runtime_error("the random generator failed");
    out = out.subspan(chunk);
  }
}

EvpHash::EvpHash(AlgorithmId id) : _id(id), _md(fetch_digest(id)), _size(static_cast<size_t>(EVP_MD_get_size(_md.get()))) {}

Bytes EvpHash::digest(std::span<const uint8_t> data) const {
  EvpHashState state(_md.get(), _size);
  state.update(data);
  return state.finish();
}

std::unique_ptr<HashState> EvpHash::begin() const { return std::make_unique<EvpHashState>(_md.get(), _size); }

EvpHmac::EvpHmac(AlgorithmId hash)
    : _id(hash_under(hash, algorithm::hmac_offset)), _hash(hash_name(hash)), _size(static_cast<size_t>(EVP_MD_get_size(fetch_digest(hash).get()))) {}

Bytes EvpHmac::compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const {
  Bytes out(_size);
  size_t size = 0;
  if (!EVP_Q_mac(nullptr, "HMAC", nullptr, _hash.c_str(), nullptr, never_null(key), key.size(), never_null(data), data.size(), out.data(), out.size(), &size) ||
      size != _size)
    throw std::runtime_error("HMAC failed");
  return out;
}

bool EvpHmac::verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept {
  if (tag.size() != _size) return false;
  try {
    const auto expected = compute(key, data);
    return CRYPTO_memcmp(expected.data(), tag.data(), _size) == 0;
  } catch (...) {
    return false;
  }
}

EvpHkdf::EvpHkdf(AlgorithmId hash)
    : _id(hash_under(hash, algorithm::hkdf_offset)), _hash(hash_name(hash)), _size(static_cast<size_t>(EVP_MD_get_size(fetch_digest(hash).get()))) {}

Secret EvpHkdf::derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const {
  if (length == 0 || length > 255 * _size) throw std::invalid_argument("HKDF cannot give that many bytes");
  KdfMethod method(EVP_KDF_fetch(nullptr, OSSL_KDF_NAME_HKDF, nullptr), EVP_KDF_free);
  if (!method) throw std::runtime_error("the OpenSSL provider lacks HKDF");
  KdfContext context(EVP_KDF_CTX_new(method.get()), EVP_KDF_CTX_free);
  if (!context) throw std::runtime_error("HKDF init failed");
  OSSL_PARAM params[5];
  size_t count = 0;
  params[count++] = OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, const_cast<char*>(_hash.c_str()), 0);
  params[count++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<uint8_t*>(never_null(ikm)), ikm.size());
  if (!salt.empty()) params[count++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, const_cast<uint8_t*>(salt.data()), salt.size());
  if (!info.empty()) params[count++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, const_cast<uint8_t*>(info.data()), info.size());
  params[count] = OSSL_PARAM_construct_end();
  identity::SecureBytes out(length);
  if (EVP_KDF_derive(context.get(), out.data(), out.size(), params) != 1) throw std::runtime_error("HKDF derive failed");
  return Secret(std::move(out));
}

EvpAead::EvpAead(AlgorithmId id) : _id(id), _cipher(EVP_CIPHER_fetch(nullptr, cipher_name(id), nullptr)) {
  if (!_cipher) throw std::runtime_error(std::string("the OpenSSL provider lacks ") + cipher_name(id));
}

Bytes EvpAead::seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext, std::span<const uint8_t> aad) const {
  Bytes out(plaintext.size() + aead_tag);
  seal_into(key, nonce, plaintext, std::span(out).first(plaintext.size()), aad, std::span(out).last(aead_tag));
  return out;
}

std::optional<Secret> EvpAead::open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                    std::span<const uint8_t> aad) const {
  if (key.size() != aead_key || nonce.size() != aead_nonce || sealed.size() < aead_tag) return std::nullopt;
  const auto in = sealed.first(sealed.size() - aead_tag);
  const auto tag = sealed.last(aead_tag);
  if (in.empty()) {
    if (!aead_pass(_cipher.get(), false, key, nonce, in, nullptr, aad, const_cast<uint8_t*>(tag.data()))) return std::nullopt;
    return Secret();
  }
  identity::SecureBytes out(in.size());
  if (!aead_pass(_cipher.get(), false, key, nonce, in, out.data(), aad, const_cast<uint8_t*>(tag.data()))) return std::nullopt;
  return Secret(std::move(out));
}

void EvpAead::seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                        std::span<const uint8_t> aad, std::span<uint8_t> tag) const {
  if (key.size() != aead_key) throw std::invalid_argument("an AEAD key is 32 bytes");
  if (nonce.size() != aead_nonce) throw std::invalid_argument("an AEAD nonce is 12 bytes");
  if (tag.size() != aead_tag) throw std::invalid_argument("an AEAD tag is 16 bytes");
  if (!exact_or_apart(in, out)) throw std::invalid_argument("AEAD output is not the input's size, or partly overlaps it");
  aead_pass(_cipher.get(), true, key, nonce, in, out.data(), aad, tag.data());
}

bool EvpAead::open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                        std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept {
  if (key.size() != aead_key || nonce.size() != aead_nonce || tag.size() != aead_tag || !exact_or_apart(in, out)) return false;
  try {
    if (aead_pass(_cipher.get(), false, key, nonce, in, out.data(), aad, const_cast<uint8_t*>(tag.data()))) return true;
  } catch (...) {
  }
  OPENSSL_cleanse(out.data(), out.size());
  return false;
}

}  // namespace dannan::crypto::openssl
