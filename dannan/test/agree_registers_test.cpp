//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The register layer (TODO/2026-11-29-register-layer.md): ordered versions, operation ids and the
// applied window, the pieces a hosted system keeps inside its values so a retried change applies
// once (Mimir 2c and 2d).

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <set>

#include "dannan/agree/agreement.h"
#include "dannan/agree/operations.h"
#include "dannan/agree/registers.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Ballot ballot(uint64_t counter, uint8_t n, uint8_t e) { return Ballot{counter, node(n), node(e)}; }

Bytes reply(std::string_view text) { return Bytes(text.begin(), text.end()); }

// The bytes' order is the ballots' order, so a version compares without decoding (Mimir 2d).
TEST(Versions, ByteOrderIsBallotOrder) {
  const std::vector<Ballot> ballots{ballot(0, 0, 0),   ballot(1, 0, 0),   ballot(1, 0, 1),          ballot(1, 1, 0),
                                    ballot(255, 9, 9), ballot(256, 0, 0), ballot(1ull << 40, 3, 3), ballot(~0ull, 255, 255)};
  for (size_t i = 0; i < ballots.size(); ++i) {
    for (size_t j = 0; j < ballots.size(); ++j) {
      const auto a = version_of(ballots[i]);
      const auto b = version_of(ballots[j]);
      EXPECT_EQ(a.size(), 40u);
      EXPECT_EQ(ballots[i] < ballots[j], std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end())) << i << " " << j;
    }
  }
}

TEST(Versions, ABallotComesBackAndMalformedBytesDoNot) {
  const auto b = ballot(77, 4, 5);
  EXPECT_EQ(ballot_of(version_of(b)), b);
  auto bytes = version_of(b);
  bytes.pop_back();
  EXPECT_FALSE(ballot_of(bytes));
  EXPECT_FALSE(ballot_of(Bytes{}));
  bytes.push_back(0);
  bytes.push_back(0);
  EXPECT_FALSE(ballot_of(bytes));
}

// Unique on one node, and laid out as node, epoch and counter, so two nodes or two starts of one
// never issue the same.
TEST(OperationIds, AreUniqueAndCarryTheNodeAndEpoch) {
  boost::asio::io_context io;
  Agreement::Table table;
  table.genesis = ReplicaSet::of({node(1)}, 0);
  const auto call = [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds,
                       std::function<void(std::optional<net::Bytes>, std::string)>) {};
  const auto advertises = [](const identity::NodeId&, const std::string&) { return true; };
  Agreement first(io.get_executor(), node(1), node(7), table, call, advertises);
  Agreement restarted(io.get_executor(), node(1), node(8), table, call, advertises);
  std::set<OperationId> seen;
  for (int i = 0; i < 1000; ++i) EXPECT_TRUE(seen.insert(first.operation_id()).second);
  const auto id = first.operation_id();
  EXPECT_TRUE(std::equal(id.bytes.begin(), id.bytes.begin() + 16, node(1).bytes.begin()));
  EXPECT_TRUE(std::equal(id.bytes.begin() + 16, id.bytes.begin() + 32, node(7).bytes.begin()));
  // A restart's epoch differs, so its counter starting again never repeats an id.
  for (int i = 0; i < 1001; ++i) EXPECT_TRUE(seen.insert(restarted.operation_id()).second);
}

OperationId op(uint8_t b, uint64_t counter) {
  OperationId out;
  out.bytes.fill(b);
  for (int i = 0; i < 8; ++i) out.bytes[39 - i] = static_cast<uint8_t>(counter >> (8 * i));
  return out;
}

TEST(AppliedWindow, AnAppliedOperationAnswersItsReply) {
  AppliedWindow window;
  EXPECT_FALSE(window.find(op(1, 1)));
  EXPECT_TRUE(window.note(op(1, 1), reply("OK"), 1000));
  EXPECT_EQ(window.find(op(1, 1)), reply("OK"));
  EXPECT_FALSE(window.find(op(1, 2)));
  EXPECT_EQ(window.size(), 1u);
  // Noting it again keeps the first reply: it was applied once.
  EXPECT_TRUE(window.note(op(1, 1), reply("again"), 1001));
  EXPECT_EQ(window.find(op(1, 1)), reply("OK"));
  EXPECT_EQ(window.size(), 1u);
}

// Kept inside the value: what is encoded decodes to the same window.
TEST(AppliedWindow, EncodesAndDecodes) {
  AppliedWindow window;
  for (uint64_t i = 0; i < 10; ++i) ASSERT_TRUE(window.note(op(2, i), reply(std::to_string(i)), 5000 + i));
  const auto decoded = AppliedWindow::decode(window.encode());
  EXPECT_EQ(decoded.size(), 10u);
  for (uint64_t i = 0; i < 10; ++i) EXPECT_EQ(decoded.find(op(2, i)), reply(std::to_string(i)));
  EXPECT_EQ(decoded.encode(), window.encode());
  EXPECT_EQ(AppliedWindow::decode(AppliedWindow().encode()).size(), 0u);
}

TEST(AppliedWindow, MalformedBytesAreRefused) {
  AppliedWindow window;
  ASSERT_TRUE(window.note(op(3, 1), reply("r"), 1));
  auto bytes = window.encode();
  bytes.pop_back();
  EXPECT_THROW(AppliedWindow::decode(bytes), std::runtime_error);
  EXPECT_THROW(AppliedWindow::decode(Bytes{9}), std::runtime_error);
  bytes = window.encode();
  bytes.push_back(0);
  EXPECT_THROW(AppliedWindow::decode(bytes), std::runtime_error);
}

// The horizon is measured against the newest issue time noted, never a clock: an id older than it
// is dropped once a newer one is noted.
TEST(AppliedWindow, IdsPastTheHorizonAreDropped) {
  AppliedWindow window(AppliedWindow::Bounds{1024, std::chrono::milliseconds(120000)});
  ASSERT_TRUE(window.note(op(4, 1), reply("old"), 1000));
  ASSERT_TRUE(window.note(op(4, 2), reply("newer"), 100000));
  EXPECT_TRUE(window.find(op(4, 1)));
  ASSERT_TRUE(window.note(op(4, 3), reply("newest"), 121001));
  EXPECT_FALSE(window.find(op(4, 1)));
  EXPECT_TRUE(window.find(op(4, 2)));
  EXPECT_EQ(window.size(), 2u);
}

// Full of live ids, it refuses rather than evict one: an evicted id could be applied twice.
TEST(AppliedWindow, FullOfLiveIdsItRefuses) {
  AppliedWindow window(AppliedWindow::Bounds{3, std::chrono::milliseconds(120000)});
  for (uint64_t i = 0; i < 3; ++i) ASSERT_TRUE(window.note(op(5, i), reply("r"), 1000 + i));
  EXPECT_FALSE(window.note(op(5, 9), reply("r"), 1003));
  EXPECT_FALSE(window.find(op(5, 9)));
  EXPECT_EQ(window.size(), 3u);
  for (uint64_t i = 0; i < 3; ++i) EXPECT_TRUE(window.find(op(5, i)));
  // Once the oldest pass the horizon, there is room again.
  EXPECT_TRUE(window.note(op(5, 9), reply("r"), 1000 + 120001));
  EXPECT_TRUE(window.find(op(5, 9)));
}

// A decoded window keeps the bounds it is given, not the ones it was written under.
TEST(AppliedWindow, ADecodedWindowKeepsItsOwnBounds) {
  AppliedWindow window;
  for (uint64_t i = 0; i < 4; ++i) ASSERT_TRUE(window.note(op(6, i), reply("r"), 10 + i));
  auto tight = AppliedWindow::decode(window.encode(), AppliedWindow::Bounds{4, std::chrono::milliseconds(120000)});
  EXPECT_FALSE(tight.note(op(6, 9), reply("r"), 20));
}

// A change on `cluster` from node `at`, run to its end.
Outcome changed(World& world, Cluster& cluster, size_t at, const Name& name, Change change) {
  std::optional<Outcome> out;
  cluster.agreement(at).change(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, std::move(change), {}, 5000ms,
                               world.io.get_executor(), [&](Outcome outcome) { out = std::move(outcome); });
  world.run_until([&] { return out.has_value(); }, 2'000'000);
  EXPECT_TRUE(out);
  return out ? *out : Outcome{};
}

Change set_to(Bytes value) {
  return [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}}; };
}

Change declining() {
  return [](std::span<const std::optional<Bytes>>) {
    Changed out;
    out.decline = true;
    return out;
  };
}

// The function said no (Lugh's replayed TOTP step): told as declined, never as committed or
// unknown, with the value it was given, and nothing written.
TEST(Declines, ADeclineIsToldApartAndWritesNothing) {
  World world(11);
  Cluster cluster(world, 3, NetworkFaults{});
  const Name name{'t'};
  const auto written = changed(world, cluster, 0, name, set_to(reply("step 41")));
  ASSERT_TRUE(written.committed);
  const auto declined = changed(world, cluster, 1, name, declining());
  EXPECT_TRUE(declined.declined);
  EXPECT_FALSE(declined.committed);
  EXPECT_FALSE(declined.unknown);
  EXPECT_EQ(declined.why, "declined");
  ASSERT_EQ(declined.values.size(), 1u);
  EXPECT_EQ(declined.values[0], reply("step 41"));
  ASSERT_EQ(declined.changed_at.size(), 1u);
  EXPECT_EQ(declined.changed_at[0], written.changed_at[0]);
  // Nothing was written: a later change sees the value as it was, still fenced by its first ballot.
  std::optional<Bytes> seen;
  const auto after = changed(world, cluster, 2, name, [&](std::span<const std::optional<Bytes>> current) {
    seen = current[0];
    Changed out;
    out.values = {current[0]};
    return out;
  });
  ASSERT_TRUE(after.committed);
  EXPECT_EQ(seen, reply("step 41"));
  EXPECT_EQ(after.changed_at[0], written.changed_at[0]);
}

// Declined again from the same node, on the fast path: still a decline, still nothing written.
TEST(Declines, ADeclineOnTheFastPathIsADeclineToo) {
  World world(12);
  Cluster cluster(world, 3, NetworkFaults{});
  const Name name{'f'};
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("v"))).committed);
  for (int i = 0; i < 3; ++i) {
    const auto declined = changed(world, cluster, 0, name, declining());
    EXPECT_TRUE(declined.declined) << i;
    EXPECT_FALSE(declined.committed) << i;
    ASSERT_EQ(declined.values.size(), 1u);
    EXPECT_EQ(declined.values[0], reply("v")) << i;
  }
}

// Nothing special-cases one node (Kvasir's rule): a cluster of one changes, declines and reads on
// itself at once.
TEST(Declines, AClusterOfOneDeclinesOnItself) {
  World world(13);
  Cluster cluster(world, 1, NetworkFaults{});
  const Name name{'o'};
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("only"))).committed);
  const auto declined = changed(world, cluster, 0, name, declining());
  EXPECT_TRUE(declined.declined);
  ASSERT_EQ(declined.values.size(), 1u);
  EXPECT_EQ(declined.values[0], reply("only"));
}

// A side that cannot reach a majority is not decided: never reported as a decline, so it fails
// closed (503), not "wrong code".
TEST(Declines, AMinoritySideIsNotADecline) {
  World world(14);
  Cluster cluster(world, 3, NetworkFaults{});
  const Name name{'m'};
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("v"))).committed);
  cluster.faults().drop_one_in = 1;
  std::optional<Outcome> out;
  cluster.agreement(1).change(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, declining(), {}, 2000ms, world.io.get_executor(),
                              [&](Outcome outcome) { out = std::move(outcome); });
  world.run_until([&] { return out.has_value(); }, 2'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->declined);
}

// The facade: a name changed, read and forgotten without naming a slot or set.
template <class Call>
Outcome ran(World& world, Call call) {
  std::optional<Outcome> out;
  call([&](Outcome outcome) { out = std::move(outcome); });
  world.run_until([&] { return out.has_value(); }, 4'000'000);
  EXPECT_TRUE(out);
  return out ? *out : Outcome{};
}

Registers::Fn write(Bytes value) {
  return [value](std::optional<Bytes>) {
    Changed out;
    out.values = {value};
    return out;
  };
}

TEST(Registers, ChangeReadAndForgetByName) {
  World world(21);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers registers(cluster.agreement(0), Cluster::space, cluster.time());
  Registers other(cluster.agreement(2), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const Name name{'k', '1'};
  ASSERT_TRUE(ran(world, [&](auto done) { registers.change(name, write(reply("one")), 5000ms, exec, done); }).committed);
  const auto read = ran(world, [&](auto done) { other.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(read.committed);
  EXPECT_EQ(read.values.at(0), reply("one"));
  // The function sees what is there, and may build on it.
  const auto appended = ran(world, [&](auto done) {
    other.change(
        name,
        [](std::optional<Bytes> current) {
          Changed out;
          auto next = current.value_or(Bytes{});
          next.push_back('!');
          out.values = {next};
          return out;
        },
        5000ms, exec, done);
  });
  ASSERT_TRUE(appended.committed);
  EXPECT_EQ(appended.values.at(0), reply("one!"));
  ASSERT_TRUE(ran(world, [&](auto done) { registers.forget(name, 5000ms, exec, done); }).committed);
  const auto gone = ran(world, [&](auto done) { other.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(gone.committed);
  EXPECT_FALSE(gone.values.at(0));
}

TEST(Registers, ADeclineIsToldApart) {
  World world(22);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers registers(cluster.agreement(1), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const Name name{'t'};
  ASSERT_TRUE(ran(world, [&](auto done) { registers.change(name, write(reply("41")), 5000ms, exec, done); }).committed);
  const auto replay = ran(world, [&](auto done) {
    registers.change(
        name,
        [](std::optional<Bytes> current) {
          Changed out;
          out.decline = current == reply("41");
          if (!out.decline) out.values = {reply("41")};
          return out;
        },
        5000ms, exec, done);
  });
  EXPECT_TRUE(replay.declined);
  EXPECT_FALSE(replay.committed);
  EXPECT_FALSE(replay.unknown);
}

// A space founded onto some of the nodes: its names are voted on by those alone, so the others
// going silent stalls nothing (Lugh's sign-in, served only by Lugh nodes).
TEST(Registers, FoundedOntoASetOnlyItVotes) {
  World world(23);
  Cluster cluster(world, 5, NetworkFaults{});
  Registers registers(cluster.agreement(0), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const auto ours = cluster.ids({0, 1, 2});
  const auto founded = ran(world, [&](auto done) { registers.found_on(ours, 20000ms, exec, done); });
  ASSERT_TRUE(founded.committed) << founded.why;
  for (Slot slot = 0; slot < Cluster::slots; ++slot) EXPECT_EQ(registers.serving(slot).nodes, ReplicaSet::of(ours, 1).nodes) << slot;
  // Repeatable: founding again moves nothing.
  ASSERT_TRUE(ran(world, [&](auto done) { registers.found_on(ours, 20000ms, exec, done); }).committed);
  // The two others gone silent: changes still commit, and the evidence names only our nodes.
  for (size_t i = 3; i < 5; ++i)
    for (size_t j = 0; j < 5; ++j) {
      cluster.block(i, j);
      cluster.block(j, i);
    }
  const auto out = ran(world, [&](auto done) { registers.change(Name{'z'}, write(reply("v")), 5000ms, exec, done); });
  ASSERT_TRUE(out.committed) << out.why;
  for (const auto& node : out.accepted) EXPECT_TRUE(std::find(ours.begin(), ours.end(), node) != ours.end());
}

// Another node's facade, which has never seen the move, learns it from the refusal and retries
// within the call's deadline.
TEST(Registers, AFacadeFollowsAMoveItWasNotTold) {
  World world(24);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  Registers mover(cluster.agreement(0), Cluster::space, cluster.time());
  ASSERT_TRUE(ran(world, [&](auto done) { mover.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  Registers stale(cluster.agreement(1), Cluster::space, cluster.time());
  const Name name{'s'};
  EXPECT_EQ(stale.serving(slot_of(name, Cluster::slots)).version, 0u);
  const auto out = ran(world, [&](auto done) { stale.change(name, write(reply("v")), 5000ms, exec, done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(stale.serving(slot_of(name, Cluster::slots)).version, 1u);
}

TEST(Registers, FoundingOntoNoNodesIsRefused) {
  World world(25);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers registers(cluster.agreement(0), Cluster::space, cluster.time());
  const auto out = ran(world, [&](auto done) { registers.found_on({}, 5000ms, world.io.get_executor(), done); });
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("at least one node"), std::string::npos);
}

}  // namespace
}  // namespace dannan::agree
