//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// Conditional requests: what a request's preconditions decide, and the dates they are written in (0.16.0; RFC 9110 5.6.7 and 13).
/// Exchange::serve does this for a GET or a HEAD; a host asks it of its other methods.

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/export.h"
#include "dannan/http/fields.h"
#include "dannan/http/representation.h"

namespace dannan::http {

/// What a request's preconditions decide before its method runs (RFC 9110 13.2.2).
enum class Precondition {
  proceed,       ///< Run the method.
  not_modified,  ///< Answer 304: a GET or a HEAD of what the client already has.
  failed,        ///< Answer 412, and change nothing.
};

/// What `request`'s If-Match, If-Unmodified-Since, If-None-Match and If-Modified-Since decide, in the RFC's order. A pure function.
///
/// `current` is the resource as it stands; none: there is no such resource yet, as for an upload that makes it, so
/// `If-None-Match: *` proceeds and any If-Match fails. `now` is the time by the caller's own clock, for the old form of date
/// that gives two digits of a year.
///
/// If-Match compares strongly, so a weak tag matches nothing; If-None-Match weakly. What is not a tag matches nothing. Times
/// compare to the second. A date that is not one, or a date field sent twice, is ignored, and so is either date field when
/// `current` has no time. CONNECT, OPTIONS and TRACE have no preconditions.
///
/// A client may have read the resource as gzip (ServeOptions::compress), and then holds that form's tag. For a method other than
/// GET and HEAD, which is of the resource and not of one form, such a tag is compared as the plain one it was made from.
DANNAN_API Precondition evaluate(const Request& request, const std::optional<Validators>& current, std::chrono::system_clock::time_point now);

/// A time as a field gives it, to the second: "Sun, 06 Nov 1994 08:49:37 GMT".
DANNAN_API std::string http_date(std::chrono::system_clock::time_point at);

/// Any of the three forms RFC 9110 5.6.7 has a recipient accept; none for anything else. The day's name is not checked against
/// the date. A leap second is the second after it. A year of two digits is the latest with those digits that is
/// not more than 50 years after `now`. A time past what a time_point holds is the nearest it does.
DANNAN_API std::optional<std::chrono::system_clock::time_point> parse_http_date(std::string_view text, std::chrono::system_clock::time_point now);

/// @cond internal
namespace detail {
// evaluate() for a caller that may have no wall clock: without `now`, a date whose year has two digits is ignored.
Precondition evaluate(const Request& request, const std::optional<Validators>& current, std::optional<std::chrono::system_clock::time_point> now);
// Whether If-Range lets `request`'s Range be answered (RFC 9110 13.1.5): there is none, or it is `current`'s strong tag or its
// very time, to the second. Sent twice, or anything else, it does not, and the answer is whole.
bool range_stands(const Request& request, const Validators& current, std::optional<std::chrono::system_clock::time_point> now);
}  // namespace detail
/// @endcond

}  // namespace dannan::http
