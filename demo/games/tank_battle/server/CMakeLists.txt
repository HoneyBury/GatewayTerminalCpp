# 坦克仿真与插件编入可复用库，启动程序单独装配 Gateway 和运行环境。
# 坦克战斗演示服务器库
add_library(tank_battle_server STATIC
    tank_simulation/tank_world.cpp
    tank_plugin/tank_simulation_plugin.cpp
    tank_plugin/tank_battle_ecs_plugin.cpp
)
target_include_directories(tank_battle_server
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/tank_plugin"   # 用于包含 tank_battle_plugin.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../.."   # 用于解析以 demo/games/ 开头的包含路径
        "${CMAKE_SOURCE_DIR}/include"
)
target_link_libraries(tank_battle_server
    PUBLIC
        project_v2
        nlohmann_json::nlohmann_json
)

# 坦克战斗演示可执行
add_executable(tank_battle_demo
    tank_battle_main.cpp
)
target_link_libraries(tank_battle_demo
    PRIVATE
        tank_battle_server
        project_v2
)
target_include_directories(tank_battle_demo
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../.."
)


# gRPC适配器 (可选，当BOOST_BUILD_GRPC = ON 连接时)
if(BOOST_BUILD_GRPC)
    target_compile_definitions(tank_battle_demo PRIVATE BOOST_BUILD_GRPC)
    target_link_libraries(tank_battle_demo PRIVATE project_proto)
    add_dependencies(tank_battle_demo generate_v3_proto generate_v3_grpc)
endif()
