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

bool known_source(uint8_t source) {
  return source >= static_cast<uint8_t>(WeightSource::operator_set) && source <= static_cast<uint8_t>(WeightSource::fallback);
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
    out.u8(static_cast<uint8_t>(member.weight_source));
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
  out.members.reserve(std::min<size_t>(count, in.remaining() / 46));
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
    const auto source = in.u8();
    if (!known_source(source)) throw net::DecodeError("a roster member's weight from source " + std::to_string(source));
    member.weight_source = static_cast<WeightSource>(source);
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
    out.members.push_back(RosterMember{joining.id, 1, MemberState::active, joining.weight, joining.domain, 1, joining.weight_source});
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
    existing->weight_source = member.weight_source;
    existing->since = out.version;
    return out;
  }
  if (out.members.size() >= max_roster_members) throw std::invalid_argument("a roster holds at most " + std::to_string(max_roster_members) + " members");
  const auto at =
      std::lower_bound(out.members.begin(), out.members.end(), member.id, [](const RosterMember& m, const identity::NodeId& i) { return m.id < i; });
  out.members.insert(at, RosterMember{member.id, 1, MemberState::active, member.weight, member.domain, out.version, member.weight_source});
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

std::optional<Roster> with_weight(const Roster& roster, const identity::NodeId& id, uint64_t weight, WeightSource source) {
  Roster out = roster;
  auto* member = changeable(out, id);
  if (!member || (member->weight == weight && member->weight_source == source)) return std::nullopt;
  ++out.version;
  member->weight = weight;
  member->weight_source = source;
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

namespace {
constexpr std::array<uint8_t, 4> proposal_mark{'D', 'N', 'R', 'P'};
constexpr uint8_t proposal_format = 1;

// FNV-1a over the id: a tie-break every platform computes alike.
uint64_t tie(const identity::NodeId& id) {
  uint64_t out = 14695981039346656037ull;
  for (const auto b : id.bytes) {
    out ^= b;
    out *= 1099511628211ull;
  }
  return out;
}
}  // namespace

net::Bytes encode(const Proposal& proposal) {
  check_domain(proposal.domain);
  net::Writer out;
  out.raw(proposal_mark);
  out.u8(proposal_format);
  out.u64(proposal.weight);
  out.u8(static_cast<uint8_t>(proposal.weight_source));
  out.string(proposal.domain);
  return out.take();
}

Proposal decode_proposal(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  if (in.fixed<4>() != proposal_mark) throw net::DecodeError("not a roster proposal: the mark is wrong");
  if (const auto got = in.u8(); got != proposal_format)
    throw net::DecodeError("a roster proposal of format " + std::to_string(got) + ", not " + std::to_string(proposal_format));
  Proposal out;
  out.weight = in.u64();
  const auto source = in.u8();
  if (!known_source(source)) throw net::DecodeError("a roster proposal's weight from source " + std::to_string(source));
  out.weight_source = static_cast<WeightSource>(source);
  out.domain = in.string(max_roster_domain);
  in.finish();
  return out;
}

std::vector<uint8_t> served_name(const identity::NodeId& node) {
  const std::string text = "served/" + identity::to_string(node);
  return {text.begin(), text.end()};
}

uint32_t roster_slot(std::span<const uint8_t>, uint32_t) { return 0; }

std::vector<identity::NodeId> roster_set(const Roster& roster, size_t max) {
  std::vector<const RosterMember*> serving;
  for (const auto& member : roster.members)
    if (member.state != MemberState::retired && member.weight > 0) serving.push_back(&member);
  if (serving.size() > max) {
    std::sort(serving.begin(), serving.end(), [](const RosterMember* a, const RosterMember* b) {
      if (a->weight != b->weight) return a->weight > b->weight;
      const auto ta = tie(a->id), tb = tie(b->id);
      return ta != tb ? ta < tb : a->id < b->id;
    });
    serving.resize(max);
  }
  std::vector<identity::NodeId> out;
  out.reserve(serving.size());
  for (const auto* member : serving) out.push_back(member->id);
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace dannan::placement
