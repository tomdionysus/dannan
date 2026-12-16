//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The prefix guard through Agreement (TODO/2026-12-13-0.16.0-design.md section 5c): a change made only if nothing under
// a prefix changed since a revision, and the read that gives the revision. The protocol's own rules are
// agree_caspaxos_test.cpp's, the revision's agree_prefix_test.cpp's.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <map>
#include <set>

#include "dannan/agree/agreement.h"
#include "dannan/agree/prefix.h"
#include "dannan/agree/transaction.h"
#include "dannan/agree/wire.h"
#include "dannan/test/fixtures/sim/agreement.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;
using test::sim::Cluster;
using test::sim::NetworkFaults;
using test::sim::World;

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

constexpr Slot slot = 0;
constexpr Slot record_slot = 2;

// Nodes 0 to 2 are the set, whose members alone may propose; node 3, outside it, may read.
struct Prefixed {
  World world{23};
  Cluster cluster{world, 4, NetworkFaults{}, true, 3};
  static constexpr size_t proposer = 0;
  static constexpr size_t outsider = 3;

  std::optional<Outcome> await(const std::optional<Outcome>& out) {
    world.run_until([&] { return out.has_value(); }, 60'000'000);
    EXPECT_TRUE(out.has_value());
    return out;
  }
  void begin_set(const Name& name, std::optional<Bytes> value, std::optional<Outcome>& out, size_t by = 0, Slot at = slot) {
    cluster.agreement(by).change(
        Cluster::space, at, {name}, cluster.genesis().nodes, Cluster::genesis_version,
        [value](std::span<const std::optional<Bytes>>) { return Changed{{value}, {}, {}, false}; }, {}, 5000ms, world.io.get_executor(),
        [&out](Outcome o) { out = std::move(o); });
  }
  Outcome set(std::string_view name, std::optional<Bytes> value, size_t by = 0) {
    std::optional<Outcome> out;
    begin_set(bytes(name), std::move(value), out, by);
    const auto told = await(out).value_or(Outcome{});
    EXPECT_TRUE(told.committed) << told.why;
    return told;
  }
  std::optional<Bytes> get(std::string_view name) {
    std::optional<Outcome> out;
    cluster.agreement(1).read(Cluster::space, slot, {bytes(name)}, cluster.genesis().nodes, Cluster::genesis_version, {}, 5000ms, world.io.get_executor(),
                              [&](Outcome o) { out = std::move(o); });
    const auto told = await(out).value_or(Outcome{});
    EXPECT_TRUE(told.committed) << told.why;
    return told.values.empty() ? std::nullopt : told.values.at(0);
  }
  void forget(std::string_view name) {
    std::optional<Outcome> out;
    cluster.agreement(0).forget(Cluster::space, slot, {bytes(name)}, cluster.genesis().nodes, Cluster::genesis_version, 5000ms, world.io.get_executor(),
                                [&](Outcome o) { out = std::move(o); });
    const auto told = await(out).value_or(Outcome{});
    EXPECT_TRUE(told.forgotten) << told.why;
  }
  void written_and_forgotten(std::string_view name) {
    set(name, bytes("was"));
    set(name, std::nullopt);
    forget(name);
  }
  void begin_read(std::string_view prefix, std::optional<Outcome>& out, size_t by = 1, std::chrono::milliseconds deadline = 5000ms) {
    cluster.agreement(by).read_prefix(Cluster::space, slot, bytes(prefix), cluster.genesis().nodes, Cluster::genesis_version, deadline, world.io.get_executor(),
                                      [&out](Outcome o) { out = std::move(o); });
  }
  Outcome try_read(std::string_view prefix, size_t by = 1, std::chrono::milliseconds deadline = 5000ms) {
    std::optional<Outcome> out;
    begin_read(prefix, out, by, deadline);
    return await(out).value_or(Outcome{});
  }
  Bytes revision(std::string_view prefix, size_t by = 1) {
    const auto out = try_read(prefix, by);
    EXPECT_TRUE(out.committed) << out.why;
    EXPECT_FALSE(out.prefix_revision.empty());
    return out.prefix_revision;
  }
  void begin_guarded(std::string_view name, std::string_view value, std::string_view prefix, Bytes revision, std::optional<Outcome>& out, size_t by = proposer,
                     std::vector<Guard> guards = {}, std::chrono::milliseconds deadline = 5000ms) {
    cluster.agreement(by).change(
        Cluster::space, slot, {bytes(name)}, std::move(guards), PrefixGuard{bytes(prefix), std::move(revision)}, cluster.genesis().nodes,
        Cluster::genesis_version, [next = bytes(value)](std::span<const std::optional<Bytes>>) { return Changed{{next}, {}, {}, false}; }, {}, deadline,
        world.io.get_executor(), [&out](Outcome o) { out = std::move(o); });
  }
  Outcome guarded(std::string_view name, std::string_view value, std::string_view prefix, Bytes revision, size_t by = proposer, std::vector<Guard> guards = {},
                  std::chrono::milliseconds deadline = 5000ms) {
    std::optional<Outcome> out;
    begin_guarded(name, value, prefix, std::move(revision), out, by, std::move(guards), deadline);
    return await(out).value_or(Outcome{});
  }
  // `k` refused by the guard on `p/` at `revision`, and then made at the revision the refusal told.
  void refused_then_made(const Bytes& revision) {
    const auto out = guarded("k", "v", "p/", revision);
    EXPECT_FALSE(out.committed);
    EXPECT_TRUE(out.guard_failed) << out.why;
    EXPECT_TRUE(out.prefix_failed) << out.why;
    EXPECT_FALSE(out.guard_held);
    EXPECT_FALSE(out.unknown);
    EXPECT_NE(out.prefix_revision, revision);
    EXPECT_FALSE(get("k"));
    EXPECT_EQ(this->revision("p/"), out.prefix_revision);
    const auto again = guarded("k", "v", "p/", out.prefix_revision);
    EXPECT_TRUE(again.committed) << again.why;
    EXPECT_EQ(get("k"), bytes("v"));
  }
  // A transaction's intent laid on `name`, its record in `state`.
  void intend(std::string_view name, TxnState state, std::optional<Ballot> base = std::nullopt) {
    identity::NodeId owner;
    owner.bytes.fill(7);
    const auto id = TxnId::of(100, owner, owner);
    TxnRecord record;
    record.state = state;
    record.expiry_stamp = state == TxnState::pending ? UINT64_MAX : 100;
    if (state == TxnState::committed) {
      record.commit_stamp = 50;
      record.slots = {slot};
      record.names = {{bytes(name)}};
      record.values = {{bytes("theirs")}};
    }
    std::optional<Outcome> out;
    begin_set(record_name(id), encode_record(record), out, 0, record_slot);
    EXPECT_TRUE(await(out).value_or(Outcome{}).committed);
    set(name, encode_intent(Intent{id, record_slot, bytes("one"), base}));
  }
  size_t crossed(net::MessageType type) const {
    return static_cast<size_t>(std::count_if(cluster.crossed.begin(), cluster.crossed.end(), [&](const auto& each) { return each.type == type; }));
  }
};

TEST(PrefixGuardedChange, AReadTellsEveryNameUnderThePrefixWithTheVersionItWasWrittenAt) {
  Prefixed p;
  const auto b = p.set("p/b", bytes("2"));
  const auto a = p.set("p/a", bytes("1"));
  p.set("p", bytes("beside"));
  p.set("q/a", bytes("beside"));
  const auto out = p.try_read("p/");
  ASSERT_TRUE(out.committed) << out.why;
  EXPECT_EQ(out.names, (std::vector<Name>{bytes("p/a"), bytes("p/b")}));
  EXPECT_EQ(out.changed_at, (std::vector<Ballot>{a.changed_at.at(0), b.changed_at.at(0)}));
  EXPECT_TRUE(out.values.empty());
  EXPECT_FALSE(out.prefix_revision.empty());
  EXPECT_EQ(p.revision("p/", 0), out.prefix_revision) << "whoever reads it";
  EXPECT_EQ(p.revision("p/", Prefixed::outsider), out.prefix_revision);
  EXPECT_EQ(p.try_read("").names.size(), 4u);
}

TEST(PrefixGuardedChange, AClearedNameIsToldUntilItIsForgotten) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto cleared = p.set("p/a", std::nullopt);
  const auto before = p.try_read("p/");
  EXPECT_EQ(before.names, (std::vector<Name>{bytes("p/a")}));
  EXPECT_EQ(before.changed_at, (std::vector<Ballot>{cleared.changed_at.at(0)}));
  p.forget("p/a");
  const auto after = p.try_read("p/");
  EXPECT_TRUE(after.names.empty());
  EXPECT_NE(after.prefix_revision, before.prefix_revision);
}

TEST(PrefixGuardedChange, CommitsWhileNothingUnderThePrefixChanged) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  for (const size_t by : {Prefixed::proposer, size_t{2}}) {
    const auto out = p.guarded("k", "v", "p/", read, by);
    EXPECT_TRUE(out.committed) << out.why;
    EXPECT_FALSE(out.guard_failed);
    EXPECT_FALSE(out.prefix_failed);
  }
  EXPECT_EQ(p.get("p/a"), bytes("1"));
  EXPECT_EQ(p.revision("p/"), read);
}

// No name under it yet: the guard holds until one is created.
TEST(PrefixGuardedChange, APrefixWithNoNameIsGuardedAgainstOneCreated) {
  Prefixed p;
  const auto read = p.revision("p/");
  ASSERT_TRUE(p.guarded("j", "v", "p/", read).committed);
  p.set("p/new", bytes("1"));
  p.refused_then_made(read);
}

TEST(PrefixGuardedChange, RefusedOnceANameUnderThePrefixWasWrittenClearedOrCreated) {
  const std::map<std::string, std::function<void(Prefixed&)>> changes{
      {"written", [](Prefixed& p) { p.set("p/a", bytes("2")); }},
      {"cleared", [](Prefixed& p) { p.set("p/a", std::nullopt); }},
      {"created", [](Prefixed& p) { p.set("p/b", bytes("2")); }},
      {"created, cleared and forgotten", [](Prefixed& p) { p.written_and_forgotten("p/b"); }},
  };
  for (const auto& [what, change] : changes) {
    SCOPED_TRACE(what);
    Prefixed p;
    p.set("p/a", bytes("1"));
    const auto read = p.revision("p/");
    change(p);
    p.refused_then_made(read);
  }
}

// A value written as it was keeps the version that last altered it, as for a named guard.
TEST(PrefixGuardedChange, ANameWrittenWithTheValueItHasFailsNoGuard) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.set("p/a", bytes("1"));
  EXPECT_EQ(p.revision("p/"), read);
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_TRUE(out.committed) << out.why;
}

TEST(PrefixGuardedChange, ANameBesideThePrefixFailsNoGuard) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.set("p", bytes("2"));
  p.set("p0", bytes("2"));
  p.set("a", bytes("2"));
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_TRUE(out.committed) << out.why;
}

// Told in the contract: a forget anywhere in the slot moves the revision, and the guard then fails once.
TEST(PrefixGuardedChange, AForgetBesideThePrefixFailsTheGuardOnce) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.written_and_forgotten("q");
  p.refused_then_made(read);
}

TEST(PrefixGuardedChange, TheNameChangedMayBeUnderThePrefix) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  ASSERT_TRUE(p.guarded("p/b", "mine", "p/", read).committed);
  const auto out = p.guarded("p/b", "again", "p/", read);
  EXPECT_FALSE(out.committed);
  EXPECT_TRUE(out.prefix_failed) << out.why;
  EXPECT_EQ(p.get("p/b"), bytes("mine"));
}

// Its first accept is taken by its own acceptor alone: the retry finds that, and it is not a change by another.
TEST(PrefixGuardedChange, ARetryIsNotRefusedForItsOwnEarlierAccept) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  std::set<size_t> refusing{1, 2};
  p.cluster.refused = [&](size_t to, net::MessageType type) -> std::optional<net::Message> {
    if (type == net::message::agree_accept && refusing.erase(to)) return net::error_reply(503, "unavailable", "not now");
    return std::nullopt;
  };
  const auto out = p.guarded("p/b", "mine", "p/", read, 0);
  EXPECT_TRUE(refusing.empty());
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.prefix_failed);
  EXPECT_GT(out.attempts, 1u);
  EXPECT_EQ(p.get("p/b"), bytes("mine"));
}

TEST(PrefixGuardedChange, APrefixAndANamedGuardMustBothHold) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto named = p.set("p", bytes("1"));
  const Guard guard{bytes("p"), named.changed_at.at(0)};
  const auto read = p.revision("p/");
  ASSERT_TRUE(p.guarded("k", "both", "p/", read, Prefixed::proposer, {guard}).committed);

  const auto changed = p.set("p", bytes("2"));
  const auto by_name = p.guarded("k", "no", "p/", read, Prefixed::proposer, {guard});
  EXPECT_FALSE(by_name.committed);
  EXPECT_TRUE(by_name.guard_failed) << by_name.why;
  EXPECT_FALSE(by_name.prefix_failed);
  EXPECT_EQ(by_name.guard_values, (std::vector<std::optional<Bytes>>{bytes("2")}));

  p.set("p/a", bytes("2"));
  const auto by_prefix = p.guarded("k", "no", "p/", read, Prefixed::proposer, {Guard{bytes("p"), changed.changed_at.at(0)}});
  EXPECT_FALSE(by_prefix.committed);
  EXPECT_TRUE(by_prefix.prefix_failed) << by_prefix.why;
  EXPECT_EQ(by_prefix.guard_values, (std::vector<std::optional<Bytes>>{bytes("2")})) << "the named guards are told too";
  EXPECT_EQ(by_prefix.prefix_revision, p.revision("p/"));
  EXPECT_EQ(p.get("k"), bytes("both"));
}

// A majority with the one that lags answers two revisions: what each holds is asked for, and the guard is judged on the newest.
TEST(PrefixGuardedChange, AReplicaBehindIsComparedNotTakenForAChange) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  p.cluster.block(0, 2);
  p.set("p/a", bytes("2"));
  p.set("p/b", bytes("2"));
  p.cluster.unblock_all();
  p.cluster.block(1, 2);
  const auto read = p.revision("p/");
  p.cluster.unblock_all();
  p.cluster.block(Prefixed::proposer, 1);
  p.cluster.recording = true;
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_EQ(p.crossed(net::message::agree_prefix), 1u) << "the proposer's own acceptor is asked without the network";
}

TEST(PrefixGuardedChange, WhereEveryRevisionIsTheGuardsNoNameIsAskedFor) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.world.run_until([] { return false; }, 100);
  p.cluster.recording = true;
  ASSERT_TRUE(p.guarded("k", "v", "p/", read).committed);
  EXPECT_EQ(p.crossed(net::message::agree_prefix), 0u);
}

// The one that differs does not tell what it holds: the attempt ends and another is made, until it does.
TEST(PrefixGuardedChange, AReplicaThatDoesNotTellWhatItHoldsIsAskedAgain) {
  // What is sent in place of the first answers: none, the answer as it is.
  const std::map<std::string, std::function<std::optional<net::Bytes>(const net::Bytes&, size_t)>> broken{
      {"no answer that decodes", [](const net::Bytes&, size_t nth) { return nth == 0 ? std::optional(net::Bytes{1}) : std::nullopt; }},
      {"a page with more to come and nothing in it",
       [](const net::Bytes& sent, size_t nth) -> std::optional<net::Bytes> {
         if (nth != 0) return std::nullopt;
         auto page = decode_prefix_answer(sent);
         page.held.entries.clear();
         page.more = true;
         return encode(page);
       }},
      {"a second page that goes no further than the first",
       [first = std::make_shared<net::Bytes>()](const net::Bytes& sent, size_t nth) -> std::optional<net::Bytes> {
         if (nth > 1) return std::nullopt;
         if (nth == 0) {
           auto page = decode_prefix_answer(sent);
           page.more = true;
           *first = encode(page);
         }
         return *first;
       }},
  };
  for (const auto& [what, answer] : broken) {
    SCOPED_TRACE(what);
    Prefixed p;
    p.set("p/a", bytes("1"));
    p.cluster.block(0, 2);
    p.set("p/a", bytes("2"));
    p.cluster.unblock_all();
    p.cluster.block(1, 2);
    const auto read = p.revision("p/");
    p.cluster.unblock_all();
    p.cluster.block(Prefixed::proposer, 1);
    size_t times = 0;
    p.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes sent) {
      if (type != net::message::agree_prefix || to != 2) return sent;
      return answer(sent, times++).value_or(sent);
    };
    const auto out = p.guarded("k", "v", "p/", read);
    EXPECT_TRUE(out.committed) << out.why;
    EXPECT_GT(out.attempts, 1u);
    EXPECT_GT(times, 1u);
  }
}

// Taken by one replica before the revision was read, unseen by the read, and completed after: a later ballot than any read would
// pass it, and the revision does not.
TEST(PrefixGuardedChange, AChangeAcceptedBeforeTheReadAndCompletedAfterItFailsTheGuard) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  bool held = false;
  p.cluster.holding = [&](size_t from, size_t, net::MessageType type) {
    held = held || (from == 2 && type == net::message::agree_accept);
    return from == 2 && held;
  };
  std::optional<Outcome> late;
  p.begin_set(bytes("p/late"), bytes("1"), late, 2);
  p.world.run_until([&] { return held && p.cluster.store(2).state(slot, bytes("p/late")).value_or(AcceptorState{}).has_value; }, 4'000'000);
  ASSERT_TRUE(held);
  p.cluster.block(1, 2);
  const auto read = p.try_read("p/");
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_EQ(read.names, (std::vector<Name>{bytes("p/a")}));
  p.cluster.unblock_all();
  p.cluster.holding = nullptr;
  p.cluster.release(2, 0);
  p.cluster.release(2, 1);
  ASSERT_TRUE(p.await(late).value_or(Outcome{}).committed);
  p.refused_then_made(read.prefix_revision);
}

// The read sees what one replica alone has taken: it is completed first, or the revision would name a change that may never be.
TEST(PrefixGuardedChange, AReadCompletesWhatFewerThanAMajorityTook) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  bool held = false;
  p.cluster.holding = [&](size_t from, size_t, net::MessageType type) {
    held = held || (from == 2 && type == net::message::agree_accept);
    return from == 2 && held;
  };
  std::optional<Outcome> late;
  p.begin_set(bytes("p/late"), bytes("1"), late, 2);
  p.world.run_until([&] { return held && p.cluster.store(2).state(slot, bytes("p/late")).value_or(AcceptorState{}).has_value; }, 4'000'000);
  ASSERT_TRUE(held);
  p.cluster.block(1, 0);
  const auto read = p.try_read("p/");
  ASSERT_TRUE(read.committed) << read.why;
  EXPECT_GT(read.attempts, 1u);
  EXPECT_EQ(read.names, (std::vector<Name>{bytes("p/a"), bytes("p/late")}));
  EXPECT_EQ(p.cluster.store(1).state(slot, bytes("p/late")).value_or(AcceptorState{}).changed_at, read.changed_at.at(1));
  p.cluster.unblock_all();
  const auto out = p.guarded("k", "v", "p/", read.prefix_revision);
  EXPECT_TRUE(out.committed) << out.why;
}

// What failed the guard was taken by one replica alone, and the read that settles it never meets it: the revision is the guard's
// still, so the change is made again and not refused.
TEST(PrefixGuardedChange, AChangeThatNeverWasFailsNoGuard) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  bool held = false;
  p.cluster.holding = [&](size_t from, size_t, net::MessageType type) {
    held = held || (from == 2 && type == net::message::agree_accept);
    return from == 2 && held;
  };
  std::optional<Outcome> late;
  p.begin_set(bytes("p/late"), bytes("1"), late, 2);
  p.world.run_until([&] { return held && p.cluster.store(2).state(slot, bytes("p/late")).value_or(AcceptorState{}).has_value; }, 4'000'000);
  ASSERT_TRUE(held);
  // Prepared at nodes 0 and 2, and read at nodes 0 and 1.
  p.cluster.block(Prefixed::proposer, 1);
  bool compared = false;
  p.cluster.altered = [&](size_t to, net::MessageType type, net::Bytes sent) {
    if (type == net::message::agree_prefix && to == 2 && !compared) {
      compared = true;
      p.cluster.unblock_all();
      p.cluster.block(Prefixed::proposer, 2);
    }
    return sent;
  };
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_TRUE(compared);
  EXPECT_TRUE(out.committed) << out.why;
  EXPECT_FALSE(out.guard_failed);
  EXPECT_FALSE(out.prefix_failed);
  EXPECT_GT(out.attempts, 1u);
}

// A name created between the guard's check and its accept: the accept is refused wherever the creation was prepared. The
// proposer's own acceptor took it before, so the change is told unknown, and the next strict read settles it.
struct CreatedBetween : Prefixed {
  Outcome told;
  CreatedBetween() {
    set("p/a", bytes("1"));
    const auto read = revision("p/");
    std::set<size_t> accepts;
    cluster.holding = [&](size_t from, size_t to, net::MessageType type) {
      if (from != proposer) return false;
      if (type == net::message::agree_accept) accepts.insert(to);
      return accepts.contains(to);
    };
    std::optional<Outcome> out;
    begin_guarded("k", "v", "p/", read, out);
    world.run_until([&] { return accepts.size() >= 2; }, 4'000'000);
    EXPECT_EQ(accepts, (std::set<size_t>{1, 2}));
    // At nodes 1 and 2 alone: the proposer's own acceptor hears nothing of it.
    cluster.block(1, proposer);
    set("p/new", bytes("1"), 1);
    cluster.unblock_all();
    cluster.holding = nullptr;
    for (const size_t to : {size_t{1}, size_t{2}}) cluster.release(proposer, to);
    told = await(out).value_or(Outcome{});
    EXPECT_FALSE(told.committed);
    EXPECT_TRUE(told.prefix_failed) << told.why;
    EXPECT_TRUE(told.unknown);
  }
};

TEST(PrefixGuardedChange, ANameCreatedBetweenThePrepareAndTheAcceptFailsTheGuard) {
  CreatedBetween p;
  EXPECT_EQ(p.told.prefix_revision, p.revision("p/"));
  // Read without the proposer: never made, whoever reads after.
  p.cluster.block(1, Prefixed::proposer);
  EXPECT_FALSE(p.get("k"));
  p.cluster.unblock_all();
  p.cluster.block(1, 2);
  EXPECT_FALSE(p.get("k"));
}

TEST(PrefixGuardedChange, AnAcceptTakenBeforeANameWasCreatedIsMadeWhereAReadFindsIt) {
  CreatedBetween p;
  // Read with the proposer: made, ordered before the creation that refused it, whoever reads after.
  p.cluster.block(1, 2);
  EXPECT_EQ(p.get("k"), bytes("v"));
  p.cluster.unblock_all();
  p.cluster.block(1, Prefixed::proposer);
  EXPECT_EQ(p.get("k"), bytes("v"));
}

TEST(PrefixGuardedChange, OfTwoUnderOnePrefixExactlyOneCommits) {
  Prefixed p;
  const auto read = p.revision("p/");
  std::optional<Outcome> one;
  std::optional<Outcome> two;
  p.begin_guarded("p/one", "1", "p/", read, one, 0);
  p.begin_guarded("p/two", "2", "p/", read, two, 1);
  const auto first = p.await(one).value_or(Outcome{});
  const auto second = p.await(two).value_or(Outcome{});
  EXPECT_NE(first.committed, second.committed) << first.why << " / " << second.why;
  EXPECT_NE(p.get("p/one").has_value(), p.get("p/two").has_value());
  EXPECT_EQ(p.get("p/one").has_value(), first.committed);
}

// Ordinary writes in the slot and a guarded one at once: each ends, and is made again a few times at most.
TEST(PrefixGuardedChange, WritesUnderAndBesideThePrefixAllFinish) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  std::optional<Outcome> under;
  std::optional<Outcome> beside;
  std::optional<Outcome> out;
  p.begin_set(bytes("p/a"), bytes("2"), under, 0);
  p.begin_set(bytes("q"), bytes("2"), beside, 1);
  p.begin_guarded("k", "v", "p/", read, out);
  for (const auto* each : {&under, &beside}) {
    const auto told = p.await(*each).value_or(Outcome{});
    EXPECT_TRUE(told.committed) << told.why;
    EXPECT_LE(told.attempts, 4u);
  }
  const auto told = p.await(out).value_or(Outcome{});
  EXPECT_NE(told.committed, told.prefix_failed) << told.why;
  EXPECT_LE(told.attempts, 4u);
}

// More names than one page: one changed, or created and forgotten, after the first page was read and before the second.
TEST(PrefixGuardedChange, AChangeBetweenTwoPagesOfTheReadFailsTheGuard) {
  const std::map<std::string, std::function<void(Prefixed&)>> changes{
      {"written", [](Prefixed& p) { p.set("p/0000", bytes("2")); }},
      {"created and forgotten", [](Prefixed& p) { p.written_and_forgotten("p/0000a"); }},
  };
  for (const auto& [what, change] : changes) {
    SCOPED_TRACE(what);
    Prefixed p;
    for (size_t i = 0; i <= max_names_page; ++i) {
      auto name = std::to_string(i);
      name.insert(0, 4 - name.size(), '0');
      p.set("p/" + name, bytes("1"));
    }
    std::map<size_t, size_t> pages;
    size_t holding = 0;
    p.cluster.holding = [&](size_t from, size_t to, net::MessageType type) {
      if (from != Prefixed::outsider || type != net::message::agree_prefix) return false;
      if (++pages[to] != 2) return false;
      ++holding;
      return true;
    };
    std::optional<Outcome> out;
    p.begin_read("p/", out, Prefixed::outsider, 60'000ms);
    p.world.run_until([&] { return holding == 3; }, 4'000'000);
    ASSERT_EQ(holding, 3u);
    change(p);
    for (size_t to = 0; to < 3; ++to) p.cluster.release(Prefixed::outsider, to);
    const auto read = p.await(out).value_or(Outcome{});
    ASSERT_TRUE(read.committed) << read.why;
    EXPECT_EQ(read.names.size(), max_names_page + 1);
    const auto told = p.guarded("k", "v", "p/", read.prefix_revision);
    EXPECT_FALSE(told.committed);
    EXPECT_TRUE(told.prefix_failed) << told.why;
    EXPECT_FALSE(p.get("k"));
  }
}

// A transaction's intent under the prefix: finished where its record decides it, and the guard then fails, the name having been
// written; held at once where it is live.
TEST(PrefixGuardedChange, AnIntentUnderThePrefixIsFinishedOrHeldToAtOnce) {
  for (const auto state : {TxnState::pending, TxnState::committed, TxnState::aborted}) {
    SCOPED_TRACE(static_cast<int>(state));
    Prefixed p;
    const auto written = p.set("p/a", bytes("one"));
    const auto read = p.revision("p/");
    p.intend("p/a", state, written.changed_at.at(0));
    const auto out = p.guarded("k", "v", "p/", read);
    EXPECT_FALSE(out.committed);
    EXPECT_EQ(out.guard_held, state == TxnState::pending) << out.why;
    EXPECT_EQ(out.prefix_failed, state != TxnState::pending) << out.why;
    EXPECT_EQ(out.guard_failed, state != TxnState::pending) << out.why;
    EXPECT_FALSE(p.get("k"));
    if (state == TxnState::pending) continue;
    EXPECT_EQ(p.get("p/a"), bytes(state == TxnState::committed ? "theirs" : "one"));
    EXPECT_TRUE(p.guarded("k", "v", "p/", out.prefix_revision).committed);
  }
}

// The read of a revision waits a live transaction out, and says so if it cannot.
TEST(PrefixGuardedChange, AReadWaitsForALiveIntentUntilItsDeadline) {
  Prefixed p;
  p.set("p/a", bytes("one"));
  p.intend("p/a", TxnState::pending);
  const auto out = p.try_read("p/", 1, 1000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_held);
  EXPECT_GT(out.attempts, 1u);
  EXPECT_NE(out.why.find("deadline"), std::string::npos) << out.why;
  EXPECT_NE(out.why.find("live transaction"), std::string::npos) << out.why;
}

TEST(PrefixGuardedChange, AReadWithoutAMajorityEndsAtItsDeadline) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  p.cluster.block(1, 0);
  p.cluster.block(1, 2);
  // Its own acceptor alone answers, with a name under the one and none under the other.
  for (const auto* prefix : {"p/", "q/"}) {
    const auto out = p.try_read(prefix, 1, 1000ms);
    EXPECT_FALSE(out.committed) << prefix;
    EXPECT_TRUE(out.prefix_revision.empty());
    EXPECT_NE(out.why.find("deadline"), std::string::npos) << out.why;
  }
}

TEST(PrefixGuardedChange, RefusedBeforeAnythingIsSentUnlessEveryNodeOfTheSetChecksAPrefix) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.cluster.withdraw_advert(2, Agreement::prefix_advert(Cluster::space));
  p.cluster.recording = true;
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_failed);
  EXPECT_EQ(out.attempts, 0u);
  EXPECT_NE(out.why.find("prefix guard"), std::string::npos) << out.why;
  EXPECT_TRUE(p.cluster.crossed.empty());
  EXPECT_FALSE(p.get("k"));
}

TEST(PrefixGuardedChange, NoAcceptIsSentOnceAReplicaStopsPublishingAfterThePrepare) {
  Prefixed p;
  const auto read = p.revision("p/");
  p.cluster.altered = [&](size_t, net::MessageType type, net::Bytes answer) {
    if (type == net::message::agree_prepare) p.cluster.withdraw_advert(2, Agreement::prefix_advert(Cluster::space));
    return answer;
  };
  p.cluster.recording = true;
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.unknown);
  EXPECT_NE(out.why.find("no longer publishes"), std::string::npos) << out.why;
  EXPECT_GT(p.crossed(net::message::agree_prepare), 0u);
  EXPECT_EQ(p.crossed(net::message::agree_accept), 0u);
}

// A node with no hash publishes no advert, and makes no revision itself.
TEST(PrefixGuardedChange, ANodeWithoutAHashServesNoPrefixGuardAndMakesNone) {
  Prefixed p;
  const auto read = p.revision("p/");
  p.cluster.hashing = false;
  p.cluster.restart(2);
  const auto out = p.guarded("k", "v", "p/", read);
  EXPECT_FALSE(out.committed);
  EXPECT_NE(out.why.find("does not publish"), std::string::npos) << out.why;
  const auto own = p.guarded("k", "v", "p/", read, 2);
  EXPECT_FALSE(own.committed);
  EXPECT_NE(own.why.find("no hash"), std::string::npos) << own.why;
  const auto told = p.try_read("p/", 2);
  EXPECT_FALSE(told.committed);
  EXPECT_NE(told.why.find("no hash"), std::string::npos) << told.why;
}

// Its advert from before it lost its hash is still seen: it refuses what it is asked, and makes no majority.
TEST(PrefixGuardedChange, ANodeWithoutAHashRefusesWhatAnOldAdvertBringsIt) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  p.cluster.hashing = false;
  p.cluster.restart(2);
  p.cluster.set_advert(2, Agreement::prefix_advert(Cluster::space), net::Bytes{1});
  p.cluster.block(Prefixed::proposer, 1);
  const auto out = p.guarded("k", "v", "p/", read, Prefixed::proposer, {}, 1000ms);
  EXPECT_FALSE(out.committed);
  EXPECT_FALSE(out.guard_failed);
  EXPECT_FALSE(p.try_read("p/", Prefixed::proposer, 1000ms).committed);
  p.cluster.unblock_all();
  const auto without_it = p.guarded("k", "v", "p/", read);
  EXPECT_TRUE(without_it.committed) << without_it.why;
}

// The set the caller names no longer serves the slot: both are told the one that does, where the revision is still what it was.
TEST(PrefixGuardedChange, AMovedSlotIsToldAndItsRevisionMovesWithIt) {
  Prefixed p;
  p.set("p/a", bytes("1"));
  const auto read = p.revision("p/");
  std::optional<Outcome> moved;
  const auto next = p.cluster.ids({0, 1});
  p.cluster.agreement(0).transfer(Cluster::space, slot, p.cluster.genesis().nodes, Cluster::genesis_version, next, Cluster::genesis_version + 1, 10000ms,
                                  p.world.io.get_executor(), [&](Outcome o) { moved = std::move(o); });
  ASSERT_TRUE(p.await(moved).value_or(Outcome{}).committed);
  const auto old = p.try_read("p/");
  EXPECT_FALSE(old.committed);
  ASSERT_TRUE(old.serving) << old.why;
  EXPECT_EQ(old.serving->version, Cluster::genesis_version + 1);
  const auto refused = p.guarded("k", "v", "p/", read);
  EXPECT_FALSE(refused.committed);
  EXPECT_FALSE(refused.prefix_failed);
  EXPECT_TRUE(refused.serving) << refused.why;

  std::optional<Outcome> out;
  p.cluster.agreement(1).read_prefix(Cluster::space, slot, bytes("p/"), next, Cluster::genesis_version + 1, 5000ms, p.world.io.get_executor(),
                                     [&](Outcome o) { out = std::move(o); });
  const auto told = p.await(out).value_or(Outcome{});
  EXPECT_TRUE(told.committed) << told.why;
  EXPECT_EQ(told.prefix_revision, read);
}

TEST(PrefixGuardedChange, WhatNoReplicaCouldReadIsRefusedByTheCall) {
  Prefixed p;
  const auto read = p.revision("p/");
  const std::string long_prefix(max_name + 1, 'p');
  EXPECT_THROW(p.guarded("k", "v", long_prefix, read), std::invalid_argument);
  EXPECT_THROW(p.guarded("k", "v", "p/", {}), std::invalid_argument);
  EXPECT_THROW(p.guarded("k", "v", "p/", Bytes(max_revision + 1, 1)), std::invalid_argument);
  EXPECT_THROW(p.try_read(long_prefix), std::invalid_argument);
  std::optional<Outcome> out;
  EXPECT_THROW(p.cluster.agreement(0).change(
                   Cluster::space, slot, {bytes("a"), bytes("b")}, {}, PrefixGuard{bytes("p/"), read}, p.cluster.genesis().nodes, Cluster::genesis_version,
                   [](std::span<const std::optional<Bytes>>) { return Changed{}; }, {}, 1000ms, p.world.io.get_executor(), [](Outcome) {}),
               std::invalid_argument);
}

}  // namespace
}  // namespace dannan::agree
