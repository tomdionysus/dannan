//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The names the HTTP headers share: a method, a status, a message's fields and a request's head.

#include <boost/beast/http/fields.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/status.hpp>
#include <boost/beast/http/verb.hpp>

namespace dannan::http {

/// A method.
using Verb = boost::beast::http::verb;
/// A status code.
using Status = boost::beast::http::status;
/// Header fields, case-insensitive by name, in the order added.
using Headers = boost::beast::http::fields;
/// A request's head: the method, the target, the version and the fields. Its body is streamed.
using Request = boost::beast::http::request_header<>;

}  // namespace dannan::http
