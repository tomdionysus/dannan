//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"
#include "dannan/crypto/ports.h"
#include "dannan/export.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/membership/node_record.h"
#include "dannan/net/client.h"
#include "dannan/supervise/supervised.h"

// Level 0 (wire v1, sections 5 and 6): how two nodes meet when neither can
// dial the other. A node learns its own reachability (its path class and
// candidate addresses) from the addresses peers observe; a pair that is
// not direct is punched through both NATs by a TCP simultaneous open that
// a public node brokers, and failing that relayed through a node that
// forwards for others, which sees only ciphertext. Either way the result is
// a connected stream on which the ordinary handshake runs, proving the
// path's token inside the hello, and then an ordinary route.
namespace dannan::reach {

// The payloads, as wire v1 carries them.
struct DANNAN_API PunchRequest {  // to a broker: punch me through to `target`
  identity::NodeId target;
  net::Lane lane = net::Lane::control;
  // Where the asker's punch port was seen from outside.
  net::Endpoint from;
};
struct DANNAN_API PunchGo {  // from the broker to the target: `peer` is punching to you
  identity::NodeId peer;
  net::Lane lane = net::Lane::control;
  net::PathToken token{};
  net::Endpoint at;
};
struct DANNAN_API PunchReply {  // to either: whether it goes ahead, and the other end's address
  bool accepted = false;
  std::string why;
  net::Endpoint at;
  net::PathToken token{};
};
// `within`, here and in RelayOffer: what is left of the time the whole open has. Whoever takes the
// message ends every wait of its own inside it, counted from when it arrived; on the wire as whole
// milliseconds in 32 bits (0.16.0).
struct DANNAN_API RelayOpen {  // to a relay: open a circuit to `target`
  identity::NodeId target;
  net::Lane lane = net::Lane::control;
  std::chrono::milliseconds within{0};
};
struct DANNAN_API RelayOpenReply {
  uint64_t circuit = 0;  // zero: refused
  std::string why;
  net::PathToken token{};
};
struct DANNAN_API RelayOffer {  // from the relay to the target
  uint64_t circuit = 0;
  identity::NodeId from;
  net::Lane lane = net::Lane::control;
  net::PathToken token{};
  std::chrono::milliseconds within{0};
};
struct DANNAN_API RelayOfferReply {
  bool accepted = false;
  std::string why;
};
// A circuit's chunks are numbered in each direction from zero. Hops may move them
// between sessions, so the far end puts them back in order.
struct DANNAN_API RelayData {
  uint64_t circuit = 0;
  uint64_t sequence = 0;
  net::Bytes bytes;
};
// `chunks`: how many the closing end sent, so the far end finishes after the last;
// unknown_chunks when a relay closes it, having lost an end.
inline constexpr uint64_t unknown_chunks = ~uint64_t{0};
struct DANNAN_API RelayClose {
  uint64_t circuit = 0;
  std::string why;
  uint64_t chunks = unknown_chunks;
};
// From the end that took chunks off the circuit, back along it: this many
// more may be sent.
struct DANNAN_API RelayCredit {
  uint64_t circuit = 0;
  uint64_t chunks = 0;
};

// A circuit's flow control, end to end. An end sends at most this many
// chunks of at most relay_chunk_bytes beyond those the far end has written
// to its session, so what a circuit holds anywhere on the way is bounded,
// and a relay holds at most relay_window_chunks * relay_chunk_bytes for each
// direction of each circuit. Credit goes back in batches.
inline constexpr size_t relay_chunk_bytes = 64 * 1024;
inline constexpr uint64_t relay_window_chunks = 32;
inline constexpr uint64_t relay_credit_batch = 8;
// What an end owing credit for `owed` chunks pays now: whole batches only, so what it has paid
// depends on how many chunks it took and never on how their writes fell.
constexpr uint64_t relay_credit_due(uint64_t owed) noexcept { return owed - owed % relay_credit_batch; }
// How many of a circuit's chunks one hop hands its session at once: enough that
// each hop is not one chunk's write behind the last.
inline constexpr uint64_t relay_pipeline_chunks = 4;
// How many punches through one broker a pair tries while each crosses (connects, then fails
// its handshake) before it goes to the next broker.
inline constexpr int punch_attempts = 3;

DANNAN_API net::Bytes encode(const PunchRequest&);
DANNAN_API net::Bytes encode(const PunchGo&);
DANNAN_API net::Bytes encode(const PunchReply&);
DANNAN_API net::Bytes encode(const RelayOpen&);
DANNAN_API net::Bytes encode(const RelayOpenReply&);
DANNAN_API net::Bytes encode(const RelayOffer&);
DANNAN_API net::Bytes encode(const RelayOfferReply&);
DANNAN_API net::Bytes encode(const RelayData&);
DANNAN_API net::Bytes encode(const RelayClose&);
DANNAN_API net::Bytes encode(const RelayCredit&);
// Each throws net::DecodeError.
DANNAN_API PunchRequest decode_punch_request(std::span<const uint8_t>);
DANNAN_API PunchGo decode_punch_go(std::span<const uint8_t>);
DANNAN_API PunchReply decode_punch_reply(std::span<const uint8_t>);
DANNAN_API RelayOpen decode_relay_open(std::span<const uint8_t>);
DANNAN_API RelayOpenReply decode_relay_open_reply(std::span<const uint8_t>);
DANNAN_API RelayOffer decode_relay_offer(std::span<const uint8_t>);
DANNAN_API RelayOfferReply decode_relay_offer_reply(std::span<const uint8_t>);
DANNAN_API RelayData decode_relay_data(std::span<const uint8_t>);
DANNAN_API RelayClose decode_relay_close(std::span<const uint8_t>);
DANNAN_API RelayCredit decode_relay_credit(std::span<const uint8_t>);

// What a node learns of its own reachability from where peers saw it.
struct DANNAN_API Observation {
  // The local port the probes left from.
  uint16_t local_port = 0;
  // As each probed peer saw it, in order.
  std::vector<net::Endpoint> seen;
};

// A node's path class from its observations, when it takes no inbound
// connection (wire v1, section 5): punchable when two peers saw the same
// external port for one local port (an endpoint-independent mapping), or,
// with one peer, when the port was preserved; relay_only otherwise.
DANNAN_API membership::PathClass classify(const Observation& observation);

// What an observation or a simultaneous open tells of its bound before it waits (0.16.0): expire()
// on it ends the call at once, as its timeout would, on any clock. A caller that stops keeps them.
using BoundTold = std::function<void(const std::shared_ptr<contract::TimeWait>&)>;

// Waits on the network, so never on an io thread: a probe-lane handshake
// from local `port` (zero: any) to `to`, which must authenticate as
// `expected`, and the address the ack says it came from. Bounded by `timeout`
// on `time` (0.16.0), told to `bound_told`. Throws std::runtime_error.
DANNAN_API std::pair<uint16_t, net::Endpoint> observe_from(boost::asio::io_context& io, const contract::TimeSource& time, const net::Credentials& key,
                                                           const membership::NodeRecord& local, uint16_t port, const net::Endpoint& to,
                                                           const identity::NodeId& expected, std::chrono::milliseconds timeout,
                                                           const BoundTold& bound_told = {});

// How a simultaneous open goes (0.13.0, the audit: the caller's, these defaults as before).
struct DANNAN_API PunchOptions {
  // What the connected socket is given, as every other peer socket.
  net::PeerSocketOptions socket;
  // How long one connect attempt waits before it is closed and tried again.
  std::chrono::milliseconds attempt_timeout{700};
  // The pause before another attempt after one failed other than by refusal.
  std::chrono::milliseconds retry_pause{100};
  // Tests only (0.16.0): runs on the open's strand as a connect answers, and the answer is acted on
  // after whatever it queued there, so a test can end the attempt between the two.
  std::function<void()> connect_answered;
};

// A TCP simultaneous open from local `port` to `to`, retried until
// `within` has passed: `done` gets the connected descriptor and its address
// family, or -1 and why not. Waits on nothing. Every wait in it, the window, each attempt's
// timeout and the pauses, is on `time` (0.16.0); the window is told to `bound_told`, and its
// expire() ends the open, an attempt in flight included. The retries' jitter is seeded from
// `entropy`, drawn at the call. Tests only: `retrying` runs on
// the open's strand as a retry begins while the port is listening.
DANNAN_API void simultaneous_open(boost::asio::io_context& io, const contract::TimeSource& time, uint16_t port, const net::Endpoint& to,
                                  std::chrono::milliseconds within, crypto::Entropy& entropy,
                                  std::function<void(int descriptor, int family, std::string why)> done, std::function<void()> retrying = {},
                                  PunchOptions options = {}, const BoundTold& bound_told = {});

struct DANNAN_API PathsConfig {
  /// What the bounds below are told by: the node's; required, and it outlives the Paths.
  const contract::TimeSource* time = nullptr;
  // Where the workers' faults are recorded; none, nowhere readable.
  supervise::SupervisedThreads* threads = nullptr;
  net::Credentials credentials;
  // How long a probe, a broker's or relay's call, and a handshake may take.
  std::chrono::milliseconds connect_timeout{2500};
  // How long a close waits, at a relay or an end, for chunks that may have died with a
  // session before it goes on as if their count were unknown.
  std::chrono::milliseconds finish_wait{30000};
  // Tests only: a relay drops a DATA circuit's chunk this says to, on receipt (`forwarding`
  // false) or as it would forward it, as a session dying with it would; `toward_b` is the
  // chunk's way, to the end the circuit was opened to.
  std::function<bool(uint64_t sequence, bool forwarding, bool toward_b)> drop_hook;
  // Tests only: an end's send of a circuit's chunk this says to is refused as full before it
  // reaches the session, as a session that never drains would, so no room is ever told.
  std::function<bool(uint64_t circuit)> full_hook;
  // Tests only: where a punch this node asked for opens to, given its own punch port and the
  // far end's endpoint the broker answered. A crossed punch (its own port as its target, the
  // fault hosted CI met) is made on demand by answering the first with that port.
  std::function<net::Endpoint(uint16_t local_port, const net::Endpoint& target)> punch_target_hook;
  // Tests only: told on the waiting thread as a wait for a DATA lane to `peer` begins, before it
  // looks at the time again, with how long it may last: a test steps its clock past it.
  std::function<void(const identity::NodeId& peer, std::chrono::milliseconds bound)> lane_wait_hook;
  // How long both ends keep trying a simultaneous open.
  std::chrono::milliseconds punch_window{3000};
  // Whether this node forwards circuits for others. CONTROL circuits are
  // unconditional (a member must always be able to gossip, commit and hold
  // leases); DATA circuits are budgeted: at most this many at once, the
  // rest refused, and every byte counted per circuit in Status. On by default (0.13.0, the audit).
  bool relay = true;
  size_t max_data_circuits = 32;
  // A forced path class (tests and the compose bed); nothing: classified.
  std::optional<membership::PathClass> forced_class;
  // How often a relayed pair whose ends are both punchable tries a punch
  // to move up a class (wire v1, section 5).
  std::chrono::milliseconds upgrade_every{60000};
  // What a punched socket is given, as every other peer socket, and how an open goes (0.13.0, the
  // audit).
  net::PeerSocketOptions socket;
  std::chrono::milliseconds punch_attempt_timeout{700};
  std::chrono::milliseconds punch_retry_pause{100};
  // How many punches through one broker a pair tries while each crosses (connects, then fails its
  // handshake) before it goes to the next broker.
  int punch_attempts = reach::punch_attempts;
  // Threads that make paths (punches and relays); at least 1.
  size_t workers = 2;
  // How many peers a node not taking inbound asks how they see it, to classify its path: two
  // seeing one port is punchable (classify()); at least 1.
  size_t observers = 2;
};

// Relayed bytes for one circuit, for Status.
struct DANNAN_API CircuitStats {
  uint64_t circuit = 0;
  identity::NodeId a;
  identity::NodeId b;
  net::Lane lane = net::Lane::control;
  uint64_t bytes = 0;
  // The lanes its bytes take from the relay to each end.
  net::Lane carrier_a = net::Lane::control;
  net::Lane carrier_b = net::Lane::control;
};

// A circuit this node is an end of, for Status (0.16.0).
struct DANNAN_API CircuitEndStats {
  uint64_t circuit = 0;
  identity::NodeId relay;
  identity::NodeId far_end;
  net::Lane lane = net::Lane::control;
  // The lane to the relay its bytes take now.
  net::Lane carrier = net::Lane::control;
};

struct DANNAN_API PathStats {
  uint64_t punches_tried = 0;
  uint64_t punches_made = 0;
  uint64_t relays_tried = 0;
  uint64_t relays_made = 0;
  uint64_t punches_brokered = 0;
  // Relayed pairs that tried to move up to a punched path, and did.
  uint64_t upgrades_tried = 0;
  uint64_t upgrades_made = 0;
  uint64_t circuits_relayed = 0;
  // DATA circuits refused past the budget.
  uint64_t data_circuits_refused = 0;
  uint64_t relayed_bytes = 0;
  // Circuits this node is an end of.
  uint64_t ends = 0;
  // Each bound's way out, as it happens: an end's close sent with its count unknown after
  // a failure; a relay's held close let go when its last chunks never came; an end that
  // stopped waiting for chunks that never came.
  uint64_t closes_unknown = 0;
  // A relay's circuits closed because it lost a session toward one end.
  uint64_t relay_ends_lost = 0;
  uint64_t relay_closes_expired = 0;
  uint64_t finishes_expired = 0;
  std::vector<CircuitStats> circuits;
  // The circuits this node is an end of (0.16.0).
  std::vector<CircuitEndStats> end_circuits;
};

// Level 0 for one node: the path maker the client asks (make_path), the
// broker's and relay's answers, the target's side of each, the circuits'
// ends, and the classification. The node routes the level 0 types here.
// Thread-safe. Paths are made on its own workers, which wait on the
// network; the handlers wait too, so they run on the server's workers.
class DANNAN_API Paths {
 public:
  // The roster, as the node knows it.
  using Roster = std::function<std::vector<membership::NodeRecord>()>;
  // A call to a known peer that waits for its outcome within the deadline.
  using Caller = std::function<net::CallOutcome(const membership::NodeRecord& peer, net::MessageType type, net::Bytes payload, std::chrono::milliseconds)>;

  // A config without a time, a worker or an observer is std::invalid_argument.
  Paths(boost::asio::io_context& io, PathsConfig config, net::Client& client, std::function<membership::NodeRecord()> self, Roster roster, Caller caller);
  ~Paths();
  Paths(const Paths&) = delete;
  Paths& operator=(const Paths&) = delete;

  // The client's make_path: queued for a worker, which tries a punch
  // through each broker, then each relay, and adopts the first stream made. `within` is how
  // long the caller waits for it, counted from this call: no wait inside outlasts it, at
  // the relay and the far end included, and the punches leave half of it for the relays.
  void make_path(const identity::NodeId& peer, net::Lane lane, std::chrono::milliseconds within, std::function<void(std::string)> failed);

  // The handlers, by type.
  net::Handled punch_request(const membership::NodeRecord& from, const net::Message& request);
  net::Handled punch_go(const membership::NodeRecord& from, const net::Message& request);
  net::Handled relay_open(const membership::NodeRecord& from, const net::Message& request);
  net::Handled relay_offer(const membership::NodeRecord& from, const net::Message& request);
  net::Handled relay_data(const membership::NodeRecord& from, const net::Message& request);
  net::Handled relay_close(const membership::NodeRecord& from, const net::Message& request);
  net::Handled relay_credit(const membership::NodeRecord& from, const net::Message& request);

  // Probes up to two public peers from one local port and classifies this
  // node; waits on the network. Nothing when there is no public peer to ask.
  std::optional<Observation> observe();
  // Drops circuits an end of which has no route left, telling the other;
  // and, at most every upgrade interval per pair, tries to move each relayed
  // pair whose ends are both punchable up to a punch. The lower node id of a
  // pair tries, so the two ends do not punch twice. Waits on nothing.
  void sweep();
  PathStats stats() const;

  // Stops the workers and closes every circuit and pump. An observation or an open under way, here
  // or on a caller's thread, ends at once on any clock: stop() expires its bound (0.16.0).
  void stop();

 private:
  class Pump;
  // What asynchronous completions reach this object through: cleared by
  // stop(), under its mutex, so a late completion finds nobody.
  struct Owner;
  // One direction through a relay. Credit overtakes bytes, so one direction's
  // bytes never hold back the other's; a close goes last, so a circuit's tail
  // arrives. Held chunks are bounded by the window.
  struct Leg {
    std::deque<RelayData> held;
    uint64_t credit = 0;
    std::optional<RelayClose> close;
    // Messages of this direction the next session has taken and not yet written.
    uint64_t in_flight = 0;
    // Chunks of this direction received here, so a close goes on only after the last.
    uint64_t received = 0;
    contract::TimePoint close_since{};
    contract::TimePoint last_received{};
    // One thread hands this leg to the session at a time; `again` asks it to look again.
    bool advancing = false;
    bool again = false;
    bool lost = false;
    net::Lane carrier = net::Lane::control;
  };
  struct Circuit {
    identity::NodeId a;
    identity::NodeId b;
    net::Lane lane = net::Lane::control;
    uint64_t bytes = 0;
    // What waits to go on toward each end, one message at a time.
    Leg to_a;
    Leg to_b;
  };

  void work(std::stop_token stop);
  std::string try_punch(const membership::NodeRecord& self, const membership::NodeRecord& peer, net::Lane lane, contract::TimePoint until);
  std::string try_relay(const membership::NodeRecord& peer, net::Lane lane, contract::TimePoint until);
  // Adopts `descriptor` and waits for the handshake's verdict, which the client's own handshake bound
  // makes sure of; stop() ends the wait whatever the client's clock does (0.16.0).
  std::string adopt_and_wait(int descriptor, int family, const identity::NodeId& peer, net::Lane lane, net::Role role, net::Purpose purpose,
                             net::PathToken token);
  // An end of a circuit at this node: its pump, registered before any byte
  // can arrive for it.
  std::shared_ptr<Pump> open_end(uint64_t circuit, const identity::NodeId& relay, const identity::NodeId& far_end, net::Lane lane, int* session_end,
                                 int* family);
  void close_end(uint64_t circuit, const std::string& why, bool tell_relay, uint64_t chunks = unknown_chunks);
  // A finished end leaves the table, if it is still the one there.
  void forget_end(uint64_t circuit, const Pump* pump);
  // Sends a relay's next message for one direction of `circuit`, if it has one
  // and none is on its way.
  void advance(uint64_t circuit, bool toward_b);
  void advanced(uint64_t circuit, bool toward_b, bool written, bool last);
  // The session toward one end is gone: the other end is told, after what
  // it is still owed.
  void lost(uint64_t circuit, bool toward_b);
  // A control notification that must arrive: waits out a full queue until `until` (the finish
  // bound from now, by default), goes by CONTROL when `lane`'s route is gone, and gives up when
  // that is gone too or the bound passes (the relay's sweep then ends the circuit).
  void send_until_taken(identity::NodeId peer, net::Lane lane, net::Message message, contract::TimePoint until = {});
  // The lane a circuit's bytes take to `peer`: the one the circuit is for, so
  // bulk never waits in front of CONTROL's pings, or CONTROL with no route on it.
  net::Lane carrier_to(const identity::NodeId& peer, net::Lane lane) const;
  // Waits for a DATA route to `peer`, within the connect timeout and half of what is left
  // before `until`, so there is always time to go on by CONTROL without one.
  void await_data_lane(const identity::NodeId& peer, contract::TimePoint until);
  // A worker's wait for an answer that comes on another thread: the first end() wins and wakes it.
  // Nothing in it looks at a clock; whoever starts the wait arms its bound (0.16.0).
  struct Waiter {
    contract::Mutex mutex;
    std::condition_variable_any woken;
    bool done DANNAN_GUARDED_BY(mutex) = false;
    std::string why DANNAN_GUARDED_BY(mutex);
    void end(std::string reason);
    // Waits for end(), on no clock: the bound and stop() are what end it.
    std::string wait();
  };
  // A waiter stop() ends with "stopped", ended so at once if this object has stopped.
  std::shared_ptr<Waiter> make_waiter();
  // What is left before `until`, at most `cap` and at least a millisecond, as a call's deadline.
  std::chrono::milliseconds left(contract::TimePoint until, std::chrono::milliseconds cap) const;
  // What an observation or an open made here tells its bound to: kept while it lasts so stop() can
  // end it, or ended at once if this object has stopped.
  BoundTold keep_bound();
  // Runs `f` once the node's time reaches `at`, if this object has not stopped by then. A wait
  // is dropped by stop(): none outlives the time it waits on.
  void once_at(contract::TimePoint at, std::function<void(Paths&)> f);
  // Looks again at a held close each time the bound could have run out, until it goes.
  void watch_close(uint64_t circuit, bool toward_b);
  void count(uint64_t PathStats::* counter);
  std::optional<membership::NodeRecord> known(const identity::NodeId& id) const;

  // Runs `f` on this object if it has not stopped.
  static void with(const std::shared_ptr<Owner>& owner, const std::function<void(Paths&)>& f);

  boost::asio::io_context& _io;
  const PathsConfig _config;
  const std::shared_ptr<Owner> _owner;
  net::Client& _client;
  const std::function<membership::NodeRecord()> _self;
  const Roster _roster;
  const Caller _caller;

  mutable contract::Mutex _mutex;
  std::condition_variable_any _wake;
  std::deque<std::function<void()>> _queue DANNAN_GUARDED_BY(_mutex);
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
  // As a relay: the circuits through this node.
  std::map<uint64_t, Circuit> _circuits DANNAN_GUARDED_BY(_mutex);
  // As an end: this node's pumps, by circuit.
  std::map<uint64_t, std::shared_ptr<Pump>> _ends DANNAN_GUARDED_BY(_mutex);
  // When each relayed pair may next try to move up.
  std::map<std::pair<identity::NodeId, net::Lane>, contract::TimePoint> _upgrade_after DANNAN_GUARDED_BY(_mutex);
  PathStats _stats DANNAN_GUARDED_BY(_mutex);
  // once_at()'s waits still to come.
  std::map<uint64_t, std::shared_ptr<contract::TimeWait>> _waits DANNAN_GUARDED_BY(_mutex);
  uint64_t _next_wait DANNAN_GUARDED_BY(_mutex) = 0;
  // The bounds of observations and opens under way, ended by stop() (0.16.0).
  std::vector<std::weak_ptr<contract::TimeWait>> _bounds DANNAN_GUARDED_BY(_mutex);
  // The workers' waits under way, ended by stop() (0.16.0).
  std::vector<std::weak_ptr<Waiter>> _waiters DANNAN_GUARDED_BY(_mutex);
  std::vector<std::jthread> _workers;
};

}  // namespace dannan::reach
