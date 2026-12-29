//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A slot's names read a page at a time (AcceptorStore::load_page, 0.16.0): a names page and a prefix page read about the
// page from the store, not the whole slot, so going through a slot of n names reads about n states and not n * n / limit.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <optional>
#include <string>
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/wire.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/test/fixtures/stepped_time.h"

namespace dannan::agree {
namespace {

using namespace std::chrono_literals;

identity::NodeId node(uint8_t b) {
  identity::NodeId out;
  out.bytes.fill(b);
  return out;
}

Name named(const std::string& text) { return Name(text.begin(), text.end()); }

// A memory store that counts the states its loads give back. With `own_page` false it leaves load_page() to the default.
class CountingStore : public AcceptorStore {
 public:
  CountingStore(std::shared_ptr<MemoryStore> inner, bool own_page) : _inner(std::move(inner)), _own_page(own_page) {}

  void load(Slot slot, std::span<const Name> names, bool every, bool values, std::function<void(Held)> done) override {
    _inner->load(slot, names, every, values, counted(std::move(done)));
  }
  void load_prefix(Slot slot, std::span<const uint8_t> prefix, std::function<void(Held)> done) override {
    _inner->load_prefix(slot, prefix, counted(std::move(done)));
  }
  void load_page(Slot slot, std::span<const uint8_t> prefix, const std::optional<Name>& after, size_t limit, std::function<void(Held)> done) override {
    if (!_own_page) return AcceptorStore::load_page(slot, prefix, after, limit, std::move(done));
    _inner->load_page(slot, prefix, after, limit, counted(std::move(done)));
  }
  void keep(Slot slot, const Held& held, std::function<void(Kept)> done) override { _inner->keep(slot, held, std::move(done)); }
  bool ready() const override { return _inner->ready(); }
  bool keeps_stamp_floor() const override { return _inner->keeps_stamp_floor(); }

  size_t read = 0;

 private:
  std::function<void(Held)> counted(std::function<void(Held)> done) {
    return [this, done = std::move(done)](Held held) {
      read += held.states.size();
      done(std::move(held));
    };
  }

  std::shared_ptr<MemoryStore> _inner;
  bool _own_page;
};

// One Agreement alone over a counting store, answering the pages it is asked for.
struct Paged {
  boost::asio::io_context io;
  test::SteppedTime time;
  crypto::openssl::EvpHash hash{crypto::algorithm::sha3_256};
  ReplicaSet genesis = ReplicaSet::of({node(1), node(2), node(3)}, 0);
  std::shared_ptr<MemoryStore> memory = std::make_shared<MemoryStore>(io.get_executor(), true);
  std::shared_ptr<CountingStore> store = std::make_shared<CountingStore>(memory, true);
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

  Paged() { agreement.serve("paged", "paged", store); }

  void settle() {
    io.restart();
    io.poll();
  }
  // Holds each of `names` in slot 0, accepted under set `version` with a value, or only promised.
  void hold(const std::vector<Name>& names, uint64_t version = 0, bool accepted = true, std::optional<ReplicaSet> served = std::nullopt) {
    Held held;
    held.slot.served = std::move(served);
    for (const auto& name : names) {
      AcceptorState state;
      state.promised = Ballot{version + 1, node(1), node(9)};
      if (accepted) {
        state.accepted = state.changed_at = state.promised;
        state.value = named("v");
        state.has_value = true;
      }
      state.set_version = version;
      held.names.push_back(name);
      held.states.push_back(std::move(state));
    }
    bool kept = false;
    memory->keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
    settle();
    ASSERT_TRUE(kept);
  }
  net::Message asked(net::Message message) {
    std::optional<net::Message> answer;
    const auto now = agreement.serve_request(node(2), std::move(message), [&](net::Message told) { answer = std::move(told); });
    EXPECT_FALSE(now);
    settle();
    EXPECT_TRUE(answer);
    return answer.value_or(net::Message{});
  }
  NamesAnswer names_page(std::optional<Name> after, uint32_t limit) {
    auto out = decode_names_answer(
        asked(net::Message{net::message::agree_names, encode(NamesMessage{"paged", 0, table_fingerprint(1, genesis), after, limit}), {}}).payload);
    EXPECT_FALSE(out.refused) << out.refused->why;
    return out;
  }
  PrefixAnswer prefix_page(const std::string& prefix, std::optional<Name> after, uint32_t limit) {
    auto out = decode_prefix_answer(
        asked(net::Message{
                  net::message::agree_prefix, encode(PrefixMessage{"paged", table_fingerprint(1, genesis), genesis, 0, named(prefix), after, limit}), {}})
            .payload);
    EXPECT_FALSE(out.refused) << out.refused->why;
    return out;
  }
  // Every name of the slot, page by page, and how many pages it took.
  std::pair<std::vector<Name>, size_t> every_name(uint32_t limit) {
    std::vector<Name> out;
    std::optional<Name> after;
    for (size_t pages = 1;; ++pages) {
      const auto page = names_page(after, limit);
      out.insert(out.end(), page.names.begin(), page.names.end());
      if (!page.more || page.names.empty()) return {out, pages};
      after = page.names.back();
    }
  }
  std::pair<std::vector<Name>, size_t> every_name_under(const std::string& prefix, uint32_t limit) {
    std::vector<Name> out;
    std::optional<Name> after;
    for (size_t pages = 1;; ++pages) {
      const auto page = prefix_page(prefix, after, limit);
      for (const auto& entry : page.held.entries) out.push_back(entry.name);
      if (!page.more || page.held.entries.empty()) return {out, pages};
      after = out.back();
    }
  }
};

std::vector<Name> numbered(const std::string& head, size_t count) {
  std::vector<Name> out;
  for (size_t i = 0; i < count; ++i) out.push_back(named(head + std::to_string(i)));
  return out;
}

std::vector<Name> in_order(std::vector<Name> names) {
  std::sort(names.begin(), names.end(), NameBefore{});
  return names;
}

constexpr size_t many = 5 * max_names_page;

// The design's cost: paging a slot of n names reads about n states in all, not the slot once a page.
TEST(StorePage, PagingASlotsNamesReadsEachNameAboutOnce) {
  Paged p;
  const auto names = numbered("n", many);
  p.hold(names);
  const auto [told, pages] = p.every_name(max_names_page);
  EXPECT_EQ(told, in_order(names));
  EXPECT_GE(pages, 5u);
  EXPECT_LE(p.store->read, 2 * many) << "states read for " << many << " names in " << pages << " pages";
}

TEST(StorePage, PagingAPrefixReadsEachNameUnderItAboutOnce) {
  Paged p;
  const auto under = numbered("p/", many);
  p.hold(under);
  p.hold(numbered("q/", many));
  const auto [told, pages] = p.every_name_under("p/", max_names_page);
  EXPECT_EQ(told, in_order(under));
  EXPECT_GE(pages, 5u);
  EXPECT_LE(p.store->read, 2 * many) << "states read for " << many << " names in " << pages << " pages";
}

// Names a page leaves out (an older set's) may fill whole store pages: the page goes on past them, and is full or the last.
TEST(StorePage, ANamesPageGoesOnPastWhatItLeavesOut) {
  Paged p;
  const auto served = ReplicaSet::of({node(1), node(2), node(3)}, 2);
  p.hold(numbered("a", 3 * max_names_page), 1, true, served);
  const auto kept = numbered("b", 10);
  p.hold(kept, 2, true, served);
  const auto sorted = in_order(kept);
  const auto first = p.names_page(std::nullopt, 4);
  EXPECT_EQ(first.names, (std::vector<Name>(sorted.begin(), sorted.begin() + 4)));
  EXPECT_TRUE(first.more);
  const auto [told, pages] = p.every_name(4);
  EXPECT_EQ(told, sorted);
  EXPECT_EQ(pages, 3u);
}

TEST(StorePage, APrefixPageGoesOnPastWhatItLeavesOut) {
  Paged p;
  p.hold(numbered("p/a", 3 * max_names_page), 0, false);
  const auto kept = numbered("p/b", 10);
  p.hold(kept);
  const auto first = p.prefix_page("p/", std::nullopt, 4);
  ASSERT_EQ(first.held.entries.size(), 4u);
  EXPECT_TRUE(first.more);
  const auto [told, pages] = p.every_name_under("p/", 4);
  EXPECT_EQ(told, in_order(kept));
  EXPECT_EQ(pages, 3u);
}

// A last page that is full says it is the last, and a page past it is empty.
TEST(StorePage, AFullLastPageSaysItIsTheLast) {
  Paged p;
  const auto names = numbered("n", 8);
  p.hold(names);
  const auto first = p.names_page(std::nullopt, 8);
  EXPECT_EQ(first.names, in_order(names));
  EXPECT_FALSE(first.more);
  const auto past = p.names_page(in_order(names).back(), 8);
  EXPECT_TRUE(past.names.empty());
  EXPECT_FALSE(past.more);
}

// The default (load_prefix(), sorted and cut) and the memory store's own walk give the same page, whatever is asked.
TEST(StorePage, TheDefaultAndTheMemoryStoresOwnGiveTheSamePage) {
  boost::asio::io_context io;
  const auto memory = std::make_shared<MemoryStore>(io.get_executor(), true);
  CountingStore own(memory, true);
  CountingStore fallback(memory, false);
  Held held;
  held.slot.served = ReplicaSet::of({node(1)}, 0);
  for (const auto& text : {"a", "p", "p/", "p/1", "p/12", "p/2", "p/2/x", "p0", "q/1", "zz"}) {
    AcceptorState state;
    state.promised = state.accepted = state.changed_at = Ballot{1, node(1), node(9)};
    if (std::string(text) != "p/1") {
      state.value = named(text);
      state.has_value = true;
    }
    held.names.push_back(named(text));
    held.states.push_back(std::move(state));
  }
  bool kept = false;
  memory->keep(0, held, [&](AcceptorStore::Kept told) { kept = told.kept; });
  io.run();
  ASSERT_TRUE(kept);
  const auto page = [&](AcceptorStore& store, Slot slot, const std::string& prefix, const std::optional<Name>& after, size_t limit) {
    std::optional<Held> out;
    store.load_page(slot, named(prefix), after, limit, [&](Held got) { out = std::move(got); });
    io.restart();
    io.run();
    EXPECT_TRUE(out);
    return out.value_or(Held{});
  };
  size_t compared = 0;
  for (const Slot slot : {Slot{0}, Slot{1}}) {
    for (const std::string prefix : {"", "p", "p/", "p/2", "zz", "zzz"}) {
      for (const std::optional<Name>& after :
           {std::optional<Name>{}, std::optional<Name>{named("")}, std::optional<Name>{named("a")}, std::optional<Name>{named("p/")},
            std::optional<Name>{named("p/12")}, std::optional<Name>{named("p/3")}, std::optional<Name>{named("zz")}}) {
        for (const size_t limit : {size_t{0}, size_t{1}, size_t{2}, size_t{100}}) {
          const auto mine = page(own, slot, prefix, after, limit);
          const auto theirs = page(fallback, slot, prefix, after, limit);
          const auto where = "slot " + std::to_string(slot) + " prefix '" + prefix + "' after '" +
                             (after ? std::string(after->begin(), after->end()) : "none") + "' limit " + std::to_string(limit);
          EXPECT_EQ(mine.slot.served, theirs.slot.served) << where;
          ASSERT_EQ(mine.names, theirs.names) << where;
          ASSERT_EQ(mine.states.size(), theirs.states.size()) << where;
          EXPECT_LE(mine.names.size(), limit) << where;
          for (size_t i = 0; i < mine.states.size(); ++i) {
            EXPECT_EQ(mine.states[i].accepted, theirs.states[i].accepted) << where;
            EXPECT_EQ(mine.states[i].has_value, theirs.states[i].has_value) << where;
            EXPECT_FALSE(mine.states[i].value) << where;
            EXPECT_FALSE(theirs.states[i].value) << where;
          }
          ++compared;
        }
      }
    }
  }
  EXPECT_EQ(compared, 2u * 6u * 7u * 4u);
  // The memory store's own reads only the page: the default, the whole prefix each time.
  EXPECT_LT(own.read, fallback.read);
}

}  // namespace
}  // namespace dannan::agree
