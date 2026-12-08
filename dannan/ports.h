//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Everything outside the process, as one struct a program's root builds and hands to Node and to
/// any component that needs it (the IoC rule; TODO/2026-12-06-crypto-ports.md). No member has a
/// default: the root names every adapter, and a test names every fake. The root owns them and
/// keeps them alive past everything it hands them to.
///
/// 0.15.0: the network port (with http::Requester) and the io-context runner join it with the
/// IoC step's network work; until then a component that speaks HTTP takes a Requester itself.

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/suite.h"
#include "dannan/status/log.h"
#include "dannan/storage/file_system.h"

namespace dannan {

struct Ports {
  const contract::TimeSource& time;
  const contract::WallClock& wall;
  const config::Environment& environment;
  storage::FileSystem& files;
  status::LogSink& log;
  const crypto::Suite& crypto;
};

}  // namespace dannan
