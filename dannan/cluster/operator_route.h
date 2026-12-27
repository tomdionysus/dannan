//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The operator's route over HTTP. A GET is answered with a challenge (encode_operator_greeting) and a
/// POST of an ask (encode_operator_ask) with the desk's reply (encode_operator_reply). Every reply goes
/// out as 200, a refusal's too: what became of the act is inside the bytes the node signed, and the
/// status is not signed. The root serves it on the loopback address.

#include <cstdint>

#include "dannan/cluster/operator_desk.h"
#include "dannan/contract/completion.h"
#include "dannan/export.h"
#include "dannan/http/server.h"

namespace dannan::cluster {

inline constexpr const char* operator_path = "/dannan/operator/1";

struct OperatorRouteOptions {
  /// The most bytes an ask may be: past it, 413.
  uint64_t body_limit = 1024 * 1024;
};

/// Adds the route's two halves. The desk is one with the caller's: what is
/// registered with either is run through both. Its completions are posted to `executor`.
DANNAN_API void add_operator_route(http::Router& router, OperatorDesk desk, contract::Executor executor, OperatorRouteOptions options = {});

}  // namespace dannan::cluster
