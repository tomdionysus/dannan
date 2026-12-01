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
#include <functional>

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
  const auto made = [](std::string name, std::string value, std::function<void(SetCookie&)> tune = {}) {
    SetCookie cookie;
    cookie.name = std::move(name);
    cookie.value = std::move(value);
    if (tune) tune(cookie);
    return cookie;
  };
  EXPECT_EQ(made("a", "1").to_string(), "a=1");
  EXPECT_EQ(made("__Host-session", "xyz",
                 [](SetCookie& c) {
                   c.path = "/";
                   c.max_age = 3600s;
                   c.secure = true;
                   c.http_only = true;
                   c.same_site = SameSite::lax;
                 })
                .to_string(),
            "__Host-session=xyz; Path=/; Max-Age=3600; Secure; HttpOnly; SameSite=Lax");
  EXPECT_EQ(made("id", "1",
                 [](SetCookie& c) {
                   c.path = "/app";
                   c.domain = "example.org";
                   c.secure = true;
                   c.same_site = SameSite::none;
                 })
                .to_string(),
            "id=1; Path=/app; Domain=example.org; Secure; SameSite=None");
  EXPECT_THROW(made("__Host-x", "1", [](SetCookie& c) { c.path = "/"; }).to_string(), FormError);
  EXPECT_THROW(made("__Host-x", "1",
                    [](SetCookie& c) {
                      c.path = "/a";
                      c.secure = true;
                    })
                   .to_string(),
               FormError);
  EXPECT_THROW(made("__Host-x", "1",
                    [](SetCookie& c) {
                      c.path = "/";
                      c.domain = "example.org";
                      c.secure = true;
                    })
                   .to_string(),
               FormError);
  EXPECT_THROW(made("__Secure-x", "1").to_string(), FormError);
  EXPECT_THROW(made("x", "1", [](SetCookie& c) { c.same_site = SameSite::none; }).to_string(), FormError);
  EXPECT_THROW(made("bad name", "1").to_string(), FormError);
  EXPECT_THROW(made("x", "a;b").to_string(), FormError);
}

}  // namespace
}  // namespace dannan::http
