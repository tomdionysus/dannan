//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/export.h"
#include "dannan/status/log.h"

// An acceptor store held in memory (TODO/2026-11-20-stack-plan.md, item 1), for a hosted
// system's spaces before a durable store holds them (Dagda's), and for tests. It answers from
// memory, so a write it accepts is `decided`, never `replicated`.
//
// A process that starts holds nothing it voted before. Unless it is told it holds everything
// there is to hold (a cluster's first start), it is not ready: it may not vote until it has
// caught up and the hosted system calls set_ready(). A store that voted with lost state could
// commit two values for one name.
//
// Values are the hosted system's bytes. The codec says how they are summarised (SHA-256 by
// default) and how a delta is applied to the value at its base; with no apply, every delta is
// asked for whole. keep() is all or nothing: every delta and summary is checked before anything
// changes. A codec's chain (0.16.0) is asked at each delta this store applies and checked against
// what apply made: this store holds its values, so apply decides what is kept, and a chain that
// answered otherwise is counted (chain_faults()) and said once, at WARN, naming the space. Every completion is posted to the executor the store was made with,
// never called inline. Thread-safe.
namespace dannan::agree {

class DANNAN_API MemoryStore final : public AcceptorStore {
 public:
  struct Codec {
    // The owner's summary of a value, at most max_summary bytes; a longer one refuses the keep.
    // Empty: the value's SHA-256.
    std::function<Bytes(const Bytes& value)> summary;
    // `value` with `delta` applied, or nothing if this delta cannot be applied to it (asked for
    // whole). Empty: every delta is asked for whole.
    std::function<std::optional<Bytes>(const Bytes& value, const Bytes& delta)> apply;
    // The summary and length of apply(value, delta), for any value with this `summary` and `length`, worked
    // out without the value; or nothing: it cannot tell without the value (0.16.0). Empty: never asked.
    // Nothing never means that the delta does not apply. Asked only for a delta whose base is held, never for
    // a whole value; a name never held is asked as the empty summary and length 0. It is what lets a store
    // keep a delta without reading the value (AcceptorStore::keep()), so it must refuse every delta apply
    // would, and it needs a `summary` that is a function of the value alone and that a delta advances: with
    // the default summary every store that takes this Codec refuses it at construction (std::invalid_argument),
    // MemoryStore here and a store with a constructor of its own by its own check. Where the hosted
    // system also changes values outside agreement, that summary is the only check that a delta's base is the
    // value held, and its strength is the codec owner's to argue.
    std::function<std::optional<std::pair<Bytes, uint64_t>>(const Bytes& summary, uint64_t length, const Bytes& delta)> chain;
  };

  // `ready`: whether it may vote at once, true only when nothing was held before. `log` and `space`: where a
  // fault of the codec's chain is said, and the name it is said under (0.16.0); with no logger it is only counted.
  MemoryStore(boost::asio::any_io_executor executor, bool ready, Codec codec = {}, std::optional<status::ScopedLogger> log = std::nullopt,
              std::string space = {});

  void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) override;
  // The prefix's range of the names alone, no value but an intent copied (0.16.0).
  void load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) override;
  // The page alone, from its ordered map (0.16.0).
  void load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) override;
  void keep(Slot slot, const Held& held, std::function<void(Kept)> done) override;
  // The range asked for, nothing else of the value copied (0.16.0).
  void value(Slot slot, const Name& name, const Ballot& ballot, const std::optional<Bytes>& since, uint64_t offset, uint64_t length,
             std::function<void(std::optional<Fetched>)> done) override;
  bool ready() const override { return _ready.load(); }
  // Kept with the record, as the promises are.
  bool keeps_stamp_floor() const override { return true; }
  void records(std::function<void(std::vector<std::pair<Slot, SlotState>>)> done) override;

  // Caught up: it may vote from now on.
  void set_ready() { _ready.store(true); }
  // Agreement::recover() caught every slot up: ready, as set_ready().
  void caught_up() override { set_ready(); }

  // keep(), answered at once rather than posted (0.16.0, for a durable store over this one).
  Kept keep_now(Slot slot, const Held& held);
  // load() with values, answered at once rather than posted (0.16.0).
  Held held_now(Slot slot, std::span<const Name> names, bool every) const;
  // Puts back what `held` says, as a durable store reads it from disk (0.16.0): the slot's record, the space's floor, and each
  // name's state as given, a default state erasing it. No codec is asked: every state is whole.
  void restore(Slot slot, const Held& held);
  // Every slot held, each as held_now() of every name gives it (0.16.0).
  std::vector<std::pair<Slot, Held>> image() const;

  // How many times the codec's chain was found wrong (0.16.0), for tests and Status.
  uint64_t chain_faults() const;
  // What this acceptor holds for `name`, for tests and Status.
  std::optional<AcceptorState> state(Slot slot, const Name& name) const;
  // How many names it holds state for, every slot together.
  size_t size() const;
  // The names `slot` holds a value for, with each one's state, in the order of the names' bytes:
  // from the first strictly past `after` when given (held or not), until `visit` returns false.
  // The store's lock is held across the walk, so `visit` must not call into the store. The order
  // is stable while nothing is kept, so a caller pages by the last name it was given (0.10.1,
  // Mimir's: filling a view of the keyspace). Not the names a node that lost its state must catch
  // up: one holding only a promise, or a tombstone, is left out here, and so is one accepted under
  // an older set than serves the slot. load() with `every` gives those.
  void each_held(Slot slot, const std::optional<Name>& after, const std::function<bool(const Name&, const AcceptorState&)>& visit) const;

 private:
  struct SlotHeld {
    SlotState record;
    // Keyed by the name's bytes as a string.
    std::map<std::string, AcceptorState> names;
  };

  static std::string key_of(std::span<const uint8_t> name) { return {reinterpret_cast<const char*>(name.data()), name.size()}; }
  Bytes summary_of(const Bytes& value) const;
  // What `held` keeps for each name, or nothing with the reason: need_whole's indices, or none
  // for a refusal of the whole keep.
  // `chain_faults`: how many of its deltas the codec's chain answered wrongly for.
  std::optional<std::vector<AcceptorState>> prepared(Slot slot, const Held& held, Kept& refusal, uint64_t& chain_faults) const DANNAN_REQUIRES(_mutex);

  boost::asio::any_io_executor _executor;
  std::atomic<bool> _ready;
  const Codec _codec;
  const std::optional<status::ScopedLogger> _log;
  const std::string _space;
  mutable contract::Mutex _mutex;
  uint64_t _chain_faults DANNAN_GUARDED_BY(_mutex) = 0;
  std::map<Slot, SlotHeld> _slots DANNAN_GUARDED_BY(_mutex);
  Ballot _floor DANNAN_GUARDED_BY(_mutex);
};

}  // namespace dannan::agree
