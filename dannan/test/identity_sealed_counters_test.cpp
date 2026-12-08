//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Node-local rollback's first layer (the maintainer, 2026-11-14): counters that only go up,
// sealed beside custody, durable when advanced, lazily when noted (Dagda's review).

#include <gtest/gtest.h>

#include <cerrno>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>

#include "dannan/identity/sealed_counters.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

Secret key_of(uint8_t fill) { return Secret(std::vector<uint8_t>(32, fill)); }

// A value read back after the counters are opened again: what a restart sees.
uint64_t reopened(storage::FileSystem& files, const std::filesystem::path& state, std::string_view label, uint8_t fill = 1) {
  return SealedCounters(files, state, key_of(fill)).read(label);
}

TEST(SealedCounters, AnAdvanceIsDurableAndOnlyGoesUp) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  SealedCounters counters(files, dir.path(), key_of(1));
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 0u);
  counters.advance("dagda/heads/01/1", 5);
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 5u);
  EXPECT_EQ(reopened(files, dir.path(), "dagda/heads/01/1"), 5u);
  // Equal is nothing to do; lower is refused, naming the label and never a value.
  counters.advance("dagda/heads/01/1", 5);
  try {
    counters.advance("dagda/heads/01/1", 4);
    ADD_FAILURE() << "a counter went down";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("dagda/heads/01/1"), std::string::npos) << error.what();
    EXPECT_EQ(std::string(error.what()).find('5'), std::string::npos) << error.what();
  }
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 5u);
  EXPECT_THROW(counters.advance("", 1), std::invalid_argument);
  EXPECT_EQ(counters.path(), dir.path() / "identity" / "counters");
}

// Several in one durable write, checked all before any is taken.
TEST(SealedCounters, ABatchIsOneWriteAndAllOrNone) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  SealedCounters counters(files, dir.path(), key_of(1));
  counters.advance(std::map<std::string, uint64_t>{{"a", 1}, {"b", 2}});
  EXPECT_EQ(reopened(files, dir.path(), "a"), 1u);
  EXPECT_EQ(reopened(files, dir.path(), "b"), 2u);
  EXPECT_THROW(counters.advance(std::map<std::string, uint64_t>{{"a", 9}, {"b", 1}}), std::invalid_argument);
  EXPECT_EQ(counters.read("a"), 1u);
  EXPECT_EQ(reopened(files, dir.path(), "a"), 1u);
}

// A note is read at once and made durable at the next flush (Dagda: a counter one
// commit behind refuses nothing it should accept).
TEST(SealedCounters, ANoteIsDurableAtTheNextFlush) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  SealedCounters counters(files, dir.path(), key_of(1));
  EXPECT_FALSE(counters.flush());
  counters.advance("space", 3);
  counters.note("space", 7);
  EXPECT_EQ(counters.read("space"), 7u);
  EXPECT_EQ(reopened(files, dir.path(), "space"), 3u);
  EXPECT_THROW(counters.note("space", 6), std::invalid_argument);
  EXPECT_TRUE(counters.flush());
  EXPECT_EQ(reopened(files, dir.path(), "space"), 7u);
  EXPECT_FALSE(counters.flush());
}

// The file opens only under its key, and an altered file is refused, naming the path.
TEST(SealedCounters, OpensOnlyUnderItsKeyAndRefusesAnAlteredFile) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  {
    SealedCounters counters(files, dir.path(), key_of(1));
    counters.advance("x", 1);
  }
  try {
    SealedCounters other(files, dir.path(), key_of(2));
    ADD_FAILURE() << "opened under another key";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find((dir.path() / "identity" / "counters").string()), std::string::npos) << error.what();
  }
  {
    // The last byte flipped, not overwritten: it is the GCM tag's, random, and a fixed
    // value already there one time in 256 altered nothing (deb arm64 CI).
    std::fstream file(dir.path() / "identity" / "counters", std::ios::in | std::ios::out | std::ios::binary);
    file.seekg(-1, std::ios::end);
    const char last = static_cast<char>(file.get());
    file.seekp(-1, std::ios::end);
    file.put(static_cast<char>(last ^ 0x01));
  }
  EXPECT_THROW(SealedCounters(files, dir.path(), key_of(1)), std::runtime_error);
}

// Re-sealed under another key, every value (a noted one too) opens under that key and no longer
// under the old.
TEST(SealedCounters, RekeyedOpensOnlyUnderTheNewKey) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  {
    SealedCounters counters(files, dir.path(), key_of(1));
    counters.advance("a", 3);
    counters.note("b", 4);
    counters.rekey(key_of(2));
  }
  EXPECT_EQ(reopened(files, dir.path(), "a", 2), 3u);
  EXPECT_EQ(reopened(files, dir.path(), "b", 2), 4u);
  EXPECT_THROW(SealedCounters(files, dir.path(), key_of(1)), std::runtime_error);
}

// A counters file that cannot be looked at or read is refused, naming the path and the error,
// rather than taken as absent: a counter read as zero would accept a rollback.
TEST(SealedCounters, AFileThatCannotBeReadIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  {
    SealedCounters counters(disk, dir.path(), key_of(1));
    counters.advance("x", 1);
  }
  storage::FaultingFileSystem files(disk);
  const auto path = dir.path() / "identity" / "counters";
  for (const uint32_t operation : {uint32_t{storage::stating}, uint32_t{storage::opening_to_read}}) {
    const auto handle = files.arm({path, operation, EACCES});
    try {
      SealedCounters refused(files, dir.path(), key_of(1));
      ADD_FAILURE() << "opened a file it could not read";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(std::string(error.what()).find(path.string()), std::string::npos) << error.what();
      EXPECT_NE(std::string(error.what()).find("cannot be read"), std::string::npos) << error.what();
    }
    files.clear(handle);
  }
  EXPECT_EQ(reopened(files, dir.path(), "x"), 1u);
}

}  // namespace
}  // namespace dannan::identity
