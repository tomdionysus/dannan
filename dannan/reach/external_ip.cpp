//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/reach/external_ip.h"

#include <arpa/inet.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/write.hpp>
#include <cctype>
#include <stdexcept>

#include "dannan/identity/certificate.h"

namespace dannan::reach {

namespace asio = boost::asio;

std::string external_ip_from_body(std::string_view body, AddressFamily family) {
  while (!body.empty() && std::isspace(static_cast<unsigned char>(body.front()))) body.remove_prefix(1);
  while (!body.empty() && std::isspace(static_cast<unsigned char>(body.back()))) body.remove_suffix(1);
  const std::string address(body);
  in_addr v4{};
  in6_addr v6{};
  const bool is_v4 = address.size() <= 15 && ::inet_pton(AF_INET, address.c_str(), &v4) == 1;
  const bool is_v6 = address.size() <= 45 && ::inet_pton(AF_INET6, address.c_str(), &v6) == 1;
  if (family != AddressFamily::v6 && is_v4) return address;
  if (family != AddressFamily::v4 && is_v6) return address;
  throw std::runtime_error(std::string("the external IP response was not an ") +
                           (family == AddressFamily::v4   ? "IPv4"
                            : family == AddressFamily::v6 ? "IPv6"
                                                          : "IP") +
                           " literal");
}

namespace {

std::string lowered(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

// The post-quantum check after the handshake: the group carries ML-KEM, and a classical leaf is
// taken only under the Relaxation, WARNed. Empty: taken; otherwise why not.
std::string judged(SSL* session, const LookupTls& tls, const std::string& host) {
  const char* named = SSL_get0_group_name(session);
  const std::string group = named ? named : "";
  if (lowered(group).find("mlkem") == std::string::npos)
    return "the service negotiated the classical group " + (group.empty() ? std::string("(unnamed)") : group);
  X509* leaf = SSL_get0_peer_certificate(session);
  const EVP_PKEY* key = leaf ? X509_get0_pubkey(leaf) : nullptr;
  const char* type = key ? EVP_PKEY_get0_type_name(key) : nullptr;
  const std::string name = type ? type : "";
  if (name.rfind("ML-DSA", 0) == 0 || name.rfind("SLH-DSA", 0) == 0) return {};
  try {
    if (!tls.peer.admit(tls.logger, host, "the lookup service's classical certificate")) return "its classical certificate is refused by " + tls.peer.name;
  } catch (const std::exception&) {
    return "its classical certificate's WARN could not be written";
  }
  return {};
}

}  // namespace

std::string checkip_external_ip(std::chrono::milliseconds timeout, AddressFamily family, const std::string& service, const LookupTls& lookup_tls) {
  // Served under ECDSA to an ECDSA root (Google Trust Services' R4): the stack takes no RSA.
  // The family's own name answers only over that family.
  const std::string named = !service.empty()              ? service
                            : family == AddressFamily::v4 ? "ipv4.icanhazip.com"
                            : family == AddressFamily::v6 ? "ipv6.icanhazip.com"
                                                          : "icanhazip.com";
  const char* host = named.c_str();
  if (!lookup_tls.trust) throw std::runtime_error("external IP lookup: no trust is named to check the service's certificate against");
  asio::io_context io;
  asio::ssl::context tls(asio::ssl::context::tls_client);
  SSL_CTX_set1_cert_store(tls.native_handle(), lookup_tls.trust->store().get());
  tls.set_verify_mode(asio::ssl::verify_peer);
  identity::refuse_rsa(tls.native_handle(), "external IP lookup");
  // The Suite's groups alone: the service is asked for the hybrid, never offered a fallback.
  if (lookup_tls.groups.empty()) throw std::runtime_error("external IP lookup: has no key exchange groups; the Suite's are required");
  if (SSL_CTX_set1_groups_list(tls.native_handle(), lookup_tls.groups.c_str()) != 1) throw std::runtime_error("external IP lookup: cannot use its groups");
  asio::ssl::stream<asio::ip::tcp::socket> stream(io, tls);
  if (!SSL_set_tlsext_host_name(stream.native_handle(), host)) throw std::runtime_error("cannot set the TLS server name");
  stream.set_verify_callback(asio::ssl::host_name_verification(host));
  asio::ip::tcp::resolver resolver(io);
  std::string response;
  std::string failure;
  bool done = false;
  const std::string request = std::string("GET / HTTP/1.1\r\nHost: ") + host + "\r\nUser-Agent: dannan-public-connectivity/1\r\nConnection: close\r\n\r\n";
  auto fail = [&](const char* stage, const boost::system::error_code& error) {
    failure = std::string("external IP lookup failed (") + stage + "): " + error.message();
    done = true;
  };
  const auto resolved = [&](const boost::system::error_code& error, const asio::ip::tcp::resolver::results_type& found) {
    if (error) return fail("resolve", error);
    asio::async_connect(stream.lowest_layer(), found, [&](const boost::system::error_code& connect_error, const asio::ip::tcp::endpoint&) {
      if (connect_error) return fail("connect", connect_error);
      stream.async_handshake(asio::ssl::stream_base::client, [&](const boost::system::error_code& handshake_error) {
        if (handshake_error) return fail("handshake", handshake_error);
        // No RSA anywhere in the chain as verified, its root included (0.12.3), checked before
        // a byte is sent.
        if (const auto* chain = SSL_get0_verified_chain(stream.native_handle()); !chain || sk_X509_num(chain) == 0) {
          return fail("handshake", asio::error::no_permission);
        } else {
          for (int i = 0; i < sk_X509_num(chain); ++i)
            if (const auto refused = identity::refused_algorithm(sk_X509_value(chain, i)); !refused.empty()) {
              failure = "external IP lookup failed (handshake): the server's chain has " + refused;
              done = true;
              return;
            }
        }
        if (const auto why = judged(stream.native_handle(), lookup_tls, named); !why.empty()) {
          failure = "external IP lookup failed (handshake): " + why;
          done = true;
          return;
        }
        asio::async_write(stream, asio::buffer(request), [&](const boost::system::error_code& write_error, size_t) {
          if (write_error) return fail("request", write_error);
          auto buffer = std::make_shared<std::array<char, 1024>>();
          auto read = std::make_shared<std::function<void()>>();
          *read = [&, buffer, read] {
            stream.async_read_some(asio::buffer(*buffer), [&, buffer, read](const boost::system::error_code& read_error, size_t size) {
              response.append(buffer->data(), size);
              if (response.size() > 4096) return fail("read", asio::error::message_size);
              if (!read_error) return (*read)();
              done = true;  // end of stream, cleanly or not: the answer is judged below
            });
          };
          (*read)();
        });
      });
    });
  };
  if (family == AddressFamily::v4)
    resolver.async_resolve(asio::ip::tcp::v4(), host, "443", resolved);
  else if (family == AddressFamily::v6)
    resolver.async_resolve(asio::ip::tcp::v6(), host, "443", resolved);
  else
    resolver.async_resolve(host, "443", resolved);
  io.run_for(timeout);
  if (!done) throw std::runtime_error("external IP lookup timed out");
  if (!failure.empty()) throw std::runtime_error(failure);
  const auto head_end = response.find("\r\n\r\n");
  if (!response.starts_with("HTTP/1.1 200") || head_end == std::string::npos)
    throw std::runtime_error("external IP lookup answered " + response.substr(0, response.find("\r\n")));
  return external_ip_from_body(std::string_view(response).substr(head_end + 4), family);
}

}  // namespace dannan::reach
