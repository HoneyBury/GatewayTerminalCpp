# 可选游戏示例由独立开关加入构建，方便对同一框架运行不同演示。
# 只有明确启用时建成的演示游戏。
# 每个演示都必须独立于默认的构建和生产验收流程。

option(BOOST_BUILD_TANK_DEMO "Build tank battle demo" OFF)

if(BOOST_BUILD_TANK_DEMO)
    add_subdirectory(tank_battle/server)
    add_subdirectory(tank_battle/tests)
endif()
