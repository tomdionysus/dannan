//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The faulting file system (0.15.0, Dagda's ask): a refusal injected by path and operation, so a
// test of an error path needs neither chmod nor root. What it refuses, it refuses as the POSIX
// adapter would, with the errno's class; everything else, and every file already open, passes.

#include <gtest/gtest.h>

#include <cerrno>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::storage {
namespace {

std::span<const uint8_t> bytes(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

void put(FileSystem& fs, const Path& path, const std::string& text) {
  auto file = std::move(fs.open(path, OpenMode::creating())).or_throw();
  ASSERT_TRUE(file->write_at(0, bytes(text)));
}

// One operation, with the error it gives when refused: what it was doing, and to which path.
struct Operation {
  const char* label;
  uint32_t bit;
  std::function<std::optional<Error>(FileSystem&)> call;
  std::string expected_operation;
  Path expected_path;
};

template <class T>
std::optional<Error> failure_of(const Result<T>& result) {
  if (result) return std::nullopt;
  return result.error();
}

// Every operation, each on a path under `root` that it would otherwise succeed on.
std::vector<Operation> every_operation_under(const Path& root) {
  const auto file = root / "file";
  const auto other = root / "other";
  return {
      {"open to read", opening_to_read, [=](FileSystem& fs) { return failure_of(fs.open(file, OpenMode::reading())); }, "open", file},
      {"open to write", opening_to_write, [=](FileSystem& fs) { return failure_of(fs.open(file, OpenMode::writing())); }, "open", file},
      {"rename", renaming, [=](FileSystem& fs) { return failure_of(fs.rename(file, other)); }, "rename to " + other.string() + " from", file},
      {"link", linking, [=](FileSystem& fs) { return failure_of(fs.link(file, other)); }, "link", other},
      {"remove", removing, [=](FileSystem& fs) { return failure_of(fs.remove(file)); }, "remove", file},
      {"list", listing, [=](FileSystem& fs) { return failure_of(fs.list(root)); }, "list", root},
      {"stat", stating, [=](FileSystem& fs) { return failure_of(fs.stat(file)); }, "stat", file},
      {"make directories", making_directories, [=](FileSystem& fs) { return failure_of(fs.make_directories(root / "made")); }, "make directory", root / "made"},
      {"sync a directory", syncing_directories, [=](FileSystem& fs) { return failure_of(fs.sync_directory(root)); }, "open directory", root},
      {"sync all", syncing_all, [=](FileSystem& fs) { return failure_of(fs.sync_all(file)); }, "open", file},
      {"space", measuring_space, [=](FileSystem& fs) { return failure_of(fs.space(file)); }, "space", file},
      {"lock", locking, [=](FileSystem& fs) { return failure_of(fs.lock(root / "lock")); }, "open lock", root / "lock"},
  };
}

// The fixture a fresh directory gives each operation: a file to read, rename, link and remove.
void prepare(FileSystem& fs, const Path& root) {
  (void)fs.remove(root / "other");
  (void)fs.remove(root / "made");
  put(fs, root / "file", "contents");
}

// Each operation is refused by its own bit, with the fault's errno and class, naming what it was
// doing and the path; no other bit refuses it; and with nothing armed it goes through.
TEST(FaultingFileSystem, RefusesEachOperationByItsOwnBitAlone) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto operations = every_operation_under(dir.path());
  uint32_t covered = 0;
  for (const auto& operation : operations) {
    SCOPED_TRACE(operation.label);
    covered |= operation.bit;
    prepare(disk, dir.path());
    const auto handle = fs.arm({dir.path(), operation.bit, EACCES});
    const auto refused = operation.call(fs);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->code, EACCES);
    EXPECT_EQ(refused->kind, ErrorClass::denied);
    EXPECT_EQ(refused->operation, operation.expected_operation);
    EXPECT_EQ(refused->path, operation.expected_path);
    fs.clear(handle);
    // Every other bit leaves it alone.
    prepare(disk, dir.path());
    const auto others = fs.arm({dir.path(), every_operation & ~operation.bit, EACCES});
    EXPECT_FALSE(operation.call(fs).has_value()) << "refused by another operation's bit";
    fs.clear(others);
    prepare(disk, dir.path());
    EXPECT_FALSE(operation.call(fs).has_value()) << "refused with nothing armed";
  }
  EXPECT_EQ(covered, static_cast<uint32_t>(every_operation));
}

// The composites are what a directory's missing permission bits refuse.
TEST(FaultingFileSystem, TheCompositesRefuseWhatTheyName) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto operations = every_operation_under(dir.path());
  for (const uint32_t composite : {static_cast<uint32_t>(writing), static_cast<uint32_t>(reading), static_cast<uint32_t>(every_operation)}) {
    const auto handle = fs.arm({dir.path(), composite, EACCES});
    for (const auto& operation : operations) {
      SCOPED_TRACE(std::string(operation.label) + " under composite " + std::to_string(composite));
      prepare(disk, dir.path());
      EXPECT_EQ(operation.call(fs).has_value(), (composite & operation.bit) != 0);
    }
    fs.clear(handle);
  }
  EXPECT_EQ(static_cast<uint32_t>(writing), static_cast<uint32_t>(opening_to_write | renaming | linking | removing | making_directories));
  EXPECT_EQ(static_cast<uint32_t>(reading), static_cast<uint32_t>(opening_to_read | listing | stating));
}

// A fault covers its path and everything under it, compared component by component after
// lexical normalisation: a sibling sharing a prefix of its name is not under it.
TEST(FaultingFileSystem, CoversItsPathAndWhatIsUnderItOnly) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  for (const auto* name : {"a", "ab", "b"}) ASSERT_TRUE(disk.make_directories(dir.path() / name));
  put(disk, dir.path() / "a" / "inner", "x");
  put(disk, dir.path() / "ab" / "inner", "x");
  put(disk, dir.path() / "b" / "inner", "x");
  const auto refused = [&](const Path& path) { return !fs.stat(path); };
  for (const auto& under : {dir.path() / "a", Path((dir.path() / "a").string() + "/"), dir.path() / "b" / ".." / "a" / "."}) {
    SCOPED_TRACE(under.string());
    const auto handle = fs.arm({under, stating, EIO});
    EXPECT_TRUE(refused(dir.path() / "a"));
    EXPECT_TRUE(refused(dir.path() / "a" / "inner"));
    EXPECT_TRUE(refused(dir.path() / "b" / ".." / "a" / "inner"));
    EXPECT_FALSE(refused(dir.path() / "ab"));
    EXPECT_FALSE(refused(dir.path() / "ab" / "inner"));
    EXPECT_FALSE(refused(dir.path() / "b" / "inner"));
    EXPECT_FALSE(refused(dir.path()));
    fs.clear(handle);
  }
}

// The errno given is the one reported, with the class the POSIX adapter gives it.
TEST(FaultingFileSystem, ReportsTheErrnoWithItsClass) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  put(disk, dir.path() / "file", "x");
  for (const int code : {EACCES, EPERM, EROFS, ENOSPC, EDQUOT, EIO, ENOENT, EEXIST, EBUSY, EINVAL}) {
    SCOPED_TRACE(code);
    const auto handle = fs.arm({dir.path(), stating, code});
    const auto refused = fs.stat(dir.path() / "file");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code, code);
    EXPECT_EQ(refused.error().kind, class_of(code));
    // Described as the adapter's own errors are.
    EXPECT_EQ(describe(refused.error()).rfind("stat " + (dir.path() / "file").string() + ": ", 0), 0u) << describe(refused.error());
    fs.clear(handle);
  }
  EXPECT_EQ(class_of(ENOSPC), ErrorClass::no_room);
  EXPECT_EQ(class_of(EACCES), ErrorClass::denied);
  EXPECT_EQ(class_of(EIO), ErrorClass::io);
}

// A fault armed without an errno fails as an I/O error, never with errno 0 (which would read as
// no error at all).
TEST(FaultingFileSystem, AFaultWithoutACodeIsAnIoError) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  put(disk, dir.path() / "file", "x");
  Fault fault;
  fault.under = dir.path();
  fs.arm(fault);
  const auto refused = fs.stat(dir.path() / "file");
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().code, EIO);
  EXPECT_EQ(refused.error().kind, ErrorClass::io);
}

// Opening to read and opening to write are told apart by the mode: creating or truncating writes.
TEST(FaultingFileSystem, TellsAnOpenToReadFromOneThatWrites) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto file = dir.path() / "file";
  put(disk, file, "x");
  const auto reads = fs.arm({file, opening_to_read, EACCES});
  EXPECT_FALSE(fs.open(file, OpenMode::reading()));
  EXPECT_TRUE(fs.open(file, OpenMode::writing()));
  EXPECT_TRUE(fs.open(file, OpenMode::creating()));
  fs.clear(reads);
  fs.arm({file, opening_to_write, EACCES});
  EXPECT_TRUE(fs.open(file, OpenMode::reading()));
  EXPECT_FALSE(fs.open(file, OpenMode::writing()));
  EXPECT_FALSE(fs.open(file, OpenMode::creating()));
  OpenMode truncating = OpenMode::reading();
  truncating.truncate = true;
  EXPECT_FALSE(fs.open(file, truncating));
  OpenMode creating_only = OpenMode::reading();
  creating_only.create = true;
  EXPECT_FALSE(fs.open(file, creating_only));
}

// A rename or a link is refused when either of its names is under the fault, and the error names
// the path the adapter's would: the source for a rename, the new name for a link.
TEST(FaultingFileSystem, RefusesARenameOrALinkOnEitherName) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  ASSERT_TRUE(disk.make_directories(dir.path() / "from"));
  ASSERT_TRUE(disk.make_directories(dir.path() / "to"));
  const auto from = dir.path() / "from" / "file";
  const auto to = dir.path() / "to" / "file";
  for (const auto& guarded : {dir.path() / "from", dir.path() / "to"}) {
    SCOPED_TRACE(guarded.string());
    put(disk, from, "x");
    (void)disk.remove(to);
    const auto handle = fs.arm({guarded, renaming | linking, EROFS});
    const auto renamed = fs.rename(from, to);
    ASSERT_FALSE(renamed);
    EXPECT_EQ(renamed.error().operation, "rename to " + to.string() + " from");
    EXPECT_EQ(renamed.error().path, from);
    EXPECT_EQ(renamed.error().code, EROFS);
    EXPECT_EQ(renamed.error().kind, ErrorClass::denied);
    const auto linked = fs.link(from, to);
    ASSERT_FALSE(linked);
    EXPECT_EQ(linked.error().operation, "link");
    EXPECT_EQ(linked.error().path, to);
    EXPECT_EQ(linked.error().code, EROFS);
    EXPECT_FALSE(std::filesystem::exists(to));
    EXPECT_TRUE(std::filesystem::exists(from));
    fs.clear(handle);
  }
  EXPECT_TRUE(fs.link(from, to));
  EXPECT_TRUE(fs.rename(to, dir.path() / "to" / "renamed"));
}

// Arming returns a handle; clearing it lifts that fault alone, an unknown handle is ignored, and
// clear_all lifts every one. Of two that refuse, the first armed gives the error.
TEST(FaultingFileSystem, ArmsAndClearsByHandle) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto file = dir.path() / "file";
  put(disk, file, "x");
  const auto first = fs.arm({file, stating, EIO});
  const auto second = fs.arm({dir.path(), stating | listing, EACCES});
  EXPECT_NE(first, second);
  EXPECT_EQ(fs.stat(file).error().code, EIO);
  fs.clear(first);
  EXPECT_EQ(fs.stat(file).error().code, EACCES);
  fs.clear(first + second + 100);
  EXPECT_FALSE(fs.list(dir.path()));
  fs.clear(second);
  EXPECT_TRUE(fs.stat(file));
  EXPECT_TRUE(fs.list(dir.path()));
  fs.arm({file, every_operation, EIO});
  fs.arm({dir.path(), every_operation, EIO});
  EXPECT_FALSE(fs.stat(file));
  fs.clear_all();
  EXPECT_TRUE(fs.stat(file));
  EXPECT_TRUE(fs.list(dir.path()));
  // Handles are not reused after a clear.
  EXPECT_GT(fs.arm({file, stating, EIO}), second);
}

// A file already open is never refused, as a mode change leaves an open descriptor alone: it
// reads, writes, appends, truncates, sizes, syncs and closes through the inner file system's.
TEST(FaultingFileSystem, AFileAlreadyOpenPassesThrough) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto path = dir.path() / "file";
  auto file = std::move(fs.open(path, OpenMode::creating())).or_throw();
  fs.arm({dir.path(), every_operation, EIO});
  EXPECT_EQ(file->write_at(0, bytes("hello")).value(), 5u);
  EXPECT_EQ(file->append(bytes(" world")).value(), 6u);
  EXPECT_EQ(file->size().value(), 11u);
  std::string read(5, '\0');
  EXPECT_EQ(file->read_at(6, std::span(reinterpret_cast<uint8_t*>(read.data()), read.size())).value(), 5u);
  EXPECT_EQ(read, "world");
  EXPECT_TRUE(file->truncate(5));
  EXPECT_TRUE(file->sync());
  EXPECT_TRUE(file->close());
  EXPECT_FALSE(fs.open(path, OpenMode::reading()));
  fs.clear_all();
  EXPECT_EQ(fs.stat(path).value().size, 5u);
}

// A lock taken through it is the inner file system's: a second is refused busy, and none is
// refused once the fault is cleared.
TEST(FaultingFileSystem, PassesTheInnerFileSystemsOwnAnswers) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  fs.arm({dir.path() / "elsewhere", every_operation, EIO});
  auto held = fs.lock(dir.path() / "lock");
  ASSERT_TRUE(held);
  const auto second = fs.lock(dir.path() / "lock");
  ASSERT_FALSE(second);
  EXPECT_EQ(second.error().kind, ErrorClass::busy);
  const auto absent = fs.stat(dir.path() / "absent");
  ASSERT_FALSE(absent);
  EXPECT_EQ(absent.error().kind, ErrorClass::absent);
  EXPECT_TRUE(fs.space(dir.path()));
  EXPECT_TRUE(fs.sync_all(dir.path()));
}

// 0.16.0, for the StaticSite's streamed answers: a read that fails part way through a file, as a
// failing disk does. A read on a file open under the fault's path fails while it is armed once it
// reaches past from_offset; what comes before passes, and so does everything once it is cleared.
TEST(FaultingFileSystem, AReadOfAnOpenFileFailsPastItsOffset) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto path = dir.path() / "big";
  put(disk, path, "hello world");
  auto file = std::move(fs.open(path, OpenMode::reading())).or_throw();
  std::string piece(4, '\0');
  const auto into = std::span(reinterpret_cast<uint8_t*>(piece.data()), piece.size());
  const auto handle = fs.arm({.under = path, .operations = reading_files, .code = EIO, .from_offset = 4});
  // Up to the offset: read.
  ASSERT_EQ(file->read_at(0, into).value(), 4u);
  EXPECT_EQ(piece, "hell");
  // Reaching past it: refused, as the POSIX adapter reports a failed read.
  const auto refused = file->read_at(4, into);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().code, EIO);
  EXPECT_EQ(refused.error().kind, ErrorClass::io);
  EXPECT_EQ(refused.error().operation, "read");
  EXPECT_EQ(refused.error().path, path);
  EXPECT_FALSE(file->read_at(2, into));
  // A file opened after it is armed is refused alike; one elsewhere is not.
  auto later = std::move(fs.open(path, OpenMode::reading())).or_throw();
  EXPECT_FALSE(later->read_at(8, into));
  put(disk, dir.path() / "other", "other file");
  EXPECT_TRUE(std::move(fs.open(dir.path() / "other", OpenMode::reading())).or_throw()->read_at(8, into));
  fs.clear(handle);
  ASSERT_EQ(file->read_at(4, into).value(), 4u);
  EXPECT_EQ(piece, "o wo");
}

// Kept out of every_operation, so a fault armed for every operation leaves a file already open to
// be read, as it always has; and the file it hands out passes everything else to the inner one.
TEST(FaultingFileSystem, EveryOperationLeavesAnOpenFilesReadsAlone) {
  test::TempDir dir;
  PosixFileSystem disk;
  FaultingFileSystem fs(disk);
  const auto path = dir.path() / "file";
  auto file = std::move(fs.open(path, OpenMode::creating())).or_throw();
  fs.arm({path, every_operation, EIO});
  EXPECT_EQ((every_operation & reading_files), 0u);
  EXPECT_FALSE(fs.open(path, OpenMode::reading()));
  EXPECT_EQ(file->write_at(0, bytes("abc")).value(), 3u);
  EXPECT_EQ(file->append(bytes("de")).value(), 2u);
  EXPECT_TRUE(file->truncate(4));
  EXPECT_EQ(file->size().value(), 4u);
  EXPECT_TRUE(file->sync());
  std::string all(4, '\0');
  EXPECT_EQ(file->read_at(0, std::span(reinterpret_cast<uint8_t*>(all.data()), all.size())).value(), 4u);
  EXPECT_EQ(all, "abcd");
  EXPECT_TRUE(file->close());
}

}  // namespace
}  // namespace dannan::storage
