//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// One authenticated session on Asio: calls, replies, notifications, transfer
// controls and close, over a socketpair. The inventory's transport rows
// "pending-reply limit per connection (512); a route that refuses says why",
// "an in-flight call can be cancelled, aborted or promoted, on both sides",
// "cluster traffic in and out by frame class", and the executor rule: every
// completion is posted to the caller's executor, never run inline.

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/local/connect_pair.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>

#include "dannan/contract/exception.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/net/session.h"
#include "dannan/test/fixtures/cluster_key.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
}  // namespace

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::net {
namespace {

namespace asio = boost::asio;
using namespace std::chrono_literals;
using sched::FrameType;

// An io context running on its own threads for the test's life, and the Suite its sessions use.
struct Io {
  crypto::openssl::StandardSuite crypto;
  asio::io_context context;
  asio::executor_work_guard<asio::io_context::executor_type> work{context.get_executor()};
  std::vector<std::thread> threads;
  explicit Io(int count = 3) {
    for (int i = 0; i < count; ++i) threads.emplace_back([this] { context.run(); });
  }
  ~Io() {
    work.reset();
    context.stop();
    for (auto& thread : threads) thread.join();
  }
};

Credentials test_key(const crypto::Suite& suite) {
  test::TempDir dir;
  std::ofstream(dir.path() / "k") << "session test";
  return Credentials(suite, test::load_cluster_key(dir.path() / "k"));
}

membership::NodeRecord record(const std::string& host) {
  membership::NodeRecord node;
  node.id = identity::NodeId::random();
  node.host = host;
  node.port = 7437;
  return node;
}

constexpr MessageType put_object = message_type("test/put_object");
constexpr MessageType news_for_test = message_type("test/news_for_test");

std::shared_ptr<const RouteTable> table() {
  auto routes = RouteTable::with_dannan_types();
  routes.add({"test/news_for_test", Lanes::both, Frames::any, true});
  routes.add({"test/put_object", Lanes::data, Frames::not_control, false});
  return std::make_shared<const RouteTable>(std::move(routes));
}

// A connected pair of sessions, handshaken on the given lane.
struct Pair {
  Io& io;
  std::shared_ptr<Session> dialler;
  std::shared_ptr<Session> acceptor;
  std::promise<std::string> dialler_closing;
  std::promise<std::string> acceptor_closing;
  std::shared_future<std::string> dialler_closed = dialler_closing.get_future().share();
  std::shared_future<std::string> acceptor_closed = acceptor_closing.get_future().share();
  std::shared_ptr<TransportTraffic> traffic = std::make_shared<TransportTraffic>();
  // The two sockets again, for a test to break one direction of.
  int dialler_end = -1;
  int acceptor_end = -1;

  Pair(Io& on, SessionHandlers dialler_handlers, SessionHandlers acceptor_handlers, Lane lane = Lane::control, size_t max_frame = 65536,
       sched::RetainedMemoryLedger* memory = nullptr, std::shared_ptr<const RouteTable> dialler_routes = nullptr,
       std::shared_ptr<status::LogSink> log = nullptr, bool start_dialler = true, bool start_acceptor = true,
       std::function<void(MessageType, std::function<void()>)> acceptor_written = nullptr, OutboundLimits dialler_outbound = {},
       std::function<void(MessageType, std::function<void()>)> dialler_written = nullptr, const crypto::Suite* dialler_frames = nullptr,
       const contract::TimeSource* time = nullptr, std::chrono::milliseconds answer_progress = SessionOptions{}.answer_progress,
       std::function<void(std::function<void()>)> acceptor_eof = nullptr, std::chrono::milliseconds dialler_linger = SessionOptions{}.retire_linger,
       std::chrono::milliseconds acceptor_linger = SessionOptions{}.retire_linger)
      : io(on) {
    asio::local::stream_protocol::socket a(io.context), b(io.context);
    asio::local::connect_pair(a, b);
    dialler_end = ::dup(a.native_handle());
    acceptor_end = ::dup(b.native_handle());
    Session::Socket sa(io.context, Session::Socket::protocol_type(AF_UNIX, SOCK_STREAM), a.release());
    Session::Socket sb(io.context, Session::Socket::protocol_type(AF_UNIX, SOCK_STREAM), b.release());
    const auto key = test_key(io.crypto.suite());
    // A refusal crosses to this thread as its text, said on the thread the handshake ended on: the two
    // threads never share one exception. This thread throws its own, which fails the test as before.
    using Answered = std::variant<Established, std::string>;
    std::promise<Answered> dialled, accepted;
    const auto answers = [](std::promise<Answered>& with) {
      return [&with](std::exception_ptr refusal, Established done) {
        if (!refusal) return with.set_value(Answered(std::in_place_type<Established>, std::move(done)));
        try {
          std::rethrow_exception(refusal);
        } catch (...) {
          with.set_value(Answered(std::in_place_type<std::string>, contract::describe_current_exception()));
        }
      };
    };
    async_dial_handshake(sa, key, record("10.0.0.1"), max_frame, lane, answers(dialled));
    async_accept_handshake(sb, key, record("10.0.0.2"), max_frame, {"127.0.0.1", 1}, answers(accepted));
    const auto opened = [](std::promise<Answered>& with, const std::string& whose) {
      auto answered = with.get_future().get();
      if (const auto* why = std::get_if<std::string>(&answered)) throw std::runtime_error(whose + " handshake was refused: " + *why);
      return std::get<Established>(std::move(answered));
    };
    auto d = opened(dialled, "the dialler's");
    auto c = opened(accepted, "the acceptor's");
    // For a test to stand inside the sealing of the dialler's frames: the handshake had the real one.
    if (dialler_frames) d.suite = dialler_frames;
    dialler_handlers.closed = [this, inner = dialler_handlers.closed](std::string why) {
      if (inner) inner(why);
      dialler_closing.set_value(why);
    };
    acceptor_handlers.closed = [this, inner = acceptor_handlers.closed](std::string why) {
      if (inner) inner(why);
      acceptor_closing.set_value(why);
    };
    SessionOptions options;
    options.time = time ? time : &real_time;
    options.answer_progress = answer_progress;
    options.memory = memory;
    options.traffic = traffic;
    options.log = log ? log : std::make_shared<status::NullSink>();
    auto dialler_options = options;
    dialler_options.outbound = dialler_outbound;
    dialler_options.on_written = std::move(dialler_written);
    dialler_options.retire_linger = dialler_linger;
    dialler =
        Session::create(std::move(sa), std::move(d), Role::dialler, dialler_routes ? dialler_routes : table(), std::move(dialler_handlers), dialler_options);
    auto acceptor_options = options;
    acceptor_options.on_written = std::move(acceptor_written);
    acceptor_options.on_eof = std::move(acceptor_eof);
    acceptor_options.retire_linger = acceptor_linger;
    acceptor = Session::create(std::move(sb), std::move(c), Role::acceptor, table(), std::move(acceptor_handlers), acceptor_options);
    if (start_dialler) dialler->start();
    if (start_acceptor) acceptor->start();
  }
  // The close handlers reach into this object: wait until both have run.
  ~Pair() {
    dialler->close("test over");
    acceptor->close("test over");
    dialler_closed.wait_for(10s);
    acceptor_closed.wait_for(10s);
    ::close(dialler_end);
    ::close(acceptor_end);
  }
};

// Answers every request with its payload, as `reply_type`.
SessionHandlers echo(MessageType reply_type = message::ok) {
  SessionHandlers handlers;
  handlers.request = [reply_type](Frame frame, Reply reply) {
    if (reply) reply({reply_type, frame.message.payload, {}});
  };
  return handlers;
}

// The promise is shared: a completion that arrives after the wait gave up
// must not reach into a finished frame.
CallOutcome call_and_wait(Session& session, MessageType type, Bytes payload, FrameType frame, asio::any_io_executor executor) {
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto future = done->get_future();
  const auto admitted = session.call(type, std::move(payload), frame, executor, [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  if (!admitted.refused.empty()) return CallOutcome{std::nullopt, admitted.refused, {}};
  if (future.wait_for(10s) != std::future_status::ready) return CallOutcome{std::nullopt, "test timed out", {}};
  return future.get();
}

// Whether `check` holds within ten seconds of real time: a wait on another thread's work, not a clock.
template <class Check>
bool within_ten_seconds(Check check) {
  for (int spin = 0; spin < 2000; ++spin) {
    if (check()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return check();
}

TEST(Session, ACallIsAnsweredOnTheCallersExecutor) {
  Io io;
  Pair pair(io, echo(), echo(message::members_reply));
  auto strand = asio::make_strand(io.context);
  std::promise<bool> on_strand;
  std::promise<CallOutcome> outcome;
  pair.dialler->call(message::members, Bytes{1, 2, 3}, FrameType::control, strand, [&](CallOutcome result) {
    on_strand.set_value(strand.running_in_this_thread());
    outcome.set_value(std::move(result));
  });
  EXPECT_TRUE(on_strand.get_future().get());
  const auto result = outcome.get_future().get();
  ASSERT_TRUE(result.reply);
  EXPECT_EQ(result.reply->type, message::members_reply);
  EXPECT_EQ(result.reply->payload, Bytes({1, 2, 3}));
}

// Either end may call: the dialler numbers its requests odd, the acceptor
// even, so the two never collide.
TEST(Session, BothEndsCallWithRequestIdsThatNeverCollide) {
  Io io;
  std::mutex mutex;
  std::vector<uint64_t> seen_by_acceptor, seen_by_dialler;
  auto record_into = [&](std::vector<uint64_t>& seen) {
    SessionHandlers handlers;
    handlers.request = [&](Frame frame, Reply reply) {
      {
        std::lock_guard lock(mutex);
        seen.push_back(frame.request_id);
      }
      reply({message::ok, {}, {}});
    };
    return handlers;
  };
  Pair pair(io, record_into(seen_by_dialler), record_into(seen_by_acceptor));
  for (int i = 0; i < 3; ++i) {
    EXPECT_TRUE(call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor()).reply);
    EXPECT_TRUE(call_and_wait(*pair.acceptor, message::members, {}, FrameType::control, io.context.get_executor()).reply);
  }
  std::lock_guard lock(mutex);
  for (const auto id : seen_by_acceptor) EXPECT_EQ(id % 2, 1u);
  for (const auto id : seen_by_dialler) EXPECT_EQ(id % 2, 0u);
}

TEST(Session, ALargeMessageCrossesInFragments) {
  Io io;
  Pair pair(io, echo(), echo(), Lane::data, 4096);
  Bytes big(1 << 20);
  for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<uint8_t>(i * 31);
  const auto result = call_and_wait(*pair.dialler, put_object, big, FrameType::loader, io.context.get_executor());
  ASSERT_TRUE(result.reply);
  EXPECT_EQ(result.reply->payload, big);
}

TEST(Session, ANotificationIsDispatchedWithoutAReply) {
  Io io;
  std::promise<Frame> heard;
  SessionHandlers listening;
  listening.request = [&](Frame frame, Reply reply) {
    EXPECT_FALSE(reply);
    heard.set_value(std::move(frame));
  };
  Pair pair(io, echo(), std::move(listening));
  std::promise<bool> sent;
  pair.dialler->notify({message::telemetry, Bytes{7}, {}}, FrameType::speculative, io.context.get_executor(), [&](bool ok) { sent.set_value(ok); });
  EXPECT_TRUE(sent.get_future().get());
  const auto frame = heard.get_future().get();
  EXPECT_EQ(frame.request_id, 0u);
  EXPECT_EQ(frame.message.type, message::telemetry);
}

// The budget is per session; the refusal says why, so the caller can tell
// it from a dead link.
TEST(Session, HoldsNoMoreThanItsPendingReplyBudgetAndSaysWhy) {
  Io io;
  test::Gate gate;
  test::GateOpener opener(gate);
  SessionHandlers held;
  std::mutex mutex;
  std::vector<Reply> replies;
  bool holding = true;
  // Holds every request until released, then answers at once.
  held.request = [&](Frame, Reply reply) {
    std::lock_guard lock(mutex);
    if (holding)
      replies.push_back(std::move(reply));
    else
      reply({message::members_reply, {}, {}});
  };
  Pair pair(io, echo(), std::move(held));
  std::atomic<size_t> answered{0};
  const auto received = [&] {
    std::lock_guard lock(mutex);
    return replies.size();
  };
  // In batches the writer drains, so the outbound queue (256 messages) never
  // binds first: it is the tighter limit while calls pile up unwritten.
  for (size_t issued = 0; issued < max_pending_replies;) {
    for (size_t i = 0; i < 32; ++i, ++issued) {
      const auto admitted = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [&](CallOutcome) { ++answered; });
      ASSERT_TRUE(admitted.refused.empty()) << issued << ": " << admitted.refused;
    }
    for (int spin = 0; spin < 2000 && received() < issued; ++spin) std::this_thread::sleep_for(1ms);
    ASSERT_EQ(received(), issued);
  }
  const auto refused = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  EXPECT_NE(refused.refused.find("pending reply limit"), std::string::npos);
  // Every admitted call is answered once its handler replies.
  for (int spin = 0; spin < 1000; ++spin) {
    {
      std::lock_guard lock(mutex);
      if (replies.size() == max_pending_replies) break;
    }
    std::this_thread::sleep_for(5ms);
  }
  {
    std::lock_guard lock(mutex);
    ASSERT_EQ(replies.size(), max_pending_replies);
    holding = false;
    for (auto& reply : replies) reply({message::members_reply, {}, {}});
  }
  for (int spin = 0; spin < 1000 && answered.load() < max_pending_replies; ++spin) std::this_thread::sleep_for(5ms);
  EXPECT_EQ(answered.load(), max_pending_replies);
  EXPECT_TRUE(call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor()).reply);
}

// A cancelled call completes at once, the peer is told, and the reply its
// handler gives later is never delivered.
TEST(Session, ACancelledCallIsToldSoAndThePeerToo) {
  Io io;
  std::promise<uint64_t> peer_heard;
  std::promise<Reply> held_reply;
  std::atomic_bool holding_one{false};
  SessionHandlers holding;
  // Holds the first request; answers the rest.
  holding.request = [&](Frame, Reply reply) {
    if (!holding_one.exchange(true))
      held_reply.set_value(std::move(reply));
    else
      reply({message::members_reply, {}, {}});
  };
  holding.cancelled = [&](uint64_t id) { peer_heard.set_value(id); };
  Pair pair(io, echo(), std::move(holding));
  std::promise<CallOutcome> outcome;
  const auto admitted = pair.dialler->call(MessageType{1999}, {}, FrameType::control, io.context.get_executor(),
                                           [&](CallOutcome result) { outcome.set_value(std::move(result)); });
  auto reply = held_reply.get_future().get();
  pair.dialler->cancel(admitted.request_id);
  const auto result = outcome.get_future().get();
  EXPECT_FALSE(result.reply);
  EXPECT_NE(result.failure.find("cancelled"), std::string::npos);
  EXPECT_EQ(peer_heard.get_future().get(), admitted.request_id);
  reply({message::ok, {}, {}});
  EXPECT_TRUE(call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor()).reply);
}

// A handler that throws answers its request with a 500; the session goes on.
TEST(Session, AThrowingHandlerAnswersAndTheSessionLives) {
  Io io;
  SessionHandlers throwing;
  throwing.request = [](Frame, Reply) { throw std::runtime_error("handler broke"); };
  Pair pair(io, echo(), std::move(throwing));
  for (int i = 0; i < 2; ++i) {
    const auto result = call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor());
    ASSERT_TRUE(result.reply);
    const auto refusal = refusal_of(*result.reply);
    ASSERT_TRUE(refusal);
    EXPECT_EQ(refusal->status, 500);
    EXPECT_EQ(refusal->message, "handler broke");
  }
  EXPECT_TRUE(pair.dialler->usable());
}

TEST(Session, APromotionReachesThePeer) {
  Io io;
  std::promise<std::pair<uint64_t, FrameType>> promoted;
  std::promise<Reply> held_reply;
  SessionHandlers holding;
  holding.request = [&](Frame, Reply reply) { held_reply.set_value(std::move(reply)); };
  holding.promoted = [&](uint64_t id, FrameType frame) { promoted.set_value({id, frame}); };
  Pair pair(io, echo(), std::move(holding), Lane::data);
  std::promise<CallOutcome> outcome;
  const auto admitted = pair.dialler->call(put_object, Bytes{1}, FrameType::speculative, io.context.get_executor(),
                                           [&](CallOutcome result) { outcome.set_value(std::move(result)); });
  auto reply = held_reply.get_future().get();
  pair.dialler->promote(admitted.request_id, FrameType::foreground);
  const auto [id, frame] = promoted.get_future().get();
  EXPECT_EQ(id, admitted.request_id);
  EXPECT_EQ(frame, FrameType::foreground);
  reply({message::ok, {}, {}});
  EXPECT_TRUE(outcome.get_future().get().reply);
}

// A closing session fails every call waiting on it, and each side's owner
// hears that it closed.
TEST(Session, ClosingFailsEveryPendingCallAndTellsBothSides) {
  Io io;
  std::promise<Reply> held_reply;
  SessionHandlers holding;
  holding.request = [&](Frame, Reply reply) { held_reply.set_value(std::move(reply)); };
  Pair pair(io, echo(), std::move(holding));
  std::promise<CallOutcome> outcome;
  pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [&](CallOutcome result) { outcome.set_value(std::move(result)); });
  auto reply = held_reply.get_future().get();
  pair.acceptor->close("shutting down");
  const auto result = outcome.get_future().get();
  EXPECT_FALSE(result.reply);
  EXPECT_FALSE(result.failure.empty());
  EXPECT_EQ(pair.acceptor_closed.get(), "shutting down");
  EXPECT_FALSE(pair.dialler_closed.get().empty());
  EXPECT_FALSE(pair.dialler->usable());
  // A reply after close goes nowhere, and does not crash.
  reply({message::ok, {}, {}});
}

// A call on a closed session still completes, on its executor, never inline.
TEST(Session, ACallOnAClosedSessionIsRefusedAndNeverCompletesInline) {
  Io io;
  Pair pair(io, echo(), echo());
  pair.dialler->close("done");
  const auto refused =
      pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) { ADD_FAILURE() << "completed"; });
  EXPECT_FALSE(refused.refused.empty());
}

TEST(Session, CountsTrafficByClassInBothDirections) {
  Io io;
  Pair pair(io, echo(), echo(), Lane::data);
  ASSERT_TRUE(call_and_wait(*pair.dialler, put_object, Bytes(10000, 1), FrameType::loader, io.context.get_executor()).reply);
  const auto loader = static_cast<size_t>(FrameType::loader);
  // Both sessions share one count here: what went out came in. The reply is counted out when
  // the acceptor's write completes, which the dialler can outrun by reading it first (hosted
  // clang build): waited for, not read at once.
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (pair.traffic->out_bytes[loader].load() != pair.traffic->in_bytes[loader].load() && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  EXPECT_EQ(pair.traffic->out_bytes[loader].load(), pair.traffic->in_bytes[loader].load());
  EXPECT_GE(pair.traffic->out_bytes[loader].load(), 10000u + frame_overhead);
}

// Retirement drains, then closes: nothing new is admitted, what is in flight
// is answered, and once both ends have said so (protocol 23's session_retire)
// both close. A connection that lost a simultaneous dial is retired, never
// cut, so no call on it fails.
TEST(Session, RetiringAdmitsNothingNewAndClosesOnceDrained) {
  Io io;
  std::mutex mutex;
  std::vector<Reply> held;
  std::promise<void> arrived;
  SessionHandlers holding;
  holding.request = [&](Frame, Reply reply) {
    std::lock_guard lock(mutex);
    held.push_back(std::move(reply));
    arrived.set_value();
  };
  Pair pair(io, echo(), holding);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  const auto admitted = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(),
                                           [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(admitted.refused.empty());
  arrived.get_future().wait();
  pair.dialler->retire();
  EXPECT_FALSE(pair.dialler->usable());
  const auto refused = call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor());
  EXPECT_FALSE(refused.reply);
  EXPECT_NE(refused.failure.find("retiring"), std::string::npos) << refused.failure;
  // Still draining: neither end has closed.
  EXPECT_EQ(pair.dialler_closed.wait_for(100ms), std::future_status::timeout);
  {
    std::lock_guard lock(mutex);
    held.front()({message::members_reply, {}, {}});
  }
  auto future = done->get_future();
  ASSERT_EQ(future.wait_for(5s), std::future_status::ready);
  const auto outcome = future.get();
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->type, message::members_reply);
  ASSERT_EQ(pair.dialler_closed.wait_for(5s), std::future_status::ready);
  ASSERT_EQ(pair.acceptor_closed.wait_for(5s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
}

// Once both ends have said they retire, the peer may close as this end's notice reaches it, and
// this end can read that close before its own write's completion settles it (hosted clang build,
// 2026-12-01: "peer closed"). The acceptor's notice write is held until the dialler's close has
// been read: the acceptor still ends retired, every time.
TEST(Session, AClosedReadAfterBothRetiredIsARetirement) {
  Io io;
  std::mutex mutex;
  std::function<void()> held;
  std::promise<void> holding;
  auto written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::session_retire) return go_on();
    std::lock_guard lock(mutex);
    held = std::move(go_on);
    holding.set_value();
  };
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, written);
  pair.dialler->retire();
  ASSERT_EQ(holding.get_future().wait_for(5s), std::future_status::ready);
  // The dialler has both notices and closes; the acceptor reads that while its write is held.
  ASSERT_EQ(pair.dialler_closed.wait_for(5s), std::future_status::ready);
  ASSERT_EQ(pair.acceptor_closed.wait_for(5s), std::future_status::ready);
  {
    std::lock_guard lock(mutex);
    held();
  }
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
}

// Once this end's notice is queued, nothing follows it (0.16.0): a far end holding both notices closes without waiting,
// so a notification written after it would meet the close ("Broken pipe") and be lost anyway. It is refused, told not
// sent. Forced: the acceptor retires first and its notice's completion is held; the dialler's answering notice is held
// so that it cannot close; the acceptor notifies; both are released.
TEST(Session, NothingIsWrittenAfterThisEndsRetirementNotice) {
  Io io;
  std::mutex mutex;
  std::vector<MessageType> wrote;
  std::function<void()> acceptor_go_on;
  std::promise<void> acceptor_holding;
  auto acceptor_written = [&](MessageType type, std::function<void()> go_on) {
    std::unique_lock lock(mutex);
    wrote.push_back(type);
    if (type != message::session_retire) {
      lock.unlock();
      return go_on();
    }
    acceptor_go_on = std::move(go_on);
    acceptor_holding.set_value();
  };
  std::function<void()> dialler_go_on;
  std::promise<void> dialler_holding;
  auto dialler_written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::session_retire) return go_on();
    std::lock_guard lock(mutex);
    dialler_go_on = std::move(go_on);
    dialler_holding.set_value();
  };
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, log, true, true, acceptor_written, {}, dialler_written);
  pair.acceptor->retire();
  ASSERT_EQ(acceptor_holding.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_EQ(dialler_holding.get_future().wait_for(10s), std::future_status::ready);
  auto told = std::make_shared<std::promise<bool>>();
  auto sent = told->get_future();
  pair.acceptor->notify({news_for_test, {}, {}}, FrameType::control, io.context.get_executor(), [told](bool ok) { told->set_value(ok); });
  {
    std::lock_guard lock(mutex);
    acceptor_go_on();
  }
  ASSERT_EQ(sent.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(sent.get());
  EXPECT_EQ(log->count(status::LogLevel::debug, "notification refused: this end's retire notice is queued"), 1u);
  {
    std::lock_guard lock(mutex);
    const auto notice = std::find(wrote.begin(), wrote.end(), message::session_retire);
    ASSERT_NE(notice, wrote.end());
    EXPECT_EQ(std::next(notice), wrote.end()) << "something was written after this end's notice";
    dialler_go_on();
  }
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
}

// A finished retirement shuts only its send side and closes on the peer's close (0.16.0), so a write the peer made
// before reading this end's last word reaches an open reader. Forced: the acceptor's cancel of its call to the dialler
// is queued behind its own notice, whose completion is held; the dialler answers the call, finishes and ends its side;
// the acceptor's reading of that end is held; then the acceptor writes the cancel. A dialler that closed outright
// would fail the acceptor "Broken pipe".
TEST(Session, ACancelCrossingTheLastReplyMeetsNoClosedReader) {
  Io io;
  test::SteppedTime time;
  std::mutex mutex;
  std::vector<Reply> held;
  std::promise<void> arrived;
  SessionHandlers holding;
  holding.request = [&](Frame, Reply reply) {
    std::lock_guard lock(mutex);
    held.push_back(std::move(reply));
    arrived.set_value();
  };
  std::function<void()> notice_go_on;
  std::promise<void> notice_held;
  auto acceptor_written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::session_retire) return go_on();
    std::lock_guard lock(mutex);
    notice_go_on = std::move(go_on);
    notice_held.set_value();
  };
  std::function<void()> eof_go_on;
  std::promise<void> eof_held;
  auto acceptor_eof = [&](std::function<void()> go_on) {
    std::lock_guard lock(mutex);
    eof_go_on = std::move(go_on);
    eof_held.set_value();
  };
  Pair pair(io, holding, echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, acceptor_written, {}, nullptr, nullptr, &time, 0ms, acceptor_eof);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  const auto admitted = pair.acceptor->call(message::members, {}, FrameType::control, io.context.get_executor(),
                                            [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(admitted.refused.empty());
  ASSERT_EQ(arrived.get_future().wait_for(10s), std::future_status::ready);
  pair.dialler->retire();
  ASSERT_EQ(notice_held.get_future().wait_for(10s), std::future_status::ready);
  pair.acceptor->cancel(admitted.request_id);
  auto cancelled = done->get_future();
  ASSERT_EQ(cancelled.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(cancelled.get().reply);
  {
    std::lock_guard lock(mutex);
    held.front()({message::members_reply, {}, {}});
  }
  ASSERT_EQ(eof_held.get_future().wait_for(10s), std::future_status::ready);
  {
    std::lock_guard lock(mutex);
    notice_go_on();
  }
  // The acceptor has written its cancel and finished in turn, shutting only its send side and arming its linger; the
  // dialler closes on that end. Only then is the acceptor's reading of the dialler's end let go. Not counted by the
  // clock's live watchers: the dialler's close takes its own linger off, so a count may never see both at once.
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  ASSERT_NE(pair.acceptor_closed.wait_for(0s), std::future_status::ready) << "the acceptor closed outright: " << pair.acceptor_closed.get();
  {
    std::lock_guard lock(mutex);
    eof_go_on();
  }
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
  EXPECT_EQ(pair.traffic->retire_lingers_cut.load(), 0u);
}

// A peer that never closes is waited for retire_linger and no longer, on the session's clock, and counted (0.16.0).
// Forced: the acceptor's notice write and its reading of the dialler's end are both held, so it neither finishes nor
// closes; the dialler finishes on the notice it has read.
TEST(Session, APeerThatNeverClosesIsCutAtTheLinger) {
  Io io;
  test::SteppedTime time;
  std::mutex mutex;
  std::function<void()> notice_go_on;
  std::promise<void> notice_held;
  auto acceptor_written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::session_retire) return go_on();
    std::lock_guard lock(mutex);
    notice_go_on = std::move(go_on);
    notice_held.set_value();
  };
  std::function<void()> eof_go_on;
  std::promise<void> eof_held;
  auto acceptor_eof = [&](std::function<void()> go_on) {
    std::lock_guard lock(mutex);
    eof_go_on = std::move(go_on);
    eof_held.set_value();
  };
  const auto linger = 2000ms;
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, acceptor_written, {}, nullptr, nullptr, &time, 0ms, acceptor_eof,
            linger);
  pair.dialler->retire();
  ASSERT_EQ(notice_held.get_future().wait_for(10s), std::future_status::ready);
  ASSERT_EQ(eof_held.get_future().wait_for(10s), std::future_status::ready) << "the dialler never ended its side";
  ASSERT_TRUE(time.await_watchers(1, 10s)) << "no linger armed";
  EXPECT_EQ(pair.dialler_closed.wait_for(0s), std::future_status::timeout) << "closed outright, without waiting for the peer";
  time.advance(linger - 1ms);
  EXPECT_EQ(pair.dialler_closed.wait_for(100ms), std::future_status::timeout) << "closed before the linger";
  time.advance(1ms);
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_EQ(pair.traffic->retire_lingers_cut.load(), 1u);
  {
    std::lock_guard lock(mutex);
    notice_go_on();
    eof_go_on();
  }
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
}

// The cancel still frees a far end whose handler is wedged (0.16.0): the far end, owing nothing once cancelled,
// finishes, and both close on each other's end with the clock standing still. A guard on what the half-close keeps.
TEST(Session, ACancelStillFreesAWedgedHandlerFromRetirement) {
  Io io;
  test::SteppedTime time;
  std::mutex mutex;
  std::vector<Reply> held;
  std::promise<void> arrived;
  SessionHandlers wedged;
  wedged.request = [&](Frame, Reply reply) {
    std::lock_guard lock(mutex);
    held.push_back(std::move(reply));
    arrived.set_value();
  };
  Pair pair(io, echo(), wedged, Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr, &time, 0ms);
  const auto admitted = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_TRUE(admitted.refused.empty());
  ASSERT_EQ(arrived.get_future().wait_for(10s), std::future_status::ready);
  pair.dialler->retire();
  EXPECT_EQ(pair.dialler_closed.wait_for(100ms), std::future_status::timeout) << "closed with a call pending";
  pair.dialler->cancel(admitted.request_id);
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
  EXPECT_EQ(pair.traffic->retire_lingers_cut.load(), 0u);
  std::lock_guard lock(mutex);
  held.front()({message::members_reply, {}, {}});
}

// An end that closes outright, as a 0.15 node does (retire_linger zero), and one that lingers retire together, in
// both orders: the wire is unchanged, and the lingering end closes on the outright one's close.
TEST(Session, AnOutrightEndAndALingeringEndRetireTogether) {
  for (const bool dialler_outright : {true, false}) {
    Io io;
    test::SteppedTime time;
    Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr, &time, 0ms, nullptr,
              dialler_outright ? 0ms : 2000ms, dialler_outright ? 2000ms : 0ms);
    (dialler_outright ? pair.acceptor : pair.dialler)->retire();
    ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready) << dialler_outright;
    ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready) << dialler_outright;
    EXPECT_EQ(pair.dialler_closed.get(), "retired") << dialler_outright;
    EXPECT_EQ(pair.acceptor_closed.get(), "retired") << dialler_outright;
    EXPECT_EQ(pair.traffic->retire_lingers_cut.load(), 0u) << dialler_outright;
  }
}

// A call already answered has nothing left on the far end to cancel or hurry, so neither control is written for it
// (0.16.0): written after this end's retire notice it would meet a far end that closed on its last reply.
TEST(Session, NoTransferControlIsWrittenForACallAlreadyAnswered) {
  Io io;
  std::mutex mutex;
  std::vector<MessageType> wrote;
  auto dialler_written = [&](MessageType type, std::function<void()> go_on) {
    {
      std::lock_guard lock(mutex);
      wrote.push_back(type);
    }
    go_on();
  };
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, dialler_written);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  const auto admitted = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(),
                                           [done](CallOutcome outcome) { done->set_value(std::move(outcome)); });
  ASSERT_TRUE(admitted.refused.empty());
  auto answered = done->get_future();
  ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(answered.get().reply);
  pair.dialler->cancel(admitted.request_id);
  pair.dialler->promote(admitted.request_id, FrameType::foreground);
  // Written behind anything the two queued: once it is out, they were written or never queued.
  auto marked = std::make_shared<std::promise<bool>>();
  auto marker = marked->get_future();
  pair.dialler->notify({news_for_test, {}, {}}, FrameType::control, io.context.get_executor(), [marked](bool ok) { marked->set_value(ok); });
  ASSERT_EQ(marker.wait_for(10s), std::future_status::ready);
  ASSERT_TRUE(marker.get());
  std::lock_guard lock(mutex);
  EXPECT_EQ(std::count(wrote.begin(), wrote.end(), message::cancel_transfer), 0);
  EXPECT_EQ(std::count(wrote.begin(), wrote.end(), message::promote_foreground), 0);
}

// The peer's retirement is honoured: this end stops admitting, drains its own
// calls, and answers with its own notice.
TEST(Session, APeersRetirementRetiresThisEndToo) {
  Io io;
  Pair pair(io, echo(), echo());
  pair.acceptor->retire();
  ASSERT_EQ(pair.dialler_closed.wait_for(5s), std::future_status::ready);
  ASSERT_EQ(pair.acceptor_closed.wait_for(5s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
  EXPECT_FALSE(pair.dialler->usable());
}

// Draws from the real entropy, and lets another thread go first once. A frame's nonce is drawn after
// the writer has taken the fragment from the queue and before its payload is read to be sealed.
class MeetingEntropy final : public crypto::Entropy {
 public:
  explicit MeetingEntropy(crypto::Entropy& inner) : _inner(inner) {}
  void fill(std::span<uint8_t> out) override {
    if (_meet.exchange(false)) _meeting();
    _inner.fill(out);
  }
  void at_the_next_draw(std::function<void()> meeting) {
    _meeting = std::move(meeting);
    _meet.store(true);
  }

 private:
  crypto::Entropy& _inner;
  std::function<void()> _meeting;
  std::atomic<bool> _meet{false};
};

// Seals as the real one does, having first read every byte it is given in this, instrumented, code:
// the real one reads them inside the crypto library, which ASan does not see.
class ReadingAead final : public crypto::Aead {
 public:
  explicit ReadingAead(const crypto::Aead& real) : _real(real) {}
  crypto::AlgorithmId id() const noexcept override { return _real.id(); }
  size_t key_size() const noexcept override { return _real.key_size(); }
  size_t nonce_size() const noexcept override { return _real.nonce_size(); }
  size_t tag_size() const noexcept override { return _real.tag_size(); }
  crypto::Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext,
                     std::span<const uint8_t> aad) const override {
    read(plaintext);
    return _real.seal(key, nonce, plaintext, aad);
  }
  std::optional<crypto::Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const override {
    return _real.open(key, nonce, sealed, aad);
  }
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override {
    read(in);
    _real.seal_into(key, nonce, in, out, aad, tag);
  }
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override {
    return _real.open_into(key, nonce, tag, in, out, aad);
  }

 private:
  void read(std::span<const uint8_t> bytes) const {
    uint8_t sum = 0;
    for (const auto byte : bytes) sum = static_cast<uint8_t>(sum + byte);
    _sum.fetch_add(sum, std::memory_order_relaxed);
  }
  const crypto::Aead& _real;
  mutable std::atomic<uint8_t> _sum{0};
};

// Forced: another thread closes the session, and its close() has returned, while the writer is
// sealing a fragment. The rule is that the queue the fragment lives in is dropped on the session's
// strand, not under the closer; dropped by the closer, the payload being sealed is freed memory,
// which ASan shows (the liveness close found it) through the reading Aead.
TEST(Session, ClosingFromAnotherThreadMidTransferIsSafe) {
  Io io;
  const crypto::Suite& s = io.crypto.suite();
  MeetingEntropy entropy(s.entropy);
  ReadingAead reading(s.frames);
  const crypto::Suite meeting{entropy, s.exchange, s.identity, s.verifier, reading, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
  Pair pair(io, {}, {}, Lane::data, 4096, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, &meeting);
  std::atomic<bool> closed_inside{false};
  entropy.at_the_next_draw([&] {
    std::thread([&] { pair.dialler->close("closed mid-transfer"); }).join();
    closed_inside.store(pair.dialler->is_closed());
  });
  const auto outcome = call_and_wait(*pair.dialler, put_object, Bytes(2 << 20, 9), FrameType::loader, io.context.get_executor());
  EXPECT_FALSE(outcome.reply);
  EXPECT_EQ(outcome.failure, "peer channel closed: closed mid-transfer");
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "closed mid-transfer");
  // The strand ran the sealing to its end before it dropped the queue and told the owner.
  EXPECT_TRUE(closed_inside.load());
}

// Opens as the real one does, and once, on opening the frame whose plaintext is `marked`, lets
// another thread go first: after the frame is read and opened, before the session admits it.
class MeetingOpener final : public crypto::Aead {
 public:
  MeetingOpener(const crypto::Aead& real, Bytes marked) : _real(real), _marked(std::move(marked)) {}
  std::function<void()> met;
  crypto::AlgorithmId id() const noexcept override { return _real.id(); }
  size_t key_size() const noexcept override { return _real.key_size(); }
  size_t nonce_size() const noexcept override { return _real.nonce_size(); }
  size_t tag_size() const noexcept override { return _real.tag_size(); }
  crypto::Bytes seal(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> plaintext,
                     std::span<const uint8_t> aad) const override {
    return _real.seal(key, nonce, plaintext, aad);
  }
  std::optional<crypto::Secret> open(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> sealed,
                                     std::span<const uint8_t> aad) const override {
    return _real.open(key, nonce, sealed, aad);
  }
  void seal_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> in, std::span<uint8_t> out,
                 std::span<const uint8_t> aad, std::span<uint8_t> tag) const override {
    _real.seal_into(key, nonce, in, out, aad, tag);
  }
  bool open_into(std::span<const uint8_t> key, std::span<const uint8_t> nonce, std::span<const uint8_t> tag, std::span<const uint8_t> in,
                 std::span<uint8_t> out, std::span<const uint8_t> aad) const noexcept override {
    const bool opened = _real.open_into(key, nonce, tag, in, out, aad);
    if (opened && std::equal(out.begin(), out.end(), _marked.begin(), _marked.end()) && !_met.exchange(true) && met) met();
    return opened;
  }

 private:
  const crypto::Aead& _real;
  const Bytes _marked;
  mutable std::atomic<bool> _met{false};
};

// Forced: another thread closes the session, and its close() has returned, after the reader has read
// and opened a frame and before the session admits it. close() promises nothing is admitted once it
// returns: admit() looks whether the session closed, and the frame goes no further. Without that look
// the handler, not yet cleared (that is shut()'s, on the strand), is handed the frame.
TEST(Session, AFrameOpenedAsAnotherThreadClosesIsNotAdmitted) {
  Io io;
  const crypto::Suite& s = io.crypto.suite();
  const Bytes marked(64, 5);
  MeetingOpener opener(s.frames, marked);
  const crypto::Suite meeting{s.entropy, s.exchange, s.identity, s.verifier, opener, s.kdf, s.mac, s.hash, s.certificates, s.passwords, s.tls, s.kdf_v1};
  std::atomic<int> heard{0};
  SessionHandlers listening;
  listening.request = [&](Frame, Reply) { ++heard; };
  Pair pair(io, std::move(listening), {}, Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, &meeting);
  std::atomic<bool> closed_inside{false};
  opener.met = [&] {
    std::thread([&] { pair.dialler->close("closed as it read"); }).join();
    closed_inside.store(pair.dialler->is_closed());
  };
  pair.acceptor->notify({message::telemetry, marked, {}}, FrameType::control, io.context.get_executor(), [](bool) {});
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.dialler_closed.get(), "closed as it read");
  EXPECT_TRUE(closed_inside.load());
  EXPECT_EQ(heard.load(), 0);
}

// A user type's notification is the user's: it reaches the handler whether or
// not this node registered the type; Dannan decides nothing about it.
TEST(Session, AnUnregisteredUserNotificationReachesTheHandler) {
  Io io;
  std::promise<Frame> arrived;
  SessionHandlers handlers;
  handlers.request = [&](Frame frame, Reply reply) {
    EXPECT_FALSE(reply);
    arrived.set_value(std::move(frame));
  };
  Pair pair(io, echo(), handlers);
  pair.dialler->notify({MessageType{1999}, Bytes{1, 2}, {}}, FrameType::speculative, io.context.get_executor());
  auto future = arrived.get_future();
  ASSERT_EQ(future.wait_for(5s), std::future_status::ready);
  const auto frame = future.get();
  EXPECT_EQ(frame.message.type, MessageType{1999});
  EXPECT_EQ(frame.message.payload, Bytes({1, 2}));
  EXPECT_TRUE(pair.acceptor->usable());
}

// Offers `payload` on the session: moved from when the call is admitted, the caller's still when it is refused.
static Admission offer(Session& session, Bytes& payload, const boost::asio::any_io_executor& executor) {
  return session.call(message::members, std::move(payload), FrameType::control, executor, [](CallOutcome) {});
}

// A call refused because the session retired or closed under it keeps its
// payload, so the client can route it again without having copied it. Both sides retired, the
// session closes (0.13.0), so by the call it may be retiring or already closed.
TEST(Session, ARefusedCallKeepsItsPayload) {
  Io io;
  Pair pair(io, echo(), echo());
  pair.dialler->retire();
  Bytes payload(1000, 7);
  const auto admitted = offer(*pair.dialler, payload, io.context.get_executor());
  EXPECT_TRUE(admitted.refused == "peer channel is retiring" || admitted.refused == "peer channel is closed") << admitted.refused;
  EXPECT_EQ(payload, Bytes(1000, 7));
}

// How many calls await replies at once is the session's limits' (0.13.0, the audit): past it a
// call is refused, its payload kept. The acceptor never starts, so nothing is answered.
TEST(Session, PendingRepliesAreBoundedByTheLimits) {
  Io io;
  OutboundLimits limits;
  limits.max_pending_replies = 1;
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, false, nullptr, limits);
  const auto first = pair.dialler->call(message::members, Bytes{1}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  EXPECT_TRUE(first.refused.empty()) << first.refused;
  Bytes payload(10, 7);
  const auto second = offer(*pair.dialler, payload, io.context.get_executor());
  EXPECT_EQ(second.refused, "peer pending reply limit reached");
  EXPECT_EQ(payload, Bytes(10, 7));
  pair.acceptor->start();
}

// A reply says who answered: the peer's record as the handshake carried it.
TEST(Session, AReplyNamesThePeer) {
  Io io;
  Pair pair(io, echo(), echo());
  const auto outcome = call_and_wait(*pair.dialler, message::members, {}, FrameType::control, io.context.get_executor());
  ASSERT_TRUE(outcome.reply);
  ASSERT_TRUE(outcome.peer);
  EXPECT_EQ(outcome.peer->id, pair.dialler->peer().id);
  EXPECT_EQ(outcome.peer->host, "10.0.0.2");
  // Shared by the session's calls, not copied into each.
  EXPECT_EQ(outcome.peer, pair.dialler->peer_record());
}

// A peer whose table differs sends a frame off its lane: the session ends, and the
// handler never sees it.
TEST(Session, AFrameOffItsLaneEndsTheSessionUndispatched) {
  Io io;
  auto permissive = RouteTable::with_dannan_types();
  permissive.add({"test/put_object", Lanes::both, Frames::any, false});
  std::atomic<int> dispatched{0};
  SessionHandlers acceptor;
  acceptor.request = [&](Frame, Reply) { ++dispatched; };
  Pair pair(io, {}, std::move(acceptor), Lane::control, 65536, nullptr, std::make_shared<const RouteTable>(std::move(permissive)));
  std::promise<CallOutcome> done;
  (void)pair.dialler->call(put_object, Bytes(10, 1), FrameType::foreground, io.context.get_executor(),
                           [&](CallOutcome outcome) { done.set_value(std::move(outcome)); });
  auto future = done.get_future();
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(future.get().reply);
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(dispatched.load(), 0);
}

// Which side and which direction a session failed on, in Macha's words:
// net.cpp:1632, :1711, :3550 and :4386.
TEST(Session, AFailureIsSaidBySideAndDirection) {
  Io io;
  const auto notify = [&](Session& session) { session.notify({MessageType{9}, Bytes(1024, 1), {}}, FrameType::control, io.context.get_executor()); };
  // Each side alone is started, so nothing can answer its half-close: the
  // write is the only thing that can fail.
  {
    auto log = std::make_shared<test::RecordingSink>();
    Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, log, true, false);
    ::shutdown(pair.dialler_end, SHUT_WR);
    notify(*pair.dialler);
    ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(log->count(status::LogLevel::debug, "peer writer: "), 1u);
  }
  {
    auto log = std::make_shared<test::RecordingSink>();
    Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, log, false, true);
    ::shutdown(pair.acceptor_end, SHUT_WR);
    notify(*pair.acceptor);
    ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(log->count(status::LogLevel::debug, "accepted peer writer: "), 1u);
  }
  {
    auto log = std::make_shared<test::RecordingSink>();
    Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, log);
    pair.acceptor->close("done");
    ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(log->count(status::LogLevel::debug, "peer channel: peer closed"), 1u);
  }
  {
    auto log = std::make_shared<test::RecordingSink>();
    Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, log);
    pair.dialler->close("done");
    ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(log->count(status::LogLevel::debug, "RPC session: peer closed"), 1u);
  }
}

// Macha's numbers, net.hpp:161-175: the rules are asserted elsewhere by name,
// so these are what pins the values.
TEST(Limits, TheOutboundAndPendingLimitsAreMachas) {
  EXPECT_EQ(max_pending_replies, 512u);
  EXPECT_EQ(max_outbound_messages, 256u);
  EXPECT_EQ(max_outbound_bytes, 128ull * 1024 * 1024);
  EXPECT_EQ(small_message, 64u * 1024);
  EXPECT_EQ(small_reserve_messages, 32u);
  EXPECT_EQ(small_reserve_bytes, 8ull * 1024 * 1024);
  EXPECT_EQ(max_outbound_with_refusals, 768u);
}

namespace {
// The sealed bytes of one notification, read off the wire before the far
// session has started.
Bytes sealed_notification(Io& io, Pair& pair) {
  pair.dialler->notify({news_for_test, Bytes(100, 7), {}}, FrameType::control, io.context.get_executor());
  Bytes out(4096);
  ssize_t got = -1;
  for (int spin = 0; spin < 1000 && got <= 0; ++spin) {
    got = ::recv(pair.acceptor_end, out.data(), out.size(), MSG_DONTWAIT);
    if (got <= 0) std::this_thread::sleep_for(5ms);
  }
  out.resize(got > 0 ? static_cast<size_t>(got) : 0);
  return out;
}
}  // namespace

// A live session ends on these, as Macha's does: the opener alone is
// asserted elsewhere.
TEST(Session, ATamperedFragmentEndsTheLiveSession) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, log, true, false);
  auto bytes = sealed_notification(io, pair);
  ASSERT_FALSE(bytes.empty());
  bytes.back() ^= 1;
  ASSERT_EQ(::send(pair.dialler_end, bytes.data(), bytes.size(), 0), static_cast<ssize_t>(bytes.size()));
  pair.acceptor->start();
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(log->count(status::LogLevel::debug, "RPC session: frame failed authentication"), 1u);
}

TEST(Session, AReplayedFragmentEndsTheLiveSession) {
  Io io;
  auto log = std::make_shared<test::RecordingSink>();
  std::atomic<int> heard{0};
  SessionHandlers listening;
  listening.request = [&](Frame, Reply) { ++heard; };
  Pair pair(io, {}, std::move(listening), Lane::control, 65536, nullptr, nullptr, log, true, false);
  const auto bytes = sealed_notification(io, pair);
  ASSERT_FALSE(bytes.empty());
  for (int twice = 0; twice < 2; ++twice) ASSERT_EQ(::send(pair.dialler_end, bytes.data(), bytes.size(), 0), static_cast<ssize_t>(bytes.size()));
  pair.acceptor->start();
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(log->count(status::LogLevel::debug, "RPC session: bad frame sequence"), 1u);
}

// A real connection behind a peer that stopped reading: nothing here waits,
// large messages stop short of the reserve, and a ping still goes in.
TEST(Session, BehindAPeerThatStoppedReadingNothingWaitsAndAPingIsAdmitted) {
  Io io;
  Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, nullptr, true, false);
  const Bytes large(128 * 1024, 1);
  std::string refused;
  size_t taken = 0;
  for (; taken < 1000 && refused.empty(); ++taken) {
    try {
      pair.dialler->notify({news_for_test, large, {}}, FrameType::loader, io.context.get_executor());
    } catch (const OutboundRefused& error) {
      refused = error.what();
    }
  }
  EXPECT_NE(refused, "");
  EXPECT_GE(taken, max_outbound_messages - small_reserve_messages);
  EXPECT_LE(taken, max_outbound_messages);
  // The way a broadcast goes: it says no rather than waits.
  EXPECT_FALSE(pair.dialler->try_notify({news_for_test, large, {}}, FrameType::loader));
  EXPECT_NO_THROW(pair.dialler->notify({message::ping, {}, {}}, FrameType::control, io.context.get_executor()));
}

// What best effort waits behind is the limits' (0.13.0, the audit): the dialler's writes are held
// (a write's completion is never let go), so whatever is queued stays and the thresholds alone
// decide. A write kicked even before the session starts once let the queue drain under ASan.
TEST(Session, BestEffortWaitsBehindNoMoreThanTheLimitsSay) {
  Io io;
  OutboundLimits limits;
  limits.try_notify_payload = 4;
  limits.try_notify_backlog = 8;
  std::mutex held_mutex;
  std::vector<std::function<void()>> held;
  bool holding = true;
  const auto hold = [&](MessageType, std::function<void()> go_on) {
    {
      std::lock_guard lock(held_mutex);
      if (holding) return held.push_back(std::move(go_on));
    }
    go_on();
  };
  Pair pair(io, {}, {}, Lane::control, 65536, nullptr, nullptr, nullptr, false, false, nullptr, limits, hold);
  // Behind nothing, any size goes in.
  EXPECT_TRUE(pair.dialler->try_notify({news_for_test, Bytes(100, 1), {}}, FrameType::loader));
  // Behind it, a larger one does not; a small one does while the backlog is within its bound.
  EXPECT_FALSE(pair.dialler->try_notify({news_for_test, Bytes(5, 1), {}}, FrameType::loader));
  Pair small(io, {}, {}, Lane::control, 65536, nullptr, nullptr, nullptr, false, false, nullptr, limits, hold);
  EXPECT_TRUE(small.dialler->try_notify({news_for_test, Bytes(4, 1), {}}, FrameType::loader));
  EXPECT_TRUE(small.dialler->try_notify({news_for_test, Bytes(4, 1), {}}, FrameType::loader));
  EXPECT_TRUE(small.dialler->try_notify({news_for_test, Bytes(4, 1), {}}, FrameType::loader));
  EXPECT_FALSE(small.dialler->try_notify({news_for_test, Bytes(4, 1), {}}, FrameType::loader));
  pair.dialler->start();
  pair.acceptor->start();
  small.dialler->start();
  small.acceptor->start();
  std::vector<std::function<void()>> release;
  {
    std::lock_guard lock(held_mutex);
    holding = false;
    release.swap(held);
  }
  for (auto& go_on : release) go_on();
}

// Past the bound the session closes, which is what answers its callers:
// session.cpp's queue_reply.
TEST(Session, PastTheBoundOnRefusalsTheSessionCloses) {
  Io io;
  std::atomic<int> requests{0};
  SessionHandlers counted;
  counted.request = [&requests](Frame frame, Reply reply) {
    ++requests;
    // More replies than its budget of callers allows: one honest caller's 512
    // fit exactly, so only a session past its own budget gets here.
    auto again = reply;
    reply({message::ok, frame.message.payload, {}});
    again({message::ok, frame.message.payload, {}});
  };
  Pair pair(io, {}, std::move(counted), Lane::control, 65536, nullptr, nullptr, nullptr, false, true);
  const Bytes filler(60 * 1024, 2);
  for (size_t i = 0; i < max_outbound_messages + small_reserve_messages; ++i) {
    try {
      pair.acceptor->notify({news_for_test, filler, {}}, FrameType::loader, io.context.get_executor());
    } catch (const OutboundRefused&) {
      break;
    }
  }
  for (size_t i = 0; i < max_pending_replies; ++i) {
    (void)pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
    if (i % 64 == 63) std::this_thread::sleep_for(10ms);
  }
  ASSERT_EQ(pair.acceptor_closed.wait_for(30s), std::future_status::ready) << "requests " << requests.load();
  EXPECT_NE(pair.acceptor_closed.get().find("refusals"), std::string::npos) << pair.acceptor_closed.get();
}

// A call whose upload is moving is not idle, though no reply has come: net.cpp:1573.
// Once the far end stops taking bytes, it is.
TEST(Session, BytesLeavingCountAsProgressOnACall) {
  Io io;
  Pair pair(io, {}, {}, Lane::data, 65536, nullptr, nullptr, nullptr, true, false);
  Bytes payload(2 * 1024 * 1024, 4);
  const auto placed = pair.dialler->call(put_object, Bytes(payload), FrameType::foreground, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  // The socket is full and nothing is reading: the call goes idle.
  std::this_thread::sleep_for(300ms);
  ASSERT_GE(*pair.dialler->idle_for(placed.request_id), 250ms);
  // Take bytes off the far end, and fragments leave.
  std::vector<uint8_t> drain(1024 * 1024);
  bool moved = false;
  for (int spin = 0; spin < 200 && !moved; ++spin) {
    (void)::recv(pair.acceptor_end, drain.data(), drain.size(), MSG_DONTWAIT);
    std::this_thread::sleep_for(5ms);
    moved = *pair.dialler->idle_for(placed.request_id) < 100ms;
  }
  EXPECT_TRUE(moved);
}

// Law 1 for the control lane (on a node of Ilmarinen's, 2026-12-03: twenty 16 MiB replies filled the
// ledger and the control session was refused and redialled 286 times in 15 minutes). A data
// lane whose fragment the ledger cannot hold now stops reading, so its sender backs off, and
// goes on when memory is released: the session lives and the call is answered. Its bytes are
// a data lane's, kept out of the reserve the control lane reassembles in.
TEST(Session, AFullLedgerPausesADataLaneRatherThanEndingIt) {
  Io io;
  // 14 MiB: control's 1 MiB and the reassembly reserve's 1 MiB leave a data lane 12 MiB. Both
  // ends share it, so once the hog goes it must hold every copy that can be alive at once: the
  // request until its last write completes, the request and its echo reassembled, the echo
  // queued. A ledger too small for them answers the call 503, as it should.
  sched::RetainedMemoryLedger memory(14u << 20, 1u << 20, 0, 0, 1u << 20, &ledger_clock);
  Pair pair(io, echo(), echo(), Lane::data, 65536, &memory);
  // 9 MiB held elsewhere, and the call's own 2 MiB queued to send: 1 MiB left to reassemble it in.
  auto hog = memory.try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::bulk_frame, 7u << 20);
  ASSERT_TRUE(hog.has_value());
  // Held to the end: the request's queued copy at its longest, whenever its last write completes.
  const auto late = memory.try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::bulk_frame, 2u << 20);
  ASSERT_TRUE(late.has_value());
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto answered = done->get_future();
  const Bytes payload(2u << 20, 0x3c);
  const auto placed = pair.dialler->call(put_object, Bytes(payload), FrameType::foreground, io.context.get_executor(),
                                         [done](CallOutcome o) { done->set_value(std::move(o)); });
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  // The acceptor's reader has met the full ledger and is waiting to be told of a release.
  for (int spin = 0; spin < 2000 && memory.stats().release_waits == 0; ++spin) std::this_thread::sleep_for(1ms);
  ASSERT_GT(memory.stats().release_waits, 0u);
  EXPECT_LE(memory.stats().owner_bytes.at(sched::MemoryOwner::bulk_frame), 12u << 20);
  EXPECT_FALSE(memory.stats().owner_bytes.contains(sched::MemoryOwner::rpc_frame));
  EXPECT_NE(pair.acceptor_closed.wait_for(0s), std::future_status::ready);
  hog.reset();
  ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
  const auto outcome = answered.get();
  ASSERT_TRUE(outcome.reply) << outcome.failure;
  EXPECT_EQ(outcome.reply->payload, payload);
  EXPECT_NE(pair.acceptor_closed.wait_for(0s), std::future_status::ready);
  EXPECT_NE(pair.dialler_closed.wait_for(0s), std::future_status::ready);
}

// The descriptor is the session's too, and Asio has made it non-blocking: sends
// until every byte is taken.
bool send_all(int fd, const uint8_t* data, size_t size) {
  for (int spin = 0; size > 0 && spin < 2000; ++spin) {
    const auto sent = ::send(fd, data, size, 0);
    if (sent > 0) {
      data += sent;
      size -= static_cast<size_t>(sent);
    } else {
      std::this_thread::sleep_for(5ms);
    }
  }
  return size == 0;
}

// A reply moving across a window, frame by frame, keeps its call alive: fed by hand,
// and held between two frames.
TEST(Session, AReplyArrivingFragmentByFragmentCountsAsProgress) {
  Io io;
  Pair pair(io, {}, echo(), Lane::data, 65536, nullptr, nullptr, nullptr, false, true);
  Bytes payload(200 * 1024, 4);
  std::atomic<bool> answered{false};
  const auto placed = pair.dialler->call(put_object, Bytes(payload), FrameType::foreground, io.context.get_executor(), [&](CallOutcome) { answered = true; });
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  // Everything the far end replies, off the wire and held.
  std::vector<uint8_t> held;
  std::vector<uint8_t> chunk(1024 * 1024);
  int quiet = 0;
  while (quiet < 40) {
    const auto got = ::recv(pair.dialler_end, chunk.data(), chunk.size(), MSG_DONTWAIT);
    if (got > 0) {
      held.insert(held.end(), chunk.begin(), chunk.begin() + got);
      quiet = 0;
    } else {
      ++quiet;
      std::this_thread::sleep_for(10ms);
    }
  }
  ASSERT_GT(held.size(), payload.size());
  pair.dialler->start();
  std::this_thread::sleep_for(300ms);
  ASSERT_GE(*pair.dialler->idle_for(placed.request_id), 250ms);
  // The first third: whole frames of the reply, not all of it.
  ASSERT_TRUE(send_all(pair.acceptor_end, held.data(), held.size() / 3));
  bool moved = false;
  for (int spin = 0; spin < 200 && !moved; ++spin) {
    std::this_thread::sleep_for(5ms);
    const auto idle = pair.dialler->idle_for(placed.request_id);
    moved = idle && *idle < 100ms;
  }
  EXPECT_TRUE(moved);
  EXPECT_FALSE(answered.load());
  ASSERT_TRUE(send_all(pair.acceptor_end, held.data() + held.size() / 3, held.size() - held.size() / 3));
  for (int spin = 0; spin < 400 && !answered; ++spin) std::this_thread::sleep_for(5ms);
  EXPECT_TRUE(answered.load());
}

// Answers every request at once and tells the test when each arrived.
struct Arrived {
  std::promise<std::optional<contract::TimePoint>> told;
  std::future<std::optional<contract::TimePoint>> at = told.get_future();
  SessionHandlers handlers() {
    SessionHandlers out;
    out.request = [this](Frame frame, Reply reply) {
      told.set_value(frame.arrived);
      reply({message::ok, {}, {}});
    };
    return out;
  }
};

// A request arrived when its header was read (0.16.0): the time its reader then waited on a full ledger comes after.
TEST(Session, ARequestThatWaitedForMemoryArrivedWhenItWasRead) {
  Io io;
  test::SteppedTime time;
  Arrived arrived;
  sched::RetainedMemoryLedger memory(14u << 20, 1u << 20, 0, 0, 1u << 20, &ledger_clock);
  Pair pair(io, {}, arrived.handlers(), Lane::data, 65536, &memory, nullptr, nullptr, true, false, nullptr, {}, nullptr, nullptr, &time);
  const auto placed = pair.dialler->call(put_object, Bytes(1000, 4), FrameType::foreground, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  // On the wire, and its sender's copy let go: what is taken next stays taken.
  ASSERT_TRUE(within_ten_seconds([&] {
    const auto held = memory.stats().owner_bytes;
    const auto queued = held.find(sched::MemoryOwner::bulk_frame);
    return queued == held.end() || queued->second == 0;
  }));
  std::vector<sched::RetainedMemoryLedger::Lease> hogs;
  for (uint64_t size = 8u << 20; size > 0; size /= 2)
    while (auto lease = memory.try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::bulk_frame, size)) hogs.push_back(std::move(*lease));
  const auto read = time.now();
  pair.acceptor->start();
  ASSERT_TRUE(within_ten_seconds([&] { return memory.stats().release_waits > 0; }));
  time.advance(3s);
  hogs.clear();
  ASSERT_EQ(arrived.at.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(arrived.at.get(), read);
}

// A request in fragments arrived when the first was read, however long the rest took to come. Its bytes are taken off
// the wire and fed by hand: the first fragment and part of the second, then, later, what is left.
TEST(Session, ARequestInFragmentsArrivedWithItsFirst) {
  Io io;
  test::SteppedTime time;
  Arrived arrived;
  Pair pair(io, {}, arrived.handlers(), Lane::data, 65536, nullptr, nullptr, nullptr, true, false, nullptr, {}, nullptr, nullptr, &time);
  const Bytes payload(160 * 1024, 4);
  const auto placed = pair.dialler->call(put_object, Bytes(payload), FrameType::foreground, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  std::vector<uint8_t> held;
  std::vector<uint8_t> chunk(1024 * 1024);
  ASSERT_TRUE(within_ten_seconds([&] {
    const auto got = ::recv(pair.acceptor_end, chunk.data(), chunk.size(), MSG_DONTWAIT);
    if (got > 0) held.insert(held.end(), chunk.begin(), chunk.begin() + got);
    return held.size() > payload.size() && held.size() == pair.traffic->out_bytes[static_cast<size_t>(FrameType::foreground)].load();
  })) << held.size();
  const auto read = time.now();
  pair.acceptor->start();
  const size_t part = 80 * 1024;
  ASSERT_TRUE(send_all(pair.dialler_end, held.data(), part));
  ASSERT_TRUE(within_ten_seconds([&] { return pair.traffic->in_bytes[static_cast<size_t>(FrameType::foreground)].load() > 0; }));
  time.advance(3s);
  ASSERT_TRUE(send_all(pair.dialler_end, held.data() + part, held.size() - part));
  ASSERT_EQ(arrived.at.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(arrived.at.get(), read);
}

// Holds every request it is given, unanswered, for the test to answer.
struct Holder {
  std::mutex mutex;
  std::vector<Reply> replies;
  std::condition_variable changed;
  SessionHandlers handlers() {
    SessionHandlers out;
    out.request = [this](Frame, Reply reply) {
      std::lock_guard lock(mutex);
      replies.push_back(std::move(reply));
      changed.notify_all();
    };
    return out;
  }
  bool await(size_t count) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, 10s, [&] { return replies.size() >= count; });
  }
  // A step of the `index`th request's work is done.
  void note(size_t index) {
    std::lock_guard lock(mutex);
    replies.at(index).progress().note();
  }
};

// Option A (0.16.0): a request whose handler notes a step is reported to its caller within answer_progress, so the caller's
// watch sees work that moves, not silence; once answered, nothing more is reported.
TEST(Session, ARequestThatMovesIsReportedToItsCaller) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  Pair pair(io, {}, holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr, &time, 100ms);
  // Shared: the pair closes after this frame's locals are gone, and the call completes then if the test stopped early.
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto answered = done->get_future();
  const auto placed =
      pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome o) { done->set_value(std::move(o)); });
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  ASSERT_TRUE(holder.await(1));
  ASSERT_TRUE(time.await_watchers(1, 10s));
  for (int tick = 0; tick < 3; ++tick) {
    holder.note(0);
    time.advance(100ms);
    EXPECT_TRUE(within_ten_seconds([&] { return pair.dialler->idle_for(placed.request_id) == contract::Clock::duration::zero(); })) << "tick " << tick;
  }
  {
    std::lock_guard lock(holder.mutex);
    holder.replies.front()({message::ok, {}, {}});
  }
  ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
  EXPECT_TRUE(answered.get().reply.has_value());
  // Nothing is held: the next tick arms no other.
  time.advance(100ms);
  EXPECT_TRUE(within_ten_seconds([&] { return time.watchers() == 0; }));
}

// A retirement closed "Broken pipe" (hosted arm64, 2026-12-14): a tick that falls while a reply is being written finds its
// request not yet fully answered and queues a report behind the reply. A retiring far end closes once the reply to its
// last call has come, and the report, written after, meets a closed socket. A report is told as of its writing: one that
// names only requests answered since is never written. Forced: the reply's write is held while the tick falls, and the
// dialler's notice is held so that it cannot close before the report would go.
TEST(Session, NoProgressReportFollowsTheReplyToTheLastCall) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  std::mutex mutex;
  std::vector<MessageType> wrote;
  std::function<void()> reply_written;
  std::promise<void> reply_holding;
  auto acceptor_written = [&](MessageType type, std::function<void()> go_on) {
    std::unique_lock lock(mutex);
    wrote.push_back(type);
    if (type != message::members_reply) {
      lock.unlock();
      return go_on();
    }
    reply_written = std::move(go_on);
    reply_holding.set_value();
  };
  std::function<void()> notice_written;
  std::promise<void> notice_holding;
  auto dialler_written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::session_retire) return go_on();
    std::lock_guard lock(mutex);
    notice_written = std::move(go_on);
    notice_holding.set_value();
  };
  Pair pair(io, echo(), holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, acceptor_written, {}, dialler_written, nullptr, &time,
            100ms);
  auto done = std::make_shared<std::promise<CallOutcome>>();
  auto answered = done->get_future();
  const auto placed =
      pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome o) { done->set_value(std::move(o)); });
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  ASSERT_TRUE(holder.await(1));
  ASSERT_TRUE(time.await_watchers(1, 10s));
  pair.dialler->retire();
  ASSERT_EQ(notice_holding.get_future().wait_for(10s), std::future_status::ready);
  // The acceptor has the dialler's notice and has answered with its own: the reply is now the last thing it owes.
  ASSERT_TRUE(within_ten_seconds([&] {
    std::lock_guard lock(mutex);
    return std::count(wrote.begin(), wrote.end(), message::session_retire) == 1;
  }));
  {
    std::lock_guard lock(holder.mutex);
    holder.replies.front()({message::members_reply, {}, {}});
  }
  ASSERT_EQ(reply_holding.get_future().wait_for(10s), std::future_status::ready);
  // The handler moved before it answered, so the tick has something to tell. It falls while the reply's write is held, and
  // arms again: it has run.
  holder.note(0);
  const auto watched = time.watched();
  time.advance(100ms);
  ASSERT_TRUE(time.await_watched(watched + 1, 10s));
  {
    std::lock_guard lock(mutex);
    reply_written();
  }
  // With nothing left to write, the acceptor closes; the dialler, its notice still held, has not.
  ASSERT_EQ(pair.acceptor_closed.wait_for(10s), std::future_status::ready);
  {
    std::lock_guard lock(mutex);
    const auto reply = std::find(wrote.begin(), wrote.end(), message::members_reply);
    ASSERT_NE(reply, wrote.end());
    EXPECT_EQ(std::find(reply, wrote.end(), message::call_progress), wrote.end()) << "a report was written after the reply to the last call";
    notice_written();
  }
  ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
  EXPECT_TRUE(answered.get().reply.has_value());
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(pair.acceptor_closed.get(), "retired");
  EXPECT_EQ(pair.dialler_closed.get(), "retired");
}

// Option A's wedge (0.16.0): a report means the work moved, not that the request exists. A handler that blocks, on a
// session that stays healthy, goes untold from its last step, so the caller's watch cuts it at its round, not at its
// deadline; another request of the same session that moves is told, and the blocked one once it moves again.
TEST(Session, AHandlerThatNotesNothingIsNotReported) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  std::atomic<int> barriers{0};
  SessionHandlers dialler_handlers;
  dialler_handlers.request = [&barriers](Frame frame, Reply) {
    if (frame.message.type == news_for_test) ++barriers;
  };
  Pair pair(io, std::move(dialler_handlers), holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr,
            &time, 100ms);
  const auto place = [&] { return pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {}); };
  const auto told = [&](uint64_t id) { return within_ten_seconds([&] { return pair.dialler->idle_for(id) == contract::Clock::duration::zero(); }); };
  // One interval passes and its tick has run: it has armed the next.
  const auto tick = [&] {
    const auto watched = time.watched();
    time.advance(100ms);
    return time.await_watched(watched + 1, 10s);
  };
  const auto blocked = place();
  ASSERT_NE(blocked.request_id, 0u) << blocked.refused;
  ASSERT_TRUE(holder.await(1));
  ASSERT_TRUE(time.await_watchers(1, 10s));
  holder.note(0);
  ASSERT_TRUE(tick());
  ASSERT_TRUE(told(blocked.request_id));
  // Blocked from here.
  for (int i = 0; i < 5; ++i) ASSERT_TRUE(tick()) << i;
  // Anything already sent is read before the barrier behind it.
  const int before = barriers.load();
  pair.acceptor->notify({news_for_test, {}, {}}, FrameType::control, io.context.get_executor());
  ASSERT_TRUE(within_ten_seconds([&] { return barriers.load() > before; }));
  EXPECT_EQ(*pair.dialler->idle_for(blocked.request_id), 500ms);
  EXPECT_NE(pair.dialler_closed.wait_for(0s), std::future_status::ready);
  const auto moving = place();
  ASSERT_NE(moving.request_id, 0u) << moving.refused;
  ASSERT_TRUE(holder.await(2));
  holder.note(1);
  ASSERT_TRUE(tick());
  EXPECT_TRUE(told(moving.request_id));
  EXPECT_EQ(*pair.dialler->idle_for(blocked.request_id), 600ms);
  holder.note(0);
  ASSERT_TRUE(tick());
  EXPECT_TRUE(told(blocked.request_id));
}

// A step noted after the answer, or after the session has gone, is safe and tells nobody anything (0.16.0): a store may
// finish its last write behind the reply it caused.
TEST(Session, AStepNotedAfterTheAnswerOrTheSessionIsHarmless) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  Progress progress;
  {
    Pair pair(io, {}, holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr, &time, 100ms);
    auto done = std::make_shared<std::promise<CallOutcome>>();
    auto answered = done->get_future();
    const auto placed =
        pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [done](CallOutcome o) { done->set_value(std::move(o)); });
    ASSERT_NE(placed.request_id, 0u) << placed.refused;
    ASSERT_TRUE(holder.await(1));
    {
      std::lock_guard lock(holder.mutex);
      progress = holder.replies.front().progress();
      holder.replies.front()({message::ok, {}, {}});
    }
    ASSERT_EQ(answered.wait_for(10s), std::future_status::ready);
    EXPECT_TRUE(answered.get().reply.has_value());
    progress.note();
    // Nothing is held, so the tick that falls arms no other.
    time.advance(100ms);
    EXPECT_TRUE(within_ten_seconds([&] { return time.watchers() == 0; }));
    EXPECT_NE(pair.dialler_closed.wait_for(0s), std::future_status::ready);
  }
  progress.note();
  EXPECT_EQ(progress.count(), 2u);
}

// Zero: a 0.15 node's behaviour. Nothing is reported, and no tick is armed.
TEST(Session, AnAnswerProgressOfZeroReportsNothing) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  Pair pair(io, {}, holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, nullptr, nullptr, &time, 0ms);
  const auto placed = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  ASSERT_TRUE(holder.await(1));
  EXPECT_EQ(time.watchers(), 0u);
  time.advance(300ms);
  EXPECT_GE(*pair.dialler->idle_for(placed.request_id), 300ms);
}

// The caller believes a report only of its own pending call: another id, or a payload that is not ids, moves nothing and
// ends nothing.
TEST(Session, AProgressReportMovesOnlyThePendingCallItNames) {
  Io io;
  test::SteppedTime time;
  Holder holder;
  std::atomic<int> barriers{0};
  SessionHandlers dialler_handlers;
  dialler_handlers.request = [&barriers](Frame frame, Reply) {
    if (frame.message.type == news_for_test) ++barriers;
  };
  // The request's write completes, and is the call's progress, after the holder has read it, as on a loaded machine
  // (2026-12-15): held until then, and waited for before the time moves, so its progress is stamped before.
  std::mutex holding;
  std::function<void()> held_write;
  const auto written = [&](MessageType type, std::function<void()> go_on) {
    if (type != message::members) return go_on();
    std::lock_guard lock(holding);
    held_write = std::move(go_on);
  };
  Pair pair(io, std::move(dialler_handlers), holder.handlers(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, {}, written, nullptr,
            &time, 0ms);
  const auto control = static_cast<size_t>(FrameType::control);
  const auto out_before = pair.traffic->out_bytes[control].load();
  const auto placed = pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
  ASSERT_NE(placed.request_id, 0u) << placed.refused;
  ASSERT_TRUE(holder.await(1));
  ASSERT_TRUE(within_ten_seconds([&] {
    std::lock_guard lock(holding);
    return static_cast<bool>(held_write);
  }));
  EXPECT_EQ(pair.traffic->out_bytes[control].load(), out_before) << "the holder read the request before its write completed";
  {
    std::lock_guard lock(holding);
    std::exchange(held_write, {})();
  }
  ASSERT_TRUE(within_ten_seconds([&] { return pair.traffic->out_bytes[control].load() > out_before; }));
  time.advance(300ms);
  auto ids = [](std::initializer_list<uint64_t> list) {
    Writer writer;
    for (const auto id : list) writer.u64(id);
    return writer.take();
  };
  // Sent in order on one lane: once the barrier behind them arrives, they have been read.
  auto report = [&](Bytes payload) {
    pair.acceptor->notify({message::call_progress, std::move(payload), {}}, FrameType::control, io.context.get_executor());
    const int before = barriers.load();
    pair.acceptor->notify({news_for_test, {}, {}}, FrameType::control, io.context.get_executor());
    return within_ten_seconds([&] { return barriers.load() > before; });
  };
  ASSERT_TRUE(report(ids({placed.request_id + 2, 0})));
  ASSERT_TRUE(report(Bytes{1, 2, 3}));
  ASSERT_TRUE(report(ids({placed.request_id + 1})));
  EXPECT_GE(*pair.dialler->idle_for(placed.request_id), 300ms);
  ASSERT_TRUE(report(ids({7, placed.request_id})));
  EXPECT_EQ(*pair.dialler->idle_for(placed.request_id), contract::Clock::duration::zero());
  EXPECT_NE(pair.dialler_closed.wait_for(0s), std::future_status::ready);
}

// A reply made inside the handler can close the session, past the bound on refusals,
// and the close clears the handlers: the handler running must not be the one
// destroyed. It reads its own captures after replying. Under ASan this is the case.
TEST(Session, AHandlerThatClosesItsSessionByReplyingOutlivesTheClose) {
  Io io;
  auto witness = std::make_shared<std::string>("still here");
  std::atomic<int> read_back{0};
  SessionHandlers counted;
  counted.request = [&read_back, witness](Frame frame, Reply reply) {
    auto again = reply;
    reply({message::ok, frame.message.payload, {}});
    again({message::ok, frame.message.payload, {}});
    if (*witness == "still here") ++read_back;
  };
  Pair pair(io, {}, std::move(counted), Lane::control, 65536, nullptr, nullptr, nullptr, false, true);
  const Bytes filler(60 * 1024, 2);
  for (size_t i = 0; i < max_outbound_messages + small_reserve_messages; ++i) {
    try {
      pair.acceptor->notify({news_for_test, filler, {}}, FrameType::loader, io.context.get_executor());
    } catch (const OutboundRefused&) {
      break;
    }
  }
  for (size_t i = 0; i < max_pending_replies; ++i) {
    (void)pair.dialler->call(message::members, {}, FrameType::control, io.context.get_executor(), [](CallOutcome) {});
    if (i % 64 == 63) std::this_thread::sleep_for(10ms);
  }
  ASSERT_EQ(pair.acceptor_closed.wait_for(30s), std::future_status::ready);
  EXPECT_GT(read_back.load(), 0);
}

// The dialler's writes of news_for_test, each held at its end until the test lets it go; others go on.
struct HeldNews {
  std::mutex mutex;
  std::condition_variable arrived;
  std::vector<std::function<void()>> held;
  std::function<void(MessageType, std::function<void()>)> hook() {
    return [this](MessageType type, std::function<void()> go) {
      if (type != news_for_test) return go();
      std::lock_guard lock(mutex);
      held.push_back(std::move(go));
      arrived.notify_all();
    };
  }
  // Whether `n` writes are held within ten seconds: a wait on the io thread's work, not a clock.
  bool await(size_t n) {
    std::unique_lock lock(mutex);
    return arrived.wait_for(lock, 10s, [&] { return held.size() >= n; });
  }
  size_t count() {
    std::lock_guard lock(mutex);
    return held.size();
  }
  void release() {
    std::vector<std::function<void()>> going;
    {
      std::lock_guard lock(mutex);
      going.swap(held);
    }
    for (auto& go : going) go();
  }
};

// Makes the dialler's writes of news_for_test late on their way to the hold, once the test says begin(): each waits
// here, blocking nothing, until the test lets it in, and then reaches the hold on an io thread, as a write's
// completion does. A test that ends with one still waiting has ended before a write it had taken reached the hold,
// and fails for it. Declared after the hold and before the pair, so it goes after the one and before the other.
struct LateNews {
  Io& io;
  HeldNews& news;
  std::mutex mutex;
  std::condition_variable came;
  std::vector<std::function<void()>> waiting;
  bool holding = false;
  LateNews(Io& io_, HeldNews& news_) : io(io_), news(news_) {}
  ~LateNews() {
    std::lock_guard lock(mutex);
    EXPECT_TRUE(waiting.empty()) << "the test ended while a write it had taken had yet to reach the hold";
  }
  std::function<void(MessageType, std::function<void()>)> hook() {
    return [this, to = news.hook()](MessageType type, std::function<void()> go) {
      std::unique_lock lock(mutex);
      if (type != news_for_test || !holding) {
        lock.unlock();
        return to(type, std::move(go));
      }
      waiting.push_back([to, type, go = std::move(go)] { to(type, go); });
      came.notify_all();
    };
  }
  void begin() {
    std::lock_guard lock(mutex);
    holding = true;
  }
  // Whether `n` writes wait here within ten seconds: a wait on the io thread's work, not a clock.
  bool await(size_t n) {
    std::unique_lock lock(mutex);
    return came.wait_for(lock, 10s, [&] { return waiting.size() >= n; });
  }
  void let_in() {
    std::vector<std::function<void()>> going;
    {
      std::lock_guard lock(mutex);
      going.swap(waiting);
    }
    for (auto& arrive : going) asio::post(io.context, std::move(arrive));
  }
};

OutboundLimits one_at_a_time() {
  OutboundLimits limits;
  limits.max_messages = 1;
  return limits;
}

// A notification refused for a full queue waits for room when it asks to (0.16.0, the room signal):
// the write that makes room tells it, with no clock involved, and the queue then takes it.
TEST(SessionRoom, AWriteThatMakesRoomTellsTheRefusedSender) {
  Io io;
  HeldNews news;
  LateNews late(io, news);
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, one_at_a_time(), late.hook());
  pair.dialler->notify({news_for_test, Bytes(10, 1), {}}, FrameType::control, io.context.get_executor());
  ASSERT_TRUE(within_ten_seconds([&] { return news.count() == 1; }));
  auto room = std::make_shared<std::promise<bool>>();
  auto told = room->get_future();
  EXPECT_THROW(pair.dialler->notify({news_for_test, Bytes(10, 2), {}}, FrameType::control, io.context.get_executor(), {},
                                    [room](bool there) { room->set_value(there); }),
               OutboundRefused);
  EXPECT_NE(told.wait_for(0s), std::future_status::ready) << "told of room before any write";
  news.release();
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the write that made room did not tell the refused sender";
  EXPECT_TRUE(told.get());
  // The taken write is late on its way to the hold, so the test drains it before ending: nothing outlives what it touches.
  late.begin();
  EXPECT_NO_THROW(pair.dialler->notify({news_for_test, Bytes(10, 2), {}}, FrameType::control, io.context.get_executor()));
  ASSERT_TRUE(late.await(1)) << "the taken write never left";
  late.let_in();
  ASSERT_TRUE(news.await(1)) << "the taken write never reached the hold";
  news.release();
}

// A sender waiting for room hears the session close: false, so it stops waiting.
TEST(SessionRoom, ACloseTellsTheWaitingSenderNoRoomCame) {
  Io io;
  HeldNews news;
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, one_at_a_time(), news.hook());
  pair.dialler->notify({news_for_test, Bytes(10, 1), {}}, FrameType::control, io.context.get_executor());
  ASSERT_TRUE(within_ten_seconds([&] { return news.count() == 1; }));
  auto room = std::make_shared<std::promise<bool>>();
  auto told = room->get_future();
  EXPECT_THROW(pair.dialler->notify({news_for_test, Bytes(10, 2), {}}, FrameType::control, io.context.get_executor(), {},
                                    [room](bool there) { room->set_value(there); }),
               OutboundRefused);
  pair.dialler->close("test closes");
  ASSERT_EQ(told.wait_for(10s), std::future_status::ready) << "the close did not tell the sender waiting for room";
  EXPECT_FALSE(told.get());
  news.release();
}

// A message too large ever to fit is refused for good: no write makes room for it, so nothing waits.
TEST(SessionRoom, AMessageTooLargeEverToFitLeavesNothingWaiting) {
  Io io;
  OutboundLimits limits;
  limits.max_bytes = 64;
  limits.small_message = 16;
  Pair pair(io, echo(), echo(), Lane::control, 65536, nullptr, nullptr, nullptr, true, true, nullptr, limits);
  std::atomic<int> told{0};
  try {
    pair.dialler->notify({news_for_test, Bytes(1000, 1), {}}, FrameType::control, io.context.get_executor(), {}, [&](bool) { ++told; });
    ADD_FAILURE() << "a message larger than the queue was taken";
  } catch (const OutboundRefused& refused) {
    EXPECT_TRUE(refused.too_large);
  }
  pair.dialler->close("test closes");
  ASSERT_EQ(pair.dialler_closed.wait_for(10s), std::future_status::ready);
  EXPECT_EQ(told.load(), 0) << "a refusal for good was left waiting for room";
}

}  // namespace
}  // namespace dannan::net
