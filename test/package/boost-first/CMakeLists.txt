#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# A consumer whose own find_package(Boost) ran before Dannan's (Lir, 2026-12-06): Boost::headers
# already names another Boost, here a fake 1.83. Configuring must be refused, whether Dannan is
# found installed (DANNAN_SOURCE empty, CMAKE_PREFIX_PATH naming the install) or built from
# DANNAN_SOURCE (as FetchContent does). tools/ci.sh package expects the refusal.
cmake_minimum_required(VERSION 3.24)
project(dannan_boost_first CXX)

set(DANNAN_SOURCE "" CACHE PATH "Dannan's source tree, to build it here; empty to find it installed")

set(other ${CMAKE_CURRENT_BINARY_DIR}/debian-boost/include)
file(WRITE ${other}/boost/version.hpp "#define BOOST_VERSION 108300\n")
add_library(Boost::headers INTERFACE IMPORTED)
set_target_properties(Boost::headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${other})

if(DANNAN_SOURCE)
  add_subdirectory(${DANNAN_SOURCE} dannan)
else()
  find_package(dannan REQUIRED)
endif()
