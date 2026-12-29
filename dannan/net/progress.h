//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

#include "dannan/export.h"

namespace dannan::net {

// How a request's handler says that its work moved (0.16.0): note() each time a step of it is done (a part decoded,
// a store's write finished). The session tells the caller only of requests whose count rose since it last told, so a
// handler that is blocked is silent to its caller, whatever its connection does. Never note() from a timer: that makes
// a wedged handler look alive. Copies count together; an empty one counts nothing. Thread-safe, and safe to call
// after the request is answered or its session has gone.
class DANNAN_API Progress {
 public:
  Progress() = default;
  // One that counts, from zero.
  static Progress counted() {
    Progress out;
    out._count = std::make_shared<Count>();
    return out;
  }
  // One that counts from zero, each of its notes being one of `above`'s too: a part of a larger piece of work.
  static Progress counted_under(const Progress& above) {
    auto out = counted();
    out._count->above = above._count;
    return out;
  }
  void note() const noexcept {
    for (auto* each = _count.get(); each; each = each->above.get()) each->noted.fetch_add(1, std::memory_order_relaxed);
  }
  uint64_t count() const noexcept { return _count ? _count->noted.load(std::memory_order_relaxed) : 0; }

 private:
  struct Count {
    std::atomic<uint64_t> noted{0};
    std::shared_ptr<Count> above;
  };
  std::shared_ptr<Count> _count;
};

}  // namespace dannan::net
