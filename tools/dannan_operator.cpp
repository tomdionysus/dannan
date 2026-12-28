//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-operator: the acts an operator runs on a running node, a node that waits to be founded included. Run on the node's
// own machine: the node answers on the loopback address alone, and the operator is whoever can read the node's key.
//
//   dannan-operator found-here --state DIR [KEY] [--wait SECONDS]
//       makes the node a cluster of one; prints {"result":...,"founding":...}. A node founded already is an answer, not a
//       failure
//   dannan-operator acts --state DIR [KEY] [--wait SECONDS]
//       prints every act the node will run, the hosts' own among them, one JSON object to a line
//   dannan-operator run --state DIR --system NAME --act NAME [--request TEXT | --request-file FILE] [KEY] [--wait SECONDS]
//       runs a host's act and prints its answer's bytes as they are
//
// KEY, for a node with key custody: --credential NAME [--credentials-dir DIR], or --passphrase-env VAR.
//
// Exits 0 when it was done, 1 when it was refused or could not be asked, so nothing was done, 2 for a command it cannot read,
// and 3 when the act was sent and how it ended is not known: ask again, or look at the node.

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/json.hpp>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

#include "dannan/cluster/operator_caller.h"
#include "dannan/cluster/operator_files.h"
#include "dannan/config/environment.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/dns/resolver.h"
#include "dannan/http/client.h"
#include "dannan/identity/key_custody.h"
#include "dannan/storage/file_system.h"

namespace {

using namespace dannan;
using Options = std::map<std::string, std::string>;

constexpr int done = 0;
constexpr int nothing_done = 1;
constexpr int unreadable = 2;
constexpr int not_known = 3;

const char* const usage =
    "usage: dannan-operator found-here --state DIR [KEY] [--wait SECONDS]\n"
    "       dannan-operator join --state DIR --address HOST:PORT [KEY] [--wait SECONDS]\n"
    "       dannan-operator acts --state DIR [KEY] [--wait SECONDS]\n"
    "       dannan-operator run --state DIR --system NAME --act NAME [--request TEXT | --request-file FILE] [KEY] [--wait SECONDS]\n"
    "KEY, for a node with key custody: --credential NAME [--credentials-dir DIR] | --passphrase-env VAR\n";

Options parse(int argc, char** argv, const std::set<std::string>& known) {
  Options out;
  for (int i = 2; i < argc; ++i) {
    const std::string option = argv[i];
    if (!option.starts_with("--") || i + 1 >= argc) throw std::invalid_argument("expected --option value, at " + option);
    const auto name = option.substr(2);
    if (!known.contains(name)) throw std::invalid_argument("unknown option " + option);
    if (!out.emplace(name, argv[++i]).second) throw std::invalid_argument(option + " is given twice");
  }
  return out;
}

std::optional<std::string> given(const Options& options, const std::string& name) {
  const auto found = options.find(name);
  return found == options.end() ? std::nullopt : std::optional(found->second);
}

std::string need(const Options& options, const std::string& name) {
  const auto value = given(options, name);
  if (!value || value->empty()) throw std::invalid_argument("--" + name + " is required");
  return *value;
}

std::chrono::milliseconds wait_of(const Options& options) {
  const auto text = given(options, "wait");
  if (!text) return std::chrono::seconds(30);
  uint32_t seconds = 0;
  const auto [after, error] = std::from_chars(text->data(), text->data() + text->size(), seconds);
  if (error != std::errc() || after != text->data() + text->size() || seconds == 0)
    throw std::invalid_argument("--wait is a whole number of seconds, 1 or more");
  return std::chrono::seconds(seconds);
}

std::optional<identity::KeySource> source_of(const Options& options, const config::Environment& environment) {
  const auto credential = given(options, "credential");
  const auto directory = given(options, "credentials-dir");
  if (options.contains("passphrase-env")) {
    if (credential || directory) throw std::invalid_argument("--passphrase-env goes without --credential");
    return identity::KeySource::passphrase_variable(environment, need(options, "passphrase-env"));
  }
  if (!credential && !directory) return std::nullopt;
  if (directory) return identity::KeySource::systemd_credential(need(options, "credential"), std::filesystem::path(*directory));
  return identity::KeySource::systemd_credential(need(options, "credential"), environment);
}

// Said on standard error, with the exit status it means.
int failed(contract::Fault fault, const std::string& message) {
  std::cerr << "dannan-operator: " << contract::fault_name(fault) << (message.empty() ? "" : ": ") << message << "\n";
  if (fault != contract::Fault::timed_out) return nothing_done;
  std::cerr << "dannan-operator: how it ended is not known; ask again, or look at the node\n";
  return not_known;
}

int say(const contract::Outcome<cluster::Found>& came) {
  for (const auto& warning : came.value.warnings) std::cerr << "dannan-operator: " << warning << "\n";
  if (!came.ok()) return failed(came.fault, came.message);
  const bool already = came.value.result == cluster::FoundResult::already_founded;
  std::cout << boost::json::object{{"result", already ? "already_founded" : "founded"}, {"founding", came.value.founding.id}} << "\n";
  return done;
}

int say(const contract::Outcome<std::vector<cluster::ListedAct>>& came) {
  if (!came.ok()) return failed(came.fault, came.message);
  for (const auto& act : came.value) std::cout << boost::json::object{{"system", act.system}, {"act", act.name}, {"about", act.about}} << "\n";
  return done;
}

int say(const contract::Outcome<cluster::Bytes>& came) {
  if (!came.ok()) return failed(came.fault, came.message);
  std::cout.write(reinterpret_cast<const char*>(came.value.data()), static_cast<std::streamsize>(came.value.size()));
  return done;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << usage;
    return unreadable;
  }
  const std::string command = argv[1];
  const config::ProcessEnvironment environment;
  storage::PosixFileSystem files;
  std::filesystem::path state;
  std::optional<identity::KeySource> source;
  std::chrono::milliseconds wait{};
  std::string system;
  std::string act;
  std::string request;
  std::string address;
  std::optional<std::string> request_file;
  try {
    std::set<std::string> known = {"state", "credential", "credentials-dir", "passphrase-env", "wait"};
    if (command == "run") {
      known.insert({"system", "act", "request", "request-file"});
    } else if (command == "join") {
      known.insert("address");
    } else if (command != "found-here" && command != "acts") {
      throw std::invalid_argument("unknown command " + command);
    }
    const Options options = parse(argc, argv, known);
    state = need(options, "state");
    source = source_of(options, environment);
    wait = wait_of(options);
    if (command == "join") address = need(options, "address");
    if (command == "run") {
      system = need(options, "system");
      act = need(options, "act");
      request = given(options, "request").value_or("");
      request_file = given(options, "request-file");
      if (request_file && options.contains("request")) throw std::invalid_argument("--request goes without --request-file");
    }
  } catch (const std::exception& error) {
    std::cerr << "dannan-operator: " << error.what() << "\n" << usage;
    return unreadable;
  }

  bool sent = false;
  try {
    const crypto::openssl::StandardSuite crypto;
    const contract::SteadyTimeSource time;
    crypto::openssl::SystemEntropy entropy;
    cluster::Bytes asked(request.begin(), request.end());
    if (request_file) asked = storage::read_whole(files, *request_file).or_throw();
    cluster::OperatorKey key = cluster::read_operator_key(files, state, source, crypto.suite());

    boost::asio::io_context io;
    // The address is a number, so nothing is looked up: no server is read for, and the one named is never asked.
    dns::ResolverOptions names;
    names.servers = {{boost::asio::ip::address_v4::loopback(), 53}};
    names.resolv_conf.clear();
    names.time = &time;
    names.entropy = &entropy;
    names.files = &files;
    dns::Resolver resolver(io.get_executor(), names);
    http::Client client(io.get_executor(), resolver, &time, http::ClientOptions{});
    cluster::OperatorCaller caller({.http = &client,
                                    .time = &time,
                                    .verifier = &crypto.suite().verifier,
                                    .url = cluster::read_operator_url(files, state),
                                    .public_key = std::move(key.public_key),
                                    .sign = std::move(key.sign)});
    std::optional<int> status;
    const auto answered = [&](const auto& came) {
      status = say(came);
      io.stop();
    };
    sent = true;
    if (command == "found-here") caller.found_here(wait, io.get_executor(), answered);
    if (command == "join") caller.join(address, false, wait, io.get_executor(), answered);
    if (command == "acts") caller.list(wait, io.get_executor(), answered);
    if (command == "run") caller.run_host_act(system, act, std::move(asked), wait, io.get_executor(), answered);
    io.run();
    if (!std::cout.flush()) throw std::runtime_error("the answer could not be written to standard output");
    return status.value_or(not_known);
  } catch (const std::exception& error) {
    std::cerr << "dannan-operator: " << error.what() << "\n";
    return sent ? not_known : nothing_done;
  }
}
