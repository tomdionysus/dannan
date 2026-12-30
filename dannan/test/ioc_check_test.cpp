//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Inversion of control, enforced (Lugh's node_ioc_check_test.cpp is the model). Outside the
// composition root and the adapters nothing names a clock or waits on real time, the environment, a thread, a process,
// a file write, a random draw or a concrete adapter, and nothing keeps static mutable state. What
// may is listed below, by rule and by file, with its reason; an entry nothing needs any more
// fails, so the list only ever says what is true. The library is checked; its tests and fuzz
// targets are not. Comments and string literals are not searched.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace dannan {
namespace {

struct Rule {
  std::string name;
  // Plain text every match holds one of: only a line with one goes to the regex, which is slow
  // and stays the judge.
  std::vector<std::string> needles;
  std::regex regex;
  // Lines the rule must catch, so one that has stopped matching fails here, not by passing all.
  std::vector<std::string> catches;
  // Lines that only look like what it forbids.
  std::vector<std::string> passes;
  // The files that may, and why.
  std::map<std::string, std::string> may;

  bool matches(const std::string& line) const {
    const auto holds = [&](const std::string& needle) { return line.find(needle) != std::string::npos; };
    return std::any_of(needles.begin(), needles.end(), holds) && std::regex_search(line, regex);
  }
};

std::vector<Rule> rules() {
  const std::string root = "the composition root of a node's program";
  const std::string debt = "a component that starts its own threads: recorded, the threads are to come from the root (TODO/ACTIVE.md)";
  const std::string later = "a wait on real time, recorded: it moves onto its owner's TimeSource in 0.17.0 (TODO/ACTIVE.md)";
  return {
      {"clock",
       {"::now", "std::time", "gettimeofday"},
       std::regex(R"(\b(?:\w+_clock|contract::Clock|[^\w]Clock)::now\b|std::time\s*\(|\bgettimeofday\b)"),
       {"const auto t = std::chrono::system_clock::now();", "if (contract::Clock::now() >= deadline) break;", "return Clock::now();", "std::time(nullptr);"},
       {"const auto t = _time->now();", "HlcStamp HybridClock::now() {"},
       {{"contract/time_source.h", "the real clocks' adapters"},
        {"reach/connectivity.cpp", "tcp_self_probe, the real SelfProbe: a blocking connect, bounded by real time"}}},
      // A wait on real time: a timer, a sleep, or a future's or a condition's timed wait (0.16.0). Time is the
      // TimeSource's, waited on by contract::TimeWait.
      {"real timer",
       {"_timer", "sleep_", "wait_for", "wait_until"},
       std::regex(
           R"((?:^|[^/\w])(?:basic_waitable_timer|steady_timer|system_timer|high_resolution_timer|deadline_timer)\b|this_thread::sleep_(?:for|until)\b|[.>]wait_(?:for|until)\s*\()"),
       {"asio::steady_timer timer(io);", "auto t = std::make_shared<boost::asio::system_timer>(io);", "std::this_thread::sleep_for(5ms);",
        "if (future.wait_for(timeout) != std::future_status::ready) return;", "_wake.wait_for(lock, stop, delay, [] { return false; });",
        "self->changed.wait_until(lock, due);"},
       {"#include <boost/asio/steady_timer.hpp>", "void Node::sleep_until(std::stop_token stop, contract::TimePoint due);",
        "return _events.wait_for_change(seen, timeout);", "auto wait = contract::TimeWait::start(executor, time, at, fn);", "_idle_timer_armed = true;"},
       {{"contract/time_wait.h", "TimeWait, the adapter that polls a TimeSource that does not say when it moves"},
        {"contract/time_wait.cpp", "TimeWait, the adapter that polls a TimeSource that does not say when it moves"},
        {"supervise/node_program.cpp", root},
        // The waits that move onto a TimeSource in 0.17.0 (the maintainer, 2026-12-21: rule and exceptions; the list only
        // shrinks).
        {"agree/founding.cpp", later},
        {"contract/completion.h", later},
        {"listen/certificates.cpp", later},
        {"listen/connector.cpp", later},
        {"listen/detail.h", later},
        {"listen/listener.cpp", later},
        {"listen/stream.cpp", later},
        {"listen/stream.h", later},
        {"node.cpp", later},
        {"sched/class_waits.h", later},
        {"sched/worker_pool.cpp", later},
        {"status/events.cpp", later},
        {"status/observation.cpp", later},
        {"status/readiness.cpp", later},
        {"supervise/command.cpp", later},
        {"supervise/startup.cpp", later},
        {"supervise/supervised.cpp", later},
        {"supervise/supervisor.cpp", later}}},
      {"CPU clock",
       {"clock_gettime"},
       std::regex(R"(\bclock_gettime\b)"),
       {"::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);"},
       {},
       {{"contract/time_source.cpp", "BootTimeSource, the adapter of the real clock that counts the time suspended"},
        {"status/thread_cpu.cpp", "thread_cpu_ns, which the root's callers pass"},
        {"sched/cpu_pacing.cpp", "the CPU a thread has used is the thing it paces"},
        {"sched/worker_pool.cpp", "the CPU a task has used, charged to its class"}}},
      {"environment",
       {"getenv", "setenv", "environ", "gethostname"},
       std::regex(R"(\b(?:secure_)?getenv\b|\bsetenv\b|\benviron\b|\bgethostname\b)"),
       {"const char* home = std::getenv(\"HOME\");", "::gethostname(name, sizeof(name));"},
       {"_environment.get(name);"},
       {{"config/environment.cpp", "ProcessEnvironment, the Environment port's adapter"},
        {"node.cpp", "the machine's name, where the caller gave no advertise_host"}}},
      {"thread",
       {"thread"},
       std::regex(R"(std::j?thread\b(?!::)|\bthread_pool\b|\bpthread_create\b)"),
       {"std::thread worker([] {});", "std::vector<std::jthread> _workers;"},
       {"std::this_thread::yield();", "std::thread::id owner;"},
       {{"supervise/node_program.cpp", root},
        {"net/scheduler.h", debt},
        {"node.cpp", debt},
        {"node.h", debt},
        {"reach/paths.h", debt},
        {"sched/worker_pool.h", debt},
        {"status/log.cpp", debt},
        {"status/log.h", debt},
        {"status/observation.cpp", debt},
        {"status/observation.h", debt},
        {"supervise/startup.h", debt},
        {"supervise/supervisor.cpp", debt}}},
      {"process",
       {"fork", "exec", "popen", "posix_spawn", "system"},
       std::regex(R"((?:^|[^\w.>])(?:::|std::)?(?:fork|vfork|execv\w*|execl\w*|popen|posix_spawnp?|system)\s*\()"),
       {"if (fork() == 0) {", "::posix_spawnp(&pid, file, nullptr, nullptr, argv, environ);"},
       {"const auto ecosystem = 1;", "pool.execute(task);"},
       {{"supervise/command.cpp", "runs a command, the adapter for it"}}},
      {"file write",
       {"ofstream", "fopen", "filesystem::", "::open", "::creat", "::write", "::unlink", "::rename", "::link", "::mkdir", "::fsync", "::ftruncate"},
       std::regex(
           R"(std::ofstream\b|\bfopen\s*\(|std::filesystem::(?:rename|remove|remove_all|create_directories|create_directory|copy|copy_file|permissions|resize_file)\b|(?:^|[^\w.>:])::(?:open|creat|write|unlink|rename|link|mkdir|fsync|ftruncate)\s*\()"),
       {"std::filesystem::remove_all(path);", "const auto put = ::write(fd, data, size);", "std::ofstream out(path);"},
       {"_files.rename(from, to);", "asio::write(stream, buffer);", "std::filesystem::exists(path);"},
       {{"storage/file_system.cpp", "PosixFileSystem, the FileSystem port's adapter"},
        {"status/log.cpp", "a sink's write to the descriptor the root gave it"},
        {"supervise/command.cpp", "runs a command, the adapter for it"}}},
      {"random draw",
       {"RAND_", "random_device", "random_bytes", "arc4random", "getrandom", "NodeId::random"},
       std::regex(R"(\bRAND_\w*bytes\b|std::random_device\b|\brandom_bytes\s*\(|\barc4random\w*|\bgetrandom\b|\bNodeId::random\s*\(\s*\))"),
       {"RAND_bytes(out, 32);", "std::random_device seed;", "const auto salt = random_bytes(16);", "const auto id = identity::NodeId::random();"},
       {"entropy.fill(out);"},
       {{"crypto/openssl/adapters.cpp", "SystemEntropy, the Entropy port's adapter"},
        {"identity/crypto.cpp", "the free functions kept for other projects"},
        {"identity/crypto.h", "the free functions kept for other projects"},
        {"identity/node_id.cpp", "the free draw kept for other projects"},
        {"identity/random_id.h", "the free draw kept for other projects"},
        {"identity/password.cpp", "the free hash kept for other projects"},
        {"identity/secure_memory.cpp", "the free draw kept for other projects"}}},
      {"process memory",
       {"CRYPTO_secure_malloc_init", "mlock", "mmap", "setrlimit"},
       std::regex(R"(\bCRYPTO_secure_malloc_init\b|\bmlock(?:all)?\b|\bmmap\b|\bsetrlimit\b)"),
       {"setrlimit(RLIMIT_CORE, &none);"},
       {},
       {{"identity/secure_memory.cpp", "the locked memory keys are kept in"}}},
      {"concrete adapter",
       {"ConsoleSink", "JsonSink", "console_sink", "SteadyTimeSource", "SystemWallClock", "PosixFileSystem", "SystemEntropy", "ProcessEnvironment",
        "StandardSuite"},
       std::regex(
           R"(\b(?:ConsoleSink|JsonSink|console_sink|SteadyTimeSource|SystemWallClock|PosixFileSystem|SystemEntropy|ProcessEnvironment|StandardSuite)\b)"),
       {"auto log = std::make_shared<status::ConsoleSink>(wall);"},
       {"crypto::Entropy& entropy;"},
       {{"supervise/node_program.cpp", root},
        {"status/log.h", "its own declaration"},
        {"status/log.cpp", "its own definition"},
        {"contract/time_source.h", "its own declaration"},
        {"storage/file_system.h", "its own declaration"},
        {"storage/file_system.cpp", "its own definition"},
        {"config/environment.h", "its own declaration"},
        {"config/environment.cpp", "its own definition"},
        {"crypto/openssl/adapters.h", "its own declaration"},
        {"crypto/openssl/adapters.cpp", "its own definition"},
        {"crypto/openssl/standard.h", "the standard Suite, for a root to make"}}},
      {"static mutable state",
       {"static ", "thread_local "},
       std::regex(R"(\bthread_local\b|\bstatic\s+(?:inline\s+)?(?!const\b|constexpr\b|inline\b)[\w:]+(?:<[^;()]*>)?[\s*&]+\w+\s*(?:;|=|\{|\[))"),
       {"static std::atomic<bool> warned{false};", "static int counter = 0;", "static std::map<int, int> seen;", "thread_local int depth = 0;"},
       {"static constexpr size_t limit = 4;", "static const std::regex name(\"a\");", "static Response text(std::string body);", "static_assert(true);"},
       {{"agree/agreement.cpp", "Core::InPort::top, the agreements whose owner's ports this thread is in, so a stop from inside one does not wait for itself"},
        {"node.cpp", "ScheduleGate::current, the gate this thread is in, compared by node"},
        {"placement/roster_driver.cpp", "Shared::current, the roster driver whose step this thread is in, so a stop from inside it does not wait for itself"},
        {"sched/worker_pool.cpp", "stepping_pool, the scheduled pool whose turn this thread is in, so stop() does not wait for itself"}}},
  };
}

// The text with comments blanked and string literals emptied, line breaks kept.
std::string code_of(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  const auto keep_lines = [&](size_t from, size_t to) {
    out.append(static_cast<size_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(from), text.begin() + static_cast<std::ptrdiff_t>(to), '\n')), '\n');
  };
  for (size_t i = 0; i < text.size();) {
    if (text.compare(i, 2, "R\"") == 0) {
      const auto open = text.find('(', i);
      const auto close = open == std::string::npos ? open : text.find(")" + text.substr(i + 2, open - i - 2) + "\"", open);
      const auto end = close == std::string::npos ? text.size() : close + (open - i);
      out += "\"\"";
      keep_lines(i, end);
      i = end;
    } else if (text[i] == '\'' && i + 2 < text.size() && (text[i + 1] == '\\' || text[i + 2] == '\'')) {
      const auto end = text.find('\'', i + (text[i + 1] == '\\' ? 3 : 2));
      out += "' '";
      i = end == std::string::npos ? text.size() : end + 1;
    } else if (text[i] == '"') {
      size_t end = i + 1;
      while (end < text.size() && text[end] != '"') end += text[end] == '\\' ? 2 : 1;
      out += "\"\"";
      i = std::min(end + 1, text.size());
    } else if (text.compare(i, 2, "//") == 0) {
      i = std::min(text.find('\n', i), text.size());
    } else if (text.compare(i, 2, "/*") == 0) {
      const auto close = text.find("*/", i + 2);
      const auto end = close == std::string::npos ? text.size() : close + 2;
      keep_lines(i, end);
      i = end;
    } else {
      out.push_back(text[i++]);
    }
  }
  return out;
}

TEST(IocCheck, EachRuleCatchesWhatItForbidsAndNothingElse) {
  for (const auto& rule : rules()) {
    for (const auto& line : rule.catches) EXPECT_TRUE(rule.matches(line)) << rule.name << ": " << line;
    for (const auto& line : rule.passes) EXPECT_FALSE(rule.matches(line)) << rule.name << ": " << line;
  }
}

TEST(IocCheck, CommentsAndLiteralsAreNotSearched) {
  EXPECT_EQ(code_of("a; // getenv\nb;"), "a; \nb;");
  EXPECT_EQ(code_of("a; /* getenv\n fork() */ b;"), "a; \n b;");
  EXPECT_EQ(code_of("f(\"// \\\" getenv\"); // c"), "f(\"\"); ");
  EXPECT_EQ(code_of("f(R\"x(a \" \n)x\"); g();"), "f(\"\"\n); g();");
  EXPECT_EQ(code_of("f('\"'); g('\\''); h();"), "f(' '); g(' '); h();");
  EXPECT_EQ(code_of("1'000'000; // c"), "1'000'000; ");
}

TEST(IocCheck, NothingOutsideTheRootAndTheAdapters) {
  const std::filesystem::path top(DANNAN_SOURCE_DIR);
  const auto all = rules();
  size_t searched = 0;
  std::string hits;
  std::set<std::pair<std::string, std::string>> used;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(top)) {
    const auto file = entry.path().lexically_relative(top).generic_string();
    if (!entry.is_regular_file() || (entry.path().extension() != ".h" && entry.path().extension() != ".cpp")) continue;
    if (file.starts_with("test/") || file.starts_with("fuzz/")) continue;
    ++searched;
    std::ifstream in(entry.path(), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    std::istringstream lines(code_of(text.str()));
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number)
      for (const auto& rule : all) {
        if (!rule.matches(line)) continue;
        if (rule.may.contains(file))
          used.emplace(rule.name, file);
        else
          hits += file + ":" + std::to_string(number) + ": " + rule.name + ": " + line + "\n";
      }
  }
  ASSERT_GT(searched, 100u) << "the source tree was not found at " << top;
  EXPECT_TRUE(hits.empty()) << "take it through the constructor, from the root:\n" << hits;
  for (const auto& rule : all)
    for (const auto& [file, why] : rule.may)
      EXPECT_TRUE(used.contains({rule.name, file})) << file << " no longer needs its leave for '" << rule.name << "' (" << why << "): take it off the list";
}

}  // namespace
}  // namespace dannan
