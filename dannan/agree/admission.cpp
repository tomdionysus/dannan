//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/admission.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"

namespace dannan::agree {

namespace asio = boost::asio;

namespace {

// The pause after a slot's first failure; each after it is twice the last, up to `look_every`.
constexpr std::chrono::milliseconds first_pause{1'000};

}  // namespace

// Everything it does is a step: on the strand, and under `lifetime` held shared, which stop() takes whole.
struct Admission::State : std::enable_shared_from_this<Admission::State> {
  // What is known of one slot that has, or had, somewhere to go.
  struct Track {
    SlotAdmission seen;
    // Whether `seen` is for status().
    bool shown = false;
    // Whether the move is one this node found unfinished, from the set its record names to the one that serves.
    bool finishing = false;
    // A newer set than this node's own record holds, learned from a refusal or by committing.
    std::optional<ReplicaSet> learned;
    // When to look at it again, where that is before the next look at everything.
    std::optional<contract::TimePoint> again;
    std::optional<contract::TimePoint> retry;
    std::chrono::milliseconds pause{0};
    // The move under way. `turn` names it, so an answer to one that is over is told apart.
    uint64_t turn = 0;
    ReplicaSet from;
    ReplicaSet to;
    contract::TimePoint begun{};
    // The joining nodes still being caught up.
    std::set<identity::NodeId> catching;
  };

  State(Agreement& a, std::string s, Wanted w, Live l, const contract::TimeSource* t, asio::any_io_executor executor, AdmissionOptions o)
      : agreement(a),
        space(std::move(s)),
        wanted(std::move(w)),
        live(std::move(l)),
        time(t),
        options(std::move(o)),
        self(a.self()),
        slots(a.table().slots),
        strand(asio::make_strand(std::move(executor))) {}

  // `fn` as a step, for whatever is told on the strand.
  template <typename Fn>
  auto step(Fn fn) {
    return [state = shared_from_this(), fn = std::move(fn)](auto&&... told) {
      contract::ReadLock lock(state->lifetime);
      if (!state->stopped) fn(std::forward<decltype(told)>(told)...);
    };
  }

  void begin() {
    if (everything) return;
    everything = time->now();
    pump();
  }

  // Looks at the next slot that is due a look, one at a time, or waits for one to be.
  void pump() {
    if (looking) return;
    if (due.empty()) {
      const auto now = time->now();
      if (now >= *everything) {
        for (Slot slot = 0; slot < slots; ++slot) due.insert(due.end(), slot);
        everything = now + options.look_every;
      }
      for (auto& [slot, track] : tracks)
        if (track.again && *track.again <= now) {
          track.again.reset();
          due.insert(slot);
        }
      if (due.empty() && moving < options.at_once && !waiting.empty()) due.insert(waiting.extract(waiting.begin()).value());
    }
    if (due.empty()) return rest();
    const auto slot = due.extract(due.begin()).value();
    looking = true;
    agreement.recorded(space, slot, strand, step([this, slot](std::optional<SlotState> record) {
                         looking = false;
                         consider(slot, record);
                         pump();
                       }));
  }

  void rest() {
    auto next = *everything;
    for (const auto& [_, track] : tracks)
      if (track.again) next = std::min(next, *track.again);
    auto wait = contract::TimeWait::start(strand, *time, next, step([this] { pump(); }));
    contract::Lock lock(mutex);
    std::swap(timer, wait);
    if (wait) wait->cancel();
  }

  void consider(Slot slot, const std::optional<SlotState>& record) {
    waiting.erase(slot);
    if (const auto found = tracks.find(slot); found != tracks.end() && found->second.seen.moving) return overdue(slot, found->second);
    if (!record || !record->served) return drop(slot);
    auto& track = tracks[slot];
    try {
      decide(slot, track, *record);
    } catch (const std::exception& error) {
      // The caller's function threw, or named a set that cannot be.
      fail(track, error.what());
    }
    track.seen.slot = slot;
    if (!track.shown && !track.learned)
      drop(slot);
    else
      show(slot, track);
  }

  // As if it were new, but for the set learned.
  static void renew(Track& track) {
    Track fresh;
    fresh.learned = std::move(track.learned);
    track = std::move(fresh);
  }

  // Where the slot is, where it should be, and whether it is for this node to move it, now.
  void decide(Slot slot, Track& track, const SlotState& record) {
    const auto now = time->now();
    auto serving = *record.served;
    auto pending = record.pending_from;
    // What is learned is a set that serves, so it is the word on a move this node's own record holds unfinished.
    if (track.learned && (track.learned->version > serving.version || (pending && track.learned->version == serving.version))) {
      serving = *track.learned;
      pending.reset();
    } else {
      track.learned.reset();
    }
    auto goal = pending ? serving.nodes : wanted(slot);
    std::sort(goal.begin(), goal.end());
    goal.erase(std::unique(goal.begin(), goal.end()), goal.end());
    const bool mine = serving.contains(self) || (pending && pending->contains(self));
    if (!mine || (!pending && goal == serving.nodes)) {
      renew(track);
      return;
    }
    auto& seen = track.seen;
    if (!track.shown || seen.wanted != goal || track.finishing != pending.has_value()) {
      renew(track);
      track.shown = true;
      track.finishing = pending.has_value();
      seen.slot = slot;
      seen.wanted = goal;
      seen.since = now;
    }
    seen.serving = serving;
    track.again.reset();
    if (goal.empty()) {
      seen.why = "no set is wanted for it";
      return;
    }
    // Its first live node. One unfinished is for the set it leaves, and for the other once none of that is left. A live
    // node may still leave it: it wants another set, or runs no Admission. So each after it waits one deadline more.
    auto drivers = pending ? pending->nodes : serving.nodes;
    if (pending)
      for (const auto& node : serving.nodes)
        if (!pending->contains(node)) drivers.push_back(node);
    const auto last = std::find(drivers.begin(), drivers.end(), self);
    const auto ahead = std::count_if(drivers.begin(), last, [this](const auto& node) { return live(node); });
    const auto turn = seen.since + options.settle + options.deadline * ahead;
    seen.driver = ahead == 0 || now >= turn ? self : *std::find_if(drivers.begin(), last, live);
    const auto from = std::max(turn, track.retry.value_or(seen.since));
    if (now < from) {
      track.again = from;
      return;
    }
    if (moving >= options.at_once) {
      waiting.insert(slot);
      return;
    }
    track.from = pending ? *pending : serving;
    track.to = pending ? serving : ReplicaSet::of(goal, serving.version + 1);
    move(slot, track, now);
  }

  void move(Slot slot, Track& track, contract::TimePoint now) {
    auto& seen = track.seen;
    ++moving;
    seen.moving = true;
    ++seen.attempts;
    seen.names = seen.bytes = 0;
    seen.unseeded.clear();
    track.turn = ++turns;
    track.begun = now;
    if (!track.finishing)
      for (const auto& node : track.to.nodes)
        if (!track.from.contains(node)) track.catching.insert(node);
    if (track.catching.empty()) return transfer(slot, track);
    const auto half = std::max(options.deadline / 2, std::chrono::milliseconds(1));
    // A catch_up that never says is not waited for past its half.
    if (options.catch_up) track.again = now + half;
    const auto joining = track.catching;
    for (const auto& node : joining) {
      if (options.catch_up) {
        // Told on any thread, inline perhaps.
        auto done = step([this, slot, turn = track.turn, node](const std::string& why) { caught_up(slot, turn, node, 0, 0, why); });
        const auto tell = [strand = strand, done = std::move(done)](std::string why) { asio::post(strand, [done, why = std::move(why)] { done(why); }); };
        try {
          options.catch_up(slot, track.from, node, half, tell);
        } catch (const std::exception& error) {
          tell(error.what());
        }
      } else {
        agreement.seed(space, slot, track.from.nodes, track.from.version, node, half, strand, step([this, slot, turn = track.turn, node](const Seeded& seeded) {
                         caught_up(slot, turn, node, seeded.sent, seeded.bytes, seeded.complete ? std::string() : seeded.why);
                       }));
      }
    }
  }

  void caught_up(Slot slot, uint64_t turn, const identity::NodeId& node, size_t names, size_t bytes, const std::string& why) {
    const auto found = tracks.find(slot);
    if (found == tracks.end() || found->second.turn != turn || !found->second.catching.erase(node)) return;
    auto& track = found->second;
    track.seen.names += names;
    track.seen.bytes += bytes;
    if (!why.empty()) track.seen.unseeded.emplace_back(node, why);
    if (track.catching.empty()) transfer(slot, track);
    show(slot, track);
    pump();
  }

  // Looked at while it moves: its catch_up has had its half.
  void overdue(Slot slot, Track& track) {
    if (track.catching.empty() || time->now() < track.begun + options.deadline / 2) return;
    for (const auto& node : track.catching) track.seen.unseeded.emplace_back(node, "it was not caught up in time");
    track.catching.clear();
    transfer(slot, track);
    show(slot, track);
  }

  void transfer(Slot slot, Track& track) {
    track.again.reset();
    const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(time->now() - track.begun);
    agreement.transfer(space, slot, track.from.nodes, track.from.version, track.to.nodes, track.to.version,
                       std::max(options.deadline - spent, std::chrono::milliseconds(1)), strand,
                       step([this, slot](const Outcome& outcome) { ended(slot, outcome); }));
  }

  void ended(Slot slot, const Outcome& outcome) {
    auto& track = tracks.at(slot);
    track.seen.moving = false;
    track.seen.why = outcome.why;
    --moving;
    if (outcome.committed) {
      ++moved;
      track.learned = track.to;
      track.shown = false;
      due.insert(slot);
    } else if (outcome.serving && outcome.serving->version > track.from.version) {
      // Another move came first. Where that left it is looked at now.
      ++refused;
      track.learned = outcome.serving;
      due.insert(slot);
    } else {
      ++failed;
      fail(track, outcome.why);
    }
    show(slot, track);
    pump();
  }

  void fail(Track& track, std::string why) {
    track.shown = true;
    track.seen.why = std::move(why);
    track.pause = std::min(std::max(track.pause * 2, first_pause), options.look_every);
    track.retry = track.again = time->now() + track.pause;
  }

  void show(Slot slot, const Track& track) {
    contract::Lock lock(mutex);
    if (track.shown)
      status.insert_or_assign(slot, track.seen);
    else
      status.erase(slot);
    totals.moved = moved;
    totals.refused = refused;
    totals.failed = failed;
  }

  void drop(Slot slot) {
    tracks.erase(slot);
    contract::Lock lock(mutex);
    status.erase(slot);
  }

  Agreement& agreement;
  const std::string space;
  const Wanted wanted;
  const Live live;
  const contract::TimeSource* const time;
  const AdmissionOptions options;
  const identity::NodeId self;
  const uint32_t slots;
  const asio::strand<asio::any_io_executor> strand;

  // The steps' own, touched only in one. When everything is next looked at; unset until begun.
  std::optional<contract::TimePoint> everything;
  std::map<Slot, Track> tracks;
  std::set<Slot> due;
  // Ready to move, once fewer than `at_once` do.
  std::set<Slot> waiting;
  bool looking = false;
  uint32_t moving = 0;
  uint64_t turns = 0;
  uint64_t moved = 0;
  uint64_t refused = 0;
  uint64_t failed = 0;

  // Lock order: `lifetime` before `mutex`.
  contract::SharedMutex lifetime;
  bool stopped DANNAN_GUARDED_BY(lifetime) = false;
  mutable contract::Mutex mutex;
  std::map<Slot, SlotAdmission> status DANNAN_GUARDED_BY(mutex);
  AdmissionStatus totals DANNAN_GUARDED_BY(mutex);
  std::shared_ptr<contract::TimeWait> timer DANNAN_GUARDED_BY(mutex);
};

Admission::Admission(Agreement& agreement, std::string space, Wanted wanted, Live live, const contract::TimeSource* time, asio::any_io_executor executor,
                     AdmissionOptions options) {
  if (space.empty()) throw std::invalid_argument("an admission needs the space it moves");
  if (!wanted) throw std::invalid_argument("an admission needs the sets wanted");
  if (!live) throw std::invalid_argument("an admission needs to know who is live");
  if (!time) throw std::invalid_argument("an admission needs a time source");
  if (options.settle.count() < 0) throw std::invalid_argument("an admission's settle cannot be negative");
  if (options.look_every.count() <= 0) throw std::invalid_argument("an admission's look_every must be positive");
  if (options.deadline.count() <= 0) throw std::invalid_argument("an admission's deadline must be positive");
  if (options.at_once == 0) throw std::invalid_argument("an admission moves at least one slot at once");
  _state = std::make_shared<State>(agreement, std::move(space), std::move(wanted), std::move(live), time, std::move(executor), std::move(options));
}

Admission::~Admission() { stop(); }

void Admission::start() {
  asio::post(_state->strand, _state->step([state = _state.get()] { state->begin(); }));
}

void Admission::changed() {
  asio::post(_state->strand, _state->step([state = _state.get()] {
    if (!state->everything) return;
    state->everything = state->time->now();
    state->pump();
  }));
}

void Admission::stop() {
  contract::WriteLock lock(_state->lifetime);
  _state->stopped = true;
  std::shared_ptr<contract::TimeWait> timer;
  {
    contract::Lock held(_state->mutex);
    timer.swap(_state->timer);
  }
  if (timer) timer->cancel();
}

AdmissionStatus Admission::status() const {
  contract::Lock lock(_state->mutex);
  auto out = _state->totals;
  for (const auto& [_, slot] : _state->status) out.slots.push_back(slot);
  return out;
}

}  // namespace dannan::agree
