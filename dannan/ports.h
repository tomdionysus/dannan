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
/// The network is not among them: a component that speaks HTTP takes an http::Requester itself.

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/status/log.h"
#include "dannan/storage/file_system.h"

namespace dannan {

/// The ports to everything outside the process.
struct DANNAN_API Ports {
  /// Steady time, for deadlines and timers.
  const contract::TimeSource& time;
  /// The time of day.
  const contract::WallClock& wall;
  /// Environment variables.
  const config::Environment& environment;
  /// Files.
  storage::FileSystem& files;
  /// Where log lines go.
  status::LogSink& log;
  /// Cryptography and random bytes.
  const crypto::Suite& crypto;
  /// Steady time that counts the time the machine was suspended, for the lease on the list
  /// (contract::BootTimeSource).
  const contract::TimeSource& boot_time;
};

}  // namespace dannan
