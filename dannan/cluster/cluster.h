//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The cluster contract, version 2: what a hosted system reads of the cluster and asks of it.
///
/// A FIRST HEADER (2026-12-26): declared so that hosts can write their ports and fakes against it.
/// Nothing in Dannan implements these yet; names and shapes may still be corrected until the
/// contract's second version works (the plan's step 7). Decided registers are in registers.h. Not
/// here until its model passes: a change over several registers of one set or over several sets.
///
/// Three ports, each an abstract class a host is handed by reference and can fake:
///   Cluster   the founding, the list, this node's states, placement, events, numbers, the records
///             a host may ask for, and the held mark;
///   Clock     the corrected time, its bound, and whether this node is inside it;
///   Operator  the acts an operator runs, by Dannan's tool or by a host's one-time setup step.
/// A value "readable at once" is a plain call that never waits and may be made from any thread. An
/// asynchronous call takes its arguments, then a deadline, the caller's executor and `done`, which
/// is posted to that executor exactly once and never called inline. Where a failure goes is one
/// rule for every call, stated beside `fault_of` in reason.h: the fault says in one word, the value
/// says the rest.

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/cluster/founding.h"
#include "dannan/cluster/list.h"
#include "dannan/cluster/reason.h"
#include "dannan/cluster/registers.h"
#include "dannan/cluster/standing.h"
#include "dannan/contract/completion.h"
#include "dannan/contract/hlc.h"

namespace dannan::cluster {

/// A state of this node. Several can hold together (a member can be cut off and have one store
/// lost), so each is one bit. A host never reads a node in any state but `member` alone as whole.
enum class NodeState : uint16_t {
  /// Never founded and never a member: it holds no store and serves nothing.
  not_founded = 1u << 0,
  /// Holds identity and data from an older version, and no founded record.
  unfounded = 1u << 1,
  /// Has asked; its `joined` record is not yet decided.
  joining = 1u << 2,
  /// In the list, not retired.
  member = 1u << 3,
  /// A member with no lease on the list.
  cut_off = 1u << 4,
  /// A member one of whose recorded stores is missing or changed; for that store only.
  stores_lost = 1u << 5,
  /// A recorded store cannot be read now; nothing is known lost.
  store_unavailable = 1u << 6,
  /// A member whose state was put back from a copy.
  restored = 1u << 7,
  /// Has asked to go; its sets are moving off it.
  leaving = 1u << 8,
  /// The list says so.
  retired = 1u << 9,
  /// Of a founding that a newer founding was made over, and not carried on.
  former = 1u << 10,
  /// Wiped, or joined as new, where stores set aside or a host's leftovers remain.
  stranger = 1u << 11,
};

/// The state's name as the design writes it.
constexpr std::string_view node_state_name(NodeState state) noexcept {
  switch (state) {
    case NodeState::not_founded:
      return "not_founded";
    case NodeState::unfounded:
      return "unfounded";
    case NodeState::joining:
      return "joining";
    case NodeState::member:
      return "member";
    case NodeState::cut_off:
      return "cut_off";
    case NodeState::stores_lost:
      return "stores_lost";
    case NodeState::store_unavailable:
      return "store_unavailable";
    case NodeState::restored:
      return "restored";
    case NodeState::leaving:
      return "leaving";
    case NodeState::retired:
      return "retired";
    case NodeState::former:
      return "former";
    case NodeState::stranger:
      return "stranger";
  }
  return "unknown";
}

/// The states that hold on this node now.
struct NodeStates {
  uint16_t bits = 0;
  constexpr bool has(NodeState state) const noexcept { return (bits & static_cast<uint16_t>(state)) != 0; }
  bool operator==(const NodeStates&) const = default;
};

/// How this node came to be a member: the cause the `member` state is told with.
enum class MemberCause : uint8_t { founded = 0, joined, founded_over, joined_as_former, back_from_away };

/// What placement is asked.
struct PlaceQuery {
  System system;
  /// The space's identity, and the slot of its register table (nought where the space is one set).
  Space space;
  uint64_t space_count = 0;
  uint32_t slot = 0;
  /// A shared placement name: spaces placed under one name sit on the same members. Empty: none.
  std::string shared_name;
  /// The list version to place at. None: the version held.
  std::optional<uint64_t> at_version;
};

/// What placement answers. `members`, the formation and `lacking_capability` are a pure function of
/// the list at a version and the space's settings: the same on every node at that version.
/// `not_arrived` is not: it is this node's advice, from what it has heard.
struct Placed {
  /// `version_refused` when this node lacks the placement function in force (it does not place),
  /// `not_founded` with no list.
  Refusal refusal;
  /// The set's members, in the list's order: the order of the set. The first is the one that
  /// makes exactly half of an even set a deciding half.
  std::vector<NodeId> members;
  /// The formation: (the founding's generation, the list version the set is placed at).
  uint64_t generation = 0;
  uint64_t formation = 0;
  /// Members left out for lacking a capability the space needs.
  std::vector<NodeId> lacking_capability;
  /// Members placed and not yet arrived: skipped by readers and owed the data.
  std::vector<NodeId> not_arrived;
};

/// What an event says.
enum class EventKind : uint8_t {
  /// About this node: a state gained or lost (`state`, `gained`, `cause`).
  node_state = 1,
  /// About this node in one set (`space`, `set`).
  set_state,
  member_joined,
  member_silent,
  member_returned,
  member_leaving,
  member_retired,
  /// A `gone` record: an operator declared a former member gone for good. Never told for a member
  /// that was only retired; that is `member_retired`.
  member_gone,
  hold,
  hold_ended,
  incarnation,
  set_moving,
  /// Delivered on a node before the first decided answer from the formation it names.
  set_reformed,
  /// Delivered on a node before the first decided answer from the founding it names.
  founded_over,
  former_member_joined,
  other_founding,
  /// Told before the first removal of objects kept after a founding again.
  objects_due,
  lease_wait_ended,
  /// Advice, before any `silent` record.
  peer_in_reach,
  peer_out_of_reach,
  /// A new record of the chain (`version`).
  record,
  /// The subscription could not deliver every event since it began: read the values again.
  some_may_be_missed,
  /// The make-new act asks each system whether its own leftovers remain (`system`): it answers by
  /// Cluster::leftovers. Not told to a system that said it keeps none (Cluster::keeps_no_leftovers).
  leftovers_asked,
  /// The identity of a domain the system declared fixed has reached this node (`system`,
  /// `space.domain`): what was refused `no_entry` naming the domain can be asked again, with no timer.
  domain_identity,
};

/// One event. Events on one node are delivered in one order, to every subscriber alike.
struct Event {
  EventKind kind = EventKind::record;
  /// The list version it was read at.
  uint64_t version = 0;
  /// The member it is about, where it is about one.
  NodeId member;
  System system;
  /// node_state.
  NodeState state = NodeState::member;
  bool gained = false;
  MemberCause cause = MemberCause::joined;
  /// set_state, set_moving, set_reformed, lease_wait_ended: the space, the slot of its register
  /// table (nought where the space is one set), and the node's standing in it, which names the
  /// space's life (`SetState::space_count`).
  Space space;
  uint32_t slot = 0;
  SetState set;
  /// founded_over, other_founding, former_member_joined: the founding named.
  FoundingId founding;
  /// Words for an operator.
  std::string text;
};

/// A record a host asked for, once decided.
struct Recorded {
  Result result = Result::applied;
  Refusal refusal;
  /// The record's version in the chain.
  uint64_t version = 0;
  Ballot ballot;
  Evidence evidence;
};

/// One system's change of settings for a space or a domain it owns: a `space_settings` entry.
struct SpaceSettings {
  /// The space by identity; an empty name: the whole domain, and the settings its objects are placed by.
  Space space;
  uint64_t space_count = 0;
  /// The settings count this entry is: one more than the one in force.
  uint64_t settings_count = 0;
  /// Nought: all who store.
  uint32_t replicas = 0;
  /// The spread asked for, by name.
  std::string spread;
  std::vector<std::string> capabilities_needed;
  bool operator==(const SpaceSettings&) const = default;
};

/// A block of numbers that belongs to this node alone, or a number decided in one agreed order.
struct Numbers {
  /// applied, refused or not_known. Not known: the block may have been taken and is not this
  /// caller's to use; a number is lost, never given twice.
  Result result = Result::applied;
  Refusal refusal;
  /// The numbers are `first` to `first + count - 1`. Numbers start at 1: nought is never given.
  uint64_t first = 0;
  uint64_t count = 0;
  /// `number_pending`: taken from the agreed order and not yet decided.
  Marks marks;
};

/// One thing a system holds on this node, for the held mark.
struct Held {
  /// The store directory, or empty for a space within one.
  std::string directory;
  /// The space identity, or an empty name for the directory itself.
  Space space;
  uint64_t space_count = 0;
};

/// What Dannan answers about one thing a system was recorded as holding.
enum class HeldAs : uint8_t { whole = 0, lost, unavailable, never_held };

struct HeldAnswer {
  Held held;
  HeldAs as = HeldAs::never_held;
};

/// An act of a host's own that an operator may run on this node (Operator::run_host_act).
struct OperatorAct {
  /// The act's name within its system.
  std::string name;
  /// One line saying what it does, as the operator's tool lists it.
  std::string about;
  /// Runs it: the request's bytes and the answer's are the host's own. The answer is given through
  /// `done`, from any thread and before the deadline.
  std::function<void(Bytes request, contract::Deadline deadline, contract::Done<contract::Outcome<Bytes>> done)> run;
};

/// What a hosted system reads of the cluster and asks of it. Thread-safe. The plain calls never
/// wait; no asynchronous call waits without its deadline.
class Cluster {
 public:
  virtual ~Cluster() = default;

  /// The contract version this node serves. A host built against another is refused, `version_refused`.
  virtual uint32_t version() const = 0;

  /// The founding this node has adopted. Not founded: an empty id.
  virtual Founding founding() const = 0;

  /// The list at the version held.
  virtual List list() const = 0;

  /// Advice: which members this node reaches now, each one's address and when it was last heard.
  virtual std::vector<Reach> reach() const = 0;

  /// This node's states.
  virtual NodeStates states() const = 0;

  /// This node's standing in the set that decides `space` (slot nought where the space is one set).
  /// A set this node is not in answers all false.
  virtual SetState set_state(const System& system, const Space& space, uint32_t slot) const = 0;

  /// Placement, callable by anyone, at any version held.
  virtual Placed place(const PlaceQuery& query) const = 0;

  /// Delivers each event from now on, in order, on `executor`. The returned Cancel ends it.
  virtual contract::Cancel subscribe(contract::Executor executor, std::function<void(const Event&)> told) = 0;

  /// Delivers each record of the chain after `from`, in order, on `executor`.
  virtual contract::Cancel subscribe_records(uint64_t from, contract::Executor executor, std::function<void(const Record&)> told) = 0;

  /// A block of `count` numbers under `name` that belongs to this node alone. A block is taken by a
  /// decided change of one counter, named by the system and the name, so blocks are dense from 1 and
  /// a number once given is never given again: not across a restart, a new incarnation of the node
  /// or the system, a retirement and joining again, or members coming and going. A number can come
  /// again only where decided state itself was lost, and then the host is told: a formation opened
  /// with a reported loss (the loss mark, `set_reformed`), a founding again (`founded_over`), and
  /// the stated gap of a lone decider restored from a copy. `last_allowed` bounds the numbers
  /// (nought: no bound): a block that would pass it is refused, `numbers_spent`. A node that reaches
  /// no deciding half is refused, `no_majority`: nothing is pending (`number_pending` is
  /// ordered_number's mark alone). The blocks a node already has stay its own, so a host that must
  /// number while cut off takes its blocks ahead.
  virtual void own_numbers(const System& system, std::string name, uint64_t count, uint64_t last_allowed, contract::Deadline deadline,
                           contract::Executor executor, contract::Done<contract::Outcome<Numbers>> done) = 0;

  /// The next number under `name` in the one order the cluster agrees.
  virtual void ordered_number(const System& system, std::string name, contract::Deadline deadline, contract::Executor executor,
                              contract::Done<contract::Outcome<Numbers>> done) = 0;

  /// Asks for a hold: for one member or, with none, standing for any member; naming spaces, or none
  /// for the whole system.
  virtual void hold(const System& system, std::optional<NodeId> member, std::vector<std::string> spaces, std::string reason, contract::Deadline deadline,
                    contract::Executor executor, contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Ends a hold by its record's version; under a standing hold, for one member where named (the
  /// list then shows the member in `Hold::ended_for`). Also ends a delay this system asked.
  virtual void end_hold(uint64_t hold_version, std::optional<NodeId> member, contract::Deadline deadline, contract::Executor executor,
                        contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Changes the settings of spaces or domains the system owns, as one record.
  virtual void space_settings(const System& system, std::vector<SpaceSettings> entries, contract::Deadline deadline, contract::Executor executor,
                              contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Changes this member's fields for one system (what it holds and stores, its format, its capabilities).
  virtual void system_fields(SystemFields fields, contract::Deadline deadline, contract::Executor executor,
                             contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Asks for a new incarnation of one system on this member, with the cause.
  virtual void incarnation(const System& system, std::string cause, contract::Deadline deadline, contract::Executor executor,
                           contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Marks this member as leaving: its sets move off it, and it is retired when they have.
  virtual void leave(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Delays this member's own `retired` at a stand-down, with a named reason. The delay is a record
  /// like a hold: the answer's version is what ends it (end_hold, by this system or an operator),
  /// and the list shows it among its holds with `Hold::delay` set.
  virtual void delay_retired(const System& system, std::string reason, contract::Deadline deadline, contract::Executor executor,
                             contract::Done<contract::Outcome<Recorded>> done) = 0;

  /// Sets the system's line in the warning an operator is shown before founding again.
  virtual void founding_again_warning(const System& system, std::string line) = 0;

  /// The held mark: the system tells Dannan what it has come to hold and what it has ended. At a
  /// start it names everything it holds, and the answer says which are whole, lost, unavailable or
  /// never held.
  virtual void held(const System& system, std::vector<Held> holds, std::vector<Held> ended, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<std::vector<HeldAnswer>>> done) = 0;

  /// The system says whether leftovers of its own remain on this node (state it keeps outside any
  /// store Dannan records), with a line for the operator. Dannan keeps the last word of each system
  /// durably, outside the founding: `stranger` holds while stores set aside remain or any system
  /// last said its leftovers do. A system says it at each start, when it changes, and when asked
  /// (`leftovers_asked`). Answered once the word is kept.
  virtual void leftovers(const System& system, bool remain, std::string text, contract::Deadline deadline, contract::Executor executor,
                         contract::Done<contract::Outcome<>> done) = 0;

  /// The system keeps nothing on a node outside its stores. Said once, when it registers and before
  /// anything is asked of it: it is then never asked (`leftovers_asked`), and never counts as not
  /// having answered. A word that leftovers remain, said afterwards, still counts.
  virtual void keeps_no_leftovers(const System& system) = 0;

  /// Registers the system's own acts on the operator's loopback route, named when the system starts:
  /// the node routes each behind the same check of its key as Dannan's acts, a waiting node
  /// included. `run` is called on `executor`, once for each request. A name the system has already
  /// registered is replaced. The returned Cancel withdraws them; a request in hand is still answered.
  virtual contract::Cancel operator_acts(const System& system, std::vector<OperatorAct> acts, contract::Executor executor) = 0;
};

/// Whether this node's clock is inside the cluster's bound.
enum class InBound : uint8_t {
  yes = 0,
  no,
  /// The members reached are fewer than a deciding half of the list: the bound cannot be judged.
  not_known,
};

/// The corrected time as the clock port hands it out.
struct ClusterTime {
  contract::HlcStamp now;
  /// The bound, either side of `now`.
  std::chrono::microseconds bound{0};
  InBound inside = InBound::not_known;
};

/// The clock port. `now()` never fails, for want of peers or for any state of the clock. A caller
/// that must have a bounded time asks for it as part of a decided operation.
class Clock {
 public:
  virtual ~Clock() = default;

  /// A stamp, later than every stamp this node has given or seen.
  virtual contract::HlcStamp now() = 0;

  /// The corrected time, its bound, and whether this node is inside it.
  virtual ClusterTime time() const = 0;
};

/// The kind and rule a founding again names for existing spaces.
struct SpaceRule {
  std::string domain;
  /// None: every space of the domain that has no entry of its own.
  std::optional<std::string> space;
  /// The merge kind, as its owner names it. Empty: the space is decided.
  std::string kind;
};

/// What a founding again names.
struct FoundAgain {
  /// The nodes that go on. Ignored when `record` is given.
  std::vector<NodeId> going_on;
  std::vector<SpaceRule> spaces;
  std::optional<std::chrono::seconds> keep_objects_for;
  /// Record 1 as an earlier run of the same act wrote it out: a second run is given this, not the names.
  std::optional<Bytes> record;
};

/// How a found act ended.
enum class FoundResult : uint8_t {
  founded = 0,
  /// The node is founded, joining or a member already: a distinct answer, not a failure.
  already_founded,
  /// Refused, for the answer's reason: nothing was changed.
  refused,
  /// Founding again stopped part-way: run it again with `record` on any node it names.
  part_way,
  /// A join whose `joined` record was asked and whose end could not be learnt: the node's states say
  /// when it is a member. Added last.
  not_known,
};

struct Found {
  FoundResult result = FoundResult::founded;
  Refusal refusal;
  Founding founding;
  /// How this node is a member, where it is one: with `founded`, founded or founded_over; with
  /// `already_founded`, how it came, so a setup step run again goes on only where it founded and
  /// never where it joined. The same is readable at any time: `list().find(self)->came`.
  MemberCause cause = MemberCause::founded;
  /// Founding again: record 1, written out before the first node is asked.
  Bytes record;
  /// Founding again: the nodes that have adopted, and those named and not in reach.
  std::vector<NodeId> adopted;
  std::vector<NodeId> not_in_reach;
  /// Warnings for the operator, each a line.
  std::vector<std::string> warnings;
};

/// The answer to an operator's act that is not a founding.
struct Acted {
  /// applied, refused, or not_known where the act is a record whose end could not be learnt.
  Result result = Result::applied;
  Refusal refusal;
  /// The record decided for it, where the act is a record. Nought: none.
  uint64_t version = 0;
  std::vector<std::string> warnings;
};

/// The acts an operator runs through Dannan's own tool, needing no host's sign-in; a host's
/// one-time setup step may call them through the library. No package runs one by itself. The tool
/// reaches a running node, a waiting one included (it holds the state directory, so nothing else
/// may open it), over the node's own listener on the loopback address. The node always answers there,
/// and the port is read from its state directory. The caller shows it is the operator by reading the
/// node's key and signing the node's challenge with it, by the Suite's identity algorithm and never
/// RSA. This class is
/// the asking half and is in the library, so a host's own command can ask as the tool does.
class Operator {
 public:
  virtual ~Operator() = default;

  /// Found here: this node becomes a cluster of one. Refuses `holds_stores` on a node that holds a
  /// store bound to a founding or from an older version, and names the peer when a configured peer
  /// in reach is already founded.
  virtual void found_here(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) = 0;

  /// Found again: over old stores, after a lost majority, or after a restore. Refuses
  /// `majority_in_reach` when the old list's lease comes to a named node within one fence time.
  virtual void found_again(FoundAgain act, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Found>> done) = 0;

  /// Join the founding the member at `address` is of; with `leave_first`, leave this node's own first.
  virtual void join(std::string address, bool leave_first, contract::Deadline deadline, contract::Executor executor,
                    contract::Done<contract::Outcome<Found>> done) = 0;

  /// Declare a former member gone for good.
  virtual void declare_gone(NodeId member, contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Start again without the stores this node has lost.
  virtual void start_without_lost(const System& system, contract::Deadline deadline, contract::Executor executor,
                                  contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Declare a store that cannot be read lost.
  virtual void declare_store_lost(const System& system, std::string directory, contract::Deadline deadline, contract::Executor executor,
                                  contract::Done<contract::Outcome<Acted>> done) = 0;

  /// End a hold, or a delay of a member's `retired`.
  virtual void end_hold(uint64_t hold_version, std::optional<NodeId> member, contract::Deadline deadline, contract::Executor executor,
                        contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Make this node new: its id and Dannan's state are dropped; stores it holds are set aside.
  virtual void make_new(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Lengthen the time objects are kept after a founding again.
  virtual void keep_objects_for(std::chrono::seconds time, contract::Deadline deadline, contract::Executor executor,
                                contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Stand as restored: this node's state was put back from a copy. Also what ends `chains_differ`,
  /// run on the nodes that hold the chain not kept.
  virtual void stand_as_restored(contract::Deadline deadline, contract::Executor executor, contract::Done<contract::Outcome<Acted>> done) = 0;

  /// Runs an act a host registered on the node (Cluster::operator_acts) and answers with its bytes.
  /// An act nobody registered there fails with the fault `not_found`, and nothing was run.
  virtual void run_host_act(const System& system, std::string name, Bytes request, contract::Deadline deadline, contract::Executor executor,
                            contract::Done<contract::Outcome<Bytes>> done) = 0;
};

}  // namespace dannan::cluster
