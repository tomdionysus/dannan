//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// A static site for the HTTP server (0.13.0, item 24: the dashboards of Lir, Louhi, Kvasir and
/// Mimir): GET and HEAD, strong ETags. From 0.16.0 it reads through a storage::FileSystem as each
/// request asks, small files cached and large ones streamed, so no bound of its own limits a site.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/export.h"
#include "dannan/http/compression.h"
#include "dannan/http/server.h"
#include "dannan/storage/file_system.h"

namespace dannan::http {

/// A site that is one page whose screens have paths of their own (0.16.0), so any of them can be refreshed or linked to.
///
/// Under `base`, a path whose first segment is one of `reserved` answers its file, or 404; every other path answers the
/// page, for GET and HEAD, whatever dots its names have, and 405 for another method. No other file is served. The segments
/// are those sent: "%2F" is part of a name and never divides two. `base` without its last slash redirects to it (307, the
/// query kept), and what is outside it is not the site's.
struct DANNAN_API SitePage {
  /// Where the site stands: "/", or a path of unreserved characters beginning and ending with a slash ("/admin/"), with no
  /// "." or ".." segment. It is the operator's configuration, never taken from a request.
  std::string base = "/";
  /// What the page's file has where the base belongs: every one is replaced by `base` as the page is served, and the ETag is
  /// of the bytes sent. A base has no character HTML escapes. Empty: the file as it is.
  std::string placeholder = {};
  /// The first segments under the base that are never a screen ("assets", "api").
  std::vector<std::string> reserved = {};
  /// Answers a path under a reserved name that has no file (admin::Api::refuse, say). None: 404 as plain text.
  std::function<void(std::shared_ptr<Exchange>)> missing = {};
};

/// What a StaticSite loads and how it answers.
struct DANNAN_API StaticSiteOptions {
  /// The directory served: every file under it when the site is made or reloaded, a link to a file
  /// included, a link to a directory not followed. Only what is listed is served.
  std::filesystem::path root;
  /// The most files listed: past it, construction or reload() fails. Unbounded by default.
  size_t max_files = std::numeric_limits<size_t>::max();
  /// The most bytes, all files together, as listed. Unbounded by default.
  uint64_t max_bytes = std::numeric_limits<uint64_t>::max();
  /// The most bytes of small files held in memory, the least recently served dropped first.
  uint64_t cache_bytes = 64ull * 1024 * 1024;
  /// A file of at most this many bytes is read whole, and cached; a larger one is streamed and never
  /// held whole.
  uint64_t cache_file_bytes = 1024ull * 1024;
  /// The bytes read and written at a time when a file is streamed.
  size_t piece_bytes = 256 * 1024;
  /// The file a directory's path answers with.
  std::string index = "index.html";
  /// Paths under this prefix (say "/assets/", names carrying their content's hash) are cached for a
  /// year and marked immutable; empty: none. Everything else is revalidated (no-cache) by its ETag.
  std::string immutable_prefix;
  /// A path with no file and no extension answers with the root's index (a single-page app's
  /// client-side routes); false: 404.
  bool spa_fallback = false;
  /// The site is this page, StaticSiteOptions::index at the root (0.16.0); none: its paths are its files'. add_routes() then takes
  /// the router's last place (Router::add_last), and answer() still answers a file.
  std::optional<SitePage> page;
  /// MIME types by extension (".wasm" -> "application/wasm"), added to or replacing the built-in
  /// ones; a file with neither is application/octet-stream.
  std::map<std::string, std::string> types;
  /// Where a streamed file's pieces are read (0.16.0): an executor whose threads may wait on the device. Empty: on the
  /// server's own.
  boost::asio::any_io_executor blocking;
  /// What is sent as gzip to who accepts it (0.16.0), as ServeOptions::compress. The gzip form of a file small enough to cache
  /// is cached beside it, within `cache_bytes`; a larger file's, up to `compress.most`, is made for each answer.
  Compression compress;
};

/// A static site. Thread-safe; copies share one listing and one cache.
///
/// Each request stats its file: the ETag is made from the path, the size and the modification time,
/// so a file rewritten in place is served new at once (on a device whose times are coarse, a rewrite
/// of the same size within one tick is not seen until the time moves). A small file is read whole,
/// then served from the cache while its size and time are unchanged; a read that fails answers 500
/// and caches nothing. A large file is streamed by Exchange::serve(): its first piece is read before its
/// head goes, so a read that fails at once answers 500, or 503 for a file that is busy; one that fails
/// part way ends that answer, and the server closes its connection with a WARN. Its pieces are read on
/// StaticSiteOptions::blocking. All else, a small file's one read included, waits on the device on the
/// server's executor.
///
/// @code
/// storage::PosixFileSystem files;   // in the composition root
/// http::StaticSite site({.root = "/usr/share/louhi/web", .immutable_prefix = "/assets/", .spa_fallback = true}, files);
/// site.add_routes(router, "/ui");
/// @endcode
class DANNAN_API StaticSite {
 public:
  /// Lists every file under options.root, read through `files`, which outlives the site and its
  /// routes.
  /// @throws std::runtime_error for a root that cannot be listed, or past max_files or max_bytes.
  /// @throws std::invalid_argument for a compression level outside 0 to 9, or a SitePage::base that is not one.
  StaticSite(StaticSiteOptions options, storage::FileSystem& files);

  /// Lists the root again: a file added is served from then on. Waits on the device.
  /// @throws std::runtime_error as the constructor; the listing held is then kept.
  void reload();

  /// GET and HEAD routes for `mount` ("/" or "/ui") and everything under it. A site with a page stands at its base, in
  /// the router's last place whatever the order of adding, and `mount` is left as it is.
  /// @throws std::invalid_argument for a site with a page and another `mount`.
  void add_routes(Router& router, const std::string& mount = "/") const;
  /// Answers `exchange` with the file at `path` (relative to the site, "/" its index): 200 with a
  /// strong ETag, 304 or 412 as the request's preconditions say (dannan/http/conditional.h; there is no Last-Modified,
  /// so its dates are ignored), 404 for none, 405 for a method other than GET or HEAD.
  void answer(const std::shared_ptr<Exchange>& exchange, const std::string& path) const;
  /// As above, with `extra` added to every answer given, whatever its status (a host's CORS and Vary;
  /// what describes the body is refused, see AnswerFields).
  void answer(const std::shared_ptr<Exchange>& exchange, const std::string& path, const AnswerFields& extra) const;

  /// How many files are listed.
  size_t files() const noexcept;
  /// Their bytes, all together, as listed.
  uint64_t bytes() const noexcept;

 private:
  // Answers a path under the page's base, or the redirect to it.
  void answer_page(const std::shared_ptr<Exchange>& exchange) const;
  struct Shared;
  std::shared_ptr<Shared> _shared;
};

}  // namespace dannan::http
