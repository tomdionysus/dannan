#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# The network layer. Public headers are dannan/include/dannan/*.h, included
# as "dannan/x.h"; everything else is included from the repository root as
# "dannan/<subsystem>/x.h".
add_library(dannan SHARED
  config/config.cpp
  config/environment.cpp
  config/node_settings.cpp
  encoding/base.cpp
  encoding/case_fold.cpp
  encoding/percent.cpp
  encoding/zlib.cpp
  contract/completion.cpp
  contract/exception.cpp
  contract/hlc.cpp
  contract/names.cpp
  contract/step_gate.cpp
  contract/thread_safety.cpp
  contract/time_source.cpp
  contract/time_wait.cpp
  crypto/openssl/adapters.cpp
  crypto/ports.cpp
  crypto/relaxation.cpp
  identity/argon2.cpp
  identity/certificate.cpp
  identity/cluster_key.cpp
  identity/crypto.cpp
  identity/durable_file.cpp
  identity/key_custody.cpp
  identity/node_id.cpp
  identity/node_identity.cpp
  identity/password.cpp
  identity/sealed_counters.cpp
  identity/served_spaces.cpp
  identity/clock_ceiling.cpp
  identity/revocations.cpp
  identity/secure_memory.cpp
  identity/signing.cpp
  json/json.cpp
  membership/node_record.cpp
  membership/identity_reset.cpp
  membership/agreed_roster.cpp
  membership/clock_offsets.cpp
  membership/membership.cpp
  net/assembler.cpp
  net/channel.cpp
  net/client.cpp
  net/codec.cpp
  net/fanout.cpp
  net/message.cpp
  net/outbound.cpp
  net/routes.cpp
  net/scheduler.cpp
  net/server.cpp
  net/session.cpp
  placement/placement.cpp
  placement/roster.cpp
  placement/roster_keeper.cpp
  placement/roster_driver.cpp
  placement/served_gate.cpp
  reach/connectivity.cpp
  reach/dial_back.cpp
  reach/external_ip.cpp
  reach/inbound.cpp
  reach/paths.cpp
  reach/upnp.cpp
  agree/agreement.cpp
  agree/founding.cpp
  cluster/chain_log.cpp
  cluster/chain_driver.cpp
  cluster/fence.cpp
  cluster/found_act.cpp
  cluster/found_answer.cpp
  cluster/join_act.cpp
  cluster/join.cpp
  cluster/operator_acts.cpp
  cluster/operator_caller.cpp
  cluster/operator_files.cpp
  cluster/operator_desk.cpp
  cluster/operator_route.cpp
  cluster/declaring.cpp
  cluster/leaving.cpp
  cluster/silence.cpp
  cluster/chain_member.cpp
  cluster/chain_wire.cpp
  cluster/change.cpp
  cluster/place.cpp
  cluster/step.cpp
  agree/caspaxos.cpp
  agree/memory_store.cpp
  agree/file_store.cpp
  agree/prefix.cpp
  agree/operations.cpp
  agree/admission.cpp
  agree/registers.cpp
  agree/transaction.cpp
  agree/txn_step.cpp
  agree/wire.cpp
  listen/carrier.cpp
  listen/certificates.cpp
  listen/connector.cpp
  listen/limits.cpp
  listen/memory.cpp
  listen/proxy.cpp
  listen/listener.cpp
  listen/rate_limiter.cpp
  listen/stream.cpp
  http/caching.cpp
  http/carried_stream.cpp
  http/client.cpp
  http/compression.cpp
  http/conditional.cpp
  http/range.cpp
  http/forms.cpp
  http/gzip_form.cpp
  http/head.cpp
  http/representation.cpp
  http/server.cpp
  http/signed_url.cpp
  http/static_site.cpp
  admin/administrators.cpp
  admin/administrators_routes.cpp
  admin/api.cpp
  admin/break_glass.cpp
  admin/cluster_administrators.cpp
  admin/common.cpp
  admin/dannan_routes.cpp
  admin/lists.cpp
  admin/sign_on.cpp
  admin/tokens.cpp
  dns/resolver.cpp
  dns/wire.cpp
  sched/buffer_pool.cpp
  sched/class_gate.cpp
  sched/cpu_pacing.cpp
  sched/duty_share.cpp
  sched/memory_limit.cpp
  sched/retained_memory.cpp
  sched/shares.cpp
  sched/work.cpp
  sched/worker_pool.cpp
  status/log.cpp
  status/activity.cpp
  status/events.cpp
  status/observation.cpp
  status/process.cpp
  status/readiness.cpp
  status/surface.cpp
  status/telemetry.cpp
  status/thread_cpu.cpp
  storage/faulting_file_system.cpp
  storage/file_system.cpp
  supervise/command.cpp
  supervise/node_program.cpp
  supervise/run_io.cpp
  supervise/startup.cpp
  supervise/supervised.cpp
  supervise/supervisor.cpp
  version.cpp
  node.cpp
)
target_include_directories(dannan
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(dannan
  # yaml-cpp is public from 0.13.0: config::Settings hands the caller its native YAML::Node.
  PUBLIC Boost::headers OpenSSL::SSL OpenSSL::Crypto Threads::Threads yaml-cpp::yaml-cpp
  PRIVATE dannan_warnings ZLIB::ZLIB
)
# Unicode simple case folding (encoding/case_fold.h): its table is made at build time, by a host tool of
# ours, from the vendored CaseFolding.txt (third_party/unicode), so the data file is the only source.
add_executable(dannan_case_fold_table ${PROJECT_SOURCE_DIR}/tools/case_fold_table.cpp)
target_link_libraries(dannan_case_fold_table PRIVATE dannan_warnings)
set(dannan_case_folding_txt ${PROJECT_SOURCE_DIR}/third_party/unicode/CaseFolding.txt)
set(dannan_case_fold_table ${PROJECT_BINARY_DIR}/generated/dannan/encoding/case_fold_table.inc)
add_custom_command(OUTPUT ${dannan_case_fold_table}
                   COMMAND ${CMAKE_COMMAND} -E make_directory ${PROJECT_BINARY_DIR}/generated/dannan/encoding
                   COMMAND dannan_case_fold_table ${dannan_case_folding_txt} ${dannan_case_fold_table}
                   DEPENDS dannan_case_fold_table ${dannan_case_folding_txt}
                   COMMENT "The case folding table, from Unicode's CaseFolding.txt" VERBATIM)
target_sources(dannan PRIVATE ${dannan_case_fold_table})
set_source_files_properties(encoding/case_fold.cpp PROPERTIES OBJECT_DEPENDS ${dannan_case_fold_table})
# The vendored SHA-1DC (the top CMakeLists): its objects inside libdannan.
target_sources(dannan PRIVATE $<TARGET_OBJECTS:dannan_sha1dc>)
# The SONAME is major.minor: a patch release keeps the ABI (tools/ci.sh abi checks
# it against the minor's last release), so a host built against 0.5.x loads any
# later 0.5 patch. An ABI change is a minor release, with its own SONAME and package.
set_target_properties(dannan PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR} EXPORT_NAME dannan
                      # What a header marks DANNAN_API is the interface (dannan/export.h); the rest is the library's own.
                      CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
add_library(dannan::dannan ALIAS dannan)

# Installed for Dagda, Lugh and Lir: find_package(dannan 0.6.0 CONFIG), the minimum patch, then
# link dannan::dannan. Headers keep their tree, so "dannan/<subsystem>/x.h"
# includes the same installed as in the tree; the test fixtures are shared
# too, the tests and fuzz targets are not.
# The simulation harness's checkers' search, compiled once (the harness design's "Packaging"),
# built and installed whether or not the tests are, so a hosted system's tests link
# dannan::sim_checkers with the installed header-only fixtures (dannan/test/fixtures/sim/), not a
# copy (stack rule 3). Standard library only.
add_library(dannan_sim_checkers STATIC test/fixtures/sim/linearizable.cpp test/fixtures/sim/serializable.cpp test/fixtures/sim/convergence.cpp)
set_target_properties(dannan_sim_checkers PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME sim_checkers)
target_include_directories(dannan_sim_checkers PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(dannan_sim_checkers PRIVATE $<BUILD_INTERFACE:dannan_warnings>)
# The same name in a fetched build as installed (Louhi).
add_library(dannan::sim_checkers ALIAS dannan_sim_checkers)

# The stack's one test package (TODO/2026-11-20-stack-plan.md, item 17): the fuzz harness (the
# target registry, the smoke run, replay) with the simulation's checkers, so a hosted system runs
# its own fuzz targets and simulations in its own test binary, linking dannan::testing. Built and
# installed always: it needs no GoogleTest. The fixtures' headers keep their paths
# (dannan/test/fixtures/...), installed with the rest.
add_library(dannan_testing STATIC fuzz/harness.cpp)
set_target_properties(dannan_testing PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME testing)
target_include_directories(dannan_testing PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(dannan_testing PUBLIC dannan dannan_sim_checkers PRIVATE $<BUILD_INTERFACE:dannan_warnings>)
add_library(dannan::testing ALIAS dannan_testing)

include(CMakePackageConfigHelpers)
install(TARGETS dannan dannan_sim_checkers dannan_testing EXPORT dannanTargets LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/dannan FILES_MATCHING PATTERN "*.h"
        PATTERN "include" EXCLUDE PATTERN "fuzz" EXCLUDE PATTERN "test/plugins" EXCLUDE PATTERN "test/interop" EXCLUDE
        # Internal to the HTTP server and client, to the listener, and to Node (its stop-order table).
        PATTERN "carried_stream.h" EXCLUDE PATTERN "http/gzip_form.h" EXCLUDE PATTERN "http/head.h" EXCLUDE PATTERN "listen/detail.h" EXCLUDE
        PATTERN "node_stop_order.h" EXCLUDE)
# The fuzz harness's header, without the targets' sources.
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/fuzz.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/dannan/fuzz)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/include/dannan/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/dannan FILES_MATCHING PATTERN "*.h")
install(FILES ${PROJECT_BINARY_DIR}/generated/dannan/version.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/dannan)
install(EXPORT dannanTargets NAMESPACE dannan:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/dannan)
# The stack's one list of TSan suppressions (Asio's, which any TSan build on Asio can hit), for
# every project's TSan runs: installed, and named by DANNAN_TSAN_SUPPRESSIONS whether Dannan was
# found installed (dannanConfig.cmake) or fetched (here).
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/test/tsan-suppressions.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/dannan)
set(DANNAN_TSAN_SUPPRESSIONS "${CMAKE_CURRENT_SOURCE_DIR}/test/tsan-suppressions.txt" CACHE INTERNAL "The stack's TSan suppressions")
set(DANNAN_TSAN_SUPPRESSIONS_INSTALLED ${CMAKE_INSTALL_DATADIR}/dannan/tsan-suppressions.txt)
configure_package_config_file(${PROJECT_SOURCE_DIR}/cmake/dannanConfig.cmake.in ${PROJECT_BINARY_DIR}/dannanConfig.cmake
                              INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/dannan PATH_VARS DANNAN_TSAN_SUPPRESSIONS_INSTALLED)
# As the SONAME: any later patch of the same minor is compatible.
write_basic_package_version_file(${PROJECT_BINARY_DIR}/dannanConfigVersion.cmake COMPATIBILITY SameMinorVersion)
install(FILES ${PROJECT_BINARY_DIR}/dannanConfig.cmake ${PROJECT_BINARY_DIR}/dannanConfigVersion.cmake ${PROJECT_SOURCE_DIR}/cmake/DannanBoostCheck.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/dannan)
