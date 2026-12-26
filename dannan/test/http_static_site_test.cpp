//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A static site (0.13.0, item 24, the dashboards): a type by extension, a strong ETag and 304,
// immutable assets, an index for a directory, and a single-page app's fallback when asked. From
// 0.16.0 it reads through storage::FileSystem, as each request asks: small files cached, large ones
// streamed in pieces, a failing read ending only its own answer (the capacity item).

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <thread>

#include "dannan/encoding/zlib.h"
#include "dannan/http/static_site.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {
// These wait on real time, as they always have.
const dannan::contract::SteadyTimeSource real_time;
}  // namespace

namespace dannan::http {
namespace {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

void write_file(const std::filesystem::path& path, const std::string& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

std::string pattern(size_t size) {
  std::string out(size, '\0');
  for (size_t i = 0; i < size; ++i) out[i] = static_cast<char>('a' + i % 26);
  return out;
}

// What came back, and the error that ended the read: none for a whole answer.
struct Answer {
  boost::system::error_code error;
  bhttp::response<bhttp::string_body> response;
};

struct Site {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  // What the site reads through, so a test can refuse its reads.
  storage::FaultingFileSystem files{disk};
  std::optional<StaticSite> site;
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work{io.get_executor()};
  std::thread thread;
  std::unique_ptr<listen::StreamListener> listener;
  std::unique_ptr<Server> server;

  // With `extra`, every path is answered through answer(exchange, path, extra), for GET, HEAD and POST.
  explicit Site(StaticSiteOptions options, const std::string& mount = "/", const std::function<void(const std::filesystem::path&)>& more = {},
                std::optional<Headers> extra = {}) {
    write_file(dir.path() / "index.html", "<html>home</html>");
    write_file(dir.path() / "assets" / "app.3f2a.js", "console.log(1)");
    write_file(dir.path() / "docs" / "index.html", "<html>docs</html>");
    write_file(dir.path() / "data.bin", "raw");
    if (more) more(dir.path());
    options.root = dir.path();
    site.emplace(std::move(options), files);
    Router router;
    if (extra) {
      const auto handler = [this, extra = *extra](std::shared_ptr<Exchange> exchange) {
        const auto found = exchange->parameters().find("path");
        site->answer(exchange, "/" + (found == exchange->parameters().end() ? std::string() : found->second), extra);
      };
      for (const auto verb : {Verb::get, Verb::head, Verb::post}) router.add(verb, "/{path...}", handler);
    } else {
      site->add_routes(router, mount);
    }
    listen::ListenerConfig config;
    config.name = "site";
    config.host = "127.0.0.1";
    listener = std::make_unique<listen::StreamListener>(io, config, &real_time);
    ServerOptions server_options;
    server_options.time = &real_time;
    server = std::make_unique<Server>(io.get_executor(), std::move(server_options), std::move(router), nullptr,
                                      status::ScopedLogger(std::make_shared<status::NullSink>(), "http"));
    server->serve(*listener);
    thread = std::thread([this] { io.run(); });
  }
  ~Site() {
    std::promise<void> stopped;
    server->stop([&] { stopped.set_value(); });
    stopped.get_future().wait_for(10s);
    listener->stop();
    work.reset();
    io.stop();
    thread.join();
  }
  bhttp::response<bhttp::string_body> ask(const std::string& target, const std::string& more = {}, const std::string& method = "GET") {
    auto answer = attempt(target, more, method);
    if (answer.error) throw boost::system::system_error(answer.error);
    return std::move(answer.response);
  }
  Answer attempt(const std::string& target, const std::string& more = {}, const std::string& method = "GET") {
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener->port()});
    const auto text = method + " " + target + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n" + more + "\r\n";
    asio::write(socket, asio::buffer(text));
    boost::beast::flat_buffer buffer;
    bhttp::response_parser<bhttp::string_body> parser;
    parser.body_limit(std::numeric_limits<uint64_t>::max());
    parser.skip(method == "HEAD");
    Answer out;
    bhttp::read(socket, buffer, parser, out.error);
    out.response = parser.release();
    return out;
  }
};

TEST(StaticSite, ServesFilesWithTheirTypesAndADirectorysIndex) {
  Site site({});
  const auto home = site.ask("/");
  EXPECT_EQ(home.result(), Status::ok);
  EXPECT_EQ(home.body(), "<html>home</html>");
  EXPECT_EQ(home[bhttp::field::content_type], "text/html; charset=utf-8");
  EXPECT_EQ(home[bhttp::field::cache_control], "no-cache");
  EXPECT_EQ(site.ask("/docs").body(), "<html>docs</html>");
  EXPECT_EQ(site.ask("/docs/").body(), "<html>docs</html>");
  EXPECT_EQ(site.ask("/assets/app.3f2a.js")[bhttp::field::content_type], "text/javascript; charset=utf-8");
  EXPECT_EQ(site.ask("/data.bin")[bhttp::field::content_type], "application/octet-stream");
  EXPECT_EQ(site.ask("/missing").result(), Status::not_found);
  EXPECT_EQ(site.ask("/../etc/passwd").result(), Status::not_found);
  const auto head = site.ask("/", {}, "HEAD");
  EXPECT_EQ(head.result(), Status::ok);
  EXPECT_EQ(head[bhttp::field::content_length], "17");
}

// A host adding its own fields (the admin kit's CORS and Vary on its module) gets them on every answer the
// site gives: a file, its head, a 304, a 404, a 405, a streamed file and a 500, none of them dropped, and a
// field it repeats stays repeated.
TEST(StaticSite, AnAnswerGivenExtraFieldsCarriesThemWhateverItsStatus) {
  Headers extra;
  extra.set(bhttp::field::vary, "Origin");
  extra.insert(bhttp::field::vary, "Accept-Encoding");
  extra.set(bhttp::field::access_control_allow_origin, "https://console.example");
  StaticSiteOptions options;
  options.cache_file_bytes = 8;
  Site site(
      options, "/",
      [](const std::filesystem::path& root) {
        write_file(root / "big.txt", pattern(100));
        write_file(root / "tiny.txt", "tiny");
      },
      extra);
  const auto carries = [](const bhttp::response<bhttp::string_body>& answer) {
    return answer.count(bhttp::field::vary) == 2 && answer[bhttp::field::vary] == "Origin" &&
           answer[bhttp::field::access_control_allow_origin] == "https://console.example";
  };
  const auto file = site.ask("/data.bin");
  EXPECT_EQ(file.result(), Status::ok);
  EXPECT_EQ(file.body(), "raw");
  EXPECT_TRUE(carries(file));
  EXPECT_FALSE(file[bhttp::field::etag].empty());
  const auto head = site.ask("/data.bin", {}, "HEAD");
  EXPECT_EQ(head.result(), Status::ok);
  EXPECT_TRUE(carries(head));
  const auto unchanged = site.ask("/data.bin", "If-None-Match: " + std::string(file[bhttp::field::etag]) + "\r\n");
  EXPECT_EQ(unchanged.result(), Status::not_modified);
  EXPECT_TRUE(carries(unchanged));
  const auto missing = site.ask("/missing");
  EXPECT_EQ(missing.result(), Status::not_found);
  EXPECT_TRUE(carries(missing));
  const auto refused = site.ask("/data.bin", "Content-Length: 0\r\n", "POST");
  EXPECT_EQ(refused.result(), Status::method_not_allowed);
  EXPECT_TRUE(carries(refused));
  const auto streamed = site.ask("/big.txt");
  EXPECT_EQ(streamed.result(), Status::ok);
  EXPECT_EQ(streamed.body(), pattern(100));
  EXPECT_TRUE(carries(streamed));
  site.files.arm({.under = site.dir.path() / "tiny.txt", .operations = storage::reading_files, .code = EIO});
  const auto failed = site.ask("/tiny.txt");
  EXPECT_EQ(failed.result(), Status::internal_server_error);
  EXPECT_TRUE(carries(failed));
}

TEST(StaticSite, AStrongEtagAnswers304) {
  Site site({});
  const auto first = site.ask("/");
  const std::string etag(first[bhttp::field::etag]);
  ASSERT_EQ(etag.size(), 34u);
  EXPECT_EQ(etag.front(), '"');
  const auto again = site.ask("/", "If-None-Match: " + etag + "\r\n");
  EXPECT_EQ(again.result(), Status::not_modified);
  EXPECT_TRUE(again.body().empty());
  EXPECT_EQ(site.ask("/", "If-None-Match: \"other\"\r\n").result(), Status::ok);
}

// Serve's preconditions are the site's: a list and If-Match too, and a file whose bytes are not sent is not opened.
TEST(StaticSite, ARequestItsPreconditionsStopOpensNoFile) {
  StaticSiteOptions options;
  options.cache_bytes = 0;
  options.cache_file_bytes = 8;
  Site site(options, "/", [](const std::filesystem::path& root) { write_file(root / "big.txt", pattern(100)); });
  for (const std::string path : {"/data.bin", "/big.txt"}) {
    SCOPED_TRACE(path);
    const std::string etag(site.ask(path)[bhttp::field::etag]);
    site.files.arm({.under = site.dir.path() / path.substr(1), .operations = storage::reading_files, .code = EIO});
    for (const std::string method : {"GET", "HEAD"}) {
      const auto same = site.ask(path, "If-None-Match: \"other\", W/" + etag + "\r\n", method);
      EXPECT_EQ(same.result(), Status::not_modified) << method;
      EXPECT_EQ(same[bhttp::field::etag], etag);
      EXPECT_EQ(same[bhttp::field::cache_control], "no-cache");
      EXPECT_EQ(same.count(bhttp::field::content_type), 0u);
      EXPECT_EQ(same.count(bhttp::field::content_length), 0u);
      EXPECT_EQ(site.ask(path, "If-Match: \"other\"\r\n", method).result(), Status::precondition_failed) << method;
    }
    // The fault was armed: a request that goes on meets it.
    EXPECT_EQ(site.ask(path).result(), Status::internal_server_error);
  }
}

// Ranges are serve()'s: of a small file from the cache, and of a streamed one. The site's server has no entropy, so several are whole.
TEST(StaticSite, ARangeOfAFileIsAnsweredWithItAlone) {
  StaticSiteOptions options;
  options.cache_file_bytes = 50;
  options.piece_bytes = 7;
  Site site(options, "/", [](const std::filesystem::path& root) {
    write_file(root / "small.txt", pattern(50));
    write_file(root / "big.txt", pattern(1000));
  });
  for (const size_t size : {50u, 1000u}) {
    SCOPED_TRACE(size);
    const std::string path = size == 50 ? "/small.txt" : "/big.txt";
    const std::string etag(site.ask(path)[bhttp::field::etag]);
    const auto got = site.ask(path, "Range: bytes=20-39\r\nIf-Range: " + etag + "\r\n");
    EXPECT_EQ(got.result(), Status::partial_content);
    EXPECT_EQ(got[bhttp::field::content_range], "bytes 20-39/" + std::to_string(size));
    EXPECT_EQ(got[bhttp::field::etag], etag);
    EXPECT_EQ(got.body(), pattern(size).substr(20, 20));
    EXPECT_EQ(site.ask(path, "Range: bytes=20-39\r\nIf-Range: \"other\"\r\n").body(), pattern(size));
    EXPECT_EQ(site.ask(path, "Range: bytes=1000-\r\n").result(), Status::range_not_satisfiable);
    EXPECT_EQ(site.ask(path, "Range: bytes=0-0,2-2\r\n").body(), pattern(size));
  }
}

TEST(StaticSite, ImmutableAssetsAndASinglePageAppsFallback) {
  StaticSiteOptions options;
  options.immutable_prefix = "/assets/";
  options.spa_fallback = true;
  options.types[".BIN"] = "application/x-test";
  Site site(options, "/ui");
  EXPECT_EQ(site.ask("/ui/assets/app.3f2a.js")[bhttp::field::cache_control], "public, max-age=31536000, immutable");
  EXPECT_EQ(site.ask("/ui/data.bin")[bhttp::field::content_type], "application/x-test");
  // A client-side route: the index; a missing file with an extension: 404.
  EXPECT_EQ(site.ask("/ui/settings/profile").body(), "<html>home</html>");
  EXPECT_EQ(site.ask("/ui/missing.png").result(), Status::not_found);
  EXPECT_EQ(site.ask("/ui").body(), "<html>home</html>");
  EXPECT_EQ(site.ask("/elsewhere").result(), Status::not_found);
}

// 0.16.0 (5e), the maintainer's routing ruling: a refresh or hard link on any screen path answers the page, a path whose last
// name carries a dot (a table orders.v2, a host name, a zone's trailing dot) or an encoded slash included; only what is missing under a
// reserved name is 404. Red on develop: the fallback took only a path with no extension.
StaticSiteOptions paged(const std::string& base) {
  StaticSiteOptions options;
  options.immutable_prefix = "/assets/";
  options.page = SitePage{base, "%BASE%", {"assets", "api"}};
  return options;
}

TEST(StaticSite, ADottedDeepPathOnRefreshAnswersThePage) {
  Site site(paged("/ui/"));
  const std::string page = "<html>home</html>";
  for (const auto* path : {"/ui/", "/ui/tables/orders.v2", "/ui/hosts/db1.example.org/status",
                           // A trailing dot is a name, never a file's extension.
                           "/ui/zones/example.com.",
                           // An encoded slash (an RFC 2317 reverse zone) stays in one name, and is never read as a separator into a reserved one.
                           "/ui/zones/0%2F25.2.0.192.in-addr.arpa.", "/ui/assets%2Fgone.3f2a.js", "/ui/assets%2Fapp.3f2a.js",
                           // "..." (the DNS root zone) is an ordinary name.
                           "/ui/zones/...",
                           // A trailing slash opens the same screen, with no redirect.
                           "/ui/zones/example.com./",
                           // Only the first name is reserved, and no other file is served.
                           "/ui/tables/assets/gone.js", "/ui/data.bin", "/ui/docs/", "/ui/index.html"}) {
    const auto answer = site.ask(path);
    EXPECT_EQ(answer.result(), Status::ok) << path;
    EXPECT_EQ(answer.body(), page) << path;
    EXPECT_EQ(answer[bhttp::field::content_type], "text/html; charset=utf-8") << path;
    EXPECT_EQ(answer[bhttp::field::cache_control], "no-cache") << path;
  }
  // A method other than GET or HEAD on a screen's path is 405, never the page.
  const auto posted = site.ask("/ui/zones/example.com.", "Content-Length: 0\r\n", "POST");
  EXPECT_EQ(posted.result(), Status::method_not_allowed);
  EXPECT_EQ(posted[bhttp::field::allow], "GET, HEAD");
  const auto head = site.ask("/ui/tables/orders.v2", {}, "HEAD");
  EXPECT_EQ(head.result(), Status::ok);
  EXPECT_EQ(head[bhttp::field::content_length], std::to_string(page.size()));
}

TEST(StaticSite, AReservedNameUnderAPageAnswersItsFileOr404) {
  Site site(paged("/ui/"), "/", [](const std::filesystem::path& root) { write_file(root / "assets" / "index.html", "listing"); });
  const auto asset = site.ask("/ui/assets/app.3f2a.js");
  EXPECT_EQ(asset.body(), "console.log(1)");
  EXPECT_EQ(asset[bhttp::field::cache_control], "public, max-age=31536000, immutable");
  for (const auto* path : {"/ui/assets/gone.3f2a.js", "/ui/assets", "/ui/assets/", "/ui/api/v1/nope", "/ui/assets/x%2Fapp.3f2a.js", "/outside", "/uix/", "/"})
    EXPECT_EQ(site.ask(path).result(), Status::not_found) << path;
  EXPECT_EQ(site.ask("/ui/api/v1/nope", "Content-Length: 0\r\n", "POST").result(), Status::not_found);
}

TEST(StaticSite, AHostAnswersWhatIsMissingUnderAReservedNameItself) {
  auto options = paged("/ui/");
  options.page->missing = [](std::shared_ptr<Exchange> exchange) { exchange->respond_json(Status::not_found, json::object{{"error", "own"}}); };
  Site site(std::move(options));
  for (const auto* path : {"/ui/api/v1/nope", "/ui/assets/gone.js", "/ui/assets/x%2Fy.js"}) EXPECT_EQ(site.ask(path).body(), R"({"error":"own"})") << path;
  EXPECT_EQ(site.ask("/ui/assets/app.3f2a.js").body(), "console.log(1)");
  EXPECT_EQ(site.ask("/ui/screen").body(), "<html>home</html>");
}

TEST(StaticSite, APagesBaseWithoutItsLastSlashRedirectsToIt) {
  Site site(paged("/ops/ui/"));
  const auto plain = site.ask("/ops/ui");
  EXPECT_EQ(plain.result(), Status::temporary_redirect);
  EXPECT_EQ(plain[bhttp::field::location], "/ops/ui/");
  EXPECT_EQ(site.ask("/ops/ui?from=a%20b")[bhttp::field::location], "/ops/ui/?from=a%20b");
  EXPECT_EQ(site.ask("/ops").result(), Status::not_found);
}

TEST(StaticSite, APagesBaseIsFilledInAndItsETagIsOfTheBytesSent) {
  const auto write = [](const std::filesystem::path& root) { write_file(root / "index.html", "<base href=\"%BASE%\"><script src=\"%BASE%assets/a.js\">"); };
  Site root(paged("/"), "/", write);
  Site under(paged("/ui/"), "/", write);
  const auto at_root = root.ask("/any");
  const auto at_ui = under.ask("/ui/any");
  EXPECT_EQ(at_root.body(), "<base href=\"/\"><script src=\"/assets/a.js\">");
  EXPECT_EQ(at_ui.body(), "<base href=\"/ui/\"><script src=\"/ui/assets/a.js\">");
  EXPECT_NE(at_root[bhttp::field::etag], at_ui[bhttp::field::etag]);
  // Every screen is the same page, so one's ETag is good for another.
  const std::string etag(at_ui[bhttp::field::etag]);
  EXPECT_EQ(under.ask("/ui/other", "If-None-Match: " + etag + "\r\n").result(), Status::not_modified);
  EXPECT_EQ(under.ask("/ui/other", {}, "HEAD")[bhttp::field::content_length], std::to_string(at_ui.body().size()));
  // A page rewritten in place is served new at once.
  write_file(under.dir.path() / "index.html", "new at %BASE%");
  EXPECT_EQ(under.ask("/ui/any", "If-None-Match: " + etag + "\r\n").body(), "new at /ui/");
}

TEST(StaticSite, APageWhoseFileIsGoneOrCannotBeReadSaysSo) {
  Site site(paged("/ui/"));
  std::filesystem::remove(site.dir.path() / "index.html");
  EXPECT_EQ(site.ask("/ui/any").result(), Status::not_found);
  std::filesystem::create_directory(site.dir.path() / "index.html");
  EXPECT_EQ(site.ask("/ui/any").result(), Status::internal_server_error);
}

TEST(StaticSite, ABaseThatIsNotOneStopsTheSiteAtItsStart) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  write_file(dir.path() / "index.html", "page");
  for (const auto* base : {"", "ui", "/ui", "ui/", "//", "/ui//", "/a//b/", "/./", "/a/../", "/a b/", "/a%20b/", "/a\"b/", "/a<b/", "/a?b/"}) {
    auto options = paged(base);
    options.root = dir.path();
    EXPECT_THROW((StaticSite{options, disk}), std::invalid_argument) << base;
  }
  for (const auto* base : {"/", "/ui/", "/a.b/c_d/~e-F9/", "/.../"}) {
    auto options = paged(base);
    options.root = dir.path();
    const StaticSite site(options, disk);
    Router router;
    EXPECT_THROW(site.add_routes(router, "/other"), std::invalid_argument) << base;
    site.add_routes(router);
  }
}

// The site added first, and a service's catch-all after it: the service's own 404, and the page for the rest.
TEST(StaticSite, APageGivesWayToRoutesAddedAfterIt) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  write_file(dir.path() / "index.html", "page");
  auto options = paged("/");
  options.root = dir.path();
  Router router;
  StaticSite(options, disk).add_routes(router);
  router.add(Verb::get, "/v1/{path...}", [](std::shared_ptr<Exchange> exchange) { exchange->respond({}); });
  const auto service = router.match(Verb::get, {"v1", "nope"}, {});
  ASSERT_NE(service.route, nullptr);
  EXPECT_EQ(service.route, &router.routes.front());
  const auto screen = router.match(Verb::get, {"tables", "v1"}, {});
  ASSERT_NE(screen.route, nullptr);
  EXPECT_EQ(screen.route, &router.last.front());
}

TEST(StaticSite, ItsBoundsAreHeldAtLoad) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  write_file(dir.path() / "a.txt", "aaaa");
  write_file(dir.path() / "b.txt", "bbbb");
  StaticSiteOptions few;
  few.root = dir.path();
  few.max_files = 1;
  EXPECT_THROW((StaticSite{few, disk}), std::runtime_error);
  StaticSiteOptions small;
  small.root = dir.path();
  small.max_bytes = 6;
  EXPECT_THROW((StaticSite{small, disk}), std::runtime_error);
  StaticSiteOptions fits;
  fits.root = dir.path();
  const StaticSite site(fits, disk);
  EXPECT_EQ(site.files(), 2u);
  EXPECT_EQ(site.bytes(), 8u);
  StaticSiteOptions none;
  none.root = dir.path() / "absent";
  EXPECT_THROW((StaticSite{none, disk}), std::runtime_error);
}

// 0.16.0: no bound of Dannan's reaches a dependant's users. A site of any size is served unless the
// caller bounds it; only the cache, which holds memory, is bounded by default.
TEST(StaticSite, ItsDefaultsBoundOnlyTheCache) {
  const StaticSiteOptions defaults;
  EXPECT_EQ(defaults.max_files, std::numeric_limits<size_t>::max());
  EXPECT_EQ(defaults.max_bytes, std::numeric_limits<uint64_t>::max());
  EXPECT_EQ(defaults.cache_bytes, 64ull * 1024 * 1024);
  EXPECT_EQ(defaults.cache_file_bytes, 1024ull * 1024);
  EXPECT_EQ(defaults.piece_bytes, 256u * 1024);
}

// A file past cache_file_bytes is streamed in pieces of piece_bytes, never held whole: its length
// known from the start, its ETag as a small file's, HEAD with the length and nothing read.
TEST(StaticSite, ALargeFileIsStreamedInPieces) {
  StaticSiteOptions options;
  options.cache_file_bytes = 8;
  options.piece_bytes = 7;
  const auto body = pattern(1000);
  Site site(options, "/", [&](const std::filesystem::path& root) { write_file(root / "big.txt", body); });
  const auto got = site.ask("/big.txt");
  EXPECT_EQ(got.result(), Status::ok);
  EXPECT_EQ(got[bhttp::field::content_length], "1000");
  EXPECT_EQ(got[bhttp::field::content_type], "text/plain; charset=utf-8");
  EXPECT_EQ(got.body(), body);
  const std::string etag(got[bhttp::field::etag]);
  ASSERT_EQ(etag.size(), 34u);
  EXPECT_EQ(site.ask("/big.txt", "If-None-Match: " + etag + "\r\n").result(), Status::not_modified);
  // HEAD reads nothing: with every read refused it still answers.
  site.files.arm({.under = site.dir.path() / "big.txt", .operations = storage::reading_files, .code = EIO});
  const auto head = site.ask("/big.txt", {}, "HEAD");
  EXPECT_EQ(head.result(), Status::ok);
  EXPECT_EQ(head[bhttp::field::content_length], "1000");
  EXPECT_EQ(head[bhttp::field::etag], etag);
}

// A read that fails part way through a streamed file ends that answer, and only that one: the head
// and what was read went, the connection closes short of the length, the server goes on serving,
// and the file is whole again once the disk reads.
TEST(StaticSite, AReadThatFailsMidStreamEndsOnlyThatAnswer) {
  StaticSiteOptions options;
  options.cache_file_bytes = 8;
  options.piece_bytes = 10;
  const auto body = pattern(1000);
  Site site(options, "/", [&](const std::filesystem::path& root) { write_file(root / "big.txt", body); });
  const auto fault = site.files.arm({.under = site.dir.path() / "big.txt", .operations = storage::reading_files, .code = EIO, .from_offset = 500});
  const auto broken = site.attempt("/big.txt");
  EXPECT_TRUE(broken.error);
  EXPECT_EQ(broken.response.result(), Status::ok);
  EXPECT_EQ(broken.response.body(), body.substr(0, 500));
  EXPECT_EQ(site.ask("/").body(), "<html>home</html>");
  site.files.clear(fault);
  EXPECT_EQ(site.ask("/big.txt").body(), body);
}

// A streamed file whose first read fails is answered, as its head has not gone: 503 when it is busy, which passes, 500
// for any other fault.
TEST(StaticSite, AStreamedFileWhoseFirstReadFailsIsAnswered) {
  StaticSiteOptions options;
  options.cache_file_bytes = 8;
  Site site(options, "/", [&](const std::filesystem::path& root) { write_file(root / "big.txt", pattern(1000)); });
  for (const auto& [code, status] : {std::pair{EIO, Status::internal_server_error}, std::pair{EBUSY, Status::service_unavailable}}) {
    const auto fault = site.files.arm({.under = site.dir.path() / "big.txt", .operations = storage::reading_files, .code = code});
    EXPECT_EQ(site.ask("/big.txt").result(), status);
    site.files.clear(fault);
  }
  EXPECT_EQ(site.ask("/big.txt").body(), pattern(1000));
}

// A streamed file's pieces are read on `blocking`, when it is given, and nothing is answered before they are.
TEST(StaticSite, AStreamedFileIsReadOnTheBlockingExecutor) {
  asio::io_context blocking;
  StaticSiteOptions options;
  options.cache_file_bytes = 8;
  options.piece_bytes = 400;
  options.blocking = blocking.get_executor();
  Site site(options, "/", [&](const std::filesystem::path& root) { write_file(root / "big.txt", pattern(1000)); });
  auto work = std::make_optional(asio::make_work_guard(blocking));
  auto answer = std::async(std::launch::async, [&] { return site.ask("/big.txt").body(); });
  for (int piece = 0; piece < 3; ++piece) EXPECT_EQ(blocking.run_one_for(10s), 1u) << "piece " << piece;
  EXPECT_EQ(answer.get(), pattern(1000));
  work.reset();
  EXPECT_EQ(blocking.run(), 0u) << "read more than its three pieces there";
}

// A small file whose read fails answers 500 and caches nothing: once the disk reads, the file.
TEST(StaticSite, ASmallFilesFailedReadIs500AndCachesNothing) {
  Site site({});
  const auto fault = site.files.arm({.under = site.dir.path() / "index.html", .operations = storage::reading_files, .code = EIO});
  EXPECT_EQ(site.ask("/").result(), Status::internal_server_error);
  site.files.clear(fault);
  const auto home = site.ask("/");
  EXPECT_EQ(home.result(), Status::ok);
  EXPECT_EQ(home.body(), "<html>home</html>");
}

// A small file once read is served from the cache while it is unchanged: with its opening and its
// reads refused, it is still answered.
TEST(StaticSite, ACachedFileIsServedWithoutReadingTheDisk) {
  Site site({});
  EXPECT_EQ(site.ask("/").body(), "<html>home</html>");
  site.files.arm({.under = site.dir.path() / "index.html", .operations = storage::opening_to_read | storage::reading_files, .code = EIO});
  const auto home = site.ask("/");
  EXPECT_EQ(home.result(), Status::ok);
  EXPECT_EQ(home.body(), "<html>home</html>");
}

// A rewrite of the same size is told by its modification time: a new ETag and the new body, not the
// cached one.
TEST(StaticSite, ARewriteOfTheSameSizeChangesTheEtagAndTheBody) {
  Site site({});
  const auto first = site.ask("/data.bin");
  EXPECT_EQ(first.body(), "raw");
  const auto path = site.dir.path() / "data.bin";
  const auto when = std::filesystem::last_write_time(path);
  write_file(path, "RAW");
  std::filesystem::last_write_time(path, when + 1s);
  const auto second = site.ask("/data.bin");
  EXPECT_EQ(second.body(), "RAW");
  EXPECT_NE(second[bhttp::field::etag], first[bhttp::field::etag]);
  // A file removed is gone at once.
  std::filesystem::remove(path);
  EXPECT_EQ(site.ask("/data.bin").result(), Status::not_found);
}

// --- Compression (TODO/2026-12-15-d5-compression.md, test 9) --------------------------------

const std::string accepts = "Accept-Encoding: gzip\r\n";

StaticSiteOptions compressing() {
  StaticSiteOptions options;
  options.compress.types = {"text/plain"};
  return options;
}

std::string inflated(const std::string& gzip) {
  try {
    const std::vector<uint8_t> bytes(gzip.begin(), gzip.end());
    const auto got = encoding::inflate(bytes, 64 * 1024 * 1024, encoding::Framing::gzip);
    return {got.bytes.begin(), got.bytes.end()};
  } catch (const std::runtime_error& refused) {
    return std::string("not gzip: ") + refused.what();
  }
}

// A small file's form and a streamed one's are one to a client: fields, ranges, preconditions and HEAD.
TEST(StaticSite, AFileIsSentAsGzipToWhoAcceptsIt) {
  auto options = compressing();
  options.cache_file_bytes = 2000;
  Headers extra;
  extra.set(bhttp::field::vary, "Origin");
  Site site(
      options, "/",
      [](const std::filesystem::path& root) {
        write_file(root / "small.txt", pattern(2000));
        write_file(root / "large.txt", pattern(2001));
        write_file(root / "short.txt", pattern(1023));
      },
      extra);
  for (const auto& [path, size] : {std::pair{"/small.txt", size_t{2000}}, std::pair{"/large.txt", size_t{2001}}}) {
    SCOPED_TRACE(path);
    const auto plain = site.ask(path);
    EXPECT_EQ(plain.body(), pattern(size));
    EXPECT_EQ(plain.count(bhttp::field::content_encoding), 0u);
    EXPECT_EQ(plain[bhttp::field::vary], "Origin, Accept-Encoding");
    const std::string own(plain[bhttp::field::etag]);
    const auto tag = own.substr(0, own.size() - 1) + "-gzip-" + encoding::zlib_library_version() + "-6\"";
    for (int time = 0; time < 2; ++time) {
      const auto got = site.ask(path, accepts);
      EXPECT_EQ(got.result(), Status::ok);
      EXPECT_EQ(got[bhttp::field::content_encoding], "gzip");
      EXPECT_EQ(got[bhttp::field::content_type], "text/plain; charset=utf-8");
      EXPECT_EQ(got[bhttp::field::etag], tag);
      EXPECT_EQ(got[bhttp::field::vary], "Origin, Accept-Encoding");
      EXPECT_EQ(inflated(got.body()), pattern(size));
      const auto part = site.ask(path, accepts + "Range: bytes=3-9\r\n");
      EXPECT_EQ(part.result(), Status::partial_content);
      EXPECT_EQ(part.body(), got.body().substr(3, 7));
    }
    EXPECT_EQ(site.ask(path, accepts + "If-Match: " + own + "\r\n").result(), Status::precondition_failed);
    EXPECT_EQ(site.ask(path, accepts + "If-None-Match: " + own + "\r\n").result(), Status::ok);
    // What sends no body opens no file.
    site.files.arm({.under = site.dir.path() / (path + 1), .operations = storage::reading_files, .code = EIO});
    const auto head = site.ask(path, accepts, "HEAD");
    EXPECT_EQ(head.result(), Status::ok);
    EXPECT_EQ(head[bhttp::field::etag], tag);
    EXPECT_EQ(head[bhttp::field::content_encoding], "gzip");
    EXPECT_EQ(head.count(bhttp::field::content_length), 0u);
    const auto same = site.ask(path, accepts + "If-None-Match: " + tag + "\r\n");
    EXPECT_EQ(same.result(), Status::not_modified);
    EXPECT_EQ(same[bhttp::field::etag], tag);
    EXPECT_EQ(same[bhttp::field::vary], "Origin, Accept-Encoding");
  }
  for (const std::string path : {"/short.txt", "/"}) {
    const auto got = site.ask(path, accepts);
    EXPECT_EQ(got.count(bhttp::field::content_encoding), 0u) << path;
    EXPECT_EQ(got[bhttp::field::vary], "Origin") << path;
  }
}

// The cache has no room for the plain form here, so it is the gzip one that answers with the disk refusing.
TEST(StaticSite, TheGzipFormOfASmallFileIsCached) {
  auto options = compressing();
  options.cache_bytes = 1500;
  Site site(options, "/", [](const std::filesystem::path& root) { write_file(root / "small.txt", pattern(2000)); });
  const auto first = site.ask("/small.txt", accepts).body();
  EXPECT_EQ(inflated(first), pattern(2000));
  site.files.arm({.under = site.dir.path() / "small.txt", .operations = storage::opening_to_read | storage::reading_files, .code = EIO});
  EXPECT_EQ(site.ask("/small.txt", accepts).body(), first);
  EXPECT_EQ(site.ask("/small.txt").result(), Status::internal_server_error);
}

TEST(StaticSite, TheCachesBoundCountsBothForms) {
  const auto with = [](uint64_t cache_bytes) {
    auto options = compressing();
    options.cache_bytes = cache_bytes;
    return std::make_unique<Site>(options, "/", [](const std::filesystem::path& root) { write_file(root / "small.txt", pattern(2000)); });
  };
  const auto size = with(1 << 20)->ask("/small.txt", accepts).body().size();
  for (const bool room : {true, false}) {
    SCOPED_TRACE(room);
    const auto site = with(2000 + size - (room ? 0 : 1));
    site->ask("/small.txt", accepts);
    site->files.arm({.under = site->dir.path() / "small.txt", .operations = storage::opening_to_read | storage::reading_files, .code = EIO});
    // The one used longest ago goes.
    EXPECT_EQ(site->ask("/small.txt", accepts).result(), Status::ok);
    EXPECT_EQ(site->ask("/small.txt").result(), room ? Status::ok : Status::internal_server_error);
  }
}

TEST(StaticSite, AChangedFileIsCompressedAnew) {
  Site site(compressing(), "/", [](const std::filesystem::path& root) { write_file(root / "small.txt", pattern(2000)); });
  const auto first = site.ask("/small.txt", accepts);
  const auto path = site.dir.path() / "small.txt";
  const auto when = std::filesystem::last_write_time(path);
  write_file(path, std::string(2000, 'x'));
  std::filesystem::last_write_time(path, when + 1s);
  const auto second = site.ask("/small.txt", accepts);
  EXPECT_EQ(inflated(second.body()), std::string(2000, 'x'));
  EXPECT_NE(second[bhttp::field::etag], first[bhttp::field::etag]);
}

TEST(StaticSite, ALevelThatIsNotOneIsRefusedAsTheSiteIsMade) {
  for (const int level : {-1, 10}) {
    auto options = compressing();
    options.compress.level = level;
    EXPECT_THROW(Site site(options), std::invalid_argument) << level;
  }
}

// The listing is what may be served: a file added is served after reload(), and a reload that fails
// keeps the listing it had.
TEST(StaticSite, AReloadServesANewFileAndAFailedOneKeepsTheOld) {
  Site site({});
  write_file(site.dir.path() / "new.txt", "new");
  EXPECT_EQ(site.ask("/new.txt").result(), Status::not_found);
  site.site->reload();
  EXPECT_EQ(site.ask("/new.txt").body(), "new");
  EXPECT_EQ(site.site->files(), 5u);
  write_file(site.dir.path() / "later.txt", "later");
  const auto fault = site.files.arm({.under = site.dir.path(), .operations = storage::listing, .code = EACCES});
  EXPECT_THROW(site.site->reload(), std::runtime_error);
  EXPECT_EQ(site.ask("/new.txt").body(), "new");
  EXPECT_EQ(site.ask("/later.txt").result(), Status::not_found);
  site.files.clear(fault);
}

// A symbolic link to a file is served, as a file; one to a directory is not followed.
TEST(StaticSite, ALinkedFileIsServedAndALinkedDirectoryIsNot) {
  Site site({}, "/", [](const std::filesystem::path& root) {
    std::filesystem::create_symlink(root / "data.bin", root / "link.bin");
    std::filesystem::create_directory_symlink(root / "docs", root / "docs-link");
  });
  EXPECT_EQ(site.ask("/link.bin").body(), "raw");
  EXPECT_EQ(site.ask("/docs-link/index.html").result(), Status::not_found);
  EXPECT_EQ(site.ask("/docs-link").result(), Status::not_found);
}

}  // namespace
}  // namespace dannan::http
