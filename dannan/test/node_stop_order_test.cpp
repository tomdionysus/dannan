//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Node's stop order is a table (dannan/node_stop_order.h), and this is its check (TODO/node-stop-order.md, amendment 2):
// every data member of Node has a row with its step, and no row outlives its member. A member added without one fails
// here, as the third case shows on node.h's own text.

#include "dannan/node_stop_order.h"

#include <gtest/gtest.h>

#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace dannan {
namespace {

std::string node_header() {
  std::ifstream in(std::string(DANNAN_SOURCE_DIR) + "/node.h");
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

// The data members of class Node in `text`: a line at the class's own indent whose first `_name` follows a type and
// comes before any `(`, then `;`, `=` or `{`, perhaps after a thread-safety annotation. A method's body names members
// only after its `(`, and the nested structs' fields are indented further and have no `_`.
std::vector<std::string> members_of(const std::string& text) {
  const std::regex member(R"(^  [^ /(][^(]*?[ *&](_[a-z0-9_]+)\s*(?:DANNAN_\w+\([^)]*\)\s*)?[;={])");
  std::vector<std::string> out;
  std::istringstream lines(text);
  std::string line;
  bool inside = false;
  while (std::getline(lines, line)) {
    if (!inside) {
      inside = line.rfind("class DANNAN_API Node final", 0) == 0;
      continue;
    }
    if (line == "};") break;
    std::smatch found;
    if (std::regex_search(line, found, member)) out.push_back(found[1]);
  }
  return out;
}

std::vector<std::string> without_a_row(const std::vector<std::string>& members) {
  std::set<std::string> rowed;
  for (const auto& row : stop_order::rows) rowed.emplace(row.member);
  std::vector<std::string> out;
  for (const auto& name : members)
    if (!rowed.contains(name)) out.push_back(name);
  return out;
}

TEST(NodeStopOrder, EveryMemberOfNodeHasARow) {
  const auto members = members_of(node_header());
  ASSERT_GT(members.size(), 100u) << "node.h was not read, or its class was not found";
  EXPECT_EQ(without_a_row(members), std::vector<std::string>{}) << "a member of Node with no row in dannan/node_stop_order.h: give it its step";
}

TEST(NodeStopOrder, EveryRowNamesAMemberOnceInDeclarationOrderWithAKnownStep) {
  const auto members = members_of(node_header());
  std::vector<std::string> rowed;
  for (const auto& row : stop_order::rows) {
    rowed.emplace_back(row.member);
    EXPECT_TRUE(row.step >= stop_order::handed && row.step <= 10) << row.member << ": step " << row.step;
    EXPECT_FALSE(row.why.empty()) << row.member << " gives no reason";
    if (row.step == stop_order::handed) {
      EXPECT_TRUE(row.owed.empty()) << row.member << ": Node owes nothing to what it is handed";
    }
  }
  EXPECT_EQ(rowed, members) << "a row whose member has gone, one listed twice, or the rows out of node.h's order";
}

// The check's red, kept: node.h's own text with a member added and no row for it.
TEST(NodeStopOrder, AMemberAddedWithoutARowIsNamed) {
  auto text = node_header();
  const auto end = text.find("\n};", text.find("class DANNAN_API Node final"));
  ASSERT_NE(end, std::string::npos);
  text.insert(end, "\n  std::unique_ptr<placement::Driver> _added_driver;\n  std::atomic<bool> _added_flag{false};");
  EXPECT_EQ(without_a_row(members_of(text)), (std::vector<std::string>{"_added_driver", "_added_flag"}));
}

}  // namespace
}  // namespace dannan
