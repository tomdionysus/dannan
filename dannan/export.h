//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What libdannan offers a program that links it. The library is built with every other symbol hidden, so
// a class or function without this is not interface, and a patch release may change it freely. On a class
// it covers the members and the nested types defined in the library; an inline member, and a template, is
// the includer's own and needs none.
#define DANNAN_API __attribute__((visibility("default")))
