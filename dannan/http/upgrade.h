//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// HTTP/1.1 Upgrade (0.15.0; RFC 9110 7.8 and 15.2.2): a connection handed over to another protocol,
/// at the server by Exchange::upgrade and at the client by Upgrader.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/completion.h"
#include "dannan/export.h"
#include "dannan/http/requester.h"

namespace dannan::http {

/// A connection whose protocol was changed: bytes both ways, over the TLS session it had. A port, so
/// that what speaks the protocol is tested against a stream of its own.
///
/// Every member may be called from any thread; every completion is posted to the executor the
/// upgrade was given, never called inline, and exactly once. Nothing is read from the connection
/// until it is asked for. One read and one write may be under way at once; a second of either is
/// Fault::refused and leaves the first alone.
///
/// Letting the last reference go closes it, as close() does. It may outlive its server or client, but
/// not the io context they ran on: let every reference go before that context.
class DANNAN_API UpgradedStream {
 public:
  virtual ~UpgradedStream() = default;

  /// Reads what comes next, at most `max` bytes (at least 1, or Fault::invalid), which may be fewer.
  /// No bytes: the peer has ended its side, and every later read says the same. Past `deadline` it is
  /// Fault::timed_out and loses nothing: what arrives later is the next read's. Fault::cancelled after
  /// close() or abort(); Fault::unavailable when the connection failed, or its server or client ended.
  virtual void read(size_t max, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<std::string>)> done) = 0;
  /// Writes all of `bytes`; an empty write succeeds. Past `deadline` it is Fault::timed_out and the
  /// stream is aborted, as part of it may have gone.
  virtual void write(std::string bytes, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<>)> done) = 0;
  /// Closes it once a write under way has finished (or met its deadline). A read under way is told
  /// Fault::cancelled.
  virtual void close() = 0;
  /// Closes it at once; a read and a write under way are told Fault::cancelled.
  virtual void abort() = 0;
  /// The protocol it was changed to, as the 101 named it.
  virtual const std::string& protocol() const noexcept = 0;
};

/// What a server answered to an upgrade asked for.
struct DANNAN_API ClientUpgrade {
  /// The answer's head; its body too where the server did not change protocol, held to
  /// ClientOptions::answer_limit.
  ClientResponse response;
  /// The connection, after a 101; null where the server answered anything else.
  std::shared_ptr<UpgradedStream> stream;
};

/// Asks servers to change protocol. A port beside Requester, implemented by Client.
class DANNAN_API Upgrader {
 public:
  virtual ~Upgrader() = default;
  /// Sends `request` with `Upgrade: protocol` and `Connection: Upgrade`, all within `deadline`, which
  /// ends with the answer: the stream's reads and writes have their own. `protocol` is one name
  /// ("ssh", "chat/2"), or several separated by commas, the preferred first; the stream's protocol()
  /// is the one the server chose. `done` is posted to `executor` once, and so is each of the stream's
  /// completions. A server that answers anything but 101 has answered: the outcome is a success
  /// without a stream. Its faults are Requester::send's, and Fault::invalid for a `protocol` that is
  /// not such a list, when nothing is sent, or a 101 that does not name one of them alone.
  virtual void upgrade(ClientRequest request, std::string protocol, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                       std::function<void(contract::Outcome<ClientUpgrade>)> done) = 0;
};

}  // namespace dannan::http
