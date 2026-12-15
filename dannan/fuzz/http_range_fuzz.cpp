//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A Range field, as any client may send it. Nothing throws; what is given back is inside the representation, no two ranges overlap or
// touch, and there are no more than asked for. The first byte picks the representation's length, the second the most
// ranges, and the rest is the field's value.

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/http/range.h"

namespace dannan::fuzz {
namespace {

void judge(std::span<const uint8_t> data) {
  if (data.size() < 2 || data.size() > 4096) return;
  const uint64_t lengths[] = {0, 1, 100, 10000, std::numeric_limits<uint64_t>::max()};
  const auto length = lengths[data[0] % 5];
  const size_t most = data[1] % 65;
  auto ranges = http::parse_ranges(std::string(data.begin() + 2, data.end()), length, most);
  if (!ranges) return;
  if (ranges->size() > most) throw std::logic_error("more ranges than the bound");
  std::sort(ranges->begin(), ranges->end(), [](const http::ByteRange& a, const http::ByteRange& b) { return a.offset < b.offset; });
  // The first place the next range may begin; none once the last has reached the end.
  uint64_t next = 0;
  for (const auto& range : *ranges) {
    if (range.length == 0) throw std::logic_error("a range of nothing");
    if (range.offset >= length || range.length > length - range.offset) throw std::logic_error("a range outside the representation");
    if (range.offset < next) throw std::logic_error("two ranges overlap or touch");
    next = range.offset + range.length;
    if (next < length) ++next;
  }
}

const Registration http_range("http_range", judge, [] {
  std::vector<std::vector<uint8_t>> out;
  for (const std::string seed :
       {"0@bytes=0-499, 400-999,-500", "0@bytes=9500-,0-0", "2@bytes=-5", "1@bytes=0-,18446744073709551614-18446744073709551615", "4@items=1-2"})
    out.emplace_back(seed.begin(), seed.end());
  return out;
});

}  // namespace
}  // namespace dannan::fuzz
