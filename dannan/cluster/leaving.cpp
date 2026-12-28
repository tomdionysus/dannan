//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/leaving.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/chain_wire.h"
#include "dannan/cluster/deciding.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace asio = boost::asio;
using std::chrono::milliseconds;
using Answer = contract::Outcome<Recorded>;

namespace {

Answer marked(uint64_t version) {
  Recorded recorded;
  recorded.version = version;
  return Answer::success(std::move(recorded));
}

Answer refused(Reason reason, std::string names, std::string message) {
  Recorded recorded;
  recorded.result = Result::refused;
  recorded.refusal = {.reason = reason, .names = std::move(names), .time_left = {}};
  return Answer::failure(fault_of(reason), std::move(message), std::move(recorded));
}

// The answer the list gives by itself; none where the mark is still to be made.
std::optional<Answer> judged(const ChainView& view, const NodeId& self) {
  if (view.version == 0) return refused(Reason::not_founded, {}, "this node is of no founding");
  const Member* const member = view.list.find(self);
  if (member == nullptr) return refused(Reason::not_a_member, identity::to_string(self), "the list does not show this node");
  if (!view.seated)
    return refused(Reason::not_a_member, identity::to_string(self), "this node's disk lost the list: it is no member until it has its next incarnation");
  if (member->leaving) return marked(view.version);
  if (view.list.members.size() == 1) return refused(Reason::no_majority, "list", "this node is the cluster's only member: nobody would be left");
  return std::nullopt;
}

// Whether those that stay when `self` goes can decide with `with` alone.
bool enough(const List& list, const NodeId& self, const std::set<NodeId>& with) {
  std::vector<NodeId> rest;
  for (const Member& member : list.members)
    if (member.node != self) rest.push_back(member.node);
  return !rest.empty() && may_decide(rest, [&with](const NodeId& node) { return with.contains(node); });
}

}  // namespace

struct Leaving::Core : std::enable_shared_from_this<Leaving::Core> {
  // One question put to those that stay: who holds the list as this node does, or a later one.
  struct Asking {
    ChainQuestion question;
    size_t left = 0;
    std::set<NodeId> level;
  };

  explicit Core(Ports given) : ports(std::move(given)) {}

  void again() {
    ports.schedule(std::max(milliseconds(1), ports.every), [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->post_round();
    });
  }
  void post_round() {
    asio::post(ports.executor, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->round();
    });
  }

  // Whether the list and this node's own formations let it be retired.
  bool may_go(const ChainView& view) const {
    const Member* const self = view.list.find(ports.self);
    if (!view.seated || !self->leaving || self->incarnation != view.incarnation) return false;
    const bool delayed = std::ranges::any_of(view.list.holds, [this](const Hold& hold) { return hold.delay && hold.member == ports.self; });
    return !delayed && ports.free();
  }
  bool gone(const ChainView& view) const {
    const Retired* const last = view.retired(ports.self);
    return last != nullptr && last->incarnation == view.incarnation && last->cause == RetiredFor::stood_down;
  }

  void round() {
    const auto view = ports.member->view();
    contract::Lock lock(_mutex);
    if (_stopped) return;
    again();
    if (_busy || _told == view->incarnation || (!may_go(*view) && !gone(*view))) return;
    std::vector<NodeId> others;
    for (const Member& member : view->list.members)
      if (member.node != ports.self) others.push_back(member.node);
    if (others.empty()) return;
    _busy = true;
    const auto asking = std::make_shared<Asking>();
    asking->question = {.founding = view->founding, .holds = view->version, .hash = view->hash, .incarnation = view->incarnation};
    asking->left = others.size();
    // A member that lacks what is held here asks for it in its turn.
    for (const NodeId& other : others) {
      ports.call(other, net::message::chain_question, encode_question(asking->question), ports.round,
                 [weak = weak_from_this(), asking, other](std::optional<Bytes> payload, const std::string&) {
                   const auto self = weak.lock();
                   if (!self) return;
                   asio::post(self->ports.executor, [weak, asking, other, payload = std::move(payload)] {
                     if (const auto core = weak.lock()) core->answered(asking, other, payload);
                   });
                 });
    }
  }

  static bool level(const ChainQuestion& question, const std::optional<Bytes>& payload) {
    if (!payload) return false;
    try {
      const ChainStanding standing = decode_standing(*payload);
      return standing.founding == question.founding && standing.holds >= question.holds && !standing.differs;
    } catch (const net::DecodeError&) {
      return false;
    }
  }

  void answered(const std::shared_ptr<Asking>& asking, const NodeId& other, const std::optional<Bytes>& payload) {
    const auto view = ports.member->view();
    contract::Lock lock(_mutex);
    if (level(asking->question, payload)) asking->level.insert(other);
    if (--asking->left != 0) return;
    _busy = false;
    if (_stopped || !enough(view->list, ports.self, asking->level)) return;
    if (!gone(*view)) return go(asking->level);
    // What they hold is the list as it was asked about: the record may have come since.
    if (view->version != asking->question.holds) return;
    _told = view->incarnation;
    if (ports.stood_down) asio::post(ports.executor, ports.stood_down);
  }

  // Asked only once enough of those that stay answer: a cluster is not left with nobody to decide.
  void go(const std::set<NodeId>& level) DANNAN_REQUIRES(_mutex) {
    _busy = true;
    ports.driver->change(
        [weak = weak_from_this(), level](const ChainView& view) -> std::optional<StampedChange> {
          const auto self = weak.lock();
          if (!self || !self->may_go(view) || !enough(view.list, self->ports.self, level)) return std::nullopt;
          return StampedChange{.stamp = self->ports.stamp(), .change = RetiredChange{.node = self->ports.self, .cause = RetiredFor::stood_down}};
        },
        ports.within, ports.executor,
        [weak = weak_from_this()](const ChangeCame&) {
          const auto self = weak.lock();
          if (!self) return;
          contract::Lock lock(self->_mutex);
          self->_busy = false;
        });
  }

  const Ports ports;
  // The driver is only ever posted to under it.
  contract::Mutex _mutex;
  bool _started DANNAN_GUARDED_BY(_mutex) = false;
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
  // The incarnation it was told for: a node may come back, and leave again.
  std::optional<uint64_t> _told DANNAN_GUARDED_BY(_mutex);
  // A question, or the record, is in hand.
  bool _busy DANNAN_GUARDED_BY(_mutex) = false;
};

Leaving::Leaving(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

Leaving::~Leaving() { stop(); }

void Leaving::start() {
  {
    contract::Lock lock(_core->_mutex);
    if (_core->_started) return;
    _core->_started = true;
  }
  _core->post_round();
}

void Leaving::stop() {
  contract::Lock lock(_core->_mutex);
  _core->_stopped = true;
}

void Leaving::leave(contract::Deadline deadline, contract::Executor executor, contract::Done<Answer> done) const {
  const Ports& ports = _core->ports;
  auto wanted = [self = ports.self, stamp = ports.stamp](const ChainView& view) -> std::optional<StampedChange> {
    if (judged(view, self)) return std::nullopt;
    return StampedChange{.stamp = stamp(), .change = LeavingChange{self}};
  };
  ports.driver->change(
      std::move(wanted), deadline, std::move(executor), [member = ports.member, self = ports.self, done = std::move(done)](const ChangeCame& came) {
        using How = ChangeCame::How;
        if (came.how == How::chosen) return done(marked(came.version));
        if (auto now = judged(*member->view(), self)) return done(std::move(*now));
        if (came.may_yet_be) {
          Recorded recorded;
          recorded.result = Result::not_known;
          return done(Answer::failure(contract::Fault::timed_out, "the mark was proposed and its end is not known: the list says, and asking again is safe",
                                      std::move(recorded)));
        }
        if (came.how == How::no_majority) return done(refused(Reason::no_majority, "list", "too few of the cluster's members answered and may vote"));
        if (came.how == How::timed_out) return done(Answer::failure(contract::Fault::timed_out, "the time given passed before the mark could be proposed"));
        done(Answer::failure(contract::Fault::unavailable, "this node is stopping, or holds a record it cannot read"));
      });
}

}  // namespace dannan::cluster
