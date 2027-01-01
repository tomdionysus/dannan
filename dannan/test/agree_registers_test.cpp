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
#include <array>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <functional>
#include <set>
#include <tuple>
#include <utility>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/operations.h"
#include "dannan/agree/registers.h"
#include "dannan/agree/wire.h"
#include "dannan/contract/hlc.h"
#include "dannan/net/codec.h"
#include "dannan/test/fixtures/sim/agreement.h"
#include "dannan/test/fixtures/stepped_time.h"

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

Name numbered(size_t i) {
  const auto text = "n" + std::to_string(i);
  return Name(text.begin(), text.end());
}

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
  const auto call = [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                       sched::WorkClass, std::function<void(std::optional<net::Bytes>, std::string)>) { return contract::Cancel([] {}); };
  const auto advertises = [](const identity::NodeId&, const std::string&) { return true; };
  test::SteppedTime time;
  Agreement first(io.get_executor(), node(1), node(7), table, call, advertises, &time);
  Agreement restarted(io.get_executor(), node(1), node(8), table, call, advertises, &time);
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
  EXPECT_EQ(window.note(op(1, 1), reply("OK"), 1000, 1000), Noted::noted);
  EXPECT_EQ(window.find(op(1, 1)), reply("OK"));
  EXPECT_FALSE(window.find(op(1, 2)));
  EXPECT_EQ(window.size(), 1u);
  // Noting it again keeps the first reply: it was applied once.
  EXPECT_EQ(window.note(op(1, 1), reply("again"), 1001, 1001), Noted::noted);
  EXPECT_EQ(window.find(op(1, 1)), reply("OK"));
  EXPECT_EQ(window.size(), 1u);
}

// Kept inside the value: what is encoded decodes to the same window.
TEST(AppliedWindow, EncodesAndDecodes) {
  AppliedWindow window;
  for (uint64_t i = 0; i < 10; ++i) ASSERT_EQ(window.note(op(2, i), reply(std::to_string(i)), 5000 + i, 5000 + i), Noted::noted);
  const auto decoded = AppliedWindow::decode(window.encode());
  EXPECT_EQ(decoded.size(), 10u);
  for (uint64_t i = 0; i < 10; ++i) EXPECT_EQ(decoded.find(op(2, i)), reply(std::to_string(i)));
  EXPECT_EQ(decoded.encode(), window.encode());
  EXPECT_EQ(AppliedWindow::decode(AppliedWindow().encode()).size(), 0u);
}

TEST(AppliedWindow, MalformedBytesAreRefused) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(3, 1), reply("r"), 1, 1), Noted::noted);
  auto bytes = window.encode();
  bytes.pop_back();
  EXPECT_THROW(AppliedWindow::decode(bytes), std::runtime_error);
  EXPECT_THROW(AppliedWindow::decode(Bytes{9}), std::runtime_error);
  bytes = window.encode();
  bytes.push_back(0);
  EXPECT_THROW(AppliedWindow::decode(bytes), std::runtime_error);
}

// The horizon is measured against the proposing node's wall clock: an id older than it is dropped when
// another is noted.
TEST(AppliedWindow, IdsPastTheHorizonAreDropped) {
  AppliedWindow window(AppliedWindow::Bounds{1024, std::chrono::milliseconds(120000)});
  ASSERT_EQ(window.note(op(4, 1), reply("old"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(4, 2), reply("newer"), 100000, 100000), Noted::noted);
  EXPECT_TRUE(window.find(op(4, 1)));
  ASSERT_EQ(window.note(op(4, 3), reply("newest"), 121001, 121001), Noted::noted);
  EXPECT_FALSE(window.find(op(4, 1)));
  EXPECT_TRUE(window.find(op(4, 2)));
  EXPECT_EQ(window.size(), 2u);
}

// Full of live ids, it refuses rather than evict one: an evicted id could be applied twice.
TEST(AppliedWindow, FullOfLiveIdsItRefuses) {
  AppliedWindow window(AppliedWindow::Bounds{3, std::chrono::milliseconds(120000)});
  for (uint64_t i = 0; i < 3; ++i) ASSERT_EQ(window.note(op(5, i), reply("r"), 1000 + i, 1000 + i), Noted::noted);
  EXPECT_EQ(window.note(op(5, 9), reply("r"), 1003, 1003), Noted::full);
  EXPECT_FALSE(window.find(op(5, 9)));
  EXPECT_EQ(window.size(), 3u);
  for (uint64_t i = 0; i < 3; ++i) EXPECT_TRUE(window.find(op(5, i)));
  // Once the oldest pass the horizon, there is room again.
  EXPECT_EQ(window.note(op(5, 9), reply("r"), 1000 + 120001, 1000 + 120001), Noted::noted);
  EXPECT_TRUE(window.find(op(5, 9)));
}

// A decoded window keeps the bounds it is given, not the ones it was written under.
TEST(AppliedWindow, ADecodedWindowKeepsItsOwnBounds) {
  AppliedWindow window;
  for (uint64_t i = 0; i < 4; ++i) ASSERT_EQ(window.note(op(6, i), reply("r"), 10 + i, 10 + i), Noted::noted);
  auto tight = AppliedWindow::decode(window.encode(), AppliedWindow::Bounds{4, std::chrono::milliseconds(120000)});
  EXPECT_EQ(tight.note(op(6, 9), reply("r"), 20, 20), Noted::full);
}

// An id the window may have dropped is refused, not taken as new: its operation may have been
// applied, and applying it again is what the window is for (Mimir, 2026-12-10). One issued when nothing
// dropped was is taken: it was never here.
TEST(AppliedWindow, AnIdItMayHaveDroppedIsRefusedNotTakenAsNew) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(7, 1), reply("first"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(8, 1), reply("other"), 121001, 121001), Noted::noted);
  ASSERT_FALSE(window.find(op(7, 1)));
  EXPECT_EQ(window.note(op(7, 1), reply("twice"), 1000, 121002), Noted::too_old);
  EXPECT_FALSE(window.find(op(7, 1)));
  EXPECT_EQ(window.size(), 1u);
  EXPECT_EQ(window.note(op(7, 2), reply("kept"), 1001, 121002), Noted::noted);
  // Stored and read back, it refuses as before.
  auto stored = AppliedWindow::decode(window.encode());
  EXPECT_EQ(stored.note(op(7, 1), reply("twice"), 1000, 121002), Noted::too_old);
}

// A refusal for want of room still remembers what it dropped on the way to it.
TEST(AppliedWindow, AFullWindowRemembersWhatItDropped) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(9, 1), reply("old"), 1000, 1000), Noted::noted);
  for (uint64_t i = 2; i < 5; ++i) ASSERT_EQ(window.note(op(9, i), reply("r"), 120000 + i, 120000 + i), Noted::noted);
  auto tight = AppliedWindow::decode(window.encode(), AppliedWindow::Bounds{3, std::chrono::milliseconds(120000)});
  ASSERT_EQ(tight.note(op(9, 9), reply("r"), 122000, 122000), Noted::full);
  ASSERT_FALSE(tight.find(op(9, 1)));
  EXPECT_EQ(tight.note(op(9, 1), reply("twice"), 1000, 121002), Noted::too_old);
}

// What a call drops counts against the operation it is noting, too.
TEST(AppliedWindow, ADropInTheSameCallCounts) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(10, 1), reply("held"), 2000, 2000), Noted::noted);
  EXPECT_EQ(window.note(op(10, 2), reply("same time"), 2000, 200000), Noted::too_old);
  EXPECT_EQ(window.note(op(10, 3), reply("newer"), 2001, 200000), Noted::noted);
}

// An issue time too far past the proposing node's wall clock is refused before it changes anything; one
// on the bound is taken.
TEST(AppliedWindow, AnIssueTimeTooFarAheadIsRefused) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(11, 1), reply("held"), 1000000, 1000000), Noted::noted);
  const auto before = window.encode();
  EXPECT_EQ(window.note(op(11, 2), reply("ahead"), 1005001, 1000000), Noted::ahead);
  EXPECT_EQ(window.encode(), before);
  EXPECT_EQ(window.note(op(11, 3), reply("bound"), 1005000, 1000000), Noted::noted);
}

// A node whose whole clock jumped an hour, before its peers found it out: its operation is taken,
// and the others' next ones still are, for only what was dropped is refused.
TEST(AppliedWindow, AProposerFarAheadDoesNotHoldOffTheOthers) {
  constexpr uint64_t hour = 3600000;
  AppliedWindow window;
  ASSERT_EQ(window.note(op(12, 1), reply("a"), 1000000, 1000000), Noted::noted);
  ASSERT_EQ(window.note(op(13, 1), reply("jumped"), 1000000 + hour, 1000000 + hour), Noted::noted);
  EXPECT_EQ(window.note(op(12, 2), reply("b"), 1000001, 1000001), Noted::noted);
  EXPECT_EQ(window.note(op(14, 1), reply("c"), 1000002, 1000002), Noted::noted);
  EXPECT_EQ(window.note(op(12, 1), reply("twice"), 1000000, 1000003), Noted::too_old);
  EXPECT_EQ(window.find(op(12, 2)), reply("b"));
}

// The same, unnoticed for longer than the horizon, so that it drops its own far-ahead id: the times
// below that id stay open to the others, and neither its id nor theirs is taken twice.
TEST(AppliedWindow, AFarAheadIdDroppedLeavesTheTimesBelowItOpen) {
  constexpr uint64_t hour = 3600000;
  AppliedWindow window;
  ASSERT_EQ(window.note(op(18, 1), reply("a"), 1000000, 1000000), Noted::noted);
  ASSERT_EQ(window.note(op(19, 1), reply("jumped"), 1000000 + hour, 1000000 + hour), Noted::noted);
  ASSERT_EQ(window.note(op(19, 2), reply("again"), 1120001 + hour, 1120001 + hour), Noted::noted);
  ASSERT_FALSE(window.find(op(19, 1)));
  auto stored = AppliedWindow::decode(window.encode());
  EXPECT_EQ(stored.encode(), window.encode());
  EXPECT_EQ(stored.note(op(18, 2), reply("b"), 1120002, 1120002), Noted::noted);
  EXPECT_EQ(stored.note(op(18, 1), reply("twice"), 1000000, 1120003), Noted::too_old);
  EXPECT_EQ(stored.note(op(19, 1), reply("twice"), 1000000 + hour, 1000000 + hour), Noted::too_old);
}

// The spans it remembers are bounded: past eight the two lowest are one, so it refuses more of the
// longest past and never less.
TEST(AppliedWindow, ManyIdleSpellsAreRememberedInBoundedRoom) {
  constexpr uint64_t day = 86400000;
  AppliedWindow window;
  for (uint64_t i = 1; i <= 8; ++i) ASSERT_EQ(window.note(op(20, i), reply("r"), i * day, i * day), Noted::noted);
  const auto seven = window.encode().size();
  for (uint64_t i = 9; i <= 20; ++i) ASSERT_EQ(window.note(op(20, i), reply("r"), i * day, i * day), Noted::noted);
  EXPECT_EQ(window.encode().size(), seven + 16) << "one span more, and no more than that";
  EXPECT_EQ(AppliedWindow::decode(window.encode()).encode(), window.encode());
  for (uint64_t i = 1; i < 20; ++i) EXPECT_EQ(window.note(op(20, i), reply("twice"), i * day, 20 * day), Noted::too_old) << i;
  // Between the spans kept apart nothing was dropped; between the two joined, it can no longer say.
  EXPECT_EQ(window.note(op(20, 99), reply("r"), day + day / 2, 20 * day), Noted::too_old);
}

// A span far ahead is never joined to the past below it while there are lower ones to join, so the
// present stays open whatever one fast node dropped.
TEST(AppliedWindow, AFarAheadSpanIsKeptApartFromThePresent) {
  constexpr uint64_t day = 86400000;
  AppliedWindow window;
  for (uint64_t i = 1; i <= 3; ++i) ASSERT_EQ(window.note(op(23, i), reply("r"), i * day, i * day), Noted::noted);
  ASSERT_EQ(window.note(op(24, 1), reply("jumped"), 100 * day, 100 * day), Noted::noted);
  ASSERT_EQ(window.note(op(24, 2), reply("again"), 101 * day, 101 * day), Noted::noted);
  for (uint64_t i = 4; i <= 20; ++i) ASSERT_EQ(window.note(op(23, i), reply("r"), i * day, i * day), Noted::noted) << i;
  EXPECT_EQ(window.note(op(25, 1), reply("r"), 20 * day + 1, 20 * day + 1), Noted::noted);
  EXPECT_EQ(window.note(op(24, 1), reply("twice"), 100 * day, 100 * day), Noted::too_old);
  for (uint64_t i = 1; i < 20; ++i) EXPECT_EQ(window.note(op(23, i), reply("twice"), i * day, 20 * day + 2), Noted::too_old) << i;
}

// Spans out of order, or more than any window keeps, did not come from encode().
TEST(AppliedWindow, MalformedSpansAreRefused) {
  const auto with = [](uint8_t count, const std::vector<uint64_t>& ends) {
    net::Writer out;
    out.u8(2);
    out.u8(count);
    for (const auto end : ends) out.u64(end);
    out.u32(0);
    return out.take();
  };
  EXPECT_EQ(AppliedWindow::decode(with(2, {1, 2, 3, 4})).size(), 0u);
  EXPECT_THROW(AppliedWindow::decode(with(1, {2, 1})), std::runtime_error);
  EXPECT_THROW(AppliedWindow::decode(with(2, {1, 3, 3, 4})), std::runtime_error);
  EXPECT_THROW(AppliedWindow::decode(with(9, {1, 1, 3, 3, 5, 5, 7, 7, 9, 9, 11, 11, 13, 13, 15, 15, 17, 17})), std::runtime_error);
}

// Where the hybrid clock's ceiling is kept, for one run after another.
struct KeptCeiling final : contract::HlcCeiling {
  uint64_t at = 0;
  uint64_t load() override { return at; }
  void raise(uint64_t unix_ms) override { at = unix_ms; }
};

// A node whose clock was an hour fast, then put right, has a hybrid clock an hour ahead still (Mimir,
// 2026-12-10); its wall is right at once. So the window is told wall times: the issue time a stamp
// would have given is refused, and what it issues now holds nobody off.
TEST(AppliedWindow, ANodeOnceAnHourFastIsJudgedByItsWall) {
  constexpr uint64_t hour = 3600000;
  test::SteppedWall wall(1000000 + hour);
  KeptCeiling ceiling;
  const auto stamped = contract::HybridClock(wall, ceiling).now().unix_ms();
  ASSERT_GE(stamped, 1000000 + hour);
  wall.advance(-1h);
  ASSERT_EQ(wall.unix_ms(), 1000000u);
  AppliedWindow window;
  EXPECT_EQ(window.note(op(21, 1), reply("r"), stamped, wall.unix_ms()), Noted::ahead);
  EXPECT_EQ(window.note(op(21, 2), reply("r"), wall.unix_ms(), wall.unix_ms()), Noted::noted);
  EXPECT_EQ(window.note(op(22, 1), reply("r"), 1000001, 1000001), Noted::noted);
}

// A window as 0.13.0 to 0.14.1 wrote it: format 1, its newest issue time, then its ids.
Bytes first_format(uint64_t newest, const std::vector<std::pair<OperationId, uint64_t>>& ids) {
  net::Writer out;
  out.u8(1);
  out.u64(newest);
  out.u32(static_cast<uint32_t>(ids.size()));
  for (const auto& [id, issued] : ids) {
    out.fixed(id.bytes);
    out.u64(issued);
    out.bytes(reply("kept"));
  }
  return out.take();
}

TEST(AppliedWindow, AFirstFormatWindowIsReadAndRefusesWhatItMayHaveDropped) {
  const auto stored = first_format(1000000, {{op(15, 1), 1000000}});
  auto window = AppliedWindow::decode(stored);
  EXPECT_EQ(window.find(op(15, 1)), reply("kept"));
  // Not changed until something is noted.
  EXPECT_EQ(window.encode(), stored);
  EXPECT_EQ(window.note(op(15, 2), reply("r"), 879999, 1000001), Noted::too_old);
  EXPECT_EQ(window.note(op(15, 3), reply("r"), 880000, 1000001), Noted::noted);
  EXPECT_EQ(AppliedWindow::decode(window.encode()).encode(), window.encode());
}

// One that had taken an issue time an hour ahead holds nobody off, and its ids leave a horizon from
// now, not an hour on; what it dropped longer ago than the horizon is still refused.
TEST(AppliedWindow, AFirstFormatWindowFarAheadDoesNotBlockItsValue) {
  constexpr uint64_t hour = 3600000;
  auto window = AppliedWindow::decode(first_format(1000000 + hour, {{op(16, 1), 1000000 + hour}}), AppliedWindow::Bounds{2});
  EXPECT_EQ(window.note(op(17, 1), reply("old"), 879999, 1000000), Noted::too_old);
  EXPECT_EQ(window.note(op(17, 2), reply("new"), 1000000, 1000000), Noted::noted);
  EXPECT_EQ(window.find(op(16, 1)), reply("kept"));
  EXPECT_EQ(window.note(op(17, 3), reply("later"), 1120001, 1120001), Noted::noted);
  EXPECT_FALSE(window.find(op(16, 1)));
}

// An id of node `n`'s start `e`: its issuer is (node(n), node(e)).
OperationId op_of(uint8_t n, uint8_t e, uint64_t counter) {
  auto out = op(n, counter);
  std::fill(out.bytes.begin() + 16, out.bytes.begin() + 32, e);
  return out;
}

AppliedWindow::Bounds v3(size_t count = 1024) {
  AppliedWindow::Bounds out;
  out.count = count;
  out.encoding = WindowEncoding::v3;
  return out;
}

// A window as 0.15.0 wrote it: format 2, its spans, then its ids in the order noted.
Bytes second_format(const std::vector<std::pair<uint64_t, uint64_t>>& spans, const std::vector<std::tuple<OperationId, uint64_t, std::string>>& ids) {
  net::Writer out;
  out.u8(2);
  out.u8(static_cast<uint8_t>(spans.size()));
  for (const auto& [from, to] : spans) {
    out.u64(from);
    out.u64(to);
  }
  out.u32(static_cast<uint32_t>(ids.size()));
  for (const auto& [id, issued, text] : ids) {
    out.fixed(id.bytes);
    out.u64(issued);
    out.bytes(reply(text));
  }
  return out.take();
}

TEST(AppliedWindow, AnIdNamesItsIssuerAndCounter) {
  const auto id = op_of(4, 9, 0x0102030405060708ull);
  EXPECT_EQ(id.counter(), 0x0102030405060708ull);
  OperationIssuer issuer;
  std::fill(issuer.bytes.begin(), issuer.bytes.begin() + 16, 4);
  std::fill(issuer.bytes.begin() + 16, issuer.bytes.end(), 9);
  EXPECT_EQ(id.issuer(), issuer);
  EXPECT_NE(op_of(4, 8, 1).issuer(), issuer);
}

// The issuer told its ids below `open` done: they go, and leave no span, so another issuer's id
// issued then is still taken (Mimir B).
TEST(AppliedWindow, ReleaseErasesBelowTheWatermarkAndAddsNoSpan) {
  AppliedWindow window(v3());
  for (uint64_t i = 1; i <= 5; ++i) ASSERT_EQ(window.note(op(1, i), reply("r"), 1000, 1000), Noted::noted);
  window.release(op(1, 0).issuer(), 4);
  EXPECT_EQ(window.size(), 2u);
  for (uint64_t i = 1; i <= 3; ++i) EXPECT_FALSE(window.find(op(1, i))) << i;
  EXPECT_EQ(window.find(op(1, 4)), reply("r"));
  EXPECT_EQ(window.find(op(1, 5)), reply("r"));
  EXPECT_EQ(window.note(op(2, 1), reply("r"), 1000, 1000), Noted::noted);
  // A lower watermark changes nothing.
  const auto before = window.encode();
  window.release(op(1, 0).issuer(), 2);
  EXPECT_EQ(window.encode(), before);
}

// The watermark is the lowest counter still open for this window's name: an id open below it is never
// erased by a release from its issuer that it is not below.
TEST(AppliedWindow, AReleaseBelowAStillOpenIdLeavesItHeld) {
  AppliedWindow window(v3());
  for (uint64_t i = 1; i <= 3; ++i) ASSERT_EQ(window.note(op(1, i), reply("r"), 1000, 1000), Noted::noted);
  window.release(op(1, 0).issuer(), 3);
  EXPECT_FALSE(window.find(op(1, 1)));
  EXPECT_FALSE(window.find(op(1, 2)));
  EXPECT_EQ(window.find(op(1, 3)), reply("r"));
}

// An older id of the issuer still open on another name is not this window's: it does not hold this
// window's watermark back, and this window never holds it.
TEST(AppliedWindow, ASlowOperationOnAnotherNameDoesNotHoldTheWatermarkBack) {
  AppliedWindow window(v3());
  // Counter 1 is open on another name; 2 and 3 were done here.
  ASSERT_EQ(window.note(op(1, 2), reply("r"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(1, 3), reply("r"), 1000, 1000), Noted::noted);
  window.release(op(1, 0).issuer(), 4);
  EXPECT_EQ(window.size(), 0u);
  EXPECT_EQ(window.note(op(1, 4), reply("r"), 1000, 1000), Noted::noted);
}

// A released id's retry is a caller's error; taken as new it would be applied twice. Told released,
// never too_old, however many releases and horizons later.
TEST(AppliedWindow, ANoteOfAReleasedIdIsToldReleased) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op(1, 1), reply("r"), 1000, 1000), Noted::noted);
  window.release(op(1, 0).issuer(), 2);
  EXPECT_EQ(window.note(op(1, 1), reply("again"), 1000, 1001), Noted::released);
  EXPECT_FALSE(window.find(op(1, 1)));
  uint64_t now = 1000;
  for (uint64_t i = 2; i < 50; ++i) {
    now += 200000;
    // Another issuer's ids pass the horizon and leave spans over every time the released id could claim.
    ASSERT_EQ(window.note(op(2, i), reply("r"), now, now), Noted::noted);
    window.release(op(1, 0).issuer(), i + 1);
    EXPECT_EQ(window.note(op(1, 1), reply("again"), 1000, now), Noted::released) << i;
    EXPECT_EQ(window.note(op(1, i), reply("again"), now - 300000, now), Noted::released) << i;
  }
}

// Format 2 cannot keep a watermark: a release there could not keep its promise past the next decode.
TEST(AppliedWindow, ReleaseUnderTheSecondFormatIsRefused) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(1, 1), reply("r"), 1000, 1000), Noted::noted);
  EXPECT_THROW(window.release(op(1, 0).issuer(), 2), std::logic_error);
  EXPECT_EQ(window.find(op(1, 1)), reply("r"));
}

// All or none: the third of three refused leaves the window byte for byte as it was, though the
// first would have dropped ids past the horizon.
TEST(AppliedWindow, NoteAllIsAllOrNone) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op(1, 1), reply("old"), 1000, 1000), Noted::noted);
  const auto before = window.encode();
  std::vector<AppliedWindow::Note> batch{{op(2, 1), reply("a"), 500000}, {op(2, 2), reply("b"), 500000}, {op(2, 3), reply("c"), 900000}};
  const auto refused = window.note_all(batch, 500000);
  EXPECT_EQ(refused.noted, Noted::ahead);
  EXPECT_EQ(refused.index, 2u);
  EXPECT_EQ(window.encode(), before);
  batch[2].issued_unix_ms = 500000;
  const auto all = window.note_all(batch, 500000);
  EXPECT_EQ(all.noted, Noted::noted);
  EXPECT_EQ(all.index, 3u);
  EXPECT_EQ(window.size(), 3u);
  EXPECT_FALSE(window.find(op(1, 1)));
  EXPECT_EQ(window.find(op(2, 3)), reply("c"));
  // Each is judged against the window the earlier ones left: the second is full.
  AppliedWindow small(v3(1));
  const auto full = small.note_all({{op(3, 1), reply("a"), 1000}, {op(3, 2), reply("b"), 1000}}, 1000);
  EXPECT_EQ(full.noted, Noted::full);
  EXPECT_EQ(full.index, 1u);
  EXPECT_EQ(small.size(), 0u);
}

TEST(AppliedWindow, AnIdTwiceInABatchKeepsItsFirstReply) {
  AppliedWindow window(v3());
  const auto out = window.note_all({{op(1, 1), reply("first"), 1000}, {op(1, 1), reply("second"), 1000}}, 1000);
  EXPECT_EQ(out.noted, Noted::noted);
  EXPECT_EQ(window.size(), 1u);
  EXPECT_EQ(window.find(op(1, 1)), reply("first"));
}

// Grouped by issuer: each id costs its counter, issue time and reply, and the window reads back the same.
TEST(AppliedWindow, TheThirdFormatEncodesAndDecodes) {
  AppliedWindow window(v3());
  AppliedWindow second;
  uint64_t now = 1000;
  for (uint64_t i = 1; i <= 6; ++i) {
    ASSERT_EQ(window.note(op(1 + i % 2, i), reply("r" + std::to_string(i)), now, now), Noted::noted);
    ASSERT_EQ(second.note(op(1 + i % 2, i), reply("r" + std::to_string(i)), now, now), Noted::noted);
  }
  window.release(op(1, 0).issuer(), 4);
  now += 200000;
  ASSERT_EQ(window.note(op(3, 1), reply("late"), now, now), Noted::noted);
  ASSERT_EQ(window.note(op(1, 2), reply("again"), 1000, now), Noted::released);
  const auto bytes = window.encode();
  EXPECT_EQ(bytes[0], 3);
  const auto decoded = AppliedWindow::decode(bytes, v3());
  EXPECT_EQ(decoded.encode(), bytes);
  EXPECT_EQ(decoded.size(), window.size());
  EXPECT_EQ(decoded.find(op(3, 1)), reply("late"));
  auto again = AppliedWindow::decode(bytes, v3());
  EXPECT_EQ(again.note(op(1, 2), reply("again"), 1000, now), Noted::released);
  EXPECT_EQ(again.note(op(2, 1), reply("again"), 1000, now), Noted::too_old);
  // Smaller than the second format of the same ids.
  AppliedWindow grouped(v3());
  for (uint64_t i = 1; i <= 6; ++i) ASSERT_EQ(grouped.note(op(1 + i % 2, i), reply("r" + std::to_string(i)), 1000, 1000), Noted::noted);
  EXPECT_EQ(grouped.encode().size() + 6 * 32, second.encode().size() + 2 * (32 + 8 + 4));
}

// The default is 0.15.0's format, byte for byte, ids of issuers interleaved as noted.
TEST(AppliedWindow, TheDefaultIsTheSecondFormatByteForByte) {
  AppliedWindow window;
  ASSERT_EQ(window.note(op(1, 1), reply("a"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(2, 1), reply("b"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(1, 2), reply("c"), 1001, 1001), Noted::noted);
  ASSERT_EQ(window.note(op(3, 1), reply("d"), 200000, 200000), Noted::noted);
  const auto stored = second_format({{1000, 1001}}, {{op(3, 1), 200000, "d"}});
  EXPECT_EQ(window.encode(), stored);
  const auto interleaved = second_format({}, {{op(1, 1), 1000, "a"}, {op(2, 1), 1000, "b"}, {op(1, 2), 1001, "c"}});
  EXPECT_EQ(AppliedWindow::decode(interleaved).encode(), interleaved);
  // A 0.16.0 node on the third format reads 0.15.0's window.
  const auto read = AppliedWindow::decode(interleaved, v3());
  EXPECT_EQ(read.find(op(2, 1)), reply("b"));
  EXPECT_EQ(read.encode()[0], 3);
}

// The format is the writer's: a node on the second reads a third-format window and writes the
// second, unless the window holds a watermark the second format cannot keep.
TEST(AppliedWindow, ANodeOnTheSecondFormatWritesItBack) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op(1, 1), reply("a"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op(2, 1), reply("b"), 1000, 1000), Noted::noted);
  const auto read = AppliedWindow::decode(window.encode());
  EXPECT_EQ(read.encode(), second_format({}, {{op(1, 1), 1000, "a"}, {op(2, 1), 1000, "b"}}));
  window.release(op(1, 0).issuer(), 2);
  const auto released = AppliedWindow::decode(window.encode());
  EXPECT_THROW((void)released.encode(), std::logic_error);
}

// 0.15.0 refuses every format byte but 1 and 2 ("an applied window in a format this build does not
// know"), so a third-format window is never misread there; this build names a later one.
TEST(AppliedWindow, AnOlderBuildRefusesTheThirdFormatAndThisOneALaterOne) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op(1, 1), reply("a"), 1000, 1000), Noted::noted);
  const auto bytes = window.encode();
  EXPECT_NE(bytes[0], 1);
  EXPECT_NE(bytes[0], 2);
  auto later = bytes;
  later[0] = 4;
  try {
    (void)AppliedWindow::decode(later);
    ADD_FAILURE();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("format 4"), std::string::npos) << error.what();
  }
}

// The decode ceiling is the caller's, apart from the count kept: a window written under larger bounds
// still decodes, and one past the ceiling is refused with both numbers named.
TEST(AppliedWindow, TheDecodeCeilingIsTheCallers) {
  for (const auto encoding : {WindowEncoding::v2, WindowEncoding::v3}) {
    AppliedWindow::Bounds bounds;
    bounds.encoding = encoding;
    AppliedWindow window(bounds);
    for (uint64_t i = 1; i <= 5; ++i) ASSERT_EQ(window.note(op(1, i), reply("r"), 1000, 1000), Noted::noted);
    auto small = bounds;
    small.count = 2;
    small.decode_count = 5;
    EXPECT_EQ(AppliedWindow::decode(window.encode(), small).size(), 5u);
    small.decode_count = 4;
    try {
      (void)AppliedWindow::decode(window.encode(), small);
      ADD_FAILURE();
    } catch (const std::runtime_error& error) {
      const std::string text = error.what();
      EXPECT_NE(text.find('5'), std::string::npos) << text;
      EXPECT_NE(text.find('4'), std::string::npos) << text;
    }
  }
}

// A restart leaves its old issuer behind, and only its own process could retry its ids: once the node's
// later start has a group, the old one goes when it holds no ids, and is kept while it does.
TEST(AppliedWindow, ARestartDropsTheOldEmptyGroupAndKeepsOneHoldingIds) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op_of(1, 1, 1), reply("r"), 1000, 1000), Noted::noted);
  window.release(op_of(1, 1, 0).issuer(), 2);
  EXPECT_EQ(window.issuers(), 1u);
  ASSERT_EQ(window.note(op_of(1, 2, 1), reply("r"), 1000, 1000), Noted::noted);
  EXPECT_EQ(window.issuers(), 1u);
  ASSERT_EQ(window.note(op_of(1, 2, 2), reply("r"), 1000, 1000), Noted::noted);
  // Start 2 holds an id when start 3 begins: kept until it passes the horizon, then dropped.
  ASSERT_EQ(window.note(op_of(1, 3, 1), reply("r"), 2000, 2000), Noted::noted);
  EXPECT_EQ(window.issuers(), 2u);
  ASSERT_EQ(window.note(op_of(1, 3, 2), reply("r"), 200000, 200000), Noted::noted);
  EXPECT_EQ(window.issuers(), 1u);
  EXPECT_EQ(window.note(op_of(1, 2, 1), reply("again"), 1000, 200000), Noted::too_old);
}

// A node gone for good starts nothing new: retire drops its group, its held ids into the spans, so a late
// retry is told too_old and never taken as new.
TEST(AppliedWindow, RetireDropsAGroupAndALateRetryIsTooOld) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op_of(2, 2, 1), reply("r"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op_of(3, 3, 1), reply("r"), 1000, 1000), Noted::noted);
  window.retire(op_of(2, 2, 0).issuer());
  EXPECT_EQ(window.issuers(), 1u);
  EXPECT_FALSE(window.find(op_of(2, 2, 1)));
  EXPECT_EQ(window.note(op_of(2, 2, 1), reply("again"), 1000, 1001), Noted::too_old);
  EXPECT_EQ(window.find(op_of(3, 3, 1)), reply("r"));
}

// The roster given is who remains: every group of a node not in it is retired.
TEST(AppliedWindow, RetireDepartedDropsEveryGroupOfANodeNotInTheRoster) {
  AppliedWindow window(v3());
  ASSERT_EQ(window.note(op_of(1, 1, 1), reply("r"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op_of(2, 1, 1), reply("r"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op_of(2, 2, 1), reply("r"), 1000, 1000), Noted::noted);
  ASSERT_EQ(window.note(op_of(3, 1, 1), reply("r"), 1000, 1000), Noted::noted);
  EXPECT_EQ(window.issuers(), 4u);
  const std::vector<identity::NodeId> roster{node(1), node(3)};
  window.retire_departed(roster);
  EXPECT_EQ(window.issuers(), 2u);
  EXPECT_EQ(window.note(op_of(2, 1, 1), reply("again"), 1000, 1001), Noted::too_old);
  EXPECT_EQ(window.note(op_of(2, 2, 1), reply("again"), 1000, 1001), Noted::too_old);
  EXPECT_EQ(window.find(op_of(1, 1, 1)), reply("r"));
  EXPECT_EQ(window.find(op_of(3, 1, 1)), reply("r"));
}

// The bound: at most one empty group per node, plus the groups holding ids. Many restarts do not grow it.
TEST(AppliedWindow, AWindowDoesNotGrowOverManyRestarts) {
  AppliedWindow window(v3());
  size_t first = 0;
  for (int e = 1; e <= 200; ++e) {
    const auto epoch = static_cast<uint8_t>(e);
    for (uint64_t i = 1; i <= 3; ++i) ASSERT_EQ(window.note(op_of(1, epoch, i), reply("r"), 1000, 1000), Noted::noted);
    window.release(op_of(1, epoch, 0).issuer(), 4);
    EXPECT_EQ(window.issuers(), 1u) << e;
    if (e == 1) first = window.encode().size();
    EXPECT_EQ(window.encode().size(), first) << e;
  }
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

// Adds one to a counter kept with its window, as a hosted system does; `told` is what note() said.
Change adding(OperationId id, uint64_t issued, uint64_t now, std::optional<Noted>& told) {
  return [id, issued, now, &told](std::span<const std::optional<Bytes>> current) {
    Changed out;
    const auto count = current[0] ? current[0]->front() : uint8_t{0};
    auto window = current[0] ? AppliedWindow::decode(std::span(*current[0]).subspan(1)) : AppliedWindow();
    const bool applied = window.find(id).has_value();
    told = window.note(id, reply("OK"), issued, now);
    if (applied || told != Noted::noted) {
      out.decline = true;
      return out;
    }
    Bytes value{static_cast<uint8_t>(count + 1)};
    const auto encoded = window.encode();
    value.insert(value.end(), encoded.begin(), encoded.end());
    out.values = {std::move(value)};
    return out;
  };
}

// Two nodes whose clocks stand 121 s apart add to one counter. The slow one's first answer is lost;
// the fast one's operation makes the window drop it; the retry, with its first issue time, is
// refused as too old to judge, and the counter has each operation once.
TEST(AppliedWindow, ClocksApartNeverApplyARetryTwice) {
  World world(35);
  Cluster cluster(world, 3, NetworkFaults{});
  const Name name{'c'};
  std::optional<Noted> told;
  ASSERT_TRUE(changed(world, cluster, 0, name, adding(op(1, 1), 1000, 1000, told)).committed);
  ASSERT_TRUE(changed(world, cluster, 1, name, adding(op(2, 1), 122000, 122000, told)).committed);
  const auto retried = changed(world, cluster, 0, name, adding(op(1, 1), 1000, 1500, told));
  EXPECT_TRUE(retried.declined);
  EXPECT_EQ(told, Noted::too_old);
  ASSERT_EQ(retried.values.size(), 1u);
  ASSERT_TRUE(retried.values[0]);
  EXPECT_EQ(retried.values[0]->front(), 2);
}

// One node's clock is an hour ahead: what it issued is refused by a node that is right, and what it
// proposes itself before its peers find it out does not keep the others' next writes off the value.
TEST(AppliedWindow, ANodeFarAheadDoesNotStopTheOthersWrites) {
  constexpr uint64_t hour = 3600000;
  World world(36);
  Cluster cluster(world, 3, NetworkFaults{});
  const Name name{'a'};
  std::optional<Noted> told;
  ASSERT_TRUE(changed(world, cluster, 0, name, adding(op(1, 1), 1000000, 1000000, told)).committed);
  EXPECT_TRUE(changed(world, cluster, 0, name, adding(op(3, 1), 1000000 + hour, 1000001, told)).declined);
  EXPECT_EQ(told, Noted::ahead);
  ASSERT_TRUE(changed(world, cluster, 2, name, adding(op(3, 2), 1000000 + hour, 1000000 + hour, told)).committed);
  EXPECT_TRUE(changed(world, cluster, 0, name, adding(op(1, 2), 1000002, 1000002, told)).committed);
  EXPECT_TRUE(changed(world, cluster, 1, name, adding(op(2, 1), 1000003, 1000003, told)).committed);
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

// A forget whose answers are lost was taken all the same, and the name may be written again before it is
// tried once more. It deleted what was there then; what was written since is not its to delete.
TEST(Registers, AForgetTakenBeforeANewerWriteLeavesIt) {
  World world(23);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers forgetting(cluster.agreement(0), Cluster::space, cluster.time());
  Registers writing(cluster.agreement(1), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const Name name{'k', '1'};
  const auto slot = slot_of(name, Cluster::slots);
  const auto buried = [&](size_t at) {
    const auto state = cluster.store(at).state(slot, name);
    return state && !state->has_value;
  };
  ASSERT_TRUE(ran(world, [&](auto done) { writing.change(name, write(reply("v1")), 5000ms, exec, done); }).committed);
  world.run_until([&] { return !buried(0) && cluster.store(0).state(slot, name).has_value(); }, 100'000);

  std::optional<Outcome> forgot;
  forgetting.forget(name, 20000ms, exec, [&](Outcome out) { forgot = std::move(out); });
  world.run_until([&] { return buried(0); }, 100'000);
  ASSERT_TRUE(buried(0));
  cluster.block(1, 0);
  cluster.block(2, 0);
  world.run_until([&] { return buried(1); }, 100'000);
  ASSERT_TRUE(buried(1));
  ASSERT_FALSE(forgot) << "its answers were not lost";
  const auto wrote = ran(world, [&](auto done) { writing.change(name, write(reply("v2")), 15000ms, exec, done); });
  ASSERT_TRUE(wrote.committed) << wrote.why;
  ASSERT_FALSE(forgot);

  cluster.unblock_all();
  world.run_until([&] { return forgot.has_value(); }, 4'000'000);
  ASSERT_TRUE(forgot);
  EXPECT_TRUE(forgot->committed) << forgot->why;
  EXPECT_FALSE(forgot->forgotten);
  EXPECT_NE(forgot->why.find("written again"), std::string::npos) << forgot->why;
  const auto read = ran(world, [&](auto done) { writing.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), reply("v2"));
}

// A lock's release (Ath, 0.16.0): clear the lock, then forget the name. Between the two another node takes
// the lock. A plain forget buries it, freeing the name under its new holder; the conditional forget
// declines, with the lock that stands as its evidence, and the name stays held. Each step is run to its end
// before the next, so the order is forced.
TEST(Registers, AConditionalForgetLeavesALockTakenAfterTheClear) {
  World world(29);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers releasing(cluster.agreement(0), Cluster::space, cluster.time());
  Registers taking(cluster.agreement(1), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const Name name{'l', 'o', 'c', 'k'};
  ASSERT_TRUE(ran(world, [&](auto done) { releasing.change(name, write(reply("held by 0")), 5000ms, exec, done); }).committed);
  const auto cleared = ran(world, [&](auto done) { releasing.apply(RegisterOp::clear(name), 5000ms, exec, done); });
  ASSERT_TRUE(cleared.committed) << cleared.why;
  ASSERT_TRUE(ran(world, [&](auto done) { taking.change(name, write(reply("held by 1")), 5000ms, exec, done); }).committed);

  const auto forgot = ran(world, [&](auto done) { releasing.forget_if_absent(name, 5000ms, exec, done); });
  EXPECT_FALSE(forgot.committed);
  EXPECT_TRUE(forgot.declined) << forgot.why;
  EXPECT_FALSE(forgot.forgotten);
  ASSERT_EQ(forgot.values.size(), 1u);
  EXPECT_EQ(forgot.values[0], reply("held by 1"));
  const auto read = ran(world, [&](auto done) { taking.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), reply("held by 1"));
}

// With nothing written since the clear, the conditional forget deletes the name, as forget() does; a name
// never written is deleted as well, and asked again it still commits.
TEST(Registers, AConditionalForgetDeletesANameThatHoldsNoValue) {
  World world(31);
  Cluster cluster(world, 3, NetworkFaults{});
  Registers registers(cluster.agreement(0), Cluster::space, cluster.time());
  Registers other(cluster.agreement(2), Cluster::space, cluster.time());
  const auto exec = world.io.get_executor();
  const Name name{'k', '1'};
  ASSERT_TRUE(ran(world, [&](auto done) { registers.change(name, write(reply("one")), 5000ms, exec, done); }).committed);
  ASSERT_TRUE(ran(world, [&](auto done) { registers.apply(RegisterOp::clear(name), 5000ms, exec, done); }).committed);
  const auto forgot = ran(world, [&](auto done) { registers.forget_if_absent(name, 5000ms, exec, done); });
  ASSERT_TRUE(forgot.committed) << forgot.why;
  EXPECT_FALSE(forgot.declined);
  const auto gone = ran(world, [&](auto done) { other.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(gone.committed) << gone.why;
  EXPECT_FALSE(gone.values.at(0));
  const auto again = ran(world, [&](auto done) { other.forget_if_absent(name, 5000ms, exec, done); });
  EXPECT_TRUE(again.committed) << again.why;
  const auto never = ran(world, [&](auto done) { other.forget_if_absent(Name{'n', 'e', 'w'}, 5000ms, exec, done); });
  EXPECT_TRUE(never.committed) << never.why;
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

// A member of the new set whose facade has never seen the move learns it from the refusal and
// retries within the call's deadline.
TEST(Registers, AFacadeFollowsAMoveItWasNotTold) {
  World world(24);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  Registers mover(cluster.agreement(0), Cluster::space, cluster.time());
  ASSERT_TRUE(ran(world, [&](auto done) { mover.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  Registers stale(cluster.agreement(3), Cluster::space, cluster.time());
  const Name name{'s'};
  EXPECT_EQ(stale.serving(slot_of(name, Cluster::slots)).version, 0u);
  const auto out = ran(world, [&](auto done) { stale.change(name, write(reply("v")), 5000ms, exec, done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(stale.serving(slot_of(name, Cluster::slots)).version, 1u);
}

// Names are bytes, not text: one of every first byte, and of bytes above ASCII within, is written, read,
// moved with its slot, read on the new set, and read again once that set's nodes have all restarted.
// 130 of the 258 hold a byte of 0x80 or more, the ones a signed char lost: 128 by their first byte, and the
// two longer names added after them.
TEST(Registers, NamesOfAnyBytesLastThroughAMoveAndARestart) {
  World world(39);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  std::vector<Name> names;
  for (int byte = 0; byte < 256; ++byte) names.push_back(Name{static_cast<uint8_t>(byte), 'n'});
  names.push_back(Name{'a', 0x80, 'b'});
  names.push_back(Name{0xC3, 0xA9});
  const auto value_of = [](size_t i) { return reply("value " + std::to_string(i)); };
  const auto all_read = [&](size_t at, const char* when) {
    Registers registers(cluster.agreement(at), Cluster::space, cluster.time());
    size_t lost = 0;
    for (size_t i = 0; i < names.size(); ++i) {
      const auto out = ran(world, [&](auto done) { registers.read(names[i], 5000ms, exec, done); });
      ASSERT_TRUE(out.committed) << when << ", name " << i << ": " << out.why;
      if (out.values.at(0) != value_of(i)) ++lost;
    }
    EXPECT_EQ(lost, 0u) << when;
  };
  {
    Registers registers(cluster.agreement(0), Cluster::space, cluster.time());
    for (size_t i = 0; i < names.size(); ++i)
      ASSERT_TRUE(ran(world, [&](auto done) { registers.change(names[i], write(value_of(i)), 5000ms, exec, done); }).committed) << i;
  }
  all_read(1, "before the move");
  const auto& from = cluster.genesis();
  const auto to = ReplicaSet::of(cluster.ids({2, 3, 4}), from.version + 1);
  for (Slot slot = 0; slot < Cluster::slots; ++slot) {
    const auto out =
        ran(world, [&](auto done) { cluster.agreement(2).transfer(Cluster::space, slot, from.nodes, from.version, to.nodes, to.version, 5000ms, exec, done); });
    ASSERT_TRUE(out.committed) << slot << ": " << out.why;
  }
  all_read(3, "after the move");
  for (const size_t i : {size_t{2}, size_t{3}, size_t{4}}) cluster.crash(i);
  for (const size_t i : {size_t{2}, size_t{3}, size_t{4}}) cluster.restart(i);
  all_read(4, "after the restart");
}

// A name this node wrote last goes out in one round. Where its slot has moved since, the first refusal says
// so, and the answers still to come say that nobody took the change: so it is known not to be, and followed.
struct HotName {
  World world;
  Cluster cluster{world, 5, NetworkFaults{}};
  Registers registers{cluster.agreement(0), Cluster::space, cluster.time()};
  Name name{'h'};
  Slot slot = slot_of(name, Cluster::slots);

  explicit HotName(uint64_t seed) : world(seed) { EXPECT_TRUE(append("1").committed); }
  Outcome append(std::string_view text) {
    return ran(world, [&](auto done) {
      registers.change(
          name,
          [added = reply(text)](std::optional<Bytes> current) {
            Changed out;
            auto next = current.value_or(Bytes{});
            next.insert(next.end(), added.begin(), added.end());
            out.values = {next};
            return out;
          },
          5000ms, world.io.get_executor(), done);
    });
  }
  // The slot moved onto nodes 0, 1 and 2 by node 1.
  ReplicaSet move() {
    const auto& from = cluster.genesis();
    const auto to = ReplicaSet::of(cluster.ids({0, 1, 2}), from.version + 1);
    const auto out = ran(world, [&](auto done) {
      cluster.agreement(1).transfer(Cluster::space, slot, from.nodes, from.version, to.nodes, to.version, 5000ms, world.io.get_executor(), done);
    });
    EXPECT_TRUE(out.committed) << out.why;
    return to;
  }
};

TEST(Registers, AChangeInOneRoundFollowsAMove) {
  HotName hot(28);
  const auto to = hot.move();
  const auto out = hot.append("2");
  ASSERT_TRUE(out.committed) << out.why << (out.unknown ? " (unknown)" : "");
  EXPECT_EQ(out.values.at(0), reply("12"));
  EXPECT_EQ(hot.registers.serving(hot.slot), to);
}

// A member that does not answer may have taken it, and so may one that has not heard of the move: the
// outcome is unknown, within a round and not at the deadline, and the change is not made again.
TEST(Registers, AChangeInOneRoundThatMayHaveBeenTakenIsNotMadeAgain) {
  for (const bool heard : {false, true}) {
    HotName hot(heard ? 29 : 30);
    hot.cluster.block(1, 4);
    const auto to = hot.move();
    if (!heard) hot.cluster.block(0, 4);
    const auto began = hot.world.now_ms();
    const auto out = hot.append("2");
    EXPECT_FALSE(out.committed) << heard;
    EXPECT_TRUE(out.unknown) << heard;
    EXPECT_EQ(out.serving, to) << heard;
    EXPECT_LT(hot.world.now_ms() - began, 2000u) << heard;
    // The caller decides; the facade has not learnt the set from an unknown, and finds it all the same.
    const auto next = hot.append("3");
    ASSERT_TRUE(next.committed) << next.why;
    EXPECT_EQ(next.values.at(0), reply("13")) << heard;
  }
}

// How many moves a call follows is the tuning's (0.13.0, the audit): with none, the refusal naming
// the new set is the answer, and the facade has learned the set for its next call.
TEST(Registers, AFacadeFollowsNoMoreMovesThanItsTuningSays) {
  World world(24);
  Cluster cluster(world, 5, NetworkFaults{});
  cluster.tuning_for = [](size_t) {
    Agreement::Tuning tuning;
    tuning.registers_moves = 0;
    return tuning;
  };
  cluster.crash(3);
  cluster.restart(3);
  const auto exec = world.io.get_executor();
  Registers mover(cluster.agreement(0), Cluster::space, cluster.time());
  ASSERT_TRUE(ran(world, [&](auto done) { mover.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  Registers stale(cluster.agreement(3), Cluster::space, cluster.time());
  const Name name{'s'};
  const auto out = ran(world, [&](auto done) { stale.change(name, write(reply("v")), 5000ms, exec, done); });
  EXPECT_FALSE(out.committed);
  ASSERT_TRUE(out.serving);
  EXPECT_EQ(out.serving->version, 1u);
  EXPECT_EQ(stale.serving(slot_of(name, Cluster::slots)).version, 1u);
  ASSERT_TRUE(ran(world, [&](auto done) { stale.change(name, write(reply("v")), 5000ms, exec, done); }).committed);
}

// A node outside the slot's set cannot change its names (the acceptors refuse a proposer that is
// not a member, which is what keeps a Lugh-only set Lugh's): it is told so, never left waiting.
// A closure cannot cross the wire, so change() is never forwarded; apply() is (below).
TEST(Registers, ANodeOutsideTheSetIsRefusedSayingSo) {
  World world(26);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  Registers mover(cluster.agreement(2), Cluster::space, cluster.time());
  ASSERT_TRUE(ran(world, [&](auto done) { mover.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  Registers outside(cluster.agreement(0), Cluster::space, cluster.time());
  const auto out = ran(world, [&](auto done) { outside.change(Name{'x'}, write(reply("v")), 5000ms, exec, done); });
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.declined);
  EXPECT_NE(out.why.find("not in the replica set"), std::string::npos) << out.why;
}

// A space no node serves yet (a cluster not founded: the slot's set has no member). A change that would be
// forwarded, and a page of names, are refused saying that, not as a refusal by a member that ends in nothing; and
// no node is asked.
struct Unserved {
  boost::asio::io_context io;
  test::SteppedTime time;
  size_t asked = 0;
  // A table as it is before any founding: its genesis set is empty.
  Agreement agreement{io.get_executor(),
                      node(1),
                      node(7),
                      Agreement::Table{},
                      [this](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                             sched::WorkClass, std::function<void(std::optional<net::Bytes>, std::string)>) {
                        ++asked;
                        return contract::Cancel([] {});
                      },
                      [](const identity::NodeId&, const std::string&) { return true; },
                      &time};
  Registers registers{agreement, "unfounded", &time};
};

TEST(Registers, AForwardedChangeWhereNoNodeServesTheSlotSaysSo) {
  Unserved u;
  std::optional<Outcome> out;
  u.registers.apply(RegisterOp::set(Name{'k'}, reply("v")), 5000ms, u.io.get_executor(), [&](Outcome outcome) { out = std::move(outcome); });
  u.io.poll();
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->declined);
  EXPECT_FALSE(out->unknown);
  EXPECT_EQ(u.asked, 0u);
  EXPECT_NE(out->why.find("no node serves slot"), std::string::npos) << out->why;
  EXPECT_NE(out->why.find("not yet founded"), std::string::npos) << out->why;
  EXPECT_EQ(out->why.find("no member made it"), std::string::npos) << out->why;
  ASSERT_FALSE(out->why.empty());
  EXPECT_NE(out->why.back(), ' ') << out->why;
  ASSERT_TRUE(out->serving);
  EXPECT_TRUE(out->serving->nodes.empty());
}

// Finishing a transaction met there is told so too, whatever set the caller gives for the slot it was met in: the
// record's slot, or the one met, has no member to ask, and nothing is thrown on the thread that runs the node.
TEST(Registers, FinishingATransactionWhereNoNodeServesItsRecordSaysSo) {
  Intent intent;
  intent.record_slot = 1;
  for (const auto& [which, met] :
       {std::pair{"the record's slot", TxnPart{0, {node(1)}, 0, {Name{'k'}}}}, std::pair{"the slot met", TxnPart{1, {}, 0, {Name{'k'}}}}}) {
    Unserved u;
    std::optional<std::optional<TxnState>> state;
    Outcome out;
    ASSERT_NO_THROW(u.agreement.txn_finish("unfounded", intent, met, {}, 20, 5000ms, u.io.get_executor(), [&](std::optional<TxnState> s, TxnRecord, Outcome o) {
      state = s;
      out = std::move(o);
    })) << which;
    EXPECT_FALSE(state) << which << " was told within the call";
    ASSERT_NO_THROW(u.io.poll()) << which;
    ASSERT_TRUE(state) << which;
    EXPECT_FALSE(*state) << which;
    EXPECT_FALSE(out.committed) << which;
    EXPECT_FALSE(out.unknown) << which;
    EXPECT_NE(out.why.find("not yet founded"), std::string::npos) << which << ": " << out.why;
    ASSERT_TRUE(out.serving) << which;
    EXPECT_TRUE(out.serving->nodes.empty()) << which;
    EXPECT_EQ(u.asked, 0u) << which;
  }
}

// Every other call is told the same way, on the caller's executor and never within the call: none throws at its host.
TEST(Registers, EveryCallWhereNoNodeServesTheSlotSaysSoOnTheCallersExecutor) {
  Unserved u;
  Registers clocked(u.agreement, "unfounded", &u.time, TxnClock{[] { return uint64_t{1}; }, 1000});
  const auto executor = u.io.get_executor();
  const auto set_it = [](std::optional<Bytes>) { return Changed{{reply("v")}, {}}; };
  using Done = std::function<void(Outcome)>;
  const std::vector<std::pair<std::string, std::function<void(Done)>>> calls{
      {"change", [&](Done done) { u.registers.change(Name{'k'}, set_it, 5000ms, executor, std::move(done)); }},
      {"apply", [&](Done done) { u.registers.apply(RegisterOp::set(Name{'k'}, reply("v")), 5000ms, executor, std::move(done)); }},
      {"read", [&](Done done) { u.registers.read(Name{'k'}, 5000ms, executor, std::move(done)); }},
      {"forget", [&](Done done) { u.registers.forget(Name{'k'}, 5000ms, executor, std::move(done)); }},
      {"forget_if_absent", [&](Done done) { u.registers.forget_if_absent(Name{'k'}, 5000ms, executor, std::move(done)); }},
      {"transact",
       [&](Done done) {
         clocked.transact({Name{'k'}}, [](std::span<const std::optional<Bytes>>) { return Changed{{reply("v")}, {}}; }, 5000ms, executor, std::move(done));
       }},
      {"found_on", [&](Done done) { u.registers.found_on({node(1)}, 5000ms, executor, std::move(done)); }},
  };
  for (const auto& [call, make] : calls) {
    std::optional<Outcome> out;
    ASSERT_NO_THROW(make([&](Outcome outcome) { out = std::move(outcome); })) << call;
    EXPECT_FALSE(out) << call << " was told within the call";
    u.io.restart();
    ASSERT_NO_THROW(u.io.poll()) << call;
    ASSERT_TRUE(out) << call;
    EXPECT_FALSE(out->committed) << call;
    EXPECT_FALSE(out->declined) << call;
    EXPECT_FALSE(out->unknown) << call;
    EXPECT_NE(out->why.find("not yet founded"), std::string::npos) << call << ": " << out->why;
  }
  EXPECT_EQ(u.asked, 0u);
}

TEST(Registers, APageOfNamesWhereNoNodeServesTheSlotSaysSo) {
  Unserved u;
  std::optional<NamesPage> page;
  u.registers.names(0, std::nullopt, 10, 5000ms, u.io.get_executor(), [&](NamesPage answer) { page = std::move(answer); });
  u.io.poll();
  ASSERT_TRUE(page);
  EXPECT_FALSE(page->listed);
  EXPECT_EQ(u.asked, 0u);
  EXPECT_NE(page->why.find("no node serves slot"), std::string::npos) << page->why;
  EXPECT_NE(page->why.find("not yet founded"), std::string::npos) << page->why;
  EXPECT_EQ(page->why.find("no member paged"), std::string::npos) << page->why;
  ASSERT_FALSE(page->why.empty());
  EXPECT_NE(page->why.back(), ' ') << page->why;
}

// (g5): a read's calls travel in the class its caller names, control where it names none.
TEST(Registers, AReadTravelsInTheClassItsCallerNames) {
  boost::asio::io_context io;
  test::SteppedTime time;
  std::vector<sched::WorkClass> asked;
  Agreement agreement{io.get_executor(),
                      node(1),
                      node(7),
                      Agreement::Table{1, ReplicaSet::of({node(1), node(2), node(3)}, 0)},
                      [&asked](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                               sched::WorkClass as, std::function<void(std::optional<net::Bytes>, std::string)>) {
                        asked.push_back(as);
                        return contract::Cancel([] {});
                      },
                      [](const identity::NodeId&, const std::string&) { return true; },
                      &time};
  agreement.serve("classes", "classes", std::make_shared<MemoryStore>(io.get_executor(), true));
  Registers registers{agreement, "classes", &time};
  registers.read(Name{'k'}, 5000ms, io.get_executor(), [](Outcome) {});
  io.poll();
  EXPECT_EQ(asked, std::vector<sched::WorkClass>(2, sched::WorkClass::control));
  asked.clear();
  io.restart();
  registers.read(Name{'k'}, 5000ms, io.get_executor(), [](Outcome) {}, sched::WorkClass::speculative);
  io.poll();
  EXPECT_EQ(asked, std::vector<sched::WorkClass>(2, sched::WorkClass::speculative));
}

// Register forwarding (0.16.0): a node outside the slot's set has a member make its change, carried as
// data. Five nodes, every slot founded onto 2, 3 and 4; node 0 is outside, as a node that joined after
// founding is.
struct Forwarding {
  World world{61};
  Cluster cluster{world, 5, NetworkFaults{}};
  boost::asio::any_io_executor exec = world.io.get_executor();
  Registers outside{cluster.agreement(0), Cluster::space, cluster.time()};
  Name name{'z', 'o', 'n', 'e'};

  Forwarding() {
    Registers founder(cluster.agreement(2), Cluster::space, cluster.time());
    EXPECT_TRUE(ran(world, [&](auto done) { founder.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  }
  Outcome apply(RegisterOp op) {
    return ran(world, [&](auto done) { outside.apply(std::move(op), 5000ms, exec, done); });
  }
  // What a member reads the name as.
  std::optional<Bytes> read_at(size_t member) {
    Registers at(cluster.agreement(member), Cluster::space, cluster.time());
    const auto out = ran(world, [&](auto done) { at.read(name, 5000ms, exec, done); });
    EXPECT_TRUE(out.committed) << out.why;
    return out.values.empty() ? std::nullopt : out.values[0];
  }
  // How many forwards node 0 sent each node that were answered.
  size_t forwards_answered_by(size_t member) const {
    return static_cast<size_t>(std::count_if(cluster.crossed.begin(), cluster.crossed.end(), [&](const auto& each) {
      return each.from == 0 && each.to == member && each.type == net::message::agree_forward;
    }));
  }
};

// Manannan's journal step: a compare-and-set from absent to its entry. Forwarded, it commits; tried again
// (a retry whose first answer was lost), it declines with the value that stands, which is the caller's own.
TEST(Registers, AForwardedCompareAndSetFromAbsentCommitsAndItsRetryDeclinesWithTheStandingValue) {
  Forwarding f;
  const auto first = f.apply(RegisterOp::compare_and_set(f.name, std::nullopt, reply("entry")));
  ASSERT_TRUE(first.committed) << first.why;
  EXPECT_EQ(f.read_at(3), reply("entry"));
  const auto again = f.apply(RegisterOp::compare_and_set(f.name, std::nullopt, reply("entry")));
  EXPECT_FALSE(again.committed);
  ASSERT_TRUE(again.declined) << again.why;
  ASSERT_EQ(again.values.size(), 1u);
  EXPECT_EQ(again.values[0], reply("entry"));
  // Against the value that stands, it commits.
  const auto next = f.apply(RegisterOp::compare_and_set(f.name, reply("entry"), reply("next")));
  ASSERT_TRUE(next.committed) << next.why;
  EXPECT_EQ(f.read_at(4), reply("next"));
}

// Set, clear and forget are forwarded as well.
TEST(Registers, AForwardedSetClearAndForgetEachTakeEffect) {
  Forwarding f;
  ASSERT_TRUE(f.apply(RegisterOp::set(f.name, reply("v"))).committed);
  EXPECT_EQ(f.read_at(2), reply("v"));
  const auto cleared = f.apply(RegisterOp::clear(f.name));
  ASSERT_TRUE(cleared.committed) << cleared.why;
  EXPECT_EQ(f.read_at(2), std::nullopt);
  ASSERT_TRUE(f.apply(RegisterOp::set(f.name, reply("w"))).committed);
  const auto forgotten = f.apply(RegisterOp::forget(f.name));
  ASSERT_TRUE(forgotten.committed) << forgotten.why;
  EXPECT_EQ(f.read_at(4), std::nullopt);
}

// A forwarded conditional forget over a value declines with it, and the value stays; once cleared, it
// deletes the name.
TEST(Registers, AForwardedConditionalForgetDeclinesOverAValue) {
  Forwarding f;
  ASSERT_TRUE(f.apply(RegisterOp::set(f.name, reply("v"))).committed);
  const auto out = f.apply(RegisterOp::forget_if_absent(f.name));
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.declined) << out.why;
  ASSERT_EQ(out.values.size(), 1u);
  EXPECT_EQ(out.values[0], reply("v"));
  EXPECT_EQ(f.read_at(2), reply("v"));
  ASSERT_TRUE(f.apply(RegisterOp::clear(f.name)).committed);
  const auto forgot = f.apply(RegisterOp::forget_if_absent(f.name));
  ASSERT_TRUE(forgot.committed) << forgot.why;
  EXPECT_EQ(f.read_at(3), std::nullopt);
}

// Made twice, a conditional forget still deletes no value, so a silent member is passed for the next, as
// for a compare-and-set.
TEST(Registers, AForwardedConditionalForgetMovesOnFromASilentMember) {
  Forwarding f;
  ASSERT_TRUE(f.apply(RegisterOp::set(f.name, reply("v"))).committed);
  ASSERT_TRUE(f.apply(RegisterOp::clear(f.name)).committed);
  f.cluster.block(0, 2);
  const auto out = f.apply(RegisterOp::forget_if_absent(f.name));
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(f.read_at(3), std::nullopt);
}

// Why passing a silent member is safe: member 2 makes the conditional forget and its answer is lost; the
// repeat sent to member 3 is held on the way while member 3 writes the name; released, the repeat declines
// with what was written, which stays. Node 0 waits 20 s of silence on a member, so the hold, not the
// clock, orders the steps, and each is run to its end before the next.
TEST(Registers, ARepeatedConditionalForgetDeclinesOverAValueWrittenAfterTheFirst) {
  World world{61};
  Cluster cluster{world, 5, NetworkFaults{}};
  cluster.tuning_for = [](size_t i) {
    Agreement::Tuning tuning;
    if (i == 0) tuning.first_round = 20000ms;
    return tuning;
  };
  cluster.crash(0);
  cluster.restart(0);
  const auto exec = world.io.get_executor();
  const Name name{'z', 'o', 'n', 'e'};
  const auto slot = slot_of(name, Cluster::slots);
  Registers founder(cluster.agreement(2), Cluster::space, cluster.time());
  ASSERT_TRUE(ran(world, [&](auto done) { founder.found_on(cluster.ids({2, 3, 4}), 20000ms, exec, done); }).committed);
  Registers outside(cluster.agreement(0), Cluster::space, cluster.time());
  const auto apply = [&](RegisterOp op) { return ran(world, [&](auto done) { outside.apply(std::move(op), 60000ms, exec, done); }); };
  ASSERT_TRUE(apply(RegisterOp::set(name, reply("v"))).committed);
  ASSERT_TRUE(apply(RegisterOp::clear(name)).committed);

  cluster.block(2, 0);
  bool repeated = false;
  cluster.holding = [&](size_t from, size_t to, net::MessageType type) {
    if (from != 0 || to != 3 || type != net::message::agree_forward) return false;
    repeated = true;
    return true;
  };
  std::optional<Outcome> out;
  outside.apply(RegisterOp::forget_if_absent(name), 60000ms, exec, [&](Outcome answer) { out = std::move(answer); });
  const auto forgotten = [&] { return !cluster.store(2).state(slot, name) && !cluster.store(3).state(slot, name) && !cluster.store(4).state(slot, name); };
  world.run_until([&] { return repeated && forgotten(); }, 4'000'000);
  ASSERT_TRUE(forgotten()) << "the first forget was not made";
  ASSERT_TRUE(repeated) << "the silent member was not passed";
  ASSERT_FALSE(out);

  Registers writing(cluster.agreement(3), Cluster::space, cluster.time());
  const auto wrote = ran(world, [&](auto done) { writing.change(name, write(reply("w")), 5000ms, exec, done); });
  ASSERT_TRUE(wrote.committed) << wrote.why;
  ASSERT_FALSE(out) << "the repeat did not wait for the write";

  cluster.holding = nullptr;
  cluster.release(0, 3);
  world.run_until([&] { return out.has_value(); }, 4'000'000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_FALSE(out->unknown) << out->why;
  EXPECT_TRUE(out->declined) << out->why;
  ASSERT_EQ(out->values.size(), 1u);
  EXPECT_EQ(out->values[0], reply("w"));
  cluster.unblock_all();
  const auto read = ran(world, [&](auto done) { writing.read(name, 5000ms, exec, done); });
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.values.at(0), reply("w"));
}

// A caller's slot function (Mimir's hash slots): a forwarded operation is made in the slot the sender's
// function placed the name in, though the member's own facade would place it by slot_of.
TEST(Registers, AForwardedOperationIsMadeInTheSlotTheCallersFunctionChose) {
  Forwarding f;
  const Slot chosen = (slot_of(f.name, Cluster::slots) + 1) % Cluster::slots;
  Registers outside(f.cluster.agreement(0), Cluster::space, f.cluster.time(), {}, [chosen](std::span<const uint8_t>, uint32_t) { return chosen; });
  f.cluster.recording = true;
  const auto out = ran(f.world, [&](auto done) { outside.apply(RegisterOp::set(f.name, reply("v")), 5000ms, f.exec, done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(f.forwards_answered_by(2) + f.forwards_answered_by(3) + f.forwards_answered_by(4), 1u);
  // A majority of the set holds it in the chosen slot.
  int holding = 0;
  for (const size_t member : {2, 3, 4}) {
    const auto held = f.cluster.store(member).state(chosen, f.name);
    if (held && held->value == reply("v")) ++holding;
  }
  EXPECT_GE(holding, 2);
  EXPECT_EQ(f.read_at(3), std::nullopt);  // nothing in the slot slot_of names
}

// A member that is not there is passed for the next, for a compare-and-set, which is safe to try again.
TEST(Registers, AForwardedCompareAndSetMovesOnFromASilentMember) {
  Forwarding f;
  f.cluster.block(0, 2);
  const auto out = f.apply(RegisterOp::compare_and_set(f.name, std::nullopt, reply("entry")));
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(f.read_at(3), reply("entry"));
}

// Member 2 takes a forwarded set and commits it, and its answer is lost. Another member must not be asked:
// it would apply the set again, over any write between. The caller is told unknown: it may have taken
// effect, once.
TEST(Registers, ASilentForwardedSetAnswersUnknownWithoutAskingAnother) {
  Forwarding f;
  f.cluster.block(2, 0);
  f.cluster.recording = true;
  const auto out = f.apply(RegisterOp::set(f.name, reply("v")));
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.unknown) << out.why;
  EXPECT_EQ(f.forwards_answered_by(3) + f.forwards_answered_by(4), 0u);
  f.cluster.unblock_all();
  EXPECT_EQ(f.read_at(3), reply("v"));
}

// A member that refuses (it serves no such space now) is passed for the next, whatever the operation.
TEST(Registers, AForwardedSetMovesOnFromARefusingMember) {
  Forwarding f;
  f.cluster.agreement(2).unserve(Cluster::space);
  const auto out = f.apply(RegisterOp::set(f.name, reply("v")));
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(f.read_at(3), reply("v"));
}

// Members that do not know forwarding (an old peer's 501) leave the caller told which set serves the slot,
// as before forwarding.
TEST(Registers, WithOnlyOldMembersTheCallerIsToldTheServingSet) {
  Forwarding f;
  f.cluster.refused = [](size_t, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_forward) return net::error_reply(501, "not_implemented", "no route for message type 35");
    return std::nullopt;
  };
  const auto out = f.apply(RegisterOp::set(f.name, reply("v")));
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  ASSERT_TRUE(out.serving) << out.why;
  EXPECT_EQ(out.serving->nodes, f.cluster.ids({2, 3, 4}));
  EXPECT_NE(out.why.find("not in the replica set"), std::string::npos) << out.why;
}

// A member runs apply() as its own call, never forwarding.
TEST(Registers, AMembersApplyRunsHere) {
  Forwarding f;
  f.cluster.recording = true;
  Registers member(f.cluster.agreement(3), Cluster::space, f.cluster.time());
  const auto out = ran(f.world, [&](auto done) { member.apply(RegisterOp::set(f.name, reply("v")), 5000ms, f.exec, done); });
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(std::none_of(f.cluster.crossed.begin(), f.cluster.crossed.end(), [](const auto& each) { return each.type == net::message::agree_forward; }));
}

// A transaction from outside the set is coordinated there, its function run there, and each of its steps made by a
// member. Where no member knows steps (0.15's 501), nothing is written and the caller is told the set.
TEST(Registers, ATransactionFromOutsideTheSetIsMadeByItsMembers) {
  Forwarding f;
  Registers member(f.cluster.agreement(2), Cluster::space, f.cluster.time());
  ASSERT_TRUE(ran(f.world, [&](auto done) { member.apply(RegisterOp::set(f.name, reply("before")), 5000ms, f.exec, done); }).committed);
  uint64_t stamp = 0;
  Registers clocked(f.cluster.agreement(0), Cluster::space, f.cluster.time(), TxnClock{[&stamp] { return ++stamp; }, 60'000});
  f.cluster.recording = true;
  std::optional<Bytes> found;
  const auto transact = [&](auto done) {
    clocked.transact(
        {f.name},
        [&found](std::span<const std::optional<Bytes>> current) {
          found = current[0];
          Changed changed;
          changed.values = {reply("after")};
          return changed;
        },
        5000ms, f.exec, done);
  };
  f.cluster.refused = [](size_t, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_step) return net::error_reply(501, "not_implemented", "no route for message type 36");
    return std::nullopt;
  };
  const auto old = ran(f.world, transact);
  EXPECT_FALSE(old.committed);
  EXPECT_FALSE(old.declined);
  EXPECT_FALSE(old.unknown);
  ASSERT_TRUE(old.serving) << old.why;
  EXPECT_EQ(old.serving->nodes, f.cluster.ids({2, 3, 4}));
  EXPECT_NE(old.why.find("no member of it answered"), std::string::npos) << old.why;
  EXPECT_FALSE(found);
  ASSERT_FALSE(old.forwarded.empty());
  EXPECT_FALSE(old.forwarded[0].member);
  EXPECT_EQ(old.forwarded[0].passed.size(), 3u);
  EXPECT_EQ(f.read_at(3), reply("before"));

  f.cluster.refused = {};
  const auto out = ran(f.world, transact);
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_FALSE(out.forwarded.empty());
  for (const auto& one : out.forwarded) EXPECT_TRUE(one.member);
  EXPECT_EQ(found, reply("before"));
  for (size_t member_at : {2, 3, 4}) EXPECT_EQ(f.forwards_answered_by(member_at), 0u);
  EXPECT_EQ(f.read_at(3), reply("after"));
}

// The forward and its answer on the wire: what is sent is what is read, and bytes not made by encode are
// refused.
TEST(Registers, AForwardAndItsAnswerEncodeAndDecode) {
  ForwardMessage message;
  message.space = "sim";
  message.table = 7;
  message.set = ReplicaSet::of({node(2), node(3)}, 4);
  message.slot = 3;
  message.op = RegisterOp::compare_and_set(Name{'a'}, std::nullopt, reply("x"));
  message.deadline = 1234ms;
  const auto read = decode_forward(encode(message));
  EXPECT_EQ(read.space, "sim");
  EXPECT_EQ(read.table, 7u);
  EXPECT_EQ(read.set, message.set);
  EXPECT_EQ(read.slot, 3u);
  EXPECT_EQ(read.op.kind, RegisterOp::Kind::compare_and_set);
  EXPECT_EQ(read.op.name, Name{'a'});
  EXPECT_EQ(read.op.expected, std::nullopt);
  EXPECT_EQ(read.op.value, reply("x"));
  EXPECT_EQ(read.deadline, 1234ms);

  Outcome outcome;
  outcome.committed = true;
  outcome.values = {reply("x"), std::nullopt};
  outcome.changed_at = {ballot(3, 2, 9)};
  outcome.result = reply("r");
  outcome.ballot = ballot(3, 2, 9);
  outcome.accepted = {node(2), node(3)};
  outcome.refused = {node(4)};
  outcome.silent = {node(5)};
  outcome.why = "because";
  outcome.serving = ReplicaSet::of({node(2)}, 1);
  outcome.names = {Name{'n'}};
  outcome.finished = 2;
  outcome.attempts = 3;
  outcome.fast = true;
  outcome.forgotten = true;
  outcome.declined = true;
  outcome.unknown = true;
  outcome.need_whole = {node(6)};
  outcome.guard_failed = true;
  outcome.guard_held = true;
  outcome.guard_values = {std::nullopt, reply("g")};
  outcome.guard_changed_at = {ballot(4, 2, 9), ballot(5, 2, 9)};
  outcome.stamp_floor = 70;
  outcome.forget_floor = ballot(2, 3, 9);
  const auto back = decode_forward_answer(encode_forward_answer(outcome));
  EXPECT_EQ(back.committed, outcome.committed);
  EXPECT_EQ(back.values, outcome.values);
  EXPECT_EQ(back.changed_at, outcome.changed_at);
  EXPECT_EQ(back.result, outcome.result);
  EXPECT_EQ(back.ballot, outcome.ballot);
  EXPECT_EQ(back.accepted, outcome.accepted);
  EXPECT_EQ(back.refused, outcome.refused);
  EXPECT_EQ(back.silent, outcome.silent);
  EXPECT_EQ(back.why, outcome.why);
  EXPECT_EQ(back.serving, outcome.serving);
  EXPECT_EQ(back.names, outcome.names);
  EXPECT_EQ(back.finished, 2u);
  EXPECT_EQ(back.attempts, 3u);
  EXPECT_TRUE(back.fast);
  EXPECT_TRUE(back.forgotten);
  EXPECT_TRUE(back.declined);
  EXPECT_TRUE(back.unknown);
  EXPECT_EQ(back.need_whole, outcome.need_whole);
  EXPECT_TRUE(back.guard_failed);
  EXPECT_TRUE(back.guard_held);
  EXPECT_EQ(back.guard_values, outcome.guard_values);
  EXPECT_EQ(back.guard_changed_at, outcome.guard_changed_at);
  EXPECT_EQ(back.stamp_floor, 70u);
  EXPECT_EQ(back.forget_floor, outcome.forget_floor);

  auto bytes = encode(message);
  bytes[0] = 9;
  EXPECT_THROW(decode_forward(bytes), net::DecodeError);
  auto kind = encode(message);
  EXPECT_THROW(decode_forward(std::span(kind).first(kind.size() - 1)), net::DecodeError);
  EXPECT_THROW(decode_forward_answer(std::vector<uint8_t>{1, 2}), net::DecodeError);
}

// The conditional forget on the wire (0.16.0): kind 5, carrying no value and no expected one; a kind past
// it is refused.
TEST(Registers, AForwardedConditionalForgetEncodesAndDecodes) {
  ForwardMessage message;
  message.space = "sim";
  message.table = 7;
  message.set = ReplicaSet::of({node(2)}, 4);
  message.slot = 3;
  message.op = RegisterOp::forget_if_absent(Name{'a'});
  message.deadline = 10ms;
  const auto read = decode_forward(encode(message));
  EXPECT_EQ(read.op.kind, RegisterOp::Kind::forget_if_absent);
  EXPECT_EQ(read.op.name, Name{'a'});
  EXPECT_FALSE(read.op.value);
  EXPECT_FALSE(read.op.expected);
  auto valued = message;
  valued.op.value = reply("x");
  EXPECT_THROW(decode_forward(encode(valued)), net::DecodeError);
  auto expecting = message;
  expecting.op.expected = reply("x");
  EXPECT_THROW(decode_forward(encode(expecting)), net::DecodeError);
  auto beyond = message;
  beyond.op.kind = static_cast<RegisterOp::Kind>(6);
  EXPECT_THROW(decode_forward(encode(beyond)), net::DecodeError);
}

// 0.16.0 freezes the forward's wire, so a field a later version appends (an operation id, say) is passed
// over by a 0.16 peer rather than refused: it reads what it knows, on either side.
TEST(Registers, AForwardAndItsAnswerReadPastAFieldAddedLater) {
  ForwardMessage message;
  message.space = "sim";
  message.table = 7;
  message.set = ReplicaSet::of({node(2), node(3)}, 4);
  message.op = RegisterOp::set(Name{'a'}, reply("x"));
  message.deadline = 1234ms;
  auto bytes = encode(message);
  bytes.insert(bytes.end(), {0xab, 0xcd, 0xef});
  const auto read = decode_forward(bytes);
  EXPECT_EQ(read.space, "sim");
  EXPECT_EQ(read.set, message.set);
  EXPECT_EQ(read.op.kind, RegisterOp::Kind::set);
  EXPECT_EQ(read.op.value, reply("x"));
  EXPECT_EQ(read.deadline, 1234ms);

  Outcome outcome;
  outcome.declined = true;
  outcome.values = {reply("standing")};
  outcome.need_whole = {node(6)};
  auto answer = encode_forward_answer(outcome);
  answer.insert(answer.end(), {0x01, 0x02});
  const auto back = decode_forward_answer(answer);
  EXPECT_TRUE(back.declined);
  EXPECT_EQ(back.values, outcome.values);
  EXPECT_EQ(back.need_whole, outcome.need_whole);
}

// It learnt a set without its node, and the slot has come back since: the next call hears so, and is not
// left asking a set that no longer serves the slot until its deadline.
TEST(Registers, AFacadeHearsThatItsSlotCameBack) {
  World world(27);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  const Name name{'x'};
  const auto slot = slot_of(name, Cluster::slots);
  const auto move = [&](const ReplicaSet& from, std::vector<identity::NodeId> nodes) {
    const auto to = ReplicaSet::of(std::move(nodes), from.version + 1);
    const auto out =
        ran(world, [&](auto done) { cluster.agreement(2).transfer(Cluster::space, slot, from.nodes, from.version, to.nodes, to.version, 5000ms, exec, done); });
    EXPECT_TRUE(out.committed) << out.why;
    return to;
  };
  Registers outside(cluster.agreement(0), Cluster::space, cluster.time());
  const auto away = move(cluster.genesis(), cluster.ids({2, 3, 4}));
  for (int i = 0; i < 2; ++i) {
    const auto began = world.now_ms();
    const auto out = ran(world, [&](auto done) { outside.change(name, write(reply("v")), 5000ms, exec, done); });
    EXPECT_FALSE(out.committed);
    EXPECT_EQ(out.serving, away) << i;
    EXPECT_NE(out.why.find("not in the replica set"), std::string::npos) << out.why;
    EXPECT_LT(world.now_ms() - began, 2000u) << "waited for a deadline";
  }
  const auto back = move(away, cluster.ids({0, 2, 3}));
  const auto out = ran(world, [&](auto done) { outside.change(name, write(reply("v")), 5000ms, exec, done); });
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(outside.serving(slot), back);
}

// Commit notices: every node in `asking` serves with a handler recording what it is told.
struct Told {
  std::vector<std::vector<Notice>> by_node;
};
std::shared_ptr<Told> asking(World& world, Cluster& cluster, std::vector<size_t> nodes) {
  auto told = std::make_shared<Told>();
  told->by_node.resize(cluster.size());
  cluster.options_for = [told, nodes, &world](size_t i) {
    ServeOptions options;
    if (std::find(nodes.begin(), nodes.end(), i) != nodes.end()) {
      options.on_committed = [told, i](Notice notice) { told->by_node[i].push_back(std::move(notice)); };
      options.executor = world.io.get_executor();
    }
    return options;
  };
  for (size_t i = 0; i < cluster.size(); ++i) {
    cluster.crash(i);
    cluster.restart(i);
  }
  return told;
}

// Every notice in flight delivered: the world run on past the change's own end.
void settle(World& world) {
  const auto until = world.now_ms() + 5000;
  world.run_until([&] { return world.now_ms() >= until; }, 2'000'000);
}

TEST(Notices, ACommitIsToldToEveryReplicaThatAsks) {
  World world(31);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {0, 1, 2});
  const Name name{'n'};
  const auto out = changed(world, cluster, 0, name, set_to(reply("v1")));
  ASSERT_TRUE(out.committed);
  settle(world);
  for (size_t i = 0; i < 3; ++i) {
    ASSERT_EQ(told->by_node[i].size(), 1u) << i;
    const auto& notice = told->by_node[i][0];
    EXPECT_EQ(notice.space, Cluster::space);
    EXPECT_EQ(notice.slot, 0u);
    EXPECT_EQ(notice.name, name);
    EXPECT_EQ(notice.version, version_of(out.changed_at[0]));
    EXPECT_TRUE(notice.previous.empty()) << "a new name replaced nothing";
    EXPECT_EQ(notice.value, reply("v1"));
    EXPECT_FALSE(notice.deleted);
    EXPECT_FALSE(notice.repair);
  }
}

// Each notice names the version it replaced, so a receiver that missed one sees the gap.
TEST(Notices, EachIsChainedToTheVersionItReplaced) {
  World world(32);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {1});
  const Name name{'c'};
  const auto first = changed(world, cluster, 0, name, set_to(reply("a")));
  const auto second = changed(world, cluster, 2, name, set_to(reply("b")));
  ASSERT_TRUE(first.committed && second.committed);
  settle(world);
  ASSERT_EQ(told->by_node[1].size(), 2u);
  // Delivered in any order; chained all the same.
  const auto& by_version = told->by_node[1][0].version == version_of(second.changed_at[0]) ? told->by_node[1][0] : told->by_node[1][1];
  EXPECT_EQ(by_version.version, version_of(second.changed_at[0]));
  EXPECT_EQ(by_version.previous, version_of(first.changed_at[0]));
}

TEST(Notices, OnlyReplicasThatAskAreTold) {
  World world(33);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {0, 2});
  ASSERT_TRUE(changed(world, cluster, 1, Name{'o'}, set_to(reply("v"))).committed);
  settle(world);
  EXPECT_EQ(told->by_node[0].size(), 1u);
  EXPECT_TRUE(told->by_node[1].empty());
  EXPECT_EQ(told->by_node[2].size(), 1u);
}

// What alters nothing tells nothing: a read, a decline, a change that writes the same value.
TEST(Notices, ReadsDeclinesAndUnchangedValuesTellNothing) {
  World world(34);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {0, 1, 2});
  const Name name{'r'};
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("same"))).committed);
  settle(world);
  for (size_t i = 0; i < 3; ++i) told->by_node[i].clear();
  std::optional<Outcome> read;
  cluster.agreement(1).read(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                            [&](Outcome outcome) { read = std::move(outcome); });
  world.run_until([&] { return read.has_value(); }, 2'000'000);
  ASSERT_TRUE(read && read->committed);
  EXPECT_TRUE(changed(world, cluster, 2, name, declining()).declined);
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("same"))).committed);
  settle(world);
  for (size_t i = 0; i < 3; ++i) EXPECT_TRUE(told->by_node[i].empty()) << i;
}

// A value past the inline bound goes as its version only, for the receiver to read.
TEST(Notices, AValuePastTheInlineBoundGoesAsItsVersionOnly) {
  World world(35);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {1});
  cluster.agreement(0).set_notice_inline(4);
  ASSERT_TRUE(changed(world, cluster, 0, Name{'b'}, set_to(reply("12345"))).committed);
  ASSERT_TRUE(changed(world, cluster, 0, Name{'s'}, set_to(reply("1234"))).committed);
  settle(world);
  ASSERT_EQ(told->by_node[1].size(), 2u);
  for (const auto& notice : told->by_node[1]) {
    if (notice.name == Name{'b'}) {
      EXPECT_FALSE(notice.value);
    }
    if (notice.name == Name{'s'}) {
      EXPECT_EQ(notice.value, reply("1234"));
    }
    EXPECT_FALSE(notice.deleted);
  }
  EXPECT_THROW(cluster.agreement(0).set_notice_inline(max_notice_inline + 1), std::invalid_argument);
  EXPECT_NO_THROW(cluster.agreement(0).set_notice_inline(max_notice_inline));
}

// The ceiling is the node's to set, and both ends read it (0.13.0, the audit): raised on a sender
// and a receiver, a long value travels inline; a receiver at the default refuses it.
TEST(Notices, TheCeilingIsTheNodesToSetAndBothEndsReadIt) {
  World world(135);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {1, 2});
  for (size_t i : {0, 1}) cluster.agreement(i).set_notice_ceiling(64 * 1024);
  cluster.agreement(0).set_notice_inline(64 * 1024);
  const std::string big(20000, 'x');
  ASSERT_TRUE(changed(world, cluster, 0, Name{'c'}, set_to(reply(big))).committed);
  settle(world);
  ASSERT_EQ(told->by_node[1].size(), 1u);
  EXPECT_EQ(told->by_node[1][0].value, reply(big));
  EXPECT_TRUE(told->by_node[2].empty());
  // A lowered ceiling lowers the bound with it, and holds a later one under it.
  cluster.agreement(0).set_notice_ceiling(8);
  EXPECT_THROW(cluster.agreement(0).set_notice_inline(9), std::invalid_argument);
  EXPECT_NO_THROW(cluster.agreement(0).set_notice_inline(8));
}

TEST(Notices, AForgetIsToldAsDeleted) {
  World world(36);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = asking(world, cluster, {2});
  const Name name{'d'};
  const auto written = changed(world, cluster, 0, name, set_to(reply("v")));
  ASSERT_TRUE(written.committed);
  std::optional<Outcome> forgot;
  cluster.agreement(1).forget(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, 5000ms, world.io.get_executor(),
                              [&](Outcome outcome) { forgot = std::move(outcome); });
  world.run_until([&] { return forgot.has_value(); }, 2'000'000);
  ASSERT_TRUE(forgot && forgot->committed) << (forgot ? forgot->why : "");
  settle(world);
  ASSERT_EQ(told->by_node[2].size(), 2u);
  const auto& last = told->by_node[2][0].deleted ? told->by_node[2][0] : told->by_node[2][1];
  EXPECT_TRUE(last.deleted);
  EXPECT_FALSE(last.value);
  EXPECT_EQ(last.previous, version_of(written.changed_at[0]));
}

// Anti-entropy: what chaining cannot see, a lost notice on a name never changed again, is
// repaired; a cluster that lost nothing is left alone.
std::shared_ptr<Told> repairing(World& world, Cluster& cluster, std::chrono::milliseconds interval) {
  auto told = std::make_shared<Told>();
  told->by_node.resize(cluster.size());
  cluster.options_for = [told, interval, &world](size_t i) {
    ServeOptions options;
    options.on_committed = [told, i](Notice notice) { told->by_node[i].push_back(std::move(notice)); };
    options.executor = world.io.get_executor();
    options.anti_entropy = interval;
    return options;
  };
  for (size_t i = 0; i < cluster.size(); ++i) {
    cluster.crash(i);
    cluster.restart(i);
  }
  return told;
}

// To that time and no further: an event of its own ends it, as the world's next may be booked far past it.
void run_for(World& world, uint64_t ms) {
  const auto over = std::make_shared<bool>(false);
  world.after(ms, [over] { *over = true; });
  world.run_until([&] { return *over; }, 20'000'000);
}

TEST(AntiEntropy, ALostNoticeOnANameNeverChangedAgainIsRepaired) {
  World world(51);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = repairing(world, cluster, 1000ms);
  const Name name{'q'};
  ASSERT_TRUE(changed(world, cluster, 0, name, set_to(reply("first"))).committed);
  // Every slot known everywhere: the start's repairs done.
  run_for(world, 3000);
  for (auto& notices : told->by_node) notices.clear();
  const auto repairs_before = cluster.agreement(2).anti_entropy(Cluster::space)->repairs;
  // Node 2 cut off while the name changes for the last time: its notice is lost.
  for (size_t j = 0; j < 2; ++j) {
    cluster.block(j, 2);
    cluster.block(2, j);
  }
  const auto last = changed(world, cluster, 0, name, set_to(reply("last")));
  ASSERT_TRUE(last.committed);
  run_for(world, 200);
  EXPECT_TRUE(told->by_node[2].empty());
  cluster.unblock_all();
  // Within a few intervals, node 2 is told by repair.
  run_for(world, 5000);
  const auto repaired = std::find_if(told->by_node[2].begin(), told->by_node[2].end(), [&](const Notice& notice) { return notice.name == name; });
  ASSERT_NE(repaired, told->by_node[2].end());
  EXPECT_TRUE(repaired->repair);
  EXPECT_TRUE(repaired->previous.empty());
  EXPECT_EQ(repaired->version, version_of(last.changed_at[0]));
  EXPECT_EQ(repaired->value, reply("last"));
  EXPECT_GT(cluster.agreement(2).anti_entropy(Cluster::space)->repairs, repairs_before);
}

TEST(AntiEntropy, ACalmClusterIsComparedAndLeftAlone) {
  World world(52);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto told = repairing(world, cluster, 1000ms);
  for (size_t i = 0; i < 10; ++i) ASSERT_TRUE(changed(world, cluster, i % 3, numbered(i), set_to(reply("v"))).committed);
  run_for(world, 3000);
  const auto before = *cluster.agreement(1).anti_entropy(Cluster::space);
  for (size_t i = 10; i < 20; ++i) ASSERT_TRUE(changed(world, cluster, i % 3, numbered(i), set_to(reply("v"))).committed);
  run_for(world, 5000);
  const auto after = *cluster.agreement(1).anti_entropy(Cluster::space);
  EXPECT_GT(after.rounds, before.rounds);
  EXPECT_EQ(after.repairs, before.repairs);
}

TEST(AntiEntropy, ItNeedsNoticesAndIsOffByDefault) {
  World world(53);
  Cluster cluster(world, 1, NetworkFaults{});
  EXPECT_FALSE(cluster.agreement(0).anti_entropy(Cluster::space));
  ServeOptions without;
  without.anti_entropy = 1000ms;
  EXPECT_THROW(cluster.agreement(0).serve("other", "other", std::make_shared<MemoryStore>(world.io.get_executor(), true), without), std::invalid_argument);
}

// Recovery (Mimir 2a): a node that lost its state learns its slots, pages their names, catches
// them up, hands each register over, and only then may vote.
// Ordered by slot, then name byte by byte (name_before): GCC 14's arm64 release build misreads
// vector's own operator< as reading past an object.
struct ByKey {
  bool operator()(const std::pair<Slot, Name>& a, const std::pair<Slot, Name>& b) const noexcept {
    return a.first != b.first ? a.first < b.first : name_before(a.second, b.second);
  }
};
struct Recovered {
  std::map<std::pair<Slot, Name>, std::pair<std::optional<Bytes>, Bytes>, ByKey> registers;
};

Outcome recovered(World& world, Cluster& cluster, size_t at, Recovered& into, std::chrono::milliseconds deadline = 60000ms, RecoverOptions options = {}) {
  std::optional<Outcome> out;
  cluster.agreement(at).recover(
      Cluster::space, deadline, world.io.get_executor(),
      [&](Slot slot, const Name& name, const std::optional<Bytes>& value, const Bytes& version) { into.registers[{slot, name}] = {value, version}; },
      [&](Outcome outcome) { out = std::move(outcome); }, options);
  world.run_until([&] { return out.has_value(); }, 20'000'000);
  EXPECT_TRUE(out);
  return out ? *out : Outcome{};
}

// How long each of these changes has.
constexpr auto change_deadline = 5000ms;
Outcome changed_in(World& world, Cluster& cluster, size_t at, Slot slot, const Name& name, Bytes value) {
  std::optional<Outcome> out;
  cluster.agreement(at).change(Cluster::space, slot, {name}, cluster.genesis().nodes, Cluster::genesis_version, set_to(std::move(value)), {}, change_deadline,
                               world.io.get_executor(), [&](Outcome outcome) { out = std::move(outcome); });
  world.run_until([&] { return out.has_value(); }, 2'000'000);
  return out ? *out : Outcome{};
}

TEST(Recovery, AWipedNodeRecoversEveryRegisterBeforeItVotes) {
  World world(41);
  Cluster cluster(world, 3, NetworkFaults{});
  // More than one page in slot 0, and some in every other slot.
  std::map<std::pair<Slot, Name>, Bytes, ByKey> written;
  for (size_t i = 0; i < 1100; ++i) {
    const auto name = numbered(i);
    const Slot slot = i < 1050 ? 0 : static_cast<Slot>(1 + i % 3);
    const auto out = changed_in(world, cluster, i % 3, slot, name, reply("v" + std::to_string(i)));
    ASSERT_TRUE(out.committed) << i << " " << out.why;
    written[{slot, name}] = reply("v" + std::to_string(i));
  }
  cluster.crash(2);
  cluster.restart(2, true, false);
  ASSERT_FALSE(cluster.store(2).ready());
  Recovered into;
  const auto out = recovered(world, cluster, 2, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(2).ready());
  ASSERT_EQ(into.registers.size(), written.size());
  for (const auto& [key, value] : written) {
    const auto found = into.registers.find(key);
    ASSERT_NE(found, into.registers.end());
    EXPECT_EQ(found->second.first, value);
    EXPECT_TRUE(ballot_of(found->second.second));
  }
  // It votes again: with another node silent, a change commits on it.
  for (size_t j = 0; j < 3; ++j) {
    cluster.block(0, j);
    cluster.block(j, 0);
  }
  EXPECT_TRUE(changed_in(world, cluster, 1, 0, numbered(0), reply("after")).committed);
}

void cut_off(Cluster& cluster, size_t at) {
  for (size_t j = 0; j < cluster.size(); ++j) {
    cluster.block(at, j);
    cluster.block(j, at);
  }
}

// What one acceptor holds for `name`, whatever its value.
AcceptorState held_by(World& world, Cluster& cluster, size_t at, Slot slot, const Name& name) {
  std::optional<Held> held;
  cluster.store(at).load(slot, std::vector<Name>{name}, false, true, [&](Held found) { held = std::move(found); });
  world.run_until([&] { return held.has_value(); }, 100'000);
  EXPECT_TRUE(held && held->states.size() == 1);
  return held && held->states.size() == 1 ? held->states[0] : AcceptorState{};
}

// A register committed on the lost node and one other is known to that other alone: whichever
// replica is asked for the names first, the one it never saw is recovered too. Without it the node
// votes, with the replica that never saw it, that the register was never written.
TEST(Recovery, ARegisterOnlyOneSurvivorHoldsIsRecovered) {
  World world(46);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("everywhere")).committed);
  cut_off(cluster, 0);
  ASSERT_TRUE(changed_in(world, cluster, 1, 0, numbered(1), reply("not at 0")).committed);
  cluster.unblock_all();
  cut_off(cluster, 1);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(2), reply("not at 1")).committed);
  cluster.unblock_all();
  cluster.crash(2);
  cluster.restart(2, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, 2, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, numbered(0)}].first), reply("everywhere"));
  EXPECT_EQ((into.registers[{0, numbered(1)}].first), reply("not at 0"));
  EXPECT_EQ((into.registers[{0, numbered(2)}].first), reply("not at 1"));
  // And it says so when it votes: each is read with the one other node that never saw it.
  for (const size_t survivor : {0u, 1u}) {
    cluster.unblock_all();
    cut_off(cluster, 1 - survivor);
    const auto name = numbered(survivor + 1);
    const auto read = changed(world, cluster, survivor, name, declining());
    ASSERT_EQ(read.values.size(), 1u) << read.why;
    EXPECT_EQ(read.values[0], into.registers[std::make_pair(Slot{0}, name)].first);
  }
}

// The deciding half in the engine (the cluster design, 4.2): cut off from the other, a pair's first member still
// changes a register, and its second does not.
TEST(DecidingHalf, APairCutInTwoChangesOnItsFirstMemberAlone) {
  World world(71);
  Cluster cluster(world, 2, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 1, 0, numbered(0), reply("both")).committed);
  cut_off(cluster, 1);
  const auto first = changed_in(world, cluster, 0, 0, numbered(0), reply("first alone"));
  EXPECT_TRUE(first.committed) << first.why;
  EXPECT_FALSE(changed_in(world, cluster, 1, 0, numbered(0), reply("second alone")).committed);
  cluster.unblock_all();
  const auto read = changed(world, cluster, 1, numbered(0), declining());
  ASSERT_EQ(read.values.size(), 1u) << read.why;
  EXPECT_EQ(read.values[0], reply("first alone"));
}

// What a pair's first member decided is on one disk until its second has it, so the second is sent it until it has:
// an accept it missed is not left for whoever next writes the register. Each way of missing one, with nothing written after.
TEST(DecidingHalf, TheSecondOfTwoIsSentAgainAnAcceptItRefusedForNow) {
  World world(76);
  Cluster cluster(world, 2, NetworkFaults{});
  size_t refusals = 0;
  cluster.refused = [&](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (to != 1 || type != net::message::agree_accept || refusals == 2) return std::nullopt;
    ++refusals;
    return net::error_reply(503, "try_later", "its queue is full");
  };
  const auto written = changed_in(world, cluster, 0, 0, numbered(0), reply("both"));
  ASSERT_TRUE(written.committed) << written.why;
  run_for(world, 5000);
  EXPECT_EQ(refusals, 2u);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("both"));
}

TEST(DecidingHalf, TheSecondOfTwoIsSentAgainAnAcceptThatWasLost) {
  World world(77);
  Cluster cluster(world, 2, NetworkFaults{});
  // Lost on the way to the second with no word of it: for all its sender knows, it may still arrive until its change's
  // deadline. The time this test looks at moved to after that deadline with the rule that an accept lives to it (0.16.0);
  // before, an accept was given up at its round. The link is whole again long before.
  const auto deadline = world.now_ms() + static_cast<uint64_t>(change_deadline.count());
  cluster.block(0, 1);
  const auto written = changed_in(world, cluster, 0, 0, numbered(0), reply("both"));
  ASSERT_TRUE(written.committed) << written.why;
  EXPECT_FALSE(held_by(world, cluster, 1, 0, numbered(0)).value);
  cluster.unblock_all();
  run_for(world, deadline - 100 - world.now_ms());
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 1u);
  // One pass at once, and one more should a page be lost to its own wait.
  const Agreement::Tuning tuning;
  run_for(world, deadline + static_cast<uint64_t>((2 * tuning.page_wait).count()) - world.now_ms());
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("both"));
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// A session that breaks ends its calls at once: the accept is known not to be on its way, and the debt waits for no deadline.
TEST(DecidingHalf, TheSecondOfTwoIsSentAgainAtOnceAnAcceptItsBrokenSessionEnded) {
  World world(80);
  Cluster cluster(world, 2, NetworkFaults{});
  // Past the look every member takes at its start, so that it is not what brings the value.
  run_for(world, 5000);
  ASSERT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
  ASSERT_EQ(cluster.agreement(1).owed_slots(Cluster::space), 0u);
  const auto deadline = world.now_ms() + static_cast<uint64_t>(change_deadline.count());
  cluster.blocked_ends_calls = true;
  cluster.block(0, 1);
  const auto written = changed_in(world, cluster, 0, 0, numbered(0), reply("both"));
  ASSERT_TRUE(written.committed) << written.why;
  run_for(world, 50);
  EXPECT_FALSE(held_by(world, cluster, 1, 0, numbered(0)).value);
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 1u);
  cluster.unblock_all();
  const Agreement::Tuning tuning;
  run_for(world, static_cast<uint64_t>((2 * tuning.page_wait).count()));
  ASSERT_LT(world.now_ms(), deadline);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("both"));
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// Behind by a whole write, it refuses the next one's fast accept: that write is sent it whole, not left for a third.
TEST(DecidingHalf, TheSecondOfTwoBehindAWriteIsSentTheNextOneWhole) {
  World world(78);
  Cluster cluster(world, 2, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("both")).committed);
  cut_off(cluster, 1);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("first alone")).committed);
  run_for(world, 6000);
  cluster.unblock_all();
  const auto next = changed_in(world, cluster, 0, 0, numbered(0), reply("both again"));
  ASSERT_TRUE(next.committed) << next.why;
  run_for(world, 5000);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("both again"));
}

// Away for far longer than the write's deadline, the second is brought every name it missed once it answers again, a
// removal among them; until then the slot is counted as owed. Settled, it costs nothing more.
TEST(DecidingHalf, TheSecondOfTwoLongAwayIsBroughtAllItMissed) {
  World world(79);
  Cluster cluster(world, 2, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("both")).committed);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(1), reply("both, then removed")).committed);
  run_for(world, 5000);
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
  cut_off(cluster, 1);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("first alone")).committed);
  ASSERT_TRUE(changed(world, cluster, 0, numbered(1), [](std::span<const std::optional<Bytes>>) {
                Changed out;
                out.values = {std::nullopt};
                return out;
              }).committed);
  ASSERT_TRUE(changed_in(world, cluster, 0, 2, numbered(2), reply("another slot")).committed);
  run_for(world, 120'000);
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 2u);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("both"));
  cluster.unblock_all();
  // The longest wait between two tries is 32 s.
  run_for(world, 80'000);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("first alone"));
  EXPECT_FALSE(held_by(world, cluster, 1, 0, numbered(1)).has_value);
  EXPECT_EQ(held_by(world, cluster, 1, 2, numbered(2)).value, reply("another slot"));
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
  cluster.recording = true;
  run_for(world, 120'000);
  EXPECT_TRUE(cluster.crossed.empty()) << cluster.crossed.size() << " answers crossed with nothing owed";
}

// An accept lives to its change's own deadline: a round only decides when others are tried. Each test keeps the accept
// from its acceptor for several rounds, still at its sender (dialling, or queued) or in the acceptor's slow store.
Change appending(std::string_view text);
// A value large enough to tell an accept that carries it from one that carries the ballot alone.
Bytes large_value() { return Bytes(4096, uint8_t{'v'}); }
bool carries_large(net::MessageType type, const net::Bytes& payload) { return type == net::message::agree_accept && payload.size() >= large_value().size(); }
struct AcceptsWait {
  World world;
  Cluster cluster;
  bool waiting = true;
  // The accepts, and the pages of names, that have arrived at each node.
  std::map<size_t, size_t> accepts;
  std::map<size_t, size_t> pages;
  // The accepts that carried a large value there.
  std::map<size_t, size_t> values;
  AcceptsWait(uint64_t seed, size_t nodes, std::set<size_t> late) : world(seed), cluster(world, nodes, NetworkFaults{}) {
    cluster.unsent = [this, late = std::move(late)](size_t from, size_t to, net::MessageType type) {
      return waiting && from == 0 && type == net::message::agree_accept && late.contains(to);
    };
    cluster.arriving = [this](size_t, size_t to, net::MessageType type, const net::Bytes& payload) {
      if (type == net::message::agree_accept) ++accepts[to];
      if (carries_large(type, payload)) ++values[to];
      if (type == net::message::agree_names) ++pages[to];
    };
    // Each member of an even set looks its slots through once at its start: done before anything here is counted.
    run_for(world, 5000);
    for (size_t i = 0; i < nodes; ++i) EXPECT_EQ(cluster.agreement(i).owed_slots(Cluster::space), 0u) << i;
    accepts.clear();
    pages.clear();
  }
  void let_go(size_t to) {
    waiting = false;
    cluster.sent_on(0, to);
  }
  // Another name of slot 0, held by all: a start looks through the slots its store holds, and no others.
  void slot_held() {
    waiting = false;
    ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(1), reply("before")).committed);
    run_for(world, 5000);
    ASSERT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
    waiting = true;
    accepts.clear();
    pages.clear();
  }
};

// Nothing is owed to an odd set, so nothing else would bring it.
TEST(AcceptLives, OneStillAtItsSenderAfterItsRoundReachesTheThirdMember) {
  AcceptsWait w(301, 3, {2});
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("v")).committed);
  run_for(w.world, 2000);
  w.let_go(2);
  run_for(w.world, 200);
  EXPECT_EQ(held_by(w.world, w.cluster, 2, 0, numbered(0)).value, reply("v"));
  EXPECT_EQ(w.accepts[2], 1u);
}

TEST(AcceptLives, OneStillAtItsSenderAfterItsRoundReachesTheSecondOfTwoAndSettlesWhatWasOwed) {
  AcceptsWait w(302, 2, {1});
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("v")).committed);
  run_for(w.world, 2000);
  EXPECT_EQ(w.cluster.agreement(0).owed_slots(Cluster::space), 1u);
  w.let_go(1);
  run_for(w.world, 200);
  EXPECT_EQ(held_by(w.world, w.cluster, 1, 0, numbered(0)).value, reply("v"));
  EXPECT_EQ(w.cluster.agreement(0).owed_slots(Cluster::space), 0u);
  run_for(w.world, 60'000);
  EXPECT_EQ(w.accepts[1], 1u) << "the value crossed again";
  EXPECT_EQ(w.pages[1], 0u) << "the slot was looked through while its accept was on its way";
}

TEST(AcceptLives, OneItsAcceptorIsSlowToKeepIsNotTakenForLost) {
  AcceptsWait w(303, 2, {});
  std::vector<std::function<void()>> keeps;
  w.cluster.store(1).slow_keep = [&](std::function<void()> keep, net::Progress) { keeps.push_back(std::move(keep)); };
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("v")).committed);
  run_for(w.world, 2000);
  ASSERT_EQ(keeps.size(), 1u);
  w.cluster.store(1).slow_keep = {};
  keeps[0]();
  run_for(w.world, 60'000);
  EXPECT_EQ(held_by(w.world, w.cluster, 1, 0, numbered(0)).value, reply("v"));
  EXPECT_EQ(w.cluster.agreement(0).owed_slots(Cluster::space), 0u);
  EXPECT_EQ(w.accepts[1], 1u);
  EXPECT_EQ(w.pages[1], 0u) << "the answer came, and the slot was looked through all the same";
}

// A look through a slot leaves a name whose accept is still on its way to that accept: beside it, the value would be sent
// twice at once. The look is the one each member takes at its start: at the node sending, and at the one it is sent to.
TEST(AcceptLives, ALookThroughTheSlotAtItsSenderSendsNoSecondBesideIt) {
  AcceptsWait w(309, 2, {1});
  ASSERT_NO_FATAL_FAILURE(w.slot_held());
  w.cluster.crash(0);
  w.cluster.restart(0);
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("v")).committed);
  // Leaving all the while, so its round never goes on without it.
  size_t most = 0;
  for (int i = 0; i < 40; ++i) {
    run_for(w.world, 100);
    w.cluster.unsent_moves(0, 1);
    most = std::max(most, w.cluster.waiting_unsent(0, 1));
  }
  EXPECT_GT(w.pages[1], 0u) << "nothing was looked through";
  EXPECT_EQ(most, 1u);
  w.let_go(1);
  run_for(w.world, 60'000);
  EXPECT_EQ(held_by(w.world, w.cluster, 1, 0, numbered(0)).value, reply("v"));
  EXPECT_EQ(w.accepts[1], 1u);
  EXPECT_EQ(w.cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

TEST(AcceptLives, ALookThroughTheSlotAtItsAcceptorFetchesNoneBesideIt) {
  AcceptsWait w(310, 2, {1});
  ASSERT_NO_FATAL_FAILURE(w.slot_held());
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("v")).committed);
  w.cluster.crash(1);
  w.cluster.restart(1);
  for (int i = 0; i < 40; ++i) {
    run_for(w.world, 100);
    w.cluster.unsent_moves(0, 1);
  }
  EXPECT_GT(w.pages[0], 0u) << "nothing was looked through";
  EXPECT_FALSE(held_by(w.world, w.cluster, 1, 0, numbered(0)).value) << "brought beside the accept on its way";
  w.let_go(1);
  run_for(w.world, 60'000);
  EXPECT_EQ(held_by(w.world, w.cluster, 1, 0, numbered(0)).value, reply("v"));
  EXPECT_EQ(w.accepts[1], 1u);
  EXPECT_EQ(w.cluster.agreement(1).owed_slots(Cluster::space), 0u);
}

// No answer at all by the change's deadline: it is owed then, and brought.
TEST(AcceptLives, OneNeverSentByItsDeadlineIsOwedAndBrought) {
  AcceptsWait w(304, 2, {1});
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), large_value()).committed);
  run_for(w.world, 4500);
  EXPECT_EQ(w.cluster.waiting_unsent(0, 1), 1u);
  EXPECT_EQ(w.pages[1], 0u) << "looked for before the accept had ended";
  // Ended at its deadline, it never leaves; the pass after it finds the slot behind and sends an accept of its own.
  run_for(w.world, 3000);
  EXPECT_GT(w.pages[1], 0u);
  EXPECT_LE(w.cluster.waiting_unsent(0, 1), 1u);
  EXPECT_EQ(w.accepts[1], 0u);
  w.let_go(1);
  run_for(w.world, 60'000);
  // The value, and not the accepts: a member not heard from is sent the ballot alone first, and asks for the value whole.
  EXPECT_EQ(w.values[1], 1u);
  EXPECT_EQ(held_by(w.world, w.cluster, 1, 0, numbered(0)).value, large_value());
  EXPECT_EQ(w.cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// Neither other member's accept leaves, so the change is tried again each round: a newer accept takes the older one's
// place at the sender, a large value never waiting there twice; and whichever arrives, the change is made once.
TEST(AcceptLives, ANewerOneTakesTheOlderOnesPlace) {
  AcceptsWait w(305, 3, {1, 2});
  std::optional<Outcome> out;
  w.cluster.agreement(0).change(Cluster::space, 0, {numbered(0)}, w.cluster.genesis().nodes, Cluster::genesis_version, appending("once"), {}, 20'000ms,
                                w.world.io.get_executor(), [&](Outcome outcome) { out = std::move(outcome); });
  size_t most = 0;
  for (size_t i = 0; i < 400; ++i) {
    run_for(w.world, 10);
    for (const size_t to : {size_t{1}, size_t{2}}) most = std::max(most, w.cluster.waiting_unsent(0, to));
  }
  ASSERT_FALSE(out) << out->why;
  EXPECT_EQ(most, 1u);
  EXPECT_EQ(w.cluster.waiting_unsent(0, 1), 1u);
  w.let_go(1);
  w.let_go(2);
  w.world.run_until([&] { return out.has_value(); }, 2'000'000);
  ASSERT_TRUE(out && out->committed) << (out ? out->why : "unanswered");
  EXPECT_GT(out->attempts, 1u);
  run_for(w.world, 1000);
  for (size_t i = 0; i < 3; ++i) EXPECT_EQ(held_by(w.world, w.cluster, i, 0, numbered(0)).value, reply("once")) << i;
}

// It arrives after another member's later change: refused there, and the later value stands.
TEST(AcceptLives, OneArrivingAfterALaterChangeAltersNothing) {
  AcceptsWait w(306, 3, {2});
  ASSERT_TRUE(changed_in(w.world, w.cluster, 0, 0, numbered(0), reply("earlier")).committed);
  run_for(w.world, 1000);
  ASSERT_EQ(w.cluster.waiting_unsent(0, 2), 1u);
  ASSERT_TRUE(changed_in(w.world, w.cluster, 1, 0, numbered(0), reply("later")).committed);
  ASSERT_EQ(w.cluster.waiting_unsent(0, 2), 1u) << "ended by the later change";
  run_for(w.world, 1000);
  ASSERT_EQ(w.cluster.waiting_unsent(0, 2), 1u) << "ended after the later change, " << w.world.now_ms();
  ASSERT_EQ(held_by(w.world, w.cluster, 2, 0, numbered(0)).value, reply("later"));
  const auto before = w.accepts[2];
  w.let_go(2);
  run_for(w.world, 1000);
  EXPECT_EQ(w.accepts[2], before + 1) << "the late accept never arrived, so nothing was shown";
  EXPECT_EQ(held_by(w.world, w.cluster, 2, 0, numbered(0)).value, reply("later"));
}

// A move of a pair's slot that its mover, the new second, restarted before finishing: finished by the first member on the way
// to its own read, whose accept to the new second is still at its sender. The read's own accept there waits behind that one,
// and does not take it back. The new second's promise of the read never comes, unless it is `heard`: it then refuses the move's.
struct MoveFinished {
  static constexpr size_t first = 0, second = 2, mover = second;
  World world;
  Cluster cluster;
  bool waiting = true;
  size_t values = 0, pages = 0;
  // Whether what now arrives at the new second is a prepare for a change, not for the move.
  bool heard, for_a_change = false;
  explicit MoveFinished(uint64_t seed, bool is_heard = false) : world(seed), cluster(world, 3, NetworkFaults{}, true, 2), heard(is_heard) {}

  void leave_it_and_read() {
    ASSERT_TRUE(changed_in(world, cluster, first, 0, numbered(0), large_value()).committed);
    ASSERT_TRUE(changed_in(world, cluster, first, 0, numbered(1), reply("beside it")).committed);
    run_for(world, 1000);
    ASSERT_EQ(cluster.agreement(first).owed_slots(Cluster::space), 0u);
    const auto to = cluster.ids({first, second});
    cluster.holding = [](size_t from, size_t at, net::MessageType type) { return from == mover && at != first && type == net::message::agree_accept; };
    std::optional<Outcome> moved;
    cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, to, 1, 5000ms, world.io.get_executor(),
                                      [&](Outcome outcome) { moved = std::move(outcome); });
    ASSERT_TRUE(world.run_until(
        [&] {
          const auto slot = cluster.store(first).slot(0);
          return slot && slot->pending_from;
        },
        100'000))
        << (moved ? moved->why : "no word of the move");
    cluster.crash(mover);
    cluster.holding = nullptr;
    cluster.restart(mover);
    cluster.unsent = [this](size_t from, size_t at, net::MessageType type) {
      return waiting && from == first && at == second && type == net::message::agree_accept;
    };
    cluster.arriving = [this](size_t, size_t at, net::MessageType type, const net::Bytes& payload) {
      if (at == second && carries_large(type, payload)) ++values;
      if (at == second && type == net::message::agree_names) ++pages;
      for_a_change = at == second && type == net::message::agree_prepare && !decode_prepare(payload).prepare.to;
    };
    cluster.refused = [this](size_t at, net::MessageType type) -> std::optional<net::Message> {
      if (heard || !for_a_change || at != second || type != net::message::agree_prepare) return std::nullopt;
      return net::error_reply(501, "not_now", "not now");
    };
    std::optional<Outcome> read;
    cluster.agreement(first).change(Cluster::space, 0, {numbered(0)}, to, 1, declining(), {}, 5000ms, world.io.get_executor(),
                                    [&](Outcome outcome) { read = std::move(outcome); });
    ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000));
    ASSERT_EQ(read->finished, 1u) << read->why;
    run_for(world, 2000);
    if (heard) return;
    EXPECT_EQ(cluster.waiting_unsent(first, second), 1u) << "the move's accept was taken back, or another sent beside it";
    EXPECT_EQ(cluster.agreement(first).owed_slots(Cluster::space), 1u);
    EXPECT_EQ(pages, 0u);
  }
  void let_go() {
    waiting = false;
    cluster.refused = nullptr;
    cluster.sent_on(first, second);
  }
};

TEST(AcceptLives, AFinishedMovesStillAtItsSenderSettlesWhatTheMoveOwed) {
  MoveFinished m(308);
  ASSERT_NO_FATAL_FAILURE(m.leave_it_and_read());
  m.let_go();
  run_for(m.world, 60'000);
  EXPECT_EQ(m.pages, 0u) << "brought by a pass, not by the move's accept";
  EXPECT_EQ(m.values, 1u) << "the value crossed again";
  for (const auto& [name, value] : {std::pair(numbered(0), large_value()), std::pair(numbered(1), reply("beside it"))})
    EXPECT_EQ(held_by(m.world, m.cluster, MoveFinished::second, 0, name).value, value);
  EXPECT_EQ(m.cluster.agreement(MoveFinished::first).owed_slots(Cluster::space), 0u);
}

// The new second promises the read, so it would refuse the move's accept, and with it the name the read never named. That accept
// is ended, and both names are brought without it, the large one once.
TEST(AcceptLives, AFinishedMoveItsMemberNowRefusesIsEndedAndEveryNameBrought) {
  MoveFinished m(308, true);
  ASSERT_NO_FATAL_FAILURE(m.leave_it_and_read());
  m.let_go();
  run_for(m.world, 60'000);
  EXPECT_GT(m.pages, 0u);
  EXPECT_EQ(m.values, 1u) << "the value crossed again";
  for (const auto& [name, value] : {std::pair(numbered(0), large_value()), std::pair(numbered(1), reply("beside it"))})
    EXPECT_EQ(held_by(m.world, m.cluster, MoveFinished::second, 0, name).value, value);
  EXPECT_EQ(m.cluster.agreement(MoveFinished::first).owed_slots(Cluster::space), 0u);
}

// Every name the move carries is told as on its way, the one the read never named among them.
TEST(AcceptLives, AFinishedMovesNamesAreToldAsOnTheirWay) {
  MoveFinished m(311);
  ASSERT_NO_FATAL_FAILURE(m.leave_it_and_read());
  std::optional<net::Bytes> page;
  m.cluster.call(MoveFinished::second, MoveFinished::first, net::message::agree_names,
                 encode(NamesMessage{Cluster::space, 0, table_fingerprint(Cluster::slots, m.cluster.genesis()), {}, 10}), 1000ms,
                 [&](std::optional<net::Bytes> answer, const std::string&) { page = std::move(answer); });
  run_for(m.world, 1000);
  ASSERT_TRUE(page);
  const auto told = decode_names_answer(*page);
  ASSERT_FALSE(told.refused);
  ASSERT_EQ(told.names.size(), 2u);
  ASSERT_EQ(told.on_its_way.size(), 2u);
  for (size_t i = 0; i < 2; ++i) EXPECT_TRUE(told.on_its_way[i]) << i;
}

// A slot of `members` moves to a set with a new node in place of its third, which restarts before it finishes: finished by the
// runner on the way to its own read. The accepts to the new node wait at their sender.
template <size_t members>
struct JoinFinishedOf {
  static constexpr size_t runner = 0, other = 1, replaced = 2, joining = members;
  World world{312};
  Cluster cluster{world, members + 1, NetworkFaults{}, true, members};
  std::vector<identity::NodeId> to;
  bool waiting = true;
  // The value's arrivals at the new node, and whether it has crossed to the other member in the move.
  size_t values = 0;
  bool moved = false;
  // Told as a prepare arrives at the new node.
  std::function<void()> asked;
  std::optional<Outcome> read;

  void leave_it() {
    ASSERT_TRUE(changed_in(world, cluster, runner, 0, numbered(0), large_value()).committed);
    run_for(world, 1000);
    for (size_t i = 0; i <= members; ++i)
      if (i != replaced) to.push_back(cluster.id(i));
    cluster.holding = [](size_t from, size_t at, net::MessageType type) { return from == joining && at != runner && type == net::message::agree_accept; };
    cluster.agreement(joining).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, to, 1, 5000ms, world.io.get_executor(),
                                        [](const Outcome&) {});
    ASSERT_TRUE(world.run_until(
        [&] {
          const auto slot = cluster.store(runner).slot(0);
          return slot && slot->pending_from;
        },
        100'000));
    cluster.crash(joining);
    cluster.restart(joining);
    cluster.unsent = [this](size_t from, size_t at, net::MessageType type) {
      return waiting && from == runner && at == joining && type == net::message::agree_accept;
    };
    cluster.arriving = [this](size_t, size_t at, net::MessageType type, const net::Bytes& payload) {
      if (carries_large(type, payload)) {
        if (at == joining) ++values;
        if (at == other) moved = true;
      }
      if (at == joining && type == net::message::agree_prepare && asked) asked();
    };
  }
  void begin_read() {
    cluster.agreement(runner).change(Cluster::space, 0, {numbered(0)}, to, 1, declining(), {}, 10'000ms, world.io.get_executor(),
                                     [this](Outcome outcome) { read = std::move(outcome); });
  }
  void let_go() {
    waiting = false;
    cluster.sent_on(runner, joining);
  }
};

using JoinFinished = JoinFinishedOf<3>;

// The joining node never promises the read, so what it holds is not known. The read's own accept would be the ballot alone:
// overtaking the move's, it would be asked for whole, and the value cross twice.
TEST(AcceptLives, AValueAFinishedMoveIsBringingIsNotSentBesideIt) {
  JoinFinished j;
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  j.cluster.refused = [&j](size_t at, net::MessageType type) -> std::optional<net::Message> {
    if (!j.moved || at != JoinFinished::joining || type != net::message::agree_prepare) return std::nullopt;
    return net::error_reply(501, "not_now", "not now");
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  ASSERT_EQ(j.read->finished, 1u) << j.read->why;
  EXPECT_EQ(j.cluster.waiting_unsent(JoinFinished::runner, JoinFinished::joining), 1u);
  j.cluster.sent_on_last(JoinFinished::runner, JoinFinished::joining);
  run_for(j.world, 100);
  j.let_go();
  run_for(j.world, 10'000);
  EXPECT_EQ(j.values, 1u);
  EXPECT_EQ(held_by(j.world, j.cluster, JoinFinished::joining, 0, numbered(0)).value, large_value());
}

// The move is widely held without the joining node, so nothing is owed there: only the move's own accept brings the name the
// read never gave. Sent as the ballot alone, it is asked for whole after the run has left the move behind.
TEST(AcceptLives, AFinishedMovesAcceptAskedForWholeBringsEveryName) {
  JoinFinished j;
  ASSERT_TRUE(changed_in(j.world, j.cluster, JoinFinished::runner, 0, numbered(1), reply("beside it")).committed);
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  // Never heard since it started again, not even of the move, so it is taken to hold what the move brings.
  j.cluster.refused = [](size_t at, net::MessageType type) -> std::optional<net::Message> {
    if (at != JoinFinished::joining || type != net::message::agree_prepare) return std::nullopt;
    return net::error_reply(501, "not_now", "not now");
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  ASSERT_EQ(j.read->finished, 1u) << j.read->why;
  EXPECT_EQ(j.cluster.waiting_unsent(JoinFinished::runner, JoinFinished::joining), 1u);
  j.let_go();
  run_for(j.world, 10'000);
  EXPECT_EQ(j.values, 1u);
  for (const auto& [name, value] : {std::pair(numbered(0), large_value()), std::pair(numbered(1), reply("beside it"))})
    EXPECT_EQ(held_by(j.world, j.cluster, JoinFinished::joining, 0, name).value, value);
}

// The joining node promises the read, showing that it lacks the value, once enough others have. It now refuses the move's
// accept, so the read's own is not held back for that one, nor sent as the ballot alone.
TEST(AcceptLives, AMemberHeardLateToLackTheValueIsSentItInPlaceOfTheFinishedMoves) {
  JoinFinished j;
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  ASSERT_EQ(j.read->finished, 1u) << j.read->why;
  run_for(j.world, 100);
  EXPECT_EQ(j.cluster.waiting_unsent(JoinFinished::runner, JoinFinished::joining), 1u);
  j.let_go();
  run_for(j.world, 10'000);
  EXPECT_EQ(j.values, 1u);
  EXPECT_EQ(held_by(j.world, j.cluster, JoinFinished::joining, 0, numbered(0)).value, large_value());
}

// The joining node promises the read and shows that it lacks the value. It would now refuse the move's accept, of a lower
// ballot, so that one is not waited for: the read's own takes it the value, once.
TEST(AcceptLives, AMemberHeardLackingTheValueIsSentItInPlaceOfTheFinishedMoves) {
  JoinFinished j;
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  // The move has the other member's word, the read has not: it needs the joining node's.
  j.cluster.holding = [&](size_t from, size_t at, net::MessageType type) {
    return j.moved && from == JoinFinished::runner && at == JoinFinished::other && type == net::message::agree_prepare;
  };
  // Long after the read's accept is made, and well within its deadline.
  bool booked = false;
  j.asked = [&] {
    if (!j.moved || booked) return;
    booked = true;
    j.world.after(2000, [&] { j.let_go(); });
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  ASSERT_TRUE(booked) << j.read->why;
  EXPECT_EQ(j.read->finished, 1u) << j.read->why;
  run_for(j.world, 10'000);
  EXPECT_EQ(j.values, 1u);
  EXPECT_EQ(held_by(j.world, j.cluster, JoinFinished::joining, 0, numbered(0)).value, large_value());
}

// The move's accept, the ballot alone, reaches the joining node, which asks for it whole and then promises the read. The promise
// overtakes, and of five the read still waits for a third: the node would refuse the move's accept now, so the value goes in the
// read's and not in both. The answers are `promise_ms` and `whole_ms` late; the other members hear of the read after `others_ms`.
void asked_whole_then_promised(uint64_t promise_ms, uint64_t whole_ms, uint64_t others_ms) {
  using Join = JoinFinishedOf<5>;
  Join j;
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  // The move is not promised there, so the node is taken to hold what the move brings.
  j.cluster.refused = [&j](size_t at, net::MessageType type) -> std::optional<net::Message> {
    if (j.moved || at != Join::joining || type != net::message::agree_prepare) return std::nullopt;
    return net::error_reply(501, "not_now", "not now");
  };
  bool asked_whole = false;
  j.cluster.answers_late = [=](size_t to, net::MessageType type) -> uint64_t {
    if (to != Join::joining) return 0;
    return type == net::message::agree_accept ? whole_ms : type == net::message::agree_prepare ? promise_ms : 0;
  };
  j.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes answer) {
    if (to == Join::joining && type == net::message::agree_accept && !decode_accept_answer(answer).need_whole.empty()) asked_whole = true;
    return answer;
  };
  bool waiting = true, promised = false;
  j.cluster.holding = [&](size_t from, size_t at, net::MessageType type) {
    return waiting && j.moved && from == Join::runner && at != Join::joining && type == net::message::agree_prepare;
  };
  j.asked = [&] {
    if (!j.moved || !asked_whole || promised) return;
    promised = true;
    j.world.after(others_ms, [&] {
      EXPECT_FALSE(j.read) << "the read did not wait for a third promise";
      waiting = false;
      for (size_t i = 0; i < Join::joining; ++i) j.cluster.release(Join::runner, i);
    });
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.moved; }, 2'000'000));
  j.let_go();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  ASSERT_TRUE(promised) << "the node was not asked for its promise after it asked for the value whole";
  EXPECT_EQ(j.read->finished, 1u) << j.read->why;
  run_for(j.world, 10'000);
  EXPECT_EQ(j.values, 1u);
  EXPECT_EQ(held_by(j.world, j.cluster, Join::joining, 0, numbered(0)).value, large_value());
}

TEST(AcceptLives, AFinishedMovesAcceptAskedForWholeIsNotSentToANodeThatHasPromisedAboveIt) { asked_whole_then_promised(0, 100, 180); }

// The other members refuse the read's first round, so it is given up for the next with the joining node's promise of it still on
// its way. The node made that promise all the same, and would refuse the move's accept it then asks for whole.
TEST(AcceptLives, APromiseOfARoundGivenUpStillRefusesAFinishedMovesAccept) {
  using Join = JoinFinishedOf<5>;
  Join j;
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  std::set<size_t> refusing;
  j.cluster.refused = [&](size_t at, net::MessageType type) -> std::optional<net::Message> {
    if (type != net::message::agree_prepare) return std::nullopt;
    if (!j.moved) return at == Join::joining ? std::optional(net::error_reply(501, "not_now", "not now")) : std::nullopt;
    if (at == Join::joining || at == Join::runner || !refusing.insert(at).second) return std::nullopt;
    PrepareAnswer answer;
    answer.refused = Refusal{"not this one", std::nullopt, std::nullopt, std::nullopt};
    return net::Message{net::message::agree_prepare_reply, encode(answer), {}};
  };
  // The first round's promise, then the ask for the value whole, then the next round's promise.
  bool asked_whole = false;
  size_t promises = 0;
  j.cluster.answers_late = [&](size_t to, net::MessageType type) -> uint64_t {
    if (!j.moved || to != Join::joining) return 0;
    if (type == net::message::agree_accept) return 200;
    return type != net::message::agree_prepare ? 0 : ++promises == 1 ? 140 : 600;
  };
  j.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes answer) {
    if (to == Join::joining && type == net::message::agree_accept && !decode_accept_answer(answer).need_whole.empty()) asked_whole = true;
    return answer;
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.moved; }, 2'000'000));
  j.let_go();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  EXPECT_EQ(j.read->finished, 1u) << j.read->why;
  run_for(j.world, 10'000);
  EXPECT_EQ(refusing.size(), 3u);
  EXPECT_GE(promises, 2u) << "the read's first round was not given up";
  EXPECT_TRUE(asked_whole) << "the node did not ask for the move's accept whole";
  EXPECT_EQ(j.values, 1u);
  EXPECT_EQ(held_by(j.world, j.cluster, Join::joining, 0, numbered(0)).value, large_value());
}

// The joining node's promise of the move itself comes late, and it refuses the read: neither is a promise above the move, whose
// accept it would still take. Asked for whole, that accept brings both names.
TEST(AcceptLives, AFinishedMovesAcceptAskedForWholeIsSentToANodeThatPromisedOnlyTheMove) {
  JoinFinished j;
  ASSERT_TRUE(changed_in(j.world, j.cluster, JoinFinished::runner, 0, numbered(1), reply("beside it")).committed);
  ASSERT_NO_FATAL_FAILURE(j.leave_it());
  size_t refusals = 0;
  j.cluster.refused = [&](size_t at, net::MessageType type) -> std::optional<net::Message> {
    if (!j.moved || at != JoinFinished::joining || type != net::message::agree_prepare) return std::nullopt;
    ++refusals;
    PrepareAnswer answer;
    answer.refused = Refusal{"not this one", std::nullopt, std::nullopt, std::nullopt};
    return net::Message{net::message::agree_prepare_reply, encode(answer), {}};
  };
  j.cluster.answers_late = [](size_t to, net::MessageType type) -> uint64_t {
    if (to != JoinFinished::joining) return 0;
    return type == net::message::agree_accept ? 300 : type == net::message::agree_prepare ? 150 : 0;
  };
  j.begin_read();
  ASSERT_TRUE(j.world.run_until([&] { return j.moved; }, 2'000'000));
  j.let_go();
  ASSERT_TRUE(j.world.run_until([&] { return j.read.has_value(); }, 2'000'000));
  EXPECT_EQ(j.read->finished, 1u) << j.read->why;
  run_for(j.world, 10'000);
  EXPECT_GT(refusals, 0u);
  EXPECT_EQ(j.values, 1u);
  for (const auto& [name, value] : {std::pair(numbered(0), large_value()), std::pair(numbered(1), reply("beside it"))})
    EXPECT_EQ(held_by(j.world, j.cluster, JoinFinished::joining, 0, name).value, value);
}

TEST(AcceptLives, AFinishedMovesNeverSentIsOwedAndBrought) {
  MoveFinished m(309);
  ASSERT_NO_FATAL_FAILURE(m.leave_it_and_read());
  run_for(m.world, 4000);
  // Ended at its deadline, it never leaves. Both names it carried are owed, and a pass since may have one accept waiting for each.
  EXPECT_LE(m.cluster.waiting_unsent(MoveFinished::first, MoveFinished::second), 2u);
  m.let_go();
  run_for(m.world, 60'000);
  EXPECT_GT(m.pages, 0u);
  EXPECT_EQ(m.values, 1u);
  EXPECT_EQ(held_by(m.world, m.cluster, MoveFinished::second, 0, numbered(0)).value, large_value());
  EXPECT_EQ(m.cluster.agreement(MoveFinished::first).owed_slots(Cluster::space), 0u);
}

// A prepare or a fetch given up for its round loses a round and no more: the next asks again.
TEST(AcceptLives, APrepareGivenUpForItsRoundCostsOnlyThatRound) {
  World world(307);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.unsent = [](size_t from, size_t, net::MessageType type) { return from == 0 && type == net::message::agree_prepare; };
  std::optional<Outcome> out;
  cluster.agreement(0).change(Cluster::space, 0, {numbered(0)}, cluster.genesis().nodes, Cluster::genesis_version, appending("once"), {}, 20'000ms,
                              world.io.get_executor(), [&](Outcome outcome) { out = std::move(outcome); });
  run_for(world, 1500);
  ASSERT_FALSE(out);
  EXPECT_LE(cluster.waiting_unsent(0, 1), 1u);
  cluster.unsent = {};
  for (const size_t to : {size_t{1}, size_t{2}}) cluster.sent_on(0, to);
  world.run_until([&] { return out.has_value(); }, 2'000'000);
  ASSERT_TRUE(out && out->committed) << (out ? out->why : "unanswered");
  run_for(world, 1000);
  for (size_t i = 0; i < 3; ++i) EXPECT_EQ(held_by(world, cluster, i, 0, numbered(0)).value, reply("once")) << i;
}

// More names than one page of the comparison holds, a few of them behind, on both sides of the page's end.
TEST(DecidingHalf, TheSecondOfTwoIsBroughtNamesPastOnePage) {
  World world(80);
  Cluster cluster(world, 2, NetworkFaults{});
  // In the pages' order, which is not the numbers'.
  std::vector<Name> names;
  for (size_t i = 0; i < max_names_page + 40; ++i) names.push_back(numbered(i));
  std::sort(names.begin(), names.end(), NameBefore{});
  for (const auto& name : names) ASSERT_TRUE(changed_in(world, cluster, 0, 0, name, reply("both")).committed);
  run_for(world, 5000);
  cut_off(cluster, 1);
  const std::vector<size_t> missed{0, 500, max_names_page - 1, max_names_page, names.size() - 1};
  for (const auto i : missed) ASSERT_TRUE(changed_in(world, cluster, 0, 0, names[i], reply("first alone")).committed) << i;
  run_for(world, 6000);
  cluster.unblock_all();
  run_for(world, 20'000);
  for (const auto i : missed) EXPECT_EQ(held_by(world, cluster, 1, 0, names[i]).value, reply("first alone")) << i;
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// What it owed goes with its process: the first of two looks for it when it starts again.
TEST(DecidingHalf, TheFirstOfTwoStartedAgainStillBringsTheSecondWhatItMissed) {
  World world(81);
  Cluster cluster(world, 2, NetworkFaults{});
  cut_off(cluster, 1);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("first alone")).committed);
  cluster.crash(0);
  cluster.unblock_all();
  EXPECT_FALSE(held_by(world, cluster, 1, 0, numbered(0)).has_value);
  cluster.restart(0);
  run_for(world, 5000);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("first alone"));
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// Four, cut in two: the first and the last decide, by the last's proposal. The last starts again and the first does not, so
// the first knows of nothing owed: whichever member proposed looks at its start. More than half is enough to settle it.
TEST(DecidingHalf, AMemberThatIsNotTheFirstLooksForWhatItOwedToo) {
  World world(82);
  Cluster cluster(world, 4, NetworkFaults{});
  cut_off(cluster, 1);
  cut_off(cluster, 2);
  const auto written = changed_in(world, cluster, 3, 0, numbered(0), reply("two of four"));
  ASSERT_TRUE(written.committed) << written.why;
  cluster.crash(3);
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
  cluster.unblock_all();
  cut_off(cluster, 2);
  cluster.restart(3);
  run_for(world, 60'000);
  EXPECT_EQ(held_by(world, cluster, 1, 0, numbered(0)).value, reply("two of four"));
  EXPECT_EQ(cluster.agreement(3).owed_slots(Cluster::space), 0u);
}

// An odd set always decides with more than half: nothing is ever owed to one, however long a member is away.
TEST(DecidingHalf, NothingIsOwedToAnOddSet) {
  World world(83);
  Cluster cluster(world, 3, NetworkFaults{});
  cut_off(cluster, 2);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("two of three")).committed);
  run_for(world, 10'000);
  for (const size_t i : {size_t{0}, size_t{1}}) EXPECT_EQ(cluster.agreement(i).owed_slots(Cluster::space), 0u) << i;
  EXPECT_EQ(cluster.agreement(0).owed_slots("no such space"), 0u);
}

// A slot moved onto two of which only the first took the move: the second is brought the slot's names, with no write after.
TEST(DecidingHalf, ASlotMovedOntoAPairIsBroughtToItsSecond) {
  World world(84);
  Cluster cluster(world, 4, NetworkFaults{}, true, 3);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("moved")).committed);
  const auto& from = cluster.genesis();
  const auto to = ReplicaSet::of(cluster.ids({0, 3}), from.version + 1);
  cut_off(cluster, 3);
  const auto out = ran(world, [&](auto done) {
    cluster.agreement(0).transfer(Cluster::space, 0, from.nodes, from.version, to.nodes, to.version, 5000ms, world.io.get_executor(), done);
  });
  ASSERT_TRUE(out.committed) << out.why;
  run_for(world, 10'000);
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 1u);
  cluster.unblock_all();
  run_for(world, 80'000);
  EXPECT_EQ(held_by(world, cluster, 3, 0, numbered(0)).value, reply("moved"));
  EXPECT_EQ(cluster.agreement(0).owed_slots(Cluster::space), 0u);
}

// A pair loses its first member's state, with what it decided alone: nobody left knows of that write, so no answer
// from the second is enough. The recovery ends as soon as the second has answered, naming the reason; it hands no
// register over, and the first member does not vote again as if nothing were lost.
TEST(DecidingHalf, TheFirstOfTwoNeverRecoversByItself) {
  World world(74);
  Cluster cluster(world, 2, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 1, 0, numbered(0), reply("both")).committed);
  cut_off(cluster, 1);
  const auto alone = changed_in(world, cluster, 0, 0, numbered(0), reply("first alone"));
  ASSERT_TRUE(alone.committed) << alone.why;
  cluster.crash(0);
  cluster.restart(0, true, false);
  cluster.unblock_all();
  const auto began = world.now_ms();
  Recovered into;
  const auto out = recovered(world, cluster, 0, into);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("may have decided alone"), std::string::npos) << out.why;
  EXPECT_LT(world.now_ms() - began, static_cast<uint64_t>(recovery_wait.count()) + 5000u) << "no later answer can help";
  EXPECT_TRUE(into.registers.empty());
  EXPECT_FALSE(cluster.store(0).ready());
}

// Its second member decided nothing without the first, so the first alone tells it everything.
TEST(DecidingHalf, TheSecondOfTwoRecoversFromTheFirst) {
  World world(75);
  Cluster cluster(world, 2, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 1, 0, numbered(0), reply("both")).committed);
  cut_off(cluster, 1);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(1), reply("first alone")).committed);
  cluster.crash(1);
  cluster.restart(1, true, false);
  cluster.unblock_all();
  Recovered into;
  const auto out = recovered(world, cluster, 1, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, numbered(0)}].first), reply("both"));
  EXPECT_EQ((into.registers[{0, numbered(1)}].first), reply("first alone"));
  EXPECT_TRUE(cluster.store(1).ready());
}

// Four lose their first member's state. What it decided with one other is held by that other alone, so the names
// two of the three survivors tell are not every name: it recovers only once the third has answered too.
TEST(DecidingHalf, TheFirstOfFourRecoversOnlyFromAllThreeOthers) {
  World world(72);
  Cluster cluster(world, 4, NetworkFaults{});
  cut_off(cluster, 1);
  cut_off(cluster, 2);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(1), reply("first and fourth")).committed);
  cluster.unblock_all();
  cluster.crash(0);
  cluster.restart(0, true, false);
  cut_off(cluster, 3);
  Recovered early;
  EXPECT_FALSE(recovered(world, cluster, 0, early, 3000ms).committed) << "the one survivor holding it never answered";
  EXPECT_FALSE(cluster.store(0).ready());
  cluster.unblock_all();
  Recovered into;
  const auto out = recovered(world, cluster, 0, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, numbered(1)}].first), reply("first and fourth"));
}

// Another of the four needs two survivors, the first among them or not: the two it was not told by cannot have
// decided without one it was.
TEST(DecidingHalf, TheLastOfFourRecoversFromTheFirstAndOneOther) {
  World world(73);
  Cluster cluster(world, 4, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("everywhere")).committed);
  cluster.crash(3);
  cluster.restart(3, true, false);
  cut_off(cluster, 2);
  Recovered into;
  const auto out = recovered(world, cluster, 3, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, numbered(0)}].first), reply("everywhere"));
}

// A promise counts as a value does: one given for a name never written, in a slot nothing was ever
// committed in, is held by the other promiser alone, and the recovered node keeps it. Without it an
// accept under a ballot since passed could be taken over a later commit.
TEST(Recovery, APromiseForANameNeverWrittenIsRecovered) {
  World world(47);
  Cluster cluster(world, 3, NetworkFaults{});
  const auto name = numbered(0);
  for (const size_t lone : {0u, 1u}) {
    const Slot slot = static_cast<Slot>(1 + lone);
    const Ballot high{1000, cluster.id(lone), node(9)};
    PrepareMessage prepare{Cluster::space, {}, table_fingerprint(Cluster::slots, cluster.genesis())};
    prepare.prepare.set = cluster.genesis();
    prepare.prepare.slot = slot;
    prepare.prepare.ballot = high;
    prepare.prepare.names = {name};
    for (const size_t to : {lone, size_t{2}}) {
      std::optional<net::Bytes> answer;
      cluster.call(lone, to, net::message::agree_prepare, encode(prepare), 1000ms, [&](std::optional<net::Bytes> got, std::string why) {
        EXPECT_TRUE(got) << why;
        answer = got.value_or(net::Bytes{});
      });
      world.run_until([&] { return answer.has_value(); }, 100'000);
      ASSERT_TRUE(answer);
      ASSERT_FALSE(decode_prepare_answer(*answer).refused);
    }
    ASSERT_EQ(held_by(world, cluster, 2, slot, name).promised, high);
  }
  cluster.crash(2);
  cluster.restart(2, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, 2, into);
  ASSERT_TRUE(out.committed) << out.why;
  for (const size_t lone : {0u, 1u}) {
    const Ballot high{1000, cluster.id(lone), node(9)};
    EXPECT_GE(held_by(world, cluster, 2, static_cast<Slot>(1 + lone), name).promised, high) << "the promise held by " << lone;
  }
}

// Too few replicas answer to know every name: it says how many, and the node is not made ready.
TEST(Recovery, OneReplicaOfThreeIsNotEnoughToKnowTheNames) {
  World world(48);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("v")).committed);
  cluster.crash(2);
  cluster.restart(2, true, false);
  cut_off(cluster, 1);
  Recovered into;
  const auto out = recovered(world, cluster, 2, into, 30000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("1 of the 2 other replicas answered"), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(2).ready());
}

// A replica silent for a while does not end a recovery that has heard from another: it is asked
// again, and the recovery ends once it answers.
TEST(Recovery, AReplicaSilentForAWhileIsAskedAgain) {
  World world(50);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("v")).committed);
  cluster.crash(2);
  cluster.restart(2, true, false);
  cut_off(cluster, 1);
  // Its first page and several more rounds go unanswered.
  world.after(15000, [&] { cluster.unblock_all(); });
  const auto began = world.now_ms();
  Recovered into;
  const auto out = recovered(world, cluster, 2, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_GE(world.now_ms() - began, 15000u);
  EXPECT_EQ((into.registers[{0, numbered(0)}].first), reply("v"));
  EXPECT_TRUE(cluster.store(2).ready());
}

// An Agreement destroyed while a recovery waits to ask again ends it, long before its deadline.
TEST(Recovery, AnAgreementDestroyedBetweenRoundsEndsIt) {
  World world(54);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("v")).committed);
  cluster.crash(2);
  cluster.restart(2, true, false);
  cut_off(cluster, 1);
  std::optional<Outcome> out;
  cluster.agreement(2).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  run_for(world, 15000);
  ASSERT_FALSE(out);
  cluster.crash(2);
  run_for(world, 5000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
}

// And one destroyed in the wait before anything is read.
TEST(Recovery, AnAgreementDestroyedInTheWaitEndsIt) {
  World world(58);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.crash(2);
  cluster.restart(2, true, false);
  std::optional<Outcome> out;
  cluster.agreement(2).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  run_for(world, 5000);
  ASSERT_FALSE(out);
  cluster.crash(2);
  run_for(world, 10000);
  ASSERT_TRUE(out);
  EXPECT_FALSE(out->committed);
  EXPECT_NE(out->why.find("the node is stopping"), std::string::npos) << out->why;
}

// The derived deadline is past the wait by the step, and a recovery given it is not refused for it.
TEST(Recovery, TheDerivedDeadlineLeavesTheStepAfterTheWait) {
  static_assert(recovery_deadline(std::chrono::milliseconds(0)) == recovery_wait);
  EXPECT_EQ(recovery_deadline(10000ms) - recovery_wait, 10000ms);
  World world(60);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.crash(2);
  cluster.restart(2, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, 2, into, recovery_deadline(10000ms));
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(2).ready());
}

// The second of a set of two recovers from the first (0.16.0, a lone-genesis pair): every deciding half holds the first, so
// it alone tells everything that counted.
TEST(Recovery, AWipedNodeOfTwoRecoversFromItsOnePeer) {
  World world(62);
  Cluster cluster(world, 2, NetworkFaults{});
  const auto name = numbered(7);
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, name, reply("kept")).committed);
  cluster.crash(1);
  cluster.restart(1, true, false);
  ASSERT_FALSE(cluster.store(1).ready());
  Recovered into;
  const auto out = recovered(world, cluster, 1, into, recovery_deadline(10000ms));
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(1).ready());
  const auto found = into.registers.find({Slot{0}, name});
  ASSERT_NE(found, into.registers.end());
  EXPECT_EQ(found->second.first, reply("kept"));
}

// A deadline the wait alone would use up is refused at once, saying how long the wait is.
TEST(Recovery, ADeadlineWithinTheWaitIsToldAtOnce) {
  World world(59);
  Cluster cluster(world, 3, NetworkFaults{});
  cluster.crash(2);
  cluster.restart(2, true, false);
  const auto began = world.now_ms();
  Recovered into;
  const auto out = recovered(world, cluster, 2, into, recovery_wait);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("waits 11000 ms"), std::string::npos) << out.why;
  EXPECT_LT(world.now_ms() - began, 100u);
  EXPECT_FALSE(cluster.store(2).ready());
}

// Peers that restarted with it answer nothing for a while: every one is asked again.
TEST(Recovery, ReplicasAllSilentAtFirstAreAskedAgain) {
  World world(60);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), reply("v")).committed);
  cluster.crash(2);
  cluster.restart(2, true, false);
  cut_off(cluster, 2);
  world.after(20000, [&] { cluster.unblock_all(); });
  Recovered into;
  const auto out = recovered(world, cluster, 2, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, numbered(0)}].first), reply("v"));
  EXPECT_TRUE(cluster.store(2).ready());
}

// One Agreement alone, every call and every wait in the test's hands.
struct Alone {
  struct Asked {
    identity::NodeId to;
    net::MessageType type{};
    net::Bytes payload;
    std::chrono::milliseconds deadline{};
    std::function<void(std::optional<net::Bytes>, Unanswered)> done;
  };
  struct Waiting {
    std::chrono::milliseconds after{};
    std::function<void()> task;
    // Set by the cancel the schedule handed back.
    std::shared_ptr<bool> cancelled = std::make_shared<bool>(false);
  };
  boost::asio::io_context io;
  test::SteppedTime time;
  std::vector<Asked> asked;
  std::vector<Waiting> waiting;
  std::shared_ptr<MemoryStore> store;
  Agreement agreement;

  Alone(ReplicaSet genesis, bool ready, Agreement::Tuning tuning = patient(), Agreement::Adverts adverts = {})
      : store(std::make_shared<MemoryStore>(io.get_executor(), ready)),
        agreement(
            io.get_executor(), node(1), node(9), Agreement::Table{1, std::move(genesis)},
            [this](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, std::chrono::milliseconds silence,
                   net::Progress, sched::WorkClass, std::function<void(std::optional<net::Bytes>, Unanswered)> done) {
              asked.push_back({to, type, std::move(payload), silence.count() > 0 ? std::min(deadline, silence) : deadline, std::move(done)});
              return contract::Cancel([] {});
            },
            [](const identity::NodeId&, const std::string&) { return true; }, &time,
            [this](std::chrono::milliseconds after, std::function<void()> task) {
              waiting.push_back({after, std::move(task)});
              return contract::Cancel([cancelled = waiting.back().cancelled] { *cancelled = true; });
            },
            {}, std::move(adverts), tuning) {
    agreement.serve("alone", "alone", store);
  }
  // Whoever is asked is waited for far longer than a promise lives.
  static Agreement::Tuning patient() {
    Agreement::Tuning out;
    out.first_round = 60000ms;
    return out;
  }
  void settle() {
    io.restart();
    io.poll();
  }
  // The wait asked for last is over; one cancelled runs nothing, as the contract says.
  void wake() {
    ASSERT_FALSE(waiting.empty());
    const auto task = std::move(waiting.back().task);
    const bool cancelled = *waiting.back().cancelled;
    waiting.pop_back();
    if (!cancelled) task();
    settle();
  }
  // The waits booked and neither run nor cancelled.
  std::vector<std::shared_ptr<bool>> live() const {
    std::vector<std::shared_ptr<bool>> out;
    for (const auto& each : waiting)
      if (!*each.cancelled) out.push_back(each.cancelled);
    return out;
  }
  size_t count(net::MessageType type) const {
    return static_cast<size_t>(std::count_if(asked.begin(), asked.end(), [type](const Asked& each) { return each.type == type; }));
  }
};

// A recovery or a repair reading this node's names is given none an older set left here.
TEST(NamesPage, LeavesOutWhatAnOlderSetLeft) {
  const auto genesis = ReplicaSet::of({node(1), node(2), node(3)}, 0);
  Alone alone(genesis, true);
  Held held;
  held.slot.served = ReplicaSet::of({node(1), node(2), node(4)}, 2);
  for (const uint64_t version : {1, 2}) {
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = Ballot{version, node(1), node(9)};
    state.value = reply("v");
    state.has_value = true;
    state.set_version = version;
    held.names.push_back(numbered(version));
    held.states.push_back(std::move(state));
  }
  bool kept = false;
  alone.store->keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
  alone.settle();
  ASSERT_TRUE(kept);
  std::optional<net::Message> answer;
  const auto now = alone.agreement.serve_request(
      node(2), net::Message{net::message::agree_names, encode(NamesMessage{"alone", 0, table_fingerprint(1, genesis), {}, 10}), {}},
      [&](net::Message told) { answer = std::move(told); });
  ASSERT_FALSE(now);
  alone.settle();
  ASSERT_TRUE(answer);
  const auto page = decode_names_answer(answer->payload);
  ASSERT_FALSE(page.refused) << page.refused->why;
  EXPECT_EQ(page.names, (std::vector<Name>{numbered(2)}));
}

// A change by node 1 on three others, each asked to promise and none answered yet.
struct Proposing : Alone {
  std::optional<Outcome> out;
  // How often the change function ran, and what it does as it runs.
  size_t ran = 0;
  std::function<void()> on_change;
  // The values the change function was given last.
  std::vector<std::optional<Bytes>> seen;
  explicit Proposing(std::chrono::milliseconds deadline, Agreement::Adverts adverts = {}, Agreement::Tuning tuning = patient())
      : Alone(ReplicaSet::of({node(2), node(3), node(4)}, 0), true, tuning, std::move(adverts)) {
    change(deadline);
  }
  void change(std::chrono::milliseconds deadline) {
    out.reset();
    const auto set = [this](std::span<const std::optional<Bytes>> values) {
      ++ran;
      seen.assign(values.begin(), values.end());
      if (on_change) on_change();
      return Changed{{reply("v")}, {}};
    };
    agreement.change("alone", 0, {numbered(0)}, {node(2), node(3), node(4)}, 0, set, {}, deadline, io.get_executor(),
                     [this](Outcome outcome) { out = std::move(outcome); });
    settle();
  }
  // Two promises, handled now: for a name never written unless `state` says otherwise.
  void promise(const NameState& state = {}) {
    const auto answer = encode(PrepareAnswer{{}, {}, {}, {}, {state}});
    for (const size_t i : {0u, 1u}) std::exchange(asked[i].done, {})(answer, {});
    settle();
  }
  // The `i`th call made is answered, handled now.
  void answer(size_t i, net::Bytes with) {
    std::exchange(asked.at(i).done, {})(std::move(with), {});
    settle();
  }
  // The `i`th call made is refused, handled now: for good, or as any call that brought no answer.
  void refuse(size_t i, bool for_good) { refuse(i, Unanswered{"request of 9 bytes is larger than the whole queue (control_pending_bytes 8)", for_good}); }
  // The same, for `why`.
  void refuse(size_t i, Unanswered why) {
    std::exchange(asked.at(i).done, {})(std::nullopt, std::move(why));
    settle();
  }
  void expect_ended_at_the_deadline(bool unknown) const {
    ASSERT_TRUE(out);
    EXPECT_FALSE(out->committed);
    EXPECT_EQ(out->unknown, unknown);
    EXPECT_NE(out->why.find("not committed within the deadline"), std::string::npos) << out->why;
  }
};

// A promise is counted while it lives, and from then on by nobody: its acceptor may have restarted
// without it and recovered since. The prepare is made again, above the one dropped.
TEST(PromiseLife, APromiseJustWithinItIsCounted) {
  Proposing proposing(300000ms);
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 3u);
  EXPECT_EQ(proposing.asked[0].deadline, promise_life) << "a prepare waits no longer than its promise may be counted";
  proposing.time.advance(promise_life - 1ms);
  proposing.promise();
  EXPECT_EQ(proposing.count(net::message::agree_accept), 3u);
}

TEST(PromiseLife, APromiseHandledPastItIsNotCounted) {
  Proposing proposing(300000ms);
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 3u);
  const auto first = decode_prepare(proposing.asked[0].payload).prepare.ballot;
  proposing.time.advance(promise_life);
  proposing.promise();
  EXPECT_EQ(proposing.count(net::message::agree_accept), 0u);
  ASSERT_FALSE(proposing.out);
  proposing.wake();
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 6u);
  EXPECT_GT(decode_prepare(proposing.asked.back().payload).prepare.ballot, first);
}

// The caller has been told, or is about to be, that nothing was committed: no accept follows.
TEST(PromiseLife, APromiseHandledPastTheCallsDeadlineEndsIt) {
  Proposing proposing(5000ms);
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 3u);
  proposing.time.advance(5000ms);
  proposing.promise();
  EXPECT_EQ(proposing.count(net::message::agree_accept), 0u);
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_FALSE(proposing.out->unknown);
  EXPECT_NE(proposing.out->why.find("not committed within the deadline"), std::string::npos) << proposing.out->why;
}

// An accept larger than its acceptors will ever queue is refused the same however often it is sent: with every
// answer in and too few left to commit it, the change ends with the reason, not at its deadline.
TEST(TooLarge, AnAcceptEveryReplicaRefusesForGoodEndsTheChangeAtOnceTakenNowhere) {
  Proposing proposing(300000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.refuse(3, true);
  proposing.refuse(4, true);
  EXPECT_FALSE(proposing.out) << "the third answer may yet say it was taken";
  proposing.refuse(5, true);
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_FALSE(proposing.out->unknown) << "refused everywhere, it was taken nowhere";
  EXPECT_EQ(proposing.out->attempts, 1u);
  EXPECT_NE(proposing.out->why.find("refused for good"), std::string::npos) << proposing.out->why;
  EXPECT_NE(proposing.out->why.find("control_pending_bytes 8"), std::string::npos) << proposing.out->why;
  EXPECT_EQ(proposing.out->why.find("within the deadline"), std::string::npos) << proposing.out->why;
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 3u) << "nothing is asked again";
}

// An accept this node itself cannot send is sent to nobody: the change ends before any replica could take it.
TEST(TooLarge, AnAcceptLargerThanAPeerMayBeSentEndsTheChangeBeforeAnyIsSent) {
  size_t size = 0;
  {
    Proposing fits(300000ms);
    fits.promise();
    ASSERT_EQ(fits.count(net::message::agree_accept), 3u);
    size = fits.asked.back().payload.size();
  }
  auto tuning = Alone::patient();
  tuning.max_send_bytes = size;
  Proposing just(300000ms, {}, tuning);
  just.promise();
  EXPECT_EQ(just.count(net::message::agree_accept), 3u);
  tuning.max_send_bytes = size - 1;
  Proposing over(300000ms, {}, tuning);
  over.promise();
  EXPECT_EQ(over.count(net::message::agree_accept), 0u);
  ASSERT_TRUE(over.out);
  EXPECT_FALSE(over.out->committed);
  EXPECT_FALSE(over.out->unknown);
  EXPECT_EQ(over.out->attempts, 1u);
  EXPECT_NE(over.out->why.find("an accept of " + std::to_string(size) + " bytes"), std::string::npos) << over.out->why;
  EXPECT_NE(over.out->why.find("may take " + std::to_string(size - 1)), std::string::npos) << over.out->why;
}

// A slot on nodes 0, 1 and 2 holding one value larger than node 3, which moves it, may send a peer.
struct MovingLarge {
  static constexpr size_t mover = 3;
  World world{71};
  Cluster cluster{world, 6, NetworkFaults{}, true, 3};
  Bytes value = Bytes(30000, 7);

  MovingLarge() {
    EXPECT_TRUE(changed_in(world, cluster, 0, 0, numbered(0), value).committed);
    cluster.tuning_for = [](size_t i) {
      Agreement::Tuning out;
      if (i == mover) out.max_send_bytes = 20000;
      return out;
    };
    cluster.restart(mover);
  }
  Outcome move(std::initializer_list<size_t> to) {
    return ran(world, [&](auto done) {
      cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids(to), 1, 30000ms,
                                        world.io.get_executor(), done);
    });
  }
};

// Joining nodes that can never be sent what the slot holds: the old set takes nothing of the move and serves on.
TEST(TooLarge, AMoveItsJoiningNodesCannotBeSentIsBegunNowhere) {
  MovingLarge moving;
  // The value's commit reserved its writer's next ballot, which refuses the mover's first, made since its restart: the
  // accept is the second's.
  const auto held = moving.cluster.store(0).state(0, numbered(0));
  ASSERT_TRUE(held);
  ASSERT_EQ(held->promised.counter, 2u);
  const auto began = moving.world.now_ms();
  const auto out = moving.move({3, 4, 5});
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_EQ(out.attempts, 2u);
  EXPECT_EQ(out.ballot.counter, 3u);
  EXPECT_LT(moving.world.now_ms() - began, 1000u) << "ended with its reason, not at its deadline";
  EXPECT_NE(out.why.find("may take 20000"), std::string::npos) << out.why;
  for (const size_t i : {size_t{0}, size_t{1}, size_t{2}}) {
    const auto record = moving.cluster.store(i).slot(0);
    EXPECT_FALSE(record && record->pending_from) << i;
  }
  const auto after = changed_in(moving.world, moving.cluster, 1, 0, numbered(0), reply("after"));
  EXPECT_TRUE(after.committed) << after.why;
}

// One joining node that cannot be sent it leaves the new set a majority that holds it already: the move is made.
TEST(TooLarge, AMoveOneJoiningNodeCannotBeSentIsMadeByTheOthers) {
  MovingLarge moving;
  // The mover takes it from itself and node 0 holds it: two of the new three, and node 4 never can.
  const auto out = moving.move({0, 3, 4});
  EXPECT_TRUE(out.committed) << out.why;
}

// A replica whose answer was lost may have taken it: the change still ends at once, as unknown.
TEST(TooLarge, AMajorityRefusingForGoodBesideALostAnswerEndsAsUnknown) {
  Proposing proposing(300000ms);
  proposing.promise();
  proposing.refuse(3, true);
  proposing.refuse(5, false);
  ASSERT_FALSE(proposing.out);
  proposing.refuse(4, true);
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_TRUE(proposing.out->unknown);
  EXPECT_NE(proposing.out->why.find("refused for good"), std::string::npos) << proposing.out->why;
}

// One replica refusing for good of three leaves a majority, which commits.
TEST(TooLarge, ARefusalForGoodThatLeavesAMajorityCommits) {
  Proposing proposing(300000ms);
  proposing.promise();
  proposing.refuse(3, true);
  proposing.answer(4, encode(AcceptAnswer{}));
  proposing.answer(5, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  EXPECT_TRUE(proposing.out->committed) << proposing.out->why;
}

// Answers that only failed are retried as before.
TEST(TooLarge, ARefusalThatIsNotForGoodIsRetried) {
  Proposing proposing(300000ms);
  proposing.promise();
  for (const size_t i : {3u, 4u, 5u}) proposing.refuse(i, false);
  EXPECT_FALSE(proposing.out);
  proposing.wake();
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 6u);
}

// What a peer's refusal says of asking again: one of the request itself stands, one of the moment does not.
TEST(StandingRefusal, OneOfTheRequestItselfStandsAndOneOfTheMomentDoesNot) {
  for (const auto& [status, code] : {std::pair<uint16_t, const char*>{413, "too_large"}, {400, "invalid_request"}}) {
    const auto told = refused_by(net::Refusal{status, code, "why"});
    EXPECT_TRUE(told.standing) << status;
    EXPECT_TRUE(told.refused) << status;
    EXPECT_EQ(told.why, "why");
  }
  for (const auto& [status, code] : {std::pair<uint16_t, const char*>{400, "other"},
                                     {403, "not_permitted"},
                                     {404, "no_space"},
                                     {429, "try_later"},
                                     {500, "internal_error"},
                                     {501, "not_implemented"},
                                     {503, "stopping"},
                                     {0, ""}}) {
    const auto told = refused_by(net::Refusal{status, code, "why"});
    EXPECT_FALSE(told.standing) << status;
    EXPECT_TRUE(told.refused) << status;
    EXPECT_EQ(told.why, "why");
  }
}

// What a peer that cannot read a request answers it.
Unanswered unreadable() { return refused_by(net::Refusal{400, "invalid_request", "more than 64 guards"}); }

// A request its acceptors cannot read is refused the same however often it is sent, the first of a change included:
// it ends with their words, not at its deadline.
TEST(StandingRefusal, APrepareAMajorityCannotReadEndsTheChangeAtOnce) {
  Proposing proposing(300000ms);
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 3u);
  proposing.refuse(0, unreadable());
  proposing.refuse(1, unreadable());
  EXPECT_FALSE(proposing.out) << "the third answer is still to come";
  proposing.refuse(2, Unanswered{"the connection was cut"});
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_FALSE(proposing.out->unknown) << "no accept was sent";
  EXPECT_EQ(proposing.out->attempts, 1u);
  EXPECT_EQ(proposing.ran, 0u);
  EXPECT_NE(proposing.out->why.find("refused for good"), std::string::npos) << proposing.out->why;
  EXPECT_NE(proposing.out->why.find("more than 64 guards"), std::string::npos) << proposing.out->why;
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 3u) << "nothing is asked again";
}

TEST(StandingRefusal, AnAcceptAMajorityCannotReadEndsTheChangeAtOnce) {
  Proposing proposing(300000ms);
  proposing.promise();
  for (const size_t i : {3u, 4u, 5u}) proposing.refuse(i, unreadable());
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_FALSE(proposing.out->unknown);
  EXPECT_EQ(proposing.out->attempts, 1u);
  EXPECT_NE(proposing.out->why.find("more than 64 guards"), std::string::npos) << proposing.out->why;
}

// One of three that cannot read it, as in a rolling upgrade, ends nothing: the other two commit it.
TEST(StandingRefusal, AMinorityThatCannotReadItEndsNothing) {
  Proposing proposing(300000ms);
  proposing.refuse(2, unreadable());
  ASSERT_FALSE(proposing.out);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.refuse(5, unreadable());
  proposing.answer(3, encode(AcceptAnswer{}));
  proposing.answer(4, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  EXPECT_TRUE(proposing.out->committed) << proposing.out->why;
}

// A prepare's refusal told once the accepts are out is not the accept's: that node's answer was lost, so it may
// have taken it, and the change ends as unknown.
TEST(StandingRefusal, APreparesLateRefusalSaysNothingOfTheAccept) {
  Proposing proposing(300000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  ASSERT_EQ(proposing.asked[2].to, proposing.asked[5].to);
  proposing.refuse(2, unreadable());
  proposing.refuse(3, unreadable());
  proposing.refuse(4, unreadable());
  ASSERT_FALSE(proposing.out);
  proposing.refuse(5, Unanswered{"the connection was cut"});
  ASSERT_TRUE(proposing.out);
  EXPECT_FALSE(proposing.out->committed);
  EXPECT_TRUE(proposing.out->unknown);
}

// Nor does it count against the accept: one accept refused and two lost leave a majority that may yet take the next
// attempt, which a late refusal added to the one would not.
TEST(StandingRefusal, APreparesLateRefusalIsNotCountedWithTheAccepts) {
  Proposing proposing(300000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  ASSERT_EQ(proposing.asked[2].to, proposing.asked[5].to);
  proposing.refuse(2, unreadable());
  proposing.refuse(3, unreadable());
  proposing.refuse(4, Unanswered{"the connection was cut"});
  proposing.refuse(5, Unanswered{"the connection was cut"});
  ASSERT_FALSE(proposing.out) << proposing.out->why;
  proposing.wake();
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 6u);
}

// One replica's refusal with the other two lost: they may answer the next attempt.
TEST(StandingRefusal, AMinorityThatCannotReadItBesideLostAnswersIsRetried) {
  Proposing proposing(300000ms);
  proposing.refuse(0, unreadable());
  proposing.refuse(1, Unanswered{"the connection was cut"});
  proposing.refuse(2, Unanswered{"the connection was cut"});
  ASSERT_FALSE(proposing.out);
  proposing.wake();
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 6u);
}

// A fault of the transport is not a refusal, whatever it did to every request: asked again, the change commits.
TEST(StandingRefusal, ATransportFaultIsRetriedAndTheChangeCommits) {
  Proposing proposing(300000ms);
  for (const size_t i : {0u, 1u, 2u}) proposing.refuse(i, Unanswered{"a frame could not be read"});
  ASSERT_FALSE(proposing.out);
  proposing.wake();
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 6u);
  for (const size_t i : {3u, 4u}) proposing.answer(i, encode(PrepareAnswer{{}, {}, {}, {}, {NameState{}}}));
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  for (const size_t i : {6u, 7u}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  EXPECT_TRUE(proposing.out->committed) << proposing.out->why;
}

// The same wherever an accept would be sent: the caller may have acted on the answer already.
TEST(CallDeadline, AValueFetchedPastItIsNotChanged) {
  Proposing proposing(5000ms);
  NameState held;
  held.accepted = held.changed_at = Ballot{1, node(1), node(9)};
  held.has_value = true;
  proposing.promise(held);
  ASSERT_EQ(proposing.asked.back().type, net::message::agree_fetch);
  proposing.time.advance(5000ms);
  proposing.answer(proposing.asked.size() - 1, encode(FetchAnswer{{}, true, 1, 0, reply("x")}));
  EXPECT_EQ(proposing.ran, 0u);
  EXPECT_EQ(proposing.count(net::message::agree_accept), 0u);
  proposing.expect_ended_at_the_deadline(false);
}

TEST(CallDeadline, AChangeThatRunsPastItIsNotSent) {
  Proposing proposing(5000ms);
  proposing.on_change = [&] { proposing.time.advance(5000ms); };
  proposing.promise();
  EXPECT_EQ(proposing.ran, 1u);
  EXPECT_EQ(proposing.count(net::message::agree_accept), 0u);
  proposing.expect_ended_at_the_deadline(false);
}

TEST(CallDeadline, AOneRoundChangeThatRunsPastItIsNotSent) {
  Proposing proposing(5000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  for (const size_t i : {3u, 4u}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  ASSERT_TRUE(proposing.out->committed) << proposing.out->why;
  proposing.on_change = [&] { proposing.time.advance(5000ms); };
  proposing.change(5000ms);
  EXPECT_EQ(proposing.ran, 2u);
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 3u) << "the change did not take the one round";
  EXPECT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.expect_ended_at_the_deadline(false);
}

namespace {

// A store that counts the loads that carry values, and answers every fetch with the interface's default.
struct CountingStore final : AcceptorStore {
  std::shared_ptr<MemoryStore> held;
  size_t loads = 0;
  explicit CountingStore(std::shared_ptr<MemoryStore> inner) : held(std::move(inner)) {}
  void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) override {
    if (values) ++loads;
    held->load(slot, names, every, values, std::move(done));
  }
  void keep(Slot slot, const Held& state, std::function<void(Kept)> done) override { held->keep(slot, state, std::move(done)); }
  bool ready() const override { return held->ready(); }
  void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) override { held->records(std::move(done)); }
};

// One node of a set of three, serving "counted" from a CountingStore holding `bytes` at ballot 1 for name 0.
struct Holding : Alone {
  const ReplicaSet set = ReplicaSet::of({node(1), node(2), node(3)}, 0);
  std::shared_ptr<CountingStore> counted;
  explicit Holding(size_t bytes, Agreement::Tuning tuning = patient()) : Alone(ReplicaSet::of({node(1), node(2), node(3)}, 0), true, tuning) {
    counted = std::make_shared<CountingStore>(std::make_shared<MemoryStore>(io.get_executor(), true));
    agreement.serve("counted", "counted", counted);
    put(*counted, Bytes(bytes, 'v'), reply("s1"));
  }
  // The piece of `space` at `offset`, asked by `from`, with its summary if `summaries`.
  FetchAnswer fetch(uint64_t offset, bool summaries = false, identity::NodeId from = node(2), const std::string& space = "counted") {
    std::optional<net::Message> answer;
    FetchMessage message{space, set, 0, numbered(0), Ballot{1, node(1), node(9)}, offset, table_fingerprint(1, set), {}, {}};
    message.summaries = summaries;
    const auto now =
        agreement.serve_request(from, net::Message{net::message::agree_fetch, encode(message), {}}, [&](net::Message told) { answer = std::move(told); });
    if (now) answer = std::move(*now);
    settle();
    EXPECT_TRUE(answer);
    return answer ? decode_fetch_answer(answer->payload) : FetchAnswer{};
  }
  // The summary `in` holds for name 0: the store's own, made when the value was kept (agreement.h, keep()).
  Bytes summary_in(AcceptorStore& in) {
    Bytes told;
    const std::array names{numbered(0)};
    in.load(0, names, false, false, [&](Held held) { told = held.states.front().summary; });
    settle();
    EXPECT_FALSE(told.empty());
    return told;
  }
  // `value` for name 0 at ballot 1 in `to`, with `summary`; once there, a merge write outside agreement: a new
  // value at the same ballot, told apart by its summary.
  void put(AcceptorStore& to, Bytes value, Bytes summary) {
    Held held;
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = Ballot{1, node(1), node(9)};
    state.value = std::move(value);
    state.has_value = true;
    state.summary = std::move(summary);
    held.names.push_back(numbered(0));
    held.states.push_back(std::move(state));
    bool kept = false;
    to.keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
    settle();
    EXPECT_TRUE(kept);
  }
};

// A store that answers every fetch with `part`, as a store answering a range of its own choosing would.
struct AnsweringStore final : AcceptorStore {
  std::shared_ptr<MemoryStore> held;
  AcceptorStore::Fetched part;
  boost::asio::any_io_executor executor;
  AnsweringStore(boost::asio::any_io_executor on, AcceptorStore::Fetched answer)
      : held(std::make_shared<MemoryStore>(on, true)), part(std::move(answer)), executor(std::move(on)) {}
  void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) override {
    held->load(slot, names, every, values, std::move(done));
  }
  void keep(Slot slot, const Held& state, std::function<void(Kept)> done) override { held->keep(slot, state, std::move(done)); }
  bool ready() const override { return held->ready(); }
  void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) override { held->records(std::move(done)); }
  void value(Slot, const Name&, const Ballot&, const std::optional<Bytes>&, uint64_t, uint64_t, std::function<void(std::optional<Fetched>)> done) override {
    boost::asio::post(executor, [done = std::move(done), answer = part] { done(answer); });
  }
};

// The bytes 0, 1, ... 250, 0, 1, ... from `from` for `count`: a part whose every byte says where it lies.
Bytes counting(uint64_t from, uint64_t count) {
  Bytes out(count);
  for (uint64_t at = 0; at < count; ++at) out[at] = static_cast<uint8_t>((from + at) % 251);
  return out;
}

// Every node of the set publishes summaries_advert for `space`.
Agreement::Adverts summaries_published(const std::string& space) {
  return [space](const std::string& key) {
    std::vector<std::pair<identity::NodeId, net::Bytes>> out;
    if (key == Agreement::summaries_advert(space))
      for (const auto& each : {node(2), node(3), node(4)}) out.emplace_back(each, net::Bytes{1});
    return out;
  };
}

}  // namespace

// A fetch is answered in pieces; a store answering whole is asked once for them all, not once a piece, so
// a value of n pieces is not copied n times (the 64 MiB stall's retry, 2026-12-15).
TEST(FetchPieces, AFetchOfManyPiecesLoadsTheStoreOnce) {
  Holding holding(3 * max_piece + 5);
  uint64_t offset = 0;
  for (size_t piece = 0; piece < 4; ++piece) {
    const auto answer = holding.fetch(offset);
    ASSERT_FALSE(answer.refused) << answer.refused->why;
    ASSERT_TRUE(answer.held);
    EXPECT_EQ(answer.offset, offset);
    EXPECT_EQ(answer.total, 3 * max_piece + 5);
    offset += answer.piece.size();
  }
  EXPECT_EQ(offset, 3 * max_piece + 5);
  EXPECT_EQ(holding.counted->loads, 1u);
}

// What is kept for a fetch's next pieces is let go with its last: a fetch begun again loads again.
TEST(FetchPieces, TheKeptValueIsLetGoAtTheLastPiece) {
  Holding holding(max_piece + 5);
  EXPECT_EQ(holding.fetch(0).piece.size(), max_piece);
  EXPECT_EQ(holding.fetch(max_piece).piece.size(), 5u);
  EXPECT_EQ(holding.counted->loads, 1u);
  EXPECT_EQ(holding.fetch(0).piece.size(), max_piece);
  EXPECT_EQ(holding.counted->loads, 2u) << "nothing was kept past the last piece";
}

// A proposer that moves to another holder, or gives up, asks no more: what was kept for it is let go once it
// has not asked for fetch_keep.
TEST(FetchPieces, TheKeptValueIsLetGoWhenTheFetchStopsAsking) {
  Holding holding(2 * max_piece);
  const auto armed = holding.waiting.size();
  EXPECT_EQ(holding.fetch(0).piece.size(), max_piece);
  ASSERT_EQ(holding.waiting.size(), armed + 1);
  EXPECT_EQ(holding.waiting.back().after, Agreement::Tuning{}.fetch_keep);
  holding.time.advance(Agreement::Tuning{}.fetch_keep);
  holding.wake();
  EXPECT_EQ(holding.fetch(max_piece).piece.size(), max_piece);
  EXPECT_EQ(holding.counted->loads, 2u) << "the kept value was let go when the fetch stopped asking";
}

// A fetch that keeps asking keeps its part: the idle clock runs from its last piece, not its first.
TEST(FetchPieces, AFetchStillAskingKeepsItsPart) {
  Holding holding(3 * max_piece);
  const auto keep = Agreement::Tuning{}.fetch_keep;
  const auto armed = holding.waiting.size();
  EXPECT_EQ(holding.fetch(0).piece.size(), max_piece);
  ASSERT_EQ(holding.waiting.size(), armed + 1);
  holding.time.advance(keep - 400ms);
  EXPECT_EQ(holding.fetch(max_piece).piece.size(), max_piece);
  holding.time.advance(400ms);
  holding.wake();
  ASSERT_EQ(holding.waiting.size(), armed + 1) << "asked within fetch_keep, the part waits again";
  EXPECT_EQ(holding.waiting.back().after, keep - 400ms) << "for what is left of fetch_keep since its last piece";
  EXPECT_EQ(holding.fetch(2 * max_piece).piece.size(), max_piece);
  EXPECT_EQ(holding.counted->loads, 1u);
}

// A fetch keep of zero keeps nothing: each piece asks the store, and nothing waits to let a part go.
TEST(FetchPieces, AFetchKeepOfZeroKeepsNothing) {
  auto tuning = Alone::patient();
  tuning.fetch_keep = 0ms;
  Holding holding(2 * max_piece, tuning);
  const auto armed = holding.waiting.size();
  EXPECT_EQ(holding.fetch(0).piece.size(), max_piece);
  EXPECT_EQ(holding.fetch(max_piece).piece.size(), max_piece);
  EXPECT_EQ(holding.counted->loads, 2u);
  EXPECT_EQ(holding.waiting.size(), armed);
}

TEST(FetchPieces, AFetchKeepBelowZeroIsRefused) {
  auto tuning = Alone::patient();
  tuning.fetch_keep = -1ms;
  EXPECT_THROW({ Alone alone(ReplicaSet::of({node(1), node(2), node(3)}, 0), true, tuning); }, std::invalid_argument);
}

// What a space keeps for fetches is bounded (the coordinating session's condition 2, 2026-12-15): a fetch whose
// part would pass fetch_keep_bytes keeps nothing and loads again per piece; it never holds more.
TEST(FetchPieces, WhatASpaceKeepsIsBounded) {
  struct Case {
    uint64_t budget;
    size_t loads;
  };
  for (const auto& [budget, loads] : {Case{max_value, 2}, Case{2 * max_piece, 3}, Case{0, 4}}) {
    auto tuning = Alone::patient();
    tuning.fetch_keep_bytes = budget;
    Holding holding(2 * max_piece, tuning);
    for (const uint64_t offset : {uint64_t{0}, max_piece})
      for (const auto& from : {node(2), node(3)}) {
        const auto answer = holding.fetch(offset, false, from);
        ASSERT_FALSE(answer.refused) << answer.refused->why;
        EXPECT_EQ(answer.piece, Bytes(max_piece, 'v'));
      }
    EXPECT_EQ(holding.counted->loads, loads) << "a budget of " << budget;
  }
}

// A store may answer a part of its own choosing; a part that does not hold the piece asked is refused.
TEST(FetchPieces, AStoreAnsweringAPartWithoutThePieceIsRefused) {
  Holding holding(1);
  const auto late = std::make_shared<AnsweringStore>(holding.io.get_executor(), AcceptorStore::Fetched{counting(5, 10), false, 5, 2 * max_piece});
  const auto short_part = std::make_shared<AnsweringStore>(holding.io.get_executor(), AcceptorStore::Fetched{counting(0, 10), false, 0, 2 * max_piece});
  holding.agreement.serve("late", "late", late);
  holding.agreement.serve("short", "short", short_part);
  for (const std::string space : {"late", "short"}) {
    const auto answer = holding.fetch(0, false, node(2), space);
    ASSERT_TRUE(answer.refused) << space;
    EXPECT_NE(answer.refused->why.find("does not hold the piece"), std::string::npos) << answer.refused->why;
  }
}

// A part that holds the piece serves it from where it lies in the part.
TEST(FetchPieces, APartHoldingThePieceServesItFromWhereItLies) {
  Holding holding(1);
  const auto store = std::make_shared<AnsweringStore>(holding.io.get_executor(), AcceptorStore::Fetched{counting(10, 2 * max_piece), false, 10, 3 * max_piece});
  holding.agreement.serve("part", "part", store);
  const auto answer = holding.fetch(20, false, node(2), "part");
  ASSERT_FALSE(answer.refused) << answer.refused->why;
  EXPECT_EQ(answer.offset, 20u);
  EXPECT_EQ(answer.total, 3 * max_piece);
  EXPECT_EQ(answer.piece, counting(20, max_piece));
}

// Each piece carries the summary of the version it is from when the fetch asks, whether loaded or kept
// (the coordinating session's condition 1, 2026-12-15), and none when it does not.
TEST(FetchPieces, EveryPieceTellsItsVersionsSummaryWhenAsked) {
  Holding holding(2 * max_piece + 5);
  const auto held = holding.summary_in(*holding.counted);
  for (const uint64_t offset : {uint64_t{0}, max_piece, 2 * max_piece}) EXPECT_EQ(holding.fetch(offset, true).summary, held) << offset;
  EXPECT_EQ(holding.counted->loads, 1u);
  for (const uint64_t offset : {uint64_t{0}, max_piece}) EXPECT_FALSE(holding.fetch(offset).summary) << offset;
}

// A merge write mid-fetch leaves what is kept as it was: the fetch's every piece is of the one version it began.
TEST(FetchPieces, AKeptPartIsOfOneVersionThoughTheStoreChanges) {
  Holding holding(2 * max_piece);
  const auto began = holding.summary_in(*holding.counted);
  EXPECT_EQ(holding.fetch(0, true).piece, Bytes(max_piece, 'v'));
  holding.put(*holding.counted, Bytes(2 * max_piece, 'w'), reply("s2"));
  ASSERT_NE(holding.summary_in(*holding.counted), began) << "the merge write changed the store's summary";
  const auto answer = holding.fetch(max_piece, true);
  EXPECT_EQ(answer.piece, Bytes(max_piece, 'v'));
  EXPECT_EQ(answer.summary, began);
}

// A store answering a range reads the version there now: after a merge write, the next piece is of the new
// version, and says so.
TEST(FetchPieces, ARangedStoresPieceTellsTheVersionItIsFrom) {
  Holding holding(1);
  holding.put(*holding.store, Bytes(2 * max_piece, 'v'), reply("s1"));
  const auto first = holding.summary_in(*holding.store);
  EXPECT_EQ(holding.fetch(0, true, node(2), "alone").summary, first);
  holding.put(*holding.store, Bytes(2 * max_piece, 'w'), reply("s2"));
  const auto now = holding.summary_in(*holding.store);
  ASSERT_NE(now, first);
  const auto answer = holding.fetch(max_piece, true, node(2), "alone");
  EXPECT_EQ(answer.piece, Bytes(max_piece, 'w'));
  EXPECT_EQ(answer.summary, now);
}

// A piece of another version than the fetch's first (a merge write outside agreement mid-fetch) starts the
// fetch again from the first piece at the same holder: no value joins pieces of two versions.
TEST(FetchPieces, APieceOfAnotherVersionStartsTheFetchAgain) {
  Proposing proposing(20000ms, summaries_published("alone"));
  NameState held;
  held.accepted = held.changed_at = Ballot{1, node(1), node(9)};
  held.has_value = true;
  held.summary = reply("s1");
  proposing.promise(held);
  const auto total = max_piece + 1;
  const auto asked = [&] {
    EXPECT_EQ(proposing.asked.back().type, net::message::agree_fetch);
    return decode_fetch(proposing.asked.back().payload);
  };
  const auto answer = [&](uint64_t offset, Bytes piece, std::string_view summary) {
    proposing.answer(proposing.asked.size() - 1, encode(FetchAnswer{{}, true, total, offset, std::move(piece), false, reply(summary)}));
  };
  ASSERT_TRUE(asked().summaries) << "its holder publishes summaries";
  ASSERT_EQ(asked().offset, 0u);
  const auto holder = proposing.asked.back().to;
  answer(0, Bytes(max_piece, 'a'), "s1");
  ASSERT_EQ(asked().offset, max_piece);
  answer(max_piece, Bytes(1, 'b'), "s2");
  EXPECT_EQ(proposing.ran, 0u) << "no value joins pieces of two versions";
  EXPECT_EQ(asked().offset, 0u) << "the fetch begins again";
  EXPECT_EQ(proposing.asked.back().to, holder);
  answer(0, Bytes(max_piece, 'b'), "s2");
  answer(max_piece, Bytes(1, 'b'), "s2");
  ASSERT_EQ(proposing.ran, 1u);
  ASSERT_EQ(proposing.seen.size(), 1u);
  EXPECT_EQ(proposing.seen[0], Bytes(total, 'b'));
}

// A holder that does not publish summaries (a 0.15 node) is not asked for them, and its pieces join as before.
TEST(FetchPieces, SummariesAreAskedOnlyOfAHolderThatPublishesThem) {
  Proposing proposing(20000ms);
  NameState held;
  held.accepted = held.changed_at = Ballot{1, node(1), node(9)};
  held.has_value = true;
  held.summary = reply("s1");
  proposing.promise(held);
  ASSERT_EQ(proposing.asked.back().type, net::message::agree_fetch);
  EXPECT_FALSE(decode_fetch(proposing.asked.back().payload).summaries);
  proposing.answer(proposing.asked.size() - 1, encode(FetchAnswer{{}, true, 1, 0, reply("x")}));
  ASSERT_EQ(proposing.ran, 1u);
  EXPECT_EQ(proposing.seen.at(0), reply("x"));
}

namespace {

// The holder of "alone" as node 2 of the set Proposing changes on: whole (asked through a CountingStore, which
// answers every fetch whole) or ranged (its MemoryStore), charging a ledger of `capacity` when that is not 0.
struct Holder {
  const ReplicaSet set = ReplicaSet::of({node(2), node(3), node(4)}, 0);
  boost::asio::io_context io;
  test::SteppedTime time;
  std::vector<Alone::Waiting> waiting;
  std::shared_ptr<MemoryStore> store = std::make_shared<MemoryStore>(io.get_executor(), true);
  std::shared_ptr<CountingStore> counted = std::make_shared<CountingStore>(store);
  std::optional<sched::RetainedMemoryLedger> memory;
  std::optional<Agreement> agreement;
  const uint64_t size;
  uint8_t version = 0;

  Holder(bool whole, uint64_t bytes, Agreement::Tuning tuning, uint64_t capacity) : size(bytes) {
    if (capacity > 0) memory.emplace(capacity, 1, 0, 0, 1, &time);
    agreement.emplace(
        io.get_executor(), node(2), node(9), Agreement::Table{1, set},
        [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
           std::function<void(std::optional<net::Bytes>, Unanswered)>) { return contract::Cancel([] {}); },
        [](const identity::NodeId&, const std::string&) { return true; }, &time,
        [this](std::chrono::milliseconds after, std::function<void()> task) {
          waiting.push_back({after, std::move(task)});
          return contract::Cancel([] {});
        },
        Agreement::Publish{}, Agreement::Adverts{}, tuning, Agreement::Unknown{}, memory ? &*memory : nullptr);
    agreement->serve("alone", "alone", whole ? std::static_pointer_cast<AcceptorStore>(counted) : store);
    write();
  }
  void settle() {
    io.restart();
    io.poll();
  }
  // A new version of name 0 at ballot 1, `size` bytes each 'a' plus its number, and its summary: a merge write
  // outside agreement.
  void write() {
    const auto mark = static_cast<char>('a' + version++);
    Held held;
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = Ballot{1, node(1), node(9)};
    state.value = Bytes(size, static_cast<uint8_t>(mark));
    state.has_value = true;
    state.summary = reply(std::string(1, mark));
    held.names.push_back(numbered(0));
    held.states.push_back(std::move(state));
    bool kept = false;
    store->keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
    settle();
    EXPECT_TRUE(kept);
  }
  // What node 3 is told for `payload`, once it is told.
  std::shared_ptr<std::optional<net::Message>> serve(const net::Bytes& payload) {
    auto told = std::make_shared<std::optional<net::Message>>();
    const auto now = agreement->serve_request(node(3), net::Message{net::message::agree_fetch, payload, {}}, [told](net::Message m) { *told = std::move(m); });
    if (now) *told = std::move(*now);
    settle();
    return told;
  }
  // A fetch of name 0's piece at `offset` asking summaries; begun again, told `total`, with `wait` left, when
  // `total` is not 0.
  net::Bytes fetch(uint64_t offset, uint64_t total = 0, std::chrono::milliseconds wait = 0ms) const {
    FetchMessage message{"alone", set, 0, numbered(0), Ballot{1, node(1), node(9)}, offset, table_fingerprint(1, set), {}, {}};
    message.summaries = true;
    if (total > 0) message.restart = FetchMessage::Restart{total, static_cast<uint64_t>(wait.count())};
    return encode(message);
  }
  // Every wait of `after` is over.
  void fire(std::chrono::milliseconds after) {
    time.advance(after);
    std::vector<Alone::Waiting> due;
    std::vector<Alone::Waiting> later;
    for (auto& each : waiting) (each.after == after ? due : later).push_back(std::move(each));
    waiting = std::move(later);
    for (auto& each : due) each.task();
    settle();
  }
  // What the ledger holds for kept fetches.
  uint64_t charged() const {
    const auto owners = memory->stats().owner_bytes;
    const auto at = owners.find(sched::MemoryOwner::fetch_kept);
    return at == owners.end() ? 0 : at->second;
  }
};

// The piece a told answer carries.
FetchAnswer piece_in(const std::shared_ptr<std::optional<net::Message>>& told) {
  EXPECT_TRUE(*told);
  return *told ? decode_fetch_answer((*told)->payload) : FetchAnswer{};
}

// Carries every fetch `proposing` asks to `holder`, as from node 3, with a merge write before each, until it asks
// no more or a bound passes: how many fetches began at the first piece.
size_t carry(Proposing& proposing, Holder& holder) {
  size_t begun = 0;
  for (size_t carried = 0; carried < 32; ++carried) {
    const auto at = std::find_if(proposing.asked.rbegin(), proposing.asked.rend(),
                                 [](const Alone::Asked& each) { return each.type == net::message::agree_fetch && each.done; });
    if (at == proposing.asked.rend()) break;
    const auto i = static_cast<size_t>(std::distance(at, proposing.asked.rend())) - 1;
    if (decode_fetch(proposing.asked[i].payload).offset == 0) ++begun;
    holder.write();
    const auto told = holder.serve(proposing.asked[i].payload);
    if (!*told) break;
    proposing.answer(i, (*told)->payload);
  }
  return begun;
}

// Name 0 held at ballot 1, as the promises tell it.
NameState held_at_one() {
  NameState held;
  held.accepted = held.changed_at = Ballot{1, node(1), node(9)};
  held.has_value = true;
  held.summary = reply("a");
  return held;
}

// The fetch ended with `size` bytes of one version, and the change commits.
void expect_one_version_committed(Proposing& proposing, uint64_t size) {
  ASSERT_EQ(proposing.ran, 1u) << "the fetch never ended";
  const auto& value = proposing.seen.at(0);
  ASSERT_TRUE(value);
  ASSERT_EQ(value->size(), size);
  EXPECT_TRUE(std::all_of(value->begin(), value->end(), [&](uint8_t each) { return each == value->front(); })) << "a value of two versions";
  std::vector<size_t> accepts;
  for (size_t i = 0; i < proposing.asked.size(); ++i)
    if (proposing.asked[i].type == net::message::agree_accept && proposing.asked[i].done) accepts.push_back(i);
  ASSERT_EQ(accepts.size(), 3u);
  for (const size_t i : {accepts[0], accepts[1]}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  EXPECT_TRUE(proposing.out->committed) << proposing.out->why;
}

Agreement::Tuning keeping(uint64_t bytes) {
  auto out = Alone::patient();
  out.fetch_keep_bytes = bytes;
  return out;
}

}  // namespace

// A ranged store written outside agreement before every piece: the fetch begun again is answered from one load
// of one version, so the change commits within two beginnings (the coordinating session's condition 2(i) on
// option A, 2026-12-15).
TEST(FetchRestart, ARangedStoreWrittenBeforeEveryPieceCommitsWithinTwoBeginnings) {
  Proposing proposing(60000ms, summaries_published("alone"));
  Holder holder(false, 2 * max_piece + 5, Alone::patient(), 64u << 20);
  proposing.promise(held_at_one());
  EXPECT_LE(carry(proposing, holder), 2u);
  expect_one_version_committed(proposing, holder.size);
}

// 2(ii): a store answering whole, written before every piece, its value over what fetch_keep_bytes leaves.
TEST(FetchRestart, AWholeStoreOverWhatIsLeftToKeepCommitsWithinTwoBeginnings) {
  Proposing proposing(60000ms, summaries_published("alone"));
  Holder holder(true, 2 * max_piece + 5, keeping(max_piece), 64u << 20);
  proposing.promise(held_at_one());
  EXPECT_LE(carry(proposing, holder), 2u);
  expect_one_version_committed(proposing, holder.size);
}

// 2(iii): a value past all the ledger may ever hold for a kept fetch is refused at once, saying so, and loads nothing.
TEST(FetchRestart, AValueOverTheLedgersWholeCapacityIsRefusedAtOnce) {
  Holder holder(true, 4 * max_piece, keeping(max_piece), 2 * max_piece);
  const auto answer = piece_in(holder.serve(holder.fetch(0, 4 * max_piece, 5000ms)));
  ASSERT_TRUE(answer.refused) << "not refused at once";
  EXPECT_NE(answer.refused->why.find("retained-memory ledger"), std::string::npos) << answer.refused->why;
  EXPECT_EQ(holder.counted->loads, 0u);
}

// 2(iv): a wait for room ends at the fetch's deadline, saying it was waiting for memory, and loads nothing.
TEST(FetchRestart, AWaitForMemoryEndsAtTheFetchsDeadlineSayingSo) {
  Holder holder(true, 4 * max_piece, keeping(max_piece), 8 * max_piece);
  const auto taken = holder.memory->try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::deferred_reply, 6 * max_piece);
  ASSERT_TRUE(taken);
  const auto told = holder.serve(holder.fetch(0, 4 * max_piece, 5000ms));
  EXPECT_FALSE(*told) << "it waits for room";
  holder.fire(5000ms);
  const auto answer = piece_in(told);
  ASSERT_TRUE(answer.refused);
  EXPECT_NE(answer.refused->why.find("waited for retained memory"), std::string::npos) << answer.refused->why;
  EXPECT_EQ(holder.counted->loads, 0u);
  EXPECT_EQ(holder.charged(), 0u);
}

// Room made before the deadline ends the wait with the piece, the copy charged.
TEST(FetchRestart, AWaitForMemoryEndsWhenRoomIsMade) {
  Holder holder(true, 4 * max_piece, keeping(max_piece), 8 * max_piece);
  auto taken = holder.memory->try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::deferred_reply, 6 * max_piece);
  ASSERT_TRUE(taken);
  const auto told = holder.serve(holder.fetch(0, 4 * max_piece, 5000ms));
  EXPECT_FALSE(*told);
  taken->reset();
  holder.settle();
  const auto answer = piece_in(told);
  ASSERT_FALSE(answer.refused) << answer.refused->why;
  EXPECT_EQ(answer.piece, Bytes(max_piece, 'a'));
  EXPECT_EQ(holder.charged(), 3 * max_piece);
}

// A wait ended by room keeps nothing of the fetch's answer for the rest of its deadline, which may be long (0.16.0).
TEST(FetchRestart, AWaitEndedByRoomKeepsNothingOfItsAnswerTillTheDeadline) {
  Holder holder(true, 4 * max_piece, keeping(max_piece), 8 * max_piece);
  auto taken = holder.memory->try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::deferred_reply, 6 * max_piece);
  ASSERT_TRUE(taken);
  const auto told = holder.serve(holder.fetch(0, 4 * max_piece, 5000ms));
  EXPECT_FALSE(*told);
  taken->reset();
  holder.settle();
  ASSERT_TRUE(*told);
  ASSERT_FALSE(holder.waiting.empty()) << "the deadline's wait is still pending";
  EXPECT_EQ(told.use_count(), 1) << "the fetch's answer is still held by its deadline's wait";
}

// 2(v): the copy kept for a fetch begun again is charged for what is past fetch_keep_bytes, answers the fetch's
// every later piece from its one load, and gives its bytes back to the ledger at the last.
TEST(FetchRestart, TheKeptCopyIsChargedPastTheBudgetAndGivenBackAtTheLastPiece) {
  Holder holder(true, 4 * max_piece, keeping(max_piece), 64u << 20);
  const auto first = piece_in(holder.serve(holder.fetch(0, 4 * max_piece, 5000ms)));
  ASSERT_FALSE(first.refused) << first.refused->why;
  EXPECT_EQ(holder.charged(), 3 * max_piece);
  holder.write();
  for (const uint64_t offset : {max_piece, 2 * max_piece, 3 * max_piece}) {
    const auto answer = piece_in(holder.serve(holder.fetch(offset)));
    ASSERT_FALSE(answer.refused) << answer.refused->why;
    EXPECT_EQ(answer.piece, Bytes(max_piece, 'a')) << offset;
    EXPECT_EQ(answer.summary, first.summary) << offset;
  }
  EXPECT_EQ(holder.counted->loads, 1u);
  EXPECT_EQ(holder.charged(), 0u);
}

// And at its idle bound, for a fetch that stops asking.
TEST(FetchRestart, TheKeptCopyIsGivenBackWhenItsFetchGoesIdle) {
  const auto tuning = keeping(max_piece);
  Holder holder(true, 4 * max_piece, tuning, 64u << 20);
  ASSERT_FALSE(piece_in(holder.serve(holder.fetch(0, 4 * max_piece, 5000ms))).refused);
  EXPECT_EQ(holder.charged(), 3 * max_piece);
  holder.fire(tuning.fetch_keep);
  EXPECT_EQ(holder.charged(), 0u);
}

// The accepts already sent may have been taken, so the outcome is unknown.
TEST(CallDeadline, AnAcceptAskedForWholePastItIsNotSentAgain) {
  Proposing proposing(5000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.time.advance(5000ms);
  proposing.answer(3, encode(AcceptAnswer{{}, {0}}));
  EXPECT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.expect_ended_at_the_deadline(true);
}

// The done guarantee's proposer half (section 6): once done is told, nothing of the change is sent again,
// whatever answers come late. A retry here would carry c1 above a later change's ballot. Break: an accept's answer
// acted on after done (its handler's done and deadline stops removed together; either alone stops it), the
// acceptor asking for the names whole answered first. The two stops are one break, as no path separates them, and
// both stay: neither is to be simplified away for the other covering it.
TEST(CallDeadline, NothingOfAChangeIsSentAfterItsDone) {
  Proposing proposing(5000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.time.advance(5000ms);
  proposing.refuse(3, false);
  while (!proposing.out && !proposing.waiting.empty()) proposing.wake();
  proposing.expect_ended_at_the_deadline(true);
  const auto sent = proposing.asked.size();
  proposing.answer(5, encode(AcceptAnswer{{}, {0}}));
  proposing.answer(4, encode(AcceptAnswer{Refusal{"promised above", ballot(9, 2, 12), {}, {}}, {}}));
  while (!proposing.waiting.empty()) proposing.wake();
  EXPECT_EQ(proposing.asked.size(), sent) << "a message of the change was sent after its done";
}

// The fast path's half (section 6, ruling 7c): a reservation leaves the table when used and comes back only
// on a known commit, so after a one-round change told unknown the next change prepares again.
TEST(CallDeadline, AReservationUsedByAChangeToldUnknownIsNotUsedAgain) {
  Proposing proposing(5000ms);
  proposing.promise();
  for (const size_t i : {3u, 4u}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  ASSERT_TRUE(proposing.out->committed) << proposing.out->why;
  proposing.change(5000ms);
  ASSERT_EQ(proposing.count(net::message::agree_prepare), 3u) << "the second change takes the one round";
  ASSERT_EQ(proposing.count(net::message::agree_accept), 6u);
  proposing.time.advance(5000ms);
  proposing.refuse(6, false);
  while (!proposing.out && !proposing.waiting.empty()) proposing.wake();
  proposing.expect_ended_at_the_deadline(true);
  proposing.change(5000ms);
  EXPECT_EQ(proposing.count(net::message::agree_prepare), 6u) << "the reservation the unknown change used was used again";
  EXPECT_EQ(proposing.count(net::message::agree_accept), 6u);
}

// An answer already on its way costs nothing: one that completes a majority is told as it is.
TEST(CallDeadline, AnAcceptTakenInTimeButHeardPastItStillCounts) {
  Proposing proposing(5000ms);
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  proposing.time.advance(5000ms);
  for (const size_t i : {3u, 4u}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  EXPECT_TRUE(proposing.out->committed) << proposing.out->why;
}

// A recovery asks nobody for anything until every promise given before the restart is past counting,
// however early its timer fires.
TEST(PromiseLife, ARecoveryReadsNothingUntilItIsPast) {
  static_assert(recovery_wait > promise_life);
  Alone alone(ReplicaSet::of({node(1), node(2), node(3)}, 0), false);
  alone.agreement.recover("alone", 60000ms, alone.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {}, [](Outcome) {});
  alone.settle();
  ASSERT_FALSE(alone.waiting.empty());
  EXPECT_EQ(alone.waiting.back().after, recovery_wait);
  alone.time.advance(recovery_wait - 1ms);
  alone.wake();
  EXPECT_TRUE(alone.asked.empty());
  ASSERT_FALSE(alone.waiting.empty());
  EXPECT_EQ(alone.waiting.back().after, 1ms);
  alone.time.advance(1ms);
  alone.wake();
  ASSERT_EQ(alone.asked.size(), 1u);
  EXPECT_EQ(alone.asked[0].type, net::message::agree_names);
}

// A change that ends before its deadline takes back the wait it booked for it (0.16.0, the
// coordinating session's ruling): nothing it held stays booked once it has told its outcome.
TEST(CancelledWaits, AChangeEndedEarlyTakesBackItsDeadline) {
  Proposing proposing(5000ms);
  ASSERT_FALSE(proposing.live().empty());
  proposing.promise();
  ASSERT_EQ(proposing.count(net::message::agree_accept), 3u);
  for (const size_t i : {3u, 4u}) proposing.answer(i, encode(AcceptAnswer{}));
  ASSERT_TRUE(proposing.out);
  ASSERT_TRUE(proposing.out->committed) << proposing.out->why;
  for (const auto& each : proposing.waiting) EXPECT_FALSE(each.after == 5000ms && !*each.cancelled) << "the change's deadline is still booked";
}

// An agreement destroyed takes back every wait it booked: a change's deadline, a retry and a sweep
// (0.16.0, the coordinating session's ruling), so nothing of it is left on the schedule.
TEST(CancelledWaits, AnAgreementDestroyedTakesBackEveryWait) {
  auto proposing = std::make_unique<Proposing>(5000ms);
  const auto live = proposing->live();
  ASSERT_FALSE(live.empty());
  proposing.reset();
  for (const auto& each : live) EXPECT_TRUE(*each) << "a wait outlived its agreement";
}

// An agreement that can go while its io context and its schedule stay: the schedule keeps every task, a
// cancelled one too, so a fire already on its way when the cancel came can be played (0.16.0).
struct Ending {
  // The caller's executor, apart from the agreement's, so the agreement's may go first.
  boost::asio::io_context answers;
  std::unique_ptr<boost::asio::io_context> context = std::make_unique<boost::asio::io_context>();
  boost::asio::io_context& io = *context;
  test::SteppedTime time;
  std::vector<Alone::Asked> asked;
  std::vector<Alone::Waiting> waiting;
  std::shared_ptr<MemoryStore> store = std::make_shared<MemoryStore>(io.get_executor(), true);
  std::optional<Outcome> out;
  std::unique_ptr<Agreement> agreement{new Agreement(
      io.get_executor(), node(1), node(9), Agreement::Table{1, ReplicaSet::of({node(2), node(3), node(4)}, 0)},
      [this](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, std::chrono::milliseconds,
             net::Progress, sched::WorkClass, std::function<void(std::optional<net::Bytes>, Unanswered)> done) {
        asked.push_back({to, type, std::move(payload), deadline, std::move(done)});
        return contract::Cancel([] {});
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time,
      [this](std::chrono::milliseconds after, std::function<void()> task) {
        waiting.push_back({after, std::move(task)});
        return contract::Cancel([cancelled = waiting.back().cancelled] { *cancelled = true; });
      },
      {}, {}, Alone::patient())};

  // A change waiting on promises that never come, its deadline booked.
  Ending() {
    agreement->serve("alone", "alone", store);
    agreement->change(
        "alone", 0, {numbered(0)}, {node(2), node(3), node(4)}, 0, [](std::span<const std::optional<Bytes>>) { return Changed{{reply("v")}, {}}; }, {}, 5000ms,
        answers.get_executor(), [this](Outcome outcome) { out = std::move(outcome); });
    settle();
  }
  ~Ending() {
    agreement.reset();
    for (auto& each : asked) each.done = {};
  }
  // Handlers run until none is left; how many ran.
  size_t settle() {
    size_t ran = 0;
    for (auto* each : {&io, &answers}) {
      each->restart();
      ran += each->poll();
    }
    return ran;
  }
  // The booked waits fire, each as a schedule that let it go on its way would: a cancelled one too.
  void fire_all() {
    auto now = std::move(waiting);
    waiting.clear();
    for (auto& each : now)
      if (each.task) std::exchange(each.task, {})();
    waiting.insert(waiting.begin(), std::make_move_iterator(now.begin()), std::make_move_iterator(now.end()));
  }
};

// The executor stopped first, then the agreement gone: the call waiting still ends, once the executor
// runs again, as stopped and never as its deadline passing (0.16.0). The waits are brought forward,
// posted to the executor, and run when it does.
TEST(CancelledWaits, AnEndWithItsExecutorStoppedStillEndsTheWaitingCall) {
  Ending e;
  ASSERT_FALSE(e.out);
  ASSERT_FALSE(e.waiting.empty());
  e.io.stop();
  e.agreement.reset();
  EXPECT_FALSE(e.out) << "ended inline, not posted";
  e.settle();
  ASSERT_TRUE(e.out);
  EXPECT_FALSE(e.out->committed);
  EXPECT_NE(e.out->why.find("stopping"), std::string::npos) << e.out->why;
  EXPECT_EQ(e.out->why.find("deadline"), std::string::npos) << e.out->why;
  for (const auto& each : e.waiting) EXPECT_TRUE(*each.cancelled) << "a wait stayed on the schedule";
}

// The executor stopped, the agreement gone, then the executor destroyed without running again: the call
// waiting still ends, as stopped, its run answering as it is let go with the task that held it (0.16.0).
// The network lets go of its calls first, as a node's does as it stops.
TEST(CancelledWaits, AnEndWhoseExecutorNeverRunsAgainStillEndsTheWaitingCall) {
  Ending e;
  ASSERT_FALSE(e.out);
  e.io.stop();
  e.agreement.reset();
  e.asked.clear();
  e.context.reset();
  EXPECT_FALSE(e.out) << "answered inline, not posted";
  e.answers.restart();
  e.answers.poll();
  ASSERT_TRUE(e.out) << "the call never ended";
  EXPECT_FALSE(e.out->committed);
  EXPECT_NE(e.out->why.find("stopping"), std::string::npos) << e.out->why;
  EXPECT_EQ(e.out->why.find("deadline"), std::string::npos) << e.out->why;
}

// At most once, the fire first: a wait whose own fire took it from the book is not brought forward
// again at the end (neither cancelled nor posted), and the end's posted tasks are only those still booked.
TEST(CancelledWaits, AWaitFiredBeforeTheEndIsNotBroughtForwardAgain) {
  Ending e;
  const auto fired = e.waiting.size();
  ASSERT_GT(fired, 0u);
  e.fire_all();
  e.agreement.reset();
  for (size_t i = 0; i < fired; ++i) EXPECT_FALSE(*e.waiting[i].cancelled) << "wait " << i << " was taken twice";
  e.settle();
  ASSERT_TRUE(e.out);
  EXPECT_NE(e.out->why.find("stopping"), std::string::npos) << e.out->why;
}

// At most once, the end first: a fire still on its way when the end took the wait finds nothing to run.
TEST(CancelledWaits, AFireArrivingAfterTheEndRunsNothing) {
  Ending e;
  ASSERT_FALSE(e.waiting.empty());
  e.agreement.reset();
  e.settle();
  ASSERT_TRUE(e.out);
  EXPECT_NE(e.out->why.find("stopping"), std::string::npos) << e.out->why;
  e.fire_all();
  EXPECT_EQ(e.settle(), 0u) << "a task ran twice";
}

Change appending(std::string_view text) {
  return [more = reply(text)](std::span<const std::optional<Bytes>> current) {
    auto value = current[0].value_or(Bytes{});
    value.insert(value.end(), more.begin(), more.end());
    return Changed{{value}, {}};
  };
}

// A promise lost with its acceptor's state is not counted by a proposer still collecting. The
// recovery reads a majority that has not heard of that proposer, so its ballot is lower; a change
// commits between the two, with the recovered node's vote; and one late promise then completes the
// proposer's majority, the forgotten one in it, with nobody in that majority to say what committed.
TEST(Recovery, APromiseForgottenInARestartIsNotCounted) {
  World world(49);
  NetworkFaults quick;
  quick.max_delay_ms = 1;
  Cluster cluster(world, 5, quick);
  constexpr size_t late = 0, writer = 1, other = 2, lost = 3, slow = 4;
  const auto name = numbered(0);
  // The slow proposer waits long for its promises.
  cluster.tuning_for = [](size_t i) {
    Agreement::Tuning out;
    if (i == slow) out.first_round = 30000ms;
    return out;
  };
  cluster.restart(slow);
  ASSERT_TRUE(changed(world, cluster, writer, name, appending("old")).committed);
  // Its ballots are far above the others', and nobody else has heard of them: a node has one
  // ballot counter for every slot, so any it is told of, wherever, raises its own everywhere.
  cut_off(cluster, slow);
  for (size_t i = 0; i < 50; ++i) {
    std::optional<Outcome> alone;
    cluster.agreement(slow).change(Cluster::space, 1, {numbered(1)}, cluster.genesis().nodes, Cluster::genesis_version, appending("v"), {}, 1ms,
                                   world.io.get_executor(), [&](Outcome outcome) { alone = std::move(outcome); });
    world.run_until([&] { return alone.has_value(); }, 100'000);
    ASSERT_TRUE(alone && !alone->committed);
  }
  cluster.unblock_all();

  // Its prepare reaches the node about to be lost, and waits on its way to the rest.
  for (const auto to : {late, writer, other}) cluster.hold(slow, to);
  std::optional<Outcome> slow_out;
  cluster.agreement(slow).change(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, appending("+slow"), {}, 300000ms,
                                 world.io.get_executor(), [&](Outcome outcome) { slow_out = std::move(outcome); });
  run_for(world, 20);
  const auto forgotten = held_by(world, cluster, lost, 0, name).promised;
  ASSERT_EQ(forgotten.node, cluster.id(slow));

  // It restarts without its state and recovers, with nobody telling it of that promise.
  cut_off(cluster, slow);
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into);
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_EQ((into.registers[{0, name}].first), reply("old"));
  ASSERT_LT(held_by(world, cluster, lost, 0, name).promised, forgotten);

  // A change commits on it and two others; the last never hears of it.
  cluster.block(writer, late);
  const auto wrote = changed(world, cluster, writer, name, appending("+writer"));
  ASSERT_TRUE(wrote.committed) << wrote.why;
  // Between the two: or the recovered node refuses the slow proposer's accept, and nothing is shown.
  ASSERT_LT(wrote.ballot, forgotten);

  // The slow proposer's prepare arrives at that last one first, then everywhere.
  cluster.unblock_all();
  cluster.release(slow, late);
  run_for(world, 20);
  for (const auto to : {writer, other}) cluster.release(slow, to);
  world.run_until([&] { return slow_out.has_value(); }, 20'000'000);
  ASSERT_TRUE(slow_out && slow_out->committed) << (slow_out ? slow_out->why : "unanswered");
  const auto read = changed(world, cluster, other, name, declining());
  ASSERT_EQ(read.values.size(), 1u) << read.why;
  EXPECT_EQ(read.values[0], reply("old+writer+slow"));
}

// A transfer whose prepare counted the lost node's promise, its accepts still on their way, in a slot
// nothing was ever written in. The promise was the slot's, not any name's, so no list of names tells of
// it. A write under a lower ballot, taken with the recovered node's vote, is not left behind by the
// move: it is refused, or the move carries it. With the mover in the old set, and only in the new.
TEST(Recovery, ATransferPreparedBeforeARestartLosesNoWrite) {
  constexpr size_t writer = 0, lost = 1;
  for (const size_t mover : {size_t{2}, size_t{3}}) {
    SCOPED_TRACE("moved by " + std::to_string(mover));
    World world(55);
    NetworkFaults quick;
    quick.max_delay_ms = 1;
    Cluster cluster(world, 6, quick, true, 3);
    const auto name = numbered(0);
    const auto to = cluster.ids({mover, mover + 1, mover + 2 > 5 ? size_t{4} : mover + 2});
    // The mover waits long for its accepts.
    cluster.tuning_for = [mover](size_t i) {
      Agreement::Tuning out;
      if (i == mover) out.first_round = 60000ms;
      return out;
    };
    cluster.restart(mover);
    cluster.hold(mover, writer);
    std::optional<Outcome> moved;
    cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, to, 1, 300000ms, world.io.get_executor(),
                                      [&](Outcome outcome) { moved = std::move(outcome); });
    const auto promised = [&](size_t at) {
      const auto slot = cluster.store(at).slot(0);
      return slot ? slot->promised : Ballot{};
    };
    ASSERT_TRUE(world.run_until([&] { return promised(lost) != Ballot{}; }, 100'000));
    const auto forgotten = promised(lost);
    cluster.hold(mover, lost);
    cluster.hold(mover, 2);
    run_for(world, 50);
    ASSERT_FALSE(moved);

    cluster.crash(lost);
    cluster.restart(lost, true, false);
    Recovered into;
    const auto out = recovered(world, cluster, lost, into);
    ASSERT_TRUE(out.committed) << out.why;

    // The writer has heard of no ballot: its first is below the mover's.
    const auto wrote = changed(world, cluster, writer, name, set_to(reply("written")));
    if (mover == 3) {
      ASSERT_TRUE(wrote.committed) << wrote.why;
      EXPECT_GT(wrote.ballot, forgotten);
    }
    cluster.release(mover, writer);
    cluster.release(mover, lost);
    cluster.release(mover, 2);
    ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 20'000'000));
    // Told it is committed, or that the new set serves the slot: the recovery may have finished it.
    ASSERT_TRUE(moved->committed || (moved->serving && moved->serving->version == 1)) << moved->why;
    if (!wrote.committed) continue;
    std::optional<Outcome> read;
    cluster.agreement(mover).change(Cluster::space, 0, {name}, to, 1, declining(), {}, 10000ms, world.io.get_executor(),
                                    [&](Outcome outcome) { read = std::move(outcome); });
    ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000));
    ASSERT_EQ(read->values.size(), 1u) << read->why;
    EXPECT_EQ(read->values[0], reply("written"));
  }
}

// A slot moved away on the lost node's vote, the one other member of its old set never told. Made ready
// with no record of the move, the node would serve the old set with that one, beside the new set.
TEST(Recovery, ASlotMovedOnTheLostNodesVoteStaysMoved) {
  constexpr size_t untold = 0, lost = 1, mover = 2;
  World world(56);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  cluster.block(mover, untold);
  std::optional<Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({2, 3, 4}), 1, 10000ms,
                                    world.io.get_executor(), [&](Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 4'000'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  run_for(world, 1000);
  cluster.unblock_all();
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into);
  ASSERT_TRUE(out.committed) << out.why;
  ASSERT_TRUE(cluster.store(lost).ready());
  cluster.block(untold, mover);
  const auto wrote = changed(world, cluster, untold, numbered(0), set_to(reply("beside it")));
  EXPECT_FALSE(wrote.committed);
  ASSERT_TRUE(wrote.serving) << wrote.why;
  EXPECT_EQ(wrote.serving->version, 1u);
}

// The stop order's row 9: a recovery whose record of a slot moved away was under way at the agreement's stop writes
// nothing to the store after it, so no store, nor a roster store's first-keep hook into the node, is reached once stop()
// has returned.
TEST(Recovery, ARecoveryStoppedInsideAMovedSlotsRecordKeepsNothingAfterTheStop) {
  constexpr size_t lost = 1, mover = 2;
  World world(57);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  std::optional<Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({2, 3, 4}), 1, 10000ms,
                                    world.io.get_executor(), [&](Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 4'000'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  run_for(world, 1000);
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  // Slot 0 is paged first, and its record names a set without this node: the record's load is the store's first.
  std::vector<std::function<void()>> held;
  cluster.store(lost).slow_load = [&](std::function<void()> give) { held.push_back(std::move(give)); };
  const auto keeps = cluster.store(lost).keeps();
  std::optional<Outcome> out;
  cluster.agreement(lost).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return !held.empty(); }, 20'000'000)) << "the moved slot's record was never loaded";
  ASSERT_EQ(held.size(), 1u);
  ASSERT_FALSE(out) << "told before the record was kept";
  cluster.agreement(lost).stop();
  auto give = std::move(held.front());
  held.clear();
  give();
  run_for(world, 5000);
  EXPECT_EQ(cluster.store(lost).keeps(), keeps) << "the store was written after the agreement's stop";
}

// The stop order's row 9: a recovery whose last slot's keep was in hand at the agreement's stop does not tell the store
// it is caught up after the stop, nor say it recovered: the keep's answer comes after stop() has returned.
TEST(Recovery, ARecoveryStoppedInsideItsLastKeepTellsTheStoreNothingAfterTheStop) {
  constexpr size_t lost = 1, mover = 2;
  constexpr Slot last = Cluster::slots - 1;
  World world(59);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  std::optional<Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, last, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({2, 3, 4}), 1, 10000ms,
                                    world.io.get_executor(), [&](Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 4'000'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  run_for(world, 1000);
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  ASSERT_FALSE(cluster.store(lost).ready());
  // The last slot's record names a set without this node: its keep is the recovery's last store call but one.
  auto& store = cluster.store(lost);
  std::vector<std::function<void()>> held;
  store.slow_keep = [&](std::function<void()> keep, net::Progress) {
    if (store.keeping != last) return keep();
    held.push_back(std::move(keep));
  };
  std::optional<Outcome> out;
  cluster.agreement(lost).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return !held.empty(); }, 20'000'000)) << "the last slot's record was never kept";
  ASSERT_EQ(held.size(), 1u);
  ASSERT_FALSE(out) << "told before the record was kept";
  cluster.agreement(lost).stop();
  auto keep = std::move(held.front());
  held.clear();
  keep();
  run_for(world, 5000);
  EXPECT_FALSE(store.ready()) << "the store was told it is caught up after the agreement's stop";
  if (out) {
    EXPECT_FALSE(out->committed) << "a stopped recovery said it recovered";
  }
}

// The stop order's row 9: a stop begun before the spaces are let go (here from inside the last keep, a port, which marks
// the agreement ending and leaves its spaces for the owner's stop from outside; across threads, the window between the
// stop's start and its swap) leaves a recovery finishing in it with its space still found: the store is told nothing,
// and the recovery does not say it recovered.
TEST(Recovery, ARecoveryEndingInsideItsLastKeepTellsTheStoreNothing) {
  constexpr size_t lost = 1, mover = 2;
  constexpr Slot last = Cluster::slots - 1;
  World world(59);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  std::optional<Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, last, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({2, 3, 4}), 1, 10000ms,
                                    world.io.get_executor(), [&](Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 4'000'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  run_for(world, 1000);
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  auto& store = cluster.store(lost);
  ASSERT_FALSE(store.ready());
  bool ended = false;
  store.slow_keep = [&](std::function<void()> keep, net::Progress) {
    if (store.keeping == last && !ended) {
      ended = true;
      cluster.agreement(lost).stop();
    }
    keep();
  };
  std::optional<Outcome> out;
  cluster.agreement(lost).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 20'000'000)) << "the recovery never answered";
  ASSERT_TRUE(ended) << "the last slot's record was never kept";
  EXPECT_FALSE(store.ready()) << "the store was told it is caught up after the agreement's stop began";
  EXPECT_FALSE(out->committed) << "a recovery ended by the stop said it recovered";
  EXPECT_EQ(out->why, "the node is stopping");
}

// A space no longer served when a recovery of it finishes (unserve() while its last keep was in hand) is not
// recovered, and says why: not a stop, the space is gone.
TEST(Recovery, ARecoveryWhoseSpaceIsUnservedInsideItsLastKeepDoesNotSayItRecovered) {
  constexpr size_t lost = 1, mover = 2;
  constexpr Slot last = Cluster::slots - 1;
  World world(59);
  Cluster cluster(world, 5, NetworkFaults{}, true, 3);
  std::optional<Outcome> moved;
  cluster.agreement(mover).transfer(Cluster::space, last, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({2, 3, 4}), 1, 10000ms,
                                    world.io.get_executor(), [&](Outcome outcome) { moved = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return moved.has_value(); }, 4'000'000));
  ASSERT_TRUE(moved->committed) << moved->why;
  run_for(world, 1000);
  cluster.crash(lost);
  cluster.restart(lost, true, false);
  auto& store = cluster.store(lost);
  ASSERT_FALSE(store.ready());
  std::vector<std::function<void()>> held;
  store.slow_keep = [&](std::function<void()> keep, net::Progress) {
    if (store.keeping != last) return keep();
    held.push_back(std::move(keep));
  };
  std::optional<Outcome> out;
  cluster.agreement(lost).recover(
      Cluster::space, 600000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
      [&](Outcome outcome) { out = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return !held.empty(); }, 20'000'000)) << "the last slot's record was never kept";
  ASSERT_EQ(held.size(), 1u);
  cluster.agreement(lost).unserve(Cluster::space);
  auto keep = std::move(held.front());
  held.clear();
  keep();
  ASSERT_TRUE(world.run_until([&] { return out.has_value(); }, 5'000'000)) << "the recovery never answered";
  EXPECT_FALSE(out->committed) << "a recovery of a space no longer served said it recovered";
  EXPECT_EQ(out->why, "its space is gone");
}

// A move out of this node's set that one acceptor took and its mover never finished: the slot cannot be
// caught up under the old set past that acceptor, so the recovery finishes the move, and keeps it.
TEST(Recovery, AMoveLeftUnfinishedIsFinished) {
  constexpr size_t took = 0, lost = 1, untold = 2, mover = 3;
  World world(61);
  NetworkFaults quick;
  quick.max_delay_ms = 1;
  Cluster cluster(world, 6, quick, true, 3);
  ASSERT_TRUE(changed(world, cluster, took, numbered(0), set_to(reply("v"))).committed);
  const auto to = cluster.ids({3, 4, 5});
  cluster.tuning_for = [](size_t i) {
    Agreement::Tuning out;
    if (i == mover) out.first_round = 60000ms;
    return out;
  };
  cluster.restart(mover);
  cluster.hold(mover, took);
  cluster.hold(mover, untold);
  cluster.agreement(mover).transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, to, 1, 300000ms, world.io.get_executor(),
                                    [](Outcome) {});
  const auto before = cluster.store(lost).slot(0);
  const auto promised = before ? before->promised : Ballot{};
  ASSERT_TRUE(world.run_until(
      [&] {
        const auto slot = cluster.store(lost).slot(0);
        return slot && slot->promised != promised;
      },
      100'000));
  // Its accept then reaches one node of the old set alone.
  cluster.hold(mover, lost);
  cluster.release(mover, took);
  ASSERT_TRUE(world.run_until(
      [&] {
        const auto slot = cluster.store(took).slot(0);
        return slot && slot->pending_from;
      },
      100'000));
  cluster.crash(mover);

  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(lost).ready());
  const auto record = cluster.store(lost).slot(0);
  ASSERT_TRUE(record && record->served);
  EXPECT_EQ(record->served->version, 1u);
  EXPECT_FALSE(record->pending_from);
  // What was written is where the slot went.
  std::optional<Outcome> read;
  cluster.agreement(4).change(Cluster::space, 0, {numbered(0)}, to, 1, declining(), {}, 10000ms, world.io.get_executor(),
                              [&](Outcome outcome) { read = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000));
  ASSERT_EQ(read->values.size(), 1u) << read->why;
  EXPECT_EQ(read->values[0], reply("v"));
}

// Named order 78's shape: a slot moved once, out of the genesis set, then again to a set without the lost node, that second
// move accepted by the old set and never finished, the one genesis member left out of the first move never told of it. Ends
// with the second mover crashed, its transfer gone with it, and the network whole again.
constexpr size_t order_78_untold = 0, order_78_lost = 1, order_78_first_mover = 2, order_78_second_mover = 3;

void leave_a_second_move_pending(World& world, Cluster& cluster) {
  constexpr size_t untold = order_78_untold, lost = order_78_lost, first_mover = order_78_first_mover, second_mover = order_78_second_mover;
  const auto moved_once = cluster.ids({1, 2, 3});
  const auto moved_twice = cluster.ids({3, 4, 5});
  // The first move, committed and settled with the untold member never reached.
  cluster.block(first_mover, untold);
  std::optional<Outcome> first;
  cluster.agreement(first_mover)
      .transfer(Cluster::space, 0, cluster.genesis().nodes, Cluster::genesis_version, moved_once, 1, 10000ms, world.io.get_executor(),
                [&](Outcome outcome) { first = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return first.has_value(); }, 4'000'000));
  ASSERT_TRUE(first->committed) << first->why;
  run_for(world, 1000);
  ASSERT_FALSE(cluster.store(untold).slot(0) && cluster.store(untold).slot(0)->served);
  // The second, its accepts taken by the old set and by its mover alone, the mover lost before it finishes.
  cluster.tuning_for = [](size_t i) {
    Agreement::Tuning out;
    if (i == order_78_second_mover) out.first_round = 60000ms;
    return out;
  };
  cluster.restart(second_mover);
  const auto before = cluster.store(first_mover).slot(0);
  const auto promised = before ? before->promised : Ballot{};
  cluster.agreement(second_mover).transfer(Cluster::space, 0, moved_once, 1, moved_twice, 2, 300000ms, world.io.get_executor(), [](Outcome) {});
  ASSERT_TRUE(world.run_until(
      [&] {
        const auto slot = cluster.store(first_mover).slot(0);
        return slot && slot->promised != promised;
      },
      100'000));
  cluster.hold(second_mover, 4);
  cluster.hold(second_mover, 5);
  const auto pending = [&](size_t at) {
    const auto slot = cluster.store(at).slot(0);
    return slot && slot->served && slot->served->nodes == moved_twice && slot->pending_from && slot->pending_from->nodes == moved_once;
  };
  ASSERT_TRUE(world.run_until([&] { return pending(lost) && pending(first_mover); }, 100'000));
  cluster.crash(second_mover);
  cluster.unblock_all();
}

// Named order 78: every replica that holds a record holds the move pending to a set without this node, so the page finds no
// record to catch up under, and the genesis set refuses it with a move pending from a set it did not ask. The recovery
// finishes the move, and the node votes again.
TEST(Recovery, ASecondMoveLeftUnfinishedIsFinished) {
  constexpr size_t lost = order_78_lost;
  World world(78);
  NetworkFaults quick;
  quick.max_delay_ms = 1;
  Cluster cluster(world, 6, quick, true, 3);
  leave_a_second_move_pending(world, cluster);
  if (HasFatalFailure()) return;
  // Back with its state, its transfer gone with the crash: the move stays pending. Left down, no majority of the set the move
  // leaves would be up beside the wiped node, as the next test has it.
  cluster.restart(order_78_second_mover);

  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into, 20000ms);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(lost).ready());
  const auto record = cluster.store(lost).slot(0);
  ASSERT_TRUE(record && record->served);
  EXPECT_EQ(record->served->version, 2u);
  EXPECT_FALSE(record->pending_from);
}

// Order 78's shape with the second mover never back: of the set the move leaves only the first mover is up beside the wiped
// node. A value committed on the wiped node and the lost mover alone is known to nobody up, so nothing can be caught up
// safely: the recovery neither finishes the move nor catches up, installs nothing, and says what it waits on.
TEST(Recovery, ASecondMoveLeftUnfinishedWithItsMoverLostWaitsAndSaysSo) {
  constexpr size_t lost = order_78_lost;
  World world(78);
  NetworkFaults quick;
  quick.max_delay_ms = 1;
  Cluster cluster(world, 6, quick, true, 3);
  leave_a_second_move_pending(world, cluster);
  if (HasFatalFailure()) return;

  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into, 20000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("1 of the 2 other replicas answered for its names"), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(lost).ready());
  EXPECT_FALSE(cluster.store(lost).slot(0));
}

// An accept sent before the restart under a ballot another proposer has since passed, with the lost
// node's forgotten promise: it arrives after the recovery, and is refused there as it would have been.
TEST(Recovery, ALateAcceptIsRefusedAfterARecovery) {
  constexpr size_t early = 0, lost = 1, later = 2;
  World world(57);
  NetworkFaults quick;
  quick.max_delay_ms = 1;
  Cluster cluster(world, 3, quick);
  const auto name = numbered(0);
  cluster.tuning_for = [](size_t i) {
    Agreement::Tuning out;
    if (i == early) out.first_round = 60000ms;
    return out;
  };
  cluster.restart(early);
  cluster.block(early, later);
  std::optional<Outcome> early_out;
  cluster.agreement(early).change(Cluster::space, 0, {name}, cluster.genesis().nodes, Cluster::genesis_version, appending("+early"), {}, 300000ms,
                                  world.io.get_executor(), [&](Outcome outcome) { early_out = std::move(outcome); });
  const auto promised = [&] {
    const auto state = cluster.store(lost).state(0, name);
    return state ? state->promised : Ballot{};
  };
  ASSERT_TRUE(world.run_until([&] { return promised() != Ballot{}; }, 100'000));
  const auto passed = promised();
  cluster.hold(early, lost);
  run_for(world, 20);
  ASSERT_FALSE(early_out);

  // Passed, and committed on the lost node and the proposer alone.
  cut_off(cluster, early);
  const auto wrote = changed(world, cluster, later, name, appending("+later"));
  ASSERT_TRUE(wrote.committed) << wrote.why;
  ASSERT_GT(wrote.ballot, passed);
  cluster.unblock_all();
  cluster.block(early, later);

  cluster.crash(lost);
  cluster.restart(lost, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, lost, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ((into.registers[{0, name}].first), reply("+later"));
  ASSERT_FALSE(early_out);

  cluster.release(early, lost);
  ASSERT_TRUE(world.run_until([&] { return early_out.has_value(); }, 20'000'000));
  ASSERT_TRUE(early_out->committed) << early_out->why;
  const auto read = changed(world, cluster, early, name, declining());
  ASSERT_EQ(read.values.size(), 1u) << read.why;
  EXPECT_EQ(read.values[0], reply("+later+early"));
}

// Nobody else to learn from: a cluster of one, its caller stating so (RecoverOptions::alone, 0.16.0: a wiped
// node cannot know by itself that no other node counted its promises), is recovered at once.
TEST(Recovery, AClusterOfOneRecoversAtOnce) {
  World world(42);
  Cluster cluster(world, 1, NetworkFaults{});
  cluster.crash(0);
  cluster.restart(0, true, false);
  const auto began = world.now_ms();
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 60000ms, RecoverOptions{.alone = true});
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_LT(world.now_ms() - began, 1000u) << "nobody else can have counted its promises";
  EXPECT_TRUE(into.registers.empty());
  EXPECT_TRUE(cluster.store(0).ready());
}

// Without the caller's statement a wiped cluster of one is not taken for alone: it fails, naming the act that
// founds it again, and its store is not made ready.
TEST(Recovery, AWipedClusterOfOneRefusesWithoutTheStatement) {
  World world(71);
  Cluster cluster(world, 1, NetworkFaults{});
  cluster.crash(0);
  cluster.restart(0, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 30000ms);
  EXPECT_FALSE(out.committed) << "it took itself for alone";
  EXPECT_NE(out.why.find("RecoverOptions::alone"), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(0).ready());
}

// The lone-genesis case (Dagda's finding, Manannan's, ruled 2026-12-25): genesis {0} in a cluster of three, every
// slot written and then moved onto all three, so 1 and 2 hold what 0 promised. Node 0 loses its store.
void spread_from_lone_genesis(World& world, Cluster& cluster) {
  const auto exec = world.io.get_executor();
  for (Slot slot = 0; slot < Cluster::slots; ++slot) {
    ASSERT_TRUE(changed_in(world, cluster, 0, slot, Name{'k'}, reply("v" + std::to_string(slot))).committed);
    std::optional<Outcome> moved;
    cluster.agreement(0).transfer(Cluster::space, slot, cluster.genesis().nodes, Cluster::genesis_version, cluster.ids({0, 1, 2}), 1, 10000ms, exec,
                                  [&](Outcome outcome) { moved = std::move(outcome); });
    world.run_until([&] { return moved.has_value(); }, 4'000'000);
    ASSERT_TRUE(moved && moved->committed) << (moved ? moved->why : "no answer");
  }
  cluster.crash(0);
}

// It starts with 1 and 2 unheard: no advert of theirs, no answer. It must not take itself for alone and vote from
// nothing; it fails, saying no other node could be asked, and is not made ready. 1 and 2 are stopped first: alive,
// either republishes its advert when it keeps a record it learned late, and is then heard of.
TEST(Recovery, AWipedLoneGenesisNodeHearingNobodyDoesNotVote) {
  World world(72);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  for (const size_t j : {1u, 2u}) {
    cluster.crash(j);
    cluster.withdraw_advert(j, Agreement::slot_advert(Cluster::space));
  }
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 30000ms);
  EXPECT_FALSE(out.committed) << "it took itself for alone, and votes from a wiped store";
  EXPECT_NE(out.why.find("RecoverOptions::alone"), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(0).ready());
}

// Refused while it hears nobody, it recovers every register once 1 and 2 are heard again, and votes.
TEST(Recovery, AWipedLoneGenesisNodeRecoversOnceItsPeersAreHeard) {
  World world(73);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  for (const size_t j : {1u, 2u}) cluster.withdraw_advert(j, Agreement::slot_advert(Cluster::space));
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered refused;
  ASSERT_FALSE(recovered(world, cluster, 0, refused, 30000ms).committed) << "it took itself for alone";
  cluster.unblock_all();
  for (const size_t j : {1u, 2u}) cluster.set_advert(j, Agreement::slot_advert(Cluster::space), net::Bytes{0x0F});
  Recovered into;
  const auto out = recovered(world, cluster, 0, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_TRUE(cluster.store(0).ready());
  EXPECT_EQ(into.registers.size(), static_cast<size_t>(Cluster::slots));
  for (Slot slot = 0; slot < Cluster::slots; ++slot) {
    const auto found = into.registers.find({slot, Name{'k'}});
    ASSERT_NE(found, into.registers.end()) << slot;
    EXPECT_EQ(found->second.first, reply("v" + std::to_string(slot)));
  }
}

// The same hole one level down (the roster's founding): refused, the wiped node commits nothing alone on the set
// it once was the whole of, where it would place a slot it no longer knows was moved.
TEST(Recovery, AWipedLoneGenesisNodeFoundsNothingAlone) {
  World world(74);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  for (const size_t j : {1u, 2u}) cluster.withdraw_advert(j, Agreement::slot_advert(Cluster::space));
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered into;
  recovered(world, cluster, 0, into, 30000ms);
  const auto out = changed_in(world, cluster, 0, 0, Name{'r'}, reply("founded alone"));
  EXPECT_FALSE(out.committed) << "a wiped node committed alone on the genesis set";
}

// The caller's statement is refused where another node is known to serve the space: it names that node.
TEST(Recovery, TheAloneStatementIsRefusedWhereAnotherMemberIsKnown) {
  World world(75);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 30000ms, RecoverOptions{.alone = true});
  EXPECT_FALSE(out.committed) << out.why;
  EXPECT_NE(out.why.find("names another node"), std::string::npos) << out.why;
  EXPECT_NE(out.why.find(identity::to_string(cluster.id(1))), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(0).ready());
}

// The advert cap (0.16.0): a serve holds its space's slot advert empty until its first slot is noted. An empty one names
// no slot, so it is no other node that may have counted a promise: the statement stands, and the wiped node recovers
// alone. A bitmap with no slot set is still another's word that it served the space, and is refused as before.
TEST(Recovery, TheAloneStatementStandsWhereThePeersSlotAdvertIsOnlyHeld) {
  World world(76);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  for (const size_t j : {1u, 2u}) cluster.set_advert(j, Agreement::slot_advert(Cluster::space), net::Bytes{});
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 30000ms, RecoverOptions{.alone = true});
  EXPECT_EQ(out.why.find("names another node"), std::string::npos) << out.why;
  EXPECT_TRUE(out.committed) << out.why;
}

TEST(Recovery, TheAloneStatementIsRefusedWhereThePeersSlotAdvertNamesNoSlot) {
  World world(77);
  Cluster cluster(world, 3, NetworkFaults{}, true, 1);
  spread_from_lone_genesis(world, cluster);
  for (const size_t j : {1u, 2u}) cluster.set_advert(j, Agreement::slot_advert(Cluster::space), net::Bytes{0x00});
  cluster.restart(0, true, false);
  cut_off(cluster, 0);
  Recovered into;
  const auto out = recovered(world, cluster, 0, into, 30000ms, RecoverOptions{.alone = true});
  EXPECT_FALSE(out.committed) << out.why;
  EXPECT_NE(out.why.find("names another node"), std::string::npos) << out.why;
}

// Only this node's slots: one moved to a set without it is left alone.
TEST(Recovery, ASlotThisNodeDoesNotServeIsLeft) {
  World world(43);
  Cluster cluster(world, 5, NetworkFaults{});
  const auto exec = world.io.get_executor();
  for (Slot slot = 0; slot < Cluster::slots; ++slot) ASSERT_TRUE(changed_in(world, cluster, 0, slot, Name{'k'}, reply("v")).committed);
  std::optional<Outcome> moved;
  cluster.agreement(0).transfer(Cluster::space, 0, cluster.genesis().nodes, 0, cluster.ids({0, 1, 2}), 1, 10000ms, exec,
                                [&](Outcome outcome) { moved = std::move(outcome); });
  world.run_until([&] { return moved.has_value(); }, 4'000'000);
  ASSERT_TRUE(moved && moved->committed);
  cluster.crash(4);
  cluster.restart(4, true, false);
  Recovered into;
  const auto out = recovered(world, cluster, 4, into);
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(into.registers.size(), Cluster::slots - 1u);
  EXPECT_FALSE(into.registers.contains({0, Name{'k'}}));
}

// Every replica gone: told why within the deadline, not left waiting, and not made ready.
TEST(Recovery, NoReplicaAnsweringEndsItSayingSo) {
  World world(44);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, Name{'k'}, reply("v")).committed);
  cluster.crash(2);
  cluster.restart(2, true, false);
  for (size_t j = 0; j < 3; ++j)
    if (j != 2) {
      cluster.block(2, j);
      cluster.block(j, 2);
    }
  Recovered into;
  const auto out = recovered(world, cluster, 2, into, 30000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("slot 0"), std::string::npos) << out.why;
  EXPECT_NE(out.why.find("0 of the 2 other replicas answered"), std::string::npos) << out.why;
  EXPECT_FALSE(cluster.store(2).ready());
}

// Every member down at once, as when a cluster is upgraded together, and each kept its state. Two of the
// three commit at once, with no recovery and without the third, and nothing written before is lost.
TEST(Recovery, MembersThatKeptTheirStateNeedNotWaitForEachOther) {
  World world(33);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, Name{'k'}, reply("before")).committed);
  for (size_t i = 0; i < 3; ++i) cluster.crash(i);
  for (const size_t i : {0, 1}) {
    cluster.restart(i);
    EXPECT_TRUE(cluster.store(i).ready());
  }
  const auto started = world.now_ms();
  std::optional<Outcome> read;
  cluster.agreement(1).read(Cluster::space, 0, {Name{'k'}}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                            [&](Outcome outcome) { read = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return read.has_value(); }, 2'000'000));
  ASSERT_TRUE(read->committed) << read->why;
  EXPECT_EQ(read->values.at(0), reply("before"));
  EXPECT_LT(world.now_ms() - started, 1000u) << "it waited for something";
  EXPECT_TRUE(changed_in(world, cluster, 0, 0, Name{'k'}, reply("after")).committed);
}

// Every member lost its state at once: none may vote, so none can teach another. Each recovery ends by its
// own deadline saying so, and no member is made ready on nothing.
TEST(Recovery, MembersThatAllLostTheirStateEachSaySoByTheirDeadline) {
  World world(34);
  Cluster cluster(world, 3, NetworkFaults{});
  ASSERT_TRUE(changed_in(world, cluster, 0, 0, Name{'k'}, reply("v")).committed);
  for (size_t i = 0; i < 3; ++i) cluster.crash(i);
  for (size_t i = 0; i < 3; ++i) cluster.restart(i, true, false);
  const auto started = world.now_ms();
  std::vector<std::optional<Outcome>> out(3);
  for (size_t i = 0; i < 3; ++i)
    cluster.agreement(i).recover(
        Cluster::space, 30000ms, world.io.get_executor(), [](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {},
        [&out, i](Outcome outcome) { out[i] = std::move(outcome); });
  ASSERT_TRUE(world.run_until([&] { return std::all_of(out.begin(), out.end(), [](const auto& each) { return each.has_value(); }); }, 20'000'000));
  EXPECT_LE(world.now_ms() - started, 31000u);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_FALSE(out[i]->committed);
    EXPECT_FALSE(out[i]->why.empty());
    EXPECT_FALSE(cluster.store(i).ready());
  }
}

TEST(Recovery, AnUnservedSpaceIsRefused) {
  World world(45);
  Cluster cluster(world, 1, NetworkFaults{});
  EXPECT_THROW(cluster.agreement(0).recover("other", 1000ms, world.io.get_executor(), {}, [](Outcome) {}), std::invalid_argument);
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
