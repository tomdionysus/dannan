//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The node's ledger of retained memory, by work class, with each class's reserve.

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/names.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/sched/class_waits.h"
#include "dannan/sched/shares.h"
#include "dannan/sched/work.h"

namespace dannan::sched {

/// Who holds retained memory, for the per-owner figures in Status. Dannan's own owners are the
/// constants below; a hosted system's are names of its choosing (memory_owner()), so the set is open
/// and nobody hands out numbers.
enum class MemoryOwner : uint64_t {
  /// Inbound frames being reassembled, and requests until their handler returns.
  rpc_frame = 1,
  /// Large buffers the node's BufferPool holds for reuse.
  transfer_buffers = 2,
  /// What a deferring handler holds for its answer (net::Answer::hold(), 0.12.0).
  deferred_reply = 3,
  /// Inbound frames on a data lane being reassembled, and requests until their handler returns
  /// (0.14.0): kept out of the reassembly reserve, which stays the control lane's.
  bulk_frame = 4,
  /// A value a holder keeps whole for a fetch begun again (0.16.0): what is past the agreement's
  /// fetch_keep_bytes.
  fetch_kept = 5,
  /// What a hosted system holds without naming an owner (Budget::reserve(work, bytes)).
  hosted = 6,
};

/// The owner a name stands for (contract::name_number()): "system/what", for example "dagda/payload".
/// A constant expression for a name written in the source. RetainedMemoryLedger::add_owner() takes
/// the name into use, which is what finds two names on one number and puts the name beside the figure.
/// @throws std::invalid_argument for a name that is not well formed.
constexpr MemoryOwner memory_owner(std::string_view name) { return static_cast<MemoryOwner>(contract::name_number(name)); }

/// Why the ledger gave no lease (0.16.0).
enum class MemoryRefusal {
  /// It gave one.
  none,
  /// The class could never hold that much for that owner, at the reserves and floors as they are: asking again, or
  /// waiting, brings nothing until they change. Budget::declare() finds it at the start.
  never_fits,
  /// No room now, or a waiter ahead holds it back: a later try may be admitted.
  full,
  /// A wait's deadline passed.
  deadline,
  /// A wait was cancelled.
  cancelled,
  /// The ledger has stopped, and admits nothing more.
  stopped,
};

/// The ledger as it stands, for Status.
struct DANNAN_API RetainedMemoryStats {
  /// The total budget.
  uint64_t capacity_bytes = 0;
  /// Headroom only control may use.
  uint64_t control_reserve_bytes = 0;
  /// Headroom kept for foreground.
  uint64_t foreground_reserve_bytes = 0;
  /// Headroom kept for loader.
  uint64_t loader_reserve_bytes = 0;
  /// Inbound reassembly's own reserve.
  uint64_t reassembly_reserve_bytes = 0;
  /// Kept for loader now, as set_floors() last had it (0.16.0): the floor in force, after any lowering.
  uint64_t loader_floor_bytes = 0;
  /// Kept for speculative work now, likewise (0.16.0).
  uint64_t speculative_floor_bytes = 0;
  /// Held now.
  uint64_t used_bytes = 0;
  /// The most held at once since the ledger was made.
  uint64_t peak_used_bytes = 0;
  /// Held now by reclaimable leases, which shed when a higher class would wait.
  uint64_t reclaimable_bytes = 0;
  /// Held now, by owner.
  std::map<MemoryOwner, uint64_t> owner_bytes;
  /// The names of the owners in owner_bytes: Dannan's own as "dannan/...", and those add_owner() took.
  /// One charged without being added has no entry; contract::number_text() writes it.
  std::map<MemoryOwner, std::string> owner_names;
  /// Leases granted, by WorkClass.
  std::array<uint64_t, 4> admissions{};
  /// Waits begun, by WorkClass.
  std::array<uint64_t, 4> waits{};
  /// Times a reclaimable holder was asked to shed.
  uint64_t shed_requests = 0;
  /// Requests, waiting or not, refused because the class could never hold them (0.16.0). Not 0: a unit of work is larger
  /// than the node's budget for it, which more memory or a smaller unit mends and time does not.
  uint64_t never_fit_refusals = 0;
  /// Waits that ended cancelled. Until 0.16.0 those that ended at a deadline or a stop were counted here too.
  uint64_t cancelled_waits = 0;
  /// Waits that ended at their deadline (0.16.0).
  uint64_t deadline_waits = 0;
  /// Waits that ended because the ledger stopped (0.16.0).
  uint64_t stopped_waits = 0;
  /// Bytes restored at recovery (restore()).
  uint64_t restored_bytes = 0;
  /// Holders waiting now to be told of a release (try_acquire_or_notify(), 0.14.0): a session's
  /// reader paused on a full ledger is one.
  uint64_t release_waiters = 0;
  /// Such waits begun since the ledger was made.
  uint64_t release_waits = 0;
};

/// The node's ledger of heap retained across an asynchronous boundary (a queued frame, a pending
/// publication, a cached page), one per node, handed to whatever retains; Context::budget() is a
/// hosted system's view of it.
///
/// Reserves are headroom inside one total, by class, so a lower class can never starve a higher one
/// (the four laws):
///
/// | Class | May use |
/// |---|---|
/// | control | the whole total (law 1) |
/// | foreground | everything but control's reserve (law 2) |
/// | loader | also leaves foreground's reserve; its durable bytes stand aside while control or foreground waits (law 3) |
/// | speculative | also leaves loader's reserve, and waits behind a waiting loader (law 4) |
///
/// Inbound reassembly (MemoryOwner::rpc_frame) has a small reserve of its own ahead of the lower
/// gates, and is exempt from the durable-lower budget: publication holds its bytes until a peer's
/// confirmation is reassembled, so charging reassembly to the same budget would deadlock. A data
/// lane's reassembly (MemoryOwner::bulk_frame, 0.14.0) is exempt the same way, but never takes the
/// reassembly reserve: outside control it stops short of control's reserve and the reassembly
/// reserve both, so bulk transfers can never leave the control lane without room to read its
/// heads, leases and calls (law 1).
/// Reclaimable memory may borrow idle headroom only with a shed callback, which a higher class that
/// would otherwise wait calls before waiting, and so does a loader or speculative caller of
/// try_acquire() (0.16.0). The buffer pool's idle buffers (reclaimable, as
/// MemoryOwner::transfer_buffers) are shed for a waiter of any class, and keep out of foreground's
/// and loader's reserves as durable bytes do (0.16.0). Thread-safe.
class DANNAN_API RetainedMemoryLedger {
  /// @cond internal
  struct Anchor;
  /// @endcond

 public:
  /// Held bytes, released when the lease goes. Move-only. A lease may outlive its ledger (a call's
  /// completion still on a shared io context after its node is destroyed): its release then does
  /// nothing.
  class Lease {
   public:
    /// Holds nothing.
    Lease() = default;
    /// Not copyable: one lease, one release.
    Lease(const Lease&) = delete;
    /// Not copyable.
    Lease& operator=(const Lease&) = delete;
    /// Moves the bytes held; the lease moved from holds nothing.
    Lease(Lease&& other) noexcept;
    /// Releases what this holds, then takes the other's.
    Lease& operator=(Lease&& other) noexcept;
    /// Releases what it holds.
    ~Lease() { reset(); }
    /// Releases what it holds now.
    void reset();
    /// The bytes held.
    uint64_t bytes() const noexcept { return _bytes; }
    /// Whether it holds anything.
    explicit operator bool() const noexcept { return _anchor != nullptr; }

   private:
    friend class RetainedMemoryLedger;
    Lease(std::shared_ptr<Anchor> anchor, uint64_t id, uint64_t bytes) : _anchor(std::move(anchor)), _id(id), _bytes(bytes) {}
    std::shared_ptr<Anchor> _anchor;
    uint64_t _id = 0;
    uint64_t _bytes = 0;
  };

  /// @param capacity_bytes the total.
  /// @throws std::invalid_argument unless the control and reassembly reserves are nonzero and
  ///   every reserve fits inside the total: control, then foreground, then loader, then the
  ///   reassembly reserve. Foreground's and loader's may be 0 (0.13.0); or without `time`.
  /// @param time the clock a wait's deadline is read on; outlives the ledger.
  RetainedMemoryLedger(uint64_t capacity_bytes, uint64_t control_reserve_bytes, uint64_t foreground_reserve_bytes, uint64_t loader_reserve_bytes,
                       uint64_t reassembly_reserve_bytes, const contract::TimeSource* time);
  /// Leases still held go quiet: their release does nothing. Waits for a release in flight on
  /// another thread.
  ~RetainedMemoryLedger();
  /// Not copyable.
  RetainedMemoryLedger(const RetainedMemoryLedger&) = delete;
  /// Not copyable.
  RetainedMemoryLedger& operator=(const RetainedMemoryLedger&) = delete;
  /// Not movable: leases point at it.
  RetainedMemoryLedger(RetainedMemoryLedger&&) = delete;

  /// Takes an owner's name into use, at any time. The same name again gives the same owner. Never waits.
  /// @return memory_owner(name).
  /// @throws std::invalid_argument for a name that is not well formed, or one whose number another name
  ///   holds or is Dannan's.
  MemoryOwner add_owner(const std::string& name);
  /// Waits until `bytes` may be held. Waits on locks and on other holders.
  /// @param deadline on the steady clock; a default TimePoint: none.
  /// @param cancelled when set and the ledger woken (wake()), the wait ends empty.
  /// @param reclaimable the bytes may be shed: they borrow idle headroom, and `shed` is called when a
  ///   higher class would otherwise wait.
  /// @param why when not null, set to why there is no lease, or to MemoryRefusal::none (0.16.0).
  /// @return the lease; empty when the deadline passes, it is cancelled, or the ledger stops, and at
  ///   once when the class could never hold that much, or a floor raised meanwhile leaves it no room ever.
  std::optional<Lease> acquire(WorkClass, MemoryOwner, uint64_t bytes, TimePoint deadline, std::atomic_bool* cancelled = nullptr, bool reclaimable = false,
                               std::function<void()> shed = {}, MemoryRefusal* why = nullptr);
  /// Never waits: a lease if `bytes` may be held now and no waiter ahead holds it back (waiters are
  /// served by class, highest first, then in arrival order), else empty. For loader and speculative bytes that are not
  /// themselves reclaimable, what may be shed for the class is, first (0.16.0): those callbacks run here, on the caller's
  /// thread, so call this under no lock that a shed callback takes. A holder that gives back later, on another executor,
  /// serves a later try.
  /// @param why when not null, set to why there is no lease, or to MemoryRefusal::none (0.16.0).
  std::optional<Lease> try_acquire(WorkClass, MemoryOwner, uint64_t bytes, bool reclaimable = false, std::function<void()> shed = {},
                                   MemoryRefusal* why = nullptr);
  /// As try_acquire(), for a caller that holds a lock of its own (0.16.0): of what may be shed only a buffer pool's idle
  /// buffers are, whose giving back takes the pool's lock alone. No other holder's callback runs, so none can wait for
  /// the caller's lock.
  std::optional<Lease> try_acquire_under_lock(WorkClass, MemoryOwner, uint64_t bytes);

  /// What try_acquire_or_notify() gave.
  struct Attempt {
    /// The lease, when `bytes` could be held now.
    std::optional<Lease> lease;
    /// No lease and never will be: more than the class may ever hold for that owner, or the
    /// ledger stopped. The retry is not kept.
    bool refused = false;
  };
  /// Never waits and never blocks a thread (0.14.0): a lease if `bytes` may be held now and no
  /// waiter ahead holds it back; if not, `retry` is kept and called once, after the next release,
  /// when a waiter leaves, or when the ledger stops, on that thread and outside the ledger's lock. It must not block: post the
  /// retry to the holder's own executor. Before the retry is kept, what may be shed for this class is (0.16.0): those
  /// callbacks run here, on the caller's thread, so call this under no lock that a shed callback takes. Refused at once, keeping nothing, for what could never
  /// be held.
  Attempt try_acquire_or_notify(WorkClass, MemoryOwner, uint64_t bytes, std::function<void()> retry);
  /// Sets the bytes kept for loader and for speculative work (0.16.0, law 2's reserved share): foreground
  /// stops short of what either has not yet taken of its floor, and each may hold up to its floor while
  /// foreground is full or waits. Reclaimable bytes do not count towards a floor, and one admission larger
  /// than what is left of it waits as any other does. A data lane's reassembly (MemoryOwner::bulk_frame) still
  /// leaves the reassembly reserve first (law 1). 0 and 0, as a ledger begins: none kept. Waiters look again.
  /// @throws std::invalid_argument unless both fit beside the control, foreground and reassembly reserves.
  void set_floors(uint64_t loader_bytes, uint64_t speculative_bytes);
  /// A floor in bytes for each background class.
  struct Floors {
    /// Loader's.
    uint64_t loader = 0;
    /// Speculative's.
    uint64_t speculative = 0;
  };
  /// The floors `shares` come to: each its share of what the control, foreground and reassembly reserves leave,
  /// both made smaller in proportion where they would leave foreground no room for `foreground_least` bytes at
  /// once, so that no rise in a share has a large message refused for good. A ledger that could not hold that
  /// much anyway gives it no heed. Never waits.
  /// @throws std::invalid_argument for shares of more than the whole.
  Floors floors(const BackgroundShares& shares, uint64_t foreground_least = 0) const;
  /// set_floors() from floors() (0.16.0, a node's Shares).
  void set_shares(const BackgroundShares& shares, uint64_t foreground_least = 0);
  /// Ownership of work already acknowledged, reconstructed at recovery. Never refused; an overcommit
  /// blocks new admissions until it drains.
  Lease restore(WorkClass, MemoryOwner, uint64_t bytes);
  /// Wakes every waiter to check its cancellation flag again.
  void wake();
  /// Ends every wait empty and refuses every later admission.
  void stop();
  /// The ledger as it stands.
  RetainedMemoryStats stats() const;

  /// @cond internal
 private:
  struct Allocation {
    WorkClass work = WorkClass::control;
    MemoryOwner owner = MemoryOwner::rpc_frame;
    uint64_t bytes = 0;
    bool reclaimable = false;
    bool shed_requested = false;
    std::function<void()> shed;
  };

  // What every lease holds in place of the ledger: the ledger while it lives, nothing
  // after. A release holds it shared across the release; the ledger's end takes it
  // exclusively. Lock order: the anchor's, then the ledger's _mutex.
  struct Anchor {
    explicit Anchor(RetainedMemoryLedger* owner) : ledger(owner) {}
    contract::SharedMutex mutex;
    RetainedMemoryLedger* ledger DANNAN_GUARDED_BY(mutex);
  };

  static constexpr size_t index(WorkClass work) noexcept { return static_cast<size_t>(work); }
  // What `owner`'s bytes outside control may fill, every class's together.
  uint64_t room(MemoryOwner) const noexcept;
  // The most one request of `owner` may ever hold in `work`, at the floors as they are.
  uint64_t ceiling(WorkClass, MemoryOwner, bool reclaimable) const noexcept DANNAN_REQUIRES(_mutex);
  // Whether `bytes` more stay within `work`'s own floor.
  bool within_floor_locked(WorkClass, uint64_t bytes) const noexcept DANNAN_REQUIRES(_mutex);
  // What the lower classes other than `work` have not yet taken of their floors.
  uint64_t kept_from_locked(WorkClass, bool reclaimable) const noexcept DANNAN_REQUIRES(_mutex);
  // Takes the retries waiting on a release, to call outside the lock.
  std::vector<std::function<void()>> take_retries_locked() DANNAN_REQUIRES(_mutex);
  static void run(std::vector<std::function<void()>>& retries) noexcept;
  ClassWaits::Fit available_locked(WorkClass, MemoryOwner, uint64_t bytes, bool reclaimable) const DANNAN_REQUIRES(_mutex);
  // Why a try-once may not take it now; none: it fits, and no waiter ahead holds it back.
  MemoryRefusal refusal_locked(WorkClass, MemoryOwner, uint64_t bytes, bool reclaimable) const DANNAN_REQUIRES(_mutex);
  // What a try has shed for it.
  enum class Sheds { nothing, idle_buffers, all };
  // One try, with what `sheds` says shed for it first; `retry`, when not null, is kept if it is full.
  std::optional<Lease> try_once(WorkClass, MemoryOwner, uint64_t requested, bool reclaimable, std::function<void()> shed, Sheds sheds,
                                std::function<void()>* retry, MemoryRefusal& why);
  std::vector<std::function<void()>> request_shedding_locked(WorkClass incoming, Sheds sheds) DANNAN_REQUIRES(_mutex);
  Lease admit_locked(WorkClass, MemoryOwner, uint64_t bytes, bool reclaimable, std::function<void()> shed) DANNAN_REQUIRES(_mutex);
  void release(uint64_t id);
  // False when `id` holds nothing.
  bool release_locked(uint64_t id) DANNAN_REQUIRES(_mutex);

  const uint64_t _capacity;
  const uint64_t _control_reserve;
  const uint64_t _foreground_reserve;
  const uint64_t _loader_reserve;
  const uint64_t _reassembly_reserve;
  mutable contract::Mutex _mutex;
  std::map<uint64_t, Allocation> _allocations DANNAN_GUARDED_BY(_mutex);
  uint64_t _next_id DANNAN_GUARDED_BY(_mutex) = 1;
  uint64_t _used DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _reclaimable DANNAN_GUARDED_BY(_mutex) = 0;
  // Of the reclaimable, the buffer pool's idle buffers.
  uint64_t _idle_buffers DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _lower_durable DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _speculative_durable DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _loader_floor DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _speculative_floor DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _peak DANNAN_GUARDED_BY(_mutex) = 0;
  std::map<MemoryOwner, uint64_t> _owner_bytes DANNAN_GUARDED_BY(_mutex);
  contract::NameTable _owner_names DANNAN_GUARDED_BY(_mutex);
  std::array<uint64_t, 4> _admissions DANNAN_GUARDED_BY(_mutex){};
  ClassWaits _classes DANNAN_GUARDED_BY(_mutex);
  uint64_t _shed_requests DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _never_fits DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _restored DANNAN_GUARDED_BY(_mutex) = 0;
  std::vector<std::function<void()>> _retries DANNAN_GUARDED_BY(_mutex);
  uint64_t _release_waits DANNAN_GUARDED_BY(_mutex) = 0;
  bool _stopping DANNAN_GUARDED_BY(_mutex) = false;
  const std::shared_ptr<Anchor> _anchor = std::make_shared<Anchor>(this);
  /// @endcond
};

}  // namespace dannan::sched
