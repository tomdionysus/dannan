//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/operator_files.h"

#include <charconv>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dannan/identity/durable_file.h"

namespace dannan::cluster {

namespace {

std::filesystem::path key_file(const std::filesystem::path& state) { return state / "cluster" / "operator-key"; }
std::filesystem::path port_file(const std::filesystem::path& state) { return state / "cluster" / "operator-port"; }

}  // namespace

OperatorKey operator_key(storage::FileSystem& files, const std::filesystem::path& state, const crypto::Suite& suite, bool make) {
  const auto file = key_file(state);
  if (make) {
    if (const auto held = files.stat(file); !held.ok()) {
      if (held.error().kind != storage::ErrorClass::absent) throw storage::StorageError(held.error());
      const identity::Secret made = suite.identity.generate();
      const auto bytes = made.reveal();
      identity::durable_create_file(file, {reinterpret_cast<const char*>(bytes.data()), bytes.size()}, files);
    }
  }
  auto key = std::make_shared<const identity::Secret>(identity::Secret(storage::read_whole(files, file).or_throw()));
  OperatorKey out;
  out.public_key = suite.identity.public_key(*key);
  out.sign = [key = std::move(key), &signer = suite.identity](std::span<const uint8_t> message) { return signer.sign(*key, message); };
  return out;
}

OperatorKey read_operator_key(storage::FileSystem& files, const std::filesystem::path& state, const std::optional<identity::KeySource>& source,
                              const crypto::Suite& suite) {
  if (!identity::KeyCustody::exists(files, state)) return operator_key(files, state, suite, false);
  if (!source) throw std::runtime_error("the node's key in " + state.string() + " is under key custody: name its credential or passphrase");
  auto custody = std::make_shared<const identity::KeyCustody>(identity::KeyCustody::open(files, state, *source, suite));
  OperatorKey out;
  out.public_key = custody->public_key();
  out.sign = [custody = std::move(custody)](std::span<const uint8_t> message) { return custody->sign(message); };
  return out;
}

void write_operator_port(storage::FileSystem& files, const std::filesystem::path& state, uint16_t port) {
  identity::durable_replace_file(port_file(state), std::to_string(port) + "\n", files);
}

std::string read_operator_url(storage::FileSystem& files, const std::filesystem::path& state) {
  const auto file = port_file(state);
  const auto held = storage::read_whole(files, file);
  if (!held.ok()) {
    if (held.error().kind == storage::ErrorClass::absent)
      throw std::runtime_error("no node has started in " + state.string() + ": there is no " + file.string());
    throw storage::StorageError(held.error());
  }
  const std::string text(held.value().begin(), held.value().end());
  uint16_t port = 0;
  const auto [after, error] = std::from_chars(text.data(), text.data() + text.size(), port);
  if (error != std::errc() || port == 0 || std::string_view(after, text.data() + text.size()) != "\n")
    throw std::runtime_error(file.string() + " does not hold a port");
  return "http://127.0.0.1:" + std::to_string(port);
}

}  // namespace dannan::cluster
