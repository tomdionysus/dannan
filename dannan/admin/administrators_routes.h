//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The administrators of the cluster over HTTP (0.16.0; TODO/2026-12-26-cluster-design.md, 3.8): listed, added, edited and
/// removed on any node, each route at `<service>:admin`.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/cluster_administrators.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/membership/node_record.h"
#include "dannan/status/log.h"

namespace dannan::admin {

/// The administrators' routes' settings, each with a default.
struct DANNAN_API AdministratorsRoutesOptions {
  /// What hashing a new password costs. The same as SignOnOptions::unknown_cost, or timing tells an administrator's
  /// username from an unknown one.
  crypto::PasswordCost cost;
  /// The longest password taken: the same as SignOnOptions::password_bytes, or it could not sign in.
  size_t password_bytes = 1024;
  /// Refuse to add or edit over a listener without TLS, loopback apart. Without it a password taken, or a token shown,
  /// over one is warned of in the log.
  bool refuse_plain = false;
  /// How long the store may take over a change.
  std::chrono::milliseconds deadline{10000};
  /// Step-up for the three routes that change something, as RouteOptions::acr_values.
  std::vector<std::string> acr_values;
  /// Step-up for them, as RouteOptions::max_age.
  std::optional<std::chrono::seconds> max_age;
};

/// The administrators' routes. The constructor adds them to `api`, before the Api is installed:
///
/// - `GET /api/v1/administrators`: `items`, in the order of their ids, all of them (`next` is null); `read` and `behind`,
///   how far this node knows them; `unreadable`, the ids of records this version cannot read; `settings`, what became of
///   this node's own; `break_glass`, the nodes on which a setting signs somebody in.
/// - `POST /api/v1/administrators`: `kind` ("user" or "token"), `subject`, `scopes`, and optionally `name`; a user has
///   `username` and `password` too. 201 with the administrator; a token's answer has `token`, its text, which is
///   never shown again.
/// - `GET /api/v1/administrators/{id}`: one, with its ETag.
/// - `PATCH /api/v1/administrators/{id}`: any of `password`, `subject`, `name` (null: none) and `scopes`.
/// - `DELETE /api/v1/administrators/{id}`: for good, with the settings of its name on every node. One already removed is 204.
///
/// PATCH and DELETE take `If-Held` with an item's `etag`. A change says what holds it as Call::respond_spread does. When this
/// node could not yet read the change back, the answer is its `id` and `in_force_here` false, a new token's `token` beside
/// them, and no more.
///
/// No answer holds a password's stored form or a token's hash, and no error says what a password's field held.
///
/// Thread-safe. Every collaborator outlives the routes, and the routes outlive every request and every hash posted: the root
/// drains `hashing` first. As many passwords are hashed at once as `hashing` has threads.
class DANNAN_API AdministratorsRoutes {
 public:
  /// The nodes whose adverts tell of break-glass: Nodes::roster(). Called on any thread.
  using Roster = std::function<std::vector<membership::NodeRecord>()>;

  /// Adds the routes to `api`.
  /// @param options the settings.
  /// @param api where the routes are added.
  /// @param administrators the cluster's administrators on this node.
  /// @param roster the nodes that may tell of break-glass.
  /// @param password_hash Argon2id.
  /// @param sha3_256 SHA3-256.
  /// @param entropy where a new token is drawn from; safe from any thread.
  /// @param hashing where passwords are hashed: workers, not an io thread.
  /// @param logger where a password or token over a listener without TLS is warned of.
  /// @throws std::invalid_argument for a hash that is not SHA3-256, no `roster`, or `password_bytes` of 0; and as Api::add.
  AdministratorsRoutes(AdministratorsRoutesOptions options, Api& api, ClusterAdministrators& administrators, Roster roster,
                       const crypto::PasswordHash& password_hash, const crypto::Hash& sha3_256, crypto::Entropy& entropy, boost::asio::any_io_executor hashing,
                       status::ScopedLogger logger);
  AdministratorsRoutes(const AdministratorsRoutes&) = delete;
  AdministratorsRoutes& operator=(const AdministratorsRoutes&) = delete;

 private:
  using Changed = contract::Outcome<AdministratorChanged>;

  void list(const std::shared_ptr<Call>& call) const;
  void one(const std::shared_ptr<Call>& call) const;
  void add(const std::shared_ptr<Call>& call);
  void edit(const std::shared_ptr<Call>& call);
  void remove(const std::shared_ptr<Call>& call);

  // False, and answered, where a change is refused for want of TLS.
  bool admit_plain(Call& call) const;
  void warn_plain(const Call& call, const std::string& what) const;
  // The password as a Secret, its text in `body` wiped; nothing, and answered, when it cannot be one.
  std::optional<crypto::Secret> password_in(Call& call, json::object& body) const;
  // Hashes on the hashing executor and runs `then` there with the stored form; answers 500 where it cannot.
  void hash(const std::shared_ptr<Call>& call, crypto::Secret password, std::function<void(std::string stored)> then);
  void put(const std::shared_ptr<Call>& call, Administrator who, std::string token);
  void change(const std::shared_ptr<Call>& call, std::string key, std::string version, AdministratorEdit edit);
  void answer(Call& call, const Changed& out, http::Status made, const std::string& token) const;
  void refuse(Call& call, const Changed& out) const;

  const AdministratorsRoutesOptions _options;
  const std::string _service;
  ClusterAdministrators& _administrators;
  const Roster _roster;
  const crypto::PasswordHash& _password_hash;
  const crypto::Hash& _sha3_256;
  crypto::Entropy& _entropy;
  const boost::asio::any_io_executor _hashing;
  const status::ScopedLogger _logger;
};

}  // namespace dannan::admin
