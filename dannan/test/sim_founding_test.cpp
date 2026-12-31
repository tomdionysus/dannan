//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Founding without a founder (0.16.0; the plan's "0.16.0: founding without a founder", its test plan
// 1 to 10). Whole nodes with no genesis set: one founding act writes a record, every other node
// adopts it from the roster while it runs, and nothing splits the roster on the way.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "dannan/agree/founding.h"
#include "dannan/agree/registers.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/sim/models.h"
#include "dannan/test/fixtures/sim/nodes.h"

namespace dannan::test::sim {
namespace {

using namespace std::chrono_literals;
using agree::Founded;
using agree::Genesis;

constexpr uint32_t slots = 4;
constexpr uint64_t steps = 4'000'000;

// No genesis set, four slots: the founding act's to choose.
void unfounded(SimNodes& nodes) {
  nodes.configure = [](size_t, NodeConfig& config) { config.agreement_slots = slots; };
}

bool lists(Node& node, const identity::NodeId& id) {
  const auto roster = node.context().nodes().active();
  return std::any_of(roster.begin(), roster.end(), [&](const membership::NodeRecord& record) { return record.id == id; });
}

// Every node of `group` up and listing every other.
bool know(SimNodes& nodes, const std::vector<size_t>& group) {
  for (const auto i : group)
    for (const auto j : group)
      if (!nodes.up(i) || !nodes.up(j) || !lists(nodes.node(i), nodes.id(j))) return false;
  return true;
}

std::vector<size_t> all(const SimNodes& nodes) {
  std::vector<size_t> out(nodes.size());
  for (size_t i = 0; i < out.size(); ++i) out[i] = i;
  return out;
}

std::optional<Genesis> held(SimNodes& nodes, size_t i) { return nodes.up(i) ? nodes.node(i).context().founding().record() : std::nullopt; }

// Every node of `group` holds `record`.
bool hold(SimNodes& nodes, const std::vector<size_t>& group, const Genesis& record) {
  return std::all_of(group.begin(), group.end(), [&](size_t i) { return held(nodes, i) == record; });
}

std::vector<identity::NodeId> sorted(std::vector<identity::NodeId> ids) {
  std::sort(ids.begin(), ids.end());
  return ids;
}

std::vector<identity::NodeId> ids_of(const SimNodes& nodes, const std::vector<size_t>& group) {
  std::vector<identity::NodeId> out;
  for (const auto i : group) out.push_back(nodes.id(i));
  return sorted(out);
}

std::string short_of(const identity::NodeId& id) { return identity::to_string(id).substr(0, 8); }
std::string short_of(const agree::FoundingId& id) { return identity::to_string(id).substr(0, 8); }

// The act on node `i`, started now; its result once it ends.
std::shared_ptr<std::optional<Founded>> found(World& world, SimNodes& nodes, size_t i, std::vector<identity::NodeId> set = {},
                                              std::chrono::milliseconds deadline = 10000ms) {
  auto out = std::make_shared<std::optional<Founded>>();
  nodes.node(i).context().founding().found(std::move(set), deadline, world.io.get_executor(), [out](Founded founded) { *out = std::move(founded); });
  return out;
}

// Watches, from now, that no node of `group` that is up ever stops listing another that is up.
struct NobodyLeaves {
  NobodyLeaves(World& world, SimNodes& nodes, std::vector<size_t> group) {
    world.observer = [this, &nodes, group = std::move(group)] {
      for (const auto i : group)
        for (const auto j : group)
          if (nodes.up(i) && nodes.up(j) && !lists(nodes.node(i), nodes.id(j)) && !left)
            left = short_of(nodes.id(j)) + " left " + short_of(nodes.id(i)) + "'s active roster";
    };
  }
  std::optional<std::string> left;
};

// Watches, from now, that no two up nodes ever hold different records.
struct OneRecord {
  OneRecord(World& world, SimNodes& nodes) {
    world.observer = [this, &nodes] {
      for (size_t i = 0; i < nodes.size(); ++i)
        if (const auto record = held(nodes, i)) seen.insert(identity::to_string(record->id));
    };
  }
  std::set<std::string> seen;
};

// 1. Manannan's case: three nodes running as one cluster with no genesis set; the act on one; the other two adopt with no
// restart, nobody leaves anybody's active roster, and a change then commits through each node.
TEST(SimFounding, ARunningClusterIsFoundedLiveAndEveryNodeAdopts) {
  World world(1601);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  const std::string space = "founded";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  NobodyLeaves watch(world, nodes, all(nodes));
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  EXPECT_TRUE((*act)->chosen_here);
  ASSERT_TRUE((*act)->record);
  const auto record = *(*act)->record;
  EXPECT_EQ(record.set, sorted(nodes.ids()));
  EXPECT_EQ(record.founder, nodes.id(0));
  EXPECT_EQ(record.slots, slots);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));
  for (size_t i = 0; i < nodes.size(); ++i) {
    // Shared, as an early return leaves the call to be answered during ~SimNodes.
    const auto out = std::make_shared<std::optional<agree::Outcome>>();
    nodes.node(i).context().agreement().change(
        space, 0, {agree::Name{static_cast<uint8_t>('a' + i)}}, record.set, 0,
        [](std::span<const std::optional<agree::Bytes>>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, {}, 10000ms, world.io.get_executor(),
        [out](agree::Outcome outcome) { *out = std::move(outcome); });
    ASSERT_TRUE(world.run_until([&] { return out->has_value(); }, steps));
    EXPECT_TRUE((*out)->committed) << "through node " << i << ": " << (*out)->why;
  }
  EXPECT_FALSE(watch.left) << *watch.left;
}

// Nightcap's report: the same, with the served-spaces gate seen to hold each space back until the founding. The space opens on every node after the founding,
// and the registers each host made before it commit, with no restart.
TEST(SimFounding, ASpaceServedBeforeTheFoundingOpensOnEveryNodeWithNoRestart) {
  World world(1611);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  std::vector<std::shared_ptr<Store>> stores(nodes.size());
  for (auto& store : stores) store = std::make_shared<Store>(true);
  std::vector<std::unique_ptr<agree::Registers>> registers(nodes.size());
  const std::string space = "founded";
  nodes.host = [&](size_t i, Node& node, bool) {
    node.context().agreement().serve(space, space, stores[i]);
    node.context().nodes().advertise(space, {});
    registers[i] = std::make_unique<agree::Registers>(node.context().agreement(), space, &nodes.clock(i));
  };
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  const auto held_back = [&](size_t i) { return nodes.node(i).context().diagnostics().held_spaces; };
  for (size_t i = 0; i < nodes.size(); ++i) ASSERT_FALSE(held_back(i).empty()) << "node " << i << "'s gate is not a real one";
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto open = world.run_until([&] { return held_back(0).empty() && held_back(1).empty() && held_back(2).empty(); }, steps);
  for (size_t i = 0; i < nodes.size(); ++i)
    for (const auto& still : held_back(i)) ADD_FAILURE() << "node " << i << " holds back " << still.space << ": " << still.why;
  ASSERT_TRUE(open);
  for (size_t i = 0; i < nodes.size(); ++i) {
    // Shared, as an early return leaves the call to be answered during ~SimNodes.
    const auto out = std::make_shared<std::optional<agree::Outcome>>();
    registers[i]->change(
        agree::Name{static_cast<uint8_t>('a' + i)}, [](std::optional<agree::Bytes>) { return agree::Changed{{agree::Bytes{'v'}}, {}}; }, 10000ms,
        world.io.get_executor(), [out](agree::Outcome outcome) { *out = std::move(outcome); });
    ASSERT_TRUE(world.run_until([&] { return out->has_value(); }, steps));
    EXPECT_TRUE((*out)->committed) << "through node " << i << ": " << (*out)->why;
  }
}

// 2. A rolling upgrade: a node that neither answers founding nor fetches (a 0.15 node's shape) blocks the act while it is
// active, stays active on both sides with no record, and adopts once it can; the record's advert decodes under the
// default RecordLimits, 0.15's included.
TEST(SimFounding, ANodeThatKnowsNothingOfFoundingStaysActiveAndLaterAdopts) {
  World world(1602);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  auto& network = nodes.network();
  std::vector<size_t> holds;
  for (const auto type : {net::message::found_prepare, net::message::found_accept, net::message::found_fetch}) {
    holds.push_back(network.hold({type, SimNetwork::Leg::request, std::nullopt, 2}));
    holds.push_back(network.hold({type, SimNetwork::Leg::request, 2, std::nullopt}));
  }
  const auto blocked = found(world, nodes, 0, {}, 3000ms);
  ASSERT_TRUE(world.run_until([&] { return blocked->has_value(); }, steps));
  EXPECT_FALSE((*blocked)->founded);
  EXPECT_EQ((*blocked)->waiting, std::vector<identity::NodeId>{nodes.id(2)});
  EXPECT_NE((*blocked)->why.find(short_of(nodes.id(2))), std::string::npos) << (*blocked)->why;
  EXPECT_TRUE(know(nodes, all(nodes)));

  nodes.stop(2);
  ASSERT_TRUE(world.run_until([&] { return !lists(nodes.node(0), nodes.id(2)) && !lists(nodes.node(1), nodes.id(2)); }, steps));
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto record = *(*act)->record;
  EXPECT_EQ(record.set, ids_of(nodes, {0, 1}));
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, {0, 1}, record); }, steps));

  // Node 0's record as node 1 holds it, its advert included once it has come, decodes under the default limits.
  std::optional<membership::NodeRecord> zero;
  ASSERT_TRUE(world.run_until(
      [&] {
        for (const auto& peer : nodes.node(1).context().nodes().active())
          if (peer.id == nodes.id(0) && peer.advert(agree::genesis_advert_key)) zero = peer;
        return zero.has_value();
      },
      steps));
  net::Writer writer;
  membership::encode(writer, *zero);
  const auto bytes = writer.take();
  net::Reader reader(bytes);
  EXPECT_EQ(membership::decode(reader, membership::RecordLimits{}), *zero);

  // Back, still unable to fetch: kept active on both sides, holding nothing.
  nodes.start(2);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  NobodyLeaves watch(world, nodes, all(nodes));
  const auto until = world.now_ms() + 5000;
  world.run_until([&] { return world.now_ms() >= until; }, steps);
  EXPECT_FALSE(watch.left) << *watch.left;
  EXPECT_FALSE(held(nodes, 2));

  // Upgraded: restarted, it adopts.
  for (const auto id : holds) {
    network.end(id);
    network.drop(id);
  }
  world.observer = {};
  nodes.restart(2);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));
}

// 3. A second founding with another set is refused, naming the record; two sides founded apart refuse each other at the
// handshake once healed, each saying so.
TEST(SimFounding, ASecondFoundingIsRefusedAndTwoFoundingsNeverMeet) {
  World world(1603);
  SimNodes nodes(world, 4, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  nodes.network().partition({{0, 1}, {2, 3}});
  ASSERT_TRUE(world.run_until(
      [&] {
        return know(nodes, {0, 1}) && know(nodes, {2, 3}) && !lists(nodes.node(0), nodes.id(2)) && !lists(nodes.node(0), nodes.id(3)) &&
               !lists(nodes.node(1), nodes.id(2)) && !lists(nodes.node(1), nodes.id(3)) && !lists(nodes.node(2), nodes.id(0)) &&
               !lists(nodes.node(2), nodes.id(1)) && !lists(nodes.node(3), nodes.id(0)) && !lists(nodes.node(3), nodes.id(1));
      },
      steps));
  const auto left = found(world, nodes, 0);
  const auto right = found(world, nodes, 2);
  ASSERT_TRUE(world.run_until([&] { return left->has_value() && right->has_value(); }, steps));
  ASSERT_TRUE((*left)->founded) << (*left)->why;
  ASSERT_TRUE((*right)->founded) << (*right)->why;
  const auto a = *(*left)->record;
  const auto b = *(*right)->record;
  ASSERT_NE(a.id, b.id);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, {0, 1}, a) && hold(nodes, {2, 3}, b); }, steps));

  const auto again = found(world, nodes, 0, ids_of(nodes, {0}));
  ASSERT_TRUE(world.run_until([&] { return again->has_value(); }, steps));
  EXPECT_FALSE((*again)->founded);
  EXPECT_FALSE((*again)->chosen_here);
  EXPECT_EQ((*again)->record, a);
  EXPECT_NE((*again)->why.find(short_of(a.id)), std::string::npos) << (*again)->why;

  // Healed, the two try to meet, and each side refuses the other, saying so in its Status line.
  nodes.network().heal();
  const auto names = [&](size_t i, const Genesis& other) { return nodes.node(i).context().founding().status().find(short_of(other.id)) != std::string::npos; };
  ASSERT_TRUE(world.run_until([&] { return names(0, b) && names(2, a); }, steps))
      << nodes.node(0).context().founding().status() << " / " << nodes.node(2).context().founding().status();
  const auto lines = nodes.log->lines();
  EXPECT_TRUE(std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
    return line.find(short_of(a.id)) != std::string::npos && line.find(short_of(b.id)) != std::string::npos;
  })) << "no line names both records";
  // And never meet: well past the 28 s this split of four takes to heal at this seed with no founding.
  const auto until = world.now_ms() + 60000;
  ASSERT_TRUE(world.run_until([&] { return world.now_ms() >= until; }, steps));
  for (const auto i : {0, 1})
    for (const auto j : {2, 3}) {
      EXPECT_FALSE(lists(nodes.node(i), nodes.id(j)));
      EXPECT_FALSE(lists(nodes.node(j), nodes.id(i)));
    }
  EXPECT_TRUE(hold(nodes, {0, 1}, a) && hold(nodes, {2, 3}, b));
}

// 4. A restart keeps the record, held from the start; a configured genesis set beside it is refused at startup.
TEST(SimFounding, ARestartKeepsTheRecordAndAConfiguredSetBesideItIsRefused) {
  World world(1604);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto record = *(*act)->record;
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));

  nodes.restart(0);
  EXPECT_EQ(held(nodes, 0), record);
  EXPECT_EQ(nodes.node(0).context().agreement().fingerprint(), agree::table_fingerprint(record));

  nodes.stop(1);
  nodes.configure = [&](size_t, NodeConfig& config) {
    config.agreement_slots = slots;
    config.agreement_genesis = {nodes.id(0), nodes.id(1)};
  };
  EXPECT_THROW(nodes.start(1), std::invalid_argument);
  EXPECT_FALSE(nodes.up(1));
}

// A fake peer set for one Founding: each holder answers a fetch with the record the test gives it.
struct Holders {
  explicit Holders(World& in) : world(in) {}
  World& world;
  Time clock{world};
  std::map<identity::NodeId, Genesis> answers;
  std::vector<std::pair<identity::NodeId, net::Bytes>> adverts;
  std::vector<identity::NodeId> asked;
  std::vector<Genesis> adopted;
  std::shared_ptr<RecordingSink> log = std::make_shared<RecordingSink>();

  agree::Founding::Ports ports(const identity::NodeId& self, std::vector<identity::NodeId> active) {
    agree::Founding::Ports out;
    out.executor = world.io.get_executor();
    out.self = self;
    out.slots = slots;
    out.call = [this](const identity::NodeId& to, net::MessageType type, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                      sched::WorkClass, std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done) {
      asked.push_back(to);
      const auto answer = answers.find(to);
      if (type != net::message::found_fetch || answer == answers.end())
        world.after(1, [done] { done(std::nullopt, "no answer"); });
      else
        world.after(1, [done, bytes = agree::encode_genesis(answer->second)] { done(bytes, {}); });
      return contract::Cancel([] {});
    };
    out.active = [active] { return active; };
    out.publish = [](const std::string&, std::optional<net::Bytes>) {};
    out.adverts = [this](const std::string& key) {
      return key == agree::genesis_advert_key ? adverts : std::vector<std::pair<identity::NodeId, net::Bytes>>{};
    };
    out.fresh = [] { return agree::FoundingId{}; };
    out.adopted = [this](const Genesis& record) { adopted.push_back(record); };
    out.store = std::make_shared<agree::MemoryFoundingStore>();
    out.time = &clock;
    out.schedule = [this](std::chrono::milliseconds after, std::function<void()> task) { return world.schedule_cancel(after, std::move(task)); };
    out.log = status::ScopedLogger(log, "found");
    return out;
  }
};

identity::NodeId node_id(uint8_t n) {
  identity::NodeId out;
  out.bytes.fill(n);
  return out;
}

// 5. A record fetched whose digest is not the advert's is refused, and the next holder asked.
TEST(Founding, AFetchedRecordThatIsNotTheAdvertsIsRefusedAndTheNextHolderAsked) {
  World world(1605);
  Holders holders(world);
  const auto self = node_id(1);
  const auto liar = node_id(2);
  const auto honest = node_id(3);
  Genesis good;
  good.slots = slots;
  good.set = {self, liar, honest};
  good.founder = honest;
  good.id.bytes.fill(7);
  auto bad = good;
  bad.founder = liar;
  holders.answers = {{liar, bad}, {honest, good}};
  holders.adverts = {{liar, agree::encode_advert(agree::advert_of(good))}, {honest, agree::encode_advert(agree::advert_of(good))}};
  agree::Founding founding(holders.ports(self, {self, liar, honest}));
  founding.start();
  ASSERT_TRUE(world.run_until([&] { return founding.record().has_value(); }, steps));
  EXPECT_EQ(founding.record(), good);
  EXPECT_EQ(holders.adopted, std::vector<Genesis>{good});
  ASSERT_GE(holders.asked.size(), 2u);
  EXPECT_EQ(holders.asked[0], liar);
  const auto warned = holders.log->lines(status::LogLevel::warn);
  EXPECT_TRUE(std::any_of(warned.begin(), warned.end(), [&](const std::string& line) { return line.find(short_of(liar)) != std::string::npos; }))
      << holders.log->text();
}

// 6. Two founders at the same moment, their prepares held and released together: one record, everywhere; one act chose
// it, and the other's Status line names it and its founder.
TEST(SimFounding, TwoFoundersAtOnceLeaveOneRecord) {
  World world(1606);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  OneRecord one(world, nodes);
  auto& network = nodes.network();
  const auto prepares = network.hold({net::message::found_prepare, SimNetwork::Leg::request});
  const auto first = found(world, nodes, 0);
  const auto second = found(world, nodes, 1);
  ASSERT_TRUE(world.run_until([&] { return network.held(prepares) >= 4; }, steps));
  network.end(prepares);
  network.release(prepares);
  ASSERT_TRUE(world.run_until([&] { return first->has_value() && second->has_value(); }, steps));
  ASSERT_TRUE((*first)->founded) << (*first)->why;
  ASSERT_TRUE((*second)->founded) << (*second)->why;
  ASSERT_EQ((*first)->record, (*second)->record);
  const auto record = *(*first)->record;
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));
  EXPECT_EQ(one.seen.size(), 1u);
  EXPECT_NE((*first)->chosen_here, (*second)->chosen_here);
  const auto& loser = (*first)->chosen_here ? **second : **first;
  EXPECT_NE(loser.why.find(short_of(record.id)), std::string::npos) << loser.why;
  EXPECT_NE(loser.why.find(short_of(record.founder)), std::string::npos) << loser.why;
}

// 7. A node down during the act adopts on its restart; a node first started after the founder has gone adopts from
// another holder.
TEST(SimFounding, ANodeDownAtTheActOrJoiningAfterTheFounderLeftAdopts) {
  World world(1607);
  SimNodes nodes(world, 4, {}, 0, 0, false);
  nodes.configure = [](size_t i, NodeConfig& config) {
    config.agreement_slots = slots;
    if (i == 3) config.bootstrap = {{"127.0.0.1", SimNetwork::port_of(1)}};
  };
  for (const auto i : {0, 1, 2}) nodes.start(i);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, {0, 1, 2}); }, steps));
  nodes.stop(2);
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto record = *(*act)->record;
  EXPECT_EQ(record.set, ids_of(nodes, {0, 1}));
  nodes.start(2);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, {0, 1, 2}, record); }, steps));

  nodes.stop(0);
  ASSERT_TRUE(world.run_until([&] { return !lists(nodes.node(1), nodes.id(0)) && !lists(nodes.node(2), nodes.id(0)); }, steps));
  nodes.start(3);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, {1, 2, 3}, record); }, steps));
}

// 8. A cluster of one founds alone, and a node started later adopts.
TEST(SimFounding, AClusterOfOneFoundsAloneAndALaterNodeAdopts) {
  World world(1608);
  SimNodes nodes(world, 2, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start(0);
  const auto act = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto record = *(*act)->record;
  EXPECT_EQ(record.set, std::vector<identity::NodeId>{nodes.id(0)});
  nodes.start(1);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, {0, 1}, record); }, steps));
}

// 9. Overlapping views, forced: node 5 sees only 3 and 4, node 0 sees 0 to 4, and 3 and 4 see everyone. Neither act may
// choose while they disagree; healed, one record. Then the growing case: an act accepted at two of three ends at its
// deadline, two nodes join, and another founder's act over all five chooses the first act's record.
TEST(SimFounding, OverlappingViewsNeverChooseTwoRecords) {
  World world(1609);
  SimNodes nodes(world, 6, {}, 0, 0, false);
  nodes.configure = [](size_t i, NodeConfig& config) {
    config.agreement_slots = slots;
    if (i == 5) config.bootstrap = {{"127.0.0.1", SimNetwork::port_of(3)}};
  };
  for (const size_t i : {0, 1, 2, 3, 4}) nodes.start(i);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, {0, 1, 2, 3, 4}); }, steps));
  auto& network = nodes.network();
  for (const size_t i : {0, 1, 2}) {
    network.block(5, i);
    network.block(i, 5);
  }
  nodes.start(5);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, {3, 4, 5}); }, steps));
  OneRecord one(world, nodes);
  const auto wide = found(world, nodes, 0, {}, 5000ms);
  const auto narrow = found(world, nodes, 5, {}, 5000ms);
  ASSERT_TRUE(world.run_until([&] { return wide->has_value() && narrow->has_value(); }, steps));
  EXPECT_LE(one.seen.size(), 1u);
  EXPECT_FALSE((*wide)->founded && (*narrow)->founded && (*wide)->record != (*narrow)->record);
  network.heal();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  const auto healed = found(world, nodes, 0);
  ASSERT_TRUE(world.run_until([&] { return healed->has_value(); }, steps));
  ASSERT_TRUE((*healed)->founded) << (*healed)->why;
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), *(*healed)->record); }, steps));
  EXPECT_EQ(one.seen.size(), 1u);
}

TEST(SimFounding, AnActAcceptedAtSomeIsTheRecordALaterActChooses) {
  World world(1610);
  SimNodes nodes(world, 5, {}, 0, 0, false);
  unfounded(nodes);
  for (const size_t i : {0, 1, 2}) nodes.start(i);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, {0, 1, 2}); }, steps));
  auto& network = nodes.network();
  const auto lost = network.hold({net::message::found_accept, SimNetwork::Leg::request, 0, 2});
  const auto first = found(world, nodes, 0, {}, 2000ms);
  ASSERT_TRUE(world.run_until([&] { return first->has_value(); }, steps));
  EXPECT_FALSE((*first)->founded);
  EXPECT_GE(network.held(lost), 1u);
  network.end(lost);
  network.drop(lost);
  OneRecord one(world, nodes);
  for (const size_t i : {3, 4}) nodes.start(i);
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  const auto later = found(world, nodes, 3);
  ASSERT_TRUE(world.run_until([&] { return later->has_value(); }, steps));
  ASSERT_TRUE((*later)->founded) << (*later)->why;
  const auto record = *(*later)->record;
  EXPECT_EQ(record.founder, nodes.id(0));
  EXPECT_EQ(record.set, ids_of(nodes, {0, 1, 2}));
  EXPECT_FALSE((*later)->chosen_here);
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));
  EXPECT_EQ(one.seen.size(), 1u);
}

// 10. A node of the view that stops answering blocks the act, which names it in its Status line and its log until the
// roster drops it; then the act chooses without it, and the node, back, adopts.
TEST(SimFounding, AnUnansweringNodeBlocksTheActWhichNamesItUntilTheRosterDropsIt) {
  World world(1611);
  SimNodes nodes(world, 3, {}, 0, 0, false);
  unfounded(nodes);
  nodes.start_all();
  ASSERT_TRUE(world.run_until([&] { return know(nodes, all(nodes)); }, steps));
  auto& network = nodes.network();
  network.partition({{0, 1}, {2}});
  const auto act = found(world, nodes, 0, {}, 20000ms);
  const auto named = short_of(nodes.id(2));
  // Named while it is still active, before the roster drops it.
  const auto checked = world.now_ms() + 1500;
  world.run_until([&] { return world.now_ms() >= checked || act->has_value(); }, steps);
  ASSERT_FALSE(act->has_value());
  ASSERT_TRUE(lists(nodes.node(0), nodes.id(2)));
  const auto status = nodes.node(0).context().founding().status();
  EXPECT_NE(status.find(named), std::string::npos) << status;
  const auto lines = nodes.log->lines();
  EXPECT_TRUE(std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
    return line.find(named) != std::string::npos && line.find("wait") != std::string::npos;
  })) << nodes.log->text();
  ASSERT_TRUE(world.run_until([&] { return act->has_value(); }, steps));
  ASSERT_TRUE((*act)->founded) << (*act)->why;
  const auto record = *(*act)->record;
  EXPECT_EQ(record.set, ids_of(nodes, {0, 1}));
  network.heal();
  ASSERT_TRUE(world.run_until([&] { return hold(nodes, all(nodes), record); }, steps));
}

// A store that counts what it is asked to keep.
struct CountingStore final : agree::FoundingStore {
  agree::MemoryFoundingStore kept;
  size_t keeps = 0;
  agree::FoundingState load() override { return kept.load(); }
  void keep(const agree::FoundingState& state) override {
    ++keeps;
    kept.keep(state);
  }
};

// A call the test answers when it chooses.
struct HeldCall {
  identity::NodeId to;
  net::MessageType type{};
  net::Bytes payload;
  std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done;
};

agree::Founding::Ports holding_calls(agree::Founding::Ports ports, std::vector<HeldCall>& held) {
  ports.call = [&held](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds, std::chrono::milliseconds,
                       net::Progress, sched::WorkClass, std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done) {
    held.push_back({to, type, std::move(payload), std::move(done)});
    return contract::Cancel([] {});
  };
  return ports;
}

// Node's stop order, row 8: once stop() has returned, a founding step queued before it reaches none of the node's ports.
// The peer's promise is queued on the founding's strand, then the founding is stopped: the step that would have gone on
// to keep the accept and send it must not run, and the act is answered, unfounded. Break: a step run past the gate.
TEST(Founding, AStepQueuedBeforeTheStopReachesNoPortAfterIt) {
  World world(1611);
  Holders holders(world);
  const auto self = node_id(1);
  const auto peer = node_id(2);
  std::vector<HeldCall> held;
  auto ports = holding_calls(holders.ports(self, {self, peer}), held);
  const auto store = std::make_shared<CountingStore>();
  ports.store = store;
  agree::Founding founding(std::move(ports));
  agree::Founding other(holders.ports(peer, {self, peer}));
  founding.start();
  std::optional<Founded> told;
  founding.found({}, 10s, world.io.get_executor(), [&](Founded out) { told = std::move(out); });
  ASSERT_TRUE(world.run_until([&] { return held.size() == 1; }, steps));
  ASSERT_EQ(held[0].type, net::message::found_prepare);
  std::optional<net::Bytes> promise;
  other.serve(self, net::Message{held[0].type, held[0].payload, {}}, [&](net::Message reply) { promise = std::move(reply.payload); });
  ASSERT_TRUE(promise.has_value());
  held[0].done(*promise, {});
  const auto keeps = store->keeps;
  founding.stop();
  ASSERT_TRUE(world.run_until([&] { return told.has_value(); }, steps));
  world.run_until([] { return false; }, steps);
  EXPECT_EQ(held.size(), 1u) << "a step queued before the stop sent " << (held.size() > 1 ? "an accept" : "nothing") << " after it";
  EXPECT_EQ(store->keeps, keeps) << "a step queued before the stop kept the founding register after it";
  EXPECT_FALSE(told->founded);
  EXPECT_EQ(told->why, "the node is stopping");
  EXPECT_FALSE(founding.record().has_value());
}

// The same for a fetch asked for a request naming a table the node lacks: its answer, queued after the stop, adopts
// nothing, and `then` is still told, once. Break: a refused step that does not tell `then`.
TEST(Founding, AFetchAnsweredAfterTheStopAdoptsNothingAndIsTold) {
  World world(1612);
  Holders holders(world);
  const auto self = node_id(1);
  const auto holder = node_id(2);
  Genesis record;
  record.slots = slots;
  record.set = {self, holder};
  record.founder = holder;
  record.id.bytes.fill(9);
  holders.adverts = {{holder, agree::encode_advert(agree::advert_of(record))}};
  std::vector<HeldCall> held;
  agree::Founding founding(holding_calls(holders.ports(self, {self, holder}), held));
  int then = 0;
  founding.fetch_from(holder, [&] { ++then; });
  ASSERT_TRUE(world.run_until([&] { return held.size() == 1; }, steps));
  held[0].done(agree::encode_genesis(record), {});
  founding.stop();
  world.run_until([] { return false; }, steps);
  EXPECT_EQ(then, 1) << "the fetch's `then` is told once";
  EXPECT_TRUE(holders.adopted.empty()) << "a fetch answered after the stop adopted its record";
  EXPECT_FALSE(founding.record().has_value());
}

}  // namespace
}  // namespace dannan::test::sim
