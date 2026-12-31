//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/operator_desk.h"

#include <boost/asio/post.hpp>
#include <optional>
#include <stdexcept>
#include <variant>

#include "dannan/contract/thread_safety.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

using contract::Fault;
using std::chrono::milliseconds;

namespace {

constexpr uint8_t wire_version = 1;
constexpr size_t nonce_size = 16;
constexpr size_t mac_key_size = 32;

void begin(net::Reader& in) {
  if (in.u8() != wire_version) throw net::DecodeError("the operator's route in a version this build does not know");
}

void put_ask(net::Writer& out, const OperatorAsk& ask) {
  out.bytes(ask.challenge);
  out.string(ask.system);
  out.string(ask.act);
  out.i64(ask.deadline.count());
  out.bytes(ask.request);
}

void put_reply(net::Writer& out, const OperatorReply& reply) {
  out.u8(static_cast<uint8_t>(reply.fault));
  out.string(reply.message);
  out.bytes(reply.value);
}

std::string named(const System& system, const std::string& act) { return system.empty() ? "'" + act + "'" : "'" + act + "' of " + system; }

}  // namespace

Bytes operator_ask_text(const NodeId& node, const OperatorAsk& ask) {
  net::Writer out;
  out.string("dannan/operator/ask/1");
  out.fixed(node.bytes);
  put_ask(out, ask);
  return out.take();
}

Bytes operator_reply_text(const NodeId& node, std::span<const uint8_t> challenge, const OperatorReply& reply) {
  net::Writer out;
  out.string("dannan/operator/reply/1");
  out.fixed(node.bytes);
  out.bytes(challenge);
  put_reply(out, reply);
  return out.take();
}

Bytes encode_operator_greeting(const OperatorGreeting& greeting) {
  net::Writer out;
  out.u8(wire_version);
  out.fixed(greeting.node.bytes);
  out.bytes(greeting.challenge);
  return out.take();
}

OperatorGreeting decode_operator_greeting(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  begin(in);
  OperatorGreeting greeting;
  greeting.node.bytes = in.fixed<16>();
  greeting.challenge = in.bytes();
  in.finish();
  return greeting;
}

Bytes encode_operator_ask(const OperatorAsk& ask) {
  net::Writer out;
  out.u8(wire_version);
  put_ask(out, ask);
  out.bytes(ask.signature);
  return out.take();
}

OperatorAsk decode_operator_ask(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  begin(in);
  OperatorAsk ask;
  ask.challenge = in.bytes();
  ask.system = in.string();
  ask.act = in.string();
  ask.deadline = milliseconds(in.i64());
  ask.request = in.bytes();
  ask.signature = in.bytes();
  in.finish();
  return ask;
}

Bytes encode_operator_reply(const OperatorReply& reply) {
  net::Writer out;
  out.u8(wire_version);
  put_reply(out, reply);
  out.bytes(reply.signature);
  return out.take();
}

OperatorReply decode_operator_reply(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  begin(in);
  OperatorReply reply;
  const uint8_t fault = in.u8();
  if (fault > static_cast<uint8_t>(Fault::cancelled)) throw net::DecodeError("an operator's answer with a fault of no known meaning");
  reply.fault = static_cast<Fault>(fault);
  reply.message = in.string();
  reply.value = in.bytes();
  reply.signature = in.bytes();
  in.finish();
  return reply;
}

Bytes encode_listed_acts(const std::vector<ListedAct>& acts) {
  net::Writer out;
  out.u8(wire_version);
  out.u32(static_cast<uint32_t>(acts.size()));
  for (const ListedAct& act : acts) {
    out.string(act.system);
    out.string(act.name);
    out.string(act.about);
  }
  return out.take();
}

std::vector<ListedAct> decode_listed_acts(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  begin(in);
  std::vector<ListedAct> acts;
  for (uint32_t left = in.u32(); left > 0; --left) {
    ListedAct act;
    act.system = in.string();
    act.name = in.string();
    act.about = in.string();
    acts.push_back(std::move(act));
  }
  in.finish();
  return acts;
}

struct OperatorDesk::Core {
  using Name = std::pair<System, std::string>;

  struct Held {
    OperatorAct act;
    contract::Executor executor;
    // Which registration it came with, so that withdrawing an old one leaves its replacement.
    uint64_t registration = 0;
  };

  explicit Core(Ports given) : ports(std::move(given)), mac_key(mac_key_size) { ports.entropy->fill(mac_key); }

  int64_t now_ns() const { return std::chrono::duration_cast<std::chrono::nanoseconds>(ports.time->now().time_since_epoch()).count(); }

  Bytes challenge() {
    Bytes nonce(nonce_size);
    ports.entropy->fill(nonce);
    net::Writer out;
    out.raw(nonce);
    out.i64(now_ns());
    out.raw(ports.mac->compute(mac_key, out.data()));
    return out.take();
  }

  // When this node gave the challenge, if it did and it is still good.
  std::optional<int64_t> given_at(const Bytes& challenge) const {
    constexpr size_t body = nonce_size + sizeof(int64_t);
    if (challenge.size() <= body) return std::nullopt;
    const std::span<const uint8_t> all(challenge);
    if (!ports.mac->verify(mac_key, all.first(body), all.subspan(body))) return std::nullopt;
    net::Reader in(all.subspan(nonce_size, sizeof(int64_t)));
    const int64_t at = in.i64();
    if (now_ns() - at > life_ns()) return std::nullopt;
    return at;
  }

  int64_t life_ns() const { return std::chrono::duration_cast<std::chrono::nanoseconds>(ports.challenge_life).count(); }

  // Whether this is the challenge's first use. Only a proven caller comes here, so only the operator
  // can make the node remember anything, and no longer than a challenge lives.
  bool use(const Bytes& challenge, int64_t given) DANNAN_EXCLUDES(mutex) {
    const int64_t oldest = now_ns() - life_ns();
    contract::Lock lock(mutex);
    std::erase_if(used, [oldest](const auto& each) { return each.second < oldest; });
    return used.emplace(std::string(challenge.begin(), challenge.end()), given).second;
  }

  Bytes list() DANNAN_EXCLUDES(mutex) {
    std::vector<ListedAct> all{{.system = {}, .name = list_acts, .about = "Lists the acts this node will run."}};
    contract::Lock lock(mutex);
    for (const auto& [name, held] : acts) all.push_back({.system = name.first, .name = name.second, .about = held.act.about});
    return encode_listed_acts(all);
  }

  // The act asked for, or why it is not run.
  std::variant<Held, OperatorReply> judge(const OperatorAsk& ask) DANNAN_EXCLUDES(mutex) {
    const auto no = [](Fault fault, std::string message) { return OperatorReply{.fault = fault, .message = std::move(message), .value = {}, .signature = {}}; };
    const auto given = given_at(ask.challenge);
    if (!given) return no(Fault::refused, "the challenge is not one this node gave, or is too old: ask for another");
    if (!ports.verifier->verify(ports.public_key, operator_ask_text(ports.node, ask), ask.signature))
      return no(Fault::refused, "not signed with this node's key: run the command on the node, as a user that can read its key");
    if (!use(ask.challenge, *given)) return no(Fault::refused, "the challenge has been used: ask for another");
    if (ask.deadline <= milliseconds(0)) return no(Fault::invalid, "an act needs a deadline later than now");
    if (ask.system.empty() && ask.act == list_acts) return OperatorReply{.fault = Fault::none, .message = {}, .value = list(), .signature = {}};
    contract::Lock lock(mutex);
    const auto found = acts.find({ask.system, ask.act});
    if (found == acts.end()) return no(Fault::not_found, "this node has no act " + named(ask.system, ask.act));
    return found->second;
  }

  const Ports ports;
  Bytes mac_key;
  contract::Mutex mutex;
  std::map<Name, Held> acts DANNAN_GUARDED_BY(mutex);
  uint64_t registrations DANNAN_GUARDED_BY(mutex) = 0;
  // The challenges used, and when each was given.
  std::map<std::string, int64_t> used DANNAN_GUARDED_BY(mutex);
  // Every act's step and every answer's signature run through it; closed, none does. Here, in the core every copy of
  // the desk and every ask served shares, because an ask's steps outlive the handle that served it; only the owner's
  // stop() closes it, since a copy's end must not close the gate the other copies share.
  contract::StepGate steps;
};

OperatorDesk::OperatorDesk(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

OperatorGreeting OperatorDesk::greet() { return {.node = _core->ports.node, .challenge = _core->challenge()}; }

void OperatorDesk::serve(OperatorAsk ask, contract::Executor executor, contract::Done<OperatorReply> done) {
  using Ran = contract::Outcome<Bytes>;
  const auto answer = [core = _core, challenge = ask.challenge, done = std::move(done)](OperatorReply reply) {
    bool signed_here = false;
    core->steps.run([&] {
      signed_here = true;
      reply.signature = core->ports.sign(operator_reply_text(core->ports.node, challenge, reply));
    });
    if (!signed_here) reply = {.fault = Fault::unavailable, .message = "this node is stopping: its answer is not signed", .value = {}, .signature = {}};
    done(std::move(reply));
  };
  auto judged = _core->judge(ask);
  if (auto* reply = std::get_if<OperatorReply>(&judged)) {
    contract::answer_now<OperatorReply>(executor, answer, std::move(*reply));
    return;
  }
  auto& held = std::get<Core::Held>(judged);
  const std::string name = named(ask.system, ask.act);
  const auto completion = contract::Completion<Ran>::start(
      ask.deadline, executor,
      [answer](Ran came) { answer({.fault = came.fault, .message = std::move(came.message), .value = std::move(came.value), .signature = {}}); },
      [name] { return Ran::failure(Fault::timed_out, "the act " + name + " did not answer in time, and may yet happen"); }, _core->ports.schedule);
  boost::asio::post(held.executor,
                    [core = _core, run = std::move(held.act.run), request = std::move(ask.request), deadline = ask.deadline, completion, name]() mutable {
                      if (completion->answered()) return;
                      bool begun = false;
                      core->steps.run([&] {
                        begun = true;
                        try {
                          run(std::move(request), deadline, [completion](Ran came) { completion->finish(std::move(came)); });
                        } catch (const std::exception& error) {
                          completion->finish(Ran::failure(Fault::failed, "the act " + name + " failed: " + error.what()));
                        }
                      });
                      if (!begun) completion->finish(Ran::failure(Fault::unavailable, "this node is stopping: the act " + name + " was not begun"));
                    });
}

contract::Cancel OperatorDesk::add(const System& system, std::vector<OperatorAct> acts, contract::Executor executor) {
  for (const OperatorAct& act : acts) {
    if (act.name.empty() || !act.run) throw std::invalid_argument("an operator's act needs a name and something to run");
    if (system.empty() && act.name == list_acts) throw std::invalid_argument("the act that lists the acts is the desk's own");
  }
  uint64_t registration = 0;
  {
    contract::Lock lock(_core->mutex);
    registration = ++_core->registrations;
    for (OperatorAct& act : acts) {
      Core::Name name{system, act.name};
      _core->acts.insert_or_assign(std::move(name), Core::Held{.act = std::move(act), .executor = executor, .registration = registration});
    }
  }
  return [weak = std::weak_ptr<Core>(_core), registration] {
    const auto core = weak.lock();
    if (!core) return;
    contract::Lock lock(core->mutex);
    std::erase_if(core->acts, [registration](const auto& each) { return each.second.registration == registration; });
  };
}

contract::StepGate::Stopped OperatorDesk::stop(const std::function<void()>& waiting) { return _core->steps.stop(waiting); }

}  // namespace dannan::cluster
