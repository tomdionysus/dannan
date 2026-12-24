#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# Fuzz targets (CONTRIBUTING.md, "Layout"): one per parser of untrusted
# bytes. Every target is compiled into the test binary's smoke test, which
# runs on each gate; with DANNAN_BUILD_FUZZING, each also builds as its own
# binary: a libFuzzer fuzzer where the compiler has libFuzzer, otherwise a
# replay driver over files. The harness itself is dannan::testing's.
set(DANNAN_FUZZ_TARGETS agree dns handshake http_condition http_encoding http_range http_signed_url level0 records zlib)

add_library(dannan_fuzz_targets OBJECT)
foreach(target ${DANNAN_FUZZ_TARGETS})
  target_sources(dannan_fuzz_targets PRIVATE ${target}_fuzz.cpp)
endforeach()
target_link_libraries(dannan_fuzz_targets PUBLIC dannan dannan_testing PRIVATE dannan_warnings)

if(DANNAN_BUILD_FUZZING)
  # DANNAN_HAVE_LIBFUZZER is found by the top CMakeLists, which then builds every Dannan target
  # with libFuzzer's coverage and with ASan and UBSan; a fuzz binary adds libFuzzer's main.
  foreach(target ${DANNAN_FUZZ_TARGETS})
    add_executable(dannan_fuzz_${target} ${target}_fuzz.cpp driver.cpp)
    target_link_libraries(dannan_fuzz_${target} PRIVATE dannan dannan_testing dannan_warnings)
    if(DANNAN_HAVE_LIBFUZZER)
      target_compile_definitions(dannan_fuzz_${target} PRIVATE DANNAN_LIBFUZZER)
      target_link_options(dannan_fuzz_${target} PRIVATE -fsanitize=fuzzer)
    endif()
  endforeach()
endif()
