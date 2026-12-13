//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/io_context.hpp>
#include <functional>
#include <string_view>

#include "dannan/export.h"
#include "dannan/status/log.h"

namespace dannan::supervise {

/// Where an exception that escapes a completion handler goes (0.16.0). Every part is the
/// composition root's: nothing here has a default.
struct DANNAN_API Escape {
  /// The logger the escape is written to, at ERROR whatever its level.
  status::ScopedLogger log;
  /// Makes what the logger holds durable before the end, for a queued sink; empty: nothing to do.
  std::function<void()> flush;
  /// Writes the line when logging it throws (a raw write to standard error, in a root).
  std::function<void(std::string_view)> last_resort;
  /// Ends the process (std::terminate, in a root). In a test it may return, and so does run_io.
  std::function<void()> terminate;
};

/// Runs `io` on the calling thread until it stops. An exception escaping a completion handler
/// ends the process, as it would anyway, but first says why: "an exception escaped a handler:
/// <type>: <what>" at ERROR (the type demangled; what() only for a std::exception), flushed. If
/// logging throws, the line goes to last_resort; if that throws too, nothing more is tried. Then
/// terminate. Every io thread of a node program runs through it; so may a dependant's.
///
/// @code
/// threads.emplace_back([&] { supervise::run_io(io, escape); });
/// @endcode
DANNAN_API void run_io(boost::asio::io_context& io, const Escape& escape) noexcept;

}  // namespace dannan::supervise
