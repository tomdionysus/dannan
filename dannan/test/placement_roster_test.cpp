//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The agreed roster's value (the placement paper, section 1): founded once, every change at the next
// version, a retired node back at its next incarnation, and a decoder that takes only what the
// encoder writes, since every node places from these bytes.

#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

#include "dannan/placement/roster.h"

namespace dannan::placement {
namespace {

identity::NodeId id(uint8_t n) {
  identity::NodeId out;
  out.bytes[0] = n;
  return out;
}

// A change that must change something; throws, failing the test, when it does not.
Roster must(std::optional<Roster> roster) { return roster.value(); }

Joining joining(uint8_t n, uint64_t weight = 100, std::string domain = {}) { return {id(n), weight, std::move(domain)}; }

Roster three() { return founded({joining(3, 100, "b"), joining(1, 200, "a"), joining(2, 100, "a")}); }

TEST(RosterTest, AFoundingIsVersionOneEveryMemberActiveInIdOrder) {
  const auto roster = three();
  EXPECT_EQ(roster.version, 1u);
  ASSERT_EQ(roster.members.size(), 3u);
  EXPECT_EQ(roster.members[0].id, id(1));
  EXPECT_EQ(roster.members[1].id, id(2));
  EXPECT_EQ(roster.members[2].id, id(3));
  for (const auto& member : roster.members) {
    EXPECT_EQ(member.state, MemberState::active);
    EXPECT_EQ(member.incarnation, 1u);
    EXPECT_EQ(member.since, 1u);
  }
  EXPECT_EQ(roster.members[0].weight, 200u);
  EXPECT_EQ(roster.members[0].domain, "a");
  EXPECT_EQ(roster.in_state(MemberState::active), (std::vector<identity::NodeId>{id(1), id(2), id(3)}));
}

TEST(RosterTest, AFoundingRefusesNoneAnIdTwiceAndAnOverlongDomain) {
  EXPECT_THROW(founded({}), std::invalid_argument);
  EXPECT_THROW(founded({joining(1), joining(1)}), std::invalid_argument);
  EXPECT_THROW(founded({joining(1, 1, std::string(max_roster_domain + 1, 'x'))}), std::invalid_argument);
  EXPECT_NO_THROW(founded({joining(1, 1, std::string(max_roster_domain, 'x'))}));
}

TEST(RosterTest, ANewNodeJoinsActiveAtTheNextVersion) {
  const auto roster = joined(three(), joining(4, 50, "c"));
  ASSERT_TRUE(roster);
  EXPECT_EQ(roster->version, 2u);
  const auto* member = roster->find(id(4));
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(member->state, MemberState::active);
  EXPECT_EQ(member->incarnation, 1u);
  EXPECT_EQ(member->weight, 50u);
  EXPECT_EQ(member->domain, "c");
  EXPECT_EQ(member->since, 2u);
  // The others are as they were.
  EXPECT_EQ(roster->find(id(1))->since, 1u);
}

TEST(RosterTest, AJoinChangesNothingOfAMemberActiveOrRetiring) {
  EXPECT_FALSE(joined(three(), joining(1, 999, "z")));
  const auto retiring = with_state(three(), id(2), MemberState::retiring);
  ASSERT_TRUE(retiring);
  EXPECT_FALSE(joined(*retiring, joining(2)));
}

TEST(RosterTest, ARetiredNodeJoinsAgainAtItsNextIncarnation) {
  auto roster = must(with_state(three(), id(2), MemberState::retiring));
  roster = must(with_state(roster, id(2), MemberState::retired));
  const auto back = joined(roster, joining(2, 70, "d"));
  ASSERT_TRUE(back);
  EXPECT_EQ(back->version, roster.version + 1);
  const auto* member = back->find(id(2));
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(member->incarnation, 2u);
  EXPECT_EQ(member->state, MemberState::active);
  EXPECT_EQ(member->weight, 70u);
  EXPECT_EQ(member->domain, "d");
  EXPECT_EQ(member->since, back->version);
}

TEST(RosterTest, AStateChangeIsAtTheNextVersionWithItsSince) {
  const auto roster = with_state(three(), id(3), MemberState::retiring);
  ASSERT_TRUE(roster);
  EXPECT_EQ(roster->version, 2u);
  EXPECT_EQ(roster->find(id(3))->state, MemberState::retiring);
  EXPECT_EQ(roster->find(id(3))->since, 2u);
  EXPECT_EQ(roster->in_state(MemberState::retiring), std::vector<identity::NodeId>{id(3)});
  EXPECT_FALSE(with_state(*roster, id(3), MemberState::retiring));  // already
  EXPECT_FALSE(with_state(three(), id(9), MemberState::retiring));  // not a member
}

TEST(RosterTest, ARetiredMemberMovesOnlyByJoiningAgain) {
  const auto retired = with_state(three(), id(1), MemberState::retired);
  ASSERT_TRUE(retired);
  EXPECT_FALSE(with_state(*retired, id(1), MemberState::active));
  EXPECT_FALSE(with_state(*retired, id(1), MemberState::retiring));
  EXPECT_FALSE(with_weight(*retired, id(1), 5));
  EXPECT_FALSE(with_domain(*retired, id(1), "q"));
}

TEST(RosterTest, AWeightOrDomainChangeIsAtTheNextVersionAndNoneWhenTheSame) {
  const auto weighted = with_weight(three(), id(2), 300);
  ASSERT_TRUE(weighted);
  EXPECT_EQ(weighted->version, 2u);
  EXPECT_EQ(weighted->find(id(2))->weight, 300u);
  EXPECT_EQ(weighted->find(id(2))->since, 1u);  // its state did not change
  EXPECT_FALSE(with_weight(*weighted, id(2), 300));
  EXPECT_FALSE(with_weight(three(), id(9), 1));
  const auto moved = with_domain(three(), id(2), "z");
  ASSERT_TRUE(moved);
  EXPECT_EQ(moved->version, 2u);
  EXPECT_EQ(moved->find(id(2))->domain, "z");
  EXPECT_FALSE(with_domain(*moved, id(2), "z"));
  EXPECT_THROW(with_domain(three(), id(2), std::string(max_roster_domain + 1, 'x')), std::invalid_argument);
}

TEST(RosterTest, EncodeThenDecodeIsTheSameRoster) {
  auto roster = must(joined(three(), joining(9, 0, "")));
  roster = must(with_state(roster, id(1), MemberState::retiring));
  roster = must(with_state(roster, id(3), MemberState::retired));
  roster = must(joined(roster, joining(3, 5, "back")));
  EXPECT_EQ(decode(encode(roster)), roster);
  EXPECT_EQ(decode(encode(Roster{})), Roster{});
}

TEST(RosterTest, TheEncodingIsTheSameOnEveryNode) {
  // Members given in another order make the same bytes: what every node compares and sets.
  const auto a = founded({joining(1), joining(2), joining(3)});
  const auto b = founded({joining(3), joining(1), joining(2)});
  ASSERT_EQ(a.members.size(), 3u);
  EXPECT_EQ(encode(a), encode(b));
}

TEST(RosterTest, TheDecoderRefusesWhatTheEncoderNeverWrites) {
  const auto good = encode(three());
  const size_t head = 4 + 1 + 8 + 4;  // mark, format, version, count
  ASSERT_GT(good.size(), head);
  // Every cut of the value.
  for (size_t length = 0; length < good.size(); ++length) EXPECT_THROW(decode(std::span<const uint8_t>(good.data(), length)), net::DecodeError) << length;
  // Bytes left over.
  std::vector<uint8_t> longer(good.size() + 1, 0);
  std::copy(good.begin(), good.end(), longer.begin());
  EXPECT_THROW(decode(longer), net::DecodeError);
  // A wrong mark, a wrong format.
  auto mark = good;
  mark[0] ^= 0xff;
  EXPECT_THROW(decode(mark), net::DecodeError);
  auto format = good;
  format[4] = 99;
  EXPECT_THROW(decode(format), net::DecodeError);
}

// The member fields at their offsets: mark (4), format (1), version (8), count (4), then each member:
// id (16), incarnation (8), state (1), weight (8), domain (4 + n), since (8).
constexpr size_t head = 4 + 1 + 8 + 4;
constexpr size_t incarnation_at = head + 16;
constexpr size_t state_at = incarnation_at + 8;

Roster lone(std::string domain = {}) { return founded({joining(1, 1, std::move(domain))}); }

TEST(RosterTest, TheDecoderRefusesAnUnknownStateAndAnIncarnationOfZero) {
  auto state = encode(lone());
  ASSERT_GT(state.size(), state_at + 8);
  state[state_at] = 0;
  EXPECT_THROW(decode(state), net::DecodeError);
  state[state_at] = 4;
  EXPECT_THROW(decode(state), net::DecodeError);
  auto incarnation = encode(lone());
  ASSERT_GT(incarnation.size(), incarnation_at + 8);
  for (size_t i = 0; i < 8; ++i) incarnation[incarnation_at + i] = 0;
  EXPECT_THROW(decode(incarnation), net::DecodeError);
}

TEST(RosterTest, TheDecoderRefusesIdsOutOfOrderOrTwice) {
  Roster twice;
  twice.version = 1;
  twice.members = {RosterMember{id(1), 1, MemberState::active, 1, {}, 1}, RosterMember{id(1), 1, MemberState::active, 1, {}, 1}};
  EXPECT_THROW(decode(encode(twice)), net::DecodeError);
  Roster backwards = twice;
  backwards.members[0].id = id(2);
  EXPECT_THROW(decode(encode(backwards)), net::DecodeError);
}

TEST(RosterTest, TheDecoderRefusesASincePastTheVersionAndAnOverlongDomain) {
  Roster ahead;
  ahead.version = 1;
  ahead.members = {RosterMember{id(1), 1, MemberState::active, 1, {}, 2}};
  EXPECT_THROW(decode(encode(ahead)), net::DecodeError);
  Roster wide;
  wide.version = 1;
  wide.members = {RosterMember{id(1), 1, MemberState::active, 1, std::string(max_roster_domain + 1, 'x'), 1}};
  EXPECT_THROW(decode(encode(wide)), net::DecodeError);
}

TEST(RosterTest, TheDecoderRefusesACountPastTheBoundBeforeReadingIt) {
  auto bytes = encode(Roster{});
  ASSERT_EQ(bytes.size(), head);
  // The count's four bytes, set to one past the bound, with nothing after: refused for the count, not the cut.
  const uint32_t count = static_cast<uint32_t>(max_roster_members + 1);
  for (int i = 0; i < 4; ++i) bytes[head - 4 + static_cast<size_t>(i)] = static_cast<uint8_t>(count >> (24 - 8 * i));
  try {
    decode(bytes);
    FAIL() << "decoded";
  } catch (const net::DecodeError& error) {
    EXPECT_NE(std::string(error.what()).find("members"), std::string::npos) << error.what();
  }
}

TEST(RosterTest, AJoinPastTheBoundIsRefused) {
  Roster full;
  full.version = 1;
  for (size_t i = 0; i < max_roster_members; ++i) {
    RosterMember member;
    member.id.bytes[0] = static_cast<uint8_t>(i >> 8);
    member.id.bytes[1] = static_cast<uint8_t>(i);
    member.since = 1;
    full.members.push_back(member);
  }
  identity::NodeId outside;
  outside.bytes[2] = 1;
  EXPECT_THROW(joined(full, Joining{outside, 1, {}}), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::placement
