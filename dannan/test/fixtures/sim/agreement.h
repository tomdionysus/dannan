//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/net/message.h"
#include "dannan/net/routes.h"
#include "dannan/test/fixtures/sim/world.h"

// Agreement inside the world: each simulated node runs Dannan's real Agreement over the
// world's network, time and schedule, with an acceptor store whose durability the world
// controls. Faults are the world's to inject: lost, delayed, duplicated and one-way-blocked
// messages, crashes that drop what was not synced, and restarts with or without state.
namespace dannan::test::sim {

// An acceptor store with a volatile and a durable layer. `persist`: each keep is durable
// before it answers (`replicated`); otherwise it answers from memory (`decided`) and only a
// sync makes it durable. A crash keeps only the durable layer.
class Store final : public agree::AcceptorStore {
 public:
  explicit Store(bool persist) : _persist(persist) {}

  // Loads that asked for values: what a fetch costs the store.
  size_t value_loads = 0;
  // Every load, whatever it asked for (load_prefix(), load_page() and value() load through it).
  size_t loads = 0;

  // For a test, a load that takes time: given the load's answer, it gives it when it chooses. None: at once.
  std::function<void(std::function<void()>)> slow_load;

  void load(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) override {
    ++loads;
    if (slow_load) {
      std::vector<agree::Name> asked(names.begin(), names.end());
      return slow_load(
          [this, slot, asked = std::move(asked), every, values, done = std::move(done)]() mutable { load_now(slot, asked, every, values, std::move(done)); });
    }
    load_now(slot, names, every, values, std::move(done));
  }

 private:
  void load_now(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) {
    agree::Held out;
    out.floor = _current.floor;
    const auto record = _current.slots.find(slot);
    if (record != _current.slots.end()) out.slot = record->second;
    for (const auto& name : names) {
      out.names.push_back(name);
      const auto held = _current.names.find({slot, text(name)});
      out.states.push_back(held != _current.names.end() ? held->second : agree::AcceptorState{});
    }
    if (every)
      for (const auto& [key, state] : _current.names) {
        if (key.first != slot) continue;
        const agree::Name name(key.second.begin(), key.second.end());
        if (std::find(names.begin(), names.end(), name) != names.end()) continue;
        out.names.push_back(name);
        out.states.push_back(state);
      }
    if (values) ++value_loads;
    if (!values)
      for (auto& state : out.states) state.value.reset();
    // The broken acceptor: each promise read back as no more than what it accepted, so the rule
    // passes ballots below a promise it gave.
    if (forget_promises)
      for (auto& state : out.states) state.promised = state.accepted;
    done(std::move(out));
  }

 public:
  // This store's delta is bytes appended to the value; every delta is checked before any is
  // applied, so a keep is all or nothing.
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) override { keep(slot, held, std::move(done), {}); }
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done, net::Progress progress) override {
    keeping = slot;
    if (slow_keep) {
      // A slow durable store: the keep happens and is answered when the world says.
      return slow_keep([this, slot, held, done = std::move(done)]() mutable { keep_now(slot, held, std::move(done)); }, std::move(progress));
    }
    keep_now(slot, held, std::move(done));
  }
  // For a test, a keep that takes time: given the keep, it runs it when it chooses, and notes its steps on the progress or
  // does not. None: at once.
  std::function<void(std::function<void()>, net::Progress)> slow_keep;
  // The slot of the keep last asked of it, so a slow keep may hold one slot's alone.
  agree::Slot keeping = 0;
  // How many keeps this store has made.
  size_t keeps() const noexcept { return _keeps; }

 private:
  size_t _keeps = 0;
  void keep_now(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) {
    ++_keeps;
    Kept out;
    for (size_t i = 0; i < held.names.size(); ++i) {
      if (!held.states[i].delta) continue;
      const auto found = _current.names.find({slot, text(held.names[i])});
      const auto at = found == _current.names.end() ? agree::Ballot{} : found->second.accepted;
      if (at != held.states[i].base || refuse_deltas) out.need_whole.push_back(i);
    }
    if (!out.need_whole.empty()) return done(std::move(out));
    keep_in(_current, slot, held, merging);
    if (_persist && !lying_sync) keep_in(_durable, slot, held, merging);
    ++_changes;
    out.kept = true;
    done(std::move(out));
  }

 public:
  // The store's own check refusing every delta, as a store does for one it cannot apply.
  bool refuse_deltas = false;
  bool ready() const override {
    ++ready_asks;
    return _ready;
  }
  // Each time ready() was asked, so a test can tell which guard refused (the stop order's row 10).
  mutable size_t ready_asks = 0;
  // The slot's record is kept whole, the floor with it.
  bool keeps_stamp_floor() const override { return true; }
  void records(std::function<void(std::vector<std::pair<agree::Slot, agree::SlotState>>)> done) override {
    done(std::vector<std::pair<agree::Slot, agree::SlotState>>(_current.slots.begin(), _current.slots.end()));
  }

  // A sync: what is held is now durable (a store that does not persist each keep, `decided`).
  // One whose sync lies keeps nothing.
  void sync() {
    if (lying_sync) return;
    _durable = _current;
  }
  // A crash: what was not durable is gone.
  void crash() {
    _current = _durable;
    ++_changes;
  }
  // A restart that lost the disk too.
  void wipe() {
    _current = {};
    _durable = {};
    ++_changes;
  }

  // A promise loaded as no more than the ballot accepted: an acceptor that accepts below its
  // promise (a broken protocol a checker must catch).
  bool forget_promises = false;

  // The merge class (Mimir's): a value is a set of bytes, sorted, each once. A whole value kept
  // is merged into the one held, replacing it only where the state says so, and merge() adds a byte outside agreement,
  // synced at once, leaving every ballot as it is.
  bool merging = false;
  void merge(agree::Slot slot, const agree::Name& name, uint8_t element) {
    for (auto* layer : {&_current, &_durable}) {
      auto& state = layer->names[{slot, text(name)}];
      state.value = united(state.value.value_or(agree::Bytes{}), agree::Bytes{element});
      state.has_value = true;
      state.summary = summary_of(*state.value, true);
    }
    ++_changes;
  }
  // Two sets of bytes as one.
  static agree::Bytes united(agree::Bytes a, const agree::Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    std::sort(a.begin(), a.end());
    a.erase(std::unique(a.begin(), a.end()), a.end());
    return a;
  }

  // For a checker: a count that moves whenever what is held may have, every name's state, every
  // slot's record, and the floor.
  uint64_t changes() const noexcept { return _changes; }
  template <class Visit>
  void each_name(Visit&& visit) const {
    for (const auto& [key, state] : _current.names) visit(key.first, key.second, state);
  }
  const std::map<agree::Slot, agree::SlotState>& slots_held() const noexcept { return _current.slots; }
  const agree::Ballot& floor() const noexcept { return _current.floor; }
  void set_ready(bool ready) { _ready = ready; }
  void caught_up() override { _ready = true; }
  // A sync that reports success and keeps nothing (the broken store a checker must catch).
  bool lying_sync = false;

  // What this acceptor holds, for a test's checks.
  std::optional<agree::SlotState> slot(agree::Slot slot) const {
    const auto found = _current.slots.find(slot);
    return found == _current.slots.end() ? std::nullopt : std::optional(found->second);
  }
  std::optional<agree::AcceptorState> state(agree::Slot slot, const agree::Name& name) const {
    const auto found = _current.names.find({slot, text(name)});
    return found == _current.names.end() ? std::nullopt : std::optional(found->second);
  }

 private:
  // Keyed by the name's bytes as a string: GCC 14 at -O3 misreads a map of byte vectors.
  struct Layer {
    std::map<std::pair<agree::Slot, std::string>, agree::AcceptorState> names;
    std::map<agree::Slot, agree::SlotState> slots;
    agree::Ballot floor;
  };
  static std::string text(const agree::Name& name) { return std::string(name.begin(), name.end()); }
  static void keep_in(Layer& layer, agree::Slot slot, const agree::Held& held, bool merging) {
    layer.floor = held.floor;
    layer.slots[slot] = held.slot;
    for (size_t i = 0; i < held.names.size(); ++i) {
      const std::pair<agree::Slot, std::string> key{slot, text(held.names[i])};
      auto state = held.states[i];
      if (state == agree::AcceptorState{}) {
        layer.names.erase(key);
        continue;
      }
      if (state.delta) {
        // Applied in place to the value at the base, and summarised.
        const auto before = layer.names.find(key);
        auto value = before != layer.names.end() && before->second.value ? *before->second.value : agree::Bytes{};
        value.insert(value.end(), state.delta->begin(), state.delta->end());
        state.value = std::move(value);
        state.summary = summary_of(*state.value, merging);
        state.delta.reset();
        state.base = {};
      } else if (state.has_value && !state.value) {
        // Held, not carried: the value and its summary stay as they are.
        const auto before = layer.names.find(key);
        if (before != layer.names.end()) {
          state.value = before->second.value;
          state.summary = before->second.summary;
        }
      } else {
        if (merging && state.value && !state.replaces) {
          const auto before = layer.names.find(key);
          if (before != layer.names.end() && before->second.value) state.value = united(*state.value, *before->second.value);
        }
        state.has_value = state.value.has_value();
        state.summary = state.value ? summary_of(*state.value, merging) : agree::Bytes{};
        state.replaces = false;
      }
      layer.names[key] = std::move(state);
    }
  }
  // This store's summary: the value's length, eight bytes big-endian. The merge class's is a
  // digest of the content (FNV-1a 64), as Mimir's is: two merged states of one length differ,
  // and a proposer fetching by ballot and summary must not take one for the other.
  static agree::Bytes summary_of(const agree::Bytes& value, bool merging = false) {
    uint64_t word = value.size();
    if (merging) {
      word = 0xcbf29ce484222325ull;
      for (const auto byte : value) word = (word ^ byte) * 0x100000001b3ull;
    }
    agree::Bytes out(8);
    for (int i = 0; i < 8; ++i) out[static_cast<size_t>(i)] = static_cast<uint8_t>(word >> (56 - 8 * i));
    return out;
  }

 public:
  // The summary this store gives a value, for a test's checks.
  static agree::Bytes summary(const agree::Bytes& value) { return summary_of(value); }

 private:
  bool _persist;
  bool _ready = true;
  uint64_t _changes = 0;
  Layer _current;
  Layer _durable;
};

// How the network misbehaves, each drawn from the world's seed.
struct NetworkFaults {
  // One message in this many is lost; zero: none.
  uint64_t drop_one_in = 0;
  // One request in this many is delivered twice.
  uint64_t duplicate_one_in = 0;
  // Each message takes 1 to this many milliseconds, so messages overtake each other.
  uint64_t max_delay_ms = 20;
  // Each link keeps its order: a message is delayed as above but never arrives before one sent
  // earlier on the same link, as on one session. Off: they overtake (the default). Whole nodes'
  // network (SimNetwork) keeps it.
  bool in_order = false;
};

class Cluster {
 public:
  static constexpr const char* space = "sim";
  // The cluster's slot table: small, so founding it is cheap.
  static constexpr uint32_t slots = 4;
  // The genesis set's version.
  static constexpr uint64_t genesis_version = 0;

  // `size` nodes, each serving the space from a store that persists before answering if
  // `persist`. The first `genesis` of them (all, if zero) are the genesis set.
  Cluster(World& world, size_t size, NetworkFaults faults, bool persist = true, size_t genesis = 0) : _world(world), _time(world), _faults(faults) {
    for (size_t i = 0; i < size; ++i) {
      auto node = std::make_unique<Node>();
      node->id.bytes[15] = static_cast<uint8_t>(i + 1);
      node->store = std::make_shared<Store>(persist);
      _nodes.push_back(std::move(node));
    }
    std::vector<identity::NodeId> founders;
    for (size_t i = 0; i < (genesis ? genesis : size); ++i) founders.push_back(_nodes[i]->id);
    _genesis = agree::ReplicaSet::of(std::move(founders), genesis_version);
    for (size_t i = 0; i < size; ++i) start(i);
  }
  Cluster(const Cluster&) = delete;
  Cluster& operator=(const Cluster&) = delete;
  // Every node crashed here brought forward only a few waits after its agreement's end (0.16.0): each
  // call in flight books at most its run's watch, one retry and a lock wait's look on the closed core,
  // and refuses there. Measured over the agreement simulations' 2087 crashes: at most 2 (2026-12-25). A
  // path that books again on a closed core without looking books once a turn without end, far past
  // the bound within any test's steps: a failure here, never a node that spins.
  static constexpr uint64_t max_after_end = 16;
  // For a test: called with the sender's index as a node's agreement sends, inside its send port, where a stop()
  // only marks the agreement ending (the stop order's row 10).
  std::function<void(size_t)> sending;
  ~Cluster() {
    for (const auto& read : _ended) {
      const auto counts = read();
      EXPECT_LE(counts.after_end, max_after_end) << "an ended agreement kept booking: " << counts.at_end << " brought forward at its end";
    }
  }

  size_t size() const noexcept { return _nodes.size(); }
  const identity::NodeId& id(size_t i) const { return _nodes.at(i)->id; }
  std::vector<identity::NodeId> ids() const {
    std::vector<identity::NodeId> out;
    for (const auto& node : _nodes) out.push_back(node->id);
    return out;
  }
  const agree::ReplicaSet& genesis() const noexcept { return _genesis; }
  // The ids of the nodes at `indices`.
  std::vector<identity::NodeId> ids(std::initializer_list<size_t> indices) const {
    std::vector<identity::NodeId> out;
    for (const auto i : indices) out.push_back(_nodes.at(i)->id);
    return out;
  }
  bool up(size_t i) const { return _nodes.at(i)->agreement != nullptr; }
  agree::Agreement& agreement(size_t i) { return *_nodes.at(i)->agreement; }
  Store& store(size_t i) { return *_nodes.at(i)->store; }
  NetworkFaults& faults() { return _faults; }
  // The world's time, as every node's Agreement measures on it: for what a test builds beside them.
  const contract::TimeSource* time() const { return &_time; }

  // Every answer that crossed the world while `recording`: who asked whom, the request's type,
  // and the answer's bytes, with the reason when the answer was a refusal of the message (a 403, a
  // 503). A node's own acceptor answers it without the world.
  struct Crossed {
    size_t from = 0;
    size_t to = 0;
    net::MessageType type{};
    net::Bytes answer;
    size_t request_bytes = 0;
    std::string refused;
  };
  bool recording = false;
  std::vector<Crossed> crossed;

  // What an answer is on arrival, in place of what the answering node `to` sent: a broken peer. Empty:
  // as sent.
  std::function<net::Bytes(size_t to, net::MessageType type, net::Bytes answer)> altered;
  // How much longer than the link's own delay node `to`'s answer to a request of `type` is on its way, in ms: what it answered
  // since may overtake it. Empty: no longer.
  std::function<uint64_t(size_t to, net::MessageType type)> answers_late;
  // What node `to` answers a request of `type` with in place of serving it: an old peer's 501, say.
  // Empty, or nothing returned: served.
  std::function<std::optional<net::Message>(size_t to, net::MessageType type)> refused;

  // Told of every request as it reaches node `to`, before it is served: a test may block() there, so that the request
  // is served and its answer lost. Empty: none.
  std::function<void(size_t from, size_t to, net::MessageType type, const net::Bytes& payload)> arriving;

  // Told of every restart that lost its state, before the node starts again: a checker of
  // the acceptors' state starts that acceptor afresh. A loss it is not told of (a lying sync)
  // is one it must catch.
  std::function<void(size_t)> on_wipe;

  // How node `i` serves the space from its next start (restart() it to apply): commit notices
  // asked for, say. Empty: plain serving.
  std::function<agree::ServeOptions(size_t)> options_for;
  // Whether a node has a hash from its next start: without one it serves no prefix guard.
  bool hashing = true;
  // Node `i`'s agreement tuning from its next start. Empty: the defaults.
  std::function<agree::Agreement::Tuning(size_t)> tuning_for;

  // A request from node `from` to node `to` through the world, as the runtime's own calls go:
  // for a test's own proposer (a broken one).
  void call(size_t from, size_t to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline,
            std::function<void(std::optional<net::Bytes>, std::string)> done) {
    send(from, to, type, std::move(payload), deadline, sched::FrameType::control,
         [done = std::move(done)](std::optional<net::Bytes> reply, agree::Unanswered why) { done(std::move(reply), why.why); });
  }

  // Node `i`'s advert `key` withdrawn, as though it never published it: an older node's.
  void withdraw_advert(size_t i, const std::string& key) { _adverts.erase({i, key}); }
  // Node `i`'s advert `key` published as `value`, as an older node publishes it.
  void set_advert(size_t i, const std::string& key, net::Bytes value) { _adverts[{i, key}] = std::move(value); }

  // Messages from `from` to `to` are lost until unblocked: a one-way partition.
  void block(size_t from, size_t to) { _blocked.insert({from, to}); }
  void unblock_all() { _blocked.clear(); }
  // Whether a request to a blocked node ends its call at once, as a session that breaks ends its calls; else it is lost with
  // no word of it, and the call runs to its deadline.
  bool blocked_ends_calls = false;

  // Requests from `from` to `to` wait on the way until released, then arrive in the order sent: a
  // slow link, where block() is a broken one. Their callers' deadlines run on meanwhile.
  void hold(size_t from, size_t to) { _held[{from, to}]; }
  // Whether a request of `type` from `from` to `to`, as it is sent, waits as hold() makes it, with what follows it on
  // that link, until released; it may release a link itself. Empty: none.
  std::function<bool(size_t from, size_t to, net::MessageType type)> holding;
  void release(size_t from, size_t to) {
    const auto found = _held.find({from, to});
    if (found == _held.end()) return;
    auto waiting = std::move(found->second);
    _held.erase(found);
    for (auto& arrive : waiting) _world.after(0, std::move(arrive));
  }

  // Whether a request of `type` from `from` to `to` waits at its sender, as one still dialling or queued behind others does:
  // it alone, until sent_on(). Its call ending meanwhile, it never leaves, where one held on its way (hold()) still
  // arrives. Empty: none.
  std::function<bool(size_t from, size_t to, net::MessageType type)> unsent;
  void sent_on(size_t from, size_t to) {
    auto waiting = std::exchange(_unsent[{from, to}], {});
    for (auto& each : waiting)
      if (!*each.ended) _world.after(0, std::move(each.arrive));
  }
  // Only the last sent of them: it overtakes the others.
  void sent_on_last(size_t from, size_t to) {
    auto& waiting = _unsent[{from, to}];
    std::erase_if(waiting, [](const Unsent& each) { return *each.ended; });
    if (waiting.empty()) return;
    _world.after(0, std::move(waiting.back().arrive));
    waiting.pop_back();
  }
  // Each waiting there moves on a part, as a large value leaving over a slow link does.
  void unsent_moves(size_t from, size_t to) {
    for (auto& each : _unsent[{from, to}])
      if (!*each.ended) each.moving.note();
  }
  // How many wait there whose call has not ended.
  size_t waiting_unsent(size_t from, size_t to) const {
    const auto found = _unsent.find({from, to});
    if (found == _unsent.end()) return 0;
    return static_cast<size_t>(std::count_if(found->second.begin(), found->second.end(), [](const Unsent& each) { return !*each.ended; }));
  }

  // The node stops: its in-flight changes end, and its store keeps only what was durable.
  void crash(size_t i) {
    if (_nodes.at(i)->agreement) _ended.push_back(_nodes.at(i)->agreement->brought_forward());
    _nodes.at(i)->agreement.reset();
    _nodes.at(i)->store->crash();
  }
  // The node starts again under a new epoch; without its state if `wiped`. A store that
  // lost its state must not vote until caught up: `ready` says whether it does anyway
  // (the broken protocol a checker must catch).
  void restart(size_t i, bool wiped = false, bool ready = true) {
    if (wiped) {
      _nodes.at(i)->store->wipe();
      if (on_wipe) on_wipe(i);
    }
    _nodes.at(i)->store->set_ready(ready);
    start(i);
  }
  // The node starts again configured with another slot count (a misconfigured node).
  void restart_with_slots(size_t i, uint32_t count) {
    crash(i);
    _nodes.at(i)->slots = count;
    start(i);
  }

 private:
  std::vector<std::function<agree::Agreement::BroughtForward()>> _ended;
  struct Node {
    identity::NodeId id;
    std::shared_ptr<Store> store;
    std::unique_ptr<agree::Agreement> agreement;
    uint32_t slots = Cluster::slots;
  };

  void start(size_t i) {
    auto& node = *_nodes.at(i);
    identity::NodeId epoch;
    for (auto& byte : epoch.bytes) byte = static_cast<uint8_t>(_world.random.next());
    node.agreement = std::make_unique<agree::Agreement>(
        _world.io.get_executor(), node.id, epoch, agree::Agreement::Table{node.slots, _genesis},
        [this, i](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, std::chrono::milliseconds silence,
                  net::Progress moving, sched::WorkClass as, std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done) {
          if (sending) sending(i);
          // Nothing here moves byte by byte: a message arrives whole or not at all, so silence is time without the answer.
          return send(i, index(to), type, std::move(payload), silence.count() > 0 ? std::min(deadline, silence) : deadline, sched::frame_for(as),
                      std::move(done), std::move(moving));
        },
        [](const identity::NodeId&, const std::string&) { return true; }, &_time,
        [this](std::chrono::milliseconds after, std::function<void()> task) { return _world.schedule_cancel(after, std::move(task)); },
        // Adverts reach every node at once: the world's gossip is not what is under test.
        [this, i](const std::string& key, std::optional<net::Bytes> value) {
          if (value)
            _adverts[{i, key}] = std::move(*value);
          else
            _adverts.erase({i, key});
        },
        [this](const std::string& key) {
          std::vector<std::pair<identity::NodeId, net::Bytes>> out;
          for (const auto& [at, value] : _adverts)
            if (at.second == key) out.emplace_back(id(at.first), value);
          return out;
        },
        tuning_for ? tuning_for(i) : agree::Agreement::Tuning{}, agree::Agreement::Unknown{}, nullptr, hashing ? &_hash : nullptr);
    if (options_for)
      node.agreement->serve(space, space, node.store, options_for(i));
    else
      node.agreement->serve(space, space, node.store);
  }

  crypto::openssl::EvpHash _hash{crypto::algorithm::sha3_256};

  size_t index(const identity::NodeId& id) const {
    for (size_t i = 0; i < _nodes.size(); ++i)
      if (_nodes[i]->id == id) return i;
    return _nodes.size();
  }

  uint64_t delay() { return 1 + _world.random.below(_faults.max_delay_ms); }
  bool lost(size_t from, size_t to) { return _blocked.contains({from, to}) || _world.random.one_in(_faults.drop_one_in); }

  // Whether a session carries `type` in that class, on the control lane, where all of agreement travels.
  bool carried(net::MessageType type, sched::FrameType frame) const {
    if (_routes.allowed(type, net::Lane::control, frame)) return true;
    ADD_FAILURE() << _routes.name(type) << " may not travel as " << sched::frame_type_name(frame);
    return false;
  }

  // A call through the world: delivered after a delay unless lost, perhaps twice; its answer
  // comes back the same way; told once, by the answer or by its deadline. What a session would not
  // carry in its class is refused here as there, and fails the test.
  // Returned: what gives the call up at its caller, a request already on its way arriving all the same. It holds the call weakly.
  contract::Cancel send(size_t from, size_t to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, sched::FrameType frame,
                        std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done, net::Progress moving = {}) {
    using Finish = std::function<void(std::optional<net::Bytes>, agree::Unanswered)>;
    auto told = std::make_shared<bool>(false);
    const auto once = std::make_shared<Finish>([told, done = std::move(done)](std::optional<net::Bytes> reply, agree::Unanswered why) {
      if (*told) return;
      *told = true;
      done(std::move(reply), std::move(why));
    });
    const auto finish = [once](std::optional<net::Bytes> reply, agree::Unanswered why) { (*once)(std::move(reply), std::move(why)); };
    const contract::Cancel cancel = [weak = std::weak_ptr<Finish>(once)] {
      if (const auto live = weak.lock()) (*live)(std::nullopt, "given up by its caller");
    };
    _world.after(static_cast<uint64_t>(deadline.count()), [finish] { finish(std::nullopt, "no answer within the deadline"); });
    if (!carried(type, frame)) {
      _world.after(1, [finish] { finish(std::nullopt, "refused by the sender's own session"); });
      return cancel;
    }
    if (to >= _nodes.size()) return cancel;
    if (blocked_ends_calls && _blocked.contains({from, to})) {
      _world.after(1, [finish] { finish(std::nullopt, "the session ended"); });
      return cancel;
    }
    const int copies = _world.random.one_in(_faults.duplicate_one_in) ? 2 : 1;
    for (int copy = 0; copy < copies; ++copy) {
      if (lost(from, to)) continue;
      auto arrive = [this, from, to, type, payload, frame, finish] {
        if (!up(to)) return;
        if (arriving) arriving(from, to, type, payload);
        const auto answer = [this, from, to, type, frame, size = payload.size(), finish](net::Message reply) {
          if (!carried(reply.type, frame)) return;
          if (lost(to, from)) return;
          if (altered) reply.payload = altered(to, type, std::move(reply.payload));
          if (recording) {
            const auto refusal = net::refusal_of(reply);
            crossed.push_back({from, to, type, reply.payload, size, refusal ? refusal->message : std::string()});
          }
          _world.after(delay() + (answers_late ? answers_late(to, type) : 0), [finish, reply = std::move(reply)] {
            if (const auto refusal = net::refusal_of(reply)) return finish(std::nullopt, agree::refused_by(*refusal));
            finish(reply.payload, {});
          });
        };
        if (refused)
          if (auto refusal = refused(to, type)) return answer(std::move(*refusal));
        if (auto now = agreement(to).serve_request(id(from), net::Message{type, payload, {}}, answer)) answer(std::move(*now));
      };
      const auto after = delay();
      if (unsent && unsent(from, to, type))
        _unsent[{from, to}].push_back({told, std::move(arrive), moving});
      else if (holding && holding(from, to, type))
        _held[{from, to}].push_back(std::move(arrive));
      else if (const auto held = _held.find({from, to}); held != _held.end())
        held->second.push_back(std::move(arrive));
      else
        _world.after(after, std::move(arrive));
    }
    return cancel;
  }

  World& _world;
  const net::RouteTable _routes = net::RouteTable::with_dannan_types();
  Time _time;
  NetworkFaults _faults;
  agree::ReplicaSet _genesis;
  std::map<std::pair<size_t, std::string>, net::Bytes> _adverts;
  std::vector<std::unique_ptr<Node>> _nodes;
  std::set<std::pair<size_t, size_t>> _blocked;
  // The requests waiting on each held link.
  std::map<std::pair<size_t, size_t>, std::vector<std::function<void()>>> _held;
  // Those waiting at their senders, each with whether its call has ended.
  struct Unsent {
    std::shared_ptr<bool> ended;
    std::function<void()> arrive;
    net::Progress moving;
  };
  std::map<std::pair<size_t, size_t>, std::vector<Unsent>> _unsent;
};

}  // namespace dannan::test::sim
