//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <memory>
#include <optional>
#include <string>

#include "dannan/ports.h"

namespace dannan::test {

// An environment with nothing set: a test reads no variable of the test process.
class EmptyEnvironment final : public config::Environment {
 public:
  std::optional<std::string> get(const std::string&) const override { return std::nullopt; }
};

// What a test's root holds: the steady clock, the system's wall clock, the POSIX disk and a
// console sink, with an empty environment. ports() hands them out with any of them replaced by
// the test's own (a stepped time, a recording sink, a faulting disk); its time is the boot time too. It outlives everything built
// from what it hands out.
class RootPorts {
 public:
  explicit RootPorts(const crypto::Suite& suite) : _suite(suite) {}
  RootPorts(const RootPorts&) = delete;
  RootPorts& operator=(const RootPorts&) = delete;

  struct With {
    const contract::TimeSource* time = nullptr;
    const contract::WallClock* wall = nullptr;
    status::LogSink* log = nullptr;
    storage::FileSystem* files = nullptr;
    const config::Environment* environment = nullptr;
  };

  // GCC does not take `With with = {}` here: a nested type's member initialisers are not usable
  // until the enclosing class is complete.
  Ports ports() { return ports(With{}); }
  Ports ports(With with) {
    return {with.time ? *with.time : _steady,  with.wall ? *with.wall : _wall, with.environment ? *with.environment : _environment,
            with.files ? *with.files : _files, with.log ? *with.log : *_log,   _suite,
            with.time ? *with.time : _boot};
  }
  storage::PosixFileSystem& files() { return _files; }
  const crypto::Suite& suite() const { return _suite; }

 private:
  const contract::SteadyTimeSource _steady;
  const contract::BootTimeSource _boot;
  const contract::SystemWallClock _wall;
  const EmptyEnvironment _environment;
  storage::PosixFileSystem _files;
  const std::shared_ptr<status::LogSink> _log = std::make_shared<status::ConsoleSink>(_wall);
  const crypto::Suite& _suite;
};

}  // namespace dannan::test
