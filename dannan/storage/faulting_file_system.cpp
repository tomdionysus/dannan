//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/storage/faulting_file_system.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace dannan::storage {

namespace {

bool is_under(const Path& path, const Path& root) {
  const auto p = path.lexically_normal();
  const auto r = root.lexically_normal();
  auto pi = p.begin();
  for (auto ri = r.begin(); ri != r.end(); ++ri, ++pi) {
    // A trailing separator normalises to an empty last element: "a/" covers what "a" does.
    if (ri->empty() && std::next(ri) == r.end()) break;
    if (pi == p.end() || *pi != *ri) return false;
  }
  return true;
}

}  // namespace

FaultingFileSystem::FaultingFileSystem(FileSystem& inner) : _inner(inner) {}

uint64_t FaultingFileSystem::arm(Fault fault) {
  contract::Lock lock(_mutex);
  const auto handle = _next++;
  _faults.push_back(Armed{handle, std::move(fault)});
  return handle;
}

void FaultingFileSystem::clear(uint64_t handle) {
  contract::Lock lock(_mutex);
  std::erase_if(_faults, [&](const Armed& armed) { return armed.handle == handle; });
}

void FaultingFileSystem::clear_all() {
  contract::Lock lock(_mutex);
  _faults.clear();
}

// A file opened through it: its reads may be refused (reading_files); all else is the inner file's.
class FaultingFileSystem::FaultingFile final : public File {
 public:
  FaultingFile(const FaultingFileSystem& owner, std::unique_ptr<File> inner, Path path)
      : _owner(owner), _inner(std::move(inner)), _path(std::move(path)) {}
  Result<size_t> read_at(uint64_t offset, std::span<uint8_t> into) override {
    if (auto error = _owner.refused(reading_files, "read", _path, offset + into.size())) return *error;
    return _inner->read_at(offset, into);
  }
  Result<size_t> write_at(uint64_t offset, std::span<const uint8_t> bytes) override { return _inner->write_at(offset, bytes); }
  Result<size_t> append(std::span<const uint8_t> bytes) override { return _inner->append(bytes); }
  Result<void> truncate(uint64_t size) override { return _inner->truncate(size); }
  Result<uint64_t> size() override { return _inner->size(); }
  Result<void> sync() override { return _inner->sync(); }
  Result<void> close() override { return _inner->close(); }

 private:
  const FaultingFileSystem& _owner;
  std::unique_ptr<File> _inner;
  const Path _path;
};

std::optional<Error> FaultingFileSystem::refused(uint32_t operation, const char* name, const Path& path, uint64_t end) const {
  contract::Lock lock(_mutex);
  for (const auto& armed : _faults) {
    if ((armed.fault.operations & operation) == 0 || !is_under(path, armed.fault.under)) continue;
    if (operation == reading_files && end <= armed.fault.from_offset) continue;
    return Error{name, path, armed.fault.code, class_of(armed.fault.code)};
  }
  return std::nullopt;
}

Result<std::unique_ptr<File>> FaultingFileSystem::open(const Path& path, OpenMode mode) {
  const bool changes = mode.write || mode.create || mode.truncate;
  if (auto error = refused(changes ? opening_to_write : opening_to_read, "open", path)) return *error;
  auto opened = _inner.open(path, mode);
  if (!opened) return opened.error();
  return std::unique_ptr<File>(std::make_unique<FaultingFile>(*this, std::move(opened.value()), path));
}

Result<void> FaultingFileSystem::rename(const Path& from, const Path& to) {
  const auto name = "rename to " + to.string() + " from";
  if (auto error = refused(renaming, name.c_str(), from)) return *error;
  if (auto error = refused(renaming, name.c_str(), to)) return Error{name, from, error->code, error->kind};
  return _inner.rename(from, to);
}

Result<void> FaultingFileSystem::link(const Path& from, const Path& to) {
  if (auto error = refused(linking, "link", to)) return *error;
  if (auto error = refused(linking, "link", from)) return Error{"link", to, error->code, error->kind};
  return _inner.link(from, to);
}

Result<void> FaultingFileSystem::remove(const Path& path) {
  if (auto error = refused(removing, "remove", path)) return *error;
  return _inner.remove(path);
}

Result<std::vector<Entry>> FaultingFileSystem::list(const Path& directory) {
  if (auto error = refused(listing, "list", directory)) return *error;
  return _inner.list(directory);
}

Result<Entry> FaultingFileSystem::stat(const Path& path) {
  if (auto error = refused(stating, "stat", path)) return *error;
  return _inner.stat(path);
}

Result<void> FaultingFileSystem::make_directories(const Path& path, unsigned permissions) {
  if (auto error = refused(making_directories, "make directory", path)) return *error;
  return _inner.make_directories(path, permissions);
}

Result<void> FaultingFileSystem::sync_directory(const Path& directory) {
  if (auto error = refused(syncing_directories, "open directory", directory)) return *error;
  return _inner.sync_directory(directory);
}

Result<void> FaultingFileSystem::sync_all(const Path& any_on_it) {
  if (auto error = refused(syncing_all, "open", any_on_it)) return *error;
  return _inner.sync_all(any_on_it);
}

Result<Space> FaultingFileSystem::space(const Path& any_on_it) {
  if (auto error = refused(measuring_space, "space", any_on_it)) return *error;
  return _inner.space(any_on_it);
}

Result<std::unique_ptr<Lock>> FaultingFileSystem::lock(const Path& path) {
  if (auto error = refused(locking, "open lock", path)) return *error;
  return _inner.lock(path);
}

}  // namespace dannan::storage
