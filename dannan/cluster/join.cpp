//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/join.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/identity/crypto.h"
#include "dannan/identity/durable_file.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace asio = boost::asio;
using std::chrono::milliseconds;
using Said = JoinAnswer::Said;

Bytes encode_join_ask(const JoinAsk& ask) {
  net::Writer out;
  out.u32(ask.contract);
  if (ask.contract != contract_version) return out.take();
  out.fixed(ask.founding.bytes);
  out.bytes(encode_change({.stamp = {}, .change = ask.joined}));
  out.i64(ask.within.count());
  return out.take();
}

JoinAsk decode_join_ask(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  JoinAsk ask;
  ask.contract = in.u32();
  if (ask.contract != contract_version) return ask;
  ask.founding.bytes = in.fixed<32>();
  const Bytes change = in.bytes();
  StampedChange stamped = decode_change(change);
  auto* const joined = std::get_if<JoinedChange>(&stamped.change);
  if (joined == nullptr) throw net::DecodeError("an ask to join that carries another change");
  ask.joined = std::move(*joined);
  ask.within = milliseconds(in.i64());
  in.finish();
  return ask;
}

Bytes encode_join_answer(const JoinAnswer& answer) {
  net::Writer out;
  out.u8(static_cast<uint8_t>(answer.said));
  out.u64(answer.version);
  out.u8(static_cast<uint8_t>(answer.refusal.reason));
  out.string(answer.refusal.names);
  return out.take();
}

JoinAnswer decode_join_answer(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  JoinAnswer answer;
  const uint8_t said = in.u8();
  if (said < static_cast<uint8_t>(Said::member) || said > static_cast<uint8_t>(Said::not_known))
    throw net::DecodeError("an answer to a join of no known meaning");
  answer.said = static_cast<Said>(said);
  answer.version = in.u64();
  const uint8_t reason = in.u8();
  if (reason > static_cast<uint8_t>(last_reason)) throw net::DecodeError("a reason this build does not know");
  answer.refusal.reason = static_cast<Reason>(reason);
  answer.refusal.names = in.string();
  in.finish();
  return answer;
}

namespace {

JoinAnswer refused(Reason reason, std::string names = {}) {
  return {.said = Said::refused, .version = 0, .refusal = {.reason = reason, .names = std::move(names), .time_left = {}}};
}

// What makes the asker a member: its joining, or its next incarnation where the list shows it already.
ListChange record_for(const ChainView& view, const JoinedChange& joined) {
  if (view.list.find(joined.node) == nullptr) return joined;
  return IncarnationChange{.node = joined.node, .system = {}, .incarnation = joined.incarnation, .cause = "its disk lost the chain", .mark = joined.mark};
}

// The answer the list at hand gives by itself; none where the record is still to be made.
std::optional<JoinAnswer> judged(const ChainView& view, const NodeId& self, const JoinAsk& ask) {
  if (view.version == 0) return refused(Reason::not_founded);
  if (view.founding != ask.founding) return refused(Reason::other_founding, identity::hex(view.founding));
  const Member* const held = view.list.find(ask.joined.node);
  const bool same_disk = held != nullptr && held->mark == ask.joined.mark;
  if (same_disk && ask.joined.incarnation <= held->incarnation) return JoinAnswer{.said = Said::member, .version = view.version, .refusal = {}};
  if (!view.seated || view.unread) return refused(Reason::not_a_member, identity::to_string(self));
  if (held != nullptr) {
    // The seat goes to another disk only under a number above the one shown: an ask left over from an
    // earlier life of the node names one already used. The same disk asks for more only of a member
    // that has yet to learn it was retired.
    if (same_disk || ask.joined.incarnation <= held->incarnation) return refused(Reason::not_a_member, identity::to_string(ask.joined.node));
    return std::nullopt;
  }
  const bool spent = std::ranges::any_of(
      view.list.retired, [&ask](const Retired& retired) { return retired.node == ask.joined.node && retired.incarnation >= ask.joined.incarnation; });
  if (spent) return refused(Reason::retired, identity::to_string(ask.joined.node));
  return std::nullopt;
}

}  // namespace

JoinDesk::JoinDesk(Ports ports) : _ports(std::move(ports)) {}

void JoinDesk::serve(const NodeId& from, std::span<const uint8_t> payload, std::function<void(std::optional<Bytes>)> answer) const {
  JoinAsk ask;
  try {
    ask = decode_join_ask(payload);
  } catch (const net::DecodeError&) {
    return answer(std::nullopt);
  }
  if (ask.contract != contract_version) return answer(encode_join_answer(refused(Reason::version_refused, std::to_string(contract_version))));
  if (ask.joined.node != from) return answer(std::nullopt);
  if (const auto now = judged(*_ports.member->view(), _ports.self, ask)) return answer(encode_join_answer(*now));
  auto wanted = [self = _ports.self, stamp = _ports.stamp, ask](const ChainView& view) -> std::optional<StampedChange> {
    if (judged(view, self, ask)) return std::nullopt;
    return StampedChange{.stamp = stamp(), .change = record_for(view, ask.joined)};
  };
  _ports.driver->change(std::move(wanted), std::clamp(ask.within, milliseconds(1), _ports.most), _ports.executor,
                        [member = _ports.member, self = _ports.self, ask, answer = std::move(answer)](const ChangeCame& came) {
                          const auto now = judged(*member->view(), self, ask);
                          if (now) return answer(encode_join_answer(*now));
                          if (came.how == ChangeCame::How::no_majority && !came.may_yet_be)
                            return answer(encode_join_answer(refused(Reason::no_majority, "list")));
                          answer(encode_join_answer({}));
                        });
}

struct Joiner::Core : std::enable_shared_from_this<Joiner::Core> {
  using Task = std::function<void(Core&)>;

  explicit Core(Ports given) : ports(std::move(given)), strand(asio::make_strand(ports.executor)) {
    const auto held = storage::read_whole(*ports.files, ports.file);
    if (!held) {
      if (held.error().kind == storage::ErrorClass::absent) return;
      throw std::runtime_error("cannot read the founding this node asked to join: " + storage::describe(held.error()));
    }
    const std::string text(held.value().begin(), held.value().end());
    RecordHash asked;
    const auto bytes = text.ends_with('\n') ? identity::unhex(text.substr(0, text.size() - 1)) : std::nullopt;
    if (!bytes || bytes->size() != asked.bytes.size()) throw std::runtime_error("not a founding that was asked: " + ports.file.string());
    std::ranges::copy(*bytes, asked.bytes.begin());
    _asked = asked;
  }

  void post(Task task) {
    asio::post(strand, [weak = weak_from_this(), task = std::move(task)] {
      const auto self = weak.lock();
      if (!self) return;
      contract::Lock lock(self->_gate);
      if (!self->_stopped) task(*self);
    });
  }
  void again() {
    ports.schedule(ports.every, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->post([](Core& core) DANNAN_REQUIRES(core._gate) { core.round(); });
    });
  }
  void held_up(const std::string& why) DANNAN_REQUIRES(_gate) {
    if (why == _said) return;
    _said = why;
    if (ports.held_up) ports.held_up(why);
  }
  std::optional<RecordHash> asked() const {
    contract::Lock lock(_asked_mutex);
    return _asked;
  }

  // The founding to ask: that of the chain held, or else the one asked before.
  std::optional<RecordHash> wanted() const {
    const auto view = ports.member->view();
    return view->version != 0 ? view->founding : asked();
  }

  // Whether nothing is left to do: the list this node holds shows it, by its disk's mark; or shows that
  // another machine took its seat since; or that it stood down, with no operator's word since; or is of
  // another founding than the one it asked, having founded meanwhile.
  bool ended() DANNAN_REQUIRES(_gate) {
    const auto view = ports.member->view();
    if (view->version == 0) return false;
    const NodeId self = ports.self().node;
    if (view->seated) {
      _told_back = false;
      _was_seated = true;
      return true;
    }
    if (view->list.find(self) != nullptr) {
      // Asking again would only have the two take the seat from each other for ever.
      if (_was_seated)
        held_up("another machine runs under this node's id, and has taken its seat in the list: this one takes no part until it is started again");
      return _was_seated;
    }
    if (const Retired* const last = view->retired(self)) return last->cause == RetiredFor::stood_down && !_told_back;
    return view->founding != asked();
  }

  void round() DANNAN_REQUIRES(_gate) {
    _idle = ended();
    if (_idle) return;
    ports.driver->foundings(ports.peers(), strand, [self = shared_from_this()](std::map<NodeId, RecordHash> held) {
      self->post([held = std::move(held)](Core& core) DANNAN_REQUIRES(core._gate) { core.choose(held); });
    });
  }

  void choose(const std::map<NodeId, RecordHash>& held) DANNAN_REQUIRES(_gate) {
    _idle = ended();
    if (_idle) return;
    std::set<RecordHash> foundings;
    for (const auto& [node, founding] : held) foundings.insert(founding);
    auto wanted = this->wanted();
    if (!wanted) {
      if (foundings.empty()) return again();
      if (foundings.size() > 1) {
        std::string names;
        for (const RecordHash& each : foundings) names += (names.empty() ? "" : ", ") + identity::hex(each);
        held_up("this node's peers are of more than one founding (" + names + "): it joins none until told which");
        return again();
      }
      _idle = kept_out();
      if (_idle) return;
      wanted = *foundings.begin();
      if (!keep(*wanted)) return again();
    }
    std::vector<NodeId> members;
    for (const auto& [node, founding] : held)
      if (founding == *wanted) members.push_back(node);
    if (members.empty()) {
      if (!held.empty()) held_up("no peer in reach is of the founding this node asked to join, " + identity::hex(*wanted));
      return again();
    }
    ask(members[_turn++ % members.size()], *wanted);
  }

  // Whether stores of an earlier version keep this node out. Says so, with what an operator is to do.
  bool kept_out() DANNAN_REQUIRES(_gate) {
    const std::vector<std::string> stores = ports.older();
    if (stores.empty()) return false;
    std::string names;
    for (const std::string& store : stores) names += (names.empty() ? "" : ", ") + store;
    if (ports.lost)
      held_up("this node was in the list of founding " + identity::hex(*ports.lost) + " and has lost its copy, but still holds " + names +
              ": it takes no part. Where other members of that founding run, stop this node, remove its whole state path and start it: it joins them as a new "
              "node");
    else
      held_up("this node holds what an earlier version kept (" + names +
              "), so it joins no list by itself. Remove nothing: docs/upgrading.md says how an earlier version's node is brought over");
    return true;
  }

  bool keep(const RecordHash& founding) DANNAN_REQUIRES(_gate) {
    try {
      identity::durable_replace_file(ports.file, identity::hex(founding) + "\n", *ports.files);
    } catch (const std::runtime_error& error) {
      held_up(std::string("this node's disk did not keep which founding it asks to join: ") + error.what());
      return false;
    }
    contract::Lock lock(_asked_mutex);
    _asked = founding;
    return true;
  }

  void ask(const NodeId& node, const RecordHash& founding) {
    const FoundedChange::First self = ports.self();
    const auto view = ports.member->view();
    const Member* const seat = view->list.find(self.node);
    const Retired* const last = view->retired(self.node);
    uint64_t incarnation = self.incarnation;
    if (seat != nullptr) incarnation = std::max(incarnation, seat->incarnation + 1);
    if (last != nullptr) incarnation = std::max(incarnation, last->incarnation + 1);
    JoinAsk ask;
    ask.founding = founding;
    ask.joined = {.node = self.node, .incarnation = incarnation, .systems = self.systems, .former_of = {}, .mark = self.mark};
    ask.within = ports.within;
    // The answer's way back is not the member's time.
    ports.call(
        node, net::message::chain_join, encode_join_ask(ask), ports.within + ports.every,
        [weak = weak_from_this(), node, founding](std::optional<Bytes> payload, const std::string& why) {
          if (const auto core = weak.lock())
            core->post([node, founding, payload = std::move(payload), why](Core& of) DANNAN_REQUIRES(of._gate) { of.answered(node, founding, payload, why); });
        });
  }

  void answered(const NodeId& node, const RecordHash& founding, const std::optional<Bytes>& payload, const std::string& why) DANNAN_REQUIRES(_gate) {
    const std::string who = "node " + identity::to_string(node);
    if (!payload) {
      held_up(who + " did not answer this node's asking to join: " + why);
      return again();
    }
    JoinAnswer answer;
    try {
      answer = decode_join_answer(*payload);
    } catch (const net::DecodeError& error) {
      held_up(who + " answered this node's asking to join with " + error.what());
      return again();
    }
    if (answer.said != Said::member) {
      if (answer.said == Said::refused) {
        const Refusal& refusal = answer.refusal;
        held_up(who + " refused this node's asking to join: " + std::string(reason_name(refusal.reason)) +
                (refusal.names.empty() ? "" : " (" + refusal.names + ")"));
        // This number is used, in a life this node's disk does not hold: the chain says which comes next.
        if (refusal.reason == Reason::retired || refusal.reason == Reason::not_a_member) return fetch(node, founding);
      }
      return again();
    }
    fetch(node, founding);
  }

  void fetch(const NodeId& node, const RecordHash& founding) DANNAN_REQUIRES(_gate) {
    // An operator may have named another since.
    if (founding != wanted()) return again();
    ports.driver->fetch(node, founding, strand, [self = shared_from_this()](std::optional<Learnt>) {
      self->post([](Core& core) DANNAN_REQUIRES(core._gate) {
        core._idle = core.ended();
        if (!core._idle) core.again();
      });
    });
  }

  void stop() {
    contract::Lock lock(_gate);
    _stopped = true;
  }

  const Ports ports;
  const asio::strand<asio::any_io_executor> strand;

  // Held by whatever runs on the strand, its disk waits included; taken before _asked_mutex.
  contract::IoMutex _gate;
  bool _stopped DANNAN_GUARDED_BY(_gate) = false;
  // Whether no round is in hand or to come.
  bool _idle DANNAN_GUARDED_BY(_gate) = true;
  // An operator had this node come back after it stood down: good until the list shows it.
  bool _told_back DANNAN_GUARDED_BY(_gate) = false;
  // The list has shown this node, by its disk's mark, since the process began.
  bool _was_seated DANNAN_GUARDED_BY(_gate) = false;
  // What held_up was last told.
  std::string _said DANNAN_GUARDED_BY(_gate);
  // Which member is asked next, of those that hold the founding.
  size_t _turn DANNAN_GUARDED_BY(_gate) = 0;
  mutable contract::Mutex _asked_mutex;
  std::optional<RecordHash> _asked DANNAN_GUARDED_BY(_asked_mutex);
};

Joiner::Joiner(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

Joiner::~Joiner() { stop(); }

void Joiner::start() {
  _core->post([](Core& core) DANNAN_REQUIRES(core._gate) {
    // The list may have moved, or an operator spoken, before this ran.
    if (!core._idle) return;
    if (core.ended()) {
      const auto view = core.ports.member->view();
      if (view->retired(core.ports.self().node) != nullptr)
        core.held_up("this node stood down from founding " + identity::hex(view->founding) + ": it comes back only when an operator has it join");
      return;
    }
    // An earlier version's node has nobody to ask, and is not to trouble its peers.
    if (!core.wanted() && core.kept_out()) return;
    core.round();
  });
}

void Joiner::join(const RecordHash& founding, contract::Executor executor, std::function<void(bool kept)> done) {
  _core->post([founding, executor = std::move(executor), done = std::move(done)](Core& core) DANNAN_REQUIRES(core._gate) {
    const auto view = core.ports.member->view();
    const bool kept = view->version != 0 || core.keep(founding);
    if (kept && (view->version == 0 || view->founding == founding)) core._told_back = true;
    asio::post(executor, [done, kept] { done(kept); });
    if (kept && core._idle) core.round();
  });
}

void Joiner::moved() {
  _core->post([](Core& core) DANNAN_REQUIRES(core._gate) {
    if (!core.ended() && core._idle) core.round();
  });
}

void Joiner::stop() { _core->stop(); }

std::optional<RecordHash> Joiner::asked() const { return _core->asked(); }

}  // namespace dannan::cluster
