//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/agreement.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>

#include "dannan/agree/wire.h"
#include "dannan/identity/crypto.h"
#include "dannan/net/routes.h"

namespace dannan::agree {

namespace asio = boost::asio;
using Reply = std::function<void(std::optional<net::Bytes>, std::string)>;

// Anti-entropy's state for one space (the register layer, 0.13.0): per slot, the XOR over its
// names of SHA-256(name, version) as notices have told this node, so a notice delivered costs
// O(1) and no per-name state; whether it is known yet (a start knows nothing until recovery or a
// repair sets it); and how many rounds running it has differed from a replica's.
struct Entropy {
  using Digest = std::array<uint8_t, 32>;
  mutable contract::Mutex mutex;
  std::vector<Digest> digests DANNAN_GUARDED_BY(mutex);
  std::vector<uint8_t> known DANNAN_GUARDED_BY(mutex);
  std::vector<uint32_t> mismatches DANNAN_GUARDED_BY(mutex);
  AntiEntropyStats stats DANNAN_GUARDED_BY(mutex);

  explicit Entropy(uint32_t slots) : digests(slots), known(slots, 0), mismatches(slots, 0) {}

  static Digest hash(const Name& name, std::span<const uint8_t> version) {
    identity::Sha256Hasher hasher;
    net::Writer prefix;
    prefix.u32(static_cast<uint32_t>(name.size()));
    hasher.update(prefix.data());
    hasher.update(name);
    hasher.update(version);
    return hasher.finish().bytes;
  }
  static void fold(Digest& into, const Digest& with) {
    for (size_t i = 0; i < into.size(); ++i) into[i] ^= with[i];
  }
  // A notice told: the version it replaced out, the new one in (none when deleted).
  void told(const Notice& notice) {
    contract::Lock lock(mutex);
    if (notice.slot >= digests.size()) return;
    auto& digest = digests[notice.slot];
    if (!notice.previous.empty()) fold(digest, hash(notice.name, notice.previous));
    if (!notice.deleted) fold(digest, hash(notice.name, notice.version));
  }
  // The slot's digest set whole: by a repair, or by recovery.
  void set(Slot slot, const Digest& digest) {
    contract::Lock lock(mutex);
    if (slot >= digests.size()) return;
    digests[slot] = digest;
    known[slot] = 1;
    mismatches[slot] = 0;
  }
  // A round's comparison: whether the slot needs repair now (differed two rounds running, or never
  // known).
  bool compare(Slot slot, const Digest& theirs) {
    contract::Lock lock(mutex);
    ++stats.rounds;
    if (known[slot] && digests[slot] == theirs) {
      mismatches[slot] = 0;
      return false;
    }
    ++stats.mismatches;
    // Never known: nothing to wait for, a repair sets it. Known and differing: once may be an accept
    // not yet committed, so only twice running.
    return !known[slot] || ++mismatches[slot] >= 2;
  }
  void repaired(size_t names) {
    contract::Lock lock(mutex);
    ++stats.repairs;
    stats.names_repaired += names;
  }
  AntiEntropyStats snapshot() const {
    contract::Lock lock(mutex);
    return stats;
  }
};

// One space served on this node: its store, the capability its proposers advertise,
// and its requests one at a time (load, the rules, keep, answer).
//
// Lifetime: the core holds each space it serves, and nothing a store may hold holds a space:
// a completion handed to the store reaches it weakly. Closed as the owner goes or unserves it,
// a space refuses what is queued and what arrives, so no request outlives it waiting.
struct Space {
  std::string name;
  std::string capability;
  std::shared_ptr<AcceptorStore> store;
  asio::any_io_executor executor;
  // Its notices' handler and where it runs (empty: none asked for).
  ServeOptions options;
  // Anti-entropy's, when asked for.
  std::shared_ptr<Entropy> entropy;
  // A request: its work, given the step that runs the next; and its refusal, should the space
  // close before the work starts.
  struct Queued {
    std::function<void(std::function<void()>)> task;
    std::function<void()> refuse;
  };
  contract::Mutex mutex;
  std::deque<Queued> queue DANNAN_GUARDED_BY(mutex);
  bool busy DANNAN_GUARDED_BY(mutex) = false;
  bool closed DANNAN_GUARDED_BY(mutex) = false;

  void enqueue(Queued request, const std::shared_ptr<Space>& self) {
    {
      contract::Lock lock(mutex);
      if (!closed) {
        queue.push_back(std::move(request));
        if (busy) return;
        busy = true;
        request = {};
      }
    }
    if (request.refuse) return request.refuse();
    next(self);
  }
  // Refuses what waits, and everything after.
  void close() {
    std::deque<Queued> refused;
    {
      contract::Lock lock(mutex);
      closed = true;
      refused.swap(queue);
    }
    for (auto& request : refused) request.refuse();
  }
  // Each step posted: a store that answers at once never recurses. The step holds the space
  // weakly, as a store may hold it: one closed and let go of has no next.
  static void next(const std::shared_ptr<Space>& self) {
    Queued request;
    {
      contract::Lock lock(self->mutex);
      if (self->queue.empty() || self->closed) {
        self->busy = false;
        return;
      }
      request = std::move(self->queue.front());
      self->queue.pop_front();
    }
    request.task([weak = std::weak_ptr<Space>(self), executor = self->executor] {
      asio::post(executor, [weak] {
        if (const auto space = weak.lock()) next(space);
      });
    });
  }
};

namespace {

// A request as the acceptor serves it, whichever kind.
struct Request {
  enum class Kind { prepare, accept, purge, settle } kind;
  std::string space;
  Slot slot = 0;
  std::vector<Name> names;
  // A transfer's request loads every name held in the slot as well.
  bool every = false;
  std::optional<Prepare> prepare;
  std::optional<Accept> accept;
  std::optional<Purge> purge;
  std::optional<Settle> settle;
  // The sender's slot table's fingerprint.
  uint64_t table = 0;
  // Whether the store loads values: a value-less prepare's answers carry none.
  bool values = true;
};

Request decode_request(const net::Message& message) {
  namespace m = net::message;
  Request out{};
  if (message.type == m::agree_prepare) {
    auto decoded = decode_prepare(message.payload);
    const bool values = decoded.prepare.values;
    out =
        Request{Request::Kind::prepare, decoded.space, decoded.prepare.slot, decoded.prepare.names, decoded.prepare.to.has_value(), decoded.prepare, {}, {}, {},
                decoded.table,          values};
  } else if (message.type == m::agree_accept) {
    auto decoded = decode_accept(message.payload);
    out = Request{Request::Kind::accept, decoded.space, decoded.accept.slot, decoded.accept.names, decoded.accept.to.has_value(), {}, decoded.accept, {}, {},
                  decoded.table,         true};
  } else if (message.type == m::agree_purge) {
    auto decoded = decode_purge(message.payload);
    out = Request{Request::Kind::purge, decoded.space, decoded.purge.slot, decoded.purge.names, false, {}, {}, decoded.purge, {}, decoded.table, true};
  } else {
    auto decoded = decode_settle(message.payload);
    out = Request{Request::Kind::settle, decoded.space, decoded.settle.slot, {}, false, {}, {}, {}, decoded.settle, decoded.table, true};
  }
  return out;
}

net::MessageType reply_type(Request::Kind kind) {
  namespace m = net::message;
  switch (kind) {
    case Request::Kind::prepare:
      return m::agree_prepare_reply;
    case Request::Kind::accept:
      return m::agree_accept_reply;
    case Request::Kind::purge:
      return m::agree_purge_reply;
    case Request::Kind::settle:
      return m::agree_settle_reply;
  }
  return m::agree_accept_reply;
}

Refusal refusal_of(std::string why) { return Refusal{std::move(why), std::nullopt, std::nullopt, std::nullopt}; }

// A notice on the wire: the space, slot and name, the version and the one it replaced, flags, and
// the value when it travels inline.
constexpr uint8_t notice_has_value = 1;
constexpr uint8_t notice_deleted = 2;
constexpr uint8_t notice_repair = 4;
// A notice is answered at once and never waited on: this long for the answer, then let go.
constexpr std::chrono::milliseconds notice_deadline{2000};

net::Bytes encode_notice(const Notice& notice) {
  net::Writer out;
  out.string(notice.space);
  out.u32(notice.slot);
  out.bytes(notice.name);
  out.bytes(notice.version);
  out.bytes(notice.previous);
  out.u8(static_cast<uint8_t>((notice.value ? notice_has_value : 0) | (notice.deleted ? notice_deleted : 0) | (notice.repair ? notice_repair : 0)));
  if (notice.value) out.bytes(*notice.value);
  return out.take();
}

Notice decode_notice(std::span<const uint8_t> payload) {
  net::Reader in(payload);
  Notice out;
  out.space = in.string(max_space);
  out.slot = in.u32();
  out.name = in.bytes(max_name);
  out.version = in.bytes(40);
  out.previous = in.bytes(40);
  if (!ballot_of(out.version) || (!out.previous.empty() && !ballot_of(out.previous))) throw net::DecodeError("a notice's version is not a version");
  const auto flags = in.u8();
  if (flags & ~(notice_has_value | notice_deleted | notice_repair)) throw net::DecodeError("a notice with flags this build does not know");
  out.deleted = flags & notice_deleted;
  out.repair = flags & notice_repair;
  if (flags & notice_has_value) out.value = in.bytes(max_notice_inline);
  in.finish();
  return out;
}

}  // namespace

struct Agreement::Core : std::enable_shared_from_this<Core> {
  asio::any_io_executor executor;
  identity::NodeId self;
  identity::NodeId epoch;
  Table table;
  // The table's fingerprint, carried on every request and checked on every one served.
  uint64_t fingerprint = 0;
  Call call;
  Advertises advertises;
  const contract::TimeSource* time;
  Schedule schedule;
  Publish publish;
  Adverts adverts;
  // Each space's slot bitmap, as last published. Held across the publish, so two keeps never
  // publish out of order. Lock order: this before the roster's own (publish sets an advert).
  contract::Mutex publishing;
  std::map<std::string, std::vector<uint8_t>> bitmaps DANNAN_GUARDED_BY(publishing);
  // Cleared as the owner goes, under `publishing`: `publish` reaches into the node, and a store's
  // completion may still note a keep after it (Mimir's report on 0.9.2).
  bool may_publish DANNAN_GUARDED_BY(publishing) = true;
  // Cleared as the owner goes: an answer to a request a peer made reaches into the node too.
  // Held shared across each answer, so the owner's end waits for one in flight.
  contract::SharedMutex answering;
  bool may_answer DANNAN_GUARDED_BY(answering) = true;

  // `answer`, given only while the owner is there, and nothing after: a store may complete a
  // request at any time, and the core outlive the node.
  std::function<void(net::Message)> guarded(std::function<void(net::Message)> answer) {
    return [weak = weak_from_this(), answer = std::move(answer)](net::Message message) {
      const auto core = weak.lock();
      if (!core) return;
      contract::ReadLock lock(core->answering);
      if (core->may_answer) answer(std::move(message));
    };
  }

  // The fast path's cache: this node's last committed change of each name list, by space,
  // slot, set and names. Taken by the next change of the same names, put back by its commit,
  // so a change that fails leaves none and the one after goes the full way.
  struct Last {
    // The ballot it committed at, and the one its accept reserved for the next.
    Ballot ballot;
    Ballot reserved;
    std::vector<std::optional<Bytes>> values;
    std::vector<Ballot> changed_at;
    // A value-less change's instead of values: each name's summary as its commit left it, and
    // whether this node's acceptor took it. Kept under a key of its own.
    std::vector<Bytes> summaries{};
    bool local = false;
    // Each name's ancestry as the commit left it.
    std::vector<std::vector<Ballot>> ancestry{};
  };
  static constexpr size_t max_lasts = 65536;
  contract::Mutex lasts_mutex;
  std::map<std::string, Last> lasts DANNAN_GUARDED_BY(lasts_mutex);

  static std::string last_key(const std::string& space, Slot slot, const ReplicaSet& set, const std::vector<Name>& names) {
    net::Writer out;
    out.string(space);
    out.u32(slot);
    out.u64(set.version);
    for (const auto& node : set.nodes) out.fixed(node.bytes);
    for (const auto& name : names) out.bytes(name);
    const auto bytes = out.take();
    return std::string(bytes.begin(), bytes.end());
  }
  std::optional<Last> take_last(const std::string& key) {
    contract::Lock lock(lasts_mutex);
    const auto found = lasts.find(key);
    if (found == lasts.end()) return std::nullopt;
    auto out = std::move(found->second);
    lasts.erase(found);
    return out;
  }
  void keep_last(const std::string& key, Last last) {
    contract::Lock lock(lasts_mutex);
    // Bounded: past it, the cache starts again, and the next change of each goes the full way.
    if (lasts.size() >= max_lasts) lasts.clear();
    lasts[key] = std::move(last);
  }
  std::atomic<uint64_t> counter{0};
  // Operation ids' counter (operation_id()); the epoch keeps a restart's from repeating.
  std::atomic<uint64_t> operations{0};
  // Each change's own, so two on one node never share a backoff sequence.
  std::atomic<uint64_t> runs{0};
  mutable contract::Mutex mutex;
  std::map<std::string, std::shared_ptr<Space>> spaces DANNAN_GUARDED_BY(mutex);
  // Set as the owner goes: `call` reaches into the node, so no change still in flight
  // may use it after. Held shared across each call, so the owner's end waits for one.
  contract::SharedMutex lifetime;
  bool closed DANNAN_GUARDED_BY(lifetime) = false;

  std::shared_ptr<Space> find(const std::string& name) const {
    contract::Lock lock(mutex);
    const auto found = spaces.find(name);
    return found == spaces.end() ? nullptr : found->second;
  }

  // Above every ballot this node has made or heard of.
  Ballot next_ballot(uint64_t above) {
    uint64_t current = counter.load();
    uint64_t next = 0;
    do {
      next = std::max(current, above) + 1;
    } while (!counter.compare_exchange_weak(current, next));
    return Ballot{next, self, epoch};
  }

  // A record of `slot` of `space` was just kept here: whether this node serves it goes into
  // the space's slot advert, published when it changes.
  void note(const std::string& space, Slot slot, const SlotState& record) {
    if (!publish) return;
    const bool serving = record.served && record.served->contains(self);
    contract::Lock lock(publishing);
    if (!may_publish) return;
    auto& bitmap = bitmaps[space];
    bitmap.resize((table.slots + 7) / 8);
    const auto bit = static_cast<uint8_t>(1u << (slot % 8));
    auto& byte = bitmap[slot / 8];
    const auto next = static_cast<uint8_t>(serving ? (byte | bit) : (byte & ~bit));
    if (next == byte) return;
    byte = next;
    publish(Agreement::slot_advert(space), net::Bytes(bitmap.begin(), bitmap.end()));
  }

  void withdraw(const std::string& space) {
    if (!publish) return;
    contract::Lock lock(publishing);
    if (!may_publish) return;
    bitmaps.erase(space);
    publish(Agreement::slot_advert(space), std::nullopt);
  }

  // Serves a request: an answer at once, or nothing when `answer` will be called.
  std::optional<net::Message> serve(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer) {
    // An answer given later, through whatever the store holds, reaches the asker only while the
    // owner is there.
    answer = guarded(std::move(answer));
    if (message.type == net::message::agree_fetch) return serve_fetch(from, message, std::move(answer));
    if (message.type == net::message::agree_notice) return receive_notice(from, message);
    if (message.type == net::message::agree_names) return serve_names(from, message, std::move(answer));
    Request request;
    try {
      request = decode_request(message);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    const auto replied = reply_type(request.kind);
    if (request.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(request.slot) + " is past this cluster's table");
    const auto space = find(request.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + request.space);
    // Only the owner's nodes vote or write (Lugh's review).
    if (from != self && !advertises(from, space->capability))
      return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    const auto refusal = [kind = request.kind, replied](std::string why) {
      return kind == Request::Kind::prepare ? net::Message{replied, encode(PrepareAnswer{refusal_of(std::move(why)), {}, {}, {}, {}}), {}}
                                            : net::Message{replied, encode(AcceptAnswer{refusal_of(std::move(why))}), {}};
    };
    if (request.table != fingerprint) return refusal("the sender's slot table (count or genesis set) differs from this node's");
    if (!space->store->ready()) return refusal("this acceptor is catching up");
    const auto stopped = [answer, refusal] { answer(refusal("this node no longer serves the space")); };
    auto task = [core = shared_from_this(), weak = std::weak_ptr<Space>(space), me = self, genesis = table.genesis, from, refusal, request = std::move(request),
                 replied, answer](std::function<void()> done) mutable {
      const auto served = weak.lock();
      if (!served) {
        answer(refusal("this node no longer serves the space"));
        return done();
      }
      const auto slot = request.slot;
      const auto every = request.every;
      const auto values = request.values;
      auto names = request.names;
      // Held by the store until it answers: the space only weakly, and the keep's completion not
      // at all, so a store still busy as the owner goes holds nothing of the space's.
      served->store->load(
          slot, names, every, values, [core, weak, me, genesis, from, refusal, request = std::move(request), replied, answer, done](Held held) mutable {
            const auto serving = weak.lock();
            if (!serving) {
              answer(refusal("this node no longer serves the space"));
              return done();
            }
            if (held.states.size() != held.names.size() || held.names.size() < request.names.size()) {
              answer(refusal("the store loaded a different count"));
              return done();
            }
            if (request.every && held.names.size() > max_names) {
              answer(refusal("the slot holds more names than one transfer carries"));
              return done();
            }
            std::optional<Held> keep;
            net::Bytes reply;
            switch (request.kind) {
              case Request::Kind::prepare: {
                auto step = on_prepare(me, from, *request.prepare, held, genesis);
                keep = std::move(step.keep);
                reply = encode(step.answer);
                break;
              }
              case Request::Kind::accept: {
                auto step = on_accept(me, from, *request.accept, held, genesis);
                keep = std::move(step.keep);
                reply = encode(step.answer);
                break;
              }
              case Request::Kind::purge: {
                auto step = on_purge(me, from, *request.purge, held);
                reply = encode(AcceptAnswer{step.refused});
                if (!step.refused) keep = std::move(step.keep);
                break;
              }
              case Request::Kind::settle: {
                auto step = on_settle(me, from, *request.settle, held);
                keep = std::move(step.keep);
                reply = encode(step.answer);
                break;
              }
            }
            if (!keep) {
              answer({replied, std::move(reply), {}});
              return done();
            }
            serving->store->keep(request.slot, *keep,
                                 [core, name = serving->name, slot = request.slot, record = keep->slot, answer, done, replied, refusal,
                                  reply = std::move(reply), kind = request.kind, carried = request.names.size()](AcceptorStore::Kept kept) {
                                   if (kept.kept) {
                                     core->note(name, slot, record);
                                     answer(net::Message{replied, reply, {}});
                                   } else if (kind == Request::Kind::accept && !kept.need_whole.empty() &&
                                              std::all_of(kept.need_whole.begin(), kept.need_whole.end(), [carried](size_t i) { return i < carried; })) {
                                     // The store's own check refused a delta: nothing kept, those names asked for whole.
                                     answer(net::Message{replied, encode(AcceptAnswer{std::nullopt, std::move(kept.need_whole)}), {}});
                                   } else {
                                     answer(refusal("the store could not keep"));
                                   }
                                   done();
                                 });
          });
    };
    space->enqueue({std::move(task), stopped}, space);
    return std::nullopt;
  }

  // A fetch: the value held at exactly the ballot asked, the piece from the offset asked.
  // Read in the space's order with its other requests; nothing is kept.
  std::optional<net::Message> serve_fetch(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer) {
    namespace m = net::message;
    FetchMessage fetch;
    try {
      fetch = decode_fetch(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    if (fetch.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(fetch.slot) + " is past this cluster's table");
    const auto space = find(fetch.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + fetch.space);
    if (from != self && !advertises(from, space->capability))
      return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    const auto refusal = [](std::string why) {
      return net::Message{m::agree_fetch_reply, encode(FetchAnswer{refusal_of(std::move(why)), false, 0, 0, {}}), {}};
    };
    if (fetch.table != fingerprint) return refusal("the sender's slot table (count or genesis set) differs from this node's");
    const auto in_either = [&fetch](const identity::NodeId& node) { return fetch.set.contains(node) || (fetch.to && fetch.to->contains(node)); };
    if (!in_either(self)) return refusal("this node is not in the replica set named");
    if (!in_either(from)) return refusal("the sender is not in the replica set named");
    if (!space->store->ready()) return refusal("this acceptor is catching up");
    const auto stopped = [answer, refusal] { answer(refusal("this node no longer serves the space")); };
    space->enqueue(
        {[weak = std::weak_ptr<Space>(space), fetch = std::move(fetch), refusal, answer](std::function<void()> done) mutable {
           const auto served = weak.lock();
           if (!served) {
             answer(refusal("this node no longer serves the space"));
             return done();
           }
           const auto slot = fetch.slot;
           const auto name = fetch.name;
           const auto ballot = fetch.ballot;
           const auto since = fetch.since;
           served->store->value(slot, name, ballot, since, [fetch = std::move(fetch), refusal, answer, done](std::optional<AcceptorStore::Fetched> fetched) {
             if (!fetched) {
               answer(net::Message{m::agree_fetch_reply, encode(FetchAnswer{}), {}});
               return done();
             }
             const auto& value = fetched->bytes;
             if (value.size() > max_value || fetch.offset > value.size() || (fetched->past && !fetch.since)) {
               answer(refusal(value.size() > max_value        ? "the value is over the largest value"
                              : fetched->past && !fetch.since ? "the store answered past a summary it was not asked for"
                                                              : "the offset is past the value"));
               return done();
             }
             const auto start = static_cast<size_t>(fetch.offset);
             const auto length = std::min(max_piece, value.size() - start);
             FetchAnswer piece{std::nullopt,
                               true,
                               value.size(),
                               fetch.offset,
                               Bytes(value.begin() + static_cast<std::ptrdiff_t>(start), value.begin() + static_cast<std::ptrdiff_t>(start + length)),
                               fetched->past};
             answer(net::Message{m::agree_fetch_reply, encode(piece), {}});
             done();
           });
         },
         stopped},
        space);
    return std::nullopt;
  }

  // This node's own acceptor, without the network.
  void serve_local(net::MessageType type, net::Bytes payload, Reply done) {
    auto shared = std::make_shared<Reply>(std::move(done));
    const auto told = [shared](net::Message message) {
      if (const auto refusal = net::refusal_of(message)) return (*shared)(std::nullopt, refusal->message);
      (*shared)(std::move(message.payload), {});
    };
    if (auto now = serve(self, net::Message{type, std::move(payload), {}}, told)) told(std::move(*now));
  }

  void send(const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, Reply done) {
    contract::ReadLock lock(lifetime);
    if (closed) return done(std::nullopt, "the node is stopping");
    if (to == self) return serve_local(type, std::move(payload), std::move(done));
    call(to, type, std::move(payload), deadline, std::move(done));
  }

  // The inline bound for notices this node sends (agree.notice_inline).
  std::atomic<size_t> notice_inline{default_notice_inline};

  // After a commit: one notice per register it altered, to each replica of its set that asks for
  // the space's notices, this node included. Never retried, never waited on.
  void notify(const std::string& space, Slot slot, const Attempt& committed) {
    if (committed.prepare().to || committed.read_only() || committed.declined_change() || !adverts) return;
    const auto& names = committed.prepare().names;
    const auto& changed_at = committed.changed_at();
    const auto& previous = committed.previous_changed_at();
    if (names.empty() || changed_at.size() != names.size() || previous.size() != names.size()) return;
    std::vector<identity::NodeId> asking;
    for (const auto& [node, value] : adverts(Agreement::notice_advert(space)))
      if (committed.prepare().set.contains(node)) asking.push_back(node);
    if (asking.empty()) return;
    const auto bound = notice_inline.load(std::memory_order_relaxed);
    const auto values = committed.is_deltas() ? std::vector<std::optional<Bytes>>{} : committed.values();
    for (size_t i = 0; i < names.size(); ++i) {
      if (changed_at[i] == previous[i]) continue;
      Notice notice;
      notice.space = space;
      notice.slot = slot;
      notice.name = names[i];
      notice.version = version_of(changed_at[i]);
      if (!previous[i].zero()) notice.previous = version_of(previous[i]);
      if (i < values.size()) {
        notice.deleted = !values[i];
        if (values[i] && values[i]->size() <= bound) notice.value = values[i];
      }
      const auto payload = encode_notice(notice);
      for (const auto& node : asking) send(node, net::message::agree_notice, payload, notice_deadline, [](std::optional<net::Bytes>, std::string) {});
    }
  }

  // A notice from a proposer: handed to the space's handler, answered at once.
  std::optional<net::Message> receive_notice(const identity::NodeId& from, const net::Message& message) {
    Notice notice;
    try {
      notice = decode_notice(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    if (notice.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(notice.slot) + " is past this cluster's table");
    const auto space = find(notice.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + notice.space);
    if (from != self && !advertises(from, space->capability))
      return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (space->options.on_committed) {
      if (space->entropy && !notice.repair) space->entropy->told(notice);
      const auto at = space->options.executor ? space->options.executor : space->executor;
      asio::post(at, [handler = space->options.on_committed, notice = std::move(notice)]() mutable { handler(std::move(notice)); });
    }
    return net::Message{net::message::ok, {}, {}};
  }

  // A page of a slot's names, from the store's value-less load of the whole slot: no store gains a
  // method. Answered later, once the store has loaded.
  std::optional<net::Message> serve_names(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer) {
    NamesMessage request;
    try {
      request = decode_names(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    const auto refused = [](std::string why) {
      NamesAnswer out;
      out.refused = refusal_of(std::move(why));
      return net::Message{net::message::agree_names_reply, encode(out), {}};
    };
    if (request.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(request.slot) + " is past this cluster's table");
    const auto space = find(request.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + request.space);
    if (from != self && !advertises(from, space->capability))
      return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (request.table != fingerprint) return refused("the sender's slot table (count or genesis set) differs from this node's");
    if (!space->store->ready()) return refused("this acceptor is catching up");
    space->store->load(request.slot, {}, true, false, [request, answer](Held held) {
      NamesAnswer out;
      out.served = held.slot.served;
      std::vector<size_t> order;
      for (size_t i = 0; i < held.names.size() && i < held.states.size(); ++i)
        if (!request.after || name_before(*request.after, held.names[i])) order.push_back(i);
      std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return name_before(held.names[a], held.names[b]); });
      // Bounded by count and by bytes, so a page of long names stays one message.
      size_t bytes = 0;
      for (const auto i : order) {
        if (out.names.size() >= request.limit || (!out.names.empty() && bytes + held.names[i].size() > max_piece)) {
          out.more = true;
          break;
        }
        bytes += held.names[i].size() + 48;
        out.names.push_back(held.names[i]);
        out.changed_at.push_back(held.states[i].changed_at);
        out.has_value.push_back(holds_value(held.states[i]) ? 1 : 0);
      }
      answer(net::Message{net::message::agree_names_reply, encode(out), {}});
    });
    return std::nullopt;
  }

  // Whether this node asks for `space`'s notices, in its advert.
  void advertise_notices(const std::string& space, bool on) {
    contract::Lock lock(publishing);
    if (!may_publish || !publish) return;
    publish(Agreement::notice_advert(space), on ? std::optional<net::Bytes>(net::Bytes{1}) : std::nullopt);
  }
};

// One change or transfer, retried until committed, refused for its set, or out of time. A
// change that finds a transfer to its set unfinished finishes it first.
struct Agreement::Run : std::enable_shared_from_this<Run> {
  // Makes the run's own attempt under a ballot.
  using Make = std::function<Attempt(Ballot)>;

  std::shared_ptr<Core> core;
  asio::strand<asio::any_io_executor> strand;
  std::string space;
  Slot slot;
  Make make;
  // A plain change's: its first try on the fast path, when this node's last commit of its
  // names is cached; and what its commit leaves in the cache.
  std::function<std::optional<Attempt>()> make_fast;
  std::function<void(const Attempt&, const Ballot& reserved)> on_commit;
  // Every accept this run has sent for its own change, with that attempt's result, and what
  // its recipients have answered so far, late answers included. One that every recipient
  // refused was taken nowhere, so nothing can build on it; a silent recipient may have taken it.
  struct Sent {
    Ballot ballot;
    Bytes result;
    uint64_t generation = 0;
    size_t recipients = 0;
    std::set<identity::NodeId> refused;
    std::set<identity::NodeId> took;
  };
  std::vector<Sent> sent;

  // The accepts an acceptor may have taken, for the attempt's own().
  std::vector<std::pair<Ballot, Bytes>> may_be_taken() const {
    std::vector<std::pair<Ballot, Bytes>> out;
    for (const auto& each : sent)
      if (!each.took.empty() || each.refused.size() < each.recipients) out.emplace_back(each.ballot, each.result);
    return out;
  }
  // An accept answer from `node` to generation `at`'s accept, whichever generation is current.
  void tally(uint64_t at, const identity::NodeId& node, const std::optional<AcceptAnswer>& answer) {
    if (!answer) return;
    for (auto& each : sent) {
      if (each.generation != at) continue;
      if (answer->refused || !answer->need_whole.empty())
        each.refused.insert(node);
      else
        each.took.insert(node);
    }
  }
  // The ballot the last accept sent reserved.
  std::optional<Ballot> reserved;
  contract::TimePoint deadline;
  asio::any_io_executor reply;
  std::function<void(Outcome)> done;
  std::unique_ptr<Attempt> attempt;
  // An unfinished transfer being finished before the run's own attempt: from, to.
  std::optional<std::pair<ReplicaSet, ReplicaSet>> finishing;
  uint32_t finished_transfers = 0;
  uint64_t generation = 0;
  size_t outstanding = 0;
  // The current attempt's fetches already asked for, by their id.
  std::set<size_t> fetches_started;
  bool finished = false;
  uint32_t attempts = 0;
  // Which backoff is current: a retry superseded by another does nothing.
  uint64_t retries = 0;
  // Seeded from the node and its epoch, so a simulation's run replays exactly.
  std::mt19937_64 random;

  Run(std::shared_ptr<Core> owner, std::string space_name, Slot slot_of_run, Make making, contract::TimePoint until, asio::any_io_executor told,
      std::function<void(Outcome)> then)
      : core(std::move(owner)),
        strand(asio::make_strand(core->executor)),
        space(std::move(space_name)),
        slot(slot_of_run),
        make(std::move(making)),
        deadline(until),
        reply(std::move(told)),
        done(std::move(then)),
        random(seed(core->self, core->epoch, ++core->runs)) {}

  static uint64_t seed(const identity::NodeId& node, const identity::NodeId& epoch, uint64_t counter) {
    uint64_t out = counter;
    for (const auto byte : node.bytes) out = out * 131 + byte;
    for (const auto byte : epoch.bytes) out = out * 131 + byte;
    return out;
  }

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::ceil<std::chrono::milliseconds>(deadline - core->time->now()), std::chrono::milliseconds(1));
  }

  // How long this attempt's prepares, accepts and fetches wait for an answer: first_round,
  // doubled with each attempt, never past the deadline. A silent acceptor then counts as not
  // answering, so the attempt retries, or a fetch moves to the next holder, rather than waiting
  // on it until the deadline.
  std::chrono::milliseconds round() const {
    const auto doublings = std::min<uint32_t>(attempts > 0 ? attempts - 1 : 0, 16);
    return std::min(first_round * (int64_t{1} << doublings), left());
  }

  // The deadline on the injected time, through the core's schedule.
  void arm_watch() {
    const auto remaining = std::max(std::chrono::ceil<std::chrono::milliseconds>(deadline - core->time->now()), std::chrono::milliseconds(0));
    core->schedule(remaining, [self = shared_from_this()] {
      asio::post(self->strand, [self] {
        if (self->finished) return;
        if (self->core->time->now() >= self->deadline) return self->fail(self->attempt ? self->attempt->why() : std::string(), true);
        self->arm_watch();
      });
    });
  }

  void begin(uint64_t above) {
    if (finished) return;
    if (core->time->now() >= deadline) return fail(attempt ? attempt->why() : std::string(), true);
    ++generation;
    ++attempts;
    fetches_started.clear();
    const auto ballot = core->next_ballot(above);
    // The first try of a plain change whose names this node committed last: one round.
    if (!finishing && attempts == 1 && make_fast)
      if (auto fast = make_fast()) {
        attempt = std::make_unique<Attempt>(std::move(*fast));
        // A value-less change may decline before anything is sent.
        if (!attempt->accept()) return settle_or_retry();
        return send_accept(*attempt->accept());
      }
    attempt = std::make_unique<Attempt>(finishing ? Attempt::transfer(finishing->first, finishing->second, slot, ballot) : make(ballot));
    if (!attempt->prepare().to) attempt->own(may_be_taken());
    // No answer carries a value; the bases are fetched, from this node's own acceptor when it
    // holds them.
    attempt->value_less();
    outstanding = attempt->recipients().size();
    const auto request = encode(PrepareMessage{space, attempt->prepare(), core->fingerprint});
    for (const auto& node : attempt->recipients())
      core->send(node, net::message::agree_prepare, request, round(),
                 [self = shared_from_this(), at = generation, node](std::optional<net::Bytes> answer, std::string) {
                   asio::post(self->strand, [self, at, node, answer = std::move(answer)] { self->prepared(at, node, answer); });
                 });
  }

  void prepared(uint64_t at, const identity::NodeId& node, const std::optional<net::Bytes>& answer) {
    if (finished || at != generation || attempt->phase() != Attempt::Phase::preparing) return;
    --outstanding;
    std::optional<Accept> accept;
    if (answer) {
      try {
        // The earlier accepts as now answered: a late refusal may have cleared one since.
        if (!attempt->prepare().to) attempt->own(may_be_taken());
        accept = attempt->on_prepare(node, decode_prepare_answer(*answer));
      } catch (const net::DecodeError&) {
      }
    }
    if (accept) return send_accept(*accept);
    if (attempt->phase() == Attempt::Phase::fetching) return fetch_bases();
    // A value-less read whose promisers all held the base: committed with no accept.
    if (attempt->phase() == Attempt::Phase::committed) return committed();
    settle_or_retry();
  }

  // One value being fetched: its holders in the order tried, and what has come so far.
  struct Fetching {
    size_t id = 0;
    size_t name = 0;
    Name key;
    Ballot ballot;
    std::optional<Bytes> since;
    std::vector<identity::NodeId> holders;
    size_t holder = 0;
    Bytes value;
    std::optional<uint64_t> total;
    // Whether what has come is only what lies past `since`: every piece from one holder says
    // the same, and a fetch moving to another holder starts again.
    bool past = false;
  };

  // Every value the attempt wants and this run has not yet asked for, each from its holders:
  // this node's own acceptor first, which needs no message. A holder that has moved on,
  // refuses or is silent gives way to the next, from the same offset, since every holder of
  // the ballot and summary holds the same value (past a summary, from the beginning).
  void fetch_bases() {
    for (const auto& wanted : attempt->wanted()) {
      if (!fetches_started.insert(wanted.id).second) continue;
      auto fetching = std::make_shared<Fetching>();
      fetching->id = wanted.id;
      fetching->name = wanted.name;
      fetching->key = wanted.key;
      fetching->ballot = wanted.ballot;
      fetching->since = wanted.since;
      fetching->holders = wanted.holders;
      const auto own = std::find(fetching->holders.begin(), fetching->holders.end(), core->self);
      if (own != fetching->holders.end()) std::rotate(fetching->holders.begin(), own, own + 1);
      fetch_piece(fetching);
    }
  }

  void fetch_piece(const std::shared_ptr<Fetching>& fetching) {
    if (fetching->holder >= fetching->holders.size()) {
      attempt->unfetched("no acceptor holding a base's ballot gave its value");
      return settle_or_retry();
    }
    const auto& prepare = attempt->prepare();
    const auto request =
        encode(FetchMessage{space, prepare.set, slot, fetching->key, fetching->ballot, fetching->value.size(), core->fingerprint, fetching->since, prepare.to});
    core->send(fetching->holders[fetching->holder], net::message::agree_fetch, request, round(),
               [self = shared_from_this(), at = generation, fetching](std::optional<net::Bytes> answer, std::string) {
                 asio::post(self->strand, [self, at, fetching, answer = std::move(answer)] { self->fetched_piece(at, fetching, answer); });
               });
  }

  void fetched_piece(uint64_t at, const std::shared_ptr<Fetching>& fetching, const std::optional<net::Bytes>& answer) {
    if (finished || at != generation || attempt->phase() != Attempt::Phase::fetching) return;
    std::optional<FetchAnswer> piece;
    if (answer) {
      try {
        piece = decode_fetch_answer(*answer);
      } catch (const net::DecodeError&) {
      }
    }
    const bool usable = piece && !piece->refused && piece->held && piece->offset == fetching->value.size() &&
                        (!fetching->total || (*fetching->total == piece->total && fetching->past == piece->past)) &&
                        (!piece->piece.empty() || piece->total == piece->offset) && (!piece->past || fetching->since);
    if (!usable) {
      ++fetching->holder;
      // Past a summary, one holder may answer what lies past it and another the whole value:
      // the next starts from the beginning.
      if (fetching->since) {
        fetching->value.clear();
        fetching->total.reset();
        fetching->past = false;
      }
      return fetch_piece(fetching);
    }
    fetching->total = piece->total;
    fetching->past = piece->past;
    fetching->value.insert(fetching->value.end(), piece->piece.begin(), piece->piece.end());
    if (fetching->value.size() < *fetching->total) return fetch_piece(fetching);
    if (!attempt->prepare().to) attempt->own(may_be_taken());
    if (auto accept = attempt->fetched(fetching->id, std::move(fetching->value), fetching->past)) return send_accept(*accept);
    // The owner's reduction asked for more, or refused.
    if (attempt->phase() == Attempt::Phase::fetching) return fetch_bases();
    if (attempt->phase() == Attempt::Phase::refused) settle_or_retry();
  }

  void send_accept(Accept accept) {
    if (!accept.to) {
      // Remembered, so a later attempt that finds it newest commits it rather than changing it
      // again, and one that cannot tell never changes it twice.
      // A decline's identity accept is not: found by a retry, it would read as this change taken.
      if (!attempt->declined_change()) sent.push_back(Sent{accept.ballot, attempt->result(), generation, attempt->recipients().size(), {}, {}});
      // This node's next ballot, reserved by the acceptors that take this, for the fast path.
      accept.reserve = core->next_ballot(0);
      reserved = accept.reserve;
    }
    outstanding = attempt->recipients().size();
    // Each recipient's own form: the ballot only or a delta where it holds the base, else whole.
    // Every recipient sent the whole accept shares one encoding.
    std::optional<net::Bytes> whole;
    for (const auto& to : attempt->recipients()) {
      auto mine = attempt->accept_for(to, accept);
      if (!mine.deltas.empty() || !mine.held.empty()) {
        send_accept_to(to, encode(AcceptMessage{space, std::move(mine), core->fingerprint}));
        continue;
      }
      if (!whole) whole = encode(AcceptMessage{space, std::move(mine), core->fingerprint});
      send_accept_to(to, *whole);
    }
  }

  void send_accept_to(const identity::NodeId& to, net::Bytes request) {
    core->send(to, net::message::agree_accept, std::move(request), round(),
               [self = shared_from_this(), at = generation, to](std::optional<net::Bytes> replied, std::string) {
                 asio::post(self->strand, [self, at, to, replied = std::move(replied)] { self->accepted(at, to, replied); });
               });
  }

  void accepted(uint64_t at, const identity::NodeId& node, const std::optional<net::Bytes>& answer) {
    std::optional<AcceptAnswer> decoded;
    if (answer) try {
        decoded = decode_accept_answer(*answer);
      } catch (const net::DecodeError&) {
      }
    // Counted for whichever attempt sent it, a late answer to an earlier one included.
    tally(at, node, decoded);
    if (finished || at != generation || attempt->phase() != Attempt::Phase::accepting) return;
    --outstanding;
    // An acceptor that needs names whole is sent the accept again, those names whole, with the
    // reservation the first carried.
    if (decoded)
      if (auto again = attempt->on_accept(node, *decoded)) {
        if (!again->to) again->reserve = reserved;
        ++outstanding;
        return send_accept_to(node, encode(AcceptMessage{space, std::move(*again), core->fingerprint}));
      }
    if (attempt->phase() == Attempt::Phase::committed) return committed();
    settle_or_retry();
  }

  // A committed transfer is settled at both sets before anything relies on it; a finished
  // one gives way to the run's own attempt at once.
  void committed() {
    const auto& prepare = attempt->prepare();
    if (prepare.to) {
      const auto request = encode(SettleMessage{space, Settle{prepare.set, *prepare.to, slot, prepare.ballot}, core->fingerprint});
      for (const auto& node : attempt->recipients())
        core->send(node, net::message::agree_settle, request, left(), [](std::optional<net::Bytes>, std::string) {});
    }
    if (finishing) {
      finishing.reset();
      ++finished_transfers;
      return begin(0);
    }
    // A read committed with no accept reserved nothing.
    if (on_commit && reserved && !attempt->read_only()) on_commit(*attempt, *reserved);
    succeed();
  }

  // Refused, or every recipient heard from without enough: another ballot, a transfer to
  // finish, or the end.
  void settle_or_retry() {
    // The owner declined its value-less change: the end, at once.
    if (attempt->declined()) return fail(attempt->why(), false);
    // An earlier accept of a change that is not repeatable may be in the value found: the end,
    // its outcome unknown, rather than apply it twice.
    if (attempt->unknown()) return fail(attempt->why(), false);
    // The fast path missed: the full way at once, no backoff (Mimir's "one round, kept one").
    const bool missed = attempt->phase() == Attempt::Phase::refused || outstanding == 0;
    if (attempt->is_fast() && missed && !(attempt->phase() == Attempt::Phase::refused && attempt->serving() && !attempt->unfinished()))
      return begin(attempt->higher() ? attempt->higher()->counter : 0);
    if (attempt->phase() == Attempt::Phase::refused) {
      if (attempt->unfinished() && !finishing) {
        finishing = std::make_pair(*attempt->unfinished(), attempt->prepare().set);
        return retry(attempt->higher() ? attempt->higher()->counter : 0);
      }
      // Another set serves the slot: this one is wrong, whatever a retry would say.
      if (attempt->serving()) return fail(attempt->why(), false);
      return retry(attempt->higher() ? attempt->higher()->counter : 0);
    }
    // Every recipient answered or timed out, with neither enough promises nor enough refusals:
    // again, above any ballot a refusal named, or the next is refused for the same promise.
    if (outstanding == 0) retry(attempt->higher() ? attempt->higher()->counter : 0);
  }

  // Jittered and growing, so two proposers duelling on one name pull apart.
  void retry(uint64_t above) {
    const uint64_t ceiling = std::min<uint64_t>(50, uint64_t{1} << std::min<uint32_t>(attempts, 6));
    // Drawn without the standard library's distributions, which differ between libraries.
    const auto wait = std::chrono::milliseconds(1 + static_cast<int64_t>(random() % ceiling));
    const auto current = ++retries;
    core->schedule(wait, [self = shared_from_this(), above, current] {
      asio::post(self->strand, [self, above, current] {
        if (!self->finished && current == self->retries) self->begin(above);
      });
    });
  }

  Outcome evidence() const {
    Outcome out;
    out.attempts = attempts;
    out.finished = finished_transfers;
    if (!attempt) return out;
    out.ballot = attempt->prepare().ballot;
    out.accepted = attempt->accepted();
    out.refused = attempt->refused();
    out.need_whole = attempt->need_whole();
    for (const auto& node : attempt->recipients())
      if (std::find(out.accepted.begin(), out.accepted.end(), node) == out.accepted.end() &&
          std::find(out.refused.begin(), out.refused.end(), node) == out.refused.end())
        out.silent.push_back(node);
    return out;
  }

  void succeed() {
    finished = true;
    auto out = evidence();
    // A decline commits only its read: told as declined, never as committed.
    out.declined = attempt->declined_change();
    out.committed = !out.declined;
    if (out.declined) out.why = "declined";
    out.fast = attempt->is_fast();
    // A value-less change has no values to give.
    if (!attempt->is_deltas()) out.values = attempt->values();
    out.changed_at = attempt->changed_at();
    out.result = attempt->result();
    if (attempt->prepare().to) out.names = attempt->names();
    asio::post(reply, [done = std::move(done), out = std::move(out)] { done(out); });
    core->notify(space, slot, *attempt);
  }

  void fail(std::string why, bool timed_out) {
    if (finished) return;
    finished = true;
    auto out = evidence();
    out.serving = attempt ? attempt->serving() : std::nullopt;
    out.unknown = !may_be_taken().empty() || (attempt && attempt->unknown());
    out.why = timed_out ? "not committed within the deadline" + (why.empty() ? std::string() : ": " + why) : std::move(why);
    asio::post(reply, [done = std::move(done), out = std::move(out)] { done(out); });
  }

  static void start(const std::shared_ptr<Run>& run) {
    asio::post(run->strand, [run] {
      run->arm_watch();
      run->begin(0);
    });
  }
};

namespace {

// The default schedule: a timer on the executor, looked at again as the time source says,
// so a stepped source in a test moves it without a real wait.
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

Agreement::Agreement(asio::any_io_executor executor, identity::NodeId self, identity::NodeId epoch, Table table, Call call, Advertises advertises,
                     const contract::TimeSource* time, Schedule schedule, Publish publish, Adverts adverts)
    : _core(std::make_shared<Core>()) {
  if (table.slots == 0 || table.slots > max_slots) throw std::invalid_argument("a slot table holds 1 to 8192 slots");
  _core->executor = std::move(executor);
  _core->self = self;
  _core->epoch = epoch;
  _core->table = std::move(table);
  _core->fingerprint = table_fingerprint(_core->table.slots, _core->table.genesis);
  _core->call = std::move(call);
  _core->advertises = std::move(advertises);
  _core->publish = std::move(publish);
  _core->adverts = std::move(adverts);
  _core->time = time;
  _core->schedule = schedule ? std::move(schedule) : Schedule([executor = _core->executor, time](std::chrono::milliseconds after, std::function<void()> task) {
    after_on(executor, time, time->now() + after, std::move(task));
  });
}

Agreement::~Agreement() {
  // The core goes on while a change still retries: it lets go of every space, so what a space
  // or its store still holds of the core (Mimir's report on 0.9.2) holds nothing back. Each
  // queued request is refused while the owner can still carry the answer.
  std::map<std::string, std::shared_ptr<Space>> spaces;
  {
    contract::Lock lock(_core->mutex);
    spaces.swap(_core->spaces);
  }
  for (auto& [name, space] : spaces) space->close();
  // Then nothing the core does reaches the owner again: no answer, no advert, no call. Each
  // waits for one in flight, so none runs once this returns.
  {
    contract::WriteLock lock(_core->answering);
    _core->may_answer = false;
  }
  {
    contract::Lock lock(_core->publishing);
    _core->may_publish = false;
  }
  {
    contract::WriteLock lock(_core->lifetime);
    _core->closed = true;
  }
}

const Agreement::Table& Agreement::table() const noexcept { return _core->table; }

const identity::NodeId& Agreement::self() const noexcept { return _core->self; }

OperationId Agreement::operation_id() {
  const auto count = _core->operations.fetch_add(1, std::memory_order_relaxed) + 1;
  OperationId out;
  std::copy(_core->self.bytes.begin(), _core->self.bytes.end(), out.bytes.begin());
  std::copy(_core->epoch.bytes.begin(), _core->epoch.bytes.end(), out.bytes.begin() + 16);
  for (int i = 0; i < 8; ++i) out.bytes[static_cast<size_t>(39 - i)] = static_cast<uint8_t>(count >> (8 * i));
  return out;
}

void Agreement::serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store) {
  serve(std::move(space), std::move(capability), std::move(store), ServeOptions{});
}

std::optional<AntiEntropyStats> Agreement::anti_entropy(const std::string& space) const {
  const auto served = _core->find(space);
  if (!served || !served->entropy) return std::nullopt;
  return served->entropy->snapshot();
}

void Agreement::set_notice_inline(size_t bytes) {
  if (bytes > max_notice_inline) throw std::invalid_argument("agree.notice_inline is at most " + std::to_string(max_notice_inline) + " bytes");
  _core->notice_inline.store(bytes, std::memory_order_relaxed);
}

void Agreement::serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store, ServeOptions options) {
  if (space.empty() || space.size() > max_space) throw std::invalid_argument("a space is named in 1 to 255 bytes");
  if (!store) throw std::invalid_argument("a served space needs its store");
  auto served = std::make_shared<Space>();
  served->name = space;
  served->capability = std::move(capability);
  served->store = store;
  served->executor = _core->executor;
  served->options = std::move(options);
  const bool notices = static_cast<bool>(served->options.on_committed);
  if (served->options.anti_entropy.count() < 0) throw std::invalid_argument("anti-entropy's interval is not negative");
  if (served->options.anti_entropy.count() > 0 && !notices) throw std::invalid_argument("anti-entropy repairs what notices tell: it needs on_committed");
  const auto interval = served->options.anti_entropy;
  if (interval.count() > 0) served->entropy = std::make_shared<Entropy>(_core->table.slots);
  {
    contract::Lock lock(_core->mutex);
    if (!_core->spaces.emplace(space, std::move(served)).second) throw std::invalid_argument("the space " + space + " is already served");
  }
  if (notices) _core->advertise_notices(space, true);
  if (interval.count() > 0) start_repair(_core, space, interval);
  // The slot advert from what the store already holds.
  store->records([weak = std::weak_ptr<Core>(_core), space](std::vector<std::pair<Slot, SlotState>> records) {
    const auto core = weak.lock();
    if (!core) return;
    for (const auto& [slot, record] : records)
      if (slot < core->table.slots) core->note(space, slot, record);
  });
}

void Agreement::unserve(const std::string& space) {
  std::shared_ptr<Space> served;
  {
    contract::Lock lock(_core->mutex);
    const auto found = _core->spaces.find(space);
    if (found != _core->spaces.end()) {
      served = std::move(found->second);
      _core->spaces.erase(found);
    }
  }
  if (served) served->close();
  _core->withdraw(space);
  if (served && served->options.on_committed) _core->advertise_notices(space, false);
}

std::vector<identity::NodeId> Agreement::hint(const std::string& space, Slot slot) const {
  std::vector<identity::NodeId> out;
  if (!_core->adverts || slot >= _core->table.slots) return out;
  for (const auto& [node, bitmap] : _core->adverts(slot_advert(space)))
    if (slot / 8 < bitmap.size() && ((bitmap[slot / 8] >> (slot % 8)) & 1u)) out.push_back(node);
  std::sort(out.begin(), out.end());
  return out;
}

namespace {

void check_slot(Slot slot, const Agreement::Table& table) {
  if (slot >= table.slots) throw std::invalid_argument("slot " + std::to_string(slot) + " is past this cluster's table of " + std::to_string(table.slots));
}

}  // namespace

void Agreement::change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change,
                       Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  if (names.size() > 1) throw std::invalid_argument("a change names one register until the atomic commit (plan item 7); a read may name several");
  any_change(std::move(space), slot, std::move(names), std::move(replicas), version, std::move(change), std::move(reduce), deadline, std::move(executor),
             std::move(done));
}

void Agreement::any_change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change,
                           Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  any_change_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, std::move(change), std::move(reduce), deadline,
                std::move(executor), std::move(done));
}

void Agreement::any_change_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                              uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                              std::function<void(Outcome)> done) {
  check_slot(slot, core->table);
  const auto set = ReplicaSet::of(std::move(replicas), version);
  const auto key = Core::last_key(space, slot, set, names);
  // An owner's reduction sees what changed outside agreement only in a prepare's answers, so a
  // change with one never takes the fast path (Mimir's merge writes).
  const bool may_be_fast = !reduce;
  auto make = [set, slot, names, change, reduce = std::move(reduce), genesis = core->table.genesis](Ballot ballot) {
    return Attempt(set, slot, ballot, names, change, reduce, genesis);
  };
  auto run = std::make_shared<Run>(core, std::move(space), slot, std::move(make), core->time->now() + deadline, std::move(executor), std::move(done));
  if (may_be_fast) {
    run->make_fast = [core, key, set, slot, names, change]() -> std::optional<Attempt> {
      auto last = core->take_last(key);
      if (!last) return std::nullopt;
      return Attempt::fast(set, slot, last->reserved, names, change, last->ballot, last->values, last->changed_at, last->ancestry);
    };
    run->on_commit = [core, key](const Attempt& committed, const Ballot& reserved) {
      core->keep_last(key, Core::Last{committed.prepare().ballot,
                                      reserved,
                                      committed.values(),
                                      committed.changed_at(),
                                      {},
                                      false,
                                      committed.accept() ? committed.accept()->ancestry : std::vector<std::vector<Ballot>>{}});
    };
  }
  Run::start(run);
}

void Agreement::change_deltas(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                              DeltaChange change, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  check_slot(slot, _core->table);
  if (!change) throw std::invalid_argument("a value-less change needs its change");
  if (names.size() > 1) throw std::invalid_argument("a change names one register until the atomic commit (plan item 7)");
  const auto set = ReplicaSet::of(std::move(replicas), version);
  // A key of its own: a whole-value change's cache holds values, this one's summaries.
  const auto key = "deltas/" + Core::last_key(space, slot, set, names);
  auto make = [set, slot, names, change, genesis = _core->table.genesis, self = _core->self](Ballot ballot) {
    return Attempt::deltas(set, slot, ballot, names, change, genesis, self);
  };
  auto run = std::make_shared<Run>(_core, std::move(space), slot, std::move(make), _core->time->now() + deadline, std::move(executor), std::move(done));
  run->make_fast = [core = _core, key, set, slot, names, change]() -> std::optional<Attempt> {
    auto last = core->take_last(key);
    if (!last) return std::nullopt;
    return Attempt::fast_deltas(set, slot, last->reserved, names, change, last->ballot, last->summaries, last->changed_at, last->local, core->self,
                                last->ancestry);
  };
  run->on_commit = [core = _core, key](const Attempt& committed, const Ballot& reserved) {
    // Only where every name's summary after the commit is known: a name without one takes no
    // fast path, so neither does the change.
    std::vector<Bytes> summaries;
    for (const auto& summary : committed.summaries()) {
      if (!summary) return;
      summaries.push_back(*summary);
    }
    const auto& took = committed.accepted();
    const bool local = std::find(took.begin(), took.end(), core->self) != took.end();
    core->keep_last(key, Core::Last{committed.prepare().ballot,
                                    reserved,
                                    {},
                                    committed.changed_at(),
                                    std::move(summaries),
                                    local,
                                    committed.accept() ? committed.accept()->ancestry : std::vector<std::vector<Ballot>>{}});
  };
  Run::start(run);
}

void Agreement::read(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Reduce reduce,
                     std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  // An identity change is repeatable: run again on any value, it changes nothing. Half taken, it
  // changes nothing either, so a read may name several registers.
  any_change_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, identity_change(), std::move(reduce), deadline,
                std::move(executor), std::move(done));
}

Change Agreement::identity_change() {
  return [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.begin(), current.end()), {}, {}, true}; };
}

void Agreement::transfer(std::string space, Slot slot, std::vector<identity::NodeId> from, uint64_t from_version, std::vector<identity::NodeId> to,
                         uint64_t to_version, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  check_slot(slot, _core->table);
  if (!(to_version > from_version)) throw std::invalid_argument("a transfer's new set has a version above the old one's");
  auto make = [old_set = ReplicaSet::of(std::move(from), from_version), new_set = ReplicaSet::of(std::move(to), to_version), slot](Ballot ballot) {
    return Attempt::transfer(old_set, new_set, slot, ballot);
  };
  Run::start(std::make_shared<Run>(_core, std::move(space), slot, std::move(make), _core->time->now() + deadline, std::move(executor), std::move(done)));
}

void Agreement::found(std::string space, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  struct Founding {
    std::mutex mutex;
    uint32_t next = 0;
    uint32_t left = 0;
    Outcome out;
    std::function<void(Outcome)> done;
  };
  const auto& table = _core->table;
  if (table.genesis.nodes.empty()) {
    Outcome out;
    out.why = "this node has no genesis set";
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
    return;
  }
  auto founding = std::make_shared<Founding>();
  founding->left = table.slots;
  founding->out.committed = true;
  founding->done = std::move(done);
  // One deadline for the whole founding (the maintainer, 2026-11-23): every slot's round ends by
  // it, and a slot not begun when it passes is not tried.
  const auto until = _core->time->now() + deadline;
  // A window of slots at a time, so a table of 8192 is not 8192 rounds in flight.
  constexpr uint32_t window = 16;
  auto step = std::make_shared<std::function<void()>>();
  *step = [core = _core, founding, step = std::weak_ptr(step), space, until, executor, slots = table.slots, genesis = table.genesis]() {
    Slot slot = 0;
    for (;;) {
      {
        std::lock_guard lock(founding->mutex);
        if (founding->next == slots) return;
        slot = founding->next++;
        if (core->time->now() < until) break;
        // Past the deadline: this slot is not tried, and is the first failure if none came yet.
        if (founding->out.committed) {
          founding->out.committed = false;
          founding->out.why = "slot " + std::to_string(slot) + ": the founding's deadline passed before it was tried";
        }
        if (--founding->left != 0) continue;
      }
      return founding->done(std::move(founding->out));
    }
    const auto self = step.lock();
    auto make = [genesis, slot](Ballot ballot) {
      return Attempt(genesis, slot, ballot, {}, [](std::span<const std::optional<Bytes>>) { return Changed{}; }, {}, genesis);
    };
    Run::start(std::make_shared<Run>(core, space, slot, std::move(make), until, executor, [founding, self, slot](Outcome outcome) {
      bool last = false;
      {
        std::lock_guard lock(founding->mutex);
        founding->out.attempts += outcome.attempts;
        if (!outcome.committed && founding->out.committed) {
          founding->out.committed = false;
          founding->out.why = "slot " + std::to_string(slot) + ": " + outcome.why;
          founding->out.serving = outcome.serving;
        }
        last = --founding->left == 0;
      }
      if (last) return founding->done(std::move(founding->out));
      if (self) (*self)();
    }));
  };
  // Kept alive by the steps in flight, which hold it strongly while they run.
  for (uint32_t i = 0; i < std::min(window, table.slots); ++i) {
    auto held = step;
    asio::post(executor, [held] { (*held)(); });
  }
}

namespace {

// Sends one request to every node and collects each answer (none for a node that did not
// answer), told once all are in.
void fan_out(const std::function<void(const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds,
                                      std::function<void(std::optional<net::Bytes>, std::string)>)>& send,
             const std::vector<identity::NodeId>& nodes, net::MessageType type, const net::Bytes& payload, std::chrono::milliseconds deadline,
             asio::any_io_executor executor, std::function<void(std::vector<std::optional<net::Bytes>>)> done) {
  struct Gathered {
    std::mutex mutex;
    std::vector<std::optional<net::Bytes>> answers;
    size_t left;
  };
  auto gathered = std::make_shared<Gathered>();
  gathered->answers.resize(nodes.size());
  gathered->left = nodes.size();
  auto shared = std::make_shared<std::function<void(std::vector<std::optional<net::Bytes>>)>>(std::move(done));
  for (size_t i = 0; i < nodes.size(); ++i)
    send(nodes[i], type, payload, deadline, [gathered, shared, executor, i](std::optional<net::Bytes> answer, std::string) {
      bool last = false;
      {
        std::lock_guard lock(gathered->mutex);
        gathered->answers[i] = std::move(answer);
        last = --gathered->left == 0;
      }
      if (last) asio::post(executor, [gathered, shared] { (*shared)(std::move(gathered->answers)); });
    });
}

}  // namespace

void Agreement::forget(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                       std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  if (names.size() > 1) throw std::invalid_argument("forget() names one register until the atomic commit (plan item 7)");
  const auto set = ReplicaSet::of(replicas, version);
  auto core = _core;
  const auto send = [core](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds within, Reply reply) {
    core->send(to, type, std::move(payload), within, std::move(reply));
  };
  change(
      space, slot, names, replicas, version,
      // A tombstone is repeatable: written again, it is the same tombstone.
      [](std::span<const std::optional<Bytes>> current) { return Changed{std::vector<std::optional<Bytes>>(current.size()), {}, {}, true}; }, {}, deadline,
      executor,
      [space, slot, names, set, send, deadline, executor, fingerprint = core->fingerprint, done = std::move(done)](Outcome tombstone) mutable {
        if (!tombstone.committed) return done(std::move(tombstone));
        // Every replica must hold the tombstone before any forgets it: sent again, the same
        // accept, to all.
        const Accept again{set,          std::nullopt, slot, tombstone.ballot, names, std::vector<std::optional<Bytes>>(names.size()), tombstone.changed_at,
                           std::nullopt, std::nullopt};
        fan_out(send, set.nodes, net::message::agree_accept, encode(AcceptMessage{space, again, fingerprint}), deadline, executor,
                [space, slot, names, set, send, deadline, executor, fingerprint, done = std::move(done),
                 tombstone](std::vector<std::optional<net::Bytes>> answers) mutable {
                  for (const auto& answer : answers) {
                    bool held = false;
                    if (answer) try {
                        held = !decode_accept_answer(*answer).refused;
                      } catch (const net::DecodeError&) {
                      }
                    if (!held) {
                      tombstone.why = "the tombstone is committed but not every replica holds it; it stays, and reads as absent";
                      return done(std::move(tombstone));
                    }
                  }
                  fan_out(send, set.nodes, net::message::agree_purge, encode(PurgeMessage{space, Purge{set, slot, tombstone.ballot, names}, fingerprint}),
                          deadline, executor, [done = std::move(done), tombstone](std::vector<std::optional<net::Bytes>> purged) mutable {
                            tombstone.forgotten = std::all_of(purged.begin(), purged.end(), [](const std::optional<net::Bytes>& answer) {
                              try {
                                return answer && !decode_accept_answer(*answer).refused;
                              } catch (const net::DecodeError&) {
                                return false;
                              }
                            });
                            if (!tombstone.forgotten) tombstone.why = "some replicas did not purge; the tombstone stays there, and reads as absent";
                            done(std::move(tombstone));
                          });
                });
      });
}

void Agreement::catch_up(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                         std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  catch_up_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, deadline, std::move(executor), std::move(done));
}

void Agreement::catch_up_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                            uint64_t version, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  const auto set = ReplicaSet::of(replicas, version);
  // This node's store refuses to vote while catching up, so the read commits on a majority
  // of the others; what committed is installed here at its ballot, and the slot recorded as
  // served by the set, which the committed read proves.
  any_change_on(core, space, slot, names, replicas, version, identity_change(), {}, deadline, executor,
                [core, space, slot, names, set, done = std::move(done)](Outcome outcome) mutable {
                  const auto served = core->find(space);
                  if (!outcome.committed || !served) return done(std::move(outcome));
                  // The owner gone (a node stopped, its store kept for the next start): nothing is installed,
                  // so a catch-up begun before a restart never writes over the state after it (the simulator,
                  // 2026-11-17).
                  {
                    contract::ReadLock lock(core->lifetime);
                    if (core->closed) {
                      outcome.committed = false;
                      outcome.why = "the node stopped before what was caught up could be installed";
                      return done(std::move(outcome));
                    }
                  }
                  // Every state is replaced whole, so none is loaded with its value.
                  served->store->load(
                      slot, names, false, false, [core, space, served, slot, set, outcome = std::move(outcome), done = std::move(done)](Held held) mutable {
                        // The read's ballot is above every promise at a majority of the others, not this node's
                        // own: a store that kept its promises across the restart (one that syncs later) may hold a
                        // higher one, which is kept, never lowered (the simulator, 2026-11-17).
                        for (size_t i = 0; i < held.states.size() && i < outcome.values.size(); ++i)
                          held.states[i] = AcceptorState{std::max(held.states[i].promised, outcome.ballot),
                                                         outcome.ballot,
                                                         outcome.values[i],
                                                         outcome.changed_at[i],
                                                         {},
                                                         outcome.values[i].has_value()};
                        held.slot.served = set;
                        held.slot.pending_from.reset();
                        // The floor a purge leaves went with the lost state, and a purged name leaves nothing to
                        // catch up: the read's ballot is above the floor at a majority of the others, so a stale
                        // accept for a forgotten name is refused here as it is there (the review of 2026-11-17).
                        held.floor = std::max(held.floor, outcome.ballot);
                        served->store->keep(
                            slot, held,
                            [core, space, slot, record = held.slot, done = std::move(done), outcome = std::move(outcome)](AcceptorStore::Kept kept) mutable {
                              if (kept.kept) core->note(space, slot, record);
                              if (!kept.kept) {
                                outcome.committed = false;
                                outcome.why = "the store could not keep what was caught up";
                              }
                              done(std::move(outcome));
                            });
                      });
                });
}

namespace {

// One slot paged whole from a ready replica: its record as that replica holds it, and every name
// with the ballot that last altered it and whether it holds a value. Never a whole slot in one
// message. A replica that fails, refuses or is silent for a second is left for the next, from the
// first name; a slot that moves while paged is paged again. Holds itself through each step.
struct SlotPage {
  std::optional<ReplicaSet> record;
  std::vector<Name> names;
  std::vector<Ballot> changed_at;
  std::vector<uint8_t> has_value;
};

template <class Core>
struct SlotPager : std::enable_shared_from_this<SlotPager<Core>> {
  static constexpr std::chrono::milliseconds page_wait{1000};

  std::shared_ptr<Core> core;
  std::string space;
  Slot slot = 0;
  contract::TimePoint until;
  asio::any_io_executor executor;
  // The page, or why there is none; "nobody" when no other node could be asked (a cluster of one).
  std::function<void(std::optional<SlotPage>, std::string)> done;
  std::vector<identity::NodeId> peers;
  size_t peer = 0;
  std::optional<Name> after;
  SlotPage page;

  static void run(std::shared_ptr<Core> core, std::string space, Slot slot, contract::TimePoint until, asio::any_io_executor executor,
                  std::function<void(std::optional<SlotPage>, std::string)> done) {
    auto pager = std::make_shared<SlotPager>();
    pager->core = std::move(core);
    pager->space = std::move(space);
    pager->slot = slot;
    pager->until = until;
    pager->executor = std::move(executor);
    pager->done = std::move(done);
    // Where to look first: the nodes whose advert says they serve the slot, then the genesis set.
    if (pager->core->adverts)
      for (const auto& [node, bitmap] : pager->core->adverts(Agreement::slot_advert(pager->space)))
        if (slot / 8 < bitmap.size() && ((bitmap[slot / 8] >> (slot % 8)) & 1u)) pager->peers.push_back(node);
    for (const auto& node : pager->core->table.genesis.nodes)
      if (std::find(pager->peers.begin(), pager->peers.end(), node) == pager->peers.end()) pager->peers.push_back(node);
    std::erase(pager->peers, pager->core->self);
    if (pager->peers.empty()) return pager->done(std::nullopt, "nobody");
    pager->restart();
  }

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  void restart() {
    after.reset();
    page = {};
    ask();
  }

  void ask() {
    const auto remaining = left();
    if (remaining.count() == 0) return done(std::nullopt, "slot " + std::to_string(slot) + " was not paged within the deadline");
    if (peer >= peers.size()) return done(std::nullopt, "slot " + std::to_string(slot) + ": no replica answered for its names");
    NamesMessage request{space, slot, core->fingerprint, after, max_names_page};
    core->send(peers[peer], net::message::agree_names, encode(request), std::min(remaining, page_wait),
               [self = this->shared_from_this()](std::optional<net::Bytes> reply, std::string) {
                 asio::post(self->executor, [self, reply = std::move(reply)]() mutable { self->paged(std::move(reply)); });
               });
  }

  void paged(std::optional<net::Bytes> reply) {
    std::optional<NamesAnswer> answer;
    if (reply) {
      try {
        answer = decode_names_answer(*reply);
      } catch (const net::DecodeError&) {
      }
    }
    // No answer, a refusal (catching up itself), or nonsense: the next replica, from the start.
    if (!answer || answer->refused) {
      ++peer;
      return restart();
    }
    if (!after) {
      page.record = answer->served;
    } else if (answer->served != page.record) {
      // The slot moved while it was paged: its record again, from the first name.
      return restart();
    }
    page.names.insert(page.names.end(), answer->names.begin(), answer->names.end());
    page.changed_at.insert(page.changed_at.end(), answer->changed_at.begin(), answer->changed_at.end());
    page.has_value.insert(page.has_value.end(), answer->has_value.begin(), answer->has_value.end());
    if (answer->more && !answer->names.empty()) {
      after = answer->names.back();
      return ask();
    }
    done(std::move(page), {});
  }
};

}  // namespace

// One recovery: slot by slot, its record and names paged from a ready replica, then caught up in
// batches. Holds itself through each step's completion, and reaches only the core, never the
// Agreement: an Agreement going away closes the core, and every call after says so.
struct Agreement::Recovery : std::enable_shared_from_this<Recovery> {
  // Names caught up in one catch_up: one strict read's worth.
  static constexpr size_t batch = 256;

  std::shared_ptr<Core> core;
  std::string space;
  contract::TimePoint until;
  asio::any_io_executor executor;
  Recovered on_register;
  std::function<void(Outcome)> done;
  Slot slot = 0;
  std::optional<ReplicaSet> record;
  std::vector<Name> names;
  size_t at = 0;
  Entropy::Digest digest{};
  Outcome out;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  void begin_slot() {
    if (slot >= core->table.slots) return finish({});
    SlotPager<Core>::run(core, space, slot, until, executor, [self = shared_from_this()](std::optional<SlotPage> page, std::string why) {
      // No other node to learn from (a cluster of one): nothing to catch up.
      if (!page && why == "nobody") return self->next_slot();
      if (!page) return self->finish("slot " + std::to_string(self->slot) + " was not caught up: " + why);
      // Not this node's slot: nothing of it to catch up here.
      if (!page->record || !page->record->contains(self->core->self)) return self->next_slot();
      self->record = page->record;
      self->names = std::move(page->names);
      self->at = 0;
      self->digest = {};
      self->catch_batch();
    });
  }

  void next_slot() {
    ++slot;
    asio::post(executor, [self = shared_from_this()] { self->begin_slot(); });
  }

  void catch_batch() {
    if (at >= names.size()) {
      // What was handed over is what this node now knows of the slot.
      if (const auto served = core->find(space); served && served->entropy) served->entropy->set(slot, digest);
      return next_slot();
    }
    const auto remaining = left();
    if (remaining.count() == 0) return finish("slot " + std::to_string(slot) + " was not caught up within the deadline");
    const auto count = std::min(batch, names.size() - at);
    std::vector<Name> some(names.begin() + static_cast<std::ptrdiff_t>(at), names.begin() + static_cast<std::ptrdiff_t>(at + count));
    Agreement::catch_up_on(core, space, slot, some, record->nodes, record->version, remaining, executor,
                           [self = shared_from_this(), some](Outcome caught) { self->caught(some, std::move(caught)); });
  }

  void caught(const std::vector<Name>& some, Outcome caught) {
    out.attempts += caught.attempts;
    if (!caught.committed) return finish("slot " + std::to_string(slot) + " was not caught up: " + caught.why);
    for (size_t i = 0; i < some.size() && i < caught.values.size() && i < caught.changed_at.size(); ++i) {
      const auto version = version_of(caught.changed_at[i]);
      if (caught.values[i]) Entropy::fold(digest, Entropy::hash(some[i], version));
      on_register(slot, some[i], caught.values[i], version);
    }
    at += some.size();
    catch_batch();
  }

  void finish(std::string why) {
    out.committed = why.empty();
    out.why = std::move(why);
    if (out.committed)
      if (const auto served = core->find(space)) served->store->caught_up();
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }
};

// Anti-entropy for one space: one slot per tick, every slot once per interval. A slot this node
// serves is paged from a replica, its digest compared with what notices told this node, and on a
// mismatch two rounds running (or nothing known yet) its names are read strictly and each delivered
// as a repair notice. Ends when the space is unserved or the Agreement goes.
struct Agreement::Repair : std::enable_shared_from_this<Repair> {
  static constexpr size_t batch = 256;

  std::weak_ptr<Core> weak;
  std::string space;
  std::chrono::milliseconds interval{0};
  Slot slot = 0;

  std::chrono::milliseconds tick() const {
    const auto core = weak.lock();
    const auto slots = core ? core->table.slots : 1u;
    return std::max(std::chrono::milliseconds(1), interval / static_cast<int64_t>(slots));
  }

  void schedule() {
    const auto core = weak.lock();
    if (!core) return;
    core->schedule(tick(), [self = shared_from_this()] { self->round(); });
  }

  void round() {
    const auto core = weak.lock();
    if (!core) return;
    {
      contract::ReadLock lock(core->lifetime);
      if (core->closed) return;
    }
    const auto served = core->find(space);
    if (!served || !served->entropy) return;
    const auto at = slot;
    slot = (slot + 1) % core->table.slots;
    // This node's own acceptor first: one still catching up compares nothing.
    if (!served->store->ready()) return schedule();
    SlotPager<Core>::run(core, space, at, core->time->now() + interval, served->executor,
                         [self = shared_from_this(), core, served, at](std::optional<SlotPage> page, std::string) {
                           if (!page || !page->record || !page->record->contains(core->self)) return self->schedule();
                           Entropy::Digest theirs{};
                           for (size_t i = 0; i < page->names.size(); ++i)
                             if (page->has_value[i]) Entropy::fold(theirs, Entropy::hash(page->names[i], version_of(page->changed_at[i])));
                           if (!served->entropy->compare(at, theirs)) return self->schedule();
                           self->repair(core, served, at, *page->record, std::move(page->names), 0, Entropy::Digest{});
                         });
  }

  void repair(const std::shared_ptr<Core>& core, const std::shared_ptr<Space>& served, Slot at, ReplicaSet record, std::vector<Name> names, size_t from,
              Entropy::Digest digest) {
    if (from >= names.size()) {
      served->entropy->set(at, digest);
      served->entropy->repaired(names.size());
      return schedule();
    }
    const auto count = std::min(batch, names.size() - from);
    std::vector<Name> some(names.begin() + static_cast<std::ptrdiff_t>(from), names.begin() + static_cast<std::ptrdiff_t>(from + count));
    Agreement::any_change_on(core, space, at, some, record.nodes, record.version, Agreement::identity_change(), {}, interval, served->executor,
                             [self = shared_from_this(), core, served, at, record, names = std::move(names), from, digest, some](Outcome read) mutable {
                               // Not read now: tried again on a later round.
                               if (!read.committed) return self->schedule();
                               const auto bound = core->notice_inline.load(std::memory_order_relaxed);
                               for (size_t i = 0; i < some.size() && i < read.values.size() && i < read.changed_at.size(); ++i) {
                                 Notice notice;
                                 notice.space = self->space;
                                 notice.slot = at;
                                 notice.name = some[i];
                                 notice.version = version_of(read.changed_at[i]);
                                 notice.deleted = !read.values[i];
                                 if (read.values[i] && read.values[i]->size() <= bound) notice.value = read.values[i];
                                 notice.repair = true;
                                 if (read.values[i]) Entropy::fold(digest, Entropy::hash(some[i], notice.version));
                                 const auto where = served->options.executor ? served->options.executor : served->executor;
                                 asio::post(where,
                                            [handler = served->options.on_committed, notice = std::move(notice)]() mutable { handler(std::move(notice)); });
                               }
                               self->repair(core, served, at, record, std::move(names), from + some.size(), digest);
                             });
  }
};

// One transaction (atomic commit's first slice): lock every part, run the function once, decide by
// one change of the record, answer, then resolve. Holds itself through each step, and reaches
// only the core.
struct Agreement::Transacting : std::enable_shared_from_this<Transacting> {
  using Values = std::vector<std::vector<std::optional<Bytes>>>;

  std::shared_ptr<Core> core;
  std::string space;
  std::vector<TxnPart> parts;
  std::function<uint64_t()> now;
  uint64_t lifetime = 0;
  std::function<TxnChanged(const Values&)> fn;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(TxnOutcome)> done;
  std::function<void(std::string)> resolved;
  TxnId id;
  Name record;
  Values current;
  size_t locked = 0;
  size_t answered = 0;
  bool failing = false;
  TxnOutcome out;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  void tell(TxnOutcome outcome) {
    if (!done) return;
    asio::post(executor, [done = std::move(done), outcome = std::move(outcome)] { done(outcome); });
    done = nullptr;
  }

  // Refused before anything is written.
  void refuse(std::optional<size_t> part, std::string why) {
    out.refused_part = part;
    out.why = std::move(why);
    tell(out);
    if (resolved) asio::post(executor, [resolved = std::move(resolved)] { resolved({}); });
  }

  void start() {
    out.id = id;
    current.assign(parts.size(), {});
    for (size_t i = 0; i < parts.size(); ++i) {
      const auto& part = parts[i];
      if (part.slot >= core->table.slots) return refuse(i, "part " + std::to_string(i) + "'s slot is past this cluster's table");
      if (part.names.empty()) return refuse(i, "part " + std::to_string(i) + " names no register");
      for (const auto& name : part.names)
        if (is_reserved(name)) return refuse(i, "part " + std::to_string(i) + " names a register under the reserved prefix");
      if (std::find(part.replicas.begin(), part.replicas.end(), core->self) == part.replicas.end())
        return refuse(i, "part " + std::to_string(i) + "'s set does not include this node, which alone may lock it (forwarding is item 3's)");
      for (size_t j = 0; j < i; ++j)
        if (parts[j].slot == part.slot) return refuse(i, "parts " + std::to_string(j) + " and " + std::to_string(i) + " are one slot: one part per slot");
    }
    for (size_t i = 0; i < parts.size(); ++i) lock(i);
  }

  // Lays this transaction's intent on each of the part's names, and on the first part the record,
  // pending. Repeatable: an intent of its own is laid again as it is.
  void lock(size_t i) {
    auto names = parts[i].names;
    const bool carries_record = i == 0;
    if (carries_record) names.push_back(record);
    const auto record_slot = parts[0].slot;
    TxnRecord pending;
    pending.expiry_stamp = id.stamp() + lifetime;
    Change change = [id = id, record_slot, carries_record, pending](std::span<const std::optional<Bytes>> values) {
      Changed made;
      made.repeatable = true;
      const auto count = values.size() - (carries_record ? 1 : 0);
      for (size_t n = 0; n < count; ++n) {
        if (values[n]) {
          if (const auto held = decode_intent(*values[n])) {
            // Another transaction's: this one gives way (older wins comes with finishing).
            if (held->id != id) {
              made.decline = true;
              return made;
            }
            made.values.push_back(values[n]);
            continue;
          }
        }
        made.values.push_back(encode_intent(Intent{id, record_slot, values[n]}));
      }
      if (carries_record) {
        if (values.back() && decode_record(*values.back()).state != TxnState::pending) {
          made.decline = true;
          return made;
        }
        made.values.push_back(values.back() ? values.back() : std::optional<Bytes>(encode_record(pending)));
      }
      return made;
    };
    const auto& part = parts[i];
    Agreement::any_change_on(core, space, part.slot, names, part.replicas, part.version, change, {}, left(), executor,
                             [self = shared_from_this(), i, carries_record](Outcome result) { self->locked_part(i, carries_record, std::move(result)); });
  }

  void locked_part(size_t i, bool carries_record, Outcome result) {
    ++answered;
    if (result.committed) {
      ++locked;
      const auto count = result.values.size() - (carries_record ? 1 : 0);
      for (size_t n = 0; n < count; ++n) {
        const auto held = result.values[n] ? decode_intent(*result.values[n]) : std::nullopt;
        current[i].push_back(held ? held->kept : std::nullopt);
      }
    } else if (!failing) {
      failing = true;
      out.refused_part = i;
      out.why = result.declined ? "part " + std::to_string(i) + " holds a name another transaction has locked"
                                : "part " + std::to_string(i) + " was not locked: " + result.why;
    }
    if (answered < parts.size()) return;
    if (failing) return decide(false);
    const auto made = fn(current);
    if (made.decline) {
      out.declined = true;
      out.why = "declined";
      return decide(false);
    }
    if (made.values.size() != parts.size()) throw std::logic_error("a transaction's function returned a different count of parts");
    for (size_t p = 0; p < parts.size(); ++p)
      if (made.values[p].size() != parts[p].names.size()) throw std::logic_error("a transaction's function returned a different count of names");
    out.values = made.values;
    out.result = made.result;
    decide(true);
  }

  // The record from pending to committed (with every new value) or to aborted: the one decision.
  void decide(bool commit) {
    TxnRecord decided;
    decided.state = commit ? TxnState::committed : TxnState::aborted;
    decided.expiry_stamp = id.stamp() + lifetime;
    decided.commit_stamp = commit ? now() : 0;
    if (commit)
      for (size_t p = 0; p < parts.size(); ++p) {
        decided.names.push_back(parts[p].names);
        decided.values.push_back(out.values[p]);
      }
    Change change = [decided](std::span<const std::optional<Bytes>> values) {
      Changed made;
      made.repeatable = true;
      // Decided already (by another that found it expired, or a retry of this): as it stands.
      if (values[0] && decode_record(*values[0]).state != TxnState::pending) {
        made.values = {values[0]};
        return made;
      }
      made.values = {encode_record(decided)};
      return made;
    };
    const auto& first = parts[0];
    Agreement::any_change_on(core, space, first.slot, {record}, first.replicas, first.version, change, {}, left(), executor,
                             [self = shared_from_this(), commit](Outcome decided_out) { self->decided(commit, std::move(decided_out)); });
  }

  void decided(bool commit, Outcome result) {
    if (!result.committed) {
      out.committed = false;
      out.unknown = commit;
      out.why = (out.why.empty() ? std::string() : out.why + "; ") + "the record was not decided: " + result.why;
      tell(out);
      if (resolved) asio::post(executor, [resolved = std::move(resolved), why = out.why] { resolved(why); });
      return;
    }
    const auto record_state = result.values[0] ? decode_record(*result.values[0]) : TxnRecord{};
    const bool committed = record_state.state == TxnState::committed;
    if (commit && !committed) {
      out.why = "aborted by another before it was decided";
      out.values.clear();
      out.result.clear();
    }
    out.committed = committed;
    out.commit_stamp = record_state.commit_stamp;
    tell(out);
    resolve(committed, record_state);
  }

  // Each intent of this transaction to its new value (committed) or its kept one (aborted); then
  // the record cleared. After the answer.
  size_t resolving = 0;
  std::string unresolved;
  void resolve(bool committed, const TxnRecord& decided) {
    resolving = parts.size();
    for (size_t p = 0; p < parts.size(); ++p) {
      const auto values = committed && p < decided.values.size() ? decided.values[p] : std::vector<std::optional<Bytes>>{};
      Change change = [id = id, committed, values](std::span<const std::optional<Bytes>> current_values) {
        Changed made;
        made.repeatable = true;
        for (size_t n = 0; n < current_values.size(); ++n) {
          const auto held = current_values[n] ? decode_intent(*current_values[n]) : std::nullopt;
          if (!held || held->id != id)
            made.values.push_back(current_values[n]);
          else
            made.values.push_back(committed && n < values.size() ? values[n] : held->kept);
        }
        return made;
      };
      const auto& part = parts[p];
      Agreement::any_change_on(core, space, part.slot, part.names, part.replicas, part.version, change, {}, left(), executor,
                               [self = shared_from_this(), p](Outcome result) { self->resolved_part(p, std::move(result)); });
    }
  }

  void resolved_part(size_t p, Outcome result) {
    if (!result.committed && unresolved.empty()) unresolved = "part " + std::to_string(p) + " was not resolved: " + result.why;
    if (--resolving > 0) return;
    // Every intent resolved: the record is no longer needed. Left in place when one was not, so
    // whoever meets the intent can still read how it was decided.
    if (!unresolved.empty()) {
      if (resolved) asio::post(executor, [resolved = std::move(resolved), why = unresolved] { resolved(why); });
      return;
    }
    const auto& first = parts[0];
    Change clear = [](std::span<const std::optional<Bytes>> values) { return Changed{std::vector<std::optional<Bytes>>(values.size()), {}, {}, true}; };
    Agreement::any_change_on(core, space, first.slot, {record}, first.replicas, first.version, clear, {}, left(), executor,
                             [self = shared_from_this()](Outcome cleared) {
                               if (self->resolved) self->resolved(cleared.committed ? std::string() : "the record was not cleared: " + cleared.why);
                             });
  }
};

void Agreement::transact(std::string space, std::vector<TxnPart> parts, std::function<uint64_t()> now, uint64_t lifetime,
                         std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn, std::chrono::milliseconds deadline,
                         asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved) {
  if (parts.empty()) throw std::invalid_argument("a transaction has at least one part");
  if (!now || !fn) throw std::invalid_argument("a transaction needs its clock and its function");
  auto txn = std::make_shared<Transacting>();
  txn->core = _core;
  txn->space = std::move(space);
  txn->parts = std::move(parts);
  txn->now = std::move(now);
  txn->lifetime = lifetime;
  txn->fn = std::move(fn);
  txn->until = _core->time->now() + deadline;
  txn->executor = executor;
  txn->done = std::move(done);
  txn->resolved = std::move(resolved);
  txn->id = TxnId::of(txn->now(), _core->self, _core->epoch);
  txn->record = record_name(txn->id);
  asio::post(executor, [txn] { txn->start(); });
}

void Agreement::txn_state(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, std::chrono::milliseconds deadline,
                          asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done) {
  any_change_on(_core, std::move(space), intent.record_slot, {record_name(intent.id)}, std::move(replicas), version, identity_change(), {}, deadline,
                std::move(executor), [done = std::move(done)](Outcome read) {
                  if (!read.committed) return done(std::nullopt, TxnRecord{}, std::move(read));
                  if (!read.values.at(0)) {
                    TxnRecord absent;
                    absent.state = TxnState::aborted;
                    return done(TxnState::aborted, absent, std::move(read));
                  }
                  auto record = decode_record(*read.values[0]);
                  const auto state = record.state;
                  done(state, std::move(record), std::move(read));
                });
}

void Agreement::txn_abort(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, uint64_t now,
                          std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(std::optional<TxnState>, Outcome)> done) {
  Change change = [now](std::span<const std::optional<Bytes>> values) {
    Changed made;
    made.repeatable = true;
    TxnRecord aborted;
    aborted.state = TxnState::aborted;
    if (!values[0]) {
      made.values = {encode_record(aborted)};
      return made;
    }
    const auto record = decode_record(*values[0]);
    if (record.state == TxnState::pending && record.expiry_stamp < now) {
      aborted.expiry_stamp = record.expiry_stamp;
      made.values = {encode_record(aborted)};
      return made;
    }
    made.values = {values[0]};
    return made;
  };
  any_change_on(_core, std::move(space), intent.record_slot, {record_name(intent.id)}, std::move(replicas), version, change, {}, deadline, std::move(executor),
                [done = std::move(done)](Outcome result) {
                  if (!result.committed || !result.values.at(0)) return done(std::nullopt, std::move(result));
                  const auto state = decode_record(*result.values[0]).state;
                  done(state, std::move(result));
                });
}

void Agreement::start_repair(const std::shared_ptr<Core>& core, const std::string& space, std::chrono::milliseconds interval) {
  auto repair = std::make_shared<Repair>();
  repair->weak = core;
  repair->space = space;
  repair->interval = interval;
  repair->schedule();
}

void Agreement::recover(std::string space, std::chrono::milliseconds deadline, asio::any_io_executor executor, Recovered on_register,
                        std::function<void(Outcome)> done) {
  if (!_core->find(space)) throw std::invalid_argument("recover() needs the space served on this node: " + space);
  auto recovery = std::make_shared<Recovery>();
  recovery->core = _core;
  recovery->space = std::move(space);
  recovery->until = _core->time->now() + deadline;
  recovery->executor = executor;
  recovery->on_register = on_register ? std::move(on_register) : Recovered([](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {});
  recovery->done = std::move(done);
  asio::post(executor, [recovery] { recovery->begin_slot(); });
}

std::optional<net::Message> Agreement::serve_request(const identity::NodeId& from, const net::Message& request, std::function<void(net::Message)> answer) {
  return _core->serve(from, request, std::move(answer));
}

}  // namespace dannan::agree
