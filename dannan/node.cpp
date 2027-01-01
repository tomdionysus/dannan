//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/node.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <stdexcept>
#include <type_traits>

#include "dannan/agree/file_store.h"
#include "dannan/agree/wire.h"
#include "dannan/cluster/operator_acts.h"
#include "dannan/cluster/operator_files.h"
#include "dannan/cluster/operator_route.h"
#include "dannan/contract/time_wait.h"
#include "dannan/identity/clock_ceiling.h"
#include "dannan/identity/signing.h"
#include "dannan/placement/roster.h"
#include "dannan/reach/external_ip.h"

namespace dannan {

namespace asio = boost::asio;
using membership::NodeRecord;

namespace {

NodeRecord initial_self(const NodeConfig& config, const identity::NodeId& id, const identity::NodeId& incarnation, bool capable) {
  NodeRecord self;
  self.id = id;
  self.host = config.advertise_host;
  if (self.host.empty()) {
    if (config.listen_host == "127.0.0.1" || config.listen_host == "::1") {
      self.host = config.listen_host;
    } else {
      char hostname[256]{};
      if (::gethostname(hostname, 255) == 0) self.host = hostname;
      if (self.host.empty()) self.host = "127.0.0.1";
    }
  }
  self.port = config.port;
  self.failure_domain = config.failure_domain.empty() ? self.host : config.failure_domain;
  self.incarnation = incarnation;
  self.capabilities = (capable ? membership::capability_inbound : 0U) | (config.relay ? membership::capability_relay : 0U);
  return self;
}

// What a membership event is for: where a node is, what it does, and how
// it is reached; its liveness and candidates are not.
bool place_changed(const NodeRecord& before, const NodeRecord& after) {
  return before.host != after.host || before.port != after.port || before.failure_domain != after.failure_domain || before.incarnation != after.incarnation ||
         before.capabilities != after.capabilities || before.path_class != after.path_class;
}

// What a topology event is for: the same, and what the node advertises.
bool shape_changed(const NodeRecord& before, const NodeRecord& after) { return place_changed(before, after) || before.adverts != after.adverts; }

std::vector<identity::NodeId> ids_of(const std::vector<NodeRecord>& nodes) {
  std::vector<identity::NodeId> out;
  for (const auto& node : nodes) out.push_back(node.id);
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace

// --- The nouns: thin views of the node -------------------------------------

namespace {

// Where the hybrid clock's ceiling is kept (the HLC design): beside the sealed counters, under
// the label "dannan/hlc", so a directory restored alone is refused; a node without key custody
// has no counters, and keeps it in a durable file, as safe across a crash and not sealed.
class NodeCeiling final : public contract::HlcCeiling {
 public:
  NodeCeiling(identity::SealedCounters* counters, storage::FileSystem& files, std::filesystem::path state)
      : _counters(counters), _files(files), _state(std::move(state)) {}
  // Absent is no ceiling yet. One that is there and cannot be told refuses the start, as the sealed
  // counters do: beginning at the wall could issue a stamp this node has issued before. A state
  // given custody after running without it still has the plain file, and its counters begin
  // empty: the larger is the ceiling, and the first raise seals it.
  uint64_t load() override {
    const auto plain = identity::read_clock_ceiling(_files, _state).value_or(0);
    if (_counters) return std::max(plain, _counters->read(identity::clock_ceiling_label));
    return plain;
  }
  void raise(uint64_t unix_ms) override {
    if (_counters) return _counters->advance(identity::clock_ceiling_label, unix_ms);
    identity::write_clock_ceiling(_files, _state, unix_ms);
  }

 private:
  identity::SealedCounters* const _counters;
  storage::FileSystem& _files;
  const std::filesystem::path _state;
};

// The node's worker pool, on the node's schedule when it has one (the simulation harness's).
sched::WorkerPoolConfig workers_of(const NodeConfig& config) {
  auto out = config.workers;
  if (config.schedule) out.schedule = config.schedule;
  return out;
}

// With a schedule, the steps' gate (0.10.1): closed once the node stops, so a step booked earlier
// does nothing after, and held shared across each step that runs, so the stop waits for one
// under way. Hosted CI's TSan on 0.10.0 found a roster step writing while its node was destroyed,
// the step having passed its check before the stop. Shared with what the schedule holds, which
// may outlive the node.
//
// node.h keeps `_scheduled`, a std::shared_ptr<std::atomic<bool>>, for the ABI: it points at
// `open`, the first member of this standard-layout struct, and shares the gate's ownership, so the
// gate is recovered from it.
struct ScheduleGate {
  std::atomic<bool> open{true};
  std::shared_mutex running;

  // Runs `step` if the gate is open, holding it shared. A step run from inside another of this
  // node's steps, on the same thread, runs as part of it.
  template <typename Step>
  void run(Step&& step) {
    if (current == this) {
      if (open.load()) step();
      return;
    }
    std::shared_lock lock(running);
    if (!open.load()) return;
    const auto* outer = current;
    current = this;
    struct Restore {
      const ScheduleGate* outer;
      ~Restore() { current = outer; }
    } restore{outer};
    step();
  }
  // No step starts after this, and one under way has ended when it returns. A stop from inside
  // one of this node's steps cannot wait for itself, so there it only closes. `waiting` is called
  // when a step is under way, before the wait for it: a stop that blocks says why.
  template <typename Waiting>
  void close(Waiting&& waiting) {
    open.store(false);
    if (current == this) return;
    std::unique_lock lock(running, std::try_to_lock);
    if (lock.owns_lock()) return;
    waiting();
    lock.lock();
  }
  static thread_local const ScheduleGate* current;

  // The waits after() began on the node's own time (audit fix 3): ended at the stop, so none reads the clock after it.
  // A wait asked for once they have ended is refused. The id is booked first, so a task can forget its own wait.
  // Held by a plain pointer the gate owns: the book is not standard layout, and the gate must stay so, which a
  // std::unique_ptr member is not under clang's reading of libstdc++.
  struct WaitBook {
    contract::Mutex mutex;
    uint64_t last DANNAN_GUARDED_BY(mutex) = 0;
    bool ended DANNAN_GUARDED_BY(mutex) = false;
    std::map<uint64_t, std::weak_ptr<contract::TimeWait>> kept DANNAN_GUARDED_BY(mutex);
  };
  WaitBook* const book = new WaitBook();
  ScheduleGate() = default;
  ScheduleGate(const ScheduleGate&) = delete;
  ScheduleGate& operator=(const ScheduleGate&) = delete;
  ~ScheduleGate() { delete book; }

  uint64_t book_wait() {
    contract::Lock lock(book->mutex);
    return book->ended ? 0 : ++book->last;
  }
  // False once the waits have ended: the caller cancels this one. One already over is not kept, its task forgets it.
  bool keep_wait(uint64_t id, const std::shared_ptr<contract::TimeWait>& wait) {
    contract::Lock lock(book->mutex);
    if (book->ended) return false;
    if (!wait->over()) book->kept.emplace(id, wait);
    return true;
  }
  void forget_wait(uint64_t id) {
    contract::Lock lock(book->mutex);
    book->kept.erase(id);
  }
  // Cancelled outside the lock: a cancel waits out a look at the clock going on.
  void end_waits() {
    std::map<uint64_t, std::weak_ptr<contract::TimeWait>> ended;
    {
      contract::Lock lock(book->mutex);
      book->ended = true;
      ended.swap(book->kept);
    }
    for (const auto& [_, weak] : ended)
      if (const auto wait = weak.lock()) wait->cancel();
  }
};
thread_local const ScheduleGate* ScheduleGate::current = nullptr;
static_assert(std::is_standard_layout_v<ScheduleGate>, "the gate is recovered from a pointer to its first member");

std::shared_ptr<std::atomic<bool>> make_schedule_gate() {
  auto gate = std::make_shared<ScheduleGate>();
  return std::shared_ptr<std::atomic<bool>>(gate, &gate->open);
}

ScheduleGate& gate_of(const std::shared_ptr<std::atomic<bool>>& open) {
  // Pointer-interconvertible: `open` is the first member of a standard-layout struct.
  return *reinterpret_cast<ScheduleGate*>(open.get());
}

}  // namespace

class Node::NodesNoun final : public Nodes {
 public:
  explicit NodesNoun(Node& node) : _node(node) {}
  NodeRecord self() const override { return _node._members.self(); }
  std::vector<NodeRecord> roster() const override { return _node._members.all(); }
  std::vector<NodeRecord> active() const override { return _node._members.active(); }
  std::optional<contract::TimePoint> absent_since(const identity::NodeId& node) const override { return _node._members.absent_since(node); }
  std::optional<identity::Certificate> certificate(const identity::NodeId& node) const override { return _node.peer_certificate(node); }
  bool directly_reachable(const identity::NodeId& node) const override { return _node._members.directly_reachable(node); }
  bool inbound_capable(const identity::NodeId& node) const override { return _node._members.inbound_capable(node); }
  RosterSnapshot snapshot() const override {
    auto [all, active] = _node._members.all_and_active();
    return {std::move(all), std::move(active)};
  }
  bool all_known_reachable() const override { return _node._members.all_known_reachable(); }
  std::optional<net::Purpose> path(const identity::NodeId& node, net::Lane lane) const override {
    return _node._net ? _node._net->path_of(node, lane) : std::nullopt;
  }
  std::optional<std::chrono::milliseconds> latency(const identity::NodeId& node) const override {
    return _node._net ? _node._net->peer_latency(node) : std::nullopt;
  }
  std::map<identity::NodeId, std::chrono::milliseconds> latencies() const override {
    return _node._net ? _node._net->peer_latencies() : decltype(latencies()){};
  }
  std::optional<std::chrono::milliseconds> clock_offset(const identity::NodeId& node) const override { return _node._clock_offsets.offset(node); }
  std::optional<membership::ClockOffsets::Measured> clock_sample(const identity::NodeId& node) const override { return _node._clock_offsets.measured(node); }
  bool clock_in_bounds() const override { return !_node._hlc->out_of_bounds(); }
  std::vector<membership::IdentityReset> identity_resets() const override { return _node._members.identity_resets(); }
  bool apply_identity_reset(const membership::IdentityReset& reset) override { return _node.apply_identity_reset(reset); }
  void refresh_public_connectivity(bool probe, bool force_probe, asio::any_io_executor executor,
                                   std::function<void(std::optional<reach::PublicConnectivityStatus>)> done) override {
    _node.refresh_public_connectivity(probe, force_probe, std::move(executor), std::move(done));
  }
  void propagate_identity_reset(const membership::IdentityReset& reset, std::chrono::milliseconds deadline) override {
    _node.propagate_identity_reset(reset, deadline);
  }
  std::vector<NodeRecord> placement(std::span<const uint8_t> key, size_t copies, const placement::Scheme& scheme,
                                    const std::string& only_advertising) const override {
    // One copy of the roster, narrowed in place: placement::with_advert's answer
    // without its copy (Dagda's measurement).
    auto candidates = _node._members.active();
    if (!only_advertising.empty()) std::erase_if(candidates, [&](const NodeRecord& node) { return !node.adverts.contains(only_advertising); });
    return placement::by_capacity(key, candidates, copies, scheme);
  }
  void advertise(const std::string& key, net::Bytes value) override { _node._members.set_advert(key, std::move(value)); }
  void advertise(const std::string& key, std::optional<net::Bytes> value, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                 std::function<void(membership::Pushed)> done) override {
    _node.push_advert(key, std::move(value), deadline, std::nullopt, std::move(executor), std::move(done));
  }
  void advertise(const std::string& key, std::optional<net::Bytes> value, std::chrono::milliseconds deadline, net::PeerBound bound,
                 asio::any_io_executor executor, std::function<void(membership::Pushed)> done) override {
    _node.push_advert(key, std::move(value), deadline, bound, std::move(executor), std::move(done));
  }
  uint64_t watch(asio::any_io_executor executor, std::function<void(RosterChange)> handler) override {
    contract::Lock lock(_node._watch_mutex);
    const auto id = _node._next_watcher++;
    // Told of the roster as the others were last told of it, so every
    // watcher sees the same sequence from here.
    for (const auto& [_, node] : _node._told) asio::post(executor, [handler, node] { handler({RosterChange::Kind::joined, node}); });
    _node._watchers.emplace(id, Watcher{std::move(executor), std::move(handler)});
    return id;
  }
  void unwatch(uint64_t id) override {
    contract::Lock lock(_node._watch_mutex);
    _node._watchers.erase(id);
  }
  uint64_t watch_advert(const std::string& key, std::chrono::milliseconds at_most_every, asio::any_io_executor executor,
                        std::function<void(AdvertChange)> handler) override {
    contract::Lock lock(_node._watch_mutex);
    const auto id = _node._next_watcher++;
    AdvertWatcher watcher{key, at_most_every, std::move(executor), std::move(handler), {}, {}};
    // The values now, from the roster as the others were last told of it; the
    // first change after is not held back by them.
    for (const auto& [node_id, node] : _node._told)
      if (const auto value = node.advert(key)) {
        net::Bytes bytes(value->begin(), value->end());
        watcher.told[node_id] = bytes;
        asio::post(watcher.executor, [handler = watcher.handler, change = AdvertChange{node_id, std::move(bytes)}] { handler(change); });
      }
    _node._advert_watchers.emplace(id, std::move(watcher));
    return id;
  }
  void unwatch_advert(uint64_t id) override {
    contract::Lock lock(_node._watch_mutex);
    _node._advert_watchers.erase(id);
  }
  void withdraw(const std::string& key) override { _node._members.clear_advert(key); }
  membership::Partition partition() const override {
    contract::Lock lock(_node._watch_mutex);
    return _node.partition_locked();
  }
  uint64_t watch_partition(asio::any_io_executor executor, std::function<void(membership::Partition)> handler) override {
    contract::Lock lock(_node._watch_mutex);
    const auto id = _node._next_watcher++;
    asio::post(executor, [handler, now = _node.partition_locked()] { handler(now); });
    _node._partition_watchers.emplace(id, PartitionWatcher{std::move(executor), std::move(handler)});
    return id;
  }
  void unwatch_partition(uint64_t id) override {
    contract::Lock lock(_node._watch_mutex);
    _node._partition_watchers.erase(id);
  }
  std::set<identity::NodeId> members() const override { return _node._agreed.members(); }
  bool retire(const identity::NodeId& node) override {
    const bool retired = _node._agreed.retire(node);
    if (retired) _node.topology_changed(true);
    return retired;
  }
  membership::StandDown stand_down(const identity::NodeId& node) override {
    using Outcome = membership::StandDown::Outcome;
    if (node == _node._identity.id) throw std::invalid_argument("this node gives up its vote by draining, not by a stand-down");
    membership::StandDown out;
    const auto reachable = [&] {
      contract::Lock lock(_node._watch_mutex);
      return _node._told.contains(node);
    };
    const auto votes = _node._agreed.votes();
    const auto vote = votes.find(node);
    if (vote == votes.end())
      out.outcome = Outcome::not_a_member;
    else if (reachable())
      out.outcome = Outcome::reachable;
    else if (vote->second == membership::Vote::stood_down || !_node._agreed.stand_down(node))
      out.outcome = Outcome::already_stood_down;
    else if (reachable()) {
      // Seen to join while it was being written: that join is already past, so give the vote back here.
      _node._agreed.join({node});
      out.outcome = Outcome::reachable;
    } else {
      out.outcome = Outcome::stood_down;
      status::ScopedLogger(_node._log, "node").warn("an operator stood down " + identity::to_string(node) + ": it votes again when it is seen to join");
    }
    if (out.outcome != Outcome::reachable)
      if (const auto since = _node._members.absent_since(node))
        out.silent_for = std::chrono::duration_cast<std::chrono::milliseconds>(_node._steady->now() - *since);
    if (out.outcome == Outcome::stood_down) _node.topology_changed(true);
    contract::Lock lock(_node._watch_mutex);
    out.partition = _node.partition_locked();
    return out;
  }

 private:
  Node& _node;
};

class Node::RoutesNoun final : public Routes {
 public:
  explicit RoutesNoun(Node& node) : _node(node) {}
  net::MessageType add(net::Registration registration, net::RequestHandler handler) override {
    if (_node._started) throw std::logic_error("a type's wire rules are fixed once the node has started");
    const auto type = _node._table.add(std::move(registration));
    if (handler) bind(type, std::move(handler));
    return type;
  }
  void retire(const std::string& name) override {
    if (_node._started) throw std::logic_error("message types are retired before the node starts");
    _node._table.retire(name);
  }
  void bind(net::MessageType type, net::RequestHandler handler) override {
    if (!handler) return bind_deferred(type, {});
    // A handler that answers by returning is done with the request when it returns: its buffer
    // goes back to the node's pool.
    bind_deferred(type,
                  [handler = std::move(handler), buffers = _node._buffers](const NodeRecord& peer, sched::FrameType frame, net::Message request, net::Answer&) {
                    auto handled = handler(peer, frame, request);
                    buffers->give(std::move(request.payload));
                    return handled;
                  });
  }
  void bind_deferred(net::MessageType type, net::DeferringHandler handler) override {
    if (_node._table.is_core(type)) throw std::logic_error("message type " + _node._table.name(type) + " is one of Dannan's");
    contract::WriteLock lock(_node._handlers_mutex);
    _node._handlers[type] = std::move(handler);
  }
  void unbind(net::MessageType type) override {
    contract::WriteLock lock(_node._handlers_mutex);
    _node._handlers.erase(type);
  }
  std::shared_ptr<net::CallHandle> call(const NodeRecord& peer, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                        std::chrono::milliseconds deadline, asio::any_io_executor executor, Done done, net::CallWatch watch) override {
    return _node.place_call(peer, {peer.host, peer.port}, type, std::move(payload), frame, deadline, std::move(executor), std::move(done), watch);
  }
  std::shared_ptr<net::CallHandle> call(const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                        std::chrono::milliseconds deadline, asio::any_io_executor executor, Done done, net::CallWatch watch) override {
    return _node.place_call(std::nullopt, endpoint, type, std::move(payload), frame, deadline, std::move(executor), std::move(done), watch);
  }
  net::CallOutcome call_and_wait(const NodeRecord& peer, net::MessageType type, net::Bytes payload, sched::FrameType frame, std::chrono::milliseconds deadline,
                                 net::CallWatch watch) override {
    return _node.call_wait(peer, {peer.host, peer.port}, type, std::move(payload), deadline, frame, watch);
  }
  net::CallOutcome call_and_wait(const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                 std::chrono::milliseconds deadline, net::CallWatch watch) override {
    return _node.call_wait(std::nullopt, endpoint, type, std::move(payload), deadline, frame, watch);
  }

 private:
  Node& _node;
};

class Node::ChannelsNoun final : public Channels {
 public:
  explicit ChannelsNoun(Node& node) : _node(node) {}
  size_t broadcast(const net::Message& message) override { return usable() ? _node._net->broadcast(message) : 0; }
  size_t broadcast_best_effort(const net::Message& message, sched::FrameType frame) override {
    return usable() ? _node._net->broadcast_best_effort(message, frame) : 0;
  }
  size_t notify(const net::Message& message, sched::FrameType frame) override { return usable() ? _node._net->broadcast_notify(message, frame) : 0; }
  void open(std::string name, net::Delivery delivery, size_t replay_bytes) override { _node._fanout->open(std::move(name), delivery, replay_bytes); }
  uint64_t subscribe(const std::string& channel, std::string prefix, asio::any_io_executor executor, net::ChannelHandler handler) override {
    return _node._fanout->subscribe(channel, std::move(prefix), std::move(executor), std::move(handler));
  }
  uint64_t subscribe(const std::string& channel, std::string prefix, asio::any_io_executor executor, net::ChannelHandler handler,
                     std::chrono::milliseconds deadline, asio::any_io_executor done_executor, std::function<void(membership::Pushed)> done) override {
    return _node._fanout->subscribe(channel, std::move(prefix), std::move(executor), std::move(handler), deadline, std::move(done_executor), std::move(done));
  }
  uint64_t subscribe(const std::string& channel, std::string prefix, asio::any_io_executor executor, net::ChannelHandler handler,
                     std::chrono::milliseconds deadline, net::PeerBound bound, asio::any_io_executor done_executor,
                     std::function<void(membership::Pushed)> done) override {
    return _node._fanout->subscribe(channel, std::move(prefix), std::move(executor), std::move(handler), deadline, bound, std::move(done_executor),
                                    std::move(done));
  }
  void unsubscribe(uint64_t id) override { _node._fanout->unsubscribe(id); }
  net::Published publish(const std::string& channel, std::string topic, net::Bytes payload) override {
    return _node._fanout->publish(channel, std::move(topic), std::move(payload));
  }
  void publish_bulk(const std::string& channel, std::string topic, net::Bytes payload, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                    std::function<void(net::Published)> done) override {
    _node._fanout->publish_bulk(channel, std::move(topic), std::move(payload), deadline, std::move(executor), std::move(done));
  }
  void publish_bulk(const std::string& channel, std::string topic, net::Bytes payload, std::chrono::milliseconds deadline, net::PeerBound bound,
                    asio::any_io_executor executor, std::function<void(net::Published)> done) override {
    _node._fanout->publish_bulk(channel, std::move(topic), std::move(payload), deadline, bound, std::move(executor), std::move(done));
  }

 private:
  bool usable() const { return _node._net && !_node._stopping && !_node._calls_cancelled; }

 private:
  Node& _node;
};

class Node::IdentityNoun final : public Identity {
 public:
  explicit IdentityNoun(Node& node) : _node(node) {}
  identity::NodeId id() const override { return _node._identity.id; }
  identity::NodeId durability_epoch() const override { return _node._identity.durability_epoch; }
  identity::Secret derive_key(std::string_view label) const override {
    if (!_node._identity.key) throw std::logic_error("this node holds no cluster key");
    return _node._identity.key->derive(label, 32);
  }
  bool has_custody() const override { return _node._custody.has_value(); }
  std::optional<identity::Certificate> certificate() const override { return _node._config.certificate; }
  std::optional<identity::Certificate> ca_certificate() const override { return _node._config.ca_certificate; }
  void revoke(const identity::Revocation& revocation) override {
    if (!_node._revocations) throw std::logic_error("this node holds no certificates");
    if (!_node._suite.certificates.verify_revocation(_node._suite.verifier, revocation, *_node._config.ca_certificate))
      throw std::invalid_argument("the revocation is not this cluster's CA's");
    (void)_node.apply_revocations({revocation});
    for (const auto& peer : _node._members.active())
      if (peer.id != _node._identity.id) _node.exchange_revocations(peer, {peer.host, peer.port}, _node._config.connect_timeout);
  }
  void install_scope_source(std::shared_ptr<const contract::ScopeSource> source) override {
    contract::Lock lock(_node._scope_mutex);
    _node._scope = std::move(source);
  }
  contract::ScopeDecision verify(const contract::Principal& principal, std::string_view prefix) const override {
    std::shared_ptr<const contract::ScopeSource> source;
    {
      contract::Lock lock(_node._scope_mutex);
      source = _node._scope;
    }
    if (source) return source->may_write(principal, prefix);
    // No directory: the cluster's own nodes, as a cluster key gives them
    // today, and nobody else.
    if (principal.kind != contract::Principal::Kind::node) return {false, 0, "no scope source is installed, and only the cluster's nodes may write"};
    const auto id = identity::NodeId::parse(principal.id);
    if (!id) return {false, 0, "not a node id"};
    if (*id == _node._identity.id) return {true, 0, {}};
    for (const auto& node : _node._members.all())
      if (node.id == *id) return {true, 0, {}};
    return {false, 0, "not a node of this cluster"};
  }
  std::vector<identity::Revocation> revocations() const override { return _node._revocations ? _node._revocations->all() : decltype(revocations()){}; }
  uint64_t watch_revocations(boost::asio::any_io_executor executor, std::function<void(identity::Revocation)> handler) override {
    contract::Lock lock(_node._revocation_watch_mutex);
    const auto id = ++_node._next_revocation_watch;
    _node._revocation_watchers.emplace(id, RevocationWatcher{std::move(executor), std::move(handler)});
    return id;
  }
  void unwatch_revocations(uint64_t id) override {
    contract::Lock lock(_node._revocation_watch_mutex);
    _node._revocation_watchers.erase(id);
  }
  identity::Bytes node_public_key() const override { return _node._custody ? _node._custody->public_key() : identity::Bytes{}; }
  identity::Bytes sign(std::span<const uint8_t> message) const override { return custody().sign(message); }
  identity::Secret derive_local(std::string_view label) const override { return custody().derive(label); }
  identity::Secret derive_local_v1(std::string_view label) const override { return custody().derive(_node._suite.kdf_v1, label); }
  uint64_t counter(std::string_view label) const override { return counters().read(label); }
  void advance_counter(std::string_view label, uint64_t value) override { counters().advance(label, value); }
  void advance_counters(const std::map<std::string, uint64_t>& values) override { counters().advance(values); }
  void note_counter(std::string_view label, uint64_t value) override { counters().note(label, value); }

 private:
  const identity::KeyCustody& custody() const {
    if (!_node._custody) throw std::logic_error("this node has no key custody (NodeConfig::custody)");
    return *_node._custody;
  }
  identity::SealedCounters& counters() const {
    if (!_node._counters) throw std::logic_error("this node has no key custody (NodeConfig::custody), so no sealed counters");
    return *_node._counters;
  }

 public:
 private:
  Node& _node;
};

class Node::BudgetNoun final : public Budget {
 public:
  explicit BudgetNoun(Node& node) : _node(node) {}
  void declare(sched::WorkClass work, uint64_t unit_bytes) override {
    const auto stats = _node._memory.stats();
    // What the class can count on: the whole, less the reassembly reserve
    // and what is held back for every other class.
    uint64_t held_back = stats.reassembly_reserve_bytes;
    if (work != sched::WorkClass::control) held_back += stats.control_reserve_bytes;
    if (work != sched::WorkClass::foreground) held_back += stats.foreground_reserve_bytes;
    // The background floors as high as demands may raise them for the other classes, so that a unit that fits now fits
    // whatever is asked for later.
    const auto& shares = _node._config.shares;
    const auto floors = _node._memory.floors(work == sched::WorkClass::loader ? sched::BackgroundShares{shares.loader, shares.bound - shares.loader}
                                                                              : sched::BackgroundShares{shares.bound - shares.speculative, shares.speculative},
                                             _node._config.session_limits.max_message_bytes);
    if (work != sched::WorkClass::loader) held_back += std::max(stats.loader_reserve_bytes, work == sched::WorkClass::control ? 0 : floors.loader);
    if (work == sched::WorkClass::foreground || work == sched::WorkClass::loader) held_back += floors.speculative;
    const uint64_t room = stats.capacity_bytes > held_back ? stats.capacity_bytes - held_back : 0;
    if (unit_bytes > room)
      throw std::invalid_argument("a unit of " + std::string(sched::work_class_name(work)) + " work (" + std::to_string(unit_bytes) +
                                  " bytes) does not fit the node's budget for it (" + std::to_string(room) + " bytes)");
  }
  sched::MemoryOwner add_owner(const std::string& name) override { return _node._memory.add_owner(name); }
  std::optional<sched::RetainedMemoryLedger::Lease> reserve(sched::WorkClass work, uint64_t bytes, sched::MemoryRefusal* why) override {
    return _node._memory.try_acquire(work, sched::MemoryOwner::hosted, bytes, false, {}, why);
  }
  std::optional<sched::RetainedMemoryLedger::Lease> reserve(sched::WorkClass work, sched::MemoryOwner owner, uint64_t bytes,
                                                            sched::MemoryRefusal* why) override {
    return _node._memory.try_acquire(work, hosted(owner), bytes, false, {}, why);
  }
  std::optional<sched::RetainedMemoryLedger::Lease> acquire(sched::WorkClass work, sched::MemoryOwner owner, uint64_t bytes, contract::TimePoint deadline,
                                                            std::atomic_bool* cancelled, sched::MemoryRefusal* why) override {
    // No call waits without a deadline; the ledger reads none as forever.
    if (deadline == contract::TimePoint{}) throw std::invalid_argument("a budget wait needs a deadline");
    return _node._memory.acquire(work, hosted(owner), bytes, deadline, cancelled, false, {}, why);
  }
  void wake() override { _node._memory.wake(); }
  sched::RetainedMemoryStats stats() const override { return _node._memory.stats(); }

 private:
  static sched::MemoryOwner hosted(sched::MemoryOwner owner) {
    if (static_cast<uint64_t>(owner) < contract::first_named_number)
      throw std::invalid_argument("memory owner " + contract::number_text(static_cast<uint64_t>(owner)) +
                                  " is Dannan's; a hosted system names its own (Budget::add_owner)");
    return owner;
  }

  Node& _node;
};

class Node::FaultsNoun final : public Faults {
 public:
  explicit FaultsNoun(Node& node) : _node(node) {}
  void sink(Sink sink) override {
    contract::Lock lock(_mutex);
    _sink = std::move(sink);
  }
  void raise(std::string reason) override {
    _node._surface.counter("faults").fetch_add(1);
    _node._surface.publish("faults.last", reason);
    Sink sink;
    {
      contract::Lock lock(_mutex);
      sink = _sink;
    }
    if (sink) sink(std::move(reason));
  }

 private:
  Node& _node;
  contract::Mutex _mutex;
  Sink _sink DANNAN_GUARDED_BY(_mutex);
};

class Node::TimeNoun final : public Time {
 public:
  explicit TimeNoun(Node& node) : _node(node) {}
  contract::TimePoint now() const override { return _node._steady->now(); }
  uint64_t unix_ms() const override { return _node._wall->unix_ms(); }
  const contract::TimeSource& source() const override { return *_node._steady; }
  asio::any_io_executor executor() const override { return _node._io.get_executor(); }
  contract::Cancel after(std::chrono::milliseconds delay, std::function<void()> fn) override { return _node.after(delay, std::move(fn)); }
  std::optional<TrueTime> true_time() const override {
    if (_node._hlc->out_of_bounds()) return std::nullopt;
    const auto wall = _node._wall->unix_ms();
    const auto bound = static_cast<uint64_t>(std::max<int64_t>(_node._config.clock_offset_bound.count(), 0));
    return TrueTime{wall > bound ? wall - bound : 0, wall + bound};
  }

 private:
  Node& _node;
};

class Node::TelemetryNoun final : public Telemetry {
 public:
  explicit TelemetryNoun(Node& node) : _node(node) {}
  std::optional<status::Telemetry> local() const override { return _node._telemetry.local(); }
  std::vector<status::Telemetry> all() const override { return _node._telemetry.all(); }
  std::vector<status::TelemetryView> views(std::chrono::milliseconds fresh_for) const override { return _node._telemetry.views(fresh_for); }
  std::vector<status::Telemetry> persisted() const override { return _node._telemetry.persisted(); }
  void persist() override { _node._telemetry.persist(); }
  void refresh() override { _node.signal_telemetry(); }

 private:
  Node& _node;
};

Nodes& Node::nodes() { return *_nodes; }
const Nodes& Node::nodes() const { return *_nodes; }
Routes& Node::routes() { return *_routes_noun; }
Channels& Node::channels() { return *_channels; }
Identity& Node::identity() { return *_identity_noun; }
const Identity& Node::identity() const { return *_identity_noun; }
Budget& Node::budget() { return *_budget; }
Faults& Node::faults() { return *_faults; }
Time& Node::time() { return *_time; }
Telemetry& Node::telemetry() { return *_telemetry_noun; }

Diagnostics Node::diagnostics() const {
  Diagnostics out;
  out.started_unix_ms = _readiness.started_unix_ms();
  out.connectivity = connectivity();
  out.inbound = _inbound.state();
  if (_net) out.client = _net->stats();
  if (_net) out.work = _net->work_stats();
  out.traffic = traffic();
  out.threads = _threads.statuses();
  if (_paths) out.paths = _paths->stats();
  out.hlc = _hlc->stats();
  if (_gate)
    for (auto& held : _gate->refused()) out.held_spaces.push_back(Diagnostics::HeldSpace{std::move(held.space), std::move(held.why)});
  if (_roster_driver) {
    auto standing = _roster_driver->standing();
    out.roster_step = std::move(standing.step);
    out.roster_why = std::move(standing.why);
  }
  {
    contract::Lock lock(_roster_store_mutex);
    if (!_roster_store_why.empty()) out.held_spaces.insert(out.held_spaces.begin(), Diagnostics::HeldSpace{placement::roster_space, _roster_store_why});
    out.recovered_alone = _recovered_alone;
  }
  return out;
}

void fit_memory_limit(NodeConfig& config, std::vector<sched::MemoryPart>& hosted) {
  config.memory_fitted = true;
  if (!config.memory_limit_bytes) return;
  sched::MemoryPlan plan;
  plan.parts = hosted;
  plan.parts.push_back({"runtime.retained_memory_bytes", config.memory_bytes});
  plan.reserves = {{"control", config.control_reserve_bytes},
                   {"foreground", config.foreground_reserve_bytes},
                   {"loader", config.loader_reserve_bytes},
                   {"reassembly", config.reassembly_reserve_bytes}};
  config.memory_warning = sched::fit_to_limit(config.memory_limit_bytes, plan, config.memory_limit_floor_bytes);
  for (size_t i = 0; i < hosted.size(); ++i) hosted[i].bytes = plan.parts[i].bytes;
  config.memory_bytes = plan.parts.back().bytes;
  config.control_reserve_bytes = plan.reserves[0].bytes;
  config.foreground_reserve_bytes = plan.reserves[1].bytes;
  config.loader_reserve_bytes = plan.reserves[2].bytes;
  config.reassembly_reserve_bytes = plan.reserves[3].bytes;
}

namespace {

// Before any member is built from it.
NodeConfig prepared(NodeConfig config) {
  // Refused before anything is built, rather than when start() builds level 0's paths.
  if (config.path_workers == 0 || config.path_observers == 0) throw std::invalid_argument("level 0's paths need at least one worker and one observer");
  if (config.found_at_each_start && !config.bootstrap.empty())
    throw std::invalid_argument("a node that founds at each start has no peers configured: with peers, one of them founds once and the others join it");
  if (config.found_at_each_start && !config.keep_list)
    throw std::invalid_argument("a node that founds at each start founds the list, so it keeps one (keep_list)");
  // A finished retirement waits for the peer's close no longer than the peer may be silent before it is taken for dead,
  // on both the sessions it dials and those it accepts.
  if (!config.session_limits.retire_linger) config.session_limits.retire_linger = config.dead_after;
  // A queue that cannot hold the largest message its class carries would refuse that message as
  // too large on every call (the capacity ruling, 2026-12-13): refused here, naming the setting.
  const auto must_hold = [](std::string_view setting, uint64_t holds, std::string_view bound_name, uint64_t bound) {
    if (holds >= bound) return;
    throw std::invalid_argument("limits." + std::string(setting) + " holds " + std::to_string(holds) + " bytes, less than " + std::string(bound_name) + " " +
                                std::to_string(bound) + ": a message that large would be refused on every call; raise it or lower " + std::string(bound_name));
  };
  const auto& limits = config.limits;
  const uint64_t largest = config.session_limits.max_message_bytes;
  must_hold("control_pending_bytes", limits.control_pending_bytes, "session_limits.max_message_bytes", largest);
  must_hold("data_pending_bytes", limits.data_pending_bytes, "session_limits.max_message_bytes", largest);
  must_hold("ordered_pending_bytes", limits.ordered_pending_bytes, "session_limits.max_message_bytes", largest);
  // Background work queues the ordered queue less the control share, as the scheduler counts it;
  // a share of 100 is the setting's way to queue none.
  if (const auto share = std::min<size_t>(limits.ordered_control_share, 100); share < 100) {
    const auto whole = limits.ordered_pending_bytes;
    must_hold("ordered_pending_bytes less ordered_control_share", whole - (whole / 100 * share + whole % 100 * share / 100), "session_limits.max_message_bytes",
              largest);
  }
  must_hold("fast_control_pending_bytes", limits.fast_control_pending_bytes, "roster_limits.max_bytes", config.roster_limits.max_bytes);
  if (!config.memory_fitted) {
    std::vector<sched::MemoryPart> none;
    fit_memory_limit(config, none);
  }
  return config;
}

}  // namespace

// A configured share never gives way in silence: said once, at the start, for the shares as configured and as high as
// demands may raise them.
void Node::warn_of_lowered_floors() const {
  const auto& shares = _config.shares;
  const auto largest = _config.session_limits.max_message_bytes;
  const auto say = [&](std::string_view when, const sched::BackgroundShares& asked) {
    const auto configured = _memory.floors(asked);
    const auto effective = _memory.floors(asked, largest);
    if (configured.loader == effective.loader && configured.speculative == effective.speculative) return;
    status::ScopedLogger(_log, "node")
        .warn("MEMORY FLOORS LOWERED " + std::string(when) + ": loader " + std::to_string(configured.loader) + " to " + std::to_string(effective.loader) +
              " bytes, speculative " + std::to_string(configured.speculative) + " to " + std::to_string(effective.speculative) +
              " bytes, so that foreground can hold a message of session_limits.max_message_bytes " + std::to_string(largest) +
              "; raise memory_bytes or lower the shares or that limit");
  };
  say("at the configured shares", {shares.loader, shares.speculative});
  say("at the shares' bound", {shares.bound - shares.speculative, shares.speculative});
}

void Node::IoCpu::tick() {
  std::lock_guard lock(mutex);
  auto [found, fresh] =
      reporters.try_emplace(std::this_thread::get_id(), "net-io", every, status::ScopedLogger(log, "net"), time, status::thread_cpu_ns, thresholds);
  (void)fresh;
  found->second.tick();
}

// --- The node ---------------------------------------------------------------

Node::Node(asio::io_context& io, const Ports& ports, NodeConfig config)
    : _io(io),
      _suite(ports.crypto),
      _files(ports.files),
      _steady(&ports.time),
      _boot_time(&ports.boot_time),
      _wall(&ports.wall),
      _environment(ports.environment),
      _log(std::shared_ptr<void>(), &ports.log),
      _config(prepared(std::move(config))),
      _lock(_config.state_path, ".dannan.lock", _files),
      _identity(_config.state_path, _files, _suite.entropy, _config.key, _config.fresh_id ? std::optional(_config.fresh_id()) : std::nullopt),
      _custody(_config.custody ? std::optional<identity::KeyCustody>(identity::KeyCustody::open(_files, _config.state_path, *_config.custody, _suite))
                               : std::nullopt),
      _counters(_custody ? std::optional<identity::SealedCounters>(std::in_place, _files, _config.state_path, _custody->derive(identity::counters_label),
                                                                   _suite.entropy)
                         : std::nullopt),
      _hlc_ceiling(std::make_unique<NodeCeiling>(_counters ? &*_counters : nullptr, _files, _config.state_path)),
      _hlc(std::make_unique<contract::HybridClock>(*_wall, *_hlc_ceiling, _config.hlc_max_ahead)),
      _inbound(_config.inbound, _files, _config.state_path, _wall, _config.reprobe_while_capable, _config.reprobe_while_incapable, _config.heartbeat),
      _members(initial_self(_config, _identity.id, _identity.durability_epoch, _inbound.capable()), _config.dead_after, _steady, _wall,
               storage::Location(_files, _config.state_path / "membership" / "known-nodes.bin"), _config.forget_after, _config.roster_limits),
      _clock_offsets(*_steady, _config.clock_sample_lifetime),
      _agreed(_identity.id, storage::Location(_files, _config.state_path / "membership" / "agreed-nodes.bin")),
      _telemetry(_identity.id, _config.fresh_id ? _config.fresh_id() : identity::NodeId::random(_suite.entropy), _steady, _wall,
                 storage::Location(_files, _config.state_path / "telemetry" / "last-known.bin"), _config.telemetry_layout, _config.telemetry_persistence),
      _events(_config.event_kinds),
      _readiness(_wall, _config.planes),
      _activity(_steady),
      _threads(_wall, _steady, _log, _config.thread_restart_backoff, _config.thread_restart_backoff_max),
      _memory(_config.memory_bytes, _config.control_reserve_bytes, _config.foreground_reserve_bytes, _config.loader_reserve_bytes,
              _config.reassembly_reserve_bytes, _steady),
      _gates(_config.gate_time ? _config.gate_time : _steady, _config.loader_gate, _config.speculative_gate, _config.gate_process_cpu),
      _shares(_config.shares,
              [this](const sched::BackgroundShares& shares) {
                _gates.set_shares(shares);
                _memory.set_shares(shares, _config.session_limits.max_message_bytes);
              }),
      _workers(workers_of(_config), _gates, _steady, &_threads,
               // On the schedule, no CPU is charged: a reading of real CPU would make a seed's run
               // its own each time.
               _config.schedule ? sched::ThreadCpu([] { return 0.0; }) : sched::ThreadCpu{}, &_shares),
      _wait_guard(status::ScopedLogger(_log, "wait")),
      _nodes(std::make_unique<NodesNoun>(*this)),
      _routes_noun(std::make_unique<RoutesNoun>(*this)),
      _channels(std::make_unique<ChannelsNoun>(*this)),
      _identity_noun(std::make_unique<IdentityNoun>(*this)),
      _budget(std::make_unique<BudgetNoun>(*this)),
      _faults(std::make_unique<FaultsNoun>(*this)),
      _time(std::make_unique<TimeNoun>(*this)),
      _telemetry_noun(std::make_unique<TelemetryNoun>(*this)) {
  _scheduled = make_schedule_gate();
  if (_config.memory_warning) status::ScopedLogger(_log, "node").warn(*_config.memory_warning);
  warn_of_lowered_floors();
  if (!_inbound.load_error().empty()) status::ScopedLogger(_log, "node").warn("inbound resolution ignored: " + _inbound.load_error());
  if (!_telemetry.load_error().empty()) status::ScopedLogger(_log, "node").warn("persisted telemetry ignored: " + _telemetry.load_error());
  // A node that has never held an agreed roster starts it from the nodes it
  // knows, so its first partition reading counts them all.
  if (!_agreed.found()) {
    std::vector<identity::NodeId> known;
    for (const auto& node : _members.all()) known.push_back(node.id);
    (void)_agreed.join(known);
    // Each with its own word: a member that said it was leaving is learned so here too.
    for (const auto& node : _members.all())
      if (node.id != _identity.id) (void)_agreed.set_leaving(node.id, dannan::membership::leaving_of(node));
    _agreed.flush();
  }
  // How this node proves itself: a certificate, the cluster key, or both while a cluster moves;
  // every handshake and frame is made with the node's Suite.
  _credentials.suite = &_suite;
  if (_config.certificate) {
    if (!_config.ca_certificate) throw std::invalid_argument("a node certificate needs the cluster's CA certificate (NodeConfig::ca_certificate)");
    if (!_custody) throw std::invalid_argument("a node certificate needs the node's key custody (NodeConfig::custody)");
    const auto& cert = *_config.certificate;
    if (cert.node_id() != _identity.id)
      throw std::invalid_argument("the certificate names node " + (cert.node_id() ? identity::to_string(*cert.node_id()) : std::string("none")) +
                                  ", and this node is " + identity::to_string(_identity.id));
    if (cert.public_key() != _custody->public_key()) throw std::invalid_argument("the certificate is not over this node's custody key");
    if (const auto why = _suite.certificates.check_node(_suite.verifier, cert, *_config.ca_certificate, _wall->unix_ms()); !why.empty())
      throw std::invalid_argument("this node's certificate: " + why);
    _revocations.emplace(_suite.certificates, _suite.verifier, *_config.ca_certificate,
                         storage::Location(_files, _config.state_path / "identity" / "revocations"));
    if (_revocations->revoked(cert)) throw std::invalid_argument("this node's certificate is revoked");
    // The proof signs through the Suite's identity signer, with the key custody holds.
    net::CertificateCredential credential{*_config.ca_certificate, cert, std::make_shared<const identity::Secret>(_custody->node_key().reveal()), {}, _wall};
    credential.revoked = [this](const identity::Certificate& peer) { return _revocations->revoked(peer); };
    _credentials.certificate = std::move(credential);
  }
  if (_config.key && (_config.use_cluster_key || !_config.certificate)) _credentials.key = _identity.key;
  _credentials.speak = _config.wire_versions;
  _credentials.record_limits = _config.roster_limits.records;
  // The slot table, published on this node's record and checked on every peer's at the
  // handshake: a node with another one never joins (the maintainer, 2026-11-16). A peer that publishes
  // none (an older node) joins, and is refused at every agreement request instead.
  const auto table = agree::table_fingerprint(_config.agreement_slots,
                                              _config.agreement_genesis.empty() ? agree::ReplicaSet{} : agree::ReplicaSet::of(_config.agreement_genesis, 0));
  // Room is kept for the adverts the node places late, so a hosted system that fills the record cannot stop it saying
  // it is leaving, draining, unhealthy or recovering (0.16.0, the advert cap).
  _members.reserve({membership::leaving_advert, status::health_advert, placement::roster_recovering_advert});
  _members.set_advert(agree::Agreement::table_advert(), membership::u64_advert(table));
  // Founding decides (0.16.0): a peer with no record joins a founded node, to adopt; two records, or
  // a record and a configured set, that differ never meet.
  _credentials.admit = [this](const NodeRecord& peer) -> std::string {
    std::optional<std::span<const uint8_t>> genesis;
    if (const auto value = peer.advert(agree::genesis_advert_key)) genesis = std::span<const uint8_t>(value->data(), value->size());
    return _founding ? _founding->admit(genesis, peer.advert_u64(agree::Agreement::table_advert())) : std::string{};
  };
  net::Fanout::Hooks hooks;
  hooks.self = [this] { return _members.self(); };
  hooks.roster = [this] { return _members.active(); };
  hooks.incarnation = _identity.durability_epoch;
  hooks.advertise = [this](const std::string& key, std::optional<net::Bytes> value) {
    if (value)
      _members.set_advert(key, std::move(*value));
    else
      _members.clear_advert(key);
  };
  hooks.push = [this](const std::string& key, std::optional<net::Bytes> value, std::chrono::milliseconds deadline, std::optional<net::PeerBound> bound,
                      asio::any_io_executor executor, std::function<void(membership::Pushed)> done) {
    push_advert(key, std::move(value), deadline, bound, std::move(executor), std::move(done));
  };
  hooks.latency = [this](const identity::NodeId& peer) { return _net ? _net->peer_latency(peer) : std::nullopt; };
  hooks.time = _steady;
  hooks.call = [this](const NodeRecord& peer, net::MessageType type, net::Bytes payload, sched::FrameType frame, std::chrono::milliseconds deadline,
                      asio::any_io_executor executor, net::Client::Done done) {
    if (!_net || _stopping || _calls_cancelled) return asio::post(executor, [done] { done({std::nullopt, "the node is not running", {}}); });
    (void)place_call(peer, {peer.host, peer.port}, type, std::move(payload), frame, deadline, std::move(executor), std::move(done));
  };
  hooks.send = [this](const identity::NodeId& peer, const net::Message& message, sched::FrameType frame, bool best_effort) {
    return _net && !_stopping && _net->send(peer, net::Lane::control, message, frame, best_effort);
  };
  hooks.executor = _io.get_executor();
  hooks.replay_deadline = _config.connect_timeout * 2;
  hooks.warm_on_miss = _config.channel_warm_on_miss;
  _fanout = std::make_shared<net::Fanout>(std::move(hooks));
  // Agreement calls peers as the channels do, by their roster records; a peer not in
  // the active roster is silent for the round.
  const agree::Agreement::Call agreement_call = [this](const identity::NodeId& to, net::MessageType type, net::Bytes payload,
                                                       std::chrono::milliseconds deadline, std::chrono::milliseconds silence, net::Progress moving,
                                                       sched::WorkClass as, std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done) {
    std::optional<NodeRecord> peer;
    for (auto& node : _members.active())
      if (node.id == to) peer = std::move(node);
    if (!peer || !_net || _stopping || _calls_cancelled) {
      asio::post(_io, [done] { done(std::nullopt, agree::Unanswered{"the peer is not reachable now", false, true}); });
      return contract::Cancel([] {});
    }
    // The silence is the client's no-progress watch: idle since the last byte moved, not since the call began. None is
    // told as none, or the lane's own setting would cancel a call its caller lets live to its deadline.
    net::CallWatch watch;
    watch.no_progress = silence;
    watch.moving = std::move(moving);
    const auto handle = place_call(
        *peer, {peer->host, peer->port}, type, std::move(payload), sched::frame_for(as), deadline, _io.get_executor(),
        [done](net::CallOutcome outcome) {
          if (!outcome.reply) return done(std::nullopt, agree::Unanswered{outcome.failure, outcome.too_large});
          if (const auto refusal = net::refusal_of(*outcome.reply)) return done(std::nullopt, agree::refused_by(*refusal));
          done(std::move(outcome.reply->payload), {});
        },
        watch);
    // Weakly: what the caller keeps the cancel in may be what the call's own completion keeps.
    return contract::Cancel([call = std::weak_ptr<net::CallHandle>(handle)] {
      if (const auto live = call.lock()) live->cancel();
    });
  };
  // The slot advert and the genesis advert, through the roster's adverts like any hosted system's.
  const agree::Agreement::Publish advertise = [this](const std::string& key, std::optional<net::Bytes> value) {
    if (!value) {
      _members.clear_advert(key);
      return;
    }
    try {
      _members.set_advert(key, std::move(*value));
    } catch (const std::invalid_argument&) {
      _surface.counter("adverts.refused").fetch_add(1);
      throw;
    }
  };
  const agree::Agreement::Adverts adverts_of = [this](const std::string& key) {
    std::vector<std::pair<identity::NodeId, net::Bytes>> out;
    for (const auto& record : _members.active())
      if (const auto value = record.advert(key)) out.emplace_back(record.id, net::Bytes(value->begin(), value->end()));
    return out;
  };
  // What this node's sessions will not queue, the agreement does not begin to send.
  auto agreement_tuning = _config.agreement_tuning;
  agreement_tuning.max_send_bytes = std::min(agreement_tuning.max_send_bytes, net::largest_outbound(_config.session_limits.outbound));
  _agreement = std::make_unique<agree::Agreement>(
      _io.get_executor(), _identity.id, _identity.durability_epoch,
      agree::Agreement::Table{_config.agreement_slots,
                              _config.agreement_genesis.empty() ? agree::ReplicaSet{} : agree::ReplicaSet::of(_config.agreement_genesis, 0)},
      agreement_call,
      [this](const identity::NodeId& node, const std::string& capability) {
        for (const auto& record : _members.active())
          if (record.id == node) return record.adverts.contains(capability);
        return false;
      },
      _steady, agree::Agreement::Schedule{_config.schedule}, advertise, adverts_of, agreement_tuning,
      // A request naming a table this node does not have, while it has no genesis set: the asker's
      // founding record, fetched and adopted.
      [this](const identity::NodeId& from, uint64_t, std::function<void()> then) {
        if (!_founding) return asio::post(_io, std::move(then));
        _founding->fetch_from(from, std::move(then));
      },
      &_memory, &_suite.hash,
      // Every store a space is served from goes through the served-spaces gate, built below; the roster's before it.
      [this](const std::string& space, std::shared_ptr<agree::AcceptorStore> store) { return _gate ? _gate->wrap(space, std::move(store)) : store; },
      status::ScopedLogger(_log, "agree"));
  agree::Founding::Ports founding;
  founding.executor = _io.get_executor();
  founding.self = _identity.id;
  founding.slots = _config.agreement_slots;
  founding.configured = _config.agreement_genesis;
  founding.call = agreement_call;
  founding.active = [this] {
    std::vector<identity::NodeId> out;
    for (const auto& record : _members.active()) out.push_back(record.id);
    return out;
  };
  founding.publish = advertise;
  founding.adverts = adverts_of;
  // A configured source of fresh ids (a simulation's seed) names founding ids too, so a run replays.
  founding.fresh = [this] {
    if (!_config.fresh_id) return agree::FoundingId::random(_suite.entropy);
    agree::FoundingId out;
    out.bytes = _config.fresh_id().bytes;
    return out;
  };
  founding.adopted = [this](const agree::Genesis& record) {
    _agreement->adopt(agree::ReplicaSet::of(record.set, 0), agree::table_fingerprint(record));
    _members.set_advert(agree::Agreement::table_advert(), membership::u64_advert(agree::table_fingerprint(record)));
  };
  founding.store = std::make_shared<agree::FileFoundingStore>(_files, _config.state_path / "agreement" / "genesis");
  founding.time = _steady;
  founding.schedule = agree::Agreement::Schedule{_config.schedule};
  founding.log = status::ScopedLogger(_log, "found");
  founding.round = _config.agreement_tuning.first_round;
  _founding = std::make_unique<agree::Founding>(std::move(founding));
  if (_config.keep_list) open_chain(agreement_call);
  // The agreed roster (0.16.0, the placement paper, section 1): its space is served on every node, on
  // disk, and advertised so the others take this node's votes and writes in it. Every keep is synced
  // before it is answered, and the id's roster mark before the first (identity::roster_kept): so an
  // empty store under an id never marked has answered nothing and votes at once, and one under a
  // marked id was lost and recovers first (recover_roster). One that holds state votes once it reads
  // back whole.
  {
    agree::FileStoreOptions roster;
    roster.directory = _config.state_path / "agreement" / "roster";
    roster.ready_if_empty = !identity::roster_kept(_config.state_path, _files);
    roster.before_first_keep = [this] { identity::mark_roster_kept(_config.state_path, _files); };
    _roster_store =
        std::make_shared<agree::FileStore>(_io.get_executor(), _files, std::move(roster), status::ScopedLogger(_log, "roster"), placement::roster_space);
    _agreement->serve(placement::roster_space, placement::roster_space, _roster_store);
  }
  // What this node proposes for itself, published so whoever founds the roster writes it (section 4). The weight is
  // the fallback until placement.weight and the measured capacity come (part 4).
  {
    placement::Proposal own;
    const auto self = _members.self();
    own.domain = self.failure_domain.empty() ? self.host : self.failure_domain;
    if (own.domain.size() > placement::max_roster_domain) own.domain.resize(placement::max_roster_domain);
    _roster_registers = std::make_unique<agree::Registers>(*_agreement, placement::roster_space, _steady, agree::TxnClock{}, placement::roster_slot);
    _roster_keeper = std::make_unique<placement::RosterKeeper>(*_agreement, *_roster_registers, placement::roster_space, _identity.id, own, [this] {
      std::vector<placement::RosterKeeper::Candidate> out;
      for (const auto& record : _members.active()) {
        placement::RosterKeeper::Candidate candidate{record.id, std::nullopt, record.adverts.contains(placement::roster_recovering_advert)};
        if (const auto value = record.advert(placement::roster_space)) {
          try {
            candidate.proposal = placement::decode_proposal(*value);
          } catch (const net::DecodeError&) {
          }
        }
        out.push_back(std::move(candidate));
      }
      return out;
    });
    // Always advertised: a peer serves the space only to a node advertising it (the capability check), and a node
    // recovering the store fetches it from them. While it recovers its record also carries the recovering mark, so a
    // founding passes it over ((p1), M2).
    _roster_proposal = placement::encode(own);
    _members.set_advert(placement::roster_space, _roster_proposal);
    if (!_roster_store->ready()) {
      _members.set_advert(placement::roster_recovering_advert, net::Bytes{1});
      contract::Lock lock(_roster_store_mutex);
      _roster_store_why = "the roster space's store was lost under this node's kept id: it recovers from its peers before it votes";
    }
  }
  // The served-spaces gate (part 1): a space votes once it is named in this node's record and the record's sequence is
  // agreed in the roster space; a record older than the agreed sequence is a restore, and every space recovers first.
  {
    placement::ServedGatePorts gate;
    gate.executor = _io.get_executor();
    gate.load = [this] { return identity::load_served_spaces(_config.state_path, _files); };
    gate.store = [this](const identity::ServedSpaces& record) { identity::store_served_spaces(_config.state_path, record, _files); };
    gate.acknowledged = [this](std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(placement::RosterOutcome)> done) {
      _roster_keeper->acknowledged(_identity.id, deadline, std::move(executor), std::move(done));
    };
    gate.acknowledge = [this](uint64_t sequence, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                              std::function<void(placement::RosterOutcome)> done) {
      _roster_keeper->acknowledge(sequence, deadline, std::move(executor), std::move(done));
    };
    gate.recover = [this](const std::string& space, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                          std::function<void(agree::Outcome)> done) {
      try {
        _agreement->recover(space, deadline, executor, {}, std::move(done), agree::RecoverOptions{.alone = _config.agreement_recover_alone});
      } catch (const std::invalid_argument& error) {
        agree::Outcome out;
        out.why = error.what();
        asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
      }
    };
    gate.schedule = [this](std::chrono::milliseconds wait, std::function<void()> task) { return after(wait, std::move(task)); };
    gate.bootstrap = placement::roster_space;
    gate.log = status::ScopedLogger(_log, "served");
    _gate = std::make_unique<placement::ServedGate>(std::move(gate));
  }
  // The node founds the roster where none is, joins it, and moves the roster space onto its set (part 1).
  {
    placement::RosterDriverPorts driver;
    driver.executor = _io.get_executor();
    driver.found = [this](std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(placement::RosterOutcome)> done) {
      _roster_keeper->found(deadline, std::move(executor), std::move(done));
    };
    driver.join = [this](std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(placement::RosterOutcome)> done) {
      _roster_keeper->join(deadline, std::move(executor), std::move(done));
    };
    driver.place = [this](std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(placement::RosterOutcome)> done) {
      _roster_keeper->place(deadline, std::move(executor), std::move(done));
    };
    driver.schedule = [this](std::chrono::milliseconds wait, std::function<void()> task) { return after(wait, std::move(task)); };
    driver.log = status::ScopedLogger(_log, "roster");
    _roster_driver = std::make_unique<placement::RosterDriver>(std::move(driver));
  }
  _agreement->set_notice_ceiling(_config.agreement_notice_ceiling);
  _agreement->set_notice_inline(_config.agreement_notice_inline);
  // Tombstones loaded with the roster fence telemetry before anything runs.
  for (const auto& reset : _members.identity_resets()) _telemetry.apply_identity_reset(reset);
}

Node::~Node() {
  stop();
  _buffers->detach();
}

void Node::start() {
  // A node nobody could connect to is warned of, and refused before anything listens only when
  // the operator asks.
  if (const auto why = reach::impossible_cluster(_config.inbound, _config.bootstrap, _members.all(), _identity.id)) {
    if (_config.refuse_unreachable_cluster) throw std::runtime_error(*why);
    status::ScopedLogger(_log, "node").warn(*why + "; starting anyway");
  }
  if (_started.exchange(true)) return;
  // A record kept from a clean stop still says this node left; it votes again from here.
  _members.clear_advert(membership::leaving_advert);
  // Before everything else, so a startup that never finishes still leaves its
  // windows behind.
  if (_config.observation_interval.count() > 0) {
    _observation_recorder = std::make_unique<status::ObservationRecorder>(
        _observations,
        std::make_shared<status::ObservationLog>(_files, _config.state_path / "observation" / "observations.jsonl", _config.observation_max_bytes, _log),
        _config.version, _config.observation_interval, _config.observation_gauges, _wall, &_threads);
    _observations.event({_wall->unix_ms(), "start", {}, {{"version", _config.version}}});
    _observation_recorder->start();
  }
  _frozen = std::make_shared<const net::RouteTable>(_table);

  if (_config.transport) {
    net::TransportHooks hooks;
    hooks.local = [this] { return _members.self(); };
    hooks.serve = [this](const NodeRecord& peer, sched::FrameType frame, net::Message request, net::Answer& answer) {
      return handle(peer, frame, std::move(request), answer);
    };
    // The transport does not say when its connection began: taken as begun now, so a node that
    // came back with its clock behind is always heard.
    hooks.heard = [this](const NodeRecord& peer) { observe_direct(peer, _steady->now()); };
    hooks.admit = _credentials.admit;
    hooks.routes = _frozen;
    hooks.control_no_progress = _config.control_no_progress;
    hooks.data_no_progress = _config.data_no_progress;
    hooks.answer_progress = _config.session_limits.answer_progress;
    _net = _config.transport(std::move(hooks));
  } else {
    net::ServerOptions server_options;
    server_options.credentials = _credentials;
    server_options.local = [this] { return _members.self(); };
    server_options.max_frame = _config.max_frame;
    server_options.routes = _frozen;
    server_options.limits = _config.limits;
    server_options.memory = &_memory;
    server_options.shares = &_shares;
    server_options.buffers = _buffers;
    server_options.traffic = _traffic;
    server_options.time = _steady;
    server_options.log = _log;
    server_options.threads = &_threads;
    server_options.socket = _config.peer_socket;
    server_options.limits.cpu_report_every = _config.cpu_report_every;
    server_options.limits.thread_cpu = _config.thread_cpu;
    server_options.session_limits = _config.session_limits;
    _server = std::make_unique<net::Server>(
        _io, _config.listen_host, _config.port, server_options,
        [this](const NodeRecord& peer, sched::FrameType frame, net::Message request, net::Answer& answer) {
          return handle(peer, frame, std::move(request), answer);
        },
        [this](const std::shared_ptr<net::Session>& session) {
          if (_client) _client->admit(session);
          note_certificate(session->established());
          observe_direct(session->peer(), session->established().began);
        });

    net::ClientOptions client_options;
    client_options.credentials = _credentials;
    client_options.local = [this] { return _members.self(); };
    client_options.max_frame = _config.max_frame;
    client_options.routes = _frozen;
    client_options.memory = &_memory;
    client_options.shares = &_shares;
    client_options.buffers = _buffers;
    client_options.traffic = _traffic;
    client_options.time = _steady;
    client_options.liveness_time = _config.liveness_time;
    client_options.connect_timeout = _config.connect_timeout;
    client_options.control_no_progress = _config.control_no_progress;
    client_options.data_no_progress = _config.data_no_progress;
    client_options.control_stall_notice = _config.control_stall_notice;
    client_options.data_stall_notice = _config.data_stall_notice;
    client_options.socket = _config.peer_socket;
    client_options.ping_attempts = _config.ping_attempts;
    client_options.ping_attempt_floor = _config.ping_attempt_floor;
    client_options.ping_retry_pause = _config.ping_retry_pause;
    client_options.max_reroutes = _config.max_reroutes;
    client_options.session_limits = _config.session_limits;
    client_options.log = _log;
    client_options.dial_hook = _config.dial_hook;
    client_options.call_fault = _config.call_fault;
    client_options.heartbeat = _config.heartbeat;
    client_options.dead_after = _config.dead_after;
    client_options.alive = [this](const NodeRecord& peer) { observe_direct(peer); };
    client_options.established = [this](const net::Established& session) {
      note_certificate(session);
      observe_direct(session.peer, session.began);
    };
    client_options.inbound.request = [this](std::shared_ptr<const NodeRecord> peer, net::Frame frame, net::Reply reply) {
      _server->scheduler().submit(peer, std::move(frame), std::move(reply));
    };
    client_options.inbound.promoted = [this](const identity::NodeId& peer, uint64_t id, sched::FrameType frame) {
      _server->scheduler().promote(peer, id, frame);
    };
    client_options.inbound.cancelled = [this](const identity::NodeId& peer, uint64_t id) { _server->scheduler().cancel(peer, id); };
    client_options.make_path = [this](const identity::NodeId& peer, net::Lane lane, std::chrono::milliseconds within, std::function<void(std::string)> failed) {
      if (_paths)
        _paths->make_path(peer, lane, within, std::move(failed));
      else
        failed("level 0 is not running");
    };
    _client = std::make_unique<net::Client>(_io, client_options);
    _net = std::make_shared<net::RealTransport>(*_client, *_server);
    reach::PathsConfig paths;
    paths.time = _steady;
    paths.credentials = _credentials;
    paths.threads = &_threads;
    paths.connect_timeout = _config.connect_timeout;
    paths.punch_window = _config.punch_window;
    paths.relay = _config.relay;
    paths.forced_class = _config.path_class;
    paths.upgrade_every = _config.path_upgrade_every;
    paths.max_data_circuits = _config.relay_data_circuits;
    // Chunks that have not come within the liveness window are not coming.
    paths.finish_wait = _config.relay_finish_wait.value_or(_config.dead_after);
    paths.drop_hook = _config.relay_drop_hook;
    paths.full_hook = _config.relay_full_hook;
    paths.lane_wait_hook = _config.lane_wait_hook;
    paths.punch_target_hook = _config.punch_target_hook;
    paths.socket = _config.peer_socket;
    paths.punch_attempt_timeout = _config.punch_attempt_timeout;
    paths.punch_retry_pause = _config.punch_retry_pause;
    paths.punch_attempts = _config.punch_attempts;
    paths.workers = _config.path_workers;
    paths.observers = _config.path_observers;
    _paths = std::make_unique<reach::Paths>(
        _io, paths, *_client, [this] { return _members.self(); }, [this] { return _members.active(); },
        [this](const NodeRecord& peer, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline) {
          return call_wait(peer, {peer.host, peer.port}, type, std::move(payload), deadline);
        });
  }
  if (_config.path_class) _members.set_path_class(*_config.path_class);
  // An inbound-incapable node keeps both lanes dialled to every capable
  // peer: only it can restore its own reachability.
  _net->set_maintained_peers([this] {
    std::vector<NodeRecord> out;
    for (auto& node : _members.active())
      if (node.id != _identity.id && node.inbound_capable()) out.push_back(std::move(node));
    return out;
  });
  // The transport must know a peer that cannot be dialled before its first
  // exchange, not after a refused dial.
  for (const auto& node : _members.all())
    if (node.id != _identity.id) _net->note_peer(node);
  for (const auto& reset : _members.identity_resets()) _net->invalidate_identity_association(reset);

  _dial_back = std::make_unique<reach::DialBackResponder>(
      _config.dial_back_min_interval,
      [this](const net::Endpoint& endpoint, const identity::NodeId& expected) {
        if (!_client) return std::string("this node's transport makes no probes");
        auto done = std::make_shared<std::promise<std::string>>();
        auto future = done->get_future();
        _client->probe(endpoint, expected, _io.get_executor(), [done](std::string error) { done->set_value(std::move(error)); });
        if (future.wait_for(_config.connect_timeout * 2) != std::future_status::ready) return std::string("dial-back probe timed out");
        return future.get();
      },
      _steady, _log);

  _net->listen();
  _bound_port = _net->bound_port();
  const auto self = _members.self();
  if (!self.host.empty() && self.port != _bound_port) _members.set_endpoint(self.host, _bound_port);
  _peer_wait_until = _steady->now() + _config.connectivity.external_ip.peer_wait;
  _connectivity = std::make_unique<reach::PublicConnectivity>(
      _config.connectivity, _identity.id, net::Endpoint{_members.self().host, _bound_port}, _config.gateway,
      _config.external_ip ? _config.external_ip
                          : reach::ExternalIpLookup(
                                [host = _config.connectivity.external_ip.host,
                                 tls = reach::LookupTls{_suite.tls.groups, status::ScopedLogger(_log, "reach"),
                                                        crypto::Relaxation{reach::external_ip_relaxation, "the lookup service's classical (WebPKI) certificate",
                                                                           _config.connectivity.external_ip.refuse_classical},
                                                        nullptr},
                                 &environment = _environment](auto timeout, reach::AddressFamily family) {
                                  // The system's CAs, read at each lookup: one a day at most, and a bundle
                                  // renewed since the start is seen.
                                  auto trusted = tls;
                                  trusted.trust = std::make_shared<const listen::ClientTrust>(environment);
                                  return reach::checkip_external_ip(timeout, family, host, trusted);
                                }),
      _config.self_probe ? _config.self_probe : reach::SelfProbe(reach::tcp_self_probe), _wall, _log,
      [this](std::chrono::milliseconds timeout) { return peer_view(timeout); });
  {
    contract::Lock lock(_refresh_mutex);
    _refreshes_open = true;
  }
  _readiness.close_declarations();
  _readiness.control_plane(true);
  _net->start();
  _workers.start();

  if (_config.schedule) {
    _members.defer_observed_writes([this] { _roster_wanted.store(true); });
    start_founded();
    return schedule_loops();
  }
  contract::Lock loops(_loops_mutex);
  _loops.emplace_back([this](std::stop_token stop) { _threads.loop("cluster-maintenance", stop, [this, stop] { membership_loop(stop); }); });
  _loops.emplace_back([this](std::stop_token stop) { _threads.loop("cluster-telemetry", stop, [this, stop] { telemetry_loop(stop); }); });
  _loops.emplace_back([this](std::stop_token stop) { _threads.loop("cluster-connectivity", stop, [this, stop] { connectivity_loop(stop); }); });
  // Law 1: an io thread learns of a peer and goes on; the disk is this thread's.
  _members.defer_observed_writes([this] {
    _roster_wanted.store(true);
    // As wake_loops: under the wait's mutex, so the wake is never lost.
    {
      std::lock_guard pass(_roster_mutex);
    }
    _roster_wake.notify_all();
  });
  _loops.emplace_back([this](std::stop_token stop) { _threads.loop("cluster-roster", stop, [this, stop] { roster_loop(stop); }); });
  start_founded();
  if (_config.keep_list) serve_operator();
}

// Of a node on threads and of a scheduled one alike.
void Node::start_founded() {
  // The record kept, published and adopted; or one adopted from a holder already advertising it.
  _founding->start();
  start_list();
  // A roster store lost under a kept id recovers before anything here counts on it.
  if (!_roster_store->ready()) recover_roster();
  // The agreed sequence is read once the roster space answers: before the founding, each read fails and is tried again.
  _gate->start();
  // Founded, joined and placed in turn, each tried again until it holds; on a restart each is found done.
  _roster_driver->start();
}

void Node::start_list() {
  if (!_config.keep_list) return;
  _chain_driver->start();
  _joiner->start();
  _silence->start();
  _leaving->start();
  _declaring->start();
  if (_config.found_at_each_start) found_at_start();
}

void Node::found_at_start() {
  _found_act->run(std::chrono::seconds(10), _io.get_executor(), [log = status::ScopedLogger(_log, "list")](const contract::Outcome<cluster::Found>& came) {
    if (!came.ok()) log.error("this node founds at each start, and could not: " + came.message);
  });
}

void Node::open_chain(const agree::Agreement::Call& call) {
  const storage::Path directory = _config.state_path / "cluster";
  _files.make_directories(directory).or_throw();
  _chain_log = std::make_unique<cluster::ChainLog>(_files, directory / "chain", _config.state_path / "list-held");
  identity::NodeId fresh;
  _suite.entropy.fill(fresh.bytes);
  _chain_log->open(fresh).or_throw();
  // 1 is a floor, not this node's number: ChainMember raises it to the seat's, or the last retired one's, as the chain
  // shows (ChainView::incarnation). A node that holds no chain asks under 1 and is shown the number to ask under.
  // Voting needs the seat to show this chain file's own mark, so a node that lost its votes gives none.
  constexpr uint64_t incarnation = 1;
  _chain_member = std::make_unique<cluster::ChainMember>(*_chain_log, *_boot_time, _identity.id, incarnation, _identity.durability_epoch, true);

  const contract::Schedule schedule = [this](std::chrono::milliseconds wait, std::function<void()> task) { return after(wait, std::move(task)); };
  cluster::ChainDriver::Ports driver;
  driver.executor = _io.get_executor();
  driver.self = _identity.id;
  driver.member = _chain_member.get();
  driver.schedule = schedule;
  const cluster::ChainDriver::Call ask = [call](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline,
                                                std::function<void(std::optional<net::Bytes>, std::string)> done) {
    call(to, type, std::move(payload), deadline, deadline, {}, sched::WorkClass::control,
         [done = std::move(done)](std::optional<net::Bytes> reply, const agree::Unanswered& why) { done(std::move(reply), why.why); });
  };
  driver.call = ask;
  driver.random = [this](uint64_t below) {
    std::array<uint8_t, 8> drawn{};
    _suite.entropy.fill(drawn);
    uint64_t value = 0;
    for (const uint8_t byte : drawn) value = value << 8 | byte;
    return below == 0 ? 0 : value % below;
  };
  driver.differs = [log = status::ScopedLogger(_log, "list")](const identity::NodeId& node) {
    log.warn("the list's chain of node " + identity::to_string(node) + " differs from this node's: one of them was put back from a copy, or damaged");
  };
  driver.heard = [this](const identity::NodeId& node) { _silence->heard(node); };
  driver.moved = [this](const std::shared_ptr<const cluster::ChainView>&) { _joiner->moved(); };
  driver.leased = [log = status::ScopedLogger(_log, "list")](bool leased) {
    if (leased)
      log.info("this node has its lease on the cluster's list");
    else
      log.warn("this node has no lease on the cluster's list: it may decide nothing until enough of the list's members answer it");
  };
  driver.round = _config.agreement_tuning.first_round;
  _chain_driver = std::make_unique<cluster::ChainDriver>(std::move(driver));

  cluster::FoundAct::Ports act;
  act.executor = _io.get_executor();
  act.schedule = schedule;
  act.member = _chain_member.get();
  act.driver = _chain_driver.get();
  act.entropy = &_suite.entropy;
  act.stamp = [this] { return _hlc->now(); };
  const std::vector<cluster::SystemFields> systems = cluster::declared(_config.systems);
  const auto self = [id = _identity.id, mark = _chain_log->mark(), systems] {
    return cluster::FoundedChange::First{.node = id, .incarnation = incarnation, .systems = systems, .mark = mark};
  };
  act.self = self;
  act.settings = [this] {
    cluster::Settings settings;
    settings.heartbeat = _config.heartbeat;
    settings.dead_after = _config.dead_after;
    // Long enough for a host to place its hold first.
    settings.notice = _config.dead_after;
    settings.automatic_retire = true;
    cluster::set_fence_defaults(settings);
    if (settings.heartbeat < _config.heartbeat) {
      status::ScopedLogger(_log, "list")
          .info("a founding here has the list's members ask one another every " + std::to_string(settings.heartbeat.count()) +
                " ms, a quarter of its fence time, where cluster.heartbeat_ms is " + std::to_string(_config.heartbeat.count()));
    }
    return settings;
  };
  act.joining = [this] { return _joiner->asked().has_value(); };
  // What this node keeps of an earlier version's agreement. A space is named in the served-spaces record before this node
  // first votes in it, and an id is never on disk without that record unless an older build drew it. With a configured set
  // the roster is founded in it as the node starts. Hosts' other stores are named once they are bound (the design, 4.8).
  const auto stores = [this] {
    std::vector<std::string> out;
    if (const auto old = _founding->record()) out.push_back("the agreement founded as " + identity::to_string(old->id));
    if (!_config.agreement_genesis.empty()) out.push_back("the agreement of the configured set");
    const auto served = identity::load_served_spaces(_config.state_path, _files);
    if (!served) out.push_back("a node id of an earlier version");
    if (served)
      for (const std::string& space : served->spaces) out.push_back("the agreed space " + space);
    return out;
  };
  act.stores = stores;
  const auto peers = [this] {
    std::vector<identity::NodeId> out;
    for (const auto& record : _members.active())
      if (record.id != _identity.id) out.push_back(record.id);
    return out;
  };
  act.peers = peers;
  _found_act = std::make_unique<cluster::FoundAct>(std::move(act));

  cluster::JoinDesk::Ports desk;
  desk.executor = _io.get_executor();
  desk.self = _identity.id;
  desk.member = _chain_member.get();
  desk.driver = _chain_driver.get();
  desk.stamp = [this] { return _hlc->now(); };
  _join_desk = std::make_unique<cluster::JoinDesk>(std::move(desk));

  cluster::Joiner::Ports joiner;
  joiner.executor = _io.get_executor();
  joiner.schedule = schedule;
  joiner.member = _chain_member.get();
  joiner.driver = _chain_driver.get();
  joiner.files = &_files;
  joiner.file = directory / "joining";
  joiner.call = ask;
  joiner.self = self;
  joiner.peers = peers;
  joiner.older = stores;
  joiner.lost = _chain_log->lost();
  joiner.held_up = [log = status::ScopedLogger(_log, "list")](const std::string& why) { log.warn(why); };
  joiner.every = _config.heartbeat;
  _joiner = std::make_unique<cluster::Joiner>(std::move(joiner));

  cluster::JoinAct::Ports join;
  join.executor = _io.get_executor();
  join.schedule = schedule;
  join.member = _chain_member.get();
  join.driver = _chain_driver.get();
  join.joiner = _joiner.get();
  join.self = _identity.id;
  join.find = [this](const std::string& address) -> std::optional<identity::NodeId> {
    for (const auto& record : _members.active())
      if (record.id != _identity.id && record.host + ":" + std::to_string(record.port) == address) return record.id;
    return std::nullopt;
  };
  join.stores = stores;
  join.every = _config.heartbeat;
  _join_act = std::make_unique<cluster::JoinAct>(std::move(join));

  cluster::SilenceWatch::Ports silence;
  silence.executor = _io.get_executor();
  silence.self = _identity.id;
  silence.time = _steady;
  silence.member = _chain_member.get();
  silence.driver = _chain_driver.get();
  silence.schedule = schedule;
  silence.call = ask;
  silence.stamp = [this] { return _hlc->now(); };
  silence.every = _config.heartbeat;
  silence.round = _config.agreement_tuning.first_round;
  _silence = std::make_unique<cluster::SilenceWatch>(std::move(silence));

  cluster::Leaving::Ports leaving;
  leaving.executor = _io.get_executor();
  leaving.self = _identity.id;
  leaving.member = _chain_member.get();
  leaving.driver = _chain_driver.get();
  leaving.schedule = schedule;
  leaving.call = ask;
  leaving.stamp = [this] { return _hlc->now(); };
  // True by fact, not a stub: no set is formed over the list before step 5 (formations), so this node can sit in no open
  // formation. Step 5 replaces it with the formations' own answer; the plan's step 5 names it.
  leaving.free = [] { return true; };
  leaving.stood_down = [log = status::ScopedLogger(_log, "list")] {
    log.info("this node is retired from the list, and those that stay hold that: it may stop");
  };
  leaving.every = _config.heartbeat;
  leaving.round = _config.agreement_tuning.first_round;
  _leaving = std::make_unique<cluster::Leaving>(std::move(leaving));

  cluster::Declaring::Ports declaring;
  declaring.executor = _io.get_executor();
  declaring.self = _identity.id;
  declaring.member = _chain_member.get();
  declaring.driver = _chain_driver.get();
  declaring.schedule = schedule;
  declaring.stamp = [this] { return _hlc->now(); };
  declaring.systems = systems;
  declaring.every = _config.heartbeat;
  _declaring = std::make_unique<cluster::Declaring>(std::move(declaring));
  open_operator_desk();
}

void Node::open_operator_desk() {
  // The operator is whoever can read the node's key: the custody's, or without custody one made here for this alone.
  cluster::OperatorDesk::Ports desk;
  if (_custody) {
    desk.public_key = _custody->public_key();
    desk.sign = [&custody = *_custody](std::span<const uint8_t> message) { return custody.sign(message); };
  } else {
    cluster::OperatorKey key = cluster::operator_key(_files, _config.state_path, _suite, true);
    desk.public_key = std::move(key.public_key);
    desk.sign = std::move(key.sign);
  }
  desk.schedule = [this](std::chrono::milliseconds wait, std::function<void()> task) { return after(wait, std::move(task)); };
  desk.time = _steady;
  desk.entropy = &_suite.entropy;
  desk.mac = &_suite.mac;
  desk.verifier = &_suite.verifier;
  desk.node = _identity.id;
  _operator_desk = std::make_unique<cluster::OperatorDesk>(std::move(desk));

  cluster::OperatorAct found_here;
  found_here.name = cluster::acts::found_here;
  found_here.about = "Makes this node a cluster of one.";
  found_here.run = [this](const cluster::Bytes&, contract::Deadline deadline, contract::Done<contract::Outcome<cluster::Bytes>> done) {
    // A little less than was given, so that the act says how it ended before the desk says that the time is up.
    _found_act->run(deadline - deadline / 10, _io.get_executor(), [done = std::move(done)](const contract::Outcome<cluster::Found>& came) {
      done({.fault = came.fault, .message = came.message, .value = cluster::encode_found(came.value)});
    });
  };
  cluster::OperatorAct join;
  join.name = cluster::acts::join;
  join.about = "Joins the founding of the member at an address.";
  join.run = [this](const cluster::Bytes& request, contract::Deadline deadline, contract::Done<contract::Outcome<cluster::Bytes>> done) {
    cluster::JoinTerms terms = cluster::decode_join_terms(request);
    if (terms.leave_first)
      return done(contract::Outcome<cluster::Bytes>::failure(contract::Fault::refused, "this version does not leave one founding for another"));
    _join_act->run(std::move(terms.address), deadline - deadline / 10, _io.get_executor(),
                   [done = std::move(done)](const contract::Outcome<cluster::Found>& came) {
                     done({.fault = came.fault, .message = came.message, .value = cluster::encode_found(came.value)});
                   });
  };
  _operator_acts = _operator_desk->add({}, {std::move(found_here), std::move(join)}, _io.get_executor());
}

void Node::serve_operator() {
  listen::ListenerConfig config;
  config.name = "operator";
  config.host = "127.0.0.1";
  _operator_listener = std::make_unique<listen::StreamListener>(_io, std::move(config), _steady);
  http::Router router;
  cluster::add_operator_route(router, *_operator_desk, _io.get_executor());
  http::ServerOptions options;
  options.time = _steady;
  _operator_server = std::make_unique<http::Server>(_io.get_executor(), std::move(options), std::move(router), nullptr, status::ScopedLogger(_log, "operator"));
  _operator_server->serve(*_operator_listener);
  cluster::write_operator_port(_files, _config.state_path, _operator_listener->port());
}

void Node::cancel_outbound_calls() {
  if (!_started || _calls_cancelled.exchange(true)) return;
  if (_net) _net->stop_calling();
}

size_t Node::release_stalled_calls(const std::optional<identity::NodeId>& peer) { return _net ? _net->release_stalled(peer) : 0; }

size_t Node::stalled_calls() const { return _net ? _net->stalled() : 0; }

void Node::close_route(const identity::NodeId& peer, net::Lane lane, const std::string& why) {
  if (_net) _net->close_route(peer, lane, why);
}

void Node::request_stop() {
  {
    contract::Lock lock(_loops_mutex);
    if (!_loops.empty() && !_said_stopping.exchange(true)) status::ScopedLogger(_log, "node").debug("shutdown: node maintenance request_stop");
    for (auto& loop : _loops) loop.request_stop();
  }
  _wake.notify_all();
}

// The order below is TODO/node-stop-order.md's, with each member's step in dannan/node_stop_order.h: a member added to
// Node gets its row there, or node_stop_order_test fails.
void Node::stop() {
  if (!_started || _stop_called.exchange(true)) return;
  // First, while everything still runs: the vote given up and said (partition step 5).
  say_leaving();
  _stopping = true;
  // No operator's act starts from here.
  if (_operator_acts) _operator_acts();
  // No act's step begins, and no answer is signed, after here (the stop order's row 7): both reach this node.
  if (_operator_desk) {
    status::ScopedLogger log(_log, "node");
    if (_operator_desk->stop([&] { log.info("operator desk: stopping, waiting for the step under way"); }) == contract::StepGate::Stopped::inside)
      log.error("operator desk: stopped from inside its own step, which goes on after the stop");
  }
  if (_operator_server) _operator_server->stop();
  if (_operator_listener) _operator_listener->stop();
  // A founding act in flight ends, unfounded; nothing more is answered, and no step of the founding reaches this node
  // after here (the stop order's row 8).
  {
    status::ScopedLogger log(_log, "node");
    if (_founding->stop([&] { log.info("founding: stopping, waiting for the step under way"); }) == contract::StepGate::Stopped::inside)
      log.error("founding: stopped from inside its own step, which goes on after the stop");
  }
  if (_config.keep_list) {
    _declaring->stop();
    _leaving->stop();
    _silence->stop();
    _joiner->stop();
    _chain_driver->stop();
  }
  // The operator's found and join acts: none begun reaches this node's ports after here (the stop order's row 6).
  {
    status::ScopedLogger log(_log, "node");
    const auto stop_act = [&log](const char* name, auto& act) {
      if (!act) return;
      if (act->stop([&] { log.info(std::string(name) + ": stopping, waiting for the step under way"); }) == contract::StepGate::Stopped::inside)
        log.error(std::string(name) + ": stopped from inside its own step, which goes on after the stop");
    };
    stop_act("found act", _found_act);
    stop_act("join act", _join_act);
  }
  // The roster driver this node built ends, a step under way waited for, then the served-spaces gate, then the keeper
  // both call: none runs on what the node frees after (hosted CI on 106bacc7 freed the first and last under a step).
  if (_roster_driver) _roster_driver->stop();
  if (_gate) _gate->stop();
  if (_roster_keeper) _roster_keeper->stop();
  // The fanout's replay steps call hooks that reach this node: none runs after here (the stop order's row 5).
  if (_fanout) {
    status::ScopedLogger log(_log, "node");
    if (_fanout->stop([&] { log.info("fanout: stopping, waiting for the step under way"); }) == contract::StepGate::Stopped::inside)
      log.error("fanout: stopped from inside its own step, which goes on after the stop");
  }
  // The agreement next, its callers stopped (the stop order's step 4): from here it reaches the node through no port,
  // a port call under way waited for. It waits for no call on the network: those end at the transport's cancel below.
  _agreement->stop();
  // No scheduled step starts from here, and no wait after() began reads the clock again.
  _scheduled->store(false);
  gate_of(_scheduled).end_waits();
  request_stop();
  // The transport goes first: a loop waiting on a call is released by it.
  if (_net) _net->stop_serving();
  cancel_outbound_calls();
  // After the calls: a task waiting on one is released, and what is queued is told it stopped.
  _workers.stop();
  if (_paths) _paths->stop();
  // A scheduled step already under way has ended before anything it uses goes: waited for once
  // what it might wait on has been released.
  gate_of(_scheduled).close([this] { status::ScopedLogger(_log, "node").info("stopping: waiting for a step on the node's time already under way"); });
  std::vector<std::jthread> loops;
  {
    contract::Lock lock(_loops_mutex);
    loops.swap(_loops);
  }
  for (auto& loop : loops)
    if (loop.joinable()) loop.join();
  // A clean stop leaves the last state on disk, and any later observation writes for itself.
  flush_counters();
  _members.defer_observed_writes({});
  try {
    _members.flush();
  } catch (const std::exception& error) {
    status::ScopedLogger(_log, "node").warn(std::string("known-node roster not written at stop: ") + error.what());
  }
  std::deque<ConnectivityRefresh> unserved;
  {
    contract::Lock lock(_refresh_mutex);
    _refreshes_open = false;
    unserved.swap(_refreshes);
  }
  for (auto& refresh : unserved) asio::post(refresh.executor, [done = std::move(refresh.done)] { done(std::nullopt); });
  _readiness.control_plane(false);
  // Last: the mapping this node made.
  _connectivity.reset();
  _observation_recorder.reset();
}

void Node::say_leaving() {
  if (_config.leave_notice <= std::chrono::milliseconds::zero()) return;
  status::ScopedLogger(_log, "node").info("stopping: this node gives up its vote and tells its peers");
  // Placed first, so a record with no room is said here and not thrown out of the stop.
  if (!own_advert(membership::leaving_advert, net::Bytes{1})) return;
  auto said = std::make_shared<std::promise<membership::Pushed>>();
  auto future = said->get_future();
  push_advert(membership::leaving_advert, net::Bytes{1}, _config.leave_notice, std::nullopt, _io.get_executor(),
              [said](membership::Pushed pushed) { said->set_value(std::move(pushed)); });
  topology_changed(true);
  // A stop that cannot say so in time leaves this node silent to the peers not told, which is safe:
  // they count it until they hear otherwise.
  if (future.wait_for(_config.leave_notice) != std::future_status::ready)
    return status::ScopedLogger(_log, "node").info("stopping before every peer answered that it heard this node leave");
  for (const auto& [peer, why] : future.get().missed)
    status::ScopedLogger(_log, "node").info("stopping: peer=" + to_string(peer).substr(0, 12) + " did not hear this node leave: " + why);
}

void Node::refresh_public_connectivity(bool probe, bool force_probe, asio::any_io_executor executor,
                                       std::function<void(std::optional<reach::PublicConnectivityStatus>)> done) {
  {
    contract::Lock lock(_refresh_mutex);
    if (!_refreshes_open) {
      asio::post(executor, [done = std::move(done)] { done(std::nullopt); });
      return;
    }
    _refreshes.push_back({probe, force_probe, std::move(executor), std::move(done)});
  }
  wake_loops();
}

void Node::wake_loops() {
  // A waiter tests its condition under _wait_mutex and then blocks; taking it
  // here means the change is seen either by that test or by the wake, never
  // lost between them.
  {
    std::lock_guard pass(_wait_mutex);
  }
  _wake.notify_all();
}

void Node::advertise(const reach::PublicConnectivityStatus& status) {
  const auto before = _members.self();
  if (!status.advertised.host.empty() && status.advertised.port && (status.advertised.host != before.host || status.advertised.port != before.port)) {
    _members.set_endpoint(status.advertised.host, status.advertised.port);
    status::ScopedLogger(_log, "node")
        .info("node advertised endpoint changed from=" + before.host + ":" + std::to_string(before.port) + " to=" + status.advertised.host + ":" +
              std::to_string(status.advertised.port) + " source=" + status.advertised_source);
  }
}

void Node::serve_refreshes() {
  while (true) {
    ConnectivityRefresh refresh;
    {
      contract::Lock lock(_refresh_mutex);
      if (_refreshes.empty()) return;
      refresh = std::move(_refreshes.front());
      _refreshes.pop_front();
    }
    auto status = _connectivity->refresh(refresh.probe, refresh.force_probe);
    advertise(status);
    asio::post(refresh.executor, [done = std::move(refresh.done), status = std::move(status)] { done(status); });
  }
}

std::optional<reach::PublicConnectivityStatus> Node::connectivity() const {
  if (!_connectivity) return std::nullopt;
  return _connectivity->status();
}

std::optional<net::ClientStats> Node::client_stats() const {
  if (!_net) return std::nullopt;
  return _net->stats();
}

std::optional<net::WorkStats> Node::work_stats() const {
  if (!_net) return std::nullopt;
  return _net->work_stats();
}

status::TrafficTotals Node::traffic() const {
  status::TrafficTotals out;
  for (size_t i = 0; i < out.in_bytes.size(); ++i) {
    out.in_bytes[i] = _traffic->in_bytes[i].load(std::memory_order_relaxed);
    out.out_bytes[i] = _traffic->out_bytes[i].load(std::memory_order_relaxed);
  }
  out.retire_lingers_cut = _traffic->retire_lingers_cut.load(std::memory_order_relaxed);
  out.wire_mismatches = _traffic->wire_mismatches.load(std::memory_order_relaxed);
  out.handshakes_closed = _traffic->handshakes_closed.load(std::memory_order_relaxed);
  return out;
}

void Node::signal_telemetry() {
  _telemetry_demand.fetch_add(1, std::memory_order_release);
  wake_loops();
}

net::Handled Node::handle(const NodeRecord& peer, sched::FrameType frame, net::Message request, net::Answer& answer) {
  namespace m = net::message;
  const auto type = request.type;
  _activity.note(frame, request.payload.size());
  if (type == m::ping) return net::Handled::processed();
  if (type == m::clock_probe) {
    try {
      const auto sent = membership::decode_probe(request.payload);
      return net::Handled::processed({m::clock_probe_reply, membership::encode_answer({sent, _wall->unix_ms()}), {}});
    } catch (const net::DecodeError& error) {
      return net::Handled::failed(400, "invalid_request", error.what());
    }
  }
  if (type == m::members) {
    // A pushed record (Nodes::advertise with a deadline): the sender's own, merged before
    // the answer, so the roster sent back shows whether it was taken. Empty: the plain
    // exchange, as every older node sends it.
    if (!request.payload.empty()) {
      try {
        net::Reader reader(request.payload);
        if (reader.u32() != 1) throw net::DecodeError("a pushed record is one record");
        auto pushed = membership::decode(reader, _config.roster_limits.records);
        reader.finish();
        if (pushed.id != peer.id) return net::Handled::failed(403, "not_permitted", "a pushed record is the sender's own");
        observe_direct(pushed);
      } catch (const net::DecodeError& error) {
        return net::Handled::failed(400, "invalid_request", error.what());
      }
    }
    const auto nodes = _members.all();
    net::Writer writer;
    writer.u32(static_cast<uint32_t>(nodes.size()));
    for (const auto& node : nodes) membership::encode(writer, node);
    return net::Handled::processed({m::members_reply, writer.take(), {}});
  }
  if (type == m::telemetry) {
    if (!request.payload.empty()) {
      try {
        for (auto& record : status::decode_telemetry_set(request.payload)) _telemetry.observe(std::move(record));
      } catch (const net::DecodeError&) {
        // A single record, sent as a request.
        _telemetry.observe(status::decode_telemetry(request.payload), true);
      }
    }
    const auto ttl = std::max(_config.dead_after * 2, _config.telemetry_min_ttl);
    return net::Handled::processed({m::telemetry_reply, status::encode_telemetry_set(_telemetry.recent(ttl, _config.telemetry_gossip_records)), {}});
  }
  if (type == m::revocations) {
    if (!_revocations) return net::Handled::failed(501, "no_certificates", "this node holds no certificates");
    try {
      (void)apply_revocations(identity::decode_revocations(request.payload));
    } catch (const net::DecodeError& error) {
      return net::Handled::failed(400, "invalid_request", error.what());
    }
    return net::Handled::processed({m::revocations_reply, identity::encode_revocations(_revocations->all()), {}});
  }
  if (type == m::identity_resets) {
    if (!request.payload.empty())
      for (const auto& reset : membership::decode_identity_resets(request.payload)) apply_identity_reset(reset);
    return net::Handled::processed({m::identity_resets_reply, membership::encode_identity_resets(_members.identity_resets()), {}});
  }
  if (type == m::dial_request) return _client ? _client->handle_dial_request(peer, request) : net::Handled::unrecognised();
  // Level 0's own types: a node on the harness's transport has no paths to make.
  if (!_paths && (type == m::punch_request || type == m::punch_go || type == m::relay_open || type == m::relay_offer || type == m::relay_data ||
                  type == m::relay_close || type == m::relay_credit))
    return net::Handled::unrecognised();
  if (type == m::punch_request) return _paths->punch_request(peer, request);
  if (type == m::punch_go) return _paths->punch_go(peer, request);
  if (type == m::relay_open) return _paths->relay_open(peer, request);
  if (type == m::relay_offer) return _paths->relay_offer(peer, request);
  if (type == m::relay_data) return _paths->relay_data(peer, request);
  if (type == m::relay_close) return _paths->relay_close(peer, request);
  if (type == m::relay_credit) return _paths->relay_credit(peer, request);
  if (type == m::channel_publish) return _fanout->on_publish(peer, request);
  if (type == m::channel_replay) return _fanout->on_replay(peer, request);
  if (type == m::channel_bulk) return _fanout->on_bulk(peer, request);
  if (type == m::dial_back) return _dial_back->answer(peer.id, request.payload);
  if (type == m::agree_prepare || type == m::agree_accept || type == m::agree_purge || type == m::agree_settle || type == m::agree_fetch ||
      type == m::agree_notice || type == m::agree_names || type == m::agree_seed || type == m::agree_forward || type == m::agree_step ||
      type == m::agree_list || type == m::agree_prefix) {
    // Answered later, once the hosted system's store has kept what the rules changed;
    // the peer is the session's, so who sent it is proven.
    auto later = std::make_shared<net::Answer>(std::move(answer));
    const auto give = [later](net::Message reply) { (*later)(std::move(reply)); };
    if (auto now = _agreement->serve_request(peer.id, request, give, later->progress())) give(std::move(*now));
    return net::Handled::deferred();
  }
  if (type == m::found_prepare || type == m::found_accept || type == m::found_fetch) {
    auto later = std::make_shared<net::Answer>(std::move(answer));
    _founding->serve(peer.id, request, [later](net::Message reply) { (*later)(std::move(reply)); });
    return net::Handled::deferred();
  }
  if (!_config.keep_list && (type == m::chain_silence || type == m::chain_step || type == m::chain_question || type == m::chain_join))
    return answer(net::error_reply(409, "no_list", "this node keeps no list (cluster.list is off)")), net::Handled::deferred();
  if (type == m::chain_silence) {
    auto payload = _silence->serve(request.payload);
    if (!payload)
      return answer(net::error_reply(400, "bad_request", "a question of the list's that this node does not read, or it is stopping")), net::Handled::deferred();
    net::Message out;
    out.type = m::chain_silence_reply;
    out.payload = std::move(*payload);
    answer(std::move(out));
    return net::Handled::deferred();
  }
  if (type == m::chain_step || type == m::chain_question || type == m::chain_join) {
    auto later = std::make_shared<net::Answer>(std::move(answer));
    const net::MessageType reply = type == m::chain_step ? m::chain_step_reply : type == m::chain_question ? m::chain_question_reply : m::chain_join_reply;
    auto give = [later, reply](std::optional<net::Bytes> payload) {
      if (!payload) return (*later)(net::error_reply(400, "bad_request", "a message of the list's chain that this node does not read, or it is stopping"));
      net::Message out;
      out.type = reply;
      out.payload = std::move(*payload);
      (*later)(std::move(out));
    };
    if (type == m::chain_join)
      _join_desk->serve(peer.id, request.payload, std::move(give));
    else
      _chain_driver->serve(peer.id, type, std::move(request.payload), std::move(give));
    return net::Handled::deferred();
  }
  // Held shared across the call: unbind waits for it.
  contract::ReadLock lock(_handlers_mutex);
  const auto handler = _handlers.find(type);
  if (handler == _handlers.end() || !handler->second) return net::Handled::unrecognised();
  return handler->second(peer, frame, std::move(request), answer);
}

const char* roster_change_name(RosterChange::Kind kind) noexcept {
  switch (kind) {
    case RosterChange::Kind::joined:
      return "joined";
    case RosterChange::Kind::left:
      return "left";
    case RosterChange::Kind::changed:
      return "changed";
  }
  return "unknown";
}

void Node::topology_changed(bool quiet) {
  std::vector<RosterChange> changes;
  bool membership = false;
  {
    contract::Lock lock(_watch_mutex);
    std::map<identity::NodeId, NodeRecord> now;
    std::map<identity::NodeId, uint64_t> arrivals;
    for (auto& [node, arrival] : _members.arrived()) {
      if (node.id == _identity.id) continue;
      arrivals.emplace(node.id, arrival);
      now.emplace(node.id, std::move(node));
    }
    std::vector<identity::NodeId> returned;
    for (const auto& [id, node] : now) {
      const auto before = _told.find(id);
      if (before == _told.end()) {
        changes.push_back({RosterChange::Kind::joined, node});
        membership = true;
      } else if (_told_arrivals.at(id) != arrivals.at(id)) {
        // Silent past dead_after and heard again since the last reading: told as both, in order.
        changes.push_back({RosterChange::Kind::left, before->second});
        changes.push_back({RosterChange::Kind::joined, node});
        returned.push_back(id);
        membership = true;
      } else if (shape_changed(before->second, node)) {
        changes.push_back({RosterChange::Kind::changed, node});
        membership = membership || place_changed(before->second, node);
      }
    }
    for (const auto& [id, node] : _told)
      if (!now.contains(id)) {
        changes.push_back({RosterChange::Kind::left, node});
        membership = true;
      }
    std::vector<identity::NodeId> joined;
    for (const auto& change : changes)
      if (change.kind == RosterChange::Kind::joined) joined.push_back(change.node.id);
    _told = std::move(now);
    _told_arrivals = std::move(arrivals);
    tell_adverts_locked(returned);
    for (const auto& [_, watcher] : _watchers)
      for (const auto& change : changes) asio::post(watcher.executor, [handler = watcher.handler, change] { handler(change); });
    // A join adds to the agreed roster in memory, and gives a stood-down member its vote back; then
    // each known record's own word on its vote, the newest kept by membership (the partition
    // design, 2026-12-08). The roster loop writes them.
    bool roster_changed = _agreed.join(joined);
    for (const auto& node : _members.all())
      if (node.id != _identity.id) roster_changed = _agreed.set_leaving(node.id, dannan::membership::leaving_of(node)) || roster_changed;
    if (roster_changed) {
      _roster_wanted.store(true);
      _roster_wake.notify_all();
    }
    auto side = partition_locked();
    side.unix_ms = 0;
    auto told = _told_partition;
    if (told) told->unix_ms = 0;
    if (!told || *told != side) {
      const auto now_side = partition_locked();
      _told_partition = now_side;
      for (const auto& [_, watcher] : _partition_watchers) asio::post(watcher.executor, [handler = watcher.handler, now_side] { handler(now_side); });
    }
  }
  // A peer's genesis advert may have come: a node with no record adopts it.
  if (_founding && !changes.empty()) _founding->heard();
  if (!quiet || !changes.empty()) _events.notify(status::NodeEvents::topology);
  if (membership) _events.notify(status::NodeEvents::membership);
}

void Node::tell_adverts_locked(const std::vector<identity::NodeId>& returned) {
  if (_advert_watchers.empty()) return;
  const auto now = _steady->now();
  for (auto& [watch_id, watcher] : _advert_watchers) {
    for (const auto& id : returned) {
      if (!watcher.told.erase(id)) continue;
      watcher.last.erase(id);
      asio::post(watcher.executor, [handler = watcher.handler, change = AdvertChange{id, std::nullopt}] { handler(change); });
    }
    // Every peer with a value now or one told before.
    std::map<identity::NodeId, std::optional<net::Bytes>> current;
    for (const auto& [id, node] : _told)
      if (const auto value = node.advert(watcher.key)) current[id] = net::Bytes(value->begin(), value->end());
    for (const auto& [id, _] : watcher.told) current.try_emplace(id, std::nullopt);
    for (auto& [id, value] : current) {
      const auto before = watcher.told.find(id);
      const bool same = before == watcher.told.end() ? !value : value && *value == before->second;
      if (same) continue;
      // A value inside the period waits; a withdrawal or a leave never does, so
      // no rejoin inside the period can hide it.
      if (const auto last = watcher.last.find(id); value && last != watcher.last.end() && now - last->second < watcher.every) continue;
      if (value) {
        watcher.told[id] = *value;
        watcher.last[id] = now;
      } else {
        watcher.told.erase(id);
        watcher.last.erase(id);
      }
      asio::post(watcher.executor, [handler = watcher.handler, change = AdvertChange{id, std::move(value)}] { handler(change); });
    }
  }
}

membership::Partition Node::partition_locked() const {
  std::set<identity::NodeId> active{_identity.id};
  for (const auto& [id, _] : _told) active.insert(id);
  std::set<identity::NodeId> members, voting;
  for (const auto& [id, vote] : _agreed.votes()) {
    members.insert(members.end(), id);
    if (vote == membership::Vote::voting) voting.insert(voting.end(), id);
  }
  // This node's drain is its vote given up, read here at once, before its record says so.
  if (_readiness.draining() || _stop_called) voting.erase(_identity.id);
  // A member silent past the caller's timeout votes no more until it is seen (step 6).
  if (_config.silent_vote_timeout) {
    const auto now = _steady->now();
    std::erase_if(voting, [&](const identity::NodeId& id) {
      const auto since = id == _identity.id ? std::nullopt : _members.absent_since(id);
      return since && now - *since > *_config.silent_vote_timeout;
    });
  }
  return membership::read_partition(_identity.id, members, voting, active, _wall->unix_ms());
}

std::map<identity::NodeId, membership::Vote> Node::votes() const {
  auto out = _agreed.votes();
  contract::Lock lock(_watch_mutex);
  // This node's own vote is not kept in the roster: its drain is read here, as partition_locked() reads it.
  if (_readiness.draining() || _stop_called) {
    const auto self = out.find(_identity.id);
    if (self != out.end()) self->second = membership::Vote::leaving;
  }
  return out;
}

void Node::note_certificate(const net::Established& session) {
  if (!session.peer_certificate) return;
  contract::Lock lock(_certificates_mutex);
  _peer_certificates.insert_or_assign(session.peer.id, *session.peer_certificate);
}

std::optional<identity::Certificate> Node::peer_certificate(const identity::NodeId& node) const {
  std::optional<identity::Certificate> out;
  {
    contract::Lock lock(_certificates_mutex);
    if (const auto found = _peer_certificates.find(node); found != _peer_certificates.end()) out = found->second;
  }
  if (out && _revocations && _revocations->revoked(*out)) return std::nullopt;
  return out;
}

void Node::observe_direct(const NodeRecord& peer, std::optional<contract::TimePoint> began) {
  const auto before = _members.active();
  const auto previous = std::find_if(before.begin(), before.end(), [&](const NodeRecord& n) { return n.id == peer.id; });
  const bool met = previous == before.end();
  const bool changed = met || shape_changed(*previous, peer);
  _members.observe(peer, true, began);
  if (_net && peer.id != _identity.id) _net->note_peer(peer);
  if (changed) topology_changed();
  signal_telemetry();
  // A peer met for the first time is given this node's record as it is now: the copy it holds
  // came with the handshake or a third node's gossip, and may predate an advert set meanwhile,
  // which a push made before the peer was known never reached (Lir's finding on 0.9.1).
  if (met && peer.id != _identity.id) push_record_to(peer);
}

void Node::push_record_to(const NodeRecord& peer) {
  if (!_net || _stopping || _calls_cancelled || peer.host.empty() || !peer.port) return;
  net::Writer writer;
  writer.u32(1);
  membership::encode(writer, _members.self());
  (void)place_call(peer, {peer.host, peer.port}, net::message::members, writer.take(), sched::FrameType::control, _config.exchange_budget, _io.get_executor(),
                   [](net::CallOutcome) {});
}

void Node::push_advert(const std::string& key, std::optional<net::Bytes> value, std::chrono::milliseconds deadline, std::optional<net::PeerBound> bound,
                       asio::any_io_executor executor, std::function<void(membership::Pushed)> done) {
  if (value)
    _members.set_advert(key, std::move(*value));
  else
    _members.clear_advert(key);
  const auto self = _members.self();
  net::Writer writer;
  writer.u32(1);
  membership::encode(writer, self);
  const auto payload = writer.take();
  std::vector<NodeRecord> peers;
  for (auto& node : _members.active())
    if (node.id != self.id) peers.push_back(std::move(node));
  if (peers.empty()) return asio::post(executor, [done = std::move(done)] { done({}); });

  struct Gathered {
    std::mutex mutex;
    membership::Pushed out;
    size_t left = 0;
    // Peers settled: answered, or past their bound and so slow; a late answer is not counted.
    std::set<identity::NodeId> settled;
    std::function<void(membership::Pushed)> done;
  };
  auto gathered = std::make_shared<Gathered>();
  gathered->left = peers.size();
  gathered->done = std::move(done);
  // A peer past its own bound is slow: the call is not waited for, and still goes (item 8).
  if (bound) {
    for (const auto& peer : peers) {
      const auto latency = _net ? _net->peer_latency(peer.id) : std::nullopt;
      const auto wait = bound->for_peer(latency, deadline);
      (void)contract::TimeWait::start(executor, *_steady, _steady->now() + wait, [gathered, id = peer.id] {
        bool last = false;
        {
          std::lock_guard lock(gathered->mutex);
          if (!gathered->settled.insert(id).second) return;
          gathered->out.slow.push_back(id);
          last = --gathered->left == 0;
        }
        if (last) gathered->done(std::move(gathered->out));
      });
    }
  }
  const auto answered = [gathered, self, limits = _config.roster_limits.records](const identity::NodeId& peer, net::CallOutcome outcome) {
    // Held: the roster the peer sent back, after merging, carries this node's record as
    // pushed or newer. Anything else, an older peer that ignored the push included, missed.
    std::optional<std::string> why;
    if (!outcome.reply) {
      why = outcome.failure.empty() ? "no answer" : outcome.failure;
    } else if (outcome.reply->type != net::message::members_reply) {
      why = "the peer refused the push";
    } else {
      try {
        net::Reader reader(outcome.reply->payload);
        const auto count = reader.u32();
        std::optional<NodeRecord> mine;
        for (uint32_t i = 0; i < count && i < 100000; ++i) {
          auto record = membership::decode(reader, limits);
          if (record.id == self.id) mine = std::move(record);
        }
        if (!mine)
          why = "the peer does not list this node";
        else if (!(*mine == self) && !(mine->seen_unix_ms > self.seen_unix_ms))
          why = "the peer holds an older record of this node";
      } catch (const net::DecodeError& error) {
        why = std::string("an unreadable roster: ") + error.what();
      }
    }
    bool last = false;
    {
      std::lock_guard lock(gathered->mutex);
      if (!gathered->settled.insert(peer).second) return;
      if (why)
        gathered->out.missed.emplace_back(peer, std::move(*why));
      else
        gathered->out.held.push_back(peer);
      last = --gathered->left == 0;
    }
    if (last) gathered->done(std::move(gathered->out));
  };
  for (const auto& peer : peers) {
    if (!_net || _stopping || _calls_cancelled) {
      // Posted, as every completion is, never called inline.
      asio::post(executor, [answered, id = peer.id] { answered(id, {std::nullopt, "the node is not running", {}}); });
      continue;
    }
    (void)place_call(peer, {peer.host, peer.port}, net::message::members, payload, sched::FrameType::control, deadline, executor,
                     [answered, id = peer.id](net::CallOutcome outcome) { answered(id, std::move(outcome)); });
  }
}

void Node::merge(std::span<const uint8_t> payload) {
  const auto before_all = _members.all();
  const auto before_active = _members.active();
  bool changed = false;
  net::Reader reader(payload);
  const auto count = reader.u32();
  // A peer's list is bounded, never past what this node's own roster may hold.
  if (count > std::max<uint32_t>(100000, _config.roster_limits.max_nodes)) throw net::DecodeError("member list too large");
  for (uint32_t i = 0; i < count; ++i) {
    auto node = membership::decode(reader, _config.roster_limits.records);
    const auto previous = std::find_if(before_all.begin(), before_all.end(), [&](const NodeRecord& n) { return n.id == node.id; });
    changed = changed || previous == before_all.end() || shape_changed(*previous, node);
    if (node.id != _identity.id && _net) _net->note_peer(node);
    _members.observe(std::move(node));
  }
  reader.finish();
  // An exchange is a heartbeat: identical gossip wakes nobody.
  if (changed || ids_of(before_active) != ids_of(_members.active())) topology_changed();
}

std::shared_ptr<net::CallHandle> Node::place_call(std::optional<NodeRecord> peer, const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload,
                                                  sched::FrameType frame, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                                                  net::Client::Done done, net::CallWatch watch) {
  if (!_started || _stopping || _calls_cancelled || !_net) {
    asio::post(executor, [done = std::move(done), why = std::string(_started ? "node is stopping; outbound calls are cancelled" : "node is not started")] {
      done(net::CallOutcome{std::nullopt, why, {}});
    });
    return std::make_shared<net::CallHandle>(_steady);
  }
  // Whichever comes first, the answer or the deadline, is the one told. At
  // the deadline the call is cancelled, so it holds no reply slot past it;
  // the deadline may pass before the client hands back the handle, so the
  // timer fires on the strand that hands it over.
  struct State {
    std::atomic<bool> finished{false};
    net::Client::Done done;
    // On the strand.
    std::shared_ptr<net::CallHandle> handle;
    bool expired = false;
  };
  auto state = std::make_shared<State>();
  state->done = std::move(done);
  if (_config.schedule) {
    // On the schedule's time, as everything else is: one thread runs it all, so no strand.
    after(deadline, [state, executor, deadline] {
      state->expired = true;
      const bool answered = state->finished.exchange(true);
      if (state->handle) state->handle->cancel();
      if (answered) return;
      asio::post(executor, [state, deadline] {
        state->done(net::CallOutcome{std::nullopt, "deadline of " + std::to_string(deadline.count()) + " ms passed before an answer", {}});
      });
    });
    auto finish = [state](net::CallOutcome outcome) {
      if (state->finished.exchange(true)) return;
      state->done(std::move(outcome));
    };
    state->handle = peer ? _net->call(*peer, type, std::move(payload), frame, executor, std::move(finish), watch)
                         : _net->call(endpoint, type, std::move(payload), frame, executor, std::move(finish), watch);
    if (state->expired) state->handle->cancel();
    return state->handle;
  }
  auto strand = asio::make_strand(_io);
  // On the node's injected time; a stepped clock arms nothing while it stands (0.12.0).
  const auto wait = contract::TimeWait::start(strand, *_steady, _steady->now() + deadline, [state, executor, deadline] {
    state->expired = true;
    // The deadline is claimed before the cancel, whose own "cancelled"
    // answer would otherwise race it to the caller.
    const bool answered = state->finished.exchange(true);
    if (state->handle) state->handle->cancel();
    if (answered) return;
    asio::post(executor, [state, deadline] {
      state->done(net::CallOutcome{std::nullopt, "deadline of " + std::to_string(deadline.count()) + " ms passed before an answer", {}});
    });
  });
  auto finish = [state, wait](net::CallOutcome outcome) {
    wait->cancel();
    if (state->finished.exchange(true)) return;
    state->done(std::move(outcome));
  };
  auto handle = peer ? _net->call(*peer, type, std::move(payload), frame, executor, std::move(finish), watch)
                     : _net->call(endpoint, type, std::move(payload), frame, executor, std::move(finish), watch);
  asio::post(strand, [state, handle] {
    state->handle = handle;
    if (state->expired) handle->cancel();
  });
  return handle;
}

net::CallOutcome Node::call_wait(std::optional<NodeRecord> peer, const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload,
                                 std::chrono::milliseconds deadline, sched::FrameType frame, net::CallWatch watch) {
  auto done = std::make_shared<std::promise<net::CallOutcome>>();
  auto future = done->get_future();
  place_call(
      std::move(peer), endpoint, type, std::move(payload), frame, deadline, _io.get_executor(),
      [done](net::CallOutcome outcome) { done->set_value(std::move(outcome)); }, watch);
  // The deadline answers first; the margin only covers the executor.
  if (future.wait_for(deadline + std::chrono::seconds(5)) != std::future_status::ready) return {std::nullopt, "no answer", {}};
  return future.get();
}

void Node::exchange(std::optional<NodeRecord> peer, const net::Endpoint& endpoint, asio::any_io_executor on, std::function<void(std::string)> done) {
  (void)place_call(peer, endpoint, net::message::members, {}, sched::FrameType::control, _config.exchange_budget, on,
                   [this, peer, endpoint, on, done = std::move(done)](net::CallOutcome outcome) mutable {
                     if (!outcome.reply) return done(outcome.failure.empty() ? std::string("no answer") : outcome.failure);
                     if (outcome.reply->type != net::message::members_reply) return done("membership refused");
                     try {
                       merge(outcome.reply->payload);
                     } catch (const std::exception& error) {
                       return done(error.what());
                     }
                     // Revocations ride the exchange: a node that missed one learns it within
                     // a heartbeat.
                     exchange_revocations(std::move(peer), endpoint, _config.exchange_budget, on, [done = std::move(done)] { done({}); });
                   });
}

struct Node::ConnectivityState {
  bool automatic = false;
  // The direct public peers the external address was last asked of (0.16.0), and whether the
  // wait for a lone node's peers had ended then.
  std::vector<identity::NodeId> capable;
  bool waited = false;
  // When the dial-back probe and the path class are next due.
  contract::TimePoint next{};
  contract::TimePoint next_class{};
};

void Node::run_step(asio::io_context& context, const Step& step) {
  context.restart();
  auto guard = std::make_shared<asio::executor_work_guard<asio::io_context::executor_type>>(context.get_executor());
  step(context.get_executor(), [guard] { guard->reset(); });
  context.run();
}

contract::Cancel Node::after(std::chrono::milliseconds delay, std::function<void()> task) {
  if (_config.schedule) {
    // Nothing booked runs once the node has stopped: the schedule may outlive the node (a world
    // that goes on after it), and a task here may use it.
    auto cancel = _config.schedule(delay, [gate = _scheduled, executor = _io.get_executor(), task = std::move(task)]() mutable {
      if (!gate->load()) return;
      asio::post(executor, [gate, task = std::move(task)] { gate_of(gate).run(task); });
    });
    // Never empty, as Time::after promises, whatever the schedule gave.
    if (!cancel) cancel = [] {};
    return cancel;
  }
  auto& gate = gate_of(_scheduled);
  const auto id = gate.book_wait();
  if (!id) return [] {};
  const auto wait = contract::TimeWait::start(_io.get_executor(), *_steady, _steady->now() + delay, [open = _scheduled, id, task = std::move(task)] {
    auto& held = gate_of(open);
    held.forget_wait(id);
    // Through the gate, as the schedule's tasks are: a stop waits for one already running, and none begins after it.
    held.run(task);
  });
  if (!gate.keep_wait(id, wait)) {
    wait->cancel();
    return [] {};
  }
  return [open = _scheduled, id, weak = std::weak_ptr<contract::TimeWait>(wait)] {
    if (const auto kept = weak.lock()) kept->cancel();
    gate_of(open).forget_wait(id);
  };
}

void Node::schedule_loops() {
  advertise(_connectivity->refresh(_config.connectivity.check.enabled));
  scheduled_membership();
  scheduled_telemetry({});
  scheduled_roster();
  auto state = std::make_shared<ConnectivityState>();
  state->automatic = _config.inbound == reach::Inbound::automatic;
  state->next = _steady->now();
  state->next_class = state->next;
  scheduled_connectivity(std::move(state));
}

// As scheduled_membership: inside the gate, and so is the completion that books the next try.
void Node::recover_roster() {
  const auto gate = _scheduled;
  if (!gate->load()) return;
  const auto alone = _config.agreement_recover_alone;
  _agreement->recover(
      placement::roster_space, agree::recovery_deadline(placement::ServedGatePorts{}.deadline), _io.get_executor(), {},
      [this, gate, alone](agree::Outcome out) {
        gate_of(gate).run([&] {
          if (!out.committed) {
            {
              contract::Lock lock(_roster_store_mutex);
              _roster_store_why = "the roster space's store was lost under this node's kept id and has not recovered: " + out.why;
            }
            after(placement::ServedGatePorts{}.retry, [this] { recover_roster(); });
            return;
          }
          {
            contract::Lock lock(_roster_store_mutex);
            _roster_store_why.clear();
            if (alone)
              _recovered_alone = "node " + identity::to_string(_identity.id) +
                                 " recovered the roster space alone on the operator's statement (cluster.agree.recover_alone) that no other node can "
                                 "have counted its promises";
          }
          if (alone) {
            std::string said;
            {
              contract::Lock lock(_roster_store_mutex);
              said = _recovered_alone;
            }
            status::ScopedLogger(_log, "roster").warn(said);
          }
          _members.clear_advert(placement::roster_recovering_advert);
        });
      },
      agree::RecoverOptions{.alone = alone});
}

// Each step runs inside the gate (after() puts it there), and so does each completion that books
// the next: it reads the node's configuration, which a stop must not free under it.
void Node::scheduled_membership() {
  const auto gate = _scheduled;
  if (!gate->load()) return;
  membership_step([gate] { return !gate->load(); }, _io.get_executor(),
                  [this, gate] { gate_of(gate).run([this] { after(_config.heartbeat, [this] { scheduled_membership(); }); }); });
}

void Node::scheduled_telemetry(contract::TimePoint last_gossip) {
  if (!_scheduled->load()) return;
  telemetry_step(last_gossip);
  after(std::max(_config.telemetry_interval, _config.telemetry_floor), [this, last_gossip] { scheduled_telemetry(last_gossip); });
}

void Node::scheduled_roster() {
  if (!_scheduled->load()) return;
  roster_step();
  after(_config.roster_flush_every, [this] { scheduled_roster(); });
}

void Node::scheduled_connectivity(std::shared_ptr<ConnectivityState> state) {
  const auto gate = _scheduled;
  if (!gate->load()) return;
  connectivity_step(state, _io.get_executor(), [this, gate, state] {
    gate_of(gate).run([this, state] {
      // At least every heartbeat, sooner for a probe or a classification due.
      const auto now = _steady->now();
      auto due = std::min(state->automatic ? std::min(state->next, state->next_class) : state->next_class, now + _config.heartbeat);
      const auto wait = std::max(std::chrono::ceil<std::chrono::milliseconds>(due - now), std::chrono::milliseconds(1));
      after(wait, [this, state] { scheduled_connectivity(state); });
    });
  });
}

void Node::sleep_until(std::stop_token stop, contract::TimePoint due) {
  std::unique_lock lock(_wait_mutex);
  const auto now = _steady->now();
  if (due > now) _wake.wait_for(lock, stop, due - now, [] { return false; });
}

void Node::flush_counters() {
  if (!_counters) return;
  try {
    _counters->flush();
  } catch (const std::exception& error) {
    // Noted advances stay noted, and the next pass tries again.
    status::ScopedLogger(_log, "node").warn(std::string("node-local counters not written: ") + error.what());
  }
}

void Node::roster_loop(std::stop_token stop) {
  status::ThreadCpuReporter cpu("cluster-roster", _config.cpu_report_every, status::ScopedLogger(_log, "node"), *_steady, status::thread_cpu_ns,
                                _config.thread_cpu);
  while (!stop.stop_requested()) {
    cpu.tick();
    roster_step();
    std::unique_lock lock(_roster_mutex);
    // Observations made during a write combine into the next.
    _roster_wake.wait_for(lock, stop, _config.roster_flush_every, [this] { return _roster_wanted.exchange(false); });
  }
}

void Node::roster_step() {
  _members.flush();
  _agreed.flush();
  flush_counters();
  try {
    _hlc->keep_ahead();
  } catch (const std::exception& error) {
    // The write path raises the ceiling itself when it must; the next pass tries again.
    status::ScopedLogger(_log, "node").warn(std::string("the hybrid clock's ceiling not raised: ") + error.what());
  }
}

void Node::membership_loop(std::stop_token stop) {
  status::ThreadCpuReporter cpu("cluster-maintenance", _config.cpu_report_every, status::ScopedLogger(_log, "node"), *_steady, status::thread_cpu_ns,
                                _config.thread_cpu);
  while (!stop.stop_requested()) {
    cpu.tick();
    run_step(_membership_io, [this, &stop](asio::any_io_executor on, std::function<void()> done) {
      membership_step([&stop] { return stop.stop_requested(); }, std::move(on), std::move(done));
    });
    if (stop.stop_requested()) return;
    sleep_until(stop, _steady->now() + _config.heartbeat);
  }
}

struct Node::MembershipPass {
  std::function<bool()> stopped;
  asio::any_io_executor on;
  std::function<void()> done;
  std::vector<NodeRecord> known;
  // How many exchanges run at once (order 114): they complete on any of the executor's threads, so
  // the pass's progress is under `mutex`. Taken before the transport's own locks, never inside them.
  uint32_t parallel = 1;
  contract::Mutex mutex;
  std::set<std::pair<std::string, uint16_t>> exchanged DANNAN_GUARDED_BY(mutex);
  size_t next_seed DANNAN_GUARDED_BY(mutex) = 0;
  size_t next_peer DANNAN_GUARDED_BY(mutex) = 0;
  uint32_t active DANNAN_GUARDED_BY(mutex) = 1;
  uint32_t in_flight DANNAN_GUARDED_BY(mutex) = 0;
  bool ended DANNAN_GUARDED_BY(mutex) = false;
};

void Node::membership_step(std::function<bool()> stopped, asio::any_io_executor on, std::function<void()> done) {
  if (const auto forgotten = _members.forget_unseen()) {
    status::ScopedLogger(_log, "node").info("membership: forgot " + std::to_string(forgotten) + " node(s) not heard of for the absence horizon");
    topology_changed();
  } else {
    topology_changed(true);
  }
  auto pass = std::make_shared<MembershipPass>();
  pass->stopped = std::move(stopped);
  pass->on = std::move(on);
  pass->done = std::move(done);
  pass->known = _members.all();
  pass->parallel = std::max<uint32_t>(_config.exchange_parallel, 1);
  _peers_known = static_cast<uint32_t>(pass->known.size());
  membership_next(pass);
}

void Node::membership_next(const std::shared_ptr<MembershipPass>& pass) {
  // A peer that takes no inbound connection is exchanged with only over
  // its own session; without one there is nothing to dial.
  const auto unreachable = [this](const NodeRecord& node) { return !node.inbound_capable() && !_net->has_route(node.id, net::Lane::control); };
  // The next exchange once one is over, whatever became of it: a seed or a peer down is ordinary,
  // and the next heartbeat tries again.
  const auto then = [this, pass](std::string what) {
    return [this, pass, what = std::move(what)](const std::string& failed) {
      if (!failed.empty()) status::ScopedLogger(_log, "node").debug(what + failed);
      {
        contract::Lock lock(pass->mutex);
        --pass->in_flight;
        if (failed.empty()) ++pass->active;
      }
      membership_next(pass);
    };
  };
  struct Start {
    std::optional<NodeRecord> peer;
    net::Endpoint endpoint;
    std::string what;
  };
  // As many exchanges as the pass may run at once, so a peer that does not answer holds back no
  // other until that many wait; the pass ends when the last is over.
  std::vector<Start> starts;
  bool finish = false;
  bool stopped = false;
  {
    contract::Lock lock(pass->mutex);
    if (pass->ended) return;
    while (!(stopped = pass->stopped()) && pass->in_flight < pass->parallel) {
      if (pass->next_seed < _config.bootstrap.size()) {
        const auto endpoint = _config.bootstrap[pass->next_seed++];
        pass->exchanged.emplace(endpoint.host, endpoint.port);
        const auto found = std::find_if(pass->known.begin(), pass->known.end(), [&](const NodeRecord& node) {
          return node.id != _identity.id && node.host == endpoint.host && node.port == endpoint.port;
        });
        const auto peer = found != pass->known.end() ? std::optional(*found) : std::nullopt;
        if (peer && unreachable(*peer)) continue;
        starts.push_back({peer, endpoint, "bootstrap: "});
        ++pass->in_flight;
        continue;
      }
      if (pass->next_peer < pass->known.size()) {
        const auto node = pass->known[pass->next_peer++];
        if (node.id == _identity.id || !pass->exchanged.emplace(node.host, node.port).second || unreachable(node)) continue;
        starts.push_back({node, {node.host, node.port}, "peer " + node.host + ": "});
        ++pass->in_flight;
        continue;
      }
      break;
    }
    const bool listed = pass->next_seed >= _config.bootstrap.size() && pass->next_peer >= pass->known.size();
    if (pass->in_flight == 0 && (stopped || listed)) {
      pass->ended = true;
      finish = true;
      if (!stopped) _peers_active = pass->active;
    }
  }
  for (auto& start : starts) exchange(std::move(start.peer), start.endpoint, pass->on, then(std::move(start.what)));
  if (!finish) return;
  if (stopped) return pass->done();
  probe_clocks(pass->on, std::move(pass->done));
}

void Node::probe_clocks(asio::any_io_executor on, std::function<void()> done) {
  // As the membership pass: a peer that takes no inbound connection and has no session open to it
  // is not dialled for a probe, so a probe never asks level 0 for a path.
  std::vector<NodeRecord> peers;
  // Kept: the agreed members, a silent one included (judge_clock() counts it until its samples
  // expire), and the active peers; a peer neither keeps no samples.
  auto kept = _agreed.members();
  for (auto& node : _members.active())
    if (kept.insert(node.id), node.id != _identity.id && (node.inbound_capable() || _net->has_route(node.id, net::Lane::control)))
      peers.push_back(std::move(node));
  _clock_offsets.retain(kept);
  struct Round {
    std::atomic<size_t> left;
    std::function<void()> done;
  };
  auto round = std::make_shared<Round>();
  round->left = peers.size();
  round->done = std::move(done);
  const auto finish = [this, round] {
    if (round->left.fetch_sub(1) != 1) return;
    judge_clock();
    round->done();
  };
  if (peers.empty()) {
    judge_clock();
    return round->done();
  }
  // Each probe is answered by the peer's fast pool; one that does not answer within the bound only
  // misses this round.
  const auto deadline = std::min(_config.heartbeat, _config.clock_probe_deadline);
  for (const auto& peer : peers) {
    const auto sent = _wall->unix_ms();
    (void)place_call(peer, {peer.host, peer.port}, net::message::clock_probe, membership::encode_probe(sent), sched::FrameType::control, deadline, on,
                     [this, id = peer.id, sent, finish](net::CallOutcome outcome) {
                       if (outcome.reply && outcome.reply->type == net::message::clock_probe_reply) {
                         try {
                           const auto answer = membership::decode_answer(outcome.reply->payload);
                           if (answer.sent == sent) _clock_offsets.record(id, sent, answer.answered, _wall->unix_ms());
                         } catch (const net::DecodeError&) {
                           // A peer that answers in another form gives no sample.
                         }
                       }
                       finish();
                     });
  }
}

void Node::judge_clock() {
  // Against the members not departed (the partition design, 2026-12-08, step 8): a departed member's
  // last offset is no evidence, and a node alone among departed members must still issue. A draining
  // member is still reachable, so its clock still counts; a silent one counts with its last offset
  // while that is within NodeConfig::clock_sample_lifetime.
  auto judged = _agreed.members();
  {
    contract::Lock lock(_watch_mutex);
    for (const auto& gone : partition_locked().departed) judged.erase(gone);
  }
  const auto out = _clock_offsets.out_of_bounds(_identity.id, judged, _config.clock_offset_bound);
  if (out == _hlc->out_of_bounds()) return;
  _hlc->set_out_of_bounds(out);
  const status::ScopedLogger log(_log, "node");
  if (out)
    log.warn("this node's clock is more than " + std::to_string(_config.clock_offset_bound.count()) +
             " ms off more than half of the agreed roster: it issues no hybrid-clock stamp until it is back");
  else
    log.info("this node's clock is back within bounds: it issues hybrid-clock stamps again");
}

void Node::health_step() {
  using status::Health;
  // The vote given up is said in the record as soon as the drain is seen, whatever the health
  // (partition design, 2026-12-08); this node's own reading already counts it.
  if (const bool leaving = _readiness.draining(); leaving != _advertised_leaving) {
    _advertised_leaving = leaving;
    status::ScopedLogger(_log, "node").info(leaving ? "this node gives up its vote: it is leaving" : "this node votes again");
    if (leaving)
      own_advert(membership::leaving_advert, net::Bytes{1});
    else
      _members.clear_advert(membership::leaving_advert);
  }
  // Re-read on every pass, whatever changed: a crashed peer leaves the roster at dead_after, and a
  // silent member passes its timeout, on time alone. The membership pass re-reads too, but it waits
  // up to exchange_budget on each peer that does not answer, so a crash would be heard that much late.
  topology_changed(true);
  const bool out = _hlc->out_of_bounds();
  // Its clock is right and its stamps are not yet: it serves all that needs no new stamp, so it is
  // degraded, and clocks set fast together and put right together take no cluster out at once.
  const bool ahead = !out && !_hlc->issuing();
  if (ahead != _stamps_ahead) {
    _stamps_ahead = ahead;
    const status::ScopedLogger log(_log, "node");
    if (ahead)
      log.warn("this node's last hybrid-clock stamp is more than " + std::to_string(_hlc->max_ahead().count()) +
               " ms ahead of its clock: it issues none until real time catches up");
    else if (!out)
      log.info("real time has caught up with this node's hybrid-clock stamps: it issues them again");
  }
  _readiness.set("dannan.clock", out ? Health::not_ready : (ahead ? Health::degraded : Health::ready),
                 out ? "this node's clock is more than the offset bound off more than half of the agreed roster"
                     : "this node's last hybrid-clock stamp is too far ahead of its clock: it issues none until real time catches up");
  const auto memory = _memory.stats();
  const bool exhausted = memory.capacity_bytes && memory.used_bytes + memory.control_reserve_bytes >= memory.capacity_bytes;
  _readiness.set("dannan.memory", exhausted ? Health::degraded : Health::ready, "the retained-memory ledger's headroom above its control reserve is used up");
  if (_config.certificate) {
    const auto wall = _wall->unix_ms();
    const auto expires = _config.certificate->not_after_unix_ms();
    const auto warning = static_cast<uint64_t>(std::max<int64_t>(_config.certificate_warning.count(), 0));
    if (wall >= expires)
      _readiness.set("dannan.certificate", Health::not_ready, "this node's certificate has expired");
    else
      _readiness.set("dannan.certificate", expires - wall <= warning ? Health::degraded : Health::ready,
                     "this node's certificate expires within " + std::to_string(warning / 1000) + " s");
  }
  _readiness.evaluate();
  // A worse health waits out the hold before the record says it, so a flapping check moves no
  // placement; draining, and any change back towards ready, is said at once.
  const auto health = _readiness.health();
  if (health == _advertised_health) {
    _worse_since.reset();
    return;
  }
  const auto now = _steady->now();
  if (health > _advertised_health && health != Health::draining) {
    if (!_worse_since) _worse_since = now;
    if (now - *_worse_since < _config.health_hold) return;
  }
  _worse_since.reset();
  status::ScopedLogger(_log, "node")
      .info(std::string("this node's health is ") + status::health_name(health) + ", was " + status::health_name(_advertised_health));
  _advertised_health = health;
  if (health == Health::ready)
    _members.clear_advert(status::health_advert);
  else
    own_advert(status::health_advert, net::Bytes{static_cast<uint8_t>(health)});
}

bool Node::own_advert(const std::string& key, net::Bytes value) {
  try {
    _members.set_advert(key, std::move(value));
    return true;
  } catch (const std::invalid_argument& refused) {
    _surface.counter("adverts.refused").fetch_add(1);
    status::ScopedLogger(_log, "node").error("this node cannot advertise " + key + ": " + refused.what());
    return false;
  }
}

void Node::telemetry_step(contract::TimePoint& last_gossip) {
  health_step();
  const auto interval = std::max(_config.telemetry_interval, _config.telemetry_floor);
  // Sampling follows demand; gossip at most every telemetry_gossip_every.
  const auto gossip_every = std::min(interval, _config.telemetry_gossip_every);
  const auto ttl = std::max(_config.dead_after * 2, _config.telemetry_min_ttl);
  // A reading on whichever io thread takes this: the busier the pool, the more
  // of them get a turn. Macha's per-connection threads have no equivalent here.
  asio::post(_io, [readings = _io_cpu] { readings->tick(); });
  try {
    status::LocalFigures figures;
    figures.self = _members.self();
    figures.version = _config.version;
    figures.phase = _readiness.phase();
    figures.peers_known = _peers_known;
    figures.peers_active = _peers_active;
    if (_net) {
      const auto rpc = _net->stats();
      figures.connections_created = rpc.connections_created;
      figures.connections_reused = rpc.reused;
      figures.connections_canonical = rpc.canonical_connections;
    }
    figures.node_name = _config.node_name;
    figures.traffic = traffic();
    _telemetry.refresh_local(figures, _config.telemetry_fields);
    if (const auto now = _steady->now(); now - last_gossip >= gossip_every) {
      last_gossip = now;
      const auto records = _telemetry.recent(ttl, _config.telemetry_gossip_records);
      // A node stays visible while busy: speculative, never waiting.
      if (!records.empty())
        (void)_net->broadcast_best_effort({net::message::telemetry, status::encode_telemetry_set(records), {}}, sched::FrameType::speculative);
    }
  } catch (const std::exception& error) {
    // The next tick samples again.
    status::ScopedLogger(_log, "node").debug(std::string("telemetry refresh skipped: ") + error.what());
  }
}

void Node::telemetry_loop(std::stop_token stop) {
  status::ThreadCpuReporter cpu("cluster-telemetry", _config.cpu_report_every, status::ScopedLogger(_log, "node"), *_steady, status::thread_cpu_ns,
                                _config.thread_cpu);
  const auto interval = std::max(_config.telemetry_interval, _config.telemetry_floor);
  contract::TimePoint last_gossip{};
  while (!stop.stop_requested()) {
    const auto demand = _telemetry_demand.load(std::memory_order_acquire);
    cpu.tick();
    telemetry_step(last_gossip);
    std::unique_lock lock(_wait_mutex);
    _wake.wait_for(lock, stop, interval, [&] { return _telemetry_demand.load(std::memory_order_acquire) != demand; });
  }
}

void Node::apply_inbound(bool capable) {
  const bool before = _members.self().inbound_capable();
  if (_members.set_inbound_capable(capable)) {
    topology_changed();
    signal_telemetry();
  }
  status::ScopedLogger(_log, "node")
      .info(std::string("node inbound resolution changed inbound_capable=") + (capable ? "true" : "false") +
            (_config.inbound_journal_fields ? _config.inbound_journal_fields(capable) : std::string{}) +
            " previous_inbound_capable=" + (before ? "true" : "false") + " source=" + _inbound.state().source);
}

std::chrono::milliseconds Node::classify() {
  const auto self = _members.self();
  bool changed = false;
  auto again = _config.heartbeat;
  if (_config.path_class) {
    // Forced at start, and left alone.
    return _config.reprobe_while_incapable;
  } else if (self.inbound_capable()) {
    // Dialable where it advertises: that is its one candidate, confirmed by
    // the dial-back or the operator.
    changed = _members.set_path_class(membership::PathClass::public_path);
    const bool same = self.candidates.size() == 1 && self.candidates[0].host == self.host && self.candidates[0].port == self.port;
    if (!same) changed = _members.set_candidates({{self.host, self.port, true, _wall->unix_ms()}}) || changed;
  } else if (const auto observation = _paths ? _paths->observe() : decltype(_paths->observe()){}) {
    changed = _members.set_path_class(reach::classify(*observation));
    std::vector<membership::Candidate> candidates;
    for (const auto& seen : observation->seen) {
      const auto known = std::any_of(candidates.begin(), candidates.end(), [&](const auto& c) { return c.host == seen.host && c.port == seen.port; });
      if (!known && candidates.size() < membership::max_candidates) candidates.push_back({seen.host, seen.port, false, 0});
    }
    changed = _members.set_candidates(std::move(candidates)) || changed;
    again = _config.reprobe_while_incapable;
  }
  if (changed) {
    topology_changed();
    signal_telemetry();
  }
  return again;
}

std::vector<NodeRecord> Node::capable_peers() const {
  std::vector<NodeRecord> out;
  for (auto& node : _members.active()) {
    if (out.size() >= _config.path_observers) break;
    if (node.id != _identity.id && node.inbound_capable() && node.path_class == membership::PathClass::public_path && !node.host.empty() && node.port)
      out.push_back(std::move(node));
  }
  return out;
}

std::optional<std::vector<reach::PeerSighting>> Node::peer_view(std::chrono::milliseconds timeout) {
  const auto peers = capable_peers();
  if (peers.empty() && _steady->now() < _peer_wait_until) return std::nullopt;
  const auto deadline = _steady->now() + timeout;
  std::vector<reach::PeerSighting> out;
  for (const auto& peer : peers) {
    reach::PeerSighting sighting{peer.id, {}, {}};
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - _steady->now());
    try {
      if (left <= std::chrono::milliseconds(0)) throw std::runtime_error("no time left to ask");
      if (_config.peer_sighting) {
        sighting.address = _config.peer_sighting(peer, left);
      } else {
        if (!_paths) throw std::runtime_error("this node's transport makes no probes");
        sighting.address = reach::observe_from(_io, *_steady, _credentials, _members.self(), 0, {peer.host, peer.port}, peer.id, left).second.host;
      }
    } catch (const std::exception& error) {
      sighting.error = error.what();
    }
    out.push_back(std::move(sighting));
  }
  return out;
}

void Node::connectivity_loop(std::stop_token stop) {
  advertise(_connectivity->refresh(_config.connectivity.check.enabled));
  auto state = std::make_shared<ConnectivityState>();
  state->automatic = _config.inbound == reach::Inbound::automatic;
  state->next = _steady->now();
  state->next_class = state->next;
  status::ThreadCpuReporter cpu("cluster-connectivity", _config.cpu_report_every, status::ScopedLogger(_log, "node"), *_steady, status::thread_cpu_ns,
                                _config.thread_cpu);
  while (!stop.stop_requested()) {
    cpu.tick();
    // At least every heartbeat: the sweep runs on every tick.
    const auto tick = _steady->now() + _config.heartbeat;
    {
      // Unlike sleep_until, a refresh someone asked for ends this wait.
      const auto due = std::min(state->automatic ? std::min(state->next, state->next_class) : state->next_class, tick);
      std::unique_lock lock(_wait_mutex);
      const auto now = _steady->now();
      if (due > now)
        _wake.wait_for(lock, stop, due - now, [this] {
          contract::Lock refreshes(_refresh_mutex);
          return !_refreshes.empty();
        });
    }
    if (stop.stop_requested()) return;
    run_step(_connectivity_io,
             [this, state](asio::any_io_executor on, std::function<void()> done) { connectivity_step(state, std::move(on), std::move(done)); });
  }
}

void Node::connectivity_step(const std::shared_ptr<ConnectivityState>& state, asio::any_io_executor on, std::function<void()> done) {
  serve_refreshes();
  // Level 0: this node's path class and candidates, and the circuits
  // through it that have lost an end.
  if (_steady->now() >= state->next_class) state->next_class = _steady->now() + classify();
  if (_paths) _paths->sweep();
  // The external address asked again of the peers (0.16.0) when those that can answer change, or
  // when the wait for a joining node's peers ends, while it is still being sought.
  if (_config.connectivity.external_ip.enabled) {
    std::vector<identity::NodeId> capable;
    for (const auto& peer : capable_peers()) capable.push_back(peer.id);
    const bool waited = _steady->now() >= _peer_wait_until;
    if ((capable != state->capable || waited != state->waited) && _connectivity->status().external_ip.attempted)
      advertise(_connectivity->refresh(_config.connectivity.check.enabled));
    state->capable = std::move(capable);
    state->waited = waited;
  }
  if (!state->automatic || _steady->now() < state->next) return done();
  // Evidence is a peer, reached over CONTROL, reporting whether a fresh
  // connection to the advertised endpoint completed a handshake. An
  // unaskable peer is no evidence.
  state->next = _steady->now() + _config.heartbeat;
  std::optional<NodeRecord> peer;
  for (const auto& node : _members.active()) {
    if (node.id != _identity.id && node.inbound_capable() && _net->has_route(node.id, net::Lane::control)) {
      peer = node;
      break;
    }
  }
  if (!peer) return done();
  const auto self = _members.self();
  (void)place_call(peer, {peer->host, peer->port}, net::message::dial_back, reach::encode_dial_back_request({self.host, self.port}), sched::FrameType::control,
                   _config.exchange_budget, on, [this, state, peer = *peer, self, done = std::move(done)](net::CallOutcome outcome) {
                     if (!outcome.reply || outcome.reply->type != net::message::dial_back_reply) {
                       status::ScopedLogger(_log, "node")
                           .debug("dial-back probe not answered peer=" + identity::to_string(peer.id).substr(0, 12) +
                                  " error=" + (outcome.reply ? std::string("refused") : outcome.failure));
                       return done();
                     }
                     try {
                       const auto [reachable, error] = reach::decode_dial_back_reply(outcome.reply->payload);
                       const auto verdict = _inbound.observe_probe(peer.id, reachable, error);
                       status::ScopedLogger(_log, "node")
                           .debug("dial-back probe peer=" + identity::to_string(peer.id).substr(0, 12) + " endpoint=" + self.host + ":" +
                                  std::to_string(self.port) + " reachable=" + (reachable ? "true" : "false") + (error.empty() ? "" : " error=" + error) +
                                  " consecutive_failures=" + std::to_string(_inbound.state().consecutive_failures));
                       if (!verdict.persist_error.empty())
                         status::ScopedLogger(_log, "node").warn("inbound resolution not persisted: " + verdict.persist_error);
                       if (verdict.changed) apply_inbound(_inbound.capable());
                       state->next = _steady->now() + verdict.next_probe;
                     } catch (const net::DecodeError&) {
                     }
                     done();
                   });
}

bool Node::apply_identity_reset(const membership::IdentityReset& reset) {
  const bool changed = _members.apply_identity_reset(reset);
  // Idempotent: align every consumer even if one learned it first.
  _telemetry.apply_identity_reset(reset);
  if (_net) _net->invalidate_identity_association(reset);
  if (changed) {
    status::ScopedLogger(_log, "node")
        .info("node identity association reset scope=" + reset.key() +
              " stale_node_id=" + (reset.stale_node_id == identity::NodeId{} ? std::string("<any>") : identity::to_string(reset.stale_node_id)) +
              " epoch=" + std::to_string(reset.epoch) + " reset_by=" + identity::to_string(reset.reset_by) +
              (reset.reason.empty() ? std::string{} : " reason=" + reset.reason));
    // The reset's stale id leaves the agreed roster too: it was another node.
    if (reset.stale_node_id != identity::NodeId{} && reset.stale_node_id != _identity.id) (void)_agreed.retire(reset.stale_node_id);
    topology_changed();
  }
  return changed;
}

std::vector<identity::Revocation> Node::apply_revocations(const std::vector<identity::Revocation>& revocations) {
  if (!_revocations) return {};
  const auto kept = _revocations->add(revocations);
  // At once: the revoked node's sessions close, and its next handshake is
  // refused.
  for (const auto& revocation : kept) {
    if (revocation.node == _identity.id) continue;
    if (_net) {
      _net->close_route(revocation.node, net::Lane::control, "revoked");
      _net->close_route(revocation.node, net::Lane::data, "revoked");
    }
  }
  if (!kept.empty()) topology_changed();
  {
    contract::Lock lock(_revocation_watch_mutex);
    for (const auto& [id, watcher] : _revocation_watchers)
      for (const auto& revocation : kept) asio::post(watcher.executor, [handler = watcher.handler, revocation] { handler(revocation); });
  }
  return kept;
}

void Node::exchange_revocations(std::optional<NodeRecord> peer, const net::Endpoint& endpoint, std::chrono::milliseconds deadline) {
  if (!_revocations) return;
  const auto held = _revocations->all();
  if (held.empty()) return;
  const auto outcome = call_wait(std::move(peer), endpoint, net::message::revocations, identity::encode_revocations(held), deadline);
  if (!outcome.reply || outcome.reply->type != net::message::revocations_reply) return;
  try {
    (void)apply_revocations(identity::decode_revocations(outcome.reply->payload));
  } catch (const net::DecodeError&) {
  }
}

void Node::exchange_revocations(std::optional<NodeRecord> peer, const net::Endpoint& endpoint, std::chrono::milliseconds deadline, asio::any_io_executor on,
                                std::function<void()> done) {
  if (!_revocations) return done();
  const auto held = _revocations->all();
  if (held.empty()) return done();
  (void)place_call(std::move(peer), endpoint, net::message::revocations, identity::encode_revocations(held), sched::FrameType::control, deadline, on,
                   [this, done = std::move(done)](net::CallOutcome outcome) {
                     if (outcome.reply && outcome.reply->type == net::message::revocations_reply) try {
                         (void)apply_revocations(identity::decode_revocations(outcome.reply->payload));
                       } catch (const net::DecodeError&) {
                       }
                     done();
                   });
}

void Node::propagate_identity_reset(const membership::IdentityReset& reset, std::chrono::milliseconds deadline) {
  (void)apply_identity_reset(reset);
  const auto payload = membership::encode_identity_resets({reset});
  for (const auto& peer : _members.active()) {
    if (peer.id == _identity.id) continue;
    const auto outcome = call_wait(peer, {peer.host, peer.port}, net::message::identity_resets, payload, deadline);
    if (!outcome.reply || outcome.reply->type != net::message::identity_resets_reply) {
      status::ScopedLogger(_log, "node").debug("identity reset propagation to " + peer.host + ": " + (outcome.reply ? "refused" : outcome.failure));
      continue;
    }
    try {
      for (const auto& learned : membership::decode_identity_resets(outcome.reply->payload)) apply_identity_reset(learned);
    } catch (const net::DecodeError&) {
    }
  }
}

}  // namespace dannan
