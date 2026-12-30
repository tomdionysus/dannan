//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What the admin kit keeps in a UserStore (0.16.0; TODO/2026-12-26-cluster-design.md, 3.8): the keys and the
/// values under them, and nothing that reads or writes a store. Three kinds of entry, each under a prefix of its own:
///
/// - an administrator, under a random id, or one derived from the founding for a seeded one. Its removal is final;
/// - a stopped setting, which says that a node's own `admin.users` or `admin.tokens` entry of that username or
///   token's hash grants nothing. A node with any setting finds it, after any founding, and it is never removed;
/// - the seed's two marks: how it was judged, written first, and that it is done, written last.
///
/// Every value is a JSON object with `v`, its version. A reader passes over a field it does not know, so a field
/// that takes a right away comes with a new `v`, which an older reader refuses: the record then grants nothing there.
/// Nor does it hold its name there: its key is random and its name cannot be read, so a node's own setting of that name
/// or token still grants on that node (the maintainer, 2026-12-29, audit B6: a limit documented, not mended).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/admin/sign_on.h"
#include "dannan/admin/tokens.h"
#include "dannan/admin/user_store.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"

namespace dannan::admin {

/// How an administrator signs in.
enum class AdministratorKind : uint8_t {
  user,   ///< With a username and a password.
  token,  ///< With a bearer token.
};

/// One administrator of the cluster, as the kit writes it.
struct DANNAN_API Administrator {
  /// How it signs in.
  AdministratorKind kind = AdministratorKind::user;
  /// user: what is typed, 1 to 256 bytes of UTF-8. Two sides of a split may each add one: their ids tell them apart.
  std::string username;
  /// user: the password's stored form, an Argon2id PHC string. A secret, never logged.
  std::string stored;
  /// token: the SHA3-256 of the token's text.
  crypto::Bytes digest;
  /// Who it names: stable, opaque, not empty.
  std::string subject;
  /// A name to show; none when not given.
  std::optional<std::string> name;
  /// Its scopes, each `<service>:<what>`.
  std::vector<std::string> scopes;
  /// When it was added, by the wall clock of the node that added it. An edit keeps it.
  uint64_t made_unix_ms = 0;
  /// Field by field.
  bool operator==(const Administrator&) const = default;
};

/// What the seed was judged to be, once, before it wrote anything.
enum class SeedJudged : uint8_t {
  seeding,   ///< The settings of the node that founded are written in.
  carrying,  ///< The administrators of the state founded over are carried over.
  nothing,   ///< There is nothing to seed.
};

/// The administrators' space: its keys and values. Every key is text of at most `max_user_key` bytes.
namespace records {

/// What an administrator's key begins with; its id, 32 characters of lower-case hex, follows.
inline constexpr std::string_view administrator_prefix = "administrator/";
/// What the key of a stopped setting begins with.
inline constexpr std::string_view stopped_prefix = "stopped/";
/// Where the seed's judgement is written, before anything else of it.
inline constexpr std::string_view seed_judged_key = "seed/judged";
/// Where "seeded" is written, once every record of the seed stands.
inline constexpr std::string_view seeded_key = "seed/done";

/// The key of a new administrator: a random id of 128 bits.
DANNAN_API std::string new_key(crypto::Entropy& entropy);

/// The key a setting is seeded under: the same for one founding and one setting, wherever the setting stands in its
/// file, and another for another founding.
/// @param sha3_256 SHA3-256.
/// @param founding the founding's id, its bytes.
/// @param who the administrator; its username or its token's hash is read, and nothing else.
/// @throws std::invalid_argument for a hash that is not SHA3-256, or a `who` with neither.
DANNAN_API std::string seeded_key_of(const crypto::Hash& sha3_256, std::span<const uint8_t> founding, const Administrator& who);

/// The key an administrator of an older state is carried over to: derived from its key there, so that a second run
/// writes no second record.
/// @param sha3_256 SHA3-256.
/// @param founding the new founding's id, its bytes.
/// @param old_key its key in the older state, any bytes.
/// @throws std::invalid_argument for a hash that is not SHA3-256, or an empty `old_key`.
DANNAN_API std::string carried_key_of(const crypto::Hash& sha3_256, std::span<const uint8_t> founding, std::string_view old_key);

/// The key that says the setting of `who`'s username, or of its token's hash, is stopped. An entry there stops it
/// whatever its value, one this version cannot read included. No founding is in it.
/// @param sha3_256 SHA3-256.
/// @param who the administrator; its username or its token's hash is read, and nothing else.
/// @throws std::invalid_argument for a hash that is not SHA3-256, or a `who` with neither.
DANNAN_API std::string stopped_key_of(const crypto::Hash& sha3_256, const Administrator& who);

/// Whether `key` is an administrator's: the prefix and an id.
DANNAN_API bool is_administrator(std::string_view key) noexcept;

/// An administrator's value.
/// @param who the administrator.
/// @param over the value it takes the place of, when it is an edit: a field there that this version does not know is
///   kept. Empty, or not one this version reads: nothing is kept.
/// @throws std::invalid_argument for one without a subject, a user without a stored form or whose username is not 1 to
///   256 bytes, a token whose hash is not 32 bytes, or text that is not UTF-8. The message never holds a stored form.
DANNAN_API std::string value_of(const Administrator& who, std::string_view over = {});

/// The administrator a value holds.
/// @param value the bytes.
/// @param why set to what is wrong, never with a stored form or a hash in it.
/// @return none for any other bytes and for a version this one does not read: it then grants nothing.
DANNAN_API std::optional<Administrator> administrator_of(std::string_view value, std::string* why = nullptr);

/// The value under a stopped setting's key, for people reading the space: when it was stopped, by the wall clock.
DANNAN_API std::string stopped_value(uint64_t unix_ms);

/// The seed's judgement, as written.
DANNAN_API std::string judged_value(SeedJudged judged);
/// The judgement a value holds; none for any other bytes, on which a seed must not go on.
DANNAN_API std::optional<SeedJudged> judged_of(std::string_view value);
/// The value under `seeded_key`: when the seed was done, by the wall clock.
DANNAN_API std::string seeded_value(uint64_t unix_ms);

}  // namespace records

/// One administrator of the cluster, as this node holds it.
struct DANNAN_API HeldAdministrator {
  /// Its key in the store.
  std::string key;
  /// The version its entry stands at: what an edit names.
  std::string version;
  /// The administrator.
  Administrator who;
  /// Whether another has the same username or token: two sides of a split each added one. The one made first, or of
  /// the lower key when both were made at once, signs in; this one does not until an administrator acts.
  bool marked = false;
};

/// What became of one of this node's own settings, an `admin.users` or `admin.tokens` entry.
struct DANNAN_API JudgedSetting {
  /// The outcomes.
  enum class Standing : uint8_t {
    granted,   ///< It signs in here: break-glass, since no administrator of the cluster has its name or token.
    held,      ///< The cluster has an administrator of that name or token, and it is that one that signs in.
    stopped,   ///< An administrator of that name or token was removed, so it grants nothing.
    repeated,  ///< An earlier setting has the same name or token.
    unusable,  ///< It lacks what a sign-in needs.
  };
  /// user or token.
  AdministratorKind kind = AdministratorKind::user;
  /// Who it names; for a user, the username.
  std::string who;
  /// What became of it.
  Standing standing = Standing::granted;
  /// Field by field.
  bool operator==(const JudgedSetting&) const = default;
};

/// Who may sign in on this node, from the store's copy and the node's settings.
struct DANNAN_API InForce {
  /// Every administrator the copy holds, in the order of their keys.
  std::vector<HeldAdministrator> administrators;
  /// The keys of administrators whose value this version cannot read: they grant nothing here.
  std::vector<std::string> unreadable;
  /// Who signs in with a password. PasswordSignOn::reload takes any such list.
  std::vector<User> users;
  /// Who signs in with a token. TokenVerifier::reload takes any such list.
  std::vector<Token> tokens;
  /// The node's settings, users first, each in its own order.
  std::vector<JudgedSetting> settings;
};

/// Judges who may sign in. It throws for nothing in the copy or the settings: an entry that cannot be used is passed
/// over and named, so that one bad line never keeps a removed administrator in force.
/// @param held the store's copy. An empty one grants every usable setting, so never pass one that was not read.
/// @param users the node's own `admin.users`.
/// @param tokens the node's own `admin.tokens`.
/// @param sha3_256 SHA3-256.
/// @throws std::invalid_argument for another hash, when there is a setting to judge.
DANNAN_API InForce judge(const UserEntries& held, const std::vector<User>& users, const std::vector<Token>& tokens, const crypto::Hash& sha3_256);

}  // namespace dannan::admin
