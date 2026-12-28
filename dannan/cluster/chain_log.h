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
/// The file carries a mark, drawn when it is first made and the same for as long as it lasts. The
/// list shows each member's, so a node whose file was lost is known by the new one's mark: what it
/// voted before is forgotten, and it counts for nothing until the list shows it anew.
///
/// A second, small file, kept elsewhere, says that this node has held a list and of which founding. It is
/// written once the first record is durable, never before: where it is there and the chain is not, the
/// chain was lost. The other way round proves nothing, and nothing is concluded from it.
///
/// Waits: every call but the readers waits for the disk. Thread safety: none; one user at a time.
class DANNAN_API ChainLog {
 public:
  /// `files` outlives this. `path`: the file, its directory there already. `held`: the second file, outside
  /// the first one's directory; empty for none.
  ChainLog(storage::FileSystem& files, storage::Path path, storage::Path held = {});

  /// Reads what was kept, nothing when the file is absent, and writes it afresh in one replacement:
  /// that leaves out superseded votes, and makes durable what an earlier process could not be sure
  /// of. To be called once, and to succeed, before anything is kept.
  /// @param fresh  the mark of a file that holds none: random in anything but a test, never one that
  /// an earlier file of this node could have carried.
  storage::Result<void> open(const NodeId& fresh);

  /// The file's mark; empty until it is open.
  const NodeId& mark() const noexcept { return _mark; }

  /// The founding whose chain this node held and has lost, as open() found it; none where nothing proves it.
  const std::optional<RecordHash>& lost() const noexcept { return _lost; }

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
  void say_held();
  storage::Error error(int code) const;

  storage::FileSystem& _files;
  const storage::Path _path;
  const storage::Path _held;
  std::unique_ptr<storage::File> _file;
  // Set by the first write or sync that fails: what the file holds is unknown from then on, and
  // nothing more is kept until it is opened anew.
  std::optional<storage::Error> _failed;
  bool _held_said = false;
  std::optional<RecordHash> _lost;
  NodeId _mark;
  Chain _chain;
  StepState _step;
};

}  // namespace dannan::cluster
