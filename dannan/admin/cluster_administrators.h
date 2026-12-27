//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster's administrators as one node serves them (0.16.0; TODO/2026-12-26-cluster-design.md, 3.8): the copy of
/// the administrators' store this node holds, kept current and judged against the node's own settings.

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/administrators.h"
#include "dannan/admin/api.h"
#include "dannan/admin/sign_on.h"
#include "dannan/admin/tokens.h"
#include "dannan/admin/user_store.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/status/log.h"

namespace dannan::admin {

/// How the store is read. Each is a setting with a default.
struct DANNAN_API ClusterAdministratorsOptions {
  /// How long one read of this node's copy may take.
  std::chrono::milliseconds read_deadline{5000};
  /// How long after a read that failed the next one is made.
  std::chrono::milliseconds read_again{1000};
};

/// Who may sign in on this node, and how far that is known.
struct DANNAN_API AdministratorsNow {
  /// Whether the store has been read since the start. Until it has, nobody signs in, a node's own settings included:
  /// one of them may have been stopped.
  bool read = false;
  /// Whether this node's copy may be behind the cluster's, as the store told it at the last read.
  bool behind = true;
  /// Who signs in. It holds stored forms and hashes, which are secrets: never logged, and never in an answer.
  InForce in_force;
};

/// What an edit changes of an administrator: each field left out stays as it is.
///
/// Its username or its token is not among them. A setting of the old name would grant again once no record had the name,
/// so a new name or a new token is an administrator added and the old one removed.
struct DANNAN_API AdministratorEdit {
  /// user: the new password's stored form, an Argon2id PHC string. A secret, never logged.
  std::optional<std::string> stored;
  /// Who it names.
  std::optional<std::string> subject;
  /// The name to show; an empty one is none.
  std::optional<std::string> name;
  /// Its scopes, all of them.
  std::optional<std::vector<std::string>> scopes;
};

/// What came of adding, editing or removing an administrator.
struct DANNAN_API AdministratorChanged {
  /// Its key in the store. Set on a failure too, `timed_out` above all, since the change may stand under it.
  std::string key;
  /// How many members hold the change, of how many sought. 0 of 0 where there was nothing to write.
  Spread spread;
  /// Whether this node had read the change back, and so signs in by it, before the answer. False: its read failed, or
  /// it was stopping; the change is made all the same.
  bool in_force_here = false;
};

/// What a seed is made from.
struct DANNAN_API AdministratorsSeed {
  /// The founding's id, its bytes: the seeded ids are derived from it.
  crypto::Bytes founding;
  /// The administrators' space of the state founded over, as the copies of every node the founding names hold it
  /// together: a removal in any of them wins, then the later write. None: the founding was over no old state, or each of
  /// those copies is known to hold none. Where a copy could not be read there is no seed to make yet.
  std::optional<UserEntries> old;
};

/// What came of a seed.
struct DANNAN_API AdministratorsSeeded {
  /// How it was judged, by this run or by the one it goes on with; none when that is not known.
  std::optional<SeedJudged> judged;
  /// How many administrators this run wrote.
  size_t written = 0;
  /// How many members hold what it wrote, of how many sought.
  Spread spread;
  /// Whether the space was seeded before, and nothing was done.
  bool already = false;
};

/// The administrators of the cluster on one node: it reads and watches a UserStore, judges what it holds against the
/// node's own settings (judge()), and is the ConfiguredUsers and the TokenStore that PasswordSignOn and TokenVerifier
/// read. They stay as they are; `changed` is where the root has them read again.
///
/// Nobody is granted anything before the first read that succeeds. After it, a store that cannot be read leaves the
/// last copy in force, and it is read again until it can be.
///
/// Thread-safe. It holds references to what it was given, which outlive it. Two locks, in this order: one that lets one
/// judgement run at a time, held while the settings are read and while `changed` runs, and one over the figures, held
/// across neither. So `changed` may call users(), tokens() and now(), and never reload() or stop().
///
/// @code
/// admin::ClusterAdministrators administrators({}, store, configured_users, configured_tokens, sha3_256, entropy, wall, schedule, executor,
///                                             context.logger("admin.administrators"));
/// admin::PasswordSignOn sign_on({}, administrators, argon2id, sha3_256, entropy, time, wall, hashing, context.logger("admin.sign-on"));
/// admin::TokenVerifier tokens(administrators, sha3_256);
/// administrators.start([&] { sign_on.reload(); tokens.reload(); });
/// @endcode
class DANNAN_API ClusterAdministrators final : public ConfiguredUsers, public TokenStore {
 public:
  /// Reads the node's settings once, on the caller's thread, and nothing of the store.
  /// @param options how the store is read.
  /// @param store the cluster's administrators.
  /// @param own_users the node's own `admin.users`.
  /// @param own_tokens the node's own `admin.tokens`.
  /// @param sha3_256 SHA3-256.
  /// @param entropy where a new administrator's id is drawn from.
  /// @param wall the time of day, written in the records.
  /// @param schedule books the next read after one that failed.
  /// @param executor where the store answers, and where `changed` runs.
  /// @param logger where it logs: a setting that signs in or cannot, an administrator nobody here can read.
  /// @throws std::invalid_argument for a hash that is not SHA3-256; whatever the settings throw.
  ClusterAdministrators(ClusterAdministratorsOptions options, UserStore& store, ConfiguredUsers& own_users, TokenStore& own_tokens,
                        const crypto::Hash& sha3_256, crypto::Entropy& entropy, const contract::WallClock& wall, contract::Schedule schedule,
                        contract::Executor executor, status::ScopedLogger logger);
  /// Stops it.
  ~ClusterAdministrators() override;
  ClusterAdministrators(const ClusterAdministrators&) = delete;
  ClusterAdministrators& operator=(const ClusterAdministrators&) = delete;

  /// Watches the store and reads it. Call it once, when what `changed` touches stands.
  /// @param changed run on the executor after each judgement that may have changed who signs in; one that throws is
  ///   logged. Runs of it never overlap.
  void start(std::function<void()> changed);

  /// Ends the watch and the reads. Waits for a `changed` that is running, and none runs after it. A change already
  /// handed to the store is still answered. May be called twice.
  void stop();

  /// Reads the node's settings again and judges anew: the configuration's reload. Waits on the settings, and runs
  /// `changed`, on the caller's thread.
  /// @throws whatever the settings throw; those held are then kept.
  void reload();

  /// Who signs in with a password now. Waits on nothing.
  std::vector<User> users() override;
  /// Who signs in with a token now. Waits on nothing.
  std::vector<Token> tokens() override;
  /// Who may sign in, and how far that is known. Waits on nothing.
  AdministratorsNow now() const;

  /// Adds an administrator, under a new random id and dated now.
  /// @param who the administrator; its `made_unix_ms` is not read.
  /// @param deadline how long the store may take. This node's own read of the change follows, within
  ///   ClusterAdministratorsOptions::read_deadline for each read it waits for: one, or two when one was already going.
  /// @param executor where `done` is posted, never inline.
  /// @param done told what came of it. Not made: `duplicate`, when this node's copy has an administrator of that username
  ///   or token (two nodes may each add one at once, and the later is then marked); `invalid`, for one that cannot be
  ///   written; `unavailable`, before the first read; and what UserStore::change says.
  void add(Administrator who, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<AdministratorChanged>> done);

  /// Edits the administrator at `key`.
  /// @param key its key.
  /// @param version the version it was read at: HeldAdministrator::version.
  /// @param edit what changes.
  /// @param deadline as for add().
  /// @param executor where `done` is posted, never inline.
  /// @param done told what came of it. Not made: `not_found`, when this node's copy does not have it; `conflict`, when it
  ///   stands at another version; `refused`, when this version cannot read its record, and so would lose what it holds;
  ///   `invalid` and `unavailable`, as for add().
  void edit(std::string key, std::string version, AdministratorEdit edit, contract::Deadline deadline, contract::Executor executor,
            contract::Done<contract::Outcome<AdministratorChanged>> done);

  /// Removes the administrator at `key`, for good, and in the same change stops the setting of its username or its token on
  /// every node.
  /// @param key its key.
  /// @param deadline as for add().
  /// @param executor where `done` is posted, never inline.
  /// @param done told what came of it: one already removed is a success, 0 of 0. Not made: `not_found`, when this node's
  ///   copy has never held it, which is "not known here" and not "removed"; `refused`, when this version cannot read its
  ///   record, and so does not know which setting to stop; `unavailable`, as for add().
  void remove(std::string key, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<AdministratorChanged>> done);

  /// Seeds the administrators' space, once: from this node's settings, or by carrying over those of the state founded over.
  ///
  /// The judgement is written first, then the administrators and the mark that says it is done, in one change; a run cut
  /// short is gone on with by calling again, by the judgement it wrote. It writes no id that has a record or a removal, and
  /// passes over a setting whose name or token was stopped.
  ///
  /// Only the node that ran the founding act calls it of itself, and never once restored or after losing its stores; else an
  /// operator does, on a node that has caught up (now().behind). This cannot tell, and does not refuse.
  /// @param from what it is made from.
  /// @param deadline how long the store may take over each of its two changes; as for add() otherwise.
  /// @param executor where `done` is posted, never inline.
  /// @param done told what came of it. Not made: `conflict`, when another seed ran beside it: call again; `refused`, when this
  ///   version cannot read the judgement; `invalid`, when it was judged to carry over and `from` has no old state;
  ///   `unavailable`, before the first read; and what UserStore::change says.
  void seed(AdministratorsSeed from, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<AdministratorsSeeded>> done);

 private:
  struct State;
  std::shared_ptr<State> _state;
};

}  // namespace dannan::admin
