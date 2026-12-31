//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/served_gate.h"

#include <algorithm>
#include <atomic>
#include <boost/asio/post.hpp>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "dannan/contract/step_gate.h"
#include "dannan/contract/thread_safety.h"

namespace dannan::placement {

namespace {

// Whether a wrapped store may vote, shared by the store and the gate.
struct Flag {
  std::atomic<bool> open{false};
};

// A served store behind its gate: everything is the inner store's, but its vote.
class Gated final : public agree::AcceptorStore {
 public:
  Gated(std::shared_ptr<agree::AcceptorStore> inner, std::shared_ptr<Flag> flag) : _inner(std::move(inner)), _flag(std::move(flag)) {}

  void load(agree::Slot slot, std::span<const agree::Name> names, bool every, bool values, std::function<void(agree::Held)> done) override {
    _inner->load(slot, names, every, values, std::move(done));
  }
  void load_prefix(agree::Slot slot, std::span<const uint8_t> prefix, std::function<void(agree::Held)> done) override {
    _inner->load_prefix(slot, prefix, std::move(done));
  }
  void load_page(agree::Slot slot, std::span<const uint8_t> prefix, const std::optional<agree::Name>& after, size_t limit,
                 std::function<void(agree::Held)> done) override {
    _inner->load_page(slot, prefix, after, limit, std::move(done));
  }
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done) override { _inner->keep(slot, held, std::move(done)); }
  void keep(agree::Slot slot, const agree::Held& held, std::function<void(Kept)> done, net::Progress progress) override {
    _inner->keep(slot, held, std::move(done), std::move(progress));
  }
  void value(agree::Slot slot, const agree::Name& name, const agree::Ballot& ballot, const std::optional<agree::Bytes>& since, uint64_t offset, uint64_t length,
             std::function<void(std::optional<Fetched>)> done) override {
    _inner->value(slot, name, ballot, since, offset, length, std::move(done));
  }
  bool ready() const override { return _flag->open.load() && _inner->ready(); }
  bool keeps_stamp_floor() const override { return _inner->keeps_stamp_floor(); }
  void records(std::function<void(std::vector<std::pair<agree::Slot, agree::SlotState>>)> done) override { _inner->records(std::move(done)); }
  void caught_up() override { _inner->caught_up(); }

 private:
  const std::shared_ptr<agree::AcceptorStore> _inner;
  const std::shared_ptr<Flag> _flag;
};

}  // namespace

struct ServedGate::Shared : std::enable_shared_from_this<Shared> {
  struct Entry {
    std::shared_ptr<Flag> flag;
    std::string why;
    bool recovered = false;
    bool recovering = false;
  };

  explicit Shared(ServedGatePorts ports) : _ports(std::move(ports)) {}

  const ServedGatePorts _ports;
  mutable contract::Mutex _mutex;
  std::optional<identity::ServedSpaces> _record DANNAN_GUARDED_BY(_mutex);
  std::map<std::string, Entry> _spaces DANNAN_GUARDED_BY(_mutex);
  bool _started DANNAN_GUARDED_BY(_mutex) = false;
  bool _checked DANNAN_GUARDED_BY(_mutex) = false;
  bool _restoring DANNAN_GUARDED_BY(_mutex) = false;
  bool _acknowledging DANNAN_GUARDED_BY(_mutex) = false;
  uint64_t _agreed DANNAN_GUARDED_BY(_mutex) = 0;
  // Why the read last failed, as last said: a read that keeps failing says why once, and again when the reason
  // changes, not at every try.
  std::optional<std::string> _unread DANNAN_GUARDED_BY(_mutex);
  // Every posted step, completion and retry runs through the gate: stop() closes it and returns once none is under way.
  contract::StepGate _steps;

  // Runs `step` on the executor while the gate lives.
  void later(std::function<void(Shared&)> step) {
    boost::asio::post(_ports.executor, [weak = weak_from_this(), step = std::move(step)] {
      if (const auto self = weak.lock()) self->_steps.run([&] { step(*self); });
    });
  }
  // The same, after the retry wait.
  void retry(std::function<void(Shared&)> step) {
    _ports.schedule(_ports.retry, [weak = weak_from_this(), step = std::move(step)] {
      if (const auto self = weak.lock()) self->_steps.run([&] { self->later(step); });
    });
  }
  void stop() {
    const auto how = _steps.stop([this] { say("served: stopping, waiting for the step under way"); });
    // The step under way is this caller's own, and goes on after the stop returns: a fault in the owner.
    if (how == contract::StepGate::Stopped::inside && _ports.log)
      _ports.log->error("served: stopped from inside its own step, which goes on after the stop: its owner must stop it from outside");
  }
  void say(const std::string& line) {
    if (_ports.log) _ports.log->info(line);
  }
  void hold(const std::string& why) DANNAN_REQUIRES(_mutex) {
    for (auto& [space, entry] : _spaces)
      if (!entry.flag->open.load()) entry.why = why;
  }

  void read() {
    _ports.acknowledged(_ports.deadline, _ports.executor, [weak = weak_from_this()](RosterOutcome outcome) {
      const auto self = weak.lock();
      if (!self) return;
      self->_steps.run([&] { self->later([outcome = std::move(outcome)](Shared& gate) { gate.on_read(outcome); }); });
    });
  }

  void on_read(const RosterOutcome& outcome) {
    std::vector<std::string> recover;
    bool restoring = false;
    bool tell = false;
    {
      contract::Lock lock(_mutex);
      if (!outcome.done) {
        hold("the sequence agreed for this node could not be read: " + outcome.why);
        tell = _unread != outcome.why;
        if (tell) _unread = outcome.why;
      } else {
        _unread.reset();
        _checked = true;
        _agreed = outcome.sequence;
        if (_agreed > _record->sequence) {
          _restoring = restoring = true;
          hold("this node's state was restored from earlier: the space recovers from its peers");
          for (auto& [space, entry] : _spaces) {
            entry.recovering = true;
            recover.push_back(space);
          }
        }
      }
    }
    if (!outcome.done) {
      if (tell) say("the sequence agreed for this node could not be read, and no served space votes until it is: " + outcome.why);
      return retry([](Shared& gate) { gate.read(); });
    }
    if (!restoring) return advance();
    say("this node's served-spaces record is older than the sequence agreed for it: every space recovers before it votes");
    for (const auto& space : recover) recover_space(space);
    adopt_if_recovered();
  }

  void recover_space(const std::string& space) {
    // The step's own deadline after the recovery's wait for adverts (agree::recovery_deadline), or a recovery that
    // waits out the wait has no time left to hear a peer.
    _ports.recover(space, agree::recovery_deadline(_ports.deadline), _ports.executor, [weak = weak_from_this(), space](agree::Outcome outcome) {
      const auto self = weak.lock();
      if (!self) return;
      self->_steps.run([&] { self->later([space, outcome = std::move(outcome)](Shared& gate) { gate.on_recovered(space, outcome); }); });
    });
  }

  void on_recovered(const std::string& space, const agree::Outcome& outcome) {
    {
      contract::Lock lock(_mutex);
      auto it = _spaces.find(space);
      if (it == _spaces.end()) return;
      if (!outcome.committed) {
        it->second.why = "this node's state was restored from earlier, and the space could not recover: " + outcome.why;
      } else {
        it->second.recovered = true;
        it->second.recovering = false;
        it->second.why = _restoring ? "recovered; waiting for every other space to recover" : "recovered; waiting for its name to be agreed";
      }
    }
    if (!outcome.committed) return retry([space](Shared& gate) { gate.recover_space(space); });
    adopt_if_recovered();
    advance();
  }

  // Once every space has recovered, takes the agreed sequence back into the record, then lets the spaces through.
  void adopt_if_recovered() {
    identity::ServedSpaces next;
    {
      contract::Lock lock(_mutex);
      if (!_restoring) return;
      for (const auto& [space, entry] : _spaces)
        if (!entry.recovered) return;
      std::set<std::string> recovered;
      for (const auto& [space, entry] : _spaces) recovered.insert(space);
      next = _record->adopting(_agreed, recovered);
    }
    try {
      _ports.store(next);
    } catch (const std::exception& error) {
      {
        contract::Lock lock(_mutex);
        hold(std::string("the served-spaces record could not be written: ") + error.what());
      }
      return retry([](Shared& gate) { gate.adopt_if_recovered(); });
    }
    {
      contract::Lock lock(_mutex);
      _record = next;
      _restoring = false;
    }
    say("every served space has recovered: this node takes back the sequence agreed for it");
    advance();
  }

  // Names every space the record lacks, has the record's sequence agreed, and lets the named spaces through. In a
  // record once restored, a space it lacks may have been served since the copy was made: it recovers, then is named.
  void advance() {
    for (const auto& space : unrecovered()) recover_space(space);
    identity::ServedSpaces next;
    std::vector<std::string> naming;
    {
      contract::Lock lock(_mutex);
      if (!_checked || _restoring) return;
      // Every space the record names now was named at or below its sequence: agreed, it votes.
      if (_agreed >= _record->sequence) open_named();
      if (_acknowledging) return;
      next = *_record;
      for (const auto& [space, entry] : _spaces) {
        if (next.names(space) || (_record->restored && !entry.recovered)) continue;
        next = next.with(space);
        naming.push_back(space);
      }
    }
    if (!naming.empty()) {
      try {
        _ports.store(next);
      } catch (const std::exception& error) {
        {
          contract::Lock lock(_mutex);
          hold(std::string("the served-spaces record could not be written: ") + error.what());
        }
        return retry([](Shared& gate) { gate.advance(); });
      }
    }
    uint64_t sequence = 0;
    {
      contract::Lock lock(_mutex);
      _record = next;
      if (_agreed >= _record->sequence) {
        open_named();
        return;
      }
      sequence = _record->sequence;
      _acknowledging = true;
    }
    _ports.acknowledge(sequence, _ports.deadline, _ports.executor, [weak = weak_from_this(), sequence](RosterOutcome outcome) {
      const auto self = weak.lock();
      if (!self) return;
      self->_steps.run([&] { self->later([sequence, outcome = std::move(outcome)](Shared& gate) { gate.on_acknowledged(sequence, outcome); }); });
    });
  }

  // The spaces a record once restored does not name and nobody recovers yet, marked as recovering.
  std::vector<std::string> unrecovered() {
    std::vector<std::string> out;
    contract::Lock lock(_mutex);
    if (!_checked || _restoring || !_record->restored) return out;
    for (auto& [space, entry] : _spaces) {
      if (_record->names(space) || entry.recovered || entry.recovering) continue;
      entry.recovering = true;
      entry.why = "this node was once restored from earlier, and may have served the space since: it recovers from its peers";
      out.push_back(space);
    }
    return out;
  }

  void on_acknowledged(uint64_t sequence, const RosterOutcome& outcome) {
    const bool agreed = outcome.done && outcome.sequence >= sequence;
    {
      contract::Lock lock(_mutex);
      _acknowledging = false;
      if (agreed) {
        _agreed = std::max(_agreed, outcome.sequence);
      } else {
        hold("the served-spaces record's sequence was not agreed: " + (outcome.why.empty() ? std::string("it is lower than the record's") : outcome.why));
      }
    }
    if (!agreed) return retry([](Shared& gate) { gate.advance(); });
    advance();
  }

  void open_named() DANNAN_REQUIRES(_mutex) {
    for (auto& [space, entry] : _spaces) {
      if (!_record->names(space) || entry.flag->open.load()) continue;
      entry.flag->open.store(true);
      entry.why.clear();
    }
  }
};

ServedGate::ServedGate(ServedGatePorts ports) {
  if (!ports.load || !ports.store || !ports.acknowledged || !ports.acknowledge || !ports.recover || !ports.schedule)
    throw std::invalid_argument("a served gate needs every port");
  if (ports.deadline.count() <= 0 || ports.retry.count() <= 0) throw std::invalid_argument("a served gate's deadline and retry are positive");
  auto record = ports.load();
  _shared = std::make_shared<Shared>(std::move(ports));
  contract::Lock lock(_shared->_mutex);
  _shared->_record = std::move(record);
}

ServedGate::~ServedGate() {
  stop();
  contract::Lock lock(_shared->_mutex);
  for (auto& [space, entry] : _shared->_spaces) entry.flag->open.store(false);
}

std::shared_ptr<agree::AcceptorStore> ServedGate::wrap(const std::string& space, std::shared_ptr<agree::AcceptorStore> store) {
  if (space == _shared->_ports.bootstrap) return store;
  auto flag = std::make_shared<Flag>();
  bool advance = false;
  bool recover = false;
  {
    contract::Lock lock(_shared->_mutex);
    auto& entry = _shared->_spaces[space];
    entry = Shared::Entry{flag, "waiting for the sequence agreed for this node", false, false};
    if (!_shared->_record) {
      flag->open.store(true);
      entry.why.clear();
    } else if (_shared->_restoring) {
      entry.recovering = true;
      entry.why = "this node's state was restored from earlier: the space recovers from its peers";
      recover = true;
    } else if (_shared->_checked) {
      advance = true;
    }
  }
  if (advance) _shared->later([](Shared& gate) { gate.advance(); });
  if (recover) _shared->later([space](Shared& gate) { gate.recover_space(space); });
  return std::make_shared<Gated>(std::move(store), std::move(flag));
}

void ServedGate::stop() { _shared->stop(); }

void ServedGate::start() {
  {
    contract::Lock lock(_shared->_mutex);
    if (!_shared->_record || _shared->_started) return;
    _shared->_started = true;
  }
  _shared->later([](Shared& gate) { gate.read(); });
}

bool ServedGate::fresh(const std::string& space) const {
  contract::Lock lock(_shared->_mutex);
  return _shared->_record && !_shared->_restoring && !_shared->_record->restored && !_shared->_record->names(space);
}

std::vector<ServedGate::Refused> ServedGate::refused() const {
  std::vector<Refused> out;
  contract::Lock lock(_shared->_mutex);
  for (const auto& [space, entry] : _shared->_spaces)
    if (!entry.flag->open.load()) out.push_back(Refused{space, entry.why});
  return out;
}

}  // namespace dannan::placement
