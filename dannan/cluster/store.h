//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: the store port of the decided-space engine.
///
/// The votes of a data set live in the store of the system the set belongs to, beside the data, so
/// that one thing is lost or put back as a whole. This is what such a store keeps for the engine:
/// each register's state, each set's record (the formation its state belongs to, the closes it has
/// promised, the "opened" mark, its floors), a summary by which two members find where they
/// differ, and the store's own mark (the two stamps, the system incarnation, the starts and the
/// count of votes given).
///
/// A HEADER AHEAD OF ITS IMPLEMENTATION (2026-12-26): declared so that a hosted store can be written
/// and faked against it. The engine that calls it is the plan's step 5 and is written test-first;
/// names and shapes here may be corrected by those tests. Not here until its model passes: what an
/// offer over several keys stores (expect one more value a register, what stands beneath an offer
/// not yet whole, and small marks carried in `Register::engine`), a floor kept for one key, and the
/// intents of a change over several sets.
///
/// The engine calls one request at a time for a set, and several sets at once; requests for two
/// sets may finish in either order, whichever was called first. No call waits: each answers through
/// `done`, posted to the executor passed, exactly once and never inline. "Kept" means it survives a
/// crash at any point after `done`.
///
/// Nothing here grows without something that removes it: a set keeps one close, the highest; a
/// removal's record is dropped by the engine once every member holds it; the starts in a mark are
/// the engine's to shorten, and a store keeps the list it is given.

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/cluster.h"
#include "dannan/cluster/founding.h"
#include "dannan/cluster/registers.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"

namespace dannan::cluster {

/// One set: a group that decides one piece of data. For a space held whole by each holder the slot
/// is nought; for a host's register table it is the table's slot.
struct SetKey {
  System system;
  Space space;
  uint32_t slot = 0;
  bool operator==(const SetKey&) const = default;
};

/// A formation's number: (the founding's generation, the list version the set is placed at), in
/// that order. Both parts are read from the chain; a store keeps the number and never makes one.
struct Formation {
  uint64_t generation = 0;
  uint64_t version = 0;
  auto operator<=>(const Formation&) const = default;
  /// Nought and nought: no formation.
  bool none() const noexcept { return generation == 0 && version == 0; }
};

/// A round's ballot as a store keeps it: ordered by formation first, so nothing accepted in an older
/// formation outranks anything of a newer one.
struct Round {
  Formation formation;
  uint64_t number = 0;
  NodeId proposer;
  auto operator<=>(const Round&) const = default;
  bool zero() const noexcept { return formation.none() && number == 0; }
};

/// The store's summary of a value or of a part of the set: at most this many bytes, the store's to
/// choose. The engine compares two for equality and reads neither.
inline constexpr size_t max_digest = 64;
using Digest = Bytes;

/// What one member keeps for one register.
///
/// Two parts. The member's own (`promised`) is never levelled, never sent as the set's state and
/// never covered by the summary. The rest is the register as stored, which the summary covers
/// where a value is held. A removal's record (`accepted` not zero, no value) is outside the
/// summary: members drop it at different moments, each by its own act, and two members that hold
/// the same values have the same summary whichever has dropped. The engine compares a record only
/// at a name where two summaries differ, where every member answers its whole state for the name.
struct Register {
  /// The member's own: the highest round it has promised here.
  Round promised;

  /// The round the value was accepted in. Zero: nothing was ever accepted here.
  Round accepted;
  /// Whether a value is held. False with `accepted` not zero: a removal's record, kept until the
  /// engine drops it by keeping a default state in its place.
  bool has_value = false;
  /// The value, where it was loaded with values or is being kept. A state kept with `has_value`
  /// and no value keeps the value already held.
  std::optional<Bytes> value;
  /// The store's summary of the value, set by keep() for a value it takes.
  Digest summary;
  /// Where the value stands: the formation that decided it and the register's count.
  At at;
  /// The engine's own, kept with the state and covered by the summary, never read by the store.
  Bytes engine;

  /// Only in what is given to keep(), never loaded: a delta the store applies, in place, to the
  /// value it holds at exactly `base`: the round that value was stored in (`accepted`, as load()
  /// gives it), never the round of a mark the register carries by the "opened" rule.
  std::optional<Bytes> delta;
  Round base;
  /// Only in what is given to keep(), never loaded: the value held no longer counts (it is of an
  /// older formation, levelled away). A store that merges a taken value into the one it holds puts
  /// this one in its place instead.
  bool replaces = false;
};

/// The "opened" mark of a formation: the acceptance, in that formation, of the level it names at
/// every register of the set, named or not. A register not written since carries the mark's round
/// without being rewritten; the engine applies it when the register is read.
struct Opened {
  Formation formation;
  /// The round that carried it.
  Round round;
  /// The level it names, by the set's summary.
  Digest level;
  /// Whether this member knows the mark decided. Only then is the formation open here: a mark
  /// accepted and not known decided opens nothing.
  bool decided = false;
  /// The stamp floor it carries, and whether the floor is proven.
  contract::HlcStamp stamp_floor;
  bool stamp_floor_proven = true;
  /// The loss it reports, where the formation opened without everything an earlier one could have
  /// decided.
  LossMark loss;
};

/// The lease wait of a formation that opened over seats that did not close. A wait is counted on the
/// member's elapsed-time source, which a restart ends, so a member that starts with one not passed
/// counts it again in full.
struct LeaseWait {
  /// The formation it belongs to. None: no wait.
  Formation of;
  std::chrono::milliseconds length{0};
  /// The member's own: whether it has seen the wait pass.
  bool passed = false;
};

/// How a member holds a set's registers.
enum class Holding : uint8_t {
  /// It holds nothing of the set.
  nothing = 0,
  /// As a seed sent ahead of an opening: not the state of a formation, and nothing is voted on it.
  seed,
  /// As the state of the formation `SetRecord::state_of`.
  state,
};

/// What one member keeps for one set, beside its registers.
struct SetRecord {
  Holding held_as = Holding::nothing;
  /// The formation the registers held belong to.
  Formation state_of;
  /// The member's own: the highest target it has promised a close for (none: it has promised
  /// none). A close is durable, and the member votes no more in any formation of the set below its
  /// target, so a lower target promised earlier binds nothing more and is not kept.
  Formation closed_for;
  /// The newest mark held, decided or not.
  std::optional<Opened> opened;
  /// The directory's count of the space's end, where the member knows the space ended.
  std::optional<uint64_t> ended;
  /// The highest round any register this member dropped held: a round at or below it is taken at a
  /// register that holds nothing only as the model's rule allows.
  Round floor;
  /// No stamped change at or below it is taken; no lease is numbered at or below `lease_floor`.
  contract::HlcStamp stamp_floor;
  At lease_floor;
  LeaseWait lease_wait;
  /// The set's own loss mark: its newest formation that opened with a reported loss, kept whole,
  /// `made_with_no_store` included, until a newer one takes its place.
  LossMark loss;
};

/// What load() answers.
struct Loaded {
  SetRecord record;
  /// One state for each name asked for, in order; a name never seen is a default state.
  std::vector<Register> registers;
  /// The set's summary as it stands: the root of a tree over the registers that hold a value, as
  /// stored. It covers nothing of a member's own, no removal's record and nothing of the set's
  /// record, whose floors the engine compares beside it. The store keeps it up to date as writes
  /// land and never works it out by reading its keys.
  Digest level;
  /// The store directory whose mark the set's votes count toward.
  std::string directory;
};

/// One set held, as sets() answers it.
struct SetHeld {
  SetKey set;
  SetRecord record;
  /// The store directory whose mark the set's votes count toward.
  std::string directory;
};

/// What keep() is given: all of it is kept, as one durable step, or none of it.
struct Keep {
  /// The record, where it changes.
  std::optional<SetRecord> record;
  std::vector<Name> names;
  /// One state for each name. A default state may be dropped.
  std::vector<Register> registers;
  /// How many votes and acknowledgements this step gives: added to the store's count in the same
  /// durable step. A store may keep the count a set and answer a directory's as the sum.
  uint32_t votes = 0;
};

/// What keep() did.
struct Kept {
  /// Kept, durably.
  bool kept = false;
  /// Not kept: these names, by index, carried a delta that could not be applied and are asked for
  /// whole. Not kept with this empty: the failure is the outcome's.
  std::vector<size_t> need_whole;
  /// The set's summary after the step.
  Digest level;
};

/// One step of the walk by which two members find where they differ: the parts beneath one part
/// of the summary's tree, or the registers of a part that has no parts beneath.
struct Branch {
  struct Part {
    /// The part's place in the tree, the store's to choose; given back to branch() to go beneath.
    Bytes path;
    Digest digest;
  };
  struct Leaf {
    Name name;
    /// The summary of that one register as stored.
    Digest digest;
  };
  std::vector<Part> parts;
  std::vector<Leaf> leaves;
};

/// A piece of a value, for a fetch.
struct Piece {
  Bytes bytes;
  /// Whether `bytes` is only what lies past the `since` asked with (false: of the whole value).
  bool past = false;
  /// Where `bytes` begins in what it is part of, and the size of that; none: it runs to its end.
  uint64_t offset = 0;
  std::optional<uint64_t> total;
  /// The store's summary of the version of the value the piece is from, so that a fetch that finds
  /// it changed starts again.
  Digest summary;
};

/// One start of a store's node, as the store remembers it.
struct Start {
  uint64_t number = 0;
  /// The random stamp made at that start.
  Bytes stamp;
  /// The store's count of votes when that start began.
  uint64_t count = 0;
  /// Whether the stamp was shown to any peer: kept, durably, before the first send of the start,
  /// at whatever time in the start that send comes. A start never shown is remembered by no peer,
  /// so the engine need not keep it past the next start.
  bool shown = false;
  bool operator==(const Start&) const = default;
};

/// A store directory's own mark. Missing altogether in a directory that was recorded as held, or
/// carrying neither stamp Dannan's state holds, the directory's stores are lost.
struct StoreMark {
  /// The last two stamps written, newest first. Dannan's state keeps the same two; a store carrying
  /// either is whole.
  Bytes newest;
  Bytes previous;
  /// The system incarnation the store belongs to. A store of an incarnation below the list's is
  /// never voted from.
  uint64_t incarnation = 0;
  /// The starts remembered, oldest first, the present one last. The engine shortens the list; a
  /// store keeps the list it was last given, whatever its length. It has no fixed bound: the engine
  /// keeps every start from the lowest one it last heard a member of the list remember, so it grows
  /// while a member is away and shrinks when that member is heard or leaves the list.
  std::vector<Start> starts;
  /// The votes and acknowledgements durably given. It is read for one thing: a peer that remembers
  /// a higher count than the store holds shows that the store was put back from a copy. So a count
  /// too high is harmless, a count too low is the fault, and it never goes down.
  uint64_t votes = 0;
};

/// The store of one hosted system on this node, as the engine is handed it. Thread-safe: any call
/// from any thread.
///
/// A call that could not happen fails with a fault: `store_unavailable` where the store cannot be
/// read now and nothing is concluded, `stores_lost` where it is gone. A load that finds nothing
/// succeeds with a default record and default states.
class SetStore {
 public:
  virtual ~SetStore() = default;

  /// What is held for `names` in `set`: its record, one state a name, and the summary.
  /// @param values without, each state's value is left empty, with `has_value` and `summary`
  ///   saying what is held.
  virtual void load(const SetKey& set, std::vector<Name> names, bool values, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<Loaded>> done) = 0;

  /// Keeps all of `keep` for `set` as one durable step, or nothing of it.
  /// - A state carrying a value is given the store's summary of it, at most `max_digest` bytes.
  /// - A state with `has_value` and no value keeps the value and summary already held.
  /// - A state with a `delta` has it applied to the value held at exactly its `base`. Every delta
  ///   is checked before any is applied; one that cannot be applied answers `need_whole`, and
  ///   nothing is kept.
  /// - A state with `replaces` is put in place of what is held, never merged into it.
  /// - In a merged space that takes decided calls, merged data has no round and is the store's
  ///   own: nothing here replaces it.
  ///
  /// A store clears nothing on its own: a record whose `state_of` or `held_as` changed leaves every
  /// register as it was. The engine finds what a new formation does not hold with branch() and
  /// removals() and keeps an empty state for each of those names, `promised` left set where the
  /// promise is of the new formation. A register may be dropped only when its whole state is
  /// default; drop() alone clears a set.
  ///
  /// Bringing a set to a formation's level comes as several calls, each bounded in registers and in
  /// bytes of values by the engine's settings (one register over the bound comes alone): first the
  /// record with the mark decided, then the registers, then the record with `held_as` and
  /// `state_of` changed. Between the first and the last the registers are of no one formation: the
  /// member does not vote in the new one and does not count as holding its state, and after a crash
  /// the engine begins the levelling again. A store needs to know nothing of this: each call is
  /// whole in itself, and the summary it answers is of the registers as they then stand.
  virtual void keep(const SetKey& set, Keep keep, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Kept>> done) = 0;

  /// One step of the walk: what lies beneath `path` in the set's summary (empty: beneath the root).
  virtual void branch(const SetKey& set, Bytes path, contract::Deadline deadline, contract::Executor executor,
                      contract::Done<contract::Outcome<Branch>> done) = 0;

  /// A piece of the value of `name` held at exactly `round`, the round it was stored in
  /// (`Register::accepted`, as load() gives it), never a mark's; nothing if the name holds another
  /// round or no value. With `since` (a summary this store gave) it may answer only what it keeps
  /// past that summary, saying so with `past`; it may always answer of the whole. It may answer
  /// just the range asked for, or any part that holds it, or the whole.
  virtual void value(const SetKey& set, Name name, Round round, std::optional<Digest> since, uint64_t offset, uint64_t length, contract::Deadline deadline,
                     contract::Executor executor, contract::Done<contract::Outcome<std::optional<Piece>>> done) = 0;

  /// The sets held, with their records, after `after` in the store's own order and at most `limit`:
  /// read after a start, to find the formations that are due and not open.
  virtual void sets(std::optional<SetKey> after, uint32_t limit, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<std::vector<SetHeld>>> done) = 0;

  /// The names of `set` at which a removal's record is held, after `after` in the store's own order
  /// and at most `limit`: read after a start, to go on dropping the records every member holds.
  virtual void removals(const SetKey& set, std::optional<Name> after, uint32_t limit, contract::Deadline deadline, contract::Executor executor,
                        contract::Done<contract::Outcome<std::vector<Name>>> done) = 0;

  /// Drops everything held for `set`, durably: its registers, its record and its part of the
  /// summary. For a set this member has left, once the formation that left it out has opened, and
  /// for an ended space once its end is whole. The set's count of votes stays in its directory's
  /// count. In a merged space that takes decided calls only the decided part goes.
  virtual void drop(const SetKey& set, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<bool>> done) = 0;

  /// The mark of one store directory. A directory that holds no mark answers an empty one.
  virtual void mark(const std::string& directory, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<StoreMark>> done) = 0;

  /// Keeps a directory's mark, durably. At a start the new stamp is kept here first and in Dannan's
  /// own state second. `votes` is not lowered: the store keeps the higher of its count and the
  /// mark's.
  virtual void keep_mark(const std::string& directory, StoreMark mark, contract::Deadline deadline, contract::Executor executor,
                         contract::Done<contract::Outcome<bool>> done) = 0;
};

}  // namespace dannan::cluster
