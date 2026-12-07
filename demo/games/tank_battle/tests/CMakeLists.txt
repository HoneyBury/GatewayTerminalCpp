# 仿真、性能和端到端用例共用示例库，各自验证不同层面的行为。
if(ENABLE_TESTING AND BOOST_BUILD_TANK_DEMO)
    add_executable(tank_battle_simulation_test
        tank_world_simulation_test.cpp
    )
    target_include_directories(tank_battle_simulation_test
        PRIVATE
            "${CMAKE_SOURCE_DIR}/include"
            "${CMAKE_SOURCE_DIR}"  # 用于解析以 demo/games/ 开头的包含路径
            "${CMAKE_CURRENT_SOURCE_DIR}/../server"
    )
    target_link_libraries(tank_battle_simulation_test
        PRIVATE
            tank_battle_server
            GTest::gtest_main
            nlohmann_json::nlohmann_json
    )
    apply_project_warnings(tank_battle_simulation_test)
    gtest_discover_tests(tank_battle_simulation_test
        DISCOVERY_TIMEOUT 30
    )

    # 性能烟雾测试 (独立，而不是GTest)
    add_executable(tank_battle_perf_test
        tank_battle_tick_benchmark.cpp
    )
    target_include_directories(tank_battle_perf_test
        PRIVATE
            "${CMAKE_SOURCE_DIR}/include"
            "${CMAKE_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../server"
    )
    target_link_libraries(tank_battle_perf_test
        PRIVATE
            tank_battle_server
            project_v2
            nlohmann_json::nlohmann_json
    )
    apply_project_warnings(tank_battle_perf_test)

    # E2E闭环测试 (GTest)
    add_executable(tank_battle_e2e_test
        tank_battle_lifecycle_test.cpp
    )
    target_include_directories(tank_battle_e2e_test
        PRIVATE
            "${CMAKE_SOURCE_DIR}/include"
            "${CMAKE_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../server"
    )
    target_link_libraries(tank_battle_e2e_test
        PRIVATE
            tank_battle_server
            project_v2
            GTest::gtest_main
            nlohmann_json::nlohmann_json
    )
    apply_project_warnings(tank_battle_e2e_test)
    gtest_discover_tests(tank_battle_e2e_test
        DISCOVERY_TIMEOUT 30
    )
endif()
