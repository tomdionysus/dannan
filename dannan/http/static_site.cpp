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
#include "dannan/http/head.h"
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

// The names between the slashes of a page's base; throws for what is not one.
std::vector<std::string> base_segments(const std::string& base) {
  const auto refuse = [&base] { throw std::invalid_argument("a page's base begins and ends with '/' and has plain segments, not " + base); };
  if (base.empty() || base.front() != '/' || base.back() != '/') refuse();
  std::vector<std::string> out;
  if (base == "/") return out;
  for (const auto part : detail::split(std::string_view(base).substr(1, base.size() - 2), '/')) {
    const bool plain = std::all_of(part.begin(), part.end(), [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '~' || c == '-';
    });
    if (part.empty() || part == "." || part == ".." || !plain) refuse();
    out.emplace_back(part);
  }
  return out;
}

}  // namespace

struct StaticSite::Shared {
  Shared(StaticSiteOptions o, storage::FileSystem& f) : options(std::move(o)), files(f) {
    types = built_in_types();
    for (const auto& [extension, type] : options.types) types[lowered(extension)] = type;
    if (options.page) base = base_segments(options.page->base);
  }

  const StaticSiteOptions options;
  storage::FileSystem& files;
  std::map<std::string, std::string> types;
  // The names of the page's base.
  std::vector<std::string> base;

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

  // The bytes of a file, whole; none when it cannot be read.
  std::shared_ptr<const std::string> read_whole(const std::filesystem::path& path, const storage::Entry& entry) const {
    auto opened = files.open(path, storage::OpenMode::reading());
    if (!opened) return nullptr;
    std::string body(static_cast<size_t>(entry.size), '\0');
    size_t at = 0;
    while (at < body.size()) {
      const auto read = opened.value()->read_at(at, std::span(reinterpret_cast<uint8_t*>(body.data() + at), body.size() - at));
      if (!read || read.value() == 0) return nullptr;
      at += read.value();
    }
    return std::make_shared<const std::string>(std::move(body));
  }

  // The page with its placeholders filled; none when its file cannot be read.
  std::shared_ptr<const std::string> page(const std::filesystem::path& path, const storage::Entry& entry) {
    // Every file's name begins with "/", so no file has this one.
    const std::string name = "page";
    if (auto held = cached(name, entry)) return held;
    const auto read = read_whole(path, entry);
    if (!read) return nullptr;
    auto filled = *read;
    if (const auto& mark = options.page->placeholder; !mark.empty())
      for (auto at = filled.find(mark); at != std::string::npos; at = filled.find(mark, at + options.page->base.size()))
        filled.replace(at, mark.size(), options.page->base);
    auto out = std::make_shared<const std::string>(std::move(filled));
    keep(name, entry, out);
    return out;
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
      body = shared.read_whole(file_path, entry);
      if (!body) return respond(plain(Status::internal_server_error, "the file cannot be read\n"));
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

void StaticSite::answer_page(const std::shared_ptr<Exchange>& exchange) const {
  auto& shared = *_shared;
  const auto& page = *shared.options.page;
  const std::string_view target = exchange->head().target();
  // The route's own capture joins the names with "/", so one holding "%2F" would look like two.
  const auto segments = detail::parse_target(target).segments;
  const auto depth = shared.base.size();
  const auto method = exchange->head().method();
  const bool read = method == Verb::get || method == Verb::head;
  if (segments.size() > depth && std::find(page.reserved.begin(), page.reserved.end(), segments[depth]) != page.reserved.end()) {
    std::string path;
    for (size_t i = depth; i < segments.size(); ++i) {
      if (segments[i].find('/') != std::string::npos) return exchange->respond(plain(Status::not_found, "nothing is here\n"));
      path += "/" + segments[i];
    }
    // A file by its own name, and never a directory's index.
    if (shared.current()->types.count(path) == 0) return exchange->respond(plain(Status::not_found, "nothing is here\n"));
    return answer(exchange, path);
  }
  if (!read) {
    auto refused = plain(Status::method_not_allowed, "the method is not allowed here\n");
    refused.headers.set(bhttp::field::allow, "GET, HEAD");
    return exchange->respond(std::move(refused));
  }
  if (segments.size() == depth) {
    // Not a permanent one: a base is configuration, and may change.
    auto moved = plain(Status::temporary_redirect, "the site is at " + page.base + "\n");
    const auto query = target.find('?');
    moved.headers.set(bhttp::field::location, page.base + (query == std::string_view::npos ? std::string() : std::string(target.substr(query))));
    return exchange->respond(std::move(moved));
  }
  const auto file_path = shared.options.root / shared.options.index;
  const auto stat = shared.files.stat(file_path);
  if (!stat && stat.error().kind == storage::ErrorClass::absent) return exchange->respond(plain(Status::not_found, "nothing is here\n"));
  if (!stat || stat.value().type != storage::EntryType::file) return exchange->respond(plain(Status::internal_server_error, "the file cannot be read\n"));
  auto body = shared.page(file_path, stat.value());
  if (!body) return exchange->respond(plain(Status::internal_server_error, "the file cannot be read\n"));
  Representation what;
  const auto digest = identity::sha256(std::span(reinterpret_cast<const uint8_t*>(body->data()), body->size()));
  what.validators.etag = "\"" + identity::hex(digest).substr(0, 32) + "\"";
  what.media_type = "text/html; charset=utf-8";
  what.headers.set(bhttp::field::cache_control, "no-cache");
  what.source = std::make_shared<detail::HeldSource>(std::move(body));
  ServeOptions options;
  options.piece_bytes = shared.options.piece_bytes;
  options.compress = shared.options.compress;
  exchange->serve(std::move(what), std::move(options));
}

void StaticSite::add_routes(Router& router, const std::string& mount) const {
  auto base = mount.empty() ? std::string("/") : mount;
  auto site = std::make_shared<StaticSite>(*this);
  if (const auto& page = _shared->options.page) {
    if (base != "/") throw std::invalid_argument("a site with a page stands at its base, not at " + mount);
    // The tail fits the base without its last slash too.
    return router.add_last(page->base + "{path...}", [site](std::shared_ptr<Exchange> exchange) { site->answer_page(exchange); });
  }
  if (base.back() == '/') base.pop_back();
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
