# 独立的对局后端入口与 Gateway 分进程运行，复用服务库实现。
add_executable(v2_battle_backend battle_backend_main.cpp)
target_link_libraries(v2_battle_backend PRIVATE project_v2)
apply_project_warnings(v2_battle_backend)
