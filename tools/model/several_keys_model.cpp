//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// several_keys_model: an exhaustive explorer of the rule for a change over several keys of one set
// (the design's section 4.7). Three members, two keys, a few rounds with fixed intents; every
// interleaving of promises, decisions, accepts, learnings, collections, tellings and drops is
// visited breadth-first and every state is checked against the invariants. Stage A is the ordinary
// rounds, stage C the close, the loss and the opening as a predicate, stage B the removals: the
// record, its telling, its drop and the ballot floor. What is left out is said in README.md.

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <iostream>
#include <numeric>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

// The sweep is over three members and up to four rounds. A case (--cases) may need more of either, and has a build of
// its own, so that the sweep's states stay as small as they are.
#ifndef DANNAN_MODEL_MEMBERS
#define DANNAN_MODEL_MEMBERS 3
#endif
#ifndef DANNAN_MODEL_ROUNDS
#define DANNAN_MODEL_ROUNDS 4
#endif

constexpr int kMembers = DANNAN_MODEL_MEMBERS;
constexpr int kKeys = 2;
constexpr int kMaxRounds = DANNAN_MODEL_ROUNDS;
constexpr int kDecidingHalf = kMembers / 2 + 1;
// Value ids: 0 is "nothing held", r is what round r first sent. Round r has ballot r.
constexpr int kValues = kMaxRounds + 1;

static_assert((kMembers == 3 || kMembers == 5) && kKeys == 2, "the intents and the packing below are written for three or five members and two keys");
static_assert(kMaxRounds >= 1 && kMaxRounds <= 7, "a held copy packs its value and its ballot in three bits each");

// Masks (of members, of keys, of value ids) are worked on as unsigned and stored as bytes.
using Mask = unsigned;
constexpr Mask kAllMembers = (1u << kMembers) - 1u;
constexpr Mask kAllKeys = (1u << kKeys) - 1u;

constexpr std::uint8_t u8(Mask v) { return static_cast<std::uint8_t>(v); }
constexpr std::uint8_t u8(int v) { return static_cast<std::uint8_t>(v); }
constexpr Mask bit(int i) { return 1u << i; }
constexpr bool has(Mask mask, int i) { return ((mask >> i) & 1u) != 0; }
constexpr int count_bits(Mask mask) { return std::popcount(mask); }
constexpr char key_letter(int k) { return static_cast<char>('A' + k); }

void add_bit(std::uint8_t& mask, int i) { mask = u8(Mask{mask} | bit(i)); }
void clear_bit(std::uint8_t& mask, int i) { mask = u8(Mask{mask} & ~bit(i) & 0xffu); }

// What an intent does at one key.
enum Access : int { kAccessNone = 0, kAccessRead = 1, kAccessWrite = 2, kAccessRemove = 3 };

constexpr std::uint8_t intent_code(Access at_a, Access at_b) { return u8(static_cast<int>(at_a) | (static_cast<int>(at_b) << 2)); }
constexpr int access_at(std::uint8_t code, int k) { return (code >> (2 * k)) & 3; }

using Intents = std::array<std::uint8_t, kMaxRounds>;

// "wAB", "wA", "rA+wB", "xA+wB": r reads, w writes, x removes.
std::string intent_name(std::uint8_t code) {
  const std::array<char, 4> letters{'-', 'r', 'w', 'x'};
  const int a = access_at(code, 0);
  const int b = access_at(code, 1);
  if (a == b) return a == kAccessNone ? std::string("-") : std::string(1, letters[static_cast<std::size_t>(a)]) + "AB";
  std::string text;
  if (a != kAccessNone) {
    text += letters[static_cast<std::size_t>(a)];
    text += 'A';
  }
  if (b != kAccessNone) {
    if (!text.empty()) text += '+';
    text += letters[static_cast<std::size_t>(b)];
    text += 'B';
  }
  return text;
}

// An intent touches a key at least; one that touches a single key changes it.
bool intent_valid(std::uint8_t code) {
  const int a = access_at(code, 0);
  const int b = access_at(code, 1);
  if (a == kAccessNone && b == kAccessNone) return false;
  if (a == kAccessNone) return b != kAccessRead;
  if (b == kAccessNone) return a != kAccessRead;
  return true;
}

std::optional<std::uint8_t> intent_named(std::string_view name) {
  for (int code = 1; code < 16; ++code) {
    if (intent_valid(u8(code)) && intent_name(u8(code)) == name) return u8(code);
  }
  return std::nullopt;
}

// The intents every assignment of a stage is drawn from.
constexpr std::array<std::uint8_t, 6> kStageAIntents{
    intent_code(kAccessWrite, kAccessWrite), intent_code(kAccessWrite, kAccessNone), intent_code(kAccessNone, kAccessWrite),
    intent_code(kAccessWrite, kAccessRead),  intent_code(kAccessRead, kAccessWrite), intent_code(kAccessRead, kAccessRead),
};
constexpr std::array<std::uint8_t, 5> kStageBIntents{
    intent_code(kAccessWrite, kAccessNone), intent_code(kAccessRemove, kAccessNone),  intent_code(kAccessNone, kAccessRemove),
    intent_code(kAccessRead, kAccessWrite), intent_code(kAccessRemove, kAccessWrite),
};

// One copy of a value at a key: the value's id, the ballot it is held at, and a mark. On an offer over several
// keys the mark is "whole"; on a plain value it means only "known decided". A byte with every bit used, so a
// state compares and hashes as bytes. The zero byte is "no copy".
struct Held {
  std::uint8_t raw = 0;

  constexpr int val() const { return raw & 7; }
  constexpr int ballot() const { return (raw >> 3) & 7; }
  constexpr bool whole() const { return (raw & 0x40) != 0; }
  constexpr bool valid() const { return (raw & 0x80) != 0; }
  constexpr Held marked_whole() const { return Held{u8(raw | 0x40)}; }
  constexpr Held unmarked() const { return Held{u8(raw & 0xbf)}; }

  static constexpr Held of(int value_id, int at_ballot, bool is_whole) {
    return Held{u8((static_cast<Mask>(value_id) & 7u) | ((static_cast<Mask>(at_ballot) & 7u) << 3) | (is_whole ? 0x40u : 0u) | 0x80u)};
  }

  friend constexpr bool operator==(const Held&, const Held&) = default;
};

// A key that holds nothing: never written, or its removal's record dropped. It answers a prepare with no ballot.
constexpr Held kNothing = Held::of(0, 0, true);

struct MemberKey {
  Held cur = kNothing;         // what the member holds at the key; a removal's record is the removal held here
  Held ben;                    // what an offer not yet whole replaced there; no copy otherwise
  std::uint8_t prom = 0;       // the highest ballot promised at the key
  std::uint8_t seen = 0;       // in memory only: the other members seen to hold the record held here, or to stand past it
  std::uint8_t seen_prom = 0;  // with it: the highest ballot any of them had promised at the key when seen
  // What was seen is of one ballot, the one the record is held under here: it is forgotten when that ballot rises.

  void forget_seen() {
    seen = 0;
    seen_prom = 0;
  }

  friend constexpr bool operator==(const MemberKey&, const MemberKey&) = default;
};

struct MemberState {
  std::array<MemberKey, kKeys> key{};
  // Offers this member has been brought whole: the offers a value may name to it.
  std::uint8_t known = 0;
  // Told to no one, kept for the checks only. Bit k: the member took an offer that reads key k over a state
  // the offer does not name.
  std::uint8_t stale = 0;
  // The ballot floor of the set: the highest ballot promised or accepted in any record this member dropped.
  // The count floor is not modelled: no check here reads a count across a drop.
  std::uint8_t floor = 0;
  // Kept with the floor. One: the floor is the ballot of a promise whose accept has not been taken, so that one
  // accept, at exactly the floor, still is. Nought: a value was accepted or learnt at that ballot already.
  std::uint8_t floor_open = 0;

  friend constexpr bool operator==(const MemberState&, const MemberState&) = default;
};

// A round is reading from its first state: a round not yet started is one with no answers, so there is no
// action for starting it.
enum RoundPhase : std::uint8_t { kGathering = 0, kRereading = 1, kSent = 2 };
enum PayloadKind : std::uint8_t { kNoPayload = 0, kOwn = 1, kReoffer = 2, kDrop = 3 };

struct RoundState {
  std::uint8_t phase = kGathering;
  std::uint8_t answered = 0;     // members whose answer is in hand (the first read, or the fresh read)
  std::uint8_t quorum = 0;       // kRereading: the members the fresh read is asked of
  std::uint8_t accepted_by = 0;  // history: the members that accepted what the round sent
  std::uint8_t kind = kNoPayload;
  std::uint8_t offer = 0;  // kReoffer: the offer sent again
  std::uint8_t keys = 0;   // the keys the payload is stored at
  // kOwn: the value built on, or read, at each key the intent touches. kDrop: the value offered at each key.
  std::array<std::uint8_t, kKeys> at_key{};
  // The answers; cleared once the round has sent.
  std::array<std::array<Held, kKeys>, kMembers> snap_cur{};
  std::array<std::array<Held, kKeys>, kMembers> snap_ben{};

  friend constexpr bool operator==(const RoundState&, const RoundState&) = default;
};

struct State {
  std::uint8_t collected = 0;  // offers that have left the names
  // With --explicit-close and --opening-in-steps, the members that take nothing more. With --late-start, after the
  // opening: the restored member, until its seat has started.
  std::uint8_t closed = 0;
  std::uint8_t lost = 0;  // only with --explicit-close
  // Only with --restored: the highest ballot of the formation that a restored member ended (0: none was), and the
  // value the opening after it stood at, at each key.
  std::uint8_t sealed = 0;
  std::array<std::uint8_t, kKeys> level{};
  // Only with the mutation restored_seat_from_copy: the member a copy was made of, counted from 1, and the copy.
  std::uint8_t copy_of = 0;
  // Only with --opening-in-steps: the member whose seat a decision ended, counted from 1, until the opening is done.
  std::uint8_t ended = 0;
  MemberState copy{};
  std::array<MemberState, kMembers> members{};
  std::array<RoundState, kMaxRounds> rounds{};

  friend constexpr bool operator==(const State&, const State&) = default;
};

static_assert(std::is_trivially_copyable_v<State>);
static_assert(std::has_unique_object_representations_v<State>, "a state is hashed and ordered as its bytes, so it has no padding");

template <typename T>
std::size_t hash_of(const T& value) noexcept {
  static_assert(std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T>);
  const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
  std::uint64_t h = 1469598103934665603ull;
  for (std::size_t i = 0; i < sizeof(T); ++i) {
    h ^= bytes[i];
    h *= 1099511628211ull;
  }
  h ^= h >> 29;
  h *= 0xbf58476d1ce4e5b9ull;
  h ^= h >> 32;
  return static_cast<std::size_t>(h);
}

// The rule with one place changed. Each is marked where it acts by a comment "MUTATION <name>".
enum class Mutation {
  kNone,
  // Stages A and C.
  kNoPutBack,
  kSettleByCount,
  kBeneathIsOldOffer,
  kAcceptNamingWithoutWhole,
  kLearnLandsWhateverBallot,
  kReacceptLosesBeneath,
  kReadKeyNotAccepted,
  kCollectionDropsWholeMark,
  kLearningDoesNotBind,
  kRuleAWithoutNames,
  kReadKeyAnyValue,
  kReadKeyAcceptedCounts,
  kTookValueNeverAtKey,
  // Stage B.
  kDropByFloors,
  kDropAtDecidingHalf,
  kDropCountsLowerBallotCopy,
  kDropCountsOfferNotWhole,
  kDropWhileValueHeldBelow,
  kNoBallotFloor,
  kAcceptAtFloorAgain,
  kSeenWithoutPromise,
  kLearningRefusedAtFloor,
  kKnownOfferTakenUnmarked,
  kTellIgnoresFloor,
  kSeenSetNotPassed,
  kReadKeyNothingHeldByValue,
  kReadKeyNoneIsRemoved,
  kOpeningIgnoresRecords,
  kOpeningMissesRecords,
  // Stage B, with a restored member.
  kRestoredSeatFromCopy,
  kSeenOutlivesIncarnation,
  kDropWhileOpening,
  // Stage B, three rounds.
  kTakenBelowFloorUnbound,
  kLateRecordLiftsFloor,
  kDropCountsByFirstDecision,
  kSeenKeptAsBallotRises,
  kSeenPassedAcrossBallots,
};

struct MutationInfo {
  Mutation mutation;
  std::string_view name;
  char stage;                   // the intents it is run over: 'A' or 'B'
  bool needs_cycles;            // found by the check that the telling ends, with restarts
  bool is_the_rule;             // since the mend it changes nothing: listed, not run
  bool needs_restored = false;  // it acts only where a member is restored
  bool needs_steps = false;     // it acts only where the opening after that is made in steps
  std::string_view intents{};   // the one assignment it is run over, where a sweep would take too long to reach it
  // A second place of the rule that guards the same fault: that one changed alone must hold over the intents, and
  // both changed together must break.
  Mutation guard = Mutation::kNone;
  // The clause thought to guard the same fault, where no way has yet been found to break this one: it is run with a
  // seat that starts late, over the intents, and a run that breaks nothing counts as not found until a run shows
  // its clause redundant.
  Mutation held_by = Mutation::kNone;
  bool needs_carried = false;  // found where the store of the seat that ended may be counted by the opening
};

constexpr std::array<MutationInfo, 37> kMutations{{
    {Mutation::kNoPutBack, "no_put_back", 'A', false, false},
    {Mutation::kSettleByCount, "settle_by_count", 'A', false, false},
    {Mutation::kBeneathIsOldOffer, "beneath_is_old_offer", 'A', false, false},
    {Mutation::kAcceptNamingWithoutWhole, "accept_naming_without_whole", 'A', false, false},
    {Mutation::kLearnLandsWhateverBallot, "learn_lands_whatever_ballot", 'A', false, false},
    {Mutation::kReacceptLosesBeneath, "reaccept_loses_beneath", 'A', false, false},
    {Mutation::kReadKeyNotAccepted, "read_key_not_accepted", 'A', false, false},
    {Mutation::kCollectionDropsWholeMark, "collection_drops_whole_mark", 'A', false, false},
    {Mutation::kLearningDoesNotBind, "learning_does_not_bind", 'A', false, false},
    {Mutation::kRuleAWithoutNames, "rule_a_without_names", 'A', false, false},
    {Mutation::kReadKeyAnyValue, "read_key_any_value", 'A', false, false},
    {Mutation::kReadKeyAcceptedCounts, "read_key_accepted_counts", 'A', false, false},
    {Mutation::kTookValueNeverAtKey, "took_value_never_at_key", 'A', false, false},
    {Mutation::kDropByFloors, "drop_by_floors", 'B', false, false},
    {Mutation::kDropAtDecidingHalf, "drop_at_deciding_half", 'B', false, false},
    {Mutation::kDropCountsLowerBallotCopy, "drop_counts_lower_ballot_copy", 'B', false, false},
    {Mutation::kDropCountsOfferNotWhole, "drop_counts_offer_not_whole", 'B', false, false},
    {Mutation::kDropWhileValueHeldBelow, "drop_while_value_held_below", 'B', false, false},
    {Mutation::kNoBallotFloor, "no_ballot_floor", 'B', false, false},
    {Mutation::kAcceptAtFloorAgain, "accept_at_floor_again", 'B', false, false, false, false, "wA,xA+wB", Mutation::kKnownOfferTakenUnmarked},
    {Mutation::kSeenWithoutPromise, "seen_without_promise", 'B', false, false},
    {Mutation::kLearningRefusedAtFloor, "learning_refused_at_floor", 'B', false, false, false, false, "xA,rA+wB"},
    {Mutation::kKnownOfferTakenUnmarked, "known_offer_taken_unmarked", 'A', false, false},
    {Mutation::kTellIgnoresFloor, "tell_ignores_floor", 'B', false, false, false, false, "xA+wB,xB"},
    {Mutation::kSeenSetNotPassed, "seen_set_not_passed", 'B', true, false},
    {Mutation::kReadKeyNothingHeldByValue, "read_key_nothing_held_by_value", 'B', false, false},
    {Mutation::kReadKeyNoneIsRemoved, "read_key_none_is_removed", 'B', false, true},
    {Mutation::kOpeningIgnoresRecords, "opening_ignores_records", 'B', false, false},
    {Mutation::kOpeningMissesRecords, "opening_misses_records", 'B', false, false},
    {Mutation::kRestoredSeatFromCopy, "restored_seat_from_copy", 'B', false, false, true},
    {Mutation::kSeenOutlivesIncarnation, "seen_outlives_incarnation", 'B', false, false, true, false, "wA,xA,wA", Mutation::kNone,
     Mutation::kRestoredSeatFromCopy},
    {Mutation::kDropWhileOpening, "drop_while_opening", 'B', false, false, true, true, "wA,xA", Mutation::kNone, Mutation::kNone, true},
    {Mutation::kTakenBelowFloorUnbound, "taken_below_floor_unbound", 'B', false, false},
    {Mutation::kLateRecordLiftsFloor, "late_record_lifts_floor", 'B', false, false},
    {Mutation::kDropCountsByFirstDecision, "drop_counts_by_first_decision", 'B', false, false},
    {Mutation::kSeenKeptAsBallotRises, "seen_kept_as_ballot_rises", 'B', false, false, false, false, "xA,wA,rA+wB"},
    {Mutation::kSeenPassedAcrossBallots, "seen_passed_across_ballots", 'B', false, false, false, false, "xA,wA,rA+wB"},
}};

std::string_view mutation_name(Mutation mutation) {
  for (const MutationInfo& entry : kMutations) {
    if (entry.mutation == mutation) return entry.name;
  }
  return "none";
}

const MutationInfo* mutation_named(std::string_view name) {
  for (const MutationInfo& entry : kMutations) {
    if (entry.name == name) return &entry;
  }
  return nullptr;
}

enum class ActionKind : std::uint8_t {
  kPromise,
  kDecide,
  kAccept,
  kLearn,
  kCollect,
  kClose,
  kLose,
  kTell,
  kDropRecord,
  kRestart,
  kBackup,
  kEndSeat,
  kReadSeat,
  kReseat,
  kStartSeat
};

// What a Decide came to.
enum Outcome : std::uint8_t { kOutcomeNone = 0, kOutcomeOwn = 1, kOutcomeReoffer = 2, kOutcomeDrop = 3, kOutcomeCarry = 4, kOutcomeReread = 5 };

struct Action {
  ActionKind kind = ActionKind::kPromise;
  std::uint8_t round = 0;
  std::uint8_t member = 0;
  std::uint8_t other = 0;  // Tell: the member told
  std::uint8_t key = 0;    // Tell, Drop: the key
  std::uint8_t value = 0;  // Learn, Collect: the value; Decide: the offer sent again
  std::uint8_t ballot = 0;
  std::uint8_t quorum = 0;
  std::uint8_t outcome = kOutcomeNone;
  std::uint16_t put_back = 0;  // bit (member * kKeys + key): the keys at which this action put an offer back
};

struct Step {
  State next;
  Action action;
};

struct Violation {
  std::string invariant;
  std::string text;
};

// What a reader has in hand: the answers of the members it read.
struct View {
  std::array<Held, kKeys> cur{};
  std::array<Held, kKeys> ben{};
};

struct Views {
  std::array<View, kMembers> of{};
  int count = 0;
};

enum class SettleKind { kTops, kReoffer, kDrop, kReread };

struct Settled {
  SettleKind kind = SettleKind::kTops;
  std::array<Held, kKeys> top{};  // the highest value at each key read, offers found never decided set aside
  int offer = 0;                  // kReoffer: the offer to send again whole
  Mask drop_keys = 0;             // kDrop: the keys at which an offer found never decided was the highest
  Mask proven = 0;                // offers rule (a) found decided
};

// Facts worked out from a state once, for the rule and for the checks.
struct Derived {
  Mask exists = 0;                                               // the values some round has sent as its own
  std::array<Mask, kValues> anc{};                               // every value a value was built on, by any of its keys
  std::array<std::array<Mask, kKeys>, kValues> anc_at{};         // the values before it at one key
  std::array<Mask, kValues> names{};                             // the offers it names: those it came through, not yet collected
  std::array<std::array<int, kKeys>, kValues> count{};           // the count of changes a key stands at with the value
  std::array<std::array<int, kMaxRounds + 1>, kKeys> decided{};  // decided[k][x]: the value a deciding half accepted at key k under ballot x, or -1
  Mask decided_whole = 0;                                        // values decided at every key they are stored at, under one ballot
};

std::string members_text(Mask members) {
  std::string text = "{";
  for (int m = 0; m < kMembers; ++m) {
    if (!has(members, m)) continue;
    if (text.size() > 1) text += ',';
    text += "m" + std::to_string(m);
  }
  return text + "}";
}

// What is run: the intents of the rounds, the mutation, and the switches of the exploration that change the
// actions there are.
struct Rule {
  Intents intents{};
  int rounds = 3;
  Mutation mutation = Mutation::kNone;
  bool explicit_close = false;        // Close(m) and Lose(m) as actions; else the opening is checked for every set
  bool restarts = false;              // Restart(m), which clears what m has seen
  bool restored = false;              // Reseat(m), once: m was put back from a copy, and an opening gives it a new seat
  bool opening_steps = false;         // with restored: the decision, the reading of each member and the opening are steps
  Mutation second = Mutation::kNone;  // changed together with the first
  bool late_start = false;            // with restored: the restored member's seat starts in a step after the opening
  bool carried = false;               // with opening_steps: the store of the seat that ended is whole and kept
};

// The rule: the actions a state allows and the checks a state must pass. It holds no state of its own.
class Model {
 public:
  explicit Model(const Rule& rule) : _rule(rule) {
    for (int v = 1; v <= _rule.rounds; ++v) {
      Mask touched = 0;
      Mask stored = 0;
      for (int k = 0; k < kKeys; ++k) {
        const int how = access_of(v, k);
        if (how == kAccessNone) continue;
        touched |= bit(k);
        // MUTATION read_key_not_accepted: a key read and not changed is prepared and never accepted.
        if (how == kAccessRead && mutated(Mutation::kReadKeyNotAccepted)) continue;
        stored |= bit(k);
      }
      _touched[v] = touched;
      _stored[v] = stored;
      _offer[v] = count_bits(stored) > 1;
      if (_offer[v]) _offers |= bit(v);
    }
  }

  const Rule& rule() const { return _rule; }

  State initial() const { return State{}; }

  // Every action the state allows that changes it. With exchange_only, the tellings and the drops alone.
  void successors(const State& s, std::vector<Step>& out, bool exchange_only) const {
    out.clear();
    const Derived d = derive(s);
    const Mask live = kAllMembers & ~(Mask{s.closed} | Mask{s.lost});
    if (!exchange_only) {
      // What a formation that ended had under way reaches no member of the next.
      for (int r = s.sealed + 1; r <= _rule.rounds; ++r) {
        const RoundState& rnd = s.rounds[r - 1];
        if (rnd.phase == kGathering) {
          for (int m = 0; m < kMembers; ++m) {
            if (has(live, m)) promise(s, r, m, out);
          }
          for (Mask quorum = 1; quorum <= kAllMembers; ++quorum) {
            if ((quorum & ~Mask{rnd.answered}) == 0 && count_bits(quorum) >= kDecidingHalf) decide(s, d, r, quorum, out);
          }
        } else if (rnd.phase == kRereading) {
          for (int m = 0; m < kMembers; ++m) {
            if (has(live, m)) promise(s, r, m, out);
          }
          if (rnd.answered == rnd.quorum) decide(s, d, r, rnd.quorum, out);
        } else {
          for (int m = 0; m < kMembers; ++m) {
            if (has(live, m)) accept(s, d, r, m, out);
          }
          if (count_bits(rnd.accepted_by) >= kDecidingHalf) learnings(s, d, r, live, out);
        }
      }
      for (int v = 1; v <= _rule.rounds; ++v) collect(s, d, v, out);
    }
    for (int m = 0; m < kMembers; ++m) {
      if (!has(live, m)) continue;
      for (int k = 0; k < kKeys; ++k) {
        drop_record(s, m, k, out);
        for (int to = 0; to < kMembers; ++to) {
          if (to != m && has(live, to)) tell(s, d, m, to, k, out);
        }
      }
    }
    if (exchange_only) return;
    if (_rule.restored) {
      for (int m = 0; m < kMembers; ++m) {
        if (seat_waits(s, m)) start_seat(s, m, out);
        if (_rule.opening_steps ? s.ended == m + 1 && Mask{s.closed} == kAllMembers : has(live, m)) reseat(s, d, m, kAllMembers & ~bit(m), out);
        // The store carried whole counts only where the others are no deciding half: one of them is gone.
        for (int left = 0; left < kMembers; ++left) {
          if (_rule.carried && s.ended == m + 1 && left != m && has(s.closed, left)) reseat(s, d, m, bit(m) | bit(left), out);
        }
      }
    }
    for (int m = 0; m < kMembers; ++m) {
      if (!has(live, m)) continue;
      if (_rule.restarts) restart(s, m, out);
      if (_rule.explicit_close) close_or_lose(s, m, out);
      if (_rule.restored) {
        backup(s, m, out);
        if (_rule.opening_steps) end_seat(s, m, out);
      }
    }
  }

 private:
  bool mutated(Mutation mutation) const { return _rule.mutation == mutation || _rule.second == mutation; }

  int access_of(int v, int k) const { return v == 0 ? static_cast<int>(kAccessNone) : access_at(_rule.intents[v - 1], k); }
  bool changes(int v, int k) const { return access_of(v, k) == kAccessWrite || access_of(v, k) == kAccessRemove; }
  bool removal_at(int v, int k) const { return access_of(v, k) == kAccessRemove; }
  // "Nothing held" is one kind: nothing at the key, or a removal's record there.
  bool nothing_kind(int v, int k) const { return v == 0 || removal_at(v, k); }

  // Whether the floor binds a member at a key: it holds nothing there, or a removal's record below its floor, which came
  // late and is nothing too.
  // MUTATION late_record_lifts_floor: any record is something held, and the floor binds no more.
  bool bound_by_floor(const MemberState& me, int k) const {
    const Held held = me.key[k].cur;
    if (held.val() == 0) return true;
    return removal_at(held.val(), k) && held.whole() && held.ballot() < me.floor && !mutated(Mutation::kLateRecordLiftsFloor);
  }

  // A member that holds nothing at a key stands, there, at the floor of the set.
  int effective_promise(const MemberState& me, int k) const {
    int promised = me.key[k].prom;
    if (me.key[k].cur.val() == 0) promised = std::max<int>(promised, me.floor);
    return promised;
  }

  Derived derive(const State& s) const {
    Derived d;
    for (auto& row : d.decided) row.fill(-1);
    // A value is built on one sent before it, though not always on a lower id: repeat until nothing moves.
    for (int pass = 0; pass < kValues; ++pass) {
      for (int v = 1; v <= _rule.rounds; ++v) {
        const RoundState& rnd = s.rounds[v - 1];
        if (rnd.kind != kOwn) continue;
        d.exists |= bit(v);
        Mask all = 0;
        for (int k = 0; k < kKeys; ++k) {
          if (!has(_touched[v], k)) continue;
          const int parent = rnd.at_key[k];
          d.anc_at[v][k] = bit(parent) | d.anc_at[parent][k];
          d.count[v][k] = d.count[parent][k] + (changes(v, k) ? 1 : 0);
          all |= bit(parent) | d.anc[parent];
        }
        d.anc[v] = all;
      }
    }
    for (int v = 1; v <= _rule.rounds; ++v) d.names[v] = d.anc[v] & _offers & ~Mask{s.collected};
    for (int x = 1; x <= _rule.rounds; ++x) {
      const RoundState& rnd = s.rounds[x - 1];
      if (rnd.phase != kSent || count_bits(rnd.accepted_by) < kDecidingHalf) continue;
      if (rnd.kind == kOwn || rnd.kind == kReoffer) {
        const int v = rnd.kind == kOwn ? x : static_cast<int>(rnd.offer);
        for (int k = 0; k < kKeys; ++k) {
          if (has(_stored[v], k)) d.decided[k][x] = v;
        }
        d.decided_whole |= bit(v);
      } else {
        for (int k = 0; k < kKeys; ++k) {
          if (has(rnd.keys, k)) d.decided[k][x] = rnd.at_key[k];
        }
      }
    }
    // What an opening stood at is decided by it, an offer it could not show undecided among it. Where it stood at
    // nothing after a removal whose record was dropped, the removal stays the last thing decided.
    if (s.sealed != 0) {
      for (int k = 0; k < kKeys; ++k) {
        const int v = s.level[k];
        if (v != 0 || d.decided[k][s.sealed] < 0) d.decided[k][s.sealed] = v;
        if (_offer[v]) d.decided_whole |= bit(v);
      }
    }
    return d;
  }

  // The lowest ballot a value was decided under at a key; 0 where it never was.
  int first_decided(const Derived& d, int v, int k) const {
    for (int x = 1; x <= _rule.rounds; ++x) {
      if (d.decided[k][x] == v) return x;
    }
    return 0;
  }

  Views views_of_round(const RoundState& rnd, Mask members) const {
    Views views;
    for (int m = 0; m < kMembers; ++m) {
      if (!has(members, m)) continue;
      View& view = views.of[views.count++];
      view.cur = rnd.snap_cur[m];
      view.ben = rnd.snap_ben[m];
    }
    return views;
  }

  Views views_of_members(const State& s, Mask members) const {
    Views views;
    for (int m = 0; m < kMembers; ++m) {
      if (!has(members, m)) continue;
      View& view = views.of[views.count++];
      for (int k = 0; k < kKeys; ++k) {
        view.cur[k] = s.members[m].key[k].cur;
        view.ben[k] = s.members[m].key[k].ben;
      }
    }
    return views;
  }

  // The value with the highest ballot at a key among the answers. Where a member holds an offer found never
  // decided, what it kept beneath that offer stands for it.
  Held top_at(const Views& views, int k, Mask dropped, bool opening) const {
    Held best = kNothing;
    // MUTATION opening_misses_records: no digest of the records is compared, so where the opener holds nothing, a
    // member that holds only the record answers that it does not differ. Any member that answered may be the opener.
    // Where no answer has a value the record is kept: "nothing" and the record are one state to a reader.
    bool missed = false;
    if (opening && mutated(Mutation::kOpeningMissesRecords)) {
      bool nothing = false;
      bool value = false;
      for (int i = 0; i < views.count; ++i) {
        const int held = views.of[i].cur[k].val();
        nothing |= held == 0;
        value |= held != 0 && !removal_at(held, k);
      }
      missed = nothing && value;
    }
    for (int i = 0; i < views.count; ++i) {
      Held copy = views.of[i].cur[k];
      if (missed && removal_at(copy.val(), k)) copy = kNothing;
      // MUTATION opening_ignores_records: the opener takes no account of a removal's record.
      if (opening && mutated(Mutation::kOpeningIgnoresRecords) && removal_at(copy.val(), k)) copy = kNothing;
      if (has(dropped, copy.val())) {
        copy = views.of[i].ben[k];
        if (!copy.valid() || has(dropped, copy.val())) continue;
      }
      if (copy.ballot() > best.ballot() || (copy.ballot() == best.ballot() && copy.val() == best.val() && copy.whole())) best = copy;
    }
    return best;
  }

  // Rule (a): a member read holds the offer whole, or holds at one of its keys a value that names it.
  bool rule_a(const Derived& d, const Views& views, int offer) const {
    for (int i = 0; i < views.count; ++i) {
      for (int k = 0; k < kKeys; ++k) {
        if (!has(_stored[offer], k)) continue;
        const Held copy = views.of[i].cur[k];
        if (copy.val() == offer && copy.whole()) return true;
        // MUTATION rule_a_without_names: only a whole copy proves the offer decided.
        if (mutated(Mutation::kRuleAWithoutNames)) continue;
        if (has(d.names[copy.val()], offer)) return true;
      }
    }
    return false;
  }

  // Rule (b): at one of its keys a member read holds a value that is not the offer, does not name it, and has a
  // higher ballot than every copy of the offer read at that key.
  bool rule_b(const Derived& d, const Views& views, int offer) const {
    for (int k = 0; k < kKeys; ++k) {
      if (!has(_stored[offer], k)) continue;
      int highest_copy = -1;
      for (int i = 0; i < views.count; ++i) {
        const Held copy = views.of[i].cur[k];
        if (copy.val() != offer) continue;
        // MUTATION settle_by_count: the test is by the count of changes and not by the ballot.
        const int rank = mutated(Mutation::kSettleByCount) ? d.count[offer][k] : copy.ballot();
        highest_copy = std::max(highest_copy, rank);
      }
      for (int i = 0; i < views.count; ++i) {
        const Held other = views.of[i].cur[k];
        if (other.val() == offer || has(d.names[other.val()], offer)) continue;
        const int rank = mutated(Mutation::kSettleByCount) ? d.count[other.val()][k] : other.ballot();
        if (rank > highest_copy) return true;
      }
    }
    return false;
  }

  // What a proposer, or an opener, makes of the answers over the keys it read: the highest value at each key,
  // every offer not whole found there settled first, each in its turn.
  Settled resolve(const Derived& d, const Views& views, Mask keys, bool opening) const {
    Settled settled;
    Mask dropped = 0;
    for (int pass = 0; pass <= kValues; ++pass) {
      for (int k = 0; k < kKeys; ++k) {
        if (has(keys, k)) settled.top[k] = top_at(views, k, dropped, opening);
      }
      bool again = false;
      for (int k = 0; k < kKeys && !again; ++k) {
        if (!has(keys, k)) continue;
        const Held top = settled.top[k];
        const int offer = top.val();
        if (!_offer[offer] || top.whole() || has(settled.proven, offer)) continue;
        if ((_stored[offer] & ~keys) != 0) {
          // It reads every key of the offer, from the same members, under one ballot.
          settled.kind = SettleKind::kReread;
          return settled;
        }
        if (rule_a(d, views, offer)) {
          settled.proven |= bit(offer);
        } else if (rule_b(d, views, offer)) {
          dropped |= bit(offer);
          for (int k2 = 0; k2 < kKeys; ++k2) {
            if (has(keys, k2) && settled.top[k2].val() == offer) settled.drop_keys |= bit(k2);
          }
        } else if (opening) {
          // An opener takes the offer whole into the level: it may have been decided, and nothing shows it was not.
          settled.proven |= bit(offer);
        } else {
          settled.kind = SettleKind::kReoffer;
          settled.offer = offer;
          return settled;
        }
        again = true;
      }
      if (!again) break;
    }
    settled.kind = dropped != 0 ? SettleKind::kDrop : SettleKind::kTops;
    return settled;
  }

  // A proposer knows the state it read at a key decided when a member read holds it so marked, or a deciding
  // half of the members read hold it under one ballot.
  bool known_decided(const Settled& settled, const Views& views, int k) const {
    const Held top = settled.top[k];
    if (top.val() == 0 || top.whole() || has(settled.proven, top.val())) return true;
    int same_ballot = 0;
    for (int i = 0; i < views.count; ++i) {
      const Held copy = views.of[i].cur[k];
      if (copy.val() != top.val()) continue;
      if (copy.whole()) return true;
      if (copy.ballot() == top.ballot()) ++same_ballot;
    }
    return same_ballot >= kDecidingHalf;
  }

  static Step step_from(const State& s, ActionKind kind, int r, int m) {
    Step step;
    step.next = s;
    step.action.kind = kind;
    step.action.round = u8(r);
    step.action.member = u8(m);
    return step;
  }

  static void push_if_changed(const State& s, const Step& step, std::vector<Step>& out) {
    if (!(step.next == s)) out.push_back(step);
  }

  static Held beneath_or_nothing(Held beneath) { return beneath.valid() ? beneath : kNothing; }

  // A member lets an offer not yet whole go at the keys an incoming value does not cover: what it kept beneath
  // stands there again (safety N18, P13).
  void put_back_others(MemberState& me, int m, int offer, Mask covered, Action& action) const {
    // MUTATION no_put_back: the offer stays at its other keys.
    if (mutated(Mutation::kNoPutBack)) return;
    for (int k = 0; k < kKeys; ++k) {
      if (!has(_stored[offer], k) || has(covered, k)) continue;
      MemberKey& slot = me.key[k];
      if (slot.cur.val() != offer || slot.cur.whole()) continue;
      slot.cur = beneath_or_nothing(slot.ben);
      slot.ben = Held{};
      slot.forget_seen();
      clear_bit(me.stale, k);
      action.put_back = static_cast<std::uint16_t>(Mask{action.put_back} | bit(m * kKeys + k));
    }
  }

  // Where a learning lands, or raises a held copy, the member's promise rises to its ballot, as at an accept.
  void bind_promise(MemberKey& slot, int ballot) const {
    // MUTATION learning_does_not_bind: the promise is left where it was.
    if (mutated(Mutation::kLearningDoesNotBind)) return;
    slot.prom = u8(std::max<int>(slot.prom, ballot));
  }

  // The others were seen to hold the record, or to stand past it, at the ballot it was held under here until now.
  void forget_as_ballot_rises(MemberKey& slot) const {
    // MUTATION seen_kept_as_ballot_rises: what was seen under the lower ballot counts under the higher one.
    if (!mutated(Mutation::kSeenKeptAsBallotRises)) slot.forget_seen();
  }

  // Promise(r, m): the answer to a round's read, at every key it reads or at none.
  void promise(const State& s, int r, int m, std::vector<Step>& out) const {
    const RoundState& rnd = s.rounds[r - 1];
    const bool fresh = rnd.phase == kRereading;
    if (has(rnd.answered, m) || (fresh && !has(rnd.quorum, m))) return;
    const Mask keys = fresh ? kAllKeys : _touched[r];
    const MemberState& me = s.members[m];
    for (int k = 0; k < kKeys; ++k) {
      if (!has(keys, k)) continue;
      const int promised = effective_promise(me, k);
      // At the ballot itself only the fresh read passes, at a key the member already promised this round.
      if (r < promised || (r == promised && me.key[k].prom != r)) return;
    }
    Step step = step_from(s, ActionKind::kPromise, r, m);
    MemberState& mine = step.next.members[m];
    RoundState& next = step.next.rounds[r - 1];
    for (int k = 0; k < kKeys; ++k) {
      if (!has(keys, k)) continue;
      mine.key[k].prom = u8(r);
      next.snap_cur[m][k] = me.key[k].cur;
      next.snap_ben[m][k] = me.key[k].ben;
    }
    add_bit(next.answered, m);
    out.push_back(step);
  }

  // Decide(r, Q): the proposer settles what a deciding half or more answered and fixes the round's one payload.
  void decide(const State& s, const Derived& d, int r, Mask quorum, std::vector<Step>& out) const {
    const RoundState& rnd = s.rounds[r - 1];
    const Mask keys = rnd.phase == kRereading ? kAllKeys : _touched[r];
    const Views views = views_of_round(rnd, quorum);
    const Settled settled = resolve(d, views, keys, false);
    Step step = step_from(s, ActionKind::kDecide, r, 0);
    step.action.quorum = u8(quorum);
    RoundState& next = step.next.rounds[r - 1];
    next.snap_cur = {};
    next.snap_ben = {};
    next.answered = 0;
    next.quorum = 0;
    next.phase = kSent;
    switch (settled.kind) {
      case SettleKind::kReread:
        next.phase = kRereading;
        next.quorum = u8(quorum);
        step.action.outcome = kOutcomeReread;
        break;
      case SettleKind::kReoffer:
        next.kind = kReoffer;
        next.offer = u8(settled.offer);
        next.keys = u8(_stored[settled.offer]);
        step.action.outcome = kOutcomeReoffer;
        step.action.value = u8(settled.offer);
        break;
      case SettleKind::kDrop:
        // One round under the reader's ballot offers, at each key where the offer was the highest, the value
        // chosen there; the round's own intent is not sent.
        next.kind = kDrop;
        next.keys = u8(settled.drop_keys);
        for (int k = 0; k < kKeys; ++k) {
          if (has(settled.drop_keys, k)) next.at_key[k] = u8(settled.top[k].val());
        }
        step.action.outcome = kOutcomeDrop;
        break;
      case SettleKind::kTops: {
        // A key read and not changed is named by its decided state. A state the proposer does not know
        // decided it carries on by this round first, and the intent is not sent.
        Mask carry = 0;
        for (int k = 0; k < kKeys; ++k) {
          if (access_of(r, k) != kAccessRead) continue;
          // MUTATION read_key_accepted_counts: a value merely accepted is named as the decided state.
          if (mutated(Mutation::kReadKeyAcceptedCounts)) continue;
          if (!known_decided(settled, views, k)) carry |= bit(k);
        }
        if (carry != 0) {
          next.kind = kDrop;
          next.keys = u8(carry);
          for (int k = 0; k < kKeys; ++k) {
            if (has(carry, k)) next.at_key[k] = u8(settled.top[k].val());
          }
          step.action.outcome = kOutcomeCarry;
        } else {
          next.kind = kOwn;
          next.keys = u8(_stored[r]);
          for (int k = 0; k < kKeys; ++k) {
            if (has(_touched[r], k)) next.at_key[k] = u8(settled.top[k].val());
            // MUTATION took_value_never_at_key: a fault planted in the record, not the rule, so the order search is
            // shown to find one: at a key it changes, the round records a value that never stood there.
            if (mutated(Mutation::kTookValueNeverAtKey) && changes(r, k)) {
              for (int w = 1; w <= _rule.rounds; ++w) {
                if (w != r && !has(_touched[w], k)) {
                  next.at_key[k] = u8(w);
                  break;
                }
              }
            }
          }
          step.action.outcome = kOutcomeOwn;
        }
        break;
      }
    }
    out.push_back(step);
  }

  // The offers a payload names: a member must have been brought each whole before it accepts.
  Mask payload_names(const State& s, const Derived& d, const RoundState& rnd, int r) const {
    if (rnd.kind == kOwn) return d.names[r];
    if (rnd.kind == kReoffer) return d.names[rnd.offer];
    Mask names = 0;
    for (int k = 0; k < kKeys; ++k) {
      if (!has(rnd.keys, k)) continue;
      const int v = rnd.at_key[k];
      names |= d.names[v];
      // A copy of an offer's value names the offer.
      if (_offer[v]) names |= bit(v) & ~Mask{s.collected};
    }
    return names;
  }

  // Whether a member holds, at a key an offer reads, the state the offer names there.
  bool holds_named(const MemberState& me, int k, int named) const {
    // MUTATION read_key_any_value: the member accepts over whatever it holds there.
    if (mutated(Mutation::kReadKeyAnyValue)) return true;
    const int held = me.key[k].cur.val();
    if (nothing_kind(named, k)) {
      if (nothing_kind(held, k)) return true;
      // MUTATION read_key_nothing_held_by_value: a member that holds a value takes an offer naming nothing held.
      return mutated(Mutation::kReadKeyNothingHeldByValue);
    }
    return held == named;
  }

  // Accept(r, m): any time after the round has sent, any number of times; at every key of the payload in one
  // write or at none.
  void accept(const State& s, const Derived& d, int r, int m, std::vector<Step>& out) const {
    const RoundState& rnd = s.rounds[r - 1];
    const MemberState& me = s.members[m];
    const Mask keys = rnd.keys;
    for (int k = 0; k < kKeys; ++k) {
      if (!has(keys, k)) continue;
      if (r < effective_promise(me, k)) return;
      // A second copy of an accept taken before the record was dropped is refused whole, like any below the floor.
      // MUTATION accept_at_floor_again: an accept at exactly the floor is always taken.
      if (bound_by_floor(me, k) && r == me.floor && me.floor_open == 0 && !mutated(Mutation::kAcceptAtFloorAgain)) return;
    }
    // MUTATION accept_naming_without_whole: a value is accepted though an offer it names is not whole here.
    if (!mutated(Mutation::kAcceptNamingWithoutWhole) && (payload_names(s, d, rnd, r) & ~Mask{me.known}) != 0) return;
    if (rnd.kind == kOwn) {
      for (int k = 0; k < kKeys; ++k) {
        if (!has(keys, k) || access_of(r, k) != kAccessRead) continue;
        if (me.key[k].cur.val() != r && !holds_named(me, k, rnd.at_key[k])) return;
      }
    }
    Step step = step_from(s, ActionKind::kAccept, r, m);
    MemberState& mine = step.next.members[m];
    for (int k = 0; k < kKeys; ++k) {
      if (!has(keys, k)) continue;
      const int incoming = rnd.kind == kOwn ? r : rnd.kind == kReoffer ? static_cast<int>(rnd.offer) : static_cast<int>(rnd.at_key[k]);
      // A copy of an offer's value carried by a drop round is of an offer its proposer knew decided.
      // So is one of an offer this member was already told is decided.
      // MUTATION known_offer_taken_unmarked: the member takes it as an offer not known decided.
      const bool told = has(me.known, incoming) && !mutated(Mutation::kKnownOfferTakenUnmarked);
      const bool marked = _offer[incoming] && (rnd.kind == kDrop || told);
      const bool pending = _offer[incoming] && !marked;
      MemberKey& slot = mine.key[k];
      const Held held = slot.cur;
      if (held.val() == incoming) {
        // The same value again under this ballot: what was kept beneath is kept (safety P3).
        slot.cur = Held::of(incoming, r, held.whole() || marked);
        if (r > held.ballot()) forget_as_ballot_rises(slot);
        if (slot.cur.whole()) {
          slot.ben = Held{};
        } else if (mutated(Mutation::kReacceptLosesBeneath)) {
          // MUTATION reaccept_loses_beneath: accepting the offer again forgets what it replaced.
          slot.ben = Held{};
        }
      } else {
        Held base = held;
        if (_offer[held.val()] && !held.whole() && !has(d.anc[incoming], held.val())) {
          // Neither that offer nor a value that came through it: the offer is let go at its other keys, and
          // what is kept beneath here is what the offer kept, never the offer.
          put_back_others(mine, m, held.val(), keys, step.action);
          // MUTATION beneath_is_old_offer: the old offer itself is kept beneath.
          if (!mutated(Mutation::kBeneathIsOldOffer)) base = beneath_or_nothing(slot.ben);
        }
        slot.cur = Held::of(incoming, r, marked);
        slot.ben = pending ? base : Held{};
        slot.forget_seen();
        clear_bit(mine.stale, k);
        if (rnd.kind == kOwn && access_of(r, k) == kAccessRead) {
          const int named = rnd.at_key[k];
          if (held.val() == named) {
            // The naming is the proposer's word that the state is decided: the member takes it as decided.
            slot.ben = slot.ben.marked_whole();
          } else if (!(nothing_kind(named, k) && nothing_kind(held.val(), k))) {
            add_bit(mine.stale, k);
          }
        }
      }
      slot.prom = u8(r);
    }
    add_bit(step.next.rounds[r - 1].accepted_by, m);
    push_if_changed(s, step, out);
  }

  // A decided value brought to a member: marked where held, landed where what is held has a lower ballot,
  // left where the member is past it (safety P1). Told: what a told record brings, taken whatever the floor.
  void land(MemberState& me, int m, const Derived& d, int v, int ballot, Action& action, Mask leave = 0, bool told = false) const {
    // At a key where the member holds nothing it takes nothing at or below its floor, but a removal's own record
    // and what the accept still open at the floor would bring. An offer is taken whole or not at all.
    // MUTATION learning_refused_at_floor: a learning at the open floor is refused key by key, and counts as brought.
    const bool by_key = mutated(Mutation::kLearningRefusedAtFloor);
    for (int k = 0; k < kKeys && !by_key && !told; ++k) {
      if (!has(_stored[v], k) || !bound_by_floor(me, k) || removal_at(v, k)) continue;
      if (ballot < me.floor || (ballot == me.floor && me.floor_open == 0)) return;
    }
    for (int k = 0; k < kKeys; ++k) {
      if (!has(_stored[v], k) || has(leave, k)) continue;
      MemberKey& slot = me.key[k];
      const Held held = slot.cur;
      if (held.val() == v) {
        slot.cur = Held::of(v, std::max(held.ballot(), ballot), true);
        slot.ben = Held{};
        if (ballot > held.ballot()) {
          bind_promise(slot, ballot);
          forget_as_ballot_rises(slot);
        }
        continue;
      }
      // MUTATION learn_lands_whatever_ballot: a learning lands over a value with a higher ballot.
      if (held.ballot() >= ballot && !mutated(Mutation::kLearnLandsWhateverBallot)) continue;
      if (by_key && !told && bound_by_floor(me, k) && ballot <= me.floor && !removal_at(v, k)) continue;
      if (_offer[held.val()] && !held.whole() && !has(d.anc[v], held.val())) put_back_others(me, m, held.val(), _stored[v], action);
      slot.cur = Held::of(v, ballot, true);
      slot.ben = Held{};
      slot.forget_seen();
      clear_bit(me.stale, k);
      bind_promise(slot, ballot);
      // Holding nothing the member stood here at its floor, and a promise never falls: what it takes below the floor
      // leaves it promised at the floor.
      // MUTATION taken_below_floor_unbound: the promise is the ballot of what was taken.
      if (held.val() == 0 && !mutated(Mutation::kTakenBelowFloorUnbound)) slot.prom = std::max(slot.prom, me.floor);
    }
    if (_offer[v]) add_bit(me.known, v);
  }

  // Learn(v at x, m): what a decided round's proposer, or a late copy from an exchange, tells any member.
  void learn(const State& s, const Derived& d, int v, int ballot, int m, std::vector<Step>& out) const {
    if ((d.names[v] & ~Mask{s.members[m].known}) != 0) return;
    Step step = step_from(s, ActionKind::kLearn, 0, m);
    step.action.value = u8(v);
    step.action.ballot = u8(ballot);
    land(step.next.members[m], m, d, v, ballot, step.action);
    push_if_changed(s, step, out);
  }

  void learnings(const State& s, const Derived& d, int x, Mask live, std::vector<Step>& out) const {
    const RoundState& rnd = s.rounds[x - 1];
    for (int m = 0; m < kMembers; ++m) {
      if (!has(live, m)) continue;
      if (rnd.kind == kOwn) {
        if (_stored[x] != 0) learn(s, d, x, x, m, out);
      } else if (rnd.kind == kReoffer) {
        learn(s, d, rnd.offer, x, m, out);
      } else {
        // A plain value carried on is learnt at its key. A copy of an offer carried at one key is not: the
        // offer is learnt under the ballot it was decided whole.
        for (int k = 0; k < kKeys; ++k) {
          const int v = rnd.at_key[k];
          if (has(rnd.keys, k) && v != 0 && !_offer[v]) learn(s, d, v, x, m, out);
        }
      }
    }
  }

  // Collect(O): every member holds the offer whole or stands past it at every key; it leaves the names.
  void collect(const State& s, const Derived& d, int offer, std::vector<Step>& out) const {
    if (!_offer[offer] || !has(d.exists, offer) || has(s.collected, offer)) return;
    for (int m = 0; m < kMembers; ++m) {
      for (int k = 0; k < kKeys; ++k) {
        if (!has(_stored[offer], k)) continue;
        const Held held = s.members[m].key[k].cur;
        if (!((held.val() == offer && held.whole()) || has(d.anc[held.val()], offer))) return;
      }
    }
    Step step = step_from(s, ActionKind::kCollect, 0, 0);
    step.action.value = u8(offer);
    add_bit(step.next.collected, offer);
    // MUTATION collection_drops_whole_mark: a standing copy loses its whole mark with the offer's record.
    if (mutated(Mutation::kCollectionDropsWholeMark)) {
      for (int m = 0; m < kMembers; ++m) {
        for (int k = 0; k < kKeys; ++k) {
          Held& copy = step.next.members[m].key[k].cur;
          if (copy.val() == offer) copy = copy.unmarked();
        }
      }
    }
    out.push_back(step);
  }

  // Whether a member holds a decided removal or stands past it at the key: by ballot, never by count, and against the
  // ballot of the copy the asking member holds. A removal carried on is decided again under a higher ballot, and a value
  // sent between the two may be held at one member, never decided: it stands above the first ballot and not the second.
  bool counted(const Derived& d, const MemberState& other, Held copy, int k) const {
    const Held held = other.key[k].cur;
    const int record = copy.val();
    // MUTATION drop_counts_by_first_decision: the test is against the ballot the removal was first decided at.
    const int decided_at = mutated(Mutation::kDropCountsByFirstDecision) ? first_decided(d, record, k) : copy.ballot();
    // MUTATION drop_by_floors: a member whose floor covers the removal counts, whatever it holds.
    if (mutated(Mutation::kDropByFloors) && other.floor >= decided_at) return true;
    if (held.val() == record) {
      // MUTATION drop_counts_lower_ballot_copy: a copy below the ballot of the asking member's counts.
      const bool high_enough = held.ballot() >= decided_at || mutated(Mutation::kDropCountsLowerBallotCopy);
      return high_enough && (!_offer[record] || held.whole());
    }
    if (held.val() == 0) return held.ballot() > decided_at;
    // MUTATION drop_while_value_held_below: a value held below the removal's ballot counts as past it.
    const bool above = held.ballot() > decided_at || mutated(Mutation::kDropWhileValueHeldBelow);
    // MUTATION drop_counts_offer_not_whole: a copy of an offer not yet whole counts as standing past.
    const bool settled_copy = !_offer[held.val()] || held.whole() || mutated(Mutation::kDropCountsOfferNotWhole);
    return above && settled_copy;
  }

  // Tell(a -> b, k): a offers the record it knows decided to b, which it has not yet seen hold it, with the
  // members a has seen. b takes it where what it holds is lower, whatever its floors.
  void tell(const State& s, const Derived& d, int a, int b, int k, std::vector<Step>& out) const {
    const MemberKey& mine = s.members[a].key[k];
    const Held record = mine.cur;
    const int v = record.val();
    if (!removal_at(v, k) || !record.whole() || has(mine.seen, b)) return;
    Step step = step_from(s, ActionKind::kTell, 0, a);
    step.action.other = u8(b);
    step.action.key = u8(k);
    MemberState& taker = step.next.members[b];
    bool took = false;
    if (!counted(d, taker, record, k)) {
      if (taker.key[k].cur.ballot() >= record.ballot() || (d.names[v] & ~Mask{taker.known}) != 0) return;
      // The removal's own record is taken whatever the floor: brought late it is nothing. At the offer's other keys
      // the giver answers with what it holds now. Where the taker holds nothing and the floor covers the offer, it
      // takes the offer from a giver that still holds it, leaves the key where the giver holds nothing either, and
      // takes none of it from a giver that stands past it there.
      // MUTATION tell_ignores_floor: the offer is brought whole, whatever the floor and whatever the giver holds.
      Mask leave = 0;
      for (int j = 0; j < kKeys && !mutated(Mutation::kTellIgnoresFloor); ++j) {
        if (!has(_stored[v], j) || removal_at(v, j) || !bound_by_floor(taker, j) || record.ballot() > taker.floor) continue;
        const int given = s.members[a].key[j].cur.val();
        if (given == v) continue;
        if (given != 0) return;
        leave |= bit(j);
      }
      land(taker, b, d, v, record.ballot(), step.action, leave, true);
      took = true;
      if (!counted(d, taker, record, k)) {
        push_if_changed(s, step, out);
        return;
      }
    }
    add_bit(step.next.members[a].key[k].seen, b);
    MemberKey& giver = step.next.members[a].key[k];
    // A promise outlives its record's drop only in the floor, so the floor is told with it.
    giver.seen_prom = std::max({giver.seen_prom, taker.key[k].prom, taker.floor});
    // MUTATION seen_passed_across_ballots: a taker that holds the record under a higher ballot is told too.
    const bool same_ballot = taker.key[k].cur.ballot() == record.ballot() || mutated(Mutation::kSeenPassedAcrossBallots);
    if (taker.key[k].cur.val() == v && same_ballot) {
      // That a member held the removal is a fact about that member, true whoever saw it.
      Mask gained = Mask{mine.seen} | bit(a);
      // MUTATION seen_set_not_passed: the taker learns of the giver alone, and a member that already holds
      // the record learns nothing.
      if (mutated(Mutation::kSeenSetNotPassed)) gained = took ? bit(a) : 0u;
      taker.key[k].seen = u8((Mask{taker.key[k].seen} | gained) & ~bit(b) & kAllMembers);
      taker.key[k].seen_prom = std::max({taker.key[k].seen_prom, mine.seen_prom, mine.prom, step.next.members[a].floor});
    }
    push_if_changed(s, step, out);
  }

  // Drop(m, k): a member drops a record it knows decided once every member holds the removal or stands past
  // it. No floor is read; the member's own floor rises.
  void drop_record(const State& s, int m, int k, std::vector<Step>& out) const {
    const MemberKey& slot = s.members[m].key[k];
    const Held record = slot.cur;
    if (!removal_at(record.val(), k) || !record.whole()) return;
    // From the decision that ends a seat until the opening after it no record is dropped, but by a member that has not
    // learnt of the decision yet: that one still waits for every member, the ended one among them.
    // MUTATION drop_while_opening: a member drops one without waiting for the member whose seat ended.
    const Mask gone = s.ended != 0 && mutated(Mutation::kDropWhileOpening) ? bit(s.ended - 1) : Mask{0};
    const Mask seen = Mask{slot.seen} | bit(m) | gone;
    // MUTATION drop_at_deciding_half: a deciding half seen to hold it is enough.
    const bool enough = mutated(Mutation::kDropAtDecidingHalf) ? count_bits(seen) >= kDecidingHalf : seen == kAllMembers;
    if (!enough) return;
    Step step = step_from(s, ActionKind::kDropRecord, 0, m);
    step.action.key = u8(k);
    MemberState& me = step.next.members[m];
    // MUTATION no_ballot_floor: the drop raises no floor.
    if (!mutated(Mutation::kNoBallotFloor)) {
      // A member that promised a round before it took the removal answered it with the value removed. The floor
      // rises to the highest such promise, so that no such round reads "nothing" here.
      // MUTATION seen_without_promise: the floor rises to this member's own ballots only.
      const int seen_prom = mutated(Mutation::kSeenWithoutPromise) ? 0 : int{slot.seen_prom};
      const int raised = std::max<int>({me.floor, slot.prom, record.ballot(), seen_prom});
      if (raised == record.ballot()) {
        me.floor_open = 0;
      } else if (raised > me.floor) {
        me.floor_open = raised == slot.prom ? 1 : 0;
      }
      me.floor = u8(raised);
    }
    me.key[k] = MemberKey{};
    clear_bit(me.stale, k);
    out.push_back(step);
  }

  // Restart(m): what m has seen is in memory only.
  void restart(const State& s, int m, std::vector<Step>& out) const {
    Step step = step_from(s, ActionKind::kRestart, 0, m);
    for (int k = 0; k < kKeys; ++k) step.next.members[m].key[k].forget_seen();
    push_if_changed(s, step, out);
  }

  // Backup(m), once: a copy is made of what m holds. The rule never reads it, so only the mutation makes one.
  void backup(const State& s, int m, std::vector<Step>& out) const {
    if (!mutated(Mutation::kRestoredSeatFromCopy) || s.copy_of != 0 || s.sealed != 0) return;
    Step step = step_from(s, ActionKind::kBackup, 0, m);
    step.next.copy_of = u8(m + 1);
    step.next.copy = s.members[m];
    out.push_back(step);
  }

  int highest_started(const State& s) const {
    int started = 0;
    for (int r = 1; r <= _rule.rounds; ++r) {
      if (s.rounds[r - 1].phase != kGathering || s.rounds[r - 1].answered != 0) started = r;
    }
    return started;
  }

  // EndSeat(m), once: the decision that ends the seat of m, which was put back from a copy and takes no part from
  // here. ReadSeat(m): the opener reads another member, which takes nothing more until the opening, so what was read
  // is what it still holds.
  void end_seat(const State& s, int m, std::vector<Step>& out) const {
    if (s.ended != 0) {
      Step read = step_from(s, ActionKind::kReadSeat, 0, m);
      add_bit(read.next.closed, m);
      out.push_back(read);
      return;
    }
    if (s.sealed != 0 || s.closed != 0 || s.lost != 0 || highest_started(s) == 0) return;
    Step end = step_from(s, ActionKind::kEndSeat, 0, m);
    end.next.ended = u8(m + 1);
    add_bit(end.next.closed, m);
    out.push_back(end);
  }

  // Reseat(m), once: m was put back from an older copy, so its seat ends and with it the formation. The opener
  // reads the two other members and never m, and every seat of the next formation starts from what it stood at.
  // With --carried m's store was whole when its seat ended, and is read where one of the others is gone for good.
  // A seat given late is one that is not scheduled for a while, so it needs no action of its own.
  void reseat(const State& s, const Derived& d, int m, Mask answered, std::vector<Step>& out) const {
    if (s.sealed != 0 || s.lost != 0 || (s.closed != 0 && s.ended == 0)) return;
    const int started = highest_started(s);
    if (started == 0 || started == _rule.rounds) return;
    const bool from_copy = mutated(Mutation::kRestoredSeatFromCopy);
    if (from_copy && s.copy_of != m + 1) return;
    const Settled settled = resolve(d, views_of_members(s, answered), kAllKeys, true);
    Step step = step_from(s, ActionKind::kReseat, 0, m);
    step.action.quorum = u8(answered);
    State& next = step.next;
    next.sealed = u8(started);
    next.ended = 0;
    next.closed = 0;
    Mask known = 0;
    for (int k = 0; k < kKeys; ++k) {
      const int v = settled.top[k].val();
      next.level[k] = u8(v);
      known |= (bit(v) | d.anc[v]) & _offers;
    }
    for (int other = 0; other < kMembers; ++other) {
      if (has(answered, other)) known |= s.members[other].known;
    }
    for (int seat = 0; seat < kMembers; ++seat) {
      MemberState& me = next.members[seat];
      const bool fresh = seat == m || !has(answered, seat);
      if (fresh) me = MemberState{};
      me.known = u8(known);
      me.stale = 0;
      me.floor_open = 0;
      for (int k = 0; k < kKeys; ++k) {
        MemberKey& slot = me.key[k];
        const int v = next.level[k];
        if (slot.cur.val() != v) slot.forget_seen();
        // What a member was seen to hold is of one incarnation, and ends with it.
        // MUTATION seen_outlives_incarnation: the restored member still counts as seen.
        if (!mutated(Mutation::kSeenOutlivesIncarnation)) clear_bit(slot.seen, m);
        for (int other = 0; other < kMembers; ++other) {
          if (!has(answered, other)) clear_bit(slot.seen, other);
        }
        slot.cur = v == 0 ? kNothing : Held::of(v, started, true);
        slot.ben = Held{};
      }
    }
    if (_rule.late_start && !from_copy) {
      for (MemberKey& slot : next.members[m].key) slot = MemberKey{};
      add_bit(next.closed, m);
    }
    // MUTATION restored_seat_from_copy: the restored member answers with what its old store held.
    if (from_copy) next.members[m] = s.copy;
    next.copy_of = 0;
    next.copy = MemberState{};
    for (int r = 1; r <= started; ++r) {
      RoundState& rnd = next.rounds[r - 1];
      if (rnd.phase != kSent) {
        rnd = RoundState{};
      } else if (count_bits(rnd.accepted_by) < kDecidingHalf) {
        rnd.accepted_by = 0;
      }
    }
    out.push_back(step);
  }

  // Whether the opening is done and m, the restored member, has not yet had its start: it answers nothing.
  bool seat_waits(const State& s, int m) const { return _rule.late_start && s.sealed != 0 && s.ended == 0 && has(s.closed, m); }

  // StartSeat(m): the restored member takes what its opening stood at, however far the others have gone since.
  void start_seat(const State& s, int m, std::vector<Step>& out) const {
    Step step = step_from(s, ActionKind::kStartSeat, 0, m);
    clear_bit(step.next.closed, m);
    for (int k = 0; k < kKeys; ++k) {
      const int v = s.level[k];
      step.next.members[m].key[k].cur = v == 0 ? kNothing : Held::of(v, s.sealed, true);
    }
    out.push_back(step);
  }

  // Close(m): m takes nothing more. Lose(m): m is gone with what it held.
  void close_or_lose(const State& s, int m, std::vector<Step>& out) const {
    if (s.ended != 0) return;
    Step closing = step_from(s, ActionKind::kClose, 0, m);
    add_bit(closing.next.closed, m);
    out.push_back(closing);
    if (count_bits(s.lost) < kMembers - 1) {
      Step losing = step_from(s, ActionKind::kLose, 0, m);
      add_bit(losing.next.lost, m);
      out.push_back(losing);
    }
  }

 public:
  // What must hold in every state. The names of the checks are the ones README.md explains.
  std::optional<Violation> check(const State& s) const {
    const Derived d = derive(s);
    if (auto bad = check_order_at_a_key(s, d)) return bad;
    if (auto bad = check_no_tearing(d)) return bad;
    if (auto bad = check_named_states(s, d)) return bad;
    if (auto bad = check_members(s, d)) return bad;
    if (auto bad = check_no_skew(s, d)) return bad;
    return check_openings(s, d);
  }

  // What must hold of a step: a held ballot goes down only where an offer is put back or a record dropped.
  std::optional<Violation> check_step(const State& before, const Step& step) const {
    if (step.action.kind == ActionKind::kDropRecord || step.action.kind == ActionKind::kReseat) return std::nullopt;
    for (int m = 0; m < kMembers; ++m) {
      for (int k = 0; k < kKeys; ++k) {
        const int was = before.members[m].key[k].cur.ballot();
        const int is = step.next.members[m].key[k].cur.ballot();
        if (is < was && !has(step.action.put_back, m * kKeys + k)) {
          return Violation{"ballot_goes_down", "m" + std::to_string(m) + " at " + key_letter(k) + " went from ballot " + std::to_string(was) + " to " +
                                                   std::to_string(is) + " with nothing put back"};
        }
      }
    }
    return std::nullopt;
  }

  // Whether some member holds a removal's record it knows decided: where the telling has work to do.
  bool telling_pending(const State& s) const {
    for (const MemberState& me : s.members) {
      for (int k = 0; k < kKeys; ++k) {
        if (removal_at(me.key[k].cur.val(), k) && me.key[k].cur.whole()) return true;
      }
    }
    return false;
  }

  std::string value_text(int v) const {
    if (v == 0) return "nothing";
    return "v" + std::to_string(v) + "(" + intent_name(_rule.intents[v - 1]) + ")";
  }

  std::string action_text(const Action& a) const {
    const std::string r = "r" + std::to_string(int{a.round});
    const std::string m = "m" + std::to_string(int{a.member});
    std::string text;
    switch (a.kind) {
      case ActionKind::kPromise:
        text = m + " promises " + r + " and answers its read";
        break;
      case ActionKind::kDecide:
        text = r + " reads " + members_text(a.quorum) + ": ";
        if (a.outcome == kOutcomeOwn) text += "sends its own change";
        if (a.outcome == kOutcomeReoffer) text += "offers " + value_text(a.value) + " again whole";
        if (a.outcome == kOutcomeDrop) text += "found an offer never decided, offers what stands without it";
        if (a.outcome == kOutcomeCarry) text += "carries on the state it reads, not known decided";
        if (a.outcome == kOutcomeReread) text += "reads every key of an offer it found";
        break;
      case ActionKind::kAccept:
        text = m + " accepts what " + r + " sent";
        break;
      case ActionKind::kLearn:
        text = m + " learns " + value_text(a.value) + " decided at ballot " + std::to_string(int{a.ballot});
        break;
      case ActionKind::kCollect:
        text = value_text(a.value) + " leaves the names";
        break;
      case ActionKind::kClose:
        text = m + " closes";
        break;
      case ActionKind::kLose:
        text = m + " is lost";
        break;
      case ActionKind::kTell:
        text = m + " tells m" + std::to_string(int{a.other}) + " of the record at " + key_letter(a.key);
        break;
      case ActionKind::kDropRecord:
        text = m + " drops the record at " + key_letter(a.key);
        break;
      case ActionKind::kRestart:
        text = m + " restarts and forgets which members it saw hold a record";
        break;
      case ActionKind::kBackup:
        text = "a copy is made of " + m;
        break;
      case ActionKind::kEndSeat:
        text = "it is decided that the seat of " + m + " ends" + (_rule.carried ? ", its store kept whole" : ": it was put back from a copy");
        break;
      case ActionKind::kReadSeat:
        text = "the opener reads " + m + ", which takes nothing more";
        break;
      case ActionKind::kReseat:
        text = "an opening over " + members_text(a.quorum) + " gives every seat its start, " + m + "'s a new one";
        break;
      case ActionKind::kStartSeat:
        text = m + "'s new seat starts from what the opening stood at";
        break;
    }
    if (a.put_back != 0) text += " (an offer is put back)";
    return text;
  }

  std::string state_text(const State& s) const {
    std::string text;
    if (s.sealed != 0) text += "      opened again above ballot " + std::to_string(int{s.sealed}) + "\n";
    for (int m = 0; m < kMembers; ++m) {
      const MemberState& me = s.members[m];
      text += "      m" + std::to_string(m);
      if (has(s.closed, m)) text += " closed";
      if (has(s.lost, m)) text += " lost";
      for (int k = 0; k < kKeys; ++k) {
        const MemberKey& slot = me.key[k];
        text += std::string("  ") + key_letter(k) + "=" + value_text(slot.cur.val()) + "@" + std::to_string(slot.cur.ballot());
        if (slot.cur.val() != 0 && slot.cur.whole()) text += "*";
        if (slot.ben.valid()) text += " over " + value_text(slot.ben.val()) + "@" + std::to_string(slot.ben.ballot());
        text += " promised " + std::to_string(int{slot.prom});
        if (slot.seen != 0) text += " seen " + members_text(slot.seen);
      }
      if (me.floor != 0) text += "  floor " + std::to_string(int{me.floor}) + (me.floor_open != 0 ? " open" : "");
      text += '\n';
    }
    return text;
  }

 private:
  // The value a chain began with at a key, after the last removal it came through.
  int born(const State& s, int v, int k) const {
    for (int guard = 0; guard < kValues && v != 0 && has(_touched[v], k); ++guard) {
      const int parent = s.rounds[v - 1].at_key[k];
      if (nothing_kind(parent, k)) break;
      v = parent;
    }
    return v;
  }

  // Whether `later` may stand at a key where `earlier` was decided under ballot x: the same value, one that came
  // through it, or, where nothing was held, nothing still or a value born under a higher ballot. A value sent
  // before a removal was decided and standing after it is a removed value come back.
  bool succeeds(const State& s, const Derived& d, int earlier, int x, int later, int k) const {
    if (later == earlier) return true;
    if (earlier != 0 && has(d.anc_at[later][k], earlier)) return true;
    if (!nothing_kind(earlier, k)) return false;
    return nothing_kind(later, k) || born(s, later, k) > x;
  }

  // Whether an offer's result at a key was removed since, or by the offer itself, and `standing` came after.
  bool removed_since(const State& s, const Derived& d, int offer, int k, int standing) const {
    for (int x = 1; x <= _rule.rounds; ++x) {
      const int w = d.decided[k][x];
      if (w <= 0 || !removal_at(w, k) || (w != offer && !has(d.anc[w], offer))) continue;
      if (nothing_kind(standing, k) || born(s, standing, k) > x) return true;
    }
    return false;
  }

  bool at_or_past(const State& s, const Derived& d, int offer, int k, int standing) const {
    return standing == offer || has(d.anc[standing], offer) || removed_since(s, d, offer, k, standing);
  }

  // Each decided value at a key succeeds the one decided there before it.
  std::optional<Violation> check_order_at_a_key(const State& s, const Derived& d) const {
    for (int k = 0; k < kKeys; ++k) {
      int before = 0;
      for (int x = 1; x <= _rule.rounds; ++x) {
        const int v = d.decided[k][x];
        if (v < 0) continue;
        if (before != 0 && !succeeds(s, d, d.decided[k][before], before, v, k)) {
          return Violation{"decided_value_lost", std::string("at ") + key_letter(k) + " " + value_text(d.decided[k][before]) + " was decided at ballot " +
                                                     std::to_string(before) + " and " + value_text(v) + ", which did not come through it, at ballot " +
                                                     std::to_string(x)};
        }
        before = x;
      }
    }
    return std::nullopt;
  }

  // A decided value that is an offer, or came through one, has that offer decided at all its keys.
  std::optional<Violation> check_no_tearing(const Derived& d) const {
    for (int k = 0; k < kKeys; ++k) {
      for (int x = 1; x <= _rule.rounds; ++x) {
        const int v = d.decided[k][x];
        if (v <= 0) continue;
        const Mask through = (bit(v) | d.anc[v]) & _offers & ~d.decided_whole;
        if (through == 0) continue;
        return Violation{"offer_torn", value_text(v) + " is decided at " + key_letter(k) + " and came through " + value_text(std::countr_zero(through)) +
                                           ", which was never decided whole"};
      }
    }
    return std::nullopt;
  }

  // An offer names, at a key it reads and does not change, a decided state; and a member that holds the offer
  // took it over that state, so it holds what the key stands at.
  std::optional<Violation> check_named_states(const State& s, const Derived& d) const {
    for (int v = 1; v <= _rule.rounds; ++v) {
      if (!has(d.exists, v)) continue;
      for (int k = 0; k < kKeys; ++k) {
        if (access_of(v, k) != kAccessRead) continue;
        const int named = s.rounds[v - 1].at_key[k];
        if (named != 0 && first_decided(d, named, k) == 0) {
          return Violation{"named_state_not_decided",
                           value_text(v) + " names " + value_text(named) + " at " + key_letter(k) + ", which no deciding half accepted"};
        }
      }
    }
    for (int m = 0; m < kMembers; ++m) {
      for (int k = 0; k < kKeys; ++k) {
        if (has(s.members[m].stale, k)) {
          return Violation{"named_state_not_held", "m" + std::to_string(m) + " holds " + value_text(s.members[m].key[k].cur.val()) + " at " + key_letter(k) +
                                                       " and never held the state it names there"};
        }
      }
    }
    return std::nullopt;
  }

  // Each member by itself: what is marked decided was decided; an offer is held at all its keys or at none; and
  // a value that came through an offer is held only with that offer whole, or past, at each of its keys.
  std::optional<Violation> check_members(const State& s, const Derived& d) const {
    for (int m = 0; m < kMembers; ++m) {
      const MemberState& me = s.members[m];
      for (int k = 0; k < kKeys; ++k) {
        for (const Held copy : {me.key[k].cur, me.key[k].ben}) {
          if (!copy.valid() || copy.val() == 0 || !copy.whole()) continue;
          const bool decided = _offer[copy.val()] ? has(d.decided_whole, copy.val()) : first_decided(d, copy.val(), k) != 0;
          if (!decided) {
            return Violation{"marked_and_not_decided",
                             "m" + std::to_string(m) + " holds " + value_text(copy.val()) + " at " + key_letter(k) + " as decided, and it was not"};
          }
        }
        const Held cur = me.key[k].cur;
        for (int offer = 1; offer <= _rule.rounds; ++offer) {
          if (!_offer[offer] || (cur.val() != offer && !has(d.anc[cur.val()], offer))) continue;
          const bool wants_whole = cur.val() != offer || cur.whole();
          for (int k2 = 0; k2 < kKeys; ++k2) {
            if (!has(_stored[offer], k2)) continue;
            const Held other = me.key[k2].cur;
            if (other.val() == offer ? other.whole() == wants_whole : at_or_past(s, d, offer, k2, other.val())) continue;
            return Violation{"member_torn", "m" + std::to_string(m) + " holds " + value_text(cur.val()) + " at " + key_letter(k) + " and " +
                                                value_text(other.val()) + " at " + key_letter(k2) + ", where " + value_text(offer) + " belongs"};
          }
        }
      }
    }
    return std::nullopt;
  }

  // What a value found at a key: the value it took there, or, where that value only read the key, what that one
  // found. An offer is held at every key it is stored at, the keys it only reads among them, so the value held
  // there names the state it read and changes nothing.
  int found_at(const State& s, int v, int k) const {
    int found = v == 0 ? 0 : s.rounds[v - 1].at_key[k];
    for (int guard = 0; guard < kValues && found != 0 && access_of(found, k) == kAccessRead; ++guard) found = s.rounds[found - 1].at_key[k];
    return found;
  }

  // Whether the changes left can follow, one at a time, on what stands at each key: each acts on what it found
  // there, nothing held being one kind, and those that changed a key keep the order they were decided in there.
  bool order_exists(const State& s, const Derived& d, Mask left, const std::array<int, kKeys>& standing) const {
    if (left == 0) return true;
    for (int v = 1; v <= _rule.rounds; ++v) {
      if (!has(left, v) || (d.anc[v] & left) != 0) continue;
      bool fits = true;
      std::array<int, kKeys> then = standing;
      for (int k = 0; k < kKeys && fits; ++k) {
        if (!has(_touched[v], k)) continue;
        const int read = found_at(s, v, k);
        fits = read == standing[k] || (nothing_kind(read, k) && nothing_kind(standing[k], k));
        if (!changes(v, k)) continue;
        then[k] = v;
        const int mine = first_decided(d, v, k);
        for (int w = 1; w <= _rule.rounds && fits; ++w) {
          if (w == v || !has(left, w) || !changes(w, k)) continue;
          const int theirs = first_decided(d, w, k);
          if (mine != 0 && theirs != 0 && theirs < mine) fits = false;
        }
      }
      if (fits && order_exists(s, d, left & ~bit(v), then)) return true;
    }
    return false;
  }

  // The decided changes, with every value they were built on, fit one order, searched in full in every state.
  std::optional<Violation> check_no_skew(const State& s, const Derived& d) const {
    Mask all = 0;
    for (int k = 0; k < kKeys; ++k) {
      for (int x = 1; x <= _rule.rounds; ++x) {
        const int v = d.decided[k][x];
        if (v > 0) all |= bit(v) | (d.anc[v] & ~bit(0));
      }
    }
    if (order_exists(s, d, all, {})) return std::nullopt;
    std::string named;
    for (int v = 1; v <= _rule.rounds; ++v) {
      if (has(all, v)) named += (named.empty() ? "" : ", ") + value_text(v);
    }
    return Violation{"no_one_order", "the decided changes " + named + " fit no one order"};
  }

 public:
  // An order given by hand, walked one change at a time on a store that starts empty: why it does not fit, or
  // nothing where it does. It shares nothing with the search but found_at, so a case can check the search by it.
  std::optional<std::string> walk_order(const State& s, const std::vector<int>& order) const {
    std::array<int, kKeys> store{};
    for (const int v : order) {
      for (int k = 0; k < kKeys; ++k) {
        if (!has(_touched[v], k)) continue;
        const int found = found_at(s, v, k);
        const bool same = found == store[k] || (nothing_kind(found, k) && nothing_kind(store[k], k));
        if (!same) return value_text(v) + " found " + value_text(found) + " at " + key_letter(k) + " where " + value_text(store[k]) + " stood";
        if (changes(v, k)) store[k] = v;
      }
    }
    return std::nullopt;
  }

  // What a round took at a key, as its record shows it.
  int took_at(const State& s, int v, int k) const { return s.rounds[v - 1].at_key[k]; }

 private:
  // The opening as a predicate: what an opener makes of the members that answered its close.
  std::optional<Violation> check_openings(const State& s, const Derived& d) const {
    // Once a seat has ended the one opening to come is over the other members.
    if (s.ended != 0) {
      for (int left = 0; _rule.carried && left < kMembers; ++left) {
        if (left == s.ended - 1) continue;
        if (auto bad = check_opening(s, d, bit(s.ended - 1) | bit(left))) return bad;
      }
      return check_opening(s, d, kAllMembers & ~bit(s.ended - 1));
    }
    if (_rule.explicit_close) {
      const Mask answered = Mask{s.closed} & ~Mask{s.lost};
      const bool half = count_bits(answered) >= kDecidingHalf;
      const bool all_left = s.lost != 0 && answered == (kAllMembers & ~Mask{s.lost});
      return answered != 0 && (half || all_left) ? check_opening(s, d, answered) : std::nullopt;
    }
    const Mask waiting = _rule.late_start && s.sealed != 0 ? Mask{s.closed} : Mask{0};
    for (Mask answered = 1; answered <= kAllMembers; ++answered) {
      if ((answered & waiting) != 0) continue;
      if (auto bad = check_opening(s, d, answered)) return bad;
    }
    return std::nullopt;
  }

  std::optional<Violation> check_opening(const State& s, const Derived& d, Mask answered) const {
    const Settled level = resolve(d, views_of_members(s, answered), kAllKeys, true);
    const std::string opener = "an opening over " + members_text(answered) + " ";
    if (count_bits(answered) >= kDecidingHalf) {
      for (int k = 0; k < kKeys; ++k) {
        for (int x = _rule.rounds; x >= 1; --x) {
          const int v = d.decided[k][x];
          if (v < 0) continue;
          if (!succeeds(s, d, v, x, level.top[k].val(), k)) {
            return Violation{"opening_loses_decided", opener + "stands at " + value_text(level.top[k].val()) + " at " + key_letter(k) + ", where " +
                                                          value_text(v) + " was decided at ballot " + std::to_string(x)};
          }
          break;
        }
      }
    }
    Mask owed = 0;
    for (int m = 0; m < kMembers; ++m) {
      if (has(answered, m)) owed |= s.members[m].known;
    }
    for (int k = 0; k < kKeys; ++k) owed |= (bit(level.top[k].val()) | d.anc[level.top[k].val()]) & _offers;
    for (int offer = 1; offer <= _rule.rounds; ++offer) {
      if (!has(owed, offer)) continue;
      for (int k = 0; k < kKeys; ++k) {
        if (!has(_stored[offer], k) || at_or_past(s, d, offer, k, level.top[k].val())) continue;
        return Violation{"opening_tears_offer", opener + "stands at " + value_text(level.top[k].val()) + " at " + key_letter(k) + ", without " +
                                                    value_text(offer) + ", which it owes there"};
      }
    }
    return std::nullopt;
  }

  Rule _rule;
  std::array<Mask, kValues> _touched{};
  std::array<Mask, kValues> _stored{};
  std::array<bool, kValues> _offer{};
  Mask _offers = 0;
};

// Members are alike: of the states that differ only by which member is which, one is kept.
Mask permuted(Mask mask, const std::array<int, kMembers>& to) {
  Mask out = 0;
  for (int m = 0; m < kMembers; ++m) {
    if (has(mask, m)) out |= bit(to[m]);
  }
  return out;
}

State canonical(const State& s) {
  std::array<int, kMembers> to{};
  std::iota(to.begin(), to.end(), 0);
  State best = s;
  while (std::next_permutation(to.begin(), to.end())) {
    State p = s;
    p.closed = u8(permuted(s.closed, to));
    p.lost = u8(permuted(s.lost, to));
    if (s.ended != 0) p.ended = u8(to[s.ended - 1] + 1);
    if (s.copy_of != 0) {
      p.copy_of = u8(to[s.copy_of - 1] + 1);
      for (MemberKey& slot : p.copy.key) slot.seen = u8(permuted(slot.seen, to));
    }
    for (int m = 0; m < kMembers; ++m) {
      p.members[to[m]] = s.members[m];
      for (MemberKey& slot : p.members[to[m]].key) slot.seen = u8(permuted(slot.seen, to));
    }
    for (int r = 0; r < kMaxRounds; ++r) {
      RoundState& rnd = p.rounds[r];
      rnd.answered = u8(permuted(rnd.answered, to));
      rnd.quorum = u8(permuted(rnd.quorum, to));
      rnd.accepted_by = u8(permuted(rnd.accepted_by, to));
      for (int m = 0; m < kMembers; ++m) {
        rnd.snap_cur[to[m]] = s.rounds[r].snap_cur[m];
        rnd.snap_ben[to[m]] = s.rounds[r].snap_ben[m];
      }
    }
    if (std::memcmp(&p, &best, sizeof(State)) < 0) best = p;
  }
  return best;
}

constexpr std::uint32_t kNoState = 0xffffffffu;

// Values, each kept once, by its number in the order it was found.
template <typename T>
class Numbered {
 public:
  Numbered() : _slots(std::size_t{1} << 16, kNoState) {}

  std::size_t size() const { return _values.size(); }
  const T& at(std::uint32_t i) const { return _values[i]; }

  std::uint32_t find(const T& value) const { return _slots[slot_of(value)]; }

  std::pair<std::uint32_t, bool> insert(const T& value) {
    if ((_values.size() + 1) * 4 > _slots.size() * 3) grow();
    const std::size_t slot = slot_of(value);
    if (_slots[slot] != kNoState) return {_slots[slot], false};
    _slots[slot] = static_cast<std::uint32_t>(_values.size());
    _values.push_back(value);
    return {_slots[slot], true};
  }

 private:
  std::size_t slot_of(const T& value) const {
    const std::size_t mask = _slots.size() - 1;
    std::size_t slot = hash_of(value) & mask;
    while (_slots[slot] != kNoState && !(_values[_slots[slot]] == value)) slot = (slot + 1) & mask;
    return slot;
  }

  void grow() {
    const std::size_t slots = _slots.size() * 2;
    std::vector<std::uint32_t>().swap(_slots);  // given back first, so the two are never held at once
    _slots.assign(slots, kNoState);
    for (std::uint32_t i = 0; i < _values.size(); ++i) _slots[slot_of(_values[i])] = i;
  }

  std::deque<T> _values;
  std::vector<std::uint32_t> _slots;
};

// The states seen, each once, by its number in the order it was found. Many states share what the members hold, and
// many share what the rounds have in hand, so each half is kept once and a state is the numbers of its two halves.
// Nothing is lost by it: two states are one only where both halves are the same bytes.
class StateSet {
 public:
  std::size_t size() const { return _states.size(); }

  State at(std::uint32_t i) const {
    const Numbers& numbers = _states.at(i);
    return std::bit_cast<State>(Halves{_held.at(numbers[0]), _rounds.at(numbers[1])});
  }

  std::uint32_t find(const State& s) const {
    const auto halves = std::bit_cast<Halves>(s);
    const Numbers numbers{_held.find(halves.held), _rounds.find(halves.rounds)};
    return numbers[0] == kNoState || numbers[1] == kNoState ? kNoState : _states.find(numbers);
  }

  std::pair<std::uint32_t, bool> insert(const State& s) {
    const auto halves = std::bit_cast<Halves>(s);
    return _states.insert(Numbers{_held.insert(halves.held).first, _rounds.insert(halves.rounds).first});
  }

 private:
  using Numbers = std::array<std::uint32_t, 2>;
  using RoundsHalf = std::array<RoundState, kMaxRounds>;
  // All of a state but its rounds, which are its last member.
  using HeldHalf = std::array<unsigned char, sizeof(State) - sizeof(RoundsHalf)>;
  struct Halves {
    HeldHalf held;
    RoundsHalf rounds;
  };
  static_assert(sizeof(Halves) == sizeof(State) && offsetof(State, rounds) == sizeof(HeldHalf));

  Numbered<HeldHalf> _held;
  Numbered<RoundsHalf> _rounds;
  Numbered<Numbers> _states;
};

enum class Verdict { kHolds, kBroken, kTooMany };

struct Result {
  Verdict verdict = Verdict::kHolds;
  std::size_t states = 0;
  Violation violation;
  std::string trace;
};

// Breadth first, so a counter-example found is one of the shortest.
class Explorer {
 public:
  Explorer(const Rule& rule, std::size_t most) : _model(rule), _most(most) {}

  Result run() {
    add(_model.initial(), kNoState);
    std::vector<Step> steps;
    for (std::uint32_t i = 0; i < _seen.size(); ++i) {
      const State s = _seen.at(i);
      if (const auto bad = _model.check(s)) return broken(*bad, path_to(i), std::nullopt);
      _model.successors(s, steps, false);
      for (const Step& step : steps) {
        if (const auto bad = _model.check_step(s, step)) return broken(*bad, path_to(i), canonical(step.next));
        add(canonical(step.next), i);
      }
      if (_seen.size() > _most) return Result{Verdict::kTooMany, _seen.size(), {}, {}};
    }
    if (const auto cycle = endless_telling()) {
      std::vector<std::uint32_t> path = path_to(cycle->front());
      path.insert(path.end(), cycle->begin() + 1, cycle->end());
      return broken(Violation{"telling_never_ends", "tellings and drops alone come back to a state they left"}, path, std::nullopt);
    }
    return Result{Verdict::kHolds, _seen.size(), {}, {}};
  }

 private:
  void add(const State& s, std::uint32_t from) {
    if (_seen.insert(s).second) _from.push_back(from);
  }

  std::vector<std::uint32_t> path_to(std::uint32_t i) const {
    std::vector<std::uint32_t> path;
    for (; i != kNoState; i = _from[i]) path.push_back(i);
    std::reverse(path.begin(), path.end());
    return path;
  }

  // Numbers of states that tellings and drops alone lead round in a circle; the first is also the last.
  std::optional<std::vector<std::uint32_t>> endless_telling() const {
    enum Colour : std::uint8_t { kNew, kOpen, kDone };
    struct Frame {
      std::uint32_t state;
      std::vector<std::uint32_t> next;
      std::size_t at = 0;
    };
    std::vector<std::uint8_t> colour(_seen.size(), kNew);
    std::vector<Step> steps;
    const auto frame_of = [&](std::uint32_t i) {
      Frame frame{i, {}, 0};
      _model.successors(_seen.at(i), steps, true);
      for (const Step& step : steps) frame.next.push_back(_seen.find(canonical(step.next)));
      return frame;
    };
    for (std::uint32_t start = 0; start < _seen.size(); ++start) {
      if (colour[start] != kNew || !_model.telling_pending(_seen.at(start))) continue;
      std::vector<Frame> stack;
      stack.push_back(frame_of(start));
      colour[start] = kOpen;
      while (!stack.empty()) {
        Frame& top = stack.back();
        if (top.at == top.next.size()) {
          colour[top.state] = kDone;
          stack.pop_back();
          continue;
        }
        const std::uint32_t next = top.next[top.at++];
        if (next == kNoState || colour[next] == kDone) continue;
        if (colour[next] == kOpen) {
          std::vector<std::uint32_t> cycle;
          for (const Frame& frame : stack) {
            if (!cycle.empty() || frame.state == next) cycle.push_back(frame.state);
          }
          cycle.push_back(next);
          return cycle;
        }
        colour[next] = kOpen;
        stack.push_back(frame_of(next));
      }
    }
    return std::nullopt;
  }

  // The path is of kept states; it is walked again from the first, so that each member keeps its name.
  Result broken(const Violation& violation, const std::vector<std::uint32_t>& path, const std::optional<State>& last) const {
    std::vector<State> goals;
    for (std::size_t i = 1; i < path.size(); ++i) goals.push_back(_seen.at(path[i]));
    if (last) goals.push_back(*last);
    State now = _model.initial();
    std::string trace;
    std::vector<Step> steps;
    int number = 0;
    for (const State& goal : goals) {
      _model.successors(now, steps, false);
      const auto step = std::find_if(steps.begin(), steps.end(), [&](const Step& one) { return canonical(one.next) == goal; });
      if (step == steps.end()) {
        trace += "  the path could not be walked again: a fault in this program\n";
        break;
      }
      trace += "  " + std::to_string(++number) + ". " + _model.action_text(step->action) + "\n" + _model.state_text(step->next);
      now = step->next;
    }
    // The members of the text are those of the kept state; the walked state says it in its own names.
    const auto again = last ? std::nullopt : _model.check(now);
    return Result{Verdict::kBroken, _seen.size(), again ? *again : violation, trace};
  }

  Model _model;
  std::size_t _most;
  StateSet _seen;
  std::deque<std::uint32_t> _from;
};

struct Options {
  char stage = 'a';
  int rounds = std::min(3, kMaxRounds);
  std::optional<Intents> intents;
  Mutation mutation = Mutation::kNone;
  bool all_mutations = false;
  bool explicit_close = false;
  bool restarts = false;
  bool restored = false;
  bool opening_steps = false;
  bool late_start = false;
  bool carried = false;
  bool list = false;
  bool cases = false;
  bool help = false;
  int part = 1;
  int parts = 1;
  std::size_t most = 20'000'000;
};

constexpr std::string_view kUsage =
    "several_keys_model: explores the rule for a change over several keys of one set.\n"
    "  --stage a|b          ordinary rounds (a, the default) or removals (b)\n"
    "  --rounds N           rounds, 1 to what the build holds (3, or fewer where it holds fewer)\n"
    "  --intents L          one assignment, a list such as wA,xA,rA+wB, in place of all of them\n"
    "  --mutation NAME      the rule with one place changed\n"
    "  --all-mutations      every mutation, each over its own stage; each must be found broken, or named as guarded\n"
    "  --cases              the cases worked out by hand that this build has the members and rounds for\n"
    "  --restarts           members restart and forget which members hold a record\n"
    "  --restored           one member is put back from an older copy, once, and given a new seat\n"
    "  --opening-in-steps   with --restored: other steps may fall between the decision and the opening\n"
    "  --late-start         with --restored: the restored member's seat starts in a step after the opening\n"
    "  --carried            with --opening-in-steps: the store of the seat that ended is whole, and an opening may count it\n"
    "  --explicit-close     closing and losing a member are steps of their own\n"
    "  --part I/N           the I-th of N parts of the assignments, to run side by side\n"
    "  --max-states N       give an assignment up past this many states (20000000)\n"
    "  --list               the mutations\n"
    "Exit: 0 the rule holds (every mutation is found broken or named as guarded), 1 it does not, 2 usage, 3 given up.\n";

std::optional<int> number_in(std::string_view text, int low, int high) {
  int value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < low || value > high) return std::nullopt;
  return value;
}

bool read_intents(std::string_view text, Options& options) {
  Intents intents{};
  int rounds = 0;
  while (true) {
    const std::size_t comma = text.find(',');
    const auto code = intent_named(text.substr(0, comma));
    if (!code || rounds == kMaxRounds) return false;
    intents[rounds++] = *code;
    if (comma == std::string_view::npos) break;
    text.remove_prefix(comma + 1);
  }
  options.intents = intents;
  options.rounds = rounds;
  return true;
}

bool read_options(const std::vector<std::string_view>& args, Options& options) {
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view name = args[i];
    if (name == "--all-mutations") {
      options.all_mutations = true;
    } else if (name == "--cases") {
      options.cases = true;
    } else if (name == "--restarts") {
      options.restarts = true;
    } else if (name == "--restored") {
      options.restored = true;
    } else if (name == "--opening-in-steps") {
      options.restored = true;
      options.opening_steps = true;
    } else if (name == "--late-start") {
      options.restored = true;
      options.late_start = true;
    } else if (name == "--carried") {
      options.restored = true;
      options.opening_steps = true;
      options.carried = true;
    } else if (name == "--explicit-close") {
      options.explicit_close = true;
    } else if (name == "--list") {
      options.list = true;
    } else if (name == "--help") {
      options.help = true;
    } else {
      if (++i == args.size()) return false;
      const std::string_view value = args[i];
      if (name == "--stage" && (value == "a" || value == "b")) {
        options.stage = value[0];
      } else if (name == "--rounds") {
        const auto rounds = number_in(value, 1, kMaxRounds);
        if (!rounds) return false;
        options.rounds = *rounds;
      } else if (name == "--intents") {
        if (!read_intents(value, options)) return false;
      } else if (name == "--mutation") {
        const MutationInfo* info = mutation_named(value);
        if (info == nullptr) return false;
        options.mutation = info->mutation;
      } else if (name == "--part") {
        const std::size_t slash = value.find('/');
        if (slash == std::string_view::npos) return false;
        const auto parts = number_in(value.substr(slash + 1), 1, 1000);
        const auto part = number_in(value.substr(0, slash), 1, parts.value_or(0));
        if (!part) return false;
        options.part = *part;
        options.parts = *parts;
      } else if (name == "--max-states") {
        const auto most = number_in(value, 1, 2'000'000'000);
        if (!most) return false;
        options.most = static_cast<std::size_t>(*most);
      } else {
        return false;
      }
    }
  }
  // Both use the members' closing, each in its own way.
  return !(options.late_start && options.explicit_close);
}

std::uint8_t keys_swapped(std::uint8_t code) { return intent_code(static_cast<Access>(access_at(code, 1)), static_cast<Access>(access_at(code, 0))); }

// Every assignment of a stage's intents to the rounds. The two keys are alike, so of two assignments that
// differ by the names of the keys one is kept, where the stage has both.
std::vector<Intents> assignments(char stage, int rounds) {
  std::vector<std::uint8_t> alphabet;
  if (stage == 'a') {
    alphabet.assign(kStageAIntents.begin(), kStageAIntents.end());
  } else {
    alphabet.assign(kStageBIntents.begin(), kStageBIntents.end());
  }
  std::vector<Intents> all{Intents{}};
  for (int r = 0; r < rounds; ++r) {
    std::vector<Intents> longer;
    for (const Intents& one : all) {
      for (const std::uint8_t code : alphabet) {
        longer.push_back(one);
        longer.back()[r] = code;
      }
    }
    all = std::move(longer);
  }
  std::vector<Intents> kept;
  for (const Intents& one : all) {
    Intents other{};
    bool whole = true;
    for (int r = 0; r < rounds; ++r) {
      other[r] = keys_swapped(one[r]);
      whole = whole && std::find(alphabet.begin(), alphabet.end(), other[r]) != alphabet.end();
    }
    if (!whole || one <= other) kept.push_back(one);
  }
  return kept;
}

std::string intents_text(const Intents& intents, int rounds) {
  std::string text;
  for (int r = 0; r < rounds; ++r) text += (r == 0 ? "" : ",") + intent_name(intents[r]);
  return text;
}

struct Sweep {
  int broken = 0;
  int given_up = 0;
  std::size_t states = 0;
  std::size_t runs = 0;
};

// Runs the rule over the assignments; stops at the first broken one.
Sweep sweep(const Options& options, char stage, Mutation mutation, bool restarts, bool restored, bool opening_steps, std::ostream& out,
            Mutation second = Mutation::kNone) {
  std::vector<Intents> all = options.intents ? std::vector<Intents>{*options.intents} : assignments(stage, options.rounds);
  Sweep total;
  for (std::size_t i = 0; i < all.size(); ++i) {
    if (static_cast<int>(i % static_cast<std::size_t>(options.parts)) != options.part - 1) continue;
    const Rule rule{all[i], options.rounds, mutation, options.explicit_close, restarts, restored, opening_steps, second, options.late_start, options.carried};
    const Result result = Explorer(rule, options.most).run();
    ++total.runs;
    total.states += result.states;
    if (result.verdict == Verdict::kTooMany) {
      ++total.given_up;
      out << "given up: " << intents_text(all[i], options.rounds) << " past " << result.states << " states\n";
    } else if (result.verdict == Verdict::kBroken) {
      ++total.broken;
      out << "BROKEN " << result.violation.invariant << " by " << intents_text(all[i], options.rounds) << ": " << result.violation.text << "\n" << result.trace;
      break;
    }
    out.flush();
  }
  return total;
}

// One entry of a case: an action, taken by each of the members named in turn.
struct CaseStep {
  ActionKind kind = ActionKind::kPromise;
  int round = 0;
  Mask members = 0;  // who acts; Decide: the members read; Tell: the members told
  Outcome outcome = kOutcomeNone;
  int value = 0;
  int ballot = 0;
  int from = 0;  // Tell: the member that tells
  int key = 0;
  bool refused = false;  // the first step the unchanged rule does not allow
};

constexpr Mask members_of(std::initializer_list<int> members) {
  Mask mask = 0;
  for (const int m : members) mask |= bit(m);
  return mask;
}

CaseStep promises(int round, std::initializer_list<int> members) { return {.kind = ActionKind::kPromise, .round = round, .members = members_of(members)}; }
CaseStep decides(int round, std::initializer_list<int> read, Outcome outcome) {
  return {.kind = ActionKind::kDecide, .round = round, .members = members_of(read), .outcome = outcome};
}
CaseStep accepts(int round, std::initializer_list<int> members) { return {.kind = ActionKind::kAccept, .round = round, .members = members_of(members)}; }
CaseStep learns(int value, int ballot, std::initializer_list<int> members) {
  return {.kind = ActionKind::kLearn, .members = members_of(members), .value = value, .ballot = ballot};
}
CaseStep tells(int from, std::initializer_list<int> told, int key) {
  return {.kind = ActionKind::kTell, .members = members_of(told), .from = from, .key = key};
}
CaseStep drops(std::initializer_list<int> members, int key) { return {.kind = ActionKind::kDropRecord, .members = members_of(members), .key = key}; }
CaseStep refused(CaseStep step) {
  step.refused = true;
  return step;
}

// A schedule worked out by hand, for a changed rule whose fault lies past what a sweep reaches. With the change it
// ends broken; the unchanged rule does not allow the step marked refused or, where none is marked, takes every step and
// breaks nothing.
struct Case {
  Mutation mutation = Mutation::kNone;
  int members = 3;
  int rounds = 0;
  std::string_view intents;
  std::vector<CaseStep> steps;
};

// A schedule the unchanged rule takes to its end with nothing broken, where `order`, the decided changes in an order
// worked out by hand, fits what they found at each key.
struct OrderCase {
  int rounds = 0;
  std::string_view intents;
  std::vector<CaseStep> steps;
  std::vector<int> order;
};

std::vector<OrderCase> order_cases() {
  constexpr int kA = 0;
  return {
      // The run that broke no_one_order (stage b, three rounds): v2 reads A as nothing after v1's record is dropped,
      // and v3 takes v2 at A, a key v2 only read. v1, v2, v3 is one order.
      {3,
       "xA+wB,rA+wB,xA",
       {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn), accepts(1, {2}), accepts(1, {0}), learns(1, 1, {0, 2}), tells(0, {1}, kA), promises(3, {0}),
        tells(1, {2}, kA), drops({1}, kA), promises(2, {1}), drops({2}, kA), promises(2, {2}), decides(2, {1, 2}, kOutcomeOwn), accepts(2, {1, 2}),
        learns(2, 2, {1, 2}), promises(3, {1}), decides(3, {0, 1}, kOutcomeOwn), accepts(3, {1, 2})},
       {1, 2, 3}},
  };
}

std::vector<Case> cases() {
  constexpr int kA = 0;
  return {
      // An offer decided, and known decided at two members only by the values built on it.
      {Mutation::kRuleAWithoutNames,
       3,
       5,
       "wAB,wB,wAB,wA,wB",
       {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn), accepts(1, {0, 1}), learns(1, 1, {2}), promises(2, {1, 2}), decides(2, {1, 2}, kOutcomeOwn),
        accepts(2, {2}), promises(3, {0, 1}), decides(3, {0, 1}, kOutcomeReoffer), accepts(3, {0}), learns(1, 1, {1}), promises(4, {1, 2}),
        decides(4, {1, 2}, kOutcomeOwn), accepts(4, {1, 2}), promises(5, {0, 2}), decides(5, {0, 2}, kOutcomeReread), promises(5, {0, 2}),
        refused(decides(5, {0, 2}, kOutcomeReoffer)), accepts(5, {0})}},
      // An offer not yet whole counted as past the removal, and put back once the record is dropped.
      {Mutation::kDropCountsOfferNotWhole,
       3,
       4,
       "wA,xA,xA+wB,xB",
       {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn), accepts(1, {0, 1, 2}), promises(2, {1, 2}), decides(2, {1, 2}, kOutcomeOwn), accepts(2, {1, 2}),
        learns(2, 2, {1, 2}), promises(3, {0, 1}), decides(3, {0, 1}, kOutcomeOwn), accepts(3, {0}), refused(tells(1, {0}, kA)), tells(1, {2}, kA),
        drops({1, 2}, kA), promises(4, {1, 2}), decides(4, {1, 2}, kOutcomeOwn), accepts(4, {0})}},
      // A copy below the ballot the removal was decided at counted, and replaced by an accept that comes late.
      {Mutation::kDropCountsLowerBallotCopy,
       5,
       4,
       "wA,xA,wA,rA+wB",
       {promises(1, {0, 1, 2}), decides(1, {0, 1, 2}, kOutcomeOwn), accepts(1, {0, 1, 2, 3, 4}), promises(2, {0, 1, 2}), decides(2, {0, 1, 2}, kOutcomeOwn),
        accepts(2, {0, 1}), promises(3, {2, 3, 4}), decides(3, {2, 3, 4}, kOutcomeOwn), promises(4, {0, 2, 3}), decides(4, {0, 2, 3}, kOutcomeCarry),
        accepts(4, {2, 3, 4}), learns(2, 4, {0, 2, 3, 4}), tells(2, {0, 1, 4}, kA), tells(2, {3}, kA), drops({2, 3}, kA), refused(accepts(3, {1}))}},
      // An opening over m0, which never held the key, m1, which holds the record, and m4, which holds the value removed.
      {Mutation::kOpeningMissesRecords,
       5,
       2,
       "wA,xA",
       {promises(1, {2, 3, 4}), decides(1, {2, 3, 4}, kOutcomeOwn), accepts(1, {2, 3, 4}), promises(2, {1, 2, 3}), decides(2, {1, 2, 3}, kOutcomeOwn),
        accepts(2, {1, 2, 3})}},
      // A removal offered again and dropped at a member, then learnt there late at its first ballot, below the floor.
      {Mutation::kTakenBelowFloorUnbound,
       3,
       3,
       "xA+wB,wA,xA+wB",
       {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn), accepts(1, {0, 2}), learns(1, 1, {0}), promises(2, {0, 2}), decides(2, {0, 2}, kOutcomeOwn),
        accepts(2, {0}), promises(3, {1, 2}), decides(3, {1, 2}, kOutcomeReoffer), accepts(3, {0}), tells(0, {2}, kA), tells(0, {1}, kA), drops({1}, kA),
        learns(1, 1, {1}), refused(accepts(2, {1}))}},
      // A late record below the floor, and after it a late copy of the value removed since.
      {Mutation::kLateRecordLiftsFloor,
       3,
       3,
       "xA+wB,wA,xA+wB",
       {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn), accepts(1, {0, 2}), learns(1, 1, {0, 1, 2}), promises(2, {0, 2}), decides(2, {0, 2}, kOutcomeOwn),
        accepts(2, {0, 1}), promises(3, {0, 1}), decides(3, {0, 1}, kOutcomeOwn), accepts(3, {0, 1}), learns(3, 3, {0, 1}), tells(0, {2}, kA),
        tells(1, {0}, kA), drops({0}, kA), learns(1, 1, {0}), refused(learns(2, 2, {0}))}},
      // A removal carried on under a higher ballot, and a value sent between the two that one member took: it stands above
      // the first ballot alone. By the rule that member is brought the record, and the drop does no harm.
      {Mutation::kDropCountsByFirstDecision, 3, 3, "xA,wA,rA+wB", {promises(1, {0, 1}), decides(1, {0, 1}, kOutcomeOwn),
                                                                   accepts(1, {0, 2}),  learns(1, 1, {0}),
                                                                   tells(0, {2}, kA),   promises(3, {2}),
                                                                   learns(1, 1, {2}),   tells(0, {1}, kA),
                                                                   drops({0}, kA),      promises(2, {0}),
                                                                   promises(3, {0}),    decides(3, {0, 2}, kOutcomeCarry),
                                                                   accepts(3, {0, 2}),  drops({1}, kA),
                                                                   promises(2, {1}),    decides(2, {0, 1}, kOutcomeOwn),
                                                                   accepts(2, {1}),     tells(2, {0}, kA),
                                                                   tells(2, {1}, kA),   drops({2}, kA)}},
  };
}

bool is_action(const CaseStep& want, int member, const Action& action) {
  if (action.kind != want.kind) return false;
  switch (want.kind) {
    case ActionKind::kDecide:
      return action.round == want.round && action.quorum == want.members && action.outcome == want.outcome;
    case ActionKind::kLearn:
      return action.member == member && action.value == want.value && action.ballot == want.ballot;
    case ActionKind::kTell:
      return action.member == want.from && action.other == member && action.key == want.key;
    case ActionKind::kDropRecord:
      return action.member == member && action.key == want.key;
    default:
      return action.member == member && action.round == want.round;
  }
}

struct Replay {
  bool refused_as_marked = false;  // stopped at the step marked refused, with nothing broken before it
  bool held = false;               // every step was allowed and nothing broke
  bool broken_at_end = false;      // every step was allowed, and the last alone broke a check
  std::string text;                // the steps taken, and how it ended
  std::optional<State> last;       // where every step was allowed, the state at the end
};

Replay replay(const Case& one, const Rule& rule) {
  struct Single {
    CaseStep step;
    int member;
  };
  std::vector<Single> singles;
  for (const CaseStep& step : one.steps) {
    if (step.kind == ActionKind::kDecide) {
      singles.push_back({step, 0});
      continue;
    }
    for (int m = 0; m < kMembers; ++m) {
      if (has(step.members, m)) singles.push_back({step, m});
    }
  }
  const Model model(rule);
  State now = model.initial();
  Replay result;
  std::vector<Step> steps;
  for (std::size_t i = 0; i < singles.size(); ++i) {
    model.successors(now, steps, false);
    const auto taken = std::find_if(steps.begin(), steps.end(), [&](const Step& step) { return is_action(singles[i].step, singles[i].member, step.action); });
    if (taken == steps.end()) {
      result.refused_as_marked = singles[i].step.refused;
      result.text += "  step " + std::to_string(i + 1) + " of " + std::to_string(singles.size()) + " is not allowed\n";
      return result;
    }
    result.text += "  " + std::to_string(i + 1) + ". " + model.action_text(taken->action) + "\n" + model.state_text(taken->next);
    auto bad = model.check_step(now, *taken);
    if (!bad) bad = model.check(taken->next);
    if (bad) {
      result.broken_at_end = i + 1 == singles.size();
      if (result.broken_at_end) result.last = taken->next;
      result.text += "  BROKEN " + bad->invariant + " at step " + std::to_string(i + 1) + " of " + std::to_string(singles.size()) + ": " + bad->text + "\n";
      return result;
    }
    now = taken->next;
  }
  result.held = true;
  result.last = now;
  result.text += "  every step is allowed and nothing is broken\n";
  return result;
}

int run_cases() {
  int run = 0;
  int failed = 0;
  for (const Case& one : cases()) {
    const std::string_view name = mutation_name(one.mutation);
    Options options;
    if (one.members != kMembers || one.rounds > kMaxRounds) {
      std::cout << "case " << name << ": not run, it needs " << one.members << " members and " << one.rounds << " rounds\n";
      continue;
    }
    ++run;
    if (!read_intents(one.intents, options)) {
      ++failed;
      std::cout << "case " << name << ": its intents cannot be read\n";
      continue;
    }
    Rule rule;
    rule.intents = *options.intents;
    rule.rounds = options.rounds;
    const Replay kept = replay(one, rule);
    rule.mutation = one.mutation;
    const Replay changed = replay(one, rule);
    const bool marked = std::any_of(one.steps.begin(), one.steps.end(), [](const CaseStep& step) { return step.refused; });
    const bool good = (marked ? kept.refused_as_marked : kept.held) && changed.broken_at_end;
    const std::string_view as_meant = marked ? "broken with the change, refused by the rule" : "broken with the change, held by the rule";
    if (!good) ++failed;
    std::cout << "case " << name << " by " << one.intents << ": " << (good ? as_meant : "NOT AS WORKED OUT") << "\n"
              << " with the change\n"
              << changed.text << " by the rule\n"
              << kept.text;
  }
  for (const OrderCase& one : order_cases()) {
    Options options;
    if (kMembers != 3 || one.rounds > kMaxRounds) {
      std::cout << "case order by " << one.intents << ": not run, it needs 3 members and " << one.rounds << " rounds\n";
      continue;
    }
    ++run;
    if (!read_intents(one.intents, options)) {
      ++failed;
      std::cout << "case order by " << one.intents << ": its intents cannot be read\n";
      continue;
    }
    Rule rule;
    rule.intents = *options.intents;
    rule.rounds = options.rounds;
    const Replay kept = replay(Case{Mutation::kNone, 3, one.rounds, one.intents, one.steps}, rule);
    const Model model(rule);
    std::string took;
    std::optional<std::string> walked = std::string("no state to walk");
    if (kept.last) {
      walked = model.walk_order(*kept.last, one.order);
      for (const int v : one.order) {
        for (int k = 0; k < kKeys; ++k)
          took += "  " + model.value_text(v) + " took " + model.value_text(model.took_at(*kept.last, v, k)) + " at " + key_letter(k) + "\n";
      }
    }
    const bool good = kept.held && !walked;
    if (!good) ++failed;
    std::cout << "case order by " << one.intents << ": " << (good ? "held by the rule, and the order fits" : "NOT AS WORKED OUT") << "\n"
              << kept.text << took << (walked ? "  the order does not fit: " + *walked + "\n" : "  the order fits\n");
  }
  std::cout << run << " cases run, " << failed << " not as worked out\n";
  if (run == 0) return 2;
  return failed != 0 ? 1 : 0;
}

int run(const Options& options) {
  if (!options.all_mutations) {
    const Sweep total = sweep(options, options.stage, options.mutation, options.restarts, options.restored, options.opening_steps, std::cout);
    std::cout << "stage " << options.stage << ", rounds " << options.rounds << ", rule " << mutation_name(options.mutation) << ": " << total.runs
              << " assignments, " << total.states << " states, " << total.broken << " broken, " << total.given_up << " given up\n";
    if (total.broken != 0) return 1;
    return total.given_up != 0 ? 3 : 0;
  }
  const std::vector<Case> by_hand = cases();
  int missed = 0;
  for (std::size_t i = 0; i < kMutations.size(); ++i) {
    const MutationInfo& info = kMutations[i];
    if (static_cast<int>(i % static_cast<std::size_t>(options.parts)) != options.part - 1) continue;
    if (info.is_the_rule) {
      std::cout << "mutation " << info.name << ": is the rule, not run\n";
      continue;
    }
    // A mutation with a case is swept as well: the case shows the fault, and only the sweep counts.
    const bool has_case = std::any_of(by_hand.begin(), by_hand.end(), [&](const Case& one) { return one.mutation == info.mutation; });
    Options whole = options;
    whole.part = whole.parts = 1;
    if (!info.intents.empty() && !read_intents(info.intents, whole)) return 2;
    if (info.held_by != Mutation::kNone) whole.late_start = true;
    if (info.needs_carried) whole.carried = true;
    const char stage = info.stage == 'A' ? 'a' : 'b';
    bool guard_holds = true;
    if (info.guard != Mutation::kNone) {
      const Sweep alone = sweep(whole, stage, info.guard, options.restarts, options.restored, options.opening_steps, std::cout);
      guard_holds = alone.broken == 0 && alone.given_up == 0;
      std::cout << "  " << mutation_name(info.guard) << " alone over " << info.intents << ": " << (guard_holds ? "holds" : "DOES NOT HOLD") << ", "
                << alone.states << " states\n";
    }
    const Sweep total = sweep(whole, stage, info.mutation, options.restarts || info.needs_cycles, options.restored || info.needs_restored,
                              options.opening_steps || info.needs_steps, std::cout, info.guard);
    const bool found = total.broken != 0 && guard_holds;
    if (!found) ++missed;
    std::cout << "mutation " << info.name << (info.guard != Mutation::kNone ? " with " + std::string(mutation_name(info.guard)) : std::string()) << ": "
              << (found ? "found broken" : "NOT FOUND") << ", " << total.runs << " assignments, " << total.states << " states, " << total.given_up
              << " given up" << (has_case ? "; it has a case (--cases)" : "")
              << (!found && info.held_by != Mutation::kNone ? "; " + std::string(mutation_name(info.held_by)) + " is thought to guard the same fault, unproven"
                                                            : "")
              << "\n"
              << std::flush;
  }
  return missed != 0 ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!read_options(std::vector<std::string_view>(argv + 1, argv + argc), options)) {
    std::cerr << kUsage;
    return 2;
  }
  if (options.help) {
    std::cout << kUsage;
    return 0;
  }
  if (options.list) {
    for (const MutationInfo& info : kMutations) std::cout << info.name << " (stage " << info.stage << (info.is_the_rule ? ", is the rule" : "") << ")\n";
    return 0;
  }
  return options.cases ? run_cases() : run(options);
}
