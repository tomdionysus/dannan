//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

#include "dannan/contract/thread_safety.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/secure_memory.h"
#include "dannan/storage/file_system.h"

namespace dannan::identity {

/// The label custody derives the counters' key under (KeyCustody::derive).
inline constexpr std::string_view counters_label = "dannan/counter/1";

// Counters that only go up, beside custody (the maintainer, 2026-11-14: node-local rollback,
// the first layer): for a hosted system's node-local state to refuse a copy of
// itself restored from before what it has seen. Every label's value is in one file,
// `<state>/identity/counters`, sealed with AES-256-GCM under the key it is given
// (custody's derive("dannan/counter/1")) and replaced durably on each write.
//
// It refuses one directory restored alone, not a whole state restored together:
// the counters come back with it. The peers' witness is the second layer (0.9).
//
// An advance is durable before it returns. A note is the same promise made lazily
// (Dagda: a space advances on every commit, and a counter one commit behind refuses
// nothing it should accept): durable at the next flush(), which the node makes at
// least once a second and at stop. read() includes what was noted. Thread-safe;
// writes wait on the state device, one at a time.
class DANNAN_API SealedCounters {
 public:
  /// Opens the file, or begins an empty one, through `files`. Each write's nonce is drawn
  /// from `entropy`. Both must outlive this. Throws
  /// std::runtime_error for a file that does not open under `key` (another key, or altered), or
  /// cannot be read, naming the path.
  SealedCounters(storage::FileSystem& files, std::filesystem::path state, Secret key, crypto::Entropy& entropy);
  SealedCounters(const SealedCounters&) = delete;
  SealedCounters& operator=(const SealedCounters&) = delete;

  // Zero for a label never advanced.
  uint64_t read(std::string_view label) const;
  // Raises `label` to `value`, durably. Equal is nothing to do; lower throws
  // std::invalid_argument naming the label, never a value. An empty label is refused. One that
  // cannot be written throws and moves nothing: read() says what it said before, and the same
  // advance tried again is written (0.15.0). So with several at once.
  void advance(std::string_view label, uint64_t value);
  // Several at once, in one durable write; checked all before any is taken.
  void advance(const std::map<std::string, uint64_t>& values);
  // As advance, durable at the next flush rather than now.
  void note(std::string_view label, uint64_t value);
  // Writes what was noted; false when there was nothing to write.
  bool flush();
  /// Re-seals every value, the noted ones included, under `key`, durably: afterwards only `key`
  /// opens the file (custody's upgrade, when the key's derivation changes). One that cannot be
  /// written throws and leaves the old key in use.
  void rekey(Secret key);

  const std::filesystem::path& path() const noexcept { return _path; }

 private:
  using Values = std::map<std::string, uint64_t, std::less<>>;
  void check(std::string_view label, uint64_t value) const DANNAN_REQUIRES(_mutex);
  // Makes `values` durable under `key`, and only then what is held.
  void write(Values values, const Secret& key) DANNAN_REQUIRES(_mutex);

  storage::FileSystem& _files;
  crypto::Entropy& _entropy;
  const std::filesystem::path _path;
  mutable contract::Mutex _mutex;
  Secret _key DANNAN_GUARDED_BY(_mutex);
  Values _values DANNAN_GUARDED_BY(_mutex);
  bool _dirty DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace dannan::identity
