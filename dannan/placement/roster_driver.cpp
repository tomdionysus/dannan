//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster_driver.h"

#include <array>
#include <boost/asio/post.hpp>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "dannan/contract/thread_safety.h"

namespace dannan::placement {

namespace {

constexpr std::array<const char*, 3> k_steps{"found", "join", "place"};

}  // namespace

struct RosterDriver::Shared : std::enable_shared_from_this<Shared> {
  explicit Shared(RosterDriverPorts ports) : _ports(std::move(ports)) {}

  const RosterDriverPorts _ports;
  mutable contract::Mutex _mutex;
  // -1 before start(), then the step under way, k_steps.size() once all are done.
  int _step DANNAN_GUARDED_BY(_mutex) = -1;
  std::string _why DANNAN_GUARDED_BY(_mutex);
  // The reason last said for the step under way: a step that waits says why once, and again when the reason changes,
  // not at every try.
  std::optional<std::string> _said DANNAN_GUARDED_BY(_mutex);

  const RosterDriverPorts::Call& call(int step) const { return step == 0 ? _ports.found : step == 1 ? _ports.join : _ports.place; }

  // Runs the step under way on the executor while the driver lives.
  void later() {
    boost::asio::post(_ports.executor, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->run();
    });
  }

  void run() {
    int step = 0;
    {
      contract::Lock lock(_mutex);
      step = _step;
    }
    try {
      call(step)(_ports.deadline, _ports.executor, [weak = weak_from_this(), step](RosterOutcome outcome) {
        const auto self = weak.lock();
        if (!self) return;
        boost::asio::post(self->_ports.executor, [weak = self->weak_from_this(), step, outcome = std::move(outcome)] {
          if (const auto driver = weak.lock()) driver->finished(step, outcome);
        });
      });
    } catch (const std::exception& error) {
      RosterOutcome out;
      out.why = error.what();
      finished(step, out);
    }
  }

  void finished(int step, const RosterOutcome& outcome) {
    bool next = false;
    bool tell = false;
    {
      contract::Lock lock(_mutex);
      if (step != _step) return;
      if (outcome.done) {
        _why.clear();
        _said.reset();
        ++_step;
        next = _step < static_cast<int>(k_steps.size());
      } else {
        _why = outcome.why;
        tell = _said != outcome.why;
        if (tell) _said = outcome.why;
      }
    }
    if (outcome.done) {
      if (_ports.log) _ports.log->info(std::string("roster: ") + k_steps[step] + (outcome.changed ? " made" : " already held"));
      if (next) later();
      return;
    }
    if (tell && _ports.log) _ports.log->info(std::string("roster: ") + k_steps[step] + " not done, tried again until it is: " + outcome.why);
    _ports.schedule(_ports.retry, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->later();
    });
  }
};

RosterDriver::RosterDriver(RosterDriverPorts ports) {
  if (!ports.executor || !ports.found || !ports.join || !ports.place || !ports.schedule)
    throw std::invalid_argument("a roster driver needs an executor, found, join, place and schedule");
  if (ports.deadline.count() <= 0 || ports.retry.count() <= 0) throw std::invalid_argument("a roster driver's deadline and retry must be positive");
  _shared = std::make_shared<Shared>(std::move(ports));
}

RosterDriver::~RosterDriver() = default;

void RosterDriver::start() {
  {
    contract::Lock lock(_shared->_mutex);
    if (_shared->_step >= 0) return;
    _shared->_step = 0;
  }
  _shared->later();
}

RosterDriver::Standing RosterDriver::standing() const {
  contract::Lock lock(_shared->_mutex);
  const auto step = _shared->_step;
  if (step < 0) return {"idle", _shared->_why};
  if (step >= static_cast<int>(k_steps.size())) return {"done", _shared->_why};
  return {k_steps[step], _shared->_why};
}

}  // namespace dannan::placement
