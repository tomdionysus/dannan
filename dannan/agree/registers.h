//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A space's registers by name: change, read and forget a name without naming its slot or set.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "dannan/agree/agreement.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"

namespace dannan::agree {

/// One space's registers, over the node's Agreement (0.13.0, the register layer).
///
/// A name's slot is slot_of(name) over the cluster's table. Its set is found, not named: the
/// genesis set (version 0) until an acceptor's refusal names another, then that one, kept per slot,
/// and the call retried on it within its deadline. So a hosted system never handles a set: Lugh's
/// TOTP steps, Louhi's revisions. A space with its own slot scheme (Mimir's hash tags) calls
/// Agreement with its slot instead.
///
/// Only the slot's set may change its names (its acceptors refuse any other proposer: that is what
/// keeps a space founded onto some nodes theirs). A node outside the set learned from a refusal is
/// told so at once, with Outcome::serving; forwarding a change to a member is item 3's.
///
/// Every call takes a deadline, an executor and a `done` posted to it once, never inline; any thread
/// may call. The Agreement must outlive this.
///
/// @code
/// agree::Registers totp(context.agreement(), "lugh");
/// totp.change(name, [step](std::optional<agree::Bytes> current) {
///   agree::Changed out;
///   if (current && decode(*current) >= step) out.decline = true;  // a replay: wrong code
///   else out.values = {encode(step)};
///   return out;
/// }, 5s, executor, [](agree::Outcome out) {
///   if (out.declined) return wrong_code();
///   if (!out.committed) return unavailable();  // a minority side, the deadline, unknown: fail closed
///   accepted();
/// });
/// @endcode
class Registers {
 public:
  /// A change's function: the name's current value (none: absent) in, the new value out
  /// (`values` of one), or Changed::decline. It may run more than once (a retry on a newer set,
  /// contention), so it must be a pure function of `current`. It runs on the Agreement's executor,
  /// never the caller's, and must not wait.
  using Fn = std::function<Changed(std::optional<Bytes> current)>;

  /// `space`'s registers over `agreement`. Cheap; make one per space and keep it.
  /// @param time the time the deadlines are measured on (a retry has what is left of its call's).
  Registers(Agreement& agreement, std::string space, const contract::TimeSource* time = &contract::steady_time_source());

  /// Changes `name` by `fn` (Agreement::change), on the set that serves its slot.
  void change(Name name, Fn fn, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// A strict read of `name`: only what a majority holds; a minority side is refused.
  void read(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);
  /// Deletes `name` (Agreement::forget).
  void forget(Name name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done);

  /// Founds the space (Agreement::found) and moves every slot onto `set`, under one deadline, so
  /// only those nodes vote on its names: a space served by only some nodes (Lugh's, by Lugh nodes).
  /// Repeatable: a slot already on `set` is left. Committed when every slot is on it; otherwise
  /// `why` names the first slot that is not.
  void found_on(std::vector<identity::NodeId> set, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(Outcome)> done);

  /// The set this facade last learned serves `slot`: the genesis set until told otherwise.
  ReplicaSet serving(Slot slot) const;

  /// @cond PRIVATE
 private:
  struct Shared;
  struct FoundingOn;
  std::shared_ptr<Shared> _shared;
  /// @endcond
};

}  // namespace dannan::agree
