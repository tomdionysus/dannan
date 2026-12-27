//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <cerrno>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_log.h"
#include "dannan/identity/durable_file.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/sim/disk.h"

// The chain and a member's votes on disk (the design's 4.1 and 4.8): what was answered on is there after
// any crash, and a file that may have lost a vote is refused.
namespace dannan::cluster {
namespace {

using test::sim::Disk;
using test::sim::Random;

const storage::Path log_path = "/state/chain";

Bytes text_bytes(const std::string& text) { return {text.begin(), text.end()}; }

Bytes following(const Chain& chain, const std::string& text) {
  const RecordHash previous = chain.version() == 0 ? RecordHash{} : *chain.hash_at(chain.version());
  return link_record({.version = chain.version() + 1, .previous = previous}, text_bytes(text));
}

StepState voted(uint64_t out_of, uint64_t counter, std::optional<Bytes> record) {
  NodeId node;
  node.bytes.back() = 7;
  const StepBallot ballot{.counter = counter, .node = node, .epoch = node};
  StepState step{.out_of = out_of, .promised = ballot, .accepted = {}};
  if (record) step.accepted = AcceptedStep{.ballot = ballot, .record = std::move(*record)};
  return step;
}

void make_state_directory(Disk& disk) {
  ASSERT_TRUE(disk.make_directories("/state").ok());
  ASSERT_TRUE(disk.sync_directory("/").ok());
}

std::vector<uint8_t> file_bytes(Disk& disk) { return storage::read_whole(disk, log_path).or_throw(); }

void put_file(Disk& disk, std::span<const uint8_t> bytes) {
  storage::OpenMode mode = storage::OpenMode::creating();
  mode.truncate = true;
  auto file = disk.open(log_path, mode).or_throw();
  ASSERT_TRUE(file->append(bytes).ok());
}

// Two records and a vote, as one member would keep them.
void keep_some(ChainLog& log) {
  ASSERT_TRUE(log.keep(following(log.chain(), "founded")).ok());
  const Bytes second = following(log.chain(), "second");
  ASSERT_TRUE(log.keep(voted(1, 3, second)).ok());
  ASSERT_TRUE(log.keep(second).ok());
  ASSERT_TRUE(log.keep(voted(2, 1, std::nullopt)).ok());
}

TEST(ClusterChainLog, ReadsBackWhatItKept) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  ChainLog log(disk, log_path);
  ASSERT_TRUE(log.open({}).ok());
  EXPECT_EQ(log.chain().version(), 0u);
  EXPECT_EQ(log.step(), StepState{});
  keep_some(log);
  const std::vector<Bytes> records = log.chain().above(0);
  ASSERT_EQ(records.size(), 2u);
  disk.crash();

  for (int again = 0; again < 2; ++again) {  // the second time, from the file the first wrote afresh
    ChainLog back(disk, log_path);
    ASSERT_TRUE(back.open({}).ok());
    EXPECT_EQ(back.chain().above(0), records);
    EXPECT_EQ(back.step(), voted(2, 1, std::nullopt));
  }
  ChainLog accepted(disk, log_path);
  ASSERT_TRUE(accepted.open({}).ok());
  const StepState vote = voted(2, 5, following(accepted.chain(), "third"));
  ASSERT_TRUE(accepted.keep(vote).ok());
  ChainLog back(disk, log_path);
  ASSERT_TRUE(back.open({}).ok());
  EXPECT_EQ(back.step(), vote);
}

NodeId drawn(uint8_t value) {
  NodeId mark;
  mark.bytes.fill(value);
  return mark;
}

// The disk's own mark tells a node that kept its votes from one that lost them.
TEST(ClusterChainLog, KeepsTheMarkItWasMadeWithForAsLongAsTheFileLasts) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  ChainLog log(disk, log_path);
  EXPECT_EQ(log.mark(), NodeId{});
  ASSERT_TRUE(log.open(drawn(1)).ok());
  EXPECT_EQ(log.mark(), drawn(1));
  disk.crash();
  {
    ChainLog empty(disk, log_path);
    ASSERT_TRUE(empty.open(drawn(2)).ok());
    EXPECT_EQ(empty.mark(), drawn(1)) << "kept before anything else was";
    keep_some(empty);
  }
  disk.crash();
  for (uint8_t again = 3; again < 5; ++again) {
    ChainLog back(disk, log_path);
    ASSERT_TRUE(back.open(drawn(again)).ok());
    EXPECT_EQ(back.mark(), drawn(1));
    EXPECT_EQ(back.chain().version(), 2u);
  }

  ASSERT_TRUE(disk.remove(log_path).ok());
  ChainLog anew(disk, log_path);
  ASSERT_TRUE(anew.open(drawn(5)).ok());
  EXPECT_EQ(anew.mark(), drawn(5));
  EXPECT_EQ(anew.chain().version(), 0u);
}

const storage::Path held_path = "/state/held";

// What tells a list that was lost from one that never was.
TEST(ClusterChainLog, AChainThatWasHeldAndIsGoneIsKnownByItsFounding) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  RecordHash founding;
  {
    ChainLog log(disk, log_path, held_path);
    ASSERT_TRUE(log.open(drawn(1)).ok());
    EXPECT_FALSE(log.lost()) << "none was held yet";
    EXPECT_FALSE(storage::read_whole(disk, held_path).ok());
    keep_some(log);
    founding = *log.chain().hash_at(1);
    EXPECT_FALSE(log.lost());
  }
  disk.crash();
  {
    ChainLog back(disk, log_path, held_path);
    ASSERT_TRUE(back.open(drawn(2)).ok());
    EXPECT_FALSE(back.lost()) << "it is there";
  }
  ASSERT_TRUE(disk.remove(log_path).ok());
  ChainLog anew(disk, log_path, held_path);
  ASSERT_TRUE(anew.open(drawn(3)).ok());
  EXPECT_EQ(anew.lost(), founding);
  keep_some(anew);
  EXPECT_FALSE(anew.lost()) << "it holds one again";
}

TEST(ClusterChainLog, ADamagedWordOfWhatWasHeldProvesNothing) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  for (const std::string& text : {std::string("not a founding\n"), std::string("abcd\n"), std::string(64, 'a'), std::string()}) {
    identity::durable_replace_file(held_path, text, disk);
    ChainLog log(disk, log_path, held_path);
    ASSERT_TRUE(log.open(drawn(1)).ok());
    EXPECT_FALSE(log.lost()) << text;
  }
}

// The power is cut at each operation in turn. What proves that a list was held is never there without the list,
// and is there after the next start wherever the list is.
TEST(ClusterChainLog, AListIsNeverSaidToHaveBeenHeldBeforeItWas) {
  uint64_t cut = 0;
  for (bool finished = false; !finished; ++cut) {
    ASSERT_LT(cut, 200u);
    for (uint64_t seed = 1; seed <= 8; ++seed) {
      Random random{seed};
      Disk disk{random};
      make_state_directory(disk);
      disk.cut_after(cut);
      {
        ChainLog log(disk, log_path, held_path);
        finished = log.open({}).ok() && log.keep(following(log.chain(), "founded")).ok() && storage::read_whole(disk, held_path).ok();
      }
      disk.crash(seed % 2 == 0);
      ChainLog back(disk, log_path, held_path);
      ASSERT_TRUE(back.open({}).ok()) << "cut at " << cut << ", seed " << seed;
      EXPECT_FALSE(back.lost()) << "cut at " << cut << ", seed " << seed;
      EXPECT_EQ(storage::read_whole(disk, held_path).ok(), back.chain().version() != 0) << "cut at " << cut << ", seed " << seed;
    }
  }
}

TEST(ClusterChainLog, AFileOfTwoMarksIsRefused) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  ASSERT_TRUE(ChainLog(disk, log_path).open(drawn(1)).ok());
  std::vector<uint8_t> twice = file_bytes(disk);
  const std::vector<uint8_t> once = twice;
  twice.insert(twice.end(), once.begin() + 8, once.end());
  put_file(disk, twice);
  EXPECT_FALSE(ChainLog(disk, log_path).open(drawn(2)).ok());
}

TEST(ClusterChainLog, OpeningLeavesOutSupersededVotes) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  ChainLog log(disk, log_path);
  ASSERT_TRUE(log.open({}).ok());
  ASSERT_TRUE(log.keep(following(log.chain(), "founded")).ok());
  ASSERT_TRUE(log.keep(voted(1, 1, std::nullopt)).ok());
  const size_t one_vote = file_bytes(disk).size();
  for (uint64_t counter = 2; counter < 50; ++counter) ASSERT_TRUE(log.keep(voted(1, counter, std::nullopt)).ok());
  EXPECT_GT(file_bytes(disk).size(), one_vote);
  ChainLog back(disk, log_path);
  ASSERT_TRUE(back.open({}).ok());
  EXPECT_EQ(file_bytes(disk).size(), one_vote);
  EXPECT_EQ(back.step(), voted(1, 49, std::nullopt));
}

TEST(ClusterChainLog, KeepsNothingBeforeItIsOpenedNorARecordThatDoesNotFollow) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  ChainLog log(disk, log_path);
  EXPECT_FALSE(log.keep(following(log.chain(), "founded")).ok());
  EXPECT_FALSE(log.keep(voted(1, 1, std::nullopt)).ok());
  EXPECT_EQ(log.chain().version(), 0u);
  EXPECT_EQ(log.step(), StepState{});
  ASSERT_TRUE(log.open({}).ok());
  ASSERT_TRUE(log.keep(following(log.chain(), "founded")).ok());
  const auto before = file_bytes(disk);
  const auto refused = log.keep(text_bytes("no record"));
  ASSERT_FALSE(refused.ok());
  EXPECT_EQ(refused.error().code, EINVAL);
  EXPECT_EQ(file_bytes(disk), before);
  EXPECT_TRUE(log.keep(following(log.chain(), "second")).ok()) << "a refused record breaks nothing";
}

// The power is cut at each operation in turn, the file torn or not: what `keep` said it kept is there, and
// at most the one entry it was keeping besides.
TEST(ClusterChainLog, WhatItSaidItKeptIsThereAfterACutAtAnyOperation) {
  uint64_t cut = 0;
  for (bool finished = false; !finished; ++cut) {
    ASSERT_LT(cut, 200u);
    for (uint64_t seed = 1; seed <= 8; ++seed) {
      Random random{seed};
      Disk disk{random};
      make_state_directory(disk);
      std::vector<Bytes> records;
      StepState step;
      std::optional<Bytes> record_under_way;
      std::optional<StepState> step_under_way;
      disk.cut_after(cut);
      const auto life = [&] {
        ChainLog log(disk, log_path);
        if (!log.open({}).ok()) return false;
        for (uint64_t version = 0; version < 3; ++version) {
          const Bytes record = following(log.chain(), "record " + std::to_string(version));
          step_under_way = voted(version, version + 1, record);
          if (!log.keep(*step_under_way).ok()) return false;
          step = *std::exchange(step_under_way, std::nullopt);
          record_under_way = record;
          if (!log.keep(record).ok()) return false;
          records.push_back(*std::exchange(record_under_way, std::nullopt));
        }
        return ChainLog(disk, log_path).open({}).ok();
      };
      finished = life();
      disk.crash(seed % 2 == 0);

      ChainLog back(disk, log_path);
      ASSERT_TRUE(back.open({}).ok()) << "cut at " << cut << ", seed " << seed;
      std::vector<Bytes> found = back.chain().above(0);
      if (record_under_way && found.size() == records.size() + 1) records.push_back(*record_under_way);
      EXPECT_EQ(found, records) << "cut at " << cut << ", seed " << seed;
      EXPECT_TRUE(back.step() == step || (step_under_way && back.step() == *step_under_way)) << "cut at " << cut << ", seed " << seed;
      EXPECT_TRUE(back.keep(following(back.chain(), "after")).ok());
    }
  }
}

TEST(ClusterChainLog, AFailedSyncKeepsNothingMoreUntilOpenedAnew) {
  for (uint64_t seed = 1; seed <= 8; ++seed) {
    Random random{seed};
    Disk disk{random};
    make_state_directory(disk);
    ChainLog log(disk, log_path);
    ASSERT_TRUE(log.open({}).ok());
    ASSERT_TRUE(log.keep(following(log.chain(), "founded")).ok());
    disk.fail_syncs_one_in(1);
    const auto failed = log.keep(voted(1, 1, std::nullopt));
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().kind, storage::ErrorClass::io);
    EXPECT_FALSE(ChainLog(disk, log_path).open({}).ok());
    disk.fail_syncs_one_in(0);
    EXPECT_FALSE(log.keep(voted(1, 2, std::nullopt)).ok()) << "the disk says good again, and is not believed";
    EXPECT_FALSE(log.keep(following(log.chain(), "second")).ok());
    EXPECT_EQ(log.step(), StepState{});
    EXPECT_EQ(log.chain().version(), 1u);

    ASSERT_TRUE(log.open({}).ok());
    const StepState found = log.step();
    const Chain chain = log.chain();
    disk.crash();
    ChainLog back(disk, log_path);
    ASSERT_TRUE(back.open({}).ok());
    EXPECT_EQ(back.step(), found) << "what opening read, it made durable";
    EXPECT_EQ(back.chain().above(0), chain.above(0));
  }
}

TEST(ClusterChainLog, AnEntryCutShortIsDroppedAndAnyOtherDamageIsRefused) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  size_t before_last = 0;
  std::vector<uint8_t> whole;
  {
    ChainLog log(disk, log_path);
    ASSERT_TRUE(log.open({}).ok());
    keep_some(log);
    before_last = file_bytes(disk).size();
    ASSERT_TRUE(log.keep(voted(2, 9, std::nullopt)).ok());
    whole = file_bytes(disk);
  }
  for (size_t size = before_last; size < whole.size(); ++size) {
    put_file(disk, std::span(whole).first(size));
    ChainLog log(disk, log_path);
    ASSERT_TRUE(log.open({}).ok()) << size;
    EXPECT_EQ(log.step(), voted(2, 1, std::nullopt)) << size;
    EXPECT_EQ(log.chain().version(), 2u) << size;
  }
  for (size_t at = 0; at < whole.size(); ++at) {
    std::vector<uint8_t> damaged = whole;
    damaged[at] ^= 0x10;
    put_file(disk, damaged);
    ChainLog log(disk, log_path);
    const auto opened = log.open({});
    ASSERT_FALSE(opened.ok()) << "byte " << at;
    EXPECT_EQ(opened.error().code, EBADMSG);
    EXPECT_EQ(file_bytes(disk), damaged) << "a refused file is left as it is";
    EXPECT_FALSE(log.keep(voted(2, 10, std::nullopt)).ok());
  }
  put_file(disk, std::span(whole).first(5));  // too short for the file's own mark
  EXPECT_FALSE(ChainLog(disk, log_path).open({}).ok());
}

TEST(ClusterChainLog, AFileThatCannotBeReadOrReplacedIsNotTakenForNone) {
  Random random{1};
  Disk disk{random};
  make_state_directory(disk);
  {
    ChainLog log(disk, log_path);
    ASSERT_TRUE(log.open({}).ok());
    keep_some(log);
  }
  storage::FaultingFileSystem files(disk);
  for (const uint32_t operation : {storage::opening_to_read, storage::opening_to_write, storage::renaming, storage::syncing_directories}) {
    const uint64_t fault = files.arm({.under = "/state", .operations = operation, .code = EIO, .from_offset = 0});
    ChainLog log(files, log_path);
    const auto opened = log.open({});
    ASSERT_FALSE(opened.ok()) << operation;
    EXPECT_EQ(opened.error().code, EIO);
    EXPECT_FALSE(log.keep(voted(2, 3, std::nullopt)).ok());
    files.clear(fault);
    ASSERT_TRUE(log.open({}).ok()) << operation;
    EXPECT_EQ(log.chain().version(), 2u);
    EXPECT_EQ(log.step(), voted(2, 1, std::nullopt));
  }
}

TEST(ClusterChainLog, AFullDiskIsSaidAsItIs) {
  Random random{1};
  Disk disk{random, 600};
  make_state_directory(disk);
  ChainLog log(disk, log_path);
  ASSERT_TRUE(log.open({}).ok());
  ASSERT_TRUE(log.keep(following(log.chain(), "founded")).ok());
  const auto full = log.keep(following(log.chain(), std::string(600, 'x')));
  ASSERT_FALSE(full.ok());
  EXPECT_EQ(full.error().kind, storage::ErrorClass::no_room);
  EXPECT_EQ(log.chain().version(), 1u);
}

}  // namespace
}  // namespace dannan::cluster
