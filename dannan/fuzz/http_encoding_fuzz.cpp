//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// An Accept-Encoding field, as any client may send it. Nothing throws, and what is chosen is one of the codings offered.

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/http/compression.h"

namespace dannan::fuzz {
namespace {

void judge(std::span<const uint8_t> data) {
  if (data.size() > 4096) return;
  const std::vector<std::string> offered = {"br", "gzip"};
  const auto chosen = http::choose_encoding(std::string(data.begin(), data.end()), offered);
  if (chosen && std::find(offered.begin(), offered.end(), *chosen) == offered.end()) throw std::logic_error("a coding that was not offered");
}

const Registration http_encoding("http_encoding", judge, [] {
  std::vector<std::vector<uint8_t>> out;
  for (const std::string seed : {"gzip, deflate, br", "gzip;q=1.0, identity; q=0.5, *;q=0", "x-gzip;q=0.001,,*", "br;q=0, *;q=0.5", "identity"})
    out.emplace_back(seed.begin(), seed.end());
  return out;
});

}  // namespace
}  // namespace dannan::fuzz
