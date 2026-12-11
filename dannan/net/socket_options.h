//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <string>

#include "dannan/export.h"

namespace dannan::net {

// What every peer socket, dialled or accepted, is given (0.13.0, the audit: the caller's, these
// defaults as before). Keepalive at 60 s, then every 15 s, four probes, so a dead NAT mapping is
// noticed within two minutes; no Nagle; and BBR where the kernel offers it, so a bulk transfer
// keeps no standing queue for control frames to wait behind.
struct DANNAN_API PeerSocketOptions {
  // TCP_NODELAY.
  bool no_delay = true;
  // SO_KEEPALIVE, and its timings when on.
  bool keepalive = true;
  std::chrono::seconds keepalive_idle{60};
  std::chrono::seconds keepalive_interval{15};
  int keepalive_count = 4;
  // The congestion control asked for where the platform offers a choice; empty: the system's.
  std::string congestion_control = "bbr";
};

}  // namespace dannan::net
