//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/served_spaces.h"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <utility>
#include <vector>

#include "dannan/identity/durable_file.h"

namespace dannan::identity {

namespace {

constexpr std::string_view header = "dannan-served-spaces 1";
constexpr std::string_view sequence_tag = "sequence ";
constexpr std::string_view restored_line = "restored";
constexpr std::string_view space_tag = "space ";

bool keepable(std::string_view space) { return !space.empty() && space.find_first_of(std::string_view("\n\r\0", 3)) == std::string_view::npos; }

}  // namespace

bool ServedSpaces::names(std::string_view space) const { return spaces.find(std::string(space)) != spaces.end(); }

ServedSpaces ServedSpaces::with(std::string space) const {
  if (!keepable(space)) throw std::invalid_argument("a space name must be non-empty, without a line end or a NUL");
  if (names(space)) return *this;
  auto next = *this;
  next.spaces.insert(std::move(space));
  ++next.sequence;
  return next;
}

ServedSpaces ServedSpaces::adopting(uint64_t agreed, const std::set<std::string>& recovered) const {
  auto next = *this;
  next.sequence = std::max(sequence, agreed);
  std::erase_if(next.spaces, [&](const std::string& space) { return !recovered.contains(space); });
  next.restored = true;
  return next;
}

std::optional<ServedSpaces> load_served_spaces(const std::filesystem::path& state, storage::FileSystem& fs) {
  const auto file = state / "served-spaces";
  auto held = storage::read_whole(fs, file);
  if (!held) {
    if (held.error().kind == storage::ErrorClass::absent) return std::nullopt;
    throw std::runtime_error("cannot read the served-spaces record: " + storage::describe(held.error()));
  }
  const std::string text(held.value().begin(), held.value().end());
  const auto refuse = [&file](const std::string& why) { return std::runtime_error("the served-spaces record " + file.string() + " " + why); };
  // Every line ends with a line end, the last included: a record cut short is refused, never read as a smaller one.
  if (text.empty() || text.back() != '\n') throw refuse("is cut short");
  std::vector<std::string_view> lines;
  for (size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    lines.emplace_back(text.data() + at, end - at);
    at = end + 1;
  }
  if (lines.size() < 2 || lines[0] != header) throw refuse("is not a record");
  if (!lines[1].starts_with(sequence_tag)) throw refuse("has no sequence");
  ServedSpaces record;
  const auto digits = lines[1].substr(sequence_tag.size());
  const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), record.sequence);
  if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size()) throw refuse("has a bad sequence");
  record.restored = lines.size() > 2 && lines[2] == restored_line;
  for (size_t i = record.restored ? 3 : 2; i < lines.size(); ++i) {
    if (!lines[i].starts_with(space_tag)) throw refuse("has a line that is not a space");
    const auto space = lines[i].substr(space_tag.size());
    if (!keepable(space)) throw refuse("names an empty space");
    if (!record.spaces.emplace(space).second) throw refuse("names a space twice");
  }
  // Each space named raised the sequence: fewer is not a record this node wrote.
  if (record.spaces.size() > record.sequence) throw refuse("names more spaces than its sequence");
  return record;
}

void store_served_spaces(const std::filesystem::path& state, const ServedSpaces& record, storage::FileSystem& fs) {
  std::string text(header);
  text += '\n';
  text += sequence_tag;
  text += std::to_string(record.sequence);
  text += '\n';
  if (record.restored) {
    text += restored_line;
    text += '\n';
  }
  for (const auto& space : record.spaces) {
    if (!keepable(space)) throw std::invalid_argument("a space name must be non-empty, without a line end or a NUL");
    text += space_tag;
    text += space;
    text += '\n';
  }
  durable_replace_file(state / "served-spaces", text, fs);
}

}  // namespace dannan::identity
