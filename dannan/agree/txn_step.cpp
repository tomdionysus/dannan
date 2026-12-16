//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/agree/txn_step.h"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/agree/wire.h"

namespace dannan::agree {
namespace {

using Values = std::span<const std::optional<Bytes>>;

Changed lay_record(const std::optional<Bytes>& held, uint64_t expiry_stamp) {
  TxnRecord pending;
  pending.expiry_stamp = expiry_stamp;
  Changed made;
  made.repeatable = true;
  made.decline = held && decode_record(*held).state != TxnState::pending;
  made.values = {held ? held : std::optional<Bytes>(encode_record(pending))};
  return made;
}

// An intent of its own is laid again as it is. The record is laid once: one laid by a try that was not heard may have
// had its floor raised by a reader, been aborted, cleared and forgotten, and a second would have no floor and could
// commit below that reader.
Changed lock(const TxnStep& step, TxnTold& told, const Attempt::Bases* bases, Values values) {
  Changed made;
  made.repeatable = true;
  told.theirs.reset();
  const auto count = values.size() - (step.with_record ? 1 : 0);
  // The record before the names: once it is decided, whoever has them now is no matter.
  if (step.with_record) {
    const bool missing = !values.back();
    if (missing ? step.record_seen || told.record_seen : decode_record(*values.back()).state != TxnState::pending) {
      made.decline = true;
      return made;
    }
    if (missing)
      made.repeatable = false;
    else
      told.record_seen = true;
  }
  for (size_t n = 0; n < count; ++n) {
    if (values[n]) {
      if (auto held = decode_intent(*values[n])) {
        if (held->id != step.id) {
          told.theirs = std::move(held);
          made.decline = true;
          return made;
        }
        made.values.push_back(values[n]);
        continue;
      }
    }
    made.values.push_back(encode_intent(Intent{step.id, step.record_slot, values[n], bases && n < bases->size() ? (*bases)[n] : std::nullopt}));
  }
  if (step.with_record) made.values.push_back(lay_record(values.back(), step.expiry_stamp).values[0]);
  return made;
}

// Decided already (by another that found it expired, or a retry of this), or cleared: as it stands. Its own lock laid
// it, so one that is missing has been decided.
Changed commit(const TxnStep& step, TxnTold& told, const std::optional<Bytes>& value) {
  Changed made;
  made.repeatable = true;
  told.raised.reset();
  const auto held = value ? std::optional(decode_record(*value)) : std::nullopt;
  if (!held || held->state != TxnState::pending) {
    made.values = {value};
    if (held) made.stamp = held->commit_stamp;
    return made;
  }
  if (step.exact && held->floor >= step.stamp) {
    told.raised = held->floor;
    made.decline = true;
    return made;
  }
  told.proposed = true;
  auto decided = step.decision;
  decided.floor = held->floor;
  decided.commit_stamp = step.exact ? step.stamp : std::max({step.stamp, held->floor + 1, step.after + 1});
  made.values = {encode_record(decided)};
  made.stamp = decided.commit_stamp;
  return made;
}

// A name that no longer holds the transaction's intent is left as it is.
Changed give_back(const TxnStep& step, Values values) {
  Changed made;
  made.repeatable = true;
  for (size_t n = 0; n < values.size(); ++n) {
    const auto held = own_intent(step.id, values[n]);
    if (!held)
      made.values.push_back(values[n]);
    else
      made.values.push_back(step.values ? step.values->at(n) : held->kept);
  }
  return made;
}

// A decided record stays as it is, and none is written where there is none, since a commit that finds no record is
// aborted already.
Changed abort(const TxnStep& step, const std::optional<Bytes>& value) {
  Changed made;
  made.repeatable = true;
  made.values = {value};
  if (!value) return made;
  const auto record = decode_record(*value);
  if (record.state != TxnState::pending || (step.now && record.expiry_stamp >= *step.now)) return made;
  TxnRecord aborted;
  aborted.state = TxnState::aborted;
  aborted.expiry_stamp = record.expiry_stamp;
  made.values = {encode_record(aborted)};
  return made;
}

Changed run(const TxnStep& step, TxnTold& told, const Attempt::Bases* bases, Values values) {
  switch (step.kind) {
    case TxnStep::Kind::read:
    case TxnStep::Kind::check:
      break;
    case TxnStep::Kind::lock:
      return lock(step, told, bases, values);
    case TxnStep::Kind::begin:
      return lay_record(values[0], step.expiry_stamp);
    case TxnStep::Kind::commit:
      return commit(step, told, values[0]);
    case TxnStep::Kind::give_back:
      return give_back(step, values);
    case TxnStep::Kind::abort:
      return abort(step, values[0]);
    case TxnStep::Kind::clear:
      return Changed{std::vector<std::optional<Bytes>>(values.size()), {}, {}, true};
  }
  Changed made;
  made.repeatable = true;
  made.values.assign(values.begin(), values.end());
  return made;
}

}  // namespace

bool repeats(const TxnStep& step) noexcept { return step.kind != TxnStep::Kind::lock || !step.with_record; }

std::optional<uint64_t> raise_of(const TxnStep& step) noexcept {
  if (step.kind == TxnStep::Kind::lock) return 0;
  if (step.kind == TxnStep::Kind::check) return step.stamp;
  // Raised to the commit's own stamp, which the change chooses.
  if (step.kind == TxnStep::Kind::commit && !step.guards.empty()) return 0;
  if (step.kind == TxnStep::Kind::give_back && step.values) return step.stamp;
  return std::nullopt;
}

std::string unusable(const TxnStep& step) {
  const bool check = step.kind == TxnStep::Kind::check;
  if (!step.guards.empty() && !check && step.kind != TxnStep::Kind::commit) return "a transaction's step that checks no guards has some";
  if (step.guards.size() > max_names) return "a transaction's step has more than " + std::to_string(max_names) + " guards";
  std::set<Name, NameBefore> guarded;
  for (const auto& guard : step.guards) {
    if (is_reserved(guard.name)) return "a transaction's step guards a register under the reserved prefix";
    if (!guarded.insert(guard.name).second) return "a transaction's step guards a register twice";
  }
  if (check) {
    if (step.guards.empty()) return "a transaction's check has no guards";
    return step.names.empty() ? std::string() : "a transaction's check names a register to change";
  }
  if (step.names.empty()) return "a transaction's step names no register";
  if (step.names.size() > max_names) return "a transaction's step names more than " + std::to_string(max_names) + " registers";
  const auto record = record_name(step.id);
  const bool of_record =
      step.kind == TxnStep::Kind::begin || step.kind == TxnStep::Kind::commit || step.kind == TxnStep::Kind::abort || step.kind == TxnStep::Kind::clear;
  if (of_record) return step.names.size() == 1 && step.names[0] == record ? std::string() : "a step of a transaction's record names another register";
  const bool with_record = step.kind == TxnStep::Kind::lock && step.with_record;
  if (with_record && step.names.back() != record) return "a lock that lays a transaction's record names another register for it";
  if (std::any_of(step.names.begin(), step.names.end() - (with_record ? 1 : 0), [](const Name& name) { return is_reserved(name); }))
    return "a transaction's step names a register under the reserved prefix";
  if (step.kind == TxnStep::Kind::give_back && step.values && step.values->size() != step.names.size())
    return "a transaction's step gives " + std::to_string(step.values->size()) + " values for " + std::to_string(step.names.size()) + " registers";
  return {};
}

Change change_of(TxnStep step, std::shared_ptr<TxnTold> told, std::shared_ptr<const Attempt::Bases> bases) {
  if (auto why = unusable(step); !why.empty()) throw std::invalid_argument(why);
  // Shared, as a Change is copied on its way and a commit's record is every new value.
  return [step = std::make_shared<const TxnStep>(std::move(step)), told = std::move(told), bases = std::move(bases)](Values values) {
    return run(*step, *told, bases.get(), values);
  };
}

std::optional<Intent> own_intent(const TxnId& id, const std::optional<Bytes>& value) {
  if (!value) return std::nullopt;
  try {
    auto held = decode_intent(*value);
    return held && held->id == id ? held : std::nullopt;
  } catch (const std::runtime_error&) {
    // A later build's, so not this one's: whoever wrote it resolves it.
    return std::nullopt;
  }
}

}  // namespace dannan::agree
