//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The hybrid logical clock, from its design's tests (TODO/2026-11-15-hlc-design.md, "Tests,
// first"), on a stepped wall clock and a ceiling kept in memory.

#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "dannan/contract/hlc.h"

namespace dannan::contract {
namespace {

using namespace std::chrono_literals;

class SteppedWall final : public WallClock {
 public:
  explicit SteppedWall(uint64_t ms) : _ms(ms) {}
  uint64_t unix_ms() const noexcept override { return _ms.load(); }
  void set(uint64_t ms) { _ms.store(ms); }
  void step(int64_t by) { _ms.store(static_cast<uint64_t>(static_cast<int64_t>(_ms.load()) + by)); }

 private:
  std::atomic<uint64_t> _ms;
};

// A ceiling kept in memory, standing for the node's sealed counters across a restart.
class MemoryCeiling final : public HlcCeiling {
 public:
  uint64_t load() override { return value; }
  void raise(uint64_t unix_ms) override {
    if (failing) throw std::runtime_error("the state device failed");
    value = std::max(value, unix_ms);
    ++raises;
  }
  uint64_t value = 0;
  int raises = 0;
  bool failing = false;
};

constexpr uint64_t t0 = 1'790'000'000'000;

TEST(Hlc, NeverGoesBackWhenTheWallStandsStepsBackOrJumps) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  HlcStamp last = clock.now();
  for (int i = 0; i < 100; ++i) {
    if (i == 30) wall.step(-5000);
    if (i == 60) wall.step(+20000);
    if (i % 10 == 0) clock.keep_ahead();
    const auto stamp = clock.now();
    EXPECT_GT(stamp, last) << i;
    last = stamp;
  }
  // After the jump the physical part is the wall's.
  EXPECT_EQ(last.unix_ms(), wall.unix_ms());
}

TEST(Hlc, AStampWithinTheBoundIsMergedAndOneBeyondIsNot) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling, 60s);
  const auto near = HlcStamp::of(t0 + 10'000, 7);
  const auto merged = clock.receive(near);
  EXPECT_TRUE(merged.merged);
  EXPECT_GT(merged.local, near);
  EXPECT_EQ(merged.offset, 10'000ms);
  EXPECT_GT(clock.now(), near);
  const auto far = HlcStamp::of(t0 + 120'000, 0);
  const auto refused = clock.receive(far);
  EXPECT_FALSE(refused.merged);
  EXPECT_EQ(refused.offset, 120'000ms);
  // The clock was not pulled forward to it.
  EXPECT_LT(clock.now(), far);
  EXPECT_EQ(clock.stats().not_merged, 1u);
}

TEST(Hlc, ALogicalOverflowMovesThePhysicalPartAndNeverWraps) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  HlcStamp last = clock.now();
  for (int i = 0; i < 70'000; ++i) {
    const auto stamp = clock.now();
    ASSERT_GT(stamp, last);
    last = stamp;
  }
  EXPECT_GE(clock.stats().overflows, 1u);
  // 70,001 stamps in one wall millisecond: one overflow.
  EXPECT_EQ(clock.stats().overflows, 1u);
  EXPECT_EQ(last.unix_ms(), t0 + 1);
}

// The wall set back across a restart: the clock begins at the ceiling, after every stamp before.
// Changed for 0.15.0's rule (the maintainer, 2026-12-11): set back past max_ahead, it issues none
// until real time is near enough, and then later ones.
TEST(Hlc, ARestartAfterTheWallWasSetBackStillIssuesLaterStamps) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HlcStamp before;
  {
    HybridClock clock(wall, ceiling);
    for (int i = 0; i < 1000; ++i) before = clock.now();
  }
  wall.step(-60'000);
  HybridClock again(wall, ceiling);
  EXPECT_THROW((void)again.now(), ClockOutOfBounds);
  // The ceiling was the last stamp and the reserve of 2 s, and the bound is 5 s.
  wall.step(57'000);
  EXPECT_THROW((void)again.now(), ClockOutOfBounds);
  wall.step(1);
  EXPECT_GT(again.now(), before);
}

// A clock once far fast and then corrected: every peer would refuse its stamps as ahead, so it
// issues none, saying how far it is ahead, until real time is within max_ahead of the last one.
TEST(Hlc, AClockWhoseStampsAreTooFarAheadOfTheWallIssuesNoneUntilItCatchesUp) {
  SteppedWall wall(t0 + 60'000);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  const auto fast = clock.now();
  EXPECT_TRUE(clock.issuing());
  wall.set(t0);
  EXPECT_FALSE(clock.issuing());
  const auto held = ceiling.value;
  try {
    (void)clock.now();
    ADD_FAILURE() << "a stamp every peer would refuse was issued";
  } catch (const ClockOutOfBounds& error) {
    const std::string why = error.what();
    EXPECT_NE(why.find("60000 ms ahead"), std::string::npos) << why;
    EXPECT_NE(why.find("5000 ms"), std::string::npos) << why;
  }
  EXPECT_EQ(ceiling.value, held) << "a stamp refused raises nothing";
  wall.set(t0 + 54'999);
  EXPECT_THROW((void)clock.now(), ClockOutOfBounds);
  EXPECT_FALSE(clock.issuing());
  wall.set(t0 + 55'000);
  EXPECT_TRUE(clock.issuing());
  EXPECT_GT(clock.now(), fast);
}

// The bound is the clock's own max_ahead, whatever it was made with.
TEST(Hlc, TheRefusalFollowsMaxAhead) {
  SteppedWall wall(t0 + 60'000);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling, 2min);
  const auto fast = clock.now();
  wall.set(t0);
  EXPECT_TRUE(clock.issuing());
  EXPECT_GT(clock.now(), fast);
}

// Dagda's and Lir's test: a receive 30 s ahead, then a crash before the roster loop's next raise.
// The raise the receive needed was made before it returned, so after the restart the first stamp
// is after the received one.
TEST(Hlc, AReceiveFarAheadThenACrashBeforeTheLoopRaisesIsStillAfter) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HlcStamp received;
  {
    // A bound wide enough that the stamp 30 s ahead is merged: the case is the raise, not the bound.
    HybridClock clock(wall, ceiling, std::chrono::minutes(1));
    received = clock.receive(HlcStamp::of(t0 + 30'000, 5)).local;
    EXPECT_EQ(clock.stats().raises_off_loop, 1u);
  }
  HybridClock again(wall, ceiling, std::chrono::minutes(1));
  EXPECT_GT(again.now(), received);
}

// The roster loop keeps the ceiling ahead, so the write path never raises in the steady state.
// From 0.12.0 the first stamp raises once on the write path (the constructor writes nothing);
// after it, none.
TEST(Hlc, TheLoopKeepsTheCeilingAheadSoTheWritePathNeverWaits) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  (void)clock.now();
  EXPECT_EQ(clock.stats().raises_off_loop, 1u);
  clock.keep_ahead();
  for (int second = 0; second < 30; ++second) {
    for (int i = 0; i < 100; ++i) {
      wall.step(10);
      (void)clock.now();
    }
    clock.keep_ahead();
    EXPECT_GE(clock.ceiling(), wall.unix_ms() + 2000);
  }
  EXPECT_EQ(clock.stats().raises_off_loop, 1u);
  EXPECT_EQ(ceiling.value, clock.ceiling());
}

// The reserve follows max_ahead down (0.13.0, the audit: it was 2 s whatever max_ahead was): two
// fifths of it, so a shorter one stays inside it. Changed for 0.15.0: never more than 2 s, as every
// restart past a ceiling ahead of the wall moves the stamps on by the reserve.
TEST(Hlc, TheReserveFollowsMaxAhead) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock wide(wall, ceiling, std::chrono::seconds(50));
  EXPECT_EQ(wide.reserve(), std::chrono::milliseconds(2000));
  const auto stamp = wide.now();
  EXPECT_EQ(ceiling.value, stamp.unix_ms() + 2000);
  MemoryCeiling narrow_ceiling;
  HybridClock narrow(wall, narrow_ceiling, std::chrono::milliseconds(500));
  EXPECT_EQ(narrow.reserve(), std::chrono::milliseconds(200));
  EXPECT_EQ(HybridClock(wall, narrow_ceiling, std::chrono::milliseconds(1)).reserve(), std::chrono::milliseconds(1));
  EXPECT_EQ(HybridClock(wall, narrow_ceiling).reserve(), std::chrono::milliseconds(2000));
  EXPECT_THROW(HybridClock(wall, narrow_ceiling, std::chrono::milliseconds(0)), std::invalid_argument);
}

// What the 2 s cost: under load the loop's tick writes the ceiling once, whatever max_ahead is, and
// the stamps never do. With no tick at all, the stamps write it once for each reserve they pass.
TEST(Hlc, TheCeilingIsWrittenOncePerTickUnderLoadWhateverMaxAheadIs) {
  for (const auto max_ahead : {std::chrono::milliseconds(5s), std::chrono::milliseconds(10min)}) {
    SCOPED_TRACE(max_ahead.count());
    SteppedWall wall(t0);
    MemoryCeiling ceiling;
    HybridClock clock(wall, ceiling, max_ahead);
    const auto second_of_load = [&] {
      for (int i = 0; i < 1000; ++i) {
        wall.step(1);
        for (int j = 0; j < 10; ++j) (void)clock.now();
      }
    };
    for (int second = 0; second < 30; ++second) {
      second_of_load();
      clock.keep_ahead();
    }
    EXPECT_LE(ceiling.raises, 31);
    EXPECT_EQ(clock.stats().raises_off_loop, 1u);
    const auto before = ceiling.raises;
    for (int second = 0; second < 30; ++second) second_of_load();
    EXPECT_LE(ceiling.raises - before, 15);
  }
}

// Restarts alone (a crash loop): each one begins past the ceiling and, once it issues, leaves one a
// reserve further on. It ends at the limit, as a clock that far ahead issues nothing: to 0.14.2 it
// had no end.
TEST(Hlc, RestartsAloneNeverMoveTheCeilingPastTheLimitAndTheReserve) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HlcStamp last;
  int refused = 0;
  for (int start = 0; start < 100; ++start) {
    HybridClock clock(wall, ceiling);
    try {
      const auto stamp = clock.now();
      EXPECT_GT(stamp, last);
      last = stamp;
    } catch (const ClockOutOfBounds&) {
      ++refused;
    }
    clock.keep_ahead();
  }
  EXPECT_LE(ceiling.value, t0 + 5000 + 2000);
  EXPECT_GT(refused, 0);
  // Real time gone by, it issues again, still after every stamp before.
  wall.step(7000);
  HybridClock again(wall, ceiling);
  EXPECT_GT(again.now(), last);
}

// The remedy for a node days ahead: a new one, its state directory empty, in the same cluster. The
// old one's stamps are refused, so they neither move it nor leave anything in its ceiling.
TEST(Hlc, ANewNodeIsNotMovedByTheStampsOfOneDaysAhead) {
  SteppedWall wall(t0);
  MemoryCeiling empty;
  HybridClock fresh(wall, empty);
  const auto old = HlcStamp::of(t0 + 3 * 86'400'000ull, 9);
  for (int i = 0; i < 100; ++i) EXPECT_FALSE(fresh.receive(old, "old").merged);
  EXPECT_EQ(fresh.now().unix_ms(), t0);
  EXPECT_LE(empty.value, t0 + 2000);
}

// How far a peer's stamps can take a node: to the limit past its own wall, and its ceiling a reserve
// past that, however often it hears them and restarts.
TEST(Hlc, APeersStampsMoveANodeNoFurtherThanTheLimit) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  for (int start = 0; start < 100; ++start) {
    HybridClock clock(wall, ceiling);
    for (const uint64_t ahead : {4999, 5000, 5001, 60'000}) (void)clock.receive(HlcStamp::of(t0 + ahead, 0), "peer");
    clock.keep_ahead();
  }
  EXPECT_LE(ceiling.value, t0 + 5000 + 2000);
}

// Lir's finding (2026-11-19): every node rewrote its ceiling once a second, idle or not. A clock
// that issues nothing writes nothing: not at start, and not over a minute of the roster loop
// with the wall moving.
TEST(Hlc, AnIdleClockWritesNothing) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  for (int second = 0; second < 60; ++second) {
    wall.step(1000);
    clock.keep_ahead();
  }
  EXPECT_EQ(ceiling.raises, 0);
  // The first stamp after the idle minute raises once, before it is issued, past itself.
  const auto stamp = clock.now();
  EXPECT_EQ(ceiling.raises, 1);
  EXPECT_GE(ceiling.value, stamp.unix_ms());
  EXPECT_EQ(clock.stats().raises_off_loop, 1u);
  // Then idle again: nothing more.
  for (int second = 0; second < 60; ++second) {
    wall.step(1000);
    clock.keep_ahead();
  }
  EXPECT_EQ(ceiling.raises, 1);
}

// A restart that issued nothing leaves the ceiling as the run before left it, and still begins
// after every stamp that run issued.
TEST(Hlc, ARestartThatIssuesNothingLeavesTheCeilingAndStaysAfter) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HlcStamp before;
  {
    HybridClock clock(wall, ceiling);
    before = clock.now();
  }
  const auto left = ceiling.value;
  const auto raises = ceiling.raises;
  {
    HybridClock idle(wall, ceiling);
  }
  EXPECT_EQ(ceiling.value, left);
  EXPECT_EQ(ceiling.raises, raises);
  // Changed for 0.15.0's rule: none while the wall is set back past max_ahead.
  wall.step(-60'000);
  HybridClock again(wall, ceiling);
  EXPECT_THROW((void)again.now(), ClockOutOfBounds);
  EXPECT_EQ(ceiling.raises, raises);
  wall.step(60'000);
  EXPECT_GT(again.now(), before);
}

// A ceiling that cannot be raised: the stamp that needed it is not issued.
TEST(Hlc, AStampPastACeilingThatCannotBeRaisedIsNotIssued) {
  SteppedWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  ceiling.failing = true;
  wall.step(10'000);
  EXPECT_THROW((void)clock.now(), std::runtime_error);
  ceiling.failing = false;
  EXPECT_EQ(clock.now().unix_ms(), wall.unix_ms());
}

// A wall whose next reading lets another thread go first. The clock reads it after it has looked
// at its last stamp and before it exchanges it: the one step where two threads can meet.
class MeetingWall final : public WallClock {
 public:
  explicit MeetingWall(uint64_t ms) : _ms(ms) {}
  uint64_t unix_ms() const noexcept override {
    if (_meet.exchange(false)) _meeting();
    return _ms;
  }
  void at_the_next_reading(std::function<void()> meeting) {
    _meeting = std::move(meeting);
    _meet.store(true);
  }

 private:
  const uint64_t _ms;
  std::function<void()> _meeting;
  mutable std::atomic<bool> _meet{false};
};

// Forced: every stamp of this thread has another thread's taken in the middle of it. The rule is
// that the last stamp is exchanged only if it is still the one looked at; with a plain store in its
// place, both threads get the same stamp.
TEST(Hlc, ManyThreadsGetDistinctStampsEachIncreasing) {
  MeetingWall wall(t0);
  MemoryCeiling ceiling;
  HybridClock clock(wall, ceiling);
  const auto before = clock.now();
  HlcStamp theirs{};
  wall.at_the_next_reading([&] { std::thread([&] { theirs = clock.now(); }).join(); });
  const auto mine = clock.now();
  EXPECT_GT(theirs, before);
  EXPECT_GT(mine, theirs);
  EXPECT_GT(clock.now(), mine);
}

TEST(Hlc, TheEncodingRoundTripsAndOrdersAsTheStamps) {
  const auto a = HlcStamp::of(t0, 1), b = HlcStamp::of(t0, 2), c = HlcStamp::of(t0 + 1, 0);
  for (const auto stamp : {a, b, c}) EXPECT_EQ(decode(std::span<const uint8_t, 8>(encode(stamp))), stamp);
  EXPECT_LT(encode(a), encode(b));
  EXPECT_LT(encode(b), encode(c));
  EXPECT_EQ(encode(HlcStamp{0x0102030405060708})[0], 0x01);
}

// Two nodes, the second's wall five seconds behind: an event there after a message from the first
// is after the first's event.
TEST(Hlc, CausallyOrderedEventsOnTwoNodesStayOrdered) {
  SteppedWall wall_a(t0), wall_b(t0 - 5000);
  MemoryCeiling ceiling_a, ceiling_b;
  HybridClock a(wall_a, ceiling_a), b(wall_b, ceiling_b);
  HlcStamp previous{};
  for (int round = 0; round < 50; ++round) {
    const auto sent = a.now();
    EXPECT_GT(sent, previous);
    const auto at_b = b.receive(sent, "a");
    EXPECT_GT(at_b.local, sent);
    const auto reply = b.now();
    EXPECT_GT(reply, at_b.local);
    previous = a.receive(reply, "b").local;
    EXPECT_GT(previous, reply);
    wall_a.step(3);
    wall_b.step(3);
  }
  const auto skew = b.stats().peers.at("a");
  EXPECT_GE(skew.ahead, 4000ms);
  EXPECT_EQ(a.stats().peers.count("b"), 1u);
}

}  // namespace
}  // namespace dannan::contract
