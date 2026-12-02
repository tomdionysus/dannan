//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A DNS reply, as any server on the path may send it: names, compression pointers (bounded and
// never looping) and every record type the client reads. The decoder may throw only
// dns::WireError.

#include "dannan/dns/wire.h"
#include "dannan/fuzz/fuzz.h"

namespace dannan::fuzz {
namespace {

const Registration dns(
    "dns_reply",
    [](std::span<const uint8_t> data) {
      try {
        (void)dns::decode_message(data);
      } catch (const dns::WireError&) {
      }
    },
    [] {
      auto query = dns::encode_query(0x4242, "www.example.org", dns::Type::a);
      // The query as a reply with one compressed A record.
      auto reply = query;
      reply[2] = 0x81;
      reply[3] = 0x80;
      reply[7] = 1;
      reply.insert(reply.end(), {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 0, 2, 1});
      return std::vector<std::vector<uint8_t>>{query, reply};
    });

}  // namespace
}  // namespace dannan::fuzz
