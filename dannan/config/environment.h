//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The environment's port: where a root's variables are read.

#include <optional>
#include <string>

#include "dannan/export.h"

namespace dannan::config {

/// The process environment, from outside, so whatever reads a variable is tested without setting
/// one on the test process. The root makes one and passes it to each thing that reads a variable.
class DANNAN_API Environment {
 public:
  virtual ~Environment() = default;
  /// A variable's value: nothing when unset; set but empty is an empty string.
  virtual std::optional<std::string> get(const std::string& name) const = 0;
};

/// The process's own variables: the real adapter, the root's to make.
class DANNAN_API ProcessEnvironment final : public Environment {
 public:
  std::optional<std::string> get(const std::string& name) const override;
};

}  // namespace dannan::config
