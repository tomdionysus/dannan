//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The durable acceptor store (TODO/2026-12-24-placement.md, part 0), from agreement.h's contract: a keep answered is
// kept across a crash at any point after it, a keep refused changes nothing, what is read back needs no codec,
// state lost is never voted with, and every completion is posted. The crashes are the simulated disk's, at every
// operation that changes something, torn and not.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/file_store.h"
#include "dannan/test/fixtures/sim/disk.h"

namespace dannan::agree {
namespace {

Name name(std::string_view text) { return Name(text.begin(), text.end()); }
Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

Ballot ballot(uint64_t counter) {
  Ballot b;
  b.counter = counter;
  b.node.bytes[0] = 1;
  return b;
}

AcceptorState whole(uint64_t at, std::string_view value) {
  AcceptorState state;
  state.promised = ballot(at);
  state.accepted = ballot(at);
  state.changed_at = ballot(at);
  state.value = bytes(value);
  state.has_value = true;
  state.set_version = 1;
  return state;
}

AcceptorState delta(uint64_t at, uint64_t base, std::string_view more) {
  AcceptorState state = whole(at, "");
  state.value.reset();
  state.delta = bytes(more);
  state.base = ballot(base);
  return state;
}

Held held_of(std::vector<std::pair<Name, AcceptorState>> entries, Ballot floor = {}) {
  Held held;
  held.floor = floor;
  held.slot.served = ReplicaSet::of({identity::NodeId{}}, 1);
  for (auto& [n, state] : entries) {
    held.names.push_back(n);
    held.states.push_back(std::move(state));
  }
  return held;
}

// A codec that appends a delta to the value.
MemoryStore::Codec appending() {
  MemoryStore::Codec codec;
  codec.apply = [](const Bytes& value, const Bytes& more) -> std::optional<Bytes> {
    Bytes out = value;
    out.insert(out.end(), more.begin(), more.end());
    return out;
  };
  return codec;
}

class FileStoreTest : public ::testing::Test {
 protected:
  std::unique_ptr<FileStore> open(bool ready_if_empty = true, uint64_t snapshot_after = 4u * 1024 * 1024, MemoryStore::Codec codec = {}) {
    FileStoreOptions options;
    options.directory = directory;
    options.ready_if_empty = ready_if_empty;
    options.snapshot_after = snapshot_after;
    options.codec = std::move(codec);
    return std::make_unique<FileStore>(io.get_executor(), disk, std::move(options));
  }
  void run() {
    io.restart();
    io.run();
  }
  AcceptorStore::Kept keep(FileStore& store, Slot slot, const Held& held) {
    std::optional<AcceptorStore::Kept> out;
    store.keep(slot, held, [&](AcceptorStore::Kept kept) { out = std::move(kept); });
    run();
    EXPECT_TRUE(out.has_value());
    return out.value_or(AcceptorStore::Kept{});
  }
  Held load(FileStore& store, Slot slot, std::vector<Name> names) {
    std::optional<Held> out;
    store.load(slot, names, false, true, [&](Held held) { out = std::move(held); });
    run();
    EXPECT_TRUE(out.has_value());
    return out.value_or(Held{});
  }
  std::optional<Bytes> value_of(FileStore& store, Slot slot, std::string_view n) {
    const auto held = load(store, slot, {name(n)});
    return held.states.at(0).value;
  }
  Bytes read(const std::string& file) { return storage::read_whole(disk, directory / file).or_throw(); }
  void write(const std::string& file, const Bytes& content) {
    auto handle = disk.open(directory / file, storage::OpenMode::creating()).or_throw();
    handle->truncate(0).or_throw();
    (void)handle->write_at(0, content).or_throw();
    handle->sync().or_throw();
    handle->close().or_throw();
  }

  boost::asio::io_context io;
  test::sim::Random random{1};
  test::sim::Disk disk{random};
  storage::Path directory{"/state/agree/roster"};
};

TEST_F(FileStoreTest, AKeepAnsweredSurvivesACrash) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 3, held_of({{name("a"), whole(1, "one")}, {name("b"), whole(1, "two")}})).kept);
  store.reset();
  disk.crash();
  store = open(false);
  EXPECT_TRUE(store->ready());
  EXPECT_EQ(value_of(*store, 3, "a"), bytes("one"));
  EXPECT_EQ(value_of(*store, 3, "b"), bytes("two"));
  EXPECT_EQ(store->state(3, name("a"))->set_version, 1u);
}

TEST_F(FileStoreTest, AnEmptyDirectoryVotesOnlyWhenTold) {
  EXPECT_TRUE(open(true)->ready());
  disk.crash();
  storage::Path other{"/state/agree/other"};
  directory = other;
  auto store = open(false);
  EXPECT_FALSE(store->ready());
  store->caught_up();
  EXPECT_TRUE(store->ready());
}

TEST_F(FileStoreTest, TheSlotRecordTheFloorsAndTheSpaceFloorAreKept) {
  auto store = open();
  auto held = held_of({{name("a"), whole(2, "x")}}, ballot(7));
  held.slot.pending_from = ReplicaSet::of({identity::NodeId{}}, 0);
  held.slot.promised = ballot(5);
  held.slot.stamp_floor = 99;
  held.slot.forget_floor = ballot(4);
  ASSERT_TRUE(keep(*store, 1, held).kept);
  store.reset();
  disk.crash();
  store = open(false);
  const auto back = load(*store, 1, {name("a")});
  EXPECT_EQ(back.slot, held.slot);
  EXPECT_EQ(back.floor, ballot(7));
  std::vector<std::pair<Slot, SlotState>> records;
  store->records([&](auto r) { records = std::move(r); });
  run();
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].first, 1u);
  EXPECT_EQ(records[0].second, held.slot);
}

TEST_F(FileStoreTest, ADeltaIsKeptAsItsResultSoReadingBackNeedsNoCodec) {
  auto store = open(true, 4u * 1024 * 1024, appending());
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "ab")}})).kept);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), delta(2, 1, "cd")}})).kept);
  store.reset();
  disk.crash();
  store = open(false);  // no codec
  EXPECT_TRUE(store->ready());
  EXPECT_EQ(value_of(*store, 0, "a"), bytes("abcd"));
}

TEST_F(FileStoreTest, ARefusedKeepWritesNothing) {
  auto store = open(true, 4u * 1024 * 1024, appending());
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "ab")}})).kept);
  const auto refused = keep(*store, 0, held_of({{name("a"), delta(3, 2, "zz")}}));  // the base is not held
  EXPECT_FALSE(refused.kept);
  EXPECT_EQ(refused.need_whole, std::vector<size_t>{0});
  EXPECT_TRUE(store->ready());
  store.reset();
  disk.crash();
  store = open(false);
  EXPECT_EQ(value_of(*store, 0, "a"), bytes("ab"));
}

TEST_F(FileStoreTest, AnErasedNameStaysErased) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}, {name("b"), whole(1, "y")}})).kept);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), AcceptorState{}}})).kept);
  store.reset();
  disk.crash();
  store = open(false);
  EXPECT_FALSE(store->state(0, name("a")).has_value());
  EXPECT_EQ(value_of(*store, 0, "b"), bytes("y"));
}

TEST_F(FileStoreTest, ASnapshotEmptiesTheLogAndReadsBack) {
  auto store = open(true, 1);
  for (int i = 0; i < 5; ++i)
    ASSERT_TRUE(keep(*store, static_cast<Slot>(i % 2), held_of({{name("n" + std::to_string(i)), whole(1 + i, "v" + std::to_string(i))}})).kept);
  EXPECT_EQ(store->snapshots(), 5u);
  EXPECT_TRUE(read("log").empty());
  store.reset();
  disk.crash();
  store = open(false);
  EXPECT_TRUE(store->ready());
  for (int i = 0; i < 5; ++i) EXPECT_EQ(value_of(*store, static_cast<Slot>(i % 2), "n" + std::to_string(i)), bytes("v" + std::to_string(i)));
}

TEST_F(FileStoreTest, ARecordLeftBesideANewerSnapshotIsNotReadAgain) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "old")}})).kept);
  store.reset();
  const auto old_log = read("log");
  store = open(true, 1);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(2, "new")}})).kept);
  ASSERT_EQ(store->snapshots(), 1u);
  store.reset();
  // A crash between the snapshot's rename and the log's truncation leaves the old records in place.
  write("log", old_log);
  store = open(false);
  EXPECT_TRUE(store->ready());
  EXPECT_EQ(value_of(*store, 0, "a"), bytes("new"));
}

TEST_F(FileStoreTest, ABadRecordWithMoreAfterItIsStateLost) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("b"), whole(2, "y")}})).kept);
  store.reset();
  auto log = read("log");
  ASSERT_FALSE(log.empty());
  log[log.size() / 4] ^= 0x40;  // inside the first record
  write("log", log);
  store = open(false);
  EXPECT_FALSE(store->ready());
  store->caught_up();
  EXPECT_TRUE(store->ready());
}

TEST_F(FileStoreTest, ABadSnapshotIsStateLost) {
  auto store = open(true, 1);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  store.reset();
  auto snapshot = read("snapshot");
  ASSERT_FALSE(snapshot.empty());
  snapshot[snapshot.size() / 2] ^= 0x01;
  write("snapshot", snapshot);
  EXPECT_FALSE(open(true)->ready());
}

TEST_F(FileStoreTest, ACutLastRecordIsDroppedAndTheStoreStillVotes) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  ASSERT_TRUE(keep(*store, 0, held_of({{name("b"), whole(2, "y")}})).kept);
  store.reset();
  auto log = read("log");
  ASSERT_GT(log.size(), 3u);
  log.resize(log.size() - 3);
  write("log", log);
  store = open(false);
  EXPECT_TRUE(store->ready());
  EXPECT_EQ(value_of(*store, 0, "a"), bytes("x"));
  EXPECT_FALSE(store->state(0, name("b")).has_value());
  // The next record follows the cut, not the torn bytes.
  ASSERT_TRUE(keep(*store, 0, held_of({{name("c"), whole(3, "z")}})).kept);
  store.reset();
  store = open(false);
  EXPECT_TRUE(store->ready());
  EXPECT_EQ(value_of(*store, 0, "c"), bytes("z"));
}

// before_first_keep (0.16.0, the roster mark): called once, before the store's first record is written, so whatever
// it marks is durable before any keep is answered; a refused keep writes nothing and does not call it.
TEST_F(FileStoreTest, TheFirstKeepIsMarkedOnceBeforeItIsWritten) {
  int calls = 0;
  size_t log_then = 0;
  FileStoreOptions options;
  options.directory = directory;
  options.codec = appending();
  options.before_first_keep = [&] {
    ++calls;
    try {
      log_then = read("log").size();
    } catch (const std::exception&) {
      log_then = 0;
    }
  };
  auto store = std::make_unique<FileStore>(io.get_executor(), disk, std::move(options));
  EXPECT_FALSE(keep(*store, 0, held_of({{name("a"), delta(3, 2, "zz")}})).kept);  // refused: the base is not held
  EXPECT_EQ(calls, 0) << "a refused keep binds nothing, so it needs no mark";
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(log_then, 0u) << "the mark came after a record was written";
  ASSERT_TRUE(keep(*store, 0, held_of({{name("b"), whole(2, "y")}})).kept);
  EXPECT_EQ(calls, 1);
}

// A mark that cannot be made: the keep is not kept, nothing is written, and the store votes no more.
TEST_F(FileStoreTest, AFirstKeepThatCannotBeMarkedIsNotKept) {
  FileStoreOptions options;
  options.directory = directory;
  options.before_first_keep = [] { throw std::runtime_error("no room"); };
  auto store = std::make_unique<FileStore>(io.get_executor(), disk, std::move(options));
  EXPECT_FALSE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  EXPECT_FALSE(store->ready());
  store.reset();
  disk.crash();
  store = open(false);
  EXPECT_FALSE(value_of(*store, 0, "a").has_value());
}

TEST_F(FileStoreTest, AFailedSyncAnswersNotKeptAndTheStoreStopsVoting) {
  auto store = open();
  ASSERT_TRUE(keep(*store, 0, held_of({{name("a"), whole(1, "x")}})).kept);
  disk.fail_syncs_one_in(1);
  EXPECT_FALSE(keep(*store, 0, held_of({{name("b"), whole(2, "y")}})).kept);
  EXPECT_FALSE(store->ready());
  disk.fail_syncs_one_in(0);
  EXPECT_FALSE(keep(*store, 0, held_of({{name("c"), whole(3, "z")}})).kept);
  store->caught_up();
  EXPECT_FALSE(store->ready());
}

TEST_F(FileStoreTest, ASecondStoreOnTheDirectoryIsRefused) {
  auto store = open();
  EXPECT_THROW(open(), storage::StorageError);
}

TEST_F(FileStoreTest, CompletionsArePostedNeverCalledInline) {
  auto store = open();
  bool called = false;
  store->keep(0, held_of({{name("a"), whole(1, "x")}}), [&](AcceptorStore::Kept) { called = true; });
  EXPECT_FALSE(called);
  run();
  EXPECT_TRUE(called);
  called = false;
  store->load(0, std::vector<Name>{name("a")}, false, true, [&](Held) { called = true; });
  EXPECT_FALSE(called);
  run();
  EXPECT_TRUE(called);
}

// The power cut at each operation in turn, torn and not, across keeps and snapshots: every keep answered kept is read
// back, and the store reads back whole, so it votes.
TEST_F(FileStoreTest, ACrashAtEveryWriteLosesNoKeepAnswered) {
  const auto script = [&](FileStore& store, std::map<std::string, std::string>& answered) {
    for (int i = 0; i < 8; ++i) {
      const auto n = "n" + std::to_string(i % 5);
      const auto v = "v" + std::to_string(i);
      if (keep(store, static_cast<Slot>(i % 3), held_of({{name(n), whole(1 + i, v)}})).kept) answered[n] = v;
    }
  };
  uint64_t total = 0;
  {
    std::map<std::string, std::string> answered;
    auto store = open(true, 200);
    script(*store, answered);
    total = disk.operations();
  }
  ASSERT_GT(total, 20u);
  RecordProperty("cut_points", static_cast<int>(total));
  for (uint64_t cut = 1; cut <= total; ++cut)
    for (const bool tear : {false, true}) {
      SCOPED_TRACE("cut after " + std::to_string(cut) + (tear ? ", torn" : ""));
      directory = "/state/agree/cut-" + std::to_string(cut) + (tear ? "-t" : "");
      std::map<std::string, std::string> answered;
      {
        auto store = open(true, 200);
        disk.cut_after(cut);
        script(*store, answered);
      }
      disk.crash(tear);
      auto store = open(false, 200);
      EXPECT_TRUE(store->ready() || answered.empty());
      // A name is written in more than one slot; the last answered for it is in some slot.
      for (const auto& [n, v] : answered) {
        bool found = false;
        for (Slot s = 0; s < 3; ++s)
          if (const auto got = store->state(s, name(n)); got && got->value == bytes(v)) found = true;
        EXPECT_TRUE(found) << n << " = " << v;
      }
    }
}

}  // namespace
}  // namespace dannan::agree
