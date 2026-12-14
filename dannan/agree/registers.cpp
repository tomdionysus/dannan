//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/registers.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <set>
#include <stdexcept>
#include <utility>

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
  const Agreement::Table table;
  const uint32_t most_moves;
  const identity::NodeId self;
  const std::string space;
  const contract::TimeSource* const time;
  const TxnClock clock;
  mutable contract::Mutex mutex;
  // Learned from refusals; a slot absent is on the genesis set.
  std::map<Slot, ReplicaSet> sets DANNAN_GUARDED_BY(mutex);

  Shared(Agreement& a, std::weak_ptr<Agreement::Core> held, std::string s, const contract::TimeSource* t, TxnClock c)
      : agreement(a),
        core(std::move(held)),
        table(a.table()),
        most_moves(a.tuning().registers_moves),
        self(a.self()),
        space(std::move(s)),
        time(t),
        clock(std::move(c)) {}

  ReplicaSet serving(Slot slot) const {
    contract::Lock lock(mutex);
    const auto found = sets.find(slot);
    return found == sets.end() ? table.genesis : found->second;
  }
  Agreement::Serving servings() {
    return [shared = shared_from_this()](Slot slot) { return shared->serving(slot); };
  }
  // Kept only if newer: two calls may learn of moves out of order.
  void learn(Slot slot, const ReplicaSet& set) {
    contract::Lock lock(mutex);
    const auto found = sets.find(slot);
    const auto known = found == sets.end() ? table.genesis.version : found->second.version;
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

  // Runs `attempt` on the slot's set, and again on a newer set a refusal names, within `until`.
  void run(Slot slot, Try attempt, contract::TimePoint until, uint32_t moves, std::function<void(Outcome)> done) {
    const auto set = serving(slot);
    // The acceptors refuse a proposer outside the set, so it is told at once rather than asking
    // again. Forwarding to a member is item 3's.
    if (moves > 0 && !set.contains(self)) {
      Outcome out;
      out.serving = set;
      out.why = not_served(slot);
      return done(std::move(out));
    }
    auto next = [shared = shared_from_this(), slot, attempt, until, moves, done = std::move(done), set](Outcome out) mutable {
      const bool moved = !out.committed && !out.declined && !out.unknown && out.serving && out.serving->version > set.version;
      if (moved) shared->learn(slot, *out.serving);
      // Sets move rarely, and a call chasing them past the tuning's bound is better told why.
      if (moved && moves < shared->most_moves && shared->left(until).count() > 0)
        return shared->run(slot, std::move(attempt), until, moves + 1, std::move(done));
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

  // A call of `name`, or none, `done` told why, for a name that is Dannan's own or an Agreement gone.
  static std::shared_ptr<Call> of(const std::shared_ptr<Shared>& shared, Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                                  std::function<void(Outcome)> done) {
    auto call = std::make_shared<Call>();
    call->shared = shared;
    call->core = Agreement::open_core(shared->core);
    call->slot = slot_of(name, shared->table.slots);
    call->name = std::move(name);
    call->until = shared->time->now() + deadline;
    call->executor = std::move(executor);
    call->done = std::move(done);
    if (call->core) return call;
    call->refuse("this node's agreement has ended");
    return nullptr;
  }

  void refuse(std::string why) {
    Outcome out;
    out.why = std::move(why);
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }

  void start() {
    shared->run(slot, attempt, until, 0, [self = shared_from_this()](Outcome out) { self->answered(std::move(out)); });
  }

  void answered(Outcome out) {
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

// One transaction by name: its names put into parts by slot, its answers put back into their order.
struct Registers::Together : std::enable_shared_from_this<Together> {
  std::shared_ptr<Shared> shared;
  std::shared_ptr<Agreement::Core> core;
  std::vector<TxnPart> parts;
  // Each name's part and its place there, in the order the names were given.
  std::vector<std::pair<size_t, size_t>> places;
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
  void refuse(std::string why) {
    Outcome out;
    out.why = std::move(why);
    refuse(std::move(out));
  }

  void start(std::vector<Name> names) {
    if (!core) return refuse("this node's agreement has ended");
    if (names.empty()) return refuse("a transaction of no name");
    if (std::set<Name, NameBefore>(names.begin(), names.end()).size() != names.size()) return refuse("a transaction names a register twice");
    std::map<Slot, size_t> at;
    for (auto& name : names) {
      const auto slot = slot_of(name, shared->table.slots);
      const auto [found, added] = at.emplace(slot, parts.size());
      if (added) parts.push_back(TxnPart{slot, {}, 0, {}});
      auto& part = parts[found->second];
      places.emplace_back(found->second, part.names.size());
      part.names.push_back(std::move(name));
    }
    find(0);
  }

  // A part on a set without this node, as last heard, is read first: its slot may have come back since.
  void find(size_t i) {
    while (i < parts.size() && shared->serving(parts[i].slot).contains(shared->self)) ++i;
    if (i == parts.size()) return begin();
    const auto slot = parts[i].slot;
    auto read = [self = shared_from_this(), slot, i](const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
      Agreement::any_change_on(self->core, self->shared->space, slot, {self->parts[i].names[0]}, set.nodes, set.version, Agreement::identity_change(), {},
                               remaining, self->executor, std::move(next));
    };
    shared->run(slot, std::move(read), until, 0, [self = shared_from_this(), slot, i](const Outcome& found) {
      if (found.committed) return self->find(i + 1);
      Outcome out;
      const auto set = self->shared->serving(slot);
      if (!set.contains(self->shared->self)) out.serving = set;
      out.why = (out.serving ? Shared::not_served(slot) : "slot " + std::to_string(slot) + " could not be read where it now is") + ": " + found.why;
      self->refuse(std::move(out));
    });
  }

  void begin() {
    for (auto& part : parts) {
      auto set = shared->serving(part.slot);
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
      refuse(std::string("there is no stamp to begin at: ") + error.what());
    }
  }

  // On the transaction's strand, once.
  TxnChanged make(const std::vector<std::vector<std::optional<Bytes>>>& current) {
    std::vector<std::optional<Bytes>> flat;
    flat.reserve(places.size());
    for (const auto& [part, place] : places) flat.push_back(current[part][place]);
    auto made = fn(flat);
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
    out.why = std::move(txn.why);
    if (txn.committed) {
      out.result = std::move(txn.result);
      for (const auto& [part, place] : places) out.values.push_back(std::move(txn.values[part][place]));
    }
    if (txn.declined) out.values = std::move(given);
    if (txn.refused_part) {
      const auto slot = parts[*txn.refused_part].slot;
      out.why += " (part " + std::to_string(*txn.refused_part) + " is slot " + std::to_string(slot) + ")";
      const auto set = shared->serving(slot);
      if (!set.contains(shared->self)) out.serving = set;
    }
    done(std::move(out));
  }
};

Registers::Registers(Agreement& agreement, std::string space, const contract::TimeSource* time, TxnClock clock)
    : _shared(std::make_shared<Shared>(agreement, agreement._core, std::move(space), time, std::move(clock))) {}

ReplicaSet Registers::serving(Slot slot) const { return _shared->serving(slot); }

void Registers::change(Name name, Fn fn, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (!call) return;
  if (is_reserved(call->name)) return call->refuse("the name is under the reserved prefix");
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
  call->attempt = [core = call->core, space = _shared->space, slot = call->slot, name = call->name, change = std::move(change), executor = call->executor](
                      const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
    Agreement::any_change_on(core, space, slot, {name}, set.nodes, set.version, change, {}, remaining, executor, std::move(next));
  };
  call->start();
}

void Registers::apply(RegisterOp op, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  if (op.kind == RegisterOp::Kind::forget) return forget(std::move(op.name), deadline, std::move(executor), std::move(done));
  auto name = std::move(op.name);
  change(std::move(name), fn_of(std::move(op)), deadline, std::move(executor), std::move(done));
}

void Registers::read(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (!call) return;
  call->reading = true;
  call->attempt = [core = call->core, space = _shared->space, slot = call->slot, name = call->name, executor = call->executor](
                      const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
    Agreement::any_change_on(core, space, slot, {name}, set.nodes, set.version, Agreement::identity_change(), {}, remaining, executor, std::move(next));
  };
  call->start();
}

void Registers::forget(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto call = Call::of(_shared, std::move(name), deadline, std::move(executor), std::move(done));
  if (!call) return;
  if (is_reserved(call->name)) return call->refuse("the name is under the reserved prefix");
  call->attempt = [core = call->core, space = _shared->space, slot = call->slot, name = call->name, executor = call->executor](
                      const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
    Agreement::forget_on(core, space, slot, {name}, set.nodes, set.version, remaining, executor, std::move(next));
  };
  call->start();
}

void Registers::transact(std::vector<Name> names, Change fn, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                         std::function<void(Outcome)> done, std::function<void(std::string)> resolved) {
  if (!_shared->clock.now || !fn) throw std::invalid_argument("a transaction needs a clock and a function");
  const auto together = std::make_shared<Together>();
  together->shared = _shared;
  together->core = Agreement::open_core(_shared->core);
  together->fn = std::move(fn);
  together->until = _shared->time->now() + deadline;
  together->executor = std::move(executor);
  together->done = std::move(done);
  together->resolved = std::move(resolved);
  together->start(std::move(names));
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
    if (next >= shared->table.slots) return finish({});
    const auto slot = next;
    const auto from = shared->serving(slot);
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
