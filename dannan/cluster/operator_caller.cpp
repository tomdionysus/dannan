//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/operator_caller.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "dannan/cluster/operator_acts.h"
#include "dannan/cluster/operator_route.h"
#include "dannan/net/codec.h"

namespace dannan::cluster {

using contract::Fault;
using contract::Outcome;
using std::chrono::milliseconds;

namespace {

using Answer = Outcome<Bytes>;

std::span<const uint8_t> bytes_of(const std::string& body) { return {reinterpret_cast<const uint8_t*>(body.data()), body.size()}; }

// What a typed answer says where the node gave none: never that the act was done.
bool may_have_happened(Fault fault) { return fault == Fault::timed_out || fault == Fault::cancelled || fault == Fault::failed; }
void say_not_done(Found& found, Fault fault) { found.result = may_have_happened(fault) ? FoundResult::not_known : FoundResult::refused; }
void say_not_done(Acted& acted, Fault fault) { acted.result = may_have_happened(fault) ? Result::not_known : Result::refused; }
void say_not_done(std::vector<ListedAct>&, Fault) {}

template <typename T>
contract::Done<Answer> read_as(T (*decode)(std::span<const uint8_t>), contract::Done<Outcome<T>> done) {
  return [decode, done = std::move(done)](const Answer& came) {
    Outcome<T> out = Outcome<T>::failure(came.fault, came.message);
    say_not_done(out.value, came.fault);
    if (came.ok() || !came.value.empty()) {
      try {
        out.value = decode(came.value);
      } catch (const net::DecodeError& error) {
        // Why the node refused still stands; that it did as asked cannot be told without the answer.
        if (came.ok()) {
          out.fault = Fault::timed_out;
          out.message = std::string("the node answered in a form this build cannot read, and the act may have happened: ") + error.what();
          say_not_done(out.value, out.fault);
        }
      }
    }
    done(std::move(out));
  };
}

// What an unsigned sender said, quoted so that it cannot pass for the caller's own words: at most `quoted_most`
// bytes, and every byte outside printable ASCII, the backslash too, written as \xNN.
constexpr size_t quoted_most = 200;
std::string bounded_escaped(std::string_view said) {
  static constexpr char hex[] = "0123456789abcdef";
  std::string out;
  for (const char each : said.substr(0, quoted_most)) {
    const auto byte = static_cast<unsigned char>(each);
    if (byte >= 0x20 && byte < 0x7f && byte != '\\') {
      out += each;
    } else {
      out += "\\x";
      out += hex[byte >> 4];
      out += hex[byte & 0xf];
    }
  }
  if (said.size() > quoted_most) out += "...";
  return out;
}

}  // namespace

struct OperatorCaller::Core : std::enable_shared_from_this<OperatorCaller::Core> {
  explicit Core(Ports given) : ports(std::move(given)) {}

  std::string where() const { return ports.url + operator_path; }

  void ask(const System& system, std::string act, Bytes request, contract::Deadline deadline, contract::Executor executor, contract::Done<Answer> done) const {
    OperatorAsk wanted{.challenge = {}, .system = system, .act = std::move(act), .request = std::move(request), .deadline = {}, .signature = {}};
    http::ClientRequest greet;
    greet.url = where();
    ports.http->send(std::move(greet), deadline, executor,
                     [self = shared_from_this(), wanted = std::move(wanted), end = ports.time->now() + deadline, executor, done = std::move(done)](
                         const Outcome<http::ClientResponse>& came) mutable { self->greeted(came, std::move(wanted), end, executor, std::move(done)); });
  }

  void greeted(const Outcome<http::ClientResponse>& came, OperatorAsk ask, contract::TimePoint end, const contract::Executor& executor,
               contract::Done<Answer> done) const {
    const auto nothing_sent = [&](const std::string& why) { done(Answer::failure(Fault::unavailable, why + "; nothing was asked of it")); };
    if (!came.ok()) return nothing_sent("the node does not answer its operator at " + where() + " (" + came.message + ")");
    if (came.value.status != 200)
      return nothing_sent("what answers at " + where() + " is not a node's operator's route (HTTP " + std::to_string(came.value.status) + ")");
    OperatorGreeting greeting;
    try {
      greeting = decode_operator_greeting(bytes_of(came.value.body));
    } catch (const net::DecodeError& error) {
      return nothing_sent("what answers at " + where() + " is not a node's operator's route this build knows (" + error.what() + ")");
    }
    const auto left = std::chrono::duration_cast<milliseconds>(end - ports.time->now());
    if (left <= milliseconds(0)) return nothing_sent("the node took the whole deadline to answer its first question");
    ask.challenge = std::move(greeting.challenge);
    // The node is given a little less, so that its own word on a deadline passed comes back within ours.
    ask.deadline = std::max(milliseconds(1), left - left / 10);
    try {
      ask.signature = ports.sign(operator_ask_text(greeting.node, ask));
    } catch (const std::exception& error) {
      return nothing_sent(std::string("the ask could not be signed with the node's key: ") + error.what());
    }
    const Bytes body = encode_operator_ask(ask);
    http::ClientRequest act;
    act.method = http::Verb::post;
    act.url = where();
    act.headers.set(boost::beast::http::field::content_type, "application/octet-stream");
    act.body.assign(body.begin(), body.end());
    ports.http->send(std::move(act), left, executor,
                     [self = shared_from_this(), node = greeting.node, challenge = std::move(ask.challenge),
                      done = std::move(done)](const Outcome<http::ClientResponse>& answer) { done(self->judge(node, challenge, answer)); });
  }

  Answer judge(const NodeId& node, const Bytes& challenge, const Outcome<http::ClientResponse>& came) const {
    const auto not_known = [](const std::string& why) { return Answer::failure(Fault::timed_out, why + ": the act was sent, and may have happened"); };
    if (!came.ok()) return not_known("no answer came back (" + came.message + ")");
    if (came.value.status != 200) return not_known("the answer was HTTP " + std::to_string(came.value.status) + ", which the node does not sign");
    try {
      OperatorReply reply = decode_operator_reply(bytes_of(came.value.body));
      if (reply.signature.empty())
        // A stopping node answers so (its desk signs nothing once stopped); anything else on the loopback could too.
        return not_known("the node answered unsigned (a stopping node does; not verified); it said: " + bounded_escaped(reply.message));
      if (!ports.verifier->verify(ports.public_key, operator_reply_text(node, challenge, reply), reply.signature))
        return not_known("the answer is not signed with the node's key");
      return {.fault = reply.fault, .message = std::move(reply.message), .value = std::move(reply.value)};
    } catch (const net::DecodeError& error) {
      return not_known(std::string("the answer cannot be read (") + error.what() + ")");
    }
  }

  const Ports ports;
};

OperatorCaller::OperatorCaller(Ports ports) : _core(std::make_shared<const Core>(std::move(ports))) {}

void OperatorCaller::list(contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<std::vector<ListedAct>>> done) {
  _core->ask({}, list_acts, {}, deadline, std::move(executor), read_as(&decode_listed_acts, std::move(done)));
}

void OperatorCaller::found_here(contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Found>> done) {
  _core->ask({}, acts::found_here, {}, deadline, std::move(executor), read_as(&decode_found, std::move(done)));
}

void OperatorCaller::found_again(FoundAgain act, contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Found>> done) {
  _core->ask({}, acts::found_again, encode_terms(act), deadline, std::move(executor), read_as(&decode_found, std::move(done)));
}

void OperatorCaller::join(std::string address, bool leave_first, contract::Deadline deadline, contract::Executor executor,
                          contract::Done<Outcome<Found>> done) {
  _core->ask({}, acts::join, encode_terms(JoinTerms{.address = std::move(address), .leave_first = leave_first}), deadline, std::move(executor),
             read_as(&decode_found, std::move(done)));
}

void OperatorCaller::declare_gone(NodeId member, contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::declare_gone, encode_terms(GoneTerms{.member = member}), deadline, std::move(executor), read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::start_without_lost(const System& system, contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::start_without_lost, encode_terms(StoreTerms{.system = system, .directory = {}}), deadline, std::move(executor),
             read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::declare_store_lost(const System& system, std::string directory, contract::Deadline deadline, contract::Executor executor,
                                        contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::declare_store_lost, encode_terms(StoreTerms{.system = system, .directory = std::move(directory)}), deadline, std::move(executor),
             read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::end_hold(uint64_t hold_version, std::optional<NodeId> member, contract::Deadline deadline, contract::Executor executor,
                              contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::end_hold, encode_terms(HoldTerms{.hold_version = hold_version, .member = member}), deadline, std::move(executor),
             read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::make_new(contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::make_new, {}, deadline, std::move(executor), read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::keep_objects_for(std::chrono::seconds time, contract::Deadline deadline, contract::Executor executor,
                                      contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::keep_objects_for, encode_terms(KeepTerms{.time = time}), deadline, std::move(executor), read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::stand_as_restored(contract::Deadline deadline, contract::Executor executor, contract::Done<Outcome<Acted>> done) {
  _core->ask({}, acts::stand_as_restored, {}, deadline, std::move(executor), read_as(&decode_acted, std::move(done)));
}

void OperatorCaller::run_host_act(const System& system, std::string name, Bytes request, contract::Deadline deadline, contract::Executor executor,
                                  contract::Done<Outcome<Bytes>> done) {
  _core->ask(system, std::move(name), std::move(request), deadline, std::move(executor), std::move(done));
}

}  // namespace dannan::cluster
