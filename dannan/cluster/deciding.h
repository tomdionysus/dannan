//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The deciding half: the one rule by which a group of members decides, for the list and for every set.

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <span>

#include "dannan/identity/node_id.h"

namespace dannan::cluster {

/// Whether the members of `group` that `answered` says yes to may decide for it: more than half the
/// group, or, in a group of even size, exactly half with the group's first member among them. Any two
/// parts of one group that may decide share a member. An empty group decides nothing.
///
/// `group` is in the one order every member knows it in, each named once: the list's order. It says
/// "may decide" only; how many nodes hold a result is a count apart, told as such.
template <typename Answered>
  requires std::predicate<Answered&, const identity::NodeId&>
constexpr bool may_decide(std::span<const identity::NodeId> group, Answered answered) {
  if (group.empty()) return false;
  const auto count = static_cast<size_t>(std::count_if(group.begin(), group.end(), std::ref(answered)));
  return count * 2 > group.size() || (count * 2 == group.size() && answered(group.front()));
}

/// Whether every part of `group` that may decide has a member `with` says yes to. Such a part is what
/// is needed to learn all that was decided, and what is enough, refusing, to end an attempt.
template <typename With>
  requires std::predicate<With&, const identity::NodeId&>
constexpr bool may_block(std::span<const identity::NodeId> group, With with) {
  return !may_decide(group, [&with](const identity::NodeId& node) { return !with(node); });
}

}  // namespace dannan::cluster
