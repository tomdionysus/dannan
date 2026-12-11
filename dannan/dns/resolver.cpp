//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/dns/resolver.h"

#include <algorithm>
#include <array>
#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/write.hpp>
#include <list>
#include <map>
#include <mutex>
#include <sstream>

#include "dannan/contract/time_wait.h"

namespace dannan::dns {

namespace asio = boost::asio;
using udp = asio::ip::udp;
using tcp = asio::ip::tcp;

const char* status_name(Status status) noexcept {
  switch (status) {
    case Status::answered:
      return "answered";
    case Status::no_such_name:
      return "no_such_name";
    case Status::no_data:
      return "no_data";
    case Status::unavailable:
      return "unavailable";
    case Status::timed_out:
      return "timed_out";
    case Status::malformed:
      return "malformed";
  }
  return "unknown";
}

ResolverOptions read_resolv_conf(const std::string& text, ResolverOptions base) {
  std::istringstream lines(text);
  std::string line;
  std::vector<udp::endpoint> servers;
  std::vector<std::string> search;
  bool searched = false;
  while (std::getline(lines, line)) {
    if (const auto hash = line.find_first_of("#;"); hash != std::string::npos) line.resize(hash);
    std::istringstream words(line);
    std::string keyword;
    if (!(words >> keyword)) continue;
    if (keyword == "nameserver") {
      std::string address;
      if (!(words >> address)) continue;
      // A scoped IPv6 address ("fe80::1%eth0") is taken by asio as it is.
      boost::system::error_code error;
      const auto parsed = asio::ip::make_address(address, error);
      if (!error) servers.emplace_back(parsed, 53);
    } else if (keyword == "search" || keyword == "domain") {
      // The last of search and domain wins, as resolv.conf(5) says.
      search.clear();
      searched = true;
      std::string domain;
      while (words >> domain) search.push_back(canonical(domain));
    } else if (keyword == "options") {
      std::string option;
      while (words >> option) {
        const auto colon = option.find(':');
        if (colon == std::string::npos) continue;
        const auto name = option.substr(0, colon);
        uint32_t value = 0;
        try {
          value = static_cast<uint32_t>(std::stoul(option.substr(colon + 1)));
        } catch (const std::exception&) {
          continue;
        }
        // resolv.conf(5)'s caps: ndots 15, timeout 30 s, attempts 5.
        if (name == "ndots") base.ndots = std::min<uint32_t>(value, 15);
        if (name == "timeout") base.try_timeout = std::chrono::seconds(std::clamp<uint32_t>(value, 1, 30));
        if (name == "attempts") base.attempts = std::clamp<uint32_t>(value, 1, 5);
      }
    }
  }
  if (base.servers.empty()) base.servers = std::move(servers);
  if (base.search.empty() && searched) base.search = std::move(search);
  return base;
}

namespace {

// One name and type, asked of the servers in turn: how it ended, and the reply when one was taken.
struct Asked {
  Status status = Status::unavailable;
  std::optional<Message> reply;
  std::string why;
};

uint32_t least_ttl(const std::vector<Record>& records) {
  uint32_t out = UINT32_MAX;
  for (const auto& record : records) out = std::min(out, record.ttl);
  return out == UINT32_MAX ? 0 : out;
}

}  // namespace

struct Resolver::Core : std::enable_shared_from_this<Core> {
  asio::any_io_executor executor;
  ResolverOptions options;
  std::mutex mutex;
  bool closed = false;
  // The cache, most recently used first, and its index.
  struct Cached {
    std::string key;
    Answer answer;
    contract::TimePoint expires;
  };
  std::list<Cached> lru;
  std::map<std::string, std::list<Cached>::iterator> index;

  uint16_t fresh_id() {
    std::array<uint8_t, 2> drawn{};
    options.entropy->fill(drawn);
    return static_cast<uint16_t>((drawn[0] << 8) | drawn[1]);
  }

  std::optional<Answer> cached(const std::string& key) {
    std::lock_guard lock(mutex);
    const auto found = index.find(key);
    if (found == index.end()) return std::nullopt;
    if (options.time->now() >= found->second->expires) {
      lru.erase(found->second);
      index.erase(found);
      return std::nullopt;
    }
    lru.splice(lru.begin(), lru, found->second);
    auto out = found->second->answer;
    out.from_cache = true;
    // A record's TTL as it stands now.
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(found->second->expires - options.time->now()).count();
    for (auto& record : out.records) record.ttl = std::min<uint32_t>(record.ttl, static_cast<uint32_t>(std::max<int64_t>(left, 0)));
    return out;
  }

  void keep(const std::string& key, const Answer& answer, std::chrono::seconds life) {
    if (options.cache_entries == 0 || life.count() <= 0) return;
    std::lock_guard lock(mutex);
    if (const auto found = index.find(key); found != index.end()) {
      lru.erase(found->second);
      index.erase(found);
    }
    while (lru.size() >= options.cache_entries) {
      index.erase(lru.back().key);
      lru.pop_back();
    }
    lru.push_front({key, answer, options.time->now() + life});
    index[key] = lru.begin();
  }
};

namespace {

// One ask of one name and type, every server in turn for `attempts` rounds, on a strand. Holds
// itself through each socket's completion.
struct Ask : std::enable_shared_from_this<Ask> {
  std::shared_ptr<Resolver::Core> core;
  asio::strand<asio::any_io_executor> strand;
  std::string name;
  Type type;
  contract::TimePoint until;
  std::function<void(Asked)> done;
  std::vector<uint8_t> query;
  uint16_t id = 0;
  size_t server = 0;
  uint32_t round = 0;
  size_t tried = 0;
  size_t malformed = 0;
  std::string why;
  bool finished = false;
  // The try in flight: its sockets and its wait. A new try bumps `generation`, so a late
  // completion of an old one is known.
  uint64_t generation = 0;
  std::unique_ptr<udp::socket> datagram;
  std::unique_ptr<tcp::socket> stream;
  std::shared_ptr<contract::TimeWait> wait;
  std::array<uint8_t, 4096> buffer{};
  udp::endpoint from;
  std::vector<uint8_t> tcp_reply;
  std::array<uint8_t, 2> tcp_length{};

  Ask(std::shared_ptr<Resolver::Core> c, std::string n, Type t, contract::TimePoint u, std::function<void(Asked)> d)
      : core(std::move(c)), strand(asio::make_strand(core->executor)), name(std::move(n)), type(t), until(u), done(std::move(d)) {}

  void start() {
    asio::post(strand, [self = shared_from_this()] { self->next(); });
  }

  void close_try() {
    boost::system::error_code ignored;
    if (datagram) datagram->close(ignored);
    if (stream) stream->close(ignored);
    if (wait) wait->cancel();
  }

  void finish(Asked asked) {
    if (finished) return;
    finished = true;
    close_try();
    done(std::move(asked));
  }

  // The next server, or the end.
  void next() {
    if (finished) return;
    const auto now = core->options.time->now();
    if (now >= until) return finish({Status::timed_out, std::nullopt, "no answer for " + name + " before the deadline" + (why.empty() ? "" : ": " + why)});
    if (server >= core->options.servers.size()) {
      server = 0;
      ++round;
    }
    if (round >= core->options.attempts || core->options.servers.empty()) {
      if (malformed > 0 && malformed == tried) return finish({Status::malformed, std::nullopt, why});
      return finish({Status::unavailable, std::nullopt, why.empty() ? "no server answered" : why});
    }
    const auto& endpoint = core->options.servers[server++];
    ++tried;
    id = core->fresh_id();
    query = encode_query(id, name, type);
    ++generation;
    close_try();
    // Fresh socket, fresh source port.
    datagram = std::make_unique<udp::socket>(strand);
    boost::system::error_code error;
    datagram->open(endpoint.protocol(), error);
    if (error) {
      why = endpoint.address().to_string() + ": " + error.message();
      return next();
    }
    // A try cut short by the caller's deadline ends the lookup there: it is timed out, not one
    // more server failed.
    const bool last = until - now <= core->options.try_timeout;
    const auto at = last ? until : now + core->options.try_timeout;
    wait = contract::TimeWait::start(strand, *core->options.time, at, [self = shared_from_this(), attempt = generation, endpoint, last] {
      if (self->finished || attempt != self->generation) return;
      self->why = endpoint.address().to_string() + " did not answer in time";
      if (last) return self->finish({Status::timed_out, std::nullopt, "no answer for " + self->name + " before the deadline: " + self->why});
      self->next();
    });
    datagram->async_send_to(asio::buffer(query), endpoint,
                            [self = shared_from_this(), attempt = generation, endpoint](const boost::system::error_code& sent, size_t) {
                              if (self->finished || attempt != self->generation) return;
                              if (sent) {
                                self->why = endpoint.address().to_string() + ": " + sent.message();
                                return self->next();
                              }
                              self->receive(endpoint, attempt);
                            });
  }

  void receive(udp::endpoint endpoint, uint64_t generation_) {
    datagram->async_receive_from(asio::buffer(buffer), from,
                                 [self = shared_from_this(), endpoint, generation_](const boost::system::error_code& error, size_t size) {
                                   if (self->finished || generation_ != self->generation) return;
                                   if (error) {
                                     self->why = endpoint.address().to_string() + ": " + error.message();
                                     return self->next();
                                   }
                                   // Only the server asked may answer (RFC 5452): anything else is ignored.
                                   if (self->from != endpoint) return self->receive(endpoint, generation_);
                                   self->judge(std::span(self->buffer.data(), size), endpoint, generation_, false);
                                 });
  }

  void judge(std::span<const uint8_t> bytes, udp::endpoint endpoint, uint64_t generation_, bool over_tcp) {
    Message reply;
    try {
      reply = decode_message(bytes);
    } catch (const WireError& error) {
      // A reply that is not the one asked for is ignored over UDP; over TCP it ends the try.
      if (!over_tcp) {
        if (bytes.size() >= 2 && ((bytes[0] << 8) | bytes[1]) != id) return receive(endpoint, generation_);
      }
      ++malformed;
      why = endpoint.address().to_string() + ": " + error.what();
      return next();
    }
    if (!reply.response || reply.id != id || reply.question != canonical(name) || reply.question_type != type) {
      if (over_tcp) {
        ++malformed;
        why = endpoint.address().to_string() + ": a reply to another question";
        return next();
      }
      return receive(endpoint, generation_);
    }
    if (reply.truncated && !over_tcp) return ask_tcp(endpoint);
    const auto rcode = static_cast<Rcode>(reply.rcode);
    if (rcode == Rcode::no_error) return finish({Status::answered, std::move(reply), {}});
    if (rcode == Rcode::name_error) return finish({Status::no_such_name, std::move(reply), {}});
    why = endpoint.address().to_string() + " answered rcode " + std::to_string(reply.rcode);
    next();
  }

  void ask_tcp(udp::endpoint endpoint) {
    const auto generation_ = ++generation;
    boost::system::error_code ignored;
    datagram->close(ignored);
    stream = std::make_unique<tcp::socket>(strand);
    const tcp::endpoint target(endpoint.address(), endpoint.port());
    auto framed = std::make_shared<std::vector<uint8_t>>();
    framed->push_back(static_cast<uint8_t>(query.size() >> 8));
    framed->push_back(static_cast<uint8_t>(query.size()));
    framed->insert(framed->end(), query.begin(), query.end());
    stream->async_connect(target, [self = shared_from_this(), endpoint, generation_, framed](const boost::system::error_code& error) {
      if (self->finished || generation_ != self->generation) return;
      if (error) {
        self->why = endpoint.address().to_string() + " over TCP: " + error.message();
        return self->next();
      }
      asio::async_write(*self->stream, asio::buffer(*framed), [self, endpoint, generation_, framed](const boost::system::error_code& wrote, size_t) {
        if (self->finished || generation_ != self->generation) return;
        if (wrote) {
          self->why = endpoint.address().to_string() + " over TCP: " + wrote.message();
          return self->next();
        }
        asio::async_read(*self->stream, asio::buffer(self->tcp_length), [self, endpoint, generation_](const boost::system::error_code& read, size_t) {
          if (self->finished || generation_ != self->generation) return;
          if (read) {
            self->why = endpoint.address().to_string() + " over TCP: " + read.message();
            return self->next();
          }
          self->tcp_reply.resize((size_t{self->tcp_length[0]} << 8) | self->tcp_length[1]);
          asio::async_read(*self->stream, asio::buffer(self->tcp_reply), [self, endpoint, generation_](const boost::system::error_code& body, size_t) {
            if (self->finished || generation_ != self->generation) return;
            if (body) {
              self->why = endpoint.address().to_string() + " over TCP: " + body.message();
              return self->next();
            }
            self->judge(self->tcp_reply, endpoint, generation_, true);
          });
        });
      });
    });
  }
};

// One name and type as the caller asked: search domains, CNAMEs and the cache, on top of Ask.
struct Lookup : std::enable_shared_from_this<Lookup> {
  std::shared_ptr<Resolver::Core> core;
  Type type;
  contract::TimePoint until;
  std::function<void(Answer)> done;
  std::vector<std::string> candidates;
  size_t candidate = 0;
  std::string current;
  uint32_t chased = 0;
  Answer last;

  void begin(const std::string& name) {
    const auto clean = canonical(name);
    const bool absolute = !name.empty() && name.back() == '.';
    const auto dots = static_cast<uint32_t>(std::count(clean.begin(), clean.end(), '.'));
    if (absolute || core->options.search.empty()) {
      candidates = {clean};
    } else {
      std::vector<std::string> searched;
      for (const auto& domain : core->options.search) searched.push_back(clean + "." + domain);
      if (dots >= core->options.ndots) candidates.push_back(clean);
      candidates.insert(candidates.end(), searched.begin(), searched.end());
      if (dots < core->options.ndots) candidates.push_back(clean);
    }
    try_candidate();
  }

  void try_candidate() {
    current = candidates[candidate];
    chased = 0;
    ask(current);
  }

  static std::string key(const std::string& name, Type type) { return name + "/" + std::to_string(static_cast<uint16_t>(type)); }

  void ask(const std::string& name) {
    if (auto hit = core->cached(key(name, type))) return settled(std::move(*hit), name);
    auto self = shared_from_this();
    std::make_shared<Ask>(core, name, type, until, [self, name](Asked asked) { self->asked(std::move(asked), name); })->start();
  }

  void asked(Asked asked, const std::string& name) {
    Answer answer;
    answer.status = asked.status;
    answer.why = asked.why;
    std::chrono::seconds life{0};
    std::string target;
    if (asked.reply && (asked.status == Status::answered || asked.status == Status::no_such_name)) {
      const auto& reply = *asked.reply;
      // Follow CNAMEs within the reply, then take the type's records at the end of the chain.
      std::string at = name;
      bool moved = false;
      for (uint32_t hop = 0; hop <= core->options.cname_chain; ++hop) {
        moved = false;
        for (const auto& record : reply.answers)
          if (record.name == at && record.type == Type::cname && type != Type::cname) {
            at = std::get<std::string>(record.data);
            moved = true;
            break;
          }
        if (!moved) break;
      }
      // Still moving past the bound: a loop, or a chain too long, within the one reply.
      if (moved) {
        Answer looped;
        looped.status = Status::unavailable;
        looped.why = "more than " + std::to_string(core->options.cname_chain) + " CNAMEs from " + name;
        return settled(std::move(looped), name);
      }
      for (const auto& record : reply.answers)
        if (record.name == at && record.type == type) answer.records.push_back(record);
      if (asked.status == Status::answered && answer.records.empty()) {
        if (at != name) {
          target = at;
        } else {
          answer.status = Status::no_data;
        }
      }
      if (!answer.records.empty()) {
        answer.status = Status::answered;
        life = std::min(std::chrono::seconds(least_ttl(answer.records)), core->options.positive_ceiling);
      } else {
        // RFC 2308: a negative answer lives for its SOA's TTL or minimum, the lesser.
        for (const auto& record : reply.authority)
          if (record.type == Type::soa) {
            const auto& soa = std::get<Soa>(record.data);
            life = std::min(std::chrono::seconds(std::min(record.ttl, soa.minimum)), core->options.negative_ceiling);
          }
      }
    }
    if (!target.empty()) {
      // The reply named a CNAME and not its records: ask for the target.
      if (++chased > core->options.cname_chain) {
        Answer looped;
        looped.status = Status::unavailable;
        looped.why = "more than " + std::to_string(core->options.cname_chain) + " CNAMEs from " + current;
        return settled(std::move(looped), name);
      }
      return ask(target);
    }
    if (answer.status == Status::answered || answer.status == Status::no_data || answer.status == Status::no_such_name)
      core->keep(key(name, type), answer, life);
    settled(std::move(answer), name);
  }

  void settled(Answer answer, const std::string&) {
    // A name that does not exist under one search domain may under the next.
    if (answer.status == Status::no_such_name && candidate + 1 < candidates.size()) {
      ++candidate;
      return try_candidate();
    }
    done(std::move(answer));
  }
};

std::optional<asio::ip::address> literal(const std::string& host) {
  auto text = host;
  if (text.size() >= 2 && text.front() == '[' && text.back() == ']') text = text.substr(1, text.size() - 2);
  boost::system::error_code error;
  const auto address = asio::ip::make_address(text, error);
  if (error) return std::nullopt;
  return address;
}

}  // namespace

Resolver::Resolver(asio::any_io_executor executor, ResolverOptions options) : _core(std::make_shared<Core>()) {
  if (!options.time) throw std::invalid_argument("a resolver needs a time source (ResolverOptions::time)");
  if (!options.entropy) throw std::invalid_argument("a resolver needs an entropy source (ResolverOptions::entropy)");
  if (!options.files) throw std::invalid_argument("a resolver needs a file system (ResolverOptions::files)");
  if (options.servers.empty() || options.search.empty()) {
    if (const auto held = storage::read_whole(*options.files, options.resolv_conf)) {
      const std::string text(held.value().begin(), held.value().end());
      const bool own_servers = !options.servers.empty();
      auto read = read_resolv_conf(text, options);
      // The search line goes with resolv.conf's servers, not with the caller's own.
      if (own_servers) read.search = options.search;
      options = std::move(read);
    }
  }
  if (options.servers.empty()) throw std::runtime_error("no DNS server is named, and " + options.resolv_conf.string() + " names none");
  _core->executor = std::move(executor);
  _core->options = std::move(options);
}

Resolver::~Resolver() {
  std::lock_guard lock(_core->mutex);
  _core->closed = true;
}

const ResolverOptions& Resolver::options() const noexcept { return _core->options; }

void Resolver::query(std::string name, Type type, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Answer)> done) {
  auto lookup = std::make_shared<Lookup>();
  lookup->core = _core;
  lookup->type = type;
  lookup->until = _core->options.time->now() + deadline;
  lookup->done = [executor, done = std::move(done)](Answer answer) {
    asio::post(executor, [done, answer = std::move(answer)]() mutable { done(std::move(answer)); });
  };
  try {
    lookup->begin(name);
  } catch (const std::invalid_argument& error) {
    Answer refused;
    refused.status = Status::no_such_name;
    refused.why = error.what();
    lookup->done(std::move(refused));
  }
}

void Resolver::addresses(std::string host, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Answer)> done) {
  if (const auto address = literal(host)) {
    Answer answer;
    answer.status = Status::answered;
    Record record;
    record.name = host;
    record.type = address->is_v6() ? Type::aaaa : Type::a;
    record.ttl = 0;
    record.data = *address;
    answer.records.push_back(std::move(record));
    return asio::post(executor, [done = std::move(done), answer = std::move(answer)]() mutable { done(std::move(answer)); });
  }
  struct Both {
    std::mutex mutex;
    std::optional<Answer> six;
    std::optional<Answer> four;
    std::function<void(Answer)> done;
  };
  auto both = std::make_shared<Both>();
  both->done = std::move(done);
  const auto settle = [both](bool v6, Answer answer) {
    std::unique_lock lock(both->mutex);
    (v6 ? both->six : both->four) = std::move(answer);
    if (!both->six || !both->four) return;
    auto& six = *both->six;
    auto& four = *both->four;
    Answer out;
    // RFC 8305: IPv6 first, then the families alternate.
    for (size_t i = 0; i < std::max(six.records.size(), four.records.size()); ++i) {
      if (i < six.records.size()) out.records.push_back(six.records[i]);
      if (i < four.records.size()) out.records.push_back(four.records[i]);
    }
    out.from_cache = six.from_cache && four.from_cache;
    if (!out.records.empty()) {
      out.status = Status::answered;
    } else if (six.status == Status::no_data || four.status == Status::no_data) {
      out.status = Status::no_data;
    } else if (six.status == four.status) {
      out.status = six.status;
      out.why = four.why;
    } else {
      // The worse of two failures: a timeout before an outage, either before a malformed reply.
      out.status = six.status == Status::timed_out || four.status == Status::timed_out ? Status::timed_out : Status::unavailable;
      out.why = four.why.empty() ? six.why : four.why;
    }
    auto finish = std::move(both->done);
    lock.unlock();
    finish(std::move(out));
  };
  query(host, Type::aaaa, deadline, executor, [settle](Answer answer) { settle(true, std::move(answer)); });
  query(host, Type::a, deadline, executor, [settle](Answer answer) { settle(false, std::move(answer)); });
}

void Resolver::reverse(asio::ip::address address, std::chrono::milliseconds deadline, asio::any_io_executor executor, std::function<void(Answer)> done) {
  const auto until = _core->options.time->now() + deadline;
  query(reverse_name(address) + ".", Type::ptr, deadline, executor, [this, core = _core, address, until, executor, done = std::move(done)](Answer ptrs) {
    if (ptrs.status != Status::answered) {
      if (ptrs.status == Status::no_data) ptrs.status = Status::no_such_name;
      return done(std::move(ptrs));
    }
    struct Confirming {
      std::mutex mutex;
      size_t left = 0;
      Answer out;
      std::function<void(Answer)> done;
    };
    auto confirming = std::make_shared<Confirming>();
    confirming->left = ptrs.records.size();
    confirming->done = done;
    confirming->out.status = Status::no_such_name;
    const auto left = std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(until - core->options.time->now()));
    for (const auto& ptr : ptrs.records) {
      const auto name = std::get<std::string>(ptr.data);
      addresses(name + ".", left, executor, [confirming, ptr, address](Answer forward) {
        std::unique_lock lock(confirming->mutex);
        for (const auto& record : forward.records)
          if (std::get<asio::ip::address>(record.data) == address) {
            confirming->out.records.push_back(ptr);
            confirming->out.status = Status::answered;
            break;
          }
        if (--confirming->left > 0) return;
        if (confirming->out.records.empty()) confirming->out.why = "no name of " + address.to_string() + " confirms it";
        auto out = std::move(confirming->out);
        auto finish = std::move(confirming->done);
        lock.unlock();
        finish(std::move(out));
      });
    }
  });
}

}  // namespace dannan::dns
