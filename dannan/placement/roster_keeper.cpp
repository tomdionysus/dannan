//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster_keeper.h"

#include <boost/asio/post.hpp>

namespace dannan::placement {

struct RosterKeeper::Shared {};

RosterKeeper::RosterKeeper(agree::Agreement&, const agree::Registers&, std::string, identity::NodeId, Proposal, Members, Options)
    : _shared(std::make_shared<Shared>()) {}
RosterKeeper::~RosterKeeper() = default;

namespace {
void nothing(boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  boost::asio::post(executor, [done = std::move(done)] { done(RosterOutcome{}); });
}
}  // namespace

void RosterKeeper::read(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}
void RosterKeeper::found(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}
void RosterKeeper::join(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}
void RosterKeeper::place(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}
void RosterKeeper::acknowledge(uint64_t, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}
void RosterKeeper::acknowledged(const identity::NodeId&, std::chrono::milliseconds, boost::asio::any_io_executor executor,
                                std::function<void(RosterOutcome)> done) {
  nothing(executor, std::move(done));
}

}  // namespace dannan::placement
