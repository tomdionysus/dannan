//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>
#include <boost/system/error_code.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"
#include "dannan/export.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/membership/identity_reset.h"
#include "dannan/net/scheduler.h"
#include "dannan/net/session.h"
#include "dannan/net/socket_options.h"
#include "dannan/net/wire_notices.h"
#include "dannan/status/log.h"

namespace dannan::net {

// Where requests that arrive on the sessions this client dialled go: the
// node's server scheduler, so every request is served by the same workers
// whichever end dialled.
struct DANNAN_API InboundHandlers {
  // The peer's record is shared by every request on its session, never copied per request.
  std::function<void(std::shared_ptr<const membership::NodeRecord> peer, Frame, Reply)> request;
  std::function<void(const identity::NodeId& peer, uint64_t request_id, sched::FrameType)> promoted;
  std::function<void(const identity::NodeId& peer, uint64_t request_id)> cancelled;
};

// A call placed through the client: control over it while it is pending.
// Thread-safe; every operation waits on nothing.
class DANNAN_API CallHandle {
 public:
  // Completes the call at once as cancelled and tells the peer; before the
  // dial finished, the call is never placed. Best effort: "cancelled" means
  // the caller stopped waiting, not that the peer never acted. A cancel that
  // lands as the request is admitted still lets it go out and be cancelled
  // only after it is sent, so a mutation the peer may still apply should be
  // idempotent.
  void cancel();
  // Cancels and ends the session it is on: the peer's job may finish, its
  // reply is dropped.
  void abort();
  void promote(sched::FrameType frame);
  /// Made with the clock its idleness is read on.
  explicit CallHandle(const contract::TimeSource* time);

  // How long the call has gone without a byte of its reply, from when it was
  // made: its dial and its wait to be placed count; max() once it is done.
  std::chrono::milliseconds idle_for() const;

 private:
  friend class Client;
  void placed(const std::shared_ptr<Session>& session, uint64_t request_id);
  void finished();
  // How a cancel completes the call before it is placed: the call's own
  // completion, run once whichever comes first.
  void on_cancel_before_placement(std::function<void()> complete);
  // True if cancelled before placement, so the caller fails the call.
  bool cancelled_before_placement() const;

  const contract::TimeSource* const _time;
  const contract::TimePoint _made;
  mutable contract::Mutex _mutex;
  std::weak_ptr<Session> _session DANNAN_GUARDED_BY(_mutex);
  uint64_t _id DANNAN_GUARDED_BY(_mutex) = 0;
  contract::TimePoint _placed DANNAN_GUARDED_BY(_mutex);
  bool _done DANNAN_GUARDED_BY(_mutex) = false;
  std::function<void()> _complete_cancelled DANNAN_GUARDED_BY(_mutex);
  bool _cancelled DANNAN_GUARDED_BY(_mutex) = false;
  bool _aborted DANNAN_GUARDED_BY(_mutex) = false;
  std::optional<sched::FrameType> _promoted DANNAN_GUARDED_BY(_mutex);
};

// How one call is watched for progress, in place of its type's and its lane's
// settings: a deadline cancels it, a notice only logs. Macha watches a synchronous
// call and leaves an asynchronous one to its caller, so a call says which it is.
struct DANNAN_API CallWatch {
  std::optional<std::chrono::milliseconds> no_progress = std::nullopt;
  std::optional<std::chrono::milliseconds> stall_notice = std::nullopt;
  // Noted each time the call moves (0.16.0, Session::call); empty, nothing.
  Progress moving = {};
};

/// The no-progress deadline that watches a call of `type`: the call's own, else its type's, else its
/// lane's, of `control` and `data`. Zero: none. A transport of the harness's own asks it too, so a
/// call is watched by the same rule there.
DANNAN_API std::chrono::milliseconds no_progress_of(const RouteTable& routes, MessageType type, const CallWatch& watch, std::chrono::milliseconds control,
                                                    std::chrono::milliseconds data);

// What a test makes of one call before it is placed (ClientOptions::call_fault).
// A refused call fails at once with `why`, as if the network had refused it. A
// stalled call is held unanswered, as one to a peer whose link has died: its
// idleness grows from when it was made, and it ends as any unanswered call
// does, by its no-progress watch, its deadline, a cancel or stop, or when the
// test releases the stall. An answered call ends at once with `reply`, as if the
// peer had sent it: a stand-in for an answer no live peer would give (a refusal
// past a bound the startup check keeps out of reach). None puts a byte on the wire.
struct DANNAN_API CallFault {
  enum class Kind { none, refuse, stall, answer };
  Kind kind = Kind::none;
  std::string why;
  Message reply;
  static CallFault refuse(std::string why) { return {Kind::refuse, std::move(why), {}}; }
  static CallFault stall() { return {Kind::stall, {}, {}}; }
  static CallFault answer(Message reply) { return {Kind::answer, {}, std::move(reply)}; }
};

struct DANNAN_API ClientOptions {
  // How this node proves itself and checks its peers.
  Credentials credentials;
  // The node's current record, read at each dial.
  std::function<membership::NodeRecord()> local;
  size_t max_frame = 256 * 1024;
  std::shared_ptr<const RouteTable> routes;
  sched::RetainedMemoryLedger* memory = nullptr;
  // The node's shares for background work (0.16.0), read at each turn; outlive this. None: the defaults.
  const sched::Shares* shares = nullptr;
  // The node's transfer buffers, for its sessions; none, plain allocation.
  std::shared_ptr<sched::BufferPool> buffers;
  // Shared with the node's server: the node's whole cluster traffic.
  std::shared_ptr<TransportTraffic> traffic;
  const contract::TimeSource* time = nullptr;  ///< Required: the root's clock; null is std::invalid_argument.
  // What liveness is judged on: the heartbeat's pings, a call's no-progress watch, a session's
  // path progress. None: `time`. A test that steps `time` far ahead keeps its links on another.
  const contract::TimeSource* liveness_time = nullptr;
  InboundHandlers inbound;
  // Bounds a dial (resolve, connect, handshake), and a call's wait for one. The dial ends at the
  // bound whatever stage it is in (0.16.0): it does not wait for the stage under way, so a name
  // the system's resolver is slow to give holds a call no longer than this.
  std::chrono::milliseconds connect_timeout{5000};
  // After a failed dial to an address, the client's own lane upkeep waits before dialling it
  // again: `dial_backoff` at first, doubling to `dial_backoff_max`; zero: no wait (0.13.0, the
  // audit). A call made meanwhile dials at once, unless `fail_in_backoff`, when it fails as
  // "in retry backoff" without a dial.
  // What each session this client opens holds of a peer's messages.
  SessionLimits session_limits;
  std::chrono::milliseconds dial_backoff{250};
  std::chrono::milliseconds dial_backoff_max{4000};
  bool fail_in_backoff = false;
  // What each dialled peer socket is given (0.13.0, the audit).
  PeerSocketOptions socket;
  // A call that has received no byte of its reply for this long is
  // cancelled and fails transiently, for the caller to retry; zero waits for
  // ever. Per lane, since a DATA reply may legitimately take long to start.
  std::chrono::milliseconds control_no_progress{0};
  std::chrono::milliseconds data_no_progress{0};
  // Logged at debug, again each period, while a call makes no progress; zero
  // for none. A type's registration may name its own, as for the deadlines.
  std::chrono::milliseconds control_stall_notice{0};
  std::chrono::milliseconds data_stall_notice{0};
  // Where the client writes its journal lines. Required; null is std::invalid_argument.
  std::shared_ptr<status::LogSink> log;
  // Health: every heartbeat each peer with a route is pinged on each lane
  // it has; a ping that hangs is abandoned after dead_after / ping_attempts
  // (at least ping_attempt_floor) and retried after ping_retry_pause, and a
  // CONTROL route with no answer for dead_after is closed (0.13.0, the audit:
  // the attempts, floor and pause were fixed at 3, 100 ms and 50 ms).
  std::chrono::milliseconds heartbeat{5000};
  std::chrono::milliseconds dead_after{default_dead_after};
  uint32_t ping_attempts = 3;
  std::chrono::milliseconds ping_attempt_floor{100};
  std::chrono::milliseconds ping_retry_pause{50};
  // How many times a call refused by a session retiring or closing under it is routed again
  // before it fails (0.13.0, the audit: it was 3).
  uint32_t max_reroutes = 3;
  // Told of each peer that answers a CONTROL ping, with its record.
  std::function<void(const membership::NodeRecord&)> alive;
  // Told of each session this client dials or adopts, as its handshake
  // established it: the peer's record (a direct observation) and the
  // certificate it proved, if any. Told before the session reads, so before
  // the client knows whether it is stopping: it may be told of a session that
  // closes at once as "client stopped". Must not wait.
  std::function<void(const Established&)> established;
  // Tests only (0.13.0): called after a call is handed to its session and before
  // its watchdog arms, so a test moves a stepped clock exactly in that gap (the
  // proof 0.12.1's watchdog fix waited for). Must not wait.
  std::function<void()> before_watch;
  // Tests only: consulted before every dial; a non-empty answer is the
  // reason the dial fails, as if the network refused it.
  std::function<std::string(const Endpoint&, Lane)> dial_hook;
  // The name resolver a dial asks (0.16.0): a port, since a name is resolved outside the process, so
  // a test holds a name's answer for as long as it likes and gives it when it chooses. Unset: Asio's
  // resolver, as before. Called on the dial's strand, once for each dial that reaches its resolve,
  // with the peer's host, its port as text, that strand, and `resolved`. Whoever answers runs
  // `resolved` exactly once, posted to `strand` and never inline from another executor, with the
  // error, or with none and the endpoints to connect to in order. Must not wait: it keeps `resolved`
  // and returns. The dial does not wait for the answer past its bound or past stop(): an answer
  // that comes after the dial has ended is dropped, and may come after the client is gone.
  using Resolved = std::function<void(const boost::system::error_code& error, std::vector<boost::asio::ip::tcp::endpoint> endpoints)>;
  std::function<void(const std::string& host, const std::string& service, boost::asio::any_io_executor strand, Resolved resolved)> resolve;
  // Tests only (the owners' seam, P6): consulted as each call is made, with the
  // peer's id when it is known (a call by address to a peer met before has it),
  // the address and the type; see CallFault. Must not call into the client.
  std::function<CallFault(const std::optional<identity::NodeId>& peer, const Endpoint& endpoint, MessageType type)> call_fault;
  // Called with the session just before a call is placed on it, for a test that
  // retires it there.
  std::function<void(Session&)> place_hook;
  // Level 0: asked for a path to a peer that can be neither dialled nor
  // asked to dial back (it takes no inbound connection, and neither does
  // this node, or it has no session here to ask over). The maker hands the
  // path to adopt() when it has one, or calls `failed` with why not; the
  // calls wait for it within path_timeout, which the maker is told as `within`; both count on
  // `time` (0.16.0). Null: such
  // calls fail at once.
  std::function<void(const identity::NodeId& peer, Lane lane, std::chrono::milliseconds within, std::function<void(std::string)> failed)> make_path;
  std::chrono::milliseconds path_timeout{15000};
};

struct DANNAN_API ClientStats {
  uint64_t dials = 0;
  // Calls that waited on a dial already on its way to their peer, by its id or its address,
  // rather than starting one.
  uint64_t dials_joined = 0;
  // Dials that became sessions, counted once the peer's identity has been checked.
  uint64_t connections_created = 0;
  // Routes usable now, whichever end dialled them: a lane to a peer counts once.
  uint64_t canonical_connections = 0;
  uint64_t dial_failures = 0;
  // Health pings sent, retries included.
  uint64_t pings = 0;
  // Calls placed on a route that already existed.
  uint64_t reused = 0;
  // Sessions retired by reconciliation: a simultaneous dial's loser, or a
  // duplicate.
  uint64_t retired = 0;
  // Lanes asked of inbound-incapable peers, and asked of this node.
  uint64_t dial_requests_sent = 0;
  uint64_t dial_requests_received = 0;
  // Level 0's paths asked for, and sessions adopted on them.
  uint64_t paths_requested = 0;
  uint64_t paths_adopted = 0;
};

// Calls peers over two lanes each, CONTROL and DATA: a lane is dialled on
// demand, reused, and shared both ways with the sessions peers opened to
// this node. Concurrent cold callers share one dial. When both ends have
// dialled, the session the lower node id dialled is kept and the other
// retired, so the two ends agree without a word.
//
// A node that accepts no inbound connection (its record's inbound_capable
// flag clear) is never dialled. Peers reach it over the sessions it opened;
// a lane it has not opened is asked for with dial_request over its CONTROL
// session, and the call waits for the reverse dial within the connect
// timeout. Such a node keeps both lanes dialled to every maintained peer,
// since only it can restore its own reachability.
//
// All public members are thread-safe; every completion is posted to the
// executor the caller passed. `local` is called with the route table held,
// so it must not call into the client.
class DANNAN_API Client {
 public:
  using Done = std::function<void(CallOutcome)>;

  Client(boost::asio::io_context& io, ClientOptions options);
  ~Client();
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  // Calls `peer` on the lane its type travels on, dialling the peer's
  // advertised address if no route exists; a dial that reaches another node
  // fails. `done` is posted to `executor` exactly once. The handle controls
  // the call while it is pending. Waits on nothing.
  std::shared_ptr<CallHandle> call(const membership::NodeRecord& peer, MessageType type, Bytes payload, sched::FrameType frame,
                                   boost::asio::any_io_executor executor, Done done, CallWatch watch = {});
  // As above, to an address whose node is not known yet (a bootstrap).
  std::shared_ptr<CallHandle> call(const Endpoint& endpoint, MessageType type, Bytes payload, sched::FrameType frame, boost::asio::any_io_executor executor,
                                   Done done, CallWatch watch = {});

  // A session a peer opened to this node, from the server: a route back.
  void admit(const std::shared_ptr<Session>& session);
  // A connected stream that a level 0 path made to `peer` (punched or
  // relayed), given as its descriptor, which the client owns from here. The
  // handshake runs as `role` with `purpose` and `token` within the connect
  // timeout, the other end must be `peer`, and the session becomes an
  // ordinary route, placing the calls that waited for one. The timeout
  // counts on `time`, as the path's own bounds do (0.16.0). `done`, if
  // given, is posted with why not, empty on success: "handshake timed out"
  // at the timeout and "client stopped" at stop(), each as it happens and
  // not when the handshake's pending read or write is told.
  void adopt(int descriptor, int family, const identity::NodeId& peer, Lane lane, Role role, Purpose purpose, PathToken token,
             std::function<void(std::string)> done = {});
  // Why the route to `peer` on `lane` was opened (ordinary, punched or
  // relayed); nothing without a route.
  std::optional<Purpose> path_of(const identity::NodeId& peer, Lane lane) const;
  // Every route whose session was opened for `purpose`, by peer and lane.
  std::vector<std::pair<identity::NodeId, Lane>> routes_on(Purpose purpose) const;
  // A notification to `peer` over the route it has on `lane`; never dials.
  // False without a route, or when the session refuses it; with
  // `best_effort`, also when it would have to queue behind other traffic.
  bool send(const identity::NodeId& peer, Lane lane, const Message& message, sched::FrameType frame, bool best_effort = false);
  // The same for a sender that paces itself and must lose nothing. Says
  // whether the session took it, its queue is full for now, or there is no
  // route; when taken, `sent` is told on `executor` whether it was written.
  // With `room`, a full queue tells it on `executor` when it takes again, or
  // that the session closed (Session::notify, 0.16.0): a sender waits on
  // that, under a bound of its own, rather than trying again on a timer.
  enum class Paced { taken, full, gone };
  Paced send_paced(const identity::NodeId& peer, Lane lane, Message message, sched::FrameType frame, boost::asio::any_io_executor executor,
                   std::function<void(bool)> sent, std::function<void(bool)> room = {});
  // A wait for a usable route to `peer` on `lane` (0.16.0). `told` is posted
  // to `executor` once: true when the route is there, at once if it is there
  // now, false when the client stops. The look and the registration are made
  // under one lock, so a route that comes between a caller's own look and
  // this call is not missed. No bound of its own: a caller whose bound passes
  // lets go with drop_route_wait() and the id returned (0 when told at once).
  uint64_t when_route(const identity::NodeId& peer, Lane lane, boost::asio::any_io_executor executor, std::function<void(bool)> told);
  void drop_route_wait(uint64_t id);

  // Starts the health pings.
  void start();

  // Notifies every CONTROL route, whichever end dialled it; never dials.
  // Returns how many took it.
  size_t broadcast(const Message& message);
  // As broadcast, at `frame`, but only where it adds no delay
  // (Session::try_notify); sends nothing if the route table is momentarily
  // in use, so a caller on a hot path never waits.
  size_t broadcast_best_effort(const Message& message, sched::FrameType frame);
  // As broadcast_best_effort, but waits for the route table. Still never
  // dials and never waits on a peer.
  size_t broadcast_notify(const Message& message, sched::FrameType frame);
  // Runs `held` while holding the route table. Tests only: the one way to
  // show best effort skipping a busy table.
  void hold_routes_for_test(const std::function<void()>& held);

  // The smoothed CONTROL round trip to a peer, from health pings only.
  std::optional<std::chrono::milliseconds> peer_latency(const identity::NodeId& peer) const;
  std::map<identity::NodeId, std::chrono::milliseconds> peer_latencies() const;

  // A one-shot dial on the probe lane: the handshake must authenticate as
  // `expected`, then the connection closes; never a route. `done` gets the
  // reason it failed, empty on success.
  void probe(const Endpoint& endpoint, const identity::NodeId& expected, boost::asio::any_io_executor executor, std::function<void(std::string)> done);

  // Teaches the client a peer's flags (inbound-capable or not) before a
  // handshake has: membership calls it from the roster.
  void note_peer(const membership::NodeRecord& peer);
  // While this node is inbound-incapable, both lanes are kept dialled to
  // every capable peer `peers` returns, checked each heartbeat.
  void set_maintained_peers(std::function<std::vector<membership::NodeRecord>()> peers);
  // A peer asked this node to dial `lane` to it; dialled at once, under the
  // ordinary backoff, so a peer that keeps losing a lane cannot cause a
  // redial loop.
  void request_lane(const membership::NodeRecord& peer, Lane lane);
  // Handles a dial_request notification from `peer` (the node routes the
  // type here): processed, or failed with 400 for a lane that is not
  // CONTROL or DATA.
  Handled handle_dial_request(const membership::NodeRecord& peer, const Message& request);
  // An identity reset: forgets the addresses it covers and closes the
  // routes to the nodes it names there, so the next call dials afresh and
  // checks who answers.
  void invalidate_identity_association(const membership::IdentityReset& reset);
  // Closes this node's routes to `peer` on `lane`, both directions.
  void close_route(const identity::NodeId& peer, Lane lane, const std::string& why);
  // The path under the route to `peer` on `lane` moved the far end's bytes:
  // its pings are waiting behind them, so the peer is alive.
  void note_path_progress(const identity::NodeId& peer, Lane lane);
  // Starts dialling `lane` to `peer` unless a route or a dial is there already.
  // Never waits.
  void open_lane(const membership::NodeRecord& peer, Lane lane);

  bool has_route(const identity::NodeId& peer, Lane lane) const;
  ClientStats stats() const;
  // The lane `type` travels on: DATA for a type registered only there.
  Lane lane_for(MessageType type) const;
  const std::shared_ptr<TransportTraffic>& traffic() const noexcept { return _options.traffic; }

  // Fails every pending call at once, closes every route, and admits
  // nothing more. Ends each dial and adoption in flight, whatever stage it
  // is in, and waits for that ending: a turn of the dial's strand, never the
  // system's resolver or a peer (0.16.0). A resolver call already inside the
  // operating system finishes when it will, and what it answers touches
  // nothing of the client, which may be destroyed once this returns. Must
  // not run on the io context's only thread.
  void stop();

  // Tests only: ends the stall on the calls a fault holds to `peer` (every
  // peer when none), failing each as "stall released", as a link that timed
  // out; how many it failed. Calls made after it are asked of the fault again.
  size_t release_stalled(const std::optional<identity::NodeId>& peer = std::nullopt);
  // The calls a fault holds now, not yet ended.
  size_t stalled() const;

 private:
  struct Call {
    MessageType type{};
    Bytes payload;
    sched::FrameType frame = sched::FrameType::control;
    boost::asio::any_io_executor executor;
    Done done;
    // Times this call has been re-routed off a session that retired or
    // closed under it.
    uint32_t reroutes = 0;
    std::shared_ptr<CallHandle> handle;
    CallWatch watch{};
    // The node the call named, if it did: a dial it joined by address may reach another.
    std::optional<identity::NodeId> expect;
  };
  struct Target {
    std::optional<identity::NodeId> id;
    Endpoint endpoint;
  };
  struct Dialling;
  struct Pending;
  struct Probe;
  // Calls waiting for an inbound-incapable peer to dial a lane back, or
  // for a level 0 path to it.
  struct ReverseWait {
    std::vector<Call> calls;
    std::shared_ptr<Pending> timer;
    std::string backoff_key;
    bool path = false;
    // Waiting for the peer's own session, after a dial of this end's was retired.
    bool peers_session = false;
  };
  struct Backoff {
    unsigned failures = 0;
    contract::TimePoint retry_after{};
  };
  using RouteKey = std::pair<identity::NodeId, Lane>;
  using Retire = std::vector<std::shared_ptr<Session>>;

  // A call a fault holds; the call is taken out once, by whatever ends it.
  struct Stalled {
    std::optional<identity::NodeId> peer;
    mutable contract::Mutex mutex;
    std::optional<Call> call DANNAN_GUARDED_BY(mutex);
    bool pending() const;
    std::optional<Call> take();
  };

  void call(Target target, Call call);
  // Holds a call the fault stalled, watched as it would be once placed.
  void stall(Target target, Call call);
  // The no-progress deadline and the stall notice that watch `call` on `lane`.
  std::pair<std::chrono::milliseconds, std::chrono::milliseconds> watch_of(const Call& call, Lane lane) const;
  // A call's completion, run once: by its end, or by a cancel before it is placed.
  static Done once(CallHandle& handle, const boost::asio::any_io_executor& executor, Done done);
  // Places `call` on `session`; one refused because the session retired or
  // closed under it is routed again (a simultaneous dial's loser), at most
  // a few times. `target` is where it is going.
  void place(const std::shared_ptr<Session>& session, Call call, const Target& target);
  static void fail(Call& call, std::string why);
  // Dials `target` on `lane`; `finished` is told the session or why not.
  void dial(Target target, Lane lane, std::function<void(std::shared_ptr<Session>, std::string)> finished);
  void dialled(const std::string& key, const Target& target, Lane lane, std::shared_ptr<Session> session, std::string why);
  std::shared_ptr<Session> route_locked(const identity::NodeId& peer, Lane lane) DANNAN_REQUIRES(_mutex);
  void reconcile_locked(const RouteKey& key, Retire& retire) DANNAN_REQUIRES(_mutex);
  // Remembered in _held for stop().
  void hold_locked(const std::shared_ptr<Session>& session) DANNAN_REQUIRES(_mutex);
  // Retires the losers, remembering them so stop() closes them too.
  void retire_sessions(Retire& retire) DANNAN_EXCLUDES(_mutex);
  void end_operation();
  // Records a dial's outcome against its address and lane: a failure backs
  // off 250 ms doubling to 4 s, a success clears it.
  void observe_dial(const std::string& key, bool success);
  void observe_dial_locked(const std::string& key, bool success) DANNAN_REQUIRES(_mutex);
  size_t notify_routes(const Message& message, sched::FrameType frame, bool wait);
  std::vector<std::shared_ptr<Session>> control_routes_locked() const DANNAN_REQUIRES(_mutex);
  // What liveness is judged on: liveness_time, else time. Backoff stays on time.
  const contract::TimeSource* liveness_time() const noexcept { return _options.liveness_time ? _options.liveness_time : _options.time; }
  // The health loop, on its strand.
  void arm_heartbeat();
  void await_heartbeat();
  void health_pass();
  // Keeps a probe's wait for stop() to expire, letting go of those over. On the health strand.
  void hold_probe_wait(const std::shared_ptr<contract::TimeWait>& wait);
  void attempt(const std::shared_ptr<Probe>& probe);
  void redial(const std::shared_ptr<Probe>& probe);
  void answered(const std::shared_ptr<Probe>& probe, CallOutcome outcome);
  void retry(const std::shared_ptr<Probe>& probe);
  // How long one health ping waits before it is abandoned and retried.
  std::chrono::milliseconds ping_budget() const;
  void await_ping(const std::shared_ptr<Probe>& probe);
  void await_retry(const std::shared_ptr<Probe>& probe, contract::TimePoint resume_at);
  // Lanes a peer asked for, and those an incapable node maintains. On the
  // health strand.
  void open_lanes();
  // Dials `peer` on `lane` with no call waiting, unless a route, a dial or
  // a backoff is already there.
  void ensure_lane(const membership::NodeRecord& peer, Lane lane);
  bool capable_locked(const identity::NodeId& peer) const DANNAN_REQUIRES(_mutex);
  bool local_capable() const;
  // Asks an incapable peer for `key`'s lane over `control`, and arms the
  // wait for its reverse dial.
  void await_peers_session(Target target, Lane lane, Call call);
  void ask_for_lane(const RouteKey& key, const std::shared_ptr<Session>& control, const std::shared_ptr<Pending>& timer);
  void reverse_expired(const RouteKey& key, const std::shared_ptr<Pending>& timer);
  // Arms `timer`'s bound on the health strand, unless the client has stopped.
  void arm_wait(const RouteKey& key, const std::shared_ptr<Pending>& timer);
  // Asks the path maker for `key`, the wait already armed.
  void ask_for_path(const RouteKey& key, const std::shared_ptr<Pending>& timer);
  // Fails the calls waiting on `key` under `timer`, with `why`.
  void abandon_wait(const RouteKey& key, const std::shared_ptr<Pending>& timer, const std::string& why);
  // How a session reaches the node's workers, and its options.
  SessionHandlers handlers_for(const membership::NodeRecord& peer) const;
  SessionOptions session_options() const;
  // A session this end dialled over an adopted path: installed as dialled,
  // and the calls waiting for it placed.
  void install_dialled(const std::shared_ptr<Session>& session);

  boost::asio::io_context& _io;
  ClientOptions _options;
  const status::ScopedLogger _log;
  // The congestion control's absence is warned of once.
  std::atomic<bool> _warned_of_congestion_control{false};
  WireNotices _wire_notices;
  const identity::NodeId _self;
  boost::asio::strand<boost::asio::io_context::executor_type> _health_strand;
  // The health pass running; on the health strand.
  std::weak_ptr<void> _health_pass;
  // The wait for the next heartbeat, and each probe's wait for its ping's bound or its retry's
  // pause, on liveness_time(); stop() expires them. On the health strand.
  std::shared_ptr<contract::TimeWait> _heartbeat;
  std::vector<std::weak_ptr<contract::TimeWait>> _probe_waits;
  contract::TimePoint _next_heartbeat{};  // on the health strand

  mutable contract::Mutex _mutex;
  std::condition_variable _idle;
  std::map<RouteKey, std::shared_ptr<Session>> _outbound DANNAN_GUARDED_BY(_mutex);
  std::map<RouteKey, std::shared_ptr<Session>> _inbound DANNAN_GUARDED_BY(_mutex);
  // Every session this client made a route, and every one it retired, until it
  // closes: stop() closes those still open, which may hold calls, however they
  // left the tables. A peer's notice retires a session without this end being
  // told, and the next lookup drops it from its table.
  std::vector<std::weak_ptr<Session>> _held DANNAN_GUARDED_BY(_mutex);
  // Dials in flight by peer (or address) and lane, with the calls waiting
  // on each.
  std::map<std::string, std::vector<Call>> _dials DANNAN_GUARDED_BY(_mutex);
  // Each dial in flight under its address and lane too, to its key in _dials: a call by id
  // and a bootstrap by address share one dial to one peer, whichever came first.
  std::map<std::string, std::string> _dials_at DANNAN_GUARDED_BY(_mutex);
  // Calls a fault holds (ClientOptions::call_fault), by the order they came; one
  // that ended (its watch, a cancel) stays listed until released or stopped.
  std::map<uint64_t, std::shared_ptr<Stalled>> _stalled DANNAN_GUARDED_BY(_mutex);
  uint64_t _next_stalled DANNAN_GUARDED_BY(_mutex) = 1;
  // when_route()'s waits not yet told, by id (0.16.0).
  struct RouteWait {
    RouteKey key;
    boost::asio::any_io_executor executor;
    std::function<void(bool)> told;
  };
  std::map<uint64_t, RouteWait> _route_waits DANNAN_GUARDED_BY(_mutex);
  uint64_t _next_route_wait DANNAN_GUARDED_BY(_mutex) = 1;
  // The waits for `key`'s route, taken off the list if a usable route is there now.
  std::vector<RouteWait> take_route_waits_locked(const RouteKey& key) DANNAN_REQUIRES(_mutex);
  static void tell_route_waits(std::vector<RouteWait> waits, bool there);
  std::map<Endpoint, identity::NodeId> _endpoint_ids DANNAN_GUARDED_BY(_mutex);
  std::set<std::shared_ptr<Dialling>> _dialling DANNAN_GUARDED_BY(_mutex);
  std::map<std::string, Backoff> _backoff DANNAN_GUARDED_BY(_mutex);
  std::map<identity::NodeId, double> _latency_ms DANNAN_GUARDED_BY(_mutex);
  bool _health_started DANNAN_GUARDED_BY(_mutex) = false;
  // Each peer's flags, from handshakes, calls and note_peer(); a peer not
  // listed is taken as capable.
  std::map<identity::NodeId, uint32_t> _peer_capabilities DANNAN_GUARDED_BY(_mutex);
  std::map<RouteKey, membership::NodeRecord> _requested DANNAN_GUARDED_BY(_mutex);
  std::function<std::vector<membership::NodeRecord>()> _maintained DANNAN_GUARDED_BY(_mutex);
  std::map<RouteKey, ReverseWait> _reverse DANNAN_GUARDED_BY(_mutex);
  std::set<std::shared_ptr<Pending>> _reverse_timers DANNAN_GUARDED_BY(_mutex);
  ClientStats _stats DANNAN_GUARDED_BY(_mutex);
  size_t _operations DANNAN_GUARDED_BY(_mutex) = 0;
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace dannan::net
