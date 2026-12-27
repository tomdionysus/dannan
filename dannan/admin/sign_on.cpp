//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/sign_on.h"

#include <algorithm>
#include <array>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/http/field.hpp>
#include <cctype>
#include <charconv>
#include <span>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

#include "dannan/crypto/algorithm.h"
#include "dannan/encoding/base.h"
#include "dannan/identity/argon2.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/password.h"
#include "dannan/json/json.h"

namespace dannan::admin {

namespace bhttp = boost::beast::http;

namespace {

constexpr size_t username_limit = 256;
constexpr size_t token_bytes = 32;
constexpr size_t digest_bytes = 32;
constexpr uint64_t read_piece = 64 * 1024;
// The body's buffer is reserved whole up to this, so that appending to it leaves no copy behind.
constexpr uint64_t reserve_limit = 1024 * 1024;
// A count past this doubles nothing further: every ceiling is reached long before.
constexpr uint32_t failures_limit = 62;

std::span<const uint8_t> bytes_of(std::string_view text) { return std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()); }

void wipe(std::string& text) { identity::cleanse(std::span(reinterpret_cast<uint8_t*>(text.data()), text.size())); }

std::string scalar(const YAML::Node& node, const std::string& where, const std::string& field) {
  if (!node.IsScalar()) throw std::invalid_argument(where + "." + field + " is not text");
  return node.Scalar();
}

// Equal sizes, every byte looked at whatever the first difference.
bool same(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept {
  if (a.size() != b.size()) return false;
  volatile uint8_t differ = 0;
  for (size_t i = 0; i < a.size(); ++i) differ = differ | (a[i] ^ b[i]);
  return differ == 0;
}

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

std::string lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

void check_username(const std::string& username, const std::string& where) {
  if (username.empty()) throw std::invalid_argument(where + " has no username");
  if (username.size() > username_limit) throw std::invalid_argument(where + " has a username longer than 256 bytes");
}

// What an address's failures are counted under: an IPv4 address itself, an IPv6 address's /64 (one
// subscriber's to renumber within at will), and text that is no address as it stands.
std::string address_key(const std::string& text) {
  boost::system::error_code error;
  const auto address = boost::asio::ip::make_address(text, error);
  if (error) return text;
  if (address.is_v4()) return address.to_string();
  const auto v6 = address.to_v6();
  if (v6.is_v4_mapped()) return boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, v6).to_string();
  const auto bytes = v6.to_bytes();
  return encoding::hex(std::span<const uint8_t>(bytes.data(), 8)) + "/64";
}

bool loopback(const boost::asio::ip::address& address) {
  if (address.is_loopback()) return true;
  return address.is_v6() && address.to_v6().is_v4_mapped() && boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, address.to_v6()).is_loopback();
}

// Whole seconds, rounded up, and never none: what a Retry-After can say.
std::chrono::seconds whole_seconds(contract::Clock::duration left) { return std::max(std::chrono::ceil<std::chrono::seconds>(left), std::chrono::seconds(1)); }

std::chrono::milliseconds delay_after(uint32_t failures, std::chrono::milliseconds first, std::chrono::milliseconds ceiling) {
  auto delay = std::min(first, ceiling);
  for (uint32_t i = 1; i < failures; ++i) {
    if (delay > ceiling / 2) return ceiling;
    delay *= 2;
  }
  return delay;
}

std::string cost_text(const identity::Argon2Costs& costs) {
  return std::to_string(costs.memory_kib) + " KiB, " + std::to_string(costs.iterations) + " passes, " + std::to_string(costs.lanes) + " lanes";
}

http::Headers unstored() {
  http::Headers headers;
  headers.set(bhttp::field::cache_control, "no-store");
  return headers;
}

void refuse(Call& call, const Code& code, const std::string& message) { call.refuse(code, message, unstored()); }

}  // namespace

// --- The configuration -----------------------------------------------------------

std::vector<User> users_from(const YAML::Node& node) {
  std::vector<User> users;
  if (!node.IsDefined() || node.IsNull()) return users;
  if (!node.IsSequence()) throw std::invalid_argument("admin.users is not a list of {username, argon2id, scopes, subject, name}");
  std::unordered_set<std::string> usernames;
  for (size_t i = 0; i < node.size(); ++i) {
    const auto where = "admin.users[" + std::to_string(i) + "]";
    const auto& entry = node[i];
    if (!entry.IsMap()) throw std::invalid_argument(where + " is not a map of username, argon2id, scopes, subject and name");
    User user;
    bool stored = false;
    bool scoped = false;
    for (const auto& field : entry) {
      if (!field.first.IsScalar()) throw std::invalid_argument(where + " has a key that is not text");
      const auto name = field.first.Scalar();
      const auto& value = field.second;
      if (name == "username") {
        user.username = scalar(value, where, name);
      } else if (name == "subject") {
        user.subject = scalar(value, where, name);
        if (user.subject.empty()) throw std::invalid_argument(where + ".subject is empty");
      } else if (name == "name") {
        user.name = scalar(value, where, name);
      } else if (name == "argon2id") {
        // Its value is a secret: no sentence here holds it.
        user.stored = scalar(value, where, name);
        stored = true;
      } else if (name == "scopes") {
        if (!value.IsSequence()) throw std::invalid_argument(where + ".scopes is not a list");
        for (size_t s = 0; s < value.size(); ++s) user.scopes.push_back(scalar(value[s], where, "scopes[" + std::to_string(s) + "]"));
        scoped = true;
      } else {
        throw std::invalid_argument(where + " has " + name + ", which is not username, argon2id, scopes, subject or name");
      }
    }
    check_username(user.username, where);
    if (!stored) throw std::invalid_argument(where + " has no argon2id");
    if (!scoped) throw std::invalid_argument(where + " has no scopes");
    if (!usernames.insert(user.username).second) throw std::invalid_argument(where + " has the username of an earlier entry");
    if (user.subject.empty()) user.subject = user.username;
    users.push_back(std::move(user));
  }
  return users;
}

std::string make_user(const crypto::PasswordHash& argon2id, const crypto::Secret& password, const crypto::PasswordCost& cost, const std::string& username,
                      const std::optional<std::string>& subject, const std::optional<std::string>& name, const std::vector<std::string>& scopes) {
  if (argon2id.id() != crypto::algorithm::argon2id) throw std::invalid_argument("a user's password is hashed with Argon2id, and this hash is another");
  check_username(username, "the user");
  if (subject && subject->empty()) throw std::invalid_argument("the user's subject is empty");
  const auto stored = argon2id.hash(password, cost);

  // The emitter quotes what YAML would otherwise read as something else; the stored form holds commas.
  YAML::Emitter out;
  out << YAML::Flow << YAML::BeginMap << YAML::Key << "username" << YAML::Value << username;
  if (subject) out << YAML::Key << "subject" << YAML::Value << *subject;
  if (name) out << YAML::Key << "name" << YAML::Value << *name;
  out << YAML::Key << "argon2id" << YAML::Value << YAML::DoubleQuoted << stored;
  out << YAML::Key << "scopes" << YAML::Value << YAML::Flow << YAML::BeginSeq;
  for (const auto& scope : scopes) out << scope;
  out << YAML::EndSeq << YAML::EndMap;
  return std::string("- ") + out.c_str();
}

// --- The sign-on -------------------------------------------------------------------

// One sign-on past its checks: waiting for its hash, or at it.
struct PasswordSignOn::Attempt {
  std::string username;
  crypto::Secret password;
  std::string address;
  std::string key;
  boost::asio::any_io_executor executor;
  std::function<void(SignedOn)> done;
  // Whether the username was configured when it came, and the form it is checked against: the user's then, or the unknown user's.
  bool known = false;
  std::string stored;
};

// One POST: its body is wiped when the last holder lets go, whatever came of it.
struct PasswordSignOn::Post {
  std::shared_ptr<Call> call;
  std::string realm;
  SignOnFrom from;
  std::string body;

  Post() = default;
  Post(const Post&) = delete;
  Post& operator=(const Post&) = delete;
  ~Post() { wipe(body); }
};

PasswordSignOn::PasswordSignOn(SignOnOptions options, ConfiguredUsers& store, const crypto::PasswordHash& argon2id, const crypto::Hash& sha3_256,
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
      _logger(std::move(logger)) {
  if (_hash.id() != crypto::algorithm::sha3_256 || _hash.size() != digest_bytes)
    throw std::invalid_argument("session tokens are hashed with SHA3-256, and this hash is another");
  if (_password_hash.id() != crypto::algorithm::argon2id) throw std::invalid_argument("passwords are hashed with Argon2id, and this hash is another");
  if (_options.path.empty() || _options.path.front() != '/') throw std::invalid_argument("the sign-on's path does not start with /");
  if (_options.hashing == 0) throw std::invalid_argument("a sign-on that hashes nothing at once signs nobody on");
  if (_options.sessions == 0 || _options.sessions_per_user == 0) throw std::invalid_argument("a sign-on that holds no session signs nobody on");
  if (_options.lifetime <= std::chrono::seconds(0)) throw std::invalid_argument("a session's lifetime is more than nothing");

  // What a username that is not configured is checked against: nobody knows what it is the form of.
  std::array<uint8_t, token_bytes> random{};
  _entropy.fill(random);
  const crypto::Secret nobody{std::span<const uint8_t>(random)};
  identity::cleanse(random);
  _decoy = _password_hash.hash(nobody, _options.unknown_cost);
  reload();
}

void PasswordSignOn::reload() {
  auto users = _store.users();
  std::unordered_set<std::string> usernames;
  std::vector<std::string> warnings;
  for (auto& user : users) {
    check_username(user.username, "a configured user");
    if (!usernames.insert(user.username).second) throw std::invalid_argument("the user " + user.username + " is configured twice");
    if (user.subject.empty()) user.subject = user.username;
    // The cost is read from the form; no hash is spent on it.
    const auto form = identity::from_phc(user.stored, identity::Argon2Limits::none());
    const auto& most = _options.stored_ceiling;
    const auto& least = _options.cost_floor;
    if (!form) {
      warnings.push_back("the user " + user.username + " cannot sign on: the stored form cannot be read as Argon2id");
    } else if (form->costs.memory_kib > most.memory_kib || form->costs.iterations > most.iterations || form->costs.lanes > most.lanes) {
      warnings.push_back("the user " + user.username + " cannot sign on: the stored form costs more than is spent on one (" + cost_text(form->costs) + ")");
    } else if (form->costs.memory_kib < least.memory_kib || form->costs.iterations < least.iterations) {
      warnings.push_back("the user " + user.username + " has a stored form made below the cost floor (" + cost_text(form->costs) + "; the floor is " +
                         std::to_string(least.memory_kib) + " KiB, " + std::to_string(least.iterations) + " passes): make it again");
    }
  }
  {
    contract::Lock lock(_mutex);
    std::vector<Known> next;
    next.reserve(users.size());
    std::unordered_set<std::string> changed;
    for (auto& user : users) {
      Known known;
      if (const Known* before = find_user(user.username)) {
        known.backoff = before->backoff;
        if (before->user.stored != user.stored || before->user.scopes != user.scopes || before->user.subject != user.subject) changed.insert(user.username);
      }
      known.user = std::move(user);
      next.push_back(std::move(known));
    }
    std::erase_if(_sessions, [&](const Session& session) { return usernames.count(session.username) == 0 || changed.count(session.username) > 0; });
    for (auto& session : _sessions)
      for (const auto& known : next)
        if (known.user.username == session.username) session.principal.name = known.user.name;
    // A name that has become a user's is no longer counted as an unknown one.
    for (const auto& known : next) _unknown.erase(known.user.username);
    _users = std::move(next);
  }
  for (const auto& warning : warnings) _logger.warn(warning);
}

PasswordSignOn::Known* PasswordSignOn::find_user(const std::string& username) {
  for (auto& known : _users)
    if (known.user.username == username) return &known;
  return nullptr;
}

bool PasswordSignOn::ended(const Session& session, contract::TimePoint now) const {
  if (now - session.signed_on >= _options.lifetime) return true;
  return _options.idle > std::chrono::seconds(0) && now - session.used >= _options.idle;
}

void PasswordSignOn::failed(Backoff& backoff, std::chrono::milliseconds ceiling, contract::TimePoint now) const {
  if (backoff.failures < failures_limit) ++backoff.failures;
  backoff.until = now + delay_after(backoff.failures, _options.backoff_first, ceiling);
}

void PasswordSignOn::failed_in(std::map<std::string, Backoff>& table, const std::string& key, std::chrono::milliseconds ceiling,
                               contract::TimePoint now) const {
  if (ceiling <= std::chrono::milliseconds(0) || _options.tracked == 0) return;
  auto found = table.find(key);
  if (found == table.end()) {
    if (table.size() >= _options.tracked) {
      // The one whose back-off ends soonest has the least left to lose.
      auto soonest = table.begin();
      for (auto entry = table.begin(); entry != table.end(); ++entry)
        if (entry->second.until < soonest->second.until) soonest = entry;
      table.erase(soonest);
    }
    found = table.emplace(key, Backoff{}).first;
  }
  failed(found->second, ceiling, now);
}

bool PasswordSignOn::admit_plain(const SignOnFrom& from) const {
  if (!from.plain || from.loopback) return true;
  if (_options.refuse_plain) {
    _logger.warn("a sign-on from " + from.address + " over a listener without TLS was refused");
    return false;
  }
  _logger.warn("a sign-on from " + from.address + " came over a listener without TLS: its password crossed the network in the clear");
  return true;
}

void PasswordSignOn::sign_on(std::string username, crypto::Secret password, SignOnFrom from, boost::asio::any_io_executor executor,
                             std::function<void(SignedOn)> done) {
  if (!admit_plain(from)) {
    SignedOn refused;
    refused.kind = SignedOn::Kind::refused_plain;
    boost::asio::post(executor, [done = std::move(done), refused = std::move(refused)]() mutable { done(std::move(refused)); });
    return;
  }
  attempt(std::move(username), std::move(password), std::move(from.address), std::move(executor), std::move(done));
}

void PasswordSignOn::attempt(std::string username, crypto::Secret password, std::string address, boost::asio::any_io_executor executor,
                             std::function<void(SignedOn)> done) {
  SignedOn refused;
  // The job holds the address and the answer from the start, so a refusal is told from it too.
  auto job = std::make_shared<Attempt>();
  job->address = std::move(address);
  job->done = std::move(done);
  bool start = false;
  bool waits = false;
  if (username.empty() || username.size() > _options.username_bytes || password.size() > _options.password_bytes) {
    refused.kind = SignedOn::Kind::invalid;
  } else {
    job->key = address_key(job->address);
    const auto now = _time.now();
    contract::Lock lock(_mutex);
    auto until = now;
    const Known* known = find_user(username);
    if (known != nullptr) {
      until = std::max(until, known->backoff.until);
    } else if (const auto found = _unknown.find(username); found != _unknown.end()) {
      until = std::max(until, found->second.until);
    }
    if (const auto found = _addresses.find(job->key); found != _addresses.end()) until = std::max(until, found->second.until);
    if (until > now) {
      // Refused before any hash, and counted as nothing: it does not lengthen the wait.
      refused.kind = SignedOn::Kind::rate_limited;
      refused.retry_after = whole_seconds(until - now);
    } else if (_running >= _options.hashing && _waiting.size() >= _options.waiting) {
      refused.kind = SignedOn::Kind::busy;
      refused.retry_after = _options.busy_retry;
    } else {
      job->known = known != nullptr;
      job->stored = known != nullptr ? known->user.stored : _decoy;
      job->username = std::move(username);
      job->password = std::move(password);
      job->executor = executor;
      if (_running < _options.hashing) {
        ++_running;
        start = true;
      } else {
        _waiting.push_back(job);
        waits = true;
      }
    }
  }
  if (start) {
    boost::asio::post(_hashing, [this, job] { hash(job); });
    return;
  }
  if (waits) return;
  if (refused.kind == SignedOn::Kind::rate_limited) _logger.debug("a sign-on from " + job->address + " was refused while a back-off runs");
  boost::asio::post(executor, [done = std::move(job->done), refused = std::move(refused)]() mutable { done(std::move(refused)); });
}

void PasswordSignOn::hash(std::shared_ptr<Attempt> job) {
  const auto check = _password_hash.verify(job->password, job->stored);
  // A configured user whose form cannot be checked costs what any other sign-on does.
  if (job->known && check.verdict != crypto::PasswordVerdict::matches && check.verdict != crypto::PasswordVerdict::differs)
    (void)_password_hash.verify(job->password, _decoy);
  job->password = crypto::Secret();
  finish(std::move(job), check);
}

void PasswordSignOn::finish(std::shared_ptr<Attempt> job, const crypto::PasswordCheck& check) {
  SignedOn result;
  std::string line;
  bool trouble = false;
  std::shared_ptr<Attempt> next;
  const auto now = _time.now();
  const auto wall = _wall.unix_ms();
  {
    contract::Lock lock(_mutex);
    Known* known = find_user(job->username);
    // A user gone, or given another password, while the hash ran is not signed on with the old one.
    if (job->known && known != nullptr && check.verdict == crypto::PasswordVerdict::matches && known->user.stored == job->stored) {
      try {
        result = open_session(*known, now, wall);
        known->backoff = Backoff{};
        _addresses.erase(job->key);
        line = "signed on: " + known->user.subject + " from " + job->address;
      } catch (const std::exception& error) {
        result = SignedOn{};
        result.kind = SignedOn::Kind::busy;
        result.retry_after = _options.busy_retry;
        trouble = true;
        line = std::string("a session could not be made: ") + error.what();
      }
    } else {
      if (known == nullptr) {
        failed_in(_unknown, job->username, _options.backoff_user_ceiling, now);
      } else if (_options.backoff_user_ceiling > std::chrono::milliseconds(0)) {
        failed(known->backoff, _options.backoff_user_ceiling, now);
      }
      failed_in(_addresses, job->key, _options.backoff_address_ceiling, now);
      // Only a configured username is named: another may be a password typed into the wrong box.
      line = "a sign-on failed from " + job->address;
      if (job->known) {
        line += " for " + job->username;
        if (check.verdict != crypto::PasswordVerdict::matches && check.verdict != crypto::PasswordVerdict::differs)
          line += ", whose stored form cannot be used (" + check.reason() + ")";
      }
    }
    if (_waiting.empty()) {
      --_running;
    } else {
      next = std::move(_waiting.front());
      _waiting.pop_front();
    }
  }
  if (trouble) {
    _logger.error(line);
  } else if (result.kind == SignedOn::Kind::signed_on) {
    _logger.info(line);
  } else {
    _logger.warn(line);
  }
  if (next) boost::asio::post(_hashing, [this, next] { hash(next); });
  boost::asio::post(job->executor, [job, result = std::move(result)]() mutable { job->done(std::move(result)); });
}

SignedOn PasswordSignOn::open_session(const Known& known, contract::TimePoint now, uint64_t wall) {
  SignedOn result;
  std::array<uint8_t, token_bytes> raw{};
  _entropy.fill(raw);
  result.token = std::string(session_prefix) + encoding::base64url(raw);
  identity::cleanse(raw);

  Session session;
  session.digest = _hash.digest(bytes_of(result.token));
  session.username = known.user.username;
  session.principal.subject = known.user.subject;
  session.principal.name = known.user.name;
  session.principal.scopes = known.user.scopes;
  session.principal.acr = std::string(password_acr);
  session.principal.auth_time_unix_ms = wall;
  session.signed_on = now;
  session.used = now;

  std::erase_if(_sessions, [&](const Session& held) { return ended(held, now); });
  const auto own = [&](const Session& held) { return held.username == known.user.username; };
  // Past either ceiling the user's oldest ends; a user with none takes the place of the oldest of all.
  while (static_cast<size_t>(std::count_if(_sessions.begin(), _sessions.end(), own)) >= _options.sessions_per_user)
    _sessions.erase(std::find_if(_sessions.begin(), _sessions.end(), own));
  while (_sessions.size() >= _options.sessions) {
    const auto oldest = std::find_if(_sessions.begin(), _sessions.end(), own);
    _sessions.erase(oldest == _sessions.end() ? _sessions.begin() : oldest);
  }

  result.kind = SignedOn::Kind::signed_on;
  result.principal = session.principal;
  result.expires_unix_ms = wall + static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(_options.lifetime).count());
  _sessions.push_back(std::move(session));
  return result;
}

bool PasswordSignOn::sign_out(std::string_view token) {
  if (!token.starts_with(session_prefix)) return false;
  const auto digest = _hash.digest(bytes_of(token));
  contract::Lock lock(_mutex);
  auto match = _sessions.end();
  for (auto session = _sessions.begin(); session != _sessions.end(); ++session)
    if (same(digest, session->digest)) match = session;
  if (match == _sessions.end()) return false;
  _sessions.erase(match);
  return true;
}

size_t PasswordSignOn::session_count() const {
  contract::Lock lock(_mutex);
  return _sessions.size();
}

void PasswordSignOn::verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  Verdict verdict;
  // Anything without the prefix is another verifier's, and no digest is spent on it.
  if (std::string_view(credential).starts_with(session_prefix)) {
    const auto digest = _hash.digest(bytes_of(credential));
    const auto now = _time.now();
    const auto wall = _wall.unix_ms();
    contract::Lock lock(_mutex);
    // Every digest is compared, so the time taken does not say which session matched.
    auto match = _sessions.end();
    for (auto session = _sessions.begin(); session != _sessions.end(); ++session)
      if (same(digest, session->digest)) match = session;
    if (match != _sessions.end() && ended(*match, now)) {
      _sessions.erase(match);
    } else if (match != _sessions.end()) {
      match->used = now;
      const auto lifetime = std::chrono::duration_cast<std::chrono::milliseconds>(_options.lifetime);
      const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - match->signed_on);
      const auto ago = static_cast<uint64_t>(since.count());
      verdict.kind = Verdict::Kind::resolved;
      verdict.principal = match->principal;
      verdict.principal.auth_time_unix_ms = wall > ago ? wall - ago : 0;
      verdict.expires_unix_ms = wall + static_cast<uint64_t>((lifetime - since).count());
    }
  }
  boost::asio::post(executor, [done = std::move(done), verdict = std::move(verdict)]() mutable { done(std::move(verdict)); });
}

// --- The routes --------------------------------------------------------------------

void PasswordSignOn::add_routes(Api& api) {
  const std::string realm = api.service();
  RouteOptions signing;
  signing.deadline = _options.deadline;
  signing.body_bytes = _options.body_bytes;
  signing.summary = "sign on with a username and a password, for a session token";
  api.open(http::Verb::post, _options.path, [this, realm](std::shared_ptr<Call> call) { receive(std::move(call), realm); }, std::move(signing));
  RouteOptions ending;
  ending.deadline = _options.deadline;
  ending.summary = "sign out: end the session the bearer credential names";
  api.open(http::Verb::delete_, _options.path, [this](std::shared_ptr<Call> call) { end(call); }, std::move(ending));
}

void PasswordSignOn::receive(std::shared_ptr<Call> call, const std::string& realm) {
  auto post = std::make_shared<Post>();
  post->call = std::move(call);
  post->realm = realm;
  const auto& exchange = *post->call->exchange();
  post->from.address = exchange.client().to_string();
  post->from.plain = exchange.scheme() != "https";
  post->from.loopback = loopback(exchange.client());
  // Before the body is read: a password this node will not take is not brought into its memory.
  if (!admit_plain(post->from)) return refuse(*post->call, Code::invalid(), "this listener has no TLS, and a password is not taken over it");

  const auto& head = exchange.head();
  const auto type = std::string_view(head[bhttp::field::content_type]);
  // JSON only: a form's types are the ones a page of another origin may post without asking first.
  if (lower(trim(type.substr(0, type.find(';')))) != "application/json") return refuse(*post->call, Code::invalid(), "the body must be application/json");
  if (const auto length = std::string_view(head[bhttp::field::content_length]); !length.empty()) {
    uint64_t declared = 0;
    const auto [end_of, error] = std::from_chars(length.data(), length.data() + length.size(), declared);
    if (error == std::errc() && end_of == length.data() + length.size() && declared > _options.body_bytes)
      return refuse(*post->call, Code::too_large(), "the body is larger than this route takes (" + std::to_string(_options.body_bytes) + " bytes)");
  }
  post->body.reserve(static_cast<size_t>(std::min<uint64_t>(_options.body_bytes, reserve_limit)) + 1);
  read(std::move(post));
}

void PasswordSignOn::read(std::shared_ptr<Post> post) {
  const uint64_t left = _options.body_bytes - std::min<uint64_t>(_options.body_bytes, post->body.size());
  // One byte past the bound, so that a body too long is seen to be.
  const auto room = static_cast<size_t>(left >= read_piece ? read_piece : left + 1);
  const auto exchange = post->call->exchange();
  exchange->read_body(room, [this, post](std::optional<std::string> piece, std::string) mutable {
    // The connection failed; nobody is left to answer, and the call's waits end with this.
    if (!piece) return refuse(*post->call, Code::invalid(), "the body could not be read");
    if (piece->empty()) return parse(std::move(post));
    post->body += *piece;
    wipe(*piece);
    if (post->body.size() > _options.body_bytes)
      return refuse(*post->call, Code::too_large(), "the body is larger than this route takes (" + std::to_string(_options.body_bytes) + " bytes)");
    read(std::move(post));
  });
}

void PasswordSignOn::parse(std::shared_ptr<Post> post) {
  std::string username;
  crypto::Secret password;
  // No sentence here says what the body held: a field's name or the parser's place in it may be a password.
  std::string wrong;
  {
    auto value = json::parse(std::string_view(post->body));
    wipe(post->body);
    post->body.clear();
    if (!value) {
      wrong = "the body is not JSON";
    } else if (!value->is_object()) {
      wrong = "the body must be a JSON object";
    } else {
      auto& object = value->as_object();
      bool named = false;
      bool worded = false;
      for (auto& field : object) {
        if (field.key() == "username" && field.value().is_string()) {
          username = std::string(std::string_view(field.value().as_string().data(), field.value().as_string().size()));
          named = true;
        } else if (field.key() == "password" && field.value().is_string()) {
          auto& text = field.value().as_string();
          password = crypto::Secret(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
          identity::cleanse(std::span(reinterpret_cast<uint8_t*>(text.data()), text.size()));
          worded = true;
        } else if (field.key() == "username" || field.key() == "password") {
          wrong = "username and password must be strings";
        } else {
          wrong = "the body has a field that is not username or password";
        }
      }
      if (wrong.empty() && (!named || !worded)) wrong = "the body must have a username and a password";
    }
  }
  if (!wrong.empty()) return refuse(*post->call, Code::invalid(), wrong);
  auto address = post->from.address;
  auto executor = post->call->executor();
  attempt(std::move(username), std::move(password), std::move(address), std::move(executor), [this, post](SignedOn result) { reply(*post, result); });
}

void PasswordSignOn::reply(const Post& post, const SignedOn& result) const {
  auto headers = unstored();
  switch (result.kind) {
    case SignedOn::Kind::signed_on: {
      json::array scopes;
      for (const auto& scope : result.principal.scopes) scopes.push_back(json::string(scope));
      post.call->respond(http::Status::ok,
                         json::object{{"token", result.token},
                                      {"token_type", "Bearer"},
                                      {"expires_unix_ms", result.expires_unix_ms},
                                      {"subject", result.principal.subject},
                                      {"name", result.principal.name ? json::value(json::string(*result.principal.name)) : json::value(nullptr)},
                                      {"scopes", std::move(scopes)}},
                         std::move(headers));
      return;
    }
    case SignedOn::Kind::unauthorized:
      // One answer for a wrong password and for a username nobody has.
      headers.set(bhttp::field::www_authenticate, "Bearer realm=\"" + post.realm + "\"");
      post.call->refuse(Code::unauthorized(), "the username or the password is not right", std::move(headers));
      return;
    case SignedOn::Kind::rate_limited:
      headers.set(bhttp::field::retry_after, std::to_string(result.retry_after.count()));
      post.call->refuse(Code::rate_limited(), "too many sign-ons have failed: wait, then try again", std::move(headers));
      return;
    case SignedOn::Kind::busy:
      headers.set(bhttp::field::retry_after, std::to_string(result.retry_after.count()));
      post.call->refuse(Code::busy(), "too many sign-ons are waiting: try again shortly", std::move(headers));
      return;
    case SignedOn::Kind::refused_plain:
      post.call->refuse(Code::invalid(), "this listener has no TLS, and a password is not taken over it", std::move(headers));
      return;
    case SignedOn::Kind::invalid:
      post.call->refuse(Code::invalid(), "the username is empty, or it or the password is longer than is taken", std::move(headers));
      return;
  }
}

void PasswordSignOn::end(const std::shared_ptr<Call>& call) {
  const auto authorization = trim(std::string_view(call->exchange()->head()[bhttp::field::authorization]));
  const auto space = authorization.find(' ');
  if (space != std::string_view::npos && lower(authorization.substr(0, space)) == "bearer") (void)sign_out(trim(authorization.substr(space + 1)));
  // The same answer whether or not it named a session: nothing is told of which tokens are live.
  call->respond_empty(http::Status::no_content, unstored());
}

// --- Several verifiers ---------------------------------------------------------------

// One credential on its way down the verifiers that own no prefix.
struct FirstOf::Walk {
  std::string credential;
  boost::asio::any_io_executor executor;
  std::function<void(Verdict)> done;
  size_t next = 0;
  bool failed = false;
  std::string why;
};

FirstOf::FirstOf(std::vector<Entry> entries) : _entries(std::move(entries)) {}

void FirstOf::verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  for (const auto& entry : _entries)
    if (!entry.prefix.empty() && std::string_view(credential).starts_with(entry.prefix))
      return entry.verifier.verify(std::move(credential), std::move(executor), std::move(done));
  auto walk = std::make_shared<Walk>();
  walk->credential = std::move(credential);
  walk->executor = std::move(executor);
  walk->done = std::move(done);
  step(std::move(walk));
}

void FirstOf::step(std::shared_ptr<Walk> walk) const {
  while (walk->next < _entries.size() && !_entries[walk->next].prefix.empty()) ++walk->next;
  if (walk->next >= _entries.size()) {
    Verdict verdict;
    if (walk->failed) {
      verdict.kind = Verdict::Kind::failed;
      verdict.why = walk->why;
    }
    boost::asio::post(walk->executor, [walk, verdict = std::move(verdict)]() mutable { walk->done(std::move(verdict)); });
    return;
  }
  auto& verifier = _entries[walk->next].verifier;
  ++walk->next;
  // Each verifier posts its verdict to the executor, so the walk goes on there and never inline.
  verifier.verify(walk->credential, walk->executor, [this, walk](Verdict verdict) mutable {
    if (verdict.kind == Verdict::Kind::resolved) return walk->done(std::move(verdict));
    if (verdict.kind == Verdict::Kind::failed && !walk->failed) {
      walk->failed = true;
      walk->why = verdict.why;
    }
    step(std::move(walk));
  });
}

}  // namespace dannan::admin
