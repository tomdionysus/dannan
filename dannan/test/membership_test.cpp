//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The roster: the inventory's "Membership" table. Direct liveness within
// dead_after counts and gossip does not; forgetting at the horizon; the
// persisted roster (DNNMEM01, byte for byte); identity association resets;
// capabilities and adverts; all_known_reachable. Time is stepped.

#include "dannan/membership/membership.h"

#include <gtest/gtest.h>

#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <utility>

#include "dannan/net/codec.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

#if defined(__linux__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>

// Macha's fsync hold: this binary's fsync, which durable files call, can be held until
// told, so a case can look at what a write in progress blocks. Linux only, as in Macha:
// a symbol here preempts the C library's only where the dynamic linker looks here first.
namespace {
struct FsyncHold {
  std::mutex mutex;
  std::condition_variable changed;
  bool armed = false;
  bool holding = false;
} fsync_hold;
}  // namespace

extern "C" int fsync(int fd) {
  {
    std::unique_lock lock(fsync_hold.mutex);
    if (fsync_hold.armed) {
      fsync_hold.holding = true;
      fsync_hold.changed.notify_all();
      fsync_hold.changed.wait(lock, [] { return !fsync_hold.armed; });
      fsync_hold.holding = false;
    }
  }
  return static_cast<int>(::syscall(SYS_fsync, fd));
}
#endif

namespace dannan::membership {
namespace {

using namespace std::chrono_literals;

NodeRecord node(uint8_t n, const std::string& host = "10.0.0.1", uint16_t port = 7437) {
  NodeRecord out;
  out.id.bytes[0] = n;
  out.id.bytes[15] = 1;
  out.host = host;
  out.port = port;
  return out;
}

struct Clocks {
  storage::PosixFileSystem files;
  test::SteppedTime steady;
  test::SteppedWall wall;
};

Membership make(Clocks& clocks, const std::filesystem::path& path = {}, std::chrono::milliseconds forget = std::chrono::milliseconds::max()) {
  return Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, path.empty() ? storage::Location() : storage::Location(clocks.files, path), forget);
}

// The arrival a node is active by; empty when it is not active.
std::optional<uint64_t> arrival(const Membership& members, const identity::NodeId& id) {
  for (const auto& [record, number] : members.arrived())
    if (record.id == id) return number;
  return std::nullopt;
}

bool listed(const std::vector<NodeRecord>& nodes, const identity::NodeId& id) {
  return std::any_of(nodes.begin(), nodes.end(), [&](const NodeRecord& n) { return n.id == id; });
}

TEST(Membership, DirectLivenessCountsAndGossipDoesNot) {
  Clocks clocks;
  auto members = make(clocks);
  auto gossiped = node(2, "10.0.0.2");
  gossiped.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(gossiped);
  members.observe(node(3, "10.0.0.3"), true);
  EXPECT_TRUE(listed(members.active(), gossiped.id));
  EXPECT_FALSE(members.directly_reachable(gossiped.id));
  EXPECT_TRUE(members.directly_reachable(node(3).id));
  EXPECT_TRUE(members.directly_reachable(node(1).id));  // self
  clocks.steady.advance(31s);
  EXPECT_FALSE(listed(members.active(), gossiped.id));
  EXPECT_FALSE(members.directly_reachable(node(3).id));
  EXPECT_TRUE(listed(members.all(), gossiped.id));
  EXPECT_TRUE(listed(members.active(), node(1).id));
}

// An arrival is a node going from not active to active, however it is heard: the number holds while
// the node stays active and is a new one after a silence, whoever looked in between.
TEST(Membership, ANodeHeardAgainAfterASilenceHasANewArrival) {
  Clocks clocks;
  auto members = make(clocks);
  const auto pass = [&](std::chrono::seconds time) {
    clocks.steady.advance(time);
    clocks.wall.advance(time);
  };
  const auto spoken = [&](uint8_t n) {
    auto record = node(n, "10.0.0." + std::to_string(n));
    record.seen_unix_ms = clocks.wall.unix_ms();
    return record;
  };
  EXPECT_EQ(arrival(members, node(1).id), 0u);  // self
  members.observe(spoken(2), true);
  members.observe(spoken(3));
  const auto direct = arrival(members, node(2).id), gossiped = arrival(members, node(3).id);
  ASSERT_TRUE(direct && gossiped);
  EXPECT_NE(*direct, *gossiped);

  // Exactly dead_after is still active, so hearing it then is no arrival.
  pass(30s);
  members.observe(spoken(2), true);
  members.observe(spoken(3));
  EXPECT_EQ(arrival(members, node(2).id), direct);
  EXPECT_EQ(arrival(members, node(3).id), gossiped);

  auto stale = spoken(3);
  stale.seen_unix_ms += 500;
  pass(31s);
  EXPECT_FALSE(arrival(members, node(2).id));
  members.observe(stale);
  EXPECT_FALSE(arrival(members, node(3).id)) << "a stamp from before the silence brings nobody back";
  members.observe(spoken(2), true);
  members.observe(spoken(3));
  const auto direct_again = arrival(members, node(2).id), gossiped_again = arrival(members, node(3).id);
  ASSERT_TRUE(direct_again && gossiped_again);
  EXPECT_GT(*direct_again, std::max(*direct, *gossiped));
  EXPECT_GT(*gossiped_again, *direct_again);
}

// A number counted per node would start again with the entry; this one is never used twice.
TEST(Membership, ANodeDroppedAndMetAgainHasANewArrival) {
  Clocks clocks;
  auto members = make(clocks, {}, 60s);
  members.observe(node(2, "10.0.0.2"), true);
  const auto first = arrival(members, node(2).id);
  clocks.steady.advance(61s);
  clocks.wall.advance(61s);
  ASSERT_EQ(members.forget_unseen(), 1u);
  members.observe(node(2, "10.0.0.2"), true);
  const auto second = arrival(members, node(2).id);
  ASSERT_TRUE(first && second);
  EXPECT_GT(*second, *first);

  IdentityReset reset;
  reset.host = "10.0.0.2";
  reset.port = 7437;
  reset.stale_node_id = node(2).id;
  reset.epoch = 1;
  reset.reset_unix_ms = clocks.wall.unix_ms();
  ASSERT_TRUE(members.apply_identity_reset(reset));
  ASSERT_FALSE(arrival(members, node(2).id));
  members.observe(node(2, "10.0.0.2"), true);
  ASSERT_TRUE(arrival(members, node(2).id));
  EXPECT_GT(*arrival(members, node(2).id), *second);
}

// Order 114's follow-up: a record carries the wall time its node last spoke for itself, and gossip
// counts the node from then, as a reload does, never from when the gossip came. A peer dead for
// hours is not active through gossip, a newer but still old record does not revive a dead node, a
// stamp ahead of this node's wall counts as now, and what is persisted is when the node spoke.
TEST(Membership, GossipCountsANodeFromWhenItLastSpokeForItself) {
  test::TempDir dir;
  const auto path = dir.path() / "members";
  Clocks clocks;
  const auto start = clocks.steady.now();
  {
    auto members = make(clocks, path);
    auto gone = node(2, "10.0.0.2");
    gone.seen_unix_ms = clocks.wall.unix_ms() - 2 * 60 * 60 * 1000;
    members.observe(gone);
    EXPECT_FALSE(listed(members.active(), gone.id));
    ASSERT_TRUE(members.absent_since(gone.id));
    EXPECT_EQ(start - *members.absent_since(gone.id), std::chrono::duration_cast<contract::Clock::duration>(2h));

    auto recent = node(3, "10.0.0.3");
    recent.seen_unix_ms = clocks.wall.unix_ms() - 10'000;
    members.observe(recent);
    auto ahead = node(5, "10.0.0.5");
    ahead.seen_unix_ms = clocks.wall.unix_ms() + 60'000;
    members.observe(ahead);
    auto direct = node(4, "10.0.0.4");
    direct.seen_unix_ms = clocks.wall.unix_ms();
    members.observe(direct, true);
    EXPECT_TRUE(listed(members.active(), recent.id));
    EXPECT_TRUE(listed(members.active(), ahead.id));

    // Twenty-one seconds on, the recent one has been silent for thirty-one; the one ahead counts
    // from when it came, so it is still active.
    clocks.steady.advance(21s);
    clocks.wall.advance(21s);
    EXPECT_FALSE(listed(members.active(), recent.id));
    EXPECT_TRUE(listed(members.active(), ahead.id));

    // The direct one dies; gossip of a record newer than the one held, but stamped when it last
    // spoke, leaves it dead.
    clocks.steady.advance(31s);
    clocks.wall.advance(31s);
    EXPECT_FALSE(listed(members.active(), direct.id));
    const auto died = *members.absent_since(direct.id);
    auto relayed = direct;
    relayed.seen_unix_ms = direct.seen_unix_ms + 1;
    members.observe(relayed);
    EXPECT_FALSE(listed(members.active(), direct.id));
    EXPECT_EQ(members.absent_since(direct.id), died + std::chrono::milliseconds(1));
    // An older one moves nothing back.
    auto older = direct;
    members.observe(older);
    EXPECT_EQ(members.absent_since(direct.id), died + std::chrono::milliseconds(1));
  }
  // A restart keeps the hours the gossip-only node has been gone, not the moment it was gossiped.
  Clocks later;
  later.wall.advance(std::chrono::milliseconds(clocks.wall.unix_ms() - later.wall.unix_ms()));
  auto members = make(later, path);
  ASSERT_TRUE(members.absent_since(node(2).id));
  EXPECT_EQ(later.steady.now() - *members.absent_since(node(2).id), std::chrono::duration_cast<contract::Clock::duration>(2h + 52s));
}

// Absence on the steady clock: none while a node is heard of within
// dead_after (or for self, or a node never known); once it is not, the time
// it was last heard of, which a later hearing ends (Dagda asked, 2026-11-04).
TEST(Membership, AbsenceIsTheTimeANodeWasLastHeardOf) {
  Clocks clocks;
  auto members = make(clocks);
  const auto peer = node(2, "10.0.0.2");
  members.observe(peer, true);
  const auto heard = clocks.steady.now();
  EXPECT_FALSE(members.absent_since(peer.id));
  EXPECT_FALSE(members.absent_since(node(1).id));
  EXPECT_FALSE(members.absent_since(node(9).id));
  clocks.steady.advance(31s);
  EXPECT_EQ(members.absent_since(peer.id), heard);
  members.observe(peer, true);
  EXPECT_FALSE(members.absent_since(peer.id));
}

// A restart keeps how long a node has really been gone: its absence is
// rebuilt from the wall time it was last heard of, and it is not active.
TEST(Membership, AbsenceSurvivesARestart) {
  test::TempDir dir;
  const auto path = dir.path() / "members";
  Clocks clocks;
  {
    auto members = make(clocks, path);
    members.observe(node(2, "10.0.0.2"), true);
    members.observe(node(3, "10.0.0.3"), true);
  }
  clocks.wall.advance(10min);
  Clocks later;
  later.wall.advance(std::chrono::milliseconds(clocks.wall.unix_ms() - later.wall.unix_ms()));
  auto members = make(later, path);
  EXPECT_FALSE(listed(members.active(), node(2).id));
  ASSERT_TRUE(members.absent_since(node(2).id));
  EXPECT_EQ(later.steady.now() - *members.absent_since(node(2).id), std::chrono::duration_cast<contract::Clock::duration>(10min));
  // Heard of only seconds before the restart: still absent, never active
  // before it is heard from again.
  Clocks soon;
  auto again = Membership(node(1, "10.0.0.1"), 30s, &soon.steady, &soon.wall, storage::Location(soon.files, path), std::chrono::milliseconds::max());
  EXPECT_FALSE(listed(again.active(), node(3).id));
  EXPECT_TRUE(again.absent_since(node(3).id));
}

// A roster file there that the disk cannot stat or read is refused, as a corrupt one is: taken as
// absent, the node would start without the nodes it knew. Nothing is written over it.
TEST(Membership, ARosterTheDiskCannotReadIsRefused) {
  test::TempDir dir;
  const auto path = dir.path() / "membership" / "known-nodes.bin";
  Clocks clocks;
  storage::FaultingFileSystem files(clocks.files);
  {
    auto members = Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(files, path), std::chrono::milliseconds::max());
    auto peer = node(2, "10.0.0.2");
    peer.seen_unix_ms = clocks.wall.unix_ms();
    members.observe(peer, true);
    members.flush();
  }
  const auto size = std::filesystem::file_size(path);
  for (const auto& [operations, code] : {std::pair{storage::stating, EACCES}, std::pair{storage::opening_to_read, EIO}}) {
    const auto fault = files.arm({path, operations, code});
    try {
      Membership refused(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(files, path), std::chrono::milliseconds::max());
      ADD_FAILURE() << "a roster the disk could not read was taken";
    } catch (const std::runtime_error& error) {
      const std::string what = error.what();
      EXPECT_NE(what.find("cannot read known-node roster " + path.string()), std::string::npos) << what;
    }
    files.clear(fault);
  }
  EXPECT_EQ(std::filesystem::file_size(path), size);
  auto reloaded = Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(files, path), std::chrono::milliseconds::max());
  EXPECT_TRUE(listed(reloaded.all(), node(2).id));
}

// forget_after is taken as given, even under dead_after (0.13.0, the audit: it was raised to
// twice dead_after): gossip of a node unheard of for longer is not taken.
TEST(Membership, ForgetAfterIsTakenAsGiven) {
  Clocks clocks;
  auto members = make(clocks, {}, 10s);
  auto old = node(2);
  old.seen_unix_ms = clocks.wall.unix_ms() - 20000;
  members.observe(old, false);
  EXPECT_FALSE(listed(members.all(), node(2).id));
  auto recent = node(3);
  recent.seen_unix_ms = clocks.wall.unix_ms() - 5000;
  members.observe(recent, false);
  EXPECT_TRUE(listed(members.all(), node(3).id));
}

// The roster file's caps are the caller's (0.13.0, the audit): a roster past them is neither
// written nor read, and one within them is.
TEST(Membership, TheRosterFilesCapsAreTheCallers) {
  test::TempDir dir;
  const auto path = dir.path() / "membership" / "known-nodes.bin";
  Clocks clocks;
  {
    auto members = Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(clocks.files, path), std::chrono::milliseconds::max());
    for (uint8_t n = 2; n < 6; ++n) {
      auto peer = node(n, "10.0.0." + std::to_string(n));
      peer.seen_unix_ms = clocks.wall.unix_ms();
      members.observe(peer, true);
    }
    members.flush();
  }
  RosterLimits small;
  small.max_nodes = 3;
  EXPECT_THROW(
      Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(clocks.files, path), std::chrono::milliseconds::max(), small),
      net::DecodeError);
  RosterLimits enough;
  enough.max_nodes = 4;
  auto reloaded =
      Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(clocks.files, path), std::chrono::milliseconds::max(), enough);
  // The four peers, and the node itself.
  EXPECT_EQ(reloaded.all().size(), 5u);
  RosterLimits tiny;
  tiny.max_bytes = 16;
  EXPECT_THROW(
      Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, storage::Location(clocks.files, path), std::chrono::milliseconds::max(), tiny),
      std::runtime_error);
}

// The node's own record is held to the roster's record limits (0.13.0, the audit), not fixed ones.
TEST(Membership, ItsOwnAdvertsAreHeldToTheLimitsItWasGiven) {
  Clocks clocks;
  RosterLimits wide;
  wide.records.max_advert_value = 4096;
  wide.records.max_adverts = 2;
  auto members = Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, {}, std::chrono::milliseconds::max(), wide);
  EXPECT_TRUE(members.set_advert("big", net::Bytes(4096, 1)));
  EXPECT_THROW(members.set_advert("bigger", net::Bytes(4097, 1)), std::invalid_argument);
  EXPECT_TRUE(members.set_advert("two", {}));
  EXPECT_THROW(members.set_advert("three", {}), std::invalid_argument);
}

// Room is kept for the node's own late adverts (0.16.0, the advert cap): any other advert fits up to the limit less the
// reserved keys not yet held, a reserved key held is counted once, and a reserved key always fits.
TEST(Membership, RoomIsKeptForTheNodesOwnLateAdverts) {
  Clocks clocks;
  RosterLimits limits;
  limits.records.max_adverts = 6;
  auto members = Membership(node(1, "10.0.0.1"), 30s, &clocks.steady, &clocks.wall, {}, std::chrono::milliseconds::max(), limits);
  members.reserve({"own.1", "own.2", "own.3"});
  EXPECT_TRUE(members.set_advert("a", {}));
  EXPECT_TRUE(members.set_advert("b", {}));
  EXPECT_TRUE(members.set_advert("c", {})) << "exactly the limit less the three reserved";
  EXPECT_THROW(members.set_advert("d", {}), std::invalid_argument) << "one past it takes a reserved key's room";
  EXPECT_TRUE(members.set_advert("c", net::Bytes{1})) << "a held advert is replaced at the limit";
  EXPECT_TRUE(members.set_advert("own.1", {}));
  EXPECT_THROW(members.set_advert("d", {}), std::invalid_argument) << "a reserved key held is counted once, not twice";
  EXPECT_TRUE(members.clear_advert("c"));
  EXPECT_TRUE(members.set_advert("d", {})) << "one below the limit, one fits";
  EXPECT_TRUE(members.set_advert("own.2", {}));
  EXPECT_TRUE(members.set_advert("own.3", {})) << "the last reserved key fits at the limit";
  EXPECT_EQ(members.self().adverts.size(), 6u);
  EXPECT_THROW(members.set_advert("e", {}), std::invalid_argument);
}

// A record without an address is no use to anyone; self is never a member.
TEST(Membership, IgnoresIncompleteRecordsAndItself) {
  Clocks clocks;
  auto members = make(clocks);
  auto nameless = node(2);
  nameless.host.clear();
  members.observe(nameless, true);
  members.observe(node(1, "10.9.9.9"), true);
  EXPECT_EQ(members.all().size(), 1u);
}

// The newer record wins, gossiped or direct. The owner's own record, from its handshake or a push
// on its own connection, also replaces a held stamp ahead of this node's wall (Dagda's finding,
// ruled for 0.16.0): such a stamp no owner gave yet, so it cannot outlast the owner's next direct
// word. A held stamp at or behind the wall is honest, and an older handshake leaves it in place.
TEST(Membership, TheNewerRecordWinsAndTheOwnerReplacesAStampAheadOfTheWall) {
  Clocks clocks;
  auto members = make(clocks);
  const auto wall = clocks.wall.unix_ms();
  auto first = node(2, "10.0.0.2");
  first.seen_unix_ms = wall - 100;
  first.capabilities = 0;
  members.observe(first);
  auto older = first;
  older.seen_unix_ms = wall - 150;
  older.capabilities = capability_inbound;
  members.observe(older);
  EXPECT_FALSE(members.inbound_capable(first.id)) << "older gossip moves nothing";
  members.observe(older, true);
  EXPECT_FALSE(members.inbound_capable(first.id)) << "nor does an older handshake against an honest stamp";
  EXPECT_TRUE(members.directly_reachable(first.id));

  auto ahead = first;
  ahead.seen_unix_ms = wall + 500;
  members.observe(ahead);
  auto owner = first;
  owner.seen_unix_ms = wall;
  owner.capabilities = capability_inbound;
  members.observe(owner, true);
  EXPECT_TRUE(members.inbound_capable(first.id)) << "a handshake replaces a held stamp ahead of this wall";

  auto newer = first;
  newer.seen_unix_ms = wall + 1000;
  members.observe(newer);
  EXPECT_FALSE(members.inbound_capable(first.id)) << "and a newer copy wins";
}

// The record a node is held by, or an empty one.
NodeRecord held(const Membership& members, const identity::NodeId& id) {
  for (const auto& record : members.all())
    if (record.id == id) return record;
  return {};
}

// A handshake carries the owner's record as it was when the handshake began. One that began
// before an advert change and finishes after this node holds the gossip of that change must not
// put the old advert back: a watcher would see the value go back and forth.
TEST(Membership, AStaleHandshakeNeverUndoesNewerGossip) {
  Clocks clocks;
  auto members = make(clocks);
  auto owner = Membership(node(2, "10.0.0.2"), 30s, &clocks.steady, &clocks.wall);
  EXPECT_TRUE(owner.set_advert("used", u64_advert(1)));
  clocks.wall.advance(10ms);
  const auto stale = owner.self();
  clocks.wall.advance(10ms);
  EXPECT_TRUE(owner.set_advert("used", u64_advert(2)));
  const auto fresh = owner.self();
  clocks.wall.advance(10ms);  // gossip is heard after it was made
  members.observe(fresh);
  members.observe(stale, true);
  EXPECT_EQ(held(members, fresh.id).advert_u64("used"), 2u);
}

// The skew exception, bounded: where the owner's clock runs ahead of this node's, within the
// tolerance, its gossip is held ahead of this wall, so a stale handshake can replace it. That
// lasts only while the held stamp is ahead of this wall; once the wall passes it, nothing goes back.
TEST(Membership, AnOwnerAheadWithinTheToleranceRegressesOnlyUntilTheWallPassesItsStamp) {
  Clocks clocks;
  auto members = make(clocks);
  const auto skew = 30s;
  ASSERT_LT(std::chrono::milliseconds(skew), RosterLimits{}.stamp_tolerance);
  test::SteppedWall owner_wall(clocks.wall.unix_ms() + static_cast<uint64_t>(std::chrono::milliseconds(skew).count()));
  auto owner = Membership(node(2, "10.0.0.2"), 30s, &clocks.steady, &owner_wall);
  EXPECT_TRUE(owner.set_advert("used", u64_advert(1)));
  const auto stale = owner.self();
  owner_wall.advance(10ms);
  EXPECT_TRUE(owner.set_advert("used", u64_advert(2)));
  const auto fresh = owner.self();
  members.observe(fresh);
  EXPECT_EQ(held(members, fresh.id).seen_unix_ms, fresh.seen_unix_ms) << "within the tolerance, kept as it came";
  members.observe(stale, true);
  EXPECT_EQ(held(members, fresh.id).advert_u64("used"), 1u) << "the bounded regression: the held stamp was ahead of this wall";
  members.observe(fresh);
  EXPECT_EQ(held(members, fresh.id).advert_u64("used"), 2u) << "the next gossip restores it";

  clocks.wall.advance(skew + 20ms);  // past the change, stamped a millisecond past the owner's wall
  ASSERT_GT(clocks.wall.unix_ms(), fresh.seen_unix_ms);
  members.observe(stale, true);
  EXPECT_EQ(held(members, fresh.id).advert_u64("used"), 2u) << "once this wall passes the held stamp, nothing goes back";
}

// A node that leaves clears its adverts and says so on its own connections, and says nothing after
// (Node.ACleanStopGivesUpTheVoteBeforeItCloses under load: an older copy undid the goodbye, for good).
// A change is stamped a millisecond past the one before, so the goodbye is held ahead of this wall.
class LastWord : public ::testing::Test {
 protected:
  LastWord() : members(make(clocks)), owner(node(2, "10.0.0.2"), 30s, &clocks.steady, &clocks.wall) {
    owner.set_advert("vote", u64_advert(1));
    before = owner.self();
    opened = clocks.steady.now();
    owner.clear_advert("vote");
    goodbye = owner.self();
  }
  bool votes() const { return held(members, before.id).advert_u64("vote").has_value(); }

  Clocks clocks;
  Membership members;
  Membership owner;
  NodeRecord before;   // as a session's handshake carried it
  NodeRecord goodbye;  // as pushed after
  contract::TimePoint opened;
};

TEST_F(LastWord, ACopyAPingOffersAgainNeverUndoesIt) {
  members.observe(before, true, opened);
  EXPECT_TRUE(votes());
  members.observe(goodbye, true);
  ASSERT_FALSE(votes());
  ASSERT_GT(held(members, before.id).seen_unix_ms, clocks.wall.unix_ms()) << "ahead of this wall, where a direct copy replaces";
  members.observe(before, true);
  EXPECT_FALSE(votes()) << "the copy the session opened with undid the goodbye";
}

TEST_F(LastWord, AHandshakeBegunBeforeItNeverUndoesIt) {
  members.observe(goodbye, true);  // the first this node hears of it
  members.observe(before, true, opened);
  EXPECT_FALSE(votes()) << "a slow handshake undid the goodbye";
  clocks.steady.advance(5ms);
  members.observe(goodbye, true);
  members.observe(before, true, clocks.steady.now());
  EXPECT_TRUE(votes()) << "one begun after the word was first heard counts, though the word was repeated since";
}

TEST_F(LastWord, AnOutdatedCopyStillProvesTheNodeAlive) {
  members.observe(goodbye, true);
  clocks.steady.advance(31s);
  ASSERT_FALSE(members.directly_reachable(before.id));
  members.observe(before, true);
  EXPECT_TRUE(members.directly_reachable(before.id));
  EXPECT_EQ(members.active().size(), 2u);
  EXPECT_FALSE(votes());
}

// Past the tolerance both stamps are held back to this wall's limit, which moves on: an old copy
// clamped later looks newer than the word clamped before it. The owner's own stamps still order them.
TEST_F(LastWord, TheOwnersOwnStampsOrderTheCopiesOfAClockFarAhead) {
  const auto ahead = static_cast<uint64_t>(RosterLimits{}.stamp_tolerance.count()) * 10;
  before.seen_unix_ms += ahead;
  goodbye.seen_unix_ms += ahead;
  members.observe(goodbye, true);
  clocks.wall.advance(1s);
  members.observe(before, true, opened);
  EXPECT_FALSE(votes());
}

// A node restarted with its clock set back speaks by a connection begun after its last word.
TEST_F(LastWord, ANodeBackWithItsClockBehindIsHeardAndItsNextWordsAreOrderedFromThere) {
  members.observe(goodbye, true);
  clocks.steady.advance(1s);
  auto back = before;
  back.seen_unix_ms -= 20000;
  members.observe(back, true, clocks.steady.now());
  EXPECT_TRUE(votes());
  EXPECT_EQ(held(members, before.id).seen_unix_ms, back.seen_unix_ms);
  auto changed = goodbye;
  changed.seen_unix_ms = back.seen_unix_ms + 1;
  members.observe(changed, true);
  EXPECT_FALSE(votes()) << "its next word is newer than its last, wherever its clock now stands";
}

// Gossip is no word of the owner's: forged ahead of this wall, it still gives way to the owner's
// current record, which is not older than its last word.
TEST_F(LastWord, ForgedGossipStillGivesWayToTheOwnersRecord) {
  members.observe(goodbye, true);
  auto forged = before;
  forged.seen_unix_ms = clocks.wall.unix_ms() + 30000;
  members.observe(forged);
  ASSERT_TRUE(votes());
  members.observe(before, true);
  EXPECT_TRUE(votes()) << "an outdated copy replaces nothing";
  EXPECT_EQ(held(members, before.id).seen_unix_ms, forged.seen_unix_ms);
  members.observe(goodbye, true);
  EXPECT_FALSE(votes());
}

// The stamp a record is held by.
uint64_t held_stamp(const Membership& members, const identity::NodeId& id) {
  for (const auto& record : members.all())
    if (record.id == id) return record.seen_unix_ms;
  return 0;
}

// The host a record is held with.
std::string held_host(const Membership& members, const identity::NodeId& id) {
  for (const auto& record : members.all())
    if (record.id == id) return record.host;
  return {};
}

// A gossiped stamp is held to this node's wall plus RosterLimits::stamp_tolerance, so a record
// stamped far ahead (a forger's, or one from a node whose clock once ran fast) cannot pin the
// owner's record: it is replaced at the owner's next direct word, and by the owner's own gossip
// once its wall passes the clamp.
TEST(Membership, AForgedFarFutureRecordIsClampedAndTheOwnerReplacesIt) {
  Clocks clocks;
  auto members = make(clocks);
  const auto tolerance = static_cast<uint64_t>(RosterLimits{}.stamp_tolerance.count());
  ASSERT_GT(tolerance, 0u);
  const auto start = clocks.wall.unix_ms();

  auto within = node(3, "10.0.0.3");
  within.seen_unix_ms = start + tolerance;
  members.observe(within);
  EXPECT_EQ(held_stamp(members, within.id), start + tolerance) << "a stamp within the tolerance is kept as it came";

  auto forged = node(2, "10.6.6.6");
  forged.seen_unix_ms = UINT64_MAX - 1;
  members.observe(forged);
  EXPECT_EQ(held_stamp(members, forged.id), start + tolerance);

  // The owner's handshake, stamped by its own wall, wins at once.
  auto owner = node(2, "10.0.0.2");
  owner.seen_unix_ms = start;
  members.observe(owner, true);
  EXPECT_EQ(held_host(members, owner.id), "10.0.0.2");

  // Forged again by gossip: clamped again, and beaten by the owner's gossip once its wall passes.
  members.observe(forged);
  EXPECT_EQ(held_host(members, owner.id), "10.6.6.6");
  clocks.wall.advance(std::chrono::milliseconds(tolerance + 1));
  owner.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(owner);
  EXPECT_EQ(held_host(members, owner.id), "10.0.0.2");
}

// A roster persisted before the clamp, holding a stamp near the top of a u64, loads clamped, so an
// upgrade clears a record stuck that way.
TEST(Membership, APersistedFarFutureStampLoadsClamped) {
  test::TempDir dir;
  const auto path = dir.path() / "members";
  Clocks clocks;
  auto stuck = node(2, "10.6.6.6");
  stuck.seen_unix_ms = UINT64_MAX - 1;
  {
    net::Writer writer;
    writer.raw(std::array<uint8_t, 8>{'D', 'N', 'N', 'M', 'E', 'M', '0', '1'});
    writer.u32(1);
    encode(writer, stuck);
    writer.u64(UINT64_MAX - 1);
    writer.u32(0);
    const auto& bytes = writer.data();
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  auto members = make(clocks, path);
  const auto tolerance = static_cast<uint64_t>(RosterLimits{}.stamp_tolerance.count());
  EXPECT_EQ(held_stamp(members, stuck.id), clocks.wall.unix_ms() + tolerance);
  EXPECT_FALSE(listed(members.active(), stuck.id)) << "known, not live";
  clocks.wall.advance(std::chrono::milliseconds(tolerance + 1));
  auto owner = node(2, "10.0.0.2");
  owner.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(owner);
  EXPECT_EQ(held_host(members, owner.id), "10.0.0.2") << "the owner's gossip wins once its wall passes the clamp";
}

TEST(Membership, UnknownNodesReportCapableAndSelfReportsItsOwnCapabilities) {
  Clocks clocks;
  auto members = make(clocks);
  EXPECT_TRUE(members.inbound_capable(node(9).id));
  EXPECT_TRUE(members.set_inbound_capable(false));
  EXPECT_FALSE(members.set_inbound_capable(false));
  EXPECT_FALSE(members.inbound_capable(node(1).id));
  EXPECT_TRUE(members.set_capabilities(capability_relay));
  EXPECT_TRUE(members.self().relays());
  EXPECT_FALSE(members.self().inbound_capable());
  EXPECT_TRUE(members.set_path_class(PathClass::punchable));
  EXPECT_EQ(members.self().path_class, PathClass::punchable);
}

// The hosted system's adverts ride in the record; every change makes the
// record newer, so gossip carries it. Bounded: 64 adverts, keys of 1 to 256
// bytes, values of at most 1 KiB.
TEST(Membership, AdvertsRideInTheRecordAndAreBounded) {
  Clocks clocks;
  auto members = make(clocks);
  const auto before = members.self().seen_unix_ms;
  clocks.wall.advance(5ms);
  EXPECT_TRUE(members.set_advert("capacity", u64_advert(1000)));
  EXPECT_FALSE(members.set_advert("capacity", u64_advert(1000)));
  EXPECT_EQ(members.self().advert_u64("capacity"), 1000u);
  EXPECT_GT(members.self().seen_unix_ms, before);
  EXPECT_TRUE(members.clear_advert("capacity"));
  EXPECT_FALSE(members.clear_advert("capacity"));
  EXPECT_FALSE(members.self().advert("capacity"));
  EXPECT_THROW(members.set_advert("", {}), std::invalid_argument);
  EXPECT_THROW(members.set_advert(std::string(257, 'k'), {}), std::invalid_argument);
  EXPECT_THROW(members.set_advert("big", net::Bytes(1025, 0)), std::invalid_argument);
  for (int i = 0; i < 64; ++i) members.set_advert("k" + std::to_string(i), {});
  EXPECT_THROW(members.set_advert("one-more", {}), std::invalid_argument);
  EXPECT_NO_THROW(members.set_advert("k0", net::Bytes{1}));
}

// An advert changed in the same millisecond as a gossip reply or handshake that carried the
// record before it is still newer than that copy, so a peer holding the copy takes the change
// (Lir's finding on 0.9.0: a subscription's push refused as "the peer holds an older record").
TEST(Membership, AnAdvertChangedInTheMillisecondOfASnapshotIsNewerThanIt) {
  Clocks clocks;
  auto members = make(clocks);
  // A peer, holding this node's record.
  Membership other(node(9, "10.0.0.9"), 30s, &clocks.steady, &clocks.wall, {}, std::chrono::milliseconds::max());
  clocks.wall.advance(5ms);
  const auto snapshot = members.all().front();
  other.observe(snapshot, true);
  EXPECT_TRUE(members.set_advert("interest", net::Bytes{1}));
  const auto changed = members.self();
  EXPECT_GT(changed.seen_unix_ms, snapshot.seen_unix_ms);
  other.observe(changed, true);
  const auto held = other.all();
  const auto mine = std::find_if(held.begin(), held.end(), [&](const NodeRecord& n) { return n.id == changed.id; });
  ASSERT_NE(mine, held.end());
  EXPECT_TRUE(mine->advert("interest"));
}

// Unheard of for the horizon, as given (0.13.0: no longer raised to twice dead_after): forgotten.
// Gossip that old does not teach it back; its own connection does.
TEST(Membership, ForgetsAtTheHorizonAndOldGossipDoesNotTeachBack) {
  Clocks clocks;
  auto members = make(clocks, {}, 59s);
  auto peer = node(2, "10.0.0.2");
  peer.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(peer, true);
  clocks.steady.advance(58s);
  clocks.wall.advance(58s);
  EXPECT_EQ(members.forget_unseen(), 0u);
  clocks.steady.advance(2s);
  clocks.wall.advance(2s);
  EXPECT_EQ(members.forget_unseen(), 1u);
  EXPECT_FALSE(listed(members.all(), peer.id));
  members.observe(peer);  // gossip carrying the old record
  EXPECT_FALSE(listed(members.all(), peer.id));
  members.observe(peer, true);
  EXPECT_TRUE(listed(members.all(), peer.id));
}

// Persisted under the state path, the whole record kept; a reloaded node
// is known but not active until it is heard from.
TEST(Membership, ThePersistedRosterReloads) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  auto peer = node(2, "10.0.0.2");
  peer.failure_domain = "site-b";
  peer.capabilities = 0;
  peer.path_class = PathClass::relay_only;
  peer.candidates = {{"198.51.100.4", 40001, true, 77}};
  peer.adverts["capacity"] = u64_advert(5);
  peer.seen_unix_ms = 1234;
  {
    auto members = make(clocks, path);
    members.observe(peer, true);
  }
  ASSERT_TRUE(std::filesystem::exists(path));
  auto reloaded = make(clocks, path);
  const auto all = reloaded.all();
  ASSERT_TRUE(listed(all, peer.id));
  const auto found = *std::find_if(all.begin(), all.end(), [&](const NodeRecord& n) { return n.id == peer.id; });
  EXPECT_EQ(found.host, "10.0.0.2");
  EXPECT_EQ(found.failure_domain, "site-b");
  EXPECT_EQ(found, peer);
  EXPECT_EQ(found.seen_unix_ms, 1234u);
  EXPECT_FALSE(listed(reloaded.active(), peer.id));
  EXPECT_FALSE(reloaded.inbound_capable(peer.id));
}

// The file's bytes: magic, count, then per node its record as the wire
// carries it and when this node last heard of it; then the resets.
TEST(Membership, TheRosterFileLayout) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  auto peer = node(2, "h", 7);
  peer.failure_domain = "d";
  peer.seen_unix_ms = 5;
  peer.capabilities = 3;
  {
    auto members = make(clocks, path);
    members.observe(peer, true);
  }
  std::ifstream input(path, std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  net::Writer expected;
  for (const char c : std::string("DNNMEM01")) expected.u8(static_cast<uint8_t>(c));
  expected.u32(1);
  encode(expected, peer);
  expected.u64(clocks.wall.unix_ms());
  expected.u32(0);
  EXPECT_EQ(bytes, expected.data());
}

TEST(Membership, ACorruptRosterRefusesToLoad) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  std::ofstream(path, std::ios::binary) << "DNNMEMXX garbage";
  EXPECT_THROW(make(clocks, path), net::DecodeError);
}

// A reset re-keys an endpoint: the stale member goes, the tombstone is kept
// across a restart, and only a direct observation or newer gossip brings a
// node at that endpoint back. An older epoch changes nothing.
TEST(Membership, IdentityResetsDropTheStaleMemberAndPersist) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  auto stale = node(2, "10.0.0.2");
  stale.seen_unix_ms = clocks.wall.unix_ms() - 10;
  IdentityReset reset;
  reset.host = "10.0.0.2";
  reset.port = 7437;
  reset.stale_node_id = stale.id;
  reset.epoch = 2;
  reset.reset_unix_ms = clocks.wall.unix_ms();
  reset.reset_by = node(1).id;
  reset.reason = "disk replaced";
  {
    auto members = make(clocks, path);
    members.observe(stale, true);
    EXPECT_TRUE(members.apply_identity_reset(reset));
    EXPECT_FALSE(listed(members.all(), stale.id));
    auto older = reset;
    older.epoch = 1;
    EXPECT_FALSE(members.apply_identity_reset(older));
    members.observe(stale);  // gossip from before the reset
    EXPECT_FALSE(listed(members.all(), stale.id));
  }
  auto reloaded = make(clocks, path);
  ASSERT_EQ(reloaded.identity_resets().size(), 1u);
  EXPECT_EQ(reloaded.identity_resets().front(), reset);
  reloaded.observe(stale);
  EXPECT_FALSE(listed(reloaded.all(), stale.id));
  reloaded.observe(stale, true);
  EXPECT_TRUE(listed(reloaded.all(), stale.id));
}

// A reset with no port covers every port on the address; one with no node
// id covers every node there.
TEST(IdentityReset, MatchesItsEndpointAndNode) {
  IdentityReset reset;
  reset.host = "10.0.0.2";
  EXPECT_TRUE(reset.matches_endpoint("10.0.0.2", 1));
  EXPECT_FALSE(reset.matches_endpoint("10.0.0.3", 1));
  EXPECT_TRUE(reset.matches_node(node(5).id));
  reset.port = 7;
  reset.stale_node_id = node(4).id;
  EXPECT_FALSE(reset.matches_endpoint("10.0.0.2", 1));
  EXPECT_TRUE(reset.matches_endpoint("10.0.0.2", 7));
  EXPECT_FALSE(reset.matches_node(node(5).id));
  EXPECT_EQ(reset.key(), "[10.0.0.2]:7");
  reset.port = 0;
  EXPECT_EQ(reset.key(), "[10.0.0.2]:*");
}

// Gossiped as a DNNRST01 set.
TEST(IdentityReset, EncodesAndRoundTrips) {
  IdentityReset reset;
  reset.host = "h";
  reset.port = 7;
  reset.stale_node_id = node(4).id;
  reset.epoch = 9;
  reset.reset_unix_ms = 11;
  reset.reset_by = node(1).id;
  reset.reason = "r";
  const auto bytes = encode_identity_resets({reset});
  net::Writer expected;
  for (const char c : std::string("DNNRST01")) expected.u8(static_cast<uint8_t>(c));
  expected.u32(1);
  expected.string("h");
  expected.u16(7);
  expected.raw(reset.stale_node_id.bytes);
  expected.u64(9);
  expected.u64(11);
  expected.raw(reset.reset_by.bytes);
  expected.string("r");
  EXPECT_EQ(bytes, expected.data());
  EXPECT_EQ(decode_identity_resets(bytes), std::vector<IdentityReset>{reset});
  auto bad = bytes;
  bad[0] = 'X';
  EXPECT_THROW(decode_identity_resets(bad), net::DecodeError);
}

// Every known node authenticated directly within dead_after, except pairs
// that both refuse inbound connections and so can never meet.
TEST(Membership, AllKnownReachableExcludesPairsThatCannotMeet) {
  Clocks clocks;
  auto members = make(clocks);
  members.observe(node(2, "10.0.0.2"), true);
  EXPECT_TRUE(members.all_known_reachable());
  auto silent = node(3, "10.0.0.3");
  silent.capabilities = 0;
  silent.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(silent);
  EXPECT_FALSE(members.all_known_reachable());
  members.set_inbound_capable(false);
  EXPECT_TRUE(members.all_known_reachable());
}

// A tombstone is a freshness boundary, not a ban: gossip about the old association
// cannot bring it back, the node itself can, and a newer reset clears it again.
TEST(Membership, ANewerResetClearsAFreshAssociation) {
  Clocks clocks;
  auto members = make(clocks);
  auto stale = node(2, "192.0.2.99");
  stale.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(stale, true);
  ASSERT_EQ(members.all().size(), 2u);
  IdentityReset reset;
  reset.host = stale.host;
  reset.port = stale.port;
  reset.stale_node_id = stale.id;
  reset.epoch = 1;
  reset.reset_unix_ms = clocks.wall.unix_ms();
  reset.reset_by = node(1).id;
  ASSERT_TRUE(members.apply_identity_reset(reset));
  EXPECT_EQ(members.all().size(), 1u);
  members.observe(stale, false);
  EXPECT_EQ(members.all().size(), 1u);
  stale.seen_unix_ms = reset.reset_unix_ms + 1;
  members.observe(stale, true);
  ASSERT_EQ(members.all().size(), 2u);
  auto newer = reset;
  newer.epoch = 2;
  newer.reset_unix_ms += 2;
  ASSERT_TRUE(members.apply_identity_reset(newer));
  EXPECT_EQ(members.all().size(), 1u);
  // The endpoint is not banned: a freshly authenticated id there is good.
  auto replacement = stale;
  replacement.id = node(3).id;
  replacement.seen_unix_ms = newer.reset_unix_ms + 1;
  members.observe(replacement, true);
  ASSERT_EQ(members.all().size(), 2u);
  EXPECT_EQ(members.all().back().id, replacement.id);
  // Older or equal epochs cannot roll the tombstone back.
  EXPECT_FALSE(members.apply_identity_reset(reset));
  EXPECT_FALSE(members.apply_identity_reset(newer));
}

TEST(Membership, AnAddressWideResetDropsEveryNodeThereAndOnlyThem) {
  Clocks clocks;
  auto members = make(clocks);
  const auto before = clocks.wall.unix_ms();
  auto first = node(2, "192.0.2.99", 57401);
  first.seen_unix_ms = before;
  auto second = node(3, "192.0.2.99", 57402);
  second.seen_unix_ms = before;
  auto other = node(4, "192.0.2.98", 57401);
  other.seen_unix_ms = before;
  members.observe(first, true);
  members.observe(second, true);
  members.observe(other, true);
  ASSERT_EQ(members.all().size(), 4u);
  IdentityReset reset;
  reset.host = "192.0.2.99";
  reset.epoch = 1;
  reset.reset_unix_ms = before + 1;
  reset.reset_by = node(1).id;
  ASSERT_TRUE(members.apply_identity_reset(reset));
  ASSERT_EQ(members.all().size(), 2u);
  EXPECT_TRUE(listed(members.all(), other.id));
  // Earlier gossip cannot bring either back, though the reset named no node.
  members.observe(first, false);
  members.observe(second, false);
  EXPECT_EQ(members.all().size(), 2u);
  auto replacement = first;
  replacement.id = node(5).id;
  replacement.seen_unix_ms = reset.reset_unix_ms + 1;
  members.observe(replacement, true);
  ASSERT_EQ(members.all().size(), 3u);
  members.observe(replacement, false);
  EXPECT_EQ(members.all().size(), 3u);
}

// A reloaded node fences what it remembers until each is heard directly, so an
// isolated node does not forget peers it has not rediscovered.
TEST(Membership, AReloadedNodeFencesUntilHeardDirectly) {
  test::TempDir dir;
  Clocks clocks;
  const auto path = dir.path() / "membership" / "known-nodes.bin";
  auto peer = node(2, "10.0.0.2");
  peer.seen_unix_ms = clocks.wall.unix_ms();
  {
    auto members = make(clocks, path);
    EXPECT_TRUE(members.all_known_reachable());
    members.observe(peer, false);
    EXPECT_FALSE(members.all_known_reachable());
    members.observe(peer, true);
    EXPECT_TRUE(members.all_known_reachable());
  }
  auto recovered = make(clocks, path);
  ASSERT_EQ(recovered.all().size(), 2u);
  EXPECT_FALSE(recovered.all_known_reachable());
  clocks.wall.advance(1ms);
  peer.seen_unix_ms = clocks.wall.unix_ms();
  recovered.observe(peer, true);
  EXPECT_TRUE(recovered.all_known_reachable());
  clocks.steady.advance(31s);
  EXPECT_FALSE(recovered.all_known_reachable());
}

TEST(Membership, AGossipedCapabilityChangeIsPersisted) {
  test::TempDir dir;
  Clocks clocks;
  const auto path = dir.path() / "known-nodes.bin";
  auto peer = node(2, "10.0.0.2");
  peer.capabilities = capability_inbound;
  peer.seen_unix_ms = clocks.wall.unix_ms();
  {
    auto members = make(clocks, path);
    members.observe(peer, true);
    clocks.wall.advance(1ms);
    peer.capabilities = 0;
    peer.seen_unix_ms = clocks.wall.unix_ms();
    members.observe(peer, false);
    EXPECT_FALSE(members.inbound_capable(peer.id));
  }
  auto recovered = make(clocks, path);
  EXPECT_FALSE(recovered.inbound_capable(peer.id));
}

// Forgetting counts from when a node was last heard of, by anyone: gossip holds it,
// a restart keeps the wait, and with no horizon nobody is forgotten.
TEST(Membership, ForgettingCountsFromLastHeard) {
  test::TempDir dir;
  Clocks clocks;
  const auto path = dir.path() / "known-nodes.bin";
  auto peer = node(2, "10.0.0.2");
  peer.seen_unix_ms = clocks.wall.unix_ms();
  {
    auto members = make(clocks, path, 60s);
    members.observe(peer, true);
    for (int i = 0; i < 4; ++i) {
      clocks.steady.advance(40s);
      clocks.wall.advance(40s);
      peer.seen_unix_ms = clocks.wall.unix_ms();
      members.observe(peer, false);
      EXPECT_EQ(members.forget_unseen(), 0u);
    }
    EXPECT_FALSE(members.directly_reachable(peer.id));
  }
  {
    auto recovered = make(clocks, path, 60s);
    ASSERT_EQ(recovered.all().size(), 2u);
    clocks.steady.advance(100s);
    clocks.wall.advance(100s);
    EXPECT_EQ(recovered.forget_unseen(), 1u);
    // And the file forgets it too.
    EXPECT_EQ(make(clocks, path, 60s).all().size(), 1u);
  }
  auto keeps = make(clocks);
  peer.seen_unix_ms = clocks.wall.unix_ms();
  keeps.observe(peer, true);
  clocks.steady.advance(1000h);
  clocks.wall.advance(1000h);
  EXPECT_EQ(keeps.forget_unseen(), 0u);
  EXPECT_EQ(keeps.all().size(), 2u);
}

TEST(Membership, AllAndActiveAreOneReading) {
  Clocks clocks;
  auto members = make(clocks);
  auto peer = node(2, "10.0.0.2");
  peer.seen_unix_ms = clocks.wall.unix_ms();
  members.observe(peer, true);
  auto [all, active] = members.all_and_active();
  EXPECT_EQ(all.size(), 2u);
  EXPECT_EQ(active.size(), 2u);
  clocks.steady.advance(31s);
  std::tie(all, active) = members.all_and_active();
  EXPECT_EQ(all.size(), 2u);
  EXPECT_EQ(active.size(), 1u);
}

// Encoded in one order, reaching the file in another: the older is skipped.
TEST(SequencedFile, AnOlderWriteIsSkipped) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  SequencedFile file(storage::Location(files, dir.path() / "roster"));
  const auto contents = [&] {
    std::ifstream in(dir.path() / "roster");
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  file.write(2, "newer");
  file.write(1, "older");
  EXPECT_EQ(contents(), "newer");
  file.write(2, "again");
  EXPECT_EQ(contents(), "newer");
  file.write(3, "newest");
  EXPECT_EQ(contents(), "newest");
}

#if defined(__linux__)
// A roster held at its fsync holds no reader of the roster.
TEST(Membership, ARosterWriteHoldsNoReader) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  // The roster write is held on a real thread, so the clocks are real ones.
  const contract::SteadyTimeSource steady;
  const contract::SystemWallClock wall;
  auto members = Membership(node(1, "10.0.0.1"), 30s, &steady, &wall, storage::Location(files, dir.path() / "membership" / "known-nodes.bin"));
  auto peer = node(2, "10.0.0.2");
  peer.seen_unix_ms = contract::SystemWallClock().unix_ms();
  {
    std::lock_guard lock(fsync_hold.mutex);
    fsync_hold.armed = true;
  }
  std::thread writer([&] { members.observe(peer, true); });
  bool held = false;
  {
    std::unique_lock lock(fsync_hold.mutex);
    held = fsync_hold.changed.wait_for(lock, 10s, [] { return fsync_hold.holding; });
  }
  EXPECT_TRUE(held);
  auto reader = std::async(std::launch::async, [&] { return members.all().size(); });
  const bool answered = reader.wait_for(5s) == std::future_status::ready;
  {
    std::lock_guard lock(fsync_hold.mutex);
    fsync_hold.armed = false;
  }
  fsync_hold.changed.notify_all();
  writer.join();
  EXPECT_TRUE(answered);
  EXPECT_EQ(reader.get(), 2u);
}
#endif

// Deferred, an observation is known at once and reaches the disk by flush, several
// combining into one write. An identity reset never waits: it is durable as it returns.
TEST(Membership, DeferredObservationsCombineAndAnIdentityResetDoesNotWait) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  auto members = make(clocks, path);
  int wakes = 0;
  members.defer_observed_writes([&] { ++wakes; });
  const auto first = node(2, "10.0.0.2");
  const auto second = node(3, "10.0.0.3");
  members.observe(first, true);
  members.observe(second, true);
  EXPECT_EQ(wakes, 2);
  EXPECT_TRUE(listed(members.all(), first.id));
  EXPECT_FALSE(std::filesystem::exists(path));
  members.flush();
  {
    auto reloaded = make(clocks, path);
    EXPECT_TRUE(listed(reloaded.all(), first.id));
    EXPECT_TRUE(listed(reloaded.all(), second.id));
  }
  IdentityReset reset;
  reset.host = "10.9.9.9";
  reset.port = 7437;
  reset.epoch = 1;
  reset.reset_unix_ms = 1;
  reset.reason = "disk replaced";
  ASSERT_TRUE(members.apply_identity_reset(reset));
  auto reloaded = make(clocks, path);
  EXPECT_EQ(reloaded.identity_resets().size(), 1u);
}

// A write that fails leaves it still to write.
TEST(Membership, AFlushThatFailsIsWrittenByTheNext) {
  Clocks clocks;
  test::TempDir dir;
  const auto path = dir.path() / "known-nodes";
  auto members = make(clocks, path);
  members.defer_observed_writes([] {});
  const auto peer = node(2, "10.0.0.2");
  members.observe(peer, true);
  std::filesystem::create_directories(path / "in-the-way");
  EXPECT_THROW(members.flush(), std::exception);
  std::filesystem::remove_all(path);
  members.flush();
  auto reloaded = make(clocks, path);
  EXPECT_TRUE(listed(reloaded.all(), peer.id));
}

}  // namespace
}  // namespace dannan::membership
