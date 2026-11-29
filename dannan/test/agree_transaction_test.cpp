//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Atomic commit's encodings (TODO/2026-11-29-atomic-commit.md): a transaction's id orders by age
// across the cluster, an intent is told from any other value, and a record survives the wire.

#include <gtest/gtest.h>

#include <algorithm>

#include "dannan/agree/transaction.h"

namespace dannan::agree {
namespace {

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }

// Older wins: an earlier stamp is a smaller id whichever node began it.
TEST(TxnIds, OrderByAgeAcrossNodes) {
  const auto older = TxnId::of(1000, node(9), node(9));
  const auto younger = TxnId::of(1001, node(1), node(1));
  EXPECT_LT(older, younger);
  EXPECT_EQ(older.stamp(), 1000u);
  EXPECT_EQ(TxnId::of(~0ull, node(1), node(2)).stamp(), ~0ull);
  // Same stamp: still distinct, by node and then epoch.
  EXPECT_NE(TxnId::of(5, node(1), node(2)), TxnId::of(5, node(2), node(2)));
  EXPECT_NE(TxnId::of(5, node(1), node(2)), TxnId::of(5, node(1), node(3)));
}

TEST(Intents, RoundTripAndAreToldFromAnyOtherValue) {
  const Intent with{TxnId::of(7, node(1), node(2)), 12, bytes("before")};
  const Intent absent{TxnId::of(8, node(1), node(2)), 0, std::nullopt};
  EXPECT_EQ(decode_intent(encode_intent(with)), with);
  EXPECT_EQ(decode_intent(encode_intent(absent)), absent);
  // Any value that is not one is not one, never an error.
  EXPECT_FALSE(decode_intent(bytes("an ordinary value")));
  EXPECT_FALSE(decode_intent(Bytes{}));
  auto truncated = encode_intent(with);
  truncated.pop_back();
  EXPECT_FALSE(decode_intent(truncated));
  auto longer = encode_intent(with);
  longer.push_back(0);
  EXPECT_FALSE(decode_intent(longer));
  auto past = encode_intent(Intent{TxnId{}, max_slots - 1, std::nullopt});
  EXPECT_TRUE(decode_intent(past));
  // A record slot past the largest table is no intent of Dannan's.
  past = encode_intent(Intent{TxnId{}, max_slots, std::nullopt});
  EXPECT_FALSE(decode_intent(past));
}

TEST(TxnRecords, RoundTripInEveryState) {
  TxnRecord pending;
  pending.expiry_stamp = 99;
  EXPECT_EQ(decode_record(encode_record(pending)), pending);
  TxnRecord committed;
  committed.state = TxnState::committed;
  committed.expiry_stamp = 100;
  committed.commit_stamp = 101;
  committed.names = {{bytes("a"), bytes("b")}, {bytes("c")}};
  committed.values = {{bytes("1"), std::nullopt}, {bytes("3")}};
  EXPECT_EQ(decode_record(encode_record(committed)), committed);
  TxnRecord aborted;
  aborted.state = TxnState::aborted;
  EXPECT_EQ(decode_record(encode_record(aborted)), aborted);
}

TEST(TxnRecords, MalformedBytesAreRefused) {
  TxnRecord record;
  record.state = TxnState::committed;
  record.names = {{bytes("a")}};
  record.values = {{bytes("1")}};
  auto encoded = encode_record(record);
  auto truncated = encoded;
  truncated.pop_back();
  EXPECT_THROW(decode_record(truncated), std::runtime_error);
  auto longer = encoded;
  longer.push_back(0);
  EXPECT_THROW(decode_record(longer), std::runtime_error);
  auto unknown = encoded;
  unknown[1] = 4;
  EXPECT_THROW(decode_record(unknown), std::runtime_error);
  unknown[0] = 2;
  EXPECT_THROW(decode_record(unknown), std::runtime_error);
  TxnRecord mismatched;
  mismatched.names = {{bytes("a")}};
  EXPECT_THROW(encode_record(mismatched), std::invalid_argument);
}

// A record's name is reserved, so no hosted name collides with one.
TEST(TxnRecords, NamesUnderTheReservedPrefix) {
  const auto id = TxnId::of(42, node(3), node(4));
  const auto name = record_name(id);
  EXPECT_TRUE(is_reserved(name));
  EXPECT_TRUE(std::equal(id.bytes.begin(), id.bytes.end(), name.end() - 40));
  EXPECT_FALSE(is_reserved(bytes("dannan.txn/")));
  EXPECT_FALSE(is_reserved(Bytes{0xFF, 0x00}));
  EXPECT_TRUE(is_reserved(Name(reserved_prefix().begin(), reserved_prefix().end())));
}

}  // namespace
}  // namespace dannan::agree
