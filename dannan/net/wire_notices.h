//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <set>
#include <string>

#include "dannan/contract/thread_annotations.h"

namespace dannan::net {

// Which peers this end has already warned of over the wire version, so that one left behind by an
// upgrade is one line in the journal and not one for each redial. Past `most` peers at once the rest
// are counted and not warned of. Thread-safe.
class WireNotices {
 public:
  explicit WireNotices(size_t most = 1024) : _most(most) {}

  // Whether to warn of `who` now: the first time since they last agreed.
  bool first(const std::string& who) {
    contract::Lock lock(_mutex);
    return _told.size() < _most && _told.insert(who).second;
  }
  // A handshake with `who` succeeded: another failure is news again.
  void agreed(const std::string& who) {
    contract::Lock lock(_mutex);
    _told.erase(who);
  }

 private:
  const size_t _most;
  contract::Mutex _mutex;
  std::set<std::string> _told DANNAN_GUARDED_BY(_mutex);
};

}  // namespace dannan::net
