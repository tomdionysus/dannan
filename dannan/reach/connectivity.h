//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/export.h"
#include "dannan/identity/node_id.h"
#include "dannan/net/client.h"
#include "dannan/reach/external_ip.h"
#include "dannan/status/log.h"

namespace dannan::reach {

struct DANNAN_API ConnectivityConfig {
  struct Upnp {
    bool enabled = false;
    // Zero: the same as the internal port.
    uint16_t external_port = 0;
    std::chrono::milliseconds discovery_timeout{2000};
    uint32_t lease_seconds = 0;
    // The mapping's description (0.13.0, the audit); empty: "Dannan " and the node id's first 12
    // characters.
    std::string description;
    // Whether a mapping of the external port this node made before (its description is this one's)
    // to another address of this host is replaced; false: it is left, and said to be elsewhere.
    bool replace_own = false;
  } upnp;
  struct ExternalIp {
    bool enabled = false;
    std::chrono::milliseconds timeout{3000};
    // Which family the built-in lookup asks over and takes (0.13.0: IPv4 only before).
    AddressFamily family = AddressFamily::any;
    // The service the built-in lookup asks (0.13.0, the audit); empty: icanhazip.com.
    std::string host;
    /// Refuses the built-in lookup's classical certificate (cluster.tls.relaxations.reach.external_ip.refuse,
    /// 0.15.0); false: taken, and WARNed at each lookup.
    bool refuse_classical = false;
    /// How long after its start a node that no capable peer can answer waits before it counts as
    /// lone and runs the lookup (cluster.external_ip.peer_wait_ms, 0.16.0): its peers may not have
    /// been heard from yet. Zero: at once.
    std::chrono::milliseconds peer_wait{10000};
  } external_ip;
  struct Check {
    bool enabled = false;
    std::chrono::milliseconds timeout{3000};
  } check;
};

// A NAT gateway's port mapping service (UPnP IGD), behind an interface so a
// node is tested against a fake. Implementations may wait on the network
// within the timeouts they are given; never called concurrently.
class DANNAN_API Gateway {
 public:
  struct Session {
    bool usable = false;  // connected
    std::string lan_address;
    std::string wan_address;
    int igd_status = 0;
    // The WAN address is private: probably carrier-grade NAT.
    bool private_wan = false;
  };
  struct Mapping {
    std::string internal_client;
    uint16_t internal_port = 0;
    // What it was made with (0.13.0): tells this node's own from another's.
    std::string description;
  };

  virtual ~Gateway() = default;
  virtual std::optional<Session> discover(std::chrono::milliseconds timeout, std::string& error) = 0;
  virtual std::optional<Mapping> mapping(uint16_t external_port) = 0;
  // The reason it failed; empty on success.
  virtual std::string add(uint16_t external_port, uint16_t internal_port, const std::string& internal_client, const std::string& description,
                          uint32_t lease_seconds) = 0;
  // 0 when it is gone; otherwise the gateway's UPnP error, or negative when
  // the gateway could not be asked.
  virtual int remove(uint16_t external_port) = 0;
};

// This node's address as the internet sees it over `family` (0.13.0: a family asked, so a node
// learns its IPv4 and IPv6 addresses apart); throws with the reason.
using ExternalIpLookup = std::function<std::string(std::chrono::milliseconds timeout, AddressFamily family)>;
// Whether a connection to `endpoint` completes within `timeout`; `error`
// says why not.
using SelfProbe = std::function<bool(const net::Endpoint& endpoint, std::chrono::milliseconds timeout, std::string& error)>;

// One peer's view of this node (0.16.0): the address its socket saw this node's fresh dial come from,
// as the post-quantum handshake's ack carries it (`net::Established::observed`); empty when the dial
// failed, with `error` saying why.
struct DANNAN_API PeerSighting {
  identity::NodeId peer;
  std::string address;
  std::string error;
};
// The peers' view of this node: one sighting per peer asked, those reached directly whose path class
// is public (a peer behind a NAT sees its own NAT's view). Empty: no capable peer, so the lookup
// may run. Nothing: not known yet (a node still joining), so neither is taken nor looked up.
using PeerView = std::function<std::optional<std::vector<PeerSighting>>(std::chrono::milliseconds timeout)>;

// A TCP connect to the endpoint, every resolved address in turn, within the
// timeout.
DANNAN_API bool tcp_self_probe(const net::Endpoint& endpoint, std::chrono::milliseconds timeout, std::string& error);

struct DANNAN_API UpnpStatus {
  bool enabled = false;
  bool support_built = false;
  bool gateway_found = false;
  bool mapping_active = false;
  bool mapping_created = false;
  bool mapping_owned = false;
  bool private_wan = false;
  std::string lan_address;
  std::string external_address;
  uint16_t internal_port = 0;
  uint16_t external_port = 0;
  uint32_t lease_seconds = 0;
  int igd_status = 0;
  // igd_not_connected, port_mapped_elsewhere, mapping_verification_failed,
  // add_mapping_failed, discovery_failed, support_not_built; `error` is the
  // English beside it.
  std::string error_code;
  std::string error;
};

// An address and when it was last seen.
struct DANNAN_API ObservedAddress {
  std::string address;
  uint64_t observed_unix_ms = 0;
};

struct DANNAN_API ExternalIpStatus {
  bool enabled = false;
  bool attempted = false;
  // The address advertised: IPv4 when one was found, else IPv6.
  std::string address;
  // Each family's address as last found, kept when a later lookup of that family fails (0.13.0,
  // Manannan's A and AAAA records): with ExternalIp::family any, both are asked for.
  std::optional<ObservedAddress> v4;
  std::optional<ObservedAddress> v6;
  // lookup_failed; peers_disagree (no address held by a majority of the peers that answered, so none
  // is taken); peers_pending (the peers' view is not known yet, so nothing was looked up).
  std::string error_code;
  std::string error;
  // Where `address` came from (0.16.0): peers, lookup, or empty.
  std::string source;
  // The last refresh's peers: asked, and answered with an address.
  uint32_t peers_asked = 0;
  uint32_t peers_answered = 0;
  // Lookups made since the start, one per family asked: the count that shows when the lookup's
  // relaxation can be refused (it stays at zero while every refresh had a capable peer).
  uint64_t lookups = 0;
};

struct DANNAN_API PublicConnectivityStatus {
  net::Endpoint configured;
  net::Endpoint advertised;
  // configured, upnp, peers, upnp+peers, external_ip, upnp+external_ip.
  std::string advertised_source = "configured";
  UpnpStatus upnp;
  ExternalIpStatus external_ip;
  bool check_enabled = false;
  // not_run, disabled, reachable, unreachable.
  std::string self_probe = "not_run";
  std::string self_probe_error;
  uint64_t checked_unix_ms = 0;
};

// What this node advertises and how it got there: a UPnP mapping it made,
// verified and owns (removed on exit), else the external address its peers
// see (a majority of them), else the one looked up when no peer can say,
// else the configured endpoint; and a self-probe of the result. One check
// at a time; status() never waits on one (the work lock is taken before the
// status lock, never inside it). A null gateway, lookup or probe is a
// feature not built.
class DANNAN_API PublicConnectivity {
 public:
  PublicConnectivity(ConnectivityConfig config, identity::NodeId node, net::Endpoint configured, std::shared_ptr<Gateway> gateway, ExternalIpLookup lookup,
                     SelfProbe probe, const contract::WallClock* wall, std::shared_ptr<status::LogSink> log, PeerView peers = {});
  ~PublicConnectivity();
  PublicConnectivity(const PublicConnectivity&) = delete;
  PublicConnectivity& operator=(const PublicConnectivity&) = delete;

  PublicConnectivityStatus refresh(bool probe, bool force_probe = false);
  PublicConnectivityStatus probe(bool force = false);
  PublicConnectivityStatus status() const;

 private:
  void refresh_locked(PublicConnectivityStatus& status) DANNAN_REQUIRES(_work_mutex);
  void probe_locked(PublicConnectivityStatus& status, bool force) DANNAN_REQUIRES(_work_mutex);
  void remove_owned_locked() noexcept DANNAN_REQUIRES(_work_mutex);

  const ConnectivityConfig _config;
  const identity::NodeId _node;
  const net::Endpoint _configured;
  const std::shared_ptr<Gateway> _gateway;
  const PeerView _peers;
  const ExternalIpLookup _lookup;
  const SelfProbe _probe;
  const contract::WallClock* const _wall;
  const status::ScopedLogger _log;
  mutable contract::IoMutex _work_mutex;
  mutable contract::Mutex _mutex;
  PublicConnectivityStatus _status DANNAN_GUARDED_BY(_mutex);
  bool _owned DANNAN_GUARDED_BY(_work_mutex) = false;
  uint16_t _owned_port DANNAN_GUARDED_BY(_work_mutex) = 0;
};

}  // namespace dannan::reach
