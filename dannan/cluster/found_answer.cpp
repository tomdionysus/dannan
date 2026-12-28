//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/found_answer.h"

#include <utility>

namespace dannan::cluster {

namespace {

MemberCause cause_of(Came came) {
  switch (came) {
    case Came::founded:
      return MemberCause::founded;
    case Came::joined:
      return MemberCause::joined;
    case Came::former:
      return MemberCause::joined_as_former;
  }
  return MemberCause::joined;
}

}  // namespace

Found already_founded(const ChainView& view, const NodeId& self) {
  Found found;
  found.result = FoundResult::already_founded;
  found.founding = view.list.founding;
  const Member* const listed = view.list.find(self);
  found.cause = listed == nullptr ? MemberCause::joined : cause_of(listed->came);
  return found;
}

contract::Outcome<Found> refused_found(Reason reason, std::string names, std::string message) {
  Found found;
  found.result = FoundResult::refused;
  found.refusal = {.reason = reason, .names = std::move(names), .time_left = {}};
  return contract::Outcome<Found>::failure(fault_of(reason), std::move(message), std::move(found));
}

contract::Outcome<Found> not_known_found(std::string message) {
  Found found;
  found.result = FoundResult::not_known;
  return contract::Outcome<Found>::failure(contract::Fault::timed_out, std::move(message), std::move(found));
}

}  // namespace dannan::cluster
