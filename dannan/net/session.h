//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <array>
#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/generic/stream_protocol.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"
#include "dannan/export.h"
#include "dannan/net/assembler.h"
#include "dannan/net/channel.h"
#include "dannan/net/message.h"
#include "dannan/net/outbound.h"
#include "dannan/status/log.h"

namespace dannan::net {

// The node's cluster traffic in and out by frame class: every sealed
// fragment with its overhead, handshakes not counted. One instance per node,
// shared by every session it has, dialled or accepted. A count is released
// after what the write did is recorded, so an acquire read that sees it rise
// sees that too.
struct DANNAN_API TransportTraffic {
  static constexpr size_t classes = 6;  // indexed by the frame type's wire value
  std::array<std::atomic<uint64_t>, classes> in_bytes{};
  std::array<std::atomic<uint64_t>, classes> out_bytes{};
  // Retirements whose peer never closed within retire_linger, closed outright at the bound (0.16.0).
  std::atomic<uint64_t> retire_lingers_cut{0};
  void note(bool outbound, sched::FrameType frame, uint64_t bytes) noexcept {
    const auto index = static_cast<size_t>(frame);
    if (index < classes) (outbound ? out_bytes : in_bytes)[index].fetch_add(bytes, std::memory_order_release);
  }
};

// How long a peer may stay silent before it is taken for dead: ClientOptions::dead_after's default, and
// what a finished retirement waits at most for the peer's close (0.16.0).
inline constexpr std::chrono::milliseconds default_dead_after{30000};

// Which end of the connection this session is. The dialler numbers its
// requests odd, the acceptor even, so a request id says who asked.
enum class Role : uint8_t { dialler, acceptor };

// How a call ended: the peer's reply (which may be an error carrying a
// refusal), or, when no reply came, why not.
struct DANNAN_API CallOutcome {
  std::optional<Message> reply;
  std::string failure;
  // Who answered: the peer's record as its handshake carried it, shared by every call on the
  // session rather than copied into each (Dagda's profile). Null when no reply came.
  std::shared_ptr<const membership::NodeRecord> peer;
};

// Whether a call was admitted: its request id, or why not ("peer pending
// reply limit reached", "peer outbound queue full", "peer channel is
// closed"), so a caller can tell a busy route from a dead one.
struct DANNAN_API Admission {
  uint64_t request_id = 0;
  std::string refused;
};

// How a request's handler says that its work moved (0.16.0): note() each time a step of it is done (a part decoded,
// a store's write finished). The session tells the caller only of requests whose count rose since it last told, so a
// handler that is blocked is silent to its caller, whatever its connection does. Never note() from a timer: that makes
// a wedged handler look alive. Copies count together; an empty one counts nothing. Thread-safe, and safe to call
// after the request is answered or its session has gone.
class DANNAN_API Progress {
 public:
  Progress() = default;
  // One that counts, from zero.
  static Progress counted() {
    Progress out;
    out._count = std::make_shared<std::atomic<uint64_t>>(0);
    return out;
  }
  void note() const noexcept {
    if (_count) _count->fetch_add(1, std::memory_order_relaxed);
  }
  uint64_t count() const noexcept { return _count ? _count->load(std::memory_order_relaxed) : 0; }

 private:
  std::shared_ptr<std::atomic<uint64_t>> _count;
};

// The way to answer one inbound request; empty for a notification. Callable
// once, from any thread; a session's reply goes at the request's class and
// is never dropped for capacity, and after the session closes it goes
// nowhere. Later calls do nothing.
class DANNAN_API Reply {
 public:
  Reply() = default;
  explicit Reply(std::function<void(Message)> send, Progress progress = {}) : _send(std::move(send)), _progress(std::move(progress)) {}
  explicit operator bool() const noexcept { return static_cast<bool>(_send); }
  void operator()(Message message) {
    if (auto send = std::exchange(_send, {})) send(std::move(message));
  }
  // Where the request's handler notes its steps (0.16.0); counts nothing for a notification.
  const Progress& progress() const noexcept { return _progress; }

 private:
  std::function<void(Message)> _send;
  Progress _progress;
};

// What a session's owner is told. Called on the session's strand, in
// arrival order; a handler must not block (the server queues the work).
struct DANNAN_API SessionHandlers {
  // A peer's request, or a registered notification (with an empty Reply).
  std::function<void(Frame, Reply)> request;
  // The peer promoted, or cancelled, one of its requests.
  std::function<void(uint64_t, sched::FrameType)> promoted;
  std::function<void(uint64_t)> cancelled;
  // The session ended, and why. Called once.
  std::function<void(std::string)> closed;
};

// How much one session holds of a peer's messages (0.13.0, the audit: set through ClientOptions
// and ServerOptions, which never passed them before). Bounds on a peer's untrusted input; the
// node's to set.
struct DANNAN_API SessionLimits {
  size_t max_incomplete_messages = 64;
  size_t max_incomplete_bytes = 256ull * 1024 * 1024;
  size_t max_message_bytes = 128ull * 1024 * 1024;
  // What it queues to send, and how many calls await replies (0.13.0, the audit).
  OutboundLimits outbound;
  // How often the session tells a caller which of its requests this end still holds unanswered (0.16.0, message::call_progress),
  // so a caller's no-progress watch counts only silence, never work still under way. Shorter than any watch a caller sets:
  // the shortest Dannan sets is agree::first_round (250 ms). Zero: never told, as a 0.15 node.
  std::chrono::milliseconds answer_progress{100};
  // How long from its arrival a request is reported at most (0.16.0): a report means the work may still be moving, so a
  // handler held past this, wedged, goes unreported and its caller's watch cuts it at its round. Above the longest single
  // step a legitimate handler takes (one keep of the largest message, max_message_bytes, on a slow card); at least the
  // round (the node refuses less). Zero: no bound, reported while held.
  std::chrono::milliseconds answer_work{60000};
  // How long a retirement that has finished waits for the peer's close after shutting its own send side (0.16.0), so no
  // write of either end meets a closed reader. Unset: the node's dead_after, a peer silent that long being dead by the
  // heartbeat's rule. Zero: closed outright, as a 0.15 node.
  std::optional<std::chrono::milliseconds> retire_linger;
};

struct DANNAN_API SessionOptions {
  sched::RetainedMemoryLedger* memory = nullptr;
  // Where a frame's opened bytes and a joined message come from, and where an outbound
  // payload goes once it is written; none, plain allocation.
  std::shared_ptr<sched::BufferPool> buffers;
  std::shared_ptr<TransportTraffic> traffic;
  const contract::TimeSource* time = nullptr;  ///< Required: the root's clock; null is std::invalid_argument.
  // Where the session says why it failed. Required; null is std::invalid_argument.
  std::shared_ptr<status::LogSink> log;
  size_t max_incomplete_messages = 64;
  size_t max_incomplete_bytes = 256ull * 1024 * 1024;
  size_t max_message_bytes = 128ull * 1024 * 1024;
  OutboundLimits outbound;
  // SessionLimits::answer_progress and answer_work.
  std::chrono::milliseconds answer_progress{100};
  std::chrono::milliseconds answer_work{60000};
  // SessionLimits::retire_linger; zero closes outright.
  std::chrono::milliseconds retire_linger{default_dead_after};
  // For tests, to order the end of a write against what the reader sees (0.13.0): called on
  // the session's strand when a write completes, with the written frame's message type and
  // what goes on from there; the session goes on, back on its strand, when that is called,
  // from any thread. None: at once.
  std::function<void(MessageType, std::function<void()>)> on_written;
  // For tests, as on_written: called on the strand when the reader meets the peer's close, with what goes on from
  // there (0.16.0). None: at once.
  std::function<void(std::function<void()>)> on_eof;
};

inline constexpr size_t max_try_notify_payload = OutboundLimits{}.try_notify_payload;
inline constexpr size_t max_try_notify_backlog = OutboundLimits{}.try_notify_backlog;

// One authenticated connection to a peer, on one lane, on Asio: a reader and
// a writer on the session's strand, the outbound queue choosing frame by
// frame, calls with their replies, notifications and transfer controls. All
// public members are thread-safe; every completion is posted to the
// executor the caller passed, never run inline.
class DANNAN_API Session : public std::enable_shared_from_this<Session> {
 public:
  using Socket = boost::asio::generic::stream_protocol::socket;

  static std::shared_ptr<Session> create(Socket socket, Established established, Role role, std::shared_ptr<const RouteTable> routes, SessionHandlers handlers,
                                         SessionOptions options = {});
  ~Session();

  // Starts reading and writing.
  void start();

  // Places a call. Admitted, its completion is posted to `executor` exactly
  // once: the reply, or why none came (closed, cancelled). Refused, nothing
  // is posted and the admission says why; refused as closed or retiring,
  // `payload` is left as it was, so the caller can route it again. Waits on
  // nothing.
  // `moving` is noted each time the call moves, as idle_for() starts again (0.16.0): a handler that
  // answers by a call of its own passes its request's, so its caller hears of what that call moves.
  Admission call(MessageType type, Bytes&& payload, sched::FrameType frame, boost::asio::any_io_executor executor, std::function<void(CallOutcome)> done,
                 Progress moving = {});
  // Sends a notification; `sent` (optional) is posted to `executor` with
  // whether it was written. Throws OutboundRefused when the queue will not
  // take it.
  void notify(Message message, sched::FrameType frame, boost::asio::any_io_executor executor, std::function<void(bool)> sent = {});
  // Queues a notification only if it adds no delay ahead of other work: a
  // small one (OutboundLimits::try_notify_payload) may wait behind a backlog of at most
  // try_notify_backlog bytes, a larger one only behind nothing. Size
  // decides, not class: telemetry rides speculative and must survive a busy
  // writer, which still sends more urgent frames first. False if not queued.
  bool try_notify(Message message, sched::FrameType frame);
  // The path under this session moved bytes of the far end's: for a relayed
  // session, whose pings wait behind what is on the circuit, this is proof of
  // life as a byte of a reply is. Nothing says so for a direct connection.
  void note_path_progress();
  contract::TimePoint path_progress() const { return _path_progress.load(); }
  // Cancels a call: it completes at once as cancelled, the peer is told,
  // and a late reply is dropped.
  void cancel(uint64_t request_id);
  // Promotes a call to foreground or read-ahead, here and at the peer.
  void promote(uint64_t request_id, sched::FrameType frame);
  // Ends the session: every waiting call fails, the owner is told why.
  void close(const std::string& why);
  bool is_closed() const;
  // Runs `done` on the session's strand after whatever is already queued there: after
  // close(), once nothing more will reach the owner's handlers.
  void after_queued(std::function<void()> done);
  // Retires the session: no new call is admitted ("peer channel is
  // retiring"), what is in flight is answered both ways, the peer is told
  // (session_retire) once nothing of this end's is queued, and the session
  // closes as "retired" once both ends have said so and it has drained. A
  // peer's notice retires this end too.
  void retire();

  bool usable() const;
  size_t pending() const;
  // How long a call has gone without a byte of its reply, by the session's
  // time source; empty for a call not pending.
  std::optional<contract::Clock::duration> idle_for(uint64_t request_id) const;
  const Established& established() const noexcept { return _established; }
  const membership::NodeRecord& peer() const noexcept { return _established.peer; }
  // The same record, shared: what each call and request on the session carries.
  const std::shared_ptr<const membership::NodeRecord>& peer_record() const noexcept { return _peer_record; }
  Lane lane() const noexcept { return _established.lane; }

 private:
  struct Pending {
    std::function<void(CallOutcome)> done;
    boost::asio::any_io_executor executor;
    contract::TimePoint last_progress;
    Progress moving;
    void moved(contract::TimePoint now) {
      last_progress = now;
      moving.note();
    }
  };
  // A request of the far end's, not yet fully answered. It moved when its handler noted a step, or, once its
  // reply is queued, when this end wrote a part of any message: a reply waiting behind a transfer is on its way.
  struct HeldRequest {
    Progress progress;
    uint64_t told = 0;
    bool replied = false;
    uint64_t wrote = 0;
  };

  Session(Socket socket, Established established, Role role, std::shared_ptr<const RouteTable> routes, SessionHandlers handlers, SessionOptions options);

  bool ours(uint64_t request_id) const noexcept { return (request_id % 2 == 1) == (_role == Role::dialler); }
  void read_header();
  void read_body(size_t size);
  // On the strand: charges the fragment read and passes it on, then reads the next; or, when the
  // ledger cannot hold it now, waits for a release (0.14.0).
  void admit();
  // On the strand: joins one fragment of a message the assembler holds whole but unjoined (an old
  // wire's), delivering it once joined, and posts itself again while any waits.
  void join_step();
  // On the strand, when a read ends in error: a retirement ending after both ends said so, or
  // a failure.
  void read_ended(const boost::system::error_code& error);
  void deliver(Frame frame);
  void queue_reply(uint64_t request_id, sched::FrameType frame, Message message);
  void queue_control(MessageType type, uint64_t target);
  // Telling the far end its requests are still held (0.16.0): armed when one arrives with none
  // armed; at each tick, one call_progress naming the requests that moved since they were last told
  // (none moved: nothing sent), and armed again while any is held.
  void arm_progress() DANNAN_REQUIRES(_mutex);
  void progress_tick();
  // A call_progress from the far end: each named call of ours still pending has made progress.
  void progress_reported(const Bytes& payload);
  void kick_writer();
  void write_next();
  // Called on the strand when the connection breaks.
  void fail(const std::string& why, bool writing = false);
  // Marks the session closed and fails every waiting call; false if it
  // already was. Any thread; the queue is abandoned later, by shut().
  bool mark_closed(const std::string& why);
  // On the strand: ends the socket and tells the owner.
  void shut(const std::string& why);
  // Moves a retirement on: queues this end's notice once nothing else is
  // queued, and once both ends have retired and nothing is left, shuts this
  // end's send side and waits retire_linger for the peer's close.
  void settle();
  // The linger's end: the peer never closed, so this end does, and counts it.
  void linger_ended();

  Socket _socket;
  boost::asio::strand<boost::asio::any_io_executor> _strand;
  const Established _established;
  const std::shared_ptr<const membership::NodeRecord> _peer_record;
  const Role _role;
  const std::shared_ptr<const RouteTable> _routes;
  SessionHandlers _handlers;
  const SessionOptions _options;
  std::atomic<contract::TimePoint> _path_progress{contract::TimePoint{}};
  const std::shared_ptr<std::atomic<bool>> _gone = std::make_shared<std::atomic<bool>>(false);
  // Reader state, on the strand.
  bool _eof_told = false;
  bool _join_posted = false;
  FrameOpener _opener;
  MessageAssembler _assembler;
  std::array<uint8_t, frame_header_size> _header{};
  Bytes _body;
  // The fragment read and not yet admitted: held while the reader waits for memory.
  std::optional<WireFragment> _waiting;
  // Writer state, on the strand.
  FrameSealer _sealer;
  Bytes _wire;
  // Memory work only: the queue, the calls waiting on replies, the ids.
  mutable contract::Mutex _mutex;
  OutboundQueue _queue DANNAN_GUARDED_BY(_mutex);
  std::map<uint64_t, Pending> _pending DANNAN_GUARDED_BY(_mutex);
  uint64_t _next_request DANNAN_GUARDED_BY(_mutex);
  bool _writing DANNAN_GUARDED_BY(_mutex) = false;
  bool _closed DANNAN_GUARDED_BY(_mutex) = false;
  bool _retiring DANNAN_GUARDED_BY(_mutex) = false;
  bool _retire_sent DANNAN_GUARDED_BY(_mutex) = false;
  bool _peer_retired DANNAN_GUARDED_BY(_mutex) = false;
  // This end's send side is shut: nothing more is written, and the peer's close is awaited.
  bool _send_shut DANNAN_GUARDED_BY(_mutex) = false;
  std::shared_ptr<contract::TimeWait> _linger DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<contract::TimeWait> _progress_tick DANNAN_GUARDED_BY(_mutex);
  // One fully answered is dropped at the next tick.
  std::map<uint64_t, HeldRequest> _held DANNAN_GUARDED_BY(_mutex);
  // Fragments of requests and replies written, this end's reports and notifications not among them.
  uint64_t _wrote DANNAN_GUARDED_BY(_mutex) = 0;
};

// The client's and the server's handshakes on a connected socket. The
// handler is called once, on an io thread, with the session established or
// the reason it was not; the caller bounds the wait (a timer that closes the
// socket).
using HandshakeDone = std::function<void(std::exception_ptr, Established)>;
DANNAN_API void async_dial_handshake(Session::Socket& socket, const Credentials& credentials, membership::NodeRecord local, size_t max_frame, Lane lane,
                                     HandshakeDone done, Purpose purpose = Purpose::ordinary, PathToken token = {});
// `remote` is where the connection came from; `expected`, for a punched or
// relayed connection, what its hello must carry.
DANNAN_API void async_accept_handshake(Session::Socket& socket, const Credentials& credentials, membership::NodeRecord local, size_t max_frame, Endpoint remote,
                                       HandshakeDone done, std::optional<Expected> expected = std::nullopt);

}  // namespace dannan::net
