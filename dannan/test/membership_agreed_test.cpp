//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The roster as last agreed, and the partition reading over it (P2, the maintainer,
// 2026-11-13): a join adds a node, only an operator's retire takes one out,
// never absence; an even split is a minority. Persisted (DNNAGR01).

#include <gtest/gtest.h>

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <string>

#include "dannan/membership/agreed_roster.h"
#include "dannan/net/codec.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::membership {
namespace {

identity::NodeId id(uint8_t n) {
  identity::NodeId out;
  out.bytes[0] = n;
  return out;
}

// Self is always a member; a join adds once; what is held survives a reopen.
TEST(AgreedRoster, KeepsItsMembersAcrossARestart) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  {
    AgreedRoster agreed(id(1), storage::Location(files, path));
    EXPECT_FALSE(agreed.found());
    EXPECT_EQ(agreed.members(), (std::set<identity::NodeId>{id(1)}));
    EXPECT_TRUE(agreed.join({id(2), id(3)}));
    EXPECT_FALSE(agreed.join({id(2)}));
    agreed.flush();
  }
  AgreedRoster again(id(1), storage::Location(files, path));
  EXPECT_TRUE(again.found());
  EXPECT_EQ(again.members(), (std::set<identity::NodeId>{id(1), id(2), id(3)}));
}

// Only a retire takes a node out, and it is written at once; this node
// cannot retire itself.
TEST(AgreedRoster, OnlyARetireTakesANodeOut) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  AgreedRoster agreed(id(1), storage::Location(files, path));
  agreed.join({id(2), id(3)});
  EXPECT_TRUE(agreed.retire(id(3)));
  EXPECT_FALSE(agreed.retire(id(3)));
  EXPECT_THROW(agreed.retire(id(1)), std::invalid_argument);
  AgreedRoster reopened(id(1), storage::Location(files, path));
  EXPECT_EQ(reopened.members(), (std::set<identity::NodeId>{id(1), id(2)}));
}

// A file that is not an agreed roster is refused, not read as an empty one:
// that would shrink the denominator and could make a minority a majority.
TEST(AgreedRoster, RefusesAFileItCannotRead) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  {
    std::ofstream out(path, std::ios::binary);
    out << "not an agreed roster";
  }
  EXPECT_THROW(AgreedRoster(id(1), storage::Location(files, path)), std::runtime_error);
}

// Without a location the roster is held in memory only: nothing is read or written, and nothing
// was found.
TEST(AgreedRoster, WithoutALocationPersistsNothing) {
  test::TempDir dir;
  AgreedRoster agreed(id(1), {});
  EXPECT_FALSE(agreed.found());
  EXPECT_TRUE(agreed.join({id(2)}));
  EXPECT_TRUE(agreed.retire(id(2)));
  agreed.flush();
  EXPECT_TRUE(std::filesystem::is_empty(dir.path()));
}

// A roster file there but unreadable (a disk error, a permission) is refused as a corrupt one is:
// taken as absent, the node would start from a smaller roster.
TEST(AgreedRoster, RefusesAFileTheDiskCannotRead) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const auto path = dir.path() / "agreed.bin";
  {
    AgreedRoster agreed(id(1), storage::Location(files, path));
    agreed.join({id(2)});
    agreed.flush();
  }
  files.arm({path, storage::opening_to_read, EIO});
  try {
    AgreedRoster refused(id(1), storage::Location(files, path));
    ADD_FAILURE() << "a roster it could not read was taken";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find(path.string()), std::string::npos) << error.what();
  }
}

// Each member's vote survives a restart alone: given up by its own word (leaving), or taken by an
// operator (stood down, written at once). This node's own drain is not kept: a node that starts
// always votes (the partition design, 2026-12-08).
TEST(AgreedRoster, KeepsEachMembersVoteAcrossARestart) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  {
    AgreedRoster agreed(id(1), storage::Location(files, path));
    agreed.join({id(2), id(3), id(4)});
    EXPECT_TRUE(agreed.set_leaving(id(2), true));
    EXPECT_FALSE(agreed.set_leaving(id(2), true)) << "unchanged";
    EXPECT_TRUE(agreed.set_leaving(id(1), true));
    EXPECT_EQ(agreed.voting(), (std::set<identity::NodeId>{id(3), id(4)}));
    agreed.flush();
    EXPECT_TRUE(agreed.stand_down(id(3)));
  }
  AgreedRoster again(id(1), storage::Location(files, path));
  EXPECT_EQ(again.votes(), (std::map<identity::NodeId, Vote>{{id(1), Vote::voting}, {id(2), Vote::leaving}, {id(3), Vote::stood_down}, {id(4), Vote::voting}}));
  EXPECT_EQ(again.voting(), (std::set<identity::NodeId>{id(1), id(4)}));
}

// A stand-down is an operator's word, written at once as a retire is: no flush.
TEST(AgreedRoster, AStandDownIsWrittenAtOnce) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  AgreedRoster agreed(id(1), storage::Location(files, path));
  agreed.join({id(2)});
  EXPECT_TRUE(agreed.stand_down(id(2)));
  EXPECT_FALSE(agreed.stand_down(id(2))) << "already stood down";
  EXPECT_FALSE(agreed.stand_down(id(9))) << "not a member";
  EXPECT_THROW(agreed.stand_down(id(1)), std::invalid_argument);
  AgreedRoster reopened(id(1), storage::Location(files, path));
  EXPECT_EQ(reopened.votes().at(id(2)), Vote::stood_down);
}

// A stood-down member seen to join again votes again; one that said it was leaving does not until
// its own word changes, since a draining node can be seen and still be going.
TEST(AgreedRoster, AStoodDownMemberSeenToJoinVotesAgain) {
  AgreedRoster agreed(id(1), {});
  agreed.join({id(2), id(3)});
  agreed.stand_down(id(2));
  agreed.set_leaving(id(3), true);
  EXPECT_TRUE(agreed.join({id(2), id(3)})) << "a vote came back";
  EXPECT_EQ(agreed.voting(), (std::set<identity::NodeId>{id(1), id(2)}));
  EXPECT_FALSE(agreed.join({id(2), id(3)}));
  EXPECT_TRUE(agreed.set_leaving(id(3), false));
  EXPECT_EQ(agreed.voting(), (std::set<identity::NodeId>{id(1), id(2), id(3)}));
  agreed.stand_down(id(3));
  EXPECT_FALSE(agreed.set_leaving(id(3), false)) << "an old record known is not the member seen";
  EXPECT_FALSE(agreed.set_leaving(id(3), true));
  EXPECT_EQ(agreed.votes().at(id(3)), Vote::stood_down);
}

// A retire still removes for good, the mark with it: seen again, the node is a new voting member.
TEST(AgreedRoster, ARetireTakesTheMarkWithIt) {
  AgreedRoster agreed(id(1), {});
  agreed.join({id(2)});
  agreed.set_leaving(id(2), true);
  EXPECT_TRUE(agreed.retire(id(2)));
  EXPECT_FALSE(agreed.set_leaving(id(2), true)) << "not a member";
  EXPECT_TRUE(agreed.join({id(2)}));
  EXPECT_EQ(agreed.votes().at(id(2)), Vote::voting);
}

// The first version's file (ids only) reads as every member voting, so an upgraded node loses no
// member and counts no one out.
TEST(AgreedRoster, ReadsTheFirstVersionAsEveryMemberVoting) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  {
    net::Writer writer;
    const std::string_view magic = "DNNAGR01";
    writer.raw(std::span(reinterpret_cast<const uint8_t*>(magic.data()), magic.size()));
    writer.u32(2);
    writer.raw(id(1).bytes);
    writer.raw(id(2).bytes);
    const auto bytes = writer.take();
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  AgreedRoster agreed(id(1), storage::Location(files, path));
  EXPECT_TRUE(agreed.found());
  EXPECT_EQ(agreed.votes(), (std::map<identity::NodeId, Vote>{{id(1), Vote::voting}, {id(2), Vote::voting}}));
}

// A vote outside the three known is refused as a corrupt file is.
TEST(AgreedRoster, RefusesAnUnknownVote) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  const auto path = dir.path() / "agreed.bin";
  {
    net::Writer writer;
    const std::string_view magic = "DNNAGR02";
    writer.raw(std::span(reinterpret_cast<const uint8_t*>(magic.data()), magic.size()));
    writer.u32(1);
    writer.raw(id(2).bytes);
    writer.u8(7);
    const auto bytes = writer.take();
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  EXPECT_THROW(AgreedRoster(id(1), storage::Location(files, path)), std::runtime_error);
}

// The side: a majority only with more than half the voting members reachable,
// self counted; an even split is a minority (the maintainer, 2026-11-13); a node active
// but not agreed adds nothing until it joins. With every member voting and one silent.
TEST(Partition, IsAMajorityOnlyWithMoreThanHalf) {
  const std::set<identity::NodeId> three{id(1), id(2), id(3)};
  auto side = read_partition(id(1), three, three, {id(1), id(2)}, 5);
  EXPECT_TRUE(side.majority);
  EXPECT_EQ(side.reading, Reading::majority);
  EXPECT_EQ(side.members, 3u);
  EXPECT_EQ(side.voting, 3u);
  EXPECT_EQ(side.reachable, 2u);
  EXPECT_EQ(side.unreachable, (std::vector<identity::NodeId>{id(3)}));
  EXPECT_TRUE(side.departed.empty());
  EXPECT_TRUE(side.draining.empty());
  EXPECT_EQ(side.unix_ms, 5u);
  EXPECT_EQ(read_partition(id(1), three, three, {id(1)}, 5).reading, Reading::minority);
  EXPECT_FALSE(read_partition(id(1), three, three, {id(1)}, 5).majority);
  const std::set<identity::NodeId> two{id(1), id(2)};
  EXPECT_EQ(read_partition(id(1), two, two, {id(1)}, 5).reading, Reading::minority) << "an even split is a minority";
  EXPECT_EQ(read_partition(id(1), {id(1)}, {id(1)}, {id(1)}, 5).reading, Reading::whole) << "a cluster of one";
  EXPECT_EQ(read_partition(id(1), two, two, {id(1), id(9)}, 5).reachable, 1u) << "active but not agreed";
}

// Every voting member reachable is no split at all: whole, and majority stays true for a
// consumer that reads only the flag.
TEST(Partition, EveryVoterReachableIsWhole) {
  const std::set<identity::NodeId> three{id(1), id(2), id(3)};
  const auto side = read_partition(id(1), three, three, three, 5);
  EXPECT_EQ(side.reading, Reading::whole);
  EXPECT_TRUE(side.majority);
  EXPECT_EQ(side.reachable, 3u);
  EXPECT_TRUE(side.unreachable.empty());
}

// a private project's night (2026-12-08 design): build-3 (1) alone, build-2 (2) and build-4 (3) gone on purpose,
// build-1 (4) never heard from. build-1 is silent, so it may be across a split: one of two voters,
// a minority. Once build-1 has said it goes too, build-3 is the whole cluster.
TEST(Partition, MembersThatLeftOnPurposeAreOnNoSide) {
  const std::set<identity::NodeId> four{id(1), id(2), id(3), id(4)};
  auto side = read_partition(id(1), four, {id(1), id(4)}, {id(1)}, 5);
  EXPECT_EQ(side.reading, Reading::minority);
  EXPECT_FALSE(side.majority);
  EXPECT_EQ(side.members, 4u);
  EXPECT_EQ(side.voting, 2u);
  EXPECT_EQ(side.reachable, 1u);
  EXPECT_EQ(side.unreachable, (std::vector<identity::NodeId>{id(4)})) << "the silent only";
  EXPECT_EQ(side.departed, (std::vector<identity::NodeId>{id(2), id(3)}));
  side = read_partition(id(1), four, {id(1)}, {id(1)}, 5);
  EXPECT_EQ(side.reading, Reading::whole);
  EXPECT_TRUE(side.majority);
  EXPECT_TRUE(side.unreachable.empty());
  EXPECT_EQ(side.departed, (std::vector<identity::NodeId>{id(2), id(3), id(4)}));
}

// A member still running but not voting is draining, named apart from the departed.
TEST(Partition, AReachableMemberThatGaveUpItsVoteIsDraining) {
  const std::set<identity::NodeId> three{id(1), id(2), id(3)};
  const auto side = read_partition(id(1), three, {id(1), id(3)}, {id(1), id(2)}, 5);
  EXPECT_EQ(side.draining, (std::vector<identity::NodeId>{id(2)}));
  EXPECT_TRUE(side.departed.empty());
  EXPECT_EQ(side.reachable, 1u) << "a draining member is not counted";
  EXPECT_EQ(side.reading, Reading::minority);
}

// This node has given up its vote: leaving, whatever it can reach, never a majority.
TEST(Partition, ANodeThatGaveUpItsVoteIsLeaving) {
  const std::set<identity::NodeId> three{id(1), id(2), id(3)};
  const auto side = read_partition(id(1), three, {id(2), id(3)}, three, 5);
  EXPECT_EQ(side.reading, Reading::leaving);
  EXPECT_FALSE(side.majority);
  EXPECT_EQ(side.voting, 2u);
  EXPECT_EQ(side.reachable, 2u);
  EXPECT_EQ(read_partition(id(1), {id(1)}, {}, {id(1)}, 5).reading, Reading::leaving) << "the last member leaving";
}

// The design's five-member case: A, B, C (1-3) drain and everyone hears it; a split then
// separates {A, B, C} from {D, E} (4, 5). No two sides may both read majority: A, B and C read
// leaving, D and E whole. A peer that missed the drain counts A, B and C still, and is more
// cautious for it, never less.
TEST(Partition, ADrainThenASplitGivesOneSideOnly) {
  const std::set<identity::NodeId> five{id(1), id(2), id(3), id(4), id(5)};
  const std::set<identity::NodeId> voters{id(4), id(5)};
  const std::set<identity::NodeId> left{id(1), id(2), id(3)}, right{id(4), id(5)};
  size_t majorities = 0;
  for (const auto& self : left) {
    const auto side = read_partition(self, five, voters, left, 5);
    EXPECT_EQ(side.reading, Reading::leaving);
    majorities += side.majority;
  }
  for (const auto& self : right) {
    const auto side = read_partition(self, five, voters, right, 5);
    EXPECT_EQ(side.reading, Reading::whole);
    majorities += side.majority;
  }
  EXPECT_EQ(majorities, 2u) << "D and E only";
  EXPECT_EQ(read_partition(id(4), five, five, right, 5).reading, Reading::minority) << "missed the drain";
}

// An even split of the voters is a minority on both sides.
TEST(Partition, AnEvenSplitOfVotersIsAMinorityOnBothSides) {
  const std::set<identity::NodeId> five{id(1), id(2), id(3), id(4), id(5)};
  const std::set<identity::NodeId> voters{id(1), id(2), id(3), id(4)};
  EXPECT_EQ(read_partition(id(1), five, voters, {id(1), id(2), id(5)}, 5).reading, Reading::minority);
  EXPECT_EQ(read_partition(id(3), five, voters, {id(3), id(4)}, 5).reading, Reading::minority);
}

// A voter that is not a member counts for nothing: the roster is what is counted.
TEST(Partition, AVoterOutsideTheRosterCountsForNothing) {
  const std::set<identity::NodeId> two{id(1), id(2)};
  const auto side = read_partition(id(1), two, {id(1), id(2), id(9)}, {id(1), id(2), id(9)}, 5);
  EXPECT_EQ(side.voting, 2u);
  EXPECT_EQ(side.reading, Reading::whole);
}

}  // namespace
}  // namespace dannan::membership
