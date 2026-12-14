//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The admin kit's lists (0.16.0; TODO/2026-12-13-admin-kit-note.md, and Tir Admin's docs/admin-api.md,
// "Lists"): each sort and filter form, null last both ways, the page bounds, the cursor, items added and
// removed between pages, and a store-like source never asked for the whole list.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/admin/lists.h"
#include "dannan/encoding/base.h"

namespace dannan::admin {
namespace {

namespace asio = boost::asio;

struct Peer {
  Peer(std::string id_, std::string name_ = {}, std::optional<std::string> state_ = {}, std::optional<int64_t> seen_ = {}, std::optional<double> load_ = {},
       bool up_ = false)
      : id(std::move(id_)), name(std::move(name_)), state(std::move(state_)), seen_ms(seen_), load(load_), up(up_) {}
  std::string id;
  std::string name;
  std::optional<std::string> state;
  std::optional<int64_t> seen_ms;
  std::optional<double> load;
  bool up = false;
};

template <class V>
FieldValue or_null(const std::optional<V>& value) {
  if (!value) return std::monostate{};
  return *value;
}

ListSpec<Peer> peers_spec(std::string default_sort = "state,id") {
  using F = ListSpec<Peer>::Field;
  return ListSpec<Peer>(
      {
          F{{"id", FieldKind::string}, [](const Peer& p) -> FieldValue { return p.id; }},
          F{{"name", FieldKind::string, {}, true}, [](const Peer& p) -> FieldValue { return p.name; }},
          F{{"state", FieldKind::enumeration, {"joining", "up", "draining", "departed"}, true}, [](const Peer& p) { return or_null(p.state); }},
          F{{"seen", FieldKind::time}, [](const Peer& p) { return or_null(p.seen_ms); }},
          F{{"load", FieldKind::number}, [](const Peer& p) { return or_null(p.load); }},
          F{{"up", FieldKind::boolean}, [](const Peer& p) -> FieldValue { return p.up; }},
      },
      [](const Peer& p) { return p.id; }, [](const Peer& p) { return json::value(json::string(p.id)); }, std::move(default_sort));
}

std::vector<Peer> five() {
  return {
      {"n1", "Alpha", "up", 100, 0.5, true},         {"n2", "beta", "joining", 300, std::nullopt, false},
      {"n3", "Gamma", std::nullopt, 200, 2.0, true}, {"n4", "ALPHABET", "departed", std::nullopt, 1.0, false},
      {"n5", "delta", "up", 400, 0.25, true},
  };
}

// The query string `text` (no percent-decoding needed by these tests) as the exchange gives it.
std::multimap<std::string, std::string> query_of(const std::string& text) {
  std::multimap<std::string, std::string> out;
  size_t at = 0;
  while (at < text.size()) {
    auto end = text.find('&', at);
    if (end == std::string::npos) end = text.size();
    const auto pair = text.substr(at, end - at);
    const auto eq = pair.find('=');
    out.emplace(pair.substr(0, eq), eq == std::string::npos ? std::string() : pair.substr(eq + 1));
    at = end + 1;
  }
  return out;
}

struct Page {
  std::vector<std::string> ids;
  std::optional<std::string> next;
};

// One page, or nothing with why the query was refused.
std::optional<Page> page_of(const ListSpec<Peer>& spec, ListSource<Peer>& source, const std::string& text, std::string* why = nullptr, Paging paging = {}) {
  auto query = list_query(spec.schema(), query_of(text), paging, why);
  if (!query) return std::nullopt;
  asio::io_context io;
  std::optional<json::object> got;
  read_page(spec, source, std::move(*query), io.get_executor(), [&](std::optional<json::object> page, std::string) { got = std::move(page); });
  io.run();
  EXPECT_TRUE(got);
  if (!got) return std::nullopt;
  Page out;
  for (const auto& item : got->at("items").as_array()) out.ids.emplace_back(item.as_string());
  if (got->at("next").is_string()) out.next = std::string(got->at("next").as_string());
  return out;
}

std::vector<std::string> ids_of(const std::string& text, std::vector<Peer> items = five()) {
  const auto spec = peers_spec();
  VectorSource<Peer> source(spec, [items] { return items; });
  std::string why;
  const auto page = page_of(spec, source, text, &why);
  EXPECT_TRUE(page) << text << ": " << why;
  return page ? page->ids : std::vector<std::string>{};
}

bool refused(const std::string& text, Paging paging = {}) {
  std::string why;
  const auto spec = peers_spec();
  const bool out = !list_query(spec.schema(), query_of(text), paging, &why);
  if (out) {
    EXPECT_FALSE(why.empty()) << text;
  }
  return out;
}

using Ids = std::vector<std::string>;

// --- Order --------------------------------------------------------------------

TEST(AdminLists, WithNoSortTheListIsInItsDefaultOrderTheIdBreakingTies) {
  // state in its listed order (joining, up, draining, departed), null last; the two `up` by id.
  EXPECT_EQ(ids_of(""), (Ids{"n2", "n1", "n5", "n4", "n3"}));
}

TEST(AdminLists, ASpecWithNoDefaultOrderIsInIdOrder) {
  const auto spec = peers_spec("");
  auto items = five();
  std::reverse(items.begin(), items.end());
  VectorSource<Peer> source(spec, [items] { return items; });
  EXPECT_EQ(page_of(spec, source, "")->ids, (Ids{"n1", "n2", "n3", "n4", "n5"}));
}

TEST(AdminLists, EachKindSortsAscendingAndDescendingWithNullLastBothWays) {
  EXPECT_EQ(ids_of("sort=name"), (Ids{"n4", "n1", "n3", "n2", "n5"}));  // bytewise: upper case first
  EXPECT_EQ(ids_of("sort=-name"), (Ids{"n5", "n2", "n3", "n1", "n4"}));
  EXPECT_EQ(ids_of("sort=seen"), (Ids{"n1", "n3", "n2", "n5", "n4"}));
  EXPECT_EQ(ids_of("sort=-seen"), (Ids{"n5", "n2", "n3", "n1", "n4"}));
  EXPECT_EQ(ids_of("sort=load"), (Ids{"n5", "n1", "n4", "n3", "n2"}));
  EXPECT_EQ(ids_of("sort=-load"), (Ids{"n3", "n4", "n1", "n5", "n2"}));
  EXPECT_EQ(ids_of("sort=-state"), (Ids{"n4", "n1", "n5", "n2", "n3"}));
  EXPECT_EQ(ids_of("sort=up,id"), (Ids{"n2", "n4", "n1", "n3", "n5"}));  // false before true
  EXPECT_EQ(ids_of("sort=-up,-id"), (Ids{"n5", "n3", "n1", "n4", "n2"}));
}

TEST(AdminLists, SeveralKeysSortInTurn) { EXPECT_EQ(ids_of("sort=-up,load"), (Ids{"n5", "n1", "n3", "n4", "n2"})); }

TEST(AdminLists, NumbersOfEachRepresentationCompareByValue) {
  using F = ListSpec<Peer>::Field;
  // An int64, a uint64 past INT64_MAX and a double, in one number field.
  const ListSpec<Peer> spec(
      {F{{"n", FieldKind::number},
         [](const Peer& p) -> FieldValue {
           if (p.id == "a") return int64_t{-3};
           if (p.id == "b") return uint64_t{18446744073709551615ull};
           if (p.id == "c") return 2.5;
           return uint64_t{9223372036854775808ull};
         }}},
      [](const Peer& p) { return p.id; }, [](const Peer& p) { return json::value(json::string(p.id)); });
  const std::vector<Peer> items{{"b"}, {"d"}, {"c"}, {"a"}};
  VectorSource<Peer> source(spec, [items] { return items; });
  EXPECT_EQ(page_of(spec, source, "sort=n")->ids, (Ids{"a", "c", "d", "b"}));
  EXPECT_EQ(page_of(spec, source, "filter[n][gt]=9223372036854775807")->ids, (Ids{"b", "d"}));
  EXPECT_EQ(page_of(spec, source, "filter[n][lt]=0")->ids, (Ids{"a"}));
}

// --- Filters ------------------------------------------------------------------

TEST(AdminLists, AFilterKeepsEqualValuesAndACommaKeepsAnyOfThem) {
  EXPECT_EQ(ids_of("filter[state]=up&sort=id"), (Ids{"n1", "n5"}));
  EXPECT_EQ(ids_of("filter[state]=up,joining&sort=id"), (Ids{"n1", "n2", "n5"}));
  EXPECT_EQ(ids_of("filter[up]=false&sort=id"), (Ids{"n2", "n4"}));
  EXPECT_EQ(ids_of("filter[load]=1&sort=id"), (Ids{"n4"}));  // an integer matches the double 1.0
  EXPECT_EQ(ids_of("filter[seen]=200"), (Ids{"n3"}));
  EXPECT_EQ(ids_of("filter[name]=beta"), (Ids{"n2"}));
}

TEST(AdminLists, SeveralFiltersKeepWhatPassesThemAll) { EXPECT_EQ(ids_of("filter[up]=true&filter[load][lt]=1&sort=id"), (Ids{"n1", "n5"})); }

TEST(AdminLists, RangesOnATimeAndANumber) {
  EXPECT_EQ(ids_of("filter[seen][gt]=200&sort=id"), (Ids{"n2", "n5"}));
  EXPECT_EQ(ids_of("filter[seen][gte]=200&sort=id"), (Ids{"n2", "n3", "n5"}));
  EXPECT_EQ(ids_of("filter[seen][lt]=200&sort=id"), (Ids{"n1"}));
  EXPECT_EQ(ids_of("filter[seen][gte]=100&filter[seen][lte]=300&sort=id"), (Ids{"n1", "n2", "n3"}));
  EXPECT_EQ(ids_of("filter[load][gte]=0.5&sort=id"), (Ids{"n1", "n3", "n4"}));
}

TEST(AdminLists, ANullPassesNoFilterOnItsField) {
  EXPECT_EQ(ids_of("filter[seen][lt]=1000&sort=id"), (Ids{"n1", "n2", "n3", "n5"}));
  EXPECT_EQ(ids_of("filter[load][gte]=0&sort=id"), (Ids{"n1", "n3", "n4", "n5"}));
  EXPECT_EQ(ids_of("filter[state]=joining,up,draining,departed&sort=id"), (Ids{"n1", "n2", "n4", "n5"}));
}

TEST(AdminLists, QSearchesTheTextFieldsIgnoringCase) {
  EXPECT_EQ(ids_of("q=alpha&sort=id"), (Ids{"n1", "n4"}));
  EXPECT_EQ(ids_of("q=ALPHA&sort=id"), (Ids{"n1", "n4"}));
  EXPECT_EQ(ids_of("q=part&sort=id"), (Ids{"n4"}));  // the state, departed, is a text field
  EXPECT_EQ(ids_of("q=n1"), (Ids{}));                // the id is not
  EXPECT_EQ(ids_of("q=a&filter[up]=true&sort=id"), (Ids{"n1", "n3", "n5"}));
}

// Case is ignored past ASCII, by Unicode simple folding: q is looked for folded in the folded text.
TEST(AdminLists, QIgnoresCaseBeyondAscii) {
  const std::vector<Peer> items = {
      {"n1", "ÉCOLE"},     // ÉCOLE
      {"n2", "ΟΔΟΣ"},      // ΟΔΟΣ
      {"n3", "Straße"},    // Straße
      {"n4", "STRAẞE"},    // STRAẞE
      {"n5", "Kelvin K"},  // the Kelvin sign
  };
  EXPECT_EQ(ids_of("q=école&sort=id", items), (Ids{"n1"}));
  EXPECT_EQ(ids_of("q=ÉcOlE&sort=id", items), (Ids{"n1"}));
  EXPECT_EQ(ids_of("q=οδος&sort=id", items), (Ids{"n2"}));  // οδος, the final sigma
  EXPECT_EQ(ids_of("q=σ&sort=id", items), (Ids{"n2"}));
  EXPECT_EQ(ids_of("q=straß&sort=id", items), (Ids{"n3", "n4"}));  // ẞ folds to ß
  EXPECT_EQ(ids_of("q=strasse&sort=id", items), (Ids{}));          // simple folding: ß is not ss
  EXPECT_EQ(ids_of("q=kelvin k&sort=id", items), (Ids{"n5"}));
}

// --- What is refused ----------------------------------------------------------

TEST(AdminLists, AnUnknownFieldOrAMalformedValueIsRefused) {
  EXPECT_TRUE(refused("sort=nope"));
  EXPECT_TRUE(refused("sort=-"));
  EXPECT_TRUE(refused("sort="));
  EXPECT_TRUE(refused("sort=id,,name"));
  EXPECT_TRUE(refused("filter[nope]=1"));
  EXPECT_TRUE(refused("filter[load]=heavy"));
  EXPECT_TRUE(refused("filter[load]=1.5x"));
  EXPECT_TRUE(refused("filter[seen]=1.5"));  // a time is whole milliseconds
  EXPECT_TRUE(refused("filter[up]=yes"));
  EXPECT_TRUE(refused("filter[state]=asleep"));
  EXPECT_TRUE(refused("filter[state]=up,"));
  EXPECT_TRUE(refused("filter[name][gt]=a"));  // a range only on a number or a time
  EXPECT_TRUE(refused("filter[up][lt]=true"));
  EXPECT_TRUE(refused("filter[seen][near]=5"));
  EXPECT_TRUE(refused("filter[seen][gt]=1,2"));
  EXPECT_TRUE(refused("filter[seen"));
  EXPECT_TRUE(refused("filter[]=1"));
  EXPECT_TRUE(refused("filter[seen]x=1"));
  EXPECT_TRUE(refused("filter=1"));
  EXPECT_TRUE(refused("sort=id&sort=name"));
  EXPECT_TRUE(refused("q=a&q=b"));
  EXPECT_FALSE(refused("filter[name]="));  // the empty name is a value
  EXPECT_FALSE(refused("view=compact"));   // the route's own
}

TEST(AdminLists, ASchemaThatCannotBeServedIsRefusedAtConstruction) {
  using F = ListSpec<Peer>::Field;
  const auto id = [](const Peer& p) { return p.id; };
  const auto as_json = [](const Peer& p) { return json::value(json::string(p.id)); };
  const auto get = [](const Peer& p) -> FieldValue { return p.id; };
  EXPECT_THROW(ListSpec<Peer>({F{{"a"}, get}, F{{"a"}, get}}, id, as_json), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{""}, get}}, id, as_json), std::invalid_argument);
  // A name sort= or filter[...] could not carry.
  for (const auto* name : {"a,b", "a[b", "a]b", "-a"}) EXPECT_THROW(ListSpec<Peer>({F{{name}, get}}, id, as_json), std::invalid_argument) << name;
  EXPECT_NO_THROW(ListSpec<Peer>({F{{"a-b_c.d"}, get}}, id, as_json));
  EXPECT_THROW(ListSpec<Peer>({F{{"e", FieldKind::enumeration}, get}}, id, as_json), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{"e", FieldKind::enumeration, {"x", "x"}}, get}}, id, as_json), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{"n", FieldKind::number, {}, true}, get}}, id, as_json), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{"a"}, get}}, id, as_json, "a,missing"), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{"a"}, nullptr}}, id, as_json), std::invalid_argument);
  EXPECT_THROW(ListSpec<Peer>({F{{"a"}, get}}, nullptr, as_json), std::invalid_argument);
  EXPECT_NO_THROW(ListSpec<Peer>({F{{"a"}, get}, F{{"e", FieldKind::enumeration, {"x", "y"}, true}, get}}, id, as_json, "-e,a"));
}

// --- The page -----------------------------------------------------------------

TEST(AdminLists, WithNoLimitThePageIsTheDefaultAndALimitAboveTheCeilingIsCutToIt) {
  std::vector<Peer> many;
  for (int i = 0; i < 30; ++i) many.push_back({"p" + std::to_string(100 + i), "x"});
  const auto spec = peers_spec("id");
  VectorSource<Peer> source(spec, [many] { return many; });
  const Paging paging{20, 7};
  EXPECT_EQ(page_of(spec, source, "", nullptr, paging)->ids.size(), 7u);
  EXPECT_EQ(page_of(spec, source, "limit=3", nullptr, paging)->ids.size(), 3u);
  EXPECT_EQ(page_of(spec, source, "limit=25", nullptr, paging)->ids.size(), 20u);
  EXPECT_EQ(page_of(spec, source, "limit=99999999999999999999999", nullptr, paging)->ids.size(), 20u);
  EXPECT_EQ(page_of(spec, source, "limit=30", nullptr, Paging{1000, 100})->ids.size(), 30u);
}

TEST(AdminLists, ALimitThatIsNotAWholeNumberFromOneIsRefused) {
  for (const auto* bad : {"limit=0", "limit=-1", "limit=", "limit=abc", "limit=1.5", "limit=+3", "limit= 3", "limit=3&limit=4"})
    EXPECT_TRUE(refused(bad)) << bad;
  EXPECT_FALSE(refused("limit=1"));
  EXPECT_FALSE(refused("limit=007"));
}

TEST(AdminLists, TheLastPageHasNoNext) {
  const auto spec = peers_spec();
  auto items = five();
  VectorSource<Peer> source(spec, [items] { return items; });
  EXPECT_FALSE(page_of(spec, source, "limit=5")->next);
  EXPECT_FALSE(page_of(spec, source, "limit=6")->next);
  EXPECT_TRUE(page_of(spec, source, "limit=4")->next);
}

// Reads every page of `text` from `source`, `between` run after each page.
Ids walk(const ListSpec<Peer>& spec, ListSource<Peer>& source, const std::string& text, std::function<void(size_t page)> between = {}) {
  Ids out;
  std::optional<std::string> cursor;
  for (size_t page = 0; page < 100; ++page) {
    std::string why;
    const auto got = page_of(spec, source, text + (cursor ? "&cursor=" + *cursor : std::string()), &why);
    EXPECT_TRUE(got) << why;
    if (!got) break;
    out.insert(out.end(), got->ids.begin(), got->ids.end());
    if (!got->next) break;
    cursor = got->next;
    if (between) between(page);
  }
  return out;
}

TEST(AdminLists, PagesReadOnFromTheCursorInTheListsOrder) {
  const auto spec = peers_spec();
  auto items = five();
  VectorSource<Peer> source(spec, [items] { return items; });
  EXPECT_EQ(walk(spec, source, "limit=2"), (Ids{"n2", "n1", "n5", "n4", "n3"}));
  EXPECT_EQ(walk(spec, source, "limit=1&sort=-seen"), (Ids{"n5", "n2", "n3", "n1", "n4"}));
  EXPECT_EQ(walk(spec, source, "limit=2&sort=load&filter[up]=true"), (Ids{"n5", "n1", "n3"}));
}

TEST(AdminLists, AnItemAddedOrRemovedBetweenPagesNeitherRepeatsNorDropsAnother) {
  const auto spec = peers_spec("id");
  std::vector<Peer> items;
  for (const auto* id : {"b", "d", "f", "h", "j"}) items.push_back({id, "x"});
  VectorSource<Peer> source(spec, [&items] { return items; });
  // After the first page (b, d): one before the cursor, one after it, and an unread one removed.
  const auto out = walk(spec, source, "limit=2", [&](size_t page) {
    if (page != 0) return;
    items.push_back({"a", "x"});
    items.push_back({"e", "x"});
    items.erase(std::find_if(items.begin(), items.end(), [](const Peer& p) { return p.id == "h"; }));
  });
  EXPECT_EQ(out, (Ids{"b", "d", "e", "f", "j"}));
}

TEST(AdminLists, TheCursorsItemMayItselfBeRemovedAndThePageResumesAfterItsPlace) {
  const auto spec = peers_spec("id");
  std::vector<Peer> items{{"a"}, {"b"}, {"c"}, {"d"}};
  VectorSource<Peer> source(spec, [&items] { return items; });
  const auto out = walk(spec, source, "limit=2", [&](size_t) { items.erase(items.begin() + 1); });
  EXPECT_EQ(out, (Ids{"a", "b", "c", "d"}));
}

TEST(AdminLists, ACursorSentWithAnotherSortOrFilterOrNotMadeHereIsRefused) {
  const auto spec = peers_spec();
  auto items = five();
  VectorSource<Peer> source(spec, [items] { return items; });
  const auto first = page_of(spec, source, "limit=2&sort=seen&filter[up]=true");
  ASSERT_TRUE(first && first->next);
  const auto with = [&](const std::string& rest) { return rest + "&cursor=" + *first->next; };
  EXPECT_FALSE(refused(with("limit=2&sort=seen&filter[up]=true")));
  EXPECT_FALSE(refused(with("filter[up]=true&sort=seen")));  // the same, in another order and with another limit
  EXPECT_TRUE(refused(with("limit=2&sort=-seen&filter[up]=true")));
  EXPECT_TRUE(refused(with("limit=2&sort=seen")));
  EXPECT_TRUE(refused(with("limit=2&sort=seen&filter[up]=false")));
  EXPECT_TRUE(refused(with("limit=2&sort=seen&filter[up]=true&q=a")));
  EXPECT_TRUE(refused("cursor=not-a-cursor"));
  EXPECT_TRUE(refused("cursor=" + *first->next + "&cursor=" + *first->next));
}

TEST(AdminLists, ACursorWhoseKeyDoesNotFitItsSortIsRefused) {
  const auto spec = peers_spec();
  auto items = five();
  VectorSource<Peer> source(spec, [items] { return items; });
  const auto first = page_of(spec, source, "limit=1&sort=seen");
  ASSERT_TRUE(first && first->next);
  const auto bytes = encoding::base64url_decode(*first->next);
  ASSERT_TRUE(bytes);
  const auto made = json::parse(std::string(bytes->begin(), bytes->end()));
  ASSERT_TRUE(made && made->is_object());
  // The same cursor with its key changed: too long, of the wrong kind, and a time that is not whole.
  for (const auto& key : {json::array{100, "n1"}, json::array{"a hundred"}, json::array{1.5}, json::array{}}) {
    auto forged = made->as_object();
    forged["k"] = key;
    EXPECT_TRUE(refused("limit=1&sort=seen&cursor=" + encoding::base64url(json::to_bytes(forged)))) << boost::json::serialize(key);
  }
  // Unchanged, it is taken; with null as the key (an item with no time), too.
  EXPECT_FALSE(refused("limit=1&sort=seen&cursor=" + *first->next));
  auto with_null = made->as_object();
  with_null["k"] = json::array{nullptr};
  EXPECT_FALSE(refused("limit=1&sort=seen&cursor=" + encoding::base64url(json::to_bytes(with_null))));
}

// A store's source: it answers only key-ordered reads from after a key, with the filter pushed down,
// as an index would, and records how much each read asked for.
struct StoreLike final : ListSource<Peer> {
  const ListSpec<Peer>& spec;
  std::vector<Peer> index;  // in id order, as the store keeps it
  std::vector<size_t> asked;
  StoreLike(const ListSpec<Peer>& s, std::vector<Peer> items) : spec(s), index(std::move(items)) {}
  void read(const ListQuery& query, size_t most, asio::any_io_executor executor,
            std::function<void(std::optional<std::vector<Peer>>, std::string)> done) override {
    asked.push_back(most);
    std::vector<Peer> out;
    for (const auto& item : index) {
      if (out.size() == most) break;
      if (spec.passes(query, item) && spec.after(query, item)) out.push_back(item);
    }
    asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out), std::string()); });
  }
};

TEST(AdminLists, AStoresSourceIsAskedOnlyForAPageAndOneMoreNeverTheWholeList) {
  const auto spec = peers_spec("id");
  std::vector<Peer> items;
  for (int i = 0; i < 1000; ++i) items.push_back({"k" + std::to_string(10000 + i), "x", "up", i, 1.0, i % 2 == 0});
  StoreLike source(spec, items);
  const auto out = walk(spec, source, "limit=50&filter[up]=true");
  EXPECT_EQ(out.size(), 500u);
  EXPECT_EQ(source.asked.size(), 10u);
  for (const auto most : source.asked) EXPECT_EQ(most, 51u);
}

struct Failing final : ListSource<Peer> {
  void read(const ListQuery&, size_t, asio::any_io_executor executor, std::function<void(std::optional<std::vector<Peer>>, std::string)> done) override {
    asio::post(executor, [done = std::move(done)] { done(std::nullopt, "the store is down"); });
  }
};

TEST(AdminLists, ASourceThatCannotReadGivesNoPageAndItsWhy) {
  const auto spec = peers_spec();
  Failing source;
  asio::io_context io;
  std::optional<std::string> why;
  read_page(spec, source, *list_query(spec.schema(), {}, Paging{}), io.get_executor(), [&](std::optional<json::object> page, std::string reason) {
    EXPECT_FALSE(page);
    why = std::move(reason);
  });
  io.run();
  EXPECT_EQ(why, "the store is down");
}

}  // namespace
}  // namespace dannan::admin
