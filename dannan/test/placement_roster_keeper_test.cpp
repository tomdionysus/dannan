//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The agreed roster's writer (the placement paper, sections 1, 4 and 9): the weight's source, the advertised
// proposal, the roster's set, and RosterKeeper's founding, joining, move and acknowledgement on simulated nodes.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/registers.h"
#include "dannan/placement/roster.h"
#include "dannan/placement/roster_keeper.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::placement {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

identity::NodeId id_of(uint8_t b) {
  identity::NodeId out;
  out.bytes[15] = b;
  return out;
}

// The source is kept with the weight, read back, and a byte that names none is refused.
TEST(RosterValue, TheWeightSourceIsKeptAndReadBack) {
  const auto roster =
      founded({{id_of(1), 10, "a", WeightSource::measured}, {id_of(2), 1, "b", WeightSource::fallback}, {id_of(3), 7, "", WeightSource::operator_set}});
  EXPECT_EQ(roster.find(id_of(1))->weight_source, WeightSource::measured);
  EXPECT_EQ(roster.find(id_of(3))->weight_source, WeightSource::operator_set);
  const auto bytes = encode(roster);
  EXPECT_EQ(decode(bytes), roster);
  // The source follows the weight: mark 4, format 1, version 8, count 4, then id 16, incarnation 8, state 1, weight 8.
  const size_t at = 4 + 1 + 8 + 4 + 16 + 8 + 1 + 8;
  ASSERT_EQ(bytes.at(at), static_cast<uint8_t>(WeightSource::measured));
  for (const uint8_t bad : {uint8_t{0}, uint8_t{4}, uint8_t{255}}) {
    auto broken = bytes;
    broken[at] = bad;
    EXPECT_THROW((void)decode(broken), net::DecodeError) << int(bad);
  }
  const auto rejoined = joined(*with_state(roster, id_of(2), MemberState::retired), {id_of(2), 5, "c", WeightSource::operator_set});
  ASSERT_TRUE(rejoined);
  EXPECT_EQ(rejoined->find(id_of(2))->weight_source, WeightSource::operator_set);
  const auto added = joined(roster, {id_of(4), 5, "d", WeightSource::measured});
  ASSERT_TRUE(added);
  EXPECT_EQ(added->find(id_of(4))->weight_source, WeightSource::measured);
}

// A weight set says where it came from: the operator's by default; the same weight from another source is a change.
TEST(RosterValue, AWeightSetSaysWhereItCameFrom) {
  const auto roster = founded({{id_of(1), 10, "a", WeightSource::measured}});
  const auto set = with_weight(roster, id_of(1), 10);
  ASSERT_TRUE(set);
  EXPECT_EQ(set->find(id_of(1))->weight_source, WeightSource::operator_set);
  EXPECT_EQ(set->version, 2u);
  EXPECT_FALSE(with_weight(*set, id_of(1), 10));
  const auto measured = with_weight(*set, id_of(1), 10, WeightSource::measured);
  ASSERT_TRUE(measured);
  EXPECT_EQ(measured->find(id_of(1))->weight_source, WeightSource::measured);
}

// The advert's value reads back the same, and anything else is refused.
TEST(RosterProposal, EncodesAndDecodesAndRefusesWhatIsNot) {
  const Proposal proposal{1u << 30, WeightSource::measured, "rack-7"};
  const auto bytes = encode(proposal);
  EXPECT_EQ(decode_proposal(bytes), proposal);
  EXPECT_EQ(decode_proposal(encode(Proposal{})), Proposal{});
  EXPECT_NE(encode(Proposal{1, WeightSource::fallback, ""}), encode(Proposal{1, WeightSource::operator_set, ""}));
  auto marked = bytes;
  marked[0] ^= 1;
  EXPECT_THROW((void)decode_proposal(marked), net::DecodeError);
  auto longer = bytes;
  longer.push_back(0);
  EXPECT_THROW((void)decode_proposal(longer), net::DecodeError);
  auto shorter = bytes;
  shorter.pop_back();
  EXPECT_THROW((void)decode_proposal(shorter), net::DecodeError);
  EXPECT_THROW((void)decode_proposal({}), net::DecodeError);
  EXPECT_THROW((void)encode(Proposal{1, WeightSource::fallback, std::string(max_roster_domain + 1, 'x')}), std::invalid_argument);
}

// Each node's served register has a name of its own, and every roster-space name is in slot 0.
TEST(RosterNames, EachNodesServedRegisterIsItsOwnAndAllAreInOneSlot) {
  EXPECT_NE(served_name(id_of(1)), served_name(id_of(2)));
  EXPECT_EQ(served_name(id_of(1)), served_name(id_of(1)));
  EXPECT_FALSE(served_name(id_of(1)).empty());
  const std::string roster(roster_name);
  EXPECT_EQ(roster_slot(std::vector<uint8_t>(roster.begin(), roster.end()), 256), 0u);
  EXPECT_EQ(roster_slot(served_name(id_of(9)), 8192), 0u);
}

// Up to the bound, the set is every member not retired with a weight; past it, the heaviest, ties by the id's hash,
// whatever order the roster was built in.
TEST(RosterSet, EveryMemberWithAWeightUpToTheBoundThenTheHeaviest) {
  auto roster = founded({{id_of(1), 3, ""}, {id_of(2), 0, ""}, {id_of(3), 5, ""}, {id_of(4), 1, ""}, {id_of(5), 2, ""}});
  roster = *with_state(roster, id_of(4), MemberState::retiring);
  roster = *with_state(roster, id_of(5), MemberState::retired);
  EXPECT_EQ(roster_set(roster), (std::vector<identity::NodeId>{id_of(1), id_of(3), id_of(4)}));
  EXPECT_TRUE(roster_set(founded({{id_of(1), 0, ""}})).empty());

  std::vector<Joining> many;
  for (int i = 1; i <= 70; ++i) many.push_back({id_of(static_cast<uint8_t>(i)), i <= 10 ? 100u : 1u, ""});
  const auto big = founded(many);
  const auto set = roster_set(big);
  ASSERT_EQ(set.size(), 64u);
  EXPECT_TRUE(std::is_sorted(set.begin(), set.end()));
  for (int i = 1; i <= 10; ++i) EXPECT_TRUE(std::binary_search(set.begin(), set.end(), id_of(static_cast<uint8_t>(i)))) << i;
  std::reverse(many.begin(), many.end());
  EXPECT_EQ(roster_set(founded(many)), set);
  EXPECT_EQ(roster_set(big, 3).size(), 3u);
}

// A keeper on each of a cluster's nodes, over the sim space, every name in slot 0.
struct Keepers {
  World world{11};
  Cluster cluster;
  std::vector<std::optional<Proposal>> advertised;
  // Whose record carries the recovering mark (roster_recovering_advert).
  std::vector<bool> recovering;
  std::vector<std::unique_ptr<agree::Registers>> registers;
  std::vector<std::unique_ptr<RosterKeeper>> keepers;

  explicit Keepers(size_t size, size_t genesis = 0, RosterKeeper::Options options = {}) : cluster(world, size, NetworkFaults{}, true, genesis) {
    for (size_t i = 0; i < size; ++i) advertised.push_back(proposal(i));
    recovering.assign(size, false);
    for (size_t i = 0; i < size; ++i) keep(i, options);
  }
  static Proposal proposal(size_t i) { return Proposal{10 + i, WeightSource::measured, "rack-" + std::to_string(i % 2)}; }
  void keep(size_t i, RosterKeeper::Options options = {}, std::optional<Proposal> own = std::nullopt) {
    if (registers.size() <= i) registers.resize(i + 1);
    if (keepers.size() <= i) keepers.resize(i + 1);
    keepers[i].reset();
    registers[i] = std::make_unique<agree::Registers>(cluster.agreement(i), Cluster::space, cluster.time(), agree::TxnClock{}, roster_slot);
    keepers[i] = std::make_unique<RosterKeeper>(
        cluster.agreement(i), *registers[i], Cluster::space, cluster.id(i), own.value_or(proposal(i)), [this] { return candidates(); }, options);
  }
  // The members a founder hears from: the first `seen` nodes.
  size_t seen = 0;
  std::vector<RosterKeeper::Candidate> candidates() const {
    std::vector<RosterKeeper::Candidate> out;
    for (size_t i = 0; i < (seen ? seen : cluster.size()); ++i) out.push_back({cluster.id(i), advertised[i], recovering[i]});
    return out;
  }
  template <class Call>
  RosterOutcome ran(Call call) {
    std::optional<RosterOutcome> out;
    call([&out](RosterOutcome told) { out = std::move(told); });
    EXPECT_TRUE(world.run_until([&] { return out.has_value(); }, 5'000'000));
    return out.value_or(RosterOutcome{});
  }
  RosterOutcome found(size_t i) {
    return ran([&](auto done) { keepers[i]->found(10s, world.io.get_executor(), std::move(done)); });
  }
  RosterOutcome join(size_t i) {
    return ran([&](auto done) { keepers[i]->join(10s, world.io.get_executor(), std::move(done)); });
  }
  RosterOutcome read(size_t i) {
    return ran([&](auto done) { keepers[i]->read(10s, world.io.get_executor(), std::move(done)); });
  }
  RosterOutcome place(size_t i) {
    return ran([&](auto done) { keepers[i]->place(20s, world.io.get_executor(), std::move(done)); });
  }
  RosterOutcome acknowledge(size_t i, uint64_t sequence) {
    return ran([&](auto done) { keepers[i]->acknowledge(sequence, 10s, world.io.get_executor(), std::move(done)); });
  }
  RosterOutcome acknowledged(size_t i, size_t of) {
    return ran([&](auto done) { keepers[i]->acknowledged(cluster.id(of), 10s, world.io.get_executor(), std::move(done)); });
  }
};

// Every member proposing itself, the first to found writes every one's own proposal; a second founding finds it and
// writes nothing.
TEST(RosterKeeper, TheFirstToFoundWritesEveryMembersOwnProposal) {
  Keepers keepers(3);
  EXPECT_TRUE(keepers.read(1).done);
  EXPECT_FALSE(keepers.read(1).roster);
  const auto first = keepers.found(0);
  ASSERT_TRUE(first.done) << first.why;
  EXPECT_TRUE(first.changed);
  ASSERT_TRUE(first.roster);
  EXPECT_EQ(first.roster->version, 1u);
  ASSERT_EQ(first.roster->members.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    const auto* member = first.roster->find(keepers.cluster.id(i));
    ASSERT_NE(member, nullptr);
    EXPECT_EQ(member->weight, Keepers::proposal(i).weight);
    EXPECT_EQ(member->weight_source, WeightSource::measured);
    EXPECT_EQ(member->domain, Keepers::proposal(i).domain);
    EXPECT_EQ(member->state, MemberState::active);
  }
  EXPECT_TRUE(first.outcome.committed);
  const auto second = keepers.found(2);
  EXPECT_TRUE(second.done);
  EXPECT_FALSE(second.changed);
  EXPECT_EQ(second.roster, first.roster);
  EXPECT_EQ(keepers.read(1).roster, first.roster);
}

// A founding waits for every member to propose itself, and names the one it waits for.
TEST(RosterKeeper, AFoundingWaitsForEveryMemberToProposeItself) {
  Keepers keepers(3);
  keepers.advertised[2].reset();
  const auto out = keepers.found(0);
  EXPECT_FALSE(out.done);
  EXPECT_FALSE(out.changed);
  EXPECT_NE(out.why.find(identity::to_string(keepers.cluster.id(2))), std::string::npos) << out.why;
  EXPECT_FALSE(keepers.read(0).roster);
  keepers.advertised[2] = Keepers::proposal(2);
  EXPECT_TRUE(keepers.found(0).changed);
}

// A member still recovering its roster store advertises its proposal (its peers serve it the space) and the recovering
// mark beside it: a founding passes it over and waits, naming it, and the recovering node founds nothing itself (the
// (p1) ruling, M2). Once the mark is gone the founding writes every member.
TEST(RosterKeeper, AFoundingPassesOverAMemberStillRecoveringAndItFoundsNothing) {
  Keepers keepers(3);
  keepers.recovering[2] = true;
  const auto other = keepers.found(0);
  EXPECT_FALSE(other.done);
  EXPECT_FALSE(other.changed);
  EXPECT_NE(other.why.find(identity::to_string(keepers.cluster.id(2))), std::string::npos) << other.why;
  EXPECT_NE(other.why.find("recovering"), std::string::npos) << other.why;
  EXPECT_FALSE(keepers.read(0).roster);
  const auto itself = keepers.found(2);
  EXPECT_FALSE(itself.done);
  EXPECT_FALSE(itself.changed);
  EXPECT_NE(itself.why.find("recovering"), std::string::npos) << itself.why;
  EXPECT_FALSE(keepers.read(1).roster);
  keepers.recovering[2] = false;
  const auto after = keepers.found(2);
  ASSERT_TRUE(after.done) << after.why;
  EXPECT_TRUE(after.changed);
  ASSERT_TRUE(after.roster);
  EXPECT_EQ(after.roster->members.size(), 3u);
}

// The founder writes itself with its own proposal though its membership does not list it yet.
TEST(RosterKeeper, TheFounderWritesItselfThoughNotYetListed) {
  Keepers keepers(3);
  keepers.seen = 2;
  const auto out = keepers.found(2);
  ASSERT_TRUE(out.done) << out.why;
  ASSERT_TRUE(out.roster);
  EXPECT_EQ(out.roster->members.size(), 3u);
  EXPECT_NE(out.roster->find(keepers.cluster.id(2)), nullptr);
}

// Two founders at once: one roster stands, and both are told it.
TEST(RosterKeeper, TwoFoundersAtOnceLeaveOneRoster) {
  Keepers keepers(3);
  std::optional<RosterOutcome> a, b;
  keepers.keepers[0]->found(10s, keepers.world.io.get_executor(), [&](RosterOutcome out) { a = std::move(out); });
  keepers.keepers[1]->found(10s, keepers.world.io.get_executor(), [&](RosterOutcome out) { b = std::move(out); });
  ASSERT_TRUE(keepers.world.run_until([&] { return a && b; }, 5'000'000));
  EXPECT_TRUE(a->done);
  EXPECT_TRUE(b->done);
  EXPECT_NE(a->changed, b->changed);
  EXPECT_EQ(a->roster, b->roster);
  EXPECT_EQ(keepers.read(2).roster, a->roster);
}

// A node outside the space's set joins itself by forwarding; joining again changes nothing.
TEST(RosterKeeper, ANodeOutsideTheSetJoinsItself) {
  Keepers keepers(4, 3);
  keepers.seen = 3;
  ASSERT_TRUE(keepers.found(0).changed);
  const auto joined = keepers.join(3);
  ASSERT_TRUE(joined.done) << joined.why;
  EXPECT_TRUE(joined.changed);
  ASSERT_TRUE(joined.roster);
  EXPECT_EQ(joined.roster->version, 2u);
  const auto* member = joined.roster->find(keepers.cluster.id(3));
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(member->weight, Keepers::proposal(3).weight);
  const auto again = keepers.join(3);
  EXPECT_TRUE(again.done);
  EXPECT_FALSE(again.changed);
  EXPECT_EQ(again.roster, joined.roster);
  EXPECT_EQ(keepers.read(3).roster, joined.roster);
}

// No roster, no join.
TEST(RosterKeeper, NoJoinBeforeTheFounding) {
  Keepers keepers(3);
  const auto out = keepers.join(1);
  EXPECT_FALSE(out.done);
  EXPECT_FALSE(out.changed);
  EXPECT_FALSE(out.why.empty());
  EXPECT_FALSE(keepers.read(1).roster);
}

// A joiner whose weight came from elsewhere joins, unless the caller asked to refuse a mix.
TEST(RosterKeeper, AMixedWeightSourceIsRefusedOnlyWhenAsked) {
  Keepers keepers(4, 3);
  keepers.seen = 3;
  ASSERT_TRUE(keepers.found(0).changed);
  RosterKeeper::Options refusing;
  refusing.refuse_mixed_weights = true;
  keepers.keep(3, refusing, Proposal{1, WeightSource::fallback, ""});
  const auto refused = keepers.join(3);
  EXPECT_FALSE(refused.done);
  EXPECT_FALSE(refused.changed);
  EXPECT_NE(refused.why.find("source"), std::string::npos) << refused.why;
  EXPECT_EQ(keepers.read(0).roster->members.size(), 3u);
  keepers.keep(3, {}, Proposal{1, WeightSource::fallback, ""});
  const auto mixed = keepers.join(3);
  ASSERT_TRUE(mixed.done) << mixed.why;
  EXPECT_EQ(mixed.roster->find(keepers.cluster.id(3))->weight_source, WeightSource::fallback);
}

// The space's slot moves onto every member once the roster has them all, and a second move finds it there.
TEST(RosterKeeper, PlaceMovesTheSpaceOntoTheRostersSet) {
  Keepers keepers(4, 3);
  keepers.seen = 3;
  ASSERT_TRUE(keepers.found(0).changed);
  ASSERT_TRUE(keepers.join(3).changed);
  const auto moved = keepers.place(1);
  ASSERT_TRUE(moved.done) << moved.why;
  EXPECT_TRUE(moved.changed);
  EXPECT_EQ(keepers.registers[1]->serving(0).nodes, keepers.cluster.ids());
  const auto held = keepers.cluster.store(3).slot(0);
  ASSERT_TRUE(held && held->served);
  EXPECT_TRUE(held->served->contains(keepers.cluster.id(3)));
  const auto again = keepers.place(2);
  EXPECT_TRUE(again.done) << again.why;
  EXPECT_FALSE(again.changed);
  // The new member now votes: the roster reads from it as from any other.
  EXPECT_EQ(keepers.read(3).roster, moved.roster);
}

// Nothing to place on before the founding.
TEST(RosterKeeper, NoMoveBeforeTheFounding) {
  Keepers keepers(3);
  const auto out = keepers.place(0);
  EXPECT_FALSE(out.done);
  EXPECT_FALSE(out.changed);
  EXPECT_FALSE(out.why.empty());
}

// The served register rises to what is acknowledged and never falls; another's reads as its own; one never
// acknowledged reads 0.
TEST(RosterKeeper, AnAcknowledgedSequenceRisesAndNeverFalls) {
  Keepers keepers(4, 3);
  EXPECT_EQ(keepers.acknowledged(0, 1).sequence, 0u);
  EXPECT_TRUE(keepers.acknowledged(0, 1).done);
  const auto raised = keepers.acknowledge(1, 2);
  ASSERT_TRUE(raised.done) << raised.why;
  EXPECT_TRUE(raised.changed);
  EXPECT_EQ(raised.sequence, 2u);
  const auto lower = keepers.acknowledge(1, 1);
  EXPECT_TRUE(lower.done);
  EXPECT_FALSE(lower.changed);
  EXPECT_EQ(lower.sequence, 2u);
  EXPECT_EQ(keepers.acknowledged(0, 1).sequence, 2u);
  EXPECT_EQ(keepers.acknowledged(2, 0).sequence, 0u);
  // From outside the set, forwarded.
  const auto outside = keepers.acknowledge(3, 5);
  ASSERT_TRUE(outside.done) << outside.why;
  EXPECT_EQ(outside.sequence, 5u);
  EXPECT_EQ(keepers.acknowledged(0, 3).sequence, 5u);
  EXPECT_EQ(keepers.acknowledged(3, 1).sequence, 2u);
}

// Cut off from the rest, a founder is not done, and says why; nothing is written.
TEST(RosterKeeper, AMinoritySideIsNotDone) {
  Keepers keepers(3);
  for (size_t other : {1u, 2u}) {
    keepers.cluster.block(0, other);
    keepers.cluster.block(other, 0);
  }
  const auto out = keepers.found(0);
  EXPECT_FALSE(out.done);
  EXPECT_FALSE(out.changed);
  EXPECT_FALSE(out.why.empty());
  EXPECT_FALSE(out.outcome.committed);
  keepers.cluster.unblock_all();
  EXPECT_FALSE(keepers.read(1).roster);
}

// A call under way when its keeper goes is told so at its next step, and writes nothing more.
TEST(RosterKeeper, ACallWhoseKeeperHasGoneIsToldSo) {
  Keepers keepers(3);
  std::optional<RosterOutcome> out;
  keepers.keepers[0]->found(10s, keepers.world.io.get_executor(), [&](RosterOutcome told) { out = std::move(told); });
  keepers.keepers[0].reset();
  ASSERT_TRUE(keepers.world.run_until([&] { return out.has_value(); }, 5'000'000));
  EXPECT_FALSE(out->done);
  EXPECT_FALSE(out->changed);
  EXPECT_NE(out->why.find("ended"), std::string::npos) << out->why;
  EXPECT_FALSE(keepers.read(1).roster);
}

// What a keeper is built with is checked.
TEST(RosterKeeper, AKeeperIsBuiltWhole) {
  World world{3};
  Cluster cluster(world, 1, NetworkFaults{});
  agree::Registers registers(cluster.agreement(0), Cluster::space, cluster.time(), agree::TxnClock{}, roster_slot);
  const auto members = [] { return std::vector<RosterKeeper::Candidate>{}; };
  EXPECT_THROW(RosterKeeper(cluster.agreement(0), registers, "", cluster.id(0), Proposal{}, members), std::invalid_argument);
  EXPECT_THROW(RosterKeeper(cluster.agreement(0), registers, Cluster::space, cluster.id(0), Proposal{}, nullptr), std::invalid_argument);
  RosterKeeper::Options none;
  none.max_set = 0;
  EXPECT_THROW(RosterKeeper(cluster.agreement(0), registers, Cluster::space, cluster.id(0), Proposal{}, members, none), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::placement
