//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/cluster_administrators.h"

#include <algorithm>
#include <exception>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/contract/thread_safety.h"
#include "dannan/crypto/algorithm.h"

namespace dannan::admin {

namespace {

using Changed = contract::Outcome<AdministratorChanged>;
using contract::Fault;
using Lines = std::set<std::pair<status::LogLevel, std::string>>;

bool same_sign_in(const Administrator& a, const Administrator& b) {
  return a.kind == b.kind && (a.kind == AdministratorKind::user ? a.username == b.username : a.digest == b.digest);
}

bool same_entries(const UserEntries& a, const UserEntries& b) {
  return std::equal(a.entries.begin(), a.entries.end(), b.entries.begin(), b.entries.end(),
                    [](const UserEntry& x, const UserEntry& y) { return x.key == y.key && x.version == y.version; });
}

// What a judgement has to say to whoever runs the node.
Lines lines_of(const InForce& in_force) {
  using Standing = JudgedSetting::Standing;
  Lines lines;
  for (const auto& setting : in_force.settings) {
    const auto name = (setting.kind == AdministratorKind::user ? "the configured user " : "the configured token of ") + setting.who;
    switch (setting.standing) {
      case Standing::granted:
        lines.emplace(status::LogLevel::warn, name + " signs in on this node alone: the cluster has no such administrator");
        break;
      case Standing::held:
        lines.emplace(status::LogLevel::info, name + " is an administrator of the cluster, whose record is used and not the setting");
        break;
      case Standing::stopped:
        lines.emplace(status::LogLevel::warn, name + " does not sign in: that administrator was removed");
        break;
      case Standing::repeated:
        lines.emplace(status::LogLevel::warn, name + " is configured more than once, and the first is used");
        break;
      case Standing::unusable:
        lines.emplace(status::LogLevel::warn, name + " does not sign in: the setting lacks what a sign-in needs");
        break;
    }
  }
  for (const auto& key : in_force.unreadable) lines.emplace(status::LogLevel::warn, key + " does not sign in here: this version cannot read its record");
  for (const auto& held : in_force.administrators)
    if (held.marked) lines.emplace(status::LogLevel::warn, held.key + " does not sign in: another administrator has the same username or token");
  return lines;
}

}  // namespace

struct ClusterAdministrators::State : std::enable_shared_from_this<ClusterAdministrators::State> {
  using AfterRead = std::function<void(bool read)>;

  State(ClusterAdministratorsOptions options_, UserStore& store_, ConfiguredUsers& own_users_, TokenStore& own_tokens_, const crypto::Hash& sha3_256_,
        crypto::Entropy& entropy_, const contract::WallClock& wall_, contract::Schedule schedule_, contract::Executor executor_, status::ScopedLogger logger_)
      : options(options_),
        store(store_),
        own_users(own_users_),
        own_tokens(own_tokens_),
        sha3_256(sha3_256_),
        entropy(entropy_),
        wall(wall_),
        schedule(std::move(schedule_)),
        executor(std::move(executor_)),
        logger(std::move(logger_)),
        settings_users(own_users.users()),
        settings_tokens(own_tokens.tokens()) {}

  const ClusterAdministratorsOptions options;
  UserStore& store;
  ConfiguredUsers& own_users;
  TokenStore& own_tokens;
  const crypto::Hash& sha3_256;
  crypto::Entropy& entropy;
  const contract::WallClock& wall;
  const contract::Schedule schedule;
  const contract::Executor executor;
  const status::ScopedLogger logger;

  // One judgement at a time, `changed` included, so that the last to run has read the last copy. Before `mutex`.
  contract::IoMutex turn;
  std::vector<User> settings_users DANNAN_GUARDED_BY(turn);
  std::vector<Token> settings_tokens DANNAN_GUARDED_BY(turn);
  std::function<void()> changed DANNAN_GUARDED_BY(turn);
  Lines said DANNAN_GUARDED_BY(turn);

  mutable contract::Mutex mutex;
  bool stopped DANNAN_GUARDED_BY(mutex) = false;
  // One read at a time, so that an older copy never comes after a newer one; `again` asks for another after it.
  bool reading DANNAN_GUARDED_BY(mutex) = false;
  bool again DANNAN_GUARDED_BY(mutex) = false;
  bool failing DANNAN_GUARDED_BY(mutex) = false;
  // Told by the read that begins after they came, and by the one going now.
  std::vector<AfterRead> next DANNAN_GUARDED_BY(mutex);
  std::vector<AfterRead> going DANNAN_GUARDED_BY(mutex);
  contract::Cancel watching DANNAN_GUARDED_BY(mutex);
  contract::Cancel booked DANNAN_GUARDED_BY(mutex);
  // The copy, none before the first read, and what it was judged to be.
  std::optional<UserEntries> held DANNAN_GUARDED_BY(mutex);
  InForce in_force DANNAN_GUARDED_BY(mutex);

  void read() {
    {
      contract::Lock lock(mutex);
      if (stopped) return;
      if (reading) {
        again = true;
        return;
      }
      reading = true;
      going.swap(next);
    }
    store.read(options.read_deadline, executor, [weak = weak_from_this()](contract::Outcome<UserEntries> out) {
      if (const auto self = weak.lock()) self->took(std::move(out));
    });
  }

  void took(contract::Outcome<UserEntries> out) {
    const bool ok = out.ok();
    if (ok) take(std::move(out.value));
    std::vector<AfterRead> told;
    bool more = false;
    bool first_failure = false;
    {
      contract::Lock lock(mutex);
      reading = false;
      told.swap(going);
      more = std::exchange(again, false);
      first_failure = !ok && !failing && !stopped;
      failing = !ok;
    }
    if (first_failure)
      logger.warn("the administrators' store cannot be read, and is asked again until it can be: " + std::string(contract::fault_name(out.fault)) + ", " +
                  out.message);
    for (const auto& tell : told) tell(ok);
    if (more)
      read();
    else if (!ok)
      read_later();
  }

  void read_later() {
    auto cancel = schedule(options.read_again, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->read();
    });
    {
      contract::Lock lock(mutex);
      if (!stopped) std::swap(booked, cancel);
    }
    // The one it takes the place of, or its own when a stop came first.
    if (cancel) cancel();
  }

  // Runs `tell` once a read that begins from here on has ended, or at once after a stop.
  void after_read(AfterRead tell) {
    bool late = false;
    {
      contract::Lock lock(mutex);
      late = stopped;
      if (!late) next.push_back(tell);
    }
    if (late) return tell(false);
    read();
  }

  void take(UserEntries entries) {
    contract::Lock one(turn);
    bool differs = false;
    {
      contract::Lock lock(mutex);
      if (stopped) return;
      differs = !held || !same_entries(*held, entries);
      // Nothing to judge, though it may be behind now, or hold a removal it did not.
      if (!differs) *held = std::move(entries);
    }
    if (differs) judge_and_tell(std::move(entries));
  }

  void judge_and_tell(UserEntries entries) DANNAN_REQUIRES(turn) {
    auto judged = judge(entries, settings_users, settings_tokens, sha3_256);
    auto lines = lines_of(judged);
    {
      contract::Lock lock(mutex);
      held = std::move(entries);
      in_force = std::move(judged);
    }
    for (const auto& line : lines)
      if (!said.contains(line)) logger.log(line.first, line.second);
    said = std::move(lines);
    if (!changed) return;
    try {
      changed();
    } catch (const std::exception& e) {
      logger.error(std::string("the administrators changed, and the sign-on did not take them: ") + e.what());
    }
  }

  void answer(contract::Executor to, contract::Done<Changed> done, Changed out) { contract::answer_now(to, std::move(done), std::move(out)); }

  // Makes the change and, once made, answers when this node has read it back.
  void change(std::string key, std::vector<UserWrite> writes, contract::Deadline deadline, contract::Executor to, contract::Done<Changed> done) {
    // Held by the change itself, so that it is answered whatever is stopped or destroyed meanwhile.
    store.change(std::move(writes), deadline, executor,
                 [self = shared_from_this(), key = std::move(key), to = std::move(to), done = std::move(done)](contract::Outcome<UsersChanged> out) mutable {
                   AdministratorChanged came{std::move(key), out.value.spread, false};
                   if (!out.ok()) {
                     // What it was judged by may be old.
                     self->read();
                     return self->answer(std::move(to), std::move(done), Changed::failure(out.fault, std::move(out.message), std::move(came)));
                   }
                   self->after_read([raw = self.get(), came = std::move(came), to = std::move(to), done = std::move(done)](bool read) mutable {
                     came.in_force_here = read;
                     raw->answer(std::move(to), std::move(done), Changed::success(std::move(came)));
                   });
                 });
  }
};

ClusterAdministrators::ClusterAdministrators(ClusterAdministratorsOptions options, UserStore& store, ConfiguredUsers& own_users, TokenStore& own_tokens,
                                             const crypto::Hash& sha3_256, crypto::Entropy& entropy, const contract::WallClock& wall,
                                             contract::Schedule schedule, contract::Executor executor, status::ScopedLogger logger) {
  if (sha3_256.id() != crypto::algorithm::sha3_256) throw std::invalid_argument("the administrators' settings are found by SHA3-256, and this hash is another");
  _state = std::make_shared<State>(options, store, own_users, own_tokens, sha3_256, entropy, wall, std::move(schedule), std::move(executor), std::move(logger));
}

ClusterAdministrators::~ClusterAdministrators() { stop(); }

void ClusterAdministrators::start(std::function<void()> changed) {
  {
    contract::Lock one(_state->turn);
    _state->changed = std::move(changed);
  }
  // Before the read, so that no change falls between the two.
  auto watching = _state->store.watch(_state->executor, [weak = std::weak_ptr<State>(_state)] {
    if (const auto self = weak.lock()) self->read();
  });
  {
    contract::Lock lock(_state->mutex);
    if (!_state->stopped) std::swap(_state->watching, watching);
  }
  if (watching) watching();
  _state->read();
}

void ClusterAdministrators::stop() {
  contract::Cancel watching;
  contract::Cancel booked;
  std::vector<State::AfterRead> told;
  {
    contract::Lock lock(_state->mutex);
    _state->stopped = true;
    watching.swap(_state->watching);
    booked.swap(_state->booked);
    told.swap(_state->going);
    for (auto& tell : _state->next) told.push_back(std::move(tell));
    _state->next.clear();
  }
  if (watching) watching();
  if (booked) booked();
  for (const auto& tell : told) tell(false);
  contract::Lock one(_state->turn);
  _state->changed = nullptr;
}

void ClusterAdministrators::reload() {
  contract::Lock one(_state->turn);
  auto users = _state->own_users.users();
  auto tokens = _state->own_tokens.tokens();
  _state->settings_users = std::move(users);
  _state->settings_tokens = std::move(tokens);
  std::optional<UserEntries> held;
  {
    contract::Lock lock(_state->mutex);
    held = _state->held;
  }
  if (held) _state->judge_and_tell(std::move(*held));
}

std::vector<User> ClusterAdministrators::users() {
  contract::Lock lock(_state->mutex);
  return _state->in_force.users;
}

std::vector<Token> ClusterAdministrators::tokens() {
  contract::Lock lock(_state->mutex);
  return _state->in_force.tokens;
}

AdministratorsNow ClusterAdministrators::now() const {
  contract::Lock lock(_state->mutex);
  return {_state->held.has_value(), !_state->held || _state->held->behind, _state->in_force};
}

void ClusterAdministrators::add(Administrator who, contract::Deadline deadline, contract::Executor executor, contract::Done<Changed> done) {
  const auto refuse = [&](Fault fault, std::string why) { _state->answer(std::move(executor), std::move(done), Changed::failure(fault, std::move(why))); };
  {
    contract::Lock lock(_state->mutex);
    if (!_state->held) {
      lock.unlock();
      return refuse(Fault::unavailable, "the administrators have not been read on this node yet");
    }
    const auto& all = _state->in_force.administrators;
    if (std::any_of(all.begin(), all.end(), [&](const auto& held) { return same_sign_in(held.who, who); })) {
      lock.unlock();
      return refuse(Fault::duplicate, "an administrator with that username or token exists");
    }
  }
  who.made_unix_ms = _state->wall.unix_ms();
  std::string value;
  try {
    value = records::value_of(who);
  } catch (const std::invalid_argument& e) {
    return refuse(Fault::invalid, e.what());
  }
  auto key = records::new_key(_state->entropy);
  std::vector<UserWrite> writes{UserWrite::put_new(key, std::move(value))};
  _state->change(std::move(key), std::move(writes), deadline, std::move(executor), std::move(done));
}

void ClusterAdministrators::edit(std::string key, std::string version, AdministratorEdit edit, contract::Deadline deadline, contract::Executor executor,
                                 contract::Done<Changed> done) {
  const auto refuse = [&](Fault fault, std::string why) {
    _state->answer(std::move(executor), std::move(done), Changed::failure(fault, std::move(why), {key, {}, false}));
  };
  bool read = false;
  std::optional<UserEntry> entry;
  {
    contract::Lock lock(_state->mutex);
    read = _state->held.has_value();
    if (read)
      for (const auto& one : _state->held->entries)
        if (one.key == key) entry = one;
  }
  if (!read) return refuse(Fault::unavailable, "the administrators have not been read on this node yet");
  if (!entry || !records::is_administrator(key)) return refuse(Fault::not_found, "no such administrator is known on this node");
  if (entry->version != version) return refuse(Fault::conflict, "the administrator has changed since it was read");
  auto who = records::administrator_of(entry->value);
  if (!who) return refuse(Fault::refused, "this version cannot read the administrator's record, and would lose what it holds");
  if (edit.stored && who->kind == AdministratorKind::token) return refuse(Fault::invalid, "an administrator that signs in with a token has no password");
  if (edit.stored) who->stored = std::move(*edit.stored);
  if (edit.subject) who->subject = std::move(*edit.subject);
  if (edit.name) who->name = edit.name->empty() ? std::nullopt : std::move(edit.name);
  if (edit.scopes) who->scopes = std::move(*edit.scopes);
  std::string value;
  try {
    value = records::value_of(*who, entry->value);
  } catch (const std::invalid_argument& e) {
    return refuse(Fault::invalid, e.what());
  }
  std::vector<UserWrite> writes{UserWrite::put_over(key, std::move(value), std::move(version))};
  _state->change(std::move(key), std::move(writes), deadline, std::move(executor), std::move(done));
}

void ClusterAdministrators::remove(std::string key, contract::Deadline deadline, contract::Executor executor, contract::Done<Changed> done) {
  const auto answer = [&](Changed out) { _state->answer(std::move(executor), std::move(done), std::move(out)); };
  bool read = false;
  bool removed = false;
  bool unreadable = false;
  std::optional<Administrator> who;
  {
    contract::Lock lock(_state->mutex);
    read = _state->held.has_value();
    if (read) removed = std::find(_state->held->removed.begin(), _state->held->removed.end(), key) != _state->held->removed.end();
    const auto& in_force = _state->in_force;
    unreadable = std::find(in_force.unreadable.begin(), in_force.unreadable.end(), key) != in_force.unreadable.end();
    for (const auto& one : in_force.administrators)
      if (one.key == key) who = one.who;
  }
  if (!read) return answer(Changed::failure(Fault::unavailable, "the administrators have not been read on this node yet", {key, {}, false}));
  if (removed) return answer(Changed::success({key, {0, 0}, true}));
  if (unreadable)
    return answer(
        Changed::failure(Fault::refused, "this version cannot read the administrator's record, and so not which setting its removal stops", {key, {}, false}));
  if (!who) return answer(Changed::failure(Fault::not_found, "no such administrator is known on this node", {key, {}, false}));
  // One change, so that no node holds the removal and still grants its own setting of that name.
  std::vector<UserWrite> writes{UserWrite::remove(key),
                                UserWrite::put(records::stopped_key_of(_state->sha3_256, *who), records::stopped_value(_state->wall.unix_ms()))};
  _state->change(std::move(key), std::move(writes), deadline, std::move(executor), std::move(done));
}

}  // namespace dannan::admin
