//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Where a cluster's administrators are kept (0.16.0; TODO/2026-12-26-cluster-design.md, 3.8): the port the
/// admin kit reads and changes them through. Dannan stores nothing itself. A service gives an adapter over a
/// space it names in a store of its own (Dagda has one), and keeps that space for this alone.
///
/// The port carries entries, a key and the bytes under it, and says nothing of what they mean: the kit makes
/// the keys and reads the values, so every rule about administrators is the kit's and an adapter holds none.
/// A node's own configured users are another port, ConfiguredUsers (sign_on.h).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/contract/completion.h"
#include "dannan/export.h"

namespace dannan::admin {

/// The most bytes a key may hold.
inline constexpr size_t max_user_key = 256;
/// The most bytes a value may hold.
inline constexpr size_t max_user_value = 64 * 1024;

/// One entry as this node holds it.
struct DANNAN_API UserEntry {
  /// Its key, as the kit made it.
  std::string key;
  /// Its bytes, as the kit wrote them. They may hold a password's stored form: a secret, never logged.
  std::string value;
  /// Which write of the entry this is: opaque, never empty, and another one after every write of the key.
  std::string version;
};

/// Everything the store holds, read at one moment of this node's copy.
struct DANNAN_API UserEntries {
  /// The entries that stand, in the order of their keys.
  std::vector<UserEntry> entries;
  /// The keys that were removed, in order. A removal is kept for good, so a key once here stays here.
  std::vector<std::string> removed;
  /// Whether this node's copy may be behind the cluster's: it is cut off, is catching up, or cannot tell. False only
  /// where the store knows the copy to be level with the members it reaches.
  bool behind = true;
};

/// One write of a change.
struct DANNAN_API UserWrite {
  /// What it does.
  enum class Kind : uint8_t {
    put,     ///< The key holds `value` from now on.
    remove,  ///< The key is removed, for good.
  };
  /// What must hold of the key, in this node's copy, for the change to be made.
  enum class Expect : uint8_t {
    any,      ///< Nothing.
    absent,   ///< It was never written: it has neither an entry nor a removal.
    version,  ///< Its entry stands at `version`.
  };
  /// What it does.
  Kind kind = Kind::put;
  /// The key: 1 to `max_user_key` bytes, any of them.
  std::string key;
  /// put: the bytes, at most `max_user_value`. A secret, as UserEntry::value.
  std::string value;
  /// What it requires.
  Expect expect = Expect::any;
  /// Expect::version: the version a read gave.
  std::string version;

  /// Puts `value` under `key`, whatever stands there but a removal.
  static UserWrite put(std::string key, std::string value) { return {Kind::put, std::move(key), std::move(value), Expect::any, {}}; }
  /// Puts `value` under a `key` that was never written.
  static UserWrite put_new(std::string key, std::string value) { return {Kind::put, std::move(key), std::move(value), Expect::absent, {}}; }
  /// Puts `value` in place of the entry at `version`.
  static UserWrite put_over(std::string key, std::string value, std::string version) {
    return {Kind::put, std::move(key), std::move(value), Expect::version, std::move(version)};
  }
  /// Removes `key`, for good.
  static UserWrite remove(std::string key) { return {Kind::remove, std::move(key), {}, Expect::any, {}}; }
};

/// What came of a change.
struct DANNAN_API UsersChanged {
  /// Made: how many members hold it, this node counted, and how many the store sought before it answered: the
  /// adapter's to choose, a majority of the members say. 0 of 0 where the change had nothing to write.
  Spread spread;
  /// Made: the keys to be removed that this node's copy has never held, in the change's order. Nothing was done at
  /// them: where the copy is behind, such an entry may stand elsewhere and arrive later, so it is not to be told
  /// as removed.
  std::vector<std::string> not_here;
  /// Fault::conflict: the key of the first write, in the change's order, whose condition did not hold.
  std::string conflicting;
  /// Fault::conflict: whether that key has been removed.
  bool removed = false;
};

/// The administrators' store: a port. An adapter keeps these rules, and has no others:
///
/// - **A removal is final.** It beats every other write of its key, made before it or after it and on whichever side of
///   a split. Its marker is never dropped and never expires, and nothing is written under its key again.
/// - **Otherwise the later write wins**, where two sides wrote one key while they were apart.
/// - **A change is whole.** Its writes are made together on this node or not at all, and reach another node together: no
///   node ever holds an administrator's removal without the record written beside it.
/// - **The space is the kit's alone.** Nothing else is removed in it, nothing in it expires, and no key is used
///   again, since a store may keep its policy on removals for a whole space and not for a key.
///
/// Thread-safe: any call from any thread. No call waits; each answers through `done`, posted to `executor`
/// exactly once and never called inline, within its deadline.
///
/// @code
/// store.change({admin::UserWrite::remove(id), admin::UserWrite::put(stopped_key, record)}, std::chrono::seconds(5), executor,
///              [](contract::Outcome<admin::UsersChanged> out) {
///                if (out.ok() && out.value.spread.held < out.value.spread.sought) warn_short(out.value.spread);
///              });
/// @endcode
class DANNAN_API UserStore {
 public:
  virtual ~UserStore() = default;

  /// Reads everything this node's copy holds, asking no other node, so a node that is cut off reads too. A store that
  /// holds nothing answers with no entries.
  /// @param deadline how long it may take.
  /// @param executor where `done` is posted.
  /// @param done told the entries; or `unavailable` when the copy cannot be read now, `timed_out` past the
  ///   deadline. Neither is ever told as an empty store.
  virtual void read(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<UserEntries>> done) = 0;

  /// Makes one change. It is made once this node holds it durably, with or without any other member in reach.
  ///
  /// It answers once as many members hold it as the store sought, or at the deadline: a change that is made and
  /// short of that by then is a success that says so in UsersChanged::spread, never `timed_out`. Either way it goes
  /// on to every member.
  /// @param writes the change's writes, each of another key.
  /// @param deadline how long it may take.
  /// @param executor where `done` is posted.
  /// @param done told what came of it. Not made: `conflict`, when a write's condition does not hold or a put
  ///   names a removed key, whatever it expects; `invalid`, for no writes, a key given twice, or a key or value
  ///   out of bounds; `unavailable`, when this node's store cannot be written now. `timed_out`: the deadline
  ///   passed and whether this node holds it is not known, so read again. A remove is never a conflict: one of a
  ///   removed key changes nothing, and one of a key never held here is told in UsersChanged::not_here.
  virtual void change(std::vector<UserWrite> writes, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<UsersChanged>> done) = 0;

  /// Tells `changed`, on `executor`, after this node's copy has changed, by a change made here or one that reached
  /// it, and after UserEntries::behind has changed with no entry changed. Several may be told as one, and it may be
  /// told with nothing changed; none is left untold. It says nothing of what changed: subscribe first, then read,
  /// and read again each time.
  /// @return ends it: once called, `changed` is not posted again.
  virtual contract::Cancel watch(contract::Executor executor, std::function<void()> changed) = 0;
};

}  // namespace dannan::admin
