//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>

#include "dannan/agree/caspaxos.h"
#include "dannan/agree/prefix.h"
#include "dannan/agree/registers.h"
#include "dannan/agree/txn_step.h"
#include "dannan/export.h"
#include "dannan/net/codec.h"

// Agreement's messages on Dannan's wire (an addition to wire version 2): a prepare, an
// accept, a purge or a settle for one slot of one space, and their answers. Every length is bounded before anything is
// allocated; a decode that cannot complete throws net::DecodeError, nothing else.
namespace dannan::agree {

// Bounds a peer's message is held to.
inline constexpr size_t max_space = 255;
inline constexpr size_t max_replicas = 64;
inline constexpr size_t max_names = 4096;
inline constexpr size_t max_name = 64 * 1024;
inline constexpr size_t max_why = 1024;
// A fetch is answered in pieces of at most this, resumed by offset, so a value larger than
// one message is never one message, and a control lane is never held long by one.
inline constexpr size_t max_piece = 1024 * 1024;

// Each request carries the sender's slot table as its fingerprint (table_fingerprint): a
// node configured with another count or genesis set is refused by every acceptor, since the
// rule for an unrecorded slot would differ between them.
struct DANNAN_API PrepareMessage {
  std::string space;
  Prepare prepare;
  uint64_t table = 0;
};
struct DANNAN_API AcceptMessage {
  std::string space;
  Accept accept;
  uint64_t table = 0;
};
struct DANNAN_API PurgeMessage {
  std::string space;
  Purge purge;
  uint64_t table = 0;
};
struct DANNAN_API SettleMessage {
  std::string space;
  Settle settle;
  uint64_t table = 0;
};
/// A Seed as the wire carries it.
struct DANNAN_API SeedMessage {
  std::string space;   ///< The space the slot is of.
  Seed seed;           ///< What is sent.
  uint64_t table = 0;  ///< The sender's table_fingerprint() of the space.
};

// A value-less prepare's base, or an answer the owner's reduction asked for, fetched from a
// promiser that holds it (the design's "Value-less prepare and deltas"): the value of `name`
// that the acceptor holds at exactly `ballot`, from `offset`; with `since` (a summary, at
// most max_summary bytes), only what the store keeps past it, in the owner's form. The sender
// and the acceptor are both in `set`. Changes nothing.
struct DANNAN_API FetchMessage {
  std::string space;
  ReplicaSet set;
  Slot slot = 0;
  Name name;
  Ballot ballot;
  uint64_t offset = 0;
  uint64_t table = 0;
  std::optional<Bytes> since{};
  // A transfer's new set: the sender and the acceptor may be in either.
  std::optional<ReplicaSet> to{};
  // Each piece answered with the summary of the version it is from (0.16.0), asked only of an acceptor
  // that publishes summaries_advert: trailing, and written only when true, so a 0.15 acceptor reads every
  // fetch that does not ask.
  bool summaries = false;
  // A fetch begun again after a piece of another version (0.16.0): the holder loads the value whole once and
  // keeps it for the rest of the fetch, past fetch_keep_bytes if need be, charging what is past it to its
  // retained-memory ledger before it loads. `total` is the size the fetch was last told, for that charge;
  // `wait_ms` how long the fetch has left, the most the holder waits for room. Trailing after `summaries`,
  // which it needs: only a change of summary starts a fetch again.
  struct Restart {
    uint64_t total = 0;
    uint64_t wait_ms = 0;
  };
  std::optional<Restart> restart{};
};
// Refused; or not held (the acceptor has moved on from that ballot, or never held it); or
// held, with the answer's whole size and the piece at `offset`. `past`: the answer is only
// what lies past the fetch's `since`, not the whole value.
struct DANNAN_API FetchAnswer {
  std::optional<Refusal> refused;
  bool held = false;
  uint64_t total = 0;
  uint64_t offset = 0;
  Bytes piece{};
  bool past = false;
  // The store's summary of the version the piece is from (0.16.0), when the fetch asked for it: trailing,
  // and written only then.
  std::optional<Bytes> summary{};
};

// A page of the names one replica holds in a slot (the register layer, 0.13.0): for recovery and
// repair, so a slot of any size moves in pieces. Names after `after` (none: from the first), in
// byte order, at most `limit`. Changes nothing.
struct DANNAN_API NamesMessage {
  std::string space;
  Slot slot = 0;
  uint64_t table = 0;
  std::optional<Name> after{};
  uint32_t limit = 0;
};
// The slot's record as this replica holds it (none: unrecorded), and whether the move it records
// is not known to be committed; and a page of names, each with the ballot that last altered it and
// whether it holds a value; `more` when names lie past it.
struct DANNAN_API NamesAnswer {
  std::optional<Refusal> refused;
  std::optional<ReplicaSet> served;
  bool pending = false;  ///< Whether the move that `served` records is not known to be committed.
  /// With `pending`: the set that move leaves, so an asker outside `served` can catch up under it (named order 78). Written after
  /// `more` and only when present, so an answer with no pending move is the bytes 0.15.0 wrote.
  std::optional<ReplicaSet> pending_from;
  std::vector<Name> names;
  std::vector<Ballot> changed_at;
  std::vector<uint8_t> has_value;
  bool more = false;
  /// Whether an accept this node sent for each name is still on its way to another, which may yet bring it there: whoever looks
  /// the slot through leaves that name for later. Empty: none. Written beside `has_value`, only when set (0.16.0).
  std::vector<uint8_t> on_its_way{};
};
// Whether `a` sorts before `b` in byte order, compared a byte at a time: the order a names page
// keeps. Written out because GCC 14 at -O2 misreads std::vector's operator< (a memcmp whose bound
// it cannot see) as reading past an object (-Wstringop-overread), in release builds only.
DANNAN_API bool name_before(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept;
/// name_before() as the order of a set or a map keyed by Name.
struct DANNAN_API NameBefore {
  /// Whether `a` sorts before `b`.
  bool operator()(const Name& a, const Name& b) const noexcept { return name_before(a, b); }
};

// The most names one page carries, whatever a request asks for.
inline constexpr uint32_t max_names_page = 1024;

/// A page of what one acceptor holds under a prefix in a slot (0.16.0, the prefix guard): asked by a proposer to read a
/// prefix's revision, or to find why its promisers' revisions differ. It promises nothing and changes nothing.
struct DANNAN_API PrefixMessage {
  std::string space;            ///< The space the slot is of.
  uint64_t table = 0;           ///< The sender's table_fingerprint() of the space.
  ReplicaSet set;               ///< The set the asker takes to serve the slot; the sender and the acceptor are in it.
  Slot slot = 0;                ///< The slot.
  Bytes prefix;                 ///< The prefix; empty: every name.
  std::optional<Name> after{};  ///< Names after this one, itself under the prefix; none: from the first.
  uint32_t limit = 0;           ///< How many names at most, from 1 to max_names_page.
};
/// What a PrefixMessage is answered with.
struct DANNAN_API PrefixAnswer {
  std::optional<Refusal> refused{};          ///< Why nothing is told; none when it is.
  std::optional<ReplicaSet> served{};        ///< The set the slot is recorded as served by there (none: unrecorded).
  std::optional<ReplicaSet> pending_from{};  ///< The set it is moving from, while that move is not known to be committed.
  PrefixHeld held{};                         ///< The slot's forget floor, and the page's names in byte order.
  bool more = false;                         ///< Whether names under the prefix lie past the page's last.
};

/// A register operation forwarded by a node outside the slot's set to a member (0.16.0), which makes it
/// as its own Registers::apply() and answers the whole Outcome (encode_forward_answer). `set` is the set
/// the sender learned serves the slot, so the member starts from it; `slot` the one the sender's facade
/// placed the name in, which the member uses rather than its own; `deadline` what is left of the
/// caller's.
struct DANNAN_API ForwardMessage {
  std::string space;                     ///< The space the name is of.
  uint64_t table = 0;                    ///< The sender's table_fingerprint().
  ReplicaSet set;                        ///< The set the sender learned serves the name's slot.
  Slot slot = 0;                         ///< The name's slot, as the sender's facade placed it.
  RegisterOp op;                         ///< What to make.
  std::chrono::milliseconds deadline{};  ///< What is left of the caller's deadline.
};

/// The message's bytes, as decode_forward() reads them.
DANNAN_API net::Bytes encode(const ForwardMessage& message);
/// Refuses an unknown kind, a compare-and-set or set with no value, or a clear or forget with one. Bytes
/// after the fields it knows are passed over: a later version appends a field (an operation id, say) that a
/// 0.16 peer ignores, and changes the version byte only for what a 0.16 peer could not read.
DANNAN_API ForwardMessage decode_forward(std::span<const uint8_t> bytes);
/// One step of a transaction sent by a coordinator outside the slot's set to a member (0.16.0), which makes it as the
/// coordinator would there, and answers the whole Outcome and what the step tells beside it (encode_step_answer). The
/// other fields are as a ForwardMessage's.
struct DANNAN_API StepMessage {
  std::string space;                     ///< The space the transaction is in.
  uint64_t table = 0;                    ///< The sender's table_fingerprint().
  ReplicaSet set;                        ///< The set the sender learned serves the slot.
  Slot slot = 0;                         ///< The slot the step is made in.
  TxnStep step;                          ///< What to make.
  std::chrono::milliseconds deadline{};  ///< What is left of the step's time.
};

/// A step's answer: what the member's own change came to.
struct DANNAN_API StepAnswer {
  Outcome outcome;  ///< The change's.
  TxnTold told;     ///< What the step tells its coordinator beside it.
};

/// The message's bytes, as decode_step() reads them.
DANNAN_API net::Bytes encode(const StepMessage& message);
/// Refuses an unknown kind, lists past their bounds and a decision that is no record; what a member asks of the step
/// itself is unusable()'s. Passes over bytes after the fields it knows, as decode_forward().
DANNAN_API StepMessage decode_step(std::span<const uint8_t> bytes);
/// The answer's bytes, as decode_step_answer() reads them.
DANNAN_API net::Bytes encode(const StepAnswer& answer);
/// Refuses lists past their bounds; passes over bytes after the fields it knows, as decode_forward().
DANNAN_API StepAnswer decode_step_answer(std::span<const uint8_t> bytes);

/// A strict page of a slot's names, asked of a member by a node outside the slot's set (0.16.0): the member runs its own
/// Registers::names() and answers the page (encode_names_page). The other fields are as a ForwardMessage's.
struct DANNAN_API ListMessage {
  std::string space;                     ///< The space the names are of.
  uint64_t table = 0;                    ///< The sender's table_fingerprint().
  ReplicaSet set;                        ///< The set the sender learned serves the slot.
  Slot slot = 0;                         ///< The slot paged.
  std::optional<Name> after{};           ///< Names after this one; none: from the first.
  uint32_t limit = 0;                    ///< How many names at most, from 1 to max_names_page.
  std::chrono::milliseconds deadline{};  ///< What is left of the caller's deadline.
};

/// The message's bytes, as decode_list() reads them.
DANNAN_API net::Bytes encode(const ListMessage& message);
/// Refuses a limit of none or past max_names_page; passes over bytes after the fields it knows, as decode_forward().
DANNAN_API ListMessage decode_list(std::span<const uint8_t> bytes);
/// The page's bytes, as decode_names_page() reads them.
/// @throws std::invalid_argument for a page of more than max_names_page names.
DANNAN_API net::Bytes encode_names_page(const NamesPage& page);
/// Refuses more than max_names_page names, names out of byte order or past `last`, and names on a page that was not
/// proven; passes over bytes after the fields it knows, as decode_forward().
DANNAN_API NamesPage decode_names_page(std::span<const uint8_t> bytes);

/// A forward's answer: every field of the member's Outcome.
DANNAN_API net::Bytes encode_forward_answer(const Outcome& outcome);
/// Refuses lists past their bounds; passes over bytes after the fields it knows, as decode_forward().
DANNAN_API Outcome decode_forward_answer(std::span<const uint8_t> bytes);

// FNV-1a 64 over the slot count (4 bytes) and the genesis set as the wire writes it.
DANNAN_API uint64_t table_fingerprint(uint32_t slots, const ReplicaSet& genesis);

DANNAN_API net::Bytes encode(const PrepareMessage& message);
DANNAN_API net::Bytes encode(const AcceptMessage& message);
DANNAN_API net::Bytes encode(const PurgeMessage& message);
DANNAN_API net::Bytes encode(const SettleMessage& message);
/// The message's bytes, as decode_seed() reads them.
DANNAN_API net::Bytes encode(const SeedMessage& message);
DANNAN_API net::Bytes encode(const PrepareAnswer& answer);
DANNAN_API net::Bytes encode(const AcceptAnswer& answer);
/// The answer's bytes, as decode_seed_answer() reads them.
DANNAN_API net::Bytes encode(const SeedAnswer& answer);
DANNAN_API net::Bytes encode(const FetchMessage& message);
DANNAN_API net::Bytes encode(const FetchAnswer& answer);
DANNAN_API net::Bytes encode(const NamesMessage& message);
DANNAN_API net::Bytes encode(const NamesAnswer& answer);
/// The message's bytes, as decode_prefix() reads them.
DANNAN_API net::Bytes encode(const PrefixMessage& message);
/// The answer's bytes, as decode_prefix_answer() reads them.
DANNAN_API net::Bytes encode(const PrefixAnswer& answer);

DANNAN_API PrepareMessage decode_prepare(std::span<const uint8_t> bytes);
DANNAN_API AcceptMessage decode_accept(std::span<const uint8_t> bytes);
// A purge and a settle are answered as an accept is: refused, or done.
DANNAN_API PurgeMessage decode_purge(std::span<const uint8_t> bytes);
DANNAN_API SettleMessage decode_settle(std::span<const uint8_t> bytes);
/// Refuses names out of byte order (so none is there twice), or a count of states not the names'.
DANNAN_API SeedMessage decode_seed(std::span<const uint8_t> bytes);
DANNAN_API PrepareAnswer decode_prepare_answer(std::span<const uint8_t> bytes);
DANNAN_API AcceptAnswer decode_accept_answer(std::span<const uint8_t> bytes);
/// Refuses indices past max_names or out of order, or a refusal that lacks anything.
DANNAN_API SeedAnswer decode_seed_answer(std::span<const uint8_t> bytes);
DANNAN_API FetchMessage decode_fetch(std::span<const uint8_t> bytes);
// Refuses an answer whose piece lies outside its total, is over max_piece, or comes with
// "not held".
DANNAN_API FetchAnswer decode_fetch_answer(std::span<const uint8_t> bytes);
// Refuses a limit of zero or over max_names_page.
DANNAN_API NamesMessage decode_names(std::span<const uint8_t> bytes);
// Refuses a page over max_names_page, names out of byte order, a pending move with no record, or a set left with no pending move.
DANNAN_API NamesAnswer decode_names_answer(std::span<const uint8_t> bytes);
/// Refuses a limit of none or past max_names_page, and an `after` that is not under the prefix.
DANNAN_API PrefixMessage decode_prefix(std::span<const uint8_t> bytes);
/// Refuses a page past max_names_page or out of byte order, a name never accepted or altered above the ballot it was accepted at,
/// an intent where no value is held, a move with no record, `more` past no name, and a refusal that tells anything else.
DANNAN_API PrefixAnswer decode_prefix_answer(std::span<const uint8_t> bytes);

// A ballot as a third party compares it (Louhi's fencing token): the counter, then the
// node id, then the epoch, 40 bytes big-endian, so byte order is ballot order.
DANNAN_API std::array<uint8_t, 40> encode_ballot(const Ballot& ballot) noexcept;

}  // namespace dannan::agree
