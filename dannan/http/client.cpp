//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/http/client.h"

#include <algorithm>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/error.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <cctype>
#include <stdexcept>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"
#include "dannan/http/carried_stream.h"
#include "dannan/http/head.h"
#include "dannan/listen/beast.h"

namespace dannan::http {

namespace asio = boost::asio;
namespace bhttp = boost::beast::http;
using contract::Fault;

Url parse_url(std::string_view url) {
  Url out;
  const auto colon = url.find("://");
  if (colon == std::string_view::npos) throw std::invalid_argument("a URL names its scheme: " + std::string(url));
  for (const char c : url.substr(0, colon)) out.scheme += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (out.scheme != "http" && out.scheme != "https") throw std::invalid_argument("a URL's scheme is http or https: " + std::string(url));
  auto rest = url.substr(colon + 3);
  const auto slash = rest.find_first_of("/?#");
  auto authority = rest.substr(0, slash);
  auto target = slash == std::string_view::npos ? std::string_view() : rest.substr(slash);
  if (const auto fragment = target.find('#'); fragment != std::string_view::npos) target = target.substr(0, fragment);
  if (authority.find('@') != std::string_view::npos) throw std::invalid_argument("a URL with user information is refused: a credential goes in a field");
  std::string_view port;
  if (!authority.empty() && authority.front() == '[') {
    const auto close = authority.find(']');
    if (close == std::string_view::npos) throw std::invalid_argument("a URL's IPv6 host is not closed: " + std::string(url));
    out.host = std::string(authority.substr(1, close - 1));
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') throw std::invalid_argument("a URL's port follows a colon: " + std::string(url));
      port = authority.substr(close + 2);
    }
  } else {
    const auto at = authority.rfind(':');
    out.host = std::string(authority.substr(0, at));
    if (at != std::string_view::npos) port = authority.substr(at + 1);
  }
  if (out.host.empty()) throw std::invalid_argument("a URL names its host: " + std::string(url));
  if (port.empty()) {
    out.port = out.scheme == "https" ? 443 : 80;
  } else {
    uint32_t value = 0;
    for (const char c : port) {
      if (c < '0' || c > '9' || value > 65535) throw std::invalid_argument("a URL's port is a number from 1 to 65535: " + std::string(url));
      value = value * 10 + static_cast<uint32_t>(c - '0');
    }
    if (value == 0 || value > 65535) throw std::invalid_argument("a URL's port is a number from 1 to 65535: " + std::string(url));
    out.port = static_cast<uint16_t>(value);
  }
  out.target = target.empty() ? "/" : std::string(target);
  if (out.target.front() == '?') out.target.insert(out.target.begin(), '/');
  return out;
}

std::string resolve_url(const Url& base, std::string_view location) {
  if (location.find("://") != std::string_view::npos) {
    (void)parse_url(location);
    return std::string(location);
  }
  const auto host = base.host.find(':') != std::string::npos ? "[" + base.host + "]" : base.host;
  const bool default_port = (base.scheme == "https" && base.port == 443) || (base.scheme == "http" && base.port == 80);
  const auto origin = base.scheme + "://" + host + (default_port ? "" : ":" + std::to_string(base.port));
  if (location.starts_with("//")) return base.scheme + ":" + std::string(location);
  if (location.starts_with("/")) return origin + std::string(location);
  // Relative to the base's directory.
  auto directory = base.target.substr(0, base.target.find('?'));
  directory = directory.substr(0, directory.rfind('/') + 1);
  return origin + directory + std::string(location);
}

struct Client::Core {
  asio::any_io_executor executor;
  dns::Resolver& resolver;
  ClientOptions options;
  const contract::TimeSource* time;
  std::unique_ptr<listen::StreamConnector> connector;
  contract::Mutex mutex;
  // The connections handed over to another protocol, ended as the client goes.
  std::vector<std::weak_ptr<detail::CarriedStream>> carried DANNAN_GUARDED_BY(mutex);
  bool gone DANNAN_GUARDED_BY(mutex) = false;

  // False once the client has gone.
  bool carry(const std::shared_ptr<detail::CarriedStream>& stream) {
    contract::Lock lock(mutex);
    if (gone) return false;
    std::erase_if(carried, [](const auto& each) { return each.expired(); });
    carried.push_back(stream);
    return true;
  }
  void end_carried() {
    std::vector<std::weak_ptr<detail::CarriedStream>> ending;
    {
      contract::Lock lock(mutex);
      gone = true;
      ending.swap(carried);
    }
    for (const auto& each : ending)
      if (const auto live = each.lock()) live->end("the HTTP client has gone");
  }

  Core(asio::any_io_executor e, dns::Resolver& r, ClientOptions o, const contract::TimeSource* t)
      : executor(std::move(e)), resolver(r), options(std::move(o)), time(t) {}
};

namespace {

using Done = std::function<void(contract::Outcome<ClientUpgrade>)>;

// The change of protocol an exchange asks for, and the executor of the stream it may be given.
struct Asked {
  std::string protocol;
  asio::any_io_executor caller;
};

// RFC 9110 5.6.2.
bool is_token(std::string_view text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
  });
}

// RFC 9110 7.8: a name, and a version after a slash if it has one.
bool is_protocol(std::string_view text) {
  const auto slash = text.find('/');
  return is_token(text.substr(0, slash)) && (slash == std::string_view::npos || is_token(text.substr(slash + 1)));
}

// One exchange, redirects included, on a strand of its own. Holds itself through each step.
struct Exchanging : std::enable_shared_from_this<Exchanging> {
  std::shared_ptr<Client::Core> core;
  asio::strand<asio::any_io_executor> strand;
  ClientRequest request;
  std::optional<Asked> asked;
  Url url;
  contract::TimePoint until;
  Done done;
  uint32_t hops = 0;
  bool finished = false;
  std::shared_ptr<contract::TimeWait> deadline;
  std::vector<asio::ip::address> addresses;
  size_t next_address = 0;
  std::string last_why;
  std::shared_ptr<listen::Stream> stream;
  std::shared_ptr<bhttp::request<bhttp::string_body>> message;
  boost::beast::flat_buffer buffer;
  std::optional<bhttp::response_parser<bhttp::string_body>> parser;

  Exchanging(std::shared_ptr<Client::Core> c, ClientRequest r, std::optional<Asked> a, contract::TimePoint u, Done d)
      : core(std::move(c)), strand(asio::make_strand(core->executor)), request(std::move(r)), asked(std::move(a)), until(u), done(std::move(d)) {}

  std::chrono::milliseconds left() const {
    return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->time->now()));
  }

  void finish(contract::Outcome<ClientUpgrade> out) {
    if (finished) return;
    finished = true;
    if (deadline) deadline->cancel();
    if (stream) stream->close();
    done(std::move(out));
  }
  void fail(Fault fault, std::string why) { finish(contract::Outcome<ClientUpgrade>::failure(fault, std::move(why))); }

  void start() {
    deadline = contract::TimeWait::start(strand, *core->time, until, [weak = weak_from_this()] {
      const auto self = weak.lock();
      if (!self || self->finished) return;
      if (self->stream) self->stream->abort();
      self->fail(Fault::timed_out, "no answer from " + self->url.host + " before the deadline" + (self->last_why.empty() ? "" : ": " + self->last_why));
    });
    asio::post(strand, [self = shared_from_this()] { self->begin(); });
  }

  void begin() {
    if (finished) return;
    try {
      url = parse_url(request.url);
    } catch (const std::invalid_argument& why) {
      return fail(Fault::invalid, why.what());
    }
    core->resolver.addresses(url.host, left(), strand, [self = shared_from_this()](dns::Answer answer) { self->resolved(std::move(answer)); });
  }

  void resolved(dns::Answer answer) {
    if (finished) return;
    switch (answer.status) {
      case dns::Status::answered:
        break;
      case dns::Status::no_such_name:
      case dns::Status::no_data:
        return fail(Fault::not_found, "no address for " + url.host + (answer.why.empty() ? "" : ": " + answer.why));
      case dns::Status::timed_out:
        return fail(Fault::timed_out, "looking " + url.host + " up timed out");
      default:
        return fail(Fault::unavailable, "looking " + url.host + " up failed: " + answer.why);
    }
    addresses.clear();
    for (const auto& record : answer.records) {
      const auto address = listen::unmapped(std::get<asio::ip::address>(record.data));
      if (!listen::within(core->options.refused, address)) addresses.push_back(address);
    }
    if (addresses.empty()) return fail(Fault::refused, "every address of " + url.host + " is refused by the address filter");
    next_address = 0;
    dial();
  }

  void dial() {
    if (finished) return;
    if (next_address >= addresses.size()) return fail(Fault::unavailable, "no address of " + url.host + " answered: " + last_why);
    const auto address = addresses[next_address++];
    std::optional<listen::ClientTls> tls;
    if (url.scheme == "https") {
      tls = core->options.tls;
      if (tls->server_name.empty()) tls->server_name = url.host;
    }
    core->connector->connect(strand, address.to_string(), url.port, std::move(tls), left(),
                             [self = shared_from_this(), address](std::shared_ptr<listen::Stream> connected, std::string why) {
                               if (self->finished) {
                                 if (connected) connected->close();
                                 return;
                               }
                               if (!connected) {
                                 self->last_why = address.to_string() + ": " + why;
                                 return self->dial();
                               }
                               self->stream = std::move(connected);
                               self->write();
                             });
  }

  void write() {
    message = std::make_shared<bhttp::request<bhttp::string_body>>(request.method, url.target, 11);
    for (const auto& field : request.headers) message->insert(field.name_string(), field.value());
    const bool default_port = (url.scheme == "https" && url.port == 443) || (url.scheme == "http" && url.port == 80);
    const auto host = url.host.find(':') != std::string::npos ? "[" + url.host + "]" : url.host;
    message->set(bhttp::field::host, default_port ? host : host + ":" + std::to_string(url.port));
    if (asked) {
      message->set(bhttp::field::connection, "Upgrade");
      message->set(bhttp::field::upgrade, asked->protocol);
    } else {
      message->keep_alive(false);
    }
    message->body() = request.body;
    if (!request.body.empty() || request.method == Verb::post || request.method == Verb::put || request.method == Verb::patch) message->prepare_payload();
    buffer.clear();
    bhttp::async_write(*stream, *message, asio::bind_executor(strand, [self = shared_from_this()](boost::beast::error_code error, size_t) {
      if (self->finished) return;
      if (error) return self->fail(Fault::unavailable, "sending to " + self->url.host + " failed: " + error.message());
      self->read();
    }));
  }

  void read() {
    parser.emplace();
    if (core->options.answer_limit)
      parser->body_limit(*core->options.answer_limit);
    else
      parser->body_limit(boost::none);
    if (request.method == Verb::head) parser->skip(true);
    bhttp::async_read(*stream, buffer, *parser, asio::bind_executor(strand, [self = shared_from_this()](boost::beast::error_code error, size_t) {
      if (self->finished) return;
      if (error == bhttp::error::body_limit) return self->fail(Fault::invalid, "the answer from " + self->url.host + " is past the answer limit");
      if (error && error.category() == bhttp::make_error_code(bhttp::error::body_limit).category())
        return self->fail(Fault::invalid, "the answer from " + self->url.host + " does not parse: " + error.message());
      if (error) return self->fail(Fault::unavailable, "reading from " + self->url.host + " failed: " + error.message());
      self->answered();
    }));
  }

  void answered() {
    auto response = parser->release();
    const auto status = response.result_int();
    // An interim answer: the final one follows on the same connection (RFC 9110 15.2).
    if (status >= 100 && status < 200 && status != 101) return read();
    std::shared_ptr<UpgradedStream> changed;
    if (status == 101) {
      if (!asked) return fail(Fault::invalid, url.host + " changed protocol and was not asked to");
      const auto named = detail::field_values(response, "Upgrade");
      if (named.size() != 1 || !detail::names(detail::list_items(asked->protocol), named.front()))
        return fail(Fault::invalid, url.host + " did not change to one of the protocols it was asked for: " + asked->protocol);
      const auto carried =
          std::make_shared<detail::CarriedStream>(stream, *core->time, asked->caller, named.front(), boost::beast::buffers_to_string(buffer.data()), nullptr);
      if (!core->carry(carried)) return fail(Fault::unavailable, "the HTTP client has gone");
      changed = carried->open();
      // The new protocol's from here: the end of the exchange does not close it.
      stream.reset();
    }
    const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    const std::string location(response[bhttp::field::location]);
    if (redirect && !location.empty() && hops < core->options.redirects) {
      std::string next;
      try {
        next = resolve_url(url, location);
      } catch (const std::invalid_argument& why) {
        return fail(Fault::invalid, std::string("a redirect to an unusable URL: ") + why.what());
      }
      ++hops;
      if (status == 303 || ((status == 301 || status == 302) && request.method != Verb::get && request.method != Verb::head)) {
        request.method = Verb::get;
        request.body.clear();
        request.headers.erase(bhttp::field::content_length);
        request.headers.erase(bhttp::field::content_type);
      }
      request.url = std::move(next);
      stream->close();
      stream.reset();
      return asio::post(strand, [self = shared_from_this()] { self->begin(); });
    }
    ClientUpgrade out;
    out.response.status = status;
    out.response.headers = std::move(response.base());
    out.response.body = std::move(response.body());
    out.response.url = request.url;
    out.stream = std::move(changed);
    finish(contract::Outcome<ClientUpgrade>::success(std::move(out)));
  }
};

}  // namespace

Client::Client(asio::any_io_executor executor, dns::Resolver& resolver, const contract::TimeSource* time, ClientOptions options)
    : _core(std::make_shared<Core>(executor, resolver, std::move(options), time)) {
  listen::ConnectorConfig config;
  config.name = "http-client";
  // Each exchange passes a strand of its own, which its connection shares: one that has changed
  // protocol is told why it ends before the connector closes it.
  config.strand_per_stream = false;
  _core->connector = std::make_unique<listen::StreamConnector>(executor, std::move(config), time);
}

Client::~Client() {
  _core->end_carried();
  _core->connector->close_all();
}

void Client::send(ClientRequest request, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                  std::function<void(contract::Outcome<ClientResponse>)> done) {
  using Out = contract::Outcome<ClientResponse>;
  const auto answer = [executor, done = std::move(done)](contract::Outcome<ClientUpgrade> out) {
    contract::answer_now<Out>(executor, done, out.ok() ? Out::success(std::move(out.value.response)) : Out::from(out));
  };
  std::make_shared<Exchanging>(_core, std::move(request), std::nullopt, _core->time->now() + deadline, answer)->start();
}

void Client::upgrade(ClientRequest request, std::string protocol, std::chrono::milliseconds deadline, asio::any_io_executor executor,
                     std::function<void(contract::Outcome<ClientUpgrade>)> done) {
  using Out = contract::Outcome<ClientUpgrade>;
  const auto offered = detail::list_items(protocol);
  if (!std::all_of(offered.begin(), offered.end(), is_protocol))
    return contract::answer_now<Out>(executor, std::move(done), Out::failure(Fault::invalid, "an upgrade names the protocols it asks for"));
  const auto answer = [executor, done = std::move(done)](Out out) { contract::answer_now<Out>(executor, done, std::move(out)); };
  std::make_shared<Exchanging>(_core, std::move(request), Asked{std::move(protocol), executor}, _core->time->now() + deadline, answer)->start();
}

}  // namespace dannan::http
