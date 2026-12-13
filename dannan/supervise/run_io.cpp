//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/supervise/run_io.h"

#include <string>

#include "dannan/contract/exception.h"

namespace dannan::supervise {

void run_io(boost::asio::io_context& io, const Escape& escape) noexcept {
  try {
    io.run();
    return;
  } catch (...) {
    std::string line;
    try {
      line = "an exception escaped a handler: " + contract::describe_current_exception();
    } catch (...) {
      line = "an exception escaped a handler";
    }
    try {
      escape.log.emit(status::LogLevel::error, line);
      if (escape.flush) escape.flush();
    } catch (...) {
      try {
        if (escape.last_resort) escape.last_resort(line);
      } catch (...) {
      }
    }
  }
  if (escape.terminate) escape.terminate();
}

}  // namespace dannan::supervise
