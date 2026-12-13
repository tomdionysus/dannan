//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/listen/stream.h"

#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/identity/certificate.h"
#include "dannan/listen/detail.h"

namespace dannan::listen {

namespace asio = boost::asio;
namespace ssl = boost::asio::ssl;

namespace {

// What the first certificate of `chain` that the stack does not take was refused for
// (identity::refused_algorithm); empty for none, and for no chain.
std::string refused_in(STACK_OF(X509) * chain) {
  for (int i = 0; chain && i < sk_X509_num(chain); ++i)
    if (auto refused = identity::refused_algorithm(sk_X509_value(chain, i)); !refused.empty()) return refused;
  return {};
}

// Why the server's leaf is refused by the caller's revocation check; empty when it is not. No
// leaf, or a check that throws, is a refusal saying so.
std::string revoked_server(SSL* session, const std::function<bool(const identity::Certificate&)>& revoked) {
  std::unique_ptr<X509, decltype(&X509_free)> leaf(SSL_get1_peer_certificate(session), X509_free);
  if (!leaf) return "cannot check the server's certificate for revocation: it presented none";
  try {
    const int size = i2d_X509(leaf.get(), nullptr);
    if (size <= 0) throw std::runtime_error("it cannot be encoded");
    std::vector<uint8_t> der(static_cast<size_t>(size));
    unsigned char* cursor = der.data();
    i2d_X509(leaf.get(), &cursor);
    const auto certificate = identity::Certificate::from_der(der);
    if (revoked(certificate)) return "the server's certificate (serial " + std::to_string(certificate.serial()) + ") is revoked";
  } catch (const std::exception& error) {
    return std::string("cannot check the server's certificate for revocation: ") + error.what();
  }
  return {};
}

// The certificate a TLS peer presented, with the chain's verdict.
std::optional<ClientCertificate> presented(SSL* session, bool bundle) {
  X509* certificate = SSL_get1_peer_certificate(session);
  if (!certificate) return std::nullopt;
  ClientCertificate out;
  unsigned int length = 0;
  X509_digest(certificate, EVP_sha256(), out.thumbprint.data(), &length);
  if (BIO* bio = BIO_new(BIO_s_mem())) {
    X509_NAME_print_ex(bio, X509_get_subject_name(certificate), 0, XN_FLAG_RFC2253);
    char* data = nullptr;
    const auto size = BIO_get_mem_data(bio, &data);
    if (size > 0) out.subject.assign(data, static_cast<size_t>(size));
    BIO_free(bio);
  }
  X509_free(certificate);
  const long result = SSL_get_verify_result(session);
  if (!bundle) {
    out.reason = "the listener has no client bundle";
  } else if (result == X509_V_OK) {
    out.verified = true;
  } else {
    out.reason = X509_verify_cert_error_string(result);
  }
  return out;
}

}  // namespace

Stream::Stream(Private, Socket socket, std::shared_ptr<ListenerShared> shared) : Stream(Private{}, socket_carrier(std::move(socket)), std::move(shared)) {}

Stream::Stream(Private, std::unique_ptr<Carrier> carrier, std::shared_ptr<ListenerShared> shared)
    : _carrier(std::move(carrier)), _shared(std::move(shared)), _idle_timer(_carrier->get_executor()) {
  boost::system::error_code error;
  _peer = _carrier->remote_endpoint(error);
  _last_read = _shared->time->now().time_since_epoch().count();
}

Stream::~Stream() = default;

const std::string& Stream::listener() const noexcept { return _shared->config.name; }

void Stream::note_read() { _last_read = _shared->time->now().time_since_epoch().count(); }

void Stream::handshake(std::function<void(std::string)> done) {
  try {
    _context = _shared->current_tls();
  } catch (const std::exception& error) {
    finish(false);
    asio::post(get_executor(), [done = std::move(done), why = std::string(error.what())] { done(why); });
    return;
  }
  if (!_context) {
    finish(false);
    asio::post(get_executor(), [done = std::move(done)] { done("the listener has no certificates"); });
    return;
  }
  _tls = std::make_unique<TlsStream>(*_carrier, _context->context);
  // Past the deadline the socket goes, and the handshake fails with it.
  auto timer = std::make_shared<asio::steady_timer>(get_executor());
  std::weak_ptr<Stream> weak = shared_from_this();
  detail::when_time_reaches(timer, *_shared->time, _shared->time->now() + _shared->config.handshake_timeout, [weak] {
    if (auto self = weak.lock()) self->finish(false);
  });
  _tls->async_handshake(ssl::stream_base::server, [self = shared_from_this(), timer, done = std::move(done)](const boost::system::error_code& error) {
    timer->cancel();
    if (error || self->_closed.load()) {
      {
        contract::Lock lock(self->_shared->mutex);
        ++self->_shared->counters.handshakes_failed;
      }
      self->finish(false);
      done(error ? error.message() : std::string("closed during the handshake"));
      return;
    }
    SSL* session = self->_tls->native_handle();
    if (self->refuse_classical(session, done)) return;
    if (detail::served_classical(*self->_context, session)) {
      contract::Lock lock(self->_shared->mutex);
      ++self->_shared->counters.classical_certificates;
    }
    self->_client_certificate = presented(session, self->_context->client_bundle);
    const unsigned char* protocol = nullptr;
    unsigned int length = 0;
    SSL_get0_alpn_selected(session, &protocol, &length);
    if (protocol) self->_alpn.assign(reinterpret_cast<const char*>(protocol), length);
    done({});
  });
}

bool Stream::refuse_classical(SSL* session, const std::function<void(std::string)>& done) {
  if (const char* group = SSL_get0_group_name(session)) _group = group;
  const auto why = detail::admit_classical(*_context, session, _peer.address().to_string());
  if (why.empty()) return false;
  {
    contract::Lock lock(_shared->mutex);
    ++_shared->counters.handshakes_failed;
  }
  finish(false);
  done(why);
  return true;
}

void Stream::client_handshake(std::shared_ptr<detail::ServerTls> context, const std::string& name, std::function<void(std::string)> done) {
  _context = std::move(context);
  _tls = std::make_unique<TlsStream>(*_carrier, _context->context);
  SSL* session = _tls->native_handle();
  X509_VERIFY_PARAM* param = SSL_get0_param(session);
  boost::system::error_code literal;
  const auto address = asio::ip::make_address(name, literal);
  // The name is checked under chain_and_name, and under record_only too, so its verdict says
  // whether it matched; chain_only and none leave it unchecked (0.13.0, the audit).
  const bool check_name = _context->verify == ServerVerify::chain_and_name || _context->verify == ServerVerify::record_only;
  // A trailing dot names the same host: it is left out of the check (OpenSSL does not strip
  // it, macOS CI) and of the SNI (RFC 6066, section 3).
  std::string host = name;
  if (literal && host.size() > 1 && host.back() == '.') host.pop_back();
  bool named = true;
  if (check_name) {
    if (!literal) {
      // An IP literal is checked against the certificate's addresses (Lir's and Lugh's reviews).
      named = X509_VERIFY_PARAM_set1_ip_asc(param, address.to_string().c_str()) == 1;
    } else {
      // One wildcard label at most, the leftmost, unless partial wildcards are allowed.
      if (!_context->partial_wildcards) X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
      named = X509_VERIFY_PARAM_set1_host(param, host.c_str(), host.size()) == 1;
    }
  }
  // The SNI: the caller's when given (empty: none); otherwise the DNS name, and none for an IP
  // literal (RFC 6066, section 3).
  const std::string sni = _context->sni ? *_context->sni : (literal ? host : std::string());
  if (named && !sni.empty()) named = SSL_set_tlsext_host_name(session, const_cast<char*>(sni.c_str())) == 1;
  if (!named) {
    finish(false);
    asio::post(get_executor(), [done = std::move(done), name] { done("cannot check the server's name " + name); });
    return;
  }
  _tls->async_handshake(ssl::stream_base::client, [self = shared_from_this(), done = std::move(done)](const boost::system::error_code& error) {
    if (error || self->_closed.load()) {
      std::string why = error ? error.message() : std::string("closed during the handshake");
      if (self->_tls) {
        const long verdict = SSL_get_verify_result(self->_tls->native_handle());
        if (verdict != X509_V_OK) why = std::string("the server's certificate: ") + X509_verify_cert_error_string(verdict);
        // The verify callback's refusal (verify_without_rsa), said for what it found.
        if (verdict == X509_V_ERR_APPLICATION_VERIFICATION)
          if (const auto refused = refused_in(SSL_get0_verified_chain(self->_tls->native_handle())); !refused.empty())
            why = "the server's certificate chain has " + refused;
      }
      // A handshake cut short by the connector's deadline is counted as timed out
      // there, not here too: the counters partition the attempts (Lir's review).
      if (!self->_closed.load()) {
        contract::Lock lock(self->_shared->mutex);
        ++self->_shared->counters.handshakes_failed;
      }
      self->finish(false);
      done(why);
      return;
    }
    SSL* established = self->_tls->native_handle();
    // No RSA from a server under any mode (0.12.3): not in the chain it presented, nor in the
    // chain as built when there was a store. Under chain_and_name and chain_only the verify
    // callback has already refused one; under record_only and none it is refused here.
    std::string refused;
    if (!self->_context->allow_rsa) {
      refused = refused_in(SSL_get_peer_cert_chain(established));
      if (refused.empty()) refused = refused_in(SSL_get0_verified_chain(established));
    }
    if (!refused.empty()) {
      {
        contract::Lock lock(self->_shared->mutex);
        ++self->_shared->counters.handshakes_failed;
      }
      self->finish(false);
      done("the server's certificate chain has " + refused);
      return;
    }
    // Under chain_and_name and chain_only a failure ended the handshake; under record_only
    // and none the verdict is here for the caller to judge.
    self->_client_certificate = presented(established, true);
    // Pinned: the leaf must be one of them, whatever else was checked.
    const auto& pinned = self->_context->pinned;
    if (!pinned.empty() && (!self->_client_certificate || std::find(pinned.begin(), pinned.end(), self->_client_certificate->thumbprint) == pinned.end())) {
      {
        contract::Lock lock(self->_shared->mutex);
        ++self->_shared->counters.handshakes_failed;
      }
      self->finish(false);
      done("the server's certificate is not one of those pinned");
      return;
    }
    // Revoked: the caller's check, asked of the leaf the chain check trusted (the 0.16.0 design,
    // section 3). One that cannot answer refuses too: a revocation unread is a leaf let back in.
    if (const auto& revoked = self->_context->revoked) {
      std::string why = revoked_server(established, revoked);
      if (!why.empty()) {
        {
          contract::Lock lock(self->_shared->mutex);
          ++self->_shared->counters.handshakes_failed;
        }
        self->finish(false);
        done(why);
        return;
      }
    }
    if (self->refuse_classical(established, done)) return;
    const unsigned char* protocol = nullptr;
    unsigned int length = 0;
    SSL_get0_alpn_selected(established, &protocol, &length);
    if (protocol) self->_alpn.assign(reinterpret_cast<const char*>(protocol), length);
    done({});
  });
}

void Stream::start_tls(std::string answer, std::function<void(std::string)> done) {
  asio::dispatch(get_executor(), [self = shared_from_this(), answer = std::move(answer), done = std::move(done)]() mutable {
    const auto refuse = [&](std::string why) { asio::post(self->get_executor(), [done = std::move(done), why = std::move(why)] { done(why); }); };
    if (!self->_shared->config.certificates) return refuse("the listener has no certificates");
    if (self->_tls_started || self->_tls) return refuse("TLS is already started");
    // Bytes send() queued would go after the answer, in plaintext, past it.
    if (self->_writing || !self->_outbound.empty()) return refuse("bytes queued by send() are not yet written");
    self->_tls_started = true;
    boost::system::error_code error;
    // Before the answer goes, no client may yet begin its handshake: a byte here is
    // plaintext past the request, where none may be.
    if (self->_carrier->available(error) > 0 || error) {
      self->finish(false);
      return refuse("plaintext bytes arrived after the StartTLS request");
    }
    auto held = std::make_shared<std::string>(std::move(answer));
    asio::async_write(*self->_carrier, asio::buffer(*held),
                      [self, held, done = std::move(done)](const boost::system::error_code& written, std::size_t) mutable {
                        if (written) {
                          self->finish(false);
                          return done(written.message());
                        }
                        self->handshake(std::move(done));
                      });
  });
}

void Stream::start_tls_unanswered(std::function<void(std::string)> done) {
  asio::dispatch(get_executor(), [self = shared_from_this(), done = std::move(done)]() mutable {
    const auto refuse = [&](std::string why) { asio::post(self->get_executor(), [done = std::move(done), why = std::move(why)] { done(why); }); };
    if (!self->_shared->config.certificates) return refuse("the listener has no certificates");
    if (self->_tls_started || self->_tls) return refuse("TLS is already started");
    if (self->_writing || !self->_outbound.empty()) return refuse("bytes queued by send() are not yet written");
    self->_tls_started = true;
    // No answer, and no check of waiting bytes: they are the client's handshake.
    self->handshake(std::move(done));
  });
}

void Stream::set_idle(std::chrono::milliseconds idle) {
  _idle = idle;
  note_read();
  if (idle.count() <= 0) {
    _idle_timer.cancel();
    return;
  }
  arm_idle();
}

void Stream::set_no_delay(bool on) {
  asio::dispatch(get_executor(), [self = shared_from_this(), on] {
    boost::system::error_code ignored;
    self->_carrier->set_no_delay(on, ignored);
  });
}

bool Stream::no_delay() const {
  boost::system::error_code error;
  return _carrier->no_delay(error);
}

void Stream::arm_idle() {
  const auto last = contract::TimePoint(contract::Clock::duration(_last_read.load()));
  const auto due = last + _idle;
  const auto remaining = std::max(std::chrono::ceil<std::chrono::milliseconds>(due - _shared->time->now()), std::chrono::milliseconds(0));
  _idle_timer.expires_after(_shared->time->wake_within(remaining));
  _idle_timer.async_wait([weak = std::weak_ptr<Stream>(shared_from_this())](const boost::system::error_code& error) {
    if (error) return;
    auto self = weak.lock();
    if (!self || self->_closed.load() || self->_idle.count() <= 0) return;
    const auto last_read = contract::TimePoint(contract::Clock::duration(self->_last_read.load()));
    if (self->_shared->time->now() - last_read >= self->_idle) return self->finish(false);
    self->arm_idle();
  });
}

void Stream::send(std::string bytes) {
  if (_closed.load()) return;
  const auto size = bytes.size();
  const auto total = _queued.fetch_add(size) + size;
  const auto bound = _shared->config.outbound_bound;
  if (bound && total > bound) {
    // Counted once: sends that race the abort to the executor are the same reader.
    if (!_slow.exchange(true)) {
      contract::Lock lock(_shared->mutex);
      ++_shared->counters.slow_readers;
    }
    abort();
    return;
  }
  // Dispatched: on the stream's executor it is queued before this returns, so a
  // close() after it sends it first; from elsewhere, in order with what follows.
  asio::dispatch(get_executor(), [self = shared_from_this(), bytes = std::move(bytes)]() mutable {
    if (self->_closed.load() || self->_closing) {
      self->_queued -= bytes.size();
      return;
    }
    self->_outbound.push_back(std::move(bytes));
    if (!self->_writing) self->write_next();
  });
}

void Stream::write_next() {
  if (_outbound.empty() || _closed.load()) {
    _writing = false;
    if (_closing && !_closed.load()) shut_down();
    return;
  }
  _writing = true;
  auto done = [self = shared_from_this()](const boost::system::error_code& error, std::size_t) {
    if (self->_outbound.empty()) return;
    self->_queued -= self->_outbound.front().size();
    self->_outbound.pop_front();
    if (error) return self->finish(false);
    self->write_next();
  };
  if (_tls)
    asio::async_write(*_tls, asio::buffer(_outbound.front()), std::move(done));
  else
    asio::async_write(*_carrier, asio::buffer(_outbound.front()), std::move(done));
}

void Stream::close() {
  asio::dispatch(get_executor(), [self = shared_from_this()] {
    if (self->_closed.load() || self->_closing) return;
    self->_closing = true;
    // The bound covers the drain and the close_notify both: a peer that never reads
    // or never answers does not hold the socket.
    auto timer = std::make_shared<asio::steady_timer>(self->get_executor());
    std::weak_ptr<Stream> weak = self;
    detail::when_time_reaches(timer, *self->_shared->time, self->_shared->time->now() + self->_shared->config.close_bound, [weak] {
      // Clean only if the drain was done and the close_notify all that was cut
      // short; queued bytes dropped make it abrupt (Lir's review).
      if (auto stream = weak.lock()) stream->finish(stream->_outbound.empty() && !stream->_writing);
    });
    self->when_finished([timer] { timer->cancel(); });
    // What send() queued goes first; write_next() ends the stream once it is empty.
    if (!self->_writing) self->shut_down();
  });
}

void Stream::shut_down() {
  if (_shutting_down || _closed.load()) return;
  _shutting_down = true;
  if (!_tls) {
    boost::system::error_code ignored;
    _carrier->shutdown_send(ignored);
    return finish(true);
  }
  // No send() is outstanding, but the hosted system's reads and writes may be: the
  // TLS shutdown reads and writes the stream itself, and with another operation in
  // flight neither proceeds (found by CI: the bound expired, no close_notify sent).
  // They are cancelled and end as aborted, as a close does; the shutdown begins once
  // the last has, and any begun after this point is refused (tracked()).
  if (_ops > 0) {
    _shutdown_waiting = true;
    boost::system::error_code ignored;
    _carrier->cancel(ignored);
    return;
  }
  tls_shutdown();
}

void Stream::op_ended() {
  if (_ops) --_ops;
  if (_shutdown_waiting && _ops == 0 && !_closed.load()) {
    _shutdown_waiting = false;
    tls_shutdown();
  }
}

void Stream::tls_shutdown() {
  _tls->async_shutdown([self = shared_from_this()](const boost::system::error_code&) { self->finish(true); });
}

void Stream::abort() {
  asio::dispatch(get_executor(), [self = shared_from_this()] { self->finish(false); });
}

void Stream::when_finished(contract::UniqueFunction<void()> done) {
  asio::dispatch(get_executor(), [self = shared_from_this(), done = std::move(done)]() mutable {
    if (self->_closed.load()) {
      asio::post(self->get_executor(), std::move(done));
      return;
    }
    self->_finished.push_back(std::move(done));
  });
}

void Stream::finish(bool clean) {
  if (_closed.exchange(true)) return;
  boost::system::error_code ignored;
  _idle_timer.cancel();
  _carrier->close(ignored);
  {
    contract::Lock lock(_shared->mutex);
    ++(clean ? _shared->counters.closed_clean : _shared->counters.closed_abrupt);
    if (_shared->counters.open) --_shared->counters.open;
  }
  // On the stream's executor, posted: a waiter never runs inside the close it waits on.
  auto waiting = std::move(_finished);
  _finished.clear();
  for (auto& done : waiting) asio::post(get_executor(), std::move(done));
}

}  // namespace dannan::listen
