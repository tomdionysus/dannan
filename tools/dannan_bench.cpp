//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// dannan-bench: moves a large payload on the DATA lane while timing CONTROL round
// trips, and prints what it saw as one JSON line, so a number exists to compare. It
// asserts nothing and is not in the gate: a figure from one machine says little about
// another, and a timing verdict in a test is forbidden.
//
// Alone it runs two nodes in this process, over loopback. With --bootstrap and
// --peer-name it joins a cluster of dannan-node and measures against that peer's echo.
// Its nodes' state goes in a directory under the current one, and is removed.
//
//   dannan-bench [--megabytes N] [--frame BYTES] [--rounds N]
//                [--bootstrap HOST:PORT --peer-name NAME --key FILE --advertise HOST [--port N]]
//
// Small messages (P5): `calls` offers calls at a fixed rate, open loop, each carrying a
// batch of envelopes, and reports what came back: calls and messages a second, the
// latency's p50, p99 and p99.9, and every refusal by its reason (the call path's
// ceiling is where calls are refused at max_pending_replies). `serve` is the far end on
// another machine: a node with the echoes, its io threads as given.
//
//   dannan-bench calls --rate CALLS_PER_S --batch N --size BYTES --seconds N
//                [--lane control|data] [--io-threads N] [--bootstrap ... as above]
//   dannan-bench serve --key FILE --advertise HOST [--port N] [--name NAME] [--io-threads N]
//
// What guarding by a prefix costs (0.16.0): `names` writes N names of G groups to one node's registers, in
// a memory store, and times the pass a system makes once at its start (Registers::misplaced()) and then one read_prefix()
// of a group. A group's names are all in one slot. A store on disk adds its own reads.
//
//   dannan-bench names --names N --groups G

#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <vector>

#include "dannan/agree/agreement.h"
#include "dannan/agree/memory_store.h"
#include "dannan/agree/registers.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/node_identity.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/supervise/run_io.h"

namespace {

using namespace dannan;
using namespace std::chrono_literals;
namespace asio = boost::asio;
using Clock = std::chrono::steady_clock;

// dannan-node's echoes, so a bed's nodes answer without anything added.
constexpr net::MessageType echo_control = net::message_type("tools/echo_control");
constexpr net::MessageType echo_data = net::message_type("tools/echo_data");
constexpr auto deadline = 600s;
// Cleared by SIGTERM or SIGINT in `serve`.
volatile std::sig_atomic_t serving = 1;

uint64_t peak_rss_bytes() {
  rusage usage{};
  ::getrusage(RUSAGE_SELF, &usage);
#if defined(__APPLE__)
  return static_cast<uint64_t>(usage.ru_maxrss);
#else
  return static_cast<uint64_t>(usage.ru_maxrss) * 1024;
#endif
}

// The resident set now, after handing freed memory back where the allocator can; 0 where it cannot be read (macOS).
uint64_t rss_bytes() {
#if defined(__GLIBC__)
  ::malloc_trim(0);
#endif
  std::ifstream statm("/proc/self/statm");
  uint64_t size = 0;
  uint64_t resident = 0;
  if (!(statm >> size >> resident)) return 0;
  return resident * static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
}

// The heap's bytes in use, freed blocks not counted however the allocator keeps them; 0 where it cannot be read.
uint64_t heap_bytes() {
#if defined(__GLIBC__)
  return static_cast<uint64_t>(::mallinfo2().uordblks);
#else
  return 0;
#endif
}

struct Percentiles {
  double p50 = 0;
  double p99 = 0;
  double max = 0;
  size_t samples = 0;
};

Percentiles of(std::vector<double> values) {
  Percentiles out;
  out.samples = values.size();
  if (values.empty()) return out;
  std::sort(values.begin(), values.end());
  out.p50 = values[values.size() / 2];
  out.p99 = values[std::min(values.size() - 1, values.size() * 99 / 100)];
  out.max = values.back();
  return out;
}

double ping_ms(Context& context, const membership::NodeRecord& peer) {
  const auto started = Clock::now();
  const auto outcome = context.routes().call_and_wait(peer, echo_control, {}, sched::FrameType::control, deadline);
  if (!outcome.reply) throw std::runtime_error("a ping failed: " + outcome.failure);
  return std::chrono::duration<double, std::milli>(Clock::now() - started).count();
}

void registered(Node& node) {
  const net::RequestHandler answer = [](const membership::NodeRecord&, sched::FrameType, const net::Message& request) {
    return net::Handled::processed({net::message::ok, request.payload, {}});
  };
  node.context().routes().add({"tools/echo_control", net::Lanes::control, net::Frames::any, false}, answer);
  node.context().routes().add({"tools/echo_data", net::Lanes::data, net::Frames::not_control, false}, answer);
}

// What the run measured, against `peer`.
void measure(Context& context, const membership::NodeRecord& peer, uint64_t megabytes, int rounds, size_t frame, const std::string& mode) {
  std::vector<double> idle;
  for (int i = 0; i < 200; ++i) idle.push_back(ping_ms(context, peer));
  const net::Bytes payload(static_cast<size_t>(megabytes) * 1024 * 1024, 0x5a);
  std::atomic_bool moving{true};
  std::vector<double> loaded;
  std::thread pinger([&] {
    while (moving) {
      loaded.push_back(ping_ms(context, peer));
      std::this_thread::sleep_for(10ms);
    }
  });
  const auto started = Clock::now();
  std::string failure;
  for (int round = 0; round < rounds && failure.empty(); ++round) {
    const auto outcome = context.routes().call_and_wait(peer, echo_data, payload, sched::FrameType::foreground, deadline);
    if (!outcome.reply)
      failure = outcome.failure;
    else if (outcome.reply->payload.size() != payload.size())
      failure = "the echo came back the wrong size";
  }
  const auto seconds = std::chrono::duration<double>(Clock::now() - started).count();
  moving = false;
  pinger.join();
  if (!failure.empty()) throw std::runtime_error("the transfer failed: " + failure);
  // Each round crosses the lane twice: the request and its echo.
  const double mb_per_s = static_cast<double>(megabytes) * 2 * rounds / seconds;
  const auto small_started = Clock::now();
  constexpr int small_calls = 5000;
  for (int i = 0; i < small_calls; ++i) (void)ping_ms(context, peer);
  const double calls_per_s = small_calls / std::chrono::duration<double>(Clock::now() - small_started).count();
  const auto quiet = of(std::move(idle));
  const auto busy = of(std::move(loaded));
  std::printf(
      "{\"mode\":\"%s\",\"megabytes\":%llu,\"rounds\":%d,\"frame\":%zu,\"seconds\":%.3f,\"mb_per_s\":%.1f,"
      "\"ping_idle_ms\":{\"p50\":%.3f,\"p99\":%.3f,\"max\":%.3f,\"samples\":%zu},"
      "\"ping_loaded_ms\":{\"p50\":%.3f,\"p99\":%.3f,\"max\":%.3f,\"samples\":%zu},"
      "\"small_calls_per_s\":%.0f,\"peak_rss_bytes\":%llu}\n",
      mode.c_str(), static_cast<unsigned long long>(megabytes), rounds, frame, seconds, mb_per_s, quiet.p50, quiet.p99, quiet.max, quiet.samples, busy.p50,
      busy.p99, busy.max, busy.samples, calls_per_s, static_cast<unsigned long long>(peak_rss_bytes()));
}

// The offered load: `rate` calls a second for `seconds`, each carrying `batch`
// envelopes of `size` bytes, on the CONTROL or the DATA lane.
struct Offered {
  uint64_t rate = 1000;
  int batch = 1;
  size_t size = 256;
  int seconds = 10;
  bool data_lane = false;
};

// One call's ending, kept until every call offered has ended or been given up on.
struct CallLedger {
  explicit CallLedger(size_t calls) : latencies_ms(calls, -1.0) {}
  std::vector<double> latencies_ms;
  std::atomic<size_t> ended{0};
  std::atomic<size_t> answered{0};
  std::mutex mutex;
  std::map<std::string, uint64_t> refused;
};

// Open loop: calls go out on the clock whether or not the last ones have come back, as
// a broker's publishes do, so a saturated path shows as refusals and a growing tail,
// not as a slower offer.
void measure_calls(Context& context, const membership::NodeRecord& peer, const Offered& offered, unsigned io_threads, const std::string& mode,
                   asio::any_io_executor executor) {
  const size_t total = static_cast<size_t>(offered.rate) * static_cast<size_t>(offered.seconds);
  auto ledger = std::make_shared<CallLedger>(total);
  const net::Bytes payload(static_cast<size_t>(offered.batch) * offered.size, 0x5a);
  const auto type = offered.data_lane ? echo_data : echo_control;
  const auto frame = offered.data_lane ? sched::FrameType::foreground : sched::FrameType::control;
  const auto started = Clock::now();
  size_t issued = 0;
  while (issued < total) {
    const double elapsed = std::chrono::duration<double>(Clock::now() - started).count();
    const auto due = std::min(total, static_cast<size_t>(elapsed * static_cast<double>(offered.rate)));
    for (; issued < due; ++issued) {
      const auto sent = Clock::now();
      context.routes().call(peer, type, payload, frame, 30s, executor, [ledger, index = issued, sent](net::CallOutcome outcome) {
        if (outcome.reply) {
          ledger->latencies_ms[index] = std::chrono::duration<double, std::milli>(Clock::now() - sent).count();
          ++ledger->answered;
        } else {
          // Grouped by the reason's opening, which names the cause before any detail.
          std::lock_guard lock(ledger->mutex);
          ++ledger->refused[outcome.failure.substr(0, 60)];
        }
        ++ledger->ended;
      });
    }
    std::this_thread::sleep_for(1ms);
  }
  const double offered_seconds = std::chrono::duration<double>(Clock::now() - started).count();
  const auto give_up = Clock::now() + 40s;
  while (ledger->ended.load() < issued && Clock::now() < give_up) std::this_thread::sleep_for(10ms);
  std::vector<double> answered;
  answered.reserve(ledger->answered.load());
  for (const auto latency : ledger->latencies_ms)
    if (latency >= 0) answered.push_back(latency);
  std::sort(answered.begin(), answered.end());
  const auto at = [&](double fraction) {
    if (answered.empty()) return 0.0;
    return answered[std::min(answered.size() - 1, static_cast<size_t>(fraction * static_cast<double>(answered.size())))];
  };
  std::string refused = "{";
  {
    std::lock_guard lock(ledger->mutex);
    for (const auto& [reason, count] : ledger->refused) {
      std::string escaped;
      for (const char c : reason) escaped += (c == '"' || c == '\\') ? ' ' : c;
      refused += (refused.size() > 1 ? "," : "") + std::string("\"") + escaped + "\":" + std::to_string(count);
    }
  }
  refused += "}";
  const double calls_per_s = static_cast<double>(answered.size()) / offered_seconds;
  std::printf(
      "{\"mode\":\"%s\",\"lane\":\"%s\",\"rate\":%llu,\"batch\":%d,\"size\":%zu,\"seconds\":%d,\"io_threads\":%u,"
      "\"issued\":%zu,\"answered\":%zu,\"unended\":%zu,\"calls_per_s\":%.0f,\"msgs_per_s\":%.0f,"
      "\"latency_ms\":{\"p50\":%.3f,\"p99\":%.3f,\"p999\":%.3f,\"max\":%.3f},\"refused\":%s,\"peak_rss_bytes\":%llu}\n",
      mode.c_str(), offered.data_lane ? "data" : "control", static_cast<unsigned long long>(offered.rate), offered.batch, offered.size, offered.seconds,
      io_threads, issued, answered.size(), issued - ledger->ended.load(), calls_per_s, calls_per_s * offered.batch, at(0.5), at(0.99), at(0.999),
      answered.empty() ? 0.0 : answered.back(), refused.c_str(), static_cast<unsigned long long>(peak_rss_bytes()));
  std::fflush(stdout);
}

// One node's agreement, its own genesis set, with nobody to call.
void measure_names(asio::any_io_executor executor, const contract::TimeSource& time, const crypto::Hash& hash, uint64_t names, uint64_t groups) {
  identity::NodeId self;
  self.bytes.fill(1);
  identity::NodeId epoch;
  epoch.bytes.fill(9);
  std::mutex mutex;
  std::map<std::string, net::Bytes> adverts;
  const auto rss_start = rss_bytes();
  auto store = std::make_shared<agree::MemoryStore>(executor, true);
  // Held so they can go before the store does, to see whose memory is whose.
  auto agreement = std::unique_ptr<agree::Agreement>(new agree::Agreement(
      executor, self, epoch, agree::Agreement::Table{agree::default_slots, agree::ReplicaSet::of({self}, 0)},
      [](const identity::NodeId&, net::MessageType, net::Bytes, std::chrono::milliseconds, std::chrono::milliseconds, net::Progress, sched::WorkClass,
         std::function<void(std::optional<net::Bytes>, agree::Unanswered)> done) -> contract::Cancel {
        done(std::nullopt, {});
        return [] {};
      },
      [](const identity::NodeId&, const std::string&) { return true; }, &time, {},
      [&](const std::string& key, std::optional<net::Bytes> value) {
        std::lock_guard lock(mutex);
        if (value)
          adverts[key] = std::move(*value);
        else
          adverts.erase(key);
      },
      [&, self](const std::string& key) {
        std::lock_guard lock(mutex);
        std::vector<std::pair<identity::NodeId, net::Bytes>> out;
        if (const auto found = adverts.find(key); found != adverts.end()) out.emplace_back(self, found->second);
        return out;
      },
      {}, {}, nullptr, &hash));
  agreement->serve("bench", "bench", store);
  std::optional<agree::Registers> registers;
  registers.emplace(*agreement, "bench", &time, agree::TxnClock{}, agree::slot_of, '/');
  const auto text = [](const std::string& of) { return agree::Bytes(of.begin(), of.end()); };
  const auto since = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
  const auto writing = Clock::now();
  for (uint64_t i = 0; i < names; ++i) {
    std::promise<agree::Outcome> written;
    registers->change(
        text("g" + std::to_string(i % groups) + "/" + std::to_string(i)),
        [&](std::optional<agree::Bytes>) {
          agree::Changed out;
          out.values = {text("value")};
          return out;
        },
        deadline, executor, [&](agree::Outcome out) { written.set_value(std::move(out)); });
    const auto out = written.get_future().get();
    if (!out.committed) throw std::runtime_error("a name was not written: " + out.why);
  }
  const auto write_s = since(writing);
  const auto passing = Clock::now();
  std::promise<agree::PlacementCheck> checked;
  registers->misplaced(deadline, executor, [&](agree::PlacementCheck out) { checked.set_value(std::move(out)); });
  const auto pass = checked.get_future().get();
  const auto pass_s = since(passing);
  std::string why = pass.why;
  size_t under = 0;
  double read_s = 0;
  if (pass.checked) {
    const auto reading = Clock::now();
    std::promise<agree::Outcome> told;
    registers->read_prefix(text("g0/"), deadline, executor, [&](agree::Outcome out) { told.set_value(std::move(out)); });
    const auto read = told.get_future().get();
    read_s = since(reading);
    under = read.names.size();
    if (!read.committed) why = read.why;
  }
  // Whose the memory is: all of it with everything held, then with the facade and the agreement gone and the store
  // left, then the bytes the store's states themselves hold.
  const auto rss_held = rss_bytes();
  const auto heap_held = heap_bytes();
  registers.reset();
  agreement.reset();
  const auto rss_store = rss_bytes();
  const auto heap_store = heap_bytes();
  uint64_t state_bytes = 0;
  uint64_t held = 0;
  for (agree::Slot slot = 0; slot < agree::default_slots; ++slot) {
    std::promise<agree::Held> loaded;
    store->load(slot, {}, true, true, [&](agree::Held got) { loaded.set_value(std::move(got)); });
    const auto got = loaded.get_future().get();
    for (size_t i = 0; i < got.names.size(); ++i) {
      const auto& state = got.states[i];
      state_bytes += got.names[i].size() + sizeof(agree::AcceptorState) + (state.value ? state.value->size() : 0) + state.summary.size();
      ++held;
    }
  }
  store.reset();
  const auto heap_none = heap_bytes();
  std::printf(
      "{\"mode\":\"names\",\"names\":%llu,\"groups\":%llu,\"slots\":%u,\"write_s\":%.1f,\"checked\":%s,\"misplaced\":%zu,\"pass_s\":%.3f,"
      "\"under_prefix\":%zu,\"read_prefix_s\":%.4f,\"why\":\"%s\",\"peak_rss_bytes\":%llu,\"rss_start\":%llu,\"rss_held\":%llu,"
      "\"rss_store_alone\":%llu,\"held\":%llu,\"state_bytes\":%llu,\"heap_held\":%llu,\"heap_store_alone\":%llu,\"heap_none\":%llu}\n",
      static_cast<unsigned long long>(names), static_cast<unsigned long long>(groups), agree::default_slots, write_s, pass.checked ? "true" : "false",
      pass.misplaced.size(), pass_s, under, read_s, why.c_str(), static_cast<unsigned long long>(peak_rss_bytes()), static_cast<unsigned long long>(rss_start),
      static_cast<unsigned long long>(rss_held), static_cast<unsigned long long>(rss_store), static_cast<unsigned long long>(held),
      static_cast<unsigned long long>(state_bytes), static_cast<unsigned long long>(heap_held), static_cast<unsigned long long>(heap_store),
      static_cast<unsigned long long>(heap_none));
  std::fflush(stdout);
}

NodeConfig base(const std::filesystem::path& state, const identity::ClusterKey& key, size_t frame) {
  NodeConfig config;
  config.state_path = state;
  config.key = key;
  config.listen_host = "127.0.0.1";
  config.advertise_host = "127.0.0.1";
  config.port = 0;
  config.inbound = reach::Inbound::yes;
  config.max_frame = frame;
  config.version = "bench";
  config.observation_interval = 0ms;
  return config;
}

std::optional<membership::NodeRecord> find_peer(Node& node, const std::string& name) {
  for (const auto& record : node.context().telemetry().all()) {
    if (record.text(status::field::node_name) != name) continue;
    for (const auto& peer : node.context().nodes().active())
      if (peer.id == record.node_id()) return peer;
  }
  return std::nullopt;
}

}  // namespace

int main(int argc, char** argv) {
  // The stack's Suite: the CA and node keys are ML-DSA-65.
  const crypto::openssl::StandardSuite crypto;
  uint64_t megabytes = 32;
  int rounds = 3;
  size_t frame = 256 * 1024;
  std::string bootstrap, peer_name, key_file, advertise, name = "bench-serve";
  uint16_t port = 7438;
  Offered offered;
  uint64_t names = 100'000;
  uint64_t groups = 1000;
  unsigned io_threads = 0;
  std::string command = "bulk";
  int first = 1;
  if (argc > 1 && (std::string(argv[1]) == "calls" || std::string(argv[1]) == "serve" || std::string(argv[1]) == "names")) {
    command = argv[1];
    first = 2;
  }
  for (int i = first; i < argc; ++i) {
    const std::string flag = argv[i];
    const auto value = [&]() -> std::string {
      if (i + 1 >= argc) throw std::invalid_argument(flag + " needs a value");
      return argv[++i];
    };
    try {
      if (flag == "--megabytes")
        megabytes = std::stoull(value());
      else if (flag == "--frame")
        frame = std::stoull(value());
      else if (flag == "--rounds")
        rounds = std::stoi(value());
      else if (flag == "--bootstrap")
        bootstrap = value();
      else if (flag == "--peer-name")
        peer_name = value();
      else if (flag == "--key")
        key_file = value();
      else if (flag == "--advertise")
        advertise = value();
      else if (flag == "--port")
        port = static_cast<uint16_t>(std::stoi(value()));
      else if (flag == "--rate")
        offered.rate = std::stoull(value());
      else if (flag == "--batch")
        offered.batch = std::stoi(value());
      else if (flag == "--size")
        offered.size = std::stoull(value());
      else if (flag == "--seconds")
        offered.seconds = std::stoi(value());
      else if (flag == "--lane")
        offered.data_lane = value() == "data";
      else if (flag == "--io-threads")
        io_threads = static_cast<unsigned>(std::stoul(value()));
      else if (flag == "--names")
        names = std::stoull(value());
      else if (flag == "--groups")
        groups = std::max<uint64_t>(1, std::stoull(value()));
      else if (flag == "--name")
        name = value();
      else
        throw std::invalid_argument("unknown flag " + flag);
    } catch (const std::exception& error) {
      std::cerr << error.what() << "\n";
      return 2;
    }
  }
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  std::vector<std::thread> threads;
  const std::function<int(int)> finish = [&](int code) {
    work.reset();
    io.stop();
    for (auto& thread : threads)
      if (thread.joinable()) thread.join();
    return code;
  };
  // Runs before the nodes it names are destroyed, on every way out: they stop while the io runs, then the io ends, as a
  // node's contract asks (a stopped node is destroyed only after its io has stopped).
  struct Ending {
    std::vector<Node*> nodes;
    const std::function<int(int)>& end;
    ~Ending() {
      for (auto* node : nodes) node->stop();
      end(0);
    }
  };
  const auto root = std::filesystem::current_path() / (".dannan-bench-" + std::to_string(::getpid()));
  // The root: the cluster key v2 under Dannan's suite (SHA-384, HKDF-SHA384).
  const crypto::openssl::EvpHash hash(crypto::algorithm::sha384);
  const auto kdf = std::make_shared<const crypto::openssl::EvpHkdf>(crypto::algorithm::sha384);
  // The root's adapters.
  const contract::SteadyTimeSource steady;
  const contract::BootTimeSource boot;
  const contract::SystemWallClock wall;
  storage::PosixFileSystem files;
  const auto log = status::console_sink(status::LogFormat::text, status::LogLevel::warn, wall);
  // An exception escaping a handler ends the process, as it would anyway, but says why first.
  const supervise::Escape escape{status::ScopedLogger(log, "dannan-bench"),
                                 {},
                                 [](std::string_view line) {
                                   const std::string text = std::string(line) + "\n";
                                   (void)!::write(STDERR_FILENO, text.data(), text.size());
                                 },
                                 [] { std::terminate(); }};
  if (io_threads == 0) io_threads = std::max(4U, std::thread::hardware_concurrency());
  for (unsigned i = 0; i < io_threads; ++i) threads.emplace_back([&] { supervise::run_io(io, escape); });
  const config::ProcessEnvironment environment;
  const Ports ports{steady, wall, environment, files, *log, crypto.suite(), boot};
  const auto load_key = [&](const std::filesystem::path& path) { return identity::load_cluster_key(files, path, hash, kdf, identity::cluster_key_v2); };
  try {
    std::filesystem::create_directories(root);
    if (command == "names") {
      measure_names(io.get_executor(), steady, hash, names, groups);
    } else if (command == "serve") {
      // The far end on another machine: echoes, until SIGTERM or SIGINT.
      auto config = base(root / "s", load_key(key_file), frame);
      config.listen_host = "0.0.0.0";
      config.advertise_host = advertise;
      config.port = port;
      config.node_name = name;
      config.heartbeat = 500ms;
      config.telemetry_interval = 1000ms;
      Node node(io, ports, config);
      const Ending ending{{&node}, finish};
      registered(node);
      node.start();
      std::printf("{\"event\":\"listening\",\"port\":%u,\"io_threads\":%u}\n", static_cast<unsigned>(node.port()), io_threads);
      std::fflush(stdout);
      ::signal(SIGTERM, [](int) { serving = false; });
      ::signal(SIGINT, [](int) { serving = false; });
      while (serving) std::this_thread::sleep_for(100ms);
      node.stop();
    } else if (!bootstrap.empty()) {
      const auto colon = bootstrap.rfind(':');
      auto config = base(root / "a", load_key(key_file), frame);
      config.listen_host = "0.0.0.0";
      config.advertise_host = advertise;
      config.port = port;
      config.inbound = reach::Inbound::no;
      config.heartbeat = 500ms;
      config.telemetry_interval = 1000ms;
      config.node_name = "bench";
      config.bootstrap.push_back({bootstrap.substr(0, colon), static_cast<uint16_t>(std::stoi(bootstrap.substr(colon + 1)))});
      Node node(io, ports, config);
      const Ending ending{{&node}, finish};
      registered(node);
      node.start();
      std::optional<membership::NodeRecord> peer;
      for (int i = 0; i < 1200 && !peer; ++i) {
        peer = find_peer(node, peer_name);
        if (!peer) std::this_thread::sleep_for(100ms);
      }
      if (!peer) throw std::runtime_error("no active peer named " + peer_name);
      if (command == "calls")
        measure_calls(node.context(), *peer, offered, io_threads, "peer:" + peer_name, io.get_executor());
      else
        measure(node.context(), *peer, megabytes, rounds, frame, "peer:" + peer_name);
      node.stop();
    } else {
      std::ofstream(root / "cluster.key") << "bench";
      const auto key = load_key(root / "cluster.key");
      Node a(io, ports, base(root / "a", key, frame));
      const Ending a_ending{{&a}, finish};
      registered(a);
      a.start();
      auto b_config = base(root / "b", key, frame);
      b_config.bootstrap.push_back({"127.0.0.1", a.port()});
      Node b(io, ports, b_config);
      const Ending b_ending{{&b, &a}, finish};
      registered(b);
      b.start();
      const auto a_id = a.context().identity().id();
      std::optional<membership::NodeRecord> peer;
      for (int i = 0; i < 1200 && !peer; ++i) {
        for (const auto& node : b.context().nodes().active())
          if (node.id == a_id) peer = node;
        if (!peer) std::this_thread::sleep_for(50ms);
      }
      if (!peer) throw std::runtime_error("the two nodes did not meet");
      if (command == "calls")
        measure_calls(b.context(), *peer, offered, io_threads, "loopback", io.get_executor());
      else
        measure(b.context(), *peer, megabytes, rounds, frame, "loopback");
      b.stop();
      a.stop();
    }
    std::filesystem::remove_all(root);
    return finish(0);
  } catch (const std::exception& error) {
    std::cerr << "failed: " << error.what() << "\n";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return finish(1);
  }
}
