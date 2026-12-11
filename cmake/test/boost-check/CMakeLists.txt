#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# dannan_boost_headers_problem's test: configuring this project succeeds only when every case
# answers as it should (tools/ci.sh cmake-checks). Fake header trees stand in for Boost's.
cmake_minimum_required(VERSION 3.25)
project(dannan_boost_check NONE)

include(${CMAKE_CURRENT_LIST_DIR}/../../DannanBoostCheck.cmake)

function(fake_boost name number)
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/${name}/include)
  file(WRITE ${dir}/boost/version.hpp "#ifndef BOOST_VERSION_HPP\n#define BOOST_VERSION ${number}\n#define BOOST_LIB_VERSION \"x\"\n#endif\n")
  add_library(${name} INTERFACE IMPORTED)
  set_target_properties(${name} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/elsewhere;${dir}")
endfunction()

function(expect target expected pattern)
  dannan_boost_headers_problem(${target} ${expected} problem)
  if(pattern STREQUAL "" AND NOT problem STREQUAL "")
    message(SEND_ERROR "${target}: expected no problem, got \"${problem}\"")
  elseif(NOT pattern STREQUAL "" AND NOT problem MATCHES "${pattern}")
    message(SEND_ERROR "${target}: expected a problem matching \"${pattern}\", got \"${problem}\"")
  else()
    message(STATUS "${target}: as expected")
  endif()
endfunction()

fake_boost(stack 109200)
fake_boost(debian 108300)
fake_boost(patched 109201)
add_library(headerless INTERFACE IMPORTED)
add_library(unset INTERFACE IMPORTED)
set_target_properties(headerless PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/nothing")

expect(stack 1.92.0 "")
expect(debian 1.92.0 "is Boost 1\\.83\\.0 from .*/debian/include, not the stack's 1\\.92\\.0")
expect(patched 1.92.0 "is Boost 1\\.92\\.1 ")
expect(headerless 1.92.0 "names no Boost headers")
expect(unset 1.92.0 "names no Boost headers")
expect(missing 1.92.0 "does not exist")
