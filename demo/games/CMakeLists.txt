# 可选游戏示例由独立开关加入构建，方便对同一框架运行不同演示。
# Demo games — built only when explicitly enabled.
# Each demo must be independent of the default build and production gates.

option(BOOST_BUILD_TANK_DEMO "Build tank battle demo" OFF)

if(BOOST_BUILD_TANK_DEMO)
    add_subdirectory(tank_battle/server)
    add_subdirectory(tank_battle/tests)
endif()
