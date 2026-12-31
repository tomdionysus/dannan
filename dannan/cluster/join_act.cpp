//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/join_act.h"

#include <atomic>
#include <boost/asio/post.hpp>
#include <map>
#include <memory>
#include <utility>

#include "dannan/cluster/found_answer.h"
#include "dannan/identity/crypto.h"
#include "dannan/identity/node_id.h"

namespace dannan::cluster {

using Answer = contract::Outcome<Found>;

struct JoinAct::Run : std::enable_shared_from_this<JoinAct::Run> {
  // Which came first: the founding handed to the joiner, or the caller answered without it.
  enum class Stage : uint8_t { asking, told, given_up };

  Run(Ports given, std::shared_ptr<contract::StepGate> gate, std::string at, std::shared_ptr<std::atomic<Stage>> shared,
      std::shared_ptr<contract::Completion<Answer>> owed)
      : ports(std::move(given)), steps(std::move(gate)), address(std::move(at)), stage(std::move(shared)), completion(std::move(owed)) {}

  // Each step runs through the act's gate; one the act's stop has closed reaches no port, and the caller is told.
  void step(const std::function<void()>& body) {
    bool ran = false;
    steps->run([&] {
      ran = true;
      body();
    });
    if (ran) return;
    if (stage->load() == Stage::told)
      return completion->finish(not_known_found("this node stopped while it was asking to join: its state says at the next start whether it was taken in"));
    completion->finish(Answer::failure(contract::Fault::unavailable, "this node is stopping: nothing was begun"));
  }

  void begin() {
    const auto peer = ports.find(address);
    if (!peer) return completion->finish(Answer::failure(contract::Fault::unavailable, "no peer in reach is at " + address));
    ports.driver->foundings({*peer}, ports.executor, [self = shared_from_this(), peer = *peer](const std::map<NodeId, RecordHash>& held) {
      self->step([&] { self->asked(peer, held); });
    });
  }

  void asked(const NodeId& peer, const std::map<NodeId, RecordHash>& held) {
    if (held.empty()) {
      const std::string who = identity::to_string(peer);
      return completion->finish(refused_found(Reason::not_founded, who, "node " + who + ", at " + address + ", told of no founding"));
    }
    const RecordHash founding = held.begin()->second;
    if (judge(founding)) return;
    // One that holds the chain comes back to what it was of.
    const bool b_back = ports.member->view()->version != 0;
    const std::vector<std::string> stores = b_back ? std::vector<std::string>{} : ports.stores();
    if (!stores.empty()) {
      std::string names;
      for (const std::string& store : stores) names += (names.empty() ? "" : ", ") + store;
      std::string message = "this node holds stores of an earlier founding or version (" + names + "): it joins no founding with them";
      return completion->finish(refused_found(Reason::holds_stores, std::move(names), std::move(message)));
    }
    Stage expected = Stage::asking;
    if (!stage->compare_exchange_strong(expected, Stage::told)) return;
    if (const auto before = ports.joiner->asked(); !b_back && before && *before != founding)
      warnings.push_back("this node had asked to join founding " + identity::hex(*before) + ": if that took it in, it shows it until it is retired as silent");
    ports.joiner->join(founding, ports.executor, [self = shared_from_this(), founding](bool kept) {
      self->step([&] {
        if (kept) return self->look(founding);
        self->completion->finish(Answer::failure(contract::Fault::failed, "this node's disk did not keep which founding to join: nothing was asked"));
      });
    });
  }

  void look(const RecordHash& founding) {
    if (completion->answered() || judge(founding)) return;
    ports.schedule(ports.every, [self = shared_from_this(), founding] {
      boost::asio::post(self->ports.executor, [self, founding] { self->step([&] { self->look(founding); }); });
    });
  }

  // Whether the list this node holds answers by itself. One that does not show it by its disk's
  // mark, of the founding it is to join, leaves everything to do.
  bool judge(const RecordHash& founding) {
    const auto view = ports.member->view();
    if (view->version == 0) return false;
    const std::string own = identity::hex(view->founding);
    if (view->founding != founding) {
      completion->finish(refused_found(Reason::already_founded, own, "this node is of founding " + own + ", and does not leave it for another"));
      return true;
    }
    if (!view->seated) return false;
    Found found = already_founded(*view, ports.self);
    found.warnings = warnings;
    completion->finish(Answer::success(std::move(found)));
    return true;
  }

  const Ports ports;
  const std::shared_ptr<contract::StepGate> steps;
  const std::string address;
  const std::shared_ptr<std::atomic<Stage>> stage;
  const std::shared_ptr<contract::Completion<Answer>> completion;
  std::vector<std::string> warnings;
};

JoinAct::JoinAct(Ports ports) : _ports(std::move(ports)) {}

JoinAct::~JoinAct() { _steps->stop(); }

void JoinAct::run(std::string address, contract::Deadline deadline, contract::Executor executor, contract::Done<Answer> done) const {
  const auto stage = std::make_shared<std::atomic<Run::Stage>>(Run::Stage::asking);
  auto late = [stage] {
    Run::Stage expected = Run::Stage::asking;
    if (stage->compare_exchange_strong(expected, Run::Stage::given_up))
      return Answer::failure(contract::Fault::unavailable, "the time given passed before the node there told its founding: nothing was begun");
    return not_known_found("the time given passed while this node was asking to join: it goes on asking, and its log says what holds it up");
  };
  const auto run = std::make_shared<Run>(_ports, _steps, std::move(address), stage,
                                         contract::Completion<Answer>::start(deadline, std::move(executor), std::move(done), std::move(late), _ports.schedule));
  boost::asio::post(_ports.executor, [run] { run->step([&] { run->begin(); }); });
}

contract::StepGate::Stopped JoinAct::stop(const std::function<void()>& waiting) { return _steps->stop(waiting); }

}  // namespace dannan::cluster
