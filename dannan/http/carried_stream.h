//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Internal to the HTTP server and client: what their two ends of an upgrade share. Not installed.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"
#include "dannan/http/server.h"
#include "dannan/http/upgrade.h"
#include "dannan/listen/stream.h"

namespace dannan::http::detail {

// The items of a comma-separated list, trimmed; an empty one stays.
std::vector<std::string> list_items(std::string_view list);
// The items of a list field, over every line of it.
std::vector<std::string> field_values(const Headers& headers, std::string_view name);
// Whether `values` has `name`, whatever the case of either.
bool names(const std::vector<std::string>& values, std::string_view name);

// A connection handed over to another protocol: the state behind an UpgradedStream. Its state is
// touched on the connection's strand alone, and every answer is posted to the caller's executor.
class CarriedStream : public std::enable_shared_from_this<CarriedStream> {
 public:
  // `held` is what was read past the head; `keeps` is let go once the connection has finished.
  CarriedStream(std::shared_ptr<listen::Stream> stream, const contract::TimeSource& time, boost::asio::any_io_executor caller, std::string protocol,
                std::string held, std::shared_ptr<void> keeps);

  // The caller's handle, whose going closes the connection. Once only.
  std::shared_ptr<UpgradedStream> open();
  // Ends it because its server or client did; `why` is what its calls are told from now on. From any
  // thread; at once when on the connection's strand.
  void end(std::string why);

  // UpgradedStream's, from any thread.
  void read(size_t max, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<std::string>)> done);
  void write(std::string bytes, std::chrono::milliseconds deadline, std::function<void(contract::Outcome<>)> done);
  void close();
  void abort();
  const std::string& protocol() const noexcept { return _protocol; }

 private:
  struct Over {
    contract::Fault fault;
    std::string why;
  };
  struct Reading {
    size_t max;
    std::function<void(contract::Outcome<std::string>)> done;
    std::shared_ptr<contract::TimeWait> wait;
  };
  struct Writing {
    std::function<void(contract::Outcome<>)> done;
    std::shared_ptr<contract::TimeWait> wait;
  };

  // All of these on the strand.
  void fetch(size_t max);
  void fetched(boost::system::error_code error, size_t size);
  void written(uint64_t turn, boost::system::error_code error);
  void tell_read(contract::Outcome<std::string> out);
  void tell_write(contract::Outcome<> out);
  // The first reason stands. A read under way is told it.
  void over(contract::Fault fault, const std::string& why);
  // The connection is of no more use: both under way are told, and it ends at once.
  void fail(const std::string& why);
  void finished();
  std::string take(size_t max);

  const std::shared_ptr<listen::Stream> _stream;
  const boost::asio::any_io_executor _strand;
  const contract::TimeSource& _time;
  const boost::asio::any_io_executor _caller;
  const std::string _protocol;
  std::string _held;
  std::shared_ptr<void> _keeps;
  std::string _piece;
  // Whether the connection is being read: a read past its deadline leaves that going, for the next.
  bool _fetching = false;
  bool _peer_ended = false;
  std::optional<Over> _over;
  std::optional<Reading> _reading;
  std::optional<Writing> _writing;
  // So that a deadline or a write's end that comes late touches nothing of the next.
  uint64_t _read_turn = 0;
  uint64_t _write_turn = 0;
};

}  // namespace dannan::http::detail
