//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/administrators_routes.h"

#include <algorithm>
#include <array>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/http/field.hpp>
#include <exception>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dannan/admin/break_glass.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/encoding/base.h"
#include "dannan/identity/crypto.h"

namespace dannan::admin {

namespace {

using contract::Fault;

constexpr size_t token_bytes = 32;
constexpr const char* pattern = "/api/v1/administrators";

std::span<const uint8_t> bytes_of(std::string_view text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

std::string id_of(std::string_view key) { return std::string(key.substr(records::administrator_prefix.size())); }

// A version is the store's own bytes, so its tag is their hex.
std::string tag_of(std::string_view version) { return "\"" + encoding::hex(bytes_of(version)) + "\""; }

const char* kind_name(AdministratorKind kind) { return kind == AdministratorKind::user ? "user" : "token"; }

const char* standing_name(JudgedSetting::Standing standing) {
  switch (standing) {
    case JudgedSetting::Standing::granted:
      return "granted";
    case JudgedSetting::Standing::held:
      return "held";
    case JudgedSetting::Standing::stopped:
      return "stopped";
    case JudgedSetting::Standing::repeated:
      return "repeated";
    case JudgedSetting::Standing::unusable:
      break;
  }
  return "unusable";
}

json::array texts(const std::vector<std::string>& all) {
  json::array out;
  for (const auto& one : all) out.push_back(json::string(one));
  return out;
}

// What an administrator is, its stored form and its hash left out.
json::object shown(const HeldAdministrator& held) {
  const auto& who = held.who;
  json::object out;
  out["id"] = id_of(held.key);
  out["kind"] = kind_name(who.kind);
  out["username"] = who.kind == AdministratorKind::user ? json::value(json::string(who.username)) : json::value(nullptr);
  out["subject"] = who.subject;
  out["name"] = who.name ? json::value(json::string(*who.name)) : json::value(nullptr);
  out["scopes"] = texts(who.scopes);
  out["made_unix_ms"] = who.made_unix_ms;
  out["marked"] = held.marked;
  out["etag"] = tag_of(held.version);
  return out;
}

const HeldAdministrator* held_at(const InForce& in_force, std::string_view key) {
  const auto found = std::find_if(in_force.administrators.begin(), in_force.administrators.end(), [&](const auto& one) { return one.key == key; });
  return found == in_force.administrators.end() ? nullptr : &*found;
}

bool contains(const std::vector<std::string>& all, std::string_view one) { return std::find(all.begin(), all.end(), one) != all.end(); }

std::string text_in(const json::object& body, std::string_view field) {
  const auto* value = body.if_contains(field);
  return value && value->is_string() ? std::string(std::string_view(value->as_string())) : std::string();
}

// Every item a string, or nothing.
std::optional<std::vector<std::string>> scopes_in(const json::value& value) {
  std::vector<std::string> out;
  for (const auto& one : value.as_array()) {
    if (!one.is_string()) return std::nullopt;
    out.emplace_back(std::string_view(one.as_string()));
  }
  return out;
}

std::string key_in(const Call& call) { return std::string(records::administrator_prefix) + call.exchange()->parameters().at("id"); }

http::Headers tagged(const HeldAdministrator& held) {
  http::Headers headers;
  headers.set(boost::beast::http::field::etag, tag_of(held.version));
  return headers;
}

bool plain(const Call& call) {
  if (call.exchange()->scheme() == "https") return false;
  const auto from = call.exchange()->client();
  if (from.is_loopback()) return false;
  return !(from.is_v6() && from.to_v6().is_v4_mapped() && boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, from.to_v6()).is_loopback());
}

}  // namespace

AdministratorsRoutes::AdministratorsRoutes(AdministratorsRoutesOptions options, Api& api, ClusterAdministrators& administrators, Roster roster,
                                           const crypto::PasswordHash& password_hash, const crypto::Hash& sha3_256, crypto::Entropy& entropy,
                                           boost::asio::any_io_executor hashing, status::ScopedLogger logger)
    : _options(std::move(options)),
      _service(api.service()),
      _administrators(administrators),
      _roster(std::move(roster)),
      _password_hash(password_hash),
      _sha3_256(sha3_256),
      _entropy(entropy),
      _hashing(std::move(hashing)),
      _logger(std::move(logger)) {
  if (_sha3_256.id() != crypto::algorithm::sha3_256) throw std::invalid_argument("admin: a token is kept as its SHA3-256, not another hash");
  if (!_roster) throw std::invalid_argument("admin: the administrators' routes need the roster");
  if (_options.password_bytes == 0) throw std::invalid_argument("admin: the longest password taken must be at least 1 byte");

  const auto scope = _service + ":admin";
  const std::string item = std::string(pattern) + "/{id}";
  RouteOptions reading;
  reading.head = true;
  reading.summary = "the administrators of the cluster, as this node knows them";
  api.add(http::Verb::get, pattern, scope, [this](std::shared_ptr<Call> call) { list(call); }, reading);
  reading.summary = "one administrator";
  api.add(http::Verb::get, item, scope, [this](std::shared_ptr<Call> call) { one(call); }, reading);
  RouteOptions changing;
  changing.acr_values = _options.acr_values;
  changing.max_age = _options.max_age;
  changing.summary = "add an administrator: a user, or a token that is shown once";
  api.add(http::Verb::post, pattern, scope, [this](std::shared_ptr<Call> call) { add(call); }, changing);
  changing.summary = "edit an administrator";
  api.add(http::Verb::patch, item, scope, [this](std::shared_ptr<Call> call) { edit(call); }, changing);
  changing.summary = "remove an administrator, for good and on every node";
  api.add(http::Verb::delete_, item, scope, [this](std::shared_ptr<Call> call) { remove(call); }, changing);
}

void AdministratorsRoutes::list(const std::shared_ptr<Call>& call) const {
  const auto now = _administrators.now();
  json::array items;
  for (const auto& held : now.in_force.administrators) items.push_back(shown(held));
  json::array unreadable;
  for (const auto& key : now.in_force.unreadable) unreadable.push_back(json::string(id_of(key)));
  json::array settings;
  for (const auto& one : now.in_force.settings)
    settings.push_back(json::object{{"kind", kind_name(one.kind)}, {"who", one.who}, {"standing", standing_name(one.standing)}});
  json::array break_glass;
  for (const auto& node : break_glass_in(_roster(), _service))
    break_glass.push_back(json::object{{"node", identity::to_string(node.node)},
                                       {"users", texts(node.users)},
                                       {"tokens", texts(node.tokens)},
                                       {"unnamed", node.unnamed},
                                       {"unreadable", node.unreadable}});
  json::object out;
  out["items"] = std::move(items);
  out["next"] = nullptr;
  out["read"] = now.read;
  out["behind"] = now.behind;
  out["unreadable"] = std::move(unreadable);
  out["settings"] = std::move(settings);
  out["break_glass"] = std::move(break_glass);
  call->respond(http::Status::ok, out);
}

void AdministratorsRoutes::one(const std::shared_ptr<Call>& call) const {
  const auto key = key_in(*call);
  const auto now = _administrators.now();
  if (const auto* held = held_at(now.in_force, key)) {
    call->respond(http::Status::ok, shown(*held), tagged(*held));
    return;
  }
  if (!now.read) return refuse(*call, Changed::failure(Fault::unavailable, "the administrators have not been read on this node yet"));
  if (contains(now.in_force.unreadable, key)) return refuse(*call, Changed::failure(Fault::refused, "this version cannot read the administrator's record"));
  refuse(*call, Changed::failure(Fault::not_found, "no such administrator is known on this node"));
}

bool AdministratorsRoutes::admit_plain(Call& call) const {
  if (!_options.refuse_plain || !plain(call)) return true;
  _logger.warn("a change of the administrators from " + call.exchange()->client().to_string() + " over a listener without TLS was refused");
  call.refuse(Code::invalid(), "this listener has no TLS, and administrators are not changed over it");
  return false;
}

void AdministratorsRoutes::warn_plain(const Call& call, const std::string& what) const {
  if (plain(call))
    _logger.warn("an administrator's " + what + " crossed the network in the clear: " + call.exchange()->client().to_string() + " used a listener without TLS");
}

std::optional<crypto::Secret> AdministratorsRoutes::password_in(Call& call, json::object& body) const {
  auto& text = body.at("password").as_string();
  const auto size = text.size();
  crypto::Secret password(bytes_of(std::string_view(text.data(), size)));
  identity::cleanse(std::span(reinterpret_cast<uint8_t*>(text.data()), size));
  warn_plain(call, "password");
  if (size == 0 || size > _options.password_bytes) {
    call.refuse(Code::invalid(), "a password is from 1 to " + std::to_string(_options.password_bytes) + " bytes");
    return std::nullopt;
  }
  return password;
}

void AdministratorsRoutes::hash(const std::shared_ptr<Call>& call, crypto::Secret password, std::function<void(std::string stored)> then) {
  // Shared, so that the task can be copied and the secret is not.
  auto held = std::make_shared<crypto::Secret>(std::move(password));
  boost::asio::post(_hashing, [this, call, held = std::move(held), then = std::move(then)] {
    std::string stored;
    try {
      stored = _password_hash.hash(*held, _options.cost);
    } catch (const std::exception& e) {
      _logger.error(std::string("an administrator's password could not be hashed: ") + e.what());
      call->refuse(Code::internal(), "the password could not be hashed; nothing was changed");
      return;
    }
    then(std::move(stored));
  });
}

void AdministratorsRoutes::add(const std::shared_ptr<Call>& call) {
  // Before the body is read: a password this node will not take is not brought into its memory.
  if (!admit_plain(*call)) return;
  using Field = Call::Field;
  call->read_json({Field{"kind", json::kind::string, true}, Field{"subject", json::kind::string, true}, Field{"scopes", json::kind::array, true},
                   Field{"name", json::kind::null}, Field{"username", json::kind::string}, Field{"password", json::kind::string}},
                  [this, call](std::optional<json::object> body) {
                    if (!body) return;
                    std::optional<crypto::Secret> password;
                    if (body->contains("password") && !(password = password_in(*call, *body))) return;
                    const auto wrong = [&](const char* why) { call->refuse(Code::invalid(), why); };
                    Administrator who;
                    const auto kind = text_in(*body, "kind");
                    if (kind != "user" && kind != "token") return wrong("kind is user or token");
                    who.subject = text_in(*body, "subject");
                    auto scopes = scopes_in(body->at("scopes"));
                    if (!scopes) return wrong("scopes is a list of strings");
                    who.scopes = std::move(*scopes);
                    if (const auto* name = body->if_contains("name")) {
                      if (!name->is_string() && !name->is_null()) return wrong("name is a string or null");
                      if (auto text = text_in(*body, "name"); !text.empty()) who.name = std::move(text);
                    }
                    if (kind == "user") {
                      if (!body->contains("username") || !password) return wrong("a user needs a username and a password");
                      who.username = text_in(*body, "username");
                      hash(call, std::move(*password), [this, call, who](std::string stored) {
                        auto made = who;
                        made.stored = std::move(stored);
                        put(call, std::move(made), {});
                      });
                      return;
                    }
                    if (body->contains("username") || password) return wrong("a token has no username and no password");
                    std::array<uint8_t, token_bytes> drawn{};
                    _entropy.fill(drawn);
                    auto token = encoding::base64url(drawn);
                    identity::cleanse(drawn);
                    who.kind = AdministratorKind::token;
                    who.digest = _sha3_256.digest(bytes_of(token));
                    warn_plain(*call, "token");
                    put(call, std::move(who), std::move(token));
                  });
}

void AdministratorsRoutes::put(const std::shared_ptr<Call>& call, Administrator who, std::string token) {
  _administrators.add(std::move(who), _options.deadline, call->executor(),
                      [this, call, token = std::move(token)](Changed out) { answer(*call, out, http::Status::created, token); });
}

void AdministratorsRoutes::edit(const std::shared_ptr<Call>& call) {
  if (!admit_plain(*call)) return;
  using Field = Call::Field;
  call->read_json(
      {Field{"password", json::kind::string}, Field{"subject", json::kind::string}, Field{"name", json::kind::null}, Field{"scopes", json::kind::array}},
      [this, call](std::optional<json::object> body) {
        if (!body) return;
        std::optional<crypto::Secret> password;
        if (body->contains("password") && !(password = password_in(*call, *body))) return;
        if (body->empty()) {
          call->refuse(Code::invalid(), "an edit names at least one of password, subject, name and scopes");
          return;
        }
        AdministratorEdit edit;
        if (body->contains("subject")) edit.subject = text_in(*body, "subject");
        if (const auto* name = body->if_contains("name")) {
          if (!name->is_string() && !name->is_null()) {
            call->refuse(Code::invalid(), "name is a string or null");
            return;
          }
          edit.name = text_in(*body, "name");
        }
        if (const auto* scopes = body->if_contains("scopes")) {
          edit.scopes = scopes_in(*scopes);
          if (!edit.scopes) {
            call->refuse(Code::invalid(), "scopes is a list of strings");
            return;
          }
        }
        auto key = key_in(*call);
        // The version is taken before the hash, so what changes meanwhile is a conflict and is not written over.
        const auto now = _administrators.now();
        const auto* held = held_at(now.in_force, key);
        if (!call->if_held(held ? tag_of(held->version) : std::string())) return;
        if (contains(now.in_force.unreadable, key))
          return refuse(*call, Changed::failure(Fault::refused, "this version cannot read the administrator's record, and would lose what it holds"));
        auto version = held ? held->version : std::string();
        if (!password || !held || held->who.kind == AdministratorKind::token) {
          // A token has no password: the edit is refused by that name, and nothing is hashed for it.
          if (password) edit.stored = "none";
          return change(call, std::move(key), std::move(version), std::move(edit));
        }
        hash(call, std::move(*password), [this, call, key, version, edit](std::string stored) {
          auto whole = edit;
          whole.stored = std::move(stored);
          change(call, key, version, std::move(whole));
        });
      });
}

void AdministratorsRoutes::change(const std::shared_ptr<Call>& call, std::string key, std::string version, AdministratorEdit edit) {
  _administrators.edit(std::move(key), std::move(version), std::move(edit), _options.deadline, call->executor(),
                       [this, call](Changed out) { answer(*call, out, http::Status::ok, {}); });
}

void AdministratorsRoutes::remove(const std::shared_ptr<Call>& call) {
  auto key = key_in(*call);
  const auto now = _administrators.now();
  const auto* held = held_at(now.in_force, key);
  if (!call->if_held(held ? tag_of(held->version) : std::string())) return;
  _administrators.remove(std::move(key), _options.deadline, call->executor(), [this, call](Changed out) {
    if (!out.ok()) return refuse(*call, out);
    if (out.value.in_force_here)
      call->respond_spread(http::Status::no_content, {}, out.value.spread);
    else
      call->respond_spread(http::Status::ok, json::object{{"id", id_of(out.value.key)}, {"in_force_here", false}}, out.value.spread);
  });
}

void AdministratorsRoutes::answer(Call& call, const Changed& out, http::Status made, const std::string& token) const {
  if (!out.ok()) return refuse(call, out);
  json::object body{{"id", id_of(out.value.key)}};
  http::Headers headers;
  // What this node has not read back it does not show: it would be the administrator as it was.
  if (out.value.in_force_here) {
    const auto now = _administrators.now();
    if (const auto* held = held_at(now.in_force, out.value.key)) {
      body = shown(*held);
      headers = tagged(*held);
    }
  }
  body["in_force_here"] = out.value.in_force_here;
  if (!token.empty()) body["token"] = token;
  call.respond_spread(made, std::move(body), out.value.spread, std::move(headers));
}

void AdministratorsRoutes::refuse(Call& call, const Changed& out) const {
  // The id is told where the change may stand under it, so that it can be looked for.
  json::object evidence;
  if (!out.value.key.empty()) evidence["id"] = id_of(out.value.key);
  const auto code = [&] {
    switch (out.fault) {
      case Fault::not_found:
        return Code::not_found();
      case Fault::conflict:
        return Code::own(_service + ".not_held", http::Status::precondition_failed);
      case Fault::duplicate:
        return Code::duplicate();
      case Fault::invalid:
        return Code::invalid();
      case Fault::refused:
        return Code::own(_service + ".unreadable", http::Status::conflict);
      case Fault::unavailable:
        return Code::unavailable();
      case Fault::timed_out:
      case Fault::cancelled:
        return Code::timed_out();
      case Fault::none:
      case Fault::failed:
        break;
    }
    return Code::internal();
  }();
  call.refuse(code, out.message, {}, std::move(evidence));
}

}  // namespace dannan::admin
