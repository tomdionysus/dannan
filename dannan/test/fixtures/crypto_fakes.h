//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The crypto fakes (TODO/2026-12-06-crypto-ports.md, "Adapters"). A SeededEntropy makes every key
// and nonce a test draws the same on every run; a Counting wrapper answers exactly as the port it
// wraps and counts the operations it was asked for (not id() and the sizes), so a test can see
// that a component used the port it was given. The real algorithms stay the OpenSSL adapters:
// nothing here is cryptography.

#include <atomic>
#include <cstdint>
#include <memory>
#include <random>

#include "dannan/contract/thread_safety.h"
#include "dannan/crypto/ports.h"

namespace dannan::test {

// Not random at all: the same bytes for the same seed, in the same order. Thread-safe, as the
// port is; which thread draws which bytes is then up to the scheduler.
class SeededEntropy final : public crypto::Entropy {
 public:
  explicit SeededEntropy(uint64_t seed) : _engine(seed) {}
  void fill(std::span<uint8_t> out) override {
    contract::Lock lock(_mutex);
    for (auto& byte : out) byte = static_cast<uint8_t>(_engine());
  }

 private:
  contract::Mutex _mutex;
  std::mt19937_64 _engine DANNAN_GUARDED_BY(_mutex);
};

// What every counting wrapper shares: the count, safe from any thread.
class Counted {
 public:
  size_t calls() const noexcept { return _calls.load(); }

 protected:
  void count() const noexcept { _calls.fetch_add(1); }

 private:
  mutable std::atomic<size_t> _calls{0};
};

class CountingEntropy final : public crypto::Entropy, public Counted {
 public:
  explicit CountingEntropy(crypto::Entropy& inner) : _inner(inner) {}
  void fill(std::span<uint8_t> out) override {
    count();
    _inner.fill(out);
  }

 private:
  crypto::Entropy& _inner;
};

// begin() counts once; the state it returns is the inner hash's own.
class CountingHash final : public crypto::Hash, public Counted {
 public:
  explicit CountingHash(const crypto::Hash& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t size() const noexcept override { return _inner.size(); }
  crypto::Bytes digest(std::span<const uint8_t> data) const override {
    count();
    return _inner.digest(data);
  }
  std::unique_ptr<crypto::HashState> begin() const override {
    count();
    return _inner.begin();
  }

 private:
  const crypto::Hash& _inner;
};

class CountingMac final : public crypto::Mac, public Counted {
 public:
  explicit CountingMac(const crypto::Mac& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t size() const noexcept override { return _inner.size(); }
  crypto::Bytes compute(std::span<const uint8_t> key, std::span<const uint8_t> data) const override {
    count();
    return _inner.compute(key, data);
  }
  bool verify(std::span<const uint8_t> key, std::span<const uint8_t> data, std::span<const uint8_t> tag) const noexcept override {
    count();
    return _inner.verify(key, data, tag);
  }

 private:
  const crypto::Mac& _inner;
};

class CountingKdf final : public crypto::Kdf, public Counted {
 public:
  explicit CountingKdf(const crypto::Kdf& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  crypto::Secret derive(std::span<const uint8_t> ikm, std::span<const uint8_t> salt, std::span<const uint8_t> info, size_t length) const override {
    count();
    return _inner.derive(ikm, salt, info, length);
  }

 private:
  const crypto::Kdf& _inner;
};

class CountingAead final : public crypto::Aead, public Counted {
 public:
  explicit CountingAead(const crypto::Aead& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t key_size() const noexcept override { return _inner.key_size(); }
  size_t nonce_size() const noexcept override { return _inner.nonce_size(); }
  size_t tag_size() const noexcept override { return _inner.tag_size(); }
  crypto::Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext,
                     std::span<const uint8_t> aad) const override {
    count();
    return _inner.seal(key, nonce, plaintext, aad);
  }
  std::optional<crypto::Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const override {
    count();
    return _inner.open(key, nonce, sealed, aad);
  }
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override {
    count();
    _inner.seal_into(key, nonce, in, out, aad, tag);
  }
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override {
    count();
    return _inner.open_into(key, nonce, tag, in, out, aad);
  }

 private:
  const crypto::Aead& _inner;
};

class CountingKem final : public crypto::Kem, public Counted {
 public:
  explicit CountingKem(const crypto::Kem& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t seed_size() const noexcept override { return _inner.seed_size(); }
  crypto::KemKeyPair generate() const override {
    count();
    return _inner.generate();
  }
  crypto::KemKeyPair derive(const crypto::Secret& seed) const override {
    count();
    return _inner.derive(seed);
  }
  std::optional<crypto::Encapsulated> encapsulate(std::span<const uint8_t> public_key) const override {
    count();
    return _inner.encapsulate(public_key);
  }
  std::optional<crypto::Secret> decapsulate(const crypto::Secret& private_key, std::span<const uint8_t> ciphertext) const override {
    count();
    return _inner.decapsulate(private_key, ciphertext);
  }

 private:
  const crypto::Kem& _inner;
};

class CountingSigner final : public crypto::Signer, public Counted {
 public:
  explicit CountingSigner(const crypto::Signer& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  size_t seed_size() const noexcept override { return _inner.seed_size(); }
  crypto::Secret generate() const override {
    count();
    return _inner.generate();
  }
  crypto::Secret derive(const crypto::Secret& seed) const override {
    count();
    return _inner.derive(seed);
  }
  crypto::Bytes public_key(const crypto::Secret& private_key) const override {
    count();
    return _inner.public_key(private_key);
  }
  crypto::Bytes sign(const crypto::Secret& private_key, std::span<const uint8_t> message) const override {
    count();
    return _inner.sign(private_key, message);
  }

 private:
  const crypto::Signer& _inner;
};

class CountingVerifier final : public crypto::Verifier, public Counted {
 public:
  explicit CountingVerifier(const crypto::Verifier& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  bool verify(std::span<const uint8_t> public_key, std::span<const uint8_t> message, std::span<const uint8_t> signature) const noexcept override {
    count();
    return _inner.verify(public_key, message, signature);
  }

 private:
  const crypto::Verifier& _inner;
};

class CountingPasswordHash final : public crypto::PasswordHash, public Counted {
 public:
  explicit CountingPasswordHash(const crypto::PasswordHash& inner) : _inner(inner) {}
  crypto::AlgorithmId id() const noexcept override { return _inner.id(); }
  std::string hash(const crypto::Secret& password, const crypto::PasswordCost& cost) const override {
    count();
    return _inner.hash(password, cost);
  }
  crypto::PasswordCheck verify(const crypto::Secret& password, std::string_view stored) const noexcept override {
    count();
    return _inner.verify(password, stored);
  }
  crypto::Secret derive(const crypto::Secret& password, std::span<const uint8_t> salt, const crypto::PasswordCost& cost, size_t length) const override {
    count();
    return _inner.derive(password, salt, cost, length);
  }

 private:
  const crypto::PasswordHash& _inner;
};

}  // namespace dannan::test
