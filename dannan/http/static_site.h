//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A static site for the HTTP server (0.13.0, item 24: the dashboards of Lir, Louhi, Kvasir and
/// Mimir): files loaded once and bounded, GET and HEAD, strong ETags.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "dannan/export.h"
#include "dannan/http/server.h"

namespace dannan::http {

/// What a StaticSite loads and how it answers.
struct DANNAN_API StaticSiteOptions {
  /// The directory served; every regular file under it, read once at construction.
  std::filesystem::path root;
  /// The most files and bytes loaded: past either, construction fails.
  size_t max_files = 4096;
  /// The most bytes, all files together.
  uint64_t max_bytes = 64ull * 1024 * 1024;
  /// The file a directory's path answers with.
  std::string index = "index.html";
  /// Paths under this prefix (say "/assets/", names carrying their content's hash) are cached for a
  /// year and marked immutable; empty: none. Everything else is revalidated (no-cache) by its ETag.
  std::string immutable_prefix;
  /// A path with no file and no extension answers with the root's index (a single-page app's
  /// client-side routes); false: 404.
  bool spa_fallback = false;
  /// MIME types by extension (".wasm" -> "application/wasm"), added to or replacing the built-in
  /// ones; a file with neither is application/octet-stream.
  std::map<std::string, std::string> types;
};

/// A static site. Immutable once made; thread-safe.
///
/// @code
/// http::StaticSite site({.root = "/usr/share/louhi/web", .immutable_prefix = "/assets/", .spa_fallback = true});
/// site.add_routes(router, "/ui");
/// @endcode
class DANNAN_API StaticSite {
 public:
  /// Loads every file under options.root.
  /// @throws std::runtime_error for a root that cannot be read, or past max_files or max_bytes.
  explicit StaticSite(StaticSiteOptions options);

  /// GET and HEAD routes for `mount` ("/" or "/ui") and everything under it.
  void add_routes(Router& router, const std::string& mount = "/") const;
  /// Answers `exchange` with the file at `path` (relative to the site, "/" its index): 200 with a
  /// strong ETag, 304 when If-None-Match names it, 404 for none, 405 for a method other than GET or
  /// HEAD.
  void answer(const std::shared_ptr<Exchange>& exchange, const std::string& path) const;

  /// How many files are loaded.
  size_t files() const noexcept;
  /// Their bytes, all together.
  uint64_t bytes() const noexcept;

  /// @cond internal
  struct File {
    std::string body;
    std::string type;
    std::string etag;
  };
  /// @endcond

 private:
  const File* find(const std::string& path) const;

  struct Loaded;
  std::shared_ptr<const Loaded> _loaded;
};

}  // namespace dannan::http
