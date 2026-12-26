//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/admin/common.h"

#include <stdexcept>
#include <utility>

namespace dannan::admin {

ListSpec<ClusterMember> cluster_spec() {
  using Field = ListSpec<ClusterMember>::Field;
  return ListSpec<ClusterMember>(
      {
          Field{ListField("id", FieldKind::string, {}, true), [](const ClusterMember& m) { return FieldValue(m.id); }},
          Field{ListField("address", FieldKind::string, {}, true), [](const ClusterMember& m) { return FieldValue(m.address); }},
          Field{ListField("state", FieldKind::enumeration, {"up", "joining", "leaving", "down"}, true),
                [](const ClusterMember& m) { return FieldValue(m.state); }},
          Field{ListField("version", FieldKind::string, {}, true), [](const ClusterMember& m) { return FieldValue(m.version); }},
      },
      [](const ClusterMember& m) { return m.id; },
      [](const ClusterMember& m) { return json::value(json::object{{"id", m.id}, {"address", m.address}, {"state", m.state}, {"version", m.version}}); });
}

Common::Common(CommonOptions options, Api& api, const contract::TimeSource& time, std::function<Readiness()> ready, std::function<std::vector<Check>()> checks,
               ListSource<ClusterMember>& cluster, const http::StaticSite* module)
    : _options(std::move(options)),
      _api(api),
      _time(time),
      _ready(std::move(ready)),
      _checks(std::move(checks)),
      _cluster(cluster),
      _module(module),
      _spec(cluster_spec()),
      _started(time.now()) {
  const auto& prefix = _options.module_prefix;
  if (!_module != prefix.empty()) throw std::invalid_argument("admin: a module needs a module_prefix to be served at, and a module_prefix a module");
  if (!prefix.empty() && (prefix.front() != '/' || prefix.back() != '/'))
    throw std::invalid_argument("admin: a module_prefix starts and ends with '/': " + prefix);

  // Every GET of the kit's own answers HEAD too (RFC 9110 9.3.2); a service's own routes only when they ask.
  RouteOptions head;
  head.head = true;
  // A probe asks at the listener's root, whatever the base.
  auto probe = head;
  probe.at_root = true;
  api.open(http::Verb::get, "/health", [](std::shared_ptr<Call> call) { call->respond(http::Status::ok, json::object{{"status", "ok"}}); }, probe);
  api.open(
      http::Verb::get, "/ready",
      [this](std::shared_ptr<Call> call) {
        const auto readiness = _ready();
        if (readiness.ready)
          call->respond(http::Status::ok, json::object{{"ready", true}, {"why", nullptr}});
        else
          call->respond(http::Status::service_unavailable, json::object{{"ready", false}, {"why", readiness.why}});
      },
      probe);
  // No-cache on the 404 too, so a service that gains a plugin is seen at the next look.
  api.open(
      http::Verb::get, "/.well-known/tir-admin.json",
      [this](std::shared_ptr<Call> call) {
        http::Headers headers;
        headers.set(boost::beast::http::field::cache_control, "no-cache");
        if (_options.manifest.empty())
          call->refuse(Code::not_found(), "this service has no admin plugin", std::move(headers));
        else
          call->respond(http::Status::ok, _options.manifest, std::move(headers));
      },
      head);

  const auto read = api.service() + ":read";
  api.add(
      http::Verb::get, "/api/v1/whoami", read,
      [](std::shared_ptr<Call> call) {
        const auto& principal = call->principal();
        json::array scopes;
        for (const auto& scope : principal.scopes) scopes.push_back(json::string(scope));
        call->respond(http::Status::ok, json::object{{"subject", principal.subject},
                                                     {"name", principal.name ? json::value(json::string(*principal.name)) : json::value(nullptr)},
                                                     {"scopes", std::move(scopes)}});
      },
      head);
  RouteOptions listed;
  listed.head = true;
  listed.summary = "the cluster's members, a list";
  listed.list = _spec.schema();
  api.add(http::Verb::get, "/api/v1/cluster", read, [this](std::shared_ptr<Call> call) { this->cluster(call); }, std::move(listed));
  api.add(
      http::Verb::get, "/api/v1/node", read,
      [this](std::shared_ptr<Call> call) {
        json::array found;
        for (const auto& check : _checks())
          found.push_back(
              json::object{{"name", check.name}, {"ok", check.ok}, {"detail", check.detail ? json::value(json::string(*check.detail)) : json::value(nullptr)}});
        const auto uptime = std::chrono::duration_cast<std::chrono::seconds>(_time.now() - _started).count();
        call->respond(
            http::Status::ok,
            json::object{{"id", _options.node_id}, {"version", _options.version}, {"uptime_s", static_cast<int64_t>(uptime)}, {"checks", std::move(found)}});
      },
      head);
}

void Common::cluster(const std::shared_ptr<Call>& call) const {
  std::string why;
  auto query = list_query(_spec.schema(), call->exchange()->query(), call->paging(), &why);
  if (!query) {
    call->refuse(Code::invalid(), why);
    return;
  }
  read_page(_spec, _cluster, std::move(*query), call->executor(), [this, call](std::optional<json::object> page, std::string) {
    if (!page) {
      call->refuse(Code::unavailable(), "the cluster's roster could not be read");
      return;
    }
    json::object out{{"id", _options.cluster_id}};
    out["items"] = std::move(page->at("items"));
    out["next"] = std::move(page->at("next"));
    call->respond(http::Status::ok, out);
  });
}

// The module is answered straight on the router, not as an Api route: StaticSite answers on its own
// exchange, and a Call's deadline would answer a second time. The kit's headers are added to each answer.
void Common::install(http::Router& router) const {
  if (!_module) return;
  const auto handler = [this](std::shared_ptr<http::Exchange> exchange) {
    const auto found = exchange->parameters().find("path");
    _module->answer(exchange, "/" + (found == exchange->parameters().end() ? std::string() : found->second), _api.kit_headers(*exchange));
  };
  const auto prefix = _api.base() + _options.module_prefix.substr(1);
  for (const auto verb : {http::Verb::get, http::Verb::head}) {
    router.add(verb, prefix, handler);
    router.add(verb, prefix + "{path...}", handler);
  }
}

}  // namespace dannan::admin
