//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/operator_route.h"

#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

http::Response bytes_answer(const Bytes& bytes) {
  http::Response response;
  response.headers.set(boost::beast::http::field::content_type, "application/octet-stream");
  // A challenge is good once.
  response.headers.set(boost::beast::http::field::cache_control, "no-store");
  response.body.assign(bytes.begin(), bytes.end());
  return response;
}

http::Response unreadable(const std::string& why) {
  http::Response response;
  response.status = http::Status::bad_request;
  response.headers.set(boost::beast::http::field::content_type, "text/plain; charset=utf-8");
  response.body = "not an operator's ask: " + why + "\n";
  return response;
}

}  // namespace

void add_operator_route(http::Router& router, OperatorDesk desk, contract::Executor executor, OperatorRouteOptions options) {
  router.add(http::Verb::get, operator_path,
             [desk](const std::shared_ptr<http::Exchange>& exchange) mutable { exchange->respond(bytes_answer(encode_operator_greeting(desk.greet()))); });

  http::RouteOptions route;
  route.body_limit = options.body_limit;
  // An act has the deadline its caller gave it, and the desk answers by then.
  route.handler_idle = std::chrono::milliseconds(0);
  router.add(
      http::Verb::post, operator_path,
      [desk, executor = std::move(executor), limit = options.body_limit](const std::shared_ptr<http::Exchange>& exchange) mutable {
        exchange->read_whole(limit, [desk, executor, exchange](const std::optional<std::string>& body, const std::string&) mutable {
          // The core has answered already, or the caller has gone.
          if (!body) return;
          OperatorAsk ask;
          try {
            ask = decode_operator_ask({reinterpret_cast<const uint8_t*>(body->data()), body->size()});
          } catch (const net::DecodeError& error) {
            exchange->respond(unreadable(error.what()));
            return;
          }
          desk.serve(std::move(ask), executor, [exchange](const OperatorReply& reply) { exchange->respond(bytes_answer(encode_operator_reply(reply))); });
        });
      },
      std::move(route));
}

}  // namespace dannan::cluster
