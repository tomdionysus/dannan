//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/static_site.h"

#include <algorithm>
#include <boost/beast/http/field.hpp>
#include <list>
#include <span>
#include <stdexcept>

#include "dannan/contract/thread_safety.h"
#include "dannan/http/caching.h"
#include "dannan/http/conditional.h"
#include "dannan/http/gzip_form.h"
#include "dannan/http/representation.h"
#include "dannan/identity/crypto.h"

namespace dannan::http {
namespace {

namespace bhttp = boost::beast::http;

const std::map<std::string, std::string>& built_in_types() {
  static const std::map<std::string, std::string> types{{".html", "text/html; charset=utf-8"},
                                                        {".htm", "text/html; charset=utf-8"},
                                                        {".css", "text/css; charset=utf-8"},
                                                        {".js", "text/javascript; charset=utf-8"},
                                                        {".mjs", "text/javascript; charset=utf-8"},
                                                        {".json", "application/json"},
                                                        {".map", "application/json"},
                                                        {".svg", "image/svg+xml"},
                                                        {".png", "image/png"},
                                                        {".jpg", "image/jpeg"},
                                                        {".jpeg", "image/jpeg"},
                                                        {".gif", "image/gif"},
                                                        {".webp", "image/webp"},
                                                        {".ico", "image/x-icon"},
                                                        {".woff", "font/woff"},
                                                        {".woff2", "font/woff2"},
                                                        {".txt", "text/plain; charset=utf-8"},
                                                        {".wasm", "application/wasm"},
                                                        {".pdf", "application/pdf"},
                                                        {".xml", "application/xml"},
                                                        {".webmanifest", "application/manifest+json"}};
  return types;
}

std::string lowered(std::string text) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// What may be served: by path from the root, "/" first ("/index.html", "/assets/app.js"), each
// with its type.
struct Listing {
  std::map<std::string, std::string> types;
  uint64_t bytes = 0;
};

}  // namespace

struct StaticSite::Shared {
  Shared(StaticSiteOptions o, storage::FileSystem& f) : options(std::move(o)), files(f) {
    types = built_in_types();
    for (const auto& [extension, type] : options.types) types[lowered(extension)] = type;
  }

  const StaticSiteOptions options;
  storage::FileSystem& files;
  std::map<std::string, std::string> types;

  struct Cached {
    uint64_t size = 0;
    int64_t modified_ns = 0;
    std::shared_ptr<const std::string> body;
    std::list<std::string>::iterator used;
  };

  mutable contract::Mutex mutex;
  std::shared_ptr<const Listing> listing DANNAN_GUARDED_BY(mutex);
  std::map<std::string, Cached> cache DANNAN_GUARDED_BY(mutex);
  // Most recently served first.
  std::list<std::string> recency DANNAN_GUARDED_BY(mutex);
  uint64_t cached_bytes DANNAN_GUARDED_BY(mutex) = 0;

  std::shared_ptr<const Listing> current() const {
    contract::Lock lock(mutex);
    return listing;
  }

  // Every file under the root, read through `files`; throws past a bound or when a directory
  // cannot be listed.
  std::shared_ptr<const Listing> list() const {
    auto out = std::make_shared<Listing>();
    walk(*out, options.root, "");
    return out;
  }

  void walk(Listing& out, const std::filesystem::path& directory, const std::string& relative) const {
    auto entries = files.list(directory);
    if (!entries) throw std::runtime_error("a static site's directory cannot be listed: " + directory.string() + ": " + storage::describe(entries.error()));
    for (const auto& entry : entries.value()) {
      const auto path = directory / entry.name;
      const auto name = relative + "/" + entry.name;
      auto size = entry.size;
      if (entry.type == storage::EntryType::directory) {
        walk(out, path, name);
        continue;
      }
      if (entry.type == storage::EntryType::other) {
        // A link, perhaps: served if it leads to a file; a link to a directory is not followed.
        const auto target = files.stat(path);
        if (!target || target.value().type != storage::EntryType::file) continue;
        size = target.value().size;
      }
      if (out.types.size() >= options.max_files) throw std::runtime_error("a static site holds more than " + std::to_string(options.max_files) + " files");
      if (size > options.max_bytes - out.bytes) throw std::runtime_error("a static site holds more than " + std::to_string(options.max_bytes) + " bytes");
      out.bytes += size;
      const auto type = types.find(lowered(path.extension().string()));
      out.types.emplace(name, type == types.end() ? "application/octet-stream" : type->second);
    }
  }

  // The listed path `path` names, and its type: the file, a directory's index, or the fallback.
  std::optional<std::pair<std::string, std::string>> find(const std::string& path) const {
    const auto held = current();
    const auto& listed = held->types;
    auto clean = path.empty() ? std::string("/") : path;
    if (clean.front() != '/') clean.insert(clean.begin(), '/');
    // A path with ".." in it names nothing: only what was listed is served.
    if (const auto found = listed.find(clean); found != listed.end()) return *found;
    const auto index = clean + (clean.back() == '/' ? "" : "/") + options.index;
    if (const auto found = listed.find(index); found != listed.end()) return *found;
    if (options.spa_fallback && std::filesystem::path(clean).extension().empty())
      if (const auto found = listed.find("/" + options.index); found != listed.end()) return *found;
    return std::nullopt;
  }

  std::shared_ptr<const std::string> cached(const std::string& path, const storage::Entry& entry) {
    contract::Lock lock(mutex);
    const auto found = cache.find(path);
    if (found == cache.end()) return nullptr;
    if (found->second.size != entry.size || found->second.modified_ns != entry.modified_ns) {
      cached_bytes -= found->second.body->size();
      recency.erase(found->second.used);
      cache.erase(found);
      return nullptr;
    }
    recency.splice(recency.begin(), recency, found->second.used);
    return found->second.body;
  }

  void keep(const std::string& path, const storage::Entry& entry, std::shared_ptr<const std::string> body) {
    if (body->size() > options.cache_bytes) return;
    contract::Lock lock(mutex);
    if (const auto found = cache.find(path); found != cache.end()) {
      cached_bytes -= found->second.body->size();
      recency.erase(found->second.used);
      cache.erase(found);
    }
    while (!recency.empty() && cached_bytes + body->size() > options.cache_bytes) {
      const auto last = cache.find(recency.back());
      cached_bytes -= last->second.body->size();
      cache.erase(last);
      recency.pop_back();
    }
    recency.push_front(path);
    cached_bytes += body->size();
    cache.emplace(path, Cached{entry.size, entry.modified_ns, std::move(body), recency.begin()});
  }
};

namespace {

Response plain(Status status, std::string text) {
  Response out;
  out.status = status;
  out.headers.set(bhttp::field::content_type, "text/plain; charset=utf-8");
  out.body = std::move(text);
  return out;
}

}  // namespace

StaticSite::StaticSite(StaticSiteOptions options, storage::FileSystem& files) : _shared(std::make_shared<Shared>(std::move(options), files)) {
  if (const auto level = _shared->options.compress.level; !detail::is_level(level))
    throw std::invalid_argument("a static site's compression level is 0 to 9, not " + std::to_string(level));
  const auto root = files.stat(_shared->options.root);
  if (!root || root.value().type != storage::EntryType::directory)
    throw std::runtime_error("a static site's root is not a directory: " + _shared->options.root.string());
  reload();
}

void StaticSite::reload() {
  auto listing = _shared->list();
  contract::Lock lock(_shared->mutex);
  _shared->listing = std::move(listing);
}

void StaticSite::answer(const std::shared_ptr<Exchange>& exchange, const std::string& path) const { answer(exchange, path, Headers{}); }

void StaticSite::answer(const std::shared_ptr<Exchange>& exchange, const std::string& path, const AnswerFields& extra) const {
  auto& shared = *_shared;
  // The host's fields replace any of the same name the site set; a field it repeats is kept repeated.
  const auto respond = [&](Response response) {
    extra.put(response.headers);
    exchange->respond(std::move(response));
  };
  const auto method = exchange->head().method();
  if (method != Verb::get && method != Verb::head) {
    Response refused;
    refused.status = Status::method_not_allowed;
    refused.headers.set(bhttp::field::allow, "GET, HEAD");
    return respond(std::move(refused));
  }
  const auto found = shared.find(path);
  if (!found) return respond(plain(Status::not_found, "nothing is here\n"));
  const auto& [name, type] = *found;
  const auto file_path = shared.options.root / name.substr(1);
  const auto stat = shared.files.stat(file_path);
  if (!stat && stat.error().kind == storage::ErrorClass::absent) return respond(plain(Status::not_found, "nothing is here\n"));
  if (!stat) return respond(plain(Status::internal_server_error, "the file cannot be read\n"));
  if (stat.value().type != storage::EntryType::file) return respond(plain(Status::not_found, "nothing is here\n"));
  const auto& entry = stat.value();

  const auto tag = name + "\n" + std::to_string(entry.size) + "\n" + std::to_string(entry.modified_ns);
  const auto digest = identity::sha256(std::span(reinterpret_cast<const uint8_t*>(tag.data()), tag.size()));
  const auto etag = "\"" + identity::hex(digest).substr(0, 32) + "\"";
  Representation what;
  what.validators.etag = etag;
  what.media_type = type;
  const auto& prefix = shared.options.immutable_prefix;
  const auto clean = path.empty() || path.front() != '/' ? "/" + path : path;
  what.headers.set(bhttp::field::cache_control, !prefix.empty() && clean.starts_with(prefix) ? "public, max-age=31536000, immutable" : "no-cache");
  ServeOptions options;
  options.piece_bytes = shared.options.piece_bytes;
  options.always = extra;
  options.compress = shared.options.compress;
  const auto serve = [&](std::shared_ptr<BodySource> source) {
    what.source = std::move(source);
    exchange->serve(std::move(what), std::move(options));
  };

  auto chosen = what;
  const auto form = detail::negotiate(exchange->head(), options.compress, entry.size, chosen);

  // A HEAD asks only the length, and serve() reads nothing for a request whose preconditions stop it, so the file is not
  // opened. There is no Last-Modified, so no date is judged and no clock is needed.
  if (method == Verb::head || detail::evaluate(exchange->head(), chosen.validators, std::nullopt) != Precondition::proceed)
    return serve(std::make_shared<FileSource>(nullptr, entry.size, shared.options.blocking));

  if (entry.size <= shared.options.cache_file_bytes) {
    // Every file's name begins with "/", so no file has this one.
    const auto gzip_name = "gzip" + name;
    const auto serve_gzip = [&](std::shared_ptr<const std::string> body) {
      what = std::move(chosen);
      // The host's Vary takes the place of the file's, so what decided the form is said in it too.
      Headers every;
      extra.put(every);
      if (every.count(bhttp::field::vary) > 0) add_vary(every, "Accept-Encoding");
      options.always = std::move(every);
      serve(std::make_shared<detail::HeldSource>(std::move(body)));
    };
    if (form == detail::Form::gzip)
      if (auto made = shared.cached(gzip_name, entry)) return serve_gzip(std::move(made));
    auto body = shared.cached(name, entry);
    if (!body) {
      auto opened = shared.files.open(file_path, storage::OpenMode::reading());
      if (!opened) return respond(plain(Status::internal_server_error, "the file cannot be read\n"));
      std::string read_body(static_cast<size_t>(entry.size), '\0');
      size_t at = 0;
      while (at < read_body.size()) {
        const auto read = opened.value()->read_at(at, std::span(reinterpret_cast<uint8_t*>(read_body.data() + at), read_body.size() - at));
        if (!read || read.value() == 0) return respond(plain(Status::internal_server_error, "the file cannot be read\n"));
        at += read.value();
      }
      body = std::make_shared<const std::string>(std::move(read_body));
      shared.keep(name, entry, body);
    }
    if (form == detail::Form::gzip) {
      detail::GzipForm making(options.compress.level);
      making.add(*body);
      auto made = std::make_shared<const std::string>(making.finish());
      shared.keep(gzip_name, entry, made);
      return serve_gzip(std::move(made));
    }
    return serve(std::make_shared<detail::HeldSource>(std::move(body)));
  }

  auto opened = shared.files.open(file_path, storage::OpenMode::reading());
  if (!opened) return respond(plain(Status::internal_server_error, "the file cannot be read\n"));
  serve(std::make_shared<FileSource>(std::move(opened.value()), entry.size, shared.options.blocking));
}

void StaticSite::add_routes(Router& router, const std::string& mount) const {
  auto base = mount.empty() ? std::string("/") : mount;
  if (base.back() == '/') base.pop_back();
  auto site = std::make_shared<StaticSite>(*this);
  const auto handler = [site](std::shared_ptr<Exchange> exchange) {
    const auto found = exchange->parameters().find("path");
    site->answer(exchange, "/" + (found == exchange->parameters().end() ? std::string() : found->second));
  };
  for (const auto verb : {Verb::get, Verb::head}) {
    router.add(verb, base.empty() ? "/" : base, handler);
    router.add(verb, base + "/{path...}", handler);
  }
}

size_t StaticSite::files() const noexcept { return _shared->current()->types.size(); }

uint64_t StaticSite::bytes() const noexcept { return _shared->current()->bytes; }

}  // namespace dannan::http
