//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The operator's route in a node's state directory: the key that shows who the operator is, and where the node answers.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>

#include "dannan/cluster/founding.h"
#include "dannan/crypto/suite.h"
#include "dannan/export.h"
#include "dannan/identity/key_custody.h"
#include "dannan/storage/file_system.h"

namespace dannan::cluster {

/// The node's key as the operator's route uses it. Thread-safe.
struct DANNAN_API OperatorKey {
  Bytes public_key;
  std::function<Bytes(std::span<const uint8_t>)> sign;
};

/// The key of a node without custody, `cluster/operator-key` (mode 0600), which only the operator's route uses. `make`: made
/// where there is none, as the node does at its start; without it, an absent key is an error. `suite` outlives the key.
/// Waits on the state device. @throws std::runtime_error naming the file.
DANNAN_API OperatorKey operator_key(storage::FileSystem& files, const std::filesystem::path& state, const crypto::Suite& suite, bool make);

/// What an operator's command signs with, read beside the running node, whose lock it does not take: the custody's key where
/// `state` holds custody, opened by `source`, and else operator_key(). `suite` outlives the key. Waits on the state device
/// (and the password hash). @throws std::runtime_error in the operator's terms.
DANNAN_API OperatorKey read_operator_key(storage::FileSystem& files, const std::filesystem::path& state, const std::optional<identity::KeySource>& source,
                                         const crypto::Suite& suite);

/// Writes down where the node answers (`cluster/operator-port`). Waits on the state device. @throws std::runtime_error.
DANNAN_API void write_operator_port(storage::FileSystem& files, const std::filesystem::path& state, uint16_t port);

/// Where the node of `state` last said it answers, "http://127.0.0.1:<port>" (OperatorCaller::Ports::url). A stopped node's
/// file stays: whoever answers there still has to prove that it holds the node's key. Waits on the state device.
/// @throws std::runtime_error where no node has written it, or it is not a port.
DANNAN_API std::string read_operator_url(storage::FileSystem& files, const std::filesystem::path& state);

}  // namespace dannan::cluster
