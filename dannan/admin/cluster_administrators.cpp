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
using Seeded = contract::Outcome<AdministratorsSeeded>;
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

bool contains(const std::vector<std::string>& all, const std::string& one) { return std::find(all.begin(), all.end(), one) != all.end(); }

const UserEntry* entry_at(const UserEntries& all, std::string_view key) {
  for (const auto& one : all.entries)
    if (one.key == key) return &one;
  return nullptr;
}

// A removed administrator counts: a seed from settings would not know that its name was stopped.
bool held_administrators(const UserEntries& old) {
  const auto of_one = [](std::string_view key) { return records::is_administrator(key) || key.starts_with(records::stopped_prefix); };
  return std::any_of(old.entries.begin(), old.entries.end(), [&](const auto& entry) { return of_one(entry.key); }) ||
         std::any_of(old.removed.begin(), old.removed.end(), of_one);
}

bool grants_any(const InForce& judged) {
  return std::any_of(judged.settings.begin(), judged.settings.end(), [](const auto& one) { return one.standing == JudgedSetting::Standing::granted; });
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

  // The administrators a seed writes, and how many; none written twice, and none that has a record or a removal.
  std::pair<std::vector<UserWrite>, size_t> seeds(const AdministratorsSeed& from, SeedJudged judged, const UserEntries& now) DANNAN_EXCLUDES(turn) {
    std::vector<UserWrite> writes;
    size_t administrators = 0;
    const auto write = [&](std::string key, std::string value) {
      if (entry_at(now, key) || contains(now.removed, key)) return;
      if (records::is_administrator(key)) ++administrators;
      writes.push_back(UserWrite::put_new(std::move(key), std::move(value)));
    };
    if (judged == SeedJudged::carrying) {
      for (const auto& entry : from.old->entries) {
        // As they stand, one this version cannot read included.
        if (records::is_administrator(entry.key)) write(records::carried_key_of(sha3_256, from.founding, entry.key), entry.value);
        if (entry.key.starts_with(records::stopped_prefix)) write(entry.key, entry.value);
      }
    } else if (judged == SeedJudged::seeding) {
      contract::Lock one(turn);
      // Judged as at a sign-in, so that what is written is what would be granted: not a stopped name, nor one twice.
      const auto settings = judge(now, settings_users, settings_tokens, sha3_256);
      const auto granted = [&](size_t at) { return settings.settings.at(at).standing == JudgedSetting::Standing::granted; };
      const auto seed_one = [&](Administrator who, const std::string& shown) {
        who.made_unix_ms = wall.unix_ms();
        try {
          auto value = records::value_of(who);
          write(records::seeded_key_of(sha3_256, from.founding, who), std::move(value));
        } catch (const std::invalid_argument& e) {
          logger.warn("the setting of " + shown + " is not seeded: " + e.what());
        }
      };
      for (size_t i = 0; i < settings_users.size(); ++i) {
        const auto& user = settings_users[i];
        if (granted(i)) seed_one({AdministratorKind::user, user.username, user.stored, {}, user.subject, user.name, user.scopes, 0}, user.username);
      }
      for (size_t i = 0; i < settings_tokens.size(); ++i) {
        const auto& token = settings_tokens[i];
        if (granted(settings_users.size() + i))
          seed_one({AdministratorKind::token, {}, {}, token.digest, token.subject, token.name, token.scopes, 0}, token.subject);
      }
    }
    return {std::move(writes), administrators};
  }

  void seed_judged(const AdministratorsSeed& from, SeedJudged judged, contract::Deadline deadline, contract::Executor to, contract::Done<Seeded> done) {
    UserEntries now;
    {
      contract::Lock lock(mutex);
      now = *held;
    }
    auto [writes, count] = seeds(from, judged, now);
    writes.push_back(UserWrite::put_new(std::string(records::seeded_key), records::seeded_value(wall.unix_ms())));
    change(std::string(records::seeded_key), std::move(writes), deadline, std::move(to), [judged, administrators = count, done = std::move(done)](Changed out) {
      if (!out.ok()) return done(Seeded::failure(out.fault, std::move(out.message), {judged, 0, out.value.spread, false}));
      done(Seeded::success({judged, administrators, out.value.spread, false}));
    });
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
    unreadable = std::find(_state->in_force.unreadable.begin(), _state->in_force.unreadable.end(), key) != _state->in_force.unreadable.end();
    for (const auto& one : _state->in_force.administrators)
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

void ClusterAdministrators::seed(AdministratorsSeed from, contract::Deadline deadline, contract::Executor executor, contract::Done<Seeded> done) {
  const auto answer = [&](Seeded out) { contract::answer_now(executor, std::move(done), std::move(out)); };
  std::optional<UserEntries> held;
  InForce in_force;
  {
    contract::Lock lock(_state->mutex);
    held = _state->held;
    in_force = _state->in_force;
  }
  if (!held) return answer(Seeded::failure(Fault::unavailable, "the administrators have not been read on this node yet"));
  const auto* mark = entry_at(*held, records::seed_judged_key);
  const auto judged = records::judged_of(mark ? std::string_view(mark->value) : std::string_view());
  if (entry_at(*held, records::seeded_key)) return answer(Seeded::success({judged, 0, {0, 0}, true}));
  if (mark && !judged) return answer(Seeded::failure(Fault::refused, "this version cannot read how the seed was judged"));
  if (judged == SeedJudged::carrying && !from.old)
    return answer(Seeded::failure(Fault::invalid, "the seed was judged to carry administrators over, and the old state's were not given"));
  if (judged) return _state->seed_judged(from, *judged, deadline, std::move(executor), std::move(done));

  const auto now_judged = from.old && held_administrators(*from.old) ? SeedJudged::carrying : grants_any(in_force) ? SeedJudged::seeding : SeedJudged::nothing;
  std::string key(records::seed_judged_key);
  std::vector<UserWrite> writes{UserWrite::put_new(key, records::judged_value(now_judged))};
  _state->change(std::move(key), std::move(writes), deadline, executor,
                 [state = _state, from = std::move(from), now_judged, deadline, executor, done = std::move(done)](Changed out) mutable {
                   if (!out.ok()) return done(Seeded::failure(out.fault, std::move(out.message), {now_judged, 0, out.value.spread, false}));
                   state->seed_judged(from, now_judged, deadline, std::move(executor), std::move(done));
                 });
}

}  // namespace dannan::admin
