#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# Shared fixtures for both test binaries: the gate, ports and (from step 1)
# the stepped clock. Header-only, included as "dannan/test/fixtures/x.h".
add_library(dannan_test_fixtures INTERFACE)
target_include_directories(dannan_test_fixtures INTERFACE ${PROJECT_SOURCE_DIR})
target_link_libraries(dannan_test_fixtures INTERFACE GTest::gtest Threads::Threads $<$<PLATFORM_ID:Linux>:util>)
# Tests write only inside the build tree.
target_compile_definitions(dannan_test_fixtures INTERFACE DANNAN_TEST_TEMP_ROOT="${PROJECT_BINARY_DIR}/test-tmp")

add_executable(dannan_tests
  contract_hlc_admit_test.cpp
  contract_hlc_test.cpp
  agree_caspaxos_test.cpp
  agree_file_store_test.cpp
  agree_guarded_change_test.cpp
  agree_memory_store_test.cpp
  agree_prefix_guard_test.cpp
  agree_prefix_test.cpp
  agree_registers_names_test.cpp
  agree_registers_test.cpp
  agree_stop_test.cpp
  agree_stepwise_test.cpp
  agree_transaction_proof_test.cpp
  agree_transaction_sweep_test.cpp
  agree_transaction_test.cpp
  agree_forwarded_transact_test.cpp
  agree_txn_step_test.cpp
  agree_registers_transaction_test.cpp
  agree_store_page_test.cpp
  agree_run_release_test.cpp
  agree_prefix_read_cost_test.cpp
  encoding_zlib_test.cpp
  contract_completion_test.cpp
  cluster_contract_test.cpp
  cluster_chain_log_test.cpp
  cluster_chain_driver_test.cpp
  cluster_fence_test.cpp
  cluster_found_act_test.cpp
  cluster_join_test.cpp
  cluster_operator_desk_test.cpp
  cluster_operator_route_test.cpp
  node_operator_test.cpp
  cluster_declaring_test.cpp
  cluster_leaving_test.cpp
  cluster_silence_test.cpp
  cluster_chain_member_test.cpp
  cluster_chain_wire_test.cpp
  cluster_change_test.cpp
  cluster_place_test.cpp
  cluster_deciding_test.cpp
  cluster_step_test.cpp
  contract_test.cpp
  config_node_settings_test.cpp
  crypto_openssl_test.cpp
  crypto_openssl_certificates_test.cpp
  crypto_fakes_test.cpp
  crypto_openssl_pq_test.cpp
  crypto_relaxation_test.cpp
  custody_tool_test.cpp
  json_test.cpp
  fixtures_test.cpp
  fuzz_harness_test.cpp
  fuzz_smoke_test.cpp
  identity_certificate_test.cpp
  identity_cluster_key_test.cpp
  identity_crypto_test.cpp
  identity_durable_directories_test.cpp
  identity_durable_file_test.cpp
  identity_clock_ceiling_test.cpp
  identity_key_custody_test.cpp
  identity_node_identity_test.cpp
  identity_password_test.cpp
  identity_served_spaces_test.cpp
  identity_sealed_counters_test.cpp
  identity_random_id_test.cpp
  identity_secure_memory_test.cpp
  identity_sha1_test.cpp
  dns_test.cpp
  identity_signing_test.cpp
  ioc_check_test.cpp
  http_caching_test.cpp
  http_client_test.cpp
  http_compression_test.cpp
  http_conditional_test.cpp
  http_range_test.cpp
  http_forms_test.cpp
  http_representation_test.cpp
  http_server_test.cpp
  http_signed_url_test.cpp
  http_static_site_test.cpp
  http_upgrade_test.cpp
  admin_administrators_routes_test.cpp
  admin_administrators_test.cpp
  admin_api_test.cpp
  admin_break_glass_test.cpp
  admin_cluster_administrators_test.cpp
  admin_common_test.cpp
  admin_dannan_routes_test.cpp
  admin_lists_test.cpp
  admin_sign_on_http_test.cpp
  admin_sign_on_test.cpp
  admin_tokens_test.cpp
  admin_tool_test.cpp
  admin_user_store_test.cpp
  listen_backoff_test.cpp
  listen_memory_test.cpp
  listen_prefix_test.cpp
  listen_proxy_test.cpp
  listen_rate_limiter_test.cpp
  listen_test.cpp
  listen_tls_policy_test.cpp
  membership_agreed_test.cpp
  membership_clock_offsets_test.cpp
  membership_stamp_test.cpp
  membership_test.cpp
  placement_roster_driver_test.cpp
  placement_roster_keeper_test.cpp
  placement_served_gate_test.cpp
  placement_test.cpp
  placement_roster_test.cpp
  reach_paths_test.cpp
  reach_test.cpp
  reach_upnp_test.cpp
  config_test.cpp
  encoding_case_fold_test.cpp
  encoding_percent_test.cpp
  encoding_test.cpp
  names_test.cpp
  net_assembler_test.cpp
  node_stop_order_test.cpp
  node_test.cpp
  net_channel_test.cpp
  net_client_test.cpp
  net_codec_test.cpp
  net_fanout_test.cpp
  net_outbound_test.cpp
  net_routes_record_test.cpp
  net_scheduler_test.cpp
  net_server_test.cpp
  net_session_test.cpp
  sched_buffer_pool_test.cpp
  sched_duty_share_test.cpp
  sched_memory_test.cpp
  sched_shares_test.cpp
  sched_retry_unbounded_test.cpp
  sched_walk_retry_test.cpp
  sched_work_test.cpp
  sched_worker_pool_test.cpp
  sim_admission_test.cpp
  sim_agreement_test.cpp
  sim_checkers_test.cpp
  sim_clock_test.cpp
  sim_peer_address_test.cpp
  sim_convergence_test.cpp
  sim_cluster_list_test.cpp
  sim_founding_test.cpp
  sim_hold_test.cpp
  sim_isolation_test.cpp
  sim_nodes_test.cpp
  sim_return_test.cpp
  sim_streams_test.cpp
  storage_faulting_file_system_test.cpp
  storage_file_system_test.cpp
  status_log_injection_test.cpp
  status_log_test.cpp
  status_observation_test.cpp
  status_process_test.cpp
  status_surface_test.cpp
  status_telemetry_test.cpp
  macha_import_test.cpp
  ${PROJECT_SOURCE_DIR}/tools/macha_import.cpp
  # Internal to the library, which does not export it: the tests' own copy.
  ${PROJECT_SOURCE_DIR}/dannan/http/head.cpp
  sched_class_waits_test.cpp
  status_readiness_test.cpp
  status_thread_cpu_test.cpp
  contract_step_gate_test.cpp
  contract_time_source_test.cpp
  contract_time_wait_test.cpp
  examples_test.cpp
  contract_wall_clock_test.cpp
  supervise_command_test.cpp
  supervise_node_program_test.cpp
  supervise_run_io_test.cpp
  supervise_test.cpp
  two_process_test.cpp
  version_test.cpp
)
target_link_libraries(dannan_tests PRIVATE dannan dannan_test_fixtures dannan_testing GTest::gtest_main dannan_warnings)
# Every fuzz target, run by the smoke test.
target_sources(dannan_tests PRIVATE $<TARGET_OBJECTS:dannan_fuzz_targets>)

# The supervisor's test plugins, one behaviour each, built as loadable
# modules into one directory the tests point the supervisor at.
set(DANNAN_TEST_PLUGIN_DIR "${PROJECT_BINARY_DIR}/test-plugins")
foreach(kind running writes_on_stop declining faulting faulting_after_start mismatched no_entry null_entry)
  add_library(dannan_test_plugin_${kind} MODULE plugins/test_plugin.cpp)
  target_include_directories(dannan_test_plugin_${kind} PRIVATE "${PROJECT_SOURCE_DIR}")
  target_compile_definitions(dannan_test_plugin_${kind} PRIVATE DANNAN_TEST_PLUGIN_KIND="${kind}")
  if(kind STREQUAL "no_entry")
    target_compile_definitions(dannan_test_plugin_${kind} PRIVATE DANNAN_TEST_PLUGIN_NO_ENTRY)
  endif()
  set_target_properties(dannan_test_plugin_${kind} PROPERTIES PREFIX "" OUTPUT_NAME "${kind}" LIBRARY_OUTPUT_DIRECTORY "${DANNAN_TEST_PLUGIN_DIR}")
  target_link_libraries(dannan_test_plugin_${kind} PRIVATE Boost::headers)
  add_dependencies(dannan_tests dannan_test_plugin_${kind})
endforeach()
target_compile_definitions(dannan_tests PRIVATE DANNAN_TEST_PLUGIN_DIR="${DANNAN_TEST_PLUGIN_DIR}" DANNAN_TEST_FIXTURES="${PROJECT_SOURCE_DIR}/dannan/test/fixtures" DANNAN_SOURCE_DIR="${PROJECT_SOURCE_DIR}/dannan")

# Its fsync, on Linux, is the one the library calls (membership_test.cpp).
set_target_properties(dannan_tests PROPERTIES ENABLE_EXPORTS ON)

# The two-process test runs dannan-node as a child, the custody tool's
# test dannan-custody, the admin tool's test dannan-admin, and the operator's test dannan-operator.
target_compile_definitions(dannan_tests PRIVATE DANNAN_NODE_BINARY="$<TARGET_FILE:dannan-node>" DANNAN_CA_BINARY="$<TARGET_FILE:dannan-ca>"
                                                DANNAN_CUSTODY_BINARY="$<TARGET_FILE:dannan-custody>"
                                                DANNAN_ADMIN_BINARY="$<TARGET_FILE:dannan-admin>"
                                                DANNAN_OPERATOR_BINARY="$<TARGET_FILE:dannan-operator>")
add_dependencies(dannan_tests dannan-node dannan-ca dannan-custody dannan-admin dannan-operator)

# The node-program helper's probe (item 14): a node binary made of the helper alone, run as a
# child by supervise_node_program_test.cpp.
add_executable(dannan_program_probe program_probe.cpp)
target_link_libraries(dannan_program_probe PRIVATE dannan dannan_warnings)
target_compile_definitions(dannan_tests PRIVATE DANNAN_PROGRAM_PROBE="$<TARGET_FILE:dannan_program_probe>")
add_dependencies(dannan_tests dannan_program_probe)
