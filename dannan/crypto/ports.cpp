//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/crypto/ports.h"

namespace dannan::crypto {
namespace {

std::string text_of(const PasswordCost& cost) {
  return "(m=" + std::to_string(cost.memory_kib) + " KiB, t=" + std::to_string(cost.iterations) + ", p=" + std::to_string(cost.lanes) + ")";
}

}  // namespace

std::string PasswordCheck::reason() const {
  switch (verdict) {
    case PasswordVerdict::matches:
      return {};
    case PasswordVerdict::differs:
      return "the password does not match";
    case PasswordVerdict::unreadable:
      return "the stored password is not one this algorithm reads";
    case PasswordVerdict::past_limits:
      return "the stored password's costs " + text_of(stored) + " are past the limits " + text_of(limits);
    case PasswordVerdict::failed:
      break;
  }
  return "the password could not be checked";
}

}  // namespace dannan::crypto
