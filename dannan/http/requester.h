//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The HTTP client port (0.15.0): one request, one answer, within a deadline. http::Client is the
/// real adapter; a test hands in a fake. TLS (its groups from the root's crypto::Suite) is the
/// adapter's configuration, not the caller's.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>

#include "dannan/contract/completion.h"
#include "dannan/http/client.h"

namespace dannan::http {

class Requester {
 public:
  virtual ~Requester() = default;
  /// As Client::send: `done` posted to `executor` once, its fault naming the step that failed.
  virtual void send(ClientRequest request, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(contract::Outcome<ClientResponse>)> done) = 0;
};

}  // namespace dannan::http
