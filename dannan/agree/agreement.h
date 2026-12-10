//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Leaderless per-key agreement over the cluster: the runtime around caspaxos.h's rules.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dannan/agree/caspaxos.h"
#include "dannan/agree/operations.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/net/codec.h"
#include "dannan/net/message.h"

/// Leaderless per-key agreement (TODO/2026-11-15-agreement-design.md, and docs/guide/founding.md):
/// a hosted system serves its space's acceptors with a store of its own, and changes registers from
/// any node; Dannan stores nothing.
namespace dannan::agree {

/// How long an attempt's first round waits for each prepare, accept and fetch answer before a
/// silent acceptor counts as not answering and the attempt retries, or a fetch moves to the next
/// holder; doubled with each attempt of a change, and never past its deadline, so one silent
/// acceptor never holds a change until its deadline.
inline constexpr std::chrono::milliseconds first_round{250};

/// One space's acceptor state, the hosted system's to keep: in memory (MemoryStore), or durably
/// before keep() says it is done.
///
/// Called one request at a time per space; `done` may be called from any thread, never inline from
/// a store's lengthy work on the caller's strand. Names are kept per slot, and each slot has its
/// record.
class AcceptorStore {
 public:
  virtual ~AcceptorStore() = default;
  /// What is held for `names` in `slot`: the slot's record, the space's floor, and one state per name
  /// in order (a name never seen is a default AcceptorState).
  /// @param every Held::names and Held::states go on with every other name held in the slot, in any
  ///   order: a transfer moves them all.
  /// @param values without, each state's value is left empty, with `has_value` and `summary` saying
  ///   what is held (a value-less prepare).
  virtual void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) = 0;
  /// What keep() did: everything, or nothing.
  struct Kept {
    /// Kept, durably.
    bool kept = false;
    /// Not kept, and these names (by index in `held`) asked for whole: their delta could not be
    /// applied. Not kept with this empty: it could not keep at all, and the request is refused.
    std::vector<size_t> need_whole{};
  };
  /// Keeps all of `held` for `slot`, as one durable step, all of it or nothing: the record, the
  /// floor, and each name's state (a default state may be dropped).
  /// - A state carrying a value is given the store's summary of it, at most max_summary bytes.
  /// - A state with `has_value` and no value keeps the value and summary already held.
  /// - A state with a `delta` has it applied, in place, to the value held at exactly its `base`, and
  ///   the result summarised. Every delta is checked before any is applied; one the store cannot
  ///   apply answers `need_whole`, and nothing of `held` is kept.
  ///
  /// "Kept" means it survives a crash at any point after `done`.
  virtual void keep(Slot slot, const Held& held, std::function<void(Kept)> done) = 0;
  /// What value() answers.
  struct Fetched {
    /// The value, or only what lies past the `since` asked with.
    Bytes bytes;
    /// Whether `bytes` is only what lies past `since` (false: the whole value).
    bool past = false;
  };
  /// The value of `name` held at exactly `ballot`, for a proposer's fetch; nothing if the name holds
  /// another ballot or no value. With `since` (a summary this store gave, asked for by the owner's
  /// reduction), it may answer only what it keeps past that summary, in the owner's form, saying so
  /// with `past`; it may always answer whole instead. The default loads the name and answers the
  /// whole value; a store holding large values may answer from where it keeps them.
  virtual void value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, std::function<void(std::optional<Fetched>)> done) {
    (void)since;
    load(slot, std::vector<Name>{name}, false, true, [ballot, done = std::move(done)](Held held) {
      if (held.states.size() == 1 && held.states[0].accepted == ballot && held.states[0].value) return done(Fetched{std::move(*held.states[0].value), false});
      done(std::nullopt);
    });
  }
  /// Whether this acceptor may vote: false after a restart that lost its state, until it has caught
  /// up. A store that votes with lost state can commit two values for one name.
  virtual bool ready() const = 0;
  /// Every slot record the store holds, for the slot advert after a start. The default holds none,
  /// and the advert fills as requests arrive.
  virtual void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) { done({}); }
  /// Told when Agreement::recover() has caught every slot this node serves up (0.13.0), so a store
  /// that lost its state may say ready() from now on. The default does nothing.
  virtual void caught_up() {}
};

/// What an agreement call did, and who said what: never a boolean.
struct Outcome {
  /// Whether it committed.
  bool committed = false;
  /// Committed: one value per name (none: absent).
  std::vector<std::optional<Bytes>> values;
  /// Committed: the ballot that last altered each name (a fencing token).
  std::vector<Ballot> changed_at;
  /// Committed: the change's result, from the attempt that committed.
  Bytes result;
  /// The ballot it committed at.
  Ballot ballot;
  /// The acceptors that took the last round.
  std::vector<identity::NodeId> accepted;
  /// Those that refused it.
  std::vector<identity::NodeId> refused;
  /// Those that did not answer.
  std::vector<identity::NodeId> silent;
  /// Not committed: why. A set refusal names the set the slot is served by.
  std::string why;
  /// Not committed, and an accept of this change may have been taken and built on: it may have taken
  /// effect, once (never twice). Settle it by reading back, or by the owner's own mark in the value.
  /// Never set when committed.
  bool unknown = false;
  /// A set refusal: the set that serves the slot now, and its version.
  std::optional<ReplicaSet> serving;
  /// A transfer: the names it carried to the new set.
  std::vector<Name> names;
  /// Unfinished transfers this call finished on its way.
  uint32_t finished = 0;
  /// Attempts made, retries included.
  uint32_t attempts = 0;
  /// Committed in one round, on the fast path.
  bool fast = false;
  /// forget(): every replica held the tombstone and was told to purge it.
  bool forgotten = false;
  /// The change's function declined (Changed::decline, 0.13.0): nothing was written, `committed`
  /// and `unknown` are false, and `values` hold what the function was given, read from a
  /// majority. Told apart from not decided (a minority side, the deadline, unknown).
  bool declined = false;
  /// change_deltas(): the acceptors that needed a name whole, which it does not carry; the owner
  /// catches them up by its own copy, or by an identity change().
  std::vector<identity::NodeId> need_whole;
};

/// A commit notice (0.13.0, the register layer): a change that altered a register committed, told
/// to the slot's replicas that asked for notices. Best effort and at most once: never retried and
/// never waited for. Gaps are seen by chaining: `previous` is the version the change replaced, so
/// a receiver whose view holds another version, or none for a name with a `previous`, missed one.
struct Notice {
  /// The space and slot.
  std::string space;
  /// The slot.
  Slot slot = 0;
  /// The register.
  Name name;
  /// version_of(changed_at) after the commit.
  Bytes version;
  /// version_of(the changed_at it replaced); empty for a name that held nothing.
  Bytes previous;
  /// The new value, inline when it is at most the inline bound (and not a value-less change's);
  /// otherwise read it.
  std::optional<Bytes> value;
  /// The register now holds nothing (a forget's tombstone, a change to absent).
  bool deleted = false;
  /// Delivered by repair, not by a commit: `previous` is empty, and a receiver applies it only if
  /// it is newer than what it holds.
  bool repair = false;
};

/// The inline bound's default (the maintainer, 2026-11-29): the node setting agree.notice_inline.
inline constexpr size_t default_notice_inline = 4096;
/// The ceiling's default: the most a notice carries inline, sent or taken (agree.notice_ceiling;
/// 0.13.0, the audit: the node's to set, alike on every node).
inline constexpr size_t max_notice_inline = 16384;

/// How a space is served beyond its store.
struct ServeOptions {
  /// Told each notice for a name of this space this node serves, on `executor` (empty: the
  /// Agreement's). Empty: no notices are asked for, and none are sent here.
  std::function<void(Notice)> on_committed;
  /// Where on_committed runs.
  boost::asio::any_io_executor executor;
  /// Anti-entropy (0.13.0, opt-in, needs on_committed): each slot this node serves is compared with
  /// a replica's once per interval, and repaired when what notices told this node differs from what
  /// the replicas hold two rounds running (once may be an accept not yet committed). It finds what
  /// chaining cannot: a lost notice on a name never changed again. A repair delivers each of the
  /// slot's registers as a Notice with `repair` set. Zero, the default: off.
  std::chrono::milliseconds anti_entropy{0};
};

/// What anti-entropy has done for a space on this node, for Status.
struct AntiEntropyStats {
  /// Slots compared.
  uint64_t rounds = 0;
  /// Comparisons that differed (or found nothing known yet).
  uint64_t mismatches = 0;
  /// Slots repaired.
  uint64_t repairs = 0;
  /// Registers delivered by repairs.
  uint64_t names_repaired = 0;
};

/// How long a proposer may count the promises of one prepare: a majority of them not complete within
/// it of the prepare's start is dropped, and the prepare made again under a new ballot (0.15.0). Not
/// a tuning, as every node relies on every other's: past it, a promise an acceptor forgot in a
/// restart is counted by nobody.
///
/// Measured on each node's own steady clock, which stops while its machine is suspended: a proposer
/// suspended between a promise and its count, and woken after the promiser recovered, may still count it.
inline constexpr std::chrono::milliseconds promise_life{10000};
/// How long Agreement::recover() waits before it reads anything, so that every promise this node gave
/// before its restart is past promise_life; a tenth more, for clocks that do not run at one rate.
/// Whoever recovers by catch_up() alone owes the same wait, from the restart.
inline constexpr std::chrono::milliseconds recovery_wait = promise_life + promise_life / 10;

/// The runtime's pacing and bounds (0.13.0, the audit: the caller's, these defaults as before).
/// None of it is on the wire, so nodes of one cluster may differ.
struct AgreementTuning {
  /// An attempt's first round's wait for each answer (agree::first_round). A prepare's is never
  /// longer than promise_life.
  std::chrono::milliseconds first_round = agree::first_round;
  /// How many times the round's wait doubles, attempt by attempt; at most 30.
  uint32_t round_doublings = 16;
  /// The ceiling on a retry's random pause; it grows 1, 2, 4 ... ms up to this. Zero: a retry
  /// pauses 1 ms, unjittered.
  std::chrono::milliseconds retry_jitter{50};
  /// How long a commit notice waits for its answer before it is let go.
  std::chrono::milliseconds notice_wait{2000};
  /// How long a recovery or repair waits for one replica's page of a slot's names before it asks
  /// the next.
  std::chrono::milliseconds page_wait{1000};
  /// How many slots found() rounds at once; at least 1.
  uint32_t found_window = 16;
  /// How many names a recovery or repair reads in one strict read; at least 1.
  size_t catch_up_batch = 256;
  /// How many name lists the fast path remembers, the oldest forgotten first; 0: no fast path.
  size_t fast_path_entries = 65536;
  /// How many times one Registers call follows a refusal to a newer set.
  uint32_t registers_moves = 8;
};

/// Leaderless per-key agreement over the cluster, as Context::agreement().
///
/// Each space a hosted system serves is divided into slots (slot_of()), each served by a replica set
/// whose acceptors vote on every change to its names. Anything in the stack that can use agreement
/// uses this, and builds no consensus of its own. Every call takes a deadline, an executor and a
/// `done` posted to it once; every call may be made from any thread.
///
/// @code
/// auto& agreement = context.agreement();
/// agreement.serve("mine", "mine", std::make_shared<agree::MemoryStore>(executor, true));  // on every serving node
/// const auto slot = agree::slot_of(name, agreement.table().slots);
/// agreement.change("mine", slot, {name}, replicas, version, [&](auto current) {
///   agree::Changed out;
///   out.values.assign(current.size(), new_value);
///   return out;
/// }, {}, std::chrono::seconds(5), executor, [](agree::Outcome out) {
///   if (!out.committed && out.serving) { /* the slot moved: retry on out.serving */ }
/// });
/// @endcode
class Agreement {
 public:
  /// The way to call a peer: the reply's payload, or nothing and why. Told once.
  using Call = std::function<void(const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline,
                                  std::function<void(std::optional<net::Bytes>, std::string)> done)>;
  /// Whether a node advertises `capability` (a space's owner's).
  using Advertises = std::function<bool(const identity::NodeId& node, const std::string& capability)>;
  /// Runs `task` once `after` has passed on the injected time: retries' backoff and the deadline.
  /// Empty: a timer on the executor reading the time source. The simulation harness gives its own,
  /// so a run's every wait is an event in its world.
  using Schedule = std::function<void(std::chrono::milliseconds after, std::function<void()> task)>;
  /// Sets this node's advert `key` to `value`, or withdraws it (none).
  using Publish = std::function<void(const std::string& key, std::optional<net::Bytes> value)>;
  /// Every node's advert `key`, by node.
  using Adverts = std::function<std::vector<std::pair<identity::NodeId, net::Bytes>>(const std::string& key)>;

  /// The advert a node's served slots of `space` are published under: one bitmap of ceil(slots / 8)
  /// bytes, bit i (slot i % 8 of byte i / 8, low bit first) set where this node's record says it
  /// serves slot i. A hint, never authority: the acceptors' records and their refusals are the truth.
  static std::string slot_advert(const std::string& space) { return "agree.slots/" + space; }
  /// The advert a node's slot table is published under: its fingerprint (table_fingerprint), a u64.
  /// A node whose table differs is refused when it joins, as well as at every agreement request.
  static std::string table_advert() { return "agree.table"; }
  /// The advert a node publishes while it asks for `space`'s notices: a proposer sends a commit's
  /// notice only to the replicas that publish it.
  static std::string notice_advert(const std::string& space) { return "agree.notices/" + space; }

  /// The runtime's pacing and bounds (AgreementTuning).
  using Tuning = AgreementTuning;

  /// The cluster's slot table, fixed for its life.
  struct Table {
    /// The slot count.
    uint32_t slots = default_slots;
    /// The genesis set, which serves a slot no acceptor has recorded, as version 0.
    ReplicaSet genesis;
  };

  /// The node builds its own; a test or the simulation may build one directly.
  /// @param executor runs the proposers' and acceptors' steps.
  /// @param epoch the node's durability epoch, so a restart never reuses a ballot.
  /// @param publish and @p adverts carry the slot advert; without them there is none.
  /// @param tuning the runtime's pacing and bounds.
  /// @throws std::invalid_argument for a table of no slots or more than max_slots, or a tuning with
  ///   a first round or page wait of zero or less, more than 30 doublings, a negative jitter or
  ///   notice wait, or a window or batch of 0.
  Agreement(boost::asio::any_io_executor executor, identity::NodeId self, identity::NodeId epoch, Table table, Call call, Advertises advertises,
            const contract::TimeSource* time, Schedule schedule = {}, Publish publish = {}, Adverts adverts = {}, Tuning tuning = {});
  /// Ends every call in flight.
  ~Agreement();
  /// Not copyable.
  Agreement(const Agreement&) = delete;
  /// Not copyable.
  Agreement& operator=(const Agreement&) = delete;

  /// Serves `space`'s acceptors on this node from `store`, to proposers advertising `capability`
  /// (only the owner's nodes vote or write).
  /// @throws std::invalid_argument for an empty or overlong space, or one already served.
  void serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store);
  /// As above, with commit notices asked for (ServeOptions::on_committed).
  void serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store, ServeOptions options);

  /// What anti-entropy has done for `space` here; nothing when it is not on for it.
  std::optional<AntiEntropyStats> anti_entropy(const std::string& space) const;

  /// The inline bound for the notices this node sends: a value at most this long travels in the
  /// notice. The node sets it from agree.notice_inline.
  /// @throws std::invalid_argument above the ceiling (set_notice_ceiling, max_notice_inline by
  ///   default).
  void set_notice_inline(size_t bytes);
  /// The most a notice carries inline, sent or taken: a notice whose value is longer is refused
  /// (400). The node sets it from agree.notice_ceiling; every node of a cluster sets the same. An
  /// inline bound above it is lowered to it.
  void set_notice_ceiling(size_t bytes);
  /// Stops serving `space`.
  void unserve(const std::string& space);

  /// The slot table.
  const Table& table() const noexcept;
  /// The tuning it was built with.
  const Tuning& tuning() const noexcept;
  /// This node's id: a proposer must be a member of the set it names.
  const identity::NodeId& self() const noexcept;

  /// A new operation id: this node's id, its durability epoch and a counter, so no node and no
  /// restart ever issues one twice (Mimir 2c). Thread-safe; waits on nothing.
  OperationId operation_id();

  /// The nodes whose advert says they serve `slot` of `space`, sorted: where to look first for a
  /// slot that has moved. A stale or wrong hint costs one refusal, which names the set and its
  /// version. Empty when no node advertises it.
  std::vector<identity::NodeId> hint(const std::string& space, Slot slot) const;

  /// Changes `names`, all of `slot`, together over `replicas` (version `version` of the slot's
  /// configuration): `change` is given their current values and returns the new ones and a result.
  ///
  /// Retries above any higher ballot it hears of, with backoff, finishing a transfer to its set that
  /// it finds unfinished, until committed, refused for its set (`Outcome::serving` says which serves
  /// the slot), or `deadline` passes on the injected time. A change is never applied twice: a retry
  /// that cannot tell whether another proposer built on an earlier accept of it ends
  /// `Outcome::unknown`, unless the change says it is repeatable (Changed::repeatable).
  /// @param reduce how a majority's answers become each name's current value; empty: the
  ///   highest-ballot answer's.
  /// @throws std::invalid_argument for more than one name, until atomic commit (item 26): a change of
  ///   several names could be half taken. A read may name several.
  void change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// A value-less change: `change` is given each name's base (ballot, summary, whether it holds a
  /// value, whether this node's own acceptor holds exactly it) and returns a delta per name, or
  /// declines. No value is fetched, built or sent: holders take the delta. It commits on a majority
  /// that takes it; an acceptor needing a name whole is not counted and is named in
  /// Outcome::need_whole. `Outcome::values` is empty; `changed_at` is set.
  void change_deltas(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, DeltaChange change,
                     std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// A strict read: an identity change, so it returns only what a majority holds; a minority side is
  /// refused. Values in Outcome::values, one per name.
  void read(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Reduce reduce,
            std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Moves `slot` from `from` (version `from_version`) to `to` (a higher version): one round on
  /// majorities of both sets, carrying every name the old set holds, then settled at both, after
  /// which a proposer naming the old set is refused and told the new one. Safe for any two sets;
  /// growing one node at a time is the hosted system's choice. A slot holding more names than one
  /// message carries is refused, saying so.
  void transfer(std::string space, Slot slot, std::vector<identity::NodeId> from, uint64_t from_version, std::vector<identity::NodeId> to, uint64_t to_version,
                std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// Founds `space`: records every slot as served by the genesis set, one change per slot with no
  /// names, so the genesis constant is used once. Committed when every slot is; otherwise `why` names
  /// the first slot that was not. Repeatable.
  /// @param deadline one deadline for the whole founding (0.12.0): every slot's round ends by it, and
  ///   a slot not begun when it passes is not tried.
  void found(std::string space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Deletes `names`: commits a tombstone (no value), and only once every replica is seen to hold it,
  /// purges it, each acceptor raising its space's floor past what the names held so no stale
  /// proposer brings a value back. A replica that cannot be reached leaves the tombstone in place,
  /// which reads as absent; `Outcome::why` says so and the call may be repeated. Committed: the
  /// tombstone is committed; forgotten is said in `Outcome::forgotten`. A name written again by
  /// another before this call learnt that its tombstone was taken keeps that value: committed, not
  /// forgotten, with the newer value in `Outcome::values`.
  void forget(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// For a store that restarted without its state (the design's restart rule): a strict read of
  /// `names` at a majority of the other replicas, installed into this node's store for `space` at the
  /// committing ballot, with the slot recorded as served by `replicas`. The store says ready() once
  /// every name it serves has caught up, by this or by its own transfer.
  ///
  /// An unfinished transfer it meets is finished first, to this set or from it; from it, the call then
  /// ends not committed, with the set that serves the slot in Outcome::serving.
  ///
  /// recover() does the whole of a restart. A caller that does it by this call alone owes what
  /// recover() does besides: recovery_wait between the restart and its first call; the names any of
  /// enough replicas holds, those holding a promise and no value included; and one call for a slot
  /// with no names.
  void catch_up(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// A register recover() hands over: its slot, its name, its value (none: absent) and its version.
  using Recovered = std::function<void(Slot slot, const Name& name, const std::optional<Bytes>& value, const Bytes& version)>;

  /// Recovers `space` for a store that restarted without its state (0.13.0, Mimir 2a): every slot
  /// whose set includes this node has its names paged (never a whole slot in one message) and caught
  /// up in batches (catch_up()); each register goes to `on_register` on `executor`; and the store is
  /// told caught_up() at the end.
  ///
  /// The names are those any of enough ready replicas holds, promises included: enough that one of
  /// them was in every majority this node voted in (both others of three, three others of five;
  /// 0.15.0). So it needs that many of the slot's other replicas ready: a cluster whose every node
  /// lost its state recovers nothing. One that fails, or is silent for AgreementTuning::page_wait, is
  /// left for the next; while too few have answered, the rest are asked again until the deadline.
  ///
  /// It waits recovery_wait before it reads anything (0.15.0), except where this node is the only one
  /// there is: a promise given before the restart is forgotten here, and may be counted until then. A
  /// deadline within that wait fails at once. See promise_life for what it trusts of the clock.
  ///
  /// A transfer it finds half done is finished. A slot that has moved to a set without this node is
  /// recorded here as moved, so the set it left is refused, and hands over no register. A slot that
  /// moves while it is recovered is begun again, and may hand a register over twice.
  ///
  /// Committed when every such slot is caught up; otherwise `why` names the first that was not. One
  /// deadline for the whole; an Agreement destroyed meanwhile ends it, not committed.
  /// @throws std::invalid_argument for a space this node does not serve.
  void recover(std::string space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Recovered on_register,
               std::function<void(Outcome)> done);

  /// A peer's agreement request (prepare, accept, purge or settle), answered through `answer`, later.
  /// The node routes them here.
  /// @return the message to answer at once when it cannot be served (an unknown space, a refusal
  ///   before the store is asked), or nothing when the answer will be given.
  std::optional<net::Message> serve_request(const identity::NodeId& from, const net::Message& request, std::function<void(net::Message)> answer);

  /// @cond internal
 private:
  struct Core;
  struct Run;
  struct Recovery;
  struct Repair;

  // The core's own forms of any_change() and catch_up(), for work that must not hold the Agreement
  // (recover()); and a read's identity change. `finish_moves`: an unfinished transfer from the
  // change's own set is finished too, as one to it always is.
  static void any_change_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                            uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                            std::function<void(Outcome)> done, bool finish_moves = false);
  static void catch_up_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                          uint64_t version, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  static Change identity_change();
  // Starts anti-entropy's rounds for a space just served.
  static void start_repair(const std::shared_ptr<Core>& core, const std::string& space, std::chrono::milliseconds interval);

  // change() without its one-name rule: a read's identity change may name several.
  void any_change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce,
                  std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  // Shared with every change in flight, so none outlives what it uses.
  std::shared_ptr<Core> _core;
  /// @endcond
};

}  // namespace dannan::agree
