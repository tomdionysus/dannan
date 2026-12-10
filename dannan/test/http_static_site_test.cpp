//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A static site (0.13.0, item 24, the dashboards): loaded once and bounded, a type by extension, a
// strong ETag and 304, immutable assets, an index for a directory, and a single-page app's
// fallback when asked.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

#include "dannan/http/static_site.h"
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

struct Site {
  test::TempDir dir;
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work{io.get_executor()};
  std::thread thread;
  std::unique_ptr<listen::StreamListener> listener;
  std::unique_ptr<Server> server;

  explicit Site(StaticSiteOptions options, const std::string& mount = "/") {
    write_file(dir.path() / "index.html", "<html>home</html>");
    write_file(dir.path() / "assets" / "app.3f2a.js", "console.log(1)");
    write_file(dir.path() / "docs" / "index.html", "<html>docs</html>");
    write_file(dir.path() / "data.bin", "raw");
    options.root = dir.path();
    StaticSite site(std::move(options));
    Router router;
    site.add_routes(router, mount);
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
    asio::io_context client;
    tcp::socket socket(client);
    socket.connect({asio::ip::make_address("127.0.0.1"), listener->port()});
    const auto text = method + " " + target + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n" + more + "\r\n";
    asio::write(socket, asio::buffer(text));
    boost::beast::flat_buffer buffer;
    bhttp::response_parser<bhttp::string_body> parser;
    parser.skip(method == "HEAD");
    bhttp::read(socket, buffer, parser);
    return parser.release();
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

TEST(StaticSite, ItsBoundsAreHeldAtLoad) {
  test::TempDir dir;
  write_file(dir.path() / "a.txt", "aaaa");
  write_file(dir.path() / "b.txt", "bbbb");
  StaticSiteOptions few;
  few.root = dir.path();
  few.max_files = 1;
  EXPECT_THROW(StaticSite{few}, std::runtime_error);
  StaticSiteOptions small;
  small.root = dir.path();
  small.max_bytes = 6;
  EXPECT_THROW(StaticSite{small}, std::runtime_error);
  StaticSiteOptions fits;
  fits.root = dir.path();
  const StaticSite site(fits);
  EXPECT_EQ(site.files(), 2u);
  EXPECT_EQ(site.bytes(), 8u);
  StaticSiteOptions none;
  none.root = dir.path() / "absent";
  EXPECT_THROW(StaticSite{none}, std::runtime_error);
}

}  // namespace
}  // namespace dannan::http
