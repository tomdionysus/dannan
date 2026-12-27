//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/break_glass.h"

#include <span>
#include <utility>

#include "dannan/encoding/base.h"
#include "dannan/json/json.h"

namespace dannan::admin {

namespace {

constexpr int64_t version = 1;

net::Bytes bytes_of(const json::array& users, const json::array& tokens, uint64_t unnamed) {
  json::object object;
  object["v"] = version;
  object["users"] = users;
  object["tokens"] = tokens;
  object["unnamed"] = unnamed;
  const auto bytes = json::to_bytes(object);
  return {bytes.begin(), bytes.end()};
}

bool names_in(const json::object& from, std::string_view field, std::vector<std::string>& into) {
  const auto* found = from.if_contains(field);
  if (!found || !found->is_array()) return false;
  for (const auto& one : found->as_array()) {
    if (!one.is_string()) return false;
    const std::string_view text = one.as_string();
    into.emplace_back(text);
  }
  return true;
}

bool read(const net::Bytes& value, BreakGlass& into) {
  const auto parsed = json::parse(std::span<const uint8_t>(value));
  if (!parsed || !parsed->is_object()) return false;
  const auto& object = parsed->as_object();
  const auto* v = object.if_contains("v");
  if (!v || !v->is_int64() || v->as_int64() != version) return false;
  // Read back as an int64 where it fits one.
  const auto* unnamed = object.if_contains("unnamed");
  if (!unnamed || !unnamed->is_int64() || unnamed->as_int64() < 0) return false;
  into.unnamed = static_cast<uint64_t>(unnamed->as_int64());
  return names_in(object, "users", into.users) && names_in(object, "tokens", into.tokens);
}

}  // namespace

std::string break_glass_advert(std::string_view service) { return "dannan.admin.break-glass." + std::string(service); }

std::optional<net::Bytes> break_glass_told(const InForce& in_force) {
  json::array users;
  json::array tokens;
  uint64_t unnamed = 0;
  bool any = false;
  for (const auto& setting : in_force.settings) {
    if (setting.standing != JudgedSetting::Standing::granted) continue;
    any = true;
    auto& names = setting.kind == AdministratorKind::user ? users : tokens;
    const bool fit = encoding::valid_utf8(setting.who);
    if (fit) names.emplace_back(setting.who);
    // Measured with the longest count there may be, so that a later one never makes it too long.
    if (fit && bytes_of(users, tokens, in_force.settings.size()).size() <= membership::max_advert_value) continue;
    if (fit) names.pop_back();
    ++unnamed;
  }
  if (!any) return std::nullopt;
  return bytes_of(users, tokens, unnamed);
}

std::vector<BreakGlass> break_glass_in(const std::vector<membership::NodeRecord>& roster, std::string_view service) {
  const auto key = break_glass_advert(service);
  std::vector<BreakGlass> out;
  for (const auto& node : roster) {
    const auto found = node.adverts.find(key);
    if (found == node.adverts.end()) continue;
    BreakGlass one;
    if (!read(found->second, one)) {
      one = {};
      one.unreadable = true;
    }
    one.node = node.id;
    out.push_back(std::move(one));
  }
  return out;
}

}  // namespace dannan::admin
