//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The admin kit's password sign-on (0.16.0; TODO/2026-12-23-admin-password-sign-on.md): the one password
/// sign-on for a service's standalone admin page. A person posts a username and a password to one open route;
/// a right pair answers a session token, `dss_` and 32 random bytes as unpadded base64url, sent once, of
/// which the node keeps only the SHA3-256. The page then sends it as a bearer credential, as the console
/// sends Lugh's and a script a configured token, and PasswordSignOn is the Verifier that resolves it. Users
/// are configured, under `admin.users` as `[{username, argon2id, scopes, subject, name}]`: Dannan keeps no
/// user and has no write path. FirstOf puts several verifiers behind the one an Api takes. `dannan-admin
/// user` makes a user's line.

#include <yaml-cpp/yaml.h>

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/status/log.h"

namespace dannan::admin {

/// What every session token begins with: how a verifier tells one from a credential of another kind.
inline constexpr std::string_view session_prefix = "dss_";
/// The acr a session carries: a password was checked, one factor, not phishing-resistant.
inline constexpr std::string_view password_acr = "urn:dannan:acr:password";

/// One configured user, as the node keeps it.
struct DANNAN_API User {
  /// What is typed: exact bytes, 1 to 256 of them.
  std::string username;
  /// Who it names: stable, opaque; the username when not given.
  std::string subject;
  /// A name to show; none when not given.
  std::optional<std::string> name;
  /// The password's stored form: an Argon2id PHC string. A secret, never logged.
  std::string stored;
  /// The scopes a session of this user holds.
  std::vector<std::string> scopes;
};

/// Where the configured users come from: a port (the 0.16.0 design's IoC section), as TokenStore is. The
/// root's adapter reads the node's configuration, `admin.users`, with users_from(); a test's fake holds a
/// list. They are this node's own: the administrators a cluster shares are in a UserStore (user_store.h).
class DANNAN_API ConfiguredUsers {
 public:
  virtual ~ConfiguredUsers() = default;
  /// The users now. Called at construction and at each reload(), on the caller's thread; may wait on the
  /// configuration it reads.
  /// @throws whatever its source does when it cannot be read; the sign-on then keeps the users it had.
  virtual std::vector<User> users() = 0;
};

/// The users under a configuration's `admin.users`: `[{username, argon2id, scopes, subject, name}]`, where
/// `subject` and `name` may be left out.
/// @param node the node at `admin.users`; none or null is no users.
/// @return the users, a subject left out set to the username.
/// @throws std::invalid_argument naming the entry, never its stored form, for one that is not a map, has a
///   key that is not one of those, lacks a username, an argon2id or scopes, has a username longer than 256
///   bytes or one an earlier entry has. A stored form is not read here: PasswordSignOn warns of one it
///   cannot use, so a mistyped form costs one user and not the node's start.
DANNAN_API std::vector<User> users_from(const YAML::Node& node);

/// A user's configuration line: `- {username: ..., argon2id: "...", scopes: [...]}`, to put under
/// `admin.users`. The line holds the password's stored form, which is a secret.
///
/// Waits on the CPU and the memory `cost` names; takes no lock.
/// @param argon2id the password hash: Argon2id.
/// @param password the password, of any length.
/// @param cost what the hash costs; the same as SignOnOptions::unknown_cost, or timing tells a configured
///   name from another.
/// @param username what is typed, 1 to 256 bytes.
/// @param subject who it names; none: the username.
/// @param name a name to show.
/// @param scopes the scopes a session of this user holds.
/// @throws std::invalid_argument for a username that is empty or longer than 256 bytes, an empty subject or
///   a password hash that is not Argon2id; whatever the hash throws for a cost it does not take.
DANNAN_API std::string make_user(const crypto::PasswordHash& argon2id, const crypto::Secret& password, const crypto::PasswordCost& cost,
                                 const std::string& username, const std::optional<std::string>& subject, const std::optional<std::string>& name,
                                 const std::vector<std::string>& scopes);

/// The sign-on's bounds. Each is a setting with a default, and none refuses what cannot be set.
struct DANNAN_API SignOnOptions {
  /// The route: POST signs on, DELETE signs out. The contract's name for it (Tir Admin's admin-api.md).
  std::string path = "/session";
  /// The route's deadline; none: ApiOptions::deadline. A sign-on may wait for `waiting` hashes before its own.
  std::optional<std::chrono::milliseconds> deadline;
  /// The most body the route reads: past it, 413.
  uint64_t body_bytes = 4096;
  /// The longest password taken, in bytes: a longer one is refused unhashed (400).
  size_t password_bytes = 1024;
  /// The longest username taken, in bytes: a longer one is refused unhashed (400).
  size_t username_bytes = 256;
  /// Passwords hashed at once, on the hashing executor: the memory spent is this times the cost. At least 1.
  size_t hashing = 1;
  /// Sign-ons that may wait for a hash: past it, 503 `busy`.
  size_t waiting = 16;
  /// Sessions held in all: past it, the oldest of the user signing on ends, or the oldest of all when that
  /// user has none. At least 1.
  size_t sessions = 1024;
  /// Sessions one user holds: past it, that user's oldest ends. At least 1.
  size_t sessions_per_user = 16;
  /// How long a session lasts from its sign-on, on the time source. More than 0.
  std::chrono::seconds lifetime{12 * 60 * 60};
  /// How long a session lasts unused, on the time source; 0: no such bound.
  std::chrono::seconds idle{30 * 60};
  /// The addresses whose failures are counted, and as many usernames that are not configured: when a table
  /// is full, the entry whose back-off ends soonest goes. 0: neither is counted.
  size_t tracked = 4096;
  /// The back-off after a first failure; it doubles with each failure in a row, to its ceiling.
  std::chrono::milliseconds backoff_first{1000};
  /// The most an address waits (an IPv6 address is counted by its /64); 0: addresses are not counted.
  std::chrono::milliseconds backoff_address_ceiling{5 * 60 * 1000};
  /// The most a username waits, whatever the address: what anyone who can reach the listener can delay a
  /// named user by, each try; 0: usernames are not counted.
  std::chrono::milliseconds backoff_user_ceiling{30 * 1000};
  /// The Retry-After of a 503 `busy`.
  std::chrono::seconds busy_retry{1};
  /// Refuse (400) a sign-on over a listener without TLS, loopback excepted. Off: it is allowed, with a
  /// WARN for each.
  bool refuse_plain = false;
  /// A stored form made below this memory or these passes is still taken, with a WARN at each load naming
  /// the user. The default is the lowest OWASP lists. Lanes are not compared.
  crypto::PasswordCost cost_floor{19456, 2, 1};
  /// The ceiling the PasswordHash given holds a stored form to, said here so that a load can warn of a form
  /// past it without spending a hash. It refuses nothing: the PasswordHash does. The default is the
  /// Argon2id adapter's own.
  crypto::PasswordCost stored_ceiling{2u * 1024 * 1024, 64, 64};
  /// The cost of the form a username that is not configured is checked against, made once at construction,
  /// so that an unknown user spends what a configured one does. Set it to the cost the users' forms were
  /// made at.
  crypto::PasswordCost unknown_cost;
};

/// Where a sign-on came from.
struct DANNAN_API SignOnFrom {
  /// The client's address, as text: what its failures are counted under, and what the log names.
  std::string address;
  /// Whether it came over a listener without TLS.
  bool plain = false;
  /// Whether the client is this host: a plain sign-on from loopback is neither warned of nor refused.
  bool loopback = false;
};

/// What a sign-on came to.
struct DANNAN_API SignedOn {
  /// The outcomes.
  enum class Kind : uint8_t {
    signed_on,      ///< The pair was right: `token`, `expires_unix_ms` and `principal` are set.
    unauthorized,   ///< A wrong password or an unknown user, told apart by nothing.
    rate_limited,   ///< A back-off is running; nothing was hashed. `retry_after` says how long.
    busy,           ///< The hashing queue is full; nothing was hashed. `retry_after` says how long.
    refused_plain,  ///< It came over a listener without TLS and SignOnOptions::refuse_plain is set.
    invalid,        ///< An empty username, or a username or password past its bound; nothing was hashed or counted.
  };
  /// What it came to.
  Kind kind = Kind::unauthorized;
  /// The session's token, given this once. A secret.
  std::string token;
  /// When the session ends, by the wall clock now.
  uint64_t expires_unix_ms = 0;
  /// Who signed on, with the session's acr and auth_time.
  Principal principal;
  /// How long to wait before another try.
  std::chrono::seconds retry_after{0};
};

/// The password sign-on: the Verifier that resolves session tokens, and the routes that give and end them.
///
/// Sessions live in the memory of the node that gave them: another node, or this one after a restart,
/// answers such a token unresolved (401), and the page signs on again. Lifetimes, idleness and back-off all
/// count on the TimeSource, so a step of the wall clock neither stretches nor cuts them; the WallClock gives
/// only the figures shown.
///
/// A password is held in a crypto::Secret from the parsed body to the hash and is never logged, never in an
/// error's sentence and never in an answer. The route wipes the body's buffer and the parsed password once
/// read; the HTTP core's read buffer and the JSON parser's own copies are not the kit's to wipe.
///
/// Thread-safe. It holds references to what it was given, which outlive it; it must itself outlive the Api
/// its routes were added to and every hash it has posted, so its root stops or drains the hashing executor
/// before destroying it. One lock, `_mutex`, never held across a hash, a log line or a completion.
///
/// @code
/// admin::PasswordSignOn sign_on({}, users, argon2id, sha3_256, entropy, time, wall, workers.get_executor(), context.logger("admin.sign-on"));
/// admin::FirstOf verifier({{sign_on, std::string(admin::session_prefix)}, {tokens, {}}, {lugh, {}}});
/// admin::Api api(options, verifier, time, wall, executor, context.logger("admin"));
/// sign_on.add_routes(api);
/// @endcode
class DANNAN_API PasswordSignOn final : public Verifier {
 public:
  /// Reads the users once, warning of each stored form it cannot use or that is below the floor, and makes
  /// the form an unknown user is checked against: one hash at SignOnOptions::unknown_cost, on the caller's
  /// thread.
  /// @param options the bounds.
  /// @param store where the users come from.
  /// @param argon2id the password hash: Argon2id.
  /// @param sha3_256 the hash session tokens are kept under: SHA3-256.
  /// @param entropy where session tokens are drawn from.
  /// @param time what sessions and back-off count on.
  /// @param wall the time of day, for the figures an answer shows.
  /// @param hashing the executor every password is hashed on, never the caller's: workers, not an io thread.
  /// @param logger where it logs.
  /// @throws std::invalid_argument for a hash that is not SHA3-256, a password hash that is not Argon2id, a
  ///   path not starting with '/', `hashing`, `sessions` or `sessions_per_user` of 0, a `lifetime` not above
  ///   0, or users reload() refuses; whatever the store throws.
  PasswordSignOn(SignOnOptions options, ConfiguredUsers& store, const crypto::PasswordHash& argon2id, const crypto::Hash& sha3_256, crypto::Entropy& entropy,
                 const contract::TimeSource& time, const contract::WallClock& wall, boost::asio::any_io_executor hashing, status::ScopedLogger logger);

  /// Adds `POST <path>` and `DELETE <path>` to `api`, both open; call it before Api::install. Every answer
  /// is `no-store` and carries the Api's CORS fields, so only the configured origins are answered.
  ///
  /// POST takes `{"username", "password"}` as `application/json` only, and answers 200 `{"token",
  /// "token_type": "Bearer", "expires_unix_ms", "subject", "name", "scopes"}`; 401 `unauthorized` for a wrong
  /// password and an unknown user alike; 400 `invalid` for a body that is not that object or not that type;
  /// 413 `invalid` past the body's bound; 429 `rate_limited` with Retry-After while a back-off runs; 503
  /// `busy` with Retry-After when the hashing queue is full. DELETE ends the session its bearer names and
  /// answers 204 whether or not it named one.
  /// @param api the Api the routes are added to; it must not outlive this.
  void add_routes(Api& api);

  /// Reads the users again (the configuration's reload). A user's back-off is kept; the sessions of a user
  /// who is gone, or whose stored form, scopes or subject changed, end. Warns as the constructor does.
  /// Waits on the store, on the caller's thread; hashes nothing.
  /// @throws std::invalid_argument for a username that is empty, longer than 256 bytes or given twice;
  ///   whatever the store throws. The users and sessions held are then unchanged.
  void reload();

  /// Signs on without HTTP: what the route calls once it has read its body, and what a host with a front
  /// end of its own calls.
  ///
  /// `done` is posted to `executor`, never called inline, once: at once when nothing is hashed (a back-off,
  /// a full queue, a refusal), else after the hash, which runs on the hashing executor behind at most
  /// SignOnOptions::waiting others. Waits on nothing itself; thread-safe.
  /// @param username what was typed.
  /// @param password the password; wiped once hashed.
  /// @param from where it came from.
  /// @param executor where `done` is posted.
  /// @param done told what it came to.
  void sign_on(std::string username, crypto::Secret password, SignOnFrom from, boost::asio::any_io_executor executor, std::function<void(SignedOn)> done);

  /// Ends the session `token` names, if it names one. Waits on nothing; thread-safe.
  /// @return whether it named a session.
  bool sign_out(std::string_view token);

  /// The sessions held now, ended ones not yet swept included. Thread-safe.
  size_t session_count() const;

  /// Resolves a session token: its user's subject, name and scopes, `urn:dannan:acr:password`, the
  /// auth_time (the wall clock now less the time since the password was checked) and the expiry (the wall
  /// clock now plus what is left of the lifetime). A credential that does not begin with `dss_` is
  /// unresolved before any digest is taken; so is a session this node does not hold, or one past its
  /// lifetime or its idle bound. A use moves the idle bound on. Never fails. The verdict is posted to
  /// `executor`; waits on nothing; thread-safe.
  void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) override;

 private:
  struct Backoff {
    uint32_t failures = 0;
    contract::TimePoint until{};
  };
  struct Known {
    User user;
    Backoff backoff;
  };
  struct Session {
    crypto::Bytes digest;
    std::string username;
    Principal principal;
    contract::TimePoint signed_on;
    contract::TimePoint used;
  };
  struct Attempt;
  struct Post;

  // False when a plain sign-on is refused; warns of one either way.
  bool admit_plain(const SignOnFrom& from) const;
  void attempt(std::string username, crypto::Secret password, std::string address, boost::asio::any_io_executor executor, std::function<void(SignedOn)> done);
  // On the hashing executor.
  void hash(std::shared_ptr<Attempt> job);
  void finish(std::shared_ptr<Attempt> job, const crypto::PasswordCheck& check);
  Known* find_user(const std::string& username) DANNAN_REQUIRES(_mutex);
  bool ended(const Session& session, contract::TimePoint now) const;
  SignedOn open_session(const Known& known, contract::TimePoint now, uint64_t wall) DANNAN_REQUIRES(_mutex);
  void failed(Backoff& backoff, std::chrono::milliseconds ceiling, contract::TimePoint now) const;
  void failed_in(std::map<std::string, Backoff>& table, const std::string& key, std::chrono::milliseconds ceiling, contract::TimePoint now) const;
  // The routes.
  void receive(std::shared_ptr<Call> call, const std::string& realm);
  void read(std::shared_ptr<Post> post);
  void parse(std::shared_ptr<Post> post);
  void reply(const Post& post, const SignedOn& result) const;
  void end(const std::shared_ptr<Call>& call);

  const SignOnOptions _options;
  ConfiguredUsers& _store;
  const crypto::PasswordHash& _password_hash;
  const crypto::Hash& _hash;
  crypto::Entropy& _entropy;
  const contract::TimeSource& _time;
  const contract::WallClock& _wall;
  const boost::asio::any_io_executor _hashing;
  const status::ScopedLogger _logger;
  // What an unknown user is checked against; set by the constructor and never again.
  std::string _decoy;
  mutable contract::Mutex _mutex;
  std::vector<Known> _users DANNAN_GUARDED_BY(_mutex);
  // In the order they signed on, the oldest first.
  std::vector<Session> _sessions DANNAN_GUARDED_BY(_mutex);
  std::map<std::string, Backoff> _addresses DANNAN_GUARDED_BY(_mutex);
  std::map<std::string, Backoff> _unknown DANNAN_GUARDED_BY(_mutex);
  std::deque<std::shared_ptr<Attempt>> _waiting DANNAN_GUARDED_BY(_mutex);
  size_t _running DANNAN_GUARDED_BY(_mutex) = 0;
};

/// Several verifiers behind the one an Api takes: sessions, Lugh's tokens and configured tokens at once.
///
/// A credential that begins with a prefix an entry owns goes to that entry's verifier alone, and its answer
/// is the answer: a session token is never shown to a verifier that calls out, and one this node does not
/// hold is unresolved without anyone else being asked. Any other credential goes to the entries that own no
/// prefix, in order: the first that resolves answers; if none resolves and any failed, the answer is failed
/// (503, never 401); if none did either, unresolved.
///
/// It holds references: the root that built the verifiers keeps them, and they outlive it. Thread-safe as
/// the verifiers are; it keeps no state of its own between calls.
class DANNAN_API FirstOf final : public Verifier {
 public:
  /// One verifier and the prefix it owns.
  struct Entry {
    /// The verifier.
    Verifier& verifier;
    /// What every credential of its own begins with; empty: it owns none and is asked in its turn.
    std::string prefix;
  };

  /// @param entries the verifiers, in the order those without a prefix are asked.
  explicit FirstOf(std::vector<Entry> entries);

  /// Asks the verifiers as above. Each is given `executor`; the verdict is posted there, never called
  /// inline. Waits as long as the verifiers asked do: each bounds its own call, as the port requires.
  void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) override;

 private:
  struct Walk;
  void step(std::shared_ptr<Walk> walk) const;

  const std::vector<Entry> _entries;
};

}  // namespace dannan::admin
