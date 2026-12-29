//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// read_prefix() gathers one acceptor's pages one after another. What it has gathered is moved on to the next page, never copied:
// a copy a page makes reading n names cost n * n / page, which at a million names under one prefix was minutes.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <cstdlib>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/wire.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace {

// The allocations made on this thread while `counting`. Per thread, so no other thread's work is counted while a test
// counts; replacing operator new is the only way to see a copy the code under test makes inside itself.
thread_local bool counting = false;
thread_local size_t allocations = 0;

}  // namespace

void* operator new(std::size_t size) {
  if (counting) ++allocations;
  if (void* out = std::malloc(size == 0 ? 1 : size)) return out;
  throw std::bad_alloc();
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  if (counting) ++allocations;
  return std::malloc(size == 0 ? 1 : size);
}
// The pair above and below is one: GCC, inlining these where it sees a new, takes their free() for a mismatch.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
__attribute__((noinline)) void operator delete(void* p) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void* p, std::size_t) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Name named(const std::string& text) { return Name(text.begin(), text.end()); }

// One node, its own genesis set, so its pages are served locally and nothing else is in the way.
struct Alone {
  boost::asio::io_context io;
  test::SteppedTime time;
  crypto::openssl::EvpHash hash{crypto::algorithm::sha3_256};
  ReplicaSet genesis = ReplicaSet::of({node(1)}, 0);
  std::shared_ptr<MemoryStore> memory = std::make_shared<MemoryStore>(io.get_executor(), true);
  Agreement agreement{io.get_executor(),
                      node(1),
                      node(9),
                      Agreement::Table{1, genesis},
                      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress,
                         sched::WorkClass, std::function<void(std::optional<net::Bytes>, Unanswered)>) { return contract::Cancel([] {}); },
                      [](const identity::NodeId&, const std::string&) { return true; },
                      &time,
                      [](std::chrono::milliseconds, std::function<void()>) { return contract::Cancel([] {}); },
                      {},
                      {},
                      {},
                      {},
                      nullptr,
                      &hash};

  Alone() { agreement.serve("alone", "alone", memory); }

  void hold(size_t count) {
    Held held;
    for (size_t i = 0; i < count; ++i) {
      AcceptorState state;
      state.promised = state.accepted = state.changed_at = Ballot{1, node(1), node(9)};
      state.value = named("v");
      state.has_value = true;
      held.names.push_back(named("p/" + std::to_string(i)));
      held.states.push_back(std::move(state));
    }
    bool kept = false;
    memory->keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
    io.restart();
    io.run();
    ASSERT_TRUE(kept);
  }

  // Allocations per name of one read_prefix() of every name held.
  double per_name(size_t count) {
    std::optional<Outcome> read;
    allocations = 0;
    counting = true;
    agreement.read_prefix("alone", 0, named("p/"), {node(1)}, 0, 60s, io.get_executor(), [&](Outcome out) { read = std::move(out); });
    io.restart();
    io.run();
    counting = false;
    EXPECT_TRUE(read && read->committed) << (read ? read->why : "untold");
    EXPECT_EQ(read ? read->names.size() : 0u, count);
    return static_cast<double>(allocations) / static_cast<double>(count);
  }
};

// The design's cost: a prefix read of n names costs about n, so what it allocates a name is the same at 16 pages and at 64.
// A copy of what is gathered at each page adds about half the pages a name: 8 at 16 pages, 32 at 64.
TEST(PrefixReadCost, WhatAReadAllocatesANameDoesNotGrowWithThePages) {
  const size_t few = 16 * max_names_page;
  const size_t many = 64 * max_names_page;
  double at_few = 0;
  double at_many = 0;
  {
    Alone a;
    a.hold(few);
    at_few = a.per_name(few);
  }
  {
    Alone a;
    a.hold(many);
    at_many = a.per_name(many);
  }
  EXPECT_LE(at_many, at_few + 4) << "allocations a name: " << at_few << " at 16 pages, " << at_many << " at 64";
}

}  // namespace
}  // namespace dannan::agree
