//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/sign_on.h"

#include <boost/asio/post.hpp>
#include <utility>

// The stub the tests are first seen red on: it compiles, and does nothing right.

namespace dannan::admin {

std::vector<User> users_from(const YAML::Node&) { return {}; }

std::string make_user(const crypto::PasswordHash&, const crypto::Secret&, const crypto::PasswordCost&, const std::string&, const std::optional<std::string>&,
                      const std::optional<std::string>&, const std::vector<std::string>&) {
  return {};
}

PasswordSignOn::PasswordSignOn(SignOnOptions options, UserStore& store, const crypto::PasswordHash& argon2id, const crypto::Hash& sha3_256,
                               crypto::Entropy& entropy, const contract::TimeSource& time, const contract::WallClock& wall,
                               boost::asio::any_io_executor hashing, status::ScopedLogger logger)
    : _options(std::move(options)),
      _store(store),
      _password_hash(argon2id),
      _hash(sha3_256),
      _entropy(entropy),
      _time(time),
      _wall(wall),
      _hashing(std::move(hashing)),
      _logger(std::move(logger)) {}

void PasswordSignOn::add_routes(Api&) {}

void PasswordSignOn::reload() {}

void PasswordSignOn::sign_on(std::string, crypto::Secret, SignOnFrom, boost::asio::any_io_executor executor, std::function<void(SignedOn)> done) {
  boost::asio::post(executor, [done = std::move(done)]() mutable { done(SignedOn{}); });
}

bool PasswordSignOn::sign_out(std::string_view) { return false; }

size_t PasswordSignOn::session_count() const { return 0; }

void PasswordSignOn::verify(std::string, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  boost::asio::post(executor, [done = std::move(done)]() mutable { done(Verdict{}); });
}

FirstOf::FirstOf(std::vector<Entry> entries) : _entries(std::move(entries)) {}

void FirstOf::verify(std::string, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  boost::asio::post(executor, [done = std::move(done)]() mutable { done(Verdict{}); });
}

}  // namespace dannan::admin
