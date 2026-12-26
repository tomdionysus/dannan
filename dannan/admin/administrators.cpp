//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/administrators.h"

#include <algorithm>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "dannan/crypto/algorithm.h"
#include "dannan/encoding/base.h"
#include "dannan/json/json.h"

namespace dannan::admin {

namespace records {

namespace {

constexpr size_t id_bytes = 16;
constexpr size_t digest_bytes = 32;
constexpr size_t username_most = 256;
constexpr int64_t version = 1;

std::span<const uint8_t> bytes_of(std::string_view text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

// Each part behind its length, so no two lists of parts give the same input.
crypto::Bytes derive(const crypto::Hash& hash, std::initializer_list<std::span<const uint8_t>> parts) {
  if (hash.id() != crypto::algorithm::sha3_256 || hash.size() != digest_bytes)
    throw std::invalid_argument("an administrator's keys are derived with SHA3-256, and this hash is another");
  auto state = hash.begin();
  for (const auto part : parts) {
    crypto::Bytes length;
    for (size_t i = 0; i < 8; ++i) length.push_back(static_cast<uint8_t>(static_cast<uint64_t>(part.size()) >> (8 * i)));
    state->update(length);
    state->update(part);
  }
  return state->finish();
}

std::string administrator_key(std::span<const uint8_t> id) { return std::string(administrator_prefix) + encoding::hex(id.first(id_bytes)); }

std::string_view kind_name(AdministratorKind kind) { return kind == AdministratorKind::user ? "user" : "token"; }

// What it signs in by: the username, or the token's hash.
std::span<const uint8_t> sign_in_of(const Administrator& who) {
  const bool user = who.kind == AdministratorKind::user;
  const auto what = user ? bytes_of(who.username) : std::span<const uint8_t>(who.digest);
  if (what.empty()) throw std::invalid_argument(user ? "an administrator without a username" : "an administrator without a token's hash");
  return what;
}

// Null when it is fit to write, else what is wrong.
const char* wrong_with(const Administrator& who) {
  if (who.subject.empty()) return "no subject";
  if (!encoding::valid_utf8(who.subject)) return "a subject that is not UTF-8";
  if (who.name && !encoding::valid_utf8(*who.name)) return "a name that is not UTF-8";
  for (const auto& scope : who.scopes)
    if (!encoding::valid_utf8(scope)) return "a scope that is not UTF-8";
  if (who.kind == AdministratorKind::token) return who.digest.size() == digest_bytes ? nullptr : "a token's hash that is not 32 bytes";
  if (who.username.empty() || who.username.size() > username_most) return "a username that is not 1 to 256 bytes";
  if (!encoding::valid_utf8(who.username)) return "a username that is not UTF-8";
  if (who.stored.empty()) return "no stored form";
  return encoding::valid_utf8(who.stored) ? nullptr : "a stored form that is not UTF-8";
}

std::string text_of(const json::object& from) {
  const auto bytes = json::to_bytes(from);
  return {bytes.begin(), bytes.end()};
}

// The object a value holds, when it is one of this version.
std::optional<json::object> object_of(std::string_view value, std::string& why) {
  const auto parsed = json::parse(value);
  if (!parsed || !parsed->is_object()) {
    why = "not a JSON object";
    return std::nullopt;
  }
  const auto& object = parsed->as_object();
  const auto* v = object.if_contains("v");
  if (!v || !v->is_int64() || v->as_int64() != version) {
    why = "not of a version this node reads";
    return std::nullopt;
  }
  return object;
}

std::optional<std::string> string_in(const json::object& from, std::string_view field) {
  const auto* found = from.if_contains(field);
  if (!found || !found->is_string()) return std::nullopt;
  const std::string_view text = found->as_string();
  return std::string(text);
}

std::string dated(std::string_view field, uint64_t unix_ms) {
  json::object object;
  object["v"] = version;
  object[field] = unix_ms;
  return text_of(object);
}

}  // namespace

std::string new_key(crypto::Entropy& entropy) {
  crypto::Bytes id(id_bytes);
  entropy.fill(id);
  return administrator_key(id);
}

std::string seeded_key_of(const crypto::Hash& sha3_256, std::span<const uint8_t> founding, const Administrator& who) {
  return administrator_key(derive(sha3_256, {bytes_of("dannan administrator seeded"), founding, bytes_of(kind_name(who.kind)), sign_in_of(who)}));
}

std::string carried_key_of(const crypto::Hash& sha3_256, std::span<const uint8_t> founding, std::string_view old_key) {
  if (old_key.empty()) throw std::invalid_argument("an administrator carried over from no key");
  return administrator_key(derive(sha3_256, {bytes_of("dannan administrator carried"), founding, bytes_of(old_key)}));
}

std::string stopped_key_of(const crypto::Hash& sha3_256, const Administrator& who) {
  const auto kind = kind_name(who.kind);
  return "stopped/" + std::string(kind) + "/" + encoding::hex(derive(sha3_256, {bytes_of("dannan setting stopped"), bytes_of(kind), sign_in_of(who)}));
}

bool is_administrator(std::string_view key) noexcept {
  if (!key.starts_with(administrator_prefix)) return false;
  key.remove_prefix(administrator_prefix.size());
  return key.size() == 2 * id_bytes && std::all_of(key.begin(), key.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string value_of(const Administrator& who, std::string_view over) {
  if (const auto* wrong = wrong_with(who)) throw std::invalid_argument(std::string("an administrator with ") + wrong);
  json::object object;
  if (!over.empty()) {
    std::string why;
    if (auto older = object_of(over, why)) object = std::move(*older);
  }
  // Those the new one may lack.
  for (const std::string_view field : {"username", "argon2id", "sha3_256", "name"}) object.erase(field);
  object["v"] = version;
  object["kind"] = kind_name(who.kind);
  if (who.kind == AdministratorKind::user) {
    object["username"] = who.username;
    object["argon2id"] = who.stored;
  } else {
    object["sha3_256"] = encoding::hex(who.digest);
  }
  object["subject"] = who.subject;
  if (who.name) object["name"] = *who.name;
  json::array scopes;
  for (const auto& scope : who.scopes) scopes.emplace_back(scope);
  object["scopes"] = std::move(scopes);
  object["made_unix_ms"] = who.made_unix_ms;
  return text_of(object);
}

std::optional<Administrator> administrator_of(std::string_view value, std::string* why) {
  const auto refuse = [&](std::string what) -> std::optional<Administrator> {
    if (why) *why = std::move(what);
    return std::nullopt;
  };
  std::string wrong;
  const auto object = object_of(value, wrong);
  if (!object) return refuse(std::move(wrong));

  Administrator who;
  const auto kind = string_in(*object, "kind");
  if (kind == "user") {
    who.username = string_in(*object, "username").value_or("");
    who.stored = string_in(*object, "argon2id").value_or("");
  } else if (kind == "token") {
    who.kind = AdministratorKind::token;
    if (auto digest = encoding::unhex(string_in(*object, "sha3_256").value_or(""))) who.digest = std::move(*digest);
  } else {
    return refuse("neither a user nor a token");
  }
  who.subject = string_in(*object, "subject").value_or("");
  if (object->contains("name")) {
    who.name = string_in(*object, "name");
    if (!who.name) return refuse("a name that is not text");
  }
  const auto* scopes = object->if_contains("scopes");
  if (!scopes || !scopes->is_array()) return refuse("scopes that are not a list");
  for (const auto& scope : scopes->as_array()) {
    if (!scope.is_string()) return refuse("a scope that is not text");
    const std::string_view text = scope.as_string();
    who.scopes.emplace_back(text);
  }
  // Read back as an int64 where it fits one.
  const auto* made = object->if_contains("made_unix_ms");
  if (made && made->is_uint64()) {
    who.made_unix_ms = made->as_uint64();
  } else if (made && made->is_int64() && made->as_int64() >= 0) {
    who.made_unix_ms = static_cast<uint64_t>(made->as_int64());
  } else {
    return refuse("no time it was made");
  }
  if (const auto* unfit = wrong_with(who)) return refuse(unfit);
  return who;
}

std::string stopped_value(uint64_t unix_ms) { return dated("stopped_unix_ms", unix_ms); }

std::string judged_value(SeedJudged judged) {
  json::object object;
  object["v"] = version;
  object["judged"] = judged == SeedJudged::seeding ? "seeding" : judged == SeedJudged::carrying ? "carrying over" : "nothing to seed";
  return text_of(object);
}

std::optional<SeedJudged> judged_of(std::string_view value) {
  std::string why;
  const auto object = object_of(value, why);
  if (!object) return std::nullopt;
  const auto name = string_in(*object, "judged");
  if (name == "seeding") return SeedJudged::seeding;
  if (name == "carrying over") return SeedJudged::carrying;
  if (name == "nothing to seed") return SeedJudged::nothing;
  return std::nullopt;
}

std::string seeded_value(uint64_t unix_ms) { return dated("seeded_unix_ms", unix_ms); }

}  // namespace records

namespace {

// One name or token's hash, of its kind.
using SignIn = std::pair<AdministratorKind, std::string>;

SignIn sign_in(const Administrator& who) {
  return {who.kind, who.kind == AdministratorKind::user ? who.username : std::string(who.digest.begin(), who.digest.end())};
}

// Marks every administrator but the first made of each name or token, and returns those taken.
std::set<SignIn> mark(std::vector<HeldAdministrator>& administrators) {
  std::vector<HeldAdministrator*> order;
  for (auto& held : administrators) order.push_back(&held);
  std::sort(order.begin(), order.end(),
            [](const auto* a, const auto* b) { return std::tie(a->who.made_unix_ms, a->key) < std::tie(b->who.made_unix_ms, b->key); });
  std::set<SignIn> taken;
  for (auto* held : order) held->marked = !taken.insert(sign_in(held->who)).second;
  return taken;
}

}  // namespace

InForce judge(const UserEntries& held, const std::vector<User>& users, const std::vector<Token>& tokens, const crypto::Hash& sha3_256) {
  InForce out;
  std::set<std::string> written;
  for (const auto& entry : held.entries) {
    written.insert(entry.key);
    if (!records::is_administrator(entry.key)) continue;
    if (auto who = records::administrator_of(entry.value))
      out.administrators.push_back({entry.key, entry.version, std::move(*who), false});
    else
      out.unreadable.push_back(entry.key);
  }
  const auto taken = mark(out.administrators);
  for (const auto& [key, version, who, marked] : out.administrators) {
    if (marked) continue;
    if (who.kind == AdministratorKind::user)
      out.users.push_back({who.username, who.subject, who.name, who.stored, who.scopes});
    else
      out.tokens.push_back({who.subject, who.name, who.digest, who.scopes});
  }

  std::set<SignIn> seen;
  // Whether the setting grants; it is noted either way.
  const auto grants = [&](const Administrator& who, std::string shown, bool usable) {
    using Standing = JudgedSetting::Standing;
    auto standing = Standing::granted;
    if (!usable)
      standing = Standing::unusable;
    else if (!seen.insert(sign_in(who)).second)
      standing = Standing::repeated;
    else if (taken.contains(sign_in(who)))
      standing = Standing::held;
    else if (written.contains(records::stopped_key_of(sha3_256, who)))
      standing = Standing::stopped;
    out.settings.push_back({who.kind, std::move(shown), standing});
    return standing == Standing::granted;
  };
  for (const auto& user : users) {
    Administrator who;
    who.username = user.username;
    if (grants(who, user.username, !user.username.empty() && user.username.size() <= records::username_most)) out.users.push_back(user);
  }
  for (const auto& token : tokens) {
    Administrator who;
    who.kind = AdministratorKind::token;
    who.digest = token.digest;
    if (grants(who, token.subject, !token.subject.empty() && token.digest.size() == records::digest_bytes)) out.tokens.push_back(token);
  }
  return out;
}

}  // namespace dannan::admin
