//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/chain_driver.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/deciding.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace asio = boost::asio;
using std::chrono::milliseconds;

struct ChainDriver::Core : std::enable_shared_from_this<ChainDriver::Core> {
  using Task = std::function<void(Core&)>;
  using View = std::shared_ptr<const ChainView>;

  // A change asked for.
  struct Job {
    uint64_t id = 0;
    Wanted wanted;
    asio::any_io_executor executor;
    std::function<void(ChangeCame)> done;
    contract::Cancel deadline;
    // What `wanted` gave for version `judged`.
    std::optional<uint64_t> judged;
    std::optional<StampedChange> change;
    // The record of it that was sent to be accepted, until the record at its version is known.
    std::optional<RecordHash> sent;
    uint64_t sent_as = 0;
  };
  // The one attempt in hand. `phase` is no other phase's of any attempt.
  struct Active {
    StepAttempt attempt;
    std::vector<NodeId> voters;
    uint64_t phase = 0;
    contract::Cancel limit;
  };
  struct Fetch {
    NodeId node;
    RecordHash founding;
    asio::any_io_executor executor;
    std::function<void(std::optional<Learnt>)> done;
    void end(std::optional<Learnt> came) const {
      asio::post(executor, [done = done, came] { done(came); });
    }
  };

  // Which founding each of some nodes holds. Used on the strand alone.
  struct Asked {
    size_t left = 0;
    std::map<NodeId, RecordHash> held;
    asio::any_io_executor executor;
    std::function<void(std::map<NodeId, RecordHash>)> done;
    void end() {
      asio::post(executor, [done = std::move(done), held = std::move(held)] { done(held); });
    }
    void one_less() {
      if (--left == 0) end();
    }
  };

  explicit Core(Ports given) : ports(std::move(given)), strand(asio::make_strand(ports.executor)), _view(ports.member->view()) {}

  // Runs `task` on the strand, or `stopped` where the driver was stopped before its turn.
  void post(Task task, std::function<void()> stopped = {}) {
    asio::post(strand, [self = shared_from_this(), task = std::move(task), stopped = std::move(stopped)] {
      {
        contract::Lock lock(self->_gate);
        if (!self->_stopped) return task(*self);
      }
      if (stopped) stopped();
    });
  }
  contract::Cancel later(milliseconds after, Task task) {
    return ports.schedule(after, [weak = weak_from_this(), task = std::move(task)] {
      if (const auto self = weak.lock()) self->post(task);
    });
  }
  // `least`, and up to as much again at random.
  milliseconds about(milliseconds least) const { return least + milliseconds(ports.random(static_cast<uint64_t>(least.count()) + 1)); }

  milliseconds heartbeat() const DANNAN_REQUIRES(_gate) { return std::max(milliseconds(1), _view->list.settings.heartbeat); }
  bool listed(const NodeId& node) const DANNAN_REQUIRES(_gate) { return _view->list.find(node) != nullptr; }
  std::vector<NodeId> members() const DANNAN_REQUIRES(_gate) {
    std::vector<NodeId> nodes;
    for (const Member& member : _view->list.members) nodes.push_back(member.node);
    return nodes;
  }
  bool reached(const NodeId& node) const DANNAN_REQUIRES(_gate) {
    const auto last = _reached.find(node);
    return node == ports.self || (last != _reached.end() && last->second);
  }
  void tell_differs(const NodeId& node) const {
    if (ports.differs) ports.differs(node);
  }

  void tell_heard(const NodeId& node) const {
    if (ports.heard) ports.heard(node);
  }

  void note_lease() DANNAN_REQUIRES(_gate) {
    const bool leased = ports.member->leased_until().has_value();
    if (leased == _leased) return;
    _leased = leased;
    if (ports.leased) ports.leased(leased);
  }

  // The questions.

  void tick() DANNAN_REQUIRES(_gate) {
    note_lease();
    ask_all();
    if (ports.member->stand(ports.self, ports.member->question()).voted) note_in_flight();
    turn();
    later(heartbeat(), [](Core& core) DANNAN_REQUIRES(core._gate) { core.tick(); });
  }

  void ask_all() DANNAN_REQUIRES(_gate) {
    if (!listed(ports.self)) return;
    for (const NodeId& node : members()) {
      if (node != ports.self) ask(node);
    }
  }

  // How long a heartbeat's question waits for its answer: a lost one leaves time for another before the
  // lease runs out.
  milliseconds patience() const DANNAN_REQUIRES(_gate) { return std::min(ports.round, std::max(heartbeat(), _view->list.settings.fence / 2)); }

  // One question at a time to each node; one wanted meanwhile is asked when the answer is in.
  void ask(const NodeId& node) DANNAN_REQUIRES(_gate) {
    const auto [asking, begun] = _asking.try_emplace(node, false);
    if (!begun) {
      asking->second = true;
      return;
    }
    const ChainQuestion question = ports.member->question();
    const contract::TimePoint sent = ports.member->now();
    ports.call(node, net::message::chain_question, encode_question(question), patience(),
               [self = shared_from_this(), node, question, sent](std::optional<Bytes> payload, const std::string&) {
                 self->post([node, question, sent, payload = std::move(payload)](Core& core)
                                DANNAN_REQUIRES(core._gate) { core.answered(node, question, sent, payload); });
               });
  }

  static std::optional<ChainStanding> standing_in(const std::optional<Bytes>& payload) {
    if (!payload) return std::nullopt;
    try {
      return decode_standing(*payload);
    } catch (const net::DecodeError&) {
      return std::nullopt;
    }
  }

  void answered(const NodeId& node, const ChainQuestion& question, contract::TimePoint sent, const std::optional<Bytes>& payload) DANNAN_REQUIRES(_gate) {
    const auto asking = _asking.find(node);
    const bool again = asking->second;
    _asking.erase(asking);
    const std::optional<ChainStanding> standing = standing_in(payload);
    _reached[node] = standing.has_value();
    bool more = false;
    if (standing) {
      tell_heard(node);
      const Learnt came = ports.member->heard(node, question, sent, *standing);
      if (came == Learnt::chains_differ) tell_differs(node);
      more = came == Learnt::learnt && standing->holds > ports.member->view()->version;
      look(!more);
      note_vote(node, *standing);
      if (standing->voted && standing->founding == _view->founding && standing->holds == _view->version) note_in_flight();
    }
    note_lease();
    if (more || again) ask(node);
    turn();
  }

  // A member that holds the newest version here and neither acknowledges it nor has voted out of it has
  // no vote. No step is sent before a deciding half has acknowledged, so its standing alone may say so.
  void note_vote(const NodeId& node, const ChainStanding& standing) DANNAN_REQUIRES(_gate) {
    if (standing.founding != _view->founding || standing.holds != _view->version) return;
    if (standing.acknowledges || standing.voted)
      _voteless.erase(node);
    else
      _voteless.insert(node);
  }

  // Some member has voted out of the newest version here. Whoever began that step is given a while to
  // finish it; then this node does.
  void note_in_flight() DANNAN_REQUIRES(_gate) {
    if (_watching == _view->version) return;
    _watching = _view->version;
    later(about(heartbeat()), [version = _view->version](Core& core) DANNAN_REQUIRES(core._gate) {
      if (core._watching != version) return;
      core._watching = 0;
      if (core._active) return;
      if (auto attempt = core.ports.member->complete()) core.begin(std::move(*attempt));
    });
  }

  // Takes notice of a newer view. `spread`: tell the others at once, by asking.
  void look(bool spread) DANNAN_REQUIRES(_gate) {
    View now = ports.member->view();
    if (now->version == _view->version) return;
    const bool first = _view->version == 0;
    _view = std::move(now);
    _watching = 0;
    _resting = 0;
    _voteless.clear();
    end_attempt();
    std::erase_if(_reached, [this](const auto& each) DANNAN_REQUIRES(_gate) { return !listed(each.first); });
    settle();
    if (ports.moved) ports.moved(_view);
    note_lease();
    // The first record begins the heartbeat: before it there is nobody to ask, and none is set.
    if (first && _started) return tick();
    if (spread) ask_all();
    turn();
  }

  // The changes.

  void finish(const Job& job, ChangeCame came) DANNAN_REQUIRES(_gate) {
    if (job.deadline) job.deadline();
    came.may_yet_be = came.how != ChangeCame::How::chosen && job.sent.has_value();
    asio::post(job.executor, [done = job.done, came = std::move(came)] { done(came); });
  }

  // Ends the jobs whose record is in the chain; what was sent for a version since taken by another
  // record can never be chosen.
  void settle() DANNAN_REQUIRES(_gate) {
    std::erase_if(_jobs, [this](Job& job) DANNAN_REQUIRES(_gate) {
      if (!job.sent || job.sent_as > _view->version) return false;
      if (ports.member->hash_at(job.sent_as) == job.sent) {
        finish(job, {.how = ChangeCame::How::chosen, .version = job.sent_as, .may_yet_be = false, .silent = {}});
        return true;
      }
      job.sent.reset();
      return false;
    });
  }

  void expire(uint64_t id) DANNAN_REQUIRES(_gate) {
    const auto job = std::ranges::find(_jobs, id, &Job::id);
    if (job == _jobs.end()) return;
    ChangeCame came{.how = ChangeCame::How::timed_out, .version = _view->version, .may_yet_be = false, .silent = {}};
    const std::vector<NodeId> voters = members();
    std::vector<NodeId> silent;
    for (const NodeId& node : voters) {
      if (!reached(node) || _voteless.contains(node)) silent.push_back(node);
    }
    if (!may_decide(voters, [&silent](const NodeId& node) { return std::ranges::find(silent, node) == silent.end(); })) {
      came.how = ChangeCame::How::no_majority;
      came.silent = std::move(silent);
    }
    finish(*job, std::move(came));
    _jobs.erase(job);
  }

  // The proposer's rule alone: such a record already accepted somewhere is completed like any other.
  bool breaks_the_fence(const ListChange& change) const DANNAN_REQUIRES(_gate) {
    const auto* setting = std::get_if<SettingChange>(&change);
    if (setting == nullptr) return false;
    // A fence time of nought holds only in that there is no lease: taking a fence away breaks it too.
    Settings settings = _view->list.settings;
    const bool held = settings.fence_holds();
    const bool fenced = settings.fence.count() > 0;
    return put_setting(settings, *setting) && held && (!settings.fence_holds() || (fenced && settings.fence.count() == 0));
  }

  // Begins the next attempt, where one is wanted and may begin. Called whenever either may have changed.
  void turn() DANNAN_REQUIRES(_gate) {
    if (_active || _jobs.empty()) return;
    const MayBegin may = ports.member->may_begin();
    const bool never = may == MayBegin::not_a_member || may == MayBegin::unread;
    std::erase_if(_jobs, [this, never](Job& job) DANNAN_REQUIRES(_gate) {
      if (never) {
        finish(job, {.how = ChangeCame::How::may_not_propose, .version = _view->version, .may_yet_be = false, .silent = {}});
        return true;
      }
      if (job.judged != _view->version) {
        job.change = job.wanted(*_view);
        job.judged = _view->version;
      }
      const bool breaks = job.change && breaks_the_fence(job.change->change);
      if (job.change && !breaks) return false;
      finish(
          job,
          {.how = breaks ? ChangeCame::How::breaks_the_fence : ChangeCame::How::not_called_for, .version = _view->version, .may_yet_be = false, .silent = {}});
      return true;
    });
    if (_jobs.empty() || _resting != 0) return;
    if (may == MayBegin::too_soon) {
      if (_waking) return;
      _waking = true;
      later(heartbeat(), [](Core& core) DANNAN_REQUIRES(core._gate) {
        core._waking = false;
        core.turn();
      });
      return;
    }
    if (may != MayBegin::now) return;
    // A change of the spaces' settings waits for those of the members.
    auto next = std::ranges::find_if(_jobs, [](const Job& job) { return kind_of(job.change->change) != RecordKind::space_settings; });
    if (next == _jobs.end()) next = _jobs.begin();
    try {
      if (auto attempt = ports.member->propose(*next->change)) begin(std::move(*attempt));
    } catch (const std::invalid_argument&) {
      finish(*next, {.how = ChangeCame::How::not_a_change, .version = _view->version, .may_yet_be = false, .silent = {}});
      _jobs.erase(next);
      post([](Core& core) DANNAN_REQUIRES(core._gate) { core.turn(); });
    }
  }

  // The attempt.

  void begin(StepAttempt attempt) DANNAN_REQUIRES(_gate) {
    _active.emplace(Active{.attempt = std::move(attempt), .voters = members(), .phase = 0, .limit = {}});
    begin_phase();
  }

  void end_attempt() DANNAN_REQUIRES(_gate) {
    if (_active && _active->limit) _active->limit();
    _active.reset();
  }

  // Before another attempt out of the same version: long enough, and by chance long enough apart,
  // for one of two proposers to finish.
  void rest() DANNAN_REQUIRES(_gate) {
    const uint64_t resting = _resting = ++_count;
    later(about(std::max(milliseconds(1), heartbeat() / 4)), [resting](Core& core) DANNAN_REQUIRES(core._gate) {
      if (core._resting != resting) return;
      core._resting = 0;
      core.turn();
    });
  }

  void begin_phase() DANNAN_REQUIRES(_gate) {
    if (_active->limit) _active->limit();
    const uint64_t phase = _active->phase = ++_count;
    _active->limit = later(ports.round, [phase](Core& core) DANNAN_REQUIRES(core._gate) {
      if (!core._active || core._active->phase != phase) return;
      core.end_attempt();
      core.rest();
    });
    if (_active->attempt.phase() == StepAttempt::Phase::accepting) note_sent(*_active->attempt.record());
    for (const NodeId& node : _active->voters) {
      if (node != ports.self) send_step(node);
    }
    // Last: it waits for the disk, and may end the phase.
    if (std::ranges::find(_active->voters, ports.self) != _active->voters.end()) took(ports.self, ports.member->answer(_active->attempt.ask()));
  }

  // Marks the job whose record this is, before the record leaves this node.
  void note_sent(const Bytes& record) DANNAN_REQUIRES(_gate) {
    for (Job& job : _jobs) {
      if (!job.change || job.judged != _view->version) continue;
      if (link_record({.version = _view->version + 1, .previous = _view->hash}, encode_change(*job.change)) != record) continue;
      job.sent = hash_record(record);
      job.sent_as = _view->version + 1;
    }
  }

  void send_step(const NodeId& node) DANNAN_REQUIRES(_gate) {
    ports.call(node, net::message::chain_step, encode_step_ask(_active->attempt.ask()), ports.round,
               [self = shared_from_this(), node, phase = _active->phase](std::optional<Bytes> payload, const std::string&) {
                 self->post([node, phase, payload = std::move(payload)](Core& core) DANNAN_REQUIRES(core._gate) { core.step_answered(node, phase, payload); });
               });
  }
  void send_again(const NodeId& node) DANNAN_REQUIRES(_gate) {
    later(std::max(milliseconds(1), ports.round / 10), [node, phase = _active->phase](Core& core) DANNAN_REQUIRES(core._gate) {
      if (core._active && core._active->phase == phase) core.send_step(node);
    });
  }

  void step_answered(const NodeId& node, uint64_t phase, const std::optional<Bytes>& payload) DANNAN_REQUIRES(_gate) {
    std::optional<StepAnswer> answer;
    if (payload) {
      try {
        answer = decode_step_answer(*payload);
      } catch (const net::DecodeError&) {
        answer.reset();
      }
    }
    _reached[node] = answer.has_value();
    if (answer) tell_heard(node);
    if (!_active || _active->phase != phase) return;
    if (!answer) return send_again(node);
    took(node, *answer);
  }

  void took(const NodeId& node, const StepAnswer& answer) DANNAN_REQUIRES(_gate) {
    using Phase = StepAttempt::Phase;
    if (answer.said == StepSaid::chains_differ) tell_differs(node);
    if (answer.said == StepSaid::may_not_vote)
      _voteless.insert(node);
    else
      _voteless.erase(node);
    // It asks this node for what it lacks, and can then vote.
    if (answer.said == StepSaid::lacks_records) return send_again(node);
    const Phase was = _active->attempt.phase();
    switch (_active->attempt.take(node, was, answer)) {
      case Phase::promising:
        if (_active->attempt.nothing_to_complete()) {
          end_attempt();
          turn();
        }
        return;
      case Phase::accepting:
        if (was != Phase::accepting) begin_phase();
        return;
      case Phase::chosen: {
        const std::vector<Bytes> chosen{*_active->attempt.record()};
        return learn(chosen);
      }
      case Phase::behind: {
        const std::vector<Bytes> newer = _active->attempt.newer();
        return learn(newer);
      }
      case Phase::outrun:
        ports.member->outrun_by(_active->attempt.highest());
        end_attempt();
        return rest();
    }
  }

  // Ends the attempt with records that were chosen.
  void learn(const std::vector<Bytes>& records) DANNAN_REQUIRES(_gate) {
    end_attempt();
    const uint64_t before = _view->version;
    ports.member->learn(records, _view->founding);
    look(true);
    if (_view->version == before) rest();
  }

  // What others ask.

  std::optional<Bytes> serve(const NodeId& from, net::MessageType type, const Bytes& payload) DANNAN_REQUIRES(_gate) {
    tell_heard(from);
    try {
      if (type == net::message::chain_question) {
        const ChainQuestion question = decode_question(payload);
        const ChainStanding standing = ports.member->stand(from, question);
        if (standing.holds > 0 && standing.founding == question.founding && question.holds > standing.holds) ask(from);
        return encode_standing(standing);
      }
      if (type == net::message::chain_step) {
        const StepAnswer answer = ports.member->answer(decode_step_ask(payload));
        if (answer.said == StepSaid::lacks_records) ask(from);
        return encode_step_answer(answer);
      }
    } catch (const net::DecodeError&) {
      return std::nullopt;
    }
    return std::nullopt;
  }

  void fetch(const std::shared_ptr<const Fetch>& fetching) DANNAN_REQUIRES(_gate) {
    const ChainQuestion question = ports.member->question(fetching->founding);
    const contract::TimePoint sent = ports.member->now();
    ports.call(fetching->node, net::message::chain_question, encode_question(question), ports.round,
               [self = shared_from_this(), fetching, question, sent](std::optional<Bytes> payload, const std::string&) {
                 self->post([fetching, question, sent, payload = std::move(payload)](Core& core)
                                DANNAN_REQUIRES(core._gate) { core.fetched(fetching, question, sent, payload); },
                            [fetching] { fetching->end(std::nullopt); });
               });
  }
  void fetched(const std::shared_ptr<const Fetch>& fetching, const ChainQuestion& question, contract::TimePoint sent, const std::optional<Bytes>& payload)
      DANNAN_REQUIRES(_gate) {
    const std::optional<ChainStanding> standing = standing_in(payload);
    if (!standing) return fetching->end(std::nullopt);
    const Learnt came = ports.member->heard(fetching->node, question, sent, *standing);
    const bool more = came == Learnt::learnt && standing->holds > ports.member->view()->version;
    look(!more);
    if (more) return fetch(fetching);
    fetching->end(came);
  }

  Learnt found(const Bytes& record) DANNAN_REQUIRES(_gate) {
    const std::vector<Bytes> first{record};
    const Learnt came = ports.member->learn(first, hash_record(record));
    look(true);
    return came;
  }
  void foundings(const std::shared_ptr<Asked>& asked, const std::vector<NodeId>& nodes) DANNAN_REQUIRES(_gate) {
    asked->left = nodes.size();
    if (nodes.empty()) return asked->end();
    for (const NodeId& node : nodes) {
      ports.call(node, net::message::chain_question, encode_question(ports.member->question()), ports.round,
                 [self = shared_from_this(), asked, node](std::optional<Bytes> payload, const std::string&) {
                   self->post(
                       [asked, node, payload = std::move(payload)](Core&) {
                         const std::optional<ChainStanding> standing = standing_in(payload);
                         if (standing && standing->holds > 0) asked->held.emplace(node, standing->founding);
                         asked->one_less();
                       },
                       [asked] { asked->one_less(); });
                 });
    }
  }

  void stop() {
    contract::Lock lock(_gate);
    if (_stopped) return;
    _stopped = true;
    end_attempt();
    for (const Job& job : _jobs) finish(job, {.how = ChangeCame::How::stopped, .version = _view->version, .may_yet_be = false, .silent = {}});
    _jobs.clear();
  }

  const Ports ports;
  const asio::strand<asio::any_io_executor> strand;

  // Held by whatever runs on the strand, the member's disk waits included, so that stop() returns only
  // when nothing does.
  contract::IoMutex _gate;
  bool _stopped DANNAN_GUARDED_BY(_gate) = false;
  bool _started DANNAN_GUARDED_BY(_gate) = false;
  // What `leased` was last told.
  bool _leased DANNAN_GUARDED_BY(_gate) = false;
  View _view DANNAN_GUARDED_BY(_gate);
  std::vector<Job> _jobs DANNAN_GUARDED_BY(_gate);
  std::optional<Active> _active DANNAN_GUARDED_BY(_gate);
  // The nodes with a question out, and whether to ask again once it is answered.
  std::map<NodeId, bool> _asking DANNAN_GUARDED_BY(_gate);
  // Whether each member answered when last called.
  std::map<NodeId, bool> _reached DANNAN_GUARDED_BY(_gate);
  // The members that last answered a step of this version that they may not vote.
  std::set<NodeId> _voteless DANNAN_GUARDED_BY(_gate);
  // The version whose next step was seen in flight; nought for none.
  uint64_t _watching DANNAN_GUARDED_BY(_gate) = 0;
  // Set while no attempt is to begin: which rest it is.
  uint64_t _resting DANNAN_GUARDED_BY(_gate) = 0;
  // A turn is booked for when the pacing's heartbeat is over.
  bool _waking DANNAN_GUARDED_BY(_gate) = false;
  // Numbers the jobs, the phases and the rests.
  uint64_t _count DANNAN_GUARDED_BY(_gate) = 0;
};

ChainDriver::ChainDriver(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

ChainDriver::~ChainDriver() { stop(); }

void ChainDriver::start() {
  _core->post([](Core& core) DANNAN_REQUIRES(core._gate) {
    if (core._started) return;
    core._started = true;
    if (core._view->version != 0) core.tick();
  });
}

void ChainDriver::stop() { _core->stop(); }

void ChainDriver::serve(const NodeId& from, net::MessageType type, Bytes payload, std::function<void(std::optional<Bytes>)> answer) {
  _core->post([from, type, payload = std::move(payload), answer](Core& core) DANNAN_REQUIRES(core._gate) { answer(core.serve(from, type, payload)); },
              [answer] { answer(std::nullopt); });
}

void ChainDriver::change(Wanted wanted, milliseconds deadline, asio::any_io_executor executor, std::function<void(ChangeCame)> done) {
  _core->post(
      [wanted = std::move(wanted), deadline, executor, done](Core& core) DANNAN_REQUIRES(core._gate) {
        const uint64_t id = ++core._count;
        Core::Job job;
        job.id = id;
        job.wanted = wanted;
        job.executor = executor;
        job.done = done;
        job.deadline = core.later(deadline, [id](Core& of) DANNAN_REQUIRES(of._gate) { of.expire(id); });
        core._jobs.push_back(std::move(job));
        core.turn();
      },
      [executor, done] { asio::post(executor, [done] { done({}); }); });
}

void ChainDriver::fetch(const NodeId& node, const RecordHash& founding, asio::any_io_executor executor, std::function<void(std::optional<Learnt>)> done) {
  const auto fetching =
      std::make_shared<const Core::Fetch>(Core::Fetch{.node = node, .founding = founding, .executor = std::move(executor), .done = std::move(done)});
  _core->post([fetching](Core& core) DANNAN_REQUIRES(core._gate) { core.fetch(fetching); }, [fetching] { fetching->end(std::nullopt); });
}

void ChainDriver::found(Bytes record, asio::any_io_executor executor, std::function<void(std::optional<Learnt>)> done) {
  _core->post([record = std::move(record), executor, done](Core& core)
                  DANNAN_REQUIRES(core._gate) { asio::post(executor, [done, came = core.found(record)] { done(came); }); },
              [executor, done] { asio::post(executor, [done] { done(std::nullopt); }); });
}

void ChainDriver::foundings(std::vector<NodeId> nodes, asio::any_io_executor executor, std::function<void(std::map<NodeId, RecordHash>)> done) {
  const auto asked = std::make_shared<Core::Asked>();
  asked->executor = std::move(executor);
  asked->done = std::move(done);
  _core->post([asked, nodes = std::move(nodes)](Core& core) DANNAN_REQUIRES(core._gate) { core.foundings(asked, nodes); }, [asked] { asked->end(); });
}

}  // namespace dannan::cluster
