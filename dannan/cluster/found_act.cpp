//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/found_act.h"

#include <atomic>
#include <boost/asio/post.hpp>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "dannan/cluster/found_answer.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/node_id.h"

namespace dannan::cluster {

using Answer = contract::Outcome<Found>;

struct FoundAct::Run : std::enable_shared_from_this<FoundAct::Run> {
  // Which of the two came first: the record handed over to be kept, or the caller answered without it.
  enum class Stage : uint8_t { asking, founding, given_up };

  Run(Ports given, std::shared_ptr<contract::StepGate> gate, std::shared_ptr<std::atomic<Stage>> shared, std::shared_ptr<contract::Completion<Answer>> owed)
      : ports(std::move(given)), steps(std::move(gate)), stage(std::move(shared)), completion(std::move(owed)) {}

  // Each step runs through the act's gate; one the act's stop has closed reaches no port, and the caller is told.
  void step(const std::function<void()>& body) {
    bool ran = false;
    steps->run([&] {
      ran = true;
      body();
    });
    if (ran) return;
    if (stage->load() == Stage::founding)
      return completion->finish(not_known_found("this node stopped while it was founding: its state says at the next start whether it is founded"));
    completion->finish(Answer::failure(contract::Fault::unavailable, "this node is stopping: nothing was begun"));
  }

  // The answer of a node that has a founding, or has asked for one; none where it has neither.
  std::optional<Answer> already() const {
    const std::shared_ptr<const ChainView> view = ports.member->view();
    if (view->version == 0 && !ports.joining()) return std::nullopt;
    return Answer::success(already_founded(*view, ports.self().node));
  }

  void begin() {
    if (auto answer = already()) return completion->finish(std::move(*answer));
    const std::vector<std::string> stores = ports.stores();
    if (!stores.empty()) {
      std::string names;
      for (const std::string& store : stores) names += (names.empty() ? "" : ", ") + store;
      std::string message = "this node holds stores of an earlier founding or version (" + names + "): found again over them instead";
      return completion->finish(refused_found(Reason::holds_stores, std::move(names), std::move(message)));
    }
    settings = ports.settings();
    if (const std::string_view unfit = unfit_for_fence(settings); !unfit.empty()) {
      const auto ms = [](std::chrono::milliseconds time) { return std::to_string(time.count()) + " ms"; };
      return completion->finish(refused_found(Reason::settings_unfit, std::string(unfit),
                                              "the setting " + std::string(unfit) + " cannot carry the list's fence (dead_after " + ms(settings.dead_after) +
                                                  ", fence " + ms(settings.fence) + ", guard " + ms(settings.guard) + ", heartbeat " + ms(settings.heartbeat) +
                                                  "): the fence time must be shorter than dead_after and hold four heartbeats"));
    }
    ports.driver->foundings(ports.peers(), ports.executor,
                            [self = shared_from_this()](const std::map<NodeId, RecordHash>& held) { self->step([&] { self->asked(held); }); });
  }

  void asked(const std::map<NodeId, RecordHash>& held) {
    if (!held.empty()) {
      const std::string peer = identity::to_string(held.begin()->first);
      return completion->finish(refused_found(Reason::already_founded, peer,
                                              "the configured peer " + peer + " is of founding " + identity::hex(held.begin()->second) + ": join it instead"));
    }
    // It may have begun to join while the peers were asked.
    if (auto answer = already()) return completion->finish(std::move(*answer));
    FoundedChange change;
    ports.entropy->fill(change.random);
    change.members.push_back(ports.self());
    change.settings = settings;
    Bytes record = link_record({.version = 1, .previous = {}}, encode_change({.stamp = ports.stamp(), .change = std::move(change)}));
    Stage expected = Stage::asking;
    if (!stage->compare_exchange_strong(expected, Stage::founding)) return;
    ports.driver->found(record, ports.executor,
                        [self = shared_from_this(), record](std::optional<Learnt> came) { self->step([&] { self->ended(came, record); }); });
  }

  void ended(std::optional<Learnt> came, const Bytes& record) {
    if (!came) return completion->finish(Answer::failure(contract::Fault::unavailable, "this node is stopping"));
    if (came == Learnt::learnt) {
      Found found;
      found.founding = ports.member->view()->list.founding;
      found.record = record;
      return completion->finish(Answer::success(std::move(found)));
    }
    if (auto answer = already()) return completion->finish(std::move(*answer));
    completion->finish(not_known_found("this node's disk did not keep the founding: its state says at the next start whether it is founded"));
  }

  const Ports ports;
  const std::shared_ptr<contract::StepGate> steps;
  const std::shared_ptr<std::atomic<Stage>> stage;
  const std::shared_ptr<contract::Completion<Answer>> completion;
  Settings settings;
};

FoundAct::FoundAct(Ports ports) : _ports(std::move(ports)) {}

FoundAct::~FoundAct() { _steps->stop(); }

void FoundAct::run(contract::Deadline deadline, contract::Executor executor, contract::Done<Answer> done) const {
  const auto stage = std::make_shared<std::atomic<Run::Stage>>(Run::Stage::asking);
  auto late = [stage] {
    Run::Stage expected = Run::Stage::asking;
    if (stage->compare_exchange_strong(expected, Run::Stage::given_up)) {
      return Answer::failure(contract::Fault::unavailable, "the time given passed before this node could found: nothing was begun");
    }
    return not_known_found("the time given passed while this node was founding: its state says whether it is founded");
  };
  const auto run = std::make_shared<Run>(_ports, _steps, stage,
                                         contract::Completion<Answer>::start(deadline, std::move(executor), std::move(done), std::move(late), _ports.schedule));
  boost::asio::post(_ports.executor, [run] { run->step([&] { run->begin(); }); });
}

contract::StepGate::Stopped FoundAct::stop(const std::function<void()>& waiting) { return _steps->stop(waiting); }

}  // namespace dannan::cluster
