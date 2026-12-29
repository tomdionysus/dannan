//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "dannan/cluster/declaring.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <optional>
#include <stdexcept>
#include <utility>

#include "dannan/cluster/change.h"
#include "dannan/contract/thread_safety.h"

namespace dannan::cluster {

namespace asio = boost::asio;
using std::chrono::milliseconds;

namespace {

// Whether the list may be asked for a change of this node's fields: it shows this node, by this disk.
const Member* shown(const ChainView& view, const NodeId& self) { return view.seated ? view.list.find(self) : nullptr; }

// The record that would have the list show `wanted`; none where it does. The incarnation is the list's own.
std::optional<SystemChange> lacking(const Member& member, SystemFields wanted) {
  const auto held = std::ranges::find(member.systems, wanted.system, &SystemFields::system);
  if (held != member.systems.end()) {
    wanted.incarnation = held->incarnation;
    if (wanted == *held) return std::nullopt;
  }
  return SystemChange{.node = member.node, .fields = std::move(wanted)};
}

}  // namespace

std::vector<SystemFields> declared(std::vector<SystemFields> systems) {
  for (auto each = systems.begin(); each != systems.end(); ++each) {
    if (each->system.empty()) throw std::invalid_argument("a declared system has no name");
    if (std::find_if(systems.begin(), each, [&each](const SystemFields& before) { return before.system == each->system; }) != each)
      throw std::invalid_argument("the system " + each->system + " is declared twice");
    each->incarnation = 1;
    std::ranges::sort(each->capabilities);
    const auto twice = std::ranges::unique(each->capabilities);
    each->capabilities.erase(twice.begin(), twice.end());
    encode_change({.stamp = {}, .change = SystemChange{.node = {}, .fields = *each}});
  }
  return systems;
}

struct Declaring::Core : std::enable_shared_from_this<Declaring::Core> {
  explicit Core(Ports given) : ports(std::move(given)), _left(ports.systems) {}

  void post_round() {
    asio::post(ports.executor, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->round();
    });
  }
  void again() {
    ports.schedule(std::max(milliseconds(1), ports.every), [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->post_round();
    });
  }

  void round() {
    const auto view = ports.member->view();
    contract::Lock lock(_mutex);
    if (_stopped) return;
    const Member* const member = shown(*view, ports.self);
    if (member != nullptr) std::erase_if(_left, [member](const SystemFields& fields) { return !lacking(*member, fields); });
    if (_left.empty()) return;
    if (member == nullptr) return again();
    ports.driver->change(
        [self = ports.self, stamp = ports.stamp, fields = _left.front()](const ChainView& now) -> std::optional<StampedChange> {
          const Member* const of = shown(now, self);
          if (of == nullptr) return std::nullopt;
          auto change = lacking(*of, fields);
          if (!change) return std::nullopt;
          return StampedChange{.stamp = stamp(), .change = std::move(*change)};
        },
        ports.within, ports.executor,
        [weak = weak_from_this()](const ChangeCame&) {
          // Whatever came of it, the list says what is still lacking.
          if (const auto core = weak.lock()) core->again();
        });
  }

  const Ports ports;
  // The driver is only ever posted to under it.
  contract::Mutex _mutex;
  bool _started DANNAN_GUARDED_BY(_mutex) = false;
  bool _stopped DANNAN_GUARDED_BY(_mutex) = false;
  // Those the list has not been seen to show as declared.
  std::vector<SystemFields> _left DANNAN_GUARDED_BY(_mutex);
};

Declaring::Declaring(Ports ports) : _core(std::make_shared<Core>(std::move(ports))) {}

Declaring::~Declaring() { stop(); }

void Declaring::start() {
  {
    contract::Lock lock(_core->_mutex);
    if (_core->_started) return;
    _core->_started = true;
  }
  _core->post_round();
}

void Declaring::stop() {
  contract::Lock lock(_core->_mutex);
  _core->_stopped = true;
}

}  // namespace dannan::cluster
