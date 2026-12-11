//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The hybrid clock's ceiling where a node keeps it without custody: one plain file, its format that
// of every release since 0.9.0, read by the node and by dannan-custody ceiling. A file that is there
// and says nothing is never taken for no ceiling, as a node starting from none could repeat a stamp.

#include <gtest/gtest.h>

#include <cerrno>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

#include "dannan/identity/clock_ceiling.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

void put(const std::filesystem::path& state, const std::string& text) {
  std::filesystem::create_directories(state / "clock");
  std::ofstream(state / "clock" / "hlc-ceiling", std::ios::binary) << text;
}

// The call's error, which names the file.
std::string refusal(storage::FileSystem& files, const std::filesystem::path& state) {
  try {
    (void)read_clock_ceiling(files, state);
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find(clock_ceiling_file(state).string()), std::string::npos) << error.what();
    return error.what();
  }
  ADD_FAILURE() << "read, and should not have been";
  return {};
}

TEST(ClockCeiling, IsReadBackAsWritten) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  EXPECT_FALSE(read_clock_ceiling(files, dir.path()));
  EXPECT_TRUE(std::filesystem::is_empty(dir.path())) << "reading made something";
  for (const uint64_t value : {uint64_t{0}, uint64_t{1'765'000'000'000}, std::numeric_limits<uint64_t>::max()}) {
    write_clock_ceiling(files, dir.path(), value);
    EXPECT_EQ(read_clock_ceiling(files, dir.path()), value);
  }
}

// The format on disk is every earlier release's: a number and a line end.
TEST(ClockCeiling, TheFileIsANumberAndALineEnd) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  write_clock_ceiling(files, dir.path(), 1'765'000'000'000);
  std::ifstream input(dir.path() / "clock" / "hlc-ceiling", std::ios::binary);
  EXPECT_EQ(std::string((std::istreambuf_iterator<char>(input)), {}), "1765000000000\n");
  put(dir.path(), "42\n");
  EXPECT_EQ(read_clock_ceiling(files, dir.path()), 42u);
}

TEST(ClockCeiling, AFileThatIsNotOneIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  for (const std::string text : {"", "\n", "soon\n", "42", "42\n\n", "42 \n", " 42\n", "-1\n", "18446744073709551616\n"}) {
    SCOPED_TRACE(text);
    put(dir.path(), text);
    EXPECT_NE(refusal(files, dir.path()).find("is not a ceiling"), std::string::npos);
  }
}

TEST(ClockCeiling, AFileThatCannotBeReadIsNotTakenAsAbsent) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  put(dir.path(), "42\n");
  files.arm({clock_ceiling_file(dir.path()), storage::opening_to_read, EACCES});
  EXPECT_NE(refusal(files, dir.path()).find("cannot be read"), std::string::npos);
}

TEST(ClockCeiling, AWriteThatFailsThrowsAndLeavesTheOldValue) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  write_clock_ceiling(files, dir.path(), 42);
  const auto full = files.arm({dir.path() / "clock", storage::writing, ENOSPC});
  EXPECT_ANY_THROW(write_clock_ceiling(files, dir.path(), 43));
  files.clear(full);
  EXPECT_EQ(read_clock_ceiling(files, dir.path()), 42u);
}

}  // namespace
}  // namespace dannan::identity
