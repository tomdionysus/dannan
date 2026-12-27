//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// What Dannan answers for every service on it (0.16.0; TODO/2026-12-13-admin-kit-note.md; Tir Admin's
/// docs/admin-api.md, "What Dannan answers"): members, peers, partition, clock, shares and bounds under /api/v1/dannan/,
/// each read-only at `<service>:read`, the reading of the node that answered. /api/v1/dannan/agreement is
/// reserved and not served.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/lists.h"
#include "dannan/context.h"
#include "dannan/contract/hlc.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/membership/agreed_roster.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/sched/shares.h"

namespace dannan::admin {

/// A member of the agreed roster, as /api/v1/dannan/members carries it.
struct DANNAN_API DannanMember {
  std::string id;                                        ///< the node's id
  std::optional<std::string> failure_domain;             ///< from its record; none when not known or empty
  std::optional<std::vector<std::string>> capabilities;  ///< inbound, relay, bit:N; none when not known
  std::optional<std::string> incarnation;                ///< opaque; none when not known
  std::optional<std::string> path_class;                 ///< public, punchable or relay_only; none when not known
  std::string vote;                                      ///< voting, leaving or stood_down
  bool reachable = false;                                ///< heard of within dead_after, directly or by gossip
  std::string state;                                     ///< present, draining, departed or silent
  std::optional<int64_t> absent_for_ms;                  ///< none while reachable or never heard of
};

/// The list /api/v1/dannan/members serves: by state (silent, draining, departed, present) then id unless
/// sorted; id and failure_domain searched by q.
DANNAN_API ListSpec<DannanMember> members_spec();

/// How this node reaches a peer, as /api/v1/dannan/peers carries it.
struct DANNAN_API DannanPeer {
  std::string id;                      ///< the peer's id
  bool direct = false;                 ///< authenticated directly within dead_after
  bool inbound_capable = false;        ///< accepts inbound connections
  std::optional<std::string> control;  ///< the control lane: ordinary, punched or relayed; none without a route
  std::optional<std::string> data;     ///< the data lane, as control
  std::optional<int64_t> rtt_ms;       ///< the smoothed control round trip; none before one
};

/// The list /api/v1/dannan/peers serves: by id unless sorted; id searched by q.
DANNAN_API ListSpec<DannanPeer> peers_spec();

/// Dannan's routes. The constructor adds them to `api` at `<service>:read`, before the Api is installed.
/// `nodes` and `hlc` are the node's (Context::nodes(), Context::hlc()); `time` is its steady time
/// (Context::time().source()), which Nodes::absent_since() reads; `wall` its wall clock; `votes` the agreed
/// roster's votes (Node::votes()); `clock_offset_bound` the node's NodeConfig::clock_offset_bound; `shares` its
/// Context::shares() and `memory` its budget's figures (Context::budget().stats()). Every collaborator outlives
/// the routes.
class DANNAN_API DannanRoutes {
 public:
  /// Every member of the agreed roster with its vote.
  using Votes = std::function<std::map<identity::NodeId, membership::Vote>()>;
  /// The memory budget as it stands.
  using Memory = std::function<sched::RetainedMemoryStats()>;

  /// Adds the routes to `api`.
  DannanRoutes(Api& api, const Nodes& nodes, const contract::HlcClock& hlc, const contract::TimeSource& time, const contract::WallClock& wall, Votes votes,
               std::chrono::milliseconds clock_offset_bound, const sched::Shares& shares, Memory memory);

  /// The members, read now, in no order.
  std::vector<DannanMember> members() const;
  /// The peers this node knows, read now, in no order.
  std::vector<DannanPeer> peers() const;

 private:
  json::object partition() const;
  json::object clock() const;
  json::object shares() const;

  const Nodes& _nodes;
  const contract::HlcClock& _hlc;
  const contract::TimeSource& _time;
  const contract::WallClock& _wall;
  const Votes _votes;
  const std::chrono::milliseconds _clock_offset_bound;
  const sched::Shares& _shares;
  const Memory _memory;
  const ListSpec<DannanMember> _members_spec;
  const ListSpec<DannanPeer> _peers_spec;
  VectorSource<DannanMember> _members_source;
  VectorSource<DannanPeer> _peers_source;
};

}  // namespace dannan::admin
