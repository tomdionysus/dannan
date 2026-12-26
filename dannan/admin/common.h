//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The routes every Tir service answers alike (0.16.0; TODO/2026-12-13-admin-kit-note.md, the fixed routes;
/// Tir Admin's docs/admin-api.md, "Paths" and "What every service answers"): /health, /ready, the plugin's
/// manifest and module, whoami, cluster and node.

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/lists.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/http/static_site.h"
#include "dannan/json/json.h"

namespace dannan::admin {

/// Whether the service takes work: /ready's answer.
struct DANNAN_API Readiness {
  bool ready = true;  ///< takes work
  std::string why;    ///< a sentence when not ready; empty when ready
};

/// One of the host's checks, as /api/v1/node carries it.
struct DANNAN_API Check {
  std::string name;                   ///< what is checked ("store")
  bool ok = true;                     ///< whether it passed
  std::optional<std::string> detail;  ///< a sentence; none when there is nothing to say
};

/// A member of the service's cluster, as /api/v1/cluster carries it.
struct DANNAN_API ClusterMember {
  std::string id;       ///< the node's id
  std::string address;  ///< where it is reached
  std::string state;    ///< up, down, joining or leaving
  std::string version;  ///< the version it runs
};

/// The list /api/v1/cluster serves: fields id, address and version (text, searched by q) and state (in the
/// order up, joining, leaving, down), by id unless sorted. A host's ListSource of members reads with it.
DANNAN_API ListSpec<ClusterMember> cluster_spec();

/// What the fixed routes say of the service.
struct DANNAN_API CommonOptions {
  std::string cluster_id;     ///< /api/v1/cluster's id
  std::string node_id;        ///< /api/v1/node's id
  std::string version;        ///< /api/v1/node's version
  json::object manifest;      ///< /.well-known/tir-admin.json
  std::string module_prefix;  ///< where the module's files are served, under the base ("/admin/"); empty: no module
};

/// The fixed routes, under ApiOptions::base but for /health and /ready, which stay at the listener's root. The
/// constructor adds them to `api`, before the Api is installed: /health and /ready (open), the manifest (open, `Cache-Control: no-cache`), and whoami, cluster
/// and node at
/// `<service>:read`. install() puts the module's GET and HEAD routes on the router, answered by `module`
/// with the Api's headers (CORS, Vary); its cache fields are the site's (immutable under its
/// immutable_prefix). Every collaborator outlives the routes; `module` may be null when module_prefix is
/// empty.
class DANNAN_API Common {
 public:
  /// @throws std::invalid_argument for a module without a module_prefix or the reverse, or a module_prefix
  /// not starting and ending with '/'.
  Common(CommonOptions options, Api& api, const contract::TimeSource& time, std::function<Readiness()> ready, std::function<std::vector<Check>()> checks,
         ListSource<ClusterMember>& cluster, const http::StaticSite* module);

  /// Puts the module's routes on `router`. Once.
  void install(http::Router& router) const;

 private:
  void cluster(const std::shared_ptr<Call>& call) const;

  const CommonOptions _options;
  const Api& _api;
  const contract::TimeSource& _time;
  const std::function<Readiness()> _ready;
  const std::function<std::vector<Check>()> _checks;
  ListSource<ClusterMember>& _cluster;
  const http::StaticSite* const _module;
  const ListSpec<ClusterMember> _spec;
  const contract::TimePoint _started;
};

}  // namespace dannan::admin
