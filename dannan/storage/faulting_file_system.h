//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A FileSystem that refuses chosen operations under chosen paths, over any other (0.15.0, Dagda's
/// ask): a permission refusal or a full disk injected, so a test needs neither chmod nor root.

#include <cerrno>
#include <cstdint>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/storage/file_system.h"

namespace dannan::storage {

/// The FileSystem operations a fault can refuse, as bits. A File already open is refused only by
/// reading_files, as a real file's mode change leaves an open descriptor alone and a failing disk
/// does not.
enum Operations : uint32_t {
  /// open() for reading only.
  opening_to_read = 1u << 0,
  /// open() that writes, creates or truncates.
  opening_to_write = 1u << 1,
  /// rename(), refused when either name is under the fault's path.
  renaming = 1u << 2,
  /// link(), refused when either name is under the fault's path.
  linking = 1u << 3,
  /// remove().
  removing = 1u << 4,
  /// list().
  listing = 1u << 5,
  /// stat().
  stating = 1u << 6,
  /// make_directories().
  making_directories = 1u << 7,
  /// sync_directory().
  syncing_directories = 1u << 8,
  /// sync_all().
  syncing_all = 1u << 9,
  /// space().
  measuring_space = 1u << 10,
  /// lock().
  locking = 1u << 11,
  /// What a directory without write permission refuses: every change to its entries.
  writing = opening_to_write | renaming | linking | removing | making_directories,
  /// What a directory without read and search permission refuses besides: every look inside.
  reading = opening_to_read | listing | stating,
  /// All of them but reading_files.
  every_operation = (1u << 12) - 1,
  /// read_at() on a File this opened, once the read reaches past Fault::from_offset: a disk that
  /// fails part way through a file (0.16.0). Not in every_operation, so a fault armed for every
  /// operation still leaves open files to be read, as before.
  reading_files = 1u << 12,
};

/// One refusal: each operation in `operations` on a path at or under `under` fails with `code`
/// (an errno), reported as the POSIX adapter reports it, with its ErrorClass. Without one given,
/// an I/O error.
struct DANNAN_API Fault {
  /// The path it is at, with everything under it.
  Path under;
  /// What it refuses: Operations, or-ed.
  uint32_t operations = every_operation;
  /// The errno it fails with.
  int code = EIO;
  /// For reading_files: a read is refused once it reaches past this offset (offset + size greater
  /// than it); one wholly before it passes.
  uint64_t from_offset = 0;
};

/// Passes every call to `inner` unless an armed fault refuses it. Paths are compared lexically,
/// component by component, after lexically_normal(): `a/b` is under `a`, `ab` is not. Faults may
/// be armed and cleared from any thread while the file system is in use. Thread-safe. The files it
/// opens refer to it, and do not outlive it.
class DANNAN_API FaultingFileSystem final : public FileSystem {
 public:
  /// `inner` outlives this.
  explicit FaultingFileSystem(FileSystem& inner);

  /// Arms `fault` and returns its handle, for clear().
  uint64_t arm(Fault fault);
  /// Clears the fault `handle` names; an unknown handle is ignored.
  void clear(uint64_t handle);
  /// Clears every fault.
  void clear_all();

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

 private:
  struct Armed {
    uint64_t handle;
    Fault fault;
  };
  class FaultingFile;
  // The first armed fault refusing `operation` on `path`, as the error, or none; for reading_files,
  // only one whose from_offset the read reaching `end` passes.
  std::optional<Error> refused(uint32_t operation, const char* name, const Path& path, uint64_t end = 0) const;

  FileSystem& _inner;
  mutable contract::Mutex _mutex;
  std::vector<Armed> _faults DANNAN_GUARDED_BY(_mutex);
  uint64_t _next DANNAN_GUARDED_BY(_mutex) = 1;
};

}  // namespace dannan::storage
