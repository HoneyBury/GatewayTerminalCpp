add_executable(project_v2_unit_tests
    unit/actor_runtime_test.cpp
    unit/actor_snapshot_test.cpp
    unit/lru_cache_test.cpp
    unit/battle_actor_test.cpp
    unit/battle_runtime_world_test.cpp
    unit/battle_protocol_codec_test.cpp
    unit/battle_wire_parser_test.cpp
    unit/v2_module_link_smoke_test.cpp
    unit/circuit_breaker_test.cpp
    unit/config_watcher_test.cpp
    unit/gateway_actor_business_flow_test.cpp
    unit/latency_histogram_test.cpp
    unit/throughput_tracker_test.cpp
    unit/battle_archive_codec_and_store_test.cpp
    unit/battle_determinism_test.cpp
    unit/battle_authoritative_test.cpp
    unit/battle_lifecycle_test.cpp
    unit/ecs_world_test.cpp
    unit/fault_injector_test.cpp
    unit/feature_flags_test.cpp
    unit/gateway_command_parser_test.cpp
    unit/gateway_pressure_evidence_test.cpp
    unit/gateway_session_adapter_test.cpp
    unit/gateway_response_parser_test.cpp
    unit/io_engine_test.cpp
    unit/json_file_store_test.cpp
    unit/player_actor_test.cpp
    unit/room_actor_test.cpp
    unit/backend_envelope_contract_test.cpp
    unit/shadow_bridge_policy_test.cpp
    unit/service_registry_test.cpp
    unit/service_registrar_test.cpp
    unit/write_behind_store_test.cpp
    unit/cached_data_store_test.cpp
    unit/aoi_system_test.cpp
    unit/aoi_spatial_grid_test.cpp
    unit/arena_test.cpp
    unit/cache_line_test.cpp
    unit/trace_context_test.cpp
    unit/diagnostics_manager_test.cpp
    unit/health_check_test.cpp
    unit/object_pool_test.cpp
    unit/rate_limiter_test.cpp
    unit/jwt_validator_test.cpp
    unit/anti_cheat_test.cpp
    unit/schema_validator_test.cpp
    unit/tcp_session_test.cpp
    unit/matchmaking_test.cpp
    unit/leaderboard_service_and_redis_test.cpp
    unit/battle_systems_test.cpp
    unit/projectile_system_test.cpp
    unit/gateway_actor_event_broadcast_test.cpp
    unit/battle_replay_test.cpp
    unit/player_room_and_battle_reconnect_test.cpp
    unit/redis_persistence_test.cpp
    unit/runtime_metrics_exporter_test.cpp
    unit/proto_schema_test.cpp
    unit/cluster_router_test.cpp
    unit/remote_actor_test.cpp
    unit/raft_node_consensus_test.cpp
    unit/raft_command_codec_test.cpp
    unit/raft_state_codec_test.cpp
    unit/raft_wire_codec_test.cpp
    unit/otlp_exporter_and_event_store_test.cpp
    unit/k8s_operator_test.cpp
    unit/operator_status_test.cpp
    unit/cluster_routing_and_trace_integration_test.cpp
    unit/sdk_protocol_test.cpp
    unit/sdk_disconnected_client_test.cpp
    unit/login_account_registration_test.cpp
    unit/room_lobby_protocol_contract_test.cpp
    unit/realtime/instance_runtime_test.cpp
    unit/realtime/instance_plugin_contract_test.cpp
    unit/parallel_system_executor_test.cpp
    unit/tank_battle_plugin_test.cpp
    "${CMAKE_SOURCE_DIR}/demo/games/tank_battle/server/tank_plugin/tank_battle_ecs_plugin.cpp"
    unit/gateway_grpc_test.cpp
)
target_link_libraries(project_v2_unit_tests
    PRIVATE
        project_v2
        boost_gateway_sdk
        GTest::gtest_main
)
target_compile_definitions(project_v2_unit_tests
    PRIVATE
        PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
apply_project_warnings(project_v2_unit_tests)

# ─── gRPC test dependencies (optional) ──────────────────────────────
if(BOOST_BUILD_GRPC)
    target_include_directories(project_v2_unit_tests
        PRIVATE
            "${CMAKE_SOURCE_DIR}/src/v2/grpc"
            "${CMAKE_SOURCE_DIR}/src/v3/proto"
    )
endif()

include(GoogleTest)
gtest_discover_tests(project_v2_unit_tests
    PROPERTIES LABELS "unit"
    DISCOVERY_TIMEOUT ${PROJECT_GTEST_DISCOVERY_TIMEOUT}
    DISCOVERY_MODE POST_BUILD
)

add_executable(project_v2_integration_tests
    integration/backend_routing_test.cpp
    integration/tcp_gateway_server_smoke_test.cpp
    integration/backend_health_test.cpp
    integration/battle_archive_persistence_test.cpp
    integration/raft_e2e_test.cpp
    integration/backend_envelope_service_roundtrip_test.cpp
    integration/process_supervisor_test.cpp
    integration/cluster_router_e2e_test.cpp
    integration/matchmaking_e2e_test.cpp
)
if(BOOST_BUILD_GRPC)
    find_program(GRPC_TEST_OPENSSL openssl REQUIRED)
    set(GRPC_TEST_CERT_DIR "${CMAKE_CURRENT_BINARY_DIR}/grpc-test-certs")
    set(grpc_test_certificates
        "${GRPC_TEST_CERT_DIR}/ca.crt"
        "${GRPC_TEST_CERT_DIR}/server.crt"
        "${GRPC_TEST_CERT_DIR}/server.key"
        "${GRPC_TEST_CERT_DIR}/client.crt"
        "${GRPC_TEST_CERT_DIR}/client.key"
    )
    add_custom_command(
        OUTPUT ${grpc_test_certificates}
        COMMAND "${CMAKE_COMMAND}"
            "-DOPENSSL_EXECUTABLE=${GRPC_TEST_OPENSSL}"
            "-DCERT_DIR=${GRPC_TEST_CERT_DIR}"
            -P "${CMAKE_SOURCE_DIR}/cmake/GenerateTestCertificates.cmake"
        DEPENDS "${CMAKE_SOURCE_DIR}/cmake/GenerateTestCertificates.cmake"
        COMMENT "Generating gRPC test certificates"
        VERBATIM
    )
    add_custom_target(grpc_test_certificates DEPENDS ${grpc_test_certificates})
    add_dependencies(project_v2_integration_tests grpc_test_certificates)
    target_sources(project_v2_integration_tests PRIVATE
        integration/grpc_gateway_adapter_e2e_test.cpp
    )
    target_include_directories(project_v2_integration_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
    )
    target_compile_definitions(project_v2_integration_tests PRIVATE
        BOOST_BUILD_GRPC
        GRPC_TEST_CERT_DIR="${GRPC_TEST_CERT_DIR}"
    )
    target_link_libraries(project_v2_integration_tests
        PRIVATE
            boost_gateway_sdk_grpc
    )
endif()
target_link_libraries(project_v2_integration_tests
        PRIVATE
        project_v2
        GTest::gtest_main
)
apply_project_warnings(project_v2_integration_tests)

# 运行测试前再发现集成用例，与构建后的单元测试发现时机分开。
gtest_discover_tests(project_v2_integration_tests
    PROPERTIES LABELS "integration"
    DISCOVERY_TIMEOUT ${PROJECT_GTEST_DISCOVERY_TIMEOUT}
    DISCOVERY_MODE PRE_TEST
)

# 多进程测试通过进程管理器启动服务。构建目标提供默认二进制路径，发布验收可切换到解包目录。

add_executable(project_v2_multi_process_tests
    integration/gateway_process_test_fixture.cpp
    integration/gateway_business_flow_test.cpp
    integration/gateway_battle_settlement_push_test.cpp
)
add_dependencies(project_v2_multi_process_tests
    v2_gateway_demo
    v2_login_backend
    v2_room_backend
    v2_battle_backend
    v2_match_backend
    v2_leaderboard_backend
    sdk_full_flow_client
)
target_compile_definitions(project_v2_multi_process_tests
    PRIVATE
        V2_GATEWAY_BINARY="$<TARGET_FILE:v2_gateway_demo>"
        V2_LOGIN_BINARY="$<TARGET_FILE:v2_login_backend>"
        V2_ROOM_BINARY="$<TARGET_FILE:v2_room_backend>"
        V2_BATTLE_BINARY="$<TARGET_FILE:v2_battle_backend>"
        V2_MATCHMAKING_BINARY="$<TARGET_FILE:v2_match_backend>"
        V2_LEADERBOARD_BINARY="$<TARGET_FILE:v2_leaderboard_backend>"
        SDK_FULL_FLOW_CLIENT_BINARY="$<TARGET_FILE:sdk_full_flow_client>"
)
target_link_libraries(project_v2_multi_process_tests
    PRIVATE
        project_v2
        GTest::gtest_main
)
# Redis 恢复用例启动自己的 Redis，启用时在配置阶段解析 redis-server 路径。
option(BOOST_TEST_REDIS "Run the multi-process Redis persistence and recovery test" OFF)
if(BOOST_TEST_REDIS)
    find_program(BOOST_TEST_REDIS_SERVER NAMES redis-server REQUIRED)
    target_sources(project_v2_multi_process_tests PRIVATE integration/leaderboard_settlement_recovery_test.cpp)
    target_compile_definitions(project_v2_multi_process_tests
        PRIVATE REDIS_SERVER_BINARY="${BOOST_TEST_REDIS_SERVER}"
    )
    target_link_libraries(project_v2_multi_process_tests PRIVATE
        boost_gateway_sdk
        $<IF:$<TARGET_EXISTS:hiredis::hiredis>,hiredis::hiredis,hiredis>
    )
endif()
apply_project_warnings(project_v2_multi_process_tests)
gtest_discover_tests(project_v2_multi_process_tests
    PROPERTIES LABELS "e2e"
    DISCOVERY_TIMEOUT ${PROJECT_GTEST_DISCOVERY_TIMEOUT}
    DISCOVERY_MODE POST_BUILD
)
