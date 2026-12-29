//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Reassembly and refusals: the inventory's transport rows "fragment
// reassembly bounded in messages and bytes beyond the per-message limit; a
// message's memory leases follow it through executor handoffs" and "a route
// that refuses says why".

#include <gtest/gtest.h>

#include "dannan/net/assembler.h"
#include "dannan/net/message.h"

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::net {
namespace {

using sched::FrameType;

WireFragment fragment(uint64_t id, bool first, bool last, size_t bytes, FrameType frame = FrameType::loader, MessageType type = MessageType{1029}) {
  return WireFragment{id, frame, type, first, last, Bytes(bytes, 0x5a)};
}

// The first fragment of a message of more than one, telling its total.
WireFragment first_of(uint64_t id, size_t bytes, uint64_t total, FrameType frame = FrameType::loader) {
  auto out = fragment(id, true, false, bytes, frame);
  out.total = total;
  return out;
}

TEST(Assembler, JoinsFragmentsIntoOneMessage) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_FALSE(assembler.push(first_of(1, 3, 12)));
  EXPECT_FALSE(assembler.push(fragment(1, false, false, 4)));
  const auto done = assembler.push(fragment(1, false, true, 5));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->request_id, 1u);
  EXPECT_EQ(done->message.payload.size(), 12u);
  EXPECT_EQ(assembler.incomplete_messages(), 0u);
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

// A message arrived when its first fragment was read, whatever the rest took (0.16.0): one of a single fragment, and a
// notification, when that was. Each of two messages arriving at once has its own.
TEST(Assembler, AMessageArrivedWhenItsFirstFragmentWasRead) {
  using std::chrono::seconds;
  const contract::TimePoint start{seconds(100)};
  const auto at = [&](int second, WireFragment piece) {
    piece.arrived = start + seconds(second);
    return piece;
  };
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_FALSE(assembler.push(at(1, first_of(1, 3, 12))));
  EXPECT_FALSE(assembler.push(at(2, first_of(3, 3, 8))));
  EXPECT_FALSE(assembler.push(at(3, fragment(1, false, false, 4))));
  const auto one = assembler.push(at(4, fragment(1, false, true, 5)));
  const auto two = assembler.push(at(5, fragment(3, false, true, 5)));
  const auto single = assembler.push(at(6, fragment(5, true, true, 5)));
  const auto notice = assembler.push(at(7, fragment(0, true, true, 5)));
  ASSERT_TRUE(one && two && single && notice);
  EXPECT_EQ(one->arrived, start + seconds(1));
  EXPECT_EQ(two->arrived, start + seconds(2));
  EXPECT_EQ(single->arrived, start + seconds(6));
  EXPECT_EQ(notice->arrived, start + seconds(7));
  // One nobody read tells no time.
  const auto unread = assembler.push(fragment(7, true, true, 5));
  ASSERT_TRUE(unread);
  EXPECT_FALSE(unread->arrived);
}

// A finished message holds exactly its own size, however many fragments it came in. Appending
// each fragment to a buffer not sized for the whole grew the payload by doubling,
// so a 16 MiB extent with Dagda's 36 bytes of header ended in a 32 MiB block, held as long as
// the receiver kept the message (Dagda's heaptrack of its repair case, 2026-11-22). The bytes
// arrive in order and intact.
TEST(Assembler, AFinishedMessageHoldsExactlyItsSize) {
  const size_t size = 16 * 1024 * 1024 + 36;
  const size_t piece = 256 * 1024;
  MessageAssembler assembler(4, 64 * 1024 * 1024, 64 * 1024 * 1024);
  std::optional<Frame> done;
  for (size_t at = 0; at < size; at += piece) {
    const auto bytes = std::min(piece, size - at);
    Bytes payload(bytes);
    for (size_t i = 0; i < bytes; ++i) payload[i] = static_cast<uint8_t>((at + i) * 31);
    done = assembler.push(WireFragment{7, FrameType::loader, MessageType{1029}, at == 0, at + bytes == size, std::move(payload),
                                       at == 0 ? std::optional<uint64_t>(size) : std::nullopt});
  }
  ASSERT_TRUE(done);
  const auto& payload = done->message.payload;
  ASSERT_EQ(payload.size(), size);
  EXPECT_EQ(payload.capacity(), size);
  for (size_t i = 0; i < size; i += 4099) ASSERT_EQ(payload[i], static_cast<uint8_t>(i * 31)) << i;
  EXPECT_EQ(payload[size - 1], static_cast<uint8_t>((size - 1) * 31));
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

// With the node's pool, a joined message's buffer comes from it and each fragment goes back to
// it: a second message of the size of the first, its first given back, reuses its block.
TEST(Assembler, WithAPoolTheJoinedBufferComesFromItAndTheFragmentsGoBack) {
  const size_t piece = 256 * 1024;
  auto pool = std::make_shared<sched::BufferPool>(64 * 1024 * 1024, 1024);
  MessageAssembler assembler(4, 64 * 1024 * 1024, 64 * 1024 * 1024, nullptr, pool);
  const auto deliver = [&](uint64_t id) {
    std::optional<Frame> done;
    for (size_t i = 0; i < 4; ++i)
      done = assembler.push(WireFragment{id, FrameType::loader, MessageType{1029}, i == 0, i == 3, Bytes(piece, 0x11),
                                         i == 0 ? std::optional<uint64_t>(4 * piece) : std::nullopt});
    return done;
  };
  auto first = deliver(3);
  ASSERT_TRUE(first);
  EXPECT_EQ(first->message.payload.size(), 4 * piece);
  // Its four fragments went back.
  EXPECT_EQ(pool->stats().kept, 4u);
  const auto* block = first->message.payload.data();
  pool->give(std::move(first->message.payload));
  auto second = deliver(5);
  ASSERT_TRUE(second);
  EXPECT_EQ(second->message.payload.data(), block);
  EXPECT_EQ(second->message.payload, Bytes(4 * piece, 0x11));
}

// Wire 4 alone: a first fragment of a message of more than one that tells no total ends the session, so nothing
// is ever gathered in pieces and copied whole in one step (the 64 MiB stall, 2026-12-15).
TEST(Assembler, AMessageOfMoreThanOneFragmentMustTellItsTotal) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_THROW(assembler.push(fragment(6, true, false, 4)), FrameRefused);
  EXPECT_EQ(assembler.incomplete_messages(), 0u);
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

// A message of one fragment is whole as it comes, and held to the same bounds.
TEST(Assembler, AMessageOfOneFragmentIsWholeAtOnce) {
  MessageAssembler assembler(4, 64, 8);
  auto loose = fragment(1, true, true, 8);
  loose.payload.reserve(4096);
  const auto done = assembler.push(std::move(loose));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->message.payload, Bytes(8, 0x5a));
  EXPECT_EQ(done->message.payload.capacity(), 8u) << "it holds its own size, not its reader's buffer";
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
  EXPECT_THROW(assembler.push(fragment(2, true, true, 9)), FrameRefused);
}

// A message its sender cancels part way is dropped, with what it holds of the budget and its part-joined
// buffer; clear() drops one too.
TEST(Assembler, AnIncompleteMessageCanBeDiscardedOrCleared) {
  auto pool = std::make_shared<sched::BufferPool>(1024 * 1024, 1);
  MessageAssembler assembler(4, 1024, 1024, nullptr, pool);
  for (const uint64_t id : {4, 5}) EXPECT_FALSE(assembler.push(first_of(id, 64, 128)));
  const auto kept = pool->stats().kept;
  assembler.discard(4);
  EXPECT_EQ(pool->stats().kept, kept + 1) << "the part-joined buffer went back";
  EXPECT_EQ(assembler.incomplete_messages(), 1u);
  EXPECT_EQ(assembler.incomplete_bytes(), 128u);
  assembler.clear();
  EXPECT_EQ(assembler.incomplete_messages(), 0u);
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

// A message whose first fragment tells its total (wire 4) is joined as it arrives: one buffer of the total is
// taken at the first fragment, each piece is copied in and given back at once, and the last copies only itself.
TEST(Assembler, AMessageThatTellsItsTotalIsJoinedAsItArrives) {
  const size_t piece = 256 * 1024;
  auto pool = std::make_shared<sched::BufferPool>(64 * 1024 * 1024, 1024);
  MessageAssembler assembler(4, 64 * 1024 * 1024, 64 * 1024 * 1024, nullptr, pool);
  const auto bytes = [&](size_t at) {
    Bytes out(piece);
    for (size_t i = 0; i < piece; ++i) out[i] = static_cast<uint8_t>((at + i) * 31);
    return out;
  };
  std::optional<Frame> done;
  for (size_t i = 0; i < 4; ++i) {
    done = assembler.push(
        WireFragment{3, FrameType::loader, MessageType{1029}, i == 0, i == 3, bytes(i * piece), i == 0 ? std::optional<uint64_t>(4 * piece) : std::nullopt});
    EXPECT_EQ(pool->stats().kept, i + 1) << "the piece went back to the pool as it arrived, not at the last";
  }
  ASSERT_TRUE(done);
  const auto& payload = done->message.payload;
  ASSERT_EQ(payload.size(), 4 * piece);
  for (size_t i = 0; i < payload.size(); i += 4099) ASSERT_EQ(payload[i], static_cast<uint8_t>(i * 31)) << i;
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

// What arrives is held to the total its first fragment told: a total past the largest message, below the first
// piece, a piece that runs past it, or a last fragment that ends short of it ends the session.
TEST(Assembler, ATotalIsHeldToWhatArrives) {
  const auto told = [](uint64_t id, bool first, bool last, size_t bytes, std::optional<uint64_t> total) {
    return WireFragment{id, FrameType::loader, MessageType{1029}, first, last, Bytes(bytes, 0x5a), total};
  };
  MessageAssembler assembler(8, 1024, 64);
  EXPECT_THROW(assembler.push(told(1, true, false, 4, 65)), FrameRefused);
  EXPECT_THROW(assembler.push(told(2, true, false, 4, 3)), FrameRefused);
  EXPECT_FALSE(assembler.push(told(3, true, false, 4, 10)));
  EXPECT_THROW(assembler.push(told(3, false, false, 7, std::nullopt)), FrameRefused);
  EXPECT_FALSE(assembler.push(told(4, true, false, 4, 10)));
  EXPECT_THROW(assembler.push(told(4, false, true, 5, std::nullopt)), FrameRefused);
  EXPECT_FALSE(assembler.push(told(5, true, false, 4, 10)));
  EXPECT_THROW(assembler.push(told(5, false, false, 2, 10)), FrameRefused) << "only a first fragment tells a total";
  EXPECT_THROW(assembler.push(told(6, true, true, 4, 4)), FrameRefused) << "a message of one fragment tells none";
  EXPECT_FALSE(assembler.push(told(7, true, false, 4, 10)));
  const auto done = assembler.push(told(7, false, true, 6, std::nullopt));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->message.payload, Bytes(10, 0x5a));
}

// A told total is held from the first fragment, so it counts against the incomplete budget then: the buffer for
// all of it is taken at once.
TEST(Assembler, ATotalCountsAgainstTheIncompleteBudgetFromItsFirstFragment) {
  MessageAssembler assembler(4, 100, 1000);
  EXPECT_THROW(assembler.push(WireFragment{1, FrameType::loader, MessageType{1029}, true, false, Bytes(4, 0), 101}), FrameRefused);
  EXPECT_FALSE(assembler.push(WireFragment{2, FrameType::loader, MessageType{1029}, true, false, Bytes(4, 0), 80}));
  EXPECT_EQ(assembler.incomplete_bytes(), 80u);
  EXPECT_THROW(assembler.push(WireFragment{3, FrameType::loader, MessageType{1029}, true, false, Bytes(4, 0), 21}), FrameRefused);
  assembler.discard(2);
  EXPECT_EQ(assembler.incomplete_bytes(), 0u);
}

TEST(Assembler, BoundsTheIncompleteMessagesTheirBytesAndEachMessage) {
  MessageAssembler assembler(2, 8, 16);
  EXPECT_FALSE(assembler.push(first_of(1, 3, 4)));
  EXPECT_THROW(assembler.push(first_of(2, 3, 5)), FrameRefused) << "nine bytes incomplete";
  EXPECT_FALSE(assembler.push(first_of(2, 3, 4)));
  EXPECT_EQ(assembler.incomplete_bytes(), 8u);
  assembler.discard(2);
  EXPECT_EQ(assembler.incomplete_messages(), 1u);
  EXPECT_EQ(assembler.incomplete_bytes(), 4u);
  MessageAssembler count(2, 1024, 16);
  EXPECT_FALSE(count.push(first_of(1, 1, 2)));
  EXPECT_FALSE(count.push(first_of(2, 1, 2)));
  EXPECT_THROW(count.push(first_of(3, 1, 2)), FrameRefused) << "a third incomplete message";
  MessageAssembler per_message(4, 64, 4);
  EXPECT_THROW(per_message.push(first_of(9, 3, 5)), FrameRefused);
}

TEST(Assembler, RefusesFragmentsThatBreakTheSequence) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_THROW(assembler.push(fragment(1, false, true, 1)), FrameRefused);
  EXPECT_FALSE(assembler.push(first_of(2, 1, 2)));
  EXPECT_THROW(assembler.push(first_of(2, 1, 2)), FrameRefused);
  EXPECT_THROW(assembler.push(fragment(2, false, true, 1, FrameType::loader, MessageType{1030})), FrameRefused);
}

// A message may be promoted on the way, never demoted.
TEST(Assembler, AClassMayRiseDuringATransferButNeverFall) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_FALSE(assembler.push(first_of(1, 1, 3)));
  EXPECT_FALSE(assembler.push(fragment(1, false, false, 1, FrameType::foreground)));
  EXPECT_THROW(assembler.push(fragment(1, false, true, 1, FrameType::loader)), FrameRefused);
  EXPECT_FALSE(assembler.push(first_of(2, 1, 2, FrameType::speculative)));
  assembler.promote(2, FrameType::read_ahead);
  const auto done = assembler.push(fragment(2, false, true, 1, FrameType::read_ahead));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->frame, FrameType::read_ahead);
}

// A later, less urgent promotion never lowers what an earlier one raised.
TEST(Assembler, APromotionNeverLowersAnIncompleteMessage) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_FALSE(assembler.push(first_of(3, 1, 2, FrameType::speculative)));
  assembler.promote(3, FrameType::foreground);
  assembler.promote(3, FrameType::loader);
  const auto done = assembler.push(fragment(3, false, true, 1, FrameType::foreground));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->frame, FrameType::foreground);
}

TEST(Assembler, ANotificationMustFitOneFrame) {
  MessageAssembler assembler(4, 1024, 1024);
  EXPECT_THROW(assembler.push(fragment(0, true, false, 1)), FrameRefused);
  const auto done = assembler.push(fragment(0, true, true, 4, FrameType::control, message::telemetry));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->request_id, 0u);
}

// The bytes are charged as reassembly from the first fragment until the
// last copy of the finished message goes.
TEST(Assembler, ChargesItsBytesUntilTheMessageIsGone) {
  sched::RetainedMemoryLedger memory(4096, 512, 1024, 512, 512, &ledger_clock);
  const auto held = [&] {
    const auto stats = memory.stats();
    const auto found = stats.owner_bytes.find(sched::MemoryOwner::rpc_frame);
    return found == stats.owner_bytes.end() ? uint64_t{0} : found->second;
  };
  MessageAssembler assembler(4, 2048, 2048, &memory);
  EXPECT_FALSE(assembler.push(first_of(1, 700, 1000)));
  EXPECT_GE(held(), 700u);
  auto done = assembler.push(fragment(1, false, true, 300));
  ASSERT_TRUE(done);
  EXPECT_GE(held(), 1000u);
  auto handed_off = std::move(done->message);
  done.reset();
  EXPECT_GE(held(), 1000u);
  handed_off = {};
  EXPECT_EQ(held(), 0u);
}

TEST(Assembler, RefusesWhatTheMemoryLedgerCannotHold) {
  sched::RetainedMemoryLedger memory(4096, 512, 1024, 512, 512, &ledger_clock);
  MessageAssembler assembler(4, 4096, 4096, &memory);
  EXPECT_FALSE(assembler.push(first_of(2, 2000, 2001)));
  EXPECT_THROW(assembler.push(first_of(3, 1800, 1801)), FrameRefused);
}

// A fragment is charged under the session's own lock: no other holder's shed callback is run there, which may wait for that very
// lock (0.16.0).
TEST(Assembler, AFullLedgerAsksNoOtherHolderToGiveBack) {
  sched::RetainedMemoryLedger memory(4096, 512, 0, 0, 512, &ledger_clock);
  int asked = 0;
  const auto cache = memory.try_acquire(sched::WorkClass::speculative, sched::MemoryOwner::hosted, 3400, true, [&] { ++asked; });
  ASSERT_TRUE(cache);
  MessageAssembler assembler(4, 4096, 4096, &memory);
  EXPECT_THROW(assembler.push(fragment(1, true, true, 1000, FrameType::loader)), FrameRefused);
  EXPECT_EQ(asked, 0);
}

// A session's reader takes a fragment's memory before pushing it (on a node of Ilmarinen's,
// 2026-12-03): what the ledger cannot hold now is not a refusal, the reader waits to be told
// memory was released, and the fragment it held back then goes in, charged as it would have been.
TEST(Assembler, AFragmentTheLedgerCannotHoldNowWaitsForARelease) {
  sched::RetainedMemoryLedger memory(4096, 512, 0, 0, 512, &ledger_clock);
  MessageAssembler data(4, 4096, 4096, &memory, {}, sched::MemoryOwner::bulk_frame);
  auto first = first_of(1, 2000, 2600);
  ASSERT_TRUE(data.reserve(first, [] {}));
  EXPECT_FALSE(data.push(std::move(first)));
  auto other = memory.try_acquire(sched::WorkClass::foreground, sched::MemoryOwner::bulk_frame, 900);
  ASSERT_TRUE(other.has_value());
  int retries = 0;
  auto last = fragment(1, false, true, 600);
  EXPECT_FALSE(data.reserve(last, [&] { ++retries; }));
  EXPECT_EQ(retries, 0);
  other.reset();
  EXPECT_EQ(retries, 1);
  ASSERT_TRUE(data.reserve(last, [] {}));
  const auto done = data.push(std::move(last));
  ASSERT_TRUE(done);
  EXPECT_EQ(done->message.payload.size(), 2600u);
  EXPECT_GE(memory.stats().owner_bytes.at(sched::MemoryOwner::bulk_frame), 2600u);
  EXPECT_FALSE(memory.stats().owner_bytes.contains(sched::MemoryOwner::rpc_frame));
}

// With the data lane's share full, the control lane's reassembly still has its reserve.
TEST(Assembler, AFullDataLaneLeavesTheControlLaneRoom) {
  sched::RetainedMemoryLedger memory(4096, 512, 0, 0, 512, &ledger_clock);
  MessageAssembler data(4, 4096, 4096, &memory, {}, sched::MemoryOwner::bulk_frame);
  MessageAssembler control(4, 4096, 4096, &memory);
  auto bulk = first_of(1, 3000, 3001);
  ASSERT_TRUE(data.reserve(bulk, [] {}));
  EXPECT_FALSE(data.push(std::move(bulk)));
  EXPECT_FALSE(data.reserve(fragment(3, true, false, 100), [] {}));
  const auto heads = fragment(2, true, true, 400, FrameType::foreground);
  ASSERT_TRUE(control.reserve(heads, [] {}));
  EXPECT_TRUE(control.push(heads));
}

// What the ledger could never hold for the lane, and a fragment that breaks a rule, are still
// refusals.
TEST(Assembler, AFragmentTheLedgerCouldNeverHoldIsRefused) {
  sched::RetainedMemoryLedger memory(4096, 512, 0, 0, 512, &ledger_clock);
  MessageAssembler data(4, 8192, 8192, &memory, {}, sched::MemoryOwner::bulk_frame);
  EXPECT_THROW((void)data.reserve(fragment(1, true, false, 3100), [] {}), FrameRefused);
  memory.stop();
  EXPECT_THROW((void)data.reserve(fragment(2, true, false, 1), [] {}), FrameRefused);
  // Without a ledger there is nothing to wait for.
  MessageAssembler plain(4, 1024, 1024);
  EXPECT_TRUE(plain.reserve(fragment(1, true, false, 10), [] {}));
}

TEST(Refusal, AnErrorReplyCarriesItsStatusCodeAndText) {
  const auto reply = error_reply(503, "transport_busy", "reply not sent: peer outbound queue full");
  EXPECT_EQ(reply.type, message::error);
  const auto refusal = refusal_of(reply);
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->status, 503);
  EXPECT_EQ(refusal->code, "transport_busy");
  EXPECT_EQ(refusal->message, "reply not sent: peer outbound queue full");
  EXPECT_TRUE(try_later(*refusal));
}

// The text first, then the status and code: an older reader that takes only
// the text still reads it.
TEST(Refusal, TheTextComesFirst) {
  const auto reply = error_reply(404, "not_found", "no such thing");
  Reader reader(reply.payload);
  EXPECT_EQ(reader.string(), "no such thing");
  EXPECT_EQ(reader.u16(), 404);
  EXPECT_EQ(reader.string(), "not_found");
}

TEST(Refusal, OnlySomeStatusesMayBeTriedAgain) {
  for (const uint16_t status : {uint16_t{0}, uint16_t{429}, uint16_t{500}, uint16_t{502}, uint16_t{503}, uint16_t{504}})
    EXPECT_TRUE(try_later({status, "", ""})) << status;
  for (const uint16_t status : {uint16_t{400}, uint16_t{403}, uint16_t{404}, uint16_t{409}, uint16_t{501}}) EXPECT_FALSE(try_later({status, "", ""})) << status;
}

TEST(Refusal, AnEmptyOrForeignErrorStillReads) {
  EXPECT_EQ(refusal_of({message::error, {}, {}})->status, 0);
  EXPECT_FALSE(refusal_of({message::ok, {}, {}}).has_value());
}

}  // namespace
}  // namespace dannan::net
