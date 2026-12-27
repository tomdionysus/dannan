//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/dannan_routes.h"

#include <algorithm>
#include <string>
#include <utility>

namespace dannan::admin {

namespace {

json::value text_or_null(const std::optional<std::string>& text) { return text ? json::value(json::string(*text)) : json::value(nullptr); }
json::value number_or_null(const std::optional<int64_t>& number) { return number ? json::value(*number) : json::value(nullptr); }
FieldValue field_of(const std::optional<std::string>& text) { return text ? FieldValue(*text) : FieldValue(); }
FieldValue field_of(const std::optional<int64_t>& number) { return number ? FieldValue(*number) : FieldValue(); }

}  // namespace

ListSpec<DannanMember> members_spec() {
  using Field = ListSpec<DannanMember>::Field;
  return ListSpec<DannanMember>(
      {
          Field{ListField("id", FieldKind::string, {}, true), [](const DannanMember& m) { return FieldValue(m.id); }},
          Field{ListField("failure_domain", FieldKind::string, {}, true), [](const DannanMember& m) { return field_of(m.failure_domain); }},
          Field{ListField("incarnation"), [](const DannanMember& m) { return field_of(m.incarnation); }},
          Field{ListField("path_class", FieldKind::enumeration, {"public", "punchable", "relay_only"}),
                [](const DannanMember& m) { return field_of(m.path_class); }},
          Field{ListField("vote", FieldKind::enumeration, {"voting", "leaving", "stood_down"}), [](const DannanMember& m) { return FieldValue(m.vote); }},
          Field{ListField("reachable", FieldKind::boolean), [](const DannanMember& m) { return FieldValue(m.reachable); }},
          Field{ListField("state", FieldKind::enumeration, {"silent", "draining", "departed", "present"}),
                [](const DannanMember& m) { return FieldValue(m.state); }},
          Field{ListField("absent_for_ms", FieldKind::number), [](const DannanMember& m) { return field_of(m.absent_for_ms); }},
      },
      [](const DannanMember& m) { return m.id; },
      [](const DannanMember& m) {
        json::value capabilities = nullptr;
        if (m.capabilities) {
          json::array names;
          for (const auto& name : *m.capabilities) names.push_back(json::string(name));
          capabilities = std::move(names);
        }
        return json::value(json::object{{"id", m.id},
                                        {"failure_domain", text_or_null(m.failure_domain)},
                                        {"capabilities", std::move(capabilities)},
                                        {"incarnation", text_or_null(m.incarnation)},
                                        {"path_class", text_or_null(m.path_class)},
                                        {"vote", m.vote},
                                        {"reachable", m.reachable},
                                        {"state", m.state},
                                        {"absent_for_ms", number_or_null(m.absent_for_ms)}});
      },
      "state,id");
}

ListSpec<DannanPeer> peers_spec() {
  using Field = ListSpec<DannanPeer>::Field;
  const std::vector<std::string> purposes{"ordinary", "punched", "relayed"};
  return ListSpec<DannanPeer>(
      {
          Field{ListField("id", FieldKind::string, {}, true), [](const DannanPeer& p) { return FieldValue(p.id); }},
          Field{ListField("direct", FieldKind::boolean), [](const DannanPeer& p) { return FieldValue(p.direct); }},
          Field{ListField("inbound_capable", FieldKind::boolean), [](const DannanPeer& p) { return FieldValue(p.inbound_capable); }},
          Field{ListField("control", FieldKind::enumeration, purposes), [](const DannanPeer& p) { return field_of(p.control); }},
          Field{ListField("data", FieldKind::enumeration, purposes), [](const DannanPeer& p) { return field_of(p.data); }},
          Field{ListField("rtt_ms", FieldKind::number), [](const DannanPeer& p) { return field_of(p.rtt_ms); }},
      },
      [](const DannanPeer& p) { return p.id; },
      [](const DannanPeer& p) {
        return json::value(json::object{{"id", p.id},
                                        {"direct", p.direct},
                                        {"inbound_capable", p.inbound_capable},
                                        {"lanes", json::object{{"control", text_or_null(p.control)}, {"data", text_or_null(p.data)}}},
                                        {"rtt_ms", number_or_null(p.rtt_ms)}});
      });
}

namespace {

std::vector<std::string> capability_names(uint32_t capabilities) {
  std::vector<std::string> out;
  for (uint32_t bit = 0; bit < 32; ++bit) {
    if (!(capabilities & (1U << bit))) continue;
    if (1U << bit == membership::capability_inbound)
      out.emplace_back("inbound");
    else if (1U << bit == membership::capability_relay)
      out.emplace_back("relay");
    else
      out.push_back("bit:" + std::to_string(bit));
  }
  return out;
}

const char* vote_name(membership::Vote vote) {
  switch (vote) {
    case membership::Vote::leaving:
      return "leaving";
    case membership::Vote::stood_down:
      return "stood_down";
    case membership::Vote::voting:
      break;
  }
  return "voting";
}

const char* reading_name(membership::Reading reading) {
  switch (reading) {
    case membership::Reading::whole:
      return "whole";
    case membership::Reading::majority:
      return "majority";
    case membership::Reading::leaving:
      return "leaving";
    case membership::Reading::minority:
      break;
  }
  return "minority";
}

json::array id_texts(const std::vector<identity::NodeId>& ids) {
  json::array out;
  for (const auto& node : ids) out.push_back(json::string(identity::to_string(node)));
  return out;
}

std::optional<std::string> lane_of(const Nodes& nodes, const identity::NodeId& node, net::Lane lane) {
  const auto purpose = nodes.path(node, lane);
  return purpose ? std::optional<std::string>(net::purpose_name(*purpose)) : std::nullopt;
}

// Api::counts() as JSON. The Api outlives its routes.
json::object bounds_of(const Api& api) {
  json::array routes;
  for (const auto& route : api.counts())
    routes.push_back(json::object{{"method", std::string(boost::beast::http::to_string(route.method))},
                                  {"pattern", route.pattern},
                                  {"stream_overflows", route.stream_overflows},
                                  {"events_refused", route.events_refused},
                                  {"bodies_timed_out", route.bodies_timed_out},
                                  {"answers_cut", route.answers_cut}});
  return json::object{{"routes", std::move(routes)}};
}

}  // namespace

DannanRoutes::DannanRoutes(Api& api, const Nodes& nodes, const contract::HlcClock& hlc, const contract::TimeSource& time, const contract::WallClock& wall,
                           Votes votes, std::chrono::milliseconds clock_offset_bound, const sched::Shares& shares, Memory memory)
    : _nodes(nodes),
      _hlc(hlc),
      _time(time),
      _wall(wall),
      _votes(std::move(votes)),
      _clock_offset_bound(clock_offset_bound),
      _shares(shares),
      _memory(std::move(memory)),
      _members_spec(members_spec()),
      _peers_spec(peers_spec()),
      _members_source(_members_spec, [this] { return members(); }),
      _peers_source(_peers_spec, [this] { return peers(); }) {
  const auto read = api.service() + ":read";
  RouteOptions members;
  members.summary = "the agreed roster: each member's vote, state and record, a list";
  add_list(api, "/api/v1/dannan/members", read, _members_spec, _members_source, std::move(members));
  RouteOptions peers;
  peers.summary = "how this node reaches each peer it knows, a list";
  peers.list = _peers_spec.schema();
  api.add(
      http::Verb::get, "/api/v1/dannan/peers", read,
      [this](std::shared_ptr<Call> call) {
        std::string why;
        auto query = list_query(_peers_spec.schema(), call->exchange()->query(), call->paging(), &why);
        if (!query) {
          call->refuse(Code::invalid(), why);
          return;
        }
        const auto own = membership::path_class_name(_nodes.self().path_class);
        read_page(_peers_spec, _peers_source, std::move(*query), call->executor(), [call, own](std::optional<json::object> page, std::string) {
          if (!page) {
            call->refuse(Code::unavailable(), "the peers could not be read");
            return;
          }
          json::object out{{"path_class", own}};
          out["items"] = std::move(page->at("items"));
          out["next"] = std::move(page->at("next"));
          call->respond(http::Status::ok, out);
        });
      },
      std::move(peers));
  api.add(http::Verb::get, "/api/v1/dannan/partition", read, [this](std::shared_ptr<Call> call) { call->respond(http::Status::ok, partition()); });
  api.add(http::Verb::get, "/api/v1/dannan/clock", read, [this](std::shared_ptr<Call> call) { call->respond(http::Status::ok, clock()); });
  RouteOptions held;
  held.summary = "what background work is kept: the shares and memory floors in force, and who asks for more";
  api.add(
      http::Verb::get, "/api/v1/dannan/shares", read, [this](std::shared_ptr<Call> call) { call->respond(http::Status::ok, this->shares()); }, std::move(held));
  RouteOptions bounds;
  bounds.summary = "what each admin route's bounds have ended since the node started";
  api.add(
      http::Verb::get, "/api/v1/dannan/bounds", read, [&api](std::shared_ptr<Call> call) { call->respond(http::Status::ok, bounds_of(api)); },
      std::move(bounds));
}

// State and reachability are the partition reading's, so a member's row and /partition never disagree.
std::vector<DannanMember> DannanRoutes::members() const {
  const auto votes = _votes();
  const auto reading = _nodes.partition();
  const auto snapshot = _nodes.snapshot();
  const auto now = _time.now();
  const auto in = [](const std::vector<identity::NodeId>& ids, const identity::NodeId& node) { return std::find(ids.begin(), ids.end(), node) != ids.end(); };
  std::vector<DannanMember> out;
  out.reserve(votes.size());
  for (const auto& [node, vote] : votes) {
    DannanMember member;
    member.id = identity::to_string(node);
    member.vote = vote_name(vote);
    if (in(reading.unreachable, node))
      member.state = "silent";
    else if (in(reading.departed, node))
      member.state = "departed";
    else if (in(reading.draining, node))
      member.state = "draining";
    else
      member.state = "present";
    member.reachable = member.state == "present" || member.state == "draining";
    const auto record = std::find_if(snapshot.all.begin(), snapshot.all.end(), [&](const membership::NodeRecord& r) { return r.id == node; });
    if (record != snapshot.all.end()) {
      if (!record->failure_domain.empty()) member.failure_domain = record->failure_domain;
      member.capabilities = capability_names(record->capabilities);
      member.incarnation = identity::to_string(record->incarnation);
      member.path_class = membership::path_class_name(record->path_class);
    }
    if (!member.reachable)
      if (const auto since = _nodes.absent_since(node)) member.absent_for_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - *since).count();
    out.push_back(std::move(member));
  }
  return out;
}

std::vector<DannanPeer> DannanRoutes::peers() const {
  const auto self = _nodes.self().id;
  std::vector<DannanPeer> out;
  for (const auto& record : _nodes.roster()) {
    if (record.id == self) continue;
    DannanPeer peer;
    peer.id = identity::to_string(record.id);
    peer.direct = _nodes.directly_reachable(record.id);
    peer.inbound_capable = _nodes.inbound_capable(record.id);
    peer.control = lane_of(_nodes, record.id, net::Lane::control);
    peer.data = lane_of(_nodes, record.id, net::Lane::data);
    if (const auto rtt = _nodes.latency(record.id)) peer.rtt_ms = rtt->count();
    out.push_back(std::move(peer));
  }
  return out;
}

json::object DannanRoutes::partition() const {
  const auto reading = _nodes.partition();
  return json::object{{"reading", reading_name(reading.reading)},
                      {"majority", reading.majority},
                      {"members", static_cast<uint64_t>(reading.members)},
                      {"voting", static_cast<uint64_t>(reading.voting)},
                      {"reachable", static_cast<uint64_t>(reading.reachable)},
                      {"unreachable", id_texts(reading.unreachable)},
                      {"departed", id_texts(reading.departed)},
                      {"draining", id_texts(reading.draining)},
                      {"read_unix_ms", reading.unix_ms}};
}

// Reads only: issuing() and stats() never issue a stamp.
json::object DannanRoutes::clock() const {
  const bool issuing = _hlc.issuing();
  const bool out_of_bounds = _hlc.out_of_bounds();
  const auto self = _nodes.self().id;
  json::array offsets;
  for (const auto& [node, _] : _votes()) {
    if (node == self) continue;
    if (const auto sample = _nodes.clock_sample(node))
      offsets.push_back(json::object{{"id", identity::to_string(node)},
                                     {"offset_ms", static_cast<int64_t>(sample->offset.count())},
                                     {"age_ms", static_cast<int64_t>(sample->age.count())}});
  }
  const auto stats = _hlc.stats();
  json::value why = nullptr;
  if (!issuing) why = json::string(out_of_bounds ? "out_of_bounds" : "ahead");
  return json::object{{"issuing", issuing},
                      {"out_of_bounds", out_of_bounds},
                      {"why", std::move(why)},
                      {"wall_unix_ms", _wall.unix_ms()},
                      {"offset_bound_ms", static_cast<int64_t>(_clock_offset_bound.count())},
                      {"max_ahead_ms", static_cast<int64_t>(_hlc.max_ahead().count())},
                      {"offsets", std::move(offsets)},
                      {"not_merged", stats.not_merged},
                      {"overflows", stats.overflows},
                      {"raises_off_loop", stats.raises_off_loop}};
}

// What is in force, not what is configured: a floor lowered for foreground's largest message shows here as it is.
json::object DannanRoutes::shares() const {
  const auto now = _shares.now();
  const auto memory = _memory();
  const auto of = [&](sched::WorkClass work, uint64_t floor) {
    const auto at = static_cast<size_t>(work);
    return json::object{{"thousandths", now.of(work)}, {"floor_bytes", floor}, {"admissions", memory.admissions[at]}, {"waits", memory.waits[at]}};
  };
  json::array demands;
  for (const auto& asked : _shares.asked())
    demands.push_back(
        json::object{{"name", asked.name}, {"class", asked.work == sched::WorkClass::loader ? "loader" : "speculative"}, {"thousandths", asked.thousandths}});
  return json::object{{"loader", of(sched::WorkClass::loader, memory.loader_floor_bytes)},
                      {"speculative", of(sched::WorkClass::speculative, memory.speculative_floor_bytes)},
                      {"demands", std::move(demands)},
                      {"memory", json::object{{"capacity_bytes", memory.capacity_bytes},
                                              {"used_bytes", memory.used_bytes},
                                              {"peak_used_bytes", memory.peak_used_bytes},
                                              {"reclaimable_bytes", memory.reclaimable_bytes}}}};
}

}  // namespace dannan::admin
