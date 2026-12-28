//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A space's registers by name: change, read and forget a name without naming its slot or set.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"

namespace dannan::agree {

/// What a facade's transactions are stamped by, and what it judges another's expiry by.
struct DANNAN_API TxnClock {
  /// The hybrid clock's stamp now (HlcClock::now()). What it throws refuses a transaction at its
  /// beginning and aborts it at its decide; meanwhile no expiry is judged.
  std::function<uint64_t()> now = {};
  /// How many stamp units after its beginning another may abort a transaction still undecided.
  uint64_t lifetime = 0;
};

/// One change of one name carried as data, not a closure (0.16.0): what Registers::apply() makes, here or,
/// from a node outside the slot's set, on a member.
struct DANNAN_API RegisterOp {
  /// What it does.
  enum class Kind : uint8_t {
    /// The name holds `value` from now on.
    set = 1,
    /// The name holds no value (none: absent), as a write.
    clear = 2,
    /// The name holds `value` if it holds `expected` now (none: absent); otherwise declined, with the value
    /// that stands as Outcome::values. Safe to try again: applied twice, it declines.
    compare_and_set = 3,
    /// The name is deleted (Registers::forget).
    forget = 4,
    /// The name is deleted if it holds no value now (Registers::forget_if_absent, 0.16.0); otherwise declined,
    /// with the value that stands as Outcome::values. Safe to try again: it never deletes a value.
    forget_if_absent = 5,
  };
  /// What it does.
  Kind kind = Kind::set;
  /// The name it changes.
  Name name;
  /// compare_and_set: the value the name must hold (none: absent).
  std::optional<Bytes> expected;
  /// set and compare_and_set: the new value.
  std::optional<Bytes> value;

  /// The name holds `value`.
  static RegisterOp set(Name name, Bytes value) { return {Kind::set, std::move(name), std::nullopt, std::move(value)}; }
  /// The name holds no value.
  static RegisterOp clear(Name name) { return {Kind::clear, std::move(name), std::nullopt, std::nullopt}; }
  /// The name holds `value` if it holds `expected` (none: absent).
  static RegisterOp compare_and_set(Name name, std::optional<Bytes> expected, Bytes value) {
    return {Kind::compare_and_set, std::move(name), std::move(expected), std::move(value)};
  }
  /// The name is deleted.
  static RegisterOp forget(Name name) { return {Kind::forget, std::move(name), std::nullopt, std::nullopt}; }
  /// The name is deleted if it holds no value.
  static RegisterOp forget_if_absent(Name name) { return {Kind::forget_if_absent, std::move(name), std::nullopt, std::nullopt}; }
};

/// A page of one slot's names (Registers::names, 0.16.0): what was proven, and by whom.
struct DANNAN_API NamesPage {
  /// Whether the page was proven: every name committed with a value in the slot, after the cursor asked
  /// with and up to `last`, is in `names`, and no other.
  bool listed = false;
  /// In byte order (name_before).
  std::vector<Name> names;
  /// Whether names may lie past `last`: ask again after it.
  bool more = false;
  /// Where the page ends, the cursor for the next: the last name it covered, listed or not. None when it
  /// covered none (an empty slot, or one with nothing past the cursor).
  std::optional<Name> last;
  /// The replicas whose pages were merged, this node among them when it is in the slot's set.
  std::vector<identity::NodeId> answered;
  /// Not listed: why.
  std::string why;
  /// Not listed from outside the slot's set, as no member answered: the set that serves it, as Outcome::serving.
  std::optional<ReplicaSet> serving;
};

/// A name kept in a slot its space's placement does not give it (0.16.0).
struct DANNAN_API Misplaced {
  /// The slot it is kept in.
  Slot slot = 0;
  /// The name.
  Name name;
  /// Where the facade places it; none where its slot function answers past the table.
  std::optional<Slot> belongs;
};

/// Where a space's names are kept, against where its facade places them (0.16.0): Registers::misplaced()'s answer.
struct DANNAN_API PlacementCheck {
  /// Every slot was looked at. False: `misplaced` is what was found before it ended, and proves nothing of the rest.
  bool checked = false;
  /// Each name kept elsewhere than the facade places it, empty when none is.
  std::vector<Misplaced> misplaced;
  /// Not checked: the slot it ended in, and why.
  std::string why;
};

/// One space's registers, over the node's Agreement (0.13.0, the register layer).
///
/// A name's slot is slot_of(name) over the cluster's table, or the caller's own function's answer. Its set is found, not named: the
/// genesis set (version 0) until an acceptor's refusal names another, then that one, kept per slot,
/// and the call retried on it within its deadline. It may be made before the cluster is founded: a call then fails, saying so,
/// and one made after the founding finds the set. So a hosted system never handles a set: Lugh's
/// TOTP steps, Louhi's revisions. A space with its own slot scheme (Mimir's hash slots) gives its
/// function, and every call, transactions included, places names by it.
///
/// Only the slot's set may change its names (its acceptors refuse any other proposer: that is what
/// keeps a space founded onto some nodes theirs). A node outside the set learned from a refusal has
/// apply() and names() forwarded to a member, and each step of transact() made by one (0.16.0); change(),
/// read() and forget() are not, a closure not crossing the wire, and are told so at once, with Outcome::serving.
///
/// A name that a transaction has locked (atomic commit, 0.15.0) is never shown as it is held. Each call
/// finishes what it can of that transaction: one that is decided, or past its expiry where `clock` can
/// judge it. A read of a name whose transaction is undecided is the value its lock kept; a change, a
/// forget or a transaction waits for it, within its deadline, and then says that the name is locked:
/// not committed, declined or unknown.
///
/// Every call takes a deadline, an executor and a `done` posted to it once, never inline; any thread
/// may call. The Agreement must outlive this for found_on(); any other call made once it has gone is
/// refused, and one waiting then ends by its deadline, not committed.
///
/// @code
/// agree::Registers totp(context.agreement(), "lugh");
/// totp.change(name, [step](std::optional<agree::Bytes> current) {
///   agree::Changed out;
///   if (current && decode(*current) >= step) out.decline = true;  // a replay: wrong code
///   else out.values = {encode(step)};
///   return out;
/// }, 5s, executor, [](agree::Outcome out) {
///   if (out.declined) return wrong_code();
///   if (!out.committed) return unavailable();  // a minority side, the deadline, unknown: fail closed
///   accepted();
/// });
/// @endcode
class DANNAN_API Registers {
 public:
  /// A change's function: the name's current value (none: absent) in, the new value out
  /// (`values` of one), or Changed::decline. It may run more than once (a retry on a newer set,
  /// contention), so it must be a pure function of `current`. It runs on the Agreement's executor,
  /// never the caller's, and must not wait.
  using Fn = std::function<Changed(std::optional<Bytes> current)>;
  /// Where a name lives: its slot in a table of `count`, as slot_of() answers it.
  using SlotFn = std::function<Slot(std::span<const uint8_t> name, uint32_t count)>;

  /// `space`'s registers over `agreement`. Cheap; make one per space and keep it.
  /// @param time the time the deadlines are measured on (a retry has what is left of its call's).
  /// @param clock for transact(), which needs it, and to abort another's expired transaction, which
  ///   without it is left to whoever has one.
  /// @param slot where each name lives (0.16.0): every node's facades for a space must place names
  ///   alike. A facade whose function differs from its peers' places names wrongly without saying so:
  ///   making them the same is the composition root's work. It runs on the calling thread and must not wait. A slot it answers past the table
  ///   refuses that call, saying so. A forwarded operation carries the slot chosen here, so a member
  ///   makes it there whatever its own facade would choose.
  /// @param separator places a name by the part before its first such byte, or the whole of one without it
  ///   (0.16.0): `slot` is given that part alone, so every name that shares it is in one slot. A prefix guard needs it: the names under a
  ///   prefix that holds the separator are then in one slot, however the prefixes nest. Like `slot`, the same in every node's
  ///   facades for the space. Giving one to a space that has names moves where they are looked for: misplaced() finds those left behind.
  /// @throws std::invalid_argument for an empty slot function.
  Registers(Agreement& agreement, std::string space, const contract::TimeSource* time, TxnClock clock = {}, SlotFn slot = slot_of,
            std::optional<uint8_t> separator = std::nullopt);
  /// Ends this facade (0.16.0): no transaction it began runs its function after this returns, and one
  /// running now is waited for. Calls under way go on, as they did. Not from inside one of its own
  /// transactions' functions, which it would wait for.
  ~Registers();
  /// A facade of its own over the same space: what it learned is shared, and its transactions end with
  /// it, not with `other`.
  Registers(const Registers& other);
  /// Ends this facade's transactions' functions, as the destructor does, then is a copy of `other`.
  Registers& operator=(const Registers& other);
  /// Takes `other`'s transactions with it; `other` may only be destroyed or assigned.
  Registers(Registers&& other) noexcept;
  /// Ends this facade's transactions' functions, as the destructor does, then takes `other`'s.
  Registers& operator=(Registers&& other) noexcept;

  /// Changes `name` by `fn` (Agreement::change), on the set that serves its slot.
  void change(Name name, Fn fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// change() under `guards` (0.16.0), as Agreement::change() with guards: committed only if every guard's
  /// name was last altered at its changed_at, and linearized before any change of a guard name that does not
  /// refuse it. Every guard must be in the name's slot. None: change().
  /// @throws std::invalid_argument for a guard in another slot, or naming `name` or another guard's name.
  void change(Name name, std::vector<Guard> guards, Fn fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
              std::function<void(Outcome)> done);
  /// change() under `guards`, which may be empty, and a prefix guard too (0.16.0), as Agreement::change() with one:
  /// committed only if nothing under `prefix.prefix` was written, cleared or created since read_prefix() gave
  /// `prefix.revision`. The prefix must be one read_prefix() takes, and its slot the name's. Refused, as read_prefix() is, until
  /// misplaced() has found every name in its place.
  /// @throws std::invalid_argument as above, and for a prefix without the facade's separator, in another slot than the
  ///   name's or longer than a name may be, or a revision read_prefix() never gave.
  void change(Name name, std::vector<Guard> guards, PrefixGuard prefix, Fn fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
              std::function<void(Outcome)> done);
  /// The names under `prefix`, the versions they are at, and the revision to guard by (0.16.0), as
  /// Agreement::read_prefix(), in the one slot that holds them all. Refused until misplaced() has found every name in its place.
  /// @throws std::invalid_argument for a facade without a separator or a prefix that does not hold it, whose names may be in
  ///   several slots, and for a prefix longer than a name may be.
  void read_prefix(Bytes prefix, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// A strict read of `name`: only what a majority holds; a minority side is refused. `as` (0.16.0): the class its calls
  /// travel and are answered in; a sweep's reads go as loader or speculative.
  void read(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done,
            sched::WorkClass as = sched::WorkClass::control);
  /// Deletes `name` (Agreement::forget).
  void forget(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// Deletes `name` only if it holds no value (0.16.0): a name cleared, and written again by another before
  /// this is decided, keeps what was written, and the call declines with it as Outcome::values. To free a
  /// name once nothing holds it: clear it, then this, which never takes a value written between. A
  /// transaction's lock declines it as it does forget(). Safe to try again.
  void forget_if_absent(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Makes `op` (0.16.0): here, as change() or forget() would, on a node in the slot's set; from a node
  /// outside it, forwarded to a member, which makes it as its own call and answers the whole Outcome.
  /// The members are asked in turn. One that refuses (it does not serve the space or the slot, or is too
  /// old to know forwarding) is passed for the next, whatever the operation. One that goes silent is passed
  /// only for a compare-and-set, which applied twice declines; a set, a clear or a forget whose member
  /// goes silent is told `unknown` (it may have taken effect, once), as a member's own call is when its
  /// round goes silent, since another member would apply it again over any write between. A conditional
  /// forget is passed as a compare-and-set is: applied twice, it still deletes no value. A caller that
  /// must retry safely uses compare_and_set or forget_if_absent. With no member that would make it, the caller is told
  /// Outcome::serving, as change() is.
  void apply(RegisterOp op, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Changes `names` together, all or none (Agreement::transact), whatever their slots. `fn` is run once,
  /// over every name's current value in the order given, and answers the new values in that order, or
  /// declines. `Outcome::values` are the new values, or where it declined what it was given.
  /// `Outcome::unknown`: as Agreement::transact() says. `Outcome::ended` says by type how one that neither committed
  /// nor was declined ended (0.16.0), as Agreement::transact() says its kinds, so `why` is never parsed: refused as
  /// made (no name and no guard, a name twice, a name that cannot be placed, an `fn` that throws or answers the wrong
  /// count), aborted with nothing written, not reached (this node's agreement has ended, its clock gave no stamp, or
  /// this facade was destroyed before `fn` ran), or unknown. `Outcome::accepted`, `refused` and `silent` are those of
  /// the round that decided the transaction's record (0.16.0, TxnOutcome::accepted), told when it committed and when
  /// it is unknown, and empty otherwise; of guards alone, its checks' taken together across the guarded slots' sets.
  ///
  /// `fn` is run at most once, and never after `done` is posted or this facade is destroyed (0.16.0), so
  /// it may hold what the facade's owner owns. One whose facade is destroyed first is not run: the
  /// transaction ends not committed, saying so, and every name keeps its value.
  /// @param resolved told once every name holds its new value as a plain one, or why not; may be empty.
  ///   A read through a facade is right before then too.
  /// @throws std::invalid_argument without a clock or a function.
  void transact(std::vector<Name> names, Change fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(Outcome)> done, std::function<void(std::string)> resolved = {});
  /// transact() under `guards` (0.16.0), in any slots, whether or not it writes there. A failing guard aborts the
  /// transaction, every name keeping its value, and Outcome::guard_failed carries the guards' values in the order
  /// given. Guards all in the slot of the transaction's record are checked in the commit round; in more slots, or
  /// where a lock on one has to be aborted first, in a round before it. `names` may be empty: committed then says
  /// that every guard held together, and nothing is written. No guards: transact().
  /// @throws std::invalid_argument as transact(), and for a guard naming one of `names` or another guard's name.
  void transact(std::vector<Name> names, std::vector<Guard> guards, Change fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(Outcome)> done, std::function<void(std::string)> resolved = {});

  /// Founds the space (Agreement::found) and moves every slot onto `set`, under one deadline, so
  /// only those nodes vote on its names: a space served by only some nodes (Lugh's, by Lugh nodes).
  /// Repeatable: a slot already on `set` is left. Committed when every slot is on it; otherwise
  /// `why` names the first slot that is not.
  void found_on(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(Outcome)> done);

  /// A strict page of `slot`'s names (0.16.0), after `after` (none: from the first), in byte order, as many
  /// as `limit` asks, however many wire pages that takes: every name committed with a value, and no other.
  /// The pages of enough of the set's replicas that one holds every committed name are merged; a name they
  /// do not agree on (held by too few, locked by a transaction, cleared on some) is decided by a strict
  /// read, which finishes what it can, as read() does. A transaction's record is never listed. A node
  /// outside the slot's set asks a member for it, and the next if that one refuses or goes silent, since a
  /// page changes nothing. Past the deadline, or with no member answering, what was proven is answered
  /// with `more`, or the failure if nothing was, with NamesPage::serving. The slot is the caller's
  /// own number, as its slot function places names; one past the table is refused.
  /// @throws std::invalid_argument for a limit of zero.
  void names(Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
             std::function<void(NamesPage)> done);

  /// Looks through every slot's names, as names() lists them, for those kept in another slot than this facade places
  /// them in (0.16.0): written before the space's placement was changed, by a facade whose functions differ, or through the Agreement
  /// itself. No call of this facade but names() sees such a name. **A prefix is guarded by only after a whole pass has found none:**
  /// until then read_prefix() and a change with a prefix guard are refused, saying so, so a system that uses them asks once at its start. The
  /// last whole pass counts, for this facade and its copies; one cut short changes nothing. It walks the whole space and mends nothing: a
  /// name found is moved or forgotten through Agreement, which takes the slot. One deadline for all of it.
  void misplaced(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(PlacementCheck)> done);

  /// The set this facade last learned serves `slot`: the genesis set until told otherwise.
  ReplicaSet serving(Slot slot) const;

  /// @cond PRIVATE
 private:
  // A member's side of a forwarded operation: `set` learned first, then `op` made here, never forwarded on.
  friend class Agreement;
  // `moving`: noted as the calls it makes move.
  void served(const ReplicaSet& set, RegisterOp op, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, net::Progress moving,
              std::function<void(Outcome)> done);
  // A member's side of a forwarded names(), the same.
  void listed(const ReplicaSet& set, Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, net::Progress moving, std::function<void(NamesPage)> done);

  struct Shared;
  struct Call;
  struct Together;
  struct FoundingOn;
  struct Names;
  struct Placing;
  std::shared_ptr<Names> paging(Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                std::function<void(NamesPage)> done) const;
  struct Life;
  // Ends with this facade, not with what it shares: what its transactions' functions run under.
  void end() noexcept;
  std::shared_ptr<Shared> _shared;
  std::shared_ptr<Life> _life;
  /// @endcond
};

}  // namespace dannan::agree
