//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/silence.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "dannan/cluster/deciding.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace asio = boost::asio;
using std::chrono::milliseconds;
using Said = SilenceAnswer::Said;

Bytes encode_silence_ask(const SilenceAsk& ask) {
  net::Writer out;
  out.fixed(ask.founding.bytes);
  out.fixed(ask.node.bytes);
  out.u64(ask.incarnation);
  return out.take();
}

SilenceAsk decode_silence_ask(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  SilenceAsk ask;
  ask.founding.bytes = in.fixed<32>();
  ask.node.bytes = in.fixed<16>();
  ask.incarnation = in.u64();
  in.finish();
  return ask;
}

Bytes encode_silence_answer(const SilenceAnswer& answer) {
  net::Writer out;
  out.u8(static_cast<uint8_t>(answer.said));
  out.i64(answer.silent.count());
  return out.take();
}

SilenceAnswer decode_silence_answer(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  const uint8_t said = in.u8();
  if (said < static_cast<uint8_t>(Said::heard) || said > static_cast<uint8_t>(Said::cannot_say))
    throw net::DecodeError("an answer about a silence of no known meaning");
  const milliseconds silent(in.i64());
  if (silent < milliseconds(0)) throw net::DecodeError("a silence shorter than nothing");
  in.finish();
  return {.said = static_cast<Said>(said), .silent = silent};
}

struct SilenceWatch::Core : std::enable_shared_from_this<SilenceWatch::Core> {
  using Mark = std::optional<contract::HlcStamp>;

  // A seat the list shows, as this node has known it.
  struct Known {
    uint64_t incarnation = 0;
    // When it was last heard, or this node began to watch it.
    contract::TimePoint last;
    bool ever = false;
    // The mark the list shows, and when this node first saw it.
    Mark mark;
    contract::TimePoint marked;
    // A question about it, or a record of it, is in hand.
    bool busy = false;
  };

  // One question put to the other members.
  struct Asking {
    NodeId node;
    uint64_t incarnation = 0;
    Mark mark;
    size_t left = 0;
    bool heard = false;
    std::set<NodeId> not_heard;
    milliseconds silent{0};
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

  // Takes the seats and the marks from the list as it stands.
  void look(const List& list) DANNAN_REQUIRES(_mutex) {
    const contract::TimePoint now = ports.time->now();
    std::erase_if(_known, [&list](const auto& each) { return list.find(each.first) == nullptr; });
    for (const Member& member : list.members) {
      const auto [held, added] = _known.try_emplace(member.node);
      Known& known = held->second;
      if (added || known.incarnation != member.incarnation) {
        const bool busy = known.busy;
        known = {.incarnation = member.incarnation, .last = now, .ever = false, .mark = {}, .marked = {}, .busy = busy};
      }
      if (known.mark != member.silent_since) {
        known.mark = member.silent_since;
        known.marked = now;
      }
    }
  }

  milliseconds silent(const Known& known) const { return std::chrono::duration_cast<milliseconds>(ports.time->now() - known.last); }
  Said said(const NodeId& node, const Known& known, milliseconds dead_after) const {
    if (node == ports.self) return Said::heard;
    if (silent(known) >= dead_after) return Said::not_heard;
    return known.ever ? Said::heard : Said::cannot_say;
  }

  // Whether the record is called for, as far as the list and this node's own ears go.
  bool called_for(const List& list, const NodeId& node, uint64_t incarnation, const Mark& mark) DANNAN_REQUIRES(_mutex) {
    look(list);
    const Settings& settings = list.settings;
    const Member* const member = list.find(node);
    if (member == nullptr || member->incarnation != incarnation || member->silent_since != mark) return false;
    const Known& known = _known.at(node);
    if (settings.dead_after <= milliseconds(0) || said(node, known, settings.dead_after) != Said::not_heard) return false;
    if (!mark) return true;
    return settings.automatic_retire && ports.time->now() - std::max(known.marked, known.last) >= settings.notice;
  }

  void round() {
    const auto view = ports.member->view();
    contract::Lock lock(_mutex);
    if (_stopped) return;
    again();
    const contract::TimePoint now = ports.time->now();
    // Rounds that stopped for so long are this node's own absence, not the others' silence.
    if (_last_round && now - *_last_round > ports.every + view->list.settings.dead_after / 2) {
      for (auto& [node, known] : _known) known.last = now, known.ever = false, known.marked = now;
    }
    _last_round = now;
    look(view->list);
    // A node that lost its disk has nothing decided but its own next incarnation.
    if (!view->seated) return;
    const Member* const self = view->list.find(ports.self);
    if (self->silent_since) come_back(self->incarnation);
    for (auto& [node, known] : _known) {
      if (known.busy || !called_for(view->list, node, known.incarnation, known.mark)) continue;
      known.busy = true;
      ask(*view, node, known);
    }
  }

  void come_back(uint64_t incarnation) DANNAN_REQUIRES(_mutex) {
    Known& known = _known.at(ports.self);
    if (known.busy) return;
    known.busy = true;
    ports.driver->change(
        [self = ports.self, stamp = ports.stamp, incarnation](const ChainView& view) -> std::optional<StampedChange> {
          const Member* const member = view.list.find(self);
          if (member == nullptr || member->incarnation != incarnation || !member->silent_since) return std::nullopt;
          return StampedChange{.stamp = stamp(), .change = ReturnedChange{self}};
        },
        ports.within, ports.executor, idle(ports.self));
  }

  std::function<void(ChangeCame)> idle(const NodeId& node) {
    return [weak = weak_from_this(), node](const ChangeCame&) {
      const auto self = weak.lock();
      if (!self) return;
      contract::Lock lock(self->_mutex);
      self->rest(node);
    };
  }
  void rest(const NodeId& node) DANNAN_REQUIRES(_mutex) {
    if (const auto known = _known.find(node); known != _known.end()) known->second.busy = false;
  }

  void ask(const ChainView& view, const NodeId& node, const Known& known) DANNAN_REQUIRES(_mutex) {
    const auto asking = std::make_shared<Asking>();
    asking->node = node;
    asking->incarnation = known.incarnation;
    asking->mark = known.mark;
    asking->not_heard.insert(ports.self);
    asking->silent = silent(known);
    std::vector<NodeId> others;
    for (const Member& member : view.list.members)
      if (member.node != ports.self && member.node != node) others.push_back(member.node);
    asking->left = others.size();
    if (others.empty()) return conclude(*asking);
    const Bytes question = encode_silence_ask({.founding = view.founding, .node = node, .incarnation = known.incarnation});
    for (const NodeId& other : others) {
      ports.call(other, net::message::chain_silence, question, ports.round,
                 [weak = weak_from_this(), asking, other](std::optional<Bytes> payload, const std::string&) {
                   const auto self = weak.lock();
                   if (!self) return;
                   asio::post(self->ports.executor, [weak, asking, other, payload = std::move(payload)] {
                     if (const auto core = weak.lock()) core->answered(asking, other, payload);
                   });
                 });
    }
  }

  void answered(const std::shared_ptr<Asking>& asking, const NodeId& other, const std::optional<Bytes>& payload) {
    SilenceAnswer answer;
    if (payload) {
      try {
        answer = decode_silence_answer(*payload);
      } catch (const net::DecodeError&) {
        answer = {};
      }
    }
    contract::Lock lock(_mutex);
    if (_stopped) return;
    if (answer.said == Said::heard) asking->heard = true;
    if (answer.said == Said::not_heard) {
      asking->not_heard.insert(other);
      asking->silent = std::min(asking->silent, answer.silent);
    }
    if (--asking->left == 0) conclude(*asking);
  }

  void conclude(const Asking& asked) DANNAN_REQUIRES(_mutex) {
    const auto agreed = [&asked](const List& list) {
      std::vector<NodeId> nodes;
      for (const Member& member : list.members) nodes.push_back(member.node);
      return may_decide(nodes, [&asked](const NodeId& node) { return asked.not_heard.contains(node); });
    };
    if (asked.heard || !agreed(ports.member->view()->list)) return rest(asked.node);
    const uint64_t now = ports.stamp().unix_ms();
    const auto since = contract::HlcStamp::of(now - std::min(now, static_cast<uint64_t>(asked.silent.count())), 0);
    ports.driver->change(
        [weak = weak_from_this(), node = asked.node, incarnation = asked.incarnation, mark = asked.mark,
         since](const ChainView& view) -> std::optional<StampedChange> {
          const auto self = weak.lock();
          if (!self) return std::nullopt;
          contract::Lock lock(self->_mutex);
          if (self->_stopped || !self->called_for(view.list, node, incarnation, mark)) return std::nullopt;
          if (mark) return StampedChange{.stamp = self->ports.stamp(), .change = RetiredChange{.node = node, .cause = RetiredFor::silent}};
          return StampedChange{.stamp = self->ports.stamp(), .change = SilentChange{.node = node, .since = since}};
        },
        ports.within, ports.executor, idle(asked.node));
  }

  const Ports ports;
  // Taken after the driver's own, whose strand calls `heard` and the changes wanted; the driver is
  // only ever posted to under it.
  contract::Mutex _mutex;
  bool _started DANNAN_GUARDED_BY(_mutex) = false;
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
  std::optional<contract::TimePoint> _last_round DANNAN_GUARDED_BY(_mutex);
  std::map<NodeId, Known> _known DANNAN_GUARDED_BY(_mutex);
};

SilenceWatch::SilenceWatch(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

SilenceWatch::~SilenceWatch() { stop(); }

void SilenceWatch::start() {
  {
    contract::Lock lock(_core->_mutex);
    if (_core->_started) return;
    _core->_started = true;
  }
  _core->post_round();
}

void SilenceWatch::stop() {
  contract::Lock lock(_core->_mutex);
  _core->_stopped = true;
}

void SilenceWatch::heard(const NodeId& node) {
  contract::Lock lock(_core->_mutex);
  const auto known = _core->_known.find(node);
  if (known == _core->_known.end()) return;
  known->second.last = _core->ports.time->now();
  known->second.ever = true;
}

std::optional<Bytes> SilenceWatch::serve(std::span<const uint8_t> payload) {
  SilenceAsk ask;
  try {
    ask = decode_silence_ask(payload);
  } catch (const net::DecodeError&) {
    return std::nullopt;
  }
  const auto view = _core->ports.member->view();
  contract::Lock lock(_core->_mutex);
  if (_core->_stopped) return std::nullopt;
  SilenceAnswer answer;
  const auto known = _core->_known.find(ask.node);
  if (view->version != 0 && view->founding == ask.founding && known != _core->_known.end() && known->second.incarnation == ask.incarnation) {
    answer.said = _core->said(ask.node, known->second, view->list.settings.dead_after);
    if (answer.said == Said::not_heard) answer.silent = _core->silent(known->second);
  }
  return encode_silence_answer(answer);
}

}  // namespace dannan::cluster
