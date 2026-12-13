//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/reach/connectivity.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <boost/asio/ip/address.hpp>
#include <cerrno>
#include <cstring>
#include <map>

namespace dannan::reach {
namespace {

// An address literal of either family (0.13.0, the audit: IPv4 only before).
bool ip_literal(const std::string& value) {
  in_addr v4{};
  in6_addr v6{};
  return ::inet_pton(AF_INET, value.c_str(), &v4) == 1 || ::inet_pton(AF_INET6, value.c_str(), &v6) == 1;
}

}  // namespace

bool tcp_self_probe(const net::Endpoint& endpoint, std::chrono::milliseconds timeout, std::string& error) {
  if (endpoint.host.empty() || !endpoint.port) {
    error = "advertised endpoint is incomplete";
    return false;
  }
  addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_UNSPEC;
  addrinfo* found = nullptr;
  const auto service = std::to_string(endpoint.port);
  if (const int resolved = ::getaddrinfo(endpoint.host.c_str(), service.c_str(), &hints, &found); resolved != 0) {
    error = std::string("resolve failed: ") + ::gai_strerror(resolved);
    return false;
  }
  std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> addresses(found, ::freeaddrinfo);
  const auto deadline = contract::Clock::now() + timeout;
  std::string last = "connection failed";
  for (auto* address = addresses.get(); address; address = address->ai_next) {
    if (contract::Clock::now() >= deadline) break;
    const int fd = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (fd < 0) {
      last = std::strerror(errno);
      continue;
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
      last = std::strerror(errno);
      ::close(fd);
      continue;
    }
    if (::connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
      ::close(fd);
      return true;
    }
    if (errno != EINPROGRESS) {
      last = std::strerror(errno);
      ::close(fd);
      continue;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - contract::Clock::now()).count();
    pollfd item{fd, POLLOUT, 0};
    int ready;
    do {
      ready = ::poll(&item, 1, static_cast<int>(std::max<int64_t>(1, left)));
    } while (ready < 0 && errno == EINTR);
    if (ready > 0) {
      int socket_error = 0;
      socklen_t length = sizeof(socket_error);
      if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) == 0 && socket_error == 0) {
        ::close(fd);
        return true;
      }
      last = socket_error ? std::strerror(socket_error) : "connect failed";
    } else {
      last = ready == 0 ? "timeout" : std::strerror(errno);
    }
    ::close(fd);
  }
  error = last;
  return false;
}

PublicConnectivity::PublicConnectivity(ConnectivityConfig config, identity::NodeId node, net::Endpoint configured, std::shared_ptr<Gateway> gateway,
                                       ExternalIpLookup lookup, SelfProbe probe, const contract::WallClock* wall, std::shared_ptr<status::LogSink> log,
                                       PeerView peers)
    : _config(config),
      _node(node),
      _configured(std::move(configured)),
      _gateway(std::move(gateway)),
      _peers(std::move(peers)),
      _lookup(std::move(lookup)),
      _probe(std::move(probe)),
      _wall(wall),
      _log(std::move(log), "connectivity") {
  contract::Lock lock(_mutex);
  _status.configured = _configured;
  _status.advertised = _configured;
  _status.upnp.enabled = _config.upnp.enabled;
  _status.upnp.support_built = _gateway != nullptr;
  _status.upnp.internal_port = _configured.port;
  _status.upnp.external_port = _config.upnp.external_port ? _config.upnp.external_port : _configured.port;
  _status.upnp.lease_seconds = _config.upnp.lease_seconds;
  _status.external_ip.enabled = _config.external_ip.enabled;
  _status.check_enabled = _config.check.enabled;
}

PublicConnectivity::~PublicConnectivity() {
  contract::Lock work(_work_mutex);
  remove_owned_locked();
}

PublicConnectivityStatus PublicConnectivity::status() const {
  contract::Lock lock(_mutex);
  return _status;
}

PublicConnectivityStatus PublicConnectivity::refresh(bool probe, bool force_probe) {
  contract::Lock work(_work_mutex);
  auto next = status();
  refresh_locked(next);
  if (probe) probe_locked(next, force_probe);
  contract::Lock lock(_mutex);
  _status = next;
  return next;
}

PublicConnectivityStatus PublicConnectivity::probe(bool force) {
  contract::Lock work(_work_mutex);
  auto next = status();
  probe_locked(next, force);
  contract::Lock lock(_mutex);
  _status = next;
  return next;
}

void PublicConnectivity::refresh_locked(PublicConnectivityStatus& status) {
  status.advertised = _configured;
  status.advertised_source = "configured";
  auto& upnp = status.upnp;
  upnp.gateway_found = upnp.mapping_active = upnp.mapping_created = upnp.mapping_owned = upnp.private_wan = false;
  upnp.lan_address.clear();
  upnp.external_address.clear();
  upnp.igd_status = 0;
  upnp.error.clear();
  upnp.error_code.clear();
  status.external_ip.attempted = false;
  status.external_ip.address.clear();
  status.external_ip.error.clear();
  status.external_ip.error_code.clear();
  status.external_ip.source.clear();
  status.external_ip.peers_asked = status.external_ip.peers_answered = 0;
  status.self_probe = "not_run";
  status.self_probe_error.clear();

  const uint16_t external_port = _config.upnp.external_port ? _config.upnp.external_port : _configured.port;
  if (_config.upnp.enabled && !_gateway) {
    upnp.error_code = "support_not_built";
    upnp.error = "UPnP support was not built";
  } else if (_config.upnp.enabled) {
    std::string discovery_error;
    if (const auto session = _gateway->discover(_config.upnp.discovery_timeout, discovery_error)) {
      upnp.gateway_found = true;
      upnp.igd_status = session->igd_status;
      upnp.lan_address = session->lan_address;
      upnp.external_address = session->wan_address;
      upnp.private_wan = session->private_wan;
      if (!session->usable) {
        upnp.error_code = "igd_not_connected";
        upnp.error = "UPnP IGD is not connected status=" + std::to_string(session->igd_status);
      } else {
        auto existing = _gateway->mapping(external_port);
        bool active = existing && existing->internal_port == _configured.port && existing->internal_client == upnp.lan_address;
        const auto description = _config.upnp.description.empty() ? "Dannan " + to_string(_node).substr(0, 12) : _config.upnp.description;
        // A mapping this node made to another of its addresses (a new DHCP lease), replaced if asked.
        if (existing && !active && _config.upnp.replace_own && existing->description == description && _gateway->remove(external_port) == 0) existing.reset();
        if (existing && !active) {
          upnp.error_code = "port_mapped_elsewhere";
          upnp.error = "UPnP external port " + std::to_string(external_port) + " is already mapped to " + existing->internal_client + ":" +
                       std::to_string(existing->internal_port);
        } else if (!active) {
          if (const auto failed = _gateway->add(external_port, _configured.port, upnp.lan_address, description, _config.upnp.lease_seconds); failed.empty()) {
            const auto made = _gateway->mapping(external_port);
            active = made && made->internal_port == _configured.port && made->internal_client == upnp.lan_address;
            if (active) {
              _owned = true;
              _owned_port = external_port;
              upnp.mapping_created = true;
            } else {
              upnp.error_code = "mapping_verification_failed";
              upnp.error = "UPnP AddPortMapping succeeded but mapping verification failed";
            }
          } else {
            upnp.error_code = "add_mapping_failed";
            upnp.error = "UPnP AddPortMapping failed: " + failed;
          }
        }
        upnp.mapping_active = active;
        upnp.mapping_owned = active && _owned;
        if (active && ip_literal(upnp.external_address)) {
          status.advertised = {upnp.external_address, external_port};
          status.advertised_source = "upnp";
        }
      }
    } else {
      upnp.error_code = "discovery_failed";
      upnp.error = discovery_error;
    }
  }

  const bool needs_lookup = _config.external_ip.enabled &&
                            (status.advertised_source == "configured" || upnp.private_wan || (upnp.mapping_active && !ip_literal(upnp.external_address)));
  std::string peers_agreeing;
  if (needs_lookup) {
    status.external_ip.attempted = true;
    // Each family asked apart, so both are known; the advertised one is IPv4 when found.
    std::vector<AddressFamily> families;
    if (_config.external_ip.family != AddressFamily::v6) families.push_back(AddressFamily::v4);
    if (_config.external_ip.family != AddressFamily::v4) families.push_back(AddressFamily::v6);
    // The peers first (0.16.0): what the direct public peers saw this node's fresh dials come from. The
    // lookup, a classical relaxation, runs only when no peer can say.
    bool look_up = true;
    if (_peers) {
      const auto sightings = _peers(_config.external_ip.timeout);
      if (!sightings) {
        look_up = false;
        status.external_ip.error_code = "peers_pending";
        status.external_ip.error = "the peers' view of this node's address is not known yet";
      } else {
        std::map<std::string, uint32_t> tally;
        status.external_ip.peers_asked = static_cast<uint32_t>(sightings->size());
        for (const auto& sighting : *sightings) {
          boost::system::error_code bad;
          const auto parsed = boost::asio::ip::make_address(sighting.address, bad);
          if (bad || (parsed.is_v4() ? _config.external_ip.family == AddressFamily::v6 : _config.external_ip.family == AddressFamily::v4)) continue;
          ++tally[parsed.to_string()];
          ++status.external_ip.peers_answered;
        }
        if (status.external_ip.peers_answered) {
          look_up = false;
          const auto most = std::max_element(tally.begin(), tally.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
          if (most->second * 2 > status.external_ip.peers_answered) {
            const bool v4 = boost::asio::ip::make_address(most->first).is_v4();
            (v4 ? status.external_ip.v4 : status.external_ip.v6) = ObservedAddress{most->first, _wall->unix_ms()};
            status.external_ip.address = most->first;
            status.external_ip.source = "peers";
            peers_agreeing = std::to_string(most->second);
          } else {
            status.external_ip.error_code = "peers_disagree";
            status.external_ip.error = "no address held by a majority of the peers that answered:";
            const char* separator = " ";
            for (const auto& [address, count] : tally) {
              status.external_ip.error += separator + address + " (" + std::to_string(count) + ")";
              separator = ", ";
            }
          }
        }
      }
    }
    if (look_up) status.external_ip.source = "lookup";
    for (const auto family : look_up ? families : std::vector<AddressFamily>{}) {
      auto& observed = family == AddressFamily::v4 ? status.external_ip.v4 : status.external_ip.v6;
      try {
        if (!_lookup) throw std::runtime_error("external IP lookup was not built");
        ++status.external_ip.lookups;
        auto found = _lookup(_config.external_ip.timeout, family);
        // An injected lookup may answer another family than it was asked: that answer is not this one.
        boost::system::error_code bad;
        const auto parsed = boost::asio::ip::make_address(found, bad);
        if (bad || parsed.is_v4() != (family == AddressFamily::v4))
          throw std::runtime_error("the external IP lookup answered " + found + " when asked for " + (family == AddressFamily::v4 ? "IPv4" : "IPv6"));
        observed = ObservedAddress{std::move(found), _wall->unix_ms()};
        if (status.external_ip.address.empty()) status.external_ip.address = observed->address;
      } catch (const std::exception& error) {
        // One family missing (a host with no IPv6 route) is not a failure while the other is found.
        status.external_ip.error_code = "lookup_failed";
        status.external_ip.error += (status.external_ip.error.empty() ? "" : "; ") + std::string(error.what());
      }
    }
    if (!status.external_ip.address.empty()) {
      if (look_up && families.size() > 1) {
        status.external_ip.error_code.clear();
        status.external_ip.error.clear();
      }
      status.advertised.host = status.external_ip.address;
      status.advertised.port = upnp.mapping_active ? external_port : _configured.port;
      const char* learned = look_up ? "external_ip" : "peers";
      status.advertised_source = upnp.mapping_active ? std::string("upnp+") + learned : std::string(learned);
    }
  }
  status.checked_unix_ms = _wall->unix_ms();
  if (_config.upnp.enabled) {
    if (upnp.mapping_active) {
      _log.info("UPnP port mapping active gateway_external=" + upnp.external_address + ":" + std::to_string(external_port) + " internal=" + upnp.lan_address +
                ":" + std::to_string(_configured.port) + " lease_s=" + std::to_string(_config.upnp.lease_seconds));
      if (upnp.private_wan) _log.warn("UPnP gateway WAN address is private address=" + upnp.external_address + " probable_cgnat=true");
    } else if (!upnp.error.empty()) {
      _log.warn(upnp.error);
    }
  }
  if (status.external_ip.attempted) {
    if (!status.external_ip.address.empty())
      _log.info("external IP discovered source=" + status.external_ip.source + " address=" + status.external_ip.address +
                (peers_agreeing.empty() ? "" : " peers_agreeing=" + peers_agreeing + " peers_answered=" + std::to_string(status.external_ip.peers_answered)));
    else if (status.external_ip.error_code == "peers_pending")
      _log.debug(status.external_ip.error);
    else if (!status.external_ip.error.empty())
      _log.warn(status.external_ip.error);
  }
}

void PublicConnectivity::probe_locked(PublicConnectivityStatus& status, bool force) {
  status.self_probe_error.clear();
  if (!_config.check.enabled && !force) {
    status.self_probe = "disabled";
  } else if (!_probe) {
    status.self_probe = "unreachable";
    status.self_probe_error = "self probe was not built";
  } else {
    std::string error;
    if (_probe(status.advertised, _config.check.timeout, error)) {
      status.self_probe = "reachable";
      _log.info("connectivity self probe reachable endpoint=" + status.advertised.host + ":" + std::to_string(status.advertised.port) +
                " external_verification=unknown");
    } else {
      status.self_probe = "unreachable";
      status.self_probe_error = error;
      _log.warn("connectivity self probe failed endpoint=" + status.advertised.host + ":" + std::to_string(status.advertised.port) +
                " external_reachability=unknown reason=\"" + error + "\" (NAT loopback may be unavailable)");
    }
  }
  status.checked_unix_ms = _wall->unix_ms();
}

void PublicConnectivity::remove_owned_locked() noexcept {
  if (!_owned || !_owned_port || !_gateway) return;
  try {
    std::string error;
    const auto session = _gateway->discover(_config.upnp.discovery_timeout, error);
    // Still ours: the next attempt may find the gateway.
    if (!session) return;
    const auto existing = _gateway->mapping(_owned_port);
    // Only the mapping this node made: one changed since is not ours.
    if (existing && existing->internal_port == _configured.port && existing->internal_client == session->lan_address) {
      const auto code = _gateway->remove(_owned_port);
      if (code == 0)
        _log.debug("UPnP port mapping removed external_port=" + std::to_string(_owned_port));
      else
        _log.debug("UPnP port mapping removal failed code=" + std::to_string(code));
    } else {
      _log.debug("UPnP owned mapping no longer matches; leaving external_port=" + std::to_string(_owned_port));
    }
  } catch (...) {
  }
  _owned = false;
  _owned_port = 0;
}

}  // namespace dannan::reach
