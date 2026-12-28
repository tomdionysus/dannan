//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/net/routes.h"

#include <stdexcept>

namespace dannan::net {
const char* lane_name(Lane lane) noexcept {
  switch (lane) {
    case Lane::control:
      return "control";
    case Lane::data:
      return "data";
    case Lane::probe:
      return "probe";
  }
  return "unknown";
}

RouteTable RouteTable::with_dannan_types(contract::NameTable::Number number) {
  RouteTable table{contract::NameTable(std::move(number))};
  using enum Lanes;
  using enum Frames;
  // ping rides both lanes, so a DATA lane's dead NAT mapping is noticed.
  table.add_core(message::ping, {"ping", both, control_only, false, true});
  table.add_core(message::members, {"members", control, control_only, false, true});
  // A session's own transport controls, on either lane.
  table.add_core(message::session_retire, {"session_retire", both, control_only, false});
  table.add_core(message::promote_read_ahead, {"promote_read_ahead", both, control_only, false});
  table.add_core(message::promote_foreground, {"promote_foreground", both, control_only, false});
  table.add_core(message::cancel_transfer, {"cancel_transfer", both, control_only, false});
  table.add_core(message::call_progress, {"call_progress", both, control_only, false});
  // Gossip: speculative work, or control.
  table.add_core(message::telemetry, {"telemetry", control, any, true});
  table.add_core(message::identity_resets, {"identity_resets", control, control_only, false});
  // Reachability (level 0): answered fast, never behind hosted work, since
  // a punch is timed and a relayed session is someone's only path.
  table.add_core(message::dial_request, {"dial_request", control, control_only, true});
  table.add_core(message::dial_back, {"dial_back", control, control_only, false});
  table.add_core(message::punch_request, {"punch_request", control, control_only, false, true});
  table.add_core(message::punch_go, {"punch_go", control, control_only, true, true});
  table.add_core(message::relay_open, {"relay_open", control, control_only, false, true});
  table.add_core(message::relay_offer, {"relay_offer", control, control_only, false, true});
  // A circuit's bytes travel in the class of the frame they carry, on the
  // lane the circuit is for, in order. Each is one piece of a byte stream, so
  // none may be refused by a queue: they are handled on the session, and
  // credit from the far end bounds what is on the way.
  table.add_core(message::relay_data, {"relay_data", both, any, true, false, false, std::nullopt, std::nullopt, true});
  table.add_core(message::relay_credit, {"relay_credit", both, control_only, true, false, false, std::nullopt, std::nullopt, true});
  table.add_core(message::relay_close, {"relay_close", both, control_only, true, false, false, std::nullopt, std::nullopt, true});
  // Channels: a publish in order per origin; a replay answered fast; bulk
  // on DATA, never in the control class.
  table.add_core(message::channel_publish, {"channel_publish", control, any, true, false, true});
  table.add_core(message::channel_replay, {"channel_replay", control, control_only, false, true});
  table.add_core(message::channel_bulk, {"channel_bulk", data, not_control, false});
  // The CA's revocations, gossiped as identity resets are.
  table.add_core(message::revocations, {"revocations", control, control_only, false});
  // Agreement: a client waits on each round, so it is control, answered ahead of hosted work, unless its reader named a read or a
  // catch-up as background work (0.16.0).
  table.add_core(message::agree_prepare, {"agree_prepare", control, any, false});
  table.add_core(message::agree_accept, {"agree_accept", control, any, false});
  table.add_core(message::agree_purge, {"agree_purge", control, control_only, false});
  table.add_core(message::agree_settle, {"agree_settle", control, control_only, false});
  // A change waits on it, and its pieces are bounded (agree::max_piece).
  table.add_core(message::agree_fetch, {"agree_fetch", control, any, false});
  // The register layer: a commit notice, answered at once and never waited on; and a page of a
  // slot's names for recovery and repair, bounded by its limit. A pass that brings a set's second half what it missed is background
  // work and begins with one, so it travels in any class.
  table.add_core(message::agree_notice, {"agree_notice", control, control_only, false});
  table.add_core(message::agree_names, {"agree_names", control, any, false});
  // A page of what is held under a prefix, for the prefix guard (0.16.0): bounded as a page of names is.
  table.add_core(message::agree_prefix, {"agree_prefix", control, control_only, false});
  // Values ahead of a slot's move, in batches its sender bounds.
  table.add_core(message::agree_seed, {"agree_seed", control, control_only, false});
  // Founding: rare, small, and waited on by the act.
  table.add_core(message::found_prepare, {"found_prepare", control, control_only, false});
  table.add_core(message::found_accept, {"found_accept", control, control_only, false});
  table.add_core(message::found_fetch, {"found_fetch", control, control_only, false});
  // A register operation forwarded to a member of its slot's set (0.16.0): a client waits on it, as on a round.
  table.add_core(message::agree_forward, {"agree_forward", control, control_only, false});
  // And a transaction's step, the same.
  table.add_core(message::agree_step, {"agree_step", control, control_only, false});
  // And a page of a slot's names, the same.
  table.add_core(message::agree_list, {"agree_list", control, control_only, false});
  // The list's chain: everything waits on it, and its records are sent in bounded parts.
  table.add_core(message::chain_step, {"chain_step", control, control_only, false});
  table.add_core(message::chain_question, {"chain_question", control, control_only, false});
  table.add_core(message::chain_join, {"chain_join", control, control_only, false});
  table.add_core(message::chain_silence, {"chain_silence", control, control_only, false});
  // A clock probe is timed: answered by the fast pool, never behind other control work.
  table.add_core(message::clock_probe, {"clock_probe", control, control_only, false, true});
  // Replies inherit their request's class.
  table.add_core(message::ok, {"ok", both, any, false});
  table.add_core(message::members_reply, {"members_reply", control, control_only, false});
  table.add_core(message::telemetry_reply, {"telemetry_reply", control, any, false});
  table.add_core(message::identity_resets_reply, {"identity_resets_reply", control, control_only, false});
  table.add_core(message::dial_back_reply, {"dial_back_reply", control, control_only, false});
  table.add_core(message::punch_reply, {"punch_reply", control, control_only, false});
  table.add_core(message::relay_open_reply, {"relay_open_reply", control, control_only, false});
  table.add_core(message::relay_offer_reply, {"relay_offer_reply", control, control_only, false});
  table.add_core(message::channel_replay_reply, {"channel_replay_reply", control, control_only, false});
  table.add_core(message::revocations_reply, {"revocations_reply", control, control_only, false});
  table.add_core(message::agree_prepare_reply, {"agree_prepare_reply", control, any, false});
  table.add_core(message::agree_accept_reply, {"agree_accept_reply", control, any, false});
  table.add_core(message::agree_purge_reply, {"agree_purge_reply", control, control_only, false});
  table.add_core(message::agree_settle_reply, {"agree_settle_reply", control, control_only, false});
  table.add_core(message::agree_fetch_reply, {"agree_fetch_reply", control, any, false});
  table.add_core(message::clock_probe_reply, {"clock_probe_reply", control, control_only, false});
  table.add_core(message::agree_names_reply, {"agree_names_reply", control, any, false});
  table.add_core(message::agree_seed_reply, {"agree_seed_reply", control, control_only, false});
  table.add_core(message::found_prepare_reply, {"found_prepare_reply", control, control_only, false});
  table.add_core(message::found_accept_reply, {"found_accept_reply", control, control_only, false});
  table.add_core(message::found_fetch_reply, {"found_fetch_reply", control, control_only, false});
  table.add_core(message::agree_forward_reply, {"agree_forward_reply", control, control_only, false});
  table.add_core(message::agree_step_reply, {"agree_step_reply", control, control_only, false});
  table.add_core(message::agree_list_reply, {"agree_list_reply", control, control_only, false});
  table.add_core(message::agree_prefix_reply, {"agree_prefix_reply", control, control_only, false});
  table.add_core(message::chain_step_reply, {"chain_step_reply", control, control_only, false});
  table.add_core(message::chain_question_reply, {"chain_question_reply", control, control_only, false});
  table.add_core(message::chain_join_reply, {"chain_join_reply", control, control_only, false});
  table.add_core(message::chain_silence_reply, {"chain_silence_reply", control, control_only, false});
  table.add_core(message::error, {"error", both, any, false});
  return table;
}

void RouteTable::add_core(MessageType type, Registration registration) { _types.emplace(type, std::move(registration)); }

void RouteTable::retire(const std::string& name) {
  const MessageType type{_names.add(name)};
  if (_types.contains(type)) throw std::invalid_argument("message type " + name + " is in use");
  _retired.insert(type);
}

MessageType RouteTable::add(Registration registration) {
  const auto& name = registration.name;
  const MessageType type{_names.add(name)};
  if (_retired.contains(type)) throw std::invalid_argument("message type " + name + " is retired");
  if (_types.contains(type)) throw std::invalid_argument("message type " + name + " is already registered");
  if (registration.on_session && (!registration.notification || registration.fast_control || registration.ordered))
    throw std::invalid_argument("message type " + name + ": only a plain notification may be handled on the session");
  _types.emplace(type, std::move(registration));
  return type;
}

const Registration* RouteTable::find(MessageType type) const noexcept {
  const auto found = _types.find(type);
  return found == _types.end() ? nullptr : &found->second;
}

bool RouteTable::allowed(MessageType type, Lane lane, sched::FrameType frame) const noexcept {
  if (lane == Lane::probe) return false;
  const auto* registration = find(type);
  if (!registration) return true;
  const auto lanes = registration->lanes;
  const auto frames = registration->frames;
  const bool lane_ok = lanes == Lanes::both || (lanes == Lanes::control && lane == Lane::control) || (lanes == Lanes::data && lane == Lane::data);
  if (!lane_ok) return false;
  switch (frames) {
    case Frames::control_only:
      return frame == sched::FrameType::control;
    case Frames::any:
      return true;
    case Frames::not_control:
      return frame != sched::FrameType::control;
  }
  return false;
}

bool RouteTable::is_core(MessageType type) const noexcept { return static_cast<uint64_t>(type) < contract::first_named_number; }

bool RouteTable::is_notification(MessageType type) const noexcept {
  const auto* registration = find(type);
  return registration && registration->notification;
}

bool RouteTable::is_fast_control(MessageType type) const noexcept {
  const auto* registration = find(type);
  return registration && registration->fast_control;
}

bool RouteTable::is_ordered(MessageType type) const noexcept {
  const auto* registration = find(type);
  return registration && registration->ordered;
}

bool RouteTable::is_on_session(MessageType type) const noexcept {
  const auto* registration = find(type);
  return registration && registration->on_session;
}

std::string RouteTable::name(MessageType type) const {
  const auto* registration = find(type);
  return registration ? registration->name : contract::number_text(static_cast<uint64_t>(type));
}

}  // namespace dannan::net
