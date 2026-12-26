//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Where a member keeps the list's chain and its own votes on the chain's steps: one file, for one
/// founding, everything in it durable before it is answered on.

#include <memory>
#include <optional>
#include <span>
#include <string>

#include "dannan/cluster/step.h"
#include "dannan/export.h"
#include "dannan/storage/file_system.h"

namespace dannan::cluster {

/// A file of entries, each with its length and its SHA-256, added at the end and synced before
/// `keep` returns.
///
/// An entry cut short at the end of the file was never answered on, and is dropped. Anything else
/// that does not read back is refused whole: it may be a vote this member gave, and a member that has
/// forgotten a vote must not vote.
///
/// Waits: every call but the readers waits for the disk. Thread safety: none; one user at a time.
class DANNAN_API ChainLog {
 public:
  /// `files` outlives this. `path`: the file, its directory there already.
  ChainLog(storage::FileSystem& files, storage::Path path);

  /// Reads what was kept, nothing when the file is absent, and writes it afresh in one replacement:
  /// that leaves out superseded votes, and makes durable what an earlier process could not be sure
  /// of. To be called once, and to succeed, before anything is kept.
  storage::Result<void> open();

  /// The chain, as kept.
  const Chain& chain() const noexcept { return _chain; }
  /// This member's part in the newest step it took part in, as kept.
  const StepState& step() const noexcept { return _step; }

  /// Keeps the next record. `chain()` has it only once it is durable.
  /// @return an error (`other`, EINVAL) for a record that does not follow the newest; the disk's
  /// own otherwise.
  storage::Result<void> keep(const Bytes& record);
  /// Keeps this member's part in a step, in place of what was kept before.
  storage::Result<void> keep(const StepState& step);

 private:
  storage::Result<void> add(std::span<const uint8_t> entry);
  storage::Result<void> replace();
  storage::Error error(int code) const;

  storage::FileSystem& _files;
  const storage::Path _path;
  std::unique_ptr<storage::File> _file;
  // Set by the first write or sync that fails: what the file holds is unknown from then on, and
  // nothing more is kept until it is opened anew.
  std::optional<storage::Error> _failed;
  Chain _chain;
  StepState _step;
};

}  // namespace dannan::cluster
