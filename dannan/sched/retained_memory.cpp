//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/sched/retained_memory.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace dannan::sched {
namespace {

bool lower(WorkClass work) { return work == WorkClass::loader || work == WorkClass::speculative; }

// Higher is more urgent: control 3, foreground 2, loader 1, speculative 0.
int priority(WorkClass work) { return 3 - static_cast<int>(work); }

// Nothing is free: a zero-byte request still holds one byte.
uint64_t charge(uint64_t bytes) { return std::max<uint64_t>(1, bytes); }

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

uint64_t RetainedMemoryLedger::ceiling(WorkClass work, MemoryOwner owner) const noexcept {
  if (work == WorkClass::control) return _capacity;
  const auto non_control = _capacity - _control_reserve;
  return owner == MemoryOwner::bulk_frame ? non_control - _reassembly_reserve : non_control;
}

// What every class shares is the capacity and the room outside control's reserve; a data lane's share and the
// lower classes' durable budgets are their own, and the reassembly reserve is reassembly's alone.
ClassWaits::Fit RetainedMemoryLedger::available_locked(WorkClass work, MemoryOwner owner, uint64_t bytes, bool reclaimable) const {
  using Fit = ClassWaits::Fit;
  if (bytes > _capacity || _used > _capacity - bytes) return Fit::wait_shared;
  if (work == WorkClass::control) return Fit::fits;
  const auto non_control = _capacity - _control_reserve;
  if (bytes > non_control || _used > non_control - bytes) return Fit::wait_shared;
  // A data lane's reassembly leaves the reassembly reserve to the control lane (law 1).
  if (owner == MemoryOwner::bulk_frame) {
    const auto share = ceiling(work, owner);
    if (bytes > share || _used > share - bytes) return Fit::wait_own;
  }
  if (work == WorkClass::foreground) return Fit::fits;
  if (_classes.waiting(WorkClass::control) || _classes.waiting(WorkClass::foreground)) return Fit::wait_shared;
  if (owner == MemoryOwner::rpc_frame) {
    const auto found = _owner_bytes.find(MemoryOwner::rpc_frame);
    const uint64_t held = found == _owner_bytes.end() ? 0 : found->second;
    if (held + bytes <= _reassembly_reserve) return Fit::reserved;
  }
  if (work == WorkClass::speculative && _classes.waiting(WorkClass::loader)) return Fit::wait_shared;
  if (reclaimable) return Fit::fits;
  // Reassembly's exemption from the durable-lower budget is bounded by the
  // transport's own reassembly limits; the class reserves above still apply.
  if (owner == MemoryOwner::rpc_frame || owner == MemoryOwner::bulk_frame) return Fit::fits;
  const auto durable_lower = non_control - _foreground_reserve;
  if (bytes > durable_lower || _lower_durable > durable_lower - bytes) return Fit::wait_own;
  if (work == WorkClass::loader) return Fit::fits;
  const auto speculative = durable_lower - _loader_reserve;
  return bytes <= speculative && _speculative_durable <= speculative - bytes ? Fit::fits : Fit::wait_own;
}

bool RetainedMemoryLedger::admissible_locked(WorkClass work, MemoryOwner owner, uint64_t bytes, bool reclaimable) const {
  const auto fit = available_locked(work, owner, bytes, reclaimable);
  return fit == ClassWaits::Fit::reserved || (fit == ClassWaits::Fit::fits && !_classes.blocked(work));
}

std::vector<std::function<void()>> RetainedMemoryLedger::request_shedding_locked(WorkClass incoming) {
  std::vector<std::function<void()>> callbacks;
  for (auto& [_, allocation] : _allocations) {
    if (!allocation.reclaimable || allocation.shed_requested || priority(allocation.work) >= priority(incoming)) continue;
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
  } else if (lower(work)) {
    _lower_durable += bytes;
    if (work == WorkClass::speculative) _speculative_durable += bytes;
  }
  _peak = std::max(_peak, _used);
  ++_admissions[index(work)];
  return Lease(_anchor, id, bytes);
}

std::optional<RetainedMemoryLedger::Lease> RetainedMemoryLedger::acquire(WorkClass work, MemoryOwner owner, uint64_t requested, TimePoint deadline,
                                                                         std::atomic_bool* cancelled, bool reclaimable, std::function<void()> shed) {
  if (reclaimable && !shed) throw std::invalid_argument("reclaimable retained memory requires a shed callback");
  const auto bytes = charge(requested);
  const auto ceiling = work == WorkClass::control ? _capacity : _capacity - _control_reserve;
  if (bytes > ceiling) return std::nullopt;
  contract::Lock lock(_mutex);
  ClassWaits::Bounds bounds;
  bounds.deadline = deadline;
  bounds.cancelled = cancelled;
  bool queued = false;
  const auto outcome = _classes.wait(
      lock, work, bounds, [&]() DANNAN_NO_THREAD_SAFETY_ANALYSIS { return _stopping; },
      [&]() DANNAN_NO_THREAD_SAFETY_ANALYSIS { return available_locked(work, owner, bytes, reclaimable); }, [&] { queued = true; },
      [&](contract::Lock& held) DANNAN_NO_THREAD_SAFETY_ANALYSIS {
        auto callbacks = request_shedding_locked(work);
        if (callbacks.empty()) return false;
        // Shedding runs a holder's code: never under the ledger's lock.
        held.unlock();
        for (auto& callback : callbacks) {
          try {
            callback();
          } catch (...) {
            // Best effort: the still-live lease stays charged and the waiter
            // stays bounded by its deadline.
          }
        }
        held.lock();
        return true;
      });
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
                                                                             std::function<void()> shed) {
  if (reclaimable && !shed) throw std::invalid_argument("reclaimable retained memory requires a shed callback");
  const auto bytes = charge(requested);
  contract::Lock lock(_mutex);
  if (_stopping || !admissible_locked(work, owner, bytes, reclaimable)) return std::nullopt;
  return admit_locked(work, owner, bytes, reclaimable, std::move(shed));
}

RetainedMemoryLedger::Attempt RetainedMemoryLedger::try_acquire_or_notify(WorkClass work, MemoryOwner owner, uint64_t requested, std::function<void()> retry) {
  const auto bytes = charge(requested);
  Attempt attempt;
  contract::Lock lock(_mutex);
  if (_stopping || bytes > ceiling(work, owner)) {
    attempt.refused = true;
  } else if (admissible_locked(work, owner, bytes, false)) {
    attempt.lease = admit_locked(work, owner, bytes, false, {});
  } else {
    _retries.push_back(std::move(retry));
    ++_release_waits;
  }
  return attempt;
}

std::vector<std::function<void()>> RetainedMemoryLedger::take_retries_locked() { return std::exchange(_retries, {}); }

void RetainedMemoryLedger::run(std::vector<std::function<void()>>& retries) noexcept {
  for (auto& retry : retries) {
    try {
      if (retry) retry();
    } catch (...) {
      // A holder's retry posts its work; one that throws loses only its own wake.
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
  } else if (lower(allocation.work)) {
    _lower_durable -= allocation.bytes;
    if (allocation.work == WorkClass::speculative) _speculative_durable -= allocation.bytes;
  }
  _classes.released();
  return true;
}

void RetainedMemoryLedger::set_floors(uint64_t loader_bytes, uint64_t speculative_bytes) {
  contract::Lock lock(_mutex);
  _loader_floor = loader_bytes;
  _speculative_floor = speculative_bytes;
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
  out.cancelled_waits = _classes.gave_up();
  out.restored_bytes = _restored;
  out.release_waiters = _retries.size();
  out.release_waits = _release_waits;
  return out;
}

}  // namespace dannan::sched
