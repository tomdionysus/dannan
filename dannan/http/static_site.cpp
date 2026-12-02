//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/static_site.h"

#include <boost/beast/http/field.hpp>
#include <fstream>
#include <iterator>
#include <stdexcept>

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

}  // namespace

struct StaticSite::Loaded {
  StaticSiteOptions options;
  // By path from the root, "/" first: "/index.html", "/assets/app.js".
  std::map<std::string, File> files;
  uint64_t bytes = 0;
};

StaticSite::StaticSite(StaticSiteOptions options) {
  auto loaded = std::make_shared<Loaded>();
  std::error_code error;
  if (!std::filesystem::is_directory(options.root, error)) throw std::runtime_error("a static site's root is not a directory: " + options.root.string());
  auto types = built_in_types();
  for (const auto& [extension, type] : options.types) types[lowered(extension)] = type;
  for (auto it = std::filesystem::recursive_directory_iterator(options.root, error); !error && it != std::filesystem::recursive_directory_iterator();
       it.increment(error)) {
    if (!it->is_regular_file(error)) continue;
    if (loaded->files.size() >= options.max_files) throw std::runtime_error("a static site holds more than " + std::to_string(options.max_files) + " files");
    std::ifstream input(it->path(), std::ios::binary);
    if (!input) throw std::runtime_error("a static site's file cannot be read: " + it->path().string());
    std::string body{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    loaded->bytes += body.size();
    if (loaded->bytes > options.max_bytes) throw std::runtime_error("a static site holds more than " + std::to_string(options.max_bytes) + " bytes");
    const auto relative = "/" + std::filesystem::relative(it->path(), options.root).generic_string();
    const auto type = types.find(lowered(it->path().extension().string()));
    const auto digest = identity::sha256(std::span(reinterpret_cast<const uint8_t*>(body.data()), body.size()));
    File file{std::move(body), type == types.end() ? "application/octet-stream" : type->second, "\"" + identity::hex(digest).substr(0, 32) + "\""};
    loaded->files.emplace(relative, std::move(file));
  }
  if (error) throw std::runtime_error("a static site's root cannot be read: " + error.message());
  loaded->options = std::move(options);
  _loaded = std::move(loaded);
}

const StaticSite::File* StaticSite::find(const std::string& path) const {
  const auto& files = _loaded->files;
  const auto& options = _loaded->options;
  auto clean = path.empty() ? std::string("/") : path;
  if (clean.front() != '/') clean.insert(clean.begin(), '/');
  // A path with ".." in it names nothing: only what was loaded is served anyway.
  if (const auto found = files.find(clean); found != files.end()) return &found->second;
  const auto index = clean + (clean.back() == '/' ? "" : "/") + options.index;
  if (const auto found = files.find(index); found != files.end()) return &found->second;
  if (options.spa_fallback && std::filesystem::path(clean).extension().empty())
    if (const auto found = files.find("/" + options.index); found != files.end()) return &found->second;
  return nullptr;
}

void StaticSite::answer(const std::shared_ptr<Exchange>& exchange, const std::string& path) const {
  const auto method = exchange->head().method();
  if (method != Verb::get && method != Verb::head) {
    Response refused;
    refused.status = Status::method_not_allowed;
    refused.headers.set(bhttp::field::allow, "GET, HEAD");
    return exchange->respond(std::move(refused));
  }
  const auto* file = find(path);
  if (!file) {
    Response missing;
    missing.status = Status::not_found;
    missing.headers.set(bhttp::field::content_type, "text/plain; charset=utf-8");
    missing.body = "nothing is here\n";
    return exchange->respond(std::move(missing));
  }
  Response response;
  response.headers.set(bhttp::field::etag, file->etag);
  const auto& prefix = _loaded->options.immutable_prefix;
  const auto clean = path.empty() || path.front() != '/' ? "/" + path : path;
  response.headers.set(bhttp::field::cache_control, !prefix.empty() && clean.starts_with(prefix) ? "public, max-age=31536000, immutable" : "no-cache");
  const std::string_view asked = exchange->head()[bhttp::field::if_none_match];
  if (!asked.empty() && (asked == "*" || asked.find(file->etag) != std::string_view::npos)) {
    response.status = Status::not_modified;
    return exchange->respond(std::move(response));
  }
  response.headers.set(bhttp::field::content_type, file->type);
  response.body = file->body;
  exchange->respond(std::move(response));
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

size_t StaticSite::files() const noexcept { return _loaded->files.size(); }

uint64_t StaticSite::bytes() const noexcept { return _loaded->bytes; }

}  // namespace dannan::http
