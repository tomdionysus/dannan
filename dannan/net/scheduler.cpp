//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/scheduler.h"

#include <algorithm>

#include "dannan/net/assembler.h"
#include "dannan/status/thread_cpu.h"

namespace dannan::net {
namespace {

Message overloaded() { return error_reply(503, "overloaded", "request queue full"); }

// No wait makes such a request fit, so the refusal stands: a sender stops asking.
Message too_large(size_t bytes, std::string_view setting, size_t bound) {
  return error_reply(
      413, "too_large",
      "request of " + std::to_string(bytes) + " bytes is larger than the whole queue (" + std::string(setting) + " " + std::to_string(bound) + ")");
}

void record(Timing& timing, uint64_t queue_us, uint64_t handler_us) {
  ++timing.requests;
  timing.queue_wait_us_total += queue_us;
  timing.queue_wait_us_max = std::max(timing.queue_wait_us_max, queue_us);
  timing.handler_us_total += handler_us;
  timing.handler_us_max = std::max(timing.handler_us_max, handler_us);
}

uint64_t micros(contract::Clock::duration duration) {
  return static_cast<uint64_t>(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::microseconds>(duration).count()));
}

}  // namespace

void RequestScheduler::Answering::begin(const identity::NodeId& peer, size_t work) {
  by_class[work].fetch_add(1, std::memory_order_acq_rel);
  contract::Lock lock(mutex);
  ++by_peer[peer][work];
}

void RequestScheduler::Answering::end(const identity::NodeId& peer, size_t work) {
  by_class[work].fetch_sub(1, std::memory_order_acq_rel);
  contract::Lock lock(mutex);
  const auto found = by_peer.find(peer);
  if (found == by_peer.end()) return;
  --found->second[work];
  if (std::all_of(found->second.begin(), found->second.end(), [](size_t n) { return n == 0; })) by_peer.erase(found);
}

size_t RequestScheduler::Answering::of(const identity::NodeId& peer, size_t work) {
  contract::Lock lock(mutex);
  const auto found = by_peer.find(peer);
  return found == by_peer.end() ? 0 : found->second[work];
}

struct Answer::State {
  Reply reply;
  sched::RetainedMemoryLedger::Lease memory;
  // What the handler holds for its answer (hold()), and the ledger that charges it.
  std::vector<sched::RetainedMemoryLedger::Lease> held;
  sched::RetainedMemoryLedger* ledger = nullptr;
  std::shared_ptr<RequestScheduler::Answering> answering;
  identity::NodeId peer;
  size_t work = 0;
  std::optional<contract::TimePoint> arrived;
  // Gives back the class's and the peer's place, the request's bytes and what was held, once.
  void release() noexcept {
    memory.reset();
    held.clear();
    if (answering) answering->end(peer, work);
    answering.reset();
  }
  ~State() { release(); }
};

bool Answer::hold(size_t bytes) {
  if (!_state) return false;
  if (!_state->ledger || bytes == 0) return true;
  auto lease = _state->ledger->try_acquire(static_cast<sched::WorkClass>(_state->work), sched::MemoryOwner::deferred_reply, bytes);
  if (!lease) {
    fail(503, "transport_busy", "the node's memory cannot hold this request's answer now; try later");
    return false;
  }
  _state->held.push_back(std::move(*lease));
  return true;
}

Answer::Answer() noexcept = default;
Answer::Answer(std::unique_ptr<State> state) noexcept : _state(std::move(state)) {}
Answer::Answer(Answer&& other) noexcept = default;

Answer Answer::to(Reply reply, std::optional<contract::TimePoint> arrived) {
  auto state = std::make_unique<State>();
  state->reply = std::move(reply);
  state->arrived = arrived;
  return Answer(std::move(state));
}
Answer& Answer::operator=(Answer&& other) noexcept {
  if (this != &other) {
    abandon();
    _state = std::move(other._state);
  }
  return *this;
}
Answer::~Answer() { abandon(); }

void Answer::operator()(Message reply) {
  // Taken first, so a later call finds nothing. The bound and the bytes are
  // given back before the reply is sent: a caller that has its answer and asks
  // again must not be refused for the place that answer held.
  auto state = std::move(_state);
  if (!state) return;
  auto send = std::move(state->reply);
  state->release();
  if (send) send(std::move(reply));
}

Progress Answer::progress() const { return _state ? _state->reply.progress() : Progress{}; }

std::optional<contract::TimePoint> Answer::arrived() const { return _state ? _state->arrived : std::nullopt; }

void Answer::fail(uint16_t status, std::string_view code, std::string_view why) { (*this)(error_reply(status, code, why)); }

void Answer::abandon() noexcept {
  if (!_state) return;
  try {
    (*this)(error_reply(500, "abandoned", "the request's handler dropped its answer"));
  } catch (...) {
    _state.reset();
  }
}

RequestScheduler::RequestScheduler(std::shared_ptr<const RouteTable> routes, ServerLimits limits, RequestHandler handler, const contract::TimeSource* time,
                                   std::shared_ptr<status::LogSink> log, sched::RetainedMemoryLedger* memory, supervise::SupervisedThreads* threads,
                                   const sched::Shares* shares)
    : RequestScheduler(
          std::move(routes), limits,
          [handler = std::move(handler)](const membership::NodeRecord& peer, sched::FrameType frame, Message request, Answer&) {
            return handler(peer, frame, request);
          },
          time, std::move(log), memory, threads, shares) {}

RequestScheduler::RequestScheduler(std::shared_ptr<const RouteTable> routes, ServerLimits limits, DeferringHandler handler, const contract::TimeSource* time,
                                   std::shared_ptr<status::LogSink> log, sched::RetainedMemoryLedger* memory, supervise::SupervisedThreads* threads,
                                   const sched::Shares* shares)
    : _routes(std::move(routes)), _limits(limits), _handler(std::move(handler)), _memory(memory), _time(time), _log(std::move(log), "net"), _shares(shares) {
  if (_limits.foreground_data_reserve >= _limits.data_workers) throw std::invalid_argument("the foreground reserve must leave DATA workers for other work");
  for (size_t i = 0; i < _limits.fast_control_workers; ++i)
    _workers.emplace_back(
        [this, threads](std::stop_token stop) { supervise::supervised_loop(threads, "net-rpc-fast-control-worker", stop, [this, stop] { fast_loop(stop); }); });
  for (size_t i = 0; i < _limits.control_workers; ++i)
    _workers.emplace_back(
        [this, threads](std::stop_token stop) { supervise::supervised_loop(threads, "net-rpc-control-worker", stop, [this, stop] { control_loop(stop); }); });
  for (size_t i = 0; i < _limits.ordered_workers; ++i)
    _workers.emplace_back(
        [this, threads](std::stop_token stop) { supervise::supervised_loop(threads, "net-rpc-metadata-worker", stop, [this, stop] { ordered_loop(stop); }); });
  for (size_t i = 0; i < _limits.data_workers; ++i)
    _workers.emplace_back(
        [this, threads](std::stop_token stop) { supervise::supervised_loop(threads, "net-rpc-data-worker", stop, [this, stop] { data_loop(stop); }); });
}

RequestScheduler::~RequestScheduler() { stop(); }

RequestScheduler::Queue RequestScheduler::queue_for(sched::FrameType frame) noexcept {
  switch (frame) {
    case sched::FrameType::control:
      return Queue::control;
    case sched::FrameType::foreground:
      return Queue::foreground;
    case sched::FrameType::read_ahead:
      return Queue::read_ahead;
    case sched::FrameType::loader:
      return Queue::loader;
    case sched::FrameType::speculative:
      return Queue::speculative;
  }
  return Queue::speculative;
}

std::deque<RequestScheduler::Job>& RequestScheduler::queue(Queue which) {
  switch (which) {
    case Queue::fast:
      return _fast;
    case Queue::control:
      return _control;
    case Queue::ordered:
      return _ordered;
    case Queue::foreground:
      return _foreground;
    case Queue::read_ahead:
      return _read_ahead;
    case Queue::loader:
      return _loader;
    case Queue::speculative:
      return _speculative;
  }
  return _speculative;
}

size_t* RequestScheduler::bytes_for(Queue which) {
  switch (which) {
    case Queue::fast:
      return &_fast_bytes;
    case Queue::control:
      return &_control_bytes;
    case Queue::ordered:
      return &_ordered_bytes;
    default:
      return &_data_bytes;
  }
}

void RequestScheduler::submit(std::shared_ptr<const membership::NodeRecord> peer, Frame frame, Reply reply) {
  if (_routes->is_on_session(frame.message.type)) {
    {
      contract::Lock lock(_mutex);
      if (_stopping) return;
    }
    const auto now = _time->now();
    run(Job{std::move(peer), std::move(frame), std::move(reply), now, {}});
    return;
  }
  const auto bytes = frame.message.payload.size();
  bool refused = false;
  std::optional<Message> standing;
  std::string warning;
  {
    contract::Lock lock(_mutex);
    if (_stopping) return;
    std::optional<sched::RetainedMemoryLedger::Lease> lease;
    if (_memory) {
      lease = _memory->try_acquire_under_lock(sched::work_class(frame.frame), sched::MemoryOwner::rpc_frame, sizeof(Job) + (frame.message.memory ? 0 : bytes));
      refused = !lease;
    }
    Queue which;
    size_t byte_limit = 0;
    std::string_view setting = "ordered_pending_bytes";
    size_t job_limit = _limits.max_queued_jobs;
    if (_routes->is_ordered(frame.message.type)) {
      which = Queue::ordered;
      // A share of the queue is kept for control-class work: background
      // work cannot fill it and have a commit refused.
      const bool control = frame.frame == sched::FrameType::control;
      const auto share = std::min<size_t>(_limits.ordered_control_share, 100);
      const auto kept = [share](size_t whole) { return whole / 100 * share + whole % 100 * share / 100; };
      job_limit = control ? _limits.ordered_pending_jobs : _limits.ordered_pending_jobs - kept(_limits.ordered_pending_jobs);
      byte_limit = control ? _limits.ordered_pending_bytes : _limits.ordered_pending_bytes - kept(_limits.ordered_pending_bytes);
    } else if (frame.frame == sched::FrameType::control && _routes->is_fast_control(frame.message.type)) {
      which = Queue::fast;
      byte_limit = _limits.fast_control_pending_bytes;
      setting = "fast_control_pending_bytes";
    } else {
      which = queue_for(frame.frame);
      byte_limit = which == Queue::control ? _limits.control_pending_bytes : _limits.data_pending_bytes;
      setting = which == Queue::control ? "control_pending_bytes" : "data_pending_bytes";
    }
    auto& jobs = queue(which);
    auto* held = bytes_for(which);
    if (bytes > byte_limit) {
      refused = true;
      ++_too_large;
      standing = too_large(bytes, setting, byte_limit);
      warning = ("refused " + _routes->name(frame.message.type) + ": " + std::to_string(bytes) + " bytes is larger than the whole queue, " +
                 std::string(setting) + " " + std::to_string(byte_limit) + "; raise it or send it in pieces");
    }
    if (!refused) refused = jobs.size() >= job_limit || *held > byte_limit - bytes;
    // A class's requests running or answered later are bounded too: a handler
    // that defers holds no worker, so the workers no longer bound them.
    const auto work = static_cast<size_t>(sched::work_class(frame.frame));
    if (!refused) refused = _answering->by_class[work].load(std::memory_order_acquire) >= _limits.max_deferred;
    // And each peer's share of them, so no one peer holds the class's whole allowance.
    const auto share = _limits.max_deferred_per_peer ? _limits.max_deferred_per_peer : std::max<size_t>(_limits.max_deferred / 4, 1);
    if (!refused) refused = _answering->of(peer->id, work) >= share;
    if (!refused) {
      *held += bytes;
      jobs.push_back(Job{std::move(peer), std::move(frame), std::move(reply), _time->now(), lease ? std::move(*lease) : sched::RetainedMemoryLedger::Lease{}});
      lock.unlock();
      _changed.notify_all();
      return;
    }
    ++(which == Queue::ordered ? _ordered_rejected : _rejected);
  }
  if (!warning.empty()) _log.warn(warning);
  if (reply) reply(standing ? std::move(*standing) : overloaded());
}

void RequestScheduler::promote(const identity::NodeId& peer, uint64_t request_id, sched::FrameType frame) {
  if (frame != sched::FrameType::foreground && frame != sched::FrameType::read_ahead) return;
  {
    contract::Lock lock(_mutex);
    for (const auto from : {Queue::speculative, Queue::loader, Queue::read_ahead, Queue::foreground}) {
      auto& jobs = queue(from);
      const auto found = std::find_if(jobs.begin(), jobs.end(), [&](const Job& job) { return job.peer->id == peer && job.frame.request_id == request_id; });
      if (found == jobs.end()) continue;
      found->frame.frame = more_urgent(frame, found->frame.frame);
      const auto to = queue_for(found->frame.frame);
      if (to != from) {
        auto job = std::move(*found);
        jobs.erase(found);
        queue(to).push_back(std::move(job));
      }
      break;
    }
  }
  _changed.notify_all();
}

void RequestScheduler::cancel(const identity::NodeId& peer, uint64_t request_id) {
  contract::Lock lock(_mutex);
  for (const auto which : {Queue::fast, Queue::control, Queue::ordered, Queue::foreground, Queue::read_ahead, Queue::loader, Queue::speculative}) {
    auto& jobs = queue(which);
    const auto found = std::find_if(jobs.begin(), jobs.end(), [&](const Job& job) { return job.peer->id == peer && job.frame.request_id == request_id; });
    if (found == jobs.end()) continue;
    *bytes_for(which) -= found->frame.message.payload.size();
    jobs.erase(found);
    return;
  }
}

void RequestScheduler::run(Job job) {
  if (job.frame.session_closed && job.frame.session_closed->load()) return;
  const auto started = _time->now();
  auto state = std::make_unique<Answer::State>();
  state->reply = std::move(job.reply);
  state->memory = std::move(job.memory);
  state->work = static_cast<size_t>(sched::work_class(job.frame.frame));
  state->peer = job.peer->id;
  state->ledger = _memory;
  state->arrived = job.frame.arrived.value_or(job.queued);
  _answering->begin(state->peer, state->work);
  state->answering = _answering;
  Answer answer(std::move(state));
  const auto type = job.frame.message.type;
  auto handled = Handled::failed(500, "internal_error", "request handler failed");
  try {
    handled = _handler(*job.peer, job.frame.frame, std::move(job.frame.message), answer);
  } catch (const std::exception& failure) {
    handled = Handled::failed(500, "internal_error", failure.what());
  } catch (...) {
  }
  const auto finished = _time->now();
  const auto outcome = handled.outcome();
  // Counted before the answer goes: a caller that reads the timings once it
  // has its reply finds its request among them.
  {
    contract::Lock lock(_timing_mutex);
    record(_frame_timings[job.frame.frame], micros(started - job.queued), micros(finished - started));
    if (outcome == Handled::Outcome::unrecognised) ++_unrecognised;
    if (outcome == Handled::Outcome::deferred) ++_frame_timings[job.frame.frame].deferred;
    auto by_type = _message_timings.find(type);
    if (by_type == _message_timings.end()) {
      const bool registered = _routes->find(type) != nullptr;
      if (registered || _unregistered_kept < unregistered_types_kept) by_type = _message_timings.try_emplace(type).first;
      if (!registered && by_type != _message_timings.end()) ++_unregistered_kept;
    }
    if (by_type != _message_timings.end()) {
      auto& timing = by_type->second;
      record(timing, micros(started - job.queued), micros(finished - started));
      if (outcome == Handled::Outcome::failed) ++timing.failed;
      if (outcome == Handled::Outcome::unrecognised) ++timing.unrecognised;
      if (outcome == Handled::Outcome::deferred) ++timing.deferred;
    }
  }
  if (outcome == Handled::Outcome::unrecognised)
    answer(error_reply(501, "not_implemented", "message " + _routes->name(type) + " is not handled here"));
  else if (outcome != Handled::Outcome::deferred)
    answer(handled.take_reply());
  // Deferred with the Answer still here: the handler kept nothing to give,
  // and dropping it refuses the call.
  answer = Answer();
}

void RequestScheduler::fast_loop(std::stop_token) {
  status::ThreadCpuReporter cpu("net-rpc-fast-control-worker", _limits.cpu_report_every, _log, *_time, status::thread_cpu_ns, _limits.thread_cpu);
  for (;;) {
    Job job;
    {
      contract::Lock lock(_mutex);
      _changed.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _stopping || !_fast.empty(); });
      if (_stopping) return;
      job = std::move(_fast.front());
      _fast.pop_front();
      _fast_bytes -= job.frame.message.payload.size();
    }
    run(std::move(job));
    cpu.tick();
  }
}

void RequestScheduler::control_loop(std::stop_token) {
  status::ThreadCpuReporter cpu("net-rpc-control-worker", _limits.cpu_report_every, _log, *_time, status::thread_cpu_ns, _limits.thread_cpu);
  for (;;) {
    Job job;
    {
      contract::Lock lock(_mutex);
      _changed.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _stopping || !_control.empty(); });
      if (_stopping) return;
      job = std::move(_control.front());
      _control.pop_front();
      _control_bytes -= job.frame.message.payload.size();
    }
    run(std::move(job));
    cpu.tick();
  }
}

void RequestScheduler::ordered_loop(std::stop_token) {
  status::ThreadCpuReporter cpu("net-rpc-metadata-worker", _limits.cpu_report_every, _log, *_time, status::thread_cpu_ns, _limits.thread_cpu);
  for (;;) {
    Job job;
    {
      contract::Lock lock(_mutex);
      const auto eligible = [&](const Job& candidate) DANNAN_REQUIRES(_mutex) { return !_ordered_active.contains(candidate.peer->id); };
      _changed.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _stopping || std::any_of(_ordered.begin(), _ordered.end(), eligible); });
      if (_stopping) return;
      // The oldest control-class job first (a commit's accept), then the
      // oldest of the rest. Each flow awaits its own replies, so no
      // dependency is reordered.
      auto ready = std::find_if(_ordered.begin(), _ordered.end(), [&](const Job& candidate) DANNAN_REQUIRES(_mutex) {
        return eligible(candidate) && candidate.frame.frame == sched::FrameType::control;
      });
      if (ready == _ordered.end()) ready = std::find_if(_ordered.begin(), _ordered.end(), eligible);
      job = std::move(*ready);
      _ordered.erase(ready);
      _ordered_bytes -= job.frame.message.payload.size();
      _ordered_active.insert(job.peer->id);
    }
    // The peer's flow is freed however the run ends: a throw past run() (a reply that could not
    // be sent) once left it marked, and every later ordered request from that peer waited with
    // the workers idle.
    struct Free {
      RequestScheduler& scheduler;
      identity::NodeId peer;
      ~Free() {
        {
          contract::Lock lock(scheduler._mutex);
          scheduler._ordered_active.erase(peer);
        }
        scheduler._changed.notify_all();
      }
    } free{*this, job.peer->id};
    run(std::move(job));
    cpu.tick();
  }
}

bool RequestScheduler::data_ready_locked() const { return !_foreground.empty() || !_read_ahead.empty() || !_loader.empty() || !_speculative.empty(); }

RequestScheduler::Queue RequestScheduler::choose_data(bool lower_may_run) {
  const sched::FairTurns::Waiting waiting{0, _foreground.empty() && _read_ahead.empty() ? 0u : 1u, _loader.empty() ? 0u : 1u, _speculative.empty() ? 0u : 1u};
  const auto due = lower_may_run ? _turns.next(waiting) : std::nullopt;
  const auto which = due                    ? queue_for(sched::frame_for(*due))
                     : !_foreground.empty() ? Queue::foreground
                     : !_read_ahead.empty() ? Queue::read_ahead
                     : !_loader.empty()     ? Queue::loader
                                            : Queue::speculative;
  const auto work = which == Queue::loader        ? sched::WorkClass::loader
                    : which == Queue::speculative ? sched::WorkClass::speculative
                                                  : sched::WorkClass::foreground;
  _turns.spent(work, 1, waiting, sched::shares_now(_shares));
  return which;
}

void RequestScheduler::data_loop(std::stop_token) {
  status::ThreadCpuReporter cpu("net-rpc-data-worker", _limits.cpu_report_every, _log, *_time, status::thread_cpu_ns, _limits.thread_cpu);
  const auto lower_limit = _limits.data_workers - _limits.foreground_data_reserve;
  for (;;) {
    Job job;
    bool nonforeground = false;
    {
      contract::Lock lock(_mutex);
      _changed.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) {
        if (_stopping || !_foreground.empty()) return true;
        return _nonforeground_active < lower_limit && (!_read_ahead.empty() || !_loader.empty() || !_speculative.empty());
      });
      if (_stopping) return;
      const auto which = choose_data(_nonforeground_active < lower_limit);
      if (which != Queue::foreground) {
        ++_nonforeground_active;
        nonforeground = true;
      }
      auto& jobs = queue(which);
      job = std::move(jobs.front());
      jobs.pop_front();
      _data_bytes -= job.frame.message.payload.size();
    }
    // The background share is given back however the run ends: a throw past run() once kept it,
    // and with the share used up every background request waited with the workers idle (Dagda's
    // hang on a frozen test clock).
    struct GiveBack {
      RequestScheduler& scheduler;
      bool held;
      ~GiveBack() {
        if (!held) return;
        {
          contract::Lock lock(scheduler._mutex);
          --scheduler._nonforeground_active;
        }
        scheduler._changed.notify_all();
      }
    } give_back{*this, nonforeground};
    run(std::move(job));
    cpu.tick();
  }
}

void RequestScheduler::stop() {
  size_t dropped = 0;
  {
    contract::Lock lock(_mutex);
    if (_stopping) return;
    _stopping = true;
    // Queued work is dropped unanswered: its sessions are closing.
    for (const auto which : {Queue::fast, Queue::control, Queue::ordered, Queue::foreground, Queue::read_ahead, Queue::loader, Queue::speculative}) {
      dropped += queue(which).size();
      queue(which).clear();
    }
    _fast_bytes = _control_bytes = _ordered_bytes = _data_bytes = 0;
  }
  _changed.notify_all();
  _log.debug("shutdown: RPC queued requests dropped count=" + std::to_string(dropped));
  _log.debug("shutdown: RPC workers joining");
  for (auto& worker : _workers) worker.join();
  _log.debug("shutdown: RPC workers joined");
}

bool RequestScheduler::stopping() const {
  contract::Lock lock(_mutex);
  return _stopping;
}

WorkStats RequestScheduler::stats() const {
  WorkStats out;
  {
    contract::Lock lock(_mutex);
    out.ordered_pending_jobs = _ordered.size();
    out.ordered_pending_bytes = _ordered_bytes;
    out.ordered_active_jobs = _ordered_active.size();
    out.ordered_rejected = _ordered_rejected;
    out.fast_control_pending_bytes = _fast_bytes;
    out.control_pending_bytes = _control_bytes;
    out.data_pending_bytes = _data_bytes;
    out.rejected = _rejected;
    out.too_large = _too_large;
  }
  contract::Lock lock(_timing_mutex);
  out.frame_timings = _frame_timings;
  out.message_timings = _message_timings;
  out.unrecognised = _unrecognised;
  return out;
}

}  // namespace dannan::net
