//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/admin/sign_on.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/ports.h"
#include "dannan/identity/argon2.h"
#include "dannan/identity/password.h"

namespace dannan::test {

// The cost the fakes' forms are made at unless a test says another: the sign-on's default floor, so a
// form made at it is not warned of.
inline constexpr crypto::PasswordCost form_cost{19456, 2, 1};

// A password as the sign-on takes it.
inline crypto::Secret secret_of(std::string_view text) {
  return crypto::Secret(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

// The users a test holds: the ConfiguredUsers fake.
struct HeldUsers final : admin::ConfiguredUsers {
  std::vector<admin::User> held;
  bool broken = false;
  int reads = 0;
  std::vector<admin::User> users() override {
    ++reads;
    if (broken) throw std::runtime_error("the configuration could not be read");
    return held;
  }
};

// Argon2id's stored form and none of its cost: the form is a PHC string, read as a real one is, whose
// tag is the password's SHA3-256 under a salt of zeros. So a form's costs, an unreadable form and a
// form past the ceiling all come out as the real adapter's do, and a test counts what was spent.
// Thread-safe once its settings are made.
class FormHash final : public crypto::PasswordHash {
 public:
  // What id() answers: a test sets another to be refused.
  crypto::AlgorithmId named = crypto::algorithm::argon2id;
  // The ceiling a stored form is held to.
  identity::Argon2Limits limits;
  // Called as each verify() begins, on its thread: a test holds a hash there.
  std::function<void()> entering;
  // The cost hash() was last given.
  mutable crypto::PasswordCost made;

  // Calls to hash().
  size_t hashes() const noexcept { return _hashes.load(); }
  // Calls to verify().
  size_t checks() const noexcept { return _checks.load(); }
  // The verify() calls that went as far as the computation: what a sign-on costs.
  size_t spent() const noexcept { return _spent.load(); }

  crypto::AlgorithmId id() const noexcept override { return named; }

  std::string hash(const crypto::Secret& password, const crypto::PasswordCost& cost) const override {
    _hashes.fetch_add(1);
    made = cost;
    identity::PasswordHash form;
    form.costs.memory_kib = cost.memory_kib;
    form.costs.iterations = cost.iterations;
    form.costs.lanes = cost.lanes;
    const auto tag = _sha3.digest(password.reveal());
    std::copy_n(tag.begin(), form.hash.size(), form.hash.begin());
    return identity::to_phc(form);
  }

  crypto::PasswordCheck verify(const crypto::Secret& password, std::string_view stored) const noexcept override {
    _checks.fetch_add(1);
    if (entering) entering();
    crypto::PasswordCheck check;
    const auto form = identity::from_phc(stored, identity::Argon2Limits::none());
    if (!form) {
      check.verdict = crypto::PasswordVerdict::unreadable;
      return check;
    }
    check.stored.memory_kib = form->costs.memory_kib;
    check.stored.iterations = form->costs.iterations;
    check.stored.lanes = form->costs.lanes;
    if (!limits.admit(form->costs)) {
      check.verdict = crypto::PasswordVerdict::past_limits;
      return check;
    }
    _spent.fetch_add(1);
    const auto tag = _sha3.digest(password.reveal());
    check.verdict = std::equal(form->hash.begin(), form->hash.end(), tag.begin()) ? crypto::PasswordVerdict::matches : crypto::PasswordVerdict::differs;
    return check;
  }

  crypto::Secret derive(const crypto::Secret&, std::span<const uint8_t>, const crypto::PasswordCost&, size_t) const override {
    throw std::logic_error("the sign-on derives no key");
  }

 private:
  const crypto::openssl::EvpHash _sha3{crypto::algorithm::sha3_256};
  mutable std::atomic<size_t> _hashes{0};
  mutable std::atomic<size_t> _checks{0};
  mutable std::atomic<size_t> _spent{0};
};

}  // namespace dannan::test
