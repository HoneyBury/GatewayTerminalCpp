# 按可执行程序组织示例，各目录单独声明主函数和最小链接依赖。
add_subdirectory(hello)
add_subdirectory(echo)
add_subdirectory(v2_gateway_demo)
add_subdirectory(v2_login_backend)
add_subdirectory(v2_room_backend)
add_subdirectory(v2_battle_backend)
add_subdirectory(v2_gateway_pressure)
add_subdirectory(v2_arch_benchmark)
add_subdirectory(v2_mailbox_benchmark)
add_subdirectory(v2_match_backend)
add_subdirectory(v2_leaderboard_backend)

# ─── Optional demo plugins (not in default build) ────────────────────
option(BOOST_BUILD_ECHO_PLUGIN_DEMO "Build realtime_echo_plugin demo" OFF)
if(BOOST_BUILD_ECHO_PLUGIN_DEMO)
    add_subdirectory(realtime_echo_plugin)
endif()
