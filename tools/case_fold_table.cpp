//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// case_fold_table <CaseFolding.txt> <out>: the simple case folding table, the build's own step. Reads
// Unicode's CaseFolding.txt (third_party/unicode) and writes one `{from, to},` row for each mapping of status
// C or S, ascending by `from`, for dannan/encoding/case_fold.cpp to include. Status F (a full folding, to
// several code points) and T (Turkic) are left out: the table is simple folding. A line it cannot read
// fails the build rather than leaving a mapping out.

#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

namespace {

std::string trim(const std::string& text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string::npos) return "";
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

bool code_point(const std::string& field, uint32_t& out) {
  if (field.empty() || field.size() > 6 || field.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) return false;
  out = static_cast<uint32_t>(std::stoul(field, nullptr, 16));
  return out <= 0x10FFFF && !(out >= 0xD800 && out <= 0xDFFF);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: case_fold_table <CaseFolding.txt> <out>\n";
    return 2;
  }
  std::ifstream in(argv[1]);
  if (!in) {
    std::cerr << "case_fold_table: cannot read " << argv[1] << "\n";
    return 1;
  }
  std::string version;
  std::map<uint32_t, uint32_t> folds;
  std::string line;
  for (size_t number = 1; std::getline(in, line); ++number) {
    if (number == 1 && line.rfind("# CaseFolding-", 0) == 0) version = trim(line.substr(2));
    const auto data = trim(line.substr(0, line.find('#')));
    if (data.empty()) continue;
    // <code>; <status>; <mapping>; # <name>
    std::stringstream fields(data);
    std::string code, status, mapping;
    std::getline(fields, code, ';');
    std::getline(fields, status, ';');
    std::getline(fields, mapping, ';');
    code = trim(code);
    status = trim(status);
    mapping = trim(mapping);
    if (status == "F" || status == "T") continue;
    uint32_t from = 0, to = 0;
    if ((status != "C" && status != "S") || !code_point(code, from) || !code_point(mapping, to) || !folds.emplace(from, to).second) {
      std::cerr << "case_fold_table: " << argv[1] << ":" << number << " is not a simple folding read once: " << line << "\n";
      return 1;
    }
  }
  if (version.empty() || folds.empty()) {
    std::cerr << "case_fold_table: " << argv[1] << " is not a CaseFolding.txt\n";
    return 1;
  }
  std::ofstream out(argv[2]);
  out << "// Made by tools/case_fold_table.cpp from " << version << ": " << folds.size() << " simple foldings (C and S). Not edited.\n";
  out << std::hex;
  for (const auto& [from, to] : folds) out << "{0x" << from << ", 0x" << to << "},\n";
  out.close();
  if (!out) {
    std::cerr << "case_fold_table: cannot write " << argv[2] << "\n";
    return 1;
  }
  return 0;
}
