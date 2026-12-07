# 业务服务与网关共用 v2 静态库，SQLite 和 gRPC 通过各自功能开关加入依赖。
add_library(project_v2 STATIC
    actor/actor.cpp
    actor/actor_ref.cpp
    aoi/aoi_grid.cpp
    aoi/aoi_system.cpp
    aoi/spatial_grid.cpp
    battle/battle_actor.cpp
    battle/battle_snapshot.cpp
    battle/battle_simulation_world.cpp
    battle/battle_ecs_systems.cpp
    common/v2_bootstrap_marker.cpp
    diagnostics/diagnostics_manager.cpp
    diagnostics/health_check.cpp
    diagnostics/runtime_metrics_exporter.cpp
    data/replay_format.cpp
    data/write_behind_store.cpp
    data/cached_battle_data_store.cpp
    ecs/parallel_system_executor.cpp
    ecs/ecs_world.cpp
    gateway/battle_data_store.cpp
    gateway/leaderboard_settlement_store.cpp
    service/backend_envelope.cpp
    service/envelope_adapter.cpp
    service/backend_connection.cpp
    service/circuit_breaker.cpp
    service/backend_frame_codec.cpp
    service/backend_server.cpp
    service/backend_service_error_codes.cpp
    service/service_manifest.cpp
    service/service_registry.cpp
    service/service_registrar.cpp
    gateway/gateway_service_bridge.cpp
    gateway/battle_protocol_codec.cpp
    gateway/battle_wire_parser.cpp
    gateway/gateway_command_parser.cpp
    config/polling_config_file_watcher.cpp
    gateway/tcp_gateway_server.cpp
    gateway/gateway_actor.cpp
    gateway/gateway_response_parser.cpp
    gateway/gateway_server_bridge.cpp
    gateway/gateway_runtime.cpp
    gateway/gateway_runtime_settlement.cpp
    gateway/session_adapter.cpp
    io/asio_io_engine.cpp
    memory/arena.cpp
    perf/perf_counter.cpp
    player/player_actor.cpp
    realtime/instance_runtime.cpp
    room/room_actor.cpp
    room/room_backend_service.cpp
    auth/jwks_key_resolver.cpp
    login/login_backend_service.cpp
    battle/battle_backend_service.cpp
    battle/battle_instance_plugin.cpp
    # battle/tank_battle_plugin.cpp 已在 A 批次迁至 demo/games/tank_battle/。
    leaderboard/leaderboard_service.cpp
    match/matchmaking_service.cpp
    security/anti_cheat.cpp
    test/fault_injector.cpp
    runtime/actor_system.cpp
    persistence/write_behind_engine.cpp
    persistence/replay_storage.cpp
    persistence/storage_engine_sqlite.cpp
    persistence/player_data.cpp
)
target_include_directories(project_v2
    PUBLIC
        "${CMAKE_SOURCE_DIR}/include"
)
target_link_libraries(project_v2
    PUBLIC
        project_app
        project_net
        project_v3
        OpenSSL::SSL
        OpenSSL::Crypto
)
apply_project_warnings(project_v2)

# Conan 与系统 CMake 模块都提供 SQLite::SQLite3。
if(BOOST_BUILD_SQLITE)
  find_package(SQLite3 QUIET)
  if(TARGET SQLite::SQLite3)
    target_compile_definitions(project_v2 PRIVATE HAS_SQLITE)
    target_link_libraries(project_v2 PUBLIC SQLite::SQLite3)
    message(STATUS "SQLite found — persistence with SQLite enabled")
  else()
    message(WARNING "BOOST_BUILD_SQLITE=ON but sqlite3 not found — "
                    "persistence will compile without SQLite support")
  endif()
endif()

# gRPC 网关目前处于实验阶段，默认禁用。
# 启用命令：cmake -B build -DBOOST_BUILD_GRPC=ON
# 测试命令：ctest -C Debug -R "gateway_grpc"
#
# B 批次差异分析（2026-05-23）：gRPC GatewayServer 当时实现 3 个 RPC，
# 即登录、退出登录和健康检查。与 TCP 网关相比，当时还缺少房间创建、加入、离开、准备、
# 开战、战斗输入、结束、帧推送流、匹配加入、离开、状态查询、
# 排行榜提交、榜单查询、名次查询、踢出会话、恢复会话、限流、RBAC 和 TLS。
# gRPC 仍为实验功能。有构建依赖时可编译，默认不启动监听。
# 运行时使用 --enable-grpc 或配置文件启用。
# ─── gRPC 服务端源码（启用 BOOST_BUILD_GRPC 时编译） ─────────────────
if(BOOST_BUILD_GRPC)
  target_sources(project_v2 PRIVATE
    grpc/gateway_grpc_server.cpp
  )

  target_include_directories(project_v2 PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
  )

  target_link_libraries(project_v2
    PUBLIC
      project_proto
  )

  target_compile_definitions(project_v2
    PRIVATE
      BOOST_BUILD_GRPC
  )

  # 编译 gRPC 源码前，先生成协议和 gRPC 存根。
  add_dependencies(project_v2 generate_v3_proto generate_v3_grpc)
endif()
