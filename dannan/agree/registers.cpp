//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/registers.h"

#include <algorithm>
#include <atomic>
#include <boost/asio/post.hpp>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <variant>

#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"

namespace dannan::agree {
namespace {

namespace asio = boost::asio;

// One try of a call on a set, told once.
using Try = std::function<void(const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> done)>;

}  // namespace

namespace {

// A set, clear or compare-and-set as change()'s function. A compare-and-set that finds another value
// declines, and its Outcome carries the value that stands.
Registers::Fn fn_of(RegisterOp op) {
  return [op = std::move(op)](std::optional<Bytes> current) {
    Changed out;
    if (op.kind == RegisterOp::Kind::compare_and_set && current != op.expected) {
      out.decline = true;
      return out;
    }
    out.values = {op.kind == RegisterOp::Kind::clear ? std::nullopt : op.value};
    return out;
  };
}

}  // namespace

struct Registers::Shared : std::enable_shared_from_this<Shared> {
  // For found_on() alone. Every other call holds the core while it runs, and nothing does between.
  Agreement& agreement;
  const std::weak_ptr<Agreement::Core> core;
  const uint32_t slots;
  const uint32_t most_moves;
  // How long a member forwarded a compare-and-set may move nothing before the next is asked.
  const std::chrono::milliseconds first_round;
  // How long names() waits on one replica's page.
  const std::chrono::milliseconds page_wait;
  const identity::NodeId self;
  const std::string space;
  const contract::TimeSource* const time;
  const TxnClock clock;
  const SlotFn slot_fn;
  const std::optional<uint8_t> separator;
  mutable contract::Mutex mutex;
  // Learned from refusals; a slot absent is on the genesis set, asked of the core each time: it may be founded after this is made.
  std::map<Slot, ReplicaSet> sets DANNAN_GUARDED_BY(mutex);
  // Whether the last whole pass of misplaced() found nothing: until then no prefix is guarded by.
  bool in_place DANNAN_GUARDED_BY(mutex) = false;

  Shared(Agreement& a, std::weak_ptr<Agreement::Core> held, std::string s, const contract::TimeSource* t, TxnClock c, SlotFn f, std::optional<uint8_t> by)
      : agreement(a),
        core(std::move(held)),
        slots(a.table().slots),
        most_moves(a.tuning().registers_moves),
        first_round(a.tuning().first_round),
        page_wait(a.tuning().page_wait),
        self(a.self()),
        space(std::move(s)),
        time(t),
        clock(std::move(c)),
        slot_fn(std::move(f)),
        separator(by) {}

  // `name`'s slot by the caller's function, or why it has none: a slot past the table is that function's
  // error, and no call is made of it.
  std::variant<Slot, std::string> place(std::span<const uint8_t> name) const {
    const auto part = separator ? name.first(static_cast<size_t>(std::find(name.begin(), name.end(), *separator) - name.begin())) : name;
    const auto slot = slot_fn(part, slots);
    if (slot < slots) return slot;
    return "the space's slot function placed a name in slot " + std::to_string(slot) + ", past the table's " + std::to_string(slots) + " slots";
  }

  // The slot that holds every name under `prefix`, as place(): the separator in it ends the part that places them all.
  // @throws std::invalid_argument where they may be in several.
  std::variant<Slot, std::string> place_prefix(const Bytes& prefix) const {
    if (!separator) throw std::invalid_argument("a prefix guard needs a facade with a separator: without one the names under a prefix may be in several slots");
    if (std::find(prefix.begin(), prefix.end(), *separator) == prefix.end())
      throw std::invalid_argument("the prefix does not hold the facade's separator, so the names under it may be in several slots");
    return place(prefix);
  }

  // Why no prefix is guarded by yet; none once a whole pass has found every name in its place.
  std::optional<std::string> unproven() const {
    contract::Lock lock(mutex);
    if (in_place) return std::nullopt;
    return "a name under the prefix may be kept in another slot, unseen: a prefix is guarded by only once misplaced() has gone through the whole space and "
           "found "
           "none";
  }
  void proved(bool clean) {
    contract::Lock lock(mutex);
    in_place = clean;
  }

  ReplicaSet serving(Slot slot) const {
    {
      contract::Lock lock(mutex);
      if (const auto found = sets.find(slot); found != sets.end()) return found->second;
    }
    return Agreement::genesis_on(core);
  }
  Agreement::Serving servings() {
    return [shared = shared_from_this()](Slot slot) { return shared->serving(slot); };
  }
  // Kept only if newer: two calls may learn of moves out of order.
  void learn(Slot slot, const ReplicaSet& set) {
    contract::Lock lock(mutex);
    const auto found = sets.find(slot);
    // The genesis set is version 0.
    const auto known = found == sets.end() ? uint64_t{0} : found->second.version;
    if (set.version > known) sets[slot] = set;
  }

  std::chrono::milliseconds left(contract::TimePoint until) const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - time->now()));
  }

  // What another transaction's expiry is judged by: without a stamp, 0, at which nothing has expired.
  uint64_t judged_at() const {
    if (!clock.now) return 0;
    try {
      return clock.now();
    } catch (const std::exception&) {
      return 0;
    }
  }

  static std::string not_served(Slot slot) {
    return "this node is not in the replica set that serves slot " + std::to_string(slot) + ", which alone may change its names";
  }
  // A set with no member has no node to ask: the space is not founded yet.
  static std::string unserved(Slot slot) {
    return "the space is not yet founded: its replica set has no member, so no node serves slot " + std::to_string(slot);
  }

  // Runs `attempt` on the slot's set, and again on a newer set a refusal names, within `until`. A set with no
  // member is told on `executor`.
  void run(Slot slot, Try attempt, contract::TimePoint until, uint32_t moves, asio::any_io_executor executor, std::function<void(Outcome)> done) {
    const auto set = serving(slot);
    if (set.nodes.empty()) {
      Outcome out;
      out.serving = set;
      out.why = unserved(slot);
      return asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
    }
    // The acceptors refuse a proposer outside the set, so it is told at once rather than asking
    // again: forwarding is the caller's.
    if (moves > 0 && !set.contains(self)) {
      Outcome out;
      out.serving = set;
      out.why = not_served(slot);
      return done(std::move(out));
    }
    auto next = [shared = shared_from_this(), slot, attempt, until, moves, executor, done = std::move(done), set](Outcome out) mutable {
      const bool moved = !out.committed && !out.declined && !out.unknown && out.serving && out.serving->version > set.version;
      if (moved) shared->learn(slot, *out.serving);
      // Sets move rarely, and a call chasing them past the tuning's bound is better told why.
      if (moved && moves < shared->most_moves && shared->left(until).count() > 0)
        return shared->run(slot, std::move(attempt), until, moves + 1, executor, std::move(done));
      done(std::move(out));
    };
    attempt(set, left(until), std::move(next));
  }
};

// One change(), read() or forget(): run on the set that serves its slot, and again once what locked its
// name is finished. A transaction's intent is never told as the name's value.
struct Registers::Call : std::enable_shared_from_this<Call> {
  std::shared_ptr<Shared> shared;
  std::shared_ptr<Agreement::Core> core;
  Slot slot = 0;
  Name name;
  bool reading = false;
  Try attempt;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Outcome)> done;
  uint32_t looks = 0;
  // apply()'s operation, forwarded to a member while this node is outside the slot's set; none for a
  // call that is not apply()'s or is a member's on a forwarder's behalf.
  std::optional<RegisterOp> op;
  // The set the operation is forwarded to, the member asked, and the sets moved to since.
  ReplicaSet forwarding;
  size_t member = 0;
  uint32_t reroutes = 0;
  // A member went silent on a compare-and-set, so it may have made it; and the last member's refusal.
  bool maybe = false;
  std::string refused;
  // A member's, on a forwarder's behalf: noted as the operation's calls move.
  net::Progress moving;

  // A call of `name`, or none, `done` told why, for a name that is Dannan's own or an Agreement gone.
  static std::shared_ptr<Call> of(const std::shared_ptr<Shared>& shared, Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                                  std::function<void(Outcome)> done) {
    auto call = std::make_shared<Call>();
    call->shared = shared;
    call->core = Agreement::open_core(shared->core);
    call->name = std::move(name);
    call->until = shared->time->now() + deadline;
    call->executor = std::move(executor);
    call->done = std::move(done);
    auto placed = shared->place(call->name);
    if (auto* why = std::get_if<std::string>(&placed)) {
      call->refuse(std::move(*why));
      return nullptr;
    }
    call->slot = std::get<Slot>(placed);
    if (call->core) return call;
    call->refuse("this node's agreement has ended");
    return nullptr;
  }

  void refuse(std::string why) {
    Outcome out;
    out.why = std::move(why);
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }

  // change()'s attempt, by `fn`, under `guards` and `prefix` (neither: unguarded); false, `done` told why, for a
  // name under the reserved prefix.
  bool changing(Fn fn, std::vector<Guard> guards = {}, std::optional<PrefixGuard> prefix = std::nullopt) {
    if (is_reserved(name)) {
      refuse("the name is under the reserved prefix");
      return false;
    }
    Change change = [fn = std::move(fn)](std::span<const std::optional<Bytes>> current) {
      // A lock is not the caller's to see: declined here, and finished or waited for.
      if (current[0] && is_intent(*current[0])) {
        Changed made;
        made.decline = true;
        return made;
      }
      auto made = fn(current[0]);
      if (!made.decline && std::any_of(made.values.begin(), made.values.end(), [](const auto& value) { return value && is_intent(*value); }))
        throw std::runtime_error("the new value is itself an intent, and would be taken for a transaction's");
      return made;
    };
    attempt = [core = core, space = shared->space, slot = slot, name = name, change = std::move(change), executor = executor, guards = std::move(guards),
               prefix = std::move(prefix), shared = shared,
               moving = moving](const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
      if (guards.empty() && !prefix)
        return Agreement::any_change_on(core, space, slot, {name}, set.nodes, set.version, change, {}, remaining, executor, std::move(next), false, moving);
      // A guard's holder judged as a lock on the name is (look_again()).
      Agreement::guarded_on(
          core, space, slot, {name}, guards, set.nodes, set.version, change, {}, remaining, executor, std::move(next),
          [shared](const Intent&) -> std::optional<uint64_t> { return shared->judged_at(); }, moving, std::nullopt, prefix);
    };
    return true;
  }

  // forget()'s attempt, or forget_if_absent()'s when `only_absent`; false as changing()'s.
  bool forgetting(bool only_absent) {
    if (is_reserved(name)) {
      refuse("the name is under the reserved prefix");
      return false;
    }
    attempt = [core = core, space = shared->space, slot = slot, name = name, executor = executor, moving = moving, only_absent](
                  const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
      Agreement::forget_on(core, space, slot, {name}, set.nodes, set.version, remaining, executor, std::move(next), only_absent, moving);
    };
    return true;
  }

  // apply()'s and a member's: `op` made, and when `forwards`, forwarded from outside the slot's set.
  static void make(const std::shared_ptr<Shared>& shared, RegisterOp op, bool forwards, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                   std::function<void(Outcome)> done, net::Progress moving = {}) {
    const auto call = of(shared, op.name, deadline, std::move(executor), std::move(done));
    if (!call) return;
    call->moving = std::move(moving);
    const bool forgets = op.kind == RegisterOp::Kind::forget || op.kind == RegisterOp::Kind::forget_if_absent;
    if (!(forgets ? call->forgetting(op.kind == RegisterOp::Kind::forget_if_absent) : call->changing(fn_of(op)))) return;
    if (forwards) call->op = std::move(op);
    call->start();
  }

  void start() {
    // Known to be outside the set: asked of a member at once, rather than refused by its acceptors first.
    if (op) {
      auto set = shared->serving(slot);
      if (!set.nodes.empty() && !set.contains(shared->self)) return forward(std::move(set));
    }
    shared->run(slot, attempt, until, 0, executor, [self = shared_from_this()](Outcome out) { self->answered(std::move(out)); });
  }

  void forward(ReplicaSet set) {
    forwarding = std::move(set);
    member = 0;
    ask();
  }

  void ask() {
    if (member == forwarding.nodes.size()) return unforwarded();
    const auto remaining = shared->left(until);
    if (remaining.count() == 0) {
      refused = "the deadline passed";
      return unforwarded();
    }
    const auto to = forwarding.nodes[member];
    ForwardMessage message{shared->space, Agreement::fingerprint_on(core), forwarding, slot, *op, remaining};
    // Silence ends the wait on one member of an operation safe to make twice, and only the deadline any other's.
    const auto silence = twice_safe(op->kind) ? shared->first_round : std::chrono::milliseconds(0);
    Agreement::call_on(core, to, net::message::agree_forward, encode(message), remaining, silence,
                       [self = shared_from_this()](std::optional<net::Bytes> reply, Unanswered why) {
                         asio::post(self->executor,
                                    [self, reply = std::move(reply), why = std::move(why)]() mutable { self->heard(std::move(reply), std::move(why)); });
                       });
  }

  void heard(std::optional<net::Bytes> reply, Unanswered why) {
    std::optional<Outcome> out;
    if (reply) {
      try {
        out = decode_forward_answer(*reply);
      } catch (const std::exception& error) {
        why = Unanswered{std::string("its answer could not be read: ") + error.what()};
      }
    }
    if (!out) {
      // Refused, it did nothing; silent, it may have made it, which only an operation safe to make twice can bear.
      if (!why.refused && !twice_safe(op->kind)) return silent(why.why);
      maybe = maybe || !why.refused;
      refused = why.why;
      ++member;
      return ask();
    }
    // A member no longer in the set names where the slot went.
    if (!out->committed && !out->declined && !out->unknown && out->serving) {
      if (out->serving->version > forwarding.version) {
        shared->learn(slot, *out->serving);
        if (reroutes++ < shared->most_moves) return start();
      }
      refused = out->why;
      ++member;
      return ask();
    }
    done(std::move(*out));
  }

  // A compare-and-set made twice declines; a conditional forget made twice deletes no value.
  static bool twice_safe(RegisterOp::Kind kind) { return kind == RegisterOp::Kind::compare_and_set || kind == RegisterOp::Kind::forget_if_absent; }

  // The answer of a member that went silent on a set, a clear or a forget: it may have made it, and
  // another asked would make it again, over whatever was written between.
  void silent(const std::string& why) {
    Outcome out;
    out.unknown = true;
    out.why = "the member forwarded to went silent, so whether it took effect is unknown: " + why;
    done(std::move(out));
  }

  void unforwarded() {
    Outcome out;
    if (maybe) {
      out.unknown = true;
      out.why = "a member forwarded to went silent, so whether it took effect is unknown, and no other made it: " + refused;
      return done(std::move(out));
    }
    out.serving = forwarding;
    out.why = forwarding.nodes.empty() ? Shared::unserved(slot) : Shared::not_served(slot) + ", and no member made it for this node: " + refused;
    done(std::move(out));
  }

  void answered(Outcome out) {
    if (op && !out.committed && !out.declined && !out.unknown && out.serving && !out.serving->contains(shared->self) && reroutes++ < shared->most_moves)
      return forward(*out.serving);
    if (out.values.empty() || !out.values[0] || !is_intent(*out.values[0])) {
      if (looks > 0 && !out.committed && !out.declined && !out.unknown) out.why = "a transaction has the name locked, as it was last read: " + out.why;
      return done(std::move(out));
    }
    std::optional<Intent> theirs;
    std::string unreadable;
    try {
      theirs = decode_intent(*out.values[0]);
    } catch (const std::runtime_error& error) {
      unreadable = error.what();
    }
    // Taken in an attempt whose answers were lost, and locked over since: it is in the value the lock
    // kept, and tried again it would be applied twice.
    if (out.committed && !reading) {
      if (theirs)
        out.values[0] = std::move(theirs->kept);
      else {
        out.values.clear();
        out.why = "committed, and locked since by " + unreadable;
      }
      return done(std::move(out));
    }
    if (!theirs) return locked(std::move(out), unreadable);
    const auto set = shared->serving(slot);
    const auto intent = *theirs;
    Agreement::finish_on(core, shared->space, intent, TxnPart{slot, set.nodes, set.version, {name}}, shared->servings(), shared->judged_at(), true,
                         shared->left(until), executor,
                         [self = shared_from_this(), out = std::move(out), kept = std::move(theirs->kept)](std::optional<TxnState> state, const TxnRecord&,
                                                                                                           const Outcome& finished) mutable {
                           if (!state) return self->locked(std::move(out), finished.why);
                           if (self->reading && *state == TxnState::pending) {
                             out.values[0] = std::move(kept);
                             return self->done(std::move(out));
                           }
                           self->look_again(std::move(out));
                         });
  }

  void look_again(Outcome out) {
    Agreement::pause_on(core, looks++, shared->left(until), executor, [self = shared_from_this(), out = std::move(out)]() mutable {
      if (self->shared->left(self->until).count() == 0) return self->locked(std::move(out), "it was not finished within the deadline");
      self->start();
    });
  }

  // The lock is not the caller's decline, nor is the lock's read its commit.
  void locked(Outcome out, const std::string& why) {
    out.committed = out.declined = out.unknown = false;
    out.values.clear();
    out.changed_at.clear();
    out.result.clear();
    out.why = "a transaction has the name locked: " + why;
    done(std::move(out));
  }
};

// One facade's lifetime: its transactions' functions run under `mutex` held shared, and its end takes it whole.
struct Registers::Life {
  contract::SharedMutex mutex;
  bool ended DANNAN_GUARDED_BY(mutex) = false;
};

// One transaction by name: its names put into parts by slot, its answers put back into their order.
struct Registers::Together : std::enable_shared_from_this<Together> {
  std::shared_ptr<Shared> shared;
  std::shared_ptr<Life> life;
  // Set on the transaction's strand where the facade had ended before `fn` could run; read once told.
  std::atomic<bool> facade_ended{false};
  std::shared_ptr<Agreement::Core> core;
  std::vector<TxnPart> parts;
  // Each name's part and its place there, in the order the names were given.
  std::vector<std::pair<size_t, size_t>> places;
  // The same of each guard.
  std::vector<std::pair<size_t, size_t>> guard_places;
  Change fn;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Outcome)> done;
  std::function<void(std::string)> resolved;
  // What `fn` was given, kept where it declined: told with the answer, which follows it.
  std::vector<std::optional<Bytes>> given;

  void refuse(Outcome out) {
    asio::post(executor, [done = std::move(done), resolved = std::move(resolved), out = std::move(out)] {
      done(out);
      if (resolved) resolved({});
    });
  }
  // Before a transaction was begun: for how it was made, or because this node could not begin it.
  void refuse(std::string why, TxnEnded how) {
    Outcome out;
    out.why = std::move(why);
    out.ended = how;
    refuse(std::move(out));
  }

  void start(std::vector<Name> names, std::vector<Guard> guards) {
    if (!core) return refuse("this node's agreement has ended", TxnEnded::unreached);
    if (names.empty() && guards.empty()) return refuse("a transaction of no name and no guard", TxnEnded::refused);
    if (std::set<Name, NameBefore>(names.begin(), names.end()).size() != names.size()) return refuse("a transaction names a register twice", TxnEnded::refused);
    std::map<Slot, size_t> at;
    const auto part_of = [&](Slot slot) {
      const auto [found, added] = at.emplace(slot, parts.size());
      if (added) parts.push_back(TxnPart{slot, {}, 0, {}});
      return found->second;
    };
    for (auto& name : names) {
      auto placed = shared->place(name);
      if (auto* why = std::get_if<std::string>(&placed)) return refuse(std::move(*why), TxnEnded::refused);
      const auto i = part_of(std::get<Slot>(placed));
      places.emplace_back(i, parts[i].names.size());
      parts[i].names.push_back(std::move(name));
    }
    // Placed by the caller already, so each has a slot.
    for (auto& guard : guards) {
      const auto i = part_of(std::get<Slot>(shared->place(guard.name)));
      guard_places.emplace_back(i, parts[i].guards.size());
      parts[i].guards.push_back(std::move(guard));
    }
    // Guards all in one slot: that slot first, where the commit round checks them with the record.
    const auto guarded = [](const TxnPart& part) { return !part.guards.empty(); };
    if (std::count_if(parts.begin(), parts.end(), guarded) == 1) {
      const auto first = static_cast<size_t>(std::find_if(parts.begin(), parts.end(), guarded) - parts.begin());
      std::swap(parts[0], parts[first]);
      for (auto* each : {&places, &guard_places})
        for (auto& [part, place] : *each)
          if (part == 0)
            part = first;
          else if (part == first)
            part = 0;
    }
    begin();
  }

  void begin() {
    for (auto& part : parts) {
      auto set = shared->serving(part.slot);
      if (set.nodes.empty()) return refuse(Shared::unserved(part.slot), TxnEnded::unreached);
      part.replicas = std::move(set.nodes);
      part.version = set.version;
    }
    Agreement::TxnOptions options;
    options.now = shared->clock.now;
    options.lifetime = shared->clock.lifetime;
    options.serving = shared->servings();
    try {
      Agreement::transact_on(
          core, shared->space, parts, std::move(options), [self = shared_from_this()](const auto& current) { return self->make(current); }, shared->left(until),
          executor, [self = shared_from_this()](TxnOutcome out) { self->told(std::move(out)); }, resolved);
    } catch (const std::exception& error) {
      refuse(std::string("there is no stamp to begin at: ") + error.what(), TxnEnded::unreached);
    }
  }

  // On the transaction's strand, once.
  TxnChanged make(const std::vector<std::vector<std::optional<Bytes>>>& current) {
    std::vector<std::optional<Bytes>> flat;
    flat.reserve(places.size());
    for (const auto& [part, place] : places) flat.push_back(current[part][place]);
    Changed made;
    {
      contract::ReadLock lock(life->mutex);
      if (life->ended) {
        facade_ended = true;
        throw std::runtime_error("its facade was destroyed");
      }
      made = fn(flat);
    }
    TxnChanged out;
    out.decline = made.decline;
    if (made.decline) {
      given = std::move(flat);
      return out;
    }
    if (made.values.size() != places.size())
      throw std::runtime_error("it answered " + std::to_string(made.values.size()) + " values for " + std::to_string(places.size()) + " names");
    out.result = std::move(made.result);
    for (const auto& part : parts) out.values.emplace_back(part.names.size());
    for (size_t i = 0; i < places.size(); ++i) out.values[places[i].first][places[i].second] = std::move(made.values[i]);
    return out;
  }

  void told(TxnOutcome txn) {
    for (const auto& [slot, set] : txn.moved) shared->learn(slot, set);
    Outcome out;
    out.committed = txn.committed;
    out.declined = txn.declined;
    out.unknown = txn.unknown;
    out.guard_failed = txn.guard_failed;
    out.guard_held = txn.guard_held;
    out.forwarded = std::move(txn.forwarded);
    // Who said what: the round that decided its record, or its checks' where it is of guards alone.
    out.accepted = std::move(txn.accepted);
    out.refused = std::move(txn.refused);
    out.silent = std::move(txn.silent);
    // The function never ran, so the transaction is as good as it was: it is this node that could not make it.
    out.ended = facade_ended ? TxnEnded::unreached : txn.ended;
    // Told part by part; given back in the caller's order.
    if (!txn.guard_values.empty()) {
      std::vector<size_t> begins;
      size_t before = 0;
      for (const auto& part : parts) {
        begins.push_back(before);
        before += part.guards.size();
      }
      for (const auto& [part, place] : guard_places) {
        out.guard_values.push_back(std::move(txn.guard_values[begins[part] + place]));
        out.guard_changed_at.push_back(txn.guard_changed_at[begins[part] + place]);
      }
    }
    out.why = facade_ended ? std::string("the facade that began it was destroyed before its function ran: nothing of it was written") : std::move(txn.why);
    if (txn.committed) {
      out.result = std::move(txn.result);
      for (const auto& [part, place] : places) out.values.push_back(std::move(txn.values[part][place]));
    }
    if (txn.declined) out.values = std::move(given);
    if (txn.refused_part) {
      const auto slot = parts[*txn.refused_part].slot;
      out.why += " (part " + std::to_string(*txn.refused_part) + " is slot " + std::to_string(slot) + ")";
      if (const auto set = shared->serving(slot); !set.contains(shared->self)) out.serving = set;
    }
    done(std::move(out));
  }
};

// One names(): rounds of one wire page from each replica of the slot's set, this node's own among them,
// merged up to the lowest last name of any page with more. A name every page holds with a value at one
// ballot, from a majority of the set, is listed unless this node's own value is a transaction's lock; one
// every such page holds without a value is not; any other is decided by a strict read, which finishes a
// lock as read() does. From outside the set, each round is a page that a member made so.
struct Registers::Names : std::enable_shared_from_this<Names> {
  std::shared_ptr<Shared> shared;
  std::shared_ptr<Agreement::Core> core;
  Slot slot = 0;
  std::optional<Name> after;
  uint64_t limit = 0;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(NamesPage)> done;
  NamesPage out;
  // Whether any round was proven, so the deadline answers what was.
  bool proven = false;
  uint32_t moves = 0;
  uint32_t looks = 0;
  std::string last_why;
  // Asks a member while this node is outside the slot's set; false for a member's own, on a forwarder's behalf.
  bool forwards = true;
  // The member asked, how many of the set did not answer this round's page, and why not.
  size_t member = 0;
  size_t passed = 0;
  std::string passed_why;
  // A member's, on a forwarder's behalf: noted as the page's calls move.
  net::Progress moving;

  // The round under way: its set, the answers of the replicas that served it, and how many are still out.
  uint64_t round_no = 0;
  ReplicaSet set;
  size_t waiting = 0;
  std::vector<std::pair<identity::NodeId, NamesAnswer>> got;
  // Its names in order, each with whether it is listed (none: not yet decided), and where it ends.
  std::vector<std::pair<Name, std::optional<bool>>> merged;
  std::optional<Name> bound;
  size_t reading = 0;

  void start() {
    if (slot >= shared->slots) return finish(false, "slot " + std::to_string(slot) + " is past the table's " + std::to_string(shared->slots) + " slots");
    if (!core) return finish(false, "this node's agreement has ended");
    round();
  }

  void round() {
    const auto remaining = shared->left(until);
    if (remaining.count() == 0) return late(last_why.empty() ? "the deadline passed" : last_why);
    set = shared->serving(slot);
    if (!set.contains(shared->self)) {
      if (forwards) {
        passed = 0;
        passed_why.clear();
        return ask();
      }
      out.serving = set;
      return finish(false, Shared::not_served(slot) + ", which alone pages its names");
    }
    ++round_no;
    got.clear();
    merged.clear();
    bound.reset();
    waiting = set.nodes.size();
    const auto want = static_cast<uint32_t>(std::min<uint64_t>(limit - out.names.size(), max_names_page));
    const NamesMessage request{shared->space, slot, Agreement::fingerprint_on(core), after, want};
    const auto payload = encode(request);
    for (const auto& node : set.nodes)
      Agreement::call_on(core, node, net::message::agree_names, payload, std::min(remaining, shared->page_wait), std::chrono::milliseconds(0),
                         [self = shared_from_this(), at = round_no, node](std::optional<net::Bytes> reply, Unanswered) {
                           asio::post(self->executor, [self, at, node, reply = std::move(reply)]() mutable { self->heard(at, node, std::move(reply)); });
                         });
  }

  // A page from a member. It changes nothing, so one that goes silent is passed as one that refuses is; the one that
  // answered is asked for the next page too.
  void ask() {
    const auto remaining = shared->left(until);
    if (remaining.count() == 0) return unforwarded("the deadline passed");
    if (passed == set.nodes.size()) return unforwarded(passed_why);
    member %= set.nodes.size();
    const auto to = set.nodes[member];
    const auto want = static_cast<uint32_t>(std::min<uint64_t>(limit - out.names.size(), max_names_page));
    const ListMessage request{shared->space, Agreement::fingerprint_on(core), set, slot, after, want, remaining};
    // The member itself waits page_wait on a replica that is gone, with nothing moving meanwhile.
    Agreement::call_on(core, to, net::message::agree_list, encode(request), remaining, shared->page_wait + shared->first_round,
                       [self = shared_from_this()](std::optional<net::Bytes> reply, Unanswered why) {
                         asio::post(self->executor,
                                    [self, reply = std::move(reply), why = std::move(why)]() mutable { self->told(std::move(reply), why.why); });
                       });
  }

  void told(std::optional<net::Bytes> reply, std::string why) {
    std::optional<NamesPage> page;
    if (reply) {
      try {
        page = decode_names_page(*reply);
        // Asked again after the same cursor, it would answer the same for ever.
        if (page->listed && page->more && (!page->last || (after && !name_before(*after, *page->last)))) throw std::runtime_error("it does not move on");
      } catch (const std::exception& error) {
        page.reset();
        why = std::string("its page could not be used: ") + error.what();
      }
    }
    if (page && page->listed) return took(std::move(*page));
    if (page) {
      why = page->why;
      if (page->serving && page->serving->version > set.version) {
        shared->learn(slot, *page->serving);
        if (moves++ < shared->most_moves) return round();
      }
    }
    passed_why += (passed_why.empty() ? "" : "; ") + identity::to_string(set.nodes[member]) + ": " + why;
    ++passed;
    ++member;
    ask();
  }

  // A member's page is proven by that member: kept, and on to the next or the answer.
  void took(NamesPage page) {
    proven = true;
    for (const auto& node : page.answered)
      if (std::find(out.answered.begin(), out.answered.end(), node) == out.answered.end()) out.answered.push_back(node);
    for (auto& name : page.names) out.names.push_back(std::move(name));
    if (page.last) out.last = after = std::move(page.last);
    if (!page.more || out.names.size() >= limit) {
      out.more = page.more;
      return finish(true, {});
    }
    round();
  }

  void unforwarded(const std::string& why) {
    if (!proven) out.serving = set;
    late(set.nodes.empty() ? Shared::unserved(slot) : Shared::not_served(slot) + ", and no member paged its names for this node: " + why);
  }

  void heard(uint64_t at, const identity::NodeId& node, std::optional<net::Bytes> reply) {
    if (at != round_no) return;
    moving.note();
    if (reply) {
      try {
        auto answer = decode_names_answer(*reply);
        if (!answer.refused) got.emplace_back(node, std::move(answer));
      } catch (const net::DecodeError&) {
      }
    }
    if (--waiting == 0) judge();
  }

  void judge() {
    // A newer record than the set paged: the slot moved, and is paged again where it went.
    for (const auto& [node, answer] : got) {
      if (!answer.served || answer.served->version <= set.version) continue;
      shared->learn(slot, *answer.served);
      if (moves++ < shared->most_moves) return round();
      return late("slot " + std::to_string(slot) + " moved more often than the tuning's registers_moves while it was paged");
    }
    // A replica on an older record (none: the genesis set, version 0) holds names that may not count; one mid-move is paged again once
    // the move has settled, as a name not yet carried to the new set would go unlisted.
    std::erase_if(got, [this](const auto& each) { return (each.second.served ? each.second.served->version : uint64_t{0}) != set.version; });
    const bool in_move = std::any_of(got.begin(), got.end(), [](const auto& each) { return each.second.pending; });
    const bool mine = std::any_of(got.begin(), got.end(), [this](const auto& each) { return each.first == shared->self; });
    const auto paged = [this](const identity::NodeId& node) {
      return std::any_of(got.begin(), got.end(), [&node](const auto& each) { return each.first == node; });
    };
    // Fewer could miss a name decided by a deciding half none of them is in.
    if (in_move || !mine || !set.may_block(paged)) {
      last_why = in_move ? "slot " + std::to_string(slot) + " is moving, and its move did not settle within the deadline"
                         : "slot " + std::to_string(slot) + ": " + std::to_string(got.size()) + " of its " + std::to_string(set.nodes.size()) +
                               " replicas answered for its names, too few to know every name, or not this node";
      return Agreement::pause_on(core, looks++, shared->left(until), executor, [self = shared_from_this()] { self->round(); });
    }
    for (const auto& [node, answer] : got)
      if (answer.more && !answer.names.empty() && (!bound || name_before(answer.names.back(), *bound))) bound = answer.names.back();
    // Each name up to the bound, with what each page holds of it.
    struct Seen {
      size_t pages = 0;
      size_t valued = 0;
      std::optional<Ballot> at;
      bool one_ballot = true;
    };
    std::map<Name, Seen, NameBefore> seen;
    for (const auto& [node, answer] : got)
      for (size_t i = 0; i < answer.names.size(); ++i) {
        if (bound && name_before(*bound, answer.names[i])) break;
        auto& each = seen[answer.names[i]];
        ++each.pages;
        each.valued += answer.has_value[i] ? 1 : 0;
        if (each.at && *each.at != answer.changed_at[i]) each.one_ballot = false;
        each.at = answer.changed_at[i];
      }
    const bool deciding = set.may_decide(paged);
    std::vector<Name> to_check;
    for (const auto& [name, each] : seen) {
      if (is_reserved(name)) continue;
      std::optional<bool> listed;
      if (deciding && each.pages == got.size() && each.one_ballot) {
        if (each.valued == 0) listed = false;
        if (each.valued == got.size()) to_check.push_back(name);
      }
      merged.emplace_back(name, listed);
    }
    if (to_check.empty()) return settle(0);
    // A lock looks like a value on every page: this node's own value tells which.
    Agreement::held_on(core, shared->space, slot, to_check, [self = shared_from_this(), at = round_no, to_check](std::optional<Held> held) {
      asio::post(self->executor, [self, at, to_check, held = std::move(held)] {
        if (at != self->round_no) return;
        std::map<Name, bool, NameBefore> plain;
        if (held)
          for (size_t i = 0; i < held->states.size() && i < to_check.size(); ++i)
            plain[to_check[i]] = held->states[i].value && !is_intent(*held->states[i].value);
        for (auto& [name, listed] : self->merged)
          if (!listed) {
            const auto found = plain.find(name);
            if (found != plain.end() && found->second) listed = true;
          }
        self->settle(0);
      });
    });
  }

  // Each name still undecided, from `i`, read strictly, one at a time.
  void settle(size_t i) {
    while (i < merged.size() && merged[i].second) ++i;
    if (i == merged.size()) return proved();
    const auto remaining = shared->left(until);
    if (remaining.count() == 0) return late("the deadline passed while the names were read");
    reading = i;
    auto call = std::make_shared<Call>();
    call->shared = shared;
    call->core = core;
    call->slot = slot;
    call->name = merged[i].first;
    call->reading = true;
    call->moving = moving;
    call->until = until;
    call->executor = executor;
    call->done = [self = shared_from_this(), at = round_no, i](Outcome read) {
      if (at != self->round_no) return;
      if (!read.committed) {
        self->last_why = "a name of the slot could not be read: " + read.why;
        return Agreement::pause_on(self->core, self->looks++, self->shared->left(self->until), self->executor, [self] { self->round(); });
      }
      self->merged[i].second = !read.values.empty() && read.values[0].has_value();
      self->settle(i + 1);
    };
    call->attempt = [core = core, space = shared->space, slot = slot, name = call->name, executor = executor, moving = moving](
                        const ReplicaSet& on, std::chrono::milliseconds left, std::function<void(Outcome)> next) {
      Agreement::any_change_on(core, space, slot, {name}, on.nodes, on.version, Agreement::identity_change(), {}, left, executor, std::move(next), false,
                               moving);
    };
    call->start();
  }

  // The round is proven: its names, up to the caller's limit, and on to the next round or the answer.
  void proved() {
    proven = true;
    for (const auto& [node, answer] : got)
      if (std::find(out.answered.begin(), out.answered.end(), node) == out.answered.end()) out.answered.push_back(node);
    std::optional<Name> covered;
    bool full = false;
    for (const auto& [name, listed] : merged) {
      if (out.names.size() == limit) {
        full = true;
        break;
      }
      covered = name;
      if (*listed) out.names.push_back(name);
    }
    if (!full && bound) covered = bound;
    if (covered) {
      after = covered;
      out.last = covered;
    }
    const bool more = full || bound.has_value();
    if (!more || out.names.size() == limit) {
      out.more = more;
      return finish(true, {});
    }
    looks = 0;
    last_why.clear();
    round();
  }

  // The deadline: what whole rounds proved, with more to ask for, or why nothing was.
  void late(std::string why) {
    if (!proven) return finish(false, std::move(why));
    out.more = true;
    finish(true, {});
  }

  void finish(bool listed, std::string why) {
    ++round_no;
    out.listed = listed;
    if (!listed) {
      out.names.clear();
      out.more = false;
      out.last.reset();
      out.why = std::move(why);
    }
    asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }
};

Registers::Registers(Agreement& agreement, std::string space, const contract::TimeSource* time, TxnClock clock, SlotFn slot, std::optional<uint8_t> separator)
    : _shared(std::make_shared<Shared>(agreement, agreement._core, std::move(space), time, std::move(clock), std::move(slot), separator)),
      _life(std::make_shared<Life>()) {
  if (!_shared->slot_fn) throw std::invalid_argument("a register space needs a slot function");
}

Registers::~Registers() { end(); }

Registers::Registers(const Registers& other) : _shared(other._shared), _life(std::make_shared<Life>()) {}

Registers& Registers::operator=(const Registers& other) {
  if (this == &other) return *this;
  end();
  _shared = other._shared;
  _life = std::make_shared<Life>();
  return *this;
}

Registers::Registers(Registers&& other) noexcept : _shared(std::move(other._shared)), _life(std::move(other._life)) {}

Registers& Registers::operator=(Registers&& other) noexcept {
  if (this == &other) return *this;
  end();
  _shared = std::move(other._shared);
  _life = std::move(other._life);
  return *this;
}

void Registers::end() noexcept {
  if (!_life) return;
  contract::WriteLock lock(_life->mutex);
  _life->ended = true;
}

void Registers::names(Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                      std::function<void(NamesPage)> done) {
  if (limit == 0) throw std::invalid_argument("a names page needs a limit");
  paging(slot, std::move(after), limit, deadline, std::move(executor), std::move(done))->start();
}

void Registers::listed(const ReplicaSet& set, Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline,
                       asio::any_io_executor executor, net::Progress moving, std::function<void(NamesPage)> done) {
  _shared->learn(slot, set);
  const auto page = paging(slot, std::move(after), limit, deadline, std::move(executor), std::move(done));
  page->forwards = false;
  page->moving = std::move(moving);
  page->start();
}

std::shared_ptr<Registers::Names> Registers::paging(Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline,
                                                    asio::any_io_executor executor, std::function<void(NamesPage)> done) const {
  auto paging = std::make_shared<Names>();
  paging->shared = _shared;
  paging->core = Agreement::open_core(_shared->core);
  paging->slot = slot;
  paging->after = std::move(after);
  paging->limit = limit;
  paging->until = _shared->time->now() + deadline;
  paging->executor = std::move(executor);
  paging->done = std::move(done);
  return paging;
}

// misplaced()'s pass: each slot's names paged in turn, and each name placed. Holds itself alive as FoundingOn does.
struct Registers::Placing : std::enable_shared_from_this<Placing> {
  std::shared_ptr<Shared> shared;
  std::shared_ptr<Agreement::Core> core;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(PlacementCheck)> done;
  Slot slot = 0;
  PlacementCheck out;

  void page(std::optional<Name> after) {
    auto paging = std::make_shared<Names>();
    paging->shared = shared;
    paging->core = core;
    paging->slot = slot;
    paging->after = std::move(after);
    paging->limit = max_names_page;
    paging->until = until;
    paging->executor = executor;
    paging->done = [self = shared_from_this()](NamesPage got) { self->took(std::move(got)); };
    paging->start();
  }

  void took(NamesPage got) {
    if (!got.listed) {
      out.why = "slot " + std::to_string(slot) + "'s names were not listed: " + got.why;
      return done(std::move(out));
    }
    for (auto& name : got.names) {
      const auto placed = shared->place(name);
      const auto* at = std::get_if<Slot>(&placed);
      if (at && *at == slot) continue;
      out.misplaced.push_back(Misplaced{slot, std::move(name), at ? std::optional<Slot>(*at) : std::nullopt});
    }
    if (got.more) return page(std::move(got.last));
    if (++slot < shared->slots) return page(std::nullopt);
    out.checked = true;
    shared->proved(out.misplaced.empty());
    done(std::move(out));
  }
};

void Registers::misplaced(std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(PlacementCheck)> done) {
  const auto placing = std::make_shared<Placing>();
  placing->shared = _shared;
  placing->core = Agreement::open_core(_shared->core);
  placing->until = _shared->time->now() + deadline;
  placing->executor = std::move(executor);
  placing->done = std::move(done);
  placing->page(std::nullopt);
}

ReplicaSet Registers::serving(Slot slot) const { return _shared->serving(slot); }

void Registers::change(Name name, Fn fn, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (call && call->changing(std::move(fn))) call->start();
}

namespace {

// Each guard's slot, as the facade places names; each named once and apart from `names`.
// @throws std::invalid_argument otherwise.
std::set<Slot> guards_slots(const std::function<std::variant<Slot, std::string>(const Name&)>& place, const std::vector<Name>& names,
                            const std::vector<Guard>& guards) {
  std::set<Name, NameBefore> seen(names.begin(), names.end());
  std::set<Slot> slots;
  for (const auto& guard : guards) {
    if (!seen.insert(guard.name).second) throw std::invalid_argument("a guard names one of the call's names, or another guard's");
    const auto placed = place(guard.name);
    if (const auto* why = std::get_if<std::string>(&placed)) throw std::invalid_argument("a guard's name has no slot: " + *why);
    slots.insert(std::get<Slot>(placed));
  }
  return slots;
}

}  // namespace

void Registers::change(Name name, std::vector<Guard> guards, Fn fn, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                       std::function<void(Outcome)> done) {
  if (guards.empty()) return change(std::move(name), std::move(fn), deadline, std::move(executor), std::move(done));
  const auto slots = guards_slots([this](const Name& n) { return _shared->place(n); }, {name}, guards);
  const auto placed = _shared->place(name);
  if (std::holds_alternative<Slot>(placed) && slots != std::set<Slot>{std::get<Slot>(placed)})
    throw std::invalid_argument("a guard's name is in another slot than the name's: a guard is checked by the name's own slot's replicas");
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (call && call->changing(std::move(fn), std::move(guards))) call->start();
}

void Registers::change(Name name, std::vector<Guard> guards, PrefixGuard prefix, Fn fn, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                       std::function<void(Outcome)> done) {
  const auto slots = guards_slots([this](const Name& n) { return _shared->place(n); }, {name}, guards);
  const auto placed = _shared->place(name);
  if (!slots.empty() && std::holds_alternative<Slot>(placed) && slots != std::set<Slot>{std::get<Slot>(placed)})
    throw std::invalid_argument("a guard's name is in another slot than the name's: a guard is checked by the name's own slot's replicas");
  // A name placed past the table is refused below.
  const auto under = _shared->place_prefix(prefix.prefix);
  if (std::holds_alternative<Slot>(placed) && under != placed)
    throw std::invalid_argument("the names under the prefix are in another slot than the name's: a guard is checked by the name's own slot's replicas");
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (!call) return;
  if (auto why = _shared->unproven()) return call->refuse(std::move(*why));
  if (call->changing(std::move(fn), std::move(guards), std::move(prefix))) call->start();
}

void Registers::read_prefix(Bytes prefix, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto refuse = [&](std::string why) {
    Outcome out;
    out.why = std::move(why);
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  };
  auto placed = _shared->place_prefix(prefix);
  if (auto* why = std::get_if<std::string>(&placed)) return refuse(std::move(*why));
  const auto slot = std::get<Slot>(placed);
  if (auto why = _shared->unproven()) return refuse(std::move(*why));
  const auto core = Agreement::open_core(_shared->core);
  if (!core) return refuse("this node's agreement has ended");
  Try attempt = [core, shared = _shared, slot, prefix = std::move(prefix), executor](const ReplicaSet& set, std::chrono::milliseconds remaining,
                                                                                     std::function<void(Outcome)> next) {
    // A holder under the prefix judged as a lock on a name is (look_again()).
    Agreement::read_prefix_on(core, shared->space, slot, prefix, set.nodes, set.version, remaining, executor, std::move(next),
                              [shared](const Intent&) -> std::optional<uint64_t> { return shared->judged_at(); });
  };
  _shared->run(slot, std::move(attempt), _shared->time->now() + deadline, 0, executor, std::move(done));
}

void Registers::apply(RegisterOp op, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  Call::make(_shared, std::move(op), true, deadline, std::move(executor), std::move(done));
}

void Registers::served(const ReplicaSet& set, RegisterOp op, std::chrono::milliseconds deadline, asio::any_io_executor executor, net::Progress moving,
                       std::function<void(Outcome)> done) {
  if (const auto placed = _shared->place(op.name); std::holds_alternative<Slot>(placed)) _shared->learn(std::get<Slot>(placed), set);
  Call::make(_shared, std::move(op), false, deadline, std::move(executor), std::move(done), std::move(moving));
}

void Registers::read(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done, sched::WorkClass as) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (!call) return;
  call->reading = true;
  call->attempt = [core = call->core, space = _shared->space, slot = call->slot, name = call->name, executor = call->executor, as](
                      const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
    Agreement::any_change_on(core, space, slot, {name}, set.nodes, set.version, Agreement::identity_change(), {}, remaining, executor, std::move(next), false,
                             {}, std::nullopt, {}, as);
  };
  call->start();
}

void Registers::forget(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (call && call->forgetting(false)) call->start();
}

void Registers::forget_if_absent(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (call && call->forgetting(true)) call->start();
}

void Registers::transact(std::vector<Name> names, Change fn, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                         std::function<void(Outcome)> done, std::function<void(std::string)> resolved) {
  transact(std::move(names), {}, std::move(fn), deadline, std::move(executor), std::move(done), std::move(resolved));
}

void Registers::transact(std::vector<Name> names, std::vector<Guard> guards, Change fn, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                         std::function<void(Outcome)> done, std::function<void(std::string)> resolved) {
  if (!_shared->clock.now || !fn) throw std::invalid_argument("a transaction needs a clock and a function");
  guards_slots([this](const Name& n) { return _shared->place(n); }, names, guards);
  const auto together = std::make_shared<Together>();
  together->shared = _shared;
  together->life = _life;
  together->core = Agreement::open_core(_shared->core);
  together->fn = std::move(fn);
  together->until = _shared->time->now() + deadline;
  together->executor = std::move(executor);
  together->done = std::move(done);
  together->resolved = std::move(resolved);
  together->start(std::move(names), std::move(guards));
}

// One founding onto a set: the slots moved in turn, one deadline for all. Holds itself alive
// through each step's completion, and nothing else holds it.
struct Registers::FoundingOn : std::enable_shared_from_this<FoundingOn> {
  std::shared_ptr<Shared> shared;
  std::vector<identity::NodeId> set;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Outcome)> done;
  Slot next = 0;
  Outcome out;

  void finish(std::string why) {
    out.committed = why.empty();
    out.why = std::move(why);
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }

  void step() {
    if (next >= shared->slots) return finish({});
    const auto slot = next;
    const auto from = shared->serving(slot);
    if (from.nodes.empty()) return finish(Shared::unserved(slot));
    if (from.nodes == set) {
      ++next;
      return asio::post(executor, [self = shared_from_this()] { self->step(); });
    }
    const auto remaining = shared->left(until);
    if (remaining.count() == 0) return finish("slot " + std::to_string(slot) + " was not moved within the deadline");
    shared->agreement.transfer(shared->space, slot, from.nodes, from.version, set, from.version + 1, remaining, executor,
                               [self = shared_from_this(), slot, from](Outcome moved) { self->moved(slot, from, std::move(moved)); });
  }

  void moved(Slot slot, const ReplicaSet& from, Outcome result) {
    out.attempts += result.attempts;
    if (result.committed) {
      shared->learn(slot, ReplicaSet::of(set, from.version + 1));
      ++next;
      return step();
    }
    // On a newer set already: this one if it is ours (the step sees so), else moved from it.
    if (result.serving && result.serving->version > from.version) {
      shared->learn(slot, *result.serving);
      return step();
    }
    out.serving = result.serving;
    finish("slot " + std::to_string(slot) + " was not moved: " + result.why);
  }
};

void Registers::found_on(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                         std::function<void(Outcome)> done) {
  auto founding = std::make_shared<FoundingOn>();
  founding->shared = _shared;
  std::sort(set.begin(), set.end());
  set.erase(std::unique(set.begin(), set.end()), set.end());
  founding->set = std::move(set);
  founding->until = _shared->time->now() + deadline;
  founding->executor = executor;
  founding->done = std::move(done);
  if (founding->set.empty()) return founding->finish("a space is founded onto a set of at least one node");
  // Founded already, its slots refuse the genesis set: the moves decide, slot by slot, and a slot
  // that cannot be moved says why.
  _shared->agreement.found(_shared->space, deadline, executor, [founding](Outcome founded) {
    founding->out.attempts += founded.attempts;
    founding->step();
  });
}

}  // namespace dannan::agree
