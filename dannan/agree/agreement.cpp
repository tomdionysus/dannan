//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/agreement.h"

#include <algorithm>
#include <atomic>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <deque>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "dannan/agree/prefix.h"
#include "dannan/agree/wire.h"
#include "dannan/contract/time_wait.h"
#include "dannan/identity/crypto.h"
#include "dannan/net/routes.h"

namespace dannan::agree {

namespace asio = boost::asio;
using Reply = std::function<void(std::optional<net::Bytes>, Unanswered)>;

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

// The moves this acceptor sees under way in a space, and for how long each holds the slot's other changes
// back: while it takes steps, and `hold` after the last. Known here alone and never kept: a restart forgets
// it, and a hold lost costs a move its turn, nothing more.
class Moves {
 public:
  // A transfer's prepare, to the set of `version`. The first starts a hold, and so does one made again when
  // eight holds have passed since: a move that gets nowhere must not keep the writers out. In between, a
  // promise that follows a refusal for a ballot is a step, while the hold stands.
  void prepared(Slot slot, uint64_t version, const Ballot& ballot, bool promised, contract::TimePoint now, std::chrono::milliseconds hold) {
    if (hold <= std::chrono::milliseconds(0)) return;
    contract::Lock lock(_mutex);
    const auto [at, first] = _moves.try_emplace(slot);
    auto& move = at->second;
    if (first || version > move.version || now >= move.since + 8 * hold)
      move = Move{version, ballot, now, now + hold, false};
    else if (move.refused && now < move.until)
      move.until = now + hold;
    move.ballot = std::max(move.ballot, ballot);
    move.refused = !promised;
  }
  // A step past its promises: its accept taken for the first time.
  void stepped(Slot slot, uint64_t version, contract::TimePoint now, std::chrono::milliseconds hold) {
    contract::Lock lock(_mutex);
    const auto at = _moves.find(slot);
    if (at != _moves.end() && at->second.version == version) at->second.until = now + hold;
  }
  void settled(Slot slot, uint64_t version) {
    contract::Lock lock(_mutex);
    const auto at = _moves.find(slot);
    if (at != _moves.end() && at->second.version <= version) _moves.erase(at);
  }
  // The ballot of the move the slot's other changes give way to now, if one does.
  std::optional<Ballot> holding(Slot slot, contract::TimePoint now) const {
    contract::Lock lock(_mutex);
    const auto at = _moves.find(slot);
    if (at == _moves.end() || now >= at->second.until) return std::nullopt;
    return at->second.ballot;
  }

 private:
  struct Move {
    uint64_t version = 0;
    Ballot ballot;
    contract::TimePoint since{};
    contract::TimePoint until{};
    // Whether its last prepare was refused here for a ballot.
    bool refused = false;
  };
  mutable contract::Mutex _mutex;
  std::map<Slot, Move> _moves DANNAN_GUARDED_BY(_mutex);
};

// The slots of one space whose newest change may be held by no more than half of an even set: committed all the same, by the
// half with the set's first member. It names slots only, never a value, so it is bounded by the slot table however long a
// member is away. Lost with the process, so each start owes every slot of an even set once. Agreement::Owing works it off.
// Lock order: nothing is taken under its mutex.
struct Owed {
  struct Entry {
    ReplicaSet set;
    contract::TimePoint due{};
    uint32_t misses = 0;
    // The last note's number, so a pass that began before it does not settle it.
    uint64_t noted = 0;
    // The notes whose accept is still on its way, each till its own deadline: it may yet settle them, and a pass beside it
    // would send the same value again.
    std::map<uint64_t, contract::TimePoint> sending;
    // Whether anything is owed that no accept on its way would settle.
    bool standing = false;

    contract::TimePoint ready() const {
      auto out = due;
      for (const auto& [_, until] : sending) out = std::max(out, until);
      return out;
    }
  };
  // A member that did not answer, not asked again until `until`.
  struct Away {
    contract::TimePoint until{};
    uint32_t misses = 0;
  };
  mutable contract::Mutex mutex;
  std::map<Slot, Entry> slots DANNAN_GUARDED_BY(mutex);
  std::map<identity::NodeId, Away> away DANNAN_GUARDED_BY(mutex);
  // One pass at a time; and the wait for the next, of which only the last booked counts.
  bool busy DANNAN_GUARDED_BY(mutex) = false;
  bool waiting DANNAN_GUARDED_BY(mutex) = false;
  uint64_t turn DANNAN_GUARDED_BY(mutex) = 0;
  contract::TimePoint wakes DANNAN_GUARDED_BY(mutex){};
  uint64_t notes DANNAN_GUARDED_BY(mutex) = 0;
  // The names of this node's accepts to other members whose calls have not ended, counted: a value leaving is in no note until
  // its round ends, and a pass that brought it meanwhile would send it a second time.
  std::map<Slot, std::map<Name, size_t, NameBefore>> leaving DANNAN_GUARDED_BY(mutex);

  bool on_its_way(Slot slot, const Name& name) const DANNAN_REQUIRES(mutex) {
    const auto at = leaving.find(slot);
    return at != leaving.end() && at->second.contains(name);
  }

  std::map<Slot, Entry>::iterator first() DANNAN_REQUIRES(mutex) {
    return std::min_element(slots.begin(), slots.end(), [](const auto& a, const auto& b) { return a.second.ready() < b.second.ready(); });
  }
};

// Whether `held`, members of `set`, are more than half of it: past that, any part of the set that may decide has one of them.
bool more_than_half(const ReplicaSet& set, const std::vector<identity::NodeId>& held) {
  const auto count =
      std::count_if(set.nodes.begin(), set.nodes.end(), [&held](const auto& node) { return std::find(held.begin(), held.end(), node) != held.end(); });
  return static_cast<size_t>(count) * 2 > set.nodes.size();
}

// One space served on this node: its store, the capability its proposers advertise,
// and its requests one at a time (load, the rules, keep, answer).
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
  // What this node owes to the space's even sets.
  Owed owed;
  // One accept counted in Owed::leaving for as long as this lives: its call's.
  struct Leaving {
    std::weak_ptr<Space> space;
    Slot slot;
    std::vector<Name> names;
    Leaving(const std::shared_ptr<Space>& of, Slot in, std::vector<Name> sent) : space(of), slot(in), names(std::move(sent)) {
      contract::Lock lock(of->owed.mutex);
      // One that names nothing, a bare move's, makes no entry.
      for (const auto& each : names) ++of->owed.leaving[slot][each];
    }
    Leaving(const Leaving&) = delete;
    Leaving& operator=(const Leaving&) = delete;
    ~Leaving() {
      const auto of = space.lock();
      if (!of) return;
      contract::Lock lock(of->owed.mutex);
      for (const auto& each : names) {
        const auto at = of->owed.leaving.find(slot);
        if (const auto found = at->second.find(each); --found->second == 0) at->second.erase(found);
        if (at->second.empty()) of->owed.leaving.erase(at);
      }
    }
  };
  Moves moves;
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
  // What the ledger holds for a copy kept for a fetch begun again past fetch_keep_bytes: shared, so a
  // request's steps may carry it, and given back as the last of them goes.
  using Charge = std::shared_ptr<std::vector<sched::RetainedMemoryLedger::Lease>>;
  // A value a store answered beyond the piece asked, kept for the same fetch's next pieces (0.16.0), so
  // a fetch of n pieces asks the store once: by the sender and what it fetches. Let go at the fetch's
  // last piece, once it has not asked for fetch_keep, as it asks for another part, or as the space closes.
  // A fetch begun again keeps its one load whole, what is past fetch_keep_bytes charged to the ledger.
  struct Kept {
    identity::NodeId from;
    Slot slot = 0;
    Name name;
    Ballot ballot;
    std::optional<Bytes> since;
    AcceptorStore::Fetched fetched;
    uint64_t total = 0;
    contract::TimePoint asked{};
    uint64_t id = 0;
    Charge charge{};
    bool fetches(const identity::NodeId& sender, const FetchMessage& fetch) const {
      return from == sender && slot == fetch.slot && name == fetch.name && ballot == fetch.ballot && since == fetch.since;
    }
    uint64_t end() const { return fetched.offset + fetched.bytes.size(); }
    uint64_t charged() const {
      uint64_t out = 0;
      if (charge)
        for (const auto& each : *charge) out += each.bytes();
      return out;
    }
    // What counts against fetch_keep_bytes: what the ledger does not hold.
    uint64_t budgeted() const { return fetched.bytes.size() - std::min<uint64_t>(charged(), fetched.bytes.size()); }
  };
  std::vector<Kept> kept DANNAN_GUARDED_BY(mutex);
  uint64_t kept_ids DANNAN_GUARDED_BY(mutex) = 0;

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
      kept.clear();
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

// A page's names read from the store a store page at a time (AcceptorStore::load_page), kept where `wanted` says, until
// `enough` are kept or the store has no more: names left out may fill whole store pages, and the page goes on past them.
// The slot's record is the first store page's.
struct Gathering {
  std::shared_ptr<AcceptorStore> store;
  Slot slot = 0;
  Bytes prefix;
  size_t enough = 0;
  std::function<bool(const SlotState&, const Name&, const AcceptorState&)> wanted;
  // Told what was gathered; nothing when the node stopped before a page could be read.
  std::function<void(std::optional<Held>)> done;
  // Each store page is read through it, the node's hold on its store (Core::into_store); false: refused, nothing read.
  std::function<bool(const std::function<void()>&)> through;
  std::optional<Held> out{};
};

void gather(std::shared_ptr<Gathering> gathering, std::optional<Name> after) {
  auto& store = *gathering->store;
  const bool read = gathering->through([&] {
    store.load_page(gathering->slot, gathering->prefix, after, gathering->enough, [gathering](Held page) {
      auto& g = *gathering;
      if (!g.out) g.out = Held{page.slot, page.floor, {}, {}};
      const bool last = page.names.size() < g.enough;
      for (size_t i = 0; i < page.names.size() && i < page.states.size(); ++i) {
        if (!g.wanted(g.out->slot, page.names[i], page.states[i])) continue;
        g.out->names.push_back(page.names[i]);
        g.out->states.push_back(std::move(page.states[i]));
      }
      if (last || page.names.empty() || g.out->names.size() >= g.enough) return g.done(std::move(*g.out));
      gather(gathering, std::move(page.names.back()));
    });
  });
  if (!read) gathering->done(std::nullopt);
}

// A request as the acceptor serves it, whichever kind.
struct Request {
  enum class Kind { prepare, accept, purge, settle, seed } kind;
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
  std::optional<Seed> seed{};
};

Request decode_request(const net::Message& message) {
  namespace m = net::message;
  Request out{};
  if (message.type == m::agree_prepare) {
    auto decoded = decode_prepare(message.payload);
    // The guards are loaded after the names, with their values, so the acceptor can tell an intent: none
    // of a guard's value is sent.
    const bool values = decoded.prepare.values || !decoded.prepare.guards.empty();
    auto names = decoded.prepare.names;
    names.insert(names.end(), decoded.prepare.guards.begin(), decoded.prepare.guards.end());
    out = Request{Request::Kind::prepare, decoded.space, decoded.prepare.slot, std::move(names), decoded.prepare.to.has_value(), decoded.prepare, {}, {}, {},
                  decoded.table,          values};
  } else if (message.type == m::agree_accept) {
    auto decoded = decode_accept(message.payload);
    auto names = decoded.accept.names;
    names.insert(names.end(), decoded.accept.guards.begin(), decoded.accept.guards.end());
    out = Request{Request::Kind::accept, decoded.space, decoded.accept.slot, std::move(names), decoded.accept.to.has_value(), {}, decoded.accept, {}, {},
                  decoded.table,         true};
  } else if (message.type == m::agree_purge) {
    auto decoded = decode_purge(message.payload);
    out = Request{Request::Kind::purge, decoded.space, decoded.purge.slot, decoded.purge.names, false, {}, {}, decoded.purge, {}, decoded.table, true};
  } else if (message.type == m::agree_seed) {
    auto decoded = decode_seed(message.payload);
    out.kind = Request::Kind::seed;
    out.space = std::move(decoded.space);
    out.slot = decoded.seed.slot;
    out.names = decoded.seed.names;
    out.seed = std::move(decoded.seed);
    out.table = decoded.table;
    out.values = false;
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
    case Request::Kind::seed:
      return m::agree_seed_reply;
  }
  return m::agree_accept_reply;
}

Refusal refusal_of(std::string why) { return Refusal{std::move(why), std::nullopt, std::nullopt, std::nullopt}; }

// A plain change's, while a move of its slot is under way.
Refusal held_back(const Ballot& move) { return Refusal{"a move of the slot is under way", move, std::nullopt, std::nullopt}; }

// A notice on the wire: the space, slot and name, the version and the one it replaced, flags, and
// the value when it travels inline.
constexpr uint8_t notice_has_value = 1;
constexpr uint8_t notice_deleted = 2;
constexpr uint8_t notice_repair = 4;
// 0.16.0: the transaction a commit resolved, and its count, after the value; sent only to a node whose
// notice advert is at least notice_advert_fields.
constexpr uint8_t notice_resolves = 8;
constexpr uint8_t notice_advert_fields = 2;

net::Bytes encode_notice(const Notice& notice) {
  net::Writer out;
  out.string(notice.space);
  out.u32(notice.slot);
  out.bytes(notice.name);
  out.bytes(notice.version);
  out.bytes(notice.previous);
  out.u8(static_cast<uint8_t>((notice.value ? notice_has_value : 0) | (notice.deleted ? notice_deleted : 0) | (notice.repair ? notice_repair : 0) |
                              (notice.resolved_txn ? notice_resolves : 0)));
  if (notice.value) out.bytes(*notice.value);
  if (notice.resolved_txn) {
    out.fixed(notice.resolved_txn->bytes);
    out.u32(notice.resolved_count);
  }
  return out.take();
}

Notice decode_notice(std::span<const uint8_t> payload, size_t ceiling) {
  net::Reader in(payload);
  Notice out;
  out.space = in.string(max_space);
  out.slot = in.u32();
  out.name = in.bytes(max_name);
  out.version = in.bytes(40);
  out.previous = in.bytes(40);
  if (!ballot_of(out.version) || (!out.previous.empty() && !ballot_of(out.previous))) throw net::DecodeError("a notice's version is not a version");
  const auto flags = in.u8();
  if (flags & ~(notice_has_value | notice_deleted | notice_repair | notice_resolves)) throw net::DecodeError("a notice with flags this build does not know");
  out.deleted = flags & notice_deleted;
  out.repair = flags & notice_repair;
  if (flags & notice_has_value) out.value = in.bytes(ceiling);
  if (flags & notice_resolves) {
    TxnId id;
    const auto raw = in.raw(id.bytes.size());
    std::copy(raw.begin(), raw.end(), id.bytes.begin());
    out.resolved_txn = id;
    out.resolved_count = in.u32();
  }
  in.finish();
  return out;
}

}  // namespace

struct Agreement::Core : std::enable_shared_from_this<Core> {
  // Set by stop() (0.16.0): no port is entered once it is, whether the stop has waited yet or, called from inside a
  // port, cannot. Each entry into the owner's code reads it under the lock the stop's wait takes.
  std::atomic<bool> ending{false};
  // The stop's close and wait, done once.
  std::atomic<bool> stopped_once{false};
  std::optional<status::ScopedLogger> log;
  // The owner's code this thread is running for a core, under one of the locks the stop takes: a stop called from
  // there would wait on its own caller. A chain, so a port that enters another core's agreement is still seen.
  struct InPort {
    explicit InPort(const Core* of) : core(of), was(top) { top = this; }
    ~InPort() { top = was; }
    InPort(const InPort&) = delete;
    InPort& operator=(const InPort&) = delete;
    const Core* core;
    const InPort* was;
    static thread_local const InPort* top;
  };
  bool in_port() const {
    for (auto at = InPort::top; at; at = at->was)
      if (at->core == this) return true;
    return false;
  }
  // The cores whose `lifetime` this thread holds shared, a chain as InPort's: set by into_store() and send(), so a store
  // call made under one already (a send to this node served inline, a store's inline answer) does not take it twice.
  struct Hold {
    explicit Hold(const Core* of) : core(of), was(top) { top = this; }
    ~Hold() { top = was; }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    const Core* core;
    const Hold* was;
    static thread_local const Hold* top;
  };
  bool holds() const {
    for (auto at = Hold::top; at; at = at->was)
      if (at->core == this) return true;
    return false;
  }
  asio::any_io_executor executor;
  identity::NodeId self;
  identity::NodeId epoch;
  // The slot count; its genesis is `genesis`, below, and is kept empty here.
  Table table;
  Tuning tuning;
  // Guards the genesis set and the fingerprint, which change once, from none to a founded record
  // (adopt). A leaf: nothing else is taken while it is held.
  mutable contract::Mutex founding;
  ReplicaSet genesis DANNAN_GUARDED_BY(founding);
  // The table's fingerprint, carried on every request and checked on every one served.
  uint64_t fingerprint DANNAN_GUARDED_BY(founding) = 0;
  // Told of a request naming a table this node does not have while it has no genesis set.
  Unknown unknown;

  ReplicaSet current_genesis() const {
    contract::Lock lock(founding);
    return genesis;
  }
  uint64_t current_fingerprint() const {
    contract::Lock lock(founding);
    return fingerprint;
  }
  bool unfounded() const {
    contract::Lock lock(founding);
    return genesis.nodes.empty();
  }
  // Books `task` on the owner's schedule and keeps it, with its Cancel, until it runs or is taken back
  // (0.16.0): a deadline, a retry, a sweep's. Whichever takes it out of the book first runs it or drops
  // it, so it runs at most once. The agreement's end takes every wait off the owner's schedule and
  // posts its task to the executor at once: a call still waiting ends then, as it would have when its
  // wait fired, the core being closed. Once that end has come, nothing more is booked: a wait asked for
  // after it, by a task so brought forward or a call begun on the closed core, is brought forward as it
  // is asked, never dropped, so the call it serves still ends. The Cancel given takes back this one, its
  // task never run.
  // What the end brought forward, shared with every reader so it outlives the core (brought_forward()).
  struct EndCounts {
    std::atomic<uint64_t> at_end{0};
    std::atomic<uint64_t> after_end{0};
  };
  const std::shared_ptr<EndCounts> end_counts = std::make_shared<EndCounts>();
  contract::Cancel schedule(std::chrono::milliseconds after, std::function<void()> task) {
    uint64_t id = 0;
    {
      contract::Lock lock(waits_mutex);
      if (waits_closed) {
        lock.unlock();
        end_counts->after_end.fetch_add(1, std::memory_order_relaxed);
        asio::post(executor, std::move(task));
        return [] {};
      }
      id = ++wait_ids;
      waits.emplace(id, Wait{std::move(task), {}});
    }
    auto cancel = schedule_port(after, [weak = weak_from_this(), id] {
      const auto owner = weak.lock();
      if (!owner) return;
      if (auto fired = owner->take_task(id)) fired();
    });
    bool kept = false;
    {
      contract::Lock lock(waits_mutex);
      if (const auto at = waits.find(id); at != waits.end()) {
        at->second.cancel = cancel;
        kept = true;
      }
    }
    // Taken out by the end while it was booked: off the schedule here, outside the lock.
    if (!kept && cancel) cancel();
    return [weak = weak_from_this(), id] {
      if (const auto owner = weak.lock()) owner->take_back(id);
    };
  }
  void take_back(uint64_t id) {
    std::map<uint64_t, Wait>::node_type taken;
    {
      contract::Lock lock(waits_mutex);
      taken = waits.extract(id);
    }
    if (taken && taken.mapped().cancel) taken.mapped().cancel();
  }
  void take_back_all() {
    std::map<uint64_t, Wait> taken;
    {
      contract::Lock lock(waits_mutex);
      waits_closed = true;
      taken.swap(waits);
    }
    for (auto& [_, wait] : taken) {
      if (wait.cancel) wait.cancel();
      end_counts->at_end.fetch_add(1, std::memory_order_relaxed);
      asio::post(executor, std::move(wait.task));
    }
  }
  // Whether the owner has gone: a wait brought forward by its end finds it so.
  bool stopped() const {
    contract::ReadLock lock(lifetime);
    return closed;
  }
  // The task of a wait that fired, out of the book; empty if it was taken back first.
  std::function<void()> take_task(uint64_t id) {
    std::map<uint64_t, Wait>::node_type taken;
    {
      contract::Lock lock(waits_mutex);
      taken = waits.extract(id);
    }
    return taken ? std::move(taken.mapped().task) : std::function<void()>{};
  }
  // The waits booked and not yet run or taken back. Lock order: nothing is taken under it, and a Cancel
  // or a task is called, and a task let go, only outside it.
  struct Wait {
    std::function<void()> task;
    contract::Cancel cancel;
  };
  contract::Mutex waits_mutex;
  std::map<uint64_t, Wait> waits DANNAN_GUARDED_BY(waits_mutex);
  uint64_t wait_ids DANNAN_GUARDED_BY(waits_mutex) = 0;
  bool waits_closed DANNAN_GUARDED_BY(waits_mutex) = false;

  Call call;
  Advertises advertises;
  const contract::TimeSource* time;
  // Charged with what is kept for a fetch begun again past fetch_keep_bytes; may be null.
  sched::RetainedMemoryLedger* memory = nullptr;
  // Makes the revisions of prefix guards; null: none is served.
  const crypto::Hash* hash = nullptr;
  // Each served store goes through it; empty: served as given.
  Wrap wrap;
  // The owner's schedule; booked through schedule(), never directly.
  Schedule schedule_port;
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
  // Makes an operation forwarded by a node outside its slot's set (0.16.0) as the owner's Registers would:
  // the space, the set the forwarder learned, the slot it placed the name in, the operation, the deadline left. Emptied as the owner goes,
  // and held shared across each call, so the owner's end waits for one. Lock order: this before
  // `founding`, `mutex` and `lifetime`, which the call takes.
  using Forwarded = std::function<void(std::string, ReplicaSet, Slot, RegisterOp, std::chrono::milliseconds, net::Progress, std::function<void(Outcome)>)>;
  contract::SharedMutex forwarding;
  Forwarded forwarded DANNAN_GUARDED_BY(forwarding);
  // A page of a slot's names for such a node, the same way: the space, the set, the slot, the cursor, the limit, the deadline left.
  using Listed = std::function<void(std::string, ReplicaSet, Slot, std::optional<Name>, uint64_t, std::chrono::milliseconds, net::Progress,
                                    std::function<void(NamesPage)>)>;
  Listed listed DANNAN_GUARDED_BY(forwarding);

  // `answer`, given only while the owner is there, and nothing after: a store may complete a
  // request at any time, and the core outlive the node.
  std::function<void(net::Message)> guarded(std::function<void(net::Message)> answer) {
    return [weak = weak_from_this(), answer = std::move(answer)](net::Message message) {
      const auto core = weak.lock();
      if (!core) return;
      contract::ReadLock lock(core->answering);
      if (!core->may_answer || core->ending) return;
      const InPort in(core.get());
      answer(std::move(message));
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
  contract::Mutex lasts_mutex;
  // Each entry with its place in `lasts_order`, oldest first, so the bound forgets one at a time.
  std::map<std::string, std::pair<Last, std::list<std::string>::iterator>> lasts DANNAN_GUARDED_BY(lasts_mutex);
  std::list<std::string> lasts_order DANNAN_GUARDED_BY(lasts_mutex);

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
    auto out = std::move(found->second.first);
    lasts_order.erase(found->second.second);
    lasts.erase(found);
    return out;
  }
  void keep_last(const std::string& key, Last last) {
    if (tuning.fast_path_entries == 0) return;
    contract::Lock lock(lasts_mutex);
    if (const auto found = lasts.find(key); found != lasts.end()) {
      found->second.first = std::move(last);
      return;
    }
    // Bounded: past it, the oldest is forgotten, and its next change goes the full way.
    while (lasts.size() >= tuning.fast_path_entries) {
      lasts.erase(lasts_order.front());
      lasts_order.pop_front();
    }
    lasts_order.push_back(key);
    lasts.emplace(key, std::make_pair(std::move(last), std::prev(lasts_order.end())));
  }
  // The names of transactions' records this node knows to be cleared, each slot's with the newest set seen,
  // until a batch of them is forgotten (forget_cleared()). What fails, or is here when the node stops, is left
  // to txn_sweep().
  struct Cleared {
    size_t count = 0;
    struct InSlot {
      ReplicaSet set;
      std::set<Name, NameBefore> names;
    };
    std::map<Slot, InSlot> slots;
  };
  contract::Mutex cleared_mutex;
  std::map<std::string, Cleared> cleared DANNAN_GUARDED_BY(cleared_mutex);

  // `name` noted as cleared in `slot`; and the batch now due, taken out of what is kept.
  std::optional<std::pair<Slot, Cleared::InSlot>> note_cleared(const std::string& space, Slot slot, const ReplicaSet& set, const Name& name) {
    if (tuning.txn_cleared_batch == 0) return std::nullopt;
    contract::Lock lock(cleared_mutex);
    auto& kept = cleared[space];
    auto at = kept.slots.try_emplace(slot).first;
    if (set.version >= at->second.set.version) at->second.set = set;
    if (at->second.names.insert(name).second) ++kept.count;
    // One change names no more than max_names.
    if (at->second.names.size() < std::min(tuning.txn_cleared_batch, max_names)) {
      if (kept.count <= tuning.txn_cleared_max) return std::nullopt;
      at = std::max_element(kept.slots.begin(), kept.slots.end(), [](const auto& a, const auto& b) { return a.second.names.size() < b.second.names.size(); });
    }
    auto due = std::make_pair(at->first, std::move(at->second));
    kept.count -= due.second.names.size();
    kept.slots.erase(at);
    return due;
  }
  std::atomic<uint64_t> counter{0};
  // Operation ids' counter (operation_id()); the epoch keeps a restart's from repeating.
  std::atomic<uint64_t> operations{0};
  // Each change's own, so two on one node never share a backoff sequence.
  std::atomic<uint64_t> runs{0};
  mutable contract::Mutex mutex;
  std::map<std::string, std::shared_ptr<Space>> spaces DANNAN_GUARDED_BY(mutex);
  // Set as the owner goes: `call`, `advertises` and `adverts` reach into the node, so no change still in flight
  // may use them after. Held shared across each call, so the owner's end waits for one.
  mutable contract::SharedMutex lifetime;
  bool closed DANNAN_GUARDED_BY(lifetime) = false;
  // Calls `port`, a call into a space's store, under the hold (the stop order's rows 9 and 10): every load and keep goes
  // through here, so the stop waits for one under way, and none begins once the agreement is ending (false, and nothing
  // called). What the store calls inline runs under the hold, so a step's continuation is posted, never run inside it.
  //
  // The invariant: the check and the hold are one step, under one lock. stop() sets `ending` before it takes the lock
  // to close, so a port this lets in either holds the lock before the stop's writer, which then waits for it, or sees
  // `ending` and is refused; none begins between the two. A call already under this thread's hold is not held twice
  // (a shared lock taken again while a writer waits would wait on its own thread); `closed` cannot be set while the
  // hold stands, so `ending` is all it has to check.
  template <class Port>
  bool into_store(Port&& port) {
    if (holds()) {
      if (ending) return false;
      const InPort in(this);
      port();
      return true;
    }
    contract::ReadLock lock(lifetime);
    if (closed || ending) return false;
    const Hold held(this);
    const InPort in(this);
    port();
    return true;
  }

  // Whether `space`'s store may answer a request: a refusal's reason when it may not, the node's stop before the
  // store's own, asked only under the hold.
  std::optional<std::string> unready(const Space& space) {
    bool ready = false;
    if (!into_store([&] { ready = space.store->ready(); })) return std::string("this node is stopping");
    if (!ready) return std::string("this acceptor is catching up");
    return std::nullopt;
  }

  // Gathering's hold: this core's into_store(), while the core lives.
  std::function<bool(const std::function<void()>&)> through() {
    return [weak = weak_from_this()](const std::function<void()>& port) {
      const auto core = weak.lock();
      return core && core->into_store(port);
    };
  }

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
    if (!may_publish || ending) return;
    const InPort in(this);
    auto& bitmap = bitmaps[space];
    bitmap.resize((table.slots + 7) / 8);
    const auto bit = static_cast<uint8_t>(1u << (slot % 8));
    auto& byte = bitmap[slot / 8];
    const auto next = static_cast<uint8_t>(serving ? (byte | bit) : (byte & ~bit));
    if (next == byte) return;
    byte = next;
    // No caller waits here. The serve held the key, so a refusal comes only from limits too small for the node's own
    // keys, or a key withdrawn by hand. The bitmap keeps what is served, so the next change to any of the space's slots
    // places it whole; nothing else, a hosted advert withdrawn included, tries again.
    try {
      publish(Agreement::slot_advert(space), net::Bytes(bitmap.begin(), bitmap.end()));
    } catch (const std::invalid_argument& refused) {
      if (log)
        log->warn("agreement: " + space +
                  "'s slot advert is not placed, so peers do not see this node serve its slots until the next change to one of them: " + refused.what());
    }
  }

  // Holds the room for `space`'s slot advert from its serve, empty, so the first slot the space serves always fits: a
  // record at the cap replaces a held key. An empty advert names no slot, and says nothing of the node's past.
  void hold_slots(const std::string& space) {
    if (!publish) return;
    contract::Lock lock(publishing);
    if (!may_publish || ending || bitmaps.contains(space)) return;
    const InPort in(this);
    publish(Agreement::slot_advert(space), net::Bytes{});
  }

  void withdraw(const std::string& space) {
    if (!publish) return;
    contract::Lock lock(publishing);
    if (!may_publish || ending) return;
    const InPort in(this);
    bitmaps.erase(space);
    publish(Agreement::slot_advert(space), std::nullopt);
  }

  // A request naming a table this node does not have, while it has no genesis set: the node is told,
  // fetches the asker's founding record and adopts it, and the request is served again, once.
  bool defer_unknown(const identity::NodeId& from, uint64_t asked, const net::Message& message, const std::function<void(net::Message)>& answer, bool again,
                     const net::Progress& progress = {}) {
    if (again || !unknown || asked == current_fingerprint() || !unfounded()) return false;
    unknown(from, asked, [weak = weak_from_this(), from, message, answer, progress] {
      const auto core = weak.lock();
      if (!core) return;
      if (auto now = core->serve(from, message, answer, progress, true)) answer(std::move(*now));
    });
    return true;
  }

  // Serves a request: an answer at once, or nothing when `answer` will be called. `again`: served
  // a second time, after an unknown table was looked up.
  std::optional<net::Message> serve(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer,
                                    net::Progress progress = {}, bool again = false) {
    // An answer given later, through whatever the store holds, reaches the asker only while the
    // owner is there.
    answer = guarded(std::move(answer));
    if (message.type == net::message::agree_fetch) return serve_fetch(from, message, std::move(answer), again);
    if (message.type == net::message::agree_notice) return receive_notice(from, message);
    if (message.type == net::message::agree_names) return serve_names(from, message, std::move(answer), again);
    if (message.type == net::message::agree_prefix) return serve_prefix(from, message, std::move(answer), again);
    if (message.type == net::message::agree_forward) return serve_forward(from, message, std::move(answer), std::move(progress), again);
    if (message.type == net::message::agree_step) return serve_step(from, message, std::move(answer), std::move(progress), again);
    if (message.type == net::message::agree_list) return serve_list(from, message, std::move(answer), std::move(progress), again);
    Request request;
    try {
      request = decode_request(message);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    progress.note();  // decoded
    const auto replied = reply_type(request.kind);
    if (request.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(request.slot) + " is past this cluster's table");
    const auto space = find(request.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + request.space);
    // Only the owner's nodes vote or write (Lugh's review).
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    const auto refusal = [kind = request.kind, replied](std::string why) {
      if (kind == Request::Kind::prepare) return net::Message{replied, encode(PrepareAnswer{refusal_of(std::move(why)), {}, {}, {}, {}}), {}};
      if (kind == Request::Kind::seed) return net::Message{replied, encode(SeedAnswer{refusal_of(std::move(why))}), {}};
      return net::Message{replied, encode(AcceptAnswer{refusal_of(std::move(why))}), {}};
    };
    if (request.table != current_fingerprint()) {
      if (defer_unknown(from, request.table, message, answer, again, progress)) return std::nullopt;
      return refusal("the sender's slot table (count or genesis set) differs from this node's");
    }
    if (const auto why = unready(*space)) return refusal(*why);
    std::optional<Bytes> prefix;
    if (request.prepare) prefix = request.prepare->prefix;
    if (request.accept) prefix = request.accept->prefix;
    if (prefix && !checks_prefixes(*space)) return refusal("this acceptor checks no prefix guard");
    const auto stopped = [answer, refusal] { answer(refusal("this node no longer serves the space")); };
    auto task = [core = shared_from_this(), weak = std::weak_ptr<Space>(space), me = self, genesis = current_genesis(), from, refusal,
                 request = std::move(request), prefix = std::move(prefix), replied, answer, progress](std::function<void()> done) mutable {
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
      auto judge = [core, weak, me, genesis, from, refusal, request = std::move(request), replied, answer, done, progress](Held held, Bytes revised) mutable {
        progress.note();  // loaded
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
            const auto& prepare = *request.prepare;
            auto step = on_prepare(me, from, prepare, held, genesis);
            const bool promised = step.keep.has_value();
            if (!prepare.to) {
              if (const auto move = promised ? serving->moves.holding(request.slot, core->time->now()) : std::nullopt) {
                step.keep.reset();
                step.answer = PrepareAnswer{held_back(*move), {}, {}, {}, {}};
              }
            } else if ((promised || (step.answer.refused && step.answer.refused->higher)) && (held.slot.served != prepare.to || held.slot.pending_from)) {
              serving->moves.prepared(request.slot, prepare.to->version, prepare.ballot, promised, core->time->now(), core->tuning.move_hold);
            }
            if (prepare.prefix && !step.answer.refused) step.answer.revision = std::move(revised);
            keep = std::move(step.keep);
            reply = encode(step.answer);
            break;
          }
          case Request::Kind::accept: {
            const auto& accept = *request.accept;
            auto step = on_accept(me, from, accept, held, genesis);
            if (step.keep && accept.to && held.slot.served != accept.to) {
              serving->moves.stepped(request.slot, accept.to->version, core->time->now(), core->tuning.move_hold);
            } else if (step.keep) {
              // One on the move's new set says that the move is over, though its settle has not come.
              const auto& after = step.keep->slot;
              if (after.served && !after.pending_from) serving->moves.settled(request.slot, after.served->version);
              // One whose promises were given before the move came goes through; one that asked for none waits.
              if (const auto move = accept.fast_from ? serving->moves.holding(request.slot, core->time->now()) : std::nullopt) {
                step.keep.reset();
                step.answer = AcceptAnswer{held_back(*move)};
              }
            }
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
            if (!step.answer.refused) serving->moves.settled(request.slot, request.settle->to.version);
            keep = std::move(step.keep);
            reply = encode(step.answer);
            break;
          }
          case Request::Kind::seed: {
            auto step = on_seed(me, from, *request.seed, held);
            keep = std::move(step.keep);
            reply = encode(step.answer);
            break;
          }
        }
        if (!keep) {
          answer({replied, std::move(reply), {}});
          return done();
        }
        // A stray read loses nothing; a stray write does: nothing is kept once the agreement is ending.
        const bool keeping = core->into_store([&] {
          serving->store->keep(
              request.slot, *keep,
              [core, name = serving->name, slot = request.slot, record = keep->slot, answer, done, replied, refusal, reply = std::move(reply),
               kind = request.kind, carried = request.names.size()](AcceptorStore::Kept kept) {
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
              },
              progress);
        });
        if (!keeping) {
          answer(refusal("this node is stopping"));
          done();
        }
      };
      const auto stopping = [&answer, &refusal, &done] {
        answer(refusal("this node is stopping"));
        done();
      };
      if (!prefix) {
        if (!core->into_store(
                [&] { served->store->load(slot, names, every, values, [judge = std::move(judge)](Held held) mutable { judge(std::move(held), {}); }); }))
          stopping();
        return;
      }
      // What is held under the prefix, read in the same turn of the space's queue, so nothing is kept between the two.
      const bool loading = core->into_store([&] {
        served->store->load(slot, names, every, values,
                            [core, weak, refusal, answer, done, slot, prefix = std::move(*prefix), judge = std::move(judge)](Held held) mutable {
                              const auto serving = weak.lock();
                              if (!serving) {
                                answer(refusal("this node no longer serves the space"));
                                return done();
                              }
                              const Bytes of = prefix;
                              const bool under = core->into_store([&] {
                                serving->store->load_prefix(
                                    slot, of, [core, slot, prefix = std::move(prefix), judge = std::move(judge), held = std::move(held)](Held loaded) mutable {
                                      held.under = highest_under(loaded);
                                      const auto version = held.slot.served ? held.slot.served->version : 0;
                                      auto revised = revision(*core->hash, prefix, slot, held_under(loaded, version));
                                      judge(std::move(held), std::move(revised));
                                    });
                              });
                              if (!under) {
                                answer(refusal("this node is stopping"));
                                done();
                              }
                            });
      });
      if (!loading) stopping();
    };
    space->enqueue({std::move(task), stopped}, space);
    return std::nullopt;
  }

  // A forwarded register operation, made here as this node's own call and answered whole. A sender that may
  // not write the space, or names another table, is refused, so it asks the next member; a member that is
  // no longer in the set says so in its answer, with the set it learned. Its progress is that of the calls
  // this node makes for it.
  std::optional<net::Message> serve_forward(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer,
                                            net::Progress progress, bool again) {
    ForwardMessage forward;
    try {
      forward = decode_forward(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    progress.note();  // decoded
    const auto space = find(forward.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + forward.space);
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (forward.table != current_fingerprint()) {
      if (defer_unknown(from, forward.table, message, answer, again, progress)) return std::nullopt;
      return net::error_reply(409, "table_differs", "the sender's slot table (count or genesis set) differs from this node's");
    }
    if (forward.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(forward.slot) + " is past this cluster's table");
    contract::ReadLock lock(forwarding);
    if (!forwarded || ending) return net::error_reply(503, "stopping", "this node no longer serves the space");
    const InPort in(this);
    forwarded(std::move(forward.space), std::move(forward.set), forward.slot, std::move(forward.op), forward.deadline, std::move(progress),
              [answer = std::move(answer)](const Outcome& out) { answer(net::Message{net::message::agree_forward_reply, encode_forward_answer(out), {}}); });
    return std::nullopt;
  }

  // A strict page of a slot's names, for a node outside its set. Refused as serve_forward() refuses.
  std::optional<net::Message> serve_list(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer,
                                         net::Progress progress, bool again) {
    ListMessage asked;
    try {
      asked = decode_list(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    progress.note();  // decoded
    const auto space = find(asked.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + asked.space);
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (asked.table != current_fingerprint()) {
      if (defer_unknown(from, asked.table, message, answer, again, progress)) return std::nullopt;
      return net::error_reply(409, "table_differs", "the sender's slot table (count or genesis set) differs from this node's");
    }
    if (asked.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(asked.slot) + " is past this cluster's table");
    contract::ReadLock lock(forwarding);
    if (!listed || ending) return net::error_reply(503, "stopping", "this node no longer serves the space");
    const InPort in(this);
    listed(std::move(asked.space), std::move(asked.set), asked.slot, std::move(asked.after), asked.limit, asked.deadline, std::move(progress),
           [answer = std::move(answer)](NamesPage page) {
             // Bounded by bytes as a replica's page is, so a page of long names stays one message.
             size_t bytes = 0;
             size_t kept = 0;
             while (kept < page.names.size() && (kept == 0 || bytes + page.names[kept].size() <= max_piece)) bytes += page.names[kept++].size();
             if (kept < page.names.size()) {
               page.names.resize(kept);
               page.last = page.names.back();
               page.more = true;
             }
             answer(net::Message{net::message::agree_list_reply, encode_names_page(page), {}});
           });
    return std::nullopt;
  }

  // A transaction's step, made here for a coordinator outside the slot's set, whom only the slot's members can make it
  // for. Refused as serve_forward() refuses, and where the step is not one a coordinator sends: a commit comes from the
  // node that its transaction's id names, for only the owner may decide it committed.
  std::optional<net::Message> serve_step(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer,
                                         net::Progress progress, bool again) {
    StepMessage sent;
    try {
      sent = decode_step(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    progress.note();  // decoded
    const auto space = find(sent.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + sent.space);
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (sent.table != current_fingerprint()) {
      if (defer_unknown(from, sent.table, message, answer, again, progress)) return std::nullopt;
      return net::error_reply(409, "table_differs", "the sender's slot table (count or genesis set) differs from this node's");
    }
    if (sent.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(sent.slot) + " is past this cluster's table");
    if (auto why = unusable(sent.step); !why.empty()) return net::error_reply(400, "invalid_request", std::move(why));
    if (sent.step.kind == TxnStep::Kind::commit && !std::equal(from.bytes.begin(), from.bytes.end(), sent.step.id.bytes.begin() + 8))
      return net::error_reply(403, "not_permitted", "only the node that began a transaction commits it");
    if (!sent.set.contains(self)) return net::error_reply(409, "not_a_member", "this node is not in the set the step was sent to");
    // A record this leaves without a value is forgotten from here, as its coordinator may not change the slot.
    Name emptied;
    if (sent.step.kind == TxnStep::Kind::clear || sent.step.kind == TxnStep::Kind::abort) emptied = sent.step.names[0];
    try {
      Agreement::step_here(
          shared_from_this(), sent.space, sent.slot, std::move(sent.set), std::move(sent.step), time->now() + sent.deadline, executor,
          [core = shared_from_this(), space = sent.space, slot = sent.slot, emptied = std::move(emptied), answer = std::move(answer)](
              Outcome out, const TxnTold& told, const ReplicaSet& on) {
            if (!emptied.empty() && out.committed && out.values.size() == 1 && !out.values[0]) Agreement::forget_cleared(core, space, slot, on, emptied);
            answer(net::Message{net::message::agree_step_reply, encode(StepAnswer{std::move(out), told}), {}});
          },
          std::move(progress));
    } catch (const std::invalid_argument& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    return std::nullopt;
  }

  // A fetch begun again, waiting for the ledger to hold what its kept copy needs past fetch_keep_bytes.
  struct ChargeWait {
    std::weak_ptr<Space> space;
    identity::NodeId from;
    FetchMessage fetch;
    uint64_t excess = 0;
    std::function<void(net::Message)> answer;
    std::function<net::Message(std::string)> refusal;
    // Set once, by whichever ends the wait: the charge, its refusal or the deadline.
    std::atomic_bool over{false};
  };
  // The longest wait the clock is asked to time, whatever a fetch says it has left.
  static constexpr uint64_t longest_wait_ms = std::numeric_limits<int32_t>::max();

  // What a fetch begun again would keep past fetch_keep_bytes, once what is kept for it already is let go.
  uint64_t restart_excess(Space& space, const identity::NodeId& from, const FetchMessage& fetch) {
    contract::Lock lock(space.mutex);
    std::erase_if(space.kept, [&](const Space::Kept& each) { return each.fetches(from, fetch); });
    uint64_t held = 0;
    for (const auto& each : space.kept) held += each.budgeted();
    const auto total = fetch.restart->total;
    return held + total > tuning.fetch_keep_bytes ? std::min<uint64_t>(total, held + total - tuning.fetch_keep_bytes) : 0;
  }

  // Charges a waiting fetch begun again and loads its piece; without room, waits for a release. The first
  // attempt, made as the request is served, returns a refusal for its caller to tell; a later one tells it.
  std::optional<net::Message> try_charge(const std::shared_ptr<ChargeWait>& wait, bool first) {
    if (wait->over) return std::nullopt;
    auto attempt = memory->try_acquire_or_notify(sched::WorkClass::foreground, sched::MemoryOwner::fetch_kept, wait->excess, [core = weak_from_this(), wait] {
      const auto owner = core.lock();
      if (!owner) return;
      asio::post(owner->executor, [core, wait] {
        if (const auto again = core.lock()) again->try_charge(wait, false);
      });
    });
    if (attempt.refused) {
      if (wait->over.exchange(true)) return std::nullopt;
      auto told = wait->refusal("a fetch begun again would keep " + std::to_string(wait->excess) +
                                " bytes past fetch_keep_bytes, more than this node's retained-memory ledger may ever hold for it, or the node is stopping");
      if (first) return told;
      std::exchange(wait->answer, nullptr)(std::move(told));
      return std::nullopt;
    }
    if (!attempt.lease || wait->over.exchange(true)) return std::nullopt;
    auto charge = std::make_shared<std::vector<sched::RetainedMemoryLedger::Lease>>();
    charge->push_back(std::move(*attempt.lease));
    // The winner takes what the wait held: its deadline's task, still pending, keeps nothing of the fetch's (0.16.0).
    auto answer = std::exchange(wait->answer, nullptr);
    auto refusal = std::exchange(wait->refusal, nullptr);
    const auto space = wait->space.lock();
    if (!space) {
      answer(refusal("this node no longer serves the space"));
      return std::nullopt;
    }
    load_piece(space, wait->from, std::move(wait->fetch), std::move(answer), std::move(refusal), std::move(charge));
    return std::nullopt;
  }

  // Answers `fetch`'s piece in the space's turn, from what is kept for it or from its store; a fetch begun
  // again (`charge` set) loads the value whole, past any kept part, and keeps it.
  void load_piece(const std::shared_ptr<Space>& space, const identity::NodeId& from, FetchMessage fetch, std::function<void(net::Message)> answer,
                  std::function<net::Message(std::string)> refusal, Space::Charge charge) {
    namespace m = net::message;
    const auto stopped = [answer, refusal] { answer(refusal("this node no longer serves the space")); };
    space->enqueue({[weak = std::weak_ptr<Space>(space), core = weak_from_this(), from, fetch = std::move(fetch), refusal, answer,
                     charge = std::move(charge)](std::function<void()> done) mutable {
                      const auto served = weak.lock();
                      const auto owner = core.lock();
                      if (!served || !owner) {
                        answer(refusal("this node no longer serves the space"));
                        return done();
                      }
                      // A fetch begun again loads afresh, whole: what was kept for it may be of another version.
                      if (!charge) {
                        if (auto piece = owner->kept_piece(*served, from, fetch)) {
                          answer(net::Message{m::agree_fetch_reply, encode(*piece), {}});
                          return done();
                        }
                      }
                      const auto slot = fetch.slot;
                      const auto name = fetch.name;
                      const auto ballot = fetch.ballot;
                      const auto since = fetch.since;
                      const auto offset = fetch.offset;
                      const bool loading = owner->into_store([&] {
                        served->store->value(
                            slot, name, ballot, since, offset, charge ? max_value : max_piece,
                            [weak, core, from, fetch = std::move(fetch), refusal, answer, done, charge](std::optional<AcceptorStore::Fetched> fetched) {
                              if (!fetched) {
                                answer(net::Message{m::agree_fetch_reply, encode(FetchAnswer{}), {}});
                                return done();
                              }
                              const auto& part = fetched->bytes;
                              const auto end = fetched->offset + part.size();
                              const auto total = fetched->total.value_or(end);
                              const char* wrong = total > max_value               ? "the value is over the largest value"
                                                  : fetched->past && !fetch.since ? "the store answered past a summary it was not asked for"
                                                  : fetch.offset > total          ? "the offset is past the value"
                                                  : end > total                   ? "the store answered a part past the value's end"
                                                                                  : nullptr;
                              const auto wanted = wrong ? 0 : std::min<uint64_t>(fetch.offset + max_piece, total);
                              if (!wrong && (fetched->offset > fetch.offset || end < wanted)) wrong = "the store answered a part that does not hold the piece";
                              if (wrong) {
                                answer(refusal(wrong));
                                return done();
                              }
                              const auto from_part = static_cast<std::ptrdiff_t>(fetch.offset - fetched->offset);
                              FetchAnswer piece{std::nullopt,
                                                true,
                                                total,
                                                fetch.offset,
                                                Bytes(part.begin() + from_part, part.begin() + from_part + static_cast<std::ptrdiff_t>(wanted - fetch.offset)),
                                                fetched->past};
                              if (fetch.summaries) piece.summary = fetched->summary;
                              answer(net::Message{m::agree_fetch_reply, encode(piece), {}});
                              const auto keeping = weak.lock();
                              const auto keeper = core.lock();
                              if (keeping && keeper && wanted < end) keeper->keep_fetched(keeping, from, fetch, std::move(*fetched), total, charge);
                              done();
                            });
                      });
                      if (!loading) {
                        answer(refusal("this node is stopping"));
                        done();
                      }
                    },
                    stopped},
                   space);
  }

  // A fetch: the value held at exactly the ballot asked, the piece from the offset asked. Read in
  // the space's order with its other requests. What the store answers beyond the piece is kept for
  // the fetch's next pieces (Space::Kept), so the store is asked once per fetch, not once a piece.
  std::optional<net::Message> serve_fetch(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer, bool again) {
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
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    const auto refusal = [](std::string why) {
      return net::Message{m::agree_fetch_reply, encode(FetchAnswer{refusal_of(std::move(why)), false, 0, 0, {}}), {}};
    };
    if (fetch.table != current_fingerprint()) {
      if (defer_unknown(from, fetch.table, message, answer, again)) return std::nullopt;
      return refusal("the sender's slot table (count or genesis set) differs from this node's");
    }
    const auto in_either = [&fetch](const identity::NodeId& node) { return fetch.set.contains(node) || (fetch.to && fetch.to->contains(node)); };
    if (!in_either(self)) return refusal("this node is not in the replica set named");
    if (!in_either(from)) return refusal("the sender is not in the replica set named");
    if (const auto why = unready(*space)) return refusal(*why);
    if (fetch.restart && memory) {
      // Charged before the load, so nothing is held that the ledger does not count while it waits.
      auto wait = std::make_shared<ChargeWait>();
      wait->space = space;
      wait->from = from;
      wait->excess = restart_excess(*space, from, fetch);
      wait->answer = answer;
      wait->refusal = refusal;
      const std::chrono::milliseconds deadline(static_cast<int64_t>(std::min<uint64_t>(fetch.restart->wait_ms, longest_wait_ms)));
      wait->fetch = std::move(fetch);
      if (wait->excess == 0) {
        load_piece(space, from, std::move(wait->fetch), answer, refusal, std::make_shared<std::vector<sched::RetainedMemoryLedger::Lease>>());
        return std::nullopt;
      }
      if (auto now = try_charge(wait, true)) return now;
      if (!wait->over)
        schedule(deadline, [wait] {
          if (!wait->over.exchange(true))
            wait->answer(wait->refusal("waited for retained memory to keep a value for a fetch begun again until the fetch's deadline"));
        });
      return std::nullopt;
    }
    Space::Charge charge;
    if (fetch.restart) charge = std::make_shared<std::vector<sched::RetainedMemoryLedger::Lease>>();
    load_piece(space, from, std::move(fetch), answer, refusal, std::move(charge));
    return std::nullopt;
  }

  // The piece at `fetch`'s offset from what is kept for it, if anything kept holds it. A kept part
  // of the same fetch that does not hold the piece is let go: the fetch has moved past it or back.
  std::optional<FetchAnswer> kept_piece(Space& space, const identity::NodeId& from, const FetchMessage& fetch) {
    contract::Lock lock(space.mutex);
    const auto at = std::find_if(space.kept.begin(), space.kept.end(), [&](const Space::Kept& each) { return each.fetches(from, fetch); });
    if (at == space.kept.end()) return std::nullopt;
    if (fetch.offset < at->fetched.offset || fetch.offset >= at->end()) {
      space.kept.erase(at);
      return std::nullopt;
    }
    const auto wanted = std::min<uint64_t>(fetch.offset + max_piece, at->total);
    if (wanted > at->end()) {
      space.kept.erase(at);
      return std::nullopt;
    }
    const auto& part = at->fetched.bytes;
    const auto from_part = static_cast<std::ptrdiff_t>(fetch.offset - at->fetched.offset);
    FetchAnswer piece{std::nullopt,
                      true,
                      at->total,
                      fetch.offset,
                      Bytes(part.begin() + from_part, part.begin() + from_part + static_cast<std::ptrdiff_t>(wanted - fetch.offset)),
                      at->fetched.past};
    if (fetch.summaries) piece.summary = at->fetched.summary;
    if (wanted == at->end())
      space.kept.erase(at);
    else
      at->asked = time->now();
    return piece;
  }

  // Keeps what a store answered beyond the piece for the fetch's next pieces, in place of anything
  // kept for the same fetch, and arms its idle bound.
  // A fetch begun again (`charge` set) keeps its load past the budget, charging what is past it to the
  // ledger: topped up here if the value grew since its charge, and not kept if the ledger has no room.
  void keep_fetched(const std::shared_ptr<Space>& space, const identity::NodeId& from, const FetchMessage& fetch, AcceptorStore::Fetched fetched,
                    uint64_t total, Space::Charge charge = {}) {
    if (tuning.fetch_keep.count() <= 0) return;
    uint64_t held = 0;
    {
      contract::Lock lock(space->mutex);
      if (space->closed) return;
      std::erase_if(space->kept, [&](const Space::Kept& each) { return each.fetches(from, fetch); });
      for (const auto& each : space->kept) held += each.budgeted();
    }
    const auto size = fetched.bytes.size();
    const uint64_t over = held + size > tuning.fetch_keep_bytes ? std::min<uint64_t>(size, held + size - tuning.fetch_keep_bytes) : 0;
    // Past the budget nothing more is kept: the fetch's next piece asks the store again.
    if (over > 0 && !charge) return;
    if (charge && memory) {
      uint64_t have = 0;
      for (const auto& each : *charge) have += each.bytes();
      if (over > have) {
        auto more = memory->try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::fetch_kept, over - have);
        if (!more) return;
        charge->push_back(std::move(*more));
      }
    }
    uint64_t id = 0;
    {
      contract::Lock lock(space->mutex);
      if (space->closed) return;
      id = ++space->kept_ids;
      space->kept.push_back(
          Space::Kept{from, fetch.slot, fetch.name, fetch.ballot, fetch.since, std::move(fetched), total, time->now(), id, std::move(charge)});
    }
    forget_idle(space, id, tuning.fetch_keep);
  }

  // Lets a kept part go once its fetch has not asked for fetch_keep; asked since, it waits the rest.
  void forget_idle(const std::weak_ptr<Space>& weak, uint64_t id, std::chrono::milliseconds after) {
    schedule(after, [core = weak_from_this(), weak, id] {
      const auto owner = core.lock();
      const auto space = weak.lock();
      if (!owner || !space) return;
      std::chrono::milliseconds rest{0};
      {
        contract::Lock lock(space->mutex);
        const auto at = std::find_if(space->kept.begin(), space->kept.end(), [id](const Space::Kept& each) { return each.id == id; });
        if (at == space->kept.end()) return;
        const auto idle = owner->time->now() - at->asked;
        if (idle >= owner->tuning.fetch_keep) {
          space->kept.erase(at);
          return;
        }
        rest = std::chrono::ceil<std::chrono::milliseconds>(owner->tuning.fetch_keep - idle);
      }
      owner->forget_idle(weak, id, rest);
    });
  }

  // This node's own acceptor, without the network.
  void serve_local(net::MessageType type, net::Bytes payload, Reply done, net::Progress moving) {
    auto shared = std::make_shared<Reply>(std::move(done));
    const auto told = [shared](net::Message message) {
      if (const auto refusal = net::refusal_of(message)) return (*shared)(std::nullopt, Unanswered{refusal->message, refusal->status == 413, true});
      (*shared)(std::move(message.payload), {});
    };
    if (auto now = serve(self, net::Message{type, std::move(payload), {}}, told, std::move(moving))) told(std::move(*now));
  }

  // `silence`: how long the call may move nothing before the peer counts as silent; zero, only the deadline.
  // `moving`: noted as it moves, and by this node's own acceptor as by a peer's.
  // `as`: the class it and its answer travel in.
  // Returned: what gives it up, as Agreement::Call's; nothing for this node's own acceptor.
  contract::Cancel send(const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, Reply done,
                        std::chrono::milliseconds silence = {}, net::Progress moving = {}, sched::WorkClass as = sched::WorkClass::control) {
    // Under the hold, as into_store(): one sent from a store call already under it is not held twice.
    if (holds()) return send_held(to, type, std::move(payload), deadline, std::move(done), silence, std::move(moving), as);
    contract::ReadLock lock(lifetime);
    if (closed) {
      done(std::nullopt, "the node is stopping");
      return [] {};
    }
    const Hold held(this);
    return send_held(to, type, std::move(payload), deadline, std::move(done), silence, std::move(moving), as);
  }
  contract::Cancel send_held(const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds deadline, Reply done,
                             std::chrono::milliseconds silence, net::Progress moving, sched::WorkClass as) {
    if (ending) {
      done(std::nullopt, "the node is stopping");
    } else if (to == self) {
      serve_local(type, std::move(payload), std::move(done), std::move(moving));
    } else {
      const InPort in(this);
      return call(to, type, std::move(payload), deadline, silence, std::move(moving), as, std::move(done));
    }
    return [] {};
  }

  // The inline bound for notices this node sends (agree.notice_inline), and the most it sends or
  // takes inline (agree.notice_ceiling).
  std::atomic<size_t> notice_inline{default_notice_inline};
  std::atomic<size_t> notice_ceiling{max_notice_inline};

  // After a commit: one notice per register it altered, to each replica of its set that asks for
  // the space's notices, this node included. Never retried, never waited on.
  void notify(const std::string& space, Slot slot, const Attempt& committed) {
    if (committed.prepare().to) return;
    const auto& names = committed.prepare().names;
    const auto& changed_at = committed.changed_at();
    const auto& previous = committed.previous_changed_at();
    if (names.empty() || changed_at.size() != names.size() || previous.size() != names.size()) return;
    const auto& adopted = committed.adopted();
    const auto adopted_at = [&adopted](size_t i) { return i < adopted.size() && adopted[i]; };
    // A read, or a decline, alters nothing, unless it chose what no notice told of.
    const bool alters = !committed.read_only() && !committed.declined_change();
    if (!alters && std::none_of(adopted.begin(), adopted.end(), [](uint8_t each) { return each != 0; })) return;
    const auto published_by = published(Agreement::notice_advert(space));
    if (!published_by) return;
    std::vector<std::pair<identity::NodeId, bool>> asking;
    for (const auto& [node, value] : *published_by)
      if (committed.prepare().set.contains(node)) asking.emplace_back(node, !value.empty() && value[0] >= notice_advert_fields);
    if (asking.empty()) return;
    const auto bound = notice_inline.load(std::memory_order_relaxed);
    const auto values = committed.is_deltas() ? std::vector<std::optional<Bytes>>{} : committed.values();
    // Each name whose base held a transaction's intent that this commit took away: that transaction.
    const auto& intents = committed.base_intents();
    std::vector<std::optional<TxnId>> resolves(names.size());
    std::map<TxnId, uint32_t> counts;
    for (size_t i = 0; i < names.size() && i < intents.size() && i < values.size(); ++i) {
      if (intents[i].empty()) continue;
      TxnId id;
      std::copy(intents[i].begin(), intents[i].end(), id.bytes.begin());
      // Still locked by it, or by a lock this build cannot read: not resolved here.
      if (values[i] && is_intent(*values[i])) try {
          if (const auto still = decode_intent(*values[i]); !still || still->id == id) continue;
        } catch (const std::runtime_error&) {
          continue;
        }
      resolves[i] = id;
      ++counts[id];
    }
    for (size_t i = 0; i < names.size(); ++i) {
      // A transaction's record is Dannan's own.
      const bool orphan = adopted_at(i);
      if ((changed_at[i] == previous[i] && !orphan) || is_reserved(names[i])) continue;
      if (!alters && !orphan) continue;
      Notice notice;
      notice.space = space;
      notice.slot = slot;
      notice.name = names[i];
      notice.version = version_of(changed_at[i]);
      // Adopted: other receivers may hold it already, so it is told as a repair, applied if newer.
      if (!previous[i].zero() && !orphan) notice.previous = version_of(previous[i]);
      notice.repair = orphan;
      if (i < values.size()) {
        notice.deleted = !values[i];
        if (values[i] && values[i]->size() <= bound) notice.value = values[i];
      }
      const auto plain = encode_notice(notice);
      std::optional<net::Bytes> with;
      if (resolves[i]) {
        notice.resolved_txn = resolves[i];
        notice.resolved_count = counts[*resolves[i]];
        with = encode_notice(notice);
      }
      for (const auto& [node, fields] : asking)
        send(node, net::message::agree_notice, with && fields ? *with : plain, tuning.notice_wait, [](std::optional<net::Bytes>, Unanswered) {});
    }
  }

  // A notice from a proposer: handed to the space's handler, answered at once.
  std::optional<net::Message> receive_notice(const identity::NodeId& from, const net::Message& message) {
    Notice notice;
    try {
      notice = decode_notice(message.payload, notice_ceiling.load(std::memory_order_relaxed));
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    if (notice.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(notice.slot) + " is past this cluster's table");
    const auto space = find(notice.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + notice.space);
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (space->options.on_committed) {
      if (space->entropy && !notice.repair) space->entropy->told(notice);
      const auto at = space->options.executor ? space->options.executor : space->executor;
      asio::post(at, [handler = space->options.on_committed, notice = std::move(notice)]() mutable { handler(std::move(notice)); });
    }
    return net::Message{net::message::ok, {}, {}};
  }

  // A page of a slot's names, read from the store a page at a time. Answered later, once the store has loaded.
  std::optional<net::Message> serve_names(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer, bool again) {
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
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (request.table != current_fingerprint()) {
      if (defer_unknown(from, request.table, message, answer, again)) return std::nullopt;
      return refused("the sender's slot table (count or genesis set) differs from this node's");
    }
    if (const auto why = unready(*space)) return refused(*why);
    // One past the page, to know whether names lie past it. A name of an older set than the slot is served by is no
    // name of the slot's.
    const auto after = request.after;
    gather(std::make_shared<Gathering>(Gathering{
               space->store,
               request.slot,
               {},
               size_t{request.limit} + 1,
               [](const SlotState& record, const Name&, const AcceptorState& state) { return counts_for(state, record.served ? record.served->version : 0); },
               [request, answer, space, refused](std::optional<Held> gathered) {
                 if (!gathered) return answer(refused("this node is stopping"));
                 const auto& held = *gathered;
                 NamesAnswer out;
                 out.served = held.slot.served;
                 out.pending = held.slot.served && held.slot.pending_from;
                 if (out.pending) out.pending_from = held.slot.pending_from;
                 // Bounded by count and by bytes, so a page of long names stays one message.
                 size_t bytes = 0;
                 for (size_t i = 0; i < held.names.size(); ++i) {
                   if (out.names.size() >= request.limit || (!out.names.empty() && bytes + held.names[i].size() > max_piece)) {
                     out.more = true;
                     break;
                   }
                   bytes += held.names[i].size() + 48;
                   out.names.push_back(held.names[i]);
                   out.changed_at.push_back(held.states[i].changed_at);
                   out.has_value.push_back(holds_value(held.states[i]) ? 1 : 0);
                 }
                 {
                   contract::Lock lock(space->owed.mutex);
                   if (space->owed.leaving.contains(request.slot))
                     for (const auto& name : out.names) out.on_its_way.push_back(space->owed.on_its_way(request.slot, name) ? 1 : 0);
                 }
                 answer(net::Message{net::message::agree_names_reply, encode(out), {}});
               },
               through()}),
           after);
    return std::nullopt;
  }

  // Whether this node's acceptors of `space` can check a prefix guard.
  // Asked under the hold; a node ending checks none.
  bool checks_prefixes(const Space& space) {
    bool keeps = false;
    return hash != nullptr && into_store([&] { keeps = space.store->keeps_stamp_floor(); }) && keeps;
  }

  // A page of what this acceptor holds under a prefix: it promises nothing and changes nothing.
  std::optional<net::Message> serve_prefix(const identity::NodeId& from, const net::Message& message, std::function<void(net::Message)> answer, bool again) {
    PrefixMessage request;
    try {
      request = decode_prefix(message.payload);
    } catch (const net::DecodeError& error) {
      return net::error_reply(400, "invalid_request", error.what());
    }
    const auto refused = [](std::string why) {
      PrefixAnswer out;
      out.refused = refusal_of(std::move(why));
      return net::Message{net::message::agree_prefix_reply, encode(out), {}};
    };
    if (request.slot >= table.slots) return net::error_reply(400, "invalid_request", "slot " + std::to_string(request.slot) + " is past this cluster's table");
    const auto space = find(request.space);
    if (!space) return net::error_reply(404, "no_space", "this node serves no space " + request.space);
    if (auto gone = going()) return *gone;
    if (from != self && !capable(from, space->capability)) return net::error_reply(403, "not_permitted", "the sender does not advertise " + space->capability);
    if (request.table != current_fingerprint()) {
      if (defer_unknown(from, request.table, message, answer, again)) return std::nullopt;
      return refused("the sender's slot table (count or genesis set) differs from this node's");
    }
    if (const auto why = unready(*space)) return refused(*why);
    if (!checks_prefixes(*space)) return refused("this acceptor checks no prefix guard");
    // One past the page, to know whether names lie past it; only names a revision counts.
    const auto after = request.after;
    const auto first_set = current_genesis();
    const auto slot = request.slot;
    const size_t enough = size_t{request.limit} + 1;
    Bytes of = request.prefix;
    gather(std::make_shared<Gathering>(
               Gathering{space->store, slot, std::move(of), enough,
                         [first_set](const SlotState& record, const Name& name, const AcceptorState& state) {
                           return !state.accepted.zero() && counts_for(state, record.served.value_or(first_set).version) && !is_reserved(name);
                         },
                         [request = std::move(request), first_set, answer, refused](std::optional<Held> gathered) {
                           if (!gathered) return answer(refused("this node is stopping"));
                           const auto& loaded = *gathered;
                           PrefixAnswer out;
                           out.served = loaded.slot.served;
                           if (out.served) out.pending_from = loaded.slot.pending_from;
                           const auto serving = out.served.value_or(first_set);
                           if (serving != request.set) {
                             out.refused = refusal_of("the slot is served by another set here");
                             out.refused->serving = out.served;
                             return answer(net::Message{net::message::agree_prefix_reply, encode(out), {}});
                           }
                           auto held = held_under(loaded, serving.version);
                           out.held.forget_floor = held.forget_floor;
                           // Bounded by count and by bytes, so a page of long names stays one message.
                           size_t bytes = 0;
                           for (auto& entry : held.entries) {
                             if (request.after && !name_before(*request.after, entry.name)) continue;
                             if (out.held.entries.size() >= request.limit || (!out.held.entries.empty() && bytes + entry.name.size() > max_piece)) {
                               out.more = true;
                               break;
                             }
                             bytes += entry.name.size() + 96;
                             out.held.entries.push_back(std::move(entry));
                           }
                           answer(net::Message{net::message::agree_prefix_reply, encode(out), {}});
                         },
                         through()}),
           after);
    return std::nullopt;
  }

  // Every node's advert `key`, by node. None without adverts, and none once the owner has gone.
  std::optional<std::vector<std::pair<identity::NodeId, net::Bytes>>> published(const std::string& key) const {
    contract::ReadLock lock(lifetime);
    if (closed || ending || !adverts) return std::nullopt;
    const InPort in(this);
    return adverts(key);
  }

  // The answer of a node that is going, asked ahead of who asks (the stop order's row 10): the reason is this node's
  // stop, never the sender's capability, and a peer takes it as it took the 403 it met before, as a node unanswered.
  std::optional<net::Message> going() const {
    contract::ReadLock lock(lifetime);
    if (closed || ending) return net::error_reply(503, "stopping", "this node is stopping");
    return std::nullopt;
  }

  // Whether `node` advertises `capability`: nobody does once the owner has gone.
  bool capable(const identity::NodeId& node, const std::string& capability) const {
    contract::ReadLock lock(lifetime);
    if (closed || ending) return false;
    const InPort in(this);
    return advertises(node, capability);
  }

  // Whether this node asks for `space`'s notices, in its advert.
  void advertise_notices(const std::string& space, bool on) {
    contract::Lock lock(publishing);
    if (!may_publish || !publish || ending) return;
    const InPort in(this);
    publish(Agreement::notice_advert(space), on ? std::optional<net::Bytes>(net::Bytes{notice_advert_fields}) : std::nullopt);
  }

  // What this node's acceptors of `space` do, in its advert while it serves the space: they check guards,
  // and tag each fetched piece with its version's summary; and, where `stamps`, its store keeps the stamp floor.
  void advertise_serving(const std::string& space, bool on, bool stamps, bool prefixes) {
    contract::Lock lock(publishing);
    if (!may_publish || !publish || ending) return;
    const InPort in(this);
    const auto value = on ? std::optional<net::Bytes>(net::Bytes{1}) : std::nullopt;
    publish(Agreement::guards_advert(space), value);
    publish(Agreement::summaries_advert(space), value);
    publish(Agreement::stamps_advert(space), stamps ? value : std::nullopt);
    publish(Agreement::prefix_advert(space), prefixes ? value : std::nullopt);
  }

  // Whether `node`'s acceptors of `space` tag fetched pieces with summaries: this node's own do.
  bool summaries_served(const std::string& space, const identity::NodeId& node) const {
    if (node == self) return true;
    const auto published_by = published(Agreement::summaries_advert(space));
    return published_by && std::any_of(published_by->begin(), published_by->end(), [&](const auto& each) { return each.first == node; });
  }

  // Whether every node of `set` says its acceptors of `space` check guards. Without adverts nothing can
  // say so.
  bool guards_served(const std::string& space, const ReplicaSet& set) const { return all_publish(Agreement::guards_advert(space), set.nodes); }

  // Whether every one of `nodes` says its store of `space` keeps the stamp floor, as their adverts are now.
  bool stamps_served(const std::string& space, const std::vector<identity::NodeId>& nodes) const { return all_publish(Agreement::stamps_advert(space), nodes); }

  // Whether every node of `set` says its acceptors of `space` check a prefix guard.
  bool prefixes_served(const std::string& space, const ReplicaSet& set) const { return all_publish(Agreement::prefix_advert(space), set.nodes); }

  bool all_publish(const std::string& advert, const std::vector<identity::NodeId>& nodes) const {
    const auto published_by = published(advert);
    if (!published_by) return false;
    std::set<identity::NodeId> publishing_nodes;
    for (const auto& [node, value] : *published_by) publishing_nodes.insert(node);
    return std::all_of(nodes.begin(), nodes.end(), [&](const identity::NodeId& node) { return publishing_nodes.contains(node); });
  }
};

thread_local const Agreement::Core::InPort* Agreement::Core::InPort::top = nullptr;
thread_local const Agreement::Core::Hold* Agreement::Core::Hold::top = nullptr;

namespace {

// What one acceptor told of a prefix.
struct PrefixTold {
  // All it holds under it; none: it did not tell, for `why`.
  std::optional<PrefixHeld> held;
  // Whether the move that brought the slot to its set was still open there.
  bool pending = false;
  // Not told, as another set serves the slot there: that set.
  std::optional<ReplicaSet> serving;
  std::string why;
};

// The pages under a prefix of one acceptor, one after another, each asked on `steps`, where `done` is told once.
// `round`: how long a page may move nothing.
template <typename SharedCore>
void ask_prefix(const SharedCore& core, const identity::NodeId& node, PrefixMessage ask, contract::TimePoint until, std::chrono::milliseconds round,
                asio::any_io_executor steps, net::Progress moving, std::function<void(PrefixTold)> done, PrefixTold so_far = {}) {
  const auto left = std::max(std::chrono::ceil<std::chrono::milliseconds>(until - core->time->now()), std::chrono::milliseconds(1));
  auto request = encode(ask);
  core->send(
      node, net::message::agree_prefix, std::move(request), left,
      [core, node, ask = std::move(ask), until, round, steps, moving, done = std::move(done), so_far = std::move(so_far)](std::optional<net::Bytes> answer,
                                                                                                                          Unanswered unanswered) mutable {
        // What is gathered so far is moved on, never copied: a copy a page makes n names cost n * n / page.
        asio::post(steps, [core, node, ask = std::move(ask), until, round, steps, moving = std::move(moving), done = std::move(done), told = std::move(so_far),
                           answer = std::move(answer), unanswered = std::move(unanswered)]() mutable {
          const auto untold = [&done](std::string why, std::optional<ReplicaSet> serving = std::nullopt) {
            PrefixTold out;
            out.serving = std::move(serving);
            out.why = std::move(why);
            done(std::move(out));
          };
          if (!answer) return untold(unanswered.why);
          PrefixAnswer page;
          try {
            page = decode_prefix_answer(*answer);
          } catch (const net::DecodeError& error) {
            return untold(error.what());
          }
          if (page.refused) return untold(page.refused->why, page.refused->serving);
          auto& entries = page.held.entries;
          // A page that tells nothing past the last would be asked for for ever; an empty one with more to come does not decode.
          if (ask.after && !entries.empty() && !name_before(*ask.after, entries.front().name))
            return untold("a page of the prefix went no further than the last");
          // The floor of the first page: a name created and forgotten between two pages must alter the revision.
          if (!told.held) {
            told.held.emplace();
            told.held->forget_floor = page.held.forget_floor;
          }
          told.pending = told.pending || page.pending_from.has_value();
          if (page.more) ask.after = entries.back().name;
          std::move(entries.begin(), entries.end(), std::back_inserter(told.held->entries));
          if (!page.more) return done(std::move(told));
          if (core->time->now() >= until) return untold("the prefix was not told within the deadline");
          ask_prefix(core, node, std::move(ask), until, round, steps, std::move(moving), std::move(done), std::move(told));
        });
      },
      round, moving);
}

}  // namespace

// One change or transfer, retried until committed, refused for its set, or out of time. A
// change that finds a transfer to its set unfinished finishes it first.
struct Agreement::Run : std::enable_shared_from_this<Run> {
  // Makes the run's own attempt under a ballot.
  using Make = std::function<Attempt(Ballot)>;

  // A run let go unanswered ends as stopped (0.16.0): one whose wait, brought forward by its agreement's
  // end, was destroyed with an executor that never ran again. The answer goes to the caller's executor.
  ~Run() {
    if (finished || !done) return;
    Outcome out = evidence();
    out.why = "the node is stopping";
    try {
      asio::post(reply, [done = std::move(done), out = std::move(out)] { done(out); });
    } catch (...) {
      // Nothing to answer with: the caller's executor cannot take it.
    }
  }

  std::shared_ptr<Core> core;
  asio::strand<asio::any_io_executor> strand;
  std::string space;
  Slot slot;
  Make make;
  // A plain change's: its first try on the fast path, when this node's last commit of its
  // names is cached; and what its commit leaves in the cache.
  std::function<std::optional<Attempt>()> make_fast;
  std::function<void(const Attempt&, const Ballot& reserved)> on_commit;
  // Forgets what a commit left there, so that the next change of the names goes the full way.
  std::function<void()> forget_last;
  // An acceptor refused this run's fast accept as behind it: the others may commit without it, and it would refuse every
  // fast accept after, so the fast path is left until a full round has brought it up.
  bool left_behind = false;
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
    // A stamped change's stamp, which a later attempt that finds this accept in the values commits with it.
    std::optional<uint64_t> stamp{};
  };
  std::vector<Sent> sent;
  // A stamped change's (0.16.0): the hosted clock, the lowest stamp of each attempt; and the highest floor a refusal of
  // a stamp told, which the next attempt stamps above.
  std::function<uint64_t()> stamp_now;
  uint64_t stamp_refused = 0;
  // The stamp the committed change carries: its own attempt's, or the earlier accept's it found in the values.
  std::optional<uint64_t> committed_stamp() const {
    if (attempt->stamp()) return attempt->stamp();
    if (const auto& found = attempt->found_own())
      for (const auto& each : sent)
        if (each.ballot == *found) return each.stamp;
    return std::nullopt;
  }
  // The stamp the slot's floor is raised to, zero to ask for it alone: never below what an accept of this run
  // already sent raised it to, as a retry may find that accept in its bases and not make the change again.
  std::optional<uint64_t> raise;
  // A change guarded by a prefix; and what was under it before this run's first accept, so that a retry that finds that accept
  // judges the prefix as it was without it.
  std::optional<PrefixGuard> prefix;
  std::optional<std::vector<PrefixEntry>> prefix_before;

  // Before the attempt is sent. Looked at for each attempt, as a node's store may have changed since the last. A
  // transfer always carries the floors, asking each node whose store keeps them: the others are sent no such field.
  // A plain call asks too, as a name forgotten reads as the forget floor.
  void raise_stamps() {
    if (attempt->prepare().to)
      attempt->raise_stamp(0);
    else if (core->stamps_served(space, attempt->recipients()))
      attempt->raise_stamp(raise.value_or(0));
  }
  // `request`, a prepare or an accept, as `node` is sent it: a transfer's, as its advert is now.
  template <typename Request>
  Request told_of_floor(const identity::NodeId& node, Request request) const {
    if (request.to && !core->stamps_served(space, {node})) request.raise_stamp.reset();
    return request;
  }

  // The accepts an acceptor may have taken, for the attempt's own().
  std::vector<std::pair<Ballot, Bytes>> may_be_taken() const {
    std::vector<std::pair<Ballot, Bytes>> out;
    for (const auto& each : sent)
      if (!each.took.empty() || each.refused.size() < each.recipients) out.emplace_back(each.ballot, each.result);
    return out;
  }
  // Whether the answers still to come to the accept last sent may show that nobody took it.
  bool may_be_cleared() const { return outstanding > 0 && !sent.empty() && sent.back().generation == generation && sent.back().took.empty(); }
  // Refused for another set, and waiting only for those answers; each comes or is given up within its round.
  bool accounting = false;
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
  // Told on `reply`, once: whether more than half of the set holds what committed, when every recipient has answered or been given up.
  std::function<void(bool)> spread;
  // Shared with the accepts of a finished transfer it has given way from.
  std::shared_ptr<Attempt> attempt;
  // An unfinished transfer being finished before the run's own attempt: from, to.
  std::optional<std::pair<ReplicaSet, ReplicaSet>> finishing;
  // Noted as the run's calls move: a forwarder's operation's, else it counts nothing.
  net::Progress moving;
  // The class its prepares, fetches and accepts travel in, and their answers: a settle is always control's.
  sched::WorkClass as = sched::WorkClass::control;
  // Whether a transfer found unfinished from the run's own set is finished too (a catch-up's).
  bool finish_moves = false;
  uint32_t finished_transfers = 0;
  uint64_t generation = 0;
  // When the current attempt began.
  contract::TimePoint began{};
  size_t outstanding = 0;
  // An accept whose call has not ended. It lives to the run's deadline, past its attempt and past the change's end: a dial
  // or an acceptor slower than a round is no reason to take the value back.
  struct Sending {
    uint64_t generation;
    identity::NodeId node;
    net::Progress moved;
    uint64_t seen = 0;
    // When it was sent or last seen to have moved, and how long it may then move nothing before its attempt goes on without it.
    contract::TimePoint since{};
    std::chrono::milliseconds round{0};
    // Gone on without: no longer in `outstanding`, though its answer still counts.
    bool quiet = false;
    contract::Cancel cancel;
    // A finished transfer's, whose attempt has given way to the next: what its answers settle.
    struct Owes {
      ReplicaSet from;
      ReplicaSet to;
      std::vector<identity::NodeId> held;
      size_t left = 0;
      uint64_t note = 0;
    };
    std::shared_ptr<Owes> owes;
    // Such a transfer's attempt, which answers a node that asks for names whole.
    std::shared_ptr<Attempt> of;
    // To another member of an even set: told to whoever looks the slot through.
    std::unique_ptr<Space::Leaving> leaving;
    // Not sent yet: a finished transfer's is still on its way there.
    bool held_back = false;
    // Its node has promised above it since, and refuses it.
    bool outbid = false;
  };
  std::vector<std::shared_ptr<Sending>> sending;
  // The accepts of finished transfers still on their way. They may carry what the run's own would, so a node is sent nothing
  // beside one: a large value goes there once.
  std::vector<std::shared_ptr<Sending>> coming;
  // The wait for the next of them to have been quiet for its round.
  contract::Cancel quiet_wait;
  // The note of what this run's commit left owed while its accepts are on their way.
  std::optional<uint64_t> owing;
  // The current attempt's recipients that refused its prepare or its accept for good.
  std::set<identity::NodeId> standing;
  std::string standing_why;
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

  bool late() const { return core->time->now() >= deadline; }

  // How long this attempt waits for the answers to its prepares, accepts and fetches: the first round's,
  // doubled with each attempt up to the tuning's doublings, never past the deadline. A silent acceptor then counts as not
  // answering, so the attempt retries, or a fetch moves to the next holder, rather than waiting
  // on it until the deadline. A prepare or a fetch is given up then, as the next asks the same again; an accept never is.
  std::chrono::milliseconds round() const {
    const auto doublings = std::min<uint32_t>(attempts > 0 ? attempts - 1 : 0, core->tuning.round_doublings);
    return std::min(core->tuning.first_round * (int64_t{1} << doublings), left());
  }

  // What the deadline's wait holds: the run until it finishes, then nothing, and the wait taken back then (0.16.0). One
  // holding the run weakly would let go a run nothing else holds, one whose peers' questions were dropped, before the
  // deadline could answer it. Touched on the strand only, which it keeps, so the wait holds the Watch and nothing else.
  // The wait alone owns it: a run owning it too would own itself, and outlive a node that stops with its waits unrun.
  struct Watch {
    std::shared_ptr<Run> run;
    asio::strand<asio::any_io_executor> strand;
    contract::Cancel cancel;
  };
  std::weak_ptr<Watch> watch;

  // The deadline on the injected time, through the core's schedule.
  void arm_watch() {
    const auto remaining = std::max(std::chrono::ceil<std::chrono::milliseconds>(deadline - core->time->now()), std::chrono::milliseconds(0));
    auto waiting = watch.lock();
    if (!waiting) {
      waiting = std::make_shared<Watch>(Watch{nullptr, strand, {}});
      watch = waiting;
    }
    waiting->run = shared_from_this();
    auto& cancel = waiting->cancel;
    cancel = core->schedule(remaining, [held = waiting] {
      asio::post(held->strand, [held] {
        const auto self = held->run;
        if (!self || self->finished) return;
        // Brought forward by the agreement's end (0.16.0): the run ends as stopped, never as timed out.
        if (self->core->stopped()) return self->fail("the node is stopping", false);
        if (self->late()) return self->fail(self->attempt ? self->attempt->why() : std::string(), true);
        self->arm_watch();
      });
    });
  }

  // A finished run is let go by its wait, in a turn of its own, so nothing of it is on the stack when it goes, and the
  // wait is taken back.
  void let_watch_go() {
    if (auto waiting = watch.lock())
      asio::post(strand, [held = std::move(waiting)] {
        held->run.reset();
        if (const auto cancel = std::exchange(held->cancel, nullptr)) cancel();
      });
  }

  // The owner's change and its reduction run within `step`: what one throws fails its change and
  // goes no further. Whether it went through.
  template <typename Step>
  bool ran(Step&& step) {
    try {
      step();
      return true;
    } catch (const std::exception& error) {
      fail(std::string("the change failed: ") + error.what(), false);
    } catch (...) {
      fail("the change failed", false);
    }
    return false;
  }

  void begin(uint64_t above) {
    if (finished) return;
    if (raise && attempt && !attempt->prepare().to && attempt->accept()) raise = std::max(*raise, attempt->accept()->raise_stamp.value_or(0));
    if (attempt) stamp_refused = std::max(stamp_refused, attempt->stamp_refused());
    if (late()) return fail(attempt ? attempt->why() : std::string(), true);
    stop_quiet_wait();
    ++generation;
    ++attempts;
    began = core->time->now();
    fetches_started.clear();
    standing.clear();
    const auto ballot = core->next_ballot(above);
    // The first try of a plain change whose names this node committed last: one round.
    if (!finishing && attempts == 1 && make_fast) {
      std::optional<Attempt> fast;
      if (!ran([&] { fast = make_fast(); })) return;
      if (fast) {
        attempt = std::make_shared<Attempt>(std::move(*fast));
        // A value-less change may decline before anything is sent.
        if (!attempt->accept()) return settle_or_retry();
        raise_stamps();
        return send_accept(*attempt->accept());
      }
    }
    attempt = std::make_shared<Attempt>(finishing ? Attempt::transfer(finishing->first, finishing->second, slot, ballot) : make(ballot));
    if (attempt->is_stamped()) {
      const auto above_refused = stamp_refused + (stamp_refused < std::numeric_limits<uint64_t>::max() ? 1 : 0);
      if (!ran([&] { attempt->stamp_from(std::max(stamp_now(), above_refused)); })) return;
    }
    if (!attempt->prepare().to) attempt->own(may_be_taken());
    if (!attempt->prepare().to && prefix)
      attempt->guard_prefix(
          *prefix, [core = core, under = prefix->prefix, slot = slot](const PrefixHeld& held) { return revision(*core->hash, under, slot, held); },
          prefix_before);
    // No answer carries a value; the bases are fetched, from this node's own acceptor when it
    // holds them.
    attempt->value_less();
    raise_stamps();
    outstanding = attempt->recipients().size();
    const auto request = encode(PrepareMessage{space, attempt->prepare(), core->current_fingerprint()});
    const bool mixed = attempt->prepare().to && !core->stamps_served(space, attempt->recipients());
    for (const auto& node : attempt->recipients())
      // An acceptor still keeping its promise says so (0.16.0): the round bounds only one that moves nothing.
      core->send(
          node, net::message::agree_prepare,
          mixed ? encode(PrepareMessage{space, told_of_floor(node, attempt->prepare()), core->current_fingerprint()}) : request, std::min(left(), promise_life),
          [self = shared_from_this(), at = generation, node](std::optional<net::Bytes> answer, Unanswered unanswered) {
            asio::post(self->strand,
                       [self, at, node, answer = std::move(answer), unanswered = std::move(unanswered)] { self->prepared(at, node, answer, unanswered); });
          },
          round(), moving, as);
  }

  void prepared(uint64_t at, const identity::NodeId& node, const std::optional<net::Bytes>& answer, const Unanswered& unanswered) {
    if (still_coming(node)) outbid(at, node, answer);
    if (at != generation) return;
    if (finished || attempt->phase() != Attempt::Phase::preparing) return promised_late(node, answer);
    // Only while preparing: told later, it says nothing of the accept already sent there.
    if (!answer && unanswered.standing) stands(node, unanswered.why);
    // Judged as the answer is handled, not as it was sent: a process held up may find both long past.
    const auto now = core->time->now();
    if (now >= deadline) return fail(attempt->why(), true);
    // A promise this old may be one its acceptor has forgotten in a restart.
    if (now - began >= promise_life) return retry(attempt->higher() ? attempt->higher()->counter : 0);
    --outstanding;
    std::optional<PrepareAnswer> decoded;
    if (answer) try {
        decoded = decode_prepare_answer(*answer);
      } catch (const net::DecodeError&) {
      }
    std::optional<Accept> accept;
    if (decoded) {
      // The earlier accepts as now answered: a late refusal may have cleared one since.
      if (!attempt->prepare().to) attempt->own(may_be_taken());
      if (!ran([&] { accept = attempt->on_prepare(node, *decoded); })) return;
    }
    if (attempt->phase() == Attempt::Phase::comparing) return compare();
    promised(accept);
  }

  // A promise of generation `at`, though that one be over: `node` refuses each accept of an earlier one still on its way there.
  void outbid(uint64_t at, const identity::NodeId& node, const std::optional<net::Bytes>& answer) {
    if (!answer) return;
    try {
      if (decode_prepare_answer(*answer).refused) return;
    } catch (const net::DecodeError&) {
      return;
    }
    for (const auto& each : coming)
      if (each->node == node && each->generation < at) each->outbid = true;
  }

  // A promise that came once enough had: not counted, but its node now refuses a finished transfer's accept still on its way. Where it
  // lacks the value, that accept is ended and the one held back behind it goes whole.
  void promised_late(const identity::NodeId& node, const std::optional<net::Bytes>& answer) {
    if (!answer) return;
    try {
      attempt->promised_late(node, decode_prepare_answer(*answer));
    } catch (const net::DecodeError&) {
      return;
    }
    if (attempt->known_lacking(node)) end_coming(node);
  }

  // The promisers' revisions of the guarded prefix differ: each tells all it holds under it, read since it promised.
  void compare() {
    const auto asked = attempt->comparing();
    for (const auto& node : asked)
      ask_prefix(core, node, PrefixMessage{space, core->current_fingerprint(), attempt->prepare().set, slot, prefix->prefix, {}, max_names_page}, deadline,
                 round(), strand, moving, [self = shared_from_this(), at = generation, node](PrefixTold told) { self->compared(at, node, std::move(told)); });
  }

  void compared(uint64_t at, const identity::NodeId& node, PrefixTold told) {
    if (finished || at != generation || attempt->phase() != Attempt::Phase::comparing) return;
    const auto now = core->time->now();
    if (now >= deadline) return fail(attempt->why(), true);
    if (now - began >= promise_life) return retry(attempt->higher() ? attempt->higher()->counter : 0);
    if (!told.held) {
      attempt->untold_prefix("a replica that promised did not tell what it holds under the prefix: " + told.why);
      return settle_or_retry();
    }
    attempt->own(may_be_taken());
    std::optional<Accept> accept;
    if (!ran([&] { accept = attempt->told_prefix(node, std::move(*told.held)); })) return;
    if (attempt->phase() != Attempt::Phase::comparing) promised(accept);
  }

  // What the prepare's answers, and the prefix where it was compared, have come to.
  void promised(const std::optional<Accept>& accept) {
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
    // The summary of the version the first piece came from, where its holder tags pieces (0.16.0).
    std::optional<Bytes> summary;
    // Begun again after a piece of another version, told this total: its first piece asks the holder to load
    // the value once, whole, and keep it for the rest (option A, 2026-12-15).
    std::optional<uint64_t> restart;
    // Why the last holder refused, kept for the reason the fetch gives if every holder fails.
    std::string refused;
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
      attempt->unfetched(fetching->refused.empty() ? std::string("no acceptor holding a base's ballot gave its value")
                                                   : "no acceptor holding a base's ballot gave its value; the last refused: " + fetching->refused);
      return settle_or_retry();
    }
    const auto& prepare = attempt->prepare();
    const auto& holder = fetching->holders[fetching->holder];
    FetchMessage message{space,
                         prepare.set,
                         slot,
                         fetching->key,
                         fetching->ballot,
                         fetching->value.size(),
                         core->current_fingerprint(),
                         fetching->since,
                         prepare.to,
                         core->summaries_served(space, holder)};
    if (fetching->restart && message.summaries && fetching->value.empty())
      message.restart = FetchMessage::Restart{*fetching->restart, static_cast<uint64_t>(std::max<int64_t>(left().count(), 0))};
    const auto request = encode(message);
    // A value moving back is no silence: the round bounds only a holder that moves nothing.
    core->send(
        holder, net::message::agree_fetch, request, left(),
        [self = shared_from_this(), at = generation, fetching](std::optional<net::Bytes> answer, Unanswered) {
          asio::post(self->strand, [self, at, fetching, answer = std::move(answer)] { self->fetched_piece(at, fetching, answer); });
        },
        round(), moving, as);
  }

  void fetched_piece(uint64_t at, const std::shared_ptr<Fetching>& fetching, const std::optional<net::Bytes>& answer) {
    if (finished || at != generation || attempt->phase() != Attempt::Phase::fetching) return;
    if (late()) return fail(attempt->why(), true);
    std::optional<FetchAnswer> piece;
    if (answer) {
      try {
        piece = decode_fetch_answer(*answer);
      } catch (const net::DecodeError&) {
      }
    }
    // A piece of another version than the fetch's first (a merge write outside agreement since, or a holder
    // that tags no pieces after one that did): the fetch starts again from this holder's first piece, so no
    // value joins pieces of two versions.
    if (piece && !piece->refused && piece->held && piece->offset > 0 && piece->offset == fetching->value.size() && piece->summary != fetching->summary) {
      fetching->restart = piece->total;
      fetching->value.clear();
      fetching->total.reset();
      fetching->past = false;
      fetching->summary.reset();
      return fetch_piece(fetching);
    }
    const bool usable = piece && !piece->refused && piece->held && piece->offset == fetching->value.size() &&
                        (!fetching->total || (*fetching->total == piece->total && fetching->past == piece->past)) &&
                        (!piece->piece.empty() || piece->total == piece->offset) && (!piece->past || fetching->since);
    if (!usable) {
      if (piece && piece->refused) fetching->refused = piece->refused->why;
      ++fetching->holder;
      // Past a summary, one holder may answer what lies past it and another the whole value:
      // the next starts from the beginning.
      if (fetching->since) {
        fetching->value.clear();
        fetching->total.reset();
        fetching->past = false;
        fetching->summary.reset();
      }
      return fetch_piece(fetching);
    }
    if (piece->offset == 0) fetching->summary = piece->summary;
    fetching->total = piece->total;
    fetching->past = piece->past;
    fetching->value.insert(fetching->value.end(), piece->piece.begin(), piece->piece.end());
    if (fetching->value.size() < *fetching->total) return fetch_piece(fetching);
    if (!attempt->prepare().to) attempt->own(may_be_taken());
    std::optional<Accept> accept;
    if (!ran([&] { accept = attempt->fetched(fetching->id, std::move(fetching->value), fetching->past); })) return;
    if (accept) return send_accept(*accept);
    // The owner's reduction asked for more, or refused.
    if (attempt->phase() == Attempt::Phase::fetching) return fetch_bases();
    if (attempt->phase() == Attempt::Phase::refused) settle_or_retry();
  }

  void send_accept(Accept accept) {
    // Again here, as the change function has run since: nothing new is sent past the deadline.
    if (late()) return fail(attempt->why(), true);
    // Checked again at the accept: an acceptor that stopped checking guards since the prepare would take it
    // unchecked.
    if (!accept.guards.empty() && !core->guards_served(space, attempt->prepare().set))
      return fail("a replica of the set no longer publishes that it checks guards", false);
    // A guarded transaction's: without the floor, whoever alters a guard's name next could commit below it.
    if (!accept.guards.empty() && raise && (!accept.raise_stamp || !core->stamps_served(space, attempt->prepare().set.nodes)))
      return fail("a replica of the set no longer publishes that its store keeps the stamp floor", false);
    // A stamp is checked against the floor of every acceptor that takes it: one whose store keeps none could not.
    if (accept.stamp && (!accept.raise_stamp || !core->stamps_served(space, attempt->prepare().set.nodes)))
      return fail("a stamped change needs every replica of the set to publish that its store keeps the stamp floor", false);
    // Once the slot is moved to a node that cannot hold its floor, a majority of the new set could answer without it,
    // and a transaction commit below one it follows. A transfer already begun is finished all the same: nothing else
    // could use the slot until it is.
    if (accept.to && !finishing && accept.raise_stamp.value_or(0) > 0)
      for (const auto& node : accept.to->nodes)
        if (!attempt->prepare().set.contains(node) && !core->stamps_served(space, {node}))
          return fail("the slot's transactions need a stamp floor, which the store of joining node " + to_string(node) + " does not keep", false);
    if (accept.prefix && !core->prefixes_served(space, attempt->prepare().set))
      return fail("a replica of the set no longer publishes that it checks a prefix guard", false);
    if (!accept.to && accept.guards.empty() && !accept.prefix) {
      // This node's next ballot, reserved by the acceptors that take this, for the fast path. A guarded
      // change takes no fast path and reserves nothing.
      accept.reserve = core->next_ballot(0);
      reserved = accept.reserve;
    }
    auto made = made_for(attempt->due(), accept);
    // Before any replica takes it, this node's own included: what cannot be sent was committed nowhere.
    if (auto why = unsendable(accept, made)) return fail(std::move(*why), false);
    if (!accept.to) {
      // Remembered, so a later attempt that finds it newest commits it rather than changing it
      // again, and one that cannot tell never changes it twice.
      // A decline's identity accept is not: found by a retry, it would read as this change taken.
      if (accept.prefix && !prefix_before) prefix_before = attempt->prefix_before();
      if (!attempt->declined_change())
        sent.push_back(Sent{accept.ballot, attempt->result(), generation, attempt->recipients().size(), {}, {}, committed_stamp()});
    }
    outstanding = 0;
    send_made(std::move(made));
  }

  using Made = std::vector<std::pair<identity::NodeId, std::shared_ptr<const net::Bytes>>>;

  // Each node's own form of `accept`: the ballot only or a delta where it holds the base, else whole.
  // Every node sent the whole accept as it is shares one encoding.
  Made made_for(const std::vector<identity::NodeId>& nodes, const Accept& accept) const {
    Made out;
    std::shared_ptr<const net::Bytes> whole;
    for (const auto& to : nodes) {
      auto mine = told_of_floor(to, attempt->accept_for(to, accept));
      // Its own form: compact, or without the floor its store cannot hold.
      const bool own = !mine.deltas.empty() || !mine.held.empty() || mine.raise_stamp != accept.raise_stamp;
      if (!own && whole) {
        out.emplace_back(to, whole);
        continue;
      }
      auto message = std::make_shared<const net::Bytes>(encode(AcceptMessage{space, std::move(mine), core->current_fingerprint()}));
      if (!own) whole = message;
      out.emplace_back(to, std::move(message));
    }
    return out;
  }

  // Why `accept` cannot commit: too few of a set it needs can be sent theirs, by AgreementTuning::max_send_bytes.
  // A transfer's joining nodes, sent theirs only once the old set has taken it, are looked at now: a move taken by
  // the old set that the new one can never be sent would hold up every later change of the slot.
  std::optional<std::string> unsendable(const Accept& accept, const Made& made) const {
    std::map<identity::NodeId, size_t> larger;
    const auto look = [&](const Made& each) {
      for (const auto& [to, message] : each)
        if (to != core->self && message->size() > core->tuning.max_send_bytes) larger[to] = message->size();
    };
    look(made);
    if (accept.to) {
      std::vector<identity::NodeId> joining;
      for (const auto& node : accept.to->nodes)
        if (std::none_of(made.begin(), made.end(), [&node](const auto& each) { return each.first == node; })) joining.push_back(node);
      look(made_for(joining, accept));
    }
    const auto stuck = [&larger](const ReplicaSet& set) { return set.may_block([&larger](const identity::NodeId& node) { return larger.contains(node); }); };
    if (larger.empty() || (!stuck(accept.set) && !(accept.to && stuck(*accept.to)))) return std::nullopt;
    size_t most = 0;
    for (const auto& [_, size] : larger) most = std::max(most, size);
    return "too large to send to enough replicas to commit: an accept of " + std::to_string(most) + " bytes, where a message to a peer may take " +
           std::to_string(core->tuning.max_send_bytes) + " (agreement_tuning.max_send_bytes, or session_limits.outbound)";
  }

  // To the recipients the attempt says are due it: a transfer's joining nodes only once the old set
  // has taken it.
  void send_due(const Accept& accept) { send_made(made_for(attempt->due(), accept)); }

  void send_made(Made made) {
    outstanding += made.size();
    for (const auto& [to, message] : made) send_accept_to(to, *message);
    wait_for_quiet();
  }

  // The current attempt's accept, in `to`'s own form. Its call is bounded by the run's deadline alone, never by the round.
  void send_accept_to(const identity::NodeId& to, net::Bytes request) {
    // An earlier attempt's still on its way there is superseded: no acceptor needs both, and a large value waits at its
    // sender once.
    for (auto it = sending.begin(); it != sending.end();) {
      if ((*it)->node != to || (*it)->generation == generation) {
        ++it;
        continue;
      }
      const auto older = *it;
      it = sending.erase(it);
      if (older->held_back)
        never_sent(*older);
      else
        older->cancel();
    }
    auto mine = std::make_shared<Sending>();
    mine->generation = generation;
    mine->node = to;
    mine->moved = net::Progress::counted_under(moving);
    mine->since = core->time->now();
    mine->round = round();
    if (to != core->self && owed_set().nodes.size() % 2 == 0)
      if (const auto served = core->find(space)) mine->leaving = std::make_unique<Space::Leaving>(served, slot, attempt->names());
    sending.push_back(mine);
    // One heard lacking a value promised above the finished transfer's ballot, so it would refuse that accept: ended, not waited for.
    const bool lacking = attempt->known_lacking(to);
    if (lacking) end_coming(to);
    mine->held_back = !lacking && still_coming(to);
    if (!mine->held_back) send_now(mine, std::move(request));
  }

  bool still_coming(const identity::NodeId& to) const {
    return std::any_of(coming.begin(), coming.end(), [&to](const auto& each) { return each->node == to; });
  }

  // Each settles what it left owed as its call ends.
  void end_coming(const identity::NodeId& to) {
    const auto each_one = coming;
    for (const auto& each : each_one)
      if (each->node == to) each->cancel();
  }

  // `mine`, held back, is given up: its node never had it, so it was taken nowhere there.
  void never_sent(const Sending& mine) {
    for (auto& each : sent)
      if (each.generation == mine.generation) each.refused.insert(mine.node);
  }

  // The last of the finished transfers' accepts to `node` has ended, taken or not: what was held back for it is sent. Not once its attempt has given way or
  // failed, or no time is left.
  void send_held_back(const identity::NodeId& node) {
    if (still_coming(node)) return;
    const auto at = std::find_if(sending.begin(), sending.end(), [&node](const auto& each) { return each->held_back && each->node == node; });
    if (at == sending.end()) return;
    const auto mine = *at;
    if (mine->generation != generation || (finished && attempt->phase() != Attempt::Phase::committed) || late() || core->stopped()) {
      never_sent(*mine);
      return accepted(mine, std::nullopt);
    }
    auto accept = attempt->accept_for(node, *attempt->accept());
    if (!accept.to) accept.reserve = reserved;
    mine->held_back = false;
    mine->since = core->time->now();
    send_now(mine, encode(AcceptMessage{space, told_of_floor(node, std::move(accept)), core->current_fingerprint()}));
    wait_for_quiet();
  }

  void send_now(const std::shared_ptr<Sending>& mine, net::Bytes request) {
    // The answer comes in a turn of its own, so `cancel` is set before it.
    mine->cancel = core->send(
        mine->node, net::message::agree_accept, std::move(request), left(),
        [self = shared_from_this(), mine](std::optional<net::Bytes> replied, Unanswered unanswered) {
          asio::post(self->strand, [self, mine, replied = std::move(replied), unanswered = std::move(unanswered)] {
            if (!replied && unanswered.standing) self->refused_for_good(mine->generation, mine->node, std::move(unanswered.why));
            self->accepted(mine, replied);
          });
        },
        {}, mine->moved, as);
  }

  bool waited_for(const Sending& each) const { return each.generation == generation && !each.quiet; }

  void stop_quiet_wait() {
    if (const auto cancel = std::exchange(quiet_wait, nullptr)) cancel();
  }

  // Waits for the first of the current attempt's accepts to have been quiet for its round. The wait holds the run weakly:
  // the deadline's wait keeps it until it finishes, and its accepts' completions after.
  void wait_for_quiet() {
    stop_quiet_wait();
    std::optional<contract::TimePoint> first;
    for (const auto& each : sending)
      if (waited_for(*each)) first = first ? std::min(*first, each->since + each->round) : each->since + each->round;
    if (!first) return;
    const auto wait = std::max(std::chrono::ceil<std::chrono::milliseconds>(*first - core->time->now()), std::chrono::milliseconds(0));
    quiet_wait = core->schedule(wait, [weak = weak_from_this(), at = generation] {
      if (const auto self = weak.lock())
        asio::post(self->strand, [self, at] {
          if (at == self->generation) self->go_on_without_quiet();
        });
    });
  }

  // The current attempt goes on without each accept that has moved nothing for its round, as if it had no answer. The accept
  // itself is left on its way.
  void go_on_without_quiet() {
    const auto now = core->time->now();
    // As the agreement ends its waits are brought forward, and nothing is waited for again.
    const bool stopping = core->stopped();
    bool any = false;
    for (const auto& each : sending) {
      if (!waited_for(*each)) continue;
      if (const auto count = each->moved.count(); count != each->seen) {
        each->seen = count;
        each->since = now;
      }
      if (!stopping && now < each->since + each->round) continue;
      each->quiet = true;
      any = true;
      if (outstanding > 0) --outstanding;
    }
    wait_for_quiet();
    if (!any) return;
    if (finished) {
      if (attempt->phase() == Attempt::Phase::committed && outstanding == 0) all_in();
      return;
    }
    if (accounting || attempt->phase() == Attempt::Phase::accepting) settle_or_retry();
  }

  // `node` will never take generation `at`'s accept: it is larger than the node will queue, or the node cannot read
  // it, and every retry is refused the same. Taken nowhere there; settle_or_retry() ends the change once too few are left to commit it.
  void refused_for_good(uint64_t at, const identity::NodeId& node, std::string why) {
    for (auto& each : sent)
      if (each.generation == at) each.refused.insert(node);
    if (finished || at != generation) return;
    stands(node, std::move(why));
  }

  // `node` refuses for good what the current attempt sent it, for `why`.
  void stands(const identity::NodeId& node, std::string why) {
    standing.insert(node);
    standing_why = std::move(why);
  }

  // Whether the current attempt's set can no longer make a deciding half of acceptors that would take what it sends.
  bool no_majority_left() const {
    if (standing.empty()) return false;
    return attempt->prepare().set.may_block([this](const identity::NodeId& node) { return standing.contains(node); });
  }

  void accepted(const std::shared_ptr<Sending>& mine, const std::optional<net::Bytes>& answer) {
    const auto at = mine->generation;
    const auto& node = mine->node;
    std::optional<AcceptAnswer> decoded;
    if (answer) try {
        decoded = decode_accept_answer(*answer);
      } catch (const net::DecodeError&) {
      }
    if (decoded && sent_whole(mine, *decoded)) return;
    mine->leaving.reset();
    std::erase(sending, mine);
    if (std::none_of(sending.begin(), sending.end(), [this](const auto& each) { return waited_for(*each); })) stop_quiet_wait();
    // Counted for whichever attempt sent it, a late answer to an earlier one included.
    tally(at, node, decoded);
    if (decoded && decoded->refused && decoded->refused->why == fast_path_behind && at == generation && attempt->is_fast()) {
      left_behind = true;
      if (finished && forget_last) forget_last();
    }
    if (std::erase(coming, mine) > 0) {
      if (mine->owes) settle_transfer(*mine, decoded);
      return send_held_back(node);
    }
    if (at != generation) return;
    // One gone on without was taken off `outstanding` then.
    if (!mine->quiet && outstanding > 0 && (finished || accounting || attempt->phase() == Attempt::Phase::accepting)) --outstanding;
    if (finished) return answered_late(at, node, decoded);
    if (accounting) return settle_or_retry();
    if (attempt->phase() != Attempt::Phase::accepting) return;
    // An acceptor that needs names whole is sent the accept again, those names whole, with the
    // reservation the first carried.
    if (decoded)
      if (auto again = attempt->on_accept(node, *decoded)) {
        if (late()) return fail(attempt->why(), true);
        if (!again->to) again->reserve = reserved;
        // Nothing was kept, but the value now goes whole and may be taken: only that accept's own answer settles this acceptor.
        for (auto& each : sent)
          if (each.generation == at) each.refused.erase(node);
        return send_again(node, std::move(*again));
      }
    if (attempt->prepare().to) send_due(*attempt->accept());
    if (attempt->phase() == Attempt::Phase::committed) return committed();
    settle_or_retry();
  }

  // `node` needs names whole: the current attempt's accept again, for it.
  void send_again(const identity::NodeId& node, Accept again) {
    ++outstanding;
    send_accept_to(node, encode(AcceptMessage{space, told_of_floor(node, std::move(again)), core->current_fingerprint()}));
    wait_for_quiet();
  }

  // An answer to the accept that committed without it: a node that needs a value whole is still sent it, and once every
  // answer is in or gone on without, what no more than half of an even set holds is owed to it.
  void answered_late(uint64_t at, const identity::NodeId& node, const std::optional<AcceptAnswer>& answer) {
    if (attempt->phase() != Attempt::Phase::committed) return;
    if (answer)
      if (auto again = attempt->on_accept(node, *answer)) {
        if (!again->to) again->reserve = reserved;
        for (auto& each : sent)
          if (each.generation == at) each.refused.erase(node);
        return send_again(node, std::move(*again));
      }
    if (outstanding == 0) all_in();
  }

  // Whether more than half of each set the attempt commits in has taken its accept.
  bool widely_held() const {
    const auto& prepare = attempt->prepare();
    return more_than_half(prepare.set, attempt->accepted()) && (!prepare.to || more_than_half(*prepare.to, attempt->accepted()));
  }

  const ReplicaSet& owed_set() const { return attempt->prepare().to ? *attempt->prepare().to : attempt->prepare().set; }

  // Every recipient of the committed accept has answered or been gone on without; and again at each answer after. What too
  // few hold is owed from the first, but brought by nothing else while an accept that may yet bring it is on its way.
  void all_in() {
    const bool held = widely_held();
    const bool ended = std::none_of(sending.begin(), sending.end(), [this](const auto& each) { return each->generation == generation; });
    if (owing && (held || ended))
      Agreement::accept_ended(core, space, slot, owed_set(), *std::exchange(owing, std::nullopt), held);
    else if (!held && ended)
      Agreement::owe(core, space, slot, owed_set());
    else if (!held && !owing)
      owing = Agreement::owe(core, space, slot, owed_set(), deadline);
    tell_spread(held);
  }

  // A finished transfer committed and gives way to the run's own attempt, which is not to take its accepts back: those still
  // on their way settle what it left owed.
  void leave_transfer() {
    std::vector<std::shared_ptr<Sending>> left;
    for (const auto& each : sending)
      if (each->generation == generation) left.push_back(each);
    std::erase_if(sending, [this](const auto& each) { return each->generation == generation; });
    for (const auto& each : left) each->of = attempt;
    coming.insert(coming.end(), left.begin(), left.end());
    if (widely_held()) return;
    if (left.empty()) {
      Agreement::owe(core, space, slot, owed_set());
      return;
    }
    const auto& prepare = attempt->prepare();
    const auto owes = std::make_shared<Sending::Owes>(
        Sending::Owes{prepare.set, *prepare.to, attempt->accepted(), left.size(), Agreement::owe(core, space, slot, *prepare.to, deadline)});
    for (const auto& each : left) each->owes = owes;
  }

  // Whether `mine`, a finished transfer's accept the run has left, was asked for whole and sent so: it is still on its way, and
  // what is held back behind it waits on. Not to a node that has promised above it since, which would refuse it.
  bool sent_whole(const std::shared_ptr<Sending>& mine, const AcceptAnswer& answer) {
    if (!mine->of || answer.refused || answer.need_whole.empty() || late() || core->stopped() || mine->outbid) return false;
    auto again = mine->of->on_accept(mine->node, answer);
    if (!again) return false;
    send_now(mine, encode(AcceptMessage{space, told_of_floor(mine->node, std::move(*again)), core->current_fingerprint()}));
    return true;
  }

  // The answer, or the end, of one accept of a finished transfer the run has left.
  void settle_transfer(const Sending& mine, const std::optional<AcceptAnswer>& answer) const {
    auto& owes = *mine.owes;
    --owes.left;
    if (answer && !answer->refused && answer->need_whole.empty()) owes.held.push_back(mine.node);
    if (owes.note == 0) return;
    const bool held = more_than_half(owes.from, owes.held) && more_than_half(owes.to, owes.held);
    if (held || owes.left == 0) Agreement::accept_ended(core, space, slot, owes.to, std::exchange(owes.note, 0), held);
  }
  void tell_spread(bool held) {
    if (spread) asio::post(reply, [told = std::exchange(spread, nullptr), held] { told(held); });
  }

  // A committed transfer is settled at both sets before anything relies on it; a finished
  // one gives way to the run's own attempt at once.
  void committed() {
    const auto& prepare = attempt->prepare();
    if (prepare.to) {
      const auto request = encode(SettleMessage{space, Settle{prepare.set, *prepare.to, slot, prepare.ballot}, core->current_fingerprint()});
      for (const auto& node : attempt->recipients())
        core->send(node, net::message::agree_settle, request, left(), [](std::optional<net::Bytes>, Unanswered) {});
    }
    if (finishing) {
      finishing.reset();
      ++finished_transfers;
      // The next attempt's answers are waited for, not the rest of this one's.
      leave_transfer();
      return begin(0);
    }
    // A read committed with no accept reserved nothing.
    if (on_commit && reserved && !attempt->read_only() && !(attempt->is_fast() && left_behind)) on_commit(*attempt, *reserved);
    succeed();
  }

  // Refused, or every recipient heard from without enough: another ballot, a transfer to
  // finish, or the end.
  void settle_or_retry() {
    // Every answer in and too many acceptors refusing for good: no retry can commit it, so the end, with their reason.
    if (outstanding == 0 && no_majority_left()) return fail("refused for good by too many replicas to commit: " + standing_why, false);
    // The owner declined its value-less change: the end, at once.
    if (attempt->declined()) return fail(attempt->why(), false);
    // An earlier accept of a change that is not repeatable may be in the value found: the end,
    // its outcome unknown, rather than apply it twice.
    if (attempt->unknown()) return fail(attempt->why(), false);
    // A guard altered, or held by an intent: no retry of this attempt can pass it (Guarded decides).
    if (attempt->guard_failed() || attempt->guard_intent()) return fail(attempt->why(), false);
    // The fast path missed: the full way at once, no backoff (Mimir's "one round, kept one").
    const bool missed = attempt->phase() == Attempt::Phase::refused || outstanding == 0;
    if (attempt->is_fast() && missed && !(attempt->phase() == Attempt::Phase::refused && attempt->serving() && !attempt->unfinished()))
      return begin(attempt->higher() ? attempt->higher()->counter : 0);
    if (attempt->phase() == Attempt::Phase::refused) {
      if (attempt->unfinished() && !finishing) {
        finishing = std::make_pair(*attempt->unfinished(), attempt->prepare().set);
        return retry(attempt->higher() ? attempt->higher()->counter : 0);
      }
      if (finish_moves && attempt->moving() && !finishing) {
        finishing = std::make_pair(attempt->prepare().set, *attempt->moving());
        return retry(attempt->higher() ? attempt->higher()->counter : 0);
      }
      // Another set serves the slot: this one is wrong, whatever a retry would say. The answers still to
      // come may say the accept was taken nowhere, and then the owner may make its change on that set.
      if (attempt->serving()) {
        accounting = may_be_cleared();
        if (accounting) return;
        return fail(attempt->why(), false);
      }
      return retry(attempt->higher() ? attempt->higher()->counter : 0);
    }
    // Every recipient answered or timed out, with neither enough promises nor enough refusals:
    // again, above any ballot a refusal named, or the next is refused for the same promise.
    if (outstanding == 0) retry(attempt->higher() ? attempt->higher()->counter : 0);
  }

  // Jittered and growing, so two proposers duelling on one name pull apart.
  void retry(uint64_t above) {
    const auto jitter = static_cast<uint64_t>(core->tuning.retry_jitter.count());
    const uint64_t ceiling = std::min<uint64_t>(jitter, uint64_t{1} << std::min<uint32_t>(attempts, 62));
    // Drawn without the standard library's distributions, which differ between libraries.
    const auto wait = std::chrono::milliseconds(1 + (ceiling == 0 ? 0 : static_cast<int64_t>(random() % ceiling)));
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
    // What is held, cached and told in a notice keeps its zero; only the caller is told the floor for it.
    out.forget_floor = attempt->forget_floor();
    for (auto& each : out.changed_at)
      if (each.zero()) each = out.forget_floor;
    if (attempt->prepare().raise_stamp && (raise || attempt->prepare().to)) out.stamp_floor = attempt->stamp_floor();
    if (out.committed && attempt->is_stamped()) out.stamp = committed_stamp();
    if (attempt->prepare().to) out.names = attempt->names();
    asio::post(reply, [done = std::move(done), out = std::move(out)] { done(out); });
    core->notify(space, slot, *attempt);
    // One that sent no accept left nothing new anywhere.
    if (attempt->accept() && outstanding == 0) all_in();
    // Held widely, nothing is owed: with nobody waiting to be told so, nothing is left to go on to without a silent member.
    if (!spread && widely_held()) stop_quiet_wait();
    let_watch_go();
  }

  void fail(std::string why, bool timed_out) {
    if (finished) return;
    finished = true;
    auto out = evidence();
    out.serving = attempt ? attempt->serving() : std::nullopt;
    out.unknown = !may_be_taken().empty() || (attempt && attempt->unknown());
    out.guard_failed = attempt && attempt->guard_failed();
    out.guard_held = attempt && attempt->guard_intent();
    out.prefix_failed = attempt && attempt->prefix_failed();
    out.why = timed_out ? "not committed within the deadline" + (why.empty() ? std::string() : ": " + why) : std::move(why);
    asio::post(reply, [done = std::move(done), out = std::move(out)] { done(out); });
    stop_quiet_wait();
    tell_spread(false);
    let_watch_go();
  }

  static void start(const std::shared_ptr<Run>& run) {
    asio::post(run->strand, [run] {
      run->arm_watch();
      run->begin(0);
    });
  }
};

namespace {

// The changed_at an acceptor is to hold for `outcome`'s name at `i`: none for an absent one told the forget floor
// in its place. A tombstone made at exactly that floor reads the same without it.
Ballot held_changed_at(const Outcome& outcome, size_t i) {
  return !outcome.values[i] && outcome.changed_at[i] == outcome.forget_floor ? Ballot{} : outcome.changed_at[i];
}

}  // namespace

Unanswered refused_by(const net::Refusal& refusal) {
  const bool of_the_request = refusal.status == 413 || (refusal.status == 400 && refusal.code == "invalid_request");
  return Unanswered{refusal.message, of_the_request, true};
}

Agreement::Agreement(asio::any_io_executor executor, identity::NodeId self, identity::NodeId epoch, Table table, Call call, Advertises advertises,
                     const contract::TimeSource* time, Schedule schedule, Publish publish, Adverts adverts, Tuning tuning, Unknown unknown,
                     sched::RetainedMemoryLedger* memory, const crypto::Hash* hash, Wrap wrap, std::optional<status::ScopedLogger> log)
    : _core(std::make_shared<Core>()) {
  if (table.slots == 0 || table.slots > max_slots) throw std::invalid_argument("a slot table holds 1 to 8192 slots");
  if (tuning.first_round.count() <= 0) throw std::invalid_argument("an agreement's first round must be positive");
  if (tuning.round_doublings > 30) throw std::invalid_argument("an agreement's round doubles at most 30 times");
  if (tuning.retry_jitter.count() < 0) throw std::invalid_argument("an agreement's retry jitter cannot be negative");
  if (tuning.notice_wait.count() < 0) throw std::invalid_argument("an agreement's notice wait cannot be negative");
  if (tuning.page_wait.count() <= 0) throw std::invalid_argument("an agreement's page wait must be positive");
  if (tuning.fetch_keep.count() < 0) throw std::invalid_argument("an agreement's fetch keep cannot be negative");
  if (tuning.found_window == 0) throw std::invalid_argument("found() rounds at least one slot at once");
  if (tuning.catch_up_batch == 0) throw std::invalid_argument("a catch-up batch holds at least one name");
  _core->tuning = tuning;
  _core->executor = std::move(executor);
  _core->self = self;
  _core->epoch = epoch;
  _core->table = std::move(table);
  {
    contract::Lock lock(_core->founding);
    _core->fingerprint = table_fingerprint(_core->table.slots, _core->table.genesis);
    _core->genesis = std::exchange(_core->table.genesis, {});
  }
  _core->unknown = std::move(unknown);
  _core->call = std::move(call);
  _core->advertises = std::move(advertises);
  _core->publish = std::move(publish);
  _core->adverts = std::move(adverts);
  _core->time = time;
  _core->memory = memory;
  _core->hash = hash;
  _core->wrap = std::move(wrap);
  _core->log = std::move(log);
  // The default: a wait on the time source, which a stepped source in a test moves without a real wait.
  _core->schedule_port =
      schedule ? std::move(schedule) : Schedule([executor = _core->executor, time](std::chrono::milliseconds after, std::function<void()> task) {
        const auto wait = contract::TimeWait::start(executor, *time, time->now() + after, std::move(task));
        return contract::Cancel([wait] { wait->cancel(); });
      });
  contract::WriteLock lock(_core->forwarding);
  _core->forwarded = [this](std::string space, ReplicaSet set, Slot slot, RegisterOp op, std::chrono::milliseconds deadline, net::Progress moving,
                            std::function<void(Outcome)> done) {
    // Made in the slot the forwarder's facade placed the name in: a space may place names by its own
    // function, which this node's facade, made here, does not know.
    Registers(*this, std::move(space), _core->time, {}, [slot](std::span<const uint8_t>, uint32_t) {
      return slot;
    }).served(set, std::move(op), deadline, _core->executor, std::move(moving), std::move(done));
  };
  _core->listed = [this](std::string space, ReplicaSet set, Slot slot, std::optional<Name> after, uint64_t limit, std::chrono::milliseconds deadline,
                         net::Progress moving, std::function<void(NamesPage)> done) {
    Registers(*this, std::move(space), _core->time, {}, [slot](std::span<const uint8_t>, uint32_t) {
      return slot;
    }).listed(set, slot, std::move(after), limit, deadline, _core->executor, std::move(moving), std::move(done));
  };
}

Agreement::~Agreement() { stop(); }

void Agreement::stop() {
  // Inside a port, the wait would be for this very call: closed, and said, and the owner's stop from outside waits.
  if (_core->in_port()) {
    _core->ending = true;
    if (_core->log)
      _core->log->error("agreement: stopped from inside one of its owner's ports, which goes on after the stop: its owner must stop it from outside");
    return;
  }
  if (_core->stopped_once.exchange(true)) return;
  _core->ending = true;
  // No forwarded operation is made through this once it has gone; one being started finishes first.
  {
    contract::WriteLock lock(_core->forwarding);
    _core->forwarded = nullptr;
    _core->listed = nullptr;
  }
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
  // Last, every wait still booked is taken back, and what it held let go (0.16.0): none could reach the
  // owner now, and none is left on the owner's schedule.
  _core->take_back_all();
}

Agreement::Table Agreement::table() const { return {_core->table.slots, _core->current_genesis()}; }

uint64_t Agreement::fingerprint() const { return _core->current_fingerprint(); }

std::function<Agreement::BroughtForward()> Agreement::brought_forward() const {
  return [counts = _core->end_counts] {
    return BroughtForward{counts->at_end.load(std::memory_order_relaxed), counts->after_end.load(std::memory_order_relaxed)};
  };
}

void Agreement::adopt(ReplicaSet genesis, uint64_t fingerprint) {
  if (genesis.nodes.empty()) throw std::invalid_argument("an adopted genesis set names at least one node");
  contract::Lock lock(_core->founding);
  if (!_core->genesis.nodes.empty()) {
    if (_core->genesis == genesis && _core->fingerprint == fingerprint) return;
    throw std::invalid_argument("this node's agreement has a genesis set already, and adopts no other");
  }
  _core->genesis = std::move(genesis);
  _core->fingerprint = fingerprint;
}

const Agreement::Tuning& Agreement::tuning() const noexcept { return _core->tuning; }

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
  const auto ceiling = _core->notice_ceiling.load(std::memory_order_relaxed);
  if (bytes > ceiling) throw std::invalid_argument("agree.notice_inline is at most agree.notice_ceiling, " + std::to_string(ceiling) + " bytes");
  _core->notice_inline.store(bytes, std::memory_order_relaxed);
}

void Agreement::set_notice_ceiling(size_t bytes) {
  _core->notice_ceiling.store(bytes, std::memory_order_relaxed);
  // The bound never passes the ceiling: lowered with it.
  auto bound = _core->notice_inline.load(std::memory_order_relaxed);
  while (bound > bytes && !_core->notice_inline.compare_exchange_weak(bound, bytes, std::memory_order_relaxed)) {
  }
}

void Agreement::serve(std::string space, std::string capability, std::shared_ptr<AcceptorStore> store, ServeOptions options) {
  if (space.empty() || space.size() > max_space) throw std::invalid_argument("a space is named in 1 to 255 bytes");
  if (!store) throw std::invalid_argument("a served space needs its store");
  if (_core->ending || _core->stopped()) throw std::invalid_argument("the agreement has stopped");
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
  if (_core->wrap) {
    // Refused before the wrap: a duplicate must not reach the gate, which would hold a second store for a space whose
    // first still votes.
    {
      contract::Lock lock(_core->mutex);
      if (_core->spaces.contains(space)) throw std::invalid_argument("the space " + space + " is already served");
    }
    store = _core->wrap(space, std::move(store));
    if (!store) throw std::invalid_argument("the wrap of " + space + "'s store gave none");
    served->store = store;
  }
  {
    contract::Lock lock(_core->mutex);
    if (!_core->spaces.emplace(space, std::move(served)).second) throw std::invalid_argument("the space " + space + " is already served");
  }
  // The store is asked under the hold, as every store call is: a stop begun since the check above asks it nothing.
  bool stamps = false;
  if (!_core->into_store([&] { stamps = store->keeps_stamp_floor(); })) return;
  // A record with no room for every advert of the space refuses it whole (0.16.0, the advert cap): the caller is told,
  // and neither the space nor any advert placed before the refusal is left.
  try {
    if (notices) _core->advertise_notices(space, true);
    _core->advertise_serving(space, true, stamps, _core->hash && stamps);
    _core->hold_slots(space);
  } catch (const std::invalid_argument&) {
    unserve(space);
    throw;
  }
  if (interval.count() > 0) start_repair(_core, space, interval);
  // The slot advert from what the store already holds.
  _core->into_store([&] {
    store->records([weak = std::weak_ptr<Core>(_core), space](std::vector<std::pair<Slot, SlotState>> records) {
      const auto core = weak.lock();
      if (!core) return;
      for (const auto& [slot, record] : records)
        if (slot < core->table.slots) core->note(space, slot, record);
      // What this node owed when it last stopped is not known, and any member may have proposed what half of its set holds:
      // each looks once at every slot of an even set it serves.
      for (const auto& [slot, record] : records)
        if (slot < core->table.slots && record.served && record.served->contains(core->self) && record.served->nodes.size() % 2 == 0)
          owe(core, space, slot, *record.served);
    });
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
  _core->advertise_serving(space, false, false, false);
}

std::vector<identity::NodeId> Agreement::hint(const std::string& space, Slot slot) const {
  std::vector<identity::NodeId> out;
  if (slot >= _core->table.slots) return out;
  const auto published_by = _core->published(slot_advert(space));
  if (!published_by) return out;
  for (const auto& [node, bitmap] : *published_by)
    if (slot / 8 < bitmap.size() && ((bitmap[slot / 8] >> (slot % 8)) & 1u)) out.push_back(node);
  std::sort(out.begin(), out.end());
  return out;
}

namespace {

void check_slot(Slot slot, const Agreement::Table& table) {
  if (slot >= table.slots) throw std::invalid_argument("slot " + std::to_string(slot) + " is past this cluster's table of " + std::to_string(table.slots));
}

// Past it, every replica would drop the message as one it cannot read.
void check_guards(Slot slot, const std::vector<Guard>& guards) {
  if (guards.size() > max_names)
    throw std::invalid_argument("Dannan checks at most " + std::to_string(max_names) + " guards in one slot: " + std::to_string(guards.size()) +
                                " were given in slot " + std::to_string(slot));
}

}  // namespace

void Agreement::change(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version, Change change,
                       Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done,
                       std::optional<uint64_t> raise_stamp) {
  if (names.size() > 1) throw std::invalid_argument("a change names one register, and transact() changes several; a read may name several");
  any_change_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, std::move(change), std::move(reduce), deadline,
                std::move(executor), std::move(done), false, {}, raise_stamp);
}

void Agreement::change_stamped(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                               StampedChange change, std::function<uint64_t()> now, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                               std::function<void(Outcome)> done) {
  if (names.size() != 1) throw std::invalid_argument("a stamped change names one register");
  if (!change || !now) throw std::invalid_argument("a stamped change needs its change and a clock");
  check_slot(slot, _core->table);
  const auto set = ReplicaSet::of(std::move(replicas), version);
  const auto key = Core::last_key(space, slot, set, names);
  auto make = [set, slot, names, change, genesis = _core->current_genesis()](Ballot ballot) { return Attempt(set, slot, ballot, names, change, genesis); };
  auto run = std::make_shared<Run>(_core, std::move(space), slot, std::move(make), _core->time->now() + deadline, std::move(executor), std::move(done));
  // The floors are asked for at every attempt, so each stamps above the floor its promisers tell.
  run->raise = 0;
  run->stamp_now = now;
  run->make_fast = [core = _core, key, set, slot, names, change, now]() -> std::optional<Attempt> {
    auto last = core->take_last(key);
    if (!last) return std::nullopt;
    // No acceptor has told a floor yet: the accept finds it, and is refused at it.
    return Attempt::fast(set, slot, last->reserved, names, change, now(), last->ballot, last->values, last->changed_at, last->ancestry);
  };
  run->forget_last = [core = _core, key] { core->take_last(key); };
  run->on_commit = [core = _core, key](const Attempt& committed, const Ballot& reserved) {
    core->keep_last(key, Core::Last{committed.prepare().ballot,
                                    reserved,
                                    committed.values(),
                                    committed.changed_at(),
                                    {},
                                    false,
                                    committed.accept() ? committed.accept()->ancestry : std::vector<std::vector<Ballot>>{}});
  };
  Run::start(run);
}

void Agreement::any_change_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                              uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                              std::function<void(Outcome)> done, bool finish_moves, net::Progress moving, std::optional<uint64_t> raise,
                              std::shared_ptr<Attempt::Bases> bases, sched::WorkClass as) {
  check_slot(slot, core->table);
  const auto set = ReplicaSet::of(std::move(replicas), version);
  const auto key = Core::last_key(space, slot, set, names);
  // An owner's reduction sees what changed outside agreement only in a prepare's answers, so a
  // change with one never takes the fast path (Mimir's merge writes).
  const bool may_be_fast = !reduce;
  // Looked at for each attempt, as a node's store may have changed since the last.
  const auto bases_told = [bases, weak = std::weak_ptr<Core>(core), space, nodes = set.nodes] {
    if (!bases) return false;
    bases->clear();
    const auto held = weak.lock();
    return held && held->stamps_served(space, nodes);
  };
  auto make = [set, slot, names, change, reduce = std::move(reduce), genesis = core->current_genesis(), bases, bases_told](Ballot ballot) {
    Attempt attempt(set, slot, ballot, names, change, reduce, genesis);
    if (bases_told()) attempt.tell_bases(bases);
    return attempt;
  };
  auto run = std::make_shared<Run>(core, std::move(space), slot, std::move(make), core->time->now() + deadline, std::move(executor), std::move(done));
  run->finish_moves = finish_moves;
  run->moving = std::move(moving);
  run->as = as;
  run->raise = raise;
  if (may_be_fast) {
    run->make_fast = [core, key, set, slot, names, change, bases, bases_told]() -> std::optional<Attempt> {
      auto last = core->take_last(key);
      if (!last) return std::nullopt;
      // No acceptor has been asked yet, so nothing tells an absent name's floor.
      if (bases_told())
        for (const auto& each : last->changed_at) bases->push_back(each.zero() ? std::nullopt : std::optional(each));
      return Attempt::fast(set, slot, last->reserved, names, change, last->ballot, last->values, last->changed_at, last->ancestry);
    };
    run->forget_last = [core, key] { core->take_last(key); };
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

// A prefix's revision as a majority holds it: the pages of every node of the set, put together; what may not be committed read
// strictly, and intents finished, and then the pages again.
struct Agreement::PrefixReading : std::enable_shared_from_this<PrefixReading> {
  std::shared_ptr<Core> core;
  std::string space;
  Slot slot = 0;
  ReplicaSet set;
  Bytes prefix;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Outcome)> done;
  // As Guarded's.
  std::function<std::optional<uint64_t>(const Intent&)> judge;
  Serving serving;
  // Whether a live transaction's intent ends the read (Outcome::guard_held), as for a guarded change, or is waited out.
  bool live_ends = false;
  net::Progress moving;
  // Its own steps, one at a time.
  asio::any_io_executor steps;
  uint32_t looks = 0;
  size_t outstanding = 0;
  std::vector<PrefixHeld> answers;
  std::vector<identity::NodeId> answered;
  bool settled_move = false;
  std::string why;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::ceil<std::chrono::milliseconds>(until - core->time->now()), std::chrono::milliseconds(1));
  }
  bool late() const { return core->time->now() >= until; }

  void start() {
    steps = asio::make_strand(core->executor);
    if (!core->hash) return fail("this node has no hash to make a revision with");
    asio::post(steps, [self = shared_from_this()] { self->look(); });
  }

  void look() {
    if (late()) return fail("the prefix was not read within the deadline" + (why.empty() ? std::string() : ": " + why));
    const auto at = ++looks;
    answers.clear();
    answered.clear();
    settled_move = false;
    outstanding = set.nodes.size();
    const auto round = std::min(core->tuning.first_round * (int64_t{1} << std::min<uint32_t>(at - 1, core->tuning.round_doublings)), left());
    for (const auto& node : set.nodes)
      ask_prefix(core, node, PrefixMessage{space, core->current_fingerprint(), set, slot, prefix, {}, max_names_page}, until, round, steps, moving,
                 [self = shared_from_this(), at, node](PrefixTold told) { self->told(at, node, std::move(told)); });
  }

  void told(uint32_t at, const identity::NodeId& node, PrefixTold told) {
    if (!done || at != looks || outstanding == 0) return;
    --outstanding;
    if (told.held) {
      answers.push_back(std::move(*told.held));
      answered.push_back(node);
      // Settled at one node, a move is committed, and what the new set holds is all there is.
      settled_move = settled_move || !told.pending;
    } else {
      why = std::move(told.why);
      if (told.serving && told.serving->version > set.version) return moved(std::move(*told.serving));
    }
    if (!set.may_decide(answered)) {
      if (outstanding == 0) again();
      return;
    }
    auto merged = merge(answered, answers, set);
    // A node behind the others leaves a name short of a deciding half: the rest may have it.
    if ((!merged.uncertain.empty() || !settled_move) && outstanding > 0) return;
    outstanding = 0;
    auto unsettled = std::move(merged.uncertain);
    std::set<Name, NameBefore> seen(unsettled.begin(), unsettled.end());
    for (const auto& entry : merged.entries)
      if (entry.intent && seen.insert(entry.name).second) unsettled.push_back(entry.name);
    // A read of any name of the slot finishes the move.
    if (unsettled.empty() && !settled_move) unsettled.push_back(merged.entries.empty() ? (prefix.empty() ? Name{0} : prefix) : merged.entries.front().name);
    if (!unsettled.empty()) return settle(std::make_shared<std::vector<Name>>(std::move(unsettled)), 0);
    Outcome out;
    out.committed = true;
    out.forget_floor = merged.forget_floor;
    out.prefix_revision = revision(*core->hash, prefix, slot, PrefixHeld{merged.forget_floor, merged.entries});
    for (auto& entry : merged.entries) {
      out.names.push_back(std::move(entry.name));
      out.changed_at.push_back(entry.changed_at);
    }
    tell(std::move(out));
  }

  // `names` from `from`, as many as one read takes, read strictly and their intents finished; then the rest.
  void settle(const std::shared_ptr<std::vector<Name>>& names, size_t from) {
    if (from >= names->size()) return look();
    if (late()) return look();
    const auto end = std::min(names->size(), from + max_names);
    std::vector<Name> some(names->begin() + static_cast<std::ptrdiff_t>(from), names->begin() + static_cast<std::ptrdiff_t>(end));
    any_change_on(
        core, space, slot, some, set.nodes, set.version, identity_change(), {}, left(), steps,
        [self = shared_from_this(), names, some, end](Outcome read) { self->settled(names, some, end, read); }, false, moving);
  }

  void settled(const std::shared_ptr<std::vector<Name>>& names, const std::vector<Name>& some, size_t end, const Outcome& read) {
    if (!read.committed) {
      why = "a name under the prefix could not be read: " + read.why;
      if (read.serving && read.serving->version > set.version) return moved(*read.serving);
      return again();
    }
    std::vector<std::pair<Intent, TxnPart>> holders;
    for (size_t i = 0; i < some.size() && i < read.values.size(); ++i) {
      if (!read.values[i]) continue;
      std::optional<Intent> intent;
      try {
        intent = decode_intent(*read.values[i]);
      } catch (const std::runtime_error& unknown) {
        // A later build's lock, which only such a build can finish.
        return fail(std::string("a name under the prefix could not be read: ") + unknown.what());
      }
      if (!intent) continue;
      const auto same = std::find_if(holders.begin(), holders.end(), [&intent](const auto& each) { return each.first.id == intent->id; });
      if (same != holders.end())
        same->second.names.push_back(some[i]);
      else
        holders.emplace_back(std::move(*intent), TxnPart{slot, set.nodes, set.version, {some[i]}});
    }
    if (holders.empty()) return settle(names, end);
    auto pending = std::make_shared<size_t>(holders.size());
    auto live = std::make_shared<bool>(false);
    for (const auto& [intent, met] : holders)
      finish_on(core, space, intent, met, serving, judge ? judge(intent) : std::optional<uint64_t>{0}, true, left(), steps,
                [self = shared_from_this(), names, end, pending, live](std::optional<TxnState> state, TxnRecord, Outcome) {
                  if (!state || *state == TxnState::pending) *live = true;
                  if (--*pending != 0) return;
                  if (!*live) return self->settle(names, end);
                  self->why = "a name under the prefix is held by a live transaction's intent";
                  if (!self->live_ends) return self->again();
                  Outcome out;
                  out.guard_held = true;
                  out.why = self->why;
                  self->tell(std::move(out));
                });
  }

  void again() {
    pause_on(core, looks, left(), steps, [self = shared_from_this()] { self->look(); });
  }

  void moved(ReplicaSet to) {
    Outcome out;
    out.why = "the slot is served by another set";
    out.serving = std::move(to);
    tell(std::move(out));
  }

  void fail(std::string reason) {
    Outcome out;
    out.why = std::move(reason);
    tell(std::move(out));
  }

  void tell(Outcome out) {
    if (!done) return;
    out.attempts = looks;
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
    done = nullptr;
  }
};

// A guarded change: a run for each check of the guards; between them, the transactions whose intents held
// a guard's name are finished; after a failed one, the guards' values read strictly.
struct Agreement::Guarded : std::enable_shared_from_this<Guarded> {
  std::shared_ptr<Core> core;
  std::string space;
  Slot slot = 0;
  ReplicaSet set;
  std::vector<Name> names;
  std::vector<Guard> guards;
  std::optional<PrefixGuard> prefix;
  Change change;
  Reduce reduce;
  // As any_change_on()'s.
  std::optional<uint64_t> raise;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Outcome)> done;
  // The stamp to judge a holder's expiry at, as a transaction judges one in its way: one past it is aborted
  // and the guards checked again. Without one, 0: no holder is judged expired, so it is finished only if
  // decided (finish_on's none would abort it), and a live one fails the guard.
  std::function<std::optional<uint64_t>(const Intent&)> judge;
  // What says which set serves a holder's record; may be empty.
  Serving serving;
  // A transaction whose intents are on guards' names, laid over exactly the guarded versions: while it never commits,
  // those guards hold.
  struct Holder {
    Intent intent;
    TxnPart met;
  };
  // Such holders are, in a check, taken as held and reported here once it commits, for the caller to abort; in a
  // commit round, which may not be sent while one could still commit, handed to `to_checks`, with nothing sent;
  // with neither, aborted by their records alone before the change is made.
  std::shared_ptr<std::vector<Holder>> report;
  std::function<void()> to_checks;
  // Transactions known to be committed or gone, whose intents are finished and never taken as held.
  std::set<TxnId> ended;
  std::vector<Holder> taking;
  std::vector<Guard> held_at;
  // Its own steps, one at a time.
  asio::any_io_executor steps;
  net::Progress moving;
  uint32_t looks = 0;
  uint32_t attempts = 0;
  // The last run's outcome, told should the deadline pass while a holder is finished.
  Outcome last;

  // What `theirs` has its expiry judged at where `own` meets it: nothing for a younger one, which is aborted whatever
  // its expiry.
  static std::optional<uint64_t> judged(const TxnId& own, const Intent& theirs, uint64_t now) {
    return theirs.id < own ? std::optional<uint64_t>{now} : std::nullopt;
  }

  // A transaction's step with guards, in `on` and the sets it moves to while this node is in them.
  static void make_step(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet on, TxnStep step, contract::TimePoint until,
                        asio::any_io_executor executor, StepDone done, net::Progress moving, Serving serving, uint32_t moves = 0) {
    auto told = std::make_shared<TxnTold>();
    auto one = std::make_shared<Guarded>();
    one->core = core;
    one->space = space;
    one->slot = slot;
    one->set = on;
    one->names = step.names;
    one->guards = step.guards;
    one->change = change_of(step, told);
    one->raise = raise_of(step);
    one->until = until;
    one->executor = executor;
    one->moving = moving;
    one->serving = serving;
    one->ended.insert(step.ended.begin(), step.ended.end());
    one->judge = [own = step.id, now = step.now.value_or(0)](const Intent& theirs) { return judged(own, theirs, now); };
    if (step.kind == TxnStep::Kind::check)
      one->report = std::make_shared<std::vector<Holder>>();
    else
      one->to_checks = [told, done, on] {
        told->own_round = true;
        Outcome out;
        out.why = "a transaction that holds a guard's name has to be aborted before the commit is sent";
        done(std::move(out), *told, on);
      };
    one->done = [core, space, slot, on, step = std::move(step), until, executor, done = std::move(done), moving = std::move(moving),
                 serving = std::move(serving), moves, told, report = one->report](Outcome out) mutable {
      const bool settled = out.committed || out.declined || out.guard_failed || out.guard_held;
      // An earlier try that may have been taken is the coordinator's to weigh, not this one's.
      if (!settled && !out.unknown && out.serving && out.serving->version > on.version && out.serving->contains(core->self) &&
          moves < core->tuning.registers_moves && core->time->now() < until) {
        auto next = *out.serving;
        return Guarded::make_step(core, space, slot, std::move(next), std::move(step), until, executor, std::move(done), std::move(moving), std::move(serving),
                                  moves + 1);
      }
      if (report && out.committed)
        for (auto& holder : *report) told->held.push_back(TxnHolder{holder.intent.id, holder.intent.record_slot, std::move(holder.met.names)});
      done(std::move(out), *told, on);
    };
    one->start();
  }

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::ceil<std::chrono::milliseconds>(until - core->time->now()), std::chrono::milliseconds(1));
  }
  bool late() const { return core->time->now() >= until; }
  std::vector<Name> guard_names() const {
    std::vector<Name> out;
    for (const auto& guard : guards) out.push_back(guard.name);
    return out;
  }

  void start() {
    steps = asio::make_strand(core->executor);
    const auto refuse = [this](std::string why) {
      Outcome refused;
      refused.why = std::move(why);
      tell(std::move(refused));
    };
    if (!guards.empty() && !core->guards_served(space, set)) return refuse("a replica of the set does not publish that it checks guards: nothing was sent");
    if (prefix && !core->hash) return refuse("this node has no hash to make a prefix's revision with: nothing was sent");
    if (prefix && !core->prefixes_served(space, set)) return refuse("a replica of the set does not publish that it checks a prefix guard: nothing was sent");
    run();
  }

  void run() {
    auto make = [set = set, slot = slot, names = names, guards = guards, held = held_at, change = change, reduce = reduce,
                 genesis = core->current_genesis()](Ballot ballot) {
      Attempt attempt(set, slot, ballot, names, change, reduce, genesis);
      if (!guards.empty()) attempt.guard(guards);
      if (!held.empty()) attempt.take_held(held);
      return attempt;
    };
    auto run = std::make_shared<Run>(core, space, slot, std::move(make), until, steps, [self = shared_from_this()](Outcome out) { self->ran(std::move(out)); });
    run->moving = moving;
    run->raise = raise;
    run->prefix = prefix;
    Run::start(run);
  }

  void ran(Outcome out) {
    attempts += out.attempts;
    out.attempts = attempts;
    // An accept that may have been taken is never made again by a run of its own.
    if (out.guard_held && !out.unknown && !late()) {
      last = std::move(out);
      return finish_holders();
    }
    if (out.prefix_failed) return read_prefix(std::move(out));
    if (out.guard_failed) return read_guards(std::move(out));
    if (out.committed && report) *report = taking;
    tell(std::move(out));
  }

  // Each guard's name still holding an intent, read with the version it was written at. One laid over the guarded version
  // may be taken as held; any other's transaction is finished if decided, aborted if past its expiry as the
  // judge says. A holder still live fails the guard at once (guard_held), and otherwise the guards are checked
  // again, so an orphan never fails a guard for longer than one call.
  void finish_holders() {
    any_change_on(core, space, slot, guard_names(), set.nodes, set.version, identity_change(), {}, left(), steps, [self = shared_from_this()](Outcome read) {
      if (!read.committed) {
        self->last.why += "; the guards could not be read to finish their holders: " + read.why;
        return self->tell(std::move(self->last));
      }
      self->found_holders(read);
    });
  }

  void found_holders(const Outcome& read) {
    taking.clear();
    held_at.clear();
    std::vector<Holder> rest;
    for (size_t i = 0; i < read.values.size() && i < guards.size(); ++i) {
      if (!read.values[i]) continue;
      std::optional<Intent> intent;
      try {
        intent = decode_intent(*read.values[i]);
      } catch (const std::runtime_error& unknown) {
        // A later build's lock, which only such a build can finish.
        last.why = std::string("a guard's name could not be read: ") + unknown.what();
        return tell(std::move(last));
      }
      if (!intent) continue;
      const bool takeable = intent->base == guards[i].changed_at && !ended.contains(intent->id);
      auto& into = takeable ? taking : rest;
      if (takeable) held_at.push_back(Guard{guards[i].name, read.changed_at.at(i)});
      const auto same = std::find_if(into.begin(), into.end(), [&](const Holder& each) { return each.intent.id == intent->id; });
      if (takeable && same != into.end())
        same->met.names.push_back(guards[i].name);
      else
        into.push_back(Holder{std::move(*intent), TxnPart{slot, set.nodes, set.version, {guards[i].name}}});
    }
    if (!taking.empty() && to_checks && done) {
      done = nullptr;
      return asio::post(executor, std::exchange(to_checks, nullptr));
    }
    const auto aborting = report ? 0 : taking.size();
    if (rest.empty() && aborting == 0) return again();
    auto pending = std::make_shared<size_t>(rest.size() + aborting);
    auto live = std::make_shared<bool>(false);
    const auto finish = [&](const Holder& holder, bool record_only) {
      finish_on(
          core, space, holder.intent, holder.met, serving, judge ? judge(holder.intent) : std::optional<uint64_t>{0}, true, left(), steps,
          [self = shared_from_this(), pending, live, record_only, id = holder.intent.id](std::optional<TxnState> state, TxnRecord, Outcome) {
            if (!state || *state == TxnState::pending)
              *live = true;
            else if (record_only && *state != TxnState::aborted)
              self->ended.insert(id);
            if (--*pending != 0) return;
            // A name being written is not unchanged: a live holder fails the guard now.
            if (*live) {
              self->last.why = "a guard's name is held by a live transaction's intent";
              return self->tell(std::move(self->last));
            }
            // One committed or gone is not taken as held: the guards are read again, and it is finished.
            if (!self->ended.empty()) {
              self->taking.clear();
              self->held_at.clear();
            }
            self->again();
          },
          {}, record_only);
    };
    for (const auto& holder : rest) finish(holder, false);
    if (aborting)
      for (const auto& holder : taking) finish(holder, true);
  }

  // The names of holders aborted by their records alone, behind the answer: their own nodes may be gone. Nothing
  // waits for it, and whoever meets one left does the same.
  static void give_back(const std::shared_ptr<Core>& core, const std::string& space, const Serving& serving, const std::vector<Holder>& holders) {
    for (const auto& holder : holders)
      finish_on(core, space, holder.intent, holder.met, serving, 0, false, core->tuning.resolve_wait, core->executor,
                [](std::optional<TxnState>, TxnRecord, Outcome) {});
  }

  void again() {
    pause_on(core, looks++, left(), steps, [self = shared_from_this()] {
      if (self->late()) return self->tell(std::move(self->last));
      self->run();
    });
  }

  // What the promisers hold under the prefix is not the guard's revision. It may be a write no majority took, so the
  // prefix is read, which settles it: the same still, the change is made again; else refused with what it is now.
  void read_prefix(Outcome out) {
    auto reading = std::make_shared<PrefixReading>();
    reading->core = core;
    reading->space = space;
    reading->slot = slot;
    reading->set = set;
    reading->prefix = prefix->prefix;
    reading->until = until;
    reading->executor = steps;
    reading->judge = judge;
    reading->serving = serving;
    reading->live_ends = true;
    reading->moving = moving;
    reading->done = [self = shared_from_this(), out = std::move(out)](Outcome read) mutable {
      if (read.committed && read.prefix_revision == self->prefix->revision && !out.unknown && !self->late()) {
        self->last = std::move(out);
        self->last.guard_failed = self->last.prefix_failed = false;
        return self->again();
      }
      if (read.committed) out.prefix_revision = std::move(read.prefix_revision);
      if (read.guard_held) {
        out.guard_held = true;
        out.guard_failed = out.prefix_failed = false;
        out.why = read.why;
      }
      if (out.guard_held || self->guards.empty()) return self->tell(std::move(out));
      self->read_guards(std::move(out));
    };
    reading->start();
  }

  void read_guards(Outcome out) {
    any_change_on(core, space, slot, guard_names(), set.nodes, set.version, identity_change(), {}, left(), steps,
                  [self = shared_from_this(), out = std::move(out)](Outcome read) mutable {
                    if (read.committed) {
                      out.guard_values = std::move(read.values);
                      out.guard_changed_at = std::move(read.changed_at);
                    }
                    self->tell(std::move(out));
                  });
  }

  void tell(Outcome out) {
    if (!done) return;
    // Aborted for this change, and perhaps by nobody else: their names are given back.
    if (!report) give_back(core, space, serving, std::exchange(taking, {}));
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
    done = nullptr;
  }
};

void Agreement::change(std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards, std::vector<identity::NodeId> replicas,
                       uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                       std::function<void(Outcome)> done, std::optional<uint64_t> raise_stamp) {
  if (guards.empty())
    return this->change(std::move(space), slot, std::move(names), std::move(replicas), version, std::move(change), std::move(reduce), deadline,
                        std::move(executor), std::move(done), raise_stamp);
  if (names.size() > 1) throw std::invalid_argument("a change names one register, and transact() changes several; a read may name several");
  check_slot(slot, _core->table);
  guarded_on(_core, std::move(space), slot, std::move(names), std::move(guards), std::move(replicas), version, std::move(change), std::move(reduce), deadline,
             std::move(executor), std::move(done), {}, {}, raise_stamp);
}

void Agreement::change(std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards, PrefixGuard prefix,
                       std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline,
                       asio::any_io_executor executor, std::function<void(Outcome)> done, std::optional<uint64_t> raise_stamp) {
  if (names.size() > 1) throw std::invalid_argument("a change names one register, and transact() changes several; a read may name several");
  check_slot(slot, _core->table);
  guarded_on(_core, std::move(space), slot, std::move(names), std::move(guards), std::move(replicas), version, std::move(change), std::move(reduce), deadline,
             std::move(executor), std::move(done), {}, {}, raise_stamp, std::move(prefix));
}

void Agreement::read_prefix(std::string space, Slot slot, Bytes prefix, std::vector<identity::NodeId> replicas, uint64_t version,
                            std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done) {
  read_prefix_on(_core, std::move(space), slot, std::move(prefix), std::move(replicas), version, deadline, std::move(executor), std::move(done));
}

void Agreement::read_prefix_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, Bytes prefix, std::vector<identity::NodeId> replicas,
                               uint64_t version, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done,
                               std::function<std::optional<uint64_t>(const Intent&)> judge) {
  check_slot(slot, core->table);
  if (prefix.size() > max_name) throw std::invalid_argument("a prefix is no longer than a name may be");
  auto reading = std::make_shared<PrefixReading>();
  reading->core = core;
  reading->space = std::move(space);
  reading->slot = slot;
  reading->set = ReplicaSet::of(std::move(replicas), version);
  reading->prefix = std::move(prefix);
  reading->until = core->time->now() + deadline;
  reading->executor = std::move(executor);
  reading->done = std::move(done);
  reading->judge = std::move(judge);
  reading->start();
}

void Agreement::guarded_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<Guard> guards,
                           std::vector<identity::NodeId> replicas, uint64_t version, Change change, Reduce reduce, std::chrono::milliseconds deadline,
                           asio::any_io_executor executor, std::function<void(Outcome)> done, std::function<std::optional<uint64_t>(const Intent&)> judge,
                           net::Progress moving, std::optional<uint64_t> raise, std::optional<PrefixGuard> prefix) {
  check_guards(slot, guards);
  if (prefix && prefix->prefix.size() > max_name) throw std::invalid_argument("a prefix is no longer than a name may be");
  if (prefix && (prefix->revision.empty() || prefix->revision.size() > max_revision))
    throw std::invalid_argument("a prefix guard needs the revision read_prefix() gave");
  std::set<Name, NameBefore> seen(names.begin(), names.end());
  for (const auto& guard : guards)
    if (!seen.insert(guard.name).second) throw std::invalid_argument("a guard names the change's name, or another guard's");
  auto guarded = std::make_shared<Guarded>();
  guarded->core = core;
  guarded->space = std::move(space);
  guarded->slot = slot;
  guarded->set = ReplicaSet::of(std::move(replicas), version);
  guarded->names = std::move(names);
  guarded->guards = std::move(guards);
  guarded->prefix = std::move(prefix);
  guarded->change = std::move(change);
  guarded->reduce = std::move(reduce);
  guarded->until = core->time->now() + deadline;
  guarded->executor = std::move(executor);
  guarded->done = std::move(done);
  guarded->judge = std::move(judge);
  guarded->moving = std::move(moving);
  guarded->raise = raise;
  asio::post(core->executor, [guarded] { guarded->start(); });
}

void Agreement::change_deltas(std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas, uint64_t version,
                              DeltaChange change, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done,
                              std::optional<uint64_t> raise_stamp) {
  check_slot(slot, _core->table);
  if (!change) throw std::invalid_argument("a value-less change needs its change");
  if (names.size() > 1) throw std::invalid_argument("a value-less change names one register");
  const auto set = ReplicaSet::of(std::move(replicas), version);
  // A key of its own: a whole-value change's cache holds values, this one's summaries.
  const auto key = "deltas/" + Core::last_key(space, slot, set, names);
  auto make = [set, slot, names, change, genesis = _core->current_genesis(), self = _core->self](Ballot ballot) {
    return Attempt::deltas(set, slot, ballot, names, change, genesis, self);
  };
  auto run = std::make_shared<Run>(_core, std::move(space), slot, std::move(make), _core->time->now() + deadline, std::move(executor), std::move(done));
  run->raise = raise_stamp;
  run->make_fast = [core = _core, key, set, slot, names, change]() -> std::optional<Attempt> {
    auto last = core->take_last(key);
    if (!last) return std::nullopt;
    return Attempt::fast_deltas(set, slot, last->reserved, names, change, last->ballot, last->summaries, last->changed_at, last->local, core->self,
                                last->ancestry);
  };
  run->forget_last = [core = _core, key] { core->take_last(key); };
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
                     std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done, sched::WorkClass as) {
  // An identity change is repeatable: run again on any value, it changes nothing. Half taken, it
  // changes nothing either, so a read may name several registers.
  any_change_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, identity_change(), std::move(reduce), deadline,
                std::move(executor), std::move(done), false, {}, std::nullopt, {}, as);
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
  const auto table = this->table();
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
  const uint32_t window = _core->tuning.found_window;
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
void fan_out(const std::function<void(const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, Reply)>& send,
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
    send(nodes[i], type, payload, deadline, [gathered, shared, executor, i](std::optional<net::Bytes> answer, Unanswered) {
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
  if (names.size() > 1) throw std::invalid_argument("forget() names one register");
  forget_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, deadline, std::move(executor), std::move(done));
}

void Agreement::forget_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                          uint64_t version, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done,
                          bool only_absent, net::Progress moving) {
  const auto set = ReplicaSet::of(replicas, version);
  const auto send = [core, moving](const identity::NodeId& to, net::MessageType type, net::Bytes payload, std::chrono::milliseconds within, Reply reply) {
    core->send(to, type, std::move(payload), within, std::move(reply), {}, moving);
  };
  any_change_on(
      core, space, slot, names, replicas, version,
      // A tombstone is repeatable: written again, it is the same tombstone. A transaction's lock
      // is never buried, or the name would be free before the commit it is then ordered after.
      [only_absent](std::span<const std::optional<Bytes>> current) {
        Changed made{std::vector<std::optional<Bytes>>(current.size()), {}, {}, true};
        made.decline = std::any_of(current.begin(), current.end(), [only_absent](const auto& value) { return value && (only_absent || is_intent(*value)); });
        return made;
      },
      {}, deadline, executor,
      [space, slot, names, set, send, deadline, executor, only_absent, fingerprint = core->current_fingerprint(),
       done = std::move(done)](Outcome tombstone) mutable {
        if (tombstone.declined) tombstone.why = only_absent ? "a name holds a value again" : "a transaction has the name locked: finish it first";
        if (!tombstone.committed) return done(std::move(tombstone));
        // Taken in an attempt whose answers were lost, and written over before the next: what this
        // ballot holds is the newer value, and a tombstone sent at it would delete that.
        if (std::any_of(tombstone.values.begin(), tombstone.values.end(), [](const std::optional<Bytes>& value) { return value.has_value(); })) {
          tombstone.why = "the name was deleted, and has been written again since; what was written stays";
          return done(std::move(tombstone));
        }
        // Every replica must hold the tombstone before any forgets it: sent again, the same
        // accept, to all.
        std::vector<Ballot> changed_at;
        for (size_t i = 0; i < names.size(); ++i) changed_at.push_back(held_changed_at(tombstone, i));
        const Accept again{set,          std::nullopt, slot, tombstone.ballot, names, std::vector<std::optional<Bytes>>(names.size()), std::move(changed_at),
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
                         std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done, sched::WorkClass as) {
  catch_up_on(_core, std::move(space), slot, std::move(names), std::move(replicas), version, deadline, std::move(executor), std::move(done), as);
}

void Agreement::catch_up_on(const std::shared_ptr<Core>& core, std::string space, Slot slot, std::vector<Name> names, std::vector<identity::NodeId> replicas,
                            uint64_t version, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Outcome)> done,
                            sched::WorkClass as) {
  check_slot(slot, core->table);
  const auto set = ReplicaSet::of(std::move(replicas), version);
  // This node's store refuses to vote while catching up, so it is asked nothing, and the read commits once the others may
  // decide without it (Attempt::catching_up(), where the argument is: they meet every deciding half, so nothing that was
  // decided is missed, and the read's ballot is above every promise they hold). Nothing of this node's own is counted, so
  // a store that kept its promises catches up by the same rule. Where this node may decide by itself, the first of two or
  // one alone, the others cannot tell what it decided, and the read is refused at once by its own store. No fast path: a
  // read before a restart says nothing of what the others hold now. What committed is installed here at its ballot, and
  // the slot recorded as served by the set, which the committed read proves.
  const bool others = set.contains(core->self) && !set.may_decide({core->self});
  auto make = [set, slot, names, others, self = core->self, genesis = core->current_genesis()](Ballot ballot) {
    Attempt attempt(set, slot, ballot, names, identity_change(), {}, genesis);
    if (others) attempt.catching_up(self);
    return attempt;
  };
  auto reply = executor;
  auto run = std::make_shared<Run>(
      core, space, slot, std::move(make), core->time->now() + deadline, std::move(executor),
      [core, space, slot, names, set, reply, done = std::move(done)](Outcome outcome) mutable {
        const auto served = core->find(space);
        if (!outcome.committed || !served) return done(std::move(outcome));
        // The owner gone (a node stopped, its store kept for the next start): nothing is installed, so a catch-up begun
        // before a restart never writes over the state after it (the simulator, 2026-11-17), and no store call of it
        // begins once the agreement has stopped (the stop order's row 9). Each continuation is posted, out of the hold.
        const auto stopping = [](std::function<void(Outcome)>& tell, Outcome& out) {
          out.committed = false;
          out.why = "the node stopped before what was caught up could be installed";
          tell(std::move(out));
        };
        // Every state is given whole, so none is loaded with its value.
        const auto loading = core->into_store([&] {
          served->store->load(
              slot, names, false, false,
              [reply, next = [core, space, served, slot, set, reply, stopping, outcome = std::move(outcome), done = std::move(done)](Held held) mutable {
                // The read's ballot is above every promise at a majority of the others, not this node's
                // own: a store that kept its promises across the restart (one that syncs later) may hold a
                // higher one, which is kept, never lowered (the simulator, 2026-11-17).
                for (size_t i = 0; i < held.states.size() && i < outcome.values.size(); ++i)
                  held.states[i] = AcceptorState{std::max(held.states[i].promised, outcome.ballot),
                                                 outcome.ballot,
                                                 outcome.values[i],
                                                 held_changed_at(outcome, i),
                                                 {},
                                                 outcome.values[i].has_value(),
                                                 std::nullopt,
                                                 {},
                                                 {},
                                                 set.version,
                                                 replaced_by(held.states[i], set.version)};
                held.slot.served = set;
                held.slot.pending_from.reset();
                // The floor a purge leaves went with the lost state, and a purged name leaves nothing to
                // catch up: the read's ballot is above the floor at a majority of the others, so a stale
                // accept for a forgotten name is refused here as it is there (the review of 2026-11-17).
                held.floor = std::max(held.floor, outcome.ballot);
                // And the slot's own two: what a majority took before is told by the others' answers.
                held.slot.stamp_floor = std::max(held.slot.stamp_floor, outcome.stamp_floor.value_or(0));
                held.slot.forget_floor = std::max(held.slot.forget_floor, outcome.forget_floor);
                const auto keeping = core->into_store([&] {
                  served->store->keep(
                      slot, held,
                      [reply, next = [core, space, slot, record = held.slot, done = std::move(done), outcome = std::move(outcome)](bool kept) mutable {
                        if (kept) core->note(space, slot, record);
                        if (!kept) {
                          outcome.committed = false;
                          outcome.why = "the store could not keep what was caught up";
                        }
                        done(std::move(outcome));
                      }](AcceptorStore::Kept kept) mutable { asio::post(reply, [next = std::move(next), kept = kept.kept]() mutable { next(kept); }); });
                });
                if (!keeping) stopping(done, outcome);
              }](Held held) mutable { asio::post(reply, [next = std::move(next), held = std::move(held)]() mutable { next(std::move(held)); }); });
        });
        if (!loading) stopping(done, outcome);
      });
  run->finish_moves = true;
  run->raise = 0;
  run->as = as;
  Run::start(run);
}

namespace {

// One slot paged whole from a ready replica: its record as that replica holds it, and every name
// with the ballot that last altered it and whether it holds a value. Never a whole slot in one
// message. A replica that fails, refuses or is silent for a second is left for the next, from the
// first name; a slot that moves while paged is paged again. Holds itself through each step.
// For a node that lost its state one replica is not enough (Pages::every_name): what committed on
// the lost node and one other is unknown to the rest. So it pages as many of the set as meet every
// deciding half, and answers with every name any of them holds. The rest are asked again until the
// deadline, as replicas that restarted together are not ready at once; where this node was a deciding
// half by itself, all of them are not enough, and it says so.
enum class Pages : uint8_t { one, every_name };
struct SlotPage {
  // One replica's: its own. Every name's: the newest set the slot may be caught up under, which is
  // the highest of the settled records and those that hold this node. None: no such record.
  std::optional<ReplicaSet> record;
  // Whether the move to `record` is not known to be committed.
  bool pending = false;
  // The set that pending move leaves, as the replica told it (none from an older node).
  std::optional<ReplicaSet> pending_from;
  std::vector<Name> names;
  std::vector<Ballot> changed_at;
  std::vector<uint8_t> has_value;
};

template <class Core>
struct SlotPager : std::enable_shared_from_this<SlotPager<Core>> {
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
  Pages pages = Pages::one;
  // For every_name: what the replicas paged so far hold between them, and who they are.
  SlotPage held;
  std::set<Name, NameBefore> known;
  std::vector<identity::NodeId> paged_from;

  static void run(std::shared_ptr<Core> core, std::string space, Slot slot, contract::TimePoint until, Pages pages, asio::any_io_executor executor,
                  std::function<void(std::optional<SlotPage>, std::string)> done) {
    auto pager = std::make_shared<SlotPager>();
    pager->core = std::move(core);
    pager->space = std::move(space);
    pager->slot = slot;
    pager->until = until;
    pager->pages = pages;
    pager->executor = std::move(executor);
    pager->done = std::move(done);
    // Where to look first: the nodes whose advert says they serve the slot, then the genesis set.
    if (const auto published_by = pager->core->published(Agreement::slot_advert(pager->space)))
      for (const auto& [node, bitmap] : *published_by)
        if (slot / 8 < bitmap.size() && ((bitmap[slot / 8] >> (slot % 8)) & 1u)) pager->peers.push_back(node);
    for (const auto& node : pager->core->current_genesis().nodes)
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
    // On a later round, those already paged are not asked again.
    while (peer < peers.size() && std::find(paged_from.begin(), paged_from.end(), peers[peer]) != paged_from.end()) ++peer;
    const auto remaining = left();
    if (remaining.count() == 0)
      return done(std::nullopt, pages == Pages::one ? "slot " + std::to_string(slot) + " was not paged within the deadline" : too_few());
    if (peer >= peers.size()) {
      if (pages == Pages::one) return done(std::nullopt, "slot " + std::to_string(slot) + ": no replica answered for its names");
      return again(remaining);
    }
    NamesMessage request{space, slot, core->current_fingerprint(), after, max_names_page};
    core->send(peers[peer], net::message::agree_names, encode(request), std::min(remaining, core->tuning.page_wait),
               [self = this->shared_from_this()](std::optional<net::Bytes> reply, Unanswered) {
                 asio::post(self->executor, [self, reply = std::move(reply)]() mutable { self->paged(std::move(reply)); });
               });
  }

  std::string too_few() const {
    const auto set = serving();
    const auto heard = std::count_if(set.nodes.begin(), set.nodes.end(), [this](const auto& node) { return was_paged(node); });
    const auto others = set.nodes.size() - (set.contains(core->self) ? 1 : 0);
    return "slot " + std::to_string(slot) + ": " + std::to_string(heard) + " of the " + std::to_string(others) +
           " other replicas answered for its names, too few to know every one";
  }

  // Too few were paged: the rest once more, after a pause.
  void again(std::chrono::milliseconds remaining) {
    {
      contract::ReadLock lock(core->lifetime);
      if (core->closed) return done(std::nullopt, "the node is stopping");
    }
    peer = 0;
    core->schedule(std::min(remaining, core->tuning.page_wait), [self = this->shared_from_this()] { asio::post(self->executor, [self] { self->restart(); }); });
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
      page.pending = answer->pending;
      page.pending_from = answer->pending_from;
    } else if (answer->served != page.record || answer->pending != page.pending || answer->pending_from != page.pending_from) {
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
    if (pages == Pages::one) return done(std::move(page), {});
    gather();
    if (enough()) return done(std::move(held), {});
    if (all_paged()) return done(std::nullopt, lost_alone());
    ++peer;
    restart();
  }

  // One replica's whole page, added to what the others hold.
  void gather() {
    paged_from.push_back(peers[peer]);
    // A pending move to a set without this node may never commit: the slot is caught up under the
    // set it leaves, settled, and the move finished on the way if it must be (named order 78).
    std::optional<ReplicaSet> record = page.record;
    bool pending = page.pending;
    if (record && pending && !record->contains(core->self)) {
      record = page.pending_from;
      pending = false;
    }
    if (record) {
      const bool newer = !held.record || record->version > held.record->version;
      if (newer || (record->version == held.record->version && held.pending && !pending)) {
        held.record = record;
        held.pending = pending;
      }
    }
    for (size_t i = 0; i < page.names.size(); ++i) {
      if (!known.insert(page.names[i]).second) continue;
      held.names.push_back(page.names[i]);
      held.changed_at.push_back(page.changed_at[i]);
      held.has_value.push_back(page.has_value[i]);
    }
    ask_also(serving());
    if (page.record) ask_also(*page.record);
    if (page.pending_from) ask_also(*page.pending_from);
  }

  void ask_also(const ReplicaSet& set) {
    for (const auto& node : set.nodes)
      if (node != core->self && std::find(peers.begin(), peers.end(), node) == peers.end()) peers.push_back(node);
  }

  // The set the slot is served by, as far as is known: unrecorded, the genesis set.
  ReplicaSet serving() const { return held.record ? *held.record : core->current_genesis(); }

  bool was_paged(const identity::NodeId& node) const { return std::find(paged_from.begin(), paged_from.end(), node) != paged_from.end(); }

  // Whether the replicas paged share a node with every deciding half, this node's own state counted as lost: nothing
  // was decided that none of them holds.
  bool enough() const { return serving().may_block(paged_from); }

  bool all_paged() const {
    const auto set = serving();
    return std::all_of(set.nodes.begin(), set.nodes.end(), [this](const auto& node) { return node == core->self || was_paged(node); });
  }

  // Not enough(), though every other replica was paged: this node by itself is a deciding half (the first of two, or
  // the only one), and what it decided so went with its state. No later answer can tell it.
  std::string lost_alone() const {
    return "slot " + std::to_string(slot) + ": this node lost its state and may have decided alone what no other replica holds";
  }
};

}  // namespace

// One recovery: the wait for forgotten promises, then slot by slot, its record and names paged from
// enough ready replicas, then caught up in batches. Holds itself through each step's completion,
// and reaches only the core, never the Agreement: an Agreement going away closes the core, and
// every call after says so.
struct Agreement::Recovery : std::enable_shared_from_this<Recovery> {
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
  // Whether the slot has been caught up at all: one with no names is too, once, with none.
  bool asked = false;
  Entropy::Digest digest{};
  Outcome out;
  // The caller stated that no other node can have counted a promise of this one (RecoverOptions::alone).
  bool stated_alone = false;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  // Another node known to serve the space, which may have counted a promise of this one: one in the genesis set, or
  // one whose slot advert was heard (not the empty one a serve holds, which names no slot yet). None known says nothing of a wiped node's past, so alone is
  // only ever stated.
  std::optional<identity::NodeId> another() const {
    for (const auto& node : core->current_genesis().nodes)
      if (node != core->self) return node;
    if (!core->adverts) return std::nullopt;
    if (const auto serving = core->published(Agreement::slot_advert(space)))
      for (const auto& [node, bitmap] : *serving)
        if (node != core->self && !bitmap.empty()) return node;
    return std::nullopt;
  }

  // Why a recovery that heard from nobody ends: a wiped node cannot know by itself that it is alone.
  std::string nobody() const {
    return "slot " + std::to_string(slot) +
           " was not caught up: no other node of the space could be asked, and a node that lost its state is never taken for alone; a "
           "cluster of one that lost its store is founded again by recovering with RecoverOptions::alone";
  }

  bool stopped() const {
    contract::ReadLock lock(core->lifetime);
    return core->closed;
  }

  void begin() {
    if (stated_alone) {
      if (const auto known = another())
        return finish("RecoverOptions::alone was stated, but the space's genesis set or a slot advert names another node, " + identity::to_string(*known) +
                      ", which may have counted this node's promises");
      return begin_slot();
    }
    const auto from = core->time->now() + recovery_wait;
    if (until <= from) return finish("a recovery waits " + std::to_string(recovery_wait.count()) + " ms before it reads, and its deadline is within that");
    wait(from);
  }

  // Until no promise given before the restart can be counted.
  void wait(contract::TimePoint from) {
    if (stopped()) return finish("the node is stopping");
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(from - core->time->now());
    if (remaining.count() <= 0) return begin_slot();
    core->schedule(remaining, [self = shared_from_this(), from] { asio::post(self->executor, [self, from] { self->wait(from); }); });
  }

  void begin_slot() {
    if (slot >= core->table.slots) return finish({});
    SlotPager<Core>::run(core, space, slot, until, Pages::every_name, executor, [self = shared_from_this()](std::optional<SlotPage> page, std::string why) {
      // No other node to learn from: a cluster of one only as its caller stated, never as found.
      if (!page && why == "nobody") return self->stated_alone ? self->next_slot() : self->finish(self->nobody());
      if (!page) return self->finish("slot " + std::to_string(self->slot) + " was not caught up: " + why);
      // Not this node's slot: nothing of it to catch up here, only that it is not.
      if (page->record && !page->record->contains(self->core->self)) return self->moved(*page->record);
      // Unrecorded, it is the genesis set's, and may hold promises.
      if (!page->record) page->record = self->core->current_genesis();
      if (!page->record->contains(self->core->self)) return self->next_slot();
      self->record = page->record;
      self->names = std::move(page->names);
      self->at = 0;
      self->asked = false;
      self->digest = {};
      self->catch_batch();
    });
  }

  void next_slot() {
    ++slot;
    asio::post(executor, [self = shared_from_this()] { self->begin_slot(); });
  }

  // The slot is served by `set`, without this node: recorded, as this node may have voted for the
  // move, and be the only one of a majority of the set it left that did.
  void moved(const ReplicaSet& set) {
    const auto served = core->find(space);
    // No store call of it begins once the agreement has stopped (the stop order's row 9); each continuation is posted,
    // out of the hold.
    if (!served || !core->into_store([&] {
          served->store->load(slot, {}, false, false, [self = shared_from_this(), served, set](Held held) {
            asio::post(self->executor, [self, served, set, held = std::move(held)]() mutable { self->record_moved(*served, set, std::move(held)); });
          });
        }))
      return finish("the node is stopping");
  }

  void record_moved(Space& served, const ReplicaSet& set, Held held) {
    if (!held.slot.served || held.slot.served->version <= set.version) {
      held.slot.served = set;
      held.slot.pending_from.reset();
    }
    if (!core->into_store([&] {
          served.store->keep(slot, held, [self = shared_from_this(), record = held.slot](AcceptorStore::Kept kept) {
            asio::post(self->executor, [self, record, kept = kept.kept] {
              if (!kept) return self->finish("slot " + std::to_string(self->slot) + " was not caught up: the store could not keep its record");
              self->core->note(self->space, self->slot, record);
              self->next_slot();
            });
          });
        }))
      finish("the node is stopping");
  }

  // The slot moved while it was caught up: from its pages again, after a pause.
  void page_again() {
    if (stopped()) return finish("the node is stopping");
    core->schedule(std::min(std::max(left(), std::chrono::milliseconds(1)), core->tuning.page_wait),
                   [self = shared_from_this()] { asio::post(self->executor, [self] { self->begin_slot(); }); });
  }

  // A slot with no names is caught up once too: a transfer's promise is the slot's, and the floor the
  // catch-up leaves is above any this node forgot.
  void catch_batch() {
    if (asked && at >= names.size()) {
      // What was handed over is what this node now knows of the slot.
      if (const auto served = core->find(space); served && served->entropy) served->entropy->set(slot, digest);
      return next_slot();
    }
    const auto remaining = left();
    if (remaining.count() == 0) return finish("slot " + std::to_string(slot) + " was not caught up within the deadline");
    const auto count = std::min(core->tuning.catch_up_batch, names.size() - at);
    std::vector<Name> some(names.begin() + static_cast<std::ptrdiff_t>(at), names.begin() + static_cast<std::ptrdiff_t>(at + count));
    asked = true;
    Agreement::catch_up_on(core, space, slot, some, record->nodes, record->version, remaining, executor,
                           [self = shared_from_this(), some](Outcome caught) { self->caught(some, std::move(caught)); });
  }

  void caught(const std::vector<Name>& some, Outcome caught) {
    out.attempts += caught.attempts;
    out.finished += caught.finished;
    // A transfer finished on the way may have brought names no page listed.
    if (caught.committed && caught.finished) return begin_slot();
    if (!caught.committed && caught.serving && left().count() > 0) return page_again();
    if (!caught.committed) return finish("slot " + std::to_string(slot) + " was not caught up: " + caught.why);
    for (size_t i = 0; i < some.size() && i < caught.values.size() && i < caught.changed_at.size(); ++i) {
      // A transaction's record is this acceptor's to hold, and nothing of the host's.
      if (is_reserved(some[i])) continue;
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
    // A last keep's answer may come after the stop has begun, or after the space was let go: the store is then told
    // nothing, and the recovery did not happen (the stop order's row 9). The why says which was seen.
    if (out.committed) {
      const auto served = core->find(space);
      if (!served || !core->into_store([&] { served->store->caught_up(); })) {
        out.committed = false;
        out.why = served || core->ending ? "the node is stopping" : "its space is gone";
      }
    }
    asio::post(executor, [done = std::move(done), out = std::move(out)] { done(out); });
  }
};

// One slot's seeding of one node: a page of headers, then the values the node lacks of that page, then
// the next page. Holds itself through each step, and reaches only the core. This node's record is
// looked at with every load, so no state goes that was not held under the settled set named.
struct Agreement::Seeding : std::enable_shared_from_this<Seeding> {
  std::shared_ptr<Core> core;
  std::string space;
  Slot slot = 0;
  ReplicaSet set;
  identity::NodeId to;
  contract::TimePoint until;
  asio::any_io_executor executor;
  std::function<void(Seeded)> done;
  // Every name this node holds that counts, in byte order, each with its header.
  std::vector<Name> names;
  std::vector<NameState> headers;
  size_t at = 0;
  // Of the page asked about, the names lacked; and the one to be loaded next.
  std::vector<Name> lacked;
  size_t next = 0;
  Seed batch;
  size_t batched = 0;
  Seeded out;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  bool stopped() const {
    contract::ReadLock lock(core->lifetime);
    return core->closed || core->ending;
  }

  void finish(std::string why) {
    out.complete = why.empty();
    out.why = std::move(why);
    asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }

  // What this node holds, with the record it holds it under, given to `then` only while that record is
  // the settled set named.
  void load(std::vector<Name> some, bool every, bool values, std::function<void(Held)> then) {
    const auto served = core->find(space);
    if (!served || stopped()) return finish("the node is stopping, or serves the space no more");
    if (left().count() == 0) return finish("the node was not seeded within the deadline");
    // Kept with the completion: the store is given only a view of the names.
    const auto asked = std::make_shared<const std::vector<Name>>(std::move(some));
    const bool loading = core->into_store([&] {
      served->store->load(slot, *asked, every, values, [self = shared_from_this(), asked, then = std::move(then)](Held held) mutable {
        asio::post(self->executor, [self, then = std::move(then), held = std::move(held)]() mutable {
          if (held.slot.served != self->set || held.slot.pending_from) {
            // Only a settled one is known to serve: while its move is pending, the set before it may.
            if (held.slot.served && !held.slot.pending_from && held.slot.served->version > self->set.version) self->out.serving = held.slot.served;
            return self->finish("this node's record of the slot is not the set named, settled");
          }
          then(std::move(held));
        });
      });
    });
    if (!loading) finish("the node is stopping");
  }

  static NameState header_of(const AcceptorState& state) {
    return NameState{state.accepted, std::nullopt, state.changed_at, state.summary, holds_value(state), false, state.ancestry};
  }

  void begin() {
    if (!set.contains(core->self)) return finish("this node is not in the replica set named");
    if (set.contains(to)) return finish("the node is in the replica set named, and is not seeded");
    load({}, true, false, [self = shared_from_this()](Held held) {
      std::vector<size_t> order;
      for (size_t i = 0; i < held.names.size(); ++i)
        if (held.states[i].accepted != Ballot{} && counts_for(held.states[i], self->set.version)) order.push_back(i);
      std::sort(order.begin(), order.end(), [&held](size_t a, size_t b) { return name_before(held.names[a], held.names[b]); });
      for (const auto i : order) {
        self->names.push_back(std::move(held.names[i]));
        self->headers.push_back(header_of(held.states[i]));
      }
      self->page();
    });
  }

  // A page of headers: as many as one message may name, and about `max_piece` of them at most.
  void page() {
    if (at >= names.size()) return finish({});
    Seed asked{set, slot, {}, {}};
    size_t bytes = 0;
    while (at < names.size() && asked.names.size() < max_names && (asked.names.empty() || bytes + names[at].size() <= max_piece)) {
      bytes += names[at].size();
      asked.names.push_back(names[at]);
      asked.states.push_back(std::move(headers[at]));
      ++at;
    }
    const auto count = asked.names.size();
    send(asked, [self = shared_from_this(), count](const SeedAnswer& answer) {
      self->lacked.clear();
      for (const auto i : answer.lacks) {
        if (i >= count) return self->finish("the node's answer names more than it was asked about");
        self->lacked.push_back(self->names[self->at - count + i]);
      }
      self->out.names += count;
      self->next = 0;
      self->fill();
    });
  }

  // One value after another until a batch is full or the page's are all loaded. Each is loaded alone, as
  // nothing says beforehand how large it is.
  void fill() {
    if (next >= lacked.size()) return batch.names.empty() ? page() : deliver(taken());
    load({lacked[next]}, false, true, [self = shared_from_this()](Held held) {
      const auto& name = self->lacked[self->next];
      // Forgotten since its header went: nothing to send.
      if (held.states.empty() || held.states[0].accepted == Ballot{} || !counts_for(held.states[0], self->set.version)) {
        ++self->next;
        return self->fill();
      }
      auto state = header_of(held.states[0]);
      state.value = std::move(held.states[0].value);
      const auto size = name.size() + (state.value ? state.value->size() : 0);
      // Past a batch: what is gathered goes, and this one begins the next. Nothing of this is touched once
      // that is sent, as its answer carries on from here, on another thread perhaps.
      std::optional<Seed> full;
      if (!self->batch.names.empty() && self->batched + size > max_piece) full = self->taken();
      self->batch.names.push_back(name);
      self->batch.states.push_back(std::move(state));
      self->batched += size;
      ++self->next;
      full ? self->deliver(std::move(*full)) : self->fill();
    });
  }

  Seed taken() {
    batched = 0;
    return std::exchange(batch, {});
  }

  void deliver(Seed sent) {
    sent.set = set;
    sent.slot = slot;
    size_t bytes = 0;
    for (const auto& state : sent.states) bytes += state.value ? state.value->size() : 0;
    send(sent, [self = shared_from_this(), count = sent.names.size(), bytes](const SeedAnswer& answer) {
      if (!answer.lacks.empty()) return self->finish("the store gave no value for a name it says holds one");
      self->out.sent += count;
      self->out.bytes += bytes;
      self->fill();
    });
  }

  void send(const Seed& seed, std::function<void(const SeedAnswer&)> then) {
    if (stopped()) return finish("the node is stopping");
    const auto remaining = left();
    if (remaining.count() == 0) return finish("the node was not seeded within the deadline");
    net::Bytes payload;
    try {
      payload = encode(SeedMessage{space, seed, core->current_fingerprint()});
    } catch (const std::invalid_argument& refused) {
      return finish(refused.what());
    }
    core->send(to, net::message::agree_seed, std::move(payload), remaining,
               [self = shared_from_this(), then = std::move(then)](std::optional<net::Bytes> reply, Unanswered unanswered) mutable {
                 asio::post(self->executor, [self, then = std::move(then), reply = std::move(reply), why = std::move(unanswered.why)] {
                   if (!reply) return self->finish("the node did not answer: " + why);
                   SeedAnswer answer;
                   try {
                     answer = decode_seed_answer(*reply);
                   } catch (const net::DecodeError& malformed) {
                     return self->finish(std::string("the node's answer could not be read: ") + malformed.what());
                   }
                   if (answer.refused) {
                     self->out.serving = answer.refused->serving;
                     return self->finish("the node refused: " + answer.refused->why);
                   }
                   then(answer);
                 });
               });
  }
};

void Agreement::recorded(std::string space, Slot slot, asio::any_io_executor executor, std::function<void(std::optional<SlotState>)> done) {
  check_slot(slot, _core->table);
  const auto served = _core->find(space);
  if (!served) return asio::post(executor, [done = std::move(done)] { done(std::nullopt); });
  // A node ending reads nothing: none, as for a space it does not serve.
  const bool loading = _core->into_store([&] {
    served->store->load(slot, {}, false, false, [executor, done = std::move(done)](Held held) mutable {
      asio::post(executor, [done = std::move(done), record = std::move(held.slot)]() mutable { done(std::move(record)); });
    });
  });
  if (!loading) asio::post(executor, [done = std::move(done)] { done(std::nullopt); });
}

void Agreement::seed(std::string space, Slot slot, std::vector<identity::NodeId> replicas, uint64_t version, identity::NodeId to,
                     std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Seeded)> done) {
  check_slot(slot, _core->table);
  auto seeding = std::make_shared<Seeding>();
  seeding->core = _core;
  seeding->space = std::move(space);
  seeding->slot = slot;
  seeding->set = ReplicaSet::of(std::move(replicas), version);
  seeding->to = to;
  seeding->until = _core->time->now() + deadline;
  seeding->executor = std::move(executor);
  seeding->done = std::move(done);
  seeding->begin();
}

// Anti-entropy for one space: one slot per tick, every slot once per interval. A slot this node
// serves is paged from a replica, its digest compared with what notices told this node, and on a
// mismatch two rounds running (or nothing known yet) its names are read strictly and each delivered
// as a repair notice. Ends when the space is unserved or the Agreement goes.
struct Agreement::Repair : std::enable_shared_from_this<Repair> {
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
      if (core->closed || core->ending) return;
    }
    const auto served = core->find(space);
    if (!served || !served->entropy) return;
    const auto at = slot;
    slot = (slot + 1) % core->table.slots;
    // This node's own acceptor first, asked under the hold: one still catching up compares nothing, one ending nothing
    // and no more.
    bool ready = false;
    if (!core->into_store([&] { ready = served->store->ready(); })) return;
    if (!ready) return schedule();
    SlotPager<Core>::run(core, space, at, core->time->now() + interval, Pages::one, served->executor,
                         [self = shared_from_this(), core, served, at](std::optional<SlotPage> page, std::string) {
                           if (!page || !page->record || !page->record->contains(core->self)) return self->schedule();
                           Entropy::Digest theirs{};
                           // Without the transactions' records, as no notice tells of one.
                           std::vector<Name> names;
                           for (size_t i = 0; i < page->names.size(); ++i) {
                             if (is_reserved(page->names[i])) continue;
                             if (page->has_value[i]) Entropy::fold(theirs, Entropy::hash(page->names[i], version_of(page->changed_at[i])));
                             names.push_back(std::move(page->names[i]));
                           }
                           if (!served->entropy->compare(at, theirs)) return self->schedule();
                           self->repair(core, served, at, *page->record, std::move(names), 0, Entropy::Digest{});
                         });
  }

  void repair(const std::shared_ptr<Core>& core, const std::shared_ptr<Space>& served, Slot at, ReplicaSet record, std::vector<Name> names, size_t from,
              Entropy::Digest digest) {
    if (from >= names.size()) {
      served->entropy->set(at, digest);
      served->entropy->repaired(names.size());
      return schedule();
    }
    const auto count = std::min(core->tuning.catch_up_batch, names.size() - from);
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

// One pass over one owed slot (Owed): its names are paged from every member that answers, this node's own acceptor included,
// and each whose newest change no more than half of the set holds is read the full way, which writes it to the rest. The
// first of an even set commits such a read alone too, so a name counts as brought over by its accept's answers, never by the commit.
// Everything of a pass runs on its strand.
struct Agreement::Owing : std::enable_shared_from_this<Owing> {
  // A slot not settled waits the tuning's page wait, doubled at each miss up to so many times; a member that does not answer, the same.
  static constexpr uint32_t doublings = 5;
  // The longest one name may take: a large value over a slow link. A silent member's accept holds up no pass: the run goes on without it after its round.
  static constexpr std::chrono::minutes longest{5};

  std::shared_ptr<Core> core;
  std::shared_ptr<Space> served;
  asio::strand<asio::any_io_executor> strand;
  Slot slot = 0;
  ReplicaSet set;
  uint64_t noted = 0;
  // The members asked for this page of names, with what each answered; and the name it begins after.
  std::map<identity::NodeId, std::optional<NamesAnswer>> pages;
  size_t waiting = 0;
  std::optional<Name> after;
  std::optional<Name> next;
  std::deque<Name> behind;
  // Names a read did not bring over in this pass: left to the next, so one that cannot be holds up no other.
  std::set<Name, NameBefore> missed;

  Owing(std::shared_ptr<Core> owner, std::shared_ptr<Space> space)
      : core(std::move(owner)), served(std::move(space)), strand(asio::make_strand(served->executor)) {}

  static std::chrono::milliseconds pause(const Core& core, uint32_t misses) {
    return core.tuning.page_wait * (int64_t{1} << std::min(misses > 0 ? misses - 1 : 0, doublings));
  }

  // Books the next pass for when the first slot is due, unless one is running or a wait ends by then.
  static void wake(const std::shared_ptr<Core>& core, const std::shared_ptr<Space>& served) {
    auto& owed = served->owed;
    uint64_t turn = 0;
    std::chrono::milliseconds wait{0};
    {
      contract::Lock lock(owed.mutex);
      if (owed.busy || owed.slots.empty()) return;
      const auto ready = owed.first()->second.ready();
      if (owed.waiting && owed.wakes <= ready) return;
      owed.waiting = true;
      owed.wakes = ready;
      turn = ++owed.turn;
      wait = std::max(std::chrono::ceil<std::chrono::milliseconds>(owed.wakes - core->time->now()), std::chrono::milliseconds(0));
    }
    core->schedule(wait, [weak = std::weak_ptr<Core>(core), held = std::weak_ptr<Space>(served), turn] {
      const auto owner = weak.lock();
      const auto space = held.lock();
      if (owner && space && !owner->stopped() && owner->find(space->name) == space) begin(owner, space, turn);
    });
  }

  static void begin(const std::shared_ptr<Core>& core, const std::shared_ptr<Space>& served, uint64_t turn) {
    auto pass = std::make_shared<Owing>(core, served);
    auto& owed = served->owed;
    {
      contract::Lock lock(owed.mutex);
      if (owed.busy || turn != owed.turn) return;
      owed.waiting = false;
      if (owed.slots.empty()) return;
      const auto first = owed.first();
      // An accept sent since this was booked may put it off.
      if (first->second.ready() <= core->time->now()) {
        owed.busy = true;
        pass->slot = first->first;
        pass->set = first->second.set;
        pass->noted = first->second.noted;
      }
    }
    if (pass->noted == 0) return wake(core, served);
    asio::post(pass->strand, [pass] { pass->ask(); });
  }

  // The next page of names, of every member not known to be away.
  void ask() {
    pages.clear();
    std::optional<contract::TimePoint> back;
    {
      const auto now = core->time->now();
      contract::Lock lock(served->owed.mutex);
      for (const auto& node : set.nodes) {
        const auto away = served->owed.away.find(node);
        if (away == served->owed.away.end() || away->second.until <= now)
          pages.emplace(node, std::nullopt);
        else
          back = back ? std::min(*back, away->second.until) : away->second.until;
      }
    }
    if (pages.size() * 2 <= set.nodes.size()) return finish(false, back);
    waiting = pages.size();
    const auto request = encode(NamesMessage{served->name, slot, core->current_fingerprint(), after, max_names_page});
    std::vector<identity::NodeId> asked;
    for (const auto& [node, _] : pages) asked.push_back(node);
    for (const auto& node : asked)
      core->send(
          node, net::message::agree_names, request, core->tuning.page_wait,
          [self = shared_from_this(), node](std::optional<net::Bytes> reply, Unanswered) {
            asio::post(self->strand, [self, node, reply = std::move(reply)] { self->paged(node, reply); });
          },
          {}, {}, sched::WorkClass::speculative);
  }

  void paged(const identity::NodeId& node, const std::optional<net::Bytes>& reply) {
    std::optional<NamesAnswer> answer;
    if (reply) try {
        answer = decode_names_answer(*reply);
      } catch (const net::DecodeError&) {
      }
    // A page that says more follows and names nothing leads nowhere.
    const bool usable = answer && !answer->refused && (!answer->more || !answer->names.empty());
    {
      contract::Lock lock(served->owed.mutex);
      if (usable) {
        served->owed.away.erase(node);
      } else {
        auto& away = served->owed.away[node];
        away.until = core->time->now() + pause(*core, ++away.misses);
      }
    }
    if (usable)
      pages[node] = std::move(answer);
    else
      pages.erase(node);
    if (--waiting == 0) compare();
  }

  void compare() {
    if (pages.size() * 2 <= set.nodes.size()) return finish(false);
    // The slot has moved: its new set, from the first name.
    const ReplicaSet* newest = nullptr;
    for (const auto& [_, page] : pages)
      if (page->served && page->served->version > (newest ? newest : &set)->version) newest = &*page->served;
    if (newest) {
      set = *newest;
      after.reset();
      return ask();
    }
    // Compared up to where every page reaches.
    next.reset();
    const NameBefore before{};
    for (const auto& [_, page] : pages)
      if (page->more && (!next || before(page->names.back(), *next))) next = page->names.back();
    struct Newest {
      Ballot changed_at;
      bool has_value = false;
      size_t held = 0;
      size_t named = 0;
      bool on_its_way = false;
    };
    std::map<Name, Newest, NameBefore> names;
    for (const auto& [_, page] : pages)
      for (size_t i = 0; i < page->names.size() && !(next && before(*next, page->names[i])); ++i) {
        auto& each = names[page->names[i]];
        const auto& at = page->changed_at[i];
        const bool has_value = page->has_value[i] != 0;
        if (!page->on_its_way.empty() && page->on_its_way[i]) each.on_its_way = true;
        if (each.named++ == 0 || std::tie(at, has_value) > std::tie(each.changed_at, each.has_value)) {
          each.changed_at = at;
          each.has_value = has_value;
          each.held = 1;
        } else if (at == each.changed_at && has_value == each.has_value) {
          ++each.held;
        }
      }
    behind.clear();
    for (const auto& [name, each] : names) {
      // A member without the name at all agrees with one that holds it as removed.
      const auto held = each.held + (each.has_value ? 0 : pages.size() - each.named);
      if (held * 2 > set.nodes.size() || missed.contains(name)) continue;
      // An accept that may yet bring it is on its way from a member: left to that, and looked at again on a later pass.
      if (each.on_its_way)
        missed.insert(name);
      else
        behind.push_back(name);
    }
    bring();
  }

  // One name at a time, as each may hold a large value.
  void bring() {
    if (core->stopped()) return finish(false);
    {
      // Again here, as a write may have begun since the page.
      contract::Lock lock(served->owed.mutex);
      while (!behind.empty() && served->owed.on_its_way(slot, behind.front())) {
        missed.insert(std::move(behind.front()));
        behind.pop_front();
      }
    }
    if (behind.empty()) {
      if (!next) return finish(missed.empty());
      after = next;
      return ask();
    }
    auto name = std::move(behind.front());
    behind.pop_front();
    // Never the fast path, which a member behind refuses.
    auto make = [set = set, slot = slot, name, genesis = core->current_genesis()](Ballot ballot) {
      return Attempt(set, slot, ballot, {name}, identity_change(), {}, genesis);
    };
    auto run = std::make_shared<Run>(core, served->name, slot, std::move(make), core->time->now() + longest, strand, [](const Outcome&) {});
    run->finish_moves = true;
    run->as = sched::WorkClass::speculative;
    run->spread = [self = shared_from_this(), name](bool held) {
      if (held) return self->bring();
      // Asked again before the next name: a member that has gone away ends the pass there.
      self->missed.insert(name);
      self->ask();
    };
    Run::start(run);
  }

  // `back`: when a member away is next asked, and the slot not before it.
  void finish(bool held, std::optional<contract::TimePoint> back = std::nullopt) {
    auto& owed = served->owed;
    {
      const auto now = core->time->now();
      contract::Lock lock(owed.mutex);
      owed.busy = false;
      if (const auto at = owed.slots.find(slot); at != owed.slots.end()) {
        auto& entry = at->second;
        if (held && entry.noted == noted) {
          owed.slots.erase(at);
        } else {
          if (set.version > entry.set.version) entry.set = set;
          entry.misses = held ? 0 : entry.misses + 1;
          entry.due = back ? *back : now + pause(*core, entry.misses);
        }
      }
    }
    wake(core, served);
  }
};

uint64_t Agreement::owe(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set,
                        std::optional<contract::TimePoint> until) {
  const auto served = core->find(space);
  if (!served) return 0;
  uint64_t note = 0;
  {
    const auto due = core->time->now() + core->tuning.page_wait;
    contract::Lock lock(served->owed.mutex);
    const auto [at, fresh] = served->owed.slots.try_emplace(slot);
    auto& entry = at->second;
    note = entry.noted = ++served->owed.notes;
    if (fresh) entry.due = due;
    if (fresh || set.version > entry.set.version) entry.set = set;
    if (until)
      entry.sending.emplace(note, *until);
    else
      entry.standing = true;
  }
  Owing::wake(core, served);
  return note;
}

void Agreement::accept_ended(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set, uint64_t note, bool held) {
  const auto served = core->find(space);
  if (!served) return;
  {
    contract::Lock lock(served->owed.mutex);
    const auto at = served->owed.slots.find(slot);
    if (at != served->owed.slots.end()) {
      auto& entry = at->second;
      entry.sending.erase(note);
      if (!held) entry.standing = true;
      if (!entry.standing && entry.sending.empty()) served->owed.slots.erase(at);
    } else if (held) {
      return;
    }
  }
  if (!held) {
    owe(core, space, slot, set);
    return;
  }
  Owing::wake(core, served);
}

size_t Agreement::owed_slots(const std::string& space) const {
  const auto served = _core->find(space);
  if (!served) return 0;
  contract::Lock lock(served->owed.mutex);
  return served->owed.slots.size();
}

// A transaction's record is cleared in `slot`, or was read as gone there: either leaves its name on every replica,
// without a value. Forgotten a batch at a time, as each batch raises the space's floor, and behind whoever
// cleared it. Only a node of the set may forget there: for one outside it, the member that made the step does this.
void Agreement::forget_cleared(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, const ReplicaSet& set, const Name& record) {
  if (!set.contains(core->self)) return;
  auto due = core->note_cleared(space, slot, set, record);
  if (!due) return;
  auto& [at, batch] = *due;
  forget_on(
      core, space, at, {batch.names.begin(), batch.names.end()}, batch.set.nodes, batch.set.version, core->tuning.resolve_wait, core->executor,
      [](const Outcome&) {}, true);
}

// One transaction: lay the record with the first part, then every other part, run the function once,
// decide by one change of the record, answer, then resolve. Only this decides it committed, so once
// it gives up, every intent may go back to what it kept whatever the record says. Holds itself
// through each step, and reaches only the core.
struct Agreement::Transacting : std::enable_shared_from_this<Transacting> {
  using Values = std::vector<std::vector<std::optional<Bytes>>>;

  std::shared_ptr<Core> core;
  std::string space;
  std::vector<TxnPart> parts;
  TxnOptions options;
  std::function<TxnChanged(const Values&)> fn;
  contract::TimePoint until;
  // Its steps' own, one at a time whatever the caller's executor is doing; only answers go to the caller's.
  asio::any_io_executor steps;
  asio::any_io_executor executor;
  std::function<void(TxnOutcome)> done;
  std::function<void(std::string)> resolved;
  TxnId id;
  Name record;
  Values current;
  size_t answered = 0;
  // Part by part, how often it was tried again for another transaction's intent.
  std::vector<uint32_t> looks;
  bool failing = false;
  TxnOutcome out;
  // Where its record lives, and the set that serves it.
  Slot home = 0;
  ReplicaSet home_set;
  // What the decide writes over the pending record, but for its stamps; and what its stamp is above.
  std::shared_ptr<TxnRecord> decision;
  uint64_t after = 0;
  // The highest stamp floor its locks were told: at least the stamp of every transaction resolved or guarded in
  // its slots before them.
  uint64_t floor = 0;
  // What resolves a part that names no register.
  Resolver resolver;
  // Whether a try of the first lock has found this transaction's record: from then on one that is missing was
  // decided and cleared. The transaction is one object, held by its steps and never copied, and the first
  // lock's tries follow one another, so each sees what the last one found; no other part is tried before it.
  bool record_seen = false;
  // Whether the guards of the record's slot are checked in a round of their own after all: a holder of one has to be
  // aborted between the check and the commit.
  bool own_round = false;
  // Holders met in the checks that had committed or gone, and those aborted for this transaction.
  std::set<TxnId> ended;
  std::vector<Guarded::Holder> aborted;
  // Guards alone: who said what in the round of checks that passed, every guarded slot's taken together. Told
  // only if the transaction commits on them (TxnOutcome::accepted).
  std::vector<identity::NodeId> checks_accepted;
  std::vector<identity::NodeId> checks_refused;
  std::vector<identity::NodeId> checks_silent;

  // What a change or a read of one record found: where it stands and the record, or no state and
  // the outcome's reason.
  static std::pair<std::optional<TxnState>, TxnRecord> standing(Outcome& read) {
    if (!read.committed) return {};
    if (!read.values.at(0)) return {TxnState::gone, TxnRecord{}};
    try {
      auto record = decode_record(*read.values[0]);
      return {record.state, std::move(record)};
    } catch (const std::runtime_error& error) {
      read.why = error.what();
      return {};
    }
  }

  // `slot`, whose intents a hosted system laid itself, given to its resolver for no longer than `within`; on
  // `steps`, where `then` is run once. Only the timer holds what waits, so a `done` kept past the node holds
  // nothing of it.
  static void hand_over(const std::shared_ptr<Core>& core, const asio::any_io_executor& steps, const Resolver& resolver, Slot slot, const TxnId& id,
                        TxnState state, uint64_t stamp, std::chrono::milliseconds within, std::function<void(Outcome)> then) {
    struct Waiting {
      asio::any_io_executor steps;
      std::function<void(Outcome)> then;
    };
    auto waiting = std::make_shared<Waiting>(Waiting{steps, std::move(then)});
    const auto answer = [](const std::shared_ptr<Waiting>& told, std::string why) {
      asio::post(told->steps, [told, why = std::move(why)] {
        if (!told->then) return;
        Outcome out;
        out.committed = why.empty();
        out.why = why;
        std::exchange(told->then, nullptr)(std::move(out));
      });
    };
    core->schedule(within, [waiting, answer, within] {
      answer(waiting, "the system that laid its intents did not answer within " + std::to_string(within.count()) + " ms");
    });
    try {
      resolver(slot, id, state, stamp, [held = std::weak_ptr<Waiting>(waiting), answer](std::string why) {
        if (const auto still = held.lock()) answer(still, std::move(why));
      });
    } catch (const std::exception& error) {
      answer(waiting, std::string("the system that laid its intents failed: ") + error.what());
    } catch (...) {
      answer(waiting, "the system that laid its intents failed");
    }
  }

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  // The record of a transaction whose intents its owner lays itself, pending, before any of them; `then`
  // is told, and one that was not heard is cleared behind it, as nobody will ever end it.
  void begin(std::function<void(Outcome)> then) {
    auto lay = step_of(TxnStep::Kind::begin, {record});
    lay.expiry_stamp = id.stamp() + options.lifetime;
    on_record(std::move(lay), until, [self = shared_from_this(), then = std::move(then)](Outcome result, const TxnTold&) {
      if (result.declined) result.why = "its record was aborted by another before it was heard to be written";
      const bool begun = result.committed;
      then(std::move(result));
      if (!begun)
        self->on_record(self->step_of(TxnStep::Kind::clear, {self->record}), self->resolve_by(),
                        [self](const Outcome& cleared, const TxnTold&) { self->forget_record(cleared); });
    });
  }

  TxnStep step_of(TxnStep::Kind kind, std::vector<Name> names) const {
    TxnStep step;
    step.kind = kind;
    step.id = id;
    step.names = std::move(names);
    return step;
  }
  // One step where `slot` is now served, which every later step of this transaction begins at.
  void take(Slot slot, ReplicaSet set, TxnStep step, contract::TimePoint by, std::function<void(Outcome, const TxnTold&)> then) {
    const auto known = set.version;
    Agreement::step_on(
        core, space, slot, std::move(set), std::move(step), by, steps,
        [self = shared_from_this(), slot, known, then = std::move(then)](Outcome result, const TxnTold& told, const ReplicaSet& on) {
          const auto& served = !result.committed && result.serving && result.serving->version > on.version ? *result.serving : on;
          if (served.version > known) self->moved(slot, served);
          auto& forwarded = self->out.forwarded;
          forwarded.insert(forwarded.end(), result.forwarded.begin(), result.forwarded.end());
          then(std::move(result), told);
        },
        options.serving);
  }
  void take(size_t i, TxnStep step, contract::TimePoint by, std::function<void(Outcome, const TxnTold&)> then) {
    take(parts[i].slot, ReplicaSet::of(parts[i].replicas, parts[i].version), std::move(step), by, std::move(then));
  }
  // Two steps may learn of moves out of order: the newest is kept.
  void moved(Slot slot, const ReplicaSet& set) {
    if (slot == home && set.version > home_set.version) home_set = set;
    for (auto& part : parts)
      if (part.slot == slot && set.version > part.version) {
        part.replicas = set.nodes;
        part.version = set.version;
      }
    const auto at = std::find_if(out.moved.begin(), out.moved.end(), [slot](const auto& one) { return one.first == slot; });
    if (at == out.moved.end())
      out.moved.emplace_back(slot, set);
    else if (set.version > at->second.version)
      at->second = set;
  }

  void tell(TxnOutcome outcome) {
    Guarded::give_back(core, space, options.serving, std::exchange(aborted, {}));
    if (!done) return;
    asio::post(executor, [done = std::move(done), outcome = std::move(outcome)] { done(outcome); });
    done = nullptr;
  }
  void tell_resolved(std::string why) {
    if (resolved) asio::post(executor, [resolved = std::move(resolved), why = std::move(why)] { resolved(why); });
    resolved = nullptr;
  }

  // Refused before anything is written: for how it was made, unless `how` says otherwise.
  void refuse(std::optional<size_t> part, std::string why, TxnEnded how = TxnEnded::refused) {
    out.refused_part = part;
    out.why = std::move(why);
    out.ended = how;
    tell(out);
    tell_resolved({});
  }

  void start() {
    out.id = id;
    current.assign(parts.size(), {});
    looks.assign(parts.size(), 0);
    if (parts.size() > max_txn_parts)
      return refuse(std::nullopt, "a transaction of " + std::to_string(parts.size()) + " parts: one has at most " + std::to_string(max_txn_parts));
    for (size_t i = 0; i < parts.size(); ++i) {
      const auto& part = parts[i];
      if (part.slot >= core->table.slots) return refuse(i, "part " + std::to_string(i) + "'s slot is past this cluster's table");
      if (part.names.empty() && part.guards.empty()) return refuse(i, "part " + std::to_string(i) + " names no register and has no guard");
      // The first part's change names the record too.
      if (part.names.size() + (i == 0 ? 1 : 0) > max_names)
        return refuse(i, "part " + std::to_string(i) + " names " + std::to_string(part.names.size()) + " registers: one change names at most " +
                             std::to_string(max_names) + ", the record beside the first part's included");
      for (const auto& name : part.names)
        if (is_reserved(name)) return refuse(i, "part " + std::to_string(i) + " names a register under the reserved prefix");
      if (part.replicas.empty()) return refuse(i, "part " + std::to_string(i) + "'s set has no node in it");
      for (size_t j = 0; j < i; ++j)
        if (parts[j].slot == part.slot) return refuse(i, "parts " + std::to_string(j) + " and " + std::to_string(i) + " are one slot: one part per slot");
    }
    home = parts[0].slot;
    home_set = ReplicaSet::of(parts[0].replicas, parts[0].version);
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].guards.empty()) continue;
      const auto set = "a replica of part " + std::to_string(i) + "'s set does not publish that ";
      // The cluster's to mend, not the transaction's: it is as good as it was once every replica publishes them.
      if (!core->guards_served(space, ReplicaSet::of(parts[i].replicas, parts[i].version)))
        return refuse(i, set + "it checks guards: nothing was sent", TxnEnded::unreached);
      if (!core->stamps_served(space, parts[i].replicas)) return refuse(i, set + "its store keeps the stamp floor: nothing was sent", TxnEnded::unreached);
    }
    // Guards alone write nothing, so there is no record of them.
    if (!writes()) return compute();
    // The record first, so that whoever meets an intent can read where its transaction stands.
    lock(0);
  }

  // Lays this transaction's intent on each of the part's names, and on the first part the record,
  // pending. Repeatable, an intent of its own being laid again as it is, but for the laying of the record:
  // that is done once. A record laid by a try that was not heard may have had its floor raised by a reader,
  // been aborted, cleared and forgotten; a second would have no floor, and could commit below that reader.
  // So where no record is found and an earlier try may have laid one, the transaction ends aborted. A try
  // that every acceptor refused laid none, and is made again.
  void lock(size_t i) {
    auto names = parts[i].names;
    if (i == 0) names.push_back(record);
    auto step = step_of(TxnStep::Kind::lock, std::move(names));
    step.record_slot = home;
    step.with_record = i == 0;
    step.record_seen = record_seen;
    step.expiry_stamp = id.stamp() + options.lifetime;
    take(i, std::move(step), until, [self = shared_from_this(), i](Outcome result, const TxnTold& told) {
      if (told.record_seen) self->record_seen = true;
      self->locked(i, told.theirs, std::move(result));
    });
  }

  void locked(size_t i, const std::optional<Intent>& theirs, Outcome result) {
    if (result.declined && theirs) return meet(i, *theirs);
    if (result.declined) return part_done(i, "'s record was aborted by another before it was locked", TxnEnded::aborted);
    // The change's outcome may be unknown, the transaction's is not: without a record laid there is no commit.
    if (!result.committed && i == 0 && result.unknown)
      return part_done(
          i, " was not locked, and nothing of this transaction is written: its record is laid once, and an earlier try may have laid it (" + result.why + ")",
          TxnEnded::aborted);
    // Whatever kept the lock from being laid, a step says it in words alone: told as not reached.
    if (!result.committed)
      return part_done(i, (looks[i] ? " holds a name another transaction had locked, and" : "") + std::string(" was not locked: ") + result.why,
                       TxnEnded::unreached);
    floor = std::max(floor, result.stamp_floor.value_or(0));
    std::string why;
    for (size_t n = 0; n < parts[i].names.size(); ++n) {
      auto held = own_intent(id, result.values[n]);
      // Laid by an attempt whose answers were lost, and resolved by another since.
      if (!held) why = " was locked and taken back by another";
      current[i].push_back(held ? std::move(held->kept) : std::nullopt);
    }
    const auto how = why.empty() ? TxnEnded::none : TxnEnded::aborted;
    part_done(i, std::move(why), how);
  }

  // Another transaction has a name of this part. What can be finished of it is, whatever its expiry
  // when this one is the older; then the lock is tried again. The younger only waits, so no two wait
  // for each other.
  void meet(size_t i, const Intent& theirs) {
    if (failing || left().count() == 0) return part_done(i, " holds a name another transaction has locked", TxnEnded::unreached);
    std::optional<uint64_t> judged_at;
    if (theirs.id < id) try {
        judged_at = options.now();
      } catch (const std::exception&) {
        // No stamp to judge an expiry by: nothing has expired at zero.
        judged_at = 0;
      }
    Agreement::finish_on(core, space, theirs, parts[i], options.serving, judged_at, true, left(), steps,
                         [self = shared_from_this(), i](std::optional<TxnState> state, const TxnRecord&, Outcome read) {
                           if (!state)
                             return self->part_done(i, " holds a name another transaction has locked, whose record could not be read: " + read.why,
                                                    TxnEnded::unreached);
                           self->look_again(i);
                         });
  }

  void look_again(size_t i) {
    Agreement::pause_on(core, looks[i]++, left(), steps, [self = shared_from_this(), i] {
      if (self->failing || self->left().count() == 0) return self->part_done(i, " holds a name another transaction has locked", TxnEnded::unreached);
      self->lock(i);
    });
  }

  // A part locked, or why it is not, and how that ends the transaction: told once for each part tried. The first
  // part that failed is the one told.
  void part_done(size_t i, std::string why, TxnEnded how) {
    ++answered;
    if (!why.empty() && !failing) {
      failing = true;
      out.refused_part = i;
      out.why = "part " + std::to_string(i) + why;
      out.ended = how;
    }
    if (i == 0) {
      // Without its record no other part is tried.
      if (failing) return give_up();
      for (size_t next = 1; next < parts.size(); ++next)
        if (!parts[next].names.empty()) lock(next);
    }
    // The first part is always locked, for the record; another only for names of its own.
    const auto needed = 1 + std::count_if(parts.begin() + 1, parts.end(), [](const TxnPart& part) { return !part.names.empty(); });
    if (answered < static_cast<size_t>(needed)) return;
    if (failing) return give_up();
    compute();
  }

  void compute() {
    TxnChanged made;
    try {
      made = fn(current);
    } catch (const std::exception& error) {
      // The same function over the same values fails again: refused as made.
      out.why = std::string("the transaction's function failed: ") + error.what();
      out.ended = TxnEnded::refused;
      return give_up();
    } catch (...) {
      out.why = "the transaction's function failed";
      out.ended = TxnEnded::refused;
      return give_up();
    }
    if (made.decline) {
      out.declined = true;
      out.why = "declined";
      return give_up();
    }
    if (out.why = unusable(made); !out.why.empty()) {
      out.ended = TxnEnded::refused;
      return give_up();
    }
    decision = std::make_shared<TxnRecord>();
    decision->state = TxnState::committed;
    decision->expiry_stamp = id.stamp() + options.lifetime;
    // A part of guards alone has nothing to resolve, so the record does not name it.
    for (size_t p = 0; p < parts.size(); ++p) {
      if (parts[p].names.empty()) continue;
      decision->slots.push_back(parts[p].slot);
      decision->names.push_back(parts[p].names);
      decision->values.push_back(made.values[p]);
    }
    // Every new value is in the one record.
    if (const auto size = record_size(*decision); size > max_value) {
      out.why = "the transaction's new values make a record of " + std::to_string(size) + " bytes: one value is at most " + std::to_string(max_value);
      out.ended = TxnEnded::refused;
      return give_up();
    }
    out.values = std::move(made.values);
    out.result = std::move(made.result);
    if (floor == std::numeric_limits<uint64_t>::max()) {
      return refuse_commit("a slot's stamp floor is the largest stamp, and none is above it", TxnEnded::refused);
    }
    after = std::max(made.after, floor);
    decide();
  }

  // Why what the function made cannot be written; empty when it can.
  std::string unusable(const TxnChanged& made) const {
    if (made.values.size() != parts.size())
      return "the transaction's function answered " + std::to_string(made.values.size()) + " parts for " + std::to_string(parts.size());
    for (size_t p = 0; p < parts.size(); ++p) {
      if (made.values[p].size() != parts[p].names.size())
        return "the transaction's function answered " + std::to_string(made.values[p].size()) + " values for part " + std::to_string(p) + "'s " +
               std::to_string(parts[p].names.size()) + " names";
      for (const auto& value : made.values[p])
        if (value && is_intent(*value)) return "a new value in part " + std::to_string(p) + " is itself an intent, and would be taken for a transaction's";
    }
    if (made.after == std::numeric_limits<uint64_t>::max()) return "the transaction must commit after the largest stamp, and none is above it";
    return {};
  }

  // Not committed, and never will be: told at once, then every name given back and the record cleared. Never
  // unknown: the owner's own decide is all that writes a commit, and it was not sent, or was answered with
  // the record already decided or gone. A lock still on its way lays nothing that commits.
  void give_up() {
    tell(out);
    if (!parts.empty() && !writes()) return tell_resolved({});
    resolve(TxnState::aborted, {});
  }

  void refuse_commit(std::string why, TxnEnded how) {
    out.why = std::move(why);
    out.ended = how;
    out.values.clear();
    out.result.clear();
    give_up();
  }

  // The record from pending to committed, with every new value: the one decision. Its stamp is
  // worked out in the change, from the record it replaces, so it is above every floor a reader has
  // left there, whichever of the two came last.
  void decide() {
    uint64_t stamp = 0;
    try {
      stamp = options.now();
    } catch (const std::exception& error) {
      // The hybrid clock issues none while the node's clock is out of bounds.
      return refuse_commit(std::string("there is no stamp to commit at: ") + error.what(), TxnEnded::unreached);
    }
    if (checks_first()) return check(std::max(stamp, after + 1));
    auto commit = step_of(TxnStep::Kind::commit, {record});
    commit.decision = *decision;
    commit.stamp = stamp;
    commit.after = after;
    // A stepwise transaction (Transaction) has no parts, and so no guards.
    if (guarded()) return decide_guarded(std::move(commit));
    on_record(std::move(commit), until, [self = shared_from_this()](Outcome result, const TxnTold& told) { self->decided(told.proposed, std::move(result)); });
  }

  // A part of guards alone writes nothing. One with neither names nor guards is a slot of a stepwise
  // transaction, whose owner wrote the names there itself.
  static bool unwritten(const TxnPart& part) { return part.names.empty() && !part.guards.empty(); }
  // Whether any part is written, and so whether there is a record.
  bool writes() const { return !std::all_of(parts.begin(), parts.end(), unwritten); }
  bool guarded() const { return !parts.empty() && !parts[0].guards.empty() && !checks_first(); }
  // Guards in the record's slot alone are checked in the commit's own round. With any elsewhere, with no record to
  // write, or once a holder of one has to be aborted first, every guard is checked in a round before it.
  bool checks_first() const {
    if (parts.empty()) return false;
    if (own_round) return true;
    const auto has_guards = [](const TxnPart& part) { return !part.guards.empty(); };
    return std::any_of(parts.begin() + 1, parts.end(), has_guards) || (has_guards(parts[0]) && !writes());
  }

  // One round of checks, a guarded change of no names in each guarded slot, all at `stamp`. Each leaves its
  // slot's floor at the stamp or above, so whoever alters a guard's name after its check commits above this
  // transaction. A check writes nothing, so a round may be made again whatever became of the last.
  struct Checks {
    uint64_t stamp = 0;
    size_t pending = 0;
    std::vector<Outcome> told;
    // Part by part, whose intents its check took as held.
    std::vector<std::vector<Guarded::Holder>> holders;
  };

  void check(uint64_t stamp) {
    auto round = std::make_shared<Checks>();
    round->stamp = stamp;
    round->told.resize(parts.size());
    round->holders.resize(parts.size());
    for (const auto& part : parts)
      if (!part.guards.empty()) ++round->pending;
    for (size_t i = 0; i < parts.size(); ++i)
      if (!parts[i].guards.empty()) check_part(round, i);
  }

  void check_part(const std::shared_ptr<Checks>& round, size_t i) {
    auto check = with_guards(step_of(TxnStep::Kind::check, {}), i);
    check.stamp = round->stamp;
    take(i, std::move(check), until, [self = shared_from_this(), round, i](Outcome result, const TxnTold& told) {
      const auto& part = self->parts[i];
      for (const auto& held : told.held) {
        Intent theirs;
        theirs.id = held.id;
        theirs.record_slot = held.record_slot;
        round->holders[i].push_back(Guarded::Holder{std::move(theirs), TxnPart{part.slot, part.replicas, part.version, held.names}});
      }
      round->told[i] = std::move(result);
      if (--round->pending == 0) self->checked(*round);
    });
  }

  void checked(Checks& round) {
    uint64_t told = 0;
    std::optional<size_t> failed, held, unheard;
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].guards.empty()) continue;
      const auto& result = round.told[i];
      told = std::max(told, result.stamp_floor.value_or(0));
      if (result.guard_failed) {
        if (!failed) failed = i;
      } else if (result.guard_held) {
        if (!held) held = i;
      } else if (!result.committed && !unheard) {
        unheard = i;
      }
    }
    const auto refused = [&round](size_t i) { return "the commit was refused: part " + std::to_string(i) + ": " + round.told[i].why; };
    if (failed) {
      out.guard_failed = true;
      out.why = refused(*failed);
      return read_passed(std::make_shared<Checks>(std::move(round)));
    }
    if (held) {
      out.guard_held = true;
      return refuse_commit(refused(*held), TxnEnded::aborted);
    }
    // Not known to hold, nor to have failed.
    if (unheard) return refuse_commit(refused(*unheard), TxnEnded::unreached);
    // A floor above the stamp may be an earlier writer's of a guard's name, which this is to commit above.
    if (told > round.stamp) return check_again(told);
    if (!writes()) name_checks(round);
    std::vector<Guarded::Holder> holders;
    for (const auto& part : round.holders) holders.insert(holders.end(), part.begin(), part.end());
    if (holders.empty()) return passed(round.stamp);
    abort_holders(std::move(holders), round.stamp);
  }

  // The checks of `round`, every one passed, as one answer: a node took them if it took every check asked of it,
  // refused if it refused any, and was silent otherwise. Each list in order, and no node twice.
  void name_checks(const Checks& round) {
    std::set<identity::NodeId> asked, refusing, quiet;
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].guards.empty()) continue;
      const auto& result = round.told[i];
      asked.insert(result.accepted.begin(), result.accepted.end());
      refusing.insert(result.refused.begin(), result.refused.end());
      quiet.insert(result.silent.begin(), result.silent.end());
    }
    asked.insert(refusing.begin(), refusing.end());
    asked.insert(quiet.begin(), quiet.end());
    checks_accepted.clear();
    checks_refused.clear();
    checks_silent.clear();
    for (const auto& node : asked) {
      if (refusing.contains(node))
        checks_refused.push_back(node);
      else if (quiet.contains(node))
        checks_silent.push_back(node);
      else
        checks_accepted.push_back(node);
    }
  }

  void passed(uint64_t stamp) {
    if (writes()) return commit_at(stamp);
    out.committed = true;
    out.commit_stamp = stamp;
    out.accepted = std::move(checks_accepted);
    out.refused = std::move(checks_refused);
    out.silent = std::move(checks_silent);
    tell(out);
    tell_resolved({});
  }

  // The holders whose intents the checks at `stamp` took as held, aborted by their records alone. Not before every
  // check has passed: one aborted gives its names back, under a new version, and a round made again would find them
  // altered. Aborted, by this or by anyone, its guards held: they were at their versions at the check, and whoever
  // alters them later commits above it.
  void abort_holders(std::vector<Guarded::Holder> holders, uint64_t stamp) {
    // Once for each: one aborted may have cleared its record by a second look.
    std::set<TxnId> ids;
    std::vector<Guarded::Holder> each;
    for (const auto& holder : holders)
      if (ids.insert(holder.intent.id).second) each.push_back(holder);
    aborted.insert(aborted.end(), holders.begin(), holders.end());
    auto pending = std::make_shared<size_t>(each.size());
    auto live = std::make_shared<bool>(false);
    auto over = std::make_shared<bool>(false);
    const auto now = judged_at();
    for (const auto& holder : each)
      Agreement::finish_on(
          core, space, holder.intent, holder.met, options.serving, Guarded::judged(id, holder.intent, now), false, left(), steps,
          [self = shared_from_this(), pending, live, over, stamp, id = holder.intent.id](std::optional<TxnState> state, TxnRecord, Outcome) {
            if (!state || *state == TxnState::pending) {
              *live = true;
            } else if (*state != TxnState::aborted) {
              self->ended.insert(id);
              *over = true;
            }
            if (--*pending != 0) return;
            if (*live) {
              self->out.guard_held = true;
              return self->refuse_commit("the commit was refused: a guard's name is held by a live transaction's intent", TxnEnded::aborted);
            }
            // It committed, or nobody can say: its intent is finished, and the guards are judged by what is left.
            if (*over) return self->decide();
            self->passed(stamp);
          },
          {}, true);
  }

  // The checks at a stamp above `told`, a floor that the last one was not above.
  void check_again(uint64_t told) {
    if (told == std::numeric_limits<uint64_t>::max())
      return refuse_commit("a slot's stamp floor is the largest stamp, and none is above it", TxnEnded::refused);
    after = std::max(after, told);
    decide();
  }

  // A guard failed: every guard is told, so those that held are read too. Told part by part, or none.
  void read_passed(const std::shared_ptr<Checks>& round) {
    round->pending = 1;
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].guards.empty() || !round->told[i].guard_values.empty()) continue;
      std::vector<Name> names;
      for (const auto& guard : parts[i].guards) names.push_back(guard.name);
      ++round->pending;
      take(i, step_of(TxnStep::Kind::read, std::move(names)), until, [self = shared_from_this(), round, i](Outcome read, const TxnTold&) {
        if (read.committed) {
          round->told[i].guard_values = std::move(read.values);
          round->told[i].guard_changed_at = std::move(read.changed_at);
        }
        if (--round->pending == 0) self->tell_failed(*round);
      });
    }
    if (--round->pending == 0) tell_failed(*round);
  }

  void tell_failed(Checks& round) {
    for (size_t i = 0; i < parts.size(); ++i) {
      if (parts[i].guards.empty()) continue;
      auto& result = round.told[i];
      if (result.guard_values.size() != parts[i].guards.size()) {
        out.guard_values.clear();
        out.guard_changed_at.clear();
        break;
      }
      std::move(result.guard_values.begin(), result.guard_values.end(), std::back_inserter(out.guard_values));
      out.guard_changed_at.insert(out.guard_changed_at.end(), result.guard_changed_at.begin(), result.guard_changed_at.end());
    }
    refuse_commit(std::move(out.why), TxnEnded::aborted);
  }

  // The record committed at the stamp the checks were made at, and no other. A reader may have raised the
  // record's floor to it or past it since: the record is then left pending, and the checks made again.
  void commit_at(uint64_t stamp) {
    auto commit = step_of(TxnStep::Kind::commit, {record});
    commit.decision = *decision;
    commit.stamp = stamp;
    commit.exact = true;
    on_record(std::move(commit), until, [self = shared_from_this()](Outcome result, const TxnTold& told) {
      // Declined is a read of the record, still pending: no earlier try of this commit was taken.
      if (result.declined && told.raised) return self->check_again(*told.raised);
      self->decided(told.proposed, std::move(result));
    });
  }

  // What an older holder's expiry is judged at: 0 where there is no stamp to be had, so none is judged expired.
  uint64_t judged_at() const {
    try {
      return options.now();
    } catch (const std::exception&) {
      return 0;
    }
  }

  // Part `i`'s guards on a step. A live intent on one fails it at once; a decided one is finished first, and an
  // expired one aborted, the older judging its expiry.
  TxnStep with_guards(TxnStep step, size_t i) const {
    step.guards = parts[i].guards;
    step.ended.assign(ended.begin(), ended.end());
    step.now = judged_at();
    return step;
  }

  // The commit round with the first part's guards: one guarded change of the record. It raises the floor to
  // the commit's own stamp, so that whoever alters a guard's name later commits above it.
  void decide_guarded(TxnStep commit) {
    on_record(with_guards(std::move(commit), 0), until, [self = shared_from_this()](Outcome result, const TxnTold& told) {
      if (!told.own_round) return self->decided(told.proposed, std::move(result));
      self->own_round = true;
      self->decide();
    });
  }

  void on_record(TxnStep step, contract::TimePoint by, std::function<void(Outcome, const TxnTold&)> then) {
    take(home, home_set, std::move(step), by, std::move(then));
  }
  void forget_record(const Outcome& cleared) const {
    if (cleared.committed) Agreement::forget_cleared(core, space, home, home_set, record);
  }
  // A step of resolving has a time of its own.
  contract::TimePoint resolve_by() const { return core->time->now() + core->tuning.resolve_wait; }

  void decided(bool proposed, Outcome result) {
    // A guard refused the commit, or the gate did, and no accept of it was sent: the transaction aborts.
    if (guarded() && !result.committed && !result.unknown && (result.guard_failed || result.guard_held || result.attempts == 0)) {
      out.guard_failed = result.guard_failed;
      out.guard_held = result.guard_held;
      out.guard_values = std::move(result.guard_values);
      out.guard_changed_at = std::move(result.guard_changed_at);
      // A guard that had changed or is held is contention; the gate is a replica that does not check guards.
      return refuse_commit("the commit was refused: " + result.why, out.guard_failed || out.guard_held ? TxnEnded::aborted : TxnEnded::unreached);
    }
    auto [state, held] = standing(result);
    if (state == TxnState::committed) {
      out.committed = true;
      out.commit_stamp = held.commit_stamp;
      name_round(result);
      tell(out);
      return resolve(*state, held);
    }
    out.values.clear();
    out.result.clear();
    if (state && (state != TxnState::gone || !proposed)) {
      out.why = "aborted by another before it was decided";
      out.ended = TxnEnded::aborted;
      return give_up();
    }
    // Not decided as far as this node knows; or the commit may have been taken, and the transaction
    // finished and cleared by another before this node heard.
    out.unknown = true;
    out.ended = TxnEnded::unknown;
    out.why = state ? "the record was cleared by another after this node tried to commit it" : "the record was not decided: " + result.why;
    name_round(result);
    tell(out);
    settle();
  }

  // Who said what in the record's round, for the two endings it decided or may have: committed, and unknown.
  void name_round(Outcome& result) {
    out.accepted = std::move(result.accepted);
    out.refused = std::move(result.refused);
    out.silent = std::move(result.silent);
  }

  // After an answer of unknown: the record as it stands, or aborted if it is still pending; and then
  // every name by what it says.
  void settle() {
    on_record(step_of(TxnStep::Kind::abort, {record}), resolve_by(), [self = shared_from_this()](Outcome result, const TxnTold&) {
      // Nothing is given back on a guess: whoever meets an intent reads the record.
      auto [state, held] = standing(result);
      if (!state) return self->tell_resolved("the record could not be read: " + result.why);
      self->resolve(*state, held);
    });
  }

  // Each intent of this transaction to its new value (committed) or its kept one (any other state);
  // then the record cleared. After the answer, on a deadline of its own.
  size_t resolving = 0;
  std::string unresolved;
  void resolve(TxnState state, const TxnRecord& held) {
    const bool committed = state == TxnState::committed;
    resolving = parts.size() - static_cast<size_t>(std::count_if(parts.begin(), parts.end(), unwritten));
    if (resolving == 0) return clear(committed);
    // Where the part is in the record, which names only those written.
    size_t at = 0;
    for (size_t p = 0; p < parts.size(); ++p) {
      if (unwritten(parts[p])) continue;
      auto then = [self = shared_from_this(), p, committed](Outcome result) { self->resolved_part(p, committed, std::move(result)); };
      if (parts[p].names.empty()) {
        hand_over(core, steps, resolver, parts[p].slot, id, state, held.commit_stamp, core->tuning.resolve_wait, std::move(then));
        continue;
      }
      auto back = step_of(TxnStep::Kind::give_back, parts[p].names);
      if (committed) back.values = held.values.at(at++);
      back.stamp = held.commit_stamp;
      take(p, std::move(back), resolve_by(), [then = std::move(then)](Outcome result, const TxnTold&) { then(std::move(result)); });
    }
  }

  void resolved_part(size_t p, bool committed, Outcome result) {
    if (!result.committed && unresolved.empty())
      unresolved = (parts[p].names.empty() ? "slot " + std::to_string(parts[p].slot) : "part " + std::to_string(p)) + " was not resolved: " + result.why;
    if (--resolving == 0) clear(committed);
  }

  void clear(bool committed) {
    // A committed record stays until every intent is resolved, so whoever meets one can still read
    // its value. An aborted one is not needed: an intent with no record goes back to what it kept.
    if (committed && !unresolved.empty()) return tell_resolved(unresolved);
    on_record(step_of(TxnStep::Kind::clear, {record}), resolve_by(), [self = shared_from_this()](Outcome cleared, const TxnTold&) {
      self->forget_record(cleared);
      if (!cleared.committed && self->unresolved.empty()) self->unresolved = "the record was not cleared: " + cleared.why;
      self->tell_resolved(self->unresolved);
    });
  }
};

// Another's transaction finished, by whoever met an intent of it: its record read, and aborted if it may
// be; the parts resolved as it then stands; and the record cleared once no intent needs it. Or by a sweep,
// which met none.
struct Agreement::Finishing : std::enable_shared_from_this<Finishing> {
  std::shared_ptr<Core> core;
  std::string space;
  Intent intent;
  // Where an intent was met; none for a sweep, which forgets the record's name itself.
  std::optional<TxnPart> met;
  Serving serving;
  // What an expiry is judged by; none: whatever it is.
  std::optional<uint64_t> now;
  contract::TimePoint until;
  // As a transaction's: its steps one at a time, and the caller's for the answer.
  asio::any_io_executor steps;
  asio::any_io_executor executor;
  std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done;
  // What resolves a slot whose record names no register in it; may be empty.
  Resolver resolver;
  std::optional<TxnState> state;
  TxnRecord record;
  Outcome out;
  // Whether the caller is told once the names it met are resolved, and waits for nothing else.
  bool early = false;
  // Whether the record alone is aborted, and nothing resolved or cleared.
  bool record_only = false;
  size_t resolving = 0;

  // The set this begins at for `slot`.
  ReplicaSet set_of(Slot slot) const {
    if (met && slot == met->slot && !met->replicas.empty()) return ReplicaSet::of(met->replicas, met->version);
    if (serving)
      if (auto known = serving(slot); !known.nodes.empty()) return known;
    return core->current_genesis();
  }

  TxnStep step_of(TxnStep::Kind kind, std::vector<Name> names) const {
    TxnStep step;
    step.kind = kind;
    step.id = intent.id;
    step.names = std::move(names);
    return step;
  }
  // `then` is given the set it ended on too.
  void take(Slot slot, TxnStep step, std::function<void(Outcome, const TxnTold&, const ReplicaSet&)> then) {
    Agreement::step_on(core, space, slot, set_of(slot), std::move(step), until, steps, std::move(then));
  }
  void forget_record(const ReplicaSet& set) const {
    if (met) Agreement::forget_cleared(core, space, intent.record_slot, set, record_name(intent.id));
  }

  void start() {
    auto abort = step_of(TxnStep::Kind::abort, {record_name(intent.id)});
    abort.now = now;
    take(intent.record_slot, std::move(abort),
         [self = shared_from_this()](Outcome read, const TxnTold&, const ReplicaSet& set) { self->found(std::move(read), set); });
  }

  void found(Outcome read, const ReplicaSet& set) {
    out = std::move(read);
    std::tie(state, record) = Transacting::standing(out);
    if (!state) {
      out.committed = false;
      return tell();
    }
    if (record_only || *state == TxnState::pending) return tell();
    if (*state == TxnState::gone) forget_record(set);
    if (*state != TxnState::committed) {
      if (!met) return clear();
      // Nothing but the caller says where an aborted transaction's intents are.
      resolving = 1;
      return resolve(met->slot, met->names, std::nullopt);
    }
    resolving = record.slots.size();
    if (resolving == 0) return clear();
    // By count, as the last answer may come before this loop would look again.
    for (size_t p = 0, parts = record.slots.size(); p < parts; ++p) resolve(record.slots[p], record.names[p], record.values[p]);
  }

  void resolve(Slot slot, const std::vector<Name>& names, std::optional<std::vector<std::optional<Bytes>>> values) {
    auto then = [self = shared_from_this(), slot](Outcome result) {
      const auto why = result.committed ? std::string() : "slot " + std::to_string(slot) + " was not resolved: " + result.why;
      // What became of another slot is nothing to one who waits for this.
      if (self->early && self->met && slot == self->met->slot) {
        auto mine = self->out;
        mine.committed = result.committed;
        mine.why = why;
        self->tell(std::move(mine));
      }
      if (!result.committed && self->out.committed) {
        self->out.committed = false;
        self->out.why = why;
      }
      if (--self->resolving == 0) self->clear();
    };
    if (names.empty() && resolver) {
      const auto left = std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
      return Transacting::hand_over(core, steps, resolver, slot, intent.id, *state, record.commit_stamp, left, std::move(then));
    }
    if (names.empty()) {
      Outcome refused;
      refused.why = "the record names no register in it, so only the system that laid its intents can";
      return asio::post(steps, [then = std::move(then), refused = std::move(refused)] { then(refused); });
    }
    auto back = step_of(TxnStep::Kind::give_back, names);
    back.values = std::move(values);
    back.stamp = record.commit_stamp;
    take(slot, std::move(back), [then = std::move(then)](Outcome result, const TxnTold&, const ReplicaSet&) { then(std::move(result)); });
  }

  // A record stays while an intent may still need it.
  void clear() {
    if (!out.committed || *state == TxnState::gone) return tell();
    take(intent.record_slot, step_of(TxnStep::Kind::clear, {record_name(intent.id)}),
         [self = shared_from_this()](Outcome cleared, const TxnTold&, const ReplicaSet& set) {
           if (cleared.committed) {
             self->forget_record(set);
           } else {
             self->out.committed = false;
             self->out.why = "the record was not cleared: " + cleared.why;
           }
           self->tell();
         });
  }

  void tell() { tell(out); }
  // Once: told early, the rest goes on.
  void tell(Outcome answer) {
    if (!done) return;
    asio::post(executor, [done = std::move(done), state = state, record = record, answer = std::move(answer)] { done(state, record, answer); });
    done = nullptr;
  }
};

// What transactions left in the slots this node serves, from its own store's names: each record finished if it
// may be, then the cleared ones' names forgotten. Slot by slot and one step at a time, on its own strand, until
// the deadline, the Agreement's end or the last slot.
//
// Twice through: every slot's records are finished before any name is forgotten (0.16.0). A finish needs a
// majority of a slot's set and a forget every replica of it, so a forget made slot by slot, with a replica away,
// waited the sweep's deadline out at the first slot and left every later slot's records to nobody.
struct Agreement::Sweeping : std::enable_shared_from_this<Sweeping> {
  // Names forgotten by one change.
  static constexpr size_t batch = 64;

  std::shared_ptr<Core> core;
  std::string space;
  Serving serving;
  uint64_t now = 0;
  contract::TimePoint until;
  asio::any_io_executor steps;
  asio::any_io_executor executor;
  std::function<void(Swept)> done;
  Resolver resolver;
  Swept out;
  // The slot in hand, its set, its records, and its names without a value.
  Slot slot = 0;
  ReplicaSet set;
  std::vector<Name> records;
  std::vector<Name> absent;
  // The records in hand not yet answered for.
  size_t unfinished = 0;
  // The names without a value of each slot gone through, forgotten once the last slot's records are finished;
  // how many of them no forget has been tried for; and whether that has begun.
  struct Cleared {
    Slot slot = 0;
    ReplicaSet set;
    std::vector<Name> names;
  };
  std::vector<Cleared> cleared;
  size_t waiting = 0;
  bool forgetting = false;

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  // What the deadline's wait holds: the sweep until it is told, then nothing, as a run's (0.16.0), and owned
  // by the wait alone. Touched on `steps` only.
  struct Watch {
    std::shared_ptr<Sweeping> sweep;
    contract::Cancel cancel;
  };
  std::weak_ptr<Watch> watch;

  void start() {
    // A store may never answer, and a forget has a deadline for each of its rounds: told by this one.
    auto watching = std::make_shared<Watch>();
    watch = watching;
    watching->sweep = shared_from_this();
    auto& cancel = watching->cancel;
    cancel = core->schedule(left(), [held = watching, on = steps] {
      asio::post(on, [held] {
        if (const auto self = held->sweep) self->stop("the deadline passed");
      });
    });
    next();
  }

  void tell() {
    if (!done) return;
    asio::post(executor, [done = std::move(done), out = out] { done(out); });
    done = nullptr;
    // Let go in a turn of its own, so nothing of the sweep is on the stack when it goes.
    if (auto watching = watch.lock())
      asio::post(steps, [held = std::move(watching)] {
        held->sweep.reset();
        if (const auto cancel = std::exchange(held->cancel, nullptr)) cancel();
      });
  }
  void stop(const std::string& why) {
    out.why = why + (forgetting ? " forgetting cleared names" : "") + " at slot " + std::to_string(slot) + (out.why.empty() ? "" : "; before it, " + out.why);
    // What was found and not dealt with is left as well.
    out.left += unfinished + waiting;
    unfinished = waiting = 0;
    tell();
  }
  void leave(size_t count, const std::string& why) {
    out.left += count;
    if (out.why.empty()) out.why = "slot " + std::to_string(slot) + ": " + why;
  }

  // Whether it has ended, or ends here.
  bool over() {
    if (!done) return true;
    bool closed = false;
    {
      contract::ReadLock lock(core->lifetime);
      closed = core->closed || core->ending;
    }
    const auto served = closed ? nullptr : core->find(space);
    bool ready = false;
    if (!served) {
      stop("the node is stopping, or serves the space no more,");
    } else if (left().count() == 0) {
      stop("the deadline passed");
    } else if (!core->into_store([&] { ready = served->store->ready(); })) {
      stop("the node is stopping,");
    } else if (!ready) {
      stop("this node's store is catching up, and may not hold every record,");
    }
    return !done;
  }

  void next() {
    if (over()) return;
    if (slot >= core->table.slots) {
      forgetting = true;
      return forget(0, 0);
    }
    const auto served = core->find(space);
    if (!served) return stop("the space is served no more");
    const bool loading = core->into_store([&] {
      served->store->load(slot, {}, true, false,
                          [self = shared_from_this()](Held held) { asio::post(self->steps, [self, held = std::move(held)] { self->found(held); }); });
    });
    if (!loading) stop("the node is stopping,");
  }
  void pass() {
    ++slot;
    next();
  }

  void found(const Held& held) {
    records.clear();
    absent.clear();
    const bool settled = held.slot.served && !held.slot.pending_from;
    for (size_t i = 0; i < held.names.size() && i < held.states.size(); ++i) {
      const auto& state = held.states[i];
      if (!is_reserved(held.names[i]) || !counts_for(state, settled ? held.slot.served->version : 0)) continue;
      if (held.names[i].size() != record_name({}).size()) {
        if (holds_value(state)) leave(1, "a name under the reserved prefix is not a record's");
        continue;
      }
      // One only promised may be a record its owner is laying at this moment.
      if (holds_value(state))
        records.push_back(held.names[i]);
      else if (state.accepted != Ballot{})
        absent.push_back(held.names[i]);
    }
    if (records.empty() && absent.empty()) return pass();
    set = settled ? *held.slot.served : known(slot);
    if (!set.contains(core->self)) return pass();
    unfinished = records.size();
    finish(0);
  }
  ReplicaSet known(Slot at) const {
    if (serving)
      if (auto given = serving(at); !given.nodes.empty()) return given;
    return core->current_genesis();
  }

  void finish(size_t i) {
    if (over()) return;
    if (i == records.size()) {
      if (!absent.empty()) {
        waiting += absent.size();
        cleared.push_back(Cleared{slot, set, std::move(absent)});
      }
      return pass();
    }
    const auto& name = records[i];
    Intent intent;
    intent.record_slot = slot;
    std::copy(name.end() - static_cast<std::ptrdiff_t>(intent.id.bytes.size()), name.end(), intent.id.bytes.begin());
    auto sets = [self = shared_from_this(), at = slot, here = set](Slot asked) { return asked == at ? here : self->known(asked); };
    Agreement::finish_on(
        core, space, intent, std::nullopt, std::move(sets), now, false, left(), steps,
        [self = shared_from_this(), i](std::optional<TxnState> state, const TxnRecord&, const Outcome& result) {
          // Told already: the record was counted as left when it was.
          if (!self->done) return;
          --self->unfinished;
          if (state == TxnState::pending) {
            ++self->out.live;
          } else if (!state || !result.committed) {
            self->leave(1, "a transaction was not finished: " + result.why);
          } else {
            if (state != TxnState::gone) ++self->out.finished;
            self->absent.push_back(self->records[i]);
          }
          self->finish(i + 1);
        },
        resolver);
  }

  // The second time through: the names of `cleared[at]` from `from` on, a batch at a time. A forget waits for
  // every replica, so each has a step's time and not all the sweep has left: a slot with a replica away then
  // costs the others that, and no more.
  void forget(size_t at, size_t from) {
    if (at < cleared.size()) slot = cleared[at].slot;
    if (over()) return;
    if (at == cleared.size()) {
      out.whole = true;
      return tell();
    }
    const auto& found = cleared[at];
    if (from == found.names.size()) return forget(at + 1, 0);
    const auto count = std::min(batch, found.names.size() - from);
    const auto first = found.names.begin() + static_cast<std::ptrdiff_t>(from);
    Agreement::forget_on(
        core, space, found.slot, {first, first + static_cast<std::ptrdiff_t>(count)}, found.set.nodes, found.set.version,
        std::min(left(), core->tuning.resolve_wait), steps,
        [self = shared_from_this(), at, from, count](const Outcome& result) {
          // Told already: these were counted as left when it was.
          if (!self->done) return;
          self->waiting -= count;
          if (result.forgotten)
            self->out.forgotten += count;
          else
            self->leave(count, "cleared records' names were not forgotten: " + result.why);
          self->forget(at, from + count);
        },
        true);
  }
};

void Agreement::change_followed(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, std::vector<Name> names, Change make,
                                contract::TimePoint until, asio::any_io_executor executor, std::function<void(Outcome, const ReplicaSet&)> done, uint32_t moves,
                                bool again, std::optional<uint64_t> raise, std::shared_ptr<Attempt::Bases> bases, net::Progress moving) {
  Outcome refused;
  // A record is another node's bytes, and a slot it names may be past the table here.
  if (slot >= core->table.slots) refused.why = "it is past this cluster's table of " + std::to_string(core->table.slots);
  if (moves > 0 && !set.contains(core->self)) {
    refused.why = "this node is not in the set that serves it, which alone may change its names";
    refused.serving = set;
  }
  if (!refused.why.empty()) return asio::post(executor, [done = std::move(done), refused = std::move(refused), set = std::move(set)] { done(refused, set); });
  const auto left = std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  any_change_on(
      core, space, slot, names, set.nodes, set.version, make, {}, left, executor,
      [core, space, slot, set, names, make, until, executor, done = std::move(done), moves, again, raise, bases, moving](Outcome result) mutable {
        // Followed though it may have been taken where it was, unless the caller's change is not to be made twice.
        const bool moved = !result.committed && !result.declined && (again || !result.unknown) && result.serving && result.serving->version > set.version;
        if (moved && moves < core->tuning.registers_moves && core->time->now() < until)
          return change_followed(core, space, slot, *result.serving, std::move(names), std::move(make), until, std::move(executor), std::move(done), moves + 1,
                                 again, raise, bases, moving);
        done(std::move(result), set);
      },
      false, moving, raise, bases);
}

// A step made by the members of a set this node is not in: asked of each in turn, until one answers. One that refuses did
// nothing, and is passed over. A silent one may have made the step, or may yet. So the next is asked only where a late
// run does no harm: not after a lock, which laid over a newer value, once the transaction has ended, would put the older
// one back. Its silence is told unknown, and the transaction ends not committed.
struct Agreement::Stepping : std::enable_shared_from_this<Stepping> {
  std::shared_ptr<Core> core;
  std::string space;
  Slot slot;
  ReplicaSet set;
  TxnStep step;
  contract::TimePoint until;
  asio::any_io_executor executor;
  StepDone done;
  Serving serving;
  size_t member = 0;
  uint32_t reroutes = 0;
  // A member went silent, so it may have made the step; and why each member asked did not answer it.
  bool maybe = false;
  std::string passed;
  TxnTold told;
  // The same for the caller, member by member, once any was asked: a step this node makes itself is not told.
  ForwardedStep asked;
  bool forwarded = false;

  void start(ReplicaSet on) {
    set = std::move(on);
    member = 0;
    if (set.nodes.empty()) return unserved();
    // Moved to a set with this node in it: made here.
    if (!set.contains(core->self)) return ask();
    step_here(
        core, space, slot, set, step, until, executor,
        [self = shared_from_this()](Outcome out, const TxnTold& here, const ReplicaSet& ended_on) {
          self->set = ended_on;
          self->asked.member = self->core->self;
          self->answered(std::move(out), here);
        },
        {}, serving);
  }

  void ask() {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now());
    if (left.count() <= 0) pass_over("the deadline passed");
    if (left.count() <= 0) return unanswered();
    if (member == set.nodes.size()) return maybe ? unanswered() : look(left);
    forwarded = true;
    core->send(
        set.nodes[member], net::message::agree_step, encode(StepMessage{space, core->current_fingerprint(), set, slot, step, left}), left,
        [self = shared_from_this()](std::optional<net::Bytes> reply, Unanswered why) {
          asio::post(self->executor, [self, reply = std::move(reply), why = std::move(why)]() mutable { self->heard(std::move(reply), std::move(why)); });
        },
        core->tuning.first_round);
  }

  // Every member refused, so nothing was done. One that makes no steps says nothing of where the slot is, but every
  // acceptor does: read there, and followed if it moved, perhaps back to this node.
  void look(std::chrono::milliseconds left) {
    if (reroutes >= core->tuning.registers_moves) return unanswered();
    any_change_on(core, space, slot, {step.names.empty() ? step.guards.at(0).name : step.names[0]}, set.nodes, set.version, identity_change(), {}, left,
                  executor, [self = shared_from_this()](Outcome found) {
                    if (found.committed || !found.serving || found.serving->version <= self->set.version) return self->unanswered();
                    ++self->reroutes;
                    self->start(std::move(*found.serving));
                  });
  }

  void pass_over(const std::string& why) { passed += (passed.empty() ? "" : "; ") + why; }

  void heard(std::optional<net::Bytes> reply, Unanswered why) {
    const auto name = identity::to_string(set.nodes[member]);
    std::optional<StepAnswer> answer;
    if (reply) try {
        answer = decode_step_answer(*reply);
      } catch (const std::exception& error) {
        why = Unanswered{std::string("its answer could not be read: ") + error.what()};
      }
    if (answer) {
      asked.member = set.nodes[member];
      return answered(std::move(answer->outcome), answer->told);
    }
    asked.passed.push_back({set.nodes[member], !why.refused, why.why});
    pass_over(name + (why.refused ? " refused: " : " went silent: ") + why.why);
    if (!why.refused) {
      maybe = true;
      if (step.kind == TxnStep::Kind::commit) told.proposed = true;
      if (step.kind == TxnStep::Kind::lock) return unanswered();
    }
    ++member;
    ask();
  }

  void answered(Outcome out, const TxnTold& now) {
    // What an earlier try may have done stays told; whose lock was met is the last one's.
    const bool proposed = told.proposed || now.proposed;
    told = now;
    told.proposed = proposed;
    told.record_seen = step.record_seen = step.record_seen || now.record_seen;
    // Not in the set any more, by the member's own account or its acceptors': where the slot went is followed.
    const bool judged = out.committed || out.declined || out.guard_failed || out.guard_held || told.own_round;
    const bool elsewhere = !judged && (repeats(step) || !out.unknown) && out.serving;
    const bool before = maybe;
    maybe = maybe || out.unknown;
    const bool follow = elsewhere && out.serving->version > set.version && reroutes < core->tuning.registers_moves;
    const bool next = elsewhere && !set.contains(core->self) && member < set.nodes.size();
    if (follow || next) asked.passed.push_back({*std::exchange(asked.member, std::nullopt), out.unknown, out.why});
    if (follow) {
      ++reroutes;
      return start(*out.serving);
    }
    if (next) {
      pass_over(identity::to_string(set.nodes[member]) + " did not make it: " + out.why);
      ++member;
      return ask();
    }
    // The guards refused this try of a commit, but an earlier one may have been taken while they still held.
    if (before && step.kind == TxnStep::Kind::commit && !step.guards.empty() && !out.committed && !out.declined) {
      out.unknown = true;
      out.guard_failed = out.guard_held = told.own_round = false;
      out.guard_values.clear();
      out.guard_changed_at.clear();
      out.why = "an earlier try may have been taken (" + passed + "), and a later one was not: " + out.why;
    }
    finish(std::move(out));
  }

  void finish(Outcome out) {
    out.forwarded.clear();
    if (forwarded) {
      asked.kind = step.kind;
      asked.slot = slot;
      out.forwarded.push_back(std::move(asked));
    }
    done(std::move(out), told, set);
  }

  // No member to ask, nor any acceptor that could say where the slot is.
  void unserved() {
    Outcome out;
    out.unknown = maybe;
    out.serving = set;
    out.why = "the space is not yet founded: its replica set has no member, so no node serves slot " + std::to_string(slot);
    asio::post(executor, [self = shared_from_this(), out = std::move(out)]() mutable { self->finish(std::move(out)); });
  }

  void unanswered() {
    Outcome out;
    out.unknown = maybe;
    out.serving = set;
    out.why = "this node is not in the set that serves it, and no member of it answered: " + passed;
    finish(std::move(out));
  }
};

void Agreement::step_on(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, TxnStep step, contract::TimePoint until,
                        asio::any_io_executor executor, StepDone done, Serving serving) {
  // Refused before anything is sent, as a member would refuse it.
  if (slot >= core->table.slots || !unusable(step).empty())
    return step_here(core, space, slot, std::move(set), std::move(step), until, std::move(executor), std::move(done));
  auto stepping = std::make_shared<Stepping>();
  stepping->core = core;
  stepping->space = space;
  stepping->slot = slot;
  stepping->step = std::move(step);
  stepping->until = until;
  stepping->executor = std::move(executor);
  stepping->done = std::move(done);
  stepping->serving = std::move(serving);
  stepping->start(std::move(set));
}

void Agreement::step_here(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, ReplicaSet set, TxnStep step, contract::TimePoint until,
                          asio::any_io_executor executor, StepDone done, net::Progress moving, Serving serving) {
  auto told = std::make_shared<TxnTold>();
  Outcome refused;
  refused.why = unusable(step);
  if (!refused.why.empty())
    return asio::post(executor, [done = std::move(done), refused = std::move(refused), told, set = std::move(set)] { done(refused, *told, set); });
  if (!step.guards.empty())
    return Guarded::make_step(core, space, slot, std::move(set), std::move(step), until, std::move(executor), std::move(done), std::move(moving),
                              std::move(serving));
  // What each name was when an intent is laid, for a guard on it. An intent of its own already there keeps what it says.
  auto bases = step.kind == TxnStep::Kind::lock ? std::make_shared<Attempt::Bases>() : nullptr;
  auto names = step.names;
  const bool again = repeats(step);
  const auto raise = raise_of(step);
  change_followed(
      core, space, slot, std::move(set), std::move(names), change_of(std::move(step), told, bases), until, std::move(executor),
      [told, done = std::move(done)](Outcome result, const ReplicaSet& on) { done(std::move(result), *told, on); }, 0, again, raise, bases, std::move(moving));
}

void Agreement::transact(std::string space, std::vector<TxnPart> parts, TxnOptions options,
                         std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn, std::chrono::milliseconds deadline,
                         asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved) {
  transact_on(_core, std::move(space), std::move(parts), std::move(options), std::move(fn), deadline, std::move(executor), std::move(done),
              std::move(resolved));
}

void Agreement::pause_on(const std::shared_ptr<Core>& core, uint32_t look, std::chrono::milliseconds within, asio::any_io_executor executor,
                         std::function<void()> task) {
  const auto pause = std::min({core->tuning.lock_retry, within, std::chrono::milliseconds(int64_t{1} << std::min<uint32_t>(look, 30))});
  core->schedule(pause, [executor = std::move(executor), task = std::move(task)] { asio::post(executor, task); });
}

void Agreement::transact_on(const std::shared_ptr<Core>& core, std::string space, std::vector<TxnPart> parts, TxnOptions options,
                            std::function<TxnChanged(const std::vector<std::vector<std::optional<Bytes>>>&)> fn, std::chrono::milliseconds deadline,
                            asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved) {
  if (parts.empty()) throw std::invalid_argument("a transaction has at least one part");
  if (!options.now || !fn) throw std::invalid_argument("a transaction needs its clock and its function");
  for (size_t i = 0; i < parts.size(); ++i) {
    check_guards(parts[i].slot, parts[i].guards);
    std::set<Name, NameBefore> seen(parts[i].names.begin(), parts[i].names.end());
    for (const auto& guard : parts[i].guards)
      if (!seen.insert(guard.name).second)
        throw std::invalid_argument("a guard of part " + std::to_string(i) + " names one of the part's names, or another guard's");
  }
  auto txn = std::make_shared<Transacting>();
  txn->core = core;
  txn->space = std::move(space);
  txn->parts = std::move(parts);
  txn->options = std::move(options);
  txn->fn = std::move(fn);
  txn->until = core->time->now() + deadline;
  txn->steps = asio::make_strand(core->executor);
  txn->executor = std::move(executor);
  txn->done = std::move(done);
  txn->resolved = std::move(resolved);
  txn->id = TxnId::of(txn->options.now(), core->self, core->epoch);
  txn->record = record_name(txn->id);
  asio::post(txn->steps, [txn] { txn->start(); });
}

ReplicaSet Agreement::genesis_on(const std::weak_ptr<Core>& held) {
  const auto core = held.lock();
  return core ? core->current_genesis() : ReplicaSet{};
}

std::shared_ptr<Agreement::Core> Agreement::open_core(const std::weak_ptr<Core>& held) {
  auto core = held.lock();
  if (!core) return nullptr;
  contract::ReadLock lock(core->lifetime);
  return core->closed || core->ending ? nullptr : core;
}

struct Agreement::Transaction::State {
  // Weakly: one kept by a hosted system holds nothing of its node.
  std::weak_ptr<Core> core;
  std::string space;
  TxnOptions options;
  TxnId id;
  Slot home = 0;
  ReplicaSet home_set;
  std::vector<std::pair<Slot, ReplicaSet>> moved;
  uint32_t slots = 0;
  std::atomic<bool> ended{false};
};

Agreement::Transaction::Transaction(std::unique_ptr<State> state) : _state(std::move(state)) {}
Agreement::Transaction::~Transaction() = default;
const TxnId& Agreement::Transaction::id() const noexcept { return _state->id; }
Slot Agreement::Transaction::record_slot() const noexcept { return _state->home; }

std::shared_ptr<Agreement::Transacting> Agreement::Transaction::ending(std::vector<Slot> slots, Resolver resolver, uint64_t after,
                                                                       asio::any_io_executor executor, std::function<void(std::string)> resolved) {
  if (slots.size() > max_txn_parts)
    throw std::invalid_argument("a transaction of " + std::to_string(slots.size()) + " slots: one has at most " + std::to_string(max_txn_parts));
  if (!slots.empty() && !resolver) throw std::invalid_argument("a transaction with slots needs what resolves them");
  if (after == std::numeric_limits<uint64_t>::max()) throw std::invalid_argument("no commit could be above the largest stamp");
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slots[i] >= _state->slots)
      throw std::invalid_argument("slot " + std::to_string(slots[i]) + " is past this cluster's table of " + std::to_string(_state->slots));
    if (std::find(slots.begin(), slots.begin() + static_cast<std::ptrdiff_t>(i), slots[i]) != slots.begin() + static_cast<std::ptrdiff_t>(i))
      throw std::invalid_argument("slot " + std::to_string(slots[i]) + " is given twice");
  }
  if (_state->ended.exchange(true)) throw std::logic_error("this transaction was committed or aborted already");
  auto core = open_core(_state->core);
  if (!core) return nullptr;
  auto txn = std::make_shared<Transacting>();
  txn->space = _state->space;
  txn->options = _state->options;
  for (const auto slot : slots) txn->parts.push_back(TxnPart{slot, {}, 0, {}});
  txn->id = _state->id;
  txn->record = record_name(txn->id);
  txn->home = _state->home;
  txn->home_set = _state->home_set;
  txn->out.id = txn->id;
  txn->out.moved = _state->moved;
  txn->after = after;
  txn->resolver = std::move(resolver);
  txn->steps = asio::make_strand(core->executor);
  txn->executor = std::move(executor);
  txn->resolved = std::move(resolved);
  txn->core = std::move(core);
  return txn;
}

namespace {
constexpr auto agreement_ended = "this node's agreement has ended";
}

void Agreement::Transaction::commit(std::vector<Slot> slots, uint64_t after, Resolver resolver, std::chrono::milliseconds deadline,
                                    asio::any_io_executor executor, std::function<void(TxnOutcome)> done, std::function<void(std::string)> resolved) {
  auto decision = std::make_shared<TxnRecord>();
  decision->state = TxnState::committed;
  decision->expiry_stamp = _state->id.stamp() + _state->options.lifetime;
  decision->slots = slots;
  decision->names.resize(slots.size());
  decision->values.resize(slots.size());
  const auto txn = ending(std::move(slots), std::move(resolver), after, executor, resolved);
  if (!txn) {
    // Never tried, so it can only expire.
    TxnOutcome out;
    out.id = _state->id;
    out.why = agreement_ended;
    out.ended = TxnEnded::unreached;
    return asio::post(executor, [done = std::move(done), resolved = std::move(resolved), out = std::move(out)] {
      if (done) done(out);
      if (resolved) resolved(agreement_ended);
    });
  }
  txn->decision = std::move(decision);
  txn->until = txn->core->time->now() + deadline;
  txn->done = std::move(done);
  asio::post(txn->steps, [txn] { txn->decide(); });
}

void Agreement::Transaction::abort(std::vector<Slot> slots, Resolver resolver, asio::any_io_executor executor, std::function<void(std::string)> resolved) {
  const auto txn = ending(std::move(slots), std::move(resolver), 0, executor, resolved);
  if (txn) return asio::post(txn->steps, [txn] { txn->give_up(); });
  if (resolved) asio::post(executor, [resolved = std::move(resolved)] { resolved(agreement_ended); });
}

void Agreement::txn_begin(std::string space, Slot slot, std::vector<identity::NodeId> replicas, uint64_t version, TxnOptions options,
                          std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(std::shared_ptr<Transaction>, Outcome)> done) {
  if (!options.now || !done) throw std::invalid_argument("a transaction needs its clock and whom to tell");
  auto txn = std::make_shared<Transacting>();
  txn->id = TxnId::of(options.now(), _core->self, _core->epoch);
  Outcome refused;
  if (slot >= _core->table.slots)
    refused.why = "the record's slot is past this cluster's table of " + std::to_string(_core->table.slots);
  else if (replicas.empty())
    refused.why = "the record's set has no node in it";
  if (!refused.why.empty()) return asio::post(executor, [done = std::move(done), refused = std::move(refused)] { done(nullptr, refused); });
  txn->core = _core;
  txn->space = std::move(space);
  txn->options = std::move(options);
  txn->until = _core->time->now() + deadline;
  txn->steps = asio::make_strand(_core->executor);
  txn->executor = std::move(executor);
  txn->record = record_name(txn->id);
  txn->home = slot;
  txn->home_set = ReplicaSet::of(std::move(replicas), version);
  asio::post(txn->steps, [txn, done = std::move(done)]() mutable {
    txn->begin([txn, done = std::move(done)](Outcome result) {
      std::shared_ptr<Transaction> begun;
      if (result.committed) {
        auto state = std::make_unique<Transaction::State>();
        state->core = txn->core;
        state->space = txn->space;
        state->options = txn->options;
        state->id = txn->id;
        state->home = txn->home;
        state->home_set = txn->home_set;
        state->moved = txn->out.moved;
        state->slots = txn->core->table.slots;
        begun = std::shared_ptr<Transaction>(new Transaction(std::move(state)));
      }
      asio::post(txn->executor, [done, begun = std::move(begun), result = std::move(result)] { done(begun, result); });
    });
  });
}

void Agreement::txn_state(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, std::chrono::milliseconds deadline,
                          asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, std::optional<uint64_t> at) {
  if (at == std::numeric_limits<uint64_t>::max()) throw std::invalid_argument("no commit could be above the largest stamp");
  Change change = identity_change();
  if (at)
    change = [at = *at](std::span<const std::optional<Bytes>> values) {
      Changed made;
      made.repeatable = true;
      made.values = {values[0]};
      if (!values[0]) return made;
      auto record = decode_record(*values[0]);
      // A decided one's stamp is settled.
      if (record.state != TxnState::pending || record.floor >= at) return made;
      record.floor = at;
      made.values = {encode_record(record)};
      return made;
    };
  record_change(std::move(space), intent, std::move(replicas), version, std::move(change), deadline, std::move(executor), std::move(done));
}

void Agreement::record_change(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, Change change,
                              std::chrono::milliseconds deadline, asio::any_io_executor executor,
                              std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done) {
  const auto name = record_name(intent.id);
  auto told = [core = _core, space, slot = intent.record_slot, set = ReplicaSet::of(replicas, version), name, done = std::move(done)](Outcome read) {
    auto [state, record] = Transacting::standing(read);
    if (state == TxnState::gone) forget_cleared(core, space, slot, set, name);
    done(state, std::move(record), std::move(read));
  };
  any_change_on(_core, std::move(space), intent.record_slot, {name}, std::move(replicas), version, std::move(change), {}, deadline, std::move(executor),
                std::move(told));
}

Change Agreement::abort_change(const TxnId& id, std::optional<uint64_t> now) {
  TxnStep step;
  step.kind = TxnStep::Kind::abort;
  step.id = id;
  step.names = {record_name(id)};
  step.now = now;
  return change_of(std::move(step), std::make_shared<TxnTold>());
}

void Agreement::txn_abort(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version, uint64_t now,
                          std::chrono::milliseconds deadline, asio::any_io_executor executor,
                          std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done) {
  record_change(std::move(space), intent, std::move(replicas), version, abort_change(intent.id, now), deadline, std::move(executor), std::move(done));
}

void Agreement::txn_revoke(std::string space, const Intent& intent, std::vector<identity::NodeId> replicas, uint64_t version,
                           std::chrono::milliseconds deadline, asio::any_io_executor executor,
                           std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done) {
  record_change(std::move(space), intent, std::move(replicas), version, abort_change(intent.id, std::nullopt), deadline, std::move(executor), std::move(done));
}

void Agreement::finish_on(const std::shared_ptr<Core>& core, std::string space, const Intent& intent, std::optional<TxnPart> met, Serving serving,
                          std::optional<uint64_t> now, bool early, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                          std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, Resolver resolver, bool record_only) {
  auto finishing = std::make_shared<Finishing>();
  finishing->core = core;
  finishing->space = std::move(space);
  finishing->intent = intent;
  finishing->met = std::move(met);
  finishing->serving = std::move(serving);
  finishing->now = now;
  finishing->early = early;
  finishing->record_only = record_only;
  finishing->until = core->time->now() + deadline;
  finishing->steps = asio::make_strand(core->executor);
  finishing->executor = std::move(executor);
  finishing->done = std::move(done);
  finishing->resolver = std::move(resolver);
  asio::post(finishing->steps, [finishing] { finishing->start(); });
}

void Agreement::txn_finish(std::string space, const Intent& intent, TxnPart met, Serving serving, uint64_t now, std::chrono::milliseconds deadline,
                           asio::any_io_executor executor, std::function<void(std::optional<TxnState>, TxnRecord, Outcome)> done, Resolver resolver) {
  if (met.names.empty() && !resolver) throw std::invalid_argument("txn_finish() needs the register's name an intent was met on, or a resolver");
  finish_on(_core, std::move(space), intent, std::move(met), std::move(serving), now, false, deadline, std::move(executor), std::move(done),
            std::move(resolver));
}

void Agreement::txn_sweep(std::string space, Serving serving, uint64_t now, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                          std::function<void(Swept)> done, Resolver resolver) {
  if (!_core->find(space)) throw std::invalid_argument("txn_sweep() needs the space served on this node: " + space);
  auto sweeping = std::make_shared<Sweeping>();
  sweeping->core = _core;
  sweeping->space = std::move(space);
  sweeping->serving = std::move(serving);
  sweeping->now = now;
  sweeping->until = _core->time->now() + deadline;
  sweeping->steps = asio::make_strand(_core->executor);
  sweeping->executor = std::move(executor);
  sweeping->done = std::move(done);
  sweeping->resolver = std::move(resolver);
  asio::post(sweeping->steps, [sweeping] { sweeping->start(); });
}

void Agreement::start_repair(const std::shared_ptr<Core>& core, const std::string& space, std::chrono::milliseconds interval) {
  auto repair = std::make_shared<Repair>();
  repair->weak = core;
  repair->space = space;
  repair->interval = interval;
  repair->schedule();
}

void Agreement::recover(std::string space, std::chrono::milliseconds deadline, asio::any_io_executor executor, Recovered on_register,
                        std::function<void(Outcome)> done, RecoverOptions options) {
  if (!_core->find(space)) throw std::invalid_argument("recover() needs the space served on this node: " + space);
  auto recovery = std::make_shared<Recovery>();
  recovery->core = _core;
  recovery->space = std::move(space);
  recovery->until = _core->time->now() + deadline;
  recovery->executor = executor;
  recovery->on_register = on_register ? std::move(on_register) : Recovered([](Slot, const Name&, const std::optional<Bytes>&, const Bytes&) {});
  recovery->done = std::move(done);
  recovery->stated_alone = options.alone;
  asio::post(executor, [recovery] { recovery->begin(); });
}

void Agreement::call_on(const std::shared_ptr<Core>& core, const identity::NodeId& to, net::MessageType type, net::Bytes payload,
                        std::chrono::milliseconds deadline, std::chrono::milliseconds silence,
                        std::function<void(std::optional<net::Bytes>, Unanswered)> done) {
  core->send(to, type, std::move(payload), deadline, std::move(done), silence);
}

uint64_t Agreement::fingerprint_on(const std::shared_ptr<Core>& core) { return core->current_fingerprint(); }

void Agreement::held_on(const std::shared_ptr<Core>& core, const std::string& space, Slot slot, std::vector<Name> names,
                        std::function<void(std::optional<Held>)> done) {
  const auto served = core->find(space);
  if (!served) return done(std::nullopt);
  // Held until the store has loaded, which may be after load() returns.
  auto asked = std::make_shared<std::vector<Name>>(std::move(names));
  // A node ending reads nothing: told none, as for a space it does not serve.
  const bool loading =
      core->into_store([&] { served->store->load(slot, *asked, false, true, [asked, done = std::move(done)](Held held) { done(std::move(held)); }); });
  if (!loading) done(std::nullopt);
}

std::optional<net::Message> Agreement::serve_request(const identity::NodeId& from, const net::Message& request, std::function<void(net::Message)> answer,
                                                     net::Progress progress) {
  return _core->serve(from, request, std::move(answer), std::move(progress));
}

}  // namespace dannan::agree
