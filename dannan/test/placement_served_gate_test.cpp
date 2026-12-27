//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The served-spaces gate (TODO/ACTIVE.md, Decisions, "The served-spaces record"): a store votes only once its space is
// named in the node's record and the record's sequence is agreed; a record older than the agreed sequence is a restore,
// and every space is refused until each has recovered. Every port is a fake the test answers by hand.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/agree/memory_store.h"
#include "dannan/placement/served_gate.h"
#include "dannan/status/log.h"

namespace dannan::placement {
namespace {

using namespace std::chrono_literals;
using identity::ServedSpaces;

ServedSpaces record_of(uint64_t sequence, std::set<std::string> spaces) {
  ServedSpaces out;
  out.sequence = sequence;
  out.spaces = std::move(spaces);
  return out;
}

// The record of a node that was restored and took the agreed sequence back.
ServedSpaces restored_record(uint64_t sequence, std::set<std::string> spaces) {
  auto out = record_of(sequence, std::move(spaces));
  out.restored = true;
  return out;
}

RosterOutcome done_with(uint64_t sequence) {
  RosterOutcome out;
  out.done = true;
  out.sequence = sequence;
  return out;
}

RosterOutcome not_done(std::string why) {
  RosterOutcome out;
  out.why = std::move(why);
  return out;
}

agree::Outcome committed() {
  agree::Outcome out;
  out.committed = true;
  return out;
}

agree::Outcome failed(std::string why) {
  agree::Outcome out;
  out.why = std::move(why);
  return out;
}

// Every line a component says, as written.
struct Lines final : status::LogSink {
  std::vector<std::string> lines;
  bool enabled(status::LogLevel) const noexcept override { return true; }
  void write(status::LogLevel, std::string_view, std::string_view message) override { lines.emplace_back(message); }
  // How many of them hold `part`.
  size_t holding(const std::string& part) const {
    return static_cast<size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; }));
  }
};

// Ports whose every call waits for the test to answer it.
struct Fakes {
  boost::asio::io_context io;
  std::shared_ptr<Lines> said = std::make_shared<Lines>();
  std::optional<ServedSpaces> kept;
  std::vector<ServedSpaces> stored;
  bool store_throws = false;
  std::vector<std::function<void(RosterOutcome)>> reads;
  std::vector<std::pair<uint64_t, std::function<void(RosterOutcome)>>> raises;
  std::vector<std::pair<std::string, std::function<void(agree::Outcome)>>> recoveries;
  std::vector<std::chrono::milliseconds> recovery_deadlines;
  std::vector<std::pair<std::chrono::milliseconds, std::function<void()>>> waits;

  ServedGatePorts ports() {
    ServedGatePorts out;
    out.executor = io.get_executor();
    out.load = [this] { return kept; };
    out.store = [this](const ServedSpaces& record) {
      if (store_throws) throw std::runtime_error("the disk is full");
      stored.push_back(record);
      kept = record;
    };
    out.acknowledged = [this](std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RosterOutcome)> done) {
      reads.push_back(std::move(done));
    };
    out.acknowledge = [this](uint64_t sequence, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RosterOutcome)> done) {
      raises.emplace_back(sequence, std::move(done));
    };
    out.recover = [this](const std::string& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(agree::Outcome)> done) {
      recovery_deadlines.push_back(deadline);
      recoveries.emplace_back(space, std::move(done));
    };
    // Its cancel is never called here: the tests run or drop the waits themselves.
    out.schedule = [this](std::chrono::milliseconds after, std::function<void()> task) {
      waits.emplace_back(after, std::move(task));
      return contract::Cancel([] {});
    };
    out.deadline = 5s;
    out.retry = 2s;
    out.bootstrap = "dannan.roster";
    out.log = status::ScopedLogger(said, "served");
    return out;
  }

  void settle() {
    io.restart();
    io.poll();
  }
  // Answers the oldest read still waiting.
  void read(RosterOutcome outcome) {
    ASSERT_FALSE(reads.empty());
    auto done = std::move(reads.front());
    reads.erase(reads.begin());
    done(std::move(outcome));
    settle();
  }
  void raise(RosterOutcome outcome) {
    ASSERT_FALSE(raises.empty());
    auto done = std::move(raises.front().second);
    raises.erase(raises.begin());
    done(std::move(outcome));
    settle();
  }
  void recovered(const std::string& space, agree::Outcome outcome) {
    for (auto it = recoveries.begin(); it != recoveries.end(); ++it) {
      if (it->first != space) continue;
      auto done = std::move(it->second);
      recoveries.erase(it);
      done(std::move(outcome));
      settle();
      return;
    }
    FAIL() << "no recovery of " << space << " is waiting";
  }
  // Runs every wait the gate asked for.
  void wait_out() {
    auto due = std::move(waits);
    waits.clear();
    for (auto& [after, task] : due) task();
    settle();
  }
};

std::shared_ptr<agree::MemoryStore> store_of(Fakes& fakes, bool ready = true) { return std::make_shared<agree::MemoryStore>(fakes.io.get_executor(), ready); }

TEST(ServedGate, IsBuiltWhole) {
  Fakes fakes;
  fakes.kept = ServedSpaces{};
  EXPECT_NO_THROW(ServedGate{fakes.ports()});
  const auto without = [&](auto change) {
    auto ports = fakes.ports();
    change(ports);
    EXPECT_THROW(ServedGate{std::move(ports)}, std::invalid_argument);
  };
  without([](ServedGatePorts& p) { p.load = {}; });
  without([](ServedGatePorts& p) { p.store = {}; });
  without([](ServedGatePorts& p) { p.acknowledged = {}; });
  without([](ServedGatePorts& p) { p.acknowledge = {}; });
  without([](ServedGatePorts& p) { p.recover = {}; });
  without([](ServedGatePorts& p) { p.schedule = {}; });
  without([](ServedGatePorts& p) { p.deadline = 0ms; });
  without([](ServedGatePorts& p) { p.retry = 0ms; });
}

TEST(ServedGate, FreshOnlyWhereARecordDoesNotNameTheSpace) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  EXPECT_FALSE(gate.fresh("hearth"));
  EXPECT_TRUE(gate.fresh("dagda"));

  Fakes none;
  ServedGate unknown(none.ports());
  EXPECT_FALSE(unknown.fresh("hearth"));
  EXPECT_FALSE(unknown.fresh("dagda"));
}

TEST(ServedGate, TheBootstrapSpacesStoreIsNotWrapped) {
  Fakes fakes;
  fakes.kept = ServedSpaces{};
  ServedGate gate(fakes.ports());
  const auto store = store_of(fakes);
  EXPECT_EQ(gate.wrap("dannan.roster", store), store);
  EXPECT_NE(gate.wrap("hearth", store), store);
}

TEST(ServedGate, ANamedSpaceVotesOnceTheAgreedSequenceIsNoHigher) {
  Fakes fakes;
  fakes.kept = record_of(2, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("hearth", store_of(fakes));
  EXPECT_FALSE(store->ready());
  ASSERT_EQ(gate.refused().size(), 1u);
  EXPECT_EQ(gate.refused()[0].space, "hearth");
  gate.start();
  fakes.settle();
  EXPECT_FALSE(store->ready());
  fakes.read(done_with(2));
  EXPECT_TRUE(store->ready());
  EXPECT_TRUE(gate.refused().empty());
  EXPECT_TRUE(fakes.stored.empty());
  EXPECT_TRUE(fakes.raises.empty());
}

TEST(ServedGate, AStoreThatIsNotReadyStaysShutBehindAnOpenGate) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto inner = store_of(fakes, false);
  const auto store = gate.wrap("hearth", inner);
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  EXPECT_FALSE(store->ready());
  store->caught_up();
  EXPECT_TRUE(inner->ready());
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, ANewSpaceIsNamedThenAcknowledgedBeforeItVotes) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  ASSERT_EQ(fakes.stored.size(), 1u);
  EXPECT_EQ(fakes.stored[0], record_of(2, {"hearth", "dagda"}));
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 2u);
  EXPECT_FALSE(store->ready());
  EXPECT_FALSE(gate.fresh("dagda"));
  fakes.raise(done_with(2));
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, ASpaceServedAfterTheStartIsNamedAtOnce) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  const auto store = gate.wrap("dagda", store_of(fakes));
  fakes.settle();
  EXPECT_FALSE(store->ready());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 2u);
  fakes.raise(done_with(2));
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, NoAcknowledgementNoVoteAndItIsTriedAgain) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  fakes.raise(not_done("a minority side"));
  EXPECT_FALSE(store->ready());
  ASSERT_EQ(gate.refused().size(), 1u);
  EXPECT_NE(gate.refused()[0].why.find("a minority side"), std::string::npos);
  ASSERT_EQ(fakes.waits.size(), 1u);
  EXPECT_EQ(fakes.waits[0].first, 2s);
  fakes.wait_out();
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 2u);
  fakes.raise(done_with(2));
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, AReadThatFailsVotesNothingAndIsTriedAgain) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("hearth", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(not_done("the deadline passed"));
  EXPECT_FALSE(store->ready());
  ASSERT_EQ(gate.refused().size(), 1u);
  EXPECT_NE(gate.refused()[0].why.find("the deadline passed"), std::string::npos);
  fakes.wait_out();
  fakes.read(done_with(1));
  EXPECT_TRUE(store->ready());
}

// A read that keeps failing says why once, and again only when the reason changes: on a cluster not founded it fails
// at every retry for as long as the node runs, and a line each time filled the log. It is still tried again, and the
// status keeps the newest reason.
TEST(ServedGate, AReadThatKeepsFailingSaysWhyOnceAndAgainOnlyWhenTheReasonChanges) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("hearth", store_of(fakes));
  gate.start();
  fakes.settle();
  const std::string line = "the sequence agreed for this node could not be read";
  for (int i = 0; i < 5; ++i) {
    fakes.read(not_done("no member answered"));
    fakes.wait_out();
  }
  ASSERT_EQ(fakes.reads.size(), 1u);
  EXPECT_EQ(fakes.said->holding(line), 1u);
  for (int i = 0; i < 3; ++i) {
    fakes.read(not_done("the deadline passed"));
    fakes.wait_out();
  }
  EXPECT_EQ(fakes.said->holding(line), 2u);
  EXPECT_EQ(fakes.said->holding("the deadline passed"), 1u);
  ASSERT_EQ(gate.refused().size(), 1u);
  EXPECT_NE(gate.refused()[0].why.find("the deadline passed"), std::string::npos);
  // The first reason come back is a change, and is said.
  fakes.read(not_done("no member answered"));
  fakes.wait_out();
  EXPECT_EQ(fakes.said->holding(line), 3u);
  // The read that succeeds lets the space through, as before.
  fakes.read(done_with(1));
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, ARecordThatCannotBeWrittenVotesNothingAndIsTriedAgain) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("dagda", store_of(fakes));
  fakes.store_throws = true;
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  EXPECT_TRUE(fakes.raises.empty());
  EXPECT_FALSE(store->ready());
  ASSERT_EQ(gate.refused().size(), 1u);
  EXPECT_NE(gate.refused()[0].why.find("the disk is full"), std::string::npos);
  fakes.store_throws = false;
  fakes.wait_out();
  ASSERT_EQ(fakes.raises.size(), 1u);
  fakes.raise(done_with(2));
  EXPECT_TRUE(store->ready());
}

// A crash after the record was written and before its acknowledgement: the agreed sequence is lower, which is no
// restore, and it is raised before the space votes.
TEST(ServedGate, ACrashBetweenRecordAndAcknowledgementIsAcknowledgedAfterTheRestart) {
  Fakes fakes;
  fakes.kept = record_of(2, {"hearth", "dagda"});
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(1));
  EXPECT_TRUE(fakes.recoveries.empty());
  EXPECT_TRUE(fakes.stored.empty());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 2u);
  EXPECT_FALSE(store->ready());
  fakes.raise(done_with(2));
  EXPECT_TRUE(store->ready());
}

TEST(ServedGate, ARestoreRefusesEverySpaceUntilEachHasRecovered) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth", "dagda"});
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  const auto dagda = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  ASSERT_EQ(fakes.recoveries.size(), 2u);
  EXPECT_FALSE(gate.fresh("mimir"));
  fakes.recovered("hearth", committed());
  EXPECT_FALSE(hearth->ready());
  EXPECT_FALSE(dagda->ready());
  EXPECT_TRUE(fakes.stored.empty());
  fakes.recovered("dagda", committed());
  ASSERT_EQ(fakes.stored.size(), 1u);
  EXPECT_EQ(fakes.stored[0], restored_record(3, {"hearth", "dagda"}));
  EXPECT_TRUE(hearth->ready());
  EXPECT_TRUE(dagda->ready());
  EXPECT_TRUE(fakes.raises.empty());
}

// A restored space recovers within the derived deadline (agree::recovery_deadline): the step's own deadline after
// the recovery's wait for adverts, so a peer's reply can arrive before it ends (s1).
TEST(ServedGate, ARestoredSpaceRecoversWithinTheDerivedDeadline) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  ASSERT_EQ(fakes.recovery_deadlines.size(), 1u);
  EXPECT_EQ(fakes.recovery_deadlines[0], agree::recovery_deadline(5s));
  EXPECT_GT(fakes.recovery_deadlines[0], 5s);
}

TEST(ServedGate, ASpaceThatCannotRecoverStaysRefusedAndNamed) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth", "dagda"});
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  const auto dagda = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  fakes.recovered("hearth", committed());
  fakes.recovered("dagda", failed("no majority of the slot's set answered"));
  EXPECT_FALSE(hearth->ready());
  EXPECT_FALSE(dagda->ready());
  bool named = false;
  for (const auto& refused : gate.refused())
    if (refused.space == "dagda" && refused.why.find("no majority") != std::string::npos) named = true;
  EXPECT_TRUE(named);
  fakes.wait_out();
  fakes.recovered("dagda", committed());
  EXPECT_TRUE(hearth->ready());
  EXPECT_TRUE(dagda->ready());
}

TEST(ServedGate, ASpaceNewToARestoredNodeIsNamedOnlyOnceTheRestIsBack) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  const auto dagda = gate.wrap("dagda", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  EXPECT_TRUE(fakes.raises.empty());
  fakes.recovered("hearth", committed());
  fakes.recovered("dagda", committed());
  ASSERT_EQ(fakes.stored.size(), 2u);
  EXPECT_EQ(fakes.stored[0], restored_record(3, {"hearth"}));
  EXPECT_EQ(fakes.stored[1], restored_record(4, {"hearth", "dagda"}));
  EXPECT_TRUE(hearth->ready());
  EXPECT_FALSE(dagda->ready());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 4u);
  fakes.raise(done_with(4));
  EXPECT_TRUE(dagda->ready());
}

// A node restored from a copy whose record names hearth and dagda, serving hearth alone when it took the agreed
// sequence back. What it promised in every other space is lost all the same.
struct Adopted : Fakes {
  Adopted() {
    kept = record_of(1, {"hearth", "dagda"});
    ServedGate gate(ports());
    const auto hearth = gate.wrap("hearth", store_of(*this));
    gate.start();
    settle();
    read(done_with(3));
    recovered("hearth", committed());
    EXPECT_TRUE(hearth->ready());
  }
  // Serves `space` on a gate that has read its sequence, and expects it held until it has recovered.
  void recovers_first(ServedGate& gate, const std::string& space) {
    EXPECT_FALSE(gate.fresh(space)) << "it may have been served here since the copy was made";
    const auto store = gate.wrap(space, store_of(*this));
    settle();
    EXPECT_FALSE(store->ready()) << "it votes against promises it has forgotten";
    ASSERT_EQ(recoveries.size(), 1u);
    EXPECT_TRUE(raises.empty()) << "it was named before it recovered";
    recovered(space, committed());
    if (!raises.empty()) raise(done_with(raises.front().first));
    EXPECT_TRUE(store->ready());
  }
};

TEST(ServedGate, ASpaceServedAfterTheRestoreWasTakenBackRecoversBeforeItVotes) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth", "dagda"});
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  fakes.recovered("hearth", committed());
  ASSERT_TRUE(hearth->ready());
  const auto dagda = gate.wrap("dagda", store_of(fakes));
  fakes.settle();
  EXPECT_FALSE(dagda->ready()) << "it votes against promises it has forgotten";
  ASSERT_EQ(fakes.recoveries.size(), 1u);
  EXPECT_TRUE(hearth->ready());
  fakes.recovered("dagda", committed());
  if (!fakes.raises.empty()) fakes.raise(done_with(fakes.raises.front().first));
  EXPECT_TRUE(dagda->ready());
}

TEST(ServedGate, ARestartDoesNotForgetWhichSpacesTheRestoreLeftBehind) {
  Adopted fakes;
  ServedGate gate(fakes.ports());
  const auto hearth = gate.wrap("hearth", store_of(fakes));
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  EXPECT_TRUE(hearth->ready()) << "it recovered before the restart";
  fakes.recovers_first(gate, "dagda");
}

// Served here after the copy was made, so the restored record does not name it.
TEST(ServedGate, ASpaceTheRestoredRecordLacksIsNotTakenForANewOne) {
  Adopted fakes;
  ServedGate gate(fakes.ports());
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  fakes.recovers_first(gate, "mimir");
}

// The way out for a space that cannot recover, a lone node's among them, is its operator's: it stays held, and is named.
TEST(ServedGate, ASpaceARestoredNodeCannotRecoverStaysHeldAndIsNamed) {
  Adopted fakes;
  ServedGate gate(fakes.ports());
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  const auto mimir = gate.wrap("mimir", store_of(fakes));
  fakes.settle();
  for (int i = 0; i < 2; ++i) {
    fakes.recovered("mimir", failed("no other node could be asked"));
    EXPECT_FALSE(mimir->ready());
    EXPECT_TRUE(fakes.raises.empty());
    ASSERT_EQ(gate.refused().size(), 1u);
    EXPECT_EQ(gate.refused()[0].space, "mimir");
    EXPECT_NE(gate.refused()[0].why.find("no other node could be asked"), std::string::npos);
    fakes.wait_out();
  }
  fakes.recovered("mimir", committed());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.stored.back(), restored_record(4, {"hearth", "mimir"}));
  fakes.raise(done_with(4));
  EXPECT_TRUE(mimir->ready());
}

// One recovery at a time for each space, though a second space is served while the first still recovers.
TEST(ServedGate, SpacesServedLaterByARestoredNodeEachRecoverOnce) {
  Adopted fakes;
  ServedGate gate(fakes.ports());
  gate.start();
  fakes.settle();
  fakes.read(done_with(3));
  const auto dagda = gate.wrap("dagda", store_of(fakes));
  fakes.settle();
  const auto mimir = gate.wrap("mimir", store_of(fakes));
  fakes.settle();
  ASSERT_EQ(fakes.recoveries.size(), 2u);
  fakes.recovered("dagda", committed());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.stored.back(), restored_record(4, {"hearth", "dagda"}));
  // The second recovers while the first's name is being agreed, and is named after it.
  fakes.recovered("mimir", committed());
  EXPECT_FALSE(mimir->ready());
  fakes.raise(done_with(4));
  EXPECT_TRUE(dagda->ready());
  EXPECT_FALSE(mimir->ready());
  ASSERT_EQ(fakes.raises.size(), 1u);
  EXPECT_EQ(fakes.raises[0].first, 5u);
  fakes.raise(done_with(5));
  EXPECT_TRUE(mimir->ready());
  EXPECT_TRUE(fakes.recoveries.empty());
}

TEST(ServedGate, WithNoRecordNothingIsHeldBack) {
  Fakes fakes;
  ServedGate gate(fakes.ports());
  const auto store = gate.wrap("hearth", store_of(fakes));
  EXPECT_TRUE(store->ready());
  gate.start();
  fakes.settle();
  EXPECT_TRUE(fakes.reads.empty());
  EXPECT_TRUE(gate.refused().empty());
}

TEST(ServedGate, AStoreOutlivingItsGateVotesNoMore) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  std::shared_ptr<agree::AcceptorStore> store;
  {
    ServedGate gate(fakes.ports());
    store = gate.wrap("hearth", store_of(fakes));
    gate.start();
    fakes.settle();
    fakes.read(done_with(1));
    EXPECT_TRUE(store->ready());
  }
  EXPECT_FALSE(store->ready());
}

TEST(ServedGate, AStepAnsweredAfterTheGateIsGoneDoesNothing) {
  Fakes fakes;
  fakes.kept = record_of(1, {"hearth"});
  std::shared_ptr<agree::AcceptorStore> store;
  {
    ServedGate gate(fakes.ports());
    store = gate.wrap("dagda", store_of(fakes));
    gate.start();
    fakes.settle();
  }
  fakes.read(done_with(1));
  EXPECT_TRUE(fakes.stored.empty());
  EXPECT_TRUE(fakes.raises.empty());
  EXPECT_FALSE(store->ready());
}

}  // namespace
}  // namespace dannan::placement
