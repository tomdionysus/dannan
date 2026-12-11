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
#include <string>

#include "dannan/contract/completion.h"
#include "dannan/export.h"
#include "dannan/http/server.h"

namespace dannan::http {

/// A request.
struct DANNAN_API ClientRequest {
  /// The method.
  Verb method = Verb::get;
  /// "http://host[:port]/target" or "https://...": an IPv6 literal in brackets, the scheme's port by
  /// default.
  std::string url;
  /// The fields sent. Host is set from the URL, and Content-Length from the body; nothing else is
  /// added.
  Headers headers;
  /// The body; empty: none.
  std::string body;
};

/// An answer.
struct DANNAN_API ClientResponse {
  /// The status code.
  unsigned status = 0;
  /// Its fields.
  Headers headers;
  /// Its body.
  std::string body;
  /// The URL it came from, after any redirects followed.
  std::string url;
};

/// Sends HTTP requests.
class DANNAN_API Requester {
 public:
  virtual ~Requester() = default;
  /// As Client::send: `done` posted to `executor` once, its fault naming the step that failed.
  virtual void send(ClientRequest request, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(contract::Outcome<ClientResponse>)> done) = 0;
};

}  // namespace dannan::http
