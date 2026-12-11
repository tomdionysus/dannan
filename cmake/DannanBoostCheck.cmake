#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# Whether a Boost::headers target really is the stack's Boost. Boost's own config returns at once
# when Boost::headers exists, so after a consumer's earlier find_package(Boost) (Debian's 1.83,
# say), find_package(Boost 1.92.0 EXACT) succeeds and leaves the target on the other headers (Lir,
# 2026-12-06: a live node's crash-loop). The version is read from the headers the target names.
#
# dannan_boost_headers_problem(<target> <x.y.z> <out_var>) sets <out_var> to "" when <target>'s
# headers are Boost <x.y.z>, and otherwise to what is wrong, naming the headers found.
function(dannan_boost_headers_problem target expected out_var)
  set(problem "")
  if(NOT TARGET ${target})
    set(problem "${target} does not exist")
  else()
    get_target_property(dirs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT dirs)
      set(dirs "")
    endif()
    set(found "")
    foreach(dir IN LISTS dirs)
      if(NOT dir MATCHES "\\$<" AND EXISTS "${dir}/boost/version.hpp")
        file(STRINGS "${dir}/boost/version.hpp" line REGEX "^#define BOOST_VERSION [0-9]+")
        string(REGEX REPLACE "^#define BOOST_VERSION ([0-9]+).*" "\\1" number "${line}")
        if(number MATCHES "^[0-9]+$")
          math(EXPR major "${number} / 100000")
          math(EXPR minor "${number} / 100 % 1000")
          math(EXPR patch "${number} % 100")
          set(found "${major}.${minor}.${patch}")
          set(where "${dir}")
          break()
        endif()
      endif()
    endforeach()
    if(found STREQUAL "")
      set(problem "${target} names no Boost headers (include directories: \"${dirs}\")")
    elseif(NOT found VERSION_EQUAL expected)
      set(problem
          "${target} is Boost ${found} from ${where}, not the stack's ${expected}. An earlier find_package(Boost) made it, and Boost's config never replaces an existing Boost::headers. Find Dannan, or Boost ${expected} (HINTS /opt/dannan/boost-${expected}), before any other find_package(Boost).")
    endif()
  endif()
  set(${out_var} "${problem}" PARENT_SCOPE)
endfunction()
