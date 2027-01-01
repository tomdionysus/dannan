//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/founding.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <map>
#include <stdexcept>
#include <string_view>

#include "dannan/agree/wire.h"
#include "dannan/contract/step_gate.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/durable_file.h"
#include "dannan/net/message.h"
#include "dannan/net/routes.h"

namespace dannan::agree {

namespace asio = boost::asio;
using net::Reader;
using net::Writer;

namespace {

constexpr uint8_t record_version = 1;
constexpr uint8_t advert_version = 1;
constexpr uint8_t state_version = 1;
constexpr size_t advert_size = 1 + 4 + 16 + 16 + 32;
// The most nodes a record names: a set's count is a u16 on the wire.
constexpr size_t max_set = 0xffff;

void put_record(Writer& out, const Genesis& record) {
  if (record.set.empty() || record.set.size() > max_set) throw std::invalid_argument("a founding record's set names 1 to 65535 nodes");
  out.u8(record_version);
  out.u32(record.slots);
  out.u16(static_cast<uint16_t>(record.set.size()));
  for (const auto& node : record.set) out.fixed(node.bytes);
  out.fixed(record.founder.bytes);
  out.fixed(record.id.bytes);
}

Genesis get_record(Reader& in) {
  if (in.u8() != record_version) throw net::DecodeError("a founding record of a version this build does not read");
  Genesis out;
  out.slots = in.u32();
  if (out.slots == 0 || out.slots > max_slots) throw net::DecodeError("a founding record's slot count is out of range");
  const auto count = in.u16();
  if (count == 0) throw net::DecodeError("a founding record's set is empty");
  out.set.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    identity::NodeId node;
    node.bytes = in.fixed<16>();
    if (!out.set.empty() && !(out.set.back() < node)) throw net::DecodeError("a founding record's set is not sorted, or repeats a node");
    out.set.push_back(node);
  }
  out.founder.bytes = in.fixed<16>();
  out.id.bytes = in.fixed<16>();
  return out;
}

void put_ballot(Writer& out, const FoundingBallot& ballot) {
  out.u64(ballot.counter);
  out.fixed(ballot.id.bytes);
}

FoundingBallot get_ballot(Reader& in) {
  FoundingBallot out;
  out.counter = in.u64();
  out.id.bytes = in.fixed<16>();
  return out;
}

std::string short_id(const FoundingId& id) { return to_string(id).substr(0, 8); }
std::string short_node(const identity::NodeId& id) { return to_string(id).substr(0, 8); }
std::string ms_of(contract::TimePoint::duration elapsed) { return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()); }

void put_ids(Writer& out, const std::vector<identity::NodeId>& ids) {
  if (ids.size() > max_set) throw std::invalid_argument("a founding view names at most 65535 nodes");
  out.u16(static_cast<uint16_t>(ids.size()));
  for (const auto& id : ids) out.fixed(id.bytes);
}

std::vector<identity::NodeId> get_ids(Reader& in) {
  std::vector<identity::NodeId> out(in.u16());
  for (auto& id : out) id.bytes = in.fixed<16>();
  return out;
}

// A prepare or an accept: the ballot, the founder's view, and an accept's record.
struct Ask {
  FoundingBallot ballot;
  std::vector<identity::NodeId> view;
  std::optional<Genesis> record;
};

net::Bytes encode_ask(const Ask& ask) {
  Writer out;
  put_ballot(out, ask.ballot);
  put_ids(out, ask.view);
  if (ask.record) put_record(out, *ask.record);
  return out.take();
}

Ask decode_ask(std::span<const uint8_t> bytes, bool accept) {
  Reader in(bytes);
  Ask out;
  out.ballot = get_ballot(in);
  out.view = get_ids(in);
  if (accept) out.record = get_record(in);
  in.finish();
  return out;
}

enum class Kind : uint8_t { ok = 0, stale = 1, behind = 2, held = 3, configured = 4 };

// An acceptor's answer to a prepare or an accept.
struct Reply {
  Kind kind = Kind::ok;
  // ok, to a prepare: what the acceptor has accepted.
  std::optional<std::pair<FoundingBallot, Genesis>> accepted;
  // stale: the nodes it counts active that the view lacks.
  std::vector<identity::NodeId> missing;
  // behind: its promise.
  FoundingBallot promised;
  // held: the record it holds.
  std::optional<Genesis> record;
};

net::Bytes encode_reply(const Reply& reply, bool prepare) {
  Writer out;
  out.u8(static_cast<uint8_t>(reply.kind));
  switch (reply.kind) {
    case Kind::ok:
      if (!prepare) break;
      out.u8(reply.accepted ? 1 : 0);
      if (reply.accepted) {
        put_ballot(out, reply.accepted->first);
        put_record(out, reply.accepted->second);
      }
      break;
    case Kind::stale:
      put_ids(out, reply.missing);
      break;
    case Kind::behind:
      put_ballot(out, reply.promised);
      break;
    case Kind::held:
      put_record(out, *reply.record);
      break;
    case Kind::configured:
      break;
  }
  return out.take();
}

Reply decode_reply(std::span<const uint8_t> bytes, bool prepare) {
  Reader in(bytes);
  Reply out;
  const auto kind = in.u8();
  if (kind > static_cast<uint8_t>(Kind::configured)) throw net::DecodeError("a founding answer of a kind this build does not read");
  out.kind = static_cast<Kind>(kind);
  switch (out.kind) {
    case Kind::ok:
      if (prepare && in.u8() != 0) {
        const auto ballot = get_ballot(in);
        out.accepted.emplace(ballot, get_record(in));
      }
      break;
    case Kind::stale:
      out.missing = get_ids(in);
      break;
    case Kind::behind:
      out.promised = get_ballot(in);
      break;
    case Kind::held:
      out.record = get_record(in);
      break;
    case Kind::configured:
      break;
  }
  in.finish();
  return out;
}

// The default schedule: a timer on the executor, looked at again as the time source says, so a
// stepped source moves it without a real wait (as agreement.cpp's).
void after_on(const asio::any_io_executor& executor, const contract::TimeSource* time, contract::TimePoint at, std::function<void()> task) {
  auto timer = std::make_shared<asio::steady_timer>(executor);
  const auto remaining = std::max(std::chrono::ceil<std::chrono::milliseconds>(at - time->now()), std::chrono::milliseconds(0));
  timer->expires_after(time->wake_within(remaining));
  timer->async_wait([timer, executor, time, at, task = std::move(task)](const boost::system::error_code& error) mutable {
    if (error) return;
    if (time->now() >= at) return task();
    after_on(executor, time, at, std::move(task));
  });
}

}  // namespace

net::Bytes encode_genesis(const Genesis& record) {
  Writer out;
  put_record(out, record);
  return out.take();
}

Genesis decode_genesis(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  auto out = get_record(in);
  in.finish();
  return out;
}

std::array<uint8_t, 32> genesis_digest(const Genesis& record) {
  identity::Sha256Hasher hasher;
  hasher.update(encode_genesis(record));
  return hasher.finish().bytes;
}

uint64_t table_fingerprint(const Genesis& record) {
  // Over the whole record, so it never equals the fingerprint of a configured set, which has no id.
  const auto encoded = encode_genesis(record);
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const auto byte : encoded) {
    hash ^= byte;
    hash *= 0x100000001b3ull;
  }
  return hash;
}

std::string describe(const Genesis& record) {
  return "founding record " + short_id(record.id) + " (founder " + to_string(record.founder).substr(0, 8) + ", " + std::to_string(record.set.size()) +
         (record.set.size() == 1 ? " node, " : " nodes, ") + std::to_string(record.slots) + " slots)";
}

GenesisAdvert advert_of(const Genesis& record) { return {record.slots, record.id, record.founder, genesis_digest(record)}; }

net::Bytes encode_advert(const GenesisAdvert& advert) {
  Writer out;
  out.u8(advert_version);
  out.u32(advert.slots);
  out.fixed(advert.id.bytes);
  out.fixed(advert.founder.bytes);
  out.fixed(advert.digest);
  return out.take();
}

std::optional<GenesisAdvert> decode_advert(std::span<const uint8_t> bytes) {
  if (bytes.size() != advert_size || bytes[0] != advert_version) return std::nullopt;
  Reader in(bytes);
  (void)in.u8();
  GenesisAdvert out;
  out.slots = in.u32();
  out.id.bytes = in.fixed<16>();
  out.founder.bytes = in.fixed<16>();
  out.digest = in.fixed<32>();
  return out;
}

net::Bytes encode_state(const FoundingState& state) {
  Writer out;
  out.u8(state_version);
  out.u8(static_cast<uint8_t>((state.promised ? 1 : 0) | (state.accepted ? 2 : 0) | (state.adopted ? 4 : 0)));
  if (state.promised) put_ballot(out, *state.promised);
  if (state.accepted) {
    put_ballot(out, state.accepted->first);
    put_record(out, state.accepted->second);
  }
  if (state.adopted) put_record(out, *state.adopted);
  return out.take();
}

FoundingState decode_state(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  if (in.u8() != state_version) throw net::DecodeError("a founding state of a version this build does not read");
  const auto flags = in.u8();
  if (flags & ~7u) throw net::DecodeError("a founding state with flags this build does not read");
  FoundingState out;
  if (flags & 1) out.promised = get_ballot(in);
  if (flags & 2) {
    auto ballot = get_ballot(in);
    out.accepted.emplace(ballot, get_record(in));
  }
  if (flags & 4) out.adopted = get_record(in);
  in.finish();
  return out;
}

FoundingState MemoryFoundingStore::load() {
  contract::Lock lock(_mutex);
  return _state;
}

void MemoryFoundingStore::keep(const FoundingState& state) {
  contract::Lock lock(_mutex);
  _state = state;
}

FileFoundingStore::FileFoundingStore(storage::FileSystem& files, std::filesystem::path path) : _files(files), _path(std::move(path)) {}

FoundingState FileFoundingStore::load() {
  auto read = storage::read_whole(_files, _path);
  if (!read) {
    if (read.error().kind == storage::ErrorClass::absent) return {};
    throw std::runtime_error("the founding register cannot be read: " + storage::describe(read.error()));
  }
  try {
    return decode_state(read.value());
  } catch (const net::DecodeError& error) {
    throw std::runtime_error("the founding register at " + _path.string() + " is not one this build reads: " + error.what());
  }
}

void FileFoundingStore::keep(const FoundingState& state) {
  const auto bytes = encode_state(state);
  identity::durable_replace_file(_path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), _files);
}

struct Founding::Core : std::enable_shared_from_this<Core> {
  struct Act;

  explicit Core(Ports in) : ports(std::move(in)), strand(asio::make_strand(ports.executor)) {}

  Ports ports;
  // The configured set's fingerprint, or the slots' with no set.
  uint64_t configured_table = 0;
  uint64_t empty_table = 0;
  // The act's steps and adoption run here, one at a time.
  asio::strand<asio::any_io_executor> strand;
  // Every step posted to the strand runs through it, so stop() can close them and wait for one under way (the stop
  // order's row 8): its steps reach the node's ports.
  contract::StepGate steps;
  mutable contract::Mutex mutex;
  FoundingState state DANNAN_GUARDED_BY(mutex);
  bool started DANNAN_GUARDED_BY(mutex) = false;
  bool stopped DANNAN_GUARDED_BY(mutex) = false;
  // The act under way, and the nodes it waits on with since when, for status().
  std::shared_ptr<Act> act DANNAN_GUARDED_BY(mutex);
  std::vector<std::pair<identity::NodeId, contract::TimePoint>> waiting DANNAN_GUARDED_BY(mutex);
  // On the strand: a fetch from the holders is under way.
  bool fetching = false;
  // The other records peers were refused for holding, and when last, for status(): each is warned of once.
  struct Met {
    GenesisAdvert advert;
    contract::TimePoint last;
  };
  mutable std::vector<Met> met DANNAN_GUARDED_BY(mutex);

  // A peer was refused for holding another record: the first refusal for each record is a warn, every one is in status().
  std::string refused(const GenesisAdvert& theirs, std::string why, const std::string& remedy) const {
    const auto now = ports.time->now();
    bool first = false;
    {
      contract::Lock lock(mutex);
      const auto seen = std::find_if(met.begin(), met.end(), [&](const Met& one) { return one.advert == theirs; });
      if (seen == met.end()) {
        met.push_back({theirs, now});
        first = true;
      } else {
        seen->last = now;
      }
    }
    if (first) warn(why + ". " + remedy);
    return why;
  }

  std::optional<Genesis> held() const {
    contract::Lock lock(mutex);
    return state.adopted;
  }

  bool ended() const {
    contract::Lock lock(mutex);
    return stopped;
  }

  void warn(const std::string& text) const {
    if (ports.log) ports.log->warn(text);
  }
  void info(const std::string& text) const {
    if (ports.log) ports.log->info(text);
  }
  void debug(const std::string& text) const {
    if (ports.log) ports.log->debug(text);
  }

  // Posts `body` to the strand, run through the steps' gate; once the gate is closed, `refused` runs instead, so a caller
  // waiting on the step is still told.
  void step(std::function<void()> body, std::function<void()> refused = {}) {
    asio::post(strand, [self = shared_from_this(), body = std::move(body), refused = std::move(refused)] {
      bool ran = false;
      self->steps.run([&] {
        ran = true;
        body();
      });
      if (!ran && refused) refused();
    });
  }

  void after(std::chrono::milliseconds wait, std::function<void()> task) {
    if (ports.schedule) {
      (void)ports.schedule(wait, std::move(task));
      return;
    }
    after_on(ports.executor, ports.time, ports.time->now() + wait, std::move(task));
  }

  // The acceptor: a configured node takes no part; a holder answers with its record; a view that
  // lacks this node or one it counts active is stale; a ballot below the promise is behind. Kept
  // durably before the answer.
  Reply answer(const Ask& ask, bool accept) {
    Reply out;
    if (!ports.configured.empty()) {
      out.kind = Kind::configured;
      return out;
    }
    auto active = ports.active ? ports.active() : std::vector<identity::NodeId>{};
    active.push_back(ports.self);
    contract::Lock lock(mutex);
    if (state.adopted) {
      out.kind = Kind::held;
      out.record = state.adopted;
      return out;
    }
    for (const auto& node : active)
      if (std::find(ask.view.begin(), ask.view.end(), node) == ask.view.end()) out.missing.push_back(node);
    if (!out.missing.empty()) {
      std::sort(out.missing.begin(), out.missing.end());
      out.missing.erase(std::unique(out.missing.begin(), out.missing.end()), out.missing.end());
      out.kind = Kind::stale;
      return out;
    }
    if (state.promised && ask.ballot < *state.promised) {
      out.kind = Kind::behind;
      out.promised = *state.promised;
      return out;
    }
    auto next = state;
    next.promised = ask.ballot;
    if (accept)
      next.accepted.emplace(ask.ballot, *ask.record);
    else
      out.accepted = state.accepted;
    if (next != state) ports.store->keep(next);
    state = std::move(next);
    return out;
  }

  // Keeps `record` as the cluster's, then tells the node, then advertises it; once only. On the strand.
  bool adopt(const Genesis& record) {
    {
      contract::Lock lock(mutex);
      if (state.adopted || stopped) return false;
      auto next = state;
      next.adopted = record;
      try {
        ports.store->keep(next);
      } catch (const std::exception& error) {
        warn("this node cannot keep " + describe(record) + ": " + error.what());
        return false;
      }
      state = std::move(next);
    }
    if (ports.adopted) ports.adopted(record);
    if (ports.publish) ports.publish(genesis_advert_key, encode_advert(advert_of(record)));
    info("this node holds " + describe(record));
    return true;
  }

  // A fetch's answer: the record, when it is one this node may adopt and the one `advert` names.
  std::optional<Genesis> fetched(const identity::NodeId& from, const std::optional<net::Bytes>& bytes, const Unanswered& why,
                                 const GenesisAdvert* advert) const {
    if (!bytes) {
      debug("the founding record could not be fetched from " + short_node(from) + ": " + (why.why.empty() ? std::string("no answer") : why.why));
      return std::nullopt;
    }
    if (bytes->empty()) return std::nullopt;
    Genesis record;
    try {
      record = decode_genesis(*bytes);
    } catch (const net::DecodeError& error) {
      warn("the founding record fetched from " + short_node(from) + " is not one this build reads: " + error.what());
      return std::nullopt;
    }
    if (record.slots != ports.slots) {
      warn("the founding record fetched from " + short_node(from) + " has " + std::to_string(record.slots) + " slots, and this node " +
           std::to_string(ports.slots));
      return std::nullopt;
    }
    if (advert && advert_of(record) != *advert) {
      warn("the founding record fetched from " + short_node(from) + " is not the one it advertises (" + short_id(advert->id) + "): asking the next holder");
      return std::nullopt;
    }
    return record;
  }

  // Adoption: a node with no record fetches the first advertised one from its holders, in advert
  // order, checking each against the advert. On the strand.
  void look() {
    if (fetching || !ports.configured.empty() || !ports.adverts || held() || ended()) return;
    std::optional<GenesisAdvert> first;
    std::vector<identity::NodeId> holders;
    for (const auto& [node, value] : ports.adverts(genesis_advert_key)) {
      if (node == ports.self) continue;
      const auto advert = decode_advert(value);
      if (!advert || advert->slots != ports.slots) continue;
      if (!first) first = advert;
      if (*advert == *first) holders.push_back(node);
    }
    if (!first) return;
    fetching = true;
    fetch(std::move(holders), 0, *first);
  }

  void fetch(std::vector<identity::NodeId> holders, size_t next, GenesisAdvert advert) {
    if (held() || ended()) {
      fetching = false;
      return;
    }
    if (next == holders.size()) {
      // Every holder failed: looked at again after a round, while this node holds nothing.
      fetching = false;
      return after(ports.round, [self = shared_from_this()] { self->step([self] { self->look(); }); });
    }
    const auto from = holders[next];
    ports.call(from, net::message::found_fetch, {}, ports.round * 4, ports.round, {}, sched::WorkClass::control,
               [self = shared_from_this(), holders = std::move(holders), next, advert, from](std::optional<net::Bytes> bytes, Unanswered why) {
                 self->step([self, holders, next, advert, from, bytes = std::move(bytes), why = std::move(why)]() mutable {
                   if (const auto record = self->fetched(from, bytes, why, &advert)) {
                     self->fetching = false;
                     self->adopt(*record);
                     return;
                   }
                   self->fetch(std::move(holders), next + 1, advert);
                 });
               });
  }
};

namespace {

std::string waits_text(const std::vector<std::pair<identity::NodeId, contract::TimePoint>>& waiting, contract::TimePoint now) {
  std::string out;
  for (const auto& [node, since] : waiting) {
    if (!out.empty()) out += ", ";
    out += short_node(node) + " (unheard " + ms_of(now - since) + " ms)";
  }
  return out;
}

}  // namespace

// One founding act: a single-decree Paxos over the founder's view, every node of which must answer
// both phases. Its steps run on the core's strand.
struct Founding::Core::Act : std::enable_shared_from_this<Act> {
  struct Unheard {
    contract::TimePoint since;
    contract::TimePoint warned;
    std::string why;
  };

  std::shared_ptr<Core> core;
  asio::any_io_executor executor;
  std::function<void(Founded)> done;
  std::vector<identity::NodeId> set;
  contract::TimePoint deadline;
  FoundingBallot ballot;
  bool finished = false;
  // Each phase's calls carry it; an answer from an older phase is not counted.
  uint64_t generation = 0;
  // The nodes an acceptor counted active that the last view lacked: the next view holds them.
  std::vector<identity::NodeId> extras;
  std::vector<identity::NodeId> view;
  bool accepting = false;
  Genesis proposal;
  size_t pending = 0;
  contract::TimePoint sent;
  std::map<identity::NodeId, Reply> replies;
  std::map<identity::NodeId, std::string> unanswered;
  std::map<identity::NodeId, Unheard> unheard;

  std::chrono::milliseconds round() const { return core->ports.round; }
  contract::TimePoint now() const { return core->ports.time->now(); }

  void attempt() {
    if (finished) return;
    if (core->ended()) return fail("the node is stopping");
    if (const auto record = core->held()) return settle(*record);
    if (now() >= deadline) return fail_deadline();
    view = core->ports.active ? core->ports.active() : std::vector<identity::NodeId>{};
    view.push_back(core->ports.self);
    view.insert(view.end(), extras.begin(), extras.end());
    std::sort(view.begin(), view.end());
    view.erase(std::unique(view.begin(), view.end()), view.end());
    extras.clear();
    accepting = false;
    send();
  }

  void send() {
    ++generation;
    replies.clear();
    unanswered.clear();
    pending = view.size();
    sent = now();
    Ask ask{ballot, view, accepting ? std::optional<Genesis>(proposal) : std::nullopt};
    const auto type = accepting ? net::message::found_accept : net::message::found_prepare;
    const auto payload = encode_ask(ask);
    const auto left = std::max(std::chrono::ceil<std::chrono::milliseconds>(deadline - sent), std::chrono::milliseconds(1));
    const auto wait = std::min(left, round() * 4);
    const auto phase = generation;
    const bool prepare = !accepting;
    for (const auto& node : view) {
      if (node == core->ports.self) {
        std::optional<Reply> reply;
        std::string why;
        try {
          reply = core->answer(ask, accepting);
        } catch (const std::exception& error) {
          why = std::string("this node cannot keep its founding register: ") + error.what();
        }
        core->step([self = shared_from_this(), phase, node, reply = std::move(reply), why = std::move(why)]() mutable {
          self->heard_from(phase, node, std::move(reply), std::move(why));
        });
        continue;
      }
      core->ports.call(node, type, payload, wait, round(), {}, sched::WorkClass::control,
                       [self = shared_from_this(), phase, node, prepare](std::optional<net::Bytes> bytes, Unanswered why) {
                         self->core->step([self, phase, node, prepare, bytes = std::move(bytes), why = std::move(why)]() mutable {
                           std::optional<Reply> reply;
                           std::string reason = std::move(why.why);
                           if (bytes) {
                             try {
                               reply = decode_reply(*bytes, prepare);
                             } catch (const net::DecodeError& error) {
                               reason = std::string("an answer this build does not read: ") + error.what();
                             }
                           }
                           self->heard_from(phase, node, std::move(reply), std::move(reason));
                         });
                       });
    }
  }

  void heard_from(uint64_t phase, const identity::NodeId& node, std::optional<Reply> reply, std::string why) {
    if (finished || phase != generation) return;
    if (reply)
      replies[node] = std::move(*reply);
    else
      unanswered[node] = why.empty() ? std::string("no answer") : std::move(why);
    if (--pending == 0) conclude();
  }

  void conclude() {
    const auto at = now();
    for (const auto& [node, _] : replies) unheard.erase(node);
    for (const auto& [node, why] : unanswered) {
      auto [entry, fresh] = unheard.try_emplace(node, Unheard{sent, sent, why});
      entry->second.why = why;
      if (fresh || at - entry->second.warned >= round() * 8) {
        entry->second.warned = at;
        core->warn("founding waits on " + short_node(node) + " (unheard " + ms_of(at - entry->second.since) + " ms): " + why);
      }
    }
    {
      contract::Lock lock(core->mutex);
      core->waiting.clear();
      for (const auto& [node, entry] : unheard) core->waiting.emplace_back(node, entry.since);
    }
    for (const auto& [node, reply] : replies)
      if (reply.kind == Kind::held) {
        core->adopt(*reply.record);
        if (const auto record = core->held()) return settle(*record);
        return fail("this node could not keep " + describe(*reply.record));
      }
    for (const auto& [node, reply] : replies)
      if (reply.kind == Kind::configured)
        return fail("node " + short_node(node) + " has a configured genesis set (agreement_genesis), and takes no part in founding");
    std::optional<uint64_t> ahead;
    for (const auto& [node, reply] : replies)
      if (reply.kind == Kind::behind) ahead = std::max(ahead.value_or(0), reply.promised.counter);
    if (ahead) {
      // Another act holds a higher promise: go above it, after a pause drawn from this act's id.
      ballot.counter = std::max(ballot.counter, *ahead) + 1;
      return retry(round() * (1 + ballot.id.bytes[0] % 4));
    }
    for (const auto& [node, reply] : replies)
      if (reply.kind == Kind::stale) extras.insert(extras.end(), reply.missing.begin(), reply.missing.end());
    if (!extras.empty()) return retry(std::chrono::milliseconds(0));
    if (!unanswered.empty()) return retry(round());
    if (!accepting) {
      // Every node of the view promised: propose what the highest ballot accepted, else this act's own.
      const std::pair<FoundingBallot, Genesis>* top = nullptr;
      for (const auto& [node, reply] : replies)
        if (reply.accepted && (!top || reply.accepted->first > top->first)) top = &*reply.accepted;
      proposal = top ? top->second : Genesis{core->ports.slots, set.empty() ? view : set, core->ports.self, ballot.id};
      accepting = true;
      return send();
    }
    core->adopt(proposal);
    if (const auto record = core->held()) return settle(*record);
    fail("this node could not keep " + describe(proposal));
  }

  void retry(std::chrono::milliseconds pause) {
    const auto phase = generation;
    auto again = [self = shared_from_this(), phase] {
      self->core->step([self, phase] {
        if (phase == self->generation) self->attempt();
      });
    };
    if (pause.count() == 0) return again();
    core->after(pause, std::move(again));
  }

  void settle(const Genesis& record) {
    Founded out;
    out.founded = true;
    out.record = record;
    out.chosen_here = record.id == ballot.id;
    if (!out.chosen_here) out.why = "the cluster is founded already: " + describe(record);
    finish(std::move(out));
  }

  void fail(std::string why) {
    Founded out;
    out.record = core->held();
    out.why = std::move(why);
    finish(std::move(out));
  }

  void fail_deadline() {
    Founded out;
    out.record = core->held();
    std::vector<std::pair<identity::NodeId, contract::TimePoint>> waits;
    for (const auto& [node, entry] : unheard) {
      out.waiting.push_back(node);
      waits.emplace_back(node, entry.since);
    }
    out.why = "not founded within the deadline";
    if (!waits.empty()) out.why += ": waiting on " + waits_text(waits, now());
    finish(std::move(out));
  }

  void finish(Founded out) {
    if (finished) return;
    finished = true;
    {
      contract::Lock lock(core->mutex);
      if (core->act.get() == this) core->act.reset();
      core->waiting.clear();
    }
    if (out.founded && out.chosen_here) core->info("founded the cluster: " + describe(*out.record));
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }
};

Founding::Founding(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {
  auto& core = *_core;
  if (!core.ports.time) throw std::invalid_argument("founding needs the node's time source");
  std::sort(core.ports.configured.begin(), core.ports.configured.end());
  core.ports.configured.erase(std::unique(core.ports.configured.begin(), core.ports.configured.end()), core.ports.configured.end());
  core.empty_table = agree::table_fingerprint(core.ports.slots, ReplicaSet{});
  core.configured_table =
      core.ports.configured.empty() ? core.empty_table : agree::table_fingerprint(core.ports.slots, ReplicaSet::of(core.ports.configured, 0));
  if (!core.ports.store) core.ports.store = std::make_shared<MemoryFoundingStore>();
  auto state = core.ports.store->load();
  if (state.adopted) {
    if (state.adopted->slots != core.ports.slots)
      throw std::invalid_argument("this node keeps " + describe(*state.adopted) + ", and is configured with " + std::to_string(core.ports.slots) + " slots");
    if (!core.ports.configured.empty())
      throw std::invalid_argument("this node keeps " + describe(*state.adopted) + ", and is configured with a genesis set (agreement_genesis): keep one");
  }
  {
    contract::Lock lock(core.mutex);
    core.state = state;
  }
  if (state.adopted && core.ports.adopted) core.ports.adopted(*state.adopted);
}

Founding::~Founding() { stop(); }

void Founding::start() {
  std::optional<Genesis> held;
  {
    contract::Lock lock(_core->mutex);
    if (_core->started || _core->stopped) return;
    _core->started = true;
    held = _core->state.adopted;
  }
  if (held && _core->ports.publish) return _core->ports.publish(genesis_advert_key, encode_advert(advert_of(*held)));
  _core->step([core = _core] { core->look(); });
}

contract::StepGate::Stopped Founding::stop(const std::function<void()>& waiting) {
  std::shared_ptr<Core::Act> act;
  {
    contract::Lock lock(_core->mutex);
    _core->stopped = true;
    act = std::move(_core->act);
  }
  const auto how = _core->steps.stop(waiting);
  // No step of the act runs from here (or, stopped from inside one, this is its thread): it is answered here.
  if (act) act->fail("the node is stopping");
  return how;
}

void Founding::found(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Founded)> done) {
  auto& core = *_core;
  std::sort(set.begin(), set.end());
  set.erase(std::unique(set.begin(), set.end()), set.end());
  Founded out;
  // Whole before it is published: a stop that takes it at once answers it. One refused is answered through it too.
  auto act = std::make_shared<Core::Act>();
  act->core = _core;
  act->executor = std::move(executor);
  act->done = std::move(done);
  bool begun = false;
  if (!core.ports.configured.empty()) {
    out.why = "this node has a configured genesis set (agreement_genesis): it takes no part in founding";
  } else {
    contract::Lock lock(core.mutex);
    out.record = core.state.adopted;
    if (core.stopped) {
      out.why = "the node is stopping";
    } else if (core.state.adopted) {
      if (!set.empty() && set != core.state.adopted->set) {
        out.why = "this cluster is founded already, as " + describe(*core.state.adopted) + ": a second founding is refused";
      } else {
        out.founded = true;
        out.why = describe(*core.state.adopted);
      }
    } else if (core.act) {
      out.why = "a founding act is under way on this node";
    } else {
      uint64_t counter = core.state.promised ? core.state.promised->counter : 0;
      if (core.state.accepted) counter = std::max(counter, core.state.accepted->first.counter);
      act->ballot = {counter + 1, core.ports.fresh ? core.ports.fresh() : FoundingId{}};
      act->set = std::move(set);
      act->deadline = core.ports.time->now() + deadline;
      core.act = act;
      core.waiting.clear();
      begun = true;
    }
  }
  if (!begun) return asio::post(act->executor, [done = std::move(act->done), out = std::move(out)] { done(out); });
  core.after(deadline, [act] {
    act->core->step([act] {
      if (!act->finished) act->fail_deadline();
    });
  });
  core.step([act] { act->attempt(); });
}

std::optional<Genesis> Founding::record() const { return _core->held(); }

std::string Founding::status() const {
  auto& core = *_core;
  const auto now = core.ports.time->now();
  contract::Lock lock(core.mutex);
  std::string met;
  for (const auto& one : core.met)
    met += (met.empty() ? "; refused peers holding another founding record: " : ", ") + short_id(one.advert.id) + " (founder " +
           short_node(one.advert.founder) + ", last " + ms_of(now - one.last) + " ms ago)";
  if (!core.ports.configured.empty()) return "a configured genesis set: this node takes no part in founding" + met;
  if (core.state.adopted) return describe(*core.state.adopted) + met;
  if (!core.act) return "not founded";
  if (core.waiting.empty()) return "not founded: a founding act is under way";
  return "not founded: a founding act is under way, waiting on " + waits_text(core.waiting, core.ports.time->now());
}

void Founding::serve(const identity::NodeId&, const net::Message& request, std::function<void(net::Message)> answer) {
  auto& core = *_core;
  if (core.ended()) return answer(net::error_reply(503, "stopping", "the node is stopping"));
  net::Message out;
  try {
    if (request.type == net::message::found_fetch) {
      const auto held = core.held();
      out.type = net::message::found_fetch_reply;
      // An empty answer: this node holds no record.
      if (held) out.payload = encode_genesis(*held);
    } else if (request.type == net::message::found_prepare || request.type == net::message::found_accept) {
      const bool accept = request.type == net::message::found_accept;
      const auto reply = core.answer(decode_ask(request.payload, accept), accept);
      out.type = accept ? net::message::found_accept_reply : net::message::found_prepare_reply;
      out.payload = encode_reply(reply, !accept);
    } else {
      out = net::error_reply(400, "bad_request", "not a founding request");
    }
  } catch (const net::DecodeError& error) {
    out = net::error_reply(400, "bad_request", std::string("a founding request this build does not read: ") + error.what());
  } catch (const std::exception& error) {
    out = net::error_reply(500, "internal", std::string("this node cannot keep its founding register: ") + error.what());
  }
  answer(std::move(out));
}

void Founding::heard() {
  _core->step([core = _core] { core->look(); });
}

void Founding::fetch_from(const identity::NodeId& from, std::function<void()> then) {
  // `then` is told once, whether the step runs or the stop refuses it.
  auto refused = [core = _core, then] { asio::post(core->ports.executor, then); };
  _core->step(
      [core = _core, from, then = std::move(then)]() mutable {
        if (core->held() || !core->ports.configured.empty() || core->ended()) return asio::post(core->ports.executor, std::move(then));
        std::optional<GenesisAdvert> advert;
        if (core->ports.adverts)
          for (const auto& [node, value] : core->ports.adverts(genesis_advert_key))
            if (node == from) advert = decode_advert(value);
        core->ports.call(from, net::message::found_fetch, {}, core->ports.round * 4, core->ports.round, {}, sched::WorkClass::control,
                         [core, from, advert, then = std::move(then)](std::optional<net::Bytes> bytes, Unanswered why) {
                           core->step(
                               [core, from, advert, then, bytes = std::move(bytes), why = std::move(why)]() mutable {
                                 if (const auto record = core->fetched(from, bytes, why, advert ? &*advert : nullptr)) core->adopt(*record);
                                 asio::post(core->ports.executor, std::move(then));
                               },
                               [core, then] { asio::post(core->ports.executor, then); });
                         });
      },
      std::move(refused));
}

uint64_t Founding::table() const {
  if (const auto held = _core->held()) return agree::table_fingerprint(*held);
  return _core->configured_table;
}

std::string Founding::admit(std::optional<std::span<const uint8_t>> peer_genesis, std::optional<uint64_t> peer_table) const {
  const auto held = _core->held();
  const auto& configured = _core->ports.configured;
  if (peer_genesis) {
    if (const auto theirs = decode_advert(*peer_genesis)) {
      if (theirs->slots != _core->ports.slots)
        return "the peer's agreement slot count (" + std::to_string(theirs->slots) + ") differs from this node's (" + std::to_string(_core->ports.slots) + ")";
      if (held && advert_of(*held) != *theirs)
        return _core->refused(*theirs,
                              "two foundings happened: a peer holds founding record " + short_id(theirs->id) + " (founder " + short_node(theirs->founder) +
                                  "), and this node holds " + describe(*held) + ": the two never meet",
                              "To join them, keep one cluster's record: stop the other cluster's nodes, clear their adopted record and restart them, "
                              "and they adopt this one (every value agreed under the cleared record is discarded)");
      if (!configured.empty())
        return _core->refused(*theirs,
                              "a peer holds founding record " + short_id(theirs->id) + " (founder " + short_node(theirs->founder) +
                                  "), and this node has a configured genesis set (agreement_genesis): the two never meet",
                              "A node joins a founded cluster with no agreement_genesis set");
      return {};
    }
  }
  // A peer that advertises no table (an older node) joins, and is refused at every agreement request.
  if (!peer_table) return {};
  const auto mine = table();
  if (*peer_table == mine) return {};
  // A founded node admits one with no record and no set, which adopts.
  if (held && *peer_table == _core->empty_table) return {};
  return "the peer's agreement slot table (count or genesis set) differs from this node's";
}

}  // namespace dannan::agree
