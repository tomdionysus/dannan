//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The served-spaces record (TODO/2026-12-24-placement.md, part 1): the spaces a node's id has served, kept beside the
// id, made empty before an id is drawn, a space named before it is first served, its sequence never lowered. An id
// with no record has an unknown past.

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <fstream>
#include <stdexcept>
#include <string>

#include "dannan/identity/node_identity.h"
#include "dannan/identity/served_spaces.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/sim/disk.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

TEST(ServedSpaces, NamingASpaceRaisesTheSequenceOnce) {
  const ServedSpaces empty;
  EXPECT_EQ(empty.sequence, 0u);
  EXPECT_FALSE(empty.names("dannan.roster"));
  const auto one = empty.with("dannan.roster");
  EXPECT_EQ(one.sequence, 1u);
  EXPECT_TRUE(one.names("dannan.roster"));
  EXPECT_FALSE(one.names("hearth"));
  EXPECT_EQ(one.with("dannan.roster"), one);
  const auto two = one.with("hearth");
  EXPECT_EQ(two.sequence, 2u);
  EXPECT_TRUE(two.names("dannan.roster"));
  EXPECT_TRUE(two.names("hearth"));
}

TEST(ServedSpaces, ANameThatCannotBeKeptIsRefused) {
  const ServedSpaces empty;
  EXPECT_THROW((void)empty.with(""), std::invalid_argument);
  EXPECT_THROW((void)empty.with("a\nb"), std::invalid_argument);
  EXPECT_THROW((void)empty.with("a\rb"), std::invalid_argument);
  EXPECT_THROW((void)empty.with(std::string("a\0b", 3)), std::invalid_argument);
}

// The way back from a restore: the agreed sequence is taken in, never a lower one, and the record says it was restored.
TEST(ServedSpaces, AdoptingRaisesTheSequenceAndNeverLowersIt) {
  const auto two = ServedSpaces{}.with("a").with("b");
  EXPECT_FALSE(two.restored);
  EXPECT_EQ(two.adopting(5, {"a", "b"}).sequence, 5u);
  EXPECT_EQ(two.adopting(5, {"a", "b"}).spaces, two.spaces);
  EXPECT_TRUE(two.adopting(5, {"a", "b"}).restored);
  EXPECT_EQ(two.adopting(1, {"a", "b"}).sequence, 2u);
}

// A name left in the record votes, so only what has recovered is left; what recovered unnamed is not named here, since
// naming raises the sequence.
TEST(ServedSpaces, AdoptingKeepsOnlyTheNamesThatHaveRecovered) {
  const auto two = ServedSpaces{}.with("a").with("b");
  EXPECT_EQ(two.adopting(5, {"b", "c"}).spaces, std::set<std::string>{"b"});
  EXPECT_TRUE(two.adopting(5, {}).spaces.empty());
}

TEST(ServedSpaces, ARecordOnceRestoredStaysSo) {
  const auto back = ServedSpaces{}.with("a").adopting(5, {"a"});
  EXPECT_TRUE(back.with("b").restored);
  EXPECT_EQ(back.with("b").sequence, 6u);
  EXPECT_TRUE(back.adopting(9, {"a"}).restored);
}

// Loading is a read: nothing there is an empty answer, and nothing is made for it.
TEST(ServedSpaces, LoadingFindsNothingAndMakesNothing) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  EXPECT_FALSE(load_served_spaces(state, files));
  EXPECT_FALSE(std::filesystem::exists(state));
}

TEST(ServedSpaces, AStoredRecordReadsBackTheSameAndIsTheOwnersAlone) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto state = dir.path() / "state";
  const auto record = ServedSpaces{}.with("dannan.roster").with("hearth.blobs").adopting(7, {"dannan.roster", "hearth.blobs"});
  store_served_spaces(state, record, files);
  EXPECT_EQ(load_served_spaces(state, files), record);
  const auto empty = ServedSpaces{}.adopting(3, {});
  store_served_spaces(state, empty, files);
  EXPECT_EQ(load_served_spaces(state, files), empty);
  store_served_spaces(state, ServedSpaces{}, files);
  EXPECT_EQ(load_served_spaces(state, files), ServedSpaces{});
  struct stat info{};
  ASSERT_EQ(::stat((state / "served-spaces").c_str(), &info), 0);
  EXPECT_EQ(info.st_mode & 0777, 0600u);
}

// A file that is not a whole record is refused, never read as a smaller one: a smaller one would let a store vote
// empty where it promised.
TEST(ServedSpaces, AFileThatIsNotARecordIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  store_served_spaces(dir.path(), ServedSpaces{}.with("a"), files);
  std::string good;
  {
    std::ifstream input(dir.path() / "served-spaces");
    good.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }
  ASSERT_FALSE(good.empty());
  const std::string bad[] = {
      "",
      "not a record\n",
      good.substr(0, good.size() - 1),
      good + "junk\n",
      good + good.substr(good.find("space ")),
      good + "restored\n",
      "dannan-served-spaces 1\nsequence 1\nrestored\nrestored\n",
      "dannan-served-spaces 1\nrestored\nsequence 1\n",
  };
  for (const auto& text : bad) {
    std::ofstream(dir.path() / "served-spaces", std::ios::trunc) << text;
    EXPECT_THROW(load_served_spaces(dir.path(), files), std::runtime_error) << text;
  }
}

// The record is made empty before an id is drawn, so an id always has one unless it is older than the record: such
// an id's past is unknown, and nothing is made up for it.
TEST(ServedSpaces, TheRecordIsMadeEmptyBeforeAnIdIsDrawnAndNeverForAnOldId) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  test::SeededEntropy entropy(1);
  const auto fresh = dir.path() / "fresh";
  load_or_create_node_id(fresh, files, entropy);
  EXPECT_EQ(load_served_spaces(fresh, files), ServedSpaces{});
  store_served_spaces(fresh, ServedSpaces{}.with("a"), files);
  load_or_create_node_id(fresh, files, entropy);
  EXPECT_EQ(load_served_spaces(fresh, files), ServedSpaces{}.with("a"));

  const auto old = dir.path() / "old";
  std::filesystem::create_directories(old);
  std::ofstream(old / "node-id") << "00112233445566778899aabbccddeeff\n";
  load_or_create_node_id(old, files, entropy);
  EXPECT_FALSE(load_served_spaces(old, files));
}

// A crash at every operation of a first start: wherever it falls, an id on disk has its empty record beside it.
TEST(ServedSpaces, ACrashAtEveryStepOfAFirstStartLeavesNoIdWithoutItsRecord) {
  bool finished = false;
  for (uint64_t cut = 0; !finished && cut < 200; ++cut) {
    test::sim::Random random{cut + 1};
    test::sim::Disk disk{random};
    test::SeededEntropy entropy(1);
    disk.cut_after(cut);
    try {
      load_or_create_node_id("/state", disk, entropy);
      finished = !disk.is_cut();
    } catch (const std::exception&) {
    }
    disk.crash(true);
    if (load_node_id("/state", disk)) {
      EXPECT_EQ(load_served_spaces("/state", disk), ServedSpaces{}) << "cut " << cut;
    }
    load_or_create_node_id("/state", disk, entropy);
    EXPECT_EQ(load_served_spaces("/state", disk), ServedSpaces{}) << "cut " << cut;
  }
  EXPECT_TRUE(finished);
}

}  // namespace
}  // namespace dannan::identity
