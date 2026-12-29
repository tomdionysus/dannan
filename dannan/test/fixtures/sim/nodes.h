//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/identity/served_spaces.h"
#include "dannan/net/transport.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/root_ports.h"
#include "dannan/test/fixtures/sim/agreement.h"
#include "dannan/test/fixtures/sim/world.h"
#include "dannan/test/fixtures/temp_dir.h"

// Whole nodes in the world (the harness's step 3 part 4, piece 2b: the transport seam,
// `2026-11-17-sim-transport-seam.md`): each a real dannan::Node on the world's transport,
// time and schedule, so its membership, routes, placement, channels and agreement run under
// the seed. Sessions, TLS and the scheduler stay outside (Mimir's and Kvasir's reviews).
namespace dannan::test::sim {

// One node's clocks: the world's time at its own offset and drift (Mimir's first ask), steady
// and wall alike. Drift is in parts per million.
class NodeClock final : public WorldClock, public contract::WallClock {
 public:
  NodeClock(World& world, int64_t offset_ms, int64_t drift_ppm) : WorldClock(world), _offset(offset_ms), _drift(drift_ppm) {}
  contract::TimePoint now() const noexcept override { return contract::TimePoint(std::chrono::milliseconds(local())); }
  uint64_t unix_ms() const noexcept override { return 1'790'000'000'000ull + local() + static_cast<uint64_t>(_wall_offset.load(std::memory_order_relaxed)); }
  // Moves this node's clocks on by `by_ms`, at once, as a clock stepped by NTP or an operator.
  // Forward only: the steady clock moves with the wall, and a steady clock must never go back.
  // The waits it brought to their points end now.
  void step(int64_t by_ms) {
    if (by_ms <= 0) return;
    _offset.fetch_add(by_ms, std::memory_order_relaxed);
    set_on();
  }
  // Moves the wall alone, either way, as a wall clock set wrong and put right again. A steady clock
  // knows nothing of it, so no wait ends.
  void step_wall(int64_t by_ms) { _wall_offset.fetch_add(by_ms, std::memory_order_relaxed); }

 private:
  uint64_t world_ms(uint64_t remaining) const noexcept override {
    const auto rate = static_cast<uint64_t>(1'000'000 + _drift);
    return remaining / rate * 1'000'000 + remaining % rate * 1'000'000 / rate;
  }
  uint64_t local() const noexcept {
    const auto at = static_cast<int64_t>(world().now_ms());
    return static_cast<uint64_t>(at + at / 1'000'000 * _drift + (at % 1'000'000) * _drift / 1'000'000 + _offset.load(std::memory_order_relaxed));
  }
  // Atomic: a node's own threads read it while a test steps it.
  std::atomic<int64_t> _offset;
  std::atomic<int64_t> _wall_offset{0};
  int64_t _drift;
};

class SimNetwork;

// One node's transport through the world: every message an event, delayed, lost, duplicated or
// blocked as the network's faults say.
class SimTransport final : public net::Transport, public std::enable_shared_from_this<SimTransport> {
 public:
  SimTransport(SimNetwork& network, size_t index, net::TransportHooks hooks, std::shared_ptr<const NodeClock> clock = nullptr)
      : _network(network), _index(index), _hooks(std::move(hooks)), _clock(std::move(clock)) {}

  void listen() override;
  // Health pings on every route each `ping_every`, as the real client sends them: a peer that
  // answers is seen, whatever membership's own exchanges are waiting on, and a route whose ping
  // goes unanswered for `dead_after` is closed.
  void start() override { ping_later(); }
  uint16_t bound_port() const override;
  void stop_serving() override { _serving = false; }
  void stop_calling() override { _calling = false; }

  std::shared_ptr<net::CallHandle> call(const membership::NodeRecord& peer, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                        boost::asio::any_io_executor executor, net::Client::Done done, net::CallWatch = {}) override;
  std::shared_ptr<net::CallHandle> call(const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                        boost::asio::any_io_executor executor, net::Client::Done done, net::CallWatch = {}) override;
  bool send(const identity::NodeId& peer, net::Lane, const net::Message& message, sched::FrameType frame, bool = false) override;
  size_t broadcast(const net::Message& message) override { return broadcast_notify(message, sched::FrameType::control); }
  size_t broadcast_best_effort(const net::Message& message, sched::FrameType frame) override { return broadcast_notify(message, frame); }
  size_t broadcast_notify(const net::Message& message, sched::FrameType frame) override;

  bool has_route(const identity::NodeId& peer, net::Lane) const override;
  void close_route(const identity::NodeId& peer, net::Lane, const std::string&) override;
  void note_peer(const membership::NodeRecord&) override {}
  void set_maintained_peers(std::function<std::vector<membership::NodeRecord>()>) override {}
  void invalidate_identity_association(const membership::IdentityReset&) override {}

  net::ClientStats stats() const override {
    net::ClientStats out;
    out.canonical_connections = _routes.size();
    return out;
  }
  net::WorkStats work_stats() const override { return {}; }
  std::optional<std::chrono::milliseconds> peer_latency(const identity::NodeId&) const override { return std::nullopt; }
  std::map<identity::NodeId, std::chrono::milliseconds> peer_latencies() const override { return {}; }
  std::optional<net::Purpose> path_of(const identity::NodeId&, net::Lane) const override { return std::nullopt; }
  size_t release_stalled(const std::optional<identity::NodeId>&) override { return 0; }
  size_t stalled() const override { return 0; }

  // The network's side.
  membership::NodeRecord local() const { return _hooks.local(); }
  // This node's record as the node at `index` holds it from their session: what it was when a
  // message of this node's first reached it, as a session's handshake carries it and its calls
  // carry nothing newer. A message lost on the way makes no session.
  membership::NodeRecord sent_as(size_t index) {
    auto found = _sent_as.find(index);
    if (found == _sent_as.end()) found = _sent_as.emplace(index, local()).first;
    return found->second;
  }
  bool serving() const noexcept { return _serving; }
  bool calling() const noexcept { return _calling; }
  // Where a session's handshake would run, on each side: empty when the caller and the server each
  // admit the other's record as their sessions carry it, else why one refuses. A refused handshake
  // makes no session, so nothing is served and nothing heard.
  static std::string refused(SimTransport& caller, size_t from, const membership::NodeRecord& sender, SimTransport& server) {
    if (auto why = server.refuses(sender); !why.empty()) return why;
    return caller.refuses(server.sent_as(from));
  }
  std::string refuses(const membership::NodeRecord& peer) const { return _hooks.admit ? _hooks.admit(peer) : std::string{}; }
  // A request or notification from `from`, delivered: served as the server would, its reply
  // (none for a notification) told through `reply`. While an answer is deferred and untold,
  // `progress` is called each answer_progress in which the handler noted a step, as a session tells its caller (0.16.0).
  void serve(const membership::NodeRecord& from, sched::FrameType frame, net::Message request, std::function<void(net::Message)> reply,
             std::function<void()> progress = {});
  void heard(const membership::NodeRecord& from);

 private:
  void ping_later();
  std::shared_ptr<net::CallHandle> place(std::optional<size_t> to, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                         boost::asio::any_io_executor executor, net::Client::Done done, std::chrono::milliseconds no_progress,
                                         net::Progress moving = {});
  // The deadline that watches a call, as the real client reads it; zero: none. The client's stall
  // notice is not simulated: it is a line in the journal and changes no call's outcome.
  std::chrono::milliseconds no_progress(net::MessageType type, const net::CallWatch& watch) const {
    return net::no_progress_of(*_hooks.routes, type, watch, _hooks.control_no_progress, _hooks.data_no_progress);
  }

  SimNetwork& _network;
  size_t _index;
  net::TransportHooks _hooks;
  // The node's own clock, by which a request's arrival is told; none: no time is told.
  std::shared_ptr<const NodeClock> _clock;
  bool _serving = false;
  bool _calling = true;
  std::set<identity::NodeId> _routes;
  // A call waiting on a peer's route: closing the route fails it, as a session's close does.
  struct Waiting {
    std::shared_ptr<bool> over;
    std::function<void(const std::string&)> end;
  };
  std::map<identity::NodeId, std::vector<Waiting>> _waiting;
  void wait_on(const identity::NodeId& peer, Waiting call) {
    auto& calls = _waiting[peer];
    std::erase_if(calls, [](const Waiting& each) { return *each.over; });
    calls.push_back(std::move(call));
  }
  // When each peer was last heard from, in the world's time: a route closes only on silence.
  std::map<identity::NodeId, uint64_t> _heard_at;
  // This node's record per peer, as each session's handshake carried it (sent_as()).
  std::map<size_t, membership::NodeRecord> _sent_as;
};

// The world's network for whole nodes: the faults of NetworkFaults, one-way blocks, and
// partitions on the node matrix with a heal at a chosen tick (Mimir's third ask).
class SimNetwork {
 public:
  SimNetwork(World& world, NetworkFaults faults) : _world(world), _faults(faults) {}
  SimNetwork(const SimNetwork&) = delete;
  SimNetwork& operator=(const SimNetwork&) = delete;

  World& world() noexcept { return _world; }
  // The world's time, for what the network builds (a call's handle).
  const contract::TimeSource* time() const noexcept { return &_time; }
  NetworkFaults& faults() noexcept { return _faults; }
  // How often each transport pings its routes: the nodes' heartbeat.
  uint64_t ping_every_ms = 100;
  // How long a ping may go unanswered before its route is closed, as the real client's health pass
  // closes a route whose probe misses its deadline: the nodes' dead_after.
  uint64_t dead_after_ms = 2000;
  // A call to a peer with no route dials first: a dial that has not connected by then fails its call, as the real client's
  // connect_timeout does (the nodes').
  uint64_t connect_timeout_ms = 1000;
  // Every link's byte rate: a message's leg takes its size over this rate on top of its drawn delay, and a call's no-progress
  // watch starts once its request is sent, as the real client counts idleness from the last byte moved. Zero: no rate, a
  // message of any size takes only its delay, and a seed replays as before. Links share nothing: two messages on one link
  // each move at the full rate, queued behind each other only where NetworkFaults::in_order keeps their order.
  uint64_t bytes_per_ms = 0;
  uint64_t transfer_ms(size_t bytes) const { return bytes_per_ms ? (bytes + bytes_per_ms - 1) / bytes_per_ms : 0; }

  // The port node `index` listens on; its transport, made by the node through NodeConfig.
  static uint16_t port_of(size_t index) noexcept { return static_cast<uint16_t>(20000 + index); }
  // `clock` is that node's own, by which its handlers are told when each request arrived; none: they are told no time.
  std::function<std::shared_ptr<net::Transport>(net::TransportHooks)> transport_for(size_t index, std::shared_ptr<const NodeClock> clock = nullptr) {
    return [this, index, clock = std::move(clock)](net::TransportHooks hooks) {
      auto transport = std::make_shared<SimTransport>(*this, index, std::move(hooks), clock);
      if (_transports.size() <= index) _transports.resize(index + 1);
      _transports[index] = transport;
      return transport;
    };
  }

  // Messages from `from` to `to` lost until unblocked.
  void block(size_t from, size_t to) { _blocked.insert({from, to}); }
  void unblock(size_t from, size_t to) { _blocked.erase({from, to}); }
  // A clean split: nobody in one group reaches anybody in another.
  void partition(const std::vector<std::vector<size_t>>& groups) {
    for (size_t a = 0; a < groups.size(); ++a)
      for (size_t b = 0; b < groups.size(); ++b)
        if (a != b)
          for (const auto from : groups[a])
            for (const auto to : groups[b]) block(from, to);
  }
  void heal() { _blocked.clear(); }

  // Hold and release by message type (0.16.0; Mimir's named orders): a hold keeps each message its
  // rule matches, in the order sent, until the test releases or drops it. A request leg is a call or
  // a notification from `from` to `to`; an answer leg is the reply to a call of `type`, sent by the
  // answering node (`from`) to the caller (`to`). The first open hold that matches takes a message;
  // with no hold set nothing is drawn, so a seed replays as before.
  enum class Leg : uint8_t { request, answer };
  struct HoldRule {
    net::MessageType type;
    Leg leg = Leg::request;
    std::optional<size_t> from = std::nullopt;
    std::optional<size_t> to = std::nullopt;
    // Of those, only the messages whose bytes this says yes to: one space's calls, where a node's own go by the same type.
    std::function<bool(const net::Bytes&)> only = nullptr;
  };
  // A new hold, open from now; its id names it to the calls below.
  size_t hold(HoldRule rule) {
    _holds.push_back({rule, true, {}});
    return _holds.size() - 1;
  }
  // How many messages the hold keeps now.
  size_t held(size_t id) const { return _holds.at(id).kept.size(); }
  // Sends on the first `count` kept (all, if none given), in the order they were sent: each
  // arrives 1 ms from now unless a block or partition cuts its link by then. No random draw.
  size_t release(size_t id, std::optional<size_t> count = {}) {
    auto taken = take(id, count);
    for (auto& message : taken)
      _world.after(1, [this, message] {
        if (!blocked(message.from, message.to)) message.arrive();
      });
    return taken.size();
  }
  // Loses the first `count` kept (all, if none given).
  size_t drop(size_t id, std::optional<size_t> count = {}) { return take(id, count).size(); }
  // Takes no more messages; what it keeps stays until released or dropped.
  void end(size_t id) { _holds.at(id).open = false; }
  // For the transports: whether an open hold takes this message, keeping `arrive` for its release.
  bool held_back(net::MessageType type, Leg leg, size_t from, size_t to, const net::Bytes& payload, const std::function<void()>& arrive) {
    for (auto& hold : _holds) {
      const auto& rule = hold.rule;
      if (!hold.open || rule.type != type || rule.leg != leg || (rule.from && *rule.from != from) || (rule.to && *rule.to != to)) continue;
      if (rule.only && !rule.only(payload)) continue;
      hold.kept.push_back({from, to, arrive});
      return true;
    }
    return false;
  }

  // Delivery, for the transports.
  std::optional<size_t> index_of(uint16_t port) const {
    for (size_t i = 0; i < _transports.size(); ++i)
      if (port_of(i) == port) return i;
    return std::nullopt;
  }
  std::optional<size_t> index_of(const identity::NodeId& id) const {
    for (size_t i = 0; i < _transports.size(); ++i)
      if (const auto transport = _transports[i].lock(); transport && transport->local().id == id) return i;
    return std::nullopt;
  }
  std::shared_ptr<SimTransport> at(size_t index) const { return index < _transports.size() ? _transports[index].lock() : nullptr; }
  // The id of the node at `index`; all zero when it is down.
  identity::NodeId id_at(size_t index) const {
    const auto transport = at(index);
    return transport ? transport->local().id : identity::NodeId{};
  }
  size_t size() const noexcept { return _transports.size(); }
  bool lost(size_t from, size_t to) { return _blocked.contains({from, to}) || _world.random.one_in(_faults.drop_one_in); }
  // Whether `from` is cut off from `to` by a block or a partition: no random draw, so asking
  // leaves the seed's sequence as it was.
  bool blocked(size_t from, size_t to) const { return _blocked.contains({from, to}); }
  uint64_t delay() { return 1 + _world.random.below(_faults.max_delay_ms); }
  // The delay on the link `from` to `to`: with NetworkFaults::in_order, never so short that this
  // message arrives before one sent earlier on the link (the world runs events due at one time
  // in the order they were scheduled).
  uint64_t delay(size_t from, size_t to, size_t bytes = 0) {
    const auto drawn = delay() + transfer_ms(bytes);
    if (!_faults.in_order) return drawn;
    const auto now = _world.now_ms();
    auto& last = _due[{from, to}];
    last = std::max(last, now + drawn);
    return last - now;
  }
  int copies() { return _world.random.one_in(_faults.duplicate_one_in) ? 2 : 1; }

 private:
  struct Kept {
    size_t from;
    size_t to;
    std::function<void()> arrive;
  };
  struct Hold {
    HoldRule rule;
    bool open;
    std::deque<Kept> kept;
  };
  std::vector<Kept> take(size_t id, std::optional<size_t> count) {
    auto& kept = _holds.at(id).kept;
    const auto n = std::min(kept.size(), count.value_or(kept.size()));
    std::vector<Kept> taken(std::make_move_iterator(kept.begin()), std::make_move_iterator(kept.begin() + static_cast<std::ptrdiff_t>(n)));
    kept.erase(kept.begin(), kept.begin() + static_cast<std::ptrdiff_t>(n));
    return taken;
  }

  World& _world;
  Time _time{_world};
  NetworkFaults _faults;
  std::vector<std::weak_ptr<SimTransport>> _transports;
  std::set<std::pair<size_t, size_t>> _blocked;
  // in_order: when the last message on each link is due.
  std::map<std::pair<size_t, size_t>, uint64_t> _due;
  std::vector<Hold> _holds;
};

inline void SimTransport::listen() { _serving = true; }
inline uint16_t SimTransport::bound_port() const { return SimNetwork::port_of(_index); }

inline void SimTransport::serve(const membership::NodeRecord& from, sched::FrameType frame, net::Message request, std::function<void(net::Message)> reply,
                                std::function<void()> progress) {
  if (!_serving) return;
  heard(from);
  // Answered once: by the handler's return, or later through the Answer it kept. An Answer
  // dropped after the handler answered by returning sends nothing more.
  auto told = std::make_shared<bool>(false);
  auto give = [told, reply](net::Message message) {
    if (*told) return;
    *told = true;
    if (reply) reply(std::move(message));
  };
  const auto steps = net::Progress::counted();
  net::Handled handled = net::Handled::unrecognised();
  {
    auto answer = net::Answer::to(net::Reply(give, steps), _clock ? std::optional(_clock->now()) : std::nullopt);
    try {
      handled = _hooks.serve(from, frame, std::move(request), answer);
    } catch (const std::exception& error) {
      handled = net::Handled::failed(500, "internal", error.what());
    }
    if (handled.outcome() == net::Handled::Outcome::deferred) {
      const auto every = static_cast<uint64_t>(_hooks.answer_progress.count());
      if (!progress || every == 0) return;
      // Told each `every` ms in which the handler noted a step, while the answer is untold and this transport still
      // serves, as a Session tells it.
      auto tick = std::make_shared<std::function<void()>>();
      *tick = [told, progress, every, steps, seen = uint64_t{0}, &world = _network.world(), weak = std::weak_ptr<SimTransport>(weak_from_this()),
               next = std::weak_ptr(tick)]() mutable {
        const auto server = weak.lock();
        if (*told || !server || !server->serving()) return;
        if (const auto count = steps.count(); count != seen) {
          seen = count;
          progress();
        }
        if (const auto again = next.lock()) world.after(every, [again] { (*again)(); });
      };
      _network.world().after(every, [tick] { (*tick)(); });
      return;
    }
    *told = true;
  }
  if (!reply) return;
  if (handled.outcome() == net::Handled::Outcome::unrecognised) return reply(net::error_reply(501, "unrecognised", "no handler for this type"));
  reply(handled.take_reply());
}

inline std::shared_ptr<net::CallHandle> SimTransport::place(std::optional<size_t> to, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                                            boost::asio::any_io_executor executor, net::Client::Done done,
                                                            std::chrono::milliseconds no_progress, net::Progress moving) {
  auto handle = std::make_shared<net::CallHandle>(_network.time());
  if (!_calling) {
    boost::asio::post(executor, [done = std::move(done)] { done({std::nullopt, "the transport has stopped", {}}); });
    return handle;
  }
  auto once = std::make_shared<bool>(false);
  const auto from = _index;
  auto& network = _network;
  // The reply goes to this transport, not to whoever holds its index by then: a node restarted
  // there is another node, and this one, and what its calls complete into, may be gone.
  const std::weak_ptr<SimTransport> self = weak_from_this();
  // Watched from when the request is sent; unwatched, nothing is scheduled: a seed's events stay as they were.
  const auto sending = to ? network.transfer_ms(payload.size()) : 0;
  // The last progress the caller has seen: the request's last byte leaving, then each report the
  // answerer sends while it holds the request (0.16.0).
  auto last = std::make_shared<uint64_t>(network.world().now_ms() + sending);
  // A request whose bytes are leaving is moving, as a Session notes each part it writes.
  if (sending > 0) {
    constexpr uint64_t part_ms = 50;
    auto leave = std::make_shared<std::function<void()>>();
    *leave = [&network, once, moving, until = network.world().now_ms() + sending, next = std::weak_ptr(leave)] {
      if (*once) return;
      moving.note();
      if (const auto again = next.lock(); again && network.world().now_ms() + part_ms < until) network.world().after(part_ms, [again] { (*again)(); });
    };
    network.world().after(std::min(part_ms, sending), [leave] { (*leave)(); });
  }
  if (no_progress.count() > 0) {
    std::string why = "RPC made no progress for " + std::to_string(no_progress.count()) + " ms (" + sched::frame_type_name(frame) +
                      ") peer=" + (to ? identity::to_string(network.id_at(*to)).substr(0, 12) : std::string("unknown")) +
                      " message=" + _hooks.routes->name(type) + " age_ms=" + std::to_string(no_progress.count()) + "; cancelled for retry";
    const auto quiet = static_cast<uint64_t>(no_progress.count());
    auto watch = std::make_shared<std::function<void()>>();
    *watch = [&network, executor, done, once, self, last, quiet, why = std::move(why), next = std::weak_ptr(watch)]() mutable {
      const auto caller = self.lock();
      if (!caller || !caller->calling() || *once) return;
      const auto now = network.world().now_ms();
      if (now < *last + quiet) {
        if (const auto again = next.lock()) network.world().after(*last + quiet - now, [again] { (*again)(); });
        return;
      }
      *once = true;
      boost::asio::post(executor, [done, why]() mutable { done({std::nullopt, std::move(why), {}}); });
    };
    network.world().after(sending + quiet, [watch] { (*watch)(); });
  }
  // A report from the answerer, carried as any message on the way back is.
  auto progress = [&network, from, to, last, moving] {
    std::function<void()> arrive = [&network, last, moving] {
      *last = std::max(*last, network.world().now_ms());
      moving.note();
    };
    if (network.held_back(net::message::call_progress, SimNetwork::Leg::request, *to, from, {}, arrive)) return;
    if (network.lost(*to, from)) return;
    network.world().after(network.delay(*to, from, sizeof(uint64_t)), std::move(arrive));
  };
  // Unknown, or lost on the way: its no-progress deadline ends it, or the caller's.
  if (!to) return handle;
  const auto peer = network.id_at(*to);
  const Waiting waiting{once, [once, executor, done](const std::string& why) {
                          if (*once) return;
                          *once = true;
                          boost::asio::post(executor, [done, why] { done({std::nullopt, why, {}}); });
                        }};
  auto connected = std::make_shared<bool>(_routes.contains(peer));
  if (*connected)
    wait_on(peer, waiting);
  else
    network.world().after(network.connect_timeout_ms, [connected, waiting, self] {
      const auto caller = self.lock();
      if (caller && caller->calling() && !*connected) waiting.end("connect timed out");
    });
  // The session's record is taken when a message first arrives, as a handshake is made on connecting: one lost on the way makes no session.
  const auto sent = local();
  const int copies = network.copies();
  for (int copy = 0; copy < copies; ++copy) {
    std::function<void()> arrive = [&network, from, to = *to, sent, type, payload, frame, executor, done, once, self, progress, moving, connected, waiting,
                                    peer] {
      const auto server = network.at(to);
      if (!server || !server->serving()) return;
      if (!*connected && !network.blocked(to, from)) {
        *connected = true;
        if (const auto dialler = self.lock()) dialler->wait_on(peer, waiting);
      }
      // Its bytes went out, as the real client counts them.
      moving.note();
      const auto origin = self.lock();
      const auto sender = origin ? origin->sent_as(to) : sent;
      if (origin) {
        if (auto why = refused(*origin, from, sender, *server); !why.empty()) {
          if (!origin->calling() || *once) return;
          *once = true;
          boost::asio::post(executor, [done, why = std::move(why)]() mutable { done({std::nullopt, "handshake refused: " + why, {}}); });
          return;
        }
      }
      server->serve(
          sender, frame, net::Message{type, payload, {}},
          [&network, from, to, type, executor, done, once, self, answering = std::weak_ptr<SimTransport>(server)](net::Message reply) {
            // An answer let go after its node has stopped goes nowhere, as a closed session's does; the network may be gone too.
            if (const auto still = answering.lock(); !still || !still->serving()) return;
            auto answered = std::make_shared<net::Message>(std::move(reply));
            std::function<void()> back = [&network, from, to, executor, done, once, self, answered] {
              const auto caller = self.lock();
              const auto answerer = network.at(to);
              if (!caller || !caller->calling() || *once) return;
              *once = true;
              const auto record = answerer ? answerer->sent_as(from) : membership::NodeRecord{};
              if (answerer) caller->heard(record);
              boost::asio::post(executor, [done, reply = *answered, record = std::make_shared<const membership::NodeRecord>(record)]() mutable {
                done({std::move(reply), {}, record});
              });
            };
            if (network.held_back(type, SimNetwork::Leg::answer, to, from, answered->payload, back)) return;
            if (network.lost(to, from)) return;
            network.world().after(network.delay(to, from, answered->payload.size()), std::move(back));
          },
          progress);
    };
    if (network.held_back(type, SimNetwork::Leg::request, from, *to, payload, arrive)) continue;
    if (network.lost(from, *to)) continue;
    network.world().after(network.delay(from, *to, payload.size()), std::move(arrive));
  }
  return handle;
}

inline std::shared_ptr<net::CallHandle> SimTransport::call(const membership::NodeRecord& peer, net::MessageType type, net::Bytes payload,
                                                           sched::FrameType frame, boost::asio::any_io_executor executor, net::Client::Done done,
                                                           net::CallWatch watch) {
  auto to = _network.index_of(peer.id);
  if (!to) to = _network.index_of(peer.port);
  return place(to, type, std::move(payload), frame, std::move(executor), std::move(done), no_progress(type, watch), watch.moving);
}

inline std::shared_ptr<net::CallHandle> SimTransport::call(const net::Endpoint& endpoint, net::MessageType type, net::Bytes payload, sched::FrameType frame,
                                                           boost::asio::any_io_executor executor, net::Client::Done done, net::CallWatch watch) {
  return place(_network.index_of(endpoint.port), type, std::move(payload), frame, std::move(executor), std::move(done), no_progress(type, watch), watch.moving);
}

inline void SimTransport::heard(const membership::NodeRecord& from) {
  _routes.insert(from.id);
  _heard_at[from.id] = _network.world().now_ms();
  if (_hooks.heard) _hooks.heard(from);
}

inline void SimTransport::ping_later() {
  const std::weak_ptr<SimTransport> self = weak_from_this();
  _network.world().after(_network.ping_every_ms, [self] {
    const auto me = self.lock();
    if (!me || !me->calling()) return;
    for (const auto& peer : std::vector<identity::NodeId>(me->_routes.begin(), me->_routes.end()))
      if (const auto to = me->_network.index_of(peer))
        (void)me->place(
            to, net::message::ping, {}, sched::FrameType::control, me->_network.world().io.get_executor(),
            [self, peer, sent = me->_network.world().now_ms()](net::CallOutcome outcome) {
              // A message the world drops at random is no dead route: closed only when nothing came from the peer since the ping.
              const auto still = self.lock();
              if (!still || outcome.reply) return;
              if (const auto heard = still->_heard_at.find(peer); heard == still->_heard_at.end() || heard->second < sent)
                still->close_route(peer, net::Lane::control, outcome.failure);
            },
            std::chrono::milliseconds(me->_network.dead_after_ms));
    me->ping_later();
  });
}

inline bool SimTransport::send(const identity::NodeId& peer, net::Lane, const net::Message& message, sched::FrameType frame, bool) {
  const auto to = _network.index_of(peer);
  if (!_calling || !to || !has_route(peer, net::Lane::control)) return false;
  const auto from = _index;
  auto& network = _network;
  const auto sent = local();
  const int copies = network.copies();
  const std::weak_ptr<SimTransport> self = weak_from_this();
  for (int copy = 0; copy < copies; ++copy) {
    std::function<void()> arrive = [&network, from, to = *to, sent, frame, message, self] {
      const auto server = network.at(to);
      if (!server || !server->serving()) return;
      const auto caller = self.lock();
      const auto sender = caller ? caller->sent_as(to) : sent;
      if (caller && !refused(*caller, from, sender, *server).empty()) return;
      server->serve(sender, frame, message, {});
    };
    if (network.held_back(message.type, SimNetwork::Leg::request, from, *to, message.payload, arrive)) continue;
    if (network.lost(from, *to)) continue;
    network.world().after(network.delay(from, *to, message.payload.size()), std::move(arrive));
  }
  return true;
}

inline size_t SimTransport::broadcast_notify(const net::Message& message, sched::FrameType frame) {
  size_t sent = 0;
  for (const auto& peer : std::vector<identity::NodeId>(_routes.begin(), _routes.end()))
    if (send(peer, net::Lane::control, message, frame)) ++sent;
  return sent;
}

inline void SimTransport::close_route(const identity::NodeId& peer, net::Lane, const std::string& why) {
  _routes.erase(peer);
  if (const auto found = _waiting.find(peer); found != _waiting.end()) {
    const auto calls = std::move(found->second);
    _waiting.erase(found);
    for (const auto& call : calls) call.end("peer channel closed: " + why);
  }
  if (const auto index = _network.index_of(peer)) _sent_as.erase(*index);
}

inline bool SimTransport::has_route(const identity::NodeId& peer, net::Lane) const {
  if (!_routes.contains(peer)) return false;
  const auto to = _network.index_of(peer);
  const auto server = to ? _network.at(*to) : nullptr;
  return server && server->serving();
}

// How a node comes back from a restart (Mimir's review): with everything; as the same node (its
// id kept, a new epoch) whose hosted store lost its state, the restart rule's case; or as a new
// node, a new identity in a new directory, a membership change.
enum class Wipe { nothing, store, identity };

// A cluster of whole nodes in the world: each node's state in its own directory, its clock at
// its own offset and drift, its loops on the world's schedule, its network the world's. A node
// stops and comes back with its state kept or wiped, as the test chooses (Mimir's second ask).
class SimNodes {
 public:
  // `size` nodes, each bootstrapping from node 0; clocks within `skew_ms` of the world's and
  // drifting up to `drift_ppm`, from the seed. Started at once, or by start_all() once a test has
  // set `configure` and `host` (which may read ids()).
  SimNodes(World& world, size_t size, NetworkFaults faults = {}, int64_t skew_ms = 0, int64_t drift_ppm = 0, bool started = true)
      : _world(world), _network(world, faults), _key(written_key(_dir)) {
    for (size_t i = 0; i < size; ++i) {
      const int64_t offset = skew_ms ? static_cast<int64_t>(world.random.below(static_cast<uint64_t>(2 * skew_ms + 1))) - skew_ms : 0;
      const int64_t drift = drift_ppm ? static_cast<int64_t>(world.random.below(static_cast<uint64_t>(2 * drift_ppm + 1))) - drift_ppm : 0;
      _clocks.push_back(std::make_shared<NodeClock>(world, offset, drift));
      // A call lost in the world may hold a wait on it after this cluster has gone.
      world.keep(_clocks.back());
      _nodes.emplace_back();
      _ids.push_back(draw_id());
    }
    if (started) start_all();
  }
  void start_all() {
    for (size_t i = 0; i < _nodes.size(); ++i) start(i);
  }
  ~SimNodes() {
    for (size_t i = 0; i < _nodes.size(); ++i) stop(i);
  }
  SimNodes(const SimNodes&) = delete;
  SimNodes& operator=(const SimNodes&) = delete;

  size_t size() const noexcept { return _nodes.size(); }
  bool up(size_t i) const { return _nodes.at(i) != nullptr; }
  Node& node(size_t i) { return *_nodes.at(i); }
  identity::NodeId id(size_t i) const { return _ids.at(i); }
  // Every node's id, known before any starts (a genesis set names them).
  const std::vector<identity::NodeId>& ids() const noexcept { return _ids; }
  SimNetwork& network() noexcept { return _network; }
  // Node `i`'s own clocks, steady and wall, the ones its Ports name. There before any node starts, so
  // `configure` may read them: to issue a certificate in the world's time, say (0.15.0; Dagda's ask).
  const NodeClock& clock(size_t i) const { return *_clocks.at(i); }
  // Steps node `i`'s clocks forward by `by_ms` (NodeClock::step).
  void step_clock(size_t i, int64_t by_ms) { _clocks.at(i)->step(by_ms); }
  // Steps node `i`'s wall clock alone, forward or back (NodeClock::step_wall).
  void step_wall(size_t i, int64_t by_ms) { _clocks.at(i)->step_wall(by_ms); }

  // What node `i` is configured with; a test may change it before a restart.
  NodeConfig config(size_t i) {
    NodeConfig out;
    out.state_path = _dir.path() / ("node" + std::to_string(i) + "-" + std::to_string(_generation[i]));
    out.key = _key;
    out.listen_host = "127.0.0.1";
    out.advertise_host = "127.0.0.1";
    out.port = SimNetwork::port_of(i);
    if (i != 0) out.bootstrap = {{"127.0.0.1", SimNetwork::port_of(0)}};
    out.inbound = reach::Inbound::yes;
    out.path_class = membership::PathClass::public_path;
    out.heartbeat = std::chrono::milliseconds(100);
    out.dead_after = std::chrono::milliseconds(_network.dead_after_ms);
    out.telemetry_interval = std::chrono::milliseconds(500);
    out.connect_timeout = std::chrono::milliseconds(1000);
    out.version = "0.9.0-sim";
    out.schedule = [this](std::chrono::milliseconds after, std::function<void()> task) { return _world.schedule_cancel(after, std::move(task)); };
    out.transport = _network.transport_for(i, _clocks.at(i));
    // The gates' CPU fixed, as the worker pool's is on a schedule: a real reading would make
    // each run its own.
    out.gate_process_cpu = [] { return 0.0; };
    // A start's fresh ids (its durability epoch, which seeds agreement's backoff, and telemetry's
    // boot id) from the seed, as the node ids are.
    out.fresh_id = [this] { return draw_id(); };
    // A stop here is a crash: it says nothing, and so never waits on the world's one io, which
    // runs only when the test steps it.
    out.leave_notice = std::chrono::milliseconds(0);
    out.keep_list = keep_list;
    if (configure) configure(i, out);
    return out;
  }
  // Whether every node it starts keeps the cluster's list (NodeConfig::keep_list).
  bool keep_list = false;
  // A test's own settings for every node it starts.
  std::function<void(size_t, NodeConfig&)> configure;
  // Whether the ids drawn from now have no served-spaces record, as an earlier version's: no gate holds such a node's spaces
  // back, and it is not founded without a further act.
  bool drawn_by_an_earlier_build = false;
  // What the hosted system serves on node `i` once it has started, every start included:
  // `lost` says its store lost its state (Wipe::store or Wipe::identity), and must not vote
  // until caught up, unless it is new.
  std::function<void(size_t i, Node& node, bool lost)> host;
  // Called on node `i` after it is built and before it starts, every start included: where a
  // hosted system registers its message types, before the routes freze (0.12.0; Mimir's ask).
  std::function<void(size_t i, Node& node)> prepare;
  // Every node's log, kept for a test to look through rather than printed.
  std::shared_ptr<RecordingSink> log = std::make_shared<RecordingSink>();

  void start(size_t i, bool lost = false) {
    _generation.resize(std::max(_generation.size(), i + 1), 0);
    auto settings = config(i);
    // The node's id from the seed, not the operating system's randomness: ids order the rosters
    // and every map keyed by them, so a run replays only if they do. Kept by a restart; a wiped
    // node's new directory draws a new one.
    if (!std::filesystem::exists(settings.state_path / "node-id")) {
      std::filesystem::create_directories(settings.state_path);
      // Its served-spaces record goes before its id, as a node's own first start writes them: an id with no record reads as a
      // node of an older build, which may have served anything.
      if (!drawn_by_an_earlier_build) {
        storage::PosixFileSystem disk;
        identity::store_served_spaces(settings.state_path, {}, disk);
      }
      std::ofstream(settings.state_path / "node-id") << identity::to_string(_ids.at(i)) << "\n";
    }
    // Its own clocks, the world's sink, the root's disk and the cluster's Suite.
    const auto* clock = _clocks.at(i).get();
    auto node = std::make_unique<Node>(_world.io, _root.ports({.time = clock, .wall = clock, .log = log.get()}), std::move(settings));
    if (prepare) prepare(i, *node);
    node->start();
    _nodes.at(i) = std::move(node);
    if (host) host(i, *_nodes.at(i), lost);
  }
  // Stopped, then destroyed once the world's ready handlers have run while it still exists:
  // after its stop nothing it booked on the schedule runs, and its transport, holding its hooks,
  // goes with it. A call it had in flight is never answered.
  void stop(size_t i) {
    if (!_nodes.at(i)) return;
    for (const auto& hook : stopping) hook(i);
    _nodes.at(i)->stop();
    _world.io.restart();
    while (_world.io.poll_one() > 0) {
    }
    _nodes.at(i).reset();
  }
  // Told before node `i` stops: what a test or a fixture holds of it ends with it (the stream
  // directory severs its streams).
  std::vector<std::function<void(size_t)>> stopping;

  // Back as Wipe says.
  void restart(size_t i, Wipe wipe = Wipe::nothing) {
    stop(i);
    if (wipe == Wipe::identity) {
      ++_generation.at(i);
      _ids.at(i) = draw_id();
    }
    start(i, wipe != Wipe::nothing);
  }

 private:
  identity::NodeId draw_id() {
    identity::NodeId id;
    for (auto& byte : id.bytes) byte = static_cast<uint8_t>(_world.random.next());
    return id;
  }

  // The cluster's key, written into `dir` and read back as a node's root reads it.
  static identity::ClusterKey written_key(const TempDir& dir) {
    std::ofstream(dir.path() / "cluster.key") << "sim cluster";
    return test::load_cluster_key(dir.path() / "cluster.key");
  }

  World& _world;
  crypto::openssl::StandardSuite _crypto;
  RootPorts _root{_crypto.suite()};
  SimNetwork _network;
  TempDir _dir;
  identity::ClusterKey _key;
  std::vector<std::shared_ptr<NodeClock>> _clocks;
  std::vector<uint64_t> _generation;
  std::vector<identity::NodeId> _ids;
  std::vector<std::unique_ptr<Node>> _nodes;
};

}  // namespace dannan::test::sim
