//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A strict page of a slot's names (Registers::names, 0.16.0): every name committed with a value, and no
// other, merged from enough replicas that one holds each, a disagreement settled by a strict read. Mimir's
// KEYS, SCAN, DBSIZE and RANDOMKEY on a strict connection page a hash slot this way.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <stdexcept>
#include <utility>

#include "dannan/agree/registers.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

// Every name in slot 0, as a hash slot scheme may put many names in one slot.
Slot zero(std::span<const uint8_t>, uint32_t) { return 0; }

Changed written(std::optional<Bytes>) { return Changed{{bytes("v")}, {}}; }

net::Message refusal() { return net::error_reply(503, "unavailable", "refused by the test"); }

struct Bench {
  World world;
  Cluster cluster;
  uint64_t clock = 1'000'000;

  explicit Bench(uint64_t seed, size_t nodes = 3) : world(seed), cluster(world, nodes, NetworkFaults{}) {}

  boost::asio::any_io_executor executor() { return world.io.get_executor(); }
  // Node `at`'s facade, every name in slot 0.
  Registers on(size_t at) {
    return Registers(cluster.agreement(at), Cluster::space, cluster.time(), TxnClock{[this] { return ++clock; }, 60'000}, zero);
  }

  template <class Call>
  Outcome ran(Call call) {
    std::optional<Outcome> out;
    call([&](Outcome outcome) { out = std::move(outcome); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out);
    return out ? *out : Outcome{};
  }
  Outcome change(size_t at, const Name& name) {
    auto registers = on(at);
    return ran([&](auto done) { registers.change(name, written, 5000ms, executor(), done); });
  }
  void write(size_t at, const Name& name) {
    const auto out = change(at, name);
    ASSERT_TRUE(out.committed) << out.why;
  }
  void put(Slot slot, const Name& name, std::optional<Bytes> value, size_t at = 0) {
    const auto out = ran([&](auto done) {
      cluster.agreement(at).change(
          Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version,
          [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}}; }, {}, 5000ms, executor(), done);
    });
    ASSERT_TRUE(out.committed) << out.why;
  }
  NamesPage names(size_t at, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds within = 5000ms, Slot slot = 0) {
    auto registers = on(at);
    std::optional<NamesPage> out;
    registers.names(slot, std::move(after), limit, within, executor(), [&](NamesPage page) { out = std::move(page); });
    world.run_until([&] { return out.has_value(); }, 8'000'000);
    EXPECT_TRUE(out);
    return out ? *out : NamesPage{};
  }
};

std::vector<Name> sorted(std::vector<Name> names) {
  std::sort(names.begin(), names.end(), NameBefore{});
  return names;
}

// The stop order's row 10, held_on: a page of names whose node is stopped from inside the round's last send, where a
// stop only marks the agreement ending, asks that node's store nothing once the pages are in, though a name is valued
// on each of them. Node 0 pages: its own page, first in the set's order, is in before the stop, so the round has the
// pages to go on to held_on.
TEST(RegistersNames, APageWhoseNodeEndsAsItsRoundGoesAsksItsStoreNothingAfter) {
  Bench t(430);
  t.write(0, bytes("k1"));
  t.world.run_until([] { return false; }, 200'000);
  auto& store = t.cluster.store(0);
  size_t sent = 0, loads = 0;
  t.cluster.sending = [&](size_t i) {
    if (i != 0 || ++sent != 2) return;
    t.cluster.agreement(0).stop();
    loads = store.loads;
  };
  (void)t.names(0, std::nullopt, 10);
  t.cluster.sending = nullptr;
  ASSERT_GE(sent, 2u) << "the round sent to fewer than both other replicas";
  EXPECT_EQ(store.loads, loads) << "the store was asked after the agreement's stop";
}

// Each page is in byte order, as many as asked, and the next resumes after the last name it gave.
TEST(RegistersNames, APageIsInByteOrderAndTheCursorResumesAfterItsLastName) {
  Bench t(401);
  const std::vector<Name> all = {bytes("k05"), bytes("k01"), Name{0x80}, bytes("k03"), bytes("k02"), bytes("k04")};
  for (const auto& name : all) t.write(0, name);
  const auto want = sorted(all);

  const auto first = t.names(1, std::nullopt, 2);
  ASSERT_TRUE(first.listed) << first.why;
  EXPECT_EQ(first.names, std::vector<Name>(want.begin(), want.begin() + 2));
  EXPECT_TRUE(first.more);
  ASSERT_TRUE(first.last);
  EXPECT_EQ(*first.last, want[1]);

  const auto second = t.names(2, first.last, 3);
  ASSERT_TRUE(second.listed) << second.why;
  EXPECT_EQ(second.names, std::vector<Name>(want.begin() + 2, want.begin() + 5));
  EXPECT_TRUE(second.more);

  const auto third = t.names(0, second.last, 3);
  ASSERT_TRUE(third.listed) << third.why;
  EXPECT_EQ(third.names, std::vector<Name>{want[5]});
  EXPECT_FALSE(third.more);
  EXPECT_EQ(third.last, want[5]);
}

// A name a majority accepted is committed whatever reached anyone after: no commit notice reaches a replica,
// and the asking node is the one replica that never accepted it. It is listed.
TEST(RegistersNames, ANameCommittedWithEveryNoticeLostIsListed) {
  Bench t(402);
  t.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_notice) return refusal();
    if (type == net::message::agree_accept && to == 2) return refusal();
    return std::nullopt;
  };
  t.write(0, bytes("n"));
  t.cluster.refused = [](size_t, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_notice) return refusal();
    return std::nullopt;
  };
  const auto page = t.names(2, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("n")});
  EXPECT_FALSE(page.more);
}

// A name only the proposer accepted was never committed: it is not listed, though a replica paged holds it.
TEST(RegistersNames, ANameAcceptedOnAMinorityOnlyIsNotListed) {
  Bench t(403, 5);
  t.write(1, bytes("kept"));
  t.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_accept && to != 0) return refusal();
    return std::nullopt;
  };
  EXPECT_FALSE(t.change(0, bytes("minority")).committed);
  // Node 1 pages itself, 0 and 2 (3 and 4 refuse their pages), and its read cannot be prepared on node 0, so
  // what node 0 alone accepted is not adopted by it.
  t.cluster.refused = [](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_names && (to == 3 || to == 4)) return refusal();
    if (type == net::message::agree_prepare && to == 0) return refusal();
    return std::nullopt;
  };
  t.cluster.recording = true;
  const auto page = t.names(1, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("kept")});
  EXPECT_TRUE(std::any_of(t.cluster.crossed.begin(), t.cluster.crossed.end(),
                          [](const auto& each) { return each.from == 1 && each.to == 0 && each.type == net::message::agree_names; }));
}

// Of a pair the first member decides alone (the cluster design, 4.2), so it lists alone what is there, and the second
// alone cannot tell every name: the first may have decided one it never heard of.
TEST(RegistersNames, APairsFirstMemberListsAloneAndItsSecondDoesNot) {
  Bench t(405, 2);
  t.write(1, bytes("both"));
  for (const size_t from : {0u, 1u}) t.cluster.block(from, 1 - from);
  t.write(0, bytes("first alone"));
  const auto first = t.names(0, std::nullopt, 10);
  ASSERT_TRUE(first.listed) << first.why;
  EXPECT_EQ(first.names, (std::vector<Name>{bytes("both"), bytes("first alone")}));
  const auto second = t.names(1, std::nullopt, 10, 1000ms);
  EXPECT_FALSE(second.listed);
  EXPECT_NE(second.why.find("1 of its 2 replicas answered for its names"), std::string::npos) << second.why;
}

// A cleared name and a forgotten one hold no value: neither is listed.
TEST(RegistersNames, ClearedAndForgottenNamesAreNotListed) {
  Bench t(404);
  for (const auto* name : {"cleared", "forgotten", "kept"}) t.write(0, bytes(name));
  auto registers = t.on(1);
  ASSERT_TRUE(t.ran([&](auto done) { registers.apply(RegisterOp::clear(bytes("cleared")), 5000ms, t.executor(), done); }).committed);
  ASSERT_TRUE(t.ran([&](auto done) { registers.forget(bytes("forgotten"), 5000ms, t.executor(), done); }).committed);
  const auto page = t.names(2, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("kept")});
}

// A transaction decided committed whose locks are still in its names: each is listed as the record decided,
// a name it cleared not at all, and a record's own name never.
TEST(RegistersNames, ACommittedTransactionsLockedNamesAreListedAsItDecided) {
  Bench t(405);
  const auto id = TxnId::of(10, node(7), node(7));
  TxnRecord record;
  record.state = TxnState::committed;
  record.expiry_stamp = 100;
  record.commit_stamp = 50;
  record.slots = {0};
  record.names = {{bytes("gone"), bytes("made")}};
  record.values = {{std::nullopt, bytes("new")}};
  t.put(0, record_name(id), encode_record(record));
  t.put(0, bytes("gone"), encode_intent(Intent{id, 0, bytes("old")}));
  t.put(0, bytes("made"), encode_intent(Intent{id, 0, std::nullopt}));
  const auto page = t.names(1, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("made")});
}

// No names: an empty page that succeeds, with nothing more.
TEST(RegistersNames, AnEmptySlotAnswersNoNames) {
  Bench t(406);
  const auto page = t.names(0, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_TRUE(page.names.empty());
  EXPECT_FALSE(page.more);
  EXPECT_FALSE(page.last);
}

// Too few replicas answer: told so at the deadline, neither before it (the replicas are paged again until then) nor
// after it. Measured on the world's stepped clock.
TEST(RegistersNames, TheDeadlineIsHonoured) {
  Bench t(407);
  t.write(0, bytes("n"));
  t.cluster.block(0, 1);
  t.cluster.block(0, 2);
  const auto began = t.cluster.time()->now();
  const auto page = t.names(0, std::nullopt, 10, 2000ms);
  EXPECT_FALSE(page.listed);
  EXPECT_FALSE(page.why.empty());
  EXPECT_TRUE(page.names.empty());
  const auto took = t.cluster.time()->now() - began;
  EXPECT_GE(took, std::chrono::milliseconds(2000));
  EXPECT_LE(took, std::chrono::milliseconds(2000));
}

// The caller's limit is the caller's: more than one wire page, paged within.
TEST(RegistersNames, ALimitAboveOnePageIsHonoured) {
  Bench t(408);
  std::vector<Name> all;
  for (int i = 0; i < 1500; ++i) all.push_back(bytes("name " + std::to_string(i)));
  for (size_t i = 0; i < all.size(); ++i) t.write(i % 2, all[i]);
  const auto want = sorted(all);
  const auto first = t.names(2, std::nullopt, 1300, 60000ms);
  ASSERT_TRUE(first.listed) << first.why;
  EXPECT_EQ(first.names, std::vector<Name>(want.begin(), want.begin() + 1300));
  EXPECT_TRUE(first.more);
  const auto rest = t.names(2, first.last, 1000, 60000ms);
  ASSERT_TRUE(rest.listed) << rest.why;
  EXPECT_EQ(rest.names, std::vector<Name>(want.begin() + 1300, want.end()));
  EXPECT_FALSE(rest.more);
}

// The slot moves between two pages: the second is paged from the set it moved to.
TEST(RegistersNames, ASlotThatMovesBetweenPagesIsFollowed) {
  Bench t(409, 5);
  const std::vector<Name> all = {bytes("a"), bytes("b"), bytes("c"), bytes("d")};
  for (const auto& name : all) t.write(0, name);
  const auto first = t.names(0, std::nullopt, 2);
  ASSERT_TRUE(first.listed) << first.why;
  EXPECT_EQ(first.names, std::vector<Name>(all.begin(), all.begin() + 2));
  auto mover = t.on(0);
  ASSERT_TRUE(t.ran([&](auto done) { mover.found_on(t.cluster.ids({0, 1, 2}), 20000ms, t.executor(), done); }).committed);
  const auto second = t.names(0, first.last, 10);
  ASSERT_TRUE(second.listed) << second.why;
  EXPECT_EQ(second.names, std::vector<Name>(all.begin() + 2, all.end()));
  EXPECT_FALSE(second.more);
}

// Slot 0 of five nodes served by 2, 3 and 4, with `names` in it, so that nodes 0 and 1 are outside its set.
struct FromOutside : Bench {
  size_t asked = 0;
  explicit FromOutside(uint64_t seed, const std::vector<Name>& all) : Bench(seed, 5) {
    auto founder = on(2);
    EXPECT_TRUE(ran([&](auto done) { founder.found_on(cluster.ids({2, 3, 4}), 20000ms, executor(), done); }).committed);
    for (const auto& name : all) write(2, name);
    cluster.arriving = [this](size_t, size_t, net::MessageType type, const net::Bytes&) { asked += type == net::message::agree_list; };
  }
  // The member asked first, by the set's own order of its nodes.
  size_t first() {
    const auto set = ReplicaSet::of(cluster.ids({2, 3, 4}), 0);
    for (const size_t at : {2, 3, 4})
      if (cluster.id(at) == set.nodes[0]) return at;
    return 0;
  }
};

// From outside the slot's set a member makes the page: the same names, cursor and order as from inside, and told by whom.
TEST(RegistersNames, ANodeOutsideTheSetHasAMemberPageIt) {
  const std::vector<Name> all = {bytes("a"), bytes("b"), bytes("c"), bytes("d")};
  FromOutside t(412, all);
  const auto first = t.names(0, std::nullopt, 3);
  ASSERT_TRUE(first.listed) << first.why;
  EXPECT_EQ(first.names, std::vector<Name>(all.begin(), all.begin() + 3));
  EXPECT_TRUE(first.more);
  EXPECT_EQ(first.last, all[2]);
  EXPECT_FALSE(first.answered.empty());
  for (const auto& node : first.answered) EXPECT_NE(node, t.cluster.id(0));
  const auto rest = t.names(0, first.last, 3);
  ASSERT_TRUE(rest.listed) << rest.why;
  EXPECT_EQ(rest.names, std::vector<Name>{all[3]});
  EXPECT_FALSE(rest.more);
  EXPECT_EQ(t.asked, 2u);
}

// More than a member answers at once: asked again after each page's last name, until the caller's limit.
TEST(RegistersNames, ALimitAboveOnePageIsHonouredFromOutsideTheSet) {
  std::vector<Name> all;
  for (int i = 0; i < 1500; ++i) all.push_back(bytes("name " + std::to_string(i)));
  FromOutside t(413, all);
  const auto want = sorted(all);
  const auto page = t.names(0, std::nullopt, 1300, 60000ms);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>(want.begin(), want.begin() + 1300));
  EXPECT_TRUE(page.more);
  EXPECT_EQ(page.last, want[1299]);
  EXPECT_EQ(t.asked, 2u);
}

// Names too long for one message are answered over several, none lost between them.
TEST(RegistersNames, APageOfLongNamesIsCutToAMessageAndAskedOn) {
  std::vector<Name> all;
  for (uint8_t i = 0; i < 40; ++i) all.push_back(Name(60 * 1024, i));
  FromOutside t(414, all);
  const auto page = t.names(0, std::nullopt, 100, 60000ms);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, all);
  EXPECT_FALSE(page.more);
  EXPECT_GT(t.asked, 1u);
}

// A member that goes silent changed nothing, so the next pages instead.
TEST(RegistersNames, ASilentMemberIsPassedForTheNext) {
  FromOutside t(415, {bytes("n")});
  t.cluster.block(t.first(), 0);
  const auto page = t.names(0, std::nullopt, 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("n")});
  EXPECT_EQ(t.asked, 2u);
}

// A page that answers no further than it was asked after would be asked for ever: its member is passed.
TEST(RegistersNames, AMemberWhosePageDoesNotMoveOnIsPassed) {
  FromOutside t(416, {bytes("a"), bytes("b")});
  t.cluster.altered = [stuck_at = t.first()](size_t to, net::MessageType type, net::Bytes payload) {
    if (type != net::message::agree_list || to != stuck_at) return payload;
    NamesPage stuck;
    stuck.listed = stuck.more = true;
    stuck.last = bytes("a");
    return encode_names_page(stuck);
  };
  const auto page = t.names(0, bytes("a"), 10);
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("b")});
  EXPECT_EQ(t.asked, 2u);
}

// The members stop answering after the first page: what it proved is answered, with more to ask for.
TEST(RegistersNames, WhatWasProvenIsAnsweredOnceNoMemberAnswers) {
  std::vector<Name> all;
  for (int i = 0; i < 1100; ++i) all.push_back(bytes("name " + std::to_string(i)));
  FromOutside t(417, all);
  t.cluster.refused = [&t](size_t, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_list && t.asked > 1) return refusal();
    return std::nullopt;
  };
  const auto page = t.names(0, std::nullopt, 1100, 60000ms);
  ASSERT_TRUE(page.listed) << page.why;
  const auto want = sorted(all);
  EXPECT_EQ(page.names, std::vector<Name>(want.begin(), want.begin() + max_names_page));
  EXPECT_TRUE(page.more);
  EXPECT_FALSE(page.serving);
}

// The slot moved since this node last learned its set: the member asked names the new one, and is followed.
TEST(RegistersNames, AMovedSlotIsFollowedFromOutsideTheSet) {
  Bench t(418, 7);
  auto mover = t.on(2);
  ASSERT_TRUE(t.ran([&](auto done) { mover.found_on(t.cluster.ids({1, 2, 3}), 20000ms, t.executor(), done); }).committed);
  t.write(2, bytes("n"));
  auto registers = t.on(0);
  const auto paged = [&] {
    std::optional<NamesPage> out;
    registers.names(0, std::nullopt, 10, 5000ms, t.executor(), [&](NamesPage page) { out = std::move(page); });
    t.world.run_until([&] { return out.has_value(); }, 8'000'000);
    return out.value_or(NamesPage{});
  };
  ASSERT_TRUE(paged().listed);
  ASSERT_TRUE(t.ran([&](auto done) { mover.found_on(t.cluster.ids({2, 5, 6}), 20000ms, t.executor(), done); }).committed);
  const auto page = paged();
  ASSERT_TRUE(page.listed) << page.why;
  EXPECT_EQ(page.names, std::vector<Name>{bytes("n")});
  EXPECT_EQ(registers.serving(0).nodes, ReplicaSet::of(t.cluster.ids({2, 5, 6}), 0).nodes);
}

// The wire of both: every field crosses, what a later version appends is passed over, and what no member sends is refused.
TEST(RegistersNames, TheRequestAndThePageCrossTheWire) {
  const auto set = ReplicaSet::of({node(1), node(2)}, 3);
  const ListMessage asked{"s", 7, set, 5, bytes("k"), 10, 900ms};
  auto sent = encode(asked);
  sent.push_back(0xab);
  const auto read = decode_list(sent);
  EXPECT_EQ(read.space, "s");
  EXPECT_EQ(read.table, 7u);
  EXPECT_EQ(read.set, set);
  EXPECT_EQ(read.slot, 5u);
  EXPECT_EQ(read.after, bytes("k"));
  EXPECT_EQ(read.limit, 10u);
  EXPECT_EQ(read.deadline, 900ms);
  for (const uint32_t limit : {0u, max_names_page + 1}) {
    auto wrong = asked;
    wrong.limit = limit;
    EXPECT_THROW(decode_list(encode(wrong)), net::DecodeError) << limit;
  }

  NamesPage page{true, {bytes("a"), bytes("b")}, true, bytes("c"), {node(1)}, "why", set};
  auto told = encode_names_page(page);
  told.push_back(0xab);
  const auto back = decode_names_page(told);
  EXPECT_TRUE(back.listed);
  EXPECT_EQ(back.names, page.names);
  EXPECT_TRUE(back.more);
  EXPECT_EQ(back.last, page.last);
  EXPECT_EQ(back.answered, page.answered);
  EXPECT_EQ(back.why, "why");
  EXPECT_EQ(back.serving, set);

  auto disordered = page;
  std::swap(disordered.names[0], disordered.names[1]);
  EXPECT_THROW(decode_names_page(encode_names_page(disordered)), net::DecodeError);
  auto unproven = page;
  unproven.listed = false;
  EXPECT_THROW(decode_names_page(encode_names_page(unproven)), net::DecodeError);
  auto short_of = page;
  short_of.last = bytes("a");
  EXPECT_THROW(decode_names_page(encode_names_page(short_of)), net::DecodeError);
  short_of.last.reset();
  EXPECT_THROW(decode_names_page(encode_names_page(short_of)), net::DecodeError);
  auto over = page;
  over.names.resize(max_names_page + 1);
  EXPECT_THROW(encode_names_page(over), std::invalid_argument);
}

// With every member refusing, a node outside the slot's set is told which set serves it, as change() is.
TEST(RegistersNames, ANodeOutsideTheSetIsRefusedWithTheSet) {
  Bench t(410, 5);
  auto founder = t.on(2);
  ASSERT_TRUE(t.ran([&](auto done) { founder.found_on(t.cluster.ids({2, 3, 4}), 20000ms, t.executor(), done); }).committed);
  t.write(2, bytes("n"));
  t.cluster.refused = [](size_t, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_list) return refusal();
    return std::nullopt;
  };
  const auto page = t.names(0, std::nullopt, 10);
  EXPECT_FALSE(page.listed);
  ASSERT_TRUE(page.serving);
  EXPECT_EQ(page.serving->nodes, ReplicaSet::of(t.cluster.ids({2, 3, 4}), 0).nodes);
}

// A slot past the table is refused saying so; a limit of none is the caller's error.
TEST(RegistersNames, ASlotPastTheTableIsRefusedAndALimitOfNoneThrows) {
  Bench t(411);
  const auto page = t.names(0, std::nullopt, 10, 5000ms, Cluster::slots);
  EXPECT_FALSE(page.listed);
  EXPECT_NE(page.why.find("past the table"), std::string::npos) << page.why;
  auto registers = t.on(0);
  EXPECT_THROW(registers.names(0, std::nullopt, 0, 5000ms, t.executor(), [](NamesPage) {}), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::agree
