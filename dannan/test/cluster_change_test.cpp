//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/cluster/change.h"
#include "dannan/net/codec.h"

// What the records of the list's chain say, and the list read from them (the design's 4.1, 4.4, 4.5).
namespace dannan::cluster {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

NodeId node(uint8_t last) {
  NodeId id;
  id.bytes.back() = last;
  return id;
}

contract::HlcStamp at_ms(uint64_t ms) { return contract::HlcStamp::of(ms, 3); }

SystemFields stores(std::string system, uint64_t capacity = 100) {
  return {.system = std::move(system),
          .holds_heads = true,
          .stores_objects = true,
          .capacity = capacity,
          .stored_format = 4,
          .capabilities = {"guards", "floor"},
          .incarnation = 1};
}

Settings some_settings() {
  return {.dead_after = milliseconds(1),
          .heartbeat = milliseconds(2),
          .fence = milliseconds(3),
          .guard = milliseconds(4),
          .rate_fast_ppm = 5,
          .rate_slow_ppm = -6,
          .notice = milliseconds(7),
          .automatic_retire = true,
          .keep_objects_for = seconds(8),
          .placement_function = 9};
}

FoundedChange founding_of(std::vector<uint8_t> nodes) {
  FoundedChange change;
  change.random.fill(0x5a);
  change.settings = some_settings();
  for (const uint8_t each : nodes) change.members.push_back({.node = node(each), .incarnation = 1, .systems = {stores("dagda")}});
  return change;
}

// A chain being written, and the list read from it.
class Told {
 public:
  explicit Told(ListChange first) { tell(std::move(first)); }

  Record tell(ListChange change) {
    const Bytes said = encode_change({.stamp = at_ms(1000 + _chain.version()), .change = std::move(change)});
    const Bytes record = following(said);
    EXPECT_TRUE(_chain.append(record));
    const std::optional<Record> taken = _reader.take(record);
    EXPECT_TRUE(taken.has_value());
    return taken.value_or(Record{});
  }
  Bytes following(const Bytes& said) const {
    const RecordHash previous = _chain.version() == 0 ? RecordHash{} : *_chain.hash_at(_chain.version());
    return link_record({.version = _chain.version() + 1, .previous = previous}, said);
  }

  const List& list() const { return _reader.list(); }
  const Chain& chain() const { return _chain; }
  ListReader& reader() { return _reader; }

 private:
  Chain _chain;
  ListReader _reader;
};

std::vector<ListChange> one_of_each() {
  FoundedChange founded = founding_of({3, 1, 2});
  founded.generation = 4;
  founded.made_over = Ancestor{.id = "ab", .generation = 3, .made_out_of = 70};
  founded.ancestors = {{.id = "cd", .generation = 2, .made_out_of = 9}, {.id = "ef", .generation = 1, .made_out_of = 8}};
  founded.former = {{.node = node(9), .of = "ab"}};
  founded.members[1].mark = node(0x71);
  return {founded,
          JoinedChange{.node = node(4), .incarnation = 2, .systems = {stores("dagda"), stores("lir")}, .former_of = "ab", .mark = node(0x74)},
          SystemChange{.node = node(4), .fields = stores("lir", 7)},
          IncarnationChange{.node = node(4), .system = "lir", .incarnation = 5, .cause = "disk lost", .mark = node(0x75)},
          SilentChange{.node = node(4), .since = at_ms(900)},
          ReturnedChange{node(4)},
          LeavingChange{node(4)},
          RetiredChange{.node = node(4), .cause = RetiredFor::stood_down},
          HoldChange{.member = node(4), .system = "lir", .spaces = {"a", "b"}, .reason = "queue", .delay = true},
          HoldEndedChange{.hold = 12, .member = node(4)},
          GoneChange{node(9)},
          SpaceSettingsChange{.system = "dagda",
                              .entries = {{.space = {.domain = "d", .name = "s"},
                                           .space_count = 1,
                                           .settings_count = 2,
                                           .replicas = 3,
                                           .spread = "rack",
                                           .capabilities_needed = {"guards"}}}},
          SettingChange{.name = SettingName::rate_slow_ppm, .value = -12}};
}

TEST(ClusterChange, EveryKindReadsBackAsItWasWritten) {
  const std::vector<ListChange> changes = one_of_each();
  ASSERT_EQ(changes.size(), std::variant_size_v<ListChange>);
  for (size_t kind = 0; kind < changes.size(); ++kind) {
    const StampedChange said{.stamp = at_ms(5), .change = changes[kind]};
    EXPECT_EQ(static_cast<size_t>(kind_of(said.change)), kind + 1);
    EXPECT_EQ(decode_change(encode_change(said)), said) << kind + 1;
  }
}

TEST(ClusterChange, BytesCutShortOrRunningOnAreRefused) {
  for (const ListChange& change : one_of_each()) {
    Bytes bytes = encode_change({.stamp = at_ms(5), .change = change});
    for (size_t size = 0; size < bytes.size(); ++size) {
      EXPECT_THROW(decode_change(std::span(bytes).first(size)), net::DecodeError) << static_cast<int>(kind_of(change)) << " at " << size;
    }
    bytes.push_back(0);
    EXPECT_THROW(decode_change(bytes), net::DecodeError) << static_cast<int>(kind_of(change));
  }
}

TEST(ClusterChange, AValueOfNoKnownMeaningIsRefused) {
  const auto with_byte = [](const ListChange& change, size_t from_end, uint8_t value) {
    Bytes bytes = encode_change({.stamp = at_ms(5), .change = change});
    bytes[bytes.size() - from_end] = value;
    return bytes;
  };
  Bytes unknown = encode_change({.stamp = at_ms(5), .change = LeavingChange{node(1)}});
  for (const auto kind : std::initializer_list<uint8_t>{0, 14, 255}) {
    unknown[0] = kind;
    EXPECT_THROW(decode_change(unknown), net::DecodeError);
  }
  EXPECT_THROW(decode_change(with_byte(RetiredChange{.node = node(1)}, 1, 2)), net::DecodeError);  // the cause
  EXPECT_THROW(decode_change(with_byte(HoldChange{}, 1, 2)), net::DecodeError);                    // the delay, a flag
  for (const auto setting : std::initializer_list<uint8_t>{0, 11}) EXPECT_THROW(decode_change(with_byte(SettingChange{}, 9, setting)), net::DecodeError);
}

TEST(ClusterChange, TheFoundingIsTheHashOfRecordOneAndGivesTheFirstList) {
  FoundedChange change = std::get<FoundedChange>(one_of_each().front());
  Told told(change);
  const List& list = told.list();
  EXPECT_EQ(list.founding.id, identity::hex(*told.chain().founding()));
  EXPECT_EQ(list.founding.generation, 4u);
  EXPECT_EQ(list.founding.made_over, change.made_over);
  EXPECT_EQ(list.founding.ancestors, change.ancestors);
  EXPECT_EQ(list.founding.former_missing, change.former);
  EXPECT_EQ(list.settings, some_settings());
  EXPECT_EQ(list.version, 1u);
  EXPECT_EQ(list.placement_version, 1u);
  ASSERT_EQ(list.members.size(), 3u);
  EXPECT_EQ(list.members[0].node, node(3)) << "in the founding's order, not by id";
  EXPECT_EQ(list.members[2].node, node(2));
  EXPECT_EQ(list.members[0].came, Came::founded);
  EXPECT_EQ(list.members[0].since, 1u);
  EXPECT_EQ(list.members[0].systems, std::vector<SystemFields>{stores("dagda")});

  change.random[0] ^= 1;
  EXPECT_NE(Told(change).list().founding.id, list.founding.id);
}

TEST(ClusterChange, ARecordIsDeliveredWithItsPlaceAndWhomItIsAbout) {
  Told told(founding_of({1}));
  const Record record = told.tell(IncarnationChange{.node = node(1), .system = "dagda", .incarnation = 2, .cause = "disk"});
  EXPECT_EQ(record.version, 2u);
  EXPECT_EQ(record.kind, RecordKind::incarnation);
  EXPECT_EQ(record.member, node(1));
  EXPECT_EQ(record.system, "dagda");
  EXPECT_TRUE(record.placement_reads);
  EXPECT_EQ(record.stamp, at_ms(1001));
  EXPECT_EQ(record.previous, told.list().founding.id);
  EXPECT_EQ(record.hash, identity::hex(*told.chain().hash_at(2)));
  EXPECT_EQ(record.bytes, told.chain().above(1).front());
  EXPECT_EQ(told.tell(SystemChange{.node = node(1), .fields = stores("lir")}).system, "lir");
  EXPECT_EQ(told.tell(HoldChange{.member = node(1), .system = "lir", .spaces = {}, .reason = {}}).member, node(1));
  EXPECT_EQ(told.tell(HoldChange{.member = {}, .system = "lir", .spaces = {}, .reason = {}}).member, NodeId{});
  EXPECT_EQ(told.tell(SettingChange{}).system, "");
}

TEST(ClusterChange, AMemberIsShownWithTheMarkOfTheDiskItHasUnderItsIncarnation) {
  FoundedChange founded = founding_of({1, 2});
  founded.members[0].mark = node(0x71);
  Told told(founded);
  EXPECT_EQ(told.list().find(node(1))->mark, node(0x71));
  EXPECT_EQ(told.list().find(node(2))->mark, NodeId{});
  told.tell(JoinedChange{.node = node(3), .incarnation = 1, .systems = {}, .former_of = {}, .mark = node(0x73)});
  EXPECT_EQ(told.list().find(node(3))->mark, node(0x73));

  told.tell(IncarnationChange{.node = node(1), .system = "dagda", .incarnation = 2, .cause = {}, .mark = node(0x81)});
  EXPECT_EQ(told.list().find(node(1))->mark, node(0x71)) << "a system's incarnation is not the node's";
  told.tell(IncarnationChange{.node = node(1), .system = {}, .incarnation = 1, .cause = {}, .mark = node(0x82)});
  EXPECT_EQ(told.list().find(node(1))->mark, node(0x71)) << "a number it has had already";
  told.tell(IncarnationChange{.node = node(1), .system = {}, .incarnation = 2, .cause = {}, .mark = node(0x83)});
  EXPECT_EQ(told.list().find(node(1))->mark, node(0x83));
}

TEST(ClusterChange, AJoinerComesLastAndAMemberDoesNotJoinTwice) {
  Told told(founding_of({5}));
  EXPECT_TRUE(told.tell(JoinedChange{.node = node(1), .incarnation = 1, .systems = {stores("dagda")}, .former_of = {}}).placement_reads);
  ASSERT_EQ(told.list().members.size(), 2u);
  const Member joined = told.list().members[1];
  EXPECT_EQ(joined.node, node(1));
  EXPECT_EQ(joined.came, Came::joined);
  EXPECT_EQ(joined.since, 2u);
  EXPECT_EQ(joined.incarnation_since, 2u);
  EXPECT_FALSE(told.tell(JoinedChange{.node = node(1), .incarnation = 9, .systems = {}, .former_of = {}}).placement_reads);
  EXPECT_EQ(told.list().members[1], joined);
  EXPECT_EQ(told.list().version, 3u) << "a record of no effect still has its place";
  EXPECT_EQ(told.list().placement_version, 2u);
}

TEST(ClusterChange, ARetiredNodeJoinsAgainOnlyUnderANewIncarnation) {
  Told told(founding_of({1, 2}));
  told.tell(IncarnationChange{.node = node(2), .system = {}, .incarnation = 4, .cause = "restored"});
  EXPECT_TRUE(told.tell(RetiredChange{.node = node(2), .cause = RetiredFor::stood_down}).placement_reads);
  EXPECT_EQ(told.list().find(node(2)), nullptr);
  EXPECT_FALSE(told.tell(RetiredChange{.node = node(2)}).placement_reads) << "it is in the list no longer";
  ASSERT_EQ(told.list().retired.size(), 1u);
  EXPECT_EQ(told.list().retired[0],
            (Retired{.node = node(2), .incarnation = 4, .cause = RetiredFor::stood_down, .silent_at = {}, .retired_at = at_ms(1002), .at_version = 3}));

  told.tell(JoinedChange{.node = node(2), .incarnation = 4, .systems = {}, .former_of = {}});
  EXPECT_EQ(told.list().find(node(2)), nullptr);
  told.tell(JoinedChange{.node = node(2), .incarnation = 5, .systems = {}, .former_of = {}});
  ASSERT_NE(told.list().find(node(2)), nullptr);
  EXPECT_FALSE(told.list().member_throughout(node(2), 5, 5));
  EXPECT_TRUE(told.list().member_throughout(node(2), 5, 6));
  EXPECT_EQ(told.list().retired.size(), 1u) << "that it was retired stays readable";
}

TEST(ClusterChange, ASystemsFieldsAreReplacedAndItsIncarnationIsNot) {
  Told told(founding_of({1}));
  SystemFields fields = stores("dagda", 500);
  fields.incarnation = 40;
  EXPECT_TRUE(told.tell(SystemChange{.node = node(1), .fields = fields}).placement_reads);
  const Member& member = told.list().members[0];
  EXPECT_EQ(member.systems[0].capacity, 500u);
  EXPECT_EQ(member.systems[0].incarnation, 1u);
  EXPECT_FALSE(told.tell(SystemChange{.node = node(1), .fields = fields}).placement_reads) << "nothing changed";
  fields.stored_format = 5;
  EXPECT_FALSE(told.tell(SystemChange{.node = node(1), .fields = fields}).placement_reads) << "placement does not read the format";
  EXPECT_EQ(told.list().members[0].systems[0].stored_format, 5u);
  EXPECT_TRUE(told.tell(SystemChange{.node = node(1), .fields = stores("lir")}).placement_reads) << "a system new to the member";
  EXPECT_EQ(told.list().members[0].systems.size(), 2u);
  EXPECT_FALSE(told.tell(SystemChange{.node = node(8), .fields = fields}).placement_reads) << "no member";
}

TEST(ClusterChange, AnIncarnationOnlyRises) {
  Told told(founding_of({1}));
  EXPECT_TRUE(told.tell(IncarnationChange{.node = node(1), .system = {}, .incarnation = 3, .cause = {}}).placement_reads);
  EXPECT_EQ(told.list().members[0].incarnation, 3u);
  EXPECT_EQ(told.list().members[0].incarnation_since, 2u);
  EXPECT_EQ(told.list().members[0].since, 1u);
  EXPECT_FALSE(told.tell(IncarnationChange{.node = node(1), .system = {}, .incarnation = 3, .cause = {}}).placement_reads);
  EXPECT_TRUE(told.tell(IncarnationChange{.node = node(1), .system = "dagda", .incarnation = 2, .cause = {}}).placement_reads);
  EXPECT_FALSE(told.tell(IncarnationChange{.node = node(1), .system = "dagda", .incarnation = 1, .cause = {}}).placement_reads);
  EXPECT_FALSE(told.tell(IncarnationChange{.node = node(1), .system = "lir", .incarnation = 9, .cause = {}}).placement_reads);
  EXPECT_FALSE(told.tell(IncarnationChange{.node = node(8), .system = {}, .incarnation = 9, .cause = {}}).placement_reads);
  EXPECT_EQ(told.list().members[0].systems[0].incarnation, 2u);
  EXPECT_EQ(told.list().members[0].incarnation_since, 2u);
}

TEST(ClusterChange, ASilentMemberStaysInTheListAndTheFirstMarkStands) {
  Told told(founding_of({1, 2}));
  EXPECT_FALSE(told.tell(SilentChange{.node = node(2), .since = at_ms(500)}).placement_reads);
  told.tell(SilentChange{.node = node(2), .since = at_ms(700)});
  told.tell(SilentChange{.node = node(8), .since = at_ms(700)});
  ASSERT_EQ(told.list().members.size(), 2u);
  EXPECT_EQ(told.list().members[1].silent_since, at_ms(500));
  EXPECT_FALSE(told.tell(ReturnedChange{node(2)}).placement_reads);
  EXPECT_FALSE(told.list().members[1].silent_since.has_value());
  told.tell(ReturnedChange{node(8)});
  told.tell(SilentChange{.node = node(2), .since = at_ms(900)});  // version 7, stamped 1006
  told.tell(RetiredChange{.node = node(2)});
  ASSERT_EQ(told.list().retired.size(), 1u);
  EXPECT_EQ(told.list().retired[0].silent_at, at_ms(1006)) << "when it was last marked";

  told.tell(JoinedChange{.node = node(2), .incarnation = 2, .systems = {}, .former_of = {}});
  told.tell(RetiredChange{.node = node(2), .cause = RetiredFor::stood_down});
  EXPECT_FALSE(told.list().retired[1].silent_at.has_value());
}

TEST(ClusterChange, LeavingMovesPlacementOnce) {
  Told told(founding_of({1}));
  EXPECT_TRUE(told.tell(LeavingChange{node(1)}).placement_reads);
  EXPECT_TRUE(told.list().members[0].leaving);
  EXPECT_FALSE(told.tell(LeavingChange{node(1)}).placement_reads);
  EXPECT_FALSE(told.tell(LeavingChange{node(8)}).placement_reads);
}

TEST(ClusterChange, AHoldOutlastsItsMemberAndADelayDoesNot) {
  Told told(founding_of({1, 2}));
  EXPECT_FALSE(told.tell(HoldChange{.member = node(2), .system = "lir", .spaces = {"s"}, .reason = "queue"}).placement_reads);
  told.tell(HoldChange{.member = node(2), .system = "lir", .spaces = {}, .reason = "draining", .delay = true});
  ASSERT_EQ(told.list().holds.size(), 2u);
  EXPECT_EQ(told.list().holds[0],
            (Hold{.version = 2, .member = node(2), .system = "lir", .spaces = {"s"}, .reason = "queue", .ended_for = {}, .delay = false}));
  EXPECT_TRUE(told.list().holds[1].delay);
  told.tell(RetiredChange{.node = node(2)});
  ASSERT_EQ(told.list().holds.size(), 1u);
  EXPECT_EQ(told.list().holds[0].version, 2u);
  told.tell(HoldEndedChange{.hold = 3, .member = {}});  // already gone
  EXPECT_EQ(told.list().holds.size(), 1u);
  told.tell(HoldEndedChange{.hold = 2, .member = node(1)});  // not the member it is for
  EXPECT_EQ(told.list().holds.size(), 1u);
  EXPECT_TRUE(told.list().holds[0].ended_for.empty());
  EXPECT_FALSE(told.tell(HoldEndedChange{.hold = 2, .member = node(2)}).placement_reads);
  EXPECT_TRUE(told.list().holds.empty());
}

TEST(ClusterChange, AStandingHoldEndsForOneMemberUntilItJoinsAgain) {
  Told told(founding_of({1, 2}));
  told.tell(HoldChange{.member = {}, .system = "lir", .spaces = {}, .reason = "always"});
  told.tell(HoldEndedChange{.hold = 2, .member = node(2)});
  told.tell(HoldEndedChange{.hold = 2, .member = node(2)});
  ASSERT_EQ(told.list().holds.size(), 1u);
  EXPECT_EQ(told.list().holds[0].ended_for, std::vector<NodeId>{node(2)});
  told.tell(RetiredChange{.node = node(2)});
  EXPECT_EQ(told.list().holds[0].ended_for, std::vector<NodeId>{node(2)});
  told.tell(JoinedChange{.node = node(2), .incarnation = 2, .systems = {}, .former_of = {}});
  EXPECT_TRUE(told.list().holds[0].ended_for.empty());
  told.tell(HoldEndedChange{.hold = 2, .member = {}});
  EXPECT_TRUE(told.list().holds.empty());
}

TEST(ClusterChange, AFormerMemberIsMissingUntilItJoinsOrIsGone) {
  FoundedChange founded = founding_of({1});
  founded.former = {{.node = node(7), .of = "ab"}, {.node = node(8), .of = "cd"}};
  Told told(founded);
  told.tell(HoldChange{.member = {}, .system = "lir", .spaces = {}, .reason = "always"});
  told.tell(HoldChange{.member = node(8), .system = "lir", .spaces = {}, .reason = "one"});
  told.tell(JoinedChange{.node = node(7), .incarnation = 2, .systems = {}, .former_of = "ab"});
  ASSERT_EQ(told.list().founding.former_missing.size(), 1u);
  EXPECT_EQ(told.list().founding.former_missing[0].node, node(8));
  EXPECT_EQ(told.list().find(node(7))->came, Came::former);
  EXPECT_EQ(told.list().find(node(7))->former_of, "ab");
  EXPECT_FALSE(told.tell(GoneChange{node(8)}).placement_reads);
  told.tell(GoneChange{node(8)});
  told.tell(GoneChange{node(1)});  // a member is not a former one
  EXPECT_TRUE(told.list().founding.former_missing.empty());
  EXPECT_EQ(told.list().holds[0].ended_for, std::vector<NodeId>{node(8)});
  EXPECT_TRUE(told.list().holds[1].ended_for.empty()) << "a hold for that member alone is its host's to end";
}

TEST(ClusterChange, AFenceHoldsWhenTheGuardOutlastsItOnTheWorstClocksAndItIsShorterThanDeadAfter) {
  using std::chrono::milliseconds;
  Settings settings;
  EXPECT_TRUE(settings.fence_holds()) << "no fence time: no lease";
  settings.dead_after = milliseconds(3000);
  settings.fence = milliseconds(950);
  settings.guard = milliseconds(1051);
  settings.rate_fast_ppm = 50'000;
  settings.rate_slow_ppm = -50'000;
  EXPECT_TRUE(settings.fence_holds());
  settings.guard = milliseconds(1050);
  EXPECT_FALSE(settings.fence_holds()) << "as long as it, and no longer";
  settings.guard = milliseconds(9000);
  settings.dead_after = milliseconds(950);
  EXPECT_FALSE(settings.fence_holds());
  settings.dead_after = milliseconds(951);
  EXPECT_TRUE(settings.fence_holds());
  settings.rate_slow_ppm = 50'001;
  EXPECT_FALSE(settings.fence_holds()) << "the slowest clock is faster than the fastest";
  settings.rate_slow_ppm = -1'000'000;
  EXPECT_FALSE(settings.fence_holds()) << "a clock that stands still";
  settings.rate_fast_ppm = -2'000'000;
  settings.rate_slow_ppm = -2'000'000;
  EXPECT_FALSE(settings.fence_holds()) << "clocks that run backwards";
}

TEST(ClusterChange, TheFencesDefaultsHoldAndLeaveTimeForAQuestionLost) {
  using std::chrono::milliseconds;
  Settings settings;
  settings.dead_after = milliseconds(30'000);
  settings.heartbeat = milliseconds(5000);
  set_fence_defaults(settings);
  EXPECT_EQ(settings.fence, milliseconds(10'000));
  EXPECT_EQ(settings.guard, milliseconds(20'000));
  EXPECT_EQ(settings.heartbeat, milliseconds(2500));
  EXPECT_EQ(settings.rate_fast_ppm, 50'000);
  EXPECT_EQ(settings.rate_slow_ppm, -50'000);
  EXPECT_TRUE(settings.fence_holds());
  settings.heartbeat = milliseconds(100);
  set_fence_defaults(settings);
  EXPECT_EQ(settings.heartbeat, milliseconds(100)) << "a shorter one is kept";
  settings.dead_after = milliseconds(6);
  set_fence_defaults(settings);
  EXPECT_EQ(settings.heartbeat, milliseconds(1)) << "never nought";
}

TEST(ClusterChange, EachSettingChangesItsOwnFieldAndOnlyOneMovesPlacement) {
  Settings want = some_settings();
  Told told(founding_of({1}));
  const auto change = [&](SettingName name, int64_t value) {
    const bool moved = told.tell(SettingChange{.name = name, .value = value}).placement_reads;
    EXPECT_EQ(told.list().settings, want) << static_cast<int>(name) << " " << value;
    return moved;
  };
  want.dead_after = milliseconds(101);
  EXPECT_FALSE(change(SettingName::dead_after, 101));
  want.heartbeat = milliseconds(102);
  EXPECT_FALSE(change(SettingName::heartbeat, 102));
  want.fence = milliseconds(103);
  EXPECT_FALSE(change(SettingName::fence, 103));
  want.guard = milliseconds(104);
  EXPECT_FALSE(change(SettingName::guard, 104));
  want.rate_fast_ppm = -105;
  EXPECT_FALSE(change(SettingName::rate_fast_ppm, -105));
  want.rate_slow_ppm = 106;
  EXPECT_FALSE(change(SettingName::rate_slow_ppm, 106));
  want.notice = milliseconds(107);
  EXPECT_FALSE(change(SettingName::notice, 107));
  want.automatic_retire = false;
  EXPECT_FALSE(change(SettingName::automatic_retire, 0));
  want.keep_objects_for = seconds(109);
  EXPECT_FALSE(change(SettingName::keep_objects_for, 109));
  want.placement_function = 110;
  EXPECT_TRUE(change(SettingName::placement_function, 110));
  EXPECT_FALSE(change(SettingName::placement_function, 110)) << "the same again";

  // What the field cannot hold has no effect.
  for (const SettingName time :
       {SettingName::dead_after, SettingName::heartbeat, SettingName::fence, SettingName::guard, SettingName::notice, SettingName::keep_objects_for})
    EXPECT_FALSE(change(time, -1));
  EXPECT_FALSE(change(SettingName::rate_fast_ppm, int64_t{1} << 31));
  EXPECT_FALSE(change(SettingName::rate_slow_ppm, -(int64_t{1} << 31) - 1));
  EXPECT_FALSE(change(SettingName::automatic_retire, 2));
  EXPECT_FALSE(change(SettingName::placement_function, -1));
  EXPECT_FALSE(change(SettingName::placement_function, int64_t{1} << 32));
}

TEST(ClusterChange, SpaceSettingsAreKeptByVersionAndMoveNoOthersPlacement) {
  Told told(founding_of({1}));
  const SpaceSettings one{.space = {.domain = "d", .name = "s"}, .space_count = 1, .settings_count = 1, .replicas = 5, .spread = {}, .capabilities_needed = {}};
  SpaceSettings two = one;
  two.settings_count = 2;
  EXPECT_FALSE(told.tell(SpaceSettingsChange{.system = "dagda", .entries = {one}}).placement_reads);
  told.tell(SettingChange{});
  told.tell(SpaceSettingsChange{.system = "dagda", .entries = {two, one}});
  const auto entries = told.reader().space_settings("dagda");
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(entries[0].version, 2u);
  EXPECT_EQ(entries[0].settings, one);
  EXPECT_EQ(entries[1].version, 4u);
  EXPECT_EQ(entries[1].settings, two);
  EXPECT_TRUE(told.reader().space_settings("lir").empty());
  EXPECT_EQ(told.list().placement_version, 1u);
}

TEST(ClusterChange, ASecondFoundingHasNoEffect) {
  Told told(founding_of({1}));
  List before = told.list();
  EXPECT_FALSE(told.tell(founding_of({2, 3})).placement_reads);
  before.version = 2;
  EXPECT_EQ(told.list().founding, before.founding);
  EXPECT_EQ(told.list().members, before.members);
  EXPECT_EQ(told.list().placement_version, 1u);
}

TEST(ClusterChange, AListStopsAtARecordItCannotReadAndSaysWhere) {
  Told told(founding_of({1}));
  Bytes later = encode_change({.stamp = at_ms(5), .change = LeavingChange{node(1)}});
  later[0] = 200;  // a kind of a later build
  EXPECT_FALSE(told.reader().take(told.following(later)).has_value());
  EXPECT_EQ(told.reader().unread(), 2u);
  EXPECT_FALSE(told.reader().take(told.following(encode_change({.stamp = at_ms(5), .change = LeavingChange{node(1)}}))).has_value());
  EXPECT_EQ(told.reader().unread(), 2u);
  EXPECT_EQ(told.list().version, 1u);
  EXPECT_FALSE(told.list().members[0].leaving);

  ListReader no_founding;
  EXPECT_FALSE(no_founding.take(link_record({.version = 1, .previous = {}}, encode_change({.stamp = at_ms(5), .change = LeavingChange{node(1)}}))).has_value());
  EXPECT_EQ(no_founding.unread(), 1u);
  EXPECT_EQ(no_founding.list().version, 0u);
}

TEST(ClusterChange, AChangeThatWouldNotReadBackIsNotWritten) {
  HoldChange hold;
  hold.reason = std::string(65536, 'r');
  EXPECT_NO_THROW(encode_change({.stamp = {}, .change = hold}));
  hold.reason += 'r';
  EXPECT_THROW(encode_change({.stamp = {}, .change = hold}), std::invalid_argument);
  EXPECT_THROW(encode_change({.stamp = {}, .change = SettingChange{static_cast<SettingName>(200), 1}}), std::invalid_argument);
}

}  // namespace
}  // namespace dannan::cluster
