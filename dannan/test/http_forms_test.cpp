//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Forms and cookies (0.13.0, item 24): a form decoded and held to its bound, refused where its
// meaning would be a guess; a cookie read only when it is there once; Set-Cookie as asked, with
// RFC 6265bis's prefixes held to.

#include <gtest/gtest.h>

#include <boost/beast/http/field.hpp>

#include "dannan/http/forms.h"

namespace dannan::http {
namespace {

using namespace std::chrono_literals;

TEST(HttpForms, AFormIsDecodedEveryNameOnce) {
  const auto form = parse_form("user=ann&pass=a%26b+c&empty=&flag");
  EXPECT_EQ(form.at("user"), "ann");
  EXPECT_EQ(form.at("pass"), "a&b c");
  EXPECT_EQ(form.at("empty"), "");
  EXPECT_EQ(form.at("flag"), "");
  EXPECT_TRUE(parse_form("").empty());
  EXPECT_THROW(parse_form("a=1&a=2"), FormError);
  EXPECT_THROW(parse_form("=1"), FormError);
  EXPECT_THROW(parse_form("a=%zz"), FormError);
  EXPECT_THROW(parse_form("a=12345", 4), FormError);
}

TEST(HttpForms, ACookieIsReadWhenItIsThereOnce) {
  Request head;
  head.insert(boost::beast::http::field::cookie, "session=abc; theme=\"dark\"");
  head.insert(boost::beast::http::field::cookie, "other=1");
  EXPECT_EQ(cookie(head, "session"), "abc");
  EXPECT_EQ(cookie(head, "theme"), "dark");
  EXPECT_EQ(cookie(head, "other"), "1");
  EXPECT_FALSE(cookie(head, "absent"));
  head.insert(boost::beast::http::field::cookie, "session=again");
  EXPECT_FALSE(cookie(head, "session"));
}

TEST(HttpForms, SetCookieSaysWhatItIsAskedAndHoldsThePrefixes) {
  SetCookie plain{"a", "1"};
  EXPECT_EQ(plain.to_string(), "a=1");
  SetCookie host{"__Host-session", "xyz", "/", "", 3600s, true, true, SameSite::lax};
  EXPECT_EQ(host.to_string(), "__Host-session=xyz; Path=/; Max-Age=3600; Secure; HttpOnly; SameSite=Lax");
  SetCookie scoped{"id", "1", "/app", "example.org", std::nullopt, true, false, SameSite::none};
  EXPECT_EQ(scoped.to_string(), "id=1; Path=/app; Domain=example.org; Secure; SameSite=None");
  EXPECT_THROW((SetCookie{"__Host-x", "1", "/", "", std::nullopt, false}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"__Host-x", "1", "/a", "", std::nullopt, true}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"__Host-x", "1", "/", "example.org", std::nullopt, true}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"__Secure-x", "1"}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"x", "1", "", "", std::nullopt, false, false, SameSite::none}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"bad name", "1"}.to_string()), FormError);
  EXPECT_THROW((SetCookie{"x", "a;b"}.to_string()), FormError);
}

}  // namespace
}  // namespace dannan::http
