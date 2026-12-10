//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <map>
#include <optional>
#include <string>

#include "dannan/config/environment.h"

namespace dannan::test {

// An environment holding the variables given and no others; a test changes `values` between
// reads, never while another thread reads.
class GivenEnvironment final : public config::Environment {
 public:
  explicit GivenEnvironment(std::map<std::string, std::string> given = {}) : values(std::move(given)) {}
  std::optional<std::string> get(const std::string& name) const override {
    const auto found = values.find(name);
    return found == values.end() ? std::nullopt : std::optional(found->second);
  }
  std::map<std::string, std::string> values;
};

}  // namespace dannan::test
