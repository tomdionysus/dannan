//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// One file-system interface for the stack (TODO/2026-11-15-file-system-interface.md): every path to the
/// disk goes through it, so a simulated disk can sit under all of them. Nothing here throws for an I/O
/// failure; a fault is a value the caller decides on, with one throwing helper, or_throw().

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "dannan/export.h"

namespace dannan::storage {

/// A path.
using Path = std::filesystem::path;

/// What the errno means to a caller, which acts on each differently.
enum class ErrorClass : uint8_t {
  /// ENOSPC, EDQUOT: a refusal; try the next backend.
  no_room,
  /// ENOENT, ENOTDIR: not a failure on open or read.
  absent,
  /// EIO, and every failed sync: what the file holds on disk is unknown.
  io,
  /// EEXIST, ENOTEMPTY.
  exists,
  /// EACCES, EPERM, EROFS.
  denied,
  /// EWOULDBLOCK, EBUSY: a lock another holds.
  busy,
  /// Any other.
  other,
};

/// Why an operation failed.
struct DANNAN_API Error {
  /// What was being done ("open", "sync", ...), and to what.
  std::string operation;
  /// Its path.
  Path path;
  /// The errno.
  int code = 0;
  /// What it means to a caller.
  ErrorClass kind = ErrorClass::other;
};

/// The class of an errno.
DANNAN_API ErrorClass class_of(int errno_value) noexcept;
/// A class's name, in words.
DANNAN_API const char* class_name(ErrorClass) noexcept;
/// An error in words: the operation, the path, what the errno says and its class.
DANNAN_API std::string describe(const Error& error);

/// What or_throw() raises: the error, kept.
class DANNAN_API StorageError : public std::runtime_error {
 public:
  /// Keeps `error`; what() is describe() of it.
  explicit StorageError(Error error) : std::runtime_error(describe(error)), _error(std::move(error)) {}
  /// The error.
  const Error& error() const noexcept { return _error; }

 private:
  Error _error;
};

/// What an operation gave: a value, or the Error it failed with.
template <class T>
class [[nodiscard]] Result {
 public:
  /// Succeeded with `value`.
  Result(T value) : _held(std::move(value)) {}
  /// Failed with `error`.
  Result(Error error) : _held(std::move(error)) {}
  /// Whether it succeeded.
  bool ok() const noexcept { return _held.index() == 0; }
  /// ok().
  explicit operator bool() const noexcept { return ok(); }
  /// The value; std::bad_variant_access when it failed.
  T& value() & { return std::get<0>(_held); }
  /// The value, to move from; std::bad_variant_access when it failed.
  T&& value() && { return std::get<0>(std::move(_held)); }
  /// The value; std::bad_variant_access when it failed.
  const T& value() const& { return std::get<0>(_held); }
  /// The error; std::bad_variant_access when it succeeded.
  const Error& error() const { return std::get<1>(_held); }
  /// The value. @throws StorageError when it failed.
  T or_throw() && {
    if (!ok()) throw StorageError(std::get<1>(_held));
    return std::get<0>(std::move(_held));
  }

 private:
  std::variant<T, Error> _held;
};

/// What an operation without a value gave: success, or the Error it failed with.
template <>
class [[nodiscard]] Result<void> {
 public:
  /// Succeeded.
  Result() = default;
  /// Failed with `error`.
  Result(Error error) : _error(std::move(error)) {}
  /// Whether it succeeded.
  bool ok() const noexcept { return !_error; }
  /// ok().
  explicit operator bool() const noexcept { return ok(); }
  /// The error. Only when it failed.
  const Error& error() const { return *_error; }
  /// @throws StorageError when it failed.
  void or_throw() const {
    if (_error) throw StorageError(*_error);
  }

 private:
  std::optional<Error> _error;
};

/// How FileSystem::open() opens.
struct DANNAN_API OpenMode {
  /// For reading.
  bool read = true;
  /// For writing.
  bool write = false;
  /// Made if absent.
  bool create = false;
  /// With `create`: refused (exists) if present.
  bool exclusive = false;
  /// Emptied on opening.
  bool truncate = false;
  /// For a file created.
  unsigned permissions = 0600;

  /// For reading a file that is there.
  static OpenMode reading() { return {}; }
  /// For reading and writing a file that is there.
  static OpenMode writing() { return {true, true, false, false, false, 0600}; }
  /// For reading and writing, made if absent.
  static OpenMode creating(bool exclusive = false) { return {true, true, true, exclusive, false, 0600}; }
};

/// What a directory entry is.
enum class EntryType : uint8_t { file, directory, other };

/// A directory entry.
struct DANNAN_API Entry {
  /// Its name, without the directory.
  std::string name;
  /// What it is.
  EntryType type = EntryType::file;
  /// A file's bytes.
  uint64_t size = 0;
  /// When it last changed, in nanoseconds since the Unix epoch, to the device's resolution (0.16.0):
  /// st_mtim for the POSIX adapter, a fake's own clock for a fake. Equal sizes and times are no
  /// proof that two contents are the same on a device whose times are coarse.
  int64_t modified_ns = 0;
};

/// statvfs's view, in bytes.
struct DANNAN_API Space {
  /// What this process may still write.
  uint64_t available = 0;
  /// The whole.
  uint64_t total = 0;
};

/// An open file. Not thread-safe: one user at a time.
class DANNAN_API File {
 public:
  virtual ~File() = default;
  /// Bytes read, fewer at the end of the file.
  virtual Result<size_t> read_at(uint64_t offset, std::span<uint8_t> into) = 0;
  /// Writes all of `bytes` at `offset`, or fails.
  virtual Result<size_t> write_at(uint64_t offset, std::span<const uint8_t> bytes) = 0;
  /// Writes all of `bytes` at the end. Not atomic against another writer of the same file.
  virtual Result<size_t> append(std::span<const uint8_t> bytes) = 0;
  /// Cuts it, or fills it with zeros, to `size` bytes.
  virtual Result<void> truncate(uint64_t size) = 0;
  /// The file's bytes.
  virtual Result<uint64_t> size() = 0;
  /// Makes this file's data durable (fsync). The sync contract: success means the device said
  /// so, which it may not mean (a lying sync); a failure is `io`, and what the file holds on disk
  /// is then unknown, so a caller treats it as suspect (Linux may drop the dirty pages and report
  /// later syncs as good). A caller survives a lying sync and a torn write by checksums or seals on
  /// what it reads back, and relies on no atomicity beyond rename's.
  virtual Result<void> sync() = 0;
  /// Closes it; a failure is reported (some file systems report a write's failure only here).
  /// Closed by the destructor if not before, the failure then unseen.
  virtual Result<void> close() = 0;
};

/// An advisory lock (flock), held for the handle's life.
class DANNAN_API Lock {
 public:
  virtual ~Lock() = default;
};

/// A file system as the stack writes it. Every operation names its path and returns what
/// happened. Thread-safe.
class DANNAN_API FileSystem {
 public:
  virtual ~FileSystem() = default;
  /// Opens `path` as `mode` says.
  virtual Result<std::unique_ptr<File>> open(const Path& path, OpenMode mode) = 0;
  /// Replaces `to` with `from` atomically.
  virtual Result<void> rename(const Path& from, const Path& to) = 0;
  /// A second name for `from`, refused (exists) if `to` is taken: of two creators, exactly one wins.
  virtual Result<void> link(const Path& from, const Path& to) = 0;
  /// A file, or an empty directory.
  virtual Result<void> remove(const Path& path) = 0;
  /// A directory's entries, each with its type and size (one stat each), sorted
  /// by name.
  virtual Result<std::vector<Entry>> list(const Path& directory) = 0;
  /// What is at `path`.
  virtual Result<Entry> stat(const Path& path) = 0;
  /// Each missing directory made with `permissions`; those present are left as they are.
  virtual Result<void> make_directories(const Path& path, unsigned permissions = 0700) = 0;
  /// Makes a directory's entries (creates, renames, removes) durable.
  virtual Result<void> sync_directory(const Path& directory) = 0;
  /// Makes everything written on the file system holding `any_on_it` durable (syncfs).
  virtual Result<void> sync_all(const Path& any_on_it) = 0;
  /// The space of the file system holding `any_on_it`.
  virtual Result<Space> space(const Path& any_on_it) = 0;
  /// Taken at once or refused (busy); made if absent. Held by one handle, of any process.
  virtual Result<std::unique_ptr<Lock>> lock(const Path& path) = 0;
};

/// The whole of the file at `path`, read through `fs` (an absent file is an `absent` error).
DANNAN_API Result<std::vector<uint8_t>> read_whole(FileSystem& fs, const Path& path);

/// A path on a file system, or nowhere: what a component persists to when persisting is its
/// caller's choice. Empty (the default), nothing is read or written.
struct DANNAN_API Location {
  /// The file system; null: nowhere.
  FileSystem* files = nullptr;
  /// The path on it.
  Path path;

  /// Nowhere.
  Location() = default;
  /// `at` on `on`, which outlives this.
  Location(FileSystem& on, Path at) : files(&on), path(std::move(at)) {}
  /// Whether it is anywhere.
  explicit operator bool() const noexcept { return files != nullptr; }
};

/// The device: POSIX. A program's root makes one and hands it to whatever writes (0.15.0, the IoC
/// step: no process-wide instance). Holds no state of its own, so one serves every component.
class DANNAN_API PosixFileSystem final : public FileSystem {
 public:
  Result<std::unique_ptr<File>> open(const Path& path, OpenMode mode) override;
  Result<void> rename(const Path& from, const Path& to) override;
  Result<void> link(const Path& from, const Path& to) override;
  Result<void> remove(const Path& path) override;
  Result<std::vector<Entry>> list(const Path& directory) override;
  Result<Entry> stat(const Path& path) override;
  Result<void> make_directories(const Path& path, unsigned permissions = 0700) override;
  Result<void> sync_directory(const Path& directory) override;
  Result<void> sync_all(const Path& any_on_it) override;
  Result<Space> space(const Path& any_on_it) override;
  Result<std::unique_ptr<Lock>> lock(const Path& path) override;
};

}  // namespace dannan::storage
