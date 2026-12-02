# 排行榜的 Redis 或 Raft 模式在启动时配置，共用同一后端二进制。
add_executable(v2_leaderboard_backend main.cpp)
target_link_libraries(v2_leaderboard_backend PRIVATE project_v2)
apply_project_warnings(v2_leaderboard_backend)
