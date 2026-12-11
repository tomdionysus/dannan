#!/bin/sh
#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# tools/check-exports.sh <libdannan.so>: fails if the library exports what is not its interface.
#
# The interface is what a header marks DANNAN_API, and Boost.JSON, whose compiled part dannan/json/json.h says
# libdannan carries for the whole stack. Beside it only the template instances of the standard
# library, Boost and yaml-cpp may be exported, and only weak: Asio's service identities and its record of
# which thread runs what must be one copy between Dannan and its host, since an io context passes between
# them, so those are never hidden (no version script).

set -eu

library=${1:?usage: tools/check-exports.sh <libdannan.so>}
symbols=$(nm -D --defined-only "$library" | c++filt)

# A name of Dannan's own inside `detail` or an unnamed namespace, or a lambda's, is not interface, but for what a
# template of an installed header calls from the host.
called='^[0-9a-f]+ T dannan::encoding::detail::(base64url_value|base32_value|unpadded)\('
internal=$(printf '%s\n' "$symbols" | grep -E '^[0-9a-f]+ . ((typeinfo|typeinfo name|vtable|VTT|guard variable) for )?dannan::' |
  grep -E '^[0-9a-f]+ . [^(]*(::detail::|\(anonymous namespace\)|\{lambda)' | grep -vE "$called" || true)
# Anything strong that is not Dannan's: a vendored library's, or a helper left out of the namespace.
foreign=$(printf '%s\n' "$symbols" | grep -E '^[0-9a-f]+ [^VWuvw] ' |
  grep -vE '^[0-9a-f]+ . ((typeinfo|typeinfo name|vtable|VTT|guard variable) for |non-virtual thunk to |virtual thunk to )?(dannan::|boost::json::|std::hash<boost::json::)' || true)
# Weak, and neither Dannan's nor one of the three's. The compiler emits the type of a function of built-in types
# ("typeinfo for double ()") with default visibility whatever it is told.
builtin='typeinfo (name )?for ((un)?signed )?(void|bool|char|short|int|long|long long|float|double) \('
# Asio's two entry points with C names, and what of Boost's c++filt cannot read: clang writes a constrained
# template's name in a form that binutils leaves as it is.
asio='^[0-9a-f]+ . (asio_detail_posix_thread_function$|asio_signal_handler$|_ZNK?5boost[0-9])'
stray=$(printf '%s\n' "$symbols" | grep -E '^[0-9a-f]+ [VWuvw] ' | grep -vE 'dannan::|std::|boost::|YAML::|__gnu_cxx::|operator (new|delete)' |
  grep -vE "$builtin" | grep -vE "$asio" || true)

if [ -n "$internal$foreign$stray" ]; then
  echo "$library exports what is not its interface (mark it DANNAN_API in its header, or keep it inside):" >&2
  printf '%s\n' "$internal" "$foreign" "$stray" | grep . >&2
  exit 1
fi
own=$(printf '%s\n' "$symbols" | grep -cE '^[0-9a-f]+ [^VWuvw] .*dannan::' || true)
if [ "$own" -eq 0 ]; then
  echo "$library exports nothing of Dannan's" >&2
  exit 1
fi
echo "$library: $own of Dannan's symbols exported, and nothing that is not its interface"
