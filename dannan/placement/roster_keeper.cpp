//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/placement/roster_keeper.h"

#include <atomic>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

namespace dannan::placement {

namespace {

// How many times a write tries again on the value a decline carries: each try is a decline only where another wrote
// between, so this bounds contention, not waiting; every try is within the call's deadline.
constexpr int max_tries = 8;

agree::Name name_of(const char* text) { return agree::Name(text, text + std::char_traits<char>::length(text)); }

agree::Bytes encode_sequence(uint64_t sequence) {
  agree::Bytes out(8);
  for (int i = 7; i >= 0; --i) {
    out[i] = static_cast<uint8_t>(sequence);
    sequence >>= 8;
  }
  return out;
}

// None for anything but eight bytes.
std::optional<uint64_t> decode_sequence(const agree::Bytes& bytes) {
  if (bytes.size() != 8) return std::nullopt;
  uint64_t out = 0;
  for (const auto b : bytes) out = (out << 8) | b;
  return out;
}

}  // namespace

struct RosterKeeper::Shared : std::enable_shared_from_this<Shared> {
  agree::Agreement& _agreement;
  agree::Registers _registers;
  std::string _space;
  identity::NodeId _self;
  Proposal _own;
  Members _members;
  Options _options;
  std::atomic<bool> alive{true};

  Shared(agree::Agreement& agreement, const agree::Registers& registers, std::string space, identity::NodeId self, Proposal own, Members members,
         Options options)
      : _agreement(agreement),
        _registers(registers),
        _space(std::move(space)),
        _self(self),
        _own(std::move(own)),
        _members(std::move(members)),
        _options(options) {}

  using Done = std::function<void(RosterOutcome)>;
  using Executor = boost::asio::any_io_executor;

  static void finish(const Executor& executor, Done done, RosterOutcome out) {
    boost::asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }
  // The outcome is taken by reference, and moved from only in here: callers build `why` out of the same outcome, and
  // the order a call's arguments are made in is the compiler's (gcc makes the last first on x86-64).
  static RosterOutcome failed(std::string why, agree::Outcome&& outcome = {}) {
    RosterOutcome out;
    out.why = std::move(why);
    out.outcome = std::move(outcome);
    return out;
  }
  // Whether the keeper is gone, telling the call so if it is.
  bool ended(const Executor& executor, Done& done) {
    if (alive.load()) return false;
    finish(executor, std::move(done), failed("the roster keeper ended before the call did"));
    return true;
  }

  // A strict read of `name` that works from outside its slot's set too: a compare-and-set expecting an empty value,
  // which no register here ever holds, so it declines with what stands, read from a majority. `read` is given the
  // value (none: absent), or none and the outcome when it could not be read.
  void read_name(agree::Name name, std::chrono::milliseconds deadline, const Executor& executor,
                 std::function<void(std::optional<std::optional<agree::Bytes>>, agree::Outcome)> read) {
    _registers.apply(agree::RegisterOp::compare_and_set(std::move(name), agree::Bytes{}, agree::Bytes{}), deadline, executor,
                     [read = std::move(read)](agree::Outcome outcome) {
                       if (outcome.declined && outcome.values.size() == 1) {
                         auto value = outcome.values[0];
                         return read(std::optional<std::optional<agree::Bytes>>(std::move(value)), std::move(outcome));
                       }
                       read(std::nullopt, std::move(outcome));
                     });
  }

  // The roster as read: `got` is told it decoded (none: not founded), or the call ends saying why not.
  void read_roster(std::chrono::milliseconds deadline, const Executor& executor, Done done,
                   std::function<void(std::optional<Roster>, std::optional<agree::Bytes>, agree::Outcome, Done)> got) {
    auto self_ = shared_from_this();
    read_name(
        name_of(roster_name), deadline, executor,
        [self_, executor, done = std::move(done), got = std::move(got)](std::optional<std::optional<agree::Bytes>> value, agree::Outcome outcome) mutable {
          if (self_->ended(executor, done)) return;
          if (!value) return finish(executor, std::move(done), failed("the roster could not be read: " + outcome.why, std::move(outcome)));
          if (!*value) return got(std::nullopt, std::nullopt, std::move(outcome), std::move(done));
          try {
            auto roster = decode(**value);
            got(std::move(roster), std::move(*value), std::move(outcome), std::move(done));
          } catch (const net::DecodeError& error) {
            finish(executor, std::move(done), failed(std::string("the roster could not be decoded: ") + error.what(), std::move(outcome)));
          }
        });
  }

  // Writes `next` over `expected` (none: absent). Committed: done and changed. Declined: `declined` is given what stands.
  void write_roster(std::optional<agree::Bytes> expected, const Roster& next, std::chrono::milliseconds deadline, const Executor& executor, Done done,
                    std::function<void(std::optional<agree::Bytes>, agree::Outcome, Done)> declined) {
    auto self_ = shared_from_this();
    _registers.apply(agree::RegisterOp::compare_and_set(name_of(roster_name), std::move(expected), encode(next)), deadline, executor,
                     [self_, executor, next, done = std::move(done), declined = std::move(declined)](agree::Outcome outcome) mutable {
                       if (outcome.committed) {
                         RosterOutcome out;
                         out.done = true;
                         out.changed = true;
                         out.roster = next;
                         out.outcome = std::move(outcome);
                         return finish(executor, std::move(done), std::move(out));
                       }
                       if (self_->ended(executor, done)) return;
                       if (outcome.declined && outcome.values.size() == 1) {
                         auto standing = outcome.values[0];
                         return declined(std::move(standing), std::move(outcome), std::move(done));
                       }
                       finish(executor, std::move(done), failed("the roster was not written: " + outcome.why, std::move(outcome)));
                     });
  }

  static RosterOutcome standing(Roster roster, agree::Outcome outcome) {
    RosterOutcome out;
    out.done = true;
    out.roster = std::move(roster);
    out.outcome = std::move(outcome);
    return out;
  }

  void join_on(std::optional<Roster> roster, std::optional<agree::Bytes> bytes, agree::Outcome outcome, int tries, std::chrono::milliseconds deadline,
               const Executor& executor, Done done) {
    if (!roster) return finish(executor, std::move(done), failed("no roster is founded yet to join", std::move(outcome)));
    const auto* member = roster->find(_self);
    if (member && member->state != MemberState::retired) return finish(executor, std::move(done), standing(std::move(*roster), std::move(outcome)));
    if (_options.refuse_mixed_weights) {
      for (const auto& other : roster->members) {
        if (other.id == _self || other.state == MemberState::retired || other.weight_source == _own.weight_source) continue;
        return finish(
            executor, std::move(done),
            failed("this node's weight source differs from member " + identity::to_string(other.id) + "'s, and mixed weights are refused", std::move(outcome)));
      }
    }
    if (tries >= max_tries) return finish(executor, std::move(done), failed("the roster kept changing under the join", std::move(outcome)));
    std::optional<Roster> next;
    try {
      next = joined(*roster, Joining{_self, _own.weight, _own.domain, _own.weight_source});
    } catch (const std::invalid_argument& error) {
      return finish(executor, std::move(done), failed(std::string("this node cannot join the roster: ") + error.what(), std::move(outcome)));
    }
    auto self_ = shared_from_this();
    write_roster(
        std::move(bytes), *next, deadline, executor, std::move(done),
        [self_, tries, deadline, executor](std::optional<agree::Bytes> now, agree::Outcome refusal, Done reply) mutable {
          self_->decoded_then(
              std::move(now), std::move(refusal), executor, std::move(reply),
              [self_, tries, deadline, executor](std::optional<Roster> held, std::optional<agree::Bytes> held_bytes, agree::Outcome seen, Done answer) {
                self_->join_on(std::move(held), std::move(held_bytes), std::move(seen), tries + 1, deadline, executor, std::move(answer));
              });
        });
  }

  // A value a decline carried, decoded for `then`; one that does not decode ends the call.
  static void decoded_then(std::optional<agree::Bytes> bytes, agree::Outcome outcome, const Executor& executor, Done done,
                           const std::function<void(std::optional<Roster>, std::optional<agree::Bytes>, agree::Outcome, Done)>& then) {
    if (!bytes) return then(std::nullopt, std::nullopt, std::move(outcome), std::move(done));
    try {
      auto roster = decode(*bytes);
      then(std::move(roster), std::move(bytes), std::move(outcome), std::move(done));
    } catch (const net::DecodeError& error) {
      finish(executor, std::move(done), failed(std::string("the roster could not be decoded: ") + error.what(), std::move(outcome)));
    }
  }

  void move_onto(Roster roster, std::vector<identity::NodeId> target, agree::ReplicaSet from, bool retried, std::chrono::milliseconds deadline,
                 const Executor& executor, Done done) {
    if (from.nodes == target) return finish(executor, std::move(done), standing(std::move(roster), {}));
    auto self_ = shared_from_this();
    _agreement.transfer(_space, 0, from.nodes, from.version, target, from.version + 1, deadline, executor,
                        [self_, roster = std::move(roster), target, retried, deadline, executor, done = std::move(done)](agree::Outcome outcome) mutable {
                          if (outcome.committed) {
                            // Read through the facade, so it learns the set from the old one's refusal, and the move is seen.
                            return self_->read_name(name_of(roster_name), deadline, executor,
                                                    [self_, roster = std::move(roster), executor, done = std::move(done), moved = std::move(outcome)](
                                                        std::optional<std::optional<agree::Bytes>>, agree::Outcome) mutable {
                                                      RosterOutcome out = standing(std::move(roster), std::move(moved));
                                                      out.changed = true;
                                                      finish(executor, std::move(done), std::move(out));
                                                    });
                          }
                          if (self_->ended(executor, done)) return;
                          if (outcome.serving && outcome.serving->nodes == target)
                            return finish(executor, std::move(done), standing(std::move(roster), std::move(outcome)));
                          if (outcome.serving && !retried) {
                            auto now = *outcome.serving;
                            return self_->move_onto(std::move(roster), std::move(target), std::move(now), true, deadline, executor, std::move(done));
                          }
                          finish(executor, std::move(done), failed("the roster space was not moved onto the roster's set: " + outcome.why, std::move(outcome)));
                        });
  }

  void acknowledge_over(std::optional<agree::Bytes> expected, uint64_t sequence, int tries, std::chrono::milliseconds deadline, const Executor& executor,
                        Done done) {
    auto self_ = shared_from_this();
    _registers.apply(agree::RegisterOp::compare_and_set(served_name(_self), std::move(expected), encode_sequence(sequence)), deadline, executor,
                     [self_, sequence, tries, deadline, executor, done = std::move(done)](agree::Outcome outcome) mutable {
                       if (outcome.committed) {
                         RosterOutcome out;
                         out.done = true;
                         out.changed = true;
                         out.sequence = sequence;
                         out.outcome = std::move(outcome);
                         return finish(executor, std::move(done), std::move(out));
                       }
                       if (self_->ended(executor, done)) return;
                       if (!outcome.declined || outcome.values.size() != 1)
                         return finish(executor, std::move(done), failed("the served sequence was not written: " + outcome.why, std::move(outcome)));
                       auto standing = outcome.values[0];
                       const auto held = standing ? decode_sequence(*standing) : std::optional<uint64_t>(0);
                       if (!held) return finish(executor, std::move(done), failed("the served register holds what is not a sequence", std::move(outcome)));
                       if (*held >= sequence) {
                         RosterOutcome out;
                         out.done = true;
                         out.sequence = *held;
                         out.outcome = std::move(outcome);
                         return finish(executor, std::move(done), std::move(out));
                       }
                       if (tries + 1 >= max_tries)
                         return finish(executor, std::move(done), failed("the served register kept changing under the acknowledgement", std::move(outcome)));
                       self_->acknowledge_over(std::move(standing), sequence, tries + 1, deadline, executor, std::move(done));
                     });
  }
};

RosterKeeper::RosterKeeper(agree::Agreement& agreement, const agree::Registers& registers, std::string space, identity::NodeId self, Proposal own,
                           Members members, Options options) {
  if (space.empty()) throw std::invalid_argument("a roster keeper needs the space its registers are of");
  if (!members) throw std::invalid_argument("a roster keeper needs a members function");
  if (options.max_set == 0) throw std::invalid_argument("a roster keeper's set holds at least one member");
  _shared = std::make_shared<Shared>(agreement, registers, std::move(space), self, std::move(own), std::move(members), options);
}

RosterKeeper::~RosterKeeper() { stop(); }

void RosterKeeper::stop() { _shared->alive.store(false); }

void RosterKeeper::read(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  _shared->read_roster(deadline, executor, std::move(done),
                       [executor](std::optional<Roster> roster, std::optional<agree::Bytes>, agree::Outcome outcome, Shared::Done reply) {
                         RosterOutcome out;
                         out.done = true;
                         out.roster = std::move(roster);
                         out.outcome = std::move(outcome);
                         Shared::finish(executor, std::move(reply), std::move(out));
                       });
}

void RosterKeeper::found(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  auto shared = _shared;
  shared->read_roster(
      deadline, executor, std::move(done),
      [shared, deadline, executor](std::optional<Roster> roster, std::optional<agree::Bytes>, agree::Outcome outcome, Shared::Done reply) {
        if (roster) return Shared::finish(executor, std::move(reply), Shared::standing(std::move(*roster), std::move(outcome)));
        std::vector<Joining> founding{Joining{shared->_self, shared->_own.weight, shared->_own.domain, shared->_own.weight_source}};
        // A member recovering its roster store advertises its proposal, so its peers serve it the space, and is passed
        // over until it has recovered: what it would found from is what it is still fetching.
        std::string waiting, recovering;
        for (const auto& candidate : shared->_members()) {
          if (candidate.recovering) {
            if (candidate.id == shared->_self)
              return Shared::finish(
                  executor, std::move(reply),
                  Shared::failed("this node is recovering its roster store from its peers: it founds nothing until it has", std::move(outcome)));
            recovering += (recovering.empty() ? "" : ", ") + identity::to_string(candidate.id);
            continue;
          }
          if (candidate.id == shared->_self) continue;
          if (!candidate.proposal) {
            waiting += (waiting.empty() ? "" : ", ") + identity::to_string(candidate.id);
            continue;
          }
          founding.push_back(Joining{candidate.id, candidate.proposal->weight, candidate.proposal->domain, candidate.proposal->weight_source});
        }
        if (!waiting.empty() || !recovering.empty()) {
          std::string why = "the roster waits for members";
          if (!waiting.empty()) why += " to propose themselves: " + waiting;
          if (!recovering.empty()) why += std::string(waiting.empty() ? "" : ";") + " recovering their roster store: " + recovering;
          return Shared::finish(executor, std::move(reply), Shared::failed(why, std::move(outcome)));
        }
        Roster first;
        try {
          first = founded(founding);
        } catch (const std::invalid_argument& error) {
          return Shared::finish(executor, std::move(reply), Shared::failed(std::string("the roster cannot be founded: ") + error.what(), std::move(outcome)));
        }
        shared->write_roster(std::nullopt, first, deadline, executor, std::move(reply),
                             [executor](std::optional<agree::Bytes> now, agree::Outcome refusal, Shared::Done answer) {
                               Shared::decoded_then(
                                   std::move(now), std::move(refusal), executor, std::move(answer),
                                   [executor](std::optional<Roster> standing_roster, std::optional<agree::Bytes>, agree::Outcome seen, Shared::Done last) {
                                     if (!standing_roster)
                                       return Shared::finish(executor, std::move(last),
                                                             Shared::failed("the founding was declined, and no standing_roster stands", std::move(seen)));
                                     Shared::finish(executor, std::move(last), Shared::standing(std::move(*standing_roster), std::move(seen)));
                                   });
                             });
      });
}

void RosterKeeper::join(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  auto shared = _shared;
  shared->read_roster(
      deadline, executor, std::move(done),
      [shared, deadline, executor](std::optional<Roster> roster, std::optional<agree::Bytes> bytes, agree::Outcome outcome, Shared::Done reply) {
        shared->join_on(std::move(roster), std::move(bytes), std::move(outcome), 0, deadline, executor, std::move(reply));
      });
}

void RosterKeeper::place(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RosterOutcome)> done) {
  auto shared = _shared;
  shared->read_roster(deadline, executor, std::move(done),
                      [shared, deadline, executor](std::optional<Roster> roster, std::optional<agree::Bytes>, agree::Outcome outcome, Shared::Done reply) {
                        if (!roster)
                          return Shared::finish(executor, std::move(reply), Shared::failed("no roster is founded yet to place by", std::move(outcome)));
                        auto target = roster_set(*roster, shared->_options.max_set);
                        if (target.empty())
                          return Shared::finish(executor, std::move(reply), Shared::failed("the roster has no member to serve it", std::move(outcome)));
                        auto from = shared->_registers.serving(0);
                        shared->move_onto(std::move(*roster), std::move(target), std::move(from), false, deadline, executor, std::move(reply));
                      });
}

void RosterKeeper::acknowledge(uint64_t sequence, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                               std::function<void(RosterOutcome)> done) {
  _shared->acknowledge_over(std::nullopt, sequence, 0, deadline, executor, std::move(done));
}

void RosterKeeper::acknowledged(const identity::NodeId& node, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                std::function<void(RosterOutcome)> done) {
  auto shared = _shared;
  shared->read_name(
      served_name(node), deadline, executor,
      [shared, executor, done = std::move(done)](std::optional<std::optional<agree::Bytes>> value, agree::Outcome outcome) mutable {
        if (shared->ended(executor, done)) return;
        if (!value)
          return Shared::finish(executor, std::move(done), Shared::failed("the served register could not be read: " + outcome.why, std::move(outcome)));
        const auto held = *value ? decode_sequence(**value) : std::optional<uint64_t>(0);
        if (!held) return Shared::finish(executor, std::move(done), Shared::failed("the served register holds what is not a sequence", std::move(outcome)));
        RosterOutcome out;
        out.done = true;
        out.sequence = *held;
        out.outcome = std::move(outcome);
        Shared::finish(executor, std::move(done), std::move(out));
      });
}

}  // namespace dannan::placement
