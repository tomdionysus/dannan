//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/contract/names.h"

#include <utility>

namespace dannan::contract {

std::string number_text(uint64_t number) {
  if (number < first_named_number) return std::to_string(number);
  std::string out(16, '0');
  for (size_t i = out.size(); i-- > 0; number >>= 4) out[i] = "0123456789abcdef"[number & 0xf];
  return out;
}

NameTable::NameTable(Number number) : _number(std::move(number)) {
  if (!_number) throw std::invalid_argument("NameTable: a numbering is required");
}

uint64_t NameTable::add(const std::string& name) {
  // Asked first, so a numbering of a test's own refuses what the real one does.
  (void)name_number(name);
  const auto number = _number(name);
  if (number < first_named_number)
    throw std::invalid_argument("the name \"" + name + "\" has the number " + std::to_string(number) + ", which is Dannan's: choose another name");
  const auto [held, added] = _names.emplace(number, name);
  if (!added && held->second != name)
    throw std::invalid_argument("the names \"" + held->second + "\" and \"" + name + "\" have one number, " + number_text(number) +
                                ": choose another for one of them");
  return number;
}

const std::string* NameTable::find(uint64_t number) const noexcept {
  const auto found = _names.find(number);
  return found == _names.end() ? nullptr : &found->second;
}

}  // namespace dannan::contract
