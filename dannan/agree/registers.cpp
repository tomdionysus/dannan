//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/registers.h"

#include <algorithm>
#include <boost/asio/post.hpp>

namespace dannan::agree {
namespace {

namespace asio = boost::asio;

// A refusal naming a newer set is retried on it at most this many times in one call: sets move
// rarely, and a call chasing them past this is better told why.
constexpr int max_moves = 8;

// One try of a call on a set, told once.
using Try = std::function<void(const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> done)>;

}  // namespace

struct Registers::Shared : std::enable_shared_from_this<Shared> {
  Agreement& agreement;
  std::string space;
  const contract::TimeSource* time;
  mutable contract::Mutex mutex;
  // Learned from refusals; a slot absent is on the genesis set.
  std::map<Slot, ReplicaSet> sets DANNAN_GUARDED_BY(mutex);

  Shared(Agreement& a, std::string s, const contract::TimeSource* t) : agreement(a), space(std::move(s)), time(t) {}

  ReplicaSet serving(Slot slot) const {
    contract::Lock lock(mutex);
    const auto found = sets.find(slot);
    return found == sets.end() ? agreement.table().genesis : found->second;
  }
  // Kept only if newer: two calls may learn of moves out of order.
  void learn(Slot slot, const ReplicaSet& set) {
    contract::Lock lock(mutex);
    const auto found = sets.find(slot);
    const auto known = found == sets.end() ? agreement.table().genesis.version : found->second.version;
    if (set.version > known) sets[slot] = set;
  }

  std::chrono::milliseconds left(contract::TimePoint until) const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - time->now()));
  }

  // Runs `attempt` on the slot's set, and again on a newer set a refusal names, within `until`.
  void run(Slot slot, Try attempt, contract::TimePoint until, int moves, std::function<void(Outcome)> done) {
    const auto set = serving(slot);
    // The acceptors refuse a proposer outside the set, so it is told at once rather than at its
    // deadline. Forwarding to a member is item 3's.
    if (moves > 0 && !set.contains(agreement.self())) {
      Outcome out;
      out.serving = set;
      out.why = "this node is not in the replica set that serves slot " + std::to_string(slot) + ", which alone may change its names";
      return done(std::move(out));
    }
    auto next = [self = shared_from_this(), slot, attempt, until, moves, done = std::move(done), set](Outcome out) mutable {
      const bool moved = !out.committed && !out.declined && !out.unknown && out.serving && out.serving->version > set.version;
      if (moved) self->learn(slot, *out.serving);
      if (moved && moves < max_moves && self->left(until).count() > 0) return self->run(slot, std::move(attempt), until, moves + 1, std::move(done));
      done(std::move(out));
    };
    attempt(set, left(until), std::move(next));
  }
};

Registers::Registers(Agreement& agreement, std::string space, const contract::TimeSource* time)
    : _shared(std::make_shared<Shared>(agreement, std::move(space), time)) {}

ReplicaSet Registers::serving(Slot slot) const { return _shared->serving(slot); }

void Registers::change(Name name, Fn fn, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto slot = slot_of(name, _shared->agreement.table().slots);
  const auto until = _shared->time->now() + deadline;
  Change change = [fn = std::move(fn)](std::span<const std::optional<Bytes>> current) { return fn(current.empty() ? std::nullopt : current[0]); };
  auto attempt = [shared = _shared, slot, name = std::move(name), change = std::move(change), executor](
                     const ReplicaSet& set, std::chrono::milliseconds remaining, std::function<void(Outcome)> next) {
    shared->agreement.change(shared->space, slot, {name}, set.nodes, set.version, change, {}, remaining, executor, std::move(next));
  };
  _shared->run(slot, std::move(attempt), until, 0, std::move(done));
}

void Registers::read(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto slot = slot_of(name, _shared->agreement.table().slots);
  const auto until = _shared->time->now() + deadline;
  auto attempt = [shared = _shared, slot, name = std::move(name), executor](const ReplicaSet& set, std::chrono::milliseconds remaining,
                                                                            std::function<void(Outcome)> next) {
    shared->agreement.read(shared->space, slot, {name}, set.nodes, set.version, {}, remaining, executor, std::move(next));
  };
  _shared->run(slot, std::move(attempt), until, 0, std::move(done));
}

void Registers::forget(Name name, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto slot = slot_of(name, _shared->agreement.table().slots);
  const auto until = _shared->time->now() + deadline;
  auto attempt = [shared = _shared, slot, name = std::move(name), executor](const ReplicaSet& set, std::chrono::milliseconds remaining,
                                                                            std::function<void(Outcome)> next) {
    shared->agreement.forget(shared->space, slot, {name}, set.nodes, set.version, remaining, executor, std::move(next));
  };
  _shared->run(slot, std::move(attempt), until, 0, std::move(done));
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
    if (next >= shared->agreement.table().slots) return finish({});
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
