//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/crypto/openssl/adapters.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/objects.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

#include "dannan/identity/node_id.h"
#include "dannan/identity/password.h"
#include "dannan/net/codec.h"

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
    case algorithm::sha1:
      return "SHA1";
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

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using SecureBytes = identity::SecureBytes;

SecureBytes secure_copy(std::span<const uint8_t> data) {
  SecureBytes out(data.size());
  if (!data.empty()) std::memcpy(out.data(), data.data(), data.size());
  return out;
}

SecureBytes joined(std::span<const uint8_t> a, std::span<const uint8_t> b) {
  SecureBytes out(a.size() + b.size());
  if (!a.empty()) std::memcpy(out.data(), a.data(), a.size());
  if (!b.empty()) std::memcpy(out.data() + a.size(), b.data(), b.size());
  return out;
}

Bytes concatenated(std::span<const uint8_t> a, std::span<const uint8_t> b) {
  Bytes out(a.begin(), a.end());
  out.insert(out.end(), b.begin(), b.end());
  return out;
}

// The key generation parameter ML-KEM, ML-DSA and SLH-DSA each take their seed under
// (OSSL_PKEY_PARAM_ML_KEM_SEED, OSSL_PKEY_PARAM_ML_DSA_SEED and SLH-DSA's own are all this name).
constexpr const char* seed_parameter = "seed";

// A key generated from a seed, for the algorithms whose key generation takes one.
Key seeded_key(const char* type, std::span<const uint8_t> seed) {
  KeyContext context(EVP_PKEY_CTX_new_from_name(nullptr, type, nullptr), EVP_PKEY_CTX_free);
  if (!context || EVP_PKEY_keygen_init(context.get()) != 1) throw std::runtime_error(std::string("the OpenSSL provider lacks ") + type);
  const OSSL_PARAM params[] = {OSSL_PARAM_construct_octet_string(seed_parameter, const_cast<uint8_t*>(seed.data()), seed.size()), OSSL_PARAM_construct_end()};
  EVP_PKEY* key = nullptr;
  if (EVP_PKEY_CTX_set_params(context.get(), params) != 1 || EVP_PKEY_generate(context.get(), &key) != 1)
    throw std::runtime_error(std::string("key generation from a seed failed for ") + type);
  return Key(key, EVP_PKEY_free);
}

Key raw_private_key(const char* type, std::span<const uint8_t> raw) {
  Key key(EVP_PKEY_new_raw_private_key_ex(nullptr, type, nullptr, raw.data(), raw.size()), EVP_PKEY_free);
  if (!key) throw std::runtime_error(std::string("could not make a private key for ") + type);
  return key;
}

Bytes raw_public_key(const EVP_PKEY* key) {
  size_t size = 0;
  if (EVP_PKEY_get_raw_public_key(key, nullptr, &size) != 1) throw std::runtime_error("could not read a public key");
  Bytes out(size);
  if (EVP_PKEY_get_raw_public_key(key, out.data(), &size) != 1 || size != out.size()) throw std::runtime_error("could not read a public key");
  return out;
}

// The two parts the KEM adapter is made of: ML-KEM-768 (FIPS 203) and X25519 (RFC 7748).
constexpr const char* ml_kem_type = "ML-KEM-768";
constexpr size_t ml_kem_seed = 64;
constexpr size_t ml_kem_public = 1184;
constexpr size_t ml_kem_ciphertext = 1088;
constexpr size_t ml_kem_randomness = 32;
constexpr size_t x25519_size = 32;

struct Encapsulation {
  Bytes ciphertext;
  SecureBytes shared;
};

Bytes ml_kem_public_key(std::span<const uint8_t> seed) { return raw_public_key(seeded_key(ml_kem_type, seed).get()); }

std::optional<Encapsulation> ml_kem_encapsulate(std::span<const uint8_t> public_key, Entropy& entropy) {
  if (public_key.size() != ml_kem_public) return std::nullopt;
  // The import runs FIPS 203's encapsulation key check, so a key that is not one fails here.
  Key key(EVP_PKEY_new_raw_public_key_ex(nullptr, ml_kem_type, nullptr, public_key.data(), public_key.size()), EVP_PKEY_free);
  if (!key) {
    ERR_clear_error();
    return std::nullopt;
  }
  SecureBytes randomness(ml_kem_randomness);
  entropy.fill(randomness.span());
  const OSSL_PARAM params[] = {OSSL_PARAM_construct_octet_string(OSSL_KEM_PARAM_IKME, randomness.data(), randomness.size()), OSSL_PARAM_construct_end()};
  KeyContext context(EVP_PKEY_CTX_new_from_pkey(nullptr, key.get(), nullptr), EVP_PKEY_CTX_free);
  if (!context || EVP_PKEY_encapsulate_init(context.get(), params) != 1) throw std::runtime_error("ML-KEM encapsulation init failed");
  Encapsulation out{Bytes(ml_kem_ciphertext), SecureBytes(32)};
  size_t ciphertext = out.ciphertext.size();
  size_t shared = out.shared.size();
  if (EVP_PKEY_encapsulate(context.get(), out.ciphertext.data(), &ciphertext, out.shared.data(), &shared) != 1 || ciphertext != out.ciphertext.size() ||
      shared != out.shared.size())
    throw std::runtime_error("ML-KEM encapsulation failed");
  return out;
}

std::optional<SecureBytes> ml_kem_decapsulate(std::span<const uint8_t> seed, std::span<const uint8_t> ciphertext) {
  if (ciphertext.size() != ml_kem_ciphertext) return std::nullopt;
  const auto key = seeded_key(ml_kem_type, seed);
  KeyContext context(EVP_PKEY_CTX_new_from_pkey(nullptr, key.get(), nullptr), EVP_PKEY_CTX_free);
  if (!context || EVP_PKEY_decapsulate_init(context.get(), nullptr) != 1) throw std::runtime_error("ML-KEM decapsulation init failed");
  SecureBytes out(32);
  size_t size = out.size();
  if (EVP_PKEY_decapsulate(context.get(), out.data(), &size, ciphertext.data(), ciphertext.size()) != 1 || size != out.size())
    throw std::runtime_error("ML-KEM decapsulation failed");
  return out;
}

Bytes x25519_public_key(std::span<const uint8_t> seed) { return raw_public_key(raw_private_key("X25519", seed).get()); }

// Raw X25519 between a private key and a peer's public key; nothing for a peer key that is not one
// or that gives the all-zero secret (a small-order point).
std::optional<SecureBytes> x25519_agree(std::span<const uint8_t> private_key, std::span<const uint8_t> peer) {
  if (peer.size() != x25519_size) return std::nullopt;
  const auto mine = raw_private_key("X25519", private_key);
  Key theirs(EVP_PKEY_new_raw_public_key_ex(nullptr, "X25519", nullptr, peer.data(), peer.size()), EVP_PKEY_free);
  KeyContext context(EVP_PKEY_CTX_new_from_pkey(nullptr, mine.get(), nullptr), EVP_PKEY_CTX_free);
  if (!theirs || !context || EVP_PKEY_derive_init(context.get()) != 1 || EVP_PKEY_derive_set_peer_ex(context.get(), theirs.get(), 0) != 1) {
    ERR_clear_error();
    return std::nullopt;
  }
  SecureBytes out(x25519_size);
  size_t size = out.size();
  if (EVP_PKEY_derive(context.get(), out.data(), &size) != 1 || size != out.size()) {
    ERR_clear_error();
    return std::nullopt;
  }
  return out;
}

std::optional<Encapsulation> x25519_encapsulate(std::span<const uint8_t> public_key, Entropy& entropy) {
  if (public_key.size() != x25519_size) return std::nullopt;
  SecureBytes ephemeral(x25519_size);
  entropy.fill(ephemeral.span());
  auto shared = x25519_agree(ephemeral.span(), public_key);
  if (!shared) return std::nullopt;
  return Encapsulation{x25519_public_key(ephemeral.span()), std::move(*shared)};
}

size_t kem_seed_size(AlgorithmId id) {
  switch (id) {
    case algorithm::x25519:
      return x25519_size;
    case algorithm::ml_kem_768:
      return ml_kem_seed;
    case algorithm::x25519_ml_kem_768:
      return ml_kem_seed + x25519_size;
    default:
      throw std::invalid_argument("not a KEM the OpenSSL adapter offers");
  }
}

// How each signature algorithm is made and used.
enum class SeedForm : uint8_t { keygen, raw, none };

struct SignatureScheme {
  const char* type;
  SeedForm form;
  size_t seed;
  // ECDSA's and RSA's: the curve (OpenSSL's group name), the digest, and ECDSA's field size.
  const char* curve = nullptr;
  const char* digest = nullptr;
  size_t field = 0;
};

SignatureScheme scheme_of(AlgorithmId id, bool verifying) {
  switch (id) {
    case algorithm::ml_dsa_44:
      return {"ML-DSA-44", SeedForm::keygen, 32};
    case algorithm::ml_dsa_65:
      return {"ML-DSA-65", SeedForm::keygen, 32};
    case algorithm::ml_dsa_87:
      return {"ML-DSA-87", SeedForm::keygen, 32};
    case algorithm::slh_dsa_sha2_128s:
      return {"SLH-DSA-SHA2-128s", SeedForm::keygen, 48};
    case algorithm::slh_dsa_sha2_256s:
      return {"SLH-DSA-SHA2-256s", SeedForm::keygen, 96};
    case algorithm::ed25519:
      return {"ED25519", SeedForm::raw, 32};
    case algorithm::ed448:
      return {"ED448", SeedForm::raw, 57};
    case algorithm::es256:
      return {"EC", SeedForm::none, 0, "prime256v1", "SHA2-256", 32};
    case algorithm::es384:
      return {"EC", SeedForm::none, 0, "secp384r1", "SHA2-384", 48};
    case algorithm::rs256:
      if (verifying) return {"RSA", SeedForm::none, 0, nullptr, "SHA2-256"};
      break;
    case algorithm::rs512:
      if (verifying) return {"RSA", SeedForm::none, 0, nullptr, "SHA2-512"};
      break;
    default:
      break;
  }
  throw std::invalid_argument(verifying ? "not a signature the OpenSSL adapter verifies" : "not a signature the OpenSSL adapter makes");
}

// Whether `key` is the scheme's: its type, and for ECDSA its curve.
bool scheme_key(const SignatureScheme& scheme, const EVP_PKEY* key) {
  if (!EVP_PKEY_is_a(key, scheme.type)) return false;
  if (!scheme.curve) return true;
  std::array<char, 64> group{};
  size_t size = 0;
  return EVP_PKEY_get_group_name(key, group.data(), group.size(), &size) == 1 && std::string_view(group.data(), size) == scheme.curve;
}

Secret private_key_der(const EVP_PKEY* key) {
  std::unique_ptr<PKCS8_PRIV_KEY_INFO, decltype(&PKCS8_PRIV_KEY_INFO_free)> info(EVP_PKEY2PKCS8(key), PKCS8_PRIV_KEY_INFO_free);
  const int size = info ? i2d_PKCS8_PRIV_KEY_INFO(info.get(), nullptr) : -1;
  if (size <= 0) throw std::runtime_error("could not encode a private key");
  SecureBytes out(static_cast<size_t>(size));
  unsigned char* cursor = out.data();
  if (i2d_PKCS8_PRIV_KEY_INFO(info.get(), &cursor) != size) throw std::runtime_error("could not encode a private key");
  return Secret(std::move(out));
}

Key load_private_key(const SignatureScheme& scheme, const Secret& der) {
  const auto bytes = der.reveal();
  const unsigned char* cursor = bytes.data();
  Key key(bytes.empty() ? nullptr : d2i_AutoPrivateKey_ex(nullptr, &cursor, length(bytes.size()), nullptr, nullptr), EVP_PKEY_free);
  if (!key || cursor != bytes.data() + bytes.size() || !scheme_key(scheme, key.get())) {
    ERR_clear_error();
    throw std::invalid_argument(std::string("not a ") + scheme.type + " private key");
  }
  return key;
}

Bytes public_key_der(const EVP_PKEY* key) {
  const int size = i2d_PUBKEY(key, nullptr);
  if (size <= 0) throw std::runtime_error("could not encode a public key");
  Bytes out(static_cast<size_t>(size));
  unsigned char* cursor = out.data();
  if (i2d_PUBKEY(key, &cursor) != size) throw std::runtime_error("could not encode a public key");
  return out;
}

using EcdsaSignature = std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)>;

// ECDSA's DER signature as JOSE's and DNSSEC's fixed-width r || s.
Bytes ecdsa_raw(std::span<const uint8_t> der, size_t field) {
  const unsigned char* cursor = der.data();
  EcdsaSignature signature(d2i_ECDSA_SIG(nullptr, &cursor, length(der.size())), ECDSA_SIG_free);
  if (!signature) throw std::runtime_error("could not read an ECDSA signature");
  const BIGNUM* r = nullptr;
  const BIGNUM* s = nullptr;
  ECDSA_SIG_get0(signature.get(), &r, &s);
  Bytes out(2 * field);
  if (BN_bn2binpad(r, out.data(), static_cast<int>(field)) < 0 || BN_bn2binpad(s, out.data() + field, static_cast<int>(field)) < 0)
    throw std::runtime_error("an ECDSA signature is wider than its curve");
  return out;
}

// And back, for verifying; nothing for a signature of the wrong width.
std::optional<Bytes> ecdsa_der(std::span<const uint8_t> raw, size_t field) {
  if (raw.size() != 2 * field) return std::nullopt;
  EcdsaSignature signature(ECDSA_SIG_new(), ECDSA_SIG_free);
  BIGNUM* r = BN_bin2bn(raw.data(), static_cast<int>(field), nullptr);
  BIGNUM* s = BN_bin2bn(raw.data() + field, static_cast<int>(field), nullptr);
  if (!signature || !r || !s || ECDSA_SIG_set0(signature.get(), r, s) != 1) {
    BN_free(r);
    BN_free(s);
    return std::nullopt;
  }
  const int size = i2d_ECDSA_SIG(signature.get(), nullptr);
  if (size <= 0) return std::nullopt;
  Bytes out(static_cast<size_t>(size));
  unsigned char* cursor = out.data();
  i2d_ECDSA_SIG(signature.get(), &cursor);
  return out;
}

// X.509 (X509Certificates).

using X509Pointer = std::unique_ptr<X509, decltype(&X509_free)>;
using Names = std::unique_ptr<GENERAL_NAMES, decltype(&GENERAL_NAMES_free)>;

constexpr std::string_view revocation_label = "dannan/revocation/2";
constexpr std::string_view node_uri_prefix = "dannan:node:";

// Every signature the adapter makes, for telling a key the adapter could certify from one it
// never will (RSA, DSA, a key exchange's).
constexpr std::array<AlgorithmId, 9> signature_algorithms{
    algorithm::ml_dsa_44, algorithm::ml_dsa_65, algorithm::ml_dsa_87, algorithm::slh_dsa_sha2_128s, algorithm::slh_dsa_sha2_256s, algorithm::ed25519,
    algorithm::ed448,     algorithm::es256,     algorithm::es384};

// The X.509 signature algorithm of each signature the adapter makes (RFC 9881 for ML-DSA, RFC
// 9909 for SLH-DSA, RFC 8410 for EdDSA, RFC 5758 for ECDSA: none takes parameters); NID_undef for
// any other, RSA included.
int x509_signature(AlgorithmId id) {
  switch (id) {
    case algorithm::ml_dsa_44:
      return NID_ML_DSA_44;
    case algorithm::ml_dsa_65:
      return NID_ML_DSA_65;
    case algorithm::ml_dsa_87:
      return NID_ML_DSA_87;
    case algorithm::slh_dsa_sha2_128s:
      return NID_SLH_DSA_SHA2_128s;
    case algorithm::slh_dsa_sha2_256s:
      return NID_SLH_DSA_SHA2_256s;
    case algorithm::ed25519:
      return NID_ED25519;
    case algorithm::ed448:
      return NID_ED448;
    case algorithm::es256:
      return NID_ecdsa_with_SHA256;
    case algorithm::es384:
      return NID_ecdsa_with_SHA384;
    default:
      return NID_undef;
  }
}

int required_x509_signature(const Signer& signer) {
  const int nid = x509_signature(signer.id());
  if (nid == NID_undef) throw std::invalid_argument("the signer's algorithm has no X.509 identifier here");
  return nid;
}

void put_der_length(Bytes& out, size_t size) {
  if (size < 0x80) {
    out.push_back(static_cast<uint8_t>(size));
    return;
  }
  std::array<uint8_t, sizeof(size_t)> digits{};
  size_t count = 0;
  for (; size; size >>= 8) digits[count++] = static_cast<uint8_t>(size & 0xFF);
  out.push_back(static_cast<uint8_t>(0x80 | count));
  while (count) out.push_back(digits[--count]);
}

// One DER element's header at `at`: its header's size and its content's. Nothing for a header that
// runs past `der` or a content that does: an indefinite or over-long length included.
std::optional<std::pair<size_t, size_t>> der_header(std::span<const uint8_t> der, size_t at) {
  if (der.size() < 2 || at > der.size() - 2) return std::nullopt;
  const uint8_t first = der[at + 1];
  size_t header = 2;
  size_t content = first;
  if (first >= 0x80) {
    const size_t digits = first & 0x7F;
    if (digits == 0 || digits > 4 || digits > der.size() - at - 2) return std::nullopt;
    content = 0;
    for (size_t i = 0; i < digits; ++i) content = (content << 8) | der[at + 2 + i];
    header += digits;
  }
  if (content > der.size() - at - header) return std::nullopt;
  return std::pair{header, content};
}

// The TBSCertificate's own bytes, the first element of a Certificate's SEQUENCE.
std::optional<std::span<const uint8_t>> tbs_of(std::span<const uint8_t> certificate) {
  const auto outer = der_header(certificate, 0);
  if (!outer) return std::nullopt;
  const auto inner = der_header(certificate, outer->first);
  if (!inner) return std::nullopt;
  return certificate.subspan(outer->first, inner->first + inner->second);
}

void set_validity(X509* x509, const Validity& validity) {
  if (validity.length.count() < 0) throw std::invalid_argument("a validity that ends before it starts");
  const auto length = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(validity.length).count());
  if (!ASN1_TIME_set(X509_getm_notBefore(x509), static_cast<time_t>(validity.not_before_unix_ms / 1000)) ||
      !ASN1_TIME_set(X509_getm_notAfter(x509), static_cast<time_t>((validity.not_before_unix_ms + length) / 1000)))
    throw std::runtime_error("cannot set a certificate's validity");
}

// A version 3 certificate over `public_key`, its subject CN=`common_name`, yet to be signed.
X509Pointer unsigned_certificate(uint64_t serial, const Validity& validity, const std::string& common_name, std::span<const uint8_t> public_key) {
  const unsigned char* cursor = public_key.data();
  Key key(public_key.empty() ? nullptr : d2i_PUBKEY_ex(nullptr, &cursor, length(public_key.size()), nullptr, nullptr), EVP_PKEY_free);
  if (!key || cursor != public_key.data() + public_key.size()) {
    ERR_clear_error();
    throw std::invalid_argument("not a SubjectPublicKeyInfo");
  }
  if (std::none_of(signature_algorithms.begin(), signature_algorithms.end(), [&](AlgorithmId id) { return scheme_key(scheme_of(id, false), key.get()); }))
    throw std::invalid_argument("not a key of a signature this adapter makes");
  X509Pointer x509(X509_new(), X509_free);
  if (!x509 || X509_set_version(x509.get(), X509_VERSION_3) != 1 || ASN1_INTEGER_set_uint64(X509_get_serialNumber(x509.get()), serial) != 1)
    throw std::runtime_error("cannot make a certificate");
  set_validity(x509.get(), validity);
  if (X509_NAME_add_entry_by_txt(X509_get_subject_name(x509.get()), "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(common_name.c_str()), -1, -1,
                                 0) != 1 ||
      X509_set_pubkey(x509.get(), key.get()) != 1)
    throw std::runtime_error("cannot make a certificate");
  return x509;
}

void add_extension(X509* x509, int nid, const char* value) {
  X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, nullptr, nid, value);
  const int added = extension ? X509_add_ext(x509, extension, -1) : 0;
  X509_EXTENSION_free(extension);
  if (added != 1) throw std::runtime_error(std::string("cannot add certificate extension ") + OBJ_nid2sn(nid));
}

// RFC 7093 method 1: the leftmost 160 bits of SHA-256 over the subjectPublicKey's bits.
void add_subject_key_id(X509* x509) {
  const ASN1_BIT_STRING* bits = X509_get0_pubkey_bitstr(x509);
  std::array<uint8_t, 32> digest{};
  unsigned int size = 0;
  std::unique_ptr<ASN1_OCTET_STRING, decltype(&ASN1_OCTET_STRING_free)> id(ASN1_OCTET_STRING_new(), ASN1_OCTET_STRING_free);
  if (!bits || !id ||
      EVP_Digest(ASN1_STRING_get0_data(bits), static_cast<size_t>(ASN1_STRING_length(bits)), digest.data(), &size, EVP_sha256(), nullptr) != 1 ||
      ASN1_OCTET_STRING_set(id.get(), digest.data(), 20) != 1 || X509_add1_ext_i2d(x509, NID_subject_key_identifier, id.get(), 0, X509V3_ADD_DEFAULT) != 1)
    throw std::runtime_error("cannot add a subject key identifier");
}

// The issuer's subject key identifier as this certificate's authority key identifier; none when
// the issuer has none.
void add_authority_key_id(X509* x509, const X509* issuer) {
  const ASN1_OCTET_STRING* issuer_id = X509_get0_subject_key_id(const_cast<X509*>(issuer));
  if (!issuer_id) return;
  std::unique_ptr<AUTHORITY_KEYID, decltype(&AUTHORITY_KEYID_free)> id(AUTHORITY_KEYID_new(), AUTHORITY_KEYID_free);
  if (!id || !(id->keyid = ASN1_OCTET_STRING_dup(issuer_id)) || X509_add1_ext_i2d(x509, NID_authority_key_identifier, id.get(), 0, X509V3_ADD_DEFAULT) != 1)
    throw std::runtime_error("cannot add an authority key identifier");
}

void add_name(GENERAL_NAMES* names, const AltName& name) {
  std::unique_ptr<GENERAL_NAME, decltype(&GENERAL_NAME_free)> general(GENERAL_NAME_new(), GENERAL_NAME_free);
  if (!general) throw std::runtime_error("cannot make a subjectAltName");
  if (name.kind == AltName::Kind::ip) {
    ASN1_OCTET_STRING* address = a2i_IPADDRESS(name.value.c_str());
    if (!address) {
      ERR_clear_error();
      throw std::invalid_argument("not an IP address: " + name.value);
    }
    GENERAL_NAME_set0_value(general.get(), GEN_IPADD, address);
  } else {
    ASN1_IA5STRING* text = ASN1_IA5STRING_new();
    if (!text || ASN1_STRING_set(text, name.value.data(), length(name.value.size())) != 1) {
      ASN1_IA5STRING_free(text);
      throw std::runtime_error("cannot make a subjectAltName");
    }
    GENERAL_NAME_set0_value(general.get(), name.kind == AltName::Kind::dns ? GEN_DNS : GEN_URI, text);
  }
  if (!sk_GENERAL_NAME_push(names, general.get())) throw std::runtime_error("cannot make a subjectAltName");
  general.release();
}

void add_alt_names(X509* x509, const std::vector<AltName>& alt_names) {
  Names names(sk_GENERAL_NAME_new_null(), GENERAL_NAMES_free);
  if (!names) throw std::runtime_error("cannot make a subjectAltName");
  for (const auto& name : alt_names) add_name(names.get(), name);
  if (X509_add1_ext_i2d(x509, NID_subject_alt_name, names.get(), 0, X509V3_ADD_DEFAULT) != 1) throw std::runtime_error("cannot add a subjectAltName");
}

// Signs `x509` through the port: OpenSSL encodes the TBSCertificate with its signature algorithm
// set to the signer's, the signer signs those bytes, and the Certificate is written around them.
identity::Certificate signed_through(X509* x509, const Signer& signer, const Secret& key) {
  const int nid = required_x509_signature(signer);
  auto* inner = const_cast<X509_ALGOR*>(X509_get0_tbs_sigalg(x509));
  if (X509_ALGOR_set0(inner, OBJ_nid2obj(nid), V_ASN1_UNDEF, nullptr) != 1) throw std::runtime_error("cannot set a certificate's signature algorithm");
  const int tbs_size = i2d_re_X509_tbs(x509, nullptr);
  const int algorithm_size = i2d_X509_ALGOR(inner, nullptr);
  if (tbs_size <= 0 || algorithm_size <= 0) throw std::runtime_error("cannot encode a certificate");
  Bytes tbs(static_cast<size_t>(tbs_size));
  Bytes algorithm_der(static_cast<size_t>(algorithm_size));
  unsigned char* cursor = tbs.data();
  i2d_re_X509_tbs(x509, &cursor);
  cursor = algorithm_der.data();
  i2d_X509_ALGOR(inner, &cursor);
  auto signature = signer.sign(key, tbs);
  if (const auto field = scheme_of(signer.id(), false).field) {
    auto der = ecdsa_der(signature, field);
    if (!der) throw std::runtime_error("the signer's ECDSA signature is not its curve's width");
    signature = std::move(*der);
  }
  Bytes bits{0x03};
  put_der_length(bits, signature.size() + 1);
  bits.push_back(0);  // no unused bits
  bits.insert(bits.end(), signature.begin(), signature.end());
  Bytes certificate{0x30};
  put_der_length(certificate, tbs.size() + algorithm_der.size() + bits.size());
  certificate.insert(certificate.end(), tbs.begin(), tbs.end());
  certificate.insert(certificate.end(), algorithm_der.begin(), algorithm_der.end());
  certificate.insert(certificate.end(), bits.begin(), bits.end());
  return identity::Certificate::from_der(certificate);
}

// Whether `certificate` is signed, with the verifier's algorithm and no parameters in either of
// its AlgorithmIdentifiers, under `issuer_key`.
bool signature_holds(const Verifier& verifier, int nid, const identity::Certificate& certificate, std::span<const uint8_t> issuer_key) {
  const ASN1_BIT_STRING* signature = nullptr;
  const X509_ALGOR* outer = nullptr;
  X509_get0_signature(&signature, &outer, certificate.native_handle());
  const X509_ALGOR* inner = X509_get0_tbs_sigalg(certificate.native_handle());
  const ASN1_OBJECT* object = nullptr;
  int parameter = 0;
  X509_ALGOR_get0(&object, &parameter, nullptr, outer);
  if (!signature || OBJ_obj2nid(object) != nid || parameter != V_ASN1_UNDEF || X509_ALGOR_cmp(outer, inner) != 0) return false;
  if ((signature->flags & ASN1_STRING_FLAG_BITS_LEFT) && (signature->flags & 0x07)) return false;
  const auto der = certificate.der();
  const auto tbs = tbs_of(der);
  if (!tbs) return false;
  std::span<const uint8_t> value(ASN1_STRING_get0_data(signature), static_cast<size_t>(ASN1_STRING_length(signature)));
  Bytes raw;
  if (const auto field = scheme_of(verifier.id(), true).field) {
    try {
      raw = ecdsa_raw(value, field);
    } catch (const std::runtime_error&) {
      ERR_clear_error();
      return false;
    }
    value = raw;
  }
  return verifier.verify(issuer_key, *tbs, value);
}

bool key_is(const SignatureScheme& scheme, const identity::Certificate& certificate) {
  const EVP_PKEY* key = X509_get0_pubkey(certificate.native_handle());
  return key && scheme_key(scheme, key);
}

Bytes unsigned_revocation(const identity::Revocation& revocation) {
  net::Writer writer;
  writer.raw(std::span(reinterpret_cast<const uint8_t*>(revocation_label.data()), revocation_label.size()));
  writer.fixed(revocation.node.bytes);
  writer.u64(revocation.serial);
  writer.u64(revocation.revoked_unix_ms);
  writer.string(revocation.reason);
  return writer.take();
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

namespace {
// SHA-1 is offered for the formats that fix it, none of which derives keys with HKDF.
AlgorithmId hkdf_hash(AlgorithmId hash) {
  if (hash == algorithm::sha1) throw std::invalid_argument("HKDF over SHA-1 is not offered");
  return hash;
}
}  // namespace

EvpHkdf::EvpHkdf(AlgorithmId hash)
    : _id(hash_under(hkdf_hash(hash), algorithm::hkdf_offset)), _hash(hash_name(hash)), _size(static_cast<size_t>(EVP_MD_get_size(fetch_digest(hash).get()))) {}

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

EvpKem::EvpKem(AlgorithmId id, Entropy& entropy) : _id(id), _entropy(entropy) { kem_seed_size(id); }

size_t EvpKem::seed_size() const noexcept { return kem_seed_size(_id); }

KemKeyPair EvpKem::generate() const {
  SecureBytes seed(seed_size());
  _entropy.fill(seed.span());
  return derive(Secret(std::move(seed)));
}

KemKeyPair EvpKem::derive(const Secret& seed) const {
  if (seed.size() != seed_size()) throw std::invalid_argument("a KEM seed is " + std::to_string(seed_size()) + " bytes");
  const auto bytes = seed.reveal();
  Bytes public_key;
  if (_id == algorithm::x25519)
    public_key = x25519_public_key(bytes);
  else if (_id == algorithm::ml_kem_768)
    public_key = ml_kem_public_key(bytes);
  else
    public_key = concatenated(ml_kem_public_key(bytes.first(ml_kem_seed)), x25519_public_key(bytes.subspan(ml_kem_seed)));
  return {std::move(public_key), Secret(secure_copy(bytes))};
}

std::optional<Encapsulated> EvpKem::encapsulate(std::span<const uint8_t> public_key) const {
  std::optional<Encapsulation> out;
  if (_id == algorithm::x25519) {
    out = x25519_encapsulate(public_key, _entropy);
  } else if (_id == algorithm::ml_kem_768) {
    out = ml_kem_encapsulate(public_key, _entropy);
  } else {
    if (public_key.size() != ml_kem_public + x25519_size) return std::nullopt;
    auto lattice = ml_kem_encapsulate(public_key.first(ml_kem_public), _entropy);
    if (!lattice) return std::nullopt;
    auto curve = x25519_encapsulate(public_key.subspan(ml_kem_public), _entropy);
    if (!curve) return std::nullopt;
    out = Encapsulation{concatenated(lattice->ciphertext, curve->ciphertext), joined(lattice->shared.span(), curve->shared.span())};
  }
  if (!out) return std::nullopt;
  return Encapsulated{std::move(out->ciphertext), Secret(std::move(out->shared))};
}

std::optional<Secret> EvpKem::decapsulate(const Secret& private_key, std::span<const uint8_t> ciphertext) const {
  if (private_key.size() != seed_size()) throw std::invalid_argument("a KEM private key is its " + std::to_string(seed_size()) + "-byte seed");
  const auto seed = private_key.reveal();
  std::optional<SecureBytes> out;
  if (_id == algorithm::x25519) {
    out = x25519_agree(seed, ciphertext);
  } else if (_id == algorithm::ml_kem_768) {
    out = ml_kem_decapsulate(seed, ciphertext);
  } else {
    if (ciphertext.size() != ml_kem_ciphertext + x25519_size) return std::nullopt;
    auto lattice = ml_kem_decapsulate(seed.first(ml_kem_seed), ciphertext.first(ml_kem_ciphertext));
    auto curve = x25519_agree(seed.subspan(ml_kem_seed), ciphertext.subspan(ml_kem_ciphertext));
    if (!lattice || !curve) return std::nullopt;
    out = joined(lattice->span(), curve->span());
  }
  if (!out) return std::nullopt;
  return Secret(std::move(*out));
}

EvpSigner::EvpSigner(AlgorithmId id, Entropy& entropy) : _id(id), _entropy(entropy) {
  const auto scheme = scheme_of(id, false);
  // Fail at the root, not at the first signature, when the provider lacks the algorithm.
  std::unique_ptr<EVP_KEYMGMT, decltype(&EVP_KEYMGMT_free)> manager(EVP_KEYMGMT_fetch(nullptr, scheme.type, nullptr), EVP_KEYMGMT_free);
  if (!manager) throw std::runtime_error(std::string("the OpenSSL provider lacks ") + scheme.type);
}

size_t EvpSigner::seed_size() const noexcept { return scheme_of(_id, false).seed; }

Secret EvpSigner::generate() const {
  const auto scheme = scheme_of(_id, false);
  if (scheme.form == SeedForm::none) {
    // ECDSA has no seed form: the provider's generator makes the key.
    Key key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", scheme.curve), EVP_PKEY_free);
    if (!key) throw std::runtime_error("ECDSA key generation failed");
    return private_key_der(key.get());
  }
  SecureBytes seed(scheme.seed);
  _entropy.fill(seed.span());
  return derive(Secret(std::move(seed)));
}

Secret EvpSigner::derive(const Secret& seed) const {
  const auto scheme = scheme_of(_id, false);
  if (scheme.form == SeedForm::none) throw std::logic_error(std::string(scheme.type) + " keys have no seed form");
  if (seed.size() != scheme.seed) throw std::invalid_argument("a " + std::string(scheme.type) + " seed is " + std::to_string(scheme.seed) + " bytes");
  const auto key = scheme.form == SeedForm::keygen ? seeded_key(scheme.type, seed.reveal()) : raw_private_key(scheme.type, seed.reveal());
  return private_key_der(key.get());
}

Bytes EvpSigner::public_key(const Secret& private_key) const { return public_key_der(load_private_key(scheme_of(_id, false), private_key).get()); }

Bytes EvpSigner::sign(const Secret& private_key, std::span<const uint8_t> message) const {
  const auto scheme = scheme_of(_id, false);
  const auto key = load_private_key(scheme, private_key);
  DigestContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  if (!context || EVP_DigestSignInit_ex(context.get(), nullptr, scheme.digest, nullptr, nullptr, key.get(), nullptr) != 1)
    throw std::runtime_error(std::string("signing init failed for ") + scheme.type);
  size_t size = 0;
  if (EVP_DigestSign(context.get(), nullptr, &size, never_null(message), message.size()) != 1) throw std::runtime_error("signing failed");
  Bytes out(size);
  if (EVP_DigestSign(context.get(), out.data(), &size, never_null(message), message.size()) != 1) throw std::runtime_error("signing failed");
  out.resize(size);
  return scheme.field ? ecdsa_raw(out, scheme.field) : out;
}

EvpVerifier::EvpVerifier(AlgorithmId id) : _id(id) {
  const auto scheme = scheme_of(id, true);
  std::unique_ptr<EVP_KEYMGMT, decltype(&EVP_KEYMGMT_free)> manager(EVP_KEYMGMT_fetch(nullptr, scheme.type, nullptr), EVP_KEYMGMT_free);
  if (!manager) throw std::runtime_error(std::string("the OpenSSL provider lacks ") + scheme.type);
}

bool EvpVerifier::verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept {
  try {
    const auto scheme = scheme_of(_id, true);
    if (public_key.empty()) return false;
    const unsigned char* cursor = public_key.data();
    Key key(d2i_PUBKEY_ex(nullptr, &cursor, length(public_key.size()), nullptr, nullptr), EVP_PKEY_free);
    bool good = key && cursor == public_key.data() + public_key.size() && scheme_key(scheme, key.get());
    std::optional<Bytes> der;
    if (good && scheme.field) {
      der = ecdsa_der(signature, scheme.field);
      good = der.has_value();
    }
    if (good) {
      const auto checked = der ? std::span<const uint8_t>(*der) : signature;
      DigestContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
      good = context && EVP_DigestVerifyInit_ex(context.get(), nullptr, scheme.digest, nullptr, nullptr, key.get(), nullptr) == 1 &&
             EVP_DigestVerify(context.get(), never_null(checked), checked.size(), never_null(message), message.size()) == 1;
    }
    ERR_clear_error();
    return good;
  } catch (...) {
    ERR_clear_error();
    return false;
  }
}

std::string Argon2id::hash(const Secret& password, const PasswordCost& cost) const {
  identity::PasswordHash stored;
  stored.costs = {cost.memory_kib, cost.iterations, cost.lanes};
  _entropy.fill(stored.salt);
  const auto tag = identity::argon2id(password.reveal(), stored.salt, stored.costs, stored.hash.size());
  std::memcpy(stored.hash.data(), tag.reveal().data(), stored.hash.size());
  return identity::to_phc(stored);
}

PasswordCheck Argon2id::verify(const Secret& password, std::string_view stored) const noexcept {
  PasswordCheck out;
  out.limits = {_limits.max_memory_kib, _limits.max_iterations, _limits.max_lanes};
  try {
    // Read without a ceiling, which spends nothing, so that one past ours can be told from no
    // stored password at all.
    const auto parsed = identity::from_phc(stored, identity::Argon2Limits::none());
    if (!parsed) {
      out.verdict = PasswordVerdict::unreadable;
      return out;
    }
    out.stored = {parsed->costs.memory_kib, parsed->costs.iterations, parsed->costs.lanes};
    if (!_limits.admit(parsed->costs))
      out.verdict = PasswordVerdict::past_limits;
    else
      out.verdict = identity::verify_password(password.reveal(), *parsed, _limits) ? PasswordVerdict::matches : PasswordVerdict::differs;
  } catch (...) {
    out.verdict = PasswordVerdict::failed;
  }
  return out;
}

Secret Argon2id::derive(const Secret& password, std::span<const uint8_t> salt, const PasswordCost& cost, size_t length) const {
  return identity::argon2id(password.reveal(), salt, {cost.memory_kib, cost.iterations, cost.lanes}, length);
}

identity::Certificate X509Certificates::make_ca(const Signer& signer, const Secret& ca_key, const std::string& name, const Validity& validity) const {
  required_x509_signature(signer);
  auto x509 = unsigned_certificate(1, validity, name, signer.public_key(ca_key));
  if (X509_set_issuer_name(x509.get(), X509_get_subject_name(x509.get())) != 1) throw std::runtime_error("cannot make a CA certificate");
  add_extension(x509.get(), NID_basic_constraints, "critical,CA:TRUE,pathlen:0");
  add_extension(x509.get(), NID_key_usage, "critical,keyCertSign,cRLSign");
  add_subject_key_id(x509.get());
  return signed_through(x509.get(), signer, ca_key);
}

identity::Certificate X509Certificates::issue_node(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca, const identity::NodeId& node,
                                                   std::span<const uint8_t> node_public_key, uint64_t serial, const Validity& validity) const {
  required_x509_signature(signer);
  if (!ca.is_ca()) throw std::invalid_argument("not a CA's certificate");
  if (signer.public_key(ca_key) != ca.public_key()) throw std::invalid_argument("the key is not the CA certificate's");
  // Node zero names a listener's revocation (the 0.16.0 design, section 3), so it is no node's id.
  if (node == identity::NodeId()) throw std::invalid_argument("node zero is no node's id");
  const auto id = identity::to_string(node);
  auto x509 = unsigned_certificate(serial, validity, id, node_public_key);
  if (X509_set_issuer_name(x509.get(), X509_get_subject_name(ca.native_handle())) != 1) throw std::runtime_error("cannot make a node certificate");
  add_extension(x509.get(), NID_basic_constraints, "critical,CA:FALSE");
  add_extension(x509.get(), NID_key_usage, "critical,digitalSignature");
  add_alt_names(x509.get(), {{AltName::Kind::uri, std::string(node_uri_prefix) + id}});
  add_subject_key_id(x509.get());
  add_authority_key_id(x509.get(), ca.native_handle());
  return signed_through(x509.get(), signer, ca_key);
}

identity::Certificate X509Certificates::self_signed(const Signer& signer, const Secret& key, const std::string& subject, const std::vector<AltName>& names,
                                                    uint64_t serial, const Validity& validity) const {
  required_x509_signature(signer);
  auto x509 = unsigned_certificate(serial, validity, subject, signer.public_key(key));
  if (X509_set_issuer_name(x509.get(), X509_get_subject_name(x509.get())) != 1) throw std::runtime_error("cannot make a certificate");
  add_extension(x509.get(), NID_basic_constraints, "critical,CA:FALSE");
  add_extension(x509.get(), NID_key_usage, "critical,digitalSignature");
  add_extension(x509.get(), NID_ext_key_usage, "serverAuth");
  if (!names.empty()) add_alt_names(x509.get(), names);
  add_subject_key_id(x509.get());
  return signed_through(x509.get(), signer, key);
}

identity::Certificate X509Certificates::issue_listener(const Signer& signer, const Secret& ca_key, const identity::Certificate& ca,
                                                       std::span<const uint8_t> public_key, const std::string& subject, const std::vector<AltName>& names,
                                                       uint64_t serial, const Validity& validity) const {
  required_x509_signature(signer);
  // Serial zero would make its revocation (node zero, serial zero) one that is refused.
  if (serial == 0) throw std::invalid_argument("a listener's certificate needs a serial other than zero");
  if (names.empty()) throw std::invalid_argument("a listener's certificate needs a name to be checked against");
  if (!ca.is_ca()) throw std::invalid_argument("not a CA's certificate");
  if (signer.public_key(ca_key) != ca.public_key()) throw std::invalid_argument("the key is not the CA certificate's");
  auto x509 = unsigned_certificate(serial, validity, subject, public_key);
  if (X509_set_issuer_name(x509.get(), X509_get_subject_name(ca.native_handle())) != 1) throw std::runtime_error("cannot make a listener's certificate");
  add_extension(x509.get(), NID_basic_constraints, "critical,CA:FALSE");
  add_extension(x509.get(), NID_key_usage, "critical,digitalSignature");
  add_extension(x509.get(), NID_ext_key_usage, "serverAuth");
  add_alt_names(x509.get(), names);
  add_subject_key_id(x509.get());
  add_authority_key_id(x509.get(), ca.native_handle());
  return signed_through(x509.get(), signer, ca_key);
}

identity::Revocation X509Certificates::revoke(const Signer& signer, const Secret& ca_key, const identity::NodeId& node, uint64_t serial, uint64_t now_unix_ms,
                                              std::string reason) const {
  if (node == identity::NodeId() && serial == 0) throw std::invalid_argument("a listener's revocation names its serial");
  identity::Revocation out{node, serial, now_unix_ms, std::move(reason), {}};
  out.signature = signer.sign(ca_key, unsigned_revocation(out));
  return out;
}

std::string X509Certificates::check_node(const Verifier& verifier, const identity::Certificate& node, const identity::Certificate& ca,
                                         uint64_t now_unix_ms) const {
  const int nid = x509_signature(verifier.id());
  if (nid == NID_undef) return "the verifier's algorithm has no X.509 identifier here";
  // One algorithm for the cluster: the CA's key signs its certificates and revocations, and the
  // node's signs its handshakes, each checked by this verifier.
  const auto scheme = scheme_of(verifier.id(), true);
  if (!key_is(scheme, ca)) return "the CA's key is not the verifier's algorithm";
  if (!key_is(scheme, node)) return "the certificate's key is not the verifier's algorithm";
  try {
    if (node.is_ca()) return "a CA's certificate is no node's";
    if (!node.node_id()) return "the certificate names no node";
    if (*node.node_id() == identity::NodeId()) return "the certificate names node zero, which is no node";
    if (X509_check_issued(ca.native_handle(), node.native_handle()) != X509_V_OK || !signature_holds(verifier, nid, node, ca.public_key()))
      return "the certificate was not issued by this cluster's CA";
    if (now_unix_ms < node.not_before_unix_ms()) return "the certificate is not valid yet";
    if (now_unix_ms > node.not_after_unix_ms()) return "the certificate has expired";
  } catch (const std::runtime_error& error) {
    return error.what();
  }
  return {};
}

bool X509Certificates::verify_revocation(const Verifier& verifier, const identity::Revocation& revocation, const identity::Certificate& ca) const noexcept {
  try {
    if (x509_signature(verifier.id()) == NID_undef || !key_is(scheme_of(verifier.id(), true), ca)) return false;
    return verifier.verify(ca.public_key(), unsigned_revocation(revocation), revocation.signature);
  } catch (...) {
    ERR_clear_error();
    return false;
  }
}

}  // namespace dannan::crypto::openssl
