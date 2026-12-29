//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/retained_memory.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace dannan::sched {
namespace {

bool lower(WorkClass work) { return work == WorkClass::loader || work == WorkClass::speculative; }

// Higher is more urgent: control 3, foreground 2, loader 1, speculative 0.
int priority(WorkClass work) { return 3 - static_cast<int>(work); }

// Nothing is free: a zero-byte request still holds one byte.
uint64_t charge(uint64_t bytes) { return std::max<uint64_t>(1, bytes); }

// Lower-class bytes the durable budget does not count. Idle transfer buffers are reclaimable, yet stay out of foreground's
// reserve as durable work does: a foreground caller that never waits never has them shed. Reassembly's exemption is bounded
// by the transport's own reassembly limits; the class reserves still apply to it.
bool beyond_durable_budget(MemoryOwner owner, bool reclaimable) {
  return (reclaimable && owner != MemoryOwner::transfer_buffers) || owner == MemoryOwner::rpc_frame || owner == MemoryOwner::bulk_frame;
}

// By ClassWaits::Outcome: admitted, stopped, cancelled, deadline, never_fits, no_progress.
constexpr std::array<MemoryRefusal, 6> refusal_of_outcome{MemoryRefusal::none,     MemoryRefusal::stopped,    MemoryRefusal::cancelled,
                                                          MemoryRefusal::deadline, MemoryRefusal::never_fits, MemoryRefusal::full};

// Dannan's own owners by name; null for anyone else's.
const char* own_name(MemoryOwner owner) {
  switch (owner) {
    case MemoryOwner::rpc_frame:
      return "dannan/rpc-frame";
    case MemoryOwner::transfer_buffers:
      return "dannan/transfer-buffers";
    case MemoryOwner::deferred_reply:
      return "dannan/deferred-reply";
    case MemoryOwner::bulk_frame:
      return "dannan/bulk-frame";
    case MemoryOwner::fetch_kept:
      return "dannan/fetch-kept";
    case MemoryOwner::hosted:
      return "dannan/hosted";
  }
  return nullptr;
}

}  // namespace

RetainedMemoryLedger::Lease::Lease(Lease&& other) noexcept : _anchor(std::move(other._anchor)), _id(other._id), _bytes(other._bytes) {
  other._id = 0;
  other._bytes = 0;
}

RetainedMemoryLedger::Lease& RetainedMemoryLedger::Lease::operator=(Lease&& other) noexcept {
  if (this != &other) {
    reset();
    _anchor = std::move(other._anchor);
    _id = other._id;
    _bytes = other._bytes;
    other._id = 0;
    other._bytes = 0;
  }
  return *this;
}

void RetainedMemoryLedger::Lease::reset() {
  if (!_anchor) return;
  {
    // The ledger gone, the lease goes quietly (Lir's TSan finding).
    contract::ReadLock lock(_anchor->mutex);
    if (_anchor->ledger) _anchor->ledger->release(_id);
  }
  _anchor.reset();
  _id = 0;
  _bytes = 0;
}

RetainedMemoryLedger::~RetainedMemoryLedger() {
  contract::WriteLock lock(_anchor->mutex);
  _anchor->ledger = nullptr;
}

RetainedMemoryLedger::RetainedMemoryLedger(uint64_t capacity_bytes, uint64_t control_reserve_bytes, uint64_t foreground_reserve_bytes,
                                           uint64_t loader_reserve_bytes, uint64_t reassembly_reserve_bytes, const contract::TimeSource* time)
    : _capacity(capacity_bytes),
      _control_reserve(control_reserve_bytes),
      _foreground_reserve(foreground_reserve_bytes),
      _loader_reserve(loader_reserve_bytes),
      _reassembly_reserve(reassembly_reserve_bytes),
      _classes(time) {
  if (!time) throw std::invalid_argument("a retained-memory ledger needs a time source");
  // Control's and reassembly's reserves stay nonzero: without them a node could not answer its
  // own control traffic or finish reading a message once full. Foreground's and loader's may be
  // 0 (0.13.0, the audit): no share kept back from the classes below.
  if (!_capacity || !_control_reserve || !_reassembly_reserve || _control_reserve > _capacity || _foreground_reserve > _capacity - _control_reserve ||
      _loader_reserve > _capacity - _control_reserve - _foreground_reserve ||
      _reassembly_reserve > _capacity - _control_reserve - _foreground_reserve - _loader_reserve)
    throw std::invalid_argument("retained-memory reserves exceed capacity");
}

MemoryOwner RetainedMemoryLedger::add_owner(const std::string& name) {
  contract::Lock lock(_mutex);
  return static_cast<MemoryOwner>(_owner_names.add(name));
}

uint64_t RetainedMemoryLedger::room(MemoryOwner owner) const noexcept {
  const auto non_control = _capacity - _control_reserve;
  // A data lane's reassembly leaves the reassembly reserve to the control lane (law 1).
  return owner == MemoryOwner::bulk_frame ? non_control - _reassembly_reserve : non_control;
}

// set_floors() keeps both floors inside any room.
uint64_t RetainedMemoryLedger::ceiling(WorkClass work, MemoryOwner owner, bool reclaimable) const noexcept {
  if (work == WorkClass::control) return _capacity;
  // As available_locked() has them, with nothing held: the floors kept, then the durable budget or the class's own floor.
  const auto most =
      room(owner) - (work == WorkClass::loader && !reclaimable ? 0 : _loader_floor) - (work == WorkClass::speculative && !reclaimable ? 0 : _speculative_floor);
  if (!lower(work) || beyond_durable_budget(owner, reclaimable)) return most;
  const auto budget = _capacity - _control_reserve - _foreground_reserve - (work == WorkClass::speculative ? _loader_reserve : 0);
  const auto own_floor = reclaimable ? 0 : work == WorkClass::loader ? _loader_floor : _speculative_floor;
  return std::min(most, std::max(budget, own_floor));
}

bool RetainedMemoryLedger::within_floor_locked(WorkClass work, uint64_t bytes) const noexcept {
  if (!lower(work)) return false;
  const auto floor = work == WorkClass::loader ? _loader_floor : _speculative_floor;
  const auto held = work == WorkClass::loader ? _lower_durable - _speculative_durable : _speculative_durable;
  return bytes <= floor && held <= floor - bytes;
}

uint64_t RetainedMemoryLedger::kept_from_locked(WorkClass work, bool reclaimable) const noexcept {
  const auto untaken = [](uint64_t floor, uint64_t held) { return floor - std::min(floor, held); };
  // Reclaimable bytes leave even their own class's floor alone, as they are no part of it.
  return (work == WorkClass::loader && !reclaimable ? 0 : untaken(_loader_floor, _lower_durable - _speculative_durable)) +
         (work == WorkClass::speculative && !reclaimable ? 0 : untaken(_speculative_floor, _speculative_durable));
}

// What every class shares is the capacity and the room outside control's reserve; a data lane's share and the
// lower classes' durable budgets are their own, and the reassembly reserve is reassembly's alone.
ClassWaits::Fit RetainedMemoryLedger::available_locked(WorkClass work, MemoryOwner owner, uint64_t bytes, bool reclaimable) const {
  using Fit = ClassWaits::Fit;
  // First, so that the figures below are never less than `bytes`, but for speculative's budget where its floor is larger.
  if (bytes > ceiling(work, owner, reclaimable)) return Fit::never;
  if (_used > _capacity - bytes) return Fit::wait_shared;
  if (work == WorkClass::control) return Fit::fits;
  const auto non_control = _capacity - _control_reserve;
  if (_used > non_control - bytes) return Fit::wait_shared;
  const auto share = room(owner);
  if (_used > share - bytes) return Fit::wait_own;
  // Control's wait comes before a floor (law 1); foreground's does not.
  if (lower(work) && _classes.waiting(WorkClass::control)) return Fit::wait_shared;
  if (!reclaimable && within_floor_locked(work, bytes)) return Fit::reserved_in_turn;
  // The floors are waited on as shared, so that small work passing by cannot starve a large waiter; a floor's
  // own work passes it. A data lane short only of its own share holds back nothing.
  const auto kept = kept_from_locked(work, reclaimable);
  if (kept > non_control - bytes - _used) return Fit::wait_shared;
  if (kept > share - bytes - _used) return Fit::wait_own;
  if (work == WorkClass::foreground) return Fit::fits;
  if (_classes.waiting(WorkClass::foreground)) return Fit::wait_shared;
  if (owner == MemoryOwner::rpc_frame) {
    const auto found = _owner_bytes.find(MemoryOwner::rpc_frame);
    const uint64_t held = found == _owner_bytes.end() ? 0 : found->second;
    if (held + bytes <= _reassembly_reserve) return Fit::reserved;
  }
  if (work == WorkClass::speculative && _classes.waiting(WorkClass::loader)) return Fit::wait_shared;
  if (beyond_durable_budget(owner, reclaimable)) return Fit::fits;
  const auto durable_lower = non_control - _foreground_reserve;
  if (_lower_durable + _idle_buffers > durable_lower - bytes) return Fit::wait_own;
  if (work == WorkClass::loader) return Fit::fits;
  const auto speculative = durable_lower - _loader_reserve;
  return bytes <= speculative && _speculative_durable + _idle_buffers <= speculative - bytes ? Fit::fits : Fit::wait_own;
}

MemoryRefusal RetainedMemoryLedger::refusal_locked(WorkClass work, MemoryOwner owner, uint64_t bytes, bool reclaimable) const {
  if (_stopping) return MemoryRefusal::stopped;
  const auto fit = available_locked(work, owner, bytes, reclaimable);
  if (fit == ClassWaits::Fit::never) return MemoryRefusal::never_fits;
  return _classes.admits(fit, work) ? MemoryRefusal::none : MemoryRefusal::full;
}

std::vector<std::function<void()>> RetainedMemoryLedger::request_shedding_locked(WorkClass incoming, Sheds sheds) {
  std::vector<std::function<void()>> callbacks;
  for (auto& [_, allocation] : _allocations) {
    if (!allocation.reclaimable || allocation.shed_requested) continue;
    // Idle buffers go for a waiter of any class, their own included.
    if (allocation.owner != MemoryOwner::transfer_buffers && (sheds == Sheds::idle_buffers || priority(allocation.work) >= priority(incoming))) continue;
    allocation.shed_requested = true;
    ++_shed_requests;
    callbacks.push_back(allocation.shed);
  }
  return callbacks;
}

RetainedMemoryLedger::Lease RetainedMemoryLedger::admit_locked(WorkClass work, MemoryOwner owner, uint64_t bytes, bool reclaimable,
                                                               std::function<void()> shed) {
  const auto id = _next_id++;
  _allocations.emplace(id, Allocation{work, owner, bytes, reclaimable, false, std::move(shed)});
  _used += bytes;
  _owner_bytes[owner] += bytes;
  if (reclaimable) {
    _reclaimable += bytes;
    if (owner == MemoryOwner::transfer_buffers) _idle_buffers += bytes;
  } else if (lower(work)) {
    _lower_durable += bytes;
    if (work == WorkClass::speculative) _speculative_durable += bytes;
  }
  _peak = std::max(_peak, _used);
  ++_admissions[index(work)];
  return Lease(_anchor, id, bytes);
}

std::optional<RetainedMemoryLedger::Lease> RetainedMemoryLedger::acquire(WorkClass work, MemoryOwner owner, uint64_t requested, TimePoint deadline,
                                                                         std::atomic_bool* cancelled, bool reclaimable, std::function<void()> shed,
                                                                         MemoryRefusal* why) {
  if (reclaimable && !shed) throw std::invalid_argument("reclaimable retained memory requires a shed callback");
  const auto bytes = charge(requested);
  contract::Lock lock(_mutex);
  ClassWaits::Bounds bounds;
  bounds.deadline = deadline;
  bounds.cancelled = cancelled;
  bool queued = false;
  const auto outcome = _classes.wait(
      lock, work, bounds, [&]() DANNAN_NO_THREAD_SAFETY_ANALYSIS { return _stopping; },
      [&]() DANNAN_NO_THREAD_SAFETY_ANALYSIS { return available_locked(work, owner, bytes, reclaimable); }, [&] { queued = true; },
      [&](contract::Lock& held) DANNAN_NO_THREAD_SAFETY_ANALYSIS {
        auto callbacks = request_shedding_locked(work, Sheds::all);
        if (callbacks.empty()) return false;
        // Shedding runs a holder's code: never under the ledger's lock. Best effort: a lease not let go stays charged,
        // and the waiter stays bounded by its deadline.
        held.unlock();
        run(callbacks);
        held.lock();
        return true;
      });
  if (why) *why = refusal_of_outcome[static_cast<size_t>(outcome)];
  if (outcome == ClassWaits::Outcome::never_fits) ++_never_fits;
  std::optional<Lease> lease;
  if (outcome == ClassWaits::Outcome::admitted) lease = admit_locked(work, owner, bytes, reclaimable, std::move(shed));
  if (!queued) return lease;
  // It may have held back a retry that fits now.
  auto retries = take_retries_locked();
  lock.unlock();
  run(retries);
  return lease;
}

std::optional<RetainedMemoryLedger::Lease> RetainedMemoryLedger::try_acquire(WorkClass work, MemoryOwner owner, uint64_t requested, bool reclaimable,
                                                                             std::function<void()> shed, MemoryRefusal* why) {
  if (reclaimable && !shed) throw std::invalid_argument("reclaimable retained memory requires a shed callback");
  // Reclaimable bytes have nothing shed for them: a pool takes some under the very lock its own callback takes.
  MemoryRefusal refused;
  auto lease = try_once(work, owner, requested, reclaimable, std::move(shed), lower(work) && !reclaimable ? Sheds::all : Sheds::nothing, nullptr, refused);
  if (why) *why = refused;
  return lease;
}

std::optional<RetainedMemoryLedger::Lease> RetainedMemoryLedger::try_acquire_under_lock(WorkClass work, MemoryOwner owner, uint64_t requested) {
  MemoryRefusal refused;
  return try_once(work, owner, requested, false, {}, lower(work) ? Sheds::idle_buffers : Sheds::nothing, nullptr, refused);
}

RetainedMemoryLedger::Attempt RetainedMemoryLedger::try_acquire_or_notify(WorkClass work, MemoryOwner owner, uint64_t requested, std::function<void()> retry) {
  Attempt attempt;
  MemoryRefusal why;
  attempt.lease = try_once(work, owner, requested, false, {}, Sheds::all, &retry, why);
  attempt.refused = why == MemoryRefusal::never_fits || why == MemoryRefusal::stopped;
  return attempt;
}

std::optional<RetainedMemoryLedger::Lease> RetainedMemoryLedger::try_once(WorkClass work, MemoryOwner owner, uint64_t requested, bool reclaimable,
                                                                          std::function<void()> shed, Sheds sheds, std::function<void()>* retry,
                                                                          MemoryRefusal& why) {
  const auto bytes = charge(requested);
  contract::Lock lock(_mutex);
  why = refusal_locked(work, owner, bytes, reclaimable);
  if (why == MemoryRefusal::full && sheds != Sheds::nothing) {
    // As a waiter does: what may be shed is, before it is refused or its retry is left to a release.
    auto callbacks = request_shedding_locked(work, sheds);
    if (!callbacks.empty()) {
      lock.unlock();
      run(callbacks);
      lock.lock();
      why = refusal_locked(work, owner, bytes, reclaimable);
    }
  }
  if (why == MemoryRefusal::none) return admit_locked(work, owner, bytes, reclaimable, std::move(shed));
  if (why == MemoryRefusal::never_fits) ++_never_fits;
  if (why == MemoryRefusal::full && retry) {
    _retries.push_back(std::move(*retry));
    ++_release_waits;
  }
  return std::nullopt;
}

std::vector<std::function<void()>> RetainedMemoryLedger::take_retries_locked() { return std::exchange(_retries, {}); }

void RetainedMemoryLedger::run(std::vector<std::function<void()>>& retries) noexcept {
  for (auto& retry : retries) {
    try {
      if (retry) retry();
    } catch (...) {
      // A holder's retry posts its work; one that throws loses only its own wake, or keeps its own lease.
    }
  }
}

RetainedMemoryLedger::Lease RetainedMemoryLedger::restore(WorkClass work, MemoryOwner owner, uint64_t requested) {
  const auto bytes = charge(requested);
  contract::Lock lock(_mutex);
  _restored += bytes;
  auto lease = admit_locked(work, owner, bytes, false, {});
  --_admissions[index(work)];  // a restore is not an admission
  return lease;
}

void RetainedMemoryLedger::release(uint64_t id) {
  std::vector<std::function<void()>> retries;
  {
    contract::Lock lock(_mutex);
    if (!release_locked(id)) return;
    retries = take_retries_locked();
  }
  run(retries);
}

bool RetainedMemoryLedger::release_locked(uint64_t id) {
  const auto found = _allocations.find(id);
  if (found == _allocations.end()) return false;
  const auto allocation = std::move(found->second);
  _allocations.erase(found);
  _used -= allocation.bytes;
  if ((_owner_bytes[allocation.owner] -= allocation.bytes) == 0) _owner_bytes.erase(allocation.owner);
  if (allocation.reclaimable) {
    _reclaimable -= allocation.bytes;
    if (allocation.owner == MemoryOwner::transfer_buffers) _idle_buffers -= allocation.bytes;
  } else if (lower(allocation.work)) {
    _lower_durable -= allocation.bytes;
    if (allocation.work == WorkClass::speculative) _speculative_durable -= allocation.bytes;
  }
  _classes.released();
  return true;
}

void RetainedMemoryLedger::set_floors(uint64_t loader_bytes, uint64_t speculative_bytes) {
  const auto most = _capacity - _control_reserve - _foreground_reserve - _reassembly_reserve;
  if (loader_bytes > most || speculative_bytes > most - loader_bytes) throw std::invalid_argument("the background floors do not fit beside the reserves");
  std::vector<std::function<void()>> retries;
  {
    contract::Lock lock(_mutex);
    _loader_floor = loader_bytes;
    _speculative_floor = speculative_bytes;
    _classes.wake_all();
    retries = take_retries_locked();
  }
  run(retries);
}

RetainedMemoryLedger::Floors RetainedMemoryLedger::floors(const BackgroundShares& shares, uint64_t foreground_least) const {
  if (shares.loader > 1000 || shares.speculative > 1000 - shares.loader) throw std::invalid_argument("the background shares are more than the whole");
  const auto most = _capacity - _control_reserve - _foreground_reserve - _reassembly_reserve;
  const auto part = [](uint64_t of, uint64_t share, uint64_t whole) { return of / whole * share + of % whole * share / whole; };
  Floors out{part(most, shares.loader, 1000), part(most, shares.speculative, 1000)};
  const auto all = _capacity - _control_reserve - _reassembly_reserve;
  const auto together = shares.loader + shares.speculative;
  if (foreground_least < all && all - foreground_least < out.loader + out.speculative)
    out = {part(all - foreground_least, shares.loader, together), part(all - foreground_least, shares.speculative, together)};
  return out;
}

void RetainedMemoryLedger::set_shares(const BackgroundShares& shares, uint64_t foreground_least) {
  const auto kept = floors(shares, foreground_least);
  set_floors(kept.loader, kept.speculative);
}

void RetainedMemoryLedger::wake() {
  contract::Lock lock(_mutex);
  _classes.wake_all();
}

void RetainedMemoryLedger::stop() {
  std::vector<std::function<void()>> retries;
  {
    contract::Lock lock(_mutex);
    _stopping = true;
    _classes.wake_all();
    retries = take_retries_locked();
  }
  run(retries);
}

RetainedMemoryStats RetainedMemoryLedger::stats() const {
  contract::Lock lock(_mutex);
  RetainedMemoryStats out;
  out.capacity_bytes = _capacity;
  out.control_reserve_bytes = _control_reserve;
  out.foreground_reserve_bytes = _foreground_reserve;
  out.loader_reserve_bytes = _loader_reserve;
  out.reassembly_reserve_bytes = _reassembly_reserve;
  out.loader_floor_bytes = _loader_floor;
  out.speculative_floor_bytes = _speculative_floor;
  out.used_bytes = _used;
  out.peak_used_bytes = _peak;
  out.reclaimable_bytes = _reclaimable;
  out.owner_bytes = _owner_bytes;
  for (const auto& [owner, _] : _owner_bytes) {
    if (const char* own = own_name(owner)) {
      out.owner_names.emplace(owner, own);
    } else if (const auto* name = _owner_names.find(static_cast<uint64_t>(owner))) {
      out.owner_names.emplace(owner, *name);
    }
  }
  out.admissions = _admissions;
  out.waits = _classes.all_waits();
  out.shed_requests = _shed_requests;
  out.never_fit_refusals = _never_fits;
  out.cancelled_waits = _classes.ended(ClassWaits::Outcome::cancelled);
  out.deadline_waits = _classes.ended(ClassWaits::Outcome::deadline);
  out.stopped_waits = _classes.ended(ClassWaits::Outcome::stopped);
  out.restored_bytes = _restored;
  out.release_waiters = _retries.size();
  out.release_waits = _release_waits;
  return out;
}

}  // namespace dannan::sched
