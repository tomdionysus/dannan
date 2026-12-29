//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A session's outbound queue: the inventory's transport rows "frame priority
// order on a transport queue", "outbound queue limits per connection with a
// reserve for small messages", "an in-flight call can be cancelled or
// promoted", and 0.91.3's "a reply to an admitted request is never dropped
// for capacity". Laws 1 to 4.

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "dannan/net/channel.h"
#include "dannan/net/outbound.h"

namespace {
// The ledgers here wait on real time, as they always have.
const dannan::contract::SteadyTimeSource ledger_clock;
}  // namespace

namespace dannan::net {
namespace {

using sched::FrameType;

Message msg(size_t bytes, MessageType type = MessageType{1029}) { return {type, Bytes(bytes, 0x5a), {}}; }

// Sends everything queued, one fragment at a time; returns the request ids
// in the order their fragments left.
std::vector<uint64_t> drain(OutboundQueue& queue, size_t max_frame) {
  std::vector<uint64_t> order;
  while (auto next = queue.next(max_frame)) {
    order.push_back(next->request_id);
    queue.written();
  }
  return order;
}

// A payload goes back to the node's pool once its last fragment is written, a request's and a
// reply's alike, and as the session closes (Dagda: its reply rooms go round, 0.11.0).
TEST(Outbound, AWrittenPayloadGoesBackToThePool) {
  auto pool = std::make_shared<sched::BufferPool>(64 * 1024 * 1024, 1024);
  OutboundQueue queue(nullptr, pool);
  queue.register_inbound(2, FrameType::loader);
  ASSERT_TRUE(queue.push(1, FrameType::loader, msg(300 * 1024), false));
  ASSERT_TRUE(queue.push(2, FrameType::loader, msg(200 * 1024), true));
  (void)drain(queue, 64 * 1024);
  EXPECT_EQ(pool->stats().kept, 2u);
  EXPECT_EQ(pool->stats().held_bytes, 500u * 1024);
  ASSERT_TRUE(queue.push(3, FrameType::loader, msg(100 * 1024), false));
  queue.abandon();
  EXPECT_EQ(pool->stats().kept, 3u);
}

// Every payload the queue drops goes back to the pool too, never to malloc (Dagda's trace of
// 0.11.0: 16 MiB replies freed from push, each left in a glibc arena): a reply to a cancelled
// request, a refused reply (its 503 sent instead) and a refused request, a queued reply or
// request cancelled, and a request cancelled while partly written.
TEST(Outbound, EveryDroppedPayloadGoesBackToThePool) {
  auto pool = std::make_shared<sched::BufferPool>(1024 * 1024 * 1024, 1024);
  OutboundQueue queue(nullptr, pool);
  const auto kept = [&] { return pool->stats().kept; };
  // A reply to a request cancelled before it came.
  queue.register_inbound(2, FrameType::loader);
  queue.cancel_inbound(2);
  EXPECT_FALSE(queue.push(2, FrameType::loader, msg(64 * 1024), true));
  EXPECT_EQ(kept(), 1u);
  // A reply cancelled while queued, and a request.
  queue.register_inbound(4, FrameType::loader);
  ASSERT_TRUE(queue.push(4, FrameType::loader, msg(64 * 1024), true));
  queue.cancel_inbound(4);
  EXPECT_EQ(kept(), 2u);
  ASSERT_TRUE(queue.push(5, FrameType::loader, msg(64 * 1024), false));
  queue.cancel_outgoing(5);
  EXPECT_EQ(kept(), 3u);
  // A request cancelled after its first fragment went.
  ASSERT_TRUE(queue.push(7, FrameType::loader, msg(64 * 1024), false));
  ASSERT_TRUE(queue.next(16 * 1024));
  queue.cancel_outgoing(7);
  queue.written();
  EXPECT_EQ(kept(), 4u);
  // Refused for size: a request throws, a reply is answered 503; both payloads go back.
  EXPECT_THROW(queue.push(9, FrameType::loader, msg(max_outbound_bytes + 1), false), OutboundRefused);
  EXPECT_EQ(kept(), 5u);
  queue.register_inbound(10, FrameType::loader);
  ASSERT_TRUE(queue.push(10, FrameType::loader, msg(max_outbound_bytes + 1), true));
  EXPECT_EQ(kept(), 6u);
}

// A progress report is told as of its writing (0.16.0): one whose every request has been fully answered, or
// cancelled, by its turn is dropped unwritten, its payload back to the pool and nothing of it counted, and the next
// message is taken in its place. One still naming a request owed its reply is written.
TEST(Outbound, AReportWhoseRequestsAreAllAnsweredIsDroppedUnwritten) {
  auto pool = std::make_shared<sched::BufferPool>(64 * 1024 * 1024, 1024);
  OutboundQueue queue(nullptr, pool);
  const auto kept = [&] { return pool->stats().kept; };
  queue.register_inbound(2, FrameType::control);
  queue.register_inbound(4, FrameType::control);
  queue.register_inbound(6, FrameType::control);
  queue.push_report(msg(2048), {2, 4});
  queue.push_report(msg(4096), {6});
  ASSERT_TRUE(queue.push(2, FrameType::control, msg(8192), true));
  queue.cancel_inbound(6);
  // 2 still owed: its report is written.
  auto next = queue.next(64 * 1024);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->payload.size(), 2048u);
  queue.written();
  EXPECT_EQ(kept(), 1u);
  // 6 cancelled: its report says nothing, its payload goes back unwritten, and the reply to 2 is next.
  next = queue.next(64 * 1024);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->payload.size(), 8192u);
  EXPECT_EQ(queue.reports_dropped(), 1u);
  EXPECT_EQ(kept(), 2u);
  EXPECT_EQ(queue.bytes(), 8192u);
  queue.written();
  // 2 answered and 4 cancelled: a later report naming both says nothing, and the caller's notice behind it is next.
  queue.cancel_inbound(4);
  queue.push_report(msg(2048), {2, 4});
  ASSERT_TRUE(queue.push(0, FrameType::control, msg(1024), false));
  next = queue.next(64 * 1024);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->payload.size(), 1024u);
  EXPECT_EQ(queue.reports_dropped(), 2u);
  queue.written();
  EXPECT_EQ(kept(), 5u);
  EXPECT_TRUE(queue.drained());
  // With nothing left but a report that says nothing, next() answers none.
  queue.push_report(msg(2048), {2});
  EXPECT_FALSE(queue.next(64 * 1024));
  EXPECT_EQ(queue.reports_dropped(), 3u);
  EXPECT_EQ(queue.size(), 0u);
  EXPECT_EQ(queue.bytes(), 0u);
}

// A notification queued by the caller is the caller's, whatever it says: only the queue's own reports are judged.
TEST(Outbound, ACallersNotificationIsNeverJudgedAsAReport) {
  OutboundQueue queue;
  ASSERT_TRUE(queue.push(0, FrameType::control, Message{message::call_progress, Bytes(8, 0), {}}, false));
  const auto next = queue.next(64 * 1024);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->type, message::call_progress);
  EXPECT_EQ(queue.reports_dropped(), 0u);
}

// A report refused for room is refused as any notification is.
TEST(Outbound, AReportRefusedForRoomThrows) {
  OutboundQueue queue(nullptr, {}, OutboundLimits{.max_messages = 1, .small_reserve_messages = 0});
  ASSERT_TRUE(queue.push(0, FrameType::control, msg(8), false));
  EXPECT_THROW(queue.push_report(msg(8), {2}), OutboundRefused);
  EXPECT_EQ(queue.size(), 1u);
}

TEST(OutboundRefusal, AnEmptyQueueTakesEither) {
  EXPECT_EQ(outbound_refusal(0, 0, 1), nullptr);
  EXPECT_EQ(outbound_refusal(0, 0, small_message + 1), nullptr);
}

// No number of large messages crowds a small one out.
TEST(OutboundRefusal, LargeMessagesStopShortOfTheSmallReserve) {
  const size_t large = small_message + 1;
  const size_t large_cap = max_outbound_messages - small_reserve_messages;
  const size_t large_bytes = max_outbound_bytes - small_reserve_bytes;
  EXPECT_EQ(outbound_refusal(large_cap - 1, 0, large), nullptr);
  EXPECT_NE(outbound_refusal(large_cap, 0, large), nullptr);
  EXPECT_EQ(outbound_refusal(large_cap, 0, small_message), nullptr);
  EXPECT_EQ(outbound_refusal(0, large_bytes - large, large), nullptr);
  EXPECT_NE(outbound_refusal(0, large_bytes - large + 1, large), nullptr);
  EXPECT_EQ(outbound_refusal(0, large_bytes, 100), nullptr);
  EXPECT_EQ(outbound_refusal(max_outbound_messages - 1, 0, 100), nullptr);
  EXPECT_NE(outbound_refusal(max_outbound_messages, 0, 100), nullptr);
  EXPECT_NE(outbound_refusal(0, max_outbound_bytes - 99, 100), nullptr);
  EXPECT_NE(outbound_refusal(0, 0, max_outbound_bytes + 1), nullptr);
}

// The bounds are the caller's (0.13.0, the audit): a queue holds what its limits say, the small
// reserve included, and a reserve as large as the cap leaves large messages nothing.
TEST(OutboundRefusal, TheCallersLimitsBound) {
  OutboundLimits limits;
  limits.max_messages = 4;
  limits.max_bytes = 1000;
  limits.small_message = 10;
  limits.small_reserve_messages = 1;
  limits.small_reserve_bytes = 100;
  EXPECT_EQ(outbound_refusal(2, 0, 11, limits), nullptr);
  EXPECT_NE(outbound_refusal(3, 0, 11, limits), nullptr);
  EXPECT_EQ(outbound_refusal(3, 0, 10, limits), nullptr);
  EXPECT_NE(outbound_refusal(4, 0, 10, limits), nullptr);
  EXPECT_EQ(outbound_refusal(0, 889, 11, limits), nullptr);
  EXPECT_NE(outbound_refusal(0, 890, 11, limits), nullptr);
  EXPECT_EQ(outbound_refusal(0, 990, 10, limits), nullptr);
  limits.small_reserve_messages = 9;
  EXPECT_NE(outbound_refusal(0, 0, 11, limits), nullptr);
  EXPECT_EQ(outbound_refusal(0, 0, 10, limits), nullptr);
}

// The largest payload an empty queue takes is what outbound_refusal() says of one, for every shape of limits.
TEST(OutboundRefusal, TheLargestEverQueuedIsTheLargestAnEmptyQueueTakes) {
  std::vector<OutboundLimits> shapes(6);
  for (auto& each : shapes) {
    each.max_messages = 4;
    each.max_bytes = 1000;
    each.small_message = 10;
    each.small_reserve_messages = 1;
    each.small_reserve_bytes = 100;
  }
  shapes[1].small_reserve_messages = 4;
  shapes[2].small_reserve_bytes = 995;
  shapes[3].small_reserve_bytes = 2000;
  shapes[4].small_message = 5000;
  shapes[5].small_reserve_bytes = 0;
  const std::vector<size_t> largest{900, 10, 10, 10, 1000, 1000};
  for (size_t i = 0; i < shapes.size(); ++i) {
    EXPECT_EQ(largest_outbound(shapes[i]), largest[i]) << i;
    EXPECT_EQ(outbound_refusal(0, 0, largest[i], shapes[i]), nullptr) << i;
    EXPECT_NE(outbound_refusal(0, 0, largest[i] + 1, shapes[i]), nullptr) << i;
  }
  shapes[0].max_messages = 0;
  EXPECT_EQ(largest_outbound(shapes[0]), 0u);
}

// A message no empty queue would take is refused for good, naming both sizes, however full the queue or the
// ledger is; one refused only for what is queued now is not.
TEST(Outbound, AMessageLargerThanItWillEverQueueIsRefusedForGood) {
  OutboundLimits limits;
  limits.max_bytes = 1000;
  limits.small_message = 10;
  limits.small_reserve_bytes = 100;
  sched::RetainedMemoryLedger memory(4096, 512, 1024, 512, 512, &ledger_clock);
  OutboundQueue queue(&memory, {}, limits);
  const auto refused = [&](uint64_t id, size_t size) {
    try {
      queue.push(id, FrameType::loader, msg(size), false);
    } catch (const OutboundRefused& why) {
      return std::make_pair(why.too_large, std::string(why.what()));
    }
    ADD_FAILURE() << size << " bytes were taken";
    return std::make_pair(false, std::string());
  };
  ASSERT_TRUE(queue.push(1, FrameType::loader, msg(900), false));
  EXPECT_FALSE(refused(3, 900).first);
  for (const size_t size : {size_t{901}, size_t{100000}}) {
    const auto [for_good, why] = refused(5, size);
    EXPECT_TRUE(for_good) << size;
    EXPECT_NE(why.find(std::to_string(size) + " bytes"), std::string::npos) << why;
    EXPECT_NE(why.find("the 900 "), std::string::npos) << why;
  }
}

// A message is charged under the session's own lock: no other holder's shed callback is run there, which may wait for that very
// lock (0.16.0).
TEST(Outbound, AFullLedgerAsksNoOtherHolderToGiveBack) {
  sched::RetainedMemoryLedger memory(4096, 512, 0, 0, 512, &ledger_clock);
  int asked = 0;
  const auto cache = memory.try_acquire(sched::WorkClass::speculative, sched::MemoryOwner::hosted, 3400, true, [&] { ++asked; });
  ASSERT_TRUE(cache);
  OutboundQueue queue(&memory);
  EXPECT_THROW(queue.push(1, FrameType::loader, msg(1000), false), OutboundRefused);
  EXPECT_EQ(asked, 0);
}

// A queue built with limits holds them: past its messages a request is refused, and refused
// replies' substitutes stop at with_refusals().
TEST(Outbound, AQueueHoldsItsOwnLimits) {
  OutboundLimits limits;
  limits.max_messages = 2;
  limits.max_pending_replies = 1;
  OutboundQueue queue(nullptr, {}, limits);
  ASSERT_TRUE(queue.push(1, FrameType::control, msg(10), false));
  ASSERT_TRUE(queue.push(3, FrameType::control, msg(10), false));
  EXPECT_THROW(queue.push(5, FrameType::control, msg(10), false), OutboundRefused);
  queue.register_inbound(2, FrameType::control);
  ASSERT_TRUE(queue.push(2, FrameType::control, msg(10), true));
  EXPECT_EQ(queue.size(), 3u);
  queue.register_inbound(4, FrameType::control);
  EXPECT_THROW(queue.push(4, FrameType::control, msg(10), true), OutboundRefused);
}

TEST(Outbound, TheMostUrgentClassLeavesFirst) {
  OutboundQueue queue;
  queue.push(1, FrameType::speculative, msg(10), false);
  queue.push(3, FrameType::loader, msg(10), false);
  queue.push(5, FrameType::read_ahead, msg(10), false);
  queue.push(7, FrameType::foreground, msg(10), false);
  queue.push(9, FrameType::control, msg(10, message::members), false);
  EXPECT_EQ(drain(queue, 4096), (std::vector<uint64_t>{9, 7, 5, 3, 1}));
}

// Law 2's reserved share, on the link: while foreground fragments never stop queueing, loader and speculative
// each have a tenth of the bytes written, foreground keeps at least half, and control waits behind none of them.
TEST(Outbound, BackgroundWorkHasItsTenthOfTheLinkUnderASteadyForeground) {
  constexpr size_t frame = 4096;
  OutboundQueue queue;
  ASSERT_TRUE(queue.push(1, FrameType::foreground, msg(200 * frame), false));
  ASSERT_TRUE(queue.push(3, FrameType::loader, msg(200 * frame), false));
  ASSERT_TRUE(queue.push(5, FrameType::speculative, msg(200 * frame), false));
  std::map<uint64_t, size_t> sent;
  size_t total = 0;
  for (int i = 0; i < 100; ++i) {
    const auto next = queue.next(frame);
    ASSERT_TRUE(next);
    sent[next->request_id] += next->payload.size();
    total += next->payload.size();
    queue.written();
  }
  // A share is kept to within a fragment.
  EXPECT_GE(sent[3] + frame, total / 10);
  EXPECT_GE(sent[5] + frame, total / 10);
  EXPECT_GE(sent[1], total / 2);
  ASSERT_TRUE(queue.push(7, FrameType::control, msg(10), false));
  const auto next = queue.next(frame);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->request_id, 7u);
}

// The share is of bytes, not of turns: loader messages an eighth the size of foreground's fragments still have
// their tenth of what is written.
TEST(Outbound, TheShareOfTheLinkIsCountedInBytes) {
  constexpr size_t frame = 4096;
  OutboundQueue queue(nullptr, {}, OutboundLimits{.max_messages = 1000});
  ASSERT_TRUE(queue.push(1, FrameType::foreground, msg(200 * frame), false));
  for (uint64_t id = 3; id < 3 + 2 * 200; id += 2) ASSERT_TRUE(queue.push(id, FrameType::loader, msg(frame / 8), false));
  size_t loader = 0;
  size_t total = 0;
  while (total < 100 * frame) {
    const auto next = queue.next(frame);
    ASSERT_TRUE(next);
    total += next->payload.size();
    if (next->request_id != 1) loader += next->payload.size();
    queue.written();
  }
  EXPECT_GE(loader, total / 10 - frame);
  EXPECT_LE(loader, total / 2);
}

TEST(Outbound, AMessageLargerThanAFrameLeavesInFragments) {
  OutboundQueue queue;
  queue.push(1, FrameType::loader, msg(10000), false);
  auto first = queue.next(4096);
  ASSERT_TRUE(first);
  EXPECT_TRUE(first->first);
  EXPECT_FALSE(first->last);
  EXPECT_EQ(first->payload.size(), 4096u - told_total_size);
  queue.written();
  auto second = queue.next(4096);
  EXPECT_FALSE(second->first);
  EXPECT_FALSE(second->last);
  queue.written();
  auto third = queue.next(4096);
  EXPECT_TRUE(third->last);
  EXPECT_EQ(third->payload.size(), 10000u - 8192u + told_total_size);
  queue.written();
  EXPECT_FALSE(queue.next(4096));
}

// The first fragment of a message of more than one tells its total, which takes 8 bytes of the frame:
// its slice is that much shorter, and the rest follow at the full frame. A message of one frame tells none.
TEST(Outbound, TheFirstFragmentTellsTheTotalInPlaceOfEightBytes) {
  OutboundQueue queue;
  queue.push(1, FrameType::loader, msg(10000), false);
  queue.push(2, FrameType::loader, msg(4096), false);
  auto first = queue.next(4096);
  ASSERT_TRUE(first);
  EXPECT_TRUE(first->first);
  EXPECT_FALSE(first->last);
  EXPECT_EQ(first->total, std::optional<uint64_t>(10000));
  EXPECT_EQ(first->payload.size(), 4096u - 8u);
  queue.written();
  auto one = queue.next(4096);
  ASSERT_TRUE(one);
  EXPECT_EQ(one->request_id, 2u);
  EXPECT_TRUE(one->first && one->last);
  EXPECT_FALSE(one->total);
  queue.written();
  size_t sent = first->payload.size();
  while (auto rest = queue.next(4096)) {
    EXPECT_FALSE(rest->first);
    EXPECT_FALSE(rest->total);
    sent += rest->payload.size();
    queue.written();
  }
  EXPECT_EQ(sent, 10000u);
}

// The writer reconsiders after every frame: urgent work overtakes a long
// transfer already under way.
TEST(Outbound, UrgentWorkOvertakesATransferBetweenItsFrames) {
  OutboundQueue queue;
  queue.push(1, FrameType::speculative, msg(20000), false);
  auto first = queue.next(4096);
  EXPECT_EQ(first->request_id, 1u);
  queue.push(3, FrameType::foreground, msg(10), false);
  queue.written();
  EXPECT_EQ(queue.next(4096)->request_id, 3u);
}

// Equal classes share the lane frame by frame. Each message fills two frames, its told total included.
TEST(Outbound, EqualClassesTakeTurnsByFrame) {
  OutboundQueue queue;
  queue.push(1, FrameType::loader, msg(8192 - told_total_size), false);
  queue.push(3, FrameType::loader, msg(8192 - told_total_size), false);
  EXPECT_EQ(drain(queue, 4096), (std::vector<uint64_t>{1, 3, 1, 3}));
}

TEST(Outbound, ARequestPastTheLimitIsRefusedWithItsReason) {
  OutboundQueue queue;
  for (size_t i = 0; i < max_outbound_messages - small_reserve_messages; ++i) queue.push(2 * i + 1, FrameType::loader, msg(small_message + 1), false);
  try {
    queue.push(99999, FrameType::loader, msg(small_message + 1), false);
    FAIL() << "a large request past the limit was queued";
  } catch (const OutboundRefused& refused) {
    EXPECT_NE(std::string(refused.what()).find("queue full"), std::string::npos);
  }
  EXPECT_TRUE(queue.push(100001, FrameType::control, msg(10, message::ping), false));
}

// 0.91.3: a reply the queue would refuse goes as a 503 transport_busy in its
// place, so the caller is answered.
TEST(Outbound, AReplyIsNeverDroppedForCapacity) {
  OutboundQueue queue;
  for (size_t i = 0; i < max_outbound_messages; ++i) queue.push(2 * i + 1, FrameType::control, msg(10, message::ping), false);
  queue.register_inbound(2, FrameType::control);
  EXPECT_TRUE(queue.push(2, FrameType::control, msg(10, message::ok), true));
  EXPECT_EQ(queue.size(), max_outbound_messages + 1);
  std::optional<MessageType> type;
  Bytes payload;  // copied: a fragment's span lives only until written()
  while (auto next = queue.next(4096)) {
    if (next->request_id == 2) {
      type = next->type;
      payload.assign(next->payload.begin(), next->payload.end());
    }
    queue.written();
  }
  ASSERT_TRUE(type);
  EXPECT_EQ(*type, message::error);
  const auto refusal = refusal_of({message::error, payload, {}});
  ASSERT_TRUE(refusal);
  EXPECT_EQ(refusal->status, 503);
  EXPECT_EQ(refusal->code, "transport_busy");
  EXPECT_EQ(refusal->message.rfind("reply not sent: ", 0), 0u);
}

// Past one substitute per reply a caller can be awaiting, the queue gives up
// and the session closes, which answers every caller.
TEST(Outbound, SubstitutesStopAtTheirOwnBound) {
  OutboundQueue queue;
  for (size_t i = 0; i < max_outbound_with_refusals; ++i) queue.push(2 * i + 1, FrameType::control, msg(10, message::ping), i >= max_outbound_messages);
  EXPECT_THROW(queue.push(2, FrameType::control, msg(10, message::ok), true), OutboundRefused);
}

// The session queues a reply at its request's class; a promotion of the
// request since raises it.
TEST(Outbound, AReplyTravelsAtItsRequestsClassAndRisesWithIt) {
  OutboundQueue queue;
  queue.register_inbound(2, FrameType::loader);
  queue.push(2, FrameType::loader, msg(10, message::ok), true);
  queue.push(1, FrameType::foreground, msg(10), false);
  EXPECT_EQ(queue.next(4096)->request_id, 1u);
  queue.written();
  auto reply = queue.next(4096);
  EXPECT_EQ(reply->request_id, 2u);
  EXPECT_EQ(reply->frame, FrameType::loader);
  queue.written();

  queue.register_inbound(4, FrameType::speculative);
  queue.push(4, FrameType::speculative, msg(10, message::ok), true);
  queue.push(3, FrameType::loader, msg(10), false);
  queue.promote_inbound(4, FrameType::foreground);
  auto first = queue.next(4096);
  EXPECT_EQ(first->request_id, 4u);
  EXPECT_EQ(first->frame, FrameType::foreground);
}

// The peer cancelled its request: its queued reply goes, and a reply the
// handler produces later is dropped.
TEST(Outbound, ACancelledRequestsReplyIsNeverSent) {
  OutboundQueue queue;
  queue.register_inbound(2, FrameType::loader);
  queue.push(2, FrameType::loader, msg(10, message::ok), true);
  queue.cancel_inbound(2);
  EXPECT_FALSE(queue.next(4096));
  queue.register_inbound(4, FrameType::loader);
  queue.cancel_inbound(4);
  EXPECT_FALSE(queue.push(4, FrameType::loader, msg(10, message::ok), true));
  // An unregistered id makes no tombstone: a peer cannot grow the set.
  queue.cancel_inbound(99);
  EXPECT_TRUE(queue.push(99, FrameType::loader, msg(10, message::ok), true));
}

TEST(Outbound, APromotedRequestOvertakesItsOldPeers) {
  OutboundQueue queue;
  queue.push(1, FrameType::speculative, msg(10), false);
  queue.push(3, FrameType::speculative, msg(10), false);
  queue.promote_outgoing(3, FrameType::foreground);
  EXPECT_EQ(drain(queue, 4096), (std::vector<uint64_t>{3, 1}));
}

// A promotion that arrives while a fragment is being written applies to the
// rest of that message.
TEST(Outbound, APromotionDuringAWriteAppliesToTheRest) {
  OutboundQueue queue;
  queue.push(1, FrameType::speculative, msg(8192), false);
  queue.push(3, FrameType::loader, msg(10), false);
  auto first = queue.next(4096);
  EXPECT_EQ(first->request_id, 3u);
  queue.written();
  first = queue.next(4096);
  EXPECT_EQ(first->request_id, 1u);
  queue.promote_outgoing(1, FrameType::foreground);
  queue.push(5, FrameType::loader, msg(10), false);
  queue.written();
  const auto rest = queue.next(4096);
  EXPECT_EQ(rest->request_id, 1u);
  EXPECT_EQ(rest->frame, FrameType::foreground);
}

TEST(Outbound, ACancelledRequestLeavesTheQueueEvenMidTransfer) {
  OutboundQueue queue;
  queue.push(1, FrameType::loader, msg(10), false);
  queue.cancel_outgoing(1);
  EXPECT_FALSE(queue.next(4096));
  queue.push(3, FrameType::loader, msg(10000), false);
  ASSERT_TRUE(queue.next(4096));
  queue.cancel_outgoing(3);
  queue.written();
  EXPECT_FALSE(queue.next(4096));
}

TEST(Outbound, ANotificationIsToldWhetherItWasSent) {
  OutboundQueue queue;
  std::vector<bool> told;
  queue.push(0, FrameType::control, msg(10, message::telemetry), false, [&](bool sent) { told.push_back(sent); });
  queue.push(0, FrameType::control, msg(10, message::telemetry), false, [&](bool sent) { told.push_back(sent); });
  ASSERT_TRUE(queue.next(4096));
  queue.written();
  queue.abandon();
  EXPECT_EQ(told, (std::vector<bool>{true, false}));
  EXPECT_EQ(queue.size(), 0u);
}

TEST(Outbound, CountsItsQueuedBytes) {
  OutboundQueue queue;
  queue.push(1, FrameType::loader, msg(1000), false);
  queue.push(3, FrameType::loader, msg(500), false);
  EXPECT_EQ(queue.bytes(), 1500u);
  ASSERT_TRUE(queue.next(4096));
  queue.written();
  EXPECT_EQ(queue.bytes(), 500u);
}

TEST(Outbound, ChargesQueuedMessagesToTheMemoryLedger) {
  sched::RetainedMemoryLedger memory(4096, 512, 1024, 512, 512, &ledger_clock);
  OutboundQueue queue(&memory);
  queue.push(1, FrameType::loader, msg(1000), false);
  EXPECT_GE(memory.stats().used_bytes, 1000u);
  EXPECT_THROW(queue.push(3, FrameType::loader, msg(3000), false), OutboundRefused);
  // A reply the ledger refuses is substituted, never dropped.
  queue.register_inbound(2, FrameType::loader);
  EXPECT_TRUE(queue.push(2, FrameType::loader, msg(3000, message::ok), true));
  drain(queue, 4096);
  EXPECT_EQ(memory.stats().used_bytes, 0u);
}

}  // namespace
}  // namespace dannan::net
