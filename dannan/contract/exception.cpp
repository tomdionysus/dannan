//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/contract/exception.h"

#include <cxxabi.h>

#include <cstdlib>
#include <exception>
#include <memory>
#include <typeinfo>

namespace dannan::contract {

std::string describe_current_exception() noexcept {
  try {
    std::string line = "unknown";
    if (const std::type_info* type = abi::__cxa_current_exception_type()) {
      int status = 0;
      std::unique_ptr<char, void (*)(void*)> named(abi::__cxa_demangle(type->name(), nullptr, nullptr, &status), std::free);
      line = status == 0 && named ? std::string(named.get()) : std::string(type->name());
    }
    try {
      throw;
    } catch (const std::exception& error) {
      line += std::string(": ") + error.what();
    } catch (...) {
    }
    return line;
  } catch (...) {
    return "unknown";
  }
}

}  // namespace dannan::contract
