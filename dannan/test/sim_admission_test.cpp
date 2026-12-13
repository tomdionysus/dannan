//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Admission in the simulated cluster (TODO/2026-12-10-admission.md): slots follow the sets wanted for them,
// while clients write, drivers crash, two sides want different sets and joining nodes cannot be reached.

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/admission.h"
#include "dannan/agree/wire.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;
using Ids = std::vector<identity::NodeId>;

constexpr agree::Slot slot = 1;

uint64_t number(const std::optional<agree::Bytes>& bytes) {
  uint64_t out = 0;
  if (bytes)
    for (const auto byte : *bytes) out = (out << 8) | byte;
  return out;
}

agree::Change increment() {
  return [](std::span<const std::optional<agree::Bytes>> current) {
    const auto next = number(current[0]) + 1;
    agree::Bytes out(8);
    for (size_t i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(next >> (56 - 8 * i));
    return agree::Changed{{out}, out};
  };
}

agree::Change put(std::optional<agree::Bytes> value) {
  return [value = std::move(value)](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{value}, {}}; };
}

// A founded space, each node's Admission wanting what `wanted` says, and `live` who is up. Slots other than
// `slot` are wanted where they are.
struct Admitted {
  explicit Admitted(uint64_t seed, size_t size = 4, size_t founders = 3, NetworkFaults faults = {})
      : world(seed), cluster(world, size, faults, true, founders), want(size, cluster.genesis().nodes) {
    std::optional<agree::Outcome> founded;
    cluster.agreement(0).found(Cluster::space, 5000ms, world.io.get_executor(), [&](agree::Outcome outcome) { founded = std::move(outcome); });
    until([&] { return founded.has_value(); }, 6000);
    EXPECT_TRUE(founded && founded->committed);
    pass(100);
    options.settle = 100ms;
    options.look_every = 2000ms;
    options.deadline = 4000ms;
  }
  ~Admitted() { admissions.clear(); }

  bool until(const std::function<bool()>& done, uint64_t ms) {
    const auto end = world.now_ms() + ms;
    world.run_until([&] { return done() || world.now_ms() >= end; }, 50'000'000);
    return done();
  }
  void pass(uint64_t ms) {
    until([] { return false; }, ms);
  }

  agree::Admission& build(size_t i) {
    return *(admissions[i] = std::make_unique<agree::Admission>(
                 cluster.agreement(i), Cluster::space,
                 [this, i](agree::Slot at) {
                   ++asked;
                   if (throws) throw std::runtime_error("no placement yet");
                   return at == slot ? want[i] : cluster.genesis().nodes;
                 },
                 [this](const identity::NodeId& node) {
                   const auto all = cluster.ids();
                   const auto at = static_cast<size_t>(std::find(all.begin(), all.end(), node) - all.begin());
                   return cluster.up(at);
                 },
                 cluster.time(), world.io.get_executor(), options));
  }
  void start(std::initializer_list<size_t> nodes) {
    for (const auto i : nodes) build(i).start();
  }
  void wanted(Ids nodes) {
    for (auto& each : want) each = nodes;
  }
  void crash(size_t i) {
    admissions.erase(i);
    cluster.crash(i);
  }

  // Whether every node of `nodes` records them as the slot's set, with no move unfinished.
  bool on(const Ids& nodes) const {
    for (size_t i = 0; i < cluster.size(); ++i) {
      if (std::find(nodes.begin(), nodes.end(), cluster.id(i)) == nodes.end()) continue;
      const auto record = const_cast<Cluster&>(cluster).store(i).slot(slot);
      if (!record || !record->served || record->served->nodes != nodes || record->pending_from) return false;
    }
    return true;
  }
  // A node of the set that serves the slot by the newest settled record any node holds.
  std::optional<size_t> member() {
    std::optional<agree::ReplicaSet> newest;
    for (size_t i = 0; i < cluster.size(); ++i) {
      const auto record = cluster.store(i).slot(slot);
      if (!record || !record->served || record->pending_from) continue;
      if (!newest || record->served->version > newest->version) newest = record->served;
    }
    if (!newest) return std::nullopt;
    for (size_t i = 0; i < cluster.size(); ++i)
      if (newest->contains(cluster.id(i))) return i;
    return std::nullopt;
  }
  // One change, followed to whichever set serves the slot.
  agree::Outcome write(size_t from, const agree::Name& name, const agree::Change& change) {
    agree::Outcome last;
    auto set = cluster.genesis();
    for (int tries = 0; tries < 20; ++tries) {
      std::optional<agree::Outcome> out;
      cluster.agreement(from).change(Cluster::space, slot, {name}, set.nodes, set.version, change, {}, 2000ms, world.io.get_executor(),
                                     [&](agree::Outcome outcome) { out = std::move(outcome); });
      if (!until([&] { return out.has_value(); }, 10'000)) break;
      last = std::move(*out);
      if (last.committed || last.unknown) return last;
      if (last.serving) set = *last.serving;
    }
    return last;
  }
  std::optional<agree::SlotAdmission> shown(size_t i) const {
    for (const auto& each : admissions.at(i)->status().slots)
      if (each.slot == slot) return each;
    return std::nullopt;
  }
  size_t crossed(net::MessageType type) const {
    return static_cast<size_t>(std::count_if(cluster.crossed.begin(), cluster.crossed.end(), [&](const auto& each) { return each.type == type; }));
  }

  World world;
  Cluster cluster;
  std::vector<Ids> want;
  bool throws = false;
  size_t asked = 0;
  agree::AdmissionOptions options;
  std::map<size_t, std::unique_ptr<agree::Admission>> admissions;
};

// Clients that each add one to a counter, over and over, following the slot wherever it is served.
struct Clients {
  struct Added {
    uint64_t begun;
    uint64_t ended;
    uint64_t result;
  };
  struct Client {
    size_t node;
    agree::ReplicaSet set;
  };

  Clients(Admitted& on, std::vector<size_t> nodes) : a(on) {
    for (const auto node : nodes) clients.push_back({node, a.cluster.genesis()});
    for (size_t i = 0; i < clients.size(); ++i) add(i);
  }
  void add(size_t i) {
    if (stopped) return;
    ++busy;
    auto& client = clients[i];
    const auto begun = a.world.now_ms();
    a.cluster.agreement(client.node)
        .change(Cluster::space, slot, {agree::Name{'n'}}, client.set.nodes, client.set.version, increment(), {}, 1000ms, a.world.io.get_executor(),
                [this, i, begun](const agree::Outcome& out) {
                  --busy;
                  if (out.committed) added.push_back({begun, a.world.now_ms(), number(out.result)});
                  if (out.unknown) ++unknown;
                  if (out.serving && out.serving->version > clients[i].set.version) clients[i].set = *out.serving;
                  a.world.after(10, [this, i] { add(i); });
                });
  }
  // Each addition is there once, in the order they were made, and nothing else is.
  void check() {
    stopped = true;
    ASSERT_TRUE(a.until([&] { return busy == 0; }, 20'000));
    // A client may have left the set, and only a member proposes.
    const auto member = a.member();
    ASSERT_TRUE(member) << "no settled record of the slot";
    const auto last = a.write(*member, {'n'}, increment());
    ASSERT_TRUE(last.committed) << last.why;
    const auto total = number(last.result) - 1;
    EXPECT_GE(total, added.size()) << "a write was lost";
    EXPECT_LE(total, added.size() + unknown) << "a write was made twice";
    std::set<uint64_t> results;
    for (const auto& each : added) EXPECT_TRUE(results.insert(each.result).second) << "two writes both made it " << each.result;
    for (const auto& one : added)
      for (const auto& other : added) {
        if (one.ended < other.begun) {
          ASSERT_LT(one.result, other.result) << "a write went back";
        }
      }
  }

  Admitted& a;
  std::vector<Client> clients;
  std::vector<Added> added;
  size_t busy = 0;
  size_t unknown = 0;
  bool stopped = false;
};

// 1. A fourth node joins and is wanted: the slot moves with its values, writes going on throughout.
TEST(Admission, ASlotMovesOntoANodeThatJoins) {
  Admitted a(701);
  ASSERT_TRUE(a.write(0, {'a'}, put(agree::Bytes{7})).committed);
  Clients clients(a, {0, 1, 2});
  a.start({0, 1, 2, 3});
  a.pass(1000);
  const auto before = clients.added.size();
  EXPECT_GT(before, 0u);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  for (auto& [_, each] : a.admissions) each->changed();
  ASSERT_TRUE(a.until([&] { return a.on(goal); }, 10'000));
  a.pass(1000);
  EXPECT_GT(clients.added.size(), before);
  clients.check();
  const auto held = a.cluster.store(3).state(slot, {'a'});
  ASSERT_TRUE(held);
  EXPECT_EQ(held->value, (agree::Bytes{7}));
  EXPECT_EQ(a.cluster.store(3).slot(slot)->served->version, 1u);
  // The first node of the old set moved it, once, and nothing is left to do anywhere, as each sees at its next look.
  a.pass(static_cast<uint64_t>(a.options.look_every.count()));
  EXPECT_EQ(a.admissions[0]->status().moved, 1u);
  for (auto& [i, each] : a.admissions) {
    EXPECT_TRUE(each->status().slots.empty()) << i;
    EXPECT_EQ(each->status().moved, i == 0 ? 1u : 0u) << i;
    EXPECT_EQ(each->status().failed, 0u) << i;
  }
}

// Three writers that never pause: the move ends by its first driver at its first try, whatever the order
// the messages take, and the writers go on after it.
TEST(Admission, AMoveEndsByItsFirstDriverWhateverIsWritten) {
  for (uint64_t seed = 742; seed < 842; ++seed) {
    SCOPED_TRACE(seed);
    Admitted a(seed);
    Clients clients(a, {0, 1, 2});
    a.start({0, 1, 2, 3});
    a.pass(300);
    const auto goal = a.cluster.ids({1, 2, 3});
    a.wanted(goal);
    for (auto& [_, each] : a.admissions) each->changed();
    const auto asked_at = a.world.now_ms();
    ASSERT_TRUE(a.until([&] { return a.on(goal); }, 10'000));
    // Its settle time, a seeding and a few rounds of at most 20 ms each way: never a duel.
    EXPECT_LT(a.world.now_ms() - asked_at, 1000u);
    const auto during = clients.added.size();
    a.pass(1000);
    EXPECT_GT(clients.added.size(), during) << "the writers did not go on";
    ASSERT_NO_FATAL_FAILURE(clients.check());
    EXPECT_EQ(a.admissions[0]->status().moved, 1u);
    for (auto& [i, each] : a.admissions) {
      EXPECT_EQ(each->status().moved, i == 0 ? 1u : 0u) << i;
      EXPECT_EQ(each->status().failed, 0u) << i;
    }
  }
}

// 2. Two sides that want two sets with no node in common, each writing the same name all the while.
TEST(Admission, TwoSidesThatWantDifferentSetsNeverSplitAName) {
  for (uint64_t seed = 702; seed < 722; ++seed) {
    SCOPED_TRACE(seed);
    Admitted a(seed, 5, 5, NetworkFaults{.drop_one_in = 50, .duplicate_one_in = 50});
    const auto one = a.cluster.ids({0, 1, 2}), other = a.cluster.ids({3, 4});
    for (size_t i = 0; i < 5; ++i) a.want[i] = i < 3 ? one : other;
    a.options.settle = 0ms;
    a.start({0, 1, 2});
    Clients clients(a, {0, 4});
    // Node 3 takes the other side for dead, so each side has a driver.
    a.admissions[3] = std::make_unique<agree::Admission>(
        a.cluster.agreement(3), Cluster::space, [&](agree::Slot at) { return at == slot ? other : a.cluster.genesis().nodes; },
        [&](const identity::NodeId& node) { return node == a.cluster.id(4); }, a.cluster.time(), a.world.io.get_executor(), a.options);
    a.admissions[3]->start();
    EXPECT_TRUE(a.until([&] { return a.on(one) || a.on(other); }, 60'000));
    a.pass(2000);
    ASSERT_NO_FATAL_FAILURE(clients.check());
  }
}

// 3. Two drivers at once: one set version comes of it, and whoever loses learns it.
TEST(Admission, TwoDriversMakeOneMove) {
  Admitted a(722);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  a.options.settle = 0ms;
  // Each takes the other for dead.
  for (const size_t i : {size_t(0), size_t(1)}) {
    a.admissions[i] = std::make_unique<agree::Admission>(
        a.cluster.agreement(i), Cluster::space, [&](agree::Slot at) { return at == slot ? goal : a.cluster.genesis().nodes; },
        [](const identity::NodeId&) { return false; }, a.cluster.time(), a.world.io.get_executor(), a.options);
    a.admissions[i]->start();
  }
  ASSERT_TRUE(a.until([&] { return a.on(goal) && a.admissions[0]->status().slots.empty() && a.admissions[1]->status().slots.empty(); }, 20'000));
  EXPECT_EQ(a.cluster.store(3).slot(slot)->served->version, 1u);
  EXPECT_GE(a.admissions[0]->status().moved + a.admissions[1]->status().moved, 1u);
}

// 4. The driver crashes after each step of the world in turn: the slot still ends on the wanted set.
TEST(Admission, ADriverThatCrashesAtAnyStepLeavesTheMoveToAnother) {
  bool finished = false;
  size_t steps = 0;
  for (; !finished && steps < 5000; ++steps) {
    SCOPED_TRACE(steps);
    Admitted a(723);
    ASSERT_TRUE(a.write(0, {'n'}, increment()).committed);
    const auto goal = a.cluster.ids({1, 2, 3});
    a.wanted(goal);
    a.options.settle = 10ms;
    a.start({0, 1, 2, 3});
    for (size_t i = 0; i < steps; ++i) a.world.step();
    finished = a.admissions[0]->status().moved == 1;
    a.crash(0);
    ASSERT_TRUE(a.until([&] { return a.on(goal); }, 30'000));
    const auto after = a.write(1, {'n'}, increment());
    ASSERT_TRUE(after.committed) << after.why;
    ASSERT_EQ(number(after.result), 2u);
  }
  EXPECT_TRUE(finished) << "the driver never finished a move";
  EXPECT_GT(steps, 10u);
}

// 5. A member that is only away stays wanted, so its restart moves nothing.
TEST(Admission, ARestartMovesNothing) {
  Admitted a(724);
  a.start({0, 1, 2, 3});
  a.pass(1000);
  a.crash(2);
  a.pass(10'000);
  a.cluster.restart(2);
  a.start({2});
  a.pass(10'000);
  for (size_t i = 0; i < 3; ++i) EXPECT_EQ(a.cluster.store(i).slot(slot)->served, a.cluster.genesis()) << i;
  for (auto& [i, each] : a.admissions) {
    const auto status = each->status();
    EXPECT_TRUE(status.slots.empty()) << i;
    EXPECT_EQ(status.moved + status.refused + status.failed, 0u) << i;
  }
}

// 6. A set changed again before it has settled makes one move, to the last.
TEST(Admission, ASetChangedTwiceWithinSettleMovesOnce) {
  Admitted a(725, 5);
  a.options.settle = 1000ms;
  a.start({0, 1, 2, 3, 4});
  a.pass(100);
  a.wanted(a.cluster.ids({1, 2, 3}));
  a.admissions[0]->changed();
  a.pass(600);
  const auto waiting = a.shown(0);
  ASSERT_TRUE(waiting);
  EXPECT_EQ(waiting->wanted, a.cluster.ids({1, 2, 3}));
  EXPECT_EQ(waiting->driver, a.cluster.id(0));
  EXPECT_FALSE(waiting->moving);
  // Given in any order, and twice over.
  const auto goal = a.cluster.ids({1, 2, 4});
  a.wanted(a.cluster.ids({4, 2, 1, 2}));
  a.admissions[0]->changed();
  a.pass(700);
  EXPECT_EQ(a.admissions[0]->status().moved, 0u);
  ASSERT_TRUE(a.until([&] { return a.on(goal); }, 10'000));
  EXPECT_EQ(a.cluster.store(4).slot(slot)->served->version, 1u);
  EXPECT_FALSE(a.cluster.store(3).slot(slot) && a.cluster.store(3).slot(slot)->served->version > 0);
}

// 7. The large values go before the move, whose accept then carries none of them.
TEST(Admission, LargeValuesGoBeforeTheMove) {
  Admitted a(726);
  const agree::Bytes large(600 * 1024, 'v');
  for (const auto name : agree::Name{'a', 'b', 'c'}) ASSERT_TRUE(a.write(0, {name}, put(large)).committed);
  a.pass(100);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  a.cluster.recording = true;
  a.start({0, 1, 2, 3});
  size_t names = 0, bytes = 0;
  ASSERT_TRUE(a.until(
      [&] {
        if (const auto shown = a.shown(0)) {
          names = std::max(names, shown->names);
          bytes = std::max(bytes, shown->bytes);
        }
        return a.on(goal);
      },
      10'000));
  EXPECT_EQ(names, 3u);
  EXPECT_EQ(bytes, 3 * large.size());
  size_t seeded = 0;
  for (const auto& each : a.cluster.crossed) {
    if (each.to != 3) continue;
    if (each.type == net::message::agree_seed)
      seeded += each.request_bytes;
    else
      EXPECT_LT(each.request_bytes, 64u * 1024) << "the move carried a value";
  }
  EXPECT_GE(seeded, 3 * large.size());
  for (const auto name : agree::Name{'a', 'b', 'c'}) EXPECT_EQ(a.cluster.store(3).state(slot, {name})->value, large);
}

// 8. What changed after it was seeded is kept as it now is, and what was forgotten stays so. The seeding is held
// open by a catch_up that has seeded and not yet said so.
TEST(Admission, WhatChangesAfterTheSeedingIsWhatIsKept) {
  Admitted a(727);
  ASSERT_TRUE(a.write(0, {'a'}, put(agree::Bytes{1})).committed);
  ASSERT_TRUE(a.write(0, {'b'}, put(agree::Bytes{1})).committed);
  a.pass(100);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  std::function<void(std::string)> caught;
  bool seeded = false;
  a.options.deadline = 60'000ms;
  a.options.look_every = 60'000ms;
  a.options.catch_up = [&](agree::Slot at, agree::ReplicaSet from, identity::NodeId to, std::chrono::milliseconds within, auto done) {
    EXPECT_EQ(at, slot);
    EXPECT_EQ(from, a.cluster.genesis());
    EXPECT_EQ(to, a.cluster.id(3));
    EXPECT_EQ(within, 30'000ms);
    caught = std::move(done);
    a.cluster.agreement(0).seed(Cluster::space, at, from.nodes, from.version, to, 5000ms, a.world.io.get_executor(),
                                [&](const agree::Seeded& outcome) { seeded = outcome.complete; });
  };
  a.start({0});
  ASSERT_TRUE(a.until([&] { return seeded; }, 10'000));
  ASSERT_TRUE(a.write(0, {'a'}, put(agree::Bytes{2, 2})).committed);
  ASSERT_TRUE(a.write(0, {'b'}, put(std::nullopt)).committed);
  std::optional<agree::Outcome> forgotten;
  a.cluster.agreement(0).forget(Cluster::space, slot, {agree::Name{'b'}}, a.cluster.genesis().nodes, 0, 5000ms, a.world.io.get_executor(),
                                [&](agree::Outcome outcome) { forgotten = std::move(outcome); });
  ASSERT_TRUE(a.until([&] { return forgotten.has_value(); }, 10'000));
  ASSERT_TRUE(forgotten->forgotten) << forgotten->why;
  EXPECT_TRUE(a.shown(0)->moving);
  caught({});
  // Told twice: the second says nothing.
  caught("late");
  ASSERT_TRUE(a.until([&] { return a.on(goal); }, 10'000));
  const auto same = [](std::span<const std::optional<agree::Bytes>> current) { return agree::Changed{{current[0]}, {}}; };
  const auto changed = a.write(1, {'a'}, same);
  ASSERT_TRUE(changed.committed) << changed.why;
  EXPECT_EQ(changed.values.at(0), (agree::Bytes{2, 2}));
  const auto gone = a.write(1, {'b'}, same);
  ASSERT_TRUE(gone.committed) << gone.why;
  EXPECT_FALSE(gone.values.at(0));
}

// 9. A driver whose record is behind is refused, hears which set serves the slot, and leaves it there.
TEST(Admission, ADriverThatIsBehindLearnsTheNewerSet) {
  Admitted a(728, 5);
  const auto newer = a.cluster.ids({1, 2, 3});
  // Node 0 hears nothing of the move that leaves it out.
  for (const size_t i : {1, 2, 3, 4}) a.cluster.block(i, 0);
  std::optional<agree::Outcome> moved;
  a.cluster.agreement(1).transfer(Cluster::space, slot, a.cluster.genesis().nodes, 0, newer, 1, 5000ms, a.world.io.get_executor(),
                                  [&](agree::Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(a.until([&] { return moved.has_value(); }, 10'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  a.pass(6000);
  a.cluster.unblock_all();
  ASSERT_EQ(a.cluster.store(0).slot(slot)->served, a.cluster.genesis());
  a.wanted(a.cluster.ids({0, 1, 4}));
  a.start({0});
  ASSERT_TRUE(a.until([&] { return a.admissions[0]->status().refused > 0; }, 20'000));
  a.pass(10'000);
  // It is not in the set that serves, so the slot is no longer its to move: refused once, and not again.
  const auto status = a.admissions[0]->status();
  EXPECT_EQ(status.refused, 1u);
  EXPECT_EQ(status.moved, 0u);
  EXPECT_TRUE(status.slots.empty());
  EXPECT_TRUE(a.on(newer));
}

// 10. A joining node that cannot be reached costs half the deadline, not the move, and is named.
TEST(Admission, AJoiningNodeOutOfReachIsNamedAndTheMoveGoesOn) {
  Admitted a(729);
  ASSERT_TRUE(a.write(0, {'a'}, put(agree::Bytes{7})).committed);
  const auto goal = a.cluster.ids({0, 1, 2, 3});
  a.wanted(goal);
  a.cluster.block(0, 3);
  a.options.settle = 0ms;
  a.start({0});
  std::optional<agree::SlotAdmission> seen;
  const auto begun = a.world.now_ms();
  ASSERT_TRUE(a.until(
      [&] {
        if (auto shown = a.shown(0); shown && !shown->unseeded.empty()) seen = std::move(shown);
        return a.admissions[0]->status().moved == 1;
      },
      20'000));
  EXPECT_LE(a.world.now_ms() - begun, 4100u);
  ASSERT_TRUE(seen);
  ASSERT_EQ(seen->unseeded.size(), 1u);
  EXPECT_EQ(seen->unseeded[0].first, a.cluster.id(3));
  EXPECT_FALSE(seen->unseeded[0].second.empty());
}

// 11. A set without its majority moves nothing; Status keeps the slot, with why and how often it was tried.
TEST(Admission, ASetWithoutItsMajorityStaysAndSaysWhy) {
  Admitted a(730);
  a.wanted(a.cluster.ids({0, 3}));
  a.crash(1);
  a.crash(2);
  a.start({0, 3});
  a.pass(30'000);
  const auto shown = a.shown(0);
  ASSERT_TRUE(shown);
  EXPECT_GT(shown->attempts, 1u);
  EXPECT_FALSE(shown->why.empty());
  EXPECT_EQ(shown->serving, a.cluster.genesis());
  const auto status = a.admissions[0]->status();
  EXPECT_EQ(status.moved, 0u);
  // Paced: a second after the first failure, and never more than look_every apart from its deadline.
  EXPECT_GE(status.failed, 4u);
  EXPECT_LE(status.failed, 12u);
}

// 12. Nothing is called or begun once stop() has returned, with a move in flight.
TEST(Admission, StopLeavesAMoveInFlightToItsDeadline) {
  Admitted a(731);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  auto& admission = a.build(0);
  // Told before it is begun: there is nothing to hurry.
  admission.changed();
  a.pass(100);
  EXPECT_EQ(a.asked, 0u);
  admission.start();
  admission.start();
  ASSERT_TRUE(a.until([&] { return a.shown(0) && a.shown(0)->moving; }, 5000));
  admission.stop();
  const auto asked = a.asked;
  admission.stop();
  admission.start();
  admission.changed();
  a.pass(20'000);
  EXPECT_EQ(a.asked, asked);
  EXPECT_EQ(admission.status().moved, 0u);
}

// A move left pending by a driver that is gone is made again by another, between the same two sets.
TEST(Admission, AnUnfinishedMoveIsFinished) {
  Admitted a(732);
  const auto goal = a.cluster.ids({1, 2, 3});
  // Its driver stops once the old set has taken it, with nothing settled.
  std::optional<agree::Outcome> moved;
  a.cluster.agreement(0).transfer(Cluster::space, slot, a.cluster.genesis().nodes, 0, goal, 1, 5000ms, a.world.io.get_executor(),
                                  [&](agree::Outcome outcome) { moved = std::move(outcome); });
  const auto pending = [&](size_t i) { return a.cluster.store(i).slot(slot) && a.cluster.store(i).slot(slot)->pending_from.has_value(); };
  ASSERT_TRUE(a.until([&] { return pending(1) && pending(2); }, 5000));
  a.crash(0);
  a.pass(5000);
  ASSERT_TRUE(pending(1) && pending(2)) << "nothing was left to finish";
  // What is wanted is not asked while a move is unfinished.
  a.wanted(goal);
  a.start({1, 2, 3});
  ASSERT_TRUE(a.until([&] { return a.on(goal); }, 20'000));
  EXPECT_EQ(a.cluster.store(1).slot(slot)->served->version, 1u);
}

// A node cannot retire itself, so one that is leaving wants its slots kept. It is the first and is live, and the
// next moves them all the same, a deadline later.
TEST(Admission, AFirstNodeThatLeavesTheSlotBeIsPassedOver) {
  Admitted a(741);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  a.want[0] = a.cluster.genesis().nodes;
  a.start({0, 1, 2, 3});
  // Its turn is settle and one deadline after it is first seen to be wanted.
  a.pass(3900);
  for (const size_t i : {size_t(1), size_t(2)}) {
    const auto shown = a.shown(i);
    ASSERT_TRUE(shown) << i;
    EXPECT_EQ(shown->driver, a.cluster.id(0)) << i;
    EXPECT_EQ(shown->attempts, 0u) << i;
  }
  ASSERT_TRUE(a.until([&] { return a.on(goal); }, 2000));
  a.pass(10'000);
  EXPECT_TRUE(a.on(goal));
  EXPECT_EQ(a.cluster.store(1).slot(slot)->served->version, 1u);
  // The second moved it, so the third never had to.
  EXPECT_EQ(a.admissions[1]->status().moved, 1u);
  EXPECT_EQ(a.admissions[2]->status().moved, 0u);
  for (auto& [i, each] : a.admissions) EXPECT_TRUE(each->status().slots.empty()) << i;
}

TEST(Admission, NoMoreThanAtOnceMoveTogether) {
  Admitted a(733);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.options.at_once = 1;
  a.options.settle = 0ms;
  a.options.look_every = 60'000ms;
  a.admissions[0] = std::make_unique<agree::Admission>(
      a.cluster.agreement(0), Cluster::space, [&](agree::Slot) { return goal; }, [](const identity::NodeId&) { return true; }, a.cluster.time(),
      a.world.io.get_executor(), a.options);
  a.admissions[0]->start();
  size_t most = 0;
  // Every slot moves without waiting for the next look at them all.
  ASSERT_TRUE(a.until(
      [&] {
        const auto status = a.admissions[0]->status();
        most = std::max(most, static_cast<size_t>(std::count_if(status.slots.begin(), status.slots.end(), [](const auto& each) { return each.moving; })));
        return status.moved == Cluster::slots;
      },
      20'000));
  EXPECT_EQ(most, 1u);
}

TEST(Admission, NoSetWantedLeavesTheSlotAndSaysSo) {
  Admitted a(734);
  a.wanted({});
  a.start({0});
  a.pass(5000);
  const auto shown = a.shown(0);
  ASSERT_TRUE(shown);
  EXPECT_TRUE(shown->wanted.empty());
  EXPECT_EQ(shown->attempts, 0u);
  EXPECT_EQ(shown->why, "no set is wanted for it");
  EXPECT_EQ(a.admissions[0]->status().failed, 0u) << "a slot that is left is no failure";
}

TEST(Admission, AWantedThatThrowsIsAskedAgain) {
  Admitted a(735);
  const auto goal = a.cluster.ids({1, 2, 3});
  a.wanted(goal);
  a.throws = true;
  a.start({0});
  a.pass(500);
  const auto shown = a.shown(0);
  ASSERT_TRUE(shown);
  EXPECT_EQ(shown->why, "no placement yet");
  EXPECT_EQ(a.admissions[0]->status().failed, 0u);
  a.throws = false;
  EXPECT_TRUE(a.until([&] { return a.on(goal); }, 10'000));
}

// A catch_up that fails, one that throws, and one that never says: the move is made all the same.
TEST(Admission, ACatchUpThatFailsDoesNotStopTheMove) {
  for (const int how : {0, 1, 2}) {
    SCOPED_TRACE(how);
    Admitted a(736 + static_cast<uint64_t>(how));
    const auto goal = a.cluster.ids({1, 2, 3});
    a.wanted(goal);
    a.options.catch_up = [how](agree::Slot, const agree::ReplicaSet&, const identity::NodeId&, std::chrono::milliseconds, const auto& done) {
      if (how == 0) done("no copy to hand");
      if (how == 1) throw std::runtime_error("no copy to hand");
    };
    a.start({0});
    std::vector<std::pair<identity::NodeId, std::string>> unseeded;
    ASSERT_TRUE(a.until(
        [&] {
          if (const auto shown = a.shown(0); shown && !shown->unseeded.empty()) unseeded = shown->unseeded;
          return a.admissions[0]->status().moved == 1;
        },
        10'000));
    ASSERT_EQ(unseeded.size(), 1u);
    EXPECT_EQ(unseeded[0].first, a.cluster.id(3));
    EXPECT_EQ(unseeded[0].second, how == 2 ? "it was not caught up in time" : "no copy to hand");
    EXPECT_TRUE(a.until([&] { return a.on(goal); }, 5000));
  }
}

TEST(Admission, RefusesWhatItCannotRunOn) {
  Admitted a(739);
  const agree::Admission::Wanted wanted = [](agree::Slot) { return Ids{}; };
  const agree::Admission::Live live = [](const identity::NodeId&) { return true; };
  const auto build = [&](std::string space, agree::Admission::Wanted w, agree::Admission::Live l, const contract::TimeSource* time,
                         agree::AdmissionOptions options) {
    agree::Admission(a.cluster.agreement(0), std::move(space), std::move(w), std::move(l), time, a.world.io.get_executor(), std::move(options));
  };
  const auto* time = a.cluster.time();
  EXPECT_NO_THROW(build("sim", wanted, live, time, {}));
  EXPECT_THROW(build("", wanted, live, time, {}), std::invalid_argument);
  EXPECT_THROW(build("sim", {}, live, time, {}), std::invalid_argument);
  EXPECT_THROW(build("sim", wanted, {}, time, {}), std::invalid_argument);
  EXPECT_THROW(build("sim", wanted, live, nullptr, {}), std::invalid_argument);
  const auto with = [&](auto set) {
    agree::AdmissionOptions options;
    set(options);
    return [&build, &wanted, &live, time, options] { build("sim", wanted, live, time, options); };
  };
  EXPECT_THROW(with([](auto& o) { o.settle = -1ms; })(), std::invalid_argument);
  EXPECT_THROW(with([](auto& o) { o.look_every = 0ms; })(), std::invalid_argument);
  EXPECT_THROW(with([](auto& o) { o.deadline = 0ms; })(), std::invalid_argument);
  EXPECT_THROW(with([](auto& o) { o.at_once = 0; })(), std::invalid_argument);
}

// Agreement::recorded(), which a look is made of; and a space this node does not serve, which has nothing to move.
TEST(Admission, ANodesOwnRecordIsReadAlone) {
  Admitted a(740);
  std::optional<std::optional<agree::SlotState>> told;
  const auto read = [&](const std::string& space) {
    told.reset();
    a.cluster.agreement(0).recorded(space, slot, a.world.io.get_executor(), [&](std::optional<agree::SlotState> record) { told = std::move(record); });
    EXPECT_FALSE(told) << "told inline";
    a.until([&] { return told.has_value(); }, 1000);
    return told.value_or(std::nullopt);
  };
  const auto record = read(Cluster::space);
  ASSERT_TRUE(record);
  EXPECT_EQ(record->served, a.cluster.genesis());
  EXPECT_FALSE(read("another"));
  EXPECT_TRUE(told.has_value());
  EXPECT_THROW(a.cluster.agreement(0).recorded(Cluster::space, Cluster::slots, a.world.io.get_executor(), [](const auto&) {}), std::invalid_argument);

  agree::Admission other(
      a.cluster.agreement(0), "another", [](agree::Slot) { return Ids{}; }, [](const identity::NodeId&) { return true; }, a.cluster.time(),
      a.world.io.get_executor(), a.options);
  other.start();
  a.pass(5000);
  EXPECT_TRUE(other.status().slots.empty());
}

}  // namespace
}  // namespace dannan::test::sim
