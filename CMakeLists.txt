#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

cmake_minimum_required(VERSION 3.24)

# One number for the repository: both libraries, the tag and --version.
project(dannan VERSION 0.16.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Executables at the top of the build tree: ./build/dannan_tests.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(DANNAN_BUILD_TESTING "Build dannan_tests (GoogleTest)" OFF)
option(DANNAN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(DANNAN_BUILD_COMPOSE_TESTS "Build dannan_compose_tests, the Docker NAT bed's driver (needs DANNAN_BUILD_TESTING)" OFF)
option(DANNAN_BUILD_FUZZING "Build each fuzz target as its own binary (libFuzzer where the compiler has it)" OFF)
# The API reference and guides, by Doxygen, a build tool only (docs/CMakeLists.txt).
option(DANNAN_BUILD_DOCS "Add the docs target: the API reference and guides, warnings as errors" OFF)
# Off for a project that fetches Dannan for the library alone (Lugh's client library).
option(DANNAN_BUILD_TOOLS "Build and install the tools: dannan-node, dannan-ca, dannan-bench, dannan-import-macha, dannan-version" ON)
if(DANNAN_BUILD_TESTING AND NOT DANNAN_BUILD_TOOLS)
  message(FATAL_ERROR "DANNAN_BUILD_TESTING needs DANNAN_BUILD_TOOLS: the tests run dannan-node and dannan-ca")
endif()

# The stack's one sanitizer switch (docs/building.md): "address" (ASan with UBSan) or "thread"
# (TSan). It instruments every target Dannan builds, fetched or not, and a consumer that sets it
# before fetching Dannan gets an instrumented library: a sanitizer gate never links an
# uninstrumented Dannan (the maintainer, 2026-11-20). Dagda passes it to the Dannan it fetches.
set(DANNAN_SANITIZE "" CACHE STRING "Instrument Dannan: empty, address (ASan and UBSan) or thread (TSan)")
set_property(CACHE DANNAN_SANITIZE PROPERTY STRINGS "" address thread)
if(DANNAN_SANITIZE STREQUAL "address")
  set(DANNAN_SANITIZER_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
elseif(DANNAN_SANITIZE STREQUAL "thread")
  set(DANNAN_SANITIZER_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
elseif(NOT DANNAN_SANITIZE STREQUAL "")
  message(FATAL_ERROR "DANNAN_SANITIZE is empty, address or thread, not \"${DANNAN_SANITIZE}\"")
endif()
# A libFuzzer build instruments what the fuzz targets call, not the targets alone: every Dannan
# target is built with libFuzzer's coverage and with ASan and UBSan, so the fuzzer steers by the
# parsers' own branches and a bad read inside one is caught (Epona's finding, 0.16.0). Without
# libFuzzer the targets are replay drivers and nothing changes here.
if(DANNAN_BUILD_FUZZING)
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer")
  check_cxx_source_compiles("#include <cstddef>
#include <cstdint>
extern \"C\" int LLVMFuzzerTestOneInput(const uint8_t*, size_t) { return 0; }" DANNAN_HAVE_LIBFUZZER)
  unset(CMAKE_REQUIRED_FLAGS)
  if(DANNAN_HAVE_LIBFUZZER)
    # ASan and TSan cannot share a binary.
    if(DANNAN_SANITIZE STREQUAL "thread")
      message(FATAL_ERROR "DANNAN_BUILD_FUZZING under a compiler with libFuzzer builds with ASan; DANNAN_SANITIZE=thread cannot join it")
    endif()
    set(DANNAN_SANITIZER_FLAGS -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    # The C compiler is its own choice: GCC as C beside clang++ refuses fuzzer-no-link, so the C
    # targets (the vendored SHA-1) are then left uninstrumented rather than the build broken.
    include(CheckCCompilerFlag)
    check_c_compiler_flag(-fsanitize=fuzzer-no-link DANNAN_C_HAVE_LIBFUZZER)
    if(DANNAN_C_HAVE_LIBFUZZER)
      set(DANNAN_SANITIZER_C_FLAGS ${DANNAN_SANITIZER_FLAGS})
    else()
      set(DANNAN_SANITIZER_C_FLAGS "")
      message(STATUS "DANNAN_BUILD_FUZZING: the C compiler has no libFuzzer, so the C targets are not instrumented; set CMAKE_C_COMPILER=clang to instrument them")
    endif()
  endif()
endif()
if(DANNAN_SANITIZER_FLAGS)
  if(NOT DEFINED DANNAN_SANITIZER_C_FLAGS)
    set(DANNAN_SANITIZER_C_FLAGS ${DANNAN_SANITIZER_FLAGS})
  endif()
  # This directory and below only: every Dannan target, never the consumer's own.
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:${DANNAN_SANITIZER_FLAGS}>" "$<$<COMPILE_LANGUAGE:C>:${DANNAN_SANITIZER_C_FLAGS}>")
  add_link_options(${DANNAN_SANITIZER_FLAGS})
endif()

# The stack's Boost, headers only, pinned exactly (the maintainer, 2026-11-24): the package
# dannan-boost1.92-dev installs it under its own prefix, beside Debian's libboost-dev, and it is
# looked for there after Boost_ROOT and CMAKE_PREFIX_PATH, which may name another copy of the same
# version. One version and one prefix for the build and the installed package's config, which a
# consumer meets (tools/ci.sh package).
set(DANNAN_BOOST_VERSION 1.92.0)
set(DANNAN_BOOST_PREFIX /opt/dannan/boost-${DANNAN_BOOST_VERSION})
find_package(Boost ${DANNAN_BOOST_VERSION} EXACT CONFIG REQUIRED COMPONENTS headers HINTS ${DANNAN_BOOST_PREFIX})
# EXACT holds the config found, not a Boost::headers a consumer's find_package(Boost) made first.
include(${PROJECT_SOURCE_DIR}/cmake/DannanBoostCheck.cmake)
dannan_boost_headers_problem(Boost::headers ${DANNAN_BOOST_VERSION} DANNAN_BOOST_PROBLEM)
if(DANNAN_BOOST_PROBLEM)
  message(FATAL_ERROR "Dannan: ${DANNAN_BOOST_PROBLEM}")
endif()
# 3.5: ML-KEM, ML-DSA and SLH-DSA (0.15.0); an older one fails here, not at a handshake.
find_package(OpenSSL 3.5 REQUIRED COMPONENTS Crypto SSL)
find_package(Threads REQUIRED)
# The configuration file reader's YAML (dannan/config; the maintainer, 2026-11-04).
find_package(yaml-cpp 0.7 CONFIG REQUIRED)
# encoding/zlib.h's (the maintainer, 2026-11-29: one zlib for every project on Dannan). Private:
# zlib's types stay out of Dannan's headers.
find_package(ZLIB 1.2.11 REQUIRED)
# Where an install puts things; before any target names its install paths.
include(GNUInstallDirs)

add_library(dannan_warnings INTERFACE)
target_compile_options(dannan_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # The lock annotations are checked, not decorative.
  target_compile_options(dannan_warnings INTERFACE -Wthread-safety)
endif()
if(DANNAN_WARNINGS_AS_ERRORS)
  target_compile_options(dannan_warnings INTERFACE -Werror)
endif()

configure_file(dannan/include/dannan/version.h.in ${PROJECT_BINARY_DIR}/generated/dannan/version.h @ONLY)

# SHA-1 with collision detection (identity/crypto.h's Sha1Hasher): Stevens and Shumow's
# sha1collisiondetection at a06f1ad, the code git ships, vendored unmodified under its MIT licence
# (the maintainer, 2026-11-29). Its own C, built without Dannan's warning flags, folded into
# libdannan; nothing of it is installed.
add_library(dannan_sha1dc OBJECT third_party/sha1dc/sha1.c third_party/sha1dc/ubc_check.c)
set_target_properties(dannan_sha1dc PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
# Aligned access always: on x86-64 sha1.c otherwise reads a caller's buffer as uint32_t at any
# address, which is undefined in C (UBSan's misaligned load, Ilmarinen's report, 2026-11-29); git
# builds it so under UBSan. One 64-byte copy a block. DANNAN_SHA1DC_ACCESS overrides it for the
# test that proves it (unaligned: the old behaviour, on any target).
set(DANNAN_SHA1DC_ACCESS "aligned" CACHE STRING "sha1dc's buffer access: aligned (always) or unaligned (the red run's)")
if(DANNAN_SHA1DC_ACCESS STREQUAL "unaligned")
  target_compile_definitions(dannan_sha1dc PRIVATE SHA1DC_FORCE_UNALIGNED_ACCESS)
else()
  target_compile_definitions(dannan_sha1dc PRIVATE SHA1DC_FORCE_ALIGNED_ACCESS)
endif()

add_subdirectory(dannan)
if(DANNAN_SANITIZER_FLAGS)
  # What links an instrumented Dannan links the sanitizer's runtime with it. Not installed: a
  # package is never built instrumented.
  target_link_options(dannan INTERFACE $<BUILD_INTERFACE:${DANNAN_SANITIZER_FLAGS}>)
endif()
if(DANNAN_BUILD_TOOLS)
  add_subdirectory(tools)
endif()

if(DANNAN_BUILD_TESTING OR DANNAN_BUILD_FUZZING)
  add_subdirectory(dannan/fuzz)
endif()

if(DANNAN_BUILD_DOCS)
  add_subdirectory(docs)
endif()

if(DANNAN_BUILD_TESTING)
  find_package(GTest 1.14 CONFIG REQUIRED)
  add_subdirectory(dannan/test)
  # The examples the guides quote, run by dannan_tests (examples/CMakeLists.txt).
  add_subdirectory(examples)
  target_compile_definitions(dannan_tests PRIVATE DANNAN_EXAMPLES_DIR="${PROJECT_BINARY_DIR}/examples")
  add_dependencies(dannan_tests example_founding_three example_routes example_delivery example_settings example_deadlines example_hosted_node
                   example_simulated_test)
  if(DANNAN_BUILD_COMPOSE_TESTS)
    add_subdirectory(test/compose)
  endif()
endif()
