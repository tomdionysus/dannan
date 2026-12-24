//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster.h"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace dannan::placement {
namespace {

constexpr std::array<uint8_t, 4> mark{'D', 'N', 'R', 'S'};
constexpr uint8_t format = 1;

void check_domain(const std::string& domain) {
  if (domain.size() > max_roster_domain)
    throw std::invalid_argument("a roster member's failure domain is longer than " + std::to_string(max_roster_domain) + " bytes");
}

bool known(uint8_t state) { return state >= static_cast<uint8_t>(MemberState::active) && state <= static_cast<uint8_t>(MemberState::retired); }

RosterMember* find_in(Roster& roster, const identity::NodeId& id) {
  const auto at = std::lower_bound(roster.members.begin(), roster.members.end(), id, [](const RosterMember& m, const identity::NodeId& i) { return m.id < i; });
  return at != roster.members.end() && at->id == id ? &*at : nullptr;
}

// A member that may change: in the roster and not retired.
RosterMember* changeable(Roster& roster, const identity::NodeId& id) {
  auto* member = find_in(roster, id);
  return member && member->state != MemberState::retired ? member : nullptr;
}

}  // namespace

const RosterMember* Roster::find(const identity::NodeId& id) const {
  const auto at = std::lower_bound(members.begin(), members.end(), id, [](const RosterMember& m, const identity::NodeId& i) { return m.id < i; });
  return at != members.end() && at->id == id ? &*at : nullptr;
}

std::vector<identity::NodeId> Roster::in_state(MemberState state) const {
  std::vector<identity::NodeId> out;
  for (const auto& member : members)
    if (member.state == state) out.push_back(member.id);
  return out;
}

net::Bytes encode(const Roster& roster) {
  net::Writer out;
  out.raw(mark);
  out.u8(format);
  out.u64(roster.version);
  out.u32(static_cast<uint32_t>(roster.members.size()));
  for (const auto& member : roster.members) {
    out.fixed(member.id.bytes);
    out.u64(member.incarnation);
    out.u8(static_cast<uint8_t>(member.state));
    out.u64(member.weight);
    out.string(member.domain);
    out.u64(member.since);
  }
  return out.take();
}

Roster decode(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  if (in.fixed<4>() != mark) throw net::DecodeError("not a roster: the mark is wrong");
  if (const auto got = in.u8(); got != format) throw net::DecodeError("a roster of format " + std::to_string(got) + ", not " + std::to_string(format));
  Roster out;
  out.version = in.u64();
  const auto count = in.u32();
  if (count > max_roster_members) throw net::DecodeError("a roster of " + std::to_string(count) + " members, past " + std::to_string(max_roster_members));
  out.members.reserve(std::min<size_t>(count, in.remaining() / 45));
  for (uint32_t i = 0; i < count; ++i) {
    RosterMember member;
    member.id.bytes = in.fixed<16>();
    if (!out.members.empty() && !(out.members.back().id < member.id)) throw net::DecodeError("a roster's members are out of order or named twice");
    member.incarnation = in.u64();
    if (member.incarnation == 0) throw net::DecodeError("a roster member at incarnation 0");
    const auto state = in.u8();
    if (!known(state)) throw net::DecodeError("a roster member in state " + std::to_string(state));
    member.state = static_cast<MemberState>(state);
    member.weight = in.u64();
    member.domain = in.string(max_roster_domain);
    member.since = in.u64();
    if (member.since > out.version) throw net::DecodeError("a roster member set at a version past the roster's");
    out.members.push_back(std::move(member));
  }
  in.finish();
  return out;
}

Roster founded(const std::vector<Joining>& members) {
  if (members.empty()) throw std::invalid_argument("a roster is founded with at least one member");
  if (members.size() > max_roster_members) throw std::invalid_argument("a roster holds at most " + std::to_string(max_roster_members) + " members");
  Roster out;
  out.version = 1;
  for (const auto& joining : members) {
    check_domain(joining.domain);
    out.members.push_back(RosterMember{joining.id, 1, MemberState::active, joining.weight, joining.domain, 1});
  }
  std::sort(out.members.begin(), out.members.end(), [](const RosterMember& a, const RosterMember& b) { return a.id < b.id; });
  for (size_t i = 1; i < out.members.size(); ++i)
    if (out.members[i - 1].id == out.members[i].id) throw std::invalid_argument("a roster is founded with a member named twice");
  return out;
}

std::optional<Roster> joined(const Roster& roster, const Joining& member) {
  check_domain(member.domain);
  Roster out = roster;
  auto* existing = find_in(out, member.id);
  if (existing && existing->state != MemberState::retired) return std::nullopt;
  ++out.version;
  if (existing) {
    ++existing->incarnation;
    existing->state = MemberState::active;
    existing->weight = member.weight;
    existing->domain = member.domain;
    existing->since = out.version;
    return out;
  }
  if (out.members.size() >= max_roster_members) throw std::invalid_argument("a roster holds at most " + std::to_string(max_roster_members) + " members");
  const auto at =
      std::lower_bound(out.members.begin(), out.members.end(), member.id, [](const RosterMember& m, const identity::NodeId& i) { return m.id < i; });
  out.members.insert(at, RosterMember{member.id, 1, MemberState::active, member.weight, member.domain, out.version});
  return out;
}

std::optional<Roster> with_state(const Roster& roster, const identity::NodeId& id, MemberState state) {
  Roster out = roster;
  auto* member = changeable(out, id);
  if (!member || member->state == state) return std::nullopt;
  ++out.version;
  member->state = state;
  member->since = out.version;
  return out;
}

std::optional<Roster> with_weight(const Roster& roster, const identity::NodeId& id, uint64_t weight, WeightSource) {
  Roster out = roster;
  auto* member = changeable(out, id);
  if (!member || member->weight == weight) return std::nullopt;
  ++out.version;
  member->weight = weight;
  return out;
}

std::optional<Roster> with_domain(const Roster& roster, const identity::NodeId& id, std::string domain) {
  check_domain(domain);
  Roster out = roster;
  auto* member = changeable(out, id);
  if (!member || member->domain == domain) return std::nullopt;
  ++out.version;
  member->domain = std::move(domain);
  return out;
}

net::Bytes encode(const Proposal&) { return {}; }
Proposal decode_proposal(std::span<const uint8_t>) { throw net::DecodeError("not yet"); }
std::vector<uint8_t> served_name(const identity::NodeId&) { return {}; }
uint32_t roster_slot(std::span<const uint8_t>, uint32_t) { return 0; }
std::vector<identity::NodeId> roster_set(const Roster&, size_t) { return {}; }

}  // namespace dannan::placement
