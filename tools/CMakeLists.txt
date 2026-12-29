#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# dannan-version: prints the repository version, as the tag and the CMake
# project version state it.
add_executable(dannan-version version_main.cpp)
target_link_libraries(dannan-version PRIVATE dannan dannan_warnings)

# dannan-node: a node with nothing above it but an echo, for the
# two-process test and the compose test bed.
add_executable(dannan-node dannan_node.cpp)
target_link_libraries(dannan-node PRIVATE dannan dannan_warnings)
target_include_directories(dannan-node PRIVATE "${PROJECT_SOURCE_DIR}")

# dannan-ca: the cluster's certificate authority, on an operator's machine.
add_executable(dannan-ca dannan_ca.cpp)
target_link_libraries(dannan-ca PRIVATE dannan dannan_warnings)

# dannan-custody: a node's key custody, made and checked on the node with the
# node stopped.
add_executable(dannan-custody dannan_custody.cpp)
target_link_libraries(dannan-custody PRIVATE dannan dannan_warnings)

# dannan-admin: a bearer token for a node's admin API and its config line, and
# the config line of a user who signs on with a password.
add_executable(dannan-admin dannan_admin.cpp)
target_link_libraries(dannan-admin PRIVATE dannan dannan_warnings)

# dannan-import-macha: Macha's state files into Dannan's formats, once, at the
# first cutover.
add_executable(dannan-import-macha dannan_import_macha.cpp macha_import.cpp)
target_link_libraries(dannan-import-macha PRIVATE dannan dannan_warnings)
target_include_directories(dannan-import-macha PRIVATE "${PROJECT_SOURCE_DIR}")

# dannan-bench: figures to compare, recorded and never asserted. Not in the gate.
add_executable(dannan-bench dannan_bench.cpp)
target_link_libraries(dannan-bench PRIVATE dannan dannan_warnings)
target_include_directories(dannan-bench PRIVATE "${PROJECT_SOURCE_DIR}")

# several_keys_model: the design's rule for a change over several keys, explored
# exhaustively. A check of the design and no part of the product; off by default.
option(DANNAN_BUILD_MODEL "Build the exhaustive model of the several-keys rule" OFF)
if(DANNAN_BUILD_MODEL)
  add_executable(several_keys_model model/several_keys_model.cpp)
  target_link_libraries(several_keys_model PRIVATE dannan_warnings)
  # A build for two rounds holds less for each state, which the largest assignment of two needs.
  add_executable(several_keys_model_rounds2 model/several_keys_model.cpp)
  target_compile_definitions(several_keys_model_rounds2 PRIVATE DANNAN_MODEL_ROUNDS=2)
  target_link_libraries(several_keys_model_rounds2 PRIVATE dannan_warnings)
  # Two of the cases worked out by hand need more rounds, or more members, than the sweep has.
  add_executable(several_keys_model_rounds5 model/several_keys_model.cpp)
  target_compile_definitions(several_keys_model_rounds5 PRIVATE DANNAN_MODEL_ROUNDS=5)
  target_link_libraries(several_keys_model_rounds5 PRIVATE dannan_warnings)
  add_executable(several_keys_model_members5 model/several_keys_model.cpp)
  target_compile_definitions(several_keys_model_members5 PRIVATE DANNAN_MODEL_MEMBERS=5)
  target_link_libraries(several_keys_model_members5 PRIVATE dannan_warnings)
endif()

# Installed, as the dannan-tools package ships them: the operator's CA, a
# node's custody, admin tokens, the one-time import and the version. dannan-node and
# dannan-bench are the test bed's and stay in the build tree.
install(TARGETS dannan-admin dannan-ca dannan-custody dannan-import-macha dannan-version RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES "${PROJECT_SOURCE_DIR}/docs/man/dannan-admin.1" "${PROJECT_SOURCE_DIR}/docs/man/dannan-ca.1" "${PROJECT_SOURCE_DIR}/docs/man/dannan-custody.1"
              "${PROJECT_SOURCE_DIR}/docs/man/dannan-import-macha.1" "${PROJECT_SOURCE_DIR}/docs/man/dannan-version.1"
        DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
