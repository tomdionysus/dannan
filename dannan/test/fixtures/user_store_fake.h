//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/post.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/admin/user_store.h"

namespace dannan::test {

// The administrators' store held in memory: one node's copy, by the port's rules. A test drives it on the
// thread it runs its executor on; it is not thread-safe.
class HeldUserStore final : public admin::UserStore {
 public:
  // What the next answers say of a change's spread.
  admin::Spread spread{1, 1};
  // When set, every read and change fails with it, nothing done.
  std::optional<contract::Fault> broken;
  // When set, every read fails with it, and changes are made all the same.
  std::optional<contract::Fault> unread;
  // When set, the copy changes and its watchers are not told.
  bool quiet = false;
  int reads = 0;
  int changes = 0;

  void read(contract::Deadline, contract::Executor executor, contract::Done<contract::Outcome<admin::UserEntries>> done) override {
    using Out = contract::Outcome<admin::UserEntries>;
    ++reads;
    if (broken) return contract::answer_now(executor, std::move(done), Out::failure(*broken, "the administrators' store could not be read"));
    if (unread) return contract::answer_now(executor, std::move(done), Out::failure(*unread, "the administrators' store could not be read"));
    admin::UserEntries out;
    for (const auto& [_, entry] : _entries) out.entries.push_back(entry);
    out.removed.assign(_removed.begin(), _removed.end());
    out.behind = _behind;
    contract::answer_now(executor, std::move(done), Out::success(std::move(out)));
  }

  void change(std::vector<admin::UserWrite> writes, contract::Deadline, contract::Executor executor,
              contract::Done<contract::Outcome<admin::UsersChanged>> done) override {
    using Out = contract::Outcome<admin::UsersChanged>;
    ++changes;
    if (broken) return contract::answer_now(executor, std::move(done), Out::failure(*broken, "the administrators' store could not be written"));
    if (const auto wrong = misshapen(writes)) return contract::answer_now(executor, std::move(done), Out::failure(contract::Fault::invalid, *wrong));
    for (const auto& write : writes)
      if (!stands(write))
        return contract::answer_now(
            executor, std::move(done),
            Out::failure(contract::Fault::conflict, "a write's condition did not hold", {{}, {}, write.key, _removed.contains(write.key)}));
    std::vector<std::string> not_here;
    bool writing = false;
    for (const auto& write : writes) {
      const bool removal = write.kind == admin::UserWrite::Kind::remove;
      if (!removal || _entries.contains(write.key))
        writing = true;
      else if (!_removed.contains(write.key))
        not_here.push_back(write.key);
    }
    if (writing) apply(writes);
    contract::answer_now(executor, std::move(done), Out::success({writing ? spread : admin::Spread{0, 0}, std::move(not_here), {}, false}));
  }

  contract::Cancel watch(contract::Executor executor, std::function<void()> changed) override {
    auto live = std::make_shared<bool>(true);
    _watchers.push_back({live, std::move(executor), std::move(changed)});
    return [live] { *live = false; };
  }

  // The copy falls behind, or comes level.
  void set_behind(bool behind) {
    _behind = behind;
    tell();
  }

  // A change made on another node reaches this copy: its conditions were judged there. A removal here still wins.
  void arrive(const std::vector<admin::UserWrite>& writes) {
    // A removal may come before the entry it removed, and is kept all the same.
    for (const auto& write : writes)
      if (write.kind == admin::UserWrite::Kind::remove) _removed.insert(write.key);
    apply(writes);
  }

 private:
  struct Watcher {
    std::shared_ptr<bool> live;
    contract::Executor executor;
    std::function<void()> changed;
  };

  static std::optional<std::string> misshapen(const std::vector<admin::UserWrite>& writes) {
    if (writes.empty()) return "a change with no writes";
    std::set<std::string> keys;
    for (const auto& write : writes) {
      if (write.key.empty() || write.key.size() > admin::max_user_key) return "a key out of bounds";
      if (write.value.size() > admin::max_user_value) return "a value out of bounds";
      if (!keys.insert(write.key).second) return "a key is given twice";
    }
    return std::nullopt;
  }

  bool stands(const admin::UserWrite& write) const {
    const auto found = _entries.find(write.key);
    if (_removed.contains(write.key)) return write.kind == admin::UserWrite::Kind::remove && write.expect == admin::UserWrite::Expect::any;
    switch (write.expect) {
      case admin::UserWrite::Expect::any:
        return true;
      case admin::UserWrite::Expect::absent:
        return found == _entries.end();
      case admin::UserWrite::Expect::version:
        return found != _entries.end() && found->second.version == write.version;
    }
    return false;
  }

  void apply(const std::vector<admin::UserWrite>& writes) {
    for (const auto& write : writes) {
      if (_removed.contains(write.key)) {
        _entries.erase(write.key);
        continue;
      }
      if (write.kind == admin::UserWrite::Kind::remove) {
        if (_entries.erase(write.key) > 0) _removed.insert(write.key);
      } else {
        _entries[write.key] = {write.key, write.value, "w" + std::to_string(++_written)};
      }
    }
    tell();
  }

  void tell() {
    if (quiet) return;
    for (const auto& watcher : _watchers)
      boost::asio::post(watcher.executor, [live = watcher.live, changed = watcher.changed] {
        if (*live) changed();
      });
  }

  bool _behind = false;
  std::map<std::string, admin::UserEntry> _entries;
  std::set<std::string> _removed;
  std::vector<Watcher> _watchers;
  uint64_t _written = 0;
};

}  // namespace dannan::test
